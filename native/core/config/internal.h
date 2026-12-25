// Copyright 2026 Crescent Authors. MIT License.
// What the parser, the serializer and the editor share. Not part of the public API.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/toml.h"

namespace crescent::config::internal {

// A [table] or [[array of tables]] header line.
struct HeaderInfo {
  Path path;                // absolute
  bool array_of_tables = false;
  bool in_array = false;    // the header's path passes through (or is) an array of tables
  size_t begin = 0;         // start of the line
  size_t end = 0;           // after the line's newline (or end of text)
};

// A key written directly in the inline table that is a line's value: all = { "Mod+T" = ... }.
struct InlineKeyInfo {
  std::string name;  // the first part of a dotted key
  size_t begin = 0;  // where the key starts
};

// A key/value line at the top level of a section (of the keys inside inline tables, only InlineKeyInfo is kept; they belong to their inline table's value).
struct KeyValInfo {
  Path key;                 // the dotted key's own parts. The absolute path is the section's path (Layout::headers[header], or the root) followed by
                            // these; it is never stored whole, because a long header over many keys would cost header length x key count.
  int header = -1;          // index into Layout::headers; -1 = before the first header
  size_t line_begin = 0;    // start of the line the key is on
  size_t line_end = 0;      // after the newline that ends the value's last line (and its trailing comment), or end of text
  size_t value_begin = 0;   // first byte of the value
  size_t value_end = 0;     // one past the value's last byte
  bool inline_table = false;
  std::vector<InlineKeyInfo> inline_keys;  // of an inline table, in the order they are written
};

struct Layout {
  std::vector<HeaderInfo> headers;
  std::vector<KeyValInfo> keyvals;
};

// The reason of an edit that a parser's error stopped (editor.cc).
EditReason ReasonOf(const Error& error);

// Every text that was given to one of the two parsers since the program started, for tests that bound how often something reads the same file again.
struct ParseWork {
  size_t texts = 0;
  size_t bytes = 0;
};
ParseWork ParseWorkSoFar();
void CountParse(size_t bytes);

// Parses `text` and, when `layout` is not null, records where everything is.
ParseResult ParseWithLayout(std::string_view text, const ParseOptions& options, Layout* layout);

// Where the parts of one JSONC object or list are.
struct JsoncPart {
  size_t begin = 0;        // the first byte of an object's key, or of a list's item
  size_t end = 0;          // one past its value
  size_t comma = std::string_view::npos;  // the comma behind it, when there is one
};
struct JsoncContainer {
  size_t open = std::string_view::npos;  // its bracket; npos: it is not there
  size_t close = 0;                      // its closing bracket
  std::vector<JsoncPart> parts;
};
// The top-level object, and the list that is the value of its key `list_key`.
struct JsoncLayout {
  std::string_view list_key;  // set by the caller
  bool has_list_key = false;  // the key is written, whatever its value (null too)
  size_t list_null = std::string_view::npos;  // where its value begins, when that is null
  JsoncContainer root;
  JsoncContainer list;
};
// ParseJsonc, and when `layout` is not null, records where everything is.
ParseResult ParseJsoncWithLayout(std::string_view text, const ParseOptions& options, JsoncLayout* layout);

// One UTF-8 sequence at `pos` (links_map.cc): its code point and length, or length 1 with the byte's own value (flagged invalid) for a byte that does not start a valid
// sequence. `pos` is inside `text`.
struct Decoded {
  uint32_t code = 0;
  size_t length = 1;
  bool valid = false;
};
Decoded DecodeAt(std::string_view text, size_t pos);

// Strict UTF-8 (no overlongs, no surrogates, nothing above U+10FFFF). On failure *bad_offset is the first bad byte.
bool ValidUtf8(std::string_view s, size_t* bad_offset = nullptr);
void AppendUtf8(std::string* out, uint32_t cp);

// Date-time grammar: the longest date-time starting at `pos`. Returns false and sets *message when there is none or it is invalid. On success *end is one past it.
bool MatchDateTime(std::string_view s, size_t pos, size_t* end, DateTimeKind* kind, const char** message);

// Decimal text (digits, optional fraction, optional exponent; no sign, no underscores) to the nearest double, independent of the locale. Returns false on
// overflow (the value would be infinite). Underflow gives zero or a subnormal.
bool DecimalToDouble(std::string_view int_digits, std::string_view frac_digits, bool exp_negative, std::string_view exp_digits, double* out);
// The shortest decimal text that parses back to `v` through DecimalToDouble. Finite values only; the text is a valid TOML float.
std::string FormatFloat(double v);

// Same-shape dumping of a double's text for TOML ("inf", "-inf", "nan", "-nan" included).
std::string FloatToml(double v);

bool IsBareKeyChar(unsigned char c);

}  // namespace crescent::config::internal
