// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/toml_lines.h"

#include <string>

namespace crescent::config {

const TomlKeyPlace* TomlTablePlace::Find(std::string_view key) const {
  for (const TomlKeyPlace& place : keys) {
    if (place.key == key) return &place;
  }
  return nullptr;
}

namespace {

// What carries over from a line to the next: the inside of a multi-line string, and the brackets of a list or inline table that is not closed yet.
struct ScanState {
  char multiline = 0;  // '"' or '\'' while inside """ or '''
  int depth = 0;
};

// Reads the rest of a line from `pos` as a value would be written, and updates the state. A string is skipped whole; a "#" outside a string ends the line.
void ScanValue(std::string_view line, size_t pos, ScanState* state) {
  while (pos < line.size()) {
    if (state->multiline != 0) {
      // In a multi-line basic string a backslash takes the next character with it, so an escaped quote does not end the string.
      const char quote = state->multiline;
      while (pos < line.size()) {
        if (quote == '"' && line[pos] == '\\') {
          pos += 2;
        } else if (line.substr(pos, 3) == std::string(3, quote)) {
          break;
        } else {
          ++pos;
        }
      }
      if (pos >= line.size()) return;
      pos += 3;
      state->multiline = 0;
      continue;
    }
    const char c = line[pos];
    if (c == '#') return;
    if (c == '"' || c == '\'') {
      if (line.substr(pos, 3) == std::string(3, c)) {
        state->multiline = c;
        pos += 3;
        continue;
      }
      ++pos;
      while (pos < line.size() && line[pos] != c) pos += (c == '"' && line[pos] == '\\') ? 2 : 1;
      ++pos;
      continue;
    }
    if (c == '[' || c == '{') ++state->depth;
    if ((c == ']' || c == '}') && state->depth > 0) --state->depth;
    ++pos;
  }
}

std::string Plain(std::string_view text) {
  std::string out;
  for (const char c : text) {
    if (c != ' ' && c != '\t' && c != '"' && c != '\'') out += c;
  }
  return out;
}

}  // namespace

std::vector<TomlTablePlace> ScanTomlLines(std::string_view text) {
  std::vector<TomlTablePlace> tables(1);
  ScanState state;
  size_t line_number = 0;
  size_t start = 0;
  // A byte order mark is not part of the first line's text.
  if (text.substr(0, 3) == "\xEF\xBB\xBF") start = 3;
  while (start <= text.size()) {
    size_t end = text.find('\n', start);
    if (end == std::string_view::npos) end = text.size();
    std::string_view line = text.substr(start, end - start);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    ++line_number;
    start = end + 1;
    if (state.multiline != 0 || state.depth > 0) {
      ScanValue(line, 0, &state);
      continue;
    }
    size_t first = 0;
    while (first < line.size() && (line[first] == ' ' || line[first] == '\t')) ++first;
    if (first == line.size() || line[first] == '#') continue;
    if (line[first] == '[') {
      const bool array = line.substr(first, 2) == "[[";
      const size_t open = first + (array ? 2 : 1);
      const size_t close = line.find(array ? "]]" : "]", open);
      TomlTablePlace table;
      table.name = Plain(line.substr(open, close == std::string_view::npos ? std::string_view::npos : close - open));
      table.array = array;
      table.line = line_number;
      table.column = first + 1;
      tables.push_back(std::move(table));
      continue;
    }
    // A key: bare, or in quotes, up to "=".
    size_t key_end = first;
    std::string key;
    if (line[first] == '"' || line[first] == '\'') {
      const char quote = line[first];
      key_end = first + 1;
      while (key_end < line.size() && line[key_end] != quote) key_end += (quote == '"' && line[key_end] == '\\') ? 2 : 1;
      key = std::string(line.substr(first + 1, key_end > first + 1 ? key_end - first - 1 : 0));
      ++key_end;
    } else {
      while (key_end < line.size() && line[key_end] != '=' && line[key_end] != ' ' && line[key_end] != '\t') ++key_end;
      key = std::string(line.substr(first, key_end - first));
    }
    const size_t equals = line.find('=', key_end);
    if (equals == std::string_view::npos) continue;
    TomlKeyPlace place;
    place.key = std::move(key);
    place.line = line_number;
    place.column = first + 1;
    tables.back().keys.push_back(std::move(place));
    ScanValue(line, equals + 1, &state);
  }
  return tables;
}

const TomlTablePlace* FindTomlTable(const std::vector<TomlTablePlace>& tables, std::string_view name, bool array, size_t index) {
  size_t seen = 0;
  for (const TomlTablePlace& table : tables) {
    if (table.line == 0 || table.name != name || table.array != array) continue;
    if (seen++ == index) return &table;
  }
  return nullptr;
}

size_t CountTomlTables(const std::vector<TomlTablePlace>& tables, std::string_view name, bool array) {
  size_t count = 0;
  for (const TomlTablePlace& table : tables) {
    if (table.line != 0 && table.name == name && table.array == array) ++count;
  }
  return count;
}

bool TomlKeysAgree(const TomlTablePlace& table, const std::vector<std::string>& keys) {
  if (table.keys.size() != keys.size()) return false;
  for (const std::string& key : keys) {
    if (table.Find(key) == nullptr) return false;
  }
  return true;
}

std::string PlaceText(size_t line, size_t column) {
  if (line == 0) return std::string();
  return " (line " + std::to_string(line) + ", column " + std::to_string(column) + ")";
}

bool IsPlainKey(std::string_view key) {
  if (key.empty() || key.size() > 32) return false;
  for (const char c : key) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    if (!ok) return false;
  }
  return true;
}

std::string KeyForMessage(std::string_view key) { return IsPlainKey(key) ? "\"" + std::string(key) + "\"" : std::string("a key that is not a plain word"); }

}  // namespace crescent::config
