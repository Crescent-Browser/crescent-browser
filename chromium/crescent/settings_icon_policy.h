// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <string_view>
#include "crescent/app_icon_catalog.h"
#include "crescent/appearance.h"
namespace crescent {
// Local State. Prism icon styles replace the earlier flat procedural set, so
// the key changed: stale values of the old key are never reinterpreted.
// The stored value is 0 (Match Colour Mode) or the `code` of an icon in
// app_icon_catalog.h, which is generated from branding/app-icons/icons.json
// and is shared with Crescent Mobile. Codes are never reused.
inline constexpr char kAppIconStyle[] = "crescent.app_icon.prism_style";
inline constexpr int kAppIconMatchMode = 0;
inline constexpr int kAppIconPrism = 1;
inline constexpr int kAppIconMono = 2;
inline constexpr std::u16string_view kAppIconMatchName = u"Match Colour Mode";
// The icon for a stored code; null for 0 and for a code the catalogue does not have.
inline constexpr const AppIconEntry* FindAppIcon(int code) {
  for (const auto& icon : kAppIcons) {
    if (icon.code == code) return &icon;
  }
  return nullptr;
}
inline constexpr bool IsAppIconStyle(int style) {
  return style == kAppIconMatchMode || FindAppIcon(style) != nullptr;
}
// The icon the Dock shows for a stored style and the active Profile's mode:
// Match Colour Mode is Prism in Spectrum mode and Mono in Mono mode. A stored
// value the catalogue does not have is Match Colour Mode.
inline constexpr int ResolveAppIconCode(int style, AppearanceMode profile_mode) {
  if (style != kAppIconMatchMode && FindAppIcon(style)) return style;
  return profile_mode == AppearanceMode::kMono ? kAppIconMono : kAppIconPrism;
}
}
