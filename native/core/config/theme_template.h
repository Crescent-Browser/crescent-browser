// Copyright 2026 Crescent Authors. MIT License.
// Theme templates (v0.2 step 6, docs/plans/v0.2/themes-boosts-mods.md A2): a text file, `<name>.tpl`, whose {{ placeholders }} are filled with the colours of the
// theme on screen, for another app to read. Here: the placeholders and filling them in, the colours a look gives them, the hues a rule theme takes from a table,
// and which files of a themed folder are read. The browser half finds the folders, writes the output and says what happened. See README.md ("Theme templates").
//
//   {{ background }}                        #rrggbb
//   {{ background_strip }}                  rrggbb
//   {{ background_rgb }}                    26,27,38
//   {{ mix background foreground 15% }}     the first colour, 15% of the way to the second
//   {{ mix_strip a b 15% }}, {{ mix_rgb a b 15% }}
//   {{ mode }} (also {{ theme_type }})      dark or light
//   {{ name }}                              the theme's name, as it is
//   {{ name_json }}                         the theme's name as a JSON string, its quotes included
//   \{{                                     a {{ of its own
//
// The syntax is Omarchy's (default/themed, commit 8351a14), with three differences: a placeholder that means nothing fails the template instead of staying in it,
// `\{{` and {{ name_json }} are new, and the Hyprland and shell gradient functions are not here. As there, an amount may be written 15%, 15 or 0.15, and in {{{ name }}} the last two
// braces open. A placeholder ends on the line it starts.
//
// Pure, C++20, standard library only, no exceptions, no file I/O, no clocks, no threads.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/theme_files.h"  // TokenValue, PaletteTheme

namespace crescent::config {

inline constexpr char kThemeTemplatesFolderName[] = "themed";
inline constexpr std::string_view kThemeTemplateSuffix = ".tpl";
inline constexpr size_t kMaxThemeTemplates = 64;
inline constexpr size_t kMaxThemeTemplateBytes = 256u * 1024;
inline constexpr size_t kMaxThemeTemplateOutputBytes = 1024u * 1024;

// ---- What a template can name ----

struct TemplateColours {
  TemplateColours();
  TemplateColours(const TemplateColours&);
  TemplateColours(TemplateColours&&);
  TemplateColours& operator=(const TemplateColours&);
  TemplateColours& operator=(TemplateColours&&);
  ~TemplateColours();

  bool light = false;  // {{ mode }}
  std::string name;    // {{ name }} and {{ name_json }}: the theme's name
  // By placeholder name, without _strip or _rgb; 0xAARRGGBB, written without the alpha.
  std::map<std::string, uint32_t, std::less<>> colors;
  bool operator==(const TemplateColours&) const = default;
};

// A colour token of a window: {{ crescent_<name> }}. `behind` is the surface the browser paints it on: a see-through colour is laid over it, so that what a
// template gets is opaque. It comes earlier in the table, or is page_top, or is kWindowSurface. Where `behind` is empty Crescent paints nothing of its own
// behind the colour, and its alpha is dropped, as the empty page does. README.md lists each name with its surface.
// The window itself, under the frame: kWindowBackdrop, whatever the theme says.
inline constexpr std::string_view kWindowSurface = "window";

struct TemplateToken {
  std::string_view name;
  std::string_view behind;
};

// Every colour of chromium/crescent/themes.h's ThemeTokens but the ones of kUnexportedTokens (the test holds the two against ThemeTokenSpecs), then the four page
// colours. The names are those of the --crescent-* variables (A1), with underscores for hyphens.
inline constexpr std::array<TemplateToken, 34> kTemplateTokens = {{
    {"frame", kWindowSurface},
    {"sidebar_top", "frame"},
    {"sidebar_bottom", "frame"},
    {"sidebar_middle", "frame"},
    {"toolbar", "frame"},
    {"omnibox", "toolbar"},
    {"omnibox_hover", "toolbar"},
    {"text", "sidebar_top"},
    {"text_dim", "sidebar_top"},
    {"icon", "toolbar"},
    {"separator", "toolbar"},
    {"page_bar", "frame"},
    {"page_bar_text", "page_bar"},
    {"page_bar_dim", "page_bar"},
    {"page_bar_hover", "page_bar"},
    {"page_bar_danger", "page_bar"},
    {"page_bar_line", "page_bar"},
    {"tab_selected", "sidebar_top"},
    {"tab_selected_text", "tab_selected"},
    {"tab_hover", "sidebar_top"},
    {"tab_text", "sidebar_top"},
    {"accent", "sidebar_top"},
    {"accent_ink", "accent"},
    {"panel", "page_top"},
    {"panel_line", "panel"},
    {"panel_text", "panel"},
    {"panel_dim", "panel"},
    {"panel_selected", "panel"},
    {"panel_selected_text", "panel_selected"},
    {"panel_button", "panel"},
    {"page_top", ""},
    {"page_bottom", ""},
    {"page_text", "page_top"},
    {"page_dim", "page_top"},
}};
// Colours of ThemeTokens that describe how Crescent paints its own window: no template names them. (The command bar's outline has a CSS variable, theme_css.h.)
inline constexpr std::array<std::string_view, 3> kUnexportedTokens = {"glow", "bar_outline", "seed"};
inline constexpr std::string_view kTemplateTokenPrefix = "crescent_";

// The hues of a theme that has none of its own (the five rule themes, and a palette that leaves one out): one for dark, one for light. README.md has the same
// table. brown and the bright_ forms are worked out from these as for a colors.toml that leaves them out.
struct TemplateHue {
  std::string_view name;
  uint32_t dark;
  uint32_t light;
};
inline constexpr std::array<TemplateHue, 7> kTemplateHues = {{
    {"red", 0xFFF47A7Au, 0xFFB3261Eu},
    {"yellow", 0xFFE5C463u, 0xFF7A5600u},
    {"orange", 0xFFF09A5Eu, 0xFF9C4400u},
    {"green", 0xFF8CCF7Eu, 0xFF246B2Bu},
    {"cyan", 0xFF62CDD6u, 0xFF006673u},
    {"blue", 0xFF6CB0F5u, 0xFF1A5BB5u},
    {"magenta", 0xFFCB92E8u, 0xFF8A35A8u},
}};

// What the browser knows of the look a template follows.
struct TemplateLook {
  TemplateLook();
  TemplateLook(const TemplateLook&);
  TemplateLook(TemplateLook&&);
  TemplateLook& operator=(const TemplateLook&);
  TemplateLook& operator=(TemplateLook&&);
  ~TemplateLook();

  bool light = false;  // the mode on screen
  std::string name;    // the theme's name
  // The window's colours, by the names of kTemplateTokens: the ThemeTokens fields, and the page colours. Every entry is read as a colour; other names are passed
  // over, and one left out is taken as clear.
  std::vector<TokenValue> colors;
};

// Every name a template may use: each of kTemplateTokens with its prefix, and each of PaletteColorKeys().
// Without `palette` (a rule theme) the palette names come from the tokens: background is page_top, dark_background page_bottom, lighter_background panel,
// foreground text, dark_foreground text_dim, muted separator, selection tab_selected, accent accent; the hues from kTemplateHues; the rest filled in as for a
// colors.toml. With `palette` (a palette theme, Follow Omarchy included) they are the palette's own, turned to look.light where it is written the other way.
// A sidebar_middle that is clear or left out is half way between the top and the bottom.
TemplateColours MakeTemplateColours(const TemplateLook& look, const std::optional<PaletteTheme>& palette);

// ---- Filling in ----

struct TemplateError {
  size_t line = 0;    // from 1
  size_t column = 0;  // from 1, in characters; a leading byte order mark is not counted
  std::string message;
};

struct RenderedTemplate {
  RenderedTemplate();
  RenderedTemplate(const RenderedTemplate&);
  RenderedTemplate(RenderedTemplate&&);
  RenderedTemplate& operator=(const RenderedTemplate&);
  RenderedTemplate& operator=(RenderedTemplate&&);
  ~RenderedTemplate();

  bool ok = false;
  std::string output;   // empty unless ok
  TemplateError error;  // set unless ok; only the first mistake
};

// What a render cost, in bytes, for holding it to its bounds.
struct RenderStats {
  size_t reserved = 0;      // the output's capacity once written, which reserve() may round up; 0 for a template that failed
  size_t written = 0;       // what is in the output
  size_t name_checked = 0;  // the bytes of the name looked at, to see that it is UTF-8 and to measure it as a JSON string
};

// The whole template or nothing. It is UTF-8 and at most kMaxThemeTemplateBytes, the output at most kMaxThemeTemplateOutputBytes. Line ends, a byte order mark
// and everything outside a placeholder are kept byte for byte, and what a placeholder gives is not read again. The output is measured before any of it is
// written, so at most that many bytes are ever written and a template that does not fit writes none. The name is looked at only as far as it could still fit,
// and must be UTF-8 where a template asks for it.
RenderedTemplate RenderTemplate(std::string_view text, const TemplateColours& colours, RenderStats* stats = nullptr);

// ---- Which files ----

// "obsidian.css.tpl" gives "obsidian.css". None for a name that is not a template's: it does not end in .tpl, nothing is left without it, or it starts with a
// dot. None either where what is left is not a safe file name on every system: it holds one of / \ : < > " | ? *, a control or format character, or bytes that
// are not UTF-8; it ends in a dot or a space; or it is a Windows device name (CON, NUL, COM1 and the others, with any extension).
std::optional<std::string> ThemeTemplateOutputName(std::string_view file_name);

// Which of the files of a themed folder are templates, each list in byte order. Two whose output names differ only in the case of ASCII letters would write one
// file on some volumes: the first in byte order is taken. The first kMaxThemeTemplates are read; `over` are the ones left out. `warnings` has a line for each
// .tpl file passed over for its name (hidden ones are passed over in silence), the first kMaxThemeWarnings of them.
struct ThemeTemplateFiles {
  ThemeTemplateFiles();
  ThemeTemplateFiles(const ThemeTemplateFiles&);
  ThemeTemplateFiles(ThemeTemplateFiles&&);
  ThemeTemplateFiles& operator=(const ThemeTemplateFiles&);
  ThemeTemplateFiles& operator=(ThemeTemplateFiles&&);
  ~ThemeTemplateFiles();

  std::vector<std::string> read;
  std::vector<std::string> over;
  std::vector<std::string> warnings;
  size_t more_warnings = 0;
};
ThemeTemplateFiles SelectThemeTemplates(std::vector<std::string> file_names);

}  // namespace crescent::config
