// Copyright 2026 Crescent Authors. MIT License.
// The rules of hooks (issue #279, PR 6): scripts in the person's config folder that Crescent runs when something happens in the browser.
//
//   hooks/<event>      one executable file
//   hooks/<event>.d/*  every executable file in the folder, run one after another in byte order of their names (after hooks/<event>)
//
// Everything here is a decision that needs no file system, no clock and no browser: the events and their arguments, which files count and why one does not,
// the order, who may fire an event, what a real change is, the debounce and queue rules, and what config-status.json and Settings say about it. The browser
// half (chromium/crescent/hook_*) gathers the file facts, starts the processes and waits for them.
//
// The file checks guard against other users and other accounts of this computer: nobody else may be able to change what is run. They do not guard against
// programs already running as the person, which can edit hooks anyway.
//
// C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace crescent::config {

// ---- Events ----

enum class HookEvent { kSpaceSwitched, kThemeChanged, kDownloadFinished, kProfileSwitched, kPostUpdate, kThemedWritten };
inline constexpr HookEvent kHookEvents[] = {HookEvent::kSpaceSwitched, HookEvent::kThemeChanged, HookEvent::kDownloadFinished, HookEvent::kProfileSwitched,
                                            HookEvent::kPostUpdate,    HookEvent::kThemedWritten};
// "space-switched", "theme-changed", "download-finished", "profile-switched", "post-update", "themed-written"
const char* HookEventName(HookEvent event);
inline constexpr char kHooksFolderName[] = "hooks";
std::string HookEventFolderName(HookEvent event);  // "<event>.d"

// One thing that happened: the event and the arguments its hooks get. Arguments never hold page content, addresses or titles.
struct HookInvocation {
  HookEvent event = HookEvent::kPostUpdate;
  std::vector<std::string> arguments;
  bool operator==(const HookInvocation&) const = default;
};
// An argument ends at its first NUL byte (a program's arguments cannot hold one).
HookInvocation SpaceSwitchedHook(std::string_view space_name, std::string_view space_id);  // <space name> <space id>
HookInvocation ThemeChangedHook(std::string_view theme_name, std::string_view colour_mode);  // <theme name> <colour mode>
HookInvocation DownloadFinishedHook(std::string_view file_path);                            // <full path of the finished file>
HookInvocation ProfileSwitchedHook(std::string_view profile_name);                          // <profile name>
HookInvocation PostUpdateHook(std::string_view previous_version, std::string_view new_version);
// A pass of the theme templates wrote at least one file (themed.h): <the full path of each file it wrote>... outputs first, then targets, at most 128. Not a state event.
HookInvocation ThemedWrittenHook(const std::vector<std::string>& file_paths);
// At a start: `recorded` is the version written at the last start (none on a first install), `current` this build's, and `current_is_newer` whether the caller's
// version comparison says `current` is greater. The post-update event only then: a downgrade, or a version that cannot be compared, runs nothing.
std::optional<HookInvocation> PostUpdateAtStart(const std::optional<std::string>& recorded, std::string_view current, bool current_is_newer);

// ---- Who may fire, and what counts ----

// Where an event comes from. kBrowser: the browser itself (post-update). Private and guest windows never fire a hook.
enum class HookProfile { kBrowser, kRegular, kPrivate, kGuest };
bool HookMayFire(HookProfile profile);

// The three state events say what the front normal window shows (never a private or guest window). Only the latest state matters to their hooks.
bool IsStateHookEvent(HookEvent event);  // space-switched, theme-changed, profile-switched

// What the front normal window shows. A part with an empty key (`profile_key`, `space_id`, `theme`) is not known and is not compared.
struct HookFrontState {
  std::string profile_key, profile_name;
  std::string space_id, space_name;  // the same id in another Profile is another Space
  std::string theme, colour_mode;
};

// One "last reported" value for each state event. The first value seen is only remembered, and so is everything seen while `quiet` (a startup restore).
class HookFrontTracker {
 public:
  // Remembers `state`; returns the events that fire for what changed.
  std::vector<HookInvocation> Note(const HookFrontState& state, bool quiet);

 private:
  std::optional<std::string> profile_, space_, theme_;
};

// ---- Which files run ----

enum class HookFileType { kRegular, kFolder, kOther, kBrokenLink, kUnreadable };

// One folder above a hook, or above the file a linked hook points to.
struct HookFolderFacts {
  std::string path;
  uint32_t owner = 0;
  uint32_t mode = 0;          // POSIX permission bits, the sticky bit (01000) included
  bool acl_writable = false;  // an access list lets someone other than the owner write to it
};
// Why a chain of folders lets someone else change what is run, or empty: every folder must belong to `user` or to root and must not be writable by group or
// others. A root-owned folder with the sticky bit (like /tmp) may be writable: only the owner of a file in it can replace that file.
std::string HookFolderSkipReason(const std::vector<HookFolderFacts>& folders, uint32_t user);

// What the file system says about one entry (the caller gathers it). For a symbolic link, everything but `link` is about the target.
struct HookFileFacts {
  HookFileType type = HookFileType::kRegular;
  bool link = false;
  uint32_t owner = 0;
  uint32_t mode = 0;                     // POSIX permission bits
  bool acl_writable = false;             // an access list lets someone other than the owner write to it
  bool readable = true;                  // the user can open it to read
  std::vector<HookFolderFacts> folders;  // every folder up to / of the hook, and of a link's target
  std::string head;                      // the file's first bytes (4 are enough)
};

// Names that are not looked at at all: the file a file manager leaves in every folder it shows.
bool IsIgnoredHookName(std::string_view name);
// Why a name does not count (a dot file, an editor's backup, a ".disabled" file), or empty.
std::string HookNameSkipReason(std::string_view name);
// Whether the first bytes are those of something that runs without a shell: "#!", or a compiled program.
bool LooksLikeProgram(std::string_view head);
// The same for Linux ("#!" or ELF), checked in the new process just before it runs the file: it allocates nothing and calls nothing.
bool StartsLikeLinuxProgram(const char* head, size_t size);
// Why this entry must not run, or empty when it may. `user` is the user the browser runs as.
std::string HookSkipReason(std::string_view name, const HookFileFacts& facts, uint32_t user);
// The order the files of an <event>.d folder run in: byte order of their names.
void SortHookNames(std::vector<std::string>* names);
// At most this many files of one <event>.d folder are looked at; the rest are only counted.
inline constexpr size_t kMaxHooksPerEvent = 64;

// The names a hook inherits from the browser's own environment, when the browser has them; with CRESCENT_CONFIG_DIR and CRESCENT_EVENT they are its whole
// environment. The second list is added on Linux: what a script needs to reach the desktop session.
inline constexpr const char* kInheritedHookEnvironment[] = {"HOME", "PATH", "LANG", "LC_ALL", "LC_CTYPE", "USER", "LOGNAME", "SHELL", "TMPDIR"};
inline constexpr const char* kInheritedLinuxHookEnvironment[] = {"XDG_RUNTIME_DIR",  "DBUS_SESSION_BUS_ADDRESS", "DISPLAY", "WAYLAND_DISPLAY",
                                                                 "XDG_SESSION_TYPE", "XDG_CURRENT_DESKTOP",      "HYPRLAND_INSTANCE_SIGNATURE"};
std::map<std::string, std::string> HookEnvironment(const std::map<std::string, std::string>& browser, std::string_view config_folder, HookEvent event,
                                                   bool linux_desktop);
// What a hook and a program (program_rules.h) get alike: the names above that the browser has, and CRESCENT_CONFIG_DIR. HookEnvironment adds CRESCENT_EVENT to it.
std::map<std::string, std::string> InheritedProgramEnvironment(const std::map<std::string, std::string>& browser, std::string_view config_folder, bool linux_desktop);

// ---- Debounce ----

inline constexpr int64_t kHookDebounceMs = 500;
inline constexpr int64_t kHookMaxWaitMs = 2000;
// A state event fired again within the window replaces the one that waits and starts the window again, but never beyond `max_wait_ms` after the first fire of
// the burst, so a steady stream still runs. Other events (download-finished) are due at once and each is kept.
class HookDebouncer {
 public:
  explicit HookDebouncer(int64_t window_ms = kHookDebounceMs, int64_t max_wait_ms = kHookMaxWaitMs) : window_ms_(window_ms), max_wait_ms_(max_wait_ms) {}
  void Fire(HookInvocation invocation, int64_t now_ms);
  // The events whose time has come, oldest first; they are forgotten.
  std::vector<HookInvocation> TakeDue(int64_t now_ms);
  std::optional<int64_t> NextDue() const;

 private:
  struct Waiting {
    int64_t first_ms;
    int64_t due_ms;
    HookInvocation invocation;
  };
  int64_t window_ms_;
  int64_t max_wait_ms_;
  std::vector<Waiting> waiting_;
};

// ---- Queue ----

inline constexpr size_t kMaxRunningHooks = 4;
inline constexpr size_t kMaxWaitingHooks = 32;
// At most four hooks run at once. The runs of one firing (an event's <event> and <event>.d files) go one after another, in the order they were added.
// A state event has one firing under way at a time and one that waits: the latest, which takes the place of an older one that has not started. Other firings do
// not wait for each other, and at most 32 of their runs wait.
class HookQueue {
 public:
  // A run of an event that is not a state event. False: 32 already wait and this one, the newest, is dropped.
  bool Add(uint64_t run, uint64_t firing);
  // The runs of one firing of a state event; never dropped. Returns the runs of an older firing that they replaced.
  std::vector<uint64_t> AddState(HookEvent event, uint64_t firing, const std::vector<uint64_t>& runs);
  // The next run to start now, if any.
  std::optional<uint64_t> Start();
  void Done(uint64_t run);
  size_t running() const { return running_.size(); }
  size_t waiting() const { return waiting_.size(); }

 private:
  struct Item {
    uint64_t run;
    uint64_t firing;
    std::optional<HookEvent> state;
  };
  std::deque<Item> waiting_;
  std::map<uint64_t, Item> running_;       // by run
  std::map<HookEvent, uint64_t> active_;   // the firing of a state event that has started and not ended
};

// ---- Output, results and status ----

// The last non-empty line of a hook's output, at most `max_bytes` of its end.
std::string LastOutputLine(std::string_view output, size_t max_bytes = 500);
// The last `max_lines` lines, for the log.
std::string LastOutputLines(std::string_view output, size_t max_lines = 5, size_t max_bytes = 2000);

struct HookRun {
  enum class Outcome { kExited, kTimedOut, kSignalled, kNotStarted, kUnknown };
  Outcome outcome = Outcome::kExited;
  int code = 0;  // the exit code (kExited) or the signal (kSignalled)
  std::string time;  // when it ended, ISO 8601
  std::string last_error_line;
  bool failed() const { return outcome != Outcome::kExited || code != 0; }
  bool operator==(const HookRun&) const = default;
};
std::string HookRunText(const HookRun& run);  // "exited with 1", "timed out", "was stopped by signal 9", "could not be started"

struct HookEntry {
  std::string path;     // under hooks/: "<event>" or "<event>.d/<name>"
  std::string skipped;  // why it does not run; empty when it does
  std::optional<HookRun> last_run;
  bool operator==(const HookEntry&) const = default;
};
struct HookEventStatus {
  HookEvent event = HookEvent::kPostUpdate;
  std::vector<HookEntry> hooks;  // in the order they run
  size_t more = 0;               // files beyond kMaxHooksPerEvent
  bool operator==(const HookEventStatus&) const = default;
};
struct HooksStatus {
  bool supported = true;
  bool folder_exists = false;  // there is a hooks folder
  std::vector<HookEventStatus> events;
  bool operator==(const HooksStatus&) const = default;
};
inline constexpr char kHooksUnsupportedMessage[] = "hooks run on macOS and Linux for now";

// The name a hook is shown by: "<event>" or "<event>/<name>".
std::string HookLabel(std::string_view path);
// The one line Settings shows: the first hook whose last run failed, else the first one that is skipped ("hooks: download-finished/notify.sh exited with 1"),
// with "(and N more)". Empty when there is nothing to say.
std::string HooksStatusLine(const HooksStatus& status);
// The value of "hooks" in config-status.json, indented to sit in that document.
std::string BuildHooksJson(const HooksStatus& status);

}  // namespace crescent::config
