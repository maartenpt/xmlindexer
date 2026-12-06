// xmlindexer — the step-by-step evaluator: the planner's part and the value tables: predicates answered from the indexes (see xpath_eval_impl.hpp)
#include "xpath_eval_impl.hpp"

using namespace std;

namespace xmlindexer {

namespace xpe {

// the leading steps of absolute path E that the planner covers (the most it can take), and their answer
bool Eval::planned ( const Expr &e, size_t &k, vector<Node> &set ) {
	Prefix &pf = prefixes[&e];
	if ( !pf.done ) {
		pf.done = true;
		for ( size_t n = e.steps.size(); n > 0; n-- ) {
			Expr part;
			part.kind = Expr::PATH;
			part.absolute = true;
			part.steps.assign(e.steps.begin(), e.steps.begin() + n);
			vector<vector<Step>> alts;
			string perr;
			if ( lower_xpath(part, alts, perr) && alts.size() == 1 ) { pf.k = n; pf.steps = alts[0]; break; };
		};
		if ( ex && pf.k ) ex->add("planner: the first " + to_string(pf.k) + " of " + to_string(e.steps.size()) + " steps");
	};
	k = pf.k;
	if ( !k ) return true;
	vector<u64> hits;
	if ( !run_query(ix, pf.steps, 0, hits, err, nullptr, nso) ) return false;
	set.clear();
	set.reserve(hits.size());
	for ( u64 h : hits ) set.push_back(h + 1);
	return true;
}

// [E], [E/@a], [E/@a = 'v'], [E/@a != 'v'] with E one child or descendant step (or .//E) whose predicates the planner
// covers: the nodes it holds for, from the planner's answer for //E[…] (their parents, or all their ancestors).
// Null when E is not of that form.
const vector<char> *Eval::semijoin ( const Expr &e ) {
	auto found = semis.find(&e);
	if ( found != semis.end() ) return found->second.ok ? &found->second.holds : nullptr;
	Semi &sm = semis[&e];
	const Expr *path = &e;
	Pred extra;
	bool att = false;
	if ( e.kind == Expr::EQ || e.kind == Expr::NE ) {
		const Expr *a = &e.args[0], *v = &e.args[1];
		if ( a->kind != Expr::PATH ) swap(a, v);
		if ( a->kind != Expr::PATH || v->kind != Expr::LITERAL ) return nullptr;
		path = a;
		extra.op = e.kind == Expr::EQ ? Pred::EQ : Pred::NE;
		extra.val = v->str;
		att = true;
	} else if ( e.kind != Expr::PATH ) return nullptr;
	if ( path->absolute ) return nullptr;
	vector<LStep> st(path->steps);
	if ( !st.empty() && st[0].axis == Axis::SELF && st[0].test.kind == NodeTest::NODE && st[0].preds.empty() ) st.erase(st.begin());
	bool desc = false;
	if ( st.size() >= 2 && st[0].axis == Axis::DESCENDANT_OR_SELF && st[0].test.kind == NodeTest::NODE && st[0].preds.empty() && st[1].axis == Axis::CHILD ) {
		st.erase(st.begin());
		desc = true;
	};
	if ( st.empty() || st[0].test.kind != NodeTest::NAME ) return nullptr;
	if ( st[0].axis == Axis::DESCENDANT ) desc = true;
	else if ( st[0].axis != Axis::CHILD ) return nullptr;
	if ( st.size() == 2 ) {
		const LStep &a = st[1];
		if ( a.axis != Axis::ATTRIBUTE || a.test.kind != NodeTest::NAME || a.test.local == "*" || a.test.prefix == "*" ) return nullptr;
		extra.att = att_name(a);
		if ( !att ) extra.op = Pred::EXISTS;
		att = true;
	} else if ( st.size() != 1 || att ) return nullptr;
	// //E[…] for the planner
	Expr whole;
	whole.kind = Expr::PATH;
	whole.absolute = true;
	LStep dos;
	dos.axis = Axis::DESCENDANT_OR_SELF;
	dos.test.kind = NodeTest::NODE;
	whole.steps.push_back(dos);
	whole.steps.push_back(st[0]);
	whole.steps[1].axis = Axis::CHILD;
	vector<vector<Step>> alts;
	string perr;
	if ( !lower_xpath(whole, alts, perr) || alts.size() != 1 ) return nullptr;
	if ( att ) alts[0].back().preds.push_back(extra);
	vector<u64> hits;
	if ( !run_query(ix, alts[0], 0, hits, err, nullptr, nso) ) return nullptr;
	sm.holds.assign(N + 1, 0);
	for ( u64 h : hits ) {
		Node n = h + 1;
		if ( !desc ) { sm.holds[parent(n)] = 1; continue; };
		for ( Node p = parent(n); ; p = parent(p) ) { if ( sm.holds[p] ) break; sm.holds[p] = 1; if ( p == DOC ) break; };
	};
	sm.ok = true;
	if ( ex ) ex->add("planner: " + xpath_string(e) + " holds for " + to_string(count(sm.holds.begin(), sm.holds.end(), 1)) + " nodes (from " + to_string(hits.size()) + " elements)");
	return &sm.holds;
}

bool Eval::attributes ( const vector<Node> &set, const LStep &s, Val &out ) {
	out = Val();
	out.t = VType::ATTRS;
	bool all = s.test.kind == NodeTest::NODE || s.test.local == "*";
	string w;
	if ( !all && !written(att_name(s), w) ) return false;
	for ( Node n : set ) {
		if ( n == DOC ) continue;
		u64 e = n - 1;
		if ( all ) {
			const StartTag *t = tag(e);
			if ( !t ) return false;
			for ( size_t i = 0; i < t->atts.size(); i++ ) out.atts.push_back(Att{e, (unsigned)i, t->atts[i].first, t->atts[i].second});
		} else {
			// many elements: their values from a value index that holds every value, without reading start tags
			if ( set.size() >= 4096 ) {
				long long nid = ix.name[e];
				auto vt = byname.find(nid);
				if ( vt == byname.end() ) {
					const ValueIndex *vi = ix.index_for(IndexEntry::VALUE, local(e), w);
					vt = byname.emplace(nid, vi && complete(vi) ? vi : nullptr).first;
				};
				if ( vt->second ) {
					const vector<uint32_t> &ids = value_ids(vt->second);
					if ( ids[e] ) out.atts.push_back(Att{e, KNOWN_LATER, w, string(vt->second->vals[ids[e] - 1])});
					continue;
				};
			};
			bool found; string v; unsigned k = 0;
			if ( !attr(e, w, found, &v, &k) ) return false;
			if ( found ) out.atts.push_back(Att{e, k, w, v});
		};
	};
	return true;
}

// per element, the number (+ 1) of its value in VI (0: none); built once, from the index's lists
const vector<uint32_t> &Eval::value_ids ( const ValueIndex *vi ) {
	auto it = valueids.find(vi);
	if ( it != valueids.end() ) return it->second;
	vector<uint32_t> &ids = valueids[vi];
	ids.assign(N, 0);
	vector<u64> members;
	for ( u64 i = 0; i < vi->vals.size(); i++ ) {
		members.clear();
		vi->lists[i].all(members);
		for ( u64 m : members ) if ( m < N ) ids[m] = (uint32_t)( i + 1 );
	};
	if ( ex ) ex->add("values of " + vi->entry.line() + " read from the index");
	return ids;
}

// LIST (document order, elements of one name SL) reduced to the members of a value index list, for each
// @a='v' that P requires (its own test, or one joined by 'and') and that an index covers. P is still tested after.
bool Eval::narrow ( vector<Node> &list, const Expr &p, const Sel &sl ) {
	if ( p.kind == Expr::AND ) return narrow(list, p.args[0], sl) && narrow(list, p.args[1], sl);
	if ( sl.all || sl.ids.size() != 1 || list.size() < 64 ) return true;
	{
		string att, w, fn; Val other; Expr::Kind op;
		if ( value_test(p, att, other, op, fn) ) {
			if ( !written(att, w) ) return false;
			const ValueIndex *vi = ix.index_for(IndexEntry::VALUE, string(Index::local_of(ix.names[sl.ids[0]])), w);
			if ( !vi || !complete(vi) ) return true;
			const vector<u64> *m = scanned(p, vi, other, op, fn);
			vector<Node> kept;
			for ( Node n : list ) if ( binary_search(m->begin(), m->end(), n - 1) ) kept.push_back(n);
			list.swap(kept);
			return true;
		};
	};
	if ( p.kind != Expr::EQ ) return true;
	const Expr *a = &p.args[0], *v = &p.args[1];
	if ( !is_rel_att(*a) ) swap(a, v);
	if ( !is_rel_att(*a) || v->kind != Expr::LITERAL || v->str.size() > maxlen ) return true;
	string w;
	if ( !written(att_name(a->steps[0]), w) ) return false;
	const ValueIndex *vi = ix.index_for(IndexEntry::VALUE, string(Index::local_of(ix.names[sl.ids[0]])), w);
	if ( !vi ) return true;
	vector<u64> members;
	vi->get(v->str).all(members);
	vector<Node> kept;
	size_t j = 0;
	for ( Node n : list ) {
		while ( j < members.size() && members[j] + 1 < n ) j++;
		if ( j < members.size() && members[j] + 1 == n ) kept.push_back(n);
	};
	list.swap(kept);
	return true;
}

// A test on one attribute's value that depends on the value alone: starts-with(@a, 'x'), contains(@a, 'x'),
// @a < 3 (<, <=, >, >=), @a != 'x', @a = 3. ATT: the attribute as written in the query; OTHER: the literal or
// number; OP: the comparison with the attribute on the left (EQ for the functions). False for other forms.
bool Eval::value_test ( const Expr &e, string &att, Val &other, Expr::Kind &op, string &fn ) {
	fn.clear();
	const Expr *a, *v;
	if ( e.kind == Expr::FUNC && ( e.str == "starts-with" || e.str == "contains" ) && e.args.size() == 2 ) {
		a = &e.args[0]; v = &e.args[1]; fn = e.str; op = Expr::EQ;
		if ( !is_rel_att(*a) || v->kind != Expr::LITERAL ) return false;
	} else if ( e.kind == Expr::NE || e.kind == Expr::LT || e.kind == Expr::LE || e.kind == Expr::GT || e.kind == Expr::GE || e.kind == Expr::EQ ) {
		a = &e.args[0]; v = &e.args[1]; op = e.kind;
		if ( !is_rel_att(*a) ) { swap(a, v); op = flip(op); };
		if ( !is_rel_att(*a) || ( v->kind != Expr::LITERAL && v->kind != Expr::NUMBER ) ) return false;
		if ( e.kind == Expr::EQ && v->kind == Expr::LITERAL ) return false;   // the value index answers that directly
	} else return false;
	att = att_name(a->steps[0]);
	other = Val();
	if ( v->kind == Expr::LITERAL ) other = of_string(v->str);
	else { other.t = VType::NUMBER; other.n = v->num; };
	return true;
}

bool Eval::value_holds ( const string &v, const Val &other, Expr::Kind op, const string &fn ) {
	if ( fn == "starts-with" ) return v.compare(0, other.s.size(), other.s) == 0;
	if ( fn == "contains" ) return v.find(other.s) != string::npos;
	return cmp_atomic(of_string(v), other, op);
}

// the elements (ascending) whose value in VI passes test E: every distinct value of the index is tested once
const vector<u64> *Eval::scanned ( const Expr &e, const ValueIndex *vi, const Val &other, Expr::Kind op, const string &fn ) {
	auto key = make_pair(&e, vi);
	auto it = scans.find(key);
	if ( it != scans.end() ) return &it->second.members;
	Scan &sc = scans[key];
	u64 nvals = vi->vals.size(), from = 0, to = nvals, kept = 0;
	if ( fn == "starts-with" ) {
		// the values are sorted: the ones with the prefix are one run
		u64 lo = 0, hi = nvals;
		while ( lo < hi ) { u64 m = ( lo + hi ) / 2; if ( vi->vals[m] < string_view(other.s) ) lo = m + 1; else hi = m; };
		from = lo;
		for ( to = from; to < nvals && vi->vals[to].substr(0, other.s.size()) == other.s; to++ );
	};
	for ( u64 i = from; i < to; i++ ) {
		if ( !value_holds(string(vi->vals[i]), other, op, fn) ) continue;
		vi->lists[i].all(sc.members);
		kept++;
	};
	sort(sc.members.begin(), sc.members.end());
	sc.ok = true;
	if ( ex ) ex->add("value table " + vi->entry.line() + ": " + xpath_string(e) + " holds for " + to_string(kept) + " of " + to_string(to - from) + " values scanned, " + to_string(sc.members.size()) + " elements");
	return &sc.members;
}

// test E on element EL from the value tables: false when that cannot be done exactly (ANSWERED stays false)
bool Eval::value_scan ( const Expr &e, u64 el, bool &answered, bool &ok ) {
	answered = false;
	string att, w, fn; Val other; Expr::Kind op;
	if ( !value_test(e, att, other, op, fn) ) return true;
	if ( !written(att, w) ) return false;
	if ( ix.att_total(ix.name[el], w) == 0 ) { answered = true; ok = false; return true; };
	const ValueIndex *vi = ix.index_for(IndexEntry::VALUE, local(el), w);
	if ( !vi || !complete(vi) ) return true;
	const vector<u64> *m = scanned(e, vi, other, op, fn);
	answered = true;
	ok = binary_search(m->begin(), m->end(), el);
	return true;
}

// keep the nodes of LIST (in axis order) for which P holds; POS: with their positions
bool Eval::filter ( vector<Node> &list, const Expr &p, bool pos ) {
	vector<Node> kept;
	u64 size = list.size();
	bool number = type(p) == VType::NUMBER;
	bool plain = !is_positional(p);
	for ( u64 i = 0; i < size; i++ ) {
		Ctx c{list[i], pos ? i + 1 : 0, pos ? size : 0};
		bool ok;
		if ( plain ) { if ( !truth(p, c, ok) ) return false; }
		else {
			Val v;
			if ( !eval(p, c, v) ) return false;
			ok = number ? v.n == (double)c.pos : boolean(v);
		};
		if ( ok ) kept.push_back(list[i]);
	};
	list.swap(kept);
	return true;
}

// the boolean value of E, by the cheapest route: indexes for attribute tests, the planner for tests on elements
bool Eval::truth ( const Expr &e, const Ctx &c, bool &ok ) {
	switch ( e.kind ) {
		case Expr::AND: case Expr::OR:
			if ( !truth(e.args[0], c, ok) ) return false;
			if ( e.kind == Expr::OR ? ok : !ok ) return true;
			return truth(e.args[1], c, ok);
		case Expr::FUNC:
			if ( ( e.str == "not" || e.str == "boolean" ) && e.args.size() == 1 && !is_positional(e.args[0]) && type(e.args[0]) != VType::NUMBER ) {
				if ( !truth(e.args[0], c, ok) ) return false;
				if ( e.str == "not" ) ok = !ok;
				return true;
			};
			break;
		default: break;
	};
	if ( c.n != DOC && !c.t && !c.g ) {
		u64 el = c.n - 1;
		if ( is_rel_att(e) ) {
			string w;
			if ( !written(att_name(e.steps[0]), w) ) return false;
			if ( const ValueIndex *pi = ix.index_for(IndexEntry::PRESENCE, local(el), w) ) { ok = pi->carriers().contains(el); return true; };
			if ( ix.att_total(ix.name[el], w) == 0 ) { ok = false; return true; };
			const ValueIndex *vi = ix.index_for(IndexEntry::VALUE, local(el), w);
			if ( vi && ix.complete(vi) ) { ok = ix.holders(vi)[el]; return true; };
			return attr(el, w, ok, nullptr);
		};
		if ( e.kind == Expr::EQ ) {
			const Expr *a = &e.args[0], *v = &e.args[1];
			if ( !is_rel_att(*a) ) swap(a, v);
			if ( is_rel_att(*a) && v->kind == Expr::LITERAL ) {
				string w;
				if ( !written(att_name(a->steps[0]), w) ) return false;
				if ( ix.att_total(ix.name[el], w) == 0 ) { ok = false; return true; };
				const ValueIndex *vi = v->str.size() <= maxlen ? ix.index_for(IndexEntry::VALUE, local(el), w) : nullptr;
				if ( vi ) { ok = vi->get(v->str).contains(el); return true; };
				bool found; string val;
				if ( !attr(el, w, found, &val) ) return false;
				ok = found && val == v->str;
				return true;
			};
		};
	};
	if ( c.n != DOC && !c.t && !c.g ) {
		bool answered;
		if ( !value_scan(e, c.n - 1, answered, ok) ) return false;
		if ( answered ) return true;
	};
	if ( !c.t && !c.g ) if ( const vector<char> *h = semijoin(e) ) { ok = (*h)[c.n]; return true; };
	if ( !err.empty() ) return false;
	Val v;
	if ( !eval(e, c, v) ) return false;
	ok = boolean(v);
	return true;
}

}

}
