// Copyright 2026 Crescent Authors. MIT License.
// The Space theme editor's named colour slots (port plan later backlog; the
// Crest study's theme editor tools row): the colours of the look being
// edited, each named by what it paints, so the person can read an exact colour
// off one and start from it. Pure; tested in theme_smoke
// (COLOUR_SLOTS_PASS). Used by space_theme_editor.cc.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "crescent/themes.h"

namespace crescent {

struct ColourSlot {
  std::string name;      // what it paints: "Sidebar", "Accent", ...
  PrismColor color = 0;  // opaque
  std::string hex;       // "#RRGGBB"
  // Applying this exact colour as the Space colour gives back this slot's
  // colour: only where the theme reads the chosen colour as this slot itself.
  // Every other slot is derived from it (a sidebar from the first colour, an
  // accent from a tint), so it is shown to read, not to apply.
  bool sets_space_colour = false;
  bool operator==(const ColourSlot&) const = default;
};

namespace themeslots {
inline PrismColor Opaque(PrismColor c) { return 0xFF000000u | (c & 0x00FFFFFFu); }
}  // namespace themeslots

// The slots of a resolved look (as painted: pass the tokens the Space shows,
// accessibility adjustments included), in the order the sidebar reads: the
// sidebar (one slot when it is a single colour, else its top, its middle when
// it has a third colour, and its bottom), the
// glow along its horizon (only when the look paints one, as it appears over
// the sidebar's bottom), the accent, the selected tab, and the frame around
// the page. Equal colours of different slots stay separate: each is named by
// what it paints.
inline std::vector<ColourSlot> NamedColourSlots(const ThemeTokens& tokens) {
  std::vector<ColourSlot> slots;
  auto add = [&](const char* name, PrismColor color, bool sets = false) {
    const PrismColor opaque = themeslots::Opaque(color);
    slots.push_back({name, opaque, themecolor::ToHex(opaque), sets});
  };
  const bool middle = themecolor::A(tokens.sidebar_middle) != 0;
  if (!middle && themeslots::Opaque(tokens.sidebar_top) == themeslots::Opaque(tokens.sidebar_bottom)) {
    add("Sidebar", tokens.sidebar_top);
  } else {
    add("Sidebar top", tokens.sidebar_top);
    if (middle) add("Sidebar middle", tokens.sidebar_middle);
    add("Sidebar bottom", tokens.sidebar_bottom);
  }
  if (const uint32_t alpha = tokens.glow >> 24) {
    add("Glow", themecolor::Mix(themeslots::Opaque(tokens.sidebar_bottom), themeslots::Opaque(tokens.glow),
                                alpha / 255.0));
  }
  // Lumen, Eclipse and a palette read the chosen colour as their accent.
  add("Accent", tokens.accent, tokens.theme == Theme::kLumen || tokens.theme == Theme::kEclipse || tokens.theme == Theme::kPalette);
  add("Selected tab", tokens.tab_selected);
  add("Page frame", tokens.frame);
  return slots;
}

// Whether two lists name the same slots in the same order (their colours may
// differ): a chip row is kept and updated in place while this holds.
inline bool SameSlotNames(const std::vector<ColourSlot>& a, const std::vector<ColourSlot>& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (a[i].name != b[i].name) return false;
  return true;
}

}  // namespace crescent
