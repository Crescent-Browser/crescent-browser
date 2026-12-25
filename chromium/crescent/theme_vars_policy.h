// Copyright 2026 Crescent Authors. MIT License.
// Theme variables (v0.2 step 6, docs/plans/v0.2/themes-boosts-mods.md A1): which of a look's values are which `--crescent-*` variable. The names, their order and
// the text of each value are the portable core's (native/core/config/theme_css.h); this header only fills its ThemeCssLook from ThemeTokens, and so is the one
// table from the tokens to the names. Pure; tested in theme_css_smoke. The handler that sends them to a page is theme_vars_handler.h.
#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "base/values.h"
#include "crescent/start_page_policy.h"
#include "crescent/themes.h"
#include <native/core/config/theme_css.h>

namespace crescent {

// The colour fields of ThemeTokens that are variables, by the name the theme files and kTemplateTokens use. (`glow` and `seed` are not exported: they say how
// Crescent paints its own window; theme_css_smoke holds this list against kTemplateTokens, so a field added to one and not the other fails. The command bar's edge is
// apart, as no template names it: ThemeCssLookFor below.)
struct ThemeTokenColour {
  std::string_view name;
  PrismColor ThemeTokens::*field;
};
inline constexpr std::array<ThemeTokenColour, 30> kThemeTokenColours = {{
    {"frame", &ThemeTokens::frame},
    {"sidebar_top", &ThemeTokens::sidebar_top},
    {"sidebar_bottom", &ThemeTokens::sidebar_bottom},
    {"sidebar_middle", &ThemeTokens::sidebar_middle},
    {"toolbar", &ThemeTokens::toolbar},
    {"omnibox", &ThemeTokens::omnibox},
    {"omnibox_hover", &ThemeTokens::omnibox_hover},
    {"text", &ThemeTokens::text},
    {"text_dim", &ThemeTokens::text_dim},
    {"icon", &ThemeTokens::icon},
    {"separator", &ThemeTokens::separator},
    {"page_bar", &ThemeTokens::page_bar},
    {"page_bar_text", &ThemeTokens::page_bar_text},
    {"page_bar_dim", &ThemeTokens::page_bar_dim},
    {"page_bar_hover", &ThemeTokens::page_bar_hover},
    {"page_bar_danger", &ThemeTokens::page_bar_danger},
    {"page_bar_line", &ThemeTokens::page_bar_line},
    {"tab_selected", &ThemeTokens::tab_selected},
    {"tab_selected_text", &ThemeTokens::tab_selected_text},
    {"tab_hover", &ThemeTokens::tab_hover},
    {"tab_text", &ThemeTokens::tab_text},
    {"accent", &ThemeTokens::accent},
    {"accent_ink", &ThemeTokens::accent_ink},
    {"panel", &ThemeTokens::panel},
    {"panel_line", &ThemeTokens::panel_line},
    {"panel_text", &ThemeTokens::panel_text},
    {"panel_dim", &ThemeTokens::panel_dim},
    {"panel_selected", &ThemeTokens::panel_selected},
    {"panel_selected_text", &ThemeTokens::panel_selected_text},
    {"panel_button", &ThemeTokens::panel_button},
}};

// The ink of a full page, opaque. `preferred` may be see-through (a theme's dim text is often white at a little alpha): it is laid over the middle of the gradient
// first, and the contrast is judged on that colour, not on its channels alone. If the result does not reach 4.5 : 1 against both ends of the gradient, the ink is
// white or black, whichever has the better worst case against the two ends (white when they are the same). Never see-through.
inline PrismColor ThemePageInk(PrismColor preferred, PrismColor top, PrismColor bottom) {
  return StartPageReadable(OpaqueOver(themecolor::Mix(top, bottom, 0.5), preferred), top, bottom);
}

// Whether `ink` reads (4.5 : 1) on both ends of a gradient.
inline bool ThemeInkReads(PrismColor ink, PrismColor top, PrismColor bottom) {
  return themecolor::Contrast(ink, top) >= 4.5 && themecolor::Contrast(ink, bottom) >= 4.5;
}

// Moves each end of the gradient that `ink` does not reach 4.5 : 1 on toward the far side of the ink (black for a light ink, white for a dark one), a small step at
// a time, until it does. It changes the page's own gradient, never the theme; an end the ink reads on is left as it is. White or black always gets there.
inline void ThemeGradientForInk(PrismColor ink, PrismColor* top, PrismColor* bottom) {
  const PrismColor far_side = themecolor::Luminance(ink) > 0.18 ? PrismRGB(0x00, 0x00, 0x00) : PrismRGB(0xFF, 0xFF, 0xFF);
  for (PrismColor* end : {top, bottom}) {
    for (int step = 0; step < 64 && themecolor::Contrast(ink, *end) < 4.5; ++step) *end = themecolor::Mix(*end, far_side, 0.05);
  }
}

// The colours a full page paints with. The sidebar's colours can be see-through over the desktop; a page's cannot be, and its text has to read on both ends of
// its gradient: the gradient is the empty page's own (StartPageLookFor), and the two inks are opaque and held to the same 4.5 : 1 (ThemePageInk). When neither
// the theme's ink nor white or black reaches 4.5 : 1 on both ends (a gradient from white to black), the ink is white or black and the end it does not read on is
// moved away from it (ThemeGradientForInk): the page's gradient variables change, so the empty page's own colours are the page's wherever the ink reads on them.
// The quieter text then is its own ink if that reads on the moved gradient, else the text's.
struct ThemePageColours {
  PrismColor top = 0, bottom = 0;
  PrismColor text = 0, dim = 0;
};

inline ThemePageColours ThemePageColoursFor(const ThemeTokens& tokens) {
  const StartPageLook page = StartPageLookFor(tokens, tokens.accent);
  ThemePageColours colours;
  colours.top = page.top;
  colours.bottom = page.bottom;
  colours.text = ThemePageInk(tokens.tab_text, colours.top, colours.bottom);
  ThemeGradientForInk(colours.text, &colours.top, &colours.bottom);
  colours.dim = ThemePageInk(tokens.text_dim, colours.top, colours.bottom);
  if (!ThemeInkReads(colours.dim, colours.top, colours.bottom)) colours.dim = colours.text;
  return colours;
}

// The command bar's line at its start, its middle and its end: three times the colour of a line of one, the colour half way for a line of two, clear with no line.
inline std::array<PrismColor, 3> BarLineStops(const ThemeTokens& tokens) {
  const BarLineColors& line = tokens.bar_line_colors;
  if (tokens.bar_line == BarLine::kNone || line.count == 0) return {0, 0, 0};
  const PrismColor first = line.color[0], last = line.color[line.count - 1];
  if (line.count == 3) return {first, line.color[1], last};
  return {first, themecolor::WithAlpha(themecolor::Mix(first, last, 0.5), (themecolor::A(first) + themecolor::A(last) + 1) / 2), last};
}

// The look of `tokens` for the core's writer: every colour, the four page colours `page`, the three sizes, light or dark and the rule set's name (the rules a
// theme of one's own is built on: `"afterglow"` for a theme whose base is Afterglow, never its own id).
inline config::ThemeCssLook ThemeCssLookFor(const ThemeTokens& tokens, const ThemePageColours& page) {
  config::ThemeCssLook look;
  look.look.light = !tokens.dark;
  look.theme = ThemeId(tokens.theme);
  look.panel_radius = tokens.panel_radius;
  look.content_radius = tokens.content_radius;
  look.content_inset = tokens.content_inset;
  look.bar_outline = tokens.bar_outline;
  look.bar_line = BarLineStops(tokens);
  auto add = [&look](std::string_view name, PrismColor color) {
    config::TokenValue value;
    value.name = std::string(name);
    value.color = color;
    look.look.colors.push_back(std::move(value));
  };
  for (const ThemeTokenColour& colour : kThemeTokenColours) add(colour.name, tokens.*(colour.field));
  add("page_top", page.top);
  add("page_bottom", page.bottom);
  add("page_text", page.text);
  add("page_dim", page.dim);
  return look;
}
inline config::ThemeCssLook ThemeCssLookFor(const ThemeTokens& tokens) {
  return ThemeCssLookFor(tokens, ThemePageColoursFor(tokens));
}

// What a stylesheet carries: ":root { --crescent-...; }".
inline std::string ThemeVariablesCssFor(const ThemeTokens& tokens) {
  return config::ThemeVariablesCss(ThemeCssLookFor(tokens));
}

// What a page and `chrome.crescent.theme.get()` get: {version, scheme, variables: {"--crescent-accent": "#5b8fd6", ...}}. The same values as the stylesheet.
inline base::DictValue ThemeVariablesDict(const ThemeTokens& tokens) {
  base::DictValue variables;
  for (const config::ThemeVariable& variable : config::ThemeVariables(ThemeCssLookFor(tokens))) {
    variables.Set(std::string(variable.name), std::string(variable.value));
  }
  return base::DictValue()
      .Set("version", config::kThemeVariablesVersion)
      .Set("scheme", tokens.dark ? "dark" : "light")
      .Set("variables", std::move(variables));
}

// theme.css. A request for a file does not say who asks, and a trusted page may link another host's stylesheet, so no look of a person is in it: these are the
// default looks, fixed. Prism (dark) and Lumen (light, under `prefers-color-scheme: light`) with the page gradient the empty page has always had before its first
// message (start.css); only what a page needs to draw its first frame. The live values come to the page's own handler.
inline constexpr PrismColor kFallbackDarkTop = PrismRGB(0x0B, 0x0C, 0x12), kFallbackDarkBottom = PrismRGB(0x06, 0x07, 0x0B);
inline constexpr PrismColor kFallbackLightTop = PrismRGB(0xF4, 0xF3, 0xEF), kFallbackLightBottom = PrismRGB(0xE9, 0xE8, 0xE3);

inline std::string ThemeFallbackCss() {
  ThemeSettings dark_look;  // Prism
  ThemeSettings light_look;
  light_look.theme = Theme::kLumen;
  auto block = [](const ThemeTokens& tokens, PrismColor top, PrismColor bottom) {
    ThemePageColours page;
    page.top = top;
    page.bottom = bottom;
    page.text = ThemePageInk(tokens.tab_text, top, bottom);
    page.dim = ThemePageInk(tokens.text_dim, top, bottom);
    return config::ThemeVariablesCss(ThemeCssLookFor(tokens, page));
  };
  return block(ResolveTheme(dark_look, true), kFallbackDarkTop, kFallbackDarkBottom) + "@media (prefers-color-scheme: light) {\n" +
         block(ResolveTheme(light_look, false), kFallbackLightTop, kFallbackLightBottom) + "}\n";
}

// Whether a page that sent `sent` (nothing yet: it has none) is to be sent `now`: only when it differs. Told of a change that leaves a page's look as it was (another
// Space edited, a tab moved between two Spaces of one look), a page is sent nothing.
inline bool ThemeVariablesNeedSending(const std::optional<base::DictValue>& sent, const base::DictValue& now) {
  return !sent || *sent != now;
}

// Whether a change of the look of `changed_space` (empty: any Space of the Profile) is one for a page of `own_space` (empty: a page with no Space of its own, which
// shows the one the Profile last showed and so can be changed by any).
inline bool ThemeChangeAffects(std::string_view changed_space, std::string_view own_space) {
  return changed_space.empty() || own_space.empty() || changed_space == own_space;
}

}  // namespace crescent
