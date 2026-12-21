// Copyright 2026 Crescent Authors. MIT License.
// What `commands run` may do with each command id (docs/plans/v0.2/cli-and-agents.md, section 3.4). Every id of native/core/config/command_ids.lock has a
// class, and ctest (crescent_control) fails when one does not, so a new command cannot arrive unclassified.
#pragma once

#include <optional>
#include <span>
#include <string_view>

namespace crescent::control {

enum class CommandClass {
  kSafe,   // needs commands.safe, which is granted
  kAsk,    // needs commands.all, which asks
  kNever,  // refused: never_allowed
};
// What a command does to tabs. Every row says, so a new command that closes one cannot be added without the author choosing.
enum class TabEffect {
  kKeeps,   // it closes, archives, unloads or discards no tab, and closes no tab group or window
  kCloses,  // it does, and a script may not run it: not_for_scripts. Scripts close tabs with tab close or tabs close.
  kSplits,  // it makes, changes or takes apart a split view, or moves among its panes, and a script may not run it: not_for_scripts
};
struct CommandClassEntry {
  std::string_view id;
  CommandClass command_class = CommandClass::kNever;
  TabEffect tabs;  // no default: a row that leaves it out does not build
};
// The table, one row for each id.
std::span<const CommandClassEntry> CommandClasses();
// The class of an id; nullopt for an id that is not in the table, which a caller refuses like kNever.
std::optional<CommandClass> ClassOf(std::string_view id);
// Whether running `id` closes, archives, unloads or discards tabs, or closes a tab group or a window. False for an id that is not in the table.
bool ClosesTabs(std::string_view id);
// Whether running `id` works on split views (every split.* command that does not close). False for an id that is not in the table.
bool ChangesSplits(std::string_view id);
// Whether a script may not run `id`, whatever its class: it closes tabs or works on split views.
inline bool NotForScriptsToRun(std::string_view id) { return ClosesTabs(id) || ChangesSplits(id); }
// The capability that running `id` needs; nullopt when it may not be run at all.
std::optional<std::string_view> CapabilityForCommand(std::string_view id);

}  // namespace crescent::control
