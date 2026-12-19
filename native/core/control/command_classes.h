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
  kNever,  // refused: command_not_runnable
};
struct CommandClassEntry {
  std::string_view id;
  CommandClass command_class = CommandClass::kNever;
};
// The table, one row for each id.
std::span<const CommandClassEntry> CommandClasses();
// The class of an id; nullopt for an id that is not in the table, which a caller refuses like kNever.
std::optional<CommandClass> ClassOf(std::string_view id);
// The capability that running `id` needs; nullopt when it may not be run at all.
std::optional<std::string_view> CapabilityForCommand(std::string_view id);

}  // namespace crescent::control
