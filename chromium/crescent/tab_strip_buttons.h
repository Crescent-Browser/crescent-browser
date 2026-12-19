// Copyright 2026 Crescent Authors. MIT License.
// Declarations only; defined in crescent/tab_strip_buttons.cc, compiled into
// //chrome/browser/ui/views/frame:browser_view.
#pragma once

#include <memory>

class BrowserWindowInterface;
namespace views {
class View;
}

namespace crescent {

// The buttons at the end of the tab strip (tabs on top): downloads, Spaces,
// Clear Today and the menu.
std::unique_ptr<views::View> CreateTabStripButtons(BrowserWindowInterface* browser);

// The sidebar's line between the pinned tabs and Today shows "↓ Clear" at its right end while the pointer is on it
// (crescent/pinned_divider_policy.h): it clears Today as the Clear Today command does. A view of the tab strip, found
// by this id, that the strip's layout puts over the line.
inline constexpr int kTodayClearLineViewId = 2213;
std::unique_ptr<views::View> CreateTodayClearLine(BrowserWindowInterface* browser);

// The sidebar's first row of Today, always there: "New Tab", which opens the Command Bar as Cmd+T does
// (crescent/pinned_divider_policy.h). A view of the tab strip and not of Today's tabs, found by this id, that the strip's
// layout puts between the line and Today: no drag, selection or Clear Today takes it for a tab.
inline constexpr int kTodayNewTabRowViewId = 2214;
std::unique_ptr<views::View> CreateTodayNewTabRow(BrowserWindowInterface* browser);

}  // namespace crescent
