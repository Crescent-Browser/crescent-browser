// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/look_sync.h"

#include <algorithm>
#include <optional>
#include <utility>

#include "native/core/sync/bytes.h"

namespace crescent::sync {

namespace {

constexpr std::string_view kNone = "{\"v\":1}";

std::string Str(const Json& object, std::string_view name) {
  const Json* value = object.is_object() ? object.Get(std::string(name)) : nullptr;
  return value && value->is_string() ? value->as_string() : std::string();
}

std::string HashOf(const Crypto& crypto, std::string_view text, size_t digits) {
  try {
    return Hex(crypto.Sha256(ToBytes(std::string(text)))).substr(0, digits);
  } catch (...) {
    return std::string();
  }
}
std::string KeyOf(const Crypto& crypto, const char* prefix, std::string_view id) {
  const std::string hash = HashOf(crypto, id, 32);
  return hash.empty() ? hash : prefix + hash;
}

// The canonical JSON of a value this version reads, or none.
std::optional<std::string> ValueText(const Json& value) {
  if (!value.is_object()) return std::nullopt;
  const Json* version = value.Get("v");
  if (!version || !version->is_int() || version->as_int() != kLookRecordVersion) return std::nullopt;
  std::string text = CanonicalJson(value);
  if (text.size() > kMaxLookValueBytes) return std::nullopt;
  return text;
}

}  // namespace

std::string LookKey(const Crypto& crypto, std::string_view node_id) { return KeyOf(crypto, kLookPrefix, node_id); }
std::string LayoutKey(const Crypto& crypto, std::string_view profile_id) { return KeyOf(crypto, kLayoutPrefix, profile_id); }

bool IsLookKey(std::string_view key) {
  if (key == kSpaceRowKey) return true;
  for (const std::string_view prefix : {std::string_view(kLookPrefix), std::string_view(kLayoutPrefix)}) {
    if (key.size() != prefix.size() + 32 || key.substr(0, prefix.size()) != prefix) continue;
    const std::string_view id = key.substr(prefix.size());
    return std::all_of(id.begin(), id.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
  }
  return false;
}

std::string LookValueText(const std::string& json) {
  try {
    return ValueText(ParseJson(json)).value_or(std::string());
  } catch (...) {
    return std::string();
  }
}

Json LookRecordsAnswer(const State& confirmed, const std::vector<Replica::Pending>& waiting) {
  Json records = Json::MakeObject();
  if (const auto settings = confirmed.collections.find("settings"); settings != confirmed.collections.end()) {
    for (const auto& [key, row] : settings->second) {
      if (IsLookKey(key)) records.Set(key, row.value);
    }
  }
  std::set<std::string> queued;
  for (const Replica::Pending& pending : waiting) {
    const Json* ops = pending.command.Get("ops");
    if (!ops || !ops->is_array()) continue;
    for (const Json& op : ops->items()) {
      if (Str(op, "collection") == "settings" && IsLookKey(Str(op, "key"))) queued.insert(Str(op, "key"));
    }
  }
  Json keys = Json::MakeArray();
  for (const std::string& key : queued) keys.Push(key);
  Json answer = Json::MakeObject();
  answer.Set("ok", true);
  answer.Set("records", std::move(records));
  answer.Set("queued", std::move(keys));
  return answer;
}

bool LookOpsAllowed(const Json& ops) {
  if (!ops.is_array() || ops.items().empty()) return false;
  for (const Json& op : ops.items()) {
    if (!op.is_object() || op.members().size() != 5) return false;
    if (Str(op, "op") != "collection.put" || Str(op, "collection") != "settings" || Str(op, "scope") != "all") return false;
    const Json* value = op.Get("value");
    if (!IsLookKey(Str(op, "key")) || !value || !ValueText(*value)) return false;
  }
  return true;
}

bool ReadLookRecords(const std::string& answer, LookRecords* out) {
  try {
    const Json parsed = ParseJson(answer);
    if (!parsed.is_object()) return false;
    const Json* ok = parsed.Get("ok");
    const Json* records = parsed.Get("records");
    const Json* queued = parsed.Get("queued");
    if (!ok || !ok->is_bool() || !ok->as_bool() || !records || !records->is_object() || !queued || !queued->is_array()) return false;
    LookRecords read;
    for (const auto& [key, value] : records->members()) {
      if (!IsLookKey(key)) continue;
      if (std::optional<std::string> text = ValueText(value)) read.values[key] = std::move(*text);
      else read.later.insert(key);
    }
    for (const Json& key : queued->items()) {
      if (key.is_string()) read.queued.insert(key.as_string());
    }
    *out = std::move(read);
    return true;
  } catch (...) {
    return false;
  }
}

std::string LookFingerprint(const Crypto& crypto, std::string_view text) {
  return text.empty() || text == kNone ? std::string("none") : HashOf(crypto, text, 16);
}

LookPlan PlanLooks(const Crypto& crypto, const std::vector<LookItem>& items, const LookRecords& records, const std::map<std::string, LookMemory>& memory, bool leads) {
  LookPlan plan;
  std::set<std::string> seen;
  size_t rows = records.values.size() + records.later.size();
  const auto send = [&](const LookItem& item, bool is_new) {
    if (is_new && rows >= kMaxLookRecords) return;
    LookItem out = item;
    if (out.mine.empty()) out.mine = std::string(kNone);
    if (out.mine.size() > kMaxLookValueBytes) return;
    if (is_new) ++rows;
    plan.send.push_back(std::move(out));
  };
  const auto take = [&](const LookItem& item, const std::string& theirs) { plan.take.push_back({item.key, theirs == kNone ? std::string() : theirs, item.once}); };
  for (const LookItem& item : items) {
    if (!IsLookKey(item.key) || !seen.insert(item.key).second || records.later.contains(item.key) || records.queued.contains(item.key)) continue;
    const auto row = records.values.find(item.key);
    const std::string mine = LookFingerprint(crypto, item.mine);
    const auto remembered = memory.find(item.key);
    if (row == records.values.end()) {
      if (!item.mine.empty() && (leads || !item.once)) send(item, /*is_new=*/true);
      continue;
    }
    const std::string theirs = LookFingerprint(crypto, row->second);
    if (mine == theirs) {
      if (remembered == memory.end() || remembered->second != LookMemory{mine, theirs}) plan.agreed[item.key] = {mine, theirs};
      continue;
    }
    if (item.once) {
      if (leads) {
        if (!item.mine.empty()) send(item, /*is_new=*/false);
      } else if (remembered == memory.end()) {
        if (item.mine.empty()) take(item, row->second);
        else plan.agreed[item.key] = {mine, theirs};  // this computer has its own: it keeps it
      }
      continue;
    }
    if (remembered == memory.end()) {
      if (leads && !item.mine.empty()) send(item, /*is_new=*/false);
      else take(item, row->second);
    } else if (remembered->second.mine != mine) {
      send(item, /*is_new=*/false);
    } else if (remembered->second.theirs != theirs) {
      take(item, row->second);
    }
  }
  return plan;
}

std::vector<LookCommand> LookCommands(const std::vector<LookItem>& send) {
  std::vector<LookCommand> commands;
  try {
    for (size_t at = 0; at < send.size();) {
      LookCommand out;
      Json ops = Json::MakeArray();
      for (; at < send.size() && out.keys.size() < kMaxLookCommandOps; ++at) {
        const std::string text = LookValueText(send[at].mine);
        if (text.empty() || !IsLookKey(send[at].key)) continue;
        Json op = Json::MakeObject();
        op.Set("op", "collection.put");
        op.Set("collection", "settings");
        op.Set("key", send[at].key);
        op.Set("scope", "all");
        op.Set("value", ParseJson(text));
        ops.Push(std::move(op));
        out.keys.push_back(send[at].key);
      }
      if (out.keys.empty()) break;
      Json actor = Json::MakeObject();
      actor.Set("type", "user");
      actor.Set("name", kLookActorName);
      Json command = Json::MakeObject();
      command.Set("actor", std::move(actor));
      command.Set("ops", std::move(ops));
      Json args = Json::MakeObject();
      args.Set("command", std::move(command));
      out.args = CanonicalJson(args);
      commands.push_back(std::move(out));
    }
  } catch (...) {
    commands.clear();
  }
  return commands;
}

}  // namespace crescent::sync
