// xmlindexer — XPath 1.0's values (see xpath_values.hpp)
#include "xpath_values.hpp"
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace std;

namespace xmlindexer {

namespace {

// the UTF-8 characters of S, each as its bytes
vector<string> chars ( const string &s ) {
	vector<string> out;
	for ( size_t i = 0; i < s.size(); ) {
		unsigned char c = (unsigned char)s[i];
		size_t n = c < 0x80 ? 1 : ( c >> 5 ) == 6 ? 2 : ( c >> 4 ) == 14 ? 3 : ( c >> 3 ) == 30 ? 4 : 1;
		if ( i + n > s.size() ) n = s.size() - i;
		out.push_back(s.substr(i, n));
		i += n;
	};
	return out;
}

bool xml_space ( char c ) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

}

double xpath_number ( const string &s ) {
	size_t i = 0, n = s.size();
	while ( i < n && xml_space(s[i]) ) i++;
	size_t b = i;
	if ( i < n && s[i] == '-' ) i++;
	size_t d = 0;
	while ( i < n && isdigit((unsigned char)s[i]) ) { i++; d++; };
	if ( i < n && s[i] == '.' ) { i++; while ( i < n && isdigit((unsigned char)s[i]) ) { i++; d++; }; };
	size_t e = i;
	while ( i < n && xml_space(s[i]) ) i++;
	if ( d == 0 || i != n ) return NAN;
	return strtod(s.substr(b, e - b).c_str(), nullptr);
}

string xpath_numstr ( double d ) {
	if ( std::isnan(d) ) return "NaN";
	if ( std::isinf(d) ) return d > 0 ? "Infinity" : "-Infinity";
	if ( d == 0 ) return "0";
	char b[400];
	if ( d == floor(d) && fabs(d) < 1e15 ) { snprintf(b, sizeof b, "%.0f", d); return b; };
	// the shortest decimal that reads back as D, written without an exponent
	int p = 1;
	for ( ; p <= 17; p++ ) { snprintf(b, sizeof b, "%.*g", p, d); if ( strtod(b, nullptr) == d ) break; };
	string s = b;
	if ( s.find('e') == string::npos ) return s;
	int exp10 = (int)floor(log10(fabs(d)));
	int decimals = p - 1 - exp10;
	if ( decimals < 0 ) decimals = 0;
	snprintf(b, sizeof b, "%.*f", decimals, d);
	s = b;
	if ( s.find('.') != string::npos ) { while ( s.back() == '0' ) s.pop_back(); if ( s.back() == '.' ) s.pop_back(); };
	return s;
}

size_t xf_length ( const string &s ) { return chars(s).size(); }

string xf_normalize ( const string &s ) {
	string out;
	bool gap = false;
	for ( char c : s ) {
		if ( xml_space(c) ) { gap = !out.empty(); continue; };
		if ( gap ) out += ' ';
		gap = false;
		out += c;
	};
	return out;
}

string xf_substring ( const string &s, double start, bool haslen, double len ) {
	// the characters at positions p (from 1) with round(start) <= p < round(start) + round(len)
	vector<string> cs = chars(s);
	double from = xf_round(start), to = haslen ? from + xf_round(len) : INFINITY;
	string out;
	for ( size_t i = 0; i < cs.size(); i++ ) {
		double p = (double)( i + 1 );
		if ( p >= from && p < to ) out += cs[i];   // NaN compares false: nothing
	};
	return out;
}

string xf_before ( const string &s, const string &t ) {
	size_t p = s.find(t);
	return p == string::npos ? "" : s.substr(0, p);
}

string xf_after ( const string &s, const string &t ) {
	size_t p = s.find(t);
	return p == string::npos ? "" : s.substr(p + t.size());
}

string xf_translate ( const string &s, const string &from, const string &to ) {
	vector<string> f = chars(from), t = chars(to);
	string out;
	for ( const string &c : chars(s) ) {
		size_t k = 0;
		while ( k < f.size() && f[k] != c ) k++;
		if ( k == f.size() ) out += c;            // not in FROM: kept
		else if ( k < t.size() ) out += t[k];     // replaced; beyond TO's length: removed
	};
	return out;
}

double xf_round ( double d ) {
	if ( std::isnan(d) || std::isinf(d) ) return d;
	if ( d < 0 && d >= -0.5 ) return -0.0;
	return floor(d + 0.5);
}

}
