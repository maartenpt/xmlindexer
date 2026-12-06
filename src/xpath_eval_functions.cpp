// xmlindexer — the step-by-step evaluator: the function library (see xpath_eval_impl.hpp)
#include "xpath_eval_impl.hpp"

using namespace std;

namespace xmlindexer {

namespace xpe {

bool Eval::func ( const Expr &e, const Ctx &c, Val &out ) {
	const string &f = e.str;
	out = Val();
	vector<Val> a(e.args.size());
	if ( f != "position" && f != "last" ) for ( size_t i = 0; i < e.args.size(); i++ ) if ( !eval(e.args[i], c, a[i]) ) return false;
	if ( f == "position" || f == "last" ) { out.t = VType::NUMBER; out.n = (double)( f == "position" ? c.pos : c.size ); return true; };
	if ( f == "true" || f == "false" ) { out.b = f == "true"; return true; };
	if ( f == "not" ) { out.b = !boolean(a[0]); return true; };   // (truth() takes not() without evaluating its argument)
	if ( f == "boolean" ) { out.b = boolean(a[0]); return true; };
	if ( f == "count" ) { out.t = VType::NUMBER; out.n = (double)( a[0].t == VType::NODES ? a[0].nodes.size() : a[0].t == VType::TEXTS ? a[0].texts.size() : a[0].t == VType::MIXED ? a[0].items.size() : a[0].atts.size() ); return true; };
	// the first argument as a string; none: the context node's string value
	auto first = [&] () { return a.empty() ? ctx_str(c) : str(a[0]); };
	if ( f == "number" ) { out.t = VType::NUMBER; out.n = num(a.empty() ? of_string(ctx_str(c)) : a[0]); return true; };
	if ( f == "string" ) { out = of_string(first()); return true; };
	auto number = [&] ( double d ) { out = Val(); out.t = VType::NUMBER; out.n = d; return true; };
	auto boolean_ = [&] ( bool b ) { out = Val(); out.b = b; return true; };
	if ( f == "string-length" ) return number((double)xf_length(first()));
	if ( f == "normalize-space" ) { out = of_string(xf_normalize(first())); return true; };
	if ( f == "concat" ) { string s; for ( const Val &v : a ) s += str(v); out = of_string(s); return true; };
	if ( f == "starts-with" ) { string x = str(a[0]), y = str(a[1]); return boolean_(x.compare(0, y.size(), y) == 0); };
	if ( f == "contains" ) return boolean_(str(a[0]).find(str(a[1])) != string::npos);
	if ( f == "substring-before" ) { out = of_string(xf_before(str(a[0]), str(a[1]))); return true; };
	if ( f == "substring-after" ) { out = of_string(xf_after(str(a[0]), str(a[1]))); return true; };
	if ( f == "substring" ) { out = of_string(xf_substring(str(a[0]), num(a[1]), a.size() > 2, a.size() > 2 ? num(a[2]) : 0)); return true; };
	if ( f == "translate" ) { out = of_string(xf_translate(str(a[0]), str(a[1]), str(a[2]))); return true; };
	if ( f == "floor" ) return number(floor(num(a[0])));
	if ( f == "ceiling" ) return number(ceil(num(a[0])));
	if ( f == "round" ) return number(xf_round(num(a[0])));
	if ( f == "sum" ) { double t = 0; for ( const string &x : *strings(a[0]) ) t += xpath_number(x); return number(t); };
	if ( f == "lang" ) return boolean_(lang(c.t ? c.t->parent + 1 : c.n, str(a[0])));   // (C.N: an attribute's element, a leaf's parent)
	// a general node (the context, or the first of a mixed node-set): its name
	if ( ( f == "name" || f == "local-name" ) && ( a.empty() ? c.g != nullptr : a[0].t == VType::MIXED ) ) {
		if ( !a.empty() && a[0].items.empty() ) { out = of_string(""); return true; };
		const GNode &g = a.empty() ? *c.g : a[0].items[0];
		if ( g.kind == GNode::ELEMENT ) { Val el; el.t = VType::NODES; el.nodes.push_back(g.e + 1); return func_name(f, el, c, out); };
		string nm = g.kind == GNode::ATTRIBUTE || g.kind == GNode::NAMESPACE || g.kind == GNode::PI ? g.name : "";
		size_t colon = nm.find(':');
		out = of_string(f == "local-name" && g.kind == GNode::ATTRIBUTE && colon != string::npos ? nm.substr(colon + 1) : nm);
		return true;
	};
	if ( f == "id" ) return id(a[0], out);
	if ( f == "namespace-uri" ) return namespace_uri(a, c, out);
	// text nodes have no name
	if ( ( f == "name" || f == "local-name" ) && ( a.empty() ? c.t != nullptr : a[0].t == VType::TEXTS ) ) { out = of_string(""); return true; };
	if ( ( f == "name" || f == "local-name" ) && !a.empty() && a[0].t == VType::ATTRS ) {
		string nm = a[0].atts.empty() ? "" : a[0].atts[0].name;
		size_t colon = nm.find(':');
		out = of_string(f == "local-name" && colon != string::npos ? nm.substr(colon + 1) : nm);
		return true;
	};
	if ( f == "name" || f == "local-name" ) return func_name(f, a.empty() ? Val() : a[0], c, out, a.empty());
	return fail("the function " + f + "() is not supported");
}

// name() or local-name() of an element (the first of NODES, or the context node when CTX)
bool Eval::func_name ( const string &f, const Val &nodes, const Ctx &c, Val &out, bool ctx ) {
	{
		Node n = ctx ? c.n : ( nodes.nodes.empty() ? DOC : nodes.nodes[0] );
		out = of_string("");
		if ( n == DOC ) return true;
		// the stored name: {uri}local (read with namespaces) or the name as written; only a prefix needs the tag
		string_view stored = ix.names[ix.name[n - 1]];
		if ( f == "local-name" || Index::uri_of(stored).empty() ) {
			string nm(Index::local_of(stored));
			size_t colon = nm.find(':');
			out.s = f == "local-name" && colon != string::npos ? nm.substr(colon + 1) : nm;
			return true;
		};
		const StartTag *t = tag(n - 1);
		if ( !t ) return false;
		out.s = t->qname;
		size_t colon = out.s.find(':');
		if ( f == "local-name" && colon != string::npos ) out.s = out.s.substr(colon + 1);
		return true;
	};
	return fail("the function " + f + "() is not supported");
}

// lang(): the nearest xml:lang on N or its ancestors is WANT or WANT-…, ignoring case
bool Eval::lang ( Node n, const string &want ) {
	string w;
	if ( !written("xml:lang", w) ) return false;
	auto lower = [] ( string s ) { for ( char &ch : s ) ch = (char)tolower((unsigned char)ch); return s; };
	string l = lower(want);
	for ( ; n != DOC; n = parent(n) ) {
		bool found; string v;
		if ( !attr(n - 1, w, found, &v) ) return false;
		if ( !found ) continue;
		v = lower(v);
		return v == l || ( v.size() > l.size() && v.compare(0, l.size(), l) == 0 && v[l.size()] == '-' );
	};
	return false;
}

// id(): the elements whose xml:id is one of the whitespace-separated values of ARG (a node-set: of each node's
// string value); a value two elements share gives the first. Plain @id is no ID in XPath without a DTD.
bool Eval::id ( const Val &arg, Val &out ) {
	out = Val();
	out.t = VType::NODES;
	vector<string> vals = node_set(arg) ? *strings(arg) : vector<string>{ str(arg) };
	string w;
	if ( !written("xml:id", w) ) return false;
	const ValueIndex *vi = nullptr;
	for ( const ValueIndex &x : ix.indexes ) if ( x.entry.kind == IndexEntry::VALUE && x.entry.elm == "*" && x.entry.att == w ) vi = &x;
	vector<u64> members;
	for ( const string &v : vals ) for ( size_t i = 0; i < v.size(); ) {
		while ( i < v.size() && ( v[i] == ' ' || v[i] == '\t' || v[i] == '\n' || v[i] == '\r' ) ) i++;
		size_t j = i;
		while ( j < v.size() && !( v[j] == ' ' || v[j] == '\t' || v[j] == '\n' || v[j] == '\r' ) ) j++;
		if ( j == i ) break;
		string tok = v.substr(i, j - i);
		i = j;
		if ( vi && tok.size() <= maxlen ) {
			// ids are never excluded, so a value up to maxlen long is in the index if any element has it
			members.clear();
			vi->get(tok).all(members);
			if ( !members.empty() ) out.nodes.push_back(*min_element(members.begin(), members.end()) + 1);
			continue;
		};
		for ( u64 e = 0; e < N; e++ ) {
			if ( ix.att_total(ix.name[e], w) == 0 ) continue;
			bool found; string val;
			if ( !attr(e, w, found, &val) ) return false;
			if ( found && val == tok ) { out.nodes.push_back(e + 1); break; };
		};
	};
	sort_unique(out.nodes);
	return true;
}

// namespace-uri(): of an element, from its stored name; of an attribute, from the document's declaration of its
// prefix (refused when the document binds that prefix to more than one namespace); text and the document: ""
bool Eval::namespace_uri ( const vector<Val> &a, const Ctx &c, Val &out ) {
	out = of_string("");
	if ( a.empty() ? c.t != nullptr : a[0].t == VType::TEXTS ) return true;
	if ( !a.empty() && a[0].t == VType::ATTRS ) {
		if ( a[0].atts.empty() ) return true;
		const string &nm = a[0].atts[0].name;
		size_t colon = nm.find(':');
		if ( colon == string::npos ) return true;
		string pfx = nm.substr(0, colon);
		if ( pfx == "xml" ) { out.s = "http://www.w3.org/XML/1998/namespace"; return true; };
		set<string> uris;
		auto r = ix.ns.equal_range(pfx);
		for ( auto it = r.first; it != r.second; ++it ) uris.insert(it->second);
		if ( uris.size() != 1 ) return fail("namespace-uri(@" + nm + "): the document " + ( uris.empty() ? "does not declare the prefix " : "binds the prefix to more than one namespace: " ) + pfx);
		out.s = *uris.begin();
		return true;
	};
	Node n = a.empty() ? c.n : ( a[0].nodes.empty() ? DOC : a[0].nodes[0] );
	if ( n == DOC ) return true;
	string_view stored = ix.names[ix.name[n - 1]];
	if ( ix.ns_aware ) { out.s = string(Index::uri_of(stored)); return true; };
	// read without namespaces (an undeclared prefix): only a name without a prefix in a document without a default
	// namespace is known to have none
	if ( stored.find(':') == string_view::npos && ix.ns.find("") == ix.ns.end() ) return true;
	return fail("namespace-uri() of elements needs a file whose prefixes are all declared");
}

}

}
