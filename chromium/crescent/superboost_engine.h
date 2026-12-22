// Copyright 2026 Crescent Authors. MIT License.
// The SuperBoost engine (v0.2 step 6, PR 5): reads the boost folders on a blocking sequence, holds the last good snapshot, and keeps the SuperBoost extension's script
// loader told what to register (superboost_plan.h, superboost_scripts.h). It knows no extension system and no tab: the loader is an interface, so the smoke drives it with
// a stand-in, and the tabs (superboost_service.cc) ask it what is registered and when that changes.
//
// Registered scripts are not persistent: they are made from the folders at every start and every change, so the config folder is the only truth. One registration pass
// runs at a time; a change while one runs is taken up when it is done. When the loader goes (the extension unloaded) the engine forgets what it had registered, and
// registers everything again when a loader comes back.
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
#include "crescent/superboost_plan.h"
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
};

class SuperBoostEngine {
 public:
  SuperBoostEngine(base::FilePath config_folder, config::Os os, scoped_refptr<base::SequencedTaskRunner> blocking_runner);
  SuperBoostEngine(const SuperBoostEngine&) = delete;
  SuperBoostEngine& operator=(const SuperBoostEngine&) = delete;
  ~SuperBoostEngine();

  // Reads the folders again, and then registers what changed. A read that is under way is followed by another. Asynchronous.
  void Rescan();

  // The loader the engine registers with: set when the extension has loaded, null when it is unloaded. Everything is then registered again.
  void SetLoader(SuperBoostLoader* loader);

  // What was last read (empty before the first read ends); the snapshot is never changed once given out.
  std::shared_ptr<const SuperBoostSnapshot> snapshot() const { return snapshot_; }
  // The urls of the stylesheets the loader has been given and has taken (the registered scripts' CSS), as of the last finished pass.
  std::shared_ptr<const std::set<std::string>> registered_urls() const { return registered_urls_; }
  // Whether a first read has ended.
  bool has_read() const { return has_read_; }
  // Whether the loader has taken everything the snapshot asks for.
  bool registration_current() const { return loader_ && !registering_ && !read_pending_ && registered_for_ == snapshot_generation_; }
  // How many reads and registration passes have ended (for tests).
  int reads_for_testing() const { return reads_; }
  int passes_for_testing() const { return passes_; }

  // `callback` runs when the snapshot changed (a read that found something different) and when the set of registered stylesheets changed.
  base::CallbackListSubscription Subscribe(base::RepeatingClosure callback);

 private:
  struct Pass;

  void OnRead(SuperBoostSnapshot read);
  void Register();
  void StepRemove();
  void OnRemoved(bool ok);
  void StepReplace();
  void OnReplaced(bool ok);
  void FinishPass(bool ok);
  void PublishRegistered();

  const base::FilePath config_folder_;
  const config::Os os_;
  scoped_refptr<base::SequencedTaskRunner> runner_;
  raw_ptr<SuperBoostLoader> loader_ = nullptr;
  std::shared_ptr<const SuperBoostSnapshot> snapshot_;
  std::shared_ptr<const std::set<std::string>> registered_urls_;
  // What the loader has, by Chromium's id: a fingerprint of the script (its patterns, frames and stylesheet addresses), and its stylesheets' addresses.
  std::map<std::string, std::string> registered_;
  std::map<std::string, std::vector<std::string>> registered_by_id_;
  std::unique_ptr<Pass> pass_;
  std::string snapshot_key_;
  bool has_read_ = false;
  bool read_pending_ = false;
  bool rescan_ = false;
  bool registering_ = false;
  bool register_again_ = false;
  int snapshot_generation_ = 0;
  int registered_for_ = -1;
  int pass_generation_ = 0;
  int reads_ = 0;
  int passes_ = 0;
  base::RepeatingClosureList changed_;
  base::WeakPtrFactory<SuperBoostEngine> weak_factory_{this};       // reads
  base::WeakPtrFactory<SuperBoostEngine> pass_factory_{this};       // registration passes: ended when the loader goes
};

}  // namespace crescent

#endif  // CRESCENT_SUPERBOOST_ENGINE_H_
