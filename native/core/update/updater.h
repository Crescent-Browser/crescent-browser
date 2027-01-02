// Copyright 2026 Crescent Authors. MIT License.
// The in-app updater as plain logic (docs/plans/in-app-updater.md): which state it is in, what the user sees, and what the host should do next. It
// does no I/O and keeps no clock: the host (chromium/crescent/updater) reports what happened, with the time, and does what each call returns.
//
//   idle -> checking -> upToDate | available(version) | error
//   available -> downloading(progress) -> preparing -> ready(version) -> (restart)
//   disabled (test copies) never leaves that state.
//
// A check runs a short while after launch and every 8 hours after the last one finished; "Check now" runs one at once. An update a check finds is
// downloaded and staged without a click (as Arc and other Sparkle-updated Mac apps do), unless the person hid that version; a quit or "Restart to
// update" then installs it. C++20, standard library only.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace crescent::update {

// Only the release itself updates itself: on macOS by its bundle identifier, on Windows by its application id (AppUserModelID). Development and QA copies
// (`.dev`, `.qa`, `.qa.<run>`; "CrescentBrowser.Dev") never do.
inline constexpr char kReleaseBundleId[] = "com.crescentbrowser.macos";
inline constexpr char kReleaseWindowsAppId[] = "CrescentBrowser.Crescent";
inline bool IsReleaseBundleId(std::string_view id) { return id == kReleaseBundleId || id == kReleaseWindowsAppId; }

enum class Phase { kDisabled, kIdle, kChecking, kUpToDate, kAvailable, kDownloading, kPreparing, kReady, kError };

// Why something failed, as the person is told (Updater::Message gives the sentence).
enum class ErrorKind {
  kNone,
  kOffline,           // no answer from the network
  kServerAnswered,    // a server answered with an error status (detail: the status, "404")
  kClock,             // the manifest is not yet valid or has expired: this computer's clock may be wrong
  kNoUpdateInfo,      // the pointer or the manifest could not be read
  kManifestRejected,  // the manifest did not verify (detail: the reason code)
  kDownloadFailed,
  kVerifyFailed,      // the file or the app inside it failed a check; it was thrown away
  kInstallFailed,     // staging or the swap failed
};

struct Options {
  bool enabled = true;                           // false for a test copy
  int64_t first_check_delay = 60;                // seconds after launch
  int64_t check_interval = 8 * 60 * 60;          // seconds after a check finished
  int64_t retry_after_error = 60 * 60;           // seconds after a check that failed
  bool download_automatically = true;            // a check that finds an update starts its download (owner decision 2026-12-20)
};

// What a finished check found.
struct CheckResult {
  enum class Kind { kUpToDate, kOffer, kFailed } kind = Kind::kUpToDate;
  std::string version;  // kOffer
  ErrorKind error = ErrorKind::kNone;
  std::string detail;
};

// What the host should do after a call.
enum class Effect { kNone, kCheck, kDownload, kRestart };

class Updater {
 public:
  Updater(const Options& options, int64_t now);

  Phase phase() const { return phase_; }
  const std::string& version() const { return version_; }  // offered: available to ready
  ErrorKind error() const { return error_; }
  const std::string& detail() const { return detail_; }
  int progress_percent() const { return progress_; }  // 0 to 100, or -1 when the size is not known

  // Time. kCheck when a check is due; the host then calls CheckStarted().
  Effect Tick(int64_t now);
  int64_t next_check_at() const { return next_check_at_; }

  // The person. CheckNow: a check unless one is running, a download is under way or staged, or updates are off. StartDownload: only when available.
  // Restart: only when ready. Dismiss hides the sidebar row until a newer version is offered.
  Effect CheckNow(int64_t now);
  Effect StartDownload();
  Effect Restart();
  void Dismiss();
  void SetDismissedVersion(std::string version) { dismissed_ = std::move(version); }
  const std::string& dismissed_version() const { return dismissed_; }

  // The host reports.
  // A check that starts while an update is on offer keeps the offer in view (the row stays, a failed check changes nothing).
  void CheckStarted();
  // kDownload when the check found an update to download now: the host then calls StartDownload() (download_automatically, and the person has
  // not hidden that version). A check that only keeps an offer in view through a failure returns kNone.
  Effect CheckFinished(int64_t now, const CheckResult& result);
  void DownloadProgress(int64_t received, int64_t total);
  void DownloadDone();    // all bytes are in: verifying and staging begin
  void Staged();          // the verified app is next to the running one
  // An update that an earlier run of the browser downloaded, checked and staged still waits next to this app: it is ready, and nothing is downloaded.
  void Adopt(std::string version);
  // The verified installer could not be swapped in (the app's folder is not writable): it is left for the person to open and drag to Applications.
  void StagedForManualInstall();
  bool manual_install() const { return manual_; }
  // A download, its verification or staging failed: the offer stands (available again, so a click retries) and Message() says what went wrong.
  void Failed(ErrorKind error, std::string detail);
  // The restart could not be started: the staged update stands (ready again).
  void RestartFailed(std::string detail);

  // What the person reads.
  bool RowVisible() const;
  std::string RowText() const;     // "Update available · v0.1.2", "Downloading v0.1.2 (45%)", "Restart to update to v0.1.2"
  std::string Message() const;     // Settings > About: "Crescent Browser is up to date", "Checking for updates…", the error sentence, ...
  bool RowClickable() const { return phase_ == Phase::kAvailable || phase_ == Phase::kReady; }

 private:
  void Schedule(int64_t from, int64_t after) { next_check_at_ = from + after; }
  Options options_;
  Phase phase_ = Phase::kIdle;
  std::string version_, detail_, dismissed_;
  ErrorKind error_ = ErrorKind::kNone;
  int progress_ = -1;
  bool manual_ = false;
  bool offer_kept_ = false;  // a check is running while an update is on offer
  int64_t next_check_at_ = 0;
};

// The sentence for an error: "Couldn't check for updates: you appear to be offline", ...
std::string ErrorMessage(ErrorKind error, std::string_view detail);

}  // namespace crescent::update
