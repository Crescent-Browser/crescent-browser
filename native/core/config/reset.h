// Copyright 2026 Crescent Authors. MIT License.
// "Copy example" and "Reset file" (issue #279, PR 7), the parts that need no file system: which of the person's files have a shipped example, what the person's
// copy of it says, what a backup is called, and the line diff Settings shows after a reset. The browser half (chromium/crescent/config_service.*) does the
// reading and writing.
//
// C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace crescent::config {

// The person's files that have a shipped example in the defaults folder, in the order Settings lists them. Only these are copied, reset or migrated.
// Themes (#281) and keybindings.toml (#282) add their rows here. hooks/ is not one: hooks are the person's own programs.
inline constexpr std::array<const char*, 8> kExampleFiles = {"settings.toml", "links.toml", "commands.jsonc", "menus.toml", "live-folders.toml", "rules.toml", "downloads.toml", "layout.toml"};
inline constexpr size_t kExampleFileCount = kExampleFiles.size();
bool HasExample(std::string_view name);

// The person's copy of the shipped file `file`. The shipped header (the leading comment block up to its first blank line, one line of which says "Crescent's
// shipped defaults for <file>.") speaks of Crescent's own file, so it is replaced by one that is true of the person's. Text with no such header is returned as it
// is. Everything that puts an example in the config folder, or asks whether a file is one, uses this: Copy example, Reset and a migration's `stock` replacement.
std::string UserExample(std::string_view file, std::string_view shipped);

// ---- Backups ----

// "<file>.bak.<unix seconds>" for the first attempt, then "…-1", "…-2": a backup never replaces an older one.
std::string BackupName(std::string_view file, int64_t unix_seconds, int attempt);
// Whether `name` is exactly one of the names CreateBackup can give a backup of `file`. For telling Crescent's own files from a person's before deleting one.
bool IsBackupName(std::string_view file, std::string_view name);

inline constexpr int kMaxBackupAttempts = 1000;
enum class CreateOutcome { kCreated, kExists, kFailed };
// Tries the names in order until `create` makes a new file under one. `create` must fail with kExists, and change nothing, when the name is taken. None when it
// failed for another reason or every name is taken.
std::optional<std::string> CreateBackup(std::string_view file, int64_t unix_seconds, const std::function<CreateOutcome(const std::string&)>& create);

// ---- The diff ----

inline constexpr size_t kMaxDiffLines = 400;

struct LineDiff {
  size_t removed = 0;  // lines of `before` that are not kept
  size_t added = 0;    // lines of `after` that are new
  // A unified diff with three lines of context. Empty when the two are the same bytes. At most `max_lines` lines, then "… N more lines". Lines are compared and
  // shown without their line ends; when only those differ the text says so.
  std::string text;
  size_t hidden_lines = 0;  // N of "… N more lines"
};
// With `whole` every unchanged line is in it too.
LineDiff DiffLines(std::string_view before, std::string_view after, std::string_view before_name, std::string_view after_name, size_t max_lines = kMaxDiffLines, bool whole = false);

// "3 lines removed, 1 line added".
std::string DiffSummary(const LineDiff& diff);

}  // namespace crescent::config
