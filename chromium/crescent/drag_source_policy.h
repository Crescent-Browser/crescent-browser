// Copyright 2026 Crescent Authors. MIT License.
// A row that is dragged stays where it is, as Arc's does: the sidebar (and the Spaces page) keep its place showing, dimmed, a copy of the row follows
// the pointer, and the one insertion line shows where a drop would put it. Nothing moves until the drop. This is the pure part: whether a dropped
// place is the row's own (a drop there is no change, so no line shows), and whether the dimmed row is drawn. Tested in sidebar_policy_smoke.
#pragma once
#include <algorithm>
#include <cstddef>
#include <optional>
#include <vector>

namespace crescent {

// The gap among the rows that stay (`kept_tops`, the tops of the rows not being dragged, in any order) that the dragged rows' own places (`source_tops`,
// the tops of the places they came from) are in: gap i is the place before the i-th row that stays (counted from the top), and `kept_tops.size()`
// the place after the last. Only when every dragged row came from the same gap: then dropping them back there changes nothing. nullopt: no
// drag, or rows from several gaps (dropping among them always moves something).
inline std::optional<size_t> OwnGap(const std::vector<int>& kept_tops, const std::vector<int>& source_tops) {
  if (source_tops.empty()) return std::nullopt;
  const auto gap_of = [&kept_tops](int top) {
    return static_cast<size_t>(std::count_if(kept_tops.begin(), kept_tops.end(), [top](int kept) { return kept < top; }));
  };
  const size_t own = gap_of(source_tops.front());
  for (const int top : source_tops)
    if (gap_of(top) != own) return std::nullopt;
  return own;
}

// Whether a drop in `gap` is the dragged rows' own place (see OwnGap).
inline bool IsOwnGap(const std::vector<int>& kept_tops, const std::vector<int>& source_tops, size_t gap) {
  const std::optional<size_t> own = OwnGap(kept_tops, source_tops);
  return own && *own == gap;
}

// The same for the rows of a list that shows only part of its rows: `kept_tops` are the tops of all the rows that stay (in view or not), `rows_above_view`
// how many of them are above what shows, and `slot` the place counted among the rows in view (what InsertionSlotAt answers). A list with no row that
// stays has one place.
inline bool IsOwnViewSlot(const std::vector<int>& kept_tops, const std::vector<int>& source_tops, size_t rows_above_view, size_t slot) {
  return IsOwnGap(kept_tops, source_tops, rows_above_view + slot);
}

// Whether the dimmed copy of a dragged row's place is drawn: not while a copy that follows the pointer covers it (it would be drawn on it). `top`,
// `bottom`: the place; `copy_top`, `copy_bottom`: one of the copies, as it shows now. The copy covers the place when it overlaps more than half of it.
inline bool SourceMarkShown(int top, int bottom, int copy_top, int copy_bottom) {
  const int overlap = std::min(bottom, copy_bottom) - std::max(top, copy_top);
  return overlap * 2 <= bottom - top;
}

}  // namespace crescent
