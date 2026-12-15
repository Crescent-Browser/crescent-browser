// Copyright 2026 Crescent Authors. MIT License.
// What a computer keeps and decides around the record plan (see record_host.h). Lifted from theme_host.cc: everything that does not know what a theme is.
#include "native/core/sync/record_host.h"

#include <algorithm>
#include <cctype>
#include <utility>

#include "native/core/sync/json.h"

namespace crescent::sync {

namespace {

constexpr int64_t kMemoryVersion = 1;
constexpr size_t kMarkerIdChars = 32;

bool IsMarkerId(std::string_view id) {
  return id.size() == kMarkerIdChars && std::all_of(id.begin(), id.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

// Typed reads that say when a member is missing or of another kind.
bool Text(const Json& object, const char* key, std::string* out) {
  const Json* value = object.Get(key);
  if (!value || !value->is_string()) return false;
  *out = value->as_string();
  return true;
}
bool Flag(const Json& object, const char* key, bool* out) {
  const Json* value = object.Get(key);
  if (!value || !value->is_bool()) return false;
  *out = value->as_bool();
  return true;
}
bool Number(const Json& object, const char* key, int64_t* out) {
  const Json* value = object.Get(key);
  if (!value || !value->is_int()) return false;
  *out = value->as_int();
  return true;
}

}  // namespace

std::string FormatRecordMarker(const RecordMarker& marker) { return marker.folder + " " + std::to_string(marker.generation) + "\n"; }

std::optional<RecordMarker> ParseRecordMarker(std::string_view text) {
  if (!text.empty() && text.back() == '\n') text.remove_suffix(1);
  if (text.size() < kMarkerIdChars + 2 || text.size() > kMarkerIdChars + 16 || text[kMarkerIdChars] != ' ') return std::nullopt;
  RecordMarker marker;
  marker.folder = std::string(text.substr(0, kMarkerIdChars));
  if (!IsMarkerId(marker.folder)) return std::nullopt;
  for (const char c : text.substr(kMarkerIdChars + 1)) {
    if (c < '0' || c > '9') return std::nullopt;
    marker.generation = marker.generation * 10 + (c - '0');
  }
  return marker;
}

std::string WriteRecordMemory(const RecordKind& kind, const RecordMemory& memory) {
  try {
    Json entries = Json::MakeObject();
    for (const auto& [id, entry] : memory.base) {
      Json one = Json::MakeObject();
      one.Set("hash", entry.hash);
      one.Set("noDelete", entry.no_delete);
      one.Set("sent", entry.sent);
      one.Set("sentOver", entry.sent_over);
      one.Set("sentSeq", entry.sent_seq);
      one.Set("sentBytes", entry.sent_bytes);
      one.Set("onlySent", entry.only_sent);
      one.Set("massHeld", entry.mass_held);
      entries.Set(id, std::move(one));
    }
    Json confirmed = Json::MakeArray();
    for (const std::string& id : memory.confirmed) confirmed.Push(id);
    Json marker = Json::MakeObject();
    marker.Set("folder", memory.marker.folder);
    marker.Set("generation", memory.marker.generation);
    Json taking = Json::MakeObject();
    for (const auto& [id, take] : memory.taking) {
      Json one = Json::MakeObject();
      one.Set("from", take.from);
      one.Set("to", take.to);
      one.Set("backup", take.backup);
      taking.Set(id, std::move(one));
    }
    Json file = Json::MakeObject();
    file.Set("v", kMemoryVersion);
    file.Set("on", memory.on);
    file.Set("vault", memory.vault);
    file.Set("device", memory.device);
    file.Set("configFolder", memory.config_folder);
    file.Set("marker", std::move(marker));
    file.Set(kind.memory_key, std::move(entries));
    file.Set("confirmed", std::move(confirmed));
    file.Set("taking", std::move(taking));
    return CanonicalJson(file);
  } catch (...) {
    return {};
  }
}

bool ReadRecordMemory(const RecordKind& kind, std::string_view text, RecordMemory* memory) {
  *memory = RecordMemory();
  try {
    ParseOptions options;
    options.strict_keys = false;
    const Json file = ParseJson(std::string(text), options);
    RecordMemory read;
    int64_t version = 0;
    if (!file.is_object() || !Number(file, "v", &version) || version != kMemoryVersion) return false;
    const Json* marker = file.Get("marker");
    const Json* entries = file.Get(kind.memory_key);
    const Json* confirmed = file.Get("confirmed");
    const Json* taking = file.Get("taking");
    if (!Flag(file, "on", &read.on) || !Text(file, "vault", &read.vault) || !Text(file, "device", &read.device) ||
        !Text(file, "configFolder", &read.config_folder) || !marker || !marker->is_object() || !entries || !entries->is_object() || !confirmed ||
        !confirmed->is_array() || !taking || !taking->is_object() || !Text(*marker, "folder", &read.marker.folder) || !Number(*marker, "generation", &read.marker.generation)) {
      return false;
    }
    for (const auto& [id, one] : entries->members()) {
      RecordBaseEntry entry;
      if (!one.is_object() || !Text(one, "hash", &entry.hash) || !Flag(one, "noDelete", &entry.no_delete) || !Text(one, "sent", &entry.sent) ||
          !Text(one, "sentOver", &entry.sent_over) || !Number(one, "sentSeq", &entry.sent_seq) || !Number(one, "sentBytes", &entry.sent_bytes) ||
          !Flag(one, "onlySent", &entry.only_sent) || !Flag(one, "massHeld", &entry.mass_held)) {
        return false;  // half a memory could delete what the other half would have kept
      }
      read.base[id] = std::move(entry);
    }
    for (const Json& id : confirmed->items()) {
      if (!id.is_string()) return false;
      read.confirmed.insert(id.as_string());
    }
    for (const auto& [id, one] : taking->members()) {
      RecordTaking take;
      if (!one.is_object() || !Text(one, "from", &take.from) || !Text(one, "to", &take.to) || !Text(one, "backup", &take.backup)) return false;
      read.taking[id] = std::move(take);
    }
    *memory = std::move(read);
    return true;
  } catch (...) {
    return false;
  }
}

bool RecordMemoryNeedsSaving(const RecordMemory& saved, const RecordMemory& now) {
  RecordMemory compared = now;
  for (auto& [id, entry] : compared.base) {
    const auto was = saved.base.find(id);
    if (was != saved.base.end() && entry.sent_bytes > was->second.sent_bytes) entry.sent_bytes = was->second.sent_bytes;
  }
  return !(compared == saved);
}

bool RecordBaseMoved(const RecordBase& before, const RecordBase& after) {
  if (before.size() != after.size()) return true;
  for (const auto& [id, entry] : before) {
    const auto now = after.find(id);
    if (now == after.end() || now->second.hash != entry.hash || now->second.no_delete != entry.no_delete) return true;
  }
  return false;
}

bool BindRecordMemory(RecordMemory* memory, const std::string& vault, const std::string& device, const std::string& config_folder) {
  const RecordMemory before = *memory;
  if (memory->vault != vault || memory->device != device || memory->config_folder != config_folder) {
    // A half-replaced folder is still half replaced under another Hub; under another config folder it is not this one.
    std::map<std::string, RecordTaking> taking;
    if (memory->config_folder == config_folder) taking = std::move(memory->taking);
    *memory = RecordMemory();
    memory->taking = std::move(taking);
    memory->vault = vault;
    memory->device = device;
    memory->config_folder = config_folder;
  }
  if (!memory->on) {
    HoldRecordDeletions(&memory->base);
    memory->confirmed.clear();
    memory->on = true;
  }
  return !(*memory == before);
}

bool TurnOffRecordMemory(RecordMemory* memory) {
  if (!memory->on && memory->confirmed.empty()) return false;
  memory->on = false;
  memory->confirmed.clear();
  return true;
}

void ConfirmRecordDeletions(RecordMemory* memory, const std::vector<std::string>& ids) { memory->confirmed.insert(ids.begin(), ids.end()); }

void RefuseRecordDeletions(RecordMemory* memory) {
  HoldRecordDeletions(&memory->base);
  memory->confirmed.clear();
}

bool RecordFolderChanged(const RecordMemory& memory, const std::optional<RecordMarker>& found) {
  if (memory.base.empty()) return false;
  return !found || found->folder != memory.marker.folder || found->generation < memory.marker.generation;
}

RecordMarker NextRecordMarker(const RecordMemory& memory, const std::optional<RecordMarker>& found, const std::string& fresh_id) {
  RecordMarker next;
  next.folder = found ? found->folder : fresh_id;
  int64_t generation = found ? found->generation : 0;
  if (memory.marker.folder == next.folder) generation = std::max(generation, memory.marker.generation);
  next.generation = generation + 1;
  return next;
}

RecordPass PlanRecordPass(const RecordKind& kind, const crescent_crypto* crypto, RecordSyncInput input, const std::optional<RecordMarker>& found,
                          const std::string& fresh_id, RecordMemory* memory) {
  RecordPass pass;
  // A folder that cannot be used says nothing about its marker.
  pass.folder_changed = input.place != RecordPlace::kUnusable && RecordFolderChanged(*memory, found);
  input.base = memory->base;
  input.place_changed = pass.folder_changed;
  if (pass.folder_changed) memory->confirmed.clear();
  input.confirm_mass_delete = memory->confirmed;
  pass.steps = PlanRecordSync(kind, crypto, input);
  if (pass.folder_changed) {
    memory->base.clear();
    // The found folder's own marker is taken over; a folder without one gets a new id (and gets the file with the same write).
    memory->marker = input.place == RecordPlace::kReady ? NextRecordMarker(*memory, found, fresh_id) : RecordMarker();
  }
  // A yes lasts only while the entry's step still deletes. (A plan with no steps says nothing either way.)
  if (!pass.steps.empty()) {
    std::set<std::string> still;
    for (const RecordStep& step : pass.steps) {
      if (step.action == RecordStep::Action::kTombstone && memory->confirmed.count(step.id)) still.insert(step.id);
    }
    memory->confirmed = std::move(still);
  }
  return pass;
}

void FinishRecordPassStep(const RecordStep& step, RecordMemory* memory) {
  FinishRecordStep(step, &memory->base);
  if (step.action == RecordStep::Action::kTombstone) memory->confirmed.erase(step.id);
}

std::set<std::string> RecordQuietTime::Apply(std::map<std::string, RecordEntry>* entries, const std::set<std::string>& known, int64_t now_ms) {
  std::set<std::string> recent;
  for (auto& [id, entry] : *entries) {
    auto [found, added] = seen_.try_emplace(id);
    Seen& seen = found->second;
    if (added || seen.gone || seen.held != entry.held || seen.loads != entry.loads || !(seen.payload == entry.payload)) {
      seen = Seen{false, entry.held, entry.loads, entry.payload, now_ms};
    }
    if (!entry.held && now_ms - seen.since < kRecordQuietMillis) {
      entry.held = true;
      recent.insert(id);
    }
  }
  for (const std::string& id : known) {
    if (!entries->count(id)) seen_.try_emplace(id);  // remembered and not here from the first look on
  }
  for (auto it = seen_.begin(); it != seen_.end();) {
    const std::string& id = it->first;
    Seen& seen = it->second;
    const auto entry = entries->find(id);
    if (entry != entries->end() && !(entry->second.gone)) {
      ++it;
      continue;
    }
    if (!seen.gone) seen = Seen{true, false, true, std::string(), now_ms};
    if (now_ms - seen.since < kRecordQuietMillis) {
      RecordEntry gone;
      gone.gone = true;
      (*entries)[id] = gone;
      recent.insert(id);
      ++it;
    } else if (known.count(id)) {
      ++it;  // stays gone for as long as it is remembered
    } else {
      it = seen_.erase(it);
    }
  }
  return recent;
}

void RecordQuietTime::Wrote(const std::string& id, const std::string& payload, int64_t now_ms) {
  seen_[id] = Seen{false, false, true, payload, now_ms - kRecordQuietMillis};
}

void RecordQuietTime::Removed(const std::string& id) { seen_.erase(id); }

std::optional<int64_t> RecordQuietTime::NextDue(int64_t now_ms) const {
  std::optional<int64_t> due;
  for (const auto& [id, seen] : seen_) {
    const int64_t left = seen.since + kRecordQuietMillis - now_ms;
    if (!seen.held && left > 0 && (!due || left < *due)) due = left;
  }
  return due;
}

bool RecordRetries::May(const std::string& id, const std::string& what, int64_t now_ms) const {
  const auto found = failed_.find(id);
  return found == failed_.end() || found->second.what != what || now_ms >= found->second.at;
}

void RecordRetries::Failed(const std::string& id, const std::string& what, int64_t now_ms) {
  Failure& failure = failed_[id];
  failure.wait = failure.what == what && failure.wait ? std::min(failure.wait * 2, kRecordLongestRetryMillis) : kRecordFirstRetryMillis;
  failure.what = what;
  failure.at = now_ms + failure.wait;
}

void RecordRetries::Done(const std::string& id) { failed_.erase(id); }

void RecordRetries::Keep(const std::set<std::string>& ids) {
  std::erase_if(failed_, [&ids](const auto& entry) { return !ids.count(entry.first); });
}

std::optional<int64_t> RecordRetries::NextDue(int64_t now_ms) const {
  std::optional<int64_t> due;
  for (const auto& [id, failure] : failed_) {
    const int64_t left = failure.at - now_ms;
    if (left > 0 && (!due || left < *due)) due = left;
  }
  return due;
}

std::string AskReplicaForRecords(const std::function<std::string(const std::string&, const std::string&)>& call, const std::string& action, const std::string& args) {
  if (action == "flush") {
    // What waits in the replica's queue (a change that could not go while the Hub was down) is sent, to the vault `args` names and to no other: the replica refuses with
    // WRONG_VAULT. Asked only by a pass that is bound to its party and judged to run; with nothing waiting nothing is sent.
    bool waiting = false;
    try {
      ParseOptions options;
      options.strict_keys = false;
      const Json status = ParseJson(call("status", "{}"), options);
      const Json* core = status.Get("core");
      int64_t pending = 0;
      waiting = core && core->is_object() && Number(*core, "pending", &pending) && pending > 0;
    } catch (...) {
    }
    return waiting ? call("sync", args) : std::string("{\"ok\":true}");
  }
  std::string answer = call(action, args);
  // Only a command the replica accepted is sent on. A question (status, records) and a refusal (WRONG_VAULT, NOT_LINKED, ...) must
  // never deliver what is already queued: that queue may hold a deletion planned for another account's vault.
  bool send = false;
  std::string sync_args = "{}";
  if (action == "command") {
    try {
      ParseOptions options;
      options.strict_keys = false;
      const Json result = ParseJson(answer, options);
      const Json* ok = result.Get("ok");
      send = ok && ok->is_bool() && ok->as_bool();
      // Sent for the vault the command was pinned to, which the replica has just accepted it for: that also releases what an earlier build queued without a pin.
      const Json given = ParseJson(args, options);
      if (const Json* vault = given.Get("vault"); vault && vault->is_string() && !vault->as_string().empty()) {
        Json pinned = Json::MakeObject();
        pinned.Set("vault", vault->as_string());
        sync_args = CanonicalJson(pinned);
      }
    } catch (...) {
    }
  }
  if (send) call("sync", sync_args);
  return answer;
}

void NoteRecordStanding(const std::string& id, bool step_synced, const std::string& reason, bool recent, bool done, const RecordStandings& before, RecordStandings* now) {
  if (recent) {
    if (const auto was = before.find(id); was != before.end()) (*now)[id] = was->second;
    return;
  }
  const bool synced = step_synced && done;
  if (synced || !reason.empty()) (*now)[id] = RecordStanding{id, synced, reason};
}

std::vector<std::string> RecordsAwaitingDeletion(const RecordStandings& standings) {
  std::vector<std::string> ids;
  for (const auto& [id, standing] : standings) {
    if (standing.reason == "MASS_DELETE_HELD") ids.push_back(id);
  }
  return ids;
}

}  // namespace crescent::sync
