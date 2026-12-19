// Copyright 2026 Crescent Authors. MIT License.
// The browser's side of the control channel (docs/plans/v0.2/cli-and-agents.md, sections 2.2 to 2.7 and 2.10): while `[scripts] control` is on, a socket in
// the run folder and the files that lead the `crescent` tool to it, for this data folder. One per browser. UI thread; the socket is on the thread it is given
// (control_socket.h), and the files and the script log are written on a sequence of the thread pool that finishes before the browser quits. POSIX only.
#ifndef CRESCENT_CONTROL_SERVICE_H_
#define CRESCENT_CONTROL_SERVICE_H_

#include <stdint.h>
#include <sys/types.h>

#include <memory>
#include <optional>
#include <string>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/task/sequenced_task_runner.h"
#include "base/threading/sequence_bound.h"
#include "base/time/tick_clock.h"
#include "components/prefs/pref_change_registrar.h"
#include "crescent/control_dispatcher.h"
#include "crescent/control_socket.h"
#include "native/core/control/server_files.h"

class PrefService;

namespace crescent {

class ConfigService;

struct ControlOptions {
  ControlOptions();
  ControlOptions(ControlOptions&&);
  ~ControlOptions();

  base::FilePath user_data_dir;
  base::FilePath run_dir;  // control::RunDirPath of this session, as the tool computes it
  std::string bundle_id;   // of the app; empty where there is none
  // A thread that can watch descriptors: the browser's IO thread.
  scoped_refptr<base::SequencedTaskRunner> io_runner;
  raw_ptr<PrefService> local_state = nullptr;  // holds crescent.control.enabled; outlives the service until Stop()
  std::unique_ptr<ControlHost> host;
  base::WeakPtr<ConfigService> config;
  // The browser's version. Run on the file sequence, since finding it may read a file.
  base::RepeatingCallback<std::string()> read_version;
  raw_ptr<const base::TickClock> clock = nullptr;  // tests: the lockout's clock
  std::optional<uid_t> own_user_for_testing;      // tests: who the listener lets in
};

// Why the files could not be prepared (empty when the socket may be made), and the browser's version.
struct ControlPrepared {
  std::string why;
  std::string version;
};

// Everything of the service that touches the disk, on one sequence, so that what is written and what is removed stay in order.
class ControlFiles {
 public:
  ControlFiles(control::ControlPaths paths, std::string bundle_id, base::RepeatingCallback<std::string()> read_version);
  ~ControlFiles();

  // What an earlier browser of this data folder left when it did not quit cleanly.
  void RemoveStale();
  ControlPrepared Prepare();
  // Empty, else why not.
  std::string Publish(std::string token, std::string started_at);
  void Remove(std::string token);
  // Adds a line to the script log. A failure is said once and goes no further.
  void Log(control::LogContext context, control::Request request);

 private:
  const control::ControlPaths paths_;
  const std::string bundle_id_;
  const base::RepeatingCallback<std::string()> read_version_;
  std::string version_;
  control::ScriptLogFile log_;
  bool said_ = false;
};

class ControlService {
 public:
  explicit ControlService(ControlOptions options);
  ControlService(const ControlService&) = delete;
  ControlService& operator=(const ControlService&) = delete;
  ~ControlService();

  // Clears what a crash left, listens when the switch is on, and from now on follows it.
  void Start();
  // Closes the socket and removes this process's files. The files go even when the browser quits right after.
  void Stop();

  // Listening, with the files published.
  bool listening() const { return state_ == State::kListening; }

  // Tests only: looks at the lockout on the socket's thread, then runs `done` here.
  void CheckLockoutForTesting(base::OnceClosure done);

 private:
  enum class State { kOff, kStarting, kListening, kFailed };

  void Follow();
  void Enable();
  void Disable();
  void OnPrepared(uint64_t generation, ControlPrepared prepared);
  void OnListening(uint64_t generation, std::string why);
  void OnPublished(uint64_t generation, std::string why);
  void Fail(const std::string& why);
  void Hello(base::OnceCallback<void(control::HelloData)> reply);
  void Request(ControlCall call, base::OnceCallback<void(std::string)> reply);
  void Log(control::LogContext context, control::Request request, base::OnceClosure done);

  ControlOptions options_;
  State state_ = State::kOff;
  uint64_t generation_ = 0;  // of the listener: an answer for an older one is dropped
  std::string token_;
  std::string socket_path_;
  std::string started_at_;
  PrefChangeRegistrar registrar_;
  scoped_refptr<base::SequencedTaskRunner> file_runner_;
  base::SequenceBound<ControlFiles> files_;
  base::SequenceBound<ControlListener> listener_;
  std::unique_ptr<ControlDispatcher> dispatcher_;

  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<ControlService> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_CONTROL_SERVICE_H_
