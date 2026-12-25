// Copyright 2026 Crescent Authors. MIT License.
// The sidebar's lines of the person's own programs (a `[widget.<id>]` of layout.toml with `exec`; docs/plans/v0.2/files-and-rules.md, (i) Widget slots): when each program
// is due, what a run that ended does to its line, and what the line says. The browser's half (chromium/crescent/script_widgets.h) starts the programs, with the one runner.
//
//   * One state for each widget, for the whole browser: never one for each window. A program runs when a window shows its slot, first at once and then at its `interval`,
//     counted from the start of the run before. While no window shows the slot nothing is due. What came due in that time, or while the computer slept, is one run.
//   * One run at a time for each widget. A run that was told to stop still counts until its program is gone.
//   * A run that worked gives the line (ReadWidgetOutput). One that did not (it failed, took too long, printed something that is no line, or could not be started) keeps the
//     last text and marks it stale; the next try waits twice the interval, then four times, and so on up to an hour, and never less than the interval.
//   * What is run is the program with its arguments, the file that declares it, its secrets, and where its {path:name} leads. A change of any of them starts the widget
//     anew: the old text goes, and an answer of an older run is dropped. Another title, click, place, order or interval keeps the text.
//   * A widget that is hidden (by layout.toml or a mode) keeps its text too, but the run that goes is stopped and its answer dropped: shown again, it is due as before that run.
//   * With Run my programs off nothing runs and no line shows (StopAll).
//
// Pure, C++20, standard library only, no exceptions, no file I/O. Nothing here is written to disk by its caller.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/layout_map.h"
#include "native/core/config/mod_widgets.h"

namespace crescent::config {

// The longest wait that failures alone make. A widget with a longer interval waits its interval.
inline constexpr int64_t kMaxWidgetRetrySeconds = 60 * 60;
// The longest time between two looks at what is due, while there are widgets with programs.
inline constexpr int64_t kWidgetLookMs = 5000;

// How long after the start of the last run the next one is due. `failures` is how many runs in a row, the last one included, did not work.
int64_t WidgetWaitSeconds(int failures, int64_t interval_seconds);

// Two clocks read at one moment, in milliseconds. `ticks_ms` never goes back, and may stand still while the computer sleeps; `wall_ms` goes on, and may be set.
struct WidgetClock {
  int64_t ticks_ms = 0;
  int64_t wall_ms = 0;
  bool operator==(const WidgetClock&) const = default;
};
// How long it is from `then` to `now`: the longer of what the two clocks say, so sleep counts and a clock set back does not hold a run back. Never below 0.
int64_t WidgetElapsedMs(const WidgetClock& then, const WidgetClock& now);

// One window's sidebar slot, as far as it decides whether the lines in it can be seen.
struct WidgetPlaceFacts {
  bool window_visible = false;  // the window is on the screen: not closed, not hidden
  bool minimized = false;
  bool sidebar_drawn = false;  // the sidebar that holds the slot is drawn: not hidden, or shown for the moment
  int width = 0;               // of the sidebar
};
bool PlaceShowsWidgets(const WidgetPlaceFacts& facts);

// The slots that some window shows now.
struct WidgetSlotsShown {
  bool top = false;
  bool bottom = false;
  bool Shows(WidgetSlot slot) const { return slot == WidgetSlot::kSidebarTop ? top : bottom; }
};

// Everything of a widget that says what is run: the program and its arguments, the file that declares it, its secrets, and whether it waits for a place of this computer.
std::string WidgetRunInput(const WidgetEntry& widget);

// Whether a result of the runner is of a run that was never made: LiveRunWasNotMade's, or a tick that found two widgets running already. It is no failure.
bool WidgetRunWasNotMade(std::string_view skipped, bool cancelled);

// A run to start. `token` is its number: End and Abandon take it.
struct WidgetRun {
  WidgetRun();
  WidgetRun(const WidgetRun&);
  WidgetRun& operator=(const WidgetRun&);
  ~WidgetRun();
  uint64_t token = 0;
  std::string id;
  std::string file;               // the file that declares it: layout.toml or local/layout.toml
  std::vector<std::string> argv;  // argv[0] with its place filled in; the arguments as written
  std::vector<std::string> secrets;
};

// How a run ended.
struct WidgetRunEnd {
  WidgetRunEnd();
  WidgetRunEnd(const WidgetRunEnd&);
  WidgetRunEnd& operator=(const WidgetRunEnd&);
  ~WidgetRunEnd();
  bool ok = false;          // it ran to its end within its limits with exit code 0
  std::string out;          // what it printed, for ok
  bool started = false;     // a process was made for it
  bool refused = false;     // no process may be made for it, and `what` says why: others can write the file, a secret is not set
  std::string what;         // when !ok: "exited with 1", "timed out", or why it did not start
  std::string at;           // when, as a person reads a time: "10:42"
};

class ScriptWidgetSource : public WidgetSource {
 public:
  ScriptWidgetSource();
  ~ScriptWidgetSource() override;
  ScriptWidgetSource(const ScriptWidgetSource&) = delete;
  ScriptWidgetSource& operator=(const ScriptWidgetSource&) = delete;

  // layout.toml, a mode or local/paths.toml changed. Returns the tokens of the runs to stop: their widgets have gone or run something else now. `changed` is set when a line
  // may read differently.
  std::vector<uint64_t> Follow(const LayoutResolved& layout, const CommandContext& places, bool* changed);

  // The runs that go while no window shows their widget's slot: a request that has not started yet has nobody to start for.
  std::vector<uint64_t> Unseen(const WidgetSlotsShown& shown) const;
  // How long until the next look: when the next shown widget comes due, and kWidgetLookMs at the most, as a window may show a slot again without telling.
  int64_t NextLookMs(const WidgetClock& now, const WidgetSlotsShown& shown) const;
  // The widgets to run now, by id, the one that has waited longest past its time first (one that never ran before all others, in layout.toml's order).
  std::vector<std::string> Due(const WidgetClock& now, const WidgetSlotsShown& shown) const;
  // The run of `id` starts. Nothing when there is no such widget, or it cannot run now.
  std::optional<WidgetRun> Begin(std::string_view id, const WidgetClock& now);
  // The run ended. True when a line reads differently now. The end of a run that was told to stop only makes room.
  bool End(uint64_t token, const WidgetRunEnd& end);
  // Nothing is recorded for the run. It was never made (WidgetRunWasNotMade): the widget is due as it was before it. Or, with `due_now`, its answer is of no use (a secret
  // changed meanwhile): the widget is due at once.
  void Abandon(uint64_t token, bool due_now = false);

  // No program may run (Run my programs is off): every line goes, and so does what is known of earlier runs. Returns the runs to stop.
  std::vector<uint64_t> StopAll(bool* changed);
  // The browser lets go of the runner: nothing is known any more, not even the runs told to stop, as nobody will tell of their end.
  void Forget();
  // The secret `name` changed, or (empty) any may have: the widgets that name it are due at once and keep their text. Returns the runs to stop.
  std::vector<uint64_t> SecretChanged(std::string_view name);
  // Where the program of the run `token` is, as the runner found it. True when that is news. Asked before End; nothing for a run that was told to stop.
  bool NotePath(uint64_t token, const std::string& path);
  std::map<std::string, std::string> Paths() const;
  // Why a program was not started, by widget id: its place, or what the runner said at the last try (WidgetRunEnd::refused).
  std::map<std::string, std::string> Refusals() const;

  // How many runs count: the ones that go and the ones told to stop that have not ended.
  size_t Busy() const;
  // Whether there is a widget that could run: shown by layout.toml, with its place known.
  bool HasPrograms() const;
  std::optional<WidgetRow> RowFor(const WidgetEntry& widget) const override;

 private:
  struct State {
    State();
    State(const State&);
    State& operator=(const State&);
    ~State();
    WidgetEntry entry;
    std::string input;    // WidgetRunInput(entry)
    std::string program;  // argv[0] with its place filled in; empty when it cannot be
    std::string refused;  // why it cannot be
    uint64_t generation = 0;
    uint64_t run = 0;  // the token of the run that goes; 0: none
    std::optional<WidgetClock> last;    // when the last run started; none: due at once
    std::optional<WidgetClock> before;  // `last` as it was before the run that goes
    int failures = 0;
    bool filled = false;  // `text` is what the program said last
    std::string text, tooltip;
    WidgetClass mark = WidgetClass::kNone;
    std::string updated;  // when, as a person reads a time
    std::string problem;  // of the last run, a sentence without its end: "scripts/prs exited with 1 at 10:42"; empty after one that worked
    std::string path;
    std::string not_started;  // `problem`, when it is why no process was made (WidgetRunEnd::refused)
  };
  State* Find(std::string_view id);
  const State* Find(std::string_view id) const;
  bool CanRun(const State& state) const;
  // Whether `state` waits for its time only: it can run, a window shows it, and no run of it goes or is still ending.
  bool Waits(const State& state, const WidgetSlotsShown& shown) const;
  // How far past its time it is; below 0: how long it still waits. For a state with a `last`.
  int64_t PastMs(const State& state, const WidgetClock& now) const;
  // The run of `state`, when one goes, is one to stop.
  void Drop(State& state, std::vector<uint64_t>* stop);

  std::vector<State> states_;                 // in layout.toml's order
  std::map<uint64_t, std::string> stopping_;  // the runs told to stop, by token: whose they are
  uint64_t tokens_ = 0;
  uint64_t generations_ = 0;
};

// Two sources as one: the row of the first that has one. A widget is a program's or a mod's, never both, so which is first says nothing. Both must outlive it.
class MergedWidgetSource : public WidgetSource {
 public:
  MergedWidgetSource(const WidgetSource& first, const WidgetSource& second);
  ~MergedWidgetSource() override;
  std::optional<WidgetRow> RowFor(const WidgetEntry& widget) const override;

 private:
  std::reference_wrapper<const WidgetSource> first_;
  std::reference_wrapper<const WidgetSource> second_;
};

}  // namespace crescent::config
