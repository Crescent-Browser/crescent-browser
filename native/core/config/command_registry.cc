// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/command_registry.h"

namespace crescent::config {
namespace {

constexpr CommandInfo kCommands[] = {
#define CRESCENT_COMMAND(id, command, group, priority, description, macos, linux_keys, windows) \
  {id, #command, false, group, CommandPriority::priority, description, macos, linux_keys, windows},
#define CRESCENT_ACTION(id, action, group, priority, description, macos, linux_keys, windows) \
  {id, #action, true, group, CommandPriority::priority, description, macos, linux_keys, windows},
#include "native/core/config/command_registry_table.h"
#undef CRESCENT_COMMAND
#undef CRESCENT_ACTION
};

constexpr MacFallbackKey kMacFallbackKeys[] = {
#define CRESCENT_COMMAND(...)
#define CRESCENT_ACTION(...)
#define CRESCENT_MAC_FALLBACK_KEY(id, chord, holder) {id, chord, holder},
#include "native/core/config/command_registry_table.h"
#undef CRESCENT_COMMAND
#undef CRESCENT_ACTION
#undef CRESCENT_MAC_FALLBACK_KEY
};

constexpr std::string_view kReferenceHeader =
    R"(# Copyright 2026 Crescent Authors. MIT License.
#
# Crescent Browser's commands and their default keyboard shortcuts.
#
# This file is generated from Crescent's command registry and is read-only: every update replaces it, and editing it changes nothing. Your own shortcuts
# go in keybindings.toml in your config folder (~/.config/crescent/keybindings.toml; on Windows %APPDATA%\Crescent\config\keybindings.toml), which
# Crescent reads again whenever you save it. A line names a key and one of the ids below:
#
#   [all]                       # or [macos], [linux], [windows]
#   "Mod+Alt+9" = "page.find"   # one more key for the command: the keys listed here stay
#   "Mod+Shift+J" = ""          # this key does nothing
#
# Keys are written as below. Settings > Shortcuts writes your changes into this computer's section of keybindings.toml ([macos], [linux] or
# [windows]): that file is the one place your shortcuts are kept.
#
# A line may also name one of these instead of a key. Sequences, holding a key and swipes are for macOS only, so write them under [macos]:
#
#   [macos]
#   "Mod+G A" = "space.previous"               # press Mod+G, then A
#   "Mod+G S" = "space.next"
#   "hold:Alt" = "sidebar.toggle"              # hold Alt alone
#   "gesture:swipe3_left" = "space.previous"   # a three-finger swipe
#
#   [all]
#   "mouse:4" = "tab.cycle_previous"           # the mouse's back button
#
# sequence     two or three keys with one space between them. The first is written like any key; later ones may be plain keys. Escape and the keys the
#              system keeps cannot be used. At most 100 sequences. After each key Crescent waits 1.5 s for the next and shows what can follow. The first
#              key of a sequence does nothing alone, and neither the page nor Crescent gets it.
# hold:        one modifier held alone for 0.4 s: hold:Alt, hold:Ctrl, hold:Shift, hold:Cmd or hold:Fn. It runs once. Any other key, click or scroll before
#              that ends it, and it starts again once every modifier is up.
# mouse:       the side buttons over a page: mouse:4 (back) or mouse:5 (forward).
# gesture:     a three-finger swipe: gesture:swipe3_left, gesture:swipe3_right, gesture:swipe3_up or gesture:swipe3_down.
#
# id           the command's name. Ids stay the same from one version to the next.
# description  what it does.
# group        commands that belong together. Group names stay the same too.
# priority     who gets the key first when a website uses it too: "browser", "both" (the website, then a second press runs Crescent's command) or
#              "website".
# macos, linux, windows
#              the default keys, the one menus show first. [] means no key on that system today. Mod is Cmd on macOS and Ctrl elsewhere.
#              Number-pad keys and media keys that do the same are not listed. In right-to-left languages the macOS menu keys for Back and Forward swap.
#
# Crescent runs on macOS today: the Linux and Windows keys are what those versions have so far.
)";

// The table's text is plain ASCII without quotes or backslashes (command_registry_test), so it needs no escaping.
void AppendString(std::string& out, std::string_view key, std::string_view value) {
  out.append(key).append(" = \"").append(value).append("\"\n");
}

void AppendChords(std::string& out, std::string_view key, std::string_view chords) {
  out.append(key).append(" = [");
  bool first = true;
  for (std::string_view chord : SplitChords(chords)) {
    if (!first) out.append(", ");
    first = false;
    out.append("\"").append(chord).append("\"");
  }
  out.append("]\n");
}

}  // namespace

std::string_view CommandPriorityName(CommandPriority priority) {
  switch (priority) {
    case CommandPriority::kBrowser:
      return "browser";
    case CommandPriority::kBoth:
      return "both";
    case CommandPriority::kWebsite:
      return "website";
  }
  return "browser";
}

std::span<const CommandInfo> Commands() {
  return kCommands;
}

const CommandInfo* FindCommand(std::string_view id) {
  for (const CommandInfo& command : kCommands) {
    if (command.id == id) return &command;
  }
  return nullptr;
}

std::vector<std::string_view> SplitChords(std::string_view chords) {
  std::vector<std::string_view> result;
  while (!chords.empty()) {
    const size_t space = chords.find(' ');
    if (space == std::string_view::npos) {
      result.push_back(chords);
      break;
    }
    if (space > 0) result.push_back(chords.substr(0, space));
    chords.remove_prefix(space + 1);
  }
  return result;
}

std::span<const MacFallbackKey> MacFallbackKeys() {
  return kMacFallbackKeys;
}

std::string KeybindingsReference() {
  std::string out(kReferenceHeader);
  for (const CommandInfo& command : kCommands) {
    out.append("\n[[command]]\n");
    AppendString(out, "id", command.id);
    AppendString(out, "description", command.description);
    AppendString(out, "group", command.group);
    AppendString(out, "priority", CommandPriorityName(command.priority));
    AppendChords(out, "macos", command.macos);
    AppendChords(out, "linux", command.linux_keys);
    AppendChords(out, "windows", command.windows);
  }
  return out;
}

}  // namespace crescent::config
