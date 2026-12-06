// xmlindexer — rendering (see render.hpp)
//
// A cut from byte FROM to byte TO is made well-formed from two lists of open elements: those open at FROM are reopened
// before the bytes, those open at TO are closed after them. Only elements below the deepest element that contains
// both ends are concerned, so a page does not come back wrapped in TEI/text/body. With a part attribute, reopened
// elements that end inside the cut are marked F, those that go on M, and elements that start inside and are closed
// at the end I. Tag names and attributes are read with expat from the exact start-tag ranges; nothing is searched for.
#include "render.hpp"
#include "starttag.hpp"
#include <algorithm>

using namespace std;

namespace xmlindexer {

namespace {

// E's ancestors, outermost first
vector<u64> ancestors ( const Index &ix, u64 e ) {
	vector<u64> res;
	for ( u64 a = ix.parent_of(e); a != Index::NONE; a = ix.parent_of(a) ) res.push_back(a);
	reverse(res.begin(), res.end());
	return res;
}

bool contains ( const Index &ix, u64 a, u64 e ) { return e > a && e <= a + ix.size[a]; }

// The start tag of A, with ATT="VAL" added before its ">" (unless ATT is empty or the tag has it already)
bool tag_with ( const Index &ix, u64 a, const string &att, const string &val, string &out, string &err ) {
	string_view tag = ix.starttag(a);
	if ( att.empty() ) { out = string(tag); return true; };
	StartTag t;
	if ( !parse_starttag(tag, t, err) ) return false;
	for ( auto &x : t.atts ) if ( x.first == att ) { out = string(tag); return true; };
	string s(tag);
	size_t gt = s.size() - 1;
	if ( gt > 0 && s[gt - 1] == '/' ) gt--;   // not for ancestors, which are never empty; kept for safety
	out = s.substr(0, gt) + " " + att + "=\"" + val + "\"" + s.substr(gt);
	return true;
}

bool qname ( const Index &ix, u64 a, string &out, string &err ) {
	StartTag t;
	if ( !parse_starttag(ix.starttag(a), t, err) ) return false;
	out = t.qname;
	return true;
}

// The well-formed cut of bytes [FROM, TO); OPENFROM / OPENTO: the elements open at FROM and at TO, outermost first
bool cut ( const Index &ix, u64 from, u64 to, vector<u64> openfrom, vector<u64> opento, const string &part, string &out, string &err ) {
	// drop the common outer part: elements open at both ends that contain everything in between
	size_t common = 0;
	while ( common < openfrom.size() && common < opento.size() && openfrom[common] == opento[common] ) common++;
	// the deepest common one stays out too (it contains both ends); keep only what lies below it
	vector<u64> reopen(openfrom.begin() + common, openfrom.end());
	vector<u64> close(opento.begin() + common, opento.end());
	out.clear();
	for ( u64 a : reopen ) {
		string t;
		// reopened: it started before FROM; it ends inside (F) unless it is still open at TO (cannot be: those are common)
		if ( !tag_with(ix, a, part, "F", t, err) ) return false;
		out += t;
	};
	// elements that start inside and are still open at TO: their start tags are in the bytes; mark them I
	u64 pos = from;
	for ( u64 b : close ) {
		if ( !part.empty() ) {
			string t;
			if ( !tag_with(ix, b, part, "I", t, err) ) return false;
			out += string(ix.bytes(pos, ix.start[b])) + t;
			pos = ix.start[b] + ix.stag[b];
		};
	};
	out += string(ix.bytes(pos, to));
	for ( size_t i = close.size(); i-- > 0; ) {
		string q;
		if ( !qname(ix, close[i], q, err) ) return false;
		out += "</" + q + ">";
	};
	return true;
}

// The value of attribute ATT on E (from its start tag)
bool attribute ( const Index &ix, u64 e, const string &att, string &val, string &err ) {
	StartTag t;
	if ( !parse_starttag(ix.starttag(e), t, err) ) return false;
	for ( auto &x : t.atts ) if ( x.first == att ) { val = x.second; return true; };
	return false;
}

// The element with id ID (@id or @xml:id, through a value index), or NONE; false when ids are not indexed
bool by_id ( const Index &ix, const string &id, u64 &out ) {
	out = Index::NONE;
	bool indexed = false;
	for ( const char *att : { "id", "xml:id" } ) {
		const ValueIndex *vi = ix.index_for(IndexEntry::VALUE, "*", att);
		if ( !vi ) continue;
		indexed = true;
		vector<u64> m;
		vi->get(id).all(m);
		if ( !m.empty() && ( out == Index::NONE || m[0] < out ) ) out = m[0];
	};
	return indexed;
}

// The next element after E of the same kind: the same name, and for <milestone> the same @unit and @type
u64 next_of_kind ( const Index &ix, u64 e, string &err ) {
	string nm(Index::local_of(ix.names[ix.name[e]]));
	string unit, type, v;
	bool milestone = nm == "milestone";
	if ( milestone ) { attribute(ix, e, "unit", unit, err); attribute(ix, e, "type", type, err); };
	vector<u64> later;
	ix.byname[ix.name[e]].range(e + 1, ~0ULL, later);
	for ( u64 c : later ) {
		if ( !milestone ) return c;
		string u, t;
		attribute(ix, c, "unit", u, err); attribute(ix, c, "type", t, err);
		if ( u == unit && t == type ) return c;
	};
	return Index::NONE;
}

}

bool render_element ( const Index &ix, u64 e, const RenderOptions &opt, string &out, string &err ) {
	if ( ix.len[e] > ix.stag[e] ) { out = string(ix.element(e)); return true; };   // an element with content

	// a standoff span: <s sameAs="#w-3 … #w-7"/> renders from the first listed element to the last
	string list;
	if ( !opt.span_att.empty() && attribute(ix, e, opt.span_att, list, err) ) {
		vector<string> ids;
		size_t p = 0;
		while ( p < list.size() ) {
			while ( p < list.size() && isspace((unsigned char)list[p]) ) p++;
			size_t q = p;
			while ( q < list.size() && !isspace((unsigned char)list[q]) ) q++;
			if ( q > p ) { string id = list.substr(p, q - p); if ( id[0] == '#' ) id = id.substr(1); ids.push_back(id); };
			p = q;
		};
		if ( ids.empty() ) { out = string(ix.element(e)); return true; };
		u64 a, b;
		if ( !by_id(ix, ids.front(), a) || !by_id(ix, ids.back(), b) ) { err = "rendering @" + opt.span_att + " needs an id index (package core or tei)"; return false; };
		if ( a == Index::NONE || b == Index::NONE ) { err = "@" + opt.span_att + " refers to an id that is not in the document: " + ( a == Index::NONE ? ids.front() : ids.back() ); return false; };
		if ( b < a ) swap(a, b);
		string body;
		if ( !cut(ix, ix.start[a], ix.end_of(b), ancestors(ix, a), ancestors(ix, b), opt.part, body, err) ) return false;
		// the element itself around the span: its start tag made non-empty, and its end tag
		string tag(ix.starttag(e)), q;
		size_t slash = tag.rfind('/');
		tag = tag.substr(0, slash) + ">";
		if ( !qname(ix, e, q, err) ) return false;
		out = tag + body + "</" + q + ">";
		return true;
	};

	if ( !opt.slices ) { out = string(ix.element(e)); return true; };

	// a milestone: up to the next one of its kind, or to the end of the container
	u64 next = next_of_kind(ix, e, err);
	u64 to;
	vector<u64> opento;
	if ( next != Index::NONE ) {
		to = ix.start[next];
		opento = ancestors(ix, next);
	} else {
		vector<u64> anc = ancestors(ix, e);
		u64 container = anc.empty() ? Index::NONE : anc.front();
		for ( u64 a : anc ) if ( Index::local_of(ix.names[ix.name[a]]) == opt.container ) container = a;
		if ( container == Index::NONE ) { out = string(ix.element(e)); return true; };
		// the container's content ends where its end tag starts: an end tag contains no "<"
		string_view whole = ix.element(container);
		to = ix.start[container] + whole.rfind('<');
		opento = ancestors(ix, container);
		opento.push_back(container);
	};
	if ( !opt.tokens.empty() ) {
		// TEITOK: the slice ends after its last token
		vector<u64> tids = ix.ids_local(opt.tokens);
		if ( tids.empty() ) { err = "no <" + opt.tokens + "> elements: cannot end the slice at its last token"; return false; };
		u64 limit = next != Index::NONE ? next : ix.elements();
		vector<u64> toks;
		for ( u64 g : tids ) ix.byname[g].range(e + 1, limit - 1, toks);
		sort(toks.begin(), toks.end());
		// only tokens that start before TO (the container case: tokens after its content are outside)
		while ( !toks.empty() && ix.start[toks.back()] >= to ) toks.pop_back();
		if ( toks.empty() ) { out = string(ix.element(e)); return true; };   // a milestone with no tokens after it
		u64 last = toks.back();
		return cut(ix, ix.start[e], ix.end_of(last), ancestors(ix, e), ancestors(ix, last), opt.part, out, err);
	};
	return cut(ix, ix.start[e], to, ancestors(ix, e), opento, opt.part, out, err);
}

}
