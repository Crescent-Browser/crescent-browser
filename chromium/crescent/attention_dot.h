// Copyright 2026 Crescent Authors. MIT License.
// The attention dot of the sidebar: the dot a pinned page or a Favorite shows when its page wants you (unread mail in its title, a due
// snooze). It is Arc's: red, with a thin ring in the row's own colour so it reads on any favicon, and the favicon stays whole (Chromium's
// own indicator cuts a notch out of it and paints the theme's accent colour). A Favorites tile shows it a little out from its favicon's
// bottom-right corner; a row shows it on the favicon's own corner (TabIcon paints that one).
// Standard library only, so tools/check-policy-smokes.sh runs it (attention_dot_smoke.cc).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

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
inline constexpr float kFaviconHalf = 8.0f;  // The favicon is 16 wide, centred in the tile.
// How far out from the favicon's bottom-right corner the dot's centre is, as Arc has it: clearly apart from the icon, close enough to read as its
// badge. (On a 55 x 44 tile of a four-column grid that is by the tile's own corner.)
inline constexpr float kTileDotOutRight = 10.0f;
inline constexpr float kTileDotOutDown = 5.0f;

// Where a Favorites tile of `width` x `height` shows the dot (mirrored in a right-to-left sidebar): at a fixed distance from the centred favicon's
// bottom-right corner, whatever the tile's width (a lone Favorite's tile is the whole row), and never outside the tile where it is narrow.
inline constexpr AttentionDot FavoriteTileDot(int width, int height, bool rtl) {
  const float w = static_cast<float>(std::max(width, 0));
  const float h = static_cast<float>(std::max(height, 0));
  const float outer = kTileDotRadius + kTileDotRing;
  float x = w / 2 + kFaviconHalf + kTileDotOutRight;
  float y = h / 2 + kFaviconHalf + kTileDotOutDown;
  x = std::max(std::min(x, w - outer), outer);
  y = std::max(std::min(y, h - outer), outer);
  return {rtl ? w - x : x, y, kTileDotRadius, kTileDotRing};
}

// Where a row shows it: on the bottom-right corner of its favicon (bottom-left right to left), whose top-left corner is (`icon_x`, `icon_y`), drawn in a
// little so that the dot and its ring end where the icon's own padding does.
inline constexpr float kRowDotRadius = 3.5f;
inline constexpr float kRowDotRing = 1.0f;
inline constexpr float kRowDotInset = 1.5f;
inline constexpr AttentionDot RowIconDot(int icon_x, int icon_y, bool rtl) {
  constexpr float kIcon = 2 * kFaviconHalf;
  return {static_cast<float>(icon_x) + (rtl ? kRowDotInset : kIcon - kRowDotInset), static_cast<float>(icon_y) + kIcon - kRowDotInset, kRowDotRadius, kRowDotRing};
}

// Whether a tile or row shows the dot at all: the page wants attention, and the icon is not showing its loading animation or a crashed page's
// icon in its place (TabIcon paints no indicator then either).
inline constexpr bool ShowsAttentionDot(bool wants_attention, bool loading, bool crashed) {
  return wants_attention && !loading && !crashed;
}

// What a row says of its page: the dot, and the sound (or camera, ...; tabs::TabAlert, -1 for none).
struct PageMarks {
  bool attention = false;
  int alert = -1;
  constexpr bool operator==(const PageMarks&) const = default;
};
// Of several pages, for one row that speaks for them: the dot when any has it, and what `first` is (the speaker) before any other alert.
inline constexpr PageMarks MarksTogether(PageMarks all, const PageMarks& one, int first) {
  all.attention |= one.attention;
  if (one.alert >= 0 && (all.alert < 0 || one.alert == first)) all.alert = one.alert;
  return all;
}
// What is in a shut folder, in outline order and at any depth: a pin's row, or a folder's with what it holds deeper after it.
struct RowInFolder {
  size_t depth = 0;
  bool folder = false;
  bool speaks = false;  // It is in view and shows its marks: a pin's row, or a shut folder's for what is in it.
  PageMarks marks;      // A pin's.
};
// What the folder's own row shows: of the pins in it that no other row in view shows, so that one alert is never drawn twice.
inline PageMarks MarksOutOfView(const std::vector<RowInFolder>& inside, int first) {
  PageMarks all;
  for (size_t i = 0; i < inside.size(); ++i) {
    const RowInFolder& row = inside[i];
    if (!row.folder && !row.speaks) all = MarksTogether(all, row.marks, first);
    if (row.folder && row.speaks)
      while (i + 1 < inside.size() && inside[i + 1].depth > row.depth) ++i;
  }
  return all;
}

}  // namespace crescent
