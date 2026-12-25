// Copyright 2026 Crescent Authors. MIT License.
// The browser's side of the control channel (docs/plans/v0.2/cli-and-agents.md, sections 2.2 to 2.7 and 2.10): while `[scripts] control` is on, a socket in
// the run folder and the files that lead the `crescent` tool to it, for this data folder. One per browser. UI thread; the socket is on the thread it is given
// (control_socket.h), and the files and the script log are written on a sequence of the thread pool that finishes before the browser quits. It also keeps the
// grants (control_grants.h), which Settings shows whether the channel is on or off. POSIX only.
#ifndef CRESCENT_CONTROL_SERVICE_H_
#define CRESCENT_CONTROL_SERVICE_H_

#include <stdint.h>
#include <sys/types.h>

#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/task/sequenced_task_runner.h"
#include "base/threading/sequence_bound.h"
#include "base/time/tick_clock.h"
#include "base/time/time.h"
#include "components/prefs/pref_change_registrar.h"
#include "crescent/control_dispatcher.h"
#include "crescent/control_grants.h"
#include "crescent/control_socket.h"
#include "native/core/control/grants.h"
#include "native/core/control/script_runs.h"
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
  // Where the key of the grants file is kept; empty where the system keeps none, and the file is then plain.
  GrantsKeyStore grants_keys;
  raw_ptr<const base::TickClock> clock = nullptr;  // tests: the clock of the lockout and of the rest after "Not now"
  std::optional<uid_t> own_user_for_testing;      // tests: who the listener lets in
  base::TimeDelta prompt_hold = base::Milliseconds(control::kPromptHoldMs);  // tests give a shorter one
  size_t reply_limit = control::kMaxReplyLine;                              // tests give a shorter one
  base::TimeDelta look_limit = base::Seconds(10);                           // of a `theme look`; tests give a shorter one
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
  // The last `max` lines of the script log, the oldest first.
  std::vector<std::string> RecentLog(size_t max);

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

  // The person's Stop on a tab, and Stop all scripts (section 4.4): the second ends every session and closes every connection.
  void StopTab(const std::string& live, const std::string& site);
  void StopAllScripts();
  // "Stop this script", for one run of the script log: what it did, in a sentence for the person. Another run, and what every script is allowed, stays as it is.
  std::string StopScript(const control::ScriptRun& run);
  // Whether the run has a connection open or a page session, so that there is something to stop.
  bool HasScript(const control::ScriptRun& run) const { return dispatcher_->HasRun(run); }
  // A tab's page has another document: the refs of its last snapshot end (section 4.2).
  void NewDocument(const std::string& live);
  // The tabs or the windows of a throwaway session changed (ControlDispatcher::ThrowawayChanged).
  void ThrowawayChanged(const std::string& place, bool open);
  // A page that a script's act opened from a held tab (ControlDispatcher::MayTakeOpened and TakeOpened).
  bool MayTakeOpened(const std::string& from) const;
  bool TakeOpened(const std::string& from, const std::string& live, const std::string& identity);
  // A private or Guest browser was added: a question on screen about handing over a tab goes away (`private_window`).
  void PrivateWindowAdded();

  // For Settings: what is granted and refused, and the recent lines of the script log.
  ControlGrants& grants() { return *grants_; }
  void ReadRecentLog(base::OnceCallback<void(std::vector<std::string>)> done);

  // The running browser's service, for Settings; null before it starts, after it stops and in a test.
  static ControlService* OfBrowser();
  static void SetOfBrowser(ControlService* service);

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
  void Request(uint64_t generation, ControlCall call, base::OnceCallback<void(std::string)> reply);
  void Closed(uint64_t generation, std::string connection);
  // Every request that was posted before the run was stopped has arrived.
  void StopSeen(uint64_t generation, const control::ScriptRun& run);
  void Log(control::LogContext context, control::Request request, base::OnceClosure done);

  ControlOptions options_;
  State state_ = State::kOff;
  uint64_t generation_ = 0;  // of the listener: an answer for an older one is dropped
  // How often Stop all has run: a request of a connection from before the last one is dropped, and it is sent nothing more.
  const scoped_refptr<ControlStops> stops_ = base::MakeRefCounted<ControlStops>();
  // The connections StopScript closes, until they are: what one of them has already posted acts on nothing.
  std::set<std::string> closing_;
  // The runs StopScript has stopped, until the listener's thread has seen the stop. A first request on a new connection says only when it arrives whose it is.
  std::vector<control::ScriptRun> stopping_;
  std::string token_;
  std::string socket_path_;
  std::string started_at_;
  PrefChangeRegistrar registrar_;
  scoped_refptr<base::SequencedTaskRunner> file_runner_;
  base::SequenceBound<ControlFiles> files_;
  base::SequenceBound<ControlListener> listener_;
  std::unique_ptr<ControlGrants> grants_;
  std::unique_ptr<ControlDispatcher> dispatcher_;  // uses grants_

  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<ControlService> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_CONTROL_SERVICE_H_
