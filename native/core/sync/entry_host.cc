// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/entry_host.h"

#include <algorithm>
#include <set>
#include <utility>

#include "native/core/config/code_item.h"
#include "native/core/config/secret_scan.h"
#include "native/core/config/toml.h"
#include "native/core/sync/crypto.h"
#include "native/core/sync/entry_modes.h"
#include "native/core/sync/entry_tables.h"
#include "native/core/sync/json.h"

namespace crescent::sync {

namespace {

using Action = EntryStep::Action;
using Question = EntryStep::Question;

constexpr char kCannotPlan[] = "What this computer and your others have could not be compared.";
constexpr char kRowsNotRead[] = "Your customizations cannot be read from your library now. An update of Crescent may be needed.";
constexpr char kNotesLost[] = "What Crescent remembered of your synced customizations was missing or old, so it asks about each one that differs.";
constexpr char kModesGone[] = "There is no modes folder in your config folder any more, so no mode syncs. Put it back. If the modes are gone for good, make an empty one, and Crescent asks about each.";
constexpr char kFolderChanged[] = "Your config folder is another one than before, or an older copy of it, so Crescent asks about each customization that differs.";

bool AsksFirst(const std::string& key) {
  const std::optional<EntryKind> kind = EntryKindOf(key);
  return kind && EntryAsksFirst(*kind);
}

// Why what the person said to take was not written, for the card of its question.
std::string RefusalOf(EntryWrite outcome) {
  switch (outcome) {
    case EntryWrite::kWritten:
    case EntryWrite::kNothing:
      return {};
    case EntryWrite::kReadOnly:
      return kEntryReadOnly;
    case EntryWrite::kChanged:
      return kEntryFileChanged;
    case EntryWrite::kNotPlain:
      return kEntryNotAFile;
    case EntryWrite::kNoCopy:
      return kEntryNoCopy;
    case EntryWrite::kNotNoted:
    case EntryWrite::kNoExchange:
    case EntryWrite::kNoFlush:
    case EntryWrite::kUnsettled:
    case EntryWrite::kFailed:
      return kEntryNotWritten;
  }
  return kEntryNotWritten;
}

bool Takes(const EntryStep& step) { return step.action == Action::kTake || step.action == Action::kRemove; }

Json ParseLoose(const std::string& text) {
  ParseOptions options;
  options.strict_keys = false;
  try {
    return ParseJson(text, options);
  } catch (...) {
    return Json();
  }
}
std::string Text(const Json& object, const char* key) {
  const Json* value = object.is_object() ? object.Get(key) : nullptr;
  return value && value->is_string() ? value->as_string() : std::string();
}
bool AnswerOk(const Json& answer) {
  const Json* ok = answer.is_object() ? answer.Get("ok") : nullptr;
  return ok && ok->is_bool() && ok->as_bool();
}
// The vault has these answers for a while, and nothing is wrong: it is moved or replaced, a first load runs, or this computer is being connected.
bool PassesByItself(const std::string& error) {
  static const std::set<std::string>* const all = new std::set<std::string>{"", "WRONG_VAULT", "NOT_LINKED", "NOT_CONNECTED", "QUEUE_BUSY", "MOVING", "MOVE_IN_PROGRESS", "HUB_MOVED"};
  return all->count(error) != 0;
}

// The modes folder as a whole. (What is wrong with one mode is its own reason.) That it is not there is none by itself: OnRows.
std::string ModesProblem(EntryFileState state) {
  switch (state) {
    case EntryFileState::kReady:
    case EntryFileState::kNotThere:
      return {};
    case EntryFileState::kNotPlain:
      return "modes is a link, or not a folder, so no mode syncs.";
    case EntryFileState::kTooLarge:
      return "The modes folder has too many files, so no mode syncs.";
    case EntryFileState::kUnreadable:
    case EntryFileState::kDoesNotParse:
      break;
  }
  return "The modes folder could not be read, so no mode syncs.";
}

std::string FileProblem(EntryFileState state, const std::string& file) {
  if (file == kEntryModesFile) return ModesProblem(state);
  switch (state) {
    case EntryFileState::kReady:
    case EntryFileState::kNotThere:
      return {};
    case EntryFileState::kNotPlain:
      return file + " is a link, or not a file of your own, so nothing in it syncs.";
    case EntryFileState::kUnreadable:
      return file + " could not be read, so nothing in it syncs.";
    case EntryFileState::kTooLarge:
      return file + " is too large, so nothing in it syncs.";
    case EntryFileState::kDoesNotParse:
      return file + " has a mistake that stops Crescent from reading it. Nothing in it syncs until it is fixed.";
  }
  return {};
}

std::string WriteProblem(EntryWrite outcome, const std::string& file) {
  switch (outcome) {
    case EntryWrite::kWritten:
    case EntryWrite::kNothing:
    case EntryWrite::kChanged:
      return {};
    case EntryWrite::kNotPlain:
      return file + " is a link, or not a file of your own, so a change from your other computers is not written.";
    case EntryWrite::kReadOnly:
      return file + " is read-only, so a change from your other computers is not written.";
    case EntryWrite::kNoCopy:
      return "A copy of " + file + " could not be kept, so a change from your other computers is not written.";
    case EntryWrite::kNotNoted:
      return "What Crescent remembers of your synced customizations could not be saved, so nothing syncs.";
    case EntryWrite::kNoExchange:
    case EntryWrite::kNoFlush:
      return "The disk of your config folder has no safe way to replace a file, so a change from your other computers is not written.";
    case EntryWrite::kUnsettled:
    case EntryWrite::kFailed:
      return file + " could not be written, so a change from your other computers waits.";
  }
  return {};
}

// How the quiet time and the retries know the text of the file.
std::string PayloadOf(const EntryFile& file) { return file.state == EntryFileState::kReady ? "text:" + file.text : "none"; }

// The file a step is about. That of a mode is its own.
std::string FileOf(const EntryStep& step) {
  const std::optional<EntryKey> key = ParseEntryKey(step.key);
  return key ? EntryFileName(*key) : std::string();
}

std::string Join(const std::vector<std::string>& items) {
  std::string all;
  for (const std::string& item : items) all += (all.empty() ? "" : ", ") + item;
  return all;
}

// The first `most` bytes of a text, and never half a character.
std::string Cut(const std::string& text, size_t most) {
  if (text.size() <= most) return text;
  size_t end = most;
  while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
  return text.substr(0, end) + "…";
}

constexpr size_t kMostShown = 60;  // bytes of one value, or of one name

// A version as a person reads it: the word without its quotes.
std::string Readable(const std::string& value) {
  if (value.empty()) return "deleted";
  const Json json = ParseLoose(value);
  return json.is_string() ? "“" + Cut(json.as_string(), kMostShown) + "”" : Cut(value, kMostShown);
}

// The same for a table, against the other version: the fields in which they differ, a few of them. A field that only the other one has is said to be missing.
std::string Readable(const std::string& value, const std::string& other) {
  constexpr size_t kMostFields = 3;
  const Json json = ParseLoose(value);
  if (!json.is_object()) return Readable(value);
  const Json others = ParseLoose(other);
  std::vector<std::string> fields;
  for (const auto& [key, field] : json.members()) {
    const Json* const same = others.is_object() ? others.Get(key) : nullptr;
    if (!same || CanonicalJson(*same) != CanonicalJson(field)) fields.push_back(key + " " + Readable(CanonicalJson(field)));
  }
  if (others.is_object()) {
    for (const auto& [key, field] : others.members()) {
      if (!json.Get(key)) fields.push_back("no " + key);
    }
  }
  std::string all;
  for (size_t i = 0; i < fields.size() && i < kMostFields; ++i) all += (i ? ", " : "") + fields[i];
  if (fields.size() > kMostFields) all += ", …";
  return all.empty() ? "nothing in it" : all;
}

std::string NameOf(const EntryShown& entry) { return Cut(entry.name.empty() ? entry.id : entry.name, kMostShown + 48); }  // (a menu's id, at most 48 bytes, stays whole)

EntryKind KindOf(const EntryShown& entry) {
  return EntryKindOf(entry.key).value_or(EntryKind::kSetting);
}
// "1 rule", "3 rules".
std::string Counted(size_t count, EntryKind kind) {
  std::string word = "entr";
  if (kind == EntryKind::kSetting) word = "setting";
  if (kind == EntryKind::kRule) word = "rule";
  if (kind == EntryKind::kMenu) word = "menu entr";
  if (kind == EntryKind::kPanel) word = "panel";
  if (kind == EntryKind::kWidget) word = "widget";
  if (kind == EntryKind::kMode) word = "mode";
  if (kind == EntryKind::kCommand) word = "command";
  const bool entry = word.ends_with("entr");
  return std::to_string(count) + " " + word + (entry ? (count == 1 ? "y" : "ies") : count == 1 ? "" : "s");
}

// The names, as many as a card can hold. (config-status.json has them all.)
std::string SomeNames(const std::vector<EntryShown>& entries, size_t from, size_t most) {
  std::vector<std::string> names;
  for (size_t i = from; i < entries.size() && i < from + most; ++i) names.push_back(NameOf(entries[i]));
  const size_t left = entries.size() - std::min(entries.size(), from + most);
  return Join(names) + (left ? " and " + std::to_string(left) + " more" : std::string());
}

}  // namespace

// ---- Before a plan ----

RecordMarker NextEntryMarker(const EntryNotes& notes, const std::optional<RecordMarker>& found, const std::string& fresh_id) {
  RecordMemory memory;  // the same rule as for the theme folders
  memory.marker = notes.marker;
  return NextRecordMarker(memory, found, fresh_id);
}

EntryPreparation PrepareEntryNotes(const std::string& vault, const std::string& device, const std::string& config_folder, const std::vector<std::string>& told, bool folder_there,
                                   const std::optional<RecordMarker>& found, const std::string& fresh_id, const std::vector<std::string>& row_keys, EntryNotes* notes) {
  EntryPreparation prepared;
  EntryNotes next = *notes;
  std::vector<std::string> left;
  BindEntryNotes(&next, vault, device, config_folder, &left);
  for (const std::string& file : left) {
    if (std::find(told.begin(), told.end(), file) == told.end()) prepared.left_behind.push_back(file);
  }
  if (!prepared.left_behind.empty()) {
    prepared.kind = EntryPreparation::Kind::kTell;
    return prepared;
  }
  if (!folder_there) {
    // Without a marker the notes are of the time before there was a folder, or of another one.
    if (!next.marker.empty() && !next.entries.empty()) {
      prepared.kind = EntryPreparation::Kind::kFolderGone;
      return prepared;
    }
    *notes = std::move(next);
    return prepared;
  }
  if (EntryFolderChanged(next, found)) {
    // Forgotten would mean "never here", and what this folder lacks would be written into it. Rows do not vanish, so each may have been here too.
    std::set<std::string> known;
    for (const auto& [key, note] : next.entries) known.insert(key);
    for (const auto& [file, intent] : next.intents) {
      for (const auto& [key, version] : intent.entries) known.insert(key);
    }
    for (const std::string& key : row_keys) {
      if (key.size() > sizeof(kEntryPrefix) - 1 && key.starts_with(kEntryPrefix)) known.insert(key);
    }
    ForgetEntries(&next);
    for (const std::string& key : known) next.entries[key].base = kEntryUnsure;
    DistrustArrivals(&next);
    prepared.folder_changed = true;
  }
  if (!EntryMarkerHolds(next, found)) {
    next.marker = NextEntryMarker(next, found, fresh_id);
    prepared.marker = next.marker;
  }
  *notes = std::move(next);
  return prepared;
}

bool EntryMarkerHolds(const EntryNotes& notes, const std::optional<RecordMarker>& found) {
  return !notes.marker.empty() && found && found->folder == notes.marker.folder && found->generation >= notes.marker.generation;
}

bool EntrySendHolds(const crescent_crypto* crypto, const EntryAdapter& adapter, const fs::Folder& folder, const std::optional<RecordMarker>& found, const std::optional<fs::Identity>& read_from,
                    const EntryStep& step, const EntryNotes& notes, const std::optional<fs::Identity>& modes_from) {
  if (notes.intents.contains(adapter.FileName())) return false;
  EntryFile now;
  now.state = EntryFileState::kNotThere;
  if (!folder.ok()) return !read_from && EntryStillAsPlanned(crypto, now, step);
  if (!read_from || folder.Id() != read_from) return false;
  if (!notes.marker.empty() && !EntryMarkerHolds(notes, found)) return false;
  if (adapter.FileName().starts_with(kEntryModesFolder)) return ModeStillAsPlanned(folder, crypto, adapter, modes_from, step);
  now = ReadEntryFile(folder, adapter);
  return EntryStillAsPlanned(crypto, now, step);
}

bool EntryLastLook(const crescent_crypto* crypto, const EntryAdapter& adapter, const fs::Folder& folder, const std::optional<RecordMarker>& found, const std::optional<fs::Identity>& read_from,
                   const EntryStep& step, const RecordMarker& marker, const std::optional<fs::Identity>& modes_from) {
  EntryNotes notes;
  notes.marker = marker;
  return EntrySendHolds(crypto, adapter, folder, found, read_from, step, notes, modes_from);
}

bool EntryBasesMove(const std::vector<EntryStep>& steps, const EntryNotes& notes) {
  return std::any_of(steps.begin(), steps.end(), [&notes](const EntryStep& step) {
    const auto note = notes.entries.find(step.key);
    return step.note.base != (note == notes.entries.end() ? std::string() : note->second.base);
  });
}

void ChangeEntryNote(const EntryNoteChange& change, EntryNotes* notes) {
  if (change.kind == EntryNoteChange::Kind::kSend) {
    NoteEntrySend(change.step, change.state_bytes, notes);
  } else {
    NoteEntrySent(change.step, change.attempt, change.made, notes);
  }
}

std::string AskReplicaForEntries(const std::function<std::string(const std::string&, const std::string&)>& call,
                                 const std::function<std::string(const std::string&, const std::string&)>& link, const std::string& action, const std::string& args) {
  const std::string answer = AskReplicaForRecords(call, action, args);
  if (action != "entryCommand" || Text(ParseLoose(answer), "error") != "NOT_LINKED") return answer;
  const Json status = ParseLoose(call("status", "{}"));
  const std::string local = Text(status, "localProfile"), remote = Text(status, "remoteProfile");
  const Json* const links = status.is_object() ? status.Get("links") : nullptr;
  if (local.empty() || remote.empty() || !links || !links->is_array() || links->items().size() != 1) return answer;
  const Json& only = links->items().front();
  if (Text(only, "local") != local || Text(only, "remote") != remote || !AnswerOk(ParseLoose(link(local, remote)))) return answer;
  return AskReplicaForRecords(call, action, args);
}

// ---- What Settings shows ----

std::string EntryReasonText(const std::string& reason, const std::string& id) {
  if (reason == kEntryOnItsWay) return id + " is still on its way to your other computers.";
  std::string text;
  if (reason == kEntryTooLarge) text = "Too large to sync.";
  if (reason == kEntryVaultFull) text = "You have reached the limit for synced customizations.";
  if (reason == kEntryLibraryFull) text = "Your library is full, so this was not synced.";
  if (reason == kEntryNamesProgram) text = "Names a program on this computer.";
  if (reason == kEntryHoldsSecret) text = "Looks like it holds a secret. Take it out, and this syncs.";
  if (reason == kEntryStaysHere) text = "Holds something that stays on this computer.";
  if (reason == kEntryHasMistake) text = "Has a mistake, so it is not sent.";
  if (reason == kEntryNewerRecord) text = "Your other computer’s version needs a newer Crescent.";
  if (reason == kEntryRefusedRecord) text = "This Crescent cannot use your other computer’s version.";
  if (reason == kEntryNotEditable) text = "Written in a way Crescent does not change.";
  if (reason == kEntryUnknownCommand) text = "Names a command that is not on this computer.";
  if (reason == kEntryNoGroup) text = "The group it is in is missing, or is held back itself.";
  if (reason == kEntryTooMany) text = "Past the most entries that Crescent reads from this file.";
  if (reason == kEntryProgramStays) text = "Taken out on your other computers. It names a program on this computer, so it stays here.";
  if (reason == kEntryHoldsRows) text = "No group any more on your other computers, but entries in it are still here. Take those out of it in menus.toml, and this follows.";
  if (reason == kEntrySameMod) text = "Another panel in layout.toml is for the same mod.";
  if (reason == kEntryLeftOut) text = "Left out on this computer. Crescent asks again when it changes on your others.";
  if (reason == kEntryNameTooLong) text = "Its name is too long to sync.";
  if (reason == kEntryRunsOwn) text = "Runs another of your commands, so it stays on this computer.";
  if (reason == kEntryForeignSite) text = "Opens a site whose name is not in plain letters, so it stays on this computer.";
  if (reason == kEntryAddressWord) text = "Answers to a word with a dot, a slash or a colon, which can pass for an address, so it stays on this computer.";
  if (reason == kEntryReadOnly) text = "The file it goes into is read-only.";
  if (reason == kEntryFileChanged) text = "Its file was changed in the same moment.";
  if (reason == kEntryNoCopy) text = "A copy of its file could not be kept, so nothing was changed.";
  if (reason == kEntryNotWritten) text = "Its file could not be written.";
  if (reason == kEntryNamesHome) text = "Holds the path of your home folder, so it stays on this computer.";
  if (reason == kEntryHomeNotKnown) text = "Crescent could not find out where your home folder is, so it cannot tell whether this holds its path. It stays on this computer.";
  if (reason == kEntryNotAFile) text = "Its file is a link, or not a file of your own.";
  if (reason == kEntryUnreadable) text = "Its file could not be read.";
  if (reason == kEntryOtherName) text = "The name of its file has capital letters. Write it in small letters, and this syncs.";
  if (reason == kEntryUnsettled) text = "An earlier change of its file could not be finished yet.";
  if (reason == kEntryTooManyModes) text = "Past the most modes that Crescent reads.";
  return text.empty() ? text : id + ": " + text;
}

std::string EntryCountText(const EntryView& view) {
  std::string text;
  for (const auto& [kind, label] : {std::pair(EntryKind::kSetting, "Settings: "), std::pair(EntryKind::kRule, "Rules: "), std::pair(EntryKind::kCommand, "Commands: "), std::pair(EntryKind::kMenu, "Menus: "),
                                    std::pair(EntryKind::kPanel, "Panels: "), std::pair(EntryKind::kWidget, "Widgets: "), std::pair(EntryKind::kMode, "Modes: ")}) {
    size_t synced = 0, waiting = 0, not_synced = 0;
    for (const EntryShown& entry : view.entries) {
      // What waits: for an answer, or on its way in or out. Nothing is waited for where there is a reason.
      const bool waits = entry.question != Question::kNone || entry.reason.empty() || entry.reason == kEntryOnItsWay;
      if (KindOf(entry) == kind) ++(entry.synced ? synced : waits ? waiting : not_synced);
    }
    if (synced + waiting + not_synced == 0) continue;
    text += (text.empty() ? "" : "\n") + std::string(label) + std::to_string(synced) + " synced" + (waiting ? ", " + std::to_string(waiting) + " waiting" : std::string()) + (not_synced ? ", " + std::to_string(not_synced) + " not synced" : std::string());
  }
  return text;
}

std::vector<EntryShown> EntriesAsked(const EntryView& view, Question question) {
  std::vector<EntryShown> asked;
  for (const EntryShown& entry : view.entries) {
    if (question != Question::kNone && entry.question == question) asked.push_back(entry);
  }
  return asked;
}

std::vector<EntryShown> EntriesAsked(const EntryView& view, Question question, EntryKind kind) {
  std::vector<EntryShown> asked = EntriesAsked(view, question);
  std::erase_if(asked, [kind](const EntryShown& entry) { return KindOf(entry) != kind; });
  return asked;
}

std::string EntryQuestionText(const std::vector<EntryShown>& asked) {
  constexpr size_t kMostWhole = 10, kMostNamed = 40;  // with both versions, and by the name alone
  if (asked.empty()) return {};
  const bool one = asked.size() == 1;
  const bool gone = asked.front().question == Question::kGone;
  std::vector<std::string> each;
  for (size_t i = 0; i < asked.size() && i < kMostWhole; ++i) {
    const EntryShown& entry = asked[i];
    const std::string others = Readable(entry.record_value, entry.value) + " on your others)";
    each.push_back(NameOf(entry) + " (" + (gone ? std::string() : Readable(entry.value, entry.record_value) + " here, ") + others);
  }
  if (asked.size() > kMostWhole) each.push_back(SomeNames(asked, kMostWhole, kMostNamed));
  const EntryKind kind = KindOf(asked.front());
  const std::string file = kind == EntryKind::kMode ? std::string(kEntryModesFolder) : EntryFileName({kind, std::string()});
  return Counted(asked.size(), kind) + (one ? " is " : " are ") + (gone ? "gone from " + file + " here: " : "different on this computer and on your others: ") + Join(each);
}

std::vector<EntryShown> EntryCommandsAsked(const EntryView& view) {
  std::vector<EntryShown> asked;
  for (const EntryShown& entry : view.entries) {
    if (entry.question != Question::kNone && KindOf(entry) == EntryKind::kCommand) asked.push_back(entry);
  }
  return asked;
}

EntryCommandCard::EntryCommandCard() = default;
EntryCommandCard::EntryCommandCard(const EntryCommandCard&) = default;
EntryCommandCard::EntryCommandCard(EntryCommandCard&&) noexcept = default;
EntryCommandCard& EntryCommandCard::operator=(const EntryCommandCard&) = default;
EntryCommandCard& EntryCommandCard::operator=(EntryCommandCard&&) noexcept = default;
EntryCommandCard::~EntryCommandCard() = default;

std::optional<config::CommandEntry> EntryCommandOf(const EntryShown& entry, const config::SiteNormalizer& normalizer) {
  const std::optional<config::Value> fields = EntryTable(entry.record_value);
  return fields ? config::JudgeCommandAlone(entry.id, *fields, normalizer).entry : std::nullopt;
}

EntryCommandCard CardOfEntryCommand(const EntryShown& entry, const config::CommandWord& word, bool key_here, config::LocalCommand local_here, const config::SiteNormalizer& normalizer) {
  using Taken = config::CommandWord::Taken;
  EntryCommandCard card;
  const bool deleted = entry.record_value.empty();
  const auto lines_of = [&entry, &normalizer](const std::string& value) { return EntryCommandLines(entry.id, value, normalizer); };
  const auto say = [&card, &lines_of](const std::string& value) {
    const std::optional<config::Value> fields = EntryTable(value);
    if (fields && EntryHoldsSecret(*fields)) {
      card.lines.push_back("It is not shown, because it looks like it holds a secret.");
      return;
    }
    for (std::string& line : lines_of(value)) card.lines.push_back(std::move(line));
  };
  if (entry.question == Question::kGone) {
    card.lines.push_back(entry.name + (entry.was_here ? " is gone from" : " is not in") + " commands.jsonc here, and your other computers have it:");
    say(entry.record_value);
    card.take = entry.was_here ? "Put it back" : "Add";
    card.take_row = entry.was_here ? "Write it into commands.jsonc here again." : "Write it into commands.jsonc here.";
    card.leave = "Remove on all computers";
    card.leave_row = "Take it out of commands.jsonc everywhere.";
  } else if (entry.question == Question::kDiffers) {
    card.lines.push_back(entry.name + (deleted ? " is deleted on your other computers, and was changed here. Here:" : " is different on this computer and on your others. Here:"));
    say(entry.value);
    if (!deleted) {
      card.lines.push_back("On your other computers:");
      say(entry.record_value);
    }
    card.take = "Use the others’";
    card.take_row = "Change it on this computer.";
    card.leave = "Use this computer’s";
    card.leave_row = "Offer it to your other computers. Each asks before it changes.";
  } else if (entry.value.empty()) {
    card.lines.push_back(entry.name + " is a command on your other computers. It is not on this one until you add it:");
    say(entry.record_value);
    card.take = "Add";
    card.take_row = "Write it into commands.jsonc here.";
    card.leave = "Leave it out";
    card.leave_row = "Crescent asks again when it changes.";
  } else if (deleted) {
    card.lines.push_back(entry.name + " was removed on your other computers. Here it is still:");
    say(entry.value);
    if (!entry.held_here.empty()) card.lines.push_back(EntryReasonText(entry.held_here, entry.id));
    card.take = "Remove";
    card.take_row = "Take it out of commands.jsonc here too.";
    card.leave = "Leave it as it is";
    card.leave_row = "Crescent asks again when it changes.";
  } else {
    card.lines.push_back(entry.name + " was changed on your other computers. It would be:");
    say(entry.record_value);
    card.lines.push_back("Here it is still:");
    say(entry.value);
    if (!entry.held_here.empty()) card.lines.push_back(EntryReasonText(entry.held_here, entry.id));
    card.take = "Change";
    card.take_row = "Change it on this computer too.";
    card.leave = "Leave it as it is";
    card.leave_row = "Crescent asks again when it changes.";
  }
  if (!entry.value.empty() && !deleted && lines_of(entry.value) == lines_of(entry.record_value)) card.lines.push_back("Both read the same. They are only written in another way.");
  if (key_here && entry.value.empty() && !deleted) card.lines.push_back("keybindings.toml here has a key for it.");
  if (local_here == config::LocalCommand::kUsed) card.lines.push_back("local/commands.jsonc here has a command with this id. This computer uses that one, whatever is in commands.jsonc.");
  if (local_here == config::LocalCommand::kNotUsed) card.lines.push_back("local/commands.jsonc here has a command with this id that is not used. While it is there, the one in commands.jsonc is not used either.");
  if (!entry.reason.empty()) card.lines.push_back("It could not be written here. " + EntryReasonText(entry.reason, entry.id));
  if (deleted || word.taken == Taken::kNo) return card;
  const std::string answers = "It answers to " + config::ExactCodeText(word.word);
  if (word.taken == Taken::kSearch) card.lines.push_back(answers + ", which is the word of a search engine here, so it cannot be written here.");
  if (word.taken == Taken::kOther) card.lines.push_back(answers + ", and so does something else here, so it cannot be written here.");
  if (word.taken == Taken::kNotKnown) card.lines.push_back(answers + ", and Crescent does not know yet whether a search engine here has that word. Open a window of each Profile, then look here again.");
  card.take.clear();
  card.take_row.clear();
  return card;
}

std::string EntryStatusId(const EntryShown& entry) { return KindOf(entry) == EntryKind::kSetting ? entry.id : config::IdWithoutSecret(entry.key.substr(4)); }  // without "cfg."

std::string EntryAnswerDescription(const std::vector<EntryShown>& asked) {
  return asked.empty() ? std::string() : "For " + SomeNames(asked, 0, 10);
}

std::vector<std::string> EntryLines(const EntryView& view) {
  std::vector<std::string> lines;
  if (!view.on) {
    for (const std::string& id : view.on_its_way) lines.push_back(EntryReasonText(kEntryOnItsWay, id));
  } else if (!view.paused) {
    if (view.waiting) lines.push_back("Waits until your Hub can be reached.");
    if (!view.problem.empty()) lines.push_back(view.problem);
    std::map<std::pair<EntryKind, std::string>, std::vector<EntryShown>> held;
    for (const EntryShown& entry : view.entries) {
      if (!entry.reason.empty() && entry.question == Question::kNone) held[{KindOf(entry), entry.reason}].push_back(entry);
    }
    std::set<std::pair<EntryKind, std::string>> said;
    for (const EntryShown& entry : view.entries) {
      constexpr size_t kMostLines = 3, kMostNamed = 10;
      if (entry.question != Question::kNone) continue;  // what is said beside a question is in its card
      const std::pair<EntryKind, std::string> which = {KindOf(entry), entry.reason};
      const auto same = held.find(which);
      const bool one = same == held.end() || same->second.size() <= kMostLines;
      if (!one && !said.insert(which).second) continue;
      std::string text = EntryReasonText(entry.reason, one ? NameOf(entry) : Counted(same->second.size(), which.first));
      if (text.empty()) continue;
      if (!one && entry.reason == kEntryOnItsWay) text = Counted(same->second.size(), which.first) + " are still on their way to your other computers.";
      lines.push_back(text + (one ? std::string() : " " + SomeNames(same->second, 0, kMostNamed)));
    }
    lines.insert(lines.end(), view.notices.begin(), view.notices.end());
  }
  for (const std::string& file : view.left) {
    lines.push_back("A change of a config file was cut short in another config folder. A save of yours may be in " + file);
  }
  if (!view.saves.empty()) lines.push_back("Saves of yours that are not in place, kept in your config folder: " + Join(view.saves));
  return lines;
}

// ---- The passes ----

EntryHost::EntryHost(const crescent_crypto* crypto, EntryKept kept) : EntryHost(crypto, std::move(kept), MakeSettingsAdapter()) {}
EntryHost::EntryHost(const crescent_crypto* crypto, EntryKept kept, std::unique_ptr<EntryAdapter> adapter) : crypto_(crypto), adapter_(std::move(adapter)), kept_(std::move(kept)) {
  view_.left = kept_.left;
}
EntryHost::~EntryHost() = default;

bool EntryHost::Goes(const EntryPlace& place) const {
  if (cancelled_ || !Open(place) || !SameParty(bound_, place.party)) return false;
  const ConfigLinkState link = JudgeConfigLink(place.owner, bound_);
  return link == ConfigLinkState::kSame || link == ConfigLinkState::kSameNewVault;
}

EntryTask EntryHost::Look(const EntryPlace& place, int64_t now_ms) {
  (void)now_ms;
  view_.on = place.on;
  view_.available = place.available;
  if (busy()) {
    again_ = true;
    if (!(place == pass_place_)) cancelled_ = true;  // for good, also when it stands there again before the next answer. (EntryHosts forgets the presses, those of all the files.)
    return EntryTask();
  }
  pass_place_ = place;
  cancelled_ = false;
  look_in_.reset();
  sent_ = false;
  if (!place.on) return LookOff(place);
  view_.on_its_way.clear();
  if (!Open(place)) {
    // What was found last stays while the Hub does not answer: it is as true as it was.
    view_.waiting = place.available;
    if (!place.available) view_.entries.clear();
    ForgetPresses();
    return End(kEntryLookEveryMillis);
  }
  asked_ = place.party;
  return Ask(Stage::kStatus, "status", "{}");
}

// Nothing of the file and nothing is sent. What was given to the queue before can still go out, and that is said.
EntryTask EntryHost::LookOff(const EntryPlace& place) {
  EntryView view;
  view.available = place.available;
  view.left = kept_.left;
  view.on_its_way = view_.on_its_way;
  view_ = std::move(view);
  quiet_ = RecordQuietTime();
  writes_ = RecordRetries();
  commands_ = RecordRetries();
  answers_.clear();
  held_.clear();
  refused_.clear();
  write_problems_.clear();
  if (kept_.vault.empty() || !place.available || place.held) return End(std::nullopt);
  return Ask(Stage::kOffStatus, "status", "{}");
}

EntryTask EntryHost::Ask(Stage stage, const std::string& action, const std::string& args) {
  stage_ = stage;
  EntryTask task;
  task.kind = EntryTask::Kind::kAsk;
  task.action = action;
  task.args = args;
  return task;
}

EntryTask EntryHost::ReadTask() {
  stage_ = Stage::kRead;
  EntryTask task;
  task.kind = EntryTask::Kind::kRead;
  task.file = adapter_->FileName();
  task.vault = bound_.vault;
  task.device = device_;
  task.checkpoint = kept_.checkpoint;
  task.row_keys = row_keys_;
  task.told = kept_.left;
  return task;
}

EntryTask EntryHost::End(std::optional<int64_t> look_in) {
  stage_ = Stage::kIdle;
  look_in_ = std::exchange(again_, false) ? std::optional<int64_t>(0) : look_in;
  return EntryTask();
}

void EntryHost::GiveUp() {
  if (stage_ == Stage::kRead) ++folder_looks_;  // what the read found, a folder that was put back among it, is not heard
  if (stage_ == Stage::kWrite) {  // Whether it was written after all, the next pass finds: then nothing is asked, and nothing is said.
    for (const EntryStep& step : steps_) {
      if (PressedFor(step)) Refuse(step, std::string(), kEntryNotWritten);
    }
  }
  End(0);
}

void EntryHost::ForgetPresses() {
  std::erase_if(answers_, [](const auto& pressed) { return AsksFirst(pressed.first); });
}

EntryTask EntryHost::Stuck() {
  ForgetPresses();
  return End(kEntryLookEveryMillis);
}

// (Of the kinds that ask first a file is taken as a whole, and nothing in it is a mode.)
bool EntryHost::PressedFor(const EntryStep& step) const { return Takes(step) && AsksFirst(step.key) && planned_answers_.contains(step.key); }

void EntryHost::Refuse(const EntryStep& step, const std::string& file, const std::string& reason) {
  refused_[step.key] = Refusal{step.here, step.record, step.record_seq, FolderShown(), file, reason};
  sent_ = true;  // what the person said is used up, and the question comes back
}

void EntryHost::Keep(const EntryNotes& notes) {
  if (notes.id.empty()) return;
  if (kept_.checkpoint && kept_.checkpoint->id == notes.id && kept_.checkpoint->count >= notes.count) return;
  kept_.checkpoint = EntryCheckpoint{notes.id, notes.count};
}

void EntryHost::KeepSaved(const EntryNotes& notes) {
  if (kept_.checkpoint && kept_.checkpoint->id == notes.id) Keep(notes);
}

// An older copy that was put back has the marker's id too, and a copy of now has the very marker. So neither says that the answers are for this folder.
std::string EntryHost::FolderShown() const {
  const std::optional<fs::Identity>& id = look_.file.folder;
  return look_.notes.config_folder + "\n" + (id ? std::to_string(id->device) + "." + std::to_string(id->inode) : std::string()) + "\n" + look_.notes.marker.folder + "\n" + std::to_string(folder_looks_);
}

void EntryHost::Say(const std::string& notice) {
  if (!notice.empty() && std::find(view_.notices.begin(), view_.notices.end(), notice) == view_.notices.end()) view_.notices.push_back(notice);
}

EntryTask EntryHost::Answered(const std::string& answer, const EntryPlace& place, int64_t now_ms) {
  const Stage stage = stage_;
  if (stage == Stage::kCommand) return OnCommand(answer, place, now_ms);
  if (stage == Stage::kOffStatus || stage == Stage::kOffRows) {
    if (place.on || !place.available || place.held) return End(place.on ? std::optional<int64_t>(0) : std::nullopt);
    if (stage == Stage::kOffStatus) {
      const Json status = ParseLoose(answer);
      const std::string args = PinToVault("{}", kept_.vault);
      if (!AnswerOk(status) || Text(status, "vault") != kept_.vault || args.empty()) {
        view_.on_its_way.clear();
        return End(std::nullopt);
      }
      return Ask(Stage::kOffRows, "entryRecords", args);
    }
    EntryVault vault;
    view_.on_its_way.clear();
    if (!ReadEntryRecords(answer, {}, &vault)) return End(std::nullopt);
    for (const auto& [key, record] : vault.records) {
      const std::optional<EntryKey> entry = ParseEntryKey(key);
      if (entry && record.waiting && !record.waiting->empty()) view_.on_its_way.push_back(config::IdWithoutSecret(entry->id));
    }
    return End(view_.on_its_way.empty() ? std::nullopt : std::optional<int64_t>(kEntryLookEveryMillis));
  }
  if (cancelled_) return End(kEntryLookSoonMillis);
  if (stage == Stage::kStatus) return OnStatus(answer, place);
  if (!Goes(place)) return End(kEntryLookSoonMillis);
  if (stage == Stage::kFlush) {
    if (Text(ParseLoose(answer), "error") == "WRONG_VAULT") return End(kEntryLookSoonMillis);
    return Ask(Stage::kKeys, "entryRecords", PinToVault("{}", bound_.vault));
  }
  if (stage == Stage::kKeys || stage == Stage::kRows) return OnRows(answer, now_ms);
  return End(kEntryLookEveryMillis);
}

EntryTask EntryHost::OnStatus(const std::string& answer, const EntryPlace& place) {
  const Json status = ParseLoose(answer);
  const std::string vault = Text(status, "vault"), device = Text(status, "device");
  if (!AnswerOk(status) || vault.empty() || device.empty() || !Open(place)) {
    view_.waiting = true;
    return Stuck();
  }
  // One party for the whole pass: the account that is open now with the vault that answered. A pairing that changed between the question and the answer is none.
  bound_ = ConfigParty{place.party.account, vault};
  if (!SameParty(bound_, asked_) || !SameParty(bound_, place.party)) {
    ForgetPresses();
    return End(kEntryLookSoonMillis);
  }
  view_.paused = !Goes(place);
  if (view_.paused) {
    ForgetPresses();
    view_.entries.clear();
    view_.problem.clear();
    view_.waiting = false;
    return End(kEntryLookEveryMillis);
  }
  device_ = device;
  kept_.vault = vault;
  const std::string pinned = PinToVault("{}", vault);
  if (pinned.empty()) return End(kEntryLookEveryMillis);
  // `entryCommand` makes nothing while anything waits, and does not send it.
  const Json* core = status.Get("core");
  const Json* pending = core && core->is_object() ? core->Get("pending") : nullptr;
  if (pending && pending->is_int() && pending->as_int() > 0) return Ask(Stage::kFlush, "flush", pinned);
  return Ask(Stage::kKeys, "entryRecords", pinned);
}

EntryTask EntryHost::OnRows(const std::string& answer, int64_t now_ms) {
  EntryVault vault;
  if (!ReadEntryRecords(answer, stage_ == Stage::kRows ? look_.notes.entries : EntryNoteMap(), &vault) || vault.vault != bound_.vault) {
    const std::string error = Text(ParseLoose(answer), "error");
    view_.waiting = PassesByItself(error);
    view_.problem = view_.waiting ? std::string() : kRowsNotRead;
    return Stuck();
  }
  if (stage_ == Stage::kKeys) {
    row_keys_ = vault.row_keys;
    return ReadTask();
  }

  // The rows are those of this moment, asked for after the file was read: what is planned now is what is done.
  EntryPlanInput input;
  input.usable = true;
  auto here = [&](const std::string& key) {
    const std::optional<EntryKey> entry = ParseEntryKey(key);
    return entry && adapter_->Owns(*entry);
  };
  for (const auto& [key, record] : vault.records) {
    if (here(key)) input.records[key] = record;
  }
  RefuseUnusableRecords(*adapter_, &input.records);
  for (const auto& [key, note] : look_.notes.entries) {
    if (!here(key)) continue;
    input.notes[key] = note;
    if (AsksFirst(key)) input.notes[key].answer.reset();  // it holds for the run it was given in (answers_)
  }
  // Of a section that is no table nothing is known: what the vault or the notes have of it is there, with a mistake, and not gone.
  auto unread = [this](const std::string& key) {
    const std::optional<EntryKey> entry = ParseEntryKey(key);
    if (entry && look_.file.listing.unread.count(entry->kind) != 0) look_.file.listing.here[key] = EntryHere{std::string(), kEntryHasMistake};
  };
  for (const auto& [key, record] : input.records) unread(key);
  for (const auto& [key, note] : input.notes) unread(key);
  input.here = look_.file.listing.here;
  if (file() == kEntryModesFile && look_.file.state == EntryFileState::kNotThere && ModesAreGone(input)) {
    view_.waiting = false;
    view_.entries.clear();
    view_.problem = kModesGone;
    return End(kEntryLookEveryMillis);
  }
  // What was said of another vault or another folder is not said of this one.
  std::erase_if(answers_, [this](const auto& pressed) { return pressed.second.vault != bound_.vault || pressed.second.folder != FolderShown(); });
  planned_answers_ = answers_;
  for (const auto& [key, pressed] : answers_) input.notes[key].answer = pressed.answer;
  input.size = size_ = vault.size;
  steps_ = PlanEntries(crypto_, input);
  if (steps_.empty() && !(input.here.empty() && input.records.empty() && input.notes.empty())) {
    view_.problem = kCannotPlan;
    return Stuck();
  }
  std::erase_if(answers_, [](const auto& pressed) { return AsksFirst(pressed.first) && !pressed.second.answer.use_here; });
  view_.waiting = false;
  ShowSteps(steps_, vault);

  // A write that failed is not made again at once. Meanwhile the rest goes on without it.
  const std::map<std::string, std::string> writes = WritesOf(steps_);
  std::erase_if(write_problems_, [&writes](const auto& problem) { return writes.count(problem.first) == 0; });
  std::set<std::string> written_to;
  for (const auto& [file, what] : writes) written_to.insert(file);
  writes_.Keep(written_to);
  withheld_.clear();
  for (const auto& [file, what] : writes) {
    if (!writes_.May(file, what, now_ms)) withheld_.insert(file);
  }
  std::erase_if(steps_, [this](const EntryStep& step) { return Takes(step) && withheld_.count(FileOf(step)) != 0; });
  view_.problem = WriteProblems();

  sends_.clear();
  next_ = 0;
  // A menu group goes out before what is in it, and is deleted after it: another computer is not left with rows without a group, or asked about a group that goes with all it has.
  std::vector<const EntryStep*> ordered;
  for (const EntryStep& step : steps_) {
    if (step.action == Action::kSend) ordered.push_back(&step);
  }
  for (auto step = steps_.rbegin(); step != steps_.rend(); ++step) {
    if (step->action == Action::kSendDeletion) ordered.push_back(&*step);
  }
  for (const EntryStep* const out : ordered) {
    const EntryStep& step = *out;
    if (!commands_.May(step.key, step.here + "/" + step.record, now_ms)) {
      view_.waiting = away_;
    } else if (sends_.size() < kEntriesSentPerPass) {
      sends_.push_back(step);
    }
  }
  stage_ = Stage::kWrite;
  EntryTask task;
  task.kind = EntryTask::Kind::kWrite;
  task.file = file();
  task.steps = steps_;
  return task;
}

EntryShown* EntryHost::Shown(const std::string& key) {
  const auto found = std::find_if(view_.entries.begin(), view_.entries.end(), [&key](const EntryShown& entry) { return entry.key == key; });
  return found == view_.entries.end() ? nullptr : &*found;
}

// It is the same everywhere now. What was removed is not there any more, and does not count.
void EntryHost::ShowDone(const EntryStep& step) {
  if (step.action == Action::kRemove || step.action == Action::kSendDeletion) {
    std::erase_if(view_.entries, [&step](const EntryShown& entry) { return entry.key == step.key; });
  } else if (EntryShown* const shown = Shown(step.key)) {
    shown->synced = true;
  }
}

void EntryHost::ShowSteps(const std::vector<EntryStep>& steps, const EntryVault& vault) {
  const std::vector<EntryShown> before = std::exchange(view_.entries, {});
  bool asks = false;
  for (const EntryStep& step : steps) {
    if (!step.synced && step.question == Question::kNone && step.action == Action::kNone && step.reason.empty()) continue;  // deleted on both sides
    EntryShown shown;
    shown.key = step.key;
    shown.id = config::IdWithoutSecret(EntryIdOf(step.key));
    shown.synced = step.synced;
    shown.question = step.question;
    shown.reason = step.question != Question::kNone ? std::string() : step.reason == kEntryVaultFull && step.note.sent ? kEntryLibraryFull : step.reason;
    if (const auto held = held_.find(step.key); Takes(step) && held != held_.end() && held->second.first == step.record) shown.reason = held->second.second;
    const auto in_file = look_.file.listing.here.find(step.key);
    const auto in_vault = vault.records.find(step.key);
    const bool named_here = in_file != look_.file.listing.here.end() && !in_file->second.value.empty();
    // By its id alone where a text of it looks like a secret: the title can be that text.
    const auto holds_secret = [](const std::string& value) {
      const std::optional<config::Value> fields = EntryTable(value);
      return fields && EntryHoldsSecret(*fields);
    };
    const bool secret = (in_file != look_.file.listing.here.end() && (in_file->second.problem == kEntryHoldsSecret || holds_secret(in_file->second.value))) ||
                        (!named_here && in_vault != vault.records.end() && holds_secret(in_vault->second.value));
    shown.name = EntryName(step.key, secret ? std::string() : named_here ? in_file->second.value : in_vault != vault.records.end() ? in_vault->second.value : std::string());
    if (step.question != Question::kNone) {
      asks = true;
      if (in_file != look_.file.listing.here.end()) shown.value = in_file->second.value;
      shown.held_here = step.reason;
      shown.was_here = step.note.base != kEntryUnsure;
      if (const auto refused = refused_.find(step.key); refused != refused_.end()) {
        Refusal& then = refused->second;
        if (then.file.empty()) then.file = PayloadOf(look_.file);  // another program wrote the file in that moment: it is about the text that it left
        if (then.here == step.here && then.record == step.record && then.record_seq == step.record_seq && then.folder == FolderShown() && then.file == PayloadOf(look_.file)) {
          shown.reason = then.reason;
        } else {
          refused_.erase(refused);
        }
      }
      if (in_vault != vault.records.end()) shown.record_value = in_vault->second.value;
      shown.here = step.here;
      shown.record = step.record;
      shown.record_seq = step.record_seq;
      shown.vault = bound_.vault;
      shown.folder = FolderShown();
      // The very same question keeps its id, so that a button that was drawn before this pass still answers it.
      const auto same = std::find_if(before.begin(), before.end(), [&shown](const EntryShown& other) {
        return other.question_id != 0 && other.key == shown.key && other.question == shown.question && other.here == shown.here && other.record == shown.record && other.record_seq == shown.record_seq &&
               other.vault == shown.vault && other.folder == shown.folder;
      });
      shown.question_id = same == before.end() ? ++questions_ : same->question_id;
    }
    view_.entries.push_back(std::move(shown));
  }
  std::erase_if(refused_, [this](const auto& refused) {  // it was about a question that is closed
    const EntryShown* const shown = Shown(refused.first);
    return !shown || shown->question == Question::kNone;
  });
  if (!asks) view_.notices.clear();  // they say why something is asked
}

EntryTask EntryHost::Read(EntryLook look, const EntryPlace& place, int64_t now_ms) {
  look_ = std::move(look);
  if (look_.folder_changed || look_.notes_lost) ++folder_looks_;  // everything is asked anew: no answer from before is for it
  if (cancelled_ && !look_.problem.empty()) return End(kEntryLookSoonMillis);  // it was not read any more
  if (look_.problem.empty() && look_.tell.empty()) Keep(look_.notes);
  if (!look_.tell.empty()) {
    // Kept first, and read again: only then the notes forget them.
    for (const std::string& file : look_.tell) {
      if (std::find(kept_.left.begin(), kept_.left.end(), file) != kept_.left.end()) return End(kEntryLookEveryMillis);
      kept_.left.push_back(file);
    }
    view_.left = kept_.left;
    if (!Goes(place)) return End(kEntryLookSoonMillis);
    return ReadTask();
  }
  if (look_.problem.empty()) kept_.left = look_.left;
  view_.left = kept_.left;
  view_.saves = look_.saves;
  if (look_.notes_lost) Say(kNotesLost);
  if (look_.folder_changed) Say(kFolderChanged);
  Say(look_.set_aside);
  if (!Goes(place)) return End(kEntryLookSoonMillis);
  view_.problem = !look_.problem.empty() ? look_.problem : !look_.settled ? Unsettled() : FileProblem(look_.file.state, file());
  if (!view_.problem.empty()) {
    view_.waiting = false;
    if (look_.file.state != EntryFileState::kReady) view_.entries.clear();
    return Stuck();
  }
  view_.problem = WriteProblems();
  // A file that changed less than the quiet time ago is left alone whole. The first look counts as a change.
  std::map<std::string, RecordEntry> files;
  files[adapter_->FileName()].payload = PayloadOf(look_.file);
  if (!quiet_.Apply(&files, {}, now_ms).empty()) return End(quiet_.NextDue(now_ms).value_or(kRecordQuietMillis));
  return Ask(Stage::kRows, "entryRecords", PinToVault("{}", bound_.vault));
}

std::map<std::string, std::string> EntryHost::WritesOf(const std::vector<EntryStep>& steps) const {
  std::map<std::string, std::string> writes;
  for (const EntryStep& step : steps) {
    if (Takes(step)) writes[FileOf(step)] += step.key + "=" + step.record + ";";
  }
  for (auto& [name, what] : writes) {
    const auto mode = look_.modes.find(name);
    what += PayloadOf(mode == look_.modes.end() ? look_.file : mode->second);
  }
  return writes;
}

std::string EntryHost::WriteProblems() const {
  std::vector<std::string> said;
  for (const auto& [name, problem] : write_problems_) {
    if (std::find(said.begin(), said.end(), problem) == said.end()) said.push_back(problem);
  }
  std::string all;
  for (const std::string& problem : said) all += (all.empty() ? "" : " ") + problem;
  return all;
}

std::string EntryHost::Unsettled() const {
  if (file() != kEntryModesFile) return "An earlier change of " + file() + " could not be finished yet. Nothing in it syncs until it is.";
  return look_.file.state == EntryFileState::kNotThere ? kModesGone : "An earlier change of a mode could not be finished yet. No mode syncs until it is.";
}

// Whether this computer had a mode that no one has deleted since. (A row that is not there says nothing about it.)
bool EntryHost::ModesAreGone(const EntryPlanInput& input) {
  return std::any_of(input.notes.begin(), input.notes.end(), [&input](const auto& known) {
    const std::string& base = known.second.base;
    const auto record = input.records.find(known.first);
    return !base.empty() && base != kEntryDeleted && (record == input.records.end() || record->second.kind != EntryRecord::Kind::kDeleted);
  });
}

EntryTask EntryHost::Written(EntryWritten written, const EntryPlace& place, int64_t now_ms) {
  if (written.problem.empty()) KeepSaved(written.notes);
  Say(written.set_aside);
  if (written.result.outcome == EntryWrite::kWritten) quiet_.Wrote(file(), "text:" + written.result.text, now_ms);
  if (!written.problem.empty()) {
    view_.problem = written.problem;
    bool asked_again = false;
    for (const EntryStep& step : steps_) {
      if (!PressedFor(step)) continue;
      Refuse(step, PayloadOf(look_.file), kEntryNotWritten);
      asked_again = true;
    }
    return End(asked_again ? kEntryLookSoonMillis : kEntryLookEveryMillis);
  }
  const std::map<std::string, std::string> writes = WritesOf(steps_);
  if (written.files.empty()) {  // what is said of all of them is said of each
    for (const auto& [name, what] : writes) written.files[name] = written.result;
    if (writes.empty()) written.files[file()] = written.result;
  }
  bool changed = false, failed = false;
  for (const auto& [name, result] : written.files) {
    if (result.outcome == EntryWrite::kChanged) {
      changed = true;
    } else if (result.outcome == EntryWrite::kWritten || result.outcome == EntryWrite::kNothing) {
      if (withheld_.count(name) != 0) continue;  // nothing was tried for it
      writes_.Done(name);
      write_problems_.erase(name);
    } else {
      failed = true;
      const auto what = writes.find(name);
      writes_.Failed(name, what == writes.end() ? std::string() : what->second, now_ms);
      write_problems_[name] = WriteProblem(result.outcome, EntryFileShown(name));
    }
  }
  for (const EntryStep& step : steps_) {
    const auto result = written.files.find(FileOf(step));
    if (!PressedFor(step) || result == written.files.end()) continue;
    if (const std::string reason = RefusalOf(result->second.outcome); !reason.empty()) Refuse(step, reason == kEntryFileChanged ? std::string() : PayloadOf(look_.file), reason);
  }
  if (failed) view_.problem = WriteProblems();
  // What goes out does not wait for a write that failed: the next pass leaves that one out for a while.
  if (changed || failed) return End(kEntryLookSoonMillis);
  view_.problem = WriteProblems();
  std::erase_if(held_, [this](const auto& held) {
    const std::optional<EntryKey> key = ParseEntryKey(held.first);
    return !key || withheld_.count(EntryFileName(*key)) == 0;
  });
  for (const EntryStep& step : steps_) {
    // (Not one that was given since the plan was made: the next one has it.)
    const auto planned = planned_answers_.find(step.key), pressed = answers_.find(step.key);
    if (planned != planned_answers_.end() && pressed != answers_.end() && pressed->second == planned->second && !(AsksFirst(step.key) && step.note.answer)) answers_.erase(pressed);
    EntryShown* const shown = Shown(step.key);
    const auto held = written.result.held.find(step.key);
    if (!shown || !Takes(step)) continue;
    const auto result = written.files.find(FileOf(step));
    if (held != written.result.held.end()) {
      shown->reason = held->second;
      if (PressedFor(step)) {
        Refuse(step, written.result.outcome == EntryWrite::kWritten ? "text:" + written.result.text : PayloadOf(look_.file), held->second);
        continue;
      }
      held_[step.key] = {step.record, held->second};
    } else if (result != written.files.end() && result->second.outcome == EntryWrite::kWritten) {
      ShowDone(step);
    }
  }
  return Send(place, now_ms);
}

EntryTask EntryHost::Send(const EntryPlace& place, int64_t now_ms) {
  if (next_ == sends_.size()) return Finish(now_ms);
  if (!Goes(place)) return End(kEntryLookSoonMillis);
  stage_ = Stage::kNoteSend;
  EntryTask task;
  task.kind = EntryTask::Kind::kNote;
  task.checkpoint = kept_.checkpoint;
  task.file = FileOf(sends_[next_]);
  task.folder = look_.file.folder;
  task.modes = look_.file.modes;
  task.change.kind = EntryNoteChange::Kind::kSend;
  task.change.step = sends_[next_];
  task.change.state_bytes = size_.state_bytes;
  return task;
}

EntryTask EntryHost::Noted(EntryNoted noted, const EntryPlace& place, int64_t now_ms) {
  if (!noted.problem.empty()) {
    view_.problem = noted.problem;
    return End(kEntryLookEveryMillis);
  }
  if (noted.changed) return End(kEntryLookSoonMillis);  // edited or undone since it was read: nothing of this plan goes out any more, and nothing was saved
  KeepSaved(noted.notes);
  if (stage_ == Stage::kNoteAnswer) return AfterCommand(place, now_ms);
  const EntryStep& step = sends_[next_];
  const auto note = noted.notes.entries.find(step.key);
  std::string args;
  // (When it cannot be made after all, or the ground is gone, what was noted says that a command may have been made, and the rows say that none was.)
  if (!Goes(place) || note == noted.notes.entries.end() || !note->second.sent) return End(kEntryLookSoonMillis);
  attempt_ = note->second.sent->attempt;
  if (!EntryCommandArguments(step, bound_.vault, attempt_, &args)) {
    commands_.Failed(step.key, step.here + "/" + step.record, now_ms);
    return End(kEntryLookSoonMillis);
  }
  EntryTask task = Ask(Stage::kCommand, "entryCommand", args);
  task.file = FileOf(step);
  task.folder = look_.file.folder;
  task.modes = look_.file.modes;
  task.marker = noted.notes.marker;
  task.change.step = step;
  return task;
}

// The answer is noted whatever became of the switch or the party meanwhile: it is the one of this command, which named its vault.
EntryTask EntryHost::OnCommand(const std::string& answer, const EntryPlace& place, int64_t now_ms) {
  result_ = ReadEntryCommandAnswer(answer);
  if (!result_.made) return AfterCommand(place, now_ms);  // not known: the rows will say
  stage_ = Stage::kNoteAnswer;
  EntryTask task;
  task.kind = EntryTask::Kind::kNote;
  task.checkpoint = kept_.checkpoint;
  task.change.kind = EntryNoteChange::Kind::kAnswer;
  task.change.step = sends_[next_];
  task.change.attempt = attempt_;
  task.change.made = *result_.made;
  return task;
}

EntryTask EntryHost::AfterCommand(const EntryPlace& place, int64_t now_ms) {
  const EntryStep& step = sends_[next_];
  const std::string what = step.here + "/" + step.record;
  EntryShown* const shown = Shown(step.key);
  if (result_.made.value_or(false)) {
    sent_ = true;
    commands_.Done(step.key);
    away_ = false;
    if (!result_.confirmed) {
      // It waits, and every other one would have to wait behind it.
      view_.waiting = true;
      return Finish(now_ms);
    }
    ShowDone(step);
    ++next_;
    return Send(place, now_ms);
  }
  if (cancelled_ || result_.error == kEntryNotWanted) return End(kEntryLookSoonMillis);
  commands_.Failed(step.key, what, now_ms);
  if (result_.error == "VAULT_FULL") {
    if (shown) shown->reason = kEntryVaultFull;
    ++next_;
    return Send(place, now_ms);
  }
  if (result_.error == "STALE_RECORD") {
    sent_ = true;  // the row is another one by now: plan again
  } else {
    view_.waiting = away_ = true;
  }
  return Finish(now_ms);
}

EntryTask EntryHost::Finish(int64_t now_ms) {
  std::optional<int64_t> next = kEntryLookEveryMillis;
  if (sent_) next = kEntryLookSoonMillis;
  for (const std::optional<int64_t>& due : {quiet_.NextDue(now_ms), writes_.NextDue(now_ms), commands_.NextDue(now_ms)}) {
    if (due) next = std::min(*next, *due);
  }
  return End(next);
}

void EntryHost::Answer(const std::vector<EntryShown>& asked, bool use_here) {
  if (!view_.on) return;
  for (const EntryShown& entry : asked) {
    EntryShown* const shown = Shown(entry.key);
    if (!shown || shown->question_id == 0) continue;
    const bool leave = use_here && shown->question == Question::kArrived;
    // To leave it is said of the two versions, also when the row was written again as it was since the card was drawn.
    const bool same = leave && entry.question == Question::kArrived && entry.here == shown->here && entry.record == shown->record && entry.vault == shown->vault && entry.folder == shown->folder;
    if (shown->question_id != entry.question_id && !same) continue;
    answers_[entry.key] = Pressed{EntryAnswer{shown->here, shown->record, shown->record_seq, use_here && !leave, leave}, shown->vault, shown->folder};
    refused_.erase(entry.key);
    shown->question = Question::kNone;
    shown->question_id = 0;
  }
}

}  // namespace crescent::sync
