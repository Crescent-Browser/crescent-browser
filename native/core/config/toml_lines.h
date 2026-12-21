// Copyright 2026 Crescent Authors. MIT License.
// Where things are in a TOML text, for the words of a warning, and how to name a key in one. The parser (toml.h) keeps no place for a value, so this reads the lines of
// a text that already parsed and finds each [table], [[array]] and key. It is a best effort for a message and decides nothing: a reader never takes a value from it.
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace crescent::config {

struct TomlKeyPlace {
  std::string key;  // as written, with its quotes taken off
  size_t line = 0;  // 1-based
  size_t column = 0;  // 1-based, in bytes
};

struct TomlTablePlace {
  std::string name;  // the header's name with spaces and quotes taken off ("open.weekend"); empty for the top
  bool array = false;  // [[name]]
  size_t line = 0;     // 0 for the top
  size_t column = 0;
  std::vector<TomlKeyPlace> keys;  // the keys written directly under the header, in order
  const TomlKeyPlace* Find(std::string_view key) const;
};

// The top of the text first (name empty), then every header in the order written.
std::vector<TomlTablePlace> ScanTomlLines(std::string_view text);

// The i-th (0-based) `[[name]]` in the scan, or the one `[name]` when `array` is false; null when there is none.
const TomlTablePlace* FindTomlTable(const std::vector<TomlTablePlace>& tables, std::string_view name, bool array, size_t index = 0);

// How many `[[name]]` (or `[name]`) the scan found. A caller that has parsed the text too compares this with what it parsed: when they differ the scan is not to be trusted for
// a place (an escaped name, say, which the scan does not decode), and a place is left out.
size_t CountTomlTables(const std::vector<TomlTablePlace>& tables, std::string_view name, bool array);
// Whether the keys the scan found under `table` are exactly `keys`, the keys the parser found in the same table.
bool TomlKeysAgree(const TomlTablePlace& table, const std::vector<std::string>& keys);

// " (line 4, column 1)" for a place, or nothing when the line is 0.
std::string PlaceText(size_t line, size_t column);

// A key as a message may show it. A message never shows a value, and a key that is not a plain word can hold anything (a whole address with a token in it), so only a plain
// key is shown: 1 to 32 of A-Z, a-z, 0-9, "_" and "-", as a bare key is. Any other is "a key that is not a plain word".
bool IsPlainKey(std::string_view key);
std::string KeyForMessage(std::string_view key);  // "\"tz\"", or "a key that is not a plain word"

}  // namespace crescent::config
