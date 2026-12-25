// Copyright 2026 Crescent Authors. MIT License.
// Reading and checking theme folders (see theme_files.h).
#include "native/core/config/theme_files.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <utility>

#include "native/core/config/loader.h"
#include "native/core/config/theme_palette.h"
#include "native/core/config/toml.h"

namespace crescent::config {

namespace {

constexpr std::string_view kSchemeWords = "auto light dark";
constexpr std::string_view kTextureWords = "theme smooth facets dots ripples";

// The code point at text[pos] (the parser has checked the UTF-8) and its length in bytes.
uint32_t CodePoint(std::string_view text, size_t pos, size_t* length) {
  const unsigned char first = static_cast<unsigned char>(text[pos]);
  const size_t n = first < 0x80 ? 1 : (first >> 5) == 0x6 ? 2 : (first >> 4) == 0xE ? 3 : (first >> 3) == 0x1E ? 4 : 1;
  if (n == 1 || pos + n > text.size()) {
    *length = 1;
    return first;
  }
  uint32_t value = first & (0xFFu >> (n + 1));
  for (size_t i = 1; i < n; ++i) value = (value << 6) | (static_cast<unsigned char>(text[pos + i]) & 0x3F);
  *length = n;
  return value;
}

// C0, DEL, C1, the line and paragraph separators, the bidirectional marks and controls, and characters that show nothing: the soft hyphen, zero-width spaces
// and joiners, the word joiner and invisible operators, the byte order mark and the tag characters.
bool IsUnsafe(uint32_t cp) {
  return cp < 0x20 || (cp >= 0x7F && cp <= 0x9F) || cp == 0x00AD || cp == 0x061C || (cp >= 0x200B && cp <= 0x200F) || cp == 0x2028 || cp == 0x2029 ||
         (cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2060 && cp <= 0x2064) || (cp >= 0x2066 && cp <= 0x2069) || cp == 0xFEFF ||
         (cp >= 0xE0000 && cp <= 0xE007F);
}

bool IsOneOf(std::string_view word, std::string_view words) {
  if (word.empty() || word.find(' ') != std::string_view::npos) return false;
  for (size_t start = 0; start < words.size();) {
    size_t end = words.find(' ', start);
    if (end == std::string_view::npos) end = words.size();
    if (words.substr(start, end - start) == word) return true;
    start = end + 1;
  }
  return false;
}

template <typename File>
void Warn(File* file, std::string line) {
  if (file->warnings.size() < kMaxThemeWarnings) {
    file->warnings.push_back(std::move(line));
  } else {
    ++file->more_warnings;
  }
}

// A name or a summary at `table[key]`; empty (with a warning where something is written) when there is none to use. `where` starts the warning.
std::string ReadText(const Value& table, std::string_view key, size_t max_bytes, const std::string& where, ThemeFile* file) {
  const Value* value = table.Find(key);
  if (!value) return std::string();
  const std::string label = where + std::string(key);
  if (!value->IsString()) {
    Warn(file, label + " must be text");
    return std::string();
  }
  const std::string& text = value->string_value();
  if (text.find_first_not_of(' ') == std::string::npos) {
    Warn(file, label + " is empty");
    return std::string();
  }
  if (text.size() > max_bytes) {
    Warn(file, label + " is longer than " + std::to_string(max_bytes) + " bytes");
    return std::string();
  }
  for (size_t pos = 0; pos < text.size();) {
    size_t length = 1;
    if (IsUnsafe(CodePoint(text, pos, &length))) {
      Warn(file, label + " has a control, text-direction or invisible character");
      return std::string();
    }
    pos += length;
  }
  return text;
}

std::string ReadWord(const Value& table, std::string_view key, std::string_view words, const char* choices, ThemeFile* file, std::string* error = nullptr) {
  const Value* value = table.Find(key);
  if (!value) return std::string();
  if (value->IsString() && IsOneOf(value->string_value(), words)) return value->string_value();
  std::string line = std::string(key) + (value->IsString() ? " can't be " + QuoteThemeText(value->string_value()) : std::string(" must be a word")) + "; use " + choices;
  if (error) *error = line;
  Warn(file, std::move(line));
  return std::string();
}

// The colour `rules` cannot do without that `shade` lacks; null when it has them.
const char* MissingColour(const ThemeShade& shade, std::string_view rules) {
  if (!shade.primary) return "primary";
  if (rules == "afterglow" && !shade.secondary) return "secondary";
  if ((rules == "afterglow" || rules == "meridian") && !shade.accent) return "accent";
  return nullptr;
}

// A whole number held to [minimum, maximum], with a warning when it was outside.
std::optional<int> ReadNumber(const Value& value, const std::string& label, int minimum, int maximum, ThemeFile* file) {
  if (!value.IsInteger()) {
    Warn(file, label + " must be a whole number from " + std::to_string(minimum) + " to " + std::to_string(maximum));
    return std::nullopt;
  }
  const int64_t number = value.integer_value();
  const int held = static_cast<int>(std::clamp<int64_t>(number, minimum, maximum));
  if (held != number) Warn(file, label + " is outside " + std::to_string(minimum) + " to " + std::to_string(maximum) + "; using " + std::to_string(held));
  return held;
}

// A number with or without a fraction, in whole hundredths, held to [minimum, maximum] (hundredths too) with a warning when it was outside.
std::optional<int> ReadDecimal(const Value& value, const std::string& label, int minimum, int maximum, ThemeFile* file) {
  const std::string range = DecimalTokenText(minimum) + " to " + DecimalTokenText(maximum);
  const double number = value.IsInteger() ? static_cast<double>(value.integer_value()) : value.IsFloat() ? value.float_value() : std::nan("");
  if (std::isnan(number)) {
    Warn(file, label + " must be a number from " + range);
    return std::nullopt;
  }
  const double exact = number * 100;
  if (exact < minimum || exact > maximum) {
    const int held = exact < minimum ? minimum : maximum;
    Warn(file, label + " is outside " + range + "; using " + DecimalTokenText(held));
    return held;
  }
  return static_cast<int>(std::lround(exact));
}

std::optional<uint32_t> ReadColorValue(const Value& value, const std::string& label, ThemeFile* file) {
  if (value.IsString()) {
    if (const auto color = ParseThemeColor(value.string_value())) return color;
  }
  Warn(file, label + " must be a colour written \"#rrggbb\" or \"#rrggbbaa\"");
  return std::nullopt;
}

// A shade's colour is a surface or a fill: it has to be opaque. ([tokens] colours may be see-through.)
std::optional<uint32_t> ReadShadeColor(const Value& value, const std::string& label, ThemeFile* file) {
  if (value.IsString()) {
    if (const auto color = ParseThemeColor(value.string_value()); color && (*color >> 24) == 0xFF) return color;
  }
  Warn(file, label + " must be an opaque colour written \"#rrggbb\"");
  return std::nullopt;
}

void ReadShade(const std::string& id, const Value& table, std::string_view rules, ThemeFile* file) {
  if (!IsThemeId(id)) {
    Warn(file, "shade " + QuoteThemeText(id) + " is left out: an id is up to 32 of a-z, 0-9 and -, starting with a letter or digit");
    return;
  }
  const std::string where = "shades." + id + ".";
  if (!table.IsTable()) {
    Warn(file, "shades." + id + " must be a table");
    return;
  }
  ThemeShade shade;
  shade.id = id;
  bool unusable = false;
  for (size_t i = 0; i < table.size(); ++i) {
    const std::string& key = table.key(i);
    std::optional<uint32_t>* color = key == "primary"     ? &shade.primary
                                     : key == "secondary" ? &shade.secondary
                                     : key == "tertiary"  ? &shade.tertiary
                                     : key == "accent"    ? &shade.accent
                                                          : nullptr;
    if (color) {
      *color = ReadShadeColor(table.item(i), where + key, file);
      unusable = unusable || !*color;
    } else if (key != "name") {
      Warn(file, "unknown key " + QuoteThemeText(key) + " in shades." + id + "; use name, primary, secondary, tertiary and accent");
    }
  }
  shade.name = ReadText(table, "name", kMaxThemeNameBytes, where, file);
  if (shade.name.empty()) shade.name = id;
  if (unusable) {
    Warn(file, "shades." + id + " is left out");
    return;
  }
  // What the rule set cannot do without.
  if (const char* missing = MissingColour(shade, rules)) {
    Warn(file, "shades." + id + " is left out: it has no " + missing + " colour");
    return;
  }
  file->shades.push_back(std::move(shade));
}

void ReadShades(const Value& root, std::string_view rules, ThemeFile* file) {
  const Value* shades = root.Find("shades");
  if (!shades) return;
  if (!shades->IsTable()) {
    Warn(file, "shades must be tables, one [shades.<id>] each");
    return;
  }
  if (rules == "prism") {
    if (shades->size() > 0) Warn(file, "shades are ignored: Prism has a colour mode instead");
    return;
  }
  if (rules == kPaletteRules) {
    if (shades->size() > 0) Warn(file, "shades are ignored: a palette theme's shades are the colours of its colors.toml");
    return;
  }
  for (size_t i = 0; i < shades->size(); ++i) {
    if (i == kMaxThemeShades) {
      Warn(file, "only the first " + std::to_string(kMaxThemeShades) + " shades are read");
      break;
    }
    ReadShade(shades->key(i), shades->item(i), rules, file);
  }
}

void ReadToken(const std::string& name, const Value& value, const std::string& where, std::vector<TokenValue>* out, ThemeFile* file) {
  const TokenSpec* spec = FindThemeToken(name);
  if (!spec) {
    Warn(file, where + ": there is no token " + QuoteThemeText(name));
    return;
  }
  const std::string label = where + "." + name;
  if (spec->space_owned) {
    Warn(file, label + " is left out: a Space's own controls set it; use the texture, grain and glow keys");
    return;
  }
  TokenValue token;
  token.name = name;
  token.kind = spec->kind;
  switch (spec->kind) {
    case TokenKind::kColor: {
      const auto color = ReadColorValue(value, label, file);
      if (!color) return;
      token.color = *color;
      break;
    }
    case TokenKind::kNumber: {
      const auto number = ReadNumber(value, label, spec->minimum, spec->maximum, file);
      if (!number) return;
      token.number = *number;
      break;
    }
    case TokenKind::kDecimal: {
      const auto number = ReadDecimal(value, label, spec->minimum, spec->maximum, file);
      if (!number) return;
      token.number = *number;
      break;
    }
    case TokenKind::kColors: {
      bool good = value.IsArray() && value.size() >= 1 && value.size() <= kMaxTokenColors;
      for (size_t i = 0; good && i < value.size(); ++i) {
        const auto color = value.item(i).IsString() ? ParseThemeColor(value.item(i).string_value()) : std::nullopt;
        good = color.has_value();
        if (color) token.colors.push_back(*color);
      }
      if (!good) {
        Warn(file, label + " must be a list of 1 to " + std::to_string(kMaxTokenColors) + " colours written \"#rrggbb\" or \"#rrggbbaa\"");
        return;
      }
      break;
    }
    case TokenKind::kBool:
      if (!value.IsBool()) {
        Warn(file, label + " must be true or false");
        return;
      }
      token.flag = value.bool_value();
      break;
    case TokenKind::kWord:
      if (!value.IsString() || !IsOneOf(value.string_value(), spec->words)) {
        Warn(file, label + " must be one of: " + std::string(spec->words));
        return;
      }
      token.word = value.string_value();
      break;
  }
  out->push_back(std::move(token));
}

void ReadTokens(const Value& root, ThemeFile* file) {
  const Value* tokens = root.Find("tokens");
  if (!tokens) return;
  if (!tokens->IsTable()) {
    Warn(file, "tokens must be a table");
    return;
  }
  for (size_t i = 0; i < tokens->size(); ++i) {
    const std::string& key = tokens->key(i);
    const Value& value = tokens->item(i);
    if (key == "dark" || key == "light") {
      if (!value.IsTable()) {
        Warn(file, "tokens." + key + " must be a table");
        continue;
      }
      auto* out = key == "dark" ? &file->dark_tokens : &file->light_tokens;
      for (size_t j = 0; j < value.size(); ++j) ReadToken(value.key(j), value.item(j), "tokens." + key, out, file);
      continue;
    }
    ReadToken(key, value, "tokens", &file->tokens, file);
  }
}

std::string ParseProblem(const Error& error) { return "line " + std::to_string(error.line) + ": " + error.message; }

// The TOML of a crescent.toml, or why it is not read. What the keys mean depends on the rules of the theme's base, so this is the part worth keeping.
struct ThemeToml {
  std::string error;
  Value root;
};

ThemeToml ParseThemeToml(std::string_view text) {
  ThemeToml toml;
  if (text.size() > kMaxThemeFileBytes) {
    toml.error = "larger than 64 KiB";
    return toml;
  }
  ParseOptions options;
  options.max_bytes = kMaxThemeFileBytes;
  ParseResult parsed = Parse(text, options);
  if (!parsed.ok) {
    toml.error = ParseProblem(parsed.error);
  } else {
    toml.root = std::move(parsed.value);
  }
  return toml;
}

ThemeFile ReadThemeKeys(const ThemeToml& toml, std::string_view inherited_rules);

}  // namespace

std::string QuoteThemeText(std::string_view text) {
  constexpr size_t kLimit = 40;
  std::string out = "\"";
  for (size_t pos = 0; pos < text.size();) {
    if (out.size() > kLimit) {
      out += "…";
      break;
    }
    size_t length = 1;
    const uint32_t cp = CodePoint(text, pos, &length);
    if (IsUnsafe(cp)) {
      out.push_back(' ');
    } else {
      out.append(text.substr(pos, length));
    }
    pos += length;
  }
  out.push_back('"');
  return out;
}

bool IsShippedThemeId(std::string_view id) { return IsOneOf(id, "prism afterglow lumen eclipse meridian"); }

bool IsReservedThemeId(std::string_view id) { return IsShippedThemeId(id) || id == kOmarchyThemeId; }

bool IsThemeId(std::string_view id) {
  if (id.empty() || id.size() > kMaxThemeIdBytes || id.front() == '-') return false;
  return std::all_of(id.begin(), id.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
}

std::optional<uint32_t> ParseThemeColor(std::string_view text) {
  if ((text.size() != 7 && text.size() != 9) || text.front() != '#') return std::nullopt;
  uint32_t value = 0;
  for (char c : text.substr(1)) {
    uint32_t digit = 0;
    if (c >= '0' && c <= '9') digit = static_cast<uint32_t>(c - '0');
    else if (c >= 'a' && c <= 'f') digit = static_cast<uint32_t>(c - 'a' + 10);
    else if (c >= 'A' && c <= 'F') digit = static_cast<uint32_t>(c - 'A' + 10);
    else return std::nullopt;
    value = (value << 4) | digit;
  }
  // #rrggbbaa is stored as 0xAARRGGBB.
  return text.size() == 7 ? 0xFF000000u | value : (value >> 8) | ((value & 0xFFu) << 24);
}

const std::vector<TokenSpec>& ThemeTokenSpecs() {
  constexpr TokenKind kColor = TokenKind::kColor, kNumber = TokenKind::kNumber, kBool = TokenKind::kBool, kWord = TokenKind::kWord,
                      kDecimal = TokenKind::kDecimal, kColors = TokenKind::kColors;
  static const auto* const specs = new std::vector<TokenSpec>{
      // The first two, glow and grain_alpha carry a Space's texture, glow and grain.
      {"sidebar_fill", kWord, 0, 0, "facets gradient", true},
      {"texture", kWord, 0, 0, kTextureWords, true},
      {"sidebar_top", kColor},
      {"sidebar_bottom", kColor},
      {"sidebar_middle", kColor},
      {"glow", kColor, 0, 0, {}, true},
      {"grain_alpha", kNumber, 0, 255, {}, true},
      {"frame", kColor},
      {"toolbar_style", kWord, 0, 0, "standard title hidden"},
      {"toolbar", kColor},
      {"omnibox", kColor},
      {"omnibox_hover", kColor},
      {"text", kColor},
      {"text_dim", kColor},
      {"icon", kColor},
      {"separator", kColor},
      {"page_bar", kColor},
      {"page_bar_text", kColor},
      {"page_bar_dim", kColor},
      {"page_bar_hover", kColor},
      {"page_bar_danger", kColor},
      {"page_bar_line", kColor},
      {"tab_selected", kColor},
      {"tab_selected_text", kColor},
      {"tab_hover", kColor},
      {"tab_text", kColor},
      {"accent", kColor},
      {"accent_ink", kColor},
      {"panel", kColor},
      {"panel_line", kColor},
      {"panel_text", kColor},
      {"panel_dim", kColor},
      {"panel_selected", kColor},
      {"panel_selected_text", kColor},
      {"panel_button", kColor},
      {"panel_chamfer", kBool},
      {"panel_radius", kNumber, 0, 32},
      {"panel_hairline", kBool},
      {"bar_outline", kColor},
      {"bar_outline_width", kDecimal, 0, 300},
      {"bar_line", kWord, 0, 0, "spectrum accent colors none"},
      {"bar_line_colors", kColors},
      {"bar_line_width", kDecimal, 50, 400},
      {"bar_line_edge", kWord, 0, 0, "top all"},
      {"bar_radius", kNumber, 0, 32},
      {"bar_selection", kWord, 0, 0, "fill edge"},
      {"content_inset", kNumber, 0, 32},
      {"content_radius", kNumber, 0, 32},
      {"seed", kColor},
      {"seed_variant", kWord, 0, 0, "tonal_spot neutral"},
  };
  return *specs;
}

std::string DecimalTokenText(int hundredths) {
  const int whole = hundredths / 100, rest = hundredths % 100;
  std::string out = std::to_string(whole);
  if (rest == 0) return out;
  out += "." + std::to_string(rest / 10);
  if (rest % 10 != 0) out += std::to_string(rest % 10);
  return out;
}

const TokenSpec* FindThemeToken(std::string_view name) {
  for (const TokenSpec& spec : ThemeTokenSpecs()) {
    if (spec.name == name) return &spec;
  }
  return nullptr;
}

ThemeFile ReadThemeFile(std::string_view text, std::string_view inherited_rules) { return ReadThemeKeys(ParseThemeToml(text), inherited_rules); }

namespace {

ThemeFile ReadThemeKeys(const ThemeToml& toml, std::string_view inherited_rules) {
  ThemeFile file;
  if (!toml.error.empty()) {
    file.error = toml.error;
    return file;
  }
  const Value& root = toml.root;
  file.ok = true;
  for (size_t i = 0; i < root.size(); ++i) {
    const std::string& key = root.key(i);
    if (!IsOneOf(key, "name summary base rules shade_label default_shade scheme texture grain glow shades tokens")) Warn(&file, "unknown key " + QuoteThemeText(key));
  }
  // The rules first: they decide which colours a shade needs.
  file.rules = ReadWord(root, "rules", "prism afterglow lumen eclipse meridian palette", "prism, afterglow, lumen, eclipse, meridian or palette", &file,
                        &file.rules_error);
  if (const Value* base = root.Find("base")) {
    if (base->IsString() && IsThemeId(base->string_value())) {
      file.base = base->string_value();
    } else {
      file.base_error = "base must be a theme's folder name" + (base->IsString() ? ", not " + QuoteThemeText(base->string_value()) : std::string());
      Warn(&file, file.base_error);
    }
  }
  if (const Value* shade = root.Find("default_shade")) {
    if (shade->IsString() && IsThemeId(shade->string_value())) {
      file.default_shade = shade->string_value();
    } else {
      Warn(&file, "default_shade must be a shade's id");
    }
  }
  file.name = ReadText(root, "name", kMaxThemeNameBytes, "", &file);
  file.summary = ReadText(root, "summary", kMaxThemeSummaryBytes, "", &file);
  file.shade_label = ReadText(root, "shade_label", kMaxThemeNameBytes, "", &file);
  file.scheme = ReadWord(root, "scheme", kSchemeWords, "auto, light or dark", &file);
  file.texture = ReadWord(root, "texture", kTextureWords, "theme, smooth, facets, dots or ripples", &file);
  if (const Value* grain = root.Find("grain")) file.grain = ReadNumber(*grain, "grain", 0, 100, &file);
  if (const Value* glow = root.Find("glow")) file.glow = ReadNumber(*glow, "glow", 0, 100, &file);
  ReadShades(root, file.rules.empty() ? inherited_rules : std::string_view(file.rules), &file);
  ReadTokens(root, &file);
  return file;
}

}  // namespace

// ---- colors.toml ----

const std::vector<std::string_view>& PaletteColorKeys() {
  static const auto* const keys = new std::vector<std::string_view>{
      // Omarchy 4's semantic palette.
      "accent", "selection", "muted", "background", "dark_background", "darker_background", "lighter_background", "foreground", "dark_foreground",
      "light_foreground", "bright_foreground", "red", "yellow", "orange", "green", "cyan", "blue", "magenta", "brown", "bright_red", "bright_yellow",
      "bright_green", "bright_cyan", "bright_blue", "bright_magenta",
      // The terminal names older themes write.
      "cursor", "selection_background", "selection_foreground", "color0", "color1", "color2", "color3", "color4", "color5", "color6", "color7", "color8",
      "color9", "color10", "color11", "color12", "color13", "color14", "color15",
      // Older short names.
      "bg", "dark_bg", "darker_bg", "lighter_bg", "fg", "dark_fg", "light_fg", "bright_fg", "purple", "bright_purple",
  };
  return *keys;
}

std::optional<uint32_t> ThemePalette::color(std::string_view key) const {
  const auto found = colors.find(key);
  return found == colors.end() ? std::nullopt : std::optional<uint32_t>(found->second);
}

uint32_t MixThemeColorParts(uint32_t a, uint32_t b, uint64_t part, uint64_t whole) {
  uint32_t out = 0xFF000000u;
  for (int shift : {16, 8, 0}) {
    const uint64_t x = (a >> shift) & 0xFF, y = (b >> shift) & 0xFF;
    out |= static_cast<uint32_t>((x * (whole - part) + y * part + whole / 2) / whole) << shift;
  }
  return out;
}

uint32_t MixThemeColor(uint32_t a, uint32_t b, int percent) {
  return MixThemeColorParts(a, b, static_cast<uint64_t>(std::clamp(percent, 0, 100)), 100);
}

// omarchy-theme-color's resolve_theme_colors, in its order. A colour that cannot be had from what is written stays absent.
void FillPaletteColors(std::map<std::string, uint32_t, std::less<>>* colors) {
  std::map<std::string, uint32_t, std::less<>>& c = *colors;
  auto has = [&c](std::string_view key) { return c.find(key) != c.end(); };
  // Gives `key` the first of `from` that is there, when it has none of its own.
  auto alias = [&c, &has](const std::string& key, std::initializer_list<std::string_view> from) {
    if (has(key)) return;
    for (std::string_view source : from) {
      if (const auto found = c.find(source); found != c.end()) {
        const uint32_t value = found->second;
        c[key] = value;
        return;
      }
    }
  };
  // `key` is `percent` of the way from `source` to `toward`, when it has none and the source is there.
  auto derive = [&c, &has](const std::string& key, std::string_view source, uint32_t toward, int percent) {
    if (has(key)) return;
    if (const auto found = c.find(source); found != c.end()) {
      const uint32_t value = MixThemeColor(found->second, toward, percent);
      c[key] = value;
    }
  };
  constexpr uint32_t kBlack = 0xFF000000u, kWhite = 0xFFFFFFFFu;
  const std::array<std::pair<const char*, const char*>, 8> short_names = {{{"background", "bg"},
                                                                          {"dark_background", "dark_bg"},
                                                                          {"darker_background", "darker_bg"},
                                                                          {"lighter_background", "lighter_bg"},
                                                                          {"foreground", "fg"},
                                                                          {"dark_foreground", "dark_fg"},
                                                                          {"light_foreground", "light_fg"},
                                                                          {"bright_foreground", "bright_fg"}}};
  for (const auto& [name, older] : short_names) alias(name, {older});
  alias("background", {"color0"});
  alias("foreground", {"color7"});
  if (has("background")) c["color0"] = c.find("background")->second;
  if (has("foreground")) c["color7"] = c.find("foreground")->second;
  const std::array<std::pair<const char*, const char*>, 12> ansi_names = {{{"red", "color1"},
                                                                          {"green", "color2"},
                                                                          {"yellow", "color3"},
                                                                          {"blue", "color4"},
                                                                          {"magenta", "color5"},
                                                                          {"cyan", "color6"},
                                                                          {"bright_red", "color9"},
                                                                          {"bright_green", "color10"},
                                                                          {"bright_yellow", "color11"},
                                                                          {"bright_blue", "color12"},
                                                                          {"bright_magenta", "color13"},
                                                                          {"bright_cyan", "color14"}}};
  for (const auto& [name, ansi] : ansi_names) alias(name, {ansi});
  alias("magenta", {"purple"});
  alias("bright_magenta", {"bright_purple"});
  alias("light_foreground", {"color7", "foreground"});
  alias("bright_foreground", {"color15", "foreground"});
  // Omarchy always makes the cursor the bright foreground.
  if (has("bright_foreground")) c["cursor"] = c.find("bright_foreground")->second;
  alias("lighter_background", {"color0", "background"});
  alias("dark_foreground", {"color8", "foreground"});
  alias("muted", {"color8", "dark_foreground"});
  alias("selection", {"selection_background", "color8", "color0", "background"});
  alias("selection_background", {"selection"});
  alias("selection_foreground", {"bright_foreground"});
  alias("orange", {"yellow"});
  derive("brown", "orange", kBlack, 50);
  derive("dark_background", "background", kBlack, 25);
  derive("darker_background", "background", kBlack, 50);
  for (const char* hue : {"red", "yellow", "green", "cyan", "blue", "magenta"}) derive(std::string("bright_") + hue, hue, kWhite, 20);
  alias("purple", {"magenta"});
  alias("bright_purple", {"bright_magenta"});
  const std::array<std::pair<const char*, const char*>, 16> ansi_back = {{{"color0", "background"},
                                                                         {"color1", "red"},
                                                                         {"color2", "green"},
                                                                         {"color3", "yellow"},
                                                                         {"color4", "blue"},
                                                                         {"color5", "magenta"},
                                                                         {"color6", "cyan"},
                                                                         {"color7", "foreground"},
                                                                         {"color8", "muted"},
                                                                         {"color9", "bright_red"},
                                                                         {"color10", "bright_green"},
                                                                         {"color11", "bright_yellow"},
                                                                         {"color12", "bright_blue"},
                                                                         {"color13", "bright_magenta"},
                                                                         {"color14", "bright_cyan"},
                                                                         {"color15", "bright_foreground"}}};
  for (const auto& [ansi, name] : ansi_back) alias(ansi, {name});
  alias("accent", {"color4"});
  for (const auto& [name, older] : short_names) {
    if (has(name)) c[older] = c.find(name)->second;
  }
}

ThemePalette ReadPalette(std::string_view text, bool has_light_mode_file) {
  ThemePalette palette;
  if (text.size() > kMaxThemeFileBytes) {
    palette.error = "larger than 64 KiB";
    return palette;
  }
  ParseOptions options;
  options.max_bytes = kMaxThemeFileBytes;
  const ParseResult parsed = Parse(text, options);
  if (!parsed.ok) {
    palette.error = ParseProblem(parsed.error);
    return palette;
  }
  const Value& root = parsed.value;
  palette.ok = true;
  const std::vector<std::string_view>& keys = PaletteColorKeys();
  for (size_t i = 0; i < root.size(); ++i) {
    const std::string& key = root.key(i);
    if (std::find(keys.begin(), keys.end(), std::string_view(key)) == keys.end()) continue;  // Omarchy themes hold keys of other apps
    const Value& value = root.item(i);
    const auto color = value.IsString() ? ParseThemeColor(value.string_value()) : std::nullopt;
    if (color) {
      palette.colors[key] = *color;
    } else {
      Warn(&palette, key + " must be a colour written \"#rrggbb\" or \"#rrggbbaa\"");
    }
  }
  std::string mode;
  for (const char* key : {"mode", "theme_type"}) {
    const Value* value = root.Find(key);
    if (!value) continue;
    if (value->IsString() && (value->string_value() == "light" || value->string_value() == "dark")) {
      mode = value->string_value();
      break;
    }
    Warn(&palette, std::string(key) + " must be \"light\" or \"dark\"");
  }
  FillPaletteColors(&palette.colors);
  const auto background = palette.color("background");
  if (!background) Warn(&palette, "there is no background colour");
  if (!palette.color("foreground")) Warn(&palette, "there is no foreground colour");
  if (!mode.empty()) {
    palette.light = mode == "light";
  } else if (has_light_mode_file) {
    palette.light = true;
  } else if (background) {
    palette.light = ((*background >> 16) & 0xFF) + ((*background >> 8) & 0xFF) + (*background & 0xFF) > 382;
  }
  return palette;
}

// ---- config-status.json ----

namespace {

void AppendJsonList(std::string* out, const std::vector<std::string>& lines) {
  *out += "[";
  for (size_t i = 0; i < lines.size(); ++i) {
    if (i > 0) *out += ", ";
    *out += JsonString(lines[i]);
  }
  *out += "]";
}

const std::string& DisplayName(const ThemeStatus& theme) { return theme.name.empty() ? theme.id : theme.name; }

// A folder name as the Settings line may show it: no character that moves or hides text, and not too long.
std::string Shown(std::string_view name) {
  const std::string quoted = QuoteThemeText(name);
  return quoted.substr(1, quoted.size() - 2);
}

}  // namespace

std::string BuildThemesJson(const std::vector<ThemeStatus>& themes) {
  std::string out = "[";
  for (size_t i = 0; i < themes.size(); ++i) {
    const ThemeStatus& theme = themes[i];
    out += i == 0 ? "\n    {" : ",\n    {";
    out += "\"id\": " + JsonString(theme.id) + ", \"source\": " + (theme.followed ? "\"omarchy\"" : theme.user ? "\"user\"" : "\"shipped\"") +
           ", \"ok\": " + (theme.error.empty() ? "true" : "false");
    if (!theme.error.empty()) out += ", \"error\": " + JsonString(theme.error);
    if (theme.kept) out += ", \"showingLastGood\": true";
    out += ", \"warnings\": ";
    AppendJsonList(&out, theme.warnings);
    if (theme.more_warnings > 0) out += ", \"moreWarnings\": " + std::to_string(theme.more_warnings);
    if (!theme.base.empty()) {
      out += ", \"base\": ";
      AppendJsonList(&out, theme.base);
    }
    out += "}";
  }
  out += themes.empty() ? "]" : "\n  ]";
  return out;
}

std::string ThemeProblemLine(const std::vector<ThemeStatus>& themes) {
  for (const ThemeStatus& theme : themes) {
    if (!theme.user && !theme.error.empty()) return "The " + DisplayName(theme) + " theme could not be read: " + theme.error;
  }
  return std::string();
}

UserThemeProblem FindUserThemeProblem(const std::vector<ThemeStatus>& themes) {
  const ThemeStatus* failed = nullptr;
  const ThemeStatus* warned = nullptr;
  size_t problems = 0;
  for (const ThemeStatus& theme : themes) {
    if (!theme.user) continue;
    // A theme that did not load is one problem, whatever else its file said; a loaded one has one for each warning.
    if (!theme.error.empty()) {
      if (!failed) failed = &theme;
      problems += 1 + theme.more_folders;
    } else if (!theme.warnings.empty()) {
      if (!warned) warned = &theme;
      problems += theme.warnings.size() + theme.more_warnings;
    }
  }
  UserThemeProblem problem;
  if (failed) {
    // By folder: a folder may carry the name of a theme that comes with Crescent, and that one is fine.
    problem.failed = true;
    problem.text = "Your theme folder " + std::string(kThemesFolderName) + "/" + Shown(failed->id) + (failed->skipped ? " is skipped: " : " could not be loaded: ") +
                   failed->error;
  } else if (warned) {
    // No id: the themes folder itself.
    problem.text = (warned->id.empty() ? std::string("Your themes folder: ") : "The " + DisplayName(*warned) + " theme: ") + warned->warnings.front();
  } else {
    return problem;
  }
  if (problems > 1) problem.text += " (and " + std::to_string(problems - 1) + " more)";
  return problem;
}

std::string KeptThemeLine(const std::vector<ThemeStatus>& themes, std::string_view prefer) {
  const ThemeStatus* shown = nullptr;
  size_t kept = 0;
  for (const ThemeStatus& theme : themes) {
    if (!theme.kept) continue;
    ++kept;
    if (!shown || theme.id == prefer) shown = &theme;
  }
  if (!shown) return std::string();
  std::string why = shown->error;
  while (!why.empty() && why.back() == '.') why.pop_back();
  std::string line = DisplayName(*shown) + " couldn't be loaded: " + why + ". Showing the last version that worked.";
  if (kept > 1) line += " (and " + std::to_string(kept - 1) + " more)";
  return line;
}

// ---- A person's own themes ----

namespace {

ThemeStatus Skipped(const std::string& name, std::string why) {
  ThemeStatus status;
  status.id = name;
  status.name = Shown(name);
  status.error = std::move(why);
  status.user = true;
  status.skipped = true;
  return status;
}

void Replace(std::vector<TokenValue>* into, const std::vector<TokenValue>& with) {
  for (const TokenValue& token : with) {
    const auto at = std::find_if(into->begin(), into->end(), [&](const TokenValue& had) { return had.name == token.name; });
    if (at == into->end()) {
      into->push_back(token);
    } else {
      *at = token;
    }
  }
}

// Lays `layer` (a theme of the chain) over `merged` (what it is based on). `report`, for the theme itself: what had to be left out.
void LayOver(const ThemeFile& layer, ThemeFile* merged, ThemeFile* report) {
  const std::string rules = layer.rules.empty() ? merged->rules : layer.rules;
  if (rules != merged->rules) {
    // The base's shades were chosen for other rules: Prism takes none of them, the others keep those that have what they need.
    if (rules == "prism") {
      const size_t count = merged->shades.size();
      if (report && count > 0) {
        Warn(report, "Prism rules have no shades: the base's " + (count == 1 ? std::string("shade is") : std::to_string(count) + " shades are") + " left out");
      }
      merged->shades.clear();
    } else {
      std::erase_if(merged->shades, [&](const ThemeShade& shade) {
        const char* missing = MissingColour(shade, rules);
        if (!missing) return false;
        if (report) Warn(report, "shade \"" + shade.id + "\" of the base is left out: it has no " + std::string(missing) + " colour");
        return true;
      });
    }
    merged->rules = rules;
  }
  if (!layer.shade_label.empty()) merged->shade_label = layer.shade_label;
  if (!layer.default_shade.empty()) merged->default_shade = layer.default_shade;
  if (!layer.scheme.empty()) merged->scheme = layer.scheme;
  if (!layer.texture.empty()) merged->texture = layer.texture;
  if (layer.grain) merged->grain = layer.grain;
  if (layer.glow) merged->glow = layer.glow;
  bool full = false;
  for (const ThemeShade& shade : layer.shades) {
    const auto at = std::find_if(merged->shades.begin(), merged->shades.end(), [&](const ThemeShade& had) { return had.id == shade.id; });
    if (at != merged->shades.end()) {
      *at = shade;
    } else if (merged->shades.size() < kMaxThemeShades) {
      merged->shades.push_back(shade);
    } else {
      full = true;
    }
  }
  if (full && report) Warn(report, "only " + std::to_string(kMaxThemeShades) + " shades are kept, the base's first");
  Replace(&merged->tokens, layer.tokens);
  Replace(&merged->dark_tokens, layer.dark_tokens);
  Replace(&merged->light_tokens, layer.light_tokens);
}

// One of the person's files during a read: its TOML is parsed the first time it is needed, as the theme itself or as another's base.
struct OwnTheme {
  const ThemeSource* source = nullptr;
  std::optional<ThemeToml> toml;
  const ThemeToml& Toml() {
    if (!toml) toml = source->error.empty() ? ParseThemeToml(source->text) : ThemeToml{source->error, Value()};
    return *toml;
  }
};

// A theme's file as read, with the rules a colors.toml beside it implies when the file names neither rules nor a base.
ThemeFile ReadOwnLayer(OwnTheme& theme, std::string_view inherited_rules) {
  ThemeFile file = ReadThemeKeys(theme.Toml(), inherited_rules);
  const ThemeSource& source = *theme.source;
  const bool has_palette = source.palette.has_value() || !source.palette_error.empty();
  if (file.ok && has_palette && file.rules.empty() && file.rules_error.empty() && file.base.empty() && file.base_error.empty()) {
    file = ReadThemeKeys(theme.Toml(), kPaletteRules);
    file.rules = kPaletteRules;
  }
  return file;
}

// For a theme of the chain drawn by the palette rules: its colors.toml, if it has one, becomes its shades and `palette`. False, with `error`, when there is one
// and it cannot be drawn.
bool ReadLayerPalette(const ThemeSource& source, ThemeFile* layer, std::optional<PaletteTheme>* palette, std::string* error) {
  // The shades are the palette's own.
  if (!layer->default_shade.empty()) Warn(layer, "default_shade is ignored: a palette theme's default is the colour nearest its accent");
  if (!layer->shade_label.empty()) Warn(layer, "shade_label is ignored: a palette theme's shades are its accents");
  layer->default_shade.clear();
  layer->shade_label.clear();
  if (!source.palette_error.empty()) {
    *error = "its colors.toml: " + source.palette_error;
    return false;
  }
  if (!source.palette) return true;
  const ThemePalette read = ReadPalette(*source.palette, source.light_mode_file);
  if (!read.ok) {
    *error = "its colors.toml: " + read.error;
    return false;
  }
  PaletteTheme theme;
  if (!MakePaletteTheme(read, &theme, error)) return false;
  for (const std::string& line : read.warnings) Warn(layer, "colors.toml: " + line);
  layer->more_warnings += read.more_warnings;
  layer->shades = PaletteShades(theme, &layer->default_shade);
  *palette = std::move(theme);
  return true;
}

UserThemeResult Resolve(const ThemeSource& source, std::map<std::string_view, OwnTheme>& own, const std::map<std::string, ThemeFile, std::less<>>& shipped,
                        const std::vector<std::string>& over) {
  UserThemeResult result;
  ThemeStatus& status = result.status;
  status.id = source.id;
  status.name = source.id;
  status.user = true;
  auto fail = [&](std::string why) {
    status.error = std::move(why);
    result.theme = ThemeFile();
    return result;
  };
  if (!source.error.empty()) return fail(source.error);
  const ThemeFile file = ReadOwnLayer(own.at(source.id), {});
  if (!file.ok) return fail(file.error);
  if (!file.name.empty()) status.name = file.name;
  status.warnings = file.warnings;
  status.more_warnings = file.more_warnings;

  // The chain: the theme, what it is based on, what that is based on, and so on.
  std::vector<std::string> chain = {source.id};
  std::string base = file.base, base_error = file.base_error;
  std::string unread_shipped;
  while (true) {
    if (!base_error.empty()) return fail(chain.size() == 1 ? base_error : "its base \"" + chain.back() + "\" could not be loaded");
    if (base.empty()) break;
    if (std::find(chain.begin(), chain.end(), base) != chain.end()) {
      std::string round;
      for (const std::string& id : chain) round += id + ", ";
      return fail("its base goes round in a circle (" + round + base + ")");
    }
    if (chain.size() > kMaxThemeBaseDepth) return fail("its base leads through more than " + std::to_string(kMaxThemeBaseDepth) + " themes");
    chain.push_back(base);
    status.base.push_back(base);
    if (IsShippedThemeId(base)) {
      if (!shipped.count(base)) unread_shipped = base;
      break;  // the themes that come with Crescent have no base
    }
    const auto next = own.find(base);
    if (next == own.end()) {
      if (std::find(over.begin(), over.end(), base) != over.end()) {
        return fail("its base \"" + base + "\" is past the " + std::to_string(kMaxUserThemes) + "-theme limit, so it is not read");
      }
      return fail("there is no theme \"" + base + "\" to base it on");
    }
    const ThemeFile parsed = ReadOwnLayer(next->second, {});
    if (!parsed.ok) return fail("its base \"" + base + "\" could not be loaded");
    base = parsed.base;
    base_error = parsed.base_error;
  }

  // Laid over one another from the far end of the chain to the theme itself.
  ThemeFile merged;
  merged.ok = true;
  ThemeFile report;  // what the merging leaves out
  bool own_default_shade = false;
  std::optional<PaletteTheme> palette;  // the nearest colors.toml to the theme
  for (size_t i = chain.size(); i-- > 0;) {
    const std::string& id = chain[i];
    ThemeFile layer;
    if (IsShippedThemeId(id)) {
      const auto found = shipped.find(id);
      // A damaged install: the rules are still known by the theme's name, the rest is not.
      if (found != shipped.end()) layer = found->second;
      else layer.rules = id;
      for (ThemeShade& shade : layer.shades) shade.shipped = id;
    } else {
      OwnTheme& theme = own.at(id);
      layer = ReadOwnLayer(theme, merged.rules);
      if ((layer.rules.empty() ? merged.rules : layer.rules) == kPaletteRules) {
        std::string error;
        if (!ReadLayerPalette(*theme.source, &layer, &palette, &error)) return fail(i == 0 ? error : "its base \"" + id + "\" could not be loaded");
        // A colors.toml replaces every shade before it.
        if (!layer.shades.empty()) merged.shades.clear();
      }
    }
    if (i == 0) {
      status.warnings = layer.warnings;  // as read with the base's rules
      status.more_warnings = layer.more_warnings;
      if (!layer.rules_error.empty()) return fail(layer.rules_error);
    } else if (!layer.rules_error.empty()) {
      return fail("its base \"" + id + "\" could not be loaded");
    }
    LayOver(layer, &merged, i == 0 ? &report : nullptr);
    if (i == 0) {
      merged.name = layer.name;
      merged.summary = layer.summary;
      own_default_shade = !layer.default_shade.empty();
    } else if (merged.rules.empty() || (!IsShippedThemeId(id) && layer.name.empty() && merged.rules != kPaletteRules)) {
      return fail("its base \"" + id + "\" could not be loaded");
    }
  }
  if (merged.rules.empty()) return fail("it has no rules: write rules, or a base that has them");
  if (merged.rules == kPaletteRules) {
    if (!palette) return fail("its rules are palette and there is no colors.toml");
    merged.shade_label = kPaletteShadeLabel;
    if (merged.summary.empty()) merged.summary = kPaletteSummary;
    if (merged.name.empty()) merged.name = ThemeNameFromId(source.id);
    // A palette is drawn flat unless the file asks for more.
    if (!merged.grain) merged.grain = 0;
    if (!merged.glow) merged.glow = 0;
    status.name = merged.name;
  }
  if (merged.name.empty()) return fail("it has no name");
  if (!unread_shipped.empty()) Warn(&report, "the \"" + unread_shipped + "\" theme it is based on could not be read: nothing but its rules is inherited");
  if (merged.rules != "prism" && merged.shades.empty()) Warn(&report, "there are no shades");
  if (!merged.default_shade.empty() &&
      std::none_of(merged.shades.begin(), merged.shades.end(), [&](const ThemeShade& shade) { return shade.id == merged.default_shade; })) {
    if (own_default_shade) Warn(&report, "default_shade is left out: there is no shade \"" + merged.default_shade + "\"");
    merged.default_shade.clear();
  }
  for (std::string& line : report.warnings) {
    if (status.warnings.size() < kMaxThemeWarnings) status.warnings.push_back(std::move(line));
    else ++status.more_warnings;
  }
  status.more_warnings += report.more_warnings;
  if (merged.rules == kPaletteRules) result.palette = std::move(palette);
  result.theme = std::move(merged);
  return result;
}

}  // namespace

ThemeFolders SelectThemeFolders(std::vector<std::string> names, bool cut_short) {
  ThemeFolders folders;
  std::sort(names.begin(), names.end());
  size_t listed = 0, unlisted = 0;
  std::string first_unlisted;
  auto skip = [&](const std::string& name, const char* why) {
    if (listed < kMaxSkippedThemeStatuses) {
      folders.skipped.push_back(Skipped(name, why));
      ++listed;
      return;
    }
    if (first_unlisted.empty()) first_unlisted = name;
    ++unlisted;
  };
  for (const std::string& name : names) {
    if (name.empty() || name.front() == '.') continue;
    if (IsShippedThemeId(name)) {
      skip(name, "that name belongs to a theme that comes with Crescent; copy the folder under a new name");
    } else if (name == kOmarchyThemeId) {
      skip(name, "that name belongs to Follow Omarchy; copy the folder under a new name");
    } else if (!IsThemeId(name)) {
      skip(name, "a theme's folder name is up to 32 of a-z, 0-9 and -, starting with a letter or digit");
    } else if (folders.read.size() < kMaxUserThemes) {
      folders.read.push_back(name);
    } else {
      folders.over.push_back(name);
    }
  }
  if (unlisted > 0) {
    ThemeStatus rest = Skipped(first_unlisted, "its name cannot be used either" +
                                                   (unlisted > 1 ? ", and " + std::to_string(unlisted - 1) + " more folders are skipped for theirs" : std::string()) +
                                                   " (only " + std::to_string(kMaxSkippedThemeStatuses) + " are listed one by one)");
    rest.more_folders = unlisted - 1;
    folders.skipped.push_back(std::move(rest));
  }
  if (const size_t over = folders.over.size(); over > 0) {
    ThemeStatus rest = Skipped(folders.over.front(), "only " + std::to_string(kMaxUserThemes) + " theme folders are read: this one" +
                                                         (over > 1 ? " and " + std::to_string(over - 1) + " more are left out" : std::string(" is left out")));
    rest.more_folders = over - 1;
    folders.skipped.push_back(std::move(rest));
  }
  if (cut_short) {
    ThemeStatus folder;
    folder.user = true;
    folder.warnings = {"only " + std::to_string(kMaxThemeFolderEntries) + " entries of it are looked at, so some themes may be missing"};
    folders.skipped.push_back(std::move(folder));
  }
  return folders;
}

std::vector<UserThemeResult> ResolveUserThemes(const std::vector<ThemeSource>& own, const std::map<std::string, ThemeFile, std::less<>>& shipped,
                                              const std::vector<std::string>& over) {
  std::map<std::string_view, OwnTheme> by_id;
  for (const ThemeSource& source : own) by_id.emplace(source.id, OwnTheme{&source, std::nullopt});
  std::vector<UserThemeResult> results;
  for (const ThemeSource& source : own) results.push_back(Resolve(source, by_id, shipped, over));
  return results;
}

std::vector<ThemeSource> ReadThemeChain(const std::string& id, const std::function<std::optional<ThemeSource>(const std::string&)>& read) {
  std::vector<ThemeSource> chain;
  std::string next = id;
  while (!next.empty() && !IsShippedThemeId(next) && chain.size() <= kMaxThemeBaseDepth &&
         std::none_of(chain.begin(), chain.end(), [&](const ThemeSource& had) { return had.id == next; })) {
    std::optional<ThemeSource> source = read(next);
    if (!source) break;
    OwnTheme theme{&*source, std::nullopt};
    const ThemeFile file = ReadOwnLayer(theme, {});
    next = file.ok && file.base_error.empty() ? file.base : std::string();
    chain.push_back(std::move(*source));
  }
  return chain;
}

UserThemeResult ResolveOmarchyTheme(OmarchyPaletteRead read, std::string colors, bool light_mode_file, const std::map<std::string, ThemeFile, std::less<>>& shipped) {
  UserThemeResult result;
  if (read == OmarchyPaletteRead::kAbsent) {
    result.status.id = kOmarchyThemeId;
    result.status.error = "its colors.toml is missing";
  } else {
    ThemeSource source;
    source.id = kOmarchyThemeId;
    source.text = kOmarchyThemeFile;
    source.light_mode_file = light_mode_file;
    if (read == OmarchyPaletteRead::kOk) source.palette = std::move(colors);
    else source.palette_error = read == OmarchyPaletteRead::kTooLarge ? "larger than 64 KiB" : "it cannot be read";
    result = std::move(ResolveUserThemes({source}, shipped).front());
  }
  result.status.name = "Follow Omarchy";
  result.status.user = false;
  result.status.followed = true;
  return result;
}

}  // namespace crescent::config
