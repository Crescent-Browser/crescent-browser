// Copyright 2026 Crescent Authors. MIT License.
// The SuperBoost engine (v0.2 step 6, PR 5): reads the boost folders on a blocking sequence, holds the last good snapshot, and keeps the SuperBoost extension's script
// loader told what to register (superboost_plan.h, superboost_scripts.h). It knows no extension system and no tab: the loader is an interface, so the smoke drives it with
// a stand-in, and the tabs (superboost_service.cc) ask it what is registered and when that changes.
//
// Registered scripts are not persistent: they are made from the folders at every start and every change, so the config folder is the only truth. One registration pass
// runs at a time; a change while one runs is taken up when it is done. When the loader goes (the extension unloaded) the engine forgets what it had registered, and
// registers everything again when a loader comes back.
//
// A pass can fail, or never answer (Chromium keeps the old scripts and never runs the callback when it cannot allocate the shared memory it hands to its renderers). A
// pass that does not answer in time is ended as a failure, and a failed pass is tried again after a wait that grows, until one succeeds. What was acknowledged is kept
// apart from what may or may not be registered (a script a pass was changing, or left in an unknown state): registered() has both, for the pages to look at.
#ifndef CRESCENT_SUPERBOOST_ENGINE_H_
#define CRESCENT_SUPERBOOST_ENGINE_H_

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "crescent/superboost_plan.h"
#include "crescent/superboost_script_policy.h"
#include "extensions/common/user_script.h"

namespace crescent {

// The extension's script loader, as the engine needs it. Chromium's ExtensionUserScriptLoader behind it (superboost_service.cc); the smoke's is a stand-in. `done` gets
// whether Chromium took the change.
class SuperBoostLoader {
 public:
  using Done = base::OnceCallback<void(bool ok)>;
  virtual ~SuperBoostLoader() = default;
  // Registers `scripts` (their ids are `ids`), replacing any of those ids that are registered.
  virtual void Replace(extensions::UserScriptList scripts, std::set<std::string> ids, Done done) = 0;
  // Unregisters every script with one of `ids`.
  virtual void Remove(std::set<std::string> ids, Done done) = 0;
  // Sets up the user-script worlds of these boosts (the plan's content security policy, and messaging) and takes down those of other boosts. Told before the scripts of
  // those worlds are registered.
  virtual void ConfigureWorlds(const std::set<std::string>& world_ids) {}
};

class SuperBoostEngine {
 public:
  SuperBoostEngine(base::FilePath config_folder, config::Os os, scoped_refptr<base::SequencedTaskRunner> blocking_runner, base::FilePath home_folder = base::FilePath());
  SuperBoostEngine(const SuperBoostEngine&) = delete;
  SuperBoostEngine& operator=(const SuperBoostEngine&) = delete;
  ~SuperBoostEngine();

  // Reads the folders again, and then registers what changed. A read that is under way is followed by another. Asynchronous.
  void Rescan();

  // The loader the engine registers with: set when the extension has loaded, null when it is unloaded. Everything is then registered again.
  void SetLoader(SuperBoostLoader* loader);

  // What decides whether a script runs beyond the folders: safe mode and the Profile's record of the Scripts switch. With none set, no script runs. A change is
  // registered and told as a change of the snapshot is.
  void SetScriptGate(SuperBoostScriptGate gate);
  const SuperBoostScriptGate& script_gate() const { return gate_; }
  // Told the boosts whose approval a read found to be for another script or other hashed keys. The engine has dropped them already; the owner forgets them for good.
  using Revoked = base::RepeatingCallback<void(const std::vector<std::string>&)>;
  void SetRevokedCallback(Revoked revoked) { revoked_ = std::move(revoked); }

  // What was last read (empty before the first read ends); the snapshot is never changed once given out.
  std::shared_ptr<const SuperBoostSnapshot> snapshot() const { return snapshot_; }
  // What the loader has been given: the scripts it has taken, and those that may or may not be registered now (superboost_plan.h, SuperBoostRegisteredSet). Never changed
  // once given out.
  std::shared_ptr<const SuperBoostRegisteredSet> registered() const { return registered_; }
  // Whether a first read has ended.
  bool has_read() const { return has_read_; }
  // Whether the loader has taken everything the snapshot asks for.
  bool registration_current() const { return loader_ && !registering_ && !read_pending_ && registered_for_ == snapshot_generation_; }
  // How long a pass may wait for the loader's answer, and how long after a failed pass the next is tried (doubled each time, up to `retry_max`).
  struct Timing {
    base::TimeDelta answer = base::Seconds(30);
    base::TimeDelta retry_first = base::Seconds(5);
    base::TimeDelta retry_max = base::Minutes(5);
  };
  void SetTimingForTesting(const Timing& timing) { timing_ = timing; }
  // How many reads and registration passes have ended (for tests).
  int reads_for_testing() const { return reads_; }
  int passes_for_testing() const { return passes_; }

  // `callback` runs when the snapshot changed (a read that found something different) and when the set of registered stylesheets changed.
  base::CallbackListSubscription Subscribe(base::RepeatingClosure callback);

 private:
  struct Pass;

  void OnRead(SuperBoostSnapshot read);
  std::vector<std::string> DropOutdatedApprovals();
  void Register();
  void StepRemove();
  void OnRemoved(bool ok);
  void StepReplace();
  void OnReplaced(bool ok);
  void FinishPass(bool ok);
  void PublishRegistered();
  void StartAnswerTimer(bool replacing);
  void OnAnswerTimeout();
  void Retry();

  const base::FilePath config_folder_;
  const base::FilePath home_folder_;
  const config::Os os_;
  scoped_refptr<base::SequencedTaskRunner> runner_;
  raw_ptr<SuperBoostLoader> loader_ = nullptr;
  std::shared_ptr<const SuperBoostSnapshot> snapshot_;
  std::shared_ptr<const SuperBoostRegisteredSet> registered_;
  // What the loader has taken, by Chromium's id: a fingerprint of the script (its patterns, frames and stylesheet addresses), and the script.
  std::map<std::string, std::string> fingerprints_;
  std::map<std::string, SuperBoostRegistration> acknowledged_;
  // Versions of a script that may be registered although the loader has not said so: while a pass changes or removes it, and after a pass that failed or did not answer.
  std::map<std::string, std::vector<SuperBoostRegistration>> possible_;
  // The boost scripts (script.js), by Chromium's id, that may be registered: every one that was asked for and not yet acknowledged as removed, also after a
  // replacement that failed. A script that is no longer to run is removed for as long as its id is here. Their fingerprints are in fingerprints_.
  std::set<std::string> maybe_scripts_;
  SuperBoostScriptGate gate_;
  Revoked revoked_;
  // The approvals there were when the read under way began: a read says nothing about one made after it began.
  SuperBoostScriptApprovals checked_;
  std::unique_ptr<Pass> pass_;
  std::string snapshot_key_;
  bool has_read_ = false;
  bool read_pending_ = false;
  bool rescan_ = false;
  bool registering_ = false;
  bool replacing_ = false;  // the pass's step that waits for the loader: the replacement, not the removal
  bool register_again_ = false;
  int snapshot_generation_ = 0;
  int registered_for_ = -1;
  int pass_generation_ = 0;
  int reads_ = 0;
  int passes_ = 0;
  Timing timing_;
  base::TimeDelta retry_after_;
  base::OneShotTimer answer_timer_;
  base::OneShotTimer retry_timer_;
  base::RepeatingClosureList changed_;
  base::WeakPtrFactory<SuperBoostEngine> weak_factory_{this};       // reads
  base::WeakPtrFactory<SuperBoostEngine> pass_factory_{this};       // registration passes: ended when the loader goes
};

}  // namespace crescent

#endif  // CRESCENT_SUPERBOOST_ENGINE_H_
