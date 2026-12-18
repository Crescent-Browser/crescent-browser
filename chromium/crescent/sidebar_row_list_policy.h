// Copyright 2026 Crescent Authors. MIT License.
// The geometry of a list that builds views only for the rows near what shows (docs/sidebar-rows-design.md 3.2): where each
// row is, which rows are in the band that is built, which are kept built whatever the band says, and where the scroll
// stays when rows come or go above it. Row heights come from the list, not from a layout manager, so a list of thousands
// of rows costs the same to lay out as one of twenty. Standard library only; tested in sidebar_outline_smoke.
#pragma once
#include <algorithm>
#include <cstddef>
#include <set>
#include <string>
#include <vector>

namespace crescent {

// Where each row is, top to bottom, with `gap` between two rows.
struct RowGeometry {
  std::vector<int> tops;
  std::vector<int> heights;
  int total = 0;  // the height of the whole list (no gap after the last row)
  size_t size() const { return tops.size(); }
};

inline RowGeometry BuildRowGeometry(const std::vector<int>& heights, int gap) {
  RowGeometry out;
  out.heights = heights;
  out.tops.reserve(heights.size());
  int y = 0;
  for (size_t i = 0; i < heights.size(); ++i) {
    out.tops.push_back(y);
    y += std::max(0, heights[i]);
    out.total = y;
    y += std::max(0, gap);
  }
  return out;
}

// `count` rows of one height.
inline RowGeometry UniformRowGeometry(size_t count, int height, int gap) {
  return BuildRowGeometry(std::vector<int>(count, height), gap);
}

// The first row whose bottom is below `y` (the row `y` is in, or the one after the gap `y` is in); `size()` when `y` is past the last.
inline size_t RowIndexAt(const RowGeometry& geometry, int y) {
  size_t low = 0, high = geometry.size();
  while (low < high) {
    const size_t mid = low + (high - low) / 2;
    if (geometry.tops[mid] + geometry.heights[mid] > y) high = mid;
    else low = mid + 1;
  }
  return low;
}

struct RowRange {
  size_t first = 0;
  size_t last = 0;  // one past the last
  size_t size() const { return last - first; }
  bool contains(size_t row) const { return row >= first && row < last; }
  friend bool operator==(const RowRange&, const RowRange&) = default;
};

// The rows the band [top, top + height) touches, widened by `overscan` above and below. With no height known yet (a list not laid
// out), the first `unknown_rows` rows: enough to fill a first frame.
inline RowRange RowsInBand(const RowGeometry& geometry, int top, int height, int overscan, size_t unknown_rows = 24) {
  if (geometry.size() == 0) return {};
  if (height <= 0) return {0, std::min(geometry.size(), unknown_rows)};
  const int from = std::max(0, top - std::max(0, overscan));
  const int to = top + height + std::max(0, overscan);
  const size_t first = RowIndexAt(geometry, from);
  // One past the last row that starts before `to`.
  const size_t last = static_cast<size_t>(std::lower_bound(geometry.tops.begin(), geometry.tops.end(), to) - geometry.tops.begin());
  return {std::min(first, geometry.size()), std::max(std::min(first, geometry.size()), last)};
}

// The rows that have views: those of `band`, and the rows that are held (keyboard focus and the rows beside it, the row a drag
// lifted), whatever the band says. In order, each once; a held row past the end is dropped.
inline std::vector<size_t> RowsToRealize(RowRange band, const std::vector<size_t>& held, size_t count) {
  std::vector<size_t> rows;
  for (size_t row = band.first; row < band.last && row < count; ++row) rows.push_back(row);
  for (const size_t row : held)
    if (row < count) rows.push_back(row);
  std::sort(rows.begin(), rows.end());
  rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
  return rows;
}

inline int ClampScrollTop(int top, int total, int viewport) { return std::clamp(top, 0, std::max(0, total - std::max(0, viewport))); }

// Where the scroll goes when the rows change: the first row in view stays where it was on screen. `old_keys` and `new_keys`
// are the keys of the rows shown before and after, `scroll_top` the old scroll offset. A row that is gone is stood in for by
// the next one that is still there; with none, the offset is only kept within the new height. A row in `moved` (a drop took it somewhere else)
// is not an anchor: the view stays with the rows around it, it does not follow the row.
inline int AnchoredScrollTop(const std::vector<std::string>& old_keys, const RowGeometry& old_geometry,
                             const std::vector<std::string>& new_keys, const RowGeometry& new_geometry, int scroll_top,
                             int viewport, const std::set<std::string>& moved = {}) {
  if (old_keys.empty() || new_keys.empty() || old_keys.size() != old_geometry.size() || new_keys.size() != new_geometry.size())
    return ClampScrollTop(scroll_top, new_geometry.total, viewport);
  for (size_t i = RowIndexAt(old_geometry, scroll_top); i < old_keys.size(); ++i) {
    if (moved.contains(old_keys[i])) continue;
    const auto found = std::find(new_keys.begin(), new_keys.end(), old_keys[i]);
    if (found == new_keys.end()) continue;
    const size_t j = static_cast<size_t>(found - new_keys.begin());
    // How far the row was from the top of the view (negative: its top was above it).
    const int offset = old_geometry.tops[i] - scroll_top;
    return ClampScrollTop(new_geometry.tops[j] - offset, new_geometry.total, viewport);
  }
  return ClampScrollTop(scroll_top, new_geometry.total, viewport);
}

// A row's horizontal place in a right-to-left list: the left edge `x` of a row `width` wide in a list `list_width` wide, mirrored.
inline int MirrorRowX(int x, int width, int list_width, bool rtl) { return rtl ? list_width - x - width : x; }

}  // namespace crescent
