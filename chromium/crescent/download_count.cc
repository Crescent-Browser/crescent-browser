// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/download_count.h"

#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/task/single_thread_task_runner.h"
#include "chrome/browser/download/bubble/download_bubble_utils.h"
#include "chrome/browser/download/download_core_service.h"
#include "chrome/browser/download/download_core_service_factory.h"
#include "chrome/browser/download/download_crx_util.h"
#include "chrome/browser/profiles/profile.h"
#include "components/download/public/common/download_item.h"
#include "content/public/browser/download_manager.h"
#include "crescent/download_choices.h"
#include "crescent/download_choices_chromium.h"
#include "crescent/download_indicator_policy.h"
#include "crescent/download_manager_signal.h"

namespace crescent {
namespace {

DownloadActivity ActivityOf(Profile* profile, download::DownloadItem* item) {
  const bool in_progress = item->GetState() == download::DownloadItem::IN_PROGRESS;
  return {
      .in_progress = in_progress,
      .paused = item->IsPaused(),
      // Dangerous, insecure or waiting for an answer to a scan prompt, as
      // Chromium's own download button judges it (a scan under way runs).
      .held = in_progress && !IsItemInProgress(item),
      .awaiting_target = item->GetTargetFilePath().empty(),
      .transient = item->IsTransient(),
      .extension_install = download_crx_util::IsTrustedExtensionDownload(profile, *item),
  };
}

// Whether `item` waits for the person. Only a held download is read, by
// Chromium's own popup model.
bool WaitsForChoice(download::DownloadItem* item) {
  return item->GetState() == download::DownloadItem::IN_PROGRESS && !item->IsTransient() &&
         (item->IsDangerous() || item->IsInsecure()) && PlanDownloadRow(ReadDownload(item).facts).needs_choice;
}

bool Set(std::set<std::string>& set, const std::string& guid, bool in) {
  return in ? set.insert(guid).second : set.erase(guid) > 0;
}

}  // namespace

DownloadCount::DownloadCount(Profile* profile, base::RepeatingClosure changed)
    : profile_(profile), changed_(std::move(changed)) {
  auto* service = DownloadCoreServiceFactory::GetForBrowserContext(profile_);
  if (service && service->HasCreatedDownloadManager()) {
    Attach();
    return;
  }
  made_ = WatchDownloadManagers(base::BindRepeating(&DownloadCount::ManagerMade, base::Unretained(this)));
}

DownloadCount::~DownloadCount() = default;

void DownloadCount::ManagerMade(content::BrowserContext* context) {
  if (context != profile_) return;
  // The manager is still being set up.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&DownloadCount::Attach, weak_.GetWeakPtr()));
}

void DownloadCount::Attach() {
  if (notifier_) return;
  made_ = {};
  notifier_ = std::make_unique<download::AllDownloadItemNotifier>(profile_->GetDownloadManager(), this);
  // The notifier reports only what is made from now on.
  content::DownloadManager::DownloadVector items;
  notifier_->GetManager()->GetAllDownloads(&items);
  for (download::DownloadItem* item : items) {
    if (CountsAsActive(ActivityOf(profile_, item))) active_.insert(item->GetGuid());
    if (WaitsForChoice(item)) waiting_.insert(item->GetGuid());
  }
  WatchWaiting();
  if (!active_.empty() || !waiting_.empty()) changed_.Run();
}

void DownloadCount::OnDownloadCreated(content::DownloadManager*, download::DownloadItem* item) {
  Look(item);
}
void DownloadCount::OnDownloadUpdated(content::DownloadManager*, download::DownloadItem* item) {
  Look(item);
}
void DownloadCount::OnDownloadRemoved(content::DownloadManager*, download::DownloadItem* item) {
  Forget(item->GetGuid());
}
void DownloadCount::OnDownloadDestroyed(content::DownloadManager*, download::DownloadItem* item) {
  Forget(item->GetGuid());
}
// The Profile is closing, and its windows with it: nothing is told.
void DownloadCount::OnManagerGoingDown(content::DownloadManager*) {
  active_.clear();
  waiting_.clear();
  expiry_.Stop();
}

void DownloadCount::Look(download::DownloadItem* item) {
  const bool active = Set(active_, item->GetGuid(), CountsAsActive(ActivityOf(profile_, item)));
  const bool waiting = Set(waiting_, item->GetGuid(), WaitsForChoice(item));
  WatchWaiting();
  if (active || waiting) changed_.Run();
}

void DownloadCount::Forget(const std::string& guid) {
  const bool active = active_.erase(guid) > 0;
  const bool waiting = waiting_.erase(guid) > 0;
  WatchWaiting();
  if (active || waiting) changed_.Run();
}

void DownloadCount::LookAgain() {
  content::DownloadManager* manager = notifier_ ? notifier_->GetManager() : nullptr;
  if (!manager) return;
  for (const std::string& guid : std::vector<std::string>(waiting_.begin(), waiting_.end())) {
    if (download::DownloadItem* item = manager->GetDownloadByGuid(guid)) {
      Look(item);
    } else {
      Forget(guid);
    }
  }
}

void DownloadCount::WatchWaiting() {
  if (waiting_.empty()) {
    expiry_.Stop();
  } else if (!expiry_.IsRunning()) {
    expiry_.Start(FROM_HERE, base::Seconds(5), base::BindRepeating(&DownloadCount::LookAgain, base::Unretained(this)));
  }
}

}  // namespace crescent
