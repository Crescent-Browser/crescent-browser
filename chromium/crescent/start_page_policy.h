// Copyright 2026 Crescent Authors. MIT License.
// The empty page (formerly the Start Page, with a logo, a title and a search
// field; owner decision 2026-12-06: that page never shows again): what a new
// tab or an empty Space shows instead of Chromium's New Tab Page. Nothing but
// the tab's Space colours, so typing on it opens the command bar for this tab.
// Which colours it reads is decided here. Pure; tested in sidebar_policy_smoke.
// The page is start_page_ui.cc, with its files in start_page/.
#pragma once
#include "crescent/url_display.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "crescent/start_page.h"
#include "crescent/themes.h"
#include "url/gurl.h"

namespace crescent {

// The idle Start Page field sits this far down the page area. Its dimensions
// are shared with the floating command bar.
inline constexpr float kCommandBarCenterFraction = 0.28f;
inline constexpr int kCommandBarWidth = 720;
inline constexpr int kCommandBarMinWidth = 280;
inline constexpr int kCommandBarEdge = 12;  // smallest gap to the page's edges
inline constexpr int kCommandBarFieldHeight = 56;
inline constexpr int kCommandBarPadding = 6;

// The bar's width over a page area `page_width` wide.
inline int CommandBarWidthFor(int page_width) {
  const int available = page_width - 2 * kCommandBarEdge;
  return std::max(std::min(kCommandBarWidth, available),
                  std::min(kCommandBarMinWidth, std::max(available, 160)));
}

// What the page may put in the command bar: a typed character, or pasted
// text on one line. Runs of whitespace and control characters become one
// space, the ends are trimmed, and at most this many UTF-16 units are kept
// (never half a surrogate pair).
inline constexpr size_t kStartPageMaxText = 2048;
inline std::u16string StartPageBarText(std::u16string_view text) {
  std::u16string out;
  bool space = false;
  for (char16_t c : text) {
    if (c <= 0x20 || c == 0x7F || c == 0xA0 || c == 0x2028 || c == 0x2029) {
      space = !out.empty();
      continue;
    }
    if (space) out.push_back(u' ');
    space = false;
    out.push_back(c);
    if (out.size() >= kStartPageMaxText) break;
  }
  if (out.size() > kStartPageMaxText) out.resize(kStartPageMaxText);
  if (!out.empty() && out.back() >= 0xD800 && out.back() <= 0xDBFF) out.pop_back();
  while (!out.empty() && out.back() == u' ') out.pop_back();
  return out;
}

// "#rrggbb", or "rgba(r, g, b, a)" for a colour that isn't opaque.
inline std::string StartPageCss(PrismColor color) {
  char text[32];
  const uint32_t alpha = themecolor::A(color);
  if (alpha == 0xFF) {
    std::snprintf(text, sizeof(text), "#%02x%02x%02x", themecolor::R(color), themecolor::G(color),
                  themecolor::B(color));
  } else {
    std::snprintf(text, sizeof(text), "rgba(%u, %u, %u, %.3f)", themecolor::R(color),
                  themecolor::G(color), themecolor::B(color), alpha / 255.0);
  }
  return text;
}

// `preferred`, or white or black when `preferred` falls short of `ratio`
// against either end of a gradient: 4.5:1 for body text, 3:1 for a focus
// ring.
inline PrismColor StartPageReadable(PrismColor preferred, PrismColor top, PrismColor bottom,
                                    double ratio = 4.5) {
  auto worst = [&](PrismColor ink) {
    return std::min(themecolor::Contrast(ink, top), themecolor::Contrast(ink, bottom));
  };
  if (worst(preferred) >= ratio) return preferred;
  constexpr PrismColor kWhite = PrismRGB(0xFF, 0xFF, 0xFF);
  constexpr PrismColor kBlack = PrismRGB(0x00, 0x00, 0x00);
  return worst(kWhite) >= worst(kBlack) ? kWhite : kBlack;
}

// The page's colours: the Space's sidebar fill behind it, and a field drawn
// like the command bar's panel.
struct StartPageLook {
  PrismColor top = 0, bottom = 0;  // page background, top to bottom
  PrismColor text = 0;             // the Space name and the notice
  PrismColor panel = 0, line = 0, placeholder = 0;
  PrismColor accent = 0;  // the field's keyboard focus ring
  bool chamfer = false;  // Prism's cut corners; the others are rounded
  int radius = 12;
  bool dark = true;
};

inline StartPageLook StartPageLookFor(const ThemeTokens& tokens, PrismColor accent) {
  StartPageLook look;
  // The sidebar's fill can be see-through over the desktop; the page can't.
  look.top = tokens.sidebar_top | 0xFF000000u;
  look.bottom = tokens.sidebar_bottom | 0xFF000000u;
  look.text = StartPageReadable(tokens.tab_text, look.top, look.bottom);
  look.panel = tokens.panel;
  const bool prism = tokens.theme == Theme::kPrism;
  look.line = prism ? prism::kLine : tokens.panel_line;
  // The command bar's suggestions use panel_dim; the field's placeholder
  // too, read against the panel over the page where the field sits.
  const PrismColor field = OpaqueOver(
      themecolor::Mix(look.top, look.bottom, kCommandBarCenterFraction), look.panel);
  look.placeholder = StartPageReadable(tokens.panel_dim, field, field);
  look.accent = StartPageReadable(accent, field, field, 3.0);
  look.chamfer = tokens.panel_chamfer;
  look.radius = tokens.panel_radius;
  look.dark = themecolor::Luminance(themecolor::Mix(look.top, look.bottom, 0.5)) < 0.35;
  return look;
}


// The generated blank shares its gradient with the native page bar. Recheck
// the accessibility ink against that surface, including custom Space colours.
struct BlankPageBarInk {
  PrismColor label;
  PrismColor icon;
};

inline BlankPageBarInk BlankPageBarInkFor(const ThemeTokens& tokens, const StartPageLook& look) {
  if (tokens.increase_contrast) {
    return {StartPageReadable(tokens.page_bar_dim, look.top, look.top, 4.5),
            StartPageReadable(tokens.page_bar_text, look.top, look.top, 3.0)};
  }
  return {themecolor::Mix(look.top, look.text, 0.62),
          themecolor::Mix(look.top, look.text, 0.48)};
}

}  // namespace crescent
