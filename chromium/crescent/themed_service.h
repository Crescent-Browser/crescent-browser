// Copyright 2026 Crescent Authors. MIT License.
// The theme templates' service (v0.2 step 6, docs/plans/v0.2/themes-boosts-mods.md A2). One for the whole browser, on the UI thread. It decides when a pass of the engine
// (crescent/themed_engine.h) runs, hands it the look to follow, and tells the config status and the `themed-written` hook what came of it.
//
// When a pass runs: at startup, when the followed look changes (a theme chosen or edited, or with follow = "space" another Space shown), when a template or
// local/themed.toml changes (the config service's signal, ConfigService::SubscribeToThemed), and when asked (RunNow). Asks are collected: a pass runs once, kThemedCollectMs
// (2 seconds) after the first ask of a burst. A pass that finds every file as it should be writes nothing and tells nobody.
//
// A hook that edits a template or local/themed.toml starts a pass, whose files it may edit again: after kThemedHookEchoLimit passes in a row that were started by a change
// within kThemedHookEchoMs of the hook's last run, the hook is paused (config::ThemedHookGuard) until a change that did not follow it, and the status says so.
//
// Going away: passes that are queued are cancelled, and a pass in flight finishes the file it is writing and starts no other (ThemedRunRequest::cancel).
//
// What the service does not do: it never writes a file itself, never reads a Profile (the host hands the looks over), and never runs in safe mode or where this run may
// not write the person's files (a test copy with its own data folder and the person's config folder): there it only checks.
#ifndef CRESCENT_THEMED_SERVICE_H_
#define CRESCENT_THEMED_SERVICE_H_

#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/threading/sequence_bound.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "crescent/themed_engine.h"
#include <native/core/config/themed.h>
#include <native/core/config/themed_status.h>

namespace crescent {

class ConfigService;

// What the service needs of the browser. The browser's implementation reads Profiles and fires hooks (crescent/hooks_browser.cc); the smoke makes its own.
class ThemedHost {
 public:
  virtual ~ThemedHost() = default;
  // The looks to follow, on the UI thread, when a pass is about to be asked for: the Profile's, and the Space in front's where a window shows one. False: there is no
  // look yet (no window); the pass waits for NoteLookMayHaveChanged.
  virtual bool Looks(ThemedLook* profile, std::optional<ThemedLook>* space) = 0;
  // This computer's home, the config folder and the names of local/paths.toml, for a target's path, on the UI thread. Nothing here may block.
  virtual config::PlaceInputs Places() = 0;
  // What fills in the folders that cost a call to the system (Documents, Desktop, Downloads). It runs on the pass's own sequence, not the UI thread, and may block; it
  // must not make a folder, and must not touch the host or any UI-thread object (the host may be gone by then).
  virtual base::RepeatingCallback<void(config::PlaceInputs*)> SystemFolders() = 0;
  // A pass wrote at least one file, and every file is in place: the full path of each. Runs the `themed-written` hook. `done` runs, on the UI thread, when the hook has
  // ended (at once when none runs); the service uses it to tell a hook's own edits from the person's (config::ThemedHookGuard).
  virtual void Written(const std::vector<std::string>& paths, base::OnceClosure done) = 0;
};

struct ThemedServiceOptions {
  ThemedServiceOptions();
  ThemedServiceOptions(const ThemedServiceOptions&);
  ThemedServiceOptions(ThemedServiceOptions&&);
  ThemedServiceOptions& operator=(const ThemedServiceOptions&);
  ThemedServiceOptions& operator=(ThemedServiceOptions&&);
  ~ThemedServiceOptions();

  base::FilePath data_folder;  // the browser's data folder: the hash record is kept in it, and no target may be inside it
  base::FilePath app_bundle;   // no target may be inside it
  // A run that is not asked to collect waits this long after the first ask. Tests make it short.
  base::TimeDelta collect = base::Milliseconds(config::kThemedCollectMs);
};

// What a run that was asked for (the control channel's `theme render`, a Settings button) does.
struct ThemedRunOptions {
  ThemedRunOptions();
  ThemedRunOptions(const ThemedRunOptions&);
  ThemedRunOptions(ThemedRunOptions&&);
  ThemedRunOptions& operator=(const ThemedRunOptions&);
  ThemedRunOptions& operator=(ThemedRunOptions&&);
  ~ThemedRunOptions();

  bool check = false;                // write nothing
  std::string only;                  // one template, by file name or output name
  // The person's answers to "<path> was changed by something else" (Settings): not for any other caller. Each is for the bytes whose hash is `seen`.
  std::vector<ThemedAnswer> replace;  // write over the file, keeping the old one first
  std::vector<ThemedAnswer> leave;    // keep the file, and do not ask again until it changes
};

enum class ThemedChoice { kReplace, kLeave };

class ThemedService {
 public:
  using StatusCallback = base::OnceCallback<void(config::ThemedStatus)>;

  // `config` outlives the service (the browser's one does). The first pass is asked for at once (collected).
  ThemedService(ConfigService* config, std::unique_ptr<ThemedHost> host, ThemedServiceOptions options);
  ThemedService(const ThemedService&) = delete;
  ThemedService& operator=(const ThemedService&) = delete;
  ~ThemedService();

  // The browser's one: made from the browser's config service, with the host and the folders it is given. A second call does nothing, and so does a call with no config
  // service. UI thread.
  static void StartBrowserService(std::unique_ptr<ThemedHost> host, ThemedServiceOptions options);
  static void StopBrowserService();
  // Null before StartBrowserService and after StopBrowserService.
  static ThemedService* Get();

  // The followed look may have changed (every change of a theme or a Space goes through here; most change nothing a template shows, and then nothing is written).
  void NoteLookMayHaveChanged();
  // Asks for a pass, collected.
  void Request();
  // The person's answer about the file the question showed (ThemedAnswer: the target's name, its resolved path, the file's device and inode and its bytes' SHA-256, all
  // from ThemedTargetStatus): a pass at once. It is used only if every one of them is still so when the pass looks; if not, nothing is written or recorded and the
  // question comes back about what is there now.
  void Answer(ThemedAnswer answer, ThemedChoice choice);
  // A pass now (not collected), then `done` on the UI thread. A run of everything that writes (not `check`, not `only`) is the browser's own pass: it sets the status. Any run that wrote a file
  // runs the hook; a check or a run of one template does not set the status, it reports to `done`.
  void RunNow(ThemedRunOptions options, StatusCallback done);

  // The last pass that wrote or could have written; none before the first.
  const std::optional<config::ThemedStatus>& status() const { return status_; }
  // Whether this run may write at all (ConfigService::may_change_files, and not safe mode).
  bool may_write() const;
  // Passes finished, for tests.
  int passes_for_testing() const { return passes_; }
  // Tests only: the engine's hook between a file's write and its rename.
  void SetBeforeRenameForTesting(base::RepeatingCallback<bool(const base::FilePath&)> callback);
  // Tests only: whether a collected pass is waiting.
  bool PassWaitingForTesting() const { return collect_timer_.IsRunning(); }

 private:
  ThemedRunRequest MakeRequest(const ThemedRunOptions& options, bool* have_look);
  void StartCollected();
  void RunPass(ThemedRunOptions options, StatusCallback done);
  static int64_t NowMs();
  void HookEnded();
  void OnPass(bool own, bool writes, StatusCallback done, config::ThemedStatus status);

  raw_ptr<ConfigService> config_;
  std::unique_ptr<ThemedHost> host_;
  ThemedServiceOptions options_;
  base::SequenceBound<ThemedEngine> engine_;
  base::OneShotTimer collect_timer_;
  base::CallbackListSubscription themed_subscription_;
  std::optional<config::ThemedStatus> status_;
  // The looks of the pass that last ran, so a change that leaves them as they were asks for nothing.
  std::optional<ThemedLook> last_profile_;
  std::optional<ThemedLook> last_space_;
  bool asked_before_look_ = false;  // a pass was asked for while there was no look yet
  int passes_ = 0;
  config::ThemedHookGuard hook_guard_;
  std::shared_ptr<std::atomic<bool>> cancel_ = std::make_shared<std::atomic<bool>>(false);
  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<ThemedService> weak_factory_{this};
};

}  // namespace crescent

#endif  // CRESCENT_THEMED_SERVICE_H_
