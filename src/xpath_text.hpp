// xmlindexer — the text of elements, read from the file's bytes: XPath's text nodes and string values, and the
// other nodes between elements (comments, processing instructions)
//
// The index holds elements only. An element's text children lie in the gaps between its indexed children (after its
// start tag, between two children, before its end tag). Each gap is read with expat. A gap with no markup and no
// references (no '<', '&' or carriage return) is its own value, so expat is not needed for it. As in XPath:
// - a text node is a maximal run of character data, CDATA sections and references; a comment or processing
//   instruction ends it, and it has at least one character;
// - the string value of an element is all the text inside it, in document order, without comments and PIs.
// Entities declared in a DTD are not known here: text that uses one is an error, not a guess.
#pragma once
#include "reader.hpp"
#include <string>
#include <vector>

namespace xmlindexer {

struct TextNode {
	u64 start, end;   // its bytes in the file, [start, end)
	u64 parent;       // its element
	bool operator< ( const TextNode &o ) const { return start < o.start; }
	bool operator== ( const TextNode &o ) const { return start == o.start; }
};

// A node in the gaps between elements: text, a comment or a processing instruction
struct Leaf {
	enum Kind : unsigned char { TEXT, COMMENT, PI } kind = TEXT;
	u64 start = 0, end = 0;   // its bytes in the file
	u64 parent = 0;           // its element, or Index::NONE: the document (comments and PIs before or after the root)
	std::string target;       // PI: the target
	std::string data;         // comment: its text; PI: its data (text nodes: read with TextReader::value)
};

class TextReader {
public:
	explicit TextReader ( const Index &ix ) : ix(ix) {}
	// the text children of element E, in document order, appended to OUT
	bool children ( u64 e, std::vector<TextNode> &out, std::string &err );
	// the value of text node T
	bool value ( const TextNode &t, std::string &out, std::string &err );
	// the string value of element E
	bool element ( u64 e, std::string &out, std::string &err );
	// all the leaf children of element E (text, comments, PIs), in document order, appended to OUT
	bool leaves ( u64 e, std::vector<Leaf> &out, std::string &err );
	// the comments and PIs before the root element (not the XML declaration, nothing in the DOCTYPE) and after it
	bool document_leaves ( std::vector<Leaf> &before, std::vector<Leaf> &after, std::string &err );
	// how many gaps needed expat (for --explain)
	u64 parsed = 0;
private:
	const Index &ix;
	u64 content_end ( u64 e ) const;
	bool gap ( u64 from, u64 to, u64 parent, std::vector<TextNode> &out, std::vector<Leaf> *all, std::string &err );
};

}
