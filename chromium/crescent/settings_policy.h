// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include "base/time/time.h"
#include "components/prefs/pref_service.h"
#include <optional>

namespace crescent {
inline constexpr char kAutoArchiveHours[] = "crescent.auto_archive_hours";
inline bool IsAutoArchiveInterval(int hours) {
  return hours == 0 || hours == 12 || hours == 24 || hours == 168 || hours == 720;
}
inline std::optional<int> EffectiveAutoArchiveHours(PrefService* prefs) {
  if (!prefs) return std::nullopt;
  const auto* pref = prefs->FindPreference(kAutoArchiveHours);
  if (!pref || !pref->GetValue()->is_int()) return std::nullopt;
  const auto* value = pref->GetValue();
  // A malformed user setting can make PrefService fall back to its default.
  // Automatic closing must fail closed instead of treating that as consent.
  if (pref->HasUserSetting() &&
      (value == prefs->GetDefaultPrefValue(kAutoArchiveHours) || value == pref->GetRecommendedValue()))
    return std::nullopt;
  const int hours = value->GetInt();
  return IsAutoArchiveInterval(hours) ? std::make_optional(hours) : std::nullopt;
}
// Automatic cleanup must never interrupt work or partially dismantle a native
// group/split. Composite expiration needs a separate whole-unit policy.
inline bool ShouldAutoArchive(int hours, base::Time last_active, base::Time now,
    bool active, bool pinned, bool composite, bool audible, bool needs_unload,
    bool savable) {
  return IsAutoArchiveInterval(hours) && hours > 0 && !last_active.is_null() &&
      last_active <= now && now - last_active >= base::Hours(hours) &&
      !active && !pinned && !composite && !audible && !needs_unload && savable;
}
}  // namespace crescent
