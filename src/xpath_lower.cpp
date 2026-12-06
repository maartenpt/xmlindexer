// xmlindexer — what the planner covers of XPath 1.0 (see xpath.hpp): an XPath expression becomes the planner's steps
// when it is a union of location paths that select elements along the child and descendant axes, with predicates
// that test attributes ([@a], [@a='v'], [@a!='v'], joined by 'and' or written as several predicates). The first
// construct outside that is named in the error.
#include "xpath.hpp"

using namespace std;

namespace xmlindexer {

namespace {

// what an expression kind is called in a message, with its verb: "'or' is", "variables are"; null for others
const char *kind_phrase ( const Expr &e ) {
	switch ( e.kind ) {
		case Expr::OR: return "'or' is";
		case Expr::LT: case Expr::LE: case Expr::GT: case Expr::GE: return "comparisons with <, <=, > and >= are";
		case Expr::ADD: case Expr::SUB: case Expr::MUL: case Expr::DIV: case Expr::MOD: case Expr::NEG: return "arithmetic is";
		case Expr::UNION: return "'|' inside a predicate is";
		case Expr::VAR: return "variables are";
		default: return nullptr;
	};
}

// what a path that is not an attribute test stands for in a message
string path_phrase ( const Expr &e ) {
	if ( e.kind == Expr::PATH && !e.absolute && e.steps.size() == 1 ) {
		const LStep &st = e.steps[0];
		if ( st.axis == Axis::CHILD && st.test.kind == NodeTest::TEXT ) return "text() in a predicate is";
		if ( st.axis == Axis::SELF && st.test.kind == NodeTest::NODE ) return "the string value (.) is";
		if ( st.axis == Axis::CHILD && st.test.kind == NodeTest::NAME ) return "tests on child elements ([" + st.test.local + "]) are";
	};
	return "tests on other nodes than attributes (" + xpath_string(e) + ") are";
}

// a relative path of one attribute step with a plain name: @a
bool attribute_test ( const Expr &e, string &att, string &err ) {
	if ( e.kind != Expr::PATH || e.absolute || e.steps.size() != 1 || e.steps[0].axis != Axis::ATTRIBUTE ) return false;
	const LStep &st = e.steps[0];
	if ( st.test.kind != NodeTest::NAME ) { err = "attribute tests other than a name are not supported"; return false; };
	if ( st.test.local == "*" || st.test.prefix == "*" ) { err = "attribute wildcards (@*) are not supported"; return false; };
	if ( !st.preds.empty() ) { err = "predicates on an attribute are not supported"; return false; };
	att = st.test.prefix.empty() ? st.test.local : st.test.prefix + ":" + st.test.local;
	return true;
}

bool lower_pred ( const Expr &e, vector<Pred> &preds, string &err ) {
	if ( e.kind == Expr::AND ) return lower_pred(e.args[0], preds, err) && lower_pred(e.args[1], preds, err);
	if ( e.kind == Expr::EQ || e.kind == Expr::NE ) {
		const Expr *a = &e.args[0], *v = &e.args[1];
		if ( a->kind != Expr::PATH ) swap(a, v);
		Pred p;
		if ( !attribute_test(*a, p.att, err) ) {
			if ( err.empty() ) err = a->kind == Expr::PATH ? path_phrase(*a) + " not supported" : "comparisons other than @attribute with a quoted value are not supported";
			return false;
		};
		if ( v->kind == Expr::NUMBER ) { err = "numeric comparisons (@" + p.att + "=" + v->str + ") are not supported"; return false; };
		if ( v->kind != Expr::LITERAL ) { err = "comparisons other than @attribute with a quoted value are not supported"; return false; };
		p.op = e.kind == Expr::EQ ? Pred::EQ : Pred::NE;
		p.val = v->str;
		preds.push_back(p);
		return true;
	};
	if ( e.kind == Expr::PATH ) {
		Pred p;
		if ( attribute_test(e, p.att, err) ) { p.op = Pred::EXISTS; preds.push_back(p); return true; };
		if ( err.empty() ) err = path_phrase(e) + " not supported";
		return false;
	};
	if ( e.kind == Expr::NUMBER ) { err = "positions ([" + e.str + "]) are not supported"; return false; };
	if ( e.kind == Expr::FUNC ) { err = "the function " + e.str + "() is not supported"; return false; };
	if ( const char *k = kind_phrase(e) ) { err = string(k) + " not supported"; return false; };
	err = "this predicate is not supported: " + xpath_string(e);
	return false;
}

bool lower_name ( const NodeTest &t, Step &st, string &err ) {
	switch ( t.kind ) {
		case NodeTest::NAME: st.name = t.local; st.prefix = t.prefix; return true;
		case NodeTest::NODE: err = "node() is not supported (it selects text and comments too)"; return false;
		case NodeTest::TEXT: err = "text() is not supported"; return false;
		case NodeTest::COMMENT: err = "comment() is not supported"; return false;
		default: err = "processing-instruction() is not supported"; return false;
	};
}

bool lower_path ( const Expr &e, vector<Step> &out, string &err ) {
	// a relative path at the top starts from the document, as an absolute one does
	out.clear();
	bool desc = false;   // a descendant-or-self::node() step (//) before the next one
	for ( size_t i = 0; i < e.steps.size(); i++ ) {
		const LStep &ls = e.steps[i];
		bool node = ls.test.kind == NodeTest::NODE && ls.preds.empty();
		if ( ls.axis == Axis::SELF && node ) continue;                           // . changes nothing
		if ( ls.axis == Axis::DESCENDANT_OR_SELF && node ) { desc = true; continue; };   // //
		Step st;
		if ( ls.axis == Axis::CHILD ) st.descendant = desc;
		else if ( ls.axis == Axis::DESCENDANT ) st.descendant = true;
		else if ( ls.axis == Axis::DESCENDANT_OR_SELF && out.empty() ) st.descendant = true;   // from the document: no element is itself
		else if ( ls.axis == Axis::ATTRIBUTE ) { err = "selecting attributes (@" + ls.test.local + ") is not supported: a query selects elements"; return false; }
		else { err = string("the ") + axis_name(ls.axis) + " axis is not supported" + ( ls.axis == Axis::PARENT && node ? " (..)" : "" ); return false; };
		desc = false;
		if ( !lower_name(ls.test, st, err) ) return false;
		for ( const Expr &p : ls.preds ) if ( !lower_pred(p, st.preds, err) ) return false;
		out.push_back(st);
	};
	if ( desc ) { err = "a path cannot end with //"; return false; };
	if ( out.empty() ) { err = "the query selects the document node, not elements"; return false; };
	return true;
}

bool lower_top ( const Expr &e, vector<vector<Step>> &alts, string &err ) {
	switch ( e.kind ) {
		case Expr::UNION: return lower_top(e.args[0], alts, err) && lower_top(e.args[1], alts, err);
		case Expr::PATH: { vector<Step> steps; if ( !lower_path(e, steps, err) ) return false; alts.push_back(steps); return true; };
		case Expr::FILTER:
			if ( e.args[0].kind == Expr::FUNC ) { err = "the function " + e.args[0].str + "() is not supported"; return false; };
			if ( e.args[0].kind == Expr::VAR ) { err = "variables are not supported"; return false; };
			if ( !e.preds.empty() ) { err = "predicates after a parenthesised expression are not supported"; return false; };
			err = "a path after a parenthesised expression is not supported";
			return false;
		case Expr::FUNC: err = "the function " + e.str + "() is not supported: a query selects elements"; return false;
		case Expr::LITERAL: case Expr::NUMBER: err = "a query selects elements: a string or number is not a query"; return false;
		default:
			if ( const char *k = kind_phrase(e) ) { err = string(k) + " not supported"; return false; };
			err = "a query selects elements: a comparison or 'and' gives true or false";
			return false;
	};
}

}

bool lower_xpath ( const Expr &e, vector<vector<Step>> &alts, string &err ) {
	alts.clear();
	err.clear();
	return lower_top(e, alts, err);
}

}
