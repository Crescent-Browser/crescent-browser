// Copyright 2026 Crescent Authors. MIT License.
// The icon the footer shows for a Profile that is not loaded, from the text of its
// Preferences file (space_icon_views.cc reads the file off the UI thread). The
// Profile's own emoji is not written by sync (it stays per computer), so a Profile
// that came by sync has none: its first Space's icon stands in. Pure; tested in
// sidebar_policy_smoke (SAVED_PROFILE_ICON_PASS).
#pragma once

#include <string>
#include <string_view>

#include "base/json/json_reader.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "crescent/space_icon_policy.h"

namespace crescent {

inline std::u16string SavedProfileIconFromPreferences(std::string_view text) {
  auto data = base::JSONReader::ReadDict(text, base::JSON_PARSE_CHROMIUM_EXTENSIONS);
  if (!data) return {};
  if (const auto* value = data->FindStringByDottedPath(kProfileEmojiPref)) {
    const auto icon = base::UTF8ToUTF16(*value);
    if (IsSpaceIcon(icon) && !icon.empty()) return icon;
  }
  const auto* spaces = data->FindListByDottedPath("crescent.workspace_registry.spaces");
  if (!spaces) return {};
  for (const auto& value : *spaces) {
    if (!value.is_dict()) continue;
    const auto icon = SpaceIcon(value.GetDict());
    if (!icon.empty()) return icon;
    break;  // The first Space only: a later one's icon is not this Profile's.
  }
  return {};
}

}  // namespace crescent
