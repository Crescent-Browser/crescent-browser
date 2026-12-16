// Copyright 2026 Crescent Authors. MIT License.
// The updater's decisions that need no Chromium and no operating system (docs/plans/in-app-updater.md): which identity may update, what the
// downloaded app must be, and what the tools that look at it are asked. Header-only; updater_smoke.cc tests it.
#ifndef CRESCENT_UPDATER_UPDATER_POLICY_H_
#define CRESCENT_UPDATER_UPDATER_POLICY_H_

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "native/core/update/updater.h"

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
