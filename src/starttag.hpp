// xmlindexer — reading the attributes of one start tag, with expat (no pattern matching on markup)
#pragma once
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace xmlindexer {

struct StartTag {
	std::string qname;
	std::vector<std::pair<std::string, std::string>> atts;   // as written, values decoded; no namespace declarations
	std::vector<std::pair<std::string, std::string>> nsdecls;   // the namespace declarations: prefix ("" = default), uri
};

// Parse TAG ("<x a='b'>" or "<x a='b'/>"), exactly as cut from the file; false (and ERR) when expat refuses it
bool parse_starttag ( std::string_view tag, StartTag &out, std::string &err );

}
