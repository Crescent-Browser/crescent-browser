// Copyright 2026 Crescent Authors. MIT License.
// The colours of the sidebar's dark cards: Now Playing at the foot of the sidebar and beside a Favorite (now_playing.cc), and the card beside a
// tab's row (row_card.cc). They are dark in every theme, as the shortcut bubbles are, so that they stand out from a light Space by themselves;
// on a dark Space, where a near-black card would sink into the sidebar, the surface is a lifted grey instead. Pure; tested in
// sidebar_policy_smoke (DARK_CARD_LOOK_PASS).
#pragma once

#include "crescent/themes.h"

namespace crescent {

struct DarkCardLook {
  PrismColor surface = 0;
  PrismColor edge = 0;    // the line round it (with alpha)
  PrismColor ink = 0;     // the title and the buttons
  PrismColor dim = 0;     // the second line and the times
  PrismColor hover = 0;   // under a button with the pointer on it (with alpha)
  bool operator==(const DarkCardLook&) const = default;
};

inline constexpr PrismColor kDarkCardDeep = 0xFF17171Au;
inline constexpr PrismColor kDarkCardLifted = 0xFF3A3A42u;

// `sidebar`: the colour behind the card (opaque). `more_contrast`: Increase Contrast.
inline DarkCardLook DarkCardLookOn(PrismColor sidebar, bool more_contrast) {
  DarkCardLook look;
  look.ink = 0xFFFFFFFFu;
  if (more_contrast) {
    look.surface = 0xFF000000u;
    look.edge = 0xFFFFFFFFu;
    look.dim = 0xFFFFFFFFu;
    look.hover = 0x50FFFFFFu;
    return look;
  }
  const bool lifted = themecolor::Contrast(kDarkCardLifted, sidebar) > themecolor::Contrast(kDarkCardDeep, sidebar);
  look.surface = lifted ? kDarkCardLifted : kDarkCardDeep;
  look.edge = lifted ? 0x3DFFFFFFu : 0x24FFFFFFu;
  look.dim = themecolor::Mix(look.surface, look.ink, 0.68);
  look.hover = 0x24FFFFFFu;
  return look;
}

}  // namespace crescent
