// xmlindexer — the step-by-step evaluator: expressions, and the entry points (see xpath_eval_impl.hpp)
#include "xpath_eval_impl.hpp"

using namespace std;

namespace xmlindexer {

namespace xpe {

// E's value as a reference: an absolute path inside a predicate from the cache (with the string values and sets
// a comparison keeps on it, so //w[. = //head/w] reads //head/w once), anything else evaluated into TMP
bool Eval::ref ( const Expr &e, const Ctx &c, Val &tmp, const Val *&out ) {
	if ( e.kind == Expr::PATH && e.absolute && ( c.n != DOC || c.t ) ) {
		auto it = values.find(&e);
		if ( it == values.end() ) {
			Val v;
			if ( !eval(e, c, v) ) return false;
			it = values.emplace(&e, std::move(v)).first;
		};
		out = &it->second;
		return true;
	};
	out = &tmp;
	return eval(e, c, tmp);
}

bool Eval::eval ( const Expr &e, const Ctx &c, Val &out ) {
	Val a, b;
	switch ( e.kind ) {
		case Expr::OR: case Expr::AND: {
			out = Val();
			return truth(e, c, out.b);
		};
		case Expr::EQ: case Expr::NE: case Expr::LT: case Expr::LE: case Expr::GT: case Expr::GE: {
			const Val *x, *y;
			if ( !ref(e.args[0], c, a, x) || !ref(e.args[1], c, b, y) ) return false;
			bool r = compare(*x, *y, e.kind);
			out = Val();
			out.b = r;
			return true;
		};
		case Expr::ADD: case Expr::SUB: case Expr::MUL: case Expr::DIV: case Expr::MOD: {
			if ( !eval(e.args[0], c, a) || !eval(e.args[1], c, b) ) return false;
			double x = num(a), y = num(b);
			out = Val();
			out.t = VType::NUMBER;
			switch ( e.kind ) {
				case Expr::ADD: out.n = x + y; break;
				case Expr::SUB: out.n = x - y; break;
				case Expr::MUL: out.n = x * y; break;
				case Expr::DIV: out.n = x / y; break;
				default: out.n = fmod(x, y); break;
			};
			return true;
		};
		case Expr::NEG:
			if ( !eval(e.args[0], c, a) ) return false;
			out = Val();
			out.t = VType::NUMBER;
			out.n = -num(a);
			return true;
		case Expr::UNION:
			if ( !eval(e.args[0], c, a) || !eval(e.args[1], c, b) ) return false;
			if ( a.t != b.t || a.t == VType::MIXED ) {
				// different kinds of nodes (or an empty general answer): merged the general way
				// both are in document order: merged, not sorted (a, b are not needed after: their strings move)
				vector<GNode> x, y, m;
				if ( !general(a, x, true) || !general(b, y, true) ) return false;
				m.reserve(x.size() + y.size());
				merge(make_move_iterator(x.begin()), make_move_iterator(x.end()), make_move_iterator(y.begin()), make_move_iterator(y.end()),
					back_inserter(m), [this] ( const GNode &p, const GNode &q ) { return tree.before(p, q); });
				m.erase(unique(m.begin(), m.end(), [this] ( const GNode &p, const GNode &q ) { return tree.same(p, q); }), m.end());
				out = normalize(std::move(m));
				return true;
			};
			out = std::move(a);
			if ( out.t == VType::NODES ) {
				out.nodes.insert(out.nodes.end(), b.nodes.begin(), b.nodes.end());
				sort_unique(out.nodes);
			} else if ( out.t == VType::TEXTS ) {
				out.texts.insert(out.texts.end(), b.texts.begin(), b.texts.end());
				sort(out.texts.begin(), out.texts.end());
				out.texts.erase(unique(out.texts.begin(), out.texts.end()), out.texts.end());
			} else {
				out.atts.insert(out.atts.end(), b.atts.begin(), b.atts.end());
				// values read from an index do not know their place in the start tag: the union needs it
				for ( Att &x : out.atts ) if ( x.k == KNOWN_LATER ) {
					bool found; string v; unsigned k = 0;
					if ( !attr(x.e, x.name, found, &v, &k) ) return false;
					x.k = k;
				};
				sort(out.atts.begin(), out.atts.end(), att_before);
				out.atts.erase(unique(out.atts.begin(), out.atts.end(), [] ( const Att &x, const Att &y ) { return x.e == y.e && x.k == y.k; }), out.atts.end());
			};
			return true;
		case Expr::PATH: {
			if ( !e.absolute ) {
				if ( c.g ) { vector<GNode> g{ *c.g }; return walk({}, {}, false, e.steps, out, &g); };
				return c.t ? walk({}, vector<TextNode>{ *c.t }, true, e.steps, out) : steps(vector<Node>{ c.n }, e.steps, out);
			};
			size_t k;
			vector<Node> set;
			if ( !planned(e, k, set) ) return false;
			if ( !k ) return steps(vector<Node>{ DOC }, e.steps, out);
			if ( k == e.steps.size() ) { out = Val(); out.t = VType::NODES; out.nodes = std::move(set); return true; };
			return steps(set, vector<LStep>(e.steps.begin() + k, e.steps.end()), out);
		};
		case Expr::FILTER: {
			if ( !eval(e.args[0], c, a) ) return false;
			if ( a.t == VType::MIXED || ( a.t == VType::ATTRS && ( !e.preds.empty() || !e.steps.empty() ) ) ) {
				vector<GNode> g;
				if ( !general(a, g) ) return false;
				for ( const Expr &p : e.preds ) if ( !filter_general(g, p, true) ) return false;
				if ( e.steps.empty() ) { out = normalize(std::move(g)); return true; };
				return walk({}, {}, false, e.steps, out, &g);
			};
			if ( a.t == VType::TEXTS ) {
				for ( const Expr &p : e.preds ) if ( !filter_texts(a.texts, p, true) ) return false;
				if ( e.steps.empty() ) { out = std::move(a); return true; };
				return walk({}, std::move(a.texts), true, e.steps, out);
			};
			if ( a.t != VType::NODES ) { out = std::move(a); return true; };   // attributes without more
			for ( const Expr &p : e.preds ) if ( !filter(a.nodes, p, true) ) return false;
			if ( e.steps.empty() ) { out = std::move(a); return true; };
			return steps(a.nodes, e.steps, out);
		};
		case Expr::LITERAL: out = of_string(e.str); return true;
		case Expr::NUMBER: out = Val(); out.t = VType::NUMBER; out.n = e.num; return true;
		case Expr::FUNC: return func(e, c, out);
		default: return fail("this expression is not supported: " + xpath_string(e));
	};
}

}

using namespace xpe;


const char *const XPATH_DOCUMENT_NODE = "the query selects the document node, not elements";

bool eval_xpath ( const Index &ix, const Expr &e, const Namespaces *nso, vector<u64> &out, string &err, Explain *ex ) {
	XResult r;
	out.clear();
	if ( !eval_xpath_value(ix, e, nso, r, err, ex) ) return false;
	if ( r.type == VType::MIXED && !r.items.empty() && r.items[0].kind == "document" ) { err = XPATH_DOCUMENT_NODE; return false; };
	if ( r.type != VType::NODES ) { err = "the query gives " + r.kind() + ", not elements"; return false; };
	out.swap(r.elements);
	return true;
}

bool eval_xpath_value ( const Index &ix, const Expr &e, const Namespaces *nso, XResult &out, string &err, Explain *ex ) {
	Eval ev(ix, nso, ex);
	Val v;
	out = XResult();
	if ( !ev.eval(e, Ctx{DOC, 1, 1}, v) || !ev.err.empty() ) { err = ev.err; return false; };
	// an empty answer of the general way: the type the query has
	if ( v.t == VType::MIXED && v.items.empty() ) v.t = xpath_type(e);
	// the document node among elements: given as a general node-set
	if ( v.t == VType::NODES && !v.nodes.empty() && v.nodes[0] == DOC ) {
		for ( Node n : v.nodes ) v.items.push_back(n == DOC ? ev.tree.document() : ev.tree.element(n - 1));
		v.t = VType::MIXED;
	};
	out.type = v.t;
	switch ( v.t ) {
		case VType::NODES:
			for ( Node n : v.nodes ) out.elements.push_back(n - 1);
			break;
		case VType::ATTRS:
			for ( Att &a : v.atts ) out.atts.push_back(XAtt{a.e, std::move(a.name), std::move(a.v)});
			break;
		case VType::TEXTS:
			for ( const TextNode &t : v.texts ) {
				XText x{t.start, t.end, t.parent, ""};
				if ( !ev.tr.value(t, x.value, err) ) return false;
				out.texts.push_back(std::move(x));
			};
			break;
		case VType::MIXED:
			for ( GNode &g : v.items ) {
				XItem x;
				static const char *kinds[] = { "document", "element", "namespace", "attribute", "text", "comment", "processing-instruction" };
				x.kind = kinds[g.kind];
				if ( g.kind == GNode::DOCUMENT ) { x.element = Index::NONE; out.items.push_back(std::move(x)); continue; };
				x.element = g.e; x.start = g.start; x.end = g.end; x.name = g.name;
				if ( g.kind == GNode::TEXT ) { if ( !ev.tr.value(TextNode{g.start, g.end, g.e}, x.value, err) ) return false; }
				else if ( g.kind != GNode::ELEMENT ) x.value = g.value;
				out.items.push_back(std::move(x));
			};
			break;
		case VType::STRING: out.str = v.s; break;
		case VType::NUMBER: out.num = v.n; break;
		default: out.b = v.b; break;
	};
	if ( !ev.err.empty() ) { err = ev.err; return false; };
	if ( ex ) ex->add("start tags parsed: " + to_string(ev.parsed) + "; text read with expat: " + to_string(ev.tr.parsed) + " times");
	return true;
}

string XResult::text () const {
	switch ( type ) {
		case VType::STRING: return str;
		case VType::NUMBER: return xpath_numstr(num);
		case VType::BOOLEAN: return b ? "true" : "false";
		default: return "";
	};
}

string XResult::kind () const {
	switch ( type ) {
		case VType::NODES: return "elements";
		case VType::ATTRS: return "attributes";
		case VType::TEXTS: return "text nodes";
		case VType::MIXED: return "nodes other than elements";
		case VType::STRING: return "a string";
		case VType::NUMBER: return "a number";
		default: return "true or false";
	};
}

}
