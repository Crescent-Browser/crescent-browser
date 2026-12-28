// Copyright 2026 Crescent Authors. MIT License.
// One ordered outline for a Space's pinned section: loose pins and folders
// interleave, as they do in Arc. Pins keep Chromium's own order (so dragging
// them still works); a folder's place among its list's pins is kept in its
// record (crescent.sidebar_folders):
// - "before_pin": the stable identity (TabArchiveIdentity) of the pin it sits
//   before, or "" to sit after every pin of its list;
// - "slot": how many of the list's pins came before it when it was placed,
//   used while that pin is missing (not restored yet, unpinned, moved away;
//   one that only sleeps is not missing: AnchorToShownPins).
// A folder with neither keeps Crescent's older order: at the top of the
// Space's list, after a folder's own pins inside a folder.
// Pure (no prefs are written while the sidebar is drawn), unit-tested in
// sidebar_policy_smoke.
#pragma once
#include <algorithm>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "base/strings/string_util.h"
#include "base/values.h"

namespace crescent {

inline constexpr char kFolderBeforePinKey[] = "before_pin";
inline constexpr char kFolderSlotKey[] = "slot";
// Pin identities are UUIDs; imported ones are the library's node ids.
inline constexpr size_t kMaxFolderAnchorLength = 128;
inline constexpr int kMaxFolderSlot = 100000;

struct OutlinePlacement {
  std::optional<std::string> before_pin;
  std::optional<int> slot;
  friend bool operator==(const OutlinePlacement&, const OutlinePlacement&) = default;
};

// Whether a folder record's placement fields are well formed (both optional).
inline bool IsValidOutlinePlacement(const base::DictValue& folder) {
  if (const auto* anchor = folder.Find(kFolderBeforePinKey)) {
    if (!anchor->is_string() || anchor->GetString().size() > kMaxFolderAnchorLength ||
        !base::IsStringASCII(anchor->GetString()))
      return false;
  }
  if (const auto* slot = folder.Find(kFolderSlotKey)) {
    if (!slot->is_int() || slot->GetInt() < 0 || slot->GetInt() > kMaxFolderSlot) return false;
  }
  return true;
}

inline OutlinePlacement ReadOutlinePlacement(const base::DictValue& folder) {
  OutlinePlacement placement;
  if (const auto* anchor = folder.FindString(kFolderBeforePinKey)) placement.before_pin = *anchor;
  if (const auto slot = folder.FindInt(kFolderSlotKey)) placement.slot = *slot;
  return placement;
}

inline void WriteOutlinePlacement(base::DictValue& folder, const OutlinePlacement& placement) {
  folder.Remove(kFolderBeforePinKey);
  folder.Remove(kFolderSlotKey);
  if (placement.before_pin) folder.Set(kFolderBeforePinKey, *placement.before_pin);
  if (placement.slot) folder.Set(kFolderSlotKey, std::clamp(*placement.slot, 0, kMaxFolderSlot));
}

// For each folder of one list (in record order), the index of the pin it comes
// before; `pins.size()` means after them all. `unplaced_first`: where a folder
// without a placement goes (the top of a Space, or after a folder's pins).
inline std::vector<size_t> PlaceFolders(const std::vector<std::string>& pins,
                                        const std::vector<OutlinePlacement>& folders,
                                        bool unplaced_first) {
  std::map<std::string, size_t> index;
  for (size_t i = 0; i < pins.size(); ++i) index.emplace(pins[i], i);
  std::vector<size_t> out;
  out.reserve(folders.size());
  for (const auto& folder : folders) {
    size_t at = unplaced_first ? 0 : pins.size();
    if (folder.before_pin && folder.before_pin->empty()) {
      at = pins.size();
    } else if (const auto it = folder.before_pin ? index.find(*folder.before_pin) : index.end();
               it != index.end()) {
      at = it->second;
    } else if (folder.slot) {
      at = std::min(static_cast<size_t>(*folder.slot), pins.size());
    }
    out.push_back(at);
  }
  return out;
}

// A folder may sit before a pin that is not in the list drawn (it sleeps). It is then before the next pin that is, or after them all, and not at a count, which another pin above it makes wrong. `all`: the
// list's pins with the sleeping ones, in order; `shown`: those drawn. For reading only: what is stored stays the sleeping pin.
inline void AnchorToShownPins(std::vector<OutlinePlacement>& folders, const std::vector<std::string>& all, const std::vector<std::string>& shown) {
  for (OutlinePlacement& folder : folders) {
    if (!folder.before_pin || folder.before_pin->empty() || std::ranges::contains(shown, *folder.before_pin)) continue;
    auto next = std::ranges::find(all, *folder.before_pin);
    if (next == all.end()) continue;  // (missing: the slot says where)
    while (next != all.end() && !std::ranges::contains(shown, *next)) ++next;
    folder.before_pin = next == all.end() ? std::string() : *next;
  }
}

struct OutlineItem {
  bool folder = false;
  size_t index = 0;  // Into the list's pins or folders.
  friend bool operator==(const OutlineItem&, const OutlineItem&) = default;
};

// One list in display order: before each pin, the folders placed there (in
// record order); then the folders placed after every pin.
inline std::vector<OutlineItem> OrderOutlineList(const std::vector<std::string>& pins,
                                                 const std::vector<OutlinePlacement>& folders,
                                                 bool unplaced_first) {
  const auto at = PlaceFolders(pins, folders, unplaced_first);
  std::vector<std::vector<size_t>> before(pins.size() + 1);
  for (size_t folder = 0; folder < folders.size(); ++folder) before[at[folder]].push_back(folder);
  std::vector<OutlineItem> out;
  out.reserve(pins.size() + folders.size());
  for (size_t pin = 0; pin <= pins.size(); ++pin) {
    for (const size_t folder : before[pin]) out.push_back({true, folder});
    if (pin < pins.size()) out.push_back({false, pin});
  }
  return out;
}

// The placements that reproduce a list's source order (an imported Arc
// container): `items` in that order, each a pin identity or a folder id.
struct SourceItem {
  std::string id;
  bool folder = false;
};
inline std::map<std::string, OutlinePlacement> PlacementsForOrder(const std::vector<SourceItem>& items) {
  std::map<std::string, OutlinePlacement> out;
  int pins_before = 0;
  for (size_t i = 0; i < items.size(); ++i) {
    if (!items[i].folder) {
      ++pins_before;
      continue;
    }
    OutlinePlacement placement;
    placement.before_pin = std::string();
    for (size_t next = i + 1; next < items.size(); ++next) {
      if (!items[next].folder) {
        placement.before_pin = items[next].id;
        break;
      }
    }
    placement.slot = pins_before;
    out.emplace(items[i].id, std::move(placement));
  }
  return out;
}

}  // namespace crescent
