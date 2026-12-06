// xmlindexer — CQL-light: matching one value, by the cheapest exact step (the rule, as pando's: a regular expression
// only where one is needed)
//   1. no regex characters: the literal (one lookup in a sorted value table);
//   2. no repetition (alternation, classes, ?, {m,n}): the strings it matches, expanded (a few lookups), at most 64;
//   3. a literal prefix: the range of the sorted table that starts with it (".*" after it: every value there);
//   4. else the regex, once per distinct value, after a literal every match must contain.
// Regular expressions are ECMAScript (std::wregex) over code points, so "." is one character, also outside ASCII.
#pragma once
#include "cql.hpp"
#include <memory>
#include <regex>
#include <string>
#include <string_view>
#include <vector>

namespace xmlindexer {

class ValueMatcher {
public:
	bool compile ( const CqlValue &v, std::string &err );
	bool operator() ( std::string_view v ) const;
	// the indexes of the values of the sorted table VALS that match, ascending
	void select ( const Strings &vals, std::vector<u64> &out ) const;
	std::string how () const;   // the step taken, for --explain

private:
	enum Mode { EXACT, SET, PREFIX, CONTAINS, REGEX } mode = EXACT;
	std::string lit;                  // EXACT, CONTAINS: the literal; PREFIX: the prefix
	std::vector<std::string> set;     // SET: sorted
	bool rest_any = false;            // PREFIX: the pattern is PREFIX.* (no regex needed)
	std::string required;             // REGEX, PREFIX: a literal every match contains ("" = none)
	bool search = false;              // /…/: anywhere in the value
	std::shared_ptr<std::wregex> re;
	bool regex_ok ( std::string_view v ) const;
};

}
