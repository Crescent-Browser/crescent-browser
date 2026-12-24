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
//   [macos]                           # more triggers than one chord (ParseKeyTrigger)
//   "Mod+G A" = "space.previous"      # a sequence: Mod+G, then A (key_sequence.h)
//   "hold:Alt" = "sidebar.toggle"     # one modifier held alone (key_hold.h)
//   "mouse:4" = "tab.cycle_previous"  # the mouse's back button
//   "gesture:swipe3_left" = "space.previous"
//
// The file is keyed by trigger, most often a chord. A line binds one key: whatever that key did before, it now does this, and nothing else changes (the command
// keeps its other keys). The layers, lowest first: the shipped keys (less the groups omit_defaults names), the preset, [all], this system's section. Settings > Shortcuts writes
// this file (keybindings_edit.h). Choices it saved before it did so sit above all of these layers until they have moved into the file (the browser applies them;
// KeybindingsClashWarnings reports where they meet the file).
//
// Triggers. The browser acts on every kind (KeyTriggerActs); key_sequence.h and key_hold.h say when a sequence and a hold run. Sequences past the limit are
// ignored, and of two where one is the start of the other the longer is skipped. A sequence also takes its first chord: a line that binds that chord alone is
// skipped, and a default key there is off (a note, not a warning). A line that turns a key or a sequence off ("") clashes with nothing. A hold clashes with no
// chord that has its modifier.
// The chords are in KeybindingsResolved::keys; sequences, holds, mouse buttons and gestures are in ::triggers, so that code that only knows chords never binds
// one by mistake.
//
// Nothing here fails. A line that is wrong (an unknown command, a trigger this system cannot have, a chord the system keeps, the same key twice in one section,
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
// The lines read from one section; the rest are ignored with one warning. Every line counts, of whatever kind, so what a file does never depends on which kinds
// act.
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

struct KeybindingsResolved;
// Whether a key that something else asks for by default (a SuperBoost's command) may take `chord`: not one the system keeps, not one that copies, cuts, pastes,
// selects all or undoes, not a shipped key of any command in either preset, and not one a line of keybindings.toml says anything about, or whose command a line
// gives its own key. `resolved` is null where no file was read.
bool DefaultKeyIsFree(const KeyChord& chord, std::string_view command_id, const KeybindingsResolved* resolved, Os os);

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

// ---- Triggers ----

// What a line's left side names.
enum class KeyTriggerKind {
  kChord,     // "Mod+K"
  kSequence,  // "Mod+G A": two or three strokes, one space between them
  kHold,      // "hold:Alt": one modifier held alone
  kMouse,     // "mouse:4", "mouse:5": the side buttons
  kGesture,   // "gesture:swipe3_left": a three-finger swipe
};

inline constexpr size_t kMaxSequenceStrokes = 3;
// Sequences in use; the ones past it are ignored with one warning.
inline constexpr size_t kMaxKeySequences = 100;
// The entries (KeyTarget::kEntry) that the lines in use may name together, as the browser has this many numbers for them. Keys come first, then sequences, buttons
// and swipes, then held modifiers, each in the order of the lines. A line that names one more is ignored with a warning, and its trigger does what it did before.
inline constexpr size_t kMaxKeybindingEntries = 200;

// The names after "hold:", "mouse:" and "gesture:", as KeyTrigger::device holds them.
std::span<const std::string_view> HoldModifierNames();  // Alt, Ctrl, Shift, Cmd, Fn
std::span<const std::string_view> MouseButtonNames();   // 4, 5
std::span<const std::string_view> GestureNames();       // swipe3_left, swipe3_right, swipe3_up, swipe3_down

struct KeyTrigger {
  KeyTriggerKind kind = KeyTriggerKind::kChord;
  std::vector<KeyChord> strokes;  // kChord: one; kSequence: two or three; otherwise none
  std::string device;             // kHold, kMouse, kGesture: the name after the colon; otherwise empty
  auto operator<=>(const KeyTrigger&) const = default;
};

// The one switch for what the browser acts on: every kind, today. A kind that is off is read, checked and reported, and its lines take no key and change no key.
bool KeyTriggerActs(KeyTriggerKind kind);
// For tests of what a later version will do: turns a kind on or off and returns what it was.
bool SetKeyTriggerActsForTesting(KeyTriggerKind kind, bool acts);

struct ParsedTrigger {
  std::optional<KeyTrigger> trigger;
  std::string problem;  // when there is no trigger: why
};
// A line's left side, for one system. A chord reads as ParseKeyChord reads it, and a chord the system keeps is refused. A sequence's first stroke is such a
// chord; a later stroke may also be a key people type with. No stroke is Escape or a key the system keeps. Sequences, holds and gestures work on macOS only.
ParsedTrigger ParseKeyTrigger(std::string_view text, Os os);
// The trigger as it is written: "Mod+G A", "hold:Alt", "mouse:4".
std::string KeyTriggerText(const KeyTrigger& trigger, Os os);

enum class KeyTarget {
  kNone,     // the key does nothing
  kCommand,  // a command of the registry
  kAction,   // an action of the registry, which has no command number
  kEntry,    // an entry of commands.jsonc
  kMode,     // "mode:<id>": turns the mode on, and off again when it is on
};

enum class KeySource {
  kFile,
  kPreset,
  kOmitted,  // a shipped key that omit_defaults turned off
  kShipped,  // a shipped key that has to be held: its command's menu now shows another key
};

struct KeyBinding {
  KeyChord chord;  // empty for a sequence, hold, mouse button or gesture
  KeyTarget target = KeyTarget::kNone;
  std::string id;  // empty for kNone
  CommandPriority priority = CommandPriority::kBrowser;
  KeySource source = KeySource::kFile;
  size_t line = 0;      // kFile: where it is written
  std::string written;  // kFile: the chord or trigger as written
  KeyTrigger trigger;   // of a chord: kChord with that one stroke
  // In `keys` only, and only while sequences act: this chord is the first of one or more sequences (`triggers`), so alone it does nothing (kNone). `line` is
  // the first such sequence's, `taken_from` the command the chord ran until then (empty: none), and `taken_from_line` whether a line of the file said so.
  bool starts_sequence = false;
  std::string taken_from;
  bool taken_from_line = false;
  bool operator==(const KeyBinding&) const = default;
};

// A registry command whose key in menus and labels is not the shipped one: the file's first key for it, else the preset's, else the first shipped key nothing
// else took, else none.
struct ShownKey {
  std::string id;
  std::optional<KeyChord> chord;
  bool operator==(const ShownKey&) const = default;
};

// What a mouse button or a swipe does without a line ("Back"), or empty: a swipe up or down does nothing in the browser.
std::string_view TriggerDefault(const KeyTrigger& trigger);

// Something to know about a line that is no mistake, and is not counted as one.
struct KeyNote {
  size_t line = 0;
  std::string text;  // without the line number
  bool operator==(const KeyNote&) const = default;
};

struct KeybindingsResolved {
  std::vector<KeyBinding> keys;  // every key whose meaning differs from the shipped one or has to be held, one for each chord
  // The sequences, holds, mouse buttons and gestures of the file, without the skipped ones, in the order of their lines, one for each trigger. Whether the
  // browser acts on one: KeyTriggerActs. A sequence turned off ("") is left out; a hold, button or gesture turned off is here with kNone, since its default
  // will have to be stopped.
  std::vector<KeyBinding> triggers;
  // What the file, the preset or a group turned off made of a chord that a sequence then took (`keys` has it as starts_sequence): for a caller that finds none of
  // those sequences can run. A chord with nothing here has its shipped meaning.
  std::vector<KeyBinding> beneath;
  std::vector<ShownKey> shown;
  std::vector<std::string> warnings;  // "line 4: ..."
  // The first of them as one line on its own, where no section stands beside it: what is true of another system always starts with "on macOS: ".
  std::string first_warning;
  size_t more_warnings = 0;
  std::vector<KeyNote> notes;  // in the order of their lines
  const KeyBinding* Find(const KeyChord& chord) const;
  const KeyBinding* FindTrigger(const KeyTrigger& trigger) const;  // in `triggers`
  const ShownKey* Shown(std::string_view id) const;
  bool operator==(const KeybindingsResolved&) const = default;
};

// Whether two readings give the same keys, triggers, notes and warnings, wherever their lines stand: a comment above them moves them and changes nothing. (A warning
// names its line in its text, so one that moved is another one.)
bool SameButForLines(KeybindingsResolved a, KeybindingsResolved b);

// `text` is keybindings.toml as last read cleanly (empty: no file). `entry_ids` are the ids of commands.jsonc's entries a key runs. `inert_entry_ids` are the ids of
// entries that read cleanly and that no key runs (CommandKeyIds::waits: a provider): a line that names one is not an error and not "no such entry"; it is
// not a binding, so the key does nothing and keeps whatever it did before, and the line says so.
KeybindingsResolved ResolveKeybindings(std::string_view text, Os os, std::span<const std::string> entry_ids, std::span<const std::string> inert_entry_ids = {});

// The same, with no first chord taken by a sequence: each chord does what it would once the file's sequences were gone. Settings makes and checks its changes on
// this (keybindings_edit.h).
KeybindingsResolved ResolveKeybindingsBeneathSequences(std::string_view text, Os os, std::span<const std::string> entry_ids);

// ---- What became of each line (keybindings_lines.h) ----

enum class KeyRowUse {
  kUsed,        // what the key does here comes from this line. A sequence turned off that no other line names is used too, and changes nothing
  kNotActedOn,  // read, but of a kind this version does not run (KeyTriggerActs)
  kOverridden,  // this system's section says something else of the same trigger, on line `by`
  kSkipped,     // past the sequences' limit or the entries', or beaten by a sequence
};
// A good line of [all] or of this system's section.
struct KeybindingsRow {
  KeyBinding binding;
  KeyRowUse use = KeyRowUse::kUsed;
  size_t by = 0;
};
struct KeybindingsReading {
  KeybindingsResolved resolved;     // what ResolveKeybindings gives for the same text
  std::vector<KeybindingsRow> rows;  // [all]'s, then this system's section's, each in the order of its lines
  // Every warning, none left out, without the line number. One that is true of another system, whose section was checked, starts with "on macOS: ";
  // `resolved.warnings` is these, cut, and says that only of a line that is not under that system's header.
  std::vector<KeyNote> warnings;
  std::vector<size_t> past_keys;       // the lines of [all] and of this system's section past kMaxKeybindingLines
  std::vector<size_t> past_sequences;  // the lines of the sequences past kMaxKeySequences
  std::vector<size_t> other_lines;     // every key's line in the other systems' sections, good or not
  std::vector<KeyBinding> below;       // what omit_defaults and the preset make of the shipped keys, before the sections: one for each chord
  // The two settings at the top: where they are written (0: not there, or wrong), and how many keys they change on this system.
  size_t preset_line = 0;
  size_t preset_keys = 0;
  size_t omit_line = 0;
  size_t omit_keys = 0;
};
// ResolveKeybindings, with what became of each line. It is the same reading, so the two cannot differ.
KeybindingsReading ReadKeybindings(std::string_view text, Os os, std::span<const std::string> entry_ids, std::span<const std::string> inert_entry_ids = {});

// The chords, as written, of the lines of one section ("all", "macos", ...) that ResolveKeybindings takes as bindings.
// A line that is wrong in any way, that repeats a key an earlier line of the section has in another spelling, or that is past kMaxKeybindingLines is not among
// them, and neither is a line of a sequence or another trigger: Settings never changes or removes such a line (keybindings_edit.h). A line that binds alone a
// chord a sequence starts with is among them: it is what the chord does once the sequence goes.
std::set<std::string> AcceptedKeybindingLines(std::string_view text, std::string_view section, Os os, std::span<const std::string> entry_ids,
                                              std::span<const std::string> inert_entry_ids = {});

// ---- Settings > Shortcuts above the file ----

// One choice saved by Settings: the command and its key, none when it was cleared. Settings' choice replaces every key of that command.
struct SettingsKey {
  std::string id;
  std::optional<KeyChord> chord;
  bool operator==(const SettingsKey&) const = default;
};
// A key of the file that a choice in Settings beats: its line, and what is said of it.
struct KeybindingsClash {
  size_t line = 0;
  KeyChord chord;
  std::string text;  // without the line number
};
std::vector<KeybindingsClash> KeybindingsClashes(const KeybindingsResolved& resolved, std::span<const SettingsKey> settings, Os os);
// The same as warnings: "line 4: ...".
std::vector<std::string> KeybindingsClashWarnings(const KeybindingsResolved& resolved, std::span<const SettingsKey> settings, Os os);

}  // namespace crescent::config
