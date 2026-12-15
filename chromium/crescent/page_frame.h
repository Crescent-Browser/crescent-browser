// Copyright 2026 Crescent Authors. MIT License.
// Appearance expansion, part 1 (port plan later backlog; the Crest study's
// Appearance row): how the page sits in the window, and the default page
// zoom offered in Settings › Appearance. Pure; tested in theme_smoke
// (PAGE_FRAME_PASS). Applied by ThemeContentInset/Radius (theme_apply.cc).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <vector>

namespace crescent {

// Per Profile: 0 a rounded card with the theme's margin (the default), 1 a
// square card with the same margin, 2 edge to edge (no margin, no corners).
// Windows with the expanded sidebar only (the others show no card), and not
// Split View, which keeps its own pane gaps and corners.
inline constexpr char kPageFramePref[] = "crescent.appearance.page_frame";
enum class PageFrame { kCard = 0, kSquare = 1, kEdge = 2 };

inline PageFrame ParsePageFrame(int value) {
  return value == 1 ? PageFrame::kSquare : value == 2 ? PageFrame::kEdge : PageFrame::kCard;
}
// The margin around the page, given the theme's.
inline int PageFrameInset(PageFrame frame, int theme_inset) {
  return frame == PageFrame::kEdge ? 0 : theme_inset;
}
// The page's corner radius, given the theme's.
inline int PageFrameRadius(PageFrame frame, int theme_radius) {
  return frame == PageFrame::kCard ? theme_radius : 0;
}

// The default page zoom choices, as zoom factors (1.0 is 100%): Chromium's
// own preset steps from 67% to 200%, exactly, so ⌘+ and ⌘− step on from the
// default without an extra stop.
inline constexpr std::array<double, 10> kPageZoomFactors = {2.0 / 3.0, 0.75, 0.8, 0.9, 1.0,
                                                            1.1,       1.25, 1.5, 1.75, 2.0};

// Zoom factors this close are the same choice (blink::ZoomValuesEqual).
inline bool SamePageZoom(double a, double b) {
  return std::abs(a - b) <= 0.001;
}

// The choices to offer when the default is `current`: the steps, plus
// `current` in order when it isn't one of them (a default set elsewhere), so
// the list shows the real default and choosing it changes nothing.
inline std::vector<double> PageZoomChoices(double current) {
  std::vector<double> choices(kPageZoomFactors.begin(), kPageZoomFactors.end());
  if (!std::isfinite(current) || current <= 0) return choices;
  for (double choice : choices)
    if (SamePageZoom(choice, current)) return choices;
  choices.insert(std::ranges::upper_bound(choices, current), current);
  return choices;
}

// The index of `current` in `choices`, if it is there.
inline std::optional<size_t> PageZoomIndex(const std::vector<double>& choices, double current) {
  for (size_t i = 0; i < choices.size(); ++i)
    if (SamePageZoom(choices[i], current)) return i;
  return std::nullopt;
}

// "67%", "125%": a choice as Settings shows it.
inline int PageZoomPercent(double factor) {
  return static_cast<int>(std::lround(factor * 100));
}

// Whether `choices[index]` rounds to the same percent as another choice (a
// default set elsewhere, 0.67 next to 2/3), so Settings shows it in tenths.
inline bool PageZoomNeedsTenths(const std::vector<double>& choices, size_t index) {
  for (size_t i = 0; i < choices.size(); ++i)
    if (i != index && PageZoomPercent(choices[i]) == PageZoomPercent(choices[index])) return true;
  return false;
}
// The choice in tenths of a percent: 670 for 0.67.
inline int PageZoomTenths(double factor) {
  return static_cast<int>(std::lround(factor * 1000));
}

}  // namespace crescent
