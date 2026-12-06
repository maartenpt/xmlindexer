// xmlindexer — CQL-light: the parser (see cql.hpp)
//
//   query  := token+ [ "within" NAME ] [ ";" ]
//   token  := ( "[" [ or ] "]" | VALUE ) [ "?" | "{" m "}" | "{" m "," n "}" ]
//   or     := and ( "|" and )*        and := not ( "&" not )*
//   not    := "!" not | "(" or ")" | ATT ( "=" | "!=" ) VALUE
//   VALUE  := "…" | '…' | /…/
#include "cql.hpp"
#include <cctype>

using namespace std;

namespace xmlindexer {

namespace {

struct P {
	const string &s;
	size_t i = 0;
	string err;
	explicit P ( const string &src ) : s(src) {}
	void ws () { while ( i < s.size() && isspace((unsigned char)s[i]) ) i++; }
	bool end () { ws(); return i >= s.size(); }
	char peek () { ws(); return i < s.size() ? s[i] : 0; }
	bool sym ( const string &t ) { ws(); if ( s.compare(i, t.size(), t) == 0 ) { i += t.size(); return true; }; return false; }
	bool fail ( const string &m ) { if ( err.empty() ) err = m + " at position " + to_string(i + 1) + " of '" + s + "'"; return false; }
	static bool namechar ( char c ) { return isalnum((unsigned char)c) || c == '_' || c == '-' || c == '.' || c == ':' || ( c & 0x80 ); }
	string name () { ws(); size_t j = i; while ( j < s.size() && namechar(s[j]) ) j++; string n = s.substr(i, j - i); i = j; return n; }
	bool number ( unsigned &out ) {
		ws();
		size_t j = i;
		while ( j < s.size() && isdigit((unsigned char)s[j]) ) j++;
		if ( j == i || j - i > 6 ) return false;
		out = (unsigned)stoul(s.substr(i, j - i));
		i = j;
		return true;
	}

	// "…", '…' or /…/: the text as written (escapes kept), up to the closing character that is not escaped
	bool value ( CqlValue &v ) {
		char q = peek();
		if ( q != '"' && q != '\'' && q != '/' ) return fail("expected a value (\"…\" or /…/)");
		size_t j = ++i;
		while ( j < s.size() && s[j] != q ) j += s[j] == '\\' ? 2 : 1;
		if ( j >= s.size() ) return fail(string("the value has no closing ") + q);
		v.text = s.substr(i, j - i);
		v.slash = q == '/';
		i = j + 1;
		if ( peek() == '%' ) return fail("%c and %d (case and diacritics) are not supported here (pando answers them)");
		return true;
	}

	bool cmp ( CqlCond &c ) {
		size_t at = ( ws(), i );
		string a = name();
		if ( a.empty() ) return fail("expected an attribute name");
		if ( peek() == ':' || ( a.find(':') != string::npos && a.find(':') == a.size() - 1 ) ) return fail("named tokens (a:[…]) are not supported here");
		c.kind = CqlCond::CMP;
		c.att = a == "word" ? string("form") : a;   // word is the form (cql.hpp)
		if ( sym("!=") ) c.ne = true;
		else if ( sym("=") ) c.ne = false;
		else if ( peek() == '<' || peek() == '>' ) { i = at; return fail("comparisons with < and > are not supported here: = and != are"); }
		else return fail("expected = or != after " + a);
		return value(c.val);
	}
	bool unary ( CqlCond &c ) {
		if ( sym("!") ) {
			c.kind = CqlCond::NOT;
			c.kids.resize(1);
			return unary(c.kids[0]);
		};
		if ( sym("(") ) {
			if ( !alt(c) ) return false;
			if ( !sym(")") ) return fail("expected )");
			return true;
		};
		return cmp(c);
	}
	bool both ( CqlCond &c ) {
		CqlCond first;
		if ( !unary(first) ) return false;
		if ( peek() != '&' ) { c = std::move(first); return true; };
		c.kind = CqlCond::AND;
		c.kids.push_back(std::move(first));
		while ( sym("&") ) { c.kids.emplace_back(); if ( !unary(c.kids.back()) ) return false; };
		return true;
	}
	bool alt ( CqlCond &c ) {
		CqlCond first;
		if ( !both(first) ) return false;
		if ( peek() != '|' ) { c = std::move(first); return true; };
		c.kind = CqlCond::OR;
		c.kids.push_back(std::move(first));
		while ( sym("|") ) { c.kids.emplace_back(); if ( !both(c.kids.back()) ) return false; };
		return true;
	}

	bool quant ( CqlToken &t ) {
		ws();
		if ( sym("?") ) { t.min = 0; t.max = 1; return true; };
		if ( peek() == '*' || peek() == '+' ) return fail("unbounded repetition (* and +) is not supported here: give a maximum, as in {0,5}");
		if ( !sym("{") ) return true;
		if ( !number(t.min) ) return fail("expected a number after {");
		t.max = t.min;
		if ( sym(",") ) {
			if ( peek() == '}' ) return fail("unbounded repetition ({m,}) is not supported here: give a maximum, as in {m,n}");
			if ( !number(t.max) ) return fail("expected a number after ,");
		};
		if ( !sym("}") ) return fail("expected }");
		if ( t.max < t.min ) return fail("the maximum is below the minimum");
		if ( t.max > 100 ) return fail("a repetition of at most 100 is supported");
		return true;
	}

	bool token ( CqlToken &t ) {
		char c = peek();
		if ( c == '"' || c == '\'' || c == '/' ) {
			t.cond.kind = CqlCond::CMP;
			t.cond.att = "form";
			if ( !value(t.cond.val) ) return false;
		} else if ( sym("[") ) {
			if ( !sym("]") ) {
				if ( !alt(t.cond) ) return false;
				if ( !sym("]") ) return fail("expected ]");
			};
			if ( peek() == '%' ) return fail("%c and %d (case and diacritics) are not supported here (pando answers them)");
		} else if ( c == '<' ) return fail("structures (<s>, </s>) are not supported here: use within");
		else return fail("expected a token ([…] or \"…\")");
		return quant(t);
	}
};

}

bool parse_cql ( const string &text, CqlQuery &q, string &err ) {
	q = CqlQuery();
	P p(text);
	while ( !p.end() ) {
		size_t at = p.i;
		string w = p.name();
		if ( w == "within" ) {
			q.within = p.name();
			if ( q.within.empty() ) { p.fail("expected an element name after within"); break; };
			if ( p.peek() == '=' || p.peek() == '!' ) { p.fail("within takes an element name only (within s)"); break; };
			string more = ( p.ws(), p.name() );
			if ( more == "having" || more == "containing" ) { p.fail("having and containing are not supported here"); break; };
			p.i -= more.size();
			p.sym(";");
			if ( !p.end() ) p.fail("unexpected text after within " + q.within);
			break;
		};
		if ( !w.empty() && ( w.back() == ':' || p.peek() == ':' ) ) { p.i = at; p.fail("named tokens (a:[…]) are not supported here"); break; };
		if ( w == "containing" || w == "not" ) { p.i = at; p.fail(w + " is not supported here"); break; };
		p.i = at;
		if ( p.sym("::") ) { p.i = at; p.fail("global conditions (::) are not supported here"); break; };
		if ( p.sym(";") ) { if ( !p.end() ) p.fail("one query only"); break; };
		q.toks.emplace_back();
		if ( !p.token(q.toks.back()) ) break;
	};
	if ( !p.err.empty() ) { err = p.err; return false; };
	if ( q.toks.empty() ) { err = "expected at least one token ([…] or \"…\")"; return false; };
	unsigned minlen = 0;
	for ( auto &t : q.toks ) minlen += t.min;
	bool anyvar = false;
	for ( auto &t : q.toks ) if ( t.min != t.max ) anyvar = true;
	if ( !minlen && !anyvar ) { err = "the query matches no tokens"; return false; };
	return true;
}

}
