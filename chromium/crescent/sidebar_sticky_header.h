// Copyright 2026 Crescent Authors. MIT License.
// Arc keeps the top of the sidebar where it is while the list scrolls: the Favorites (or their empty "Drag to add Favorites"
// card) and the Space's title row stay on top, and the pinned and Today rows scroll up under them.
//
// They are the first rows of the pinned container (PinnedTabContainerView), which is the content of the strip's pinned scroll
// view, and the strip is what the sidebar's one list scroller scrolls (crescent/sidebar_list_scroll.h). Nothing is moved out of
// the strip: as the list scrolls past the header's top, the header's views are translated down by as much, so they stay at the
// top of the list, drawn over the rows on a copy of the sidebar's backdrop. They can go down only as far as the container's
// bottom (its box clips them); once the pinned rows are all scrolled away, the whole pinned box goes down with them instead, its
// rows then all above the header's bottom, under it.
//
// The list is scrolled on the main thread while the pinned container is in it (ScrollView::EnableScrollSynchronization), so each
// scroll moves the header in the same frame as the rows; the compositor's scrolling would let it trail them.
#pragma once

#include <algorithm>

namespace crescent {

// How far the header and the pinned box are moved down, in pixels.
struct StickyHeaderShift {
  int header = 0;  // The header's views, inside the pinned container.
  int box = 0;     // The pinned scroll view, in the strip.
  bool stuck() const { return header + box > 0; }
  bool operator==(const StickyHeaderShift&) const = default;
};

// `scrolled_past` is how far the list's scroll offset is past the header's top (negative while the header is in view where it
// is); `header_height` its height; `box_height` the pinned container's height (header, pinned rows, folders and the drop row);
// `viewport_height` the list's visible height. A header taller than half the list scrolls with it: kept on top it would leave
// little or no room for the rows.
inline StickyHeaderShift StickyHeaderShiftFor(int scrolled_past, int header_height, int box_height, int viewport_height) {
  if (scrolled_past <= 0 || header_height <= 0 || header_height * 2 > viewport_height) return {};
  const int room = std::max(0, box_height - header_height);
  const int header = std::min(scrolled_past, room);
  return {header, scrolled_past - header};
}

}  // namespace crescent
