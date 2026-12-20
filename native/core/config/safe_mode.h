// Copyright 2026 Crescent Authors. MIT License.
// Safe mode (docs/plans/v0.2/files-and-rules.md, step 3, PR 3.10): whether this start reads the config folder, the early-exit count, the dialog's
// sentences, and the safeMode object in config-status.json. The browser asks the platform whether Option is held and writes the marker file.
//
// The marker is the one file this module itself reads and writes (`crescent-start-state`, `{"earlyExits": n}`). It is flushed before the call returns, so a
// start that dies a moment later still counts. A link is never followed: reading one would answer for another file, and writing one would change that file.
// It is read through the file layer (native/core/fs/fs.h, ReadOwnRegularFile): opened without blocking, so a pipe put where the marker belongs cannot hang a
// start, and only a regular file of at most kStartStateMaxBytes with one name is read.
//
// C++20, no exceptions. The decision, the count and the sentences need no file system. The marker calls are POSIX; on Windows they report that they did not run.
#pragma once

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace crescent::config {

inline constexpr int kEarlyExitsForSafeMode = 2;  // a start that reads this many (or more) is the early-exit safe-mode start
inline constexpr int kSafeModeResetSeconds = 60;  // running this long, or a clean quit, sets the count back to 0
inline constexpr size_t kStartStateMaxBytes = 256;  // the marker is a few dozen bytes; a larger file is not one
inline constexpr char kStartStateFileName[] = "crescent-start-state";
inline constexpr char kSafeModeFolderError[] = "Safe mode: your config folder is not being read";
inline constexpr char kSafeModeTitle[] = "Crescent started in safe mode";

enum class SafeModeReason { kNone, kSwitch, kOption, kEarlyExits };
const char* SafeModeReasonName(SafeModeReason reason);  // "switch", "option", "early_exits", or ""

// What the browser gathered before it chose. `early_exits` is the count read from the marker, or the count
// `--crescent-safe-mode-early-exits-for-testing` forced. `early_exits_forced` makes that count count even with `--user-data-dir`.
// `normal_restart` is the one-shot switch that Restart Normally passes to the browser it starts: that start is an ordinary one, whatever else is asked.
struct SafeModeInputs {
  bool command_switch = false;      // --crescent-safe-mode
  bool environment = false;         // CRESCENT_SAFE_MODE=1
  bool option_key_held = false;     // Option, macOS, read once at startup
  int early_exits = 0;
  bool has_user_data_dir = false;   // --user-data-dir: the automatic count does not start safe mode
  bool early_exits_forced = false;
  bool normal_restart = false;      // --crescent-normal-restart: the person chose Restart Normally; Option may still be held, and a count may still be high
};

struct SafeModeDecision {
  bool on = false;
  SafeModeReason reason = SafeModeReason::kNone;
};

// A normal restart is never safe mode: it wins over everything below, so that holding Option through the restart, or a count that is still high, cannot bring the
// person back to the dialog they just left. Otherwise the switch (command line or CRESCENT_SAFE_MODE=1) wins, then the Option key, then the early-exit
// count. The count starts safe mode at kEarlyExitsForSafeMode only when there is no --user-data-dir, unless the testing switch forced the count.
SafeModeDecision DecideSafeMode(const SafeModeInputs& inputs);

// The count written at startup. Below the limit it is `read + 1`. At the limit, and above it, it is 0: that start resets the marker.
// A negative read is treated as 0.
int NextEarlyExits(int read);

// The first sentence of the dialog, naming the reason. Empty when safe mode is off.
std::string SafeModeReasonSentence(SafeModeReason reason);

// How many entries the four folders hold. A count of 0 or less is left out of the summary.
struct SkippedCounts {
  int themes = 0;
  int hooks = 0;
  int scripts = 0;
  int modes = 0;
};

// Names first, in the order given, then "3 themes", "2 hooks", "4 scripts", "1 mode" for each count above 0. One theme stays "1 theme".
std::vector<std::string> SkippedSummary(const std::vector<std::string>& names, SkippedCounts counts);

// The names of the folder's top level that the dialog lists. `all` is every name found (hidden names already left out). The files the config folder is read for
// (kSafeModeFirstNames) are always kept, then the others in name order, `limit` names in all; the result is in name order. When some were left out the last item
// is MoreNamesText(how many), so a long folder never hides settings.toml and never looks complete when it is not. `not_collected` is how many more names the folder
// had that the caller did not keep (it stops keeping at some number so that a huge folder costs no memory); they are counted in the tail.
inline constexpr std::array<std::string_view, 9> kSafeModeFirstNames = {"settings.toml", "keybindings.toml", "links.toml", "commands.jsonc", "menus.toml", "rules.toml", "live-folders.toml", "downloads.toml", "layout.toml"};
inline constexpr size_t kSafeModeNameLimit = 64;
// Whether `name` is one of kSafeModeFirstNames. A caller that stops keeping names at some number keeps these whatever the number: a folder can hold only one
// of each, so keeping them costs eight names at most.
bool IsSafeModeFirstName(std::string_view name);
std::vector<std::string> ChooseSkippedNames(std::vector<std::string> all, size_t limit = kSafeModeNameLimit, size_t not_collected = 0);
std::string MoreNamesText(size_t more);  // "and 12 more"

// kLinked: the config folder is itself a link (or sits below one, as the config service counts it), so nothing past it is listed: reading the other side would
// answer for another folder.
enum class SkippedFolder { kUnchosen, kMissing, kPresent, kLinked };

// The dialog's "Not loaded:" block, including that heading. Names are joined by three spaces, then the counts on the next line.
std::string SafeModeListingText(SkippedFolder folder, const std::vector<std::string>& names, SkippedCounts counts);

// config-status.json, only while safe mode is on.
struct SafeModeStatus {
  bool on = false;
  SafeModeReason reason = SafeModeReason::kNone;
  std::vector<std::string> skipped;
  bool operator==(const SafeModeStatus&) const = default;
};
// The object, without the key: {"on": true, "reason": "early_exits", "skipped": ["settings.toml", "3 themes"]}
std::string BuildSafeModeJson(const SafeModeStatus& status);

// ---- The marker file ----

struct StartStateRead {
  bool ok = false;
  int early_exits = 0;
};
// `{"earlyExits": n}` with optional space around the tokens, and an optional trailing newline. Anything else is not ok.
StartStateRead ParseStartState(std::string_view text);
std::string FormatStartState(int early_exits);  // the bytes ParseStartState accepts, ending in a newline

struct StartMarker {
  bool ok = false;
  bool absent = false;  // the file is not there: ok, and early_exits is 0
  int early_exits = 0;
};
// A missing file is absent. A link (to anything), a folder, a pipe or other special file, a file with a second name, a file over kStartStateMaxBytes, or bytes that
// are not the marker are not ok (and not absent). It never waits on a file.
StartMarker ReadStartMarker(const std::string& path);
// Replaces `path` with FormatStartState, flushed to disk before the call returns. A link at `path` is replaced; it is not written through.
bool WriteStartMarker(const std::string& path, int early_exits);
bool ResetStartMarker(const std::string& path);  // writes 0

}  // namespace crescent::config
