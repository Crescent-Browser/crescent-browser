// Copyright 2026 Crescent Authors. MIT License.
// The contrast rules a theme's colours are held to, as one list: theme_smoke holds the themes that come with Crescent to it, and `crescent theme look`
// (control_browser.cc) tells a person how a theme of their own does. Nothing here draws or changes anything.
#ifndef CRESCENT_THEME_CHECKS_H_
#define CRESCENT_THEME_CHECKS_H_

#include <stddef.h>
#include <stdint.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#include <utility>
#include <vector>

#include "crescent/themes.h"
#include <native/core/config/theme_files.h>

namespace crescent {

// ---- What a look is drawn with ----
// BuildThemeLook (prism_views.cc) draws with what is here and ThemeChecks measures it, so the two cannot differ.

// The drawing's size, and its sidebar's width, in points.
inline constexpr int kThemeLookWidth = 960;
inline constexpr int kThemeLookHeight = 600;
inline constexpr int kThemeLookSidebar = 240;

// The surfaces that are one flat colour, each opaque, as it comes out over what is under it in a window: the page bar, and the toolbar of a small window, over the
// frame; the command bar over the page. A page is a site's own, so here it is plain paper.
struct ThemeSurfaces {
  PrismColor frame = 0, page = 0;
  PrismColor page_bar = 0, page_bar_hover = 0;
  PrismColor toolbar = 0, omnibox = 0;
  PrismColor panel = 0, panel_selected = 0, panel_button = 0, accent = 0;
};
inline ThemeSurfaces ThemeSurfacesOf(const ThemeTokens& t) {
  ThemeSurfaces s;
  s.frame = OpaqueOver(config::kWindowBackdrop, t.frame);
  s.page = t.dark ? PrismRGB(0x1C, 0x1D, 0x21) : PrismRGB(0xFF, 0xFF, 0xFF);
  s.page_bar = OpaqueOver(s.frame, t.page_bar);
  s.page_bar_hover = OpaqueOver(s.page_bar, t.page_bar_hover);
  s.toolbar = OpaqueOver(s.frame, t.toolbar);
  s.omnibox = OpaqueOver(s.toolbar, t.omnibox);
  s.panel = OpaqueOver(s.page, t.panel);
  s.panel_selected = OpaqueOver(s.panel, t.panel_selected);
  s.panel_button = OpaqueOver(s.panel, t.panel_button);
  s.accent = OpaqueOver(s.panel, t.accent);
  return s;
}

// Prism's own sidebar is one colour under its facets; every other has the gradient and the glow.
inline bool SidebarIsFlat(const ThemeTokens& t) { return t.sidebar_fill == SidebarFill::kFacets && t.theme == Theme::kPrism; }

// Where the gradient and the glow of a sidebar of this size lie. The gradient runs from the upper left corner to `end_x`, `end_y`. The glow is a circle around
// `glow_x`, `glow_y`, stretched in height, that fades out evenly toward its edge.
struct SidebarWash {
  double end_x = 0, end_y = 0;
  double glow_x = 0, glow_y = 0, glow_radius = 0, glow_stretch = 1;
};
inline SidebarWash SidebarWashIn(double width, double height) {
  SidebarWash wash;
  wash.end_x = width * 0.25;
  wash.end_y = height;
  wash.glow_radius = width * 0.72;
  wash.glow_x = width / 2;
  wash.glow_y = height + wash.glow_radius * 0.25;
  wash.glow_stretch = std::max(1.0, height * 0.42 / wash.glow_radius);
  return wash;
}

// The colour of the sidebar at a place: the gradient between its two or three stops, over `frame`, and the glow over that. Skia mixes the stops in the bytes of the
// colours (not in linear light), their alpha apart, and so does this. The facets, the texture and the grain on top are left out: they are a pattern, not a surface.
inline PrismColor SidebarColorAt(const ThemeTokens& t, const SidebarWash& wash, PrismColor frame, double x, double y) {
  if (SidebarIsFlat(t)) return OpaqueOver(frame, t.sidebar_top);
  using Parts = std::array<double, 4>;  // alpha, red, green, blue
  const auto parts = [](PrismColor c) {
    return Parts{static_cast<double>(themecolor::A(c)), static_cast<double>(themecolor::R(c)), static_cast<double>(themecolor::G(c)), static_cast<double>(themecolor::B(c))};
  };
  double along = std::clamp((x * wash.end_x + y * wash.end_y) / (wash.end_x * wash.end_x + wash.end_y * wash.end_y), 0.0, 1.0);
  Parts from = parts(t.sidebar_top), to = parts(t.sidebar_bottom);
  if (themecolor::A(t.sidebar_middle) != 0) {
    const bool lower = along > 0.5;
    (lower ? from : to) = parts(t.sidebar_middle);
    along = lower ? along * 2 - 1 : along * 2;
  }
  const double dx = x - wash.glow_x, dy = (y - wash.glow_y) / wash.glow_stretch;
  const Parts glow = parts(t.glow);
  const double shine = glow[0] / 255 * std::max(0.0, 1 - std::sqrt(dx * dx + dy * dy) / wash.glow_radius);
  const Parts under = parts(frame);
  const double cover = (from[0] * (1 - along) + to[0] * along) / 255;
  std::array<uint32_t, 3> out = {};
  for (size_t i = 0; i < out.size(); ++i) {
    const double fill = from[i + 1] * (1 - along) + to[i + 1] * along;
    const double washed = under[i + 1] * (1 - cover) + fill * cover;
    out[i] = static_cast<uint32_t>(washed * (1 - shine) + glow[i + 1] * shine + 0.5);
  }
  return PrismRGB(out[0], out[1], out[2]);
}

// Every colour of the drawing's sidebar, once each: a row can be anywhere in it. Looked at on each line of the drawing, from edge to edge, so that from one look to
// the next no channel moves by more than one step where there are two stops, and by two where there are three.
inline std::vector<PrismColor> SidebarColors(const ThemeTokens& t) {
  const PrismColor frame = ThemeSurfacesOf(t).frame;
  const SidebarWash wash = SidebarWashIn(kThemeLookSidebar, kThemeLookHeight);
  std::vector<PrismColor> colors;
  for (int y = 0; y <= kThemeLookHeight; ++y) {
    for (int x = 0; x <= kThemeLookSidebar; x += 8) {
      const PrismColor color = SidebarColorAt(t, wash, frame, x, y);
      if (colors.empty() || colors.back() != color) colors.push_back(color);
    }
    if (SidebarIsFlat(t)) break;
  }
  std::ranges::sort(colors);
  const auto twice = std::ranges::unique(colors);
  colors.erase(twice.begin(), twice.end());
  return colors;
}

// ---- The rules ----

struct ThemeCheck {
  std::string_view name;  // a literal: "dim text on sidebar"
  double ratio = 0;       // the contrast these colours have
  double needed = 0;      // the least that counts
  bool passed() const { return ratio >= needed; }
};

// Every rule for one mode of a theme, in a fixed order: one for each colour of words that BuildThemeLook draws on each surface, and two for surfaces that have to
// stand out. In the sidebar the lowest contrast anywhere counts, since a row can be anywhere. Any thread.
inline std::vector<ThemeCheck> ThemeChecks(const ThemeTokens& t) {
  using themecolor::Contrast;
  const ThemeSurfaces on = ThemeSurfacesOf(t);
  const std::vector<PrismColor> sidebar = SidebarColors(t);

  std::vector<ThemeCheck> checks;
  auto text = [&checks](std::string_view name, PrismColor color, PrismColor surface, double needed) {
    checks.push_back({name, Contrast(OpaqueOver(surface, color), surface), needed});
  };
  // The same for words in the sidebar, on a `plate` of their own or on none (0).
  auto in_sidebar = [&checks, &sidebar](std::string_view name, PrismColor color, PrismColor plate, double needed) {
    double lowest = 21;
    for (const PrismColor wash : sidebar) {
      const PrismColor surface = OpaqueOver(wash, plate);
      lowest = std::min(lowest, Contrast(OpaqueOver(surface, color), surface));
      if (themecolor::A(plate) == 0xFF) break;  // the same everywhere
    }
    checks.push_back({name, lowest, needed});
  };
  in_sidebar("Space name on sidebar", t.text, 0, 4.5);
  in_sidebar("tab text on sidebar", t.tab_text, 0, 4.5);
  in_sidebar("tab text under the pointer", t.tab_text, t.tab_hover, 4.5);
  in_sidebar("selected tab text", t.tab_selected_text, t.tab_selected, 4.5);
  in_sidebar("dim text on sidebar", t.text_dim, 0, 3.0);
  in_sidebar("icons on sidebar", t.icon, 0, 3.0);
  // The toolbar of a small window (a pop-up); a normal window has page bars.
  text("toolbar text", t.text, on.toolbar, 4.5);
  text("omnibox text", t.text, on.omnibox, 4.5);
  text("icons on toolbar", t.icon, on.toolbar, 3.0);
  text("command bar text", t.panel_text, on.panel, 7.0);
  text("command bar secondary text", t.panel_dim, on.panel, 3.0);
  text("command bar selected row", t.panel_selected_text, on.panel_selected, 4.5);
  text("command bar button", t.panel_text, on.panel_button, 4.5);
  // The page bars: address, quieter text, warnings and the hover plate.
  text("page bar address", t.page_bar_text, on.page_bar, 7.0);
  text("page bar quiet text", t.page_bar_dim, on.page_bar, 4.5);
  text("page bar danger warning", t.page_bar_danger, on.page_bar, 4.5);
  text("page bar hovered button", t.page_bar_text, on.page_bar_hover, 4.5);
  checks.push_back({"page bar stands out from the frame", Contrast(on.page_bar, on.frame), 1.03});
  // The selected tab must be distinguishable from the sidebar around it.
  double stands_out = 21;
  for (const PrismColor wash : sidebar) stands_out = std::min(stands_out, Contrast(OpaqueOver(wash, t.tab_selected), wash));
  checks.push_back({"selected tab stands out", stands_out, 1.08});
  return checks;
}

// The modes a theme can be drawn in, light before dark, each as nobody has customized it: its default shade, and grain, glow and texture as its file says. A
// theme whose rules have one mode gives one. The theme need not be in a catalog, and none is changed. UI thread, like ResolveTheme.
inline std::vector<ThemeTokens> ThemeLookModes(const UserTheme& theme) {
  std::vector<ThemeTokens> modes;
  for (const bool dark : {false, true}) {
    ThemeSettings settings = DefaultThemeSettings(theme.Ref());
    if (ThemeHasScheme(theme.rules)) settings.chosen_scheme = dark ? ThemeScheme::kDark : ThemeScheme::kLight;
    ThemeTokens tokens = ResolveThemeWith(theme.data, DefaultPresetOf(theme.data, theme.rules), settings, dark);
    if (tokens.dark == dark) modes.push_back(std::move(tokens));
  }
  return modes;
}

}  // namespace crescent

#endif  // CRESCENT_THEME_CHECKS_H_
