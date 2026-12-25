// Copyright 2026 Crescent Authors. MIT License.
// The command bar's look (docs/manual/themes.md, "The command bar"): whose theme an open bar shows, what its panel is painted with, and the painter of that panel, which
// the bar, the preview in the Space theme editor and `crescent theme look` share. The choices here are pure; tested in command_bar_look_smoke, with the painter.
#ifndef CRESCENT_COMMAND_BAR_LOOK_H_
#define CRESCENT_COMMAND_BAR_LOOK_H_

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>

#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "crescent/appearance.h"
#include "crescent/themes.h"

namespace gfx {
class Canvas;
class RectF;
}  // namespace gfx

namespace crescent {

// The Space whose look a window's bar shows: the active one. Empty, for the Profile's stored look, in a window that has no Spaces of its own (Little Crescent, a pop-up) and in
// a private or Guest window, which never shows what a Space was given.
inline std::string CommandBarSpace(bool has_spaces, bool private_or_guest, const std::string& active) {
  return has_spaces && !private_or_guest ? active : std::string();
}

// Whether an open bar has to be painted again, when a look changed for `changed` (a Space, or empty for any) and the bar's window has `active` in front now; `painted` is
// the Space it was last painted for.
inline bool CommandBarFollows(std::string_view changed, std::string_view active, std::string_view painted) {
  return changed.empty() || changed == active || active != painted;
}

// What the bar's panel and its selected row are painted with. Sizes are in points.
struct CommandBarLook {
  bool prism = true;
  AppearanceMode mode = AppearanceMode::kSpectrum;  // of the spectral line
  PrismColor panel = 0;
  float radius = 0;
  PrismColor outline = 0;
  float outline_width = 0;
  BarLine line = BarLine::kNone;
  BarLineColors colors;  // from left to right; empty with BarLine::kSpectrum, whose stops the painter has
  float line_width = 0;
  bool all_round = false;       // the line runs all round, in place of the outline
  bool selection_edge = false;  // the selected row has an accent bar at its start
  bool operator==(const CommandBarLook&) const = default;
};
// `mode` is the Profile's Prism colour mode.
inline CommandBarLook CommandBarLookFor(const ThemeTokens& t, AppearanceMode mode) {
  CommandBarLook look;
  look.prism = t.theme == Theme::kPrism;
  look.mode = look.prism ? mode : AppearanceMode::kSpectrum;
  look.panel = t.panel;
  look.radius = static_cast<float>(t.bar_radius);
  look.outline = t.bar_outline;
  look.outline_width = static_cast<float>(t.bar_outline_width) / 100;
  look.line = t.bar_line;
  if (t.bar_line == BarLine::kAccent || t.bar_line == BarLine::kColors) look.colors = t.bar_line_colors;
  look.line_width = static_cast<float>(t.bar_line_width) / 100;
  look.all_round = t.bar_line != BarLine::kNone && t.bar_line_edge == BarLineEdge::kAll;
  look.selection_edge = t.bar_selection == BarSelectionStyle::kEdge;
  return look;
}

// The stroke that goes round the panel, inside its bounds: the outline, or the line where that runs all round. `width` 0: none.
struct CommandBarStroke {
  float width = 0;
  float radius = 0;  // of the stroke's middle, which is `width` / 2 inside the bounds
  bool operator==(const CommandBarStroke&) const = default;
};
inline CommandBarStroke CommandBarStrokeOf(const CommandBarLook& look) {
  CommandBarStroke stroke;
  stroke.width = look.all_round ? look.line_width : look.outline_width;
  // A one-point outline outside Prism has always been drawn at the panel's own radius, a hair rounder than the panel.
  const bool as_ever = !look.prism && !look.all_round && look.outline_width == 1;
  stroke.radius = as_ever ? look.radius : std::max(0.f, look.radius - stroke.width / 2);
  return stroke;
}

// How round the lower corners of the suggestions' viewport are, which is `padding` inside the panel's sides and foot: along the panel's own corners.
inline float CommandBarListRadius(const CommandBarLook& look, int padding) { return std::max(0.f, look.radius - static_cast<float>(padding)); }

// What the Space theme editor's "Command bar" makes of a look. The border: the theme's (none given), the accent (kBarBorderAccent) or a colour.
inline ThemeSettings WithBarBorder(ThemeSettings look, std::optional<PrismColor> border) {
  look.bar_border = border;
  return look;
}
// The line: the theme's (none given), which takes the theme's own place along with it; "Your colours" starts with `first`.
inline ThemeSettings WithBarLine(ThemeSettings look, std::optional<BarLine> line, PrismColor first) {
  if (look.bar_line == line) return look;
  look.bar_line = line;
  look.bar_line_colors = line == BarLine::kColors ? BarLineColors{{themecolor::WithAlpha(first, 0xFF)}, 1} : BarLineColors();
  if (!line) look.bar_line_edge.reset();
  return look;
}
inline ThemeSettings WithBarLineColors(ThemeSettings look, const BarLineColors& colors) {
  look.bar_line = BarLine::kColors;
  look.bar_line_colors = colors;
  return look;
}
inline ThemeSettings WithBarLineEdge(ThemeSettings look, BarLineEdge edge) {
  look.bar_line_edge = edge;
  return look;
}
// One more colour, which starts as the last one, or one fewer: never none, and no more than three.
inline BarLineColors StepBarLineColors(BarLineColors colors, bool more) {
  if (more && colors.count > 0 && colors.count < colors.color.size()) {
    colors.color[colors.count] = colors.color[colors.count - 1];
    ++colors.count;
  } else if (!more && colors.count > 1) {
    colors.color[--colors.count] = 0;
  }
  return colors;
}

// The line under the border's control in the Space theme editor, where the outline that was chosen does not show on the sidebar (ResolveBarLook) and the theme's default is
// drawn; empty where it does. `tokens` is the look as it is painted.
inline std::u16string BarBorderNote(const ThemeSettings& look, const ThemeTokens& tokens) {
  if (tokens.bar_outline_from != BarOutlineFrom::kRefused) return std::u16string();
  std::string ratio;
  if (tokens.bar_outline_chosen) ratio = " (" + themecolor::RatioText(BarOutlineContrast(*tokens.bar_outline_chosen, tokens)) + " to 1; it needs " + themecolor::RatioText(kBarOutlineContrast) + ")";
  return base::UTF8ToUTF16((look.bar_border ? "This border" : "The theme's border") + (" is too close to the sidebar's colour to show" + ratio) +
                           ". The theme's default border is drawn.");
}

// The look in one line, for the live check: the Views debugger pictures no view, but gives a view's read-only properties (CommandBarContents' "Look"). The
// number after the outline's colour is its alpha.
inline std::u16string CommandBarLookText(const CommandBarLook& look) {
  std::string line = BarLineId(look.line);
  for (size_t at = 0; at < look.colors.count; ++at) line += (at ? "," : ":") + themecolor::ToHex(look.colors.color[at]);
  const auto points = [](float value) { return config::DecimalTokenText(static_cast<int>(value * 100 + 0.5f)); };
  return base::UTF8ToUTF16("panel " + themecolor::ToHex(look.panel) + "; radius " + points(look.radius) + "; outline " + themecolor::ToHex(look.outline) + "/" +
                           base::NumberToString(look.outline >> 24) + " " + points(look.outline_width) + "; line " + line + " " + points(look.line_width) + (look.all_round ? " all" : " top") + "; selection " +
                           (look.selection_edge ? "edge" : "fill"));
}

// Paints the panel in `bounds`: its fill, its line and its outline, all inside the bounds. The line runs from left to right as its colours are written, also where the text
// runs from right to left.
void PaintCommandBarPanel(gfx::Canvas* canvas, const gfx::RectF& bounds, const CommandBarLook& look);

}  // namespace crescent

#endif  // CRESCENT_COMMAND_BAR_LOOK_H_
