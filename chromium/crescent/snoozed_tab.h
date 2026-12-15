// Copyright 2026 Crescent Authors. MIT License.
// Declarations only; defined in crescent/snoozed_tab.cc, compiled into //chrome/browser/ui/views/frame:browser_view. The tab strip (patch 0006) tells the Snoozed entry how much room it has.
#pragma once

namespace views {
class View;
}

namespace crescent {

// The room, in pixels, the strip leaves the Snoozed entry (what is left of its width after the tabs at their narrowest, the new tab button and the buttons at its end): the entry takes the
// widest of its forms that fits, dropping the time first and then the title (crescent/snoozed_tab_policy.h SnoozedTabFormFor). A view that is not the entry is left alone.
void FitSnoozedTab(views::View* entry, int room);

}  // namespace crescent
