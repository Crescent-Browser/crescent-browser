// Copyright 2026 Crescent Authors. MIT License.
// The programs of the sidebar's widgets (script_widgets.h) with a stand-in for the runner, the clock and the windows: one run for every window, the interval, hidden sidebars,
// sleep, two at once, failures and the wait after them, the switch, an entry that changes while it runs, a secret, and no config folder. Then once over a real service, its
// files and the real runner. When a widget is due and what its line says are tested in the core (script_widgets_test.cc); this is about what the browser does with it.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/callback_list.h"
#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/i18n/icu_util.h"
#include "base/memory/raw_ptr.h"
#include "base/run_loop.h"
#include "base/strings/string_number_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool/thread_pool_instance.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "crescent/config_service.h"
#include "crescent/script_runner.h"
#include "crescent/script_widgets.h"
#include "crescent/secret_source.h"
#include <native/core/config/layout_map.h>
#include <native/core/config/mod_widgets.h>
#include <native/core/config/program_queue.h>
#include <native/core/config/program_rules.h>
#include <native/core/config/script_widgets.h>
#include <native/core/config/toml.h>

namespace {

namespace config = crescent::config;
using crescent::ScriptRequest;
using crescent::ScriptResult;
using crescent::ScriptWidgets;

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  std::cout << "FAIL " << what << std::endl;
}
void CheckText(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\""); }

// The browser as the widgets see it. What the test sets is in here, and what was asked of it.
struct Fake {
  Fake();
  ~Fake();
  std::optional<config::LayoutResolved> layout;
  config::CommandContext places;
  std::string refusal;
  bool folder = true;  // there is a config folder
  base::TimeDelta slept;  // what the wall clock is ahead of the ticks
  struct Asked {
    Asked();
    Asked(Asked&&);
    Asked& operator=(Asked&&);
    ~Asked();
    ScriptRequest request;
    base::OnceCallback<void(ScriptResult)> done;
    bool cancelled = false;
    bool started = false;  // it has a process: CancelUnlessStarted leaves it
  };
  std::map<uint64_t, Asked> asked;  // by the runner's number; each stays after it was answered
  std::vector<config::ProgramEntry> declared;
  int declarations = 0;
};
Fake::Fake() {
  places.home = "/home";
  places.config_folder = "/config";
}
Fake::~Fake() = default;
Fake::Asked::Asked() = default;
Fake::Asked::Asked(Asked&&) = default;
Fake::Asked& Fake::Asked::operator=(Asked&&) = default;
Fake::Asked::~Asked() = default;

class FakePlatform final : public crescent::ScriptWidgetsPlatform {
 public:
  explicit FakePlatform(Fake* fake) : fake_(fake) {}
  void SetService(crescent::ConfigService*) override {}
  const config::LayoutResolved* Layout() override { return fake_->layout ? &*fake_->layout : nullptr; }
  config::CommandContext Places() override { return fake_->places; }
  std::string ProgramsRefusal() override { return fake_->refusal; }
  base::FilePath DeclaredIn(const std::string& file) override { return fake_->folder ? base::FilePath(FILE_PATH_LITERAL("config")).AppendASCII(file) : base::FilePath(); }
  uint64_t Run(ScriptRequest request, base::OnceCallback<void(ScriptResult)> done) override {
    Fake::Asked one;
    one.request = std::move(request);
    one.done = std::move(done);
    const uint64_t run = fake_->asked.size() + 100;
    fake_->asked[run] = std::move(one);
    return run;
  }
  void Cancel(uint64_t run) override { fake_->asked[run].cancelled = true; }
  void CancelUnlessStarted(uint64_t run) override {
    if (!fake_->asked[run].started) fake_->asked[run].cancelled = true;
  }
  void Declare(std::vector<config::ProgramEntry> programs) override {
    fake_->declared = std::move(programs);
    ++fake_->declarations;
  }
  config::WidgetClock Now() override {
    const int64_t ticks = (base::TimeTicks::Now() - base::TimeTicks()).InMilliseconds();
    return {ticks, ticks + fake_->slept.InMilliseconds()};
  }
  std::string ClockText() override { return "10:42"; }

 private:
  const raw_ptr<Fake> fake_;
};

ScriptResult Printed(const std::string& out) {
  ScriptResult result;
  result.started = true;
  result.run.outcome = config::HookRun::Outcome::kExited;
  result.run.code = 0;
  result.out = out;
  return result;
}
ScriptResult ExitedWith(int code) {
  ScriptResult result = Printed("half a text");
  result.run.code = code;
  return result;
}
ScriptResult Skipped(const std::string& why, bool cancelled = false) {
  ScriptResult result;
  result.skipped = why;
  result.cancelled = cancelled;
  return result;
}

std::string Widget(const std::string& id, const std::string& more = "interval = \"30s\"\n", const std::string& slot = "sidebar.top") {
  return "[widget." + id + "]\nslot = \"" + slot + "\"\nexec = [\"scripts/" + id + "\"]\n" + more;
}

// One browser: its widgets, and two windows, each with a place that shows the top slot while the test says so.
struct World {
  explicit World(const std::string& shared, const std::string& local = std::string()) : widgets(std::make_unique<FakePlatform>(&fake)) {
    Read(shared, local);
    for (bool* shows : {&first, &second}) {
      places.push_back(widgets.AddPlace(base::BindLambdaForTesting([shows](config::WidgetSlotsShown* shown) {
        if (*shows) shown->top = true;
      })));
    }
    changes = widgets.OnChanged(base::BindLambdaForTesting([this] { ++told; }));
    widgets.FilesChanged();
    env.RunUntilIdle();
  }
  ~World() = default;

  void Read(const std::string& shared, const std::string& local = std::string()) {
    const config::ParseResult a = config::Parse(shared);
    const config::ParseResult b = config::Parse(local);
    Check(a.ok && b.ok, "the test's files parse");
    fake.layout = config::CombineLayoutFiles(a.value, b.value, {}, {}, &fake.places).resolved;
  }
  void Change(const std::string& shared, const std::string& local = std::string()) {
    Read(shared, local);
    widgets.FilesChanged();
    env.RunUntilIdle();
  }
  // The runs that have no answer yet, by the widget's id, a cancelled one with a mark.
  std::string Going() const {
    std::string out;
    for (const auto& [run, one] : fake.asked) {
      if (one.done) out += (out.empty() ? "" : " ") + one.request.id + (one.cancelled ? "(stopped)" : "");
    }
    return out;
  }
  size_t Runs() const { return fake.asked.size(); }
  // Answers the oldest run of `id` that waits for an answer.
  void Answer(const std::string& id, ScriptResult result) {
    for (auto& [run, one] : fake.asked) {
      if (!one.done || one.request.id != id) continue;
      std::move(one.done).Run(std::move(result));
      env.RunUntilIdle();
      return;
    }
    Check(false, id + " runs, so that it can answer");
  }
  // The lines of the top slot.
  std::string Lines() const {
    std::string out;
    for (const config::WidgetRow& row : config::BuildWidgetRows(*fake.layout, config::WidgetSlot::kSidebarTop, widgets.source())) {
      out += (out.empty() ? "" : " | ") + row.text + (row.stale ? " (stale)" : "");
    }
    return out;
  }
  void Wait(int seconds) { env.FastForwardBy(base::Seconds(seconds)); }

  base::test::TaskEnvironment env{base::test::TaskEnvironment::TimeSource::MOCK_TIME};
  Fake fake;
  bool first = true;
  bool second = false;
  int told = 0;
  ScriptWidgets widgets;
  std::vector<base::CallbackListSubscription> places;
  base::CallbackListSubscription changes;
};

void OneRunForEveryWindow() {
  World w(Widget("prs"));
  w.second = true;
  w.widgets.LookSoon();
  w.widgets.LookSoon();
  w.env.RunUntilIdle();
  CheckText(w.Going(), "prs", "two windows show it: one run");
  const ScriptRequest& request = w.fake.asked.begin()->second.request;
  Check(request.kind == crescent::ScriptKind::kWidget && request.argv == std::vector<std::string>{"scripts/prs"} && request.secrets.empty(), "asked of the runner as a widget");
  Check(request.declared_in == base::FilePath(FILE_PATH_LITERAL("config")).AppendASCII("layout.toml"), "with the file that declares it");
  CheckText(w.Lines(), "", "no line before it answers");
  w.told = 0;
  w.Answer("prs", Printed("3 open\n"));
  CheckText(w.Lines(), "3 open", "its text is the line");
  Check(w.told == 1, "and the windows are told once");
  w.Wait(29);
  Check(w.Runs() == 1, "not again before the interval");
  w.Wait(2);
  Check(w.Runs() == 2, "and at the interval once");
  w.told = 0;
  w.Answer("prs", Printed("3 open"));
  Check(w.told == 0, "the same text again tells nobody");
  w.Wait(31);
  w.Answer("prs", Printed("4 open"));
  CheckText(w.Lines(), "4 open", "another text is shown");
}

void NothingWhileNoWindowShowsIt() {
  World w(Widget("prs") + Widget("low", "", "sidebar.bottom"));
  CheckText(w.Going(), "prs", "the slot that no window shows runs nothing");
  w.Answer("prs", Printed("a"));
  w.first = false;
  w.Wait(3600);
  Check(w.Runs() == 1, "a hidden sidebar: nothing for an hour");
  w.first = true;
  w.widgets.LookSoon();
  w.env.RunUntilIdle();
  Check(w.Runs() == 2, "shown again: one run at once, and not one for each interval");
  w.Answer("prs", Printed("b"));
  Check(w.Runs() == 2, "and no other");
  w.places.clear();
  w.Wait(3600);
  Check(w.Runs() == 2, "nor with no window left");
}

void NobodyLeftToRunFor() {
  World w(Widget("a") + Widget("b"));
  w.fake.asked.begin()->second.started = true;
  w.first = false;
  w.widgets.LookSoon();
  w.env.RunUntilIdle();
  CheckText(w.Going(), "a b(stopped)", "the sidebar is hidden: the request that has not started is taken back, and the program that runs goes on");
  w.Answer("b", Skipped(config::kCancelledMessage, true));
  w.Answer("a", Printed("a"));
  CheckText(w.Going(), "", "nothing is asked for again while it is hidden");
  w.first = true;
  w.widgets.LookSoon();
  w.env.RunUntilIdle();
  CheckText(w.Going(), "b", "shown again: the one that did not run is due, and the other is not");
  CheckText(w.Lines(), "a", "whose text is there");
  w.places.clear();
  w.env.RunUntilIdle();
  CheckText(w.Going(), "b(stopped)", "the last window closes: at once, and not at the next look");
}

void HiddenByAMode() {
  World w(Widget("prs"));
  w.Answer("prs", Printed("old"));
  w.Wait(31);
  w.Change(Widget("prs", "interval = \"30s\"\nhidden = true\n"));
  CheckText(w.Going(), "prs(stopped)", "hidden while it runs: the run is stopped");
  w.Change(Widget("prs"));
  w.Answer("prs", Printed("from the hidden time"));
  CheckText(w.Lines(), "old", "its answer is dropped");
  CheckText(w.Going(), "prs", "and it runs again");
}

void ARefusalIsListed() {
  World w(Widget("prs"));
  Check(w.fake.declared.size() == 1 && w.fake.declared[0].skipped.empty(), "nothing is known against it");
  w.Answer("prs", Skipped("others can change it"));
  CheckText(w.fake.declared[0].skipped, "others can change it", "why the runner did not start it is in config-status.json");
  w.Wait(61);
  w.Answer("prs", Printed("a"));
  CheckText(w.fake.declared[0].skipped, "", "until it runs");
}

void AfterSleep() {
  World w(Widget("prs", "interval = \"10m\"\n"));
  w.Answer("prs", Printed("a"));
  w.Wait(60);
  Check(w.Runs() == 1, "not due");
  w.fake.slept = base::Hours(8);
  w.Wait(6);
  Check(w.Runs() == 2, "the computer slept for eight hours: one run");
  w.Answer("prs", Printed("b"));
  w.Wait(60);
  Check(w.Runs() == 2, "and no more until the next interval");
}

void TwoAtOnceAndNeverOneTwice() {
  World w(Widget("a") + Widget("b") + Widget("c"));
  CheckText(w.Going(), "a b", "two run at once");
  w.Wait(120);
  CheckText(w.Going(), "a b", "a slow program is not started again");
  w.Answer("a", Printed("a"));
  CheckText(w.Going(), "b c", "its end makes room for the one that waits");
  w.Answer("b", Skipped(config::kWidgetsBusyMessage));
  CheckText(w.Going(), "c", "a tick that found no room is not asked again at once");
  CheckText(w.Lines(), "a", "and is no failure");
  w.Wait(6);
  CheckText(w.Going(), "c b", "but at the next look");
}

void AFailureKeepsTheTextAndBacksOff() {
  World w(Widget("prs"));
  w.Answer("prs", Printed("3 open"));
  w.Wait(31);
  w.Answer("prs", ExitedWith(2));
  CheckText(w.Lines(), "3 open (stale)", "the last text stays, marked");
  const std::vector<config::WidgetRow> rows = config::BuildWidgetRows(*w.fake.layout, config::WidgetSlot::kSidebarTop, w.widgets.source());
  Check(rows.size() == 1 && rows[0].tooltip.find("scripts/prs exited with 2 at 10:42") != std::string::npos, "and the tooltip says why");
  w.Wait(45);
  Check(w.Runs() == 2, "not tried again after the interval");
  w.Wait(20);
  Check(w.Runs() == 3, "but after twice that");
  ScriptResult long_run = ExitedWith(0);
  long_run.run.outcome = config::HookRun::Outcome::kTimedOut;
  w.Answer("prs", std::move(long_run));
  CheckText(w.Lines(), "3 open (stale)", "one that took too long is a failure too");
  w.Wait(125);
  ScriptResult much = Printed("x");
  much.over_limit = true;
  w.Answer("prs", std::move(much));
  CheckText(w.Lines(), "3 open (stale)", "and one that printed too much");
  w.Wait(245);
  w.Answer("prs", Printed("2 open"));
  CheckText(w.Lines(), "2 open", "one that works is up to date");
}

void TheSwitch() {
  World w(Widget("a") + Widget("b"));
  Check(w.fake.declared.size() == 2 && w.fake.declared[0].skipped.empty(), "both are listed in config-status.json");
  w.Answer("a", Printed("a"));
  w.fake.refusal = config::kProgramsSwitchMessage;
  w.widgets.LookSoon();
  w.env.RunUntilIdle();
  CheckText(w.Going(), "b(stopped)", "the switch goes off: what runs is stopped");
  CheckText(w.Lines(), "", "and the lines go");
  Check(w.fake.declared.size() == 2 && w.fake.declared[0].skipped == config::kProgramsSwitchMessage, "each is listed with why it does not run");
  w.Answer("b", Skipped(config::kCancelledMessage, true));
  w.Wait(3600);
  Check(w.Runs() == 2, "nothing runs while it is off");
  w.fake.refusal.clear();
  w.widgets.LookSoon();
  w.env.RunUntilIdle();
  CheckText(w.Going(), "a b", "turned on, both run at once");
}

void AnEntryThatChangesWhileItRuns() {
  World w(Widget("prs"));
  w.Change(Widget("prs"), Widget("prs", "interval = \"1m\"\n"));
  CheckText(w.Going(), "prs(stopped)", "the local file declares it now: the run is stopped, and no other starts beside it");
  w.Answer("prs", Printed("an old answer"));
  CheckText(w.Lines(), "", "what it says is dropped");
  CheckText(w.Going(), "prs", "and the new one runs");
  Check(w.fake.asked.rbegin()->second.request.declared_in.BaseName().AsUTF8Unsafe() == "layout.toml" &&
            w.fake.asked.rbegin()->second.request.declared_in.DirName().BaseName().AsUTF8Unsafe() == "local",
        "as the local file's");
  w.Answer("prs", Printed("new"));
  CheckText(w.Lines(), "new", "with its own answer");
  w.told = 0;
  w.Change(Widget("other"));
  Check(w.told > 0, "a widget that goes is told");
  CheckText(w.Lines(), "", "and its line is gone");
  w.Change("");
  w.Answer("other", Skipped(config::kCancelledMessage, true));
  w.Wait(3600);
  Check(w.Runs() == 3, "with no widget left nothing runs");
  Check(w.env.NextTaskIsDelayed() == false && w.env.GetPendingMainThreadTaskCount() == 0, "and no timer is kept");
}

void TheProgramsPath() {
  World w(Widget("prs"));
  ScriptResult result = Printed("x");
  result.resolved = "/config/scripts/prs";
  const int before = w.fake.declarations;
  w.Answer("prs", std::move(result));
  Check(w.fake.declarations == before + 1 && w.fake.declared.size() == 1 && w.fake.declared[0].resolved == "/config/scripts/prs", "the list knows where the program is, for its last run");
  w.Wait(31);
  Check(w.fake.declarations == before + 1, "and is not told the same again");
}

void ASecretThatChanges() {
  World w(Widget("prs", "interval = \"1h\"\nsecrets = [\"TOKEN\"]\n"));
  Check(w.fake.asked.begin()->second.request.secrets == std::vector<std::string>{"TOKEN"}, "the runner is asked for the secret");
  w.Answer("prs", Printed("a"));
  w.widgets.SecretChanged("OTHER");
  w.env.RunUntilIdle();
  Check(w.Runs() == 1, "another secret is nothing to it");
  w.widgets.SecretChanged("TOKEN");
  w.env.RunUntilIdle();
  Check(w.Runs() == 2, "its own: it runs again at once");
  CheckText(w.Lines(), "a", "with its text kept until then");
  w.widgets.SecretChanged("");
  w.env.RunUntilIdle();
  CheckText(w.Going(), "prs(stopped)", "a run with the old value is stopped");
  w.Answer("prs", Printed("with the old value"));
  CheckText(w.Lines(), "a", "and its answer dropped");
  CheckText(w.Going(), "prs", "and it is asked again");
}

void NoConfigFolder() {
  World w(Widget("prs"));
  w.Answer("prs", Printed("a"));
  w.fake.folder = false;
  w.Wait(3600);
  Check(w.Runs() == 1, "with no config folder (safe mode) nothing is started");
}

#if BUILDFLAG(IS_POSIX)
template <typename Condition>
bool WaitUntil(Condition condition) {
  const base::TimeTicks deadline = base::TimeTicks::Now() + base::Seconds(30);
  while (!condition()) {
    if (base::TimeTicks::Now() > deadline) return false;
    base::RunLoop loop;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), base::Milliseconds(20));
    loop.Run();
  }
  return true;
}

// The browser's own ScriptWidgets over a real service: layout.toml, a program in scripts/, and config-status.json.
void TheServiceAndTheRunner() {
  base::test::TaskEnvironment env;
  base::ScopedTempDir dir;
  Check(dir.CreateUniqueTempDir(), "a temporary folder");
  crescent::ConfigServiceOptions options;
  options.config_folder = dir.GetPath().AppendASCII("config");
  options.defaults_folder = dir.GetPath().AppendASCII("defaults");
  options.status_file = dir.GetPath().AppendASCII("user-data").AppendASCII("config-status.json");
  options.debounce = base::Milliseconds(40);
  const base::FilePath scripts = options.config_folder.AppendASCII("scripts");
  for (const base::FilePath& folder : {options.config_folder, options.defaults_folder, scripts}) {
    Check(base::CreateDirectory(folder) && base::SetPosixFilePermissions(folder, 0755), "a folder");
  }
  const base::FilePath program = scripts.AppendASCII("prs");
  Check(base::WriteFile(program, "#!/bin/sh\necho \"$CRESCENT_KIND $CRESCENT_ID $1\"\n") && base::SetPosixFilePermissions(program, 0755), "the program");
  const base::FilePath layout = options.config_folder.AppendASCII("layout.toml");
  Check(base::WriteFile(layout, "[widget.prs]\nslot = \"sidebar.top\"\nexec = [\"scripts/prs\", \"$HOME *\"]\n") && base::SetPosixFilePermissions(layout, 0644), "layout.toml");
  const auto status = [&options] {
    std::string text;
    base::ReadFileToString(options.status_file, &text);
    return text;
  };
  ScriptWidgets& widgets = ScriptWidgets::Get();
  crescent::ScriptRunner& runner = crescent::ScriptRunner::Get();
  bool shows = true;
  const base::CallbackListSubscription place = widgets.AddPlace(base::BindLambdaForTesting([&shows](config::WidgetSlotsShown* shown) { shown->top = shows; }));
  {
    crescent::ConfigService service(options);
    widgets.Attach(&service);
    runner.Attach(&service);
    service.Start();
    const auto line = [&]() -> std::string {
      const config::LayoutResolved* resolved = service.layout_resolved();
      if (!resolved) return "no layout";
      const std::vector<config::WidgetRow> rows = config::BuildWidgetRows(*resolved, config::WidgetSlot::kSidebarTop, widgets.source());
      return rows.empty() ? "no line" : rows.front().text;
    };
    Check(WaitUntil([&] { return status().find(config::kProgramsSwitchMessage) != std::string::npos; }), "the switch is off: config-status.json says why it does not run");
    CheckText(line(), "no line", "and there is no line");
    runner.SetAllowed(true);
    widgets.LookSoon();
    Check(WaitUntil([&] { return line() != "no line"; }), "the switch is on: the program runs");
    CheckText(line(), "widget prs $HOME *", "as a widget, with its argument as it is written");
    Check(WaitUntil([&] { return status().find("lastRun") != std::string::npos; }), "config-status.json has its last run");
    Check(status().find("$HOME *") == std::string::npos, "and nothing of what it printed: " + status());
    // Nobody else may write the file that declares a program.
    Check(base::SetPosixFilePermissions(layout, 0666), "layout.toml can be written by others");
    Check(base::WriteFile(layout, "[widget.prs]\nslot = \"sidebar.top\"\nexec = [\"scripts/prs\", \"two\"]\n"), "and changes");
    service.EnsureFolderExists(base::BindLambdaForTesting([](bool) {}));  // the service reads what is on disk
    Check(WaitUntil([&] { return line() == "prs"; }), "its programs do not run: the line has the widget's name and no text");
    const std::string tooltip = config::BuildWidgetRows(*service.layout_resolved(), config::WidgetSlot::kSidebarTop, widgets.source()).front().tooltip;
    const std::string why = tooltip.substr(tooltip.find('\n') + 1, tooltip.size() - tooltip.find('\n') - 2);  // without its full stop
    Check(!why.empty() && WaitUntil([&] { return status().find(why) != std::string::npos; }), "config-status.json says why, as the tooltip does: " + why);
    runner.SetAllowed(false);
    widgets.Detach(&service);
    CheckText(line(), "no line", "a browser that ends keeps no line");
    runner.Detach(&service);
  }

  // The service goes while the program runs, and another one comes in the same process.
  const base::FilePath started = dir.GetPath().AppendASCII("started");
  const auto starts = [&started] {
    std::string text;
    base::ReadFileToString(started, &text);
    return text.size();
  };
  Check(base::WriteFile(program, "#!/bin/sh\nprintf x >> '" + started.AsUTF8Unsafe() + "'\nexec sleep 30\n") && base::WriteFile(layout, "[widget.prs]\nslot = \"sidebar.top\"\nexec = [\"scripts/prs\"]\n") &&
            base::SetPosixFilePermissions(layout, 0644),
        "a program that takes its time");
  runner.SetAllowed(true);
  for (size_t turn = 1; turn <= 2; ++turn) {
    crescent::ConfigService service(options);
    widgets.Attach(&service);
    runner.Attach(&service);
    service.Start();
    Check(WaitUntil([&] { return starts() == turn; }), "it runs after start " + base::NumberToString(turn) + " of the service");
    widgets.Detach(&service);
    runner.Detach(&service);
  }

  // The last sidebar goes while the runner waits for a secret.
  std::vector<base::OnceCallback<void(crescent::SecretAnswer)>> held;
  runner.SetSecretSource(base::BindLambdaForTesting([&held](const std::vector<std::string>&, base::OnceCallback<void(crescent::SecretAnswer)> done) { held.push_back(std::move(done)); }));
  const auto give = [&held] {
    if (held.empty()) return;
    crescent::SecretAnswer answer;
    answer.values = {{"TOKEN", "1"}};
    std::move(held.back()).Run(std::move(answer));
  };
  const auto places_held = [&runner] {
    std::optional<size_t> places;
    runner.PlacesHeldForTesting(base::BindLambdaForTesting([&places](size_t answer) { places = answer; }));
    WaitUntil([&] { return places.has_value(); });
    return places.value_or(1000);
  };
  Check(base::WriteFile(layout, "[widget.prs]\nslot = \"sidebar.top\"\nexec = [\"scripts/prs\"]\nsecrets = [\"TOKEN\"]\n"), "it names a secret");
  {
    crescent::ConfigService service(options);
    widgets.Attach(&service);
    runner.Attach(&service);
    service.Start();
    Check(WaitUntil([&] { return held.size() == 1; }), "the secret is being read");
    shows = false;
    widgets.LookSoon();
    base::RunLoop().RunUntilIdle();
    give();
    Check(WaitUntil([&] { return places_held() == 0; }), "the runner is done with it");
    Check(starts() == 2, "and has not started it");
    shows = true;
    widgets.LookSoon();
    Check(WaitUntil([&] { return held.size() == 2; }), "a sidebar is shown again");
    give();
    Check(WaitUntil([&] { return starts() == 3; }), "and it runs");
    shows = false;
    widgets.LookSoon();
    base::RunLoop().RunUntilIdle();
    Check(places_held() == 1, "a program that runs goes on when the sidebar is hidden");
    widgets.Detach(&service);
    runner.SetSecretSource(crescent::SecretSource());
    runner.SetAllowed(false);
    runner.Detach(&service);
  }
  // Whatever the service wrote last finishes before the folder goes.
  base::ThreadPoolInstance::Get()->FlushForTesting();
}
#endif

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager at_exit;
  base::CommandLine::Init(argc, argv);
  // Not this computer's own desktop theme.
  base::CommandLine::ForCurrentProcess()->AppendSwitchASCII(crescent::kOmarchyStateDirSwitch, "/nonexistent/omarchy");
  TestTimeouts::Initialize();
  Check(base::i18n::InitializeICU(), "ICU starts (the times are written with it)");
  OneRunForEveryWindow();
  NothingWhileNoWindowShowsIt();
  NobodyLeftToRunFor();
  HiddenByAMode();
  ARefusalIsListed();
  AfterSleep();
  TwoAtOnceAndNeverOneTwice();
  AFailureKeepsTheTextAndBacksOff();
  TheSwitch();
  AnEntryThatChangesWhileItRuns();
  TheProgramsPath();
  ASecretThatChanges();
  NoConfigFolder();
#if BUILDFLAG(IS_POSIX)
  TheServiceAndTheRunner();
#endif
  std::cout << "script widgets: " << g_checks << " checks, " << g_failures << " failures" << std::endl;
  return g_failures == 0 ? 0 : 1;
}
