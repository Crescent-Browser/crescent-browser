// Copyright 2026 Crescent Authors. MIT License.
// The theme kind of the record engine's host half (see theme_host.h and record_host.h): every name of theme_host.h as a thin call into the engine, and the sentence the
// person sees for a reason.
#include "native/core/sync/theme_host.h"

#include <utility>

namespace crescent::sync {

static_assert(kThemeQuietMillis == kRecordQuietMillis, "the theme's quiet time is the engine's");

namespace {

// Any string that differs whenever the content does, also content that is not text (which has no payload): the flags, then each file's length and bytes.
std::string Fingerprint(const ThemeContent& content) {
  std::string out;
  out += content.colors ? '1' : '0';
  out += content.toml ? '1' : '0';
  out += content.light ? '1' : '0';
  for (const std::optional<std::string>* file : {&content.colors, &content.toml}) {
    if (!*file) continue;
    out += std::to_string((*file)->size());
    out += ':';
    out += **file;
  }
  return out;
}

}  // namespace

std::string FormatThemeMarker(const ThemeMarker& marker) { return FormatRecordMarker(marker); }

std::optional<ThemeMarker> ParseThemeMarker(std::string_view text) { return ParseRecordMarker(text); }

std::string WriteThemeMemory(const ThemeMemory& memory) { return WriteRecordMemory(ThemeRecordKind(), memory); }

bool ReadThemeMemory(std::string_view text, ThemeMemory* memory) { return ReadRecordMemory(ThemeRecordKind(), text, memory); }

bool ThemeMemoryNeedsSaving(const ThemeMemory& saved, const ThemeMemory& now) { return RecordMemoryNeedsSaving(saved, now); }

bool ThemeBaseMoved(const ThemeBase& before, const ThemeBase& after) { return RecordBaseMoved(before, after); }

bool BindThemeMemory(ThemeMemory* memory, const std::string& vault, const std::string& device, const std::string& config_folder) {
  return BindRecordMemory(memory, vault, device, config_folder);
}

bool TurnOffThemeMemory(ThemeMemory* memory) { return TurnOffRecordMemory(memory); }

void ConfirmThemeDeletions(ThemeMemory* memory, const std::vector<std::string>& ids) { ConfirmRecordDeletions(memory, ids); }

void RefuseThemeDeletions(ThemeMemory* memory) { RefuseRecordDeletions(memory); }

bool ThemesFolderChanged(const ThemeMemory& memory, const std::optional<ThemeMarker>& found) { return RecordFolderChanged(memory, found); }

ThemeMarker NextThemeMarker(const ThemeMemory& memory, const std::optional<ThemeMarker>& found, const std::string& fresh_id) {
  return NextRecordMarker(memory, found, fresh_id);
}

ThemePass PlanThemePass(const crescent_crypto* crypto, ThemeSyncInput input, const std::optional<ThemeMarker>& found, const std::string& fresh_id,
                        ThemeMemory* memory) {
  // What the engine is given of the plan's input, and what it is not: the base, the question about the folder and the answers come from the memory.
  std::optional<RecordSyncInput> in = ThemeRecordInput(input);
  // A folder that cannot be told in the engine's terms leaves nothing to plan from: the themes folder is taken as unusable, so nothing is done.
  if (!in) {
    in = RecordSyncInput();
    in->place = RecordPlace::kUnusable;
  }
  RecordPass made = PlanRecordPass(ThemeRecordKind(), crypto, std::move(*in), found, fresh_id, memory);
  ThemePass pass;
  pass.folder_changed = made.folder_changed;
  pass.steps = ThemeStepsFrom(made.steps, input);
  return pass;
}

void FinishThemePassStep(const ThemeStep& step, ThemeMemory* memory) {
  // The engine's completion (FinishRecordPassStep): only the id, the base and whether it is a tombstone matter to it.
  RecordStep made;
  made.id = step.id;
  made.base = step.base;
  if (step.action == ThemeStep::Action::kTombstone) made.action = RecordStep::Action::kTombstone;
  FinishRecordPassStep(made, memory);
}

std::set<std::string> ThemeQuietTime::Apply(std::map<std::string, ThemeFolder>* folders, const std::set<std::string>& known, int64_t now_ms) {
  std::map<std::string, RecordEntry> entries;
  for (const auto& [id, folder] : *folders) {
    RecordEntry entry;
    entry.held = folder.held;
    entry.loads = folder.loads;
    entry.gone = folder.gone;
    entry.payload = Fingerprint(folder.content);
    entries.emplace(id, std::move(entry));
  }
  std::set<std::string> recent = quiet_.Apply(&entries, known, now_ms);
  // What the engine did: held what changed too recently, and made a fresh entry of what went too recently.
  for (const std::string& id : recent) {
    const RecordEntry& entry = entries[id];
    if (entry.gone) {
      ThemeFolder gone;
      gone.gone = true;
      (*folders)[id] = gone;
    } else {
      (*folders)[id].held = true;
    }
  }
  return recent;
}

void ThemeQuietTime::Wrote(const std::string& id, const ThemeContent& content, int64_t now_ms) { quiet_.Wrote(id, Fingerprint(content), now_ms); }

void ThemeQuietTime::Removed(const std::string& id) { quiet_.Removed(id); }

std::optional<int64_t> ThemeQuietTime::NextDue(int64_t now_ms) const { return quiet_.NextDue(now_ms); }

std::string AskReplicaForThemes(const std::function<std::string(const std::string&, const std::string&)>& call, const std::string& action,
                                const std::string& args) {
  return AskReplicaForRecords(call, action, args);
}

void NoteThemeStanding(const ThemeStep& step, bool recent, bool done, const ThemeStandings& before, ThemeStandings* now) {
  NoteRecordStanding(step.id, step.synced, step.reason, recent, done, before, now);
}

std::vector<std::string> ThemesAwaitingDeletion(const ThemeStandings& standings) { return RecordsAwaitingDeletion(standings); }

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
