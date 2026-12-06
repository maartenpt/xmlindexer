// xmlindexer — index definitions and the built-in packages (see definition.hpp)
#include "definition.hpp"
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

using namespace std;

namespace xmlindexer {

// The built-in packages. teitok covers what every TEITOK project uses; a project adds its own pattributes and
// sattributes in a definition file that starts with "package teitok" (TEITOK writes it from settings.xml).
static const map<string, const char *> PACKAGES = {
	{ "structure", "" },
	{ "tei",
		"value *@n *@type *@subtype *@corresp *@ref *@target *@who *@when *@sameAs *@xml:lang *@lang *@key\n"
		"presence *@facs *@rend\n"
		"prefix tei=http://www.tei-c.org/ns/1.0\n" },
	{ "teitok",
		"package tei\n"
		"value tok@form tok@nform tok@fform tok@lemma tok@pos tok@upos tok@xpos tok@feats tok@deprel tok@head\n"
		"value dtok@form dtok@nform dtok@fform dtok@lemma dtok@pos dtok@upos dtok@xpos dtok@feats dtok@deprel dtok@head\n"
		"value *@appid *@tuid\n"
		"presence *@bbox *@join *@start *@end\n" },
	{ "all", "value *@*\n" },
};

vector<string> package_names () {
	vector<string> res;
	for ( auto &p : PACKAGES ) res.push_back(p.first);
	return res;
}

const char *package_text ( const string &name ) {
	auto it = PACKAGES.find(name);
	return it == PACKAGES.end() ? nullptr : it->second;
}

string IndexEntry::line () const {
	const char *k = kind == VALUE ? "value" : kind == PRESENCE ? "presence" : "token";
	return string(k) + " " + elm + "@" + att;
}

static vector<string> words ( const string &s ) {
	vector<string> res;
	istringstream in(s);
	string w;
	while ( in >> w ) res.push_back(w);
	return res;
}

static bool target ( const string &w, IndexEntry &e, string &err ) {
	size_t at = w.find('@');
	if ( at == string::npos || at == 0 || at + 1 == w.size() ) { err = "expected ELEMENT@ATTRIBUTE, got '" + w + "'"; return false; };
	e.elm = w.substr(0, at);
	size_t c = e.elm.rfind(':');
	if ( c != string::npos ) e.elm = e.elm.substr(c + 1);   // element names are local names
	e.att = w.substr(at + 1);
	return true;
}

bool Definition::add_line ( const string &rawline, string &err ) {
	string line = rawline.substr(0, rawline.find('#'));
	vector<string> w = words(line);
	if ( w.empty() ) return true;
	string cmd = w[0];
	if ( cmd.find('@') != string::npos ) { w.insert(w.begin(), "value"); cmd = "value"; };   // bare ELM@ATT
	if ( cmd == "package" ) {
		for ( size_t i = 1; i < w.size(); i++ ) if ( !add_package(w[i], err) ) return false;
		return true;
	};
	if ( cmd == "maxlen" ) {
		if ( w.size() != 2 ) { err = "maxlen takes one number"; return false; };
		maxlen = (unsigned)strtoul(w[1].c_str(), nullptr, 10);
		return true;
	};
	if ( cmd == "prefix" ) {
		if ( w.size() < 2 ) { err = "prefix needs PREFIX=URI"; return false; };
		for ( size_t i = 1; i < w.size(); i++ ) {
			size_t eq = w[i].find('=');
			if ( eq == string::npos || eq == 0 || eq + 1 == w[i].size() || w[i].find(':') < eq ) { err = "expected PREFIX=URI, got '" + w[i] + "'"; return false; };
			prefixes[w[i].substr(0, eq)] = w[i].substr(eq + 1);
		};
		return true;
	};
	IndexEntry::Kind kind;
	bool exclude = false;
	if ( cmd == "value" ) kind = IndexEntry::VALUE;
	else if ( cmd == "presence" ) kind = IndexEntry::PRESENCE;
	else if ( cmd == "token" ) kind = IndexEntry::TOKEN;
	else if ( cmd == "exclude" ) { kind = IndexEntry::VALUE; exclude = true; }
	else { err = "unknown definition line: " + rawline; return false; };
	if ( w.size() < 2 ) { err = cmd + " needs ELEMENT@ATTRIBUTE"; return false; };
	for ( size_t i = 1; i < w.size(); i++ ) {
		IndexEntry e{kind, "", ""};
		if ( !target(w[i], e, err) ) return false;
		if ( exclude ) { excludes.push_back(e); continue; };
		bool dup = false;
		for ( auto &x : entries ) if ( x.kind == e.kind && x.elm == e.elm && x.att == e.att ) dup = true;
		if ( !dup ) entries.push_back(e);
	};
	return true;
}

bool Definition::add_file ( const string &path, string &err ) {
	ifstream in(path);
	if ( !in ) { err = "cannot read " + path; return false; };
	string line;
	int n = 0;
	while ( getline(in, line) ) {
		n++;
		if ( !add_line(line, err) ) { err = path + ":" + to_string(n) + ": " + err; return false; };
	};
	return true;
}

bool Definition::add_package ( const string &name, string &err ) {
	const char *txt = package_text(name);
	if ( !txt ) {
		err = "unknown package '" + name + "' (packages:";
		for ( auto &p : package_names() ) err += " " + p;
		err += ")";
		return false;
	};
	for ( auto &p : packages ) if ( p == name ) return true;
	packages.push_back(name);
	istringstream in(txt);
	string line;
	while ( getline(in, line) ) if ( !add_line(line, err) ) return false;
	return true;
}

bool Definition::excluded ( const string &e, const string &a ) const {
	if ( a == "id" || a == "xml:id" ) return false;   // ids are always indexed
	for ( auto &x : excludes ) if ( x.covers(e, a) ) return true;
	return false;
}

// Ids are part of the structure: looking an element up by id is the most common question (decided 2026-12-03)
void Definition::always () {
	for ( const char *att : { "id", "xml:id" } ) {
		bool have = false;
		for ( auto &x : entries ) if ( x.kind == IndexEntry::VALUE && x.elm == "*" && x.att == att ) have = true;
		if ( !have ) entries.insert(entries.begin(), IndexEntry{IndexEntry::VALUE, "*", att});
	};
	// an exclude cannot remove them: drop excludes that name them explicitly (exclude *@* keeps its effect elsewhere)
	excludes.erase(remove_if(excludes.begin(), excludes.end(), []( const IndexEntry &x ) { return x.att == "id" || x.att == "xml:id"; }), excludes.end());
}

string Definition::text () const {
	string out;
	for ( auto &p : packages ) out += "# package " + p + "\n";
	for ( auto &e : entries ) out += e.line() + "\n";
	for ( auto &e : excludes ) out += "exclude " + e.elm + "@" + e.att + "\n";
	out += "maxlen " + to_string(maxlen) + "\n";
	for ( auto &p : prefixes ) out += "prefix " + p.first + "=" + p.second + "\n";
	return out;
}

map<string, string> definition_prefixes ( const string &stored ) {
	Definition d;
	string err;
	istringstream in(stored);
	string line;
	while ( getline(in, line) ) {
		if ( line.rfind("# package ", 0) == 0 ) d.add_package(line.substr(10), err);
		else if ( line.rfind("prefix ", 0) == 0 ) d.add_line(line, err);
	};
	return d.prefixes;
}

}
