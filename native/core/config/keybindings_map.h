// Copyright 2026 Crescent Authors. MIT License.
// keybindings.toml (issue #282, PR 2): the person's own keyboard shortcuts. The portable half: reading a chord, the keys each system keeps for itself, the
// presets, the group switches, and what the file makes of the shipped keys on one system. The browser half (chromium/crescent/settings_shortcuts.*) turns the
// answer into accelerators and menu keys. The command line tool (#280) can reuse all of it.
//
//   preset = "arc"                    # or "chrome"
//   omit_defaults = ["splits"]        # groups of the command registry (command_registry.h, kCommandGroups)
//
//   [all]
//   "Mod+K" = "tab.new"                                          # one more key for the command; its shipped keys stay
//   "Mod+T" = ""                                                 # this key does nothing
//   "Mod+Alt+9" = { command = "page.find", priority = "website" }
//
//   [linux]                           # also [macos] and [windows]: this system's section wins over [all] for the same key
//   "Ctrl+Alt+Q" = "user.board"       # an entry of commands.jsonc
//
// The file is keyed by chord. A line binds one key: whatever that key did before, it now does this, and nothing else changes (the command keeps its other
// keys). The layers, lowest first: the shipped keys (less the groups omit_defaults names), the preset, [all], this system's section. Settings > Shortcuts writes
// this file (keybindings_edit.h). Choices it saved before it did so sit above all of these layers until they have moved into the file (the browser applies them;
// KeybindingsClashWarnings reports where they meet the file).
//
// Nothing here fails. A line that is wrong (an unknown command, a chord this system cannot have, a chord the system keeps, the same key twice in one section,
// a value of the wrong kind) is skipped on its own, with one warning that names its line, and every other line still applies. Text that is not TOML gives no
// bindings and no warnings: the loader keeps the last good text and reports the parse error (loader.h). The other systems' sections are checked by their own
// system's rules and never applied.
//
// C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/command_registry.h"
#include "native/core/config/loader.h"

namespace crescent::config {

inline constexpr char kKeybindingsFileName[] = "keybindings.toml";
// The lines read from one section; the rest are ignored with one warning.
inline constexpr size_t kMaxKeybindingLines = 1000;
// How many warnings are kept; the ones left out are counted (KeybindingsResolved::more_warnings).
inline constexpr size_t kMaxKeybindingsWarnings = 50;

// ---- Chords ----

// The modifiers of a chord. kKeyMeta is Cmd on macOS and Super elsewhere; `Mod` in a file is kKeyMeta on macOS and kKeyCtrl elsewhere.
inline constexpr uint8_t kKeyCtrl = 1;
inline constexpr uint8_t kKeyAlt = 2;
inline constexpr uint8_t kKeyShift = 4;
inline constexpr uint8_t kKeyMeta = 8;
inline constexpr uint8_t kKeyFn = 16;

struct KeyChord {
  uint8_t modifiers = 0;
  std::string key;  // one of KeyNames()
  auto operator<=>(const KeyChord&) const = default;
};

// Every key a chord can end in, as it is written: A to Z, 0 to 9, F1 to F24, then the named keys (Comma, BracketLeft, PageDown, Left, ...).
std::span<const std::string> KeyNames();

struct ParsedChord {
  std::optional<KeyChord> chord;
  std::string problem;  // when there is no chord: why, naming the chord as it was written
};
// A chord as written in a file ("Mod+Shift+T"), for one system. Modifiers are Mod, Cmd (macOS), Ctrl, Alt, Shift, Fn (macOS) and Super (Linux and Windows), in
// any order and any case. Refused: a name that is not a key, a modifier the system does not have, and a chord that would take a key people type or move the
// cursor with (it needs Mod, Cmd, Ctrl, Alt or Fn; function keys and Shift+Escape do not). On macOS also F21 to F24, which it has no key for, and Fn with a
// function or navigation key, where Fn is part of how the keyboard types the key.
ParsedChord ParseKeyChord(std::string_view text, Os os);
// The chord as the command registry writes it: "Mod+Alt+Shift+C", modifiers in the order Mod, Ctrl, Alt, Shift, Fn (Super in Mod's place off macOS).
std::string KeyChordText(const KeyChord& chord, Os os);
// What the system does with a chord it keeps for itself, or none.
std::optional<std::string_view> ReservedKeyUse(const KeyChord& chord, Os os);

// The command's shipped keys on one system, the one to show first.
std::vector<KeyChord> DefaultKeyChords(const CommandInfo& command, Os os);

// ---- The preset "chrome" ----

// Chromium's own key where Crescent's registry says otherwise: `id` takes `chord` back, or (empty) a key Crescent added goes. "arc" is the shipped keys.
// tests/command_registry_defaults_test.py holds each line against Chromium's own keys.
struct PresetKey {
  std::string_view chord;
  std::string_view id;
  bool macos;
  bool linux_keys;  // not `linux`: GNU compilers define that as a macro
  bool windows;
};
std::span<const PresetKey> ChromePresetKeys();

// ---- The resolved file ----

enum class KeyTarget {
  kNone,     // the key does nothing
  kCommand,  // a command of the registry
  kAction,   // an action of the registry, which has no command number
  kEntry,    // an entry of commands.jsonc
};

enum class KeySource {
  kFile,
  kPreset,
  kOmitted,  // a shipped key that omit_defaults turned off
  kShipped,  // a shipped key that has to be held: its command's menu now shows another key
};

struct KeyBinding {
  KeyChord chord;
  KeyTarget target = KeyTarget::kNone;
  std::string id;  // empty for kNone
  CommandPriority priority = CommandPriority::kBrowser;
  KeySource source = KeySource::kFile;
  size_t line = 0;      // kFile: where it is written
  std::string written;  // kFile: the chord as written
  bool operator==(const KeyBinding&) const = default;
};

// A registry command whose key in menus and labels is not the shipped one: the file's first key for it, else the preset's, else the first shipped key nothing
// else took, else none.
struct ShownKey {
  std::string id;
  std::optional<KeyChord> chord;
  bool operator==(const ShownKey&) const = default;
};

struct KeybindingsResolved {
  std::vector<KeyBinding> keys;  // every key whose meaning differs from the shipped one or has to be held, one for each chord
  std::vector<ShownKey> shown;
  std::vector<std::string> warnings;  // "line 4: ..."
  size_t more_warnings = 0;
  const KeyBinding* Find(const KeyChord& chord) const;
  const ShownKey* Shown(std::string_view id) const;
  bool operator==(const KeybindingsResolved&) const = default;
};

// `text` is keybindings.toml as last read cleanly (empty: no file). `entry_ids` are the ids of commands.jsonc's entries a key runs. `inert_entry_ids` are the ids of
// entries that read cleanly and that the browser does not run from a key (CommandKeyIds::waits; empty while every kind runs): a line that names one is not an error and not "no such entry"; it is
// not a binding, so the key does nothing and keeps whatever it did before, and the line says so.
KeybindingsResolved ResolveKeybindings(std::string_view text, Os os, std::span<const std::string> entry_ids, std::span<const std::string> inert_entry_ids = {});

// The chords, as written, of the lines of one section ("all", "macos", ...) that ResolveKeybindings takes as bindings.
// A line that is wrong in any way, that repeats a key an earlier line of the section has in another spelling, or that is past kMaxKeybindingLines, is not among
// them: Settings never changes or removes such a line (keybindings_edit.h).
std::set<std::string> AcceptedKeybindingLines(std::string_view text, std::string_view section, Os os, std::span<const std::string> entry_ids,
                                              std::span<const std::string> inert_entry_ids = {});

// ---- Settings > Shortcuts above the file ----

// One choice saved by Settings: the command and its key, none when it was cleared. Settings' choice replaces every key of that command.
struct SettingsKey {
  std::string id;
  std::optional<KeyChord> chord;
  bool operator==(const SettingsKey&) const = default;
};
// A warning for each line of the file that a choice in Settings keeps from doing anything.
std::vector<std::string> KeybindingsClashWarnings(const KeybindingsResolved& resolved, std::span<const SettingsKey> settings, Os os);

}  // namespace crescent::config
