// Copyright 2026 Crescent Authors. MIT License.
// Tests for theme folders (theme_files.h): every key of crescent.toml and its limits, colours, ids, unsafe text, unknown keys, [tokens] names and kinds,
// colors.toml and Omarchy's filling in of missing colours, which of a person's folders are read, base inheritance, and the status list. The arguments are the
// shipped themes folder, every file of which has to read without a warning, chromium/crescent/themes.h, whose ThemeTokens fields the token names have to match,
// chromium/crescent/BUILD.gn, which must ship them, and docs/manual/themes.md, whose list of tokens has to be the real one.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "native/core/config/loader.h"
#include "native/core/config/theme_files.h"
#include "native/core/config/theme_palette.h"
#include "native/core/config/theme_save.h"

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

bool Has(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }

bool Warned(const std::vector<std::string>& warnings, std::string_view part) {
  return std::any_of(warnings.begin(), warnings.end(), [&](const std::string& line) { return Has(line, part); });
}

std::string ReadText(const std::filesystem::path& path) {
  std::ifstream stream(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

// The file loads, with exactly one warning, which holds `part`.
ThemeFile OneWarning(const std::string& text, std::string_view part) {
  const ThemeFile file = ReadThemeFile(text);
  Check(file.ok, "loads: " + text);
  Check(file.warnings.size() == 1 && Has(file.warnings.front(), part),
        "warns \"" + std::string(part) + "\" once for: " + text + (file.warnings.empty() ? std::string() : " got: " + file.warnings.front()));
  return file;
}

ThemeFile Clean(const std::string& text) {
  const ThemeFile file = ReadThemeFile(text);
  Check(file.ok && file.warnings.empty(), "no warning for: " + text + (file.warnings.empty() ? file.error : file.warnings.front()));
  return file;
}

void TestIdsAndColours() {
  g_section = "ids and colours";
  for (const char* id : {"a", "7", "afterglow", "my-theme-2", "a-", "abcdefghijklmnopqrstuvwxyz012345"}) Check(IsThemeId(id), std::string("id: ") + id);
  for (const char* id : {"", "-a", "A", "a_b", "a.b", "a b", "../a", "a/b", "é", "abcdefghijklmnopqrstuvwxyz0123456"}) {
    Check(!IsThemeId(id), std::string("not an id: ") + id);
  }
  Check(ParseThemeColor("#D6E5C6") == 0xFFD6E5C6u, "#rrggbb is opaque");
  Check(ParseThemeColor("#d6e5c6") == 0xFFD6E5C6u, "either case");
  Check(ParseThemeColor("#11223380") == 0x80112233u, "#rrggbbaa puts the alpha first");
  Check(ParseThemeColor("#00000000") == 0x00000000u, "fully clear");
  for (const char* bad : {"", "#", "#fff", "#fffff", "#fffffff", "#fffffffff", "ffffff", "#gggggg", "#ff ff f", "0xffffff", "red", "rgb(1,2,3)"}) {
    Check(!ParseThemeColor(bad).has_value(), std::string("not a colour: ") + bad);
  }
}

void TestEveryKey() {
  g_section = "keys";
  const ThemeFile file = Clean(R"(name = "Harbor"
summary = "A quiet port"
rules = "afterglow"
shade_label = "Water"
scheme = "dark"
texture = "dots"
grain = 0
glow = 100
[shades.storm]
name = "Storm"
primary = "#5F7894"
secondary = "#2B3A4C"
tertiary = "#8AA6C1"
accent = "#5B8FD6"
[shades.calm]
primary = "#112233ff"
secondary = "#556677"
accent = "#778899"
)");
  Check(file.name == "Harbor" && file.summary == "A quiet port" && file.rules == "afterglow" && file.shade_label == "Water", "the texts");
  Check(file.scheme == "dark" && file.texture == "dots" && file.grain == 0 && file.glow == 100, "the defaults");
  Check(file.shades.size() == 2 && file.shades[0].id == "storm" && file.shades[1].id == "calm", "shades keep the file's order");
  Check(file.shades.size() == 2 && file.shades[0].name == "Storm" && file.shades[0].tertiary == 0xFF8AA6C1u && file.shades[0].accent == 0xFF5B8FD6u, "a shade's colours");
  Check(file.shades.size() == 2 && file.shades[1].name == "calm" && file.shades[1].primary == 0xFF112233u && !file.shades[1].tertiary, "a shade with no name takes its id");
  const ThemeFile empty = Clean("");
  Check(empty.name.empty() && empty.rules.empty() && !empty.grain && !empty.glow && empty.shades.empty() && empty.scheme.empty(), "an empty file says nothing");
}

void TestValidation() {
  g_section = "validation";
  Check(OneWarning("name = 3\n", "name must be text").name.empty(), "a number is no name");
  OneWarning("name = \"  \"\n", "name is empty");
  OneWarning("name = \"" + std::string(41, 'a') + "\"\n", "longer than 40 bytes");
  Check(Clean("name = \"" + std::string(40, 'a') + "\"\n").name.size() == 40, "40 bytes is allowed");
  OneWarning("summary = \"" + std::string(121, 'a') + "\"\n", "longer than 120 bytes");
  Clean("summary = \"" + std::string(120, 'a') + "\"\n");
  OneWarning("shade_label = \"" + std::string(41, 'a') + "\"\n", "longer than 40 bytes");
  Clean("name = \"Café ☕ 日本\"\n");
  // C0, DEL, C1, line separators, bidirectional marks and controls.
  for (const char* escape : {"\\n", "\\t", "\\u0000", "\\u001B", "\\u007F", "\\u0085", "\\u009F", "\\u061C", "\\u200E", "\\u200F", "\\u2028", "\\u2029",
                             "\\u202A", "\\u202E", "\\u2066", "\\u2069"}) {
    const ThemeFile file = OneWarning("name = \"a" + std::string(escape) + "b\"\n", "control, text-direction or invisible");
    Check(file.name.empty(), std::string("refused: ") + escape);
  }
  // Characters that show nothing, each one, in every kind of text.
  std::vector<uint32_t> invisible = {0x00AD, 0x200B, 0x200C, 0x200D, 0x200E, 0x200F, 0x2060, 0x2061, 0x2062, 0x2063, 0x2064, 0xFEFF};
  for (uint32_t tag = 0xE0000; tag <= 0xE007F; ++tag) invisible.push_back(tag);
  const auto escaped = [](uint32_t cp) {
    char text[16];
    std::snprintf(text, sizeof(text), "\\U%08X", static_cast<unsigned>(cp));
    return std::string(text);
  };
  for (uint32_t cp : invisible) {
    const std::string value = " = \"a" + escaped(cp) + "b\"\n";
    const std::string what = "refused: " + escaped(cp);
    Check(OneWarning("name" + value, "invisible").name.empty(), what + " in a name");
    Check(OneWarning("summary" + value, "invisible").summary.empty(), what + " in a summary");
    Check(OneWarning("shade_label" + value, "invisible").shade_label.empty(), what + " in a shade label");
    Check(OneWarning("rules = \"lumen\"\n[shades.a]\nprimary = \"#111111\"\nname" + value, "invisible").shades.front().name == "a", what + " in a shade's name");
  }
  // Their neighbours are ordinary characters.
  for (uint32_t cp : {0x00ACu, 0x00AEu, 0x200Au, 0x2010u, 0x2027u, 0x205Fu, 0xFEFEu, 0xDFFFFu, 0xE0080u}) {
    Check(!Clean("name = \"a" + escaped(cp) + "b\"\n").name.empty(), "allowed: " + escaped(cp));
  }
  OneWarning("rules = \"neon\"\n", "rules can't be \"neon\"");
  OneWarning("rules = 1\n", "rules must be a word");
  OneWarning("scheme = \"dusk\"\n", "use auto, light or dark");
  OneWarning("texture = \"waves\"\n", "use theme, smooth, facets, dots or ripples");
  Check(OneWarning("grain = 101\n", "using 100").grain == 100, "grain is held to 100");
  Check(OneWarning("glow = -5\n", "using 0").glow == 0, "glow is held to 0");
  Check(OneWarning("grain = 9223372036854775807\n", "using 100").grain == 100, "a huge number is held too");
  Check(!OneWarning("grain = 5.5\n", "whole number").grain, "a fraction is not a number here");
  Check(!OneWarning("glow = \"60\"\n", "whole number").glow, "text is not a number");
  Check(Clean("base = \"afterglow\"\n").base == "afterglow", "base names a theme");
  Check(Clean("default_shade = \"dusk\"\n").default_shade == "dusk", "default_shade names a shade");
  Check(!OneWarning("base = \"My Theme\"\n", "base must be a theme's folder name").base_error.empty(), "a base that is no folder name");
  Check(!OneWarning("base = 3\n", "base must be a theme's folder name").base_error.empty(), "nor a number");
  OneWarning("default_shade = 3\n", "default_shade must be a shade's id");
  Check(!ReadThemeFile("rules = \"neon\"\n").rules_error.empty(), "wrong rules are kept as an error too");
  OneWarning("[shades.a]\nprimary = \"#111111\"\n[shades.b]\n", "no primary colour");
  Check(ReadThemeFile("[shades.a]\nprimary = \"#111111\"\n", "afterglow").shades.empty(), "the base's rules decide what a shade needs");
  Check(ReadThemeFile("rules = \"lumen\"\n[shades.a]\nprimary = \"#111111\"\n", "afterglow").shades.size() == 1, "the file's own rules win");
  OneWarning("colour = \"red\"\n", "unknown key \"colour\"");
  OneWarning("gradient = { angle = 180 }\n", "unknown key \"gradient\"");
  const ThemeFile odd = ReadThemeFile("\"a\\u202Eb\\nc\" = 1\n");
  Check(odd.warnings.size() == 1 && !Has(odd.warnings.front(), "\xE2\x80\xAE") && !Has(odd.warnings.front(), "\n"), "a warning never carries unsafe characters");
}

void TestShades() {
  g_section = "shades";
  const std::string colours = "primary = \"#111111\"\nsecondary = \"#222222\"\naccent = \"#333333\"\n";
  OneWarning("shades = 3\n", "shades must be tables");
  OneWarning("[shades]\nsage = 3\n", "shades.sage must be a table");
  Check(OneWarning("[shades.Sage]\n" + colours, "an id is up to 32").shades.empty(), "a bad id is left out");
  OneWarning("[shades.\"" + std::string(33, 'a') + "\"]\n" + colours, "an id is up to 32");
  OneWarning("[shades.a]\n" + colours + "hue = 1\n", "unknown key \"hue\"");
  Check(OneWarning("[shades.a]\n" + colours + "name = \"x\\ny\"\n", "shades.a.name has a control").shades.front().name == "a", "a refused shade name falls back to the id");
  const ThemeFile bad = ReadThemeFile("[shades.a]\nprimary = \"blue\"\n[shades.b]\nprimary = \"#010203\"\n");
  Check(bad.shades.size() == 1 && bad.shades.front().id == "b" && Warned(bad.warnings, "shades.a.primary must be an opaque colour") && Warned(bad.warnings, "shades.a is left out"),
        "a shade with a bad colour is left out, the others stay");
  Check(bad.warnings.size() == 2, "the colour and the shade, each said once");
  // A shade's colours are opaque, the ones a rule set can do without as well.
  for (const char* key : {"primary", "secondary", "tertiary", "accent"}) {
    for (const char* value : {"\"#11223380\"", "\"#11223300\"", "\"#112233fe\"", "\"#123\"", "\"red\"", "5"}) {
      std::string shade = "[shades.a]\n";
      for (const char* other : {"primary", "secondary", "tertiary", "accent"}) shade += std::string(other) + " = " + (std::string(other) == key ? value : "\"#445566\"") + "\n";
      const ThemeFile file = ReadThemeFile(shade);
      Check(file.ok && file.shades.empty() && file.warnings.size() == 2 && Has(file.warnings[0], std::string("shades.a.") + key + " must be an opaque colour") &&
                file.warnings[1] == "shades.a is left out",
            std::string("the shade is dropped for ") + key + " = " + value);
    }
  }
  const ThemeFile opaque = Clean("[shades.a]\nprimary = \"#445566ff\"\nsecondary = \"#445566FF\"\ntertiary = \"#445566\"\naccent = \"#778899ff\"\n");
  Check(opaque.shades.size() == 1 && opaque.shades[0].primary == 0xFF445566u && opaque.shades[0].secondary == 0xFF445566u && opaque.shades[0].accent == 0xFF778899u,
        "ff is opaque");
  // What each rule set needs.
  OneWarning("rules = \"afterglow\"\n[shades.a]\nprimary = \"#111111\"\naccent = \"#333333\"\n", "no secondary colour");
  OneWarning("rules = \"afterglow\"\n[shades.a]\nprimary = \"#111111\"\nsecondary = \"#333333\"\n", "no accent colour");
  OneWarning("rules = \"meridian\"\n[shades.a]\nprimary = \"#111111\"\n", "no accent colour");
  OneWarning("rules = \"lumen\"\n[shades.a]\naccent = \"#111111\"\n", "no primary colour");
  Clean("rules = \"lumen\"\n[shades.a]\nprimary = \"#111111\"\n");
  Clean("rules = \"eclipse\"\n[shades.a]\nprimary = \"#111111\"\n");
  Clean("rules = \"meridian\"\n[shades.a]\nprimary = \"#111111\"\naccent = \"#222222\"\n");
  Check(OneWarning("rules = \"prism\"\n[shades.a]\n" + colours, "Prism has a colour mode").shades.empty(), "Prism has no shades");
  std::string many;
  for (int i = 0; i < 33; ++i) many += "[shades.s" + std::to_string(i) + "]\nprimary = \"#111111\"\n";
  Check(OneWarning(many, "only the first 32 shades").shades.size() == 32, "32 shades at most");
}

void TestLimits() {
  g_section = "limits";
  const std::string big = "name = \"A\"\n#" + std::string(kMaxThemeFileBytes, 'x') + "\n";
  const ThemeFile large = ReadThemeFile(big);
  Check(!large.ok && Has(large.error, "64 KiB"), "a file over 64 KiB is not loaded");
  const std::string just = "#" + std::string(kMaxThemeFileBytes - 2, 'x') + "\n";
  Check(just.size() == kMaxThemeFileBytes && ReadThemeFile(just).ok, "exactly 64 KiB loads");
  const ThemeFile broken = ReadThemeFile("name = \"A\"\nrules = \n");
  Check(!broken.ok && Has(broken.error, "line 2") && broken.name.empty(), "a file that does not parse is not loaded at all");
  std::string noisy;
  for (int i = 0; i < 30; ++i) noisy += "k" + std::to_string(i) + " = 1\n";
  const ThemeFile many = ReadThemeFile(noisy);
  Check(many.warnings.size() == kMaxThemeWarnings && many.more_warnings == 10, "warnings are capped and counted");
}

void TestTokens() {
  g_section = "tokens";
  std::string all = "[tokens]\n";
  size_t settable = 0;
  for (const TokenSpec& spec : ThemeTokenSpecs()) {
    if (spec.space_owned) continue;
    ++settable;
    all += std::string(spec.name) + " = ";
    switch (spec.kind) {
      case TokenKind::kColor: all += "\"#102030\"\n"; break;
      case TokenKind::kNumber: all += std::to_string(spec.maximum) + "\n"; break;
      case TokenKind::kBool: all += "true\n"; break;
      case TokenKind::kWord: all += "\"" + std::string(spec.words.substr(0, spec.words.find(' '))) + "\"\n"; break;
      case TokenKind::kDecimal: all += DecimalTokenText(spec.maximum) + "\n"; break;
      case TokenKind::kColors: all += "[\"#102030\", \"#40506080\"]\n"; break;
    }
  }
  Check(Clean(all).tokens.size() == settable, "every other token can be set");
  // What a Space's texture, grain and glow controls carry is refused, in each table.
  std::set<std::string> refused;
  for (const TokenSpec& spec : ThemeTokenSpecs()) {
    if (spec.space_owned) refused.insert(std::string(spec.name));
  }
  Check(refused == std::set<std::string>({"sidebar_fill", "texture", "glow", "grain_alpha"}), "the four fields a Space owns");
  for (const char* table : {"tokens", "tokens.dark", "tokens.light"}) {
    for (const char* line : {"sidebar_fill = \"facets\"", "texture = \"dots\"", "glow = \"#102030\"", "grain_alpha = 3"}) {
      const ThemeFile file = OneWarning(std::string("[") + table + "]\n" + line + "\n", "a Space's own controls set it");
      Check(file.tokens.empty() && file.dark_tokens.empty() && file.light_tokens.empty(), std::string("refused: ") + table + " " + line);
    }
  }
  const ThemeFile split = Clean("[tokens]\ncontent_radius = 8\n[tokens.dark]\npanel_radius = 12\ntoolbar_style = \"hidden\"\n[tokens.light]\npanel = \"#ffffffcc\"\npanel_hairline = false\n");
  Check(split.tokens.size() == 1 && split.tokens[0].number == 8, "[tokens]");
  Check(split.dark_tokens.size() == 2 && split.dark_tokens[0].name == "panel_radius" && split.dark_tokens[1].word == "hidden", "[tokens.dark]");
  Check(split.light_tokens.size() == 2 && split.light_tokens[0].color == 0xCCFFFFFFu && !split.light_tokens[1].flag, "[tokens.light]");
  OneWarning("tokens = 1\n", "tokens must be a table");
  OneWarning("[tokens]\ndark = 1\n", "tokens.dark must be a table");
  for (const char* name : {"theme", "dark_mode", "increase_contrast", "nope", "sidebar_Top"}) {
    Check(OneWarning(std::string("[tokens]\n") + name + " = 1\n", "there is no token").tokens.empty(), std::string("not a token: ") + name);
  }
  OneWarning("[tokens.light]\nnope = 1\n", "tokens.light: there is no token");
  OneWarning("[tokens]\ntext = 5\n", "tokens.text must be a colour");
  OneWarning("[tokens]\ntext = \"white\"\n", "tokens.text must be a colour");
  OneWarning("[tokens]\npanel_radius = \"12\"\n", "whole number");
  OneWarning("[tokens]\npanel_hairline = 1\n", "true or false");
  OneWarning("[tokens]\ntoolbar_style = \"none\"\n", "standard title hidden");
  OneWarning("[tokens]\nseed_variant = \"tonal spot\"\n", "tonal_spot neutral");
  Check(OneWarning("[tokens]\npanel_radius = 999\n", "using 32").tokens.front().number == 32, "a token number is clamped");
  Check(OneWarning("[tokens.dark]\ncontent_inset = -1\n", "using 0").dark_tokens.front().number == 0, "from below too");
}

// The command bar's edge: each key good, outside its limits and of the wrong kind.
void TestBarTokens() {
  g_section = "bar tokens";
  const ThemeFile good = Clean(
      "[tokens]\nbar_outline = \"#9db4ffcc\"\nbar_outline_width = 1.25\nbar_line = \"colors\"\nbar_line_colors = [\"#ff7a45\", \"#7b5cff80\", \"#2ec4b6\"]\n"
      "bar_line_width = 2\nbar_line_edge = \"all\"\nbar_radius = 20\nbar_selection = \"edge\"\n");
  Check(good.tokens.size() == 8, "all eight");
  auto token = [&good](std::string_view name) {
    for (const TokenValue& value : good.tokens) {
      if (value.name == name) return value;
    }
    return TokenValue();
  };
  Check(token("bar_outline").color == 0xCC9DB4FFu && token("bar_outline").kind == TokenKind::kColor, "the outline may be see-through");
  Check(token("bar_outline_width").number == 125 && token("bar_outline_width").kind == TokenKind::kDecimal, "a width with a fraction, in hundredths");
  Check(token("bar_line_width").number == 200, "a width written as a whole number");
  Check(token("bar_line").word == "colors" && token("bar_line_edge").word == "all" && token("bar_selection").word == "edge", "the words");
  Check(token("bar_line_colors").kind == TokenKind::kColors && token("bar_line_colors").colors == std::vector<uint32_t>{0xFFFF7A45u, 0x807B5CFFu, 0xFF2EC4B6u},
        "the colours, in their order");
  Check(token("bar_radius").number == 20, "the radius");
  for (const char* word : {"spectrum", "accent", "colors", "none"}) Clean(std::string("[tokens]\nbar_line = \"") + word + "\"\n");
  for (const char* word : {"top", "all"}) Clean(std::string("[tokens]\nbar_line_edge = \"") + word + "\"\n");
  for (const char* word : {"fill", "edge"}) Clean(std::string("[tokens]\nbar_selection = \"") + word + "\"\n");
  Check(Clean("[tokens]\nbar_line_colors = [\"#010203\"]\n").tokens.front().colors.size() == 1, "one colour is enough");
  // The ends of the ranges are in them.
  for (const char* line : {"bar_outline_width = 0", "bar_outline_width = 3.0", "bar_line_width = 0.5", "bar_line_width = 4", "bar_radius = 0", "bar_radius = 32"}) {
    Clean(std::string("[tokens]\n") + line + "\n");
  }
  // Outside: held to the nearest end, said once.
  struct Held {
    const char* line;
    const char* says;
    int number;
  };
  for (const Held& held : {Held{"bar_outline_width = 3.01", "outside 0 to 3; using 3", 300}, Held{"bar_outline_width = -1", "outside 0 to 3; using 0", 0},
                           Held{"bar_line_width = 0.49", "outside 0.5 to 4; using 0.5", 50}, Held{"bar_line_width = 9", "outside 0.5 to 4; using 4", 400},
                           Held{"bar_line_width = inf", "using 4", 400}, Held{"bar_line_width = -inf", "using 0.5", 50},
                           Held{"bar_line_width = 9223372036854775807", "using 4", 400}, Held{"bar_radius = 33", "using 32", 32}}) {
    const ThemeFile file = OneWarning(std::string("[tokens]\n") + held.line + "\n", held.says);
    Check(file.tokens.size() == 1 && file.tokens.front().number == held.number, std::string("held: ") + held.line);
  }
  // The wrong kind: left out, said once.
  struct Refused {
    const char* line;
    const char* says;
  };
  for (const Refused& refused :
       {Refused{"bar_outline = 3", "must be a colour"}, Refused{"bar_outline = \"accent\"", "must be a colour"}, Refused{"bar_outline_width = \"1\"", "a number from 0 to 3"},
        Refused{"bar_outline_width = nan", "a number from 0 to 3"}, Refused{"bar_outline_width = true", "a number from 0 to 3"}, Refused{"bar_line = \"rainbow\"", "spectrum accent colors none"},
        Refused{"bar_line = \"\"", "one of"}, Refused{"bar_line = false", "one of"}, Refused{"bar_line_colors = \"#010203\"", "a list of 1 to 3 colours"},
        Refused{"bar_line_colors = []", "a list of 1 to 3 colours"}, Refused{"bar_line_colors = [\"#010203\", \"red\"]", "a list of 1 to 3 colours"},
        Refused{"bar_line_colors = [1]", "a list of 1 to 3 colours"},
        Refused{"bar_line_colors = [\"#010203\", \"#010203\", \"#010203\", \"#010203\"]", "a list of 1 to 3 colours"}, Refused{"bar_line_width = [1]", "a number from 0.5 to 4"},
        Refused{"bar_line_edge = \"bottom\"", "top all"}, Refused{"bar_radius = 8.5", "whole number"}, Refused{"bar_selection = 2", "fill edge"}}) {
    Check(OneWarning(std::string("[tokens.dark]\n") + refused.line + "\n", refused.says).dark_tokens.empty(), std::string("left out: ") + refused.line);
  }
  // panel_hairline and bar_line are two keys: the reader keeps both, and the browser lets a written bar_line win.
  Check(Clean("[tokens]\npanel_hairline = false\nbar_line = \"accent\"\n").tokens.size() == 2, "panel_hairline beside bar_line");
  Check(DecimalTokenText(150) == "1.5" && DecimalTokenText(100) == "1" && DecimalTokenText(0) == "0" && DecimalTokenText(5) == "0.05" && DecimalTokenText(125) == "1.25",
        "a decimal as a file writes it");
  Check(IsColourToken(TokenKind::kColor) && IsColourToken(TokenKind::kColors) && !IsColourToken(TokenKind::kDecimal) && !IsColourToken(TokenKind::kWord), "which kinds hold colours");
}

// The token names are the fields of ThemeTokens, but for the ones the browser decides itself.
void TestTokenNames(const std::filesystem::path& themes_h) {
  g_section = "token names";
  const std::string source = ReadText(themes_h);
  const size_t start = source.find("struct ThemeTokens {");
  const size_t comparison = source.find("bool operator==(const ThemeTokens&)", start);
  Check(start != std::string::npos && comparison != std::string::npos, "ThemeTokens is in themes.h");
  if (start == std::string::npos || comparison == std::string::npos) return;
  const size_t end = source.rfind('\n', comparison);  // the fields end where the comparison's line starts
  std::set<std::string> fields;
  std::vector<std::string> order;
  size_t pos = source.find('\n', start) + 1;
  while (pos < end) {
    size_t line_end = source.find('\n', pos);
    std::string line = source.substr(pos, line_end - pos);
    pos = line_end + 1;
    line = line.substr(0, line.find("//"));
    const size_t first = line.find_first_not_of(' ');
    if (first == std::string::npos) continue;
    line = line.substr(first, line.rfind(';') == std::string::npos ? 0 : line.rfind(';') - first);
    const size_t space = line.find(' ');
    if (space == std::string::npos) continue;
    // "Type name = value" or "Type a = 0, b = 0".
    std::string rest = line.substr(space + 1);
    for (size_t at = 0; at < rest.size();) {
      size_t comma = rest.find(',', at);
      if (comma == std::string::npos) comma = rest.size();
      std::string name = rest.substr(at, comma - at);
      name = name.substr(0, name.find('='));
      name.erase(std::remove(name.begin(), name.end(), ' '), name.end());
      if (!name.empty() && fields.insert(name).second) order.push_back(name);
      at = comma + 1;
    }
  }
  std::vector<std::string> expected;
  for (const std::string& name : order) {
    if (name != "theme" && name != "dark" && name != "increase_contrast" && name != "bar_outline_from" && name != "bar_outline_chosen") expected.push_back(name);
  }
  std::vector<std::string> actual;
  for (const TokenSpec& spec : ThemeTokenSpecs()) actual.emplace_back(spec.name);
  Check(expected.size() > 30, "the struct was read");
  Check(actual == expected, "ThemeTokenSpecs names ThemeTokens' fields, in order");
  if (actual != expected) {
    for (const std::string& name : expected) {
      if (!FindThemeToken(name)) std::fprintf(stderr, "    missing: %s\n", name.c_str());
    }
    for (const std::string& name : actual) {
      if (std::find(expected.begin(), expected.end(), name) == expected.end()) std::fprintf(stderr, "    extra: %s\n", name.c_str());
    }
  }
}

void TestPalette() {
  g_section = "palette";
  const ThemePalette full = ReadPalette(R"toml(mode = "dark"
accent = "#7aa2f7"
selection = "#292e42"
muted = "#414868"
splash_accent = "#a8cd76"
hyprland_active_border = "rgb(1,2,3)"
background = "#1a1b26"
foreground = "#a9b1d6"
red = "#f7768e"
)toml");
  Check(full.ok && full.warnings.empty() && !full.light, "Omarchy's own keys; other apps' keys are ignored without a word");
  Check(full.color("accent") == 0xFF7AA2F7u && full.color("background") == 0xFF1A1B26u && !full.color("splash_accent"), "only the pinned keys are kept");
  Check(full.color("dark_background") == MixThemeColor(0xFF1A1B26u, 0xFF000000u, 25), "dark_background: background 25% toward black");
  Check(full.color("darker_background") == MixThemeColor(0xFF1A1B26u, 0xFF000000u, 50), "darker_background: 50% toward black");
  Check(full.color("lighter_background") == full.color("background"), "lighter_background: color0, which is the background");
  Check(full.color("bright_red") == MixThemeColor(0xFFF7768Eu, 0xFFFFFFFFu, 20), "bright_red: 20% toward white");
  Check(!full.color("bright_blue") && !full.color("blue"), "nothing to make blue from stays absent");
  Check(full.color("bright_foreground") == full.color("foreground") && full.color("cursor") == full.color("foreground"), "foreground fills the bright one and the cursor");
  Check(full.color("selection_background") == 0xFF292E42u && full.color("color1") == 0xFFF7768Eu && full.color("color8") == 0xFF414868u && full.color("bg") == full.color("background"),
        "the older names follow");
  // Mixing rounds each channel as Omarchy does.
  Check(MixThemeColor(0xFF1A1B26u, 0xFF000000u, 25) == 0xFF14141Du, "25% of 1a1b26 to black");
  Check(MixThemeColor(0xFF000000u, 0xFFFFFFFFu, 50) == 0xFF808080u, "half way rounds up");
  Check(MixThemeColor(0x00102030u, 0xFFFFFFFFu, 0) == 0xFF102030u && MixThemeColor(0xFF102030u, 0xFFFFFFFFu, 200) == 0xFFFFFFFFu, "percent is held to 0..100, opaque");
  // A terminal palette alone.
  std::string ansi = "cursor = \"#123456\"\nselection_foreground = \"#000001\"\nselection_background = \"#000002\"\n";
  for (int i = 0; i < 16; ++i) {
    char line[32];
    std::snprintf(line, sizeof(line), "color%d = \"#%02x%02x%02x\"\n", i, 16 + i, 32 + i, 48 + i);
    ansi += line;
  }
  const ThemePalette old = ReadPalette(ansi);
  Check(old.ok && old.warnings.empty(), "color0 to color15 are read");
  Check(old.color("background") == 0xFF102030u && old.color("foreground") == 0xFF172737u, "color0 and color7 are background and foreground");
  Check(old.color("red") == 0xFF112131u && old.color("blue") == old.color("accent") && old.color("accent") == 0xFF142434u, "the hues, and blue is the accent");
  Check(old.color("magenta") == 0xFF152535u && old.color("bright_foreground") == 0xFF1F2F3Fu && old.color("muted") == 0xFF182838u, "the rest of the ramp");
  Check(old.color("cursor") == old.color("bright_foreground"), "as Omarchy does, the written cursor gives way to the bright foreground");
  Check(old.color("selection") == 0xFF000002u && old.color("selection_foreground") == 0xFF000001u, "the written selection stays");
  Check(old.color("orange") == old.color("yellow") && old.color("brown") == MixThemeColor(*old.color("orange"), 0xFF000000u, 50), "orange and brown");
  // Older short names.
  const ThemePalette short_names = ReadPalette("bg = \"#101010\"\nfg = \"#f0f0f0\"\ndark_bg = \"#050505\"\npurple = \"#800080\"\n");
  Check(short_names.color("background") == 0xFF101010u && short_names.color("foreground") == 0xFFF0F0F0u && short_names.color("dark_background") == 0xFF050505u &&
            short_names.color("magenta") == 0xFF800080u,
        "bg, fg, dark_bg and purple");
  // Light or dark.
  Check(ReadPalette("mode = \"light\"\nbackground = \"#000000\"\nforeground = \"#ffffff\"\n").light, "mode wins");
  Check(ReadPalette("theme_type = \"light\"\nbackground = \"#000000\"\nforeground = \"#ffffff\"\n").light, "theme_type is the older word");
  Check(ReadPalette("background = \"#000000\"\nforeground = \"#ffffff\"\n", true).light, "a light.mode file");
  Check(ReadPalette("background = \"#eff1f5\"\nforeground = \"#4c4f69\"\n").light, "a pale background is light");
  Check(!ReadPalette("background = \"#7f7f80\"\nforeground = \"#ffffff\"\n").light, "382 is dark");
  Check(ReadPalette("background = \"#80807f\"\nforeground = \"#ffffff\"\n").light, "383 is light");
  const ThemePalette wrong = ReadPalette("mode = \"dim\"\nbackground = \"black\"\nforeground = 3\n");
  Check(wrong.ok && !wrong.light && Warned(wrong.warnings, "mode must be") && Warned(wrong.warnings, "background must be a colour") &&
            Warned(wrong.warnings, "foreground must be a colour") && Warned(wrong.warnings, "no background") && Warned(wrong.warnings, "no foreground"),
        "bad values warn and are left out");
  Check(!wrong.color("background") && !wrong.color("dark_background"), "nothing is mixed from what is not there");
  Check(!ReadPalette("a = \n").ok, "a palette that does not parse is not loaded");
  Check(!ReadPalette("#" + std::string(kMaxThemeFileBytes, 'x')).ok, "nor one over 64 KiB");
}

// A theme folder for ResolveUserThemes.
ThemeSource Folder(const std::string& id, const std::string& text) { return {id, text, std::string()}; }

std::map<std::string, ThemeFile, std::less<>> Shipped(const std::filesystem::path& folder) {
  std::map<std::string, ThemeFile, std::less<>> shipped;
  for (const char* id : {"prism", "afterglow", "lumen", "eclipse", "meridian"}) shipped[id] = ReadThemeFile(ReadText(folder / id / kThemeFileName));
  return shipped;
}

std::vector<std::string> ShadeIds(const ThemeFile& file) {
  std::vector<std::string> ids;
  for (const ThemeShade& shade : file.shades) ids.push_back(shade.id);
  return ids;
}

const TokenValue* Token(const std::vector<TokenValue>& tokens, std::string_view name) {
  for (const TokenValue& token : tokens) {
    if (token.name == name) return &token;
  }
  return nullptr;
}

void TestBase(const std::filesystem::path& folder) {
  g_section = "base";
  const auto shipped = Shipped(folder);
  const auto one = [&](const std::string& text) { return ResolveUserThemes({Folder("mine", text)}, shipped).front(); };

  // One new shade on Afterglow: everything else is Afterglow's.
  UserThemeResult mine = one("name = \"Mine\"\nbase = \"afterglow\"\n[shades.storm]\nprimary = \"#5F7894\"\nsecondary = \"#2B3A4C\"\naccent = \"#5B8FD6\"\n");
  const ThemeFile& glow = shipped.at("afterglow");
  Check(mine.status.error.empty() && mine.status.warnings.empty(), "loads cleanly: " + mine.status.error);
  Check(mine.status.user && mine.status.id == "mine" && mine.status.name == "Mine" && mine.status.base == std::vector<std::string>{"afterglow"}, "its status");
  Check(mine.theme.name == "Mine" && mine.theme.summary.empty(), "name is its own and the base's summary is not taken");
  Check(mine.theme.rules == "afterglow" && mine.theme.shade_label == glow.shade_label && mine.theme.scheme == glow.scheme && mine.theme.texture == glow.texture &&
            mine.theme.grain == glow.grain && mine.theme.glow == glow.glow,
        "rules, label, scheme, texture, grain and glow are inherited");
  std::vector<std::string> expected = ShadeIds(glow);
  expected.push_back("storm");
  Check(ShadeIds(mine.theme) == expected && mine.theme.default_shade.empty(), "the base's shades first, then the new one");
  const auto from = [](ThemeShade shade, const char* theme) {
    shade.shipped = theme;
    return shade;
  };
  Check(mine.theme.shades.front() == from(glow.shades.front(), "afterglow"), "an inherited shade is the base's, and says whose");
  Check(mine.theme.shades.back().shipped.empty(), "a new one is the person's");

  // The theme's own keys win; a shade of the same id takes the base's place; default_shade.
  UserThemeResult own = one("name = \"Mine\"\nbase = \"afterglow\"\nshade_label = \"Mood\"\nscheme = \"dark\"\ntexture = \"dots\"\ngrain = 5\nglow = 6\n"
                            "default_shade = \"dusk\"\n[shades.tide]\nname = \"Deep\"\nprimary = \"#010203\"\nsecondary = \"#040506\"\naccent = \"#070809\"\n");
  Check(own.status.error.empty() && own.status.warnings.empty(), "loads: " + own.status.error);
  Check(own.theme.shade_label == "Mood" && own.theme.scheme == "dark" && own.theme.texture == "dots" && own.theme.grain == 5 && own.theme.glow == 6, "its own keys win");
  Check(ShadeIds(own.theme) == ShadeIds(glow), "the order is the base's");
  Check(own.theme.shades[2].id == "tide" && own.theme.shades[2].name == "Deep" && own.theme.shades[2].primary == 0xFF010203u && !own.theme.shades[2].tertiary, "replaced in place");
  Check(own.theme.default_shade == "dusk", "default_shade");
  Check(own.theme.shades[2].shipped.empty() && own.theme.shades[1].shipped == "afterglow", "a shade written over the base's is the person's");
  UserThemeResult unknown = one("name = \"Mine\"\nbase = \"afterglow\"\ndefault_shade = \"nope\"\n");
  Check(unknown.status.error.empty() && unknown.theme.default_shade.empty() && Warned(unknown.status.warnings, "there is no shade \"nope\""), "an unknown default_shade warns");

  // default_shade is inherited, until the theme names its own; an inherited one that is not among the shades is dropped in silence.
  const auto chained = [&](const std::string& base, const std::string& top) { return ResolveUserThemes({Folder("low", base), Folder("top", top)}, shipped)[1]; };
  const std::string low = "name = \"Low\"\nbase = \"afterglow\"\ndefault_shade = \"tide\"\n";
  Check(chained(low, "name = \"T\"\nbase = \"low\"\n").theme.default_shade == "tide", "inherited");
  Check(chained(low, "name = \"T\"\nbase = \"low\"\ndefault_shade = \"rose\"\n").theme.default_shade == "rose", "its own wins");
  const UserThemeResult gone = chained("name = \"Low\"\nrules = \"lumen\"\ndefault_shade = \"a\"\n[shades.a]\nprimary = \"#111111\"\n",
                                      "name = \"T\"\nbase = \"low\"\nrules = \"meridian\"\n[shades.b]\nprimary = \"#111111\"\naccent = \"#222222\"\n");
  Check(gone.status.error.empty() && gone.theme.default_shade.empty() && !Warned(gone.status.warnings, "default_shade"), "an inherited one that is gone says nothing");

  // A bad shade of the theme's own is dropped and the base's stays.
  UserThemeResult bad = one("name = \"Mine\"\nbase = \"afterglow\"\n[shades.sage]\nprimary = \"#010203\"\n");
  Check(bad.status.error.empty() && Warned(bad.status.warnings, "shades.sage is left out: it has no secondary colour") &&
            bad.theme.shades.front() == from(glow.shades.front(), "afterglow"),
        "the base's rules check a new shade");

  // Other rules than the base's: shades that lack a colour they need are left out.
  UserThemeResult other = one("name = \"Mine\"\nbase = \"lumen\"\nrules = \"meridian\"\n");
  Check(other.status.error.empty() && other.theme.rules == "meridian" && other.theme.shades.empty() && Warned(other.status.warnings, "of the base is left out") &&
            Warned(other.status.warnings, "there are no shades"),
        "rules of its own");
  UserThemeResult prism = one("name = \"Mine\"\nbase = \"afterglow\"\nrules = \"prism\"\n");
  Check(prism.status.error.empty() && prism.theme.shades.empty() &&
            prism.status.warnings == std::vector<std::string>{"Prism rules have no shades: the base's " + std::to_string(glow.shades.size()) + " shades are left out"},
        "one warning for all of the base's shades");
  const UserThemeResult one_shade =
      chained("name = \"Low\"\nrules = \"lumen\"\n[shades.a]\nprimary = \"#111111\"\n", "name = \"T\"\nbase = \"low\"\nrules = \"prism\"\n");
  Check(one_shade.status.warnings == std::vector<std::string>{"Prism rules have no shades: the base's shade is left out"}, "and for one");

  // Tokens merge key by key, table by table, the theme's own winning.
  const std::vector<ThemeSource> tokens = {
      Folder("low", "name = \"Low\"\nrules = \"lumen\"\n[shades.a]\nprimary = \"#111111\"\n[tokens]\npanel_radius = 2\ncontent_radius = 3\n[tokens.dark]\ntext = \"#010101\"\n[tokens.light]\ntext = \"#020202\"\n"),
      Folder("high", "name = \"High\"\nbase = \"low\"\n[tokens]\npanel_radius = 9\n[tokens.dark]\nicon = \"#030303\"\n[tokens.light]\ntext = \"#040404\"\n")};
  const std::vector<UserThemeResult> merged = ResolveUserThemes(tokens, shipped);
  const ThemeFile& high = merged[1].theme;
  Check(merged[1].status.error.empty() && high.tokens.size() == 2 && Token(high.tokens, "panel_radius")->number == 9 && Token(high.tokens, "content_radius")->number == 3, "[tokens]");
  Check(high.dark_tokens.size() == 2 && Token(high.dark_tokens, "text")->color == 0xFF010101u && Token(high.dark_tokens, "icon")->color == 0xFF030303u, "[tokens.dark]");
  Check(high.light_tokens.size() == 1 && high.light_tokens[0].color == 0xFF040404u, "[tokens.light]");

  // Chains of one to four, then too long.
  std::vector<ThemeSource> chain = {Folder("t1", "name = \"1\"\nbase = \"eclipse\"\n[shades.s1]\nprimary = \"#111111\"\n")};
  for (int i = 2; i <= 5; ++i) {
    chain.push_back(Folder("t" + std::to_string(i), "name = \"" + std::to_string(i) + "\"\nbase = \"t" + std::to_string(i - 1) + "\"\n[shades.s" + std::to_string(i) +
                                                        "]\nprimary = \"#222222\"\n"));
  }
  const std::vector<UserThemeResult> deep = ResolveUserThemes(chain, shipped);
  for (int i = 1; i <= 4; ++i) {
    const UserThemeResult& result = deep[static_cast<size_t>(i - 1)];
    Check(result.status.error.empty() && result.status.base.size() == static_cast<size_t>(i) && result.status.base.back() == "eclipse" && result.theme.rules == "eclipse" &&
              result.theme.shades.size() == shipped.at("eclipse").shades.size() + static_cast<size_t>(i) && result.theme.shades.back().id == "s" + std::to_string(i),
          "a chain of " + std::to_string(i) + ": " + result.status.error);
  }
  Check(deep[4].status.error == "its base leads through more than 4 themes", "a chain of 5: " + deep[4].status.error);

  // A circle, a missing base, a base that fails.
  const std::vector<UserThemeResult> circle = ResolveUserThemes({Folder("a", "name = \"A\"\nrules = \"lumen\"\nbase = \"b\"\n"), Folder("b", "name = \"B\"\nbase = \"a\"\n"),
                                                                 Folder("c", "name = \"C\"\nbase = \"c\"\n")},
                                                                shipped);
  Check(circle[0].status.error == "its base goes round in a circle (a, b, a)" && circle[1].status.error == "its base goes round in a circle (b, a, b)", "a circle: " + circle[0].status.error);
  Check(circle[2].status.error == "its base goes round in a circle (c, c)", "a theme based on itself");
  Check(one("name = \"Mine\"\nbase = \"gone\"\n").status.error == "there is no theme \"gone\" to base it on", "a missing base");
  const std::string past = "its base \"zz\" is past the 64-theme limit, so it is not read";
  const std::vector<UserThemeResult> capped =
      ResolveUserThemes({Folder("a", "name = \"A\"\nbase = \"zz\"\n"), Folder("b", "name = \"B\"\nbase = \"a\"\n")}, shipped, {"zz"});
  Check(capped[0].status.error == past && capped[1].status.error == past, "a base past the cap: " + capped[0].status.error);

  // One theme alone: only its chain is asked for, each once, and it comes to what it is among all of them.
  std::vector<ThemeSource> all = chain;
  for (ThemeSource& more : std::vector<ThemeSource>{Folder("a", "name = \"A\"\nrules = \"lumen\"\nbase = \"b\"\n"), Folder("b", "name = \"B\"\nbase = \"c\"\n"),
                                                    Folder("c", "name = \"C\"\nbase = \"b\"\n"), Folder("lost", "name = \"L\"\nbase = \"gone\"\n"),
                                                    Folder("late", "name = \"L\"\nbase = \"zz\"\n"), Folder("odd", "name = \n"), Folder("on-odd", "name = \"O\"\nbase = \"odd\"\n"),
                                                    Folder("t6", "name = \"6\"\nbase = \"t5\"\n"), Folder("plain", "name = \"P\"\nrules = \"lumen\"\n")}) {
    all.push_back(std::move(more));
  }
  const std::vector<UserThemeResult> among = ResolveUserThemes(all, shipped, {"zz"});
  const std::map<std::string, std::vector<std::string>> asked_for = {
      {"t1", {"t1"}}, {"t3", {"t3", "t2", "t1"}}, {"t5", {"t5", "t4", "t3", "t2", "t1"}}, {"t6", {"t6", "t5", "t4", "t3", "t2"}}, {"a", {"a", "b", "c"}}, {"b", {"b", "c"}},
      {"lost", {"lost", "gone"}}, {"late", {"late", "zz"}}, {"odd", {"odd"}}, {"on-odd", {"on-odd", "odd"}}, {"plain", {"plain"}}};
  for (size_t at = 0; at < all.size(); ++at) {
    std::vector<std::string> asked;
    const std::vector<ThemeSource> alone = ReadThemeChain(all[at].id, [&](const std::string& id) -> std::optional<ThemeSource> {
      asked.push_back(id);
      for (const ThemeSource& source : all) {
        if (source.id == id) return source;
      }
      return std::nullopt;
    });
    if (const auto expected = asked_for.find(all[at].id); expected != asked_for.end()) Check(asked == expected->second, all[at].id + ": only its chain is read");
    const UserThemeResult result = ResolveUserThemes(alone, shipped, {"zz"}).front();
    Check(result.status == among[at].status && result.theme.rules == among[at].theme.rules && ShadeIds(result.theme) == ShadeIds(among[at].theme),
          all[at].id + ": as it is among the others: " + result.status.error + " / " + among[at].status.error);
  }
  Check(ReadThemeChain("gone", [](const std::string&) { return std::optional<ThemeSource>(); }).empty(), "a theme that is not there has no chain");
  Check(one("name = \"Mine\"\nbase = \"My Theme\"\n").status.error.find("base must be a theme's folder name") == 0, "an unusable base");
  const std::vector<UserThemeResult> broken = ResolveUserThemes({Folder("broken", "name = \n"), {"unread", std::string(), "its file cannot be read"},
                                                                 Folder("nameless", "rules = \"lumen\"\n"), Folder("neon", "name = \"N\"\nrules = \"neon\"\n"),
                                                                 Folder("on-broken", "name = \"X\"\nrules = \"lumen\"\nbase = \"broken\"\n"),
                                                                 Folder("on-unread", "name = \"X\"\nrules = \"lumen\"\nbase = \"unread\"\n"),
                                                                 Folder("on-nameless", "name = \"X\"\nbase = \"nameless\"\n"),
                                                                 Folder("on-neon", "name = \"X\"\nrules = \"lumen\"\nbase = \"neon\"\n")},
                                                                shipped);
  Check(broken[0].status.error.rfind("line 1: ", 0) == 0, "a file that does not parse: " + broken[0].status.error);
  Check(broken[1].status.error == "its file cannot be read", "a file that cannot be read");
  Check(broken[2].status.error == "it has no name" && broken[2].status.name == "nameless", "no name");
  Check(broken[3].status.error.find("rules can't be \"neon\"") == 0, "rules that are none of the five: " + broken[3].status.error);
  for (size_t i = 4; i < broken.size(); ++i) Check(broken[i].status.error.find("could not be loaded") != std::string::npos, "its base fails: " + broken[i].status.id);
  Check(one("name = \"Mine\"\n").status.error == "it has no rules: write rules, or a base that has them", "no rules");
  Check(one("name = \"Mine\"\nrules = 1\n").status.error.find("rules must be a word") == 0, "rules that are no word");

  // A theme with warnings still loads, with what could be read.
  UserThemeResult warned = one("name = \"Mine\"\nrules = \"lumen\"\ncolour = 1\n[shades.a]\nprimary = \"#111111\"\n[shades.b]\nprimary = \"blue\"\n[tokens]\nglow = \"#111111\"\nnope = 1\n");
  Check(warned.status.error.empty() && warned.status.warnings.size() == 5 && ShadeIds(warned.theme) == std::vector<std::string>{"a"} && warned.theme.tokens.empty(),
        "warns and goes on: " + std::to_string(warned.status.warnings.size()));
  UserThemeResult bare = one("name = \"Mine\"\nrules = \"lumen\"\n");
  Check(bare.status.error.empty() && bare.status.warnings == std::vector<std::string>{"there are no shades"} && bare.status.base.empty(), "no shades is a warning");

  // 32 shades at most, the base's first.
  std::string many;
  for (int i = 0; i < 31; ++i) many += "[shades.m" + std::to_string(i) + "]\nprimary = \"#111111\"\n";
  UserThemeResult full = one("name = \"Mine\"\nbase = \"lumen\"\n" + many);
  Check(full.theme.shades.size() == kMaxThemeShades && full.theme.shades.front().id == shipped.at("lumen").shades.front().id && Warned(full.status.warnings, "only 32 shades are kept"),
        "32 shades");

  // A shipped base that could not be read (a damaged install): its rules, and a warning.
  auto damaged = shipped;
  damaged.erase("afterglow");
  const UserThemeResult onto = ResolveUserThemes({Folder("mine", "name = \"Mine\"\nbase = \"afterglow\"\n")}, damaged).front();
  Check(onto.status.error.empty() && onto.theme.rules == "afterglow" && onto.theme.shades.empty() && Warned(onto.status.warnings, "could not be read: nothing but its rules"),
        "a damaged built-in base");
}

// The most a startup is asked to resolve: 64 folders of about 60 KiB, 61 of them on a chain four bases deep. The time is printed and not checked.
void TestManyThemes(const std::filesystem::path& folder) {
  g_section = "many themes";
  std::string filler = "[extra]\n";
  for (int i = 0; filler.size() < 60 * 1024; ++i) filler += "k" + std::to_string(i) + " = \"#101010\"\n";
  std::vector<ThemeSource> own = {Folder("b1", "name = \"1\"\nbase = \"lumen\"\n" + filler), Folder("b2", "name = \"2\"\nbase = \"b1\"\n" + filler),
                                  Folder("b3", "name = \"3\"\nbase = \"b2\"\n" + filler)};
  while (own.size() < kMaxUserThemes) own.push_back(Folder("t" + std::to_string(own.size()), "name = \"T\"\nbase = \"b3\"\n" + filler));
  const auto shipped = Shipped(folder);
  const auto start = std::chrono::steady_clock::now();
  const std::vector<UserThemeResult> results = ResolveUserThemes(own, shipped);
  const std::chrono::duration<double, std::milli> took = std::chrono::steady_clock::now() - start;
  Check(std::all_of(results.begin(), results.end(), [](const UserThemeResult& result) { return result.status.error.empty(); }), "all 64 load");
  std::printf("64 themes of %zu bytes each, resolved in %.1f ms\n", own.back().text.size(), took.count());
}

void TestFolders() {
  g_section = "folders";
  Check(IsShippedThemeId("prism") && IsShippedThemeId("meridian") && !IsShippedThemeId("harbor") && !IsShippedThemeId(""), "the shipped names");
  const ThemeFolders chosen = SelectThemeFolders({"zeta", "harbor", ".git", "My Theme", "-dash", std::string(33, 'a'), "afterglow", "eclipse", "ok-2", ""});
  Check(chosen.read == std::vector<std::string>({"harbor", "ok-2", "zeta"}), "the usable ones, in byte order");
  std::vector<std::string> skipped;
  for (const ThemeStatus& status : chosen.skipped) {
    skipped.push_back(status.id);
    Check(status.user && !status.error.empty(), "skipped with a reason: " + status.id);
    Check(status.skipped && status.more_folders == 0, "one folder each: " + status.id);
    Check(Has(status.error, IsShippedThemeId(status.id) ? "that name belongs to a theme that comes with Crescent; copy the folder under a new name" : "up to 32 of a-z"),
          status.id + ": " + status.error);
  }
  Check(skipped == std::vector<std::string>({"-dash", "My Theme", std::string(33, 'a'), "afterglow", "eclipse"}), "hidden folders are passed over in silence");
  const ThemeFolders odd = SelectThemeFolders({"a\xE2\x80\xAE" "b"});
  Check(odd.skipped.size() == 1 && !Has(odd.skipped[0].name, "\xE2\x80\xAE"), "a name is shown without direction controls");

  std::vector<std::string> many;
  for (int i = 0; i < 67; ++i) many.push_back("t" + std::string(i < 10 ? "0" : "") + std::to_string(i));
  many.push_back("Bad");
  many.push_back("lumen");
  const ThemeFolders cut = SelectThemeFolders(many);
  Check(cut.read.size() == kMaxUserThemes && cut.read.front() == "t00" && cut.read.back() == "t63", "the first 64");
  Check(cut.skipped.size() == 3 && cut.skipped.back().id == "t64" && cut.skipped.back().error == "only 64 theme folders are read: this one and 2 more are left out",
        "one status for the rest; bad and shipped names do not count: " + cut.skipped.back().error);
  Check(cut.over == std::vector<std::string>({"t64", "t65", "t66"}) && cut.skipped.back().more_folders == 2, "the names past the cap are told");
  many.resize(65);
  Check(SelectThemeFolders(many).skipped.back().error == "only 64 theme folders are read: this one is left out", "one left out");

  // Folders skipped for their names: sixteen listed, then one status for the rest.
  std::vector<std::string> bad;
  for (int i = 0; i < 40; ++i) bad.push_back("Bad " + std::to_string(100 + i));
  const ThemeFolders listed = SelectThemeFolders(bad);
  Check(listed.skipped.size() == kMaxSkippedThemeStatuses + 1 && listed.skipped.back().id == "Bad 116" && listed.skipped.back().more_folders == 23 &&
            listed.skipped.back().error == "its name cannot be used either, and 23 more folders are skipped for theirs (only 16 are listed one by one)",
        "sixteen and the rest: " + listed.skipped.back().error);
  Check(FindUserThemeProblem(listed.skipped).text.find("(and 39 more)") != std::string::npos, "every folder is counted: " + FindUserThemeProblem(listed.skipped).text);
  bad.resize(17);
  Check(SelectThemeFolders(bad).skipped.back().error == "its name cannot be used either (only 16 are listed one by one)", "one past sixteen");
  bad.resize(16);
  Check(SelectThemeFolders(bad).skipped.size() == 16, "sixteen need no summary");

  // A themes folder with too many entries to look at.
  const ThemeFolders short_of = SelectThemeFolders({"harbor"}, true);
  Check(short_of.read.size() == 1 && short_of.skipped.size() == 1 && short_of.skipped[0].id.empty() && short_of.skipped[0].error.empty() &&
            Warned(short_of.skipped[0].warnings, "only 1024 entries of it are looked at"),
        "a note");
  Check(FindUserThemeProblem(short_of.skipped).text == "Your themes folder: only 1024 entries of it are looked at, so some themes may be missing",
        "on the Settings line: " + FindUserThemeProblem(short_of.skipped).text);
}

void TestUserStatus() {
  g_section = "user status";
  ThemeStatus loaded;
  loaded.id = "harbor";
  loaded.name = "Harbor";
  loaded.user = true;
  loaded.base = {"calm", "afterglow"};
  ThemeStatus warned = loaded;
  warned.id = "reef";
  warned.name = "Reef";
  warned.base = {};
  warned.warnings = {"unknown key \"a\"", "there are no shades"};
  warned.more_warnings = 1;
  ThemeStatus failed;
  failed.id = "wreck";
  failed.name = "wreck";
  failed.user = true;
  failed.error = "it has no name";
  Check(Has(BuildThemesJson({loaded}), "{\"id\": \"harbor\", \"source\": \"user\", \"ok\": true, \"warnings\": [], \"base\": [\"calm\", \"afterglow\"]}"), "a user theme's entry");
  Check(FindUserThemeProblem({loaded}).text.empty(), "nothing to say");
  Check(ThemeProblemLine({failed, warned}).empty(), "the shipped line is for shipped themes only");
  UserThemeProblem problem = FindUserThemeProblem({loaded, warned});
  Check(!problem.failed && problem.text == "The Reef theme: unknown key \"a\" (and 2 more)", "warnings are counted: " + problem.text);
  problem = FindUserThemeProblem({warned, failed});
  Check(problem.failed && problem.text == "Your theme folder themes/wreck could not be loaded: it has no name (and 3 more)", "a failed theme first: " + problem.text);
  Check(FindUserThemeProblem({failed}).text == "Your theme folder themes/wreck could not be loaded: it has no name", "alone");
  const std::string reserved = FindUserThemeProblem(SelectThemeFolders({"afterglow"}).skipped).text;
  Check(reserved == "Your theme folder themes/afterglow is skipped: that name belongs to a theme that comes with Crescent; copy the folder under a new name",
        "a skipped folder is not read as the shipped theme: " + reserved);

  StatusLine line = SummarizeStatus({}, {loaded});
  Check(line.kind == StatusLine::Kind::kAllLoaded, "a theme of one's own counts as a config file");
  line = SummarizeStatus({}, {warned});
  Check(line.kind == StatusLine::Kind::kWarning && line.text.rfind("The Reef theme: ", 0) == 0, "its warning");
  line = SummarizeStatus({}, {failed});
  Check(line.kind == StatusLine::Kind::kProblem && line.text == "Your theme folder themes/wreck could not be loaded: it has no name",
        "its failure, before \"No config files yet\"");
  FileStatus own_file;
  own_file.name = "settings.toml";
  own_file.state = FileState::kOk;
  own_file.warnings = {"something"};
  Check(SummarizeStatus({own_file}, {failed}).text == "settings.toml: something", "after the person's own files");
  ThemeStatus shipped;
  shipped.id = "lumen";
  shipped.name = "Lumen";
  shipped.error = "missing";
  Check(SummarizeStatus({}, {shipped, failed}).text == "The Lumen theme could not be read: missing", "and after a damaged install");
}

// A palette of this test's own, in Omarchy's colors.toml form.
const char* const kDusk = R"toml(mode = "dark"
accent = "#80a0f0"
selection = "#262c40"
muted = "#404660"
background = "#181a24"
foreground = "#b0b8d8"
red = "#f07888"
yellow = "#e0b068"
green = "#98c870"
cyan = "#78c8e0"
blue = "#80a4f4"
magenta = "#b898f0"
)toml";

ThemeSource Palette(const std::string& id, const std::string& colors, const std::string& text = std::string()) {
  ThemeSource source{id, text, std::string()};
  source.palette = colors;
  return source;
}

PaletteTheme Made(const std::string& colors) {
  PaletteTheme theme;
  std::string error;
  Check(MakePaletteTheme(ReadPalette(colors), &theme, &error), "a palette to draw: " + error);
  return theme;
}

uint32_t Colour(const std::vector<TokenValue>& tokens, std::string_view name) {
  const TokenValue* token = Token(tokens, name);
  Check(token && token->kind == TokenKind::kColor, "there is a colour for " + std::string(name));
  return token ? token->color : 0;
}

void Readable(const PaletteTheme& palette, uint32_t accent, const std::string& what) {
  const std::vector<TokenValue> t = PaletteTokens(palette, accent);
  const auto at = [&](const char* name) { return Colour(t, name); };
  for (const char* surface : {"sidebar_top", "sidebar_bottom"}) {
    Check(ThemeContrast(at("text"), at(surface)) >= kPaletteTextContrast, what + ": text on " + surface);
    Check(ThemeContrast(at("tab_text"), at(surface)) >= kPaletteTextContrast, what + ": tab titles on " + surface);
    Check(ThemeContrast(at("text_dim"), at(surface)) >= kPaletteDimContrast, what + ": dim text on " + surface);
  }
  Check(ThemeContrast(at("panel_text"), at("panel")) >= kPaletteTextContrast, what + ": a panel's text");
  Check(ThemeContrast(at("panel_dim"), at("panel")) >= kPaletteDimContrast, what + ": a panel's dim text");
  Check(ThemeContrast(at("tab_selected_text"), at("tab_selected")) >= kPaletteSelectedContrast, what + ": the selected tab's title");
  Check(ThemeContrast(at("panel_selected_text"), at("panel_selected")) >= kPaletteSelectedContrast, what + ": the selected row's text");
  const uint32_t middle = MixThemeColor(at("sidebar_top"), at("sidebar_bottom"), 50);
  Check(ThemeContrast(at("tab_selected"), middle) >= kPaletteSelectedStandsOut, what + ": the selected tab stands out");
}

void TestPaletteThemes(const std::filesystem::path& folder) {
  g_section = "palette themes";
  const auto shipped = Shipped(folder);
  const auto one = [&](const ThemeSource& source) { return ResolveUserThemes({source}, shipped).front(); };

  // A colors.toml alone.
  const UserThemeResult dusk = one(Palette("late-dusk", kDusk));
  Check(dusk.status.error.empty() && dusk.status.warnings.empty(), "loads cleanly: " + dusk.status.error);
  Check(dusk.theme.rules == "palette" && dusk.theme.name == "Late Dusk" && dusk.status.name == "Late Dusk" && dusk.theme.summary == kPaletteSummary &&
            dusk.theme.shade_label == "Accent" && dusk.theme.grain == 0 && dusk.theme.glow == 0,
        "its rules, its name from the folder, summary and label");
  Check(dusk.palette && !dusk.palette->light && dusk.palette->accent == 0xFF80A0F0u && dusk.palette->background == 0xFF181A24u, "the palette is kept");
  Check(ShadeIds(dusk.theme) == std::vector<std::string>{"accent", "red", "yellow", "green", "cyan", "blue", "magenta", "bright-red", "bright-yellow",
                                                          "bright-green", "bright-cyan", "bright-blue", "bright-magenta"},
        "the accent, which is no hue, then the hues; orange is the yellow here, so there is one tile for both");
  Check(dusk.theme.default_shade == "accent", "the accent is the default");
  for (const ThemeShade& shade : dusk.theme.shades) {
    if (shade.id == "accent") Check(shade.primary == 0xFF80A0F0u && shade.name == "Accent", "in its own colour");
    if (shade.id == "blue") Check(shade.primary == 0xFF80A4F4u && shade.name == "Blue", "the hue nearest it stays as written");
    if (shade.id == "bright-red") Check(shade.name == "Bright Red" && shade.primary == MixThemeColor(0xFFF07888u, 0xFFFFFFFFu, 20), "a bright one");
  }
  // An accent that is a hue's colour: that hue is the default, and there is no tile of its own.
  const std::string base = "background = \"#101010\"\nforeground = \"#f0f0f0\"\n";
  const UserThemeResult exact = one(Palette("exact", base + "accent = \"#2060e0\"\nred = \"#e04040\"\nblue = \"#2060e0\"\n"));
  Check(exact.status.error.empty() && exact.theme.default_shade == "blue" && ShadeIds(exact.theme) == std::vector<std::string>{"red", "blue", "bright-red", "bright-blue"},
        "the hue equal to the accent is the default");
  const UserThemeResult twice = one(Palette("twice", base + "accent = \"#e0b068\"\nyellow = \"#e0b068\"\norange = \"#e0b068\"\n"));
  Check(twice.theme.default_shade == "yellow", "of equal hues, the tile there is");
  // A blue accent and only red hues: nothing is repainted.
  const UserThemeResult hostile = one(Palette("hostile", base + "accent = \"#2060e0\"\nred = \"#e04040\"\n"));
  Check(hostile.status.error.empty() && ShadeIds(hostile.theme) == std::vector<std::string>{"accent", "red", "bright-red"} &&
            hostile.theme.default_shade == "accent" && hostile.theme.shades[0].primary == 0xFF2060E0u && hostile.theme.shades[0].name == "Accent" &&
            hostile.theme.shades[1].primary == 0xFFE04040u && hostile.theme.shades[1].name == "Red",
        "Accent in blue first; Red stays red");
  // A hue that were called "accent" would keep its id.
  PaletteTheme clash = Made(base + "accent = \"#2060e0\"\n");
  clash.hues = {{"accent", 0xFFE04040u}};
  std::string chosen;
  const std::vector<ThemeShade> both = PaletteShades(clash, &chosen);
  Check(both.size() == 2 && chosen == "accent-2" && both[0].id == "accent-2" && both[1].id == "accent", "the new tile's id is free");
  // No hue at all: one shade.
  const UserThemeResult plain = one(Palette("plain", "background = \"#101010\"\nforeground = \"#f0f0f0\"\naccent = \"#ff8800\"\n"));
  Check(plain.status.error.empty() && ShadeIds(plain.theme) == std::vector<std::string>{"accent"} && plain.theme.default_shade == "accent" &&
            plain.theme.shades.front().primary == 0xFFFF8800u,
        "a palette with no hue: " + plain.status.error);

  // A crescent.toml on top: name, summary, scheme, texture, grain, glow and tokens; no shades of its own.
  const UserThemeResult over = one(Palette("dusk", kDusk,
                                           "name = \"Harbour dusk\"\nsummary = \"Mine\"\nscheme = \"dark\"\ntexture = \"dots\"\ngrain = 12\nglow = 20\n"
                                           "[tokens]\nfocus = 1\naccent = \"#ff0000\"\n[shades.own]\nprimary = \"#111111\"\n"));
  Check(over.status.error.empty() && over.theme.rules == "palette" && over.theme.name == "Harbour dusk" && over.theme.summary == "Mine" &&
            over.theme.scheme == "dark" && over.theme.texture == "dots" && over.theme.grain == 12 && over.theme.glow == 20,
        "its keys apply: " + over.status.error);
  Check(Token(over.theme.tokens, "accent") != nullptr, "and its tokens");
  Check(Warned(over.status.warnings, "shades are ignored") && ShadeIds(over.theme) == ShadeIds(dusk.theme), "its shades are warned about and ignored");
  const UserThemeResult picked = one(Palette("dusk", kDusk, "default_shade = \"red\"\nshade_label = \"Mood\"\n"));
  Check(Warned(picked.status.warnings, "default_shade is ignored") && Warned(picked.status.warnings, "shade_label is ignored") &&
            picked.theme.default_shade == "accent" && picked.theme.shade_label == "Accent",
        "the default and the label are the palette's");
  Check(one(Palette("dusk", kDusk, "rules = \"palette\"\n")).status.error.empty(), "the rules may be written");
  const UserThemeResult other = one(Palette("dusk", kDusk, "name = \"L\"\nrules = \"lumen\"\n[shades.a]\nprimary = \"#111111\"\n"));
  Check(other.status.error.empty() && other.theme.rules == "lumen" && !other.palette && ShadeIds(other.theme) == std::vector<std::string>{"a"},
        "under other rules the colors.toml is not read");
  const UserThemeResult based = one(Palette("dusk", "red = \"bad\"\n", "name = \"B\"\nbase = \"lumen\"\n"));
  Check(based.status.error.empty() && based.theme.rules == "lumen" && based.status.warnings.empty() && !based.palette, "nor with a base of other rules");

  // A palette theme as a base: its colours and shades are inherited, and a nearer colors.toml replaces them.
  const auto two = [&](const ThemeSource& low, const ThemeSource& top) { return ResolveUserThemes({low, top}, shipped)[1]; };
  const UserThemeResult child = two(Palette("low", kDusk), Folder("top", "name = \"Top\"\nbase = \"low\"\ngrain = 7\n"));
  Check(child.status.error.empty() && child.theme.rules == "palette" && child.palette && child.palette->accent == 0xFF80A0F0u && child.theme.grain == 7 &&
            ShadeIds(child.theme) == ShadeIds(dusk.theme) && child.theme.default_shade == "accent",
        "based on a palette theme: " + child.status.error);
  const UserThemeResult recoloured =
      two(Palette("low", kDusk), Palette("top", "background = \"#ffffff\"\nforeground = \"#000000\"\nred = \"#aa0000\"\n", "name = \"Top\"\nbase = \"low\"\n"));
  Check(recoloured.status.error.empty() && recoloured.palette && recoloured.palette->light &&
            ShadeIds(recoloured.theme) == std::vector<std::string>{"accent", "red", "bright-red"},
        "its own colors.toml replaces the base's shades: " + recoloured.status.error);

  // What cannot be drawn.
  Check(Has(one(Palette("x", "accent = \"#102030\"\n")).status.error, "no background"), "no background");
  Check(Has(one(Palette("x", "background = \"#102030\"\n")).status.error, "no foreground"), "no foreground");
  Check(Has(one(Palette("x", "a = \n")).status.error, "its colors.toml: "), "a colors.toml that does not parse");
  ThemeSource unreadable{"x", std::string(), std::string()};
  unreadable.palette_error = "larger than 64 KiB";
  Check(one(unreadable).status.error == "its colors.toml: larger than 64 KiB", "or cannot be read");
  Check(Has(one(Folder("x", "name = \"X\"\nrules = \"palette\"\n")).status.error, "there is no colors.toml"), "palette rules without one");
  const UserThemeResult warned = one(Palette("x", "background = \"#000000\"\nforeground = \"#ffffff\"\nred = \"crimson\"\n"));
  Check(warned.status.error.empty() && Warned(warned.status.warnings, "colors.toml: red must be a colour"), "a bad colour warns, by file");
  ThemeSource light = Palette("x", "background = \"#000000\"\nforeground = \"#ffffff\"\n");
  light.light_mode_file = true;
  Check(one(light).palette && one(light).palette->light, "a light.mode file");

  // The folder's name as words.
  Check(ThemeNameFromId("tokyo-night") == "Tokyo Night" && ThemeNameFromId("catppuccin-latte") == "Catppuccin Latte" && ThemeNameFromId("retro-82") == "Retro 82" &&
            ThemeNameFromId("a--b-") == "A B",
        "names from folder ids");

  // The mapping: every token a real colour field, once; readable in both modes, from a good palette and a hopeless one.
  g_section = "palette mapping";
  std::set<std::string_view> mapped;
  for (const PaletteMapping& row : kPaletteMapping) {
    const TokenSpec* spec = FindThemeToken(row.token);
    Check(spec && spec->kind == TokenKind::kColor && !spec->space_owned && mapped.insert(row.token).second, "a colour token, once: " + std::string(row.token));
  }
  const PaletteTheme good = Made(kDusk);
  const std::vector<TokenValue> tokens = PaletteTokens(good, good.accent);
  Check(tokens.size() == kPaletteMapping.size(), "one value for each row");
  Check(Colour(tokens, "sidebar_top") == good.background && Colour(tokens, "sidebar_bottom") == good.dark_background && Colour(tokens, "frame") == good.dark_background,
        "the background ramp");
  Check(Colour(tokens, "text") == good.foreground && Colour(tokens, "accent") == good.accent && Colour(tokens, "seed") == good.accent &&
            Colour(tokens, "separator") == good.muted && Colour(tokens, "panel_line") == good.muted,
        "foreground, accent and muted as written");
  Check(Colour(tokens, "tab_selected") == MixThemeColor(good.selection, good.accent, 20) && Colour(tokens, "panel_selected") == Colour(tokens, "tab_selected"),
        "the selection, moved towards the accent");
  Check(Colour(PaletteTokens(good, 0xFFF07888u), "accent") == 0xFFF07888u && Colour(PaletteTokens(good, 0xFFF07888u), "tab_selected") != Colour(tokens, "tab_selected"),
        "a chosen shade is the accent, and the selected tab follows");
  Check(PaletteInMode(good, false) == good, "its own mode is itself");
  // Text that reads on the background but not on a panel: the text moves and the panel stays as written.
  const PaletteTheme grey = Made("background = \"#101216\"\nforeground = \"#a0a4ac\"\nlighter_background = \"#2a2d36\"\n");
  Check(ThemeContrast(grey.foreground, grey.background) >= kPaletteTextContrast && ThemeContrast(grey.foreground, grey.lighter_background) < kPaletteTextContrast,
        "the case: the written text is short on the panel only");
  const std::vector<TokenValue> moved = PaletteTokens(grey, grey.accent);
  Check(Colour(moved, "panel") == grey.lighter_background && Colour(moved, "text") != grey.foreground && Colour(moved, "panel_text") == Colour(moved, "text") &&
            ThemeContrast(Colour(moved, "panel_text"), grey.lighter_background) >= kPaletteTextContrast,
        "the text moves first");
  // A panel too light even for white text: then it moves.
  const PaletteTheme pale = Made("background = \"#101216\"\nforeground = \"#a0a4ac\"\nlighter_background = \"#808080\"\n");
  const std::vector<TokenValue> both_moved = PaletteTokens(pale, pale.accent);
  Check(Colour(both_moved, "text") == 0xFFFFFFFFu && Colour(both_moved, "panel") != pale.lighter_background &&
            ThemeContrast(0xFFFFFFFFu, Colour(both_moved, "panel")) >= kPaletteTextContrast,
        "and a surface only where that is not enough");
  for (const std::string& colors : {std::string(kDusk), std::string("background = \"#808080\"\nforeground = \"#868686\"\naccent = \"#7f7f7f\"\n"),
                                    std::string("background = \"#ffffff\"\nforeground = \"#c0c0c0\"\naccent = \"#ffffff\"\nselection = \"#ffffff\"\n"),
                                    std::string("background = \"#000000\"\nforeground = \"#000000\"\naccent = \"#000000\"\n")}) {
    const PaletteTheme palette = Made(colors);
    for (bool light_mode : {false, true}) {
      const PaletteTheme drawn = PaletteInMode(palette, light_mode);
      Check(drawn.light == light_mode && drawn.accent == palette.accent && drawn.hues == palette.hues, "the other mode keeps the accent and hues");
      Readable(drawn, drawn.accent, colors.substr(0, 20) + (light_mode ? " light" : " dark"));
    }
  }
}

void TestSave(const std::filesystem::path& folder) {
  g_section = "save";
  Check(ThemeIdFromName("Afterglow Custom") == "afterglow-custom" && ThemeIdFromName("  Rosé -- Pine 2! ") == "ros-pine-2" &&
            ThemeIdFromName("夜") == "theme" && ThemeIdFromName("") == "theme",
        "a name as an id");
  const std::string forty(40, 'a');
  Check(ThemeIdFromName(forty) == std::string(32, 'a') && IsThemeId(ThemeIdFromName(forty + " b")), "at most 32");
  Check(ThemeIdFromName("Con") == "con-theme" && ThemeIdFromName("LPT1") == "lpt1-theme" && ThemeIdFromName("Coma") == "coma" && ThemeIdFromName("com10") == "com10",
        "no folder with the name of a Windows device");
  Check(NumberedThemeId("dusk", 1) == "dusk" && NumberedThemeId("dusk", 2) == "dusk-2" && NumberedThemeId("dusk", 11) == "dusk-11", "the next ones to try");
  Check(NumberedThemeId(std::string(32, 'a'), 2) == std::string(30, 'a') + "-2" && NumberedThemeId(std::string(29, 'a') + "-bc", 2) == std::string(29, 'a') + "-2",
        "still at most 32, with no double dash");
  Check(ThemeNameProblem("Mine").empty() && ThemeNameProblem("  Mine  ").empty() && ThemeNameProblem("Say \"hi\" \\ there").empty(), "usable names");
  Check(!ThemeNameProblem("").empty() && !ThemeNameProblem("   ").empty() && !ThemeNameProblem(std::string(41, 'a')).empty() &&
            !ThemeNameProblem("a\nb").empty() && !ThemeNameProblem("a\xE2\x80\x8B" "b").empty() && !ThemeNameProblem("a\xFF").empty(),
        "unusable ones");
  Check(TrimThemeName("  a b ") == "a b" && CutThemeName(std::string(39, 'a') + "\xC3\xA9") == std::string(39, 'a') && CutThemeName("ab") == "ab",
        "cut at a whole character");
  Check(CutThemeName("abc defg", 4) == "abc" && CutThemeName(std::string(3, 'a') + "\xC3\xA9", 4) == "aaa", "or at a shorter length");

  SavedTheme theme;
  theme.name = "My \"best\" glow";
  theme.base = "afterglow";
  theme.default_shade = "my-best-glow";
  theme.scheme = "dark";
  theme.texture = "dots";
  theme.grain = 12;
  theme.glow = 34;
  ThemeShade shade;
  shade.id = "my-best-glow";
  shade.name = theme.name;
  shade.primary = 0xFF102030u;
  shade.secondary = 0xFF405060u;
  shade.tertiary = 0xFF708090u;
  shade.accent = 0xFFA0B0C0u;
  theme.shades = {shade};
  TokenValue colour, number, flag, word, decimal, colours;
  colour.name = "separator";
  colour.color = 0x80112233u;
  number.name = "content_inset";
  number.kind = TokenKind::kNumber;
  number.number = 6;
  flag.name = "panel_chamfer";
  flag.kind = TokenKind::kBool;
  flag.flag = true;
  word.name = "toolbar_style";
  word.kind = TokenKind::kWord;
  word.word = "title";
  decimal.name = "bar_line_width";
  decimal.kind = TokenKind::kDecimal;
  decimal.number = 275;
  colours.name = "bar_line_colors";
  colours.kind = TokenKind::kColors;
  colours.colors = {0xFFFF7A45u, 0x807B5CFFu};
  theme.tokens = {colour, number, flag, word, decimal, colours};
  theme.dark_tokens = {colour};
  const std::string text = BuildSavedThemeFile(theme);
  // The same file whether a Space's editor or a Profile's page in Settings saved it: the header names neither.
  Check(text.rfind("# Your own theme for Crescent Browser, saved from Crescent.", 0) == 0, "the header");
  Check(Has(text, "\nbar_line_width = 2.75\n") && Has(text, "\nbar_line_colors = [\"#ff7a45\", \"#7b5cff80\"]\n"), "the bar's edge as a person would write it");
  const ThemeFile read = ReadThemeFile(text, "afterglow");
  Check(read.ok && read.warnings.empty(), "it reads back without a word: " + (read.warnings.empty() ? read.error : read.warnings.front()));
  Check(read.name == theme.name && read.base == "afterglow" && read.default_shade == theme.default_shade && read.scheme == "dark" && read.texture == "dots" &&
            read.grain == 12 && read.glow == 34 && read.shades == theme.shades && read.tokens == theme.tokens && read.dark_tokens == theme.dark_tokens &&
            read.light_tokens.empty(),
        "with everything in it");
  const UserThemeResult resolved = ResolveUserThemes({Folder("my-best-glow", text)}, Shipped(folder)).front();
  Check(resolved.status.error.empty() && resolved.status.warnings.empty() && resolved.theme.default_shade == "my-best-glow" &&
            resolved.theme.shades.back().tertiary == 0xFF708090u,
        "and loads with its three colours: " + resolved.status.error);

  // A palette theme is saved with its palette.
  const PaletteTheme dusk = Made(kDusk);
  const std::string colors = BuildSavedPaletteFile(dusk);
  Check(Made(colors) == dusk, "the colors.toml reads back as the palette");
  SavedTheme saved;
  saved.name = "Dusk 2";
  saved.rules = "palette";
  saved.palette = dusk;
  const UserThemeResult again = ResolveUserThemes({Palette("dusk-2", colors, BuildSavedThemeFile(saved))}, Shipped(folder)).front();
  Check(again.status.error.empty() && again.status.warnings.empty() && again.palette == dusk && again.theme.name == "Dusk 2", "and loads: " + again.status.error);
}

// The manual's list of tokens is written from ThemeTokenSpecs, and checked here so it cannot drift.
void TestManual(const std::filesystem::path& manual) {
  g_section = "manual";
  std::string text = ReadText(manual);
  std::erase(text, '\r');  // a Windows checkout has CRLF line ends
  auto between = [&](const std::string& from, const std::string& to) {
    const size_t start = text.find(from);
    const size_t end = start == std::string::npos ? std::string::npos : text.find(to, start + from.size());
    return end == std::string::npos ? std::string() : text.substr(start + from.size(), end - start - from.size());
  };
  std::string rows = "\n| Token | Value |\n|---|---|\n";
  std::string refused;
  for (const TokenSpec& spec : ThemeTokenSpecs()) {
    if (spec.space_owned) {
      refused += (refused.empty() ? "`" : ", `") + std::string(spec.name) + "`";
      continue;
    }
    std::string value = "colour";
    if (spec.kind == TokenKind::kNumber) value = "number, " + std::to_string(spec.minimum) + " to " + std::to_string(spec.maximum);
    if (spec.kind == TokenKind::kDecimal) value = "number, " + DecimalTokenText(spec.minimum) + " to " + DecimalTokenText(spec.maximum);
    if (spec.kind == TokenKind::kColors) value = "list of 1 to " + std::to_string(kMaxTokenColors) + " colours";
    if (spec.kind == TokenKind::kBool) value = "`true` or `false`";
    if (spec.kind == TokenKind::kWord) {
      value.clear();
      for (size_t start = 0; start < spec.words.size();) {
        size_t end = spec.words.find(' ', start);
        if (end == std::string_view::npos) end = spec.words.size();
        value += (value.empty() ? "" : end == spec.words.size() ? " or " : ", ") + std::string("`") + std::string(spec.words.substr(start, end - start)) + "`";
        start = end + 1;
      }
    }
    rows += "| `" + std::string(spec.name) + "` | " + value + " |\n";
  }
  const bool table = between("<!-- tokens -->", "<!-- /tokens -->") == rows;
  Check(table, "docs/manual/themes.md lists every token and its kind");
  if (!table) std::fprintf(stderr, "    the table should be:%s", rows.c_str());
  Check(between("<!-- refused tokens -->", "<!-- /refused tokens -->") == refused, "and the refused ones: " + refused);
}

void TestStatus() {
  g_section = "status";
  std::vector<ThemeStatus> themes = {{"prism", "Prism", "", {}, 0}, {"lumen", "Lumen", "line 2: bad \"x\"", {}, 0}, {"eclipse", "Eclipse", "", {"unknown key \"a\""}, 3}};
  const std::string json = BuildThemesJson(themes);
  Check(Has(json, "{\"id\": \"prism\", \"source\": \"shipped\", \"ok\": true, \"warnings\": []}"), "a good theme");
  Check(Has(json, "{\"id\": \"lumen\", \"source\": \"shipped\", \"ok\": false, \"error\": \"line 2: bad \\\"x\\\"\", \"warnings\": []}"), "a broken one, escaped");
  Check(Has(json, "\"warnings\": [\"unknown key \\\"a\\\"\"], \"moreWarnings\": 3}"), "warnings and how many more");
  Check(BuildThemesJson({}) == "[]", "none");
  Check(ThemeProblemLine(themes) == "The Lumen theme could not be read: line 2: bad \"x\"", "the Settings line");
  themes[1].error.clear();
  Check(ThemeProblemLine(themes).empty(), "warnings alone are not mentioned");
  StatusDocument document;
  Check(!Has(BuildStatusJson(document), "\"themes\""), "not listed when none were read");
  document.themes = themes;
  Check(Has(BuildStatusJson(document), "\"themes\": [\n    {\"id\": \"prism\""), "listed in config-status.json");
  themes[1] = {"lumen", "Lumen", "missing", {}, 0};
  StatusLine line = SummarizeStatus({}, themes);
  Check(line.kind == StatusLine::Kind::kProblem && line.text == "The Lumen theme could not be read: missing", "a failed theme is the status line");
  FileStatus warned;
  warned.name = "settings.toml";
  warned.state = FileState::kOk;
  warned.warnings = {"something"};
  Check(SummarizeStatus({warned}, themes).text == line.text, "before a warning");
  warned.state = FileState::kUnreadable;
  Check(SummarizeStatus({warned}, themes).text == "settings.toml: cannot be read", "after the person's own problem");
  themes.clear();
  warned.state = FileState::kOk;
  Check(SummarizeStatus({warned}, themes).text == "settings.toml: something", "no failed theme, nothing changes");
  Check(SummarizeStatus({}).kind == StatusLine::Kind::kNoFiles, "nor with no list");
  // With no config folder the line says why, and still names a theme that did not load.
  const std::vector<ThemeStatus> broken = {{"lumen", "Lumen", "its file is missing", {}, 0}};
  Check(NoFolderStatusLine("$HOME is not set to an absolute path", {}) == "$HOME is not set to an absolute path", "why alone");
  Check(NoFolderStatusLine("$HOME is not set to an absolute path", broken) ==
            "$HOME is not set to an absolute path. The Lumen theme could not be read: its file is missing",
        "why, then the theme");
  Check(NoFolderStatusLine("", {}) == "No config folder is available on this computer.", "no reason given");
  Check(NoFolderStatusLine("", broken) == "No config folder is available on this computer. The Lumen theme could not be read: its file is missing", "one full stop");
}

// Follow Omarchy's reserved name, and what is said about a theme whose last good version stands in (issue #281, live reload).
void TestFollowAndKept() {
  g_section = "follow and kept";
  Check(IsReservedThemeId("omarchy") && IsReservedThemeId("prism") && !IsReservedThemeId("harbor") && !IsShippedThemeId("omarchy"), "Follow Omarchy's name is taken");
  const ThemeFolders chosen = SelectThemeFolders({"harbor", "omarchy"});
  Check(chosen.read == std::vector<std::string>({"harbor"}), "a folder of that name is not read");
  Check(chosen.skipped.size() == 1 && chosen.skipped[0].error == "that name belongs to Follow Omarchy; copy the folder under a new name",
        "and says why: " + (chosen.skipped.empty() ? std::string() : chosen.skipped[0].error));
  const ThemeFile follow = ReadThemeFile(kOmarchyThemeFile);
  Check(follow.ok && follow.warnings.empty() && follow.name == "Follow Omarchy" && !follow.summary.empty(), "its name and summary read cleanly");

  ThemeStatus good;
  good.id = "reef";
  good.name = "Reef";
  good.user = true;
  ThemeStatus kept = good;
  kept.id = "harbor";
  kept.name = "Harbor";
  kept.error = "line 2: a value is expected.";
  kept.kept = true;
  ThemeStatus followed;
  followed.id = "omarchy";
  followed.name = "Follow Omarchy";
  followed.followed = true;
  ThemeStatus wreck = good;
  wreck.id = "wreck";
  wreck.name = "wreck";
  wreck.error = "it has no name";
  Check(KeptThemeLine({good, wreck, followed}, "wreck").empty(), "a theme that never loaded has no last version");
  Check(KeptThemeLine({good, kept}, "reef") == "Harbor couldn't be loaded: line 2: a value is expected. Showing the last version that worked.",
        "the line: " + KeptThemeLine({good, kept}, "reef"));
  ThemeStatus broken = followed;
  broken.error = "its colors.toml is missing";
  broken.kept = true;
  Check(KeptThemeLine({kept, broken}, "omarchy") ==
            "Follow Omarchy couldn't be loaded: its colors.toml is missing. Showing the last version that worked. (and 1 more)",
        "the one in use first: " + KeptThemeLine({kept, broken}, "omarchy"));
  Check(KeptThemeLine({kept, broken}, "").starts_with("Harbor "), "else the first");

  Check(Has(BuildThemesJson({followed}), "{\"id\": \"omarchy\", \"source\": \"omarchy\", \"ok\": true, \"warnings\": []}"), "followed: " + BuildThemesJson({followed}));
  Check(Has(BuildThemesJson({kept}), "\"source\": \"user\", \"ok\": false") && Has(BuildThemesJson({kept}), "\"showingLastGood\": true"),
        "kept: " + BuildThemesJson({kept}));
  Check(!Has(BuildThemesJson({wreck, good}), "showingLastGood"), "only where one stands in");
}

void TestShipped(const std::filesystem::path& folder, const std::filesystem::path& build_gn) {
  g_section = "shipped";
  // The app ships what BUILD.gn lists.
  const std::string build = ReadText(build_gn);
  const size_t list = build.find("crescent_shipped_themes = [");
  const std::string listed = list == std::string::npos ? std::string() : build.substr(list, build.find(']', list) - list);
  std::set<std::string> found;
  std::error_code error;
  for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
    const std::string id = entry.path().filename().string();
    if (!entry.is_directory()) {
      Check(false, "only theme folders: " + id);
      continue;
    }
    found.insert(id);
    Check(Has(listed, "\"" + id + "\""), "BUILD.gn ships " + id);
    Check(IsThemeId(id), "the folder name is an id: " + id);
    const ThemeFile file = ReadThemeFile(ReadText(entry.path() / kThemeFileName));
    Check(file.ok, id + " loads: " + file.error);
    Check(file.warnings.empty() && file.more_warnings == 0, id + " has no warning" + (file.warnings.empty() ? std::string() : ": " + file.warnings.front()));
    Check(file.rules == id, id + " uses its own rules");
    Check(!file.name.empty() && !file.summary.empty() && !file.shade_label.empty(), id + " has a name, a summary and a shade label");
    Check(!file.scheme.empty() && !file.texture.empty() && file.grain && file.glow, id + " states its defaults");
    Check((id == "prism") == file.shades.empty(), id + (id == "prism" ? " has no shades" : " has shades"));
  }
  Check(!error && found == std::set<std::string>({"prism", "afterglow", "lumen", "eclipse", "meridian"}), "the five built-in themes ship");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 5) {
    std::fprintf(stderr, "usage: %s <shipped themes folder> <themes.h> <BUILD.gn> <docs/manual/themes.md>\n", argv[0]);
    return 2;
  }
  TestIdsAndColours();
  TestEveryKey();
  TestValidation();
  TestShades();
  TestLimits();
  TestTokens();
  TestBarTokens();
  TestTokenNames(argv[2]);
  TestPalette();
  TestBase(argv[1]);
  TestManyThemes(argv[1]);
  TestFolders();
  TestPaletteThemes(argv[1]);
  TestSave(argv[1]);
  TestStatus();
  TestUserStatus();
  TestFollowAndKept();
  TestManual(argv[4]);
  TestShipped(argv[1], argv[3]);
  if (g_failures) {
    std::fprintf(stderr, "%d of %d checks failed\n", g_failures, g_checks);
    return 1;
  }
  std::printf("CONFIG_THEMES_PASS %d checks\n", g_checks);
  return 0;
}
