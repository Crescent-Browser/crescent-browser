// Copyright 2026 Crescent Authors. MIT License.
// The order of the whole Space row in the sidebar's footer, across Profiles
// (docs/plans/space-row-shuffle.md). Kept on this computer in Local State
// (`crescent.space_row_order`): another computer may not have the same Profiles.
// The computers of one library share it as a record that names the library's
// nodes (space_row_shared_policy.h). The order of Spaces inside one Profile stays
// the registry's (synced) order. Pure; tested in sidebar_policy_smoke (SPACE_ROW_ORDER_PASS).
#pragma once

#include <algorithm>
#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/memory/raw_ptr.h"

namespace crescent {

// Local State: a list of strings, one per icon the person has placed:
// "<profile dir base name>/<space id>" for a Space, "<profile dir base name>"
// for the icon of a Profile that is not loaded.
inline constexpr char kSpaceRowOrderPref[] = "crescent.space_row_order";

// One icon of the row. An empty `space` is a collapsed Profile's one icon.
struct SpaceRowItem {
  std::string profile;  // The Profile's directory base name.
  std::string space;
  bool operator==(const SpaceRowItem&) const = default;
};

// A Profile as the footer shows it today: its Spaces in registry order, or one
// icon (collapsed: not loaded, or no usable registry).
struct SpaceRowProfile {
  std::string profile;
  std::vector<std::string> spaces;
  bool collapsed = false;
};

inline constexpr size_t kMaxSpaceRowKeyPart = 128;

inline std::string SpaceRowKey(const SpaceRowItem& item) {
  return item.space.empty() ? item.profile : item.profile + "/" + item.space;
}

inline bool SpaceRowPartValid(std::string_view part) {
  if (part.empty() || part.size() > kMaxSpaceRowKeyPart) return false;
  return std::ranges::none_of(part, [](char c) { return c == '/' || static_cast<unsigned char>(c) < 0x20; });
}

// Null for a malformed key: empty, an empty or over-long part, a control
// character, or more than one slash.
inline std::optional<SpaceRowItem> ParseSpaceRowKey(std::string_view key) {
  const size_t slash = key.find('/');
  SpaceRowItem item;
  if (slash == std::string_view::npos) {
    item.profile = std::string(key);
  } else {
    item.profile = std::string(key.substr(0, slash));
    item.space = std::string(key.substr(slash + 1));
    if (!SpaceRowPartValid(item.space)) return std::nullopt;
  }
  if (!SpaceRowPartValid(item.profile)) return std::nullopt;
  return item;
}

// The saved keys that mean something: well formed, each once (the first), and
// of a Profile that exists. What is left is the list of slots, in order.
inline std::vector<std::string> CleanSpaceRowKeys(const std::vector<std::string>& saved,
                                                  const std::vector<SpaceRowProfile>& profiles) {
  std::set<std::string> known;
  for (const auto& profile : profiles) known.insert(profile.profile);
  std::set<std::string> seen;
  std::vector<std::string> out;
  for (const auto& key : saved) {
    const auto item = ParseSpaceRowKey(key);
    if (!item || !known.contains(item->profile) || !seen.insert(key).second) continue;
    out.push_back(key);
  }
  return out;
}

namespace space_row_internal {

// What the saved keys make of the row: for each (cleaned) key, the icons that
// show at its place, and the Profiles with no place at all.
struct Placement {
  std::vector<std::string> keys;
  std::vector<std::vector<SpaceRowItem>> at;  // Parallel to `keys`.
  std::vector<bool> hidden;                   // A collapsed Profile's later slot.
  std::vector<raw_ptr<const SpaceRowProfile>> unplaced;  // In natural order.
};

inline Placement Place(const std::vector<SpaceRowProfile>& profiles, const std::vector<std::string>& saved) {
  Placement out;
  out.keys = CleanSpaceRowKeys(saved, profiles);
  std::map<std::string, const SpaceRowProfile*> by_name;
  for (const auto& profile : profiles) by_name.emplace(profile.profile, &profile);
  // A key is a slot of its Profile. An expanded Profile's slots are its Space
  // keys that still exist and its Profile-only key; a collapsed one keeps all of
  // its keys.
  std::map<std::string, std::vector<size_t>> slots;
  for (size_t i = 0; i < out.keys.size(); ++i) {
    const SpaceRowItem item = *ParseSpaceRowKey(out.keys[i]);
    const SpaceRowProfile& profile = *by_name.at(item.profile);
    const bool slot = profile.collapsed || item.space.empty() ||
                      std::ranges::find(profile.spaces, item.space) != profile.spaces.end();
    if (slot) slots[item.profile].push_back(i);
  }
  out.at.resize(out.keys.size());
  out.hidden.assign(out.keys.size(), false);
  for (const auto& [name, positions] : slots) {
    const SpaceRowProfile& profile = *by_name.at(name);
    if (profile.collapsed) {
      out.at[positions.front()].push_back({name, std::string()});
      for (size_t i = 1; i < positions.size(); ++i) out.hidden[positions[i]] = true;
      continue;
    }
    // The registry's order wins: its Spaces fill the slots in order; the ones
    // left over (new, or from sync) follow the last slot.
    for (size_t i = 0; i < profile.spaces.size(); ++i) {
      const size_t at = std::min(i, positions.size() - 1);
      out.at[positions[at]].push_back({name, profile.spaces[i]});
    }
  }
  for (const auto& profile : profiles)
    if (!slots.contains(profile.profile)) out.unplaced.push_back(&profile);
  return out;
}

}  // namespace space_row_internal

// The row: every visible icon once. `profiles` are in today's natural order;
// `saved` is the stored key list. An empty list gives exactly the natural order.
inline std::vector<SpaceRowItem> BuildSpaceRow(const std::vector<SpaceRowProfile>& profiles,
                                               const std::vector<std::string>& saved) {
  const auto placed = space_row_internal::Place(profiles, saved);
  std::vector<SpaceRowItem> row;
  for (const auto& items : placed.at) row.insert(row.end(), items.begin(), items.end());
  for (const SpaceRowProfile* profile : placed.unplaced) {
    if (profile->collapsed) {
      row.push_back({profile->profile, std::string()});
    } else {
      for (const auto& space : profile->spaces) row.push_back({profile->profile, space});
    }
  }
  return row;
}

namespace space_row_internal {

// One way of putting the hidden slots back. Each hidden slot of a collapsed Profile follows the icon
// that came before it in the old list (`original`: the Profiles as they were when the row was
// shown, with their old registry order); the ones in `relocate`, and all of `moved_collapsed`'s,
// follow their Profile's own visible slot instead.
inline std::vector<std::string> MergeOnce(const std::vector<SpaceRowProfile>& original, const std::vector<std::string>& saved,
                                          const std::vector<SpaceRowItem>& row, const std::string& moved_collapsed,
                                          const std::set<std::string>& relocate) {
  const auto placed = Place(original, saved);
  std::map<std::string, const SpaceRowProfile*> by_name;
  for (const auto& profile : original) by_name.emplace(profile.profile, &profile);
  // The key a collapsed Profile's icon stands for: its first slot, or its own.
  std::map<std::string, std::string> stands_for;
  for (size_t i = 0; i < placed.keys.size(); ++i) {
    const SpaceRowItem item = *ParseSpaceRowKey(placed.keys[i]);
    const auto found = by_name.find(item.profile);
    if (found != by_name.end() && found->second->collapsed) stands_for.emplace(item.profile, placed.keys[i]);
  }
  std::map<std::string, std::vector<std::string>> follows;  // Icon's key -> hidden keys.
  std::vector<std::string> first;
  std::optional<SpaceRowItem> before;
  for (size_t i = 0; i < placed.keys.size(); ++i) {
    if (placed.hidden[i]) {
      const SpaceRowItem owner = *ParseSpaceRowKey(placed.keys[i]);
      if (relocate.contains(placed.keys[i]) || owner.profile == moved_collapsed) {
        follows[stands_for[owner.profile]].push_back(placed.keys[i]);
      } else if (before) {
        follows[SpaceRowKey(*before)].push_back(placed.keys[i]);
      } else {
        first.push_back(placed.keys[i]);
      }
    }
    if (!placed.at[i].empty()) before = placed.at[i].back();
  }
  std::vector<std::string> out = first;
  std::set<std::string> emitted(first.begin(), first.end());
  const auto emit = [&](const std::string& key) {
    if (emitted.insert(key).second) out.push_back(key);
  };
  for (const auto& item : row) {
    const std::string natural = SpaceRowKey(item);
    // A collapsed Profile's icon keeps its first slot's key when it has one.
    std::string key = natural;
    if (item.space.empty()) {
      if (const auto it = stands_for.find(item.profile); it != stands_for.end()) key = it->second;
    }
    emit(key);
    if (const auto it = follows.find(natural); it != follows.end()) {
      for (const auto& hidden : it->second) emit(hidden);
    }
    if (key != natural) {
      if (const auto it = follows.find(key); it != follows.end()) {
        for (const auto& hidden : it->second) emit(hidden);
      }
    }
  }
  // Hidden slots whose icon is not in the row (it went meanwhile) stay at the end.
  for (const auto& [anchor, keys] : follows)
    for (const auto& key : keys) emit(key);
  return out;
}

}  // namespace space_row_internal

// The list to save after a drop: `row` is the row as the person left it (every
// visible icon once). Each icon gets a key; the hidden slots of collapsed
// Profiles stay where they were, after the icon that came before them, measured
// on `original` (the Profiles as the row was shown). `after` are the Profiles as
// the drop writes them (the dragged Space moved among its own Profile's): the
// candidate must rebuild to exactly `row` there. When a hidden slot would end up
// before its Profile's visible slot (and so change where that icon shows), only
// that slot is brought right after the visible one; the others stay. Dragging a
// collapsed Profile's icon (`moved_collapsed`) takes all of its slots along, in
// their order. Keys of Spaces and Profiles that are gone are dropped.
inline std::vector<std::string> MergeSpaceRowKeysAfter(const std::vector<SpaceRowProfile>& original,
                                                       const std::vector<SpaceRowProfile>& after,
                                                       const std::vector<std::string>& saved,
                                                       const std::vector<SpaceRowItem>& row,
                                                       const std::string& moved_collapsed = std::string()) {
  std::set<std::string> relocate;
  std::vector<std::string> keys;
  const auto placed = space_row_internal::Place(original, saved);
  for (size_t round = 0; round <= placed.keys.size(); ++round) {
    keys = space_row_internal::MergeOnce(original, saved, row, moved_collapsed, relocate);
    if (BuildSpaceRow(after, keys) == row) return keys;
    // The slots that sit before their own Profile's visible slot are the ones that break it.
    std::map<std::string, size_t> at;
    for (size_t i = 0; i < keys.size(); ++i) at.emplace(keys[i], i);
    bool added = false;
    for (const auto& profile : original) {
      if (!profile.collapsed) continue;
      std::string stand;
      // (The visible slot is the first of the Profile's keys in the list that placed it.)
      for (const auto& key : placed.keys) {
        const auto item = ParseSpaceRowKey(key);
        if (item && item->profile == profile.profile) {
          stand = key;
          break;
        }
      }
      if (stand.empty() || !at.contains(stand)) continue;
      for (const auto& key : keys) {
        const auto item = ParseSpaceRowKey(key);
        if (!item || item->profile != profile.profile || key == stand || relocate.contains(key)) continue;
        if (at.at(key) < at.at(stand)) {
          relocate.insert(key);
          added = true;
        }
      }
    }
    if (!added) break;
  }
  return keys;
}
inline std::vector<std::string> MergeSpaceRowKeys(const std::vector<SpaceRowProfile>& profiles,
                                                  const std::vector<std::string>& saved,
                                                  const std::vector<SpaceRowItem>& row,
                                                  const std::string& moved_collapsed = std::string()) {
  return MergeSpaceRowKeysAfter(profiles, profiles, saved, row, moved_collapsed);
}

// A Profile was removed: its keys go.
inline std::vector<std::string> PruneSpaceRowProfile(const std::vector<std::string>& saved, const std::string& profile) {
  std::vector<std::string> out;
  for (const auto& key : saved) {
    const auto item = ParseSpaceRowKey(key);
    if (item && item->profile == profile) continue;
    out.push_back(key);
  }
  return out;
}

// Where an icon dragged from place `from` lands at place `to`: the row after the
// move, the other icons keeping their order.
inline std::vector<SpaceRowItem> MoveInSpaceRow(std::vector<SpaceRowItem> row, size_t from, size_t to) {
  if (from >= row.size() || to >= row.size()) return row;
  SpaceRowItem item = std::move(row[from]);
  row.erase(row.begin() + static_cast<std::ptrdiff_t>(from));
  row.insert(row.begin() + static_cast<std::ptrdiff_t>(to), std::move(item));
  return row;
}

// The place of `row[at]` among the icons of its own Profile, from 0: where a
// Space sits in its Profile's registry order.
inline size_t PlaceInProfile(const std::vector<SpaceRowItem>& row, size_t at) {
  size_t place = 0;
  for (size_t i = 0; i < at && i < row.size(); ++i)
    if (row[i].profile == row[at].profile) ++place;
  return place;
}

// What a drop does, decided from the row the drag was over (`shown`), the row now
// (`live`), the saved keys, and the icon moved from place `from` to place `to`.
// Null for a stale drop (the rows differ, or a place is out of range): nothing is
// written then.
struct SpaceRowDrop {
  std::vector<std::string> keys;  // The new saved list.
  // A Space passed others of its own Profile: that Profile's registry gets it
  // moved to this place among the Profile's Spaces. Nothing else is written there.
  bool registry = false;
  std::string registry_profile, registry_space;
  size_t registry_place = 0;
};
inline std::optional<SpaceRowDrop> PlanSpaceRowDrop(const std::vector<SpaceRowProfile>& profiles,
                                                    const std::vector<std::string>& saved,
                                                    const std::vector<SpaceRowItem>& shown,
                                                    const std::vector<SpaceRowItem>& live, size_t from, size_t to) {
  if (shown != live || from >= shown.size() || to >= shown.size()) return std::nullopt;
  SpaceRowDrop drop;
  const auto moved = MoveInSpaceRow(shown, from, to);
  const SpaceRowItem& dragged = shown[from];
  if (!dragged.space.empty() && PlaceInProfile(shown, from) != PlaceInProfile(moved, to)) {
    drop.registry = true;
    drop.registry_profile = dragged.profile;
    drop.registry_space = dragged.space;
    drop.registry_place = PlaceInProfile(moved, to);
  }
  // The registry the drop writes: the dragged Space at its place among its own Profile's.
  auto after = profiles;
  if (drop.registry) {
    for (auto& profile : after) {
      if (profile.profile != drop.registry_profile) continue;
      std::erase(profile.spaces, drop.registry_space);
      profile.spaces.insert(profile.spaces.begin() + static_cast<std::ptrdiff_t>(std::min(drop.registry_place, profile.spaces.size())),
                            drop.registry_space);
    }
  }
  drop.keys = MergeSpaceRowKeysAfter(profiles, after, saved, moved, dragged.space.empty() ? dragged.profile : std::string());
  return drop;
}

// Go to Space N: the Nth icon of the row (`offset` from 0), none past its end.
inline std::optional<size_t> GoToSpacePick(size_t row_size, int offset) {
  if (offset < 0 || static_cast<size_t>(offset) >= row_size) return std::nullopt;
  return static_cast<size_t>(offset);
}
// The offset of Go to Space for `item`, 0..`max_offset`; -1 for none.
inline int GoToSpaceOffsetFor(const std::vector<SpaceRowItem>& row, const SpaceRowItem& item, int max_offset) {
  const auto found = std::ranges::find(row, item);
  const auto index = found - row.begin();
  return found == row.end() || index > max_offset ? -1 : static_cast<int>(index);
}

// Where a Space that moves to another Profile goes among that Profile's Spaces so that the row keeps
// it where it was: the number of the destination's icons that the SHOWN row has before the moved
// Space's icon (not the saved keys: a bare Profile key stands for all of its Spaces). The
// destination's count (appended) when the moved Space is not in the shown row.
inline size_t AdoptedSpacePlace(const std::vector<SpaceRowItem>& shown, const SpaceRowItem& moved,
                                const std::string& to_profile, size_t to_count) {
  size_t before = 0;
  for (const auto& item : shown) {
    if (item == moved) return std::min(before, to_count);
    if (item.profile == to_profile && !item.space.empty()) ++before;
  }
  return to_count;
}

// Moving a Space to another Profile keeps its place in the saved row, once, when the move has succeeded
// in this process: the row is captured in memory when the move starts (PreMoveRow) and the end of a
// successful move is FinishMoveRow. Nothing is written when a move fails or is rolled back, and nothing
// goes in the move's journal (crash recovery is the browser's own).

// Every icon of the row as it shows before the move, one explicit key each, the hidden slots of
// collapsed Profiles kept. Null for an empty pref (the natural order: nothing to keep) and when `from`
// is not shown.
inline std::optional<std::vector<std::string>> PreMoveRow(const std::vector<SpaceRowProfile>& pre,
                                                          const std::vector<std::string>& saved, const SpaceRowItem& from) {
  if (saved.empty()) return std::nullopt;
  const auto shown = BuildSpaceRow(pre, saved);
  if (std::ranges::find(shown, from) == shown.end()) return std::nullopt;
  return MergeSpaceRowKeysAfter(pre, pre, saved, shown);
}

// The saved keys when the move is final. `pre_saved` and `pre_row` are the ones captured when the move started: the saved keys as
// they were and the explicit row (PreMoveRow). The new key takes the old key's place exactly, so nothing
// else moves; the destination's own bare key (a placeholder icon: the Profile had no Space shown) goes,
// and a hidden slot that followed the old icon stays behind its replacement. When the saved keys changed
// since (a drag in another window), they are kept: the new key takes the old one's place in them, and
// the destination's bare key is spelled out as its Spaces (`dest_ids`, in registry order) so it does not
// become a second slot that reorders them. Running it again gives the same keys.
inline std::vector<std::string> FinishMoveRow(const std::vector<std::string>& pre_saved,
                                              const std::vector<std::string>& pre_row,
                                              const std::vector<std::string>& current, const std::string& old_key,
                                              const std::string& new_key, const std::string& dest_profile,
                                              const std::vector<std::string>& dest_ids) {
  const auto has = [](const std::vector<std::string>& keys, const std::string& key) {
    return std::ranges::find(keys, key) != keys.end();
  };
  if (!pre_row.empty() && current == pre_saved && has(pre_row, old_key)) {
    std::vector<std::string> out;
    for (const auto& key : pre_row) {
      if (key == dest_profile || key == new_key) continue;
      out.push_back(key == old_key ? new_key : key);
    }
    return out;
  }
  if (!has(current, old_key)) return current;  // nothing to replace, or already done
  if (pre_row.empty()) {
    // Nothing was captured (the natural order): the old key goes and nothing is
    // added, so the Space shows after its new Profile's last slot and nothing else moves.
    std::vector<std::string> out = current;
    std::erase(out, old_key);
    return out;
  }
  std::vector<std::string> out;
  for (const auto& key : current) {
    if (key == new_key) continue;
    out.push_back(key);
  }
  *std::ranges::find(out, old_key) = new_key;
  const auto bare = std::ranges::find(out, dest_profile);
  if (bare != out.end()) {
    std::vector<std::string> spelled;
    for (const auto& id : dest_ids) {
      const std::string key = dest_profile + "/" + id;
      if (key != new_key && !has(out, key)) spelled.push_back(key);
    }
    const auto at = bare - out.begin();
    out.erase(bare);
    out.insert(out.begin() + at, spelled.begin(), spelled.end());
  }
  return out;
}



}  // namespace crescent
