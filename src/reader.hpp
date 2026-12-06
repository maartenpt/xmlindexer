// xmlindexer — reading an index (format 3): the index file and the XML file are mmapped, and each question reads
// only the columns and lists it needs
#pragma once
#include "definition.hpp"
#include "format.hpp"
#include "lists.hpp"
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace xmlindexer {

// A read-only memory map of a whole file
class Mapped {
public:
	Mapped () = default;
	Mapped ( const Mapped & ) = delete;
	Mapped &operator= ( const Mapped & ) = delete;
	~Mapped ();
	bool open ( const std::string &path, std::string &err );
	const unsigned char *data () const { return p; }
	u64 size () const { return n; }
private:
	unsigned char *p = nullptr;
	u64 n = 0;
};

// A column of fixed-width little-endian numbers
struct Column {
	const unsigned char *p = nullptr;
	unsigned w = 0;
	u64 n = 0;
	u64 operator[] ( u64 i ) const { return rd_le(p + i * w, w); }
	u64 size () const { return n; }
};

// A sorted string table: strings back to back plus count + 1 offsets
struct Strings {
	const char *pool = nullptr;
	Column off;
	u64 size () const { return off.n ? off.n - 1 : 0; }
	std::string_view operator[] ( u64 i ) const { return std::string_view(pool + off[i], off[i + 1] - off[i]); }
	long long find ( std::string_view s ) const;   // index of S, or -1
};

// Lists back to back (.lst) with where each starts (.ref)
struct Lists {
	const unsigned char *base = nullptr;
	Column ref;
	List operator[] ( u64 g ) const { return List(base + ref[g]); }
	u64 size () const { return ref.size(); }
};

// One declared index as written
struct ValueIndex {
	IndexEntry entry;
	Strings vals;     // value and token indexes
	Lists lists;      // per value; a presence index has one list
	// the elements with value V (value/token), or the carriers (presence); an empty list when there are none
	List get ( std::string_view v ) const;
	List carriers () const { return lists[0]; }
	// value index: per element, whether it has a value in this index; built once from the lists (see Index::holders)
	mutable std::vector<char> holders_;
	mutable int complete_ = -1;    // -1: not known yet
};

class Index {
public:
	static const u64 NONE = ~0ULL;

	// Open INDEX for FILE; false (and ERR) when it cannot be read, is not this format, or is stale for FILE
	bool open ( const std::string &index, const std::string &file, std::string &err, bool justbuilt = false );   // JUSTBUILT: built by this process, current by construction

	u64 elements () const { return start.size(); }
	u64 file_size = 0, file_mtime = 0;
	std::string definition;                  // as declared (text)
	std::vector<ValueIndex> indexes;         // as written, in order

	// the element table, in document order: element e's descendants are e+1 .. e+size[e]
	Column start, len, stag, size, dist, name, path;
	Strings names;
	Lists byname;
	Column path_parent, path_name, path_count;   // path summary: parent node + 1 (0 = top), name, count
	Strings attnames;
	Column att_name, att_att, att_count;
	bool ns_aware = true;                         // read with namespace processing (false: a prefix was undeclared)
	std::multimap<std::string, std::string> ns;   // the document's declarations: prefix → uri ("" = default)

	// the local part of a stored element name ({uri}local or local)
	static std::string_view local_of ( std::string_view n ) { size_t c = n.rfind('}'); return c == std::string_view::npos ? n : n.substr(c + 1); }
	// the namespace of a stored element name ("" = none)
	static std::string_view uri_of ( std::string_view n ) { size_t c = n.rfind('}'); return c == std::string_view::npos || n.empty() || n[0] != '{' ? std::string_view() : n.substr(1, c - 1); }
	// the ids of all element names with local part LOCAL
	std::vector<u64> ids_local ( std::string_view local ) const;

	long long name_id ( std::string_view nm ) const { return names.find(nm); }
	u64 parent_of ( u64 e ) const { u64 d = dist[e]; return d ? e - d : NONE; }
	u64 end_of ( u64 e ) const { return start[e] + len[e]; }
	// how many elements NAME carry attribute ATT
	u64 att_total ( long long nameid, std::string_view att ) const;
	// the declared index of KIND that covers element NAME and attribute ATT, or null
	const ValueIndex *index_for ( IndexEntry::Kind kind, const std::string &name, const std::string &att ) const;
	// the element that starts at byte START, or NONE
	u64 at ( u64 startbyte ) const;
	// whether value index VI holds the value of every element it covers (none longer than maxlen, none excluded): its
	// lists together are as long as the attribute's count on the elements it covers
	bool complete ( const ValueIndex *vi ) const;
	// for a complete value index: per element, whether it carries the attribute (so [@a] needs no start tags)
	const std::vector<char> &holders ( const ValueIndex *vi ) const;

	std::string_view bytes ( u64 from, u64 to ) const { return std::string_view((const char *)xml.data() + from, to - from); }
	std::string_view element ( u64 e ) const { return bytes(start[e], end_of(e)); }
	std::string_view starttag ( u64 e ) const { return bytes(start[e], start[e] + stag[e]); }

	struct SectionInfo { std::string name; unsigned width; u64 count; };
	std::vector<SectionInfo> sections;
	u64 index_size () const { return idx.size(); }

private:
	Mapped idx, xml;
	std::map<std::string, size_t> toc;
	bool column ( const std::string &nm, Column &c, std::string &err );
	bool strings ( const std::string &nm, Strings &s, std::string &err );
	bool lists ( const std::string &nm, Lists &l, std::string &err );
};

}
