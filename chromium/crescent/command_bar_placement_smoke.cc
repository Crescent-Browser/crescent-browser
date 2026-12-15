// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/command_bar_placement.h"

#include <iostream>
#include <string_view>

int main() {
  constexpr int height = crescent::CommandBarPanelHeight(56, 6);
  int checks = 0;
  int failed = 0;
  auto check = [&](std::string_view name, bool passed) {
    ++checks;
    if (!passed) {
      ++failed;
      std::cerr << "FAIL " << name << "\n";
    }
  };
  check("show five suggestion rows at a time", crescent::kCommandBarVisibleRows == 5);
  check("retain up to eight results", crescent::kCommandBarMaxResults == 8);
  check("clip the suggestion viewport to five rows and four gaps",
        crescent::kCommandBarListHeight == 238);
  check("reserve five rows with four gaps, divider and padding", height == 313);
  const gfx::Size panel(720, height);
  const gfx::Rect visible(0, 24, 1728, 1072);
  auto place = [&](std::string_view name, gfx::Rect window, int anchor_x, gfx::Size size,
                   gfx::Rect work_area, gfx::Rect expected) {
    check(name, crescent::PlaceCommandBar(window, anchor_x, size, work_area, 12) == expected);
  };
  place("centre the panel on the whole window", {40, 52, 1400, 1006}, 742, panel, visible,
        {382, 398, 720, 313});
  place("keep a split pane's horizontal centre and width", {40, 52, 1400, 1006}, 1111,
        {413, height}, visible, {905, 398, 413, 313});
  place("a short window aligns to its own top margin", {80, 200, 800, 300}, 480, panel,
        visible, {120, 212, 720, 313});
  place("equal heights centre without a margin offset", {80, 200, 800, height}, 480, panel,
        visible, {120, 200, 720, 313});
  place("clamp below the menu bar on a display above and to the left",
        {-1600, -1410, 1200, 900}, -1040, panel, {-1920, -1056, 1920, 1000},
        {-1400, -1044, 720, 313});
  place("clamp above the dock", {500, 770, 900, 800}, 950, panel, visible,
        {590, 771, 720, 313});
  place("full screen centres on the window", {0, 0, 1728, 1117}, 864, panel,
        {0, 0, 1728, 1117}, {504, 402, 720, 313});
  place("round the half-point towards the window's top on a negative display",
        {-900, -880, 800, 600}, -500, panel, {-1440, -1000, 1440, 980},
        {-860, -737, 720, 313});
  place("a panel taller than the screen starts at its top margin", {0, 52, 800, 600}, 400,
        panel, {0, 24, 800, 300}, {40, 36, 720, 313});
  place("keep the full panel visible if only one margin fits", {0, 30, 800, 311}, 400,
        panel, {0, 24, 800, 328}, {40, 36, 720, 313});
  place("use the available margin when the panel only just fits", {0, 28, 800, 311}, 400,
        panel, {0, 24, 800, 318}, {40, 29, 720, 313});
  std::cout << checks << " checks, " << failed << " failures\n";
  return failed != 0;
}
