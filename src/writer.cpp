// xmlindexer — writing an index (format 3): one pass of expat over the XML file collects the element table, the
// path summary, attribute counts and the declared indexes; then the sections are written (see format.hpp)
#include <unistd.h>
#include "writer.hpp"
#include "format.hpp"
#include "lists.hpp"
#include <expat.h>
#include <sys/stat.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <unordered_map>

using namespace std;

namespace xmlindexer {

namespace {

struct Concrete {                       // one index as written: kind, element pattern, a real attribute name
	IndexEntry entry;
	unordered_map<string, vector<u64>> values;   // value/token: value → elements (ascending by construction)
	vector<u64> carriers;                         // presence: elements
};

struct PathNode { u64 parent; u64 name; u64 count; };   // parent is node + 1, 0 for a top node

struct State {
	XML_Parser parser;
	const Definition *def;
	vector<u64> start, end, stag, parent, name, path;      // per element; parent is index + 1, 0 = none
	vector<u64> stack;
	unordered_map<string, u64> nameid;
	vector<string> names;
	vector<PathNode> paths;
	map<pair<u64, u64>, u64> pathchild;                    // (parent node + 1, name) → node
	map<pair<u64, string>, u64> atts;                      // (name, attribute) → count
	vector<Concrete> idx;
	map<pair<size_t, string>, size_t> concrete;            // (definition entry, attribute) → idx
	bool nsmode = true;                                    // parsed with namespace processing
	map<string, int> nsdecls;                              // "prefix=uri" as declared in the document
};

// expat in namespace mode reports names as "uri SEP local SEP prefix" (or just "local" without a namespace)
const char NSSEP = '\x1d';

struct Name { string uri, local, prefix; };

Name split_name ( const State &st, const char *raw ) {
	Name n;
	if ( !st.nsmode ) {   // no namespace processing: the name as written
		const char *c = strrchr(raw, ':');
		n.local = c ? string(c + 1) : string(raw);
		if ( c ) n.prefix = string(raw, c - raw);
		return n;
	};
	const char *a = strchr(raw, NSSEP);
	if ( !a ) { n.local = raw; return n; };
	n.uri = string(raw, a - raw);
	const char *b = strchr(a + 1, NSSEP);
	n.local = b ? string(a + 1, b - a - 1) : string(a + 1);
	if ( b ) n.prefix = string(b + 1);
	return n;
}

// Element names are stored with their namespace in Clark notation ({uri}local), or as the local name without one
string element_key ( const Name &n ) { return n.uri.empty() ? n.local : "{" + n.uri + "}" + n.local; }
// Attribute names are stored as written (xml:id, xlink:href); the declarations resolve their prefixes
string attribute_key ( const Name &n ) { return n.prefix.empty() ? n.local : n.prefix + ":" + n.local; }

void XMLCALL on_ns ( void *data, const XML_Char *prefix, const XML_Char *uri ) {
	State *st = (State *)data;
	st->nsdecls[string(prefix ? prefix : "") + "=" + string(uri ? uri : "")]++;
}

// The index for definition entry K and attribute ATT, created on first use
Concrete &concrete_for ( State &st, size_t k, const string &att ) {
	auto key = make_pair(k, att);
	auto it = st.concrete.find(key);
	if ( it != st.concrete.end() ) return st.idx[it->second];
	IndexEntry e = st.def->entries[k];
	e.att = att;
	// two entries that resolve to the same index (value *@n and value *@*) share it
	for ( size_t i = 0; i < st.idx.size(); i++ ) {
		const IndexEntry &x = st.idx[i].entry;
		if ( x.kind == e.kind && x.elm == e.elm && x.att == e.att ) { st.concrete[key] = i; return st.idx[i]; };
	};
	st.idx.push_back(Concrete{e, {}, {}});
	st.concrete[key] = st.idx.size() - 1;
	return st.idx.back();
}

void XMLCALL on_start ( void *data, const XML_Char *qname, const XML_Char **attr ) {
	State *st = (State *)data;
	u64 at = (u64)XML_GetCurrentByteIndex(st->parser);
	u64 len = (u64)XML_GetCurrentByteCount(st->parser);
	Name en = split_name(*st, qname);
	string key = element_key(en), nm = en.local;   // definitions and their patterns use local names
	auto it = st->nameid.find(key);
	u64 nid;
	if ( it == st->nameid.end() ) { nid = st->names.size(); st->nameid[key] = nid; st->names.push_back(key); }
	else nid = it->second;
	u64 e = st->start.size();
	u64 parentnode = st->stack.empty() ? 0 : st->path[st->stack.back()] + 1;
	auto pk = make_pair(parentnode, nid);
	auto pit = st->pathchild.find(pk);
	u64 node;
	if ( pit == st->pathchild.end() ) { node = st->paths.size(); st->paths.push_back(PathNode{parentnode, nid, 0}); st->pathchild[pk] = node; }
	else node = pit->second;
	st->paths[node].count++;
	st->start.push_back(at);
	st->end.push_back(0);
	st->stag.push_back(len);
	st->parent.push_back(st->stack.empty() ? 0 : st->stack.back() + 1);
	st->name.push_back(nid);
	st->path.push_back(node);
	const Definition &def = *st->def;
	for ( int i = 0; attr[i]; i += 2 ) {
		const char *an = attr[i];
		if ( strcmp(an, "xmlns") == 0 || strncmp(an, "xmlns:", 6) == 0 ) continue;   // namespace declarations (no NS mode)
		string a = attribute_key(split_name(*st, an));
		st->atts[make_pair(nid, a)]++;
		if ( def.excluded(nm, a) ) continue;
		for ( size_t k = 0; k < def.entries.size(); k++ ) {
			const IndexEntry &x = def.entries[k];
			if ( !x.covers(nm, a) ) continue;
			Concrete &c = concrete_for(*st, k, a);
			if ( x.kind == IndexEntry::PRESENCE ) { c.carriers.push_back(e); continue; };
			string v(attr[i + 1]);
			if ( x.kind == IndexEntry::VALUE ) {
				if ( v.size() <= def.maxlen ) c.values[v].push_back(e);
				continue;
			};
			// token: each whitespace-separated token once per element
			vector<string> seen;
			size_t p = 0;
			while ( p < v.size() ) {
				while ( p < v.size() && isspace((unsigned char)v[p]) ) p++;
				size_t q = p;
				while ( q < v.size() && !isspace((unsigned char)v[q]) ) q++;
				if ( q > p ) {
					string t = v.substr(p, q - p);
					if ( t.size() <= def.maxlen && find(seen.begin(), seen.end(), t) == seen.end() ) { seen.push_back(t); c.values[t].push_back(e); };
				};
				p = q;
			};
		};
	};
	st->stack.push_back(e);
}

void XMLCALL on_end ( void *data, const XML_Char * ) {
	State *st = (State *)data;
	u64 at = (u64)XML_GetCurrentByteIndex(st->parser);
	u64 len = (u64)XML_GetCurrentByteCount(st->parser);
	u64 e = st->stack.back();
	st->stack.pop_back();
	// an empty-element tag (<x/>) has no end tag of its own: expat reports its end with no bytes
	st->end[e] = len > 0 ? at + len : st->start[e] + st->stag[e];
}

// ---- writing ----------------------------------------------------------------------------------------------------

struct Section { string name; unsigned width; u64 count; string data; };

unsigned width_for ( u64 maxval ) {
	if ( maxval < 0x100ULL ) return 1;
	if ( maxval < 0x10000ULL ) return 2;
	if ( maxval < 0x100000000ULL ) return 4;
	return 8;
}

void put ( string &out, u64 v, unsigned w ) { for ( unsigned b = 0; b < w; b++ ) out.push_back((char)( ( v >> ( 8 * b ) ) & 0xff )); }

Section column ( const string &name, const vector<u64> &vals ) {
	u64 mx = 0;
	for ( u64 v : vals ) if ( v > mx ) mx = v;
	Section s{name, width_for(mx), vals.size(), ""};
	s.data.reserve(vals.size() * s.width);
	for ( u64 v : vals ) put(s.data, v, s.width);
	return s;
}

Section bytes_section ( const string &name, const string &data ) { return Section{name, 1, data.size(), data}; }

void strings ( vector<Section> &secs, const string &name, const vector<string> &strs ) {
	string pool;
	vector<u64> off;
	for ( const string &s : strs ) { off.push_back(pool.size()); pool += s; };
	off.push_back(pool.size());
	secs.push_back(bytes_section(name + ".str", pool));
	secs.push_back(column(name + ".off", off));
}

// NAME.lst (the lists back to back) and NAME.ref (where each list starts)
void lists ( vector<Section> &secs, const string &name, const vector<const vector<u64> *> &groups ) {
	string all;
	vector<u64> ref;
	for ( auto g : groups ) { ref.push_back(all.size()); all += encode_list(*g); };
	secs.push_back(bytes_section(name + ".lst", all));
	secs.push_back(column(name + ".ref", ref));
}

vector<Section> build_sections ( State &st ) {
	vector<Section> secs;
	u64 n = st.start.size();

	vector<u64> order(st.names.size());
	for ( u64 i = 0; i < order.size(); i++ ) order[i] = i;
	sort(order.begin(), order.end(), [&]( u64 a, u64 b ) { return st.names[a] < st.names[b]; });
	vector<u64> remap(st.names.size());
	vector<string> sorted;
	for ( u64 i = 0; i < order.size(); i++ ) { remap[order[i]] = i; sorted.push_back(st.names[order[i]]); };

	// the element table
	vector<u64> len(n), size(n), dist(n), nm(n);
	vector<u64> last(n);   // index of the last descendant
	for ( u64 e = n; e-- > 0; ) {
		if ( last[e] == 0 ) last[e] = e;
		if ( st.parent[e] ) { u64 p = st.parent[e] - 1; if ( last[e] > last[p] ) last[p] = last[e]; };
	};
	for ( u64 e = 0; e < n; e++ ) {
		len[e] = st.end[e] - st.start[e];
		size[e] = last[e] - e;
		dist[e] = st.parent[e] ? e - ( st.parent[e] - 1 ) : 0;
		nm[e] = remap[st.name[e]];
	};
	secs.push_back(column("elm.start", st.start));
	secs.push_back(column("elm.len", len));
	secs.push_back(column("elm.stag", st.stag));
	secs.push_back(column("elm.size", size));
	secs.push_back(column("elm.dist", dist));
	secs.push_back(column("elm.name", nm));
	secs.push_back(column("elm.path", st.path));

	// names and their elements
	strings(secs, "name", sorted);
	vector<vector<u64>> byname(sorted.size());
	for ( u64 e = 0; e < n; e++ ) byname[nm[e]].push_back(e);
	vector<const vector<u64> *> groups;
	for ( auto &g : byname ) groups.push_back(&g);
	lists(secs, "name", groups);

	// the path summary
	vector<u64> pp, pn, pc;
	for ( auto &p : st.paths ) { pp.push_back(p.parent); pn.push_back(remap[p.name]); pc.push_back(p.count); };
	secs.push_back(column("path.parent", pp));
	secs.push_back(column("path.name", pn));
	secs.push_back(column("path.count", pc));

	// attribute counts per element name
	vector<string> attnames;
	for ( auto &a : st.atts ) attnames.push_back(a.first.second);
	sort(attnames.begin(), attnames.end());
	attnames.erase(unique(attnames.begin(), attnames.end()), attnames.end());
	strings(secs, "att", attnames);
	vector<vector<u64>> rows;
	for ( auto &a : st.atts ) rows.push_back({ remap[a.first.first], (u64)( lower_bound(attnames.begin(), attnames.end(), a.first.second) - attnames.begin() ), a.second });
	sort(rows.begin(), rows.end());
	vector<u64> tn, ta, tc;
	for ( auto &r : rows ) { tn.push_back(r[0]); ta.push_back(r[1]); tc.push_back(r[2]); };
	secs.push_back(column("att.name", tn));
	secs.push_back(column("att.att", ta));
	secs.push_back(column("att.count", tc));

	// namespaces: whether the document was read with namespace processing, and its declarations ("prefix=uri")
	secs.push_back(column("ns.aware", { st.nsmode ? 1ULL : 0ULL }));
	vector<string> decls;
	for ( auto &d : st.nsdecls ) decls.push_back(d.first);
	strings(secs, "ns", decls);

	// the declared indexes
	for ( size_t i = 0; i < st.idx.size(); i++ ) {
		Concrete &c = st.idx[i];
		string pre = "ix" + to_string(i);
		if ( c.entry.kind == IndexEntry::PRESENCE ) {
			lists(secs, pre, { &c.carriers });
			continue;
		};
		vector<string> vals;
		for ( auto &v : c.values ) vals.push_back(v.first);
		sort(vals.begin(), vals.end());
		strings(secs, pre, vals);
		vector<const vector<u64> *> g;
		for ( auto &v : vals ) g.push_back(&c.values[v]);
		lists(secs, pre, g);
	};
	return secs;
}

bool write_index ( ostream &out, const State &st, vector<Section> &secs, u64 size, u64 mtime ) {
	string def = st.def->text(), ixs;
	for ( auto &c : st.idx ) ixs += c.entry.line() + "\n";
	string head(MAGIC, 8);
	put(head, FORMAT_VERSION, 4);
	put(head, secs.size(), 4);
	put(head, size, 8);
	put(head, mtime, 8);
	put(head, st.start.size(), 8);
	put(head, def.size(), 4);
	put(head, ixs.size(), 4);
	head.resize(HEADER_SIZE, '\0');
	head += def;
	head += ixs;
	while ( head.size() % 8 ) head.push_back('\0');
	u64 offset = head.size() + secs.size() * TOC_ENTRY;
	string toc;
	for ( Section &s : secs ) {
		string nm = s.name; nm.resize(TOC_NAME, '\0');
		toc += nm;
		put(toc, s.width, 4);
		put(toc, 0, 4);
		put(toc, offset, 8);
		put(toc, s.count, 8);
		put(toc, 0, 8);
		offset += s.data.size();
		while ( offset % 8 ) offset++;
	};
	out << head << toc;
	for ( Section &s : secs ) {
		out << s.data;
		for ( u64 p = 0; p < ( 8 - s.data.size() % 8 ) % 8; p++ ) out.put('\0');
	};
	return (bool)out;
}

}

// One pass of expat over FILE into ST; false with ERR (and the expat error code in CODE)
static bool parse_file ( State &st, const string &file, string &err, int &code ) {
	FILE *fh = fopen(file.c_str(), "rb");
	if ( !fh ) { err = "cannot open " + file; code = -1; return false; };
	st.parser = st.nsmode ? XML_ParserCreateNS(NULL, NSSEP) : XML_ParserCreate(NULL);
	if ( st.nsmode ) { XML_SetReturnNSTriplet(st.parser, XML_TRUE); XML_SetStartNamespaceDeclHandler(st.parser, on_ns); };
	XML_SetUserData(st.parser, &st);
	XML_SetElementHandler(st.parser, on_start, on_end);
	XML_SetParamEntityParsing(st.parser, XML_PARAM_ENTITY_PARSING_NEVER);
	const int CHUNK = 1 << 20;
	bool ok = true;
	for (;;) {
		void *buf = XML_GetBuffer(st.parser, CHUNK);
		if ( !buf ) { err = "out of memory"; code = -1; ok = false; break; };
		size_t got = fread(buf, 1, CHUNK, fh);
		bool last = got < (size_t)CHUNK;
		if ( XML_ParseBuffer(st.parser, (int)got, last) == XML_STATUS_ERROR ) {
			code = (int)XML_GetErrorCode(st.parser);
			err = file + ":" + to_string(XML_GetCurrentLineNumber(st.parser)) + ":" + to_string(XML_GetCurrentColumnNumber(st.parser))
				+ ": " + XML_ErrorString(XML_GetErrorCode(st.parser));
			ok = false;
			break;
		};
		if ( last ) break;
	};
	fclose(fh);
	XML_ParserFree(st.parser);
	return ok;
}

int build_index ( const string &file, const string &outfile, const Definition &given, string &err ) {
	Definition def = given;
	def.always();
	struct stat sb1;
	if ( stat(file.c_str(), &sb1) != 0 ) { err = "cannot read " + file; return 2; };
	State st;
	st.def = &def;
	int code = 0;
	if ( !parse_file(st, file, err, code) ) {
		if ( code == -1 ) return 2;
		if ( code != XML_ERROR_UNBOUND_PREFIX ) return 1;
		// well-formed, but a prefix is used without a declaration: index it without namespace processing (local names,
		// as written), and mark it, so that namespace-aware queries are refused rather than answered wrongly
		st = State();
		st.def = &def;
		st.nsmode = false;
		err.clear();
		if ( !parse_file(st, file, err, code) ) return code == -1 ? 2 : 1;
	};

	struct stat sb2;
	if ( stat(file.c_str(), &sb2) != 0 || sb2.st_size != sb1.st_size || sb2.st_mtime != sb1.st_mtime ) { err = file + " changed while it was read"; return 1; };

	vector<Section> secs = build_sections(st);
	string tmp = outfile + ".tmp" + to_string(getpid());   // per process: two builds of one index (a save, a visitor) do not share it
	{
		ofstream of(tmp, ios::binary);
		if ( !write_index(of, st, secs, (u64)sb1.st_size, (u64)sb1.st_mtime) ) { err = "cannot write " + tmp; remove(tmp.c_str()); return 1; };
	}
	if ( rename(tmp.c_str(), outfile.c_str()) != 0 ) { err = "cannot write " + outfile; remove(tmp.c_str()); return 1; };
	return 0;
}

}
