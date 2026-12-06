// xmlindexer — command line
//
//   xmlindexer index [--package=NAME] [--def=FILE] [--index=LINE] [--out=INDEX] FILE.xml …
//   xmlindexer query [--count|--offsets|--numbers|--elements] [--explain] [--limit=N] [--index=INDEX] [--no-build] PATH FILE.xml …
//   xmlindexer info [--index=INDEX] FILE.xml
//   xmlindexer version
//
// Without --out/--index the index lives in the per-user cache: $XMLINDEXER_HOME/cache, default ~/.xmlindexer/cache,
// named after the file's real path. query and info build or rebuild it when it is missing or stale.
#include "cql.hpp"
#include "definition.hpp"
#include "format.hpp"
#include "query.hpp"
#include "reader.hpp"
#include "render.hpp"
#include "tokens.hpp"
#include "writer.hpp"
#include "xpath.hpp"
#include <expat.h>
#include <sys/stat.h>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>

using namespace std;
using namespace xmlindexer;

static const char *USAGE =
	"usage: xmlindexer index [--package=NAME] [--def=FILE] [--index='LINE'] [--out=INDEX] [--list=LIST] FILE.xml …\n"
	"       xmlindexer query [--lang=xpath|lookup|cql] [--tokens=NAME,…] [--count|--offsets|--numbers|--elements] [--explain] [--limit=N] [NS] [--index=INDEX] [--list=LIST] [--no-build] [--trusted] QUERY FILE.xml …\n"
	"       xmlindexer render [--lang=xpath|lookup] [NS] [--part=ATT] [--span=ATT] [--no-slices] [--container=NAME] [--tokens=NAME] [--index=INDEX] [--no-build] PATH FILE.xml\n"
	"       xmlindexer context [--expand=NAME|--context=N] [--toktype=mtd] [--length] [--index=INDEX] [--no-build] FILE.xml\n"
	"       xmlindexer info [--index=INDEX] FILE.xml\n"
	"       xmlindexer check FILE.xml …   (well-formed? the verdict index would give; problems one per line, nothing built)\n"
	"       xmlindexer parse QUERY\n"
	"       xmlindexer packages\n"
	"       xmlindexer version\n"
	"\n"
	"--list=LIST (index, query): the files from LIST, one per line, \"FILE<TAB>INDEX\" to give each its own index path\n"
	"(\"-\": standard input); with several files, query prefixes each line with FILE: (--count: FILE<TAB>).\n"
	"\n"
	"What is indexed: always the structure (elements, names, path summary, attribute counts) and the values of\n"
	"@id and @xml:id; value, presence and\n"
	"token indexes as declared: --package (default tei), --def=FILE, --index='value tok@lemma' (repeatable).\n"
	"An index built by query/info uses the default; build it with index to choose.\n"
	"\n"
	"Query languages (--lang): xpath (default), lookup and cql. lookup asks for elements by what they are:\n"
	"  #w-123   tok#w-123   select tok where lemma = London and upos = PROPN in s where id = s-5\n"
	"cql is a light CQL over the token elements (--tokens, default tok, else w and pc), mainly for tests:\n"
	"  [lemma=\"have\"]   \"the\" [upos=\"ADJ\"]? [upos=\"NOUN\"]   [upos=\"ADJ\"] []{0,2} [upos=\"NOUN\"] within s\n"
	"  form (= word) is @form, else the text; fform, else form; nform, else fform. \"…\" matches the whole value (a regex only when it has regex characters),\n"
	"  /…/ anywhere; ! != & | ( ); repetition ? {m} {m,n} (at most 100). Every matching variant is a hit. Refused:\n"
	"  * + {m,}, %c %d, < >, named tokens, ::, <s>, containing/having. A value index (--package=teitok) answers a\n"
	"  condition without reading the tokens. Spans print as their tokens; --numbers gives FIRST<tab>LAST.\n"
	"\n"
	"An xpath QUERY is XPath 1.0. It is parsed in full and answered exactly:\n"
	"- the planner answers paths along / and // with attribute tests ([@a], [@a='v'], [@a!='v'], 'and'), e.g.\n"
	"  //tok/del[@hand] or /TEI/text//pb[@n='12'], from the indexes;\n"
	"- everything else about elements and attributes is answered step by step from the element table: all element\n"
	"  axes (.., ancestor::, following-sibling::, preceding:: …), positions ([1], [last()], position()), or, not(),\n"
	"  count(), name(), local-name(), (…)[n], tests on child elements ([tok/@lemma='x']), comparisons of attribute\n"
	"  values with strings and numbers.\n"
	"- text is read from the bytes between the elements: text() nodes (//p/text()[1], //text()[contains(., 'x')]/..)\n"
	"  and the text of elements (//w[. = 'x'], //w[. > 5], string(//title), normalize-space()); id(), lang();\n"
	"- a query may give attributes (//w/@lemma: one name=\"value\" per line), text nodes (one value per line) or a\n"
	"  number, string or boolean (count(//w), string(//w/@lemma), sum(//s/@n)), with the core string and number\n"
	"  functions. --numbers prints element numbers (attributes and text after their element's number); --elements\n"
	"  prints element numbers only and refuses any other answer (for programs that want elements).\n"
	"- the other nodes: comment(), processing-instruction(), node() (//p/node(): text and comments too), the\n"
	"  namespace axis, every axis from and to them, and node-sets of mixed kinds (//w/@lemma | //w/text()). A comment\n"
	"  or PI prints as written, a namespace node as xmlns:p=\"uri\", the document node (/*/..) as the whole file;\n"
	"  --numbers: the parent's number (doc at the top), then #comment, #pi TARGET or #namespace PREFIX and the value.\n"
	"Variables ($x) are refused: a query has no way to bind them. parse shows how a query is read and what answers it.\n"
	"\n"
	"Namespaces: names match on their local part unless --namespaces is given; then (NS) prefixes are bound as in\n"
	"XPath: --ns PREFIX=URI (repeatable; else the document's own declaration of the prefix), *:name for any\n"
	"namespace, and an unprefixed name means no namespace (or --default-ns=URI). --default-prefix=tei lets tei: stand\n"
	"for the document's own default namespace (xmlns=\"…\"), so //tei:div works without typing the URI; a prefix the\n"
	"document does not declare can also come from the index definition (package tei: tei). A URI given with --ns,\n"
	"--default-ns or the definition that the document does not use is an error, which lists what it does declare.\n"
	"\n"
	"render gives each selected element as a well-formed fragment; an empty element renders what it stands for:\n"
	"with @sameAs (--span) the span from its first to its last listed id, otherwise (a milestone: pb, lb, empty s …)\n"
	"everything up to the next element of its kind or the end of <text> (--container). Open elements are reopened\n"
	"and closed; --part=part marks them TEI-style (I, M, F). --tokens=tok ends a slice after its last <tok>, as\n"
	"TEITOK does.\n"
	"\n"
	"context reads lines \"FROM TO\" (token positions in the file, from 0, as a corpus encoder counts them: <tok>,\n"
	"<mtok> for its toks, <dtok>s for a tok that has them; --toktype as the encoder's) and prints the bytes from the\n"
	"first token to the last, widened by --context=N tokens or to the enclosing --expand=NAME; --length prints the\n"
	"number of positions.\n";

static const char *DEFAULT_PACKAGE = "tei";

static vector<string> split ( const string &s, char sep ) {
	vector<string> res;
	string cur;
	for ( char c : s ) { if ( c == sep ) { if ( !cur.empty() ) res.push_back(cur); cur.clear(); } else cur += c; };
	if ( !cur.empty() ) res.push_back(cur);
	return res;
}

// The cache path for FILE: FNV-1a of its real path, so that every reader can compute it
static string cache_path ( const string &file ) {
	char real[PATH_MAX];
	string rp = realpath(file.c_str(), real) ? string(real) : file;
	u64 h = 1469598103934665603ULL;
	for ( unsigned char c : rp ) { h ^= c; h *= 1099511628211ULL; };
	char hex[17];
	snprintf(hex, sizeof hex, "%016llx", (unsigned long long)h);
	const char *home = getenv("XMLINDEXER_HOME");
	string dir = home && *home ? string(home) : string(getenv("HOME") ? getenv("HOME") : ".") + "/.xmlindexer";
	return dir + "/cache/" + hex + ".xmlidx";
}

static bool ensure_dir ( const string &path ) {
	size_t slash = path.rfind('/');
	if ( slash == string::npos ) return true;
	string dir = path.substr(0, slash);
	struct stat sb;
	if ( stat(dir.c_str(), &sb) == 0 ) return true;
	if ( !ensure_dir(dir) ) return false;
	return mkdir(dir.c_str(), 0775) == 0;
}

// The index for FILE, built when missing or stale (unless NOBUILD); null (and ERR) when there is none
// TRUSTED: the caller has just checked (or built) this index itself (the PHP reader), so the same-second rule is not applied again
static bool trusted = false;

// --list=FILE: the files to read, one per line, each with the index to use: "XML<TAB>INDEX" ("XML" alone: the cache
// path). For callers that keep indexes their own way (TEITOK: md5 of the real path in its project's tmp folder), so one
// process can answer for many files. "-" reads the list from standard input.
static map<string, string> listed_index;

static bool read_list ( const string &src, vector<string> &files, string &err ) {
	ifstream in;
	if ( src != "-" ) { in.open(src); if ( !in ) { err = "cannot read the list " + src; return false; }; };
	istream &is = src == "-" ? cin : in;
	string line;
	while ( getline(is, line) ) {
		if ( !line.empty() && line.back() == '\r' ) line.pop_back();
		if ( line.empty() ) continue;
		size_t tab = line.find('\t');
		string f = line.substr(0, tab);
		if ( tab != string::npos && tab + 1 < line.size() ) listed_index[f] = line.substr(tab + 1);
		files.push_back(f);
	};
	return true;
}

static unique_ptr<Index> open_index ( const string &file, const string &given, bool nobuild, string &err ) {
	auto li = listed_index.find(file);
	string path = !given.empty() ? given : li != listed_index.end() ? li->second : cache_path(file);
	unique_ptr<Index> ix(new Index());
	if ( ix->open(path, file, err, trusted) ) return ix;
	if ( nobuild ) return nullptr;
	if ( !ensure_dir(path) ) { err = "cannot create the folder for " + path; return nullptr; };
	Definition def;
	if ( !def.add_package(DEFAULT_PACKAGE, err) || build_index(file, path, def, err) != 0 ) return nullptr;
	ix.reset(new Index());
	err.clear();
	if ( !ix->open(path, file, err, true) ) return nullptr;
	return ix;
}

static int cmd_index ( const vector<string> &args ) {
	Definition def;
	vector<string> files;
	string out, err;
	bool chosen = false;
	for ( const string &a : args ) {
		bool ok = true;
		if ( a.rfind("--package=", 0) == 0 ) { ok = def.add_package(a.substr(10), err); chosen = true; }
		else if ( a.rfind("--def=", 0) == 0 ) { ok = def.add_file(a.substr(6), err); chosen = true; }
		else if ( a.rfind("--index=", 0) == 0 ) ok = def.add_line(a.substr(8), err);
		else if ( a.rfind("--out=", 0) == 0 ) out = a.substr(6);
		else if ( a.rfind("--list=", 0) == 0 ) ok = read_list(a.substr(7), files, err);
		else if ( a.rfind("--", 0) == 0 ) { cerr << "xmlindexer: unknown option " << a << "\n" << USAGE; return 2; }
		else files.push_back(a);
		if ( !ok ) { cerr << "xmlindexer: " << err << "\n"; return 2; };
	};
	if ( !chosen && !def.add_package(DEFAULT_PACKAGE, err) ) { cerr << "xmlindexer: " << err << "\n"; return 2; };
	if ( files.empty() || ( !out.empty() && files.size() > 1 ) ) { cerr << USAGE; return 2; };
	int rc = 0;
	for ( const string &f : files ) {
		auto li = listed_index.find(f);
		string path = !out.empty() ? out : li != listed_index.end() ? li->second : cache_path(f);
		if ( out.empty() && !ensure_dir(path) ) { cerr << "xmlindexer: cannot create the folder for " << path << "\n"; rc = 1; continue; };
		int r = build_index(f, path, def, err);
		if ( r ) { cerr << "xmlindexer: " << err << "\n"; rc = r; }
		else if ( out.empty() ) cout << f << "\t" << path << "\n";
	};
	return rc;
}

static int cmd_packages () {
	for ( const string &p : package_names() ) {
		cout << "== " << p << "\n" << package_text(p);
		if ( !*package_text(p) ) cout << "(the structure and the ids only)\n";
	};
	return 0;
}

// The namespace options; true when A was one of them
static bool ns_option ( const string &a, Namespaces &nso, string &err ) {
	if ( a == "--namespaces" ) { nso.strict = true; return true; };
	if ( a.rfind("--default-ns=", 0) == 0 ) { nso.strict = true; nso.default_uri = a.substr(13); return true; };
	if ( a.rfind("--default-prefix=", 0) == 0 ) {
		nso.strict = true; nso.default_prefix = a.substr(17);
		if ( nso.default_prefix.empty() || nso.default_prefix.find_first_of(":= ") != string::npos ) err = "--default-prefix needs a prefix, e.g. --default-prefix=tei";
		return true;
	};
	if ( a.rfind("--ns=", 0) == 0 || a.rfind("--ns:", 0) == 0 ) {
		string b = a.substr(5);
		size_t eq = b.find('=');
		if ( eq == string::npos ) { err = "--ns needs PREFIX=URI"; return true; };
		nso.strict = true;
		nso.bind[b.substr(0, eq)] = b.substr(eq + 1);
		return true;
	};
	return false;
}

static int query_values ( const Query &q, const vector<string> &files, const string &given, bool nobuild, const string &mode, u64 limit, bool explain, const Namespaces &nso );

static int query_values ( const Query &q, const vector<string> &files, const string &given, bool nobuild, const string &mode, u64 limit, bool explain, const Namespaces &nso, bool many );
namespace xmlindexer {
int cmd_check ( const vector<string> &files );
int query_cql ( const CqlQuery &q, const vector<string> &files, const vector<string> &tokens, const string &mode, u64 limit, bool explain,
	const function<unique_ptr<Index> ( const string &, string & )> &open );
}

static int cmd_query ( const vector<string> &args ) {
	string mode = "xml", given, query;
	u64 limit = 0;
	bool nobuild = false, explain = false;
	vector<string> files;
	string lang = "xpath";
	vector<string> tokens;
	Namespaces nso;
	string nserr;
	for ( size_t i = 0; i < args.size(); i++ ) {
		string a = args[i];
		if ( a == "--ns" && i + 1 < args.size() ) a = "--ns=" + args[++i];
		if ( a == "--default-prefix" && i + 1 < args.size() ) a = "--default-prefix=" + args[++i];
		if ( ns_option(a, nso, nserr) ) { if ( !nserr.empty() ) { cerr << "xmlindexer: " << nserr << "\n"; return 2; }; continue; };
		if ( a.rfind("--lang=", 0) == 0 ) { lang = a.substr(7); continue; };
		if ( a.rfind("--tokens=", 0) == 0 ) {   // cql: the token elements
			string l = a.substr(9);
			for ( size_t p = 0; p <= l.size(); ) { size_t c = l.find(',', p); if ( c == string::npos ) c = l.size(); if ( c > p ) tokens.push_back(l.substr(p, c - p)); p = c + 1; };
			continue;
		};
		if ( a == "--count" ) mode = "count";
		else if ( a == "--offsets" ) mode = "offsets";
		else if ( a == "--numbers" ) mode = "numbers";
		else if ( a == "--elements" ) mode = "elements";
		else if ( a.rfind("--limit=", 0) == 0 ) limit = strtoull(a.c_str() + 8, nullptr, 10);
		else if ( a.rfind("--index=", 0) == 0 ) given = a.substr(8);
		else if ( a.rfind("--list=", 0) == 0 ) { string e; if ( !read_list(a.substr(7), files, e) ) { cerr << "xmlindexer: " << e << "\n"; return 2; }; }
		else if ( a == "--no-build" ) nobuild = true;
		else if ( a == "--trusted" ) trusted = true;
		else if ( a == "--explain" ) explain = true;
		else if ( a.rfind("--", 0) == 0 ) { cerr << "xmlindexer: unknown option " << a << "\n" << USAGE; return 2; }
		else if ( query.empty() ) query = a;
		else files.push_back(a);
	};
	if ( query.empty() || files.empty() || ( !given.empty() && files.size() > 1 ) ) { cerr << USAGE; return 2; };
	string err;
	if ( lang == "cql" ) {
		CqlQuery cq;
		if ( !parse_cql(query, cq, err) ) { cerr << "xmlindexer: " << err << "\n"; return 2; };
		return query_cql(cq, files, tokens, mode, limit, explain, [&] ( const string &f, string &e ) { return open_index(f, given, nobuild, e); });
	};
	if ( !tokens.empty() ) { cerr << "xmlindexer: --tokens is for --lang=cql\n"; return 2; };
	Query alts;
	if ( !parse_any(lang, query, alts, err) ) { cerr << "xmlindexer: " << err << "\n"; return 2; };
	int rc = 0;
	bool many = files.size() > 1;
	if ( !alts.elements ) return query_values(alts, files, given, nobuild, mode, limit, explain, nso, many);
	for ( const string &f : files ) {
		unique_ptr<Index> ixp = open_index(f, given, nobuild, err);
		if ( !ixp ) { cerr << "xmlindexer: " << err << "\n"; rc = 1; continue; };
		const Index &ix = *ixp;
		vector<u64> hits;
		Explain ex;
		if ( !run_any(ix, alts, limit, hits, err, explain ? &ex : nullptr, &nso) ) {
			// the document node among the answers (/*/.., //comment()/..): written as general nodes are
			if ( alts.expr && err == XPATH_DOCUMENT_NODE ) { ixp.reset(); rc |= query_values(alts, {f}, given, nobuild, mode, limit, explain, nso, many); continue; };
			cerr << "xmlindexer: " << f << ": " << err << "\n"; rc = 1; continue; };
		for ( auto &l : ex.lines ) cerr << ( many ? f + ": " : string() ) << l << "\n";
		if ( mode == "count" ) { if ( many ) cout << f << "\t"; cout << hits.size() << "\n"; continue; };
		for ( u64 e : hits ) {
			if ( many ) cout << f << ":";
			if ( mode == "offsets" ) cout << ix.start[e] << "\t" << ix.end_of(e) << "\n";
			else if ( mode == "numbers" || mode == "elements" ) cout << e << "\n";
			else cout << ix.element(e) << "\n";
		};
	};
	return rc;
}

// An attribute value for output: XML-escaped, and line breaks and tabs as character references (one per line)
static string escaped ( const string &v ) {
	string o;
	for ( char c : v ) switch ( c ) {
		case '&': o += "&amp;"; break;
		case '<': o += "&lt;"; break;
		case '"': o += "&quot;"; break;
		case '\n': o += "&#10;"; break;
		case '\r': o += "&#13;"; break;
		case '\t': o += "&#9;"; break;
		default: o += c;
	};
	return o;
}

// A query that gives attributes, text nodes or a value (string, number, boolean), per file:
// - attributes: name="value" per line (--offsets: the element's byte range and the name; --count: how many);
// - text nodes: the value per line, escaped as attribute values are (--offsets: the text's own bytes and text());
// - other or mixed nodes: each as above; a comment or PI as written, a namespace node as xmlns:p="uri";
//   --numbers: the element's number (the parent's for leaves, doc at the top), then #comment, #pi TARGET or
//   #namespace PREFIX and the escaped value;
// - a value: as XPath's string() writes it (--count and --offsets need a node-set)
static int query_values ( const Query &q, const vector<string> &files, const string &given, bool nobuild, const string &mode, u64 limit, bool explain, const Namespaces &nso, bool many ) {
	int rc = 0;
	string err;
	for ( const string &f : files ) {
		unique_ptr<Index> ixp = open_index(f, given, nobuild, err);
		if ( !ixp ) { cerr << "xmlindexer: " << err << "\n"; rc = 1; continue; };
		const Index &ix = *ixp;
		XResult r;
		Explain ex;
		if ( explain ) ex.add("evaluated step by step (the planner does not cover it: " + q.why + ")");
		if ( !eval_xpath_value(ix, *q.expr, &nso, r, err, explain ? &ex : nullptr) ) { cerr << "xmlindexer: " << f << ": " << err << "\n"; rc = 1; continue; };
		for ( auto &l : ex.lines ) cerr << ( many ? f + ": " : string() ) << l << "\n";
		if ( mode == "elements" && r.type != VType::NODES ) {
			// a general answer: named by its first node that is not an element
			string what = r.kind();
			if ( r.type == VType::MIXED ) for ( const XItem &x : r.items ) if ( x.kind != "element" ) {
				what = x.kind == "document" ? "the document node" : x.kind == "text" ? "text nodes" : x.kind == "attribute" ? "attributes"
					: x.kind == "namespace" ? "namespace nodes" : x.kind == "comment" ? "comments" : "processing instructions";
				break;
			};
			cerr << "xmlindexer: " << f << ": the query gives " << what << ", not elements\n";
			rc = 2; continue;
		};
		if ( r.type == VType::MIXED ) {
			if ( limit && r.items.size() > limit ) r.items.resize(limit);
			if ( mode == "count" ) { if ( many ) cout << f << "\t"; cout << r.items.size() << "\n"; continue; };
			for ( const XItem &x : r.items ) {
				if ( many ) cout << f << ":";
				string parent = x.element == Index::NONE ? string("doc") : to_string(x.element);
				bool leaf = x.kind == "text" || x.kind == "comment" || x.kind == "processing-instruction";
				string nsname = x.name.empty() ? string("xmlns") : "xmlns:" + x.name;
				if ( x.kind == "document" ) {   // the whole file
					if ( mode == "offsets" ) cout << 0 << "\t" << ix.file_size << "\t/\n";
					else if ( mode == "numbers" ) cout << "doc\n";
					else cout << ix.bytes(0, ix.file_size) << "\n";
				} else if ( mode == "offsets" ) {
					if ( leaf ) cout << x.start << "\t" << x.end << "\t" << x.kind << "(" << ( x.kind == "processing-instruction" ? x.name : string() ) << ")\n";
					else cout << ix.start[x.element] << "\t" << ix.end_of(x.element) << ( x.kind == "attribute" ? "\t@" + x.name : x.kind == "namespace" ? "\tnamespace::" + x.name : string() ) << "\n";
				} else if ( mode == "numbers" ) {
					if ( x.kind == "element" ) cout << x.element << "\n";
					else if ( x.kind == "attribute" ) cout << x.element << "\t" << x.name << "=\"" << escaped(x.value) << "\"\n";
					else if ( x.kind == "text" ) cout << parent << "\t" << escaped(x.value) << "\n";
					else if ( x.kind == "comment" ) cout << parent << "\t#comment\t" << escaped(x.value) << "\n";
					else if ( x.kind == "processing-instruction" ) cout << parent << "\t#pi\t" << x.name << "\t" << escaped(x.value) << "\n";
					else cout << x.element << "\t#namespace\t" << x.name << "\t" << escaped(x.value) << "\n";
				} else {
					if ( x.kind == "element" ) cout << ix.element(x.element) << "\n";
					else if ( x.kind == "attribute" ) cout << x.name << "=\"" << escaped(x.value) << "\"\n";
					else if ( x.kind == "namespace" ) cout << nsname << "=\"" << escaped(x.value) << "\"\n";
					else if ( x.kind == "text" ) cout << escaped(x.value) << "\n";
					else cout << ix.bytes(x.start, x.end) << "\n";   // a comment or PI as it is written
				};
			};
			continue;
		};
		if ( r.type == VType::NODES ) {   // a general query whose answer is elements after all
			if ( limit && r.elements.size() > limit ) r.elements.resize(limit);
			if ( mode == "count" ) { if ( many ) cout << f << "\t"; cout << r.elements.size() << "\n"; continue; };
			for ( u64 e : r.elements ) {
				if ( many ) cout << f << ":";
				if ( mode == "offsets" ) cout << ix.start[e] << "\t" << ix.end_of(e) << "\n";
				else if ( mode == "numbers" || mode == "elements" ) cout << e << "\n";
				else cout << ix.element(e) << "\n";
			};
			continue;
		};
		if ( r.type == VType::TEXTS ) {
			if ( limit && r.texts.size() > limit ) r.texts.resize(limit);
			if ( mode == "count" ) { if ( many ) cout << f << "\t"; cout << r.texts.size() << "\n"; continue; };
			for ( const XText &t : r.texts ) {
				if ( many ) cout << f << ":";
				if ( mode == "offsets" ) cout << t.start << "\t" << t.end << "\ttext()\n";
				else if ( mode == "numbers" ) cout << t.parent << "\t" << escaped(t.value) << "\n";
				else cout << escaped(t.value) << "\n";
			};
			continue;
		};
		if ( r.type != VType::ATTRS ) {
			if ( mode != "xml" && mode != "numbers" ) { cerr << "xmlindexer: --" << mode << " needs a node-set; this query gives " << r.kind() << "\n"; return 2; };
			cout << ( many ? f + "\t" : string() ) << ( mode == "numbers" ? escaped(r.text()) : r.text() ) << "\n";
			continue;
		};
		if ( limit && r.atts.size() > limit ) r.atts.resize(limit);
		if ( mode == "count" ) { if ( many ) cout << f << "\t"; cout << r.atts.size() << "\n"; continue; };
		for ( const XAtt &a : r.atts ) {
			if ( many ) cout << f << ":";
			if ( mode == "offsets" ) cout << ix.start[a.element] << "\t" << ix.end_of(a.element) << "\t@" << a.name << "\n";
			else if ( mode == "numbers" ) cout << a.element << "\t" << a.name << "=\"" << escaped(a.value) << "\"\n";
			else cout << a.name << "=\"" << escaped(a.value) << "\"\n";
		};
	};
	return rc;
}

static int cmd_render ( const vector<string> &args ) {
	RenderOptions opt;
	string given, query, file, err, lang = "xpath";
	bool nobuild = false;
	Namespaces nso;
	string nserr;
	for ( size_t i = 0; i < args.size(); i++ ) {
		string a = args[i];
		if ( a == "--ns" && i + 1 < args.size() ) a = "--ns=" + args[++i];
		if ( a == "--default-prefix" && i + 1 < args.size() ) a = "--default-prefix=" + args[++i];
		if ( ns_option(a, nso, nserr) ) { if ( !nserr.empty() ) { cerr << "xmlindexer: " << nserr << "\n"; return 2; }; continue; };
		if ( a.rfind("--lang=", 0) == 0 ) lang = a.substr(7);
		else if ( a.rfind("--part=", 0) == 0 ) opt.part = a.substr(7);
		else if ( a.rfind("--span=", 0) == 0 ) opt.span_att = a.substr(7);
		else if ( a == "--no-slices" ) opt.slices = false;
		else if ( a.rfind("--container=", 0) == 0 ) opt.container = a.substr(12);
		else if ( a.rfind("--tokens=", 0) == 0 ) opt.tokens = a.substr(9);
		else if ( a.rfind("--index=", 0) == 0 ) given = a.substr(8);
		else if ( a == "--no-build" ) nobuild = true;
		else if ( a == "--trusted" ) trusted = true;
		else if ( a.rfind("--", 0) == 0 ) { cerr << "xmlindexer: unknown option " << a << "\n" << USAGE; return 2; }
		else if ( query.empty() ) query = a;
		else if ( file.empty() ) file = a;
		else { cerr << USAGE; return 2; };
	};
	if ( query.empty() || file.empty() ) { cerr << USAGE; return 2; };
	Query alts;
	if ( !parse_any(lang, query, alts, err) ) { cerr << "xmlindexer: " << err << "\n"; return 2; };
	if ( !alts.elements ) { cerr << "xmlindexer: render needs a query that selects elements\n"; return 2; };
	unique_ptr<Index> ixp = open_index(file, given, nobuild, err);
	if ( !ixp ) { cerr << "xmlindexer: " << err << "\n"; return 1; };
	vector<u64> hits;
	if ( !run_any(*ixp, alts, 0, hits, err, nullptr, &nso) ) { cerr << "xmlindexer: " << err << "\n"; return 1; };
	for ( u64 e : hits ) {
		string frag;
		if ( !render_element(*ixp, e, opt, frag, err) ) { cerr << "xmlindexer: " << err << "\n"; return 1; };
		cout << frag << "\n";
	};
	return 0;
}

static int cmd_context ( const vector<string> &args ) {
	TokenModel m;
	string given, file, expand, err;
	u64 context = 0;
	bool nobuild = false, length = false;
	for ( const string &a : args ) {
		if ( a.rfind("--expand=", 0) == 0 ) expand = a.substr(9);
		else if ( a.rfind("--context=", 0) == 0 ) context = strtoull(a.c_str() + 10, nullptr, 10);
		else if ( a.rfind("--toktype=", 0) == 0 ) m.type = a.substr(10);
		else if ( a.rfind("--tok=", 0) == 0 ) m.tok = a.substr(6);
		else if ( a == "--length" ) length = true;
		else if ( a.rfind("--index=", 0) == 0 ) given = a.substr(8);
		else if ( a == "--no-build" ) nobuild = true;
		else if ( a == "--trusted" ) trusted = true;
		else if ( a.rfind("--", 0) == 0 ) { cerr << "xmlindexer: unknown option " << a << "\n" << USAGE; return 2; }
		else file = a;
	};
	if ( file.empty() ) { cerr << USAGE; return 2; };
	unique_ptr<Index> ixp = open_index(file, given, nobuild, err);
	if ( !ixp ) { cerr << "xmlindexer: " << err << "\n"; return 1; };
	vector<u64> seq;
	if ( !token_sequence(*ixp, m, seq, err) ) { cerr << "xmlindexer: " << err << "\n"; return 1; };
	if ( length ) { cout << seq.size() << "\n"; return 0; };
	string line;
	int rc = 0;
	while ( getline(cin, line) ) {
		unsigned long long a, b;
		int n = sscanf(line.c_str(), "%llu %llu", &a, &b);
		if ( n < 1 ) continue;
		if ( n == 1 ) b = a;
		string out;
		if ( !token_context(*ixp, seq, a, b, context, expand, out, err) ) { cerr << "xmlindexer: " << err << "\n"; cout << "\n"; rc = 1; continue; };
		cout << out << "\n";
	};
	return rc;
}

static int cmd_info ( const vector<string> &args ) {
	string given, file, err;
	for ( const string &a : args ) {
		if ( a.rfind("--index=", 0) == 0 ) given = a.substr(8);
		else if ( a.rfind("--", 0) == 0 ) { cerr << "xmlindexer: unknown option " << a << "\n" << USAGE; return 2; }
		else file = a;
	};
	if ( file.empty() ) { cerr << USAGE; return 2; };
	unique_ptr<Index> ixp = open_index(file, given, false, err);
	if ( !ixp ) { cerr << "xmlindexer: " << err << "\n"; return 1; };
	const Index &ix = *ixp;
	cout << file << ": " << ix.elements() << " elements\n\nindex definition:\n" << ix.definition << "\nindexes:";
	for ( auto &v : ix.indexes ) cout << " " << v.entry.elm << "@" << v.entry.att << ( v.entry.kind == IndexEntry::PRESENCE ? "(presence)" : v.entry.kind == IndexEntry::TOKEN ? "(token)" : "" );
	cout << "\n\nelement\tcount\tattributes (how many carry them)\n";
	map<u64, vector<pair<string, u64>>> atts;
	for ( u64 i = 0; i < ix.att_name.size(); i++ ) atts[ix.att_name[i]].push_back(make_pair(string(ix.attnames[ix.att_att[i]]), ix.att_count[i]));
	for ( u64 g = 0; g < ix.names.size(); g++ ) {
		cout << ix.names[g] << "\t" << ix.byname[g].count() << "\t";
		bool first = true;
		for ( auto &a : atts[g] ) { cout << ( first ? "" : " " ) << a.first << "=" << a.second; first = false; };
		cout << "\n";
	};
	cout << "\n" << ix.path_count.size() << " distinct paths\n";
	cout << "namespaces: " << ( ix.ns_aware ? "read with namespace processing" : "a prefix is used without a declaration: indexed without namespaces" );
	for ( auto &d : ix.ns ) cout << "  " << ( d.first.empty() ? "(default)" : d.first ) << "=" << d.second;
	cout << "\n";
	cout << "index: " << ix.index_size() << " bytes in " << ix.sections.size() << " sections; XML: " << ix.file_size << " bytes\n";
	return 0;
}

// xmlindexer parse QUERY: the XPath 1.0 tree, and the planner's steps or what it does not cover (exit 1)
static int cmd_parse ( const vector<string> &args ) {
	if ( args.size() != 1 ) { cerr << USAGE; return 2; };
	Expr e;
	string err;
	if ( !parse_xpath(args[0], e, err) ) { cerr << "xmlindexer: " << err << "\n"; return 2; };
	cout << xpath_string(e) << "\n";
	vector<vector<Step>> alts;
	if ( !lower_xpath(e, alts, err) ) {
		string why = err;
		if ( !check_xpath(e, err) ) { cout << "not covered: " << err << "\n"; return 1; };
		cout << "evaluated step by step (the planner does not cover it: " << why << ")\n";
		return 0;
	};
	for ( auto &alt : alts ) {
		cout << "covered:";
		for ( auto &st : alt ) {
			cout << ( st.descendant ? " //" : " /" ) << ( st.prefix.empty() ? "" : st.prefix + ":" ) << st.name;
			for ( auto &p : st.preds ) cout << "[@" << p.att << ( p.op == Pred::EXISTS ? "" : p.op == Pred::EQ ? "='" + p.val + "'" : "!='" + p.val + "'" ) << "]";
		};
		cout << "\n";
	};
	return 0;
}

int main ( int argc, char *argv[] ) {
	if ( argc < 2 ) { cerr << USAGE; return 2; };
	string cmd = argv[1];
	vector<string> args(argv + 2, argv + argc);
	if ( cmd == "index" ) return cmd_index(args);
	if ( cmd == "query" ) return cmd_query(args);
	if ( cmd == "info" ) return cmd_info(args);
	if ( cmd == "check" ) return xmlindexer::cmd_check(args);
	if ( cmd == "render" ) return cmd_render(args);
	if ( cmd == "context" ) return cmd_context(args);
	if ( cmd == "packages" ) return cmd_packages();
	if ( cmd == "parse" ) return cmd_parse(args);
	if ( cmd == "version" || cmd == "--version" ) { cout << "xmlindexer " << VERSION << " (" << FORMAT << ", " << XML_ExpatVersion() << ")\n"; return 0; };
	if ( cmd == "-h" || cmd == "--help" || cmd == "help" ) { cout << USAGE; return 0; };
	cerr << "xmlindexer: unknown command " << cmd << "\n" << USAGE;
	return 2;
}
