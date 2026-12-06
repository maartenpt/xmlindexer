// xmlindexer — CQL-light: the hits of a query (see cql.hpp)
//
// The tokens are numbered 0 … n-1 in document order. A condition becomes one flag per token:
// - from a complete value index on the attribute (every token name covered): the matching values of the sorted
//   table (cql_match.cpp), their lists, and, when the empty value matches, the tokens without the attribute;
// - else from the tokens' own values (start tags; word: @form, else the text), each distinct value matched once.
// A sequence is then found from every start token: each query token takes min…max tokens that pass its condition.
#include "cql.hpp"
#include "cql_match.hpp"
#include "starttag.hpp"
#include "xpath_text.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <unordered_map>

using namespace std;

namespace xmlindexer {

namespace {

struct Run {
	const Index &ix;
	vector<string> *explain;
	string err;
	vector<u64> toks;                  // the token elements, in document order
	vector<string> names;              // their names (local)
	map<string, vector<string>> vals;  // per attribute: each token's value (form: inherited, see inherits)
	TextReader tr;
	Run ( const Index &i, vector<string> *e ) : ix(i), explain(e), tr(i) {}

	// TEITOK's form chain: a token without @nform has its fform, without @fform its form, without @form its text
	static string inherits ( const string &att ) {
		if ( att == "form" ) return "#text";
		if ( att == "fform" ) return "form";
		if ( att == "nform" ) return "fform";
		return "";
	}

	bool fail ( const string &m ) { if ( err.empty() ) err = m; return false; }
	void say ( const string &m ) { if ( explain ) explain->push_back(m); }

	bool tokens ( const vector<string> &want ) {
		vector<string> ns = want;
		if ( ns.empty() ) {
			ns = { "tok" };
			if ( ix.ids_local("tok").empty() ) ns = { "w", "pc" };
		};
		for ( auto &n : ns ) for ( u64 g : ix.ids_local(n) ) ix.byname[g].all(toks);
		sort(toks.begin(), toks.end());
		toks.erase(unique(toks.begin(), toks.end()), toks.end());
		names = ns;
		if ( toks.empty() ) {
			string l;
			for ( auto &n : ns ) l += ( l.empty() ? "" : ", " ) + n;
			return fail("the document has no token elements (" + l + "); name them with --tokens=NAME,…");
		};
		string l;
		for ( auto &n : ns ) l += ( l.empty() ? "" : "," ) + n;
		say("tokens: " + to_string(toks.size()) + " elements " + l);
		return true;
	}

	// each token's value of ATT; a form attribute the token lacks is the one it inherits (cql.hpp)
	const vector<string> *values ( const string &att ) {
		auto found = vals.find(att);
		if ( found != vals.end() ) return &found->second;
		const string fb = inherits(att);
		const vector<string> *up = nullptr;
		if ( !fb.empty() && fb != "#text" && !( up = values(fb) ) ) return nullptr;
		vector<string> &v = vals[att];
		v.resize(toks.size());
		StartTag t;
		for ( size_t i = 0; i < toks.size(); i++ ) {
			if ( !parse_starttag(ix.starttag(toks[i]), t, err) ) return nullptr;
			bool has = false;
			for ( auto &kv : t.atts ) if ( kv.first == att ) { v[i] = kv.second; has = true; break; };
			if ( has || fb.empty() ) continue;
			if ( up ) v[i] = (*up)[i];
			else if ( !tr.element(toks[i], v[i], err) ) return nullptr;
		};
		return &v;
	}

	// a complete value index on ATT for every token name, or none
	bool indexes ( const string &att, vector<const ValueIndex *> &out ) {
		for ( auto &n : names ) {
			if ( ix.ids_local(n).empty() ) continue;
			const ValueIndex *vi = ix.index_for(IndexEntry::VALUE, n, att);
			if ( !vi || !ix.complete(vi) ) return false;
			if ( find(out.begin(), out.end(), vi) == out.end() ) out.push_back(vi);
		};
		return !out.empty();
	}

	// the token numbers of elements ELS (ascending), set in FLAGS
	void mark ( const vector<u64> &els, vector<char> &flags ) {
		size_t j = 0;
		for ( u64 e : els ) {
			while ( j < toks.size() && toks[j] < e ) j++;
			if ( j < toks.size() && toks[j] == e ) flags[j] = 1;
		};
	}

	bool cmp ( const CqlCond &c, vector<char> &flags ) {
		ValueMatcher m;
		if ( !m.compile(c.val, err) ) return false;
		string what = "[" + c.att + ( c.ne ? "!=" : "=" ) + ( c.val.slash ? "/" + c.val.text + "/" : "\"" + c.val.text + "\"" ) + "]: " + m.how();
		flags.assign(toks.size(), 0);
		vector<const ValueIndex *> vis;
		if ( indexes(c.att, vis) ) {
			u64 nv = 0;
			for ( const ValueIndex *vi : vis ) {
				vector<u64> gs, els;
				m.select(vi->vals, gs);
				nv += gs.size();
				for ( u64 g : gs ) vi->lists[g].all(els);
				sort(els.begin(), els.end());
				mark(els, flags);
			};
			// the tokens without the attribute: the inherited value, else the empty value
			const string fb = inherits(c.att);
			vector<size_t> lack;
			for ( size_t i = 0; i < toks.size(); i++ ) {
				bool has = false;
				for ( const ValueIndex *vi : vis ) if ( ix.holders(vi)[toks[i]] ) { has = true; break; };
				if ( !has ) lack.push_back(i);
			};
			if ( fb.empty() ) { if ( m("") ) for ( size_t i : lack ) flags[i] = 1; }
			else if ( !lack.empty() ) {
				const vector<string> *v = values(fb == "#text" ? c.att : fb);
				if ( !v ) return false;
				for ( size_t i : lack ) flags[i] = m((*v)[i]) ? 1 : 0;
			};
			say(what + ", from the value index (" + to_string(nv) + " matching values)" + ( fb.empty() || lack.empty() ? string() : ", " + to_string(lack.size()) + " tokens without @" + c.att + " from " + ( fb == "#text" ? string("their text") : "@" + fb ) ));
		} else {
			const vector<string> *v = values(c.att);
			if ( !v ) return false;
			unordered_map<string, char> seen;
			for ( size_t i = 0; i < toks.size(); i++ ) {
				auto it = seen.find((*v)[i]);
				if ( it == seen.end() ) it = seen.emplace((*v)[i], m((*v)[i]) ? 1 : 0).first;
				flags[i] = it->second;
			};
			say(what + ", from the tokens (" + to_string(seen.size()) + " distinct values)");
		};
		if ( c.ne ) for ( auto &f : flags ) f = !f;
		return true;
	}

	bool cond ( const CqlCond &c, vector<char> &flags ) {
		switch ( c.kind ) {
			case CqlCond::ANY: flags.assign(toks.size(), 1); return true;
			case CqlCond::CMP: return cmp(c, flags);
			case CqlCond::NOT: if ( !cond(c.kids[0], flags) ) return false; for ( auto &f : flags ) f = !f; return true;
			default: {
				bool both = c.kind == CqlCond::AND;
				if ( !cond(c.kids[0], flags) ) return false;
				for ( size_t k = 1; k < c.kids.size(); k++ ) {
					vector<char> f;
					if ( !cond(c.kids[k], f) ) return false;
					for ( size_t i = 0; i < flags.size(); i++ ) flags[i] = both ? ( flags[i] && f[i] ) : ( flags[i] || f[i] );
				};
				return true;
			};
		};
	}
};

// the ends (token numbers, exclusive) of the matches of query tokens K… from token POS
void ends ( const vector<vector<char>> &fl, const vector<CqlToken> &qt, size_t k, size_t pos, size_t n, set<size_t> &out ) {
	if ( k == qt.size() ) { out.insert(pos); return; };
	const vector<char> &f = fl[k];
	size_t p = pos;
	for ( unsigned c = 0; c <= qt[k].max; c++ ) {
		if ( c >= qt[k].min ) ends(fl, qt, k + 1, p, n, out);
		if ( c == qt[k].max || p >= n || !f[p] ) break;
		p++;
	};
}

}

bool run_cql ( const Index &ix, const CqlQuery &q, const vector<string> &tokens, u64 limit, vector<CqlMatch> &out, string &err, vector<string> *explain, vector<u64> *toklist ) {
	out.clear();
	Run r(ix, explain);
	if ( !r.tokens(tokens) ) { err = r.err; return false; };
	if ( toklist ) *toklist = r.toks;
	size_t n = r.toks.size();
	vector<vector<char>> flags(q.toks.size());
	for ( size_t k = 0; k < q.toks.size(); k++ ) if ( !r.cond(q.toks[k].cond, flags[k]) ) { err = r.err; return false; };
	vector<u64> wids;
	if ( !q.within.empty() ) {
		wids = ix.ids_local(q.within);
		if ( wids.empty() ) { err = "the document has no element " + q.within + " for within"; return false; };
	};
	auto inside = [&] ( u64 first, u64 last ) {
		for ( u64 a = ix.parent_of(first); a != Index::NONE; a = ix.parent_of(a) )
			if ( find(wids.begin(), wids.end(), ix.name[a]) != wids.end() && last <= a + ix.size[a] ) return true;
		return false;
	};
	bool firstneeded = q.toks[0].min > 0;
	for ( size_t i = 0; i < n; i++ ) {
		if ( firstneeded && !flags[0][i] ) continue;   // the first query token takes this token
		if ( q.single() ) {
			if ( !wids.empty() && !inside(r.toks[i], r.toks[i]) ) continue;
			out.push_back(CqlMatch{r.toks[i], r.toks[i]});
			if ( limit && out.size() >= limit ) return true;
			continue;
		};
		set<size_t> es;
		ends(flags, q.toks, 0, i, n, es);
		for ( size_t e : es ) {
			if ( e <= i ) continue;   // an empty match is not a hit
			u64 first = r.toks[i], last = r.toks[e - 1];
			if ( !wids.empty() && !inside(first, last) ) continue;
			out.push_back(CqlMatch{first, last});
			if ( limit && out.size() >= limit ) return true;
		};
	};
	if ( !r.err.empty() ) { err = r.err; return false; };
	return true;
}

}
