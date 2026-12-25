// Copyright 2026 Crescent Authors. MIT License.
// Theme variables (v0.2 step 6, docs/plans/v0.2/themes-boosts-mods.md A1): the colours and sizes of the look a window shows, written as CSS custom properties,
// `--crescent-*`, for Crescent's own pages (the empty page, later the page renderer), and for the SuperBoost and mod code that reads them (rows 5 and 15).
// Here: the one fixed list of names, and how a look's values become a block of CSS. The browser fills a ThemeCssLook from ThemeTokens and sends the result
// (chromium/crescent/theme_vars_handler.h). See README.md ("Theme variables").
//
//   :root {
//     --crescent-frame: #11141c;
//     --crescent-sidebar-top: rgba(17, 20, 28, 0.500);
//     --crescent-panel-radius: 12px;
//     --crescent-scheme: dark;
//     --crescent-theme: "prism";
//   }
//
// The values are made only from the look's own data: a colour is written from its four channels, a size from a number held between 0 and kMaxThemeCssPixels,
// the scheme is one of two words, and the one text, the theme's name, is written as a quoted CSS string in which every character that is not a letter, a digit,
// a space or one of - _ . is a hex escape, so no value can end its declaration, end the block, open a comment or start a rule. Nothing of a page or a file's text
// is ever copied into the block unescaped.
//
// The names are a contract (theme_css_names.lock, append only): a name is never removed, renamed or given another meaning within kThemeVariablesVersion 1.
//
// Pure, C++20, standard library only, no exceptions, no file I/O, no clocks, no threads.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/theme_template.h"  // TemplateLook, kTemplateTokens

namespace crescent::config {

inline constexpr int kThemeVariablesVersion = 1;
inline constexpr std::string_view kThemeVariablePrefix = "--crescent-";
// A size is held between 0 and this many pixels (the themes' own limit is 32).
inline constexpr int kMaxThemeCssPixels = 64;
// How many characters of the theme's name are kept.
inline constexpr size_t kMaxThemeCssStringCharacters = 64;

// What a variable holds.
enum class ThemeVariableKind {
  kColour,   // #rrggbb, or rgba(r, g, b, a) where the colour is see-through
  kSize,     // 12px
  kKeyword,  // dark or light
  kString,   // "prism"
};

// One variable of the list below. `source` is where its value comes from: for a colour, the name of its token in kTemplateTokens (underscores, as the templates
// write them), or for the four of the command bar's edge a field of ThemeCssLook; for the others, the field of ThemeCssLook.
struct ThemeVariableSpec {
  std::string_view name;
  ThemeVariableKind kind;
  std::string_view source;
};

// Every variable, in the order they are written. The colours are the names of kTemplateTokens with hyphens for underscores, in its order (the test holds the two
// together, and the names against theme_css_names.lock); then the sizes and words; then what came later, at the end (the command bar's edge). Each is always written: `--crescent-sidebar-middle` is half way between the top and the bottom where the
// look has no middle stop, as {{ crescent_sidebar_middle }} is in a template.
inline constexpr std::array<ThemeVariableSpec, 43> kThemeVariables = {{
    {"--crescent-frame", ThemeVariableKind::kColour, "frame"},
    {"--crescent-sidebar-top", ThemeVariableKind::kColour, "sidebar_top"},
    {"--crescent-sidebar-bottom", ThemeVariableKind::kColour, "sidebar_bottom"},
    {"--crescent-sidebar-middle", ThemeVariableKind::kColour, "sidebar_middle"},
    {"--crescent-toolbar", ThemeVariableKind::kColour, "toolbar"},
    {"--crescent-omnibox", ThemeVariableKind::kColour, "omnibox"},
    {"--crescent-omnibox-hover", ThemeVariableKind::kColour, "omnibox_hover"},
    {"--crescent-text", ThemeVariableKind::kColour, "text"},
    {"--crescent-text-dim", ThemeVariableKind::kColour, "text_dim"},
    {"--crescent-icon", ThemeVariableKind::kColour, "icon"},
    {"--crescent-separator", ThemeVariableKind::kColour, "separator"},
    {"--crescent-page-bar", ThemeVariableKind::kColour, "page_bar"},
    {"--crescent-page-bar-text", ThemeVariableKind::kColour, "page_bar_text"},
    {"--crescent-page-bar-dim", ThemeVariableKind::kColour, "page_bar_dim"},
    {"--crescent-page-bar-hover", ThemeVariableKind::kColour, "page_bar_hover"},
    {"--crescent-page-bar-danger", ThemeVariableKind::kColour, "page_bar_danger"},
    {"--crescent-page-bar-line", ThemeVariableKind::kColour, "page_bar_line"},
    {"--crescent-tab-selected", ThemeVariableKind::kColour, "tab_selected"},
    {"--crescent-tab-selected-text", ThemeVariableKind::kColour, "tab_selected_text"},
    {"--crescent-tab-hover", ThemeVariableKind::kColour, "tab_hover"},
    {"--crescent-tab-text", ThemeVariableKind::kColour, "tab_text"},
    {"--crescent-accent", ThemeVariableKind::kColour, "accent"},
    {"--crescent-accent-ink", ThemeVariableKind::kColour, "accent_ink"},
    {"--crescent-panel", ThemeVariableKind::kColour, "panel"},
    {"--crescent-panel-line", ThemeVariableKind::kColour, "panel_line"},
    {"--crescent-panel-text", ThemeVariableKind::kColour, "panel_text"},
    {"--crescent-panel-dim", ThemeVariableKind::kColour, "panel_dim"},
    {"--crescent-panel-selected", ThemeVariableKind::kColour, "panel_selected"},
    {"--crescent-panel-selected-text", ThemeVariableKind::kColour, "panel_selected_text"},
    {"--crescent-panel-button", ThemeVariableKind::kColour, "panel_button"},
    {"--crescent-page-top", ThemeVariableKind::kColour, "page_top"},
    {"--crescent-page-bottom", ThemeVariableKind::kColour, "page_bottom"},
    {"--crescent-page-text", ThemeVariableKind::kColour, "page_text"},
    {"--crescent-page-dim", ThemeVariableKind::kColour, "page_dim"},
    {"--crescent-panel-radius", ThemeVariableKind::kSize, "panel_radius"},
    {"--crescent-content-radius", ThemeVariableKind::kSize, "content_radius"},
    {"--crescent-content-inset", ThemeVariableKind::kSize, "content_inset"},
    {"--crescent-scheme", ThemeVariableKind::kKeyword, "light"},
    {"--crescent-theme", ThemeVariableKind::kString, "theme"},
    {"--crescent-bar-outline", ThemeVariableKind::kColour, "bar_outline"},
    {"--crescent-bar-line-1", ThemeVariableKind::kColour, "bar_line_1"},
    {"--crescent-bar-line-2", ThemeVariableKind::kColour, "bar_line_2"},
    {"--crescent-bar-line-3", ThemeVariableKind::kColour, "bar_line_3"},
}};

// What the browser knows of the look a window shows. `look` is the one the templates take (row 3): `look.light` is the mode on screen, `look.colors` holds one
// colour for each name of kTemplateTokens, as TemplateLook says, and `look.name` is not used here (a theme's own name is not sent to a page).
struct ThemeCssLook {
  ThemeCssLook();
  ThemeCssLook(const ThemeCssLook&);
  ThemeCssLook(ThemeCssLook&&);
  ThemeCssLook& operator=(const ThemeCssLook&);
  ThemeCssLook& operator=(ThemeCssLook&&);
  ~ThemeCssLook();

  TemplateLook look;
  std::string theme;  // the rule set's name: prism, afterglow, lumen, eclipse, meridian or palette
  int panel_radius = 12;
  int content_radius = 10;
  int content_inset = 6;
  // The command bar's edge: its outline, and its line at the start, the middle and the end. Clear where the bar has none.
  uint32_t bar_outline = 0;
  std::array<uint32_t, 3> bar_line = {};
};

// One variable and the text it is set to.
struct ThemeVariable {
  ThemeVariable();
  ThemeVariable(std::string_view variable_name, std::string variable_value);
  ThemeVariable(const ThemeVariable&);
  ThemeVariable(ThemeVariable&&);
  ThemeVariable& operator=(const ThemeVariable&);
  ThemeVariable& operator=(ThemeVariable&&);
  ~ThemeVariable();

  std::string_view name;  // one of kThemeVariables
  std::string value;
  bool operator==(const ThemeVariable&) const = default;
};

// "#rrggbb" for an opaque colour, else "rgba(r, g, b, a)" with the alpha as a fraction of three decimals (0xFF000000 and a colour left out of a look are
// "#000000" and "rgba(0, 0, 0, 0.000)").
std::string ThemeCssColour(uint32_t argb);
// "12px", held between 0 and kMaxThemeCssPixels.
std::string ThemeCssSize(int pixels);
// `text` as a quoted CSS string: at most kMaxThemeCssStringCharacters characters; each that is not an ASCII letter, digit, space or one of - _ . is a hex escape
// (\XXXXXX followed by a space); a byte that is not part of valid UTF-8, and a control character, is U+FFFD. Nothing but those and the two quotes is written.
std::string ThemeCssString(std::string_view text);

// Every variable of kThemeVariables with its value, in that order.
std::vector<ThemeVariable> ThemeVariables(const ThemeCssLook& look);
// The same as one block: ":root {" then a line "  name: value;" for each, then "}" and a line end.
std::string ThemeVariablesCss(const ThemeCssLook& look);

}  // namespace crescent::config
