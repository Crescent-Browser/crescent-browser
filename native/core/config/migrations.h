// Copyright 2026 Crescent Authors. MIT License.
// Migrations of the person's config files (issue #279, PR 7), the parts that need no file system: reading a migration, the order they run in, what one does to a
// file as it is, and what is reported. The browser half (chromium/crescent/config_service.*) reads and writes the files, makes the backups and keeps the markers.
//
// A migration is DATA, never code: <defaults>/migrations/<UTC yyyymmddHHMMSS>-<name>.toml
//
//   file = "settings.toml"        # one of kExampleFiles (reset.h)
//   stock = ["<sha256>", ...]     # optional: the file is replaced with the current example when its bytes are one of these versions of the person's copy of an
//                                 # example (UserExample in reset.h, not the shipped file's own bytes)
//   [[rename]]                    # otherwise these edits, TOML files only (not rules.toml or layout.toml), each a no-op when its key is absent
//   from = "appearance.mode"
//   to = "appearance.colour_mode"
//   [[remove]]
//   key = "sidebar.old_switch"
//   [[revalue]]                   # a value renamed
//   key = "appearance.mode"
//   from = "spectrum"
//   to = "prism"
//
// C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/reset.h"
#include "native/core/config/toml.h"

namespace crescent::config {

// SHA-256 of the bytes, as 64 lowercase hex digits (FIPS 180-4): how a stock version of a file is named.
std::string Sha256Hex(std::string_view bytes);

struct MigrationEdit {
  enum class Kind { kRename, kRemove, kRevalue };
  Kind kind = Kind::kRemove;
  Path key;      // rename: the old name
  Path new_key;  // rename only
  Value from;    // revalue only
  Value to;      // revalue only
};

struct Migration {
  std::string id;    // "<timestamp>-<name>", the file's name without ".toml"
  std::string file;  // which of the person's files it changes
  std::vector<std::string> stock;
  std::vector<MigrationEdit> edits;  // renames first, then revalues, then removes: the order they are applied in
};

// "20270102030405-new-mode.toml": a real UTC date and time, "-", a name of a-z, 0-9, "-" and "_". `id` gets the name without ".toml".
bool ParseMigrationFileName(std::string_view file_name, std::string* id);

// A migration runs on the UI thread at startup, and a change to a file parses it again, so a migration is small. Over either limit it is refused.
inline constexpr size_t kMaxMigrationBytes = 64 * 1024;
inline constexpr size_t kMaxMigrationEdits = 256;

struct ParsedMigration {
  bool ok = false;
  Migration migration;  // `id` and, when it could be read, `file` are set even when !ok
  std::string error;
};
ParsedMigration ParseMigration(std::string_view id, std::string_view text);

// What to do with the migrations a build ships, from the names in its migrations folder and the ids already recorded as done. Everything comes back in the
// order of the timestamps. On a new install (nothing recorded yet and none of the person's files there) every one is only recorded.
struct MigrationSchedule {
  std::vector<std::string> run;        // ids to run, in order
  std::vector<std::string> mark_only;  // ids to record without running
  std::vector<std::string> bad_names;  // ".toml" files whose name is not a migration's: never run
};
MigrationSchedule ScheduleMigrations(const std::vector<std::string>& file_names, const std::vector<std::string>& done_ids, bool new_install);

// The person's file as the file system shows it.
struct MigrationFile {
  enum class Kind {
    kMissing,
    kLinked,    // a symbolic link, a file with a second name (a hard link), or in a linked folder (a dotfile manager's)
    kReadOnly,  // the person took away the permission to change it
    kUnreadable,
    kTooLarge,
    kContent,
  };
  Kind kind = Kind::kMissing;
  std::string text;  // for kContent
};

struct MigrationPlan {
  enum class Action {
    kNothing,  // done: there is nothing to change
    kSkip,     // done: the file is never changed (linked, read-only)
    kStop,     // not done: the file cannot be read or does not parse; nothing is changed, no later migration of it runs, and the next start tries again
    kReplace,  // write `text` (the current example); the file was a stock version, so no backup is needed
    kEdit,     // back up, then write `text`
  };
  Action action = Action::kNothing;
  std::string text;
  std::string detail;  // why, or what was left alone
};

// `example` is the person's copy of the shipped file of the same name (UserExample), or none when it cannot be read.
//
// An edit that the file's shape does not allow is left alone, and `detail` says which and why; the others still apply. That is a key that is not a plain key and
// value (a table, an array of tables, a key inside a list), a new name that is already used, and a new name under something that is not a table. The editor works
// on text and needs the places in it as they are after the edit before, so every edit that changes something reads the text again; one whose key is absent does not.
MigrationPlan PlanMigration(const Migration& migration, const MigrationFile& file, const std::optional<std::string>& example);

struct MigrationResult {
  enum class Outcome { kDone, kSkipped, kFailed };
  std::string id;
  std::string file;
  Outcome outcome = Outcome::kDone;
  std::string detail;
  std::string backup;  // the backup's name, when one was made
};
const char* MigrationOutcomeName(MigrationResult::Outcome outcome);  // "done", "skipped", "failed"

// Runs the scheduled migrations in order. `read` gives a shipped migration's text, or none and why; `apply` does one to the person's file (PlanMigration and the
// writing); `record` marks it as not to run again, which happens unless it failed. A failure (an unreadable or refused migration, or `apply`'s kFailed) holds back
// the later migrations of the same file, which are neither run nor recorded; the other files' still run. One that does not say which of kExampleFiles it is for
// holds back every later one, since any of them may depend on it.
std::vector<MigrationResult> RunScheduledMigrations(const std::vector<std::string>& ids,
                                                    const std::function<std::optional<std::string>(const std::string& id, std::string* why)>& read,
                                                    const std::function<MigrationResult(const Migration& migration)>& apply,
                                                    const std::function<void(const std::string& id)>& record);

// The "migrations" list of config-status.json.
std::string BuildMigrationsJson(const std::vector<MigrationResult>& results);
// The one line Settings shows, empty when nothing was skipped or failed.
std::string MigrationStatusLine(const std::vector<MigrationResult>& results);

}  // namespace crescent::config
