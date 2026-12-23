// Copyright 2026 Crescent Authors. MIT License.
// The sidebar's tab list is one scroller (owner request 2026-12-14; Arc has one): the Favorites, the pinned rows, the line and the Today
// rows scroll together. Chromium's vertical tab strip gives the pinned rows and the Today rows a scroll view each (TabStripView's
// pinned_tabs_scroll_view() and unpinned_tabs_scroll_view()), squeezed into the strip's height by CalculatePinnedContainerMainAxisSize, so a
// long list of pins scrolled in a box of its own with Today under it in another. The strip now sits in a scroll view of the sidebar's
// (VerticalTabStripRegionView::AddTabStripView), in a tall enough box that the strip's own two never overflow: the strip's layout gives
// each its whole content when its height is not bounded (tab_strip_view_layout.cc), and this one scrolls them together. Everything that
// scrolled the two (the active tab brought into view, the drag's auto-scroll, the pictures of a Space swipe) asks for it by the helpers below.
// The Space title row and the Favorites are the first rows of the pinned container; as in Arc they stay at the top of the list while the
// rows scroll up under them (crescent/sidebar_sticky_header.h), for which the list scrolls on the main thread. The footer and the Space bar
// are outside the list.
#pragma once

#include <algorithm>
#include <memory>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/events/event_handler.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/layout/layout_types.h"
#include "ui/views/view.h"
#include "ui/views/view_utils.h"

namespace crescent {

// The id of that scroll view (the one above the tab strip).
inline constexpr int kSidebarListScrollViewId = 2212;

// The sidebar's list scroller above `view` (the view itself when it is that one): null when there is none (a strip that is not in the
// sidebar, or a window whose region has not been given one yet).
inline views::ScrollView* SidebarListScrollOf(views::View* view) {
  for (views::View* up = view; up; up = up->parent()) {
    if (up->GetID() == kSidebarListScrollViewId) return views::AsViewClass<views::ScrollView>(up);
  }
  return nullptr;
}

// `scroll_view`, or the list's scroller when it has one above it: the scroll view that actually scrolls what `scroll_view` shows.
inline views::ScrollView* ScrollViewOfSidebarList(views::ScrollView* scroll_view) {
  views::ScrollView* list = scroll_view ? SidebarListScrollOf(scroll_view) : nullptr;
  return list ? list : scroll_view;
}

// The list's scroll view. A layout that leaves less to scroll (the window made taller, rows closed) moves the scroll offset back
// without running the scroll view's scrolled callbacks (ConstrainScrollToBounds in scroll_view.cc), after the contents are laid
// out: what follows the scroll offset listens for the end of each layout too. (views::ScrollView has one post-layout callback, and
// TabStripView::EnableOverflowVisuals clears it on this list.)
class SidebarListScroll : public views::ScrollView {
  METADATA_HEADER(SidebarListScroll, views::ScrollView)

 public:
  SidebarListScroll();
  ~SidebarListScroll() override;
  // (defined in subtle_scroll.cc)
  void Layout(PassKey) override;
  base::CallbackListSubscription AddLaidOutCallback(base::RepeatingClosure laid_out);

 private:
  base::RepeatingClosureList laid_out_;
};

// What the list scrolls: the tab strip, at the height all its rows need. A scroll view asks its contents how big they want to be with
// the viewport's height as the bound, and a box layout would pass that bound on to the strip, which squeezes its pinned and Today rows into
// it (the squeeze this replaces): this asks with no bound on the height, and lays the strip out at the height it answers.
class SidebarListBox : public views::View {
  METADATA_HEADER(SidebarListBox, views::View)

 public:
  SidebarListBox();
  ~SidebarListBox() override;
  // (defined in subtle_scroll.cc)
  gfx::Size CalculatePreferredSize(const views::SizeBounds& available_size) const override;
  void Layout(PassKey) override;
  // A row brought into view (the active tab, a row that takes the keyboard) comes out below the Favorites and the Space title kept
  // on top of the list, not under them; one of them is in view already. `header` is where they are laid out in what the list
  // scrolls, or empty when they scroll with the list (crescent/sidebar_sticky_header.h).
  void SetStickyHeader(const gfx::Rect& header) { sticky_header_ = header; }
  void ScrollRectToVisible(const gfx::Rect& rect) override;

 private:
  gfx::Rect sticky_header_;
};

// Told when anything scrolls the list: a wheel or trackpad scroll (with its momentum) or a scroll gesture over it or any row in it, as the
// events arrive (before the list has scrolled); this is put on the list as a pre-target handler (defined in subtle_scroll.cc). It does not
// handle the events.
class SidebarListScrollWatch : public ui::EventHandler {
 public:
  explicit SidebarListScrollWatch(base::RepeatingClosure scrolled);
  ~SidebarListScrollWatch() override;
  void OnMouseEvent(ui::MouseEvent* event) override;
  void OnScrollEvent(ui::ScrollEvent* event) override;
  void OnGestureEvent(ui::GestureEvent* event) override;

 private:
  base::RepeatingClosure scrolled_;
};

}  // namespace crescent
