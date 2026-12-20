// Copyright 2026 Crescent Authors. MIT License.
// The palette rules (see theme_palette.h).
#include "native/core/config/theme_palette.h"

#include <algorithm>
#include <cmath>

namespace crescent::config {

namespace {

constexpr uint32_t kBlack = 0xFF000000u, kWhite = 0xFFFFFFFFu, kNearBlack = 0xFF1D1D1Fu;

uint32_t Mix(uint32_t a, uint32_t b, int percent) { return MixThemeColor(a, b, percent); }

double Luminance(uint32_t color) {
  auto linear = [](uint32_t value) {
    const double s = value / 255.0;
    return s <= 0.03928 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
  };
  return 0.2126 * linear((color >> 16) & 0xFF) + 0.7152 * linear((color >> 8) & 0xFF) + 0.0722 * linear(color & 0xFF);
}

bool Reads(uint32_t text, uint32_t surface, double minimum) { return ThemeContrast(text, surface) >= minimum; }

// `color` moved towards `toward` until it reads against every surface, in steps of 5%.
uint32_t Toward(uint32_t color, uint32_t toward, std::initializer_list<uint32_t> surfaces, double minimum) {
  auto reads = [&] { return std::all_of(surfaces.begin(), surfaces.end(), [&](uint32_t surface) { return Reads(color, surface, minimum); }); };
  for (int step = 0; step < 40 && !reads(); ++step) color = Mix(color, toward, 5);
  if (!reads()) color = toward;
  return color;
}

// The end of the scale that reads best under `text`.
uint32_t Away(uint32_t text) { return ThemeContrast(kBlack, text) >= ThemeContrast(kWhite, text) ? kBlack : kWhite; }

// Those of `others` that stand for a neutral, so they do not survive the palette being turned light or dark. (color0, color7, cursor and the older short names
// stand for one too, but FillPaletteColors always writes those over, so they are never among `others`.)
constexpr std::array<std::string_view, 4> kNeutralOthers = {"color8", "color15", "selection_background", "selection_foreground"};

// PaletteTheme::others: what `filled` has that filling in `theme`'s own names would not give.
std::vector<std::pair<std::string, uint32_t>> OtherNames(const PaletteTheme& theme, const std::map<std::string, uint32_t, std::less<>>& filled) {
  std::map<std::string, uint32_t, std::less<>> derived = PaletteNames(theme);
  FillPaletteColors(&derived);
  std::vector<std::pair<std::string, uint32_t>> others;
  for (const auto& [name, color] : filled) {
    const auto found = derived.find(name);
    if (found == derived.end() || found->second != (color | kBlack)) others.emplace_back(name, color | kBlack);
  }
  return others;
}

std::string ShadeId(std::string_view key) {
  std::string id(key);
  std::replace(id.begin(), id.end(), '_', '-');
  return id;
}

}  // namespace

std::map<std::string, uint32_t, std::less<>> PaletteNames(const PaletteTheme& p) {
  std::map<std::string, uint32_t, std::less<>> names = {{"background", p.background},
                                                        {"dark_background", p.dark_background},
                                                        {"darker_background", p.darker_background},
                                                        {"lighter_background", p.lighter_background},
                                                        {"foreground", p.foreground},
                                                        {"dark_foreground", p.dark_foreground},
                                                        {"light_foreground", p.light_foreground},
                                                        {"bright_foreground", p.bright_foreground},
                                                        {"selection", p.selection},
                                                        {"muted", p.muted},
                                                        {"accent", p.accent}};
  for (const auto& [name, color] : p.hues) names[name] = color;
  for (const auto& [name, color] : p.others) names[name] = color;
  return names;
}

double ThemeContrast(uint32_t a, uint32_t b) {
  const double la = Luminance(a), lb = Luminance(b);
  return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

bool MakePaletteTheme(const ThemePalette& palette, PaletteTheme* out, std::string* error) {
  const auto background = palette.color("background");
  const auto foreground = palette.color("foreground");
  if (!background || !foreground) {
    *error = std::string("its colors.toml has no ") + (background ? "foreground" : "background") + " colour";
    return false;
  }
  auto get = [&](const char* key, uint32_t otherwise) { return palette.color(key).value_or(otherwise) | kBlack; };
  PaletteTheme theme;
  theme.light = palette.light;
  theme.background = *background | kBlack;
  theme.foreground = *foreground | kBlack;
  theme.dark_background = get("dark_background", theme.background);
  theme.darker_background = get("darker_background", theme.dark_background);
  theme.lighter_background = get("lighter_background", theme.background);
  theme.dark_foreground = get("dark_foreground", theme.foreground);
  theme.light_foreground = get("light_foreground", theme.foreground);
  theme.bright_foreground = get("bright_foreground", theme.foreground);
  theme.selection = get("selection", theme.background);
  theme.muted = get("muted", theme.dark_foreground);
  theme.accent = get("accent", theme.foreground);
  for (std::string_view hue : kPaletteHues) {
    if (const auto color = palette.color(hue)) theme.hues.emplace_back(std::string(hue), *color | kBlack);
  }
  theme.others = OtherNames(theme, palette.colors);
  *out = std::move(theme);
  return true;
}

std::vector<ThemeShade> PaletteShades(const PaletteTheme& palette, std::string* default_shade) {
  std::vector<ThemeShade> shades;
  std::vector<uint32_t> seen;
  for (const auto& [key, color] : palette.hues) {
    if (std::find(seen.begin(), seen.end(), color) != seen.end()) continue;
    seen.push_back(color);
    ThemeShade shade;
    shade.id = ShadeId(key);
    shade.name = ThemeNameFromId(shade.id);
    shade.primary = color;
    shades.push_back(std::move(shade));
  }
  std::string chosen;
  for (const ThemeShade& shade : shades) {
    if (*shade.primary == palette.accent) chosen = shade.id;  // equal colours are one tile, so there is one at most
  }
  if (chosen.empty()) {
    // The accent is no hue's colour: it gets a tile of its own, first, so that every hue stays as it is written.
    auto taken = [&](const std::string& id) { return std::any_of(shades.begin(), shades.end(), [&](const ThemeShade& shade) { return shade.id == id; }); };
    chosen = "accent";
    for (int n = 2; taken(chosen); ++n) chosen = "accent-" + std::to_string(n);
    ThemeShade shade;
    shade.id = chosen;
    shade.name = kPaletteShadeLabel;
    shade.primary = palette.accent;
    shades.insert(shades.begin(), std::move(shade));
  }
  if (default_shade) *default_shade = chosen;
  return shades;
}

PaletteTheme PaletteInMode(const PaletteTheme& palette, bool light) {
  if (light == palette.light) return palette;
  PaletteTheme other = palette;
  other.light = light;
  if (light) {
    other.background = Mix(palette.foreground, kWhite, 75);
    other.dark_background = Mix(other.background, kBlack, 5);
    other.darker_background = Mix(other.background, kBlack, 10);
    other.lighter_background = Mix(other.background, kWhite, 60);
    other.foreground = Mix(palette.background, kBlack, 10);
    other.bright_foreground = Mix(palette.background, kBlack, 30);
  } else {
    other.background = Mix(palette.foreground, kBlack, 55);
    other.dark_background = Mix(other.background, kBlack, 25);
    other.darker_background = Mix(other.background, kBlack, 50);
    other.lighter_background = Mix(other.background, kWhite, 7);
    other.foreground = Mix(palette.background, kBlack, 12);
    other.bright_foreground = palette.background;
  }
  other.light_foreground = other.foreground;
  other.dark_foreground = Mix(other.foreground, other.background, 35);
  other.selection = Mix(other.background, other.foreground, light ? 12 : 14);
  other.muted = Mix(other.background, other.foreground, light ? 22 : 24);
  std::erase_if(other.others, [](const auto& entry) { return std::find(kNeutralOthers.begin(), kNeutralOthers.end(), entry.first) != kNeutralOthers.end(); });
  return other;
}

std::vector<TokenValue> PaletteTokens(const PaletteTheme& p, uint32_t accent) {
  const uint32_t ink = p.light ? kBlack : kWhite;
  const uint32_t far = p.light ? kWhite : kBlack;
  accent |= kBlack;

  uint32_t background = p.background;
  uint32_t deep = p.dark_background;
  uint32_t raised = p.lighter_background == p.background ? Mix(p.background, p.foreground, 8) : p.lighter_background;
  // The text first, then, only where even white or black is not enough, the surfaces.
  const uint32_t text = Toward(p.foreground, ink, {background, deep, raised}, kPaletteTextContrast);
  for (uint32_t* surface : {&background, &deep, &raised}) {
    for (int step = 0; step < 40 && !Reads(text, *surface, kPaletteTextContrast); ++step) *surface = Mix(*surface, far, 5);
  }
  // Dim text must read on the sidebar and on a panel.
  const uint32_t written_dim = p.dark_foreground == p.foreground ? Mix(p.background, p.foreground, 62) : p.dark_foreground;
  uint32_t dim = Toward(written_dim, text, {background, deep}, kPaletteDimContrast);
  dim = Toward(dim, text, {raised, background}, kPaletteDimContrast);

  const uint32_t selection = p.selection == p.background ? Mix(p.background, p.foreground, 12) : p.selection;
  const uint32_t middle = Mix(background, deep, 50);
  uint32_t selected = Mix(selection, accent, 20);
  for (int step = 0; step < 40 && !Reads(selected, middle, kPaletteSelectedStandsOut); ++step) selected = Mix(selected, ink, 5);
  uint32_t selected_text = ThemeContrast(p.bright_foreground, selected) >= ThemeContrast(background, selected) ? p.bright_foreground : background;
  if (!Reads(selected_text, selected, kPaletteSelectedContrast)) {
    // The surface moves away from its text, as long as it still stands out; else the text becomes white or black.
    uint32_t moved = selected;
    for (int step = 0; step < 40 && !Reads(selected_text, moved, kPaletteSelectedContrast); ++step) moved = Mix(moved, Away(selected_text), 5);
    if (Reads(selected_text, moved, kPaletteSelectedContrast) && Reads(moved, middle, kPaletteSelectedStandsOut)) {
      selected = moved;
    } else {
      selected_text = ThemeContrast(kBlack, selected) >= ThemeContrast(kWhite, selected) ? kBlack : kWhite;
      for (int step = 0; step < 40 && !Reads(selected_text, selected, kPaletteSelectedContrast); ++step) selected = Mix(selected, Away(selected_text), 5);
    }
  }
  const uint32_t accent_ink = ThemeContrast(kWhite, accent) >= ThemeContrast(kNearBlack, accent) ? kWhite : kNearBlack;

  auto colour = [&](PaletteRole role) -> uint32_t {
    switch (role) {
      case PaletteRole::kBackground: return background;
      case PaletteRole::kDeep: return deep;
      case PaletteRole::kRaised: return raised;
      case PaletteRole::kButton: return Mix(raised, text, 12);
      case PaletteRole::kText: return text;
      case PaletteRole::kDim: return dim;
      case PaletteRole::kIcon: return Mix(background, text, 75);
      case PaletteRole::kLine: return p.muted == p.background ? Mix(p.background, p.foreground, 20) : p.muted;
      case PaletteRole::kHover: return Mix(background, selected, 50);
      case PaletteRole::kSelected: return selected;
      case PaletteRole::kSelectedText: return selected_text;
      case PaletteRole::kAccent: return accent;
      case PaletteRole::kAccentInk: return accent_ink;
    }
    return text;
  };
  std::vector<TokenValue> tokens;
  tokens.reserve(kPaletteMapping.size());
  for (const PaletteMapping& row : kPaletteMapping) {
    TokenValue token;
    token.name = std::string(row.token);
    token.kind = TokenKind::kColor;
    token.color = colour(row.role);
    tokens.push_back(std::move(token));
  }
  return tokens;
}

std::string ThemeNameFromId(std::string_view id) {
  std::string name;
  bool start = true;
  for (char c : id) {
    if (c == '-') {
      start = true;
      continue;
    }
    if (start) {
      if (!name.empty()) name.push_back(' ');
      if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
      start = false;
    }
    name.push_back(c);
  }
  return name.empty() ? std::string(id) : name;
}

}  // namespace crescent::config
