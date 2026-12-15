// Copyright 2026 Crescent Authors. MIT License.
// Dragging an icon of the footer's Space row (space_icon_views.cc), or a Space's card on the
// Library's Spaces page (library_views.cc), to change the order of the row. The icon follows the pointer along the row, the other
// icons make room, and the drop saves the order. Any icon moves to any place of
// the whole row: `slots` are the places of all the icons, in the row's order,
// as the row lays them out (the row's coordinates). Pure; unit-tested in
// sidebar_policy_smoke.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <vector>

#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size_f.h"
#include "ui/gfx/geometry/transform.h"

namespace crescent {

// This near either end of a row that overflows, a drag scrolls it.
inline constexpr int kSpaceDragScrollBand = 24;

// Where a place `logical` (as a layout lays it out, left to right) shows in a row
// `host_width` wide: the same place in a left-to-right row, mirrored in a
// right-to-left one. The pointer, the layers' translations and the places the
// drag compares are all in these shown coordinates; the layout's own bounds only
// go back to SetBoundsRect.
inline gfx::Rect SpaceDragMirror(const gfx::Rect& logical, int host_width, bool rtl) {
  if (!rtl) return logical;
  return gfx::Rect(host_width - logical.x() - logical.width(), logical.y(), logical.width(), logical.height());
}

// The left edge of the dragged icon, with the pointer at `x` and the icon held
// `grab` from its left edge: it follows the pointer and stops at the first and
// the last place of the row (in a right-to-left row the first is the rightmost).
// `slots` is not empty.
inline int SpaceDragLeft(const std::vector<gfx::Rect>& slots, int x, int grab) {
  const int first = slots.front().x(), last = slots.back().x();
  return std::clamp(x - grab, std::min(first, last), std::max(first, last));
}

// The place the dragged icon takes with its left edge at `left`: the nearest.
inline size_t SpaceDragPlace(const std::vector<gfx::Rect>& slots, int left) {
  size_t best = 0;
  for (size_t i = 1; i < slots.size(); ++i)
    if (std::abs(slots[i].x() - left) < std::abs(slots[best].x() - left)) best = i;
  return best;
}

// Where a layer of `size` shows lifted: moved `dx` along the row and scaled about its centre. The Space bar's
// icons and the Spaces page's cards both lift this way.
inline gfx::Transform SpaceDragLiftTransform(int dx, const gfx::SizeF& size, float scale) {
  gfx::Transform transform;
  transform.Translate(dx, 0);
  transform.Translate(size.width() / 2, size.height() / 2);
  transform.Scale(scale, scale);
  transform.Translate(-size.width() / 2, -size.height() / 2);
  return transform;
}

// The place where the icon of place `item` shows while the one of place `from`
// would land at `to`: the icons between them move over to make room.
inline size_t SpaceSlotWhileDragged(size_t item, size_t from, size_t to) {
  if (item == from) return to;
  if (from < item && item <= to) return item - 1;
  if (to <= item && item < from) return item + 1;
  return item;
}

// Whether a release at `point` drops: only on what shows of the row. Anywhere
// else it calls the drag off.
inline bool SpaceDragInRow(const gfx::Rect& row, const gfx::Point& point) {
  return row.Contains(point);
}

// How far a drag with the pointer at `x` scrolls the row in one tick, more the
// nearer the end; 0 away from the ends.
inline int SpaceDragScrollStep(const gfx::Rect& row, int x) {
  const int left = std::max(0, x - row.x());
  const int right = std::max(0, row.right() - x);
  const int near = std::min(left, right);
  if (near >= kSpaceDragScrollBand) return 0;
  const int step = (kSpaceDragScrollBand - near) / 4 + 1;
  return left < right ? -step : step;
}

// Where a tick of `step` leaves a row scrolled `offset` into `content` points
// shown in `viewport`: never before its start or past its end, so a row that
// fits does not move. (ScrollView does not clamp on every platform.)
inline float SpaceDragScrollTarget(float offset, int step, int content, int viewport) {
  return std::clamp(offset + step, 0.f, static_cast<float>(std::max(0, content - viewport)));
}

}  // namespace crescent
