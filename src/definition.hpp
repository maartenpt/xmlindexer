// xmlindexer — index definitions: what is indexed beyond the always-built structure
//
// Always indexed, whatever the definition: the structure, and the values of @id and @xml:id (not excludable).
//
//   package  NAME                 start from a package (structure, tei, teitok, all)
//   value    ELM@ATT …            value index: attribute value → elements      (ELM or * ; ATT or *)
//   presence ELM@ATT …            presence index: the elements that carry ATT
//   token    ELM@ATT …            like value, but the value is split at whitespace and each token indexed
//   exclude  ELM@ATT …            never indexed, even when a package includes it
//   maxlen   N                    values longer than N bytes are not indexed (default 200)
//   prefix   P=URI …              in namespace-aware queries, P: stands for URI when the document does not declare
//                                 P itself (the tei package: prefix tei=http://www.tei-c.org/ns/1.0)
//
// '#' starts a comment. Lines are given in a file (--def), on the command line (--index='value tok@lemma', or just
// 'tok@lemma' for a value index), or come from a package. The resolved definition is stored in the index.
#pragma once
#include <string>
#include <map>
#include <vector>

namespace xmlindexer {

struct IndexEntry {
	enum Kind { VALUE, PRESENCE, TOKEN } kind;
	std::string elm;   // element local name, or "*"
	std::string att;   // attribute name as written, or "*" (resolved to real names when the index is written)
	std::string line () const;
	bool covers ( const std::string &e, const std::string &a ) const { return ( elm == "*" || elm == e ) && ( att == "*" || att == a ); }
};

struct Definition {
	std::vector<std::string> packages;
	std::vector<IndexEntry> entries;
	std::vector<IndexEntry> excludes;
	unsigned maxlen = 200;
	std::map<std::string, std::string> prefixes;   // prefix → namespace URI, for queries

	// Add one line (as in a definition file); false (and ERR) when it cannot be read
	bool add_line ( const std::string &line, std::string &err );
	bool add_file ( const std::string &path, std::string &err );
	bool add_package ( const std::string &name, std::string &err );
	bool excluded ( const std::string &e, const std::string &a ) const;
	// add what every index has: value indexes on *@id and *@xml:id (not excludable)
	void always ();
	// the definition as text, one line per entry (what is stored in the index)
	std::string text () const;
};

// The query prefixes of a stored definition (Index::definition): its prefix lines, and those of the packages it
// names ("# package tei"), so that an index built before a package gained a prefix still has it
std::map<std::string, std::string> definition_prefixes ( const std::string &stored );

// The names of the built-in packages, and their lines
std::vector<std::string> package_names ();
const char *package_text ( const std::string &name );

}
