// Copyright 2026 Crescent Authors. MIT License.
// The command registry (issue #282, PR 1): Crescent's commands by stable string id, as portable data. The list itself is command_registry_table.h, which
// says what the fields mean and how ids are named. The browser's numbers for the same ids are in chromium/crescent/command_registry.h.
//
// A person's keybindings.toml names these ids (keybindings_map.h). This file also writes keybindings.reference.toml, the generated list that ships with the app
// (chromium/crescent/defaults/): after changing the table, run tools/keybindings_reference.py.
//
// C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace crescent::config {

// Who gets a command's key first when a website uses it too.
enum class CommandPriority { kBrowser, kBoth, kWebsite };
std::string_view CommandPriorityName(CommandPriority priority);  // "browser", "both", "website"

struct CommandInfo {
  std::string_view id;
  // What runs: the browser command as the table writes it ("IDC_NEW_TAB", "kGoToSpaceFirstCommand + 0"), or for an action its name.
  std::string_view target;
  bool is_action = false;  // no command number
  std::string_view group;
  CommandPriority priority = CommandPriority::kBrowser;
  std::string_view description;
  // The default keys on each system, separated by spaces; empty: none (SplitChords).
  std::string_view macos;
  std::string_view linux_keys;  // not `linux`: GNU compilers define that as a macro
  std::string_view windows;
};

// The groups, in the order the table and the reference file list them. omit_defaults will name these.
inline constexpr std::string_view kCommandGroups[] = {"command_bar", "tabs",       "tab_groups", "spaces",    "splits",
                                                      "sidebar",     "windows",    "navigation", "page",      "links",
                                                      "capture",     "library",    "developer",  "focus",     "app"};

// Every command, in the table's order.
std::span<const CommandInfo> Commands();
// The command with this id, or null.
const CommandInfo* FindCommand(std::string_view id);
// The chords of one of a CommandInfo's three key fields.
std::vector<std::string_view> SplitChords(std::string_view chords);
// The table's CRESCENT_MAC_FALLBACK_KEY lines: `chord` is a default macOS key of `holder` that runs `id` while the holder cannot run.
struct MacFallbackKey {
  std::string_view id;
  std::string_view chord;
  std::string_view holder;
};
std::span<const MacFallbackKey> MacFallbackKeys();
// The text of keybindings.reference.toml.
std::string KeybindingsReference();

}  // namespace crescent::config
