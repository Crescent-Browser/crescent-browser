// Copyright 2026 Crescent Authors. MIT License.
// Named places (docs/plans/v0.2/files-and-rules.md 0.4): local/paths.toml, and the path forms every later file writes.
//
//   [paths]
//   finance = "/Volumes/Work/Finance"
//   notes   = "~/Documents/Notes"
//
// A name is [a-z0-9][a-z0-9_-]{0,31}, at most 100 of them. A value is absolute or starts with ~/. `..` is never allowed. An unknown {path:name} does not fail
// the file: the entry is inert, with a reason, until this computer has that name. Nothing here reads the disk. The browser does not act on a place until a later step.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "native/core/config/loader.h"

namespace crescent::config {

// Inert reasons the sync work reads. Only NO_PATH is produced here; the others are reserved so later steps spell them the same way.
inline constexpr char kInertNoSpace[] = "NO_SPACE";
inline constexpr char kInertNoFolder[] = "NO_FOLDER";
inline constexpr char kInertNoPath[] = "NO_PATH";
inline constexpr char kInertNotRun[] = "NOT_RUN";

inline constexpr size_t kMaxPlaceNameBytes = 32;
inline constexpr size_t kMaxPlaces = 100;
inline constexpr size_t kMaxPlaceWarnings = 20;

// The same shape as an entry id, and shorter: 32 bytes, so a place name is not an entry id of 48.
constexpr bool IsPlaceName(std::string_view name) {
  if (name.empty() || name.size() > kMaxPlaceNameBytes) return false;
  bool first = true;
  for (const char c : name) {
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

// What went wrong, or kNone when the path is usable. unknown_name is inert, not a broken file.
enum class PlaceReason { kNone, kUnknownName, kNotAbsolute, kDotDot, kEmpty };
const char* PlaceReasonName(PlaceReason reason);  // "", "unknown_name", "not_absolute", "dot_dot", "empty"

// A path written in a file. kProgram is argv[0]: scripts/<name> is allowed, and a bare name such as "gh" is refused. kPath is a folder or a file.
enum class PlaceUse { kPath, kProgram };

// The folders the caller already resolved for this computer. An empty string is "not known". `paths` is name then the value as written in local/paths.toml.
struct PlaceInputs {
  Os os = Os::kLinux;
  std::string home;
  std::string downloads;
  std::string documents;
  std::string desktop;
  std::string config_folder;
  std::vector<std::pair<std::string, std::string>> paths;
};

struct ResolvedPlace {
  bool ok = false;
  std::string path;  // absolute, with the platform's separator, when ok
  PlaceReason reason = PlaceReason::kEmpty;
  bool local_only = false;  // a path written out in full: it works here and is not a place, a ~/, or a folder word
  bool inert = false;       // unknown {path:name}: the entry waits, it is not an error
  std::string inert_code;   // kInertNoPath when inert, else empty
  std::string message;      // for an unknown name, or for a bare program name; else empty
};

// `text` is one path as written. Unknown {path:name} sets inert and "choose a folder for `finance` on this computer". A bare program name sets
// "write the full path, or name it in local/paths.toml".
ResolvedPlace ResolvePlace(std::string_view text, const PlaceInputs& inputs, PlaceUse use);

// True when `text` is scripts/<name> with one name and no slash after it (programs only).
bool IsScriptsPath(std::string_view text);

struct PathsResolved {
  std::vector<std::pair<std::string, std::string>> paths;  // the names that read cleanly, in the file's order, at most kMaxPlaces
  std::vector<std::string> warnings;
  size_t more_warnings = 0;
};

// Reads local/paths.toml (the merged value; there is no shipped default). Never fails: a bad name or a bad path is a warning and is left out.
// `os` decides what "absolute" means on this computer.
PathsResolved ResolvePaths(const Value& root, Os os);

}  // namespace crescent::config
