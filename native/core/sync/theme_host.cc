// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/theme_host.h"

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

std::string FormatThemeMarker(const ThemeMarker& marker) { return marker.folder + " " + std::to_string(marker.generation) + "\n"; }

std::optional<ThemeMarker> ParseThemeMarker(std::string_view text) {
  if (!text.empty() && text.back() == '\n') text.remove_suffix(1);
  if (text.size() < kMarkerIdChars + 2 || text.size() > kMarkerIdChars + 16 || text[kMarkerIdChars] != ' ') return std::nullopt;
  ThemeMarker marker;
  marker.folder = std::string(text.substr(0, kMarkerIdChars));
  if (!IsMarkerId(marker.folder)) return std::nullopt;
  for (const char c : text.substr(kMarkerIdChars + 1)) {
    if (c < '0' || c > '9') return std::nullopt;
    marker.generation = marker.generation * 10 + (c - '0');
  }
  return marker;
}

std::string WriteThemeMemory(const ThemeMemory& memory) {
  try {
    Json themes = Json::MakeObject();
    for (const auto& [id, entry] : memory.base) {
      Json theme = Json::MakeObject();
      theme.Set("hash", entry.hash);
      theme.Set("noDelete", entry.no_delete);
      theme.Set("sent", entry.sent);
      theme.Set("sentOver", entry.sent_over);
      theme.Set("sentSeq", entry.sent_seq);
      theme.Set("sentBytes", entry.sent_bytes);
      theme.Set("onlySent", entry.only_sent);
      theme.Set("massHeld", entry.mass_held);
      themes.Set(id, std::move(theme));
    }
    Json confirmed = Json::MakeArray();
    for (const std::string& id : memory.confirmed) confirmed.Push(id);
    Json marker = Json::MakeObject();
    marker.Set("folder", memory.marker.folder);
    marker.Set("generation", memory.marker.generation);
    Json taking = Json::MakeObject();
    for (const auto& [id, take] : memory.taking) {
      Json theme = Json::MakeObject();
      theme.Set("from", take.from);
      theme.Set("to", take.to);
      theme.Set("backup", take.backup);
      taking.Set(id, std::move(theme));
    }
    Json file = Json::MakeObject();
    file.Set("v", kMemoryVersion);
    file.Set("on", memory.on);
    file.Set("vault", memory.vault);
    file.Set("device", memory.device);
    file.Set("configFolder", memory.config_folder);
    file.Set("marker", std::move(marker));
    file.Set("themes", std::move(themes));
    file.Set("confirmed", std::move(confirmed));
    file.Set("taking", std::move(taking));
    return CanonicalJson(file);
  } catch (...) {
    return {};
  }
}

bool ReadThemeMemory(std::string_view text, ThemeMemory* memory) {
  *memory = ThemeMemory();
  try {
    ParseOptions options;
    options.strict_keys = false;
    const Json file = ParseJson(std::string(text), options);
    ThemeMemory read;
    int64_t version = 0;
    if (!file.is_object() || !Number(file, "v", &version) || version != kMemoryVersion) return false;
    const Json* marker = file.Get("marker");
    const Json* themes = file.Get("themes");
    const Json* confirmed = file.Get("confirmed");
    const Json* taking = file.Get("taking");
    if (!Flag(file, "on", &read.on) || !Text(file, "vault", &read.vault) || !Text(file, "device", &read.device) ||
        !Text(file, "configFolder", &read.config_folder) || !marker || !marker->is_object() || !themes || !themes->is_object() || !confirmed ||
        !confirmed->is_array() || !taking || !taking->is_object() || !Text(*marker, "folder", &read.marker.folder) || !Number(*marker, "generation", &read.marker.generation)) {
      return false;
    }
    for (const auto& [id, theme] : themes->members()) {
      ThemeBaseEntry entry;
      if (!theme.is_object() || !Text(theme, "hash", &entry.hash) || !Flag(theme, "noDelete", &entry.no_delete) || !Text(theme, "sent", &entry.sent) ||
          !Text(theme, "sentOver", &entry.sent_over) || !Number(theme, "sentSeq", &entry.sent_seq) || !Number(theme, "sentBytes", &entry.sent_bytes) ||
          !Flag(theme, "onlySent", &entry.only_sent) || !Flag(theme, "massHeld", &entry.mass_held)) {
        return false;  // half a memory could delete what the other half would have kept
      }
      read.base[id] = std::move(entry);
    }
    for (const Json& id : confirmed->items()) {
      if (!id.is_string()) return false;
      read.confirmed.insert(id.as_string());
    }
    for (const auto& [id, theme] : taking->members()) {
      ThemeTaking take;
      if (!theme.is_object() || !Text(theme, "from", &take.from) || !Text(theme, "to", &take.to) || !Text(theme, "backup", &take.backup)) return false;
      read.taking[id] = std::move(take);
    }
    *memory = std::move(read);
    return true;
  } catch (...) {
    return false;
  }
}

bool ThemeMemoryNeedsSaving(const ThemeMemory& saved, const ThemeMemory& now) {
  ThemeMemory compared = now;
  for (auto& [id, entry] : compared.base) {
    const auto was = saved.base.find(id);
    if (was != saved.base.end() && entry.sent_bytes > was->second.sent_bytes) entry.sent_bytes = was->second.sent_bytes;
  }
  return !(compared == saved);
}

bool ThemeBaseMoved(const ThemeBase& before, const ThemeBase& after) {
  if (before.size() != after.size()) return true;
  for (const auto& [id, entry] : before) {
    const auto now = after.find(id);
    if (now == after.end() || now->second.hash != entry.hash || now->second.no_delete != entry.no_delete) return true;
  }
  return false;
}

bool BindThemeMemory(ThemeMemory* memory, const std::string& vault, const std::string& device, const std::string& config_folder) {
  const ThemeMemory before = *memory;
  if (memory->vault != vault || memory->device != device || memory->config_folder != config_folder) {
    // A half-replaced folder is still half replaced under another Hub; under another config folder it is not this one.
    std::map<std::string, ThemeTaking> taking;
    if (memory->config_folder == config_folder) taking = std::move(memory->taking);
    *memory = ThemeMemory();
    memory->taking = std::move(taking);
    memory->vault = vault;
    memory->device = device;
    memory->config_folder = config_folder;
  }
  if (!memory->on) {
    HoldThemeDeletions(&memory->base);
    memory->confirmed.clear();
    memory->on = true;
  }
  return !(*memory == before);
}

bool TurnOffThemeMemory(ThemeMemory* memory) {
  if (!memory->on && memory->confirmed.empty()) return false;
  memory->on = false;
  memory->confirmed.clear();
  return true;
}

void ConfirmThemeDeletions(ThemeMemory* memory, const std::vector<std::string>& ids) { memory->confirmed.insert(ids.begin(), ids.end()); }

void RefuseThemeDeletions(ThemeMemory* memory) {
  HoldThemeDeletions(&memory->base);
  memory->confirmed.clear();
}

bool ThemesFolderChanged(const ThemeMemory& memory, const std::optional<ThemeMarker>& found) {
  if (memory.base.empty()) return false;
  return !found || found->folder != memory.marker.folder || found->generation < memory.marker.generation;
}

ThemeMarker NextThemeMarker(const ThemeMemory& memory, const std::optional<ThemeMarker>& found, const std::string& fresh_id) {
  ThemeMarker next;
  next.folder = found ? found->folder : fresh_id;
  int64_t generation = found ? found->generation : 0;
  if (memory.marker.folder == next.folder) generation = std::max(generation, memory.marker.generation);
  next.generation = generation + 1;
  return next;
}

ThemePass PlanThemePass(const crescent_crypto* crypto, ThemeSyncInput input, const std::optional<ThemeMarker>& found, const std::string& fresh_id,
                        ThemeMemory* memory) {
  ThemePass pass;
  // A themes folder that cannot be used says nothing about its marker.
  pass.folder_changed = input.themes != ThemesDir::kUnusable && ThemesFolderChanged(*memory, found);
  input.base = memory->base;
  input.themes_folder_changed = pass.folder_changed;
  if (pass.folder_changed) memory->confirmed.clear();
  input.confirm_mass_delete = memory->confirmed;
  pass.steps = PlanThemeSync(crypto, input);
  if (pass.folder_changed) {
    memory->base.clear();
    // The found folder's own marker is taken over; a folder without one gets a new id (and gets the file with the same write).
    memory->marker = input.themes == ThemesDir::kReady ? NextThemeMarker(*memory, found, fresh_id) : ThemeMarker();
  }
  // A yes lasts only while the theme's step still deletes. (A plan with no steps says nothing either way.)
  if (!pass.steps.empty()) {
    std::set<std::string> still;
    for (const ThemeStep& step : pass.steps) {
      if (step.action == ThemeStep::Action::kTombstone && memory->confirmed.count(step.id)) still.insert(step.id);
    }
    memory->confirmed = std::move(still);
  }
  return pass;
}

void FinishThemePassStep(const ThemeStep& step, ThemeMemory* memory) {
  FinishThemeStep(step, &memory->base);
  if (step.action == ThemeStep::Action::kTombstone) memory->confirmed.erase(step.id);
}

std::set<std::string> ThemeQuietTime::Apply(std::map<std::string, ThemeFolder>* folders, const std::set<std::string>& known, int64_t now_ms) {
  std::set<std::string> recent;
  for (auto& [id, folder] : *folders) {
    auto [found, added] = seen_.try_emplace(id);
    Seen& seen = found->second;
    if (added || seen.gone || seen.held != folder.held || seen.loads != folder.loads || !(seen.content == folder.content)) {
      seen = Seen{false, folder.held, folder.loads, folder.content, now_ms};
    }
    if (!folder.held && now_ms - seen.since < kThemeQuietMillis) {
      folder.held = true;
      recent.insert(id);
    }
  }
  for (const std::string& id : known) {
    if (!folders->count(id)) seen_.try_emplace(id);  // remembered and not here from the first look on
  }
  for (auto it = seen_.begin(); it != seen_.end();) {
    const std::string& id = it->first;
    Seen& seen = it->second;
    const auto folder = folders->find(id);
    if (folder != folders->end() && !(folder->second.gone)) {
      ++it;
      continue;
    }
    if (!seen.gone) seen = Seen{true, false, true, ThemeContent(), now_ms};
    if (now_ms - seen.since < kThemeQuietMillis) {
      ThemeFolder gone;
      gone.gone = true;
      (*folders)[id] = gone;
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

void ThemeQuietTime::Wrote(const std::string& id, const ThemeContent& content, int64_t now_ms) {
  seen_[id] = Seen{false, false, true, content, now_ms - kThemeQuietMillis};
}

void ThemeQuietTime::Removed(const std::string& id) { seen_.erase(id); }

std::optional<int64_t> ThemeQuietTime::NextDue(int64_t now_ms) const {
  std::optional<int64_t> due;
  for (const auto& [id, seen] : seen_) {
    const int64_t left = seen.since + kThemeQuietMillis - now_ms;
    if (!seen.held && left > 0 && (!due || left < *due)) due = left;
  }
  return due;
}

bool ThemeRetries::May(const std::string& id, const std::string& what, int64_t now_ms) const {
  const auto found = failed_.find(id);
  return found == failed_.end() || found->second.what != what || now_ms >= found->second.at;
}

void ThemeRetries::Failed(const std::string& id, const std::string& what, int64_t now_ms) {
  Failure& failure = failed_[id];
  failure.wait = failure.what == what && failure.wait ? std::min(failure.wait * 2, kThemeLongestRetryMillis) : kThemeFirstRetryMillis;
  failure.what = what;
  failure.at = now_ms + failure.wait;
}

void ThemeRetries::Done(const std::string& id) { failed_.erase(id); }

void ThemeRetries::Keep(const std::set<std::string>& ids) {
  std::erase_if(failed_, [&ids](const auto& entry) { return !ids.count(entry.first); });
}

std::optional<int64_t> ThemeRetries::NextDue(int64_t now_ms) const {
  std::optional<int64_t> due;
  for (const auto& [id, failure] : failed_) {
    const int64_t left = failure.at - now_ms;
    if (left > 0 && (!due || left < *due)) due = left;
  }
  return due;
}

std::string AskReplicaForThemes(const std::function<std::string(const std::string&, const std::string&)>& call, const std::string& action,
                                const std::string& args) {
  std::string answer = call(action, args);
  bool send = action == "command";
  if (action == "status") {
    try {
      ParseOptions options;
      options.strict_keys = false;
      const Json status = ParseJson(answer, options);
      const Json* core = status.Get("core");
      int64_t waiting = 0;
      send = core && core->is_object() && Number(*core, "pending", &waiting) && waiting > 0;
    } catch (...) {
    }
  }
  if (send) call("sync", "{}");
  return answer;
}

void NoteThemeStanding(const ThemeStep& step, bool recent, bool done, const ThemeStandings& before, ThemeStandings* now) {
  if (recent) {
    if (const auto was = before.find(step.id); was != before.end()) (*now)[step.id] = was->second;
    return;
  }
  const bool synced = step.synced && done;
  if (synced || !step.reason.empty()) (*now)[step.id] = ThemeStanding{step.id, synced, step.reason};
}

std::vector<std::string> ThemesAwaitingDeletion(const ThemeStandings& standings) {
  std::vector<std::string> ids;
  for (const auto& [id, standing] : standings) {
    if (standing.reason == "MASS_DELETE_HELD") ids.push_back(id);
  }
  return ids;
}

std::string ThemeReasonText(std::string_view reason, std::string_view id) {
  const std::string name(id);
  const std::string quoted = "\xE2\x80\x9C" + name + "\xE2\x80\x9D";
  if (reason == "DIFFERENT_THEME") return "Another computer has a different theme in " + quoted + ". Rename one folder to sync both.";
  if (reason == "DELETED_ELSEWHERE") return quoted + " was deleted on another computer. It stays here; change it to sync it again.";
  if (reason == "BAD_RECORD") return "The synced copy of " + quoted + " can't be read. Change the theme here to replace it.";
  if (reason == "CANNOT_WRITE") return "Crescent can't change " + quoted + " on this computer. Check that your themes folder can be written to.";
  if (reason == "VAULT_FULL") return quoted + " can't be sent: your synced data has no room left for it.";
  if (reason == "TOO_MANY_FOLDERS") return quoted + " isn't on this computer: its themes folder is full (" + std::to_string(kMaxThemeFolders) + " themes).";
  if (reason == "TOO_LARGE") return quoted + " is too large to sync (" + std::to_string(kMaxThemePayloadBytes / 1024) + " KB at most).";
  return {};
}

}  // namespace crescent::sync
