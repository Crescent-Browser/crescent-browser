// Copyright 2026 Crescent Authors. MIT License.
// Writing a theme's files (see theme_save.h).
#include "native/core/config/theme_save.h"

#include <cstdio>

#include "native/core/config/toml.h"

namespace crescent::config {

namespace {

std::string Text(std::string_view value) {
  std::string out;
  if (!Serialize(Value::MakeString(std::string(value)), &out)) return "\"\"";
  return out;
}

std::string Colour(uint32_t color) {
  char buffer[12];
  const unsigned rgb = color & 0xFFFFFFu, alpha = color >> 24;
  if (alpha == 0xFF) std::snprintf(buffer, sizeof(buffer), "\"#%06x\"", rgb);
  else std::snprintf(buffer, sizeof(buffer), "\"#%06x%02x\"", rgb, alpha);
  return buffer;
}

void Line(std::string* out, std::string_view key, const std::string& value) { *out += std::string(key) + " = " + value + "\n"; }

std::string Colours(const std::vector<uint32_t>& colors) {
  std::string out = "[";
  for (const uint32_t color : colors) out += (out.size() > 1 ? ", " : "") + Colour(color);
  return out + "]";
}

void Tokens(std::string* out, const char* table, const std::vector<TokenValue>& tokens) {
  if (tokens.empty()) return;
  *out += "\n[" + std::string(table) + "]\n";
  for (const TokenValue& token : tokens) {
    switch (token.kind) {
      case TokenKind::kColor: Line(out, token.name, Colour(token.color)); break;
      case TokenKind::kNumber: Line(out, token.name, std::to_string(token.number)); break;
      case TokenKind::kBool: Line(out, token.name, token.flag ? "true" : "false"); break;
      case TokenKind::kWord: Line(out, token.name, Text(token.word)); break;
      case TokenKind::kDecimal: Line(out, token.name, DecimalTokenText(token.number)); break;
      case TokenKind::kColors: Line(out, token.name, Colours(token.colors)); break;
    }
  }
}

// Names Windows keeps for devices: Windows 10 makes no folder called so. Every system leaves them out, as themes sync.
bool IsDeviceName(std::string_view id) {
  if (id == "con" || id == "prn" || id == "aux" || id == "nul") return true;
  return id.size() == 4 && (id.starts_with("com") || id.starts_with("lpt")) && id.back() >= '0' && id.back() <= '9';
}

}  // namespace

std::string ThemeIdFromName(std::string_view name) {
  std::string id;
  bool gap = false;
  for (char c : name) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
      if (gap && !id.empty()) id.push_back('-');
      gap = false;
      id.push_back(c);
    } else {
      gap = true;
    }
  }
  if (id.size() > kMaxThemeIdBytes) id.resize(kMaxThemeIdBytes);
  while (!id.empty() && id.back() == '-') id.pop_back();
  if (IsDeviceName(id)) id += "-theme";
  return id.empty() ? std::string("theme") : id;
}

std::string NumberedThemeId(std::string_view id, int n) {
  if (n <= 1) return std::string(id);
  const std::string suffix = "-" + std::to_string(n);
  std::string stem(id.substr(0, kMaxThemeIdBytes - suffix.size()));
  while (!stem.empty() && stem.back() == '-') stem.pop_back();
  return stem + suffix;
}

std::string TrimThemeName(std::string_view name) {
  const size_t from = name.find_first_not_of(' ');
  if (from == std::string_view::npos) return std::string();
  return std::string(name.substr(from, name.find_last_not_of(' ') - from + 1));
}

std::string CutThemeName(std::string name, size_t bytes) {
  if (name.size() > bytes) {
    size_t end = bytes;
    while (end > 0 && (static_cast<unsigned char>(name[end]) & 0xC0) == 0x80) --end;
    name.resize(end);
  }
  return TrimThemeName(name);
}

std::string ThemeNameProblem(std::string_view name) {
  const std::string trimmed = TrimThemeName(name);
  if (trimmed.empty()) return "Type a name for the theme.";
  if (trimmed.size() > kMaxThemeNameBytes) return "That name is too long.";
  // The reader is the judge of what a name may hold.
  if (ReadThemeFile("name = " + Text(trimmed) + "\n").name != trimmed) return "That name has a character that can't be used.";
  return std::string();
}

std::string BuildSavedThemeFile(const SavedTheme& theme) {
  std::string out =
      "# Your own theme for Crescent Browser, saved from Crescent. Edit it freely: Crescent reads it when it starts, and updates keep your "
      "changes.\n# To remove it, delete this folder.\n\n";
  Line(&out, "name", Text(theme.name));
  if (!theme.base.empty()) Line(&out, "base", Text(theme.base));
  if (!theme.rules.empty()) Line(&out, "rules", Text(theme.rules));
  if (!theme.shade_label.empty()) Line(&out, "shade_label", Text(theme.shade_label));
  if (!theme.default_shade.empty()) Line(&out, "default_shade", Text(theme.default_shade));
  if (!theme.scheme.empty()) Line(&out, "scheme", Text(theme.scheme));
  if (!theme.texture.empty()) Line(&out, "texture", Text(theme.texture));
  if (theme.grain) Line(&out, "grain", std::to_string(*theme.grain));
  if (theme.glow) Line(&out, "glow", std::to_string(*theme.glow));
  for (const ThemeShade& shade : theme.shades) {
    out += "\n[shades." + FormatKey(shade.id) + "]\n";
    Line(&out, "name", Text(shade.name));
    if (shade.primary) Line(&out, "primary", Colour(*shade.primary));
    if (shade.secondary) Line(&out, "secondary", Colour(*shade.secondary));
    if (shade.tertiary) Line(&out, "tertiary", Colour(*shade.tertiary));
    if (shade.accent) Line(&out, "accent", Colour(*shade.accent));
  }
  Tokens(&out, "tokens", theme.tokens);
  Tokens(&out, "tokens.dark", theme.dark_tokens);
  Tokens(&out, "tokens.light", theme.light_tokens);
  return out;
}

std::string BuildSavedPaletteFile(const PaletteTheme& palette) {
  std::string out = "# The colours of this theme, as an Omarchy colors.toml.\n\n";
  Line(&out, "mode", palette.light ? "\"light\"" : "\"dark\"");
  Line(&out, "accent", Colour(palette.accent));
  Line(&out, "selection", Colour(palette.selection));
  Line(&out, "muted", Colour(palette.muted));
  Line(&out, "background", Colour(palette.background));
  Line(&out, "dark_background", Colour(palette.dark_background));
  Line(&out, "darker_background", Colour(palette.darker_background));
  Line(&out, "lighter_background", Colour(palette.lighter_background));
  Line(&out, "foreground", Colour(palette.foreground));
  Line(&out, "dark_foreground", Colour(palette.dark_foreground));
  Line(&out, "light_foreground", Colour(palette.light_foreground));
  Line(&out, "bright_foreground", Colour(palette.bright_foreground));
  for (const auto& [name, color] : palette.hues) Line(&out, name, Colour(color));
  for (const auto& [name, color] : palette.others) Line(&out, name, Colour(color));
  return out;
}

}  // namespace crescent::config
