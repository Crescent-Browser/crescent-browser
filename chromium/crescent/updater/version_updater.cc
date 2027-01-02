// Copyright 2026 Crescent Authors. MIT License.
// Settings > About on macOS and Windows: what Crescent's own updater is doing (docs/plans/in-app-updater.md). Takes the place of Chromium's
// version_updater_mac.mm and version_updater_basic.cc, which ask Google's updater and the upgrade detector.
#include "chrome/browser/ui/webui/help/version_updater.h"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

#include "base/functional/callback.h"
#include "base/memory/ptr_util.h"
#include "base/scoped_observation.h"
#include "base/strings/utf_string_conversions.h"
#include "build/build_config.h"
#include "crescent/updater/updater_service.h"
#include "native/core/update/updater.h"

namespace {

// Shows what the updater is doing, and starts the download when the person asked About for the update.
class CrescentVersionUpdater : public VersionUpdater, public crescent::updater::UpdaterService::Observer {
 public:
  CrescentVersionUpdater() = default;
  CrescentVersionUpdater(const CrescentVersionUpdater&) = delete;
  CrescentVersionUpdater& operator=(const CrescentVersionUpdater&) = delete;
  ~CrescentVersionUpdater() override = default;

  // VersionUpdater implementation.
  void CheckForUpdate(StatusCallback status_callback, PromoteCallback promote_callback) override {
    status_callback_ = std::move(status_callback);
    // "Automatically update for all users" is Keystone's: never shown.
    if (promote_callback) promote_callback.Run(PromotionState::PROMOTE_HIDDEN);
    auto* service = crescent::updater::UpdaterService::Get();
    if (!service || service->state().phase() == crescent::update::Phase::kDisabled) {
      // A plain line, not the enterprise icon DISABLED_BY_ADMIN draws: it is no policy.
      Report(Status::DEFERRED, 0, u"Updates are off for test copies");
      return;
    }
    observation_.Reset();
    observation_.Observe(service);
    // A person looking at About wants the update, not only to hear of it: an update found now is downloaded without another click.
    install_when_found_ = true;
    service->CheckNow();
    OnUpdaterChanged();
  }
#if BUILDFLAG(IS_MAC)
  void PromoteUpdater() override {}
#endif

  // UpdaterService::Observer:
  void OnUpdaterChanged() override {
    auto* service = crescent::updater::UpdaterService::Get();
    if (!service || !status_callback_) return;
    const crescent::update::Updater& state = service->state();
    using crescent::update::Phase;
    const std::u16string message = base::UTF8ToUTF16(state.Message());
    const std::string version = state.version();
    // The About page draws a message with no icon and no spinner for DEFERRED and FAILED_HTTP / FAILED_DOWNLOAD, a spinner for CHECKING and UPDATING,
    // and a Relaunch button only for NEARLY_UPDATED. An update that is on offer is therefore DEFERRED (its version in the message); About starts the
    // download itself when a check it asked for finds one (install_when_found_), and the sidebar row offers the click.
    switch (state.phase()) {
      case Phase::kDisabled:
        install_when_found_ = false;
        Report(Status::DEFERRED, 0, message);
        break;
      case Phase::kIdle:
      case Phase::kChecking: Report(Status::CHECKING, 0, message); break;
      case Phase::kUpToDate:
        install_when_found_ = false;
        Report(Status::UPDATED, 0, message);
        break;
      case Phase::kAvailable:
        if (state.error() != crescent::update::ErrorKind::kNone) {
          install_when_found_ = false;
          Report(Status::FAILED_DOWNLOAD, 0, message);  // the download or its checks failed: the reason, and the sidebar row still offers a retry
        } else if (install_when_found_) {
          install_when_found_ = false;  // once: a later offer in this About page waits for a click
          service->StartDownload();
        } else {
          Report(Status::DEFERRED, 0, message);  // "Crescent Browser v0.1.2 is available"
        }
        break;
      case Phase::kDownloading: Report(Status::UPDATING, std::max(state.progress_percent(), 0), message, version); break;
      case Phase::kPreparing: Report(Status::UPDATING, 100, message, version); break;
      case Phase::kReady:
        // Staged for a swap: Relaunch restarts to update. Staged as an installer only (the folder is not writable): nothing to relaunch, so no button.
        Report(state.manual_install() ? Status::DEFERRED : Status::NEARLY_UPDATED, 0, message, version);
        break;
      case Phase::kError:
        install_when_found_ = false;
        Report(Status::FAILED_HTTP, 0, message);
        break;
    }
  }

 private:
  void Report(Status status, int progress, const std::u16string& message, const std::string& version = std::string()) {
    if (status_callback_) status_callback_.Run(status, progress, /*rollback=*/false, /*powerwash=*/false, version, /*update_size=*/0, message);
  }

  StatusCallback status_callback_;
  bool install_when_found_ = false;
  base::ScopedObservation<crescent::updater::UpdaterService, crescent::updater::UpdaterService::Observer> observation_{this};
};

}  // namespace

std::unique_ptr<VersionUpdater> VersionUpdater::Create(content::WebContents* /* web_contents */) {
  return base::WrapUnique(new CrescentVersionUpdater());
}
