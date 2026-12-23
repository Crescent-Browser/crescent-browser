// Copyright 2026 Crescent Authors. MIT License.
// Keep Loaded and Unload for a tab (port plan U3). Defined in residency.cc,
// compiled into //chrome/browser/ui/views/frame:browser_view.
#pragma once

#include <optional>
#include <string>

#include "crescent/residency_policy.h"

namespace content { class WebContents; }
namespace tabs { class TabInterface; }

namespace crescent {

// Sets the Keep Loaded flag (crescent/keep_loaded.h) and saves it with the
// tab's session data. Defined in chrome/browser/ui/tabs/crescent_stash.cc.
void SetKeepLoaded(content::WebContents* contents, bool kept);

// Whether closing the page could make it ask "Leave site?": a frame with a beforeunload handler, in a page that has had a user gesture (or has no record). Unload and pagehide handlers never ask.
bool PageMayAskBeforeLeaving(content::WebContents* contents);

// The facts the residency rules need, read from the live tab.
ResidencyFacts TabResidencyFacts(tabs::TabInterface* tab);

// Keep Loaded: persisted with the tab, honoured by automatic discards,
// freezing and closing a pin. Turning it on also unfreezes the page.
bool IsTabKeptLoaded(tabs::TabInterface* tab);
void SetTabKeptLoaded(tabs::TabInterface* tab, bool kept);
// A rule of rules.toml keeps the tab loaded (`rule` is its id; empty: none does). Never saved with the tab.
void SetTabKeptByRule(tabs::TabInterface* tab, const std::string& rule);
bool IsTabKeptByRule(tabs::TabInterface* tab);
// The tab menu's row: "Keep Loaded", or "Keep Loaded (rule figma)" when a rule does it.
std::u16string KeepLoadedMenuLabel(tabs::TabInterface* tab);

// Why the user's Unload can't run on this tab, if it can't.
std::optional<UnloadBlock> TabUnloadBlock(tabs::TabInterface* tab);

// Whether the browser may unload this page on its own (short of memory, or idle for hours: DiscardEligibilityPolicy, patch 0008). Chromium's own checks miss a visible
// split view, a page that asks before leaving and a page with a Peek over it. True for a page that is no tab, which Chromium's checks answer for.
bool MayUnloadOnItsOwn(content::WebContents* contents);

// Releases the page and keeps the tab. Returns false if it is protected.
bool UnloadTab(tabs::TabInterface* tab);

}  // namespace crescent
