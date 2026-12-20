// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/keybindings_edit.h"

#include <algorithm>
#include <map>
#include <set>
#include <utility>

#include "native/core/config/command_registry.h"
#include "native/core/config/internal.h"
#include "native/core/config/loader.h"
#include "native/core/config/toml.h"

namespace crescent::config {
namespace {

constexpr std::string_view kAllSection = "all";
constexpr char kCannot[] = "Settings can't make this change in keybindings.toml; edit the file";
// A note for the person above the lines the one-time move writes. Nothing reads it: that the move happened is kept by the browser, not in the file.
constexpr std::string_view kMovedMarker = "# Moved from Settings › Shortcuts";
constexpr char kRecordUnreadable[] = "Crescent can't read Shortcuts Move.json in its data folder, so it is not changing your shortcuts";
constexpr char kRecordUnwritable[] = "Crescent can't write Shortcuts Move.json in its data folder, so it is not changing your shortcuts";
// The file already holds the moved shortcuts; only the note that they were moved is missing. The next try writes it.
constexpr char kDoneUnwritable[] = "Your shortcuts were written, but Crescent couldn't record that the move finished";
// The move stopped before its write, and the file is neither what it was planned from nor what it would have written.
constexpr char kKeptTheirs[] =
    "Your shortcuts from Settings were not moved because keybindings.toml changed first; Crescent kept the file as you wrote it";

std::string_view SectionOf(Os os) { return os == Os::kMac ? "macos" : os == Os::kLinux ? "linux" : "windows"; }

KeyOrigin OriginOf(KeySource source) {
  if (source == KeySource::kFile) return KeyOrigin::kFile;
  return source == KeySource::kPreset ? KeyOrigin::kPreset : KeyOrigin::kDefault;
}

// The command a line names: the text of a plain line, or `command` of a table. None for a value that is neither.
std::optional<std::string> LineCommand(const Value& value) {
  if (value.IsString()) return value.string_value();
  if (!value.IsTable()) return std::nullopt;
  const Value* command = value.Find("command");
  if (!command || !command->IsString()) return std::nullopt;
  return command->string_value();
}

Value LineValue(const std::string& id, std::optional<CommandPriority> priority) {
  if (!priority || id.empty()) return Value::MakeString(id);
  Value table = Value::MakeTable();
  table.Set("command", Value::MakeString(id));
  table.Set("priority", Value::MakeString(std::string(CommandPriorityName(*priority))));
  return table;
}

// The chord as a file may hold it and this system lets Crescent have it; else why not.
std::string ChordProblem(const KeyChord& chord, Os os) {
  const ParsedChord parsed = ParseKeyChord(KeyChordText(chord, os), os);
  if (!parsed.chord) return parsed.problem;
  if (const auto use = ReservedKeyUse(chord, os)) return KeyChordText(chord, os) + " " + std::string(*use) + ", so Crescent can't use it";
  return {};
}

// The command that ships with each key (the first of the registry, for a key written twice). Each change looks up every key many times, so the table is read
// from the registry once.
const std::map<KeyChord, std::string_view>& ShippedHolders(Os os) {
  static const auto* const tables = [] {
    auto* made = new std::map<Os, std::map<KeyChord, std::string_view>>;
    for (Os each : {Os::kMac, Os::kLinux, Os::kWindows}) {
      std::map<KeyChord, std::string_view>& table = (*made)[each];
      for (const CommandInfo& command : Commands()) {
        for (KeyChord& chord : DefaultKeyChords(command, each)) table.emplace(std::move(chord), command.id);
      }
    }
    return made;
  }();
  return tables->find(os)->second;
}

// What a key does with one text of the file: the id it runs (empty: turned off; none: nothing names it) and who gets it first.
struct Effect {
  std::optional<std::string> id;
  CommandPriority priority = CommandPriority::kBrowser;
  bool operator==(const Effect&) const = default;
  bool Runs(const std::set<std::string>& ids) const { return id && ids.contains(*id); }
  // The key runs a command that is not one of `ids`.
  bool RunsAnother(const std::set<std::string>& ids) const { return id && !id->empty() && !ids.contains(*id); }
};

CommandPriority UsualPriority(std::string_view id) {
  const CommandInfo* command = FindCommand(id);
  return command ? command->priority : CommandPriority::kBrowser;
}

Effect EffectOf(const KeybindingsResolved& resolved, Os os, const KeyChord& chord) {
  if (const KeyBinding* binding = resolved.Find(chord)) return {binding->id, binding->id.empty() ? CommandPriority::kBrowser : binding->priority};
  const std::optional<std::string> shipped = HolderOfKey(resolved, os, chord);
  if (!shipped) return {};
  return {*shipped, UsualPriority(*shipped)};
}

// Every key either text can say anything about: the shipped keys and the ones the two texts name.
std::set<KeyChord> ChordsNamed(Os os, const KeybindingsResolved& before, const KeybindingsResolved& after) {
  std::set<KeyChord> chords;
  for (const auto& [chord, id] : ShippedHolders(os)) chords.insert(chord);
  for (const KeybindingsResolved* resolved : {&before, &after}) {
    for (const KeyBinding& binding : resolved->keys) chords.insert(binding.chord);
  }
  return chords;
}

// One line of a section that names a key: `command` is what it names ("" turns the key off), none for a value that names nothing. `accepted`: the browser takes
// the line as a binding (AcceptedKeybindingLines). A line it does not take (an unknown field or command, a key the system keeps) is the person's alone.
struct SectionLine {
  std::string written;
  KeyChord chord;
  std::optional<std::string> command;
  bool accepted = false;
};

// A line Settings may change for these commands: one the browser takes that binds one of them, or that turns the key off. Nothing else is ever rewritten.
bool Ours(const SectionLine& line, const std::set<std::string>& ids) {
  return line.accepted && line.command && (line.command->empty() || ids.contains(*line.command));
}

// The file being changed. Only this system's section is ever edited, one line at a time; the first edit that cannot be made stops the change (`problem`).
class Draft {
 public:
  Draft(std::string text, Os os, std::span<const std::string> entry_ids) : text_(std::move(text)), os_(os), entry_ids_(entry_ids) {
    // The layers below the file's lines: the shipped keys with its preset and group switches.
    const ParseResult parsed = Parse(text_);
    Value below = Value::MakeTable();
    for (const char* key : {"preset", "omit_defaults"}) {
      if (const Value* value = parsed.value.Find(key)) below.Set(key, *value);
    }
    std::string layers;
    if (SerializeDocument(below, &layers)) below_ = ResolveKeybindings(layers, os_, entry_ids_);
  }

  const std::string& text() const { return text_; }
  const std::string& problem() const { return problem_; }
  bool failed() const { return !problem_.empty(); }
  Os os() const { return os_; }
  // The file as it reads beneath its sequences. Every change is made and checked on this, so that it holds when a sequence goes.
  KeybindingsResolved Resolved() const { return ResolveKeybindingsBeneathSequences(text_, os_, entry_ids_); }
  // The file as the browser reads it, which says what chords sequences have.
  KeybindingsResolved AsRead() const { return ResolveKeybindings(text_, os_, entry_ids_); }

  // The id a key runs without any line of the file; empty for none.
  std::string Below(const KeyChord& chord) const { return HolderOfKey(below_, os_, chord).value_or(std::string()); }
  // The key is as it is without any line of the file: with the command it ships with, at that command's own priority.
  bool IsBelow(const KeyChord& chord, const Effect& effect) const {
    const std::string below = Below(chord);
    return !below.empty() && effect == Effect{below, UsualPriority(below)};
  }

  // The shipped and preset keys of a command.
  std::vector<KeyChord> ShippedKeys(std::string_view id) const {
    std::vector<KeyChord> keys;
    if (const CommandInfo* command = FindCommand(id)) keys = DefaultKeyChords(*command, os_);
    for (const KeyBinding& binding : below_.keys) {
      if (binding.id == id && std::ranges::find(keys, binding.chord) == keys.end()) keys.push_back(binding.chord);
    }
    return keys;
  }

  // The lines of a section that name a key, in the order they are written.
  std::vector<SectionLine> Lines(std::string_view section) const {
    std::vector<SectionLine> lines;
    const ParseResult parsed = Parse(text_);
    const Value* table = parsed.ok ? parsed.value.Find(section) : nullptr;
    if (!table || !table->IsTable()) return lines;
    const std::set<std::string> accepted = AcceptedKeybindingLines(text_, section, os_, entry_ids_);
    for (size_t i = 0; i < table->size(); ++i) {
      if (const ParsedChord line = ParseKeyChord(table->key(i), os_); line.chord) {
        lines.push_back({table->key(i), *line.chord, LineCommand(table->item(i)), accepted.contains(table->key(i))});
      }
    }
    return lines;
  }
  // This system's lines for a chord, however each is spelled.
  std::vector<SectionLine> OwnLines(const KeyChord& chord) const {
    std::vector<SectionLine> lines = Lines(SectionOf(os_));
    std::erase_if(lines, [&](const SectionLine& line) { return line.chord != chord; });
    return lines;
  }
  bool HasLine(const KeyChord& chord) const {
    if (!OwnLines(chord).empty()) return true;
    return std::ranges::any_of(Lines(kAllSection), [&](const SectionLine& line) { return line.chord == chord; });
  }

  // The value of this system's line `written`, which is added when there is none.
  void Write(const std::string& written, const Value& value) {
    if (failed() || RefuseInlineSection()) return;
    Take(SetValue(text_, {std::string(SectionOf(os_)), written}, value));
  }

  // This system's line for the chord says `value`: the line in use is changed where it is, else a line is added to the section. `ids` are the commands whose
  // lines may be changed (Ours).
  void Set(const KeyChord& chord, const Value& value, const std::set<std::string>& ids) {
    if (failed()) return;
    const std::vector<SectionLine> lines = OwnLines(chord);
    if (lines.empty()) {
      Write(KeyChordText(chord, os_), value);
      return;
    }
    const KeybindingsResolved resolved = Resolved();
    const KeyBinding* used = resolved.Find(chord);
    auto line = std::ranges::find_if(lines, [&](const SectionLine& each) { return each.accepted && used && used->written == each.written; });
    if (line == lines.end()) line = std::ranges::find_if(lines, [&](const SectionLine& each) { return Ours(each, ids); });
    if (line == lines.end() || !Ours(*line, ids)) {
      const bool another = std::ranges::any_of(lines, [&](const SectionLine& each) { return each.command && !each.command->empty() && !ids.contains(*each.command); });
      Refuse(another ? "Settings can't change this key without changing another command's line in keybindings.toml; edit the file" : kCannot);
      return;
    }
    Write(line->written, value);
  }

  void Remove(const std::string& written) {
    if (failed() || RefuseInlineSection()) return;
    Take(RemoveValue(text_, {std::string(SectionOf(os_)), written}, /*keep_comment=*/true));
  }

  // `id` no longer has this key, on this system.
  void GiveUp(const KeyChord& chord, const std::string& id) {
    const std::string below = Below(chord);
    if (below == id) {  // its own shipped or preset key: turned off
      Set(chord, Value::MakeString(std::string()), {id});
      return;
    }
    Draft without = *this;
    for (const SectionLine& line : OwnLines(chord)) {
      if (line.accepted && line.command == id) without.Remove(line.written);
    }
    // Without its line the key can still run something: by a line of [all], or by one the browser was ignoring behind it. Unless that only hands the key back to
    // the command it ships with, the line in use stays and says what the key does otherwise, so no command gains it and the ignored line stays ignored.
    if (!without.failed()) {
      const Effect then = EffectOf(without.Resolved(), os_, chord);
      if (then.id && !then.id->empty() && !without.IsBelow(chord, then)) {
        Set(chord, Value::MakeString(below), {id});
        return;
      }
    }
    *this = std::move(without);
  }

  // Writes the comment that says where the lines for `added` came from, above the first of them.
  void Mark(const std::set<KeyChord>& added) {
    if (failed()) return;
    internal::Layout layout;
    const ParseResult parsed = internal::ParseWithLayout(text_, ParseOptions(), &layout);
    for (const internal::KeyValInfo& line : layout.keyvals) {
      Path path = line.header < 0 ? Path() : layout.headers[static_cast<size_t>(line.header)].path;
      path.insert(path.end(), line.key.begin(), line.key.end());
      if (!parsed.ok || path.size() < 2 || path[0] != SectionOf(os_)) continue;
      const ParsedChord chord = ParseKeyChord(path[1], os_);
      if (!chord.chord || !added.contains(*chord.chord)) continue;
      size_t indent = line.line_begin;
      while (indent < text_.size() && (text_[indent] == ' ' || text_[indent] == '\t')) ++indent;
      const std::string_view eol = text_.find("\r\n") != std::string::npos ? "\r\n" : "\n";
      text_.insert(line.line_begin, text_.substr(line.line_begin, indent - line.line_begin) + std::string(kMovedMarker) + std::string(eol));
      return;
    }
  }

  void Refuse(std::string why) {
    if (!failed()) problem_ = std::move(why);
  }

 private:
  // The editor would write an inline table again as a whole, with its other entries' spelling and spacing changed.
  bool RefuseInlineSection() {
    internal::Layout layout;
    const ParseResult parsed = internal::ParseWithLayout(text_, ParseOptions(), &layout);
    const bool inline_section = parsed.ok && std::ranges::any_of(layout.keyvals, [&](const internal::KeyValInfo& line) {
      return line.header < 0 && line.inline_table && line.key.size() == 1 && line.key[0] == SectionOf(os_);
    });
    if (inline_section) {
      Refuse("Settings can't change keys written as an inline table in keybindings.toml; write them as a [" + std::string(SectionOf(os_)) + "] section");
    }
    return inline_section;
  }

  void Take(EditResult edit) {
    if (edit.status != EditStatus::kOk) {
      Refuse("keybindings.toml is written in a way Settings can't change; edit the file (" + edit.message + ")");
      return;
    }
    text_ = std::move(edit.text);
  }

  std::string text_;
  Os os_;
  std::span<const std::string> entry_ids_;
  KeybindingsResolved below_;
  std::string problem_;
};

// No command but `ids` gains, loses or changes a key. The one exception: a key one of `ids` gives up may go back to the command it ships with.
bool OthersKept(const Draft& draft, const std::set<std::string>& ids, const KeyChord& chord, const Effect& was, const Effect& now) {
  if (was == now) return true;
  if (was.RunsAnother(ids)) return false;
  return !now.RunsAnother(ids) || (was.Runs(ids) && draft.IsBelow(chord, now));
}

// The chord is the first of a sequence in the file: it does nothing alone, and no line of one chord can change that.
bool StartsSequence(const KeybindingsResolved& resolved, const KeyChord& chord) {
  const KeyBinding* binding = resolved.Find(chord);
  return binding && binding->starts_sequence;
}

// Every change is read back as the browser will read it before it is written: `meant` says whether a key may do what it now does, given what it did.
template <typename Meant>
void Verify(Draft& draft, const KeybindingsResolved& before, std::set<KeyChord> also, const Meant& meant) {
  if (draft.failed()) return;
  const KeybindingsResolved after = draft.Resolved();
  also.merge(ChordsNamed(draft.os(), before, after));
  for (const KeyChord& chord : also) {
    if (!meant(chord, EffectOf(before, draft.os(), chord), EffectOf(after, draft.os(), chord))) {
      draft.Refuse(kCannot);
      return;
    }
  }
}

void MoveSaved(Draft& draft, std::vector<SavedKey> saved, std::vector<std::string>& skipped) {
  const Os os = draft.os();
  if (saved.empty()) return;
  const KeybindingsResolved before = draft.Resolved();
  const KeybindingsResolved read = draft.AsRead();
  std::map<KeyChord, Effect> added;  // what each new line is to do
  std::ranges::sort(saved, {}, &SavedKey::id);
  std::vector<SavedKey> moving;
  // The new keys first: a choice may have taken a shipped key of another command that moved too.
  for (const SavedKey& choice : saved) {
    if (!choice.chord) {
      moving.push_back(choice);
      continue;
    }
    const std::string chord = KeyChordText(*choice.chord, os);
    if (const std::string why = ChordProblem(*choice.chord, os); !why.empty()) {
      skipped.push_back("The key saved in Settings for " + choice.id + " was not moved: " + why);
      continue;
    }
    if (StartsSequence(read, *choice.chord)) {
      skipped.push_back("The key saved in Settings for " + choice.id + " was not moved: " + chord + " starts a sequence in keybindings.toml");
      continue;
    }
    if (draft.HasLine(*choice.chord)) {
      // What the key does as the file stands, also where its line is one the browser skips: the shipped command at its own priority.
      const Effect used = EffectOf(draft.Resolved(), os, *choice.chord);
      const std::string priority = "\"" + std::string(CommandPriorityName(choice.priority)) + "\"";
      if (used.id != choice.id) {
        skipped.push_back("The file's own line for " + chord + " is used, so the key saved in Settings for " + choice.id + ", with priority " + priority +
                          ", was not moved");
        continue;
      }
      if (used.priority != choice.priority) {
        skipped.push_back("The file's own line for " + chord + " is used, so the priority " + priority + " saved in Settings for " + choice.id +
                          " was not moved");
      }
    } else {
      draft.Set(*choice.chord, LineValue(choice.id, choice.priority), {choice.id});
      added[*choice.chord] = {choice.id, choice.priority};
    }
    moving.push_back(choice);
  }
  for (const SavedKey& choice : moving) {
    for (const KeyChord& chord : draft.ShippedKeys(choice.id)) {
      if (chord == choice.chord || draft.Below(chord) != choice.id || ReservedKeyUse(chord, os)) continue;
      // A line wins; what that leaves the command is said below. For a key a sequence has taken, only a line that counts: one of this section, which cannot be
      // written over, or one the reader takes.
      if (const KeyBinding* first = read.Find(chord); first && first->starts_sequence) {
        if (first->taken_from_line || !draft.OwnLines(chord).empty()) continue;
      } else if (draft.HasLine(chord)) {
        continue;
      }
      draft.Set(chord, Value::MakeString(std::string()), {choice.id});
      added[chord] = {std::string()};
    }
  }
  std::set<KeyChord> chords;
  for (const auto& [chord, effect] : added) chords.insert(chord);
  if (!chords.empty()) draft.Mark(chords);
  Verify(draft, before, chords, [&](const KeyChord& chord, const Effect& was, const Effect& now) {
    const auto line = added.find(chord);
    return now == (line == added.end() ? was : line->second);
  });
  // A choice replaced every key of its command, but a line already in the file wins: each key that leaves a moved command with is said.
  const KeybindingsResolved after = draft.Resolved();
  for (const SavedKey& choice : moving) {
    for (const CommandKey& key : KeysInEffect(after, os, choice.id)) {
      if (key.chord == choice.chord || !draft.HasLine(key.chord)) continue;
      skipped.push_back("The file's own line for " + KeyChordText(key.chord, os) + " is used, so " + choice.id +
                        " also has that key; the choice saved in Settings did not include it");
    }
  }
}

void Record(Draft& draft, const KeybindingsChange& change, KeybindingsChanged& out) {
  const Os os = draft.os();
  const std::set<std::string> ids = {change.id};
  const KeybindingsResolved resolved = draft.Resolved();
  std::set<KeyChord> chords;
  if (change.chord) {
    chords.insert(*change.chord);
    if (std::string why = ChordProblem(*change.chord, os); !why.empty()) {
      draft.Refuse(std::move(why));
      return;
    }
    if (StartsSequence(draft.AsRead(), *change.chord)) {
      draft.Refuse(KeyChordText(*change.chord, os) + " starts a sequence in keybindings.toml; edit the file to use it alone");
      return;
    }
    std::optional<std::string> holder = HolderOfKey(resolved, os, *change.chord);
    const bool system = !holder && std::ranges::find(change.system_keys, *change.chord) != change.system_keys.end();
    bool taken = system || (holder && !holder->empty() && *holder != change.id);
    // Every spelling of the chord counts ("Mod+J", "cmd+j"). What [all] and this section make of it is `holder`; a line of this section that names another command
    // without taking effect (behind a "" of another spelling, or a command commands.jsonc does not have now) is in the way too, unless the key runs this one.
    if (!taken && holder != change.id) {
      for (const SectionLine& line : draft.OwnLines(*change.chord)) {
        if (!taken && line.command && !line.command->empty() && *line.command != change.id) {
          holder = *line.command;
          taken = true;
        }
      }
    }
    if (taken) {
      out.taken = TakenKey{*change.chord, holder.value_or(std::string())};
      draft.Refuse(KeyChordText(*change.chord, os) + " is already used");
      return;
    }
  }
  const std::vector<CommandKey> before = KeysInEffect(resolved, os, change.id);
  if (change.chord) draft.Set(*change.chord, LineValue(change.id, change.priority), ids);
  for (const CommandKey& key : before) {
    if (key.chord != change.chord) draft.GiveUp(key.chord, change.id);
  }
  // The command has the new key and no other, and no other command's keys moved but for the ones it borrowed.
  const Effect wanted = {change.id, change.priority.value_or(UsualPriority(change.id))};
  Verify(draft, resolved, chords, [&](const KeyChord& chord, const Effect& was, const Effect& now) {
    if (!OthersKept(draft, ids, chord, was, now)) return false;
    if (chord == change.chord) return now == wanted;
    if (was.id == change.id) return now.id != change.id;
    return now == was;
  });
}

void Priority(Draft& draft, const KeybindingsChange& change) {
  const KeybindingsResolved before = draft.Resolved();
  if (!change.chord || !change.priority || HolderOfKey(before, draft.os(), *change.chord) != change.id || StartsSequence(draft.AsRead(), *change.chord)) {
    draft.Refuse("That key no longer runs this command");
    return;
  }
  draft.Set(*change.chord, LineValue(change.id, change.priority), {change.id});
  const Effect wanted = {change.id, *change.priority};
  Verify(draft, before, {*change.chord},
         [&](const KeyChord& chord, const Effect& was, const Effect& now) { return now == (chord == *change.chord ? wanted : was); });
}

// The keys of `ids` on this system go back to the shipped and preset ones: this system's lines for them go, and where a line of [all] would still change them,
// a line of this system's section says otherwise ("" for a key [all] adds, so that no other command gains it).
void Reset(Draft& draft, const std::set<std::string>& ids) {
  const Os os = draft.os();
  const KeybindingsResolved before = draft.Resolved();
  // This system's lines that are these commands': the ones that bind them, and the "" lines of their keys. Only lines the browser takes.
  std::map<KeyChord, std::vector<std::string>> theirs;
  for (const SectionLine& line : draft.Lines(SectionOf(os))) {
    if (!line.accepted || !line.command) continue;
    if (line.command->empty() ? ids.contains(draft.Below(line.chord)) : ids.contains(*line.command)) theirs[line.chord].push_back(line.written);
  }
  Draft without = draft;
  for (const auto& [chord, lines] : theirs) {
    for (const std::string& written : lines) without.Remove(written);
  }
  if (without.failed()) {
    draft.Refuse(without.problem());
    return;
  }
  const KeybindingsResolved bare = without.Resolved();
  std::map<KeyChord, std::string> overrides;  // the keys this system's section still has to say something about
  for (const KeyChord& chord : ChordsNamed(os, before, bare)) {
    const std::string below = draft.Below(chord);
    const Effect then = EffectOf(bare, os, chord);
    // Only a removed line kept a command from this key: [all]'s line, or one the browser was ignoring behind it, would now give it away.
    const bool woken = theirs.contains(chord) && then != EffectOf(before, os, chord);
    if (!ids.contains(below)) {
      if (then.Runs(ids)) {
        overrides[chord] = std::string();  // [all] gives one of them a key it does not ship with
      } else if (woken && then.RunsAnother(ids) && !draft.IsBelow(chord, then)) {
        overrides[chord] = below;
      }
      continue;
    }
    const KeyBinding* line = bare.Find(chord);
    const bool written = line && line->source == KeySource::kFile;
    if (then.id == below ? written && then.priority != UsualPriority(below)
        : then.id == std::string() ? written
                                   // Another command that has the key now keeps it.
                                   : then.id && (ids.contains(*then.id) || woken)) {
      overrides[chord] = below;
    }
  }
  for (const auto& [chord, lines] : theirs) {
    const auto wanted = overrides.find(chord);
    size_t kept = lines.size();
    if (wanted != overrides.end()) {  // the line in use says it where it stands
      const KeyBinding* used = before.Find(chord);
      const auto found = std::ranges::find(lines, used ? used->written : std::string());
      kept = found == lines.end() ? 0 : static_cast<size_t>(found - lines.begin());
      draft.Write(lines[kept], Value::MakeString(wanted->second));
      overrides.erase(wanted);
    }
    for (size_t i = 0; i < lines.size(); ++i) {
      if (i != kept) draft.Remove(lines[i]);
    }
  }
  for (const auto& [chord, id] : overrides) draft.Set(chord, Value::MakeString(id), ids);
  // Their keys are the shipped and preset ones, and nothing else moved. A key of theirs another command's line takes stays with it.
  Verify(draft, before, {}, [&](const KeyChord& chord, const Effect& was, const Effect& now) {
    if (!OthersKept(draft, ids, chord, was, now)) return false;
    if (ids.contains(draft.Below(chord))) return draft.IsBelow(chord, now) || (now == was && now.RunsAnother(ids));
    return !now.Runs(ids);
  });
}

// What a move record keeps of the sentences about what was left out: so many at most, each cut between two characters.
std::vector<std::string> BoundedNotes(std::vector<std::string> notes) {
  if (notes.size() > kMaxMoveNotes) notes.resize(kMaxMoveNotes);
  for (std::string& note : notes) {
    if (note.size() <= kMaxMoveNoteBytes) continue;
    size_t end = kMaxMoveNoteBytes;
    while (end > 0 && (static_cast<unsigned char>(note[end]) & 0xC0) == 0x80) --end;
    note.resize(end);
  }
  return notes;
}

// The sequences and other triggers that do something with this text, in the order of their lines, with all that says what each runs. Where a line is written and
// how are left out: a change may move it.
std::vector<KeyBinding> ActingTriggers(std::string_view text, Os os, std::span<const std::string> entry_ids) {
  std::vector<KeyBinding> acting;
  for (KeyBinding binding : ResolveKeybindings(text, os, entry_ids).triggers) {
    if (!KeyTriggerActs(binding.trigger.kind)) continue;
    binding.line = 0;
    binding.written.clear();
    acting.push_back(std::move(binding));
  }
  return acting;
}

// Every line of `before` that is not part of a line the browser took from this system's section, as the file was before any edit, is still in `after`, byte for
// byte and in order. The edits only ever pick lines the browser takes, but an edit can make it take a line it did not (one past the section's limit that a removal
// brings inside it): this holds for every change, whatever the edits did.
bool KeepsOtherLines(std::string_view before, std::string_view after, Os os, std::span<const std::string> entry_ids) {
  // A byte order mark is the file's, not its first line's: it stays as it was, at the start, and the lines are compared after it.
  constexpr std::string_view kBom = "\xEF\xBB\xBF";
  const bool bom = before.starts_with(kBom);
  if (after.starts_with(kBom) != bom) return false;
  if (bom) {
    before.remove_prefix(kBom.size());
    after.remove_prefix(kBom.size());
  }
  internal::Layout layout;
  if (!internal::ParseWithLayout(before, ParseOptions(), &layout).ok) return false;
  const std::set<std::string> accepted = AcceptedKeybindingLines(before, SectionOf(os), os, entry_ids);
  std::vector<std::pair<size_t, size_t>> ours;  // where each of those lines begins and ends, in the order they are written
  for (const internal::KeyValInfo& line : layout.keyvals) {
    Path path = line.header < 0 ? Path() : layout.headers[static_cast<size_t>(line.header)].path;
    path.insert(path.end(), line.key.begin(), line.key.end());
    if (path.size() == 2 && path[0] == SectionOf(os) && accepted.contains(path[1])) ours.emplace_back(line.line_begin, line.line_end);
  }
  auto own = ours.begin();
  size_t in_after = 0;
  for (size_t begin = 0; begin < before.size();) {
    const size_t newline = before.find('\n', begin);
    const bool ended = newline != std::string_view::npos;
    const size_t next = ended ? newline + 1 : before.size();
    const std::string_view line = before.substr(begin, next - begin);
    while (own != ours.end() && own->second <= begin) ++own;
    const bool theirs = own == ours.end() || next <= own->first;  // none of those lines is on it
    begin = next;
    if (!theirs) continue;
    for (;;) {
      if (in_after >= after.size()) return false;
      const size_t found = after.find('\n', in_after);
      const std::string_view other = after.substr(in_after, found == std::string_view::npos ? found : found + 1 - in_after);
      in_after += other.size();
      // The file's last line may have had no line end, and gets one when a line is added after it.
      if (other == line || (!ended && other.starts_with(line) && (other.substr(line.size()) == "\n" || other.substr(line.size()) == "\r\n"))) break;
    }
  }
  return true;
}

}  // namespace

std::optional<std::string> HolderOfKey(const KeybindingsResolved& resolved, Os os, const KeyChord& chord) {
  if (const KeyBinding* binding = resolved.Find(chord)) return binding->id;
  const std::map<KeyChord, std::string_view>& shipped = ShippedHolders(os);
  const auto found = shipped.find(chord);
  if (found == shipped.end()) return std::nullopt;
  return std::string(found->second);
}

bool KeepsFallbackKey(const KeybindingsResolved& resolved, Os os, std::string_view id) {
  return !KeysInEffect(resolved, os, id).empty() || std::ranges::any_of(resolved.keys, [&](const KeyBinding& binding) { return binding.taken_from == id; });
}

std::vector<CommandKey> KeysInEffect(const KeybindingsResolved& resolved, Os os, std::string_view id) {
  std::vector<CommandKey> keys;
  if (id.empty()) return keys;
  const CommandInfo* command = FindCommand(id);
  const std::vector<KeyChord> shipped = command ? DefaultKeyChords(*command, os) : std::vector<KeyChord>();
  // Adds the chord when it runs `id`: by what the file made of it, or untouched as a shipped key.
  auto consider = [&](const KeyChord& chord) {
    if (std::ranges::any_of(keys, [&](const CommandKey& key) { return key.chord == chord; })) return;
    if (const KeyBinding* binding = resolved.Find(chord)) {
      if (binding->id == id) keys.push_back({chord, OriginOf(binding->source)});
    } else if (std::ranges::find(shipped, chord) != shipped.end()) {
      keys.push_back({chord, KeyOrigin::kDefault});
    }
  };
  if (const ShownKey* shown = resolved.Shown(id); shown && shown->chord) consider(*shown->chord);
  std::vector<const KeyBinding*> lines;
  for (const KeyBinding& binding : resolved.keys) {
    if (binding.id == id && binding.source == KeySource::kFile) lines.push_back(&binding);
  }
  std::ranges::stable_sort(lines, {}, [](const KeyBinding* binding) { return binding->line; });
  for (const KeyBinding* line : lines) consider(line->chord);
  for (const KeyChord& chord : shipped) consider(chord);
  for (const KeyBinding& binding : resolved.keys) {
    if (binding.id == id) consider(binding.chord);
  }
  return keys;
}

KeybindingsChanged ChangeKeybindings(const std::optional<std::string>& existing, Os os, std::span<const std::string> entry_ids,
                                     const KeybindingsChange& change) {
  using Kind = KeybindingsChange::Kind;
  KeybindingsChanged out;
  const std::string start = existing ? *existing : NewFileHeader(kKeybindingsFileName);
  if (const ParseResult parsed = Parse(start); !parsed.ok) {
    out.problem = "keybindings.toml has a mistake on line " + std::to_string(parsed.error.line);
    return out;
  }
  Draft draft(start, os, entry_ids);

  const bool known = FindCommand(change.id) || std::ranges::find(entry_ids, change.id) != entry_ids.end();
  if ((change.kind == Kind::kRecord || change.kind == Kind::kPriority || change.kind == Kind::kReset) && !known) {
    draft.Refuse("This command cannot be changed");
  }
  if (!draft.failed()) {
    switch (change.kind) {
      case Kind::kMoveSaved:
        out.skipped = change.left_out;
        MoveSaved(draft, change.saved, out.skipped);
        break;
      case Kind::kRecord:
        Record(draft, change, out);
        break;
      case Kind::kPriority:
        Priority(draft, change);
        break;
      case Kind::kReset: {
        Reset(draft, {change.id});
        const KeybindingsResolved after = draft.AsRead();
        for (const KeyChord& chord : draft.ShippedKeys(change.id)) {
          const KeyBinding* line = after.Find(chord);
          if (draft.Below(chord) != change.id || !line || line->source != KeySource::kFile) continue;
          std::string holder = line->id;
          if (line->starts_sequence) {  // named by the first command its sequences run
            const auto sequence = std::ranges::find_if(after.triggers, [&](const KeyBinding& each) {
              return each.trigger.kind == KeyTriggerKind::kSequence && each.trigger.strokes.front() == chord;
            });
            if (sequence != after.triggers.end()) holder = sequence->id;
          }
          if (!holder.empty() && holder != change.id) out.still_taken.push_back({chord, holder});
        }
        break;
      }
      case Kind::kResetAll: {
        std::set<std::string> ids;
        for (const CommandInfo& command : Commands()) ids.insert(std::string(command.id));
        Reset(draft, ids);
        break;
      }
    }
  }
  if (!draft.failed() && !KeepsOtherLines(start, draft.text(), os, entry_ids)) draft.Refuse(kCannot);
  // A removed line can bring a sequence inside the section's limit, which would then take its first chord, a key just written among them.
  if (!draft.failed() && ActingTriggers(start, os, entry_ids) != ActingTriggers(draft.text(), os, entry_ids)) draft.Refuse(kCannot);
  if (draft.failed()) {
    out.problem = draft.problem();
    return out;
  }
  if (draft.text().size() > kMaxUserFileBytes) {
    out.problem = "keybindings.toml would be larger than 1 MiB";
    return out;
  }
  out.ok = true;
  out.changed = draft.text() != start;
  if (out.changed) out.text = draft.text();
  return out;
}

KeybindingsSaved RunShortcutsMove(ShortcutsMoveSteps& steps, const std::vector<std::string>& left_out) {
  const auto failed = [](std::string why) {
    KeybindingsSaved result;
    result.message = std::move(why);
    return result;
  };
  std::optional<ShortcutsMoveRecord> record;
  if (!steps.ReadRecord(&record)) return failed(kRecordUnreadable);
  if (record && record->done) {
    KeybindingsSaved before;
    before.ok = true;
    return before;
  }
  // The caller hears of success only once the record says the move is done.
  const auto finish = [&](ShortcutsMoveRecord now, KeybindingsSaved answer) {
    now.done = true;
    if (!steps.WriteRecord(now)) {
      KeybindingsSaved unrecorded = failed(answer.replaced ? kDoneUnwritable : kRecordUnwritable);
      unrecorded.replaced = answer.replaced;
      unrecorded.skipped = std::move(answer.skipped);
      return unrecorded;
    }
    answer.ok = true;
    return answer;
  };
  // The move of an earlier try is over without a write, the file being `now`. Its own write: what that left out is still left out. Anything else: the person's
  // text is kept, and the answer says so, beside the choices that could not be read.
  const auto over = [&](const ShortcutsMoveRecord& was, const std::string& now) {
    KeybindingsSaved answer;
    if (now == was.to) {
      answer.replaced = true;  // so a record that still can't be marked done does not say "not moved"
      answer.skipped = was.notes;
    } else {
      answer.skipped = {kKeptTheirs};
      answer.skipped.insert(answer.skipped.end(), left_out.begin(), left_out.end());
    }
    return finish(was, std::move(answer));
  };
  const bool again = record.has_value();  // an earlier try stopped before it was done
  if (again) {
    const std::optional<std::string> now = steps.HashKeys();
    if (!now) return failed("Crescent can't read keybindings.toml");
    // The write landed, or the person has saved since: nothing is written.
    if (*now != record->from) return over(*record, *now);
  }
  KeybindingsSaved plan = steps.Plan();
  if (again && !plan.from.empty() && plan.from != record->from) return over(*record, plan.from);
  if (!plan.ok) return plan;
  // A record that is there keeps what it says until it is done: no later try takes `from` from the file as it has become.
  const ShortcutsMoveRecord next = again ? *record : ShortcutsMoveRecord{plan.from, plan.changed ? plan.to : plan.from, false, BoundedNotes(plan.skipped)};
  if (!plan.changed) return finish(next, std::move(plan));
  if (!again && !steps.WriteRecord(next)) return failed(kRecordUnwritable);
  KeybindingsSaved written = steps.Write(next.from);
  if (written.ok) return finish(next, std::move(written));
  // Refused because the file did not look as it did, which a save and a mere change of its time both do: only the text tells them apart. Where it is no longer
  // `from`, the move is over, as for a try that finds it so.
  if (written.file_changed) {
    const std::optional<std::string> now = steps.HashKeys();
    if (now && *now != next.from) return over(next, *now);
  }
  // Nothing else is forgotten. The next try writes only where the file is still `from`.
  return written;
}

}  // namespace crescent::config
