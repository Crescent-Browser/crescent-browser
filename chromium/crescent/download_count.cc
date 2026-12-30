// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/download_count.h"

#include <memory>
#include <set>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/supports_user_data.h"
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

// The downloads of a Profile that finished while the browser ran and that nobody
// has seen in a list yet. Kept with the Profile, so every window says the same.
class UnseenDownloads : public base::SupportsUserData::Data {
 public:
  static UnseenDownloads& Of(Profile* profile) {
    static const char kKey = 0;
    if (!profile->GetUserData(&kKey)) profile->SetUserData(&kKey, std::make_unique<UnseenDownloads>());
    return *static_cast<UnseenDownloads*>(profile->GetUserData(&kKey));
  }
  bool any() const { return !guids_.empty(); }
  void Add(const std::string& guid) {
    if (guids_.insert(guid).second && guids_.size() == 1) changed_.Notify();
  }
  void Remove(const std::string& guid) {
    if (guids_.erase(guid) && guids_.empty()) changed_.Notify();
  }
  void Clear() {
    if (guids_.empty()) return;
    guids_.clear();
    changed_.Notify();
  }
  base::CallbackListSubscription Watch(base::RepeatingClosure changed) { return changed_.Add(std::move(changed)); }

 private:
  std::set<std::string> guids_;
  base::RepeatingClosureList changed_;
};

}  // namespace

void MarkDownloadsSeen(Profile* profile) {
  if (profile) UnseenDownloads::Of(profile).Clear();
}

DownloadCount::DownloadCount(Profile* profile, base::RepeatingClosure changed)
    : profile_(profile), changed_(std::move(changed)) {
  seen_ = UnseenDownloads::Of(profile_).Watch(base::BindRepeating(&DownloadCount::SeenChanged, base::Unretained(this)));
  UpdateRing();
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
  bool changed = false;
  for (download::DownloadItem* item : items) changed |= Read(item);
  changed |= UpdateRing();
  WatchWaiting();
  if (changed) changed_.Run();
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
  under_way_.clear();
  began_.clear();
  ring_ = {};
  expiry_.Stop();
}

bool DownloadCount::Read(download::DownloadItem* item) {
  const std::string& guid = item->GetGuid();
  DownloadActivity activity = ActivityOf(profile_, item);
  const bool active = Set(active_, guid, CountsAsActive(activity));
  const bool waiting = Set(waiting_, guid, WaitsForChoice(item));
  // Seen under way here (a small file can be done before it ever counts), and
  // not read from the history: once it is complete, it is news.
  if (activity.in_progress) {
    if (!activity.transient) began_.insert(guid);
  } else if (began_.erase(guid) && item->GetState() == download::DownloadItem::COMPLETE && !activity.extension_install) {
    UnseenDownloads::Of(profile_).Add(guid);
  }
  // The ring shows a paused one too.
  const bool paused = std::exchange(activity.paused, false);
  if (CountsAsActive(activity)) {
    under_way_[guid] = {.started = item->GetStartTime().ToDeltaSinceWindowsEpoch().InMicroseconds(),
                        .paused = paused,
                        .received = item->GetReceivedBytes(),
                        .total = item->GetTotalBytes()};
  } else {
    under_way_.erase(guid);
  }
  return active || waiting;
}

bool DownloadCount::UpdateRing() {
  std::vector<DownloadUnderWay> under_way;
  for (const auto& [guid, download] : under_way_) under_way.push_back(download);
  const DownloadRing ring = DownloadRingOf(under_way, UnseenDownloads::Of(profile_).any());
  return std::exchange(ring_, ring) != ring;
}

void DownloadCount::SeenChanged() {
  if (UpdateRing()) changed_.Run();
}

void DownloadCount::Look(download::DownloadItem* item) {
  const bool read = Read(item);
  const bool ring = UpdateRing();
  WatchWaiting();
  if (read || ring) changed_.Run();
}

void DownloadCount::Forget(const std::string& guid) {
  const bool active = active_.erase(guid) > 0;
  const bool waiting = waiting_.erase(guid) > 0;
  under_way_.erase(guid);
  began_.erase(guid);
  // Taken off the list: there is nothing to look at any more.
  UnseenDownloads::Of(profile_).Remove(guid);
  const bool ring = UpdateRing();
  WatchWaiting();
  if (active || waiting || ring) changed_.Run();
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
