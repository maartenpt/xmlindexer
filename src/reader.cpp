// xmlindexer — reading an index (see reader.hpp)
#include "reader.hpp"
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cstring>
#include <sstream>

using namespace std;

namespace xmlindexer {

Mapped::~Mapped () { if ( p ) munmap(p, n); }

bool Mapped::open ( const string &path, string &err ) {
	int fd = ::open(path.c_str(), O_RDONLY);
	if ( fd < 0 ) { err = "cannot open " + path; return false; };
	struct stat sb;
	if ( fstat(fd, &sb) != 0 ) { close(fd); err = "cannot read " + path; return false; };
	n = (u64)sb.st_size;
	if ( n == 0 ) { close(fd); return true; };
	void *m = mmap(nullptr, n, PROT_READ, MAP_SHARED, fd, 0);
	close(fd);
	if ( m == MAP_FAILED ) { n = 0; err = "cannot map " + path; return false; };
	p = (unsigned char *)m;
	return true;
}

long long Strings::find ( string_view s ) const {
	u64 lo = 0, hi = size();
	while ( lo < hi ) {
		u64 mid = ( lo + hi ) / 2;
		if ( (*this)[mid] < s ) lo = mid + 1; else hi = mid;
	};
	return ( lo < size() && (*this)[lo] == s ) ? (long long)lo : -1;
}

List ValueIndex::get ( string_view v ) const {
	long long i = vals.find(v);
	return i < 0 ? List() : lists[(u64)i];
}

bool Index::open ( const string &index, const string &file, string &err, bool justbuilt ) {
	if ( !idx.open(index, err) ) return false;
	const unsigned char *d = idx.data();
	u64 n = idx.size();
	if ( n < HEADER_SIZE || memcmp(d, MAGIC, 8) != 0 || rd_le(d + 8, 4) != FORMAT_VERSION ) { err = index + " is not an " + FORMAT + " index (rebuild it)"; return false; };
	u64 nsec = rd_le(d + 12, 4);
	file_size = rd_le(d + 16, 8);
	file_mtime = rd_le(d + 24, 8);
	u64 deflen = rd_le(d + 40, 4), ixlen = rd_le(d + 44, 4);
	u64 pos = HEADER_SIZE;
	if ( pos + deflen + ixlen > n ) { err = index + " is truncated"; return false; };
	definition = string((const char *)d + pos, deflen);
	string ixs((const char *)d + pos + deflen, ixlen);
	pos = ( pos + deflen + ixlen + 7 ) / 8 * 8;
	if ( pos + nsec * TOC_ENTRY > n ) { err = index + " is truncated"; return false; };

	struct stat sb;
	if ( stat(file.c_str(), &sb) != 0 ) { err = "cannot read " + file; return false; };
	if ( (u64)sb.st_size != file_size || (u64)sb.st_mtime != file_mtime ) { err = index + " is stale: " + file + " has changed"; return false; };
	// mtimes have one-second resolution: an index written in the same second as the file's last change may have missed a
	// same-size change made later in that second, so it is not trusted (the next build, a second later, is)
	struct stat ib;
	if ( !justbuilt && ( stat(index.c_str(), &ib) != 0 || (u64)ib.st_mtime <= file_mtime ) ) { err = index + " is stale: built in the second " + file + " last changed"; return false; };

	for ( u64 i = 0; i < nsec; i++ ) {
		const unsigned char *e = d + pos + i * TOC_ENTRY;
		string nm((const char *)e, strnlen((const char *)e, TOC_NAME));
		toc[nm] = (size_t)( pos + i * TOC_ENTRY );
		sections.push_back(SectionInfo{nm, (unsigned)rd_le(e + 32, 4), rd_le(e + 48, 8)});
	};
	if ( !column("elm.start", start, err) || !column("elm.len", len, err) || !column("elm.stag", stag, err)
		|| !column("elm.size", size, err) || !column("elm.dist", dist, err) || !column("elm.name", name, err) || !column("elm.path", path, err)
		|| !strings("name", names, err) || !lists("name", byname, err)
		|| !column("path.parent", path_parent, err) || !column("path.name", path_name, err) || !column("path.count", path_count, err)
		|| !strings("att", attnames, err) || !column("att.name", att_name, err) || !column("att.att", att_att, err)
		|| !column("att.count", att_count, err) ) return false;

	Column aware;
	Strings decls;
	if ( !column("ns.aware", aware, err) || !strings("ns", decls, err) ) return false;
	ns_aware = aware[0] != 0;
	for ( u64 i = 0; i < decls.size(); i++ ) {
		string d(decls[i]);
		size_t eq = d.find('=');
		ns.insert(make_pair(d.substr(0, eq), d.substr(eq + 1)));
	};

	istringstream in(ixs);
	string line;
	for ( u64 i = 0; getline(in, line); i++ ) {
		Definition tmp;
		if ( !tmp.add_line(line, err) || tmp.entries.size() != 1 ) { err = "index list: " + line; return false; };
		ValueIndex vi;
		vi.entry = tmp.entries[0];
		string pre = "ix" + to_string(i);
		if ( vi.entry.kind != IndexEntry::PRESENCE && !strings(pre, vi.vals, err) ) return false;
		if ( !lists(pre, vi.lists, err) ) return false;
		indexes.push_back(vi);
	};

	if ( !xml.open(file, err) ) return false;
	if ( xml.size() != file_size ) { err = file + " has changed"; return false; };
	return true;
}

bool Index::column ( const string &nm, Column &c, string &err ) {
	auto it = toc.find(nm);
	if ( it == toc.end() ) { err = "index has no section " + nm; return false; };
	const unsigned char *e = idx.data() + it->second;
	c.w = (unsigned)rd_le(e + 32, 4);
	u64 off = rd_le(e + 40, 8);
	c.n = rd_le(e + 48, 8);
	if ( off + c.n * c.w > idx.size() ) { err = "index section " + nm + " is truncated"; return false; };
	c.p = idx.data() + off;
	return true;
}

bool Index::strings ( const string &nm, Strings &s, string &err ) {
	Column pool;
	if ( !column(nm + ".str", pool, err) || !column(nm + ".off", s.off, err) ) return false;
	s.pool = (const char *)pool.p;
	return true;
}

bool Index::lists ( const string &nm, Lists &l, string &err ) {
	Column all;
	if ( !column(nm + ".lst", all, err) || !column(nm + ".ref", l.ref, err) ) return false;
	l.base = all.p;
	return true;
}

vector<u64> Index::ids_local ( string_view local ) const {
	vector<u64> res;
	for ( u64 g = 0; g < names.size(); g++ ) if ( local_of(names[g]) == local ) res.push_back(g);
	return res;
}

u64 Index::att_total ( long long nameid, string_view att ) const {
	long long aid = attnames.find(att);
	if ( aid < 0 || nameid < 0 ) return 0;
	for ( u64 i = 0; i < att_name.size(); i++ ) if ( (long long)att_name[i] == nameid && (long long)att_att[i] == aid ) return att_count[i];
	return 0;
}

bool Index::complete ( const ValueIndex *vi ) const {
	if ( vi->complete_ >= 0 ) return vi->complete_;
	u64 indexed = 0, carried = 0;
	for ( u64 i = 0; i < vi->vals.size(); i++ ) indexed += vi->lists[i].count();
	long long aid = attnames.find(vi->entry.att);
	if ( aid >= 0 ) for ( u64 i = 0; i < att_name.size(); i++ ) {
		if ( (long long)att_att[i] != aid ) continue;
		if ( vi->entry.elm == "*" || local_of(names[att_name[i]]) == vi->entry.elm ) carried += att_count[i];
	};
	vi->complete_ = vi->entry.kind == IndexEntry::VALUE && indexed == carried;
	return vi->complete_;
}

const vector<char> &Index::holders ( const ValueIndex *vi ) const {
	if ( vi->holders_.empty() ) {
		vi->holders_.assign(elements() + 1, 0);   // one more: never empty once built
		vector<u64> members;
		for ( u64 i = 0; i < vi->vals.size(); i++ ) {
			members.clear();
			vi->lists[i].all(members);
			for ( u64 m : members ) if ( m < elements() ) vi->holders_[m] = 1;
		};
	};
	return vi->holders_;
}

const ValueIndex *Index::index_for ( IndexEntry::Kind kind, const string &nm, const string &att ) const {
	// a specific element pattern first (tok@lemma before *@lemma): its list holds only that element
	const ValueIndex *any = nullptr;
	for ( const ValueIndex &v : indexes ) {
		if ( v.entry.kind != kind || v.entry.att != att ) continue;
		if ( v.entry.elm == nm ) return &v;
		if ( v.entry.elm == "*" ) any = &v;
	};
	return any;
}

u64 Index::at ( u64 startbyte ) const {
	u64 lo = 0, hi = start.size();
	while ( lo < hi ) { u64 mid = ( lo + hi ) / 2; if ( start[mid] < startbyte ) lo = mid + 1; else hi = mid; };
	return ( lo < start.size() && start[lo] == startbyte ) ? lo : NONE;
}

}
