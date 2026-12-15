// Copyright 2026 Crescent Authors. MIT License.
// The portable half of the config loader (issue #279, PR 2): everything about config files that needs no file system and no browser, so that it is tested on
// every operating system by plain ctest. The browser half (chromium/crescent/config_service.*) reads and writes the files and calls these functions.
//
//   * ResolveConfigFolder  where the user's config folder is, from plain inputs
//   * LoadLayer            shipped default + user file = effective value, and the fail-soft rule for a user file that does not parse
//   * BuildStatusJson      the config-status.json document
//   * SummarizeStatus      the one status line Settings shows
//   * PrepareWrite         the text a changed or removed key turns a user file into, and the reasons a write is refused
//
// C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/hooks.h"
#include "native/core/config/migrations.h"
#include "native/core/config/reset.h"
#include "native/core/config/theme_files.h"
#include "native/core/config/toml.h"

namespace crescent::config {

// A user file is read only up to this many bytes (the parser's own input cap is the same).
inline constexpr size_t kMaxUserFileBytes = 1u << 20;

// The files Crescent knows about, in the order Settings and config-status.json list them. A file that is not here is never read or written.
inline constexpr const char* kKnownFiles[] = {"settings.toml", "keybindings.toml", "links.toml", "commands.jsonc"};
inline constexpr size_t kKnownFileCount = sizeof(kKnownFiles) / sizeof(kKnownFiles[0]);
bool IsKnownFile(std::string_view name);

// How a file is written: TOML, or JSON with comments (jsonc.h; the file name ends in ".jsonc"). Both read into the same Value.
enum class FileFormat { kToml, kJsonc };
FileFormat FormatOfFile(std::string_view name);
// Whether Crescent may change the file's text (PrepareWrite, WriteValue): only TOML files. Crescent has no editor for JSONC, so a .jsonc file is read and never written.
bool IsWritableFormat(std::string_view name);
// Parses `text` as the file's format (TOML or JSONC) into a Value.
ParseResult ParseFile(std::string_view name, std::string_view text);
// The shipped default overlaid by the user's file: Merge for a TOML file, the file's own rule for commands.jsonc (commands_map.h's OverlayCommands).
Value MergeFile(std::string_view name, const Value& defaults, const Value& user);

// ---- The config folder ----

enum class Os { kMac, kLinux, kWindows };

// Plain inputs: the caller reads the environment and the command line. An absent value is "not set". For the switch and CRESCENT_CONFIG_DIR a value that is
// PRESENT is a request, even when empty (the folder is then refused); for $XDG_CONFIG_HOME, $HOME and %APPDATA% an empty value is "not set".
struct FolderInputs {
  Os os = Os::kLinux;
  std::optional<std::string> switch_dir;      // --crescent-config-dir=<value>
  std::optional<std::string> env_dir;         // CRESCENT_CONFIG_DIR
  std::optional<std::string> xdg_config_home; // $XDG_CONFIG_HOME (macOS and Linux)
  std::optional<std::string> home;            // $HOME (macOS and Linux)
  std::optional<std::string> appdata;         // %APPDATA% (Windows)
};

enum class FolderSource { kSwitch, kEnvironment, kXdgConfigHome, kHome, kAppData };

struct FolderResult {
  bool ok = false;
  std::string path;  // absolute, with no trailing separator, written with the platform's separator joined on (the override is used as given)
  FolderSource source = FolderSource::kHome;
  std::string error;  // when !ok
};

// switch > environment > default. The default is "$XDG_CONFIG_HOME/crescent" when that is set and absolute (as the XDG specification says, a relative value is
// ignored), else "$HOME/.config/crescent" on macOS and Linux, and "%APPDATA%\Crescent\config" on Windows.
// An override that is present but is empty, is not an absolute path, is the root of the file system or is exactly $HOME is REFUSED, not skipped: a test copy that
// asked for its own folder must never fall back to the person's real one, and a recursive watch of the whole disk or home folder is harmful. The result is then
// !ok and the browser runs on the shipped defaults alone.
FolderResult ResolveConfigFolder(const FolderInputs& inputs);

// Omarchy's state folder, which "Follow Omarchy" reads (theme_files.h). The caller reads the environment and the command line.
struct OmarchyInputs {
  Os os = Os::kLinux;
  std::optional<std::string> switch_dir;      // --omarchy-state-dir=<value>
  std::optional<std::string> xdg_state_home;  // $XDG_STATE_HOME
  std::optional<std::string> home;            // $HOME
};
// The switch, refused as --crescent-config-dir is (a present value that is empty, relative, the root or $HOME never falls back to the real folder); else
// "$XDG_STATE_HOME/omarchy" where that is set and absolute, else "$HOME/.local/state/omarchy". Windows has no default. !ok: there is nothing to follow, and
// `error` says why. Whether the folder exists is the caller's to look.
FolderResult ResolveOmarchyFolder(const OmarchyInputs& inputs);
bool IsAbsolutePath(Os os, std::string_view path);

// ---- One file: shipped default + user file ----

enum class FileState {
  kOk,          // the user file was read and parsed
  kMissing,     // there is no user file (the shipped default alone applies)
  kError,       // the user file does not parse: the last good user layer (none on first load) stays
  kSymlink,     // read and parsed, and it is a symbolic link (a dotfile manager's): the browser never writes it
  kUnreadable,  // it exists but cannot be read: the last good layer stays
  kTooLarge,    // it is larger than kMaxUserFileBytes and is not read: the last good layer stays
};
const char* FileStateName(FileState state);  // "ok", "missing", "error", "symlink", "unreadable", "too_large"

struct FileStatus {
  std::string name;
  FileState state = FileState::kMissing;
  bool symlink = false;       // the user file is a symbolic link, whatever its state
  Error error;                // for kError: line, column, message of the user file's parse error
  std::string defaults_error; // the shipped default itself did not parse or could not be read (a bug in a build): the effective value then has no defaults
  bool read_only = false;     // the user file exists and the browser has no permission to change it (the browser's half sets it; Settings then does not write)
  size_t more_warnings = 0;           // problems found beyond the ones listed (a long list is cut, settings_map.h)
  std::vector<std::string> warnings;  // what the file-specific code found wrong with a file that parsed: a key that does not exist, a value that is not allowed (settings_map.h)
  bool hard_linked = false;           // the user file has a second name (a link count over 1; the browser's half sets it): Reset and migrations leave it
  bool foreign_owner = false;         // the user file or the config folder belongs to another user (the browser's half sets it; Settings > Shortcuts does not write)
};
bool operator==(const FileStatus& a, const FileStatus& b);
inline bool operator!=(const FileStatus& a, const FileStatus& b) { return !(a == b); }

// What the file system said about the user file (the caller does the reading).
struct UserRead {
  enum class Kind { kMissing, kUnreadable, kTooLarge, kContent };
  Kind kind = Kind::kMissing;
  std::string text;  // for kContent
  bool symlink = false;
};

struct LayerInput {
  std::string name;
  std::optional<std::string> defaults_text;  // the shipped default's text; none when the build ships none
  UserRead user;
  const Value* last_good_user = nullptr;     // the user layer of the last successful load of this file, or null
  bool defaults_unreadable = false;          // the shipped default exists but could not be read (not a regular file, too large, no permission)
};

struct LayerOutput {
  FileStatus status;
  std::optional<Value> user_layer;  // what the user file contributes: the new parse, the last good one, or none
  Value merged;                     // Merge(defaults, user_layer): the effective value of the file
  std::vector<CommandOrigin> command_origins;  // commands.jsonc only: which file and which place in it each item of merged's "commands" list was written (commands_map.h)
};

LayerOutput LoadLayer(const LayerInput& input);

// ---- Copy example and Reset ----

// What Settings > Advanced shows for a file that has a shipped example (reset.h), and which button it offers.
enum class ExampleRow {
  kNotCreated,  // "Copy example"
  kSetInFile,   // "Reset…"
  kLinked,      // a link, a hard link, or in a linked folder: no button, Crescent does not change it
  kReadOnly,    // no button
  kCannotRead,  // unreadable or larger than 1 MiB: no button
};
ExampleRow ExampleRowFor(const FileStatus& status, bool folder_linked);
const char* ExampleRowText(ExampleRow row);  // "Not created", "Set in file", "Linked (managed elsewhere)", "Read-only", "Can't be read"

// The line under the rows: what the last Copy example or Reset said. It goes when the person acts on a row, and when its file is no longer as it was when the line
// was written: its row, its status or what Crescent reads from it (a change of comments alone is none of these).
class ExampleNote {
 public:
  // `status` and `merged` are the service's for `file` as the action left it; null when it has none.
  void Set(std::string file, std::string text, const FileStatus* status, bool folder_linked, const Value* merged);
  // The file as it is now: the line goes if that is not as it was.
  void Look(const FileStatus* status, bool folder_linked, const Value* merged);
  void Clear();
  const std::string& file() const { return file_; }  // empty when there is no line
  const std::string& text() const { return text_; }

 private:
  std::string file_;
  std::string text_;
  std::optional<FileStatus> status_;
  bool folder_linked_ = false;
  Value merged_;
};

// ---- config-status.json ----

// Opt-in theme sync (issue #281) as the browser last saw it; listed only while it is on.
struct ThemeSyncReport {
  struct Theme {
    std::string id;
    bool synced = false;
    std::string reason;  // sync::ThemeStep::reason; empty when there is nothing to say
    std::string message{};  // the reason in plain words, where there are some
    bool operator==(const Theme&) const = default;
  };
  std::vector<Theme> themes;
  std::vector<std::string> deletion_waiting;  // themes whose deletion waits for the person's answer
  std::string problem;                        // why nothing can be synced now, else empty
  bool operator==(const ThemeSyncReport&) const = default;
};

struct StatusDocument {
  std::string folder;        // empty when no folder could be chosen
  bool folder_exists = false;
  std::string folder_error;  // why no folder could be chosen, else empty
  std::vector<FileStatus> files;
  std::optional<HooksStatus> hooks = std::nullopt;  // the hooks folder (hooks.h); not listed when the caller has not looked
  std::vector<MigrationResult> migrations = {};     // what this start's migrations did (migrations.h); not listed when none ran
  std::vector<ThemeStatus> themes = {};             // the themes as they were read, shipped and the person's own (theme_files.h); not listed when none were
  std::optional<ThemeSyncReport> theme_sync = std::nullopt;
};
inline constexpr int kStatusVersion = 1;
// Pretty-printed JSON, two-space indent, ending in a newline. Strings are escaped; bytes that are not valid UTF-8 become U+FFFD.
std::string BuildStatusJson(const StatusDocument& document);

// A JSON string literal (with quotes) for `text`.
std::string JsonString(std::string_view text);

struct StatusLine {
  enum class Kind { kNoFiles, kAllLoaded, kProblem, kWarning };
  Kind kind = Kind::kNoFiles;
  // "No config files yet", "All config files loaded", the first problem with a user file ("settings.toml, line 3: <message>"), or, when only the shipped
  // defaults are broken, "Crescent's own defaults could not be read (settings.toml)". A file that loaded but has warnings shows its first one after every problem
  // ("settings.toml: appearance.tab_size can't be \"huge\"; use compact, default or large"), with "(and N more)" when there are others.
  std::string text;
};
// A shipped theme that did not load is a problem too, after the person's files and Crescent's own defaults.
StatusLine SummarizeStatus(const std::vector<FileStatus>& files, const std::vector<ThemeStatus>& themes = {});
// The line when no config folder could be chosen: why (`folder_error`), then the shipped theme that did not load, when one did not.
std::string NoFolderStatusLine(const std::string& folder_error, const std::vector<ThemeStatus>& themes);

// ---- Writing one key ----

enum class WriteStatus {
  kOk,               // the new text differs from the old and is returned
  kUnchanged,        // the file already holds the value (or the key is not there to remove): nothing to write
  kRefusedSymlink,   // decided by the caller from the file system, with the same words
  kRefusedReadOnly,  // likewise
  kRefusedTooLarge,
  kRefusedParseError,  // the user file does not parse (nothing is edited)
  kEditRefused,        // the editor refused (a key inside an array of tables, a table where a value was asked, ...)
  kIoError,            // the caller's: the write or the re-read failed
  kVerifyFailed,       // the caller's: the file read back does not hold what was written
  kFileChanged,        // the caller's: the file changed (or was swapped for a link) while the write was prepared; nothing was written, trying again is safe
};
const char* WriteStatusMessage(WriteStatus status);  // a short, plain reason ("settings.toml is a symbolic link, so Crescent does not change it")

struct PreparedWrite {
  WriteStatus status = WriteStatus::kOk;
  std::string text;     // the file's new text when status == kOk
  std::string message;  // the reason when the status is a refusal (includes the parse error's line and column)
};

// `existing` is the user file's text, or none when it does not exist. A new file starts with NewFileHeader(name). `value` none removes the key. Removing a key
// from a file that does not exist is kUnchanged and creates nothing.
PreparedWrite PrepareWrite(std::string_view name, const std::optional<std::string>& existing, const Path& path, const std::optional<Value>& value);

// The comment block a file created by Crescent starts with (parses to an empty table).
std::string NewFileHeader(std::string_view name);

}  // namespace crescent::config
