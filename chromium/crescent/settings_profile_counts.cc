// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/settings_profile_counts.h"
#include "crescent/workspace_registry.h"
#include "base/files/file_util.h"
#include "base/json/json_reader.h"
namespace crescent {
std::optional<size_t> ParseProfileSpaceCount(std::string_view preferences) {
  auto data = base::JSONReader::ReadDict(preferences, base::JSON_PARSE_CHROMIUM_EXTENSIONS);
  if (!data) return std::nullopt;
  // A Profile with no Spaces (its registry was never made, or its last Space was deleted while another Profile kept its own) has none: Settings lists it as "Not used".
  const auto* crescent = data->Find("crescent");
  if (!crescent) return 0u;
  if (!crescent->is_dict()) return std::nullopt;
  const auto* registry = crescent->GetDict().Find("workspace_registry");
  if (!registry) return 0u;
  if (!registry->is_dict() || !IsValidWorkspaceRegistry(registry->GetDict())) return std::nullopt;
  const auto& saved = registry->GetDict();
  return RealSpaceCount(saved);  // a draft (a Space still being made) is not one
}
std::optional<size_t> ReadProfileSpaceCount(const base::FilePath& profile_path) {
  // Read only the already-known Crescent Profile's prefs. Never load its
  // services or retain/log the document; impose a finite allocation limit.
  std::string preferences;
  if (!base::ReadFileToStringWithMaxSize(profile_path.AppendASCII("Preferences"),
                                       &preferences, 16 * 1024 * 1024)) return std::nullopt;
  return ParseProfileSpaceCount(preferences);
}
std::string ParseRemovedSpaceOfEmptyProfile(std::string_view preferences) {
  const auto count = ParseProfileSpaceCount(preferences);
  if (!count || *count != 0) return std::string();
  auto data = base::JSONReader::ReadDict(preferences, base::JSON_PARSE_CHROMIUM_EXTENSIONS);
  const auto* crescent = data ? data->FindDict("crescent") : nullptr;
  const std::string* removed = crescent ? crescent->FindString("removed_space") : nullptr;
  return removed && removed->size() <= 64 ? *removed : std::string();
}
std::string ReadRemovedSpaceOfEmptyProfile(const base::FilePath& profile_path) {
  std::string preferences;
  if (!base::ReadFileToStringWithMaxSize(profile_path.AppendASCII("Preferences"), &preferences, 16 * 1024 * 1024)) return std::string();
  return ParseRemovedSpaceOfEmptyProfile(preferences);
}
}  // namespace crescent
