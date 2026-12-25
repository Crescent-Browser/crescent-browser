// Copyright 2026 Crescent Authors. MIT License.
// The program runner on a real file system with real processes (v0.2 step 3, PR 3.2; crescent/script_runner.h): what is skipped and why (the switch, a program or a file
// that others can change, the folders above them, a bare name, a path with .., a file that is not a program, too many or too long arguments), what a program is given
// (arguments as their own bytes, folder, environment, input, process group, no shell), how much of its output is kept (the head for providers, Live Folders and
// widgets, the end for commands) and the failure when it prints more, the time limit (TERM, then KILL five seconds later, for a script that traps TERM), Cancel, Quit
// (also through HookEvents, where the hooks stop), the limits of each kind (four commands at once and the 17th waiting refused, one provider at a time and a new query
// replacing the one waiting, one Live Folder, two widgets), and config-status.json's `programs`. Every program is a script this program writes into its own temporary
// config folder; the person's folders are never looked at, and every script is checked with `/bin/sh -n` as it is written, so that none fails to parse.
//
// Since round 2 of PR 3.2 it also checks: the switch turned off while a run's files are checked (nothing starts), the KILL that reaches a group whose first process ended
// at TERM, a Quit (and a destroyed runner) that kills what ignores TERM and keeps its places in the limits, a run that ended because of its limit and not its time, a
// program that cannot be started giving its place back, a provider that waits behind its own kind not holding up another, the queue of Live Folder runs, and a last run
// that is shown only on the entry that names the same program.
//
// Rounds 3 and 4: the tests wait for events and not for the time to go by. Where a limit or a KILL time is judged, the runner's clock is the test's (Clock: it moves when the
// test moves it); the moments of TERM and KILL are the runner's own, told by a hook; a leader is looked at with waitid and WNOWAIT (a zombie answers kill(pid, 0)); every
// test begins on a runner that holds no place, and is not run, and counts as failed, when that is not so. New: a quit that comes while the runner is held before it reads
// an end, and one that comes between its look at the TERM note and its reap; KillLeftovers, also when the runner has kept the end of a leader; an end that cannot be read
// (the test reaps the leader itself); a folder link pointed elsewhere; the clock moved while an end is being read.
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/run_loop.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/synchronization/lock.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool/thread_pool_instance.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/threading/platform_thread.h"
#include "base/time/time.h"
#include "base/values.h"
#include "build/build_config.h"
#include "crescent/config_service.h"
#include "crescent/hook_events.h"
#include "crescent/hook_process.h"
#include "crescent/program_files.h"
#include "crescent/script_runner.h"
#include "crescent/secret_source.h"
#include <native/core/config/program_rules.h>
#include <native/core/config/secrets.h>
#include <native/core/config/templates.h>

#if BUILDFLAG(IS_POSIX)
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

using crescent::ConfigService;
using crescent::ConfigServiceOptions;
using crescent::ScriptKind;
using crescent::ScriptRequest;
using crescent::ScriptResult;
using crescent::ScriptRunner;
using crescent::ScriptRunnerOptions;
namespace config = crescent::config;

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

#if BUILDFLAG(IS_POSIX)

void CheckEq(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\""); }

void Settle(base::TimeDelta how_long) {
  base::RunLoop loop;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), how_long);
  loop.Run();
}
template <typename Condition>
bool WaitUntil(Condition condition, base::TimeDelta timeout = base::Seconds(30)) {
  const base::TimeTicks deadline = base::TimeTicks::Now() + timeout;
  while (!condition()) {
    if (base::TimeTicks::Now() > deadline) return false;
    Settle(base::Milliseconds(20));
  }
  return true;
}

// How many places the runner holds right now (ScriptRunner::PlacesHeldForTesting), asked of its own sequence: the runs that wait, are being looked at, or whose group is not
// gone. A number nobody reaches when it does not answer.
size_t PlacesHeld() {
  auto answer = std::make_shared<std::optional<size_t>>();
  ScriptRunner::Get().PlacesHeldForTesting(base::BindLambdaForTesting([answer](size_t held) { *answer = held; }));
  WaitUntil([&] { return answer->has_value(); }, base::Seconds(10));
  return answer->value_or(1000000);
}

std::string Read(const base::FilePath& path) {
  std::string text;
  base::ReadFileToString(path, &text);
  return text;
}
std::vector<std::string> Lines(const base::FilePath& path) {
  return base::SplitString(Read(path), "\n", base::KEEP_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
}
std::string Joined(const std::vector<std::string>& parts) { return base::JoinString(parts, ","); }

// What a script does for as long as a test needs it to stay (about a minute at most, and then it is gone on its own, so that nothing a test fails to kill is left for good):
// the shell's own wait is no use where a TERM trap has to run, so it is a loop of short sleeps.
std::string Spin() { return "n=0\nwhile [ $n -lt 300 ]; do sleep 0.2; n=$((n+1)); done"; }

// What a script does when it is told to stop: `trap "<commands>" TERM`. The commands hold single quotes (around paths) and no double quote or `$`.
std::string OnTerm(const std::string& commands) { return "trap \"" + commands + "\" TERM\n"; }

// Whether /bin/sh can parse the script (`sh -n`), so that a test cannot pass or fail because of a mistake in the text it wrote.
bool ParsesAsShell(const base::FilePath& script) {
  const std::string command = "/bin/sh -n '" + script.value() + "' > /dev/null 2>&1";
  return system(command.c_str()) == 0;
}

int PidIn(const base::FilePath& pid_file) {
  int pid = 0;
  return base::StringToInt(base::TrimWhitespaceASCII(Read(pid_file), base::TRIM_ALL), &pid) && pid > 0 ? pid : 0;
}

// Every process number a script appended to a file (one in each line).
std::vector<int> PidsIn(const base::FilePath& pid_file) {
  std::vector<int> pids;
  for (const std::string& line : base::SplitString(Read(pid_file), "\n", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    int pid = 0;
    if (base::StringToInt(line, &pid) && pid > 0) pids.push_back(pid);
  }
  return pids;
}

// For a process that is not our child: one a program started and that was left to the system when its parent ended. The system reaps it, and then kill(pid, 0) fails.
// NOT for a leader (the first process of a run, our own child): kill(pid, 0) succeeds on an ended leader that nobody has reaped yet (a zombie, on Darwin as on Linux).
bool Alive(const base::FilePath& pid_file) {
  const int pid = PidIn(pid_file);
  return pid > 0 && kill(pid, 0) == 0;
}

// Where a leader is. waitid with WNOWAIT looks without reaping, so the runner's own reaping is not disturbed. Only ECHILD means that it has been reaped: any other error is a
// failure of the check itself (and says nothing about the leader).
enum class Leader { kRunning, kZombie, kReaped, kUnknown };
Leader LeaderOf(int pid) {
  siginfo_t info = {};
  int result = 0;
  do {
    result = waitid(P_PID, static_cast<id_t>(pid), &info, WEXITED | WNOHANG | WNOWAIT);
  } while (result != 0 && errno == EINTR);
  if (result != 0) {
    const int error = errno;
    if (error == ECHILD) return Leader::kReaped;
    Check(false, "waitid on process " + base::NumberToString(pid) + " failed: " + std::string(strerror(error)));
    return Leader::kUnknown;
  }
  return info.si_pid == 0 ? Leader::kRunning : Leader::kZombie;
}
bool LeaderRuns(const base::FilePath& pid_file) { return PidIn(pid_file) > 0 && LeaderOf(PidIn(pid_file)) == Leader::kRunning; }
bool LeaderEnded(const base::FilePath& pid_file) { return PidIn(pid_file) > 0 && LeaderOf(PidIn(pid_file)) != Leader::kRunning; }
bool LeaderIsZombie(const base::FilePath& pid_file) { return PidIn(pid_file) > 0 && LeaderOf(PidIn(pid_file)) == Leader::kZombie; }
bool LeaderReaped(const base::FilePath& pid_file) { return PidIn(pid_file) > 0 && LeaderOf(PidIn(pid_file)) == Leader::kReaped; }

// What the runner says it sent (ScriptRunnerOptions::signal_for_testing) and when, by its own clock (the moment it counts the KILL time from, and the one it judges it by):
// tests wait on these, and not on the time that goes by, and compare them with one another and not with their own wall clock. The group counts are the signals that really
// went to a group (group_signal_for_testing), whoever sent them: a Quit's TERM and a KillLeftovers' KILL as well.
struct Signals {
  base::Lock lock;
  std::vector<base::TimeTicks> terms;
  std::vector<base::TimeTicks> kills;
  size_t group_terms = 0;
  size_t group_kills = 0;
  void Note(bool kill, base::TimeTicks at) {
    base::AutoLock hold(lock);
    (kill ? kills : terms).push_back(at);
  }
  void NoteGroup(bool kill) {
    base::AutoLock hold(lock);
    ++(kill ? group_kills : group_terms);
  }
  size_t GroupSignals() {
    base::AutoLock hold(lock);
    return group_terms + group_kills;
  }
  size_t GroupTerms() {
    base::AutoLock hold(lock);
    return group_terms;
  }
  size_t GroupKills() {
    base::AutoLock hold(lock);
    return group_kills;
  }
  size_t Terms() {
    base::AutoLock hold(lock);
    return terms.size();
  }
  size_t Kills() {
    base::AutoLock hold(lock);
    return kills.size();
  }
  base::TimeTicks FirstTerm() {
    base::AutoLock hold(lock);
    return terms.empty() ? base::TimeTicks() : terms.front();
  }
  base::TimeTicks FirstKill() {
    base::AutoLock hold(lock);
    return kills.empty() ? base::TimeTicks() : kills.front();
  }
};
using SignalsPtr = std::shared_ptr<Signals>;

// The runner's clock (ScriptRunnerOptions::now_for_testing) in a test that judges a time limit or a KILL time: it moves only when the test moves it, so what the runner decides
// on time does not depend on how fast this machine is, and a test waits for events and not for the time to go by. Real time still passes for the processes and for the
// runner's polls, which look at this clock every 50 ms.
struct Clock {
  const base::TimeTicks start = base::TimeTicks::Now();
  std::atomic<int64_t> moved_us{0};
  base::TimeTicks Now() const { return start + base::Microseconds(moved_us.load()); }
  void Advance(base::TimeDelta by) { moved_us.fetch_add(by.InMicroseconds()); }
};
using ClockPtr = std::shared_ptr<Clock>;

// Holds the runner's sequence right before it reads the end of a program, once, until the test lets it go.
struct Gate {
  std::atomic<bool> armed{false};
  std::atomic<bool> held{false};
  std::atomic<bool> release{false};
};
using GatePtr = std::shared_ptr<Gate>;

// What Run told, once it did.
struct Outcome {
  bool done = false;
  ScriptResult result;
};
using OutcomePtr = std::shared_ptr<Outcome>;

constexpr char kCommandsFile[] = "commands.jsonc";

// One config folder with a scripts folder, the file that declares programs, and a folder for what the programs leave.
struct World {
  base::ScopedTempDir dir;
  std::vector<crescent::ScriptReport> reports;
  bool clean_ = false;  // read through clean()

  World() {
    // Each test begins on a runner that holds no place: the runner is one for the whole browser, and a group that an earlier test told to stop is kept to its KILL time, still
    // counted in the limits. Four commands of this test would find only three places, and the twentieth would be refused. The wait is bounded, and a place that does not
    // come free is a failure of its own, and the test is not run (clean() is false): its numbers would mean nothing.
    clean_ = WaitUntil([] { return PlacesHeld() == 0; }, base::Seconds(30));
    Check(clean_, "no place of an earlier test is held when this one begins: the test is skipped, and counted as failed");
    Check(dir.CreateUniqueTempDir(), "a temporary folder");
    for (const base::FilePath& folder : {Config(), Scripts(), Out(), Local(), Data()}) {
      base::CreateDirectory(folder);
      base::SetPosixFilePermissions(folder, 0755);
    }
    Put(Declared(), "{}\n", 0644);
    Put(LocalDeclared(), "{}\n", 0644);
  }
  ~World() {
    ScriptRunner::Get().Quit();
    // Whatever the service wrote last finishes before the folder goes.
    base::ThreadPoolInstance::Get()->FlushForTesting();
  }
  // False when the runner still held a place at the start: the test must return at once.
  bool clean() const { return clean_; }
  base::FilePath Config() const { return dir.GetPath().AppendASCII("config"); }
  base::FilePath Scripts() const { return Config().AppendASCII("scripts"); }
  base::FilePath Local() const { return Config().AppendASCII("local"); }
  base::FilePath Out() const { return dir.GetPath().AppendASCII("out"); }
  base::FilePath Data() const { return dir.GetPath().AppendASCII("data"); }
  base::FilePath StatusFile() const { return Data().AppendASCII("config-status.json"); }
  base::FilePath Declared() const { return Config().AppendASCII(kCommandsFile); }
  base::FilePath LocalDeclared() const { return Local().AppendASCII(kCommandsFile); }
  std::string out(const std::string& name) const { return Out().AppendASCII(name).value(); }

  // `shell`: the text is a shell script, and is parsed with `sh -n` as soon as it is written.
  base::FilePath Put(const base::FilePath& path, const std::string& text, int mode = 0755, bool shell = false) {
    Check(base::WriteFile(path, text) && base::SetPosixFilePermissions(path, mode), "writing " + path.BaseName().value());
    if (shell) Check(ParsesAsShell(path), "the script " + path.BaseName().value() + " parses (sh -n)");
    return path;
  }
  // A program in scripts/, executable unless another mode is given.
  base::FilePath Script(const std::string& name, const std::string& body, int mode = 0755) {
    return Put(Scripts().AppendASCII(name), "#!/bin/sh\n" + body + "\n", mode, /*shell=*/true);
  }
  // One that marks that it started (out/started.<its first argument>), counts how many run at once into out/counts, and waits for out/release.
  void Blocker(const std::string& name) {
    base::CreateDirectory(Out().AppendASCII("running"));
    Script(name, "mkdir '" + out("running") + "'/$$\nls '" + out("running") + "' | wc -l >> '" + out("counts") + "'\ntouch '" + out("started.") + "'$1\nwhile [ ! -e '" +
                     out("release") + "' ]; do sleep 0.05; done\nsleep 0.15\nrmdir '" + out("running") + "'/$$");
  }
  void Release() { Put(Out().AppendASCII("release"), "", 0644); }
  // One that marks that it started (out/started.<first argument>) and waits for out/release.<first argument>, so that a test lets one program go and not the others.
  void Hold(const std::string& name) {
    Script(name, "touch '" + out("started.") + "'$1\nwhile [ ! -e '" + out("release.") + "'$1 ]; do sleep 0.05; done");
  }
  void ReleaseOne(const std::string& which) { Put(Out().AppendASCII("release." + which), "", 0644); }
  size_t Started() const {
    size_t count = 0;
    base::FileEnumerator files(Out(), /*recursive=*/false, base::FileEnumerator::FILES);
    for (base::FilePath file = files.Next(); !file.empty(); file = files.Next()) count += file.BaseName().value().starts_with("started.") ? 1 : 0;
    return count;
  }
  bool Has(const std::string& name) const { return base::PathExists(Out().AppendASCII(name)); }

  static ScriptRunnerOptions Quick() {
    ScriptRunnerOptions options;
    options.kill_grace = base::Milliseconds(400);
    return options;
  }
  // A grace of its own, and the moments TERM and KILL go out told to `signals`: the tests that look at them wait for those, with a grace long enough that nothing
  // depends on how fast the test is.
  // With a clock, the runner's time is the clock's (see Clock).
  static ScriptRunnerOptions Graced(base::TimeDelta grace, const SignalsPtr& signals, const ClockPtr& clock = nullptr) {
    ScriptRunnerOptions options;
    options.kill_grace = grace;
    if (clock) options.now_for_testing = base::BindLambdaForTesting([clock] { return clock->Now(); });
    options.signal_for_testing = base::BindLambdaForTesting([signals](uint64_t, bool kill, base::TimeTicks at) { signals->Note(kill, at); });
    options.group_signal_for_testing = base::BindLambdaForTesting([signals](int, bool kill) { signals->NoteGroup(kill); });
    return options;
  }
  static base::RepeatingClosure Holding(const GatePtr& gate) {
    return base::BindLambdaForTesting([gate] {
      if (!gate->armed.exchange(false)) return;
      gate->held.store(true);
      while (!gate->release.load()) base::PlatformThread::Sleep(base::Milliseconds(5));
    });
  }
  // Holds the runner's sequence right before it reads the end of a program (once, when the gate is armed).
  static void HoldPolls(ScriptRunnerOptions* options, const GatePtr& gate) { options->before_exit_read_for_testing = Holding(gate); }
  // Holds it right before it reaps a leader that ended on its own and was not told to stop.
  static void HoldReaps(ScriptRunnerOptions* options, const GatePtr& gate) { options->before_reap_for_testing = Holding(gate); }
  void Start(ScriptRunnerOptions options = Quick()) {
    ScriptRunner::Get().Start(Config(), base::BindLambdaForTesting([this](const crescent::ScriptReport& report) { reports.push_back(report); }), options);
    ScriptRunner::Get().SetAllowed(true);
  }

  ScriptRequest Request(ScriptKind kind, const std::string& id, const std::string& program, std::vector<std::string> args = {}) const {
    ScriptRequest request;
    request.kind = kind;
    request.id = id;
    request.declared_in = Declared();
    request.argv.push_back(program);
    for (std::string& argument : args) request.argv.push_back(std::move(argument));
    return request;
  }
  ScriptRequest Command(const std::string& script, std::vector<std::string> args = {}) const {
    return Request(ScriptKind::kCommand, "user." + script, "scripts/" + script, std::move(args));
  }
  OutcomePtr Run(ScriptRequest request, uint64_t* number = nullptr) {
    auto outcome = std::make_shared<Outcome>();
    const uint64_t run = ScriptRunner::Get().Run(std::move(request), base::BindLambdaForTesting([outcome](ScriptResult result) {
                                                   outcome->result = std::move(result);
                                                   outcome->done = true;
                                                 }));
    if (number) *number = run;
    return outcome;
  }
  // Runs one request and waits for its answer.
  ScriptResult RunAndWait(ScriptRequest request, base::TimeDelta timeout = base::Seconds(30)) {
    const OutcomePtr outcome = Run(std::move(request));
    Check(WaitUntil([&] { return outcome->done; }, timeout), "an answer comes");
    return outcome->result;
  }
};

// config-status.json as the service wrote it, and the item of one program in its `programs`.
std::optional<base::DictValue> StatusOf(const World& w) { return base::JSONReader::ReadDict(Read(w.StatusFile()), base::JSON_PARSE_RFC); }

const base::DictValue* Program(const base::DictValue& status, const std::string& id) {
  const base::ListValue* programs = status.FindList("programs");
  if (!programs) return nullptr;
  for (const base::Value& item : *programs) {
    if (item.is_dict() && item.GetDict().FindString("id") && *item.GetDict().FindString("id") == id) return &item.GetDict();
  }
  return nullptr;
}

// ---- Skipped, and why ----

void TheSwitch() {
  World w;
  if (!w.clean()) return;
  w.Script("hello", "echo hi > '" + w.out("ran") + "'");
  w.Start();
  ScriptRunner::Get().SetAllowed(false);
  Check(!ScriptRunner::Get().allowed(), "off until it is turned on");
  ScriptResult result = w.RunAndWait(w.Command("hello"));
  CheckEq(result.skipped, "Turn on Run my programs in Settings > Advanced", "while it is off, the result says so");
  Check(!result.started && !result.ok(), "nothing started");
  Settle(base::Milliseconds(500));
  Check(!w.Has("ran") && w.reports.empty(), "and the program did not run, and no run is reported");

  ScriptRunner::Get().SetAllowed(true);
  result = w.RunAndWait(w.Command("hello"));
  Check(result.ok() && result.skipped.empty(), "turned on, it runs");
  CheckEq(Joined(Lines(base::FilePath(w.out("ran")))), "hi", "and ran");
  Check(w.reports.size() == 1 && w.reports[0].id == "user.hello" && w.reports[0].kind == ScriptKind::kCommand && !w.reports[0].run.failed(), "and is reported once");

  // A run that waits for its turn is looked at again when its turn comes.
  World waiting;
  if (!waiting.clean()) return;
  waiting.Blocker("hold");
  waiting.Script("late", "echo late > '" + waiting.out("late") + "'");
  waiting.Start();
  for (int i = 0; i < 4; ++i) waiting.Run(waiting.Command("hold", {base::NumberToString(i)}));
  Check(WaitUntil([&] { return waiting.Started() == 4; }), "four run");
  const OutcomePtr fifth = waiting.Run(waiting.Command("late"));
  Settle(base::Milliseconds(500));
  Check(!fifth->done, "the fifth waits");
  ScriptRunner::Get().SetAllowed(false);
  waiting.Release();
  Check(WaitUntil([&] { return fifth->done; }), "it is answered when its turn comes");
  CheckEq(fifth->result.skipped, "Turn on Run my programs in Settings > Advanced", "and the switch, turned off meanwhile, stops it");
  Settle(base::Milliseconds(500));
  Check(!waiting.Has("late"), "it never ran");
  ScriptRunner::Get().SetAllowed(true);
}

// The switch is turned off after a run's files were looked at and before its process is made (the files of a run can take a while to look at): nothing starts.
void TheSwitchTurnedOffWhileTheFilesAreChecked() {
  World w;
  if (!w.clean()) return;
  w.Script("hello", "echo hi > '" + w.out("ran") + "'");
  auto held = std::make_shared<std::atomic<bool>>(false);
  auto go = std::make_shared<std::atomic<bool>>(false);
  ScriptRunnerOptions options = World::Quick();
  // Run on the runner's sequence right before the start, after the answer of the file check: it holds the start until the test lets it go.
  options.before_launch_for_testing = base::BindLambdaForTesting([held, go] {
    held->store(true);
    while (!go->load()) base::PlatformThread::Sleep(base::Milliseconds(5));
  });
  w.Start(options);
  const OutcomePtr outcome = w.Run(w.Command("hello"));
  Check(WaitUntil([&] { return held->load(); }), "the files have been looked at and the start is about to be made");
  Check(!outcome->done && !w.Has("ran"), "nothing has started yet");
  ScriptRunner::Get().SetAllowed(false);  // a person turns it off now
  go->store(true);
  Check(WaitUntil([&] { return outcome->done; }), "the run is answered");
  CheckEq(outcome->result.skipped, "Turn on Run my programs in Settings > Advanced", "with the switch's sentence, though the switch was on when the files were looked at");
  Check(!outcome->result.started && !outcome->result.ok(), "and no process was made");
  Settle(base::Milliseconds(500));
  Check(!w.Has("ran") && w.reports.empty(), "the program did not run, and no run is reported");
  ScriptRunner::Get().SetAllowed(true);
  const ScriptResult again = w.RunAndWait(w.Command("hello"));
  Check(again.ok() && w.Has("ran"), "turned on again, the same runner runs it");
}

void NotStartedRunner() {
  ScriptRunner idle;
  Check(!idle.allowed(), "a runner is off until it is told to run programs, whatever it is started with");
  idle.SetAllowed(true);
  auto outcome = std::make_shared<Outcome>();
  ScriptRequest request;
  request.argv = {"/bin/sh"};
  idle.Run(request, base::BindLambdaForTesting([outcome](ScriptResult result) {
             outcome->result = std::move(result);
             outcome->done = true;
           }));
  Check(WaitUntil([&] { return outcome->done; }), "a runner that was never started still answers");
  CheckEq(outcome->result.skipped, "programs cannot run here", "and says so");
}

void WhatIsSkipped() {
  World w;
  if (!w.clean()) return;
  w.Start();
  w.Script("loose", "echo ran > '" + w.out("ran") + "'", 0775);
  ScriptResult result = w.RunAndWait(w.Command("loose"));
  CheckEq(result.skipped, "others can write to it (chmod go-w)", "a program that group and others can write is skipped");
  w.Script("everyone", "echo ran > '" + w.out("ran") + "'", 0757);
  CheckEq(w.RunAndWait(w.Command("everyone")).skipped, "others can write to it (chmod go-w)", "so is one that others can write");
  w.Script("plain", "echo ran > '" + w.out("ran") + "'", 0644);
  CheckEq(w.RunAndWait(w.Command("plain")).skipped, "it is not executable (chmod +x)", "one that is not executable");
  w.Put(w.Scripts().AppendASCII("noshebang"), "echo ran > '" + w.out("ran") + "'\n", 0755, /*shell=*/true);
  CheckEq(w.RunAndWait(w.Command("noshebang")).skipped, "it does not start with #! and is not a program", "a file with no #! is never handed to a shell");
  w.Script(".hidden", "echo ran > '" + w.out("ran") + "'");
  CheckEq(w.RunAndWait(w.Command(".hidden")).skipped, "its name starts with a dot", "a dot file in scripts/");
  w.Script("old.bak", "echo ran > '" + w.out("ran") + "'");
  CheckEq(w.RunAndWait(w.Command("old.bak")).skipped, "its name ends in .bak", "an editor's backup");
  CheckEq(w.RunAndWait(w.Command("missing")).skipped, "it cannot be looked at", "a program that is not there");
  base::CreateDirectory(w.Scripts().AppendASCII("a-folder"));
  CheckEq(w.RunAndWait(w.Command("a-folder")).skipped, "it is a folder", "a folder");
  Settle(base::Milliseconds(500));
  Check(!w.Has("ran") && w.reports.empty(), "none of them ran, and none is reported");

  // The folders above it count.
  w.Script("fine", "echo ran > '" + w.out("ran") + "'");
  Check(w.RunAndWait(w.Command("fine")).ok(), "a program in scripts/ that nobody else can change runs");
  base::DeleteFile(w.Out().AppendASCII("ran"));
  base::SetPosixFilePermissions(w.Scripts(), 0777);
  result = w.RunAndWait(w.Command("fine"));
  Check(!result.started && result.skipped.find("scripts") != std::string::npos, "a scripts folder that others can write: " + result.skipped);
  base::SetPosixFilePermissions(w.Scripts(), 0755);
  base::SetPosixFilePermissions(w.Config(), 0775);
  result = w.RunAndWait(w.Command("fine"));
  Check(!result.started && !result.skipped.empty(), "so does the config folder above it: " + result.skipped);
  base::SetPosixFilePermissions(w.Config(), 0755);
  Settle(base::Milliseconds(500));
  Check(!w.Has("ran"), "and neither ran");
  Check(w.RunAndWait(w.Command("fine")).ok(), "put right, it runs again: every start looks at the files again");

  // A link is run as the file it points to, which is the one that was looked at.
  const base::FilePath real = w.Put(w.dir.GetPath().AppendASCII("real-program"), "#!/bin/sh\necho linked > '" + w.out("linked") + "'\n", 0755, /*shell=*/true);
  Check(base::CreateSymbolicLink(real, w.Scripts().AppendASCII("link")), "a link in scripts/");
  Check(w.RunAndWait(w.Command("link")).ok() && w.Has("linked"), "a link to a program of the person's runs");
  base::SetPosixFilePermissions(real, 0775);
  CheckEq(w.RunAndWait(w.Command("link")).skipped, "others can write to it (chmod go-w)", "and is skipped when what it points to is writable by others");
  base::SetPosixFilePermissions(real, 0755);
}

void TheDeclaringFile() {
  World w;
  if (!w.clean()) return;
  w.Script("hello", "echo hi > '" + w.out("ran") + "'");
  w.Start();
  Check(w.RunAndWait(w.Command("hello")).ok(), "a program declared in a file that only the person can change runs");
  base::DeleteFile(w.Out().AppendASCII("ran"));
  base::SetPosixFilePermissions(w.Declared(), 0664);
  ScriptResult result = w.RunAndWait(w.Command("hello"));
  CheckEq(result.skipped, "commands.jsonc can be changed by other users of this computer, so its programs do not run", "a group-writable declaring file runs nothing");
  Check(!result.started, "and nothing was started");
  base::SetPosixFilePermissions(w.Declared(), 0646);
  Check(!w.RunAndWait(w.Command("hello")).started, "nor does one that others can write");
  base::SetPosixFilePermissions(w.Declared(), 0644);

  // The local/ twin is named with its folder.
  ScriptRequest local = w.Command("hello");
  local.declared_in = w.LocalDeclared();
  Check(w.RunAndWait(local).ok(), "the local/ twin of the file works the same");
  base::SetPosixFilePermissions(w.LocalDeclared(), 0666);
  CheckEq(w.RunAndWait(local).skipped, "local/commands.jsonc can be changed by other users of this computer, so its programs do not run", "and is named with its folder");
  base::SetPosixFilePermissions(w.LocalDeclared(), 0644);

  // The folder above the file counts.
  base::SetPosixFilePermissions(w.Config(), 0777);
  result = w.RunAndWait(w.Command("hello"));
  Check(!result.started && !result.skipped.empty(), "a config folder that others can write runs nothing: " + result.skipped);
  base::SetPosixFilePermissions(w.Config(), 0755);
  base::SetPosixFilePermissions(w.Local(), 0777);
  CheckEq(w.RunAndWait(local).skipped, "local/commands.jsonc can be changed by other users of this computer, so its programs do not run", "nor does a local/ folder that they can write");
  base::SetPosixFilePermissions(w.Local(), 0755);

  // A declaring file that is a link (a dotfile manager's) is looked at where it goes.
  const base::FilePath target = w.Put(w.dir.GetPath().AppendASCII("dotfiles-commands.jsonc"), "{}\n", 0644);
  base::DeleteFile(w.Declared());
  Check(base::CreateSymbolicLink(target, w.Declared()), "a linked commands.jsonc");
  Check(w.RunAndWait(w.Command("hello")).ok(), "a link to a file only the person can change works");
  base::SetPosixFilePermissions(target, 0666);
  Check(!w.RunAndWait(w.Command("hello")).started, "and not when its target can be changed by others");
  base::SetPosixFilePermissions(target, 0644);

  ScriptRequest unknown = w.Command("hello");
  unknown.declared_in = base::FilePath();
  CheckEq(w.RunAndWait(unknown).skipped, "the file that declares this program is not known", "a request that names no file does not run");
  ScriptRequest gone = w.Command("hello");
  gone.declared_in = w.Config().AppendASCII("not-there.jsonc");
  Check(!w.RunAndWait(gone).started, "nor does one whose file is not there");
}

void WhatIsNamed() {
  World w;
  if (!w.clean()) return;
  w.Script("hello", "echo hi > '" + w.out("ran") + "'");
  w.Start();
  CheckEq(w.RunAndWait(w.Request(ScriptKind::kCommand, "user.bare", "sh")).skipped, "write the full path, or name it in local/paths.toml", "a bare name is refused");
  CheckEq(w.RunAndWait(w.Request(ScriptKind::kCommand, "user.bare", "hello")).skipped, "write the full path, or name it in local/paths.toml", "even when a program of that name is in scripts/");
  Check(!w.RunAndWait(w.Request(ScriptKind::kCommand, "user.nested", "scripts/a/b")).started, "scripts/ takes one name");
  CheckEq(w.RunAndWait(w.Request(ScriptKind::kCommand, "user.dots", w.Config().value() + "/scripts/../scripts/hello")).skipped, "the program's path may not hold ..", "no ..");
  const ScriptResult unknown = w.RunAndWait(w.Request(ScriptKind::kCommand, "user.place", "{path:tools}/run"));
  Check(!unknown.started && unknown.skipped.find("tools") != std::string::npos, "a place this computer does not have: " + unknown.skipped);
  Check(!w.RunAndWait(w.Request(ScriptKind::kCommand, "user.none", "")).started, "an empty name");
  Check(!w.Has("ran"), "none ran");
  Check(w.RunAndWait(w.Request(ScriptKind::kCommand, "user.full", w.Scripts().AppendASCII("hello").value())).ok() && w.Has("ran"), "the full path of a program works");

  // The arguments.
  std::vector<std::string> many(33, "x");
  CheckEq(w.RunAndWait(w.Request(ScriptKind::kCommand, "user.many", "scripts/hello", many)).skipped, "it has more than 32 arguments", "more than 32 arguments");
  CheckEq(w.RunAndWait(w.Request(ScriptKind::kCommand, "user.long", "scripts/hello", {std::string(4097, 'x')})).skipped, "an argument is longer than 4096 bytes", "a long argument");
  CheckEq(w.RunAndWait(w.Request(ScriptKind::kCommand, "user.nul", "scripts/hello", {std::string("a\0b", 3)})).skipped, "an argument holds a NUL byte", "a NUL byte");
  Check(w.RunAndWait(w.Request(ScriptKind::kCommand, "user.edge", "scripts/hello", std::vector<std::string>(31, std::string(4096, 'x')))).ok(), "32 arguments of 4,096 bytes are the most");
}

// ---- What a program is given ----

void WhatAProgramIsGiven() {
  World w;
  if (!w.clean()) return;
  const std::string pwned = w.out("pwned");
  w.Script("show",
           "/usr/bin/env > '" + w.out("env") + "'\npwd -P > '" + w.out("pwd") + "'\nif read x; then echo input; else echo no-input; fi > '" + w.out("stdin") +
               "'\nps -o pgid= $$ > '" + w.out("pgid") + "'\necho $$ > '" + w.out("pid") + "'\nprintf '[%s]\\n' \"$@\" > '" + w.out("args") +
               "'\necho out-line\necho err-line >&2");
  w.Start();
  setenv("LANG", "en_US.UTF-8", 1);
  setenv("CRESCENT_SMOKE_SECRET", "not-for-programs", 1);
  setenv("CRESCENT_EVENT", "stale", 1);
  const std::vector<std::string> args = {"--flag", "two words", "$(touch " + pwned + ")", "`touch " + pwned + "`", "; touch " + pwned, "-n", "line\nbreak", "", "\xff\xfe"};
  const ScriptResult result = w.RunAndWait(w.Request(ScriptKind::kLiveFolder, "user.feed", "scripts/show", args));
  unsetenv("CRESCENT_SMOKE_SECRET");
  unsetenv("CRESCENT_EVENT");
  Check(result.ok(), "it ran");
  CheckEq(result.out, "out-line\n", "stdout is captured");
  CheckEq(result.errors, "err-line\n", "stderr is captured");
  CheckEq(result.run.last_error_line, "err-line", "the last line of stderr");
  Check(!result.run.time.empty(), "the end is timed");

  std::set<std::string> names;
  std::string config_dir, kind, id;
  for (const std::string& line : Lines(base::FilePath(w.out("env")))) {
    const size_t equals = line.find('=');
    const std::string name = line.substr(0, equals);
    if (name == "PWD" || name == "SHLVL" || name == "_" || name == "OLDPWD") continue;  // /bin/sh adds these
    names.insert(name);
    if (name == "CRESCENT_CONFIG_DIR") config_dir = line.substr(equals + 1);
    if (name == "CRESCENT_KIND") kind = line.substr(equals + 1);
    if (name == "CRESCENT_ID") id = line.substr(equals + 1);
  }
  std::set<std::string> want = {"CRESCENT_CONFIG_DIR", "CRESCENT_KIND", "CRESCENT_ID"};
  for (const char* name : config::kInheritedHookEnvironment) {
    if (getenv(name)) want.insert(name);
  }
#if BUILDFLAG(IS_LINUX)
  for (const char* name : config::kInheritedLinuxHookEnvironment) {
    if (getenv(name)) want.insert(name);
  }
#endif
  CheckEq(Joined({names.begin(), names.end()}), Joined({want.begin(), want.end()}), "the environment holds only a hook's names, with the kind and id for the event");
  Check(!names.contains("CRESCENT_EVENT") && !names.contains("CRESCENT_SMOKE_SECRET"), "no event, and nothing of the browser's own");
  CheckEq(config_dir, w.Config().value(), "CRESCENT_CONFIG_DIR");
  CheckEq(kind, "live_folder", "CRESCENT_KIND");
  CheckEq(id, "user.feed", "CRESCENT_ID");
  CheckEq(Joined(Lines(base::FilePath(w.out("pwd")))), base::MakeAbsoluteFilePath(w.Config()).value(), "the working folder is the config folder");
  CheckEq(Joined(Lines(base::FilePath(w.out("stdin")))), "no-input", "nothing on the input");
  std::string pgid = Read(base::FilePath(w.out("pgid"))), pid = Read(base::FilePath(w.out("pid")));
  pgid = std::string(base::TrimWhitespaceASCII(pgid, base::TRIM_ALL));
  pid = std::string(base::TrimWhitespaceASCII(pid, base::TRIM_ALL));
  Check(!pid.empty() && pgid == pid && pgid != base::NumberToString(getpgrp()), "a process group of its own");
  CheckEq(Read(base::FilePath(w.out("args"))),
          "[--flag]\n[two words]\n[$(touch " + pwned + ")]\n[`touch " + pwned + "`]\n[; touch " + pwned + "]\n[-n]\n[line\nbreak]\n[]\n[\xff\xfe]\n", "every argument is its own, byte for byte");
  Check(!w.Has("pwned"), "and nothing read one with a shell");

  // The kinds name themselves.
  w.Script("kind", "echo \"$CRESCENT_KIND $CRESCENT_ID\"");
  const std::pair<ScriptKind, const char*> kinds[] = {{ScriptKind::kCommand, "command"}, {ScriptKind::kProvider, "provider"}, {ScriptKind::kLiveFolder, "live_folder"},
                                                      {ScriptKind::kWidget, "widget"}};
  for (const auto& [which, name] : kinds) {
    CheckEq(w.RunAndWait(w.Request(which, "user.k", "scripts/kind")).out, std::string(name) + " user.k\n", std::string("CRESCENT_KIND of ") + name);
  }
}

// ---- Secrets ----

// Only the run whose entry names a secret gets it, and only those it names; one that is not set, or a runner with no source, means that nothing starts; and the switch and
// Cancel hold while the values are being read. A secret that is changed before the start is read again.
void SecretsOfAnEntry() {
  World w;
  if (!w.clean()) return;
  w.Script("show", "/usr/bin/env | grep CRESCENT_SECRET_ | sort\necho ran >> '" + w.out("ran") + "'");
  w.Start();
  const auto asking = [&](std::vector<std::string> names) {
    ScriptRequest request = w.Command("show");
    request.secrets = std::move(names);
    return request;
  };
  ScriptResult result = w.RunAndWait(asking({"ONE"}));
  CheckEq(result.skipped, config::kSecretsPlatformMessage, "with nowhere to get a secret from, an entry that names one is refused");
  Check(!result.started && !w.Has("ran") && !result.wants_secret, "and does not start");

  // The source answers with more than was asked for, on purpose: the names of the entry decide.
  std::string one = "one two $(x) 'q' = \xc3\xa9";
  std::vector<std::vector<std::string>> asked;
  std::string problem;
  bool hold = false;
  std::vector<base::OnceClosure> held;
  ScriptRunner::Get().SetSecretSource(base::BindLambdaForTesting([&](const std::vector<std::string>& names, base::OnceCallback<void(crescent::SecretAnswer)> done) {
    asked.push_back(names);
    crescent::SecretAnswer answer;
    answer.problem = problem;
    if (problem.empty()) answer.values = {{"ONE", one}, {"TWO", "2"}, {"THREE", "3"}};
    base::OnceClosure give = base::BindOnce(std::move(done), std::move(answer));
    if (hold) {
      held.push_back(std::move(give));
    } else {
      std::move(give).Run();
    }
  }));
  result = w.RunAndWait(asking({"ONE", "TWO"}));
  Check(result.ok(), "with them it runs");
  CheckEq(result.out, "CRESCENT_SECRET_ONE=" + one + "\nCRESCENT_SECRET_TWO=2\n", "it gets its own names, byte for byte, and no other");
  Check(asked == std::vector<std::vector<std::string>>{{"ONE", "TWO"}}, "asked for once, by name");
  result = w.RunAndWait(asking({}));
  CheckEq(result.out, "", "the next run, which names none, has none of them");
  Check(result.started && asked.size() == 1, "and nothing was asked for it");

  const size_t ran = Lines(base::FilePath(w.out("ran"))).size();
  problem = config::MissingSecretsText({"ONE"});
  result = w.RunAndWait(asking({"ONE"}));
  Check(!result.started && result.wants_secret, "one that is not set: it does not start");
  CheckEq(result.skipped, problem, "and says which");
  problem.clear();

  hold = true;
  uint64_t number = 0;
  OutcomePtr waiting = w.Run(asking({"ONE"}), &number);
  Check(WaitUntil([&] { return held.size() == 1; }), "the values are being read");
  ScriptRunner::Get().Cancel(number);
  Settle(base::Milliseconds(100));
  if (held.size() == 1) std::move(held[0]).Run();
  Check(WaitUntil([&] { return waiting->done; }), "cancelled meanwhile, it is answered");
  CheckEq(waiting->result.skipped, "cancelled", "as cancelled");
  waiting = w.Run(asking({"ONE"}));
  Check(WaitUntil([&] { return held.size() == 2; }), "read again for the next");
  ScriptRunner::Get().SetAllowed(false);
  if (held.size() == 2) std::move(held[1]).Run();
  Check(WaitUntil([&] { return waiting->done; }), "the switch turned off meanwhile");
  CheckEq(waiting->result.skipped, "Turn on Run my programs in Settings > Advanced", "is what the run is refused with");
  Check(Lines(base::FilePath(w.out("ran"))).size() == ran, "none of the three started");
  Check(WaitUntil([] { return PlacesHeld() == 0; }), "and each gave its place back");

  // Replaced after the value was read and before the program starts: it is started once, with the new one.
  ScriptRunner::Get().SetAllowed(true);
  const size_t asks = asked.size();
  waiting = w.Run(asking({"ONE"}));
  Check(WaitUntil([&] { return held.size() == 3; }), "the old value is read");
  one = "the new one";
  crescent::NoteSecretsChange();
  if (held.size() == 3) std::move(held[2]).Run();
  Check(WaitUntil([&] { return held.size() == 4 || waiting->done; }) && !waiting->done, "it is not started with that: the secret is read again");
  if (held.size() == 4) std::move(held[3]).Run();
  Check(WaitUntil([&] { return waiting->done; }), "and then it runs");
  CheckEq(waiting->result.out, "CRESCENT_SECRET_ONE=the new one\n", "with the new value");
  Check(asked.size() == asks + 2 && Lines(base::FilePath(w.out("ran"))).size() == ran + 1, "once");
  ScriptRunner::Get().SetSecretSource(crescent::SecretSource());
}

// Replaced when the files have been looked at and the process is about to be made.
void ASecretChangedAtTheLastMoment() {
  World w;
  if (!w.clean()) return;
  w.Script("show", "echo $CRESCENT_SECRET_ONE\necho ran >> '" + w.out("ran") + "'");
  auto changed = std::make_shared<std::atomic<bool>>(false);
  ScriptRunnerOptions options = World::Quick();
  options.before_launch_for_testing = base::BindLambdaForTesting([changed] {
    if (!changed->exchange(true)) crescent::NoteSecretsChange();
  });
  w.Start(options);
  int asked = 0;
  ScriptRunner::Get().SetSecretSource(base::BindLambdaForTesting([&asked, changed](const std::vector<std::string>&, base::OnceCallback<void(crescent::SecretAnswer)> done) {
    ++asked;
    crescent::SecretAnswer answer;
    answer.values = {{"ONE", changed->load() ? "new" : "old"}};
    std::move(done).Run(std::move(answer));
  }));
  ScriptRequest request = w.Command("show");
  request.secrets = {"ONE"};
  const ScriptResult result = w.RunAndWait(std::move(request));
  CheckEq(result.out, "new\n", "it starts with the new value");
  Check(asked == 2 && Lines(base::FilePath(w.out("ran"))).size() == 1, "which was read again, and it starts once");
  ScriptRunner::Get().SetSecretSource(crescent::SecretSource());
}

// ---- Output ----

void OutputIsBounded() {
  World w;
  if (!w.clean()) return;
  w.Start();
  // A provider keeps the head, and one that prints more fails; exactly the limit is not more.
  w.Script("exact", "head -c 65535 /dev/zero | tr '\\0' o\necho");
  ScriptResult result = w.RunAndWait(w.Request(ScriptKind::kProvider, "user.p", "scripts/exact"));
  Check(result.ok() && !result.over_limit && result.out.size() == 64 * 1024, "a provider that prints 64 KiB is within its limit");
  w.Script("over", "echo first-line\nhead -c 70000 /dev/zero | tr '\\0' o\necho last-line");
  result = w.RunAndWait(w.Request(ScriptKind::kProvider, "user.p", "scripts/over"));
  Check(result.started && result.over_limit && !result.ok(), "a provider that prints more fails, whatever its exit");
  Check(result.out.size() == 64 * 1024 && result.out.starts_with("first-line\n") && !result.out.ends_with("last-line\n"), "and what is kept is the head");
  CheckEq(result.FailureText(ScriptKind::kProvider), "printed more than 64 KiB", "the failure names the number");
  Check(w.reports.size() == 2 && w.reports.back().over_limit && w.reports.back().id == "user.p", "and the report says so");
  // The Live Folder's limit is 256 KiB and the widget's 8 KiB.
  w.Script("big", "head -c 300000 /dev/zero | tr '\\0' o");
  result = w.RunAndWait(w.Request(ScriptKind::kLiveFolder, "user.f", "scripts/big"));
  Check(result.over_limit && result.out.size() == 256 * 1024, "a Live Folder keeps the first 256 KiB");
  CheckEq(result.FailureText(ScriptKind::kLiveFolder), "printed more than 256 KiB", "and says 256");
  w.Script("small", "head -c 9000 /dev/zero | tr '\\0' o");
  result = w.RunAndWait(w.Request(ScriptKind::kWidget, "user.w", "scripts/small"));
  Check(result.over_limit && result.out.size() == 8 * 1024, "a widget keeps the first 8 KiB");
  CheckEq(result.FailureText(ScriptKind::kWidget), "printed more than 8 KiB", "and says 8");
  // The same output is no failure for a command, which keeps the end of each stream.
  w.Script("loud", "head -c 200000 /dev/zero | tr '\\0' o\necho\necho last-out\nhead -c 200000 /dev/zero | tr '\\0' e >&2\necho >&2\necho last-err >&2");
  result = w.RunAndWait(w.Command("loud"));
  Check(result.ok() && !result.over_limit && result.out.size() == 64 * 1024 && result.errors.size() == 64 * 1024, "a command keeps the last 64 KiB of each stream");
  Check(result.out.ends_with("\nlast-out\n") && result.errors.ends_with("\nlast-err\n"), "which is the end");
  CheckEq(result.run.last_error_line, "last-err", "and its last error line");

  // A program that prints too much and ignores TERM is killed after the grace time, and the failure is the same.
  w.Script("stubborn", "trap '' TERM\necho $$ > '" + w.out("stubborn") + "'\nhead -c 100000 /dev/zero | tr '\\0' o\n" + Spin());
  result = w.RunAndWait(w.Request(ScriptKind::kProvider, "user.s", "scripts/stubborn"));
  Check(result.over_limit && result.out.size() == 64 * 1024 && result.run.failed(), "one that prints too much and ignores TERM fails");
  Check(WaitUntil([&] { return LeaderReaped(base::FilePath(w.out("stubborn"))); }, base::Seconds(10)), "and is gone, and reaped");
  // One that writes for ever does not hold the runner.
  w.Script("endless", "echo $$ > '" + w.out("endless") + "'\nyes noise");
  result = w.RunAndWait(w.Request(ScriptKind::kProvider, "user.e", "scripts/endless"));
  Check(result.over_limit && result.out.size() == 64 * 1024, "an endless writer is stopped at the limit");
  Check(WaitUntil([&] { return LeaderReaped(base::FilePath(w.out("endless"))); }, base::Seconds(10)), "and ends, and is reaped");
}

// A run that printed too much ends because of that, at once, and not when its time (here the longest there is) is up.
void TheLimitEndsTheRunNotTheTime() {
  World w;
  if (!w.clean()) return;
  w.Start();
  w.Script("spill", "head -c 300000 /dev/zero | tr '\\0' o\nsleep 30");
  struct Case {
    ScriptKind kind;
    const char* program;
    int timeout_ms;
  };
  const std::vector<Case> cases = {{ScriptKind::kProvider, "scripts/spill", 10000}, {ScriptKind::kLiveFolder, "scripts/spill", 30000}};
  for (const Case& c : cases) {
    ScriptRequest request = w.Request(c.kind, "user.spill", c.program);
    request.timeout = base::Milliseconds(c.timeout_ms);
    const base::TimeTicks start = base::TimeTicks::Now();
    const ScriptResult result = w.RunAndWait(request);
    const base::TimeDelta took = base::TimeTicks::Now() - start;
    const std::string kind = std::string(config::ScriptKindName(c.kind));
    Check(result.started && result.over_limit && !result.ok(), kind + ": it failed because it printed too much");
    Check(result.run.outcome != config::HookRun::Outcome::kTimedOut, kind + ": and not because its time was up");
    Check(took < base::Seconds(5), kind + ": and long before its time (" + base::NumberToString(c.timeout_ms) + " ms): " + base::NumberToString(took.InMillisecondsF()));
  }
}

// ---- Time ----

void TheTimeLimit() {
  World w;
  if (!w.clean()) return;
  Check(ScriptRunnerOptions().kill_grace == base::Seconds(5), "the KILL time is five seconds after TERM unless a test says otherwise");
  // One that ends at TERM, with what it started. The clock is the test's: the limit comes when it is moved, and the KILL five seconds of it later.
  auto clock = std::make_shared<Clock>();
  auto signals = std::make_shared<Signals>();
  w.Start(World::Graced(base::Seconds(5), signals, clock));
  w.Script("polite", "sleep 60 &\necho $! > '" + w.out("child") + "'\necho $$ > '" + w.out("self") + "'\necho working >&2\nwait");
  ScriptRequest polite = w.Command("polite");
  polite.timeout = base::Seconds(1);
  const OutcomePtr first = w.Run(polite);
  Check(WaitUntil([&] { return LeaderRuns(base::FilePath(w.out("self"))) && PidIn(base::FilePath(w.out("child"))) > 0; }), "the program runs, with a child");
  Settle(base::Milliseconds(600));
  Check(!first->done && signals->Terms() == 0, "while the clock stands still its limit does not come");
  clock->Advance(base::Seconds(1));
  Check(WaitUntil([&] { return first->done; }), "a command that is too slow is ended at its limit");
  const ScriptResult& ended = first->result;
  Check(ended.started && ended.run.outcome == config::HookRun::Outcome::kTimedOut && !ended.ok(), "and times out");
  CheckEq(ended.FailureText(ScriptKind::kCommand), "timed out", "the failure");
  Check(signals->Terms() == 1 && signals->Kills() == 0, "TERM went out at the limit, and the KILL is five seconds off");
  Check(WaitUntil([&] { return !Alive(base::FilePath(w.out("child"))); }), "what it started is gone");
  // Its first process ended at TERM, and stays an ended, unreaped process until the KILL time: its group is kept until then (kill(pid, 0) says nothing here).
  Check(LeaderIsZombie(base::FilePath(w.out("self"))), "while the group is kept, the leader is ended and not reaped");
  clock->Advance(base::Seconds(4));
  Settle(base::Milliseconds(600));
  Check(signals->Kills() == 0 && LeaderIsZombie(base::FilePath(w.out("self"))), "four seconds after TERM the group is kept still");
  clock->Advance(base::Seconds(1));
  Check(WaitUntil([&] { return signals->Kills() == 1; }), "the KILL goes out five seconds after TERM, though nothing is left to kill but the group");
  Check(signals->FirstKill() - signals->FirstTerm() == base::Seconds(5), "by the runner's clock, exactly five seconds");
  Check(WaitUntil([&] { return LeaderReaped(base::FilePath(w.out("self"))); }), "and the leader is reaped then");

  // One that traps TERM and stays: TERM at its time, KILL five seconds after.
  clock = std::make_shared<Clock>();
  signals = std::make_shared<Signals>();
  w.Start(World::Graced(base::Seconds(5), signals, clock));
  w.Script("stubborn", OnTerm("echo termed >> '" + w.out("termed") + "'") + "echo $$ > '" + w.out("stubborn") + "'\n" + Spin());
  ScriptRequest stubborn = w.Command("stubborn");
  stubborn.timeout = base::Seconds(1);
  const OutcomePtr outcome = w.Run(stubborn);
  Check(WaitUntil([&] { return LeaderRuns(base::FilePath(w.out("stubborn"))); }), "it runs");
  clock->Advance(base::Seconds(1));
  Check(WaitUntil([&] { return signals->Terms() == 1 && w.Has("termed"); }), "TERM comes at the time limit");
  clock->Advance(base::Seconds(4));
  Settle(base::Milliseconds(600));
  Check(!outcome->done && signals->Kills() == 0 && LeaderRuns(base::FilePath(w.out("stubborn"))), "it ignores it, and four seconds after TERM it is still there");
  clock->Advance(base::Seconds(1));
  Check(WaitUntil([&] { return outcome->done; }), "and is ended");
  Check(signals->Kills() == 1 && signals->FirstKill() - signals->FirstTerm() == base::Seconds(5), "by KILL five seconds after TERM, by the runner's clock");
  Check(outcome->result.run.outcome == config::HookRun::Outcome::kTimedOut, "timed out");
  Check(WaitUntil([&] { return LeaderReaped(base::FilePath(w.out("stubborn"))); }), "and gone, and reaped");

  // The time of a request is kept between the kind's least and most; zero is the kind's own. These are the real clock's.
  ScriptResult result;
  base::TimeTicks start;
  base::TimeDelta took;
  w.Start();
  w.Script("brief", "sleep 0.4\necho done > '" + w.out("done") + "'");
  ScriptRequest tiny = w.Command("brief");
  tiny.timeout = base::Milliseconds(1);
  result = w.RunAndWait(tiny);
  Check(result.ok() && w.Has("done"), "a command's time is never under a second");
  w.Script("slow", "sleep 5");
  ScriptRequest provider = w.Request(ScriptKind::kProvider, "user.p", "scripts/slow");
  provider.timeout = base::Milliseconds(500);
  start = base::TimeTicks::Now();
  result = w.RunAndWait(provider);
  took = base::TimeTicks::Now() - start;
  Check(result.run.outcome == config::HookRun::Outcome::kTimedOut && took >= base::Milliseconds(500) && took < base::Seconds(2), "a provider's own time: " + base::NumberToString(took.InMillisecondsF()));
  provider.timeout = base::Milliseconds(1);
  start = base::TimeTicks::Now();
  result = w.RunAndWait(provider);
  took = base::TimeTicks::Now() - start;
  Check(result.run.outcome == config::HookRun::Outcome::kTimedOut && took >= base::Milliseconds(200) && took < base::Seconds(2), "never under 200 ms: " + base::NumberToString(took.InMillisecondsF()));
  provider.timeout = base::TimeDelta();
  start = base::TimeTicks::Now();
  result = w.RunAndWait(provider);
  took = base::TimeTicks::Now() - start;
  Check(result.run.outcome == config::HookRun::Outcome::kTimedOut && took >= base::Seconds(2) && took < base::Seconds(4), "and 2 s when none is given: " + base::NumberToString(took.InMillisecondsF()));
}

// The first process of a run ends at TERM, and what it started ignores TERM: the group is kept, and killed at the KILL time (not left behind).
void TheKillReachesTheRestOfTheGroup() {
  World w;
  if (!w.clean()) return;
  w.Script("child", "trap '' TERM\necho $$ > '" + w.out("child") + "'\n" + Spin());
  w.Script("leader", OnTerm("exit 0") + "echo $$ > '" + w.out("leader") + "'\n'" + w.Scripts().AppendASCII("child").value() + "' &\nwait");
  auto clock = std::make_shared<Clock>();
  auto signals = std::make_shared<Signals>();
  w.Start(World::Graced(base::Seconds(4), signals, clock));
  ScriptRequest request = w.Command("leader");
  request.timeout = base::Seconds(1);
  const OutcomePtr outcome = w.Run(request);
  Check(WaitUntil([&] { return LeaderRuns(base::FilePath(w.out("leader"))) && Alive(base::FilePath(w.out("child"))); }), "the leader runs, with a child that ignores TERM");
  clock->Advance(base::Seconds(1));
  Check(WaitUntil([&] { return outcome->done; }), "the run ends at its time limit");
  Check(outcome->result.run.outcome == config::HookRun::Outcome::kTimedOut && outcome->result.started, "timed out");
  // The answer comes when its first process has ended at TERM, with the KILL (4 s after) not yet out.
  Check(signals->Terms() == 1 && signals->Kills() == 0, "it is told at TERM, not at the KILL");
  Check(Alive(base::FilePath(w.out("child"))), "what it started ignores TERM and is still there");
  Check(LeaderIsZombie(base::FilePath(w.out("leader"))), "and the leader is ended, and kept");
  clock->Advance(base::Seconds(3));
  Settle(base::Milliseconds(600));
  Check(signals->Kills() == 0 && Alive(base::FilePath(w.out("child"))) && LeaderIsZombie(base::FilePath(w.out("leader"))), "three seconds after TERM, before the KILL time, all is as it was");
  clock->Advance(base::Seconds(1));
  Check(WaitUntil([&] { return signals->Kills() == 1; }), "the KILL goes out");
  Check(signals->FirstKill() - signals->FirstTerm() == base::Seconds(4), "four seconds after TERM, by the runner's clock");
  Check(WaitUntil([&] { return !Alive(base::FilePath(w.out("child"))); }), "and what it started is killed");
  Check(WaitUntil([&] { return LeaderReaped(base::FilePath(w.out("leader"))); }), "and the leader is reaped");
}

// ---- Cancel and Quit ----

// Three quick queries against a program that starts a helper which ignores TERM. The provider's own place is free as soon as a stopped query's first process has ended,
// but the stopped group is one of the two providers until nothing of it runs: at no moment are there more than two groups, and the next query starts as soon as one of
// them is gone, whether its processes ended by themselves or the KILL time came.
void AStoppedProviderStaysOneOfTheTwo() {
  World w;
  if (!w.clean()) return;
  // The helper of query $1 writes its number and runs until out/release.$1 is there or it is killed.
  w.Script("child", "trap '' TERM\necho $$ > '" + w.out("child.") + "'$1\nwhile [ ! -e '" + w.out("release.") + "'$1 ]; do sleep 0.05; done");
  w.Script("query", "echo $$ > '" + w.out("leader.") + "'$1\nif [ \"$1\" != last ]; then '" + w.Scripts().AppendASCII("child").value() + "' $1 & wait; fi");
  auto clock = std::make_shared<Clock>();
  auto signals = std::make_shared<Signals>();
  w.Start(World::Graced(base::Seconds(5), signals, clock));
  auto query = [&](const std::string& provider, const std::string& tag, uint64_t* number) {
    ScriptRequest request = w.Request(ScriptKind::kProvider, provider, "scripts/query", {tag});
    request.timeout = base::Seconds(10);
    return w.Run(request, number);
  };
  auto helper = [&](const std::string& tag) { return base::FilePath(w.out("child." + tag)); };
  uint64_t a = 0;
  uint64_t b = 0;
  uint64_t c = 0;
  const OutcomePtr first = query("user.p", "a", &a);
  Check(WaitUntil([&] { return Alive(helper("a")); }), "the first query runs, with a helper that ignores TERM");
  ScriptRunner::Get().Cancel(a);
  const OutcomePtr second = query("user.p", "b", &b);
  Check(WaitUntil([&] { return first->done && first->result.cancelled; }), "the first is cancelled");
  Check(WaitUntil([&] { return Alive(helper("b")); }), "and the second runs without the clock moving: the provider's own place is free");
  Check(Alive(helper("a")) && signals->Kills() == 0, "while the first one's helper still runs");
  clock->Advance(base::Seconds(2));
  ScriptRunner::Get().Cancel(b);
  const OutcomePtr third = query("user.p", "c", &c);
  Check(WaitUntil([&] { return second->done && second->result.cancelled; }), "the second is cancelled");
  Settle(base::Milliseconds(600));
  Check(!w.Has("leader.c") && !third->done, "the third waits: two groups of the provider still run");
  Check(PlacesHeld() == 3, "two groups and the query that waits");
  // Every process of the first group ends by itself, before its KILL time: the third query starts at once, without the clock moving.
  w.Put(base::FilePath(w.out("release.a")), "", 0644);
  Check(WaitUntil([&] { return Alive(helper("c")); }), "when nothing of the first group runs, the third query starts");
  Check(signals->Kills() == 0 && Alive(helper("b")), "before any KILL, the second group still there");
  // And again, with a group that is only ended by the KILL: the second group's at 7 s on the clock, the third's at 7 s too.
  ScriptRunner::Get().Cancel(c);
  uint64_t d = 0;
  const OutcomePtr fourth = query("user.q", "last", &d);
  Check(WaitUntil([&] { return third->done; }), "the third is cancelled");
  Settle(base::Milliseconds(600));
  Check(!w.Has("leader.last") && !fourth->done, "another provider waits too: two in all");
  clock->Advance(base::Seconds(5));
  Check(WaitUntil([&] { return fourth->done; }), "and runs once the groups are killed");
  Check(fourth->result.ok() && w.Has("leader.last"), "it ran");
  Check(WaitUntil([&] { return signals->Kills() == 3 && !Alive(helper("b")) && !Alive(helper("c")); }), "the KILL reaches every group that was stopped");
  Check(w.reports.size() == 1, "the cancelled queries are not runs; the last is: " + base::NumberToString(w.reports.size()));
  Check(WaitUntil([&] { return PlacesHeld() == 0; }), "and nothing is held");
}

// A stopped provider whose group has nothing left running counts for nothing: quick queries follow one another without waiting for a KILL time.
void AStoppedProviderWithNothingLeftGivesItsPlaceBackAtOnce() {
  World w;
  if (!w.clean()) return;
  w.Script("query", "echo $$ > '" + w.out("leader.") + "'$1\nif [ \"$1\" != last ]; then " + Spin() + "; fi");
  auto clock = std::make_shared<Clock>();
  auto signals = std::make_shared<Signals>();
  w.Start(World::Graced(base::Seconds(5), signals, clock));
  auto query = [&](const std::string& tag, uint64_t* number) {
    ScriptRequest request = w.Request(ScriptKind::kProvider, "user.p", "scripts/query", {tag});
    request.timeout = base::Seconds(10);
    return w.Run(request, number);
  };
  uint64_t a = 0;
  uint64_t b = 0;
  uint64_t c = 0;
  query("a", &a);
  Check(WaitUntil([&] { return w.Has("leader.a"); }), "the first query runs");
  ScriptRunner::Get().Cancel(a);
  query("b", &b);
  Check(WaitUntil([&] { return w.Has("leader.b"); }), "the second follows");
  ScriptRunner::Get().Cancel(b);
  const OutcomePtr third = query("last", &c);
  Check(WaitUntil([&] { return third->done; }), "and the third, with the clock still: nothing of the two stopped groups runs");
  Check(third->result.ok() && signals->Kills() == 0, "it ran, before any KILL time");
  clock->Advance(base::Seconds(5));
  Check(WaitUntil([&] { return signals->Kills() == 2 && PlacesHeld() == 0; }), "the stopped groups are still ended at their KILL time, and nothing is held");
}


void CancelEndsARun() {
  World w;
  if (!w.clean()) return;
  w.Blocker("hold");
  w.Script("late", "echo late > '" + w.out("late") + "'");
  w.Script("trap", OnTerm("echo termed > '" + w.out("termed") + "'") + "echo started > '" + w.out("trap-started") + "'\nsleep 60 &\nwait");
  w.Start();
  // A run that is going gets TERM and ends with `cancelled`.
  uint64_t number = 0;
  const OutcomePtr running = w.Run(w.Command("trap"), &number);
  Check(WaitUntil([&] { return w.Has("trap-started"); }), "it runs");
  ScriptRunner::Get().CancelUnlessStarted(number);
  Settle(base::Milliseconds(300));
  Check(!running->done && !w.Has("termed"), "CancelUnlessStarted leaves a program that runs");
  ScriptRunner::Get().Cancel(number);
  Check(WaitUntil([&] { return running->done; }, base::Seconds(10)), "and is ended");
  Check(running->result.cancelled && running->result.started && !running->result.ok(), "cancelled");
  Check(w.Has("termed"), "it was told with TERM");
  CheckEq(running->result.FailureText(ScriptKind::kCommand), "cancelled", "the failure says so");

  // A run that waits is dropped, and never starts.
  for (int i = 0; i < 4; ++i) w.Run(w.Command("hold", {base::NumberToString(i)}));
  Check(WaitUntil([&] { return w.Started() == 4; }), "four run");
  const OutcomePtr waiting = w.Run(w.Command("late"), &number);
  Settle(base::Milliseconds(500));
  Check(!waiting->done, "the fifth waits");
  ScriptRunner::Get().Cancel(number);
  Check(WaitUntil([&] { return waiting->done; }), "cancelled, it is answered");
  CheckEq(waiting->result.skipped, "cancelled", "as skipped");
  Check(!waiting->result.started, "it never started");
  const OutcomePtr unseen = w.Run(w.Command("late"), &number);
  Settle(base::Milliseconds(300));
  ScriptRunner::Get().CancelUnlessStarted(number);
  Check(WaitUntil([&] { return unseen->done; }), "CancelUnlessStarted drops one that waits");
  CheckEq(unseen->result.skipped, "cancelled", "in the same way");
  ScriptRunner::Get().Cancel(999999);  // not a run: nothing happens
  w.Release();
  Settle(base::Milliseconds(600));
  Check(!w.Has("late"), "and does not run when room is made");
}

void AQuitStopsPrograms() {
  World w;
  if (!w.clean()) return;
  w.Script("hold", OnTerm("echo termed >> '" + w.out("termed") + "'; exit 0") + "sleep 60 &\necho $! >> '" + w.out("children") + "'\ntouch '" + w.out("started.") + "'$1\nwait");
  w.Script("late", "echo late > '" + w.out("late") + "'");
  w.Start();
  std::vector<OutcomePtr> outcomes;
  for (int i = 0; i < 4; ++i) outcomes.push_back(w.Run(w.Command("hold", {base::NumberToString(i)})));
  Check(WaitUntil([&] { return w.Started() == 4; }), "four run");
  outcomes.push_back(w.Run(w.Command("late")));
  Settle(base::Milliseconds(500));
  const base::TimeTicks stop = base::TimeTicks::Now();
  ScriptRunner::Get().Quit();
  Check(base::TimeTicks::Now() - stop < base::Seconds(5), "the quit waits for no program (they sleep a minute)");
  Check(WaitUntil([&] { return Lines(base::FilePath(w.out("termed"))).size() == 4; }, base::Seconds(10)), "every program got TERM");
  bool all_gone = true;
  for (const std::string& line : Lines(base::FilePath(w.out("children")))) {
    int pid = 0;
    base::StringToInt(line, &pid);
    all_gone = all_gone && WaitUntil([&] { return kill(pid, 0) != 0; }, base::Seconds(5));
  }
  Check(all_gone, "and so did what they had started");
  Settle(base::Milliseconds(600));
  Check(!w.Has("late"), "what waited is dropped");
  bool called = false;
  for (const OutcomePtr& outcome : outcomes) called = called || outcome->done;
  Check(!called, "and nobody is called for what a quit cut short");
  const OutcomePtr after = w.Run(w.Command("late"));
  Check(WaitUntil([&] { return after->done; }), "a request after the quit is answered");
  CheckEq(after->result.skipped, "the browser is quitting", "with that");
  Settle(base::Milliseconds(500));
  Check(!w.Has("late"), "and nothing starts");
  w.Start();
  Check(w.RunAndWait(w.Command("late")).ok() && w.Has("late"), "a runner that is started again runs");
}

// A program that ignores TERM does not outlive a quit: it is killed at its KILL time by the runner's own sequence, which is kept until then.
void AQuitKillsWhatIgnoresTerm() {
  World w;
  if (!w.clean()) return;
  w.Script("stubborn", "trap '' TERM\necho $$ > '" + w.out("stubborn") + "'\n" + Spin());
  w.Script("stubborn2", "trap '' TERM\necho $$ > '" + w.out("stubborn2") + "'\n" + Spin());
  auto clock = std::make_shared<Clock>();
  auto signals = std::make_shared<Signals>();
  w.Start(World::Graced(base::Seconds(3), signals, clock));
  const OutcomePtr running = w.Run(w.Command("stubborn"));
  Check(WaitUntil([&] { return LeaderRuns(base::FilePath(w.out("stubborn"))); }), "it runs");
  ScriptRunner::Get().Quit();
  Check(WaitUntil([&] { return signals->Terms() == 1; }), "the runner takes the quit over");
  clock->Advance(base::Seconds(2));
  Settle(base::Milliseconds(600));
  Check(LeaderRuns(base::FilePath(w.out("stubborn"))) && signals->Kills() == 0, "it ignores TERM, and two seconds after the quit it is still there");
  clock->Advance(base::Seconds(1));
  Check(WaitUntil([&] { return signals->Kills() == 1; }), "the KILL goes out");
  Check(signals->FirstKill() - signals->FirstTerm() == base::Seconds(3), "three seconds after the quit's TERM, by the runner's clock");
  Check(WaitUntil([&] { return LeaderReaped(base::FilePath(w.out("stubborn"))); }), "and it is killed, and reaped");
  Check(!running->done, "and nobody is called");

  // A runner that is destroyed does the same.
  auto local_clock = std::make_shared<Clock>();
  auto local_signals = std::make_shared<Signals>();
  {
    ScriptRunner local;
    local.SetAllowed(true);
    local.Start(w.Config(), base::DoNothing(), World::Graced(base::Seconds(3), local_signals, local_clock));
    local.Run(w.Command("stubborn2"), base::OnceCallback<void(ScriptResult)>());
    Check(WaitUntil([&] { return LeaderRuns(base::FilePath(w.out("stubborn2"))); }), "a program of another runner runs");
  }
  Check(WaitUntil([&] { return local_signals->Terms() == 1; }), "the runner takes the destruction over");
  local_clock->Advance(base::Seconds(2));
  Settle(base::Milliseconds(600));
  Check(LeaderRuns(base::FilePath(w.out("stubborn2"))) && local_signals->Kills() == 0, "it ignores TERM, and is still there after its runner is gone");
  local_clock->Advance(base::Seconds(1));
  Check(WaitUntil([&] { return local_signals->Kills() == 1; }), "the KILL goes out as well");
  Check(local_signals->FirstKill() - local_signals->FirstTerm() == base::Seconds(3), "three seconds after, by the clock of that runner");
  Check(WaitUntil([&] { return LeaderReaped(base::FilePath(w.out("stubborn2"))); }), "and it is killed, and reaped");
}

// Quit sends TERM from the UI thread, and the runner's sequence may read the leader's end before it has heard of the quit. Here it does: the sequence is held right before
// it reads the end, the quit happens, the leader ends at TERM, and only then is the sequence let go. The leader that ended at the TERM of a quit is not one that ended on
// its own: the group is kept to the KILL time, and what ignored TERM is killed.
void AQuitDoesNotLoseAGroupWhoseLeaderEndsAtTerm() {
  World w;
  if (!w.clean()) return;
  w.Script("child", "trap '' TERM\necho $$ > '" + w.out("child") + "'\n" + Spin());
  w.Script("leader", OnTerm("exit 0") + "echo $$ > '" + w.out("leader") + "'\n'" + w.Scripts().AppendASCII("child").value() + "' &\nwait");
  auto clock = std::make_shared<Clock>();
  auto signals = std::make_shared<Signals>();
  auto gate = std::make_shared<Gate>();
  ScriptRunnerOptions options = World::Graced(base::Seconds(3), signals, clock);
  World::HoldPolls(&options, gate);
  w.Start(options);
  const OutcomePtr running = w.Run(w.Command("leader"));
  Check(WaitUntil([&] { return Alive(base::FilePath(w.out("child"))) && LeaderRuns(base::FilePath(w.out("leader"))); }), "the leader runs, with a child that ignores TERM");
  gate->armed.store(true);
  Check(WaitUntil([&] { return gate->held.load(); }), "the runner's sequence is held before it reads the end of the leader");
  ScriptRunner::Get().Quit();  // TERM from here; the sequence has not heard of the quit
  Check(WaitUntil([&] { return LeaderIsZombie(base::FilePath(w.out("leader"))); }), "the leader ends at that TERM, and nobody has looked");
  gate->release.store(true);
  Check(WaitUntil([&] { return signals->Terms() == 1; }), "the runner takes the quit over");
  clock->Advance(base::Seconds(2));
  Settle(base::Milliseconds(600));
  Check(signals->Kills() == 0 && Alive(base::FilePath(w.out("child"))) && LeaderIsZombie(base::FilePath(w.out("leader"))), "the group is kept: two seconds on, nothing is let go");
  clock->Advance(base::Seconds(1));
  Check(WaitUntil([&] { return signals->Kills() == 1; }), "the KILL goes out at its time");
  Check(signals->FirstKill() - signals->FirstTerm() == base::Seconds(3), "three seconds after, by the runner's clock");
  Check(WaitUntil([&] { return !Alive(base::FilePath(w.out("child"))); }), "and what ignored TERM is killed");
  Check(WaitUntil([&] { return LeaderReaped(base::FilePath(w.out("leader"))); }), "and the leader is reaped then");
  Check(!running->done, "and nobody is called for a run a quit cut short");
}

// A leader that ends on its own, with a child that is still there, and a quit that comes after the runner has looked at the note of a TERM and before it reaps the leader:
// the check of the note and the reap are one step, so the quit is not lost, and the group is kept to the KILL time. The runner is held between the look and the reap.
void AQuitBetweenTheLookAndTheReapIsNotLost() {
  World w;
  if (!w.clean()) return;
  w.Script("child", "trap '' TERM\necho $$ > '" + w.out("child") + "'\n" + Spin());
  w.Script("leader", "echo $$ > '" + w.out("leader") + "'\n'" + w.Scripts().AppendASCII("child").value() + "' &\nwhile [ ! -e '" + w.out("go") + "' ]; do sleep 0.05; done");
  auto clock = std::make_shared<Clock>();
  auto signals = std::make_shared<Signals>();
  auto gate = std::make_shared<Gate>();
  ScriptRunnerOptions options = World::Graced(base::Seconds(3), signals, clock);
  World::HoldReaps(&options, gate);
  w.Start(options);
  w.Run(w.Command("leader"));
  Check(WaitUntil([&] { return Alive(base::FilePath(w.out("child"))) && LeaderRuns(base::FilePath(w.out("leader"))); }), "the leader runs, with a child that ignores TERM");
  gate->armed.store(true);
  w.Put(w.Out().AppendASCII("go"), "", 0644);  // it ends on its own, and the child stays
  Check(WaitUntil([&] { return gate->held.load(); }), "the runner has seen it end on its own, and is held right before it reaps it");
  Check(signals->Terms() == 0 && signals->GroupSignals() == 0, "no TERM has gone to it");
  ScriptRunner::Get().Quit();  // marks the group and sends TERM, between the look and the reap
  Check(signals->GroupTerms() == 1, "the quit's TERM reached the group");
  gate->release.store(true);
  Check(WaitUntil([&] { return signals->Terms() == 1; }), "the runner takes the quit over");
  Check(signals->GroupTerms() == 1, "and does not send the quit's TERM again");
  clock->Advance(base::Seconds(2));
  Settle(base::Milliseconds(600));
  Check(signals->Kills() == 0 && Alive(base::FilePath(w.out("child"))) && LeaderIsZombie(base::FilePath(w.out("leader"))), "the group is kept, with its leader unreaped, two seconds on");
  clock->Advance(base::Seconds(1));
  Check(WaitUntil([&] { return signals->Kills() == 1; }), "and the KILL goes out at the KILL time");
  Check(WaitUntil([&] { return !Alive(base::FilePath(w.out("child"))); }), "so the child that ignored TERM does not get away");
  Check(WaitUntil([&] { return LeaderReaped(base::FilePath(w.out("leader"))); }), "and the leader is reaped then");
}

// KillLeftovers, at the very end of a browser's shutdown, kills at once what a quit's TERM did not stop, and reaps the leaders, without any timer. The grace is long here:
// if it were the runner's timer that did it, the checks below would fail. The runner has already looked at the leader that ended at the quit's TERM (its end is kept in the
// runner), and KillLeftovers reaps it from the outside: the runner must give that place back at its next look and never wait on or reap that leader again.
void KillLeftoversKillsAndReaps() {
  World w;
  if (!w.clean()) return;
  w.Script("stubborn", "trap '' TERM\necho $$ >> '" + w.out("pids") + "'\n" + Spin());
  w.Script("child", "trap '' TERM\necho $$ > '" + w.out("child") + "'\n" + Spin());
  w.Script("leader", OnTerm("exit 0") + "echo $$ > '" + w.out("leader") + "'\n'" + w.Scripts().AppendASCII("child").value() + "' &\nwait");
  w.Script("fine", "echo ok");
  auto signals = std::make_shared<Signals>();
  const ScriptRunnerOptions long_grace = World::Graced(base::Seconds(120), signals);
  w.Start(long_grace);
  // An earlier start's program, still running when the next start comes (its group is retired, and still counted).
  w.Run(w.Command("stubborn"));
  Check(WaitUntil([&] { return PidsIn(base::FilePath(w.out("pids"))).size() == 1; }), "a program that ignores TERM runs");
  w.Start(long_grace);
  // This start's: a leader that ends at TERM, and a child that ignores it.
  w.Run(w.Command("leader"));
  Check(WaitUntil([&] { return Alive(base::FilePath(w.out("child"))) && LeaderRuns(base::FilePath(w.out("leader"))); }), "a leader runs, with a child that ignores TERM");
  ScriptRunner::Get().Quit();
  Check(WaitUntil([&] { return LeaderEnded(base::FilePath(w.out("leader"))); }), "the leader ends at the quit's TERM");
  Check(Alive(base::FilePath(w.out("child"))), "the child does not");
  const std::vector<int> old_pids = PidsIn(base::FilePath(w.out("pids")));
  Check(old_pids.size() == 1 && LeaderOf(old_pids[0]) == Leader::kRunning, "and the earlier program is still there");
  if (old_pids.size() != 1) return;
  // The runner has looked at the leader that ended, and keeps its end, with its place; the earlier program's place is held as well.
  Check(WaitUntil([&] { return signals->Terms() == 2; }), "the runner has taken both quits over (the earlier start's, and this one's)");
  Settle(base::Milliseconds(600));
  Check(PlacesHeld() == 2 && ScriptRunner::Get().OwnsGroupsForTesting(), "two places are held, and two groups are owned: one is a leader whose end the runner has seen");

  ScriptRunner::Get().KillLeftovers();
  Check(signals->GroupKills() == 2, "KILL went to both groups, and to nothing else");
  Check(LeaderOf(old_pids[0]) == Leader::kReaped, "when it returns the earlier program is killed and reaped");
  Check(LeaderReaped(base::FilePath(w.out("leader"))), "and so is the leader that ended at TERM");
  Check(!ScriptRunner::Get().OwnsGroupsForTesting(), "and the runner owns no group");
  Check(WaitUntil([&] { return !Alive(base::FilePath(w.out("child"))); }), "and what it started is killed");
  Check(WaitUntil([&] { return PlacesHeld() == 0; }), "the runner gives both places back at its next look, long before the KILL time it was counting from");
  Check(signals->Kills() == 0, "none of it was the runner's own timer");
  // The runner is ready for a later start (a test's; the browser is gone by then).
  w.Start();
  Check(w.RunAndWait(w.Command("fine")).ok(), "a runner that is started again runs");
}

// An end that cannot be read (waitid says ECHILD: someone else reaped the process) is an end, and gives the place back. The runner is held right before it reads the end, the
// leader ends, and the test reaps it itself, so that the runner's look at it gets a real ECHILD.
void AnEndThatCannotBeReadFreesThePlace() {
  World w;
  if (!w.clean()) return;
  w.Script("quick", "echo $$ > '" + w.out("pid") + "'\nwhile [ ! -e '" + w.out("go") + "' ]; do sleep 0.05; done");
  w.Hold("hold");
  auto signals = std::make_shared<Signals>();
  auto gate = std::make_shared<Gate>();
  ScriptRunnerOptions options = World::Graced(base::Seconds(120), signals);
  World::HoldPolls(&options, gate);
  w.Start(options);
  const OutcomePtr outcome = w.Run(w.Command("quick"));
  Check(WaitUntil([&] { return LeaderRuns(base::FilePath(w.out("pid"))); }), "the program runs");
  gate->armed.store(true);
  Check(WaitUntil([&] { return gate->held.load(); }), "the runner is held right before it reads the end");
  w.Put(w.Out().AppendASCII("go"), "", 0644);
  Check(WaitUntil([&] { return LeaderIsZombie(base::FilePath(w.out("pid"))); }), "the leader ends, and nobody has reaped it");
  const int pid = PidIn(base::FilePath(w.out("pid")));
  // Bounded, and never blocking: a leader that did not end must not hold the smoke until its watchdog.
  bool reaped = false;
  for (int i = 0; pid > 0 && i < 500 && !reaped; ++i) {
    int status = 0;
    const pid_t got = HANDLE_EINTR(waitpid(pid, &status, WNOHANG));
    if (got == pid) {
      reaped = true;
    } else if (got < 0) {
      break;
    } else {
      base::PlatformThread::Sleep(base::Milliseconds(10));
    }
  }
  Check(reaped, "the test reaps it itself");
  if (!reaped) {
    gate->release.store(true);
    return;
  }
  Check(LeaderReaped(base::FilePath(w.out("pid"))), "so that it is gone for everyone");
  gate->release.store(true);
  Check(WaitUntil([&] { return outcome->done; }), "the runner answers");
  const ScriptResult& result = outcome->result;
  Check(result.started && result.run.outcome == config::HookRun::Outcome::kUnknown && result.run.failed() && !result.ok(), "its end could not be read: a failure");
  CheckEq(result.FailureText(ScriptKind::kCommand), "the program's end could not be read", "which says so");
  Check(w.reports.size() == 1 && w.reports[0].run.outcome == config::HookRun::Outcome::kUnknown, "and is reported");
  // It is gone for the runner: no place is held, no group is owned, and nothing is ever signalled to it.
  Check(WaitUntil([&] { return PlacesHeld() == 0; }), "its place is free");
  Check(!ScriptRunner::Get().OwnsGroupsForTesting(), "and its group is no longer owned");
  ScriptRunner::Get().Quit();
  ScriptRunner::Get().KillLeftovers();
  Check(signals->GroupSignals() == 0 && signals->Terms() == 0 && signals->Kills() == 0, "no signal went to its number or its group: not the runner's, not a quit's, not a shutdown's KILL");
  // Four places are free: four commands run at once.
  w.Start();
  for (int i = 0; i < 4; ++i) w.Run(w.Command("hold", {base::NumberToString(i)}));
  Check(WaitUntil([&] { return w.Started() == 4; }), "four commands run at once");
  for (int i = 0; i < 4; ++i) w.ReleaseOne(base::NumberToString(i));
  Check(WaitUntil([&] { return PlacesHeld() == 0; }), "and when they end every place is free");
}

// A folder link (scripts/ -> another folder) that is pointed elsewhere between two runs keeps the written path of the program and changes the file: the run of one is not
// shown for the other. The config service looks at the real path of the entry when it writes the status.
void AFolderLinkPointedElsewhereBetweenTwoRuns() {
  World w;
  if (!w.clean()) return;
  const base::FilePath folder_a = w.Config().AppendASCII("scripts-a");
  const base::FilePath folder_b = w.Config().AppendASCII("scripts-b");
  for (const base::FilePath& folder : {folder_a, folder_b}) {
    base::CreateDirectory(folder);
    base::SetPosixFilePermissions(folder, 0755);
  }
  w.Put(folder_a.AppendASCII("note"), "#!/bin/sh\nexit 0\n", 0755, /*shell=*/true);
  w.Put(folder_b.AppendASCII("note"), "#!/bin/sh\nexit 3\n", 0755, /*shell=*/true);
  base::DeleteFile(w.Scripts());
  Check(base::CreateSymbolicLink(folder_a, w.Scripts()), "scripts/ is a link to the first folder");
  ConfigServiceOptions options;
  options.config_folder = w.Config();
  options.status_file = w.StatusFile();
  options.debounce = base::Milliseconds(100);
  auto service = std::make_unique<ConfigService>(options);
  service->Start();
  Check(WaitUntil([&] { return service->loaded(); }), "the service loads");
  ScriptRunner::Get().Attach(service.get(), World::Quick());
  ScriptRunner::Get().SetAllowed(true);
  const std::string resolved = w.Scripts().AppendASCII("note").value();
  auto declare = [&](bool with_note) {
    std::vector<config::ProgramEntry> entries;
    config::ProgramEntry other;
    other.kind = "command";
    other.id = "user.other";
    other.file = "commands.jsonc";
    other.program = "scripts/other";
    entries.push_back(other);
    if (with_note) {
      config::ProgramEntry note;
      note.kind = "command";
      note.id = "user.note";
      note.file = "commands.jsonc";
      note.program = "scripts/note";
      note.resolved = resolved;
      entries.push_back(note);
    }
    service->SetDeclaredProgramsOfKind("command", entries);
  };
  // Whether a run is shown on the entry, in a status written after now: the entry is taken out and put back, so that two statuses are written, and the second is read.
  auto shown_exit = [&](int* exit_out) {
    declare(false);
    Check(WaitUntil([&] {
            const std::optional<base::DictValue> now = StatusOf(w);
            return now && !Program(*now, "user.note");
          }),
          "the entry is taken out of the status");
    declare(true);
    bool shown = false;
    Check(WaitUntil([&] {
            const std::optional<base::DictValue> now = StatusOf(w);
            const base::DictValue* item = now ? Program(*now, "user.note") : nullptr;
            if (!item) return false;
            const base::DictValue* run = item->FindDict("lastRun");
            shown = run != nullptr;
            if (run && exit_out) *exit_out = run->FindInt("exit").value_or(-1);
            return true;
          }),
          "and put back");
    return shown;
  };
  const ScriptResult first = w.RunAndWait(w.Command("note"));
  Check(first.ok(), "the program of the first folder ran");
  int exit_code = -1;
  Check(shown_exit(&exit_code) && exit_code == 0, "its run is shown on the entry");
  // Pointed at the other folder: the same written path, another file.
  base::DeleteFile(w.Scripts());
  Check(base::CreateSymbolicLink(folder_b, w.Scripts()), "scripts/ is pointed at the second folder");
  Check(!shown_exit(nullptr), "the second program shows no run of the first");
  const ScriptResult second = w.RunAndWait(w.Command("note"));
  Check(second.started && second.run.code == 3, "the program of the second folder runs");
  Check(WaitUntil([&] {
          const std::optional<base::DictValue> now = StatusOf(w);
          const base::DictValue* item = now ? Program(*now, "user.note") : nullptr;
          const base::DictValue* run = item ? item->FindDict("lastRun") : nullptr;
          return run && run->FindInt("exit") == 3;
        }),
        "and its own run is shown now");
  base::DeleteFile(w.Scripts());
  Check(base::CreateSymbolicLink(folder_a, w.Scripts()), "pointed back at the first folder");
  Check(!shown_exit(nullptr), "the second one's run is not shown for the first");
  ScriptRunner::Get().Detach(service.get());
  service.reset();
  base::ThreadPoolInstance::Get()->FlushForTesting();
}

// A deadline that passed while a program's end was being read decides the result. The clock the runner uses is a test's: the sequence is held right before it reads the
// end, the program ends, and the clock is moved past its time limit before the sequence goes on. The time of that poll must be taken after the end was read, and not
// before it (when the poll began).
void TheTimeIsTakenWhenTheEndIsSeen() {
  World w;
  if (!w.clean()) return;
  w.Script("waits", "echo $$ > '" + w.out("pid") + "'\nwhile [ ! -e '" + w.out("go") + "' ]; do sleep 0.05; done");
  auto skew = std::make_shared<std::atomic<int64_t>>(0);
  auto gate = std::make_shared<Gate>();
  ScriptRunnerOptions options = World::Quick();
  options.now_for_testing = base::BindLambdaForTesting([skew] { return base::TimeTicks::Now() + base::Microseconds(skew->load()); });
  World::HoldPolls(&options, gate);
  w.Start(options);
  ScriptRequest request = w.Command("waits");
  request.timeout = base::Seconds(100);  // far off by the real clock
  const OutcomePtr outcome = w.Run(request);
  Check(WaitUntil([&] { return LeaderRuns(base::FilePath(w.out("pid"))); }), "the program runs");
  gate->armed.store(true);
  Check(WaitUntil([&] { return gate->held.load(); }), "the poll is held before it reads the end");
  w.Put(w.Out().AppendASCII("go"), "", 0644);  // it ends now
  Check(WaitUntil([&] { return LeaderIsZombie(base::FilePath(w.out("pid"))); }, base::Seconds(10)), "and has ended, with nobody having looked");
  skew->store(base::Seconds(200).InMicroseconds());  // the clock passes its limit while the poll is held
  gate->release.store(true);
  Check(WaitUntil([&] { return outcome->done; }, base::Seconds(10)), "it is answered");
  Check(outcome->result.started && outcome->result.run.outcome == config::HookRun::Outcome::kTimedOut, "as timed out: the time of the look at its end is the time that counts");
}

// A start after a quit does not forget what still runs from before: those programs keep their places in the limits until they are gone.
void AStartAfterAQuitKeepsTheOldPlaces() {
  World w;
  if (!w.clean()) return;
  w.Script("stubborn", "trap '' TERM\necho $$ >> '" + w.out("pids") + "'\ntouch '" + w.out("started.") + "'$1\n" + Spin());
  w.Script("late", "echo late > '" + w.out("late") + "'");
  auto clock = std::make_shared<Clock>();
  auto signals = std::make_shared<Signals>();
  w.Start(World::Graced(base::Seconds(3), signals, clock));
  for (int i = 0; i < 4; ++i) w.Run(w.Command("stubborn", {base::NumberToString(i)}));
  Check(WaitUntil([&] { return w.Started() == 4; }), "four run, and ignore TERM");
  w.Start(World::Graced(base::Seconds(3), signals, clock));  // quits the old ones' runner, and starts again at once
  const OutcomePtr late = w.Run(w.Command("late"));
  Check(WaitUntil([&] { return signals->Terms() == 4; }), "the four old ones are told to stop");
  clock->Advance(base::Seconds(2));
  Settle(base::Milliseconds(600));
  Check(!late->done && !w.Has("late") && signals->Kills() == 0, "a new command waits: the four old programs still hold their places, two seconds after TERM and before the KILL");
  clock->Advance(base::Seconds(1));
  Check(WaitUntil([&] { return signals->Kills() == 4; }), "the KILL goes out to the four");
  const std::vector<int> pids = PidsIn(base::FilePath(w.out("pids")));
  Check(pids.size() == 4, "four programs started");
  Check(WaitUntil([&] {
          for (int pid : pids) {
            if (LeaderOf(pid) != Leader::kReaped) return false;
          }
          return true;
        }),
        "the four are reaped");
  Check(WaitUntil([&] { return late->done; }) && late->result.ok(), "and the new command runs once they are gone");
  Check(WaitUntil([&] { return PlacesHeld() == 0; }), "and no place is held at the end");
}

void AnAttachmentThatWasReplacedIsGone() {
  World w;
  if (!w.clean()) return;
  w.Script("hello", "echo hi > '" + w.out("ran") + "'");
  ConfigServiceOptions options;
  options.config_folder = w.Config();
  options.status_file = w.StatusFile();
  options.debounce = base::Milliseconds(100);
  auto service = std::make_unique<ConfigService>(options);
  service->Start();
  Check(WaitUntil([&] { return service->loaded(); }), "the service loads");
  ScriptRunner::Get().Attach(service.get(), World::Quick());
  w.Start();  // another owner takes the runner: the service's claim ends
  ScriptRunner::Get().Detach(service.get());
  const ScriptResult result = w.RunAndWait(w.Command("hello"));
  Check(result.ok() && w.Has("ran"), "the detach of a service that no longer owns the runner stops nothing of the new owner's");
  service.reset();
  base::ThreadPoolInstance::Get()->FlushForTesting();
}

void TheHooksQuitStopsThemToo() {
  World w;
  if (!w.clean()) return;
  w.Script("hold", OnTerm("echo termed > '" + w.out("termed") + "'; exit 0") + "touch '" + w.out("started.") + "'$1\nsleep 60 &\nwait");
  ConfigServiceOptions options;
  options.config_folder = w.Config();
  options.status_file = w.StatusFile();
  auto service = std::make_unique<ConfigService>(options);
  auto events = std::make_unique<crescent::HookEvents>();
  events->Attach(service.get());
  service->Start();
  Check(WaitUntil([&] { return service->loaded(); }), "the service loads");
  w.Start();
  const OutcomePtr run = w.Run(w.Command("hold", {"0"}));
  Check(WaitUntil([&] { return w.Started() == 1; }), "a program runs");
  events->Detach(service.get());  // where the hooks' processes are stopped
  Check(WaitUntil([&] { return w.Has("termed"); }, base::Seconds(10)), "stopping the hooks stops the programs too");
  Check(!run->done, "and no one is called");
  const OutcomePtr after = w.Run(w.Command("hold", {"1"}));
  Check(WaitUntil([&] { return after->done; }) && after->result.skipped == "the browser is quitting", "and nothing more starts");
  events.reset();
  service.reset();
  base::ThreadPoolInstance::Get()->FlushForTesting();
}

// ---- The limits of each kind ----

void CommandsFourAtOnce() {
  World w;
  if (!w.clean()) return;
  w.Blocker("hold");
  w.Start();
  std::vector<OutcomePtr> outcomes;
  for (int i = 1; i <= 20; ++i) outcomes.push_back(w.Run(w.Command("hold", {base::NumberToString(i)})));
  Check(WaitUntil([&] { return w.Started() == 4; }), "four run");
  Settle(base::Milliseconds(600));
  Check(w.Started() == 4, "and only four: the fifth waits");
  Check(PlacesHeld() == 20, "the runner holds twenty places, no more: four that run and sixteen that wait");
  bool any_done = false;
  for (const OutcomePtr& outcome : outcomes) any_done = any_done || outcome->done;
  Check(!any_done, "the twenty are four that run and sixteen that wait: nobody is answered yet");
  const OutcomePtr seventeenth = w.Run(w.Command("hold", {"21"}));
  Check(WaitUntil([&] { return seventeenth->done; }), "the 17th that waits is answered at once");
  CheckEq(seventeenth->result.skipped, "too many programs are waiting", "it is refused with a notice");
  Check(!seventeenth->result.started && w.Started() == 4, "and does not run");
  w.Release();
  Check(WaitUntil([&] {
          for (const OutcomePtr& outcome : outcomes) {
            if (!outcome->done) return false;
          }
          return true;
        }),
        "when they are let go, all twenty are answered");
  bool all_ok = true;
  for (const OutcomePtr& outcome : outcomes) all_ok = all_ok && outcome->result.ok();
  Check(all_ok && w.Started() == 20, "each ran, and the refused one did not");
  Check(WaitUntil([] { return PlacesHeld() == 0; }, base::Seconds(10)), "and when they are answered, every place is free");
  int most = 0;
  for (const std::string& line : Lines(base::FilePath(w.out("counts")))) {
    int count = 0;
    base::StringToInt(base::TrimWhitespaceASCII(line, base::TRIM_ALL), &count);
    most = std::max(most, count);
  }
  Check(most == 4, "never more than four at once: " + base::NumberToString(most));
  Check(w.reports.size() == 20, "twenty runs are reported, not twenty-one");
}

void ProvidersOneAtATime() {
  World w;
  if (!w.clean()) return;
  w.Blocker("hold");
  w.Start();
  auto query = [&](const std::string& provider, const std::string& number) {
    ScriptRequest request = w.Request(ScriptKind::kProvider, provider, "scripts/hold", {provider + number});
    request.timeout = base::Seconds(10);
    return w.Run(request);
  };
  const OutcomePtr a1 = query("a", "1");
  Check(WaitUntil([&] { return w.Has("started.a1"); }), "a provider's first query runs");
  const OutcomePtr a2 = query("a", "2");
  Settle(base::Milliseconds(500));
  Check(!a2->done && !w.Has("started.a2"), "its second waits: one at a time for each provider");
  const OutcomePtr a3 = query("a", "3");
  Check(WaitUntil([&] { return a2->done; }), "a new query takes the place of the one waiting");
  CheckEq(a2->result.skipped, "a newer query took its place", "and the old one is told");
  Check(!a3->done && !w.Has("started.a3"), "the new one waits");
  const OutcomePtr b1 = query("b", "1");
  Check(WaitUntil([&] { return w.Has("started.b1"); }), "another provider runs beside it: two in all");
  const OutcomePtr c1 = query("c", "1");
  Settle(base::Milliseconds(500));
  Check(!c1->done && !w.Has("started.c1"), "a third waits: two providers at once in all");
  int most_providers = 0;
  for (const std::string& line : Lines(base::FilePath(w.out("counts")))) {
    int count = 0;
    base::StringToInt(base::TrimWhitespaceASCII(line, base::TRIM_ALL), &count);
    most_providers = std::max(most_providers, count);
  }
  Check(most_providers == 2, "two providers at once, never three: " + base::NumberToString(most_providers));

  // Commands have their own count: four of them run while two providers do.
  w.Script("job", "touch '" + w.out("started.") + "'$1\nwhile [ ! -e '" + w.out("release") + "' ]; do sleep 0.05; done");
  for (int i = 0; i < 4; ++i) w.Run(w.Command("job", {"job" + base::NumberToString(i)}));
  Check(WaitUntil([&] { return w.Has("started.job0") && w.Has("started.job3"); }), "two providers running leave the commands free");

  w.Release();
  Check(WaitUntil([&] { return a1->done && a3->done && b1->done && c1->done; }, base::Seconds(20)), "when they end, the rest run");
  Check(a3->result.ok() && c1->result.ok() && w.Has("started.a3") && w.Has("started.c1"), "the newest query of a, and the third provider");
  Check(!w.Has("started.a2"), "and the replaced query never ran");
}

// A provider that waits for its own earlier query does not hold up another provider that is waiting for room.
void ABlockedProviderDoesNotHoldUpAnotherOne() {
  World w;
  if (!w.clean()) return;
  w.Hold("hold");
  w.Start();
  auto query = [&](const std::string& provider, const std::string& tag) {
    ScriptRequest request = w.Request(ScriptKind::kProvider, provider, "scripts/hold", {tag});
    request.timeout = base::Seconds(10);
    return w.Run(request);
  };
  const OutcomePtr a1 = query("a", "a1");
  const OutcomePtr b1 = query("b", "b1");
  Check(WaitUntil([&] { return w.Has("started.a1") && w.Has("started.b1"); }), "two providers run");
  const OutcomePtr a2 = query("a", "a2");  // waits for a1: one at a time for each provider
  const OutcomePtr c1 = query("c", "c1");  // waits for room: two providers at once
  Settle(base::Milliseconds(500));
  Check(!w.Has("started.a2") && !w.Has("started.c1"), "the other two wait");
  w.ReleaseOne("b1");
  Check(WaitUntil([&] { return w.Has("started.c1"); }), "when b ends, c starts: a2 came first but is waiting for a1, not for room");
  Settle(base::Milliseconds(500));
  Check(!w.Has("started.a2"), "and a2 still waits for a1");
  w.ReleaseOne("a1");
  Check(WaitUntil([&] { return w.Has("started.a2"); }), "when a1 ends, a2 starts");
  w.ReleaseOne("c1");
  w.ReleaseOne("a2");
  Check(WaitUntil([&] { return a1->done && a2->done && b1->done && c1->done; }, base::Seconds(20)), "all four are answered");
  Check(a1->result.ok() && a2->result.ok() && b1->result.ok() && c1->result.ok(), "and ran");
}

// A program that cannot be started gives its place back, and is told as a failure.
void AProgramThatCannotBeStartedGivesItsPlaceBack() {
  World w;
  if (!w.clean()) return;
  // A script that sh can parse (its first line is a comment to it), whose interpreter is not there: it parses, and cannot be run.
  w.Put(w.Scripts().AppendASCII("nointerpreter"), "#!/nonexistent/interpreter\necho hi\n", 0755, /*shell=*/true);
  w.Script("fine", "echo ok");
  w.Start();
  // More failures than the four commands that may run at once: each one must give its place back.
  for (int i = 0; i < 6; ++i) {
    const ScriptResult result = w.RunAndWait(w.Command("nointerpreter"));
    // macOS cannot make the process (not started); Linux makes it and the interpreter is not there (exit 127).
    Check(result.skipped.empty() && !result.ok() && result.run.failed(), "a program whose interpreter is not there fails: " + result.FailureText(ScriptKind::kCommand));
    Check(!result.FailureText(ScriptKind::kCommand).empty(), "with something to say");
  }
  Check(w.reports.size() == 6 && w.reports.back().run.failed(), "and each is reported as a run");
  std::vector<OutcomePtr> good;
  for (int i = 0; i < 6; ++i) good.push_back(w.Run(w.Command("fine")));
  Check(WaitUntil([&] {
          for (const OutcomePtr& outcome : good) {
            if (!outcome->done) return false;
          }
          return true;
        }),
        "six more are answered: the places were given back");
  bool all_ok = true;
  for (const OutcomePtr& outcome : good) all_ok = all_ok && outcome->result.ok();
  Check(all_ok, "and all ran");
}

// The queue of Live Folder runs holds 64.
void TheLiveFolderQueueHoldsSixtyFour() {
  World w;
  if (!w.clean()) return;
  w.Hold("hold");
  w.Start();
  std::vector<OutcomePtr> runs;
  auto folder = [&](int number) { return w.Run(w.Request(ScriptKind::kLiveFolder, "user.f" + base::NumberToString(number), "scripts/hold", {"f" + base::NumberToString(number)})); };
  runs.push_back(folder(0));
  Check(WaitUntil([&] { return w.Has("started.f0"); }), "one Live Folder runs");
  for (int i = 1; i <= 64; ++i) runs.push_back(folder(i));
  const OutcomePtr extra = folder(65);
  Check(WaitUntil([&] { return extra->done; }), "the 65th that waits is answered at once");
  CheckEq(extra->result.skipped, "too many Live Folder refreshes are waiting", "it is refused with a notice");
  Settle(base::Milliseconds(500));
  bool any_done = false;
  for (const OutcomePtr& outcome : runs) any_done = any_done || outcome->done;
  Check(!any_done && w.Started() == 1, "the 64 before it are kept, and wait");
}

void LiveFoldersAndWidgets() {
  World w;
  if (!w.clean()) return;
  w.Blocker("hold");
  w.Script("tick", "touch '" + w.out("started.") + "'$1\nwhile [ ! -e '" + w.out("release") + "' ]; do sleep 0.05; done");
  w.Start();
  std::vector<OutcomePtr> folders;
  for (int i = 0; i < 3; ++i) folders.push_back(w.Run(w.Request(ScriptKind::kLiveFolder, "user.f" + base::NumberToString(i), "scripts/hold", {"f" + base::NumberToString(i)})));
  Check(WaitUntil([&] { return w.Started() == 1; }), "one Live Folder runs");
  Settle(base::Milliseconds(500));
  Check(w.Started() == 1 && !folders[1]->done && !folders[2]->done, "and the others queue");

  // Two widgets run; the next tick is skipped, not queued.
  std::vector<OutcomePtr> widgets;
  for (int i = 0; i < 2; ++i) widgets.push_back(w.Run(w.Request(ScriptKind::kWidget, "user.w" + base::NumberToString(i), "scripts/tick", {"w" + base::NumberToString(i)})));
  Check(WaitUntil([&] { return w.Has("started.w0") && w.Has("started.w1"); }), "two widgets run");
  const OutcomePtr third = w.Run(w.Request(ScriptKind::kWidget, "user.w2", "scripts/tick", {"w2"}));
  Check(WaitUntil([&] { return third->done; }), "the third is answered at once");
  CheckEq(third->result.skipped, "two widgets are running already, so this tick is skipped", "it is skipped");
  Settle(base::Milliseconds(500));
  w.Release();
  Check(WaitUntil([&] { return folders[0]->done && folders[1]->done && folders[2]->done && widgets[0]->done && widgets[1]->done; }, base::Seconds(20)), "when they end, all that were not skipped run");
  Check(!w.Has("started.w2") && w.Has("started.f2"), "the skipped tick never ran and the queued Live Folders did");
  int most = 0;
  for (const std::string& line : Lines(base::FilePath(w.out("counts")))) {
    int count = 0;
    base::StringToInt(base::TrimWhitespaceASCII(line, base::TRIM_ALL), &count);
    most = std::max(most, count);
  }
  Check(most == 1, "the Live Folders were never two at once");
}

// ---- config-status.json ----

void TheStatus() {
  World w;
  if (!w.clean()) return;
  w.Script("fine", "echo ok");
  w.Script("fail", "echo boom >&2\necho and-then >&2\nexit 3");
  w.Script("big", "head -c 70000 /dev/zero | tr '\\0' o");
  ConfigServiceOptions options;
  options.config_folder = w.Config();
  options.status_file = w.StatusFile();
  options.debounce = base::Milliseconds(100);
  auto service = std::make_unique<ConfigService>(options);
  service->Start();
  Check(WaitUntil([&] { return service->loaded(); }), "the service loads");
  ScriptRunner::Get().Attach(service.get(), World::Quick());
  ScriptRunner::Get().SetAllowed(true);
  Check(WaitUntil([&] { return base::PathExists(w.StatusFile()); }), "the status is written");
  Check(Read(w.StatusFile()).find("\"programs\"") == std::string::npos, "nothing declares a program: no `programs` key");

  // Declares exactly these programs: every kind is told, so that a kind the list has none of is emptied. The live_folder ones are told last.
  auto declare_only = [&](const std::vector<config::ProgramEntry>& programs) {
    for (const char* kind : {"command", "provider", "live_folder"}) service->SetDeclaredProgramsOfKind(kind, programs);
  };

  // The full path a run of scripts/<name> is made from, as whoever declares the entry finds it (the same check the runner makes).
  auto resolved_of = [&](const std::string& name) { return crescent::HookPathText(crescent::CheckProgram(w.Config(), w.Declared(), "scripts/" + name).path); };
  auto entry = [&](const char* kind, const char* id, const char* file, const char* program, const char* skipped = "") {
    config::ProgramEntry declared;
    declared.kind = kind;
    declared.id = id;
    declared.file = file;
    declared.program = program;
    declared.resolved = resolved_of(std::string(program).substr(std::string("scripts/").size()));
    declared.skipped = skipped;
    return declared;
  };
  declare_only({entry("command", "user.fine", "commands.jsonc", "scripts/fine"), entry("command", "user.fail", "commands.jsonc", "scripts/fail"),
                entry("provider", "user.big", "commands.jsonc", "scripts/big"),
                entry("live_folder", "user.feed", "live-folders.toml", "scripts/feed", "Turn on Run my programs in Settings > Advanced")});
  Check(WaitUntil([&] { return Read(w.StatusFile()).find("user.feed") != std::string::npos; }), "the declared programs are written");
  std::optional<base::DictValue> status = StatusOf(w);
  const base::ListValue* listed = status ? status->FindList("programs") : nullptr;
  Check(listed && listed->size() == 4, "one item for each declared program");
  const base::DictValue* fine = status ? Program(*status, "user.fine") : nullptr;
  Check(fine && *fine->FindString("kind") == "command" && *fine->FindString("file") == "commands.jsonc" && *fine->FindString("program") == "scripts/fine" &&
            !fine->Find("skipped") && !fine->Find("lastRun"),
        "kind, id, file and program; nothing else before it has run");
  const base::DictValue* feed = status ? Program(*status, "user.feed") : nullptr;
  Check(feed && feed->FindString("skipped") && *feed->FindString("skipped") == "Turn on Run my programs in Settings > Advanced" && *feed->FindString("kind") == "live_folder",
        "and why one is skipped");

  // What each run leaves.
  Check(w.RunAndWait(w.Command("fine")).ok(), "a command runs");
  Check(w.RunAndWait(w.Command("fail")).run.code == 3, "another fails");
  Check(w.RunAndWait(w.Request(ScriptKind::kProvider, "user.big", "scripts/big")).over_limit, "a provider prints too much");
  Check(WaitUntil([&] {
          const std::optional<base::DictValue> now = StatusOf(w);
          const base::DictValue* big = now ? Program(*now, "user.big") : nullptr;
          return big && big->Find("lastRun");
        }),
        "the last runs are written");
  status = StatusOf(w);
  fine = status ? Program(*status, "user.fine") : nullptr;
  const base::DictValue* fine_run = fine ? fine->FindDict("lastRun") : nullptr;
  Check(fine_run && fine_run->FindInt("exit") == 0 && fine_run->FindString("time") && !fine_run->FindString("time")->empty() && *fine_run->FindString("stderr") == "",
        "a run that worked: the time and exit 0");
  const base::DictValue* fail = status ? Program(*status, "user.fail") : nullptr;
  const base::DictValue* fail_run = fail ? fail->FindDict("lastRun") : nullptr;
  Check(fail_run && fail_run->FindInt("exit") == 3 && *fail_run->FindString("stderr") == "and-then", "a failure: its exit and the last line of stderr");
  const base::DictValue* big = status ? Program(*status, "user.big") : nullptr;
  const base::DictValue* big_run = big ? big->FindDict("lastRun") : nullptr;
  Check(big_run && big_run->FindString("exit") && *big_run->FindString("exit") == "printed more than 64 KiB", "too much output is told in words");
  Check(status && Program(*status, "user.feed") && !Program(*status, "user.feed")->Find("lastRun"), "a program that never ran has none");

  // A run of a program nobody declared waits until it is.
  w.Script("later", "echo later");
  Check(w.RunAndWait(w.Command("later")).ok(), "an undeclared program runs");
  declare_only({entry("command", "user.later", "commands.jsonc", "scripts/later")});
  Check(WaitUntil([&] {
          const std::optional<base::DictValue> now = StatusOf(w);
          const base::DictValue* later = now ? Program(*now, "user.later") : nullptr;
          return later && later->Find("lastRun") && now->FindList("programs")->size() == 1;
        }),
        "and its run is shown once it is declared");

  // A run belongs to the entry that names the program that ran: the same kind, id, file and the same file on the disk. When a local/ file declares the same id with another program, the
  // shared entry's run is not shown on it (nor on an entry of the same file that names another program).
  auto shown = [&](const char* id, const char* file, const char* program) {
    config::ProgramEntry declared = entry("command", id, file, program);
    declare_only({declared});
    std::optional<base::DictValue> now;
    Check(WaitUntil([&] {
            now = StatusOf(w);
            const base::DictValue* item = now ? Program(*now, id) : nullptr;
            return item && item->FindString("file") && *item->FindString("file") == file && item->FindString("program") && *item->FindString("program") == program;
          }),
          std::string("the entry is written: ") + file + " " + program);
    const base::DictValue* item = now ? Program(*now, id) : nullptr;
    return item && item->Find("lastRun") != nullptr;
  };
  Check(shown("user.fine", "commands.jsonc", "scripts/fine"), "the entry that names the program that ran shows the run");
  Check(!shown("user.fine", "local/commands.jsonc", "scripts/fine"), "the same program declared in another file does not");
  Check(!shown("user.fine", "commands.jsonc", "scripts/fail"), "nor does another program of the same file and id");
  Check(!shown("user.fine", "local/commands.jsonc", "scripts/other"), "nor a local/ entry that replaces it with another program");
  Check(shown("user.fine", "commands.jsonc", "scripts/fine"), "and the first one shows it again");
  config::ProgramEntry moved = entry("command", "user.fine", "commands.jsonc", "scripts/fine");
  moved.resolved += "-elsewhere";
  declare_only({moved});
  Check(WaitUntil([&] {
          const std::optional<base::DictValue> now = StatusOf(w);
          const base::DictValue* item = now ? Program(*now, "user.fine") : nullptr;
          return item && !item->Find("lastRun");
        }),
        "an entry that names the same text but resolves to another file shows no run");
  declare_only({});
  Check(WaitUntil([&] { return Read(w.StatusFile()).find("\"programs\"") == std::string::npos; }), "an empty list takes the key out again");
  ScriptRunner::Get().Detach(service.get());
  service.reset();
  base::ThreadPoolInstance::Get()->FlushForTesting();
}

void TheCoreAgrees() {
  // The limits the runner applies are the core's.
  Check(config::LimitsFor(ScriptKind::kCommand).at_once == 4 && config::LimitsFor(ScriptKind::kCommand).waiting == 16, "four at once, sixteen waiting");
  Check(config::LimitsFor(ScriptKind::kProvider).keep_head && config::LimitsFor(ScriptKind::kProvider).at_once_all == 2, "providers keep the head, two at once");
  World w;
  if (!w.clean()) return;
  w.Script("hello", "echo hi");
  const crescent::ProgramCheck good = crescent::CheckProgram(w.Config(), w.Declared(), "scripts/hello");
  Check(good.skipped.empty() && good.path.BaseName().value() == "hello", "a program can be asked about without running it");
  base::SetPosixFilePermissions(w.Scripts().AppendASCII("hello"), 0777);
  CheckEq(crescent::CheckProgram(w.Config(), w.Declared(), "scripts/hello").skipped, "others can write to it (chmod go-w)", "with the reason a person is shown");
  base::SetPosixFilePermissions(w.Scripts().AppendASCII("hello"), 0755);
  base::SetPosixFilePermissions(w.Declared(), 0666);
  CheckEq(crescent::CheckProgram(w.Config(), w.Declared(), "scripts/hello").skipped, "commands.jsonc can be changed by other users of this computer, so its programs do not run",
          "and for the file that declares it");
}

#endif  // BUILDFLAG(IS_POSIX)

}  // namespace

int main(int argc, char** argv) {
#if BUILDFLAG(IS_POSIX)
  signal(SIGPIPE, SIG_IGN);  // as the browser does
#endif
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(600));
    fprintf(stderr, "FAIL the smoke did not finish in 600 seconds (a hang)\n");
    fflush(stderr);
    _exit(3);
  }).detach();
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  TestTimeouts::Initialize();
  base::test::TaskEnvironment task_environment;
#if BUILDFLAG(IS_POSIX)
  // Before anything has set it: the browser's runner is off.
  Check(!ScriptRunner::Get().allowed(), "off until it is turned on");
  TheSwitch();
  TheSwitchTurnedOffWhileTheFilesAreChecked();
  NotStartedRunner();
  WhatIsSkipped();
  TheDeclaringFile();
  WhatIsNamed();
  WhatAProgramIsGiven();
  SecretsOfAnEntry();
  ASecretChangedAtTheLastMoment();
  OutputIsBounded();
  TheLimitEndsTheRunNotTheTime();
  TheTimeLimit();
  TheKillReachesTheRestOfTheGroup();
  CancelEndsARun();
  AStoppedProviderStaysOneOfTheTwo();
  AStoppedProviderWithNothingLeftGivesItsPlaceBackAtOnce();
  AQuitStopsPrograms();
  AQuitKillsWhatIgnoresTerm();
  AQuitDoesNotLoseAGroupWhoseLeaderEndsAtTerm();
  AQuitBetweenTheLookAndTheReapIsNotLost();
  KillLeftoversKillsAndReaps();
  AStartAfterAQuitKeepsTheOldPlaces();
  AnAttachmentThatWasReplacedIsGone();
  AnEndThatCannotBeReadFreesThePlace();
  TheTimeIsTakenWhenTheEndIsSeen();
  TheHooksQuitStopsThemToo();
  CommandsFourAtOnce();
  ProvidersOneAtATime();
  ABlockedProviderDoesNotHoldUpAnotherOne();
  AProgramThatCannotBeStartedGivesItsPlaceBack();
  TheLiveFolderQueueHoldsSixtyFour();
  LiveFoldersAndWidgets();
  TheStatus();
  AFolderLinkPointedElsewhereBetweenTwoRuns();
  TheCoreAgrees();
#else
  // Programs do not run here yet: every request is answered with why. The runner is started first, so that the answer is the platform's and not "cannot run here".
  ScriptRunner::Get().Start(base::FilePath(), base::DoNothing());
  ScriptRunner::Get().SetAllowed(true);
  bool done = false;
  ScriptResult answer;
  ScriptRequest request;
  request.argv = {"C:\\Windows\\System32\\cmd.exe"};
  ScriptRunner::Get().Run(std::move(request), base::BindLambdaForTesting([&](ScriptResult result) {
                            answer = std::move(result);
                            done = true;
                          }));
  base::RunLoop loop;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), base::Seconds(1));
  loop.Run();
  Check(done && answer.skipped == "programs run on macOS and Linux for now" && !answer.started, "programs run on macOS and Linux for now");
#endif
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
