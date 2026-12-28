// Copyright 2026 Crescent Authors. MIT License.
// The row at the top of the sidebar naming the shown Space (space_menu.cc, SpaceTitleRow), like Arc's: the whole
// row is highlighted under the pointer, and its "⋯" (the Space menu) is drawn only then, while the keyboard is on
// the row or the button, and while the menu is open. A Space's card on the Library's Spaces page has the same row, with the same
// sizes (library_views.cc, CardTitleRow). Pure; checked by sidebar_policy_smoke (SPACE_TITLE_ROW_PASS).
#pragma once

namespace crescent {

inline constexpr int kSpaceTitleRowRadius = 6;
// The row in the list: its margins, what is inside it, and the fonts of the emoji and the name (points over the text's own size).
inline constexpr int kSpaceTitleMarginV = 2, kSpaceTitleMarginH = 8;
inline constexpr int kSpaceTitleTop = 8, kSpaceTitleStart = 8, kSpaceTitleBottom = 6, kSpaceTitleEnd = 4;
inline constexpr int kSpaceTitleGap = 6;
inline constexpr int kSpaceTitleIconDelta = 4, kSpaceTitleNameDelta = 2;
inline constexpr int kSpaceTitleOptionsWidth = 28, kSpaceTitleOptionsHeight = 26;
// The highlight, centred on the content, which sits below the middle of the row.
inline constexpr int kSpaceTitleHighlightTop = 4, kSpaceTitleHighlightBottom = 2;

// Whether the row is highlighted and shows "⋯".
inline bool SpaceTitleRowActive(bool pointer_inside, bool focus_within, bool menu_open) {
  return pointer_inside || focus_within || menu_open;
}

}  // namespace crescent
