// Copyright 2026 Crescent Authors. MIT License.
// Entry sync, the pure half (see entry_sync.h).
#include "native/core/sync/entry_sync.h"

#include <algorithm>
#include <utility>

#include "native/core/config/entry_id.h"
#include "native/core/config/menus_map.h"
#include "native/core/config/mode_ids.h"
#include "native/core/config/secret_scan.h"
#include "native/core/sync/bytes.h"
#include "native/core/sync/entry_tables.h"

namespace crescent::sync {

namespace {

constexpr int64_t kNotesVersion = 1;
constexpr char kCollection[] = "settings";
constexpr char kScope[] = "all";

struct KindName {
  EntryKind kind;
  const char* name;
};
constexpr KindName kKindNames[] = {{EntryKind::kSetting, "set"},  {EntryKind::kRule, "rule"},     {EntryKind::kMenu, "menu"},
                                   {EntryKind::kPanel, "panel"},  {EntryKind::kWidget, "widget"}, {EntryKind::kMode, "mode"}, {EntryKind::kCommand, "cmd"}};

// `user.jira`: "user", then one or more parts of a-z, 0-9 and _ with a dot before each. (A key of `settings` has at most 64 letters, and "cfg.cmd." is eight of them.)
bool IsCommandId(std::string_view id) {
  constexpr size_t kMostBytes = 56;
  constexpr std::string_view kStart = "user.";
  if (id.size() > kMostBytes || !id.starts_with(kStart) || id.back() == '.' || id.find("..") != std::string_view::npos) return false;
  return std::all_of(id.begin(), id.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.'; });
}

bool IdOk(EntryKind kind, std::string_view id) {
  switch (kind) {
    case EntryKind::kSetting: {
      const std::vector<std::string>& synced = SyncedSettings();
      return std::find(synced.begin(), synced.end(), id) != synced.end();
    }
    case EntryKind::kMenu:
      return config::IsMenuId(id);
    case EntryKind::kMode:
      return config::IsModeId(id);
    case EntryKind::kCommand:
      return IsCommandId(id);
    case EntryKind::kRule:
    case EntryKind::kPanel:
    case EntryKind::kWidget:
      return config::IsEntryId(id);
  }
  return false;
}

bool IsHash(std::string_view text) {
  return text.size() == 64 && std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}
bool IsVersion(const std::string& text) { return text.empty() || text == kEntryDeleted || IsHash(text); }

// TOML has no null, so a value with one is nothing a file could hold.
bool HasNull(const Json& value) {
  if (value.is_null()) return true;
  if (value.is_array()) return std::any_of(value.items().begin(), value.items().end(), HasNull);
  if (value.is_object()) return std::any_of(value.members().begin(), value.members().end(), [](const Json::Member& member) { return HasNull(member.second); });
  return false;
}

// The kind of value: a setting is one plain value, everything else is a table.
bool ValueFits(EntryKind kind, const Json& value) {
  if (kind == EntryKind::kSetting) return value.is_bool() || value.is_int() || value.is_string();
  return value.is_object();
}

bool WidgetMayTravel(const Json& widget) {
  if (!widget.is_object() || widget.Has("exec")) return false;
  const Json* hidden = widget.Get("hidden");
  const Json* source = widget.Get("source");
  return (hidden && hidden->is_bool() && hidden->as_bool()) || (source && source->is_string() && source->as_string().rfind("mod:", 0) == 0);
}
bool ModeMayTravel(const Json& mode) {
  if (!mode.is_object()) return false;
  const std::vector<std::string>& synced = SyncedSettings();
  if (const Json* settings = mode.Get("settings")) {
    if (!settings->is_object()) return false;
    for (const auto& [section, keys] : settings->members()) {
      if (!keys.is_object()) return false;
      for (const auto& [name, value] : keys.members()) {
        if (std::find(synced.begin(), synced.end(), section + "." + name) == synced.end()) return false;
      }
    }
  }
  const Json* widgets = mode.Get("widget");
  if (!widgets) return true;
  return widgets->is_object() && std::all_of(widgets->members().begin(), widgets->members().end(), [](const Json::Member& widget) { return WidgetMayTravel(widget.second); });
}

bool OpensPath(const Json& holder) {
  const Json* const open = holder.Get("open");
  return open && open->is_object() && open->Has("path");
}
bool StepMayTravel(const Json& step) {
  const auto own = [](const Json& id) { return id.is_string() && (id.as_string().starts_with("user.") || id.as_string().starts_with("crescent.")); };
  if (!step.is_object()) return !own(step);
  const Json* const command = step.Get("command");
  return !step.Has("run") && !step.Has("mode") && !(command && own(*command)) && !OpensPath(step);
}
bool CommandMayTravel(const Json& command) {
  if (!command.is_object()) return false;
  size_t does = 0;
  for (const auto& [name, value] : command.members()) {
    const bool action = name == "url" || name == "open" || name == "steps";
    if (!action && name != "title" && name != "aliases" && name != "sites" && name != "notify") return false;
    does += action;
  }
  if (does != 1 || OpensPath(command)) return false;
  const Json* const steps = command.Get("steps");
  return !steps || !steps->is_array() || std::all_of(steps->items().begin(), steps->items().end(), &StepMayTravel);
}

EntryRecord::Kind ShapeOf(EntryKind kind, const Json& row) {
  using Kind = EntryRecord::Kind;
  if (!row.is_object()) return Kind::kUnsupported;
  const Json* version = row.Get("v");
  if (!version || !version->is_int() || version->as_int() != kEntryRowVersion) return Kind::kUnsupported;
  if (const Json* value = row.Get("value")) return row.members().size() == 2 && ValueFits(kind, *value) && !HasNull(*value) && EntryMayTravel(kind, *value) ? Kind::kLive : Kind::kUnsupported;
  const Json* deleted = row.Get("deleted");
  const Json* hash = row.Get("hash");
  const bool tombstone = row.members().size() == 3 && deleted && deleted->is_bool() && deleted->as_bool() && hash && hash->is_string() && IsHash(hash->as_string());
  return tombstone ? Kind::kDeleted : Kind::kUnsupported;
}

Json PutOp(const std::string& key, Json row) {
  Json op = Json::MakeObject();
  op.Set("op", "collection.put");
  op.Set("collection", kCollection);
  op.Set("key", key);
  op.Set("value", std::move(row));
  op.Set("scope", kScope);
  return op;
}
Json OneOp(const std::string& key, Json row) {
  Json ops = Json::MakeArray();
  ops.Push(PutOp(key, std::move(row)));
  return ops;
}

bool IsText(const Json* value, const char* text) { return value && value->is_string() && value->as_string() == text; }

// The row is the one a command was sent over, not written since. A row that was not there cannot have come and gone: rows are never deleted.
bool NotWrittenSince(const EntrySent& sent, const EntryRecord& record, const std::string& version) {
  return sent.over == version && (version.empty() || (record.seq != 0 && record.seq == sent.over_seq));
}

// There is room for what a command would send of the entry now.
bool SentFits(const EntryPlanInput& input, const std::string& key, const EntryHere* here, const EntryRecord& record) {
  const std::optional<Json> row = here ? EntryRow(here->value) : EntryDeletionRow(record.version);
  return row && EntryFits(input.size, record.bytes, key, *row);
}

// Why the entry is this computer's alone: it names a program, holds what stays here, or a text that looks like a secret. Empty: it is not. No other computer changes it then, and nobody is
// asked whether one may: "Use the others'" would take away what was never sent, and the question would show it.
std::string OwnFor(const std::string& key, const EntryHere* here) {
  if (!here || here->value.empty()) return std::string();
  for (const char* const own : {kEntryNamesProgram, kEntryStaysHere, kEntryHoldsSecret, kEntryRunsOwn, kEntryForeignSite, kEntryAddressWord}) {
    if (here->problem == own) return here->problem;
  }
  const std::optional<EntryKey> parsed = ParseEntryKey(key);
  const std::optional<Json> row = EntryRow(here->value);
  return parsed && row && row->Has("value") && !EntryMayTravel(parsed->kind, *row->Get("value")) ? kEntryStaysHere : std::string();
}

EntryStep StepFor(const Crypto& crypto, const EntryPlanInput& input, const std::string& key, const EntryHere* here, const EntryRecord& record, const EntryNote& note) {
  using Action = EntryStep::Action;
  using Question = EntryStep::Question;
  EntryStep step;
  step.key = key;
  step.note = note;
  step.record = record.version;
  step.record_seq = record.seq;
  const std::optional<EntryKind> kind = EntryKindOf(key);
  const bool asks = kind && EntryAsksFirst(*kind);
  if (asks && here && !ParseEntryKey(key)) {  // a command whose name no row can have: nothing is known of it, and nothing is remembered
    step.note = EntryNote();
    step.reason = here->problem.empty() ? kEntryNameTooLong : here->problem;
    return step;
  }
  // To take what arrived, or to leave it, is said for this plan alone. When it cannot be done now, it is asked again: a word that was free then, or a file that had room, is another matter later.
  std::optional<EntryAnswer> pressed;
  if (asks && step.note.answer && !step.note.answer->use_here) pressed = std::exchange(step.note.answer, std::nullopt);
  if (here && !here->value.empty()) step.here = EntryVersion(crypto, here->value);
  // It is there: from now on taking the entry out here is a removal, whatever holds this step, and also when no row exists yet. With no base at all a record would be put in its place later.
  if (here && step.note.base.empty()) step.note.base = kEntryUnsure;
  if (record.kind == EntryRecord::Kind::kUnsupported) {
    step.reason = record.refused ? kEntryRefusedRecord : kEntryNewerRecord;
    return step;
  }
  // The id is in the key of the row, so it would be said with it. It is held here and there, whatever the entry holds.
  if ((here || record.kind == EntryRecord::Kind::kLive) && !config::LooksLikeSecret(key).empty()) {
    step.reason = kEntryHoldsSecret;
    return step;
  }
  if (record.waiting && !record.waiting->empty()) {
    if (step.note.sent && step.note.sent->attempt == *record.waiting) step.note.sent->queued = true;
    step.reason = kEntryOnItsWay;
    return step;
  }
  if (here && here->value.empty()) {  // there, and nothing can be said of it
    step.reason = here->problem.empty() ? kEntryHasMistake : here->problem;
    return step;
  }
  const bool live = record.kind == EntryRecord::Kind::kLive;
  const std::string own = OwnFor(key, here);
  if (!record.waiting && (record.kind != EntryRecord::Kind::kNone || step.note.sent)) {
    // Whether a command waits is not known, so nothing is done, also not what the person said before. All that is noted is that the two were the same: if an older value is put back here
    // later, it is an edit, although it is the base of now.
    if (asks || step.record.empty() || step.here == step.record || (step.here.empty() && !live)) {
      if (!step.record.empty() && !step.note.base.empty() && step.note.base != step.record) step.note.base = kEntryUnsure;
      step.reason = kEntryOnItsWay;
    } else if (!own.empty()) {
      step.reason = own;
    } else {
      step.question = step.here.empty() ? Question::kGone : Question::kDiffers;
    }
    return step;
  }

  if (step.note.sent) {
    const EntrySent sent = *step.note.sent;
    if (sent.version == step.record) {
      // Without knowing that the command was made, the row may be another computer's, and what is here now may be what the two had in common before.
      step.note.base = sent.queued ? sent.version : std::string(kEntryUnsure);
      step.note.sent.reset();
    } else if (NotWrittenSince(sent, record, step.record)) {
      const bool same_here = sent.version == (step.here.empty() ? std::string(kEntryDeleted) : step.here);
      if (!sent.queued || !same_here || record.taken_back) {
        step.note.sent.reset();
      } else if (input.size.state_bytes >= sent.state_bytes && !SentFits(input, key, here, record)) {
        step.reason = kEntryVaultFull;  // it arrived and was dropped: again only after an edit, or when there is room
        step.note.sent->state_bytes = input.size.state_bytes;
        return step;
      }  // Else it is sent again, and remembered until that command is made (NoteEntrySent). Where there is room it was not dropped for want of it: it was taken back, and nobody said so.
    } else {
      // Another version is there, or the same one written again. Whether it came after the one sent, or instead of it, cannot be told. An answer was for what was there before.
      step.note.base = kEntryUnsure;
      step.note.answer.reset();
      step.note.sent.reset();
    }
  }

  if (step.here == step.record || (step.here.empty() && !live)) {
    if (!step.record.empty()) step.note.base = step.record;
    step.note.answer.reset();
    step.note.left.reset();
    step.synced = live;
    return step;
  }

  const std::string base = step.note.base;
  auto unseen = [&record](const std::string& version) { return record.unseen ? record.unseen->count(version) != 0 : record.seen.count(version) == 0; };
  enum class Way { kSend, kTake, kAsk } way = Way::kAsk;
  if (step.record.empty()) {
    way = Way::kSend;  // whatever the base is. It is kept all the same: rows do not vanish, so a missing one says the vault was not read whole
  } else if (step.here.empty()) {  // and the record is live
    if (base.empty() || (base == kEntryDeleted && !unseen(base))) way = Way::kTake;
  } else if (!base.empty()) {
    if (step.here == base) {
      if (!unseen(base)) way = Way::kTake;
    } else if (step.record == base) {
      way = Way::kSend;
    }
  }
  const auto holds = [&step, &record](const EntryAnswer& answer) {
    return !step.record.empty() && answer.here == step.here && answer.record == step.record && record.seq != 0 && answer.record_seq == record.seq;
  };
  // (A newer version of what this computer had from the others is taken as ever: nothing here was changed. WritableEntrySteps holds one that would name a program. Of a kind that asks first it is
  // not: it would be asked, and the question would show what is here.)
  const auto alone = [&own, &step, &base, live, asks](Way next) {
    return !own.empty() && (next == Way::kAsk || (next == Way::kTake && (asks || !live || step.here != base || step.note.answer)));
  };
  const auto stays = [&own, &step, live] {
    step.reason = !live && own == kEntryNamesProgram ? std::string(kEntryProgramStays) : own;
    step.note.answer.reset();
    return step;
  };
  if (asks && alone(way)) return stays();
  // These two very versions were left as they are. That holds whatever is known of how they came about: a row's history is made anew from a snapshot, and knows less then.
  const bool left = asks && step.note.left == EntryLeft{step.here, step.record};
  if (!left) step.note.left.reset();
  // What differs and cannot be sent as it is here. "Use this computer's" would close the question and change nothing anywhere.
  const auto held_here = [&key, here] {
    if (!here || !here->problem.empty()) return here ? here->problem : std::string();
    const std::optional<Json> row = EntryRow(here->value);
    return row && EntryOpsAllowed(OneOp(key, *row)) ? std::string() : std::string(kEntryTooLarge);
  };
  // New, or changed there alone, or it can only be taken or left (a deletion too); and it waits for the person. There is no answer to it that sends anything.
  const bool arrived = left || (asks && ((live && way == Way::kTake) || (way == Way::kAsk && !held_here().empty())));
  if (step.note.answer && (arrived || !holds(*step.note.answer))) step.note.answer.reset();
  if (step.note.answer) way = step.note.answer->use_here ? Way::kSend : Way::kTake;
  if (asks && !step.note.answer) {
    // To leave it is said of the two versions, as the note of it is, whoever wrote the row anew since. To take it, of this very write of the row.
    const bool valid = pressed && (pressed->leave ? arrived && pressed->here == step.here && pressed->record == step.record : holds(*pressed));
    if (!valid) pressed.reset();
    if (pressed && !pressed->leave) {
      way = Way::kTake;
      step.note.left.reset();
    } else if (pressed || left) {
      step.note.left = EntryLeft{step.here, step.record};
      step.reason = kEntryLeftOut;
      return step;
    } else if (live && way != Way::kSend) {
      way = Way::kAsk;
      const std::optional<config::Value> fields = EntryTable(record.value);
      if (!fields || EntryHoldsSecret(*fields)) {  // the question would show it, and it could not be written
        step.reason = kEntryHoldsSecret;
        return step;
      }
    }
  }

  if (alone(way)) return stays();

  switch (way) {
    case Way::kAsk:
      step.question = arrived ? Question::kArrived : step.here.empty() ? Question::kGone : Question::kDiffers;
      if (arrived) step.reason = held_here();
      break;
    case Way::kTake:
      step.action = live ? Action::kTake : Action::kRemove;
      step.value = record.value;
      break;
    case Way::kSend: {
      const std::optional<Json> row = step.here.empty() ? EntryDeletionRow(step.record) : EntryRow(here->value);
      if (here && !here->problem.empty()) {
        step.reason = here->problem;
      } else if (!own.empty()) {
        step.reason = own;
      } else if (!row || !EntryOpsAllowed(OneOp(key, *row))) {
        step.reason = kEntryTooLarge;
      } else {
        step.action = step.here.empty() ? Action::kSendDeletion : Action::kSend;
        if (here) step.value = here->value;
      }
      break;
    }
  }
  return step;
}

// ---- Reading the notes ----
// Every member is there and has its type, and there is no other: half a note could remove what the other half would have kept.

bool Text(const Json& object, const char* key, std::string* out) {
  const Json* value = object.Get(key);
  if (!value || !value->is_string()) return false;
  *out = value->as_string();
  return true;
}
bool Number(const Json& object, const char* key, int64_t* out) {
  const Json* value = object.Get(key);
  if (!value || !value->is_int()) return false;
  *out = value->as_int();
  return *out >= 0;  // all of them count something
}
bool Flag(const Json& object, const char* key, bool* out) {
  const Json* value = object.Get(key);
  if (!value || !value->is_bool()) return false;
  *out = value->as_bool();
  return true;
}
bool Shape(const Json* value, size_t members) { return value && value->is_object() && value->members().size() == members; }
bool IsRowKey(const std::string& key) { return key.compare(0, sizeof(kEntryPrefix) - 1, kEntryPrefix) == 0; }  // also one of a later build's: it is kept as it is

bool IsNotesId(const std::string& id) { return id.size() == 32 && id.find_first_not_of("0123456789abcdef") == std::string::npos; }

bool ReadNote(const Json& json, EntryNote* note) {
  if (!json.is_object() || !Text(json, "base", &note->base) || !(IsVersion(note->base) || note->base == kEntryUnsure)) return false;
  size_t members = 1;
  if (const Json* sent = json.Get("sent")) {
    ++members;
    EntrySent read;
    if (!Shape(sent, 6) || !Text(*sent, "attempt", &read.attempt) || read.attempt.empty() || !Text(*sent, "version", &read.version) || read.version.empty() || !IsVersion(read.version) || !Text(*sent, "over", &read.over) || !IsVersion(read.over) ||
        !Number(*sent, "overSeq", &read.over_seq) || !Number(*sent, "stateBytes", &read.state_bytes) || !Flag(*sent, "queued", &read.queued)) {
      return false;
    }
    note->sent = std::move(read);
  }
  if (const Json* answer = json.Get("answer")) {
    ++members;
    EntryAnswer read;
    if (!Shape(answer, 4) || !Text(*answer, "here", &read.here) || !IsVersion(read.here) || !Text(*answer, "record", &read.record) || !IsVersion(read.record) ||
        !Number(*answer, "recordSeq", &read.record_seq) || !Flag(*answer, "useHere", &read.use_here)) {
      return false;
    }
    note->answer = std::move(read);
  }
  if (const Json* left = json.Get("left")) {
    ++members;
    EntryLeft read;
    if (!Shape(left, 2) || !Text(*left, "here", &read.here) || !IsVersion(read.here) || !Text(*left, "record", &read.record) || read.record.empty() || !IsVersion(read.record)) return false;
    note->left = std::move(read);
  }
  return json.members().size() == members;
}

// Such a file is one entry, and goes with it: an intent without a new text.
bool IsModeFile(const std::string& file) { return file.starts_with(kEntryModesFolder); }

bool ReadIntent(const Json& json, std::string* file, EntryIntent* intent) {
  const Json* entries = json.is_object() ? json.Get("entries") : nullptr;
  if (!Shape(&json, 9) || !Text(json, "file", file) || file->empty() || !Text(json, "from", &intent->from) || !(intent->from.empty() || IsHash(intent->from)) ||
      !Text(json, "to", &intent->to) || !(IsHash(intent->to) || (intent->to.empty() && IsModeFile(*file) && !intent->from.empty())) || !Text(json, "temp", &intent->temp) || !IsEntryTempName(intent->temp) ||
      !Text(json, "fromFile", &intent->from_file) || !Text(json, "toFile", &intent->to_file) || !Text(json, "folder", &intent->folder) || !Text(json, "folderId", &intent->folder_id) || !entries || !entries->is_object()) {
    return false;
  }
  for (const auto& [key, version] : entries->members()) {
    if (!IsRowKey(key) || !version.is_string() || version.as_string().empty() || !IsVersion(version.as_string())) return false;
    const std::optional<EntryKey> parsed = ParseEntryKey(key);
    if (parsed && EntryFileName(*parsed) != *file) return false;
    if (intent->to.empty() && version.as_string() != kEntryDeleted) return false;
    intent->entries[key] = version.as_string();
  }
  return true;
}

bool ReadNotesOfThisVersion(const Json& json, EntryNotes* notes) {
  const Json* marker = json.Get("marker");
  const Json* entries = json.Get("entries");
  const Json* intents = json.Get("intents");
  const Json* arrived = json.Get("arrived");
  if (!Shape(&json, arrived ? 11 : 10) || (arrived && !arrived->is_object()) || !Text(json, "id", &notes->id) || !(notes->id.empty() || IsNotesId(notes->id)) || !Number(json, "count", &notes->count) ||
      !Number(json, "attempts", &notes->attempts) || !Text(json, "vault", &notes->vault) || !Text(json, "device", &notes->device) || !Text(json, "configFolder", &notes->config_folder) || !Shape(marker, 2) ||
      !Text(*marker, "folder", &notes->marker.folder) || !Number(*marker, "generation", &notes->marker.generation) || !entries || !entries->is_object() || !intents ||
      !intents->is_array()) {
    return false;
  }
  for (const auto& [key, value] : entries->members()) {
    if (!IsRowKey(key) || !ReadNote(value, &notes->entries[key])) return false;
  }
  for (const auto& [key, version] : arrived ? arrived->members() : std::vector<Json::Member>()) {
    if (!IsRowKey(key) || !version.is_string() || !(IsHash(version.as_string()) || version.as_string() == kEntryUnsure)) return false;
    notes->arrived[key] = version.as_string();
  }
  for (const Json& value : intents->items()) {
    std::string file;
    EntryIntent intent;
    if (!ReadIntent(value, &file, &intent) || !notes->intents.emplace(file, std::move(intent)).second) return false;
  }
  return true;
}

// The kinds of which it matters where an entry came from.
bool TellsArrivals(const std::string& key) {
  const std::optional<EntryKey> parsed = ParseEntryKey(key);
  return parsed && parsed->kind == EntryKind::kMenu;
}
// The file has, or may have, this version from another computer.
void NoteArrival(const std::string& key, const std::string& version, EntryNotes* notes) {
  if (!TellsArrivals(key)) return;
  if (version == kEntryDeleted) {
    notes->arrived.erase(key);
  } else {
    notes->arrived[key] = version;
  }
}

// A group of the person's own menus that a plan would take out: it stays until what is in it goes too (see PlanEntries). Under a first part of Crescent's own there are no groups.
void AskForGroups(const EntryPlanInput& input, std::vector<EntryStep>* steps) {
  std::set<std::string> removed;
  for (const EntryStep& step : *steps) {
    if (step.action == EntryStep::Action::kRemove) removed.insert(step.key);
  }
  for (EntryStep& step : *steps) {
    if (step.action != EntryStep::Action::kRemove || step.note.answer) continue;  // (after an answer the file layer holds it: kEntryHoldsRows)
    const std::optional<EntryKey> key = ParseEntryKey(step.key);
    if (!key || key->kind != EntryKind::kMenu || config::IsReservedMenuName(std::string_view(key->id).substr(0, key->id.find('.')))) continue;
    const std::string inside = step.key + ".";
    const bool stays = std::any_of(input.here.begin(), input.here.end(), [&](const auto& entry) { return entry.first.starts_with(inside) && removed.count(entry.first) == 0; });
    if (!stays) continue;
    step.action = EntryStep::Action::kNone;
    step.question = EntryStep::Question::kDiffers;
    step.value.clear();
  }
}

void KeepNote(const std::string& key, const EntryNote& note, EntryNotes* notes) {
  if (note == EntryNote()) {
    notes->entries.erase(key);
  } else {
    notes->entries[key] = note;
  }
}

}  // namespace

const std::vector<std::string>& SyncedSettings() {
  static const std::vector<std::string>* const kSynced =
      new std::vector<std::string>{"appearance.page_frame",   "appearance.favorite_columns", "appearance.dim_unloaded", "appearance.tab_size", "appearance.tab_spacing",
                                   "sidebar.side",            "sidebar.edge_reveal",         "peek.size",               "peek.dim"};
  return *kSynced;
}

std::optional<EntryKey> ParseEntryKey(std::string_view key) {
  const std::string_view prefix = kEntryPrefix;
  if (key.substr(0, prefix.size()) != prefix) return std::nullopt;
  key.remove_prefix(prefix.size());
  const size_t dot = key.find('.');
  if (dot == std::string_view::npos) return std::nullopt;
  for (const KindName& name : kKindNames) {
    if (key.substr(0, dot) != name.name) continue;
    const std::string_view id = key.substr(dot + 1);
    if (!IdOk(name.kind, id)) return std::nullopt;
    return EntryKey{name.kind, std::string(id)};
  }
  return std::nullopt;
}

std::optional<EntryKind> EntryKindOf(std::string_view key) {
  for (const KindName& name : kKindNames) {
    if (key.starts_with(std::string(kEntryPrefix) + name.name + ".")) return name.kind;
  }
  return std::nullopt;
}

std::string EntryIdOf(const std::string& key) { return EntryKindOf(key) ? key.substr(key.find('.', sizeof(kEntryPrefix) - 1) + 1) : key; }

bool EntryAsksFirst(EntryKind kind) { return kind == EntryKind::kCommand; }

bool EntryMayTravel(EntryKind kind, const Json& value) {
  if (kind == EntryKind::kCommand) return CommandMayTravel(value);
  if (kind == EntryKind::kWidget) return WidgetMayTravel(value);
  if (kind == EntryKind::kMode) return ModeMayTravel(value);
  if (kind == EntryKind::kPanel) return value.is_object() && !value.Has("open_at_start");
  return true;
}

std::string FormatEntryKey(const EntryKey& key) {
  for (const KindName& name : kKindNames) {
    if (name.kind == key.kind) return std::string(kEntryPrefix) + name.name + "." + key.id;
  }
  return std::string();
}

std::string EntryFileName(const EntryKey& key) {
  switch (key.kind) {
    case EntryKind::kSetting:
      return "settings.toml";
    case EntryKind::kRule:
      return "rules.toml";
    case EntryKind::kMenu:
      return "menus.toml";
    case EntryKind::kPanel:
    case EntryKind::kWidget:
      return "layout.toml";
    case EntryKind::kMode:
      return kEntryModesFolder + key.id + ".toml";
    case EntryKind::kCommand:
      return "commands.jsonc";
  }
  return std::string();
}

std::string EntryVersion(const Crypto& crypto, std::string_view canonical_value) { return Hex(crypto.Sha256(ToBytes(std::string(canonical_value)))); }

std::optional<Json> EntryRow(std::string_view canonical_value) {
  try {
    Json value = ParseJson(std::string(canonical_value));
    if (HasNull(value) || CanonicalJson(value) != canonical_value) return std::nullopt;
    Json row = Json::MakeObject();
    row.Set("v", kEntryRowVersion);
    row.Set("value", std::move(value));
    return row;
  } catch (const ProtocolError&) {
    return std::nullopt;
  }
}

std::optional<Json> EntryDeletionRow(const std::string& version) {
  if (!IsHash(version)) return std::nullopt;
  Json row = Json::MakeObject();
  row.Set("v", kEntryRowVersion);
  row.Set("deleted", true);
  row.Set("hash", version);
  return row;
}

int64_t EntryRowBytes(const std::string& key, const Json& row, std::string_view scope) { return static_cast<int64_t>(key.size() + CanonicalJson(row).size() + scope.size() + 32); }

EntryRecord ReadEntryRow(const Crypto& crypto, const std::string& key, const Json& value, std::string_view scope) {
  EntryRecord record;
  record.kind = EntryRecord::Kind::kUnsupported;
  try {
    record.bytes = EntryRowBytes(key, value, scope);
    const std::optional<EntryKey> parsed = ParseEntryKey(key);
    if (!parsed || scope != kScope) return record;
    const EntryRecord::Kind kind = ShapeOf(parsed->kind, value);
    if (kind == EntryRecord::Kind::kDeleted) {
      record.version = kEntryDeleted;
    } else if (kind == EntryRecord::Kind::kLive) {
      record.value = CanonicalJson(*value.Get("value"));
      record.version = EntryVersion(crypto, record.value);
    }
    record.kind = kind;
    const Json* const version = value.Get("v");
    record.refused = kind == EntryRecord::Kind::kUnsupported && version && version->is_int() && version->as_int() == kEntryRowVersion && value.Has("value") && value.members().size() == 2;
  } catch (const ProtocolError&) {
    record.kind = EntryRecord::Kind::kUnsupported;
  }
  return record;
}

Json EntryCommand(const std::string& key, Json row) {
  Json actor = Json::MakeObject();
  actor.Set("type", "user");
  actor.Set("name", kEntryActorName);
  Json command = Json::MakeObject();
  command.Set("actor", std::move(actor));
  command.Set("ops", OneOp(key, std::move(row)));
  return command;
}

bool EntryOpsAllowed(const Json& ops) {
  if (!ops.is_array() || ops.items().size() != 1) return false;
  const Json& op = ops.items().front();
  if (!op.is_object() || op.members().size() != 5 || !IsText(op.Get("op"), "collection.put") || !IsText(op.Get("collection"), kCollection) || !IsText(op.Get("scope"), kScope)) {
    return false;
  }
  const Json* key = op.Get("key");
  const Json* row = op.Get("value");
  if (!key || !key->is_string() || !row) return false;
  const std::optional<EntryKey> parsed = ParseEntryKey(key->as_string());
  if (!parsed || ShapeOf(parsed->kind, *row) == EntryRecord::Kind::kUnsupported) return false;
  try {
    // The size (kMaxEntryRowBytes) and the nesting are the reducer's own rule: an op it refuses would be sent and then ignored everywhere.
    return CheckOpShape(op) == nullptr;
  } catch (const ProtocolError&) {
    return false;
  }
}

bool EntryFits(const EntryVaultSize& size, int64_t bytes_now, const std::string& key, const Json& row) {
  const int64_t growth = EntryRowBytes(key, row) - bytes_now;
  if (growth <= 0) return true;
  if (size.state_bytes + growth > size.state_budget) return false;
  return row.Has("deleted") || size.entry_bytes + growth <= kMaxEntryVaultBytes;
}

std::vector<EntryStep> PlanEntries(const crescent_crypto* table, const EntryPlanInput& input) {
  std::vector<EntryStep> steps;
  if (!input.usable) return steps;
  try {
    const Crypto crypto(table);
    std::set<std::string> keys;
    for (const auto& [key, entry] : input.here) keys.insert(key);
    for (const auto& [key, record] : input.records) keys.insert(key);
    for (const auto& [key, note] : input.notes) keys.insert(key);
    static const EntryRecord* const kNoRecord = new EntryRecord();
    static const EntryNote* const kNoNote = new EntryNote();
    for (const std::string& key : keys) {
      const auto here = input.here.find(key);
      const auto found = input.records.find(key);
      const auto note = input.notes.find(key);
      const EntryRecord& record = found == input.records.end() ? *kNoRecord : found->second;
      EntryStep step = StepFor(crypto, input, key, here == input.here.end() ? nullptr : &here->second, record, note == input.notes.end() ? *kNoNote : note->second);
      if (step.action == EntryStep::Action::kSend || step.action == EntryStep::Action::kSendDeletion) {
        const std::optional<Json> row = step.action == EntryStep::Action::kSend ? EntryRow(step.value) : EntryDeletionRow(step.record);
        if (!row || !EntryFits(input.size, record.bytes, key, *row)) {
          step.action = EntryStep::Action::kNone;
          step.value.clear();
          step.reason = kEntryVaultFull;
        }
      }
      steps.push_back(std::move(step));
    }
    AskForGroups(input, &steps);
  } catch (...) {
    steps.clear();
  }
  return steps;
}

bool IsEntryTempName(std::string_view name) {
  constexpr std::string_view kStart = ".crescent-tmp-";
  if (name.substr(0, kStart.size()) != kStart) return false;
  name.remove_prefix(kStart.size());
  return name.size() == 16 && std::all_of(name.begin(), name.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

std::string WriteEntryNotes(const EntryNotes& notes) {
  try {
    Json entries = Json::MakeObject();
    for (const auto& [key, note] : notes.entries) {
      Json one = Json::MakeObject();
      one.Set("base", note.base);
      if (note.sent) {
        Json sent = Json::MakeObject();
        sent.Set("attempt", note.sent->attempt);
        sent.Set("version", note.sent->version);
        sent.Set("over", note.sent->over);
        sent.Set("overSeq", note.sent->over_seq);
        sent.Set("stateBytes", note.sent->state_bytes);
        sent.Set("queued", note.sent->queued);
        one.Set("sent", std::move(sent));
      }
      if (note.answer) {
        Json answer = Json::MakeObject();
        answer.Set("here", note.answer->here);
        answer.Set("record", note.answer->record);
        answer.Set("recordSeq", note.answer->record_seq);
        answer.Set("useHere", note.answer->use_here);
        one.Set("answer", std::move(answer));
      }
      if (note.left) {
        Json left = Json::MakeObject();
        left.Set("here", note.left->here);
        left.Set("record", note.left->record);
        one.Set("left", std::move(left));
      }
      entries.Set(key, std::move(one));
    }
    // A list, and not an object by file name: a file name may hold what a key of canonical JSON may not ("modes/focus.toml").
    Json intents = Json::MakeArray();
    for (const auto& [file, intent] : notes.intents) {
      Json versions = Json::MakeObject();
      for (const auto& [key, version] : intent.entries) versions.Set(key, version);
      Json one = Json::MakeObject();
      one.Set("file", file);
      one.Set("from", intent.from);
      one.Set("to", intent.to);
      one.Set("temp", intent.temp);
      one.Set("fromFile", intent.from_file);
      one.Set("toFile", intent.to_file);
      one.Set("folder", intent.folder);
      one.Set("folderId", intent.folder_id);
      one.Set("entries", std::move(versions));
      intents.Push(std::move(one));
    }
    Json marker = Json::MakeObject();
    marker.Set("folder", notes.marker.folder);
    marker.Set("generation", notes.marker.generation);
    Json file = Json::MakeObject();
    file.Set("v", kNotesVersion);
    file.Set("id", notes.id);
    file.Set("count", notes.count);
    file.Set("attempts", notes.attempts);
    file.Set("vault", notes.vault);
    file.Set("device", notes.device);
    file.Set("configFolder", notes.config_folder);
    file.Set("marker", std::move(marker));
    file.Set("entries", std::move(entries));
    file.Set("intents", std::move(intents));
    if (!notes.arrived.empty()) {
      Json arrived = Json::MakeObject();
      for (const auto& [key, version] : notes.arrived) arrived.Set(key, version);
      file.Set("arrived", std::move(arrived));
    }
    std::string text = CanonicalJson(file);
    // What would not be read back is not written: it would stop entry sync for good.
    EntryNotes back;
    if (ReadEntryNotes(text, &back) != EntryNotesRead::kOk || !(back == notes)) return std::string();
    return text;
  } catch (...) {
    return std::string();
  }
}

EntryNotesRead ReadEntryNotes(std::string_view text, EntryNotes* notes) {
  *notes = EntryNotes();
  if (text.size() > kMaxEntryNotesBytes) return EntryNotesRead::kDamaged;
  try {
    const Json json = ParseJson(std::string(text));
    const Json* version = json.is_object() ? json.Get("v") : nullptr;
    if (!version || !version->is_int()) return EntryNotesRead::kDamaged;
    if (version->as_int() > kNotesVersion) return EntryNotesRead::kNewer;
    EntryNotes read;
    if (version->as_int() != kNotesVersion || !ReadNotesOfThisVersion(json, &read)) return EntryNotesRead::kDamaged;
    *notes = std::move(read);
    return EntryNotesRead::kOk;
  } catch (...) {
    return EntryNotesRead::kDamaged;
  }
}

EntryNotesCheck CheckEntryNotes(const std::optional<EntryCheckpoint>& checkpoint, const std::optional<std::vector<std::string>>& row_keys, const std::string& fresh_id, EntryNotes* notes) {
  if (checkpoint && !notes->id.empty() && notes->id == checkpoint->id && notes->count >= checkpoint->count) return EntryNotesCheck::kGood;
  if (!checkpoint && *notes == EntryNotes()) {
    notes->id = fresh_id;
    return EntryNotesCheck::kFirstUse;
  }
  if (!row_keys) return EntryNotesCheck::kNotYet;
  EntryNotes kept;  // of no place: BindEntryNotes would forget again what is unsure now
  kept.id = fresh_id;
  for (const auto& [key, note] : notes->entries) kept.entries[key].base = kEntryUnsure;
  for (const std::string& key : *row_keys) {
    if (IsRowKey(key)) kept.entries[key].base = kEntryUnsure;
  }
  kept.arrived = std::move(notes->arrived);
  DistrustArrivals(&kept);
  kept.intents = std::move(notes->intents);
  for (auto& [file, intent] : kept.intents) intent.entries.clear();  // the file beside is still to be put right
  *notes = std::move(kept);
  return EntryNotesCheck::kLost;
}

void ForgetEntries(EntryNotes* notes) {
  notes->entries.clear();
  for (auto& [file, intent] : notes->intents) intent.entries.clear();
}

bool BindEntryNotes(EntryNotes* notes, const std::string& vault, const std::string& device, const std::string& config_folder, std::vector<std::string>* left_behind) {
  if (notes->vault == vault && notes->device == device && notes->config_folder == config_folder) return false;
  if (!notes->vault.empty() || !notes->device.empty() || !notes->config_folder.empty()) {
    ForgetEntries(notes);
    if (notes->config_folder != config_folder) notes->marker = RecordMarker();
  }
  // By their own folder: notes that were lost are of no place, and keep their intents.
  for (auto intent = notes->intents.begin(); intent != notes->intents.end();) {
    if (intent->second.folder == config_folder) {
      ++intent;
      continue;
    }
    left_behind->push_back(intent->second.folder + "/" + (IsModeFile(intent->first) ? kEntryModesFolder : "") + intent->second.temp);
    intent = notes->intents.erase(intent);
  }
  notes->vault = vault;
  notes->device = device;
  notes->config_folder = config_folder;
  return true;
}

bool EntryFolderChanged(const EntryNotes& notes, const std::optional<RecordMarker>& found) {
  if (notes.marker.empty()) return false;
  RecordMemory memory;  // the same rule as for the theme folders
  memory.marker = notes.marker;
  if (!notes.entries.empty() || !notes.intents.empty()) memory.base.emplace(kEntryPrefix, RecordBaseEntry());
  return RecordFolderChanged(memory, found);
}

bool EntryArrived(const EntryNotes& notes, const std::string& key, const std::string& version) {
  if (!TellsArrivals(key)) return false;
  const auto known = notes.arrived.find(key);
  if (known != notes.arrived.end() && (known->second == version || known->second == kEntryUnsure)) return true;
  // A write that was begun and is not settled: the file may have it already.
  return std::any_of(notes.intents.begin(), notes.intents.end(), [&](const auto& intent) {
    const auto entry = intent.second.entries.find(key);
    return entry != intent.second.entries.end() && entry->second == version;
  });
}

void DistrustArrivals(EntryNotes* notes) {
  for (const auto& [key, note] : notes->entries) NoteArrival(key, kEntryUnsure, notes);
  for (auto& [key, version] : notes->arrived) version = kEntryUnsure;
}

void NoteEntryPlan(const std::vector<EntryStep>& steps, EntryNotes* notes) {
  for (const EntryStep& step : steps) {
    KeepNote(step.key, step.note, notes);
    const auto arrived = notes->arrived.find(step.key);
    if (arrived == notes->arrived.end()) continue;
    if (step.here.empty()) {
      if (step.note.base == kEntryDeleted) notes->arrived.erase(arrived);  // gone everywhere
    } else if (arrived->second == kEntryUnsure) {
      arrived->second = step.here;
    } else if (arrived->second != step.here) {
      notes->arrived.erase(arrived);  // edited here
    }
  }
}

std::string NoteEntrySend(const EntryStep& step, int64_t state_bytes, EntryNotes* notes) {
  if (step.action != EntryStep::Action::kSend && step.action != EntryStep::Action::kSendDeletion) return std::string();
  EntrySent sent;
  sent.attempt = notes->id + "." + std::to_string(++notes->attempts);
  sent.version = step.action == EntryStep::Action::kSend ? step.here : std::string(kEntryDeleted);
  sent.over = step.record;
  sent.over_seq = step.record_seq;
  sent.state_bytes = state_bytes;
  const std::string attempt = sent.attempt;
  notes->entries[step.key].sent = std::move(sent);
  return attempt;
}

void NoteEntrySent(const EntryStep& step, const std::string& attempt, bool queued, EntryNotes* notes) {
  const auto found = notes->entries.find(step.key);
  if (found == notes->entries.end() || !found->second.sent || found->second.sent->attempt != attempt) return;
  EntryNote note = found->second;
  if (queued) {
    note.sent->queued = true;
  } else if (!note.sent->queued) {  // a command that was seen waiting was made, whatever is said of it now
    note.sent = step.note.sent;
  }
  KeepNote(step.key, note, notes);
}

void FinishEntryIntent(const std::string& file, EntryNotes* notes) {
  const auto found = notes->intents.find(file);
  if (found == notes->intents.end()) return;
  for (const auto& [key, version] : found->second.entries) {
    notes->entries[key] = EntryNote{version};
    NoteArrival(key, version, notes);
  }
  notes->intents.erase(found);
}

void DistrustEntryFile(const std::string& file, const std::set<std::string>& keys, EntryNotes* notes) {
  std::set<std::string> all = keys;
  for (const auto& [key, note] : notes->entries) {
    const std::optional<EntryKey> parsed = ParseEntryKey(key);
    if (parsed && EntryFileName(*parsed) == file) all.insert(key);
  }
  if (const auto intent = notes->intents.find(file); intent != notes->intents.end()) {
    for (const auto& [key, version] : intent->second.entries) all.insert(key);
    intent->second.entries.clear();  // a stop from here on must not take the write for done: SettleEntryIntent would note its versions again
  }
  for (const std::string& key : all) {
    notes->entries[key] = EntryNote{std::string(kEntryUnsure)};
    NoteArrival(key, kEntryUnsure, notes);
  }
}

void SettleEntryIntent(const std::string& file, const std::string& text_hash, EntryCut cut, const std::map<std::string, std::string>& here, EntryNotes* notes) {
  const auto found = notes->intents.find(file);
  if (found == notes->intents.end()) return;
  if (cut == EntryCut::kAskAll) {
    std::set<std::string> keys;
    for (const auto& [key, version] : here) keys.insert(key);
    DistrustEntryFile(file, keys, notes);
    notes->intents.erase(file);
    return;
  }
  if (text_hash == found->second.to) {
    FinishEntryIntent(file, notes);
    return;
  }
  if (cut == EntryCut::kNotKnown) {
    // The file is another one now, and whether it held the new text in between is not known (a failure removes the file beside it too). The old base would take the new value again over
    // one the person had put back, and no base would bring back one they had removed.
    for (const auto& [key, version] : found->second.entries) {
      const auto entry = here.find(key);
      const std::string now = entry == here.end() ? std::string(kEntryDeleted) : entry->second;
      notes->entries[key] = EntryNote{now == version ? version : std::string(kEntryUnsure)};
      if (now == version) NoteArrival(key, version, notes);
    }
  }
  notes->intents.erase(found);
}

}  // namespace crescent::sync
