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

// Whether the dimmed copy of a dragged row's place is drawn with the pointer at `y`: not while the copy that follows the pointer is over it (it
// covers the place, and both would be drawn on each other). `top`, `bottom`: the place; `pointer_y`: the pointer; `grab_y`: how far below the top
// of the copy the pointer holds it; `height`: the copy's height. The copy covers the place when it overlaps more than half of it.
inline bool SourceMarkShown(int top, int bottom, int pointer_y, int grab_y, int height) {
  const int copy_top = pointer_y - grab_y;
  const int overlap = std::min(bottom, copy_top + height) - std::max(top, copy_top);
  return overlap * 2 <= bottom - top;
}

}  // namespace crescent
