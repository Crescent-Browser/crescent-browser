// Copyright 2026 Crescent Authors. MIT License.
// The row at the top of the sidebar naming the shown Space (space_menu.cc, SpaceTitleRow), like Arc's: the whole
// row is highlighted under the pointer, and its "⋯" (the Space menu) is drawn only then, while the keyboard is on
// the row or the button, and while the menu is open. Pure; checked by sidebar_policy_smoke (SPACE_TITLE_ROW_PASS).
#pragma once

namespace crescent {

inline constexpr int kSpaceTitleRowRadius = 6;

// Whether the row is highlighted and shows "⋯".
inline bool SpaceTitleRowActive(bool pointer_inside, bool focus_within, bool menu_open) {
  return pointer_inside || focus_within || menu_open;
}

}  // namespace crescent
