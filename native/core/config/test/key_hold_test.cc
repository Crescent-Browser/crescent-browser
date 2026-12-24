// Copyright 2026 Crescent Authors. MIT License.
// Tests for a modifier held alone (key_hold.h), with the time and the system's answers given: a table of whole stories, one for each way a hold may not run, the
// exact edges of the time, and 200,000 random orders of events held against a model that keeps no state and reads the whole story again each time.
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/key_hold.h"
#include "native/core/config/keybindings_map.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

constexpr uint8_t kAlt = kKeyAlt, kCtrl = kKeyCtrl, kShift = kKeyShift, kCmd = kKeyMeta, kFn = kKeyFn;
constexpr uint8_t kAll = kAlt | kCtrl | kShift | kCmd | kFn;

enum class What { kLines, kModifiers, kInterrupt, kReset, kTime };

// One thing that happens. `system` is what the system says then: the modifiers that are down, unless `system_says` has others.
struct Step {
  What what;
  int64_t at = 0;
  uint8_t down = 0;
  bool blocked = false;
  uint64_t input = 0;
  std::optional<uint8_t> system_says = std::nullopt;
  int64_t waited = 0;  // how long the event of a modifier was in a queue

  KeyHoldNow Now() const { return {system_says.value_or(down), blocked, input}; }
};

std::string Text(const Step& step) {
  static constexpr std::string_view kNames[] = {"lines", "modifiers", "interrupt", "reset", "time"};
  std::string text(kNames[static_cast<size_t>(step.what)]);
  text += "@" + std::to_string(step.at) + " down " + std::to_string(step.down) + (step.blocked ? " blocked" : "") + " input " + std::to_string(step.input);
  if (step.waited) text += " waited " + std::to_string(step.waited);
  if (step.system_says) text += " system " + std::to_string(*step.system_says);
  return text;
}

std::string Text(const std::vector<Step>& steps) {
  std::string text;
  for (const Step& step : steps) text += "\n    " + Text(step);
  return text;
}

std::optional<uint8_t> Do(KeyHoldTracker& tracker, const Step& step) {
  switch (step.what) {
    case What::kLines:
      tracker.SetModifiers(step.down);
      break;
    case What::kModifiers:
      Check(tracker.Modifiers(step.down, step.Now(), step.at - step.waited, step.at) == tracker.waiting(), "Modifiers says whether a wait goes on");
      break;
    case What::kInterrupt:
      tracker.Interrupt();
      break;
    case What::kReset:
      tracker.Reset(step.down);
      break;
    case What::kTime:
      return tracker.Expire(step.Now(), step.at);
  }
  return std::nullopt;
}

// The modifiers that ran, in order. Every modifier has a line.
std::vector<uint8_t> Ran(const std::vector<Step>& steps, uint8_t with_line = kAll) {
  KeyHoldTracker tracker;
  tracker.SetModifiers(with_line);
  std::vector<uint8_t> ran;
  for (const Step& step : steps) {
    if (const auto modifier = Do(tracker, step)) ran.push_back(*modifier);
  }
  return ran;
}

// ---- The short words the stories are written in ----
Step Down(int64_t at, uint8_t down) { return {What::kModifiers, at, down}; }
Step Up(int64_t at) { return {What::kModifiers, at, 0}; }
Step Input(int64_t at) { return {What::kInterrupt, at}; }
Step Front(int64_t at, uint8_t down) { return {What::kReset, at, down}; }
Step Time(int64_t at, uint8_t down) { return {What::kTime, at, down}; }
Step Blocked(Step step) {
  step.blocked = true;
  return step;
}
Step Says(Step step, uint8_t system) {
  step.system_says = system;
  return step;
}
Step Counted(Step step, uint64_t input) {
  step.input = input;
  return step;
}

Step Waited(int64_t milliseconds, Step step) {
  step.waited = milliseconds;
  return step;
}

struct Story {
  std::string_view name;
  std::vector<Step> steps;
  std::vector<uint8_t> runs;
};

void Stories() {
  const std::vector<Story> stories = {
      {"held for the time", {Down(0, kAlt), Time(400, kAlt)}, {kAlt}},
      {"held on: once", {Down(0, kAlt), Time(400, kAlt), Time(800, kAlt), Time(1200, kAlt), Up(1300)}, {kAlt}},
      {"twice, with every key up between", {Down(0, kAlt), Time(400, kAlt), Up(500), Down(600, kAlt), Time(1000, kAlt)}, {kAlt, kAlt}},
      {"one after the other", {Down(0, kAlt), Time(400, kAlt), Up(500), Down(600, kFn), Time(1000, kFn)}, {kAlt, kFn}},
      {"a tap", {Down(0, kAlt), Up(100), Time(400, 0)}, {}},
      {"a tap, and held again: the time starts again", {Down(0, kAlt), Up(100), Down(200, kAlt), Time(400, kAlt)}, {}},
      {"a tap, and held again for the time", {Down(0, kAlt), Up(100), Down(200, kAlt), Time(400, kAlt), Time(600, kAlt)}, {kAlt}},

      {"a key, a click, a drag, a scroll, a swipe or a pinch", {Down(0, kAlt), Input(100), Time(400, kAlt), Time(800, kAlt)}, {}},
      {"which starts nothing again while the modifier is down", {Down(0, kAlt), Input(100), Down(150, kAlt), Time(600, kAlt)}, {}},
      {"and all is new once it is up", {Down(0, kAlt), Input(100), Up(200), Down(300, kAlt), Time(700, kAlt)}, {kAlt}},
      {"other input before the modifier", {Input(0), Down(100, kAlt), Time(500, kAlt)}, {kAlt}},
      {"other input after the line ran", {Down(0, kAlt), Time(400, kAlt), Input(450), Time(900, kAlt)}, {kAlt}},

      {"a second modifier", {Down(0, kAlt), Down(100, kAlt | kShift), Time(400, kAlt | kShift)}, {}},
      {"which goes up again", {Down(0, kAlt), Down(100, kAlt | kShift), Down(200, kAlt), Time(400, kAlt), Time(600, kAlt)}, {}},
      {"the first goes up and the second stays", {Down(0, kAlt), Down(100, kAlt | kShift), Down(200, kShift), Time(600, kShift)}, {}},
      {"both at once", {Down(0, kAlt | kShift), Time(400, kAlt | kShift)}, {}},
      {"the second key of the same modifier", {Down(0, kAlt), Down(100, kAlt), Time(400, kAlt), Time(500, kAlt)}, {}},
      {"one of the two up", {Down(0, kAlt), Down(100, kAlt), Down(200, kAlt), Time(600, kAlt)}, {}},
      {"both up, and held again", {Down(0, kAlt), Down(100, kAlt), Down(200, kAlt), Up(300), Down(400, kAlt), Time(800, kAlt)}, {kAlt}},

      {"it was down when the window came to the front", {Front(0, kAlt), Time(400, kAlt), Down(500, kAlt), Time(900, kAlt)}, {}},
      {"and is new once it was up", {Front(0, kAlt), Up(100), Down(200, kAlt), Time(600, kAlt)}, {kAlt}},
      {"another was down when the window came to the front", {Front(0, kCmd), Down(100, kCmd | kAlt), Down(200, kAlt), Time(600, kAlt)}, {}},
      {"the window went to the back and came again meanwhile", {Down(0, kAlt), Front(100, kAlt), Time(400, kAlt)}, {}},
      {"the release went to another app", {Down(0, kAlt), Input(100), Front(5000, 0), Down(6000, kAlt), Time(6400, kAlt)}, {kAlt}},

      {"another key or a button is down at the start", {Blocked(Down(0, kAlt)), Time(400, kAlt)}, {}},
      {"and comes up while the modifier stays", {Blocked(Down(0, kAlt)), Input(100), Time(400, kAlt), Time(600, kAlt)}, {}},
      {"at the end", {Down(0, kAlt), Blocked(Time(400, kAlt)), Time(500, kAlt)}, {}},
      {"a key that went elsewhere", {Counted(Down(0, kAlt), 7), Counted(Time(400, kAlt), 8), Counted(Time(500, kAlt), 7)}, {}},
      {"none did", {Counted(Down(0, kAlt), 7), Counted(Time(400, kAlt), 7)}, {kAlt}},

      {"a release nobody saw", {Down(0, kAlt), Time(400, 0)}, {}},
      {"after which the next press is a new one", {Down(0, kAlt), Time(400, 0), Down(500, kAlt), Time(900, kAlt)}, {kAlt}},
      {"the system names another modifier at the end", {Down(0, kAlt), Time(400, kCtrl)}, {}},
      {"or one more", {Down(0, kAlt), Time(400, kAlt | kCtrl)}, {}},
      {"the event is old: the system says it is up", {Says(Down(0, kAlt), 0), Time(400, kAlt)}, {}},
      {"or that another is down too", {Says(Down(0, kAlt), kAlt | kCmd), Time(400, kAlt)}, {}},

      {"the timer comes early", {Down(0, kAlt), Time(399, kAlt), Time(400, kAlt)}, {kAlt}},
      {"what the system says early does not count", {Down(0, kAlt), Blocked(Time(200, kAlt)), Time(400, kAlt)}, {kAlt}},
      {"the timer comes late", {Down(0, kAlt), Time(799, kAlt)}, {kAlt}},
      {"too late: the computer slept", {Down(0, kAlt), Time(800, kAlt), Time(900, kAlt)}, {}},
      {"the clock went back", {Down(1000, kAlt), Time(999, kAlt), Time(1400, kAlt)}, {}},
      {"the press waited in the queue: the time counts from the press", {Waited(300, Down(300, kAlt)), Time(399, kAlt), Time(400, kAlt)}, {kAlt}},
      {"and is too late as long after it", {Waited(300, Down(300, kAlt)), Time(800, kAlt)}, {}},
      {"it waited almost as long as it is held", {Waited(399, Down(399, kAlt)), Time(400, kAlt)}, {kAlt}},
      {"it waited as long: nothing starts", {Waited(400, Down(400, kAlt)), Time(400, kAlt), Time(800, kAlt)}, {}},
      {"nor until the modifier is up", {Waited(400, Down(400, kAlt)), Down(500, kAlt), Time(900, kAlt), Up(1000), Down(1100, kAlt), Time(1500, kAlt)}, {kAlt}},
      {"a press from the future", {Waited(-1, Down(0, kAlt)), Time(401, kAlt)}, {}},
      {"a release that a loop swallowed, seen by asking", {Down(0, kCmd), Input(100), Front(500, 0), Down(600, kCmd), Time(1000, kCmd)}, {kCmd}},
      {"the lines are read again", {Down(0, kAlt), Step{What::kLines, 100, kAll}, Time(400, kAlt)}, {}},
      {"a timer with nothing to wait for", {Time(0, kAlt), Input(1), Time(1000, kAlt)}, {}},
  };
  for (const Story& story : stories) {
    const std::vector<uint8_t> ran = Ran(story.steps);
    Check(ran == story.runs, std::string(story.name) + ": ran " + std::to_string(ran.size()) + " of " + std::to_string(story.runs.size()) + Text(story.steps));
  }
}

void Lines() {
  for (uint8_t modifier : {kAlt, kCtrl, kShift, kCmd, kFn}) {
    const std::vector<Step> held = {Down(0, modifier), Time(400, modifier)};
    Check(Ran(held, modifier) == std::vector<uint8_t>{modifier}, "a modifier with a line");
    Check(Ran(held, static_cast<uint8_t>(kAll & ~modifier)).empty(), "one without");
    Check(Ran(held, 0).empty(), "no line at all");
  }
  Check(Ran({Down(0, kCtrl), Down(100, kCtrl | kAlt), Down(200, kAlt), Time(600, kAlt)}, kAlt).empty(), "a modifier with no line is still a modifier");
  // Every name the file takes has its own flag, and no other name has one.
  uint8_t seen = 0;
  for (std::string_view name : HoldModifierNames()) {
    const auto flag = HoldModifierFlag(name);
    Check(flag && (seen & *flag) == 0, "a flag for hold:" + std::string(name));
    seen |= flag.value_or(0);
  }
  Check(seen == kAll, "all five");
  for (std::string_view name : {"", "alt", "Mod", "CapsLock", "Option"}) Check(!HoldModifierFlag(name), "no flag for " + std::string(name));
  Check(HoldModifierFlag("Alt") == kAlt && HoldModifierFlag("Ctrl") == kCtrl && HoldModifierFlag("Shift") == kShift && HoldModifierFlag("Cmd") == kCmd &&
            HoldModifierFlag("Fn") == kFn,
        "each its own");
}

void Clock() {
  KeyHoldTracker tracker;
  tracker.SetModifiers(kAll);
  Check(!tracker.waiting() && !tracker.remaining_ms(0), "nothing to wait for");
  // Spent: from the end of a wait until every modifier is up.
  Check(!tracker.spent(), "nothing is down");
  tracker.Modifiers(kAlt, {kAlt}, 0, 0);
  Check(!tracker.spent(), "nor is a wait spent");
  tracker.Interrupt();
  Check(tracker.spent(), "a wait that ended is");
  tracker.Reset(0);
  Check(!tracker.spent(), "until all are up");
  constexpr int64_t kLast = std::numeric_limits<int64_t>::max(), kFirst = std::numeric_limits<int64_t>::min();
  tracker.Modifiers(kAlt, {kAlt}, 1000, 1000);
  Check(tracker.remaining_ms(1000) == 400 && tracker.remaining_ms(1399) == 1 && tracker.remaining_ms(1400) == 0 && tracker.remaining_ms(kLast) == 0 && tracker.remaining_ms(999) == 0,
        "what is left");
  Check(!tracker.Expire({kAlt}, kLast) && !tracker.waiting(), "the end of time is too late");
  tracker.Reset(0);
  tracker.Modifiers(kAlt, {kAlt}, kFirst, kFirst);
  Check(tracker.remaining_ms(kFirst) == 400 && tracker.Expire({kAlt}, kFirst + 400) == kAlt, "a clock may start anywhere");
  tracker.Reset(0);
  tracker.Modifiers(kAlt, {kAlt}, kFirst, kFirst);
  Check(!tracker.Expire({kAlt}, kLast), "and be as far apart as it can");
  tracker.Reset(0);
  tracker.Modifiers(kAlt, {kAlt}, kLast - 400, kLast - 400);
  Check(tracker.Expire({kAlt}, kLast) == kAlt, "up to its end");
  tracker.Reset(0);
  Check(!tracker.Modifiers(kAlt, {kAlt}, kFirst, kLast) && !tracker.Modifiers(kAlt, {kAlt}, kLast, kFirst), "a press from its other end is none");
}

// ---- The model ----

// What the last step of the story runs, from the whole story. A line runs when the time is up for a press with nothing after it, and that press came when every
// modifier was up.
std::optional<uint8_t> Model(const std::vector<Step>& story) {
  const Step& last = story.back();
  if (last.what != What::kTime) return std::nullopt;
  // The press: the last thing that happened, but for timers that came too early to matter.
  size_t press = story.size() - 1;
  auto down_at = [&story](size_t i) { return story[i].at - story[i].waited; };
  auto early = [&story, &down_at](size_t timer, size_t from) { return story[timer].at >= down_at(from) && story[timer].at - down_at(from) < 400; };
  while (press > 0 && story[press].what == What::kTime) --press;
  const Step& pressed = story[press];
  if (pressed.what != What::kModifiers) return std::nullopt;
  for (size_t i = press + 1; i + 1 < story.size(); ++i) {
    if (!early(i, press)) return std::nullopt;  // that one ended it
  }
  if (early(story.size() - 1, press) || last.at < down_at(press) || last.at - down_at(press) >= 800) return std::nullopt;
  if (pressed.waited < 0 || pressed.waited >= 400) return std::nullopt;
  // One modifier, with a line, and the system agreed, then and now.
  uint8_t lines = 0;
  for (size_t i = 0; i < press; ++i) {
    if (story[i].what == What::kLines) lines = story[i].down;
  }
  int count = 0;
  for (uint8_t modifier : {kAlt, kCtrl, kShift, kCmd, kFn}) count += (pressed.down & modifier) ? 1 : 0;
  if (count != 1 || !(lines & pressed.down)) return std::nullopt;
  if (pressed.Now().modifiers != pressed.down || pressed.blocked) return std::nullopt;
  if (last.Now().modifiers != pressed.down || last.blocked || last.input != pressed.input) return std::nullopt;
  // Every modifier was up before it: the last word on that is an event, the system's when events were missed, or its answer when a wait's time was up.
  for (size_t i = press; i-- > 0;) {
    const Step& before = story[i];
    if (before.what == What::kModifiers || before.what == What::kReset) return before.down == 0 ? std::optional<uint8_t>(pressed.down) : std::nullopt;
    if (before.what != What::kTime || before.Now().modifiers != 0) continue;
    // A timer that said "all up" counts when a wait's time was up then. If none was, the word before it stands.
    size_t from = i;
    while (from > 0 && story[from].what == What::kTime) --from;
    if (story[from].what != What::kModifiers || early(i, from)) continue;
    bool first = true;
    for (size_t j = from + 1; j < i; ++j) first = first && early(j, from);
    std::vector<Step> until(story.begin(), story.begin() + static_cast<std::ptrdiff_t>(from) + 1);
    // Whether that press waited: the model's own answer for a timer that finds everything as it was.
    Step fine = story[from];
    fine.what = What::kTime;
    fine.at += 400 - fine.waited;
    fine.waited = 0;
    until.push_back(fine);
    if (first && Model(until)) return pressed.down;
  }
  return pressed.down;  // nothing was ever down
}

void Random() {
  uint64_t seed = 20261223;
  auto next = [&seed](uint64_t below) {
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return seed % below;
  };
  constexpr uint8_t kSome[] = {0, 0, 0, kAlt, kAlt, kAlt, kShift, kFn, kAlt | kShift, kCmd};
  int ran = 0, waited = 0;
  for (int round = 0; round < 200000; ++round) {
    KeyHoldTracker tracker;
    std::vector<Step> story = {{What::kLines, 0, next(4) ? kAll : uint8_t{kAlt}}};
    Do(tracker, story.back());
    int64_t at = 0;
    uint64_t input = 0;
    uint8_t down = 0;
    for (size_t i = 3 + next(12); i > 0; --i) {
      at += static_cast<int64_t>(next(3) == 0 ? next(900) : next(8) * 100);
      if (next(40) == 0) at -= 300;
      if (next(8) == 0) ++input;
      const uint64_t kind = next(20);
      Step step{What::kTime, at, down, next(12) == 0, input};
      if (kind < 9) {
        step.what = What::kModifiers;
        step.down = down = kSome[next(std::size(kSome))];
        if (next(6) == 0) step.waited = static_cast<int64_t>(next(6)) * 100 - 100;
      } else if (kind == 9) {
        step.what = What::kInterrupt;
      } else if (kind == 10) {
        step.what = What::kReset;
        step.down = down = kSome[next(std::size(kSome))];
      } else if (kind == 11 && next(3) == 0) {
        step.what = What::kLines;
        step.down = next(2) ? kAll : kAlt;
      }
      if (step.what != What::kLines && next(12) == 0) step.system_says = kSome[next(std::size(kSome))];
      story.push_back(step);
      const auto got = Do(tracker, step), want = Model(story);
      ++g_checks;
      if (got != want) {
        Check(false, "random " + std::to_string(round) + ": ran " + std::to_string(got.value_or(0)) + ", the model " + std::to_string(want.value_or(0)) + Text(story));
        return;
      }
      ran += got.has_value();
      waited += tracker.waiting();
    }
  }
  Check(ran > 20000 && waited > 50000, "the stories run lines and wait: " + std::to_string(ran) + ", " + std::to_string(waited));
}

}  // namespace

int main() {
  Stories();
  Lines();
  Clock();
  Random();
  std::printf("key_hold: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
