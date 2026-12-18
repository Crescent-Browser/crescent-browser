// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/hook_process.h"

#include <algorithm>
#include <array>
#include <utility>

#include "base/logging.h"
#include "base/memory/ptr_util.h"
#include "base/synchronization/lock.h"
#include "build/build_config.h"

#if BUILDFLAG(IS_POSIX)
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include "base/files/file_util.h"
#include "base/files/scoped_file.h"
#include "base/posix/eintr_wrapper.h"
#include "base/posix/safe_strerror.h"
#endif

#if BUILDFLAG(IS_MAC)
#include <mach/mach.h>
#include <spawn.h>
#include <sys/proc.h>
#include <sys/sysctl.h>

extern "C" {
// As base/process/launch_mac.cc declares it.
int responsibility_spawnattrs_setdisclaim(posix_spawnattr_t attrs, int disclaim);
}  // extern "C"
#elif BUILDFLAG(IS_POSIX)
#include <string_view>

#include "base/files/file_enumerator.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#endif

namespace crescent {

#if BUILDFLAG(IS_POSIX)
namespace {

// At most this much is read from one pipe at one look, so a hook that writes without end does not hold the sequence.
constexpr size_t kDrainBytes = 1024 * 1024;

// A pipe from the hook: the read end stays here and never waits; the end of what came through is kept.
class Capture {
 public:
  // `head`: keep the first `limit` bytes and stop at the first one past them; else keep the last `limit`.
  Capture() = default;
  Capture(size_t limit, bool head) : limit_(limit), head_(head) {}
  bool Open() {
    if (!base::CreatePipe(&read_, &write_)) return false;
    // Neither end below 3, where the new process's own input and output go, and neither kept by whatever else the browser starts.
    for (base::ScopedFD* fd : {&read_, &write_}) {
      base::ScopedFD moved(HANDLE_EINTR(fcntl(fd->get(), F_DUPFD_CLOEXEC, 3)));
      if (!moved.is_valid()) return false;
      *fd = std::move(moved);
    }
    return base::SetNonBlocking(read_.get());
  }
  int write_fd() const { return write_.get(); }
  void CloseWriteEnd() { write_.reset(); }
  void Drain() {
    if (!read_.is_valid()) return;
    char buffer[16 * 1024];
    for (size_t total = 0; total < kDrainBytes;) {
      const ssize_t got = HANDLE_EINTR(read(read_.get(), buffer, sizeof(buffer)));
      if (got <= 0) break;
      total += static_cast<size_t>(got);
      if (head_) {
        const size_t room = limit_ - kept_.size();
        kept_.append(buffer, std::min(room, static_cast<size_t>(got)));
        if (static_cast<size_t>(got) > room) {
          // More than the limit was printed: nothing more is read, and what the process writes next gets SIGPIPE.
          over_ = true;
          Close();
          return;
        }
        continue;
      }
      kept_.append(buffer, static_cast<size_t>(got));
      if (kept_.size() > 2 * limit_) kept_.erase(0, kept_.size() - limit_);
    }
  }
  // What a hook left running writes from now on goes nowhere: it gets SIGPIPE or EPIPE.
  void Close() { read_.reset(); }
  bool over() const { return over_; }
  std::string Kept() const { return head_ || kept_.size() <= limit_ ? kept_ : kept_.substr(kept_.size() - limit_); }

 private:
  base::ScopedFD read_, write_;
  std::string kept_;
  size_t limit_ = kHookCaptureBytes;
  bool head_ = false;
  bool over_ = false;
};

#if BUILDFLAG(IS_MAC)
// The new process's id, or -1.
pid_t Spawn(const std::vector<std::string>& argv, const std::map<std::string, std::string>& environment, const base::FilePath& folder, int output, int errors) {
  posix_spawnattr_t attributes;
  posix_spawn_file_actions_t actions;
  if (posix_spawnattr_init(&attributes) != 0) return -1;
  if (posix_spawn_file_actions_init(&actions) != 0) {
    posix_spawnattr_destroy(&attributes);
    return -1;
  }
  int error = 0;
  auto step = [&error](int result) {
    if (error == 0) error = result;
  };
  // The browser ignores SIGPIPE, among others, and an ignored signal stays ignored across exec.
  sigset_t all, none;
  sigfillset(&all);
  sigemptyset(&none);
  step(posix_spawnattr_setsigdefault(&attributes, &all));
  step(posix_spawnattr_setsigmask(&attributes, &none));
  step(posix_spawnattr_setpgroup(&attributes, 0));
  step(posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETPGROUP));
  // The hook is responsible for itself: it does not get the camera, microphone, screen or file access the person gave Crescent.
  step(responsibility_spawnattrs_setdisclaim(&attributes, 1));
  // Without the browser's exception ports, a hook that crashes does not reach the browser's crash handler.
  step(posix_spawnattr_setexceptionports_np(&attributes, EXC_MASK_ALL | EXC_MASK_CRASH, MACH_PORT_NULL, EXCEPTION_DEFAULT, THREAD_STATE_NONE));
  // POSIX_SPAWN_CLOEXEC_DEFAULT: the new process has what is named here and nothing else.
  step(posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0));
  step(posix_spawn_file_actions_adddup2(&actions, output, STDOUT_FILENO));
  step(posix_spawn_file_actions_adddup2(&actions, errors, STDERR_FILENO));
  if (__builtin_available(macOS 26, *)) {
    step(posix_spawn_file_actions_addchdir(&actions, folder.value().c_str()));
  } else {
    step(posix_spawn_file_actions_addchdir_np(&actions, folder.value().c_str()));
  }

  std::vector<std::string> variables;
  for (const auto& [name, value] : environment) variables.push_back(name + "=" + value);
  std::vector<char*> arguments_pointers, environment_pointers;
  for (const std::string& argument : argv) arguments_pointers.push_back(const_cast<char*>(argument.c_str()));
  for (const std::string& variable : variables) environment_pointers.push_back(const_cast<char*>(variable.c_str()));
  arguments_pointers.push_back(nullptr);
  environment_pointers.push_back(nullptr);

  pid_t pid = -1;
  // posix_spawn, not posix_spawnp: that one hands a file the system cannot run to /bin/sh.
  step(error == 0 ? posix_spawn(&pid, argv[0].c_str(), &actions, &attributes, arguments_pointers.data(), environment_pointers.data()) : 0);
  posix_spawn_file_actions_destroy(&actions);
  posix_spawnattr_destroy(&attributes);
  if (error != 0) {
    LOG(WARNING) << "Crescent hooks: " << argv[0] << " could not be started: " << base::safe_strerror(error);
    return -1;
  }
  return pid;
}
#else
// Runs in the new process between fork and exec, so it only opens, reads, closes and leaves.
class ProgramCheck : public base::LaunchOptions::PreExecDelegate {
 public:
  explicit ProgramCheck(const char* path) : path_(path) {}
  void RunAsyncSafe() override {
    const int fd = open(path_, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    char head[4];
    const ssize_t got = fd < 0 ? -1 : HANDLE_EINTR(read(fd, head, sizeof(head)));
    if (fd >= 0) close(fd);
    if (got < 0 || !config::StartsLikeLinuxProgram(head, static_cast<size_t>(got))) _exit(127);
  }

 private:
  const char* const path_;
};

pid_t Spawn(const std::vector<std::string>& argv, const std::map<std::string, std::string>& environment, const base::FilePath& folder, int output, int errors) {
  // LaunchProcess puts every signal back at its default and closes every descriptor that is not named; stdin is /dev/null.
  base::LaunchOptions options;
  options.fds_to_remap = {{output, STDOUT_FILENO}, {errors, STDERR_FILENO}};
  options.current_directory = folder;
  options.clear_environment = true;
  for (const auto& [name, value] : environment) options.environment[name] = value;
#if BUILDFLAG(IS_LINUX)
  options.allow_new_privs = true;  // the person's own script, run as they would run it
#endif
  options.new_process_group = true;
  ProgramCheck check(argv[0].c_str());
  options.pre_exec_delegate = &check;
  const base::Process process = base::LaunchProcess(argv, options);
  return process.IsValid() ? process.Pid() : -1;
}
#endif  // BUILDFLAG(IS_MAC)

void Signal(pid_t group, int signal_number) {
  if (kill(-group, signal_number) != 0) kill(group, signal_number);
}

// Whether a process other than `leader` that has not ended is in the process group `leader`. `leader` is an ended process that has not been reaped, so the system lists
// it in its group: an answer without it is not an answer, and counts as "there are others".
#if BUILDFLAG(IS_MAC)
bool GroupHasOthers(pid_t leader) {
  std::array<int, 4> name = {CTL_KERN, KERN_PROC, KERN_PROC_PGRP, leader};
  std::vector<kinfo_proc> found(64);  // a group with more processes than this has others: sysctl then fails
  size_t bytes = found.size() * sizeof(kinfo_proc);
  if (sysctl(name.data(), static_cast<u_int>(name.size()), found.data(), &bytes, nullptr, 0) != 0) return true;
  found.resize(bytes / sizeof(kinfo_proc));
  bool listed = false;
  for (const kinfo_proc& process : found) {
    if (process.kp_proc.p_pid == leader) {
      listed = true;
    } else if (process.kp_proc.p_stat != SZOMB) {
      return true;
    }
  }
  return !listed;
}
#else
bool GroupHasOthers(pid_t leader) {
  bool listed = false;
  base::FileEnumerator processes(base::FilePath("/proc"), /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath folder = processes.Next(); !folder.empty(); folder = processes.Next()) {
    int pid = 0;
    std::string stat;
    if (!base::StringToInt(folder.BaseName().value(), &pid) || !base::ReadFileToString(folder.Append("stat"), &stat)) continue;
    // "pid (name) state ppid pgrp ...": the name may hold anything, so the fields are read after its last ")".
    const size_t end = stat.rfind(')');
    if (end == std::string::npos) continue;
    const std::vector<std::string_view> fields =
        base::SplitStringPiece(std::string_view(stat).substr(end + 1), " ", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
    int group = 0;
    if (fields.size() < 3 || !base::StringToInt(fields[2], &group) || group != leader) continue;
    if (pid == leader) {
      listed = true;
    } else if (fields[0] != "Z" && fields[0] != "X") {
      return true;
    }
  }
  return !listed;
}
#endif  // BUILDFLAG(IS_MAC)

}  // namespace

struct HookProcess::State {
  explicit State(HookCaptureOptions capture) : output(capture.output_bytes, capture.keep_head) {}
  scoped_refptr<HookProcessGroups> groups;
  pid_t pid = -1;
  Capture output;
  Capture errors;
  std::optional<config::HookRun> exited;  // PollExit's result, once the leader has ended and has not been reaped yet
};

void HookProcessGroups::SignalLocked(int pid, int signal_number) {
  lock_.AssertAcquired();
  if (!live_.contains(pid)) return;
  told_.insert(pid);  // before the signal: the sequence that watches the process may see it end at once
  if (observer_) observer_.Run(pid, signal_number == SIGKILL);
  Signal(pid, signal_number);
}

void HookProcessGroups::Quit() {
  base::AutoLock lock(lock_);
  quitting_ = true;
  for (int pid : live_) SignalLocked(pid, SIGTERM);
}

void HookProcessGroups::KillAll() {
  base::AutoLock lock(lock_);
  quitting_ = true;
  for (int pid : live_) SignalLocked(pid, SIGKILL);
}

bool HookProcessGroups::ReapDead() {
  base::AutoLock lock(lock_);
  for (auto it = live_.begin(); it != live_.end();) {
    int status = 0;
    if (HANDLE_EINTR(waitpid(*it, &status, WNOHANG)) == 0) {
      ++it;  // still there: the next try
      continue;
    }
    // Reaped, or not ours any more (ECHILD): forgotten either way, so that its number is never signalled again.
    told_.erase(*it);
    it = live_.erase(it);
  }
  return live_.empty();
}

void HookProcessGroups::SetSignalObserverForTesting(base::RepeatingCallback<void(int, bool)> observer) {
  base::AutoLock lock(lock_);
  observer_ = std::move(observer);
}

// static
std::unique_ptr<HookProcess> HookProcess::Start(scoped_refptr<HookProcessGroups> groups, const std::vector<std::string>& argv,
                                                const std::map<std::string, std::string>& environment, const base::FilePath& folder,
                                                HookCaptureOptions capture, HookStartFailure* failure) {
  HookStartFailure ignored = HookStartFailure::kNone;
  HookStartFailure& why = failure ? *failure : ignored;
  why = HookStartFailure::kFailed;
  auto state = std::make_unique<State>(capture);
  if (argv.empty() || !state->output.Open() || !state->errors.Open()) return nullptr;
  {
    // Held over the start, so that a quit sees every process there is, and a switch that is turned off is seen by the next start.
    base::AutoLock lock(groups->lock_);
    if (groups->quitting_) {
      why = HookStartFailure::kQuitting;
      return nullptr;
    }
    if (!groups->allowed_) {
      why = HookStartFailure::kNotAllowed;
      return nullptr;
    }
    state->pid = Spawn(argv, environment, folder, state->output.write_fd(), state->errors.write_fd());
    if (state->pid <= 0) return nullptr;
    groups->live_.insert(state->pid);
  }
  why = HookStartFailure::kNone;
  state->output.CloseWriteEnd();
  state->errors.CloseWriteEnd();
  state->groups = std::move(groups);
  return base::WrapUnique(new HookProcess(std::move(state)));
}

std::optional<config::HookRun> HookProcess::Poll() {
  state_->output.Drain();
  state_->errors.Drain();
  int status = 0;
  pid_t got = 0;
  {
    // Reaped and forgotten in one step: a quit never signals a number that is free to be used again.
    base::AutoLock lock(state_->groups->lock_);
    got = HANDLE_EINTR(waitpid(state_->pid, &status, WNOHANG));
    if (got == 0) return std::nullopt;
    state_->groups->live_.erase(state_->pid);
    state_->groups->told_.erase(state_->pid);
  }
  config::HookRun run;
  if (got != state_->pid) {
    run.outcome = config::HookRun::Outcome::kUnknown;
  } else if (WIFSIGNALED(status)) {
    run.outcome = config::HookRun::Outcome::kSignalled;
    run.code = WTERMSIG(status);
  } else {
    run.code = WEXITSTATUS(status);
  }
  // What was written just before the end.
  for (Capture* capture : {&state_->output, &state_->errors}) {
    capture->Drain();
    capture->Close();
  }
  return run;
}

std::optional<config::HookRun> HookProcess::PollExit() {
  if (state_->exited) return state_->exited;
  state_->output.Drain();
  state_->errors.Drain();
  siginfo_t info = {};
  int error = 0;  // not 0: the end could not be read
  {
    // The look and the forgetting are one step under the lock a signal is sent under: after a failed look no signal can reach this number, which may be someone else's.
    // WNOWAIT: the leader is looked at and left where it is, an ended process nobody has collected, so its number stays taken. WNOHANG: nothing waits under the lock.
    base::AutoLock lock(state_->groups->lock_);
    if (!state_->groups->live_.contains(state_->pid)) {
      error = ECHILD;  // forgotten before: reaped by the groups' ReapDead at the end of a shutdown
    } else if (HANDLE_EINTR(waitid(P_PID, static_cast<id_t>(state_->pid), &info, WEXITED | WNOHANG | WNOWAIT)) != 0) {
      // ECHILD (someone else reaped it) or anything but EINTR: this process cannot be waited for, and "still running" for ever would keep its place in the limits for ever.
      error = errno;
      state_->groups->live_.erase(state_->pid);
      state_->groups->told_.erase(state_->pid);
    } else if (info.si_pid == 0) {
      return std::nullopt;
    }
  }
  if (error != 0) {
    LOG(WARNING) << "Crescent programs: the end of a program could not be read: " << base::safe_strerror(error);
    for (Capture* capture : {&state_->output, &state_->errors}) {
      capture->Drain();
      capture->Close();
    }
    config::HookRun lost;
    lost.outcome = config::HookRun::Outcome::kUnknown;
    state_->exited = lost;
    return state_->exited;
  }
  config::HookRun run;
  switch (info.si_code) {
    case CLD_EXITED:
      run.code = info.si_status;
      break;
    case CLD_KILLED:
    case CLD_DUMPED:
      run.outcome = config::HookRun::Outcome::kSignalled;
      run.code = info.si_status;
      break;
    default:
      run.outcome = config::HookRun::Outcome::kUnknown;
      break;
  }
  // What was written just before the end.
  state_->output.Drain();
  state_->errors.Drain();
  state_->exited = run;
  return state_->exited;
}

HookReap HookProcess::Reap(bool unless_told) {
  if (!state_->exited) return HookReap::kNotYet;
  {
    // Reaped and forgotten in one step, as Poll does it, and with the look at the note of a TERM or KILL when it is asked for.
    base::AutoLock lock(state_->groups->lock_);
    if (state_->groups->live_.contains(state_->pid)) {
      if (unless_told && state_->groups->told_.contains(state_->pid)) return HookReap::kTold;
      int status = 0;
      if (HANDLE_EINTR(waitpid(state_->pid, &status, WNOHANG)) == 0) return HookReap::kNotYet;
      state_->groups->live_.erase(state_->pid);
      state_->groups->told_.erase(state_->pid);
    }
    // Not in the set: forgotten before (a read that failed, a shutdown's ReapDead). The number is not waited for, and nothing is reaped.
  }
  for (Capture* capture : {&state_->output, &state_->errors}) {
    capture->Drain();
    capture->Close();
  }
  return HookReap::kReaped;
}

bool HookProcess::Forgotten() const {
  base::AutoLock lock(state_->groups->lock_);
  return !state_->groups->live_.contains(state_->pid);
}

bool HookProcess::OthersInGroup() const {
  // Outside the lock: nothing is signalled here, and a leader that has not been reaped keeps the group's number from being used again.
  return Forgotten() || GroupHasOthers(state_->pid);
}

bool HookProcess::TermSent() const {
  base::AutoLock lock(state_->groups->lock_);
  return state_->groups->told_.contains(state_->pid);
}

void HookProcess::Stop(bool force) {
  base::AutoLock lock(state_->groups->lock_);
  state_->groups->SignalLocked(state_->pid, force ? SIGKILL : SIGTERM);
}

std::string HookProcess::Output() const { return state_->output.Kept(); }
std::string HookProcess::Errors() const { return state_->errors.Kept(); }
bool HookProcess::OutputOverLimit() const { return state_->output.over(); }

#else  // !BUILDFLAG(IS_POSIX)

struct HookProcess::State {};

void HookProcessGroups::Quit() {
  base::AutoLock lock(lock_);
  quitting_ = true;
}

void HookProcessGroups::KillAll() {
  base::AutoLock lock(lock_);
  quitting_ = true;
}

bool HookProcessGroups::ReapDead() { return true; }

void HookProcessGroups::SetSignalObserverForTesting(base::RepeatingCallback<void(int, bool)>) {}

// static
std::unique_ptr<HookProcess> HookProcess::Start(scoped_refptr<HookProcessGroups>, const std::vector<std::string>&, const std::map<std::string, std::string>&,
                                                const base::FilePath&, HookCaptureOptions, HookStartFailure* failure) {
  if (failure) *failure = HookStartFailure::kFailed;
  return nullptr;
}
std::optional<config::HookRun> HookProcess::Poll() { return config::HookRun(); }
std::optional<config::HookRun> HookProcess::PollExit() { return config::HookRun(); }
HookReap HookProcess::Reap(bool) { return HookReap::kReaped; }
bool HookProcess::Forgotten() const { return false; }
bool HookProcess::OthersInGroup() const { return true; }
bool HookProcess::TermSent() const { return false; }
void HookProcess::Stop(bool) {}
std::string HookProcess::Output() const { return std::string(); }
std::string HookProcess::Errors() const { return std::string(); }
bool HookProcess::OutputOverLimit() const { return false; }

#endif  // BUILDFLAG(IS_POSIX)

HookProcessGroups::HookProcessGroups() = default;
HookProcessGroups::~HookProcessGroups() = default;

bool HookProcessGroups::quitting() const {
  base::AutoLock lock(lock_);
  return quitting_;
}

void HookProcessGroups::SetAllowed(bool allowed) {
  base::AutoLock lock(lock_);
  allowed_ = allowed;
}

bool HookProcessGroups::allowed() const {
  base::AutoLock lock(lock_);
  return allowed_;
}

bool HookProcessGroups::HasLeaders() const {
  base::AutoLock lock(lock_);
  return !live_.empty();
}

HookProcess::HookProcess(std::unique_ptr<State> state) : state_(std::move(state)) {}
HookProcess::~HookProcess() = default;

}  // namespace crescent
