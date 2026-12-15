// Copyright 2026 Crescent Authors. MIT License.
// Keys on the sidebar's tab rows (Today tabs, pins, Favorites, a folder's rows
// and split views): the up and down arrows move no selection and no keyboard
// focus through them, and Return opens none. Space and a screen reader's
// activate action still open a row; Option+Command with an arrow steps through
// the tabs, Command (and Command+Shift) with an arrow moves a row, and Tab moves
// the focus (Control and Alt on Windows and Linux). With tabs on top the keys are
// Chromium's. In a focused sidebar Up and Down still walk its other controls, as
// Chromium's do, going past the tab rows (crescent::StepPastSidebarTabRows, from
// BaseTabStripRegionView::AcceleratorPressed). Pure; tested in
// sidebar_policy_smoke (SIDEBAR_KEYS_PASS).
#pragma once

namespace crescent {

// Shift with an arrow on a tab extends the selection, and brings up the tab it
// reaches: with tabs on top only.
inline bool ArrowExtendsTabSelection(bool sidebar) { return !sidebar; }

// Whether Return on a tab shows it, for one there is something to show
// (crescent/split_row.h SplitKeyShowsPage).
inline bool TabReturnShows(bool sidebar, bool shows) { return !sidebar && shows; }

// Whether a key presses a page's row that is a button (a folder's pins, an
// imported page): as buttons do on this computer, but never Return.
inline bool SidebarRowKeyPresses(bool return_key, bool button_presses) { return button_presses && !return_key; }

// Where Up or Down takes the focus of a focused sidebar from `from`: to the next
// control that way (`next`, which goes round the sidebar) that is no tab row nor
// part of one. Nowhere, `from` itself being returned, when there is none; none
// at all, a null result, from a tab row, which the arrows leave alone.
template <typename Control, typename Next, typename InRow>
Control SidebarArrowFocus(Control from, Next next, InRow in_row) {
  if (in_row(from)) return Control();
  Control at = next(from);
  // (A sidebar has far fewer controls; a walk that never comes round ends.)
  for (int steps = 0; at != Control() && at != from && steps < 4096; ++steps, at = next(at))
    if (!in_row(at)) return at;
  return from;
}

}  // namespace crescent
