// Copyright 2026 Crescent Authors. MIT License.
// The attention dot of the sidebar: the dot a pinned page or a Favorite shows when its page wants you (unread mail in its title, a due
// snooze). It is Arc's: red, with a thin ring in the row's own colour so it reads on any favicon, and the favicon stays whole (Chromium's
// own indicator cuts a notch out of it and paints the theme's accent colour). A Favorites tile shows it near its bottom-right corner, clear
// of the favicon; a row shows it on the favicon's own corner (TabIcon paints that one, with the numbers in tab_icon.cc).
// Standard library only, so tools/check-policy-smokes.sh runs it.
#pragma once

#include <algorithm>
#include <cstdint>

namespace crescent {

// iOS's system red: #FF3B30 on a light sidebar, #FF453A on a dark one.
inline constexpr uint32_t kAttentionRed = 0xFFFF3B30;
inline constexpr uint32_t kAttentionRedOnDark = 0xFFFF453A;

inline constexpr uint32_t AttentionRedFor(bool dark_background) {
  return dark_background ? kAttentionRedOnDark : kAttentionRed;
}

// A circle: centre in the tile's own coordinates (from its top-left corner), the red disc's radius, and the ring's width outside it.
struct AttentionDot {
  float x = 0;
  float y = 0;
  float radius = 0;
  float ring = 0;
  constexpr float Outer() const { return radius + ring; }
  constexpr bool operator==(const AttentionDot&) const = default;
};

inline constexpr float kTileDotRadius = 4.0f;
inline constexpr float kTileDotRing = 1.5f;
// From the tile's right and bottom edges to the dot's centre.
inline constexpr float kTileDotEdge = 9.0f;
inline constexpr float kFaviconHalf = 8.0f;  // The favicon is 16 wide, centred in the tile.

// Where a Favorites tile of `width` x `height` shows the dot (mirrored in a right-to-left sidebar): by its bottom-right inner corner, clear of
// the centred favicon where the tile is wide enough for that, and never outside the tile where it is not.
inline constexpr AttentionDot FavoriteTileDot(int width, int height, bool rtl) {
  const float w = static_cast<float>(std::max(width, 0));
  const float h = static_cast<float>(std::max(height, 0));
  const float outer = kTileDotRadius + kTileDotRing;
  // Right of the favicon's right edge, with a pixel and a half to spare; a narrow tile has less room than that, so the dot comes back in.
  float x = std::max(w - kTileDotEdge, w / 2 + kFaviconHalf + outer + 1.5f);
  x = std::min(x, w - outer);
  float y = std::min(h - kTileDotEdge, h - outer);
  y = std::max(y, outer);
  return {rtl ? w - x : x, y, kTileDotRadius, kTileDotRing};
}

// Whether the dot is shown at all: the page wants attention, and the tile is not showing the loading animation in its place.
inline constexpr bool ShowsAttentionDot(bool wants_attention, bool loading) { return wants_attention && !loading; }

}  // namespace crescent
