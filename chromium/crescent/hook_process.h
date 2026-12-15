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
#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include "base/synchronization/lock.h"
#include "base/thread_annotations.h"
#include <native/core/config/hooks.h>

namespace crescent {

// Each of a hook's stdout and stderr is kept up to this many bytes (its end).
inline constexpr size_t kHookCaptureBytes = 64 * 1024;

// The process groups of the hooks that run: shared by the sequence that starts and reaps them and the thread that quits the browser.
class HookProcessGroups : public base::RefCountedThreadSafe<HookProcessGroups> {
 public:
  HookProcessGroups();
  // The browser quits: TERM to the group of every hook whose process has not been reaped, and nothing starts from now on. Waits for nothing.
  void Quit();
  bool quitting() const;

 private:
  friend class base::RefCountedThreadSafe<HookProcessGroups>;
  friend class HookProcess;
  ~HookProcessGroups();

  mutable base::Lock lock_;
  std::set<int> live_ GUARDED_BY(lock_);  // process ids, each the leader of its group, not yet reaped
  bool quitting_ GUARDED_BY(lock_) = false;
};

class HookProcess {
 public:
  // Starts `argv[0]` (a full path; nothing is looked up on PATH) with the rest as its arguments, `environment` as its whole environment, in `folder`. Null when
  // it cannot be started, when the browser quits, and on a platform that does not run hooks.
  static std::unique_ptr<HookProcess> Start(scoped_refptr<HookProcessGroups> groups, const std::vector<std::string>& argv,
                                            const std::map<std::string, std::string>& environment, const base::FilePath& folder);
  HookProcess(const HookProcess&) = delete;
  HookProcess& operator=(const HookProcess&) = delete;
  // The pipes are closed; a process that still writes to them gets SIGPIPE.
  ~HookProcess();

  // Reads what the pipes hold. The result once the hook has ended (the pipes are then closed); none while it runs. Call it often: a hook waits while a pipe is
  // full.
  std::optional<config::HookRun> Poll();
  // TERM, or KILL, to the hook and whatever it started.
  void Stop(bool force);
  std::string Output() const;
  std::string Errors() const;

 private:
  struct State;
  explicit HookProcess(std::unique_ptr<State> state);
  std::unique_ptr<State> state_;
};

}  // namespace crescent

#endif  // CRESCENT_HOOK_PROCESS_H_
