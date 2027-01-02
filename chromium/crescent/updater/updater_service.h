// Copyright 2026 Crescent Authors. MIT License.
// The in-app updater's browser service (docs/plans/in-app-updater.md): one per browser, on the UI thread. It owns the state machine
// (native/core/update/updater.h), asks the website's release pointer and GitHub for the newest desktop release, checks the signed manifest,
// downloads and checks the installer, stages the app and starts the swap helper, which waits for the browser to quit. It decides nothing itself: every
// rule is in native/core/update and updater_policy.h. macOS and Windows; what differs is behind updater_install.h.
#ifndef CRESCENT_UPDATER_UPDATER_SERVICE_H_
#define CRESCENT_UPDATER_UPDATER_SERVICE_H_

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/observer_list.h"
#include "base/observer_list_types.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/timer/wall_clock_timer.h"
#include "crescent/updater/updater_install.h"
#include "crescent/updater/updater_policy.h"
#include "native/core/update/manifest.h"
#include "native/core/update/pointer.h"
#include "native/core/update/updater.h"
#include "url/gurl.h"

namespace network {
class SimpleURLLoader;
}

namespace crescent::updater {

class UpdaterService {
 public:
  class Observer : public base::CheckedObserver {
   public:
    // The state, the offered version or the progress changed.
    virtual void OnUpdaterChanged() = 0;
  };

  // Starts the one service of the browser (ChromeBrowserMainParts, after the browser process is up); Stop() ends it (before it goes down).
  static void Start(const base::FilePath& user_data_dir);
  static void Stop();
  // Null before Start, after Stop, and in a browser that never started it.
  static UpdaterService* Get();

  ~UpdaterService();
  UpdaterService(const UpdaterService&) = delete;
  UpdaterService& operator=(const UpdaterService&) = delete;

  void AddObserver(Observer* observer) { observers_.AddObserver(observer); }
  void RemoveObserver(Observer* observer) { observers_.RemoveObserver(observer); }

  const update::Updater& state() const { return updater_; }
  // The running app's own version ("0.1.1"), for Settings > About.
  const std::string& crescent_version() const { return running_version_; }
  Identity identity() const { return identity_; }

  // What the person can do.
  void CheckNow();
  void StartDownload();     // the sidebar row's click, or About's after a check that found one
  // Restart to update: asks the swap helper to open the new app after it swaps, then quits normally. Opens the installer instead when the folder is not
  // writable. (A plain quit with an update staged swaps too, and opens nothing.)
  void RestartToUpdate();
  void Dismiss();

 private:
  struct Fetched {
    std::optional<std::string> body;
    int http_status = 0;  // 0: no response
    int net_error = 0;
    bool redirect_refused = false;
  };

  UpdaterService(const base::FilePath& user_data_dir, TestSwitches test);

  void ScheduleNextCheck(base::TimeDelta at_least = base::TimeDelta());
  void Tick();
  void BeginCheck();
  void LookForPendingUpdate();
  void OnPendingUpdate(std::optional<PendingUpdate> pending);
  bool UsesTestEndpoints(const GURL& url) const;
  void Fetch(const GURL& url, size_t max_bytes, base::OnceCallback<void(Fetched)> done);
  update::CheckResult Failure(const Fetched& fetched) const;
  void OnPointer(Fetched fetched);
  void OnManifest(update::Pointer pointer, std::string installer, Fetched fetched);
  void FinishCheck(const update::CheckResult& result);
  void BeginDownload();
  void OnDownloadFolder(base::FilePath dir);
  void OnDownloaded(base::FilePath file);
  void OnDownloadChecked(base::FilePath file, update::Result result);
  void OnStaged(StageResult result);
  void OnHelperStarted(bool started);
  void OnRelaunchRequested(bool requested);
  void OnClosingAllBrowsers(bool closing);
  void OnRelaunchTimeout();
  void WithdrawRelaunch();
  void DiscardDownload();
  void Changed();

  update::Context ContextNow(const std::string& arch) const;
  std::string Salt();
  int64_t InstalledBuild() const;

  Identity identity_;
  TestSwitches test_;
  std::vector<update::PinnedKey> keys_;
  GURL pointer_url_;
  base::FilePath running_bundle_, download_dir_;
  std::string running_bundle_id_, running_version_, architecture_, os_version_;
  int64_t running_update_build_ = 0;  // CrescentUpdateBuild in the signed Info.plist: preferred over Local State
  update::Updater updater_;
  std::optional<update::Manifest> offered_;  // the verified manifest of the offer
  std::string offered_tag_, offered_arch_;
  base::FilePath staged_app_, staged_dmg_;
  bool pending_looked_ = false;  // whether an update of an earlier run that waits for this browser was looked for (soon after the start)
  bool check_waits_ = false;     // a check was asked for before that
  bool relaunch_requested_ = false;
  bool quit_in_progress_ = false;  // the browser is closing its windows (it may wait on a "Leave site?" prompt)
  // The request file is written and taken back on this one sequence, so a withdrawal always comes after its request, and it is not skipped at shutdown.
  scoped_refptr<base::SequencedTaskRunner> relaunch_runner_;
  CancelFlag cancel_ = std::make_shared<std::atomic<bool>>(false);
  std::unique_ptr<network::SimpleURLLoader> loader_;
  base::WallClockTimer check_timer_;
  base::OneShotTimer relaunch_timer_;
  base::OneShotTimer pending_timer_;
  base::CallbackListSubscription closing_subscription_;
  base::ObserverList<Observer> observers_;
  // An observer may act on the service while it is told of a change (About starts the download when an update is offered); the change that causes
  // is told once the current round is done, instead of re-entering the observer list.
  bool notifying_ = false;
  bool change_pending_ = false;
  base::WeakPtrFactory<UpdaterService> weak_factory_{this};
};

}  // namespace crescent::updater

#endif  // CRESCENT_UPDATER_UPDATER_SERVICE_H_
