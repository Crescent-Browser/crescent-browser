// Copyright 2026 Crescent Authors. MIT License.
// Native Skia renderer for the Prism logo and faceted Prism surfaces. The
// crescent mesh, palette, lighting and resting pose are a direct port of
// design/prism-engine.js so native marks match the WebUI and icon exports.
#pragma once
#include "crescent/appearance.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "third_party/skia/include/core/SkPath.h"
#include "ui/gfx/geometry/rect_f.h"

namespace cc {
class PaintFlags;
}

namespace gfx {
class Canvas;
class ImageSkia;
}  // namespace gfx

namespace crescent {

// Draws the faceted crescent centred in `bounds` at the resting pose.
// `scale` is a fraction of the shorter side, as in drawMark().
void PaintPrismMark(gfx::Canvas* canvas, const gfx::RectF& bounds,
                    AppearanceMode mode, float scale = 0.42f, bool edges = true);

// Mark on a transparent (or solid) square, for favicons.
SkBitmap BuildPrismMarkBitmap(AppearanceMode mode, int size, SkColor background);

// --- Prism surfaces -------------------------------------------------------
// Anti-aliased solid fill (gfx::Canvas::DrawRect(RectF, SkColor) only strokes).
void FillPrismRect(gfx::Canvas* canvas, const gfx::RectF& rect, SkColor color);
// Rectangle with chamfered (cut) top-left and bottom-right corners.
SkPath PrismChamferPath(const gfx::RectF& bounds, float cut);
// Fills a chamfered plane and draws its bevel: light top/left/top-left cut,
// dark right/bottom/bottom-right cut.
void PaintPrismPlane(gfx::Canvas* canvas, const gfx::RectF& bounds, float cut,
                     SkColor fill, SkColor bevel_light, SkColor bevel_dark);
// Two-tone hard 135° facet split clipped to `shape`: `light` on the top-left
// half, `base` on the bottom-right half. No gradient.
void PaintFacetSplit(gfx::Canvas* canvas, const SkPath& shape,
                     const gfx::RectF& bounds, SkColor light, SkColor base);
// The single permitted gradient: a horizontal spectral (or titanium) hairline.
void PaintPrismHairline(gfx::Canvas* canvas, const gfx::RectF& line,
                        AppearanceMode mode, SkAlpha alpha = 0xFF);
// The hairline's gradient, from x = `from` to x = `to`, as what `flags` paint with, for a shape of the caller's own.
void SetPrismHairlineGradient(cc::PaintFlags* flags, float from, float to, AppearanceMode mode, SkAlpha alpha = 0xFF);
// Low-poly "facet field" wash (deterministic) clipped to `bounds`, tinted by
// two colours over a void base. Used sparingly for branded surfaces.
void PaintFacetField(gfx::Canvas* canvas, const gfx::RectF& bounds,
                     SkColor a, SkColor b, SkColor depth, float cell,
                     uint32_t seed, float fade, float strength);

}  // namespace crescent
