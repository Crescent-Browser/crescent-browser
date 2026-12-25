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
#include <span>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/hooks.h"
#include "native/core/config/program_status.h"
#include "native/core/config/migrations.h"
#include "native/core/config/reset.h"
#include "native/core/config/safe_mode.h"
#include "native/core/config/theme_files.h"
#include "native/core/config/themed_status.h"
#include "native/core/config/toml.h"

namespace crescent::config {

// A user file is read only up to this many bytes (the parser's own input cap is the same).
inline constexpr size_t kMaxUserFileBytes = 1u << 20;

// Named places on this computer (places.h). It lives under local/ so it never syncs. There is no shipped default.
inline constexpr char kPathsFileName[] = "local/paths.toml";

// The files Crescent knows about, in the order Settings and config-status.json list them. A file that is not here is never read or written.
// local/paths.toml is read and checked, and nothing in the browser acts on it until a later step uses a place.
// menus.toml (menus_map.h) holds the person's own menus and the titles they give Crescent's commands; the browser reads it with local/menus.toml laid over
// it, as `crescent config check` does (the browser does not read local/commands.jsonc yet).
// live-folders.toml (live_folders_map.h) declares the Live Folders a person's own program fills; the browser reads it, and local/live-folders.toml is read by `crescent config check` only.
// rules.toml (rules_map.h) is read and checked, with local/rules.toml, by `crescent config check`, the core and the browser, which applies it (crescent/rules_file.h).
// downloads.toml (downloads_map.h) holds the person's rules for downloads; it is read the same way, local/downloads.toml likewise, and nothing in the browser acts on a
// rule until a later step.
// layout.toml (layout_map.h) declares widget slots; the browser reads and checks it with local/layout.toml (a local/ overlay it reads, as local/menus.toml and local/rules.toml), and nothing draws a widget
// or runs its program until a later step.
inline constexpr const char* kKnownFiles[] = {"settings.toml", "keybindings.toml", "links.toml", "commands.jsonc", "menus.toml", "live-folders.toml", "rules.toml", "downloads.toml", "layout.toml", kPathsFileName};
inline constexpr size_t kKnownFileCount = sizeof(kKnownFiles) / sizeof(kKnownFiles[0]);
bool IsKnownFile(std::string_view name);

// local/<file> is the same shape as <file>, for this computer only. settings.toml, links.toml and keybindings.toml have none (keybindings already has a
// section per system; the other two belong to the sync work). The others replace a shared entry with the same id as a whole (OverlayEntries).
inline constexpr std::string_view kLocalFolderPrefix = "local/";
// The table or list the local file overlays: "commands" is a list of objects with "id"; the others are keyed tables ([rule.<id>] and its siblings).
std::string_view OverlayKindKey(std::string_view name);
inline bool HasLocalOverlay(std::string_view name) { return !OverlayKindKey(name).empty(); }
inline std::string LocalFileName(std::string_view name) {
  std::string out;
  out.reserve(kLocalFolderPrefix.size() + name.size());
  out.append(kLocalFolderPrefix);
  out.append(name);
  return out;
}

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
  std::vector<std::string> notes;     // what is worth knowing about lines that are no mistake (keybindings_map.h, KeyNote): not problems, and not in the status line
  bool folder_unreachable = false;    // with kUnreadable: the folder the file is in leads nowhere (the browser's half sets it, for the local/ overlays it reads)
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
  // local/commands.jsonc only: ids the shipped commands.jsonc defines. A "crescent." id is allowed only when it is one of these. Null refuses every one.
  const std::vector<std::string>* shipped_command_ids = nullptr;
};

struct LayerOutput {
  FileStatus status;
  std::optional<Value> user_layer;  // what the user file contributes: the new parse, the last good one, or none
  Value merged;                     // Merge(defaults, user_layer): the effective value of the file
  std::vector<CommandOrigin> command_origins;  // commands.jsonc only: which file and which place in it each item of merged's "commands" list was written (commands_map.h)
  std::vector<std::string> shipped_command_ids;  // commands.jsonc: the ids the shipped file defines, for local/commands.jsonc's id rules
};

LayerOutput LoadLayer(const LayerInput& input);

// What OverlayEntries produced. `problem` is set when the local container has the wrong shape; `merged` then keeps the shared value.
struct OverlayResult {
  Value merged;
  std::string problem;
};

// commands.jsonc laid over by local/commands.jsonc, with each entry's origin kept in step with the list.
struct CommandLayers {
  Value merged;
  std::vector<CommandOrigin> origins;
  std::string problem;
  size_t local_at = 0;  // index of the first origin from local/commands.jsonc; origins.size() when every origin is the shared file's
};

// The local file laid over the shared one (defaults already merged into `shared`). `kind_key` is OverlayKindKey's answer ("commands", "rule", …).
// Commands are a list, overlaid by each object's "id": the local object replaces the shared one as a whole and is placed after the shared entries that remain.
// A keyed kind is a table, overlaid by key the same way. A menu is the exception: the id is the full dotted path (menu.tab.close, section 0.2), so a local node
// replaces that node only. A node the local file writes itself (a field, or an empty table) comes after the shared nodes that remain, in the local file's order,
// and its children are overlaid. A table that exists only because a deeper local node names it keeps the shared place. A node only the local file has comes after,
// in that same local order. The local value is not merged field by field. An empty table is the node itself, except for an override: a node whose id is one of
// `override_ids` (the ids of the commands, the actions and the entries of commands.jsonc; menu only) changes nothing when it is empty, so it does not replace the shared
// override's fields. Commands that are not a list, or a keyed kind that is not a table, leave the shared value
// in place and set `problem`. A missing kind key changes nothing. Other keys of the local file are ignored, so a stray key cannot wipe the shared file.
OverlayResult OverlayEntries(const Value& shared, const Value& local, std::string_view kind_key, std::span<const std::string> override_ids = {});
// Whether a table of menus.toml is a node the local file writes itself (an empty table, or one with a field), as the overlay above reads it, and not only the path to
// the children a deeper local node names. `override_id`: the table's id is an override, so an empty table is no node. A caller that says which file a problem belongs to
// asks this (CombineMenuFiles, menus_map.h).
bool IsMenuNodeDefined(const Value& table, bool override_id = false);
CommandLayers OverlayCommandLayers(const Value& shared, const std::vector<CommandOrigin>& shared_origins, const Value& local,
                                   const std::vector<CommandOrigin>& local_origins);

// What one file of commands says about itself: the first kMaxCommandsWarnings lines, in the order of the file, and how many more there were.
struct CommandFileWarnings {
  std::vector<std::string> warnings;
  size_t more_warnings = 0;
};

// commands.jsonc and local/commands.jsonc read together. `resolved` is the effective list (the entries that are kept, which is what keys and the command bar use).
// The warnings are the one rule for who says what, so no caller works it out again:
//   * a problem of the file as a whole, and a problem of one entry judged on its own, is said by the file that holds the entry, as that file alone would say it
//     (a shared entry that the local file replaces still says its own problems: another computer reads it);
//   * a problem that depends on the other entries (a step that names something, an id an earlier entry holds, the places of an entry that is kept, the limit of
//     entries) is judged on the effective list and said by the file that holds the entry, and never by the file alone, so a chain that names an entry of the other
//     file is not refused, and a chain that is refused only because of that file is not hidden;
//   * both are collected before any cap, so a file with many problems of its own never hides another file's, and the count of the rest counts only lines that are not
//     said.
// `shared_origins` and `local_origins` are what LoadLayer gave each file (CommandOrigin, one for each item of its list).
struct CombinedCommands {
  CommandsResolved resolved;
  CommandFileWarnings shared;
  CommandFileWarnings local;
};
CombinedCommands CombineCommandFiles(const Value& shared, const std::vector<CommandOrigin>& shared_origins, const Value& local,
                                     const std::vector<CommandOrigin>& local_origins, const SiteNormalizer& normalizer, const CommandContext* context);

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

// "Sync my customizations" (docs/plans/v0.2/entry-sync.md 6.2) as the browser last saw it; listed only while it is on. Ids and reasons, and never a value.
struct EntrySyncReport {
  struct Entry {
    std::string id;  // "appearance.tab_size"
    bool synced = false;
    std::string reason = {};   // entry_sync.h's words; empty when there is nothing to say
    std::string message = {};  // the reason in plain words
    bool operator==(const Entry&) const = default;
  };
  std::vector<Entry> entries = {};
  std::vector<std::string> differs = {}, gone = {};  // the ids of the two questions that wait for the person
  std::vector<std::string> arrived = {};             // and of the commands that wait until the person adds or leaves them
  std::string problem = {};                          // why nothing can be synced now, else empty
  bool operator==(const EntrySyncReport&) const = default;
};

// Which account's computers this config folder syncs with (docs/plans/v0.2/sync-phase-1.md 5.4). Listed while a link is stored or a sync switch is on. It never holds an account id or
// an email: only whether the link is in force.
struct ConfigSyncReport {
  // One computer of the vault that has a valid computer record (SPEC 6.14) and is an active member, this computer's own included (docs/plans/v0.2/sync-phase-1.md 5.4). The id is a
  // device id, which is public to the person's own computers; the name is what that computer calls itself and may be any text of 1 to 64 bytes. Never an account id or an email.
  struct Device {
    std::string device;
    std::string os;               // "macos", "linux" or "windows"
    std::string name;             // after StatusDeviceName: an email-like name is "Computer"
    int64_t cfg = 0;              // the config sync level that computer speaks
    std::vector<std::string> on;  // the sync switches on there, sorted; names this build does not know are kept
    bool operator==(const Device&) const = default;
  };
  std::string link = "none";  // "same" (runs), "other" (paused, the question is asked), "unknown" (paused, the stored link cannot be read) or "none" (nothing judged now)
  // Sorted by device id. Listed only when there is one: a build that has not read the vault, a vault with no record and a computer that cannot read it all say nothing, not "none".
  std::vector<Device> devices = {};
  bool operator==(const ConfigSyncReport&) const = default;
};

// The name config-status.json shows for a computer. A blank name, or one that contains "@" (an email address, or a name that carries one), is "Computer". Any other name is kept,
// so a reader can still tell the computers apart. The browser applies the same rule before it writes a computer record (ConfigSyncLink::RecordName).
std::string StatusDeviceName(std::string_view name);

// One mod of one Profile (docs/plans/v0.2/themes-boosts-mods.md, B2 "Refusals"): what it is, why it does not run, and the last calls of chrome.crescent that were refused.
struct ModStatusRefusal {
  std::string method, code, permission, time;  // permission empty for NOT_AVAILABLE
  bool operator==(const ModStatusRefusal&) const = default;
};
// A line a mod shows in the sidebar now (mod_widgets.h).
struct ModStatusWidget {
  std::string id, text, badge;
  bool operator==(const ModStatusWidget&) const = default;
};
struct ModStatusEntry {
  std::string profile;  // the Profile's folder
  std::string id;
  std::string state;  // ModStateName
  bool on = false;
  bool running = false;
  std::vector<std::string> problems;
  std::vector<ModStatusRefusal> refused;  // the oldest first
  std::vector<ModStatusWidget> widgets = {};  // not listed when there is none
  bool operator==(const ModStatusEntry&) const = default;
};

// pages.toml, the schedule of which page a new tab opens (pages_schedule.h).
struct PagesScheduleStatus {
  std::string error;                  // why the file as it is now was not taken (the last good one stays); empty when it was
  std::vector<std::string> warnings;  // what was left out of it
  std::vector<std::string> problems;  // what it names that cannot be shown, and why
  bool operator==(const PagesScheduleStatus&) const = default;
};
// One section for every Profile that is loaded, by the Profile's folder: each line once. The file is the same for all; what it names that cannot be shown may differ.
// None when there is no Profile.
std::optional<PagesScheduleStatus> MergePagesSchedule(const std::map<std::string, PagesScheduleStatus>& profiles);

// The mode that is on (modes_map.h), as `mode` in config-status.json says it.
struct ModeReport {
  std::string selected;  // the mode's id; empty when none is
  std::string title;     // empty while it cannot be read
  bool on = false;       // it is selected and a version of its file is applied
  std::string problem;   // why the mode that was selected is not, or not wholly
};

struct StatusDocument {
  std::string folder;        // empty when no folder could be chosen
  bool folder_exists = false;
  std::string folder_error;  // why no folder could be chosen, else empty
  std::vector<FileStatus> files;
  std::optional<HooksStatus> hooks = std::nullopt;  // the hooks folder (hooks.h); not listed when the caller has not looked
  std::vector<ProgramEntry> programs = {};          // the programs that files declare (program_status.h); not listed when there are none
  std::vector<LiveFolderStatus> live_folders = {};  // the Live Folders a person's program fills (program_status.h); not listed when there are none
  std::vector<MigrationResult> migrations = {};     // what this start's migrations did (migrations.h); not listed when none ran
  std::vector<ThemeStatus> themes = {};             // the themes as they were read, shipped and the person's own (theme_files.h); not listed when none were
  std::optional<ThemeSyncReport> theme_sync = std::nullopt;
  std::optional<EntrySyncReport> entry_sync = std::nullopt;
  std::optional<ConfigSyncReport> config_sync = std::nullopt;  // not listed when not given
  std::optional<ThemedStatus> themed = std::nullopt;  // the theme templates and their targets (themed_status.h); not listed when the browser has not run a pass
  std::optional<SafeModeStatus> safe_mode = std::nullopt;  // listed only while safe mode is on (safe_mode.h)
  std::vector<ModStatusEntry> mods = {};  // every mod of every Profile that is open; not listed when there are none
  std::optional<PagesScheduleStatus> pages_schedule = std::nullopt;  // listed only when there is something to say
  std::optional<ModeReport> mode = std::nullopt;  // listed only when a mode is selected, or one was turned off by itself
  bool folder_exists_unknown = false;  // whether it exists could not be found out (the file system gave an error): JSON says null; `folder_exists` is then false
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
