// Copyright 2026 Crescent Authors. MIT License.
// The theme kind of the record engine (see theme_sync.h, record_sync.h and SPEC 6.11): what a theme's payload holds, which themes may travel, and every name of
// theme_sync.h as a thin call into the engine.
#include "native/core/sync/theme_sync.h"

#include <algorithm>
#include <utility>

#include "native/core/config/theme_files.h"
#include "native/core/sync/bytes.h"

namespace crescent::sync {

namespace {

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

bool IsText(const std::optional<std::string>& file) { return !file || (file->find('\0') == std::string::npos && ValidUtf8(*file)); }

bool ThemeIdOk(std::string_view id) { return SyncableThemeId(id); }

// Why a payload that is received cannot be a theme: "BAD_PAYLOAD" when it is not the canonical JSON of exactly the known members, else what the content is refused for.
std::string ThemePayloadProblem(std::string_view payload) {
  ThemeContent content;
  if (!ReadPayload(std::string(payload), &content)) return "BAD_PAYLOAD";
  return ThemeContentProblem(content);
}

// The payload the engine plans with: the content's when it is text, and empty (no payload, no hash) when it is not.
std::string PayloadOf(const ThemeContent& content) { return IsText(content.colors) && IsText(content.toml) ? ThemePayload(content) : std::string(); }

ThemeRecord ToThemeRecord(const Record& record) {
  ThemeRecord out;
  out.kind = record.kind;
  out.hash = record.hash;
  out.bytes = record.bytes;
  out.problem = record.problem;
  out.parts = record.parts;
  out.row_bytes = record.row_bytes;
  out.queued = record.queued;
  out.seq = record.seq;
  if (record.kind == Record::Kind::kLive) ReadPayload(record.payload, &out.content);
  return out;
}

Record ToRecord(const ThemeRecord& record) {
  Record out;
  out.kind = record.kind;
  out.hash = record.hash;
  out.bytes = record.bytes;
  out.problem = record.problem;
  out.parts = record.parts;
  out.row_bytes = record.row_bytes;
  out.queued = record.queued;
  out.seq = record.seq;
  if (record.kind == Record::Kind::kLive) out.payload = PayloadOf(record.content);
  return out;
}

}  // namespace

const RecordKind& ThemeRecordKind() {
  static const RecordKind kind = {
      "settings",         // collection
      kThemeKeyPrefix,    // prefix
      "theme-sync",       // actor
      "themes",           // the base's member in the saved memory
      kThemeRecordVersion,
      kMaxThemePayloadBytes,
      kThemePartChars,
      kMaxThemeParts,
      kMaxSyncedThemes,
      kMaxSyncedThemeBytes,
      kMaxThemeFolders,
      ThemeIdOk,
      ThemePayloadProblem,
  };
  return kind;
}

bool SyncableThemeId(std::string_view id) { return config::IsThemeId(id) && !config::IsReservedThemeId(id); }

std::string ThemePayload(const ThemeContent& content) {
  Json object = Json::MakeObject();
  if (content.colors) object.Set("colors", *content.colors);
  if (content.light) object.Set("light", true);
  if (content.toml) object.Set("toml", *content.toml);
  return CanonicalJson(object);
}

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
  return RecordHash(crypto, ThemePayload(content));
}

std::optional<ThemeKey> ParseThemeKey(std::string_view key) { return ParseRecordKey(ThemeRecordKind(), key); }

std::map<std::string, ThemeRecord> ThemeRecordsFrom(const Crypto& crypto, const Json& records) {
  std::map<std::string, ThemeRecord> out;
  for (const auto& [id, record] : RecordsFrom(ThemeRecordKind(), crypto, records)) out[id] = ToThemeRecord(record);
  return out;
}

Json ThemeRecordsAnswer(const State& confirmed, const std::vector<Replica::Pending>& waiting) { return RecordsAnswer(ThemeRecordKind(), confirmed, waiting); }

bool ReadThemeRecords(const crescent_crypto* crypto, const std::string& answer, ThemeSyncInput* input) {
  input->records.clear();
  RecordSyncInput read;
  if (!ReadRecords(ThemeRecordKind(), crypto, answer, &read)) return false;
  for (const auto& [id, record] : read.records) input->records[id] = ToThemeRecord(record);
  input->state_bytes = read.state_bytes;
  input->state_budget = read.state_budget;
  return true;
}

Json ThemePutCommand(const Crypto& crypto, const std::string& id, const ThemeContent& content, const std::set<int>& present) {
  if (!SyncableThemeId(id) || !ThemeContentProblem(content).empty()) throw ProtocolError("BAD_THEME", "this theme cannot be sent");
  return RecordPutCommand(ThemeRecordKind(), crypto, id, ThemePayload(content), present);
}

Json ThemeDeleteCommand(const std::string& id, const std::string& deleted, const std::set<int>& present) {
  try {
    return RecordDeleteCommand(ThemeRecordKind(), id, deleted, present);
  } catch (const ProtocolError&) {
    throw ProtocolError("BAD_THEME", "this theme cannot be deleted");
  }
}

bool ThemeOpsAllowed(const Json& ops) { return RecordOpsAllowed(ThemeRecordKind(), ops); }

void HoldThemeDeletions(ThemeBase* base) { HoldRecordDeletions(base); }

std::optional<RecordSyncInput> ThemeRecordInput(const ThemeSyncInput& input) {
  try {
    RecordSyncInput out;
    out.place = input.themes;
    // What the plan does with a folder: nothing at all unless the themes folder is ready, and for one that is held only that it is there.
    if (input.themes == ThemesDir::kReady) {
      for (const auto& [id, folder] : input.folders) {
        RecordEntry entry;
        entry.held = folder.held;
        entry.loads = folder.loads;
        entry.gone = folder.gone;
        entry.unlooked = folder.unlooked;
        if (!(folder.held || folder.gone || folder.unlooked) && SyncableThemeId(id)) {
          entry.payload = PayloadOf(folder.content);
          entry.problem = ThemeContentProblem(folder.content);
        }
        out.entries[id] = std::move(entry);
      }
    }
    for (const auto& [id, record] : input.records) out.records[id] = ToRecord(record);
    out.base = input.base;
    out.place_changed = input.themes_folder_changed;
    out.confirm_mass_delete = input.confirm_mass_delete;
    out.state_bytes = input.state_bytes;
    out.state_budget = input.state_budget;
    return out;
  } catch (...) {
    return std::nullopt;
  }
}

std::vector<ThemeStep> ThemeStepsFrom(const std::vector<RecordStep>& steps, const ThemeSyncInput& input) {
  std::vector<ThemeStep> out;
  out.reserve(steps.size());
  for (const RecordStep& step : steps) {
    ThemeStep made;
    made.id = step.id;
    made.action = step.action;
    made.synced = step.synced;
    made.reason = step.reason;
    made.expected = step.expected;
    made.hash = step.hash;
    made.command = step.command;
    made.base = step.base;
    if (step.action == ThemeStep::Action::kSend) {
      if (const auto folder = input.folders.find(step.id); folder != input.folders.end()) made.content = folder->second.content;
    } else if (step.action == ThemeStep::Action::kDownload || step.action == ThemeStep::Action::kTake) {
      if (const auto record = input.records.find(step.id); record != input.records.end()) made.content = record->second.content;
    }
    out.push_back(std::move(made));
  }
  return out;
}

std::vector<ThemeStep> PlanThemeSync(const crescent_crypto* table, const ThemeSyncInput& input) {
  try {
    const std::optional<RecordSyncInput> in = ThemeRecordInput(input);
    if (!in) return {};
    return ThemeStepsFrom(PlanRecordSync(ThemeRecordKind(), table, *in), input);
  } catch (...) {
    return {};
  }
}

void FinishThemeStep(const ThemeStep& step, ThemeBase* base) {
  // The engine's completion, so the theme path and every other kind finish a step the same way.
  RecordStep made;
  made.id = step.id;
  made.base = step.base;
  FinishRecordStep(made, base);
}

}  // namespace crescent::sync
