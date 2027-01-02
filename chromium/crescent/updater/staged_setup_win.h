// Copyright 2026 Crescent Authors. MIT License.
// The part of a Windows update that runs in setup.exe, Chromium's own installer program (docs/plans/in-app-updater.md, "Windows"). Chromium installs
// a release by unpacking it, which takes most of the time, and putting the files in place, which takes about a second; the in-app updater splits the two:
//
//   setup.exe --crescent-stage=FOLDER   (started by the downloaded installer while the browser runs) unpacks the release into FOLDER, next to the installed
//                                       browser, and leaves a copy of itself there. Nothing that is installed is touched.
//   setup.exe --crescent-apply=FOLDER   (that copy, started by the browser once the release is staged) waits until no Crescent runs from the installed files,
//                                       however long that takes, then runs Chromium's ordinary installation from the unpacked files (its checks, its registry
//                                       entries, its way back when a step fails), and opens the browser again when the person had asked for a restart.
//
// Used by chrome/installer/setup/setup_main.cc (patch 0020) and, for the file names, by updater_install_win.cc.
#ifndef CRESCENT_UPDATER_STAGED_SETUP_WIN_H_
#define CRESCENT_UPDATER_STAGED_SETUP_WIN_H_

#include <string>

#include "base/files/file_path.h"
#include "base/process/process_handle.h"
#include "crescent/updater/updater_policy.h"

namespace crescent::updater {

inline constexpr char kStageSwitch[] = "crescent-stage";
inline constexpr char kApplySwitch[] = "crescent-apply";

// A short file's text without the white space around it; empty when there is none. Reads with the Windows calls, so that it may be used anywhere.
std::string ReadShortFile(const base::FilePath& file);
// The process id a file names, or 0.
base::ProcessId ReadPidFile(const base::FilePath& file);
// Whether `pid` is alive and runs the program `exe`: Windows gives the number of a process that ended to another one.
bool RunsProgram(base::ProcessId pid, const base::FilePath& exe);
// What the staging folder holds, when it was finished.
std::optional<StagedFacts> ReadStagedFacts(const base::FilePath& folder);
// The release that is installed in the folder `application` (its newest version folder with a chrome.dll), by the files the release tools put there.
struct InstalledRelease {
  base::FilePath folder;  // Application\160.0.8195.45; empty when nothing is installed there
  std::string version;
  int64_t build = 0;
};
InstalledRelease FindInstalledRelease(const base::FilePath& application);
// Whether a program runs from the installed files: Windows refuses to open a program or library for writing while one is using it.
bool ApplicationInUse(const base::FilePath& application);

// Whether two version folders hold two different releases. Two releases may share Chromium's version, and with it the folder's name, and even the size of
// every file, which is all that Chromium's installer compares before it decides that there is nothing to do.
bool HoldsAnotherRelease(const base::FilePath& from, const base::FilePath& to);

// --crescent-stage: whether FOLDER is one that the updater made (its name, a real folder, nothing unpacked in it yet).
bool MayStageInto(const base::FilePath& folder);
// After unpacking into FOLDER\source: removes what only the unpacking needed, puts this program beside it, and writes the facts last.
bool FinishStaging(const base::FilePath& folder, const base::FilePath& setup_exe, const std::string& app_id);

// The uninstaller's part: no update that waits for the browser to quit may bring it back. Removes every staging folder in `product` (the folder that holds
// Application), and gives a waiting setup.exe a moment to notice and end.
void RemoveStagedUpdates(const base::FilePath& product);

// --crescent-apply, for the whole run of setup.exe: whatever way it ends, the browser is opened again if the person had asked for that.
class StagedUpdate {
 public:
  // `folder` is the switch's value; empty when setup.exe was started for something else (then nothing here does anything).
  StagedUpdate(const base::FilePath& folder, const base::FilePath& application);
  StagedUpdate(const StagedUpdate&) = delete;
  StagedUpdate& operator=(const StagedUpdate&) = delete;
  ~StagedUpdate();

  bool active() const { return !folder_.empty(); }
  base::FilePath source() const { return folder_.AppendASCII(kStagedSourceDir); }

  // Waits for the browser that staged this update, and then for every other program that runs from the installed files. False when there is nothing to
  // install any more (another browser's update was faster, the browser was uninstalled) or Windows is shutting down (the update stays for the next start).
  bool WaitForTurn();
  // Asked again once this is the only setup.exe at work.
  bool StillDue() const;
  // Also asked then: whether the browser was opened in the meantime. This setup.exe then ends, and the destructor starts one that waits again.
  bool BrowserRuns() const { return ApplicationInUse(application_); }
  // After an installation that failed: whether to try again, after a short pause (a virus scanner that looks into the new files holds them for a moment).
  bool MayTryAgain();
  void set_installed(bool installed) { installed_ = installed; }

 private:
  base::FilePath InFolder(const char* name) const { return folder_.AppendASCII(name); }
  void OpenBrowser();

  base::FilePath folder_;
  const base::FilePath application_;
  bool installed_ = false;
  bool leave_ = false;  // Windows is shutting down: everything stays as it is
  int tries_ = 0;
};

}  // namespace crescent::updater

#endif  // CRESCENT_UPDATER_STAGED_SETUP_WIN_H_
