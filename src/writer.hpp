// xmlindexer — writing an index
#pragma once
#include "definition.hpp"
#include <string>

namespace xmlindexer {

// Index FILE into OUTFILE (written to OUTFILE.tmp first, then renamed), with the indexes DEF declares.
// Returns 0, or 1 (FILE not well-formed, changed while read, not writable) / 2 (FILE not readable) with ERR set.
int build_index ( const std::string &file, const std::string &outfile, const Definition &def, std::string &err );

}
