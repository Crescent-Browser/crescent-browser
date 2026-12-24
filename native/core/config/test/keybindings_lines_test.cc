// Copyright 2026 Crescent Authors. MIT License.
// Tests for the notes beside the lines of keybindings.toml (keybindings_lines.h) and the page that shows them (keybindings_page.h): each kind of line in one table, and
// every text of this file held against what the reader makes of it (Agree), so that a note cannot say one thing while the key does another.
#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/keybindings_lines.h"
#include "native/core/config/keybindings_map.h"
#include "native/core/config/keybindings_page.h"
#include "native/core/config/mod_panel_ids.h"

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
const std::vector<std::string> kEntries = {"user.board", std::string(kModPanelsKnown), "mods.panel.alex.pomodoro"};
const std::vector<std::string> kWaits = {"user.search"};

std::string Name(Os os) { return os == Os::kMac ? "macOS" : os == Os::kLinux ? "Linux" : "Windows"; }

const char* KindName(KeyLineKind kind) {
  switch (kind) {
    case KeyLineKind::kSame: return "same";
    case KeyLineKind::kOtherSystem: return "other system";
    case KeyLineKind::kOverridden: return "overridden";
    case KeyLineKind::kNotActedOn: return "not acted on";
    case KeyLineKind::kAdds: return "adds";
    case KeyLineKind::kOmits: return "omits";
    case KeyLineKind::kPreset: return "preset";
    case KeyLineKind::kTurnsOff: return "turns off";
    case KeyLineKind::kReplaces: return "replaces";
    case KeyLineKind::kSkipped: return "skipped";
    case KeyLineKind::kError: return "error";
  }
  return "?";
}

std::string Show(const KeyLineNote& note) {
  return std::string(KindName(note.kind)) + (note.changes_default ? " | " : note.warning ? " ! " : " - ") + (note.changes_default && note.warning ? "! " : "") + note.note;
}

const KeyLineNote* At(const std::vector<KeyLineNote>& notes, size_t line) {
  for (const KeyLineNote& note : notes) {
    if (note.line == line) return &note;
  }
  return nullptr;
}

const std::map<KeyChord, std::string>& Shipped(Os os) {
  static std::map<Os, std::map<KeyChord, std::string>> made;
  std::map<KeyChord, std::string>& shipped = made[os];
  if (shipped.empty()) {
    for (const CommandInfo& command : Commands()) {
      for (const KeyChord& chord : DefaultKeyChords(command, os)) shipped.emplace(chord, std::string(command.id) + " " + std::string(CommandPriorityName(command.priority)));
    }
  }
  return shipped;
}

// What a chord does, as the browser finds it: the resolved file, else the shipped key. Command and priority; empty for nothing.
std::string Effect(const KeybindingsResolved& resolved, const KeyChord& chord, Os os) {
  if (const KeyBinding* binding = resolved.Find(chord)) {
    return binding->id.empty() ? std::string() : binding->id + " " + std::string(CommandPriorityName(binding->priority));
  }
  const auto shipped = Shipped(os).find(chord);
  return shipped == Shipped(os).end() ? std::string() : shipped->second;
}

// The lines above the first [section]: preset and omit_defaults, without the keys.
std::string Top(const std::string& text) {
  size_t at = 0;
  while (at < text.size() && text[at] != '[') {
    const size_t end = text.find('\n', at);
    if (end == std::string::npos) return text;
    at = end + 1;
  }
  return text.substr(0, at);
}

// The notes of a text with one key on each line, held against the reader. `notes` are for the same entries.
void Agree(const std::string& text, Os os, const std::vector<KeyLineNote>& notes, const std::string& what) {
  const std::string where = what + " on " + Name(os) + ": ";
  const KeybindingsResolved resolved = ResolveKeybindings(text, os, kEntries, kWaits);
  const KeybindingsReading reading = ReadKeybindings(text, os, kEntries, kWaits);
  Check(reading.resolved == resolved, where + "the reading is the one that binds the keys");
  for (size_t i = 1; i < notes.size(); ++i) Check(notes[i - 1].line < notes[i].line, where + "one note for a line, in order");

  // Every word of the reader is at its line, and every warning sign is the reader's.
  std::set<size_t> warned;
  for (const std::string& warning : resolved.warnings) {
    const size_t line = static_cast<size_t>(std::stoul(warning.substr(5)));
    warned.insert(line);
    const KeyLineNote* note = At(notes, line);
    Check(note && note->warning && note->note.find(warning.substr(warning.find(": ") + 2)) != std::string::npos, where + "the warning is at its line: " + warning);
  }
  for (const KeyNote& said : resolved.notes) {
    const KeyLineNote* note = At(notes, said.line);
    Check(note && note->note.find(said.text) != std::string::npos, where + "the note is at its line: " + said.text);
  }
  if (resolved.more_warnings == 0 && reading.past_keys.empty() && reading.past_sequences.empty()) {
    for (const KeyLineNote& note : notes) Check(note.warning == warned.contains(note.line), where + "a warning sign is the reader's: " + Show(note));
  }

  // A line binds something exactly when its note says that it does.
  std::set<size_t> binds;
  for (const KeyBinding& key : resolved.keys) {
    if (key.source == KeySource::kFile) binds.insert(key.line);
  }
  for (const KeyBinding& below : resolved.beneath) {
    if (below.source == KeySource::kFile && below.target == KeyTarget::kNone) binds.insert(below.line);  // a key turned off, that a sequence starts with
  }
  for (const KeyBinding& trigger : resolved.triggers) {
    if (KeyTriggerActs(trigger.trigger.kind)) binds.insert(trigger.line);
  }
  for (const KeyLineNote& note : notes) {
    const bool says = note.kind == KeyLineKind::kAdds || note.kind == KeyLineKind::kReplaces || note.kind == KeyLineKind::kTurnsOff ||
                      (note.kind == KeyLineKind::kSame && note.note != "turns off no default key" && note.line > 2);
    if (note.kind == KeyLineKind::kTurnsOff && note.note.starts_with("turns off line") && !binds.contains(note.line)) continue;  // a sequence of [all]
    if (note.note.find("nothing to turn off") != std::string::npos) continue;  // a swipe up or down that is off is bound to nothing, and did nothing
    Check(says == binds.contains(note.line), where + "it binds when it says so: line " + std::to_string(note.line) + " " + Show(note));
  }
  for (size_t line : binds) Check(At(notes, line) != nullptr, where + "a line that binds has a note: " + std::to_string(line));

  // A key does something else than by default exactly when a line that says so names it.
  const KeybindingsResolved defaults = ResolveKeybindings(Top(text), os, kEntries, kWaits);
  std::set<KeyChord> chords;
  for (const auto& [chord, command] : Shipped(os)) chords.insert(chord);
  for (const KeyBinding& key : defaults.keys) chords.insert(key.chord);
  for (const KeyBinding& key : resolved.keys) chords.insert(key.chord);
  for (const KeyChord& chord : chords) {
    const std::string before = Effect(defaults, chord, os);
    const bool changed = !before.empty() && Effect(resolved, chord, os) != before;
    bool says = false;
    for (const KeybindingsRow& row : reading.rows) {
      const bool names = row.binding.trigger.kind == KeyTriggerKind::kChord      ? row.binding.chord == chord
                         : row.binding.trigger.kind == KeyTriggerKind::kSequence ? row.binding.trigger.strokes.front() == chord
                                                                                 : false;
      const KeyLineNote* note = names ? At(notes, row.binding.line) : nullptr;
      says = says || (note && note->changes_default);
    }
    Check(changed == says, where + KeyChordText(chord, os) + (changed ? " changes and no line says so" : " does not change and a line says it does"));
  }
}

std::vector<KeyLineNote> Describe(const std::string& text, Os os = Os::kMac) { return DescribeKeybindingLines(text, os, kEntries, kWaits); }

struct Expected {
  std::string line;  // of the file
  std::string note;  // as Show writes it; empty: none
};
// The file made of `lines`, with the note of each.
void Table(const std::vector<Expected>& lines, Os os, const std::string& what) {
  std::string text;
  for (const Expected& line : lines) text += line.line + "\n";
  const std::vector<KeyLineNote> notes = Describe(text, os);
  for (size_t i = 0; i < lines.size(); ++i) {
    const KeyLineNote* note = At(notes, i + 1);
    const std::string got = note ? Show(*note) : std::string();
    Check(got == lines[i].note, what + ": " + lines[i].line + "\n  has  " + got + "\n  want " + lines[i].note);
  }
  Agree(text, os, notes, what);
}

void EachKind() {
  Table({{"preset = \"arc\"", "same - the same as the default"},
         {"omit_defaults = []", "same - turns off no default key"},
         {"", ""},
         {"# a comment", ""},
         {"[all]", ""},
         {"\"Mod+Alt+9\" = \"page.find\"", "adds - adds a key for Find in Page"},
         {"\"Mod+T\" = \"tab.search\"", "replaces | was Open Command Bar"},
         {"\"Mod+F\" = \"page.find\"", "same - the same as the default"},
         {"\"Mod+P\" = { command = \"page.print\", priority = \"browser\" }", "replaces | the default key, with priority browser; was both"},
         {"\"Mod+Alt+8\" = \"\"", "same - this key does nothing by default"},
         {"\"Mod+K\" = \"tabb.new\"", "skipped ! unknown command \"tabb.new\" (keybindings.reference.toml lists them)"},
         {"\"Mod+Alt+7\" = \"user.board\"", "adds - adds a key for user.board"},
         {"\"Mod+Alt+6\" = \"user.gone\"", "skipped ! commands.jsonc has no entry \"user.gone\""},
         {"\"Mod+Alt+5\" = \"user.search\"", "skipped ! \"user.search\" is a provider, which runs only after its alias in the command bar, so this line is not used"},
         {"\"Mod+Alt+4\" = \"mode:focus\"", "adds - adds a key for the mode focus"},
         {"\"Mod+Alt+3\" = \"boost.wide-0a1b.zoom\"", "adds - adds a key for boost.wide-0a1b.zoom"},
         {"\"Mod+Alt+2\" = \"mods.panel.alex.pomodoro\"", "adds - adds a key for mods.panel.alex.pomodoro"},
         {"\"Mod+Alt+1\" = \"mods.panel.sam.feeds\"", "skipped ! the mod sam.feeds is not on with a panel, so \"mods.panel.sam.feeds\" is not used"},
         {"\"Mod+Alt+0\" = \"mode:No Such\"", "skipped ! \"mode:No Such\" is not a mode's name (lowercase letters, digits and -, as modes/<name>.toml)"},
         {"[linux]", ""},
         {"\"Ctrl+Alt+K\" = \"user.board\"", "other system - not used on this Mac"},
         {"\"Cmd+Alt+K\" = \"user.board\"",
          "other system ! not used on this Mac; on Linux: \"Cmd+Alt+K\" cannot exist on Linux: there is no Cmd key (Mod is Ctrl there)"}},
        Os::kMac, "kinds");
}

// A file whose [all] and own section say different things, and the other kinds of trigger.
void SectionsAndTriggers() {
  Table({{"[all]", ""},
         {"\"Mod+T\" = \"tab.search\"", "overridden - line 14 in [macos] wins"},
         {"\"Mod+Alt+9\" = \"page.find\"", "overridden - line 15 in [macos] wins"},
         {"\"Mod+G A\" = \"space.previous\"", "replaces | Mod+G no longer runs Find Next; it starts a sequence"},
         {"\"Mod+G B\" = \"space.next\"", "adds - adds a sequence for Next Space"},
         {"\"Mod+Alt+K A\" = \"mode:focus\"", "adds - adds a sequence for the mode focus"},
         {"\"Mod+Alt+K A B\" = \"tab.new\"", "skipped ! Mod+Alt+K A B starts with the whole sequence on line 6, so it cannot run tab.new"},
         {"\"mouse:4\" = \"tab.new\"", "replaces | replaces Back on that button"},
         {"\"mouse:5\" = \"\"", "turns off | turns off Forward on that button"},
         {"\"gesture:swipe3_up\" = \"tab.new\"", "adds - adds a swipe for New Tab (opens the Command Bar)"},
         {"\"gesture:swipe3_down\" = \"\"", "same - nothing to turn off"},
         {"\"hold:Alt\" = \"sidebar.toggle\"", "adds - adds a held key for Show / Hide Sidebar"},
         {"[macos]", ""},
         {"\"Mod+T\" = \"\"", "turns off | was Open Command Bar"},
         {"\"Mod+Alt+9\" = \"\"", "turns off - turns off line 3"},
         {"\"Mod+Alt+J K\" = \"\"", "same - nothing to turn off"},
         {"\"Mod+D\" = \"tab.new\"", "skipped ! Mod+D starts the sequence on line 18, so it cannot run tab.new alone"},
         {"\"Mod+D Y\" = \"tab.new\"", "replaces | Mod+D no longer runs Pin / Unpin Tab; it starts a sequence"}},
        Os::kMac, "sections");
  // A default key is lost to a sequence though the line that binds the key alone is skipped, or turns it off itself.
  Table({{"[all]", ""},
         {"\"Mod+G\" = \"tab.new\"", "skipped ! Mod+G starts the sequence on line 3, so it cannot run tab.new alone"},
         {"\"Mod+G A\" = \"space.previous\"", "replaces | Mod+G no longer runs Find Next; it starts a sequence"},
         {"\"Mod+F\" = \"\"", "turns off | was Find in Page"},
         {"\"Mod+F A\" = \"space.previous\"", "adds - adds a sequence for Previous Space"},
         {"\"hold:Alt\" = \"tab.new\"", "overridden - line 8 in [macos] wins"},
         {"[macos]", ""},
         {"\"hold:Alt\" = \"tab.search\"", "adds - adds a held key for Search Tabs"},
         {"\"hold:Fn\" = \"\"", "same - nothing to turn off"},
         {"\"hold:Cmd\" = \"tab.search\"",
          "adds - adds a held key for Search Tabs; holding Cmd for a moment before a click or a shortcut runs it too, so hold:Alt or hold:Fn is the better choice"},
         {"\"hold:Ctrl\" = \"tab.search\"",
          "adds - adds a held key for Search Tabs; holding Ctrl for a moment before a click or a shortcut runs it too, so hold:Alt or hold:Fn is the better choice"},
         {"\"hold:Shift\" = \"tab.search\"",
          "adds - adds a held key for Search Tabs; holding Shift for a moment before a click or a shortcut runs it too, so hold:Alt or hold:Fn is the better choice"}},
        Os::kMac, "first keys");
  // What macOS alone has says so elsewhere.
  Table({{"[all]", ""},
         {"\"Mod+G A\" = \"space.previous\"", "skipped ! \"Mod+G A\" cannot be used on Linux: sequences work on macOS only for now"},
         {"\"mouse:4\" = \"tab.new\"", "replaces | replaces Back on that button"},
         {"[macos]", ""},
         {"\"Mod+Alt+9\" = \"page.find\"", "other system - not used on Linux"}},
        Os::kLinux, "linux");
  Table({{"[all]", ""},
         {"\"Ctrl+Alt+Q\" = \"page.find\"",
          "adds ! adds a key for Find in Page; \"Ctrl+Alt+Q\" uses Ctrl+Alt, which is AltGr on many Windows keyboard layouts and may stop a character from being typed"},
         {"[linux]", ""},
         {"\"Mod+Alt+9\" = \"page.find\"", "other system - not used on Windows"}},
        Os::kWindows, "windows");
}

// A clash in another system's section is said as that system's, at a line of [all] that works here too.
void ElsewhereOnly() {
  const std::string lone = "\"Mod+G\" = \"tab.new\"", sequence = "\"Mod+G A\" = \"space.previous\"";
  const std::string there = "on macOS: Mod+G starts the sequence on line 4, so it cannot run tab.new alone";
  Table({{"[all]", ""},
         {lone, "skipped ! Mod+G starts the sequence on line 4, so it cannot run tab.new alone"},
         {"[macos]", ""},
         {sequence, "replaces | Mod+G no longer runs Find Next; it starts a sequence"}},
        Os::kMac, "a clash here");
  Table({{"[all]", ""}, {lone, "replaces | ! was Find Next; " + there}, {"[macos]", ""}, {sequence, "other system - not used on Linux"}}, Os::kLinux, "a clash elsewhere");
  Table({{"[all]", ""}, {lone, "replaces | ! was Find Next; " + there}, {"[macos]", ""}, {sequence, "other system - not used on Windows"}}, Os::kWindows, "a clash elsewhere");
  const std::string text = "[all]\n" + lone + "\n[macos]\n" + sequence + "\n";
  for (Os os : kAllOs) {
    const KeybindingsResolved resolved = ResolveKeybindings(text, os, kEntries, kWaits);
    const bool runs = Effect(resolved, *ParseKeyChord("Mod+G", os).chord, os).starts_with("tab.new ");
    Check(runs == (os != Os::kMac), "Mod+G runs tab.new on " + Name(os));
    Check(resolved.warnings.size() == 1 && resolved.warnings[0].starts_with("line 2: on macOS: ") == runs, "and the reader's warning says where it does not");
  }
}

// The two settings at the top count the keys of this system, and a key they changed is what a line is held against.
void TopOfTheFile() {
  for (Os os : kAllOs) {
    std::set<KeyChord> splits;
    for (const CommandInfo& command : Commands()) {
      if (command.group != "splits") continue;
      for (const KeyChord& chord : DefaultKeyChords(command, os)) splits.insert(chord);
    }
    const std::string text = "omit_defaults = [\"splits\", \"nope\"]\n";
    const std::vector<KeyLineNote> notes = Describe(text, os);
    const KeyLineNote* note = At(notes, 1);
    const std::string keys = splits.empty() ? "no default key" : std::to_string(splits.size()) + (splits.size() == 1 ? " default key" : " default keys");
    Check(note && note->note.starts_with("turns off " + keys + "; omit_defaults: \"nope\" is not a group") && note->warning && note->changes_default == !splits.empty(),
          "omit_defaults counts the keys of " + Name(os) + ": " + (note ? Show(*note) : ""));

    // The preset changes as many keys as differ with it.
    const std::string chrome = "preset = \"chrome\"\n";
    const KeybindingsResolved with = ResolveKeybindings(chrome, os, kEntries), without = ResolveKeybindings("", os, kEntries);
    std::set<KeyChord> chords;
    for (const PresetKey& key : ChromePresetKeys()) {
      if (os == Os::kMac ? key.macos : os == Os::kLinux ? key.linux_keys : key.windows) chords.insert(*ParseKeyChord(key.chord, os).chord);
    }
    const auto changed = std::ranges::count_if(chords, [&](const KeyChord& chord) { return Effect(with, chord, os) != Effect(without, chord, os); });
    const std::vector<KeyLineNote> preset = Describe(chrome, os);
    Check(preset.size() == 1 && Show(preset[0]) == "preset | changes " + std::to_string(changed) + " default keys",
          "the preset counts its keys on " + Name(os) + ": " + (preset.empty() ? "" : Show(preset[0])));
  }
  Table({{"preset = \"chrome\"", "preset | changes 14 default keys"},
         {"omit_defaults = [\"focus\"]", "omits | turns off 1 default key"},
         {"[all]", ""},
         {"\"Mod+T\" = \"tab.new\"", "same - the same as the default"},
         {"\"Mod+L\" = \"command_bar.open\"", "replaces | was Focus Address Bar"}},
        Os::kMac, "above a preset");
}

// Keys side by side in { } are one line, and a value over several lines has its note at the first.
void SharedLines() {
  std::vector<KeyLineNote> notes = Describe("all = { \"Mod+T\" = \"tab.search\", \"Mod+Alt+9\" = \"page.find\", \"Mod+Alt+8\" = \"no.such\", \"Mod+F\" = \"\", \"Mod+Alt+7\" = \"tab.new\" }\n");
  Check(notes.size() == 1 && notes[0].kind == KeyLineKind::kReplaces && notes[0].changes_default && notes[0].warning &&
            notes[0].note == "was Open Command Bar; adds a key for Find in Page; was Find in Page; and 2 more",
        "several keys on one line: " + (notes.empty() ? "" : Show(notes[0])));
  // What a saved choice beats is not said to do anything, whatever else its line holds.
  const std::vector<SettingsKey> saved = {{"page.find", ParseKeyChord("Mod+Alt+0", Os::kMac).chord}, {"tab.new", ParseKeyChord("Mod+Alt+J", Os::kMac).chord}};
  const std::string wins = "page.find has its own key in Settings > Shortcuts, which wins; reset it there to use this line";
  notes = DescribeKeybindingLines("all = { \"Mod+T\" = \"tab.search\", \"Mod+Alt+9\" = \"page.find\" }\n", Os::kMac, kEntries, kWaits, saved);
  Check(notes.size() == 1 && Show(notes[0]) == "replaces | ! was Open Command Bar; " + wins, "a saved choice beats one key of the line: " + (notes.empty() ? "" : Show(notes[0])));
  notes = DescribeKeybindingLines("all = { \"Mod+G\" = \"page.find\", \"Mod+Alt+9\" = \"page.find\" }\n", Os::kMac, kEntries, kWaits, saved);
  Check(notes.size() == 1 && Show(notes[0]) == "overridden ! " + wins, "and both: " + (notes.empty() ? "" : Show(notes[0])));
  // The first key of sequences: it is chosen for all of them, and the default it would have taken is not lost to them.
  const std::vector<SettingsKey> first = {{"tab.new", ParseKeyChord("Mod+G", Os::kMac).chord}};
  notes = DescribeKeybindingLines("[all]\n\"Mod+G A\" = \"space.previous\"\n\"Mod+G B\" = \"space.next\"\n", Os::kMac, kEntries, kWaits, first);
  Check(notes.size() == 2 && Show(notes[0]) == "overridden ! \"Mod+G\" is tab.new in Settings > Shortcuts, which wins" && notes[1].note == notes[0].note,
        "a choice on a first key: " + (notes.empty() ? "" : Show(notes[0])));

  // A key after a value of several lines is at its own line.
  notes = Describe("all = { \"Mod+T\" = { command = \"\"\"\ntab.search\"\"\" }, \"Mod+F\" = \"\", \"Mod+K\" = \"tabb.new\" }\n");
  Check(notes.size() == 2 && notes[0].line == 1 && notes[0].note == "was Open Command Bar" && notes[1].line == 2 && notes[1].note.starts_with("was Find in Page; unknown command"),
        "keys below the line their table starts on: " + (notes.size() < 2 ? "" : Show(notes[0]) + " / " + Show(notes[1])));

  // A key of a table inside the table is not one of its keys.
  notes = Describe("all = { \"Mod+T\" = { \"Mod+F\" = \"\"\"\n\"\"\" }, \"Mod+F\" = \"\" }\n");
  Check(notes.size() == 2 && notes[0].line == 1 && notes[0].warning && notes[1].line == 2 && notes[1].note == "was Find in Page", "nor is the line of one inside it");

  notes = Describe("omit_defaults = [\n  \"splits\",\n]\n");
  Check(notes.size() == 1 && notes[0].line == 1 && notes[0].kind == KeyLineKind::kOmits, "a list over several lines");
  notes = Describe("[all.\"Mod+T\"]\ncommand = \"tab.search\"\n");
  Check(notes.size() == 1 && notes[0].line == 1 && notes[0].note == "was Open Command Bar", "a table of its own");
}

void Limits() {
  // The first ignored line has the reader's warning, and the ones after it say that they are ignored too.
  std::string text = "[all]\n";
  for (size_t i = 0; i < kMaxKeybindingLines + 3; ++i) text += "\"no key " + std::to_string(i) + "\" = \"tab.new\"\n";
  std::vector<KeyLineNote> notes = Describe(text);
  const size_t first = kMaxKeybindingLines + 2;
  Check(notes.size() == kMaxKeybindingLines + 3, "every line has a note, past the reader's 50 warnings");
  Check(At(notes, first - 1) && At(notes, first - 1)->note.find("is not a key") != std::string::npos, "the last line that is read");
  Check(At(notes, first) && At(notes, first)->note == "[all] has more than 1000 keys; the rest are ignored", "the first that is not");
  Check(At(notes, first + 1) && At(notes, first + 1)->kind == KeyLineKind::kSkipped && At(notes, first + 1)->warning &&
            At(notes, first + 1)->note == "ignored: there are more than 1000 keys in this section",
        "the one after it");

  text = "[all]\n";
  size_t made = 0;
  for (char a = 'A'; a <= 'Z'; ++a) {
    for (char b = 'A'; b <= 'E'; ++b, ++made) text += std::string("\"Mod+Alt+Shift+J ") + a + " " + b + "\" = \"tab.new\"\n";
  }
  Check(made > kMaxKeySequences + 2, "enough sequences");
  notes = Describe(text);
  Agree(text, Os::kMac, notes, "too many sequences");
  Check(At(notes, 101) && At(notes, 101)->kind == KeyLineKind::kAdds, "the hundredth sequence");
  Check(At(notes, 102) && At(notes, 102)->note == "there are more than 100 sequences; this one and the ones after it are ignored", "the first past the limit");
  Check(At(notes, 103) && At(notes, 103)->warning && At(notes, 103)->note == "ignored: there are more than 100 sequences", "the one after it");
}

void NotToml() {
  std::vector<KeyLineNote> notes = Describe("[all]\n\"Mod+T\" = \"tab.search\"\n\"Mod+F\" = \n\"Mod+G\" = \"\"\n");
  Check(notes.size() == 1 && notes[0].line == 3 && notes[0].kind == KeyLineKind::kError && notes[0].warning && !notes[0].changes_default &&
            notes[0].note.starts_with("column "),
        "a file that does not parse has one note, at the mistake: " + (notes.empty() ? "" : Show(notes[0])));
  Check(Describe("").empty(), "an empty file has none");
  const std::string first_line = "\"Mod+T\" = = 1\n";
  notes = Describe(first_line);
  const std::vector<KeyLineNote> marked = Describe("\xEF\xBB\xBF" + first_line);
  Check(notes.size() == 1 && marked == notes && notes[0].note.starts_with("column 11: "), "a byte order mark is no column: " + (marked.empty() ? "" : Show(marked[0])));
  notes = Describe("\xEF\xBB\xBF\xEF\xBB\xBF");
  Check(notes.size() == 1 && notes[0].note.starts_with("column 1: "), "but a second one is a mistake");
}

void SettingsWin() {
  const std::vector<SettingsKey> saved = {{"tab.search", ParseKeyChord("Mod+Alt+9", Os::kMac).chord}};
  const std::string text = "[all]\n\"Mod+T\" = \"tab.search\"\n\"Mod+Alt+9\" = \"page.find\"\n\"Mod+F\" = \"\"\n";
  const std::vector<KeyLineNote> notes = DescribeKeybindingLines(text, Os::kMac, kEntries, kWaits, saved);
  const std::vector<std::string> clashes = KeybindingsClashWarnings(ResolveKeybindings(text, Os::kMac, kEntries, kWaits), saved, Os::kMac);
  Check(clashes.size() == 2, "both lines clash");
  for (const std::string& clash : clashes) {
    const KeyLineNote* note = At(notes, static_cast<size_t>(std::stoul(clash.substr(5))));
    Check(note && note->kind == KeyLineKind::kOverridden && note->warning && !note->changes_default && note->note == clash.substr(clash.find(": ") + 2),
          "a saved choice wins: " + clash + " / " + (note ? Show(*note) : ""));
  }
  Check(At(notes, 4) && At(notes, 4)->changes_default, "and the other line is as it was");
}

// Files made of random lines, on every system: whatever is written, the notes and the reader agree.
void Random() {
  const std::vector<std::string> keys = {"Mod+T",   "mod+t",     "Mod+G",       "Mod+G A",  "Mod+G B",   "Mod+G A B", "Mod+F",    "Mod+F K",           "Mod+Alt+9",
                                         "Alt+Mod+9", "Mod+Alt+9 J", "mouse:4", "mouse:5",  "MOUSE:4",   "hold:Alt",  "hold:Cmd", "gesture:swipe3_up", "gesture:swipe3_left",
                                         "Mod+L",   "Mod+D",     "Mod+Shift+C", "Ctrl+Alt+Q", "Mod+Space", "Mod+F 1", "nonsense", "Mod+W",             "preset"};
  const std::vector<std::string> values = {"\"\"",          "\"tab.new\"",      "\"tab.search\"", "\"page.find\"",  "\"space.previous\"", "\"mode:focus\"",
                                           "\"user.board\"", "\"user.search\"", "\"no.such\"",    "3",              "{ command = \"page.find\", priority = \"website\" }",
                                           "{ command = \"tab.new\" }", "{ priority = \"both\" }", "\"mods.panel.sam.feeds\"", "\"page.find_next\""};
  const std::vector<std::string> tops = {"", "preset = \"chrome\"\n", "omit_defaults = [\"focus\"]\n", "preset = \"chrome\"\nomit_defaults = [\"tabs\", \"splits\"]\n"};
  unsigned seed = 1;
  auto next = [&seed](size_t below) {
    seed = seed * 1103515245u + 12345u;
    return static_cast<size_t>((seed >> 16) & 0x7FFFu) % below;
  };
  for (int round = 0; round < 120; ++round) {
    std::string text = tops[next(tops.size())];
    for (const char* section : {"all", "macos", "linux", "windows"}) {
      text += "[" + std::string(section) + "]\n";
      std::set<std::string> used;
      for (size_t i = next(9); i > 0; --i) {
        const std::string& key = keys[next(keys.size())];
        if (used.insert(key).second) text += "\"" + key + "\" = " + values[next(values.size())] + "\n";
      }
    }
    const int before = g_failures;
    for (Os os : kAllOs) Agree(text, os, Describe(text, os), "random file " + std::to_string(round));
    if (g_failures != before) {
      std::fprintf(stderr, "%s\n", text.c_str());
      return;
    }
  }
}

// ---- The page ----

KeybindingsPageFacts Good() {
  KeybindingsPageFacts facts;
  facts.loaded = facts.has_folder = true;
  facts.path = "~/.config/crescent/keybindings.toml";
  facts.read_at = "14:02";
  facts.state = FileState::kOk;
  return facts;
}

KeybindingsPage Page(const std::string& text, bool only_changes = false, KeybindingsPageFacts facts = Good()) {
  const ShownFile file = ShowFile(text);
  return BuildKeybindingsPage(facts, file, ShownNotes(Describe(text), file), only_changes);
}

void ThePage() {
  const std::string text = "[all]\n\"Mod+Alt+9\" = \"page.find\"\n\"Mod+T\" = \"tab.search\"\n\n\"Mod+K\" = \"tabb.new\"\n";
  KeybindingsPage page = Page(text);
  Check(page.heading == "~/.config/crescent/keybindings.toml · read 14:02" && page.message.empty() && page.more.empty(), "the heading");
  Check(page.filter && page.open_file && page.show_file && !page.open_folder, "what a file offers");
  Check(page.rows.size() == 5, "every line, and none after the last line end");
  if (page.rows.size() == 5) {
    Check(page.rows[1].mark == KeyLineMark::kNone && page.rows[2].mark == KeyLineMark::kChanges && page.rows[4].mark == KeyLineMark::kWarning, "the marks");
    Check(page.rows[1].spoken == "Line 2: \"Mod+Alt+9\" = \"page.find\"; adds a key for Find in Page", "a row as it is said: " + page.rows[1].spoken);
    Check(page.rows[2].spoken == "Line 3: changes a default. \"Mod+T\" = \"tab.search\"; was Open Command Bar", "a change: " + page.rows[2].spoken);
    Check(page.rows[3].spoken == "Line 4: empty", "an empty line: " + page.rows[3].spoken);
    Check(page.rows[4].spoken.starts_with("Line 5: warning. "), "a warning: " + page.rows[4].spoken);
  }
  page = Page(text, /*only_changes=*/true);
  Check(page.rows.size() == 2 && page.rows[0].number == 3 && page.rows[1].number == 5, "only the changes and the warnings");
  page = Page("# nothing\n", /*only_changes=*/true);
  Check(page.rows.empty() && page.message == "No line here changes a default key." && page.filter, "no change: the switch stays, to go back");
  Check(Page("").message == "keybindings.toml is empty.", "an empty file");

  // A file that is there and cannot be read as TOML.
  KeybindingsPageFacts facts = Good();
  const std::string broken = "[all]\n\"Mod+T\" = \n";
  facts.state = FileState::kError;
  facts.error = Error{2, 11, 17, "a value is missing"};
  facts.older_in_use = true;
  page = Page(broken, false, facts);
  Check(page.message == "line 2, column 11: a value is missing; the keys from the last version that could be read are still used", "the mistake first: " + page.message);
  Check(page.rows.size() == 2 && page.rows[1].mark == KeyLineMark::kWarning && page.open_file, "and its line is marked");
  facts.older_in_use = false;
  Check(Page(broken, false, facts).message.ends_with("; none of its keys are used"), "no version could be read yet");
  // The mistake may be after the last line end: the last line is marked.
  const ShownFile open = ShowFile("[all]\n\"Mod+T\" = [\n");
  std::vector<KeyLineNote> notes = ShownNotes({KeyLineNote{3, KeyLineKind::kError, "column 1: x", false, true}}, open);
  Check(notes.size() == 1 && notes[0].line == 2, "a mistake at the end of the file");

  facts = Good();
  facts.state = FileState::kMissing;
  page = Page("", false, facts);
  Check(page.message == "No keybindings.toml yet. A change in the Shortcuts tab creates it." && page.open_folder && !page.open_file && !page.show_file && !page.filter,
        "no file");
  facts.cannot_save = "Can't save: your config folder is read-only.";
  Check(Page("", false, facts).message == "No keybindings.toml yet. Can't save: your config folder is read-only.", "no file, and nothing would make it");
  facts = Good();
  facts.state = FileState::kUnreadable;
  page = Page("", false, facts);
  Check(!page.message.empty() && page.rows.empty() && page.show_file && !page.open_file, "a file that cannot be read");
  facts.state = FileState::kTooLarge;
  Check(Page("", false, facts).open_file, "a file that is too large");
  facts.loaded = false;
  page = Page("", false, facts);
  Check(page.message == "Reading keybindings.toml…" && !page.open_file && !page.open_folder, "before the first read");
  facts.safe_mode = true;
  page = Page(text, false, facts);
  Check(page.rows.empty() && page.open_folder && page.message.find("safe mode") != std::string::npos, "safe mode reads nothing");
  facts = Good();
  facts.has_folder = false;
  page = Page(text, false, facts);
  Check(page.rows.empty() && !page.open_folder && !page.open_file, "no folder");
}

void OddText() {
  // Controls, marks that turn the reading order, a lone byte of UTF-8 and a tab: none reaches the page.
  const std::string odd = "a\x01" "b\x7F" "c\xC2\x85" "d\xE2\x80\xAE" "e\xE2\x81\xA6" "f\xD8\x9C" "g\xE2\x80\xA8" "h\ti\rj\xFF" "k\xC2";
  const std::string shown = ShowFileLine(odd, 400);
  Check(shown == "a b c d e f g h i j\xEF\xBF\xBDk\xEF\xBF\xBD", "odd characters: " + shown);
  Check(ShowFileLine("שלום é 漢", 400) == "שלום é 漢", "words stay");
  // A cut is at a character's end.
  Check(ShowFileLine("漢漢漢", 4) == "漢漢…" && ShowFileLine("abcd", 4) == "abcd" && ShowFileLine("abcde", 4) == "abcd…", "the cut");
  const ShownFile file = ShowFile("\xEF\xBB\xBFone\r\ntwo\r\n");
  Check(file.lines == std::vector<std::string>({"one", "two"}) && file.more == 0, "a Windows file");
  // A chord with such a mark in it is quoted by a warning: the page's note has none of it.
  const KeybindingsPage page = Page("[all]\n\"Mod+\xE2\x80\xAE" "T\" = \"tab.new\"\n");
  Check(page.rows.size() == 2 && !page.rows[1].note.empty() && page.rows[1].note.find("\xE2\x80\xAE") == std::string::npos &&
            page.rows[1].spoken.find("\xE2\x80\xAE") == std::string::npos,
        "nor by its warning");

  const KeybindingsPage wide = Page("[all]\n\"Mod+Alt+9\" = \"" + std::string(100000, 'x') + "\"\n");
  Check(wide.rows.size() == 2 && wide.rows[1].text.size() < kMaxShownLineBytes + 8 && wide.rows[1].note.size() < kMaxShownNoteBytes + 8, "a line of 100,000 characters");

  std::string many;
  for (size_t i = 0; i < kMaxShownFileLines + 340; ++i) many += "# " + std::to_string(i) + "\n";
  KeybindingsPage cut = Page(many);
  Check(cut.rows.size() == kMaxShownFileLines && cut.more == "… 340 more lines. Open the file to see them.", "the cut at 2,000 lines: " + cut.more);
  many = std::string(kMaxShownFileLines + 1, '\n');
  Check(Page(many).more == "… 1 more line. Open the file to see it.", "one more line");
  many += "x";  // not TOML, below the cut
  const ShownFile below = ShowFile(many);
  Check(ShownNotes(Describe(many), below).empty(), "a note below the cut is not moved up");
  // A megabyte of keys, and one of line ends.
  std::string keys = "[all]\n";
  for (size_t i = 0; keys.size() < (1u << 20) - 40; ++i) keys += "\"k" + std::to_string(i) + "\" = \"\"\n";
  Check(Page(keys).rows.size() == kMaxShownFileLines, "a megabyte of keys");
  Check(Page(std::string(1u << 20, '\n')).rows.size() == kMaxShownFileLines, "a megabyte of empty lines");
}

void KeepsItsPlace() {
  const std::vector<KeybindingsPageRow> all = Page("a\nb\nc\nd\n").rows;
  Check(RowForLine(all, 3) == 2 && RowForLine(all, 9) == 3 && RowForLine(all, 0) == 0 && RowForLine({}, 5) == 0, "the row of a line");
  std::vector<KeybindingsPageRow> some = all;
  some.erase(some.begin() + 1, some.begin() + 3);  // lines 1 and 4
  Check(RowForLine(some, 2) == 1 && RowForLine(some, 4) == 1, "a line that is not shown gives its place to the next");
}

}  // namespace

int main() {
  EachKind();
  SectionsAndTriggers();
  ElsewhereOnly();
  TopOfTheFile();
  SharedLines();
  Limits();
  NotToml();
  SettingsWin();
  Random();
  ThePage();
  OddText();
  KeepsItsPlace();
  if (g_failures) return 1;
  std::printf("%d checks\n", g_checks);
  return 0;
}
