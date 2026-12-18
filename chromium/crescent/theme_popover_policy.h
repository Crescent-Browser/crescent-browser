// Copyright 2026 Crescent Authors. MIT License.
// Where the "Sidebar appearance" popover goes when the Welcome window opens it, and how it is laid out (space_theme_editor.cc: ShowProfileThemeEditor). Welcome's right half is a live mock-up of the
// theme, so the popover that edits the theme sits over the LEFT half, vertically centred on the window and inside the screen, and never covers the right half; if the window is too narrow for
// the header to fit in one row there, the mode switch moves down to the colour field's row. Pure (plain integers), so that tools/check-policy-smokes.sh checks it with no Chromium build.
#pragma once

#include <algorithm>

namespace crescent::theme_popover {

// A rectangle in screen coordinates (y grows downwards).
struct Box {
  int x = 0, y = 0, width = 0, height = 0;
  constexpr int right() const { return x + width; }
  constexpr int bottom() const { return y + height; }
  friend constexpr bool operator==(const Box&, const Box&) = default;
};

// The popover's measures, in points. The popover is a bubble with a margin round its contents; inside, from the top:
//  - the header row, kHeaderHeight high: the title on the left; on the right the mode switch (three kModeButton buttons), Shuffle and Undo (kToolButton), and Done (kDoneButton);
//  - kRowGap, then the body, which scrolls when it is taller than the room: the colour field (kFieldHeight) with its − and + row, the themes, the colours of the look, the glow and grain, the textures.
inline constexpr int kMargin = 12;       // between the popover's edge and its contents
inline constexpr int kRowGap = 10;       // between rows
inline constexpr int kHeaderHeight = 32; // the header row
inline constexpr int kModeButtonWidth = 30, kModeButtonHeight = 28;
inline constexpr int kToolButtonWidth = 30, kToolButtonHeight = 28;
inline constexpr int kDoneButtonWidth = 56, kDoneButtonHeight = 28;
inline constexpr int kFieldHeight = 190;  // the colour field, as it always was
inline constexpr int kBodyMinHeight = 160;
inline constexpr int kBodyMaxHeight = 440;
// Space kept between the popover and the edge of the half it sits in, and between the popover and the screen's edge.
inline constexpr int kGap = 12;

// The most the body may show before it scrolls, for a screen whose work area is `work_height` high: what is left of the screen after the header, the margins and the gaps, and no more than kBodyMaxHeight.
inline constexpr int BodyMax(int work_height) {
  const int room = work_height - 2 * kGap - 2 * kMargin - kHeaderHeight - kRowGap;
  return std::clamp(room, kBodyMinHeight, kBodyMaxHeight);
}

// Whether the header fits in one row inside the left half of a window `window_width` wide: its own width (`header_width`, measured) with the popover's margins and gaps must be no wider than half the window.
// When it does not, the mode switch goes to the row of the colour field's − and + (the header keeps the title, Shuffle, Undo and Done): never a row of its own.
inline constexpr bool HeaderFits(int window_width, int header_width) { return header_width + 2 * kMargin + 2 * kGap <= window_width / 2; }

// The popover (`width` by `height`, its shadow included) over the left half of `window`: centred across that half and vertically centred on the window, then kept inside `work_area` (the screen less
// the menu bar and the Dock). Never over the right half: its right edge stays at the window's middle at most, and a popover wider than the half starts at the window's left edge (covering as little as
// can be) rather than at the middle. Vertical room wins over centring: a popover taller than the screen starts at the screen's top.
inline constexpr Box LeftHalfPlacement(const Box& window, const Box& work_area, int width, int height) {
  const int half = window.width / 2;
  // Across: centred in the left half, which leaves at least kGap to the window's edge and to the middle whenever it fits there with that much to spare; if it does not, it
  // starts at the window's edge.
  int left = window.x + (half - width) / 2;
  if (width > half - 2 * kGap) left = window.x;
  // Down: centred on the window.
  int top = window.y + (window.height - height) / 2;
  // Inside the screen, both ways (the top wins when the popover is taller than the room).
  left = std::min(left, work_area.right() - width);
  left = std::max(left, work_area.x);
  top = std::min(top, work_area.bottom() - height);
  top = std::max(top, work_area.y);
  return Box{left, top, width, height};
}

}  // namespace crescent::theme_popover
