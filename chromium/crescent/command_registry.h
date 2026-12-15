// Copyright 2026 Crescent Authors. MIT License.
// The browser's side of the command registry (issue #282): the command number of each stable string id, and back. The one list of ids is
// native/core/config/command_registry_table.h (read there for the naming rule); this reads the same lines, so a number and its id cannot drift apart.
//
// Saved shortcut overrides (crescent.shortcut_overrides) stay keyed by number; CommandStringId names what a saved number is, and CommandNumber goes back.
#pragma once

#include <optional>
#include <string_view>

#include "crescent/sidebar_commands.h"

namespace crescent {

struct RegisteredCommand {
  std::string_view id;
  int number;  // 0 for an action, which has no command number
  std::u16string_view label;
};

inline constexpr RegisteredCommand kRegisteredCommands[] = {
#define CRESCENT_COMMAND(id, command, group, priority, description, macos, linux_keys, windows) {id, command, u"" description},
#define CRESCENT_ACTION(id, action, group, priority, description, macos, linux_keys, windows) {id, 0, u"" description},
#include <native/core/config/command_registry_table.h>
#undef CRESCENT_COMMAND
#undef CRESCENT_ACTION
};

// A second number that means a registered command: the Help menu item has its own, next to the one for the F1 key.
struct CommandAlias {
  int number;
  std::string_view id;
};
inline constexpr CommandAlias kCommandAliases[] = {{IDC_HELP_PAGE_VIA_MENU, "help.open"}};

// The id of a command number; none for a number that is not registered (and for 0, which every action has).
constexpr std::optional<std::string_view> CommandStringId(int number) {
  if (number <= 0) return std::nullopt;
  for (const auto& command : kRegisteredCommands) {
    if (command.number == number) return command.id;
  }
  for (const auto& alias : kCommandAliases) {
    if (alias.number == number) return alias.id;
  }
  return std::nullopt;
}

// The command number of an id; none for an unknown id and for an action.
constexpr std::optional<int> CommandNumber(std::string_view id) {
  for (const auto& command : kRegisteredCommands) {
    if (command.id == id && command.number != 0) return command.number;
  }
  return std::nullopt;
}

}  // namespace crescent
