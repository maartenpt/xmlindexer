// xmlindexer — the step-by-step evaluator: values: string values, numbers, booleans and comparisons (see xpath_eval_impl.hpp)
#include "xpath_eval_impl.hpp"

using namespace std;

namespace xmlindexer {

namespace xpe {

bool Eval::boolean ( const Val &v ) {
	switch ( v.t ) {
		case VType::NODES: return !v.nodes.empty();
		case VType::ATTRS: return !v.atts.empty();
		case VType::TEXTS: return !v.texts.empty();
		case VType::MIXED: return !v.items.empty();
		case VType::STRING: return !v.s.empty();
		case VType::NUMBER: return v.n != 0 && !std::isnan(v.n);
		default: return v.b;
	};
}

// a general node's string value
string Eval::gstr ( const GNode &g ) {
	switch ( g.kind ) {
		case GNode::DOCUMENT: return node_str(DOC);
		case GNode::ELEMENT: return node_str(g.e + 1);
		case GNode::TEXT: return text_str(TextNode{g.start, g.end, g.e});
		default: return g.value;
	};
}

// the string values of a node-set's nodes, in document order
shared_ptr<const vector<string>> Eval::strings ( const Val &v ) {
	if ( v.strs ) return v.strs;
	auto out = make_shared<vector<string>>();
	if ( v.t == VType::NODES ) for ( Node n : v.nodes ) out->push_back(node_str(n));
	if ( v.t == VType::ATTRS ) for ( const Att &a : v.atts ) out->push_back(a.v);
	if ( v.t == VType::TEXTS ) for ( const TextNode &t : v.texts ) out->push_back(text_str(t));
	if ( v.t == VType::MIXED ) for ( const GNode &g : v.items ) out->push_back(gstr(g));
	v.strs = out;
	return out;
}

// string and number of any value (a node-set: its first node's string value)
string Eval::str ( const Val &v ) {
	switch ( v.t ) {
		case VType::NODES: return v.nodes.empty() ? "" : node_str(v.nodes[0]);
		case VType::TEXTS: return v.texts.empty() ? "" : text_str(v.texts[0]);
		case VType::MIXED: return v.items.empty() ? "" : gstr(v.items[0]);
		case VType::ATTRS: return v.atts.empty() ? "" : v.atts[0].v;
		case VType::STRING: return v.s;
		case VType::NUMBER: return xpath_numstr(v.n);
		case VType::BOOLEAN: return v.b ? "true" : "false";
		default: return "";
	};
}

double Eval::num ( const Val &v ) {
	switch ( v.t ) {
		case VType::NUMBER: return v.n;
		case VType::BOOLEAN: return v.b ? 1 : 0;
		default: return xpath_number(str(v));
	};
}

bool Eval::cmp_num ( double a, double b, Expr::Kind op ) {
	switch ( op ) {
		case Expr::EQ: return a == b;
		case Expr::NE: return a != b;
		case Expr::LT: return a < b;
		case Expr::LE: return a <= b;
		case Expr::GT: return a > b;
		default: return a >= b;
	};
}

Expr::Kind Eval::flip ( Expr::Kind op ) {
	switch ( op ) {
		case Expr::LT: return Expr::GT;
		case Expr::LE: return Expr::GE;
		case Expr::GT: return Expr::LT;
		case Expr::GE: return Expr::LE;
		default: return op;
	};
}

// two atomic values (strings, numbers, booleans)
bool Eval::cmp_atomic ( const Val &a, const Val &b, Expr::Kind op ) {
	if ( op == Expr::EQ || op == Expr::NE ) {
		bool eq;
		if ( a.t == VType::BOOLEAN || b.t == VType::BOOLEAN ) eq = boolean(a) == boolean(b);
		else if ( a.t == VType::NUMBER || b.t == VType::NUMBER ) { double x = num(a), y = num(b); if ( op == Expr::NE ) return x != y; eq = x == y; }
		else eq = str(a) == str(b);
		return op == Expr::EQ ? eq : !eq;
	};
	return cmp_num(num(a), num(b), op);
}

// XPath 1.0's comparison (3.4): a node-set compares as its nodes' string values, any of which may make it true
bool Eval::compare ( const Val &a, const Val &b, Expr::Kind op ) {
	bool an = node_set(a), bn = node_set(b);
	if ( an && b.t == VType::BOOLEAN ) { Val x; x.t = VType::BOOLEAN; x.b = boolean(a); return cmp_atomic(x, b, op); };
	if ( bn && a.t == VType::BOOLEAN ) { Val x; x.t = VType::BOOLEAN; x.b = boolean(b); return cmp_atomic(a, x, op); };
	if ( an && bn ) {
		auto pa = strings(a), pb = strings(b);
		const vector<string> &sa = *pa, &sb = *pb;
		if ( sa.empty() || sb.empty() ) return false;
		if ( op == Expr::EQ ) {
			// a set of the larger side's strings (kept with its value), the smaller side looked up in it
			const Val &big = sa.size() > sb.size() ? a : b;
			const vector<string> &bs = sa.size() > sb.size() ? sa : sb, &small = sa.size() > sb.size() ? sb : sa;
			if ( !big.strset ) big.strset = make_shared<unordered_set<string>>(bs.begin(), bs.end());
			for ( const string &x : small ) if ( big.strset->count(x) ) return true;
			return false;
		};
		if ( op == Expr::NE ) {
			// some pair differs unless every string on both sides is the same one
			for ( const string &x : sa ) if ( x != sa[0] ) return true;
			for ( const string &y : sb ) if ( y != sa[0] ) return true;
			return false;
		};
		// < <= > >=: as numbers; some pair holds when the smallest and largest do
		double amin = INFINITY, amax = -INFINITY, bmin = INFINITY, bmax = -INFINITY;
		for ( const string &x : sa ) { double d = xpath_number(x); if ( !std::isnan(d) ) { amin = min(amin, d); amax = max(amax, d); }; };
		for ( const string &y : sb ) { double d = xpath_number(y); if ( !std::isnan(d) ) { bmin = min(bmin, d); bmax = max(bmax, d); }; };
		if ( amin > amax || bmin > bmax ) return false;
		if ( op == Expr::LT || op == Expr::LE ) return cmp_num(amin, bmax, op);
		return cmp_num(amax, bmin, op);
	};
	if ( an ) { for ( const string &x : *strings(a) ) if ( cmp_atomic(of_string(x), b, op) ) return true; return false; };
	if ( bn ) return compare(b, a, flip(op));
	return cmp_atomic(a, b, op);
}

}

}
