// Copyright 2026 Crescent Authors. MIT License.
// The one-key change of a SuperBoost's boost.toml (v0.2 step 6, PR 6): what the page bar's switch, the command and Settings write. The browser half (ConfigService::WriteBoostValue)
// does the file system part around it: the checks of WriteValue (links, a read-only file, a file that changed since it was read) and the read-back.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "native/core/config/boost_files.h"
#include "native/core/config/loader.h"  // PreparedWrite, Path, Value

namespace crescent::config {

// The comment a boost.toml starts with when Crescent makes it (it parses to an empty table).
std::string NewBoostFileHeader();

// What a boost.toml was when a switch for it was shown: "none" for no file, else the SHA-256 of its bytes.
std::string BoostFileSeen(const std::optional<std::string>& text);

// The new text of superboosts/<id>/boost.toml with `value` at `path`, keeping the person's comments, order and line endings. `existing` is the file's text, or none when
// there is no file: then the file is made with NewBoostFileHeader and the one key. Refused (nothing to write) when `id` is not a boost's folder name, when the file does
// not parse or is too large, when the key cannot be changed in place, and when the result would not read as a clean boost.toml: it must load, it must be for some page,
// and it must not have a warning the old text did not have. `seen` is BoostFileSeen of what the switch was shown from: when the file is there and was not, is not there and
// was, or has other bytes, the answer is kFileChanged and nothing is written, so a file is made only for a boost that was shown with none. kUnchanged when the file holds the value already. `os` and `is_public_suffix` are for ReadBoostFile.
PreparedWrite PrepareBoostWrite(std::string_view id, const std::optional<std::string>& existing, std::string_view seen, const Path& path, const Value& value, Os os,
                                BoostSuffixCheck is_public_suffix);

}  // namespace crescent::config
