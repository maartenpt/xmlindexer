// xmlindexer — reading the attributes of one start tag (see starttag.hpp)
#include "starttag.hpp"
#include <expat.h>
#include <cstring>

using namespace std;

namespace xmlindexer {

static void XMLCALL on_start ( void *data, const XML_Char *qname, const XML_Char **attr ) {
	StartTag *t = (StartTag *)data;
	if ( !t->qname.empty() ) return;
	t->qname = qname;
	for ( int i = 0; attr[i]; i += 2 ) {
		if ( strcmp(attr[i], "xmlns") == 0 ) { t->nsdecls.push_back(make_pair(string(), string(attr[i + 1]))); continue; };
		if ( strncmp(attr[i], "xmlns:", 6) == 0 ) { t->nsdecls.push_back(make_pair(string(attr[i] + 6), string(attr[i + 1]))); continue; };
		t->atts.push_back(make_pair(string(attr[i]), string(attr[i + 1])));
	};
}

namespace {
// one parser per thread, reset for every tag: creating a parser costs more than parsing a start tag
struct Reusable {
	XML_Parser p = XML_ParserCreate(NULL);
	~Reusable () { XML_ParserFree(p); }
};
}

bool parse_starttag ( string_view tag, StartTag &out, string &err ) {
	// a start tag on its own is a complete element once it is made empty: "<x a='b'>" → "<x a='b'/>"
	string doc(tag);
	if ( doc.size() < 2 || doc.back() != '>' ) { err = "not a start tag: " + doc.substr(0, 60); return false; };
	if ( doc[doc.size() - 2] != '/' ) doc.insert(doc.size() - 1, "/");
	out = StartTag();   // OUT may be reused: the handler fills it only once
	static thread_local Reusable r;
	XML_ParserReset(r.p, NULL);
	XML_SetUserData(r.p, &out);
	XML_SetElementHandler(r.p, on_start, nullptr);
	bool ok = XML_Parse(r.p, doc.data(), (int)doc.size(), 1) != XML_STATUS_ERROR;
	if ( !ok ) err = string("cannot read the start tag ") + doc.substr(0, 60) + ": " + XML_ErrorString(XML_GetErrorCode(r.p));
	return ok;
}

}
