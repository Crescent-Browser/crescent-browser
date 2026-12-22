// Copyright 2026 Crescent Authors. MIT License.
// The start page slot's decision (chromium/crescent/start_slot.cc, v0.2 step 7, row 21): each kind of answer and each fallback, a Private window and safe mode, the list of mod
// start pages as mods come and go, which documents count as a new tab's own, the schedule at its edges with a clock that is given, what Settings > Pages says, and the
// status document's pagesSchedule.
#include <cstdio>
#include <string>
#include <vector>

#include <native/core/config/loader.h>
#include "crescent/start_slot.h"

namespace {

using namespace crescent;
using config::ScheduleEvent;

int g_failures = 0;

void Check(bool ok, const std::string& what) {
  if (ok) return;
  ++g_failures;
  std::fprintf(stderr, "FAIL %s\n", what.c_str());
}

// 2026-03-02 is a Monday; UTC.
int64_t At(int day, int hour, int minute) { return (config::DaysFromCivil(2026, 3, 2) + day) * 86400 + hour * 3600 + minute * 60; }

SlotInputs Inputs(int64_t now, ScheduleEvent event = ScheduleEvent::kNewTab) {
  SlotInputs inputs;
  inputs.now = now;
  inputs.zone = [](int64_t) { return config::ZoneRules(); };
  inputs.event = event;
  return inputs;
}

constexpr char kMod[] = "chrome-extension://abcd/start.html";

SlotFacts Facts() {
  SlotFacts facts;
  facts.pages = {{"morning", "Morning", "", true}, {"weekend", "", "", true}, {"broken", "", "line 3: bad", false}, {"stale", "", "line 2: bad", true}};
  facts.mods["alex.dashboard"] = kMod;
  facts.mod_reasons["alex.off"] = "the mod alex.off is not running: Off";
  return facts;
}

config::PagesSchedule Schedule(const std::string& text) {
  config::PagesSchedule schedule = config::ReadPagesFile(text);
  Check(schedule.ok, "the schedule reads: " + schedule.error);
  return schedule;
}

std::string Answer(const std::string& text, const SlotFacts& facts, const SlotInputs& inputs) { return AnswerSlot(Schedule(text), facts, inputs).address; }

void Kinds() {
  const SlotFacts facts = Facts();
  const std::string page = "[[open]]\npage = \"morning\"\n";
  Check(Answer(page, facts, Inputs(At(0, 8, 0))) == "chrome://crescent-start/?page=morning", "a page of yours");
  Check(Answer("[[open]]\npage = \"mod:alex.dashboard\"\n", facts, Inputs(At(0, 8, 0))) == kMod, "a mod's start page");
  Check(Answer("[[open]]\npage = \"\"\n", facts, Inputs(At(0, 8, 0))).empty(), "an entry for the empty page");
  Check(Answer("", facts, Inputs(At(0, 8, 0))).empty(), "no pages.toml is the empty page");
  Check(Answer("default = \"weekend\"\n", facts, Inputs(At(0, 8, 0))) == "chrome://crescent-start/?page=weekend", "default");
  Check(Answer("[[open]]\npage = \"stale\"\n", facts, Inputs(At(0, 8, 0))) == "chrome://crescent-start/?page=stale", "the last good version of a page is shown");
}

void Fallbacks() {
  const SlotFacts facts = Facts();
  const std::string next = "[[open]]\npage = \"morning\"\n";
  for (const char* gone : {"missing", "broken", "mod:alex.off", "mod:alex.gone"}) {
    const std::string text = std::string("[[open]]\npage = \"") + gone + "\"\n" + next;
    const SlotAnswer answer = AnswerSlot(Schedule(text), facts, Inputs(At(0, 8, 0)));
    Check(answer.page == "morning", std::string(gone) + " is passed over for the next entry");
    Check(answer.skipped.size() == 1 && answer.skipped[0].starts_with("open #1 is passed over: "), std::string(gone) + " says why");
    const SlotAnswer alone = AnswerSlot(Schedule(std::string("[[open]]\npage = \"") + gone + "\"\n"), facts, Inputs(At(0, 8, 0)));
    Check(alone.address.empty() && alone.page.empty(), std::string(gone) + " alone ends at the empty page");
  }
  const SlotAnswer bad_default = AnswerSlot(Schedule("default = \"missing\"\n"), facts, Inputs(At(0, 8, 0)));
  Check(bad_default.address.empty() && bad_default.skipped.size() == 1 && bad_default.skipped[0].find("there is no folder pages/missing") != std::string::npos, "default that is missing");
  const SlotAnswer off = AnswerSlot(Schedule("[[open]]\npage = \"mod:alex.off\"\n"), facts, Inputs(At(0, 8, 0)));
  Check(off.skipped.size() == 1 && off.skipped[0].ends_with("the mod alex.off is not running: Off"), "a mod that is off says its state");
  const std::vector<std::string> problems = SlotProblems(Schedule("[[open]]\npage = \"broken\"\n"), facts);
  Check(problems.size() == 1 && problems[0] == "\"broken\": it does not read: line 3: bad", "the status says why");
}

void Restricted() {
  SlotInputs inputs = Inputs(At(0, 8, 0));
  inputs.private_window = true;
  Check(Answer("[[open]]\npage = \"morning\"\n", Facts(), inputs).empty(), "a private window gets the empty page");
  inputs.private_window = false;
  inputs.safe_mode = true;
  Check(Answer("[[open]]\npage = \"morning\"\n", Facts(), inputs).empty(), "safe mode gets the empty page");
}

void Edges() {
  const std::string text =
      "[[open]]\npage = \"morning\"\ndays = \"mon-fri\"\nfrom = \"06:00\"\nto = \"11:00\"\n"
      "[[open]]\npage = \"weekend\"\nfrom = \"22:00\"\nto = \"02:00\"\ndays = \"mon\"\n"
      "[[open]]\npage = \"stale\"\non = [\"launch\"]\nfrom = \"12:00\"\nto = \"13:00\"\n";
  const SlotFacts facts = Facts();
  auto page = [&](int64_t at, ScheduleEvent event = ScheduleEvent::kNewTab) { return AnswerSlot(Schedule(text), facts, Inputs(at, event)).page; };
  Check(page(At(0, 5, 59)).empty(), "before from");
  Check(page(At(0, 6, 0)) == "morning", "from is included");
  Check(page(At(0, 10, 59)) == "morning", "before to");
  Check(page(At(0, 11, 0)).empty(), "to is not included");
  Check(page(At(5, 8, 0)).empty(), "Saturday");
  Check(page(At(0, 23, 0)) == "weekend", "past midnight, the evening");
  Check(page(At(1, 1, 59)) == "weekend", "past midnight belongs to the day it starts on");
  Check(page(At(1, 2, 0)).empty(), "past midnight ends");
  Check(page(At(0, 12, 30)).empty(), "a launch entry is not for a new tab");
  Check(page(At(0, 12, 30), ScheduleEvent::kLaunch) == "stale", "and is for a launch");
}

std::vector<std::string> g_gone;
int g_changes = 0;

void Registry() {
  SetModStartPagesObserver([](const std::string&, const std::vector<std::string>& gone) {
    ++g_changes;
    g_gone = gone;
  });
  Check(ModStartPagesOf("/p").empty(), "nothing is listed yet");
  SetModStartPages("/p", {{"alex.dashboard", kMod}});
  Check(ModStartPagesOf("/p").size() == 1 && ModStartPagesOf("/q").empty(), "by Profile");
  Check(SameDocumentAddress(kMod, "chrome-extension://abcd/start.html?tab=2#top"), "a query and a fragment do not make another document");
  Check(!SameDocumentAddress(kMod, "chrome-extension://abcd/other.html"), "another file of the mod is");
  SetModStartPages("/q", {{"alex.dashboard", kMod}});
  Check(g_gone.empty(), "nothing gone");
  SetModStartPages("/p", {});
  Check(g_gone.size() == 1 && g_gone[0] == kMod, "a mod turned off leaves the list and is told");
  Check(ModStartPagesOf("/q").size() == 1, "another Profile still has it");
  ForgetModStartPages("/q");
  Check(ModStartPagesOf("/q").empty(), "a Profile that goes is forgotten");
  Check(g_changes == 3, "forgetting tells nobody");
  SetModStartPagesObserver(nullptr);
}

// An address alone never makes a tab an empty one.
void Mark() {
  constexpr char kNewTab[] = "chrome://newtab/";
  const std::string marked = MarkedAddress(kMod, "s1");
  Check(marked == std::string(kMod) + "#crescent-new-tab=s1", "the mark: " + marked);
  Check(!HasNewTabMark("/p", marked, kNewTab), "no Profile has a secret yet");
  SetNewTabMark("/p", "s1");
  SetNewTabMark("/q", "s2");
  Check(HasNewTabMark("/p", marked, kNewTab), "a new tab with this Profile's mark");
  Check(HasNewTabMark("/p", MarkedAddress("chrome://crescent-start/?page=morning", "s1"), kNewTab), "a page of yours too");
  Check(!HasNewTabMark("/p", kMod, kNewTab), "a policy's or an extension's new tab page that points at a mod's page has none");
  Check(!HasNewTabMark("/p", "chrome://crescent-start/?page=morning", kNewTab), "nor at a page of yours");
  Check(!HasNewTabMark("/q", marked, kNewTab), "another Profile's mark is none");
  Check(!HasNewTabMark("/p", marked, marked), "opened by hand it says its own address");
  Check(!HasNewTabMark("/p", marked, UnmarkedAddress(marked)), "a used tab has its own address");
  Check(UnmarkedAddress(marked) == kMod && UnmarkedAddress("https://a.test/#top") == "https://a.test/#top", "only the mark's fragment is taken off");
  ForgetNewTabMark("/p");
  Check(!HasNewTabMark("/p", marked, kNewTab), "a Profile that goes");
  SetNewTabMark("/p", "");
  Check(!HasNewTabMark("/p", std::string(kMod) + "#crescent-new-tab=", kNewTab), "an empty secret marks nothing");
}

void Filling() {
  const std::string waiting = WaitingAddress("chrome://crescent-start/?blank", "s1", 7);
  Check(WaitingNumber(waiting, "s1") == 7, "which navigation waited: " + waiting);
  Check(!WaitingNumber(waiting, "s2") && !WaitingNumber("chrome://crescent-start/?blank", "s1"), "only ours");
  Check(!WaitingNumber("chrome://crescent-start/?blank#crescent-wait=s1.", "s1") && !WaitingNumber("chrome://crescent-start/?blank#crescent-wait=s1.7x", "s1"), "a number");

  FillFacts untouched;
  untouched.loaded = untouched.only_entry = untouched.new_tab = true;
  Check(MayFill(untouched), "an untouched tab that waited");
  for (bool FillFacts::* must : {&FillFacts::loaded, &FillFacts::only_entry, &FillFacts::new_tab}) {
    FillFacts tab = untouched;
    tab.*must = false;
    Check(!MayFill(tab), "not loaded, navigated or given its own address");
  }
  for (bool FillFacts::* refuses : {&FillFacts::pending, &FillFacts::used, &FillFacts::pinned, &FillFacts::split, &FillFacts::closing, &FillFacts::bar_open}) {
    FillFacts tab = untouched;
    tab.*refuses = true;
    Check(!MayFill(tab), "something on its way, used, pinned, split, closing or under the command bar");
  }

  Check(IsPageUseKey('A', false) && IsPageUseKey(32, false) && IsPageUseKey(40, false), "a letter, Space and an arrow are use");
  for (const int key : {16, 17, 18, 91, 92, 93, 224}) Check(!IsPageUseKey(key, false), "a modifier alone is not");
  Check(!IsPageUseKey('T', true) && !IsPageUseKey('W', true) && !IsPageUseKey('C', true), "a shortcut of the browser, or a copy, is not");
  Check(IsPageUseKey('V', true) && IsPageUseKey('X', true) && IsPageUseKey('Z', true), "paste, cut and undo change a field");
}

// What a new tab asks: the present moment only.
void NewTab() {
  const SlotFacts facts = Facts();
  const config::PagesSchedule schedule = Schedule("[[open]]\npage = \"mod:alex.off\"\n[[open]]\npage = \"mod:alex.dashboard\"\nfrom = \"06:00\"\nto = \"11:00\"\n[[open]]\npage = \"morning\"\n");
  const std::vector<std::string> unavailable = UnavailableNames(schedule, facts);
  Check(unavailable == std::vector<std::string>{"mod:alex.off"}, "what cannot be shown");
  const auto at = [&](int64_t now, int32_t offset) { return NewTabAddress(schedule, facts.mods, unavailable, now, offset, ScheduleEvent::kNewTab, false); };
  Check(at(At(0, 8, 0), 0) == kMod, "the mod's page");
  Check(at(At(0, 12, 0), 0) == "chrome://crescent-start/?page=morning", "after its time");
  Check(at(At(0, 12, 0), -3600 * 5) == kMod, "by the zone's offset");
  Check(NewTabAddress(schedule, facts.mods, unavailable, At(0, 8, 0), 0, ScheduleEvent::kNewTab, true).empty(), "safe mode");
  Check(NewTabAddress(schedule, {}, unavailable, At(0, 8, 0), 0, ScheduleEvent::kNewTab, false).empty(), "a mod that went since");
  config::ScheduleInputs asked;
  asked.now = At(0, 8, 0);
  asked.find_next_change = false;
  const config::ScheduleAnswer answer = config::AnswerSchedule(schedule, asked);
  Check(!answer.next_change && answer.check_again_by == asked.now, "nothing later is looked at");
}

void Profiles() {
  Check(!config::MergePagesSchedule({}), "no Profile, no section");
  std::map<std::string, config::PagesScheduleStatus> profiles;
  profiles["/a"].problems = {"x", "y"};
  profiles["/b"].problems = {"y", "z"};
  profiles["/b"].error = "line 1";
  const std::optional<config::PagesScheduleStatus> merged = config::MergePagesSchedule(profiles);
  Check(merged && merged->error == "line 1" && merged->problems == std::vector<std::string>{"x", "y", "z"}, "each line once");
  profiles.erase("/b");
  Check(config::MergePagesSchedule(profiles)->problems == std::vector<std::string>{"x", "y"}, "an unloaded Profile's lines go");
}

void Settings() {
  const SlotFacts facts = Facts();
  const config::PagesSchedule schedule = Schedule(
      "[[open]]\npage = \"morning\"\ndays = \"mon-fri\"\nfrom = \"06:00\"\nto = \"11:00\"\n"
      "[[open]]\npage = \"mod:alex.off\"\n");
  const PagesSettings view = BuildPagesSettings(schedule, "", facts, Inputs(At(0, 8, 0)));
  Check(view.now == "A new tab opens \"Morning\".", "now: " + view.now);
  Check(view.why == "Because open #1 in pages.toml (mon, tue, wed, thu, fri 06:00 to 11:00) matches now.", "why: " + view.why);
  Check(view.next == "From mon 11:00: Crescent's own empty page.", "next: " + view.next);
  Check(view.rows.size() == 6, "four pages and two mods");
  Check(view.rows[0].id == "morning" && view.rows[0].open && view.rows[0].folder && view.rows[0].state == "Ready. Opens now", "the page that opens");
  Check(!view.rows[2].open && view.rows[2].state.starts_with("Does not read: "), "a page that does not read cannot be opened");
  Check(view.rows[3].open && view.rows[3].state.starts_with("Showing the last good version: "), "the last good version");
  Check(view.rows[4].id == "mod:alex.dashboard" && view.rows[4].open && !view.rows[4].folder, "a mod that is on");
  Check(view.rows[5].id == "mod:alex.off" && !view.rows[5].open && view.rows[5].state.find("not running") != std::string::npos, "a mod the schedule names");
  const PagesSettings error = BuildPagesSettings(schedule, "line 1: no", facts, Inputs(At(5, 8, 0)));
  Check(error.problem == "pages.toml was not read: line 1: no", "a file that does not read");
  Check(error.why == "No entry matches now.", "nothing: " + error.why);
  Check(error.notes.size() == 1 && error.notes[0].starts_with("open #2 is passed over"), "the entry passed over");
  const PagesSettings none = BuildPagesSettings(config::ReadPagesFile(""), "", facts, Inputs(At(0, 8, 0)));
  Check(none.now == "A new tab opens Crescent's own empty page." && none.why == "pages.toml names no page.", "no file");
  Check(none.next == "Nothing changes in the next eight days.", "nothing next");
}

void Status() {
  config::StatusDocument document;
  Check(config::BuildStatusJson(document).find("pagesSchedule") == std::string::npos, "nothing to say");
  document.pages_schedule = config::PagesScheduleStatus();
  Check(config::BuildStatusJson(document).find("pagesSchedule") == std::string::npos, "nothing wrong is not listed");
  document.pages_schedule->error = "line 1";
  document.pages_schedule->problems = {"\"x\": there is no folder pages/x"};
  const std::string json = config::BuildStatusJson(document);
  Check(json.find("\"pagesSchedule\": {\n    \"ok\": false,\n    \"error\": \"line 1\"") != std::string::npos, "the error: " + json);
  Check(json.find("\"problems\": [\"\\\"x\\\": there is no folder pages/x\"]") != std::string::npos, "the problems: " + json);
}

}  // namespace

int main() {
  Kinds();
  Fallbacks();
  Restricted();
  Edges();
  Registry();
  Mark();
  Filling();
  NewTab();
  Settings();
  Profiles();
  Status();
  return g_failures == 0 ? 0 : 1;
}
