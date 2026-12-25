// Copyright 2026 Crescent Authors. MIT License.
// The command bar's look (crescent/command_bar_look.h, docs/manual/themes.md "The command bar"):
//   * whose theme a bar shows: the window's active Space, and the Profile's in a private or Guest window and in one without Spaces;
//   * every shipped theme, shade and mode paints its bar pixel for pixel as it did before the bar's edge became tokens, at both scale factors;
//   * a line of one, two or three colours along the top or all round, no line and no outline, and nothing painted outside the bounds;
//   * the 3 : 1 rule of the outline, what is drawn where a colour falls short and what the editor says then; Increase Contrast and Reduce Transparency;
//   * what the Space theme editor's controls make of a look.
#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/values.h"
#include "cc/paint/paint_flags.h"
#include "crescent/command_bar_look.h"
#include "crescent/prism_mark.h"
#include "crescent/theme_test_support.h"
#include "crescent/themes.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "third_party/skia/include/core/SkPath.h"
#include "third_party/skia/include/core/SkRRect.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/geometry/skia_conversions.h"

namespace {

using crescent::AppearanceMode;
using crescent::BarLine;
using crescent::BarLineColors;
using crescent::BarLineEdge;
using crescent::BarOutlineFrom;
using crescent::CommandBarLook;
using crescent::CommandBarLookFor;
using crescent::PrismColor;
using crescent::Theme;
using crescent::ThemeSettings;
using crescent::ThemeTokens;
namespace config = crescent::config;
namespace themecolor = crescent::themecolor;

int checks = 0;
int failures = 0;
void Require(bool ok, const std::string& what) {
  ++checks;
  if (ok) return;
  ++failures;
  std::cerr << "FAIL " << what << "\n";
}

constexpr int kWidth = 320, kHeight = 120, kMargin = 20;

// `paint` on a clear canvas, with kMargin clear round the bar.
template <typename Paint>
SkBitmap Drawn(float scale, Paint paint) {
  gfx::Canvas canvas(gfx::Size(kWidth + 2 * kMargin, kHeight + 2 * kMargin), scale, /*is_opaque=*/false);
  canvas.DrawColor(SK_ColorTRANSPARENT, SkBlendMode::kSrc);
  paint(&canvas, gfx::RectF(kMargin, kMargin, kWidth, kHeight));
  return canvas.GetBitmap();
}
SkBitmap Bar(const CommandBarLook& look, float scale) {
  return Drawn(scale, [&look](gfx::Canvas* canvas, const gfx::RectF& bounds) { crescent::PaintCommandBarPanel(canvas, bounds, look); });
}
bool SamePixels(const SkBitmap& a, const SkBitmap& b) {
  if (a.width() != b.width() || a.height() != b.height()) return false;
  for (int y = 0; y < a.height(); ++y) {
    for (int x = 0; x < a.width(); ++x)
      if (a.getColor(x, y) != b.getColor(x, y)) return false;
  }
  return true;
}
// The pixel at (x, y) points from the bar's own corner.
SkColor At(const SkBitmap& bar, float scale, float x, float y) {
  return bar.getColor(static_cast<int>((kMargin + x) * scale), static_cast<int>((kMargin + y) * scale));
}
bool Near(SkColor a, SkColor b, int most = 4) {
  return std::abs(static_cast<int>(SkColorGetR(a)) - static_cast<int>(SkColorGetR(b))) <= most &&
         std::abs(static_cast<int>(SkColorGetG(a)) - static_cast<int>(SkColorGetG(b))) <= most &&
         std::abs(static_cast<int>(SkColorGetB(a)) - static_cast<int>(SkColorGetB(b))) <= most &&
         std::abs(static_cast<int>(SkColorGetA(a)) - static_cast<int>(SkColorGetA(b))) <= most;
}

// The painting the bar had before its edge became tokens, kept here as it was (CommandBarContents::OnPaintBackground).
void PaintAsBefore(gfx::Canvas* canvas, const gfx::RectF& bounds, const ThemeTokens& t, AppearanceMode mode) {
  const bool prism = t.theme == Theme::kPrism;
  const float radius = static_cast<float>(t.panel_radius);
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(SkColor(t.panel));
  canvas->DrawRoundRect(bounds, radius, flags);
  canvas->Save();
  canvas->ClipPath(SkPath::RRect(SkRRect::MakeRectXY(gfx::RectFToSkRect(bounds), radius, radius)), true);
  const gfx::RectF line(bounds.x(), bounds.y(), bounds.width(), 1.5f);
  if (prism) crescent::PaintPrismHairline(canvas, line, mode);
  else if (t.theme == Theme::kEclipse) crescent::FillPrismRect(canvas, line, SkColor(t.accent));
  canvas->Restore();
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(1);
  flags.setColor(prism ? SkColorSetA(SK_ColorWHITE, 0x29) : SkColor(t.panel_line));
  gfx::RectF stroke = bounds;
  stroke.Inset(0.5f);
  canvas->DrawRoundRect(stroke, prism ? radius - 0.5f : radius, flags);
}

void CheckWhose() {
  Require(crescent::CommandBarSpace(true, false, "space-2") == "space-2", "the active Space's");
  Require(crescent::CommandBarSpace(true, true, "space-2").empty(), "the Profile's in a private or Guest window");
  Require(crescent::CommandBarSpace(false, false, "space-2").empty(), "the Profile's in a window without Spaces");
  Require(crescent::CommandBarSpace(true, false, "").empty(), "the Profile's with no active Space");
  Require(crescent::CommandBarFollows("", "a", "a"), "a change for any Space");
  Require(crescent::CommandBarFollows("a", "a", "a"), "a change of the bar's Space");
  Require(!crescent::CommandBarFollows("b", "a", "a"), "not one of another Space");
  Require(crescent::CommandBarFollows("b", "b", "a") && crescent::CommandBarFollows("c", "b", "a"), "the window shows another Space now");
}

void CheckDefaults() {
  for (Theme theme : crescent::kAllThemes) {
    std::vector<std::string> shades = {""};
    for (const auto& preset : crescent::ThemePresets(theme)) shades.push_back(preset.id);
    for (const std::string& shade : shades) {
      for (const bool dark : {false, true}) {
        for (const AppearanceMode mode : {AppearanceMode::kSpectrum, AppearanceMode::kMono}) {
          ThemeSettings s;
          s.theme = theme;
          s.preset = shade;
          s.prism_mode = mode;
          const ThemeTokens tokens = crescent::ResolveTheme(s, dark);
          const std::string what = s.theme.id + "/" + shade + (dark ? "/dark" : "/light") + "/" + crescent::AppearanceModeName(mode);
          const CommandBarLook look = CommandBarLookFor(tokens, mode);
          Require(look.selection_edge == (theme == Theme::kEclipse), what + ": the selected row's accent bar is Eclipse's");
          for (const float scale : {1.f, 2.f}) {
            const SkBitmap before =
                Drawn(scale, [&](gfx::Canvas* canvas, const gfx::RectF& bounds) { PaintAsBefore(canvas, bounds, tokens, mode); });
            Require(SamePixels(Bar(look, scale), before), what + ": the bar is as it was at scale " + (scale == 1 ? "1" : "2"));
          }
        }
      }
    }
  }
}

CommandBarLook Plain() {
  CommandBarLook look;
  look.prism = false;
  look.panel = 0xFF202020u;
  look.radius = 14;
  look.outline = 0xFFFFFFFFu;
  look.outline_width = 1;
  look.line_width = 1.5f;
  return look;
}

void CheckLines() {
  constexpr PrismColor kRed = 0xFFFF0000u, kGreen = 0xFF00FF00u, kBlue = 0xFF0000FFu, kPanel = 0xFF202020u;
  for (const float scale : {1.f, 2.f}) {
    const std::string at = scale == 1 ? " at scale 1" : " at scale 2";
    // Three colours all round, in place of the outline.
    CommandBarLook look = Plain();
    look.line = BarLine::kColors;
    look.colors = {{kRed, kGreen, kBlue}, 3};
    look.line_width = 4;
    look.all_round = true;
    SkBitmap bar = Bar(look, scale);
    const float middle = kHeight / 2.f;
    Require(Near(At(bar, scale, 1.5f, middle), kRed), "all round: the first colour at the left" + at);
    Require(Near(At(bar, scale, kWidth - 2.f, middle), kBlue), "all round: the last at the right" + at);
    Require(Near(At(bar, scale, kWidth / 2.f, 1.5f), kGreen, 6) && Near(At(bar, scale, kWidth / 2.f, kHeight - 2.f), kGreen, 6),
            "all round: the second in the middle, above and below" + at);
    Require(Near(At(bar, scale, 6, middle), kPanel) && Near(At(bar, scale, kWidth / 2.f, 6), kPanel), "all round: the panel inside it" + at);
    Require(At(bar, scale, 1, 1) == SK_ColorTRANSPARENT, "all round: the corner is round" + at);
    // Along the top, two colours: half way between them in the middle, and no line at the sides.
    look.all_round = false;
    look.colors = {{kRed, kBlue}, 2};
    look.outline_width = 0;
    bar = Bar(look, scale);
    Require(Near(At(bar, scale, kWidth / 2.f, 1.5f), 0xFF800080u, 6), "along the top: a gradient of two" + at);
    Require(Near(At(bar, scale, 0.5f, middle), kPanel) && Near(At(bar, scale, kWidth / 2.f, kHeight - 1.f), kPanel), "along the top: nowhere else" + at);
    // One colour.
    look.line = BarLine::kAccent;
    look.colors = {{kGreen}, 1};
    bar = Bar(look, scale);
    Require(Near(At(bar, scale, 40, 1.5f), kGreen) && Near(At(bar, scale, kWidth - 40, 1.5f), kGreen), "one colour all along" + at);
    // Neither line nor outline: the fill alone.
    look.line = BarLine::kNone;
    const SkBitmap fill = Drawn(scale, [&](gfx::Canvas* canvas, const gfx::RectF& bounds) {
      cc::PaintFlags flags;
      flags.setAntiAlias(true);
      flags.setColor(SkColor(kPanel));
      canvas->DrawRoundRect(bounds, 14, flags);
    });
    Require(SamePixels(Bar(look, scale), fill), "no line and no outline: the panel alone" + at);
    // An outline of two points, and a thin one of half a point.
    look.outline_width = 2;
    bar = Bar(look, scale);
    Require(Near(At(bar, scale, 0.5f, middle), 0xFFFFFFFFu) && Near(At(bar, scale, 1.5f, middle), 0xFFFFFFFFu) && Near(At(bar, scale, 2.5f, middle), kPanel),
            "an outline of two points is two points wide" + at);
    look.outline_width = 0.5f;
    Require(!Near(At(Bar(look, scale), scale, 0, middle), kPanel, 20), "an outline of half a point is seen" + at);

    // Nothing outside the bounds, whatever the sizes: a borderless bubble shows no more than them.
    for (const float radius : {0.f, 14.f, 32.f}) {
      for (const float width : {0.f, 0.5f, 3.f}) {
        for (const bool all : {false, true}) {
          CommandBarLook wide = Plain();
          wide.radius = radius;
          wide.outline_width = width;
          wide.line = BarLine::kSpectrum;
          wide.line_width = 4;
          wide.all_round = all;
          const SkBitmap drawn = Bar(wide, scale);
          const int from = static_cast<int>(kMargin * scale), right = static_cast<int>((kMargin + kWidth) * scale), bottom = static_cast<int>((kMargin + kHeight) * scale);
          bool inside = true;
          for (int y = 0; y < drawn.height(); ++y) {
            for (int x = 0; x < drawn.width(); ++x) {
              if ((x < from || y < from || x >= right || y >= bottom) && SkColorGetA(drawn.getColor(x, y)) != 0) inside = false;
            }
          }
          Require(inside, "nothing outside the bounds" + at);
        }
      }
    }
  }
  // A line wider than the corners are round stays inside the panel's own round corners. At scale 4 the corner's first pixel is clear of a radius of one point.
  for (const bool all : {false, true}) {
    CommandBarLook look = Plain();
    look.radius = 1;
    look.outline_width = 3;
    look.line = all ? BarLine::kAccent : BarLine::kNone;
    look.colors = {{kGreen}, 1};
    look.line_width = 4;
    look.all_round = all;
    const std::string name = all ? "a line" : "an outline";
    SkBitmap bar = Bar(look, 4);
    bool clear = true;
    for (const float x : {0.f, kWidth - 0.25f}) {
      for (const float y : {0.f, kHeight - 0.25f}) clear = clear && At(bar, 4, x, y) == SK_ColorTRANSPARENT;
    }
    Require(clear, name + " all round a small radius: the corners are as round as the panel's");
    Require(Near(At(bar, 4, 1, 1), all ? kGreen : 0xFFFFFFFFu), name + " all round a small radius: drawn up to them");
    look.radius = 0;
    bar = Bar(look, 4);
    Require(Near(At(bar, 4, 0, 0), all ? kGreen : 0xFFFFFFFFu), name + " all round no radius: square");
  }
  // The suggestions scroll in a viewport with corners of its own: along the panel's, and square where the panel's do not reach it.
  for (const int padding : {0, 6, 12}) {
    for (int radius = 0; radius <= 32; ++radius) {
      CommandBarLook look = Plain();
      look.radius = static_cast<float>(radius);
      const float inner = crescent::CommandBarListRadius(look, padding), in = static_cast<float>(padding);
      Require(inner == static_cast<float>(std::max(0, radius - padding)), "the list's corner, radius " + std::to_string(radius) + " and padding " + std::to_string(padding));
      // The point of the viewport's corner that is nearest to the panel's, on the diagonal.
      const float nearest = in + inner * (1 - 0.70710678f), panel = look.radius * (1 - 0.70710678f);
      Require(nearest >= panel - 0.001f, "it is inside the panel's");
    }
  }
  // The colours a page is given for the spectrum are the ones it is painted with.
  for (const AppearanceMode mode : {AppearanceMode::kSpectrum, AppearanceMode::kMono}) {
    const SkBitmap line = Drawn(1, [mode](gfx::Canvas* canvas, const gfx::RectF& bounds) { crescent::PaintPrismHairline(canvas, bounds, mode); });
    ThemeSettings s;
    s.prism_mode = mode;
    const BarLineColors told = crescent::ResolveTheme(s, true).bar_line_colors;
    Require(told.count == 3 && Near(At(line, 1, 0, 10), told.color[0]) && Near(At(line, 1, kWidth / 2.f, 10), told.color[1]) &&
                Near(At(line, 1, kWidth - 1, 10), told.color[2]),
            std::string("the spectrum's three colours, ") + crescent::AppearanceModeName(mode));
  }
}

config::TokenValue Colour(std::string name, uint32_t color) {
  config::TokenValue value;
  value.name = std::move(name);
  value.color = color;
  return value;
}
config::TokenValue Number(std::string name, config::TokenKind kind, int number) {
  config::TokenValue value;
  value.name = std::move(name);
  value.kind = kind;
  value.number = number;
  return value;
}
config::TokenValue Word(std::string name, std::string word) {
  config::TokenValue value;
  value.name = std::move(name);
  value.kind = config::TokenKind::kWord;
  value.word = std::move(word);
  return value;
}
config::TokenValue Flag(std::string name, bool flag) {
  config::TokenValue value;
  value.name = std::move(name);
  value.kind = config::TokenKind::kBool;
  value.flag = flag;
  return value;
}
config::TokenValue Colours(std::vector<uint32_t> colors) {
  config::TokenValue value;
  value.name = "bar_line_colors";
  value.kind = config::TokenKind::kColors;
  value.colors = std::move(colors);
  return value;
}
// A theme of one's own on `rules` with these tokens, as the only one, and a look that uses it.
ThemeSettings Own(Theme rules, std::vector<config::TokenValue> tokens) {
  crescent::UserTheme theme;
  theme.id = "mine";
  theme.rules = rules;
  theme.data = crescent::ThemeData(rules);
  theme.data.name = u"Mine";
  theme.data.tokens = std::move(tokens);
  ThemeSettings s;
  s.theme = theme.Ref();
  crescent::SetUserThemes({std::move(theme)});
  return s;
}

void CheckTokens() {
  const auto line_of = [](Theme rules, std::vector<config::TokenValue> tokens) { return crescent::ResolveTheme(Own(rules, std::move(tokens)), true).bar_line; };
  Require(line_of(Theme::kPrism, {Flag("panel_hairline", false)}) == BarLine::kNone, "panel_hairline = false still means no line");
  Require(line_of(Theme::kPrism, {Flag("panel_hairline", false), Word("bar_line", "spectrum")}) == BarLine::kSpectrum, "a written bar_line wins over it");
  Require(line_of(Theme::kLumen, {Flag("panel_hairline", true)}) == BarLine::kNone, "panel_hairline = true adds none to rules without one");
  Require(line_of(Theme::kLumen, {Word("bar_line", "colors")}) == BarLine::kAccent, "colors with none written is the accent");
  ThemeSettings s = Own(Theme::kLumen, {Word("bar_line", "colors"), Colours({0xFFFF0000u, 0xFF0000FFu}), Number("bar_line_width", config::TokenKind::kDecimal, 250),
                                        Word("bar_line_edge", "all"), Number("bar_radius", config::TokenKind::kNumber, 24), Word("bar_selection", "edge"),
                                        Number("bar_outline_width", config::TokenKind::kDecimal, 50), Colour("bar_outline", 0xFF000000u)});
  const CommandBarLook look = CommandBarLookFor(crescent::ResolveTheme(s, false), AppearanceMode::kMono);
  Require(look.line == BarLine::kColors && look.colors.count == 2 && look.colors.color[1] == 0xFF0000FFu && look.line_width == 2.5f && look.all_round &&
              look.radius == 24 && look.selection_edge && look.outline_width == 0.5f && look.outline == 0xFF000000u,
          "every token reaches the bar");
  Require(look.mode == AppearanceMode::kSpectrum, "the colour mode is Prism's alone");
  // A look with colours of its own: the theme's colours do not apply, its numbers and words do.
  s.custom1 = 0xFF7A3FD1u;
  const ThemeTokens own = crescent::ResolveTheme(s, false);
  Require(own.bar_line == BarLine::kAccent && own.bar_line_colors.color[0] == own.accent && own.bar_outline == own.panel_line, "the Space's own colours win over the theme's");
  Require(own.bar_line_width == 250 && own.bar_line_edge == BarLineEdge::kAll && own.bar_radius == 24 && own.bar_outline_width == 50, "its numbers and words stay");
}

void CheckOutline() {
  ThemeSettings s = Own(Theme::kLumen, {Colour("bar_outline", 0xFF101010u)});
  ThemeTokens tokens = crescent::ResolveTheme(s, false);
  Require(tokens.bar_outline == 0xFF101010u && tokens.bar_outline_from == BarOutlineFrom::kChosen, "a dark outline shows on a light sidebar");
  Require(crescent::BarBorderNote(s, tokens).empty(), "and there is nothing to say");
  // Either side of 3 : 1.
  std::optional<PrismColor> just, short_of;
  for (uint32_t grey = 0; grey <= 0xFF; ++grey) {
    const PrismColor colour = crescent::PrismRGB(grey, grey, grey);
    if (crescent::BarOutlineContrast(colour, tokens) >= 3.0) just = colour;
    else if (!short_of) short_of = colour;
  }
  Require(just && short_of && *short_of == *just + 0x010101u, "there is a lightest grey that shows");
  if (!just || !short_of) return;
  tokens = crescent::ResolveTheme(Own(Theme::kLumen, {Colour("bar_outline", *just)}), false);
  Require(tokens.bar_outline == *just, "that grey is drawn");
  s = Own(Theme::kLumen, {Colour("bar_outline", *short_of)});
  tokens = crescent::ResolveTheme(s, false);
  Require(tokens.bar_outline == tokens.panel_line && tokens.bar_outline_from == BarOutlineFrom::kRefused, "the next one is not: the theme's default is");
  const std::u16string note = crescent::BarBorderNote(s, tokens);
  Require(note.starts_with(u"The theme's border is too close") && note.find(u"2.9 to 1; it needs 3") != std::u16string::npos, "the editor says so, with the ratio");
  // The Space's own pick, over the theme's.
  s.bar_border = 0xFF000000u;
  tokens = crescent::ResolveTheme(s, false);
  Require(tokens.bar_outline == 0xFF000000u && crescent::BarBorderNote(s, tokens).empty(), "a Space's border wins over its theme's");
  s.bar_border = 0xFFFFFFFFu;
  tokens = crescent::ResolveTheme(s, false);
  Require(tokens.bar_outline == tokens.panel_line && crescent::BarBorderNote(s, tokens).starts_with(u"This border is too close"), "and is held to the same rule");
  s.bar_border = crescent::kBarBorderAccent;
  tokens = crescent::ResolveTheme(s, false);
  Require(tokens.bar_outline == (crescent::BarOutlineContrast(tokens.accent, tokens) >= 3.0 ? tokens.accent : tokens.panel_line), "the accent as a border");
  // The middle of a see-through gradient is the one that is painted: the colours and their alpha are mixed apart.
  s = Own(Theme::kEclipse, {Colour("frame", 0xFF000000u), Colour("sidebar_top", 0x00FFFFFFu), Colour("sidebar_bottom", 0xFF000000u), Colour("bar_outline", 0xFF808080u)});
  tokens = crescent::ResolveTheme(s, true);
  const double seen = crescent::BarOutlineContrast(0xFF808080u, tokens);
  Require(seen > 2.6 && seen < 2.7 && tokens.bar_outline_from == BarOutlineFrom::kRefused, "a see-through sidebar is measured as it is painted: " + std::to_string(seen));
  // The rules' own outline is faint on purpose and never refused.
  ThemeSettings prism;
  Require(crescent::ResolveTheme(prism, true).bar_outline_from == BarOutlineFrom::kRules, "Prism's own outline stands");
  // A theme with no outline, in a Space that picks one.
  s = Own(Theme::kEclipse, {Number("bar_outline_width", config::TokenKind::kDecimal, 0)});
  Require(crescent::CommandBarStrokeOf(CommandBarLookFor(crescent::ResolveTheme(s, true), AppearanceMode::kSpectrum)).width == 0, "no outline");
  s.bar_border = 0xFFFFFFFFu;
  Require(crescent::ResolveTheme(s, true).bar_outline_width == 100, "a border that is picked is drawn");
}

void CheckAccessibility() {
  const ThemeSettings s = Own(Theme::kPrism, {Colour("bar_outline", 0x99FFFFFFu), Word("bar_line", "colors"), Colours({0x80FF0000u})});
  const ThemeTokens plain = crescent::ResolveTheme(s, true);
  Require(plain.bar_outline == 0x99FFFFFFu, "the see-through outline is drawn");
  const ThemeTokens contrast = crescent::AdjustThemeForAccessibility(plain, false, true);
  Require(contrast.bar_outline_width == 200, "Increase Contrast doubles the outline");
  Require(crescent::AdjustThemeForAccessibility(contrast, false, true).bar_outline_width == 200, "once");
  const ThemeTokens opaque = crescent::AdjustThemeForAccessibility(plain, true, false);
  Require(themecolor::A(opaque.bar_outline) == 0xFF && themecolor::A(opaque.bar_line_colors.color[0]) == 0xFF && opaque.bar_outline_width == 100,
          "Reduce Transparency leaves nothing see-through");
  // The outline is judged as it is drawn: with the panel opaque, one can stop showing, and another start to.
  const std::vector<config::TokenValue> clear = {Colour("sidebar_top", 0xFFFFFFFFu), Colour("sidebar_bottom", 0xFF000000u), Colour("panel", 0x00000000u)};
  for (const auto& [outline, before, after] : {std::tuple(0xA6000000u, true, false), std::tuple(0x59000000u, false, false), std::tuple(0x40FFFFFFu, false, true)}) {
    std::vector<config::TokenValue> written = clear;
    written.push_back(Colour("bar_outline", outline));
    const ThemeSettings look = Own(Theme::kEclipse, written);
    const ThemeTokens usual = crescent::ResolveTheme(look, true), reduced = crescent::AdjustThemeForAccessibility(usual, true, false);
    const std::string name = "outline " + std::to_string(outline >> 24) + ": ";
    Require((usual.bar_outline_from == BarOutlineFrom::kChosen) == before, name + "as ever");
    Require((reduced.bar_outline_from == BarOutlineFrom::kChosen) == after && crescent::BarBorderNote(look, reduced).empty() == after, name + "with Reduce Transparency");
    Require(reduced.bar_outline == crescent::OpaqueOver(reduced.panel, after ? outline : reduced.panel_line), name + "and that is what is drawn");
    Require(crescent::AdjustThemeForAccessibility(reduced, true, false) == reduced, name + "once more changes nothing");
  }
  ThemeSettings lumen;
  lumen.theme = Theme::kLumen;
  const ThemeTokens rules = crescent::AdjustThemeForAccessibility(crescent::ResolveTheme(lumen, false), false, true);
  Require(rules.bar_outline == rules.panel_line, "the rules' outline is the panel's stronger line");
}

void CheckEditor() {
  constexpr PrismColor kFirst = 0x40123456u;
  const ThemeSettings none;
  ThemeSettings look = crescent::WithBarLine(none, BarLine::kColors, kFirst);
  Require(look.bar_line == BarLine::kColors && look.bar_line_colors.count == 1 && look.bar_line_colors.color[0] == 0xFF123456u, "Your colours starts with one, opaque");
  BarLineColors colors = crescent::StepBarLineColors(look.bar_line_colors, true);
  Require(colors.count == 2 && colors.color[1] == 0xFF123456u, "one more starts as the last");
  colors = crescent::StepBarLineColors(crescent::StepBarLineColors(colors, true), true);
  Require(colors.count == 3, "three at most");
  colors = crescent::StepBarLineColors(colors, false);
  Require(colors.count == 2 && colors.color[2] == 0, "one fewer");
  Require(crescent::StepBarLineColors(crescent::StepBarLineColors(colors, false), false).count == 1, "never none");
  look = crescent::WithBarLineEdge(crescent::WithBarLineColors(look, colors), BarLineEdge::kAll);
  Require(crescent::WithBarLine(look, BarLine::kColors, kFirst) == look, "the choice that is on changes nothing");
  const ThemeSettings spectrum = crescent::WithBarLine(look, BarLine::kSpectrum, kFirst);
  Require(spectrum.bar_line_colors.count == 0 && spectrum.bar_line_edge == BarLineEdge::kAll, "another line drops the colours and stays where it runs");
  Require(crescent::WithBarLine(look, std::nullopt, kFirst) == none, "the theme's line is the theme's whole");
  Require(crescent::WithBarBorder(crescent::WithBarBorder(none, 0xFF010203u), std::nullopt) == none, "and so is the theme's border");
}

// What a Space keeps of its choices, in the "look" of its record, which syncs, exports and backs up whole.
void CheckStored() {
  ThemeSettings look;
  look.space_look = true;
  look.theme = Theme::kMeridian;
  look = crescent::WithBarLineEdge(crescent::WithBarLineColors(crescent::WithBarBorder(look, crescent::kBarBorderAccent), {{0xFF010203u, 0xFF040506u}, 2}), BarLineEdge::kAll);
  const auto through = [](const base::DictValue& stored) {
    base::DictValue space;
    space.Set("look", stored.Clone());
    return crescent::SpaceLookSettings(space, AppearanceMode::kSpectrum);
  };
  const auto is = [](const base::DictValue& dict, const char* key, std::string_view want) {
    const std::string* word = dict.FindString(key);
    return word && *word == want;
  };
  const base::DictValue stored = crescent::SpaceLookDict(look);
  Require(is(stored, "bar_border", "accent") && is(stored, "bar_line", "colors") && is(stored, "bar_line_color1", "#010203") && is(stored, "bar_line_color2", "#040506") &&
              !stored.Find("bar_line_color3") && is(stored, "bar_line_edge", "all"),
          "the keys of a look, each a plain word");
  Require(through(stored) == look, "and read back");
  look = crescent::WithBarLine(crescent::WithBarBorder(look, 0xFFABCDEFu), BarLine::kNone, 0);
  Require(is(crescent::SpaceLookDict(look), "bar_border", "#abcdef") && !crescent::SpaceLookDict(look).Find("bar_line_color1") && through(crescent::SpaceLookDict(look)) == look,
          "a colour of its own, and no line");
  const base::DictValue plain = crescent::SpaceLookDict(crescent::DefaultThemeSettings(Theme::kMeridian));
  for (const char* key : {"bar_border", "bar_line", "bar_line_color1", "bar_line_edge"}) Require(!plain.Find(key), std::string(key) + " is not written unless it is chosen");
  // Words of a later version count as not chosen, and a Profile's stored options keep them until that very thing is changed.
  base::DictValue later = plain.Clone();
  later.Set("bar_line", "aurora");
  later.Set("bar_border", "shadow");
  const auto read = through(later);
  Require(read && !read->bar_line && !read->bar_border, "an unknown word is the theme's own");
  ThemeSettings glowing = crescent::ThemeSettingsFromDict(Theme::kMeridian, &later);
  glowing.SetGlow(12);
  Require(is(crescent::ThemeSettingsMergedInto(glowing, &later), "bar_line", "aurora"), "it stays through another change");
  glowing.bar_line = BarLine::kNone;
  Require(is(crescent::ThemeSettingsMergedInto(glowing, &later), "bar_line", "none"), "and goes with its own");
}

}  // namespace

// What the live check reads of an open bar.
void CheckText() {
  CommandBarLook look;
  look.panel = 0xFF102030u;
  look.radius = 13;
  look.outline = 0x29FFFFFFu;
  look.outline_width = 1;
  look.line = BarLine::kSpectrum;
  look.line_width = 1.5f;
  Require(crescent::CommandBarLookText(look) == u"panel #102030; radius 13; outline #ffffff/41 1; line spectrum 1.5 top; selection fill", "the look in one line");
  look.line = BarLine::kColors;
  look.colors = {{0xFF010203u, 0xFF040506u}, 2};
  look.all_round = look.selection_edge = true;
  Require(crescent::CommandBarLookText(look) == u"panel #102030; radius 13; outline #ffffff/41 1; line colors:#010203,#040506 1.5 all; selection edge", "its colours, place and row");
}

int main(int argc, char** argv) {
  base::AtExitManager at_exit;
  base::CommandLine::Init(argc, argv);
  crescent::LoadShippedThemesForTesting();
  CheckWhose();
  CheckDefaults();
  CheckLines();
  CheckTokens();
  CheckOutline();
  CheckAccessibility();
  CheckEditor();
  CheckStored();
  CheckText();
  std::cout << checks << " checks, " << failures << " failures\n";
  if (failures == 0) std::cout << "COMMAND_BAR_LOOK_PASS\n";
  return failures == 0 ? 0 : 1;
}
