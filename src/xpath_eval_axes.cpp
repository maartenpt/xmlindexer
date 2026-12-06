// xmlindexer — the step-by-step evaluator: names, attributes and the element axes (see xpath_eval_impl.hpp)
#include "xpath_eval_impl.hpp"

using namespace std;

namespace xmlindexer {

namespace xpe {

const Sel *Eval::sel ( const NodeTest &t ) {
	string key = t.kind == NodeTest::NODE ? string("\x01node") : t.prefix + "\x01" + t.local;
	auto it = sels.find(key);
	if ( it != sels.end() ) return &it->second;
	Sel s;
	if ( t.kind == NodeTest::NODE ) s.all = true;
	else {
		if ( !resolve_names(ix, t.prefix, t.local, nso, s.in, err) ) return nullptr;
		s.any = true;
		for ( u64 g = 0; g < s.in.size(); g++ ) { if ( s.in[g] ) s.ids.push_back(g); else s.any = false; };
	};
	return &sels.emplace(key, std::move(s)).first->second;
}

bool Eval::test ( Node n, const Sel &s ) const {
	if ( s.all ) return true;
	if ( n == DOC ) return false;
	return s.any || s.in[ix.name[n - 1]];
}

// the attribute name as written in the document (strict mode resolves the prefix)
bool Eval::written ( const string &att, string &out ) {
	auto it = attnames.find(att);
	if ( it != attnames.end() ) { out = it->second; return true; };
	string w = att;
	if ( !resolve_attribute(ix, w, nso, err) ) return false;
	attnames[att] = w;
	out = w;
	return true;
}

const StartTag *Eval::tag ( u64 e ) {
	if ( e == tag_e ) return &tag_t;
	tag_t = StartTag();
	tag_e = ~0ULL;
	parsed++;
	if ( !parse_starttag(ix.starttag(e), tag_t, err) ) return nullptr;
	tag_e = e;
	return &tag_t;
}

bool Eval::is_positional ( const Expr &p ) {
	auto it = positionals.find(&p);
	if ( it == positionals.end() ) it = positionals.emplace(&p, positional(p) ? 1 : 0).first;
	return it->second;
}

VType Eval::type ( const Expr &p ) {
	auto it = types.find(&p);
	if ( it == types.end() ) it = types.emplace(&p, xpath_type(p)).first;
	return it->second;
}

// element E's attribute ATT (as written): found (VAL) or not; false only on an error
bool Eval::attr ( u64 e, const string &att, bool &found, string *val, unsigned *k ) {
	found = false;
	if ( ix.att_total(ix.name[e], att) == 0 ) return true;
	const StartTag *t = tag(e);
	if ( !t ) return false;
	for ( size_t i = 0; i < t->atts.size(); i++ ) if ( t->atts[i].first == att ) {
		found = true;
		if ( val ) *val = t->atts[i].second;
		if ( k ) *k = (unsigned)i;
		return true;
	};
	return true;
}

// the elements in [LO, HI] that S matches, as nodes, ascending
void Eval::range ( u64 lo, u64 hi, const Sel &s, vector<Node> &out ) {
	if ( lo > hi || lo >= N ) return;
	if ( hi >= N ) hi = N - 1;
	if ( s.all || s.any ) { for ( u64 c = lo; c <= hi; c++ ) out.push_back(c + 1); return; };
	size_t from = out.size();
	vector<u64> tmp;
	for ( u64 g : s.ids ) ix.byname[g].range(lo, hi, tmp);
	if ( s.ids.size() > 1 ) sort(tmp.begin(), tmp.end());
	out.reserve(from + tmp.size());
	for ( u64 c : tmp ) out.push_back(c + 1);
}

Node Eval::parent ( Node n ) const {
	if ( n == DOC ) return DOC;   // callers check for DOC first
	u64 p = ix.parent_of(n - 1);
	return p == Index::NONE ? DOC : p + 1;
}

// the first and last element below N (LO > HI: none)
void Eval::below ( Node n, u64 &lo, u64 &hi ) const {
	if ( n == DOC ) { lo = 0; hi = N ? N - 1 : 0; if ( !N ) lo = 1; return; };
	lo = n; hi = n - 1 + ix.size[n - 1];
}

void Eval::children ( Node n, const Sel &s, vector<Node> &out ) {
	u64 lo, hi;
	below(n, lo, hi);
	for ( u64 c = lo; c <= hi && c < N; c += ix.size[c] + 1 ) if ( test(c + 1, s) ) out.push_back(c + 1);
}

// the axis from one node, in axis order
void Eval::axis ( Node n, Axis a, const Sel &s, vector<Node> &out ) {
	u64 lo, hi;
	switch ( a ) {
		case Axis::SELF: if ( test(n, s) ) out.push_back(n); return;
		case Axis::CHILD: children(n, s, out); return;
		case Axis::DESCENDANT: below(n, lo, hi); range(lo, hi, s, out); return;
		case Axis::DESCENDANT_OR_SELF: if ( test(n, s) ) out.push_back(n); below(n, lo, hi); range(lo, hi, s, out); return;
		case Axis::PARENT: if ( n != DOC && test(parent(n), s) ) out.push_back(parent(n)); return;
		case Axis::ANCESTOR_OR_SELF: if ( test(n, s) ) out.push_back(n); [[fallthrough]];
		case Axis::ANCESTOR:
			if ( n == DOC ) return;
			for ( Node p = parent(n); ; p = parent(p) ) { if ( test(p, s) ) out.push_back(p); if ( p == DOC ) break; };
			return;
		case Axis::FOLLOWING_SIBLING: {
			if ( n == DOC ) return;
			u64 e = n - 1, p = ix.parent_of(e), last = p == Index::NONE ? N - 1 : p + ix.size[p];
			for ( u64 c = e + ix.size[e] + 1; c <= last && c < N; c += ix.size[c] + 1 ) if ( test(c + 1, s) ) out.push_back(c + 1);
			return;
		};
		case Axis::PRECEDING_SIBLING: {
			if ( n == DOC ) return;
			u64 e = n - 1, p = ix.parent_of(e);
			size_t from = out.size();
			for ( u64 c = p == Index::NONE ? 0 : p + 1; c < e; c += ix.size[c] + 1 ) if ( test(c + 1, s) ) out.push_back(c + 1);
			reverse(out.begin() + from, out.end());
			return;
		};
		case Axis::FOLLOWING:
			if ( n == DOC ) return;
			range(n - 1 + ix.size[n - 1] + 1, N - 1, s, out);
			return;
		case Axis::PRECEDING: {
			if ( n == DOC || n == 1 ) return;
			size_t from = out.size();
			range(0, n - 2, s, out);
			// not the ancestors
			vector<Node> anc;
			for ( Node p = parent(n); p != DOC; p = parent(p) ) anc.push_back(p);
			if ( !anc.empty() ) {
				auto end = remove_if(out.begin() + from, out.end(), [&] ( Node x ) { return find(anc.begin(), anc.end(), x) != anc.end(); });
				out.erase(end, out.end());
			};
			reverse(out.begin() + from, out.end());
			return;
		};
		default: return;
	};
}

// the axis from every node of SET (ascending), in document order
void Eval::axis_all ( const vector<Node> &set, Axis a, const Sel &s, vector<Node> &out ) {
	out.clear();
	if ( set.empty() ) return;
	switch ( a ) {
		case Axis::DESCENDANT: case Axis::DESCENDANT_OR_SELF: {
			// ranges merged: a node inside an earlier one's range adds nothing (it is a descendant already)
			bool started = false; u64 covered = 0;
			for ( Node n : set ) {
				u64 lo, hi;
				below(n, lo, hi);
				if ( started && n != DOC && n - 1 <= covered ) continue;
				if ( a == Axis::DESCENDANT_OR_SELF && test(n, s) ) out.push_back(n);
				range(lo, hi, s, out);
				if ( lo <= hi ) { covered = hi; started = true; } else if ( n != DOC ) { covered = n - 1; started = true; };
			};
			return;
		};
		case Axis::FOLLOWING: {
			// the union is what follows the node whose subtree ends first
			u64 end = ~0ULL;
			for ( Node n : set ) if ( n != DOC ) end = min(end, n - 1 + ix.size[n - 1]);
			if ( end != ~0ULL ) range(end + 1, N - 1, s, out);
			return;
		};
		case Axis::PRECEDING: {
			// the union is what precedes the last node: an earlier node's preceding element ends before it
			axis(set.back(), a, s, out);
			reverse(out.begin(), out.end());
			return;
		};
		case Axis::FOLLOWING_SIBLING: case Axis::PRECEDING_SIBLING: {
			// per parent, the first (following) or last (preceding) context child gives all the others
			unordered_map<u64, Node> per;
			for ( Node n : set ) {
				if ( n == DOC ) continue;
				u64 p = ix.parent_of(n - 1);
				auto it = per.find(p);
				if ( it == per.end() ) per[p] = n;
				else if ( a == Axis::PRECEDING_SIBLING ) it->second = max(it->second, n);
			};
			for ( auto &pn : per ) axis(pn.second, a, s, out);
			sort_unique(out);
			return;
		};
		case Axis::ANCESTOR: case Axis::ANCESTOR_OR_SELF: {
			vector<char> seen(N + 1, 0);
			for ( Node n : set ) {
				if ( a == Axis::ANCESTOR_OR_SELF && test(n, s) && !seen[n] ) { seen[n] = 2; };
				if ( n == DOC ) continue;
				for ( Node p = parent(n); ; p = parent(p) ) {
					if ( seen[p] & 1 ) break;
					seen[p] |= 1;
					if ( p == DOC ) break;
				};
			};
			for ( Node n = 0; n <= N; n++ ) if ( ( seen[n] & 2 ) || ( ( seen[n] & 1 ) && test(n, s) ) ) out.push_back(n);
			return;
		};
		default:
			for ( Node n : set ) axis(n, a, s, out);
			if ( a != Axis::SELF ) sort_unique(out);
			return;
	};
}

}

}
