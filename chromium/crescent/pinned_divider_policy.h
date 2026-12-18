// Copyright 2026 Crescent Authors. MIT License.
// The line between the pinned area and Today in the vertical sidebar. As in
// Arc it is always there, with an empty row above it when no pinned row is
// shown, so a tab pinned or unpinned with Cmd+D visibly moves across it and a
// dragged tab has somewhere to land. Pure rules for the layout
// (chrome/browser/ui/views/tabs/common/tab_strip_view_layout.cc and the
// pinned container's vertical layout); tested in sidebar_policy_smoke
// (PINNED_DIVIDER_POLICY_PASS).
#pragma once

#include <algorithm>
#include <string_view>

namespace crescent {

// The vertical strip always draws it, expanded or collapsed. Tabs on top has
// no such line (its pinned tabs share the row with the others).
constexpr bool PinnedDividerShown(bool vertical_strip) {
  return vertical_strip;
}

// The empty row where a tab dropped in an expanded Space is pinned. With no visible loose pinned rows the area ends in
// one full row of its own, AFTER everything else in it (the Space title, the Favorites hint or tiles, folders): that
// content never takes the row's height, and the line is drawn under the row. With pinned rows the rows are the drop
// target and nothing is added. `gap` separates the row from content above it (none when there is none).
struct EmptyPinDropRow {
  bool present = false;
  int top = 0;
  int height = 0;
};
constexpr EmptyPinDropRow EmptyPinDropRowFor(int content_height, int row_height, int visible_pinned_rows, int gap) {
  EmptyPinDropRow row;
  if (visible_pinned_rows > 0) return row;
  row.present = true;
  row.height = std::max(row_height, 0);
  row.top = std::max(content_height, 0) + (content_height > 0 ? std::max(gap, 0) : 0);
  return row;
}

// The pinned area's height: its content, plus the empty drop row when there is one.
constexpr int PinnedAreaHeight(int content_height, int row_height, int visible_pinned_rows, int gap) {
  const EmptyPinDropRow row = EmptyPinDropRowFor(content_height, row_height, visible_pinned_rows, gap);
  return row.present ? row.top + row.height : content_height;
}

// Where the strip's three parts sit, top to bottom: the pinned area, the line
// (`divider_top`, with `gap` above and below it) and Today (`today_top`).
struct PinnedDividerStack {
  int pinned_height = 0;
  bool shown = false;
  int divider_top = 0;
  int today_top = 0;
  // What the three leave of `available`, which Today and the pinned area share.
  int reserved = 0;
};
constexpr PinnedDividerStack StackPinnedAndToday(int pinned_height, int divider_height, int gap, bool shown) {
  PinnedDividerStack stack;
  stack.pinned_height = pinned_height;
  stack.shown = shown;
  if (!shown) {
    stack.today_top = pinned_height;
    return stack;
  }
  stack.divider_top = pinned_height + gap;
  stack.today_top = stack.divider_top + divider_height + gap;
  stack.reserved = 2 * gap + divider_height;
  return stack;
}

// The "Clear" on the line (Arc's "↓ Clear"): a text button at the line's right end, shown only while the pointer is on the
// line. Today's tabs are what it clears (kClearTodayCommand), so with none it is not shown at all; a sidebar too narrow
// to give it room (collapsed to icons) has none either.
inline constexpr int kTodayClearBandHeight = 20;
inline constexpr int kTodayClearMinWidth = 96;
// Where the band that holds it sits in the strip: centred on the line. It is a little taller than the gap the line
// stands in, so that the button has room to be read.
struct ClearLineBand {
  int top = 0;
  int height = 0;
  friend bool operator==(const ClearLineBand&, const ClearLineBand&) = default;
};
constexpr ClearLineBand ClearLineBandFor(int divider_top, int divider_height) {
  return {divider_top + divider_height / 2 - kTodayClearBandHeight / 2, kTodayClearBandHeight};
}
constexpr bool TodayClearShown(bool hovered, bool today_has_tabs, int band_width) {
  return hovered && today_has_tabs && band_width >= kTodayClearMinWidth;
}

// The Snoozed section's header is a line of its own, as Today's is: the "Snoozed N" fold button at its start, the line after it and, at its
// right end, "Wake All". It shows by the same rule as "↓ Clear": while the pointer or the keyboard is on the row, and there is something to
// wake. The row has to be wide enough for the label, the line and the button: under that width (a narrow sidebar) it is not shown.
inline constexpr int kWakeAllMinWidth = 150;
constexpr bool WakeAllShown(bool hovered, bool keyboard_on_row, int snoozed_count, int row_width) {
  return (hovered || keyboard_on_row) && snoozed_count > 0 && row_width >= kWakeAllMinWidth;
}

// What a drag over the Snoozed section says (a short refusal on the dragged row's copy): nothing can be dropped there, because a tab is
// snoozed by its menu and a time, never by where it was put. The section takes no insertion line either.
inline constexpr std::u16string_view kSnoozedDropRefusal = u"Can't snooze by dragging";

}  // namespace crescent
