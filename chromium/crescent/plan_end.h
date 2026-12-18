// Copyright 2026 Crescent Authors. MIT License.
// What this Mac does when a Crescent Cloud plan ends: one object for the whole browser that reports this computer to the account service, reads its status, keeps it, moves the library when
// asked (hosted_move.h) and tells the screens. The rules are plan_end_policy.h's and the order things are done in plan_end_engine.h's; this is the browser's side of them: the account's
// session, the move, the disk, Local State and the clock. No screen and no text: the screens read view() and call the choices below (plan_end_cover.h). UI thread only.
//
// It speaks for the one account signed in among the loaded Profiles. With none loaded it shows what was last read for the account Local State knows a closed Profile to be signed in to, and
// asks nothing; with several different accounts signed in it does nothing, as a move does not start then either.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/no_destructor.h"
#include "base/scoped_observation.h"
#include "base/timer/timer.h"
#include "chrome/browser/ui/browser_window/public/browser_collection_observer.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "crescent/plan_end_engine.h"
#include "crescent/plan_end_text.h"

class BrowserWindowInterface;
class Profile;

namespace base {
class SequencedTaskRunner;
}

namespace crescent::plan_end {

class PlanEnd : private Host, private BrowserCollectionObserver {
 public:
  static PlanEnd* Get();

  // At the first window, after HostedMove::Resume has taken up a move kept here: what is written down is read, and the service asked. A no-op after the first call.
  void Start();
  // A window of `profile` is being set up (asked on every change of it: nothing happens after the first time for a Profile). A Profile known to be signed in to an account has its session
  // read, so that this computer can speak as that account.
  void WindowOpened(Profile* profile);

  const View& view() const { return shown_ ? shown_->facts.view : engine_.view(); }
  base::CallbackListSubscription Subscribe(base::RepeatingClosure callback) { return callbacks_.Add(std::move(callback)); }
  // QA only: the case the screens draw in place of the real one, with made-up computers (plan_end_text.h: QaShown). While it is set, no choice below reaches the service or the account.
  const std::optional<Shown>& shown() const { return shown_; }

  // The person's choices (plan_end_engine.h). `done` runs once with "" or a code; a second choice while one is on its way is "busy".
  using Done = base::OnceCallback<void(std::string)>;
  void Claim(Done done);
  void Retarget(const std::string& computer, Done done);
  void SpaceCheck(bool later, Done done);  // Try again (later false) and Later
  void CancelPlan(Done done);              // "moving": the library is coming here first
  void ResumePlan(Done done);
  void Read();     // reads the status now
  void SignOut();  // signs out the Profile that speaks, so that signing in again can give it a computer's session

 private:
  friend class base::NoDestructor<PlanEnd>;
  PlanEnd();
  ~PlanEnd() override;

  // Host (plan_end_engine.h).
  Account account() override;
  bool StillSignedIn(const std::string& account) override;
  Here here(const std::string& account) override;
  void Send(const std::string& method, const std::string& path, const std::string& body, std::function<void(int, std::string)> done) override;
  void Measure(std::function<void(int64_t, int64_t)> done) override;
  void StartHome(int64_t choice_version, std::function<void(std::string)> done) override;
  void StartUpload(std::function<void(std::string)> done) override;
  void CancelMove() override;
  void RetryMove() override;
  std::string Load() override;
  void Save(const std::string& text) override;
  int64_t Now() override;
  void Wake(int64_t delay_ms) override;
  void ViewChanged() override;
  void Trace(const std::string& line) override;

  // BrowserCollectionObserver.
  void OnBrowserActivated(BrowserWindowInterface* browser) override;

  void Touched();
  void Tick();
  void ReadName();
  void MeasureLibrary(std::function<void(int64_t, int64_t)> done, int64_t free_bytes);

  // QA (never in a released build): commands from a file, a status from a file instead of the service, and a trace.
  void StartQa();
  void QaPoll();
  void OnQa(std::string text);
  Done QaDone(const char* command);
  // True when a case is being shown: the choice is answered as if it had gone through, and nothing is asked of anyone.
  bool Pretend(Done& done);

  Engine engine_{this};
  bool started_ = false;
  base::FilePath speaker_;  // the Profile whose session speaks
  std::string name_;        // what this Mac is called, "" until it is known
  std::optional<Shown> shown_;
  base::OneShotTimer wake_;
  base::RepeatingTimer qa_timer_;
  scoped_refptr<base::SequencedTaskRunner> files_;  // the QA files, in order
  base::RepeatingClosureList callbacks_;
  base::CallbackListSubscription move_subscription_, join_subscription_, sync_subscription_, hub_subscription_, share_subscription_;
  base::ScopedObservation<GlobalBrowserCollection, BrowserCollectionObserver> windows_{this};
};

}  // namespace crescent::plan_end
