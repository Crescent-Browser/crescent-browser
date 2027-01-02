// Copyright 2026 Crescent Authors. MIT License.
// The Windows half of the updater (updater_install.h; docs/plans/in-app-updater.md, "Windows"). The release is installed per user, in
// %LOCALAPPDATA%\Crescent\Application, by Chromium's own installer; the work it does is in setup.exe (staged_setup_win.h).
#include "crescent/updater/updater_install.h"

#include <windows.h>

#include <shellapi.h>

#include <optional>
#include <string>
#include <utility>

#include "base/command_line.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/logging.h"
#include "base/path_service.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/system/sys_info.h"
#include "base/time/time.h"
#include "base/win/scoped_handle.h"
#include "build/build_config.h"
#include "chrome/install_static/install_util.h"
#include "crescent/updater/staged_setup_win.h"
#include "native/core/update/version.h"

namespace crescent::updater {

namespace {

constexpr wchar_t kBrowserExe[] = L"chrome.exe";
constexpr base::TimeDelta kUnpackTimeout = base::Minutes(20);
// The unpacked browser, the archive it comes out of, and what the installation moves aside, with room to spare.
constexpr int64_t kNeededSpace = int64_t{2} * 1024 * 1024 * 1024;
constexpr base::TimeDelta kStaleAfter = base::Hours(1);

StageResult Failed(update::ErrorKind error, std::string detail) {
  StageResult result;
  result.error = error;
  result.detail = std::move(detail);
  return result;
}

bool HelperRuns(const base::FilePath& folder) {
  return RunsProgram(ReadPidFile(folder.AppendASCII(kSwapPidFile)), folder.AppendASCII(kStagedSetup));
}

// A job that ends every process in it with this browser's handle to it: an installer that is still unpacking does not outlive the browser.
base::win::ScopedHandle NewJob() {
  base::win::ScopedHandle job(::CreateJobObjectW(nullptr, nullptr));
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  if (!job.is_valid() || !::SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits))) return base::win::ScopedHandle();
  return job;
}

bool IsRealFolder(const base::FilePath& path) {
  const DWORD attributes = ::GetFileAttributesW(path.value().c_str());
  return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

// Starts the staged release's setup.exe, which waits for this browser to quit.
bool StartHelper(const base::FilePath& folder) {
  base::WriteFile(folder.AppendASCII(kStagingPidFile), base::NumberToString(base::GetCurrentProcId()));
  base::CommandLine command(folder.AppendASCII(kStagedSetup));
  command.AppendSwitchPath(kApplySwitch, folder);
  command.AppendSwitch("verbose-logging");  // (%TEMP%\chromium_installer.log, which Chromium's installer keeps small)
  base::LaunchOptions options;
  options.current_directory = folder;  // (not a folder that it is going to move)
  options.feedback_cursor_off = true;
  // It outlives this browser, also where the browser runs in a job that ends with it, if that job lets it.
  options.force_breakaway_from_job_ = true;
  base::Process process = base::LaunchProcess(command, options);
  if (!process.IsValid()) {
    options.force_breakaway_from_job_ = false;
    process = base::LaunchProcess(command, options);
  }
  if (!process.IsValid()) return false;
  int exit_code = 0;
  return !process.WaitForExitWithTimeout(base::Milliseconds(500), &exit_code);  // it runs on: it waits
}

}  // namespace

RunningApp DescribeRunningApp() {
  RunningApp app;
  base::FilePath version_folder;
  base::PathService::Get(base::DIR_EXE, &app.bundle);
  base::PathService::Get(base::DIR_MODULE, &version_folder);
  // An installed browser runs Application\chrome.exe with its libraries in Application\<version>, where its installer lies too. Any other copy (a build
  // folder) has no identity here: it never updates itself.
  if (version_folder.DirName() == app.bundle && ::GetFileAttributesW(version_folder.Append(L"Installer\\setup.exe").value().c_str()) != INVALID_FILE_ATTRIBUTES) {
    app.bundle_id = base::WideToUTF8(install_static::GetBaseAppId());
  }
  app.version = ReadShortFile(version_folder.AppendASCII(kReleaseVersionFile));
  app.update_build = ParseBuildNumber(ReadShortFile(version_folder.AppendASCII(kReleaseBuildFile)));
#if defined(ARCH_CPU_ARM64)
  app.architecture = "arm64";
#else
  app.architecture = "x64";  // (also under emulation on an ARM computer: what was installed is what is updated)
#endif
  // A manifest's system version has parts of at most three digits (docs/releases.md): "10.0" for Windows 10 and 11, without the build number.
  int32_t major = 0, minor = 0, bugfix = 0;
  base::SysInfo::OperatingSystemVersionNumbers(&major, &minor, &bugfix);
  app.os_version = base::NumberToString(major) + "." + base::NumberToString(minor);
  return app;
}

StageResult StageInstaller(const base::FilePath& installer, const Expectation& expectation, const base::FilePath& running, const CancelFlag& cancel) {
  if (expectation.bundle_id.empty()) return Failed(update::ErrorKind::kInstallFailed, "this copy was not installed by its installer");
  const base::FilePath product = running.DirName();
  const std::optional<int64_t> free_space = base::SysInfo::AmountOfFreeDiskSpace(product);
  if (free_space && *free_space < kNeededSpace) return Failed(update::ErrorKind::kInstallFailed, "there is not enough free disk space: it needs 2 GB");
  // Next to the installed browser, on its volume: putting the files in place is then a rename.
  base::FilePath folder;
  if (!base::CreateTemporaryDirInDir(product, base::UTF8ToWide(kStagingPrefix), &folder)) {
    return Failed(update::ErrorKind::kInstallFailed, "could not make a folder next to the browser");
  }
  const auto discard = [&folder](StageResult result) {
    base::DeletePathRecursively(folder);
    return result;
  };
  base::WriteFile(folder.AppendASCII(kStagingPidFile), base::NumberToString(base::GetCurrentProcId()));

  base::win::ScopedHandle job = NewJob();
  if (!job.is_valid()) return discard(Failed(update::ErrorKind::kInstallFailed, "could not prepare the installer"));
  base::CommandLine command(installer);
  command.AppendSwitchPath(kStageSwitch, folder);
  command.AppendSwitch("verbose-logging");
  base::LaunchOptions options;
  options.start_hidden = true;
  options.feedback_cursor_off = true;
  options.job_handle = job.get();
  options.current_directory = installer.DirName();
  const base::Process process = base::LaunchProcess(command, options);
  if (!process.IsValid()) return discard(Failed(update::ErrorKind::kInstallFailed, "Windows did not start the installer"));
  const base::TimeTicks deadline = base::TimeTicks::Now() + kUnpackTimeout;
  int exit_code = -1;
  bool finished = false;
  while (!finished && !(cancel && cancel->load()) && base::TimeTicks::Now() < deadline) {
    finished = process.WaitForExitWithTimeout(base::Milliseconds(200), &exit_code);
  }
  if (!finished) {
    ::TerminateJobObject(job.get(), 1);
    process.WaitForExitWithTimeout(base::Seconds(5), &exit_code);
    return discard(Failed(update::ErrorKind::kInstallFailed, cancel && cancel->load() ? "stopped" : "unpacking took too long"));
  }
  if (exit_code != 0) {
    return discard(Failed(update::ErrorKind::kInstallFailed, "the installer could not unpack the release, code " + base::NumberToString(exit_code)));
  }
  const auto facts = ReadStagedFacts(folder);
  if (!facts) return discard(Failed(update::ErrorKind::kVerifyFailed, "the installer left no release"));
  if (auto wrong = CheckApp({facts->app_id, facts->version}, expectation)) return discard(Failed(update::ErrorKind::kVerifyFailed, *wrong));
  StageResult result;
  result.outcome = StageResult::Outcome::kStaged;
  result.staged_app = folder.AppendASCII(kStagedSourceDir);
  return result;
}

bool StartSwapHelper(const base::FilePath& running, const base::FilePath& staged, const std::string& /*requirement*/) {
  return staged.DirName().DirName() == running.DirName() && StartHelper(staged.DirName());
}

bool RequestRelaunch(const base::FilePath& staged, const std::string& switches_text) {
  const base::FilePath folder = staged.DirName();
  if (!ReadStagedFacts(folder)) return false;  // (installed by hand meanwhile, or removed: nobody would open the browser again)
  if (!HelperRuns(folder) && !StartHelper(folder)) return false;  // (ended by someone: without it the browser would quit and not come back)
  // The browser that has the person's attention lets its helper pass that on to the browser it opens.
  ::AllowSetForegroundWindow(ReadPidFile(folder.AppendASCII(kSwapPidFile)));
  return base::WriteFile(folder.AppendASCII(kRelaunchFile), switches_text);
}

void CancelRelaunch(const base::FilePath& staged) { base::DeleteFile(staged.DirName().AppendASCII(kRelaunchFile)); }

std::optional<PendingUpdate> FindPendingUpdate(const base::FilePath& running, const std::string& bundle_id, const std::string& running_version) {
  if (bundle_id.empty()) return std::nullopt;
  const base::FilePath browser = running.Append(kBrowserExe);
  const InstalledRelease installed = FindInstalledRelease(running);
  base::FileEnumerator folders(running.DirName(), /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath path = folders.Next(); !path.empty(); path = folders.Next()) {
    if (!IsStagingFolderName(path.BaseName().MaybeAsASCII()) || !IsRealFolder(path)) continue;
    const auto facts = ReadStagedFacts(path);
    if (!facts || facts->app_id != bundle_id || !StagedIsNewer(*facts, running_version, installed.build)) continue;
    const base::ProcessId owner = ReadPidFile(path.AppendASCII(kStagingPidFile));
    if (owner != base::GetCurrentProcId() && RunsProgram(owner, browser)) continue;  // another running browser's own
    if (HelperRuns(path)) {
      base::WriteFile(path.AppendASCII(kStagingPidFile), base::NumberToString(base::GetCurrentProcId()));  // the helper waits for this browser now
    } else if (!StartHelper(path)) {
      continue;
    }
    return PendingUpdate{path.AppendASCII(kStagedSourceDir), facts->version};
  }
  return std::nullopt;
}

void RemoveStaleStaging(const base::FilePath& running) {
  const base::FilePath browser = running.Append(kBrowserExe);
  const InstalledRelease installed = FindInstalledRelease(running);
  base::FileEnumerator folders(running.DirName(), /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath path = folders.Next(); !path.empty(); path = folders.Next()) {
    if (!IsStagingFolderName(path.BaseName().MaybeAsASCII()) || !IsRealFolder(path)) continue;
    if (HelperRuns(path) || RunsProgram(ReadPidFile(path.AppendASCII(kStagingPidFile)), browser)) continue;
    // A finished one that is still newer than what is installed waits for FindPendingUpdate at the next start (Windows was shut down before it was its turn).
    const auto facts = ReadStagedFacts(path);
    if (facts && !installed.folder.empty() && StagedIsNewer(*facts, installed.version, installed.build)) continue;
    base::DeletePathRecursively(path);
  }
  // Download folders ("CrescentUpdate...") of an earlier run.
  base::FilePath temp;
  if (!base::GetTempDir(&temp)) return;
  base::FileEnumerator downloads(temp, /*recursive=*/false, base::FileEnumerator::DIRECTORIES, L"CrescentUpdate*");
  for (base::FilePath path = downloads.Next(); !path.empty(); path = downloads.Next()) {
    if (!IsRealFolder(path)) continue;
    // (Any Crescent's, of this installation or another one.)
    const base::ProcessId owner = ReadPidFile(path.AppendASCII(kDownloadOwnerFile));
    const base::Process process = owner ? base::Process::Open(owner) : base::Process();
    if (process.IsValid() && process.IsRunning()) continue;
    base::File::Info info;
    if (!owner && base::GetFileInfo(path, &info) && base::Time::Now() - info.last_modified < kStaleAfter) continue;
    base::DeletePathRecursively(path);
  }
}

std::u16string AboutVersionText(const std::u16string& chromium_version) {
  const std::string version = DescribeRunningApp().version;
  if (version.empty()) return chromium_version;
  return base::UTF8ToUTF16(version) + u" · Chromium " + chromium_version;
}

// (No release is staged as an installer to open on Windows: an installed browser's folder is the person's own.)
void OpenInstaller(const base::FilePath& installer) {
  ::ShellExecuteW(nullptr, L"open", installer.value().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

}  // namespace crescent::updater
