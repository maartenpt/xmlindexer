// xmlindexer — the step-by-step evaluator's state and parts, shared by its source files (internal: only the
// xpath_eval*.cpp files include it; the interface is xpath.hpp)
//
// Nodes are the document node (0) and the elements (element e is node e + 1), so document order is numeric order.
// Every axis comes from the element table: element e's descendants are e+1 .. e+size[e], its parent is e - dist[e],
// its next sibling e + size[e] + 1. Name tests use the name lists over a range. A step without positional predicates
// is answered for the whole context set at once (ranges merged, siblings per parent); a positional one per context
// node, in axis order (reverse for ancestor, preceding and preceding-sibling). Attributes come from the start tags,
// or from a value or presence index when one is declared. Text nodes and the string values of elements are read from
// the bytes between the elements (xpath_text.cpp); a text node is known by its byte range and its parent. Where other
// kinds of nodes count (comments, PIs, namespace nodes, node() steps that give text, mixed node-sets), steps go the
// general way (xpath_tree.cpp), and the answer is reduced to elements, attributes or text again when it is only that.
//
// The planner does what it is fastest at:
// - the leading part of an absolute path that it covers (//s[@type='x']) is its answer, and the steps go on from there;
// - a test on child or descendant elements ([tok], [tok/@lemma='x'], [.//w[@a]], not(…) of those) is computed once
//   for the whole document from the planner's answer (the elements it finds, and their parents or ancestors), so each
//   context node is a lookup.
// Start tags are parsed when they are needed and not kept, so memory stays flat on large files.
#pragma once
#include "xpath.hpp"
#include "xpath_tree.hpp"
#include "starttag.hpp"
#include "xpath_values.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace xmlindexer {

namespace xpe {

using namespace std;

typedef u64 Node;
const Node DOC = 0;

struct Att { u64 e; unsigned k; string name, v; };   // element, position among its attributes, name as written, value

inline bool att_before ( const Att &a, const Att &b ) { return a.e != b.e ? a.e < b.e : a.k < b.k; }

struct Val {
	VType t = VType::BOOLEAN;
	vector<Node> nodes;
	vector<Att> atts;
	vector<TextNode> texts;
	vector<GNode> items;   // MIXED
	string s;
	double n = 0;
	bool b = false;
	// a node-set's string values and their set, kept when it is a context-free value asked again (//w[. = //head/w])
	mutable shared_ptr<const vector<string>> strs;
	mutable shared_ptr<const unordered_set<string>> strset;
};

// T: the context is this text node; G: this attribute, namespace node, comment or PI (N: the element or parent)
struct Ctx { Node n; u64 pos, size; const TextNode *t = nullptr; const GNode *g = nullptr; };

// a name test, resolved: the name ids it matches
struct Sel {
	bool all = false;    // node(): every element, and the document node
	vector<char> in;     // per name id
	vector<u64> ids;     // the name ids it matches
	bool any = false;    // * : every element
};

inline bool is_rel_att ( const Expr &e ) {
	return e.kind == Expr::PATH && !e.absolute && e.steps.size() == 1 && e.steps[0].axis == Axis::ATTRIBUTE
		&& e.steps[0].test.kind == NodeTest::NAME && e.steps[0].test.local != "*" && e.steps[0].test.prefix.empty();
}

inline string att_name ( const LStep &st ) { return st.test.prefix.empty() ? st.test.local : st.test.prefix + ":" + st.test.local; }

struct Eval {
	const Index &ix;
	const Namespaces *nso;
	Explain *ex;
	string err;
	u64 N;
	TextReader tr;
	Tree tree;
	unsigned maxlen = 200;
	u64 tag_e = ~0ULL;            // the last start tag parsed (one: they are read in document order, and kept small)
	StartTag tag_t;
	u64 parsed = 0;
	map<string, Sel> sels;
	map<string, string> attnames;
	map<const Expr *, char> positionals;     // per predicate: positional()
	map<const Expr *, VType> types;          // per predicate: xpath_type()
	struct Prefix { bool done = false; size_t k = 0; vector<Step> steps; };
	map<const Expr *, Prefix> prefixes;      // per absolute path: the leading steps the planner answers
	struct Semi { bool ok = false; vector<char> holds; };
	struct Scan { bool ok = false; vector<u64> members; };
	map<pair<const Expr *, const ValueIndex *>, Scan> scans;   // per value test and index: the elements it holds for
	map<const ValueIndex *, vector<uint32_t>> valueids;         // per complete value index: element → value number + 1
	static constexpr unsigned KNOWN_LATER = ~0u;                    // Att::k of a value read from an index
	map<const Expr *, Semi> semis;           // per test on child/descendant elements: the nodes it holds for

	Eval ( const Index &i, const Namespaces *n, Explain *e ) : ix(i), nso(n), ex(e), N(i.elements()), tr(i), tree(i, tr) {
		size_t p = ix.definition.find("maxlen ");
		if ( p != string::npos ) maxlen = (unsigned)strtoul(ix.definition.c_str() + p + 7, nullptr, 10);
	}

	bool fail ( const string &m ) { if ( err.empty() ) err = m; return false; }

	// ---- names and attributes -----------------------------------------------------------------------------------

	const Sel *sel ( const NodeTest &t );
	bool test ( Node n, const Sel &s ) const;
	bool written ( const string &att, string &out );
	const StartTag *tag ( u64 e );
	bool is_positional ( const Expr &p );
	VType type ( const Expr &p );
	string local ( u64 e ) const { return string(Index::local_of(ix.names[ix.name[e]])); }

	bool attr ( u64 e, const string &att, bool &found, string *val, unsigned *k = nullptr );

	// ---- axes -------------------------------------------------------------------------------------------------

	void range ( u64 lo, u64 hi, const Sel &s, vector<Node> &out );
	Node parent ( Node n ) const;
	void below ( Node n, u64 &lo, u64 &hi ) const;
	void children ( Node n, const Sel &s, vector<Node> &out );
	void axis ( Node n, Axis a, const Sel &s, vector<Node> &out );
	static void sort_unique ( vector<Node> &v ) { sort(v.begin(), v.end()); v.erase(unique(v.begin(), v.end()), v.end()); }

	void axis_all ( const vector<Node> &set, Axis a, const Sel &s, vector<Node> &out );

	// ---- paths ------------------------------------------------------------------------------------------------

	bool steps ( vector<Node> set, const vector<LStep> &st, Val &out ) { return walk(std::move(set), {}, false, st, out); }

	static bool drops_leaves ( const LStep &next );
	static bool general_step_needed ( const vector<LStep> &st, size_t i, Axis a );
	bool walk ( vector<Node> set, vector<TextNode> ts, bool text, const vector<LStep> &st, Val &out, vector<GNode> *gstart = nullptr );

	// ---- the general way (any kind of node) ------------------------------------------------------------------

	vector<GNode> general ( const vector<Node> &set );
	vector<GNode> general ( const vector<TextNode> &ts );
	bool general ( const Val &v, vector<GNode> &out, bool take = false );
	Val normalize ( vector<GNode> &&gs );
	bool gtest ( const NodeTest &t, Axis a, Tree::Test &out );
	static u64 first_position ( const LStep &s );
	bool general_step ( vector<GNode> &gs, const LStep &s, Axis a );
	bool filter_general ( vector<GNode> &list, const Expr &p, bool pos );
	bool element_step ( vector<Node> &set, const LStep &s, Axis a );
	bool text_axis ( const vector<Node> &set, Axis a, vector<TextNode> &out );
	bool filter_texts ( vector<TextNode> &list, const Expr &p, bool pos );
	bool any_positional ( const LStep &s );

	// ---- the planner's part -----------------------------------------------------------------------------------

	bool planned ( const Expr &e, size_t &k, vector<Node> &set );
	const vector<char> *semijoin ( const Expr &e );
	bool attributes ( const vector<Node> &set, const LStep &s, Val &out );
	map<long long, const ValueIndex *> byname;   // per element name: the complete value index of the attribute asked

	const vector<uint32_t> &value_ids ( const ValueIndex *vi );
	bool narrow ( vector<Node> &list, const Expr &p, const Sel &sl );

	// ---- value tests from the value tables -------------------------------------------------------------------

	bool value_test ( const Expr &e, string &att, Val &other, Expr::Kind &op, string &fn );
	bool value_holds ( const string &v, const Val &other, Expr::Kind op, const string &fn );
	bool complete ( const ValueIndex *vi ) { return ix.complete(vi); }

	const vector<u64> *scanned ( const Expr &e, const ValueIndex *vi, const Val &other, Expr::Kind op, const string &fn );
	bool value_scan ( const Expr &e, u64 el, bool &answered, bool &ok );
	bool filter ( vector<Node> &list, const Expr &p, bool pos );
	bool truth ( const Expr &e, const Ctx &c, bool &ok );

	// ---- values -----------------------------------------------------------------------------------------------

	static bool boolean ( const Val &v );
	static bool node_set ( const Val &v ) { return v.t == VType::NODES || v.t == VType::ATTRS || v.t == VType::TEXTS || v.t == VType::MIXED; }

	// string values (an error leaves ERR set and gives "")
	string node_str ( Node n ) { string s; if ( N && !tr.element(n == DOC ? 0 : n - 1, s, err) ) s.clear(); return s; }
	string text_str ( const TextNode &t ) { string s; if ( !tr.value(t, s, err) ) s.clear(); return s; }
	string gstr ( const GNode &g );
	string ctx_str ( const Ctx &c ) { return c.g ? gstr(*c.g) : c.t ? text_str(*c.t) : node_str(c.n); }
	shared_ptr<const vector<string>> strings ( const Val &v );
	string str ( const Val &v );
	double num ( const Val &v );
	static bool cmp_num ( double a, double b, Expr::Kind op );
	static Expr::Kind flip ( Expr::Kind op );
	bool cmp_atomic ( const Val &a, const Val &b, Expr::Kind op );
	static Val of_string ( const string &s ) { Val v; v.t = VType::STRING; v.s = s; return v; }

	bool compare ( const Val &a, const Val &b, Expr::Kind op );
	bool func ( const Expr &e, const Ctx &c, Val &out );
	bool func_name ( const string &f, const Val &nodes, const Ctx &c, Val &out, bool ctx = false );
	bool lang ( Node n, const string &want );
	bool id ( const Val &arg, Val &out );
	bool namespace_uri ( const vector<Val> &a, const Ctx &c, Val &out );
	map<const Expr *, Val> values;   // absolute paths inside predicates: the same in every context, evaluated once

	bool ref ( const Expr &e, const Ctx &c, Val &tmp, const Val *&out );
	bool eval ( const Expr &e, const Ctx &c, Val &out );
};

}

}
