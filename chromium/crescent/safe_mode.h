// Copyright 2026 Crescent Authors. MIT License.
// Safe mode in the browser (native/core/config/safe_mode.h has the decision). One start reads the marker, decides, and either uses the config folder or leaves it unread.
#ifndef CRESCENT_SAFE_MODE_H_
#define CRESCENT_SAFE_MODE_H_

#include <optional>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/threading/platform_thread.h"
#include "base/time/time.h"
#include "native/core/config/safe_mode.h"

class BrowserWindowInterface;
class PrefService;

namespace base {
class Environment;
}

namespace crescent {

// --crescent-safe-mode, and CRESCENT_SAFE_MODE=1 (only the value 1). The testing switch forces the early-exit count, including for a copy with --user-data-dir.
inline constexpr char kSafeModeSwitch[] = "crescent-safe-mode";
inline constexpr char kSafeModeEarlyExitsSwitch[] = "crescent-safe-mode-early-exits-for-testing";
inline constexpr char kSafeModeEnvironment[] = "CRESCENT_SAFE_MODE";
// Chromium's environment reader takes the other case of a name as the same variable (crescent_safe_mode); setting and removing a variable do not. The one reader
// below checks both, so the two spellings cannot disagree. Nothing in this browser removes the variable from the running process: changing the environment of a
// process with many threads is unsafe (base/environment.h). The switch below is what keeps a restart from reading it.
inline constexpr char kSafeModeEnvironmentLowercase[] = "crescent_safe_mode";
// Restart Normally passes this to the browser it starts: that start is ordinary, whatever else is asked, Option still held included. The browser that reads it
// takes it off its own command line at once, so a later restart (an update, a relaunch) does not carry it on. The one exception is a process that still sees
// CRESCENT_SAFE_MODE=1 (a relaunch on Linux and Windows hands its environment on; macOS starts the new process through Launch Services, with a fresh one): that
// process cannot remove the variable, so it keeps the switch, and its own relaunch gives the same answer.
inline constexpr char kNormalRestartSwitch[] = "crescent-normal-restart";
inline constexpr int kSafeModePillViewID = 2201;

// Whether CRESCENT_SAFE_MODE=1 is set, in either spelling. Read only.
bool SafeModeEnvironmentRequested(base::Environment* environment);

// Chromium's count of what it found of its record of the last run (CleanExitBeacon), and the value for "it was there and could be read" (metrics::BeaconFileState::kReadable;
// crash_note.cc checks that it is the same).
inline constexpr char kLastRunRecordHistogram[] = "Variations.ExtendedSafeMode.BeaconFileStateAtStartup";
inline constexpr int kLastRunRecordRead = 0;

// What this run decided. Empty, and on false, until BeginSafeMode.
struct SafeModeSession {
  bool on = false;
  config::SafeModeReason reason = config::SafeModeReason::kNone;
  std::string sentence;
  std::string listing;
  std::vector<std::string> skipped;
  base::FilePath revealed_folder;  // the folder that was not read; empty when none could be chosen
  // The starts in a row that ended early before this one, for the crash note (crash_note.h). None when they are not counted (--user-data-dir) or could not be read.
  std::optional<int> early_exits;
  // Whether Chromium could read its record of the last run, for the crash note: without one it takes that run for a clean one. Read once, here at the start: later Chromium
  // moves its counts from one place to another on a thread of its own, and one can be missing for a moment.
  bool last_run_on_record = false;
};
const SafeModeSession& SafeModeNow();

// Reads the marker in `user_data_dir`, decides, writes the next count and flushes it, and lists `config_folder` when safe mode is on (names and counts only). A
// start with --user-data-dir neither reads nor writes the marker (the testing switch brings it back), so a copy's starts never count against the folder that
// the person's own browser uses.
void BeginSafeMode(const base::FilePath& user_data_dir, const base::FilePath& config_folder, bool folder_ok);
// The shutdown is really happening (ConfigService::StopBrowserService calls this after the message loop has ended and before Chromium reads the command line it
// restarts with): stop the 60-second timer, set the count back to 0 before the process exits, and, when Restart Normally was asked for and has not been cancelled,
// make the command line ordinary (see RequestNormalRestart).
void EndSafeModeRun();

base::FilePath StartStateFile(const base::FilePath& user_data_dir);

// Restart Normally, in two steps. A restart can be cancelled after it was asked for: a page's beforeunload prompt answered "Stay" makes Chromium clear its restart
// preference and carry on. So asking changes nothing in this process (not the command line, the marker or the timer); it records the request and watches
// `restart_pref` (prefs::kRestartLastSessionOnShutdown, which chrome::AttemptRestart sets in `local_state`). A cancel clears that preference, and the watcher
// forgets the request. If it is still there when the shutdown happens, EndSafeModeRun takes the safe-mode switches and kSafeModeEarlyExitsSwitch off the command
// line and puts kNormalRestartSwitch on it once (Chromium builds the new process's command line from this one), so the next process is an ordinary start even
// with Option held. Call this before chrome::AttemptRestart. A null `local_state` leaves nothing to watch: the request then stands until the shutdown.
void RequestNormalRestart(PrefService* local_state, const char* restart_pref);
// The restart was cancelled: forget the request. The watcher calls this; it is public for tests.
void CancelNormalRestart();
bool NormalRestartRequested();

void SetSafeModeResetDelayForTesting(base::TimeDelta delay);
// The thread that last ran the timer's reset of the count (kInvalidThreadId until one has). It is never the thread that fired the timer: a write that is flushed
// to disk does not belong on the UI thread.
base::PlatformThreadId SafeModeTimerResetThreadForTesting();
// The run the last start began, and the timer's reset for a given run, made now on this thread (a reset queued before a clean quit).
int SafeModeMarkerRunForTesting();
void SafeModeResetForTesting(const base::FilePath& marker, int run);
void SetOptionKeyHeldForTesting(std::optional<bool> held);
// The Option key as the platform reports it, before the testing override.
bool PlatformOptionKeyHeld();

// What "Open Config Folder" finds. It looks and writes nothing: a folder that is not there is not made, since an unread folder is what safe mode is about.
struct ConfigFolderReveal {
  bool exists = false;
  std::string notice;  // when !exists: the sentence for the person
};
// May block (it asks the file system), so not for the UI thread.
ConfigFolderReveal CheckConfigFolderToReveal(const base::FilePath& folder);

// The config folder is a link, or one of the folders between the home folder and it is (links above the home folder, such as macOS's /var, do not count). A
// link here is a symbolic link, and on Windows also a junction (base::IsLink reports both). The config service uses this too, to refuse writes, and safe mode to
// list nothing past a link: one answer for both.
bool ConfigFolderIsLinked(const base::FilePath& folder, const base::FilePath& home);

void ShowSafeModeDialog(BrowserWindowInterface* window);
// Shows the dialog once per run, from the first normal window that is up. It does not depend on the Profile (a Profile whose Spaces are unusable needs it most).
void MaybeShowSafeModeDialog(BrowserWindowInterface* window);
// Reveals the folder safe mode did not read, when it is there; says so in a small dialog when it is not. Never creates it.
void RevealSkippedConfigFolder(BrowserWindowInterface* window);

}  // namespace crescent

#endif  // CRESCENT_SAFE_MODE_H_
