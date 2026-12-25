// Copyright 2026 Crescent Authors. MIT License.
// Tests for keybindings.toml's portable half (keybindings_map.h): chords on each system, the keys a system keeps, sections, adding and turning off keys, the
// group switches, the presets, priorities, commands.jsonc entries, one warning for each bad line, and the clash with Settings > Shortcuts. Then the other
// triggers (sequences, holds, mouse buttons, swipes): how each is written and refused, the chords written before still reading as they did, the clash rules and
// notes, both while only chords act and as later versions will have it, and the examples of the files people copy.
//
//   keybindings_map_test <keybindings_conflicts.toml> <file with an example>...
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "native/core/config/key_sequence.h"
#include "native/core/config/keybindings_map.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

constexpr Os kAllOs[] = {Os::kMac, Os::kLinux, Os::kWindows};
constexpr KeyTriggerKind kAllKinds[] = {KeyTriggerKind::kChord, KeyTriggerKind::kSequence, KeyTriggerKind::kHold, KeyTriggerKind::kMouse, KeyTriggerKind::kGesture};

// Turns kinds of trigger on for one test, as later versions will have them, and puts the switch back.
class Acting {
 public:
  explicit Acting(std::initializer_list<KeyTriggerKind> kinds = {KeyTriggerKind::kSequence, KeyTriggerKind::kHold, KeyTriggerKind::kMouse, KeyTriggerKind::kGesture}) {
    for (KeyTriggerKind kind : kinds) was_.emplace_back(kind, SetKeyTriggerActsForTesting(kind, true));
  }
  ~Acting() {
    for (const auto& [kind, acts] : was_) SetKeyTriggerActsForTesting(kind, acts);
  }

 private:
  std::vector<std::pair<KeyTriggerKind, bool>> was_;
};

// Only chords act for one test, as the version before this one had it, and puts the switch back.
class ChordsOnly {
 public:
  ChordsOnly() {
    for (KeyTriggerKind kind : {KeyTriggerKind::kSequence, KeyTriggerKind::kHold, KeyTriggerKind::kMouse, KeyTriggerKind::kGesture}) {
      was_.emplace_back(kind, SetKeyTriggerActsForTesting(kind, false));
    }
  }
  ~ChordsOnly() {
    for (const auto& [kind, acts] : was_) SetKeyTriggerActsForTesting(kind, acts);
  }

 private:
  std::vector<std::pair<KeyTriggerKind, bool>> was_;
};

std::string Name(Os os) { return os == Os::kMac ? "macOS" : os == Os::kLinux ? "Linux" : "Windows"; }

const std::vector<std::string> kEntries = {"user.board", "crescent.docs"};

KeybindingsResolved Resolve(std::string_view text, Os os = Os::kMac) { return ResolveKeybindings(text, os, kEntries); }

KeyChord Chord(std::string_view text, Os os = Os::kMac) {
  ParsedChord parsed = ParseKeyChord(text, os);
  Check(parsed.chord.has_value(), "the test's own chord parses: " + std::string(text) + " " + parsed.problem);
  return parsed.chord.value_or(KeyChord{});
}

// What the file makes of a chord: "id", "" for nothing, or "-" for no change.
std::string At(const KeybindingsResolved& resolved, std::string_view chord, Os os = Os::kMac) {
  const KeyBinding* binding = resolved.Find(Chord(chord, os));
  return binding ? binding->id : "-";
}

// The key a command shows: a chord, "" for none, or "-" for the shipped one.
std::string Shown(const KeybindingsResolved& resolved, std::string_view id, Os os = Os::kMac) {
  const ShownKey* key = resolved.Shown(id);
  if (!key) return "-";
  return key->chord ? KeyChordText(*key->chord, os) : "";
}

bool Warned(const KeybindingsResolved& resolved, std::string_view line, std::string_view text) {
  return std::ranges::any_of(resolved.warnings, [&](const std::string& warning) {
    return warning.starts_with(std::string(line) + ":") && warning.find(text) != std::string::npos;
  });
}

std::string All(const KeybindingsResolved& resolved) {
  std::string out;
  for (const std::string& warning : resolved.warnings) out += "\n    " + warning;
  return out;
}

void Chords() {
  const KeyChord mac = Chord("Mod+Shift+T", Os::kMac);
  Check(mac.modifiers == (kKeyMeta | kKeyShift) && mac.key == "T", "Mod is Cmd on macOS");
  for (Os os : {Os::kLinux, Os::kWindows}) {
    const KeyChord chord = Chord("Mod+Shift+T", os);
    Check(chord.modifiers == (kKeyCtrl | kKeyShift) && chord.key == "T", "Mod is Ctrl on " + Name(os));
    Check(Chord("Ctrl+Shift+T", os) == chord, "Ctrl and Mod are one modifier on " + Name(os));
    for (const char* absent : {"Cmd+T", "Fn+F"}) Check(!ParseKeyChord(absent, os).chord, std::string(absent) + " cannot exist on " + Name(os));
    Check(KeyChordText(Chord("Super+Alt+K", os), os) == "Super+Alt+K", "Super is written Super on " + Name(os));
  }
  Check(Chord("Cmd+T") == Chord("Mod+T"), "Cmd and Mod are one modifier on macOS");
  Check(Chord("Ctrl+T") != Chord("Mod+T"), "Ctrl is its own modifier on macOS");
  Check(!ParseKeyChord("Super+K", Os::kMac).chord, "Super cannot exist on macOS");
  Check(Chord("shift+MOD+t") == mac, "any order and case");
  Check(KeyChordText(Chord("shift+alt+ctrl+cmd+bracketright"), Os::kMac) == "Mod+Ctrl+Alt+Shift+BracketRight", "modifiers are written in one order");
  Check(Chord("Mod+ArrowLeft") == Chord("Mod+Left"), "the arrows' W3C names");
  Check(Chord("Fn+F").modifiers == kKeyFn, "Fn+F");
  for (const char* good : {"F1", "F12", "F20", "Shift+F3", "Fn+K", "Mod+Fn+K", "Fn+Space", "Shift+Escape", "Alt+Left", "Alt+K", "Ctrl+Space", "Mod+Q", "Mod+M", "Mod+Enter"}) {
    Check(ParseKeyChord(good, Os::kMac).chord.has_value(), std::string(good) + " is a chord");
  }
  for (const char* bad : {"", "+", "Mod+", "+K", "F", "F0", "F25", "T", "Shift+T", "Tab", "Shift+Tab", "Space", "Enter", "Escape", "Backspace", "Delete",
                          "PageDown", "Mod+Nope", "Mod+Shift", "Fn+Delete", "Fn+PageUp", "Fn+Backspace", "Fn+Left", "Fn+F1", "Mod+Fn+F6", "Fn+F20", "F21", "F24", "Mod+F22", "Mod+Mod+K", "Cmd+Mod+K", "Mod+K "}) {
    const ParsedChord parsed = ParseKeyChord(bad, Os::kMac);
    Check(!parsed.chord && !parsed.problem.empty(), std::string("\"") + bad + "\" is refused with a reason");
  }
  Check(!ParseKeyChord(std::string(200, 'x'), Os::kMac).chord, "a very long chord is refused");
  Check(ParseKeyChord("Fn+F6", Os::kMac).problem.find("write it without Fn") != std::string::npos, "Fn with a function key says what to write");
  Check(ParseKeyChord("Mod+F21", Os::kMac).problem.find("F1 to F20") != std::string::npos, "and so does a function key macOS has no key for");
  for (Os os : {Os::kLinux, Os::kWindows}) Check(ParseKeyChord("F24", os).chord.has_value(), "F24 is a key on " + Name(os));
  Check(ParseKeyChord(std::string("Mod+\n"), Os::kMac).problem.find('\n') == std::string::npos, "a warning stays on one line");

  // Every listed key makes a chord, and reads back as it was written.
  std::set<std::string> names;
  for (const std::string& key : KeyNames()) {
    Check(names.insert(key).second, key + ": listed once");
    const std::string text = "Mod+Alt+Shift+" + key;
    for (Os os : kAllOs) {
      if (os == Os::kMac && (key == "F21" || key == "F22" || key == "F23" || key == "F24")) continue;
      const ParsedChord parsed = ParseKeyChord(text, os);
      Check(parsed.chord && KeyChordText(*parsed.chord, os) == text, text + " reads back on " + Name(os));
    }
  }
}

void ShippedKeys() {
  for (Os os : kAllOs) {
    for (const CommandInfo& command : Commands()) {
      const std::string_view keys = os == Os::kMac ? command.macos : os == Os::kLinux ? command.linux_keys : command.windows;
      for (std::string_view text : SplitChords(keys)) {
        const std::string name = std::string(command.id) + " " + std::string(text) + " on " + Name(os);
        const ParsedChord parsed = ParseKeyChord(text, os);
        Check(parsed.chord.has_value(), name + ": a shipped key can be written in the file: " + parsed.problem);
        if (!parsed.chord) continue;
        Check(KeyChordText(*parsed.chord, os) == text, name + ": and is written the same way");
        Check(!ReservedKeyUse(*parsed.chord, os), name + ": and is not one the system keeps");
      }
    }
  }
}

void ReservedKeys() {
  for (const char* chord : {"Mod+Tab", "Mod+Shift+Tab", "Mod+Backquote", "Mod+Shift+Backquote", "Mod+Space", "Mod+Alt+Space", "Mod+Ctrl+Space", "Mod+Alt+Escape",
                            "Mod+Alt+Shift+Escape", "Mod+Ctrl+Q", "Mod+Shift+Q", "Mod+Alt+Shift+Q", "Mod+H", "Mod+Alt+H", "Mod+Shift+3", "Mod+Shift+4",
                            "Mod+Shift+5", "Mod+Ctrl+Shift+3", "Mod+Ctrl+Shift+4", "Ctrl+Left", "Ctrl+Right", "Ctrl+Up", "Ctrl+Down"}) {
    Check(ReservedKeyUse(Chord(chord), Os::kMac).has_value(), std::string(chord) + " is macOS's");
  }
  // Settings cannot record these; the file may.
  for (const char* chord : {"Mod+Q", "Mod+M", "Mod+W", "Fn+F", "Alt+K", "Mod+Comma", "Ctrl+Tab", "Ctrl+Shift+Left", "Mod+Ctrl+Up", "Alt+Left"}) {
    Check(!ReservedKeyUse(Chord(chord), Os::kMac), std::string(chord) + " can be bound on macOS");
  }
  for (Os os : {Os::kLinux, Os::kWindows}) {
    for (const char* chord : {"Super+A", "Super+Alt+Left", "Mod+Super+K", "Alt+Tab", "Alt+Shift+Tab", "Ctrl+Alt+Delete"}) {
      Check(ReservedKeyUse(Chord(chord, os), os).has_value(), std::string(chord) + " is " + Name(os) + "'s");
    }
    for (const char* chord : {"Mod+H", "Mod+Q", "Mod+Tab", "Alt+F4", "Alt+K"}) {
      Check(!ReservedKeyUse(Chord(chord, os), os), std::string(chord) + " can be bound on " + Name(os));
    }
  }
  for (int n = 1; n <= 12; ++n) {
    const std::string chord = "Ctrl+Alt+F" + std::to_string(n);
    Check(ReservedKeyUse(Chord(chord, Os::kLinux), Os::kLinux).has_value(), chord + " switches consoles on Linux");
    Check(!ReservedKeyUse(Chord(chord, Os::kWindows), Os::kWindows), chord + " can be bound on Windows");
  }
  Check(!ReservedKeyUse(Chord("Ctrl+Alt+F13", Os::kLinux), Os::kLinux), "Ctrl+Alt+F13 is not a console");
  for (const char* chord : {"Ctrl+Left", "Ctrl+Up"}) Check(!ReservedKeyUse(Chord(chord, Os::kLinux), Os::kLinux), std::string(chord) + " can be bound on Linux");
  for (const char* chord : {"Alt+Escape", "Ctrl+Escape", "Ctrl+Shift+Escape"}) {
    Check(ReservedKeyUse(Chord(chord, Os::kWindows), Os::kWindows).has_value(), std::string(chord) + " is Windows's");
  }
  // Turning off a key the system keeps does nothing either, and says so.
  const KeybindingsResolved unbound = Resolve("[all]\n\"Mod+H\" = \"\"\n");
  Check(unbound.keys.empty() && Warned(unbound, "line 2", "hides the app"), "a kept key cannot be turned off");
}

void ModPanels() {
  const std::string text = "[all]\n\"Mod+Ctrl+Alt+9\" = \"mods.panel.alex.timer\"\n";
  const KeybindingsResolved unknown = Resolve(text);
  Check(unknown.warnings.empty() && At(unknown, "Mod+Ctrl+Alt+9") == "mods.panel.alex.timer" &&
            unknown.Find(Chord("Mod+Ctrl+Alt+9"))->target == KeyTarget::kEntry,
        "nothing known of mods: any mod's panel is taken" + All(unknown));
  const std::vector<std::string> none = {"mods.panel:known"};
  const KeybindingsResolved off = ResolveKeybindings(text, Os::kMac, none);
  Check(off.keys.empty() && Warned(off, "line 2", "the mod alex.timer is not on with a panel, so \"mods.panel.alex.timer\" is not used"), "a panel that is not on" + All(off));
  const std::vector<std::string> on = {"mods.panel:known", "mods.panel.alex.timer", "mods.panel.close"};
  Check(At(ResolveKeybindings(text, Os::kMac, on), "Mod+Ctrl+Alt+9") == "mods.panel.alex.timer", "one that is on");
  Check(At(ResolveKeybindings("[all]\n\"Mod+Ctrl+Alt+9\" = \"mods.panel.close\"\n", Os::kMac, on), "Mod+Ctrl+Alt+9") == "mods.panel.close", "close");
  const KeybindingsResolved shut = ResolveKeybindings("[all]\n\"Mod+Ctrl+Alt+9\" = \"mods.panel.toggle_last\"\n", Os::kMac, none);
  Check(shut.keys.empty() && Warned(shut, "line 2", "no mod's panel is on"), "toggle_last with none on" + All(shut));
  Check(Resolve("[all]\n\"Mod+Ctrl+Alt+9\" = \"mods.panel:known\"\n").keys.empty(), "the marker is no id");
  Check(Resolve("[all]\n\"Mod+Ctrl+Alt+9\" = \"mods.panel.timer\"\n").keys.empty(), "nor is half a mod id");
  // A mod's own page: by the same list, apart from the panel of the same mod.
  const std::string page = "[all]\n\"Mod+Ctrl+Alt+9\" = \"mods.page.alex.timer\"\n";
  Check(At(Resolve(page), "Mod+Ctrl+Alt+9") == "mods.page.alex.timer", "nothing known of mods: any mod's page is taken");
  Check(At(ResolveKeybindings(page, Os::kMac, std::vector<std::string>{"mods.panel:known", "mods.page.alex.timer"}), "Mod+Ctrl+Alt+9") == "mods.page.alex.timer", "a page that is on");
  const KeybindingsResolved no_page = ResolveKeybindings(page, Os::kMac, on);
  Check(no_page.keys.empty() && Warned(no_page, "line 2", "the mod alex.timer is not on with a page, so \"mods.page.alex.timer\" is not used"), "on with a panel only" + All(no_page));
  Check(Resolve("[all]\n\"Mod+Ctrl+Alt+9\" = \"mods.page.timer\"\n").keys.empty(), "a page of half a mod id");
}

void Adding() {
  const KeybindingsResolved empty = Resolve("");
  Check(empty == KeybindingsResolved(), "no file changes nothing");
  Check(Resolve("# comments only\n[all]\n[macos]\n") == empty, "empty sections change nothing");
  Check(Resolve("preset = \"arc\"\n") == empty, "arc is the shipped keys");
  Check(Resolve("omit_defaults = []\n") == empty, "nothing omitted");

  // The owner's own example: one more key for a new tab, and Mod+T does what it did.
  const KeybindingsResolved example = Resolve("[all]\n\"Mod+K\" = \"tab.new\"\n");
  Check(At(example, "Mod+K") == "tab.new" && At(example, "Mod+T") == "-" && Shown(example, "tab.new") == "Mod+K", "Mod+K opens a tab; Mod+T is left alone");

  const KeybindingsResolved added = Resolve("[all]\n\"Mod+K\" = \"command_bar.open\"\n");
  Check(added.warnings.empty(), "a good line has no warning" + All(added));
  Check(At(added, "Mod+K") == "command_bar.open", "the new key runs the command");
  const KeyBinding* k = added.Find(Chord("Mod+K"));
  Check(k && k->source == KeySource::kFile && k->target == KeyTarget::kCommand && k->line == 2 && k->written == "Mod+K", "and is the file's, on its line");
  Check(At(added, "Mod+T") == "command_bar.open", "the command keeps its shipped key");
  const KeyBinding* t = added.Find(Chord("Mod+T"));
  Check(t && t->source == KeySource::kShipped && t->target == KeyTarget::kCommand, "which is held as a shipped key");
  Check(Shown(added, "command_bar.open") == "Mod+K", "menus show the file's key");
  Check(added.keys.size() == 2 && added.shown.size() == 1, "and nothing else changes");

  // A command with several shipped keys keeps all of them.
  const KeybindingsResolved several = Resolve("[all]\n\"Mod+Alt+9\" = \"downloads.open\"\n");
  Check(At(several, "Mod+Shift+J") == "downloads.open" && At(several, "Mod+Alt+L") == "downloads.open", "every shipped key stays");

  const KeybindingsResolved two = Resolve("[all]\n\"Mod+Alt+9\" = \"command_bar.open\"\n\"Mod+K\" = \"command_bar.open\"\n");
  Check(Shown(two, "command_bar.open") == "Mod+Alt+9" && At(two, "Mod+K") == "command_bar.open" && At(two, "Mod+T") == "command_bar.open",
        "the first line written is the one shown");
  const KeybindingsResolved same = Resolve("[all]\n\"Mod+T\" = \"command_bar.open\"\n");
  Check(At(same, "Mod+T") == "command_bar.open" && same.warnings.empty() && Shown(same, "command_bar.open") == "Mod+T", "writing a shipped key is fine");
}

void Replacing() {
  const KeybindingsResolved off = Resolve("[all]\n\"Mod+T\" = \"\"\n");
  Check(At(off, "Mod+T") == "" && off.Find(Chord("Mod+T"))->target == KeyTarget::kNone, "an empty value turns the key off");
  Check(Shown(off, "command_bar.open") == "", "the command is left without a key");
  Check(off.keys.size() == 1, "and nothing else changes");

  const KeybindingsResolved moved = Resolve("[all]\n\"Mod+T\" = \"page.find\"\n");
  Check(At(moved, "Mod+T") == "page.find", "a bound key stops doing what it did");
  Check(Shown(moved, "command_bar.open") == "", "the old command has lost it");
  Check(Shown(moved, "page.find") == "Mod+T" && At(moved, "Mod+F") == "page.find", "the new command shows it and keeps its own");

  // Losing one of two keys leaves the other shown.
  const KeybindingsResolved one = Resolve("[all]\n\"Mod+Shift+J\" = \"\"\n");
  Check(Shown(one, "downloads.open") == "Mod+Alt+L" && At(one, "Mod+Alt+L") == "downloads.open", "the other key of the command is shown instead");

  // Turning off a key that nothing used is allowed, quietly.
  const KeybindingsResolved unused = Resolve("[all]\n\"Mod+Ctrl+Alt+9\" = \"\"\n");
  Check(unused.warnings.empty() && At(unused, "Mod+Ctrl+Alt+9") == "" && unused.shown.empty(), "turning off an unused key");
}

void Sections() {
  const std::string text =
      "[all]\n\"Mod+K\" = \"tab.new\"\n\"Mod+Alt+9\" = \"page.find\"\n"
      "[macos]\n\"Cmd+K\" = \"command_bar.open\"\n"
      "[linux]\n\"Ctrl+K\" = \"history.open\"\n"
      "[windows]\n\"Mod+K\" = \"\"\n\"Mod+Shift+8\" = \"tab.new\"\n";
  const KeybindingsResolved mac = Resolve(text, Os::kMac);
  const KeybindingsResolved linux_keys = Resolve(text, Os::kLinux);
  const KeybindingsResolved windows = Resolve(text, Os::kWindows);
  Check(mac.warnings.empty() && linux_keys.warnings.empty(), "sections read without warnings" + All(mac) + All(linux_keys));
  Check(At(mac, "Mod+K") == "command_bar.open", "[macos] wins over [all] for the same key");
  Check(At(linux_keys, "Mod+K", Os::kLinux) == "history.open", "[linux] wins over [all]");
  Check(At(windows, "Mod+K", Os::kWindows) == "", "[windows] can turn off what [all] bound");
  for (const auto& [resolved, os] : {std::pair{&mac, Os::kMac}, std::pair{&linux_keys, Os::kLinux}, std::pair{&windows, Os::kWindows}}) {
    Check(At(*resolved, "Mod+Alt+9", os) == "page.find", "[all]'s other keys apply on " + Name(os));
  }
  Check(At(mac, "Mod+Shift+8") == "-" && At(linux_keys, "Mod+Shift+8", Os::kLinux) == "-", "another system's keys are not applied");

  // A bad line of this system's section leaves [all]'s line in force.
  const KeybindingsResolved fallback = Resolve("[all]\n\"Mod+K\" = \"tab.new\"\n[macos]\n\"Mod+K\" = \"tab.nothing\"\n");
  Check(At(fallback, "Mod+K") == "tab.new" && Warned(fallback, "line 4", "unknown command"), "a bad line falls back to [all]");

  // A file written on macOS, copied to Linux: Mod becomes Ctrl, the [macos] section waits for its Mac and nothing complains.
  const std::string copied =
      "[all]\n\"Mod+K\" = \"tab.new\"\n\"Mod+Shift+E\" = \"user.board\"\n[macos]\n\"Fn+F\" = \"page.find\"\n\"Cmd+Ctrl+9\" = \"tab.new\"\n\"Cmd+Q\" = \"\"\n";
  for (Os os : kAllOs) {
    const KeybindingsResolved there = Resolve(copied, os);
    Check(there.warnings.empty(), "a file from macOS has no warnings on " + Name(os) + All(there));
    Check(At(there, "Mod+K", os) == "tab.new" && At(there, "Mod+Shift+E", os) == "user.board", "and its [all] keys work on " + Name(os));
  }
  Check(!Resolve(copied, Os::kLinux).Find(KeyChord{kKeyFn, "F"}), "its [macos] keys stay on macOS");

  // The other ways of writing the same thing in TOML.
  const KeybindingsResolved inline_table = Resolve("all = { \"Mod+K\" = \"tab.new\" }\n");
  Check(At(inline_table, "Mod+K") == "tab.new" && inline_table.Find(Chord("Mod+K"))->line == 1, "an inline section");
  const KeybindingsResolved sub = Resolve("[all]\n\"Mod+Alt+9\" = \"tab.new\"\n\n[all.\"Mod+K\"]\ncommand = \"page.find\"\npriority = \"website\"\n");
  Check(At(sub, "Mod+K") == "page.find" && sub.Find(Chord("Mod+K"))->line == 4 && sub.Find(Chord("Mod+K"))->priority == CommandPriority::kWebsite,
        "a binding written as its own table");
  const KeybindingsResolved lower = Resolve("# one\n# two\nall = { \"Mod+Alt+1\" = \"nope\" }\n");
  Check(Warned(lower, "line 3", "unknown command"), "an inline section further down" + All(lower));
  const KeybindingsResolved dotted = Resolve("\nall.\"Mod+K\" = \"nope\"\n");
  Check(Warned(dotted, "line 2", "unknown command"), "a dotted key's line" + All(dotted));
}

void Omitting() {
  const KeybindingsResolved omitted = Resolve("omit_defaults = [\"splits\"]\n");
  Check(omitted.warnings.empty(), "no warnings" + All(omitted));
  size_t split_keys = 0;
  for (const CommandInfo& command : Commands()) {
    if (command.group != "splits") continue;
    for (std::string_view text : SplitChords(command.macos)) {
      ++split_keys;
      const KeyBinding* binding = omitted.Find(Chord(text));
      Check(binding && binding->target == KeyTarget::kNone && binding->source == KeySource::kOmitted, std::string(text) + " is turned off");
    }
    if (!command.macos.empty() && !command.is_action) Check(Shown(omitted, command.id) == "", std::string(command.id) + " shows no key");
  }
  Check(split_keys > 0 && omitted.keys.size() == split_keys, "and only the group's keys");

  const KeybindingsResolved with_line = Resolve("omit_defaults = [\"command_bar\"]\n[all]\n\"Mod+T\" = \"command_bar.open\"\n");
  Check(At(with_line, "Mod+T") == "command_bar.open" && Shown(with_line, "command_bar.open") == "Mod+T", "a line brings back a key of an omitted group");
  const KeybindingsResolved other = Resolve("omit_defaults = [\"command_bar\"]\n[all]\n\"Mod+K\" = \"command_bar.open\"\n");
  Check(At(other, "Mod+K") == "command_bar.open" && At(other, "Mod+T") == "" && Shown(other, "command_bar.open") == "Mod+K",
        "the shipped key stays off beside a new one");
}

void Presets() {
  const KeybindingsResolved mac = Resolve("preset = \"chrome\"\n", Os::kMac);
  Check(mac.warnings.empty(), "no warnings" + All(mac));
  Check(At(mac, "Mod+D") == "bookmarks.add_tab" && Shown(mac, "bookmarks.add_tab") == "Mod+D", "chrome: Mod+D bookmarks the tab");
  Check(At(mac, "Mod+T") == "tab.new" && At(mac, "Mod+L") == "address_bar.focus" && At(mac, "Mod+S") == "page.save_as", "chrome: Mod+T, Mod+L, Mod+S");
  Check(At(mac, "Mod+Shift+S") == "" && At(mac, "Mod+Shift+C") == "devtools.inspect", "chrome: the keys Crescent added go");
  Check(Shown(mac, "devtools.inspect") == "-", "chrome: macOS goes on showing Cmd+Alt+C for Inspect Element");
  for (Os os : {Os::kLinux, Os::kWindows}) {
    Check(Shown(Resolve("preset = \"chrome\"\n", os), "devtools.inspect", os) == "Mod+Shift+C", "chrome: Inspect Element shows Ctrl+Shift+C on " + Name(os));
  }
  Check(At(mac, "Mod+Alt+Right") == "tab.next" && At(mac, "Mod+Alt+Left") == "tab.previous", "chrome: Mod+Alt+arrows switch tabs on macOS");
  Check(At(mac, "Mod+Alt+Down") == "window.focus_next_region", "chrome: and move between parts of the window");
  Check(At(mac, "Mod+Shift+D") == "bookmarks.add_all_tabs" && At(mac, "Mod+E") == "", "chrome: macOS only keys");
  for (Os os : {Os::kLinux, Os::kWindows}) {
    const KeybindingsResolved other = Resolve("preset = \"chrome\"\n", os);
    // Inspect Element's own key goes with Crescent's others, whichever it is there.
    const char* inspect = os == Os::kWindows ? "Mod+Shift+4" : "Mod+Alt+C";
    Check(At(other, "Mod+Alt+Right", os) == "-" && At(other, inspect, os) == "" && At(other, "Mod+D", os) == "bookmarks.add_tab",
          "chrome on " + Name(os));
  }
  for (const PresetKey& entry : ChromePresetKeys()) {
    for (Os os : kAllOs) {
      if (!(os == Os::kMac ? entry.macos : os == Os::kLinux ? entry.linux_keys : entry.windows)) continue;
      const std::string name = std::string(entry.chord) + " " + std::string(entry.id) + " on " + Name(os);
      const ParsedChord chord = ParseKeyChord(entry.chord, os);
      Check(chord.chord && !ReservedKeyUse(*chord.chord, os), name + ": the preset's chord can be bound");
      Check(entry.id.empty() || FindCommand(entry.id), name + ": and names a command");
    }
  }
  const KeybindingsResolved over = Resolve("preset = \"chrome\"\n[all]\n\"Mod+D\" = \"tab.toggle_pin\"\n");
  Check(At(over, "Mod+D") == "tab.toggle_pin", "the file is above the preset");
  const KeybindingsResolved omitted = Resolve("preset = \"chrome\"\nomit_defaults = [\"tabs\"]\n");
  Check(At(omitted, "Mod+T") == "" && At(omitted, "Mod+Alt+Right") == "", "a preset key of an omitted group stays off");
  const KeybindingsResolved wrong = Resolve("preset = \"other\"\n[all]\n\"Mod+K\" = \"tab.new\"\n");
  Check(Warned(wrong, "line 1", "\"arc\" or \"chrome\"") && At(wrong, "Mod+K") == "tab.new" && At(wrong, "Mod+D") == "-", "an unknown preset is skipped");
  Check(Warned(Resolve("preset = 1\n"), "line 1", "preset can't be"), "a preset that is not text");
}

void Priorities() {
  const CommandInfo* find = FindCommand("page.find");
  const CommandInfo* open = FindCommand("tab.new");
  const KeybindingsResolved resolved = Resolve(
      "[all]\n\"Mod+Alt+1\" = \"page.find\"\n\"Mod+Alt+2\" = { command = \"page.find\", priority = \"browser\" }\n"
      "\"Mod+Alt+3\" = { command = \"tab.new\", priority = \"website\" }\n\"Mod+Alt+4\" = { command = \"tab.new\", priority = \"both\" }\n"
      "\"Mod+Alt+5\" = { command = \"tab.new\" }\n\"Mod+Alt+6\" = \"user.board\"\n");
  Check(resolved.warnings.empty(), "no warnings" + All(resolved));
  auto priority = [&](const char* chord) { return resolved.Find(Chord(chord))->priority; };
  Check(find && open && find->priority != CommandPriority::kBrowser, "page.find's usual priority is not browser");
  Check(priority("Mod+Alt+1") == find->priority, "a plain line takes the command's priority");
  Check(priority("Mod+Alt+2") == CommandPriority::kBrowser, "browser");
  Check(priority("Mod+Alt+3") == CommandPriority::kWebsite, "website");
  Check(priority("Mod+Alt+4") == CommandPriority::kBoth, "both");
  Check(priority("Mod+Alt+5") == open->priority, "a table without a priority takes the command's");
  Check(priority("Mod+Alt+6") == CommandPriority::kBrowser, "an entry of commands.jsonc is the browser's");
}

void Targets() {
  const KeybindingsResolved resolved = Resolve(
      "[all]\n\"Mod+Alt+1\" = \"user.board\"\n\"Mod+Alt+2\" = \"crescent.docs\"\n\"Mod+Alt+3\" = \"split.add_left\"\n"
      "\"Mod+Alt+4\" = \"welcome.open\"\n\"Mod+Alt+5\" = \"guide.open\"\n\"Mod+Alt+6\" = \"split.add_right\"\n");
  Check(resolved.warnings.empty(), "no warnings" + All(resolved));
  auto target = [&](const char* chord) { return resolved.Find(Chord(chord))->target; };
  Check(target("Mod+Alt+1") == KeyTarget::kEntry && target("Mod+Alt+2") == KeyTarget::kEntry, "commands.jsonc entries");
  for (const char* chord : {"Mod+Alt+3", "Mod+Alt+4", "Mod+Alt+5"}) Check(target(chord) == KeyTarget::kAction, std::string(chord) + " is an action");
  Check(target("Mod+Alt+6") == KeyTarget::kCommand, "a command");
  const KeybindingsResolved modes = Resolve("[all]\n\"Mod+Alt+1\" = \"mode:focus\"\n\"Mod+Alt+2\" = \"mode:Focus\"\n\"Mod+Alt+3\" = \"mode:off\"\n\"Mod+Alt+4\" = \"mode.off\"\n");
  const auto* moded = modes.Find(Chord("Mod+Alt+1"));
  Check(moded && moded->target == KeyTarget::kMode && moded->id == "mode:focus" && moded->priority == CommandPriority::kBrowser, "a key for a mode, whether or not modes/ has it");
  Check(!modes.Find(Chord("Mod+Alt+2")) && !modes.Find(Chord("Mod+Alt+3")) && Warned(modes, "line 3", "is not a mode's name") && Warned(modes, "line 4", "is not a mode's name"),
        "a name no mode can have" + All(modes));
  Check(modes.Find(Chord("Mod+Alt+4")) && modes.Find(Chord("Mod+Alt+4"))->target == KeyTarget::kAction, "mode.off is an action of the registry");
  Check(!resolved.Shown("split.add_left") && !resolved.Shown("user.board"), "only commands have a key to show in menus");
  // Without the entry, the line is skipped.
  const KeybindingsResolved gone = ResolveKeybindings("[all]\n\"Mod+Alt+1\" = \"user.board\"\n", Os::kMac, {});
  Check(gone.keys.empty() && Warned(gone, "line 2", "commands.jsonc has no entry"), "an entry that is not there");
  // An entry that is there and that no key runs (a provider): the line is read, is not an error and not "no entry", and binds nothing, so the key
  // keeps what it did: Mod+D is still Pin / Unpin, and a key with no default stays free.
  const std::vector<std::string> waits = {"user.note"};
  const KeybindingsResolved waiting = ResolveKeybindings("[all]\n\"Mod+D\" = \"user.note\"\n\"Mod+Alt+2\" = \"user.board\"\n\"Mod+Alt+3\" = \"user.note\"\n", Os::kMac, kEntries, waits);
  Check(At(waiting, "Mod+D") == "-" && At(waiting, "Mod+Alt+3") == "-" && At(waiting, "Mod+Alt+2") == "user.board",
        "a key that names an entry that does not run changes nothing (the shipped key stays), and the entry that runs still binds" + All(waiting));
  Check(waiting.warnings.size() == 2 && Warned(waiting, "line 2", "\"user.note\" is a provider, which runs only after its alias in the command bar") && Warned(waiting, "line 4", "this line is not used") &&
            !Warned(waiting, "line 2", "has no entry"),
        "each such line says why it is not used, and is not 'no entry'" + All(waiting));
  const KeybindingsResolved unknown = ResolveKeybindings("[all]\n\"Mod+Alt+3\" = \"user.nope\"\n", Os::kMac, kEntries, waits);
  Check(unknown.keys.empty() && Warned(unknown, "line 2", "commands.jsonc has no entry"), "an id that is in neither list is still 'no entry'");
  Check(AcceptedKeybindingLines("[all]\n\"Mod+Alt+3\" = \"user.note\"\n\"Mod+Alt+2\" = \"user.board\"\n", "all", Os::kMac, kEntries, waits) == std::set<std::string>({"Mod+Alt+2"}),
        "Settings never edits a line that names an entry that does not run");
}

void BrokenFiles() {
  for (const char* text : {"[all]\n\"Mod+K\" = \n", "[all]\n\"Mod+K\" = \"tab.new\"\n\"Mod+K\" = \"tab.new\"\n", "][", "\"unclosed"}) {
    Check(Resolve(text) == KeybindingsResolved(), std::string("text that is not TOML gives nothing: ") + text);
  }
  const KeybindingsResolved mixed = Resolve("[all]\n\"Mod+Alt+1\" = \"nope.nope\"\n\"Mod+K\" = \"tab.new\"\n\"Mod+Alt+2\" = [1]\n");
  Check(At(mixed, "Mod+K") == "tab.new" && mixed.warnings.size() == 2, "a bad line leaves the others");
  Check(Warned(mixed, "line 2", "unknown command") && Warned(mixed, "line 4", "takes a command"), "each with its line" + All(mixed));
  // The same key twice in one section: the first line is used, and nothing else is lost.
  const KeybindingsResolved twice = Resolve("[all]\n\"Mod+Alt+1\" = \"page.find\"\n\"Mod+K\" = \"tab.new\"\n\"cmd+k\" = \"history.open\"\n");
  Check(At(twice, "Mod+K") == "tab.new" && At(twice, "Mod+Alt+1") == "page.find" && twice.warnings.size() == 1 && Warned(twice, "line 4", "on line 3"),
        "the first of two lines for one key wins" + All(twice));
  // A line that is skipped does not hold its key: the next good one is used, and says which line was passed over.
  const KeybindingsResolved second = Resolve("[all]\n\"Mod+K\" = \"nope.nope\"\n\"cmd+k\" = \"tab.new\"\n\"Mod+K \" = \"tab.new\"\n");
  Check(At(second, "Mod+K") == "tab.new" && second.warnings.size() == 3, "the first good line for a key is used" + All(second));
  Check(Warned(second, "line 3", "also written on line 2, which is skipped"), "and says so" + All(second));
  const KeybindingsResolved third = Resolve("[all]\n\"Mod+K\" = 1\n\"cmd+k\" = \"tab.new\"\n\"mod+k\" = \"page.find\"\n");
  Check(At(third, "Mod+K") == "tab.new" && Warned(third, "line 4", "on line 3"), "a later one names the line in use" + All(third));
  const KeybindingsResolved shapes = Resolve("all = 3\n[[macos]]\n\"Mod+K\" = \"tab.new\"\n");
  Check(shapes.keys.empty() && Warned(shapes, "line 1", "all is a section") && Warned(shapes, "line 2", "macos is a section"), "a section that is not a table" + All(shapes));
  Check(Warned(Resolve("omit_defaults = \"tabs\"\n"), "line 1", "is a list"), "omit_defaults that is not a list");
  const KeybindingsResolved numbers = Resolve("\n\nomit_defaults = [1]\n");
  Check(numbers.keys.empty() && Warned(numbers, "line 3", "is not a group"), "a group that is not text");

  std::string many = "[all]\n";
  for (size_t i = 0; i < kMaxKeybindingLines + 5; ++i) many += "\"x" + std::to_string(i) + "\" = \"\"\n";
  const KeybindingsResolved capped = Resolve(many);
  Check(capped.warnings.size() == kMaxKeybindingsWarnings, "warnings are capped");
  Check(capped.more_warnings == kMaxKeybindingLines + 1 - kMaxKeybindingsWarnings, "the rest are counted: " + std::to_string(capped.more_warnings));
  Check(Warned(capped, "line 2", "is not a key"), "the first ones are kept");
}

void Conflicts(const char* path) {
  std::ifstream stream(path, std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
  Check(!text.empty(), "the conflicts file is there");
  std::map<size_t, std::string> expected;
  size_t line = 1;
  for (size_t start = 0; start < text.size(); ++line) {
    size_t end = text.find('\n', start);
    if (end == std::string::npos) end = text.size();
    std::string row = text.substr(start, end - start);
    if (row.ends_with('\r')) row.pop_back();  // a Windows checkout has CRLF line ends
    constexpr std::string_view kMarker = "# catch: ";
    // The header explains the marker; it is not one.
    if (const size_t at = row.find(kMarker); at != std::string::npos && !row.starts_with("#")) expected[line] = row.substr(at + kMarker.size());
    start = end + 1;
  }
  Check(expected.size() > 40, "the conflicts file has its cases");
  for (Os os : kAllOs) {
    const KeybindingsResolved resolved = Resolve(text, os);
    Check(resolved.more_warnings == 0, "no case is cut off");
    for (const auto& [number, wanted] : expected) {
      Check(Warned(resolved, "line " + std::to_string(number), wanted), Name(os) + ": line " + std::to_string(number) + " is caught: " + wanted + All(resolved));
    }
    for (const std::string& warning : resolved.warnings) {
      const size_t number = std::stoul(warning.substr(5));
      Check(expected.contains(number), Name(os) + ": no warning for a good line: " + warning);
    }
    Check(resolved.warnings.size() == expected.size(), Name(os) + ": one warning for each case");
  }
}

// The examples people copy (the manual's, and the reference file's header): a line that binds a command is on a key no command ships with, on every system the
// line applies to. Turning a key off with "" is the point of such a line.
std::set<KeyTriggerKind> Examples(const char* path) {
  std::ifstream stream(path, std::ios::binary);
  std::string row;
  std::string section = "all";
  std::set<KeyTriggerKind> kinds;
  size_t found = 0;
  while (std::getline(stream, row)) {
    std::string_view line = row;
    if (line.starts_with("#   ")) line.remove_prefix(4);
    for (std::string_view name : {"all", "macos", "linux", "windows"}) {
      if (line.starts_with("[" + std::string(name) + "]")) section = name;
    }
    const size_t equals = line.find("\" = ");
    if (!line.starts_with("\"") || equals == std::string_view::npos || line.substr(equals + 4).starts_with("\"\"")) continue;
    const std::string_view chord = line.substr(1, equals - 1);
    ++found;
    for (Os os : kAllOs) {
      const std::string_view own = os == Os::kMac ? "macos" : os == Os::kLinux ? "linux" : "windows";
      if (section != "all" && section != own) continue;
      const ParsedTrigger trigger = ParseKeyTrigger(chord, os);
      Check(trigger.trigger.has_value(), std::string(path) + ": " + std::string(chord) + " can be bound on " + Name(os) + ": " + trigger.problem);
      if (!trigger.trigger) continue;
      kinds.insert(trigger.trigger->kind);
      // A sequence may start on a shipped key: that is what its note is about.
      if (trigger.trigger->kind != KeyTriggerKind::kChord) continue;
      const ParsedChord parsed = ParseKeyChord(chord, os);
      for (const CommandInfo& command : Commands()) {
        const std::string_view keys = os == Os::kMac ? command.macos : os == Os::kLinux ? command.linux_keys : command.windows;
        for (std::string_view text : SplitChords(keys)) {
          Check(ParseKeyChord(text, os).chord != parsed.chord,
                std::string(path) + ": " + std::string(chord) + " takes " + std::string(command.id) + "'s key on " + Name(os));
        }
      }
    }
  }
  Check(found > 0, std::string(path) + ": has an example");
  return kinds;
}

void Clashes() {
  const KeybindingsResolved resolved = Resolve(
      "preset = \"chrome\"\n[all]\n\"Mod+K\" = \"tab.new\"\n\"Mod+Alt+9\" = \"page.find\"\n\"Mod+Alt+8\" = \"user.board\"\n\"Mod+J\" = \"\"\n");
  auto clashes = [&](const std::vector<SettingsKey>& settings) { return KeybindingsClashWarnings(resolved, settings, Os::kMac); };
  Check(clashes({}).empty(), "no choices in Settings, no clash");
  Check(clashes({{"history.open", Chord("Mod+Alt+7")}}).empty(), "a choice elsewhere is no clash");
  Check(clashes({{"tab.new", Chord("Mod+K")}}).empty(), "the same key for the same command is no clash");
  std::vector<std::string> found = clashes({{"tab.new", Chord("Mod+Alt+7")}});
  Check(found.size() == 1 && found[0].starts_with("line 3: tab.new has its own key"), "a command with its own key in Settings");
  found = clashes({{"page.find", std::nullopt}});
  Check(found.size() == 1 && found[0].starts_with("line 4: page.find has its own empty key"), "a command cleared in Settings");
  found = clashes({{"history.open", Chord("Mod+J")}, {"downloads.open", Chord("Mod+Alt+8")}});
  Check(found.size() == 2 && found[0].starts_with("line 5: \"Mod+Alt+8\" is downloads.open") && found[1].starts_with("line 6: \"Mod+J\" is history.open"),
        "a key Settings gave to another command");
  Check(clashes({{"bookmarks.add_tab", Chord("Mod+Alt+7")}}).empty(), "the preset's keys are not the file's lines");
}

// What one line's left side reads as: its canonical text, or "!" and the problem.
std::string Read(std::string_view text, Os os = Os::kMac) {
  const ParsedTrigger parsed = ParseKeyTrigger(text, os);
  Check(parsed.trigger.has_value() == parsed.problem.empty(), "a trigger or a reason, never both: " + std::string(text));
  return parsed.trigger ? KeyTriggerText(*parsed.trigger, os) : "!" + parsed.problem;
}

void Reads(std::string_view text, const std::string& wanted, Os os = Os::kMac) {
  const std::string got = Read(text, os);
  Check(got == wanted, "\"" + std::string(text) + "\" on " + Name(os) + " reads as " + wanted + ", got " + got);
}

// Every chord form that could be written before there were other triggers reads as it did: the same chord, from both readers.
void OldChords() {
  struct Old {
    std::string_view written;
    Os os;
    uint8_t modifiers;
    std::string_view key;
  };
  constexpr Old kOld[] = {
      {"Mod+Shift+T", Os::kMac, kKeyMeta | kKeyShift, "T"},
      {"shift+MOD+t", Os::kMac, kKeyMeta | kKeyShift, "T"},
      {"Cmd+T", Os::kMac, kKeyMeta, "T"},
      {"Ctrl+T", Os::kMac, kKeyCtrl, "T"},
      {"Mod+T", Os::kLinux, kKeyCtrl, "T"},
      {"Super+Alt+K", Os::kLinux, kKeyMeta | kKeyAlt, "K"},
      {"Ctrl+Alt+K", Os::kWindows, kKeyCtrl | kKeyAlt, "K"},
      {"Mod+Alt+9", Os::kMac, kKeyMeta | kKeyAlt, "9"},
      {"Fn+F", Os::kMac, kKeyFn, "F"},
      {"Fn+Space", Os::kMac, kKeyFn, "Space"},
      {"F5", Os::kMac, 0, "F5"},
      {"f12", Os::kLinux, 0, "F12"},
      {"F24", Os::kWindows, 0, "F24"},
      {"Shift+F3", Os::kMac, kKeyShift, "F3"},
      {"Shift+Escape", Os::kMac, kKeyShift, "Escape"},
      {"Alt+Left", Os::kMac, kKeyAlt, "Left"},
      {"Mod+ArrowLeft", Os::kMac, kKeyMeta, "Left"},
      {"Ctrl+Tab", Os::kMac, kKeyCtrl, "Tab"},
      {"Ctrl+Space", Os::kMac, kKeyCtrl, "Space"},
      {"Mod+Comma", Os::kMac, kKeyMeta, "Comma"},
      {"Mod+BracketRight", Os::kMac, kKeyMeta, "BracketRight"},
      {"Mod+Enter", Os::kMac, kKeyMeta, "Enter"},
      {"Mod+Escape", Os::kLinux, kKeyCtrl, "Escape"},
  };
  for (const Old& old : kOld) {
    const KeyChord wanted{old.modifiers, std::string(old.key)};
    const std::string name = std::string(old.written) + " on " + Name(old.os);
    const ParsedChord chord = ParseKeyChord(old.written, old.os);
    Check(chord.chord == wanted, name + ": the same chord");
    const ParsedTrigger trigger = ParseKeyTrigger(old.written, old.os);
    // Ctrl+Escape and the like are kept by a system: the trigger reader says so, as the file's reader did.
    if (ReservedKeyUse(wanted, old.os)) continue;
    Check(trigger.trigger && trigger.trigger->kind == KeyTriggerKind::kChord && trigger.trigger->strokes == std::vector<KeyChord>{wanted} &&
              trigger.trigger->device.empty(),
          name + ": one chord as a trigger: " + trigger.problem);
  }
  // What was refused is refused in the same words, the texts with spaces beside a "+" included: they are no sequence.
  struct Refused {
    std::string_view written;
    std::string_view why;
  };
  constexpr Refused kRefused[] = {
      {"", "\"\" is not a key"},
      {"K", "\"K\" would take a key that pages use for typing or moving; add Mod, Ctrl or Alt"},
      {"Mod+", "\"Mod+\" is not a key: join names with one +, and write the + key as Equal"},
      {"Mod++", "\"Mod++\" is not a key: join names with one +, and write the + key as Equal"},
      {"Mod + K", "\"Mod + K\" is not a key: write it without spaces, such as Mod+Shift+T"},
      {"Mod +K", "\"Mod +K\" is not a key: write it without spaces, such as Mod+Shift+T"},
      {"Mod+ K", "\"Mod+ K\" is not a key: write it without spaces, such as Mod+Shift+T"},
      {"Mod+Shift+ T", "\"Mod+Shift+ T\" is not a key: write it without spaces, such as Mod+Shift+T"},
      {"Mod+K ", "\"Mod+K \" is not a key: write it without spaces, such as Mod+Shift+T"},
      {" Mod+K", "\" Mod+K\" is not a key: write it without spaces, such as Mod+Shift+T"},
      {"Hyper+K", "\"Hyper+K\" is not a key: \"Hyper\" is not Mod, Cmd, Ctrl, Alt, Shift, Fn or Super"},
      {"Option+K", "\"Option+K\" is not a key: write Alt"},
      {"Mod+[", "\"Mod+[\" is not a key: write BracketLeft"},
      {"Mod+Shift", "\"Mod+Shift\" needs a key after its modifiers"},
      {"Cmd+Tab", "\"Cmd+Tab\" switches apps on macOS, so Crescent can't use it"},
      {"cmd+space", "\"cmd+space\" opens Spotlight on macOS, so Crescent can't use it"},
  };
  for (const Refused& refused : kRefused) Reads(refused.written, "!" + std::string(refused.why));
  // A chord above the sections is told so, one the system keeps included.
  for (std::string_view chord : {"Mod+K", "Cmd+Tab", "cmd+space", "Mod+H", "Mod+Alt+9"}) {
    const KeybindingsResolved above = Resolve("\"" + std::string(chord) + "\" = \"tab.new\"\n");
    Check(above.warnings == std::vector<std::string>{"line 1: \"" + std::string(chord) + "\" is outside a section; put it under [all]"},
          std::string(chord) + " above the sections" + All(above));
  }
}

void Triggers() {
  // Sequences: two or three strokes; the first is a chord, later ones may be plain keys.
  Reads("Mod+G A", "Mod+G A");
  Reads("cmd+g shift+a", "Mod+G Shift+A");
  Reads("Mod+J Mod+J B", "Mod+J Mod+J B");
  Reads("F5 A", "F5 A");
  Reads("Shift+F1 Space", "Shift+F1 Space");
  for (const char* later : {"A", "9", "Space", "Enter", "Tab", "Backspace", "Delete", "Left", "PageDown", "Comma", "F2", "Alt+K", "Ctrl+Tab", "arrowup"}) {
    const std::string read = Read("Mod+G " + std::string(later));
    Check(!read.starts_with("!"), std::string(later) + " can be a later stroke: " + read);
  }
  const ParsedTrigger sequence = ParseKeyTrigger("Mod+G A B", Os::kMac);
  Check(sequence.trigger && sequence.trigger->kind == KeyTriggerKind::kSequence && sequence.trigger->device.empty() &&
            sequence.trigger->strokes == std::vector<KeyChord>({{kKeyMeta, "G"}, {0, "A"}, {0, "B"}}),
        "three strokes");
  Reads("Mod+G A B C", "!\"Mod+G A B C\" has 4 keys; a sequence is two or three");
  Reads("G A", "!\"G A\" is not a sequence: \"G\" would take a key that pages use for typing or moving; add Mod, Ctrl or Alt");
  Reads("Shift+G A", "!\"Shift+G A\" is not a sequence: \"Shift+G\" would take a key that pages use for typing or moving; add Mod, Ctrl or Alt");
  Reads("Mod+G Cmd+Nope", "!\"Mod+G Cmd+Nope\" is not a sequence: \"Cmd+Nope\" is not a key");
  for (const char* escaped : {"Mod+G Escape", "Mod+G Shift+Escape", "Shift+Escape A", "Mod+Escape A", "Escape A", "Mod+G A Mod+Escape"}) {
    Reads(escaped, "!\"" + std::string(escaped) + "\" is not a sequence: Escape ends a wait, so no stroke can be Escape");
  }
  Reads("Mod+G Cmd+Tab", "!\"Mod+G Cmd+Tab\" is not a sequence: \"Cmd+Tab\" switches apps on macOS, so Crescent can't use it");
  Reads("Mod+H A", "!\"Mod+H A\" is not a sequence: \"Mod+H\" hides the app on macOS, so Crescent can't use it");
  Reads("Mod+G A  B", "!\"Mod+G A  B\" is not a key");  // two spaces: not a sequence
  Reads("Mod+G A ", "!\"Mod+G A \" is not a key: write it without spaces, such as Mod+Shift+T");
  Reads(std::string(300, 'a') + " b", "!\"" + std::string(60, 'a') + "...\" is not a key");
  // The longest strokes there are still make a sequence.
  Reads("Mod+Ctrl+Alt+Shift+BracketRight Mod+Ctrl+Alt+Shift+BracketRight Mod+Ctrl+Alt+Shift+BracketRight",
        "Mod+Ctrl+Alt+Shift+BracketRight Mod+Ctrl+Alt+Shift+BracketRight Mod+Ctrl+Alt+Shift+BracketRight");
  for (Os os : {Os::kLinux, Os::kWindows}) {
    Reads("Mod+G A", "!\"Mod+G A\" cannot be used on " + Name(os) + ": sequences work on macOS only for now", os);
    // What is wrong with the text itself is said first.
    Reads("Cmd+G A", "!\"Cmd+G A\" cannot exist on " + Name(os) + ": there is no Cmd key (Mod is Ctrl there)", os);
  }

  // hold: one modifier alone.
  for (std::string_view modifier : HoldModifierNames()) {
    Reads("hold:" + std::string(modifier), "hold:" + std::string(modifier));
    for (Os os : {Os::kLinux, Os::kWindows}) {
      Reads("hold:" + std::string(modifier), "!\"hold:" + std::string(modifier) + "\" cannot be used on " + Name(os) + ": holding a key works on macOS only", os);
    }
  }
  Check(std::vector<std::string_view>(HoldModifierNames().begin(), HoldModifierNames().end()) == std::vector<std::string_view>({"Alt", "Ctrl", "Shift", "Cmd", "Fn"}),
        "the modifiers that can be held");
  Reads("HOLD:alt", "hold:Alt");
  const ParsedTrigger hold = ParseKeyTrigger("hold:ctrl", Os::kMac);
  Check(hold.trigger && hold.trigger->kind == KeyTriggerKind::kHold && hold.trigger->device == "Ctrl" && hold.trigger->strokes.empty(), "a hold trigger");
  for (const char* chord : {"hold:Alt+K", "hold:K", "hold:Alt+Shift", "hold:Mod+Alt", "hold:", "hold:F1", "hold:Alt K", "hold:Space"}) {
    Reads(chord, "!hold works with one modifier key for now");
    Reads(chord, "!hold works with one modifier key for now", Os::kLinux);
  }
  Reads("hold:Option", "!\"hold:Option\" is not a key: write hold:Alt");
  Reads("hold:Opt", "!\"hold:Opt\" is not a key: write hold:Alt");
  Reads("hold:Control", "!\"hold:Control\" is not a key: write hold:Ctrl");
  for (const char* other : {"Command", "Meta", "Super", "Win", "Mod"}) {
    Reads("hold:" + std::string(other), "!\"hold:" + std::string(other) + "\" is not a key: write hold:Cmd");
  }

  // The side buttons.
  for (Os os : kAllOs) {
    Reads("mouse:4", "mouse:4", os);
    Reads("Mouse:5", "mouse:5", os);
    for (const char* other : {"mouse:1", "mouse:3", "mouse:6", "mouse:", "mouse:44", "mouse: 4", "mouse:back"}) {
      Reads(other, "!\"" + std::string(other) + "\" is not a button Crescent can use: only mouse:4 (back) and mouse:5 (forward)", os);
    }
  }
  const ParsedTrigger mouse = ParseKeyTrigger("mouse:5", Os::kMac);
  Check(mouse.trigger && mouse.trigger->kind == KeyTriggerKind::kMouse && mouse.trigger->device == "5" && mouse.trigger->strokes.empty(), "a mouse trigger");
  Check(MouseButtonNames().size() == 2, "two buttons");

  // Three-finger swipes.
  Check(GestureNames().size() == 4, "four swipes");
  for (std::string_view gesture : GestureNames()) {
    const std::string written = "gesture:" + std::string(gesture);
    Reads(written, written);
    for (Os os : {Os::kLinux, Os::kWindows}) {
      Reads(written, "!\"" + written + "\" cannot be used on " + Name(os) + ": three-finger swipes work on macOS only", os);
    }
  }
  Reads("Gesture:Swipe3_Left", "gesture:swipe3_left");
  const ParsedTrigger swipe = ParseKeyTrigger("gesture:swipe3_up", Os::kMac);
  Check(swipe.trigger && swipe.trigger->kind == KeyTriggerKind::kGesture && swipe.trigger->device == "swipe3_up", "a gesture trigger");
  for (const char* other : {"gesture:pinch", "gesture:swipe2_left", "gesture:swipe3", "gesture:"}) {
    Reads(other, "!\"" + std::string(other) + "\" is not a gesture Crescent knows: use gesture:swipe3_left, swipe3_right, swipe3_up or swipe3_down");
  }
  // A prefix that is not one of these is read as a key.
  Reads("touch:4", "!\"touch:4\" is not a key");
}

const KeyBinding* Trigger(const KeybindingsResolved& resolved, std::string_view text) {
  const ParsedTrigger parsed = ParseKeyTrigger(text, Os::kMac);
  Check(parsed.trigger.has_value(), "the test's own trigger parses: " + std::string(text) + " " + parsed.problem);
  return parsed.trigger ? resolved.FindTrigger(*parsed.trigger) : nullptr;
}

// "line: trigger=id", one for each trigger in use.
std::string InUse(const KeybindingsResolved& resolved) {
  std::string out;
  for (const KeyBinding& binding : resolved.triggers) {
    out += (out.empty() ? "" : "; ") + std::to_string(binding.line) + ":" + KeyTriggerText(binding.trigger, Os::kMac) + "=" + binding.id;
  }
  return out;
}

std::vector<std::string> Notes(const KeybindingsResolved& resolved) {
  std::vector<std::string> out;
  for (const KeyNote& note : resolved.notes) out.push_back("line " + std::to_string(note.line) + ": " + note.text);
  return out;
}

using Lines = std::vector<std::string>;

std::string Joined(const Lines& lines) {
  std::string out;
  for (const std::string& line : lines) out += "\n    " + line;
  return out;
}

void Exactly(const KeybindingsResolved& resolved, const Lines& warnings, const Lines& notes, const std::string& what) {
  Check(resolved.warnings == warnings, what + ": warnings are" + Joined(resolved.warnings) + "\n  wanted" + Joined(warnings));
  Check(Notes(resolved) == notes, what + ": notes are" + Joined(Notes(resolved)) + "\n  wanted" + Joined(notes));
}

// The values a trigger takes, the sections, and where the result is kept.
void TriggerLines() {
  const Acting acting;
  const KeybindingsResolved resolved = Resolve(
      "[all]\n"
      "\"Mod+Alt+G A\" = \"space.previous\"\n"
      "\"Mod+Alt+G S\" = \"user.board\"\n"
      "\"Mod+Alt+G D\" = \"split.add_left\"\n"
      "\"mouse:4\" = { command = \"tab.cycle_previous\", priority = \"website\" }\n"
      "[macos]\n"
      "\"hold:Alt\" = \"sidebar.toggle\"\n"
      "\"gesture:swipe3_up\" = \"history.open\"\n"
      "\"mouse:5\" = \"\"\n");
  Check(resolved.warnings.empty(), "every value a chord takes" + All(resolved));
  Check(InUse(resolved) == "2:Mod+Alt+G A=space.previous; 3:Mod+Alt+G S=user.board; 4:Mod+Alt+G D=split.add_left; 5:mouse:4=tab.cycle_previous; "
                           "7:hold:Alt=sidebar.toggle; 8:gesture:swipe3_up=history.open; 9:mouse:5=",
        "in the order of the lines: " + InUse(resolved));
  const KeyBinding* command = Trigger(resolved, "Mod+Alt+G A");
  const KeyBinding* entry = Trigger(resolved, "Mod+Alt+G S");
  const KeyBinding* action = Trigger(resolved, "Mod+Alt+G D");
  const KeyBinding* back = Trigger(resolved, "mouse:4");
  const KeyBinding* off = Trigger(resolved, "mouse:5");
  Check(command && command->target == KeyTarget::kCommand && command->source == KeySource::kFile && command->written == "Mod+Alt+G A" && command->chord == KeyChord{} &&
            !command->starts_sequence,
        "a sequence's binding");
  Check(entry && entry->target == KeyTarget::kEntry && action && action->target == KeyTarget::kAction, "an entry and an action");
  Check(back && back->priority == CommandPriority::kWebsite, "a priority");
  Check(off && off->target == KeyTarget::kNone, "a button turned off is kept, so that its default is stopped");
  Check(!Trigger(resolved, "Mod+Alt+G F") && !Trigger(resolved, "gesture:swipe3_down"), "and no others");
  // Nothing but chords is in `keys`, so code that only knows chords cannot bind a sequence by its first stroke.
  Check(resolved.keys.size() == 1 && resolved.shown.empty(), "only the first chord of the sequences is in keys");
  const KeyBinding* prefix = resolved.Find(Chord("Mod+Alt+G"));
  Check(prefix && prefix->starts_sequence && prefix->target == KeyTarget::kNone && prefix->id.empty() && prefix->line == 2 && prefix->written == "Mod+Alt+G" &&
            prefix->source == KeySource::kFile && prefix->trigger.kind == KeyTriggerKind::kChord && prefix->trigger.strokes == std::vector<KeyChord>{prefix->chord},
        "which does nothing alone and says why");
  const KeybindingsResolved chord = Resolve("[all]\n\"Mod+K\" = \"tab.new\"\n");
  Check(chord.triggers.empty() && chord.keys.size() == 1 && !chord.keys[0].starts_sequence && chord.keys[0].trigger.kind == KeyTriggerKind::kChord &&
            chord.keys[0].trigger.strokes == std::vector<KeyChord>{Chord("Mod+K")},
        "a chord's binding carries its trigger too");
  for (const KeyBinding& binding : Resolve("preset = \"chrome\"\nomit_defaults = [\"splits\"]\n[all]\n\"Mod+Alt+9\" = \"downloads.open\"\n").keys) {
    Check(binding.trigger.kind == KeyTriggerKind::kChord && binding.trigger.strokes == std::vector<KeyChord>{binding.chord},
          "so does a preset's, an omitted and a held key: " + binding.id);
  }

  // This system's section wins for the same trigger, however it is spelled, and "" turns a sequence of [all] off.
  const KeybindingsResolved sections = Resolve(
      "[all]\n\"Mod+Alt+G A\" = \"space.previous\"\n\"Mod+Alt+G B\" = \"space.next\"\n\"mouse:4\" = \"page.back\"\n"
      "[macos]\n\"cmd+alt+g a\" = \"history.open\"\n\"Mod+Alt+G B\" = \"\"\n\"MOUSE:4\" = \"page.find\"\n");
  Check(sections.warnings.empty() && InUse(sections) == "6:Mod+Alt+G A=history.open; 8:mouse:4=page.find", "[macos] wins: " + InUse(sections) + All(sections));
  const KeybindingsResolved all_off = Resolve("[all]\n\"Mod+Alt+G A\" = \"space.previous\"\n[macos]\n\"Mod+Alt+G A\" = \"\"\n");
  Check(all_off == KeybindingsResolved(), "with every sequence of a chord turned off, the chord is as it was");
  Check(Resolve("[all]\n\"Mod+G A\" = \"\"\n") == KeybindingsResolved(), "a sequence turned off takes nothing");

  // The order is the order of the lines, also where this system's section is written first.
  const KeybindingsResolved first = Resolve(
      "[macos]\n\"Mod+Alt+G B\" = \"space.next\"\n\"Mod+Alt+G\" = \"page.find\"\n[all]\n\"Mod+Alt+G A\" = \"space.previous\"\n\"mouse:4\" = \"page.back\"\n");
  Check(InUse(first) == "2:Mod+Alt+G B=space.next; 5:Mod+Alt+G A=space.previous; 6:mouse:4=page.back", "in the order of the lines: " + InUse(first));
  Check(first.Find(Chord("Mod+Alt+G"))->line == 2 && first.warnings == Lines{"line 3: Mod+Alt+G starts the sequence on line 2, so it cannot run page.find alone"},
        "the sequence named is the first one written" + All(first));

  // Trigger lines on other systems: what cannot be delivered says so, and the rest works.
  const std::string copied = "[all]\n\"Mod+G A\" = \"space.next\"\n\"mouse:4\" = \"page.find\"\n\"hold:Alt\" = \"sidebar.toggle\"\n[macos]\n\"gesture:swipe3_left\" = \"space.next\"\n";
  const KeybindingsResolved there = Resolve(copied, Os::kLinux);
  Check(there.warnings.size() == 2 && Warned(there, "line 2", "sequences work on macOS only") && Warned(there, "line 4", "holding a key works on macOS only") &&
            there.triggers.size() == 1 && there.triggers[0].trigger.kind == KeyTriggerKind::kMouse && there.keys.empty(),
        "on Linux: no sequence takes a key, the button works, and [macos] waits for its Mac" + All(there));
  const KeybindingsResolved windows_section = Resolve("[windows]\n\"Mod+G A\" = \"space.next\"\n");
  Check(windows_section.warnings.size() == 1 && Warned(windows_section, "line 2", "cannot be used on Windows"), "another system's section is checked by its rules");

  const std::vector<std::string> waits = {"user.note"};
  const KeybindingsResolved waiting = ResolveKeybindings("[all]\n\"Mod+G A\" = \"user.note\"\n", Os::kMac, kEntries, waits);
  Check(waiting.keys.empty() && waiting.triggers.empty() && Warned(waiting, "line 2", "is a provider"), "a sequence for a provider takes no key");
  Check(Resolve("[all]\n\"Mod+G A\" = \"nope.nope\"\n").keys.empty(), "nor does a sequence with a mistake");
  const KeybindingsResolved outside = Resolve("\"Mod+G A\" = \"space.next\"\n\"mouse:4\" = \"page.find\"\n");
  Check(Warned(outside, "line 1", "is outside a section") && Warned(outside, "line 2", "is outside a section"), "a trigger above the sections" + All(outside));
}

// Every row of the clash rules, in their words, as they are once every kind acts.
void ClashRules() {
  const Acting acting;
  // The same trigger twice in a section: the first counts.
  Exactly(Resolve("[all]\n\"Mod+Alt+G A\" = \"space.next\"\n\"cmd+alt+g a\" = \"space.previous\"\n\"mouse:4\" = \"page.find\"\n\"Mouse:4\" = \"history.open\"\n"),
          {"line 3: \"cmd+alt+g a\" is the same key as \"Mod+Alt+G A\" on line 2", "line 5: \"Mouse:4\" is the same key as \"mouse:4\" on line 4"},
          {"line 4: replaces Back on that button"}, "twice");
  Exactly(Resolve("[all]\n\"mouse:4\" = 1\n\"Mouse:4\" = \"history.open\"\n"),
          {"line 2: \"mouse:4\" takes a command's name in quotes, \"\" to turn the key off, or { command = ..., priority = ... }",
           "line 3: \"Mouse:4\" is also written on line 2, which is skipped; this line is used"},
          {"line 3: replaces Back on that button"}, "a bad first line");

  // A chord bound alone that also starts a sequence: the lone line is skipped.
  const KeybindingsResolved lone = Resolve("[all]\n\n\n\"Mod+G A\" = \"space.previous\"\n\n\n\"Mod+G\" = \"tab.search\"\n");
  // The key did what the line made it do, not what it ships with: the warning says it, and no note names another command.
  Exactly(lone, {"line 7: Mod+G starts the sequence on line 4, so it cannot run tab.search alone"}, {}, "lone");
  Check(lone.Find(Chord("Mod+G"))->taken_from == "tab.search" && lone.Find(Chord("Mod+G"))->taken_from_line, "what the key did until now");
  Check(At(lone, "Mod+G") == "" && lone.Find(Chord("Mod+G"))->starts_sequence && InUse(lone) == "4:Mod+G A=space.previous" &&
            !lone.Shown("tab.search"),
        "the lone line binds nothing");
  // Across sections, and before the sequence in the file. The line named is the first sequence that starts so.
  Exactly(Resolve("[macos]\n\"Mod+Alt+G\" = \"user.board\"\n[all]\n\"cmd+alt+g B\" = \"space.next\"\n\"Mod+Alt+G A\" = \"space.previous\"\n"),
          {"line 2: Mod+Alt+G starts the sequence on line 4, so it cannot run user.board alone"}, {}, "lone, across sections");
  // A preset's key there is off too, and so is a lone line's: neither shows in a menu.
  const KeybindingsResolved preset = Resolve("preset = \"chrome\"\n[all]\n\"Mod+D A\" = \"space.next\"\n");
  Exactly(preset, {}, {"line 3: Mod+D no longer runs Bookmark This Tab; it starts a sequence"}, "a preset's key");
  // The preset's command has no shipped key to show instead; the command whose key the preset took shows none as before.
  Check(At(preset, "Mod+D") == "" && Shown(preset, "bookmarks.add_tab") == "-" && Shown(preset, "tab.toggle_pin") == "", "the preset's command loses it");
  // A "" line turns the key off itself: no clash, and nothing to note.
  const KeybindingsResolved own = Resolve("[all]\n\"Mod+G\" = \"\"\n\"Mod+G A\" = \"space.next\"\n");
  Exactly(own, {}, {}, "turned off by the file");
  Check(own.Find(Chord("Mod+G"))->starts_sequence, "and it still starts the sequence");
  Exactly(Resolve("preset = \"chrome\"\nomit_defaults = [\"page\"]\n[all]\n\"Mod+G A\" = \"space.next\"\n"), {}, {}, "a group turned off has no key there to note");
  // A preset that turns a key off leaves nothing to note either.
  Exactly(Resolve("preset = \"chrome\"\n[all]\n\"Mod+Shift+S A\" = \"space.next\"\n"), {}, {}, "a key the preset turned off");

  // A default key that now starts a sequence: off, with a note. Its menu loses it; a command with another key shows that one.
  const KeybindingsResolved displaced = Resolve("[all]\n\"Mod+G A\" = \"space.previous\"\n\"Mod+G B\" = \"space.next\"\n\"Mod+Shift+J X\" = \"space.next\"\n");
  Exactly(displaced, {}, {"line 2: Mod+G no longer runs Find Next; it starts a sequence", "line 4: Mod+Shift+J no longer runs Downloads; it starts a sequence"},
          "displaced, one note for each chord");
  Check(At(displaced, "Mod+G") == "" && Shown(displaced, "page.find_next") == "", "Find Next shows no key");
  Check(Shown(displaced, "downloads.open") == "Mod+Alt+L" && At(displaced, "Mod+Alt+L") == "downloads.open", "Downloads shows its other key");
  const KeybindingsResolved free = Resolve("[all]\n\"Mod+Alt+G A\" = \"space.next\"\n");
  Exactly(free, {}, {}, "a free key");
  Check(free.Find(Chord("Mod+Alt+G"))->starts_sequence, "still does nothing alone");
  // A file line may give the command the key back by another route.
  const KeybindingsResolved moved = Resolve("[all]\n\"Mod+G A\" = \"space.next\"\n\"Mod+Alt+9\" = \"page.find_next\"\n");
  Check(Shown(moved, "page.find_next") == "Mod+Alt+9", "the file's key is shown");

  // One sequence is the start of another: the longer one is skipped, in either order.
  const KeybindingsResolved longer = Resolve("[all]\n\"Mod+Alt+G A B\" = \"tab.new\"\n\n\"Mod+Alt+G A\" = \"space.next\"\n\"Mod+Alt+G C D\" = \"page.find\"\n");
  Exactly(longer, {"line 2: Mod+Alt+G A B starts with the whole sequence on line 4, so it cannot run tab.new"}, {}, "longer");
  Check(InUse(longer) == "4:Mod+Alt+G A=space.next; 5:Mod+Alt+G C D=page.find", InUse(longer));
  Exactly(Resolve("[all]\n\"Mod+Alt+G A\" = \"space.next\"\n[macos]\n\"Mod+Alt+G A B\" = \"tab.new\"\n"),
          {"line 4: Mod+Alt+G A B starts with the whole sequence on line 2, so it cannot run tab.new"}, {}, "longer, across sections");
  const KeybindingsResolved unblocked = Resolve("[all]\n\"Mod+Alt+G A\" = \"\"\n\"Mod+Alt+G A B\" = \"tab.new\"\n");
  Check(unblocked.warnings.empty() && InUse(unblocked) == "3:Mod+Alt+G A B=tab.new", "a sequence turned off is the start of nothing");
  const KeybindingsResolved turned_off = Resolve("[all]\n\"Mod+Alt+G A\" = \"space.next\"\n\"Mod+Alt+G A B\" = \"\"\n");
  Check(turned_off.warnings.empty() && InUse(turned_off) == "2:Mod+Alt+G A=space.next", "turning off the longer one is no mistake");
  // Only a whole start counts.
  Check(Resolve("[all]\n\"Mod+Alt+G A\" = \"space.next\"\n\"Mod+Alt+G B C\" = \"tab.new\"\n\"Mod+Alt+J A B\" = \"tab.new\"\n").warnings.empty(), "not a start");

  // hold: with a chord; a button or gesture that is not one; a trigger this system cannot deliver.
  Exactly(Resolve("[all]\n\"hold:Alt+K\" = \"tab.new\"\n\"mouse:3\" = \"tab.new\"\n\"gesture:pinch\" = \"tab.new\"\n"),
          {"line 2: hold works with one modifier key for now",
           "line 3: \"mouse:3\" is not a button Crescent can use: only mouse:4 (back) and mouse:5 (forward)",
           "line 4: \"gesture:pinch\" is not a gesture Crescent knows: use gesture:swipe3_left, swipe3_right, swipe3_up or swipe3_down"},
          {}, "refused");
  Exactly(Resolve("[all]\n\"hold:Alt\" = \"tab.new\"\n", Os::kWindows), {"line 2: \"hold:Alt\" cannot be used on Windows: holding a key works on macOS only"}, {},
          "cannot be delivered");

  // mouse:4, mouse:5 and a swipe: a note. A swipe up or down has nothing to replace.
  Exactly(Resolve("[macos]\n\"gesture:swipe3_right\" = \"tab.new\"\n\"mouse:5\" = \"tab.new\"\n\"gesture:swipe3_left\" = \"\"\n\"mouse:4\" = \"page.back\"\n"
                  "\"gesture:swipe3_up\" = \"tab.new\"\n\"gesture:swipe3_down\" = \"tab.new\"\n\"hold:Alt\" = \"tab.new\"\n"),
          {},
          {"line 2: replaces Forward on that swipe", "line 3: replaces Forward on that button", "line 4: turns off Back on that swipe",
           "line 5: replaces Back on that button"},
          "devices");
  // Only the line in use is noted, and only this system's.
  Exactly(Resolve("[all]\n\"mouse:4\" = \"tab.new\"\n[macos]\n\"mouse:4\" = \"page.find\"\n[linux]\n\"mouse:5\" = \"page.find\"\n"), {},
          {"line 4: replaces Back on that button"}, "the line in use");
  // Notes come in the order of their lines, whatever made them.
  Exactly(Resolve("[all]\n\"mouse:4\" = \"tab.new\"\n\"Mod+G A\" = \"space.next\"\n\"mouse:5\" = \"tab.new\"\n"), {},
          {"line 2: replaces Back on that button", "line 3: Mod+G no longer runs Find Next; it starts a sequence", "line 4: replaces Forward on that button"}, "ordered");
}

void SequenceLimit() {
  const Acting acting;
  // Keys of three strokes: enough different sequences on a few first chords.
  auto line = [](size_t i) {
    return "\"Mod+Alt+" + std::string(1, static_cast<char>('A' + i / 26)) + " " + std::string(1, static_cast<char>('A' + i % 26)) + "\" = \"tab.new\"\n";
  };
  std::string text = "[all]\n";
  for (size_t i = 0; i < kMaxKeySequences; ++i) text += line(i);
  const KeybindingsResolved full = Resolve(text);
  Check(full.warnings.empty() && full.triggers.size() == 100, "100 sequences" + All(full));
  const KeybindingsResolved over = Resolve(text + line(kMaxKeySequences) + line(130) + "\"mouse:4\" = \"tab.new\"\n\"Mod+Alt+9\" = \"tab.new\"\n");
  Check(over.triggers.size() == 101 && over.warnings == Lines{"line 102: there are more than 100 sequences; this one and the ones after it are ignored"},
        "one warning, and other triggers are not sequences" + All(over));
  Check(!over.Find(Chord("Mod+Alt+F")), "an ignored sequence takes no key");
  // A sequence turned off does not use up the number.
  const KeybindingsResolved off = Resolve("[all]\n\"Mod+Alt+Z Z\" = \"\"\n" + text.substr(6));
  Check(off.warnings.empty() && off.triggers.size() == 100, "turned off is not in use" + All(off));
}

// The browser has a number for 200 entries. Keys come first, then sequences, buttons and swipes, then held modifiers.
void EntryLimit() {
  const Acting acting;
  std::vector<std::string> ids = {"user.hold", "user.back", "user.swipe", "user.more"};
  for (int i = 0; i < 260; ++i) ids.push_back("user.e" + std::to_string(i));
  // Chords of the file, none of them kept by the system.
  std::vector<std::string> chords;
  for (std::string_view modifiers : {"Mod+Alt+", "Mod+Ctrl+", "Mod+Ctrl+Alt+", "Mod+Alt+Shift+", "Mod+Ctrl+Shift+", "Ctrl+Alt+", "Ctrl+Alt+Shift+"}) {
    for (char key = 'A'; key <= 'Z'; ++key) {
      const std::string chord = std::string(modifiers) + key;
      if (key != 'Z' && ParseKeyTrigger(chord, Os::kMac).trigger) chords.push_back(chord);
    }
  }
  auto quoted = [](const std::string& left, const std::string& right) { return "\"" + left + "\" = \"" + right + "\"\n"; };
  auto keys = [&](size_t count) {
    std::string text;
    for (size_t i = 0; i < count && i < 150; ++i) text += quoted(chords[i], "user.e" + std::to_string(i));
    // The rest as sequences.
    for (size_t i = 150; i < count; ++i) text += quoted("Mod+Alt+Z " + std::string(1, static_cast<char>('A' + (i - 150) % 26)) + " " + static_cast<char>('A' + (i - 150) / 26), "user.e" + std::to_string(i));
    return text;
  };
  auto resolve = [&ids](const std::string& text) { return ResolveKeybindings(text, Os::kMac, ids); };
  auto too_many = [](size_t line, const std::string& what) {
    return "line " + std::to_string(line) + ": \"" + what + "\" is ignored: the file already has keys for 200 entries, and there can be no more";
  };
  Check(chords.size() >= 150, "enough chords");

  const std::string hold = "[macos]\n" + quoted("hold:Alt", "user.hold");
  const KeybindingsResolved full = resolve(hold + keys(199));
  Check(full.warnings.empty() && Trigger(full, "hold:Alt"), "200 entries" + All(full));
  const KeybindingsResolved over = resolve(hold + keys(199) + quoted("mouse:4", "user.back"));
  Check(over.warnings == Lines{too_many(2, "hold:Alt")}, "the held modifier has none left, and says so" + All(over));
  Check(Trigger(over, "mouse:4") && !Trigger(over, "hold:Alt"), "the side button, lines after it, has its own");
  // Of buttons, swipes and sequences the later line; a key, wherever it stands, before them.
  const KeybindingsResolved later = resolve("[macos]\n" + quoted("mouse:4", "user.back") + keys(199) + quoted("gesture:swipe3_left", "user.swipe"));
  Check(later.warnings == Lines{too_many(202, "gesture:swipe3_left")} && !Trigger(later, "gesture:swipe3_left"), "a swipe past them says so" + All(later));
  Check(later.notes.size() == 1, "and does not say that it replaces Forward or Back");
  const KeybindingsResolved key_last = resolve("[macos]\n" + quoted("mouse:4", "user.back") + keys(199) + quoted(chords[150], "user.more"));
  Check(key_last.Find(Chord(chords[150])) && key_last.warnings.size() == 1 && Trigger(key_last, "mouse:4"), "a key at the end of the file has its own" + All(key_last));
  // One entry has one number, whatever runs it, and what is no entry needs none.
  const KeybindingsResolved again = resolve(hold + keys(199) + quoted("mouse:4", "user.hold") + quoted("mouse:5", "tab.new") + quoted("gesture:swipe3_up", "user.e7"));
  Check(again.warnings.empty() && Trigger(again, "hold:Alt") && Trigger(again, "mouse:4") && Trigger(again, "mouse:5") && Trigger(again, "gesture:swipe3_up"),
        "the same entries again, and a command" + All(again));

  // A key past them does what it did, and a sequence past them takes no key.
  const KeybindingsResolved gone = resolve("[macos]\n" + keys(200) + quoted("Mod+G A", "user.more") + quoted("Mod+G", "tab.new"));
  Check(gone.warnings == Lines{too_many(202, "Mod+G A")} && gone.triggers.size() == 50, "the sequence is ignored" + All(gone));
  Check(gone.Find(Chord("Mod+G")) && gone.Find(Chord("Mod+G"))->id == "tab.new" && gone.beneath.empty(), "and its first key runs its own line");

  // What became of each line.
  const KeybindingsReading reading = ReadKeybindings("[all]\n" + quoted("hold:Alt", "tab.new") + hold + keys(199) + quoted("mouse:4", "user.back"), Os::kMac, ids);
  Check(reading.rows.size() == 202 && reading.rows[0].use == KeyRowUse::kOverridden && reading.rows[1].use == KeyRowUse::kSkipped && reading.rows[201].use == KeyRowUse::kUsed,
        "the rows say which line is skipped");
}

// Settings changes chords only: what it may rewrite, and what it is told about.
void SettingsAndTriggers() {
  const Acting acting;
  const std::string text =
      "[all]\n\"Mod+Alt+G A\" = \"space.next\"\n\"Mod+Alt+K\" = \"tab.new\"\n[macos]\n\"Mod+Alt+G\" = \"page.find\"\n\"mouse:4\" = \"page.back\"\n"
      "\"hold:Alt\" = \"sidebar.toggle\"\n\"Mod+Alt+H B\" = \"space.next\"\n\"Mod+Alt+9\" = \"history.open\"\n";
  Check(AcceptedKeybindingLines(text, "macos", Os::kMac, kEntries) == std::set<std::string>({"Mod+Alt+G", "Mod+Alt+9"}),
        "no trigger line; a lone line under a sequence is what the chord does once the sequence goes");
  Check(AcceptedKeybindingLines(text, "all", Os::kMac, kEntries) == std::set<std::string>({"Mod+Alt+K"}), "in [all] too");
  const KeybindingsResolved read = Resolve(text);
  const KeybindingsResolved beneath = ResolveKeybindingsBeneathSequences(text, Os::kMac, kEntries);
  Check(read.Find(Chord("Mod+Alt+G"))->starts_sequence && At(beneath, "Mod+Alt+G") == "page.find" && At(beneath, "Mod+Alt+K") == "tab.new",
        "beneath the sequences, the chord does what its line says");

  // A comment above moves every line and changes nothing; another command, key or trigger does, and so does a warning, which names its line.
  const std::string good = "[all]\n\"Mod+T\" = \"tab.search\"\n\"Mod+F\" = \"\"\n\"Mod+F A\" = \"space.next\"\n\"mouse:4\" = \"tab.new\"\n\"hold:Alt\" = \"tab.new\"\n";
  const KeybindingsResolved was = Resolve(good), moved = Resolve("# mine\n" + good);
  Check(was.warnings.empty() && was.beneath.size() == 1 && was.triggers.size() == 3 && was.notes.size() == 1, "one of everything" + All(was));
  Check(!(moved == was) && SameButForLines(moved, was), "lines that moved");
  Check(!SameButForLines(Resolve(good + "\"mouse:5\" = \"tab.new\"\n"), was), "a line more");
  Check(!SameButForLines(Resolve("[all]\n\"Mod+T\" = \"tab.search\"\n"), Resolve("[all]\n\"Mod+T\" = \"page.find\"\n")), "another command");
  Check(!SameButForLines(Resolve("[all]\n\"nope\" = \"tab.new\"\n"), Resolve("# a\n[all]\n\"nope\" = \"tab.new\"\n")), "a warning that moved");
  // Where no section stands beside it, the first warning names the system it is of.
  const KeybindingsResolved other = Resolve("[linux]\n\"nope\" = \"tab.new\"\n"), own = Resolve("[macos]\n\"nope\" = \"tab.new\"\n");
  Check(other.warnings.size() == 1 && other.warnings == own.warnings, "the reader's list shows the section's own lines alike" + All(other));
  Check(own.first_warning == own.warnings.at(0) && other.first_warning == "line 2: on Linux: " + own.first_warning.substr(8), "the first warning alone: " + other.first_warning);
  Check(was.first_warning.empty(), "and none without a warning");

  const KeybindingsResolved resolved = Resolve("[all]\n\"Mod+Alt+G A\" = \"space.next\"\n");
  const std::vector<SettingsKey> settings = {{"tab.new", Chord("Mod+Alt+G")}};
  const std::vector<std::string> clashes = KeybindingsClashWarnings(resolved, settings, Os::kMac);
  Check(clashes == Lines{"line 2: \"Mod+Alt+G\" is tab.new in Settings > Shortcuts, which wins"}, "a choice in Settings on the first chord" + Joined(clashes));
}

constexpr char kNotYet[] = "not used yet; this version reads it but does not act on it, so nothing changes";

std::vector<std::string> NotYet(std::initializer_list<int> lines) {
  std::vector<std::string> out;
  for (int line : lines) out.push_back("line " + std::to_string(line) + ": " + kNotYet);
  return out;
}

// What the browser acts on today: everything.
void SwitchAsNow() {
  for (KeyTriggerKind kind : kAllKinds) Check(KeyTriggerActs(kind), "every kind acts");
  Exactly(Resolve("[macos]\n\"hold:Alt\" = \"tab.new\"\n\"mouse:4\" = \"tab.next\"\n\"gesture:swipe3_up\" = \"tab.new\"\n\"Mod+Alt+G A\" = \"space.next\"\n"), {},
          {"line 3: replaces Back on that button"}, "a button says what it replaces, and a hold, which did nothing before, says nothing");
}

// What a sequence's first chord means without it is kept, for a window where none of its sequences can run.
void Beneath() {
  const std::string sequence = "[all]\n\"Mod+Alt+G A\" = \"space.next\"\n";
  const KeybindingsResolved none = Resolve(sequence);
  Check(none.beneath.empty(), "nothing said of the chord: its shipped meaning");
  const KeybindingsResolved run = Resolve(sequence + "\"Mod+Alt+G\" = \"tab.new\"\n");
  Check(run.beneath.size() == 1 && run.beneath[0].id == "tab.new" && run.beneath[0].target == KeyTarget::kCommand, "a line for it alone");
  const KeybindingsResolved off = Resolve(sequence + "\"Mod+Alt+G\" = \"\"\n");
  Check(off.beneath.size() == 1 && off.beneath[0].target == KeyTarget::kNone, "a line that turns it off");
  const ChordsOnly chords;
  Check(Resolve(sequence + "\"Mod+Alt+G\" = \"tab.new\"\n").beneath.empty(), "no sequence acts: nothing is beneath");
}

// A kind that does not act is read, checked and reported, and no key is any different for it.
void NotActing() {
  const ChordsOnly off;

  // With the trigger lines and without them, the keys are the same: shipped, preset, turned off and the file's own.
  const std::string base = "preset = \"chrome\"\nomit_defaults = [\"splits\"]\n[all]\n\"Mod+G\" = \"tab.search\"\n[macos]\n\"Mod+Alt+9\" = \"tab.new\"\n";
  const std::string lines =
      "\"Mod+G A\" = \"space.previous\"\n\"Mod+D A\" = \"space.next\"\n\"Mod+Alt+C A\" = \"space.next\"\n\"Mod+Alt+9 B\" = \"page.find\"\n"
      "\"Mod+Shift+J X\" = \"page.find\"\n\"hold:Alt\" = \"sidebar.toggle\"\n\"mouse:4\" = \"tab.next\"\n\"gesture:swipe3_left\" = \"space.previous\"\n";
  const KeybindingsResolved without = Resolve(base);
  const KeybindingsResolved with = Resolve(base + lines);
  Check(with.keys == without.keys && with.shown == without.shown && with.warnings.empty(), "no key is different" + All(with));
  Check(with.triggers.size() == 8 && without.triggers.empty(), "the lines are read: " + InUse(with));
  Check(At(with, "Mod+G") == "tab.search" && !with.Find(Chord("Mod+G"))->starts_sequence && with.Find(Chord("Mod+G"))->taken_from.empty(), "the lone line is used");
  Exactly(with, {}, NotYet({7, 8, 9, 10, 11, 12, 13, 14}), "one note for each line");

  // A button keeps what it does, so its note says that and nothing about replacing.
  Exactly(Resolve("[all]\n\"mouse:4\" = \"tab.next\"\n\"mouse:5\" = \"\"\n"), {}, NotYet({2, 3}), "buttons");
  // Each line gets its note: one turned off, and one that a later section says again. Another system's section is not this system's.
  Exactly(Resolve("[all]\n\"Mod+G A\" = \"\"\n\"mouse:4\" = \"tab.new\"\n[macos]\n\"mouse:4\" = \"page.find\"\n[linux]\n\"mouse:5\" = \"page.find\"\n"), {},
          NotYet({2, 3, 5}), "each line");

  // Sequences that clash among themselves are still told, and a skipped line has its warning and no note.
  Exactly(Resolve("[all]\n\"Mod+G A B\" = \"tab.new\"\n\"Mod+G A\" = \"space.next\"\n\"nope\" = \"tab.new\"\n"),
          {"line 2: Mod+G A B starts with the whole sequence on line 3, so it cannot run tab.new", "line 4: \"nope\" is not a key"}, NotYet({3}), "a clash");

  // Settings reads the lone line as any other, and is told of no sequence.
  const std::string lone = "[all]\n\"Mod+Alt+G A\" = \"space.next\"\n[macos]\n\"Mod+Alt+G\" = \"page.find\"\n";
  Check(AcceptedKeybindingLines(lone, "macos", Os::kMac, kEntries) == std::set<std::string>({"Mod+Alt+G"}), "the lone line is taken");
  Check(KeybindingsClashWarnings(Resolve("[all]\n\"Mod+Alt+G A\" = \"space.next\"\n"), std::vector<SettingsKey>{{"tab.new", Chord("Mod+Alt+G")}}, Os::kMac).empty(),
        "a choice in Settings on the first chord is no clash");
}

// One kind turned on changes nothing for the others (the versions that run them come one at a time).
void OneKindAtATime() {
  const ChordsOnly off;
  const std::string text = "[all]\n\"Mod+G A\" = \"space.next\"\n\"mouse:4\" = \"tab.new\"\n";
  {
    const Acting acting({KeyTriggerKind::kSequence});
    Exactly(Resolve(text), {}, {"line 2: Mod+G no longer runs Find Next; it starts a sequence", std::string("line 3: ") + kNotYet}, "sequences only");
  }
  {
    const Acting acting({KeyTriggerKind::kMouse});
    const KeybindingsResolved resolved = Resolve(text);
    Exactly(resolved, {}, {std::string("line 2: ") + kNotYet, "line 3: replaces Back on that button"}, "buttons only");
    Check(resolved.keys.empty(), "no first chord is taken");
  }
  Check(!KeyTriggerActs(KeyTriggerKind::kSequence) && !KeyTriggerActs(KeyTriggerKind::kMouse), "and the switch is put back");
}

// Only a sequence within the limit skips another.
void LimitThenClashes() {
  std::string text = "[all]\n";
  for (size_t i = 0; i < kMaxKeySequences - 1; ++i) {
    text += "\"Mod+Alt+" + std::string(1, static_cast<char>('A' + i / 26)) + " " + std::string(1, static_cast<char>('A' + i % 26)) + "\" = \"tab.new\"\n";
  }
  text += "\"Mod+G A B\" = \"tab.new\"\n\"Mod+K A\" = \"tab.new\"\n\"Mod+G A\" = \"space.next\"\n";  // lines 101, 102, 103
  for (const bool acts : {false, true}) {
    const bool was = SetKeyTriggerActsForTesting(KeyTriggerKind::kSequence, acts);
    const KeybindingsResolved resolved = Resolve(text);
    Check(resolved.warnings == Lines{"line 102: there are more than 100 sequences; this one and the ones after it are ignored"},
          "no clash with a sequence past the limit" + All(resolved));
    Check(resolved.triggers.size() == kMaxKeySequences && Trigger(resolved, "Mod+G A B") && !Trigger(resolved, "Mod+G A") && !Trigger(resolved, "Mod+K A"),
          "the hundredth line is kept");
    Check(acts == std::ranges::none_of(resolved.notes, [](const KeyNote& note) { return note.text == kNotYet; }), "notes follow the switch");
    Check(std::ranges::none_of(resolved.notes, [](const KeyNote& note) { return note.line > 101; }), "an ignored line has no note");
    SetKeyTriggerActsForTesting(KeyTriggerKind::kSequence, was);
  }
}

// A section of another system is checked by that system's rules, clashes between sequences included; its keys are not applied.
void OtherSystemsClashes() {
  const std::string mine = "[macos]\n\"Mod+G A\" = \"space.next\"\n\"Mod+G A B\" = \"tab.new\"\n";
  const Lines clash = {"line 3: Mod+G A B starts with the whole sequence on line 2, so it cannot run tab.new"};
  for (Os os : kAllOs) {
    const KeybindingsResolved resolved = Resolve(mine, os);
    Check(resolved.warnings == clash, "[macos] on " + Name(os) + All(resolved));
    Check(os == Os::kMac || (resolved.triggers.empty() && resolved.keys.empty() && resolved.notes.empty()), "nothing of it applies on " + Name(os));
  }
  // With [all], as that system would read the two; [all]'s own mistakes there are not this system's.
  const KeybindingsResolved across = Resolve("[all]\n\"Mod+G A\" = \"space.next\"\n\"Mod+H\" = \"tab.new\"\n[macos]\n\"Mod+G A B\" = \"tab.new\"\n", Os::kLinux);
  Check(across.warnings.size() == 2 && Warned(across, "line 2", "sequences work on macOS only") &&
            Warned(across, "line 5", "starts with the whole sequence on line 2"),
        "[all] with [macos], on Linux" + All(across));
  // A section of another system adds what it takes part in, and nothing else: [all] alone is not checked by its rules.
  const std::string shared = "[all]\n\"Mod+G A\" = \"space.next\"\n\"Mod+G A B\" = \"tab.new\"\n";
  for (Os os : {Os::kLinux, Os::kWindows}) {
    const Lines alone = Resolve(shared, os).warnings;
    Check(alone.size() == 2, "each line is refused there");
    for (const char* section : {"[macos]\n", "[macos]\n\"mouse:4\" = \"tab.new\"\n", "[macos]\n\"Mod+J A\" = \"tab.new\"\n"}) {
      const KeybindingsResolved with = Resolve(shared + section, os);
      Check(with.warnings == alone, "a section with no part in it, on " + Name(os) + ": " + section + All(with));
    }
    const KeybindingsResolved own = Resolve(shared + "[macos]\n\"Mod+J A\" = \"tab.new\"\n\"Mod+J A B\" = \"tab.new\"\n", os);
    Check(own.warnings.size() == 3 && Warned(own, "line 6", "starts with the whole sequence on line 5"), "its own clash only" + All(own));
    const KeybindingsResolved shorter = Resolve("[all]\n\"Mod+G A B\" = \"tab.new\"\n[macos]\n\"Mod+G A\" = \"space.next\"\n", os);
    Check(shorter.warnings.size() == 2 && Warned(shorter, "line 2", "starts with the whole sequence on line 4"), "also where the line skipped is [all]'s" + All(shorter));
  }
  std::string many = "[macos]\n";
  for (size_t i = 0; i <= kMaxKeySequences; ++i) {
    many += "\"Mod+Alt+" + std::string(1, static_cast<char>('A' + i / 26)) + " " + std::string(1, static_cast<char>('A' + i % 26)) + "\" = \"tab.new\"\n";
  }
  Check(Resolve(many, Os::kWindows).warnings == Lines{"line 102: there are more than 100 sequences; this one and the ones after it are ignored"}, "the limit there");
  // Once sequences act, a first chord bound alone there is a clash too.
  const Acting acting;
  Check(Resolve("[macos]\n\"Mod+G\" = \"tab.search\"\n\"Mod+G A\" = \"space.next\"\n", Os::kLinux).warnings ==
            Lines{"line 2: Mod+G starts the sequence on line 3, so it cannot run tab.search alone"},
        "a lone line of another system");
}

// A section has one limit for its lines, whatever their kind: no file does anything it did not do when only keys were read.
void SectionLines() {
  auto unused = [](size_t count) {
    std::string out;
    for (size_t i = 0; i < count; ++i) out += "\"unused" + std::to_string(i) + "\" = \"\"\n";
    return out;
  };
  const std::string start = "[all]\n\"Mod+G\" = \"tab.search\"\n[macos]\n\"mouse:4\" = \"tab.next\"\n";
  const std::string last = "\"Mod+G\" = \"\"\n";
  for (const bool acts : {false, true}) {
    const bool was = SetKeyTriggerActsForTesting(KeyTriggerKind::kMouse, acts);
    Check(At(Resolve(start + unused(kMaxKeybindingLines - 2) + last), "Mod+G") == "", "the thousandth line is read");
    const KeybindingsResolved over = Resolve(start + unused(kMaxKeybindingLines - 1) + last);
    // 999 lines that are not keys, and the one warning for the line past the limit.
    Check(At(over, "Mod+G") == "tab.search" && over.warnings.size() + over.more_warnings == kMaxKeybindingLines, "the 1,001st line is not" + All(over));
    SetKeyTriggerActsForTesting(KeyTriggerKind::kMouse, was);
  }
}

// Another system's section past the limit of sequences says so, though the first line ignored is one of [all].
void OtherSystemsLimit() {
  auto line = [](size_t i) {
    return "\"Mod+Alt+" + std::string(1, static_cast<char>('A' + i / 26)) + " " + std::string(1, static_cast<char>('A' + i % 26)) + "\" = \"tab.new\"\n";
  };
  std::string shared = "[all]\n";
  for (size_t i = 0; i < kMaxKeySequences; ++i) shared += line(i);
  // [all]'s rows each warn on Linux, so only the first of the list is shown; the rest are counted.
  auto said = [](const std::string& text) {
    const KeybindingsResolved resolved = Resolve(text, Os::kLinux);
    return resolved.warnings.size() + resolved.more_warnings;
  };
  const size_t all_rows = kMaxKeySequences + 1;  // one warning each
  Check(said(shared + line(kMaxKeySequences) + "[macos]\n" + line(101) + line(102)) == all_rows + 1, "the section's first ignored line is said too");
  // Where the line past the limit is the section's own, it is said once.
  const KeybindingsResolved own = Resolve(shared + "[macos]\n" + line(kMaxKeySequences) + line(101), Os::kLinux);
  Check(own.warnings.size() + own.more_warnings == kMaxKeySequences + 1, "once where the first is the section's own" + All(own));
}

// A chord with a mistake in it is told what it was told before sequences were read, spaces in it or not. The sentences are the earlier reader's.
void TypoLines() {
  const std::string space = ": write it without spaces, such as Mod+Shift+T";
  const std::string join = ": join names with one +, and write the + key as Equal";
  const std::vector<std::pair<std::string, std::string>> lines = {
      {"Mod+Page Up", ""},       {"Page Up", ""},          {"Mod+Left Arrow", ""},    {"Mod+Shift+Left Arrow", ""}, {"Mod+Arrow Down", ""},
      {"Mod+T new tab", ""},     {"Mod+G nope", ""},       {"Mod+G mouse:4", ""},     {"Mod K", ""},                {"Mod Shift T", ""},
      {"Mod+Shift T", ""},       {"Command K", ""},        {"open new tab please", ""}, {"Mod+G  A", ""},           {"Mod+[ A", ""},
      {"Mod + K", space},        {"Mod+ T", space},        {"Mod+T ", space},         {"Mod+ G A", space},          {"Mod +G A", space},
      {"Mod+T +K", space},       {"A + B", space},         {"Mod++ A", join},         {"Mod+T Mod+", join},
      {"Option+K Mod+T", ": write Alt"},
      {"Hyper+K A", ": \"Hyper\" is not Mod, Cmd, Ctrl, Alt, Shift, Fn or Super"},
  };
  for (const bool acts : {false, true}) {
    const bool was = SetKeyTriggerActsForTesting(KeyTriggerKind::kSequence, acts);
    for (const auto& [written, why] : lines) {
      const KeybindingsResolved resolved = Resolve("[macos]\n\"" + written + "\" = \"tab.new\"\n");
      Check(resolved.warnings == Lines{"line 2: \"" + written + "\" is not a key" + why} && resolved.keys.empty() && resolved.triggers.empty(),
            written + All(resolved));
    }
    SetKeyTriggerActsForTesting(KeyTriggerKind::kSequence, was);
  }
  // A key, then an attempt at another with a "+", is a sequence with a mistake in it.
  Check(Resolve("[macos]\n\"Mod+G Cmd+Nope\" = \"tab.new\"\n").warnings == Lines{"line 2: \"Mod+G Cmd+Nope\" is not a sequence: \"Cmd+Nope\" is not a key"},
        "an attempt at a sequence");
}

// Two words that read as one key's name make a chord with a mistake in it, wherever they stand: the warning it had before sequences were read, and a note.
void TwoWordKeys() {
  const std::vector<std::string> names = {"Right Shift", "Left Option", "Right Cmd",  "right CTRL",    "Left Win",   "Shift Left", "Left Arrow", "Arrow Up",
                                          "Page Up",     "Page Down",   "Pg Dn",      "Left Bracket",  "Back Space", "Semi Colon", "Num Lock",   "Num 1",
                                          "Numpad 0",    "F 1",         "F 5",          "F 24"};
  for (const bool acts : {false, true}) {
    const bool was = SetKeyTriggerActsForTesting(KeyTriggerKind::kSequence, acts);
    for (const std::string& name : names) {
      for (const std::string& written : {name, "Mod+" + name, "Mod+" + name + "+T", "Mod+G " + name, "Mod+G Mod+" + name + " A", name + " Mod+T"}) {
        const KeybindingsResolved resolved = Resolve("[macos]\n\"" + written + "\" = \"tab.new\"\n");
        Check(resolved.warnings == Lines{"line 2: " + ParseKeyChord(written, Os::kMac).problem} && resolved.keys.empty() && resolved.triggers.empty(),
              written + All(resolved));
        Exactly(resolved, resolved.warnings, {"line 2: \"" + name + "\" reads as one key, so this cannot be written as a sequence"}, written);
      }
    }
    SetKeyTriggerActsForTesting(KeyTriggerKind::kSequence, was);
  }
  Check(Resolve("[macos]\n\"Mod+Right Shift+T\" = \"tab.new\"\n").warnings ==
            Lines{"line 2: \"Mod+Right Shift+T\" is not a key: \"Right Shift\" is not Mod, Cmd, Ctrl, Alt, Shift, Fn or Super"},
        "the earlier sentence");
  // Keys that only look like such a name are sequences as before.
  for (const char* written : {"Mod+T Right", "Mod+Left Right", "Mod+G Shift+Left", "Mod+F F1", "F1 1", "Mod+F A", "Mod+Left A", "Mod+F 0"}) {
    const std::string read = Read(written);
    Check(!read.starts_with("!"), std::string(written) + " is a sequence: " + read);
  }
  // No such function key, so no key's name: F 25 has no note, as "25" is no key either, and the warning is the old one.
  Exactly(Resolve("[macos]\n\"Mod+F 25\" = \"tab.new\"\n"), {"line 2: " + ParseKeyChord("Mod+F 25", Os::kMac).problem}, {}, "F 25");
  // The note is not said of a section's other kinds, and another system's section has its own lines.
  Check(Resolve("[macos]\n\"hold:Left Shift\" = \"tab.new\"\n").notes.empty(), "a hold is not a chord");
  Exactly(Resolve("[linux]\n\"Mod+F 1\" = \"tab.new\"\n"), {"line 2: \"Mod+F 1\" is not a key"}, {"line 2: \"F 1\" reads as one key, so this cannot be written as a sequence"},
          "another system's section");
}

// A row left out takes its own note with it, and no other row's: not one with the same trigger, and not one on the same line.
void SkippedRowsAndNotes() {
  const ChordsOnly off;
  Exactly(Resolve("[all]\n\"Mod+G A B\" = \"tab.new\"\n[macos]\n\"Cmd+G A B\" = \"space.previous\"\n\"Mod+G A\" = \"space.next\"\n"),
          {"line 4: Mod+G A B starts with the whole sequence on line 5, so it cannot run space.previous"}, NotYet({2, 5}), "a row that was written over");
  Exactly(Resolve("macos = { \"Mod+G A\" = \"space.next\", \"Mod+G A B\" = \"tab.new\" }\n"),
          {"line 1: Mod+G A B starts with the whole sequence on line 1, so it cannot run tab.new"}, NotYet({1}), "two rows of one line");
}

// The reference file says how the other triggers are written, with the names and limits the reader has.
void Reference(const char* path) {
  std::ifstream stream(path, std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
  const std::string header = text.substr(0, text.find("[[command]]"));
  Check(!header.empty(), "the reference file has a header");
  for (std::string_view name : HoldModifierNames()) Check(header.find("hold:" + std::string(name)) != std::string::npos, "the reference names hold:" + std::string(name));
  for (std::string_view name : MouseButtonNames()) Check(header.find("mouse:" + std::string(name)) != std::string::npos, "the reference names mouse:" + std::string(name));
  for (std::string_view name : GestureNames()) Check(header.find(std::string(name)) != std::string::npos, "the reference names " + std::string(name));
  Check(header.find("At most " + std::to_string(kMaxKeySequences) + " sequences") != std::string::npos, "the reference gives the number of sequences");
  Check(header.find("two or three keys") != std::string::npos && kMaxSequenceStrokes == 3, "and of strokes");
  Check(header.find("1.5 s") != std::string::npos && kKeySequenceTimeoutMs == 1500, "and the wait");
  // And it names nothing the reader does not take.
  for (std::string_view prefix : {"hold:", "mouse:", "gesture:"}) {
    for (size_t at = header.find(prefix); at != std::string::npos; at = header.find(prefix, at + 1)) {
      size_t end = at + prefix.size();
      while (end < header.size() && (std::isalnum(static_cast<unsigned char>(header[end])) || header[end] == '_')) ++end;
      if (end == at + prefix.size()) continue;  // the word on its own, as a heading
      const std::string written = header.substr(at, end - at);
      Check(ParseKeyTrigger(written, Os::kMac).trigger.has_value(), "the reference's " + written + " is a trigger");
    }
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: keybindings_map_test <keybindings_conflicts.toml> <file with an example>...\n");
    return 2;
  }
  Chords();
  ShippedKeys();
  ReservedKeys();
  ModPanels();
  Adding();
  Replacing();
  Sections();
  Omitting();
  Presets();
  Priorities();
  Targets();
  BrokenFiles();
  Conflicts(argv[1]);
  OldChords();
  Triggers();
  TriggerLines();
  ClashRules();
  SequenceLimit();
  EntryLimit();
  SettingsAndTriggers();
  SwitchAsNow();
  Beneath();
  NotActing();
  OneKindAtATime();
  LimitThenClashes();
  OtherSystemsClashes();
  TypoLines();
  TwoWordKeys();
  SkippedRowsAndNotes();
  SectionLines();
  OtherSystemsLimit();
  // The manual's page (the first) and the reference file (the last) show every kind of trigger.
  for (int i = 2; i < argc; ++i) {
    const std::set<KeyTriggerKind> kinds = Examples(argv[i]);
    if (i == 2 || i == argc - 1) Check(kinds.size() == 5, std::string(argv[i]) + ": shows every kind of trigger");
  }
  Reference(argv[argc - 1]);
  Clashes();
  std::fprintf(stderr, "%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
