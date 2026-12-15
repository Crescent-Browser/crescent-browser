// Copyright 2026 Crescent Authors. MIT License.
// Moving a Space to another Profile, as the footer's row sees it: the adopted Space takes the place among
// the receiving Profile's Spaces that the shown row had it at (adoption alone appends it), and when the
// move has succeeded its place in the saved row is kept (space_row_order_policy.h: FinishMoveRow).
// Pure data edits; production (space_menu.cc) and workspace_registry_smoke call the same functions.
// Crash recovery of a move is not touched here: the move's journal and repair are the browser's own.
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "base/values.h"
#include "crescent/profile_delete_policy.h"
#include "crescent/space_operations.h"
#include "crescent/space_row_order_policy.h"

namespace crescent {

// Adopts `space` (with its folders) into `registry`/`folders` of the Profile `to_profile`, then puts it
// at the place `shown` (the row as it shows now) has it. Not placed when it is the row's end.
inline std::optional<AdoptedSpace> AdoptSpaceInRow(base::DictValue& registry, base::DictValue& folders,
                                                   const base::DictValue& space, const base::ListValue& space_folders,
                                                   const std::vector<SpaceRowItem>& shown, const SpaceRowItem& moved,
                                                   const std::string& to_profile) {
  size_t existing = 0;
  if (const auto* list = registry.FindList("spaces")) existing = list->size();
  auto adopted = AdoptSpace(registry, folders, space, space_folders);
  if (!adopted) return std::nullopt;
  const size_t place = AdoptedSpacePlace(shown, moved, to_profile, existing);
  if (place < existing) MoveSpaceTo(registry, adopted->space_id, place);
  return adopted;
}

// A registry's Space ids in registry order, or null when it is not a registry (a list that is missing from
// a registry that is not empty, an element that is not a record with an id, an empty list). An empty
// registry (nothing stored) is a valid, empty one.
inline std::optional<std::vector<std::string>> ReadSpaceIdList(const base::DictValue& registry) {
  std::vector<std::string> ids;
  if (registry.empty()) return ids;
  if (!IsValidWorkspaceRegistry(registry)) return std::nullopt;
  const base::ListValue* spaces = registry.FindList("spaces");
  if (!spaces) return std::nullopt;
  for (const auto& value : *spaces) {
    const auto* record = value.GetIfDict();
    const auto* id = record ? record->FindString("id") : nullptr;
    if (!id) return std::nullopt;
    ids.push_back(*id);
  }
  return ids;
}

// Whether the icon of Space `space` of Profile `profile` (folder names) is one of the two copies of a Space
// a pending move journal entry (the Local State list, in the browser's own format) names: it cannot be
// lifted while the move is pending. Stops at the first match.
inline bool SpaceIsMoving(const base::ListValue& pending, const std::string& profile, const std::string& space) {
  for (const auto& value : pending) {
    const auto entry = ParseMoveJournalEntry(value);
    if (!entry) continue;
    if ((entry->source == profile && entry->space == space) || (entry->target == profile && entry->adopted == space)) return true;
  }
  return false;
}

}  // namespace crescent
