// Copyright 2026 Crescent Authors. MIT License.
#pragma once

#include <algorithm>

#include "ui/gfx/geometry/rect.h"

namespace crescent {

inline constexpr int kCommandBarVisibleRows = 5;
inline constexpr int kCommandBarMaxResults = 8;
inline constexpr int kCommandBarRowHeight = 46;
inline constexpr int kCommandBarRowSpacing = 2;
inline constexpr int kCommandBarSeparatorHeight = 1;

inline constexpr int kCommandBarListHeight =
    kCommandBarVisibleRows * kCommandBarRowHeight +
    (kCommandBarVisibleRows - 1) * kCommandBarRowSpacing;

constexpr int CommandBarPanelHeight(int field_height, int padding) {
  // Padding above and below the contents and between the divider and list.
  return field_height + 3 * padding + kCommandBarSeparatorHeight + kCommandBarListHeight;
}

// Screen coordinates in whole DIPs. The horizontal anchor is the page area
// or targeted split pane. The vertical anchor is the entire browser window.
inline gfx::Rect PlaceCommandBar(const gfx::Rect& window, int anchor_center_x,
                                 const gfx::Size& panel, const gfx::Rect& work_area,
                                 int margin) {
  const int height = panel.height();
  int top = window.height() < height ? window.y() + margin
                                     : window.y() + (window.height() - height) / 2;
  const int spare = work_area.height() - height;
  if (spare < 2 * margin) {
    // Keep a fitting panel visible even when both margins cannot fit.
    // An over-height panel keeps its input row at the top margin.
    top = work_area.y() + (spare < 0 ? margin : std::min(spare, margin));
  } else {
    top = std::clamp(top, work_area.y() + margin, work_area.bottom() - margin - height);
  }
  return gfx::Rect(anchor_center_x - panel.width() / 2, top, panel.width(), height);
}

}  // namespace crescent
