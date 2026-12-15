// Copyright 2026 Crescent Authors. MIT License.
// Runs hooks (issue #279, PR 6). Lives on its own blocking-allowed sequence, never the UI thread: it debounces events, looks at the hooks folder when one is due,
// starts each hook (crescent/hook_process.h) and watches it until it ends or is stopped. A hook that fails only warns.
//
// Quitting the browser stops the hooks that still run (HookProcessGroups::Quit, called on the quitting thread) and drops the ones that wait; nothing waits for
// them.
#ifndef CRESCENT_HOOK_RUNNER_H_
#define CRESCENT_HOOK_RUNNER_H_

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/sequence_checker.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "crescent/hook_process.h"
#include <native/core/config/hooks.h>

namespace crescent {

struct HookRunnerOptions {
  base::FilePath config_folder;  // empty: no hooks
  base::TimeDelta debounce = base::Milliseconds(config::kHookDebounceMs);
  base::TimeDelta max_wait = base::Milliseconds(config::kHookMaxWaitMs);  // from the first fire of a burst of one state event
  base::TimeDelta timeout = base::Seconds(30);  // then TERM,
  base::TimeDelta kill_grace = base::Seconds(5);  // and this much later KILL
};

struct HookReport {
  std::string path;  // under hooks/; empty when no hook ran and only the folder should be looked at again (a skipped one)
  config::HookRun run;
  std::string output, errors;  // the end of stdout and stderr
};

class HookRunner {
 public:
  // `report` runs on the runner's sequence; bind it back to wherever it is wanted.
  HookRunner(HookRunnerOptions options, scoped_refptr<HookProcessGroups> groups, base::RepeatingCallback<void(HookReport)> report);
  HookRunner(const HookRunner&) = delete;
  HookRunner& operator=(const HookRunner&) = delete;
  ~HookRunner();

  // Something happened. A state event's hooks run once it has been quiet for the debounce window (or the longest wait is over), others at once.
  void Fire(config::HookInvocation invocation);
  // At the browser's start: compares `version` with the one in `record`, writes the new one there, and runs post-update when it is greater.
  void BrowserStarted(std::string version, base::FilePath record);

 private:
  struct Job {
    config::HookInvocation invocation;
    std::string path;
  };
  struct Running;

  void ScheduleDebounce();
  void OnDebounced();
  void Dispatch(const config::HookInvocation& invocation);
  void Pump();
  void Poll();
  void Finish(const std::string& path, config::HookRun run, std::string output, std::string errors);

  const HookRunnerOptions options_;
  const scoped_refptr<HookProcessGroups> groups_;
  const base::RepeatingCallback<void(HookReport)> report_;
  config::HookDebouncer debouncer_;
  config::HookQueue queue_;
  std::map<uint64_t, Job> waiting_;
  std::map<uint64_t, std::unique_ptr<Running>> running_;
  uint64_t last_firing_ = 0;
  uint64_t last_run_ = 0;
  base::OneShotTimer debounce_timer_;
  base::RepeatingTimer poll_timer_;
  SEQUENCE_CHECKER(sequence_checker_);
};

}  // namespace crescent

#endif  // CRESCENT_HOOK_RUNNER_H_
