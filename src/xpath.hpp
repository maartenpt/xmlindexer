// xmlindexer — XPath 1.0: the expression tree, its parser (xpath_parse.cpp) and what the planner covers of it
// (xpath_lower.cpp)
//
// The parser reads the whole XPath 1.0 grammar (https://www.w3.org/TR/xpath-10/): location paths with all axes and
// node tests, abbreviations (//, ., .., @), predicates, operators, function calls, literals, numbers and variable
// references. One extension, from XPath 2.0: *:name, a name in any namespace.
//
// Not everything that parses can be answered, and nothing is answered approximately:
// - lower_xpath() turns what the planner covers into its steps (the fast path: indexes, path summary);
// - check_xpath() decides, before any file is read, what the step-by-step evaluator (xpath_eval*.cpp) answers from the
//   element table and the text between elements: all element axes, positions, and/or/not(), unions, filter
//   expressions, comparisons, text() nodes, attributes and values as results, the core function library. Both name the
//   first construct they do not cover.
#pragma once
#include "query.hpp"
#include "xpath_text.hpp"
#include <string>
#include <vector>

namespace xmlindexer {

enum class Axis { ANCESTOR, ANCESTOR_OR_SELF, ATTRIBUTE, CHILD, DESCENDANT, DESCENDANT_OR_SELF, FOLLOWING,
	FOLLOWING_SIBLING, NAMESPACE, PARENT, PRECEDING, PRECEDING_SIBLING, SELF };

const char *axis_name ( Axis a );

struct NodeTest {
	enum Kind { NAME, NODE, TEXT, COMMENT, PI } kind = NAME;
	std::string prefix;   // NAME: "" (none), "*" (any namespace: *:x), or a prefix
	std::string local;    // NAME: a local name or "*"; PI: the target literal, if given
};

struct Expr;

struct LStep {
	Axis axis = Axis::CHILD;
	NodeTest test;
	std::vector<Expr> preds;
};

struct Expr {
	enum Kind { OR, AND, EQ, NE, LT, LE, GT, GE, ADD, SUB, MUL, DIV, MOD, NEG, UNION,
		PATH,      // a location path: absolute, steps
		FILTER,    // a primary expression (args[0]) with predicates (preds), then optionally a path (steps)
		LITERAL, NUMBER, VAR, FUNC } kind = LITERAL;
	std::vector<Expr> args;     // operands; FUNC: the arguments
	std::string str;            // LITERAL: the value; VAR: the name; FUNC: the name
	double num = 0;             // NUMBER
	bool absolute = false;      // PATH
	std::vector<LStep> steps;   // PATH; FILTER: the path after it
	std::vector<Expr> preds;    // FILTER
};

// Parse TEXT as an XPath 1.0 expression; false (and ERR, with the position) on a syntax error
bool parse_xpath ( const std::string &text, Expr &out, std::string &err );

// The tree as an S-expression, for tests and `xmlindexer parse`: (path / (child::TEI) …)
std::string xpath_string ( const Expr &e );

// The planner's alternatives (a union) for E; false (and ERR naming what is not covered) otherwise
bool lower_xpath ( const Expr &e, std::vector<std::vector<Step>> &alts, std::string &err );

// What an expression gives: elements (and the document node), attributes, text nodes, nodes of several kinds
// (comments, PIs, namespace nodes, or a mix), or a value
enum class VType { NODES, ATTRS, STRING, NUMBER, BOOLEAN, TEXTS, MIXED };

// Whether the evaluator answers E; false (and ERR, naming the construct) otherwise
bool check_xpath ( const Expr &e, std::string &err );

// What E gives (for an expression check_xpath() allowed)
VType xpath_type ( const Expr &e );

// Whether predicate P depends on the position: a number, or position() / last() at its own level
bool positional ( const Expr &p );

// What a query gives: elements, attributes (in document order: by element, then as written), text nodes, or a value
struct XAtt { u64 element; std::string name, value; };
struct XText { u64 start, end, parent; std::string value; };
// a node of any kind (MIXED): KIND as XPath names it (element, attribute, namespace, text, comment,
// processing-instruction, document); ELEMENT: the element, or its element (attribute, namespace), or the parent
// (leaves; NONE: the document); START/END: the bytes of a leaf; NAME: attribute name, namespace prefix, PI target;
// VALUE: the string value (not for elements)
struct XItem { std::string kind; u64 element = 0, start = 0, end = 0; std::string name, value; };
struct XResult {
	VType type = VType::NODES;
	std::vector<u64> elements;
	std::vector<XAtt> atts;
	std::vector<XText> texts;
	std::vector<XItem> items;
	std::string str;
	double num = 0;
	bool b = false;
	std::string text () const;   // a string, number or boolean as XPath's string() writes it
	std::string kind () const;   // "elements", "attributes", "a number" … (for messages)
};

// The elements (numbers, in document order) that E selects, step by step. E must have passed check_xpath() and
// select elements.
// (its error when the answer holds the document node, which only eval_xpath_value can give: XPATH_DOCUMENT_NODE)
bool eval_xpath ( const Index &ix, const Expr &e, const Namespaces *nso, std::vector<u64> &out, std::string &err, Explain *ex = nullptr );
extern const char *const XPATH_DOCUMENT_NODE;

// What E gives, whatever its type
bool eval_xpath_value ( const Index &ix, const Expr &e, const Namespaces *nso, XResult &out, std::string &err, Explain *ex = nullptr );

}
