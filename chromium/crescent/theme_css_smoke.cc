// Copyright 2026 Crescent Authors. MIT License.
// Theme variables (v0.2 step 6, A1): what the browser sends a page as `--crescent-*`, from the real themes. For every shipped theme, shade, custom colour, light and
// dark, and Increase Contrast and Reduce Transparency (so with see-through sidebars, and without):
//   * the table from ThemeTokens to the names has every name of the templates' list, once, and every colour a theme can set is in it or is `glow` or `seed`;
//   * each colour variable is the colour the window paints with, written as the empty page writes its own (StartPageCss), the middle stop half way where a look has
//     none; the sizes, the scheme and the rule set's name are the tokens';
//   * the page colours are the empty page's own gradient, never see-through, with text and quieter text of 4.5 : 1 on both ends;
//   * the dictionary sent to a page and the stylesheet theme.css hold the same values, and the same look gives the same text;
//   * the command bar's outline and line are the ones it is painted with: one colour three times, two with the one half way between them, clear where there is no line;
//   * two looks (two Spaces) give two different blocks, and a look changed gives a changed block;
//   * the request path that serves theme.css is exactly that.
// The page itself (that it shows these, follows a change without a reload, and a Space switch changes them) is tools/chromium-theme-css-smoke.mjs.
#include <algorithm>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "base/at_exit.h"
#include "base/values.h"
#include "crescent/start_page_policy.h"
#include "crescent/theme_test_support.h"
#include "crescent/theme_vars_handler.h"
#include "crescent/theme_vars_policy.h"
#include "crescent/themes.h"

namespace {

using crescent::Theme;
using crescent::ThemeSettings;
namespace config = crescent::config;

int checks = 0;
int failures = 0;
void Require(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAIL " << what << "\n";
  }
}

std::string Label(const ThemeSettings& s, bool system_dark, bool reduce, bool increase) {
  std::string out = s.theme.id;
  out += "/" + (s.preset.empty() ? std::string("default") : s.preset);
  if (s.custom1) out += "/" + crescent::themecolor::ToHex(*s.custom1);
  out += system_dark ? "/system-dark" : "/system-light";
  out += s.chosen_scheme ? std::string("/") + crescent::ThemeSchemeId(*s.chosen_scheme) : "";
  if (reduce) out += "/reduce-transparency";
  if (increase) out += "/increase-contrast";
  return out;
}

// The block's "  name: value;" lines by name.
std::map<std::string, std::string> LinesOf(const std::string& css) {
  std::map<std::string, std::string> lines;
  size_t at = 0;
  while (at < css.size()) {
    size_t end = css.find('\n', at);
    if (end == std::string::npos) end = css.size();
    const std::string line = css.substr(at, end - at);
    at = end + 1;
    if (!line.starts_with("  --crescent-") || !line.ends_with(";")) continue;
    const size_t colon = line.find(": ");
    if (colon == std::string::npos) continue;
    lines[line.substr(2, colon - 2)] = line.substr(colon + 2, line.size() - colon - 3);
  }
  return lines;
}

std::string ValueOf(const std::vector<config::ThemeVariable>& variables, std::string_view name) {
  for (const config::ThemeVariable& variable : variables) {
    if (variable.name == name) return variable.value;
  }
  return "<missing>";
}

std::string Hyphens(std::string_view token) {
  std::string out(token);
  std::replace(out.begin(), out.end(), '_', '-');
  return out;
}

// The adapter's list against the templates' and the themes'.
void CheckTable() {
  std::set<std::string_view> adapter;
  for (const crescent::ThemeTokenColour& colour : crescent::kThemeTokenColours) {
    Require(adapter.insert(colour.name).second, std::string(colour.name) + ": once in kThemeTokenColours");
    Require(config::FindThemeToken(colour.name) != nullptr, std::string(colour.name) + ": a theme token");
  }
  std::set<std::string_view> templates;
  for (const config::TemplateToken& token : config::kTemplateTokens) templates.insert(token.name);
  for (std::string_view page : {"page_top", "page_bottom", "page_text", "page_dim"}) {
    Require(templates.contains(page) && !adapter.contains(page), std::string(page) + ": a page colour, from the page rules");
  }
  for (std::string_view name : templates) {
    const bool page = name == "page_top" || name == "page_bottom" || name == "page_text" || name == "page_dim";
    Require(page || adapter.contains(name), std::string(name) + ": a token of the templates has its field");
  }
  for (std::string_view name : adapter) Require(templates.contains(name), std::string(name) + ": is a token of the templates");
  Require(adapter.size() + 4 == templates.size(), "the fields and the four page colours are the templates' tokens");
  // Every colour a theme can set is exported, or is one of the three that are not (the bar's outline is a variable, below, and no token of the templates).
  std::set<std::string_view> unexported(config::kUnexportedTokens.begin(), config::kUnexportedTokens.end());
  for (const config::TokenSpec& spec : config::ThemeTokenSpecs()) {
    if (spec.kind != config::TokenKind::kColor) continue;
    Require(adapter.contains(spec.name) != unexported.contains(spec.name), std::string(spec.name) + ": exported, or one of the three that are not");
  }
  // The variables the core has are the adapter's.
  size_t colours = 0;
  for (const config::ThemeVariableSpec& spec : config::kThemeVariables) colours += spec.kind == config::ThemeVariableKind::kColour ? 1u : 0u;
  Require(colours == templates.size() + 4, "a variable for each token of the templates, and the command bar's four");
  Require(crescent::IsThemeVarsCssPath("theme.css") && crescent::IsThemeVarsCssPath("theme.css?x=1") && crescent::IsThemeVarsCssPath("theme.css#top"),
          "theme.css, with a query or a fragment, is served");
  for (std::string_view other : {"", "start.css", "xtheme.css", "theme.css/", "theme.cs", "theme.css.map", "/theme.css", "Theme.css", "theme_vars.js", "?theme.css"}) {
    Require(!crescent::IsThemeVarsCssPath(other), "\"" + std::string(other) + "\" is not theme.css");
  }
  Require(std::string_view(crescent::kThemeVarsScriptPath) == "theme_vars.js", "the script is theme_vars.js");
}

void CheckLook(const ThemeSettings& s, bool system_dark, bool reduce, bool increase) {
  const crescent::ThemeTokens tokens = crescent::AdjustThemeForAccessibility(crescent::ResolveTheme(s, system_dark), reduce, increase);
  const std::string label = Label(s, system_dark, reduce, increase);
  const config::ThemeCssLook look = crescent::ThemeCssLookFor(tokens);
  const std::vector<config::ThemeVariable> variables = config::ThemeVariables(look);
  Require(variables.size() == config::kThemeVariables.size(), label + ": a value for each variable");

  // The look has every colour of the templates, once.
  std::map<std::string, int> seen;
  for (const config::TokenValue& value : look.look.colors) ++seen[value.name];
  for (const config::TemplateToken& token : config::kTemplateTokens) Require(seen[std::string(token.name)] == 1, label + ": " + std::string(token.name) + " once in the look");
  Require(seen.size() == config::kTemplateTokens.size(), label + ": nothing but those tokens in the look");

  // Each colour is the colour the window paints with, as the empty page writes it.
  for (const crescent::ThemeTokenColour& colour : crescent::kThemeTokenColours) {
    const std::string name = "--crescent-" + Hyphens(colour.name);
    const crescent::PrismColor value = tokens.*(colour.field);
    if (colour.name == "sidebar_middle" && crescent::themecolor::A(value) == 0) {
      const std::string middle = ValueOf(variables, name);
      Require(middle != "<missing>" && middle != "rgba(0, 0, 0, 0.000)", label + ": a sidebar of two colours has a middle: " + middle);
      continue;
    }
    Require(ValueOf(variables, name) == crescent::StartPageCss(value), label + ": " + name + " is " + crescent::StartPageCss(value) + ", got " + ValueOf(variables, name));
  }
  Require(ValueOf(variables, "--crescent-panel-radius") == std::to_string(tokens.panel_radius) + "px", label + ": panel radius");
  Require(ValueOf(variables, "--crescent-content-radius") == std::to_string(tokens.content_radius) + "px", label + ": content radius");
  Require(ValueOf(variables, "--crescent-content-inset") == std::to_string(tokens.content_inset) + "px", label + ": content inset");
  Require(ValueOf(variables, "--crescent-scheme") == (tokens.dark ? "dark" : "light"), label + ": scheme");
  Require(ValueOf(variables, "--crescent-theme") == std::string("\"") + crescent::ThemeId(tokens.theme) + "\"", label + ": the rule set's name");

  // The command bar's edge.
  const crescent::BarLineColors& line = tokens.bar_line_colors;
  Require(ValueOf(variables, "--crescent-bar-outline") == crescent::StartPageCss(tokens.bar_outline), label + ": the bar's outline");
  Require(ValueOf(variables, "--crescent-bar-line-1") == crescent::StartPageCss(line.count ? line.color[0] : 0) &&
              ValueOf(variables, "--crescent-bar-line-3") == crescent::StartPageCss(line.count ? line.color[line.count - 1] : 0),
          label + ": the line's start and end");

  // The page colours: the empty page's gradient, opaque, and text that reads on both ends.
  const crescent::StartPageLook page = crescent::StartPageLookFor(tokens, tokens.accent);
  // The empty page's own gradient, wherever the page's ink reads on it; where neither the theme's ink nor white or black does, the ends are moved (ThemeGradientForInk).
  const crescent::PrismColor ink_there = crescent::ThemePageInk(tokens.tab_text, page.top, page.bottom);
  const bool reads_there = crescent::ThemeInkReads(ink_there, page.top, page.bottom);
  if (reads_there) {
    Require(ValueOf(variables, "--crescent-page-top") == crescent::StartPageCss(page.top), label + ": page top is the empty page's top");
    Require(ValueOf(variables, "--crescent-page-bottom") == crescent::StartPageCss(page.bottom), label + ": page bottom is the empty page's bottom");
  }
  // The empty page's text where the theme's own is opaque; a see-through one is laid over the gradient first (ThemePageInk), so only opaque ink can equal it.
  if (reads_there && crescent::themecolor::A(tokens.tab_text) == 0xFF) {
    Require(ValueOf(variables, "--crescent-page-text") == crescent::StartPageCss(page.text), label + ": page text is the empty page's text");
  }
  Require(ValueOf(variables, "--crescent-page-text").starts_with("#") && ValueOf(variables, "--crescent-page-dim").starts_with("#"), label + ": page ink is never see-through");
  Require(ValueOf(variables, "--crescent-page-top").starts_with("#") && ValueOf(variables, "--crescent-page-bottom").starts_with("#"),
          label + ": the page colours are never see-through");
  const crescent::ThemePageColours colours = crescent::ThemePageColoursFor(tokens);
  for (crescent::PrismColor ink : {colours.text, colours.dim}) {
    Require(crescent::ThemeInkReads(ink, colours.top, colours.bottom), label + ": page text reads on both ends of the gradient");
  }
  Require(crescent::themecolor::A(colours.dim) == 0xFF && crescent::themecolor::A(colours.text) == 0xFF, label + ": opaque page text");
  Require(colours.text == crescent::ThemePageInk(tokens.tab_text, page.top, page.bottom), label + ": the text is made from the theme's text");
  Require(colours.dim == crescent::ThemePageInk(tokens.text_dim, colours.top, colours.bottom) || colours.dim == colours.text,
          label + ": the quieter text is made from the theme's quieter text, or is the text");
  Require(ValueOf(variables, "--crescent-page-dim") == crescent::StartPageCss(colours.dim) && ValueOf(variables, "--crescent-page-text") == crescent::StartPageCss(colours.text),
          label + ": the page ink is what the variables say");

  // The stylesheet and the dictionary say the same.
  const std::string css = crescent::ThemeVariablesCssFor(tokens);
  const std::map<std::string, std::string> lines = LinesOf(css);
  Require(lines.size() == variables.size(), label + ": a line for each variable in theme.css");
  const base::DictValue dict = crescent::ThemeVariablesDict(tokens);
  const base::DictValue* sent = dict.FindDict("variables");
  Require(sent != nullptr && sent->size() == variables.size(), label + ": the dictionary has each variable");
  Require(dict.FindInt("version") == config::kThemeVariablesVersion, label + ": version");
  Require(dict.FindString("scheme") && *dict.FindString("scheme") == (tokens.dark ? "dark" : "light"), label + ": the dictionary's scheme");
  if (sent) {
    for (const config::ThemeVariable& variable : variables) {
      const std::string* in_dict = sent->FindString(variable.name);
      const auto in_css = lines.find(std::string(variable.name));
      Require(in_dict && *in_dict == variable.value && in_css != lines.end() && in_css->second == variable.value, label + ": " + std::string(variable.name) + " is the same everywhere");
    }
  }
  Require(css == crescent::ThemeVariablesCssFor(tokens), label + ": the same look, the same stylesheet");
  Require(css.starts_with(":root {\n") && css.ends_with("}\n"), label + ": a :root block");
}

// The command bar's line by how many colours it has, and none.
void CheckBarLine() {
  const auto stops = [](crescent::BarLine line, crescent::BarLineColors colours) {
    ThemeSettings s;
    s.bar_line = line;
    s.bar_line_colors = colours;
    const std::vector<config::ThemeVariable> variables = config::ThemeVariables(crescent::ThemeCssLookFor(crescent::ResolveTheme(s, true)));
    return ValueOf(variables, "--crescent-bar-line-1") + " " + ValueOf(variables, "--crescent-bar-line-2") + " " + ValueOf(variables, "--crescent-bar-line-3");
  };
  using crescent::BarLine;
  const std::string clear = crescent::StartPageCss(0);
  Require(stops(BarLine::kNone, {}) == clear + " " + clear + " " + clear, "no line: clear");
  Require(stops(BarLine::kColors, {{0xFFFF0000u}, 1}) == "#ff0000 #ff0000 #ff0000", "one colour, three times");
  Require(stops(BarLine::kColors, {{0xFFFF0000u, 0xFF0000FFu}, 2}) == "#ff0000 #800080 #0000ff", "two, and half way: " + stops(BarLine::kColors, {{0xFFFF0000u, 0xFF0000FFu}, 2}));
  Require(stops(BarLine::kColors, {{0xFFFF0000u, 0xFF00FF00u, 0xFF0000FFu}, 3}) == "#ff0000 #00ff00 #0000ff", "three as they are");
  Require(stops(BarLine::kSpectrum, {}) == "#ffe2b8 #d591e5 #46d9ff", "the spectrum: " + stops(BarLine::kSpectrum, {}));
}

// Two Spaces with different looks: different blocks, so a switch shows. And one look changed.
void CheckSpacesDiffer() {
  ThemeSettings dusk;
  dusk.theme = Theme::kAfterglow;
  dusk.custom1 = crescent::PrismRGB(0x7A, 0x3F, 0xD1);
  dusk.chosen_scheme = crescent::ThemeScheme::kDark;
  dusk.space_look = true;
  ThemeSettings dawn = dusk;
  dawn.custom1 = crescent::PrismRGB(0xE0, 0x80, 0x30);
  const crescent::ThemeTokens a = crescent::ResolveTheme(dusk, true);
  const crescent::ThemeTokens b = crescent::ResolveTheme(dawn, true);
  const std::map<std::string, std::string> first = LinesOf(crescent::ThemeVariablesCssFor(a));
  const std::map<std::string, std::string> second = LinesOf(crescent::ThemeVariablesCssFor(b));
  Require(first.at("--crescent-page-top") != second.at("--crescent-page-top"), "Spaces with other colours have another page top");
  Require(first.at("--crescent-accent") != second.at("--crescent-accent"), "Spaces with other colours have another accent");
  Require(first.at("--crescent-theme") == second.at("--crescent-theme"), "the same rules, the same name");
  ThemeSettings light = dusk;
  light.chosen_scheme = crescent::ThemeScheme::kLight;
  const std::map<std::string, std::string> bright = LinesOf(crescent::ThemeVariablesCssFor(crescent::ResolveTheme(light, true)));
  Require(first.at("--crescent-scheme") == "dark" && bright.at("--crescent-scheme") == "light", "light and dark are one variable");
  size_t different = 0;
  for (const auto& [name, value] : first) different += bright.at(name) != value ? 1u : 0u;
  Require(different > 5, "light and dark change many colours: " + std::to_string(different));
  // A theme that has gone (its palette not found) is drawn as Prism, and says so.
  ThemeSettings prism;
  Require(LinesOf(crescent::ThemeVariablesCssFor(crescent::ResolveTheme(prism, true))).at("--crescent-theme") == "\"prism\"", "Prism's name");
}


crescent::PrismColor Rgb(uint32_t value) { return 0xFF000000u | value; }

ThemeSettings DefaultSettings(Theme theme) {
  ThemeSettings s;
  s.theme = theme;
  return s;
}

// Page ink is opaque and reads on both ends of the gradient, whatever its alpha: the contrast of a see-through colour is the contrast of what it makes over the page.
void CheckPageInk() {
  constexpr crescent::PrismColor kWhite = 0xFFFFFFFFu, kBlack = 0xFF000000u;
  // The theme's text and its quieter text are different inks, so a swap of the two shows.
  auto tokens_over = [](uint32_t top, uint32_t bottom, crescent::PrismColor ink, crescent::PrismColor quiet) {
    crescent::ThemeTokens tokens = crescent::ResolveTheme(DefaultSettings(Theme::kEclipse), true);
    tokens.sidebar_top = Rgb(top);
    tokens.sidebar_bottom = Rgb(bottom);
    tokens.tab_text = ink;
    tokens.text_dim = quiet;
    return tokens;
  };
  auto reads = [](crescent::PrismColor ink, crescent::PrismColor top, crescent::PrismColor bottom) {
    return crescent::themecolor::A(ink) == 0xFF && crescent::themecolor::Contrast(ink, top) >= 4.5 && crescent::themecolor::Contrast(ink, bottom) >= 4.5;
  };
  // An Eclipse-derived dim text of white at 6 % over black: nearly nothing on the page. Its channels alone are white, which a test that ignored alpha would pass.
  {
    const crescent::ThemePageColours page = crescent::ThemePageColoursFor(tokens_over(0x000000, 0x0A0A0A, 0x10FFFFFFu, 0x10FFFFFFu));
    Require(page.dim == kWhite && page.text == kWhite, "a nearly clear white over black is replaced by white: " + crescent::StartPageCss(page.dim));
    Require(reads(page.dim, page.top, page.bottom), "the replacement reads");
  }
  // The same ink where laid over the page it does read: kept, flattened over the middle of the gradient, never see-through.
  {
    // The gradient is wide enough that laid over its middle, over its top and over its bottom are three different colours.
    const crescent::PrismColor ink = 0xB0FFFFFFu, quiet = 0xE0C0C0FFu;
    const crescent::ThemePageColours page = crescent::ThemePageColoursFor(tokens_over(0x000000, 0x303030, ink, quiet));
    const crescent::PrismColor middle = crescent::themecolor::Mix(page.top, page.bottom, 0.5);
    Require(page.text == crescent::OpaqueOver(middle, ink) && page.dim == crescent::OpaqueOver(middle, quiet), "a see-through ink is laid over the middle of the gradient, the text and the quieter text each its own");
    Require(reads(page.text, page.top, page.bottom) && reads(page.dim, page.top, page.bottom), "and it reads");
    Require(page.text != crescent::OpaqueOver(page.top, ink) && page.text != crescent::OpaqueOver(page.bottom, ink) && page.text != ink, "not over one end, and not the see-through one");
  }
  // White that is clear over white: the other fallback, black.
  {
    const crescent::ThemePageColours page = crescent::ThemePageColoursFor(tokens_over(0xFFFFFF, 0xF0F0F0, 0x10FFFFFFu, 0x10FFFFFFu));
    Require(page.dim == kBlack && reads(page.dim, page.top, page.bottom), "a clear white over white is replaced by black");
  }
  // No ink reaches 4.5 : 1 on both ends: the ink is white or black, whichever has the better worst case against the two ends (white on a tie), and the end it does
  // not read on is moved away from it, a small step at a time, until it does. Only that end moves, and only the page's gradient.
  {
    const crescent::ThemePageColours both = crescent::ThemePageColoursFor(tokens_over(0xFFFFFF, 0x000000, 0xFF808080u, 0xFF808080u));
    Require(both.dim == kWhite && both.text == kWhite, "a gradient from white to black: a tie goes to white: " + crescent::StartPageCss(both.dim));
    Require(reads(both.text, both.top, both.bottom) && reads(both.dim, both.top, both.bottom), "white reads on both ends of the page's gradient: " + crescent::StartPageCss(both.top) + " " + crescent::StartPageCss(both.bottom));
    Require(both.top != Rgb(0xFFFFFF) && crescent::themecolor::Luminance(both.top) < crescent::themecolor::Luminance(Rgb(0xFFFFFF)), "the white end is darker: " + crescent::StartPageCss(both.top));
    Require(both.bottom == Rgb(0x000000), "the black end is as it was");
    // A small step: the end is only as far as it has to be (the step before it did not read).
    Require(crescent::themecolor::Contrast(kWhite, both.top) < 4.5 * 1.25, "the end stops as soon as the ink reads: " + crescent::StartPageCss(both.top));
    const crescent::ThemePageColours mid = crescent::ThemePageColoursFor(tokens_over(0x6E6E6E, 0xB0B0B0, 0xFF808080u, 0xFF808080u));
    Require(mid.dim == kBlack && mid.text == kBlack, "grey ends where neither reaches 4.5 : 1: black, the better worst case: " + crescent::StartPageCss(mid.dim));
    Require(reads(mid.text, mid.top, mid.bottom), "black reads on both ends of the page's gradient: " + crescent::StartPageCss(mid.top) + " " + crescent::StartPageCss(mid.bottom));
    Require(crescent::themecolor::Luminance(mid.top) > crescent::themecolor::Luminance(Rgb(0x6E6E6E)) && mid.bottom == Rgb(0xB0B0B0), "the dark end is lighter, the light end as it was");
    Require(crescent::themecolor::A(both.dim) == 0xFF && crescent::themecolor::A(mid.dim) == 0xFF, "the fallback is opaque");
    // An ink that reads leaves the gradient exactly as the empty page has it.
    const crescent::ThemePageColours same = crescent::ThemePageColoursFor(tokens_over(0x101018, 0x08080C, 0xFFE0E0FFu, 0xFFC0D0F0u));
    Require(same.top == Rgb(0x101018) && same.bottom == Rgb(0x08080C), "an ink that reads leaves the gradient alone");
  }
  // An opaque ink that reads is the theme's own.
  {
    const crescent::ThemePageColours page = crescent::ThemePageColoursFor(tokens_over(0x101018, 0x08080C, 0xFFE0E0FFu, 0xFFC0D0F0u));
    Require(page.text == 0xFFE0E0FFu && page.dim == 0xFFC0D0F0u, "an opaque ink that reads is kept, the text and the quieter text each its own");
  }
}

// theme.css: the same text whoever asks, with no value of any Space in it.
void CheckFallbackCss() {
  const std::string css = crescent::ThemeFallbackCss();
  Require(css == crescent::ThemeFallbackCss(), "theme.css is the same every time");
  Require(css.starts_with(":root {\n") && css.ends_with("}\n}\n") && css.find("@media (prefers-color-scheme: light) {\n:root {\n") != std::string::npos,
          "theme.css: a dark block and a light one");
  for (const config::ThemeVariableSpec& spec : config::kThemeVariables) {
    size_t at = 0, found = 0;
    while ((at = css.find("  " + std::string(spec.name) + ": ", at)) != std::string::npos) ++found, ++at;
    Require(found == 2, std::string(spec.name) + ": once in each block of theme.css");
  }
  const size_t light_at = css.find("@media (prefers-color-scheme: light)");
  Require(light_at != std::string::npos && css.substr(0, light_at).find("--crescent-scheme: dark;") != std::string::npos && css.substr(light_at).find("--crescent-scheme: light;") != std::string::npos &&
              css.substr(0, light_at).find("--crescent-scheme: light;") == std::string::npos && css.substr(light_at).find("--crescent-scheme: dark;") == std::string::npos,
          "the dark block says dark and the light one says light");
  Require(css.find("--crescent-page-top: #0b0c12;") != std::string::npos && css.find("--crescent-page-top: #f4f3ef;") != std::string::npos,
          "theme.css has the empty page's own first colours");
  // Two Spaces with colours of their own: nothing of either is in it.
  ThemeSettings dusk = DefaultSettings(Theme::kAfterglow);
  dusk.custom1 = crescent::PrismRGB(0x7A, 0x3F, 0xD1);
  dusk.space_look = true;
  ThemeSettings dawn = dusk;
  dawn.custom1 = crescent::PrismRGB(0xE0, 0x80, 0x30);
  for (const ThemeSettings& space : {dusk, dawn}) {
    for (bool system_dark : {false, true}) {
      const std::map<std::string, std::string> lines = LinesOf(crescent::ThemeVariablesCssFor(crescent::ResolveTheme(space, system_dark)));
      for (std::string_view name : {"--crescent-accent", "--crescent-page-top", "--crescent-page-bottom", "--crescent-sidebar-top", "--crescent-sidebar-bottom"}) {
        Require(css.find(lines.at(std::string(name)) + ";") == std::string::npos, "theme.css has no " + std::string(name) + " of a Space: " + lines.at(std::string(name)));
      }
    }
  }
  // It takes no look: the function has no argument to put one in (a call with one does not compile), and it reads no profile.
  static_assert(std::is_same_v<decltype(&crescent::ThemeFallbackCss), std::string (*)()>, "theme.css is made from nothing");
}

// Two windows of one Profile, a Space that follows the computer in one and Lumen (always light) in the other, through the computer's appearance changing: what an
// Auto look resolves to is the computer's, never what the other window last told the shared theme service.
void CheckSystemAppearance() {
  ThemeSettings home = DefaultSettings(Theme::kAfterglow);
  home.custom1 = crescent::PrismRGB(0x3A, 0x66, 0xCC);
  home.chosen_scheme = crescent::ThemeScheme::kAuto;
  home.space_look = true;
  ThemeSettings work = DefaultSettings(Theme::kLumen);
  work.space_look = true;
  bool computer_dark = true;
  // What each window's page is told: its Space's look resolved with the computer's appearance (theme_apply.cc, SystemUsesDarkColors), the accessibility settings off.
  auto page_scheme = [&](const ThemeSettings& space) {
    const crescent::ThemeTokens tokens = crescent::AdjustThemeForAccessibility(crescent::ResolveTheme(space, computer_dark), false, false);
    const base::DictValue dict = crescent::ThemeVariablesDict(tokens);
    const std::string* scheme = dict.FindString("scheme");
    return scheme ? *scheme : std::string("<missing>");
  };
  for (bool dark : {true, false, true, false}) {
    computer_dark = dark;
    Require(page_scheme(home) == (dark ? "dark" : "light"), std::string("Auto follows the computer: ") + (dark ? "dark" : "light"));
    Require(page_scheme(work) == "light", "Lumen stays light when the computer is " + std::string(dark ? "dark" : "light"));
  }
  // The same Auto look with the other window's Lumen in front is not light because of it.
  computer_dark = true;
  Require(page_scheme(home) == "dark", "Auto stays dark with a Lumen window in front");
}

void CheckChangeAffects() {
  Require(crescent::ThemeChangeAffects("", "home"), "a change of any Space is a change for a page of Home");
  Require(crescent::ThemeChangeAffects("home", "home"), "a change of Home is a change for a page of Home");
  Require(!crescent::ThemeChangeAffects("work", "home"), "a change of Work is not one for a page of Home");
  Require(crescent::ThemeChangeAffects("work", ""), "a page of no Space of its own shows the shown Space, which any change can be");
  Require(crescent::ThemeChangeAffects("", ""), "a change of any Space, a page of none");
  // A tab moved to another Space (Move to Space, Delete with Move): no window changes its Space, the page is told "a Space may have changed" (empty), and it sends its
  // look again only if the Space it is in now looks another way.
  ThemeSettings home_look = DefaultSettings(Theme::kAfterglow);
  home_look.custom1 = crescent::PrismRGB(0x3A, 0x66, 0xCC);
  home_look.space_look = true;
  ThemeSettings trips_look = home_look;
  trips_look.custom1 = crescent::PrismRGB(0xCC, 0x66, 0x3A);
  const base::DictValue in_home = crescent::ThemeVariablesDict(crescent::ResolveTheme(home_look, true));
  const base::DictValue in_trips = crescent::ThemeVariablesDict(crescent::ResolveTheme(trips_look, true));
  const base::DictValue in_other_home = crescent::ThemeVariablesDict(crescent::ResolveTheme(home_look, true));
  Require(crescent::ThemeChangeAffects("", "trips") && crescent::ThemeChangeAffects("", "home"), "a tab moved is told to every page, whatever Space it is in");
  Require(crescent::ThemeVariablesNeedSending(in_home.Clone(), in_trips), "a page moved to a Space of another look is sent that look");
  Require(!crescent::ThemeVariablesNeedSending(in_home.Clone(), in_other_home), "a page moved to a Space that looks the same is sent nothing");
  Require(crescent::ThemeVariablesNeedSending(std::nullopt, in_home), "a page that has been sent nothing is sent its look");
  Require(!crescent::ThemeVariablesNeedSending(in_trips.Clone(), in_trips), "and told again of what it has, it is sent nothing");
  // A theme of one's own reports the rules it is built on.
  ThemeSettings harbor;
  harbor.theme = crescent::ThemeRef("harbor", Theme::kAfterglow, "Harbor");
  const std::map<std::string, std::string> lines = LinesOf(crescent::ThemeVariablesCssFor(crescent::ResolveTheme(harbor, true)));
  Require(lines.at("--crescent-theme") == "\"afterglow\"", "a theme built on Afterglow says afterglow: " + lines.at("--crescent-theme"));
  ThemeSettings ember = harbor;
  ember.theme = crescent::ThemeRef("ember", Theme::kEclipse, "Ember");
  Require(LinesOf(crescent::ThemeVariablesCssFor(crescent::ResolveTheme(ember, true))).at("--crescent-theme") == "\"eclipse\"", "and one built on Eclipse says eclipse");
}

}  // namespace

int main() {
  base::AtExitManager at_exit;
  crescent::LoadShippedThemesForTesting();  // the names, shades and defaults the browser reads at startup
  CheckTable();
  for (Theme theme : crescent::kAllThemes) {
    std::vector<ThemeSettings> variants;
    ThemeSettings base;
    base.theme = theme;
    if (theme == Theme::kPrism) {
      for (auto mode : {crescent::AppearanceMode::kSpectrum, crescent::AppearanceMode::kMono}) {
        base.prism_mode = mode;
        variants.push_back(base);
      }
    } else {
      for (const auto& preset : crescent::ThemePresets(theme)) {
        base.preset = preset.id;
        variants.push_back(base);
      }
      for (uint32_t color : {0xFFFF0000u, 0xFF00FF66u, 0xFF101010u, 0xFFF0F0F0u, 0xFF7A3FD1u}) {
        ThemeSettings custom = base;
        custom.custom1 = color;
        if (theme == Theme::kAfterglow) custom.custom2 = 0xFFFFE08Au;
        variants.push_back(custom);
      }
    }
    for (auto s : variants) {
      for (auto scheme : {crescent::ThemeScheme::kLight, crescent::ThemeScheme::kDark, crescent::ThemeScheme::kAuto}) {
        s.chosen_scheme = scheme;
        for (bool system_dark : {false, true}) {
          for (bool reduce : {false, true}) {
            for (bool increase : {false, true}) CheckLook(s, system_dark, reduce, increase);
          }
        }
      }
    }
  }
  CheckBarLine();
  CheckSpacesDiffer();
  CheckPageInk();
  CheckFallbackCss();
  CheckSystemAppearance();
  CheckChangeAffects();
  std::cout << checks << " checks, " << failures << " failures\n";
  if (failures == 0) std::cout << "THEME_CSS_PASS\n";
  return failures == 0 ? 0 : 1;
}
