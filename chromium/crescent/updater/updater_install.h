// Copyright 2026 Crescent Authors. MIT License.
// The half of the updater that each platform has its own of (docs/plans/in-app-updater.md, "Install" and "Windows"): look at the running app, check and
// stage a downloaded installer, start the helper that installs it. updater_install_mac.mm and updater_install_win.cc. Everything here but
// DescribeRunningApp and AboutVersionText blocks (tools, file I/O): call it from a thread pool task with base::MayBlock() and
// base::WithBaseSyncPrimitives().
//
// The comments describe macOS. On Windows the "bundle" is the folder Application of the installed browser, the identifier is the application id
// ("CrescentBrowser.Crescent"; empty for a copy that was not installed), the installer is the release's .exe, and the swap helper is that release's own
// setup.exe (staged_setup_win.h), which needs no signature check again: the whole installer was checked against the signed manifest.
#ifndef CRESCENT_UPDATER_UPDATER_INSTALL_H_
#define CRESCENT_UPDATER_UPDATER_INSTALL_H_

#include <atomic>
#include <memory>
#include <optional>
#include <string>

#include "base/files/file_path.h"
#include "crescent/updater/updater_policy.h"
#include "native/core/update/updater.h"

namespace crescent::updater {

struct RunningApp {
  base::FilePath bundle;          // /Applications/Crescent Browser.app
  std::string bundle_id;          // com.crescentbrowser.macos
  std::string version;            // CFBundleShortVersionString: 0.1.1
  int64_t update_build = 0;       // CrescentUpdateBuild in Info.plist (an integer the release tool writes before the app is signed); 0 when absent
  std::string architecture;       // "arm64" or "x64"
  std::string os_version;         // "26.1.2"
};
// Main thread, any time.
RunningApp DescribeRunningApp();

// Set to true to stop a staging that runs on a thread pool task: the tool in flight is ended and the disk image is unmounted.
using CancelFlag = std::shared_ptr<std::atomic<bool>>;

struct StageResult {
  enum class Outcome { kStaged, kOpenInstaller, kFailed } outcome = Outcome::kFailed;
  base::FilePath staged_app;  // kStaged: the verified copy, in a staging folder next to the running app
  base::FilePath dmg;         // kOpenInstaller: the verified installer, left for the person to open
  update::ErrorKind error = update::ErrorKind::kInstallFailed;
  std::string detail;
};
// Mounts `dmg` read-only (nobrowse, no autoopen) at a private mount point, checks the app inside (a real folder, not a link; Info.plist identifier and
// version; codesign --verify --deep --strict with the team and identifier), and, when the folder holding `running` is writable, copies it with ditto into
// a new uniquely named staging folder there and checks the copy too (codesign again and, for the release, `spctl --assess` for notarization and
// revocation). Always unmounts. When the folder is not writable the verified installer is left in place for the person to open (kOpenInstaller). Every
// tool has a time limit; `cancel` ends it early.
StageResult StageInstaller(const base::FilePath& dmg, const Expectation& expectation, const base::FilePath& running, const CancelFlag& cancel);

// Writes the swap script to a private folder and starts it detached (docs/plans/in-app-updater.md, "The swap"): it waits for this process to exit, however
// it exits, then swaps `staged` in for `running` after checking `requirement` (swap_app.sh) and, only if the relaunch request exists, opens the new
// app. False when it could not be started (nothing was changed).
bool StartSwapHelper(const base::FilePath& running, const base::FilePath& staged, const std::string& requirement);
// "Restart to update" asks the helper to open the new app after the swap (creates the request file in the staging folder); a quit that is called off
// takes the request back. Exactly one of them is in force when the process exits.
bool RequestRelaunch(const base::FilePath& staged, const std::string& switches_text);
void CancelRelaunch(const base::FilePath& staged);

// An update an earlier run staged next to the running app, whose helper now waits for this browser to quit (the app was opened again between that run's quit
// and the swap; on Windows also one whose helper ended with a shutdown of the PC, which is started again): the staging folder names this process in .staging.pid, and the app in it has this app's identifier and a newer version. Nothing when there
// is none. Off the main thread. The helper checks the signature again before the swap.
struct PendingUpdate {
  base::FilePath staged_app;
  std::string version;
};
// (Windows: another Crescent, with a user data folder of its own, may run from the same files; the update of a browser that still runs is left to it.)
std::optional<PendingUpdate> FindPendingUpdate(const base::FilePath& running, const std::string& bundle_id, const std::string& running_version);

// At launch: removes staging folders (".CrescentUpdate-*") left next to the running app by an earlier run, unless a process named in the folder's
// .swap.pid or .staging.pid is still alive (another instance, or a swap that is pending), and download folders ("CrescentUpdate..." in the temporary folder) whose owner process is gone: a disk image still mounted in one is detached at once (a folder without an owner file goes by age).
void RemoveStaleStaging(const base::FilePath& running);

// "0.1.1 · Chromium 160.0.8171.0 (Official Build) dev (arm64)": the About page's version line with the app's own version in front. The
// Chromium line alone when the app has no version.
std::u16string AboutVersionText(const std::u16string& chromium_version);

// Shows the installer in Finder (opens the disk image): the fallback when the app's folder is not writable. Main thread.
void OpenInstaller(const base::FilePath& dmg);

}  // namespace crescent::updater

#endif  // CRESCENT_UPDATER_UPDATER_INSTALL_H_
