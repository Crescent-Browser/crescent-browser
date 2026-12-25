// Copyright 2026 Crescent Authors. MIT License.
// The painter of the command bar's panel (command_bar_look.h).
#include "crescent/command_bar_look.h"

#include <vector>

#include "cc/paint/paint_flags.h"
#include "cc/paint/paint_shader.h"
#include "crescent/prism_mark.h"
#include "third_party/skia/include/core/SkColor.h"
#include "third_party/skia/include/core/SkPath.h"
#include "third_party/skia/include/core/SkPoint.h"
#include "third_party/skia/include/core/SkRRect.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/geometry/skia_conversions.h"

namespace crescent {
namespace {

// What the line is painted with, over the width of `bounds`.
void SetLineColours(cc::PaintFlags* flags, const gfx::RectF& bounds, const CommandBarLook& look) {
  if (look.line == BarLine::kSpectrum) {
    SetPrismHairlineGradient(flags, bounds.x(), bounds.right(), look.mode);
    return;
  }
  if (look.colors.count < 2) {
    flags->setColor(SkColor(look.colors.color[0]));
    return;
  }
  std::vector<SkColor4f> colors;
  std::vector<SkScalar> places;
  for (size_t i = 0; i < look.colors.count; ++i) {
    colors.push_back(SkColor4f::FromColor(SkColor(look.colors.color[i])));
    places.push_back(static_cast<float>(i) / static_cast<float>(look.colors.count - 1));
  }
  const SkPoint ends[2] = {SkPoint::Make(bounds.x(), 0), SkPoint::Make(bounds.right(), 0)};
  flags->setShader(cc::PaintShader::MakeLinearGradient(ends, colors.data(), places.data(), static_cast<int>(colors.size()), SkTileMode::kClamp));
}

}  // namespace

void PaintCommandBarPanel(gfx::Canvas* canvas, const gfx::RectF& bounds, const CommandBarLook& look) {
  cc::PaintFlags fill;
  fill.setAntiAlias(true);
  fill.setColor(SkColor(look.panel));
  canvas->DrawRoundRect(bounds, look.radius, fill);
  if (look.line != BarLine::kNone && !look.all_round) {
    // Along the top; it follows the curve of the corners.
    canvas->Save();
    canvas->ClipPath(SkPath::RRect(SkRRect::MakeRectXY(gfx::RectFToSkRect(bounds), look.radius, look.radius)), true);
    cc::PaintFlags line;
    line.setAntiAlias(true);
    SetLineColours(&line, bounds, look);
    canvas->DrawRect(gfx::RectF(bounds.x(), bounds.y(), bounds.width(), look.line_width), line);
    canvas->Restore();
  }
  const CommandBarStroke stroke = CommandBarStrokeOf(look);
  if (stroke.width <= 0) return;
  cc::PaintFlags edge;
  edge.setAntiAlias(true);
  edge.setStyle(cc::PaintFlags::kStroke_Style);
  edge.setStrokeWidth(stroke.width);
  if (look.all_round) SetLineColours(&edge, bounds, look);
  else edge.setColor(SkColor(look.outline));
  gfx::RectF middle = bounds;
  middle.Inset(stroke.width / 2);
  // Kept inside the panel's shape: a stroke wider than twice the radius, which has square corners on its outer side, and one thinner than a point, which
  // Skia draws as a hairline a whole pixel wide where a point is one pixel.
  const bool clipped = look.radius < stroke.width / 2 || stroke.width < 1;
  if (clipped) {
    canvas->Save();
    canvas->ClipPath(SkPath::RRect(SkRRect::MakeRectXY(gfx::RectFToSkRect(bounds), look.radius, look.radius)), true);
  }
  canvas->DrawRoundRect(middle, stroke.radius, edge);
  if (clipped) canvas->Restore();
}

}  // namespace crescent
