// Copyright 2026 Crescent Authors. MIT License.
// A small JSON parser that also accepts the two things people expect of a hand-edited config file (JSON with comments, "JSONC", as VS Code reads it): `//` and
// `/* */` comments and a comma after the last item of a list or object. It reads text into the same config::Value the TOML parser makes, so the loader's merge,
// status and warning code serve both formats (issue #279, PR 5b: commands.jsonc). It is only a reader; commands_edit.h changes one entry of commands.jsonc. Settings never changes a
// .jsonc file.
//
// What it accepts, exactly:
//   * RFC 8259 JSON (objects, arrays, strings with every escape and \uXXXX surrogate pairs, numbers, true, false, null);
//   * `// ...` up to the end of the line and `/* ... */` anywhere white space may be;
//   * one comma after the last item of an array or object;
//   * a UTF-8 byte order mark at the very start;
//   * an empty file, or one holding only white space and comments, which is an empty object (so a blank file a person just created is fine).
// What it refuses, with the line and column of the problem (1-based, in characters; a line ends at LF, CRLF or a lone CR): text that is not valid UTF-8, a comment
// or a string that is never closed, a raw control character in a string, a lone surrogate, a number with a leading zero, a duplicate key in one object,
// nesting deeper than ParseOptions::max_depth, more than ParseOptions::max_values values, anything after the closing brace, and a file whose top level is not an object
// (with ParseOptions::json_array_root on, an object or one [ ] list: a program's answer may be either, live_folders_map.h).
//
// Mapping to Value: an object is a table (keys in the order written), an array is an array, a string is a string, a number without a fraction or exponent that fits in
// 64 bits is an integer and any other number is a float (one too large for a double is refused), true and false are booleans. `null` has no Value: an object member
// whose value is null is left out as if it were not written ("title": null is the same as no title), and a null list item stays in the list as Value::MakeNull(), for
// the code that reads the list to refuse that one item (the file's other items still count).
//
// ParseOptions::json_strict is for what a program prints rather than what a person writes: no comment, no comma after the last item, no empty text, and a null object
// member is kept as Value::MakeNull() instead of being left out.
//
// Pure, C++20, standard library only, no exceptions, no file I/O, no locale-dependent calls (numbers go through the same locale-free conversion as TOML's).
#pragma once

#include <string_view>

#include "native/core/config/toml.h"

namespace crescent::config {

// ParseOptions::max_bytes (default 1 MiB), max_depth (default 64) and max_values (default 100,000) apply as for TOML. A top-level `{` or `[` is depth 1. With
// json_array_root, a top-level list is read as a list and `value` is that array; an empty text or only comments is still an empty object.
ParseResult ParseJsonc(std::string_view text, const ParseOptions& options = ParseOptions());

}  // namespace crescent::config
