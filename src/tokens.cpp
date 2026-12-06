// xmlindexer — token sequences and contexts (see tokens.hpp)
#include "tokens.hpp"
#include <algorithm>

using namespace std;

namespace xmlindexer {

static vector<u64> named ( const Index &ix, const string &local ) {
	vector<u64> all;
	for ( u64 g : ix.ids_local(local) ) ix.byname[g].all(all);
	sort(all.begin(), all.end());
	return all;
}

static bool is ( const Index &ix, u64 e, const string &local ) { return e != Index::NONE && Index::local_of(ix.names[ix.name[e]]) == local; }

bool token_sequence ( const Index &ix, const TokenModel &m, vector<u64> &out, string &err ) {
	vector<u64> toks = named(ix, m.tok);
	if ( toks.empty() ) { err = "no <" + m.tok + "> elements: the document has no tokens"; return false; };
	bool usem = m.type.find('m') != string::npos, used = m.type.find('d') != string::npos;
	vector<u64> dtoks = used ? named(ix, m.dtok) : vector<u64>();
	u64 lastm = Index::NONE;
	for ( u64 t : toks ) {
		u64 p = ix.parent_of(t);
		if ( usem && is(ix, p, m.mtok) ) {
			if ( p != lastm ) { out.push_back(p); lastm = p; };
			continue;
		};
		if ( used ) {
			// the dtok children of t: dtoks inside t's descendant range whose parent is t
			auto lo = lower_bound(dtoks.begin(), dtoks.end(), t + 1);
			bool any = false;
			for ( auto it = lo; it != dtoks.end() && *it <= t + ix.size[t]; ++it ) if ( ix.parent_of(*it) == t ) { out.push_back(*it); any = true; };
			if ( any ) continue;
		};
		out.push_back(t);
	};
	return true;
}

static u64 enclosing ( const Index &ix, u64 e, const string &local ) {
	for ( u64 a = ix.parent_of(e); a != Index::NONE; a = ix.parent_of(a) ) if ( is(ix, a, local) ) return a;
	return Index::NONE;
}

bool token_context ( const Index &ix, const vector<u64> &seq, u64 from, u64 to, u64 context, const string &expand, string &out, string &err ) {
	if ( seq.empty() || from > to || to >= seq.size() ) { err = "positions " + to_string(from) + "-" + to_string(to) + " are outside the document (0-" + to_string(seq.size() ? seq.size() - 1 : 0) + ")"; return false; };
	u64 a = seq[from], b = seq[to];
	if ( !expand.empty() ) {
		u64 ea = enclosing(ix, a, expand), eb = enclosing(ix, b, expand);
		if ( ea == Index::NONE || eb == Index::NONE ) { err = "no enclosing <" + expand + ">"; return false; };
		out = string(ix.bytes(ix.start[ea], ix.end_of(eb)));
		return true;
	};
	if ( context ) {
		a = seq[from > context ? from - context : 0];
		b = seq[min<u64>(to + context, seq.size() - 1)];
	};
	out = string(ix.bytes(ix.start[a], ix.end_of(b)));
	return true;
}

}
