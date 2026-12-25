// Copyright 2026 Crescent Authors. MIT License.
// Entry sync in the replica (see entry_rows.h).
#include "native/core/sync/entry_rows.h"

#include <algorithm>
#include <iterator>
#include <mutex>
#include <set>
#include <utility>

#include "native/core/sync/entry_adapter.h"
#include "native/core/sync/entry_tables.h"
#include "native/core/sync/theme_sync.h"

namespace crescent::sync {

namespace {

constexpr int64_t kKeptVersion = 2;  // 1 could say of a row after a snapshot that every version before it was seen. Any other than this one is not read: what it knew is lost
constexpr char kSettings[] = "settings";
constexpr char kUnknownAttempt[] = "?";
constexpr char kLive[] = "live", kDeleted[] = "deleted", kUnsupported[] = "unsupported", kNone[] = "none";

std::string Str(const Json& object, const char* key) {
  const Json* value = object.is_object() ? object.Get(key) : nullptr;
  return value && value->is_string() ? value->as_string() : std::string();
}
bool IsEntryRowKey(const std::string& key) { return key.rfind(kEntryPrefix, 0) == 0; }

Json Refuse(const std::string& code) {
  Json r = Json::MakeObject();
  r.Set("ok", false);
  r.Set("error", code);
  return r;
}

const std::map<std::string, CollectionRecord>& SettingsOf(const State& state) {
  static const std::map<std::string, CollectionRecord>* const kEmpty = new std::map<std::string, CollectionRecord>();
  const auto found = state.collections.find(kSettings);
  return found == state.collections.end() ? *kEmpty : found->second;
}

// The `cfg.` rows a command's ops name, whatever else is wrong with them.
std::set<std::string> EntryKeysOf(const Json& ops) {
  std::set<std::string> keys;
  if (!ops.is_array()) return keys;
  for (const Json& op : ops.items()) {
    const std::string name = Str(op, "op");
    if (name.rfind("collection.", 0) != 0 || Str(op, "collection") != kSettings) continue;
    const std::string key = Str(op, "key");
    if (IsEntryRowKey(key)) keys.insert(key);
  }
  return keys;
}
std::set<std::string> EntryKeysOfCommand(const Json& command) {
  const Json* ops = command.is_object() ? command.Get("ops") : nullptr;
  return ops ? EntryKeysOf(*ops) : std::set<std::string>();
}

void Drop(std::vector<std::string>* versions, const std::string& version) { versions->erase(std::remove(versions->begin(), versions->end(), version), versions->end()); }

Json Texts(const std::vector<std::string>& texts) {
  Json list = Json::MakeArray();
  for (const std::string& text : texts) list.Push(text);
  return list;
}
bool ReadTexts(const Json& list, std::vector<std::string>* out) {
  if (!list.is_array()) return false;
  for (const Json& one : list.items()) {
    if (!one.is_string() || one.as_string().empty()) return false;
    out->push_back(one.as_string());
  }
  return true;
}
bool ReadCount(const Json& object, const char* key, int64_t* out) {
  const Json* value = object.Get(key);
  if (!value || !value->is_int() || value->as_int() < 0) return false;
  *out = value->as_int();
  return true;
}

const char* KindName(EntryRecord::Kind kind) {
  switch (kind) {
    case EntryRecord::Kind::kNone:
      return kNone;
    case EntryRecord::Kind::kLive:
      return kLive;
    case EntryRecord::Kind::kDeleted:
      return kDeleted;
    case EntryRecord::Kind::kUnsupported:
      return kUnsupported;
  }
  return kUnsupported;
}

Json RecordJson(const EntryRecord& record) {
  Json one = Json::MakeObject();
  one.Set("kind", KindName(record.kind));
  one.Set("version", record.version);
  one.Set("value", record.value);
  one.Set("bytes", record.bytes);
  one.Set("seq", record.seq);
  if (record.refused) one.Set("refused", true);
  if (record.waiting) one.Set("waiting", *record.waiting);
  if (record.unseen) {
    one.Set("unseen", Texts({record.unseen->begin(), record.unseen->end()}));
  } else {
    one.Set("seen", Texts({record.seen.begin(), record.seen.end()}));
  }
  return one;
}

bool ReadRecordJson(const Json& json, EntryRecord* out) {
  if (!json.is_object()) return false;
  const std::string kind = Str(json, "kind");
  const Json* waiting = json.Get("waiting");
  if (kind == kLive) {
    out->kind = EntryRecord::Kind::kLive;
  } else if (kind == kDeleted) {
    out->kind = EntryRecord::Kind::kDeleted;
  } else if (kind == kNone) {
    out->kind = EntryRecord::Kind::kNone;
  } else if (kind == kUnsupported) {
    out->kind = EntryRecord::Kind::kUnsupported;
  } else {
    return false;
  }
  out->version = Str(json, "version");
  out->value = Str(json, "value");
  if ((out->kind == EntryRecord::Kind::kLive) != !out->value.empty() || (out->kind == EntryRecord::Kind::kLive && out->version.empty()) ||
      (out->kind == EntryRecord::Kind::kDeleted) != (out->version == kEntryDeleted)) {
    return false;
  }
  if (!ReadCount(json, "bytes", &out->bytes) || !ReadCount(json, "seq", &out->seq) || !waiting || !waiting->is_string()) return false;
  out->waiting = waiting->as_string();
  if (const Json* refused = json.Get("refused")) {
    if (out->kind != EntryRecord::Kind::kUnsupported || !refused->is_bool()) return false;
    out->refused = refused->as_bool();
  }
  const Json* unseen = json.Get("unseen");
  const Json* seen = json.Get("seen");
  std::vector<std::string> versions;
  if ((unseen == nullptr) == (seen == nullptr) || !ReadTexts(unseen ? *unseen : *seen, &versions)) return false;
  if (unseen) {
    out->unseen.emplace(versions.begin(), versions.end());
  } else {
    out->seen.insert(versions.begin(), versions.end());
  }
  return true;
}

// Every op puts or deletes a `cfg.` row, and there is one.
bool OnlyEntryRows(const Json& command) {
  const Json* ops = command.is_object() ? command.Get("ops") : nullptr;
  if (!ops || !ops->is_array() || ops->items().empty()) return false;
  return std::all_of(ops->items().begin(), ops->items().end(), [](const Json& op) {
    const std::string name = Str(op, "op");
    return (name == "collection.put" || name == "collection.delete") && Str(op, "collection") == kSettings && IsEntryRowKey(Str(op, "key"));
  });
}

// The row as this computer can use it. For a setting and a command the reader of their file has its say too: a live row that it refuses is not written over, and a value that it refuses is not sent.
// What a widget and a mode may hold is ReadEntryRow's to say (EntryMayTravel).
EntryRecord ReadUsableRow(const Crypto& crypto, const std::string& key, const Json& value, std::string_view scope) {
  static const EntryAdapter* const kSettingsReader = MakeSettingsAdapter().release();
  static const EntryAdapter* const kCommandsReader = MakeCommandsAdapter(config::SiteNormalizer(), {}).release();
  EntryRecord record = ReadEntryRow(crypto, key, value, scope);
  const std::optional<EntryKey> parsed = ParseEntryKey(key);
  const EntryAdapter* const reader = parsed && parsed->kind == EntryKind::kCommand ? kCommandsReader : kSettingsReader;
  if (!parsed || !reader->Owns(*parsed)) return record;
  std::map<std::string, EntryRecord> one;
  one[key] = std::move(record);
  RefuseUnusableRecords(*reader, &one);
  return std::move(one[key]);
}

// The command as the core makes it of what `entryCommand` gives it.
Json Whole(Json command, const std::string& id) {
  command.Set("v", 2);
  command.Set("id", id);
  command.Set("cause", id);
  return command;
}

EntryVaultSize SizeOf(const State& state) {
  EntryVaultSize size;
  for (const auto& [key, row] : SettingsOf(state)) {
    if (IsEntryRowKey(key)) size.entry_bytes += row.size;
  }
  size.state_bytes = state.bytes;
  return size;
}

// The commands whose callers gave them up (HoldTo), by id, for as long as this process runs. When the taking back could not be saved, the command as it was made is in the queue again, and the
// next look has to take it back too, whoever has the store open then: the Hub's computer or a joined one, or a replica that was opened anew. (An id is random, and there are few of them.)
struct GivenUpHere {
  std::mutex lock;
  std::set<std::string> ids;
};
GivenUpHere& GivenUp() {
  static GivenUpHere* const kAll = new GivenUpHere();
  return *kAll;
}
bool WasGivenUp(const std::string& id) {
  const std::lock_guard<std::mutex> guard(GivenUp().lock);
  return GivenUp().ids.count(id) != 0;
}

bool Queued(const DeviceCore& core, const std::string& id) {
  const Replica* replica = core.replica();
  return replica && std::any_of(replica->pending().begin(), replica->pending().end(), [&id](const Replica::Pending& one) { return Str(one.command, "id") == id; });
}

}  // namespace

// ---- Beside the state ----

EntryRows::EntryRows() = default;
EntryRows::~EntryRows() = default;

void EntryRows::Load(const State& confirmed, int64_t cursor, const std::optional<std::string>& kept) {
  rows_.clear();
  attempts_.clear();
  taken_back_.clear();
  why_.clear();
  before_.clear();
  loaded_at_ = cursor;
  dirty_ = !kept || !Read(*kept, cursor);
  if (dirty_) return Rebuilt(confirmed, cursor);
  // A row that is not in what was kept, although the state has it, was one too many. Nothing is known of it.
  for (const auto& [key, row] : SettingsOf(confirmed)) {
    if (!IsEntryRowKey(key) || rows_.count(key) || !Room(key)) continue;
    rows_[key].seq = cursor;
    dirty_ = true;
  }
}

void EntryRows::Rebuilt(const State& confirmed, int64_t cursor) {
  rows_.clear();
  before_.clear();
  loaded_at_ = cursor;
  known_from_ = cursor;
  dirty_ = true;
  for (const auto& [key, row] : SettingsOf(confirmed)) {
    if (IsEntryRowKey(key) && Room(key)) rows_[key].seq = cursor;
  }
}

void EntryRows::Applying(const Crypto& crypto, const State& confirmed, const Json& command) {
  before_.clear();
  const std::map<std::string, CollectionRecord>& settings = SettingsOf(confirmed);
  for (const std::string& key : EntryKeysOfCommand(command)) {
    const auto row = settings.find(key);
    std::optional<std::string>& before = before_[key];
    if (row != settings.end()) before = ReadEntryRow(crypto, key, row->second.value, row->second.scope).version;
  }
}

void EntryRows::Applied(const Crypto& crypto, const State& confirmed, const ApplyContext& context) {
  const std::map<std::string, CollectionRecord>& settings = SettingsOf(confirmed);
  for (const auto& [key, before] : before_) {
    const auto now = settings.find(key);
    if (now == settings.end()) {
      if (!before) continue;  // there is none, and there was none: the op was dropped
      // No Crescent deletes a row. If one goes all the same and comes back, nothing is known of what it was.
      if (const auto kept = rows_.find(key); kept != rows_.end()) {
        kept->second = Row();
        kept->second.seq = context.seq;
      } else {
        known_from_ = context.seq;  // (one too many to be kept)
      }
      dirty_ = true;
      continue;
    }
    if (now->second.seq != context.seq) continue;  // dropped: the state was full, or the op is not one
    auto kept = rows_.find(key);
    if (kept == rows_.end()) {
      if (!Room(key)) continue;
      kept = rows_.emplace(key, Row()).first;
      // It is the first write of the row only when every write since the vault began was read here. Else a row of before may have been deleted outright, unseen.
      kept->second.whole = !before && known_from_ == 0;
    } else if (before) {
      Row& row = kept->second;
      const bool saw = (!row.writer.empty() && row.writer == context.device) || context.base_seq >= row.seq;
      if (!saw) {
        // Its writer may have seen none of what came before, also where one had seen the other: B read X and wrote Y, and C wrote Z without either. X is no more seen by Z than Y is.
        row.whole = false;
        row.versions.clear();
      } else if (!row.whole && !before->empty()) {
        Drop(&row.versions, *before);
        row.versions.push_back(*before);
      }
    }
    Row& row = kept->second;
    Drop(&row.versions, ReadEntryRow(crypto, key, now->second.value, now->second.scope).version);
    if (row.versions.size() > kMaxEntryVersionsKept) row.versions.erase(row.versions.begin());
    row.seq = context.seq;
    row.writer = context.device;
    Drop(&taken_back_, key);
    dirty_ = true;
  }
  before_.clear();
}

std::optional<std::string> EntryRows::ToSave(const Replica& replica) {
  for (auto it = attempts_.begin(); it != attempts_.end();) {
    const std::string& id = it->first;
    const bool waits = std::any_of(replica.pending().begin(), replica.pending().end(), [&id](const Replica::Pending& one) { return Str(one.command, "id") == id; });
    if (!waits) dirty_ = true;
    it = waits ? std::next(it) : attempts_.erase(it);
  }
  // The rows of commands that wait come on top of the bound. When those are gone, so is one row for each.
  for (auto it = rows_.end(); rows_.size() > kMaxEntryRowsKept + attempts_.size() && it != rows_.begin();) {
    --it;
    if (Watched(it->first)) continue;
    if (!SettingsOf(replica.confirmed()).count(it->first)) known_from_ = std::max(known_from_, it->second.seq);  // that it was there is known to nobody then
    it = rows_.erase(it);
    dirty_ = true;
  }
  if (!dirty_) return std::nullopt;
  return Write();
}
void EntryRows::Saved() { dirty_ = false; }

bool EntryRows::Watched(const std::string& key) const {
  return std::any_of(attempts_.begin(), attempts_.end(), [&key](const auto& one) { return one.second.key == key; });
}
bool EntryRows::Room(const std::string& key) const { return rows_.size() < kMaxEntryRowsKept || Watched(key); }

bool EntryRows::Asks(const Json& command) const { return OnlyEntryRows(command); }

std::optional<Json> EntryRows::Instead(const Crypto& crypto, const Replica& replica, const Replica::Pending& waits) {
  // One that names other things too was made by nobody. The guard keeps it, as it keeps every command it does not know, and what else it holds is not thrown away here.
  if (!OnlyEntryRows(waits.command)) return std::nullopt;
  const std::string id = Str(waits.command, "id");
  std::string why = RefusalOf(crypto, replica, waits);
  if (why.empty() && held_wanted_ && id == held_id_ && !WasGivenUp(id) && !held_wanted_()) {
    const std::lock_guard<std::mutex> guard(GivenUp().lock);
    GivenUp().ids.insert(id);
  }
  if (why.empty() && WasGivenUp(id)) why = kEntryNotWanted;
  if (why.empty()) return std::nullopt;
  why_[id] = why;
  for (const std::string& key : EntryKeysOfCommand(waits.command)) {  // also of a kind that only a later build knows, which may run here again
    Drop(&taken_back_, key);
    taken_back_.push_back(key);
  }
  if (taken_back_.size() > kMaxEntryKeysTakenBack) taken_back_.erase(taken_back_.begin(), taken_back_.end() - static_cast<std::ptrdiff_t>(kMaxEntryKeysTakenBack));
  dirty_ = true;
  return EntryTakenBack(crypto, id);
}

bool EntryRows::Made(const Json& command) const {
  const Json* ops = command.is_object() ? command.Get("ops") : nullptr;
  const std::string id = Str(command, "id");
  if (!ops || !attempts_.count(id) || !EntryOpsAllowed(*ops)) return false;
  const Json& op = ops->items().front();
  return CanonicalJson(command) == CanonicalJson(Whole(EntryCommand(Str(op, "key"), *op.Get("value")), id));
}

// The number of the last write of the row, or of the state it was loaded with; also of a row that vanished. Of a key that nothing is known of and that has no row: the number of the state
// before which nothing is known. The key can have been written and deleted outright until then.
int64_t EntryRows::LastWrite(const std::string& key, const CollectionRecord* row) const {
  const auto kept = rows_.find(key);
  if (kept != rows_.end()) return kept->second.seq;
  return row ? std::max(row->seq, loaded_at_) : known_from_;
}

// The conditions of EntryOrderRefusal once more, for a command that was made. It was made on the state at `base_seq` and only if they were met there, so a row that was not written since
// is the one it was made over, by its version and by its number.
std::string EntryRows::RefusalOf(const Crypto& crypto, const Replica& replica, const Replica::Pending& waits) const {
  if (!Made(waits.command)) return "UNSAFE_OP";
  const Json& op = waits.command.Get("ops")->items().front();
  const std::string key = Str(op, "key");
  const State& state = replica.confirmed();
  const auto row = SettingsOf(state).find(key);
  const CollectionRecord* now = row == SettingsOf(state).end() ? nullptr : &row->second;
  if (ReadUsableRow(crypto, key, *op.Get("value"), Str(op, "scope")).kind == EntryRecord::Kind::kUnsupported) return "UNSAFE_OP";
  if (LastWrite(key, now) > waits.base_seq) return "STALE_RECORD";
  if (now && ReadUsableRow(crypto, key, now->value, now->scope).kind == EntryRecord::Kind::kUnsupported) return "STALE_RECORD";
  return EntryFits(SizeOf(state), now ? now->size : 0, key, *op.Get("value")) ? std::string() : std::string("VAULT_FULL");
}

void EntryRows::HoldTo(const std::string& id, std::function<bool()> still_wanted) {
  held_id_ = id;
  held_wanted_ = std::move(still_wanted);
}
void EntryRows::Release() { HoldTo(std::string(), nullptr); }
void EntryRows::ForgetGivenUpForTesting() {
  const std::lock_guard<std::mutex> guard(GivenUp().lock);
  GivenUp().ids.clear();
}

std::string EntryRows::WhyTakenBack(const std::string& id) const {
  const auto found = why_.find(id);
  return found == why_.end() ? std::string() : found->second;
}

std::string EntryRows::Write() const {
  Json rows = Json::MakeObject();
  for (const auto& [key, row] : rows_) {
    Json one = Json::MakeObject();
    one.Set("s", row.seq);
    if (!row.writer.empty()) one.Set("d", row.writer);
    if (row.whole) one.Set("w", true);
    if (!row.versions.empty()) one.Set("x", Texts(row.versions));
    rows.Set(key, std::move(one));
  }
  Json attempts = Json::MakeObject();
  for (const auto& [id, attempt] : attempts_) {
    Json one = Json::MakeObject();
    one.Set("a", attempt.name);
    one.Set("k", attempt.key);
    attempts.Set(id, std::move(one));
  }
  Json kept = Json::MakeObject();
  kept.Set("v", kKeptVersion);
  kept.Set("rows", std::move(rows));
  kept.Set("from", known_from_);
  kept.Set("attempts", std::move(attempts));
  kept.Set("back", Texts(taken_back_));
  return CanonicalJson(kept);
}

bool EntryRows::Read(const std::string& text, int64_t cursor) {
  std::map<std::string, Row> read;
  std::map<std::string, Attempt> names;
  std::vector<std::string> back;
  int64_t from = 0;
  try {
    const Json json = ParseJson(text);
    const Json* version = json.is_object() ? json.Get("v") : nullptr;
    const Json* rows = json.is_object() ? json.Get("rows") : nullptr;
    const Json* attempts = json.is_object() ? json.Get("attempts") : nullptr;
    const Json* taken = json.is_object() ? json.Get("back") : nullptr;
    if (!version || !version->is_int() || version->as_int() != kKeptVersion || !rows || !rows->is_object() || !attempts || !attempts->is_object() || !taken || !ReadTexts(*taken, &back)) return false;
    if (!ReadCount(json, "from", &from) || from > cursor) return false;
    if (rows->members().size() > kMaxEntryRowsKept + attempts->members().size() || back.size() > kMaxEntryKeysTakenBack) return false;
    for (const auto& [key, one] : rows->members()) {
      Row row;
      if (!one.is_object() || !ReadCount(one, "s", &row.seq) || row.seq > cursor) return false;
      row.writer = Str(one, "d");
      const Json* whole = one.Get("w");
      row.whole = whole && whole->is_bool() && whole->as_bool();
      if (const Json* versions = one.Get("x"); versions && !ReadTexts(*versions, &row.versions)) return false;
      if (row.versions.size() > (row.whole ? 0 : kMaxEntryVersionsKept)) return false;
      read[key] = std::move(row);
    }
    for (const auto& [id, attempt] : attempts->members()) {
      const std::string name = Str(attempt, "a"), key = Str(attempt, "k");
      if (!IsEntryAttempt(name) || !IsEntryRowKey(key)) return false;
      names[id] = {name, key};
    }
  } catch (const ProtocolError&) {
    return false;
  }
  rows_ = std::move(read);
  attempts_ = std::move(names);
  taken_back_ = std::move(back);
  known_from_ = from;
  return true;
}

void EntryRows::Tell(const std::string& key, const CollectionRecord& row, EntryRecord* record) const {
  record->unseen.reset();
  record->seen.clear();
  const auto kept = rows_.find(key);
  record->seq = LastWrite(key, &row);
  if (kept == rows_.end()) return;
  if (kept->second.whole) {
    record->unseen.emplace();
  } else {
    record->seen.insert(kept->second.versions.begin(), kept->second.versions.end());
  }
}

void EntryRows::Name(const std::string& id, const std::string& attempt, const std::string& key, const CollectionRecord* row) {
  // The number the command is made over is kept, also of a row that was one too many: at the next start it would be the one of a later state.
  if (row && !rows_.count(key)) {
    const int64_t seq = LastWrite(key, row);
    rows_[key].seq = seq;
  }
  attempts_[id] = {attempt, key};
  Drop(&taken_back_, key);
  dirty_ = true;
}
void EntryRows::Forget(const std::string& id) { attempts_.erase(id); }
std::string EntryRows::AttemptOf(const std::string& id) const {
  const auto found = attempts_.find(id);
  return found == attempts_.end() ? std::string(kUnknownAttempt) : found->second.name;
}

// ---- entryRecords ----

Json EntryRecordsAnswer(const Crypto& crypto, const std::string& vault, const Replica& replica, const EntryRows& rows) {
  const State& state = replica.confirmed();
  std::map<std::string, EntryRecord> records;
  std::set<std::string> other;
  for (const auto& [key, row] : SettingsOf(state)) {
    if (!IsEntryRowKey(key)) continue;
    if (!ParseEntryKey(key)) {
      other.insert(key);
      continue;
    }
    EntryRecord record = ReadEntryRow(crypto, key, row.value, row.scope);
    rows.Tell(key, row, &record);
    record.waiting.emplace();
    records[key] = std::move(record);
  }
  for (const Replica::Pending& waits : replica.pending()) {
    for (const std::string& key : EntryKeysOfCommand(waits.command)) {
      if (!ParseEntryKey(key)) {
        other.insert(key);
        continue;
      }
      EntryRecord& record = records[key];
      if (record.kind == EntryRecord::Kind::kNone) record.unseen.emplace();  // no row: nothing was replaced
      record.waiting = rows.AttemptOf(Str(waits.command, "id"));             // of two, the later: the notes wait for that one
    }
  }
  const EntryVaultSize size = SizeOf(state);
  Json list = Json::MakeObject();
  for (const auto& [key, record] : records) list.Set(key, RecordJson(record));
  Json r = Json::MakeObject();
  r.Set("ok", true);
  r.Set("vault", vault);
  r.Set("entryBytes", size.entry_bytes);
  r.Set("stateBytes", size.state_bytes);
  r.Set("stateBudget", size.state_budget);
  r.Set("rows", std::move(list));
  r.Set("other", Texts({other.begin(), other.end()}));
  r.Set("takenBack", Texts(rows.taken_back()));
  return r;
}

bool ReadEntryRecords(const std::string& answer, const EntryNoteMap& notes, EntryVault* out) {
  *out = EntryVault();
  try {
    const Json json = ParseJson(answer);
    const Json* ok = json.is_object() ? json.Get("ok") : nullptr;
    const Json* rows = json.is_object() ? json.Get("rows") : nullptr;
    const Json* other = json.is_object() ? json.Get("other") : nullptr;
    const Json* back = json.is_object() ? json.Get("takenBack") : nullptr;
    std::vector<std::string> taken_back;
    if (!ok || !ok->is_bool() || !ok->as_bool() || !rows || !rows->is_object() || !other) return false;
    EntryVault read;
    read.vault = Str(json, "vault");
    if (read.vault.empty() || !ReadTexts(*other, &read.row_keys) || !back || !ReadTexts(*back, &taken_back) || !ReadCount(json, "entryBytes", &read.size.entry_bytes) || !ReadCount(json, "stateBytes", &read.size.state_bytes) ||
        !ReadCount(json, "stateBudget", &read.size.state_budget)) {
      return false;
    }
    for (const auto& [key, one] : rows->members()) {
      if (!ParseEntryKey(key) || !ReadRecordJson(one, &read.records[key])) return false;
      read.row_keys.push_back(key);
    }
    for (const auto& [key, note] : notes) {
      const auto [record, added] = read.records.try_emplace(key);
      if (!added) continue;
      record->second.waiting.emplace();
      record->second.unseen.emplace();
    }
    for (const std::string& key : taken_back) {
      if (const auto record = read.records.find(key); record != read.records.end()) record->second.taken_back = true;
    }
    *out = std::move(read);
    return true;
  } catch (...) {
    return false;
  }
}

// ---- entryCommand ----

bool IsEntryAttempt(std::string_view attempt) {
  if (attempt.size() < 34 || attempt.size() > 32 + 1 + 19 || attempt[32] != '.') return false;
  return attempt.substr(0, 32).find_first_not_of("0123456789abcdef") == std::string_view::npos && attempt.substr(33).find_first_not_of("0123456789") == std::string_view::npos;
}

bool EntryCommandArguments(const EntryStep& step, const std::string& vault, const std::string& attempt, std::string* out) {
  out->clear();
  try {
    std::optional<Json> row;
    if (step.action == EntryStep::Action::kSend) row = EntryRow(step.value);
    if (step.action == EntryStep::Action::kSendDeletion) row = EntryDeletionRow(step.record);
    if (!row) return false;
    Json args = Json::MakeObject();
    args.Set("vault", vault);
    args.Set("attempt", attempt);
    args.Set("command", EntryCommand(step.key, std::move(*row)));
    args.Set("over", step.record);
    args.Set("overSeq", step.record_seq);
    EntryOrder order;
    if (!ReadEntryOrder(args, &order).empty()) return false;
    *out = CanonicalJson(args);
    return true;
  } catch (...) {
    out->clear();
    return false;
  }
}

std::string ReadEntryOrder(const Json& args, EntryOrder* out) {
  *out = EntryOrder();
  const Json* command = args.is_object() ? args.Get("command") : nullptr;
  const Json* over = args.is_object() ? args.Get("over") : nullptr;
  EntryOrder order;
  order.vault = Str(args, "vault");
  order.attempt = Str(args, "attempt");
  if (!command || !over || !over->is_string() || args.members().size() != 5 || order.vault.empty() || !IsEntryAttempt(order.attempt) || !ReadCount(args, "overSeq", &order.over_seq)) {
    return "BAD_ARGS";
  }
  order.over = over->as_string();
  const Json* ops = command->is_object() ? command->Get("ops") : nullptr;
  if (!ops || !EntryOpsAllowed(*ops)) return "UNSAFE_OP";
  const Json& op = ops->items().front();
  order.key = Str(op, "key");
  order.row = *op.Get("value");
  order.command = EntryCommand(order.key, order.row);
  // No id, no actor and no time of the caller's: the id is made here, and everything else is always the same.
  if (CanonicalJson(order.command) != CanonicalJson(*command)) return "UNSAFE_OP";
  *out = std::move(order);
  return std::string();
}

std::string EntryOrderRefusal(const Crypto& crypto, const EntryOrder& order, const Replica& replica, const EntryRows& rows) {
  if (ReadUsableRow(crypto, order.key, order.row, "all").kind == EntryRecord::Kind::kUnsupported) return "UNSAFE_OP";
  if (!replica.pending().empty()) return "QUEUE_BUSY";
  const State& state = replica.confirmed();
  const std::map<std::string, CollectionRecord>& settings = SettingsOf(state);
  const auto row = settings.find(order.key);
  int64_t bytes_now = 0;
  EntryRecord now;
  if (row != settings.end()) {
    now = ReadUsableRow(crypto, order.key, row->second.value, row->second.scope);
    rows.Tell(order.key, row->second, &now);
    bytes_now = row->second.size;
    // The same version written once more is another row: what the person said was not about that one.
    if (now.kind == EntryRecord::Kind::kUnsupported || now.version != order.over || now.seq == 0 || now.seq != order.over_seq) return "STALE_RECORD";
  } else if (!order.over.empty()) {
    return "STALE_RECORD";
  }
  // A deletion names the version it deletes, and that is the row's.
  if (order.row.Has("deleted") && Str(order.row, "hash") != now.version) return "STALE_RECORD";
  return EntryFits(SizeOf(state), bytes_now, order.key, order.row) ? std::string() : std::string("VAULT_FULL");
}

Json EntryTakenBack(const Crypto& crypto, const std::string& id) {
  static_assert(kMaxThemeParts == 9, "the part one past the last is the only one that no theme has and that every guard still lets out");
  Json op = Json::MakeObject();
  op.Set("op", "collection.delete");
  op.Set("collection", kSettings);
  op.Set("key", kThemeKeyPrefix + Hex(crypto.Sha256(ToBytes("crescent/entry-taken-back/" + id))).substr(0, 32) + ":" + std::to_string(kMaxThemeParts));
  Json actor = Json::MakeObject();
  actor.Set("type", "user");
  actor.Set("name", kEntryActorName);
  Json ops = Json::MakeArray();
  ops.Push(std::move(op));
  Json command = Json::MakeObject();
  command.Set("actor", std::move(actor));
  command.Set("ops", std::move(ops));
  return Whole(std::move(command), id);
}
bool IsEntryTakenBack(const Crypto& crypto, const Json& command) { return CanonicalJson(command) == CanonicalJson(EntryTakenBack(crypto, Str(command, "id"))); }

Json MakeEntryCommand(const EntryOrder& order, DeviceCore* core, EntryRows* rows) {
  if (!core->replica()) return Refuse("NOT_READY");
  const std::string refused = EntryOrderRefusal(core->crypto(), order, *core->replica(), *rows);
  if (!refused.empty()) return Refuse(refused);
  const std::string id = core->NewId();
  Json command = order.command;
  command.Set("id", id);
  const std::map<std::string, CollectionRecord>& settings = SettingsOf(core->replica()->confirmed());
  const auto row = settings.find(order.key);
  rows->Name(id, order.attempt, order.key, row == settings.end() ? nullptr : &row->second);
  Json made;
  try {
    made = core->Command(command);
  } catch (const ProtocolError&) {
    // The store failed, and was read again. It can have taken the command all the same.
    if (!Queued(*core, id)) {
      rows->Forget(id);
      throw;
    }
    made = Json::MakeObject();
    made.Set("ok", true);
    made.Set("commandId", id);
  }
  const Json* ok = made.Get("ok");
  if (!ok || !ok->is_bool() || !ok->as_bool()) rows->Forget(id);
  return made;
}

bool TouchesEntryRows(const Json& ops) { return !EntryKeysOf(ops).empty(); }

EntryCommandResult ReadEntryCommandAnswer(const std::string& answer) {
  // Every one of these is given before the command is made. Any other error may have come after it.
  static const std::set<std::string>* const kNotMade =
      new std::set<std::string>{"BAD_ARGS", "WRONG_VAULT", "UNSAFE_OP", "NOT_READY", "NOT_LINKED", "NOT_CONNECTED", "DEVICE_REVOKED", "QUEUE_BUSY", "STALE_RECORD", "VAULT_FULL", "MOVING", "MOVE_IN_PROGRESS", "HUB_MOVED", kEntryNotWanted};
  EntryCommandResult result;
  try {
    const Json json = ParseJson(answer);
    const Json* ok = json.is_object() ? json.Get("ok") : nullptr;
    if (!ok || !ok->is_bool()) return result;
    if (ok->as_bool()) {
      result.made = true;
      result.confirmed = Str(json, "state") == "confirmed";
      return result;
    }
    result.error = Str(json, "error");
    if (kNotMade->count(result.error)) result.made = false;
  } catch (...) {
    return EntryCommandResult();
  }
  return result;
}

}  // namespace crescent::sync
