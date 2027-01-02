// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/update/updater.h"

#include <algorithm>

namespace crescent::update {

Updater::Updater(const Options& options, int64_t now) : options_(options) {
  if (!options_.enabled) {
    phase_ = Phase::kDisabled;
    return;
  }
  next_check_at_ = now + options_.first_check_delay;
}

Effect Updater::Tick(int64_t now) {
  if (phase_ == Phase::kIdle || phase_ == Phase::kUpToDate || phase_ == Phase::kAvailable || phase_ == Phase::kError) {
    if (now >= next_check_at_) return Effect::kCheck;
  }
  return Effect::kNone;
}

Effect Updater::CheckNow(int64_t) {
  switch (phase_) {
    case Phase::kIdle:
    case Phase::kUpToDate:
    case Phase::kAvailable:
    case Phase::kError:
      return Effect::kCheck;
    default:
      return Effect::kNone;  // disabled, or a check, a download or a staged update is already in hand
  }
}

Effect Updater::StartDownload() {
  if (phase_ != Phase::kAvailable) return Effect::kNone;
  phase_ = Phase::kDownloading;
  manual_ = false;
  error_ = ErrorKind::kNone;
  detail_.clear();
  progress_ = -1;
  return Effect::kDownload;
}

Effect Updater::Restart() { return phase_ == Phase::kReady ? Effect::kRestart : Effect::kNone; }

void Updater::Dismiss() {
  if (phase_ == Phase::kAvailable || phase_ == Phase::kReady) dismissed_ = version_;
}

void Updater::CheckStarted() {
  if (phase_ == Phase::kIdle || phase_ == Phase::kUpToDate || phase_ == Phase::kAvailable || phase_ == Phase::kError) {
    offer_kept_ = phase_ == Phase::kAvailable;
    phase_ = Phase::kChecking;
    error_ = ErrorKind::kNone;
    detail_.clear();
  }
}

Effect Updater::CheckFinished(int64_t now, const CheckResult& result) {
  if (phase_ != Phase::kChecking) return Effect::kNone;
  const bool kept = offer_kept_;
  offer_kept_ = false;
  if (kept && result.kind == CheckResult::Kind::kFailed) {  // the offer stands; the next try is soon
    phase_ = Phase::kAvailable;
    Schedule(now, options_.retry_after_error);
    return Effect::kNone;
  }
  switch (result.kind) {
    case CheckResult::Kind::kUpToDate:
      phase_ = Phase::kUpToDate;
      version_.clear();
      Schedule(now, options_.check_interval);
      break;
    case CheckResult::Kind::kOffer:
      phase_ = Phase::kAvailable;
      version_ = result.version;
      Schedule(now, options_.check_interval);
      // Downloaded without a click, as Arc does: the sidebar row then shows the progress and "Restart to update". A version the person hid waits.
      return options_.download_automatically && version_ != dismissed_ ? Effect::kDownload : Effect::kNone;
    case CheckResult::Kind::kFailed:
      phase_ = Phase::kError;
      error_ = result.error == ErrorKind::kNone ? ErrorKind::kNoUpdateInfo : result.error;
      detail_ = result.detail;
      version_.clear();
      Schedule(now, options_.retry_after_error);
      break;
  }
  return Effect::kNone;
}

void Updater::DownloadProgress(int64_t received, int64_t total) {
  if (phase_ != Phase::kDownloading) return;
  progress_ = total > 0 ? static_cast<int>(std::clamp<int64_t>(received * 100 / total, 0, 100)) : -1;
}

void Updater::DownloadDone() {
  if (phase_ != Phase::kDownloading) return;
  phase_ = Phase::kPreparing;
  progress_ = 100;
}

void Updater::Staged() {
  if (phase_ == Phase::kPreparing || phase_ == Phase::kDownloading) phase_ = Phase::kReady;
}

void Updater::Adopt(std::string version) {
  if (phase_ == Phase::kDisabled || phase_ == Phase::kDownloading || phase_ == Phase::kPreparing || phase_ == Phase::kReady || version.empty()) return;
  phase_ = Phase::kReady;  // (a check that is running finds the phase changed and is dropped)
  version_ = std::move(version);
  error_ = ErrorKind::kNone;
  detail_.clear();
  offer_kept_ = false;
  manual_ = false;
  progress_ = 100;
}

void Updater::StagedForManualInstall() {
  if (phase_ == Phase::kPreparing || phase_ == Phase::kDownloading) {
    phase_ = Phase::kReady;
    manual_ = true;
  }
}

void Updater::Failed(ErrorKind error, std::string detail) {
  if (phase_ != Phase::kDownloading && phase_ != Phase::kPreparing) return;
  phase_ = Phase::kAvailable;
  error_ = error;
  detail_ = std::move(detail);
  progress_ = -1;
}

void Updater::RestartFailed(std::string detail) {
  if (phase_ != Phase::kReady) return;
  error_ = ErrorKind::kInstallFailed;
  detail_ = std::move(detail);
}

bool Updater::RowVisible() const {
  switch (phase_) {
    case Phase::kAvailable:
    case Phase::kReady:
      return dismissed_ != version_;
    case Phase::kChecking:
      return offer_kept_ && dismissed_ != version_;
    case Phase::kDownloading:
    case Phase::kPreparing:
      return true;  // the person started it: it stays in view until it is ready
    default:
      return false;
  }
}

std::string Updater::RowText() const {
  const std::string v = "v" + version_;
  switch (phase_) {
    case Phase::kChecking:
    case Phase::kAvailable: return phase_ == Phase::kChecking && !offer_kept_ ? std::string() : "Update available \xC2\xB7 " + v;
    case Phase::kDownloading: return progress_ >= 0 ? "Downloading " + v + " (" + std::to_string(progress_) + "%)" : "Downloading " + v;
    case Phase::kPreparing: return "Preparing " + v;
    case Phase::kReady: return manual_ ? "Open the installer for " + v : "Restart to update to " + v;
    default: return std::string();
  }
}

std::string Updater::Message() const {
  if (error_ != ErrorKind::kNone) return ErrorMessage(error_, detail_);
  const std::string v = "v" + version_;
  switch (phase_) {
    case Phase::kDisabled: return "Updates are off for test copies";
    case Phase::kIdle: return "Crescent Browser checks for updates automatically";
    case Phase::kChecking: return offer_kept_ ? "Crescent Browser " + v + " is available" : "Checking for updates\xE2\x80\xA6";
    case Phase::kUpToDate: return "Crescent Browser is up to date";
    case Phase::kAvailable: return "Crescent Browser " + v + " is available";
    case Phase::kDownloading: return progress_ >= 0 ? "Downloading " + v + " (" + std::to_string(progress_) + "%)" : "Downloading " + v;
    case Phase::kPreparing: return "Preparing " + v + "\xE2\x80\xA6";
    case Phase::kReady:
      return manual_ ? "Open the installer and drag Crescent Browser to Applications to update to " + v : "Restart to update to " + v;
    case Phase::kError: return ErrorMessage(error_, detail_);
  }
  return std::string();
}

std::string ErrorMessage(ErrorKind error, std::string_view detail) {
  std::string reason(detail);
  auto with = [&](const char* sentence) { return reason.empty() ? std::string(sentence) : std::string(sentence) + " (" + reason + ")"; };
  switch (error) {
    case ErrorKind::kNone: return std::string();
    case ErrorKind::kOffline: return "Couldn't check for updates. Crescent Browser couldn't reach the network.";
    case ErrorKind::kServerAnswered:
      return reason.empty() ? std::string("Couldn't check for updates (the server gave an error).")
                            : "Couldn't check for updates (the server answered " + reason + ").";
    case ErrorKind::kClock:
      return "Couldn't check for updates: the update information is out of date for this computer's clock. Check the date and time in its settings.";
    case ErrorKind::kNoUpdateInfo: return with("Couldn't read the update information.");
    case ErrorKind::kManifestRejected: return with("The update information could not be verified, so it was ignored.");
    case ErrorKind::kDownloadFailed: return with("The update could not be downloaded.");
    case ErrorKind::kVerifyFailed: return with("The downloaded update failed its safety checks and was thrown away.");
    case ErrorKind::kInstallFailed: return with("The update could not be installed.");
  }
  return std::string();
}

}  // namespace crescent::update
