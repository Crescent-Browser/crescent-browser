// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/updater/staged_setup_win.h"

#include <windows.h>

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/command_line.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/logging.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/threading/platform_thread.h"
#include "base/time/time.h"
#include "base/version.h"
#include "base/win/scoped_handle.h"

namespace crescent::updater {

namespace {

constexpr wchar_t kBrowserExe[] = L"chrome.exe";
constexpr wchar_t kBrowserDll[] = L"chrome.dll";
constexpr wchar_t kChromeBin[] = L"Chrome-bin";
constexpr int kMaxTries = 12;
constexpr base::TimeDelta kBetweenTries = base::Milliseconds(300);
// After the browser has quit its last helper processes end within a moment; a file that is still in use after this long belongs to another Crescent.
constexpr base::TimeDelta kQuitGrace = base::Seconds(15);

bool InUse(const base::FilePath& file) {
  base::win::ScopedHandle handle(::CreateFileW(file.value().c_str(), FILE_WRITE_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                               OPEN_EXISTING, 0, nullptr));
  // (Any other refusal is no sign of a running program, and may never end: the installation then says what is wrong, and the browser comes back as it was.)
  return !handle.is_valid() && ::GetLastError() == ERROR_SHARING_VIOLATION;
}

// The program that `pid` runs, or an empty path.
base::FilePath ProgramOf(HANDLE process) {
  std::array<wchar_t, 32768> name;
  DWORD size = static_cast<DWORD>(name.size());
  if (!::QueryFullProcessImageNameW(process, 0, name.data(), &size)) return base::FilePath();
  return base::FilePath(std::wstring_view(name.data(), size));
}

bool SameFile(const base::FilePath& a, const base::FilePath& b) {
  if (base::FilePath::CompareEqualIgnoreCase(a.value(), b.value())) return true;
  const base::FilePath real_a = base::MakeLongFilePath(a), real_b = base::MakeLongFilePath(b);  // (a short 8.3 name in %LOCALAPPDATA%)
  return !real_a.empty() && base::FilePath::CompareEqualIgnoreCase(real_a.value(), real_b.value());
}

}  // namespace

std::string ReadShortFile(const base::FilePath& file) {
  base::win::ScopedHandle handle(
      ::CreateFileW(file.value().c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
  if (!handle.is_valid()) return std::string();
  std::array<char, 4096> text;
  DWORD read = 0;
  if (!::ReadFile(handle.get(), text.data(), static_cast<DWORD>(text.size()), &read, nullptr)) return std::string();
  return std::string(base::TrimWhitespaceASCII(std::string_view(text.data(), read), base::TRIM_ALL));
}

base::ProcessId ReadPidFile(const base::FilePath& file) {
  unsigned pid = 0;
  return base::StringToUint(ReadShortFile(file), &pid) ? pid : 0;
}

bool RunsProgram(base::ProcessId pid, const base::FilePath& exe) {
  if (!pid) return false;
  base::win::ScopedHandle process(::OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
  return process.is_valid() && ::WaitForSingleObject(process.get(), 0) == WAIT_TIMEOUT && SameFile(ProgramOf(process.get()), exe);
}

std::optional<StagedFacts> ReadStagedFacts(const base::FilePath& folder) {
  // (ReadShortFile takes the last line's end away; it is what tells a whole file from one that was cut off.)
  std::string text;
  if (!base::ReadFileToStringWithMaxSize(folder.AppendASCII(kStagedFactsFile), &text, 4096)) return std::nullopt;
  return ParseStagedFacts(text);
}

InstalledRelease FindInstalledRelease(const base::FilePath& application) {
  InstalledRelease found;
  base::Version newest;
  base::FileEnumerator folders(application, /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath path = folders.Next(); !path.empty(); path = folders.Next()) {
    const base::Version version(path.BaseName().MaybeAsASCII());
    if (!version.IsValid() || version.components().size() != 4 || !base::PathExists(path.Append(kBrowserDll))) continue;
    if (newest.IsValid() && version <= newest) continue;
    newest = version;
    found.folder = path;
  }
  if (!found.folder.empty()) {
    found.version = ReadShortFile(found.folder.AppendASCII(kReleaseVersionFile));
    found.build = ParseBuildNumber(ReadShortFile(found.folder.AppendASCII(kReleaseBuildFile)));
  }
  return found;
}

bool ApplicationInUse(const base::FilePath& application) {
  if (InUse(application.Append(kBrowserExe))) return true;
  std::vector<base::FilePath> places = {application};
  base::FileEnumerator folders(application, /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath path = folders.Next(); !path.empty(); path = folders.Next()) {
    if (!base::Version(path.BaseName().MaybeAsASCII()).IsValid()) continue;
    if (InUse(path.Append(kBrowserDll))) return true;  // (the usual answer, before the whole list)
    places.push_back(path);
    places.push_back(path.Append(L"Installer"));
  }
  for (const base::FilePath& place : places) {
    for (const wchar_t* pattern : {L"*.exe", L"*.dll"}) {
      base::FileEnumerator files(place, /*recursive=*/false, base::FileEnumerator::FILES, pattern);
      for (base::FilePath path = files.Next(); !path.empty(); path = files.Next()) {
        if (InUse(path)) return true;
      }
    }
  }
  return false;
}

bool HoldsAnotherRelease(const base::FilePath& from, const base::FilePath& to) {
  for (const char* name : {kReleaseVersionFile, kReleaseBuildFile}) {
    if (ReadShortFile(from.AppendASCII(name)) != ReadShortFile(to.AppendASCII(name))) return true;
  }
  return false;
}

bool MayStageInto(const base::FilePath& folder) {
  const DWORD attributes = ::GetFileAttributesW(folder.value().c_str());
  return folder.IsAbsolute() && IsStagingFolderName(folder.BaseName().MaybeAsASCII()) && attributes != INVALID_FILE_ATTRIBUTES &&
         (attributes & FILE_ATTRIBUTE_DIRECTORY) && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
         !base::PathExists(folder.AppendASCII(kStagedSourceDir)) && !base::PathExists(folder.AppendASCII(kStagedFactsFile));
}

bool FinishStaging(const base::FilePath& folder, const base::FilePath& setup_exe, const std::string& app_id) {
  const base::FilePath source = folder.AppendASCII(kStagedSourceDir);
  // The archive that lay inside the installer is as large as everything in it: it is not needed once it is unpacked.
  base::FileEnumerator leftovers(source, /*recursive=*/false, base::FileEnumerator::FILES);
  for (base::FilePath path = leftovers.Next(); !path.empty(); path = leftovers.Next()) base::DeleteFile(path);

  const base::FilePath browser = source.Append(kChromeBin);
  const InstalledRelease release = FindInstalledRelease(browser);
  if (release.folder.empty() || !base::PathExists(browser.Append(kBrowserExe))) {
    LOG(ERROR) << "The installer holds no browser.";
    return false;
  }
  if (!base::CopyFile(setup_exe, folder.AppendASCII(kStagedSetup))) {
    PLOG(ERROR) << "Could not copy setup.exe to " << folder;
    return false;
  }
#if defined(COMPONENT_BUILD)
  // (A development build's setup.exe needs its libraries beside it; a release has none.)
  base::FileEnumerator libraries(setup_exe.DirName(), /*recursive=*/false, base::FileEnumerator::FILES, L"*.dll");
  for (base::FilePath path = libraries.Next(); !path.empty(); path = libraries.Next()) base::CopyFile(path, folder.Append(path.BaseName()));
#endif
  const std::string text = StagedFactsText({app_id, release.version, release.build});
  // In one step: a file under its own name is whole.
  const base::FilePath unfinished = folder.AppendASCII("staged.new");
  return ParseStagedFacts(text) && base::WriteFile(unfinished, text) && base::Move(unfinished, folder.AppendASCII(kStagedFactsFile));
}

void RemoveStagedUpdates(const base::FilePath& product) {
  std::vector<base::FilePath> left;
  base::FileEnumerator folders(product, /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath path = folders.Next(); !path.empty(); path = folders.Next()) {
    if (!IsStagingFolderName(path.BaseName().MaybeAsASCII())) continue;
    base::DeleteFile(path.AppendASCII(kRelaunchFile));
    base::DeleteFile(path.AppendASCII(kStagedFactsFile));  // from here on there is nothing to install in it
    left.push_back(path);
  }
  for (int i = 0; i < 30 && !left.empty(); ++i) {
    if (i) base::PlatformThread::Sleep(base::Milliseconds(100));
    std::erase_if(left, [](const base::FilePath& path) { return base::DeletePathRecursively(path); });
  }
}

StagedUpdate::StagedUpdate(const base::FilePath& folder, const base::FilePath& application) : folder_(folder), application_(application) {
  if (!active()) return;
  if (!IsStagingFolderName(folder_.BaseName().MaybeAsASCII()) || !SameFile(folder_.DirName(), application_.DirName()) || !ReadStagedFacts(folder_)) {
    LOG(ERROR) << "Not a staged update of this browser: " << folder_;
    installed_ = true;  // (nothing of it is touched and nothing is opened)
    leave_ = true;
    return;
  }
  base::WriteFile(InFolder(kSwapPidFile), base::NumberToString(::GetCurrentProcessId()));
}

StagedUpdate::~StagedUpdate() {
  if (!active() || leave_) return;
  if (!installed_ && StillDue() && ApplicationInUse(application_)) {
    // The browser was opened again at this very moment: nothing was changed, and the update waits for that browser, which offers the restart again.
    VLOG(1) << "The browser runs again: the update waits for it.";
    base::DeleteFile(InFolder(kRelaunchFile));
    base::CommandLine again(InFolder(kStagedSetup));
    again.AppendSwitchPath(kApplySwitch, folder_);
    again.AppendSwitch("verbose-logging");
    base::LaunchOptions options;
    options.current_directory = folder_;
    base::LaunchProcess(again, options);
    return;
  }
  LOG_IF(ERROR, !installed_ && StillDue()) << "The update was not installed; the browser stays as it was.";
  // Done with, one way or the other: a release that could not be installed is downloaded again at the next check.
  base::DeleteFile(InFolder(kStagedFactsFile));
  OpenBrowser();
  // The rest of the folder, as far as Windows lets go of it while this program runs from it; the browser removes what is left.
  base::DeletePathRecursively(source());
}

bool StagedUpdate::StillDue() const {
  const auto staged = ReadStagedFacts(folder_);
  if (!staged || !base::PathExists(application_.Append(kBrowserExe))) return false;
  const InstalledRelease now = FindInstalledRelease(application_);
  return !now.folder.empty() && StagedIsNewer(*staged, now.version, now.build);
}

bool StagedUpdate::WaitForTurn() {
  if (leave_) return false;
  const base::FilePath browser = application_.Append(kBrowserExe);
  base::ProcessId gone = 0;
  base::TimeTicks since = base::TimeTicks::Now();
  while (StillDue()) {
    // The browser that staged this update, or the one that found it waiting since (FindPendingUpdate in updater_install_win.cc writes its own id here).
    const base::ProcessId pid = ReadPidFile(InFolder(kStagingPidFile));
    if (pid != gone && RunsProgram(pid, browser)) {
      base::win::ScopedHandle process(::OpenProcess(SYNCHRONIZE, FALSE, pid));
      // (Awake once a minute for the days a browser may run: whether the update is still wanted.)
      if (process.is_valid() && ::WaitForSingleObject(process.get(), 60 * 1000) == WAIT_TIMEOUT) continue;
      VLOG(1) << "The browser has quit.";
      gone = pid;
      since = base::TimeTicks::Now();
    }
    if (::GetSystemMetrics(SM_SHUTTINGDOWN)) {
      leave_ = true;
      return false;
    }
    if (!ApplicationInUse(application_)) return true;
    const base::TimeDelta waited = base::TimeTicks::Now() - since;
    if (waited > kQuitGrace && base::PathExists(InFolder(kRelaunchFile))) {
      // Another Crescent, with a user data folder of its own, runs from the same files: the person who asked for the restart gets the browser back as it
      // was, and the update goes on waiting.
      VLOG(1) << "Another Crescent still runs: opening the browser without the update.";
      OpenBrowser();
    }
    base::PlatformThread::Sleep(waited < kQuitGrace ? base::Milliseconds(50) : base::Seconds(1));
  }
  installed_ = true;  // (nothing to do, and no failure)
  return false;
}

bool StagedUpdate::MayTryAgain() {
  if (!active() || ++tries_ >= kMaxTries || !StillDue() || ApplicationInUse(application_)) return false;
  LOG(WARNING) << "The installation failed: trying again.";
  base::PlatformThread::Sleep(kBetweenTries);
  return true;
}

// Opens the installed browser when the person asked for a restart (the request file holds the switches the last one had, one per line), once.
void StagedUpdate::OpenBrowser() {
  std::string switches;
  const base::FilePath request = InFolder(kRelaunchFile);
  if (!base::PathExists(request) || !base::ReadFileToStringWithMaxSize(request, &switches, 256 * 1024)) return;
  base::DeleteFile(request);
  if (!base::PathExists(application_.Append(kBrowserExe))) return;  // (uninstalled meanwhile)
  base::CommandLine command(application_.Append(kBrowserExe));
  for (const std::string& line : base::SplitString(switches, "\r\n", base::KEEP_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    if (!line.starts_with("--") || line.size() < 3) continue;
    const size_t equals = line.find('=');
    const std::string name = line.substr(2, equals == std::string::npos ? equals : equals - 2);
    if (name.empty() || name == "restore-last-session") continue;
    command.AppendSwitchNative(name, equals == std::string::npos ? std::wstring() : base::UTF8ToWide(line.substr(equals + 1)));
  }
  command.AppendSwitch("restore-last-session");
  base::LaunchOptions options;
  options.current_directory = application_;
  const base::Process process = base::LaunchProcess(command, options);
  PLOG_IF(ERROR, !process.IsValid()) << "Could not open the browser";
  // The browser gave this program the right to bring a window to the front (RequestRelaunch); it is handed on, or the new window would open behind the others.
  if (process.IsValid()) ::AllowSetForegroundWindow(process.Pid());
}

}  // namespace crescent::updater
