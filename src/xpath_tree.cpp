// xmlindexer — the full XPath tree (see xpath_tree.hpp)
#include "xpath_tree.hpp"
#include "starttag.hpp"
#include <algorithm>
#include <memory>

using namespace std;

namespace xmlindexer {

static const char *XML_NS = "http://www.w3.org/XML/1998/namespace";

GNode Tree::leaf ( const Leaf &l ) {
	GNode g;
	g.kind = l.kind == Leaf::TEXT ? GNode::TEXT : l.kind == Leaf::COMMENT ? GNode::COMMENT : GNode::PI;
	g.e = l.parent; g.start = l.start; g.end = l.end;
	g.name = l.target; g.value = l.data;
	return g;
}

pair<u64, u64> Tree::key ( const GNode &n ) const {
	switch ( n.kind ) {
		case GNode::DOCUMENT: return make_pair(0, 0);
		case GNode::ELEMENT: return make_pair(ix.start[n.e], 1);
		case GNode::NAMESPACE: return make_pair(ix.start[n.e], 2 + (u64)n.k);
		case GNode::ATTRIBUTE: return make_pair(ix.start[n.e], 2 + ( 1ULL << 32 ) + n.k);
		default: return make_pair(n.start, 1);
	};
}

void Tree::sort_unique ( vector<GNode> &v ) const {
	auto order = [this] ( const GNode &a, const GNode &b ) { return before(a, b); };
	if ( !is_sorted(v.begin(), v.end(), order) ) sort(v.begin(), v.end(), order);
	v.erase(unique(v.begin(), v.end(), [this] ( const GNode &a, const GNode &b ) { return same(a, b); }), v.end());
}

bool Tree::parent ( const GNode &n, GNode &out ) const {
	switch ( n.kind ) {
		case GNode::DOCUMENT: return false;
		case GNode::ELEMENT: {
			u64 p = ix.parent_of(n.e);
			out = p == Index::NONE ? document() : element(p);
			return true;
		};
		case GNode::NAMESPACE: case GNode::ATTRIBUTE: out = element(n.e); return true;
		default: out = n.e == Index::NONE ? document() : element(n.e); return true;
	};
}

bool Tree::document_leaves () {
	if ( outer ) return true;
	if ( !tr.document_leaves(prolog, epilog, err) ) return false;
	outer = true;
	return true;
}

bool Tree::leaves ( u64 e, vector<GNode> &out, const Test *test ) {
	vector<Leaf> ls;
	if ( !tr.leaves(e, ls, err) ) return false;
	for ( const Leaf &l : ls ) { GNode g = leaf(l); if ( !test || (*test)(g) ) out.push_back(std::move(g)); };
	return true;
}

bool Tree::children ( const GNode &n, vector<GNode> &out ) {
	const vector<GNode> *k = child_list(n);
	if ( !k ) return false;
	out = *k;
	return true;
}

// the child list of N, from a small cache (valid until the next call): document order alternates between a few
// parents (a token's text, then the sentence's space, then the next token's), so one entry is not enough
const vector<GNode> *Tree::child_list ( const GNode &n ) {
	u64 id = n.kind == GNode::DOCUMENT ? Index::NONE : n.e;
	for ( Kids &c : kids ) if ( c.ok && c.of == id ) { c.used = ++clock; return &c.list; };
	Kids *c = &kids[0];
	for ( Kids &x : kids ) if ( !x.ok || x.used < c->used ) c = &x;
	c->list.clear();
	c->ok = false;
	vector<GNode> &list = c->list;
	if ( n.kind == GNode::DOCUMENT ) {
		if ( !document_leaves() ) return nullptr;
		for ( const Leaf &l : prolog ) list.push_back(leaf(l));
		if ( ix.elements() ) list.push_back(element(0));
		for ( const Leaf &l : epilog ) list.push_back(leaf(l));
	} else if ( n.kind == GNode::ELEMENT ) {
		if ( !leaves(n.e, list) ) return nullptr;
		u64 last = n.e + ix.size[n.e];
		for ( u64 ch = n.e + 1; ch <= last; ch += ix.size[ch] + 1 ) list.push_back(element(ch));
		sort(list.begin(), list.end(), [this] ( const GNode &a, const GNode &b ) { return before(a, b); });
	};
	c->of = id; c->ok = true; c->used = ++clock;
	return &list;
}

bool Tree::attributes ( u64 e, vector<GNode> &out ) {
	StartTag t;
	if ( !parse_starttag(ix.starttag(e), t, err) ) return false;
	for ( size_t i = 0; i < t.atts.size(); i++ ) {
		GNode g;
		g.kind = GNode::ATTRIBUTE; g.e = e; g.k = (unsigned)i;
		g.name = t.atts[i].first; g.value = t.atts[i].second;
		out.push_back(std::move(g));
	};
	return true;
}

// the namespaces in scope at E (prefix "" = the default namespace), sorted by prefix; xml always. A start tag
// without "xmlns" declares nothing, so it is not parsed
const vector<pair<string, string>> *Tree::scope ( u64 e ) {
	if ( sid.empty() ) {
		sid.assign(ix.elements(), 0);
		scopes.assign(2, {});
		scopes[1].push_back(make_pair(string("xml"), string(XML_NS)));   // 1: the document's (xml alone)
	};
	if ( sid[e] ) return &scopes[sid[e]];
	vector<u64> chain;
	for ( u64 a = e; a != Index::NONE && !sid[a]; a = ix.parent_of(a) ) chain.push_back(a);
	for ( size_t i = chain.size(); i-- > 0; ) {
		u64 a = chain[i], p = ix.parent_of(a);
		unsigned from = p == Index::NONE ? 1 : sid[p];
		string_view tag = ix.starttag(a);
		if ( tag.find("xmlns") == string_view::npos ) { sid[a] = from; continue; };
		StartTag t;
		if ( !parse_starttag(tag, t, err) ) return nullptr;
		if ( t.nsdecls.empty() ) { sid[a] = from; continue; };
		vector<pair<string, string>> s = scopes[from];
		for ( auto &d : t.nsdecls ) {
			auto it = find_if(s.begin(), s.end(), [&] ( const pair<string, string> &x ) { return x.first == d.first; });
			if ( it != s.end() ) s.erase(it);
			if ( !d.second.empty() ) s.push_back(d);   // xmlns="" undeclares the default namespace
		};
		sort(s.begin(), s.end());
		scopes.push_back(std::move(s));
		sid[a] = (unsigned)scopes.size() - 1;
	};
	return &scopes[sid[e]];
}

bool Tree::namespaces ( u64 e, vector<GNode> &out ) {
	const vector<pair<string, string>> *s = scope(e);
	if ( !s ) return false;
	for ( size_t i = 0; i < s->size(); i++ ) {
		GNode g;
		g.kind = GNode::NAMESPACE; g.e = e; g.k = (unsigned)i;
		g.name = (*s)[i].first; g.value = (*s)[i].second;
		out.push_back(std::move(g));
	};
	return true;
}

bool Tree::descendants ( const GNode &n, bool self, const Test &test, vector<GNode> &out ) {
	size_t from = out.size();
	if ( self && test(n) ) out.push_back(n);
	u64 lo, hi;
	if ( n.kind == GNode::DOCUMENT ) {
		if ( !document_leaves() ) return false;
		for ( const Leaf &l : prolog ) { GNode g = leaf(l); if ( test(g) ) out.push_back(g); };
		for ( const Leaf &l : epilog ) { GNode g = leaf(l); if ( test(g) ) out.push_back(g); };
		if ( !ix.elements() ) return true;
		lo = 0; hi = ix.elements() - 1;
	} else if ( n.kind == GNode::ELEMENT ) {
		lo = n.e; hi = n.e + ix.size[n.e];
		if ( !leaves(n.e, out, &test) ) return false;
		lo++;
	} else return true;
	for ( u64 e = lo; e <= hi; e++ ) {
		GNode g = element(e);
		if ( test(g) ) out.push_back(g);
		if ( !leaves(e, out, &test) ) return false;
	};
	sort(out.begin() + from, out.end(), [this] ( const GNode &a, const GNode &b ) { return before(a, b); });
	return true;
}

u64 Tree::first_from ( u64 byte ) const {
	u64 lo = 0, hi = ix.elements();
	while ( lo < hi ) { u64 m = ( lo + hi ) / 2; if ( ix.start[m] < byte ) lo = m + 1; else hi = m; };
	return lo;
}

void Tree::containers ( const GNode &n, vector<u64> &out ) const {
	u64 a;
	switch ( n.kind ) {
		case GNode::DOCUMENT: return;
		case GNode::ELEMENT: a = ix.parent_of(n.e); break;
		case GNode::NAMESPACE: case GNode::ATTRIBUTE: a = n.e; break;
		default: a = n.e; break;
	};
	for ( ; a != Index::NONE; a = ix.parent_of(a) ) out.push_back(a);
}

// everything after N's end (for an attribute or namespace: after its element's start tag), in document order
bool Tree::following ( const GNode &n, const Test &test, vector<GNode> &out, u64 limit ) {
	u64 x;
	switch ( n.kind ) {
		case GNode::DOCUMENT: return true;
		case GNode::ELEMENT: x = ix.end_of(n.e); break;
		case GNode::NAMESPACE: case GNode::ATTRIBUTE: x = ix.start[n.e] + ix.stag[n.e]; break;
		default: x = n.end; break;
	};
	vector<GNode> pool, tmp;
	vector<u64> cont;
	containers(n, cont);
	for ( u64 c : cont ) {
		tmp.clear();
		if ( !leaves(c, tmp, &test) ) return false;
		for ( GNode &g : tmp ) if ( g.start >= x ) pool.push_back(std::move(g));
	};
	u64 N = ix.elements(), f = first_from(x), chunk = 64;
	// from before the root: the rest of the prolog
	if ( N && x < ix.start[0] ) {
		if ( !document_leaves() ) return false;
		for ( const Leaf &l : prolog ) { GNode g = leaf(l); if ( g.start >= x && test(g) ) pool.push_back(g); };
	};
	auto order = [this] ( const GNode &a, const GNode &b ) { return before(a, b); };
	for ( ;; ) {
		u64 h = min(N, f + chunk);
		for ( u64 e = f; e < h; e++ ) {
			GNode g = element(e);
			if ( test(g) ) pool.push_back(g);
			if ( !leaves(e, pool, &test) ) return false;
		};
		u64 w = h < N ? ix.start[h] : ~0ULL;
		if ( h == N ) {
			if ( !document_leaves() ) return false;
			for ( const Leaf &l : epilog ) { GNode g = leaf(l); if ( g.start >= x && test(g) ) pool.push_back(g); };
		};
		// what starts before the window's end is complete: it goes out in order
		sort(pool.begin(), pool.end(), order);
		size_t i = 0;
		for ( ; i < pool.size() && key(pool[i]).first < w; i++ ) {
			out.push_back(std::move(pool[i]));
			if ( limit && out.size() >= limit ) return true;
		};
		pool.erase(pool.begin(), pool.begin() + i);
		if ( h == N ) return true;
		f = h; chunk *= 2;
	};
}

// everything that ends before N's start, its ancestors excepted (attributes and namespaces: before their element),
// in reverse document order
bool Tree::preceding ( const GNode &n, const Test &test, vector<GNode> &out, u64 limit ) {
	u64 p;
	switch ( n.kind ) {
		case GNode::DOCUMENT: return true;
		case GNode::ELEMENT: case GNode::NAMESPACE: case GNode::ATTRIBUTE: p = ix.start[n.e]; break;
		default: p = n.start; break;
	};
	auto ends_before = [&] ( const GNode &g ) { return ( g.kind == GNode::ELEMENT ? ix.end_of(g.e) : g.end ) <= p; };
	vector<GNode> pool, tmp;
	u64 upper = ~0ULL;   // what starts at or after this has gone out already
	auto add_leaves = [&] ( u64 e ) {
		tmp.clear();
		if ( !leaves(e, tmp, &test) ) return false;
		for ( GNode &g : tmp ) if ( g.end <= p && g.start < upper ) pool.push_back(std::move(g));
		return true;
	};
	vector<u64> cont;
	containers(n, cont);
	for ( u64 c : cont ) if ( !add_leaves(c) ) return false;
	// from after the root: the epilog before N
	if ( ix.elements() && p >= ix.end_of(0) ) {
		if ( !document_leaves() ) return false;
		for ( const Leaf &l : epilog ) { GNode g = leaf(l); if ( g.end <= p && test(g) ) pool.push_back(g); };
	};
	u64 hi = first_from(p), chunk = 64;   // elements [0, hi) start before P
	auto order = [this] ( const GNode &a, const GNode &b ) { return before(b, a); };
	for ( ;; ) {
		u64 g0 = hi > chunk ? hi - chunk : 0;
		for ( u64 e = g0; e < hi; e++ ) {
			GNode g = element(e);
			if ( ends_before(g) && test(g) ) pool.push_back(g);
			if ( !add_leaves(e) ) return false;
		};
		// leaves of elements that start before the window but reach into it: the window's first element's ancestors
		if ( g0 < hi ) for ( u64 a = ix.parent_of(g0); a != Index::NONE; a = ix.parent_of(a) ) if ( !add_leaves(a) ) return false;
		u64 w = g0 < ix.elements() && g0 > 0 ? ix.start[g0] : 0;
		if ( g0 == 0 ) {
			if ( !document_leaves() ) return false;
			for ( const Leaf &l : prolog ) { GNode g = leaf(l); if ( g.end <= p && test(g) ) pool.push_back(g); };
		};
		sort(pool.begin(), pool.end(), order);
		pool.erase(unique(pool.begin(), pool.end(), [this] ( const GNode &a, const GNode &b ) { return same(a, b); }), pool.end());
		size_t i = 0;
		for ( ; i < pool.size() && key(pool[i]).first >= w; i++ ) {
			out.push_back(std::move(pool[i]));
			if ( limit && out.size() >= limit ) return true;
		};
		pool.erase(pool.begin(), pool.begin() + i);
		if ( g0 == 0 ) return true;
		upper = w;
		hi = g0; chunk *= 2;
	};
}

bool Tree::axis ( const GNode &n, Axis a, const Test &test, vector<GNode> &out, u64 limit ) {
	size_t from = out.size();
	auto full = [&] () { return limit && out.size() - from >= limit; };
	switch ( a ) {
		case Axis::SELF: if ( test(n) ) out.push_back(n); return true;
		case Axis::CHILD: {
			if ( n.kind != GNode::DOCUMENT && n.kind != GNode::ELEMENT ) return true;
			vector<GNode> k;
			if ( !children(n, k) ) return false;
			for ( GNode &g : k ) { if ( test(g) ) out.push_back(std::move(g)); if ( full() ) break; };
			return true;
		};
		case Axis::DESCENDANT: return descendants(n, false, test, out);
		case Axis::DESCENDANT_OR_SELF: return descendants(n, true, test, out);
		case Axis::PARENT: { GNode p; if ( parent(n, p) && test(p) ) out.push_back(p); return true; };
		case Axis::ANCESTOR_OR_SELF: if ( test(n) ) out.push_back(n); [[fallthrough]];
		case Axis::ANCESTOR: {
			GNode p, c = n;
			while ( parent(c, p) ) { if ( test(p) ) out.push_back(p); c = p; };
			return true;
		};
		case Axis::FOLLOWING_SIBLING: case Axis::PRECEDING_SIBLING: {
			if ( n.kind == GNode::DOCUMENT || n.kind == GNode::ATTRIBUTE || n.kind == GNode::NAMESPACE ) return true;
			GNode p;
			parent(n, p);
			const vector<GNode> *kp = child_list(p);   // the tests below only look at nodes: the list stays
			if ( !kp ) return false;
			const vector<GNode> &k = *kp;
			auto at = lower_bound(k.begin(), k.end(), n, [this] ( const GNode &x, const GNode &y ) { return before(x, y); });
			if ( at == k.end() || !same(*at, n) ) return true;
			if ( a == Axis::FOLLOWING_SIBLING ) {
				for ( auto it = at + 1; it != k.end(); ++it ) { if ( test(*it) ) out.push_back(*it); if ( full() ) break; };
			} else {
				for ( auto it = at; it != k.begin(); ) { --it; if ( test(*it) ) out.push_back(*it); if ( full() ) break; };
			};
			return true;
		};
		case Axis::FOLLOWING: return following(n, test, out, limit);
		case Axis::PRECEDING: return preceding(n, test, out, limit);
		case Axis::ATTRIBUTE: {
			if ( n.kind != GNode::ELEMENT ) return true;
			vector<GNode> as;
			if ( !attributes(n.e, as) ) return false;
			for ( GNode &g : as ) if ( test(g) ) out.push_back(std::move(g));
			return true;
		};
		case Axis::NAMESPACE: {
			if ( n.kind != GNode::ELEMENT ) return true;
			vector<GNode> ns;
			if ( !namespaces(n.e, ns) ) return false;
			for ( GNode &g : ns ) if ( test(g) ) out.push_back(std::move(g));
			return true;
		};
	};
	return true;
}

}
