// Copyright 2026 Crescent Authors. MIT License.
// The marks of a drop among the sidebar's rows: the insertion line, with a ring at its start, and the outline round what it goes into. Drawn here for the sidebar
// (folder_views.cc, SidebarDropIndicator) and for the cards of the Library's Spaces page (library_views.cc, BoardDropMark).
#pragma once
#include <algorithm>

#include "cc/paint/paint_flags.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/geometry/size.h"

namespace crescent {

// How tall the view of a line is (the line is in its middle).
inline constexpr int kDropLineHeight = 8;

inline void PaintDropLine(gfx::Canvas* canvas, const gfx::Size& size, SkColor color) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(color);
  const float mid = size.height() / 2.f;
  canvas->DrawRoundRect(gfx::RectF(6, mid - 1, std::max(0, size.width() - 8), 2), 1, flags);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(1.5f);
  canvas->DrawCircle(gfx::PointF(4, mid), 2.5f, flags);
}

inline void PaintDropOutline(gfx::Canvas* canvas, const gfx::Size& size, SkColor color) {
  gfx::RectF bounds{gfx::SizeF(size)};
  bounds.Inset(1);
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(SkColorSetA(color, 40));
  canvas->DrawRoundRect(bounds, 8, flags);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(1.5f);
  flags.setColor(SkColorSetA(color, 210));
  canvas->DrawRoundRect(bounds, 8, flags);
}

}  // namespace crescent
