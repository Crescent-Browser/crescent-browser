// Copyright 2026 Crescent Authors. MIT License.
// The card beside a tab's row in the sidebar, as Dia's: after about a second with the pointer on a row (a pin, a pin in a folder, a tab in Today, a page
// of a split view) the page's whole title and its site, and four buttons: Pin or Unpin, Add to Favorites, Split View, Copy Link. It takes the place of
// Chromium's hover card there, which a Favorite with no preview, tabs on top and the keyboard's focus keep. The rules are in row_card_policy.h.
// Compiled with the browser view; the rows call it (TabView in patch 0006, folder_views.cc).
#pragma once

namespace tabs {
class TabInterface;
}
namespace views {
class View;
}

namespace crescent {

// The pointer entered (`entered`) or left `row`, which shows `tab`. `synthesized`: the row slid under a still pointer, which opens nothing; the next
// real move over it does (RowCardMoved).
void RowCardHover(views::View* row, const tabs::TabInterface* tab, bool entered, bool synthesized);
void RowCardMoved(views::View* row, const tabs::TabInterface* tab, bool synthesized);

// The card that shows goes, and one that waits to open does not: a drag has begun, the list has scrolled, or something else takes its place.
void CloseRowCard();

}  // namespace crescent
