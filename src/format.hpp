// xmlindexer — the index format "xmlindexer/3" (wiki/Index-Format.md), shared by writer and reader
#pragma once
#include <cstdint>

namespace xmlindexer {

typedef uint64_t u64;

static const char *const VERSION = "0.3.0";
static const char *const FORMAT = "xmlindexer/3";
static const char MAGIC[8] = { 'X', 'M', 'L', 'I', 'D', 'X', '0', '3' };
static const unsigned FORMAT_VERSION = 3;

// Header: magic[8], version u32, section count u32, file size u64, file mtime u64, element count u64, definition
// length u32, index list length u32, reserved up to 64 bytes. Then the definition text and the index list (one line
// per index section ixN, in order), padded to a multiple of 8. Then the table of contents: per section TOC_ENTRY bytes (name[32], width u32, reserved u32, offset u64, count u64,
// reserved u64). Each section starts at a multiple of 8; all numbers are little-endian.
static const unsigned HEADER_SIZE = 64;
static const unsigned TOC_ENTRY = 64;
static const unsigned TOC_NAME = 32;

}
