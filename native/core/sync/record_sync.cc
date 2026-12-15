// Copyright 2026 Crescent Authors. MIT License.
// The shared record-and-plan code (see record_sync.h, docs/plans/v0.2/sync-phase-1.md section 6). Lifted from theme_sync.cc: everything that does not know what a theme is.
#include "native/core/sync/record_sync.h"

#include <algorithm>
#include <utility>

#include "native/core/sync/bytes.h"

namespace crescent::sync {

namespace {

// More than any node op adds to the synced state beyond its own text: the split layouts it may leave to be normalized (SPEC 6.8: 256 ops, 512 KiB of slack).
constexpr int64_t kNodeOpBytes = 2048;

std::string Str(const Json& object, const char* key) {
  const Json* value = object.Get(key);
  return value && value->is_string() ? value->as_string() : std::string();
}

bool HexHash(const std::string& text) {
  return text.size() == 64 && std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

bool Base64Piece(const RecordKind& kind, const std::string& text) {
  return !text.empty() && text.size() <= kind.part_chars && std::all_of(text.begin(), text.end(), [](char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '/' || c == '=';
  });
}

// A head's value, exactly: {v, hash, bytes, parts} or {v, deleted:true, hash}.
struct Head {
  Record::Kind kind = Record::Kind::kBroken;
  std::string hash;
  size_t bytes = 0, parts = 0;
};

Head ReadHead(const RecordKind& kind, const Json& value) {
  Head head;
  const Json* version = value.is_object() ? value.Get("v") : nullptr;
  if (!version || !version->is_int()) return head;
  if (version->as_int() != kind.version) {
    head.kind = Record::Kind::kUnknownVersion;
    return head;
  }
  head.hash = Str(value, "hash");
  if (!HexHash(head.hash)) return head;
  if (const Json* deleted = value.Get("deleted")) {
    if (value.members().size() == 3 && deleted->is_bool() && deleted->as_bool()) head.kind = Record::Kind::kDeleted;
    return head;
  }
  const Json* bytes = value.Get("bytes");
  const Json* parts = value.Get("parts");
  if (value.members().size() != 4 || !bytes || !bytes->is_int() || !parts || !parts->is_int()) return head;
  if (bytes->as_int() < 1 || bytes->as_int() > static_cast<int64_t>(kind.max_payload_bytes)) return head;
  if (parts->as_int() < 1 || parts->as_int() > static_cast<int64_t>(kind.max_parts)) return head;
  head.bytes = static_cast<size_t>(bytes->as_int());
  head.parts = static_cast<size_t>(parts->as_int());
  head.kind = Record::Kind::kLive;
  return head;
}

// A record's size in the synced state, as the reducer counts it (SPEC 6.8).
int64_t RowBytes(const std::string& key, const Json& value, size_t scope) { return static_cast<int64_t>(key.size() + scope + CanonicalJson(value).size() + 32); }

std::string HeadKey(const RecordKind& kind, const std::string& id) { return std::string(kind.prefix) + id; }
std::string PartKey(const RecordKind& kind, const std::string& id, size_t part) { return HeadKey(kind, id) + ":" + std::to_string(part); }

Json PutOp(const RecordKind& kind, const std::string& key, Json value) {
  Json op = Json::MakeObject();
  op.Set("op", "collection.put");
  op.Set("collection", kind.collection);
  op.Set("key", key);
  op.Set("value", std::move(value));
  op.Set("scope", "all");
  return op;
}

Json DeleteOp(const RecordKind& kind, const std::string& key) {
  Json op = Json::MakeObject();
  op.Set("op", "collection.delete");
  op.Set("collection", kind.collection);
  op.Set("key", key);
  return op;
}

Json Command(const RecordKind& kind, Json ops) {
  Json actor = Json::MakeObject();
  actor.Set("type", "user");
  actor.Set("name", kind.actor);
  Json command = Json::MakeObject();
  command.Set("actor", std::move(actor));
  command.Set("ops", std::move(ops));
  return command;
}

std::string CommandArgs(Json command) {
  Json args = Json::MakeObject();
  args.Set("command", std::move(command));
  return CanonicalJson(args);
}

// The record as a send remembers it (RecordBaseEntry::sent_over).
std::string SentOver(const Record& record) { return record.kind == Record::Kind::kDeleted ? "deleted:" + record.hash : record.hash; }

// The record is as it was when the last send went over it: the same head, and not written again since, as far as its journal seq tells.
bool AsSentOver(const RecordBaseEntry& base, const Record& record) {
  return !base.sent.empty() && SentOver(record) == base.sent_over && (record.seq == 0 || record.seq == base.sent_seq);
}

// The last send put its head in and not all of its parts.
bool HalfWritten(const RecordBaseEntry& base, const Record& record) {
  return !base.sent.empty() && record.kind == Record::Kind::kBroken && record.hash == base.sent;
}

// Removing the entry here deletes the record: it is the version in step, the one an edit that did not take was sent over, or what an unfinished send of this
// computer's left.
bool MayDelete(const RecordBaseEntry& base, const Record& record) {
  if (base.no_delete) return false;
  if (record.kind != Record::Kind::kLive) return HalfWritten(base, record);
  return base.hash == record.hash || AsSentOver(base, record);
}

// What a command could add to the synced state, at most: every put that makes its row bigger, and nothing given back for what shrinks or goes. A row there already is
// counted without a scope, so as not to count it too big.
int64_t CommandGrowth(const RecordKind& kind, const std::string& args, const Record& record) {
  const Json parsed = ParseJson(args);
  int64_t growth = 0;
  for (const Json& op : parsed.Get("command")->Get("ops")->items()) {
    if (Str(op, "op") != "collection.put") continue;
    const std::string key = Str(op, "key");
    const std::optional<RecordKey> parsed_key = ParseRecordKey(kind, key);
    const auto before = record.row_bytes.find(parsed_key ? parsed_key->part : -1);
    const int64_t added = RowBytes(key, *op.Get("value"), 3 /* "all" */) - (before == record.row_bytes.end() ? 0 : before->second);
    growth += std::max<int64_t>(added, 0);
  }
  return growth;
}

RecordStep StepFor(const RecordKind& kind, const Crypto& crypto, const RecordSyncInput& input, const std::string& id, const RecordEntry* folder, const Record& record,
                   const RecordBaseEntry* base) {
  RecordStep step;
  step.id = id;
  if (base) step.base = *base;  // unchanged unless a rule below says otherwise
  // An entry that could not be looked at is held whatever else the host said: it is there or not, nobody knows, so it is neither sent, taken, removed nor judged.
  const bool held = folder && (folder->held || folder->gone || folder->unlooked);
  if (folder && !held) step.expected = RecordHash(crypto, folder->payload);
  if (record.kind == Record::Kind::kUnknownVersion) {
    step.reason = "NEWER_RECORD";
    return step;
  }
  const bool live = record.kind == Record::Kind::kLive;
  const bool deleted = record.kind == Record::Kind::kDeleted;
  if (record.queued) {
    // The rows show a command the Hub has not confirmed: nothing is done, and nothing is taken to be in common, until it has.
    step.synced = live && folder && step.expected == record.hash;
    return step;
  }

  if (!folder) {
    // Removed here and unchanged elsewhere: the deletion travels. A newer record, or no base, is downloaded.
    if (base && input.place == RecordPlace::kReady && MayDelete(*base, record)) {
      step.action = RecordStep::Action::kTombstone;
      step.hash = record.hash;
      step.command = CommandArgs(RecordDeleteCommand(kind, id, record.hash, record.parts));
      step.base.reset();
      return step;
    }
    if (!live) {
      step.base.reset();
      if (record.kind == Record::Kind::kBroken) step.reason = "BAD_RECORD";
      return step;
    }
    step.action = RecordStep::Action::kDownload;
    step.synced = true;
    step.hash = record.hash;
    step.payload = record.payload;
    step.base = RecordBaseEntry{record.hash, false};
    return step;
  }

  // It is back, unless it was not looked at: then nothing is known about it, and what was asked about it (and every hold) stays as it was. Taking it for back would drop its
  // question, and when it turns out to be gone still, its removal would go out with no question.
  if (!folder->gone && !folder->unlooked && step.base) step.base->mass_held = false;
  if (held) {
    step.reason = "HELD";
    return step;
  }
  const std::string& hash = step.expected;
  const RecordBaseEntry* const before = base;
  auto send = [&] {
    std::string cannot = folder->problem;
    if (cannot.empty() && !folder->loads) cannot = "NOT_LOADING";
    if (!cannot.empty()) {
      step.reason = cannot;
      // Nothing is sent, so a last send the record still shows the fate of stays remembered: removing the entry then still deletes what it should.
      if (before && (AsSentOver(*before, record) || HalfWritten(*before, record))) {
        step.base = *before;
        step.base->mass_held = false;
      }
      return;
    }
    step.action = RecordStep::Action::kSend;
    step.synced = true;
    step.hash = hash;
    step.payload = folder->payload;
    step.command = CommandArgs(RecordPutCommand(kind, crypto, id, folder->payload, record.parts));
    step.base = RecordBaseEntry{hash, false, hash, SentOver(record), record.seq, input.state_bytes, !base || base->only_sent};
  };

  if (live && hash == record.hash) {
    step.synced = true;
    step.hash = hash;
    step.base = RecordBaseEntry{hash, false};
    return step;
  }
  if (base && !base->sent.empty() && base->sent == hash) {
    // A send that did not take leaves the record as it was, or half written. Neither side has changed since, so it is made again only when room has been made: the
    // state is smaller than it has been seen at since the send. The next time needs it smaller again.
    if (AsSentOver(*base, record) || HalfWritten(*base, record)) {
      if (input.state_bytes < base->sent_bytes) {
        send();  // the vault's limits below still say whether it fits
      } else {
        step.reason = "VAULT_FULL";
        step.base->sent_bytes = input.state_bytes;
      }
      return step;
    }
    // The version an edit was sent over is now deleted: the edit never got there, and an edit beats a deletion.
    if (deleted && base->sent_over == record.hash) {
      send();
      return step;
    }
  }
  RecordBaseEntry known;
  if (base) {  // one side has changed: the send is forgotten (a record written again, even as it was, is a change too)
    known = *step.base;
    known.sent.clear();
    known.sent_over.clear();
    known.sent_seq = known.sent_bytes = 0;
    known.only_sent = false;
    // An entry only ever sent from here has something in common with the vault once the records hold that very version, live or deleted. Anything else there now is not
    // this computer's: nothing is remembered about it.
    if (base->only_sent && !((live || deleted) && record.hash == base->hash)) {
      base = nullptr;
      step.base.reset();
    } else {
      base = &known;
      step.base = known;
    }
  }
  // A record this build cannot read may be a newer build's work: only an entry changed here goes over it.
  if (record.kind == Record::Kind::kBroken && base && hash == base->hash) {
    step.reason = "BAD_RECORD";
    return step;
  }

  if (live) {
    if (!base) {
      step.reason = "DIFFERENT_THEME";
    } else if (hash == base->hash) {
      step.action = RecordStep::Action::kTake;
      step.synced = true;
      step.hash = record.hash;
      step.payload = record.payload;
      step.base = RecordBaseEntry{record.hash, false};
    } else {
      send();
    }
    return step;
  }
  if (deleted) {
    if (!base && hash == record.hash) {
      step.reason = "DELETED_ELSEWHERE";
    } else if (base && hash == base->hash) {
      if (base->no_delete) {
        step.reason = "DELETED_ELSEWHERE";
      } else {
        step.action = RecordStep::Action::kRemove;
        step.base.reset();
      }
    } else {
      send();  // an edit beats a deletion
    }
    return step;
  }
  send();  // no record, or one that is ignored and that the entry may go over
  return step;
}

}  // namespace

std::optional<RecordKey> ParseRecordKey(const RecordKind& kind, std::string_view key) {
  const std::string_view prefix = kind.prefix;
  if (key.substr(0, prefix.size()) != prefix) return std::nullopt;
  std::string_view rest = key.substr(prefix.size());
  RecordKey out;
  if (rest.size() >= 2 && rest[rest.size() - 2] == ':' && rest.back() >= '0' && rest.back() <= '9') {
    out.part = rest.back() - '0';
    rest.remove_suffix(2);
  }
  if (!kind.id_ok(rest)) return std::nullopt;
  out.id = std::string(rest);
  return out;
}

std::string RecordHash(const Crypto& crypto, std::string_view payload) {
  if (payload.empty()) return std::string();
  return Hex(crypto.Sha256(ToBytes(std::string(payload))));
}

std::map<std::string, Record> RecordsFrom(const RecordKind& kind, const Crypto& crypto, const Json& records) {
  struct Rows {
    const Json* head = nullptr;
    std::map<int, const Json*> parts;
    std::map<int, int64_t> row_bytes;
  };
  std::map<std::string, Rows> rows;
  if (records.is_object()) {
    for (const Json::Member& member : records.members()) {
      const std::optional<RecordKey> key = ParseRecordKey(kind, member.first);
      if (!key) continue;
      rows[key->id].row_bytes[key->part] = RowBytes(member.first, member.second, 0);
      if (key->part < 0) {
        rows[key->id].head = &member.second;
      } else {
        rows[key->id].parts[key->part] = &member.second;
      }
    }
  }
  std::map<std::string, Record> out;
  for (const auto& [id, entry] : rows) {
    Record& record = out[id];
    record.row_bytes = entry.row_bytes;
    for (const auto& [part, value] : entry.parts) record.parts.insert(part);
    if (!entry.head) continue;
    const Head head = ReadHead(kind, *entry.head);
    record.kind = head.kind;
    if (HexHash(head.hash)) record.hash = head.hash;
    if (head.kind == Record::Kind::kDeleted) continue;
    if (head.kind == Record::Kind::kBroken) record.problem = "BAD_HEAD";
    if (head.kind != Record::Kind::kLive) continue;
    auto broken = [&record](const char* problem) {
      record.kind = Record::Kind::kBroken;
      record.problem = problem;
    };
    std::string text;
    bool joined = true;
    for (size_t i = 0; i < head.parts && joined; ++i) {
      const auto part = entry.parts.find(static_cast<int>(i));
      joined = part != entry.parts.end() && part->second->is_string() && Base64Piece(kind, part->second->as_string());
      if (joined) text += part->second->as_string();
    }
    if (!joined) {
      broken("MISSING_PART");
      continue;
    }
    Bytes payload;
    try {
      payload = DecodeBase64(text, head.bytes, head.bytes);
    } catch (const ProtocolError&) {
      broken("BAD_PARTS");
      continue;
    }
    if (Hex(crypto.Sha256(payload)) != head.hash) {
      broken("BAD_HASH");
      continue;
    }
    std::string text_payload = ToString(payload);
    const std::string problem = kind.payload_problem(text_payload);
    if (!problem.empty()) {
      broken(problem.c_str());
      continue;
    }
    record.bytes = head.bytes;
    record.payload = std::move(text_payload);
  }
  return out;
}

Json RecordsAnswer(const RecordKind& kind, const State& confirmed, const std::vector<Replica::Pending>& waiting, bool with_scope) {
  const std::string_view prefix = kind.prefix;
  State view;  // the kind's rows alone, counting for the whole state's size
  view.bytes = confirmed.bytes;
  auto& rows = view.collections[kind.collection];
  if (const auto collection = confirmed.collections.find(kind.collection); collection != confirmed.collections.end()) {
    for (auto row = collection->second.lower_bound(std::string(prefix)); row != collection->second.end() && row->first.compare(0, prefix.size(), prefix) == 0; ++row) {
      rows.insert(*row);
    }
  }
  std::set<std::string> queued;
  // The size with the waiting commands, never under what applying them gives: nothing is taken off for what they remove or replace.
  int64_t bytes = confirmed.bytes;
  for (const Replica::Pending& pending : waiting) {
    const Json* ops = pending.command.Get("ops");
    if (!ops || !ops->is_array()) continue;
    Json own_ops = Json::MakeArray();
    for (const Json& op : ops->items()) {
      const std::string name = Str(op, "op");
      if (name.rfind("collection.", 0) != 0) {
        bytes += static_cast<int64_t>(CanonicalJson(op).size()) + kNodeOpBytes;
        continue;
      }
      const std::string key = Str(op, "key");
      if (const Json* value = op.Get("value"); value && name == "collection.put") bytes += RowBytes(key, *value, Str(op, "scope").size());
      if (Str(op, "collection") != kind.collection || key.compare(0, prefix.size(), prefix) != 0) continue;
      own_ops.Push(op);
      if (const std::optional<RecordKey> parsed = ParseRecordKey(kind, key)) queued.insert(parsed->id);
    }
    if (own_ops.items().empty()) continue;
    Json command = pending.command;
    command.Set("ops", std::move(own_ops));
    ApplyContext context;
    context.base_seq = pending.base_seq;
    context.track = false;
    ApplyCommand(&view, command, context);
  }
  Json records = Json::MakeObject();
  Json seqs = Json::MakeObject();
  for (const auto& [key, row] : view.collections[kind.collection]) {
    if (key.compare(0, prefix.size(), prefix) != 0) continue;
    if (!with_scope) {
      records.Set(key, row.value);
    } else {
      Json wrapped = Json::MakeObject();
      wrapped.Set("value", row.value);
      wrapped.Set("scope", row.scope);
      records.Set(key, std::move(wrapped));
    }
    const std::optional<RecordKey> parsed = ParseRecordKey(kind, key);
    if (parsed && parsed->part < 0 && row.seq > 0) seqs.Set(parsed->id, row.seq);
  }
  Json ids = Json::MakeArray();
  for (const std::string& id : queued) ids.Push(id);
  Json answer = Json::MakeObject();
  answer.Set("ok", true);
  answer.Set("records", std::move(records));
  answer.Set("seqs", std::move(seqs));
  answer.Set("queued", std::move(ids));
  answer.Set("stateBytes", bytes);
  answer.Set("stateBudget", kStateBudget);
  return answer;
}

bool ReadRecords(const RecordKind& kind, const crescent_crypto* crypto, const std::string& answer, RecordSyncInput* input) {
  input->records.clear();
  try {
    ParseOptions options;
    options.strict_keys = false;
    const Json parsed = ParseJson(answer, options);
    const Json* ok = parsed.Get("ok");
    const Json* records = parsed.Get("records");
    const Json* seqs = parsed.Get("seqs");
    const Json* queued = parsed.Get("queued");
    const Json* bytes = parsed.Get("stateBytes");
    const Json* budget = parsed.Get("stateBudget");
    if (!ok || !ok->is_bool() || !ok->as_bool() || !records || !records->is_object() || !seqs || !seqs->is_object() || !queued || !queued->is_array() || !bytes ||
        !bytes->is_int() || !budget || !budget->is_int()) {
      return false;
    }
    input->records = RecordsFrom(kind, Crypto(crypto), *records);
    for (const Json::Member& seq : seqs->members()) {
      if (const auto record = input->records.find(seq.first); record != input->records.end() && seq.second.is_int()) record->second.seq = seq.second.as_int();
    }
    for (const Json& id : queued->items()) {
      if (id.is_string() && kind.id_ok(id.as_string())) input->records[id.as_string()].queued = true;
    }
    input->state_bytes = bytes->as_int();
    input->state_budget = budget->as_int();
    return true;
  } catch (...) {
    input->records.clear();
    return false;
  }
}

Json RecordPutCommand(const RecordKind& kind, const Crypto& crypto, const std::string& id, const std::string& payload, const std::set<int>& present) {
  if (!kind.id_ok(id) || payload.empty() || payload.size() > kind.max_payload_bytes) throw ProtocolError("BAD_RECORD", "this record cannot be sent");
  const std::string text = Base64(ToBytes(payload));
  const size_t parts = (text.size() + kind.part_chars - 1) / kind.part_chars;
  // Part numbers are one digit (ParseRecordKey): a kind with more than ten parts would make records it cannot read back.
  if (kind.max_parts > 10) throw ProtocolError("BAD_RECORD", "this kind allows more parts than a key can name");
  if (parts > kind.max_parts) throw ProtocolError("BAD_RECORD", "this record cannot be sent");
  Json head = Json::MakeObject();
  head.Set("v", kind.version);
  head.Set("hash", RecordHash(crypto, payload));
  head.Set("bytes", payload.size());
  head.Set("parts", parts);
  Json ops = Json::MakeArray();
  ops.Push(PutOp(kind, HeadKey(kind, id), std::move(head)));
  for (size_t i = 0; i < parts; ++i) ops.Push(PutOp(kind, PartKey(kind, id, i), text.substr(i * kind.part_chars, kind.part_chars)));
  for (const int part : present) {
    if (part >= 0 && static_cast<size_t>(part) >= parts) ops.Push(DeleteOp(kind, PartKey(kind, id, static_cast<size_t>(part))));
  }
  return Command(kind, std::move(ops));
}

Json RecordDeleteCommand(const RecordKind& kind, const std::string& id, const std::string& deleted, const std::set<int>& present) {
  if (!kind.id_ok(id) || !HexHash(deleted)) throw ProtocolError("BAD_RECORD", "this record cannot be deleted");
  Json head = Json::MakeObject();
  head.Set("v", kind.version);
  head.Set("deleted", true);
  head.Set("hash", deleted);
  Json ops = Json::MakeArray();
  ops.Push(PutOp(kind, HeadKey(kind, id), std::move(head)));
  for (const int part : present) {
    if (part >= 0) ops.Push(DeleteOp(kind, PartKey(kind, id, static_cast<size_t>(part))));
  }
  return Command(kind, std::move(ops));
}

bool RecordOpsAllowed(const RecordKind& kind, const Json& ops) {
  if (!ops.is_array() || ops.items().empty()) return false;
  for (const Json& op : ops.items()) {
    if (!op.is_object()) return false;
    const std::string name = Str(op, "op");
    const bool put = name == "collection.put";
    if (!put && name != "collection.delete") return false;
    if (Str(op, "collection") != kind.collection) return false;
    const std::optional<RecordKey> key = ParseRecordKey(kind, Str(op, "key"));
    if (!key) return false;
    if (!put) {
      if (op.members().size() != 3) return false;
      continue;
    }
    const Json* value = op.Get("value");
    if (op.members().size() != 5 || !value || Str(op, "scope") != "all") return false;
    if (key->part < 0) {
      const Record::Kind head = ReadHead(kind, *value).kind;
      if (head != Record::Kind::kLive && head != Record::Kind::kDeleted) return false;
    } else if (static_cast<size_t>(key->part) >= kind.max_parts || !value->is_string() || !Base64Piece(kind, value->as_string())) {
      return false;
    }
  }
  return true;
}

void HoldRecordDeletions(RecordBase* base) {
  for (auto& [id, entry] : *base) {
    entry.no_delete = true;
    entry.mass_held = false;  // the answer was no
  }
}

std::vector<RecordStep> PlanRecordSync(const RecordKind& kind, const crescent_crypto* table, const RecordSyncInput& input) {
  std::vector<RecordStep> steps;
  if (input.place == RecordPlace::kUnusable) return steps;
  try {
    const Crypto crypto(table);
    const bool ready = input.place == RecordPlace::kReady;
    std::set<std::string> ids;
    size_t folders = 0;
    if (ready) {
      for (const auto& [id, folder] : input.entries) {
        if (!kind.id_ok(id)) continue;
        ids.insert(id);
        ++folders;
      }
    }
    size_t live = 0, bytes = 0;
    for (const auto& [id, record] : input.records) {
      if (!kind.id_ok(id)) continue;
      ids.insert(id);
      if (record.kind == Record::Kind::kLive) {
        ++live;
        bytes += record.bytes;
      }
    }
    for (const auto& [id, entry] : input.base) {
      if (kind.id_ok(id)) ids.insert(id);
    }

    static const Record kAbsent;
    auto record_of = [&input](const std::string& id) -> const Record& {
      const auto found = input.records.find(id);
      return found == input.records.end() ? kAbsent : found->second;
    };
    // Another place than the remembered one (an old backup, a new folder): nothing remembered says anything about it.
    static const RecordBase kForgotten;
    const RecordBase& remembered = input.place_changed ? kForgotten : input.base;
    for (const std::string& id : ids) {
      const auto folder = ready ? input.entries.find(id) : input.entries.end();
      const auto base = remembered.find(id);
      steps.push_back(
          StepFor(kind, crypto, input, id, folder == input.entries.end() ? nullptr : &folder->second, record_of(id), base == remembered.end() ? nullptr : &base->second));
    }

    auto leave = [&remembered](RecordStep* step, const char* reason) {
      RecordStep kept;
      kept.id = step->id;
      kept.expected = step->expected;
      kept.reason = reason;
      if (const auto base = remembered.find(step->id); base != remembered.end()) kept.base = base->second;
      // What the pass found out about the question stays: an entry back in its folder is not waiting for an answer, even when its send has to wait.
      if (kept.base && step->base) kept.base->mass_held = step->base->mass_held;
      *step = std::move(kept);
    };

    // Every synced entry gone from here at once is more likely a folder emptied or replaced than a wish to delete them everywhere: the person is asked. One entry, or
    // some of them, is deleted as usual. "Synced" is every remembered entry the vault has, whether or not the version here was the latest one.
    size_t synced = 0;
    std::set<std::string> going;
    for (const auto& [id, entry] : remembered) {
      const Record& record = record_of(id);
      if (!kind.id_ok(id) || (record.kind != Record::Kind::kLive && !HalfWritten(entry, record))) continue;
      ++synced;
      const auto folder = ready ? input.entries.find(id) : input.entries.end();
      if (folder == input.entries.end() || folder->second.gone) going.insert(id);
    }
    const bool all_going = synced >= 2 && going.size() == synced;
    for (RecordStep& step : steps) {
      if (input.confirm_mass_delete.count(step.id)) continue;
      const bool tombstone = step.action == RecordStep::Action::kTombstone;
      const auto entry = remembered.find(step.id);
      const bool asked_before = entry != remembered.end() && entry->second.mass_held;
      if (!(all_going && going.count(step.id)) && !(tombstone && asked_before)) continue;
      if (tombstone) leave(&step, "MASS_DELETE_HELD");
      // The question covers every entry gone now, also one that cannot be deleted just yet: it stays held until answered, whatever becomes of the others.
      if (step.action == RecordStep::Action::kNone && step.base) step.base->mass_held = true;
    }

    // A remembered entry that could not be looked at may be there or not. It is not counted as going (it is not known to be), so the count above can be short by one and
    // an ordinary deletion would go where the person ought to be asked: while any is in that state, no removal is sent. Each is left as it was and asked again next time.
    const bool unlooked = std::any_of(remembered.begin(), remembered.end(), [&](const auto& entry) {
      const auto folder = ready ? input.entries.find(entry.first) : input.entries.end();
      return kind.id_ok(entry.first) && folder != input.entries.end() && folder->second.unlooked;
    });
    if (unlooked) {
      for (RecordStep& step : steps) {
        if (step.action == RecordStep::Action::kTombstone) leave(&step, "HELD");
      }
    }

    // The limits across entries, after what this pass frees.
    for (const RecordStep& step : steps) {
      if (step.action == RecordStep::Action::kTombstone && record_of(step.id).kind == Record::Kind::kLive) {
        --live;
        bytes -= record_of(step.id).bytes;
      } else if (step.action == RecordStep::Action::kRemove) {
        --folders;
      }
    }
    int64_t used = input.state_bytes;
    for (RecordStep& step : steps) {
      if (step.action == RecordStep::Action::kSend) {
        const Record& record = record_of(step.id);
        const bool replaces = record.kind == Record::Kind::kLive;
        const size_t count = live + (replaces ? 0 : 1);
        const size_t total = bytes - (replaces ? record.bytes : 0) + step.payload.size();
        // The reducer drops the ops that would pass the state's budget one by one, which would leave half a record: such a command is not made.
        const int64_t growth = CommandGrowth(kind, step.command, record);
        const bool no_room = growth > 0 && used + growth > input.state_budget;
        // A change that makes nothing bigger always goes, even in a vault two computers filled past the limit at once.
        if ((!replaces && count > kind.max_live) || (total > kind.max_live_bytes && total > bytes) || no_room) {
          leave(&step, "VAULT_FULL");
        } else {
          live = count;
          bytes = total;
          used += growth;
        }
      } else if (step.action == RecordStep::Action::kDownload) {
        if (folders >= kind.max_local) {
          leave(&step, "TOO_MANY_FOLDERS");
        } else {
          ++folders;
        }
      }
    }
  } catch (...) {
    steps.clear();
  }
  return steps;
}

void FinishRecordStep(const RecordStep& step, RecordBase* base) {
  if (step.base) {
    (*base)[step.id] = *step.base;
  } else {
    base->erase(step.id);
  }
}

}  // namespace crescent::sync
