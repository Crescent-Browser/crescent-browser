// Copyright 2026 Crescent Authors. MIT License.
// Theme records and the theme sync plan (see theme_sync.h and SPEC 6.11).
#include "native/core/sync/theme_sync.h"

#include <algorithm>
#include <utility>

#include "native/core/config/theme_files.h"
#include "native/core/sync/bytes.h"

namespace crescent::sync {

namespace {

constexpr std::string_view kPrefix = kThemeKeyPrefix;
// More than any node op adds to the synced state beyond its own text: the split layouts it may leave to be normalized (SPEC 6.8: 256 ops, 512 KiB of slack).
constexpr int64_t kNodeOpBytes = 2048;

std::string Str(const Json& object, const char* key) {
  const Json* value = object.Get(key);
  return value && value->is_string() ? value->as_string() : std::string();
}

bool HexHash(const std::string& text) {
  return text.size() == 64 && std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

bool Base64Piece(const std::string& text) {
  return !text.empty() && text.size() <= kThemePartChars && std::all_of(text.begin(), text.end(), [](char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '/' || c == '=';
  });
}

// A head's value, exactly: {v, hash, bytes, parts} or {v, deleted:true, hash}.
struct Head {
  ThemeRecord::Kind kind = ThemeRecord::Kind::kBroken;
  std::string hash;
  size_t bytes = 0, parts = 0;
};

Head ReadHead(const Json& value) {
  Head head;
  const Json* version = value.is_object() ? value.Get("v") : nullptr;
  if (!version || !version->is_int()) return head;
  if (version->as_int() != kThemeRecordVersion) {
    head.kind = ThemeRecord::Kind::kUnknownVersion;
    return head;
  }
  head.hash = Str(value, "hash");
  if (!HexHash(head.hash)) return head;
  if (const Json* deleted = value.Get("deleted")) {
    if (value.members().size() == 3 && deleted->is_bool() && deleted->as_bool()) head.kind = ThemeRecord::Kind::kDeleted;
    return head;
  }
  const Json* bytes = value.Get("bytes");
  const Json* parts = value.Get("parts");
  if (value.members().size() != 4 || !bytes || !bytes->is_int() || !parts || !parts->is_int()) return head;
  if (bytes->as_int() < 1 || bytes->as_int() > static_cast<int64_t>(kMaxThemePayloadBytes)) return head;
  if (parts->as_int() < 1 || parts->as_int() > static_cast<int64_t>(kMaxThemeParts)) return head;
  head.bytes = static_cast<size_t>(bytes->as_int());
  head.parts = static_cast<size_t>(parts->as_int());
  head.kind = ThemeRecord::Kind::kLive;
  return head;
}

// The content a payload holds; false when it is not one: not the canonical JSON of exactly the known members.
bool ReadPayload(const std::string& payload, ThemeContent* content) {
  try {
    const Json object = ParseJson(payload);
    if (!object.is_object() || CanonicalJson(object) != payload) return false;
    for (const Json::Member& member : object.members()) {
      if (member.first == "colors" && member.second.is_string()) {
        content->colors = member.second.as_string();
      } else if (member.first == "toml" && member.second.is_string()) {
        content->toml = member.second.as_string();
      } else if (member.first == "light" && member.second.is_bool() && member.second.as_bool()) {
        content->light = true;
      } else {
        return false;
      }
    }
    return true;
  } catch (const ProtocolError&) {
    return false;
  }
}

// A record's size in the synced state, as the reducer counts it (SPEC 6.8).
int64_t RowBytes(const std::string& key, const Json& value, size_t scope) { return static_cast<int64_t>(key.size() + scope + CanonicalJson(value).size() + 32); }

std::string PartKey(const std::string& id, size_t part) { return std::string(kPrefix) + id + ":" + std::to_string(part); }

Json PutOp(const std::string& key, Json value) {
  Json op = Json::MakeObject();
  op.Set("op", "collection.put");
  op.Set("collection", "settings");
  op.Set("key", key);
  op.Set("value", std::move(value));
  op.Set("scope", "all");
  return op;
}

Json DeleteOp(const std::string& key) {
  Json op = Json::MakeObject();
  op.Set("op", "collection.delete");
  op.Set("collection", "settings");
  op.Set("key", key);
  return op;
}

Json Command(Json ops) {
  Json actor = Json::MakeObject();
  actor.Set("type", "user");
  actor.Set("name", "theme-sync");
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

// The record as a send remembers it (ThemeBaseEntry::sent_over).
std::string SentOver(const ThemeRecord& record) { return record.kind == ThemeRecord::Kind::kDeleted ? "deleted:" + record.hash : record.hash; }

// The record is as it was when the last send went over it: the same head, and not written again since, as far as its journal seq tells.
bool AsSentOver(const ThemeBaseEntry& base, const ThemeRecord& record) {
  return !base.sent.empty() && SentOver(record) == base.sent_over && (record.seq == 0 || record.seq == base.sent_seq);
}

// The last send put its head in and not all of its parts.
bool HalfWritten(const ThemeBaseEntry& base, const ThemeRecord& record) {
  return !base.sent.empty() && record.kind == ThemeRecord::Kind::kBroken && record.hash == base.sent;
}

// Removing the folder here deletes the record: it is the version in step, the one an edit that did not take was sent over, or what an unfinished send of this
// computer's left.
bool MayDelete(const ThemeBaseEntry& base, const ThemeRecord& record) {
  if (base.no_delete) return false;
  if (record.kind != ThemeRecord::Kind::kLive) return HalfWritten(base, record);
  return base.hash == record.hash || AsSentOver(base, record);
}

// What a command could add to the synced state, at most: every put that makes its row bigger, and nothing given back for what shrinks or goes. A row there already is
// counted without a scope, so as not to count it too big.
int64_t CommandGrowth(const std::string& args, const ThemeRecord& record) {
  const Json parsed = ParseJson(args);
  int64_t growth = 0;
  for (const Json& op : parsed.Get("command")->Get("ops")->items()) {
    if (Str(op, "op") != "collection.put") continue;
    const std::string key = Str(op, "key");
    const std::optional<ThemeKey> theme = ParseThemeKey(key);
    const auto before = record.row_bytes.find(theme ? theme->part : -1);
    const int64_t added = RowBytes(key, *op.Get("value"), 3 /* "all" */) - (before == record.row_bytes.end() ? 0 : before->second);
    growth += std::max<int64_t>(added, 0);
  }
  return growth;
}

ThemeStep StepFor(const Crypto& crypto, const ThemeSyncInput& input, const std::string& id, const ThemeFolder* folder, const ThemeRecord& record,
                  const ThemeBaseEntry* base) {
  ThemeStep step;
  step.id = id;
  if (base) step.base = *base;  // unchanged unless a rule below says otherwise
  const bool held = folder && (folder->held || folder->gone);
  if (folder && !held) step.expected = ThemeHash(crypto, folder->content);
  if (record.kind == ThemeRecord::Kind::kUnknownVersion) {
    step.reason = "NEWER_RECORD";
    return step;
  }
  const bool live = record.kind == ThemeRecord::Kind::kLive;
  const bool deleted = record.kind == ThemeRecord::Kind::kDeleted;
  if (record.queued) {
    // The rows show a command the Hub has not confirmed: nothing is done, and nothing is taken to be in common, until it has.
    step.synced = live && folder && step.expected == record.hash;
    return step;
  }

  if (!folder) {
    // Removed here and unchanged elsewhere: the deletion travels. A newer record, or no base, is downloaded.
    if (base && input.themes == ThemesDir::kReady && MayDelete(*base, record)) {
      step.action = ThemeStep::Action::kTombstone;
      step.hash = record.hash;
      step.command = CommandArgs(ThemeDeleteCommand(id, record.hash, record.parts));
      step.base.reset();
      return step;
    }
    if (!live) {
      step.base.reset();
      if (record.kind == ThemeRecord::Kind::kBroken) step.reason = "BAD_RECORD";
      return step;
    }
    step.action = ThemeStep::Action::kDownload;
    step.synced = true;
    step.hash = record.hash;
    step.content = record.content;
    step.base = ThemeBaseEntry{record.hash, false};
    return step;
  }

  if (!folder->gone && step.base) step.base->mass_held = false;  // it is back
  if (held) {
    step.reason = "HELD";
    return step;
  }
  const std::string& hash = step.expected;
  const ThemeBaseEntry* const before = base;
  auto send = [&] {
    std::string cannot = ThemeContentProblem(folder->content);
    if (cannot.empty() && !folder->loads) cannot = "NOT_LOADING";
    if (!cannot.empty()) {
      step.reason = cannot;
      // Nothing is sent, so a last send the record still shows the fate of stays remembered: removing the folder then still deletes what it should.
      if (before && (AsSentOver(*before, record) || HalfWritten(*before, record))) {
        step.base = *before;
        step.base->mass_held = false;
      }
      return;
    }
    step.action = ThemeStep::Action::kSend;
    step.synced = true;
    step.hash = hash;
    step.content = folder->content;
    step.command = CommandArgs(ThemePutCommand(crypto, id, folder->content, record.parts));
    step.base = ThemeBaseEntry{hash, false, hash, SentOver(record), record.seq, input.state_bytes, !base || base->only_sent};
  };

  if (live && hash == record.hash) {
    step.synced = true;
    step.hash = hash;
    step.base = ThemeBaseEntry{hash, false};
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
  ThemeBaseEntry known;
  if (base) {  // one side has changed: the send is forgotten (a record written again, even as it was, is a change too)
    known = *step.base;
    known.sent.clear();
    known.sent_over.clear();
    known.sent_seq = known.sent_bytes = 0;
    known.only_sent = false;
    // A theme only ever sent from here has something in common with the vault once the records hold that very version, live or deleted. Anything else there now is not
    // this computer's: nothing is remembered about it.
    if (base->only_sent && !((live || deleted) && record.hash == base->hash)) {
      base = nullptr;
      step.base.reset();
    } else {
      base = &known;
      step.base = known;
    }
  }
  // A record this build cannot read may be a newer build's work: only a folder changed here goes over it.
  if (record.kind == ThemeRecord::Kind::kBroken && base && hash == base->hash) {
    step.reason = "BAD_RECORD";
    return step;
  }

  if (live) {
    if (!base) {
      step.reason = "DIFFERENT_THEME";
    } else if (hash == base->hash) {
      step.action = ThemeStep::Action::kTake;
      step.synced = true;
      step.hash = record.hash;
      step.content = record.content;
      step.base = ThemeBaseEntry{record.hash, false};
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
        step.action = ThemeStep::Action::kRemove;
        step.base.reset();
      }
    } else {
      send();  // an edit beats a deletion
    }
    return step;
  }
  send();  // no record, or one that is ignored and that the folder may go over
  return step;
}

}  // namespace

bool SyncableThemeId(std::string_view id) { return config::IsThemeId(id) && !config::IsReservedThemeId(id); }

std::string ThemePayload(const ThemeContent& content) {
  Json object = Json::MakeObject();
  if (content.colors) object.Set("colors", *content.colors);
  if (content.light) object.Set("light", true);
  if (content.toml) object.Set("toml", *content.toml);
  return CanonicalJson(object);
}

namespace {
bool IsText(const std::optional<std::string>& file) { return !file || (file->find('\0') == std::string::npos && ValidUtf8(*file)); }
}  // namespace

std::string ThemeContentProblem(const ThemeContent& content) {
  if (!content.colors && !content.toml) return "NO_FILES";
  if (!IsText(content.colors) || !IsText(content.toml)) return "NOT_TEXT";
  // The files' own limit first, so a huge one is never copied into a payload.
  if ((content.colors && content.colors->size() > config::kMaxThemeFileBytes) || (content.toml && content.toml->size() > config::kMaxThemeFileBytes) ||
      ThemePayload(content).size() > kMaxThemePayloadBytes) {
    return "TOO_LARGE";
  }
  if (content.toml && !config::ReadThemeFile(*content.toml).ok) return "BAD_TOML";
  if (content.colors && !config::ReadPalette(*content.colors, content.light).ok) return "BAD_PALETTE";
  return std::string();
}

std::string ThemeHash(const Crypto& crypto, const ThemeContent& content) {
  if (!IsText(content.colors) || !IsText(content.toml)) return std::string();
  return Hex(crypto.Sha256(ToBytes(ThemePayload(content))));
}

std::optional<ThemeKey> ParseThemeKey(std::string_view key) {
  if (key.substr(0, kPrefix.size()) != kPrefix) return std::nullopt;
  std::string_view rest = key.substr(kPrefix.size());
  ThemeKey out;
  if (rest.size() >= 2 && rest[rest.size() - 2] == ':' && rest.back() >= '0' && rest.back() <= '9') {
    out.part = rest.back() - '0';
    rest.remove_suffix(2);
  }
  if (!SyncableThemeId(rest)) return std::nullopt;
  out.id = std::string(rest);
  return out;
}

std::map<std::string, ThemeRecord> ThemeRecordsFrom(const Crypto& crypto, const Json& records) {
  struct Rows {
    const Json* head = nullptr;
    std::map<int, const Json*> parts;
    std::map<int, int64_t> row_bytes;
  };
  std::map<std::string, Rows> rows;
  if (records.is_object()) {
    for (const Json::Member& member : records.members()) {
      const std::optional<ThemeKey> key = ParseThemeKey(member.first);
      if (!key) continue;
      rows[key->id].row_bytes[key->part] = RowBytes(member.first, member.second, 0);
      if (key->part < 0) {
        rows[key->id].head = &member.second;
      } else {
        rows[key->id].parts[key->part] = &member.second;
      }
    }
  }
  std::map<std::string, ThemeRecord> out;
  for (const auto& [id, theme] : rows) {
    ThemeRecord& record = out[id];
    record.row_bytes = theme.row_bytes;
    for (const auto& [part, value] : theme.parts) record.parts.insert(part);
    if (!theme.head) continue;
    const Head head = ReadHead(*theme.head);
    record.kind = head.kind;
    if (HexHash(head.hash)) record.hash = head.hash;
    if (head.kind == ThemeRecord::Kind::kDeleted) continue;
    if (head.kind == ThemeRecord::Kind::kBroken) record.problem = "BAD_HEAD";
    if (head.kind != ThemeRecord::Kind::kLive) continue;
    auto broken = [&record](const char* problem) {
      record.kind = ThemeRecord::Kind::kBroken;
      record.problem = problem;
    };
    std::string text;
    bool joined = true;
    for (size_t i = 0; i < head.parts && joined; ++i) {
      const auto part = theme.parts.find(static_cast<int>(i));
      joined = part != theme.parts.end() && part->second->is_string() && Base64Piece(part->second->as_string());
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
    ThemeContent content;
    if (!ReadPayload(ToString(payload), &content)) {
      broken("BAD_PAYLOAD");
      continue;
    }
    const std::string problem = ThemeContentProblem(content);
    if (!problem.empty()) {
      broken(problem.c_str());
      continue;
    }
    record.bytes = head.bytes;
    record.content = std::move(content);
  }
  return out;
}

Json ThemeRecordsAnswer(const State& confirmed, const std::vector<Replica::Pending>& waiting) {
  State view;  // the theme rows alone, counting for the whole state's size
  view.bytes = confirmed.bytes;
  auto& rows = view.collections["settings"];
  if (const auto settings = confirmed.collections.find("settings"); settings != confirmed.collections.end()) {
    for (auto row = settings->second.lower_bound(std::string(kPrefix)); row != settings->second.end() && row->first.compare(0, kPrefix.size(), kPrefix) == 0; ++row) {
      rows.insert(*row);
    }
  }
  std::set<std::string> queued;
  // The size with the waiting commands, never under what applying them gives: nothing is taken off for what they remove or replace.
  int64_t bytes = confirmed.bytes;
  for (const Replica::Pending& pending : waiting) {
    const Json* ops = pending.command.Get("ops");
    if (!ops || !ops->is_array()) continue;
    Json theme_ops = Json::MakeArray();
    for (const Json& op : ops->items()) {
      const std::string name = Str(op, "op");
      if (name.rfind("collection.", 0) != 0) {
        bytes += static_cast<int64_t>(CanonicalJson(op).size()) + kNodeOpBytes;
        continue;
      }
      const std::string key = Str(op, "key");
      if (const Json* value = op.Get("value"); value && name == "collection.put") bytes += RowBytes(key, *value, Str(op, "scope").size());
      if (Str(op, "collection") != "settings" || key.compare(0, kPrefix.size(), kPrefix) != 0) continue;
      theme_ops.Push(op);
      if (const std::optional<ThemeKey> theme = ParseThemeKey(key)) queued.insert(theme->id);
    }
    if (theme_ops.items().empty()) continue;
    Json command = pending.command;
    command.Set("ops", std::move(theme_ops));
    ApplyContext context;
    context.base_seq = pending.base_seq;
    context.track = false;
    ApplyCommand(&view, command, context);
  }
  Json records = Json::MakeObject();
  Json seqs = Json::MakeObject();
  for (const auto& [key, row] : view.collections["settings"]) {
    if (key.compare(0, kPrefix.size(), kPrefix) != 0) continue;
    records.Set(key, row.value);
    const std::optional<ThemeKey> theme = ParseThemeKey(key);
    if (theme && theme->part < 0 && row.seq > 0) seqs.Set(theme->id, row.seq);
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

bool ReadThemeRecords(const crescent_crypto* crypto, const std::string& answer, ThemeSyncInput* input) {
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
    input->records = ThemeRecordsFrom(Crypto(crypto), *records);
    for (const Json::Member& seq : seqs->members()) {
      if (const auto record = input->records.find(seq.first); record != input->records.end() && seq.second.is_int()) record->second.seq = seq.second.as_int();
    }
    for (const Json& id : queued->items()) {
      if (id.is_string() && SyncableThemeId(id.as_string())) input->records[id.as_string()].queued = true;
    }
    input->state_bytes = bytes->as_int();
    input->state_budget = budget->as_int();
    return true;
  } catch (...) {
    input->records.clear();
    return false;
  }
}

Json ThemePutCommand(const Crypto& crypto, const std::string& id, const ThemeContent& content, const std::set<int>& present) {
  if (!SyncableThemeId(id) || !ThemeContentProblem(content).empty()) throw ProtocolError("BAD_THEME", "this theme cannot be sent");
  const std::string payload = ThemePayload(content);
  const std::string text = Base64(ToBytes(payload));
  const size_t parts = (text.size() + kThemePartChars - 1) / kThemePartChars;
  Json head = Json::MakeObject();
  head.Set("v", kThemeRecordVersion);
  head.Set("hash", ThemeHash(crypto, content));
  head.Set("bytes", payload.size());
  head.Set("parts", parts);
  Json ops = Json::MakeArray();
  ops.Push(PutOp(std::string(kPrefix) + id, std::move(head)));
  for (size_t i = 0; i < parts; ++i) ops.Push(PutOp(PartKey(id, i), text.substr(i * kThemePartChars, kThemePartChars)));
  for (const int part : present) {
    if (part >= 0 && static_cast<size_t>(part) >= parts) ops.Push(DeleteOp(PartKey(id, static_cast<size_t>(part))));
  }
  return Command(std::move(ops));
}

Json ThemeDeleteCommand(const std::string& id, const std::string& deleted, const std::set<int>& present) {
  if (!SyncableThemeId(id) || !HexHash(deleted)) throw ProtocolError("BAD_THEME", "this theme cannot be deleted");
  Json head = Json::MakeObject();
  head.Set("v", kThemeRecordVersion);
  head.Set("deleted", true);
  head.Set("hash", deleted);
  Json ops = Json::MakeArray();
  ops.Push(PutOp(std::string(kPrefix) + id, std::move(head)));
  for (const int part : present) {
    if (part >= 0) ops.Push(DeleteOp(PartKey(id, static_cast<size_t>(part))));
  }
  return Command(std::move(ops));
}

bool ThemeOpsAllowed(const Json& ops) {
  if (!ops.is_array() || ops.items().empty()) return false;
  for (const Json& op : ops.items()) {
    if (!op.is_object()) return false;
    const std::string name = Str(op, "op");
    const bool put = name == "collection.put";
    if (!put && name != "collection.delete") return false;
    if (Str(op, "collection") != "settings") return false;
    const std::optional<ThemeKey> key = ParseThemeKey(Str(op, "key"));
    if (!key) return false;
    if (!put) {
      if (op.members().size() != 3) return false;
      continue;
    }
    const Json* value = op.Get("value");
    if (op.members().size() != 5 || !value || Str(op, "scope") != "all") return false;
    if (key->part < 0) {
      const ThemeRecord::Kind kind = ReadHead(*value).kind;
      if (kind != ThemeRecord::Kind::kLive && kind != ThemeRecord::Kind::kDeleted) return false;
    } else if (static_cast<size_t>(key->part) >= kMaxThemeParts || !value->is_string() || !Base64Piece(value->as_string())) {
      return false;
    }
  }
  return true;
}

void HoldThemeDeletions(ThemeBase* base) {
  for (auto& [id, entry] : *base) {
    entry.no_delete = true;
    entry.mass_held = false;  // the answer was no
  }
}

std::vector<ThemeStep> PlanThemeSync(const crescent_crypto* table, const ThemeSyncInput& input) {
  std::vector<ThemeStep> steps;
  if (input.themes == ThemesDir::kUnusable) return steps;
  try {
    const Crypto crypto(table);
    const bool ready = input.themes == ThemesDir::kReady;
    std::set<std::string> ids;
    size_t folders = 0;
    if (ready) {
      for (const auto& [id, folder] : input.folders) {
        if (!SyncableThemeId(id)) continue;
        ids.insert(id);
        ++folders;
      }
    }
    size_t live = 0, bytes = 0;
    for (const auto& [id, record] : input.records) {
      if (!SyncableThemeId(id)) continue;
      ids.insert(id);
      if (record.kind == ThemeRecord::Kind::kLive) {
        ++live;
        bytes += record.bytes;
      }
    }
    for (const auto& [id, entry] : input.base) {
      if (SyncableThemeId(id)) ids.insert(id);
    }

    static const ThemeRecord kAbsent;
    auto record_of = [&input](const std::string& id) -> const ThemeRecord& {
      const auto found = input.records.find(id);
      return found == input.records.end() ? kAbsent : found->second;
    };
    // Another themes folder than the remembered one (an old backup, a new folder): nothing remembered says anything about it.
    static const ThemeBase kForgotten;
    const ThemeBase& remembered = input.themes_folder_changed ? kForgotten : input.base;
    for (const std::string& id : ids) {
      const auto folder = ready ? input.folders.find(id) : input.folders.end();
      const auto base = remembered.find(id);
      steps.push_back(StepFor(crypto, input, id, folder == input.folders.end() ? nullptr : &folder->second, record_of(id), base == remembered.end() ? nullptr : &base->second));
    }

    auto leave = [&remembered](ThemeStep* step, const char* reason) {
      ThemeStep kept;
      kept.id = step->id;
      kept.expected = step->expected;
      kept.reason = reason;
      if (const auto base = remembered.find(step->id); base != remembered.end()) kept.base = base->second;
      // What the pass found out about the question stays: a theme back in its folder is not waiting for an answer, even when its send has to wait.
      if (kept.base && step->base) kept.base->mass_held = step->base->mass_held;
      *step = std::move(kept);
    };

    // Every synced theme gone from here at once is more likely a folder emptied or replaced than a wish to delete them everywhere: the person is asked. One theme, or
    // some of them, is deleted as usual. "Synced" is every remembered theme the vault has, whether or not the version here was the latest one.
    size_t synced = 0;
    std::set<std::string> going;
    for (const auto& [id, entry] : remembered) {
      const ThemeRecord& record = record_of(id);
      if (!SyncableThemeId(id) || (record.kind != ThemeRecord::Kind::kLive && !HalfWritten(entry, record))) continue;
      ++synced;
      const auto folder = ready ? input.folders.find(id) : input.folders.end();
      if (folder == input.folders.end() || folder->second.gone) going.insert(id);
    }
    const bool all_going = synced >= 2 && going.size() == synced;
    for (ThemeStep& step : steps) {
      if (input.confirm_mass_delete.count(step.id)) continue;
      const bool tombstone = step.action == ThemeStep::Action::kTombstone;
      const auto entry = remembered.find(step.id);
      const bool asked_before = entry != remembered.end() && entry->second.mass_held;
      if (!(all_going && going.count(step.id)) && !(tombstone && asked_before)) continue;
      if (tombstone) leave(&step, "MASS_DELETE_HELD");
      // The question covers every theme gone now, also one that cannot be deleted just yet: it stays held until answered, whatever becomes of the others.
      if (step.action == ThemeStep::Action::kNone && step.base) step.base->mass_held = true;
    }

    // The limits across themes, after what this pass frees.
    for (const ThemeStep& step : steps) {
      if (step.action == ThemeStep::Action::kTombstone && record_of(step.id).kind == ThemeRecord::Kind::kLive) {
        --live;
        bytes -= record_of(step.id).bytes;
      } else if (step.action == ThemeStep::Action::kRemove) {
        --folders;
      }
    }
    int64_t used = input.state_bytes;
    for (ThemeStep& step : steps) {
      if (step.action == ThemeStep::Action::kSend) {
        const ThemeRecord& record = record_of(step.id);
        const bool replaces = record.kind == ThemeRecord::Kind::kLive;
        const size_t count = live + (replaces ? 0 : 1);
        const size_t total = bytes - (replaces ? record.bytes : 0) + ThemePayload(step.content).size();
        // The reducer drops the ops that would pass the state's budget one by one, which would leave half a theme: such a command is not made.
        const int64_t growth = CommandGrowth(step.command, record);
        const bool no_room = growth > 0 && used + growth > input.state_budget;
        // A change that makes nothing bigger always goes, even in a vault two computers filled past the limit at once.
        if ((!replaces && count > kMaxSyncedThemes) || (total > kMaxSyncedThemeBytes && total > bytes) || no_room) {
          leave(&step, "VAULT_FULL");
        } else {
          live = count;
          bytes = total;
          used += growth;
        }
      } else if (step.action == ThemeStep::Action::kDownload) {
        if (folders >= kMaxThemeFolders) {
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

void FinishThemeStep(const ThemeStep& step, ThemeBase* base) {
  if (step.base) {
    (*base)[step.id] = *step.base;
  } else {
    base->erase(step.id);
  }
}

}  // namespace crescent::sync
