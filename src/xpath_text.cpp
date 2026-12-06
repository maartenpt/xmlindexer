// xmlindexer — the text of elements, read from the file's bytes (see xpath_text.hpp)
#include "xpath_text.hpp"
#include <expat.h>

using namespace std;

namespace xmlindexer {

namespace {

// one parser per thread, reset for every piece of text
struct Reusable {
	XML_Parser p = XML_ParserCreate(NULL);
	~Reusable () { XML_ParserFree(p); }
};

XML_Parser parser () {
	static thread_local Reusable r;
	XML_ParserReset(r.p, NULL);
	return r.p;
}

const string OPEN = "<x>", CLOSE = "</x>";

// bytes that are their own value: no markup, no references, no carriage returns (which XML turns into line feeds)
bool plain ( string_view s ) { return s.find_first_of("<&\r") == string_view::npos; }

// the runs of text in one gap, wrapped in <x>…</x>, and (ALL) its comments and PIs
struct Runs {
	XML_Parser p;
	vector<TextNode> *out;
	vector<Leaf> *all = nullptr;
	u64 base, parent;          // the file offset of the wrapped text's byte 0, and the element the text belongs to
	bool open = false, has = false, stray = false;
	long long from = 0;
	void begin () { if ( !open ) { open = true; from = XML_GetCurrentByteIndex(p); }; }
	void close () {
		if ( open && has ) {
			TextNode t{base + from, base + (u64)XML_GetCurrentByteIndex(p), parent};
			out->push_back(t);
			if ( all ) { Leaf l; l.kind = Leaf::TEXT; l.start = t.start; l.end = t.end; l.parent = parent; all->push_back(std::move(l)); };
		};
		open = has = false;
	}
	void other ( Leaf::Kind k, const char *target, const char *data ) {
		close();
		if ( !all ) return;
		Leaf l;
		l.kind = k; l.parent = parent;
		l.start = base + (u64)XML_GetCurrentByteIndex(p);
		l.end = l.start + (u64)XML_GetCurrentByteCount(p);
		if ( target ) l.target = target;
		l.data = data ? data : "";
		all->push_back(std::move(l));
	}
};

void XMLCALL runs_chars ( void *d, const XML_Char *, int len ) { Runs *r = (Runs *)d; r->begin(); if ( len > 0 ) r->has = true; }
void XMLCALL runs_cdata ( void *d ) { ((Runs *)d)->begin(); }
void XMLCALL runs_comment ( void *d, const XML_Char *data ) { ((Runs *)d)->other(Leaf::COMMENT, nullptr, data); }
void XMLCALL runs_pi ( void *d, const XML_Char *target, const XML_Char *data ) { ((Runs *)d)->other(Leaf::PI, target, data); }
void XMLCALL runs_start ( void *d, const XML_Char *, const XML_Char ** ) { Runs *r = (Runs *)d; if ( XML_GetCurrentByteIndex(r->p) > 0 ) r->stray = true; }
void XMLCALL runs_end ( void *d, const XML_Char * ) { ((Runs *)d)->close(); }

void XMLCALL collect ( void *d, const XML_Char *s, int len ) { ((string *)d)->append(s, len); }

bool failed ( XML_Parser p, const string &what, string &err ) {
	XML_Error code = XML_GetErrorCode(p);
	if ( code == XML_ERROR_UNDEFINED_ENTITY ) err = what + " uses an entity that only the DTD declares, which is not supported";
	else err = "cannot read " + what + ": " + XML_ErrorString(code);
	return false;
}

}

// where E's end tag starts: the last '<' in its bytes (an end tag holds none); its end for an empty-element tag
u64 TextReader::content_end ( u64 e ) const {
	if ( ix.stag[e] == ix.len[e] ) return ix.end_of(e);
	string_view b = ix.element(e);
	return ix.start[e] + b.rfind('<');
}

bool TextReader::gap ( u64 from, u64 to, u64 parent, vector<TextNode> &out, vector<Leaf> *all, string &err ) {
	if ( from >= to ) return true;
	string_view s = ix.bytes(from, to);
	if ( plain(s) ) {
		out.push_back(TextNode{from, to, parent});
		if ( all ) { Leaf l; l.kind = Leaf::TEXT; l.start = from; l.end = to; l.parent = parent; all->push_back(std::move(l)); };
		return true;
	};
	parsed++;
	string doc = OPEN;
	doc.append(s);
	doc += CLOSE;
	XML_Parser p = parser();
	Runs r;
	r.p = p; r.out = &out; r.all = all; r.base = from - OPEN.size(); r.parent = parent;
	XML_SetUserData(p, &r);
	XML_SetCharacterDataHandler(p, runs_chars);
	XML_SetCdataSectionHandler(p, runs_cdata, nullptr);
	XML_SetCommentHandler(p, runs_comment);
	XML_SetProcessingInstructionHandler(p, runs_pi);
	XML_SetElementHandler(p, runs_start, runs_end);
	if ( XML_Parse(p, doc.data(), (int)doc.size(), 1) == XML_STATUS_ERROR ) return failed(p, "the text at byte " + to_string(from), err);
	if ( r.stray ) { err = "the index does not match the file: an element at byte " + to_string(from) + " is not in it"; return false; };
	return true;
}

bool TextReader::children ( u64 e, vector<TextNode> &out, string &err ) {
	if ( ix.stag[e] == ix.len[e] ) return true;
	u64 at = ix.start[e] + ix.stag[e], last = e + ix.size[e];
	for ( u64 c = e + 1; c <= last; c += ix.size[c] + 1 ) {
		if ( !gap(at, ix.start[c], e, out, nullptr, err) ) return false;
		at = ix.end_of(c);
	};
	return gap(at, content_end(e), e, out, nullptr, err);
}

bool TextReader::leaves ( u64 e, vector<Leaf> &out, string &err ) {
	if ( ix.stag[e] == ix.len[e] ) return true;
	vector<TextNode> texts;
	u64 at = ix.start[e] + ix.stag[e], last = e + ix.size[e];
	for ( u64 c = e + 1; c <= last; c += ix.size[c] + 1 ) {
		if ( !gap(at, ix.start[c], e, texts, &out, err) ) return false;
		at = ix.end_of(c);
	};
	return gap(at, content_end(e), e, texts, &out, err);
}

namespace {
// comments and PIs at the document level; nothing inside the DOCTYPE
struct Outer {
	XML_Parser p;
	vector<Leaf> *out;
	long long base;
	int dtd = 0;
	void add ( Leaf::Kind k, const char *target, const char *data ) {
		if ( dtd ) return;
		Leaf l;
		l.kind = k; l.parent = Index::NONE;
		l.start = (u64)( base + XML_GetCurrentByteIndex(p) );
		l.end = l.start + (u64)XML_GetCurrentByteCount(p);
		if ( target ) l.target = target;
		l.data = data ? data : "";
		out->push_back(std::move(l));
	}
};
void XMLCALL outer_comment ( void *d, const XML_Char *data ) { ((Outer *)d)->add(Leaf::COMMENT, nullptr, data); }
void XMLCALL outer_pi ( void *d, const XML_Char *target, const XML_Char *data ) { ((Outer *)d)->add(Leaf::PI, target, data); }
void XMLCALL outer_dtd_start ( void *d, const XML_Char *, const XML_Char *, const XML_Char *, int ) { ((Outer *)d)->dtd++; }
void XMLCALL outer_dtd_end ( void *d ) { ((Outer *)d)->dtd--; }

bool outer ( const string &doc, long long base, vector<Leaf> &out, string &err ) {
	XML_Parser p = parser();
	Outer o;
	o.p = p; o.out = &out; o.base = base;
	XML_SetUserData(p, &o);
	XML_SetCommentHandler(p, outer_comment);
	XML_SetProcessingInstructionHandler(p, outer_pi);
	XML_SetDoctypeDeclHandler(p, outer_dtd_start, outer_dtd_end);
	XML_SetParamEntityParsing(p, XML_PARAM_ENTITY_PARSING_NEVER);
	if ( XML_Parse(p, doc.data(), (int)doc.size(), 1) == XML_STATUS_ERROR ) {
		err = string("cannot read what is outside the root element: ") + XML_ErrorString(XML_GetErrorCode(p));
		return false;
	};
	return true;
}
}

bool TextReader::document_leaves ( vector<Leaf> &before, vector<Leaf> &after, string &err ) {
	if ( !ix.elements() ) return true;
	// before the root: the prolog as it is, with an empty root; after it: an empty root, then the rest
	u64 rs = ix.start[0], re = ix.end_of(0);
	string doc(ix.bytes(0, rs));
	doc += "<x/>";
	if ( !outer(doc, 0, before, err) ) return false;
	doc = "<x/>";
	doc.append(ix.bytes(re, ix.file_size));
	return outer(doc, (long long)re - 4, after, err);
}

bool TextReader::value ( const TextNode &t, string &out, string &err ) {
	string_view s = ix.bytes(t.start, t.end);
	if ( plain(s) ) { out.assign(s); return true; };
	parsed++;
	string doc = OPEN;
	doc.append(s);
	doc += CLOSE;
	out.clear();
	XML_Parser p = parser();
	XML_SetUserData(p, &out);
	XML_SetCharacterDataHandler(p, collect);
	if ( XML_Parse(p, doc.data(), (int)doc.size(), 1) == XML_STATUS_ERROR ) return failed(p, "the text at byte " + to_string(t.start), err);
	return true;
}

bool TextReader::element ( u64 e, string &out, string &err ) {
	out.clear();
	if ( ix.stag[e] == ix.len[e] ) return true;
	u64 from = ix.start[e] + ix.stag[e], to = content_end(e);
	string_view s;
	string doc;
	if ( ix.size[e] == 0 ) {
		// no child elements: the content alone
		s = ix.bytes(from, to);
		if ( plain(s) ) { out.assign(s); return true; };
		doc = OPEN;
		doc.append(s);
		doc += CLOSE;
		s = doc;
	} else s = ix.element(e);   // the element as it is (expat without namespaces: prefixes need no declarations)
	parsed++;
	XML_Parser p = parser();
	XML_SetUserData(p, &out);
	XML_SetCharacterDataHandler(p, collect);
	if ( XML_Parse(p, s.data(), (int)s.size(), 1) == XML_STATUS_ERROR ) return failed(p, "the text of the element at byte " + to_string(ix.start[e]), err);
	return true;
}

}
