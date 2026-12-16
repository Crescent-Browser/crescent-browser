// Copyright 2026 Crescent Authors. MIT License.
// The macOS half of the updater (updater_install_mac.h). Not yet compiled: the Chromium APIs named here are the ones in the pinned tree's
// base/apple, base/process and base/files, and phase 2 of docs/plans/in-app-updater.md builds and fixes it.
#include "crescent/updater/updater_install_mac.h"

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#include <unistd.h>

#include <string>
#include <utility>
#include <vector>

#include "base/apple/bridging.h"
#include "base/apple/bundle_locations.h"
#include "base/apple/foundation_util.h"
#include "base/apple/scoped_nsautorelease_pool.h"
#include "base/command_line.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/logging.h"
#include "base/path_service.h"
#include "base/process/kill.h"
#include "base/process/launch.h"
#include "base/process/process.h"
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

// Runs a tool with its output (standard output and error) in `output`; true when it exited 0. The arguments are passed as they are: no shell parses them.
bool RunTool(const std::vector<std::string>& argv, std::string* output) {
  base::CommandLine command(base::FilePath(argv[0]));
  for (size_t i = 1; i < argv.size(); ++i) command.AppendArg(argv[i]);
  // `sh -c 'exec "$@" 2>&1' sh tool args...` merges standard error into the output without a shell reading the arguments as text.
  base::CommandLine wrapper(base::FilePath("/bin/sh"));
  wrapper.AppendArg("-c");
  wrapper.AppendArg("exec \"$@\" 2>&1");
  wrapper.AppendArg("sh");
  for (const auto& arg : command.argv()) wrapper.AppendArgNative(arg);
  int exit_code = -1;
  std::string text;
  if (!base::GetAppOutputWithExitCode(wrapper, &text, &exit_code)) return false;
  if (output) *output = std::move(text);
  return exit_code == 0;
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
std::optional<std::string> VerifySignature(const base::FilePath& app, const Expectation& expectation) {
  std::vector<std::string> argv = {kCodesign, "--verify", "--deep", "--strict", "--verbose=2"};
  if (!expectation.team_id.empty()) {
    const auto requirement = CodesignRequirement(expectation);
    if (!requirement) return std::string("the expected identity is not valid");
    argv.push_back("-R" + *requirement);
  }
  argv.push_back(app.value());
  std::string output;
  if (!RunTool(argv, &output)) return "codesign refused the app: " + output.substr(0, 400);
  return std::nullopt;
}

struct Mount {
  base::FilePath point;
  bool mounted = false;
  ~Mount() {
    if (!mounted) return;
    std::string output;
    if (!RunTool({kHdiutil, "detach", point.value()}, &output)) RunTool({kHdiutil, "detach", "-force", point.value()}, &output);
  }
};

}  // namespace

RunningApp DescribeRunningApp() {
  RunningApp app;
  app.bundle = base::apple::OuterBundlePath();
  NSBundle* bundle = base::apple::OuterBundle();
  app.bundle_id = base::SysNSStringToUTF8([bundle bundleIdentifier]);
  app.version = base::SysNSStringToUTF8([bundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"]);
  id build = [bundle objectForInfoDictionaryKey:@"CrescentUpdateBuild"];
  if ([build isKindOfClass:[NSString class]]) app.update_build = base::SysNSStringToUTF8(build);
  const std::string arch = base::SysInfo::OperatingSystemArchitecture();
  app.architecture = arch == "arm64" ? "arm64" : "x64";
  int major = 0, minor = 0, bugfix = 0;
  base::SysInfo::OperatingSystemVersionNumbers(&major, &minor, &bugfix);
  app.os_version = std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(bugfix);
  return app;
}

bool CanReplaceInPlace(const base::FilePath& running) {
  if (!IsInstalledAppPath(running.value())) return false;
  const base::FilePath parent = running.DirName();
  return access(parent.value().c_str(), W_OK) == 0 && access(running.value().c_str(), W_OK) == 0;
}

StageResult StageInstaller(const base::FilePath& dmg, const Expectation& expectation, const base::FilePath& running, bool in_place) {
  StageResult result;
  base::apple::ScopedNSAutoreleasePool pool;
  base::ScopedTempDir mount_dir;  // a private mount point: no /Volumes name to collide with, no other user's disk image to mistake
  if (!mount_dir.CreateUniqueTempDir()) {
    result.detail = "no private folder to mount the installer in";
    return result;
  }
  Mount mount;
  mount.point = mount_dir.GetPath().Append("installer");
  std::string output;
  if (!base::CreateDirectory(mount.point) ||
      !RunTool({kHdiutil, "attach", dmg.value(), "-nobrowse", "-readonly", "-noautoopen", "-mountpoint", mount.point.value()}, &output)) {
    result.error = update::ErrorKind::kVerifyFailed;
    result.detail = "the installer would not open: " + output.substr(0, 300);
    return result;
  }
  mount.mounted = true;
  const base::FilePath app = mount.point.Append(kInstallerBundleName);
  if (!base::DirectoryExists(app)) {
    result.error = update::ErrorKind::kVerifyFailed;
    result.detail = "the installer holds no Crescent Browser.app";
    return result;
  }
  if (auto wrong = CheckApp(ReadAppFacts(app), expectation)) {
    result.error = update::ErrorKind::kVerifyFailed;
    result.detail = *wrong;
    return result;
  }
  if (auto refused = VerifySignature(app, expectation)) {
    result.error = update::ErrorKind::kVerifyFailed;
    result.detail = *refused;
    return result;
  }
  if (!in_place) {
    result.outcome = StageResult::Outcome::kOpenInstaller;
    result.dmg = dmg;
    return result;
  }
  // Copy next to the running app, in a hidden folder on its volume: the swap is then a rename.
  const base::FilePath folder = running.DirName().Append(StagingFolderName(expectation.version));
  base::DeletePathRecursively(folder);
  if (!base::CreateDirectory(folder)) {
    result.detail = "could not make a folder next to the app";
    return result;
  }
  const base::FilePath staged = folder.Append(kInstallerBundleName);
  if (!RunTool({kDitto, app.value(), staged.value()}, &output)) {
    base::DeletePathRecursively(folder);
    result.detail = "copying the app failed: " + output.substr(0, 300);
    return result;
  }
  // The copy is the one that will run: check it as it is now (a full disk or a flaky volume would show here).
  if (auto refused = VerifySignature(staged, expectation)) {
    base::DeletePathRecursively(folder);
    result.error = update::ErrorKind::kVerifyFailed;
    result.detail = *refused;
    return result;
  }
  result.outcome = StageResult::Outcome::kStaged;
  result.staged_app = staged;
  return result;
}

bool StartSwap(const base::FilePath& running, const base::FilePath& staged) {
  // The script and its log live in a private folder of their own, which the script itself does not need after it has run.
  base::FilePath folder;
  if (!base::CreateNewTempDirectory("CrescentUpdate", &folder)) return false;
  ::chmod(folder.value().c_str(), 0700);
  const base::FilePath script = folder.Append("swap_app.sh");
  if (!base::WriteFile(script, updater_resources::kResources[0].data)) return false;
  ::chmod(script.value().c_str(), 0700);
  const base::FilePath backup = staged.DirName().Append("previous.app");
  const std::vector<std::string> argv = SwapArguments(script.value(), static_cast<int>(base::GetCurrentProcId()), running.value(), staged.value(),
                                                      backup.value(), folder.Append("swap.log").value());
  base::LaunchOptions options;
  options.new_process_group = true;  // survives this process: the browser quits right after
  options.clear_environment = false;
  base::Process process = base::LaunchProcess(argv, options);
  return process.IsValid();
}

void RemoveStaleStaging(const base::FilePath& running) {
  base::FileEnumerator folders(running.DirName(), /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath path = folders.Next(); !path.empty(); path = folders.Next()) {
    if (IsStagingFolderName(path.BaseName().value())) base::DeletePathRecursively(path);
  }
}

std::u16string AboutVersionText(const std::u16string& chromium_version) {
  const std::string version = base::SysNSStringToUTF8([base::apple::OuterBundle() objectForInfoDictionaryKey:@"CFBundleShortVersionString"]);
  if (version.empty()) return chromium_version;
  return base::UTF8ToUTF16(version) + u" \u00B7 Chromium " + chromium_version;
}

void OpenInstaller(const base::FilePath& dmg) {
  [[NSWorkspace sharedWorkspace] openURL:base::apple::FilePathToNSURL(dmg)];
}

}  // namespace crescent::updater
