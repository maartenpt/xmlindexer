// xmlindexer — XPath 1.0's values: conversions between strings and numbers, and the core string and number functions.
// Strings are UTF-8; the functions count characters (code points), as XPath does, not bytes.
#pragma once
#include <string>

namespace xmlindexer {

// number(string): optional white space, optional '-', digits with an optional '.'; anything else is NaN
double xpath_number ( const std::string &s );
// string(number): NaN, Infinity, -Infinity, integers without a decimal point, no exponents
std::string xpath_numstr ( double d );

size_t xf_length ( const std::string &s );                                   // string-length()
std::string xf_normalize ( const std::string &s );                           // normalize-space()
std::string xf_substring ( const std::string &s, double start, bool haslen, double len );   // substring()
std::string xf_before ( const std::string &s, const std::string &t );        // substring-before()
std::string xf_after ( const std::string &s, const std::string &t );         // substring-after()
std::string xf_translate ( const std::string &s, const std::string &from, const std::string &to );   // translate()
double xf_round ( double d );                                                // round()

}
