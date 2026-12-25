// Copyright 2026 Crescent Authors. MIT License.
// The sidebar's lines of the person's programs (script_widgets.h): the wait after failures, the two clocks and sleep, which windows count, which widget is due and when, one
// run at a time, what a change of layout.toml, of its declaring file, of a place or of a secret does, what a run that ended does to the line, what the line says, and one
// order together with the mods' lines.
#include <cstdint>
#include <cstdio>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "native/core/config/layout_map.h"
#include "native/core/config/mod_widgets.h"
#include "native/core/config/program_queue.h"
#include "native/core/config/program_rules.h"
#include "native/core/config/script_widgets.h"
#include "native/core/config/toml.h"

using namespace crescent::config;

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL: %s\n", what.c_str());
  }
}

void CheckEq(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\""); }

Value Toml(const std::string& text) {
  const ParseResult parsed = Parse(text);
  Check(parsed.ok, "the test's TOML parses: " + text);
  return parsed.ok ? parsed.value : Value();
}

CommandContext Places(const std::string& tools = "") {
  CommandContext context;
  context.home = "/home/ada";
  context.config_folder = "/config";
  if (!tools.empty()) context.paths = {{"tools", tools}};
  return context;
}

LayoutResolved Layout(const std::string& text, const std::string& local = "", const CommandContext& context = Places()) {
  return CombineLayoutFiles(Toml(text), Toml(local), {}, {}, &context).resolved;
}

std::string Widget(const std::string& id, const std::string& more = "", const std::string& slot = "sidebar.top") {
  return "[widget." + id + "]\nslot = \"" + slot + "\"\nexec = [\"scripts/" + id + "\"]\n" + more;
}

constexpr WidgetSlotsShown kTop{true, false};
constexpr WidgetSlotsShown kBoth{true, true};

// Both clocks at `seconds`.
WidgetClock At(int64_t seconds) { return {seconds * 1000, 1'000'000'000 + seconds * 1000}; }

std::string Ids(const std::vector<std::string>& ids) {
  std::string out;
  for (const std::string& id : ids) out += (out.empty() ? "" : " ") + id;
  return out;
}

bool Follow(ScriptWidgetSource& source, const LayoutResolved& layout, const CommandContext& context = Places(), std::vector<uint64_t>* stop = nullptr) {
  bool changed = false;
  std::vector<uint64_t> stopped = source.Follow(layout, context, &changed);
  if (stop) *stop = std::move(stopped);
  return changed;
}

WidgetRunEnd Printed(const std::string& out, const std::string& at = "10:32") {
  WidgetRunEnd end;
  end.ok = true;
  end.started = true;
  end.out = out;
  end.at = at;
  return end;
}

WidgetRunEnd Failed(const std::string& what, const std::string& at = "10:42", bool started = true) {
  WidgetRunEnd end;
  end.started = started;
  end.what = what;
  end.at = at;
  return end;
}

// Starts `id` at `seconds` and ends it.
bool RunOnce(ScriptWidgetSource& source, const std::string& id, int64_t seconds, const WidgetRunEnd& end) {
  const std::optional<WidgetRun> run = source.Begin(id, At(seconds));
  Check(run.has_value(), id + " starts at " + std::to_string(seconds));
  return run && source.End(run->token, end);
}

std::string TextOf(const ScriptWidgetSource& source, const LayoutResolved& layout, const std::string& id) {
  const WidgetEntry* widget = layout.Find(id);
  const std::optional<WidgetRow> row = widget ? source.RowFor(*widget) : std::nullopt;
  return row ? row->text + (row->stale ? " (stale)" : "") : "-";
}

void Waits() {
  Check(WidgetWaitSeconds(0, 30) == 30, "after a run that worked: the interval");
  Check(WidgetWaitSeconds(1, 30) == 60 && WidgetWaitSeconds(2, 30) == 120 && WidgetWaitSeconds(3, 30) == 240, "each failure in a row doubles the wait");
  Check(WidgetWaitSeconds(6, 30) == 1920 && WidgetWaitSeconds(7, 30) == 3600 && WidgetWaitSeconds(1'000'000, 30) == 3600, "up to an hour");
  Check(WidgetWaitSeconds(1, 300) == 600 && WidgetWaitSeconds(4, 300) == 3600, "from five minutes too");
  Check(WidgetWaitSeconds(0, 7200) == 7200 && WidgetWaitSeconds(3, 7200) == 7200 && WidgetWaitSeconds(3, 86400) == 86400, "a longer interval is never shortened, nor made longer");
}

void Clocks() {
  Check(WidgetElapsedMs({1000, 5000}, {4000, 8000}) == 3000, "both clocks go");
  Check(WidgetElapsedMs({1000, 5000}, {2000, 905'000}) == 900'000, "the computer slept: the wall clock says how long");
  Check(WidgetElapsedMs({1000, 905'000}, {31'000, 5000}) == 30'000, "the wall clock was set back: the other one counts");
  Check(WidgetElapsedMs({1000, 5000}, {900, 4000}) == 0, "never below nothing");
}

void WhichWindowsCount() {
  const WidgetPlaceFacts seen{true, false, true, 240};
  Check(PlaceShowsWidgets(seen), "a window on the screen with its sidebar");
  WidgetPlaceFacts facts = seen;
  facts.window_visible = false;
  Check(!PlaceShowsWidgets(facts), "not one that is hidden");
  facts = seen;
  facts.minimized = true;
  Check(!PlaceShowsWidgets(facts), "nor one that is minimised");
  facts = seen;
  facts.sidebar_drawn = false;
  Check(!PlaceShowsWidgets(facts), "nor one with a hidden sidebar");
  facts = seen;
  facts.width = 0;
  Check(!PlaceShowsWidgets(facts), "nor one with a sidebar of no width");
  facts.width = 48;
  Check(PlaceShowsWidgets(facts), "a sidebar collapsed to icons shows its lines as marks");
}

void WhenOneIsDue() {
  const LayoutResolved layout = Layout(Widget("a", "interval = \"1m\"\n") + Widget("low", "interval = \"30s\"\n", "sidebar.bottom"));
  ScriptWidgetSource source;
  Check(!source.HasPrograms(), "nothing at first");
  Follow(source, layout);
  Check(source.HasPrograms(), "two programs");
  CheckEq(Ids(source.Due(At(0), {})), "", "no window shows a slot: nothing is due");
  CheckEq(Ids(source.Due(At(0), kTop)), "a", "a slot that is shown: its widget at once");
  CheckEq(Ids(source.Due(At(0), kBoth)), "a low", "both slots, in the file's order");
  const std::optional<WidgetRun> run = source.Begin("a", At(0));
  Check(run && run->token != 0 && run->id == "a" && run->file == "layout.toml" && run->argv == std::vector<std::string>{"scripts/a"} && run->secrets.empty(), "what is run");
  Check(source.Busy() == 1, "one goes");
  CheckEq(Ids(source.Due(At(5000), kTop)), "", "not two at once, however long it takes");
  Check(!source.Begin("a", At(5000)), "also when asked");
  Check(!source.Begin("none", At(0)), "nor one that is not there");
  if (!run) return;
  Check(source.End(run->token, Printed("3 open")), "its line is new");
  Check(source.Busy() == 0, "it ended");
  CheckEq(Ids(source.Due(At(59), kTop)), "", "not before the interval");
  CheckEq(Ids(source.Due(At(60), kTop)), "a", "due at the interval, counted from the start");
  CheckEq(Ids(source.Due(At(600'000), {})), "", "while nothing shows it, it waits");
  CheckEq(Ids(source.Due(At(600'000), kTop)), "a", "and shown again, it is one run");
  RunOnce(source, "a", 600'000, Printed("3 open"));
  CheckEq(Ids(source.Due(At(600'001), kTop)), "", "not one for each interval that went by");
  // Asleep for an hour: the ticks stood still.
  const WidgetClock woke{600'002'000, 1'000'000'000 + 603'600'000};
  CheckEq(Ids(source.Due(woke, kTop)), "a", "after sleep it is due");
  const std::optional<WidgetRun> after = source.Begin("a", woke);
  Check(after && !source.End(after->token, Printed("3 open")), "it runs once, and says the same");
  CheckEq(Ids(source.Due({woke.ticks_ms + 1000, woke.wall_ms + 1000}, kTop)), "", "and not again at once");
}

void TheNextLook() {
  const LayoutResolved layout = Layout(Widget("a", "interval = \"30s\"\n") + Widget("b", "interval = \"30s\"\n") + Widget("low", "interval = \"30s\"\n", "sidebar.bottom"));
  ScriptWidgetSource source;
  Follow(source, layout);
  Check(source.NextLookMs(At(0), kTop) == 5000, "every five seconds at the least");
  RunOnce(source, "a", 0, Printed("a"));
  RunOnce(source, "low", -1, Printed("low"));
  const std::optional<WidgetRun> run = source.Begin("b", At(-2));
  Check(source.NextLookMs(At(10), kTop) == 5000, "also when nothing is due for longer");
  Check(source.NextLookMs({28'500, 1'000'028'500}, kTop) == 1500, "and right when one comes due, of those that a window shows and that do not run");
  Check(source.NextLookMs({28'500, 1'000'028'500}, kBoth) == 500, "of both slots");
  Check(source.NextLookMs(At(31), kTop) == 5000, "one that is due and could not start does not make it look again and again");
  if (run) source.End(run->token, Printed("b"));
}

void TheLongestWaitingFirst() {
  const LayoutResolved layout = Layout(Widget("a", "interval = \"30s\"\n") + Widget("b", "interval = \"30s\"\n") + Widget("c"));
  ScriptWidgetSource source;
  Follow(source, layout);
  RunOnce(source, "b", 0, Printed("b"));
  RunOnce(source, "a", 10, Printed("a"));
  CheckEq(Ids(source.Due(At(100), kTop)), "c b a", "one that never ran, then the one that is most behind");
}

void AFailureBacksOff() {
  const LayoutResolved layout = Layout(Widget("a", "title = \"Pull requests\"\ninterval = \"30s\"\n"));
  ScriptWidgetSource source;
  Follow(source, layout);
  RunOnce(source, "a", 0, Printed("{\"text\": \"3 open\", \"tooltip\": \"one is old\", \"class\": \"warning\"}", "10:32"));
  Check(RunOnce(source, "a", 30, Failed("exited with 1", "10:42")), "a failure changes the line");
  CheckEq(TextOf(source, layout, "a"), "3 open (stale)", "the last text stays, marked stale");
  const std::optional<WidgetRow> row = source.RowFor(*layout.Find("a"));
  Check(row && row->mark == WidgetClass::kWarning, "with its class");
  if (row) {
    CheckEq(row->accessible_name, "Pull requests: 3 open, warning, not up to date", "the name says so in words");
    CheckEq(row->tooltip, "Pull requests: 3 open, warning, not up to date\none is old\nscripts/a exited with 1 at 10:42. Last updated 10:32.", "and the tooltip why, and since when");
  }
  CheckEq(Ids(source.Due(At(89), kTop)), "", "the next try waits twice the interval");
  CheckEq(Ids(source.Due(At(90), kTop)), "a", "counted from the start");
  RunOnce(source, "a", 90, Failed("timed out", "10:43"));
  CheckEq(Ids(source.Due(At(209), kTop)), "", "then four times");
  CheckEq(Ids(source.Due(At(210), kTop)), "a", "four times it is");
  Check(RunOnce(source, "a", 210, Printed("2 open", "10:50")), "one that works again");
  CheckEq(TextOf(source, layout, "a"), "2 open", "is up to date");
  CheckEq(source.RowFor(*layout.Find("a"))->tooltip, "Pull requests: 2 open", "and says nothing of what was");
  CheckEq(Ids(source.Due(At(240), kTop)), "a", "and the interval holds again");
}

void OutputThatIsNoLine() {
  const LayoutResolved layout = Layout(Widget("a", "title = \"Pull requests\"\n") + Widget("b"));
  ScriptWidgetSource source;
  Follow(source, layout);
  CheckEq(TextOf(source, layout, "a"), "-", "no line before the first answer");
  RunOnce(source, "a", 0, Printed(""));
  CheckEq(TextOf(source, layout, "a"), "Pull requests (stale)", "one that never had a text shows its title");
  CheckEq(source.RowFor(*layout.Find("a"))->tooltip, "Pull requests, not up to date\nscripts/a printed nothing at 10:32.", "and why");
  RunOnce(source, "b", 0, Failed("it is not executable (chmod +x)", "10:42", false));
  CheckEq(TextOf(source, layout, "b"), "b (stale)", "or its id");
  CheckEq(source.RowFor(*layout.Find("b"))->tooltip, "b, not up to date\nit is not executable (chmod +x).", "a program that never started has no time");
  RunOnce(source, "a", 1000, Printed("first line\nsecond"));
  CheckEq(TextOf(source, layout, "a"), "first line", "plain text is its first line");
  RunOnce(source, "a", 2000, Printed("a\x01" "b"));
  CheckEq(TextOf(source, layout, "a"), "first line (stale)", "a text that may not be shown is a failure");
}

void ARunThatWasNotMade() {
  Check(WidgetRunWasNotMade(kWidgetsBusyMessage, false) && WidgetRunWasNotMade(kProgramsSwitchMessage, false) && WidgetRunWasNotMade("", true) &&
            WidgetRunWasNotMade(kCancelledMessage, false),
        "busy, the switch and a cancelled run");
  Check(!WidgetRunWasNotMade("", false) && !WidgetRunWasNotMade("it is not executable", false), "not a run, nor a file that may not start");
  const LayoutResolved layout = Layout(Widget("a", "interval = \"30s\"\n"));
  ScriptWidgetSource source;
  Follow(source, layout);
  std::optional<WidgetRun> run = source.Begin("a", At(0));
  source.Abandon(run->token);
  CheckEq(Ids(source.Due(At(1), kTop)), "a", "never made: due as before");
  RunOnce(source, "a", 1, Printed("x"));
  run = source.Begin("a", At(2));
  source.Abandon(run->token, true);
  CheckEq(Ids(source.Due(At(3), kTop)), "a", "an answer of no use: due at once");
  RunOnce(source, "a", 3, Printed("x"));
  run = source.Begin("a", At(40));
  source.Abandon(run->token);
  CheckEq(TextOf(source, layout, "a"), "x", "it is no failure");
  CheckEq(Ids(source.Due(At(41), kTop)), "a", "and the next tick tries again");
  Check(!source.End(run->token, Printed("late")), "nothing of it counts later");
  Check(!source.End(0, Printed("none")), "and no number is no run");
}

void AChangedEntryStartsAnew() {
  const LayoutResolved first = Layout(Widget("a", "title = \"One\"\ninterval = \"30s\"\n") + Widget("b"));
  ScriptWidgetSource source;
  Check(Follow(source, first), "new widgets");
  Check(!Follow(source, first), "the same file again changes nothing");
  RunOnce(source, "a", 0, Printed("old"));
  const std::optional<WidgetRow> was = source.RowFor(*first.Find("a"));

  // Another title, click, order and interval: the same program.
  const LayoutResolved titled = Layout(Widget("a", "title = \"Two\"\ninterval = \"1m\"\norder = 4\non_click = \"https://example.com/\"\n") + Widget("b"));
  Check(Follow(source, titled), "the line reads differently");
  CheckEq(TextOf(source, titled, "a"), "old", "another title keeps the text");
  CheckEq(source.RowFor(*titled.Find("a"))->accessible_name, "Two: old", "under the new title");
  CheckEq(Ids(source.Due(At(30), kTop)), "b", "with the new interval");

  // Another argument while it runs.
  const std::optional<WidgetRun> run = source.Begin("a", At(60));
  const LayoutResolved other = Layout("[widget.a]\nslot = \"sidebar.top\"\nexec = [\"scripts/a\", \"--mine\"]\n" + Widget("b"));
  Check(!source.RowFor(*other.Find("a")), "the old answer is not shown for the new entry, also before this follows it");
  std::vector<uint64_t> stop;
  Check(Follow(source, other, Places(), &stop), "the entry changed");
  Check(run && stop == std::vector<uint64_t>{run->token}, "its run is stopped");
  CheckEq(TextOf(source, other, "a"), "-", "the old text goes");
  Check(source.Busy() == 1, "the stopped run counts until it has ended");
  CheckEq(Ids(source.Due(At(61), kTop)), "b", "so the new one waits");
  Check(run && !source.End(run->token, Printed("an old answer")), "the old answer is dropped");
  CheckEq(TextOf(source, other, "a"), "-", "and not shown");
  Check(source.Busy() == 0, "it ended");
  CheckEq(Ids(source.Due(At(61), kTop)), "a b", "then the new one starts at once");
  RunOnce(source, "a", 61, Printed("new"));
  const std::optional<WidgetRow> now = source.RowFor(*other.Find("a"));
  Check(was && now && !was->SameAction(*now), "a press on the old line does not act on the new one");

  // A widget that goes.
  const std::optional<WidgetRun> last = source.Begin("b", At(62));
  Check(Follow(source, Layout(""), Places(), &stop) && last && stop == std::vector<uint64_t>{last->token}, "a widget that goes stops its run");
  source.Abandon(last->token);
  Check(source.Busy() == 0 && !source.HasPrograms(), "and leaves nothing");
}

void TheDeclaringFile() {
  const LayoutResolved shared = Layout(Widget("a"));
  const LayoutResolved local = Layout(Widget("a"), Widget("a"));
  Check(local.Find("a") && local.Find("a")->file == "local/layout.toml", "the local file declares it");
  ScriptWidgetSource source;
  Follow(source, shared);
  const std::optional<WidgetRun> run = source.Begin("a", At(0));
  std::vector<uint64_t> stop;
  Check(Follow(source, local, Places(), &stop) && run && stop == std::vector<uint64_t>{run->token}, "the same words in the other file are another widget");
  Check(run && !source.End(run->token, Printed("old")), "the old answer is dropped");
  const std::optional<WidgetRun> next = source.Begin("a", At(1));
  Check(next && next->file == "local/layout.toml", "and it runs as the local file's");
}

void APlace() {
  const std::string text = "[widget.a]\nslot = \"sidebar.top\"\nexec = [\"{path:tools}/prs\", \"two words\", \"$HOME\"]\n";
  ScriptWidgetSource source;
  const LayoutResolved unknown = Layout(text);
  Follow(source, unknown);
  Check(!source.HasPrograms() && source.Due(At(0), kTop).empty() && !source.Begin("a", At(0)), "a place this computer does not have: it waits");
  CheckEq(TextOf(source, unknown, "a"), "-", "with no line");
  const CommandContext here = Places("/opt/tools");
  const LayoutResolved known = Layout(text, "", here);
  Follow(source, known, here);
  const std::optional<WidgetRun> run = source.Begin("a", At(0));
  Check(run && run->argv == std::vector<std::string>{"/opt/tools/prs", "two words", "$HOME"}, "the program's place is filled, the arguments are as written");
  if (run) source.End(run->token, Printed("x"));
  Check(Follow(source, known, Places("/opt/other")), "the place is another now, with the file as it was");
  CheckEq(TextOf(source, known, "a"), "-", "so the widget starts anew");
  const std::optional<WidgetRun> moved = source.Begin("a", At(1));
  Check(moved && moved->argv.front() == "/opt/other/prs", "at the new place");
}

void AHiddenWidget() {
  const LayoutResolved shown = Layout(Widget("a", "interval = \"30s\"\n"));
  const LayoutResolved hidden = Layout(Widget("a", "interval = \"30s\"\nhidden = true\n"));
  ScriptWidgetSource source;
  Follow(source, shown);
  RunOnce(source, "a", 0, Printed("x"));
  Follow(source, hidden);
  Check(source.Due(At(1000), kTop).empty() && !source.HasPrograms(), "a hidden widget does not run");
  Check(BuildWidgetRows(hidden, WidgetSlot::kSidebarTop, source).empty(), "and shows nothing");
  Follow(source, shown);
  CheckEq(TextOf(source, shown, "a"), "x", "shown again (a mode ended) it has its last text");
  CheckEq(Ids(source.Due(At(1000), kTop)), "a", "and is due");
}

void TheSwitch() {
  const LayoutResolved layout = Layout(Widget("a", "interval = \"1h\"\n") + Widget("b"));
  ScriptWidgetSource source;
  Follow(source, layout);
  RunOnce(source, "a", 0, Printed("x"));
  const std::optional<WidgetRun> run = source.Begin("b", At(0));
  bool changed = false;
  const std::vector<uint64_t> stop = source.StopAll(&changed);
  Check(changed && run && stop == std::vector<uint64_t>{run->token}, "the switch goes off: what runs is stopped");
  Check(BuildWidgetRows(layout, WidgetSlot::kSidebarTop, source).empty(), "and no line stays");
  Check(run && !source.End(run->token, Printed("late")), "a late answer is dropped");
  Check(source.StopAll(&changed).empty() && !changed, "again it changes nothing");
  CheckEq(Ids(source.Due(At(1), kTop)), "a b", "on again, both are due at once");
}

void ASecret() {
  const LayoutResolved layout = Layout(Widget("a", "secrets = [\"TOKEN\"]\n") + Widget("b"));
  ScriptWidgetSource source;
  Follow(source, layout);
  RunOnce(source, "a", 0, Printed("x"));
  RunOnce(source, "b", 0, Printed("y"));
  RunOnce(source, "a", 400, Failed("the secret TOKEN is not set", "", false));
  Check(source.SecretChanged("OTHER").empty() && source.Due(At(401), WidgetSlotsShown{true, false}).size() == 1, "another secret is nothing to it");
  Check(source.SecretChanged("TOKEN").empty(), "nothing runs");
  CheckEq(Ids(source.Due(At(401), kTop)), "a b", "the widget that names it is due at once");
  CheckEq(TextOf(source, layout, "a"), "x (stale)", "and keeps its text until it answers");
  const std::optional<WidgetRun> run = source.Begin("a", At(402));
  Check(run && run->secrets == std::vector<std::string>{"TOKEN"}, "the run names it");
  const std::vector<uint64_t> stop = source.SecretChanged("");
  Check(run && stop == std::vector<uint64_t>{run->token}, "a run that may have the old value is stopped");
  Check(run && !source.End(run->token, Printed("with the old value")), "and its answer dropped");
  CheckEq(TextOf(source, layout, "a"), "x (stale)", "so the line is as it was");
}

void Paths() {
  const LayoutResolved layout = Layout(Widget("a"));
  ScriptWidgetSource source;
  Follow(source, layout);
  Check(!source.NotePath(0, "/x"), "no run, no path");
  const uint64_t run = source.Begin("a", At(0))->token;
  Check(source.NotePath(run, "/config/scripts/a") && !source.NotePath(run, "/config/scripts/a") && !source.NotePath(run, "") && !source.NotePath(run + 1, "/x"), "a new path is news");
  bool changed = false;
  source.StopAll(&changed);
  Check(source.Paths().size() == 1 && source.Paths().at("a") == "/config/scripts/a", "it is kept while the switch is off");
  Check(!source.NotePath(run, "/late"), "a run that was told to stop says nothing more");
}

ModWidgetOwner Pomodoro() {
  ModWidgetOwner owner;
  owner.extension_id = "aaaa";
  owner.mod_id = "alex.pomodoro";
  owner.mod_name = "Pomodoro";
  ModWidgetEntry timer;
  timer.id = "timer";
  timer.title = "Timer";
  owner.declared = {timer};
  return owner;
}

void OneOrderWithTheMods() {
  const LayoutResolved layout = Layout(Widget("a", "order = 3\non_click = \"https://example.com/a\"\n") +
                                       "[widget.timer]\nslot = \"sidebar.top\"\nsource = \"mod:alex.pomodoro/timer\"\norder = 2\n" + Widget("c", "order = 1\n") +
                                       Widget("d", "", "sidebar.bottom"));
  ScriptWidgetSource scripts;
  ModWidgetSource mods;
  const MergedWidgetSource both(mods, scripts);
  Follow(scripts, layout);
  for (const char* id : {"a", "c", "d"}) RunOnce(scripts, id, 0, Printed(std::string("text ") + id));
  ModWidgetContent content;
  content.text = "25:00";
  bool changed = false;
  CheckEq(mods.Set(Pomodoro(), "timer", content, 0, &changed), "", "the mod sets its line");
  std::string order;
  const std::vector<WidgetRow> rows = BuildWidgetRows(layout, WidgetSlot::kSidebarTop, both);
  for (const WidgetRow& row : rows) order += row.text + (row.program ? "/p " : "/m ");
  CheckEq(order, "text c/p 25:00/m text a/p ", "one list in layout.toml's order");
  Check(BuildWidgetRows(layout, WidgetSlot::kSidebarBottom, both).size() == 1, "and the other slot has its own");
  if (rows.size() != 3) return;
  Check(rows[2].program_click == WidgetClick::kAddress && rows[2].on_click == "https://example.com/a" && rows[2].extension_id.empty() && rows[2].open.empty(), "what a click does");
  Check(rows[1].program_click == WidgetClick::kNone && rows[1].on_click.empty() && !rows[1].stale && rows[1].mark == WidgetClass::kNone, "a mod's row has nothing of a program's");
  Check(CurrentRow(layout, both, rows[2]).has_value() && CurrentRow(layout, both, rows[1]).has_value(), "a press finds its row");
  const LayoutResolved clicked = Layout(Widget("a", "on_click = \"https://example.com/b\"\n"));
  Follow(scripts, clicked);
  Check(!CurrentRow(clicked, both, rows[2]), "not when a click does something else now");
  Check(PlacedWidgetRows(layout, both, "alex.pomodoro").size() == 1, "a mod's list holds its own alone");
}

void HiddenWhileItRuns() {
  ScriptWidgetSource source;
  const std::string shown = "[widget.prs]\nslot = \"sidebar.top\"\nexec = [\"scripts/prs\"]\ninterval = \"30s\"\n";
  const LayoutResolved here = Layout(shown);
  const LayoutResolved gone = Layout(shown + "hidden = true\n");
  WidgetSlotsShown top;
  top.top = true;
  Follow(source, here);
  RunOnce(source, "prs", 0, Printed("old"));
  const std::optional<WidgetRun> run = source.Begin("prs", At(40));
  std::vector<uint64_t> stop;
  Follow(source, gone, Places(), &stop);
  Check(run && stop == std::vector<uint64_t>{run->token}, "hidden: its run is stopped");
  Follow(source, here);
  Check(run && !source.End(run->token, Printed("from the hidden time")), "and what it says is dropped");
  Check(TextOf(source, here, "prs") == "old", "shown again it has the text from before");
  Check(Ids(source.Due(At(41), top)) == "prs", "and is due as before that run");
  Follow(source, gone, Places(), &stop);
  Check(stop.empty(), "with no run there is nothing to stop");
}

void RunsThatNobodySees() {
  ScriptWidgetSource source;
  Follow(source, Layout("[widget.a]\nslot = \"sidebar.top\"\nexec = [\"scripts/a\"]\n[widget.b]\nslot = \"sidebar.bottom\"\nexec = [\"scripts/b\"]\n"));
  WidgetSlotsShown top;
  top.top = true;
  Check(source.Unseen(WidgetSlotsShown()).empty(), "nothing runs");
  source.Begin("a", At(0));
  const std::optional<WidgetRun> b = source.Begin("b", At(0));
  Check(b && source.Unseen(top) == std::vector<uint64_t>{b->token}, "the run of the slot that no window shows");
  Check(source.Unseen(WidgetSlotsShown()).size() == 2, "both, with no window");
}

void Forgotten() {
  ScriptWidgetSource source;
  const LayoutResolved layout = Layout("[widget.prs]\nslot = \"sidebar.top\"\nexec = [\"scripts/prs\"]\n");
  WidgetSlotsShown top;
  top.top = true;
  Follow(source, layout);
  const std::optional<WidgetRun> run = source.Begin("prs", At(0));
  Follow(source, LayoutResolved());
  Check(source.Busy() == 1, "a run told to stop is waited for");
  source.Forget();
  Check(source.Busy() == 0, "but not once the runner is let go");
  Follow(source, layout);
  Check(Ids(source.Due(At(1), top)) == "prs", "so it runs again after a new start");
  Check(run && !source.End(run->token, Printed("late")), "and an answer from before says nothing");
}

void WhyItWasNotStarted() {
  ScriptWidgetSource source;
  const LayoutResolved layout = Layout("[widget.prs]\nslot = \"sidebar.top\"\nexec = [\"scripts/prs\"]\n");
  Follow(source, layout);
  Check(source.Refusals().empty(), "nothing is known against it");
  WidgetRunEnd refused = Failed("others can change it", "10:42", false);
  RunOnce(source, "prs", 0, refused);
  Check(source.Refusals().empty(), "a process that could not be made is a run, not a refusal");
  refused.refused = true;
  RunOnce(source, "prs", 1000, refused);
  const std::map<std::string, std::string> why = source.Refusals();
  Check(why.size() == 1 && why.at("prs") == "others can change it", "what the runner said");
  const std::vector<ProgramEntry> listed = LayoutProgramEntries(layout, "", {}, why);
  Check(listed.size() == 1 && listed[0].skipped == "others can change it", "is what config-status.json says");
  Check(LayoutProgramEntries(layout, "the switch", {}, why)[0].skipped == "the switch", "the switch is said first");
  RunOnce(source, "prs", 9000, Failed("exited with 1"));
  Check(source.Refusals().empty(), "a run that started ends it, though it failed");
  RunOnce(source, "prs", 20000, refused);
  RunOnce(source, "prs", 30000, Printed("3 open"));
  Check(source.Refusals().empty(), "and so does one that worked");
}

}  // namespace

int main() {
  Waits();
  Clocks();
  WhichWindowsCount();
  WhenOneIsDue();
  TheNextLook();
  TheLongestWaitingFirst();
  AFailureBacksOff();
  OutputThatIsNoLine();
  ARunThatWasNotMade();
  AChangedEntryStartsAnew();
  TheDeclaringFile();
  APlace();
  AHiddenWidget();
  HiddenWhileItRuns();
  RunsThatNobodySees();
  Forgotten();
  WhyItWasNotStarted();
  TheSwitch();
  ASecret();
  Paths();
  OneOrderWithTheMods();
  std::printf("script_widgets: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
