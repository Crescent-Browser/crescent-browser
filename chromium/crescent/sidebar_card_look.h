// Copyright 2026 Crescent Authors. MIT License.
// The colours of the sidebar's cards: Now Playing at the foot of the sidebar and beside a Favorite (now_playing.cc), and the card beside a tab's row
// (row_card.cc). A card is the Space's own colour, as the sidebar shows it where the card stands, moved in lightness alone until it stands out: deeper
// on a light Space, lighter on a dark one. The hue stays, and with it a little of the colour that a darker or lighter tone would lose. So it is
// neither the pale veil over the sidebar that the first Now Playing card was, nor a black box on a pink Space.
// Pure; tested in sidebar_policy_smoke (SIDEBAR_CARD_LOOK_PASS).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>

#include "crescent/themes.h"

namespace crescent {

struct SidebarCardLook {
  PrismColor surface = 0;
  PrismColor edge = 0;    // the line round it (with alpha)
  PrismColor ink = 0;     // the title and the buttons
  PrismColor dim = 0;     // the second line, the times and the quieter buttons
  bool operator==(const SidebarCardLook&) const = default;
};

// How far a card stands out: the contrast of its surface to the sidebar at least, and how much of the Space's colour it takes (1: as much as the
// sidebar has).
struct SidebarCardStrength {
  double contrast = 1.35;  // (the owner's choice, 2026-12-30, of this and 1.65)
  double colour = 1.25;
};

// Where a card stands in the sidebar, 0 at its top and 1 at its foot (a Space may go from one colour to another).
inline constexpr double kFavoritesPlace = 0.12;
inline constexpr double kNowPlayingPlace = 1.0;

namespace sidebar_card_internal {

// OKLab (Björn Ottosson, public domain): lightness apart from colour as the eye takes them, so that a deeper pink is a pink.
struct Lab {
  double l = 0, a = 0, b = 0;
};
inline Lab ToLab(PrismColor c) {
  const auto linear = [](uint32_t v) {
    const double s = v / 255.0;
    return s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
  };
  const double red = linear(themecolor::R(c)), green = linear(themecolor::G(c)), blue = linear(themecolor::B(c));
  const double l = std::cbrt(0.4122214708 * red + 0.5363325363 * green + 0.0514459929 * blue);
  const double m = std::cbrt(0.2119034982 * red + 0.6806995451 * green + 0.1073969566 * blue);
  const double s = std::cbrt(0.0883024619 * red + 0.2817188376 * green + 0.6299787005 * blue);
  return {0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s, 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
          0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s};
}
// The nearest colour a screen has with this lightness and hue: less colourful where it must be.
inline PrismColor FromLab(Lab lab) {
  std::array<double, 3> rgb = {};
  for (int step = 0; step <= 20; ++step) {
    const double keep = 1 - step / 20.0;
    const double l = std::pow(lab.l + 0.3963377774 * lab.a * keep + 0.2158037573 * lab.b * keep, 3);
    const double m = std::pow(lab.l - 0.1055613458 * lab.a * keep - 0.0638541728 * lab.b * keep, 3);
    const double s = std::pow(lab.l - 0.0894841775 * lab.a * keep - 1.2914855480 * lab.b * keep, 3);
    rgb = {4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s, -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s,
           -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s};
    if (std::ranges::all_of(rgb, [](double v) { return v >= -0.001 && v <= 1.001; })) break;
  }
  const auto byte = [](double v) {
    v = std::clamp(v, 0.0, 1.0);
    return static_cast<uint32_t>(255 * (v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1 / 2.4) - 0.055) + 0.5);
  };
  return PrismRGB(byte(rgb[0]), byte(rgb[1]), byte(rgb[2]));
}

}  // namespace sidebar_card_internal

// The sidebar's own colour at `place`.
inline PrismColor SidebarColourAt(const ThemeTokens& tokens, double place) {
  const PrismColor top = tokens.sidebar_top | 0xFF000000u, bottom = tokens.sidebar_bottom | 0xFF000000u;
  if (!themecolor::A(tokens.sidebar_middle)) return themecolor::Mix(top, bottom, place);
  const PrismColor middle = OpaqueOver(top, tokens.sidebar_middle);
  return place < 0.5 ? themecolor::Mix(top, middle, place * 2) : themecolor::Mix(middle, bottom, place * 2 - 1);
}

inline SidebarCardLook SidebarCardLookOn(const ThemeTokens& tokens, double place, SidebarCardStrength strength = {}) {
  using themecolor::Contrast;
  constexpr PrismColor kWhite = 0xFFFFFFFFu, kInk = 0xFF141417u;
  if (tokens.increase_contrast) strength.contrast = std::max(strength.contrast, 2.1);
  const PrismColor sidebar = SidebarColourAt(tokens, place);
  sidebar_card_internal::Lab lab = sidebar_card_internal::ToLab(sidebar);
  lab.a *= strength.colour;
  lab.b *= strength.colour;
  const double step = Contrast(kWhite, sidebar) > Contrast(kInk, sidebar) ? 0.01 : -0.01;
  SidebarCardLook look;
  do {
    look.surface = sidebar_card_internal::FromLab(lab);
    // The sidebar's own text where it can be read on the card, else white or near-black.
    look.ink = tokens.text | 0xFF000000u;
    if (Contrast(look.ink, look.surface) < 4.5) look.ink = Contrast(kWhite, look.surface) > Contrast(kInk, look.surface) ? kWhite : kInk;
    lab.l += step;
  } while (lab.l > 0 && lab.l < 1 && (Contrast(look.surface, sidebar) < strength.contrast || Contrast(look.ink, look.surface) < 4.5));
  look.dim = look.ink;
  for (double t = 0.72; t < 1 && !tokens.increase_contrast; t += 0.04) {
    look.dim = themecolor::Mix(look.surface, look.ink, t);
    if (Contrast(look.dim, look.surface) >= 4.5) break;
  }
  look.edge = themecolor::WithAlpha(look.ink, tokens.increase_contrast ? 0xFF : 0x1C);
  return look;
}

}  // namespace crescent
