// Copyright 2026 Crescent Authors. MIT License.
// Palette themes (issue #281): the `palette` rule set, which draws a window from nothing but an Omarchy colors.toml (read by theme_files.h). Here: the colours
// taken from a palette, the shades it offers, its other light or dark form, and the one table that says which token comes from which colour, with the
// readability rules applied to it. The browser (chromium/crescent/themes.h) adds the sizes and the bar above each page. See README.md ("Theme folders").
//
// C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/theme_files.h"

namespace crescent::config {

inline constexpr char kPaletteRules[] = "palette";
inline constexpr char kPaletteShadeLabel[] = "Accent";
inline constexpr char kPaletteSummary[] = "Colours from colors.toml";
// Omarchy's older way to say a theme is light: an empty file with this name.
inline constexpr char kLightModeFileName[] = "light.mode";

// The hues a palette theme offers as shades, in the order they are listed.
inline constexpr std::array<std::string_view, 13> kPaletteHues = {
    "red",        "yellow",        "orange",       "green",       "cyan",       "blue",          "magenta",
    "bright_red", "bright_yellow", "bright_green", "bright_cyan", "bright_blue", "bright_magenta"};

// PaletteTheme, what a window takes from a palette, is declared in theme_files.h.
// False, with `error`, when the palette lacks a background or a foreground. `palette` is what ReadPalette gave, so what could be filled in is there.
bool MakePaletteTheme(const ThemePalette& palette, PaletteTheme* out, std::string* error);

// Every name the palette holds (its neutrals, accent, hues and `others`) with its colour. FillPaletteColors over it gives back the filled colors.toml.
std::map<std::string, uint32_t, std::less<>> PaletteNames(const PaletteTheme& palette);

// The theme's shades: its hues (one tile for equal colours), each named for its key, their primary the hue. The default is the one whose colour is the accent;
// where the accent is no hue's, a shade "accent" in that colour comes first and is the default. So the theme looks as it is written until another is chosen.
std::vector<ThemeShade> PaletteShades(const PaletteTheme& palette, std::string* default_shade);

// The palette as a light or a dark window draws it: itself in its own mode; in the other, its foreground and background change places, each pushed towards the
// end of the scale it now sits on. The accent and the hues stay; a neutral the file writes under another name (color8, selection_foreground) is dropped.
PaletteTheme PaletteInMode(const PaletteTheme& palette, bool light);

// ---- The mapping ----

// What a token is taken from. The names say the colors.toml key; kRaised is lighter_background (or the background moved a little towards the foreground where
// the two are the same), and the rest are mixes.
enum class PaletteRole {
  kBackground,      // background
  kDeep,            // dark_background
  kRaised,          // lighter_background
  kButton,          // raised, 12% towards the foreground
  kText,            // foreground
  kDim,             // dark_foreground
  kIcon,            // background, 75% towards the text
  kLine,            // muted
  kHover,           // background, 50% towards the selected surface
  kSelected,        // selection, 20% towards the accent
  kSelectedText,    // bright_foreground, or the background where that reads better
  kAccent,          // the chosen shade or colour (the default shade is the palette's accent)
  kAccentInk,       // white or near-black, whichever reads better on the accent
};

struct PaletteMapping {
  std::string_view token;  // a ThemeTokens colour field, as theme files name it
  PaletteRole role;
};
// The one table of the palette rules (docs/manual/themes.md lists the same).
inline constexpr std::array<PaletteMapping, 25> kPaletteMapping = {{
    {"sidebar_top", PaletteRole::kBackground},
    {"sidebar_bottom", PaletteRole::kDeep},
    {"frame", PaletteRole::kDeep},
    {"toolbar", PaletteRole::kDeep},
    {"omnibox", PaletteRole::kBackground},
    {"omnibox_hover", PaletteRole::kRaised},
    {"page_bar", PaletteRole::kRaised},
    {"text", PaletteRole::kText},
    {"tab_text", PaletteRole::kText},
    {"text_dim", PaletteRole::kDim},
    {"icon", PaletteRole::kIcon},
    {"separator", PaletteRole::kLine},
    {"tab_hover", PaletteRole::kHover},
    {"tab_selected", PaletteRole::kSelected},
    {"tab_selected_text", PaletteRole::kSelectedText},
    {"accent", PaletteRole::kAccent},
    {"seed", PaletteRole::kAccent},
    {"accent_ink", PaletteRole::kAccentInk},
    {"panel", PaletteRole::kRaised},
    {"panel_line", PaletteRole::kLine},
    {"panel_text", PaletteRole::kText},
    {"panel_dim", PaletteRole::kDim},
    {"panel_selected", PaletteRole::kSelected},
    {"panel_selected_text", PaletteRole::kSelectedText},
    {"panel_button", PaletteRole::kButton},
}};

// The readability minimums the palette rules keep (the others' pairs, README.md): the sidebar's text and tab titles on its top and bottom and a panel's text on
// the panel; dim text on both; the selected tab and panel row against their own text; and the selected tab against the sidebar.
inline constexpr double kPaletteTextContrast = 7.0;
inline constexpr double kPaletteDimContrast = 4.5;
inline constexpr double kPaletteSelectedContrast = 4.6;
inline constexpr double kPaletteSelectedStandsOut = 1.15;

double ThemeContrast(uint32_t a, uint32_t b);

// The colour tokens of a palette drawn in its own `light`, with `accent` chosen, in kPaletteMapping's order, readable. Where a colour has to move it is the
// text towards white or black, and a surface only where that is not enough. `palette` is as PaletteInMode gave it.
std::vector<TokenValue> PaletteTokens(const PaletteTheme& palette, uint32_t accent);

// "tokyo-night" as "Tokyo Night": what a palette theme is called when no file names it.
std::string ThemeNameFromId(std::string_view id);

}  // namespace crescent::config
