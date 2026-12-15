// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/hook_process.h"

#include <utility>

#include "base/logging.h"
#include "base/memory/ptr_util.h"
#include "base/synchronization/lock.h"
#include "build/build_config.h"

#if BUILDFLAG(IS_POSIX)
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

extern "C" {
// As base/process/launch_mac.cc declares it.
int responsibility_spawnattrs_setdisclaim(posix_spawnattr_t attrs, int disclaim);
}  // extern "C"
#elif BUILDFLAG(IS_POSIX)
#include "base/process/launch.h"
#include "base/process/process.h"
#endif

namespace crescent {

#if BUILDFLAG(IS_POSIX)
namespace {

// At most this much is read from one pipe at one look, so a hook that writes without end does not hold the sequence.
constexpr size_t kDrainBytes = 1024 * 1024;

// A pipe from the hook: the read end stays here and never waits; the end of what came through is kept.
class Capture {
 public:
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
      kept_.append(buffer, static_cast<size_t>(got));
      if (kept_.size() > 2 * kHookCaptureBytes) kept_.erase(0, kept_.size() - kHookCaptureBytes);
    }
  }
  // What a hook left running writes from now on goes nowhere: it gets SIGPIPE or EPIPE.
  void Close() { read_.reset(); }
  std::string Kept() const { return kept_.size() <= kHookCaptureBytes ? kept_ : kept_.substr(kept_.size() - kHookCaptureBytes); }

 private:
  base::ScopedFD read_, write_;
  std::string kept_;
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

}  // namespace

struct HookProcess::State {
  scoped_refptr<HookProcessGroups> groups;
  pid_t pid = -1;
  Capture output, errors;
};

void HookProcessGroups::Quit() {
  base::AutoLock lock(lock_);
  quitting_ = true;
  for (int pid : live_) Signal(pid, SIGTERM);
}

// static
std::unique_ptr<HookProcess> HookProcess::Start(scoped_refptr<HookProcessGroups> groups, const std::vector<std::string>& argv,
                                                const std::map<std::string, std::string>& environment, const base::FilePath& folder) {
  auto state = std::make_unique<State>();
  if (argv.empty() || !state->output.Open() || !state->errors.Open()) return nullptr;
  {
    // Held over the start, so that a quit sees every process there is.
    base::AutoLock lock(groups->lock_);
    if (groups->quitting_) return nullptr;
    state->pid = Spawn(argv, environment, folder, state->output.write_fd(), state->errors.write_fd());
    if (state->pid <= 0) return nullptr;
    groups->live_.insert(state->pid);
  }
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

void HookProcess::Stop(bool force) {
  base::AutoLock lock(state_->groups->lock_);
  if (state_->groups->live_.contains(state_->pid)) Signal(state_->pid, force ? SIGKILL : SIGTERM);
}

std::string HookProcess::Output() const { return state_->output.Kept(); }
std::string HookProcess::Errors() const { return state_->errors.Kept(); }

#else  // !BUILDFLAG(IS_POSIX)

struct HookProcess::State {};

void HookProcessGroups::Quit() {
  base::AutoLock lock(lock_);
  quitting_ = true;
}

// static
std::unique_ptr<HookProcess> HookProcess::Start(scoped_refptr<HookProcessGroups>, const std::vector<std::string>&, const std::map<std::string, std::string>&,
                                                const base::FilePath&) {
  return nullptr;
}
std::optional<config::HookRun> HookProcess::Poll() { return config::HookRun(); }
void HookProcess::Stop(bool) {}
std::string HookProcess::Output() const { return std::string(); }
std::string HookProcess::Errors() const { return std::string(); }

#endif  // BUILDFLAG(IS_POSIX)

HookProcessGroups::HookProcessGroups() = default;
HookProcessGroups::~HookProcessGroups() = default;

bool HookProcessGroups::quitting() const {
  base::AutoLock lock(lock_);
  return quitting_;
}

HookProcess::HookProcess(std::unique_ptr<State> state) : state_(std::move(state)) {}
HookProcess::~HookProcess() = default;

}  // namespace crescent
