// Copyright 2026 Crescent Authors. MIT License.
// The steps of commands.jsonc's entries (crescent/command_actions.h), with a fake window and a fake program runner, on mock time. Nothing starts a process or touches the
// person's folders: the window is a list of what it was asked to do, and a program is a number of seconds and an exit code. Only the test of what an `open` path is writes
// files, in a temporary folder.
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
//   * an `open` path that would start a program needs Run my programs and a normal window;
//   * a provider is not run (the browser runs a url, an open, a steps and a run entry), and a step that names one is refused;
//   * a command of the registry followed by an open (split.create, then a page): the open is told it follows a command, and only the open right after it.
// Each test ends with the number of checks and failures, as the other smokes do.
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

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

namespace {

using crescent::CommandActions;
using crescent::CommandActionsHost;
using crescent::CommandOpenRequest;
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
  base::FilePath DeclaredIn() const override { return base::FilePath("/srv/config/commands.jsonc"); }
  std::string ProgramsRefusal() const override { return programs_refusal; }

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
  Check(host->notices.size() == 1 && host->notices[0] == "Skipped stopped at step 1: scripts/gone did not run: it is not there", "…says that it did not run, and why: " + Joined(host->notices));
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
    {"id": "user.note", "title": "Note", "run": ["scripts/note", "{url}", "{host}", "{title}", "{space}", "{query}", "{downloads}/n-{title}.md"], "aliases": ["nt"], "timeout": 10},
    {"id": "user.chain", "title": "Chain", "steps": [{"wait_ms": 100}, {"run": ["scripts/note", "{title}"]}]}]})");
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
  Check(ended && outcome.ok && host->notices.empty(), "…and a good run says nothing");

  // A step of a chain is filled when it runs, from the tab as it is then, and has the command's own time.
  host->requests.clear();
  ended = false;
  Check(Start(actions, host, "user.chain", &outcome, &ended).empty(), "a chain with a run step starts");
  host->facts.title = "Changed during the wait";
  env.FastForwardBy(base::Seconds(1));
  Check(host->requests.size() == 1 && host->requests[0].argv == std::vector<std::string>{"scripts/note", "Changed during the wait"} && host->requests[0].timeout.is_zero() && host->requests[0].id == "user.chain",
        "a run step is filled when it runs, with the command's own time limit, under the chain's id");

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

// ---- A provider is not run ----

// The browser runs four of the five kinds: a url, an open, a steps and a run entry. A provider (live rows in the bar) comes in a later version, so the runner refuses one
// before anything starts, and a step that names one (the core already refuses that when the file is read; the file can change while the chain is waiting) is told so.
void AProviderIsNotRun(base::test::TaskEnvironment& env) {
  CommandActions actions;
  auto host = HostWith(R"({"commands": [
    {"id": "user.issues", "title": "Issues", "aliases": ["is"], "provider": {"run": ["scripts/issues", "{query}"]}},
    {"id": "user.chain", "title": "Chain", "steps": ["split.create", {"open": "https://after.example/"}]}]})");
  Check(host->entries.size() == 2 && host->entries[0].kind == config::CommandKind::kProvider && !config::CommandRunsInBrowser(host->entries[0]), "a provider reads cleanly and the browser does not run it");
  std::string refused = Start(actions, host, "user.issues", nullptr, nullptr, u"login");
  Check(refused == "Issues: the browser does not run a provider yet" && host->notices.size() == 1 && host->notices[0] == refused && host->log.empty() && host->requests.empty(),
        "Return on a provider starts nothing and says why: " + refused);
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

void AnOpenPathThatWouldStartAProgramNeedsTheSwitch() {
  base::ScopedTempDir dir;
  Check(dir.CreateUniqueTempDir(), "a temporary folder");
  const auto at = [&dir](const char* name) { return dir.GetPath().AppendASCII(name); };
  const auto file = [&at](const char* name, int mode) {
    Check(base::WriteFile(at(name), "text\n") && base::SetPosixFilePermissions(at(name), mode), std::string("writing ") + name);
  };
  Check(base::CreateDirectory(at("Tool.app")) && base::CreateDirectory(at("plain")), "an app folder and a plain one");
  file("tool", 0755);
  file("group-only", 0614);
  file("run.command", 0644);
  file("a.terminal", 0644);
  file("notes.txt", 0644);
  Check(base::CreateSymbolicLink(at("tool"), at("link.txt")) && base::CreateSymbolicLink(at("notes.txt"), at("doc.command")), "two links");

  const std::string off = config::ProgramStartRefusal(config::Os::kMac, /*allowed=*/false);
  const std::string on = config::ProgramStartRefusal(config::Os::kMac, /*allowed=*/true);
  // link.txt is a program because what it leads to is one; doc.command is a document for the same reason.
  for (const char* name : {"Tool.app", "tool", "group-only", "run.command", "a.terminal", "link.txt"}) {
    const crescent::CommandPathFacts facts = crescent::LookAtCommandPath(at(name));
    const std::string shown = at(name).value();
    Check(facts.exists && facts.program, std::string(name) + " starts a program");
    Check(crescent::CommandPathRefusal(at(name), facts, /*private_window=*/false, off) == shown + " opens a program: turn on Run my programs", std::string(name) + " does not open while the switch is off");
    Check(crescent::CommandPathRefusal(at(name), facts, false, on).empty(), std::string(name) + " opens with the switch on");
    Check(crescent::CommandPathRefusal(at(name), facts, /*private_window=*/true, on) == shown + " opens a program, which a private window does not do", std::string(name) + " does not open in a private window");
  }
  for (const char* name : {"plain", "notes.txt", "doc.command"}) {
    const crescent::CommandPathFacts facts = crescent::LookAtCommandPath(at(name));
    Check(facts.exists && !facts.program, std::string(name) + " starts nothing");
    for (const bool private_window : {false, true}) {
      Check(crescent::CommandPathRefusal(at(name), facts, private_window, off).empty() && crescent::CommandPathRefusal(at(name), facts, private_window, on).empty(),
            std::string(name) + " opens whatever the switch says");
    }
  }
  const crescent::CommandPathFacts folder = crescent::LookAtCommandPath(at("Tool.app"));
  const crescent::CommandPathFacts linked = crescent::LookAtCommandPath(at("link.txt"));
  Check(folder.folder && !linked.folder && linked.real == base::MakeAbsoluteFilePath(at("tool")), "the path that is opened is the one that was looked at, links followed");
  const crescent::CommandPathFacts missing = crescent::LookAtCommandPath(at("gone"));
  Check(!missing.exists && crescent::CommandPathRefusal(at("gone"), missing, false, on) == at("gone").value() + " is not there", "a path with nothing there says so");
}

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
  TheStepsRunInOrderEachOnItsOwnTask(env);
  AFailingStepStopsTheChainAndNothingIsUndone(env);
  AnOptionalStepThatFailsDoesNotStopIt(env);
  OneChainRunsInAWindowAtATime(env);
  TheChainStopsAfterTwoMinutes(env);
  AProgramIsFilledFromTheWindowWhenItsStepRuns(env);
  AFilledPathIsCheckedAgain(env);
  TextTheWindowDoesNotHaveRefusesTheRun(env);
  TheNoticeFollowsNotify(env);
  AProgramThatIsNotWaitedForSaysSoWhenItFails(env);
  WhatIsRefusedBeforeAnythingStarts(env);
  AProviderIsNotRun(env);
  TheWindowGoingAwayEndsAChain(env);
  AnOpenThatFollowsACommandIsToldSo(env);
  APlainOpenEntryKeepsTheBarsChoice(env);
  SitesHoldForAProgramAndAChain(env);
  AChainStepWithNoTextDoesNotStartTheProgram(env);
  APageAStepNeedsAndDoesNotHaveIsSaid(env);
  AnOpenPathThatWouldStartAProgramNeedsTheSwitch();
  CancelAllEndsEverything(env);
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
