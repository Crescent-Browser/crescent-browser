// Copyright 2026 Crescent Authors. MIT License.
// How many downloads of one Profile are transferring now
// (crescent/download_indicator_policy.h, CountsAsActive) and how many wait for
// a choice (crescent/download_choices.h, needs_choice), for the download
// buttons; and what the ring around them shows (DownloadRingOf), which asks
// whether a download finished since somebody looked at a list of them: one
// answer for all windows of the Profile, for as long as the browser runs. A
// private window's Profile has downloads of its own. It never makes
// the Profile's download manager: it counts once there is one
// (crescent/download_manager_signal.h). Compiled into
// //crescent:download_count.
#pragma once

#include <map>
#include <memory>
#include <set>
#include <string>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/memory/raw_ptr.h"
#include "base/timer/timer.h"
#include "components/download/content/public/all_download_item_notifier.h"
#include "crescent/download_indicator_policy.h"

class Profile;
namespace content {
class BrowserContext;
}

namespace crescent {

// Somebody looked at the list of `profile`'s downloads: the finished ones are
// not news any more, in any of its windows.
void MarkDownloadsSeen(Profile* profile);

class DownloadCount : public download::AllDownloadItemNotifier::Observer {
 public:
  // Counts `profile`'s downloads and runs `changed` when a count or the ring changes.
  DownloadCount(Profile* profile, base::RepeatingClosure changed);
  DownloadCount(const DownloadCount&) = delete;
  DownloadCount& operator=(const DownloadCount&) = delete;
  ~DownloadCount() override;

  int count() const { return static_cast<int>(active_.size()); }
  int waiting() const { return static_cast<int>(waiting_.size()); }
  const DownloadRing& ring() const { return ring_; }
  bool attached() const { return !!notifier_; }

 private:
  // download::AllDownloadItemNotifier::Observer:
  void OnDownloadCreated(content::DownloadManager*, download::DownloadItem* item) override;
  void OnDownloadUpdated(content::DownloadManager*, download::DownloadItem* item) override;
  void OnDownloadRemoved(content::DownloadManager*, download::DownloadItem* item) override;
  void OnDownloadDestroyed(content::DownloadManager*, download::DownloadItem* item) override;
  void OnManagerGoingDown(content::DownloadManager*) override;

  // Chromium made a download manager: this Profile's, perhaps.
  void ManagerMade(content::BrowserContext* context);
  // Counts the manager's downloads from now on.
  void Attach();
  // Both return whether a count or the ring changed.
  bool Read(download::DownloadItem* item);
  bool UpdateRing();
  void SeenChanged();
  void Look(download::DownloadItem* item);
  void Forget(const std::string& guid);
  // A warning leaves Chromium's popup five minutes after it is shown, with no
  // word from the download.
  void LookAgain();
  void WatchWaiting();

  const raw_ptr<Profile> profile_;
  base::RepeatingClosure changed_;
  std::set<std::string> active_, waiting_;
  std::map<std::string, DownloadUnderWay> under_way_;  // The active ones, and the paused.
  std::set<std::string> began_;  // Seen unfinished since this began to count.
  DownloadRing ring_;
  base::CallbackListSubscription seen_;
  base::RepeatingTimer expiry_;
  base::CallbackListSubscription made_;
  // After what it calls back into, so it goes before it.
  std::unique_ptr<download::AllDownloadItemNotifier> notifier_;
  base::WeakPtrFactory<DownloadCount> weak_{this};
};

}  // namespace crescent
