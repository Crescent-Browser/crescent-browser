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
// closes once the pointer has left both the tile and the preview. A Favorite whose
// page plays (or is paused in a track) shows its media card there instead (now_playing.h).
// `synthesized`: the event came from the view moving under a still pointer
// (Widget::SynthesizeMouseMoveEvent), not from the pointer; it never opens one.
void SitePreviewHover(views::View* tile, const tabs::TabInterface* tab, bool entered, bool synthesized);

// Whether `tab`'s row shows Chromium's hover card when the pointer enters it: not a Favorite whose site (the address it shows) has a hover
// preview, which the tile opens instead (site_preview_policy.h HoverCardShownFor).
bool HoverCardShownForTab(const tabs::TabInterface* tab, bool favorite);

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
