// Copyright 2026 Crescent Authors. MIT License.
// What the browser tells hooks (issue #279, PR 6): one object on the UI thread, which drops what private and guest windows do, keeps only real changes of what
// the front normal window shows, and hands the rest to the runner (crescent/hook_runner.h) on its own blocking sequence. Results go to the config service, which writes them to
// config-status.json (crescent/config_service.h).
#ifndef CRESCENT_HOOK_EVENTS_H_
#define CRESCENT_HOOK_EVENTS_H_

#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/sequence_checker.h"
#include "base/threading/sequence_bound.h"
#include "crescent/hook_runner.h"
#include <native/core/config/hooks.h>

namespace crescent {

class ConfigService;

// The record of the version the last start saw, in the user data directory.
inline constexpr char kHookVersionFileName[] = "crescent-last-version";

class HookEvents {
 public:
  // The browser's one. Tests make their own.
  static HookEvents& Get();
  HookEvents();
  HookEvents(const HookEvents&) = delete;
  HookEvents& operator=(const HookEvents&) = delete;
  ~HookEvents();

  // Runs hooks from `service`'s config folder from now on, and reports their results to it. `options.config_folder` is ignored.
  void Attach(ConfigService* service, HookRunnerOptions options = HookRunnerOptions());
  // The browser quits: hooks still running are told to stop (TERM), the ones that wait are dropped, and nothing more starts. Waits for nothing.
  void Detach(ConfigService* service);
  // Tests only: also told each result.
  void SetReportCallbackForTesting(base::RepeatingCallback<void(const HookReport&)> callback) { report_for_testing_ = std::move(callback); }

  // What the front normal window shows now: its Profile, Space, theme and colour mode. `quiet`: a startup restore is doing this. A private or guest window is
  // never the front normal window; one given here is neither told nor remembered.
  void Front(config::HookProfile profile, const config::HookFrontState& state, bool quiet);
  void DownloadFinished(config::HookProfile profile, const base::FilePath& file);
  void BrowserStarted(const std::string& version, const base::FilePath& user_data_dir);
  // A pass of the theme templates wrote at least one file, and every file is in place: the full path of each (crescent/themed_service.h).
  // `done` runs, on this sequence, when every themed-written hook that was started for this has ended (a report of each came), at once when none runs (no hook, or the
  // hooks are not run here). The reports of other events are not it.
  void ThemedWritten(const std::vector<std::string>& paths, base::OnceClosure done = base::OnceClosure());

 private:
  void Fire(config::HookProfile profile, config::HookInvocation invocation);
  void StopRunner();
  void OnReport(HookReport report);

  // The hooks of themed-written that were started and have not reported: how many, and what to run when the last has.
  struct ThemedPending {
    ThemedPending();
    ThemedPending(ThemedPending&&);
    ThemedPending& operator=(ThemedPending&&);
    ~ThemedPending();
    int remaining = 0;
    base::OnceClosure done;
  };
  std::vector<ThemedPending> themed_pending_;
  raw_ptr<ConfigService> service_ = nullptr;
  scoped_refptr<HookProcessGroups> groups_;  // of the runner's processes
  base::SequenceBound<HookRunner> runner_;
  config::HookFrontTracker front_;
  base::RepeatingCallback<void(const HookReport&)> report_for_testing_;
  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<HookEvents> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_HOOK_EVENTS_H_
