// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include "crescent/workspace_registry.h"
#include "base/files/file_path.h"
#include "base/strings/string_number_conversions.h"
#include "components/prefs/pref_service.h"

namespace crescent {
// How Settings > Profiles counts a Profile's Spaces: "Not used" for a Profile with none (as Arc lists a Profile whose last Space was deleted), else "1 Space" or "N Spaces".
inline std::u16string SpaceCountLabel(size_t count) {
  if (count == 0) return u"Not used";
  return base::NumberToString16(count) + (count == 1 ? u" Space" : u" Spaces");
}
inline bool WritableSetting(PrefService* prefs, const char* key, base::Value::Type type) {
  const auto* pref = prefs ? prefs->FindPreference(key) : nullptr;
  return pref && pref->IsUserModifiable() && pref->GetValue()->type() == type;
}
inline bool CanSetDownloadLocation(PrefService* prefs, const char* directory,
    const char* save_directory, const char* prompt) {
  return WritableSetting(prefs, directory, base::Value::Type::STRING) &&
      WritableSetting(prefs, save_directory, base::Value::Type::STRING) &&
      WritableSetting(prefs, prompt, base::Value::Type::BOOLEAN);
}
// Validate every preference before changing any. Ask keeps the saved directory;
// choosing a folder ends Ask mode only after a real selection, never on cancel.
inline bool SetDownloadLocation(PrefService* prefs, const char* directory,
    const char* save_directory, const char* prompt, const base::FilePath& path) {
  if (!CanSetDownloadLocation(prefs, directory, save_directory, prompt) ||
      path.empty() || !path.IsAbsolute() || path.ReferencesParent()) return false;
  prefs->SetFilePath(directory, path);
  prefs->SetFilePath(save_directory, path);
  prefs->SetBoolean(prompt, false);
  return true;
}
inline bool SetDownloadAsk(PrefService* prefs, const char* directory,
    const char* save_directory, const char* prompt) {
  if (!CanSetDownloadLocation(prefs, directory, save_directory, prompt)) return false;
  prefs->SetBoolean(prompt, true);
  return true;
}
inline bool SetProfileDisplayName(PrefService* prefs, const char* name_key,
    const char* default_key, std::u16string_view input) {
  const auto name = NormalizeSpaceName(input);
  if (!name || !WritableSetting(prefs, name_key, base::Value::Type::STRING) ||
      !WritableSetting(prefs, default_key, base::Value::Type::BOOLEAN)) return false;
  prefs->SetBoolean(default_key, false);
  prefs->SetString(name_key, base::UTF16ToUTF8(*name));
  return true;
}
inline std::optional<size_t> SettingsSpaceCount(PrefService* prefs) {
  const auto* pref = prefs ? prefs->FindPreference(kWorkspaceRegistryPref) : nullptr;
  if (!pref || !pref->GetValue()->is_dict()) return std::nullopt;
  const auto* value = pref->GetValue();
  if (pref->HasUserSetting() &&
      (value == prefs->GetDefaultPrefValue(kWorkspaceRegistryPref) ||
       value == pref->GetRecommendedValue())) return std::nullopt;
  const auto& data = value->GetDict();
  if (!IsValidWorkspaceRegistry(data)) return std::nullopt;
  return RealSpaceCount(data);  // (drafts are not Spaces) none: "Not used" (settings_profile_counts.cc)
}
}  // namespace crescent
