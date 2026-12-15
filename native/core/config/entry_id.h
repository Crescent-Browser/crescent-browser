// Copyright 2026 Crescent Authors. MIT License.
// The id of one entry of a config file (docs/plans/v0.2/files-and-rules.md 0.2): the key that later steps use to sync that entry, written as `id = "..."` in a table
// that has no name of its own (a links.toml [[route]]) or as the table's own name ([rule.<id>] and its siblings).
//
//   [a-z0-9][a-z0-9_-]{0,47}
//
// Lowercase ASCII letters and digits, then those and "_" and "-", at most 48 bytes. The 48-byte limit keeps the sync key (`cfg.<kind>.<id>`, at most 64
// characters) inside its pattern. The id is never trimmed, folded or normalized: "Work" and " work" are not ids. Every map that has entry ids uses this one checker.
//
// A menu node uses IsMenuId instead: dotted, each part [a-z0-9_]+, at most four parts, still at most 48 bytes. Same file, so there is one checker.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <string_view>

namespace crescent::config {

// The longest entry id, in bytes.
inline constexpr size_t kMaxEntryIdBytes = 48;

// True when `id` follows the rule above.
constexpr bool IsEntryId(std::string_view id) {
  if (id.empty() || id.size() > kMaxEntryIdBytes) return false;
  bool first = true;
  for (const char c : id) {
    const bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    if (alnum) {
      first = false;
      continue;
    }
    if (!first && (c == '_' || c == '-')) continue;
    return false;
  }
  return true;
}

// A menu node's id (files-and-rules.md 0.2): dotted, each part [a-z0-9_]+, at most 4 parts and 48 bytes in all. A hyphen is not
// allowed (an entry id may have one; a menu id may not). A part may start with "_". The id is never trimmed or folded.
inline constexpr size_t kMaxMenuIdBytes = 48;
inline constexpr size_t kMaxMenuIdParts = 4;

constexpr bool IsMenuId(std::string_view id) {
  if (id.empty() || id.size() > kMaxMenuIdBytes) return false;
  size_t dots = 0;
  bool any = false;
  for (const char c : id) {
    if (c == '.') {
      if (!any || dots + 1 >= kMaxMenuIdParts) return false;
      ++dots;
      any = false;
      continue;
    }
    const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    if (!ok) return false;
    any = true;
  }
  return any;
}

}  // namespace crescent::config
