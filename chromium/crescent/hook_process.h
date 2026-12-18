// Copyright 2026 Crescent Authors. MIT License.
// One hook's process (issue #279, PR 6): the platform half of running a hook. A hook is started directly (its path and arguments, never a shell), in a process
// group of its own, with nothing on its input and a pipe for each of its stdout and stderr; whoever started it polls it until it ends.
//
//   macOS  posix_spawn (never posix_spawnp): every signal back at its default and none blocked, only descriptors 0, 1 and 2, no exception ports of the
//          browser's (a crashing hook is not the browser's crash), and responsible for itself, so it gets none of the browser's privacy grants.
//   Linux  base::LaunchProcess, with a check in the new process, just before it runs the file, that the file starts with "#!" or is ELF: the C library would
//          hand any other to /bin/sh.
//   Windows does not run hooks.
#ifndef CRESCENT_HOOK_PROCESS_H_
#define CRESCENT_HOOK_PROCESS_H_

#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include "base/synchronization/lock.h"
#include "base/thread_annotations.h"
#include <native/core/config/hooks.h>

namespace crescent {

// Each of a hook's stdout and stderr is kept up to this many bytes (its end).
inline constexpr size_t kHookCaptureBytes = 64 * 1024;

// How much of a process's stdout is kept (stderr is always its last kHookCaptureBytes). By default the last `output_bytes` bytes, as hooks have it. With `keep_head`
// the first `output_bytes`: the read stops at the first byte past them, the read end of the pipe is closed (what the process writes next gets SIGPIPE) and
// HookProcess::OutputOverLimit() is true from then on, so that whoever runs it can end it. A program that prints exactly `output_bytes` is within its limit.
struct HookCaptureOptions {
  size_t output_bytes = kHookCaptureBytes;
  bool keep_head = false;
};

// Why HookProcess::Start returned nothing.
enum class HookStartFailure {
  kNone,        // it started
  kQuitting,    // the groups' Quit was called
  kNotAllowed,  // the groups' SetAllowed(false) was called (programs only)
  kFailed,      // the system could not start it
};

// The process groups of the hooks that run: shared by the sequence that starts and reaps them and the thread that quits the browser.
class HookProcessGroups : public base::RefCountedThreadSafe<HookProcessGroups> {
 public:
  HookProcessGroups();
  // The browser quits: TERM to the group of every hook whose process has not been reaped, and nothing starts from now on. Waits for nothing.
  void Quit();
  bool quitting() const;
  // Programs only (crescent/script_runner.h; hooks never call it, and start allowed): while off, nothing starts. It is read under the same lock as `quitting`, immediately
  // before the process is made, so a process is never started on an answer the switch no longer gives: once SetAllowed(false) has returned, no start is under way
  // and none begins. A process that is already running is not touched. Waits for a start that is in progress (a few milliseconds).
  void SetAllowed(bool allowed);
  bool allowed() const;
  // The very end of a browser's shutdown (ScriptRunner::KillLeftovers), in two steps so that nothing waits while another set still has a group to kill:
  //   KillAll()   nothing starts from now on, and KILL goes to the group of every leader that is not reaped yet.
  //   ReapDead()  one try, that waits for nothing: every leader that has died is reaped and forgotten. True when no leader is left. The caller sleeps between tries, and
  //               the lock is not held while it does.
  // A group whose leader is gone is never touched: its number may be someone else's.
  void KillAll();
  bool ReapDead();
  // Whether some leader of this set is not reaped yet.
  bool HasLeaders() const;
  // Tests only: told every signal that is sent to a group (`kill` is true for KILL, false for TERM), from whatever thread sends it and under this set's lock. Whatever it does
  // must not come back here.
  void SetSignalObserverForTesting(base::RepeatingCallback<void(int pid, bool kill)> observer);

 private:
  friend class base::RefCountedThreadSafe<HookProcessGroups>;
  friend class HookProcess;
  ~HookProcessGroups();

  mutable base::Lock lock_;
  std::set<int> live_ GUARDED_BY(lock_);  // process ids, each the leader of its group, not yet reaped
  // The ones of `live_` that have been sent TERM or KILL, by anyone and from any thread: Stop(), Quit() and KillAll() write here (SignalLocked), under the lock and before the
  // signal goes, so whoever sees the leader end afterwards can tell that it was told to (HookProcess::TermSent).
  std::set<int> told_ GUARDED_BY(lock_);
  bool quitting_ GUARDED_BY(lock_) = false;
  bool allowed_ GUARDED_BY(lock_) = true;
  base::RepeatingCallback<void(int, bool)> observer_ GUARDED_BY(lock_);  // tests only

  // The one way a signal goes to a group, and so the one rule: a number that is not in `live_` at this moment, under the lock, is never signalled, neither as a group nor
  // as a process. Whatever reaps a leader or forgets it takes it out of `live_` under the same lock hold, so a number that is free to be used again is never in it.
  // The note in `told_` is made before the signal.
  void SignalLocked(int pid, int signal_number) EXCLUSIVE_LOCKS_REQUIRED(lock_);
};

// What HookProcess::Reap did.
enum class HookReap {
  kReaped,  // the leader is reaped (or its group was forgotten before: there is nothing to reap), and the pipes are closed
  kNotYet,  // it has not ended, or the system does not give it up yet: the next look
  kTold,    // only with `unless_told`: TERM or KILL has been sent to its group, so it was left where it is
};

class HookProcess {
 public:
  // Starts `argv[0]` (a full path; nothing is looked up on PATH) with the rest as its arguments, `environment` as its whole environment, in `folder`. Null when
  // it cannot be started, when the browser quits, and on a platform that does not run hooks. `capture` says how much of its stdout is kept.
  // `failure`, when given, says why a null came back.
  static std::unique_ptr<HookProcess> Start(scoped_refptr<HookProcessGroups> groups, const std::vector<std::string>& argv,
                                            const std::map<std::string, std::string>& environment, const base::FilePath& folder,
                                            HookCaptureOptions capture = HookCaptureOptions(), HookStartFailure* failure = nullptr);
  HookProcess(const HookProcess&) = delete;
  HookProcess& operator=(const HookProcess&) = delete;
  // The pipes are closed; a process that still writes to them gets SIGPIPE.
  ~HookProcess();

  // Reads what the pipes hold. The result once the hook has ended (the pipes are then closed); none while it runs. Call it often: a hook waits while a pipe is
  // full.
  std::optional<config::HookRun> Poll();
  // For programs (crescent/script_runner.h), which keep the group of a leader that has ended until their KILL time. Poll() reaps the leader the moment it ends, and a
  // group with no leader may be given to another process; these two do not:
  //   PollExit()  reads the pipes like Poll(). The result once the leader has ended, the same result on every call after it, none while it runs. It does not reap it: the
  //               ended leader stays a zombie, so its process group id cannot be used by anyone else, and Stop() still reaches the group (and what it still holds).
  //   Reap()      reaps the ended leader (PollExit() has returned its result) and forgets its group, in one step under the groups' lock, and closes the pipes. With
  //               `unless_told` it leaves the leader where it is when TERM or KILL has been sent to the group (kTold): the check and the reap are one step, so a quit that
  //               comes between a look at TermSent() and the reap is never lost, and what the group still holds is killed at the KILL time.
  // A process that is handed to one of them is not handed to Poll().
  //   The group is forgotten (Forgotten() is true) when it was reaped, when the groups' ReapDead() reaped it at a shutdown, and when the leader's end cannot be read at all:
  //   waitid, tried under the groups' lock and without waiting, fails with ECHILD (someone else reaped it) or with anything but EINTR. PollExit() then returns kUnknown,
  //   and the group is taken out of the set in that same step, so that no signal can reach its number afterwards (it may be someone else's), and nothing waits for it or
  //   reaps it. The pipes are closed and the warning is logged after the lock is let go.
  std::optional<config::HookRun> PollExit();
  HookReap Reap(bool unless_told = false);
  // True once this process's group is no longer ours: nothing is signalled to it, waited for or reaped.
  bool Forgotten() const;
  // For a group that is kept after its leader has ended (PollExit): whether some other process of the group has not ended. False only when the system lists the group and
  // shows nothing in it but the ended leader, so nothing of it can start anything any more. True when it cannot be told, and for a group that is forgotten. It signals
  // nothing.
  bool OthersInGroup() const;
  // TERM, or KILL, to the hook and whatever it started. Nothing for a group that is forgotten.
  void Stop(bool force);
  // Whether TERM or KILL has been sent to this process's group by anyone (Stop(), HookProcessGroups::Quit() from the UI thread, KillAll()). It is set before the signal goes,
  // so a leader that ended because of the signal is never seen ending while this is still false.
  bool TermSent() const;
  std::string Output() const;
  std::string Errors() const;
  // True once the process has printed more than `capture.output_bytes` with `keep_head` (so Output() is its first bytes and nothing past them was read). Never true
  // without `keep_head`. It does not end the process: Stop does.
  bool OutputOverLimit() const;

 private:
  struct State;
  explicit HookProcess(std::unique_ptr<State> state);
  std::unique_ptr<State> state_;
};

}  // namespace crescent

#endif  // CRESCENT_HOOK_PROCESS_H_
