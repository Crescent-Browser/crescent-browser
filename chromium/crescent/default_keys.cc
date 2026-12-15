// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/default_keys.h"

#include <algorithm>
#include <iterator>
#include <string>

#include "crescent/command_registry.h"
#include "ui/events/event_constants.h"
#include <native/core/config/command_registry.h>

namespace crescent {
namespace {

static_assert(std::ranges::all_of(kMacMenuKeyCommands, [](std::string_view id) { return CommandNumber(id).has_value(); }),
              "a menu command is not in the registry");
static_assert(std::ranges::all_of(kMacMenuOnlyShows,
                                  [](std::string_view id) { return std::ranges::find(kMacMenuKeyCommands, id) != std::end(kMacMenuKeyCommands); }),
              "a menu item that only shows its key is a menu command");

// A chord's key name (config::KeyNames()) as a key code.
ui::KeyboardCode KeyCodeForName(std::string_view name) {
  if (name.size() == 1 && name[0] >= 'A' && name[0] <= 'Z') return static_cast<ui::KeyboardCode>(ui::VKEY_A + (name[0] - 'A'));
  if (name.size() == 1 && name[0] >= '0' && name[0] <= '9') return static_cast<ui::KeyboardCode>(ui::VKEY_0 + (name[0] - '0'));
  for (int number = 1; number <= 24; ++number) {
    if (name == "F" + std::to_string(number)) return static_cast<ui::KeyboardCode>(ui::VKEY_F1 + number - 1);
  }
  std::u16string_view theirs;
  for (const auto& [chord_name, settings_name] : kRenamedKeys)
    if (name == chord_name) theirs = settings_name;
  for (const NamedKey& item : kNamedKeys) {
    // The names are plain ASCII.
    if (item.name == theirs || std::ranges::equal(item.name, name)) return item.key;
  }
  return ui::VKEY_UNKNOWN;
}

std::string_view DefaultChords(const config::CommandInfo& command, config::Os os) {
  switch (os) {
    case config::Os::kMac:
      return command.macos;
    case config::Os::kLinux:
      return command.linux_keys;
    case config::Os::kWindows:
      return command.windows;
  }
  return {};
}

std::optional<ui::Accelerator> ReadChord(std::string_view text, config::Os os) {
  const config::ParsedChord parsed = config::ParseKeyChord(text, os);
  return parsed.chord ? AcceleratorForChord(*parsed.chord) : std::nullopt;
}

// The number a menu item has for a command: Help's item has its own, next to the one for the F1 key.
std::optional<int> MenuNumber(std::string_view id) {
  for (const CommandAlias& alias : kCommandAliases)
    if (alias.id == id) return alias.number;
  return CommandNumber(id);
}

// Gives `command`'s menu item the first macOS key of `keys_of`, or none (`keys_of` empty, or a command without a key).
void SetMenuKey(std::map<int, ui::Accelerator>& menu, std::string_view command, std::string_view keys_of) {
  const auto number = MenuNumber(command);
  if (!number) return;
  menu.erase(*number);
  const config::CommandInfo* info = config::FindCommand(keys_of);
  if (!info) return;
  const auto chords = config::SplitChords(info->macos);
  if (chords.empty()) return;
  if (const auto key = ReadChord(chords.front(), config::Os::kMac)) menu.emplace(*number, *key);
}

}  // namespace

std::optional<ui::Accelerator> AcceleratorForChord(const config::KeyChord& chord) {
  const ui::KeyboardCode key = KeyCodeForName(chord.key);
  if (key == ui::VKEY_UNKNOWN) return std::nullopt;
  int modifiers = 0;
  for (const auto& [flag, event_flag] : kChordModifiers)
    if (chord.modifiers & flag) modifiers |= event_flag;
  return ui::Accelerator(key, modifiers);
}

std::vector<RegistryKey> RegistryKeys(config::Os os) {
  std::vector<RegistryKey> keys;
  for (const config::CommandInfo& command : config::Commands()) {
    const auto number = CommandNumber(command.id);
    if (!number) continue;  // an action, which has no default key
    for (std::string_view chord : config::SplitChords(DefaultChords(command, os))) {
      if (const auto key = ReadChord(chord, os)) keys.push_back({*number, *key});
    }
  }
  return keys;
}

std::vector<ui::Accelerator> DefaultKeysFor(int command) {
  std::vector<ui::Accelerator> keys;
  for (const RegistryKey& entry : RegistryKeys(kKeySystem))
    if (entry.command == command) keys.push_back(entry.key);
  return keys;
}

bool RegistrySpeaksFor(int command, ui::KeyboardCode key, int modifiers) {
  if (!CommandStringId(command) || (modifiers & ui::EF_ALTGR_DOWN)) return false;
  if ((key >= ui::VKEY_A && key <= ui::VKEY_Z) || (key >= ui::VKEY_0 && key <= ui::VKEY_9) || (key >= ui::VKEY_F1 && key <= ui::VKEY_F24)) return true;
  return std::ranges::any_of(kNamedKeys, [key](const NamedKey& item) { return item.key == key; });
}

std::vector<RegistryKey> SharedTableKeys(config::Os os) {
  std::vector<RegistryKey> keys = RegistryKeys(os);
  if (os == config::Os::kMac) std::erase_if(keys, [](const RegistryKey& entry) { return entry.key.modifiers() != 0; });
  return keys;
}

void UseRegistryMenuKeys(std::map<int, ui::Accelerator>& menu, bool web_app) {
  // Chromium's own entries for the registry's commands go: the registry says which of them show a key, and which key.
  std::erase_if(menu, [](const auto& entry) { return CommandStringId(entry.first).has_value(); });
  for (std::string_view id : kMacMenuKeyCommands) SetMenuKey(menu, id, id);
  UseRegistryWebAppMenuKeys(menu, web_app);
}

void UseRegistryWebAppMenuKeys(std::map<int, ui::Accelerator>& menu, bool web_app) {
  SetMenuKey(menu, "window.close", web_app ? "tab.archive" : "window.close");
  SetMenuKey(menu, "page.save_as", web_app ? "sidebar.toggle" : "page.save_as");
  SetMenuKey(menu, "sidebar.toggle", web_app ? "" : "sidebar.toggle");
}

bool MacMenuOnlyShowsKey(int command) {
  return std::ranges::any_of(kMacMenuOnlyShows, [command](std::string_view id) { return CommandNumber(id) == command; });
}

std::vector<RegistryKey> MacHiddenKeys() {
  std::vector<RegistryKey> keys;
  for (const config::CommandInfo& command : config::Commands()) {
    const auto number = CommandNumber(command.id);
    if (!number) continue;
    const bool menu_runs_first = std::ranges::find(kMacMenuKeyCommands, command.id) != std::end(kMacMenuKeyCommands) && !MacMenuOnlyShowsKey(*number);
    const auto chords = config::SplitChords(command.macos);
    for (size_t i = menu_runs_first ? 1 : 0; i < chords.size(); ++i) {
      if (std::ranges::any_of(kMacKeysTheMenuAnswers,
                              [&](const MenuAnswersKey& menu) { return menu.id == command.id && menu.chord == chords[i]; })) {
        continue;
      }
      const auto key = ReadChord(chords[i], config::Os::kMac);
      // A key held with nothing is GetAcceleratorList's, and the hidden table cannot name Fn.
      if (key && key->modifiers() != 0 && !(key->modifiers() & ui::EF_FUNCTION_DOWN)) keys.push_back({*number, *key});
    }
  }
  // A greyed menu item takes no key, so these are reached only while the holder cannot run.
  for (const config::MacFallbackKey& fallback : config::MacFallbackKeys()) {
    const auto number = CommandNumber(fallback.id);
    const auto key = ReadChord(fallback.chord, config::Os::kMac);
    if (number && key) keys.push_back({*number, *key});
  }
  return keys;
}

}  // namespace crescent
