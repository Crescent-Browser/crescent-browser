// Copyright 2026 Crescent Authors. MIT License.
#pragma once

#include "crescent/sidebar_reveal_policy.h"  // ScopedNoSidebarReveal, used where the blank survivor tab is opened

class BrowserWindowInterface;

namespace content {
class NavigationEntry;
class WebContents;
}  // namespace content

namespace tabs {
class TabInterface;
}

namespace crescent {

// A close can select this tab without switching Spaces or reopening a closed pin.
bool CanSelectAfterTabClose(BrowserWindowInterface* browser, tabs::TabInterface* tab);

// Keep the empty Space visible when its last open page closes or unloads.
void ShowBlankAfterTabClose(BrowserWindowInterface* browser);

void MarkLastTabBlank(content::NavigationEntry& entry);
bool HasLastTabBlankMark(const content::NavigationEntry& entry);

// Called after marking the new pending entry or installing restored entries.
void ObserveLastTabBlank(content::WebContents& contents);

}  // namespace crescent
