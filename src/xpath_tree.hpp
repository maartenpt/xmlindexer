// xmlindexer — the full XPath tree: every kind of node, and every axis over all of them
//
// The evaluator's fast paths work on elements (numbers) and text nodes alone. This is the general case, used where
// other nodes count: comment(), processing-instruction(), node() steps that give text or comments, the namespace axis,
// the sibling/following/preceding axes from or to non-elements, and node-sets that mix kinds.
//
// Document order is byte order: an element at its start, a text node, comment or PI at its first byte; the document
// node first; an element's namespace nodes, then its attributes, right after it (before its content).
// Leaves come from TextReader (the gaps between elements). The following and preceding axes read a window of
// elements around the context node that grows until it holds enough nodes, so following::node()[1] reads little.
#pragma once
#include "xpath.hpp"
#include "xpath_text.hpp"
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace xmlindexer {

struct GNode {
	enum Kind : unsigned char { DOCUMENT, ELEMENT, NAMESPACE, ATTRIBUTE, TEXT, COMMENT, PI } kind = DOCUMENT;
	u64 e = 0;                 // ELEMENT: the element; NAMESPACE, ATTRIBUTE: its element; leaves: the parent (NONE: document)
	u64 start = 0, end = 0;    // leaves: their bytes
	unsigned k = 0;            // NAMESPACE, ATTRIBUTE: its place among the element's
	std::string name, value;   // NAMESPACE: prefix and uri; ATTRIBUTE: name and value; PI: target and data; COMMENT: its text
	bool leaf () const { return kind == TEXT || kind == COMMENT || kind == PI; }
};

class Tree {
public:
	typedef std::function<bool ( const GNode & )> Test;
	Tree ( const Index &ix, TextReader &tr ) : ix(ix), tr(tr) {}
	std::string err;

	GNode document () const { return GNode(); }
	GNode element ( u64 e ) const { GNode g; g.kind = GNode::ELEMENT; g.e = e; return g; }
	static GNode leaf ( const Leaf &l );

	// the place in document order (sort key)
	std::pair<u64, u64> key ( const GNode &n ) const;
	bool before ( const GNode &a, const GNode &b ) const { return key(a) < key(b); }
	bool same ( const GNode &a, const GNode &b ) const { return key(a) == key(b); }
	void sort_unique ( std::vector<GNode> &v ) const;

	// the nodes on axis A from N that TEST accepts, in axis order (reverse for ancestor, preceding, preceding-sibling);
	// LIMIT: at most so many (0: all)
	bool axis ( const GNode &n, Axis a, const Test &test, std::vector<GNode> &out, u64 limit = 0 );

	// the full child list of the document or an element
	bool children ( const GNode &n, std::vector<GNode> &out );
	// the parent (the document node has none: false)
	bool parent ( const GNode &n, GNode &out ) const;

private:
	const Index &ix;
	TextReader &tr;
	bool outer = false;
	std::vector<Leaf> prolog, epilog;
	struct Kids { bool ok = false; u64 of = 0, used = 0; std::vector<GNode> list; };   // of: whose (NONE: the document's)
	Kids kids[8];                                 // the last full child lists asked (siblings ask them again and again)
	u64 clock = 0;
	// the namespaces in scope: per element an entry in SCOPES (0: not known yet); an element that declares none
	// shares its parent's
	std::vector<unsigned> sid;
	std::vector<std::vector<std::pair<std::string, std::string>>> scopes;

	const std::vector<GNode> *child_list ( const GNode &n );
	bool document_leaves ();
	bool leaves ( u64 e, std::vector<GNode> &out, const Test *test = nullptr );
	bool namespaces ( u64 e, std::vector<GNode> &out );
	const std::vector<std::pair<std::string, std::string>> *scope ( u64 e );
	bool attributes ( u64 e, std::vector<GNode> &out );
	bool descendants ( const GNode &n, bool self, const Test &test, std::vector<GNode> &out );
	bool following ( const GNode &n, const Test &test, std::vector<GNode> &out, u64 limit );
	bool preceding ( const GNode &n, const Test &test, std::vector<GNode> &out, u64 limit );
	u64 first_from ( u64 byte ) const;   // the first element that starts at or after BYTE (elements(): none)
	void containers ( const GNode &n, std::vector<u64> &out ) const;   // the elements whose content holds N's place
};

}
