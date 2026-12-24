// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/keybindings_lines.h"

#include <algorithm>
#include <map>
#include <set>
#include <utility>

#include "native/core/config/command_registry.h"
#include "native/core/config/mode_ids.h"
#include "native/core/config/toml.h"

namespace crescent::config {
namespace {

// What a key does by default on this system: the shipped keys, then what omit_defaults and the preset make of them.
struct Default {
  std::string id;  // empty: nothing
  CommandPriority priority = CommandPriority::kBrowser;
};
using Defaults = std::map<KeyChord, Default>;

Defaults DefaultsBelow(const KeybindingsReading& reading, Os os) {
  Defaults defaults;
  for (const CommandInfo& command : Commands()) {
    for (KeyChord& chord : DefaultKeyChords(command, os)) defaults.emplace(std::move(chord), Default{std::string(command.id), command.priority});
  }
  for (const KeyBinding& binding : reading.below) defaults.insert_or_assign(binding.chord, Default{binding.id, binding.priority});
  return defaults;
}

// A command by its name for people; an entry, a mod's panel or a boost's command, which the registry does not know, by its id.
std::string Named(std::string_view id) {
  if (const CommandInfo* command = FindCommand(id)) return std::string(command->description);
  if (id.starts_with(kModeKeyPrefix)) return "the mode " + std::string(id.substr(kModeKeyPrefix.size()));
  return std::string(id);
}

std::string OnThisSystem(Os os) {
  switch (os) {
    case Os::kMac:
      return "on this Mac";
    case Os::kLinux:
      return "on Linux";
    case Os::kWindows:
      return "on Windows";
  }
  return "here";
}

std::string Count(size_t count, std::string_view one, std::string_view many) { return std::to_string(count) + " " + std::string(count == 1 ? one : many); }

// Collects what is said of each line, then makes one note of it.
class Notes {
 public:
  void Add(size_t line, KeyLineKind kind, std::string text, bool changes_default = false, bool warning = false) {
    Line& at = lines_[line];
    at.kind = std::max(at.kind, kind);
    at.known = true;
    at.changes_default |= changes_default;
    at.warning |= warning;
    Say(at, std::move(text));
  }
  // The reader's words. A line that has a warning and nothing else is not used.
  void Warn(size_t line, std::string text) {
    Line& at = lines_[line];
    at.warning = true;
    if (!at.known) at.kind = KeyLineKind::kSkipped;
    Say(at, std::move(text));
  }
  void Tell(size_t line, std::string text) { Say(lines_[line], std::move(text)); }

  std::vector<KeyLineNote> Take() {
    std::vector<KeyLineNote> notes;
    notes.reserve(lines_.size());
    for (auto& [line, said] : lines_) {
      KeyLineNote note{line, said.kind, std::string(), said.changes_default, said.warning};
      for (const std::string& part : said.parts) {
        if (!note.note.empty()) note.note += "; ";
        note.note += part;
      }
      if (said.count > said.parts.size()) note.note += "; and " + std::to_string(said.count - said.parts.size()) + " more";
      notes.push_back(std::move(note));
    }
    return notes;
  }

 private:
  struct Line {
    KeyLineKind kind = KeyLineKind::kSame;
    bool changes_default = false;
    bool warning = false;
    bool known = false;  // Add said what a key of the line does
    std::vector<std::string> parts;
    size_t count = 0;
  };
  static void Say(Line& at, std::string text) {
    if (text.empty() || std::ranges::find(at.parts, text) != at.parts.end()) return;
    ++at.count;
    if (at.parts.size() < kMaxNotesOnOneLine) at.parts.push_back(std::move(text));
  }
  std::map<size_t, Line> lines_;
};

// A line that says what a chord does here.
void DescribeChord(const KeyBinding& binding, const Defaults& defaults, size_t beats, Notes& notes) {
  const auto found = defaults.find(binding.chord);
  const Default before = found == defaults.end() ? Default() : found->second;
  if (binding.target == KeyTarget::kNone) {
    if (!before.id.empty()) {
      notes.Add(binding.line, KeyLineKind::kTurnsOff, "was " + Named(before.id), true);
    } else if (beats != 0) {
      notes.Add(binding.line, KeyLineKind::kTurnsOff, "turns off line " + std::to_string(beats));
    } else {
      notes.Add(binding.line, KeyLineKind::kSame, "this key does nothing by default");
    }
    return;
  }
  if (before.id.empty()) {
    notes.Add(binding.line, KeyLineKind::kAdds, "adds a key for " + Named(binding.id));
  } else if (before.id != binding.id) {
    notes.Add(binding.line, KeyLineKind::kReplaces, "was " + Named(before.id), true);
  } else if (before.priority != binding.priority) {
    notes.Add(binding.line, KeyLineKind::kReplaces,
              "the default key, with priority " + std::string(CommandPriorityName(binding.priority)) + "; was " + std::string(CommandPriorityName(before.priority)), true);
  } else {
    notes.Add(binding.line, KeyLineKind::kSame, "the same as the default");
  }
}

}  // namespace

std::vector<KeyLineNote> DescribeKeybindingLines(std::string_view text, Os os, std::span<const std::string> entry_ids, std::span<const std::string> inert_entry_ids,
                                                 std::span<const SettingsKey> settings) {
  if (const ParseResult parsed = Parse(text); !parsed.ok) {
    return {KeyLineNote{parsed.error.line, KeyLineKind::kError, "column " + std::to_string(parsed.error.column) + ": " + parsed.error.message, false, true}};
  }
  const KeybindingsReading reading = ReadKeybindings(text, os, entry_ids, inert_entry_ids);
  const Defaults defaults = DefaultsBelow(reading, os);
  Notes notes;

  // ---- The two settings at the top ----
  if (reading.preset_line != 0) {
    if (reading.preset_keys == 0) {
      notes.Add(reading.preset_line, KeyLineKind::kSame, "the same as the default");
    } else {
      notes.Add(reading.preset_line, KeyLineKind::kPreset, "changes " + Count(reading.preset_keys, "default key", "default keys"), true);
    }
  }
  if (reading.omit_line != 0) {
    if (reading.omit_keys == 0) {
      notes.Add(reading.omit_line, KeyLineKind::kSame, "turns off no default key");
    } else {
      notes.Add(reading.omit_line, KeyLineKind::kOmits, "turns off " + Count(reading.omit_keys, "default key", "default keys"), true);
    }
  }

  // ---- The lines of [all] and of this system's section ----
  std::map<KeyTrigger, size_t> beaten;  // trigger -> [all]'s line for it, when that says it does something
  for (const KeybindingsRow& row : reading.rows) {
    if (row.use == KeyRowUse::kOverridden && row.binding.target != KeyTarget::kNone) beaten.emplace(row.binding.trigger, row.binding.line);
  }
  // A sequence takes its first key from what that did; the first line that starts with the key says so.
  std::map<KeyChord, const KeyBinding*> takes;
  for (const KeyBinding& key : reading.resolved.keys) {
    if (key.starts_sequence) takes.emplace(key.chord, &key);
  }
  const std::string_view own = os == Os::kMac ? "macos" : os == Os::kLinux ? "linux" : "windows";
  const std::set<size_t> past_sequences(reading.past_sequences.begin(), reading.past_sequences.end());
  std::set<size_t> warned;
  for (const KeyNote& warning : reading.warnings) warned.insert(warning.line);

  // A choice of Settings beats a key, or the first key of sequences: what the line would have done with it is not said, by the reader neither.
  std::map<KeyChord, std::string> chosen;
  for (KeybindingsClash& clash : KeybindingsClashes(reading.resolved, settings, os)) chosen.emplace(std::move(clash.chord), std::move(clash.text));
  std::set<std::pair<size_t, std::string>> unsaid;

  for (const KeybindingsRow& row : reading.rows) {
    const KeyBinding& binding = row.binding;
    const auto beats = beaten.find(binding.trigger);
    const size_t beats_line = beats == beaten.end() ? 0 : beats->second;
    switch (row.use) {
      case KeyRowUse::kOverridden:
        notes.Add(binding.line, KeyLineKind::kOverridden, "line " + std::to_string(row.by) + " in [" + std::string(own) + "] wins");
        continue;
      case KeyRowUse::kNotActedOn:
        notes.Add(binding.line, KeyLineKind::kNotActedOn, std::string());  // the reader's note says it
        continue;
      case KeyRowUse::kSkipped:
        if (past_sequences.contains(binding.line) && !warned.contains(binding.line)) {
          notes.Warn(binding.line, "ignored: there are more than " + std::to_string(kMaxKeySequences) + " sequences");
        } else {
          notes.Add(binding.line, KeyLineKind::kSkipped, std::string());  // the reader's warning says it
        }
        continue;
      case KeyRowUse::kUsed:
        break;
    }
    if (binding.trigger.kind == KeyTriggerKind::kChord || (binding.trigger.kind == KeyTriggerKind::kSequence && binding.target != KeyTarget::kNone)) {
      if (const auto choice = chosen.find(binding.trigger.strokes.front()); choice != chosen.end()) {
        notes.Add(binding.line, KeyLineKind::kOverridden, choice->second, /*changes_default=*/false, /*warning=*/true);
        unsaid.emplace(binding.line, KeyChordText(choice->first, os) + " no longer runs ");
        continue;
      }
    }
    if (binding.trigger.kind == KeyTriggerKind::kChord) {
      DescribeChord(binding, defaults, beats_line, notes);
      continue;
    }
    if (binding.target == KeyTarget::kNone) {
      if (!TriggerDefault(binding.trigger).empty()) {
        notes.Add(binding.line, KeyLineKind::kTurnsOff, std::string(), true);  // the reader's note says it
      } else if (beats_line != 0) {
        notes.Add(binding.line, KeyLineKind::kTurnsOff, "turns off line " + std::to_string(beats_line));
      } else {
        notes.Add(binding.line, KeyLineKind::kSame, "nothing to turn off");
      }
      continue;
    }
    if (binding.trigger.kind == KeyTriggerKind::kSequence) {
      const auto takes_key = takes.find(binding.trigger.strokes.front());
      const KeyBinding* first = takes_key == takes.end() || takes_key->second->line != binding.line ? nullptr : takes_key->second;
      const auto lost = first ? defaults.find(first->chord) : defaults.end();
      // Lines that turn the first key off by themselves say what it was.
      const bool off_by_line = first && first->taken_from_line && first->taken_from.empty();
      if (lost != defaults.end() && !lost->second.id.empty() && !off_by_line) {
        notes.Add(binding.line, KeyLineKind::kReplaces, KeyChordText(first->chord, os) + " no longer runs " + Named(lost->second.id) + "; it starts a sequence", true);
      } else {
        notes.Add(binding.line, KeyLineKind::kAdds, "adds a sequence for " + Named(binding.id));
      }
      continue;
    }
    if (!TriggerDefault(binding.trigger).empty()) {
      notes.Add(binding.line, KeyLineKind::kReplaces, std::string(), true);  // the reader's note says it
    } else {
      // Both buttons do something by default; a swipe up or down does not, and nor does a modifier held alone.
      std::string text = (binding.trigger.kind == KeyTriggerKind::kHold ? "adds a held key for " : "adds a swipe for ") + Named(binding.id);
      // These three go down before many clicks and shortcuts, and a person may wait a moment between the two.
      const std::string& key = binding.trigger.device;
      if (binding.trigger.kind == KeyTriggerKind::kHold && (key == "Cmd" || key == "Ctrl" || key == "Shift")) {
        text += "; holding " + key + " for a moment before a click or a shortcut runs it too, so hold:Alt or hold:Fn is the better choice";
      }
      notes.Add(binding.line, KeyLineKind::kAdds, text);
    }
  }
  for (size_t line : reading.past_keys) {
    if (!warned.contains(line)) notes.Warn(line, "ignored: there are more than " + std::to_string(kMaxKeybindingLines) + " keys in this section");
  }
  for (size_t line : reading.other_lines) notes.Add(line, KeyLineKind::kOtherSystem, "not used " + OnThisSystem(os));

  // ---- What the reader itself says, word for word ----
  for (const KeyNote& note : reading.resolved.notes) {
    const bool said = std::ranges::any_of(unsaid, [&note](const auto& of) { return of.first == note.line && note.text.starts_with(of.second); });
    if (!said) notes.Tell(note.line, note.text);
  }
  for (const KeyNote& warning : reading.warnings) notes.Warn(warning.line, warning.text);
  return notes.Take();
}

}  // namespace crescent::config
