// Copyright 2026 Crescent Authors. MIT License.
// Tests for keybindings.toml's portable half (keybindings_map.h): chords on each system, the keys a system keeps, sections, adding and turning off keys, the
// group switches, the presets, priorities, commands.jsonc entries, one warning for each bad line, and the clash with Settings > Shortcuts.
//
//   keybindings_map_test <keybindings_conflicts.toml> <file with an example>...
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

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
  Check(!resolved.Shown("split.add_left") && !resolved.Shown("user.board"), "only commands have a key to show in menus");
  // Without the entry, the line is skipped.
  const KeybindingsResolved gone = ResolveKeybindings("[all]\n\"Mod+Alt+1\" = \"user.board\"\n", Os::kMac, {});
  Check(gone.keys.empty() && Warned(gone, "line 2", "commands.jsonc has no entry"), "an entry that is not there");
  // An entry that is there and that a key does not run yet (a provider, for now): the line is read, is not an error and not "no entry", and binds nothing, so the key
  // keeps what it did: Mod+D is still Pin / Unpin, and a key with no default stays free.
  const std::vector<std::string> waits = {"user.note"};
  const KeybindingsResolved waiting = ResolveKeybindings("[all]\n\"Mod+D\" = \"user.note\"\n\"Mod+Alt+2\" = \"user.board\"\n\"Mod+Alt+3\" = \"user.note\"\n", Os::kMac, kEntries, waits);
  Check(At(waiting, "Mod+D") == "-" && At(waiting, "Mod+Alt+3") == "-" && At(waiting, "Mod+Alt+2") == "user.board",
        "a key that names an entry that does not run changes nothing (the shipped key stays), and the entry that runs still binds" + All(waiting));
  Check(waiting.warnings.size() == 2 && Warned(waiting, "line 2", "\"user.note\" is an entry this version does not run from a key") && Warned(waiting, "line 4", "this line is not used") &&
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
void Examples(const char* path) {
  std::ifstream stream(path, std::ios::binary);
  std::string row;
  std::string section = "all";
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
      const ParsedChord parsed = ParseKeyChord(chord, os);
      Check(parsed.chord && !ReservedKeyUse(*parsed.chord, os), std::string(path) + ": " + std::string(chord) + " can be bound on " + Name(os));
      if (!parsed.chord) continue;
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

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: keybindings_map_test <keybindings_conflicts.toml> <file with an example>...\n");
    return 2;
  }
  Chords();
  ShippedKeys();
  ReservedKeys();
  Adding();
  Replacing();
  Sections();
  Omitting();
  Presets();
  Priorities();
  Targets();
  BrokenFiles();
  Conflicts(argv[1]);
  for (int i = 2; i < argc; ++i) Examples(argv[i]);
  Clashes();
  std::fprintf(stderr, "%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
