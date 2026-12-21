// Copyright 2026 Crescent Authors. MIT License.
// Arc's hover previews for Favorites (see site_preview_policy.h). Compiled
// with the browser view; called from the Favorites tile's hover handlers.
#pragma once

namespace content { class NavigationThrottleRegistry; }
namespace tabs { class TabInterface; }
namespace views { class View; }

namespace crescent {

// The pointer entered (`entered`) or left a Favorites tile showing `tab`.
// After a short hover a supported app's preview opens below the tile; it
// closes once the pointer has left both the tile and the preview.
// `synthesized`: the event came from the view moving under a still pointer
// (Widget::SynthesizeMouseMoveEvent), not from the pointer; it never opens one.
void SitePreviewHover(views::View* tile, const tabs::TabInterface* tab, bool entered, bool synthesized);

// Whether the site of `tab` (the address it shows) has a hover preview: the tile then opens it instead of showing the tab's hover card
// (site_preview_policy.h HoverCardShownFor).
bool SitePreviewAvailable(const tabs::TabInterface* tab);

// The pointer moved over a Favorites tile. After an ignored synthesized enter,
// the first real movement starts the hover.
void SitePreviewMoved(views::View* tile, const tabs::TabInterface* tab, bool synthesized);

// Drops every loaded preview that is not on screen, now (the Mac is short of memory: crescent/memory_relief.h). The one
// on screen stays. Hovering a Favorite again loads its preview anew.
void ReleaseHiddenSitePreviews();

// For a navigation of a preview's page, or of a window one opened: adds the
// throttle that sends a click to the Favorite's tab, and answers true.
bool MaybeAddPreviewThrottle(content::NavigationThrottleRegistry& registry);

}  // namespace crescent
