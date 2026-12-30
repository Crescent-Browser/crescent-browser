// Copyright 2026 Crescent Authors. MIT License.
// Keep Loaded and Unload for a tab (port plan U3). Defined in residency.cc,
// compiled into //chrome/browser/ui/views/frame:browser_view.
#pragma once

#include <optional>

#include "crescent/residency_policy.h"

namespace content { class WebContents; }
namespace tabs { class TabInterface; }

namespace crescent {

// Sets the Keep Loaded flag (crescent/keep_loaded.h) and saves it with the
// tab's session data. Defined in chrome/browser/ui/tabs/crescent_stash.cc.
void SetKeepLoaded(content::WebContents* contents, bool kept);

// Whether closing the page could make it ask "Leave site?": a frame with a beforeunload handler, in a page that has had a user gesture (or has no record). Unload and pagehide handlers never ask.
bool PageMayAskBeforeLeaving(content::WebContents* contents);

// Whether text a person typed is kept with the page's entry in the tab's history: what a page that is not loaded, or that got its forms back after a start, holds. It may come back with the page when that is opened
// again, and it may not (the page can have changed).
bool HoldsDraft(content::WebContents* contents);
// Whether a person typed into the page since it was loaded. Of any page, a tab's or not (a Peek's).
bool EditedByPerson(content::WebContents* contents);

// The facts the residency rules need, read from the live tab.
ResidencyFacts TabResidencyFacts(tabs::TabInterface* tab);

// Keep Loaded: persisted with the tab, honoured by automatic discards,
// freezing and closing a pin. Turning it on also unfreezes the page.
bool IsTabKeptLoaded(tabs::TabInterface* tab);
void SetTabKeptLoaded(tabs::TabInterface* tab, bool kept);

// Why the user's Unload can't run on this tab, if it can't.
std::optional<UnloadBlock> TabUnloadBlock(tabs::TabInterface* tab);

// Whether the browser may unload this page on its own (short of memory, or idle for hours: DiscardEligibilityPolicy, patch 0008). Chromium's own checks miss a visible
// split view, a page that asks before leaving and a page with a Peek over it. True for a page that is no tab, which Chromium's checks answer for.
bool MayUnloadOnItsOwn(content::WebContents* contents);

// Whether the page is never unloaded unless the person asks for it: Keep Loaded, or a Favorite. DiscardEligibilityPolicy (patch 0008) asks this before anything else, also when memory is short.
bool StaysLoaded(content::WebContents* contents);

// Releases the page and keeps the tab. Returns false if it is protected.
bool UnloadTab(tabs::TabInterface* tab);

// Unload Tab and Close in the menu of a Favorite: its page unloads and it goes back to its saved address, as a pin does with the Close Tab key. A page that asks before leaving is asked first.
void UnloadFavorite(tabs::TabInterface* tab);
// Whether that is what the close going on is for (TabStripModel::CloseWebContents), also after the page's question was answered with yes; and that it is done.
bool UnloadAsked(content::WebContents* contents);
void UnloadAskedDone(content::WebContents* contents);

}  // namespace crescent
