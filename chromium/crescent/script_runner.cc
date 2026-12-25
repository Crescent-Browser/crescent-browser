// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/script_runner.h"

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/check.h"
#include "base/environment.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/i18n/time_formatting.h"
#include "base/logging.h"
#include "base/memory/ref_counted_delete_on_sequence.h"
#include "base/task/bind_post_task.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/threading/platform_thread.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "crescent/config_service.h"
#include "crescent/program_files.h"
#include <native/core/config/places.h>
#include <native/core/config/program_queue.h>
#include <native/core/config/secrets.h>
#include <native/core/config/templates.h>

#if BUILDFLAG(IS_POSIX)
#include <unistd.h>
#endif

namespace crescent {

namespace {

constexpr base::TimeDelta kPollInterval = base::Milliseconds(50);
[[maybe_unused]] constexpr char kScriptsFolder[] = "scripts";  // only used where programs can run

constexpr config::Os ThisOs() {
#if BUILDFLAG(IS_MAC)
  return config::Os::kMac;
#elif BUILDFLAG(IS_WIN)
  return config::Os::kWindows;
#else
  return config::Os::kLinux;
#endif
}

ScriptResult Skipped(std::string why) {
  ScriptResult result;
  result.skipped = std::move(why);
  return result;
}

// Why a program's path cannot be used, in a sentence.
[[maybe_unused]] std::string PlaceRefusal(const config::ResolvedPlace& place) {
  if (!place.message.empty()) return place.message;
  switch (place.reason) {
    case config::PlaceReason::kDotDot: return "the program's path may not hold ..";
    case config::PlaceReason::kEmpty: return "no program is named";
    default: return "write the program's full path";
  }
}

// What a request's arguments must be before anything is looked at on the disk.
std::string ArgumentRefusal(const std::vector<std::string>& argv) {
  if (argv.empty() || argv[0].empty()) return "no program is named";
  if (argv.size() > config::kMaxTemplateArgs) return "it has more than " + std::to_string(config::kMaxTemplateArgs) + " arguments";
  for (const std::string& argument : argv) {
    if (argument.size() > config::kMaxTemplateArgBytes) return "an argument is longer than " + std::to_string(config::kMaxTemplateArgBytes) + " bytes";
    if (argument.find('\0') != std::string::npos) return "an argument holds a NUL byte";
  }
  return std::string();
}

// The label a run goes by in the log: "command user.note".
std::string Label(ScriptKind kind, const std::string& id) { return std::string(config::ScriptKindName(kind)) + " " + id; }

// The look at the files, on the sequence that does nothing else: the answer goes to `reply`, on the sequence that asked.
void CheckOnDisk(base::FilePath config_folder, base::FilePath declared_in, std::string argv0, base::OnceCallback<void(ProgramCheck)> reply) {
  std::move(reply).Run(CheckProgram(config_folder, declared_in, argv0));
}

}  // namespace

std::string ScriptResult::FailureText(ScriptKind kind) const {
  if (!skipped.empty()) return skipped;
  if (cancelled) return config::kCancelledMessage;
  return config::ProgramRunText(kind, run, over_limit);
}

std::string CommandHomeFolder() { return base::Environment::Create()->GetVar("HOME").value_or(std::string()); }

std::string DeclaringFileName(const base::FilePath& config_folder, const base::FilePath& declared_in) {
  // HookPathText, not FilePath::value(): that one is a wide string on Windows.
  base::FilePath relative;
  if (!config_folder.empty() && config_folder.AppendRelativePath(declared_in, &relative)) return HookPathText(relative.NormalizePathSeparatorsTo('/'));
  return HookPathText(declared_in.BaseName());
}

ProgramCheck CheckProgram(const base::FilePath& config_folder, const base::FilePath& declared_in, const std::string& argv0) {
  ProgramCheck check;
#if BUILDFLAG(IS_POSIX)
  const uint32_t user = geteuid();
  // The file that declares the program comes first: if other users could change it, nothing it declares runs.
  if (declared_in.empty()) {
    check.skipped = "the file that declares this program is not known";
    return check;
  }
  if (std::string refusal = config::DeclaringFileRefusal(DeclaringFileName(config_folder, declared_in), GatherFileFactsWithFolders(declared_in), user); !refusal.empty()) {
    check.skipped = std::move(refusal);
    return check;
  }
  config::PlaceInputs inputs;
  inputs.os = ThisOs();
  inputs.config_folder = HookPathText(config_folder);
  inputs.home = CommandHomeFolder();
  const config::ResolvedPlace place = config::ResolvePlace(argv0, inputs, config::PlaceUse::kProgram);
  if (!place.ok) {
    check.skipped = PlaceRefusal(place);
    return check;
  }
  const base::FilePath program(place.path);
  config::ProgramFacts facts;
  facts.file = GatherFileFactsWithFolders(program);
  facts.name = program.BaseName().value();
  facts.under_scripts = config::IsScriptsPath(argv0) || (!config_folder.empty() && program.DirName() == config_folder.Append(kScriptsFolder));
  if (std::string reason = config::ProgramSkipReason(facts, user); !reason.empty()) {
    check.skipped = std::move(reason);
    return check;
  }
  // Where the program really is, every link followed (a link in the middle of the path, to a folder, as well as one at its end). It is worked out here, with the rest of
  // the look at the files, and it is the file that is run and the one a last run is tied to: the runner's own sequence does no file work, and the start does not go by a
  // path that something may have been pointed elsewhere since.
  check.real = base::MakeAbsoluteFilePath(program);
  if (check.real.empty()) {
    check.skipped = facts.file.link ? "it is a link to nothing" : "it cannot be looked at";
    return check;
  }
  // A linked program is run as the file it points to, the one that was looked at.
  check.path = facts.file.link ? check.real : program;
#else
  check.skipped = config::kProgramsPlatformMessage;
#endif
  return check;
}

// ---- The runner's own sequences ----

// Lives on a blocking-allowed sequence of its own, never the UI thread: it asks the queue what may start, has the files looked at on a second sequence (a slow look at
// one program's files delays nothing else), starts each program (crescent/hook_process.h) and watches it until it ends or is stopped. It is shared (reference counted):
// when the owner is gone, or has quit, it lives on while a program it started still has a group that has to be killed.
class ScriptRunnerImpl : public base::RefCountedDeleteOnSequence<ScriptRunnerImpl> {
 public:
  ScriptRunnerImpl(scoped_refptr<base::SequencedTaskRunner> monitor, scoped_refptr<base::SequencedTaskRunner> checks)
      : base::RefCountedDeleteOnSequence<ScriptRunnerImpl>(monitor), monitor_(std::move(monitor)), checks_(std::move(checks)) {
    DETACH_FROM_SEQUENCE(sequence_checker_);
  }
  ScriptRunnerImpl(const ScriptRunnerImpl&) = delete;
  ScriptRunnerImpl& operator=(const ScriptRunnerImpl&) = delete;

  const scoped_refptr<base::SequencedTaskRunner>& monitor() const { return monitor_; }

  // From now on programs start from `config_folder`, in `groups`. What an earlier arming started, and still runs, keeps its place in the limits.
  void Arm(base::FilePath config_folder, scoped_refptr<HookProcessGroups> groups, ScriptRunnerOptions options) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    armed_ = true;
    config_folder_ = std::move(config_folder);
    groups_ = std::move(groups);
    options_ = std::move(options);
  }

  void SetSecretSource(SecretSource source) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    secret_source_ = std::move(source);
  }

  // The owner quits: nothing waits and nothing starts (no callbacks), and every program that runs is told to stop and is killed at its KILL time. This sequence keeps
  // running, and keeps the places taken, until the last group is gone.
  void Disarm() {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    armed_ = false;
    for (uint64_t run : queue_.TakeWaiting()) jobs_.erase(run);
    for (uint64_t run : checking_) jobs_.erase(run);  // each one's place is given back when its check answers
    const base::TimeTicks now = Now();
    for (auto& [run, running] : running_) {
      jobs_.erase(run);
      running->report = false;
      // An earlier start's quit told it already: its KILL time stands, and it is not told twice.
      if (running->quit_told) continue;
      running->quit_told = true;
      if (running->terminated.is_null()) {
        running->why = Why::kQuit;
        running->terminated = now;
      }
      // The quit's TERM went out from the UI thread already (and a time limit's before it): this takes it over, and does not send it again.
      if (!running->process->TermSent()) running->process->Stop(/*force=*/false);
      if (options_.signal_for_testing) options_.signal_for_testing.Run(run, /*kill=*/false, running->terminated);
    }
    if (!running_.empty()) {
      keep_alive_ = this;
      EnsureTimer();
    }
  }

  void Run(uint64_t run, ScriptRequest request, base::OnceCallback<void(ScriptResult)> done) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (!armed_ || groups_->quitting()) {
      std::move(done).Run(Skipped("the browser is quitting"));
      return;
    }
    const config::ProgramAdmitted admitted = queue_.Add(run, request.kind, request.id);
    for (uint64_t replaced : admitted.replaced) {
      auto old = jobs_.extract(replaced);
      if (!old.empty()) std::move(old.mapped().done).Run(Skipped(config::kReplacedMessage));
    }
    if (admitted.admission == config::ProgramAdmission::kRefused || admitted.admission == config::ProgramAdmission::kSkipped) {
      std::move(done).Run(Skipped(admitted.message));
      return;
    }
    jobs_.emplace(run, Job{std::move(request), std::move(done), false, SecretAnswer()});
    if (admitted.admission == config::ProgramAdmission::kStart) StartOne(run);
    Pump();
  }

  // Tests only (ScriptRunner::PlacesHeldForTesting).
  void AskPlaces(base::OnceCallback<void(size_t)> answer) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    // A provider whose group was seen empty before its KILL time (Poll) is out of the queue and its leader not reaped yet: it is counted until that is done.
    const size_t kept = static_cast<size_t>(std::ranges::count_if(running_, [this](const auto& entry) { return !queue_.Runs(entry.first); }));
    std::move(answer).Run(queue_.running() + queue_.waiting() + kept);
  }

  void Cancel(uint64_t run) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (queue_.Waits(run)) {
      queue_.Remove(run);
      auto job = jobs_.extract(run);
      if (!job.empty()) std::move(job.mapped().done).Run(Skipped(config::kCancelledMessage));
      return;
    }
    const auto running = running_.find(run);
    if (running == running_.end()) {
      // Its secrets are being read or its files looked at: it is told when that is done.
      if (const auto job = jobs_.find(run); job != jobs_.end()) job->second.cancelled = true;
      return;
    }
    if (running->second->resulted || !running->second->terminated.is_null()) return;
    Terminate(run, *running->second, Why::kCancelled, Now());
  }

  void CancelUnlessStarted(uint64_t run) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (!running_.contains(run)) Cancel(run);
  }

 private:
  friend class base::RefCountedDeleteOnSequence<ScriptRunnerImpl>;
  friend class base::DeleteHelper<ScriptRunnerImpl>;
  ~ScriptRunnerImpl() { DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_); }

  struct Job {
    ScriptRequest request;
    base::OnceCallback<void(ScriptResult)> done;
    bool cancelled = false;  // Cancel came while its secrets were being read or its files looked at
    SecretAnswer secrets;    // from when they were read to the start
  };
  // What ended a run before its process did, if anything.
  enum class Why { kNone, kTimeout, kOverLimit, kCancelled, kQuit };
  struct Running {
    ScriptKind kind = ScriptKind::kCommand;
    std::unique_ptr<HookProcess> process;
    base::TimeTicks started;
    base::TimeTicks terminated;  // null until TERM was sent
    base::TimeDelta timeout;
    base::TimeDelta kill_grace;
    std::string resolved;
    std::string real;
    Why why = Why::kNone;
    bool killed = false;
    bool resulted = false;  // the first process has ended and the result is told (or dropped)
    bool report = true;     // false after a quit: nobody is called
    bool quit_told = false;  // a quit's Disarm has told it to stop
  };

  // Starts what the queue lets start.
  void Pump() {
    while (armed_ && !groups_->quitting()) {
      const std::optional<uint64_t> run = queue_.Next();
      if (!run) break;
      StartOne(*run);
    }
  }

  void EnsureTimer() {
    if (!poll_timer_.IsRunning()) poll_timer_.Start(FROM_HERE, kPollInterval, base::BindRepeating(&ScriptRunnerImpl::Poll, base::Unretained(this)));
  }

  // `run` is counted as running by the queue: this has its files looked at (Checked goes on), or ends it without a start (Finish tells the queue).
  void StartOne(uint64_t run) {
    const auto found = jobs_.find(run);
    if (found == jobs_.end()) {
      queue_.Done(run);
      return;
    }
    const ScriptRequest& request = found->second.request;
    // Cheap answers first; the switch and the files are looked at again, once the files have been looked at, right before the start.
    std::string refusal = config::ProgramStartRefusal(ThisOs(), groups_->allowed());
    if (refusal.empty()) refusal = ArgumentRefusal(request.argv);
    if (refusal.empty() && !request.secrets.empty() && !secret_source_) refusal = config::kSecretsPlatformMessage;
    if (!refusal.empty()) {
      LOG(WARNING) << "Crescent programs: " << Label(request.kind, request.id) << " skipped: " << refusal;
      Finish(run, Skipped(std::move(refusal)));
      return;
    }
    checking_.insert(run);
    if (request.secrets.empty()) {
      LookAtFiles(run, request);
    } else {
      secret_source_.Run(request.secrets, base::BindPostTask(monitor_, base::BindOnce(&ScriptRunnerImpl::GotSecrets, base::WrapRefCounted(this), run)));
    }
  }

  void LookAtFiles(uint64_t run, const ScriptRequest& request) {
    checks_->PostTask(FROM_HERE, base::BindOnce(&CheckOnDisk, config_folder_, request.declared_in, request.argv[0],
                                                base::BindPostTask(monitor_, base::BindOnce(&ScriptRunnerImpl::Checked, base::WrapRefCounted(this), run))));
  }

  // The secrets of `run` were read, or not. Whether it was cancelled or the browser quits is looked at once its files have been (Checked).
  void GotSecrets(uint64_t run, SecretAnswer secrets) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    const auto found = jobs_.find(run);
    if (found == jobs_.end()) {
      checking_.erase(run);
      queue_.Done(run);  // dropped by a quit meanwhile
      Pump();
      return;
    }
    if (secrets.problem.empty()) {
      found->second.secrets = std::move(secrets);
      LookAtFiles(run, found->second.request);
      return;
    }
    checking_.erase(run);
    const std::string refusal = found->second.cancelled ? std::string(config::kCancelledMessage) : secrets.problem;
    LOG(WARNING) << "Crescent programs: " << Label(found->second.request.kind, found->second.request.id) << " skipped: " << refusal;
    ScriptResult result = Skipped(refusal);
    result.wants_secret = !found->second.cancelled;
    Finish(run, std::move(result));
    Pump();
  }

  // The files of `run` have been looked at.
  void Checked(uint64_t run, ProgramCheck check) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    checking_.erase(run);
    const auto found = jobs_.find(run);
    if (found == jobs_.end()) {
      queue_.Done(run);  // dropped by a quit meanwhile: nobody is told, and its place is given back
      Pump();
      return;
    }
    const ScriptRequest& request = found->second.request;
    std::string refusal;
    if (found->second.cancelled) {
      refusal = config::kCancelledMessage;
    } else if (!armed_ || groups_->quitting()) {
      refusal = "the browser is quitting";
    } else if (!check.skipped.empty()) {
      refusal = check.skipped;
    } else {
      refusal = config::ProgramStartRefusal(ThisOs(), groups_->allowed());
    }
    if (!refusal.empty()) {
      LOG(WARNING) << "Crescent programs: " << Label(request.kind, request.id) << " skipped: " << refusal;
      Finish(run, Skipped(std::move(refusal)));
    } else {
      Launch(run, check);
    }
    Pump();
  }

  // The files are fine and the switch was on a moment ago. The start itself looks at the switch and at a quit once more, under the lock a quit and the switch take.
  void Launch(uint64_t run, const ProgramCheck& check) {
    const ScriptRequest& request = jobs_.find(run)->second.request;
    const config::ProgramLimits limits = config::LimitsFor(request.kind);
    base::TimeDelta timeout = base::Milliseconds(limits.timeout_ms);
    if (!request.timeout.is_zero()) {
      timeout = std::clamp(request.timeout, base::Milliseconds(limits.min_timeout_ms), base::Milliseconds(limits.max_timeout_ms));
    }
    std::vector<std::string> argv = request.argv;
    // Exactly the file that was looked at: its real path, as the check worked it out. Nothing here looks at the disk.
    const std::string real = HookPathText(check.real);
    argv[0] = real;
    HookCaptureOptions capture;
    capture.output_bytes = limits.keep_bytes;
    capture.keep_head = limits.keep_head;
    const std::string label = Label(request.kind, request.id);
    std::map<std::string, std::string> environment = config::ProgramEnvironment(InheritedBrowserEnvironment(), HookPathText(config_folder_), request.kind, request.id,
                                                                                /*linux_desktop=*/BUILDFLAG(IS_LINUX));
    SecretAnswer& secrets = jobs_.find(run)->second.secrets;
    config::AddSecretsToEnvironment(request.secrets, secrets.values, &environment);
    const auto forget_values = [&secrets, &environment] {
      for (const auto& [name, value] : secrets.values) config::WipeText(&environment[config::kSecretEnvironmentPrefix + name]);
      config::WipeSecrets(&secrets.values);
    };
    if (options_.before_launch_for_testing) options_.before_launch_for_testing.Run();
    // A secret was changed since the values were read: they are read again, and the files looked at after that. What has started keeps its values.
    if (!request.secrets.empty() && secrets.generation != SecretsGeneration()) {
      forget_values();
      StartOne(run);
      return;
    }
    HookStartFailure failure = HookStartFailure::kNone;
    std::unique_ptr<HookProcess> process = HookProcess::Start(groups_, argv, environment, config_folder_, capture, &failure);
    // The process has its copy. These are of no more use.
    forget_values();
    if (!process) {
      ScriptResult result;
      result.resolved = HookPathText(check.path);
      result.real = real;
      switch (failure) {
        case HookStartFailure::kQuitting:
          result.skipped = "the browser is quitting";
          break;
        case HookStartFailure::kNotAllowed:
          result.skipped = config::ProgramStartRefusal(ThisOs(), /*allowed=*/false);
          break;
        case HookStartFailure::kNone:
        case HookStartFailure::kFailed:
          result.run.outcome = config::HookRun::Outcome::kNotStarted;
          result.run.time = base::TimeFormatAsIso8601(base::Time::Now());
          LOG(WARNING) << "Crescent programs: " << label << " could not be started";
          break;
      }
      Finish(run, std::move(result));
      return;
    }
    auto running = std::make_unique<Running>();
    running->kind = request.kind;
    running->process = std::move(process);
    running->started = Now();
    running->timeout = timeout;
    running->kill_grace = options_.kill_grace;
    running->resolved = HookPathText(check.path);
    running->real = real;
    running_.emplace(run, std::move(running));
    EnsureTimer();
  }

  void Poll() {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    std::vector<uint64_t> gone;      // the group is to be reaped now: its KILL time has come, or there is nothing left to wait for
    std::vector<uint64_t> finished;  // reaped already: the place is given back
    for (auto& [run, running] : running_) {
      if (options_.before_exit_read_for_testing) options_.before_exit_read_for_testing.Run();
      // The end of the first process is looked at without reaping it (the pipes are read as well).
      const std::optional<config::HookRun> ended = running->process->PollExit();
      // The time is taken now, after the end was read, and not once for the whole poll: reading the pipes of one program takes a while, and an end that is only seen now
      // must be judged against the clock of now.
      const base::TimeTicks now = Now();
      // TERM that this sequence did not send: Quit sends it from the UI thread, before its Disarm gets here. The note is made before the signal goes, and this look is after
      // the end was read, so a leader that ended at that TERM is never taken for one that ended on its own, and its group is kept until the KILL time.
      if (running->terminated.is_null() && running->process->TermSent()) {
        running->why = Why::kQuit;
        running->report = false;
        running->terminated = now;
      }
      // A limit that is past decides the result before an end that was only seen now: the program had no business running this long, or printing this much.
      if (running->terminated.is_null()) {
        if (running->process->OutputOverLimit()) {
          Terminate(run, *running, Why::kOverLimit, now);
        } else if (now - running->started >= running->timeout) {
          Terminate(run, *running, Why::kTimeout, now);
        }
      }
      if (ended && !running->resulted) {
        running->resulted = true;
        if (running->report) Deliver(run, *running, *ended);
      }
      if (!running->resulted) {
        if (!running->terminated.is_null() && !running->killed && now - running->terminated >= running->kill_grace) Kill(run, *running, now);
        continue;
      }
      // A provider that was told to stop and has ended: its own place is free now, so its next query does not wait for the KILL time. While other processes of its group
      // still run, it stays one of the two providers that run at once; once there are none, or the group is killed, it is not. The group is kept and killed all the same.
      if (running->kind == ScriptKind::kProvider && !running->terminated.is_null() && queue_.Runs(run)) {
        queue_.Release(run);
        if (!running->process->OthersInGroup()) queue_.Done(run);
      }
      // The first process has ended.
      if (running->process->Forgotten()) {
        // Its group is no longer ours to wait for or to signal (the end could not be read, or the shutdown's KILL has reaped it): the place is given back at once.
        gone.push_back(run);
      } else if (running->terminated.is_null()) {
        // It ended on its own, and is left as it ended. A TERM or KILL may have come in since the look above (a quit sends it from the UI thread), so the check of that
        // note and the reap are one step: when it is told by then, the group is kept to the KILL time like any other that was told.
        if (options_.before_reap_for_testing) options_.before_reap_for_testing.Run();
        switch (running->process->Reap(/*unless_told=*/true)) {
          case HookReap::kReaped:
            finished.push_back(run);
            break;
          case HookReap::kTold:
            running->why = Why::kQuit;
            running->report = false;
            running->terminated = Now();
            break;
          case HookReap::kNotYet:
            break;  // the next look
        }
      } else if (now - running->terminated >= running->kill_grace) {
        // Told to stop: its group is kept to the KILL time, so that what it started and ignored TERM does not outlive it.
        if (!running->killed) Kill(run, *running, now);
        gone.push_back(run);
      }
    }
    for (uint64_t run : gone) {
      const auto found = running_.find(run);
      if (found != running_.end() && found->second->process->Reap() == HookReap::kReaped) finished.push_back(run);  // else the next look
    }
    for (uint64_t run : finished) {
      running_.erase(run);
      queue_.Done(run);
    }
    Pump();
    if (running_.empty()) {
      poll_timer_.Stop();
      ReleaseSelf();
    }
  }

  // TERM to the group of `run`, for `why`, and the moment is kept.
  void Terminate(uint64_t run, Running& running, Why why, base::TimeTicks now) {
    running.why = why;
    running.terminated = now;
    running.process->Stop(/*force=*/false);
    if (options_.signal_for_testing) options_.signal_for_testing.Run(run, /*kill=*/false, now);
  }

  // KILL to the group of `run`, at `now` by the runner's clock. Once.
  void Kill(uint64_t run, Running& running, base::TimeTicks now) {
    running.killed = true;
    running.process->Stop(/*force=*/true);
    if (options_.signal_for_testing) options_.signal_for_testing.Run(run, /*kill=*/true, now);
  }

  base::TimeTicks Now() const { return options_.now_for_testing ? options_.now_for_testing.Run() : base::TimeTicks::Now(); }

  // The first process of `run` has ended with `how`: the result is told.
  void Deliver(uint64_t run, const Running& running, config::HookRun how) {
    auto job = jobs_.extract(run);
    if (job.empty()) return;
    const ScriptRequest& request = job.mapped().request;
    ScriptResult result;
    result.started = true;
    result.run = std::move(how);
    result.resolved = running.resolved;
    result.real = running.real;
    switch (running.why) {
      case Why::kTimeout:
        result.run.outcome = config::HookRun::Outcome::kTimedOut;
        result.run.code = 0;
        break;
      case Why::kCancelled:
        result.cancelled = true;
        break;
      case Why::kOverLimit:
      case Why::kQuit:
      case Why::kNone:
        break;
    }
    // A program that printed more than its kind keeps and then ended by itself, with any exit, has failed all the same.
    result.over_limit = running.process->OutputOverLimit();
    result.out = running.process->Output();
    result.errors = running.process->Errors();
    result.run.time = base::TimeFormatAsIso8601(base::Time::Now());
    result.run.last_error_line = config::LastOutputLine(result.errors);
    // What a program wrote may hold anything: it is in the log only when verbose logging is asked for (--v=1).
    if (!result.out.empty()) VLOG(1) << "Crescent programs: " << Label(request.kind, request.id) << " wrote: " << config::LastOutputLines(result.out);
    if (!result.errors.empty()) VLOG(1) << "Crescent programs: " << Label(request.kind, request.id) << " wrote to stderr: " << config::LastOutputLines(result.errors);
    if (!result.ok()) LOG(WARNING) << "Crescent programs: " << Label(request.kind, request.id) << " " << result.FailureText(request.kind);
    std::move(job.mapped().done).Run(std::move(result));
  }

  // Ends `run` before it had a process: the queue is told, and so is whoever asked.
  void Finish(uint64_t run, ScriptResult result) {
    queue_.Done(run);
    auto job = jobs_.extract(run);
    if (job.empty()) return;
    std::move(job.mapped().done).Run(std::move(result));
  }

  // Lets go of the reference that kept this alive after a quit. Not here and now: that could be the last one.
  void ReleaseSelf() {
    if (!keep_alive_) return;
    monitor_->PostTask(FROM_HERE, base::BindOnce([](scoped_refptr<ScriptRunnerImpl>) {}, std::move(keep_alive_)));
  }

  const scoped_refptr<base::SequencedTaskRunner> monitor_;  // this sequence: the processes are watched here
  const scoped_refptr<base::SequencedTaskRunner> checks_;   // the look at the files, and nothing else
  bool armed_ = false;
  base::FilePath config_folder_;
  scoped_refptr<HookProcessGroups> groups_;
  ScriptRunnerOptions options_;
  SecretSource secret_source_;
  config::ProgramQueue queue_;
  std::map<uint64_t, Job> jobs_;  // every run that waits, has its files looked at, or runs and has no result yet
  std::set<uint64_t> checking_;   // the runs whose secrets are being read or whose files are being looked at (they hold a place)
  std::map<uint64_t, std::unique_ptr<Running>> running_;
  base::RepeatingTimer poll_timer_;
  scoped_refptr<ScriptRunnerImpl> keep_alive_;  // set after a quit while a group is still to be killed
  SEQUENCE_CHECKER(sequence_checker_);
};

// ---- The runner ----

// static
ScriptRunner& ScriptRunner::Get() {
  static base::NoDestructor<ScriptRunner> runner;
  return *runner;
}

ScriptRunner::ScriptRunner() { DETACH_FROM_SEQUENCE(sequence_checker_); }

ScriptRunner::~ScriptRunner() { Quit(); }

void ScriptRunner::Attach(ConfigService* service, ScriptRunnerOptions options) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Start(service->config_folder(),
        base::BindRepeating(
            [](ConfigService* target, const ScriptReport& report) {
              config::ProgramLastRun last;
              last.kind = config::ScriptKindName(report.kind);
              last.id = report.id;
              last.file = report.file;
              last.program = report.program;
              last.resolved = report.resolved;
              last.real = report.real;
              last.run = report.run;
              if (report.over_limit) last.over_limit = config::ProgramOverLimitText(report.kind);
              target->ReportProgramRun(std::move(last));
            },
            base::Unretained(service)),
        std::move(options));
  service_ = service;
}

void ScriptRunner::Detach(ConfigService* service) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!service || service_ != service) return;
  Quit();
  service_ = nullptr;
}

void ScriptRunner::Start(const base::FilePath& config_folder, ReportCallback report, ScriptRunnerOptions options) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Quit();
  service_ = nullptr;  // whoever Attached before no longer owns this: its Detach must not stop what starts now
  quitting_ = false;
  started_ = true;
  config_folder_ = config_folder;
  report_ = std::move(report);
  // Earlier starts' groups with no leader left are of no more use.
  std::erase_if(retired_, [](const scoped_refptr<HookProcessGroups>& groups) { return !groups->HasLeaders(); });
  groups_ = base::MakeRefCounted<HookProcessGroups>();
  groups_->SetAllowed(allowed_);
  if (options.group_signal_for_testing) groups_->SetSignalObserverForTesting(options.group_signal_for_testing);
  // The same runner as before, if there was one: what an earlier start still has running keeps its place in the limits until it is gone. CONTINUE_ON_SHUTDOWN: a quit
  // waits for no program.
  if (!impl_) {
    impl_ = base::MakeRefCounted<ScriptRunnerImpl>(
        base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN}),
        base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN}));
  }
  impl_->monitor()->PostTask(FROM_HERE, base::BindOnce(&ScriptRunnerImpl::Arm, impl_, config_folder, groups_, std::move(options)));
  SetSecretSource(secret_source_);
}

void ScriptRunner::SetAllowed(bool allowed) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  allowed_ = allowed;
  // The one that counts: read by a start under the lock this takes.
  if (groups_) groups_->SetAllowed(allowed);
}

void ScriptRunner::SetSecretSource(SecretSource source) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  secret_source_ = std::move(source);
  // The runner asks from its own sequence, and the source answers on this one.
  if (!impl_) return;
  impl_->monitor()->PostTask(FROM_HERE, base::BindOnce(&ScriptRunnerImpl::SetSecretSource, impl_,
                                                       secret_source_ ? base::BindPostTaskToCurrentDefault(secret_source_) : SecretSource()));
}

std::string ScriptRunner::StartRefusal() const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return config::ProgramStartRefusal(ThisOs(), allowed_);
}

uint64_t ScriptRunner::Run(ScriptRequest request, base::OnceCallback<void(ScriptResult)> done) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const uint64_t run = ++last_run_;
  // Said at once, from here, when the answer does not need a look at the disk: the platform, the switch and a runner that is not running.
  std::string refusal;
  if (!started_) {
    refusal = quitting_ ? "the browser is quitting" : "programs cannot run here";
  } else {
    refusal = config::ProgramStartRefusal(ThisOs(), allowed_);
  }
  if (!refusal.empty()) {
    Refuse(std::move(done), std::move(refusal));
    return run;
  }
  ScriptReport report;
  report.kind = request.kind;
  report.id = request.id;
  report.file = DeclaringFileName(config_folder_, request.declared_in);
  report.program = request.argv.empty() ? std::string() : request.argv[0];
  impl_->monitor()->PostTask(
      FROM_HERE,
      base::BindOnce(&ScriptRunnerImpl::Run, impl_, run, std::move(request),
                     base::BindPostTaskToCurrentDefault(base::BindOnce(&ScriptRunner::Finished, weak_.GetWeakPtr(), std::move(report), std::move(done)))));
  return run;
}

void ScriptRunner::Cancel(uint64_t run) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (impl_ && started_) impl_->monitor()->PostTask(FROM_HERE, base::BindOnce(&ScriptRunnerImpl::Cancel, impl_, run));
}

void ScriptRunner::CancelUnlessStarted(uint64_t run) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (impl_ && started_) impl_->monitor()->PostTask(FROM_HERE, base::BindOnce(&ScriptRunnerImpl::CancelUnlessStarted, impl_, run));
}

void ScriptRunner::Quit() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  weak_.InvalidateWeakPtrs();
  // Here and now, on this thread: the runner's own sequence may never run again once the browser is shutting down.
  // The groups are kept (retired_) while a leader of theirs is not reaped, for KillLeftovers.
  if (groups_) {
    groups_->Quit();
    retired_.push_back(std::move(groups_));
  }
  // The runner's sequence is not stopped: it drops what waits, keeps what runs counted, and kills each group that ignored TERM when its time comes.
  if (impl_ && started_) impl_->monitor()->PostTask(FROM_HERE, base::BindOnce(&ScriptRunnerImpl::Disarm, impl_));
  groups_.reset();
  report_.Reset();
  started_ = false;
  quitting_ = true;
}

void ScriptRunner::KillLeftovers() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Quit();  // nothing starts from here on, and what still runs has been told to stop
  // Every set is signalled first, so that none waits behind another, and then every set is reaped against one deadline of two seconds in all. The lock of a set is let go
  // between two tries, and the sleep is outside it.
  for (const scoped_refptr<HookProcessGroups>& groups : retired_) groups->KillAll();
  const base::TimeTicks deadline = base::TimeTicks::Now() + base::Seconds(2);
  for (;;) {
    bool left = false;
    for (const scoped_refptr<HookProcessGroups>& groups : retired_) left = !groups->ReapDead() || left;
    if (!left || base::TimeTicks::Now() >= deadline) break;
    base::PlatformThread::Sleep(base::Milliseconds(1));
  }
  retired_.clear();
}

bool ScriptRunner::OwnsGroupsForTesting() const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (groups_ && groups_->HasLeaders()) return true;
  return std::ranges::any_of(retired_, [](const scoped_refptr<HookProcessGroups>& groups) { return groups->HasLeaders(); });
}

void ScriptRunner::PlacesHeldForTesting(base::OnceCallback<void(size_t)> answer) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!impl_) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(std::move(answer), size_t{0}));
    return;
  }
  impl_->monitor()->PostTask(FROM_HERE, base::BindOnce(&ScriptRunnerImpl::AskPlaces, impl_, base::BindPostTaskToCurrentDefault(std::move(answer))));
}

void ScriptRunner::Refuse(base::OnceCallback<void(ScriptResult)> done, std::string why) {
  if (!done) return;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(std::move(done), Skipped(std::move(why))));
}

void ScriptRunner::Finished(ScriptReport report, base::OnceCallback<void(ScriptResult)> done, ScriptResult result) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // A run that started, or could not be started, is told to the service. One that was refused, replaced or cancelled before it began is not a run. A provider's query that
  // was cancelled because the person typed on is not recorded either: the status would show a failure that is none.
  if (result.skipped.empty() && !(result.cancelled && report.kind == ScriptKind::kProvider) && report_) {
    report.resolved = result.resolved;
    report.real = result.real;
    report.run = result.run;
    report.over_limit = result.over_limit;
    report_.Run(report);
  }
  if (done) std::move(done).Run(std::move(result));
}

}  // namespace crescent
