// Copyright 2026 Crescent Authors. MIT License.
// Runs the programs a person's config files name (docs/plans/v0.2/files-and-rules.md 0.5): a command's `run`, a provider, a Live Folder script and, later, a widget.
// Hooks keep their own runner (crescent/hook_runner.h); both start a process the same way (crescent/hook_process.h).
//
// A request is looked at twice: once when it is made (the switch, the platform and the limits) and again just before the program starts, when it has waited its turn
// (the switch again, the arguments, the file that declares the program, the program itself, and the folders above both). A program starts only when:
//   * Run my programs is on (Settings > Advanced; Local State crescent.programs.allowed, never a file) and this is macOS or Linux;
//   * the file that declares it, and the folders above that file, cannot be changed by other users of this computer;
//   * the program is named in full (scripts/<name>, ~/..., a place, or an absolute path; never a name looked up on PATH) and passes config::ProgramSkipReason;
//   * the kind's limits allow it (config::ProgramQueue).
// It is then started with no shell, the arguments as their own bytes, the config folder as its working directory, nothing on its input, its own process group, and
// TERM, then KILL five seconds later, when its time is up. Its environment is a hook's, with CRESCENT_KIND and CRESCENT_ID in place of CRESCENT_EVENT.
//
// An entry may name secrets (ScriptRequest::secrets). They are asked for (SetSecretSource) before the files are looked at, so that nothing waits between that look and the
// start, and only that one process gets them, as CRESCENT_SECRET_<name>. One that is not set, or that cannot be read, means that the program does not start.
//
// The switch is read once more at the last moment, under the lock that Quit takes (HookProcessGroups), right before the process is made: a file check can be slow, and
// a person who turns the switch off must not have a program start on an answer the switch no longer gives.
//
// When a program is told to stop (its time is up, it printed too much, Cancel, Quit), its whole process group is kept until the KILL time, even if its first process
// ended at once: whatever it started and left running is killed then, and the group's place in the limits stays taken until then. The result of the run is told as soon
// as its first process has ended. A provider is the one exception: each keystroke cancels the query before it, so once the first process of a stopped run has ended, that
// provider may start its next one (config::ProgramQueue::Release). The stopped run stays one of the two providers that run at once until no other process of its group is
// left, or the group is killed; so a program that ignores TERM counts until then. A program that ends on its own is left as it ended. Whoever sent the TERM, from whatever thread (Quit sends it from the UI thread), it is
// noted on the process before it goes (HookProcess::TermSent), so a leader that ends at it is never taken for one that ended on its own.
//
// A browser that is shutting down no longer runs delayed tasks, so the KILL of a program that ignored TERM cannot be left to the runner's timer: KillLeftovers, called
// late in the shutdown (ConfigService::StopBrowserService, its last step), sends KILL at once to every group that is still kept and reaps its leader. The TERM grace of a
// quit is then however long the shutdown takes between Quit and that call, which is short: a program that needs time to clean up should not count on it.
//
// Commands call this (command_actions.cc runs a `run` entry and a `run` step). The runner reports each run that started to the config service, which lists the programs
// in config-status.json (ConfigService::SetDeclaredProgramsOfKind and ReportProgramRun).
//
// Threads: ScriptRunner is used on the UI thread. Every look at the disk is on one blocking sequence of its own, and the watching of the processes on another, so a slow
// file check never delays another program's time limit, output or Cancel. Callbacks run on the sequence that called Run.
#ifndef CRESCENT_SCRIPT_RUNNER_H_
#define CRESCENT_SCRIPT_RUNNER_H_

#include <cstdint>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/sequence_checker.h"
#include "base/time/time.h"
#include "crescent/hook_process.h"
#include "crescent/secret_source.h"
#include <native/core/config/hooks.h>
#include <native/core/config/program_rules.h>

namespace crescent {

class ConfigService;
class ScriptRunnerImpl;

// The kinds are the core's (config::ScriptKind); the limits of each are config::LimitsFor.
using ScriptKind = config::ScriptKind;

struct ScriptRequest {
  ScriptKind kind = ScriptKind::kCommand;
  // The entry's id (CRESCENT_ID). For a provider it is also the key of its own queue: one query runs and one waits for each id.
  std::string id;
  // The file that declares the program, as a full path (commands.jsonc, live-folders.toml, layout.toml, or the local/ twin of one). A request without it does not run.
  base::FilePath declared_in;
  // The program and its arguments, already filled. argv[0] is scripts/<name>, ~/..., or a full path: a bare name is refused. At most config::kMaxTemplateArgs, each at
  // most config::kMaxTemplateArgBytes, none with a NUL.
  std::vector<std::string> argv;
  // How long it may run. Zero is the kind's own; any other value is kept between the kind's least and most (a command's `timeout`, a provider's `timeout_ms`).
  base::TimeDelta timeout;
  // The names of the secrets the entry asks for (config::ReadSecretNames). Their values go into this program's environment and nowhere else.
  std::vector<std::string> secrets;
};

struct ScriptResult {
  // How it ended. Not set when it was never started (skipped is then not empty).
  config::HookRun run;
  // What it printed: for a kind that keeps the head (provider, Live Folder, widget) its first bytes; else (command) its last bytes. And the end of stderr.
  std::string out;
  std::string errors;
  // A process was made for it.
  bool started = false;
  // It printed more than its kind keeps (a failure, whatever its exit): the run was ended and `out` is its first bytes.
  bool over_limit = false;
  // Cancel ended it.
  bool cancelled = false;
  // Why it did not run, in a sentence for the person; empty when it was started.
  std::string skipped;
  // It did not run because a secret it names is not set or cannot be read: what a person has to put right, where a failure is otherwise only counted.
  bool wants_secret = false;
  // The full path of the file it was (or would have been) run as, where a link goes. Empty when the request never got as far as finding it.
  std::string resolved;
  // That file's real path (every link followed) at the moment it was started: what the config service ties a last run to. Empty when none could be worked out.
  std::string real;

  // It was started, ended by itself within its limits and said so with exit code 0.
  bool ok() const { return started && !over_limit && !cancelled && !run.failed(); }
  // How a run that did not work is told: config::ProgramRunText.
  std::string FailureText(ScriptKind kind) const;
};

// What the runner tells the config service about a run that started (or could not be started): which entry it was, in the words an entry has, and how it ended.
struct ScriptReport {
  ScriptKind kind = ScriptKind::kCommand;
  std::string id;
  std::string file;      // the file that declared it, relative to the config folder: "commands.jsonc", "local/commands.jsonc"
  std::string program;   // argv[0] as it was asked
  std::string resolved;  // the full path that was run
  std::string real;      // its real path, links followed, when it was started
  config::HookRun run;
  bool over_limit = false;
};

struct ScriptRunnerOptions {
  // After TERM, KILL this much later. Tests shorten it, except the ones that check the five seconds.
  base::TimeDelta kill_grace = base::Seconds(5);
  // Tests only, all of them, and all run on the runner's own sequence (not the UI thread):
  // After a program's files have been checked and right before it is started: holds the start while the test does something.
  base::RepeatingClosure before_launch_for_testing;
  // Each poll (every 50 ms), for each program that runs, right before the end of its first process is read: holds the poll while the test lets a program end, quits, or
  // moves the clock.
  base::RepeatingClosure before_exit_read_for_testing;
  // Each poll, for a program whose first process has ended on its own and that no TERM or KILL has reached, right before the runner reaps it and lets its group go: holds the
  // runner while a quit comes in.
  base::RepeatingClosure before_reap_for_testing;
  // The runner's clock, for the time limit, the output limit's TERM and the KILL grace; the real one when null.
  base::RepeatingCallback<base::TimeTicks()> now_for_testing;
  // The runner sends TERM (kill false) or KILL (true) to the group of a run: told its number and `at`, the moment by the runner's own clock (the one TERM is counted from,
  // and the one the KILL time is judged by, so a test compares those and not its own wall clock). The TERM that Quit sends from the UI thread is reported when the runner's
  // sequence takes the quit over, with the moment it counts the grace from.
  base::RepeatingCallback<void(uint64_t run, bool kill, base::TimeTicks at)> signal_for_testing;
  // Every signal that really goes to a group, from whatever thread sends it (HookProcessGroups::SetSignalObserverForTesting): a Quit's TERM, a KillLeftovers' KILL and the
  // runner's own. Runs under the lock of that set of groups.
  base::RepeatingCallback<void(int pid, bool kill)> group_signal_for_testing;
};

// Whether a program may start, as far as the files say. It looks at the disk, so it blocks: never on the UI thread. Empty `skipped` when all is well, and `path` is then
// the file to run (where a link goes) and `real` the same file with every link followed, also a link to a folder (`path` of `scripts/note` keeps the folder link). The start
// runs `real` and nothing else, and ties the run to it: the runner's own sequence does no file work. The same check runs before every start; the browser asks it to say why
// an entry is greyed. It does not look at the switch.
struct ProgramCheck {
  std::string skipped;
  base::FilePath path;
  base::FilePath real;
};
ProgramCheck CheckProgram(const base::FilePath& config_folder, const base::FilePath& declared_in, const std::string& argv0);

// The home folder that `~/` means for every program and path of these files: HOME as the browser was started with it, which is what a program is given too. Empty when
// HOME is not set. The runner, the status and the browser's filling of an entry all ask here, so that what is checked is what is started. Safe on any thread.
std::string CommandHomeFolder();

// The name of the declaring file as an entry gives it: its path under the config folder ("local/commands.jsonc"), else its own name.
std::string DeclaringFileName(const base::FilePath& config_folder, const base::FilePath& declared_in);

class ScriptRunner {
 public:
  using ReportCallback = base::RepeatingCallback<void(const ScriptReport&)>;

  // The browser's one. Tests make their own.
  static ScriptRunner& Get();
  ScriptRunner();
  ScriptRunner(const ScriptRunner&) = delete;
  ScriptRunner& operator=(const ScriptRunner&) = delete;
  // As Quit: what still runs is told to stop, and is killed at its KILL time by the runner's own sequence, which outlives this object until then.
  ~ScriptRunner();

  // Runs programs from `service`'s config folder from now on and tells it each run that started. After a Quit this starts the runner again.
  void Attach(ConfigService* service, ScriptRunnerOptions options = ScriptRunnerOptions());
  void Detach(ConfigService* service);
  // The same for tests and for anything that is not the browser's service: programs run from `config_folder`; `report` is told each run that started, on the UI thread.
  // Whatever an earlier Start or Attach started is told to stop (as Quit does), and this ends the earlier owner's claim: a Detach for an earlier service does nothing.
  // Programs of an earlier start that still run keep their places in the limits until they are gone.
  void Start(const base::FilePath& config_folder, ReportCallback report, ScriptRunnerOptions options = ScriptRunnerOptions());

  // "Run my programs". Off until set; the browser sets it from Local State (crescent.programs.allowed) at the first window and on every change. UI thread.
  // When this returns, no program is being started on an older answer: SetAllowed(false) waits for a start that is in progress, and none begins after it.
  void SetAllowed(bool allowed);
  bool allowed() const { return allowed_; }
  // Where the values of an entry's secrets come from. Until it is set, and on Windows, a request that names one is refused. Kept over Quit and Start. UI thread.
  void SetSecretSource(SecretSource source);
  // Why no program can start now, whatever it is (config::ProgramStartRefusal: the switch, or a system programs do not run on); empty when they can. UI thread.
  std::string StartRefusal() const;

  // The very end of a browser's shutdown (ConfigService::StopBrowserService): as Quit, and then KILL goes at once to the group of every program whose first process has
  // not been reaped (the ones that ignored TERM, and the ones that ended at TERM and left something behind), in every set of groups first, and then each of those leaders is
  // reaped, trying again every millisecond until all are or two seconds in all have gone, with no lock held while it waits. The runner's own timer cannot be counted on for
  // this, because a shutting browser runs no delayed task. The programs have had no more grace than the shutdown took since their TERM. UI thread.
  void KillLeftovers();

  // Tests only: how many places the runner holds, told on this sequence once the runner's own sequence has looked: the runs that wait, the ones whose files are being
  // looked at, and the ones whose process group is not gone yet (a group that is kept to its KILL time holds its place until then, also after a Quit and a Start; a
  // stopped provider's group that has nothing running any more gives its place in the limits back, and is counted here until its leader is reaped). A smoke
  // begins each test when this is 0, so that what an earlier test left cannot change a limit. 0 for a runner that was never started.
  void PlacesHeldForTesting(base::OnceCallback<void(size_t)> answer);
  // Tests only: whether this runner still owns a process group (a leader that is not reaped and not forgotten), in the current set of groups or in an earlier one.
  bool OwnsGroupsForTesting() const;

  // Asks for `request` to run. Returns its number (for Cancel). `done` is called once, later, on this sequence, with how it went: a refusal and a run that was never
  // started come as a result whose `skipped` says why. It is not called for a run that is still going when the browser quits (Quit). `done` may be null.
  uint64_t Run(ScriptRequest request, base::OnceCallback<void(ScriptResult)> done);
  // A run that waits is dropped (its callback gets skipped = "cancelled"); one that runs gets TERM, then KILL, and ends with `cancelled` set.
  void Cancel(uint64_t run);
  // The same for a run that has no process yet; one that has goes on.
  void CancelUnlessStarted(uint64_t run);
  // The browser quits (or the service goes): TERM to every program that runs, now and on this thread; the ones that wait are dropped; nothing starts from now on, until
  // Start or Attach. Waits for nothing. No callback is called for what was cut short. A program that ignores TERM is killed five seconds later by the runner's own
  // sequence, which stays alive until every group is gone (if the whole browser has exited by then, it cannot be).
  void Quit();

 private:
  void Finished(ScriptReport report, base::OnceCallback<void(ScriptResult)> done, ScriptResult result);
  void Refuse(base::OnceCallback<void(ScriptResult)> done, std::string why);

  scoped_refptr<ScriptRunnerImpl> impl_;     // made at the first Start; it outlives Quit while old groups are still going
  scoped_refptr<HookProcessGroups> groups_;  // of the processes started since the last Start; null after a Quit
  std::vector<scoped_refptr<HookProcessGroups>> retired_;  // those of earlier starts, until none of their leaders is left (KillLeftovers kills what remains)
  base::FilePath config_folder_;
  SecretSource secret_source_;
  raw_ptr<ConfigService> service_ = nullptr;
  ReportCallback report_;
  uint64_t last_run_ = 0;
  bool allowed_ = false;
  bool started_ = false;   // Start was called, and Quit has not been since
  bool quitting_ = false;  // Quit was called, and Start has not been since
  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<ScriptRunner> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_SCRIPT_RUNNER_H_
