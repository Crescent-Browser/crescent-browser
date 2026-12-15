// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <map>
#include <optional>
#include <string>
#include "crescent/workspace_registry.h"
namespace crescent {
inline constexpr char kSelectedSpaceKey[] = "crescent.selected_space.v1";
// Window session data: "1" while a Profile switch keeps the window hidden.
inline constexpr char kHandedOffWindowKey[] = "crescent.handed_off.v1";
// Once the normal expanded-tab choices are exhausted, a collapsed tab in the
// same Space is preferable to activating a hidden tab in another Space. Return
// its index after removal of the closing block, matching TabStripModel.
template <class Eligible>
inline std::optional<int> SpaceCloseFallback(int size, int start, int count, Eligible eligible) {
  if (start < 0 || count <= 0 || start > size || count > size - start)
    return std::nullopt;
  for (int i = start + count; i < size; ++i)
    if (eligible(i)) return i - count;
  for (int i = start - 1; i >= 0; --i)
    if (eligible(i)) return i;
  return std::nullopt;
}
// Window metadata may come from older or foreign sessions. Only an existing
// ID in this Profile is restorable, and lookup never rewrites saved data.
inline std::optional<std::string> SelectedSpaceForRestore(
    const base::DictValue& registry,
    const std::map<std::string, std::string>& extra_data) {
  const auto found = extra_data.find(kSelectedSpaceKey);
  if (found == extra_data.end() || !HasSpaceID(registry, found->second))
    return std::nullopt;
  return found->second;
}
// Restoring an already-correct selection must preserve compatible native group
// focus. A focused group in another Space is incompatible even for a pin.
inline bool CanKeepRestoredSpaceSelection(std::string_view requested,
    std::string_view current, std::string_view active_tab,
    const std::optional<std::string>& focused_group_space) {
  return requested == current && requested == active_tab &&
      (!focused_group_space || *focused_group_space == requested);
}
}  // namespace crescent
