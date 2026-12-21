// Copyright 2026 Crescent Authors. MIT License.
// Where the attention dot of a Favorites tile goes and what colour it is (attention_dot.h). Standard library only: it also builds with
//   clang++ -std=c++20 -Wall -Wextra -Wshadow -I chromium chromium/crescent/attention_dot_smoke.cc
#include <cstdio>
#include <cstdlib>

#include "crescent/attention_dot.h"

#define CHECK_DOT(condition)                                                    \
  do {                                                                          \
    if (!(condition)) {                                                         \
      std::fprintf(stderr, "FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
      std::exit(1);                                                             \
    }                                                                           \
  } while (0)

namespace {

using crescent::AttentionDot;
using crescent::FavoriteTileDot;

// Inside the tile, ring included.
bool Inside(const AttentionDot& dot, int width, int height) {
  return dot.x - dot.Outer() >= 0 && dot.x + dot.Outer() <= width && dot.y - dot.Outer() >= 0 && dot.y + dot.Outer() <= height;
}

void CheckTheRedIsTheSystemRed() {
  CHECK_DOT(crescent::kAttentionRed == 0xFFFF3B30u);
  CHECK_DOT(crescent::AttentionRedFor(false) == 0xFFFF3B30u);
  CHECK_DOT(crescent::AttentionRedFor(true) == 0xFFFF453Au);
  // Fully opaque and red whichever the sidebar: red high, green and blue low.
  for (const bool dark : {false, true}) {
    const uint32_t c = crescent::AttentionRedFor(dark);
    CHECK_DOT((c >> 24) == 0xFF);
    CHECK_DOT(((c >> 16) & 0xFF) == 0xFF);
    CHECK_DOT(((c >> 8) & 0xFF) < 0x50 && (c & 0xFF) < 0x40);
  }
}

// A 232 wide sidebar's tiles of the Arc grid (4 to a row: 55 wide, 3: 75, 2: 114, 1: 232), 44 tall.
void CheckTheDotSitsByTheBottomRightCorner() {
  for (const int width : {55, 74, 75, 114, 232}) {
    const AttentionDot dot = FavoriteTileDot(width, 44, false);
    CHECK_DOT(Inside(dot, width, 44));
    CHECK_DOT(dot.x > width * 0.75f);  // in the right part,
    CHECK_DOT(dot.y > 44 * 0.75f);     // and the bottom part, of the tile
    // Clear of the favicon (16 px, centred): the ring starts right of its right edge.
    CHECK_DOT(dot.x - dot.Outer() >= width / 2.0f + 8);
    CHECK_DOT(dot.radius == 4.0f && dot.ring == 1.5f);
  }
  // The dot is not bunched against the edge: at least its ring and a pixel or so from it.
  const AttentionDot dot = FavoriteTileDot(55, 44, false);
  CHECK_DOT(dot.x + dot.Outer() <= 55 - 3);
  CHECK_DOT(dot.y + dot.Outer() <= 44 - 3);
  // The same in a tile of any size: the dot does not move away from its corner as the tile grows.
  CHECK_DOT(FavoriteTileDot(232, 44, false).x == 232 - crescent::kTileDotEdge);
  CHECK_DOT(FavoriteTileDot(232, 44, false).y == 44 - crescent::kTileDotEdge);
}

void CheckANarrowTileKeepsTheDotInside() {
  // Six columns of a 232 wide sidebar are about 36 wide; the dot may touch the favicon there but is never cut off.
  for (int width = 20; width <= 400; ++width) {
    for (const int height : {30, 44, 60}) {
      for (const bool rtl : {false, true}) {
        if (width < 2 * (crescent::kTileDotRadius + crescent::kTileDotRing) + 1) continue;
        const AttentionDot dot = FavoriteTileDot(width, height, rtl);
        CHECK_DOT(Inside(dot, width, height));
      }
    }
  }
  // Nonsense sizes give a dot at the origin's side, not an out-of-range one.
  const AttentionDot none = FavoriteTileDot(0, 0, false);
  CHECK_DOT(none.radius == 4.0f);
  CHECK_DOT(FavoriteTileDot(-5, -5, true).radius == 4.0f);
}

void CheckARightToLeftSidebarMirrorsTheDot() {
  for (const int width : {40, 55, 114, 232}) {
    const AttentionDot left_to_right = FavoriteTileDot(width, 44, false);
    const AttentionDot right_to_left = FavoriteTileDot(width, 44, true);
    CHECK_DOT(right_to_left.x == width - left_to_right.x);
    CHECK_DOT(right_to_left.y == left_to_right.y);
    CHECK_DOT(Inside(right_to_left, width, 44));
  }
}

void CheckLoadingShowsNoDot() {
  CHECK_DOT(crescent::ShowsAttentionDot(true, false));
  CHECK_DOT(!crescent::ShowsAttentionDot(true, true));
  CHECK_DOT(!crescent::ShowsAttentionDot(false, false));
  CHECK_DOT(!crescent::ShowsAttentionDot(false, true));
}

}  // namespace

int main() {
  CheckTheRedIsTheSystemRed();
  CheckTheDotSitsByTheBottomRightCorner();
  CheckANarrowTileKeepsTheDotInside();
  CheckARightToLeftSidebarMirrorsTheDot();
  CheckLoadingShowsNoDot();
  std::puts("ATTENTION_DOT_PASS");
  return 0;
}
