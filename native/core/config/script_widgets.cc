// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/script_widgets.h"

#include <algorithm>
#include <utility>

#include "native/core/config/live_folders_map.h"
#include "native/core/config/program_queue.h"
#include "native/core/config/program_rules.h"

namespace crescent::config {
namespace {

// "scripts/prs exited with 1 at 10:42", or the reason alone for a program that never started.
std::string ProblemText(const WidgetEntry& widget, const WidgetRunEnd& end, const std::string& what) {
  if (!end.started) return what;
  std::string text = widget.argv.empty() ? what : ShortenedPath(widget.argv.front()) + " " + what;
  if (!end.at.empty()) text += " at " + end.at;
  return text;
}

}  // namespace

int64_t WidgetWaitSeconds(int failures, int64_t interval_seconds) {
  int64_t wait = interval_seconds;
  for (int i = 0; i < failures && wait < kMaxWidgetRetrySeconds; ++i) wait *= 2;
  return std::max(interval_seconds, std::min(wait, kMaxWidgetRetrySeconds));
}

int64_t WidgetElapsedMs(const WidgetClock& then, const WidgetClock& now) {
  return std::max<int64_t>({0, now.ticks_ms - then.ticks_ms, now.wall_ms - then.wall_ms});
}

bool PlaceShowsWidgets(const WidgetPlaceFacts& facts) { return facts.window_visible && !facts.minimized && facts.sidebar_drawn && facts.width > 0; }

std::string WidgetRunInput(const WidgetEntry& widget) {
  std::string input;
  // Each part with its length, so that two different lists never read the same.
  const auto add = [&input](std::string_view part) {
    input += std::to_string(part.size());
    input += ':';
    input += part;
  };
  for (const std::string& argument : widget.argv) add(argument);
  input += '|';
  add(widget.file);
  add(widget.inert ? "waits" : "");
  for (const std::string& name : widget.secrets) add(name);
  return input;
}

bool WidgetRunWasNotMade(std::string_view skipped, bool cancelled) { return LiveRunWasNotMade(skipped, cancelled) || skipped == kWidgetsBusyMessage; }

WidgetRun::WidgetRun() = default;
WidgetRun::WidgetRun(const WidgetRun&) = default;
WidgetRun& WidgetRun::operator=(const WidgetRun&) = default;
WidgetRun::~WidgetRun() = default;
WidgetRunEnd::WidgetRunEnd() = default;
WidgetRunEnd::WidgetRunEnd(const WidgetRunEnd&) = default;
WidgetRunEnd& WidgetRunEnd::operator=(const WidgetRunEnd&) = default;
WidgetRunEnd::~WidgetRunEnd() = default;
ScriptWidgetSource::State::State() = default;
ScriptWidgetSource::State::State(const State&) = default;
ScriptWidgetSource::State& ScriptWidgetSource::State::operator=(const State&) = default;
ScriptWidgetSource::State::~State() = default;
ScriptWidgetSource::ScriptWidgetSource() = default;
ScriptWidgetSource::~ScriptWidgetSource() = default;

ScriptWidgetSource::State* ScriptWidgetSource::Find(std::string_view id) {
  const auto found = std::find_if(states_.begin(), states_.end(), [id](const State& state) { return state.entry.id == id; });
  return found == states_.end() ? nullptr : &*found;
}

const ScriptWidgetSource::State* ScriptWidgetSource::Find(std::string_view id) const {
  const auto found = std::find_if(states_.begin(), states_.end(), [id](const State& state) { return state.entry.id == id; });
  return found == states_.end() ? nullptr : &*found;
}

bool ScriptWidgetSource::CanRun(const State& state) const { return !state.entry.hidden && !state.entry.inert && !state.program.empty(); }

void ScriptWidgetSource::Drop(State& state, std::vector<uint64_t>* stop) {
  if (!state.run) return;
  stop->push_back(state.run);
  stopping_[state.run] = state.entry.id;
  state.run = 0;
}

std::vector<uint64_t> ScriptWidgetSource::Follow(const LayoutResolved& layout, const CommandContext& places, bool* changed) {
  *changed = false;
  std::vector<uint64_t> stop;
  std::vector<State> next;
  for (const WidgetEntry& widget : layout.widgets) {
    if (widget.argv.empty()) continue;  // a mod's line
    State state;
    state.entry = widget;
    state.input = WidgetRunInput(widget);
    if (!widget.inert) {
      // Only the program itself may name a place. An argument is given as it is written, whatever it holds.
      FilledRun filled = FillRunArguments({widget.argv.front()}, RunTexts(), places);
      if (filled.ok && !filled.argv.empty()) {
        state.program = std::move(filled.argv.front());
      } else {
        state.refused = std::move(filled.problem);
      }
    }
    State* const old = Find(widget.id);
    if (old && old->input == state.input && old->program == state.program && old->refused == state.refused) {
      if (old->entry != widget) *changed = true;
      if (widget.hidden && old->run) {
        old->last = old->before;
        Drop(*old, &stop);
      }
      old->entry = widget;
      next.push_back(std::move(*old));
      old->entry.id.clear();  // taken: what is left in states_ has gone
      old->run = 0;
      continue;
    }
    state.generation = ++generations_;
    *changed = true;
    next.push_back(std::move(state));
  }
  for (State& gone : states_) {
    if (gone.entry.id.empty()) continue;
    *changed = true;
    Drop(gone, &stop);
  }
  states_ = std::move(next);
  return stop;
}

bool ScriptWidgetSource::Waits(const State& state, const WidgetSlotsShown& shown) const {
  if (state.run || !CanRun(state) || !shown.Shows(state.entry.slot)) return false;
  // Not while the one before is still ending: not two at once.
  return std::none_of(stopping_.begin(), stopping_.end(), [&state](const auto& run) { return run.second == state.entry.id; });
}

std::vector<uint64_t> ScriptWidgetSource::Unseen(const WidgetSlotsShown& shown) const {
  std::vector<uint64_t> tokens;
  for (const State& state : states_) {
    if (state.run && !shown.Shows(state.entry.slot)) tokens.push_back(state.run);
  }
  return tokens;
}

int64_t ScriptWidgetSource::PastMs(const State& state, const WidgetClock& now) const {
  return WidgetElapsedMs(*state.last, now) - WidgetWaitSeconds(state.failures, state.entry.interval_seconds) * 1000;
}

int64_t ScriptWidgetSource::NextLookMs(const WidgetClock& now, const WidgetSlotsShown& shown) const {
  int64_t next = kWidgetLookMs;
  for (const State& state : states_) {
    if (!state.last || !Waits(state, shown)) continue;
    // One that is due already could not start now (two run): the next look is soon enough.
    if (const int64_t past = PastMs(state, now); past < 0) next = std::min(next, -past);
  }
  return next;
}

std::vector<std::string> ScriptWidgetSource::Due(const WidgetClock& now, const WidgetSlotsShown& shown) const {
  struct Waiting {
    int64_t past_ms = 0;
    bool first = false;
    std::string id;
  };
  std::vector<Waiting> waiting;
  for (const State& state : states_) {
    if (!Waits(state, shown)) continue;
    Waiting one;
    one.id = state.entry.id;
    one.first = !state.last;
    if (state.last) one.past_ms = PastMs(state, now);
    if (one.first || one.past_ms >= 0) waiting.push_back(std::move(one));
  }
  std::stable_sort(waiting.begin(), waiting.end(), [](const Waiting& a, const Waiting& b) { return a.first != b.first ? a.first : a.past_ms > b.past_ms; });
  std::vector<std::string> ids;
  for (Waiting& one : waiting) ids.push_back(std::move(one.id));
  return ids;
}

std::optional<WidgetRun> ScriptWidgetSource::Begin(std::string_view id, const WidgetClock& now) {
  State* const state = Find(id);
  if (!state || state->run || !CanRun(*state)) return std::nullopt;
  state->run = ++tokens_;
  state->before = state->last;
  state->last = now;
  WidgetRun run;
  run.token = state->run;
  run.id = state->entry.id;
  run.file = state->entry.file;
  run.argv = state->entry.argv;
  run.argv.front() = state->program;
  run.secrets = state->entry.secrets;
  return run;
}

bool ScriptWidgetSource::End(uint64_t token, const WidgetRunEnd& end) {
  if (stopping_.erase(token)) return false;
  const auto found = std::find_if(states_.begin(), states_.end(), [token](const State& state) { return token && state.run == token; });
  if (found == states_.end()) return false;
  State& state = *found;
  state.run = 0;
  const WidgetOutput output = end.ok ? ReadWidgetOutput(end.out) : WidgetOutput();
  if (!output.ok) {
    ++state.failures;
    std::string problem = ProblemText(state.entry, end, end.ok ? output.problem : end.what);
    const bool news = problem != state.problem;
    state.problem = std::move(problem);
    state.not_started = end.refused ? end.what : std::string();
    return news;
  }
  const bool news = !state.filled || !state.problem.empty() || state.text != output.text || state.tooltip != output.tooltip || state.mark != output.mark;
  state.failures = 0;
  state.problem.clear();
  state.not_started.clear();
  state.filled = true;
  state.text = output.text;
  state.tooltip = output.tooltip;
  state.mark = output.mark;
  state.updated = end.at;
  return news;
}

void ScriptWidgetSource::Abandon(uint64_t token, bool due_now) {
  if (stopping_.erase(token)) return;
  for (State& state : states_) {
    if (!token || state.run != token) continue;
    state.run = 0;
    state.last = due_now ? std::nullopt : state.before;
  }
}

std::vector<uint64_t> ScriptWidgetSource::StopAll(bool* changed) {
  *changed = false;
  std::vector<uint64_t> stop;
  for (State& state : states_) {
    Drop(state, &stop);
    if (state.filled || !state.problem.empty()) *changed = true;
    State fresh;
    fresh.entry = std::move(state.entry);
    fresh.input = std::move(state.input);
    fresh.program = std::move(state.program);
    fresh.refused = std::move(state.refused);
    fresh.path = std::move(state.path);
    fresh.generation = state.generation;
    state = std::move(fresh);
  }
  return stop;
}

void ScriptWidgetSource::Forget() {
  states_.clear();
  stopping_.clear();
}

std::vector<uint64_t> ScriptWidgetSource::SecretChanged(std::string_view name) {
  std::vector<uint64_t> stop;
  for (State& state : states_) {
    const std::vector<std::string>& names = state.entry.secrets;
    if (names.empty() || (!name.empty() && std::find(names.begin(), names.end(), name) == names.end())) continue;
    Drop(state, &stop);
    state.last.reset();
    state.failures = 0;
  }
  return stop;
}

bool ScriptWidgetSource::NotePath(uint64_t token, const std::string& path) {
  const auto found = std::find_if(states_.begin(), states_.end(), [token](const State& state) { return token && state.run == token; });
  if (found == states_.end() || path.empty() || found->path == path) return false;
  found->path = path;
  return true;
}

std::map<std::string, std::string> ScriptWidgetSource::Paths() const {
  std::map<std::string, std::string> paths;
  for (const State& state : states_) {
    if (!state.path.empty()) paths[state.entry.id] = state.path;
  }
  return paths;
}

std::map<std::string, std::string> ScriptWidgetSource::Refusals() const {
  std::map<std::string, std::string> refusals;
  for (const State& state : states_) {
    const std::string& why = state.refused.empty() ? state.not_started : state.refused;
    if (!why.empty()) refusals[state.entry.id] = why;
  }
  return refusals;
}

size_t ScriptWidgetSource::Busy() const {
  return stopping_.size() + static_cast<size_t>(std::count_if(states_.begin(), states_.end(), [](const State& state) { return state.run != 0; }));
}

bool ScriptWidgetSource::HasPrograms() const {
  return std::any_of(states_.begin(), states_.end(), [this](const State& state) { return CanRun(state); });
}

std::optional<WidgetRow> ScriptWidgetSource::RowFor(const WidgetEntry& widget) const {
  if (widget.argv.empty()) return std::nullopt;
  const State* const state = Find(widget.id);
  // The layout is newer than what this knows: an old answer is not shown for it.
  if (!state || state->input != WidgetRunInput(widget)) return std::nullopt;
  const std::string& problem = state->refused.empty() ? state->problem : state->refused;
  if (!state->filled && problem.empty()) return std::nullopt;
  WidgetRow row;
  row.program = true;
  row.layout_id = widget.id;
  row.generation = state->generation;
  row.stale = !problem.empty();
  row.program_click = widget.click;
  row.on_click = widget.on_click;
  if (state->filled) {
    row.text = state->text;
    row.mark = state->mark;
    row.accessible_name = widget.title.empty() ? state->text : widget.title + ": " + state->text;
    // Said in words too: a colour alone tells some people nothing.
    if (state->mark == WidgetClass::kWarning) row.accessible_name += ", warning";
    if (state->mark == WidgetClass::kCritical) row.accessible_name += ", critical";
  } else {
    // It never had a text: its name, so that a program that does not work can be seen.
    row.text = widget.title.empty() ? widget.id : widget.title;
    row.accessible_name = row.text;
  }
  if (row.stale) row.accessible_name += ", not up to date";
  row.tooltip = row.accessible_name;
  if (!state->tooltip.empty()) row.tooltip += "\n" + state->tooltip;
  if (row.stale) {
    row.tooltip += "\n" + problem + ".";
    if (!state->updated.empty()) row.tooltip += " Last updated " + state->updated + ".";
  }
  return row;
}

MergedWidgetSource::MergedWidgetSource(const WidgetSource& first, const WidgetSource& second) : first_(first), second_(second) {}
MergedWidgetSource::~MergedWidgetSource() = default;

std::optional<WidgetRow> MergedWidgetSource::RowFor(const WidgetEntry& widget) const {
  std::optional<WidgetRow> row = first_.get().RowFor(widget);
  return row ? row : second_.get().RowFor(widget);
}

}  // namespace crescent::config
