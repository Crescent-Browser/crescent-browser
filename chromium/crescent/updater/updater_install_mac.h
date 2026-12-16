// Copyright 2026 Crescent Authors. MIT License.
// The macOS half of the updater (docs/plans/in-app-updater.md, "Install"): look at the running app, check and stage a downloaded installer, start the
// swap. Every call that waits for a tool (hdiutil, codesign, ditto) blocks: call it from a thread pool task that may block.
#ifndef CRESCENT_UPDATER_UPDATER_INSTALL_MAC_H_
#define CRESCENT_UPDATER_UPDATER_INSTALL_MAC_H_

#include <string>

#include "base/files/file_path.h"
#include "crescent/updater/updater_policy.h"
#include "native/core/update/updater.h"

namespace crescent::updater {

struct RunningApp {
  base::FilePath bundle;          // /Applications/Crescent Browser.app
  std::string bundle_id;          // com.crescentbrowser.macos
  std::string version;            // CFBundleShortVersionString: 0.1.1
  std::string update_build;       // CrescentUpdateBuild in Info.plist, when the release tool writes one (empty today)
  std::string architecture;       // "arm64" or "x64"
  std::string os_version;         // "26.1.2"
};
// Main thread, any time.
RunningApp DescribeRunningApp();

struct StageResult {
  enum class Outcome { kStaged, kOpenInstaller, kFailed } outcome = Outcome::kFailed;
  base::FilePath staged_app;  // kStaged: the verified copy, next to the running app
  base::FilePath dmg;         // kOpenInstaller: the verified installer, left for the person to open
  update::ErrorKind error = update::ErrorKind::kInstallFailed;
  std::string detail;
};
// Mounts `dmg` read-only (nobrowse, no autoopen) at a private mount point, checks the app inside (codesign --verify --deep --strict with the
// team and identifier, the Info.plist's identifier and version), and, when `in_place`, copies it with ditto next to `running` and checks the
// copy too. Always unmounts. With `in_place` false the verified installer is left in place for the person to open (kOpenInstaller).
StageResult StageInstaller(const base::FilePath& dmg, const Expectation& expectation, const base::FilePath& running, bool in_place);

// Whether the folder holding `running` lets this user replace it: the folder is writable and the bundle is not a translocated or mounted copy.
bool CanReplaceInPlace(const base::FilePath& running);

// Writes the swap script to a private folder and starts it detached: it waits for this process to quit, then swaps `staged` in for `running`.
// False when it could not be started (nothing was changed).
bool StartSwap(const base::FilePath& running, const base::FilePath& staged);

// At launch: removes staging folders (".CrescentUpdate-*") left next to the running app by an earlier run, and old installers in the temp folder.
void RemoveStaleStaging(const base::FilePath& running);

// "0.1.1 \u00B7 Chromium 160.0.8171.0 (Official Build) dev (arm64)": the About page's version line with the app's own version in front. The
// Chromium line alone when the app has no version.
std::u16string AboutVersionText(const std::u16string& chromium_version);

// Shows the installer in Finder (opens the disk image): the fallback when the app's folder is not writable.
void OpenInstaller(const base::FilePath& dmg);

}  // namespace crescent::updater

#endif  // CRESCENT_UPDATER_UPDATER_INSTALL_MAC_H_
