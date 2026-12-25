// Copyright 2026 Crescent Authors. MIT License.
// Test-only: the token oracle of issue #281's first PR. It walks every combination of theme settings that changes what ResolveTheme returns and turns the tokens
// into digests and rows, so that moving the built-in themes from C++ tables to files can be shown to change nothing. theme_oracle_values.h holds what the code
// on main, with its constexpr preset tables, gave (recorded with `theme_files_smoke --record` before the change); theme_files_smoke compares.
//
// It deliberately names the shade ids itself (kOracleVariants) instead of asking the code under test, so a shade that goes missing shows up.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "base/check.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/values.h"
#include "crescent/themes.h"

namespace crescent::oracle {

struct Variant {
  Theme theme;
  const char* preset;  // empty: none chosen (the theme's first)
  AppearanceMode mode;
};

inline constexpr std::array<Variant, 25> kOracleVariants = {{
    {Theme::kPrism, "", AppearanceMode::kSpectrum},
    {Theme::kPrism, "", AppearanceMode::kMono},
    {Theme::kAfterglow, "", AppearanceMode::kSpectrum},
    {Theme::kAfterglow, "sage", AppearanceMode::kSpectrum},
    {Theme::kAfterglow, "dusk", AppearanceMode::kSpectrum},
    {Theme::kAfterglow, "tide", AppearanceMode::kSpectrum},
    {Theme::kAfterglow, "rose", AppearanceMode::kSpectrum},
    {Theme::kAfterglow, "graphite", AppearanceMode::kSpectrum},
    {Theme::kAfterglow, "aurora", AppearanceMode::kSpectrum},
    {Theme::kLumen, "", AppearanceMode::kSpectrum},
    {Theme::kLumen, "blue", AppearanceMode::kSpectrum},
    {Theme::kLumen, "green", AppearanceMode::kSpectrum},
    {Theme::kLumen, "purple", AppearanceMode::kSpectrum},
    {Theme::kLumen, "amber", AppearanceMode::kSpectrum},
    {Theme::kEclipse, "", AppearanceMode::kSpectrum},
    {Theme::kEclipse, "ice", AppearanceMode::kSpectrum},
    {Theme::kEclipse, "amber", AppearanceMode::kSpectrum},
    {Theme::kEclipse, "lime", AppearanceMode::kSpectrum},
    {Theme::kEclipse, "white", AppearanceMode::kSpectrum},
    {Theme::kEclipse, "pixel", AppearanceMode::kSpectrum},
    {Theme::kMeridian, "", AppearanceMode::kSpectrum},
    {Theme::kMeridian, "slate", AppearanceMode::kSpectrum},
    {Theme::kMeridian, "fog", AppearanceMode::kSpectrum},
    {Theme::kMeridian, "moss", AppearanceMode::kSpectrum},
    {Theme::kMeridian, "plum", AppearanceMode::kSpectrum},
}};

// No custom colour, colour 1, colour 2, both.
inline constexpr int kOracleCustoms = 4;
inline constexpr PrismColor kOracleCustom1 = 0xFF7A3FD1u;
inline constexpr PrismColor kOracleCustom2 = 0xFFFFE08Au;
inline constexpr std::array<int, 3> kOracleGrains = {0, 55, 100};
inline constexpr std::array<int, 3> kOracleGlows = {0, 60, 100};
inline constexpr std::array<ThemeScheme, 3> kOracleSchemes = {ThemeScheme::kAuto, ThemeScheme::kLight, ThemeScheme::kDark};
inline constexpr size_t kOracleGroups = kOracleVariants.size() * kOracleCustoms;
// Combinations in each group: grain × glow × scheme × texture × space_look × system dark.
inline constexpr size_t kOracleGroupSize = 3 * 3 * 3 * 5 * 2 * 2;

// Every field of ThemeTokens, in the order it is declared. The structured binding names each field once, so a field added to (or removed from) ThemeTokens
// does not compile until it is listed here, in both lists. A new one then changes every digest: record the oracle again from a build whose themes are unchanged.
// sidebar_middle, added since, is listed only where there is one (no theme that comes with Crescent has a third colour), so the recorded digests still hold. So are the
// command bar's own fields, only where they are not what the bar was always painted with: Prism's white line at 16 % and its spectrum, Eclipse's accent line and bar.
inline std::vector<uint32_t> Fields(const ThemeTokens& tokens) {
  const auto& [
      theme, dark, increase_contrast, sidebar_fill, texture, sidebar_top, sidebar_bottom, sidebar_middle, glow, grain_alpha, frame, toolbar_style, toolbar, omnibox,
      omnibox_hover, text, text_dim, icon, separator, page_bar, page_bar_text, page_bar_dim, page_bar_hover, page_bar_danger, page_bar_line,
      tab_selected, tab_selected_text, tab_hover, tab_text, accent, accent_ink, panel, panel_line, panel_text, panel_dim, panel_selected,
      panel_selected_text, panel_button, panel_chamfer, panel_radius, panel_hairline, bar_outline, bar_outline_width, bar_line, bar_line_colors, bar_line_width,
      bar_line_edge, bar_radius, bar_selection, bar_outline_from, bar_outline_chosen, content_inset, content_radius, seed,
      seed_variant
  ] = tokens;
  auto u = [](auto v) { return static_cast<uint32_t>(v); };
  std::vector<uint32_t> fields = {
      u(theme), u(dark), u(increase_contrast), u(sidebar_fill), u(texture), u(sidebar_top), u(sidebar_bottom), u(glow), u(grain_alpha), u(frame),
      u(toolbar_style), u(toolbar), u(omnibox), u(omnibox_hover), u(text), u(text_dim), u(icon), u(separator), u(page_bar), u(page_bar_text),
      u(page_bar_dim), u(page_bar_hover), u(page_bar_danger), u(page_bar_line), u(tab_selected), u(tab_selected_text), u(tab_hover), u(tab_text),
      u(accent), u(accent_ink), u(panel), u(panel_line), u(panel_text), u(panel_dim), u(panel_selected), u(panel_selected_text), u(panel_button),
      u(panel_chamfer), u(panel_radius), u(panel_hairline), u(content_inset), u(content_radius), u(seed), u(seed_variant)
  };
  if (sidebar_middle) fields.push_back(sidebar_middle);
  const bool prism = theme == Theme::kPrism, eclipse = theme == Theme::kEclipse;
  const bool bar_as_ever = bar_outline == (prism ? 0x29FFFFFFu : panel_line) && bar_outline_width == 100 && bar_line_width == 150 && bar_line_edge == BarLineEdge::kTop &&
                           bar_line == (prism ? BarLine::kSpectrum : eclipse ? BarLine::kAccent : BarLine::kNone) && bar_radius == panel_radius &&
                           bar_line_colors.count == (prism ? 3u : eclipse ? 1u : 0u) && (!eclipse || bar_line_colors.color[0] == accent) &&
                           bar_selection == (eclipse ? BarSelectionStyle::kEdge : BarSelectionStyle::kFill) && bar_outline_from == BarOutlineFrom::kRules &&
                           !bar_outline_chosen;
  if (!bar_as_ever) {
    for (uint32_t field : {u(bar_outline), u(bar_outline_width), u(bar_line), u(bar_line_width), u(bar_line_edge), u(bar_radius), u(bar_selection), u(bar_outline_from),
                           u(bar_outline_chosen.value_or(0))})
      fields.push_back(field);
    for (size_t i = 0; i < bar_line_colors.count; ++i) fields.push_back(bar_line_colors.color[i]);
  }
  return fields;
}

inline ThemeSettings Settings(const Variant& variant, int custom) {
  ThemeSettings s;
  s.theme = variant.theme;
  s.preset = variant.preset;
  s.prism_mode = variant.mode;
  if (custom == 1 || custom == 3) s.custom1 = kOracleCustom1;
  if (custom == 2 || custom == 3) s.custom2 = kOracleCustom2;
  return s;
}

// FNV-1a over every field of every combination of one (variant, custom) group.
inline uint64_t GroupDigest(const Variant& variant, int custom, size_t* count) {
  uint64_t hash = 0xcbf29ce484222325ull;
  ThemeSettings s = Settings(variant, custom);
  for (int grain : kOracleGrains) {
    for (int glow : kOracleGlows) {
      for (ThemeScheme scheme : kOracleSchemes) {
        for (SidebarTexture texture : kAllSidebarTextures) {
          for (bool space_look : {false, true}) {
            for (bool system_dark : {false, true}) {
              s.chosen_grain = grain;
              s.chosen_glow = glow;
              s.chosen_scheme = scheme;
              s.chosen_texture = texture;
              s.space_look = space_look;
              for (uint32_t field : Fields(ResolveTheme(s, system_dark))) {
                for (int byte = 0; byte < 4; ++byte) {
                  hash ^= (field >> (8 * byte)) & 0xFF;
                  hash *= 0x100000001b3ull;
                }
              }
              ++*count;
            }
          }
        }
      }
    }
  }
  return hash;
}

// Prism with the Facets texture, over every grain, glow, scheme, space_look and system choice: recorded before Prism's own surface became the colour wash.
inline uint64_t PrismFacetsDigest(AppearanceMode mode) {
  uint64_t hash = 0xcbf29ce484222325ull;
  ThemeSettings s;
  s.prism_mode = mode;
  s.chosen_texture = SidebarTexture::kFacets;
  for (int grain : kOracleGrains) {
    for (int glow : kOracleGlows) {
      for (ThemeScheme scheme : kOracleSchemes) {
        for (bool space_look : {false, true}) {
          for (bool system_dark : {false, true}) {
            s.chosen_grain = grain;
            s.chosen_glow = glow;
            s.chosen_scheme = scheme;
            s.space_look = space_look;
            for (uint32_t field : Fields(ResolveTheme(s, system_dark))) {
              for (int byte = 0; byte < 4; ++byte) {
                hash ^= (field >> (8 * byte)) & 0xFF;
                hash *= 0x100000001b3ull;
              }
            }
          }
        }
      }
    }
  }
  return hash;
}

// One readable row for a variant at its defaults, so a changed digest can be traced to a field.
inline std::vector<uint32_t> PlainRow(const Variant& variant, bool system_dark) { return Fields(ResolveTheme(Settings(variant, 0), system_dark)); }

// ---- Stored data ----
// What a Profile's theme options or a Space's look holds, read back and written out again. kStoredDicts is tried under every theme.
inline constexpr auto kStoredDicts = std::to_array<const char*>({
    R"({})",
    // No shade, an unknown one, and every shade id of every theme (so each theme sees its own and the others').
    R"({"preset":""})", R"({"preset":"nope"})", R"({"preset":3})", R"({"preset":"Sage"})",
    R"({"preset":"sage"})", R"({"preset":"dusk"})", R"({"preset":"tide"})", R"({"preset":"rose"})", R"({"preset":"graphite"})", R"({"preset":"aurora"})",
    R"({"preset":"blue"})", R"({"preset":"green"})", R"({"preset":"purple"})", R"({"preset":"amber"})",
    R"({"preset":"ice"})", R"({"preset":"lime"})", R"({"preset":"white"})", R"({"preset":"pixel"})",
    R"({"preset":"slate"})", R"({"preset":"fog"})", R"({"preset":"moss"})", R"({"preset":"plum"})",
    // Custom colours, good and bad.
    R"({"custom1":"#7a3fd1"})", R"({"custom2":"#ffe08a"})", R"({"custom1":"#7A3FD1","custom2":"#FFE08A","preset":"dusk"})", R"({"custom1":"#12345"})",
    R"({"custom1":"red","custom2":"#11223344"})", R"({"custom1":7})",
    // Every texture, and ones there are not.
    R"({"texture":"theme"})", R"({"texture":"smooth"})", R"({"texture":"facets"})", R"({"texture":"dots"})", R"({"texture":"ripples"})", R"({"texture":"waves"})",
    R"({"texture":""})", R"({"texture":2})",
    // Grain and glow, in and out of range.
    R"({"grain":0,"glow":0})", R"({"grain":55,"glow":60})", R"({"grain":100,"glow":100})", R"({"grain":-5,"glow":-1})", R"({"grain":101,"glow":1000})",
    R"({"grain":2147483647,"glow":-2147483648})", R"({"grain":"55","glow":"60"})", R"({"grain":5.5,"glow":true})",
    // Schemes, good and bad.
    R"({"scheme":"auto"})", R"({"scheme":"light"})", R"({"scheme":"dark"})", R"({"scheme":"dusk"})", R"({"scheme":""})", R"({"scheme":1})",
    // Keys nobody wrote, and several things at once.
    R"({"unknown":"kept?","grain":10})", R"({"preset":"aurora","grain":70,"glow":20,"scheme":"dark","texture":"dots"})",
    R"({"preset":"pixel","custom1":"#010203","texture":"smooth","scheme":"light"})", R"({"preset":"moss","custom2":"#abcdef","texture":"ripples"})",
    R"({"preset":null,"custom1":null,"grain":null,"scheme":null,"texture":null})", R"({"theme":"lumen","preset":"blue"})",
});
// Space records whose look names no theme there is, or none at all.
inline constexpr auto kStoredSpaces = std::to_array<const char*>({
    R"({})", R"({"look":{}})", R"({"look":{"theme":"nope"}})", R"({"look":{"theme":3}})", R"({"look":"afterglow"})", R"({"look":{"preset":"sage"}})",
});
// One line for each theme and stored dict, then one for each space record.
inline constexpr size_t kStoredRows = 5 * kStoredDicts.size() + kStoredSpaces.size();

inline std::string Json(const base::DictValue& dict) {
  std::string out;
  base::JSONWriter::Write(dict, &out);
  return out;
}
inline base::DictValue Dict(const char* json) {
  std::optional<base::DictValue> dict = base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  CHECK(dict) << json;
  return std::move(*dict);
}
// The recorded rows are from when a look held its grain, glow, light or dark and texture whether or not they were the theme's own: it is written out that way,
// so that they say what is drawn. What is stored now is settings_actions_smoke's to check.
inline ThemeSettings InFull(ThemeSettings s) {
  s.chosen_grain = s.grain();
  s.chosen_glow = s.glow();
  s.chosen_scheme = s.scheme();
  if (s.texture() != SidebarTexture::kTheme || ThemeData(s.theme).texture != SidebarTexture::kTheme) {
    s.chosen_texture = s.texture();
  } else {
    s.chosen_texture.reset();
  }
  return s;
}
// The look a Space record gives, written out again; "none" when it gives none.
inline std::string SpaceRoundTrip(const base::DictValue& space) {
  const auto look = SpaceLookSettings(space, AppearanceMode::kMono);
  if (!look) return "none";
  return std::string(look->space_look ? "" : "NOT A SPACE LOOK ") + (look->prism_mode == AppearanceMode::kMono ? "" : "WRONG MODE ") + Json(SpaceLookDict(InFull(*look)));
}
// "<theme> <stored> => <profile options written back> | <the same as a Space's look>", and after them the space records.
inline std::vector<std::string> StoredRows() {
  std::vector<std::string> rows;
  for (Theme theme : kAllThemes) {
    for (const char* stored : kStoredDicts) {
      const base::DictValue dict = Dict(stored);
      base::DictValue look = dict.Clone();
      look.Set("theme", ThemeId(theme));
      base::DictValue space;
      space.Set("look", std::move(look));
      rows.push_back(std::string(ThemeId(theme)) + " " + stored + " => " + Json(ThemeSettingsToDict(InFull(ThemeSettingsFromDict(theme, &dict)))) + " | " + SpaceRoundTrip(space));
    }
  }
  for (const char* space : kStoredSpaces) rows.push_back(std::string("space ") + space + " => " + SpaceRoundTrip(Dict(space)));
  return rows;
}

}  // namespace crescent::oracle
