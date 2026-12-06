// xmlindexer — CQL-light: matching one value (see cql_match.hpp)
#include "cql_match.hpp"
#include <algorithm>

using namespace std;

namespace xmlindexer {

namespace {

const string META = ".?*+[](){}|^$\\";

// UTF-8 to code points (a byte that is not valid UTF-8 stands for itself, as U+FFFD would lose it)
wstring widen ( string_view s ) {
	wstring w;
	w.reserve(s.size());
	for ( size_t i = 0; i < s.size(); ) {
		unsigned char c = s[i];
		unsigned n = c < 0x80 ? 0 : ( c >> 5 ) == 6 ? 1 : ( c >> 4 ) == 14 ? 2 : ( c >> 3 ) == 30 ? 3 : 9;
		if ( n == 9 || i + n >= s.size() + ( n ? 0 : 1 ) ) { w.push_back(c); i++; continue; };
		u64 cp = n == 0 ? c : n == 1 ? c & 0x1f : n == 2 ? c & 0x0f : c & 0x07;
		bool ok = true;
		for ( unsigned k = 1; k <= n; k++ ) { unsigned char d = s[i + k]; if ( ( d & 0xc0 ) != 0x80 ) { ok = false; break; }; cp = ( cp << 6 ) | ( d & 0x3f ); };
		if ( !ok ) { w.push_back(c); i++; continue; };
		w.push_back((wchar_t)cp);
		i += n + 1;
	};
	return w;
}

// whether the value is a regular expression: it has an unescaped regex character, and it is not one such character
// alone; else its literal (escapes removed)
bool literal_of ( const string &t, string &lit ) {
	if ( t.size() == 1 ) { lit = t; return true; };
	lit.clear();
	for ( size_t i = 0; i < t.size(); i++ ) {
		if ( t[i] == '\\' && i + 1 < t.size() ) { char n = t[i + 1]; if ( META.find(n) == string::npos ) return false; lit += n; i++; continue; };
		if ( META.find(t[i]) != string::npos ) return false;
		lit += t[i];
	};
	return true;
}

// Step 2: the strings a pattern without repetition matches. Literals, escapes of regex characters, classes of
// literal characters and ranges ([a-c]), groups with alternation, ? and {m}/{m,n} after an atom. Anything else
// (., \d, *, +, {m,}, ^, $, (?…), negated classes): not finite here (false).
struct Expand {
	const string &s;
	size_t i = 0;
	size_t cap;
	explicit Expand ( const string &p, size_t c ) : s(p), cap(c) {}
	static void cross ( vector<string> &a, const vector<string> &b ) {
		vector<string> r;
		for ( auto &x : a ) for ( auto &y : b ) r.push_back(x + y);
		a.swap(r);
	}
	// one UTF-8 character at I
	string utf8char () {
		size_t j = i + 1;
		while ( j < s.size() && ( (unsigned char)s[j] & 0xc0 ) == 0x80 ) j++;
		string c = s.substr(i, j - i);
		i = j;
		return c;
	}
	bool cls ( vector<string> &out ) {   // after '['
		if ( i < s.size() && s[i] == '^' ) return false;
		vector<string> chars;
		while ( i < s.size() && s[i] != ']' ) {
			string c;
			if ( s[i] == '\\' ) { if ( i + 1 >= s.size() || META.find(s[i + 1]) == string::npos ) return false; c = s.substr(i + 1, 1); i += 2; }
			else c = utf8char();
			if ( i + 1 < s.size() && s[i] == '-' && s[i + 1] != ']' ) {
				i++;
				string d = utf8char();
				if ( c.size() != 1 || d.size() != 1 || d[0] < c[0] || d[0] - c[0] > 40 ) return false;
				for ( char x = c[0]; x <= d[0]; x++ ) chars.push_back(string(1, x));
			} else chars.push_back(c);
			if ( chars.size() > cap ) return false;
		};
		if ( i >= s.size() ) return false;
		i++;
		out = chars;
		return true;
	}
	bool atom ( vector<string> &out ) {
		char c = s[i];
		if ( c == '(' ) {
			i++;
			if ( i < s.size() && s[i] == '?' ) return false;
			if ( !alt(out) || i >= s.size() || s[i] != ')' ) return false;
			i++;
			return true;
		};
		if ( c == '[' ) { i++; return cls(out); };
		if ( c == '\\' ) {
			if ( i + 1 >= s.size() || META.find(s[i + 1]) == string::npos ) return false;
			out = { s.substr(i + 1, 1) };
			i += 2;
			return true;
		};
		if ( META.find(c) != string::npos ) return false;
		out = { utf8char() };
		return true;
	}
	bool piece ( vector<string> &out ) {
		vector<string> a;
		if ( !atom(a) ) return false;
		unsigned lo = 1, hi = 1;
		if ( i < s.size() && s[i] == '?' ) { lo = 0; i++; }
		else if ( i < s.size() && s[i] == '{' ) {
			size_t j = s.find('}', i);
			if ( j == string::npos ) return false;
			string in = s.substr(i + 1, j - i - 1);
			size_t comma = in.find(',');
			try {
				if ( comma == string::npos ) lo = hi = (unsigned)stoul(in);
				else { if ( comma + 1 >= in.size() ) return false; lo = (unsigned)stoul(in.substr(0, comma)); hi = (unsigned)stoul(in.substr(comma + 1)); };
			} catch ( ... ) { return false; };
			if ( hi < lo || hi > 8 ) return false;
			i = j + 1;
		};
		if ( i < s.size() && ( s[i] == '*' || s[i] == '+' || s[i] == '?' || s[i] == '{' ) ) return false;
		out.clear();
		vector<string> run = { "" };
		for ( unsigned k = 0; k <= hi; k++ ) {
			if ( k >= lo ) { out.insert(out.end(), run.begin(), run.end()); if ( out.size() > cap ) return false; };
			if ( k < hi ) { cross(run, a); if ( run.size() > cap ) return false; };
		};
		return true;
	}
	bool seq ( vector<string> &out ) {
		out = { "" };
		while ( i < s.size() && s[i] != '|' && s[i] != ')' ) {
			vector<string> p;
			if ( !piece(p) ) return false;
			cross(out, p);
			if ( out.size() > cap ) return false;
		};
		return true;
	}
	bool alt ( vector<string> &out ) {
		if ( !seq(out) ) return false;
		while ( i < s.size() && s[i] == '|' ) {
			i++;
			vector<string> more;
			if ( !seq(more) ) return false;
			out.insert(out.end(), more.begin(), more.end());
			if ( out.size() > cap ) return false;
		};
		return true;
	}
	bool all ( vector<string> &out ) { return alt(out) && i == s.size(); }
};

// Step 3 (as pando's regex_literal_prefix): the literal every match starts with, for a pattern without alternation;
// a character made optional by *, ? or {0 is not part of it. REST_ANY: the pattern is that prefix and .*
string literal_prefix ( const string &p, bool &rest_any ) {
	rest_any = false;
	if ( p.find('|') != string::npos ) return "";
	string lit;
	for ( size_t i = 0; i < p.size(); i++ ) {
		char c = p[i];
		if ( c == '\\' && i + 1 < p.size() && META.find(p[i + 1]) != string::npos ) {
			if ( i + 2 < p.size() && ( p[i + 2] == '*' || p[i + 2] == '?' || p.compare(i + 2, 2, "{0") == 0 ) ) return lit;
			lit += p[i + 1]; i++; continue;
		};
		if ( META.find(c) != string::npos ) {
			if ( c == '*' || c == '?' || p.compare(i, 2, "{0") == 0 ) {
				while ( !lit.empty() && ( (unsigned char)lit.back() & 0xC0 ) == 0x80 ) lit.pop_back();
				if ( !lit.empty() ) lit.pop_back();
				return lit;
			};
			if ( c == '.' && i + 2 == p.size() && p[i + 1] == '*' ) rest_any = true;
			return lit;
		};
		lit += c;
	};
	return lit;
}

// Step 4's prefilter (as pando's regex_required_literal): the longest literal run at the top level of a pattern
// without alternation that every match contains
string required_literal ( const string &p ) {
	if ( p.find('|') != string::npos || p.find("(?") != string::npos ) return "";
	string best, run;
	auto flush = [&] { if ( run.size() > best.size() ) best = run; run.clear(); };
	int depth = 0;
	for ( size_t i = 0; i < p.size(); i++ ) {
		char c = p[i];
		if ( c == '\\' ) { flush(); i++; continue; };
		if ( c == '[' ) { flush(); size_t j = i + 1; if ( j < p.size() && p[j] == '^' ) j++; if ( j < p.size() && p[j] == ']' ) j++; while ( j < p.size() && p[j] != ']' ) { if ( p[j] == '\\' ) j++; j++; }; i = j; continue; };
		if ( c == '(' ) { flush(); depth++; continue; };
		if ( c == ')' ) { flush(); depth--; continue; };
		if ( depth > 0 ) continue;
		if ( c == '*' || c == '?' || c == '{' ) {
			// the character before is optional: not part of the run
			while ( !run.empty() && ( (unsigned char)run.back() & 0xC0 ) == 0x80 ) run.pop_back();
			if ( !run.empty() ) run.pop_back();
			flush();
			if ( c == '{' ) { size_t j = p.find('}', i); i = j == string::npos ? p.size() : j; };
			continue;
		};
		if ( META.find(c) != string::npos ) { flush(); continue; };
		run += c;
	};
	flush();
	return best;
}

}

bool ValueMatcher::compile ( const CqlValue &v, string &err ) {
	search = v.slash;
	string lit;
	if ( literal_of(v.text, lit) ) {
		mode = search ? CONTAINS : EXACT;
		this->lit = lit;
		return true;
	};
	if ( !search ) {
		Expand x(v.text, 64);
		vector<string> strs;
		if ( x.all(strs) ) {
			sort(strs.begin(), strs.end());
			strs.erase(unique(strs.begin(), strs.end()), strs.end());
			mode = SET;
			set = strs;
			return true;
		};
	};
	try { re = make_shared<wregex>(widen(v.text), regex::ECMAScript | regex::optimize); }
	catch ( const regex_error &e ) { err = "not a valid regular expression: " + v.text; return false; };
	required = required_literal(v.text);
	if ( !search ) {
		this->lit = literal_prefix(v.text, rest_any);
		if ( !this->lit.empty() ) { mode = PREFIX; return true; };
	};
	mode = REGEX;
	return true;
}

bool ValueMatcher::regex_ok ( string_view v ) const {
	if ( !required.empty() && v.find(required) == string_view::npos ) return false;
	wstring w = widen(v);
	return search ? regex_search(w, *re) : regex_match(w, *re);
}

bool ValueMatcher::operator() ( string_view v ) const {
	switch ( mode ) {
		case EXACT: return v == lit;
		case CONTAINS: return v.find(lit) != string_view::npos;
		case SET: return binary_search(set.begin(), set.end(), string(v));
		case PREFIX: return v.substr(0, lit.size()) == lit && ( rest_any || regex_ok(v) );
		default: return regex_ok(v);
	};
}

void ValueMatcher::select ( const Strings &vals, vector<u64> &out ) const {
	u64 n = vals.size();
	auto lower = [&] ( string_view k ) { u64 lo = 0, hi = n; while ( lo < hi ) { u64 m = ( lo + hi ) / 2; if ( vals[m] < k ) lo = m + 1; else hi = m; }; return lo; };
	switch ( mode ) {
		case EXACT: { long long g = vals.find(lit); if ( g >= 0 ) out.push_back((u64)g); return; };
		case SET: for ( auto &s : set ) { long long g = vals.find(s); if ( g >= 0 ) out.push_back((u64)g); }; sort(out.begin(), out.end()); return;
		case PREFIX:
			for ( u64 g = lower(lit); g < n && vals[g].substr(0, lit.size()) == lit; g++ ) if ( rest_any || regex_ok(vals[g]) ) out.push_back(g);
			return;
		default:
			for ( u64 g = 0; g < n; g++ ) if ( (*this)(vals[g]) ) out.push_back(g);
	};
}

string ValueMatcher::how () const {
	switch ( mode ) {
		case EXACT: return "a literal: one lookup";
		case CONTAINS: return "a literal anywhere in the value: a substring test";
		case SET: return "a pattern without repetition: " + to_string(set.size()) + " lookup" + ( set.size() == 1 ? "" : "s" );
		case PREFIX: return "a literal prefix '" + lit + "': a range of the sorted values" + ( rest_any ? "" : ", the regex on each" );
		default: return string("a regular expression on each distinct value") + ( required.empty() ? "" : " (those containing '" + required + "')" );
	};
}

}
