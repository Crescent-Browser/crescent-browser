// Copyright 2026 Crescent Authors. MIT License.
// Tests for theme variables (theme_css.h): every variable and its text, the names lock (theme_css_names.lock), the table against kTemplateTokens and the theme
// tokens of theme_files.h, the middle stop, see-through colours against the empty page's own CSS writer, the block, light and dark, hostile text, and the
// manual page that lists every name. The arguments are theme_css_names.lock and docs/manual/themes.md.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "native/core/config/theme_css.h"
#include "native/core/config/theme_files.h"
#include "native/core/config/theme_template.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;
const char* g_section = "";

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section, what.c_str());
  }
}

std::string ReadText(const std::filesystem::path& path) {
  std::ifstream stream(path, std::ios::binary);
  std::string text{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
  std::erase(text, '\r');  // a Windows checkout has CRLF line ends
  return text;
}

std::string Hyphens(std::string_view token) {
  std::string out(token);
  std::replace(out.begin(), out.end(), '_', '-');
  return out;
}

const char* KindWord(ThemeVariableKind kind) {
  switch (kind) {
    case ThemeVariableKind::kColour: return "colour";
    case ThemeVariableKind::kSize: return "size";
    case ThemeVariableKind::kKeyword: return "keyword";
    case ThemeVariableKind::kString: return "string";
  }
  return "?";
}

// A look whose every colour is different and opaque, so that a variable written from the wrong token shows.
ThemeCssLook DistinctLook() {
  ThemeCssLook look;
  look.theme = "afterglow";
  uint32_t n = 1;
  for (const TemplateToken& token : kTemplateTokens) {
    TokenValue value;
    value.name = std::string(token.name);
    value.color = 0xFF000000u | (n * 0x050709u & 0xFFFFFFu);
    look.look.colors.push_back(value);
    ++n;
  }
  look.bar_outline = 0xFF000000u | (n * 0x050709u & 0xFFFFFFu);
  for (uint32_t& colour : look.bar_line) colour = 0xFF000000u | (++n * 0x050709u & 0xFFFFFFu);
  return look;
}

void SetColour(ThemeCssLook* look, std::string_view name, uint32_t argb) {
  for (TokenValue& value : look->look.colors) {
    if (value.name == name) {
      value.color = argb;
      return;
    }
  }
  TokenValue value;
  value.name = std::string(name);
  value.color = argb;
  look->look.colors.push_back(value);
}

std::string ValueOf(const ThemeCssLook& look, std::string_view name) {
  for (const ThemeVariable& variable : ThemeVariables(look)) {
    if (variable.name == name) return variable.value;
  }
  return "<missing>";
}

std::string Hex6(uint32_t argb) {
  char text[16];
  std::snprintf(text, sizeof(text), "#%02x%02x%02x", (argb >> 16) & 0xFF, (argb >> 8) & 0xFF, argb & 0xFF);
  return text;
}

// ---- the table ----

void TestTable() {
  g_section = "table";
  std::set<std::string_view> names;
  for (const ThemeVariableSpec& spec : kThemeVariables) {
    Check(names.insert(spec.name).second, std::string(spec.name) + ": once in the table");
    Check(spec.name.starts_with(kThemeVariablePrefix), std::string(spec.name) + ": starts with --crescent-");
    bool shape = spec.name.size() > kThemeVariablePrefix.size();
    for (char c : spec.name.substr(kThemeVariablePrefix.size())) shape = shape && ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-');
    Check(shape && !spec.name.ends_with('-') && spec.name.find("--", 2) == std::string_view::npos, std::string(spec.name) + ": lower case words, digits and single hyphens");
  }
  // The colours are the tokens of the templates, with hyphens, in their order; the only others are the four of the command bar's edge, at the end.
  size_t colours = 0;
  for (const ThemeVariableSpec& spec : kThemeVariables) {
    if (spec.kind != ThemeVariableKind::kColour || spec.source.starts_with("bar_")) continue;
    Check(colours < kTemplateTokens.size() && spec.source == kTemplateTokens[colours].name, std::string(spec.name) + ": is the next token of the templates");
    Check(spec.name == std::string(kThemeVariablePrefix) + Hyphens(spec.source), std::string(spec.name) + ": named from its token");
    ++colours;
  }
  Check(colours == kTemplateTokens.size(), "every token of the templates has a variable");
  Check(kThemeVariables.size() == kTemplateTokens.size() + 9, "the tokens, three sizes, the scheme, the theme and the four of the bar's edge");
  // The variables of the kinds that follow the colours, in their order.
  const std::array<std::string_view, 9> rest = {"--crescent-panel-radius", "--crescent-content-radius", "--crescent-content-inset", "--crescent-scheme",
                                                "--crescent-theme",        "--crescent-bar-outline",   "--crescent-bar-line-1",    "--crescent-bar-line-2",
                                                "--crescent-bar-line-3"};
  for (size_t i = 0; i < rest.size(); ++i) Check(kThemeVariables[kTemplateTokens.size() + i].name == rest[i], std::string(rest[i]) + ": after the colours");
  Check(kThemeVariablesVersion == 1, "version 1");
}

// Every colour the themes can set is a variable or is one of the two that describe how Crescent paints its own window.
void TestTokensCovered() {
  g_section = "tokens";
  std::set<std::string_view> unexported(kUnexportedTokens.begin(), kUnexportedTokens.end());
  for (const TokenSpec& spec : ThemeTokenSpecs()) {
    if (spec.kind != TokenKind::kColor) continue;
    const std::string name = std::string(kThemeVariablePrefix) + Hyphens(spec.name);
    const bool listed = std::any_of(kThemeVariables.begin(), kThemeVariables.end(), [&](const ThemeVariableSpec& v) { return v.name == name; });
    Check(listed || unexported.contains(spec.name), std::string(spec.name) + ": a variable, or not exported");
    // The bar's outline is the one variable that no template names.
    Check(!(listed && unexported.contains(spec.name)) || spec.name == "bar_outline", std::string(spec.name) + ": not both a variable and not exported");
  }
  // The four page colours are the only variables that are not a theme token.
  for (const char* page : {"page_top", "page_bottom", "page_text", "page_dim"}) Check(FindThemeToken(page) == nullptr, std::string(page) + ": not a theme token");
}

// The lock: the table and theme_css_names.lock say the same, in the same order.
void TestLock(const std::string& path) {
  g_section = "lock";
  const std::string text = ReadText(path);
  Check(!text.empty(), "theme_css_names.lock is there");
  std::vector<std::string> locked;
  std::istringstream lines(text);
  std::string line;
  while (std::getline(lines, line)) {
    if (line.empty() || line[0] == '#') continue;
    locked.push_back(line);
  }
  std::set<std::string> seen;
  for (const std::string& entry : locked) Check(seen.insert(entry.substr(0, entry.find(' '))).second, entry + ": once in the lock");
  for (size_t i = 0; i < kThemeVariables.size(); ++i) {
    const std::string line_for = std::string(kThemeVariables[i].name) + " " + KindWord(kThemeVariables[i].kind);
    if (i >= locked.size()) {
      Check(false, line_for + ": append \"" + line_for + "\" to theme_css_names.lock");
    } else {
      Check(locked[i] == line_for, "line " + std::to_string(i + 1) + " of the lock is \"" + locked[i] + "\", the table has \"" + line_for +
                                       "\": a released variable is never removed, renamed or changed; a new one goes at the end of both");
    }
  }
  Check(locked.size() == kThemeVariables.size(), "the lock lists " + std::to_string(locked.size()) + " variables, the table has " +
                                                    std::to_string(kThemeVariables.size()));
}

// ---- values ----

void TestEveryVariable() {
  g_section = "values";
  const ThemeCssLook look = DistinctLook();
  const std::vector<ThemeVariable> variables = ThemeVariables(look);
  Check(variables.size() == kThemeVariables.size(), "one value for each variable");
  for (size_t i = 0; i < variables.size() && i < kThemeVariables.size(); ++i) {
    const ThemeVariableSpec& spec = kThemeVariables[i];
    Check(variables[i].name == spec.name, std::string(spec.name) + ": in the table's order");
    if (spec.kind != ThemeVariableKind::kColour || spec.source.starts_with("bar_")) continue;
    uint32_t want = 0;
    for (const TokenValue& token : look.look.colors) {
      if (token.name == spec.source) want = token.color;
    }
    if (spec.source == "sidebar_middle") continue;  // the middle stop has its own test
    Check(variables[i].value == Hex6(want), std::string(spec.name) + ": " + Hex6(want) + ", got " + variables[i].value);
  }
  // Each colour is a different token's, so a variable written from another token's colour shows as a repeat.
  std::set<std::string> colours;
  for (const ThemeVariable& variable : variables) {
    if (variable.value.starts_with("#")) colours.insert(variable.value);
  }
  // The bar's edge, from its own fields.
  ThemeCssLook edge;
  Check(ValueOf(edge, "--crescent-bar-outline") == "rgba(0, 0, 0, 0.000)" && ValueOf(edge, "--crescent-bar-line-3") == "rgba(0, 0, 0, 0.000)", "a bar with no edge: clear");
  edge.bar_outline = 0x29FFFFFFu;
  edge.bar_line = {0xFFFF7A45u, 0xFF7B5CFFu, 0xFF2EC4B6u};
  Check(ValueOf(edge, "--crescent-bar-outline") == "rgba(255, 255, 255, 0.161)" && ValueOf(edge, "--crescent-bar-line-1") == "#ff7a45" &&
            ValueOf(edge, "--crescent-bar-line-2") == "#7b5cff" && ValueOf(edge, "--crescent-bar-line-3") == "#2ec4b6",
        "the outline and the line's three colours");
  Check(colours.size() == kTemplateTokens.size() + 4, "every colour variable has its own token's colour: " + std::to_string(colours.size()));
  Check(ValueOf(look, "--crescent-panel-radius") == "12px" && ValueOf(look, "--crescent-content-radius") == "10px" &&
            ValueOf(look, "--crescent-content-inset") == "6px",
        "the sizes' defaults");
  Check(ValueOf(look, "--crescent-theme") == "\"afterglow\"", "the theme is a quoted string");
  uint32_t accent = 0;
  for (const TokenValue& token : look.look.colors) {
    if (token.name == "accent") accent = token.color;
  }
  Check(accent != 0 && ValueOf(look, "--crescent-accent") == Hex6(accent), "accent is the accent");
  Check(ValueOf(look, "--crescent-no-such") == "<missing>", "no other variable");
  // The same look gives the same text, twice.
  Check(ThemeVariables(look) == ThemeVariables(look), "the same look, the same variables");
}

void TestLightAndDark() {
  g_section = "scheme";
  ThemeCssLook look = DistinctLook();
  Check(ValueOf(look, "--crescent-scheme") == "dark", "dark is the default");
  look.look.light = true;
  Check(ValueOf(look, "--crescent-scheme") == "light", "light");
  // The colours are the look's own in either mode: the scheme does not change one.
  ThemeCssLook dark = look;
  dark.look.light = false;
  std::vector<ThemeVariable> a = ThemeVariables(look);
  std::vector<ThemeVariable> b = ThemeVariables(dark);
  size_t different = 0;
  for (size_t i = 0; i < a.size() && i < b.size(); ++i) different += a[i].value != b[i].value ? 1 : 0;
  Check(different == 1, "only the scheme differs between the same colours in light and dark: " + std::to_string(different));
  // A name that is not light or dark never comes out of the keyword.
  for (bool light : {false, true}) {
    look.look.light = light;
    const std::string value = ValueOf(look, "--crescent-scheme");
    Check(value == "dark" || value == "light", "the scheme is one of two words");
  }
}

void TestColourText() {
  g_section = "colour";
  Check(ThemeCssColour(0xFF5B8FD6u) == "#5b8fd6", "opaque: lower case hex");
  Check(ThemeCssColour(0xFF000000u) == "#000000", "opaque black");
  Check(ThemeCssColour(0xFFFFFFFFu) == "#ffffff", "opaque white");
  Check(ThemeCssColour(0x80102030u) == "rgba(16, 32, 48, 0.502)", "half see-through: " + ThemeCssColour(0x80102030u));
  Check(ThemeCssColour(0x00000000u) == "rgba(0, 0, 0, 0.000)", "clear");
  Check(ThemeCssColour(0x01FF8040u) == "rgba(255, 128, 64, 0.004)", "alpha 1");
  Check(ThemeCssColour(0xFE000000u) == "rgba(0, 0, 0, 0.996)", "alpha 254");
  // The empty page writes its own colours with StartPageCss (printf "%.3f"); every alpha reads the same here.
  bool all = true;
  for (uint32_t alpha = 0; alpha < 255; ++alpha) {
    char text[40];
    std::snprintf(text, sizeof(text), "rgba(%u, %u, %u, %.3f)", 12u, 34u, 56u, alpha / 255.0);
    const std::string mine = ThemeCssColour((alpha << 24) | 0x0C2238u);
    if (mine != text) {
      all = false;
      Check(false, "alpha " + std::to_string(alpha) + ": " + mine + " against " + text);
    }
  }
  Check(all, "every see-through alpha as the empty page's CSS writes it");
  // A colour text never holds more than hex digits, digits, and the few characters of its two forms.
  for (uint32_t color : {0u, 0x7F7F7F7Fu, 0xFFFFFFFFu, 0xDEADBEEFu}) {
    for (char c : ThemeCssColour(color)) Check(std::string_view("#0123456789abcdefrgba(), .").find(c) != std::string_view::npos, "a colour holds only its own characters");
  }
}

void TestSizes() {
  g_section = "size";
  Check(ThemeCssSize(12) == "12px", "12px");
  Check(ThemeCssSize(0) == "0px", "0px");
  Check(ThemeCssSize(-5) == "0px", "never negative");
  Check(ThemeCssSize(kMaxThemeCssPixels) == "64px", "the limit");
  Check(ThemeCssSize(kMaxThemeCssPixels + 1) == "64px", "past the limit");
  Check(ThemeCssSize(2147483647) == "64px", "int max");
  Check(ThemeCssSize(-2147483647 - 1) == "0px", "int min");
  ThemeCssLook look = DistinctLook();
  look.panel_radius = 14;
  look.content_radius = 12;
  look.content_inset = 8;
  Check(ValueOf(look, "--crescent-panel-radius") == "14px" && ValueOf(look, "--crescent-content-radius") == "12px" &&
            ValueOf(look, "--crescent-content-inset") == "8px",
        "each size is its own field");
}

// The middle stop of the sidebar.
void TestMiddle() {
  g_section = "middle";
  ThemeCssLook look = DistinctLook();
  SetColour(&look, "sidebar_top", 0xFF102030u);
  SetColour(&look, "sidebar_bottom", 0xFF305070u);
  SetColour(&look, "sidebar_middle", 0);
  Check(ValueOf(look, "--crescent-sidebar-middle") == "#203850", "no middle stop: half way, " + ValueOf(look, "--crescent-sidebar-middle"));
  SetColour(&look, "sidebar_middle", 0xFFAA0000u);
  Check(ValueOf(look, "--crescent-sidebar-middle") == "#aa0000", "a middle stop is its own");
  // Half way goes up on an exact half, as MixThemeColor does, and carries the alpha.
  SetColour(&look, "sidebar_top", 0x80000001u);
  SetColour(&look, "sidebar_bottom", 0xFF000002u);
  SetColour(&look, "sidebar_middle", 0x00FFFFFFu);  // clear: none
  Check(ValueOf(look, "--crescent-sidebar-middle") == "rgba(0, 0, 2, 0.753)", "see-through ends: " + ValueOf(look, "--crescent-sidebar-middle"));
  SetColour(&look, "sidebar_top", 0xFF102030u);
  SetColour(&look, "sidebar_bottom", 0xFF305070u);
  SetColour(&look, "sidebar_middle", 0);
  Check(MixThemeColor(0xFF102030u, 0xFF305070u, 50) == 0xFF203850u, "MixThemeColor agrees on opaque colours");
  Check(MixThemeColor(0xFF000001u, 0xFF000002u, 50) == 0xFF000002u, "MixThemeColor rounds an exact half up");
  SetColour(&look, "sidebar_top", 0xFF000001u);
  SetColour(&look, "sidebar_bottom", 0xFF000002u);
  Check(ValueOf(look, "--crescent-sidebar-middle") == "#000002", "the variable's middle rounds an exact half up too: " + ValueOf(look, "--crescent-sidebar-middle"));
  // Absent from the look altogether.
  ThemeCssLook bare;
  bare.look.colors.clear();
  Check(ValueOf(bare, "--crescent-sidebar-middle") == "rgba(0, 0, 0, 0.000)", "no colours at all: clear all round");
  // The same name twice: the last one is read.
  ThemeCssLook twice = DistinctLook();
  TokenValue again;
  again.name = "accent";
  again.color = 0xFF010203u;
  twice.look.colors.push_back(again);
  Check(ValueOf(twice, "--crescent-accent") == "#010203", "the last of a name wins");
  // A name that is not a token is not a variable.
  TokenValue stray;
  stray.name = "glow";
  stray.color = 0xFF0000FFu;
  twice.look.colors.push_back(stray);
  for (const ThemeVariable& variable : ThemeVariables(twice)) Check(variable.name != "--crescent-glow" && variable.name != "--crescent-seed", "glow and seed are not exported");
}

// The templates and the variables are written from the same look: an opaque colour reads the same in {{ crescent_<token> }}.
void TestSameValuesAsTemplates() {
  g_section = "templates";
  ThemeCssLook look = DistinctLook();
  look.look.name = "Harbor";
  SetColour(&look, "sidebar_middle", 0xFF0A0B0Cu);
  const TemplateColours colours = MakeTemplateColours(look.look, std::nullopt);
  for (const ThemeVariable& variable : ThemeVariables(look)) {
    if (!variable.value.starts_with("#") || variable.name.starts_with("--crescent-bar-")) continue;
    // Which token: the variable's name without the prefix, hyphens to underscores.
    std::string token(variable.name.substr(kThemeVariablePrefix.size()));
    std::replace(token.begin(), token.end(), '-', '_');
    const RenderedTemplate out = RenderTemplate("{{ crescent_" + token + " }}", colours);
    Check(out.ok && out.output == variable.value, std::string(variable.name) + ": the template gives " + out.output + ", the variable " + variable.value);
  }
}

// ---- the block ----

void TestBlock() {
  g_section = "block";
  const ThemeCssLook look = DistinctLook();
  const std::string css = ThemeVariablesCss(look);
  Check(css.starts_with(":root {\n") && css.ends_with(";\n}\n"), "a :root block");
  std::vector<std::string> lines;
  std::istringstream stream(css);
  std::string line;
  while (std::getline(stream, line)) lines.push_back(line);
  Check(lines.size() == kThemeVariables.size() + 2, "a line for each variable and the two of the block: " + std::to_string(lines.size()));
  const std::vector<ThemeVariable> variables = ThemeVariables(look);
  for (size_t i = 0; i < variables.size() && i + 1 < lines.size(); ++i) {
    Check(lines[i + 1] == "  " + std::string(variables[i].name) + ": " + variables[i].value + ";", "line " + std::to_string(i + 2) + " is " + lines[i + 1]);
  }
  Check(std::count(css.begin(), css.end(), '{') == 1 && std::count(css.begin(), css.end(), '}') == 1, "one block");
  Check(static_cast<size_t>(std::count(css.begin(), css.end(), ';')) == kThemeVariables.size(), "one semicolon for each variable");
  Check(css.find('\r') == std::string::npos && css.find('\0') == std::string::npos, "no CR and no NUL");
  Check(css.find("/*") == std::string::npos && css.find("@") == std::string::npos && css.find("url") == std::string::npos && css.find("<") == std::string::npos,
        "no comment, at-rule, url or tag");
}

// ---- text ----

// Reads a quoted CSS string as a stylesheet would: the characters between the quotes, with each \hex (and the one space that ends it) read. False where it does
// not hold exactly one string: a bare quote, a line end inside, a lone backslash, or text after the closing quote.
bool ReadCssString(const std::string& css, std::string* decoded) {
  decoded->clear();
  if (css.size() < 2 || css.front() != '"' || css.back() != '"') return false;
  for (size_t i = 1; i + 1 < css.size(); ++i) {
    const char c = css[i];
    if (c == '"' || c == '\n' || c == '\r' || c == '\f') return false;
    if (c != '\\') {
      decoded->push_back(c);
      continue;
    }
    size_t digits = 0;
    uint32_t code = 0;
    while (i + 1 + digits + 1 < css.size() && digits < 6 && std::string_view("0123456789abcdefABCDEF").find(css[i + 1 + digits]) != std::string_view::npos) {
      const char d = css[i + 1 + digits];
      code = code * 16 + static_cast<uint32_t>(d <= '9' ? d - '0' : (d | 0x20) - 'a' + 10);
      ++digits;
    }
    if (digits == 0) return false;
    i += digits;
    // The escape ends on one space, which belongs to it.
    if (i + 1 >= css.size() - 1 || css[i + 1] != ' ') return false;
    ++i;
    // Back to UTF-8, as the page would see the character.
    if (code < 0x80) {
      decoded->push_back(static_cast<char>(code));
    } else if (code < 0x800) {
      decoded->push_back(static_cast<char>(0xC0 | (code >> 6)));
      decoded->push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else if (code < 0x10000) {
      decoded->push_back(static_cast<char>(0xE0 | (code >> 12)));
      decoded->push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
      decoded->push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else {
      decoded->push_back(static_cast<char>(0xF0 | (code >> 18)));
      decoded->push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
      decoded->push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
      decoded->push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
  }
  return true;
}

// Whatever `text` is, the result is one quoted string with nothing in it that could end a declaration, end the block or start a rule.
void ExpectSafe(const std::string& text, const std::string& label) {
  const std::string css = ThemeCssString(text);
  std::string decoded;
  Check(ReadCssString(css, &decoded), label + ": one string token, got " + css);
  for (unsigned char c : css) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '-' || c == '_' || c == '.' || c == '"' ||
                    c == '\\';
    Check(ok, label + ": only letters, digits, space, - _ . the quotes and the backslash of an escape are written, got byte " + std::to_string(c));
    if (!ok) break;
  }
  Check(std::count(css.begin(), css.end(), '"') == 2, label + ": the two quotes are the only ones");
  ThemeCssLook look = DistinctLook();
  look.theme = text;
  const std::string block = ThemeVariablesCss(look);
  Check(std::count(block.begin(), block.end(), '{') == 1 && std::count(block.begin(), block.end(), '}') == 1 &&
            static_cast<size_t>(std::count(block.begin(), block.end(), ';')) == kThemeVariables.size() &&
            static_cast<size_t>(std::count(block.begin(), block.end(), '\n')) == kThemeVariables.size() + 2,
        label + ": the block is still one block of one declaration for each variable");
  // Every colour of this look is opaque, so there is no parenthesis in the block: no url( or expression( can be in it.
  Check(block.find("/*") == std::string::npos && block.find("*/") == std::string::npos && block.find("//") == std::string::npos &&
            block.find("</") == std::string::npos && block.find("<!") == std::string::npos && block.find('@') == std::string::npos &&
            block.find('(') == std::string::npos && block.find('<') == std::string::npos,
        label + ": nothing in it opens a comment, a tag, a rule or a function");
}

void TestStrings() {
  g_section = "string";
  Check(ThemeCssString("") == "\"\"", "empty");
  Check(ThemeCssString("prism") == "\"prism\"", "a plain word");
  Check(ThemeCssString("My theme-2_x.y") == "\"My theme-2_x.y\"", "letters, digits, a space and - _ . are kept");
  Check(ThemeCssString("a\"b") == "\"a\\22 b\"", "a quote is escaped: " + ThemeCssString("a\"b"));
  Check(ThemeCssString("a\\b") == "\"a\\5c b\"", "a backslash is escaped");
  Check(ThemeCssString("a;b") == "\"a\\3b b\"", "a semicolon is escaped");
  Check(ThemeCssString("a}b") == "\"a\\7d b\"", "a brace is escaped");
  Check(ThemeCssString("a\nb") == "\"a\\fffd b\"", "a line end is the replacement character: " + ThemeCssString("a\nb"));
  Check(ThemeCssString(std::string("a\0b", 3)) == "\"a\\fffd b\"", "NUL is the replacement character");
  Check(ThemeCssString("\xC3\xA9") == "\"\\e9 \"", "e acute: " + ThemeCssString("\xC3\xA9"));
  Check(ThemeCssString("\xF0\x9F\x8C\x99") == "\"\\1f319 \"", "an emoji: " + ThemeCssString("\xF0\x9F\x8C\x99"));
  Check(ThemeCssString("\xE2\x80\xA8") == "\"\\2028 \"", "the line separator is escaped");
  for (const char* invalid : {"\xFF", "\xC0\x80", "\xE0\x80\x80", "\xED\xA0\x80", "\xF4\x90\x80\x80", "\xC3", "\xE2\x80", "\x80", "\xF8\x88\x80\x80\x80"}) {
    const std::string css = ThemeCssString(std::string("a") + invalid + "b");
    Check(css.find("\\fffd ") != std::string::npos, "invalid UTF-8 is the replacement character: " + css);
    ExpectSafe(std::string("a") + invalid + "b", "invalid bytes");
  }
  // A truncated sequence at the very end reads nothing past the text.
  Check(ThemeCssString("\xF0\x9F\x8C") == "\"\\fffd \\fffd \\fffd \"", "a cut emoji is three replacement characters: " + ThemeCssString("\xF0\x9F\x8C"));
  // The limits are written in the manual and in pages that were built on them: they are pinned here, not only used.
  Check(kMaxThemeCssStringCharacters == 64 && kMaxThemeCssPixels == 64, "the limits are 64 characters and 64 pixels");
  // Cut at kMaxThemeCssStringCharacters characters, whole characters only.
  const std::string long_text(200, 'x');
  Check(ThemeCssString(long_text) == "\"" + std::string(kMaxThemeCssStringCharacters, 'x') + "\"", "a long name is cut");
  std::string many;
  for (size_t i = 0; i < 100; ++i) many += "\xC3\xA9";
  const std::string cut = ThemeCssString(many);
  Check(cut.size() == 2 + kMaxThemeCssStringCharacters * 4, "a long run of two-byte characters is cut at the limit, never inside one: " + std::to_string(cut.size()));
  // What is written reads back as what went in.
  for (const char* text : {"prism", "Harbor Night 2", "a\"b", "a\\b", "\xC3\xA9t\xC3\xA9", "\xF0\x9F\x8C\x99 moon", "x;y{z}", "/* c */", "</style>"}) {
    std::string decoded;
    Check(ReadCssString(ThemeCssString(text), &decoded) && decoded == text, std::string("round trip: ") + text);
  }
}

void TestHostile() {
  g_section = "hostile";
  const std::vector<std::string> hostile = {
      "prism\"; } body { display: none } /*",
      "prism\"; --crescent-accent: red; --x: \"",
      "\"}\n:root{--crescent-accent:red}\n/*",
      "</style><script>alert(1)</script>",
      "<!-- -->",
      "a\\\"; } @import url(http://example.com/x.css); .b { x: \"",
      "a\\\n b",
      "url(javascript:alert(1))",
      "expression(alert(1))",
      "a\r\nb\fc\vd",
      "\\",
      "\\22 ",
      "\\0",
      "}",
      "{",
      ";",
      "*/ x /*",
      "@media all { * { display: none } }",
      "\xE2\x80\xAE reversed \xE2\x80\xAC",
      "\xEF\xBB\xBF" "bom",
      std::string("nul\0then;}", 10),
      std::string(5000, '"'),
      std::string(5000, '\\'),
  };
  for (const std::string& text : hostile) ExpectSafe(text, "hostile \"" + text.substr(0, 24) + "\"");
  // A small pseudo-random run over every byte value and short lengths.
  uint32_t state = 12345;
  auto next = [&state]() {
    state = state * 1664525u + 1013904223u;
    return state >> 8;
  };
  for (size_t round = 0; round < 400; ++round) {
    std::string text;
    const size_t length = next() % 90;
    for (size_t i = 0; i < length; ++i) text.push_back(static_cast<char>(next() & 0xFF));
    ExpectSafe(text, "random text " + std::to_string(round));
  }
  // Nothing but the theme's name is text: the other variables hold a fixed shape whatever the look says.
  ThemeCssLook look = DistinctLook();
  look.theme = hostile[0];
  look.look.name = "Name\"; } /*";  // a display name is not sent at all
  look.panel_radius = 2147483647;
  look.content_inset = -1;
  for (const ThemeVariable& variable : ThemeVariables(look)) {
    if (variable.name == "--crescent-theme") continue;
    bool shape = !variable.value.empty();
    for (char c : variable.value) shape = shape && std::string_view("#0123456789abcdefrgba(), .pxdarklit").find(c) != std::string_view::npos;
    Check(shape, std::string(variable.name) + ": holds a colour, a size or a keyword and nothing else: " + variable.value);
  }
  Check(ThemeVariablesCss(look).find("Name") == std::string::npos, "a theme's display name never reaches the block");
}

// ---- the manual ----

void TestManual(const std::string& path) {
  g_section = "manual";
  const std::string manual = ReadText(path);
  Check(!manual.empty(), "the manual's theme page is there");
  for (const ThemeVariableSpec& spec : kThemeVariables) Check(manual.find("`" + std::string(spec.name) + "`") != std::string::npos, std::string(spec.name) + ": named on the manual's theme page");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) {
    std::fprintf(stderr, "usage: %s <theme_css_names.lock> <docs/manual/themes.md>\n", argv[0]);
    return 2;
  }
  TestTable();
  TestTokensCovered();
  TestLock(argv[1]);
  TestEveryVariable();
  TestLightAndDark();
  TestColourText();
  TestSizes();
  TestMiddle();
  TestSameValuesAsTemplates();
  TestBlock();
  TestStrings();
  TestHostile();
  TestManual(argv[2]);
  if (g_failures != 0) {
    std::fprintf(stderr, "%d of %d checks failed\n", g_failures, g_checks);
    return 1;
  }
  std::printf("%d checks passed\n", g_checks);
  return 0;
}
