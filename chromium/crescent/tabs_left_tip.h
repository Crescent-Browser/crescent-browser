// Copyright 2026 Crescent Authors. MIT License.
// "Running out of room up here? Try tabs on the left.": a bubble under the right
// end of the tab strip, shown once ever, the first time most Today tabs have no
// room for their names (crescent/tabs_left_tip_policy.h). A short film drawn
// here shows what the sidebar does; "Sure" moves the Profile's tabs there, and
// "Dismiss", "×" and Esc close it. It never takes the keyboard when it appears.
// Defined in tabs_left_tip.cc, compiled into
// //chrome/browser/ui/views/frame:browser_view.
#pragma once

namespace views {
class View;
}

namespace crescent {

// The top tab strip `strip` (the horizontal tab strip's region view) has been
// laid out: shows the bubble once it is due, and keeps a shown one under the
// last tabs.
void ConsiderTabsLeftTip(views::View* strip);

}  // namespace crescent
