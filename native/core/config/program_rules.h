// Copyright 2026 Crescent Authors. MIT License.
// The rules for a program Crescent starts (docs/plans/v0.2/files-and-rules.md 0.5): a command's run, a provider, a Live Folder script and, later, a widget.
// Hooks keep their own path. This decides; it does not start anything. The browser does not call it until the runner exists.
//
// Before every start, ProgramSkipReason: a regular file, executable and readable by the user, owned by the user or by root, not writable by group or others,
// no access list that lets others write, every folder up to / passing HookFolderSkipReason, and the first bytes passing LooksLikeProgram. Under scripts/, the
// name also passes HookNameSkipReason. The file that declares the program is held to the same ownership rule, and if it fails, nothing it declares runs.
//
// C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/hooks.h"
#include "native/core/config/loader.h"

namespace crescent::config {

enum class ScriptKind { kCommand, kProvider, kLiveFolder, kWidget, kPage };
const char* ScriptKindName(ScriptKind kind);  // "command", "provider", "live_folder", "widget", "page"

inline constexpr char kProgramEnvKind[] = "CRESCENT_KIND";
inline constexpr char kProgramEnvId[] = "CRESCENT_ID";
inline constexpr char kProgramsSwitchMessage[] = "Turn on Run my programs in Settings > Advanced";
inline constexpr char kProgramsPlatformMessage[] = "programs run on macOS and Linux for now";

// Time is milliseconds. keep_head: the first bytes of stdout are kept; otherwise the last. waiting is how many extra runs may wait (0: the kind's own rule,
// replace, queue or skip, which the runner applies). at_once is per provider for kProvider; at_once_all is every provider together. For the others the two are equal.
struct ProgramLimits {
  int timeout_ms = 0;
  int min_timeout_ms = 0;
  int max_timeout_ms = 0;
  size_t keep_bytes = 0;
  bool keep_head = false;
  size_t at_once = 0;
  size_t at_once_all = 0;
  size_t waiting = 0;
};
// Page sections that wait for their turn (ScriptKind::kPage): a page has at most 24.
inline constexpr size_t kMaxWaitingPageRuns = 48;
ProgramLimits LimitsFor(ScriptKind kind);
// "printed more than 64 KiB", from the kind's keep_bytes.
std::string ProgramOverLimitText(ScriptKind kind);

// What the caller gathered. `under_scripts` when the program is scripts/<name> (IsScriptsPath) or the resolved file sits in that folder.
struct ProgramFacts {
  HookFileFacts file;
  std::string name;
  bool under_scripts = false;
};

// Why this program must not start, or empty when it may. `user` is the user the browser runs as. Root may own it, a link or not (a hook may not, unless the link's target is root's).
std::string ProgramSkipReason(const ProgramFacts& facts, uint32_t user);

// The file that declares the program (commands.jsonc, live-folders.toml, layout.toml, downloads.toml, and their local/ twins). Empty when its ownership is sound. Otherwise one sentence:
// "commands.jsonc can be changed by other users of this computer, so its programs do not run". It does not have to be executable or look like a program.
std::string DeclaringFileRefusal(std::string_view file_name, const HookFileFacts& facts, uint32_t user);

// Those four files, with or without the local/ prefix (downloads.toml for a rule's open_with). A menu or a page rule does not declare a program.
bool DeclaresPrograms(std::string_view file_name);

// Windows refuses even when the switch is on. Elsewhere the switch refuses while it is off. Empty when a program may start.
std::string ProgramStartRefusal(Os os, bool allowed);

// Whether asking the system to open this path (`open.path`) would start a program, as far as its name and mode say: a folder named `.app`, `.pkg`, `.mpkg`,
// `.workflow` or `.action` (bundles are folders on macOS), or a file with any execute bit set or named `.command`, `.tool`, `.terminal`, `.pkg`, `.mpkg`, `.webloc`,
// `.fileloc`, `.inetloc`, `.jar`, `.desktop`, `.py`, `.sh`, `.zsh`, `.bash`, `.pl`, `.rb`, `.applescript`, `.scpt`, `.workflow` or `.action`. `name` is the file's own
// name with every link followed; its letters are compared without case. On macOS the browser also asks the system what the file is (crescent/command_path_mac.h).
// Such a path opens only while Run my programs is on, in a normal window, and only when OpenedProgramSkipReason allows it.
bool OpensAsProgram(std::string_view name, bool folder, bool executable);

// The system's app folders, where the folders above an app bundle are not looked at (OpenedProgramSkipReason): /Applications, which the admin group can write,
// /System/Applications and the folder Safari really lives in. ~/Applications is not one of them: it and the folders above it are looked at like any others.
std::vector<std::string> AppFolders();

// What an `open` path would start, as the disk has it.
struct OpenedPath {
  std::string written;  // the path that leads to `real`: WalkWrittenPath's, or the alias file that points at it
  std::string real;     // what is opened, and what `file` describes: every link followed
  HookFileFacts file;   // `file.folders` are the folders above `real`
  std::vector<HookFolderFacts> written_folders;  // the folders above `written`, when a symbolic link or an alias is on the way; empty otherwise
};

// The path of an `open` as an entry writes it, walked part by part.
struct WrittenPath {
  bool link = false;  // some part of it is a symbolic link
  std::string path;   // without "." parts and extra slashes; spelled as the disk spells it up to the first link, and as written from there
};
// `written` is a full path. `is_link` says whether one path, taken as it is (lstat), is a symbolic link; `on_disk` gives a path that has no link on it as the disk
// spells it (realpath), or empty when it cannot. A link is on the way only when `is_link` says so for some part: a difference in case or a "." is none.
WrittenPath WalkWrittenPath(std::string_view written, const std::function<bool(const std::string&)>& is_link, const std::function<std::string(const std::string&)>& on_disk);

// Why a file or folder that an `open` path would start must not be started, or empty when it may: ProgramSkipReason's ownership rules and words (the owner, who can
// write to it, every folder above it), without the ones about what a `run` executes (no execute bit, no first bytes, and a folder is allowed). The file that declares
// the entry is held to DeclaringFileRefusal, as for a `run`.
//
// One kind of path has fewer folders looked at: an app bundle (a folder named `.app`) whose `real` path is inside one of AppFolders(). The bundle itself is held
// to the rules above. A folder between the app folder and the bundle (/Applications/Utilities) is held to the bundle's own rules, so a sticky bit does not excuse one
// others can write. The app folder and what is above it are not looked at. The same holds for `written_folders` when `written` is inside an app folder
// (/Applications/Safari.app is a link); every other folder on the way keeps the rules of a `run`.
std::string OpenedProgramSkipReason(const OpenedPath& opened, uint32_t user);

// The same for a file inside an app bundle that decides what macOS runs when it opens the bundle `app`: its program, and its Info.plist, which names the program.
// `part` is what to call it ("program"). `real` is where that file is, every link followed, and `file` is what the disk says about it, with the folders above it.
// It has to be a plain file inside the bundle, the person's or root's, that nobody else can write, and so has every folder between it and the bundle. `file.link` is
// set when a link is anywhere on its path inside the bundle, and refuses: whoever can write a folder on the way could point it elsewhere. The folders above the bundle
// are looked at as OpenedProgramSkipReason does.
std::string AppPartSkipReason(std::string_view part, std::string_view app, std::string_view real, const HookFileFacts& file, uint32_t user);

// A location file is checked as a file, but the system opens what it names. A .fileloc names a file or folder, so it is never opened: kFileLocationRefusal says why.
// Every other location file (.webloc, .inetloc and the rest of what macOS calls one) may name a web page or a mail address, and nothing else.
inline constexpr char kFileLocationRefusal[] = "it points at another file; name that file in the entry";
// An alias is followed one step: the program it names must be the program itself or a link to it, never another alias, whose folders could be anyone's.
inline constexpr char kAliasOfAliasRefusal[] = "it is an alias to another alias; name the file it ends at in the entry";
bool IsFileLocation(std::string_view name);      // .fileloc, in any case
bool IsAddressLocation(std::string_view name);   // .webloc or .inetloc, in any case
// Why a location file that holds `address` (its URL key; none when it cannot be read) is not opened, or empty when it may: an http, https or mailto address.
std::string LocationAddressRefusal(const std::optional<std::string>& address);

// The reasons of OpenedProgramSkipReason and of a location file say "it" of the file that was looked at. When a symbolic link or a Finder alias led to that file, "it"
// would read as the link or the alias the entry names, so the reason says what is pointed at: "it points at <target> and others can write to that (chmod go-w)".
// A reason that is not about the file itself (a folder's, which names the folder; the declaring file's) is returned as it is.
std::string PointedAtReason(std::string_view reason, std::string_view target);

// A notice has one line, so a long path in it is cut in the middle: the start and the end are kept, with "…" between, `limit` characters in all.
inline constexpr size_t kNoticePathLimit = 40;
std::string ShortenedPath(std::string_view path, size_t limit = kNoticePathLimit);
// A folder rule's reason ("others can write to the folder <path> (chmod go-w)") with its path shortened the same way; any other reason as it is.
std::string WithShortFolder(std::string_view reason);

// What a program is given (0.5, "The start"): HookEnvironment's list, with CRESCENT_KIND and CRESCENT_ID in place of CRESCENT_EVENT. A name the browser does not have is
// not made up. `id` ends at its first NUL.
std::map<std::string, std::string> ProgramEnvironment(const std::map<std::string, std::string>& browser, std::string_view config_folder, ScriptKind kind, std::string_view id,
                                                      bool linux_desktop);

// ---- Status ----
// config-status.json lists the programs (program_status.h).

// Said for a run whose end could not be read (HookRun::Outcome::kUnknown: waitid failed, or said something that is no end): hooks keep their own words for it.
inline constexpr char kProgramEndUnreadableMessage[] = "the program's end could not be read";

// How a run ended, in words: HookRunText ("exited with 1", "timed out"), except that an end that could not be read says kProgramEndUnreadableMessage.
std::string ProgramEndText(const HookRun& run);

// How one run is told: "printed more than 64 KiB" for a run that printed more than its kind keeps (whatever its exit), else ProgramEndText ("exited with 1", "timed out"),
// and nothing for a run that worked.
std::string ProgramRunText(ScriptKind kind, const HookRun& run, bool over_limit);

}  // namespace crescent::config
