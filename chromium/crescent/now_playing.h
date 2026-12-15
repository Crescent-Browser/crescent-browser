// Copyright 2026 Crescent Authors. MIT License.
// Now Playing (port plan backlog item 7): cards at the foot of the sidebar,
// above the Space bar, for pages still playing after you leave them, from any
// window of the Profile: up to three, the newest at the bottom. Each shows the
// media's artwork, title and artist (else the tab's favicon, title and site)
// with Pause or Play, Mute and Close, plus previous and next track,
// picture-in-picture and a seek bar when the page offers them; clicking one
// goes back to the tab, in its window and Space. The rules are in now_playing_policy.h.
// Compiled with the browser view; the sidebar adds it in patch 0006
// (vertical_tab_strip_region_view.cc).
#pragma once

#include <memory>
#include <vector>

#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/native_ui_types.h"

class BrowserWindowInterface;
namespace views { class View; }

namespace crescent {

std::unique_ptr<views::View> CreateNowPlayingCard(BrowserWindowInterface* browser);

// The frames of other windows, of any app, in front of `window`, in screen
// coordinates: how a page's window is covered (now_playing_mac.mm; none on
// other systems).
std::vector<gfx::Rect> WindowsAbove(gfx::NativeWindow window);

}  // namespace crescent
