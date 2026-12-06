// xmlindexer — the token sequence of a document, as a corpus encoder counts it, and contexts on it
//
// TEITOK's encoder (tt-cwb-encode, toktype "mtd") counts corpus positions like this: every <tok> in document order;
// a <tok> inside an <mtok> gives way to the <mtok> (once); a <tok> with <dtok> children gives one position per
// <dtok>. This builds the same sequence from the index, so that a position (or a range) can be turned into the exact
// bytes of the file, as tt-cwb-xidx does from xidx.rng, but from offsets that cannot be stale.
#pragma once
#include "reader.hpp"
#include <string>
#include <vector>

namespace xmlindexer {

struct TokenModel {
	std::string tok = "tok", dtok = "dtok", mtok = "mtok";
	std::string type = "mtd";          // as the encoder's toktype: m (use mtok), d (use dtok), t
};

// The elements that are the corpus positions of the document, in order
bool token_sequence ( const Index &ix, const TokenModel &m, std::vector<u64> &out, std::string &err );

// The bytes for positions FROM..TO (inclusive), as tt-cwb-xidx gives them: from the first token's start to the last
// token's end; CONTEXT widens by that many positions (clipped to the document); EXPAND (an element name) takes the
// enclosing element of that name around the first and the last position instead
bool token_context ( const Index &ix, const std::vector<u64> &seq, u64 from, u64 to, u64 context, const std::string &expand, std::string &out, std::string &err );

}
