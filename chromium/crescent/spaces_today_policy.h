// Copyright 2026 Crescent Authors. MIT License.
// A Space's Today tabs on its card of the Library's Spaces page, as plain rules (no views): where under the pointer a dragged row lands in a card that has
// a pinned section, a line (Arc's "↓ Clear" divider) and Today's rows under it, and which of the page's moves a drop is.
//
// A card's list is one scroll: the pinned rows (folders and pins), the divider, then the Space's Today tabs in the order of the window's tab strip.
// - Over the pinned rows the sidebar's own rule decides (ResolveRowDrop, sidebar_row_drop.h).
// - Over the divider the nearer section decides: its upper half is the end of the pinned rows, its lower half the top of Today.
// - Over Today the drop goes where the sidebar's Today puts it: before the first row whose middle is below the pointer, else after the last
//   (InsertionSlotAt); the rows that are not being dragged are the ones counted, and they are sorted top to bottom by where they show (RowOrderByTop).
// Pure; unit-tested in sidebar_policy_smoke (SPACES_TODAY_PASS).
#pragma once
#include <algorithm>
#include <cstddef>
#include <optional>
#include <vector>

#include "crescent/sidebar_row_drop.h"
#include "ui/gfx/geometry/rect.h"

namespace crescent {

// Which section of a card the pointer is in. The divider belongs to neither pinned nor Today: its halves go to the section they are nearer to. The Snoozed section (its header and its rows,
// which come after the pinned rows and before the divider, as in the sidebar) takes nothing dropped on it.
enum class CardZone { kPinned, kSnoozed, kToday };

// `snoozed`: the rect of the Snoozed section on screen, from its header's top to its last row's bottom (just the header's when it is folded), when the Space has snoozed pins.
// `divider`: the divider's rect on screen, when the card has a Today section (a card whose Profile has no window has none: it is all pinned rows).
inline CardZone CardZoneAt(const std::optional<gfx::Rect>& snoozed, const std::optional<gfx::Rect>& divider, int y) {
  if (snoozed && y >= snoozed->y() && y < snoozed->bottom()) return CardZone::kSnoozed;
  if (!divider) return CardZone::kPinned;
  return y < divider->CenterPoint().y() ? CardZone::kPinned : CardZone::kToday;
}

// Where in Today a drop lands, with the rows that stay (`rows`, in any order: the ones not being dragged): `slot` counts them top to bottom (before the
// slot-th row, `rows.size()` for the end); `sorted` are their rects, top to bottom, and `order` the index into `rows` of each of them.
struct TodaySlot {
  size_t slot = 0;
  std::vector<gfx::Rect> sorted;
  std::vector<size_t> order;
};
inline TodaySlot TodaySlotAt(const std::vector<gfx::Rect>& rows, int y) {
  TodaySlot out;
  out.order = RowOrderByTop(rows);
  for (const size_t index : out.order) out.sorted.push_back(rows[index]);
  out.slot = InsertionSlotAt(out.sorted, y);
  return out;
}

// The line shown for a slot (a 3 px bar, as the pinned rows' lines are): the sidebar's insertion line for the slot among the rows, or, in a Today with no
// other row, just under what is above its rows (`above`: "New Tab").
inline gfx::Rect TodayInsertionLine(const std::vector<gfx::Rect>& sorted, size_t slot, const gfx::Rect& above) {
  if (sorted.empty()) return gfx::Rect(above.x() + 8, above.bottom() - 1, std::max(0, above.width() - 16), 3);
  const gfx::Rect box = InsertionLineFor(sorted, slot);
  return gfx::Rect(box.x(), box.CenterPoint().y() - 1, box.width(), 3);
}

// The two rows a Today slot lies between: `before` is the row it goes before, or `after` the last row it goes after (at the end); an index into the rows
// as they were given to TodaySlotAt, or none.
struct TodayNeighbours {
  std::optional<size_t> before, after;
};
inline TodayNeighbours TodayNeighboursOf(const TodaySlot& at) {
  TodayNeighbours out;
  if (at.order.empty()) return out;
  if (at.slot < at.order.size()) out.before = at.order[at.slot];
  else out.after = at.order.back();
  return out;
}

// Whether a Today row that is dragged would be put where it already is: its place among the other rows (`own`, the number of rows above it) is the slot.
inline bool TodaySlotIsOwnPlace(size_t slot, size_t own) { return slot == own; }

// The moves a drop on a card is, from where the dragged row comes (a pin or a folder of the pinned rows, or a Today tab) and where it lands.
enum class CardMove {
  kPinnedPlace,        // pin or folder, within one Space: reordered, nested, taken out of a folder
  kPinnedToSpace,      // a pin or folder to the pinned rows of another Space of its Profile
  kTodayToToday,       // a Today tab, within a Space's Today or to another Space's of its Profile
  kToToday,            // a pin to a Today (this Space's, another Space's)
  kTodayToPinned,      // a Today tab to the pinned rows of a Space of its Profile
  kToFavorites,        // a pin, a Today tab or a Favorite to a place in the grid. The Favorites are the Profile's: the grid of any of its cards is the same one
  kAcrossProfiles,     // a pin, a folder, a Today tab or a Favorite to another Profile (its Favorites, Today or pins)
};
// `favorite`: the dragged page is a Favorite, which is in no Space's pins: taken to any of them it changes place as a pin of another Space does.
inline CardMove CardMoveFor(bool from_today, bool to_today, bool same_profile, bool same_space, bool favorite = false, bool to_favorites = false) {
  if (!same_profile) return CardMove::kAcrossProfiles;
  if (to_favorites) return CardMove::kToFavorites;
  if (to_today) return from_today ? CardMove::kTodayToToday : CardMove::kToToday;
  if (from_today) return CardMove::kTodayToPinned;
  return same_space && !favorite ? CardMove::kPinnedPlace : CardMove::kPinnedToSpace;
}

}  // namespace crescent
