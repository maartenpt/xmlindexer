// xmlindexer — planning and answering a query (see query.hpp)
//
// 0. Each step's name is resolved to a set of stored element names: by local name (default: namespaces ignored), or
//    strictly ({uri}local, with prefixes bound as in XPath). Attribute names in tests are resolved the same way to
//    the names as written in the document.
// 1. The path summary gives, per step, the path nodes that match the steps up to it (names and axes only) and how
//    many elements lie on them: an exact count for the structure, before any attribute test.
// 2. A step's estimate is the smaller of that count and the length of a usable index list: a value index for an
//    "=" test, a presence index for an "[@att]" test.
// 3. The step with the smallest estimate is the anchor. Its candidates come from that list (or from its names'
//    lists), are filtered by the step's tests, and checked upwards against the steps before it (through parents, or
//    by the path summary alone when those steps have no tests).
// 4. From the anchor down, each next step takes the elements of its names inside the current elements' descendant
//    ranges (element e's descendants are e+1 .. e+size), or, when that is cheaper, walks its own index list and
//    keeps the members below a current element.
// 5. Attribute tests no index can answer read the attribute from the element's start tag (expat).
#include "query.hpp"
#include "definition.hpp"
#include "starttag.hpp"
#include <algorithm>
#include <set>
#include <unordered_map>
#include <unordered_set>

using namespace std;

namespace xmlindexer {

namespace {

static const string XMLNS_URI = "http://www.w3.org/XML/1998/namespace";

struct Planner {
	const Index &ix;
	vector<Step> steps;                      // with attribute names resolved to the names as written
	Explain *ex;
	string err;
	vector<char> any;                        // per step: any element name
	vector<vector<u64>> ids;                 // per step: the element name ids it matches
	vector<vector<char>> namein;             // per step: name id → matches
	vector<vector<char>> onpath;             // per step: path nodes that match the steps up to it
	vector<u64> structural;                  // per step: elements on those path nodes
	unordered_map<u64, StartTag> tags;
	u64 parsed = 0;
	unsigned maxlen = 200;

	Planner ( const Index &i, const vector<Step> &s, Explain *e ) : ix(i), steps(s), ex(e) {
		size_t p = ix.definition.find("maxlen ");
		if ( p != string::npos ) maxlen = (unsigned)strtoul(ix.definition.c_str() + p + 7, nullptr, 10);
	}

	// ---- names ------------------------------------------------------------------------------------------------

	map<string, string> defprefixes;
	bool defprefixes_read = false;

	// the namespace a prefix stands for (strict mode): --ns, else the document's own declaration, else (for a prefix
	// the document does not declare) --default-prefix, else the index definition's prefix lines; false when none
	// of these binds it, or the document's declarations are ambiguous
	bool uri_for ( const string &prefix, const Namespaces &nso, string &uri ) {
		if ( prefix == "xml" ) { uri = XMLNS_URI; return true; };
		auto b = nso.bind.find(prefix);
		if ( b != nso.bind.end() ) { uri = b->second; return declared(uri, "--ns " + prefix + "=" + uri); };
		// the document's own declaration of the prefix
		auto r = ix.ns.equal_range(prefix);
		set<string> uris;
		for ( auto it = r.first; it != r.second; ++it ) uris.insert(it->second);
		if ( uris.size() == 1 ) { uri = *uris.begin(); return true; };
		// --default-prefix: a prefix the document does not declare stands for its default namespace
		if ( uris.empty() && !nso.default_prefix.empty() && prefix == nso.default_prefix ) {
			auto d = ix.ns.equal_range("");
			set<string> dflt;
			for ( auto it = d.first; it != d.second; ++it ) dflt.insert(it->second);
			if ( dflt.size() == 1 ) { uri = *dflt.begin(); return true; };
			err = "--default-prefix=" + prefix + ": " + ( dflt.empty() ? "the document has no default namespace (xmlns=\"…\")"
				: "the document declares several default namespaces: give --ns " + prefix + "=URI" ) + declarations();
			return false;
		};
		// the index's definition (a package such as tei, or a prefix line)
		if ( uris.empty() ) {
			if ( !defprefixes_read ) { defprefixes = definition_prefixes(ix.definition); defprefixes_read = true; };
			auto dp = defprefixes.find(prefix);
			if ( dp != defprefixes.end() ) { uri = dp->second; return declared(uri, "prefix " + prefix + "=" + uri + " from the index definition"); };
		};
		err = uris.empty() ? "prefix '" + prefix + "' is not bound: give --ns " + prefix + "=URI, or --default-prefix=" + prefix + " for the document's default namespace"
			: "prefix '" + prefix + "' is bound to several namespaces in the document: give --ns " + prefix + "=URI";
		err += declarations();
		return false;
	}

	// what the document declares, for messages: "; the document declares: tei=URI, (default)=URI"
	string declarations () {
		string out;
		for ( auto &d : ix.ns ) out += ( out.empty() ? "" : ", " ) + ( d.first.empty() ? string("(default)") : d.first ) + "=" + d.second;
		return out.empty() ? "; the document declares no namespaces" : "; the document declares: " + out;
	}

	// a URI the user typed must be one the document uses, so that a typo is an error, not an empty answer
	bool declared ( const string &uri, const string &given ) {
		for ( auto &d : ix.ns ) if ( d.second == uri ) return true;
		for ( u64 g = 0; g < ix.names.size(); g++ ) if ( Index::uri_of(ix.names[g]) == uri ) return true;
		err = "namespace '" + uri + "' (" + given + ") does not occur in this document" + declarations();
		return false;
	}

	bool resolve ( const Namespaces *nso ) {
		u64 nn = ix.names.size();
		for ( Step &st : steps ) {
			vector<u64> m;
			bool all = false;
			if ( !nso || !nso->strict || st.prefix == "*" || ( st.name == "*" && st.prefix.empty() ) ) {
				// XPath: * is any element in any namespace; *:x any namespace; only p:* and p:x are bound
				if ( st.name == "*" ) all = true; else m = ix.ids_local(st.name);
			} else {
				if ( !ix.ns_aware ) { err = "the document uses an undeclared prefix, so it was indexed without namespaces: namespace-aware queries are not possible"; return false; };
				string uri;
				if ( st.prefix.empty() ) { uri = nso->default_uri; if ( !uri.empty() && !declared(uri, "--default-ns=" + uri) ) return false; }
				else if ( !uri_for(st.prefix, *nso, uri) ) return false;
				for ( u64 g = 0; g < nn; g++ ) {
					string_view n = ix.names[g];
					if ( Index::uri_of(n) == uri && ( st.name == "*" || Index::local_of(n) == st.name ) ) m.push_back(g);
				};
			};
			vector<char> in(nn, all ? 1 : 0);
			for ( u64 g : m ) in[g] = 1;
			any.push_back(all);
			ids.push_back(m);
			namein.push_back(in);
			// attribute names in tests: as written in the document
			if ( nso && nso->strict ) for ( Pred &p : st.preds ) if ( !resolve_att(p, *nso) ) return false;
		};
		return true;
	}

	// strict mode: the attribute name P.att (prefix:local, or local for no namespace) → the name as written here
	bool resolve_att ( Pred &p, const Namespaces &nso ) {
		size_t c = p.att.find(':');
		string prefix = c == string::npos ? "" : p.att.substr(0, c), local = c == string::npos ? p.att : p.att.substr(c + 1);
		string uri;
		if ( !prefix.empty() && !uri_for(prefix, nso, uri) ) return false;
		vector<string> written;
		for ( u64 a = 0; a < ix.attnames.size(); a++ ) {
			string w(ix.attnames[a]);
			size_t wc = w.find(':');
			string wp = wc == string::npos ? "" : w.substr(0, wc), wl = wc == string::npos ? w : w.substr(wc + 1);
			if ( wl != local ) continue;
			string wuri;
			if ( !wp.empty() ) { string saved = err; if ( !uri_for(wp, Namespaces(), wuri) ) { err = saved; continue; }; };
			if ( wuri == uri ) written.push_back(w);
		};
		if ( written.size() > 1 ) { err = "attribute " + p.att + " is written with several prefixes in this document"; return false; };
		p.att = written.empty() ? "\x01none" : written[0];   // none: the test can never hold
		return true;
	}

	// ---- the path summary ---------------------------------------------------------------------------------------

	void summary () {
		u64 np = ix.path_count.size();
		vector<vector<u64>> kids(np + 1);   // kids[0]: top nodes
		for ( u64 i = 0; i < np; i++ ) kids[ix.path_parent[i]].push_back(i);
		vector<char> prev(np + 1, 0);
		prev[0] = 1;
		for ( size_t k = 0; k < steps.size(); k++ ) {
			vector<char> cur(np, 0);
			vector<u64> stack;
			for ( u64 q = 0; q <= np; q++ ) if ( prev[q] ) for ( u64 c : kids[q] ) stack.push_back(c);
			while ( !stack.empty() ) {
				u64 c = stack.back(); stack.pop_back();
				if ( namein[k][ix.path_name[c]] ) cur[c] = 1;
				if ( steps[k].descendant ) for ( u64 g : kids[c + 1] ) stack.push_back(g);
			};
			u64 count = 0;
			vector<char> next(np + 1, 0);
			for ( u64 c = 0; c < np; c++ ) if ( cur[c] ) { count += ix.path_count[c]; next[c + 1] = 1; };
			onpath.push_back(cur);
			structural.push_back(count);
			prev = next;
		};
	}

	// ---- tests ------------------------------------------------------------------------------------------------

	string local ( u64 e ) const { return string(Index::local_of(ix.names[ix.name[e]])); }

	// index lookups use the definition's (local) element names
	const ValueIndex *value_index ( size_t k, const Pred &p ) const {
		if ( p.op == Pred::EXISTS || p.val.size() > maxlen ) return nullptr;
		return ix.index_for(IndexEntry::VALUE, single_local(k), p.att);
	}
	const ValueIndex *presence_index ( size_t k, const Pred &p ) const {
		return ix.index_for(IndexEntry::PRESENCE, single_local(k), p.att);
	}
	// the local name of step K when all its names share it, else "*"
	string single_local ( size_t k ) const { return any[k] || steps[k].name == "*" ? "*" : steps[k].name; }

	bool attr ( u64 e, const string &att, string_view &val ) {
		auto it = tags.find(e);
		if ( it == tags.end() ) {
			StartTag t;
			parsed++;
			if ( !parse_starttag(ix.starttag(e), t, err) ) return false;
			it = tags.emplace(e, std::move(t)).first;
		};
		for ( auto &a : it->second.atts ) if ( a.first == att ) { val = a.second; return true; };
		return false;
	}

	bool pred ( const Pred &p, u64 e ) {
		if ( ix.att_total(ix.name[e], p.att) == 0 ) return false;   // no element of this name has the attribute
		const string en = local(e);
		const ValueIndex *vi = ix.index_for(IndexEntry::VALUE, en, p.att);
		if ( p.op == Pred::EQ && vi && p.val.size() <= maxlen ) return vi->get(p.val).contains(e);
		if ( p.op == Pred::EXISTS ) {
			const ValueIndex *pi = ix.index_for(IndexEntry::PRESENCE, en, p.att);
			if ( pi ) return pi->carriers().contains(e);
			// a value index that holds every value knows who carries the attribute
			if ( vi && ix.complete(vi) ) return ix.holders(vi)[e];
		};
		if ( p.op == Pred::NE && vi && p.val.size() <= maxlen && vi->get(p.val).contains(e) ) return false;
		string_view v;
		bool has = attr(e, p.att, v);
		if ( p.op == Pred::EXISTS ) return has;
		if ( p.op == Pred::EQ ) return has && v == p.val;
		return has && v != p.val;   // XPath: @a != 'v' needs @a
	}

	bool matches ( size_t k, u64 e ) {
		if ( !namein[k][ix.name[e]] ) return false;
		if ( !onpath[k][ix.path[e]] ) return false;
		for ( const Pred &p : steps[k].preds ) { if ( !pred(p, e) ) return false; if ( !err.empty() ) return false; };
		return true;
	}

	bool tests_before ( size_t k ) const {
		for ( size_t j = 0; j < k; j++ ) if ( !steps[j].preds.empty() ) return true;
		return false;
	}

	bool up ( size_t k, u64 e ) {
		if ( k == 0 ) return steps[0].descendant || ix.parent_of(e) == Index::NONE;
		if ( steps[k].descendant ) {
			for ( u64 a = ix.parent_of(e); a != Index::NONE; a = ix.parent_of(a) ) if ( matches(k - 1, a) && up(k - 1, a) ) return true;
			return false;
		};
		u64 p = ix.parent_of(e);
		return p != Index::NONE && matches(k - 1, p) && up(k - 1, p);
	}

	pair<List, string> best_list ( size_t k ) {
		List best; string how; u64 cnt = Index::NONE;
		for ( const Pred &p : steps[k].preds ) {
			if ( p.op == Pred::EQ ) {
				if ( const ValueIndex *vi = value_index(k, p) ) {
					List l = vi->get(p.val);
					if ( l.count() < cnt ) { best = l; cnt = l.count(); how = vi->entry.line() + " = '" + p.val + "'"; };
				};
			} else if ( p.op == Pred::EXISTS ) {
				if ( const ValueIndex *pi = presence_index(k, p) ) {
					List l = pi->carriers();
					if ( l.count() < cnt ) { best = l; cnt = l.count(); how = pi->entry.line(); };
				};
			};
		};
		return make_pair(best, cnt == Index::NONE ? string() : how);
	}

	// the elements of step K's names in [LO, HI], ascending
	void named ( size_t k, u64 lo, u64 hi, vector<u64> &out ) {
		if ( any[k] ) { for ( u64 c = lo; c <= hi && c < ix.elements(); c++ ) out.push_back(c); return; };
		for ( u64 g : ids[k] ) ix.byname[g].range(lo, hi, out);
		if ( ids[k].size() > 1 ) sort(out.begin(), out.end());
	}

	string step_text ( size_t k ) const {
		return string(steps[k].descendant ? "//" : "/") + ( steps[k].prefix.empty() ? "" : steps[k].prefix + ":" ) + steps[k].name;
	}

	bool run ( u64 limit, vector<u64> &out, const Namespaces *nso ) {
		if ( !resolve(nso) ) return false;
		summary();
		size_t last = steps.size() - 1;
		for ( size_t k = 0; k <= last; k++ ) if ( structural[k] == 0 ) {
			if ( ex ) ex->add("step " + to_string(k + 1) + " (" + step_text(k) + "): not in the path summary, no results");
			return true;
		};
		size_t anchor = last;
		u64 best = Index::NONE;
		vector<pair<List, string>> lists;
		for ( size_t k = 0; k <= last; k++ ) {
			lists.push_back(best_list(k));
			u64 est = structural[k];
			if ( !lists[k].second.empty() && lists[k].first.count() < est ) est = lists[k].first.count();
			if ( ex ) ex->add("step " + to_string(k + 1) + " " + step_text(k) + ": " + to_string(structural[k]) + " on matching paths"
				+ ( lists[k].second.empty() ? "" : ", index " + lists[k].second + ": " + to_string(lists[k].first.count()) ));
			if ( est <= best ) { best = est; anchor = k; };
		};
		if ( ex ) ex->add("anchor: step " + to_string(anchor + 1) + " (estimate " + to_string(best) + ")");

		vector<u64> cur, cand;
		bool fromlist = !lists[anchor].second.empty() && lists[anchor].first.count() <= structural[anchor];
		if ( fromlist ) lists[anchor].first.all(cand);
		else if ( any[anchor] ) { for ( u64 e = 0; e < ix.elements(); e++ ) if ( onpath[anchor][ix.path[e]] ) cand.push_back(e); }
		else named(anchor, 0, ~0ULL, cand);
		bool check_up = tests_before(anchor);
		for ( u64 e : cand ) {
			if ( !matches(anchor, e) ) { if ( !err.empty() ) return false; continue; };
			if ( check_up && !up(anchor, e) ) { if ( !err.empty() ) return false; continue; };
			cur.push_back(e);
		};
		if ( ex ) ex->add("anchor candidates " + to_string(cand.size()) + " (" + ( fromlist ? "index list" : "name list" ) + "), kept " + to_string(cur.size())
			+ ( check_up ? " (ancestors checked)" : " (ancestors by path summary)" ));

		for ( size_t k = anchor + 1; k <= last && !cur.empty(); k++ ) {
			vector<u64> next;
			u64 span = 0;
			for ( u64 s : cur ) span += ix.size[s];
			bool walk_list = !lists[k].second.empty() && lists[k].first.count() * 4 < span;
			if ( walk_list ) {
				unordered_set<u64> in(cur.begin(), cur.end());
				vector<u64> l;
				lists[k].first.all(l);
				for ( u64 c : l ) {
					bool ok = false;
					if ( steps[k].descendant ) { for ( u64 a = ix.parent_of(c); a != Index::NONE && !ok; a = ix.parent_of(a) ) ok = in.count(a) > 0; }
					else { u64 p = ix.parent_of(c); ok = p != Index::NONE && in.count(p); };
					if ( ok && matches(k, c) ) next.push_back(c);
					if ( !err.empty() ) return false;
				};
			} else {
				for ( u64 s : cur ) {
					vector<u64> inside;
					named(k, s + 1, s + ix.size[s], inside);
					for ( u64 c : inside ) {
						if ( !steps[k].descendant && ix.parent_of(c) != s ) continue;
						if ( matches(k, c) ) next.push_back(c);
						if ( !err.empty() ) return false;
					};
				};
				sort(next.begin(), next.end());
				next.erase(unique(next.begin(), next.end()), next.end());
			};
			if ( ex ) ex->add("step " + to_string(k + 1) + ": " + to_string(next.size()) + ( walk_list ? " (walked index " + lists[k].second + ")" : " (descendant ranges, " + to_string(span) + " elements spanned)" ));
			cur.swap(next);
		};
		if ( ex ) ex->add("start tags parsed: " + to_string(parsed));
		if ( limit && cur.size() > limit ) cur.resize(limit);
		out = cur;
		return true;
	}
};

}

bool resolve_names ( const Index &ix, const string &prefix, const string &local, const Namespaces *nso, vector<char> &in, string &err ) {
	Step st;
	st.name = local;
	st.prefix = prefix;
	Planner p(ix, vector<Step>{st}, nullptr);
	if ( !p.resolve(nso) ) { err = p.err; return false; };
	in = p.namein[0];
	return true;
}

bool resolve_attribute ( const Index &ix, string &att, const Namespaces *nso, string &err ) {
	if ( !nso || !nso->strict ) return true;
	Planner p(ix, vector<Step>(), nullptr);
	Pred pr;
	pr.att = att;
	if ( !p.resolve_att(pr, *nso) ) { err = p.err; return false; };
	att = pr.att;
	return true;
}

bool run_query ( const Index &ix, const vector<Step> &steps, u64 limit, vector<u64> &out, string &err, Explain *ex, const Namespaces *nso ) {
	Planner p(ix, steps, ex);
	if ( !p.run(limit, out, nso) || !p.err.empty() ) { err = p.err; return false; };
	return true;
}

}
