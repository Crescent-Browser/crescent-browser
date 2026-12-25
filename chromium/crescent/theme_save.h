// Copyright 2026 Crescent Authors. MIT License.
// Save as theme (issue #281): what the look in a Space's theme editor becomes as a theme of one's own, so that choosing the new theme with nothing else
// changed draws that look. Pure; tested in theme_save_smoke. The text of the files is native/core/config/theme_save.h's and writing them is
// ConfigService::SaveTheme's.
#pragma once

#include <algorithm>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/i18n/case_conversion.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "crescent/themes.h"
#include <native/core/config/theme_save.h>

namespace crescent {

// Two names that differ only in case or in the spaces around them are one name.
inline std::u16string FoldedThemeName(std::u16string_view name) {
  return base::i18n::FoldCase(base::TrimWhitespace(name, base::TRIM_ALL));
}

// Whether a theme the pickers list, built-in or the person's own, is already called `name`.
inline bool ThemeNameTaken(std::string_view name) {
  const std::u16string wanted = FoldedThemeName(base::UTF8ToUTF16(name));
  const std::vector<ThemeRef> themes = ThemesInPickerOrder();
  return std::any_of(themes.begin(), themes.end(), [&](const ThemeRef& theme) { return FoldedThemeName(ThemeName(theme)) == wanted; });
}

inline std::string ThemeNameTakenMessage(std::string_view name) {
  return "There is already a theme named \u201c" + std::string(name) + "\u201d. Choose another name.";
}

// The name offered: "<theme> <shade>", or "<theme> Custom" for colours picked by hand and for a theme with no shades; with " 2", " 3" and so on where a theme
// is already called that.
inline std::string SuggestedThemeName(const ThemeSettings& look) {
  // A copy of Omarchy's colours does not follow them, so its name does not say it does.
  std::string name = look.theme.id == config::kOmarchyThemeId ? std::string("Omarchy") : base::UTF16ToUTF8(ThemeName(look.theme));
  if (look.custom1 || ThemePresets(look.theme).empty()) {
    name += " Custom";
  } else {
    name += " " + base::UTF16ToUTF8(ThemePresetInEffect(look.theme, look.preset).name);
  }
  std::string offered = config::CutThemeName(name);
  for (int n = 2; ThemeNameTaken(offered); ++n) {
    const std::string number = " " + std::to_string(n);
    offered = config::CutThemeName(name, config::kMaxThemeNameBytes - number.size()) + number;
  }
  return offered;
}

namespace themesave {

inline config::TokenValue Colour(const char* name, PrismColor color) {
  config::TokenValue token;
  token.name = name;
  token.color = color;
  return token;
}

// A theme's tokens as they go into a copy: the colour ones are left behind where the colours were picked by hand, which beat them.
inline std::vector<config::TokenValue> Tokens(const std::vector<config::TokenValue>& tokens, bool picked) {
  std::vector<config::TokenValue> kept;
  for (const config::TokenValue& token : tokens) {
    if (!picked || !config::IsColourToken(token.kind)) kept.push_back(token);
  }
  return kept;
}

inline bool HasColourTokens(const ThemeDefinition& data) {
  for (const auto* list : {&data.tokens, &data.dark_tokens, &data.light_tokens}) {
    if (std::any_of(list->begin(), list->end(), [](const config::TokenValue& token) { return config::IsColourToken(token.kind); })) return true;
  }
  return false;
}

// Writes `token` in a theme's tables so that it is what both modes read: in [tokens], and over a value of the same name that [tokens.dark] or [tokens.light] has, there or
// in the base (`data`), since those win.
inline void Put(const ThemeDefinition& data, const config::TokenValue& token, config::SavedTheme* saved) {
  const auto named = [&token](const config::TokenValue& other) { return other.name == token.name; };
  const auto put = [&](std::vector<config::TokenValue>* list) {
    std::erase_if(*list, named);
    list->push_back(token);
  };
  put(&saved->tokens);
  if (std::ranges::any_of(data.dark_tokens, named) || std::ranges::any_of(saved->dark_tokens, named)) put(&saved->dark_tokens);
  if (std::ranges::any_of(data.light_tokens, named) || std::ranges::any_of(saved->light_tokens, named)) put(&saved->light_tokens);
}

// What the look chose for the command bar's edge, as the tokens of the same names. A border that is the accent becomes the accent's colour, one for each mode where the
// rules have two: a theme's file has no word for it.
inline void PutBarChoices(const ThemeSettings& look, config::SavedTheme* saved) {
  const ThemeDefinition& data = ThemeData(look.theme);
  const auto word = [&](const char* name, const char* text) {
    config::TokenValue token;
    token.name = name;
    token.kind = config::TokenKind::kWord;
    token.word = text;
    Put(data, token, saved);
  };
  if (look.bar_border) {
    if (*look.bar_border != kBarBorderAccent) {
      Put(data, Colour("bar_outline", *look.bar_border), saved);
    } else {
      const auto accent_in = [&look](ThemeScheme scheme) {
        ThemeSettings in_mode = look;
        in_mode.chosen_scheme = scheme;
        return Colour("bar_outline", ResolveTheme(in_mode, scheme == ThemeScheme::kDark).accent);
      };
      const config::TokenValue dark = accent_in(ThemeScheme::kDark), light = accent_in(ThemeScheme::kLight);
      if (dark == light) {
        Put(data, dark, saved);
      } else {
        const auto named = [](const config::TokenValue& other) { return other.name == "bar_outline"; };
        for (auto* list : {&saved->tokens, &saved->dark_tokens, &saved->light_tokens}) std::erase_if(*list, named);
        saved->dark_tokens.push_back(dark);
        saved->light_tokens.push_back(light);
      }
    }
    // A Space's border shows also where its theme draws none (ResolveBarLook).
    const auto is_width = [](const config::TokenValue& token) { return token.name == "bar_outline_width"; };
    const auto widen = [&is_width](const std::vector<config::TokenValue>& written, std::vector<config::TokenValue>* list) {
      const auto width = std::ranges::find_if(written, is_width);
      if (width == written.end() || width->number != 0) return;
      std::erase_if(*list, is_width);
      list->push_back(*width);
      list->back().number = ThemeTokens().bar_outline_width;
    };
    widen(data.tokens, &saved->tokens);
    widen(data.dark_tokens, &saved->dark_tokens);
    widen(data.light_tokens, &saved->light_tokens);
  }
  if (look.bar_line) {
    // "Your colours" with none that can be read is drawn as the accent (ResolveBarLook). As "colors" it would take the list of the theme below.
    const bool no_colours = *look.bar_line == BarLine::kColors && look.bar_line_colors.count == 0;
    word("bar_line", BarLineId(no_colours ? BarLine::kAccent : *look.bar_line));
    if (*look.bar_line == BarLine::kColors && !no_colours) {
      config::TokenValue colours;
      colours.name = "bar_line_colors";
      colours.kind = config::TokenKind::kColors;
      for (size_t i = 0; i < look.bar_line_colors.count; ++i) colours.colors.push_back(look.bar_line_colors.color[i]);
      Put(data, colours, saved);
    }
  }
  if (look.bar_line_edge) word("bar_line_edge", BarLineEdgeId(*look.bar_line_edge));
}

// A shade with the colours its rules read.
inline config::ThemeShade Shade(std::string id, std::string name, Theme rules, const ThemeColours& colours) {
  config::ThemeShade shade;
  shade.id = std::move(id);
  shade.name = std::move(name);
  shade.primary = colours.primary;
  if (rules == Theme::kAfterglow) {
    shade.secondary = colours.secondary;
    if (colours.tertiary) shade.tertiary = colours.tertiary;
  }
  if (rules == Theme::kAfterglow || rules == Theme::kMeridian) shade.accent = colours.accent;
  return shade;
}

// The shade whose colours the look's are, unchanged (the chosen one first), or none. A saved theme points to it instead of writing a copy of it.
inline const ThemePreset* UnchangedShade(const ThemeSettings& look) {
  const ThemeColours colours = LookColours(look);
  ThemeSettings plain = look;
  plain.custom1.reset();
  plain.custom2.reset();
  plain.custom3.reset();
  auto drawn_by = [&](const ThemePreset& shade) {
    plain.preset = shade.id;
    return LookColours(plain) == colours;
  };
  const auto shades = ThemePresets(look.theme);
  if (shades.empty()) return nullptr;
  const ThemePreset& chosen = ThemePresetInEffect(look.theme, look.preset);
  if (drawn_by(chosen)) return &chosen;
  for (const ThemePreset& shade : shades) {
    if (drawn_by(shade)) return &shade;
  }
  return nullptr;
}

// What the shade written for `look` is called: a shade's name where the look's colours are that shade's, unchanged, else "Custom".
inline std::string ShadeName(const ThemeSettings& look) {
  const ThemePreset* same = UnchangedShade(look);
  return same ? base::UTF16ToUTF8(same->name) : std::string("Custom");
}

}  // namespace themesave

// The theme to write for `look`, called `name`. `statuses` (ConfigService::themes) says what the look's theme is itself based on. A theme that is not on this
// computer cannot be saved from (ThemeMissing).
//
// A palette theme is copied: rules, its colours with the look's as the accent, and its tokens. Any other is based on the look's theme, with one new shade of
// the look's colours as its default. Where basing it on that theme would not draw the same (colours picked over a theme with colour tokens, which would come
// back; Eclipse's Pixel surfaces under another colour; a base chain or a shade list that is full) the new theme stands on its own with what it needs written out.
//
// What the look chose for the command bar's edge is written over it as tokens (PutBarChoices).
inline config::SavedTheme MakeSavedThemeColours(const ThemeSettings& look, const std::vector<config::ThemeStatus>& statuses, std::string_view name) {
  config::SavedTheme saved;
  saved.name = config::CutThemeName(config::TrimThemeName(name));
  const ThemeRef& theme = look.theme;
  const ThemeDefinition& data = ThemeData(theme);
  const Theme rules = theme.rules;
  const bool picked = look.custom1.has_value();
  const ThemeColours colours = LookColours(look);
  saved.scheme = ThemeSchemeId(look.scheme());
  saved.texture = SidebarTextureId(look.texture());
  saved.grain = look.grain();
  saved.glow = look.glow();

  auto copy_tokens = [&] {
    saved.tokens = themesave::Tokens(data.tokens, picked);
    saved.dark_tokens = themesave::Tokens(data.dark_tokens, picked);
    saved.light_tokens = themesave::Tokens(data.light_tokens, picked);
  };
  if (rules == Theme::kPalette && data.palette) {
    saved.rules = ThemeId(rules);
    saved.palette = *data.palette;
    saved.palette->accent = colours.primary ? colours.primary : data.palette->accent;
    copy_tokens();
    return saved;
  }

  // The themes the look's theme is based on, the nearest first.
  std::vector<std::string> chain;
  for (const config::ThemeStatus& status : statuses) {
    if (status.user && status.id == theme.id) chain = status.base;
  }
  const bool too_deep = !theme.built_in() && chain.size() >= config::kMaxThemeBaseDepth;
  const bool too_many = data.presets.size() >= config::kMaxThemeShades;
  const bool tokens_return = picked && themesave::HasColourTokens(data);

  if (rules == Theme::kPrism) {
    if (too_deep || tokens_return) {
      saved.rules = ThemeId(rules);
      copy_tokens();
    } else {
      saved.base = theme.id;
    }
    return saved;
  }

  const ThemePreset& preset = ThemePresetInEffect(theme, look.preset);
  const bool pixel = preset.pixel_surfaces;
  // Pixel as it is: its surfaces come with the shade itself, which only Eclipse's own file can give.
  if (pixel && !picked && !too_deep) {
    saved.base = theme.id;
    saved.default_shade = preset.id;
    return saved;
  }
  // The look's colours are one of the theme's shades as it is: point to that shade rather than writing a second tile of the same colours.
  const ThemePreset* same = pixel ? nullptr : themesave::UnchangedShade(look);
  if (same && same->pixel_surfaces) same = nullptr;
  std::string id = config::ThemeIdFromName(saved.name);
  for (int n = 2; FindPreset(theme, id); ++n) id = config::NumberedThemeId(config::ThemeIdFromName(saved.name), n);
  saved.default_shade = id;
  const std::string shade_name = themesave::ShadeName(look);

  if (!pixel && !too_deep && !too_many && !tokens_return) {
    saved.base = theme.id;
    if (same) {
      saved.default_shade = same->id;
    } else {
      saved.shades = {themesave::Shade(id, shade_name, rules, colours)};
    }
    return saved;
  }

  saved.rules = ThemeId(rules);
  saved.shade_label = base::UTF16ToUTF8(data.shade_label);
  copy_tokens();
  if (pixel) {
    // The Pixel surfaces as tokens (themes.h paints the same for the shade), under this one colour. Where the theme's own [tokens], copied above, already set
    // one, it stays as they have it: theirs wins on screen too, and a key written twice does not parse.
    auto surface = [&](const char* token, PrismColor color) {
      if (std::none_of(saved.tokens.begin(), saved.tokens.end(), [&](const config::TokenValue& own) { return own.name == token; })) {
        saved.tokens.push_back(themesave::Colour(token, color));
      }
    };
    surface("sidebar_top", 0xFF141621u);
    surface("sidebar_bottom", 0xFF141621u);
    surface("frame", 0xFF10121Bu);
    surface("toolbar", 0xFF10121Bu);
    surface("tab_selected", themecolor::Mix(0xFF30223Cu, colours.primary, 0.10));
    surface("tab_hover", 0xFF282535u);
    surface("separator", 0xFF3E3448u);
  } else if (!too_many) {
    // The other shades come along: those of the theme at the far end of the chain as its base, where its rules are these, and the rest written out.
    const std::string root = theme.built_in() ? theme.id : chain.empty() ? std::string() : chain.back();
    if (const auto shipped = ParseTheme(root); shipped && *shipped == rules) saved.base = root;
    for (const ThemePreset& other : data.presets) {
      if (!other.pixel_surfaces) {
        saved.shades.push_back(themesave::Shade(other.id, base::UTF16ToUTF8(other.name), rules,
                                                ThemeColours{other.primary, other.secondary, other.tertiary, other.accent}));
      }
    }
    // The shades written out above hold it already; picked colours there carry no colour tokens back (Tokens), so it draws the same.
    if (same) {
      saved.default_shade = same->id;
      return saved;
    }
  }
  saved.shades.push_back(themesave::Shade(id, shade_name, rules, colours));
  return saved;
}

inline config::SavedTheme MakeSavedTheme(const ThemeSettings& look, const std::vector<config::ThemeStatus>& statuses, std::string_view name) {
  config::SavedTheme saved = MakeSavedThemeColours(look, statuses, name);
  themesave::PutBarChoices(look, &saved);
  return saved;
}

// The look that shows a theme just saved: the theme as its file gives it, in its default shade, with nothing set over it (the file holds what the look showed).
inline ThemeSettings SavedThemeLook(const ThemeRef& saved, const ThemeSettings& from) {
  ThemeSettings look = DefaultThemeSettings(saved);
  look.preset = DefaultThemePreset(saved).id;
  look.prism_mode = from.prism_mode;
  look.space_look = from.space_look;
  return look;
}

}  // namespace crescent
