// xmlindexer — the queries the planner answers. The query languages are XPath 1.0 (xpath.hpp: parsed in full, answered
// where the planner covers it: unions of child and descendant paths over element names, with attribute tests) and
// lookup (query_lookup.cpp); both compile to the steps below.
#pragma once
#include "reader.hpp"
#include <string>
#include <map>
#include <memory>
#include <vector>

namespace xmlindexer {

struct Pred {
	std::string att;
	enum Op { EXISTS, EQ, NE } op = EXISTS;
	std::string val;
};

struct Step {
	bool descendant = false;   // the axis before this step: "//" (true) or "/" (false)
	std::string name;          // local name, "*" for any
	std::string prefix;        // as written: "" (none), "*" (any namespace) or a prefix
	std::vector<Pred> preds;
};

// Namespaces: by default names match on their local part (namespaces ignored); strict follows XPath: a prefix is
// bound (BIND, else the document's own declaration when it is unique), no prefix means no namespace, *:x any
struct Namespaces {
	bool strict = false;
	std::map<std::string, std::string> bind;   // prefix → uri
	std::string default_uri;                   // strict: the namespace of unprefixed element names (default: none)
	std::string default_prefix;                // strict: this prefix stands for the document's own default namespace
};

struct Expr;

// A compiled query: the planner's alternatives (a union: one for most XPath, two for an id), or, for XPath the planner
// does not cover, the expression for the step-by-step evaluator, with what the planner did not cover (for --explain)
struct Query {
	std::vector<std::vector<Step>> alts;
	std::shared_ptr<const Expr> expr;
	std::string why;
	bool elements = true;   // the query gives elements (else attributes or a value: only the evaluator answers it)
};

// The query languages: "xpath" (XPath 1.0, see xpath.hpp) and "lookup" (query_lookup.cpp: #ID, NAME#ID,
// select NAME where … in NAME where …)
bool parse_lookup ( const std::string &text, std::vector<std::vector<Step>> &alts, std::string &err );
bool parse_any ( const std::string &lang, const std::string &text, Query &q, std::string &err );

// What the planner decided and did, for --explain
struct Explain {
	std::vector<std::string> lines;
	void add ( const std::string &s ) { lines.push_back(s); }
};

// The elements (numbers, in document order) that PATH selects; LIMIT 0 = all. False (and ERR) on an error.
bool run_query ( const Index &ix, const std::vector<Step> &steps, u64 limit, std::vector<u64> &out, std::string &err, Explain *ex = nullptr, const Namespaces *nsopt = nullptr );

// A compiled query: all alternatives merged in document order, or the evaluator's answer
bool run_any ( const Index &ix, const Query &q, u64 limit, std::vector<u64> &out, std::string &err, Explain *ex = nullptr, const Namespaces *nsopt = nullptr );

// Name resolution as the planner does it, for the evaluator: the element names a name test matches (IN, per name id),
// and an attribute name as written in the document (strict mode; unchanged otherwise)
bool resolve_names ( const Index &ix, const std::string &prefix, const std::string &local, const Namespaces *nso, std::vector<char> &in, std::string &err );
bool resolve_attribute ( const Index &ix, std::string &att, const Namespaces *nso, std::string &err );

}
