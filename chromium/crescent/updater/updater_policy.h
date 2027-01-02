// Copyright 2026 Crescent Authors. MIT License.
// The updater's decisions that need no Chromium and no operating system (docs/plans/in-app-updater.md): which identity may update, what the
// downloaded app must be, and what the tools that look at it are asked. Header-only; updater_smoke.cc tests it.
#ifndef CRESCENT_UPDATER_UPDATER_POLICY_H_
#define CRESCENT_UPDATER_UPDATER_POLICY_H_

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "native/core/update/updater.h"
#include "native/core/update/version.h"

namespace crescent::updater {

inline constexpr char kReleaseTeamId[] = "RKS6P2346W";
inline constexpr char kInstallerBundleName[] = "Crescent Browser.app";

// The release identity updates itself. Anything else is a test copy (its `.dev`, `.qa` and `.qa.<run>` identifiers) and, unless it was started
// for an updater test, says "Updates are off for test copies".
enum class Identity { kRelease, kTestCopy };
inline Identity IdentityOf(std::string_view bundle_id) {
  return update::IsReleaseBundleId(bundle_id) ? Identity::kRelease : Identity::kTestCopy;
}

// What the person may do with the test switches: only a test copy honors them (the release identity ignores every one).
struct TestSwitches {
  bool enabled = false;        // --crescent-update-test
  std::string pointer_url;     // --crescent-update-pointer-url=...
  std::string key_id, key_b64; // --crescent-update-test-key=ID:BASE64 (an extra active key, for a throwaway signer)
};
inline bool UpdatesRun(Identity identity, const TestSwitches& test) { return identity == Identity::kRelease || test.enabled; }
inline bool HonorsTestSwitches(Identity identity, const TestSwitches& test) { return identity != Identity::kRelease && test.enabled; }

inline bool IsAsciiAlnum(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
// 10 characters, letters and digits: an Apple Team ID.
inline bool ValidTeamId(std::string_view id) { return id.size() == 10 && std::all_of(id.begin(), id.end(), IsAsciiAlnum); }
// Reverse-DNS: lowercase letters, digits, dots and hyphens; no empty or leading-dot label.
inline bool ValidBundleId(std::string_view id) {
  if (id.empty() || id.size() > 128 || id.front() == '.' || id.back() == '.') return false;
  return std::all_of(id.begin(), id.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || c == '.' || c == '-'; }) &&
         id.find("..") == std::string_view::npos;
}

// What the app inside the installer must be.
struct Expectation {
  std::string bundle_id;  // the running app's own identifier: the release's "com.crescentbrowser.macos" for the release
  std::string version;    // the manifest's version
  std::string team_id;    // the release's Team ID; empty only for a test copy's own (ad hoc or development) signature
};
inline Expectation ExpectationFor(Identity identity, std::string_view running_bundle_id, std::string_view manifest_version) {
  Expectation e;
  if (running_bundle_id == update::kReleaseWindowsAppId) {  // Windows: the installer carries no signature of its own; the signed manifest's SHA-256 vouches for it
    e.bundle_id = std::string(running_bundle_id);
    e.version = std::string(manifest_version);
    return e;
  }
  e.bundle_id = identity == Identity::kRelease ? update::kReleaseBundleId : std::string(running_bundle_id);
  e.version = std::string(manifest_version);
  e.team_id = identity == Identity::kRelease ? kReleaseTeamId : "";
  return e;
}

// codesign's designated-requirement text for `codesign --verify --deep --strict -R="=<this>"`: a Developer ID signature by the team, on this
// identifier. Nothing when the expectation names no team (a test copy) or holds anything outside the character sets above.
inline std::optional<std::string> CodesignRequirement(const Expectation& e) {
  if (!ValidTeamId(e.team_id) || !ValidBundleId(e.bundle_id)) return std::nullopt;
  return "=anchor apple generic and identifier \"" + e.bundle_id + "\" and certificate leaf[subject.OU] = \"" + e.team_id +
         "\" and certificate 1[field.1.2.840.113635.100.6.2.6] /* exists */ and certificate leaf[field.1.2.840.113635.100.6.1.13] /* exists */";
}

// What the mounted app's Info.plist says.
struct AppFacts {
  std::string bundle_id, version;
};
// Why the app inside the installer is not the one the manifest names; nothing when it is.
inline std::optional<std::string> CheckApp(const AppFacts& app, const Expectation& e) {
  if (app.bundle_id != e.bundle_id) return "the app inside is " + app.bundle_id + ", not " + e.bundle_id;
  if (app.version != e.version) return "the app inside is version " + app.version + ", not " + e.version;
  return std::nullopt;
}

// Where the update is staged: a uniquely named hidden folder (".CrescentUpdate-" + random characters, made like mkdtemp) next to the running app, on
// its volume, so the swap is a rename.
inline constexpr char kStagingPrefix[] = ".CrescentUpdate-";
inline bool IsStagingFolderName(std::string_view name) { return name.size() > sizeof(kStagingPrefix) - 1 && name.substr(0, sizeof(kStagingPrefix) - 1) == kStagingPrefix; }
// Files inside a staging folder: the swap script's process id (held while it waits), the staging browser's process id, and the relaunch request.
inline constexpr char kSwapPidFile[] = ".swap.pid";
inline constexpr char kStagingPidFile[] = ".staging.pid";
// In the download folder ("CrescentUpdate..." in the temporary folder): the browser process that owns it, so that the next launch can tell a mount left by
// a dead process (detached at once) from one in use by another running browser.
inline constexpr char kDownloadOwnerFile[] = ".owner.pid";
inline constexpr char kRelaunchFile[] = "relaunch";

// Windows (staged_setup_win.h). The staging folder also holds the unpacked browser, the new release's own setup.exe, and a file of facts that setup.exe
// writes last: a folder without it was not finished.
inline constexpr char kStagedSourceDir[] = "source";
inline constexpr char kStagedSetup[] = "setup.exe";
inline constexpr char kStagedFactsFile[] = "staged";
// What the release tools put beside chrome.dll: the release ("0.1.7") and its update build number.
inline constexpr char kReleaseVersionFile[] = "crescent-version";
inline constexpr char kReleaseBuildFile[] = "crescent-update-build";
struct StagedFacts {
  std::string app_id;    // "CrescentBrowser.Crescent": a release never installs itself over another identity
  std::string version;   // "0.1.7"
  int64_t build = 0;     // 0 when it names none
};
inline std::string StagedFactsText(const StagedFacts& facts) {
  return "app " + facts.app_id + "\nversion " + facts.version + "\nbuild " + std::to_string(facts.build) + "\n";
}
// A build number as the tools write it: digits only, at most 9 of them, and not zero; 0 for anything else.
inline int64_t ParseBuildNumber(std::string_view text) {
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.remove_suffix(1);
  if (text.empty() || text.size() > 9) return 0;
  int64_t value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return 0;
    value = value * 10 + (c - '0');
  }
  return value;
}
inline std::optional<StagedFacts> ParseStagedFacts(std::string_view text) {
  StagedFacts facts;
  while (!text.empty()) {
    const size_t end = text.find('\n');
    if (end == std::string_view::npos) return std::nullopt;  // cut off
    const std::string_view line = text.substr(0, end);
    text.remove_prefix(end + 1);
    const size_t space = line.find(' ');
    if (space == std::string_view::npos) return std::nullopt;
    const std::string_view key = line.substr(0, space), value = line.substr(space + 1);
    if (key == "app") facts.app_id = std::string(value);
    if (key == "version") facts.version = std::string(value);
    if (key == "build") facts.build = ParseBuildNumber(value);
  }
  if (facts.app_id.empty() || !update::ParseVersion(facts.version)) return std::nullopt;
  return facts;
}
// Whether a staged release is newer than the installed one, by the rule of the offer (native/core/update/offer.h): a higher version, or the same one with a
// higher build when both are known. An installed copy that names no release (none of the releases since 0.1.6) takes any.
inline bool StagedIsNewer(const StagedFacts& staged, std::string_view installed_version, int64_t installed_build) {
  const auto next = update::ParseVersion(staged.version), now = update::ParseVersion(installed_version);
  if (!next) return false;
  if (!now) return true;
  return *next > *now || (*next == *now && installed_build > 0 && staged.build > installed_build);
}

// The relaunch request file's text: the running browser's switches (after Chromium's autostart filter, which the caller applies), one "--name" or
// "--name=value" per line, so the helper starts the new app the way this one was started (with its --user-data-dir, say). --restore-last-session is
// the helper's own, and a switch with a line break in it is left out.
inline std::string RelaunchSwitchesText(const std::vector<std::pair<std::string, std::string>>& switches) {
  std::string text;
  for (const auto& [name, value] : switches) {
    if (name.empty() || name == "restore-last-session") continue;
    std::string line = "--" + name;
    if (!value.empty()) line += "=" + value;
    if (line.find_first_of(std::string_view("\n\r\0", 3)) != std::string::npos) continue;
    text += line + "\n";
  }
  return text;
}
inline constexpr char kBackupName[] = "previous.app";

// What the swap script checks on the staged bundle right before the swap: the designated requirement of the release for the release identity,
// "plain" (a deep strict verification) for a test copy.
// Nothing for an expectation that names a team but cannot be turned into a requirement: that never degrades to "plain".
inline std::optional<std::string> SwapRequirement(const Expectation& e) {
  if (e.team_id.empty()) return std::string("plain");
  return CodesignRequirement(e);
}

// The swap script's arguments (swap_app.sh): PID CURRENT STAGED BACKUP LOG MODE REQUIREMENT. MODE is always "normal" here.
inline std::vector<std::string> SwapArguments(std::string script, int pid, std::string_view current, std::string_view staged, std::string_view backup,
                                              std::string_view log, std::string_view requirement) {
  return {"/bin/sh", std::move(script), std::to_string(pid), std::string(current), std::string(staged), std::string(backup), std::string(log), "normal",
          std::string(requirement)};
}

// Whether `path` is a plausible place to update in place: an absolute path to a bundle with the identity's own name ("Crescent Browser.app" for the
// release; "Crescent Dev.app" or "Crescent QA.app", the names tools/package-macos-dev.py and tools/install-qa-app.py give, for a test copy, which is never
// named like the release). Anything else (a translocated or read-only mounted copy, a renamed copy) falls back to opening the verified installer.
inline bool IsInstalledAppPath(std::string_view path, Identity identity = Identity::kRelease) {
  if (path.empty() || path.front() != '/' || path.find("/AppTranslocation/") != std::string_view::npos || path.substr(0, 9) == "/Volumes/") return false;
  const auto ends_with_bundle = [path](std::string_view name) {
    return path.size() > name.size() + 1 && path.substr(path.size() - name.size()) == name && path[path.size() - name.size() - 1] == '/';
  };
  if (identity == Identity::kRelease) return ends_with_bundle(kInstallerBundleName);
  return ends_with_bundle("Crescent Dev.app") || ends_with_bundle("Crescent QA.app");
}

}  // namespace crescent::updater

#endif  // CRESCENT_UPDATER_UPDATER_POLICY_H_
