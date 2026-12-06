// xmlindexer — rendering elements as well-formed fragments, including the parts of a document that are not one
// element: the slice a milestone opens (pb, lb, cb, milestone, an empty s …) and a standoff span (TEITOK's
// <s sameAs="#w-3 … #w-7"/>)
#pragma once
#include "reader.hpp"
#include <string>

namespace xmlindexer {

struct RenderOptions {
	std::string span_att = "sameAs";   // an empty element with this attribute renders the span it lists ("" = off)
	bool slices = true;                // an empty element without it renders up to the next one of its kind
	std::string part;                  // attribute that marks split elements (TEI: part = I, M, F); "" = none
	std::string container = "text";    // a slice without a next milestone runs to the end of this ancestor (else the root)
	std::string tokens;                // when set (TEITOK: tok), a slice ends after the last element of this name in it,
	                                   // as TEITOK's encoder does: no trailing material, no running into the next div
};

// The fragment for element E; false (and ERR) when it cannot be made (a span id that is not in the document, ids
// not indexed, …)
bool render_element ( const Index &ix, u64 e, const RenderOptions &opt, std::string &out, std::string &err );

}
