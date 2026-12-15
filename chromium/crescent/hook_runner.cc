// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/hook_runner.h"

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

#include "base/environment.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/functional/bind.h"
#include "base/i18n/time_formatting.h"
#include "base/logging.h"
#include "base/strings/string_util.h"
#include "base/version.h"
#include "build/build_config.h"
#include "crescent/hook_files.h"

namespace crescent {

namespace {

constexpr base::TimeDelta kPollInterval = base::Milliseconds(50);

int64_t NowMs() { return (base::TimeTicks::Now() - base::TimeTicks()).InMilliseconds(); }

std::map<std::string, std::string> BrowserEnvironment() {
  std::map<std::string, std::string> values;
  std::unique_ptr<base::Environment> environment = base::Environment::Create();
  auto read = [&](const std::string& name) {
    if (auto value = environment->GetVar(name)) values.emplace(name, *value);
  };
  for (const char* name : config::kInheritedHookEnvironment) read(name);
  for (const char* name : config::kInheritedLinuxHookEnvironment) read(name);  // which of them a hook gets is the rules' choice
  return values;
}

}  // namespace

struct HookRunner::Running {
  std::string path;
  std::unique_ptr<HookProcess> process;
  base::TimeTicks started;
  base::TimeTicks terminated;  // null until the time ran out
  bool killed = false;
};

HookRunner::HookRunner(HookRunnerOptions options, scoped_refptr<HookProcessGroups> groups, base::RepeatingCallback<void(HookReport)> report)
    : options_(std::move(options)),
      groups_(std::move(groups)),
      report_(std::move(report)),
      debouncer_(options_.debounce.InMilliseconds(), options_.max_wait.InMilliseconds()) {}

HookRunner::~HookRunner() { DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_); }

void HookRunner::Fire(config::HookInvocation invocation) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  debouncer_.Fire(std::move(invocation), NowMs());
  OnDebounced();  // what is due at once
}

void HookRunner::BrowserStarted(std::string version, base::FilePath record) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (version.empty() || record.empty()) return;
  std::optional<std::string> recorded;
  std::string text;
  if (base::ReadFileToStringWithMaxSize(record, &text, 256)) {
    recorded = std::string(base::TrimWhitespaceASCII(text, base::TRIM_ALL));
    if (*recorded == version) return;
  }
  // Written before anything runs: a version that cannot be recorded would otherwise run post-update at every start.
  if (!base::ImportantFileWriter::WriteFileAtomically(record, version)) {
    LOG(WARNING) << "Crescent hooks: this version could not be recorded; post-update does not run";
    return;
  }
  const base::Version current(version);
  const base::Version previous(recorded.value_or(std::string()));
  const bool newer = current.IsValid() && previous.IsValid() && current > previous;
  if (const auto invocation = config::PostUpdateAtStart(recorded, version, newer)) Dispatch(*invocation);
}

void HookRunner::ScheduleDebounce() {
  const auto due = debouncer_.NextDue();
  if (!due) return;
  debounce_timer_.Start(FROM_HERE, base::Milliseconds(std::max<int64_t>(0, *due - NowMs())), base::BindOnce(&HookRunner::OnDebounced, base::Unretained(this)));
}

void HookRunner::OnDebounced() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  for (const config::HookInvocation& invocation : debouncer_.TakeDue(NowMs())) Dispatch(invocation);
  ScheduleDebounce();
}

void HookRunner::Dispatch(const config::HookInvocation& invocation) {
  if (options_.config_folder.empty() || !HooksSupported() || groups_->quitting()) return;
  const config::HookEventStatus scanned = ScanHookEvent(options_.config_folder, invocation.event);
  const uint64_t firing = ++last_firing_;
  const bool state = config::IsStateHookEvent(invocation.event);
  std::vector<uint64_t> runs;  // of a state event: queued together, in the place of an older firing that waits
  bool skipped = false;
  for (const config::HookEntry& hook : scanned.hooks) {
    if (!hook.skipped.empty()) {
      LOG(WARNING) << "Crescent hooks: " << config::HookLabel(hook.path) << " skipped: " << hook.skipped;
      skipped = true;
      continue;
    }
    const uint64_t run = ++last_run_;
    if (state) {
      waiting_.emplace(run, Job{invocation, hook.path});
      runs.push_back(run);
      continue;
    }
    if (!queue_.Add(run, firing)) {
      LOG(WARNING) << "Crescent hooks: " << config::HookLabel(hook.path) << " was dropped: too many hooks are waiting";
      continue;
    }
    waiting_.emplace(run, Job{invocation, hook.path});
    Pump();
  }
  if (state) {
    for (uint64_t replaced : queue_.AddState(invocation.event, firing, runs)) waiting_.erase(replaced);
    Pump();
  }
  if (scanned.more > 0) LOG(WARNING) << "Crescent hooks: " << scanned.more << " more files in " << config::HookEventFolderName(invocation.event) << " are not run";
  if (skipped) report_.Run(HookReport());
}

void HookRunner::Pump() {
  while (!groups_->quitting()) {
    const auto run = queue_.Start();
    if (!run) break;
    const Job job = std::move(waiting_.extract(*run).mapped());
    // Looked at again now: it may have waited, and the file may have changed since the event.
    const config::HookEventStatus scanned = ScanHookEvent(options_.config_folder, job.invocation.event);
    const auto found = std::ranges::find(scanned.hooks, job.path, &config::HookEntry::path);
    if (found == scanned.hooks.end() || !found->skipped.empty()) {
      queue_.Done(*run);
      report_.Run(HookReport());
      continue;
    }
    // The hook's own full path: nothing is looked up on PATH. A linked hook is run as the file it points to, the one that was looked at.
    base::FilePath program;
#if BUILDFLAG(IS_POSIX)
    program = options_.config_folder.Append(config::kHooksFolderName).Append(job.path);
    if (base::IsLink(program)) program = base::MakeAbsoluteFilePath(program);
#endif
    std::vector<std::string> argv = {HookPathText(program)};
    argv.insert(argv.end(), job.invocation.arguments.begin(), job.invocation.arguments.end());
    std::unique_ptr<HookProcess> process;
    if (!program.empty()) {
      process = HookProcess::Start(groups_, argv,
                                   config::HookEnvironment(BrowserEnvironment(), HookPathText(options_.config_folder), job.invocation.event,
                                                           /*linux_desktop=*/BUILDFLAG(IS_LINUX)),
                                   options_.config_folder);
    }
    if (!process) {
      queue_.Done(*run);
      if (groups_->quitting()) break;
      config::HookRun failed;
      failed.outcome = config::HookRun::Outcome::kNotStarted;
      Finish(job.path, failed, std::string(), std::string());
      continue;
    }
    auto running = std::make_unique<Running>();
    running->path = job.path;
    running->process = std::move(process);
    running->started = base::TimeTicks::Now();
    running_.emplace(*run, std::move(running));
  }
  if (!running_.empty() && !poll_timer_.IsRunning()) {
    poll_timer_.Start(FROM_HERE, kPollInterval, base::BindRepeating(&HookRunner::Poll, base::Unretained(this)));
  }
}

void HookRunner::Poll() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const base::TimeTicks now = base::TimeTicks::Now();
  for (auto it = running_.begin(); it != running_.end();) {
    Running& running = *it->second;
    if (std::optional<config::HookRun> run = running.process->Poll()) {
      if (!running.terminated.is_null()) {
        run->outcome = config::HookRun::Outcome::kTimedOut;
        run->code = 0;
      }
      Finish(running.path, *run, running.process->Output(), running.process->Errors());
      queue_.Done(it->first);
      it = running_.erase(it);
      continue;
    }
    if (running.terminated.is_null() && now - running.started >= options_.timeout) {
      running.process->Stop(/*force=*/false);
      running.terminated = now;
    } else if (!running.terminated.is_null() && !running.killed && now - running.terminated >= options_.kill_grace) {
      running.process->Stop(/*force=*/true);
      running.killed = true;
    }
    ++it;
  }
  Pump();
  if (running_.empty()) poll_timer_.Stop();
}

void HookRunner::Finish(const std::string& path, config::HookRun run, std::string output, std::string errors) {
  run.time = base::TimeFormatAsIso8601(base::Time::Now());
  run.last_error_line = config::LastOutputLine(errors);
  // What a hook wrote may hold anything: it is in the log only when verbose logging is asked for (--v=1).
  if (!output.empty()) VLOG(1) << "Crescent hooks: " << config::HookLabel(path) << " wrote: " << config::LastOutputLines(output);
  if (!errors.empty()) VLOG(1) << "Crescent hooks: " << config::HookLabel(path) << " wrote to stderr: " << config::LastOutputLines(errors);
  if (run.failed()) LOG(WARNING) << "Crescent hooks: " << config::HookLabel(path) << " " << config::HookRunText(run);
  report_.Run({path, std::move(run), std::move(output), std::move(errors)});
}

}  // namespace crescent
