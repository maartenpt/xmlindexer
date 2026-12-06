// xmlindexer — parsing XPath 1.0 (see xpath.hpp): a tokenizer that follows the spec's disambiguation rules
// (section 3.7), then recursive descent over the grammar's precedence levels
#include "xpath.hpp"
#include <cctype>
#include <cstdio>
#include <cstdlib>

using namespace std;

namespace xmlindexer {

const char *axis_name ( Axis a ) {
	switch ( a ) {
		case Axis::ANCESTOR: return "ancestor";
		case Axis::ANCESTOR_OR_SELF: return "ancestor-or-self";
		case Axis::ATTRIBUTE: return "attribute";
		case Axis::CHILD: return "child";
		case Axis::DESCENDANT: return "descendant";
		case Axis::DESCENDANT_OR_SELF: return "descendant-or-self";
		case Axis::FOLLOWING: return "following";
		case Axis::FOLLOWING_SIBLING: return "following-sibling";
		case Axis::NAMESPACE: return "namespace";
		case Axis::PARENT: return "parent";
		case Axis::PRECEDING: return "preceding";
		case Axis::PRECEDING_SIBLING: return "preceding-sibling";
		case Axis::SELF: return "self";
	};
	return "?";
}

namespace {

struct Tok {
	enum Type { LPAREN, RPAREN, LBRACK, RBRACK, DOT, DOTDOT, AT, COMMA, COLONCOLON, NAMETEST, NODETYPE, OPERATOR,
		FUNCNAME, AXISNAME, LITERAL, NUMBER, VAR, END } type = END;
	string text;            // OPERATOR, NODETYPE, FUNCNAME, AXISNAME, LITERAL, VAR: the text; NUMBER: as written
	string prefix, local;   // NAMETEST
	size_t pos = 0;
};

bool name_start ( unsigned char c ) { return isalpha(c) || c == '_' || c >= 0x80; }
bool name_char ( unsigned char c ) { return isalnum(c) || c == '_' || c == '-' || c == '.' || c >= 0x80; }

struct Lexer {
	const string &s;
	size_t i = 0;
	vector<Tok> toks;
	string err;
	explicit Lexer ( const string &src ) : s(src) {}

	string where ( size_t p ) { return " at position " + to_string(p + 1) + " of '" + s + "'"; }
	void ws () { while ( i < s.size() && isspace((unsigned char)s[i]) ) i++; }
	string ncname () { size_t a = i; if ( i < s.size() && name_start(s[i]) ) { i++; while ( i < s.size() && name_char(s[i]) ) i++; }; return s.substr(a, i - a); }

	// spec 3.7: after a token that is not @ :: ( [ , or an operator, * is multiplication and a name is an operator
	bool operator_expected () {
		if ( toks.empty() ) return false;
		const Tok &t = toks.back();
		return !( t.type == Tok::AT || t.type == Tok::COLONCOLON || t.type == Tok::LPAREN || t.type == Tok::LBRACK
			|| t.type == Tok::COMMA || t.type == Tok::OPERATOR );
	}
	// what comes next after spaces, without consuming it
	char next_nonspace ( size_t j ) { while ( j < s.size() && isspace((unsigned char)s[j]) ) j++; return j < s.size() ? s[j] : 0; }
	bool next_is ( size_t j, const char *t ) { while ( j < s.size() && isspace((unsigned char)s[j]) ) j++; return s.compare(j, string(t).size(), t) == 0; }

	void add ( Tok::Type type, const string &text, size_t pos ) { Tok t; t.type = type; t.text = text; t.pos = pos; toks.push_back(t); }

	bool run () {
		while ( true ) {
			ws();
			size_t p = i;
			if ( i >= s.size() ) { add(Tok::END, "", p); return true; };
			char c = s[i];
			if ( c == '(' ) { i++; add(Tok::LPAREN, "(", p); continue; };
			if ( c == ')' ) { i++; add(Tok::RPAREN, ")", p); continue; };
			if ( c == '[' ) { i++; add(Tok::LBRACK, "[", p); continue; };
			if ( c == ']' ) { i++; add(Tok::RBRACK, "]", p); continue; };
			if ( c == ',' ) { i++; add(Tok::COMMA, ",", p); continue; };
			if ( c == '@' ) { i++; add(Tok::AT, "@", p); continue; };
			if ( s.compare(i, 2, "::") == 0 ) { i += 2; add(Tok::COLONCOLON, "::", p); continue; };
			if ( s.compare(i, 2, "..") == 0 ) { i += 2; add(Tok::DOTDOT, "..", p); continue; };
			if ( c == '.' && !( i + 1 < s.size() && isdigit((unsigned char)s[i + 1]) ) ) { i++; add(Tok::DOT, ".", p); continue; };
			if ( isdigit((unsigned char)c) || c == '.' ) {
				size_t a = i;
				while ( i < s.size() && isdigit((unsigned char)s[i]) ) i++;
				if ( i < s.size() && s[i] == '.' ) { i++; while ( i < s.size() && isdigit((unsigned char)s[i]) ) i++; };
				add(Tok::NUMBER, s.substr(a, i - a), p);
				continue;
			};
			if ( c == '"' || c == '\'' ) {
				size_t e = s.find(c, i + 1);
				if ( e == string::npos ) { err = "unterminated string" + where(p); return false; };
				add(Tok::LITERAL, s.substr(i + 1, e - i - 1), p);
				i = e + 1;
				continue;
			};
			if ( c == '$' ) {
				i++;
				string n = ncname();
				if ( n.empty() ) { err = "expected a variable name after $" + where(p); return false; };
				if ( i + 1 < s.size() && s[i] == ':' && s[i + 1] != ':' ) { i++; string l = ncname(); if ( l.empty() ) { err = "expected a name after " + n + ":" + where(p); return false; }; n += ":" + l; };
				add(Tok::VAR, n, p);
				continue;
			};
			// operators
			static const char *ops[] = { "//", "!=", "<=", ">=", "/", "|", "+", "-", "=", "<", ">" };
			bool done = false;
			for ( const char *o : ops ) if ( s.compare(i, string(o).size(), o) == 0 ) { i += string(o).size(); add(Tok::OPERATOR, o, p); done = true; break; };
			if ( done ) continue;
			if ( c == '*' ) {
				i++;
				if ( operator_expected() ) { add(Tok::OPERATOR, "*", p); continue; };
				Tok t; t.type = Tok::NAMETEST; t.pos = p; t.local = "*";
				if ( i + 1 < s.size() && s[i] == ':' && s[i + 1] != ':' ) {   // *:name (XPath 2.0)
					i++;
					t.prefix = "*";
					t.local = ncname();
					if ( t.local.empty() ) { err = "expected a name after *:" + where(p); return false; };
				};
				toks.push_back(t);
				continue;
			};
			if ( name_start((unsigned char)c) ) {
				string n = ncname();
				if ( operator_expected() ) {
					if ( n == "and" || n == "or" || n == "mod" || n == "div" ) { add(Tok::OPERATOR, n, p); continue; };
					err = "expected an operator (and, or, =, | …), got '" + n + "'" + where(p);
					return false;
				};
				Tok t; t.pos = p;
				if ( i + 1 < s.size() && s[i] == ':' && s[i + 1] != ':' ) {   // prefix:local or prefix:*
					i++;
					t.prefix = n;
					if ( i < s.size() && s[i] == '*' ) { i++; t.local = "*"; }
					else { t.local = ncname(); if ( t.local.empty() ) { err = "expected a name after " + n + ":" + where(p); return false; }; };
				} else t.local = n;
				if ( next_nonspace(i) == '(' && t.local != "*" ) {
					bool nodetype = t.prefix.empty() && ( n == "comment" || n == "text" || n == "processing-instruction" || n == "node" );
					add(nodetype ? Tok::NODETYPE : Tok::FUNCNAME, t.prefix.empty() ? t.local : t.prefix + ":" + t.local, p);
					continue;
				};
				if ( next_is(i, "::") ) {
					if ( !t.prefix.empty() ) { err = "an axis name has no prefix" + where(p); return false; };
					add(Tok::AXISNAME, n, p);
					continue;
				};
				t.type = Tok::NAMETEST;
				toks.push_back(t);
				continue;
			};
			err = string("unexpected '") + c + "'" + where(p);
			return false;
		};
	}
};

struct Parser {
	const string &s;
	vector<Tok> &t;
	size_t k = 0;
	string err;
	Parser ( const string &src, vector<Tok> &toks ) : s(src), t(toks) {}

	const Tok &cur () { return t[k]; }
	string where () { return " at position " + to_string(cur().pos + 1) + " of '" + s + "'"; }
	bool fail ( const string &m ) { if ( err.empty() ) err = m + where(); return false; }
	bool is_op ( const char *o ) { return cur().type == Tok::OPERATOR && cur().text == o; }
	bool eat_op ( const char *o ) { if ( is_op(o) ) { k++; return true; }; return false; }
	bool eat ( Tok::Type ty ) { if ( cur().type == ty ) { k++; return true; }; return false; }

	static Expr binary ( Expr::Kind kind, Expr a, Expr b ) { Expr e; e.kind = kind; e.args.push_back(std::move(a)); e.args.push_back(std::move(b)); return e; }

	bool expr ( Expr &e ) { return or_expr(e); }

	bool or_expr ( Expr &e ) {
		if ( !and_expr(e) ) return false;
		while ( eat_op("or") ) { Expr r; if ( !and_expr(r) ) return false; e = binary(Expr::OR, std::move(e), std::move(r)); };
		return true;
	}
	bool and_expr ( Expr &e ) {
		if ( !eq_expr(e) ) return false;
		while ( eat_op("and") ) { Expr r; if ( !eq_expr(r) ) return false; e = binary(Expr::AND, std::move(e), std::move(r)); };
		return true;
	}
	bool eq_expr ( Expr &e ) {
		if ( !rel_expr(e) ) return false;
		while ( true ) {
			Expr::Kind kind;
			if ( eat_op("=") ) kind = Expr::EQ; else if ( eat_op("!=") ) kind = Expr::NE; else return true;
			Expr r; if ( !rel_expr(r) ) return false;
			e = binary(kind, std::move(e), std::move(r));
		};
	}
	bool rel_expr ( Expr &e ) {
		if ( !add_expr(e) ) return false;
		while ( true ) {
			Expr::Kind kind;
			if ( eat_op("<") ) kind = Expr::LT; else if ( eat_op("<=") ) kind = Expr::LE;
			else if ( eat_op(">") ) kind = Expr::GT; else if ( eat_op(">=") ) kind = Expr::GE; else return true;
			Expr r; if ( !add_expr(r) ) return false;
			e = binary(kind, std::move(e), std::move(r));
		};
	}
	bool add_expr ( Expr &e ) {
		if ( !mul_expr(e) ) return false;
		while ( true ) {
			Expr::Kind kind;
			if ( eat_op("+") ) kind = Expr::ADD; else if ( eat_op("-") ) kind = Expr::SUB; else return true;
			Expr r; if ( !mul_expr(r) ) return false;
			e = binary(kind, std::move(e), std::move(r));
		};
	}
	bool mul_expr ( Expr &e ) {
		if ( !unary_expr(e) ) return false;
		while ( true ) {
			Expr::Kind kind;
			if ( eat_op("*") ) kind = Expr::MUL; else if ( eat_op("div") ) kind = Expr::DIV; else if ( eat_op("mod") ) kind = Expr::MOD; else return true;
			Expr r; if ( !unary_expr(r) ) return false;
			e = binary(kind, std::move(e), std::move(r));
		};
	}
	bool unary_expr ( Expr &e ) {
		if ( eat_op("-") ) { Expr a; if ( !unary_expr(a) ) return false; e = Expr(); e.kind = Expr::NEG; e.args.push_back(std::move(a)); return true; };
		return union_expr(e);
	}
	bool union_expr ( Expr &e ) {
		if ( !path_expr(e) ) return false;
		while ( eat_op("|") ) { Expr r; if ( !path_expr(r) ) return false; e = binary(Expr::UNION, std::move(e), std::move(r)); };
		return true;
	}

	bool starts_step () {
		Tok::Type ty = cur().type;
		return ty == Tok::NAMETEST || ty == Tok::NODETYPE || ty == Tok::AXISNAME || ty == Tok::AT || ty == Tok::DOT || ty == Tok::DOTDOT;
	}
	static LStep dos_node () { LStep st; st.axis = Axis::DESCENDANT_OR_SELF; st.test.kind = NodeTest::NODE; return st; }

	bool path_expr ( Expr &e ) {
		Tok::Type ty = cur().type;
		if ( ty == Tok::LITERAL || ty == Tok::NUMBER || ty == Tok::VAR || ty == Tok::FUNCNAME || ty == Tok::LPAREN ) {
			Expr prim;
			if ( !primary(prim) ) return false;
			vector<Expr> preds;
			while ( cur().type == Tok::LBRACK ) { Expr p; if ( !predicate(p) ) return false; preds.push_back(std::move(p)); };
			if ( preds.empty() && !is_op("/") && !is_op("//") ) { e = std::move(prim); return true; };
			e = Expr(); e.kind = Expr::FILTER; e.args.push_back(std::move(prim)); e.preds = std::move(preds);
			if ( is_op("/") || is_op("//") ) {
				if ( eat_op("//") ) e.steps.push_back(dos_node()); else eat_op("/");
				if ( !rel_path(e.steps) ) return false;
			};
			return true;
		};
		e = Expr(); e.kind = Expr::PATH;
		if ( eat_op("/") ) {
			e.absolute = true;
			if ( starts_step() ) return rel_path(e.steps);
			return true;   // "/" alone: the document
		};
		if ( eat_op("//") ) { e.absolute = true; e.steps.push_back(dos_node()); return rel_path(e.steps); };
		if ( !starts_step() ) return fail(cur().type == Tok::END ? "unexpected end of the query" : "expected a path, a value or a function");
		return rel_path(e.steps);
	}

	bool rel_path ( vector<LStep> &steps ) {
		if ( !step(steps) ) return false;
		while ( true ) {
			if ( eat_op("//") ) { steps.push_back(dos_node()); if ( !step(steps) ) return false; }
			else if ( eat_op("/") ) { if ( !step(steps) ) return false; }
			else return true;
		};
	}

	bool step ( vector<LStep> &steps ) {
		LStep st;
		if ( eat(Tok::DOT) ) { st.axis = Axis::SELF; st.test.kind = NodeTest::NODE; steps.push_back(std::move(st)); return true; };
		if ( eat(Tok::DOTDOT) ) { st.axis = Axis::PARENT; st.test.kind = NodeTest::NODE; steps.push_back(std::move(st)); return true; };
		if ( cur().type == Tok::AXISNAME ) {
			static const pair<const char *, Axis> axes[] = {
				{ "ancestor", Axis::ANCESTOR }, { "ancestor-or-self", Axis::ANCESTOR_OR_SELF }, { "attribute", Axis::ATTRIBUTE },
				{ "child", Axis::CHILD }, { "descendant", Axis::DESCENDANT }, { "descendant-or-self", Axis::DESCENDANT_OR_SELF },
				{ "following", Axis::FOLLOWING }, { "following-sibling", Axis::FOLLOWING_SIBLING }, { "namespace", Axis::NAMESPACE },
				{ "parent", Axis::PARENT }, { "preceding", Axis::PRECEDING }, { "preceding-sibling", Axis::PRECEDING_SIBLING },
				{ "self", Axis::SELF } };
			bool found = false;
			for ( auto &a : axes ) if ( cur().text == a.first ) { st.axis = a.second; found = true; };
			if ( !found ) return fail("unknown axis '" + cur().text + "'");
			k++;
			if ( !eat(Tok::COLONCOLON) ) return fail("expected ::");
		} else if ( eat(Tok::AT) ) st.axis = Axis::ATTRIBUTE;
		if ( cur().type == Tok::NAMETEST ) {
			st.test.kind = NodeTest::NAME; st.test.prefix = cur().prefix; st.test.local = cur().local; k++;
		} else if ( cur().type == Tok::NODETYPE ) {
			string n = cur().text; k++;
			st.test.kind = n == "node" ? NodeTest::NODE : n == "text" ? NodeTest::TEXT : n == "comment" ? NodeTest::COMMENT : NodeTest::PI;
			if ( !eat(Tok::LPAREN) ) return fail("expected (");
			if ( st.test.kind == NodeTest::PI && cur().type == Tok::LITERAL ) { st.test.local = cur().text; k++; };
			if ( !eat(Tok::RPAREN) ) return fail("expected )");
		} else return fail(cur().type == Tok::END ? "unexpected end of the query: expected a name" : "expected a name or a node test");
		while ( cur().type == Tok::LBRACK ) { Expr p; if ( !predicate(p) ) return false; st.preds.push_back(std::move(p)); };
		steps.push_back(std::move(st));
		return true;
	}

	bool predicate ( Expr &p ) {
		if ( !eat(Tok::LBRACK) ) return fail("expected [");
		if ( !expr(p) ) return false;
		if ( !eat(Tok::RBRACK) ) return fail("expected ]");
		return true;
	}

	bool primary ( Expr &e ) {
		e = Expr();
		const Tok &c = cur();
		if ( c.type == Tok::VAR ) { e.kind = Expr::VAR; e.str = c.text; k++; return true; };
		if ( c.type == Tok::LITERAL ) { e.kind = Expr::LITERAL; e.str = c.text; k++; return true; };
		if ( c.type == Tok::NUMBER ) { e.kind = Expr::NUMBER; e.num = strtod(c.text.c_str(), nullptr); e.str = c.text; k++; return true; };
		if ( eat(Tok::LPAREN) ) {
			if ( !expr(e) ) return false;
			if ( !eat(Tok::RPAREN) ) return fail("expected )");
			return true;
		};
		if ( c.type == Tok::FUNCNAME ) {
			e.kind = Expr::FUNC; e.str = c.text; k++;
			if ( !eat(Tok::LPAREN) ) return fail("expected (");
			if ( eat(Tok::RPAREN) ) return true;
			do { Expr a; if ( !expr(a) ) return false; e.args.push_back(std::move(a)); } while ( eat(Tok::COMMA) );
			if ( !eat(Tok::RPAREN) ) return fail("expected , or )");
			return true;
		};
		return fail("expected a value");
	}
};

string quote ( const string &v ) { return v.find('\'') == string::npos ? "'" + v + "'" : "\"" + v + "\""; }

string test_string ( const NodeTest &t ) {
	switch ( t.kind ) {
		case NodeTest::NODE: return "node()";
		case NodeTest::TEXT: return "text()";
		case NodeTest::COMMENT: return "comment()";
		case NodeTest::PI: return "processing-instruction(" + ( t.local.empty() ? string() : quote(t.local) ) + ")";
		default: return t.prefix.empty() ? t.local : t.prefix + ":" + t.local;
	};
}

string steps_string ( const vector<LStep> &steps ) {
	string out;
	for ( const LStep &st : steps ) {
		out += string(" ") + axis_name(st.axis) + "::" + test_string(st.test);
		for ( const Expr &p : st.preds ) out += "[" + xpath_string(p) + "]";
	};
	return out;
}

}

bool parse_xpath ( const string &text, Expr &out, string &err ) {
	Lexer lx(text);
	if ( !lx.run() ) { err = lx.err; return false; };
	Parser ps(text, lx.toks);
	if ( !ps.expr(out) ) { err = ps.err; return false; };
	if ( ps.cur().type != Tok::END ) { err = "unexpected '" + ( ps.cur().text.empty() ? ps.cur().local : ps.cur().text ) + "'" + ps.where(); return false; };
	return true;
}

string xpath_string ( const Expr &e ) {
	static const char *ops[] = { "or", "and", "=", "!=", "<", "<=", ">", ">=", "+", "-", "*", "div", "mod" };
	switch ( e.kind ) {
		case Expr::LITERAL: return quote(e.str);
		case Expr::NUMBER: { char b[64]; snprintf(b, sizeof b, "%g", e.num); return b; };
		case Expr::VAR: return "$" + e.str;
		case Expr::FUNC: { string o = "(" + e.str + "()"; for ( auto &a : e.args ) o += " " + xpath_string(a); return o + ")"; };
		case Expr::NEG: return "(neg " + xpath_string(e.args[0]) + ")";
		case Expr::UNION: return "(| " + xpath_string(e.args[0]) + " " + xpath_string(e.args[1]) + ")";
		case Expr::PATH: return string("(path") + ( e.absolute ? " /" : "" ) + steps_string(e.steps) + ")";
		case Expr::FILTER: {
			string o = "(filter " + xpath_string(e.args[0]);
			for ( auto &p : e.preds ) o += "[" + xpath_string(p) + "]";
			return o + steps_string(e.steps) + ")";
		};
		default: return string("(") + ops[e.kind] + " " + xpath_string(e.args[0]) + " " + xpath_string(e.args[1]) + ")";
	};
}

}
