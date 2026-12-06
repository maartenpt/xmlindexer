// xmlindexer check — whether files are well-formed, with the verdict `index` would give, without building anything
//
// One expat pass per file, with namespace processing (as the indexer reads), no handlers: as fast as expat itself
// (xmlwf), without another program to install. A prefix used without a declaration is not an error (the indexer then
// reads the file without namespaces) but is reported, as files with it break namespace-aware tools.
//   FILE:LINE:COLUMN: MESSAGE            not well-formed (the index refuses it)
//   FILE: undeclared prefix (…)           well-formed; indexed without namespaces
#include <expat.h>
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

using namespace std;

namespace xmlindexer {

namespace {

// 0 = well-formed, 1 = not well-formed, 2 = unreadable; MSG: where and why
int parse_only ( const string &file, bool ns, string &msg, int &code ) {
	FILE *fh = fopen(file.c_str(), "rb");
	if ( !fh ) { msg = file + ": cannot open"; return 2; };
	XML_Parser p = ns ? XML_ParserCreateNS(NULL, '\x01') : XML_ParserCreate(NULL);
	XML_SetParamEntityParsing(p, XML_PARAM_ENTITY_PARSING_NEVER);
	const int CHUNK = 1 << 20;
	int rc = 0;
	for (;;) {
		void *buf = XML_GetBuffer(p, CHUNK);
		if ( !buf ) { msg = file + ": out of memory"; rc = 2; break; };
		size_t got = fread(buf, 1, CHUNK, fh);
		bool last = got < (size_t)CHUNK;
		if ( XML_ParseBuffer(p, (int)got, last) == XML_STATUS_ERROR ) {
			code = (int)XML_GetErrorCode(p);
			msg = file + ":" + to_string(XML_GetCurrentLineNumber(p)) + ":" + to_string(XML_GetCurrentColumnNumber(p)) + ": "
				+ XML_ErrorString(XML_GetErrorCode(p));
			rc = 1;
			break;
		};
		if ( last ) break;
	};
	fclose(fh);
	XML_ParserFree(p);
	return rc;
}

}

// check FILE …: problems on standard output, one line each; a summary on standard error.
// Exit 0 when every file is well-formed, 1 when one is not, 2 when one cannot be read.
int cmd_check ( const vector<string> &files ) {
	if ( files.empty() ) { cerr << "usage: xmlindexer check FILE.xml …\n"; return 2; };
	size_t bad = 0, unread = 0, prefix = 0;
	for ( auto &f : files ) {
		string msg;
		int code = 0;
		int rc = parse_only(f, true, msg, code);
		if ( rc == 1 && code == XML_ERROR_UNBOUND_PREFIX ) {
			string at = msg.substr(f.size() + 1);
			rc = parse_only(f, false, msg, code);
			if ( rc == 0 ) { prefix++; cout << f << ": undeclared prefix (" << at << "); indexed without namespaces\n"; continue; };
		};
		if ( rc == 1 ) bad++;
		if ( rc == 2 ) unread++;
		if ( rc ) cout << msg << "\n";
	};
	cerr << files.size() << " files: " << files.size() - bad - unread << " well-formed (" << prefix << " with an undeclared prefix), "
		<< bad << " not well-formed" << ( unread ? ", " + to_string(unread) + " unreadable" : string() ) << "\n";
	return unread ? 2 : bad ? 1 : 0;
}

}
