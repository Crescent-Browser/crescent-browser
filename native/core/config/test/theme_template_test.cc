// Copyright 2026 Crescent Authors. MIT License.
// Tests for theme templates (theme_template.h): every placeholder form and every mistake with its position, the filters and mixes on edge values, the colours a
// rule theme and a palette theme give, the token and hue tables, which files are read, and hostile input. The arguments are README.md, whose hue table is the
// source of kTemplateHues, and chromium/crescent/themes.h, whose themecolor::Mix a template's mix is held against.
#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "native/core/config/theme_files.h"
#include "native/core/config/theme_palette.h"
#include "native/core/config/theme_save.h"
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

std::string Cut(const std::string& text) { return text.size() > 120 ? text.substr(0, 120) + "..." : text; }

// Three colours with channels that differ, and black and white, for the placeholder tests.
TemplateColours Plain() {
  TemplateColours colours;
  colours.name = "Harbor";
  colours.colors = {{"background", 0xFF1A1B26u}, {"foreground", 0xFFC0CAF5u}, {"black", 0xFF000000u},  {"white", 0xFFFFFFFFu},
                    {"glass", 0x80102030u},      {"low", 0xFF010203u},        {"crescent_accent", 0xFF5B8FD6u}};
  return colours;
}

void Gives(std::string_view text, std::string_view want, const TemplateColours& colours = Plain()) {
  const RenderedTemplate out = RenderTemplate(text, colours);
  Check(out.ok && out.output == want, "\"" + Cut(std::string(text)) + "\" gives \"" + Cut(std::string(want)) + "\", got " +
                                          (out.ok ? "\"" + Cut(out.output) + "\"" : "the error " + out.error.message));
}

void Fails(std::string_view text, size_t line, size_t column, std::string_view message) {
  const RenderedTemplate out = RenderTemplate(text, Plain());
  Check(!out.ok && out.output.empty() && out.error.line == line && out.error.column == column && out.error.message == message,
        "\"" + Cut(std::string(text)) + "\" fails at " + std::to_string(line) + ":" + std::to_string(column) + " with \"" + std::string(message) + "\", got " +
            (out.ok ? "\"" + Cut(out.output) + "\"" : std::to_string(out.error.line) + ":" + std::to_string(out.error.column) + " " + out.error.message));
}

const std::string kUnclosed = "this {{ has no }} on its line (write \\{{ for a {{ of its own)";
const std::string kNothing = "{{ }} holds nothing";
const std::string kMixWords = "mix takes two colours and an amount, as in {{ mix background foreground 15% }}";

std::string NoName(std::string_view name) { return "there is no colour or value called \"" + std::string(name) + "\""; }
std::string NoColour(std::string_view name) { return "there is no colour called \"" + std::string(name) + "\""; }
std::string NoAmount(std::string_view text) { return "\"" + std::string(text) + "\" is not an amount from 0% to 100%"; }
std::string NotOne(std::string_view text) { return "\"" + std::string(text) + "\" is not a placeholder: write one name, or mix with two colours and an amount"; }

void TestForms() {
  g_section = "forms";
  Gives("", "");
  Gives("plain { text } }} {x}", "plain { text } }} {x}");
  Gives("{{ background }}", "#1a1b26");
  Gives("{{background}}", "#1a1b26");
  Gives("{{ \t background \t }}", "#1a1b26");
  Gives("{{ background_strip }}", "1a1b26");
  Gives("{{ background_rgb }}", "26,27,38");
  Gives("{{ crescent_accent }} {{ crescent_accent_strip }} {{ crescent_accent_rgb }}", "#5b8fd6 5b8fd6 91,143,214");
  Gives("{{ mode }}", "dark");
  Gives("{{ theme_type }}", "dark");
  Gives("{{ name }}", "Harbor");
  Gives("{{ mix background foreground 15% }}", "#333545");
  Gives("{{ mix_strip background foreground 15% }}", "333545");
  Gives("{{ mix_rgb background foreground 15% }}", "51,53,69");
  // An exact half rounds up: the channels are integers, where Omarchy's floating point gives 5 here.
  TemplateColours halves = Plain();
  halves.colors = {{"low", 0xFF010101u}, {"high", 0xFF1F1F1Fu}};
  Gives("{{ mix low high 15% }}", "#060606", halves);
  Gives("{{  mix\t background   foreground\t15%  }}", "#333545");
  Gives("a{{ background }}b{{ foreground }}c", "a#1a1b26b#c0caf5c");
  Gives("{{ background }}{{ background }}", "#1a1b26#1a1b26");
  // The last two braces of a run open, as in Omarchy.
  Gives("{{{ background }}}", "{#1a1b26}");
  Gives("{{{{ background }}}}", "{{#1a1b26}}");
  Gives("{ {{ background }} }", "{ #1a1b26 }");
  // The escape.
  Gives("\\{{ background }}", "{{ background }}");
  Gives("\\{{", "{{");
  Gives("\\{{ never closed", "{{ never closed");
  Gives("\\\\{{ background }}", "\\{{ background }}");
  Gives("\\{{{ background }}", "{{{ background }}");
  Gives("\\{{{{ background }}", "{{#1a1b26");
  Gives("a \\ b \\{ c", "a \\ b \\{ c");
  Gives("\\{{ x }} {{ background }}", "{{ x }} #1a1b26");
  // Line ends, a byte order mark and a missing final newline are kept.
  Gives("\xEF\xBB\xBF{{ background }}\r\n{{ foreground }}\r\n", "\xEF\xBB\xBF#1a1b26\r\n#c0caf5\r\n");
  Gives("a\n{{ background }}\n\nb", "a\n#1a1b26\n\nb");
  Gives("a\rb", "a\rb");
  Gives(std::string_view("a\0{{ name }}\0", 13), std::string_view("a\0Harbor\0", 9));
  Gives("body { color: {{ foreground }}; }", "body { color: #c0caf5; }");
  TemplateColours light = Plain();
  light.light = true;
  Gives("{{ mode }} {{ theme_type }}", "light light", light);
  // What a placeholder gives is not read again.
  TemplateColours sly = Plain();
  sly.name = "{{ background }} \\{{ $1";
  Gives("[{{ name }}]", "[{{ background }} \\{{ $1]", sly);
}

void TestErrors() {
  g_section = "errors";
  Fails("{{", 1, 1, kUnclosed);
  Fails("{{ background", 1, 1, kUnclosed);
  Fails("{{ background }", 1, 1, kUnclosed);
  Fails("{{ background\n}}", 1, 1, kUnclosed);
  Fails("{{ background\r\n}}", 1, 1, kUnclosed);
  Fails("{{ {{ background }}", 1, 1, kUnclosed);
  Fails("x {{ a {{ b }} }}", 1, 3, kUnclosed);
  Fails("{{}}", 1, 1, kNothing);
  Fails("{{   \t }}", 1, 1, kNothing);
  Fails("{{ nope }}", 1, 1, NoName("nope"));
  Fails("{{ Background }}", 1, 1, NoName("Background"));
  Fails("{{ background-strip }}", 1, 1, NoName("background-strip"));
  Fails("{{ background_hsl }}", 1, 1, NoName("background_hsl"));
  Fails("{{ _strip }}", 1, 1, NoName("_strip"));
  Fails("{{ nope_rgb }}", 1, 1, NoName("nope_rgb"));
  Fails("{{ background_strip_rgb }}", 1, 1, NoName("background_strip_rgb"));
  Fails("{{ mode_strip }}", 1, 1, NoName("mode_strip"));
  Fails("{{ name_rgb }}", 1, 1, NoName("name_rgb"));
  Fails("{{ } }}", 1, 1, NoName("}"));
  Fails("{{ background foreground }}", 1, 1, NotOne("background foreground"));
  Fails("{{  hypr_gradient  border accent  }}", 1, 1, NotOne("hypr_gradient  border accent"));
  Fails("{{ a } }}", 1, 1, NotOne("a }"));
  Fails("{{ mix }}", 1, 1, kMixWords);
  Fails("{{ mix background foreground }}", 1, 1, kMixWords);
  Fails("{{ mix background foreground 15 % }}", 1, 1, kMixWords);
  Fails("{{ mix_strip background 15% }}", 1, 1, kMixWords);
  Fails("{{ mix_rgb background foreground 15% extra }}", 1, 1, kMixWords);
  Fails("{{ mix nope foreground 15% }}", 1, 1, NoColour("nope"));
  Fails("{{ mix background nope 15% }}", 1, 1, NoColour("nope"));
  Fails("{{ mix background_strip foreground 15% }}", 1, 1, NoColour("background_strip"));
  Fails("{{ mix mode foreground 15% }}", 1, 1, NoColour("mode"));
  Fails("{{ mix #ffffff foreground 15% }}", 1, 1, NoColour("#ffffff"));
  Fails("{{ mix background foreground accent }}", 1, 1, NoAmount("accent"));
  // Only the first mistake, at its own line and column; columns count characters.
  Fails("ok {{ background }}\n  {{ nope }} {{ other }}", 2, 3, NoName("nope"));
  Fails("a\r\nb\r\n\t{{ nope }}", 3, 2, NoName("nope"));
  Fails("\xC3\xA9\xE2\x98\x95\xF0\x9F\x8C\x99{{ nope }}", 1, 4, NoName("nope"));
  Fails("\xEF\xBB\xBF{{ nope }}", 1, 1, NoName("nope"));
  Fails("x\xEF\xBB\xBF{{ nope }}", 1, 3, NoName("nope"));
  // A person's text is quoted safely: cut, and nothing in it moves or hides text.
  Fails("{{ " + std::string(100, 'z') + " }}", 1, 1, NoName(std::string(40, 'z') + "\xE2\x80\xA6"));
  Fails("{{ a\xE2\x80\xAE" "b }}", 1, 1, NoName("a b"));
  Fails("{{ a\x1b" "b }}", 1, 1, NoName("a b"));
  Fails("{{ caf\xC3\xA9 }}", 1, 1, NoName("caf\xC3\xA9"));
  // Not UTF-8: where the first bad byte is.
  Fails("ab\ncd\xFF", 2, 3, "the template is not UTF-8 text");
  Fails("\xC0\xAF", 1, 1, "the template is not UTF-8 text");
  Fails("\xED\xA0\x80", 1, 1, "the template is not UTF-8 text");
  Fails("ok \xE2\x98", 1, 4, "the template is not UTF-8 text");
}

void TestFilters() {
  g_section = "filters";
  Gives("{{ black }} {{ black_strip }} {{ black_rgb }}", "#000000 000000 0,0,0");
  Gives("{{ white }} {{ white_strip }} {{ white_rgb }}", "#ffffff ffffff 255,255,255");
  Gives("{{ low }} {{ low_rgb }}", "#010203 1,2,3");
  // A colour is written without its alpha.
  Gives("{{ glass }} {{ glass_strip }} {{ glass_rgb }}", "#102030 102030 16,32,48");
  Gives("{{ mix glass white 0% }} {{ mix_rgb glass glass 50% }}", "#102030 16,32,48");
  // 0, 50 and 100, in every way of writing them.
  for (const char* none : {"0", "0%", "0.0", "0.0%", "00%"}) Gives("{{ mix black white " + std::string(none) + " }}", "#000000");
  for (const char* half : {"50", "50%", "0.5", "0.50", "50.0%", "050%"}) Gives("{{ mix black white " + std::string(half) + " }}", "#808080");
  for (const char* all : {"100", "100%", "1", "1.0", "1.00", "100.0%"}) Gives("{{ mix black white " + std::string(all) + " }}", "#ffffff");
  Gives("{{ mix white black 0% }} {{ mix white black 50% }} {{ mix white black 100% }}", "#ffffff #808080 #000000");
  Gives("{{ mix background foreground 0% }} {{ mix background foreground 100% }}", "#1a1b26 #c0caf5");
  // Past 1 a bare number is a percentage, as Omarchy reads it; decimals count.
  Gives("{{ mix_rgb black white 1.5 }} {{ mix_rgb black white 1% }} {{ mix_rgb black white 0.01 }}", "4,4,4 3,3,3 3,3,3");
  Gives("{{ mix_rgb black white 12.5% }} {{ mix_rgb black white 12.5 }} {{ mix_rgb black white 0.125 }}", "32,32,32 32,32,32 32,32,32");
  Gives("{{ mix_rgb black white 99.9999999999% }}", "255,255,255");
  Gives("{{ mix_rgb black white 0.00000000001 }}", "0,0,0");
  for (const char* bad : {"101", "101%", "100.01%", "150%", "1000%", "-5%", "-0", "+5%", "%", ".5", "5.", "5..0", "1.2.3", "5%%", "1e2", "0x10", "abc", "15px",
                          "1000000000000000000000000%", "0.000000000001", "\xD9\xA5%"}) {
    Fails("{{ mix black white " + std::string(bad) + " }}", 1, 1, NoAmount(bad));
  }
}

// A colors.toml's colour that is not one is left out by its reader, and the template never sees it.
void TestMalformedColours() {
  g_section = "malformed colours";
  const ThemePalette read = ReadPalette(
      "background = \"#101014\"\nforeground = \"#e0e0e0\"\nred = \"#fff\"\ngreen = \"0x00ff00\"\nblue = 5\nyellow = \"#12345g\"\ncyan = \"#abcdef80\"\n");
  PaletteTheme palette;
  std::string error;
  Check(MakePaletteTheme(read, &palette, &error) && read.warnings.size() == 4, "four colours are refused");
  TemplateLook look;
  const TemplateColours colours = MakeTemplateColours(look, palette);
  Gives("{{ red }} {{ green }} {{ blue }} {{ yellow }}", "#f47a7a #8ccf7e #6cb0f5 #e5c463", colours);
  Gives("{{ cyan }} {{ color6 }}", "#abcdef #abcdef", colours);
}

void TestMix(const std::filesystem::path& themes_h) {
  g_section = "mix";
  // themecolor::Mix, as themes.h writes it: the test reads the formula there so that this copy cannot drift from it.
  const std::string source = ReadText(themes_h);
  Check(source.find("return static_cast<uint32_t>(x * (1 - t) + y * t + 0.5);") != std::string::npos, "themecolor::Mix is as copied here");
  auto browser = [](uint32_t x, uint32_t y, double t) { return static_cast<uint32_t>(x * (1 - t) + y * t + 0.5); };
  const std::array<uint32_t, 12> samples = {0, 1, 12, 24, 62, 74, 127, 128, 174, 200, 254, 255};
  size_t wrong = 0, far = 0, core = 0;
  for (uint32_t x : samples) {
    for (uint32_t y : samples) {
      TemplateColours colours;
      colours.colors = {{"a", 0xFF000000u | x << 16 | x << 8 | x}, {"b", 0xFF000000u | y << 16 | y << 8 | y}};
      for (int percent = 0; percent <= 100; ++percent) {
        const RenderedTemplate out = RenderTemplate("{{ mix_rgb a b " + std::to_string(percent) + "% }}", colours);
        const uint32_t exact = (x * static_cast<uint32_t>(100 - percent) + y * static_cast<uint32_t>(percent) + 50) / 100;
        const uint32_t theirs = browser(x, y, percent / 100.0);
        const std::string want = std::to_string(exact) + "," + std::to_string(exact) + "," + std::to_string(exact);
        if (!out.ok || out.output != want) ++wrong;
        if (exact > theirs + 1 || theirs > exact + 1) ++far;
        if ((MixThemeColor(0xFF000000u | x, 0xFF000000u | y, percent) & 0xFF) != exact) ++core;
      }
    }
  }
  Check(wrong == 0, "the exact mix, halves up, for every whole percentage: " + std::to_string(wrong) + " differ");
  Check(far == 0, "within one of the browser's mix, which may round an exact half down");
  Check(core == 0, "and the same as MixThemeColor");
  // An exact half: 12 to 62 at 1% is 12.5.
  TemplateColours half;
  half.colors = {{"a", 0xFF0C0C0Cu}, {"b", 0xFF3E3E3Eu}};
  Gives("{{ mix a b 1% }}", "#0d0d0d", half);
  // Each channel on its own.
  TemplateColours channels;
  channels.colors = {{"a", 0xFF0064C8u}, {"b", 0xFFC86400u}};
  Gives("{{ mix_rgb a b 25% }}", "50,100,150", channels);
}

std::string Hex(uint32_t color) {
  constexpr std::string_view kDigits = "0123456789abcdef";
  std::string out = "#";
  for (int shift = 20; shift >= 0; shift -= 4) out.push_back(kDigits[(color >> shift) & 0xF]);
  return out;
}

TokenValue Colour(std::string name, uint32_t color) {
  TokenValue token;
  token.name = std::move(name);
  token.color = color;
  return token;
}

struct RuleFixture {
  const char* theme;
  bool light;
  uint32_t top, bottom, panel, text, dim, separator, selected, accent;
};
// What each rule set draws with its first shade (themes.h, ResolveTheme), in the mode it starts in. The gradients of Afterglow and Meridian are worked out from
// the shade there; these stand for them.
constexpr std::array<RuleFixture, 6> kRuleFixtures = {{
    {"Prism", false, 0xFF1B1732u, 0xFF0D1C21u, 0xFF0E1018u, 0xFFF4F3EFu, 0xFF979CABu, 0xFF252433u, 0xFF332B66u, 0xFF8B6CFFu},
    {"Afterglow", true, 0xFFD6E5C6u, 0xFFE8EFDFu, 0xFF1E1F24u, 0xFF1B1D22u, 0xFF636A5Eu, 0xFFCDD9C0u, 0xFFF5F8F2u, 0xFF6F8F4Eu},
    {"Afterglow", false, 0xFF2A2E27u, 0xFF232620u, 0xFF24252Au, 0xFFF2F2F4u, 0xFF8E918Cu, 0xFF3B3E38u, 0xFF454941u, 0xFF89988Au},
    {"Lumen", true, 0xFFECECEEu, 0xFFE6E6E9u, 0xFFFAFAFCu, 0xFF1D1D1Fu, 0xFF6E6F75u, 0xFFD9D9DDu, 0xFF0A72E8u, 0xFF0A72E8u},
    {"Eclipse", false, 0xFF000000u, 0xFF000000u, 0xFF050505u, 0xFFE8E8E8u, 0xFF7A7A7Au, 0xFF1A1A1Au, 0xFF1E2A2Fu, 0xFF7FD4FFu},
    {"Meridian", true, 0xFFE7E9EEu, 0xFFDADFE7u, 0xFFFCFCFDu, 0xFF17181Bu, 0xFF75777Du, 0xFFD7D9DDu, 0xFFFFFFFFu, 0xFF5B8FD6u},
}};

// Every ThemeTokens colour and page colour, each a value of its own, with the fixture's where it has one.
TemplateLook LookOf(const RuleFixture& theme) {
  TemplateLook look;
  look.light = theme.light;
  look.name = theme.theme;
  uint32_t n = 0;
  for (const TemplateToken& token : kTemplateTokens) look.colors.push_back(Colour(std::string(token.name), 0xFF700000u + ++n));
  auto set = [&](std::string_view name, uint32_t color) {
    for (TokenValue& token : look.colors) {
      if (token.name == name) token.color = color;
    }
  };
  set("page_top", theme.top);
  set("page_bottom", theme.bottom);
  set("panel", theme.panel);
  set("text", theme.text);
  set("text_dim", theme.dim);
  set("separator", theme.separator);
  set("tab_selected", theme.selected);
  set("accent", theme.accent);
  return look;
}

uint32_t At(const TemplateColours& colours, const std::string& name) {
  const auto found = colours.colors.find(name);
  Check(found != colours.colors.end(), "defines " + name);
  return found == colours.colors.end() ? 0 : found->second;
}

void CheckAllNames(const TemplateColours& colours, const std::string& what) {
  std::set<std::string> want;
  for (const TemplateToken& token : kTemplateTokens) want.insert("crescent_" + std::string(token.name));
  for (std::string_view key : PaletteColorKeys()) want.insert(std::string(key));
  std::string every, gone;
  for (const std::string& name : want) {
    every += "{{ " + name + " }}{{ " + name + "_strip }}{{ " + name + "_rgb }}{{ mix " + name + " " + name + " 30% }}\n";
    const auto found = colours.colors.find(name);
    if (found == colours.colors.end()) gone += " " + name;
    else if ((found->second >> 24) != 0xFF) gone += " see-through:" + name;
  }
  Check(gone.empty(), what + " defines every name, opaque:" + gone);
  Check(colours.colors.size() == want.size(), what + " defines no other name");
  const RenderedTemplate out = RenderTemplate(every, colours);
  Check(out.ok, what + " renders every name in every form: " + out.error.message);
}

void TestRuleThemes() {
  g_section = "rule themes";
  for (const RuleFixture& theme : kRuleFixtures) {
    const std::string what = std::string(theme.theme) + (theme.light ? " light" : " dark");
    const TemplateColours c = MakeTemplateColours(LookOf(theme), std::nullopt);
    CheckAllNames(c, what);
    Check(c.light == theme.light && c.name == theme.theme, what + ": mode and name");
    auto is = [&](const std::string& name, uint32_t want) { Check(At(c, name) == want, what + ": " + name + " is " + Hex(want) + ", not " + Hex(At(c, name))); };
    is("background", theme.top);
    is("dark_background", theme.bottom);
    is("lighter_background", theme.panel);
    is("foreground", theme.text);
    is("dark_foreground", theme.dim);
    is("muted", theme.separator);
    is("selection", theme.selected);
    is("accent", theme.accent);
    is("crescent_page_top", theme.top);
    is("crescent_panel", theme.panel);
    is("crescent_tab_selected", theme.selected);
    // The hues, from the table of the mode.
    for (const TemplateHue& hue : kTemplateHues) is(std::string(hue.name), theme.light ? hue.light : hue.dark);
    // And the rest as for a colors.toml that leaves them out.
    constexpr uint32_t kBlack = 0xFF000000u, kWhite = 0xFFFFFFFFu;
    is("brown", MixThemeColor(At(c, "orange"), kBlack, 50));
    for (const char* hue : {"red", "yellow", "green", "cyan", "blue", "magenta"}) is(std::string("bright_") + hue, MixThemeColor(At(c, hue), kWhite, 20));
    is("darker_background", MixThemeColor(theme.top, kBlack, 50));
    is("light_foreground", theme.text);
    is("bright_foreground", theme.text);
    is("cursor", theme.text);
    is("selection_background", theme.selected);
    is("selection_foreground", theme.text);
    is("purple", At(c, "magenta"));
    is("bright_purple", At(c, "bright_magenta"));
    const std::array<const char*, 16> ansi = {"background", "red",        "green",        "yellow",        "blue",        "magenta",        "cyan",
                                              "foreground", "muted",      "bright_red",   "bright_green",  "bright_yellow", "bright_blue", "bright_magenta",
                                              "bright_cyan", "bright_foreground"};
    for (size_t i = 0; i < ansi.size(); ++i) is("color" + std::to_string(i), At(c, ansi[i]));
    is("bg", theme.top);
    is("dark_bg", theme.bottom);
    is("lighter_bg", theme.panel);
    is("fg", theme.text);
    is("dark_fg", theme.dim);
    is("light_fg", theme.text);
    is("bright_fg", theme.text);
  }
}

void TestTokens() {
  g_section = "tokens";
  // The table against the browser's: every colour a theme may set is named or is left out on purpose.
  std::set<std::string_view> named, order;
  for (const TemplateToken& token : kTemplateTokens) {
    Check(named.insert(token.name).second, "once: " + std::string(token.name));
    // What a colour is laid over is worked out before it.
    Check(token.behind.empty() || token.behind == "page_top" || token.behind == kWindowSurface || order.count(token.behind) == 1, "behind comes first: " + std::string(token.name));
    order.insert(token.name);
  }
  std::set<std::string_view> colours;
  for (const TokenSpec& spec : ThemeTokenSpecs()) {
    if (spec.kind != TokenKind::kColor) continue;
    colours.insert(spec.name);
    const bool hidden = std::find(kUnexportedTokens.begin(), kUnexportedTokens.end(), spec.name) != kUnexportedTokens.end();
    Check(named.count(spec.name) != hidden, "named or left out: " + std::string(spec.name));
  }
  for (std::string_view name : named) Check(colours.count(name) || name.starts_with("page_"), "a token or a page colour: " + std::string(name));
  for (std::string_view page : {"page_top", "page_bottom", "page_text", "page_dim"}) Check(named.count(page) == 1 && !colours.count(page), "a page colour");

  // Each name reads its own token.
  TemplateLook look;
  uint32_t n = 0;
  for (const TemplateToken& token : kTemplateTokens) look.colors.push_back(Colour(std::string(token.name), 0xFF100000u + ++n));
  const TemplateColours each = MakeTemplateColours(look, std::nullopt);
  n = 0;
  for (const TemplateToken& token : kTemplateTokens) {
    ++n;
    Check(At(each, "crescent_" + std::string(token.name)) == 0xFF100000u + n, "its own: " + std::string(token.name));
  }

  // See-through colours are laid over what is behind them.
  TemplateLook glass;
  glass.colors = {Colour("page_top", 0x00404040u),   Colour("page_bottom", 0x80808080u), Colour("panel", 0x80FFFFFFu),
                  Colour("panel_text", 0x80000000u), Colour("page_bar", 0xFF0000FFu),    Colour("page_bar_line", 0x00FFFFFFu),
                  Colour("page_bar_text", 0x33FFFFFFu), Colour("tab_selected", 0xFF00FF00u), Colour("tab_selected_text", 0x80000000u),
                  Colour("accent", 0xFFFF0000u),     Colour("accent_ink", 0x00000000u),  Colour("panel_selected", 0xFF202020u),
                  Colour("panel_selected_text", 0x00ffffffu), Colour("text", 0xFFFFFFFFu), Colour("text", 0x80FFFFFFu), Colour("frame", 0xFF404040u)};
  const TemplateColours laid = MakeTemplateColours(glass, std::nullopt);
  auto is = [&](const std::string& name, uint32_t want) { Check(At(laid, name) == want, name + " is " + Hex(want) + ", not " + Hex(At(laid, name))); };
  is("crescent_page_top", 0xFF404040u);
  is("crescent_page_bottom", 0xFF808080u);
  is("crescent_panel", 0xFFA0A0A0u);        // half white over the page
  is("crescent_panel_text", 0xFF505050u);   // half black over the panel as laid
  is("crescent_page_bar_line", 0xFF0000FFu);  // no line: the bar itself
  is("crescent_page_bar_text", 0xFF3333FFu);
  is("crescent_tab_selected_text", 0xFF007F00u);
  is("crescent_accent_ink", 0xFFFF0000u);
  is("crescent_panel_selected_text", 0xFF202020u);
  is("crescent_text", 0xFFA0A0A0u);     // the last of two is the value
  is("crescent_frame", 0xFF404040u);
  is("foreground", 0xFFA0A0A0u);        // the palette names come from the laid colours
  is("lighter_background", 0xFFA0A0A0u);

  // A sidebar of two colours has its middle half way; one of three keeps its own.
  TemplateLook two;
  two.colors = {Colour("page_top", 0xFF000000u), Colour("sidebar_top", 0xFF000000u), Colour("sidebar_bottom", 0xFF6488C8u)};
  Check(At(MakeTemplateColours(two, std::nullopt), "crescent_sidebar_middle") == 0xFF324464u, "half way");
  two.colors.push_back(Colour("sidebar_middle", 0x00123456u));
  Check(At(MakeTemplateColours(two, std::nullopt), "crescent_sidebar_middle") == 0xFF324464u, "a clear middle is none");
  two.colors.push_back(Colour("sidebar_middle", 0xFF123456u));
  Check(At(MakeTemplateColours(two, std::nullopt), "crescent_sidebar_middle") == 0xFF123456u, "its own middle");
}

// A palette that writes every neutral its own way.
constexpr char kFull[] = R"(accent = "#7aa2f7"
background = "#1a1b26"
dark_background = "#16161e"
darker_background = "#101014"
lighter_background = "#24283b"
foreground = "#c0caf5"
dark_foreground = "#565f89"
light_foreground = "#cfd6f5"
bright_foreground = "#e0e6ff"
selection = "#283457"
muted = "#414868"
red = "#f7768e"
yellow = "#e0af68"
orange = "#ff9e64"
green = "#9ece6a"
cyan = "#7dcfff"
blue = "#7aa2f7"
magenta = "#bb9af7"
brown = "#8c6c3e"
color1 = "#aa0001"
color8 = "#888801"
color9 = "#aa0009"
color15 = "#ffff15"
selection_background = "#335577"
selection_foreground = "#abcdef"
)";

// What each colour is painted on, as README.md lists them; empty where its alpha is dropped. Held apart from kTemplateTokens on purpose.
void TestSurfaces() {
  g_section = "surfaces";
  const std::array<std::pair<std::string_view, std::string_view>, 34> surfaces = {{
      {"sidebar_top", "frame"},      {"sidebar_bottom", "frame"},
      {"sidebar_middle", "frame"},   {"frame", "window"},
      {"toolbar", "frame"},          {"omnibox", "toolbar"},
      {"omnibox_hover", "toolbar"},  {"text", "sidebar_top"},
      {"text_dim", "sidebar_top"},   {"icon", "toolbar"},
      {"separator", "toolbar"},      {"page_bar", "frame"},
      {"page_bar_text", "page_bar"}, {"page_bar_dim", "page_bar"},
      {"page_bar_hover", "page_bar"}, {"page_bar_danger", "page_bar"},
      {"page_bar_line", "page_bar"}, {"tab_selected", "sidebar_top"},
      {"tab_selected_text", "tab_selected"}, {"tab_hover", "sidebar_top"},
      {"tab_text", "sidebar_top"},   {"accent", "sidebar_top"},
      {"accent_ink", "accent"},      {"panel", "page_top"},
      {"panel_line", "panel"},       {"panel_text", "panel"},
      {"panel_dim", "panel"},        {"panel_selected", "panel"},
      {"panel_selected_text", "panel_selected"}, {"panel_button", "panel"},
      {"page_top", ""},              {"page_bottom", ""},
      {"page_text", "page_top"},     {"page_dim", "page_top"},
  }};
  // Every colour opaque and its own, then one at a time half white.
  std::map<std::string_view, uint32_t> solid;
  uint32_t n = 0;
  for (const auto& [name, behind] : surfaces) {
    ++n;
    solid[name] = 0xFF000000u + n * 0x050301u;
  }
  Check(solid.size() == kTemplateTokens.size(), "every colour has its surface here");
  for (const auto& [name, behind] : surfaces) {
    TemplateLook look;
    for (const auto& [other, color] : solid) look.colors.push_back(Colour(std::string(other), other == name ? 0x80FFFFFFu : color));
    // The window is the backdrop itself, white, not one of the colours.
    const uint32_t want = behind.empty() ? 0xFFFFFFFFu : MixThemeColorParts(behind == "window" ? 0xFFFFFFFFu : solid[behind], 0xFFFFFFFFu, 0x80, 255);
    const uint32_t got = At(MakeTemplateColours(look, std::nullopt), "crescent_" + std::string(name));
    Check(got == want, std::string(name) + " is on " + (behind.empty() ? std::string("nothing") : std::string(behind)) + ": " + Hex(want) + ", not " + Hex(got));
  }
  // The selected row of the command bar, over a blue panel on a black page.
  TemplateLook bar;
  bar.colors = {Colour("page_top", 0xFF000000u), Colour("panel", 0xFF0000FFu), Colour("panel_selected", 0x80FFFFFFu),
                Colour("panel_button", 0x80FFFFFFu)};
  const TemplateColours row = MakeTemplateColours(bar, std::nullopt);
  Check(At(row, "crescent_panel_selected") == 0xFF8080FFu && At(row, "crescent_panel_button") == 0xFF8080FFu, "over the panel, not the page");
  // A see-through sidebar over a blue frame, as the theme preview paints it.
  TemplateLook side;
  side.colors = {Colour("page_top", 0xFFFFFFFFu), Colour("frame", 0xFF0000FFu), Colour("sidebar_top", 0x80FFFFFFu),
                 Colour("sidebar_bottom", 0x80FFFFFFu), Colour("sidebar_middle", 0x80FFFFFFu), Colour("tab_text", 0x00000000u)};
  const TemplateColours shown = MakeTemplateColours(side, std::nullopt);
  for (std::string name : {"crescent_sidebar_top", "crescent_sidebar_bottom", "crescent_sidebar_middle", "crescent_tab_text"}) {
    Check(At(shown, name) == 0xFF8080FFu, name + " shows the frame through: " + Hex(At(shown, name)));
  }
  // A see-through frame shows the window under it: white, whatever the page is. A saved Lumen theme with a clear frame (#0000ff00) and a half white sidebar
  // (#ffffff80) is white throughout, as the preview paints it; a half black sidebar is #7f7f7f over the same white, not over the page.
  Check(kWindowBackdrop == 0xFFFFFFFFu, "the window is cleared to white");
  TemplateLook clear;
  clear.colors = {Colour("page_top", 0xFFFFFFFFu), Colour("frame", 0x000000FFu), Colour("sidebar_top", 0x80FFFFFFu), Colour("sidebar_bottom", 0x80FFFFFFu)};
  const TemplateColours white = MakeTemplateColours(clear, std::nullopt);
  Check(At(white, "crescent_frame") == 0xFFFFFFFFu && At(white, "crescent_sidebar_top") == 0xFFFFFFFFu && At(white, "crescent_sidebar_bottom") == 0xFFFFFFFFu,
        "no blue from a clear frame: " + Hex(At(white, "crescent_sidebar_top")));
  for (uint32_t page : {0xFF000000u, 0xFF336699u, 0xFFFFFFFFu}) {
    clear.colors.front() = Colour("page_top", page);
    clear.colors[2] = Colour("sidebar_top", 0x80000000u);
    const TemplateColours over = MakeTemplateColours(clear, std::nullopt);
    Check(At(over, "crescent_frame") == 0xFFFFFFFFu && At(over, "crescent_sidebar_top") == 0xFF7F7F7Fu, "over the window, whatever the page: " + Hex(page));
  }
  // Half see-through, over the same white.
  clear.colors[1] = Colour("frame", 0x80000000u);
  clear.colors[2] = Colour("sidebar_top", 0xFF102030u);
  Check(At(MakeTemplateColours(clear, std::nullopt), "crescent_frame") == 0xFF7F7F7Fu, "half black frame over the window");
  // A frame with no alpha loses nothing.
  clear.colors[1] = Colour("frame", 0xFF204060u);
  Check(At(MakeTemplateColours(clear, std::nullopt), "crescent_frame") == 0xFF204060u, "an opaque frame is its own");
  // The preview works the frame out the same way and paints that one colour: an opaque frame comes out as it is, every channel value of it.
  for (uint32_t value = 0; value < 256; ++value) {
    const uint32_t frame = 0xFF000000u | (value << 16) | ((255 - value) << 8) | ((value * 7) & 0xFF);
    Check(MixThemeColorParts(kWindowBackdrop, frame, frame >> 24, 255) == frame, "an opaque frame is painted as it is: " + Hex(frame));
  }
}

PaletteTheme Made(const std::string& colors) {
  PaletteTheme theme;
  std::string error;
  Check(MakePaletteTheme(ReadPalette(colors), &theme, &error), "a palette to draw: " + error);
  return theme;
}

// The filled palette, every colour opaque: what a template of a palette theme in its own mode has to give.
std::map<std::string, uint32_t, std::less<>> Filled(const std::string& colors) {
  std::map<std::string, uint32_t, std::less<>> filled = ReadPalette(colors).colors;
  for (auto& [name, color] : filled) color |= 0xFF000000u;
  return filled;
}

void TestPaletteThemes() {
  g_section = "palette themes";
  const TemplateLook dark = LookOf(kRuleFixtures[0]);
  const std::array<std::string, 4> palettes = {
      std::string(kFull),
      std::string("color0 = \"#101010\"\ncolor7 = \"#d0d0d0\"\ncolor1 = \"#cc0000\"\ncolor4 = \"#0000cc\"\ncolor8 = \"#666666\"\ncolor9 = \"#ff4444\"\n"),
      std::string("background = \"#101010\"\nforeground = \"#d0d0d0\"\nyellow = \"#ccaa00\"\nbright_red = \"#ff0001\"\n"),
      std::string("bg = \"#101010\"\nfg = \"#d0d0d0\"\npurple = \"#800080\"\nmagenta = \"#ff00ff\"\ncursor = \"#123456\"\n")};
  for (const std::string& colors : palettes) {
    const PaletteTheme palette = Made(colors);
    const TemplateColours c = MakeTemplateColours(dark, palette);
    CheckAllNames(c, "a palette");
    // Every colour the file writes or Omarchy fills in is as it is filled, not as the window's tokens have it.
    for (const auto& [name, color] : Filled(colors)) {
      Check(At(c, name) == color, name + " is the palette's " + Hex(color) + ", not " + Hex(At(c, name)));
    }
    // The window's own tokens keep their names.
    Check(At(c, "crescent_accent") == kRuleFixtures[0].accent && At(c, "crescent_panel") == kRuleFixtures[0].panel, "the tokens are the window's");
  }
  // A hue the palette lacks is the table's; with a yellow, orange is the yellow.
  const TemplateColours few = MakeTemplateColours(dark, Made(palettes[2]));
  Check(At(few, "red") == kTemplateHues[0].dark && At(few, "green") == kTemplateHues[3].dark && At(few, "color2") == kTemplateHues[3].dark, "hues from the table");
  Check(At(few, "orange") == 0xFFCCAA00u && At(few, "bright_red") == 0xFFFF0001u, "orange is the yellow, and what is written stays");
  Check(At(few, "accent") == 0xFFD0D0D0u, "an accent from nothing is the foreground, as the window has it");
  const TemplateColours none = MakeTemplateColours(dark, Made("background = \"#101010\"\nforeground = \"#d0d0d0\"\n"));
  Check(At(none, "orange") == kTemplateHues[2].dark && At(none, "yellow") == kTemplateHues[1].dark, "neither: both from the table");
  Check(At(MakeTemplateColours(dark, Made("background = \"#101010\"\nforeground = \"#d0d0d0\"\norange = \"#c05000\"\n")), "orange") == 0xFFC05000u,
        "an orange without a yellow stays");
  // See-through colours in a colors.toml come out opaque.
  const TemplateColours glass = MakeTemplateColours(dark, Made("background = \"#10101080\"\nforeground = \"#d0d0d040\"\ncolor8 = \"#66666620\"\n"));
  Check(At(glass, "background") == 0xFF101010u && At(glass, "color8") == 0xFF666666u, "opaque");
  // One of the other names too.
  const PaletteTheme veiled = Made("background = \"#101010\"\nforeground = \"#d0d0d0\"\nbrown = \"#80402010\"\n");
  Check(veiled.others == std::vector<std::pair<std::string, uint32_t>>({{"brown", 0xFF804020u}}), "kept opaque");
  Check(BuildSavedPaletteFile(veiled).find("brown = \"#804020\"\n") != std::string::npos, "and saved opaque");

  g_section = "palette in the other mode";
  const PaletteTheme full = Made(kFull);
  TemplateLook light = dark;
  light.light = true;
  const TemplateColours turned = MakeTemplateColours(light, full);
  CheckAllNames(turned, "a turned palette");
  const PaletteTheme want = PaletteInMode(full, true);
  auto is = [&](const std::string& name, uint32_t color) { Check(At(turned, name) == color, name + " is " + Hex(color) + ", not " + Hex(At(turned, name))); };
  Check(turned.light && want.background != full.background, "turned");
  is("background", want.background);
  is("foreground", want.foreground);
  is("color0", want.background);
  is("color7", want.foreground);
  is("color8", want.muted);
  is("color15", want.bright_foreground);
  is("cursor", want.bright_foreground);
  is("selection_background", want.selection);
  is("selection_foreground", want.bright_foreground);
  is("dark_bg", want.dark_background);
  // The accent and the hues stay, as written.
  is("accent", full.accent);
  is("red", 0xFFF7768Eu);
  is("brown", 0xFF8C6C3Eu);
  is("color1", 0xFFAA0001u);
  is("color9", 0xFFAA0009u);
  // A hue from the table is the one of the mode on screen.
  const TemplateColours few_light = MakeTemplateColours(light, Made(palettes[2]));
  Check(At(few_light, "green") == kTemplateHues[3].light, "the light table");

  g_section = "other names";
  Check(Made(palettes[2]).others.empty(), "none that filling would not give");
  const std::vector<std::pair<std::string, uint32_t>> others = {{"brown", 0xFF8C6C3Eu},
                                                                {"color1", 0xFFAA0001u},
                                                                {"color15", 0xFFFFFF15u},
                                                                {"color8", 0xFF888801u},
                                                                {"selection_background", 0xFF335577u},
                                                                {"selection_foreground", 0xFFABCDEFu}};
  // color9 is not among them: a palette with no bright_red takes it from color9, so it is a hue's.
  Check(full.others == others, "those the file writes its own way, in the order of their names");
  Check(Made(kFull) == full && !(Made("background = \"#101010\"\nforeground = \"#d0d0d0\"\ncolor8 = \"#777777\"\nmuted = \"#666666\"\n") ==
                                 Made("background = \"#101010\"\nforeground = \"#d0d0d0\"\nmuted = \"#666666\"\n")),
        "a change to one of them is a change to the theme");
  // Save as Theme keeps them.
  for (const std::string& colors : palettes) {
    const PaletteTheme palette = Made(colors);
    const std::string saved = BuildSavedPaletteFile(palette);
    Check(Made(saved) == palette, "the saved colors.toml reads back as the palette");
    Check(MakeTemplateColours(dark, Made(saved)) == MakeTemplateColours(dark, palette), "and fills templates the same");
  }
}

void TestHues(const std::filesystem::path& readme) {
  g_section = "hue table";
  const std::string text = ReadText(readme);
  const std::string head = "| Hue | Dark | Light |\n| --- | --- | --- |\n";
  const size_t start = text.find(head);
  Check(start != std::string::npos, "README.md has the table");
  if (start == std::string::npos) return;
  std::string rows;
  for (const TemplateHue& hue : kTemplateHues) rows += "| " + std::string(hue.name) + " | `" + Hex(hue.dark) + "` | `" + Hex(hue.light) + "` |\n";
  Check(text.compare(start + head.size(), rows.size() + 1, rows + "\n") == 0, "and it is kTemplateHues, row for row:\n" + rows);
  const std::array<std::string_view, 7> names = {"red", "yellow", "orange", "green", "cyan", "blue", "magenta"};
  for (size_t i = 0; i < names.size(); ++i) Check(kTemplateHues[i].name == names[i], "every base hue: " + std::string(names[i]));
  // Each reads on the surfaces of its mode: the ends of the rule themes' sidebars and panels.
  for (const TemplateHue& hue : kTemplateHues) {
    for (uint32_t surface : {0xFF000000u, 0xFF1B1732u, 0xFF24252Au}) Check(ThemeContrast(hue.dark, surface) >= 4.5, "dark " + std::string(hue.name));
    for (uint32_t surface : {0xFFFFFFFFu, 0xFFE6E6E9u}) Check(ThemeContrast(hue.light, surface) >= 4.5, "light " + std::string(hue.name));
  }
}

void TestFiles() {
  g_section = "files";
  Check(ThemeTemplateOutputName("obsidian.css.tpl") == "obsidian.css", "the name without .tpl");
  Check(ThemeTemplateOutputName("a.tpl") == "a" && ThemeTemplateOutputName("a b \xC3\xA9.tpl") == "a b \xC3\xA9" && ThemeTemplateOutputName("a.tpl.tpl") == "a.tpl",
        "any plain name");
  for (std::string_view bad : {"", ".tpl", "a", "a.css", "a.TPL", "atpl", ".hidden.tpl", "..tpl", "../a.tpl", "a/b.tpl", "a\\b.tpl", "a\nb.tpl", "a\x7f.tpl"}) {
    Check(!ThemeTemplateOutputName(bad), "not a template: " + std::string(bad));
  }
  Check(!ThemeTemplateOutputName(std::string_view("a\0.tpl", 6)), "no NUL");
  const ThemeTemplateFiles some = SelectThemeTemplates({"c.tpl", "README", ".x.tpl", "a.tpl", "B.tpl"});
  Check(some.read == std::vector<std::string>({"B.tpl", "a.tpl", "c.tpl"}) && some.over.empty(), "the templates, in byte order");
  Check(some.warnings.empty() && some.more_warnings == 0, "nothing to say");
  std::vector<std::string> many;
  for (int i = 69; i >= 0; --i) many.push_back(std::string("t") + static_cast<char>('0' + i / 10) + static_cast<char>('0' + i % 10) + ".tpl");
  many.push_back("a.txt");
  const ThemeTemplateFiles cut = SelectThemeTemplates(many);
  Check(cut.read.size() == kMaxThemeTemplates && cut.read.front() == "t00.tpl" && cut.read.back() == "t63.tpl", "the first 64 by name");
  Check(cut.over == std::vector<std::string>({"t64.tpl", "t65.tpl", "t66.tpl", "t67.tpl", "t68.tpl", "t69.tpl"}), "and the ones left out");
}

// An output name is one file on every system.
void TestSafeNames() {
  g_section = "safe names";
  // Another file's name once Windows has dropped the end, a device's, a stream, bytes that are no text, and characters that show nothing or turn text round.
  const std::array<std::string_view, 46> unsafe = {
      "colors.css..tpl", "colors.css .tpl", "a..tpl", "a .tpl", "CON.tpl", "con.tpl", "Con.css.tpl", "PRN.tpl", "AUX.txt.tpl", "NUL.tpl",
      "nul.tar.gz.tpl", "CONIN$.tpl", "conout$.tpl", "COM0.tpl", "COM1.tpl", "com9.css.tpl", "LPT1.tpl", "lpt9.tpl", "CON .txt.tpl", "COM\xC2\xB9.tpl",
      "COM\xC2\xB2.tpl", "LPT\xC2\xB3.css.tpl", "a:b.tpl", ":.tpl", "a\xFF.tpl", "a\xC3.tpl", "\xED\xA0\x80.tpl", "\xC0\xAF.tpl",
      "a\x01.tpl", "a\x1f.tpl", "a\xC2\x80.tpl", "a\xC2\x9F.tpl", "a\xC2\xAD.tpl", "a\xD8\x80.tpl", "a\xD8\x9C.tpl", "a\xE2\x80\x8B.tpl",
      "a\xE2\x80\x8F.tpl", "a\xE2\x80\xAE.tpl", "a\xE2\x81\xA0.tpl", "a\xE2\x81\xA9.tpl", "a\xEF\xBB\xBF.tpl", "a\xEF\xBF\xB9.tpl",
      "a\xF0\x91\x82\xBD.tpl", "a\xF0\x9D\x85\xB3.tpl", "a\xF3\xA0\x80\x81.tpl", "a\xF3\xA0\x81\xBF.tpl"};
  for (std::string_view name : unsafe) Check(!ThemeTemplateOutputName(name), "not a safe name: " + std::string(name));
  // Close to each of those, and safe.
  for (std::string_view name : {"console.tpl", "co.tpl", "com.tpl", "com10.tpl", "comA.tpl", "lpt.tpl", "lptx.css.tpl", "xcon.tpl", "a.con.tpl", "nul_.tpl",
                                " a.tpl", "a b.c.tpl", "a\xC2\xA0.tpl", "a\xC2\xA1.tpl", "a\xE2\x80\x90.tpl", "a\xF0\x9F\x8C\x99.tpl",
                                "COM\xC2\xB4.tpl"}) {
    Check(ThemeTemplateOutputName(name).has_value(), "a safe name: " + std::string(name));
  }

  // The other characters Windows keeps for itself.
  Check(!ThemeTemplateOutputName("a<b.tpl"), "a less-than sign");
  Check(!ThemeTemplateOutputName("a>b.tpl"), "a greater-than sign");
  Check(!ThemeTemplateOutputName("a\"b.tpl"), "a double quote");
  Check(!ThemeTemplateOutputName("a|b.tpl"), "a bar");
  Check(!ThemeTemplateOutputName("a?b.tpl"), "a question mark");
  Check(!ThemeTemplateOutputName("a*b.tpl"), "a star");
  Check(ThemeTemplateOutputName("a'b (1) [2] {3} & % # ! = + , ; @ ~ ^ `.tpl").has_value(), "the signs a name may hold");

  // Names that differ only in case are one file on some volumes: the first in byte order is taken.
  const ThemeTemplateFiles twins = SelectThemeTemplates({"colors.css.tpl", "Colors.css.tpl", "a.tpl", "COLORS.CSS.tpl"});
  Check(twins.read == std::vector<std::string>({"COLORS.CSS.tpl", "a.tpl"}), "the first of the twins in byte order");
  const std::vector<std::string> said = {"\"Colors.css.tpl\" is left out: it would write the same file as \"COLORS.CSS.tpl\"",
                                         "\"colors.css.tpl\" is left out: it would write the same file as \"COLORS.CSS.tpl\""};
  Check(twins.warnings == said, "the others are told why");
  // Only ASCII case: what else is one file is for the system that writes it.
  Check(SelectThemeTemplates({"\xC3\x89.tpl", "\xC3\xA9.tpl"}).read.size() == 2, "letters beyond ASCII are apart");
  // A twin takes no place among the first 64.
  std::vector<std::string> full = {"A.tpl", "a.tpl"};
  for (int i = 0; i < 63; ++i) full.push_back(std::string("b") + static_cast<char>('0' + i / 10) + static_cast<char>('0' + i % 10) + ".tpl");
  const ThemeTemplateFiles kept = SelectThemeTemplates(full);
  Check(kept.read.size() == kMaxThemeTemplates && kept.over.empty(), "a twin takes no place");

  // What is passed over for its name is said, except of hidden files and of other files.
  const ThemeTemplateFiles bad = SelectThemeTemplates({"nul.tpl", "x..tpl", "a\xFF.tpl", ".hidden.tpl", "a:b", "notes."});
  const std::string why = " is left out: without .tpl it is not a safe file name";
  Check(bad.read.empty() && bad.warnings == std::vector<std::string>({"\"a?.tpl\"" + why, "\"nul.tpl\"" + why, "\"x..tpl\"" + why}), "why they are left out");
  // A warning never holds a control or format character as it is.
  const ThemeTemplateFiles hidden =
      SelectThemeTemplates({"a\xEF\xBF\xB9.tpl", "b\n.tpl", "c\xF3\xA0\x80\x81.tpl", "d\xD8\x80.tpl", "e\x7f\xE2\x80\xAE.tpl", "f\x01\xFF.tpl"});
  const std::vector<std::string> written = {"\"a\\u{FFF9}.tpl\"" + why,          "\"b\\u{000A}.tpl\"" + why, "\"c\\u{E0001}.tpl\"" + why,
                                            "\"d\\u{0600}.tpl\"" + why,          "\"e\\u{007F}\\u{202E}.tpl\"" + why,
                                            "\"f\\u{0001}?.tpl\"" + why};
  Check(hidden.warnings == written, "each is written out" + (hidden.warnings.empty() ? std::string() : ": " + hidden.warnings.front()));
  auto said_of = [&](const std::string& name) {
    const ThemeTemplateFiles one = SelectThemeTemplates({name});
    return one.warnings.size() == 1 ? one.warnings.front() : std::string("nothing");
  };
  auto shows = [&](const std::string& name, const std::string& shown) {
    const std::string got = said_of(name);
    Check(got == "\"" + shown + "\"" + why, "it shows as " + shown + ", not as " + got);
  };
  const std::string dots = "\xE2\x80\xA6", bad_character = "\xEF\xBF\xB9", escaped = "\\u{FFF9}";
  // A long name is cut between characters and escapes, never inside one.
  shows(std::string(37, 'a') + bad_character + ".tpl", std::string(37, 'a') + escaped + dots);
  shows(std::string(39, 'a') + bad_character + ".tpl", std::string(39, 'a') + escaped + dots);
  shows(std::string(40, 'a') + bad_character + ".tpl", std::string(40, 'a') + dots);
  shows(std::string(39, 'a') + "\xC3\xA9|.tpl", std::string(39, 'a') + "\xC3\xA9" + dots);
  // A byte that is part of no character is a ? of its own, and what is around it stays.
  shows(bad_character + "\xFF.tpl", escaped + "?.tpl");
  shows("\xFF\xC3\xA9.tpl", "?\xC3\xA9.tpl");
  shows("x\xE2\x80.tpl", "x??.tpl");
  shows("x\xED\xA0\x80.tpl", "x???.tpl");
  // The line and paragraph separators move text too.
  shows("a\xE2\x80\xA8\xE2\x80\xA9|.tpl", "a\\u{2028}\\u{2029}|.tpl");
  std::vector<std::string> flood;
  for (int i = 0; i < 25; ++i) flood.push_back(std::string("con.") + static_cast<char>('a' + i) + ".tpl");
  const ThemeTemplateFiles many = SelectThemeTemplates(flood);
  Check(many.warnings.size() == kMaxThemeWarnings && many.more_warnings == 25 - kMaxThemeWarnings, "the first warnings, and how many more");
}

std::string Utf8(uint32_t code) {
  auto byte = [](uint32_t value) { return static_cast<char>(value); };
  if (code < 0x80) return {byte(code)};
  if (code < 0x800) return {byte(0xC0 | (code >> 6)), byte(0x80 | (code & 0x3F))};
  if (code < 0x10000) return {byte(0xE0 | (code >> 12)), byte(0x80 | ((code >> 6) & 0x3F)), byte(0x80 | (code & 0x3F))};
  return {byte(0xF0 | (code >> 18)), byte(0x80 | ((code >> 12) & 0x3F)), byte(0x80 | ((code >> 6) & 0x3F)), byte(0x80 | (code & 0x3F))};
}

// Every run of controls and format characters (Unicode's Cc and Cf, and the whole tag block): both ends are refused in a name, what is either side of it is not.
void TestControlRuns() {
  g_section = "control runs";
  const std::array<std::pair<uint32_t, uint32_t>, 22> runs = {{
      {0x0000, 0x001F},   {0x007F, 0x009F},   {0x00AD, 0x00AD},   {0x0600, 0x0605},   {0x061C, 0x061C},   {0x06DD, 0x06DD},
      {0x070F, 0x070F},   {0x0890, 0x0891},   {0x08E2, 0x08E2},   {0x180E, 0x180E},   {0x200B, 0x200F},   {0x202A, 0x202E},
      {0x2060, 0x2064},   {0x2066, 0x206F},   {0xFEFF, 0xFEFF},   {0xFFF9, 0xFFFB},   {0x110BD, 0x110BD}, {0x110CD, 0x110CD},
      {0x13430, 0x1343F}, {0x1BCA0, 0x1BCA3}, {0x1D173, 0x1D17A}, {0xE0000, 0xE007F},
  }};
  auto taken = [](uint32_t code) { return ThemeTemplateOutputName("a" + Utf8(code) + "b.tpl").has_value(); };
  for (const auto& [first, last] : runs) {
    const std::string run = "the run from " + std::to_string(first);
    Check(!taken(first) && !taken(last), run + " is refused");
    Check((first == 0 || taken(first - 1)) && taken(last + 1), run + " and no more");
  }
}

// {{ name }} is the name as it is; {{ name_json }} is it as a JSON string.
void TestNames() {
  g_section = "names";
  TemplateColours quoted = Plain();
  quoted.name = "Night \"Blue\"";
  Gives("{\"name\":{{ name_json }}}", "{\"name\":\"Night \\\"Blue\\\"\"}", quoted);
  Gives("{{name}}", "Night \"Blue\"", quoted);
  Gives("{{ name_json }}", "\"Harbor\"");
  TemplateColours odd = Plain();
  odd.name = std::string("a\\b/c\n\r\t\x01\x1f", 10) + std::string(1, '\0') + "\x7f\xC2\x80\xC2\x85\xC2\x9F\xC2\xA0\xC2\xA9 \xC3\xA9\xF0\x9F\x8C\x99";
  Gives("{{ name_json }}",
        "\"a\\\\b/c\\u000a\\u000d\\u0009\\u0001\\u001f\\u0000\\u007f\\u0080\\u0085\\u009f\xC2\xA0\xC2\xA9 \xC3\xA9\xF0\x9F\x8C\x99\"", odd);
  Gives("{{ name }}", odd.name, odd);
  TemplateColours nameless = Plain();
  nameless.name.clear();
  Gives("{{ name_json }}", "\"\"", nameless);
  Fails("{{ name_json_rgb }}", 1, 1, NoName("name_json_rgb"));
  Fails("{{ name_strip }}", 1, 1, NoName("name_strip"));

  // A name that is not UTF-8 fails where it is asked for, and only there.
  TemplateColours broken = Plain();
  broken.name = "a\xFF";
  for (std::string_view text : {"x {{ name }}", "x {{ name_json }}"}) {
    const RenderedTemplate out = RenderTemplate(text, broken);
    Check(!out.ok && out.output.empty() && out.error.column == 3 && out.error.message == "the theme's name is not UTF-8 text", "a name of broken text");
  }
  Gives("{{ background }}", "#1a1b26", broken);

  // The limit counts the JSON string, not the name.
  TemplateColours fits = Plain();
  fits.name = std::string(kMaxThemeTemplateOutputBytes - 2, 'n');
  const RenderedTemplate full = RenderTemplate("{{ name_json }}", fits);
  Check(full.ok && full.output.size() == kMaxThemeTemplateOutputBytes, "a string of exactly 1 MiB");
  for (const std::string& name : {fits.name + "n", std::string(kMaxThemeTemplateOutputBytes / 2, '"')}) {
    TemplateColours over = Plain();
    over.name = name;
    const RenderedTemplate out = RenderTemplate("{{ name_json }}", over);
    Check(!out.ok && out.output.empty() && out.error.message == "the output is larger than 1 MiB", "a string over the limit");
  }
}

// What goes over is measured, never built.
void TestMeasured() {
  g_section = "measured";
  const std::string too_large = "the output is larger than 1 MiB";
  auto fails_at = [&](const std::string& text, const TemplateColours& colours, size_t line, size_t column, const std::string& what) {
    const RenderedTemplate out = RenderTemplate(text, colours);
    Check(!out.ok && out.output.empty() && out.error.line == line && out.error.column == column && out.error.message == too_large,
          what + ": got " + std::to_string(out.error.line) + ":" + std::to_string(out.error.column) + " " + out.error.message);
  };
  TemplateColours big = Plain();
  big.name = std::string(1024, 'n');
  std::string names;
  for (int i = 0; i < 1024; ++i) names += "{{name}}";
  // The first character that does not fit, in the literal it is in.
  fails_at(names + "xyz", big, 1, 1024 * 8 + 1, "the first byte over, not the end of its text");
  std::string most = names.substr(0, 1023 * 8);  // 1 KiB short
  const size_t after = 1023 * 8;
  fails_at(most + std::string(1023, 'a') + "bcd", big, 1, after + 1025, "the second byte of a literal that crosses");
  fails_at(most + std::string(1023, 'a') + "\xC3\xA9z", big, 1, after + 1024, "a character cut by the limit");
  fails_at(most + std::string(1022, 'a') + "\xF0\x9F\x8C\x99z", big, 1, after + 1023, "a four byte character cut by the limit");
  fails_at(most + std::string(1000, 'a') + "\n" + std::string(100, 'b'), big, 2, 24, "on its own line");
  fails_at(names + "{ x", big, 1, 1024 * 8 + 1, "a brace of its own");
  // An escape writes two braces of the source: the one that does not fit is named.
  fails_at(names + "\\{{", big, 1, 1024 * 8 + 2, "an escape with no room: its first brace");
  fails_at(most + std::string(1023, 'a') + "\\{{", big, 1, after + 1026, "an escape with room for one: its second brace");
  fails_at(names + "{{ mode }}", big, 1, 1024 * 8 + 1, "a placeholder");

  // Nothing is written of what does not fit, and a name that could not fit is not gone over.
  auto cost = [](std::string_view text, const TemplateColours& colours, std::string_view error) {
    RenderStats stats;
    const RenderedTemplate out = RenderTemplate(text, colours, &stats);
    Check(out.error.message == error && out.ok == error.empty() && stats.written == out.output.size(),
          "\"" + Cut(std::string(text)) + "\" ends with \"" + out.error.message + "\"");
    return stats;
  };
  const std::string not_text = "the theme's name is not UTF-8 text";
  TemplateColours huge = Plain();
  huge.name = "\xFF" + std::string(32u * 1024 * 1024, 'n');
  for (std::string_view text : {"{{name}}", "{{ name_json }}", "a {{ name }} b"}) {
    const RenderStats stats = cost(text, huge, too_large);
    Check(stats.reserved == 0 && stats.written == 0 && stats.name_checked == 0, "nothing done with a long name: " + std::to_string(stats.name_checked));
  }
  // The quotes of a JSON string count before the name is looked at.
  TemplateColours edge = Plain();
  edge.name = "\xFF" + std::string(kMaxThemeTemplateOutputBytes - 2, 'n');  // one byte short of the limit
  Check(cost("{{ name_json }}", edge, too_large).name_checked == 0, "no room for the quotes");
  Check(cost("{{ name }}", edge, not_text).name_checked == 1, "room for the name itself");
  edge.name.pop_back();
  Check(cost("{{ name_json }}", edge, not_text).name_checked == 1, "room for both quotes");
  // What is looked at is counted to the byte that settles it.
  for (const auto& [name, looked] : std::initializer_list<std::pair<std::string_view, size_t>>{
           {"\xFF", 1}, {"ab\xF5 cd", 3}, {"ab\x80 cd", 3}, {"ab\xE2( cd", 4}, {"ab\xE2\x80( cd", 5}, {"\xC3\xA9\xF0\x9F\x8C\x99\xC0\xAF cd", 7},
           // A second byte out of its range is the last byte looked at: E0 takes A0 to BF, ED 80 to 9F, F0 90 to BF, F4 80 to 8F, and C0, C1 take none.
           {"ab\xE0\x80\x80 cd", 4}, {"ab\xE0\x9F\xBF cd", 4}, {"\xED\xA0\x80 cd", 2}, {"\xED\xBF\xBF cd", 2}, {"\xF0\x80\x80\x80 cd", 2},
           {"\xF0\x8F\xBF\xBF cd", 2}, {"\xF4\x90\x80\x80 cd", 2}, {"\xF4\xBF\xBF\xBF cd", 2}, {"\xC0\xAF cd", 1}, {"\xC1\xBF cd", 1},
           // A byte past BF is no continuation, in the second place or a later one.
           {"ab\xE2\xC3\xA9 cd", 4}, {"ab\xE2\xFF\xA9 cd", 4}, {"ab\xE2\x80\xC3 cd", 5}, {"ab\xF0\x90\x80\xFF cd", 6}, {"\xC3\xC3", 2}}) {
    TemplateColours broken = Plain();
    broken.name = std::string(name) + std::string(100, 'a');
    for (std::string_view text : {"{{ name }}", "{{ name_json }}"}) {
      const size_t got = cost(text, broken, not_text).name_checked;
      Check(got == looked, "looked at " + std::to_string(looked) + " bytes, not " + std::to_string(got));
    }
  }
  // The edges of the ranges that do hold: each byte of them is looked at once, and the name is written as it is.
  TemplateColours edges = Plain();
  edges.name = "\xC2\x80\xDF\xBF\xE0\xA0\x80\xED\x9F\xBF\xEE\x80\x80\xEF\xBF\xBF\xF0\x90\x80\x80\xF4\x8F\xBF\xBF";
  const RenderStats plain_edges = cost("{{ name }}", edges, "");
  Check(plain_edges.name_checked == edges.name.size(), "every byte once: " + std::to_string(plain_edges.name_checked));
  const RenderedTemplate edge_out = RenderTemplate("{{ name_json }}", edges);
  Check(edge_out.ok && edge_out.output == "\"\\u0080" + edges.name.substr(2) + "\"", "the edges are characters");
  RenderStats edge_stats;
  RenderTemplate("{{ name }}{{ name_json }}{{ name_json }}", edges, &edge_stats);
  Check(edge_stats.name_checked == 2 * edges.name.size(), "one check and one measure: " + std::to_string(edge_stats.name_checked));
  TemplateColours cut = Plain();
  cut.name = "ab\xE2\x80";  // a character the name ends in the middle of
  Check(cost("{{ name }}", cut, not_text).name_checked == 4, "no further than the name");
  // It is sure not to fit once what has been given, and a byte for each byte to come, is too much.
  TemplateColours early = Plain();
  early.name = "\"" + std::string(kMaxThemeTemplateOutputBytes - 3, 'n');
  Check(cost("{{ name_json }}", early, too_large).name_checked == 1, "one quote settles it");
  early.name.back() = '\xFF';
  Check(cost("{{ name_json }}", early, too_large).name_checked == 1, "and nothing after it is read");
  early.name = "\"" + std::string(kMaxThemeTemplateOutputBytes - 4, 'n');
  Check(cost("{{ name_json }}", early, "").written == kMaxThemeTemplateOutputBytes, "a byte less fits exactly");
  // Escapes are measured until they pass the room there is.
  TemplateColours quotes = Plain();
  quotes.name = std::string(600u * 1024, '"');
  const RenderStats stopped = cost("{{ name_json }}", quotes, too_large);
  Check(stopped.name_checked == kMaxThemeTemplateOutputBytes - quotes.name.size() - 1 && stopped.written == 0,
        "measured no further than the room: " + std::to_string(stopped.name_checked));
  // Checked once and measured once, however often it is written.
  TemplateColours twice = Plain();
  twice.name = "Night \"Blue\"";
  const RenderStats once = cost("{{ name_json }} {{ name }} {{ name_json }}", twice, "");
  Check(once.name_checked == twice.name.size(), "one look does for both: " + std::to_string(once.name_checked));
  const RenderStats after_plain = cost("{{ name }} {{ name_json }} {{ name_json }} {{ name }}", twice, "");
  Check(after_plain.name_checked == 2 * twice.name.size(), "one check and one measure: " + std::to_string(after_plain.name_checked));
  Check(cost("{{name}}{{name}}", twice, "").name_checked == twice.name.size(), "a plain name is not measured");
  Check(cost("{{ background }}", twice, "").name_checked == 0, "a name not asked for is not looked at");
  // What was measured for the first is what the second is held to.
  quotes.name = std::string(300u * 1024, '"');
  const RenderStats second = cost("{{ name_json }}{{ name_json }}", quotes, too_large);
  Check(second.name_checked == quotes.name.size() && second.written == 0, "measured once: " + std::to_string(second.name_checked));
  fails_at("{{ name_json }}{{ name_json }}", quotes, 1, 16, "the second does not fit");

  // What does fit is written into room asked for once; a template that does not writes nothing.
  TemplateColours long_name = Plain();
  long_name.name = std::string(999, 'n');
  std::string thousand;
  for (int i = 0; i < 1000; ++i) thousand += "{{name}}";
  const RenderStats full = cost(thousand, long_name, "");
  Check(full.written == 999000 && full.reserved >= full.written && full.reserved <= full.written + 64,
        "the room is the output's, rounded up at most: " + std::to_string(full.reserved));
  const RenderStats late = cost("x" + names, big, too_large);
  Check(late.reserved == 0 && late.written == 0, "nothing written of what does not fit: " + std::to_string(late.written));

  // A placeholder of very many words is refused, as one of a few too many is.
  std::string words = "{{";
  while (words.size() + 4 <= kMaxThemeTemplateBytes) words += " a";
  words += "}}";
  const RenderedTemplate crowded = RenderTemplate(words, Plain());
  Check(!crowded.ok && crowded.error.column == 1, "very many words");
  Fails("{{ mix a b c d e f }}", 1, 1, kMixWords);
  Fails("{{ a b c d e f }}", 1, 1, NotOne("a b c d e f"));
}

void TestHostile() {
  g_section = "hostile";
  // The template's limit, both sides.
  Gives(std::string(kMaxThemeTemplateBytes, 'a'), std::string(kMaxThemeTemplateBytes, 'a'));
  Fails(std::string(kMaxThemeTemplateBytes + 1, 'a'), 1, 1, "the template is larger than 256 KiB");
  Fails(std::string(kMaxThemeTemplateBytes + 1, '{'), 1, 1, "the template is larger than 256 KiB");
  // The output's limit, both sides: a long name grows a small template.
  TemplateColours big = Plain();
  big.name = std::string(1024, 'n');
  std::string names;
  for (int i = 0; i < 1024; ++i) names += "{{name}}";
  const RenderedTemplate full = RenderTemplate(names, big);
  Check(full.ok && full.output.size() == kMaxThemeTemplateOutputBytes, "exactly 1 MiB");
  for (const std::string& more : {names + "x", names + "{{name}}", "x" + names}) {
    const RenderedTemplate out = RenderTemplate(more, big);
    Check(!out.ok && out.output.empty() && out.error.message == "the output is larger than 1 MiB", "a byte over");
  }
  const RenderedTemplate where = RenderTemplate("\n" + names, big);
  Check(!where.ok && where.error.line == 2 && where.error.column == 1023 * 8 + 1, "where it went over");

  // Braces without end, nesting and unclosed placeholders: one error, found once.
  const size_t half = kMaxThemeTemplateBytes / 2;
  Fails(std::string(kMaxThemeTemplateBytes, '{'), 1, kMaxThemeTemplateBytes - 1, kUnclosed);
  Gives(std::string(kMaxThemeTemplateBytes, '}'), std::string(kMaxThemeTemplateBytes, '}'));
  std::string nested;
  while (nested.size() + 6 <= half) nested += "{{ ";
  while (nested.size() + 3 <= kMaxThemeTemplateBytes) nested += " }}";
  Fails(nested, 1, 1, kUnclosed);
  Fails("{{" + std::string(kMaxThemeTemplateBytes - 2, ' '), 1, 1, kUnclosed);
  Fails("{{" + std::string(half, ' ') + "background" + std::string(half - 20, ' ') + "x}}", 1, 1,
        NotOne("background" + std::string(30, ' ') + "\xE2\x80\xA6"));
  std::string escapes, opened;
  while (escapes.size() + 3 <= kMaxThemeTemplateBytes) {
    escapes += "\\{{";
    opened += "{{";
  }
  Gives(escapes, opened);
  // Many placeholders.
  std::string repeated, want;
  while (repeated.size() + 16 <= kMaxThemeTemplateBytes) {
    repeated += "{{ background }}";
    want += "#1a1b26";
  }
  Gives(repeated, want);
  // Unicode around and inside.
  Gives("\xE6\x97\xA5 {{ name }} \xF0\x9F\x8C\x99\xE2\x80\xAE", "\xE6\x97\xA5 Harbor \xF0\x9F\x8C\x99\xE2\x80\xAE");
  // A no-break space is not a space between words.
  Fails("{{\xC2\xA0" "background }}", 1, 1, NoName("\xC2\xA0" "background"));

  // Random pieces: an output or one error with a place, never both, and no output longer than the pieces can make it.
  g_section = "fuzz";
  const std::array<std::string_view, 22> pieces = {"{{", "}}", "{", "}", "\\", " ", "\n", "mix", "mix_rgb", "background", "foreground", "_strip",
                                                   "_rgb", "15%", "0.5", "name", "mode", "\xC3\xA9", "\xFF", "x", "200%", "\r\n"};
  const TemplateColours colours = Plain();
  uint32_t seed = 2026;
  auto next = [&seed] {
    seed = seed * 1103515245u + 12345u;
    return seed >> 16;
  };
  size_t good = 0, bad = 0, wrong = 0;
  for (int round = 0; round < 20000; ++round) {
    std::string text;
    for (uint32_t i = next() % 24; i > 0; --i) text += pieces[next() % pieces.size()];
    const RenderedTemplate out = RenderTemplate(text, colours);
    if (out.ok) {
      ++good;
      if (out.output.size() > text.size() * 2 || !out.error.message.empty()) ++wrong;
      if (text.find("{{") == std::string::npos && out.output != text) ++wrong;
    } else {
      ++bad;
      if (!out.output.empty() || out.error.line == 0 || out.error.column == 0 || out.error.message.empty()) ++wrong;
    }
  }
  Check(wrong == 0 && good > 1000 && bad > 1000, "random input: " + std::to_string(good) + " rendered, " + std::to_string(bad) + " refused, " +
                                                     std::to_string(wrong) + " wrong");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) {
    std::fprintf(stderr, "usage: %s <README.md> <themes.h>\n", argv[0]);
    return 2;
  }
  TestForms();
  TestErrors();
  TestFilters();
  TestMalformedColours();
  TestMix(argv[2]);
  TestRuleThemes();
  TestTokens();
  TestPaletteThemes();
  TestHues(argv[1]);
  TestSurfaces();
  TestFiles();
  TestSafeNames();
  TestControlRuns();
  TestNames();
  TestMeasured();
  TestHostile();
  if (g_failures != 0) {
    std::fprintf(stderr, "%d of %d checks failed\n", g_failures, g_checks);
    return 1;
  }
  std::printf("%d checks passed\n", g_checks);
  return 0;
}
