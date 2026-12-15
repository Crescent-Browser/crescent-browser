// Copyright 2026 Crescent Authors. MIT License.
// The pinned section's visible band. A top-level folder far from what the
// sidebar shows is swapped for an empty placeholder of the same height, so a
// large imported library (hundreds of folders, thousands of pins) does not
// keep every row built. A folder is built again once it comes within one
// screen of the visible area and released once it is more than two screens
// away; the gap between the two is the hysteresis, and the visible area is
// rounded to quarter-screen steps so small scrolls change nothing. Nothing is
// released while it is held (a drag, a menu or popup from a row, keyboard
// focus in it). Pure, unit-tested in sidebar_policy_smoke.
#pragma once
#include <algorithm>

namespace crescent {

struct VisibleBand {
  int top = 0;     // The visible area's top, in the section's coordinates.
  int height = 0;  // The visible area's height.
};

// The visible area rounded to quarter-screen steps (top and bottom widened to
// the step around them).
inline VisibleBand QuantizeVisibleBand(VisibleBand band) {
  if (band.height <= 0) return band;
  const int step = std::max(1, band.height / 4);
  const int top = std::max(0, band.top) / step * step;
  const int bottom = (std::max(0, band.top) + band.height + step - 1) / step * step;
  return {top, bottom - top};
}

// Whether a folder spanning [top, bottom) should be built. `built`: whether it
// is now; `held`: something in it is in use. With no visible area known yet,
// everything is built.
inline bool ShouldBuildFolder(bool built, int top, int bottom, VisibleBand band, bool held) {
  if (band.height <= 0 || (built && held)) return true;
  const VisibleBand q = QuantizeVisibleBand(band);
  const int screen = band.height;
  auto overlaps = [&](int from, int to) { return bottom > from && top < to; };
  if (built) return overlaps(q.top - 2 * screen, q.top + q.height + 2 * screen);
  return overlaps(q.top - screen, q.top + q.height + screen);
}

}  // namespace crescent
