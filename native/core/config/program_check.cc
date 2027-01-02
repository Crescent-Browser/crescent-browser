// Copyright 2026 Crescent Authors. MIT License.
// Whether following an entry of a config file can start a program: see program_check.h.
#include "native/core/config/program_check.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <utility>

#include "native/core/config/command_registry.h"
#include "native/core/config/mod_panel_ids.h"
#include "native/core/config/openable_address.h"

namespace crescent::config {

namespace {

// Every command and action of the registry that starts nothing. One that is in neither list is "not known": a new command stays held back until somebody has read what it
// does and written it here (test/program_check_test.cc fails until then).
constexpr auto kStartsNothing = std::to_array<std::string_view>({
    "command_bar.open", "command_bar.open_current_url",
    "tab.new", "tab.archive", "tab.reopen_closed", "tab.toggle_pin", "tab.toggle_favorite", "tab.duplicate", "today.clear", "document.new",
    "tab.next", "tab.previous", "tab.cycle_next", "tab.cycle_previous", "tab.move_next", "tab.move_previous", "tab.select_1", "tab.select_2",
    "tab.select_3", "tab.select_4", "tab.select_5", "tab.select_6", "tab.select_7", "tab.select_8", "tab.select_last", "tab.search",
    "tab_group.create", "tab_group.new_tab", "tab_group.close", "tab_group.next", "tab_group.previous",
    "space.create", "space.rename", "space.next", "space.previous", "space.select_1", "space.select_2", "space.select_3", "space.select_4",
    "space.select_5", "space.select_6", "space.select_7", "space.select_8", "space.select_9",
    "split.create", "split.add_right", "split.add_left", "split.close_pane", "split.next_pane", "split.previous_pane", "split.focus_pane_1",
    "split.focus_pane_2", "split.focus_pane_3", "split.focus_pane_4", "split.separate",
    "sidebar.toggle", "sidebar.toggle_collapse", "folder.collapse_all", "folder.expand_all",
    "window.new", "window.new_private", "window.new_blank", "window.new_little", "window.close", "window.minimize", "window.toggle_fullscreen",
    "window.toggle_fullscreen_toolbar",
    "page.back", "page.forward", "page.reload", "page.reload_bypassing_cache", "page.stop", "address_bar.focus", "address_bar.search",
    "file.open",
    "page.find", "page.find_next", "page.find_previous", "page.print", "page.print_system_dialog", "page.save_as", "zoom.in", "zoom.out",
    "zoom.reset", "reading_mode.show", "caret_browsing.toggle", "site.toggle_blocking", "superboost.zap",
    "url.copy_clean", "url.copy_markdown", "url.copy_quote",
    "capture.select_area", "capture.copy_full_page", "capture.save_portrait", "capture.record_page", "snapshot.take", "snapshot.open_live_page",
    "archive.show", "snoozed.show", "downloads.open", "history.open", "bookmarks.open_manager", "bookmarks_bar.toggle", "bookmarks.add_tab",
    "bookmarks.add_all_tabs",
    "devtools.open", "devtools.toggle", "devtools.open_console", "devtools.inspect", "page.view_source",
    "window.focus_next_region", "window.focus_previous_region", "page.focus", "toolbar.focus", "bookmarks_bar.focus", "menu_bar.focus", "popup.focus",
    "app.show_menu", "app.quit", "browsing_data.clear", "settings.open", "extensions.open", "profile.show_menu", "help.open", "task_manager.open",
    "welcome.open", "guide.open", "mode.show",
});

struct Judged {
  std::string_view id;
  ProgramAnswer answer;
  std::string_view why;
};
constexpr auto kOthers = std::to_array<Judged>({
    {"superboost.toggle_site", ProgramAnswer::kProgram, "can turn on a SuperBoost, which may hold a script"},
    {"url.email", ProgramAnswer::kProgram, "opens the mail app"},
    {"page.go_home", ProgramAnswer::kNotKnown, "opens the Home page, whose address the settings or a launch flag choose and which can be a file"},
    {"mode.off", ProgramAnswer::kNotKnown, "turns the mode off, and what that brings is not looked at"},
});

// What one id does by itself. kNoProgram and no `why`: nothing to say.
struct Step {
  ProgramAnswer answer = ProgramAnswer::kNoProgram;
  std::string_view why;
};

Step StepOfRegistry(std::string_view id) {
  if (std::find(kStartsNothing.begin(), kStartsNothing.end(), id) != kStartsNothing.end()) return {};
  const auto other = std::find_if(kOthers.begin(), kOthers.end(), [id](const Judged& one) { return one.id == id; });
  if (other != kOthers.end()) return {other->answer, other->why};
  return {ProgramAnswer::kNotKnown, "is a command nobody has looked at yet"};
}

Step StepOfAddress(std::string_view url) {
  if (IsOpenableAddress(url)) return {};
  return {ProgramAnswer::kNotKnown, "opens an address that is not a web page"};
}

Step StepOfOpen(const OpenSpec& open) {
  if (!open.path.empty()) return {ProgramAnswer::kProgram, "opens a file or a folder of this computer"};
  return StepOfAddress(open.url);
}

constexpr Step kRuns = {ProgramAnswer::kProgram, "runs a program"};

// The walk. Ids are looked at in the order they are found, so the first program found is at the end of one of the shortest ways.
class Walk {
 public:
  explicit Walk(std::span<const CommandEntry> entries) : entries_(entries) {
    for (size_t i = 0; i < entries_.size(); ++i) by_id_.emplace(entries_[i].id, i);
  }

  ProgramFinding From(std::string_view id) {
    Follow(id, kStart);
    for (size_t at = 0; at < found_.size(); ++at) {
      Look(at);
      if (program_) return *std::move(program_);
    }
    if (not_known_) return *std::move(not_known_);
    return ProgramFinding(ProgramAnswer::kNoProgram, {}, std::string());
  }

 private:
  static constexpr size_t kStart = static_cast<size_t>(-1);
  struct Found {
    std::string_view id;
    size_t from;  // the place in found_ of the id that named it, or kStart
  };

  void Follow(std::string_view id, size_t from) {
    if (seen_.insert(id).second) found_.push_back({id, from});
  }

  void Look(size_t at) {
    const std::string_view id = found_[at].id;
    if (FindCommand(id) != nullptr) return Note(at, StepOfRegistry(id));
    if (IsModPanelCommandId(id)) return Note(at, {ProgramAnswer::kProgram, "is a mod's panel, which runs the mod's code"});
    if (IsModPageCommandId(id)) return Note(at, {ProgramAnswer::kProgram, "is a mod's page, which runs the mod's code"});
    const auto [first, last] = by_id_.equal_range(id);
    if (first == last) return Note(at, {ProgramAnswer::kNotKnown, "is not a command or an entry of commands.jsonc"});
    for (auto entry = first; entry != last; ++entry) LookAtEntry(at, entries_[entry->second]);
  }

  void LookAtEntry(size_t at, const CommandEntry& entry) {
    switch (entry.kind) {
      case CommandKind::kUrl: return Note(at, StepOfAddress(entry.url));
      case CommandKind::kOpen: return Note(at, StepOfOpen(entry.open));
      case CommandKind::kRun:
      case CommandKind::kProvider: return Note(at, kRuns);
      case CommandKind::kSteps:
        for (const CommandStep& step : entry.steps) LookAtStep(at, step);
        return;
    }
    Note(at, {ProgramAnswer::kNotKnown, "is of a kind nobody has looked at yet"});
  }

  void LookAtStep(size_t at, const CommandStep& step) {
    switch (step.kind) {
      case StepKind::kCommand: return Follow(step.command, at);
      case StepKind::kOpen: return Note(at, StepOfOpen(step.open));
      case StepKind::kRun: return Note(at, kRuns);
      case StepKind::kWait: return;
      case StepKind::kMode: return Note(at, {ProgramAnswer::kNotKnown, "turns a mode on or off, and what that brings is not looked at"});
    }
    Note(at, {ProgramAnswer::kNotKnown, "has a step of a kind nobody has looked at yet"});
  }

  // Keeps the first program, and the first place where nothing is known: a program found later still counts for more.
  void Note(size_t at, const Step& step) {
    std::optional<ProgramFinding>* slot = step.answer == ProgramAnswer::kProgram ? &program_ : step.answer == ProgramAnswer::kNotKnown ? &not_known_ : nullptr;
    if (slot == nullptr || slot->has_value()) return;
    std::vector<std::string> way;
    for (size_t i = at; i != kStart; i = found_[i].from) way.emplace_back(found_[i].id);
    std::reverse(way.begin(), way.end());
    slot->emplace(step.answer, std::move(way), std::string(step.why));
  }

  const std::span<const CommandEntry> entries_;
  std::multimap<std::string_view, size_t> by_id_;
  std::vector<Found> found_;
  std::set<std::string_view> seen_;
  std::optional<ProgramFinding> program_;
  std::optional<ProgramFinding> not_known_;
};

}  // namespace

ProgramFinding::ProgramFinding() = default;
ProgramFinding::ProgramFinding(ProgramAnswer the_answer, std::vector<std::string> the_way, std::string the_why)
    : answer(the_answer), way(std::move(the_way)), why(std::move(the_why)) {}
ProgramFinding::ProgramFinding(const ProgramFinding&) = default;
ProgramFinding::ProgramFinding(ProgramFinding&&) noexcept = default;
ProgramFinding& ProgramFinding::operator=(const ProgramFinding&) = default;
ProgramFinding& ProgramFinding::operator=(ProgramFinding&&) noexcept = default;
ProgramFinding::~ProgramFinding() = default;

ProgramFinding CheckCommandId(std::string_view id, std::span<const CommandEntry> entries) { return Walk(entries).From(id); }

ProgramFinding CheckMenuNode(const MenuNode& node, std::span<const CommandEntry> entries) {
  switch (node.kind) {
    case MenuNodeKind::kOverride:
    case MenuNodeKind::kRow: return CheckCommandId(node.command, entries);
    case MenuNodeKind::kGroup: return ProgramFinding(ProgramAnswer::kNoProgram, {}, std::string());
  }
  return ProgramFinding();
}

ProgramFinding CheckRule(const Rule& rule) {
  // Every field by name, so a rule that can do one thing more does not compile until somebody has read this.
  [[maybe_unused]] const auto& [id, order, sites, contains, title, tagged, profile, space, pin_to, peek, archive_hours, keep_loaded, tags] = rule;
  return ProgramFinding(ProgramAnswer::kNoProgram, {}, std::string());
}

}  // namespace crescent::config
