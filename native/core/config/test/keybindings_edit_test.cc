// Copyright 2026 Crescent Authors. MIT License.
// Tests for Settings > Shortcuts' edits of keybindings.toml (keybindings_edit.h): the keys in effect and where they come from, recording a key, choosing who
// gets it, Reset, the clash check, and the one-time move of the choices Settings saved before. Where a file already exists the new text is compared byte for
// byte.
#include <algorithm>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "native/core/config/command_registry.h"
#include "native/core/config/keybindings_edit.h"
#include "native/core/config/loader.h"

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

void CheckText(const std::string& got, const std::string& want, const std::string& what) {
  ++g_checks;
  if (got != want) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s\n--- got\n%s--- want\n%s---\n", what.c_str(), got.c_str(), want.c_str());
  }
}

const std::vector<std::string> kEntries = {"user.board"};
constexpr Os kAllOs[] = {Os::kMac, Os::kLinux, Os::kWindows};
using Kind = KeybindingsChange::Kind;

KeyChord Chord(std::string_view text, Os os = Os::kMac) {
  const ParsedChord parsed = ParseKeyChord(text, os);
  Check(parsed.chord.has_value(), "test chord " + std::string(text));
  return parsed.chord.value_or(KeyChord());
}

KeybindingsChange Record(std::string id, std::optional<std::string_view> chord, std::optional<CommandPriority> priority = std::nullopt, Os os = Os::kMac) {
  KeybindingsChange change;
  change.kind = Kind::kRecord;
  change.id = std::move(id);
  if (chord) change.chord = Chord(*chord, os);
  change.priority = priority;
  return change;
}

KeybindingsChange Reset(std::string id) {
  KeybindingsChange change;
  change.kind = Kind::kReset;
  change.id = std::move(id);
  return change;
}

KeybindingsChange Move(std::vector<SavedKey> saved) {
  KeybindingsChange change;
  change.saved = std::move(saved);
  return change;
}

KeybindingsChanged Apply(const std::optional<std::string>& text, const KeybindingsChange& change, Os os = Os::kMac) {
  return ChangeKeybindings(text, os, kEntries, change);
}

// The new text, or the old one when nothing changed; a refusal fails the test.
std::string Applied(const std::string& text, const KeybindingsChange& change, const std::string& what, Os os = Os::kMac) {
  const KeybindingsChanged result = Apply(text, change, os);
  Check(result.ok, what + ": " + result.problem);
  return result.changed ? result.text : text;
}

KeybindingsResolved Resolve(std::string_view text, Os os = Os::kMac) { return ResolveKeybindings(text, os, kEntries); }

// "Mod+T:default Mod+K:file"
std::string Keys(std::string_view text, std::string_view id, Os os = Os::kMac) {
  std::string out;
  for (const CommandKey& key : KeysInEffect(Resolve(text, os), os, id)) {
    if (!out.empty()) out += ' ';
    out += KeyChordText(key.chord, os);
    out += key.origin == KeyOrigin::kFile ? ":file" : key.origin == KeyOrigin::kPreset ? ":preset" : ":default";
  }
  return out;
}

const std::string kHeader = NewFileHeader(kKeybindingsFileName);

void InEffect() {
  Check(Keys("", "command_bar.open") == "Mod+T:default", "a shipped key");
  Check(Keys("", "page.back") == "Mod+BracketLeft:default Mod+Left:default", "two shipped keys, the shown one first");
  Check(Keys("", "history.open", Os::kLinux) == "Mod+H:default", "each system's own");
  Check(Keys("[all]\n\"Mod+K\" = \"page.find\"\n", "page.find") == "Mod+K:file Mod+F:default", "the file's key is the one shown");
  Check(Keys("[all]\n\"Mod+F\" = \"\"\n", "page.find").empty(), "turned off");
  Check(Keys("preset = \"chrome\"\n", "address_bar.focus") == "Mod+L:preset", "a preset's key");
  Check(Keys("preset = \"chrome\"\n", "command_bar.open_current_url").empty(), "and what it took");
  Check(Keys("omit_defaults = [\"page\"]\n", "page.find").empty(), "a group switched off");
  Check(Keys("[all]\n\"Mod+Q\" = \"history.open\"\n\"Fn+K\" = \"history.open\"\n", "history.open") == "Mod+Q:file Fn+K:file Mod+Y:default",
        "keys Settings can't record");
  Check(Keys("", "split.add_left").empty() && Keys("[all]\n\"Mod+Alt+1\" = \"user.board\"\n", "user.board") == "Mod+Alt+1:file", "actions and entries");
  Check(HolderOfKey(Resolve(""), Os::kMac, Chord("Mod+F")) == "page.find", "a shipped key's holder");
  Check(HolderOfKey(Resolve("[all]\n\"Mod+F\" = \"\"\n"), Os::kMac, Chord("Mod+F")) == "", "turned off holds nothing");
  Check(!HolderOfKey(Resolve(""), Os::kMac, Chord("Mod+Alt+9")), "a free key");
}

void Recording() {
  // No file: the header, this system's section, the new key and the shipped key given up.
  const KeybindingsChanged made = Apply(std::nullopt, Record("command_bar.open", "Mod+K"));
  Check(made.ok && made.changed, "record without a file: " + made.problem);
  CheckText(made.text, kHeader + "[macos]\n\"Mod+K\" = \"command_bar.open\"\n\"Mod+T\" = \"\"\n", "the new file");
  Check(Keys(made.text, "command_bar.open") == "Mod+K:file", "the one key");
  Check(Apply(std::nullopt, Record("history.open", "Mod+Y", std::nullopt, Os::kLinux), Os::kLinux).text ==
            kHeader + "[linux]\n\"Mod+Y\" = \"history.open\"\n\"Mod+H\" = \"\"\n",
        "Linux writes its own section");
  Check(Apply(std::nullopt, Record("history.open", "Mod+Y", std::nullopt, Os::kWindows), Os::kWindows).text.find("[windows]\n\"Mod+Y\"") != std::string::npos,
        "so does Windows");
  Check(Apply(std::nullopt, Record("history.open", "Ctrl+Alt+Shift+K")).text.find("\"Ctrl+Alt+Shift+K\"") != std::string::npos, "Ctrl stays Ctrl on macOS");

  // A priority is on the same line.
  CheckText(Apply(std::nullopt, Record("page.find", "Mod+Alt+9", CommandPriority::kWebsite)).text,
            kHeader + "[macos]\n\"Mod+Alt+9\" = { command = \"page.find\", priority = \"website\" }\n\"Mod+F\" = \"\"\n", "record with a priority");

  // Comments and other people's lines stay byte for byte; a command with two shipped keys gets two "" lines.
  const std::string mine =
      "# my keys\r\n"
      "preset = \"arc\"   # keep\r\n"
      "\r\n"
      "[all]\r\n"
      "\"Mod+Alt+7\" = \"history.open\" # everywhere\r\n"
      "\r\n"
      "[macos]\r\n"
      "  \"Mod+Alt+8\"   =   \"page.back\"   # my back key\r\n"
      "  \"Mod+Alt+6\" = \"page.print\"\r\n"
      "\r\n"
      "[linux]\r\n"
      "\"Ctrl+Alt+K\" = \"page.back\"\r\n";
  const std::string recorded = Applied(mine, Record("page.back", "Mod+Alt+G"), "record over a line of the file");
  Check(recorded.find("# my keys\r\npreset = \"arc\"   # keep\r\n\r\n[all]\r\n\"Mod+Alt+7\" = \"history.open\" # everywhere\r\n\r\n[macos]\r\n") == 0,
        "everything above the section is as it was");
  CheckText(recorded.substr(recorded.find("[macos]")),
            "[macos]\r\n"
            "  # my back key\r\n"
            "  \"Mod+Alt+6\" = \"page.print\"\r\n"
            "  \"Mod+Alt+G\" = \"page.back\"\r\n"
            "  \"Mod+BracketLeft\" = \"\"\r\n"
            "  \"Mod+Left\" = \"\"\r\n"
            "\r\n"
            "[linux]\r\n"
            "\"Ctrl+Alt+K\" = \"page.back\"\r\n",
            "the removed line leaves its comment; other systems' lines stay");
  Check(Keys(recorded, "page.back") == "Mod+Alt+G:file", "one key now");

  // A hand-written line is changed where it is when it binds that exact key, whatever its spelling.
  const std::string spelled = "[macos]\n\"cmd+k\" = \"\" # off for now\n\"Mod+J\" = \"history.open\"\n";
  CheckText(Applied(spelled, Record("page.find", "Mod+K"), "the line of that key"),
            "[macos]\n\"cmd+k\" = \"page.find\" # off for now\n\"Mod+J\" = \"history.open\"\n\"Mod+F\" = \"\"\n", "edited in place");
  const std::string own = "[macos]\n\"Mod+K\" = \"page.find\"\n\"Mod+F\" = \"\"\n";
  CheckText(Applied(own, Record("page.find", "Mod+J"), "move a recorded key"), "[macos]\n\"Mod+F\" = \"\"\n\"Mod+J\" = \"page.find\"\n",
            "the old line goes, the shipped key stays off");
  // A line of the file that took another command's shipped key goes when its command moves away, and the key is that command's again.
  const std::string took = "[macos]\n\"Mod+F\" = \"history.open\"\n";
  const std::string back = Applied(took, Record("history.open", "Mod+J"), "give a borrowed key back");
  Check(Keys(back, "page.find") == "Mod+F:default" && Keys(back, "history.open") == "Mod+J:file", "Find has its key again");

  // [all] is never written: its lines are covered in this system's section.
  const std::string shared = "[all]\n\"Mod+Alt+9\" = \"page.find\"\n\"Mod+Alt+8\" = \"page.find\"\n";
  const std::string covered = Applied(shared, Record("page.find", "Mod+J"), "record over [all]");
  CheckText(covered, shared + "\n[macos]\n\"Mod+J\" = \"page.find\"\n\"Mod+Alt+9\" = \"\"\n\"Mod+Alt+8\" = \"\"\n\"Mod+F\" = \"\"\n", "[all] as it was");
  Check(Keys(covered, "page.find") == "Mod+J:file" && Keys(covered, "page.find", Os::kLinux) == "Mod+Alt+9:file Mod+Alt+8:file Mod+F:default",
        "only this computer changed");
  const std::string borrowed = "[all]\n\"Mod+F\" = \"history.open\"\n";
  CheckText(Applied(borrowed, Record("history.open", "Mod+J"), "cover a borrowed key"),
            borrowed + "\n[macos]\n\"Mod+J\" = \"history.open\"\n\"Mod+F\" = \"page.find\"\n\"Mod+Y\" = \"\"\n", "the cover says whose key it is");
  // A line of [all] for the recorded key is covered, not edited.
  const std::string all_key = "[all]\n\"Mod+J\" = \"\"\n";
  Check(Applied(all_key, Record("page.find", "Mod+J"), "a key [all] turns off").find("[all]\n\"Mod+J\" = \"\"\n\n[macos]\n\"Mod+J\" = \"page.find\"\n") == 0,
        "[all]'s line stays");

  // No key at all.
  CheckText(Apply(std::nullopt, Record("page.back", std::nullopt)).text, kHeader + "[macos]\n\"Mod+BracketLeft\" = \"\"\n\"Mod+Left\" = \"\"\n", "cleared");
  Check(!Apply(std::nullopt, Record("space.rename", std::nullopt)).changed, "nothing to clear writes nothing");
  // A preset's key is given up like a shipped one.
  const std::string chrome = Applied("preset = \"chrome\"\n", Record("address_bar.focus", "Mod+J"), "give up a preset's key");
  Check(chrome.find("\"Mod+L\" = \"\"\n") != std::string::npos && Keys(chrome, "address_bar.focus") == "Mod+J:file", "the preset's key is off");
  // An entry of commands.jsonc.
  Check(Keys(Applied("", Record("user.board", "Mod+J"), "an entry"), "user.board") == "Mod+J:file", "an entry gets a key");
  Check(!Apply(std::nullopt, Record("no.such", "Mod+J")).ok, "an unknown command");
}

void Clashes() {
  const std::string mine = "[all]\n\"Mod+J\" = \"history.open\"\n";
  KeybindingsChanged clash = Apply(mine, Record("page.find", "Mod+J"));
  Check(!clash.ok && !clash.changed && clash.text.empty() && clash.taken == TakenKey{Chord("Mod+J"), "history.open"}, "a clash with a file key");
  clash = Apply(std::nullopt, Record("page.find", "Mod+T"));
  Check(!clash.ok && clash.taken == TakenKey{Chord("Mod+T"), "command_bar.open"}, "a clash with a shipped key");
  clash = Apply("preset = \"chrome\"\n", Record("page.find", "Mod+L"));
  Check(!clash.ok && clash.taken == TakenKey{Chord("Mod+L"), "address_bar.focus"}, "a clash with a preset's key");
  // A shipped key the file turned off is free; so is one the file moved away from.
  const std::string off = "[all]\n\"Mod+T\" = \"\"\n";
  Check(Keys(Applied(off, Record("page.find", "Mod+T"), "a key turned off is free"), "page.find") == "Mod+T:file", "and it is taken");
  Check(Apply("preset = \"chrome\"\n", Record("page.find", "Mod+Shift+S")).ok, "so is one the preset turned off");
  Check(Apply("omit_defaults = [\"command_bar\"]\n", Record("page.find", "Mod+T")).ok, "and one of a group switched off");
  Check(Apply(std::nullopt, Record("page.find", "Mod+F")).ok, "a command's own key is no clash");

  KeybindingsChange editing = Record("page.find", "Mod+C");
  editing.system_keys = {Chord("Mod+C")};
  clash = Apply(std::nullopt, editing);
  Check(!clash.ok && clash.taken == TakenKey{Chord("Mod+C"), ""}, "a key of text editing");
  Check(Apply("[all]\n\"Mod+C\" = \"\"\n", editing).ok, "unless the file says something about it");
  const KeybindingsChanged reserved = Apply(std::nullopt, Record("page.find", "Mod+Space"));
  Check(!reserved.ok && reserved.problem.find("Spotlight") != std::string::npos, "a key the system keeps: " + reserved.problem);
}

void Priority() {
  KeybindingsChange change;
  change.kind = Kind::kPriority;
  change.id = "page.back";
  change.chord = Chord("Mod+BracketLeft");
  change.priority = CommandPriority::kBrowser;
  const std::string chosen = Applied("", change, "the priority of a shipped key");
  Check(chosen.find("\"Mod+BracketLeft\" = { command = \"page.back\", priority = \"browser\" }\n") != std::string::npos, "one line");
  Check(Keys(chosen, "page.back") == "Mod+BracketLeft:file Mod+Left:default", "the other key stays");
  change.priority = CommandPriority::kBoth;
  CheckText(Applied("[macos]\n\"Mod+BracketLeft\" = { command = \"page.back\", priority = \"browser\" } # why\n", change, "again"),
            "[macos]\n\"Mod+BracketLeft\" = { command = \"page.back\", priority = \"both\" } # why\n", "the same line");
  CheckText(Applied("[all]\n\"Mod+BracketLeft\" = \"page.back\"\n", change, "a line of [all]"),
            "[all]\n\"Mod+BracketLeft\" = \"page.back\"\n\n[macos]\n\"Mod+BracketLeft\" = { command = \"page.back\", priority = \"both\" }\n",
            "[all] stays");
  Check(!Apply("[all]\n\"Mod+BracketLeft\" = \"\"\n", change).ok, "a key that no longer runs the command");
}

void Resetting() {
  const std::string mine =
      "# top\n"
      "[all]\n"
      "\"Mod+Alt+9\" = \"page.find\"   # everywhere\n"
      "\"Mod+Alt+7\" = \"history.open\"\n"
      "\n"
      "[macos]\n"
      "# my find keys\n"
      "\"Mod+J\" = { command = \"page.find\", priority = \"website\" }\n"
      "\"Mod+F\" = \"\" # not this one\n"
      "\"Mod+Alt+5\" = \"\"\n"
      "\"Mod+Y\" = \"\"\n"
      "\n"
      "[linux]\n"
      "\"Ctrl+J\" = \"page.find\"\n"
      "\"Ctrl+F\" = \"\"\n";
  CheckText(Applied(mine, Reset("page.find"), "reset a command bound by hand"),
            "# top\n"
            "[all]\n"
            "\"Mod+Alt+9\" = \"page.find\"   # everywhere\n"
            "\"Mod+Alt+7\" = \"history.open\"\n"
            "\n"
            "[macos]\n"
            "# my find keys\n"
            "# not this one\n"
            "\"Mod+Alt+5\" = \"\"\n"
            "\"Mod+Y\" = \"\"\n"
            "\"Mod+Alt+9\" = \"\"\n"
            "\n"
            "[linux]\n"
            "\"Ctrl+J\" = \"page.find\"\n"
            "\"Ctrl+F\" = \"\"\n",
            "this computer's lines go and [all]'s key is turned off here; [all], every comment and every other line stay");
  Check(!Apply(std::nullopt, Reset("page.find")).changed && !Apply("# only a comment\n", Reset("page.find")).changed, "nothing to reset, nothing written");

  // Record then Reset leaves the lines that were there.
  const std::string shared = "[all]\n\"Mod+Alt+7\" = \"history.open\"\n";
  const std::string moved = Applied(shared, Record("page.find", "Mod+J"), "record");
  Check(Applied(moved, Reset("page.find"), "reset").find("page.find") == std::string::npos, "the recorded lines are gone");
  Check(Keys(Applied(moved, Reset("page.find"), "reset"), "page.find") == "Mod+F:default", "the shipped key is back");
  // A line that covers [all]'s binds another command here, so it stays.
  const std::string covering = "[all]\n\"Mod+F\" = \"history.open\"\n\n[macos]\n\"Mod+J\" = \"history.open\"\n\"Mod+F\" = \"page.find\"\n\"Mod+Y\" = \"\"\n";
  CheckText(Applied(covering, Reset("history.open"), "reset with covers"), "[all]\n\"Mod+F\" = \"history.open\"\n\n[macos]\n\"Mod+F\" = \"page.find\"\n", "the cover stays");
  // A line of [all] that this system's own line covers binds nothing here, and stays for the other computers.
  const std::string hidden = "[all]\n\"Mod+J\" = \"page.find\"\n[macos]\n\"Mod+J\" = \"history.open\"\n";
  CheckText(Applied(hidden, Reset("page.find"), "a covered line"), hidden, "left alone");

  // A shipped key another line has taken stays with that command, and Settings is told.
  const std::string taken = "[macos]\n\"Mod+F\" = \"history.open\"\n\"Mod+J\" = \"page.find\"\n";
  const KeybindingsChanged reset = Apply(taken, Reset("page.find"));
  Check(reset.ok && reset.text == "[macos]\n\"Mod+F\" = \"history.open\"\n" && reset.still_taken == std::vector<TakenKey>{{Chord("Mod+F"), "history.open"}},
        "Mod+F stays with History");
  // The preset's own moves are not reported.
  Check(Apply("preset = \"chrome\"\n", Reset("command_bar.open")).still_taken.empty(), "a preset is no line");

  KeybindingsChange all;
  all.kind = Kind::kResetAll;
  CheckText(Applied("preset = \"chrome\"\n[all]\n\"Mod+Alt+9\" = \"page.find\"\n\"Mod+Alt+1\" = \"user.board\"\n\"Mod+Alt+2\" = \"\"\n\"Mod+L\" = \"\"\n"
                    "[macos]\n\"Mod+J\" = \"split.add_left\" # left\n\"Mod+T\" = \"\"\n\"Mod+H\" = \"nonsense.command\"\n",
                    all, "reset all"),
            "preset = \"chrome\"\n[all]\n\"Mod+Alt+9\" = \"page.find\"\n\"Mod+Alt+1\" = \"user.board\"\n\"Mod+Alt+2\" = \"\"\n\"Mod+L\" = \"\"\n"
            "[macos]\n# left\n\"Mod+H\" = \"nonsense.command\"\n\"Mod+L\" = \"address_bar.focus\"\n\"Mod+Alt+9\" = \"\"\n",
            "this computer's lines of every command go and [all]'s are covered here; [all], your own entries, mistakes and the preset stay");
}

void Refusals() {
  const KeybindingsChanged broken = Apply("[all]\n\"Mod+K\" = \n", Record("page.find", "Mod+J"));
  Check(!broken.ok && !broken.changed && broken.text.empty() && broken.problem == "keybindings.toml has a mistake on line 2", "a mistake: " + broken.problem);
  Check(!Apply("[all]\n\"Mod+K\" = \n", Move({{"page.find", Chord("Mod+J"), CommandPriority::kBoth}})).ok, "nothing moves into a broken file");
  // A key written as a table of its own: the editor does not guess.
  const std::string table = "[macos.\"Mod+J\"]\ncommand = \"page.find\"\n";
  const KeybindingsChanged refused = Apply(table, Reset("page.find"));
  Check(!refused.ok && refused.text.empty() && refused.problem.find("edit the file") != std::string::npos, "a table per key: " + refused.problem);
  Check(!Apply("macos = 3\n", Record("page.find", "Mod+J")).ok, "a section that is no table");
}

void Moving() {
  const std::string mine =
      "# keys\n"
      "[all]\n"
      "\"Mod+Alt+9\" = \"history.open\" # mine\n"
      "[macos]\n"
      "\"Mod+Alt+8\" = \"\"\n";
  const std::vector<SavedKey> saved = {
      {"page.find", Chord("Mod+Alt+F"), CommandPriority::kBoth},
      {"command_bar.open", Chord("Mod+L"), CommandPriority::kBrowser},  // swapped with the next one
      {"command_bar.open_current_url", Chord("Mod+T"), CommandPriority::kBrowser},
      {"page.back", std::nullopt, CommandPriority::kWebsite},           // left without a key
      {"page.print", Chord("Mod+Alt+9"), CommandPriority::kBrowser},    // the file has a line for it
      {"page.reload", Chord("Mod+Alt+8"), CommandPriority::kBrowser},   // and for this one
  };
  const KeybindingsChanged moved = Apply(mine, Move(saved));
  Check(moved.ok && moved.changed, "the move: " + moved.problem);
  CheckText(moved.text,
            mine +
                "# Moved from Settings › Shortcuts\n"
                "\"Mod+L\" = { command = \"command_bar.open\", priority = \"browser\" }\n"
                "\"Mod+T\" = { command = \"command_bar.open_current_url\", priority = \"browser\" }\n"
                "\"Mod+Alt+F\" = { command = \"page.find\", priority = \"both\" }\n"
                "\"Mod+BracketLeft\" = \"\"\n"
                "\"Mod+Left\" = \"\"\n"
                "\"Mod+F\" = \"\"\n",
            "keys, priorities and \"\" lines in this system's section");
  Check(moved.skipped.size() == 2 && moved.skipped[0].find("Mod+Alt+9") != std::string::npos && moved.skipped[0].find("page.print") != std::string::npos &&
            moved.skipped[1].find("page.reload") != std::string::npos,
        "the two the file already has a line for are listed");
  Check(Keys(moved.text, "page.print") == "Mod+P:default" && Keys(moved.text, "page.reload") == "Mod+R:default", "and their commands keep their keys");
  Check(Keys(moved.text, "command_bar.open") == "Mod+L:file" && Keys(moved.text, "command_bar.open_current_url") == "Mod+T:file", "swapped keys");
  Check(Keys(moved.text, "page.find") == "Mod+Alt+F:file" && Keys(moved.text, "page.back").empty(), "replaced and cleared");
  const KeybindingsChanged again = Apply(moved.text, Move(saved));
  Check(again.ok && !again.changed && again.skipped.size() == 2, "a file that already says every choice is not written");

  Check(Apply(std::nullopt, Move({{"space.rename", std::nullopt, CommandPriority::kBrowser}})).changed == false, "nothing to write makes no file");
  Check(Apply(std::nullopt, Move({{"page.find", Chord("Mod+J"), CommandPriority::kWebsite}})).text ==
            kHeader + "[macos]\n# Moved from Settings › Shortcuts\n\"Mod+J\" = { command = \"page.find\", priority = \"website\" }\n\"Mod+F\" = \"\"\n",
        "into a new file");
  const KeybindingsChanged same = Apply("[all]\n\"Mod+J\" = \"page.find\"\n", Move({{"page.find", Chord("Mod+J"), CommandPriority::kWebsite}}));
  Check(same.ok && same.text == "[all]\n\"Mod+J\" = \"page.find\"\n\n[macos]\n# Moved from Settings › Shortcuts\n\"Mod+F\" = \"\"\n" && same.skipped.size() == 1,
        "the file's line already says it: its priority stays, the shipped key goes");
  const KeybindingsChanged reserved = Apply(std::nullopt, Move({{"page.find", Chord("Mod+Shift+3"), CommandPriority::kBrowser}}));
  Check(reserved.ok && !reserved.changed && reserved.skipped.size() == 1, "a key the system keeps is not moved, and the command keeps its own");

  // The comment is a note for the person: nothing reads it, wherever it stands.
  const std::vector<SavedKey> one = {{"page.find", Chord("Mod+Alt+F"), CommandPriority::kBrowser}};
  for (const std::string section : {"all", "macos", "linux"}) {
    const std::string noted = "[" + section + "]\n# Moved from Settings › Shortcuts\n\"Mod+Alt+9\" = \"history.open\"\n";
    const KeybindingsChanged written = Apply(noted, Move(one));
    Check(written.ok && written.changed && Keys(written.text, "page.find") == "Mod+Alt+F:file", "a mark in [" + section + "] stops nothing: " + written.problem);
  }
  Check(Applied(Apply(std::nullopt, Move(one)).text, Reset("page.find"), "reset after the move").find("# Moved from Settings › Shortcuts") != std::string::npos,
        "a Reset keeps the comment");
  // CRLF files get the mark with their own line ends.
  Check(Apply("[macos]\r\n\"Mod+Alt+9\" = \"history.open\"\r\n", Move(one)).text.find("\r\n# Moved from Settings › Shortcuts\r\n\"Mod+Alt+F\"") !=
            std::string::npos,
        "CRLF");
  // Choices the browser could not read are listed with the others.
  KeybindingsChange unreadable = Move(one);
  unreadable.left_out = {"one that could not be read"};
  const KeybindingsChanged listed = Apply(std::nullopt, unreadable);
  Check(listed.ok && listed.changed && listed.skipped == std::vector<std::string>{"one that could not be read"}, "left out");
  unreadable.saved.clear();
  const KeybindingsChanged only = Apply(std::nullopt, unreadable);
  Check(only.ok && !only.changed && only.skipped.size() == 1, "nothing readable writes nothing");
}

// Reset never deletes a shared line or another command's line (review of PR 4, BLOCK 1).
void ResetKeepsOtherLines() {
  // [all] gives History Mod+F; this computer's own line gives it to Find, website first.
  const std::string mine = "[all]\n\"Mod+F\" = \"history.open\"\n\n[macos]\n\"Mod+F\" = { command = \"page.find\", priority = \"website\" } # pages\n";
  const KeybindingsChanged history = Apply(mine, Reset("history.open"));
  Check(history.ok && !history.changed, "Reset of History keeps Find's line and its priority: " + history.text + history.problem);
  const std::string find = Applied(mine, Reset("page.find"), "reset Find there");
  CheckText(find, "[all]\n\"Mod+F\" = \"history.open\"\n\n[macos]\n\"Mod+F\" = \"page.find\" # pages\n", "Find goes back to its own priority, History stays as it was");
  Check(Keys(find, "history.open") == Keys(mine, "history.open"), "History did not move");

  // With the chrome preset Mod+L is the address bar's, so its "" line is the address bar's too.
  const std::string chrome = "preset = \"chrome\"\n[macos]\n\"Mod+L\" = \"\"\n";
  Check(!Apply(chrome, Reset("command_bar.open_current_url")).changed, "not the Command Bar's line under chrome");
  CheckText(Applied(chrome, Reset("address_bar.focus"), "the preset's owner"), "preset = \"chrome\"\n[macos]\n", "removes it");

  // [all] turns a shipped key off, or gives it another priority: this computer's section says otherwise.
  CheckText(Applied("[all]\n\"Mod+F\" = \"\" # never\n", Reset("page.find"), "a key [all] turns off"),
            "[all]\n\"Mod+F\" = \"\" # never\n\n[macos]\n\"Mod+F\" = \"page.find\"\n", "turned on here");
  CheckText(Applied("[all]\n\"Mod+F\" = { command = \"page.find\", priority = \"website\" }\n", Reset("page.find"), "a priority from [all]"),
            "[all]\n\"Mod+F\" = { command = \"page.find\", priority = \"website\" }\n\n[macos]\n\"Mod+F\" = \"page.find\"\n", "the usual priority here");
  // This computer's "" kept [all] from giving the key to another command: the line stays one for this command's key.
  CheckText(Applied("[all]\n\"Mod+F\" = \"history.open\"\n[macos]\n\"Mod+F\" = \"\"\n", Reset("page.find"), "an off line over [all]"),
            "[all]\n\"Mod+F\" = \"history.open\"\n[macos]\n\"Mod+F\" = \"page.find\"\n", "changed where it is");
  // Another command's line for the same key, in either spelling, stays.
  const KeybindingsChanged spelled = Apply("[macos]\n\"Mod+J\" = \"page.find\"\n\"cmd+j\" = \"history.open\" # mine\n", Reset("page.find"));
  CheckText(spelled.text, "[macos]\n\"Mod+J\" = \"\"\n\"cmd+j\" = \"history.open\" # mine\n", "Find's spelling turns the key off; the other stays ignored");
}

// Recording never rewrites or removes another command's line, nor an inline table (BLOCK 3).
void RecordKeepsOtherLines() {
  const std::string two = "[macos]\n\"Mod+J\" = \"page.find\"\n\"cmd+j\" = \"history.open\" # mine\n";
  CheckText(Applied(two, Record("page.find", "Mod+K"), "two spellings"),
            "[macos]\n\"Mod+J\" = \"\"\n\"cmd+j\" = \"history.open\" # mine\n\"Mod+K\" = \"page.find\"\n\"Mod+F\" = \"\"\n", "History's line stays");
  const std::string gone = "[macos]\n\"cmd+k\" = \"user.gone\" # later\n";
  const KeybindingsChanged named = Apply(gone, Record("page.find", "Mod+K"));
  Check(!named.ok && named.taken == TakenKey{Chord("Mod+K"), "user.gone"}, "a line for the key that names another command is a clash");
  const KeybindingsChanged shipped = Apply("[macos]\n\"Mod+F\" = \"user.gone\"\n", Record("page.find", "Mod+J"));
  Check(!shipped.ok && shipped.text.empty() && shipped.problem.find("another command's line") != std::string::npos,
        "a shipped key can't be turned off over another command's line: " + shipped.problem);

  const std::string inline_table = "macos = { \"Mod+Alt+8\"   =   \"history.open\" } # mine\n";
  const std::string why = "Settings can't change keys written as an inline table in keybindings.toml; write them as a [macos] section";
  const KeybindingsChanged recorded = Apply(inline_table, Record("page.find", "Mod+J"));
  Check(!recorded.ok && recorded.text.empty() && recorded.problem == why, "an inline table: " + recorded.problem);
  Check(Apply(inline_table, Reset("history.open")).problem == why, "nor does Reset write it again");
  Check(Apply(inline_table, Move({{"page.find", Chord("Mod+J"), CommandPriority::kBrowser}})).problem == why, "nor the move");
  Check(Apply(inline_table, Reset("page.find")).ok && !Apply(inline_table, Reset("page.find")).changed, "nothing to change is no refusal");
  Check(Apply("linux = { \"Ctrl+J\" = \"page.find\" }\n", Record("page.find", "Mod+J")).ok, "another system's inline table is no concern");
}

// Nothing is written that would not take effect: a section at its limit of lines (MAJOR 4).
void SectionLimit() {
  std::string full = "[macos]\n";
  for (size_t i = 0; i < kMaxKeybindingLines; ++i) full += "\"unused" + std::to_string(i) + "\" = \"\"\n";
  const std::string why = "Settings can't make this change in keybindings.toml; edit the file";
  Check(Apply(full, Record("page.find", "Mod+J")).problem == why, "record");
  KeybindingsChange priority;
  priority.kind = Kind::kPriority;
  priority.id = "page.back";
  priority.chord = Chord("Mod+BracketLeft");
  priority.priority = CommandPriority::kBoth;
  Check(Apply(full, priority).problem == why, "priority");
  Check(Apply("[all]\n\"Mod+F\" = \"\"\n" + full, Reset("page.find")).problem == why, "reset");
  KeybindingsChange all;
  all.kind = Kind::kResetAll;
  Check(Apply("[all]\n\"Mod+Alt+9\" = \"page.find\"\n" + full, all).problem == why, "reset all");
  const KeybindingsChanged moved = Apply(full, Move({{"page.find", Chord("Mod+J"), CommandPriority::kBrowser}}));
  Check(!moved.ok && moved.text.empty() && moved.problem == why, "the move");
}

// A line the browser does not take as a binding is the person's alone: kept by Reset and Reset All, and a change that would need it is refused (second review,
// BLOCK 1).
void LinesNotTaken() {
  const std::string why = "Settings can't make this change in keybindings.toml; edit the file";
  KeybindingsChange all;
  all.kind = Kind::kResetAll;
  const std::string odd =
      "[macos]\n"
      "\"Mod+J\" = { command = \"page.find\", when = [\n"
      "  \"reading\", # only then\n"
      "] } # mine\n";
  Check(!Resolve(odd).warnings.empty() && Keys(odd, "page.find") == "Mod+F:default", "the browser does not take it");
  for (const KeybindingsChange& change : {Reset("page.find"), all}) {
    const KeybindingsChanged result = Apply(odd, change);
    Check(result.ok && !result.changed, "Reset keeps it: " + result.text + result.problem);
  }
  const std::string beside = odd + "\"Mod+Alt+9\" = \"page.find\"\n";
  CheckText(Applied(beside, Reset("page.find"), "beside a good line"), odd, "only the good line goes");
  // Recording its key, or one that needs its line, writes nothing.
  Check(Apply(odd, Record("page.find", "Mod+J")).problem == why, "record on its key: " + Apply(odd, Record("page.find", "Mod+J")).problem);
  Check(Apply("[all]\n\"Mod+F\" = \"\"\n[macos]\n\"Mod+F\" = { command = \"page.find\", when = 1 }\n", Reset("page.find")).problem == why,
        "a Reset that needs its key");
  Check(Apply("[macos]\n\"Mod+F\" = [1, 2]\n", Record("page.find", "Mod+J")).problem == why, "a shipped key it holds can't be turned off");
  // Other wrong lines of the same command stay too: a key the system keeps, a priority that does not exist.
  const std::string wrong = "[macos]\n\"Mod+Space\" = \"page.find\"\n\"Mod+Alt+7\" = { command = \"page.find\", priority = \"first\" }\n";
  Check(Apply(wrong, Reset("page.find")).ok && !Apply(wrong, Reset("page.find")).changed, "reserved and mistaken lines stay");
}

// A key [all] adds is turned off here, not handed to the command that ships with it; every spelling of a chord counts in a clash (second review, MAJOR 5).
void SharedKeysAndSpellings() {
  const std::string shared = "[all]\n\"Mod+Y\" = \"page.find\" # find, not history\n";
  const std::string reset = Applied(shared, Reset("page.find"), "reset a key [all] adds");
  CheckText(reset, shared + "\n[macos]\n\"Mod+Y\" = \"\"\n", "turned off on this computer");
  Check(Keys(reset, "history.open") == Keys(shared, "history.open") && Keys(reset, "page.find") == "Mod+F:default", "History's keys did not change");
  CheckText(Applied(shared + "[macos]\n\"Mod+Y\" = \"page.find\"\n", Reset("page.find"), "and bound here too"), shared + "[macos]\n\"Mod+Y\" = \"\"\n",
            "the line in place says it");

  for (const std::string& file : {std::string("[macos]\n\"Mod+J\" = \"\"\n\"cmd+j\" = \"history.open\"\n"),
                                  std::string("[macos]\n\"Cmd+J\" = \"\"\n\"cmd+j\" = \"history.open\"\n"),
                                  std::string("[all]\n\"cmd+j\" = \"history.open\"\n"),
                                  std::string("[all]\n\"Mod+J\" = \"\"\n[macos]\n\"CMD+J\" = \"history.open\"\n")}) {
    const KeybindingsChanged clash = Apply(file, Record("page.find", "Mod+J"));
    Check(!clash.ok && !clash.changed && clash.taken == TakenKey{Chord("Mod+J"), "history.open"}, "another spelling is a clash: " + file + clash.problem);
  }
  // Turned off here, [all]'s line for another command takes no effect: the key is free.
  Check(Apply("[all]\n\"cmd+j\" = \"history.open\"\n[macos]\n\"Mod+J\" = \"\"\n", Record("page.find", "Mod+J")).ok, "free where it is turned off");
  // A key that already runs the command stays its own, whatever a later spelling says.
  Check(Apply("[macos]\n\"Mod+J\" = \"page.find\"\n\"cmd+j\" = \"history.open\"\n", Record("page.find", "Mod+J")).ok, "its own key");
}

// A line that repeats a key in another spelling is ignored by the browser, so it is the person's alone (third review, BLOCK 1).
void IgnoredAlias() {
  const std::string other = "[macos]\n\"Mod+J\" = \"history.open\"\n\"cmd+j\" = \"page.find\"\n";
  const KeybindingsChanged reset = Apply(other, Reset("page.find"));
  Check(reset.ok && !reset.changed, "Reset Find leaves a file whose only line for it is ignored, byte for byte: " + reset.text + reset.problem);

  const std::string old = "\"cmd+j\" = \"page.find\" # old\n";
  const std::string twice = "[macos]\n\"Mod+J\" = \"page.find\"\n" + old;
  const std::string recorded = Applied(twice, Record("page.find", "Mod+Alt+G"), "record over a repeated key");
  Check(recorded.starts_with("[macos]\n\"Mod+J\" = \"\"\n" + old), "the line in use says the key is off; the ignored one stays ignored: " + recorded);
  Check(Keys(recorded, "page.find") == "Mod+Alt+G:file", "one key: " + Keys(recorded, "page.find"));
  const std::string back = Applied(twice, Reset("page.find"), "reset over a repeated key");
  CheckText(back, "[macos]\n\"Mod+J\" = \"\"\n" + old, "likewise by Reset");
}

// Removing a line never lets another command have the key: not by an ignored spelling behind it, not by [all] (fourth review, MAJOR 2).
void NothingElseGains() {
  KeybindingsChange all;
  all.kind = Kind::kResetAll;
  KeybindingsChange clear = Record("page.find", std::nullopt);
  const std::string ignored = "\"cmd+j\" = \"history.open\" # old\n";
  const std::string twice = "[macos]\n\"Mod+J\" = \"page.find\"\n" + ignored;
  const std::string shared = "[all]\n\"Mod+J\" = \"history.open\"\n";
  const std::string covered = shared + "[macos]\n\"Mod+J\" = \"page.find\"\n";
  for (const auto& [file, off] : {std::pair(twice, "[macos]\n\"Mod+J\" = \"\"\n" + ignored), std::pair(covered, shared + "[macos]\n\"Mod+J\" = \"\"\n")}) {
    const std::string history = Keys(file, "history.open");
    CheckText(Applied(file, Reset("page.find"), "reset"), off, "Reset turns the key off where it is");
    CheckText(Applied(file, clear, "clear"), off + "\"Mod+F\" = \"\"\n", "so does taking every key from Find");
    for (const KeybindingsChange& change : {Reset("page.find"), Record("page.find", "Mod+Alt+G"), clear, all}) {
      const std::string after = Applied(file, change, "an edit beside an ignored line");
      Check(Keys(after, "history.open") == history, "History's keys are as they were: " + Keys(after, "history.open") + " in " + after);
    }
  }
  // A shipped key goes back to the command it ships with, never to the ignored line's command or [all]'s.
  const std::string borrowed = "[macos]\n\"Mod+F\" = \"page.print\"\n\"cmd+f\" = \"history.open\"\n";
  for (const KeybindingsChange& change : {Reset("page.print"), Record("page.print", "Mod+Alt+G"), all}) {
    const std::string after = Applied(borrowed, change, "a borrowed key with an ignored line behind it");
    Check(Keys(after, "history.open") == Keys(borrowed, "history.open") && Keys(after, "page.find") == "Mod+F:file",
          "Find has its own key back and History gains nothing: " + after);
    Check(after.find("\"cmd+f\" = \"history.open\"\n") != std::string::npos, "the ignored line is as it was");
  }
  // Reset All leaves an entry of commands.jsonc as it was, too.
  const std::string entry = "[all]\n\"Mod+F\" = \"user.board\"\n[macos]\n\"Mod+F\" = \"history.open\"\n";
  Check(Keys(Applied(entry, all, "reset all over an entry"), "user.board").empty(), "the entry gains no key");

  // Anything else that would move another command's keys is refused: here a line past the section's limit that a removal would bring inside it.
  std::string full = "[macos]\n\"Mod+J\" = \"page.find\"\n";
  for (size_t i = 1; i < kMaxKeybindingLines; ++i) full += "\"unused" + std::to_string(i) + "\" = \"\"\n";
  full += "\"Mod+K\" = \"history.open\"\n";
  const std::string why = "Settings can't make this change in keybindings.toml; edit the file";
  Check(Apply(full, Reset("page.find")).problem == why, "reset: " + Apply(full, Reset("page.find")).problem);
  Check(Apply(full, clear).problem == why, "record: " + Apply(full, clear).problem);
}

// A line the browser did not take from the file as it was is still there afterwards, byte for byte, also where the edit itself would make the browser take it:
// here Find's own line past the section's limit, which clearing Find brings inside it (fifth review, BLOCK 1).
void LinesPastTheLimit() {
  std::string full = "[macos]\n\"Mod+J\" = \"page.find\"\n";
  for (size_t i = 1; i < kMaxKeybindingLines; ++i) full += "\"unused" + std::to_string(i) + "\" = \"\"\n";
  full += "\"Mod+F\" = { command = \"page.find\", priority = \"website\" }\n";
  const KeybindingsChanged cleared = Apply(full, Record("page.find", std::nullopt));
  Check(!cleared.ok && cleared.text.empty() && cleared.problem == "Settings can't make this change in keybindings.toml; edit the file",
        "the line past the limit is not rewritten: " + cleared.problem);

  // A last line with no line end is still the same line when a line is added after it.
  for (const std::string eol : {"\n", "\r\n"}) {
    const std::string open = "[all]" + eol + "\"Mod+Alt+9\" = \"history.open\" # mine";
    const std::string recorded = Applied(open, Record("page.find", "Mod+Alt+G"), "record after a line with no end");
    Check(recorded.starts_with(open + eol), "the line stays, and gets its end: " + recorded);
  }
}

// Print has Find's shipped key, and a second spelling of it behind that line names Find. Reset Print gives the key back to Find through that line, which is kept;
// Reset Find then removes Find's own line. Each gives the shipped keys (fifth review, MAJOR 2: not a change).
void ResetBorrowedThenOwn() {
  const std::string alias = "\"cmd+f\" = \"page.find\" # mine\n";
  const std::string file = "[macos]\n\"Mod+F\" = \"page.print\"\n" + alias;
  const std::string print = Applied(file, Reset("page.print"), "reset Print");
  CheckText(print, "[macos]\n" + alias, "Reset Print removes its line and keeps the other spelling byte for byte");
  Check(Keys(print, "page.print") == Keys("", "page.print"), "Print has its shipped keys: " + Keys(print, "page.print"));
  Check(Keys(print, "page.find") == "Mod+F:file", "and Find its shipped key: " + Keys(print, "page.find"));
  const std::string find = Applied(print, Reset("page.find"), "reset Find");
  Check(Keys(find, "page.find") == Keys("", "page.find") && Keys(find, "page.print") == Keys("", "page.print"),
        "both have their shipped keys: " + Keys(find, "page.find") + " " + Keys(find, "page.print"));
}

// ---- The one-time move, step by step ----

// The disk, and what Local State holds: the saved choices, which these replays never get to clear.
struct MoveDisk {
  std::optional<std::string> file;
  std::optional<ShortcutsMoveRecord> record;
};
const std::vector<SavedKey> kSavedFind = {{"page.find", Chord("Mod+Alt+G"), CommandPriority::kBrowser}};

std::string HashOf(const std::optional<std::string>& text) { return text ? "=" + *text : "none"; }

// One try of the move over `disk`. Each call is a step a stop or a hand save can come before.
class FakeMove final : public ShortcutsMoveSteps {
 public:
  explicit FakeMove(MoveDisk& disk) : disk_(disk) {}

  int calls = 0;
  int stops_at = -1;  // the browser stops before this call: neither it nor a later one does anything
  int saves_at = -1;  // a person saves `theirs` before this call
  std::string theirs;
  int record_writes = 0;
  int record_fails_from = 1000;  // the record cannot be written from this write of it on
  bool record_damaged = false;
  bool file_unwritable = false;
  bool plan_fails = false;  // the file cannot be read, or what it would say does not verify
  bool refuses_write = false;  // the writer finds the file not as it was, though its text is the same (only its time changed)
  int hash_reads = 0;
  int hash_fails_from = 1000;  // the file cannot be read from this HashKeys on
  bool wrote_file = false;
  KeybindingsChange change = Move(kSavedFind);

  bool ReadRecord(std::optional<ShortcutsMoveRecord>* record) override {
    if (!Step() || record_damaged) return false;
    *record = disk_.record;
    return true;
  }
  bool WriteRecord(const ShortcutsMoveRecord& record) override {
    if (!Step() || ++record_writes >= record_fails_from) return false;
    disk_.record = record;
    return true;
  }
  std::optional<std::string> HashKeys() override {
    if (!Step() || ++hash_reads >= hash_fails_from) return std::nullopt;
    return HashOf(disk_.file);
  }
  KeybindingsSaved Plan() override {
    KeybindingsSaved result;
    if (!Step()) return result;
    const KeybindingsChanged changed = Apply(disk_.file, change);
    result.skipped = changed.skipped;
    result.ok = changed.ok && !plan_fails;
    result.changed = changed.changed;
    result.message = changed.problem;
    result.from = HashOf(disk_.file);
    result.to = changed.changed ? HashOf(changed.text) : result.from;
    return result;
  }
  KeybindingsSaved Write(const std::string& from) override {
    KeybindingsSaved result;
    if (!Step()) return result;
    if (refuses_write || HashOf(disk_.file) != from) {
      result.file_changed = true;
      result.message = "changed while saving";
      return result;
    }
    if (file_unwritable) {
      result.message = "could not be written";
      return result;
    }
    const KeybindingsChanged changed = Apply(disk_.file, change);
    result.skipped = changed.skipped;
    disk_.file = changed.text;
    wrote_file = result.ok = result.changed = result.replaced = true;
    return result;
  }

 private:
  bool Step() {
    const int now = calls++;
    if (stops_at >= 0 && now >= stops_at) return false;
    if (now == saves_at) disk_.file = theirs;
    return true;
  }
  MoveDisk& disk_;
};

// What config-status.json is told when a try finds that the file changed before the move wrote it.
const std::vector<std::string> kKeptTheirs = {
    "Your shortcuts from Settings were not moved because keybindings.toml changed first; Crescent kept the file as you wrote it"};

KeybindingsSaved TryMove(MoveDisk& disk) {
  FakeMove move(disk);
  return RunShortcutsMove(move);
}

void MoveReplays() {
  const std::string mine = "# mine\n[macos]\n\"Mod+Alt+9\" = \"history.open\"\n";
  const std::string said = "[macos]\n\"Mod+Alt+G\" = \"page.find\"\n\"Mod+F\" = \"\"\n";  // nothing to write
  for (const std::optional<std::string>& start : {std::optional<std::string>(), std::optional<std::string>(mine), std::optional<std::string>(said)}) {
    const std::string name = start ? *start : "no file";
    MoveDisk clean{start, std::nullopt};
    FakeMove first(clean);
    Check(RunShortcutsMove(first).ok && clean.record && clean.record->done, "a move with nothing in the way: " + name);
    Check(Keys(clean.file.value_or(std::string()), "page.find") == "Mod+Alt+G:file", "Find has the saved key: " + name);
    if (start == said) Check(!first.wrote_file && clean.file == said, "a move with nothing to write is recorded as done");
    // Done is done: a file put back as it was before the move (or deleted again) is not moved into a second time.
    MoveDisk undone{start, clean.record};
    Check(TryMove(undone).ok && undone.file == start, "a finished move writes nothing again: " + name);

    // A stop before every call of the first try, and then before every call of the one after it.
    for (int stop = 0; stop <= first.calls; ++stop) {
      for (int again = 0; again <= first.calls; ++again) {
        const std::string what = "stopped before call " + std::to_string(stop) + ", then " + std::to_string(again) + ": " + name;
        MoveDisk disk{start, std::nullopt};
        for (int at : {stop, again}) {
          FakeMove move(disk);
          move.stops_at = at;
          const KeybindingsSaved answer = RunShortcutsMove(move);
          Check(!answer.ok || (disk.record && disk.record->done), "ok only once the record says done: " + what);
        }
        Check(TryMove(disk).ok && disk.file == clean.file, "made once: " + what);
        // The first change in Settings, and a start that finds the choices still in Local State.
        disk.file = Applied(disk.file.value_or(std::string()), Record("page.find", "Mod+K"), what);
        const std::optional<std::string> recorded = disk.file;
        Check(TryMove(disk).ok && disk.file == recorded && Keys(*disk.file, "page.find") == "Mod+K:file", "Find does not get both keys: " + what);
      }
    }

    // A hand save before every call of the first try is never lost; the choices still move unless the save came after the move was planned.
    const std::string theirs = (start ? *start : "[macos]\n") + "\"Mod+Alt+8\" = \"history.open\" # by hand\n";
    for (int save = 0; save < first.calls; ++save) {
      const std::string what = "saved before call " + std::to_string(save) + ": " + name;
      MoveDisk disk{start, std::nullopt};
      FakeMove move(disk);
      move.saves_at = save;
      move.theirs = theirs;
      RunShortcutsMove(move);
      Check(TryMove(disk).ok && disk.file && disk.file->find("# by hand") != std::string::npos, "their line is there: " + what);
      if (disk.file != theirs) Check(Keys(*disk.file, "page.find") == "Mod+Alt+G:file", "and so is the saved key: " + what);
    }
  }

  // A try after a stop (the record written, the file not): a hand save before any of its calls leaves their text alone.
  const ShortcutsMoveRecord stopped{HashOf(mine), "whatever it would have written", false};
  MoveDisk plain{mine, stopped};
  FakeMove counted(plain);
  Check(RunShortcutsMove(counted).ok && counted.wrote_file, "the file is as it was: the move is made now");
  for (int save = 0; save < counted.calls; ++save) {
    const std::string what = "saved before call " + std::to_string(save) + " of the try after a stop";
    const std::string theirs = mine + "\"Mod+Alt+8\" = \"history.open\" # by hand\n";
    MoveDisk disk{mine, stopped};
    FakeMove move(disk);
    move.saves_at = save;
    move.theirs = theirs;
    const KeybindingsSaved answer = RunShortcutsMove(move);
    Check(answer.ok && disk.record && disk.record->done, "done: " + what);
    Check(disk.file == theirs, "their text, as saved: " + what);
    // The last call marks the record done, after the write: a save before it came after the move, which then has nothing to say.
    Check(answer.skipped == (save < counted.calls - 1 ? kKeptTheirs : std::vector<std::string>()), "said where the move was not made: " + what);
    const KeybindingsSaved later = TryMove(disk);
    Check(later.ok && later.skipped.empty() && disk.file == theirs, "and no later try writes it, or says it again: " + what);
  }
}

void MoveFailures() {
  const std::string mine = "# mine\n";
  for (const std::optional<std::string>& start : {std::optional<std::string>(mine), std::optional<std::string>("[macos]\n\"Mod+Alt+G\" = \"page.find\"\n\"Mod+F\" = \"\"\n")}) {
    MoveDisk disk{start, std::nullopt};
    FakeMove move(disk);
    move.record_fails_from = 1;
    const KeybindingsSaved answer = RunShortcutsMove(move);
    Check(!answer.ok && answer.message.find("can't write Shortcuts Move.json") != std::string::npos && !move.wrote_file && disk.file == start,
          "a record that can't be written: nothing is converted: " + answer.message);
  }
  MoveDisk disk{mine, std::nullopt};
  FakeMove damaged(disk);
  damaged.record_damaged = true;
  const KeybindingsSaved unread = RunShortcutsMove(damaged);
  Check(!unread.ok && unread.message.find("can't read Shortcuts Move.json") != std::string::npos && disk.file == mine, "nor with one that can't be read");

  FakeMove unmarked(disk);
  unmarked.record_fails_from = 2;
  const KeybindingsSaved written = RunShortcutsMove(unmarked);
  Check(!written.ok && written.replaced && unmarked.wrote_file, "done that can't be recorded is not ok, so nothing is released");
  Check(written.message == "Your shortcuts were written, but Crescent couldn't record that the move finished", "and says what happened: " + written.message);
  const std::optional<std::string> moved = disk.file;
  // The record still can't be marked done: the file holds the move, so the try does not say it was not made (eighth review, MINOR 3).
  FakeMove stuck(disk);
  stuck.record_fails_from = 1;
  const KeybindingsSaved twice = RunShortcutsMove(stuck);
  Check(!twice.ok && twice.replaced && !stuck.wrote_file && disk.file == moved, "a second try that can't record either writes nothing");
  Check(twice.message == written.message, "and says the same, not that nothing moved: " + twice.message);
  const KeybindingsSaved landed = TryMove(disk);
  Check(landed.ok && disk.file == moved && disk.record->done, "the next try records it and writes nothing");
  Check(landed.skipped.empty(), "and says nothing: the file is what the move wrote");

  MoveDisk locked{mine, std::nullopt};
  FakeMove unwritable(locked);
  unwritable.file_unwritable = true;
  Check(!RunShortcutsMove(unwritable).ok && locked.record && !locked.record->done && locked.file == mine, "a file that can't be written keeps the record");
  Check(TryMove(locked).ok && Keys(*locked.file, "page.find") == "Mod+Alt+G:file", "and the choices move once it can be");

  const std::string broken = "[macos]\n\"Mod+K\" = \n";
  MoveDisk bad{broken, ShortcutsMoveRecord{HashOf(broken), "x", false}};
  const ShortcutsMoveRecord kept = *bad.record;
  Check(!TryMove(bad).ok && bad.record == kept && bad.file == broken, "a try after a stop that can't plan keeps the record");
}

// Whatever fails, the record keeps the `from` it was made with: what a person saves afterwards is never taken for the file the move was planned from
// (fourth review, BLOCK 1).
void MoveKeepsItsRecord() {
  const std::string mine = "# mine\n";
  const std::string by_hand = "[macos]\n\"Mod+K\" = \"page.find\"\n\"Mod+F\" = \"\"\n";
  MoveDisk stopped{mine, std::nullopt};
  FakeMove crashed(stopped);
  crashed.stops_at = 3;  // after the record, before the file
  RunShortcutsMove(crashed);
  Check(stopped.record && !stopped.record->done && stopped.file == mine, "a stop leaves a record that is not done");

  // The first try (no record yet) and the one after the stop, each failing each way; then the person records Find by hand, and the browser starts again.
  for (const bool first : {true, false}) {
    for (const std::string failure : {"write", "plan", "done"}) {
      const std::string what = (first ? "a first try whose " : "a later try whose ") + failure + " fails";
      MoveDisk disk = first ? MoveDisk{mine, std::nullopt} : stopped;
      FakeMove move(disk);
      move.file_unwritable = failure == "write";
      move.plan_fails = failure == "plan";
      if (failure == "done") move.record_fails_from = first ? 2 : 1;
      Check(!RunShortcutsMove(move).ok, what);
      if (!first || failure != "plan") {
        Check(disk.record && !disk.record->done && disk.record->from == HashOf(mine) && disk.record->to == stopped.record->to, "the record stays as made: " + what);
      }
      // Nothing was recorded where the first plan failed: the move has not begun (below).
      if (first && failure == "plan") {
        Check(!disk.record, "no record yet: " + what);
        continue;
      }
      disk.file = by_hand;
      const KeybindingsSaved answer = TryMove(disk);
      Check(answer.ok && disk.file == by_hand && Keys(*disk.file, "page.find") == "Mod+K:file", "Find keeps the key saved by hand: " + what);
      Check(answer.skipped == kKeptTheirs, "and it says the choices were not moved: " + what);
    }
  }
}

// A write refused as "changed while saving" is judged by the file read again, not by the refusal: a change of its time alone is not an edit (sixth review,
// MAJOR 1).
void MoveWriteRefused() {
  const std::string mine = "# mine\n";
  const std::string moved = Apply(mine, Move(kSavedFind)).text;
  for (const bool again : {false, true}) {
    const std::string what = again ? " (a try after a stop)" : " (a first try)";
    const std::optional<ShortcutsMoveRecord> before =
        again ? std::optional<ShortcutsMoveRecord>({HashOf(mine), HashOf(moved), false}) : std::nullopt;
    // The same text, or one that cannot be read: nothing is known to have been edited.
    for (const bool unreadable : {false, true}) {
      MoveDisk disk{mine, before};
      FakeMove move(disk);
      move.refuses_write = true;
      if (unreadable) move.hash_fails_from = again ? 2 : 1;  // the read after the refusal
      const KeybindingsSaved answer = RunShortcutsMove(move);
      Check(!answer.ok && answer.file_changed && answer.skipped.empty() && disk.file == mine && disk.record && !disk.record->done,
            std::string(unreadable ? "unreadable" : "the same text") + " after the refusal: kept for the next try" + what);
      Check(TryMove(disk).ok && disk.file == moved, "which makes the move" + what);
    }
    // By the time of the write the file is what it would have written: done, with nothing to say. Anything else: done, and said.
    for (const std::string& theirs : {moved, mine + "# by hand\n"}) {
      MoveDisk disk{mine, before};
      FakeMove move(disk);
      move.saves_at = 3;  // before Write
      move.theirs = theirs;
      const KeybindingsSaved answer = RunShortcutsMove(move);
      Check(answer.ok && disk.record && disk.record->done && disk.file == theirs, "done, their text kept" + what);
      Check(answer.skipped == (theirs == moved ? std::vector<std::string>() : kKeptTheirs), "said only for another text" + what);
    }
  }
}

// A byte order mark is not part of the first line: it stays at the start while that line comes or goes (sixth review, MINOR 2).
void ByteOrderMark() {
  const std::string bom = "\xEF\xBB\xBF";
  const std::string recorded = Applied(bom, Record("page.find", "Mod+Alt+G"), "record in a file that holds only a byte order mark");
  Check(recorded.starts_with(bom) && recorded.find(bom, bom.size()) == std::string::npos && Keys(recorded, "page.find") == "Mod+Alt+G:file",
        "the mark stays at the start: " + recorded);
  const std::string rest = "# mine\n";
  CheckText(Applied(bom + "macos.\"Mod+Alt+G\" = \"page.find\"\n" + rest, Reset("page.find"), "reset the binding after a byte order mark"), bom + rest,
            "the comment follows the mark");
}

// A file with a mistake gives no plan and no record: the move begins once the file can be read, against the file as it then is, and a line already there wins
// (fifth review, MINOR 6).
void MoveBeginsWhenTheFileReads() {
  const std::string broken = "[macos]\n\"Mod+K\" = \n";
  const std::string beside = "[macos]\n\"Mod+K\" = \"page.find\"\n";  // their own key for Find, on another key than the saved one
  const std::string over = "[macos]\n\"Mod+Alt+G\" = \"history.open\"\n";  // their own line for the saved key
  for (const std::string& fixed : {beside, over}) {
    MoveDisk disk{broken, std::nullopt};
    Check(!TryMove(disk).ok && !disk.record && disk.file == broken, "nothing is recorded or written while the file can't be read");
    disk.file = fixed;
    Check(TryMove(disk).ok && disk.record && disk.record->done && disk.record->from == HashOf(fixed), "the move is planned from the file as it now is");
    if (fixed == beside) {
      Check(disk.file->find("\"Mod+K\" = \"page.find\"\n") != std::string::npos && Keys(*disk.file, "page.find") == "Mod+K:file Mod+Alt+G:file",
            "their line stays and the saved key is added: " + *disk.file);
    } else {
      Check(disk.file == over, "their line for the saved key wins: " + *disk.file);
    }
  }
}

// A choice the move can't carry over because a line of the file uses its key is listed, with the command, the key and the priority, also where the browser skips
// that line (seventh review, MAJOR 1).
void MoveBesideALineTheBrowserSkips() {
  const std::string typo = "[macos]\n\"Mod+F\" = \"page.fnd\" # mine\n";
  const KeybindingsChanged kept = Apply(typo, Move({{"page.find", Chord("Mod+F"), CommandPriority::kBrowser}}));
  Check(kept.ok && !kept.changed, "the line stays as written: " + kept.text + kept.problem);
  Check(kept.skipped ==
            std::vector<std::string>{"The file's own line for Mod+F is used, so the priority \"browser\" saved in Settings for page.find was not moved"},
        "and the choice is listed: " + (kept.skipped.empty() ? std::string("nothing") : kept.skipped.front()));
  const KeybindingsChanged same = Apply(typo, Move({{"page.find", Chord("Mod+F"), CommandPriority::kBoth}}));
  Check(same.ok && !same.changed && same.skipped.empty(), "the priority the key has anyway is nothing to say");
  // A key the line keeps from the command altogether.
  const KeybindingsChanged other = Apply("[all]\n\"Mod+Alt+9\" = \"page.fnd\"\n", Move({{"page.find", Chord("Mod+Alt+9"), CommandPriority::kWebsite}}));
  Check(other.ok && !other.changed &&
            other.skipped == std::vector<std::string>{"The file's own line for Mod+Alt+9 is used, so the key saved in Settings for page.find, with priority "
                                                      "\"website\", was not moved"},
        "a free key a skipped line names: " + (other.skipped.empty() ? std::string("nothing") : other.skipped.front()));
}

// A line already in the file wins over a choice saved in Settings, so a moved command can end with a key the choice did not give it: each such key is listed,
// and the line stays as written (eighth review, MAJOR 1).
void MoveSaysTheKeysTheFileAdds() {
  const auto also = [](const std::string& key) {
    return "The file's own line for " + key + " is used, so page.find also has that key; the choice saved in Settings did not include it";
  };
  const std::string mine = "[macos]\n\"Mod+J\" = \"page.find\" # mine\n";
  const SavedKey cleared = {"page.find", std::nullopt, CommandPriority::kBrowser};
  const SavedKey replaced = kSavedFind.front();
  for (const SavedKey& choice : {cleared, replaced}) {
    const std::string what = choice.chord ? " (a saved replacement key)" : " (cleared in Settings)";
    MoveDisk disk{mine, std::nullopt};
    FakeMove move(disk);
    move.change = Move({choice});
    const KeybindingsSaved answer = RunShortcutsMove(move);
    Check(answer.ok && disk.file && disk.file->find("\"Mod+J\" = \"page.find\" # mine\n") != std::string::npos, "their line stays as written" + what);
    Check(Keys(*disk.file, "page.find") == (choice.chord ? "Mod+J:file Mod+Alt+G:file" : "Mod+J:file"), "its key is in effect" + what);
    Check(answer.skipped == std::vector<std::string>{also("Mod+J")}, "and is listed" + what);
    Check(disk.record && disk.record->notes == answer.skipped, "and kept with the record" + what);
  }
  // A shared line, and a line on the shipped key, whether the browser takes it or skips it: one sentence for each key, and nothing for a command without one.
  const KeybindingsChanged both = Apply("[all]\n\"Mod+J\" = \"page.find\"\n[macos]\n\"Mod+F\" = \"page.find\"\n", Move({cleared}));
  Check(both.ok && !both.changed && both.skipped.size() == 2,
        "two lines, two sentences");
  for (const std::string& key : {std::string("Mod+J"), std::string("Mod+F")}) {
    Check(std::ranges::count(both.skipped, also(key)) == 1, "listed once: " + key);
  }
  const KeybindingsChanged typo = Apply("[macos]\n\"Mod+F\" = \"page.fnd\"\n", Move({cleared}));
  Check(typo.ok && !typo.changed && typo.skipped == std::vector<std::string>{also("Mod+F")}, "a line the browser skips leaves the shipped key");
  Check(Apply("[macos]\n\"Mod+Alt+G\" = { command = \"page.find\", priority = \"browser\" }\n", Move({replaced})).skipped.empty(),
        "the saved key itself is nothing to say");
  const KeybindingsChanged refused = Apply("macos = { \"Mod+Alt+9\" = \"history.open\" }\n", Move({cleared}));
  Check(!refused.ok && refused.skipped.empty(), "a move that is refused names no line the file does not have");
}

// What the move left out is kept in its record, so that the try that only records the write still says it (seventh review, MINOR 3).
void MoveKeepsItsNotes() {
  const std::string mine = "[all]\n\"Mod+Y\" = \"history.open\"\n";
  const std::vector<SavedKey> saved = {{"page.find", Chord("Mod+Alt+G"), CommandPriority::kBrowser}, {"page.print", Chord("Mod+Y"), CommandPriority::kBrowser}};
  const std::vector<std::string> unreadable = {"one that could not be read"};
  KeybindingsChange change = Move(saved);
  change.left_out = unreadable;
  const KeybindingsChanged planned = Apply(mine, change);
  Check(planned.ok && planned.changed && planned.skipped.size() == 2 && planned.skipped[1].find("page.print") != std::string::npos, "Find moves, Print can't");

  // The write lands and `done` can't be recorded; the next try only records it. Both say what was left out.
  MoveDisk disk{mine, std::nullopt};
  FakeMove first(disk);
  first.change = change;
  first.record_fails_from = 2;
  const KeybindingsSaved failed = RunShortcutsMove(first, unreadable);
  Check(!failed.ok && failed.replaced && failed.skipped == planned.skipped, "the failed try lists them");
  Check(disk.record && disk.record->notes == planned.skipped, "and the record keeps them");
  FakeMove again(disk);
  again.change = change;
  again.record_fails_from = 1;
  const KeybindingsSaved still = RunShortcutsMove(again, unreadable);
  Check(!still.ok && still.replaced && still.skipped == planned.skipped, "so does a try that can't record either");
  FakeMove last(disk);
  last.change = change;
  const KeybindingsSaved done = RunShortcutsMove(last, unreadable);
  Check(done.ok && !last.wrote_file && done.skipped == planned.skipped && disk.record->done, "and the one that records the move");

  // A hand edit after the stop: nothing was left to say of single keys, but what could not be read stays listed.
  MoveDisk edited{mine, std::nullopt};
  FakeMove stopped(edited);
  stopped.change = change;
  stopped.stops_at = 3;  // after the record, before the file
  RunShortcutsMove(stopped, unreadable);
  edited.file = mine + "# by hand\n";
  FakeMove after(edited);
  after.change = change;
  const KeybindingsSaved theirs = RunShortcutsMove(after, unreadable);
  Check(theirs.ok && theirs.skipped == std::vector<std::string>{kKeptTheirs.front(), unreadable.front()}, "the hand edit and the unreadable choice");

  // The record keeps only so much, cut between characters.
  KeybindingsChange many = Move(saved);
  many.left_out.assign(kMaxMoveNotes + 5, std::string(kMaxMoveNoteBytes - 1, 'x') + "\xE2\x80\xBA and more");
  MoveDisk full{mine, std::nullopt};
  FakeMove big(full);
  big.change = many;
  Check(RunShortcutsMove(big, many.left_out).ok && full.record && full.record->notes.size() == kMaxMoveNotes &&
            full.record->notes.front() == std::string(kMaxMoveNoteBytes - 1, 'x'),
        "bounded");
}

// keybindings.toml can't be looked at when the browser starts again (Windows denies it, say): the record waits, and the file read later decides (seventh
// review, MAJOR 2).
void MoveWaitsForAFileItCanRead() {
  const std::string mine = "# mine\n";
  const std::string moved = Apply(mine, Move(kSavedFind)).text;
  const ShortcutsMoveRecord waiting{HashOf(mine), HashOf(moved), false};
  for (const std::string& then : {mine, moved}) {
    MoveDisk disk{then, waiting};
    FakeMove denied(disk);
    denied.hash_fails_from = 1;
    const KeybindingsSaved answer = RunShortcutsMove(denied);
    Check(!answer.ok && !denied.wrote_file && answer.skipped.empty() && disk.record == waiting && disk.file == then,
          "not read: nothing is decided: " + answer.message);
    const KeybindingsSaved later = TryMove(disk);
    Check(later.ok && later.skipped.empty() && disk.record->done && disk.file == moved, "read again: moved, with no hand edit made up");
  }
}

// Every command, on every system, with and without the preset: its keys can be replaced, cleared and reset.
void EveryCommand() {
  for (Os os : kAllOs) {
    for (const std::string& top : {std::string(), std::string("preset = \"chrome\"\n")}) {
      for (const CommandInfo& command : Commands()) {
        const std::string id(command.id);
        const std::string before = Keys(top, id, os);
        const std::string what = id + " on " + std::to_string(static_cast<int>(os)) + (top.empty() ? "" : " with chrome");
        const std::string recorded = Applied(top, Record(id, "Mod+Alt+Shift+F11", std::nullopt, os), what + " record", os);
        Check(Keys(recorded, id, os) == "Mod+Alt+Shift+F11:file", what + ": one key, " + Keys(recorded, id, os));
        const std::string cleared = Applied(recorded, Record(id, std::nullopt), what + " clear", os);
        Check(Keys(cleared, id, os).empty(), what + ": cleared, " + Keys(cleared, id, os));
        const std::string reset = Applied(cleared, Reset(id), what + " reset", os);
        Check(Keys(reset, id, os) == before, what + ": reset gives " + Keys(reset, id, os) + " for " + before);
        Check(Resolve(reset, os).keys == Resolve(top, os).keys, what + ": nothing else moved");
      }
    }
  }
}

// A sequence in the file takes its first chord: Settings neither writes nor removes its lines, and no change of one chord gets the key back.
// Turns sequences on (or off) for one test and puts the switch back.
class SequencesAct {
 public:
  explicit SequencesAct(bool acts = true) : was_(SetKeyTriggerActsForTesting(KeyTriggerKind::kSequence, acts)) {}
  ~SequencesAct() { SetKeyTriggerActsForTesting(KeyTriggerKind::kSequence, was_); }

 private:
  const bool was_;
};

// The text without the lines that write a sequence.
std::string WithoutSequences(const std::string& text) {
  std::string out;
  for (size_t begin = 0; begin < text.size();) {
    const size_t newline = text.find('\n', begin);
    const size_t next = newline == std::string::npos ? text.size() : newline + 1;
    const std::string line = text.substr(begin, next - begin);
    if (!line.starts_with("\"Mod+G ")) out += line;
    begin = next;
  }
  return out;
}

const std::string kSequence = "\"Mod+G A\" = \"space.previous\"\n";

// Sequences turned off: every change is made as if their lines were not there.
void SequencesNotActing() {
  Check(KeyTriggerActs(KeyTriggerKind::kSequence), "sequences act");
  const SequencesAct off(false);
  const std::string plain = "[macos]\n\"Mod+Alt+K\" = \"tab.new\"\n";
  const std::string mine = plain + kSequence;
  KeybindingsChange all;
  all.kind = Kind::kResetAll;
  const std::vector<std::pair<std::string, KeybindingsChange>> changes = {
      {"record a free key", Record("page.find_next", "Mod+Alt+9")},
      {"record the first chord", Record("page.find", "Mod+G")},
      {"clear", Record("page.find_next", std::nullopt)},
      {"reset", Reset("page.find_next")},
      {"reset all", all},
      {"move", Move({{"page.find", Chord("Mod+G"), CommandPriority::kBrowser}, {"history.open", Chord("Mod+Alt+9"), CommandPriority::kBrowser}})},
      {"move off the first chord", Move({{"page.find_next", Chord("Mod+Alt+9"), CommandPriority::kWebsite}})},
  };
  for (const auto& [what, change] : changes) {
    const KeybindingsChanged with = Apply(mine, change);
    const KeybindingsChanged without = Apply(plain, change);
    Check(with.ok == without.ok && with.problem == without.problem && with.changed == without.changed && with.skipped == without.skipped &&
              with.still_taken == without.still_taken && with.taken == without.taken,
          what + ": the same answer: " + with.problem);
    Check(!with.changed || (with.text.find(kSequence) != std::string::npos && WithoutSequences(with.text) == without.text), what + ": the same file\n" + with.text);
  }

  // A saved shortcut on the first chord of a sequence moves into the file like any other, so it is not lost when the browser forgets its own copy.
  const KeybindingsChanged moved = Apply(mine, Move({{"page.find", Chord("Mod+G"), CommandPriority::kBrowser}}));
  Check(moved.ok && moved.changed && moved.skipped.empty() && Keys(moved.text, "page.find").find("Mod+G:file") != std::string::npos,
        "the saved key survives: " + moved.problem + moved.text);
  Check(Keys(WithoutSequences(moved.text), "page.find").find("Mod+G:file") != std::string::npos, "and is still there without the sequence");

  // A new key for Find Next replaces Cmd+G for good: without the sequence the old key does not come back.
  const std::string recorded = Applied(mine, Record("page.find_next", "Mod+Alt+9"), "record beside a sequence");
  Check(Keys(recorded, "page.find_next") == "Mod+Alt+9:file" && Keys(WithoutSequences(recorded), "page.find_next") == "Mod+Alt+9:file",
        "one key, with the sequence and without: " + recorded);
}

// As it will be once sequences act: the first chord is the sequence's.
void SequencesActing() {
  const SequencesAct acting;
  const std::string mine = "[macos]\n" + kSequence + "\"Mod+Alt+H B\" = \"space.next\"\n";

  // Recording the first chord is refused with the reason, whatever the command.
  for (const char* id : {"page.find", "page.find_next"}) {
    const KeybindingsChanged refused = Apply(mine, Record(id, "Mod+G"));
    Check(!refused.ok && refused.problem == "Mod+G starts a sequence in keybindings.toml; edit the file to use it alone" && !refused.taken,
          std::string(id) + ": " + refused.problem);
  }
  // Another key for the command that lost it, or none: the old key is given up with a "" line, and does not come back when the sequence goes.
  const std::string recorded = Applied(mine, Record("page.find_next", "Mod+Alt+9"), "record beside a sequence");
  Check(recorded.starts_with(mine) && recorded.find("\"Mod+G\" = \"\"") != std::string::npos && Keys(recorded, "page.find_next") == "Mod+Alt+9:file",
        "the sequence's lines stay: " + recorded);
  Check(Keys(WithoutSequences(recorded), "page.find_next") == "Mod+Alt+9:file", "without the sequence, one key: " + recorded);
  const std::string cleared = Applied(mine, Record("page.find_next", std::nullopt), "clear beside a sequence");
  Check(Keys(WithoutSequences(cleared), "page.find_next").empty(), "cleared for good: " + cleared);
  // A preset's key too, and only for the command that had it: Mod+D is the chrome preset's Bookmark This Tab, which ships as Pin Tab's.
  const std::string preset = "preset = \"chrome\"\n[macos]\n\"Mod+D A\" = \"space.next\"\n";
  const std::string bookmarked = Applied(preset, Record("bookmarks.add_tab", "Mod+Alt+9"), "record beside a sequence on a preset's key");
  Check(bookmarked.find("\"Mod+D\" = \"\"") != std::string::npos, "the preset's key is given up: " + bookmarked);
  const std::string pinned = Applied(preset, Record("tab.toggle_pin", "Mod+Alt+9"), "record another command there");
  Check(pinned.find("\"Mod+D\" = \"\"") == std::string::npos, "a key that was another's stays: " + pinned);
  // A group turned off leaves nothing to give up, and a line of the file for the key stays as it is.
  const std::string omitted = Applied("omit_defaults = [\"page\"]\n[macos]\n" + kSequence, Record("page.find_next", "Mod+Alt+9"), "record with the group off");
  Check(omitted.find("\"Mod+G\" = \"\"") == std::string::npos, "nothing was there: " + omitted);
  const std::string own = "[macos]\n" + kSequence + "\"Mod+G\" = \"page.find_next\"\n";
  const std::string over = Applied(own, Record("page.find_next", "Mod+Alt+9"), "record beside a line of the first chord");
  Check(over.find("\"Mod+G\" = \"\"") != std::string::npos && Keys(WithoutSequences(over), "page.find_next") == "Mod+Alt+9:file",
        "the line under the sequence is written over: " + over);

  // Reset of the command whose default the sequence took: it works, leaves the key with the sequence and says so.
  const KeybindingsChanged reset = Apply(mine, Reset("page.find_next"));
  Check(reset.ok && !reset.changed && reset.still_taken == std::vector<TakenKey>{{Chord("Mod+G"), "space.previous"}}, "reset: " + reset.problem);
  const std::string with_new = Applied(recorded, Reset("page.find_next"), "reset after record");
  Check(with_new.find("Mod+Alt+9") == std::string::npos && with_new.find("\"Mod+G\" = \"\"") == std::string::npos && with_new.find(kSequence) != std::string::npos,
        "the recorded key and the \"\" line go: " + with_new);
  Check(Apply("[macos]\n\"Mod+G A\" = \"page.find_next\"\n", Reset("page.find_next")).still_taken.empty(), "its own sequence is not another's");
  KeybindingsChange all;
  all.kind = Kind::kResetAll;
  const KeybindingsChanged every = Apply(recorded, all);
  Check(every.ok && every.text.find(kSequence) != std::string::npos && every.text.find("Mod+Alt+9") == std::string::npos, "Reset All works too: " + every.problem);

  // A lone line under a sequence is what the chord does once the sequence goes, so it is changed like any other.
  const std::string lone = "[all]\n" + kSequence + "[macos]\n\"Mod+G\" = \"page.find\"\n";
  const KeybindingsChanged find = Apply(lone, Reset("page.find"));
  Check(find.ok && find.changed && Keys(WithoutSequences(find.text), "page.find_next") == "Mod+G:default", "Reset of its command removes it: " + find.problem);
  KeybindingsChange priority;
  priority.kind = Kind::kPriority;
  priority.id = "page.find_next";
  priority.chord = Chord("Mod+G");
  priority.priority = CommandPriority::kWebsite;
  Check(Apply(mine, priority).problem == "That key no longer runs this command", "no priority for a chord a sequence has");

  // The move of the saved choices: one on the first chord is left out and listed, and the rest move.
  const KeybindingsChanged moved = Apply(mine, Move({{"page.find", Chord("Mod+G"), CommandPriority::kBrowser}, {"history.open", Chord("Mod+Alt+9"), CommandPriority::kBrowser}}));
  Check(moved.ok && moved.changed && Keys(moved.text, "history.open") == "Mod+Alt+9:file" && Keys(moved.text, "page.find") == "Mod+F:default",
        "the other choice moves: " + moved.problem);
  Check(moved.skipped == std::vector<std::string>{"The key saved in Settings for page.find was not moved: Mod+G starts a sequence in keybindings.toml"},
        "and the one on the sequence's key is listed");
  // A choice elsewhere for the command whose shipped key the sequence took gives that key up too.
  const KeybindingsChanged off = Apply(mine, Move({{"page.find_next", Chord("Mod+Alt+9"), CommandPriority::kWebsite}}));
  Check(off.ok && off.changed && off.text.find("\"Mod+G\" = \"\"") != std::string::npos && Keys(off.text, "page.find_next") == "Mod+Alt+9:file" &&
            Keys(WithoutSequences(off.text), "page.find_next") == "Mod+Alt+9:file",
        "one key after the move, with the sequence and without: " + off.problem + off.text);
}

// A line the reader ignores says nothing about a key a sequence took: the "" line is still written, and a line the reader takes stays.
void SequencesAndOtherLines() {
  const SequencesAct acting;
  const std::vector<std::pair<std::string, KeybindingsChange>> changes = {
      {"record", Record("page.find_next", "Mod+Alt+9")},
      {"move", Move({{"page.find_next", Chord("Mod+Alt+9"), CommandPriority::kBrowser}})},
  };
  for (const auto& [what, change] : changes) {
    const std::string shared = "[all]\n\"Mod+G\" = \"no.such.command\"\n[macos]\n" + kSequence;
    const std::string done = Applied(shared, change, what + " beside an ignored line of [all]");
    Check(done.starts_with(shared) && done.find("\"Mod+G\" = \"\"") != std::string::npos && Keys(WithoutSequences(done), "page.find_next") == "Mod+Alt+9:file",
          what + ": one key once the sequence goes: " + done);
    // A line of this section that the reader ignores cannot be written over, so the chord cannot be given up.
    const std::string ignored = "[macos]\n\"Mod+G\" = \"no.such.command\"\n" + kSequence;
    const KeybindingsChanged blocked = Apply(ignored, change);
    if (change.kind == Kind::kRecord) {
      Check(!blocked.ok && blocked.problem == "Settings can't change this key without changing another command's line in keybindings.toml; edit the file",
            what + " is refused: " + blocked.problem + blocked.text);
    } else {
      Check(blocked.ok && blocked.text.starts_with(ignored) &&
                blocked.skipped == std::vector<std::string>{"The file's own line for Mod+G is used, so page.find_next also has that key; the choice saved in Settings "
                                                            "did not include it"},
            what + " says the key stays: " + blocked.problem + blocked.text);
    }
    // Another command's line in [all] is left to it.
    const std::string theirs = "[all]\n\"Mod+G\" = \"tab.new\"\n[macos]\n" + kSequence;
    const std::string kept = Applied(theirs, change, what + " beside another command's line");
    Check(kept.find("\"Mod+G\" = \"\"") == std::string::npos && Keys(WithoutSequences(kept), "tab.new").find("Mod+G:file") != std::string::npos,
          what + ": it keeps the key: " + kept);
  }
}

// A command a line gave the first chord gives it up by the usual rules, so the chord goes back to the command it ships with.
void SequencesAndGivenKeys() {
  const SequencesAct acting;
  const std::string given = "[all]\n\"Mod+G\" = \"tab.new\"\n[macos]\n" + kSequence;
  const std::vector<std::pair<std::string, KeybindingsChange>> changes = {
      {"record", Record("tab.new", "Mod+Alt+9")},
      {"clear", Record("tab.new", std::nullopt)},
      {"reset", Reset("tab.new")},
      {"reset of the other", Reset("page.find_next")},
  };
  // Beneath the sequence, each change is the one made to the file without it.
  for (const auto& [what, change] : changes) {
    const std::string done = Applied(given, change, what + " beside a sequence on a key [all] gave");
    Check(WithoutSequences(done) == Applied(WithoutSequences(given), change, what + " without the sequence"), what + ": the same lines: " + done);
  }
  const std::string recorded = Applied(given, changes.front().second, "record");
  Check(Keys(WithoutSequences(recorded), "page.find_next") == "Mod+G:file" && Keys(WithoutSequences(recorded), "tab.new") == "Mod+Alt+9:file",
        "the chord goes back to Find Next: " + recorded);
  const KeybindingsChanged reset = Apply(given, Reset("page.find_next"));
  Check(reset.ok && reset.still_taken == std::vector<TakenKey>{{Chord("Mod+G"), "space.previous"}}, "Reset says the sequence has it now: " + reset.problem);
  const KeybindingsChanged moved = Apply(given, Move({{"tab.new", Chord("Mod+Alt+9"), CommandPriority::kBrowser}}));
  Check(moved.ok && moved.skipped == std::vector<std::string>{"The file's own line for Mod+G is used, so tab.new also has that key; the choice saved in Settings did "
                                                             "not include it"},
        "the move says the key stays: " + moved.problem);
}

// A sequence hides what a line does with its first chord; a change that would not hold beneath it is refused.
void SequencesAndTheLineLimit() {
  const SequencesAct off(false);
  // A line taken away brings a sequence inside the limit, and it would take its first chord: here the key being recorded, or another.
  std::string past = "[macos]\n\"Mod+Alt+9\" = \"\"\n\"Mod+Alt+8\" = \"user.board\"\n";
  for (size_t i = 0; i < kMaxKeybindingLines - 2; ++i) past += "\"unused" + std::to_string(i) + "\" = \"\"\n";
  const std::string held = past + "\"Mod+Alt+9 A\" = \"space.previous\"\n";
  const std::string other = past + "\"Mod+Alt+7 A\" = \"space.previous\"\n";
  Check(Apply(held, Record("user.board", "Mod+Alt+9")).ok && Apply(other, Record("user.board", std::nullopt)).ok, "with sequences off, nothing comes to act");
  const SequencesAct acting;
  const std::string refused = "Settings can't make this change in keybindings.toml; edit the file";
  Check(Apply(held, Record("user.board", "Mod+Alt+9")).problem == refused, "the recorded key would do nothing alone");
  Check(Apply(other, Record("user.board", std::nullopt)).problem == refused, "a sequence would come to act");
  // The same sequence and command come in from a later line: refused at another priority, and no difference at the same one.
  auto written_over = [](const std::string& later) {
    std::string text = "[all]\n\"Mod+G A\" = { command = \"space.next\", priority = \"browser\" }\n[macos]\n\"Mod+Alt+8\" = \"user.board\"\n";
    for (size_t i = 0; i < kMaxKeybindingLines - 1; ++i) text += "\"unused" + std::to_string(i) + "\" = \"\"\n";
    return text + later + "\n";
  };
  const KeybindingsChange clear = Record("user.board", std::nullopt);
  Check(Apply(written_over("\"Mod+G A\" = { command = \"space.next\", priority = \"website\" }"), clear).problem == refused, "another priority would come to act");
  const KeybindingsChanged same = Apply(written_over("\"Cmd+G A\" = { command = \"space.next\", priority = \"browser\" }"), clear);
  Check(same.ok && same.changed, "the same thing spelled again: " + same.problem);
  // A line that only moves up is the same sequence.
  const std::string above = "[macos]\n\"Mod+Alt+8\" = \"user.board\"\n\"Mod+G A\" = \"space.next\"\n";
  const KeybindingsChanged moved = Apply(above, clear);
  Check(moved.ok && moved.changed, "a line above a sequence is removed: " + moved.problem);
  std::string full = "[all]\n" + kSequence + "[macos]\n";
  for (size_t i = 0; i < kMaxKeybindingLines; ++i) full += "\"unused" + std::to_string(i) + "\" = \"\"\n";
  const std::string why = "Settings can't make this change in keybindings.toml; edit the file";
  Check(Apply(full, Record("page.find_next", std::nullopt)).problem == why, "clear past the limit");
  Check(Apply(full, Move({{"page.find_next", std::nullopt, CommandPriority::kBrowser}})).problem == why, "move past the limit");
}

// Inspect Element's only key starts a sequence: its fallback on Shift+Cmd+C must go on working, as it does when nothing took a key.
void SequencesAndTheFallbackKey() {
  const SequencesAct off(false);
  const std::string text = "[macos]\n\"Mod+Alt+C A\" = \"space.next\"\n";
  const auto keeps = [](const std::string& file) { return KeepsFallbackKey(Resolve(file), Os::kMac, "devtools.inspect"); };
  Check(keeps("") && keeps(text) && Keys(text, "devtools.inspect") == "Mod+Alt+C:default", "with sequences off, the key is its own");
  Check(!keeps("[macos]\n\"Mod+Alt+C\" = \"\"\n"), "turned off by the person, the fallback goes with it");
  const SequencesAct acting;
  const KeybindingsResolved resolved = Resolve(text);
  const KeyBinding* first = resolved.Find(Chord("Mod+Alt+C"));
  Check(first && first->starts_sequence && first->taken_from == "devtools.inspect" && Keys(text, "devtools.inspect").empty(), "the sequence takes its only key");
  Check(keeps(text), "and the fallback stays");
  Check(!keeps("[macos]\n\"Mod+Alt+C\" = \"\"\n\"Mod+Alt+C A\" = \"space.next\"\n") && !keeps("[macos]\n\"Mod+Alt+C\" = \"tab.new\"\n"),
        "not when the person turned it off or gave it away");
  Check(keeps("[macos]\n\"Mod+Alt+C\" = \"tab.new\"\n\"Mod+Alt+9\" = \"devtools.inspect\"\n"), "or has another key");
  // Given away by a line the sequence now silences: it was that command's, not Inspect Element's.
  const std::string sequence = "\"Mod+Alt+C A\" = \"space.next\"\n";
  const std::vector<std::pair<std::string, std::string>> given = {
      {"[macos]\n\"Mod+Alt+C\" = \"tab.new\"\n" + sequence, "tab.new"},
      {"[all]\n\"Mod+Alt+C\" = \"tab.new\"\n[macos]\n" + sequence, "tab.new"},
      {"[macos]\n\"Mod+Alt+C\" = \"user.board\"\n" + sequence, "user.board"},
  };
  for (const auto& [file, holder] : given) {
    const KeybindingsResolved theirs = Resolve(file);
    Check(!keeps(file) && theirs.Find(Chord("Mod+Alt+C"))->taken_from == holder && theirs.Find(Chord("Mod+Alt+C"))->taken_from_line, "it was " + holder + "'s: " + file);
  }
}

}  // namespace

int main() {
  InEffect();
  Recording();
  Clashes();
  Priority();
  Resetting();
  Refusals();
  Moving();
  ResetKeepsOtherLines();
  RecordKeepsOtherLines();
  SectionLimit();
  LinesNotTaken();
  SharedKeysAndSpellings();
  IgnoredAlias();
  NothingElseGains();
  LinesPastTheLimit();
  ResetBorrowedThenOwn();
  ByteOrderMark();
  MoveReplays();
  MoveFailures();
  MoveKeepsItsRecord();
  MoveWriteRefused();
  MoveBeginsWhenTheFileReads();
  MoveBesideALineTheBrowserSkips();
  MoveSaysTheKeysTheFileAdds();
  MoveKeepsItsNotes();
  MoveWaitsForAFileItCanRead();
  EveryCommand();
  SequencesNotActing();
  SequencesActing();
  SequencesAndTheFallbackKey();
  SequencesAndOtherLines();
  SequencesAndGivenKeys();
  SequencesAndTheLineLimit();
  std::printf("keybindings_edit: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
