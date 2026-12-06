// xmlindexer — compressed lists of ascending numbers (element numbers)
//
//   list  := count:LEB128 [ skip table ] blocks
//   skip  := only when count > BLOCK: per block 16 bytes, its first value (u64) and the byte offset of the block
//            from the start of the blocks (u64)
//   block := up to BLOCK values: the first absolute, the rest as differences to the previous one, all LEB128
//
// The count comes first, so a planner reads a list's length without decoding it; the skip table lets a reader jump
// to the block that holds a value (binary search), so finding the members inside a range costs one block.
#pragma once
#include "format.hpp"
#include <string>
#include <vector>

namespace xmlindexer {

static const u64 BLOCK = 128;

inline void leb ( std::string &out, u64 v ) {
	while ( v >= 0x80 ) { out.push_back((char)( ( v & 0x7f ) | 0x80 )); v >>= 7; };
	out.push_back((char)v);
}

inline u64 unleb ( const unsigned char *&p ) {
	u64 v = 0;
	unsigned shift = 0;
	for (;;) {
		unsigned char b = *p++;
		v |= (u64)( b & 0x7f ) << shift;
		if ( !( b & 0x80 ) ) return v;
		shift += 7;
	};
}

inline u64 rd_le ( const unsigned char *p, unsigned w ) {
	u64 v = 0;
	for ( unsigned b = 0; b < w; b++ ) v |= (u64)p[b] << ( 8 * b );
	return v;
}

// Encode the ascending VALS as one list
inline std::string encode_list ( const std::vector<u64> &vals ) {
	std::string head, blocks;
	leb(head, vals.size());
	std::string skip;
	for ( u64 i = 0; i < vals.size(); i++ ) {
		if ( i % BLOCK == 0 ) {
			for ( unsigned b = 0; b < 8; b++ ) skip.push_back((char)( ( vals[i] >> ( 8 * b ) ) & 0xff ));
			u64 off = blocks.size();
			for ( unsigned b = 0; b < 8; b++ ) skip.push_back((char)( ( off >> ( 8 * b ) ) & 0xff ));
			leb(blocks, vals[i]);
		} else leb(blocks, vals[i] - vals[i - 1]);
	};
	if ( vals.size() > BLOCK ) head += skip;
	return head + blocks;
}

// A list in memory (mmapped): its count, and decoding all of it or the members within a range
class List {
public:
	List () = default;
	explicit List ( const unsigned char *p ) {
		const unsigned char *q = p;
		n = unleb(q);
		nblocks = ( n + BLOCK - 1 ) / BLOCK;
		if ( n > BLOCK ) { skip = q; q += nblocks * 16; } else skip = nullptr;
		data = q;
	}
	u64 count () const { return n; }

	// all members, ascending
	void all ( std::vector<u64> &out ) const { decode_from(0, data, ~0ULL, out); }

	// the members in [LO, HI], ascending
	void range ( u64 lo, u64 hi, std::vector<u64> &out ) const {
		if ( !n || lo > hi ) return;
		u64 b = block_for(lo);
		decode_from(b, data + block_off(b), hi, out, lo);
	}

	// whether V is a member
	bool contains ( u64 v ) const {
		std::vector<u64> tmp;
		range(v, v, tmp);
		return !tmp.empty();
	}

private:
	u64 n = 0, nblocks = 0;
	const unsigned char *skip = nullptr, *data = nullptr;

	u64 block_first ( u64 b ) const { return rd_le(skip + b * 16, 8); }
	u64 block_off ( u64 b ) const { return skip ? rd_le(skip + b * 16 + 8, 8) : 0; }
	// the last block whose first value is <= V (0 when V is before everything)
	u64 block_for ( u64 v ) const {
		if ( !skip ) return 0;
		u64 lo = 0, hi = nblocks;
		while ( hi - lo > 1 ) { u64 mid = ( lo + hi ) / 2; if ( block_first(mid) <= v ) lo = mid; else hi = mid; };
		return lo;
	}
	void decode_from ( u64 b, const unsigned char *p, u64 hi, std::vector<u64> &out, u64 lo = 0 ) const {
		u64 i = b * BLOCK, prev = 0;
		for ( ; i < n; i++ ) {
			u64 d = unleb(p);
			u64 v = ( i % BLOCK == 0 ) ? d : prev + d;
			prev = v;
			if ( v > hi ) return;
			if ( v >= lo ) out.push_back(v);
		};
	}
};

}
