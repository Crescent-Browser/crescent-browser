// Copyright 2026 Crescent Authors. MIT License.
// The steps of commands.jsonc's entries (crescent/command_actions.h), with a fake window and a fake program runner, on mock time. No program of an entry is started and
// the person's folders are not touched: the window is a list of what it was asked to do, and a program is a number of seconds and an exit code. Only the tests of what an
// `open` path is write files, in a temporary folder (and run /bin/chmod to give one an access list).
//
//   * the steps run in order, each on a task of its own, and a wait is a wait;
//   * a step that fails stops the chain and nothing is undone; an optional one does not stop it; the notice names the step and says why;
//   * one chain runs in a window at a time; another window and a plain entry are not held up;
//   * the whole chain stops after 120 seconds, and so does the program it waits for;
//   * a program is filled from the window as it is when its step runs, and a filled path is checked again (an empty {title} cannot make `..`);
//   * `notify`, `wait: false`, `timeout`, the id and the declaring file the runner is given;
//   * what is refused before anything starts: a private window, a page that is not one of the entry's sites, programs that are off, a place this computer lacks, text that
//     is missing, a step that is gone;
//   * a window that has gone or is closing ends its chain with no notice, while a program or a path is waited for;
//   * an `open` path that would start a program (by its name, its mode, or on macOS what the system says it is) needs Run my programs, a normal window, and the
//     ownership rules of a program, for it and for the file that declares it;
//   * an app in a system app folder opens without the folders above it being looked at, however the path writes that folder (Calculator and Safari are looked at for
//     real, not opened); ~/Applications and the home above it are looked at like any folder;
//   * on macOS a Finder alias is held to the rules for what it points at, and a location file may only name a web page or a mail address;
//   * a notice about a path or a program that was refused says why before it names it, with long paths shortened, and behind a link or an alias it says what is
//     pointed at;
//   * a chain with such a path is refused before its first step;
//   * a provider is not run without a row of its list (command_providers_smoke runs rows), and a step that names one is refused;
//   * a command of the registry followed by an open (split.create, then a page): the open is told it follows a command, and only the open right after it.
// Each test ends with the number of checks and failures, as the other smokes do.
#include <stdio.h>
#include <stdlib.h>

#include "build/build_config.h"

#if BUILDFLAG(IS_POSIX)
#include <unistd.h>
#endif

#if BUILDFLAG(IS_MAC)
#include <CoreFoundation/CoreFoundation.h>
#endif

#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/i18n/icu_util.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/time/time.h"
#include "crescent/command_actions.h"
#include "crescent/command_file_entries.h"
#include "crescent/script_runner.h"
#include "url/gurl.h"
#include <native/core/config/commands_map.h>
#include <native/core/config/jsonc.h>
#include <native/core/config/program_rules.h>

#if BUILDFLAG(IS_MAC)
#include "base/apple/scoped_cftyperef.h"
#include "crescent/command_path_mac.h"
#endif

namespace {

using crescent::CommandActions;
using crescent::CommandActionsHost;
using crescent::CommandOpenRequest;
using crescent::CommandPathAsked;
using crescent::CommandPathFacts;
using crescent::CommandRunOutcome;
using crescent::CommandRunRequest;
using crescent::CommandWindowFacts;
using crescent::ScriptRequest;
using crescent::ScriptResult;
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

std::string Joined(const std::vector<std::string>& lines) {
  std::string out;
  for (const std::string& line : lines) out += (out.empty() ? "" : " | ") + line;
  return out;
}

// What a fake program does: how long it runs and how it ends. `never` runs for ten minutes.
struct FakeProgram {
  int exit_code = 0;
  base::TimeDelta takes;
  std::string not_started;  // when set, the runner refuses it with this sentence
};

class FakeHost final : public CommandActionsHost {
 public:
  uint64_t window = 1;
  CommandWindowFacts facts;
  std::vector<config::CommandEntry> entries;
  config::CommandContext places;
  std::string programs_refusal;
  std::map<std::string, FakeProgram> programs;       // by argv[0]
  std::map<std::string, std::string> command_fails;  // registry id -> the words that follow it
  std::map<std::string, std::string> open_fails;     // what is opened (address or path) -> why not
  std::vector<std::string> log;                      // what the window was asked to do, in order
  std::vector<std::string> notices;
  std::vector<ScriptRequest> requests;
  std::vector<uint64_t> cancelled;
  uint64_t last_run = 0;
  bool hold_opens = false;  // an open is answered only when the test answers it, as the real one is while the system opens a path
  std::vector<base::OnceCallback<void(std::string)>> held_opens;
  std::optional<GURL> page_after_split;  // the active tab's address once split.create has made its pane
  base::FilePath config_folder{"/srv/config"};
  std::vector<std::vector<CommandPathAsked>> looked;  // what was asked to be looked at before a chain's first step
  bool hold_looks = false;                          // the look is answered only when the test answers it, as the real one is from another thread
  std::vector<base::OnceClosure> held_looks;
  std::vector<std::string> opened_from;  // for each path that was opened: the file that declares it

  FakeHost() {
    facts.page = GURL("https://user:pw@example.com/p?q=1#frag");
    facts.title = "Hello";
    facts.space = "Work";
    places.home = "/srv/home";
    places.downloads = "/srv/home/Downloads";
    places.documents = "/srv/home/Documents";
    places.desktop = "/srv/home/Desktop";
    places.config_folder = "/srv/config";
    places.paths = {{"docs", "/srv/docs"}};
  }

  uint64_t WindowId() const override { return window; }
  CommandWindowFacts Facts() const override { return facts; }
  const std::vector<config::CommandEntry>& Entries() const override { return entries; }
  config::CommandContext Places() const override { return places; }
  base::FilePath DeclaredIn(const std::string& file) const override { return config_folder.AppendASCII(file); }
  std::string ProgramsRefusal() const override { return programs_refusal; }

  std::string SwitchMode(const std::string& id) override {
    log.push_back("mode " + id);
    return id == "gone" ? "there is no mode gone" : std::string();
  }
  std::string RunCommand(const std::string& id) override {
    if (!facts.alive) return "cannot run: the window is closed";
    log.push_back("command " + id);
    if (id == "split.create" && page_after_split) facts.page = *page_after_split;
    const auto fails = command_fails.find(id);
    if (fails != command_fails.end()) return fails->second;
    if (id == "split.create") split_made_ = true;
    return std::string();
  }

  void Open(const CommandOpenRequest& request, base::OnceCallback<void(std::string)> done) override {
    if (!facts.alive) {
      std::move(done).Run("the window is closed");
      return;
    }
    if (!request.path.empty()) opened_from.push_back(request.file);
    const std::string what = request.path.empty() ? request.url.spec() : request.path;
    std::string line = "open " + what + " in=" + (request.in == config::OpenIn::kTab          ? "tab"
                                                  : request.in == config::OpenIn::kBackground ? "background"
                                                  : request.in == config::OpenIn::kSplit      ? "split"
                                                                                              : "window");
    if (request.in_set) line += " written";
    if (!request.space.empty()) line += " space=" + request.space;
    if (request.after_command) line += " after_command";
    if (request.destination != crescent::CommandBarDestination::kDefault) line += " destination=" + base::NumberToString(static_cast<int>(request.destination));
    log.push_back(line);
    std::string reason;
    const auto fails = open_fails.find(what);
    if (fails != open_fails.end()) reason = fails->second;
    // The real window cannot make a split of a tab that is already one.
    if (request.in == config::OpenIn::kSplit && split_made_) reason = "a split cannot be made here: the tab is pinned or already split";
    if (hold_opens) {
      held_opens.push_back(std::move(done));
      return;
    }
    std::move(done).Run(reason);
  }

  void LookAtPaths(std::vector<CommandPathAsked> paths, base::OnceCallback<void(std::vector<CommandPathFacts>)> done) override {
    looked.push_back(paths);
    base::OnceClosure answer = base::BindOnce(std::move(done), crescent::LookAtCommandPaths(paths, config_folder));
    if (hold_looks) {
      held_looks.push_back(std::move(answer));
      return;
    }
    std::move(answer).Run();
  }

  uint64_t RunProgram(ScriptRequest request, base::OnceCallback<void(ScriptResult)> done) override {
    std::string line = "run";
    for (const std::string& argument : request.argv) line += " " + argument;
    log.push_back(line);
    requests.push_back(request);
    const uint64_t run = ++last_run;
    const auto found = programs.find(request.argv.empty() ? std::string() : request.argv.front());
    const FakeProgram program = found == programs.end() ? FakeProgram() : found->second;
    ScriptResult result;
    if (!program.not_started.empty()) {
      result.skipped = program.not_started;
    } else {
      result.started = true;
      result.run.outcome = config::HookRun::Outcome::kExited;
      result.run.code = program.exit_code;
    }
    // The answer comes later, on a task of its own, as the runner's does; a run that was cancelled still answers, which the chain must not mind.
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce([](base::OnceCallback<void(ScriptResult)> reply, ScriptResult ended) { std::move(reply).Run(std::move(ended)); }, std::move(done), std::move(result)),
        program.takes);
    return run;
  }

  void CancelProgram(uint64_t run) override {
    cancelled.push_back(run);
    log.push_back("cancel " + base::NumberToString(run));
  }

  void ShowNotice(const std::u16string& text) override { notices.push_back(base::UTF16ToUTF8(text)); }

 private:
  bool split_made_ = false;
};

std::vector<config::CommandEntry> EntriesOf(const std::string& jsonc) {
  const config::ParseResult parsed = config::ParseJsonc(jsonc);
  Check(parsed.ok, "the test entries parse");
  const config::CommandsResolved resolved = config::ResolveCommands(parsed.value);
  Check(resolved.warnings.empty(), "the test entries are good: " + (resolved.warnings.empty() ? std::string() : resolved.warnings.front()));
  return resolved.entries;
}

const config::CommandEntry* Entry(const std::vector<config::CommandEntry>& entries, const std::string& id) {
  for (const config::CommandEntry& entry : entries) {
    if (entry.id == id) return &entry;
  }
  return nullptr;
}

std::shared_ptr<FakeHost> HostWith(const std::string& jsonc) {
  auto host = std::make_shared<FakeHost>();
  host->entries = EntriesOf(jsonc);
  return host;
}

// Starts `id` in `host`. The outcome, when the run ends, is put in `*outcome` and `*ended` is set.
std::string Start(CommandActions& actions, const std::shared_ptr<FakeHost>& host, const std::string& id, CommandRunOutcome* outcome = nullptr, bool* ended = nullptr,
                  const std::u16string& text = u"", crescent::CommandBarDestination destination = crescent::CommandBarDestination::kDefault) {
  const config::CommandEntry* entry = Entry(host->entries, id);
  if (!entry) {
    Check(false, "the test names an entry that is not there: " + id);
    return "no such entry";
  }
  CommandRunRequest request;
  request.entry = *entry;
  request.text = text;
  request.destination = destination;
  return actions.Run(host, std::move(request), base::BindLambdaForTesting([outcome, ended](CommandRunOutcome result) {
                       if (outcome) *outcome = result;
                       if (ended) *ended = true;
                     }));
}

// Which file declares a program, or a path that would start one, is what its owner check looks at. In a chain that is the file of the entry that holds the step: a chain
// of commands.jsonc may name an entry of local/commands.jsonc, and the other way round.
void EachStepKnowsTheFileThatDeclaresIt(base::test::TaskEnvironment& env) {
  CommandActions actions;
  auto host = HostWith(R"({"commands": [
    {"id": "user.chain", "title": "Chain", "steps": ["user.mine", {"run": ["scripts/own"]}, {"open": {"path": "{path:docs}/own"}}, "user.path"]},
    {"id": "user.mine", "title": "Mine", "run": ["scripts/mine"]},
    {"id": "user.path", "title": "Path", "open": {"path": "{path:docs}/mine"}}]})");
  for (config::CommandEntry& entry : host->entries) entry.local = entry.id != "user.chain";  // as config::CombineCommandFiles marks the entries of local/commands.jsonc
  CommandRunOutcome outcome;
  bool ended = false;
  Check(Start(actions, host, "user.chain", &outcome, &ended).empty(), "a chain with steps of both files starts");
  env.FastForwardBy(base::Seconds(1));
  Check(ended && outcome.ok, "and ends well: " + outcome.reason);
  std::vector<std::string> declared;
  for (const ScriptRequest& request : host->requests) declared.push_back(request.id + " " + request.declared_in.AsUTF8Unsafe());
  Check(declared == std::vector<std::string>{"user.mine /srv/config/local/commands.jsonc", "user.chain /srv/config/commands.jsonc"}, "each program has its own entry's file: " + Joined(declared));
  std::vector<std::string> looked;
  for (const std::vector<CommandPathAsked>& paths : host->looked) {
    for (const CommandPathAsked& asked : paths) looked.push_back(asked.path.AsUTF8Unsafe() + " " + asked.file);
  }
  Check(looked == std::vector<std::string>{"/srv/docs/own commands.jsonc", "/srv/docs/mine local/commands.jsonc"}, "and so has each path that is looked at: " + Joined(looked));
  Check(host->opened_from == std::vector<std::string>{"commands.jsonc", "local/commands.jsonc"}, "and each that is opened: " + Joined(host->opened_from));
}

// ---- Order, and a task for each step ----

void TheStepsRunInOrderEachOnItsOwnTask(base::test::TaskEnvironment& env) {
  CommandActions actions;
  auto host = HostWith(R"({"commands": [
    {"id": "user.board", "title": "Board", "url": "https://board.example/"},
    {"id": "user.standup", "title": "Standup", "steps": [
      "split.add_left", {"open": "https://a.example/"}, {"run": ["scripts/a", "x"]}, {"wait_ms": 200}, "user.board", {"open": {"url": "https://c.example/", "in": "window"}}]}]})");
  host->programs["scripts/a"] = {0, base::Milliseconds(30), ""};
  CommandRunOutcome outcome;
  bool ended = false;
  const std::string refused = Start(actions, host, "user.standup", &outcome, &ended);
  Check(refused.empty(), "a chain starts: " + refused);
  Check(host->log.size() == 1 && host->log[0] == "command split.add_left" && !ended, "…and Run returns after the first step only: " + Joined(host->log));
  env.RunUntilIdle();
  Check(host->log.size() == 3 && host->log[1] == "open https://a.example/ in=tab after_command" && host->log[2] == "run scripts/a x" && !ended,
        "the next steps are posted tasks, and the program is waited for: " + Joined(host->log));
  env.FastForwardBy(base::Milliseconds(30));
  Check(host->log.size() == 3, "the wait that follows is a wait: nothing is done during it: " + Joined(host->log));
  env.FastForwardBy(base::Milliseconds(199));
  Check(host->log.size() == 3 && !ended, "…199 ms of 200 is not enough");
  env.FastForwardBy(base::Milliseconds(2));
  Check(ended && outcome.ok, "after the wait the rest ran and the chain ended well");
  Check(host->log.size() == 5 && host->log[3] == "open https://board.example/ in=tab" && host->log[4] == "open https://c.example/ in=window written",
        "a step that names an entry opens its page, and `in` is passed on as written: " + Joined(host->log));
  Check(host->notices.empty(), "a good run says nothing");
  Check(actions.running_for_testing() == 0, "nothing is left running");
}

// ---- A failing step ----

void AFailingStepStopsTheChainAndNothingIsUndone(base::test::TaskEnvironment& env) {
  CommandActions actions;
  auto host = HostWith(R"({"commands": [
    {"id": "user.standup", "title": "Standup", "steps": [
      {"open": "https://one.example/"}, {"open": "https://two.example/"}, {"open": "https://three.example/"}, {"run": ["scripts/standup-notes"]}, {"open": "https://never.example/"}]}]})");
  host->programs["scripts/standup-notes"] = {1, base::Milliseconds(10), ""};
  CommandRunOutcome outcome;
  bool ended = false;
  Check(Start(actions, host, "user.standup", &outcome, &ended).empty(), "the chain starts");
  env.FastForwardBy(base::Seconds(1));
  Check(ended && !outcome.ok && outcome.step == 4 && outcome.reason == "scripts/standup-notes exited with 1", "the run ends at step 4: " + outcome.reason);
  Check(host->notices.size() == 1 && host->notices[0] == "Standup stopped at step 4: scripts/standup-notes exited with 1", "the notice names the step and says why: " + Joined(host->notices));
  Check(Joined(host->log).find("never.example") == std::string::npos && Joined(host->log).find("three.example") != std::string::npos, "the steps after it did not run, and the ones before it were not undone: " + Joined(host->log));

  // A command that cannot run now, and an open that cannot open.
  host = HostWith(R"({"commands": [
    {"id": "user.a", "title": "Split Then Page", "steps": ["split.create", {"open": "https://after.example/"}]},
    {"id": "user.b", "title": "Page Then Folder", "steps": [{"open": "https://before.example/"}, {"open": {"path": "{path:docs}"}}, {"open": "https://after.example/"}]}]})");
  host->command_fails["split.create"] = "is not available now";
  Check(Start(actions, host, "user.a", &outcome, &ended).empty(), "…a chain that starts with a command that cannot run");
  ended = false;
  env.FastForwardBy(base::Seconds(1));
  Check(host->notices.size() == 1 && host->notices[0] == "Split Then Page stopped at step 1: split.create is not available now" && host->log.size() == 1,
        "…stops at once and says which command: " + Joined(host->notices));
  host->notices.clear();
  host->open_fails["/srv/docs"] = "/srv/docs is not there";
  ended = false;
  Check(Start(actions, host, "user.b", &outcome, &ended).empty(), "a chain with a folder that is not there starts");
  env.FastForwardBy(base::Seconds(1));
  Check(ended && !outcome.ok && outcome.step == 2 && host->notices.size() == 1 && host->notices[0] == "Page Then Folder stopped at step 2: /srv/docs is not there",
        "…and stops at the folder: " + Joined(host->notices));
  Check(Joined(host->log).find("after.example") == std::string::npos, "…without opening the page after it");

  // A program the runner did not start says so.
  host = HostWith(R"({"commands": [{"id": "user.c", "title": "Skipped", "steps": [{"run": ["scripts/gone"]}]}]})");
  host->programs["scripts/gone"] = {0, base::TimeDelta(), "it is not there"};
  ended = false;
  Check(Start(actions, host, "user.c", &outcome, &ended).empty(), "a chain with a program that cannot start");
  env.FastForwardBy(base::Seconds(1));
  Check(host->notices.size() == 1 && host->notices[0] == "Skipped stopped at step 1: did not run, it is not there: scripts/gone", "…says that it did not run, and why: " + Joined(host->notices));
}

void AnOptionalStepThatFailsDoesNotStopIt(base::test::TaskEnvironment& env) {
  CommandActions actions;
  auto host = HostWith(R"({"commands": [
    {"id": "user.standup", "title": "Standup", "steps": [
      {"command": "sidebar.toggle", "optional": true}, {"run": ["scripts/maybe"], "optional": true}, {"open": "https://still.example/"}]}]})");
  host->command_fails["sidebar.toggle"] = "is not available now";
  host->programs["scripts/maybe"] = {2, base::Milliseconds(5), ""};
  CommandRunOutcome outcome;
  bool ended = false;
  Check(Start(actions, host, "user.standup", &outcome, &ended).empty(), "a chain with optional steps starts");
  env.FastForwardBy(base::Seconds(1));
  Check(ended && outcome.ok && host->notices.empty(), "two optional steps that fail do not stop it, and say nothing");
  Check(Joined(host->log) == "command sidebar.toggle | run scripts/maybe | open https://still.example/ in=tab", "…and the step after them runs: " + Joined(host->log));
}

void AModeStepSwitchesAndAModeThatCannotStopsTheChain(base::test::TaskEnvironment& env) {
  CommandActions actions;
  auto host = HostWith(R"({"commands": [
    {"id": "user.focus", "title": "Focus", "steps": [{"mode": "focus"}, {"mode": "gone"}, {"mode": "off"}]},
    {"id": "user.maybe", "title": "Maybe", "steps": [{"mode": "gone", "optional": true}, {"mode": "off"}]}]})");
  CommandRunOutcome outcome;
  bool ended = false;
  Check(Start(actions, host, "user.focus", &outcome, &ended).empty(), "a chain with mode steps starts");
  env.FastForwardBy(base::Seconds(1));
  Check(ended && !outcome.ok && outcome.step == 2 && Joined(host->log) == "mode focus | mode gone", "a mode that cannot be turned on stops the chain: " + Joined(host->log));
  Check(host->notices.size() == 1 && host->notices[0] == "Focus stopped at step 2: there is no mode gone", "…and says why: " + Joined(host->notices));
  host->log.clear();
  ended = false;
  Check(Start(actions, host, "user.maybe", &outcome, &ended).empty(), "an optional mode step starts");
  env.FastForwardBy(base::Seconds(1));
  Check(ended && outcome.ok && Joined(host->log) == "mode gone | mode off", "…and the chain goes on after it: " + Joined(host->log));
}

// ---- One chain at a time ----

void OneChainRunsInAWindowAtATime(base::test::TaskEnvironment& env) {
  CommandActions actions;
  auto host = HostWith(R"({"commands": [
    {"id": "user.standup", "title": "Standup", "steps": [{"wait_ms": 500}, {"open": "https://slow.example/"}]},
    {"id": "user.other", "title": "Other", "steps": [{"open": "https://other.example/"}]},
    {"id": "user.page", "title": "Page", "open": "https://page.example/"}]})");
  bool first_ended = false;
  CommandRunOutcome first;
  Check(Start(actions, host, "user.standup", &first, &first_ended).empty(), "the first chain starts");
  const std::string second = Start(actions, host, "user.standup");
  Check(second == "Standup is still running" && host->notices.size() == 1 && host->notices[0] == "Standup is still running", "a second request for it says it is still running: " + second);
  const std::string third = Start(actions, host, "user.other");
  Check(third == "Standup is still running", "…and so does a request for another chain, naming the one that runs: " + third);
  Check(Start(actions, host, "user.page").empty(), "an entry that is not a chain is not held up");
  // Another window is not held up either.
  auto elsewhere = HostWith(R"({"commands": [{"id": "user.standup", "title": "Standup", "steps": [{"wait_ms": 100}, {"open": "https://elsewhere.example/"}]}]})");
  elsewhere->window = 2;
  Check(Start(actions, elsewhere, "user.standup").empty(), "a chain in another window starts");
  env.FastForwardBy(base::Seconds(1));
  Check(first_ended && first.ok, "the first chain ended");
  Check(Joined(elsewhere->log) == "open https://elsewhere.example/ in=tab", "…and so did the other window's");
  Check(Start(actions, host, "user.other").empty(), "once it has ended another one can run");
  env.FastForwardBy(base::Seconds(1));
  Check(actions.running_for_testing() == 0, "nothing is left running");
}

// ---- The time limit ----

void TheChainStopsAfterTwoMinutes(base::test::TaskEnvironment& env) {
  CommandActions actions;
  auto host = HostWith(R"({"commands": [
    {"id": "user.hang", "title": "Hang", "steps": [{"open": "https://start.example/"}, {"run": ["scripts/forever"]}, {"open": "https://never.example/"}]}]})");
  host->programs["scripts/forever"] = {0, base::Minutes(10), ""};
  CommandRunOutcome outcome;
  bool ended = false;
  Check(Start(actions, host, "user.hang", &outcome, &ended).empty(), "a chain with a program that does not end starts");
  env.FastForwardBy(base::Seconds(119));
  Check(!ended && host->cancelled.empty(), "119 seconds in, it still runs");
  env.FastForwardBy(base::Seconds(2));
  Check(ended && !outcome.ok && outcome.step == 2 && outcome.reason == "it ran past 120 seconds", "at 120 seconds it stops at the step it was in: " + outcome.reason);
  Check(host->notices.size() == 1 && host->notices[0] == "Hang stopped at step 2: it ran past 120 seconds", "…and says so: " + Joined(host->notices));
  Check(host->cancelled.size() == 1 && host->cancelled[0] == 1, "…and the program it waited for is cancelled");
  env.FastForwardBy(base::Minutes(11));
  Check(Joined(host->log).find("never.example") == std::string::npos && host->notices.size() == 1, "the program's own end, much later, changes nothing");
  Check(actions.running_for_testing() == 0, "nothing is left running");

  // Steps that each end in time, and together do not. A chain has at most 20 steps, and a wait is at most 5 seconds, so waits alone cannot make 120 seconds: ten 5-second
  // waits (50 seconds) and four programs of 20 seconds each (80) are 130, and the page after them is never opened.
  std::string slow;
  for (int i = 0; i < 10; ++i) slow += "{\"wait_ms\": 5000}, ";
  for (int i = 0; i < 4; ++i) slow += "{\"run\": [\"scripts/work\"]}, ";
  host = HostWith("{\"commands\": [{\"id\": \"user.slow\", \"title\": \"Slow\", \"steps\": [" + slow + "{\"open\": \"https://late.example/\"}]}]}");
  host->programs["scripts/work"] = {0, base::Seconds(20), ""};
  ended = false;
  Check(Start(actions, host, "user.slow", &outcome, &ended).empty(), "a chain of ten 5-second waits and four 20-second programs starts");
  env.FastForwardBy(base::Seconds(119));
  Check(!ended && host->requests.size() == 4, "119 seconds in, it is waiting for the fourth program");
  env.FastForwardBy(base::Seconds(11));
  Check(ended && !outcome.ok && outcome.reason == "it ran past 120 seconds" && Joined(host->log).find("late.example") == std::string::npos,
        "it stops after 120 seconds, and the last step does not run: " + outcome.reason);
  Check(host->cancelled.size() == 1 && host->cancelled[0] == 4, "…and the program it was waiting for is cancelled");
  Check(host->notices.size() == 1, "…with one notice");
}

// ---- What a program is given ----

void AProgramIsFilledFromTheWindowWhenItsStepRuns(base::test::TaskEnvironment& env) {
  CommandActions actions;
  auto host = HostWith(R"({"commands": [
    {"id": "user.note", "title": "Note", "run": ["scripts/note", "{url}", "{host}", "{title}", "{space}", "{query}", "{downloads}/n-{title}.md"], "aliases": ["nt"], "timeout": 10, "secrets": ["KEY"]},
    {"id": "user.chain", "title": "Chain", "secrets": ["OTHER"], "steps": [{"wait_ms": 100}, {"run": ["scripts/note", "{title}"]}]}]})");
  CommandRunOutcome outcome;
  bool ended = false;
  Check(Start(actions, host, "user.note", &outcome, &ended, u"typed text").empty(), "a run entry starts");
  env.FastForwardBy(base::Seconds(1));
  Check(host->requests.size() == 1, "one program is started");
  if (host->requests.size() != 1) return;
  const ScriptRequest& request = host->requests[0];
  const std::vector<std::string> want = {"scripts/note", "https://example.com/p?q=1", "example.com", "Hello", "Work", "typed text", "/srv/home/Downloads/n-Hello.md"};
  Check(request.argv == want, "it is filled from the tab (without the user name, password and fragment), the Space, the text and a folder: " + Joined(request.argv));
  Check(request.kind == crescent::ScriptKind::kCommand && request.id == "user.note" && request.declared_in.value() == "/srv/config/commands.jsonc",
        "…as a command, under the entry's id, declared in commands.jsonc");
  Check(request.timeout == base::Seconds(10), "…with the entry's timeout");
  Check(request.secrets == std::vector<std::string>{"KEY"}, "…and the names of its secrets");
  Check(ended && outcome.ok && host->notices.empty(), "…and a good run says nothing");

  // A step of a chain is filled when it runs, from the tab as it is then, and has the command's own time.
  host->requests.clear();
  ended = false;
  Check(Start(actions, host, "user.chain", &outcome, &ended).empty(), "a chain with a run step starts");
  host->facts.title = "Changed during the wait";
  env.FastForwardBy(base::Seconds(1));
  Check(host->requests.size() == 1 && host->requests[0].argv == std::vector<std::string>{"scripts/note", "Changed during the wait"} && host->requests[0].timeout.is_zero() && host->requests[0].id == "user.chain",
        "a run step is filled when it runs, with the command's own time limit, under the chain's id");
  Check(host->requests.size() == 1 && host->requests[0].secrets == std::vector<std::string>{"OTHER"}, "with the names of the chain's secrets, not the entry's before it");

  // A date and a time, in the shapes of 0.6.
  host = HostWith(R"({"commands": [{"id": "user.stamp", "title": "Stamp", "run": ["scripts/stamp", "{date}", "{time}"]}]})");
  Check(Start(actions, host, "user.stamp").empty(), "a run that uses the date and time starts");
  env.FastForwardBy(base::Seconds(1));
  Check(host->requests.size() == 1 && host->requests[0].argv.size() == 3 && host->requests[0].argv[1].size() == 10 && host->requests[0].argv[1][4] == '-' && host->requests[0].argv[1][7] == '-' &&
            host->requests[0].argv[2].size() == 6 && host->requests[0].argv[2].find_first_not_of("0123456789") == std::string::npos,
        "{date} is 2026-12-13 and {time} is 141502: " + (host->requests.empty() ? std::string() : Joined(host->requests[0].argv)));
}

void AFilledPathIsCheckedAgain(base::test::TaskEnvironment& env) {
  CommandActions actions;
  auto host = HostWith(R"({"commands": [
    {"id": "user.save", "title": "Save", "run": ["scripts/save", "{downloads}/..{title}/x"]},
    {"id": "user.chain", "title": "Chain", "steps": [{"run": ["scripts/save", "{title}/notes"]}]}]})");
  // An empty title turns the written `..{title}` into a real `..`.
  host->facts.title = "";
  Check(Start(actions, host, "user.save").empty(), "a run entry starts (it is judged when it runs)");
  env.FastForwardBy(base::Seconds(1));
  Check(host->requests.empty() && host->notices.size() == 1 && host->notices[0].find("Save: argument 1: ") == 0 && host->notices[0].find("..") != std::string::npos,
        "an empty {title} that makes `..` of `{downloads}/..{title}/x` starts nothing, and the notice says which argument: " + Joined(host->notices));
  // The same text with a title that does not do it.
  host->notices.clear();
  host->facts.title = "Notes";
  Check(Start(actions, host, "user.save").empty(), "…with a title that makes no `..`");
  env.FastForwardBy(base::Seconds(1));
  Check(host->requests.size() == 1 && host->requests[0].argv[1] == "/srv/home/Downloads/..Notes/x" && host->notices.empty(), "it runs, with the title in place: " + (host->requests.empty() ? std::string() : Joined(host->requests[0].argv)));
  // `{title}/notes` is not a path as it is written; a title that makes it one is refused.
  host->requests.clear();
  host->facts.title = "/etc/passwd";
  CommandRunOutcome outcome;
  bool ended = false;
  Check(Start(actions, host, "user.chain", &outcome, &ended).empty(), "a chain with `{title}/notes` starts");
  env.FastForwardBy(base::Seconds(1));
  Check(ended && !outcome.ok && outcome.step == 1 && host->requests.empty() && host->notices.size() == 1 && host->notices[0].find("Chain stopped at step 1: argument 1: ") == 0,
        "a title that makes it an absolute path is refused, at that step: " + Joined(host->notices));
}

void TextTheWindowDoesNotHaveRefusesTheRun(base::test::TaskEnvironment& env) {
  CommandActions actions;
  auto host = HostWith(R"({"commands": [
    {"id": "user.note", "title": "Note", "run": ["scripts/note", "{url}"]},
    {"id": "user.in_space", "title": "In Space", "run": ["scripts/note", "{space}"]}]})");
  host->facts.page = GURL("chrome://settings/");
  host->facts.space = "";
  // The page the entry needs is not there when it runs: nothing starts, and the notice says what is missing.
  CommandRunOutcome outcome;
  bool ended = false;
  Check(Start(actions, host, "user.note", &outcome, &ended).empty(), "a run that needs a web page starts on a browser page (it is judged when its step runs)");
  env.FastForwardBy(base::Seconds(1));
  Check(host->requests.empty() && host->notices.size() == 1 && host->notices[0] == "Note: it needs the tab to show a web page", "…and stops: " + Joined(host->notices));
  host->notices.clear();
  Check(Start(actions, host, "user.in_space").empty(), "a run that needs a Space starts in a window with none");
  env.FastForwardBy(base::Seconds(1));
  Check(host->requests.empty() && host->notices.size() == 1 && host->notices[0] == "In Space: it has no Space to take a name from", "…and stops: " + Joined(host->notices));
}

// ---- What is said, and when ----

void TheNoticeFollowsNotify(base::test::TaskEnvironment& env) {
  CommandActions actions;
  auto host = HostWith(R"({"commands": [
    {"id": "user.quiet", "title": "Quiet", "run": ["scripts/fail"], "notify": "never"},
    {"id": "user.loud", "title": "Loud", "run": ["scripts/ok"], "notify": "always"},
    {"id": "user.plain", "title": "Plain", "run": ["scripts/fail"]},
    {"id": "user.chain_loud", "title": "Chain Loud", "steps": [{"open": "https://a.example/"}], "notify": "always"},
    {"id": "user.chain_quiet", "title": "Chain Quiet", "steps": [{"run": ["scripts/fail"]}], "notify": "never"}]})");
  host->programs["scripts/fail"] = {3, base::Milliseconds(1), ""};
  host->programs["scripts/ok"] = {0, base::Milliseconds(1), ""};
  Start(actions, host, "user.quiet");
  env.FastForwardBy(base::Seconds(1));
  Check(host->notices.empty(), "notify never: a failure says nothing");
  Start(actions, host, "user.loud");
  env.FastForwardBy(base::Seconds(1));
  Check(host->notices.size() == 1 && host->notices[0] == "Loud: done", "notify always: a success says so: " + Joined(host->notices));
  host->notices.clear();
  Start(actions, host, "user.plain");
  env.FastForwardBy(base::Seconds(1));
  Check(host->notices.size() == 1 && host->notices[0] == "Plain: scripts/fail exited with 3", "the default: a failure of a run names the program: " + Joined(host->notices));
  host->notices.clear();
  Start(actions, host, "user.chain_loud");
  env.FastForwardBy(base::Seconds(1));
  Check(host->notices.size() == 1 && host->notices[0] == "Chain Loud: done", "a chain with notify always says it is done: " + Joined(host->notices));
  host->notices.clear();
  Start(actions, host, "user.chain_quiet");
  env.FastForwardBy(base::Seconds(1));
  Check(host->notices.empty(), "a chain with notify never says nothing when it stops");
}

void AProgramThatIsNotWaitedForSaysSoWhenItFails(base::test::TaskEnvironment& env) {
  CommandActions actions;
  auto host = HostWith(R"({"commands": [
    {"id": "user.go", "title": "Go", "steps": [{"run": ["scripts/slow"], "wait": false}, {"open": "https://next.example/"}]},
    {"id": "user.go_quiet", "title": "Go Quiet", "notify": "never", "steps": [{"run": ["scripts/slow"], "wait": false}, {"open": "https://next.example/"}]}]})");
  host->programs["scripts/slow"] = {3, base::Seconds(5), ""};
  CommandRunOutcome outcome;
  bool ended = false;
  Check(Start(actions, host, "user.go", &outcome, &ended).empty(), "a chain with a program it does not wait for starts");
  env.FastForwardBy(base::Seconds(1));
  Check(ended && outcome.ok && Joined(host->log) == "run scripts/slow | open https://next.example/ in=tab" && host->notices.empty(), "the next step runs at once, and the chain ends before the program: " + Joined(host->log));
  env.FastForwardBy(base::Seconds(5));
  Check(host->notices.size() == 1 && host->notices[0] == "Go: scripts/slow exited with 3", "when the program fails later a notice says so: " + Joined(host->notices));
  host->notices.clear();
  Check(Start(actions, host, "user.go_quiet").empty(), "the same with notify never");
  env.FastForwardBy(base::Seconds(10));
  Check(host->notices.empty(), "…says nothing");
}

// ---- Refused before anything starts ----

void WhatIsRefusedBeforeAnythingStarts(base::test::TaskEnvironment& env) {
  CommandActions actions;
  auto host = HostWith(R"({"commands": [
    {"id": "user.note", "title": "Note Page", "run": ["scripts/note", "{url}", "{title}"]},
    {"id": "user.title_open", "title": "Titled", "open": "https://t.example/{title}"},
    {"id": "user.plain", "title": "Plain", "run": ["scripts/plain"]},
    {"id": "user.docs", "title": "Docs", "open": {"path": "{path:finance}"}},
    {"id": "user.find", "title": "Find", "run": ["scripts/find", "{query}"], "aliases": ["fd"]},
    {"id": "user.chain", "title": "Chain", "steps": ["user.plain", {"open": "https://after.example/"}]},
    {"id": "user.chain_titled", "title": "Chain Titled", "steps": ["user.title_open"]},
    {"id": "user.chain_open", "title": "Chain Open", "steps": [{"open": "https://o.example/{url}"}, {"run": ["scripts/plain"]}]},
    {"id": "user.chain_hands", "title": "Chain Hands", "steps": [{"open": "https://first.example/"}, {"run": ["scripts/note", "{url}"]}]},
    {"id": "user.chain_names", "title": "Chain Names", "steps": [{"open": "https://first.example/"}, "user.note"]}]})");
  host->facts.private_window = true;
  std::string refused = Start(actions, host, "user.note");
  Check(refused == "Note Page is not offered in a private window" && host->notices.size() == 1 && host->notices[0] == refused && host->requests.empty(),
        "a run that uses {url} and {title} is refused in a private window: " + refused);
  Check(Start(actions, host, "user.chain_hands") == "Chain Hands is not offered in a private window" && Start(actions, host, "user.chain_names") == "Chain Names is not offered in a private window",
        "…and a chain whose run step, or a step that names such a run, takes the page");
  env.FastForwardBy(base::Seconds(1));
  Check(host->log.empty(), "…before anything of it starts, the open before that step included: " + Joined(host->log));
  host->notices.clear();
  // One chain runs in a window at a time, so each ends before the next starts.
  for (const char* id : {"user.title_open", "user.chain_titled", "user.chain_open"}) {
    Check(Start(actions, host, id).empty(), std::string("an open that uses the page works there as anywhere: ") + id);
    env.FastForwardBy(base::Seconds(1));
  }
  Check(Joined(host->log).find("open https://t.example/Hello") != std::string::npos && Joined(host->log).find("open https://o.example/https%3A%2F%2Fexample.com") != std::string::npos &&
            host->notices.empty(),
        "…filled from that window's tab: " + Joined(host->log));
  host->log.clear();
  host->requests.clear();
  Check(Start(actions, host, "user.plain").empty() && Start(actions, host, "user.chain").empty(), "a run and a chain that use none of it work in a private window");
  env.FastForwardBy(base::Seconds(1));
  host->facts.private_window = false;

  host->notices.clear();
  host->requests.clear();
  host->programs_refusal = "Turn on Run my programs in Settings > Advanced";
  refused = Start(actions, host, "user.plain");
  Check(refused == "Plain: Turn on Run my programs in Settings > Advanced" && host->notices.size() == 1 && host->requests.empty(), "programs that are off refuse a run, and say how to turn them on: " + refused);
  host->log.clear();
  Check(Start(actions, host, "user.chain") == "Chain: Turn on Run my programs in Settings > Advanced" && host->log.empty(), "…and a chain that names it, before its first step runs: " + Joined(host->log));
  Check(Start(actions, host, "user.title_open").empty(), "…but not an open");
  host->programs_refusal.clear();
  env.FastForwardBy(base::Seconds(1));

  host->notices.clear();
  refused = Start(actions, host, "user.docs");
  Check(refused == "Docs: choose a folder for `finance` on this computer" && host->notices.size() == 1, "a place this computer does not have refuses the open: " + refused);
  host->places.paths.push_back({"finance", "/srv/finance"});
  host->log.clear();
  Check(Start(actions, host, "user.docs").empty() && Joined(host->log) == "open /srv/finance in=tab", "…until local/paths.toml names it: " + Joined(host->log));
  env.FastForwardBy(base::Seconds(1));

  host->notices.clear();
  refused = Start(actions, host, "user.find");
  Check(refused == "Find: it needs text after its alias" && host->notices.size() == 1, "a run that needs text and has none is refused: " + refused);
  Check(Start(actions, host, "user.find", nullptr, nullptr, u"budget").empty(), "…and runs with some");
  env.FastForwardBy(base::Seconds(1));
  Check(host->requests.size() >= 1 && host->requests.back().argv == std::vector<std::string>{"scripts/find", "budget"}, "…which is the one argument it asks for");

  // A step that names an entry the file no longer has (the chain was read before the file changed).
  host->notices.clear();
  host->entries.erase(host->entries.begin() + 2);  // user.plain
  refused = Start(actions, host, "user.chain");
  Check(refused == "Chain: step 1 names user.plain, which is not a command" && host->notices.size() == 1, "a step that names an entry that is gone refuses the chain, before anything runs: " + refused);

  // The window is gone.
  host->facts.alive = false;
  Check(!Start(actions, host, "user.docs").empty(), "a window that is gone runs nothing");
}

// ---- A provider runs from its rows only ----

// A provider runs what Return does with a row of its list, so without a row the runner refuses it before anything starts, and a step that names one (the core already
// refuses that when the file is read; the file can change while the chain is waiting) is told so.
void AProviderRunsFromARowOnly(base::test::TaskEnvironment& env) {
  CommandActions actions;
  auto host = HostWith(R"({"commands": [
    {"id": "user.issues", "title": "Issues", "aliases": ["is"], "provider": {"run": ["scripts/issues", "{query}"]}},
    {"id": "user.chain", "title": "Chain", "steps": ["split.create", {"open": "https://after.example/"}]}]})");
  Check(host->entries.size() == 2 && host->entries[0].kind == config::CommandKind::kProvider && !config::CommandRunsFromKey(host->entries[0]), "a provider reads cleanly and no key runs it");
  std::string refused = Start(actions, host, "user.issues", nullptr, nullptr, u"login");
  Check(refused == "Issues: a provider runs only from a row of its list" && host->notices.size() == 1 && host->notices[0] == refused && host->log.empty() && host->requests.empty(),
        "a provider with no row starts nothing and says why: " + refused);
  Check(actions.running_for_testing() == 0, "…and nothing is left running");
  // A chain whose step names the provider (the entry's id was written into the step after the file was read).
  host->notices.clear();
  host->entries[1].steps[0].command = "user.issues";
  refused = Start(actions, host, "user.chain");
  Check(refused == "Chain: step 1 names user.issues, which is a provider; a step cannot run a provider" && host->notices.size() == 1 && host->log.empty(),
        "a step that names a provider refuses the chain, before anything runs: " + refused);
  env.FastForwardBy(base::Seconds(1));
  Check(host->log.empty() && actions.running_for_testing() == 0, "…and nothing happened later");
}

void TheWindowGoingAwayEndsAChain(base::test::TaskEnvironment& env) {
  CommandActions actions;
  auto host = HostWith(R"({"commands": [{"id": "user.go", "title": "Go", "steps": [{"open": "https://a.example/"}, {"wait_ms": 100}, {"open": "https://b.example/"}]}]})");
  CommandRunOutcome outcome;
  bool ended = false;
  Check(Start(actions, host, "user.go", &outcome, &ended).empty(), "a chain starts");
  host->facts.alive = false;
  env.FastForwardBy(base::Seconds(1));
  Check(ended && !outcome.ok && Joined(host->log) == "open https://a.example/ in=tab", "when the window goes the chain ends and opens nothing more: " + Joined(host->log));
  Check(host->notices.empty(), "…with no notice: " + Joined(host->notices));
  Check(actions.running_for_testing() == 0, "nothing is left running");

  // While a program is waited for: it ends well or badly, and either way nothing is said and no step follows.
  for (const int exit_code : {0, 1}) {
    host = HostWith(R"({"commands": [{"id": "user.go", "title": "Go", "notify": "always", "steps": [{"run": ["scripts/slow"]}, {"open": "https://after.example/"}]}]})");
    host->programs["scripts/slow"] = {exit_code, base::Seconds(5), ""};
    ended = false;
    Check(Start(actions, host, "user.go", &outcome, &ended).empty(), "a chain that waits for a program starts");
    env.RunUntilIdle();
    host->facts.alive = false;
    env.FastForwardBy(base::Seconds(10));
    Check(ended && !outcome.ok && host->notices.empty() && Joined(host->log) == "run scripts/slow",
          "a window closed while its program runs gets no notice and no later step: " + Joined(host->notices) + " / " + Joined(host->log));
  }

  // While a path is being opened.
  for (const char* answer : {"", "the window is closed"}) {
    host = HostWith(R"({"commands": [{"id": "user.go", "title": "Go", "notify": "always", "steps": [{"open": {"path": "{path:docs}"}}, {"open": "https://after.example/"}]}]})");
    host->hold_opens = true;
    ended = false;
    Check(Start(actions, host, "user.go", &outcome, &ended).empty(), "a chain that opens a path starts");
    env.RunUntilIdle();
    Check(host->held_opens.size() == 1 && !ended, "…and waits for the system");
    if (host->held_opens.size() != 1) return;
    host->facts.alive = false;
    std::move(host->held_opens.front()).Run(answer);
    env.FastForwardBy(base::Seconds(1));
    Check(ended && !outcome.ok && host->notices.empty() && Joined(host->log) == "open /srv/docs in=tab",
          "a window closed while a path opens gets no notice and no later step: " + Joined(host->notices) + " / " + Joined(host->log));
  }

  // A program that is not waited for, and fails after the window has gone.
  host = HostWith(R"({"commands": [{"id": "user.go", "title": "Go", "steps": [{"run": ["scripts/slow"], "wait": false}]}]})");
  host->programs["scripts/slow"] = {3, base::Seconds(5), ""};
  Check(Start(actions, host, "user.go").empty(), "a chain with a program it does not wait for starts");
  env.RunUntilIdle();
  host->facts.alive = false;
  env.FastForwardBy(base::Seconds(10));
  Check(host->notices.empty(), "its failure is not told to a window that has gone: " + Joined(host->notices));
}

// ---- `sites` ----

void SitesHoldForAProgramAndAChain(base::test::TaskEnvironment& env) {
  CommandActions actions;
  auto host = HostWith(R"({"commands": [
    {"id": "user.gh", "title": "On GitHub", "sites": ["github.com"], "run": ["scripts/gh", "{url}"]},
    {"id": "user.quiet", "title": "Quiet", "sites": ["github.com"], "notify": "never", "run": ["scripts/gh"]},
    {"id": "user.gh_chain", "title": "GitHub Chain", "sites": ["github.com"], "steps": [{"wait_ms": 100}, {"run": ["scripts/after"]}]},
    {"id": "user.names", "title": "Names", "steps": [{"wait_ms": 100}, "user.gh"]},
    {"id": "user.folder", "title": "Folder", "sites": ["github.com"], "open": {"path": "{path:docs}"}},
    {"id": "user.names_folder", "title": "Names Folder", "steps": ["user.folder"]}]})");
  const std::string not_here = "it is only offered on its own sites, and this page is not one of them";
  // The tab shows example.com: a key, or Return on a row found on another page, gets here.
  for (const auto& [id, title] : std::vector<std::pair<std::string, std::string>>{{"user.gh", "On GitHub"}, {"user.quiet", "Quiet"}, {"user.gh_chain", "GitHub Chain"}}) {
    host->notices.clear();
    const std::string refused = Start(actions, host, id);
    Check(refused == title + ": " + not_here && host->notices == std::vector<std::string>{refused}, "off its sites a program and a chain are refused, and say so: " + refused);
  }
  env.FastForwardBy(base::Seconds(1));
  Check(host->log.empty() && host->requests.empty(), "…and nothing of them starts: " + Joined(host->log));
  host->notices.clear();
  Start(actions, host, "user.folder");
  env.FastForwardBy(base::Seconds(1));
  Check(host->notices == std::vector<std::string>{"Folder: " + not_here} && host->log.empty(), "an open of a path keeps to its sites too: " + Joined(host->notices));
  host->notices.clear();
  Start(actions, host, "user.names_folder");
  env.FastForwardBy(base::Seconds(1));
  Check(host->notices == std::vector<std::string>{"Names Folder stopped at step 1: " + not_here} && host->log.empty(), "…as a step too: " + Joined(host->notices));

  // On its site they run.
  host->notices.clear();
  host->facts.page = GURL("https://github.com/a/b");
  Check(Start(actions, host, "user.gh").empty(), "on its site a program starts");
  env.FastForwardBy(base::Seconds(1));
  Check(host->requests.size() == 1 && host->notices.empty(), "…and runs");
  // A step that names it is held to its sites against the tab as it is when the step runs.
  host->log.clear();
  host->requests.clear();
  Check(Start(actions, host, "user.names").empty(), "a chain that names it starts");
  host->facts.page = GURL("https://example.com/");
  env.FastForwardBy(base::Seconds(1));
  Check(host->requests.empty() && host->notices == std::vector<std::string>{"Names stopped at step 2: " + not_here}, "…and stops there when the tab has left the site: " + Joined(host->notices));
  // A chain's own sites are looked at once, when it starts: its steps may leave them.
  host->notices.clear();
  host->facts.page = GURL("https://github.com/");
  Check(Start(actions, host, "user.gh_chain").empty(), "a chain starts on its site");
  host->facts.page = GURL("https://example.com/");
  env.FastForwardBy(base::Seconds(1));
  Check(host->requests.size() == 1 && host->requests[0].argv == std::vector<std::string>{"scripts/after"} && host->notices.empty(), "…and goes on when the tab leaves it: " + Joined(host->notices));
}

// ---- What a step is not given ----

void AChainStepWithNoTextDoesNotStartTheProgram(base::test::TaskEnvironment& env) {
  CommandActions actions;
  auto host = HostWith(R"({"commands": [
    {"id": "user.find", "title": "Find", "run": ["scripts/find", "{query}"], "aliases": ["fd"]},
    {"id": "user.chain", "title": "Chain", "steps": ["user.find"]}]})");
  CommandRunOutcome outcome;
  bool ended = false;
  Check(Start(actions, host, "user.chain", &outcome, &ended).empty(), "a chain that names a run with {query} starts");
  env.FastForwardBy(base::Seconds(1));
  Check(host->requests.empty() && ended && !outcome.ok && host->notices == std::vector<std::string>{"Chain stopped at step 1: it needs text after its alias"},
        "…and stops: the program is not started with an empty argument: " + Joined(host->notices));
}

void APageAStepNeedsAndDoesNotHaveIsSaid(base::test::TaskEnvironment& env) {
  CommandActions actions;
  auto host = HostWith(R"({"commands": [{"id": "user.a", "title": "Split Url", "steps": ["split.create", {"open": "https://a.example/{url}"}]}]})");
  host->page_after_split = GURL("chrome://newtab/");
  Check(Start(actions, host, "user.a").empty(), "a chain that opens the page's address after a split starts");
  env.FastForwardBy(base::Seconds(1));
  Check(host->notices == std::vector<std::string>{"Split Url stopped at step 2: it needs the tab to show a web page"},
        "the new pane shows no web page, and that is the reason given, not the entry's sites: " + Joined(host->notices));
}

// ---- What an `open` path is (real files, in a temporary folder) ----

#if BUILDFLAG(IS_POSIX)

// A temporary folder with a config folder whose commands.jsonc only this user can write.
struct PathWorld {
  PathWorld() {
    Check(dir.CreateUniqueTempDir(), "a temporary folder");
    // As the disk has it: macOS reaches its temporary folder through a link (/var), and a path with a link on the way is told as pointing elsewhere.
    root = base::MakeAbsoluteFilePath(dir.GetPath());
    Folder("config", 0755);
    File("config/commands.jsonc", 0644);
  }
  base::FilePath At(const std::string& name) const { return root.AppendASCII(name); }
  base::FilePath Config() const { return At("config"); }
  base::FilePath Declared() const { return At("config/commands.jsonc"); }
  void File(const std::string& name, int mode) const {
    Check(base::WriteFile(At(name), "text\n") && base::SetPosixFilePermissions(At(name), mode), "writing " + name);
  }
  void Folder(const std::string& name, int mode) const {
    Check(base::CreateDirectory(At(name)) && base::SetPosixFilePermissions(At(name), mode), "making " + name);
  }
  CommandPathFacts Look(const std::string& name) const { return crescent::LookAtCommandPath(At(name), Config(), config::kCommandsFileName); }
  // What a notice calls it, and what it says when `name` is not opened.
  std::string Shown(const std::string& name) const { return config::ShortenedPath(At(name).value()); }
  std::string Refused(const std::string& name, const std::string& why) const { return "not opened, " + config::WithShortFolder(why) + ": " + Shown(name); }
  // …and when a link or an alias leads from `name` to `target`, and the reason, `why`, is about that.
  std::string RefusedFor(const std::string& name, const std::string& target, const std::string& why) const {
    return "not opened, it points at " + Shown(target) + " and " + why + ": " + Shown(name);
  }
  std::string Refusal(const std::string& name) const;
  base::ScopedTempDir dir;
  base::FilePath root;
};

// Run my programs, off and on, as the runner is told it.
std::string Off() { return config::ProgramStartRefusal(config::Os::kMac, /*allowed=*/false); }
std::string On() { return config::ProgramStartRefusal(config::Os::kMac, /*allowed=*/true); }

// What is said of `name` in a normal window with the switch on: empty when it opens.
std::string PathWorld::Refusal(const std::string& name) const { return crescent::CommandPathRefusal(At(name), Look(name), /*private_window=*/false, On()); }

// `name` starts a program: it needs the switch and a normal window, and with both it opens.
void CheckProgramPath(const PathWorld& world, const std::string& name) {
  const CommandPathFacts facts = world.Look(name);
  Check(facts.exists && facts.program, name + " starts a program");
  Check(crescent::CommandPathRefusal(world.At(name), facts, /*private_window=*/false, Off()) == world.Refused(name, "turn on Run my programs"), name + " does not open while the switch is off");
  Check(crescent::CommandPathRefusal(world.At(name), facts, false, On()).empty(), name + " opens with the switch on: " + facts.skipped);
  Check(crescent::CommandPathRefusal(world.At(name), facts, /*private_window=*/true, On()) == world.Refused(name, "a private window does not open a program"),
        name + " does not open in a private window");
}

void CheckDocumentPath(const PathWorld& world, const std::string& name) {
  const CommandPathFacts facts = world.Look(name);
  Check(facts.exists && !facts.program, name + " starts nothing");
  for (const bool private_window : {false, true}) {
    Check(crescent::CommandPathRefusal(world.At(name), facts, private_window, Off()).empty() && crescent::CommandPathRefusal(world.At(name), facts, private_window, On()).empty(),
          name + " opens whatever the switch says");
  }
}

void AnOpenPathThatWouldStartAProgramNeedsTheSwitch() {
  PathWorld world;
  world.Folder("Tool.app", 0755);
  world.Folder("Flow.workflow", 0755);
  world.Folder("plain", 0755);
  world.File("tool", 0755);
  world.File("group-only", 0614);
  for (const char* name : {"run.command", "a.terminal", "notes.txt", "n.py", "n.jar", "n.desktop", "n.sh"}) world.File(name, 0644);
  Check(base::CreateSymbolicLink(world.At("tool"), world.At("link.txt")) && base::CreateSymbolicLink(world.At("notes.txt"), world.At("doc.command")), "two links");

  // link.txt is a program because what it leads to is one; doc.command is a document for the same reason.
  for (const char* name : {"Tool.app", "Flow.workflow", "tool", "group-only", "run.command", "a.terminal", "link.txt", "n.py", "n.jar", "n.desktop", "n.sh"}) {
    CheckProgramPath(world, name);
  }
  for (const char* name : {"plain", "notes.txt", "doc.command"}) CheckDocumentPath(world, name);

  const CommandPathFacts folder = world.Look("Tool.app");
  const CommandPathFacts linked = world.Look("link.txt");
  Check(folder.folder && !linked.folder && linked.real == base::MakeAbsoluteFilePath(world.At("tool")), "the path that is opened is the one that was looked at, links followed");
  const CommandPathFacts missing = world.Look("gone");
  Check(!missing.exists && crescent::CommandPathRefusal(world.At("gone"), missing, false, On()) == world.Shown("gone") + " is not there", "a path with nothing there says so");
}

// A .fileloc points at another file, so it is never opened; the switch is still what is said first.
void AFileLocationIsNotOpened() {
  PathWorld world;
  world.File("n.fileloc", 0644);
  const CommandPathFacts facts = world.Look("n.fileloc");
  Check(facts.program, "a .fileloc needs the switch");
  Check(crescent::CommandPathRefusal(world.At("n.fileloc"), facts, false, Off()) == world.Refused("n.fileloc", "turn on Run my programs"), "…which is said while it is off");
  Check(world.Refusal("n.fileloc") == world.Refused("n.fileloc", "it points at another file; name that file in the entry"), "with the switch on it is refused: " + world.Refusal("n.fileloc"));
}

#if BUILDFLAG(IS_MAC)
// A Finder alias at `alias` that points at `target`, written as the Finder writes one. False when the system would not.
bool WriteFinderAlias(const base::FilePath& target, const base::FilePath& alias) {
  const auto url_of = [](const base::FilePath& path) {
    return base::apple::ScopedCFTypeRef<CFURLRef>(CFURLCreateFromFileSystemRepresentation(
        kCFAllocatorDefault, reinterpret_cast<const UInt8*>(path.value().data()), static_cast<CFIndex>(path.value().size()), false));
  };
  const auto target_url = url_of(target);
  const auto alias_url = url_of(alias);
  if (!target_url || !alias_url) return false;
  const base::apple::ScopedCFTypeRef<CFDataRef> bookmark(
      CFURLCreateBookmarkData(kCFAllocatorDefault, target_url.get(), kCFURLBookmarkCreationSuitableForBookmarkFile, nullptr, nullptr, nullptr));
  return bookmark && CFURLWriteBookmarkDataToFile(bookmark.get(), alias_url.get(), 0, nullptr);
}
#endif

#if BUILDFLAG(IS_MAC)
// A location file as the Finder writes one: a property list with the address under URL.
void WriteLocation(const PathWorld& world, const std::string& name, const std::string& address) {
  const std::string list =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\">\n<dict>\n<key>URL</key>\n<string>" + address + "</string>\n</dict>\n</plist>\n";
  Check(base::WriteFile(world.At(name), list) && base::SetPosixFilePermissions(world.At(name), 0644), "writing " + name);
}
#endif

// What the system knows of a file that its name and mode do not say.
void WhatMacOSSaysAFileIsCounts() {
#if BUILDFLAG(IS_MAC)
  PathWorld world;
  for (const char* name : {"tool.php", "tool.exe"}) world.File(name, 0644);
  WriteLocation(world, "server.ftploc", "https://example.com/");
  CheckProgramPath(world, "server.ftploc");  // com.apple.internet-location
  CheckProgramPath(world, "tool.php");       // public.script
  CheckProgramPath(world, "tool.exe");       // public.executable
#endif
}

// A web or internet location opens what it holds: a web page or a mail address, and nothing else.
void ALocationFileMayNameOnlyAWebPageOrAMailAddress() {
#if BUILDFLAG(IS_MAC)
  PathWorld world;
  const std::string elsewhere = "this location file does not point at a web page or a mail address";
  WriteLocation(world, "web.webloc", "https://example.com/");
  WriteLocation(world, "mail.inetloc", "mailto:someone@example.com");
  CheckProgramPath(world, "web.webloc");
  CheckProgramPath(world, "mail.inetloc");
  WriteLocation(world, "file.webloc", "file:///System/Applications/Calculator.app");
  WriteLocation(world, "file.inetloc", "FILE:///System/Applications/Calculator.app");
  WriteLocation(world, "share.webloc", "smb://host/share");
  WriteLocation(world, "file.ftploc", "file:///System/Applications/Calculator.app");  // whatever the system calls a location file
  for (const char* name : {"file.webloc", "file.inetloc", "share.webloc", "file.ftploc"}) {
    Check(world.Refusal(name) == world.Refused(name, elsewhere), std::string(name) + " is refused: " + world.Refusal(name));
  }
  world.File("broken.webloc", 0644);  // not a property list
  Check(world.Refusal("broken.webloc") == world.Refused("broken.webloc", "the address in this location file cannot be read"), "one that cannot be read: " + world.Refusal("broken.webloc"));
  // A symbolic link to one is that file.
  Check(base::CreateSymbolicLink(world.At("file.webloc"), world.At("page.txt")), "a link to a location file");
  Check(world.Refusal("page.txt") == world.RefusedFor("page.txt", "file.webloc", "that location file does not point at a web page or a mail address"),
        "a link to a file: location is refused, and says what it points at: " + world.Refusal("page.txt"));
#endif
}

// A Finder alias is opened as what it points at, so that is held to the rules, as a symbolic link's target is.
void AnAliasIsHeldToTheRulesOfWhatItPointsAt() {
#if BUILDFLAG(IS_MAC)
  PathWorld world;
  world.Folder("mine", 0755);
  world.Folder("shared", 0777);
  world.Folder("mine/Tool.app", 0755);
  world.Folder("shared/Tool.app", 0755);
  world.Folder("mine/Open.app", 0777);
  world.File("mine/tool", 0755);
  world.File("mine/notes.txt", 0644);
  world.File("shared/notes.txt", 0644);
  world.File("mine/gone", 0644);
  world.File("mine/n.fileloc", 0644);
  world.File("mine/loose", 0777);
  WriteLocation(world, "mine/file.webloc", "file:///System/Applications/Calculator.app");
  const std::vector<std::pair<std::string, std::string>> aliases = {
      {"mine/Tool.app", "mine/app"}, {"shared/Tool.app", "mine/shared app"}, {"mine/Open.app", "mine/open app"}, {"mine/tool", "mine/tool alias"},
      {"mine/Tool.app", "shared/app"}, {"mine/notes.txt", "mine/notes"}, {"shared/notes.txt", "mine/shared notes"}, {"mine/app", "mine/app again"},
      {"shared/Tool.app", "mine/shared once"}, {"mine/shared once", "mine/shared twice"}, {"mine/gone", "mine/broken"}, {"mine/n.fileloc", "mine/fileloc alias"},
      {"mine/file.webloc", "mine/webloc alias"}, {"mine/loose", "mine/loose alias"}, {"mine/Tool.app", "shared/mid"}, {"shared/mid", "mine/via shared"}};
  for (const auto& [target, alias] : aliases) {
    if (!WriteFinderAlias(world.At(target), world.At(alias))) {
      printf("note: skipped the Finder aliases: the system would not write one here\n");
      return;
    }
  }
  Check(base::DeleteFile(world.At("mine/gone")), "the target of one alias goes");

  // A sound target: it opens, and what is opened is what was looked at.
  for (const auto& [alias, target] : std::vector<std::pair<std::string, std::string>>{{"mine/app", "mine/Tool.app"}, {"mine/tool alias", "mine/tool"}}) {
    CheckProgramPath(world, alias);
    Check(world.Look(alias).real == base::MakeAbsoluteFilePath(world.At(target)) && world.Look(alias).folder == base::DirectoryExists(world.At(target)), alias + " opens its target");
  }
  // A target another user could swap, in the words a symbolic link to it gets.
  const std::string shared = base::MakeAbsoluteFilePath(world.At("shared")).value();
  const std::string by_shared = "others can write to the folder " + shared + " (chmod go-w)";
  Check(base::CreateSymbolicLink(world.At("shared/Tool.app"), world.At("mine/link")), "a symbolic link to the same target");
  for (const char* name : {"mine/link", "mine/shared app", "mine/shared once"}) {
    Check(world.Refusal(name) == world.Refused(name, by_shared), std::string(name) + " does not open: " + world.Refusal(name));
  }
  // An alias is followed one step: an alias of an alias is refused, wherever the one in the middle is (another user could point it at any of the person's programs).
  for (const char* name : {"mine/app again", "mine/shared twice", "mine/via shared"}) {
    Check(world.Refusal(name) == world.Refused(name, config::kAliasOfAliasRefusal), std::string(name) + " is an alias of an alias: " + world.Refusal(name));
  }
  // An alias to a symbolic link in a folder others can write: the link could be pointed at another program. When the system names the link, its folder counts.
  Check(base::CreateSymbolicLink(world.At("mine/tool"), world.At("shared/tool link")), "a link to a program in the shared folder");
  if (WriteFinderAlias(world.At("shared/tool link"), world.At("mine/to shared link"))) {
    const base::FilePath hop = crescent::MacAliasHop(world.At("mine/to shared link"));
    if (base::IsLink(hop)) {
      Check(world.Refusal("mine/to shared link").starts_with("not opened, others can write to the folder "),
            "an alias to a link in a folder others can write: " + world.Refusal("mine/to shared link"));
    } else {
      Check(hop == base::MakeAbsoluteFilePath(world.At("mine/tool")), "the system took the alias straight to the program: " + hop.value());
    }
  }
  Check(world.Refusal("mine/open app") == world.RefusedFor("mine/open app", "mine/Open.app", "others can write to that (chmod go-w)"),
        "an alias to a bundle others can write: " + world.Refusal("mine/open app"));
  Check(world.Refusal("mine/loose alias") == world.RefusedFor("mine/loose alias", "mine/loose", "others can write to that (chmod go-w)"),
        "an alias to a program others can write: " + world.Refusal("mine/loose alias"));
  // The alias's own folder counts, as a symbolic link's does.
  Check(world.Refusal("shared/app").starts_with("not opened, others can write to the folder "), "an alias in a folder others can write: " + world.Refusal("shared/app"));
  // A document: as before, the alias needs the switch and is what is opened, wherever its target is.
  for (const char* name : {"mine/notes", "mine/shared notes"}) {
    CheckProgramPath(world, name);
    Check(world.Look(name).real == base::MakeAbsoluteFilePath(world.At(name)), std::string(name) + " is opened as the alias");
  }
  Check(world.Refusal("mine/broken") == world.Refused("mine/broken", "it is an alias whose target cannot be found"), "an alias that leads nowhere: " + world.Refusal("mine/broken"));
  Check(world.Refusal("mine/fileloc alias") == world.RefusedFor("mine/fileloc alias", "mine/n.fileloc", "that points at another file; name that file in the entry"),
        "an alias to a .fileloc: " + world.Refusal("mine/fileloc alias"));
  Check(world.Refusal("mine/webloc alias") == world.RefusedFor("mine/webloc alias", "mine/file.webloc", "that location file does not point at a web page or a mail address"),
        "an alias to a file: location: " + world.Refusal("mine/webloc alias"));
  Check(base::CreateSymbolicLink(world.At("mine/broken"), world.At("mine/to broken")), "a symbolic link to an alias that leads nowhere");
  Check(world.Refusal("mine/to broken") == world.RefusedFor("mine/to broken", "mine/broken", "that is an alias whose target cannot be found"),
        "…says which alias: " + world.Refusal("mine/to broken"));
  // When the alias itself is what others can write, "it" is the alias.
  Check(base::SetPosixFilePermissions(world.At("mine/tool alias"), 0666), "an alias others can write");
  Check(world.Refusal("mine/tool alias") == world.Refused("mine/tool alias", "others can write to it (chmod go-w)"), "…is refused for itself: " + world.Refusal("mine/tool alias"));
#endif
}

void AProgramPathKeepsToTheOwnershipRules() {
  PathWorld world;
  // A folder another user can write, as /Users/Shared would be without its sticky bit: whoever can write there can put another file in this one's place.
  world.Folder("shared", 0777);
  world.File("shared/x.command", 0755);
  world.File("shared/notes.txt", 0644);
  world.File("w.command", 0666);
  world.File("safe.command", 0755);
  world.Folder("Open.app", 0777);
  Check(base::CreateSymbolicLink(world.At("safe.command"), world.At("shared/link.command")), "a link in the shared folder");
  const auto refusal = [&world](const std::string& name) { return world.Refusal(name); };
  const auto did_not_run = [&world](const std::string& name, const std::string& why) { return world.Refused(name, why); };

  Check(refusal("safe.command").empty(), "a program in folders only this user writes opens: " + refusal("safe.command"));
  const std::string real_shared = base::MakeAbsoluteFilePath(world.At("shared")).value();
  Check(refusal("shared/x.command") == did_not_run("shared/x.command", "others can write to the folder " + real_shared + " (chmod go-w)"),
        "your own file in a folder another user can write: " + refusal("shared/x.command"));
  Check(refusal("shared/link.command") == did_not_run("shared/link.command", "others can write to the folder " + world.At("shared").value() + " (chmod go-w)"),
        "a link to a safe program from such a folder: " + refusal("shared/link.command"));
  Check(refusal("w.command") == did_not_run("w.command", "others can write to it (chmod go-w)"), "a file others can write: " + refusal("w.command"));
  Check(refusal("Open.app") == did_not_run("Open.app", "others can write to it (chmod go-w)"), "a bundle others can write: " + refusal("Open.app"));
  // Behind a symbolic link, as the last part or a folder on the way, a reason about the file says what is pointed at.
  world.Folder("kept", 0755);
  world.File("kept/w.command", 0666);
  Check(base::CreateSymbolicLink(world.At("w.command"), world.At("w link")) && base::CreateSymbolicLink(world.At("Open.app"), world.At("open link")) &&
            base::CreateSymbolicLink(world.At("kept"), world.At("via")),
        "links to what others can write, and a link to a folder");
  const std::string by_that = "others can write to that (chmod go-w)";
  Check(refusal("w link") == world.RefusedFor("w link", "w.command", by_that), "a link to a file others can write: " + refusal("w link"));
  Check(refusal("open link") == world.RefusedFor("open link", "Open.app", by_that), "a link to a bundle others can write: " + refusal("open link"));
  Check(refusal("via/w.command") == world.RefusedFor("via/w.command", "kept/w.command", by_that), "a file behind a linked folder: " + refusal("via/w.command"));
  CheckDocumentPath(world, "shared/notes.txt");
  // The switch is said first, as for a run.
  Check(crescent::CommandPathRefusal(world.At("w.command"), world.Look("w.command"), false, Off()) == world.Refused("w.command", "turn on Run my programs"),
        "with the switch off, the switch is what is said");

#if BUILDFLAG(IS_MAC)
  world.Folder("Listed.app", 0755);
  int code = -1;
  const std::vector<std::string> argv = {"/bin/chmod", "+a", "everyone allow add_file,delete_child", world.At("Listed.app").value()};
  Check(base::LaunchProcess(argv, base::LaunchOptions()).WaitForExit(&code) && code == 0, "an access list is written");
  Check(refusal("Listed.app") == did_not_run("Listed.app", "an access list lets others write to it (ls -le)"), "an access list on a bundle counts: " + refusal("Listed.app"));
#endif

  // The file that declares the entry, as for a run: who can change it decides what is opened.
  const std::string declaring = "commands.jsonc can be changed by other users of this computer, so its programs do not run";
  Check(base::SetPosixFilePermissions(world.Declared(), 0666), "commands.jsonc others can write");
  Check(refusal("safe.command") == did_not_run("safe.command", declaring), "…then nothing it declares runs: " + refusal("safe.command"));
  // An entry of local/commands.jsonc is held to that file, and not to this one.
  world.Folder("config/local", 0755);
  world.File("config/local/commands.jsonc", 0644);
  const base::FilePath safe = world.At("safe.command");
  Check(crescent::LookAtCommandPath(safe, world.Config(), config::kLocalCommandsFileName).skipped.empty(), "what local/commands.jsonc declares still may");
  Check(base::SetPosixFilePermissions(world.Declared(), 0644) && base::SetPosixFilePermissions(world.At("config/local/commands.jsonc"), 0666), "now the local one");
  Check(crescent::LookAtCommandPath(safe, world.Config(), config::kLocalCommandsFileName).skipped == "local/commands.jsonc can be changed by other users of this computer, so its programs do not run",
        "…then what it declares does not, and the reason names it");
  Check(refusal("safe.command").empty(), "…and what commands.jsonc declares does: " + refusal("safe.command"));
  Check(base::SetPosixFilePermissions(world.At("config"), 0777), "a config folder others can write");
  Check(refusal("safe.command") == did_not_run("safe.command", declaring), "…nor when they can change its folder: " + refusal("safe.command"));
  world.File("plain.txt", 0644);
  CheckDocumentPath(world, "plain.txt");
}

// ---- Apps in the app folders ----

// ~/Applications, under a home in a temporary folder, is a folder like any other: it and what is above it must be the person's or root's, and writable by nobody else.
void AnAppInTheHomesApplicationsFolderKeepsTheFolderRules() {
  PathWorld world;
  world.Folder("home", 0755);
  world.Folder("home/Applications", 0755);
  world.Folder("home/Applications/Mine.app", 0755);
  const base::FilePath mine = world.At("home/Applications/Mine.app");
  const auto refusal = [&]() { return crescent::CommandPathRefusal(mine, crescent::LookAtCommandPath(mine, world.Config(), config::kCommandsFileName), false, On()); };
  const auto others_write = [&](const std::string& folder) {
    return "not opened, " + config::WithShortFolder("others can write to the folder " + world.At(folder).value() + " (chmod go-w)") + ": " + config::ShortenedPath(mine.value());
  };
  Check(refusal().empty(), "an app in ~/Applications opens when only the person can write the folders above it: " + refusal());
  Check(base::SetPosixFilePermissions(world.At("home/Applications"), 0777), "~/Applications anyone can write");
  Check(refusal() == others_write("home/Applications"), "…not when anyone can write ~/Applications: " + refusal());
  Check(base::SetPosixFilePermissions(world.At("home/Applications"), 0775), "~/Applications its group can write");
  Check(refusal() == others_write("home/Applications"), "…or its group can: " + refusal());
  Check(base::SetPosixFilePermissions(world.At("home/Applications"), 0755) && base::SetPosixFilePermissions(world.At("home"), 0777), "a home anyone can write");
  Check(refusal() == others_write("home"), "…or the home above it: " + refusal());
}

// The program inside a bundle is held to the bundle's rules: the bundle can be sound while others can write what it runs.
void TheProgramOfAnAppIsLookedAtToo() {
#if BUILDFLAG(IS_POSIX)
  PathWorld world;
  for (const char* folder : {"Mine.app", "Mine.app/Contents", "Mine.app/Contents/MacOS"}) world.Folder(folder, 0755);
  world.File("Mine.app/Contents/MacOS/mine", 0755);
  world.File("Mine.app/Contents/Info.plist", 0644);
  world.File("outside", 0755);
  const base::FilePath contents = world.At("Mine.app/Contents");
  const base::FilePath programs = contents.Append("MacOS");
  const base::FilePath program = programs.Append("mine");
  const base::FilePath info = contents.Append("Info.plist");
  const auto refusal = [&](const base::FilePath& of) { return crescent::AppProgramRefusal(world.At("Mine.app"), of); };
  const auto folder_refused = [](const base::FilePath& folder) { return "others can write to the folder " + folder.value() + " (chmod go-w)"; };
  Check(refusal(program).empty(), "a program only the person can write: " + refusal(program));
  Check(base::SetPosixFilePermissions(program, 0777), "a program anyone can write");
  Check(refusal(program) == "others can write to its program (chmod go-w)", "is refused: " + refusal(program));
  Check(base::SetPosixFilePermissions(program, 0755) && base::SetPosixFilePermissions(programs, 0777), "a folder in the bundle anyone can write");
  Check(refusal(program) == folder_refused(programs), "so is its program: " + refusal(program));
  Check(base::SetPosixFilePermissions(programs, 0755), "and back");
  Check(refusal(programs.Append("none")) == "its program is not a file inside it" && refusal(base::FilePath()) == "its program is not a file inside it", "no program");

  // The list that says which file the program is.
  Check(base::SetPosixFilePermissions(info, 0666), "a list anyone can write");
  Check(refusal(program) == "others can write to its Info.plist (chmod go-w)", "is refused: " + refusal(program));
  Check(base::SetPosixFilePermissions(info, 0644) && base::SetPosixFilePermissions(contents, 0777), "a folder of the list anyone can write");
  Check(refusal(program) == folder_refused(contents), "so is the app: " + refusal(program));
  Check(base::SetPosixFilePermissions(contents, 0755), "and back");
  world.File("Mine.app/Contents/Info-macos.plist", 0666);
  Check(refusal(program) == "others can write to its Info-macos.plist (chmod go-w)", "the list macOS prefers counts too: " + refusal(program));
  Check(base::SetPosixFilePermissions(contents.Append("Info-macos.plist"), 0644) && refusal(program).empty(), "and may be there: " + refusal(program));
  Check(base::DeleteFile(info) && refusal(program) == "its Info.plist is not a file inside it", "an app with no list: " + refusal(program));
  Check(base::CreateSymbolicLink(world.At("outside"), info) && refusal(program) == "its Info.plist is behind a link", "a list that is a link: " + refusal(program));
  Check(base::DeleteFile(info), "the link is taken away");
  world.File("Mine.app/Contents/Info.plist", 0644);

  // Whoever can write the folder a link is in can point it elsewhere, so none is followed, inside the bundle or out of it.
  Check(base::CreateSymbolicLink(world.At("outside"), programs.Append("out")) && refusal(programs.Append("out")) == "its program is behind a link", "a link out of the bundle");
  Check(base::CreateSymbolicLink(program, programs.Append("in")) && refusal(programs.Append("in")) == "its program is behind a link", "a link inside it");
  Check(base::Move(programs, contents.Append("Real")) && base::CreateSymbolicLink(contents.Append("Real"), programs), "a folder that is a link");
  Check(refusal(program) == "its program is behind a link", "counts as well: " + refusal(program));
#endif
}

// The apps the system ships, looked at for real. Nothing is opened: the fake window records what it was asked to open.
void AnAppOfTheSystemOpensWithTheSwitchOn(base::test::TaskEnvironment& env) {
#if BUILDFLAG(IS_MAC)
  PathWorld world;
  const std::string calculator = "/System/Applications/Calculator.app";
  CommandActions actions;
  const auto host_for = [&](const std::string& programs) {
    auto host = HostWith(R"({"commands": [{"id": "user.calc", "title": "Calculator", "steps": [{"open": {"path": "/System/Applications/Calculator.app"}}]}]})");
    host->config_folder = world.Config();
    host->programs_refusal = programs;
    return host;
  };
  CommandRunOutcome outcome;
  bool ended = false;
  auto host = host_for(On());
  Check(Start(actions, host, "user.calc", &outcome, &ended).empty(), "a chain that opens Calculator starts");
  env.FastForwardBy(base::Seconds(1));
  Check(ended && outcome.ok && host->looked.size() == 1 && Joined(host->log) == "open " + calculator + " in=tab" && host->notices.empty(),
        "with the switch on it is asked to open: " + Joined(host->log) + " / " + Joined(host->notices));
  host = host_for(Off());
  ended = false;
  Check(Start(actions, host, "user.calc", &outcome, &ended).empty(), "the same with the switch off");
  env.FastForwardBy(base::Seconds(1));
  Check(ended && !outcome.ok && host->log.empty() && host->notices == std::vector<std::string>{"Calculator stopped at step 1: not opened, turn on Run my programs: " + calculator},
        "…and it is not: " + Joined(host->log) + " / " + Joined(host->notices));

  // Safari is a link in /Applications, which the admin group can write, to a folder under one anyone can write.
  // The same app however the path is written: the system's volume does not mind the case, and "." is this folder. Neither is a link on the way.
  if (base::PathExists(base::FilePath("/Applications/Safari.app"))) {
    for (const char* written : {"/Applications/Safari.app", "/applications/safari.app", "/Applications/./Safari.app", "/APPLICATIONS/./Safari.app/"}) {
      const CommandPathFacts facts = crescent::LookAtCommandPath(base::FilePath(written), world.Config(), config::kCommandsFileName);
      Check(facts.program && crescent::CommandPathRefusal(base::FilePath(written), facts, false, On()).empty(), std::string("Safari opens as ") + written + ": " + facts.skipped);
    }
  }

  // A link to an app is as good as the folders it stands in.
  world.Folder("mine", 0755);
  world.Folder("shared", 0777);
  Check(base::CreateSymbolicLink(base::FilePath(calculator), world.At("mine/Calc.app")) && base::CreateSymbolicLink(base::FilePath(calculator), world.At("shared/Calc.app")), "two links to Calculator");
  const auto refusal = [&world](const std::string& name) { return crescent::CommandPathRefusal(world.At(name), world.Look(name), false, On()); };
  Check(refusal("mine/Calc.app").empty(), "a link from your own folder opens: " + refusal("mine/Calc.app"));
  Check(refusal("shared/Calc.app") == world.Refused("shared/Calc.app", "others can write to the folder " + world.At("shared").value() + " (chmod go-w)"),
        "a link from a folder others can write does not: " + refusal("shared/Calc.app"));
#endif
}

// ---- A chain that opens a path ----

void AChainWithAProgramPathIsRefusedBeforeItsFirstStep(base::test::TaskEnvironment& env) {
  PathWorld world;
  world.File("tool", 0755);
  world.File("notes.txt", 0644);
  world.Folder("shared", 0777);
  world.File("shared/x.command", 0755);
  const std::string tool = world.At("tool").value();
  const std::string off = "not opened, turn on Run my programs: " + world.Shown("tool");
  CommandActions actions;
  const std::string entries = R"({"commands": [
    {"id": "user.tool", "title": "Tool", "open": {"path": "{path:here}/tool"}},
    {"id": "user.chain", "title": "Chain", "steps": ["split.create", {"open": {"path": "{path:here}/tool"}}]},
    {"id": "user.quiet", "title": "Quiet", "notify": "never", "steps": ["split.create", {"open": {"path": "{path:here}/tool"}, "optional": true}]},
    {"id": "user.names", "title": "Names", "steps": ["split.create", "user.tool"]},
    {"id": "user.shared", "title": "Shared", "steps": ["split.create", {"open": {"path": "{path:here}/notes.txt"}}, {"open": {"path": "{path:here}/shared/x.command"}}]},
    {"id": "user.docs", "title": "Docs", "steps": ["split.create", {"open": {"path": "{path:here}/notes.txt"}}, {"open": {"path": "{path:here}/gone"}}]}]})";
  const auto host_for = [&](const std::string& programs, bool private_window) {
    auto host = HostWith(entries);
    host->places.paths = {{"here", world.root.value()}};
    host->config_folder = world.Config();
    host->programs_refusal = programs;
    host->facts.private_window = private_window;
    return host;
  };
  CommandRunOutcome outcome;
  bool ended = false;
  const auto run = [&](const std::shared_ptr<FakeHost>& host, const std::string& id) {
    outcome = CommandRunOutcome();
    ended = false;
    Check(Start(actions, host, id, &outcome, &ended).empty(), id + " is taken up");
    env.FastForwardBy(base::Seconds(1));
  };

  // The switch off: nothing of the chain happens, and it says why with the step's notice.
  for (const auto& [id, title] : std::vector<std::pair<std::string, std::string>>{{"user.chain", "Chain"}, {"user.quiet", "Quiet"}, {"user.names", "Names"}}) {
    auto host = host_for(Off(), false);
    run(host, id);
    const std::string said = title + " stopped at step 2: " + off;
    Check(ended && !outcome.ok && outcome.step == 2 && host->log.empty(), id + " does not start: " + Joined(host->log));
    Check(host->notices == std::vector<std::string>{said}, id + " says why: " + Joined(host->notices));
  }
  // A private window, and the ownership rules.
  auto host = host_for(On(), /*private_window=*/true);
  run(host, "user.chain");
  Check(host->log.empty() && host->notices == std::vector<std::string>{"Chain stopped at step 2: not opened, a private window does not open a program: " + world.Shown("tool")},
        "nor in a private window: " + Joined(host->notices) + " / " + Joined(host->log));
  host = host_for(On(), false);
  run(host, "user.shared");
  Check(host->log.empty() && ended && outcome.step == 3 && host->notices.size() == 1 &&
            host->notices[0].starts_with("Shared stopped at step 3: not opened, others can write to the folder ") && host->notices[0].ends_with(": " + world.Shown("shared/x.command")),
        "a program another user could swap refuses the chain: " + Joined(host->notices) + " / " + Joined(host->log));
  Check(host->looked.size() == 1 && host->looked[0].size() == 2, "every path of the chain is looked at, in one look");

  // What may open does: with the switch on a program, and whatever the switch says a document. A path that is not there is left to its step.
  host = host_for(On(), false);
  run(host, "user.chain");
  Check(ended && outcome.ok && Joined(host->log) == "command split.create | open " + tool + " in=tab after_command", "with the switch on the chain runs: " + Joined(host->log));
  host = host_for(Off(), false);
  run(host, "user.docs");
  Check(ended && outcome.ok && Joined(host->log).find("notes.txt") != std::string::npos && Joined(host->log).find("gone") != std::string::npos,
        "documents do not need the switch, and a path that is not there is left to its step: " + Joined(host->log));

  // While the look is out, the chain is running; a window that closes then, or a look that never answers, starts nothing.
  host = host_for(On(), false);
  host->hold_looks = true;
  ended = false;
  Check(Start(actions, host, "user.chain", &outcome, &ended).empty(), "a chain whose look takes a while");
  env.FastForwardBy(base::Seconds(1));
  Check(host->log.empty() && !ended && Start(actions, host, "user.docs") == "Chain is still running", "…has not begun, and counts as running: " + Joined(host->log));
  host->notices.clear();
  host->facts.alive = false;
  std::move(host->held_looks.front()).Run();
  env.FastForwardBy(base::Seconds(1));
  Check(ended && !outcome.ok && host->log.empty() && host->notices.empty(), "a window closed meanwhile is told nothing: " + Joined(host->notices));
  host = host_for(On(), false);
  host->hold_looks = true;
  ended = false;
  Check(Start(actions, host, "user.chain", &outcome, &ended).empty(), "a chain whose look does not answer");
  env.FastForwardBy(base::Seconds(121));
  Check(ended && !outcome.ok && host->notices == std::vector<std::string>{"Chain stopped at step 1: it ran past 120 seconds"}, "…ends at the time limit: " + Joined(host->notices));
  std::move(host->held_looks.front()).Run();
  env.FastForwardBy(base::Seconds(1));
  Check(host->log.empty() && actions.running_for_testing() == 0, "…and a late answer starts nothing");
}

// ---- What a notice says of a long path ----

// A notice has one line: the reason comes right after the command's title, and long paths are cut in the middle.
void ANoticeSaysWhyBeforeALongPath(base::test::TaskEnvironment& env) {
  PathWorld world;
  const std::string deep = "a-folder-with-quite-a-long-name";
  world.Folder(deep, 0755);
  world.Folder(deep + "/Open writable copy.app", 0777);
  const std::string app = world.At(deep + "/Open writable copy.app").value();
  CommandActions actions;
  auto host = HostWith(R"({"commands": [{"id": "user.copy", "title": "Open writable copy", "steps": [{"open": {"path": "{path:here}/Open writable copy.app"}}]}]})");
  host->places.paths = {{"here", world.At(deep).value()}};
  host->config_folder = world.Config();
  Check(Start(actions, host, "user.copy").empty(), "a chain that opens a bundle anyone can write");
  env.FastForwardBy(base::Seconds(1));
  const std::string start = "Open writable copy stopped at step 1: not opened, others can write to it (chmod go-w): ";
  Check(host->notices == std::vector<std::string>{start + config::ShortenedPath(app)}, "the reason, then the path: " + Joined(host->notices));
  Check(config::ShortenedPath(app) != app && config::ShortenedPath(app).ends_with("/Open writable copy.app") && config::ShortenedPath(app).find("\xE2\x80\xA6") != std::string::npos,
        "the path is cut in the middle and keeps the name: " + config::ShortenedPath(app));

  // Behind a link, what is pointed at is shortened too, and both come where they would: the reason, then the path.
  Check(base::CreateSymbolicLink(world.At(deep + "/Open writable copy.app"), world.At(deep + "/A link to the writable copy.app")), "a link to the bundle");
  host = HostWith(R"({"commands": [{"id": "user.link", "title": "Link", "steps": [{"open": {"path": "{path:here}/A link to the writable copy.app"}}]}]})");
  host->places.paths = {{"here", world.At(deep).value()}};
  host->config_folder = world.Config();
  Check(Start(actions, host, "user.link").empty(), "a chain that opens a link to it");
  env.FastForwardBy(base::Seconds(1));
  const std::string pointed = "Link stopped at step 1: not opened, it points at " + config::ShortenedPath(app) + " and others can write to that (chmod go-w): " +
                              config::ShortenedPath(world.At(deep + "/A link to the writable copy.app").value());
  Check(host->notices == std::vector<std::string>{pointed}, "what the link points at: " + Joined(host->notices));

  // A `run` that was not started says the same way, with the folder in its reason shortened too.
  const std::string program = "/srv/a-folder-with-quite-a-long-name/and-another/scripts/standup-notes";
  const std::string folder = "/srv/a-folder-with-quite-a-long-name/and-another/scripts";
  host = HostWith(R"({"commands": [{"id": "user.run", "title": "Standup", "run": [")" + program + R"("]}]})");
  host->programs[program] = {0, base::TimeDelta(), "others can write to the folder " + folder + " (chmod go-w)"};
  Check(Start(actions, host, "user.run").empty(), "a run that is refused");
  env.FastForwardBy(base::Seconds(1));
  const std::string said = "Standup: did not run, others can write to the folder " + config::ShortenedPath(folder) + " (chmod go-w): " + config::ShortenedPath(program);
  Check(config::ShortenedPath(folder) != folder && host->notices == std::vector<std::string>{said}, "a run's refusal: " + Joined(host->notices));
}

#endif  // BUILDFLAG(IS_POSIX)

// ---- An open follows a command ----

void AnOpenThatFollowsACommandIsToldSo(base::test::TaskEnvironment& env) {
  CommandActions actions;
  auto host = HostWith(R"({"commands": [
    {"id": "user.right", "title": "Page On The Right", "steps": ["split.create", {"open": "https://right.example/"}]},
    {"id": "user.waited", "title": "Waited", "steps": ["split.create", {"wait_ms": 100}, {"open": "https://waited.example/"}]},
    {"id": "user.two", "title": "Two", "steps": ["split.create", {"open": "https://one.example/"}, {"open": "https://two.example/"}]},
    {"id": "user.split", "title": "Split Twice", "steps": ["split.create", {"open": {"url": "https://s.example/", "in": "split"}}]},
    {"id": "user.new_window", "title": "Window", "steps": ["split.create", {"open": {"url": "https://w.example/", "in": "window"}}]},
    {"id": "user.nothing_before", "title": "Plain Open", "steps": [{"open": "https://p.example/"}]}]})");
  Start(actions, host, "user.right");
  env.FastForwardBy(base::Seconds(1));
  Check(Joined(host->log) == "command split.create | open https://right.example/ in=tab after_command",
        "the page that follows split.create is told it follows a command, so the pane that command made is where it goes: " + Joined(host->log));
  host->log.clear();
  Start(actions, host, "user.waited");
  env.FastForwardBy(base::Seconds(1));
  Check(Joined(host->log) == "command split.create | open https://waited.example/ in=tab after_command", "…also after a wait: " + Joined(host->log));
  host->log.clear();
  Start(actions, host, "user.two");
  env.FastForwardBy(base::Seconds(1));
  Check(Joined(host->log) == "command split.create | open https://one.example/ in=tab after_command | open https://two.example/ in=tab",
        "…only the first page after it: " + Joined(host->log));
  host->log.clear();
  host->notices.clear();
  CommandRunOutcome outcome;
  bool ended = false;
  Start(actions, host, "user.split", &outcome, &ended);
  env.FastForwardBy(base::Seconds(1));
  Check(ended && !outcome.ok && outcome.step == 2 && host->notices.size() == 1 &&
            host->notices[0] == "Split Twice stopped at step 2: a split cannot be made here: the tab is pinned or already split",
        "a page `in` a split right after split.create stops the chain with the window's reason: " + Joined(host->notices));
  host->log.clear();
  Start(actions, host, "user.new_window");
  env.FastForwardBy(base::Seconds(1));
  Check(Joined(host->log) == "command split.create | open https://w.example/ in=window written after_command", "a page in a window is passed on as it is written: " + Joined(host->log));
  host->log.clear();
  Start(actions, host, "user.nothing_before");
  env.FastForwardBy(base::Seconds(1));
  Check(Joined(host->log) == "open https://p.example/ in=tab", "an open that follows nothing is not told it follows a command: " + Joined(host->log));
}

// ---- One entry on its own ----

void APlainOpenEntryKeepsTheBarsChoice(base::test::TaskEnvironment& env) {
  CommandActions actions;
  auto host = HostWith(R"({"commands": [
    {"id": "user.board", "title": "Board", "url": "https://board.example/"},
    {"id": "user.in_space", "title": "Board In Work", "open": {"url": "https://board.example/work", "space": "Work", "in": "background"}},
    {"id": "user.docs", "title": "Docs", "open": {"path": "{documents}/notes"}},
    {"id": "user.search", "title": "Search", "open": "https://search.example/?q={query}", "aliases": ["se"]},
    {"id": "user.chain", "title": "Chain", "steps": [{"open": "https://chain.example/"}]}]})");
  Check(Start(actions, host, "user.board", nullptr, nullptr, u"", crescent::CommandBarDestination::kBackgroundTab).empty(), "an entry opened with Cmd starts");
  env.FastForwardBy(base::Seconds(1));
  Check(host->log.size() == 1 && host->log[0] == "open https://board.example/ in=tab destination=1", "the bar's choice goes on to the window: " + Joined(host->log));
  host->log.clear();
  Check(Start(actions, host, "user.chain", nullptr, nullptr, u"", crescent::CommandBarDestination::kBackgroundTab).empty(), "a chain started with Cmd starts");
  env.FastForwardBy(base::Seconds(1));
  Check(host->log.size() == 1 && host->log[0] == "open https://chain.example/ in=tab", "…but its steps do not take the bar's choice: " + Joined(host->log));
  host->log.clear();
  Check(Start(actions, host, "user.in_space").empty(), "an open that names a Space and `in`");
  env.FastForwardBy(base::Seconds(1));
  Check(Joined(host->log) == "open https://board.example/work in=background written space=Work", "…passes both on: " + Joined(host->log));
  host->log.clear();
  Check(Start(actions, host, "user.docs").empty(), "an open of a path");
  env.FastForwardBy(base::Seconds(1));
  Check(Joined(host->log) == "open /srv/home/Documents/notes in=tab", "…opens it as the full path: " + Joined(host->log));
  host->log.clear();
  Check(Start(actions, host, "user.search", nullptr, nullptr, u"a b&c").empty(), "an open with {query}");
  env.FastForwardBy(base::Seconds(1));
  Check(Joined(host->log) == "open https://search.example/?q=a%20b%26c in=tab", "…escapes what was typed: " + Joined(host->log));
  host->notices.clear();
  host->open_fails["https://board.example/"] = "something is wrong";
  Start(actions, host, "user.board");
  env.FastForwardBy(base::Seconds(1));
  Check(host->notices.size() == 1 && host->notices[0] == "Board: something is wrong", "an open that fails says so, and why: " + Joined(host->notices));
}

void CancelAllEndsEverything(base::test::TaskEnvironment& env) {
  CommandActions actions;
  auto host = HostWith(R"({"commands": [{"id": "user.hang", "title": "Hang", "steps": [{"run": ["scripts/forever"]}, {"open": "https://never.example/"}]}]})");
  host->programs["scripts/forever"] = {0, base::Minutes(10), ""};
  bool ended = false;
  CommandRunOutcome outcome;
  Check(Start(actions, host, "user.hang", &outcome, &ended).empty(), "a chain that waits for a program starts");
  env.RunUntilIdle();
  actions.CancelAll();
  Check(actions.running_for_testing() == 0 && host->cancelled.size() == 1 && !ended && host->notices.empty(), "CancelAll stops it, cancels its program, and says nothing");
  env.FastForwardBy(base::Minutes(11));
  Check(Joined(host->log).find("never.example") == std::string::npos, "…and nothing more happens");
}

}  // namespace

int main(int argc, char** argv) {
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(300));
    fprintf(stderr, "FAIL the smoke did not finish in 300 seconds (a hang)\n");
    fflush(stderr);
    _exit(3);
  }).detach();
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  TestTimeouts::Initialize();
  Check(base::i18n::InitializeICU(), "ICU starts (the addresses use it)");
  base::test::TaskEnvironment env(base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  EachStepKnowsTheFileThatDeclaresIt(env);
  TheStepsRunInOrderEachOnItsOwnTask(env);
  AFailingStepStopsTheChainAndNothingIsUndone(env);
  AnOptionalStepThatFailsDoesNotStopIt(env);
  AModeStepSwitchesAndAModeThatCannotStopsTheChain(env);
  OneChainRunsInAWindowAtATime(env);
  TheChainStopsAfterTwoMinutes(env);
  AProgramIsFilledFromTheWindowWhenItsStepRuns(env);
  AFilledPathIsCheckedAgain(env);
  TextTheWindowDoesNotHaveRefusesTheRun(env);
  TheNoticeFollowsNotify(env);
  AProgramThatIsNotWaitedForSaysSoWhenItFails(env);
  WhatIsRefusedBeforeAnythingStarts(env);
  AProviderRunsFromARowOnly(env);
  TheWindowGoingAwayEndsAChain(env);
  AnOpenThatFollowsACommandIsToldSo(env);
  APlainOpenEntryKeepsTheBarsChoice(env);
  SitesHoldForAProgramAndAChain(env);
  AChainStepWithNoTextDoesNotStartTheProgram(env);
  APageAStepNeedsAndDoesNotHaveIsSaid(env);
#if BUILDFLAG(IS_POSIX)
  AnOpenPathThatWouldStartAProgramNeedsTheSwitch();
  AFileLocationIsNotOpened();
  WhatMacOSSaysAFileIsCounts();
  ALocationFileMayNameOnlyAWebPageOrAMailAddress();
  AnAliasIsHeldToTheRulesOfWhatItPointsAt();
  AProgramPathKeepsToTheOwnershipRules();
  AnAppInTheHomesApplicationsFolderKeepsTheFolderRules();
  TheProgramOfAnAppIsLookedAtToo();
  AnAppOfTheSystemOpensWithTheSwitchOn(env);
  AChainWithAProgramPathIsRefusedBeforeItsFirstStep(env);
  ANoticeSaysWhyBeforeALongPath(env);
#endif
  CancelAllEndsEverything(env);
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
