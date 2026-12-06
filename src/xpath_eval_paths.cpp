// xmlindexer — the step-by-step evaluator: paths: element, text and general steps (see xpath_eval_impl.hpp)
#include "xpath_eval_impl.hpp"

using namespace std;

namespace xmlindexer {

namespace xpe {

// whether a step from elements must go the general way: it gives comments, PIs or namespace nodes, or node()
// gives text, comments or PIs that count (they do unless the next step drops them: child, descendant, attribute,
// namespace, or a name test on self or descendant-or-self, and no predicate of the step looks at them)
bool Eval::drops_leaves ( const LStep &next ) {
	switch ( next.axis ) {
		case Axis::CHILD: case Axis::DESCENDANT: case Axis::ATTRIBUTE: case Axis::NAMESPACE: return true;
		case Axis::SELF: case Axis::DESCENDANT_OR_SELF: return next.test.kind == NodeTest::NAME;
		default: return false;
	};
}

bool Eval::general_step_needed ( const vector<LStep> &st, size_t i, Axis a ) {
	const LStep &s = st[i];
	if ( s.test.kind == NodeTest::COMMENT || s.test.kind == NodeTest::PI || a == Axis::NAMESPACE ) return true;
	if ( s.test.kind != NodeTest::NODE ) return false;
	switch ( a ) {
		case Axis::CHILD: case Axis::DESCENDANT: case Axis::DESCENDANT_OR_SELF: case Axis::FOLLOWING:
		case Axis::FOLLOWING_SIBLING: case Axis::PRECEDING: case Axis::PRECEDING_SIBLING:
			return !( i + 1 < st.size() && s.preds.empty() && drops_leaves(st[i + 1]) );
		default: return false;
	};
}

// the steps ST from the elements SET, the text nodes TS (TEXT), or any nodes (GSTART)
bool Eval::walk ( vector<Node> set, vector<TextNode> ts, bool text, const vector<LStep> &st, Val &out, vector<GNode> *gstart ) {
	enum { ELEMS, TEXTS, GEN } m = gstart ? GEN : text ? TEXTS : ELEMS;
	vector<GNode> gs;
	if ( gstart ) gs = std::move(*gstart);
	for ( size_t i = 0; i < st.size(); i++ ) {
		const LStep *s = &st[i];
		Axis a = s->axis;
		// descendant-or-self::node()/child::E (//E) is descendant::E when E's predicates do not count positions
		if ( m != TEXTS && a == Axis::DESCENDANT_OR_SELF && s->test.kind == NodeTest::NODE && s->preds.empty() && i + 1 < st.size()
			&& st[i + 1].axis == Axis::CHILD && !any_positional(st[i + 1]) ) {
			s = &st[++i];
			a = Axis::DESCENDANT;
		};
		if ( m == TEXTS ) {
			bool selfnode = a == Axis::SELF && ( s->test.kind == NodeTest::NODE || s->test.kind == NodeTest::TEXT );
			bool up = ( a == Axis::PARENT || a == Axis::ANCESTOR || a == Axis::ANCESTOR_OR_SELF || a == Axis::SELF )
				&& s->test.kind == NodeTest::NAME;
			up = up || ( ( a == Axis::PARENT || a == Axis::ANCESTOR ) && s->test.kind == NodeTest::NODE );
			if ( selfnode ) {
				// self::node(), self::text(): the text nodes themselves
				for ( const Expr &p : s->preds ) if ( !filter_texts(ts, p, true) ) return false;
				continue;
			};
			if ( up ) {
				// their parents and ancestors are elements: those of the parents (self::E: no element)
				set.clear();
				if ( a != Axis::SELF ) { for ( const TextNode &t : ts ) set.push_back(t.parent + 1); sort_unique(set); };
				ts.clear();
				m = ELEMS;
				a = a == Axis::PARENT || a == Axis::SELF ? Axis::SELF : Axis::ANCESTOR_OR_SELF;
				if ( !element_step(set, *s, a) ) return false;
				continue;
			};
			gs = general(ts);
			m = GEN;
		} else if ( m == ELEMS ) {
			if ( a == Axis::ATTRIBUTE && i + 1 == st.size() && s->preds.empty() ) return attributes(set, *s, out);
			bool fast_text = s->test.kind == NodeTest::TEXT && ( a == Axis::CHILD || a == Axis::DESCENDANT || a == Axis::DESCENDANT_OR_SELF
				|| a == Axis::SELF || a == Axis::PARENT || a == Axis::ANCESTOR || a == Axis::ANCESTOR_OR_SELF );
			if ( fast_text ) {
				if ( !any_positional(*s) ) {
					if ( !text_axis(set, a, ts) ) return false;
					for ( const Expr &p : s->preds ) if ( !filter_texts(ts, p, false) ) return false;
				} else {
					vector<TextNode> part;
					for ( Node n : set ) {
						if ( !text_axis(vector<Node>{ n }, a, part) ) return false;
						for ( const Expr &p : s->preds ) if ( !filter_texts(part, p, true) ) return false;
						ts.insert(ts.end(), part.begin(), part.end());
					};
					sort(ts.begin(), ts.end());
					ts.erase(unique(ts.begin(), ts.end()), ts.end());
				};
				set.clear();
				m = TEXTS;
				continue;
			};
			if ( a != Axis::ATTRIBUTE && s->test.kind != NodeTest::TEXT && !general_step_needed(st, i, a) ) {
				if ( !element_step(set, *s, a) ) return false;
				continue;
			};
			gs = general(set);
			m = GEN;
		};
		if ( !general_step(gs, *s, a) ) return false;
	};
	out = Val();
	if ( m == GEN ) { out = normalize(std::move(gs)); return true; };
	if ( m == TEXTS ) { out.t = VType::TEXTS; out.texts = std::move(ts); return true; };
	out.t = VType::NODES;
	out.nodes = std::move(set);
	return true;
}

vector<GNode> Eval::general ( const vector<Node> &set ) {
	vector<GNode> g;
	g.reserve(set.size());
	for ( Node n : set ) g.push_back(n == DOC ? tree.document() : tree.element(n - 1));
	return g;
}

vector<GNode> Eval::general ( const vector<TextNode> &ts ) {
	vector<GNode> g;
	g.reserve(ts.size());
	for ( const TextNode &t : ts ) { GNode x; x.kind = GNode::TEXT; x.e = t.parent; x.start = t.start; x.end = t.end; g.push_back(std::move(x)); };
	return g;
}

// any node-set as general nodes, in document order
// TAKE: V's strings may move (V is not used after)
bool Eval::general ( const Val &v, vector<GNode> &out, bool take ) {
	switch ( v.t ) {
		case VType::NODES: out = general(v.nodes); return true;
		case VType::TEXTS: out = general(v.texts); return true;
		case VType::MIXED: if ( take ) out = std::move(const_cast<Val &>(v).items); else out = v.items; return true;
		case VType::ATTRS:
			out.clear();
			out.reserve(v.atts.size());
			for ( const Att &a : v.atts ) {
				GNode x; x.kind = GNode::ATTRIBUTE; x.e = a.e; x.k = a.k;
				if ( take ) { x.name = std::move(const_cast<Att &>(a).name); x.value = std::move(const_cast<Att &>(a).v); }
				else { x.name = a.name; x.value = a.v; };
				if ( a.k == KNOWN_LATER ) { bool found; string val; unsigned k = 0; if ( !attr(a.e, x.name, found, &val, &k) ) return false; x.k = k; };
				out.push_back(std::move(x));
			};
			return true;
		default: return fail("a node-set is needed here");
	};
}

// general nodes as the simplest value: elements, attributes or text when they are only that
Val Eval::normalize ( vector<GNode> &&gs ) {
	Val v;
	bool el = true, at = true, tx = true;
	for ( const GNode &g : gs ) {
		if ( g.kind != GNode::ELEMENT && g.kind != GNode::DOCUMENT ) el = false;
		if ( g.kind != GNode::ATTRIBUTE ) at = false;
		if ( g.kind != GNode::TEXT ) tx = false;
	};
	if ( gs.empty() ) { v.t = VType::MIXED; return v; };
	if ( el ) { v.t = VType::NODES; for ( const GNode &g : gs ) v.nodes.push_back(g.kind == GNode::DOCUMENT ? DOC : g.e + 1); return v; };
	if ( at ) { v.t = VType::ATTRS; for ( GNode &g : gs ) v.atts.push_back(Att{g.e, g.k, std::move(g.name), std::move(g.value)}); return v; };
	if ( tx ) { v.t = VType::TEXTS; for ( const GNode &g : gs ) v.texts.push_back(TextNode{g.start, g.end, g.e}); return v; };
	v.t = VType::MIXED;
	v.items = std::move(gs);
	return v;
}

// the node test of a step on axis A, for general nodes
bool Eval::gtest ( const NodeTest &t, Axis a, Tree::Test &out ) {
	GNode::Kind principal = a == Axis::ATTRIBUTE ? GNode::ATTRIBUTE : a == Axis::NAMESPACE ? GNode::NAMESPACE : GNode::ELEMENT;
	switch ( t.kind ) {
		case NodeTest::NODE: out = [] ( const GNode & ) { return true; }; return true;
		case NodeTest::TEXT: out = [] ( const GNode &g ) { return g.kind == GNode::TEXT; }; return true;
		case NodeTest::COMMENT: out = [] ( const GNode &g ) { return g.kind == GNode::COMMENT; }; return true;
		case NodeTest::PI: { string target = t.local; out = [target] ( const GNode &g ) { return g.kind == GNode::PI && ( target.empty() || g.name == target ); }; return true; };
		default: break;
	};
	if ( principal == GNode::ELEMENT ) {
		const Sel *sl = sel(t);
		if ( !sl ) return false;
		out = [this, sl] ( const GNode &g ) { return g.kind == GNode::ELEMENT && test(g.e + 1, *sl); };
		return true;
	};
	if ( principal == GNode::NAMESPACE ) {
		// namespace nodes have a name (the prefix) and no namespace: a prefixed test matches none
		string local = t.local; bool none = !t.prefix.empty();
		out = [local, none] ( const GNode &g ) { return g.kind == GNode::NAMESPACE && !none && ( local == "*" || g.name == local ); };
		return true;
	};
	if ( t.local == "*" ) { out = [] ( const GNode &g ) { return g.kind == GNode::ATTRIBUTE; }; return true; };
	string w;
	if ( !written(t.prefix.empty() ? t.local : t.prefix + ":" + t.local, w) ) return false;
	out = [w] ( const GNode &g ) { return g.kind == GNode::ATTRIBUTE && g.name == w; };
	return true;
}

// [n] with a literal number first: the axis is read only so far
u64 Eval::first_position ( const LStep &s ) {
	if ( s.preds.empty() || s.preds[0].kind != Expr::NUMBER ) return 0;
	double n = s.preds[0].num;
	return n >= 1 && n == floor(n) ? (u64)n : 0;
}

bool Eval::general_step ( vector<GNode> &gs, const LStep &s, Axis a ) {
	Tree::Test test;
	if ( !gtest(s.test, a, test) ) return false;
	vector<GNode> next;
	if ( !any_positional(s) ) {
		for ( const GNode &g : gs ) if ( !tree.axis(g, a, test, next) ) return fail(tree.err);
		tree.sort_unique(next);
		for ( const Expr &p : s.preds ) if ( !filter_general(next, p, false) ) return false;
	} else {
		u64 limit = first_position(s);
		vector<GNode> part;
		for ( const GNode &g : gs ) {
			part.clear();
			if ( !tree.axis(g, a, test, part, limit) ) return fail(tree.err);
			for ( const Expr &p : s.preds ) if ( !filter_general(part, p, true) ) return false;
			next.insert(next.end(), part.begin(), part.end());
		};
		tree.sort_unique(next);
	};
	gs.swap(next);
	return true;
}

// keep the general nodes of LIST (axis order) for which P holds; POS: with their positions
bool Eval::filter_general ( vector<GNode> &list, const Expr &p, bool pos ) {
	vector<GNode> kept;
	u64 size = list.size();
	bool number = type(p) == VType::NUMBER;
	bool plain = !is_positional(p);
	for ( u64 i = 0; i < size; i++ ) {
		const GNode &g = list[i];
		Ctx c{DOC, pos ? i + 1 : 0, pos ? size : 0};
		TextNode tn{0, 0, 0};
		switch ( g.kind ) {
			case GNode::DOCUMENT: break;
			case GNode::ELEMENT: c.n = g.e + 1; break;
			case GNode::TEXT: tn = TextNode{g.start, g.end, g.e}; c.n = g.e + 1; c.t = &tn; break;
			case GNode::ATTRIBUTE: case GNode::NAMESPACE: c.n = g.e + 1; c.g = &g; break;
			default: c.n = g.e == Index::NONE ? DOC : g.e + 1; c.g = &g; break;
		};
		bool ok;
		if ( plain ) { if ( !truth(p, c, ok) ) return false; }
		else { Val v; if ( !eval(p, c, v) ) return false; ok = number ? v.n == (double)c.pos : boolean(v); };
		if ( ok ) kept.push_back(g);
	};
	list.swap(kept);
	return true;
}

// one step on axis A from the elements of SET, which it replaces
bool Eval::element_step ( vector<Node> &set, const LStep &s, Axis a ) {
	const Sel *sl = sel(s.test);
	if ( !sl ) return false;
	vector<Node> next;
	if ( set.empty() ) return true;
	if ( !any_positional(s) ) {
		axis_all(set, a, *sl, next);
		for ( const Expr &p : s.preds ) {
			if ( !narrow(next, p, *sl) ) return false;
			if ( !filter(next, p, false) ) return false;
		};
	} else {
		vector<Node> part;
		for ( Node n : set ) {
			part.clear();
			axis(n, a, *sl, part);
			for ( const Expr &p : s.preds ) if ( !filter(part, p, true) ) return false;
			next.insert(next.end(), part.begin(), part.end());
		};
		sort_unique(next);
	};
	set.swap(next);
	return true;
}

// the text nodes on axis A (child, descendant, descendant-or-self; the others have none) from the elements of SET
// (ascending), in document order
bool Eval::text_axis ( const vector<Node> &set, Axis a, vector<TextNode> &out ) {
	out.clear();
	if ( a == Axis::CHILD ) {
		for ( Node n : set ) if ( n != DOC && !tr.children(n - 1, out, err) ) return false;
		return true;
	};
	if ( a != Axis::DESCENDANT && a != Axis::DESCENDANT_OR_SELF ) return true;
	// ranges merged, as for elements; the text of each element in them, then in document order
	bool started = false; u64 covered = 0;
	for ( Node n : set ) {
		if ( started && n != DOC && n - 1 <= covered ) continue;
		if ( !N ) break;
		u64 lo = n == DOC ? 0 : n - 1, hi = n == DOC ? N - 1 : n - 1 + ix.size[n - 1];
		for ( u64 e = lo; e <= hi; e++ ) if ( !tr.children(e, out, err) ) return false;
		covered = hi; started = true;
	};
	sort(out.begin(), out.end());
	return true;
}

// keep the text nodes of LIST for which P holds; POS: with their positions
bool Eval::filter_texts ( vector<TextNode> &list, const Expr &p, bool pos ) {
	vector<TextNode> kept;
	u64 size = list.size();
	bool number = type(p) == VType::NUMBER;
	for ( u64 i = 0; i < size; i++ ) {
		Ctx c{list[i].parent + 1, pos ? i + 1 : 0, pos ? size : 0, &list[i]};
		Val v;
		if ( !eval(p, c, v) ) return false;
		if ( number ? v.n == (double)c.pos : boolean(v) ) kept.push_back(list[i]);
	};
	list.swap(kept);
	return true;
}

bool Eval::any_positional ( const LStep &s ) {
	for ( const Expr &p : s.preds ) if ( is_positional(p) ) return true;
	return false;
}

}

}
