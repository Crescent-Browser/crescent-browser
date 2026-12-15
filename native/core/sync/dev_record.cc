// Copyright 2026 Crescent Authors. MIT License.
// Computer records (SPEC 6.13): see dev_record.h.
#include "native/core/sync/dev_record.h"

#include <algorithm>
#include <initializer_list>
#include <utility>

#include "native/core/sync/record_sync.h"

namespace crescent::sync {

namespace {

std::string Str(const Json& object, const char* key) {
  const Json* value = object.Get(key);
  return value && value->is_string() ? value->as_string() : std::string();
}

bool IdChar(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'; }

bool DevIdView(std::string_view id) { return DevIdOk(id); }

// Only the key rules of the kind are used (the rows of `dev.` for RecordsAnswer): no part rows, no payload.
const RecordKind& DevRowsKind() {
  static const RecordKind kind = {
      "settings",         // collection
      kDevKeyPrefix,      // prefix
      kDevActorName,      // actor
      "dev",              // (the base's member in a saved memory: this kind has none)
      kDevRecordVersion,
      0,                  // max_payload_bytes: no payload
      0, 0,               // no parts
      0, 0, 0,            // no limits of the vault: one row for each computer
      DevIdView,
      nullptr,
  };
  return kind;
}

bool OsOk(const std::string& os) { return os == "macos" || os == "linux" || os == "windows"; }

bool NameOk(const std::string& name) {
  if (name.empty() || name.size() > kMaxDevNameBytes || !ValidUtf8(name)) return false;
  return std::none_of(name.begin(), name.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) == 0x7f; });
}

bool SwitchNameOk(const std::string& name) {
  return !name.empty() && name.size() <= kMaxDevSwitchChars && std::all_of(name.begin(), name.end(), [](char c) { return c >= 'a' && c <= 'z'; });
}

// The members of a value that is exactly a live record, and no others.
bool HasExactly(const Json& value, std::initializer_list<const char*> keys) {
  if (value.members().size() != keys.size()) return false;
  for (const char* key : keys) {
    if (!value.Has(key)) return false;
  }
  return true;
}

Json PutOp(const std::string& key, Json value) {
  Json op = Json::MakeObject();
  op.Set("op", "collection.put");
  op.Set("collection", "settings");
  op.Set("key", key);
  op.Set("value", std::move(value));
  op.Set("scope", "all");
  return op;
}

}  // namespace

bool DevIdOk(std::string_view id) { return id.size() == kDeviceIdChars && std::all_of(id.begin(), id.end(), IdChar); }

std::string DevRecordProblem(const DevRecord& record) {
  if (!OsOk(record.os)) return "BAD_OS";
  if (!NameOk(record.name)) return "BAD_NAME";
  if (record.cfg < 1 || record.cfg > kMaxDevConfigLevel) return "BAD_CFG";
  if (record.on.size() > kMaxDevSwitches) return "BAD_SWITCHES";
  for (size_t i = 0; i < record.on.size(); ++i) {
    if (!SwitchNameOk(record.on[i])) return "BAD_SWITCHES";
    if (i > 0 && !(record.on[i - 1] < record.on[i])) return "BAD_SWITCHES";  // sorted, and no name twice
  }
  return std::string();
}

std::string DevRecordKey(const std::string& device) { return DevIdOk(device) ? std::string(kDevKeyPrefix) + device : std::string(); }

std::optional<std::string> ParseDevKey(std::string_view key) {
  const std::string_view prefix = kDevKeyPrefix;
  if (key.substr(0, prefix.size()) != prefix) return std::nullopt;
  const std::string_view rest = key.substr(prefix.size());
  if (!DevIdOk(rest)) return std::nullopt;
  return std::string(rest);
}

Json DevRecordValue(const DevRecord& record) {
  if (!DevRecordProblem(record).empty()) throw ProtocolError("BAD_RECORD", "this record cannot be sent");
  Json on = Json::MakeArray();
  for (const std::string& name : record.on) on.Push(name);
  Json value = Json::MakeObject();
  value.Set("v", kDevRecordVersion);
  value.Set("os", record.os);
  value.Set("name", record.name);
  value.Set("cfg", record.cfg);
  value.Set("on", std::move(on));
  return value;
}

DevRead ReadDevRecord(const Json& value) {
  DevRead read;
  const Json* version = value.is_object() ? value.Get("v") : nullptr;
  if (!version || !version->is_int()) return read;
  if (version->as_int() != kDevRecordVersion) {
    read.kind = DevRead::Kind::kUnknownVersion;
    return read;
  }
  if (!HasExactly(value, {"v", "os", "name", "cfg", "on"})) return read;
  const Json* os = value.Get("os");
  const Json* name = value.Get("name");
  const Json* cfg = value.Get("cfg");
  const Json* on = value.Get("on");
  if (!os->is_string() || !name->is_string() || !cfg->is_int() || !on->is_array()) return read;
  DevRecord record;
  record.os = os->as_string();
  record.name = name->as_string();
  record.cfg = cfg->as_int();
  for (const Json& item : on->items()) {
    if (!item.is_string()) return read;
    record.on.push_back(item.as_string());
  }
  if (!DevRecordProblem(record).empty()) return read;
  read.kind = DevRead::Kind::kLive;
  read.record = std::move(record);
  return read;
}

Json DevRecordsAnswer(const State& confirmed, const std::vector<Replica::Pending>& waiting) {
  return RecordsAnswer(DevRowsKind(), confirmed, waiting, /*with_scope=*/true);
}

bool ReadDevRecords(const std::string& answer, DevRecords* out) {
  *out = DevRecords();
  try {
    ParseOptions options;
    options.strict_keys = false;
    const Json parsed = ParseJson(answer, options);
    const Json* ok = parsed.Get("ok");
    const Json* records = parsed.Get("records");
    const Json* queued = parsed.Get("queued");
    const Json* bytes = parsed.Get("stateBytes");
    const Json* budget = parsed.Get("stateBudget");
    if (!ok || !ok->is_bool() || !ok->as_bool() || !records || !records->is_object() || !queued || !queued->is_array() || !bytes || !bytes->is_int() || !budget ||
        !budget->is_int()) {
      return false;
    }
    for (const Json::Member& row : records->members()) {
      const std::optional<std::string> device = ParseDevKey(row.first);
      if (!device) continue;
      const Json* value = &row.second;
      std::string scope;
      // The answer names the scope beside the value. A bare value (no scope) is not scope "all".
      if (row.second.is_object() && row.second.Has("value") && row.second.Has("scope")) {
        if (const Json* wrapped = row.second.Get("value")) value = wrapped;
        if (const Json* named = row.second.Get("scope"); named && named->is_string()) scope = named->as_string();
      }
      DevRead read = ReadDevRecord(*value);
      read.scope = scope;
      read.value = *value;
      // Used only with scope "all". A phones scope, or none, is not this record. A later format stays one, so it is still never overwritten.
      if (scope != "all" && read.kind == DevRead::Kind::kLive) {
        read.kind = DevRead::Kind::kBroken;
        read.record = DevRecord();
      }
      out->by_device[*device] = std::move(read);
    }
    for (const Json& device : queued->items()) {
      if (device.is_string() && DevIdOk(device.as_string())) out->queued.insert(device.as_string());
    }
    out->state_bytes = bytes->as_int();
    out->state_budget = budget->as_int();
    return true;
  } catch (...) {
    *out = DevRecords();
    return false;
  }
}

std::map<std::string, DevRecord> ActiveDevRecords(const DevRecords& records, const std::set<std::string>& members) {
  std::map<std::string, DevRecord> out;
  for (const auto& [device, read] : records.by_device) {
    if (read.kind == DevRead::Kind::kLive && members.count(device) > 0) out[device] = read.record;
  }
  return out;
}

bool ReadDevStatus(const std::string& answer, DevStatus* out) {
  *out = DevStatus();
  try {
    ParseOptions options;
    options.strict_keys = false;
    const Json parsed = ParseJson(answer, options);
    const Json* ok = parsed.Get("ok");
    const Json* members = parsed.Get("members");
    if (!ok || !ok->is_bool() || !ok->as_bool() || !members || !members->is_array()) return false;
    DevStatus status;
    status.device = Str(parsed, "device");
    status.vault = Str(parsed, "vault");
    if (status.device.empty() || status.vault.empty()) return false;
    for (const Json& member : members->items()) {
      const std::string device = Str(member, "device");
      if (!device.empty()) status.members.insert(device);
    }
    const Json* core = parsed.Get("core");
    const Json* pending = core && core->is_object() ? core->Get("pending") : nullptr;
    status.waiting = pending && pending->is_int() && pending->as_int() > 0;
    *out = std::move(status);
    return true;
  } catch (...) {
    *out = DevStatus();
    return false;
  }
}

Json DevPutCommand(const std::string& device, const DevRecord& record) {
  const std::string key = DevRecordKey(device);
  if (key.empty()) throw ProtocolError("BAD_RECORD", "this record cannot be sent");
  Json ops = Json::MakeArray();
  ops.Push(PutOp(key, DevRecordValue(record)));
  Json actor = Json::MakeObject();
  actor.Set("type", "user");
  actor.Set("name", kDevActorName);
  Json command = Json::MakeObject();
  command.Set("actor", std::move(actor));
  command.Set("ops", std::move(ops));
  Json args = Json::MakeObject();
  args.Set("command", std::move(command));
  return args;
}

bool DevPutArguments(const std::string& device, const DevRecord& record, std::string* out) {
  try {
    *out = CanonicalJson(DevPutCommand(device, record));
    return true;
  } catch (...) {
    return false;
  }
}

int64_t DevRowBytes(const std::string& key, const Json& value, std::string_view scope) {
  return static_cast<int64_t>(key.size() + scope.size()) + static_cast<int64_t>(CanonicalJson(value).size()) + 32;
}

bool DevWriteFits(const DevRecords& records, const std::string& device, const DevRecord& next) {
  const std::string key = DevRecordKey(device);
  if (key.empty()) return false;
  Json value;
  try {
    value = DevRecordValue(next);
  } catch (...) {
    return false;
  }
  const int64_t after = DevRowBytes(key, value, "all");
  const auto found = records.by_device.find(device);
  if (found == records.by_device.end()) return records.state_bytes + after <= records.state_budget;
  // Already in the state, a null value included. A replacement that does not grow is kept even when the state is over the budget (SPEC 6.8).
  const int64_t before = DevRowBytes(key, found->second.value, found->second.scope);
  if (after <= before) return true;
  return records.state_bytes + (after - before) <= records.state_budget;
}

Json DevSeenJson(const DevSeen& seen) {
  Json json = Json::MakeObject();
  json.Set("queued", seen.queued);
  if (seen.present) {
    json.Set("scope", seen.scope);
    json.Set("value", seen.value);
  }
  return json;
}

bool ReadDevSeen(const Json& json, DevSeen* out) {
  *out = DevSeen();
  if (!json.is_object()) return false;
  const Json* queued = json.Get("queued");
  if (!queued || !queued->is_bool()) return false;
  out->queued = queued->as_bool();
  const Json* value = json.Get("value");
  if (!value) return true;
  const Json* scope = json.Get("scope");
  if (!scope || !scope->is_string()) return false;
  out->present = true;
  out->scope = scope->as_string();
  out->value = *value;
  return true;
}

bool DevWriteStillCurrent(const DevRecords& now, const std::string& device, const DevSeen& seen) {
  const bool queued = now.queued.count(device) > 0;
  if (queued != seen.queued) return false;
  const auto found = now.by_device.find(device);
  const bool present = found != now.by_device.end();
  if (present != seen.present) return false;
  if (!present) return true;
  if (found->second.scope != seen.scope) return false;
  return CanonicalJson(found->second.value) == CanonicalJson(seen.value);
}

bool DevGuardedPut(const std::string& device, const DevRecord& record, const DevSeen& seen, std::string* out) {
  try {
    Json args = DevPutCommand(device, record);
    args.Set("seen", DevSeenJson(seen));
    *out = CanonicalJson(args);
    return true;
  } catch (...) {
    return false;
  }
}

std::string DevGuardRefusal(const Json& args, const Json& ops, const std::string& self, const State& confirmed, const std::vector<Replica::Pending>& waiting) {
  const Json* seen_json = args.Get("seen");
  if (!seen_json || !DevOpsAllowed(ops, self)) return std::string();
  DevSeen seen;
  if (!ReadDevSeen(*seen_json, &seen)) return "BAD_ARGS";
  DevRecords now;
  if (!ReadDevRecords(CanonicalJson(DevRecordsAnswer(confirmed, waiting)), &now)) return "BAD_ARGS";
  if (!DevWriteStillCurrent(now, self, seen)) return "STALE_RECORD";
  return std::string();
}

bool DevOpsAllowed(const Json& ops, const std::string& self) {
  if (!ops.is_array() || ops.items().size() != 1 || !DevIdOk(self)) return false;
  const Json& op = ops.items()[0];
  if (!op.is_object() || op.members().size() != 5) return false;
  if (Str(op, "op") != "collection.put" || Str(op, "collection") != "settings" || Str(op, "scope") != "all") return false;
  if (Str(op, "key") != DevRecordKey(self)) return false;
  const Json* value = op.Get("value");
  return value && ReadDevRecord(*value).kind == DevRead::Kind::kLive;
}

std::optional<DevRecord> WantedDevRecord(const DevIdentity& self, const std::set<std::string>& switches, const std::optional<DevRead>& in_vault) {
  if (in_vault && in_vault->kind == DevRead::Kind::kUnknownVersion) return std::nullopt;  // a later format: never overwritten
  const bool live = in_vault && in_vault->kind == DevRead::Kind::kLive;
  // A computer that never opted in writes nothing, and no row of this computer's says there is nothing to correct. A broken row is not "its record": it is ignored, not written over,
  // while no switch is on here.
  if (switches.empty() && !live) return std::nullopt;
  DevRecord wanted;
  wanted.os = self.os;
  wanted.name = self.name;
  wanted.cfg = kDevConfigLevel;
  wanted.on.assign(switches.begin(), switches.end());  // a std::set is sorted and distinct
  if (!DevRecordProblem(wanted).empty()) return std::nullopt;
  if (live && in_vault->record == wanted) return std::nullopt;
  return wanted;
}

}  // namespace crescent::sync
