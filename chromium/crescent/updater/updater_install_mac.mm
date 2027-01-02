// Copyright 2026 Crescent Authors. MIT License.
// The macOS half of the updater (updater_install_mac.h). Not yet compiled: the Chromium APIs named here are the ones in the pinned tree's
// base/apple, base/process and base/files, and phase 2 of docs/plans/in-app-updater.md builds and fixes it.
#include "crescent/updater/updater_install_mac.h"

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#include <errno.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/xattr.h>

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/apple/bridging.h"
#include "base/apple/bundle_locations.h"
#include "base/apple/foundation_util.h"
#include "base/apple/scoped_nsautorelease_pool.h"
#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/logging.h"
#include "base/path_service.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "base/process/process_handle.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/sys_string_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/system/sys_info.h"
#include "base/time/time.h"
#include "crescent/updater_resources.h"  // generated: swap_app.sh (BUILD.gn, updater_resources)
#include "native/core/update/version.h"

namespace crescent::updater {

namespace {

constexpr char kHdiutil[] = "/usr/bin/hdiutil";
constexpr char kCodesign[] = "/usr/bin/codesign";
constexpr char kDitto[] = "/usr/bin/ditto";
constexpr char kSpctl[] = "/usr/sbin/spctl";
constexpr char kSh[] = "/bin/sh";

constexpr base::TimeDelta kAttachTimeout = base::Seconds(120);
constexpr base::TimeDelta kDetachTimeout = base::Seconds(30);
constexpr base::TimeDelta kCodesignTimeout = base::Seconds(120);
constexpr base::TimeDelta kAssessTimeout = base::Seconds(90);
constexpr base::TimeDelta kCopyTimeout = base::Minutes(5);
constexpr size_t kMaxToolOutput = 4096;
constexpr base::TimeDelta kStaleAfter = base::Hours(1);

bool Cancelled(const CancelFlag& cancel) { return cancel && cancel->load(); }

std::string Clip(const std::string& text, size_t size) { return text.substr(0, size); }

// Runs a tool and waits for it, at most `timeout`, polling for `cancel`. Its standard output and error go to a file in `scratch` (no pipe to fill, and no
// shell reading the arguments as text: `sh -c 'exec "$@"'` only redirects). True when it exited with 0; `output` holds the start of what it wrote.
bool RunTool(const std::vector<std::string>& argv, base::TimeDelta timeout, const CancelFlag& cancel, const base::FilePath& scratch, std::string* output) {
  const base::FilePath out = scratch.Append("tool-output.txt");
  std::vector<std::string> command = {kSh, "-c", "out=\"$1\"; shift; exec \"$@\" >\"$out\" 2>&1", "sh", out.value()};
  command.insert(command.end(), argv.begin(), argv.end());
  base::Process process = base::LaunchProcess(command, base::LaunchOptions());
  if (!process.IsValid()) {
    if (output) *output = "the tool did not start";
    return false;
  }
  const base::TimeTicks deadline = base::TimeTicks::Now() + timeout;
  int exit_code = -1;
  bool finished = false;
  while (!finished) {
    finished = process.WaitForExitWithTimeout(base::Milliseconds(200), &exit_code);
    if (finished) break;
    if (Cancelled(cancel) || base::TimeTicks::Now() >= deadline) break;
  }
  std::string text;
  if (!finished) {
    process.Terminate(-1, /*wait=*/true);
    text = Cancelled(cancel) ? "stopped" : "timed out";
  } else {
    base::ReadFileToStringWithMaxSize(out, &text, kMaxToolOutput);  // false for a longer output, which is kept truncated
  }
  base::DeleteFile(out);
  if (output) *output = std::move(text);
  return finished && exit_code == 0;
}

std::string StringFromPlist(NSDictionary* plist, NSString* key) {
  id value = plist[key];
  return [value isKindOfClass:[NSString class]] ? base::SysNSStringToUTF8(value) : std::string();
}

AppFacts ReadAppFacts(const base::FilePath& app) {
  AppFacts facts;
  NSDictionary* plist = [NSDictionary dictionaryWithContentsOfFile:base::apple::FilePathToNSString(app.Append("Contents/Info.plist"))];
  if (plist) {
    facts.bundle_id = StringFromPlist(plist, @"CFBundleIdentifier");
    facts.version = StringFromPlist(plist, @"CFBundleShortVersionString");
  }
  return facts;
}

// codesign --verify --deep --strict, with the designated requirement when the expectation names a team.
std::optional<std::string> VerifySignature(const base::FilePath& app, const Expectation& expectation, const CancelFlag& cancel, const base::FilePath& scratch) {
  std::vector<std::string> argv = {kCodesign, "--verify", "--deep", "--strict", "--verbose=2"};
  if (!expectation.team_id.empty()) {
    const auto requirement = CodesignRequirement(expectation);
    if (!requirement) return std::string("the expected identity is not valid");
    argv.push_back("-R" + *requirement);
  }
  argv.push_back(app.value());
  std::string output;
  if (!RunTool(argv, kCodesignTimeout, cancel, scratch, &output)) return "codesign refused the app: " + Clip(output, 400);
  return std::nullopt;
}

// Gatekeeper's own assessment of the staged copy: notarized, and not revoked. For the release only (a test copy's signature is its own).
std::optional<std::string> AssessNotarization(const base::FilePath& app, const Expectation& expectation, const CancelFlag& cancel, const base::FilePath& scratch) {
  if (expectation.team_id.empty()) return std::nullopt;
  std::string output;
  if (!RunTool({kSpctl, "--assess", "--type", "execute", "--verbose=2", app.value()}, kAssessTimeout, cancel, scratch, &output)) {
    return "macOS does not accept the app (notarization or revocation): " + Clip(output, 300);
  }
  return std::nullopt;
}

struct Mount {
  base::FilePath point;
  base::FilePath scratch;
  bool attach_started = false;  // set before `hdiutil attach` runs: a cancel or timeout in the middle of it can still leave the image mounted
  ~Mount() {
    if (!attach_started) return;  // detaching a point that is not mounted fails harmlessly
    std::string output;
    if (!RunTool({kHdiutil, "detach", point.value()}, kDetachTimeout, nullptr, scratch, &output)) {
      RunTool({kHdiutil, "detach", "-force", point.value()}, kDetachTimeout, nullptr, scratch, &output);
    }
  }
};

bool ProcessIsAlive(base::ProcessId pid) {
  if (pid <= 0) return false;
  return ::kill(pid, 0) == 0 || errno == EPERM;
}

// The process id a file in a staging folder names, or 0.
base::ProcessId PidFrom(const base::FilePath& file) {
  std::string text;
  if (!base::ReadFileToStringWithMaxSize(file, &text, 32)) return 0;
  std::string trimmed;
  base::TrimWhitespaceASCII(text, base::TRIM_ALL, &trimmed);
  int pid = 0;
  return base::StringToInt(trimmed, &pid) ? pid : 0;
}

bool StagingFolderInUse(const base::FilePath& folder) {
  return ProcessIsAlive(PidFrom(folder.Append(kSwapPidFile))) || ProcessIsAlive(PidFrom(folder.Append(kStagingPidFile)));
}

// This browser downloaded the installer, so macOS marked it, and the app copied out of it, as quarantined. The copy has just been checked
// (codesign, and spctl for the release), so the mark is removed, as other Mac updaters do: left in place, macOS would stop the updated app at
// its next start to ask (and refuses an ad hoc test copy outright). Links are not followed. False if a mark could not be removed.
bool ClearQuarantine(const base::FilePath& bundle) {
  constexpr char kQuarantine[] = "com.apple.quarantine";
  const auto clear = [&](const base::FilePath& path) {
    const char* name = path.value().c_str();
    // ENOTSUP: a volume without extended attributes holds no mark.
    const auto gone = [](int result) { return result == 0 || errno == ENOATTR || errno == ENOTSUP; };
    if (gone(removexattr(name, kQuarantine, XATTR_NOFOLLOW))) return true;
    // A read-only file (the bundle has some, such as gpu_shader_cache.bin) needs write permission for this: lend it, then give the mode back. The
    // mode is not part of the signature.
    struct stat info;
    if (errno != EACCES || lstat(name, &info) != 0 || S_ISLNK(info.st_mode) || chmod(name, info.st_mode | S_IWUSR) != 0) return false;
    const bool removed = gone(removexattr(name, kQuarantine, XATTR_NOFOLLOW));
    return chmod(name, info.st_mode & 07777) == 0 && removed;
  };
  bool ok = clear(bundle);
  base::FileEnumerator entries(bundle, /*recursive=*/true,
                               base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES | base::FileEnumerator::SHOW_SYM_LINKS);
  for (base::FilePath path = entries.Next(); !path.empty(); path = entries.Next()) ok = clear(path) && ok;
  return ok;
}

StageResult Failed(update::ErrorKind error, std::string detail) {
  StageResult result;
  result.error = error;
  result.detail = std::move(detail);
  return result;
}

}  // namespace

RunningApp DescribeRunningApp() {
  RunningApp app;
  app.bundle = base::apple::OuterBundlePath();
  NSBundle* bundle = base::apple::OuterBundle();
  app.bundle_id = base::SysNSStringToUTF8([bundle bundleIdentifier]);
  app.version = base::SysNSStringToUTF8([bundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"]);
  id build = [bundle objectForInfoDictionaryKey:@"CrescentUpdateBuild"];
  // The release tool writes a plist integer; a boolean or a string is not one.
  if ([build isKindOfClass:[NSNumber class]] && CFGetTypeID((__bridge CFTypeRef)build) == CFNumberGetTypeID()) {
    const long long value = [build longLongValue];
    if (value > 0) app.update_build = value;
  }
  const std::string arch = base::SysInfo::OperatingSystemArchitecture();
  app.architecture = arch == "arm64" ? "arm64" : "x64";
  int32_t major = 0, minor = 0, bugfix = 0;
  base::SysInfo::OperatingSystemVersionNumbers(&major, &minor, &bugfix);
  app.os_version = std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(bugfix);
  return app;
}

StageResult StageInstaller(const base::FilePath& dmg, const Expectation& expectation, const base::FilePath& running, const CancelFlag& cancel) {
  base::apple::ScopedNSAutoreleasePool pool;
  // A private scratch folder inside the download's own (0700) folder: the mount point and the tools' output files live there.
  base::FilePath scratch;
  if (!base::CreateTemporaryDirInDir(dmg.DirName(), "stage-", &scratch)) {
    return Failed(update::ErrorKind::kInstallFailed, "no private folder to mount the installer in");
  }
  Mount mount;
  mount.scratch = scratch;
  mount.point = scratch.Append("installer");
  std::string output;
  if (!base::CreateDirectory(mount.point)) return Failed(update::ErrorKind::kInstallFailed, "no folder to mount the installer in");
  mount.attach_started = true;
  if (!RunTool({kHdiutil, "attach", dmg.value(), "-nobrowse", "-readonly", "-noautoopen", "-mountpoint", mount.point.value()}, kAttachTimeout, cancel, scratch,
               &output)) {
    return Failed(update::ErrorKind::kVerifyFailed, "the installer would not open: " + Clip(output, 300));
  }
  if (Cancelled(cancel)) return Failed(update::ErrorKind::kInstallFailed, "stopped");
  const base::FilePath app = mount.point.Append(kInstallerBundleName);
  if (base::IsLink(app) || !base::DirectoryExists(app)) {
    return Failed(update::ErrorKind::kVerifyFailed, "the installer holds no Crescent Browser.app (or a link in its place)");
  }
  if (auto wrong = CheckApp(ReadAppFacts(app), expectation)) return Failed(update::ErrorKind::kVerifyFailed, *wrong);
  if (auto refused = VerifySignature(app, expectation, cancel, scratch)) return Failed(update::ErrorKind::kVerifyFailed, *refused);
  const bool in_place = IsInstalledAppPath(running.value(), IdentityOf(expectation.bundle_id)) && base::PathIsWritable(running.DirName()) && base::PathIsWritable(running);
  if (!in_place) {
    // The installer itself is what the person opens: it has been verified, and it must outlive this staging.
    StageResult result;
    result.outcome = StageResult::Outcome::kOpenInstaller;
    result.dmg = dmg;
    return result;
  }
  // Copy next to the running app, in a hidden folder of its own on its volume: the swap is then a rename.
  base::FilePath folder;
  if (!base::CreateTemporaryDirInDir(running.DirName(), kStagingPrefix, &folder)) {
    return Failed(update::ErrorKind::kInstallFailed, "could not make a folder next to the app");
  }
  if (base::IsLink(folder)) {
    base::DeletePathRecursively(folder);
    return Failed(update::ErrorKind::kInstallFailed, "the staging folder is a link");
  }
  base::WriteFile(folder.Append(kStagingPidFile), base::NumberToString(base::GetCurrentProcId()));
  const base::FilePath staged = folder.Append(kInstallerBundleName);
  auto discard = [&folder](StageResult result) {
    base::DeletePathRecursively(folder);
    return result;
  };
  if (!RunTool({kDitto, app.value(), staged.value()}, kCopyTimeout, cancel, scratch, &output)) {
    return discard(Failed(update::ErrorKind::kInstallFailed, "copying the app failed: " + Clip(output, 300)));
  }
  if (base::IsLink(staged)) return discard(Failed(update::ErrorKind::kVerifyFailed, "the copied app is a link"));
  // The copy is the one that will run: check it as it is now (a full disk or a flaky volume would show here).
  if (auto refused = VerifySignature(staged, expectation, cancel, scratch)) return discard(Failed(update::ErrorKind::kVerifyFailed, *refused));
  if (auto refused = AssessNotarization(staged, expectation, cancel, scratch)) return discard(Failed(update::ErrorKind::kVerifyFailed, *refused));
  if (!ClearQuarantine(staged)) return discard(Failed(update::ErrorKind::kInstallFailed, "could not clear the download mark on the copied app"));
  if (Cancelled(cancel)) return discard(Failed(update::ErrorKind::kInstallFailed, "stopped"));
  StageResult result;
  result.outcome = StageResult::Outcome::kStaged;
  result.staged_app = staged;
  return result;
}

bool StartSwapHelper(const base::FilePath& running, const base::FilePath& staged, const std::string& requirement) {
  // The script and its log live in a folder of their own that this process makes private; the script needs it until it has run.
  base::FilePath folder;
  if (!base::CreateNewTempDirectory("CrescentSwap", &folder)) return false;
  base::SetPosixFilePermissions(folder, 0700);
  const base::FilePath script = folder.Append("swap_app.sh");
  if (!base::WriteFile(script, updater_resources::kResources[0].data)) return false;
  base::SetPosixFilePermissions(script, 0700);
  const base::FilePath backup = staged.DirName().Append(kBackupName);
  const std::vector<std::string> argv = SwapArguments(script.value(), static_cast<int>(base::GetCurrentProcId()), running.value(), staged.value(),
                                                      backup.value(), folder.Append("swap.log").value(), requirement);
  base::LaunchOptions options;
  options.new_process_group = true;  // survives this process: the helper waits for the browser to exit
  options.clear_environment = false;
  base::Process process = base::LaunchProcess(argv, options);
  return process.IsValid();
}

bool RequestRelaunch(const base::FilePath& staged, const std::string& switches_text) {
  return base::WriteFile(staged.DirName().Append(kRelaunchFile), switches_text);
}

void CancelRelaunch(const base::FilePath& staged) { base::DeleteFile(staged.DirName().Append(kRelaunchFile)); }

std::optional<PendingUpdate> FindPendingUpdate(const base::FilePath& running, const std::string& bundle_id, const std::string& running_version) {
  base::apple::ScopedNSAutoreleasePool pool;
  const auto installed = update::ParseVersion(running_version);
  if (!installed) return std::nullopt;
  base::FileEnumerator folders(running.DirName(), /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath path = folders.Next(); !path.empty(); path = folders.Next()) {
    if (!IsStagingFolderName(path.BaseName().value()) || base::IsLink(path)) continue;
    if (!ProcessIsAlive(PidFrom(path.Append(kSwapPidFile))) || PidFrom(path.Append(kStagingPidFile)) != base::GetCurrentProcId()) continue;
    const base::FilePath app = path.Append(kInstallerBundleName);
    if (base::IsLink(app) || !base::DirectoryExists(app)) continue;
    const AppFacts facts = ReadAppFacts(app);
    const auto version = update::ParseVersion(facts.version);
    if (facts.bundle_id == bundle_id && version && *installed < *version) return PendingUpdate{app, facts.version};
  }
  return std::nullopt;
}

void RemoveStaleStaging(const base::FilePath& running) {
  base::FileEnumerator folders(running.DirName(), /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath path = folders.Next(); !path.empty(); path = folders.Next()) {
    if (IsStagingFolderName(path.BaseName().value()) && !base::IsLink(path) && !StagingFolderInUse(path)) base::DeletePathRecursively(path);
  }
  // Download folders ("CrescentUpdate...") of an earlier run: a disk image may still be mounted in one of them.
  base::FilePath temp;
  if (!base::GetTempDir(&temp)) return;
  base::FileEnumerator downloads(temp, /*recursive=*/false, base::FileEnumerator::DIRECTORIES, "CrescentUpdate*");
  for (base::FilePath path = downloads.Next(); !path.empty(); path = downloads.Next()) {
    base::File::Info info;
    if (base::IsLink(path) || !base::GetFileInfo(path, &info)) continue;
    // A folder whose owner process is gone is nobody's: its mount is detached at this launch, however young. One whose owner still runs (another
    // browser) stays. A folder without an owner file (an older build) goes by age.
    const base::ProcessId owner = PidFrom(path.Append(kDownloadOwnerFile));
    if (owner > 0 ? ProcessIsAlive(owner) : base::Time::Now() - info.last_modified < kStaleAfter) continue;
    base::FileEnumerator stages(path, /*recursive=*/false, base::FileEnumerator::DIRECTORIES, "stage-*");
    for (base::FilePath stage = stages.Next(); !stage.empty(); stage = stages.Next()) {
      std::string output;
      const base::FilePath mount_point = stage.Append("installer");
      if (base::DirectoryExists(mount_point)) RunTool({kHdiutil, "detach", "-force", mount_point.value()}, kDetachTimeout, nullptr, stage, &output);
    }
    base::DeletePathRecursively(path);
  }
}

std::u16string AboutVersionText(const std::u16string& chromium_version) {
  const std::string version = base::SysNSStringToUTF8([base::apple::OuterBundle() objectForInfoDictionaryKey:@"CFBundleShortVersionString"]);
  if (version.empty()) return chromium_version;
  return base::UTF8ToUTF16(version) + u" · Chromium " + chromium_version;
}

void OpenInstaller(const base::FilePath& dmg) {
  [[NSWorkspace sharedWorkspace] openURL:base::apple::FilePathToNSURL(dmg)];
}

}  // namespace crescent::updater
