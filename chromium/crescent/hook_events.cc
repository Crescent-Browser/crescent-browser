// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/hook_events.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/task/bind_post_task.h"
#include "base/task/thread_pool.h"
#include "crescent/config_service.h"
#include "crescent/hook_files.h"
#include "crescent/script_runner.h"

namespace crescent {

HookEvents& HookEvents::Get() {
  static base::NoDestructor<HookEvents> events;
  return *events;
}

HookEvents::HookEvents() { DETACH_FROM_SEQUENCE(sequence_checker_); }
HookEvents::~HookEvents() = default;

void HookEvents::Attach(ConfigService* service, HookRunnerOptions options) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  StopRunner();
  service_ = service;
  groups_ = base::MakeRefCounted<HookProcessGroups>();
  options.config_folder = service->config_folder();
  // CONTINUE_ON_SHUTDOWN: a quit waits for no hook.
  runner_ = base::SequenceBound<HookRunner>(
      base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN}),
      std::move(options), groups_, base::BindPostTaskToCurrentDefault(base::BindRepeating(&HookEvents::OnReport, weak_.GetWeakPtr())));
}

void HookEvents::Detach(ConfigService* service) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!service || service_ != service) return;
  StopRunner();
  service_ = nullptr;
}

void HookEvents::StopRunner() {
  weak_.InvalidateWeakPtrs();
  // Here and now, on this thread: the runner's own sequence may never run again once the browser is shutting down.
  if (groups_) groups_->Quit();
  // The programs commands run (crescent/script_runner.h) stop with the hooks, where they stop.
  ScriptRunner::Get().Quit();
  groups_.reset();
  runner_.Reset();
}

void HookEvents::Front(config::HookProfile profile, const config::HookFrontState& state, bool quiet) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!config::HookMayFire(profile)) return;  // not remembered either: back to the same window is no change
  for (config::HookInvocation& invocation : front_.Note(state, quiet)) Fire(profile, std::move(invocation));
}

void HookEvents::DownloadFinished(config::HookProfile profile, const base::FilePath& file) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (file.empty()) return;
  Fire(profile, config::DownloadFinishedHook(HookPathText(file)));
}

void HookEvents::BrowserStarted(const std::string& version, const base::FilePath& user_data_dir) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!runner_ || user_data_dir.empty()) return;
  runner_.AsyncCall(&HookRunner::BrowserStarted).WithArgs(version, user_data_dir.AppendASCII(kHookVersionFileName));
}

HookEvents::ThemedPending::ThemedPending() = default;
HookEvents::ThemedPending::ThemedPending(ThemedPending&&) = default;
HookEvents::ThemedPending& HookEvents::ThemedPending::operator=(ThemedPending&&) = default;
HookEvents::ThemedPending::~ThemedPending() = default;

void HookEvents::ThemedWritten(const std::vector<std::string>& paths, base::OnceClosure done) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // How many hooks this starts: the ones the folder lists now and does not skip. A hook the runner drops, or one that never reports, leaves this wait open; the guard
  // (config::ThemedHookGuard) takes a hook as ended after kThemedHookRunMaxMs whatever is said here.
  int starts = 0;
  if (runner_ && service_ && !paths.empty() && config::HookMayFire(config::HookProfile::kBrowser)) {
    for (const config::HookEventStatus& event : service_->hooks_status().events) {
      if (event.event != config::HookEvent::kThemedWritten) continue;
      for (const config::HookEntry& hook : event.hooks) {
        if (hook.skipped.empty()) ++starts;
      }
    }
  }
  if (starts == 0) {
    if (done) std::move(done).Run();
    return;
  }
  constexpr size_t kMaxWaiting = 8;
  if (themed_pending_.size() >= kMaxWaiting) {
    // The oldest wait is given up: its hooks are long gone or never reported.
    base::OnceClosure oldest = std::move(themed_pending_.front().done);
    themed_pending_.erase(themed_pending_.begin());
    if (oldest) std::move(oldest).Run();
  }
  ThemedPending pending;
  pending.remaining = starts;
  pending.done = std::move(done);
  themed_pending_.push_back(std::move(pending));
  Fire(config::HookProfile::kBrowser, config::ThemedWrittenHook(paths));
}

void HookEvents::Fire(config::HookProfile profile, config::HookInvocation invocation) {
  if (!runner_ || !config::HookMayFire(profile)) return;
  runner_.AsyncCall(&HookRunner::Fire).WithArgs(std::move(invocation));
}

void HookEvents::OnReport(HookReport report) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (service_) service_->ReportHookRun(report.path, report.run);
  // A report of a themed-written hook ends one of the oldest wait's hooks.
  if (report.path.starts_with(config::HookEventName(config::HookEvent::kThemedWritten)) && !themed_pending_.empty()) {
    if (--themed_pending_.front().remaining <= 0) {
      base::OnceClosure done = std::move(themed_pending_.front().done);
      themed_pending_.erase(themed_pending_.begin());
      if (done) std::move(done).Run();
    }
  }
  if (report_for_testing_) report_for_testing_.Run(report);
}

}  // namespace crescent
