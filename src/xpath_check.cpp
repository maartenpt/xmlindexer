// xmlindexer — what the step-by-step evaluator (xpath_eval*.cpp) answers, decided from the expression alone
//
// The index holds elements; text, comments and PIs are read from the bytes between them (xpath_text.cpp), namespace
// nodes from the start tags. So the evaluator answers all of XPath 1.0. It refuses only variables ($x), which a query
// on its own has no way to bind, and functions XPath 1.0 does not have.
//
// The type of an expression says what the evaluator gives: elements (NODES), attributes, text nodes, other or mixed
// nodes (MIXED), or a value. node() gives text and comments too, except where the next step drops them (child,
// descendant, attribute, namespace, or a name test on self/descendant-or-self) and no predicate looks at them, as
// in // (descendant-or-self::node()/child::E).
#include "xpath.hpp"

using namespace std;

namespace xmlindexer {

namespace {

bool node_set ( VType t ) { return t == VType::NODES || t == VType::ATTRS || t == VType::TEXTS || t == VType::MIXED; }

bool drops_leaves ( const LStep &next ) {
	switch ( next.axis ) {
		case Axis::CHILD: case Axis::DESCENDANT: case Axis::ATTRIBUTE: case Axis::NAMESPACE: return true;
		case Axis::SELF: case Axis::DESCENDANT_OR_SELF: return next.test.kind == NodeTest::NAME;
		default: return false;
	};
}

struct Checker {
	string err;
	VType ctx = VType::NODES;   // what the context nodes of the predicate being checked are

	bool fail ( const string &m ) { if ( err.empty() ) err = m; return false; }

	bool func ( const Expr &e, VType &t ) {
		const string &f = e.str;
		size_t n = e.args.size();
		vector<VType> at(n);
		for ( size_t i = 0; i < n; i++ ) if ( !expr(e.args[i], at[i]) ) return false;
		auto args = [&] ( size_t lo, size_t hi ) {
			if ( n >= lo && n <= hi ) return true;
			return fail(f + "() takes " + ( lo == hi ? to_string(lo) : to_string(lo) + " or " + to_string(hi) ) + " argument" + ( hi == 1 ? "" : "s" ));
		};
		if ( f == "position" || f == "last" ) { t = VType::NUMBER; return args(0, 0); };
		if ( f == "true" || f == "false" ) { t = VType::BOOLEAN; return args(0, 0); };
		if ( f == "not" || f == "boolean" ) { t = VType::BOOLEAN; return args(1, 1); };
		if ( f == "count" ) {
			t = VType::NUMBER;
			if ( !args(1, 1) ) return false;
			if ( !node_set(at[0]) ) return fail("count() needs a node-set");
			return true;
		};
		// any value converts to a string or number (a node-set: its first node's string value)
		auto values = [&] () { return true; };
		if ( f == "number" || f == "string" ) {
			t = f == "number" ? VType::NUMBER : VType::STRING;
			return args(0, 1);
		};
		if ( f == "string-length" || f == "normalize-space" ) {
			t = f == "string-length" ? VType::NUMBER : VType::STRING;
			return args(0, 1);
		};
		if ( f == "concat" ) {
			t = VType::STRING;
			if ( n < 2 ) return fail("concat() takes 2 or more arguments");
			return values();
		};
		if ( f == "starts-with" || f == "contains" ) { t = VType::BOOLEAN; return args(2, 2) && values(); };
		if ( f == "substring-before" || f == "substring-after" ) { t = VType::STRING; return args(2, 2) && values(); };
		if ( f == "substring" ) { t = VType::STRING; return args(2, 3) && values(); };
		if ( f == "translate" ) { t = VType::STRING; return args(3, 3) && values(); };
		if ( f == "floor" || f == "ceiling" || f == "round" ) { t = VType::NUMBER; return args(1, 1) && values(); };
		if ( f == "sum" ) {
			t = VType::NUMBER;
			if ( !args(1, 1) ) return false;
			if ( !node_set(at[0]) ) return fail("sum() needs a node-set");
			return true;
		};
		if ( f == "name" || f == "local-name" || f == "namespace-uri" ) {
			t = VType::STRING;
			if ( !args(0, 1) ) return false;
			if ( n == 1 && !node_set(at[0]) ) return fail(f + "() needs a node-set");
			return true;
		};
		if ( f == "lang" ) { t = VType::BOOLEAN; return args(1, 1); };
		if ( f == "id" ) {
			t = VType::NODES;
			if ( !args(1, 1) ) return false;
			if ( at[0] == VType::ATTRS || at[0] == VType::TEXTS || at[0] == VType::NODES || at[0] == VType::STRING ) return true;
			return true;
		};
		return fail("the function " + f + "() is not supported");
	}

	bool preds ( const vector<Expr> &ps, VType kind ) {
		VType was = ctx;
		ctx = kind;
		for ( const Expr &p : ps ) { VType pt; if ( !expr(p, pt) ) { ctx = was; return false; }; };
		ctx = was;
		return true;
	}

	// the steps of a path from context nodes of kind T; T: what they give
	bool path ( const vector<LStep> &steps, VType &t, VType from = VType::NODES ) {
		t = from;
		for ( size_t i = 0; i < steps.size(); i++ ) {
			const LStep &st = steps[i];
			VType out;
			switch ( st.axis ) {
				case Axis::ATTRIBUTE:
					if ( st.test.kind == NodeTest::NAME && !st.test.prefix.empty() && ( st.test.local == "*" || st.test.prefix == "*" ) )
						return fail("attribute wildcards with a namespace (@p:*, @*:x) are not supported");
					out = VType::ATTRS;
					break;
				case Axis::NAMESPACE: out = VType::MIXED; break;
				default:
					switch ( st.test.kind ) {
						case NodeTest::TEXT: out = VType::TEXTS; break;
						case NodeTest::COMMENT: case NodeTest::PI: out = VType::MIXED; break;
						case NodeTest::NAME: out = VType::NODES; break;
						default:   // node()
							switch ( st.axis ) {
								case Axis::SELF: out = t; break;
								case Axis::PARENT: case Axis::ANCESTOR: out = VType::NODES; break;
								case Axis::ANCESTOR_OR_SELF: out = t == VType::NODES ? VType::NODES : VType::MIXED; break;
								default:
									out = i + 1 < steps.size() && st.preds.empty() && drops_leaves(steps[i + 1]) ? VType::NODES : VType::MIXED;
							};
					};
			};
			if ( !preds(st.preds, out) ) return false;
			t = out;
		};
		return true;
	}

	bool expr ( const Expr &e, VType &t ) {
		VType a, b;
		switch ( e.kind ) {
			case Expr::OR: case Expr::AND:
				t = VType::BOOLEAN;
				return expr(e.args[0], a) && expr(e.args[1], b);
			case Expr::EQ: case Expr::NE: case Expr::LT: case Expr::LE: case Expr::GT: case Expr::GE:
				t = VType::BOOLEAN;
				if ( !expr(e.args[0], a) || !expr(e.args[1], b) ) return false;
				return true;
			case Expr::ADD: case Expr::SUB: case Expr::MUL: case Expr::DIV: case Expr::MOD:
				t = VType::NUMBER;
				return expr(e.args[0], a) && expr(e.args[1], b);
			case Expr::NEG:
				t = VType::NUMBER;
				return expr(e.args[0], a);
			case Expr::UNION:
				if ( !expr(e.args[0], a) || !expr(e.args[1], b) ) return false;
				if ( node_set(a) && a == b ) { t = a; return true; };
				if ( node_set(a) && node_set(b) ) { t = VType::MIXED; return true; };
				return fail("'|' needs node-sets on both sides");
			case Expr::PATH:
				return path(e.steps, t, e.absolute ? VType::NODES : ctx);
			case Expr::FILTER: {
				if ( !expr(e.args[0], a) ) return false;
				if ( !node_set(a) ) return fail("predicates and paths after a parenthesised expression need a node-set");
				if ( !preds(e.preds, a) ) return false;
				if ( e.steps.empty() ) { t = a; return true; };
				return path(e.steps, t, a);
			};
			case Expr::LITERAL: t = VType::STRING; return true;
			case Expr::NUMBER: t = VType::NUMBER; return true;
			case Expr::VAR: return fail("variables ($" + e.str + ") are not supported: a query on its own has no way to bind them");
			case Expr::FUNC: return func(e, t);
		};
		return fail("this expression is not supported: " + xpath_string(e));
	}

	// position() and last() at this level (not inside the predicates of nested steps)
	static bool uses_position ( const Expr &e ) {
		if ( e.kind == Expr::FUNC && ( e.str == "position" || e.str == "last" ) ) return true;
		if ( e.kind == Expr::PATH ) return false;
		for ( const Expr &a : e.args ) if ( uses_position(a) ) return true;
		return false;
	}
};

}

bool check_xpath ( const Expr &e, string &err ) {
	Checker c;
	VType t;
	if ( !c.expr(e, t) ) { err = c.err; return false; };
	return true;
}

VType xpath_type ( const Expr &e ) {
	Checker c;
	VType t = VType::BOOLEAN;
	c.expr(e, t);
	return t;
}

bool positional ( const Expr &p ) {
	Checker c;
	VType t = VType::BOOLEAN;
	c.expr(p, t);
	return t == VType::NUMBER || Checker::uses_position(p);
}

}
