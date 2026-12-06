// xmlindexer — the lookup language: asking for elements by what they are, not by where they are
//
//   #ID                                     the element with @id or @xml:id ID
//   NAME#ID                                 the same, only an element NAME
//   select NAME|* [where COND (and COND)*] [in NAME|* [where …]] …
//   COND := ATT = VALUE | ATT != VALUE | ATT          VALUE: 'quoted', "quoted", or a bare word
//
// "in" means inside (descendant): select tok where lemma = London in s where id = s-5 is the tokens with that lemma in
// that sentence. Keywords are case-insensitive. Each lookup compiles to the planner's steps (an id to a union of the
// @id and the @xml:id test), so it is answered by the same index lookups as its XPath equivalent.
#include "query.hpp"
#include "xpath.hpp"
#include <algorithm>
#include <cctype>

using namespace std;

namespace xmlindexer {

namespace {

struct Lex {
	const string &s;
	size_t i = 0;
	explicit Lex ( const string &src ) : s(src) {}
	void ws () { while ( i < s.size() && isspace((unsigned char)s[i]) ) i++; }
	bool end () { ws(); return i >= s.size(); }
	static bool wordchar ( char c ) { return isalnum((unsigned char)c) || c == '_' || c == '-' || c == '.' || c == ':' || c == '*' || ( c & 0x80 ); }
	string peek_word () { ws(); size_t j = i; while ( j < s.size() && wordchar(s[j]) ) j++; return s.substr(i, j - i); }
	string word () { string w = peek_word(); i += w.size(); return w; }
	bool keyword ( const char *k ) {
		string w = peek_word(), l = w;
		transform(l.begin(), l.end(), l.begin(), ::tolower);
		if ( l != k ) return false;
		i += w.size();
		return true;
	}
	bool sym ( const string &t ) { ws(); if ( s.compare(i, t.size(), t) == 0 ) { i += t.size(); return true; }; return false; }
	bool value ( string &out ) {
		ws();
		if ( i < s.size() && ( s[i] == '\'' || s[i] == '"' ) ) {
			char q = s[i++];
			size_t e = s.find(q, i);
			if ( e == string::npos ) return false;
			out = s.substr(i, e - i);
			i = e + 1;
			return true;
		};
		size_t j = i;
		while ( j < s.size() && !isspace((unsigned char)s[j]) ) j++;
		out = s.substr(i, j - i);
		i = j;
		return !out.empty();
	}
	string where () { return "at position " + to_string(i + 1) + " of '" + s + "'"; }
};

Step named ( const string &nm ) {
	Step st;
	st.descendant = true;
	size_t c = nm.rfind(':');
	st.name = c == string::npos ? nm : nm.substr(c + 1);
	if ( c != string::npos ) st.prefix = nm.substr(0, c);
	return st;
}

// NAME#ID or #ID: two alternatives, @id and @xml:id
void by_id ( const string &nm, const string &id, vector<vector<Step>> &alts ) {
	for ( const char *att : { "id", "xml:id" } ) {
		Step st = named(nm.empty() ? "*" : nm);
		Pred p; p.att = att; p.op = Pred::EQ; p.val = id;
		st.preds.push_back(p);
		alts.push_back({ st });
	};
}

bool clause ( Lex &lx, Step &st, string &err ) {
	string nm = lx.word();
	if ( nm.empty() ) { err = "expected an element name or * " + lx.where(); return false; };
	st = named(nm);
	if ( !lx.keyword("where") ) return true;
	do {
		Pred p;
		p.att = lx.word();
		if ( p.att.empty() ) { err = "expected an attribute name " + lx.where(); return false; };
		if ( lx.sym("!=") ) p.op = Pred::NE;
		else if ( lx.sym("=") ) p.op = Pred::EQ;
		if ( p.op != Pred::EXISTS && !lx.value(p.val) ) { err = "expected a value " + lx.where(); return false; };
		st.preds.push_back(p);
	} while ( lx.keyword("and") );
	return true;
}

}

bool parse_lookup ( const string &text, vector<vector<Step>> &alts, string &err ) {
	alts.clear();
	Lex lx(text);
	lx.ws();
	// #ID and NAME#ID
	size_t hash = text.find('#');
	string lower = text.substr(lx.i);
	transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
	if ( hash != string::npos && lower.rfind("select", 0) != 0 ) {
		string nm = text.substr(lx.i, hash - lx.i), id = text.substr(hash + 1);
		while ( !id.empty() && isspace((unsigned char)id.back()) ) id.pop_back();
		while ( !nm.empty() && isspace((unsigned char)nm.back()) ) nm.pop_back();
		if ( id.empty() ) { err = "expected an id after #"; return false; };
		by_id(nm, id, alts);
		return true;
	};
	if ( !lx.keyword("select") ) { err = "a lookup is #ID, NAME#ID or select NAME [where …] [in NAME [where …]]"; return false; };
	vector<Step> chain;   // innermost first, as written
	Step st;
	if ( !clause(lx, st, err) ) return false;
	chain.push_back(st);
	while ( lx.keyword("in") ) {
		if ( !clause(lx, st, err) ) return false;
		chain.push_back(st);
	};
	if ( !lx.end() ) { err = "unexpected text " + lx.where(); return false; };
	reverse(chain.begin(), chain.end());   // outermost first, as the planner's steps
	alts.push_back(chain);
	return true;
}

bool parse_any ( const string &lang, const string &text, Query &q, string &err ) {
	q = Query();
	if ( lang == "xpath" ) {
		auto e = make_shared<Expr>();
		if ( !parse_xpath(text, *e, err) ) return false;
		if ( lower_xpath(*e, q.alts, err) ) return true;
		// not the planner's: the evaluator, if it covers it (its message is the one to give: it covers more)
		q.why = err;
		q.alts.clear();
		if ( !check_xpath(*e, err) ) return false;
		q.expr = e;
		q.elements = xpath_type(*e) == VType::NODES;
		return true;
	};
	if ( lang == "lookup" ) return parse_lookup(text, q.alts, err);
	err = "unknown query language '" + lang + "' (languages: xpath, lookup)";
	return false;
}

bool run_any ( const Index &ix, const Query &q, u64 limit, vector<u64> &out, string &err, Explain *ex, const Namespaces *nso ) {
	out.clear();
	if ( q.expr ) {
		if ( ex ) ex->add("evaluated step by step (the planner does not cover it: " + q.why + ")");
		if ( !eval_xpath(ix, *q.expr, nso, out, err, ex) ) return false;
		if ( limit && out.size() > limit ) out.resize(limit);
		return true;
	};
	const vector<vector<Step>> &alts = q.alts;
	for ( size_t a = 0; a < alts.size(); a++ ) {
		vector<u64> part;
		if ( ex && alts.size() > 1 ) ex->add("alternative " + to_string(a + 1) + " of " + to_string(alts.size()) + ":");
		if ( !run_query(ix, alts[a], 0, part, err, ex, nso) ) return false;
		out.insert(out.end(), part.begin(), part.end());
	};
	if ( alts.size() > 1 ) { sort(out.begin(), out.end()); out.erase(unique(out.begin(), out.end()), out.end()); };
	if ( limit && out.size() > limit ) out.resize(limit);
	return true;
}

}
