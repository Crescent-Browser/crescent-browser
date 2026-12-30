// Copyright 2026 Crescent Authors. MIT License.
// Now Playing (port plan backlog item 7): one card at the foot of the sidebar,
// above the Space bar, for the page the media keys act on while it isn't on
// screen, from any window of any Profile (a private window has only its own). It shows the media's artwork with the
// page's icon on its corner, title and artist (else the tab's title and site),
// how far it is, and previous, Pause or Play, next, Mute, picture-in-picture
// and Close. Go to Tab, and a click on the title, bring the page to the front,
// in its window, Space and Profile. The
// same media, in a wider card, opens beside a Favorite that plays
// (site_preview.cc). The rules are in now_playing_policy.h, the colours in
// sidebar_card_look.h. Compiled with the browser view; the sidebar adds it in patch 0006
// (vertical_tab_strip_region_view.cc).
#pragma once

#include <memory>
#include <vector>

#include "base/functional/callback.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/native_ui_types.h"

class BrowserWindowInterface;
namespace tabs { class TabInterface; }
namespace views { class View; }

namespace crescent {

// The view it makes, shown while there is a card: the downloads list, which opens over it, covers all of it (library_views.cc).
inline constexpr int kNowPlayingDockViewId = 2244;
std::unique_ptr<views::View> CreateNowPlayingCard(BrowserWindowInterface* browser);

// Whether the page of `tab` plays, or is paused in, something a card can control.
bool TabShowsMediaCard(const tabs::TabInterface* tab);
// The card for a bubble beside a Favorite's tile; null when there is nothing to
// show. `gone` runs when the page has nothing to show any more.
std::unique_ptr<views::View> CreateMediaCardBeside(const tabs::TabInterface* tab, base::RepeatingClosure gone);

// The frames of other windows, of any app, in front of `window`, in screen
// coordinates: how a page's window is covered (now_playing_mac.mm; none on
// other systems).
std::vector<gfx::Rect> WindowsAbove(gfx::NativeWindow window);

}  // namespace crescent
