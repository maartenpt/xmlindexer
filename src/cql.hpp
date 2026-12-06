// xmlindexer — CQL-light (--lang=cql): token queries over the token elements of one document
//
//   [lemma="have"]   [upos="ADJ"] []{0,2} [upos="NOUN"]   "the" [lemma="cat.*"] within s   [word=/ing/ & !upos="VERB"]
//
// Tokens are the elements named by --tokens (default: tok when the document has them, else w and pc), in document
// order; a sequence is consecutive tokens of that list. Per token:
// - ATT is the token's attribute, "" when it has none, except TEITOK's forms, which inherit: form (= word) is @form,
//   else the token's text; fform is @fform, else the form; nform is @nform, else the fform;
// - "…" is the whole value: a literal unless it has regular-expression characters (then a regex that must match
//   the whole value; \ keeps a character literal; one special character alone is that character); /…/ is a regex
//   that may match anywhere; != and ! negate; & | ( ) combine; [] is any token; "x" alone is [word="x"].
// A value is found by the cheapest exact step (cql_match.cpp): a literal is one lookup, a pattern without repetition
// a few, a literal prefix a range of the sorted values, and only the rest a regex, once per distinct value.
// Repetition: ?, {m}, {m,n} after a token (bounded: *, + and {m,} are refused). Every variant that matches is a hit
// (as pando and Manatee count [upos="DET"]? [upos="NOUN"]: "the cat" and "cat"), each span once; an empty match is
// not a hit. "within NAME": the whole match inside one element NAME. Hits are in document order (start, then end).
// Refused with a message: %c / %d, < > comparisons, named tokens and ::, structures (<s>), containing / having.
#pragma once
#include "reader.hpp"
#include <string>
#include <vector>

namespace xmlindexer {

struct CqlValue {
	std::string text;      // as written between the quotes or slashes (escapes kept)
	bool slash = false;    // /…/: may match anywhere in the value
};

struct CqlCond {
	enum Kind { ANY, CMP, AND, OR, NOT } kind = ANY;
	std::string att;       // CMP: the attribute (word: the token's form)
	bool ne = false;       // CMP: !=
	CqlValue val;          // CMP
	std::vector<CqlCond> kids;
};

struct CqlToken {
	CqlCond cond;
	unsigned min = 1, max = 1;
};

struct CqlQuery {
	std::vector<CqlToken> toks;
	std::string within;    // "" = none
	// one token, once: the hits are single tokens (elements)
	bool single () const { return toks.size() == 1 && toks[0].min == 1 && toks[0].max == 1; }
};

bool parse_cql ( const std::string &text, CqlQuery &q, std::string &err );

struct CqlMatch { u64 first, last; };   // the element numbers of the first and the last token

// The hits of Q in the document of IX (LIMIT 0 = all); TOKENS: the token element names (empty: the default).
// EXPLAIN (optional): how each condition was answered. TOKLIST (optional): the token elements, in document order.
bool run_cql ( const Index &ix, const CqlQuery &q, const std::vector<std::string> &tokens, u64 limit, std::vector<CqlMatch> &out,
	std::string &err, std::vector<std::string> *explain = nullptr, std::vector<u64> *toklist = nullptr );

}
