// Copyright 2026 Crescent Authors. MIT License.
// Where the attention dot of a Favorites tile goes, what colour it is and when it shows (attention_dot.h). Standard library only: the block between
// the markers is also run by tools/check-policy-smokes.sh, and the file builds alone with
//   clang++ -std=c++20 -Wall -Wextra -Wshadow -I chromium chromium/crescent/attention_dot_smoke.cc
#include <stdio.h>

#include <algorithm>
#include <string>

#include "crescent/attention_dot.h"

namespace {
int g_checks = 0, g_failures = 0;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

// BEGIN attention-dot-smoke
using crescent::AttentionDot;
using crescent::FavoriteTileDot;

// Inside the tile, ring included.
bool DotInside(const AttentionDot& dot, int width, int height) {
  return dot.x - dot.Outer() >= 0 && dot.x + dot.Outer() <= width && dot.y - dot.Outer() >= 0 && dot.y + dot.Outer() <= height;
}

void DotRed() {
  // #FF3B30 on a light sidebar, a little brighter on a dark one: opaque, and red whichever.
  Check(crescent::AttentionRedFor(false) == 0xFFFF3B30u, "light red");
  Check(crescent::AttentionRedFor(true) == 0xFFFF453Au, "dark red");
  for (const bool dark : {false, true}) {
    const uint32_t c = crescent::AttentionRedFor(dark);
    Check((c >> 24) == 0xFF && ((c >> 16) & 0xFF) == 0xFF && ((c >> 8) & 0xFF) < 0x50 && (c & 0xFF) < 0x40, "opaque and red");
  }
}

// A 232 wide sidebar's tiles, 44 tall: 55 wide in the four-column grid, 75 with three, 114 with two, and the whole 232 for a lone Favorite.
void DotApartFromTheFavicon() {
  for (const int width : {55, 74, 75, 114, 232}) {
    const AttentionDot dot = FavoriteTileDot(width, 44, false);
    const std::string at = " in a " + std::to_string(width) + " wide tile";
    Check(DotInside(dot, width, 44), "inside" + at);
    // The favicon is 16 wide, centred: the dot is out from its bottom-right corner by the same distance in any tile, so a wide tile's dot is not
    // far from its icon, and it is clear of the icon (its ring starts right of the favicon's right edge, or below its bottom edge).
    const float right = width / 2.0f + 8, bottom = 44 / 2.0f + 8;
    Check(dot.x - right == crescent::kTileDotOutRight, "a fixed distance out from the favicon's right edge" + at);
    Check(dot.y - bottom == crescent::kTileDotOutDown, "and from its bottom edge" + at);
    Check(dot.x - dot.Outer() > right || dot.y - dot.Outer() > bottom, "clear of the favicon" + at);
    Check(dot.x - right <= 12, "close to the favicon, not the tile's corner" + at);
  }
  // On a four-column tile that is by the tile's own corner.
  const AttentionDot four = FavoriteTileDot(55, 44, false);
  Check(55 - four.x < 12 && 44 - four.y < 12, "four columns: by the corner");
}

void DotNarrowTile() {
  // Six columns of a 232 wide sidebar are about 36 wide, and a collapsed sidebar's tile is narrower still: the dot may touch the favicon there but is
  // never cut off, in either direction.
  for (int width = 14; width <= 400; ++width) {
    for (const int height : {20, 30, 44, 60}) {
      for (const bool rtl : {false, true}) {
        if (width < 2 * (crescent::kTileDotRadius + crescent::kTileDotRing) || height < 2 * (crescent::kTileDotRadius + crescent::kTileDotRing)) continue;
        Check(DotInside(FavoriteTileDot(width, height, rtl), width, height), "inside " + std::to_string(width) + " x " + std::to_string(height));
      }
    }
  }
  // Nonsense sizes give a dot, not a crash.
  Check(FavoriteTileDot(0, 0, false).radius > 0 && FavoriteTileDot(-5, -5, true).radius > 0, "nonsense sizes");
}

void DotRightToLeft() {
  for (const int width : {40, 55, 114, 232}) {
    const AttentionDot left_to_right = FavoriteTileDot(width, 44, false);
    const AttentionDot right_to_left = FavoriteTileDot(width, 44, true);
    Check(right_to_left.x == width - left_to_right.x && right_to_left.y == left_to_right.y, "mirrored");
    Check(DotInside(right_to_left, width, 44), "still inside");
  }
}

void DotShows() {
  Check(crescent::ShowsAttentionDot(true, false, false), "wanted: shown");
  Check(!crescent::ShowsAttentionDot(false, false, false), "not wanted: none");
  Check(!crescent::ShowsAttentionDot(true, true, false), "none while loading");
  Check(!crescent::ShowsAttentionDot(true, false, true), "none over a crashed page's icon");
  Check(!crescent::ShowsAttentionDot(true, true, true), "none loading and crashed");
}

// A shut folder's row: the dot when any page in it has one, and the speaker before a camera or a video in its own window.
void MarksOfAFolder() {
  using crescent::MarksTogether;
  using crescent::PageMarks;
  constexpr int kSpeaker = 2;
  Check(MarksTogether({}, {}, kSpeaker) == PageMarks{}, "nothing said, nothing shown");
  Check(MarksTogether({.attention = true}, {}, kSpeaker).attention && MarksTogether({}, {.attention = true}, kSpeaker).attention, "one of them is enough");
  Check(MarksTogether({}, {.alert = 0}, kSpeaker).alert == 0 && MarksTogether({.alert = 0}, {}, kSpeaker).alert == 0, "an alert stays");
  Check(MarksTogether({.alert = 0}, {.alert = kSpeaker}, kSpeaker).alert == kSpeaker && MarksTogether({.alert = kSpeaker}, {.alert = 0}, kSpeaker).alert == kSpeaker, "the speaker first, whichever comes first");
  Check(MarksTogether({.alert = 5}, {.alert = 9}, kSpeaker).alert == 5, "else the first");
  // Only what no other row in view shows.
  using crescent::MarksOutOfView;
  constexpr PageMarks kUnread{.attention = true}, kSounds{.alert = kSpeaker};
  Check(MarksOutOfView({}, kSpeaker) == PageMarks{}, "an empty folder");
  Check(MarksOutOfView({{.depth = 1, .speaks = true, .marks = kUnread}}, kSpeaker) == PageMarks{}, "a pin kept in view shows it itself");
  Check(MarksOutOfView({{.depth = 1, .marks = kUnread}, {.depth = 1, .speaks = true, .marks = kSounds}}, kSpeaker) == kUnread, "the one out of view, and not the other");
  // A folder in it, out of view, or in view and open (then it shows nothing itself): what it hides is this folder's to show.
  Check(MarksOutOfView({{.depth = 1, .folder = true}, {.depth = 2, .marks = kUnread}}, kSpeaker) == kUnread, "at any depth");
  // A shut one in view shows what it hides, at any depth, and what comes after it is looked at again.
  const std::vector<crescent::RowInFolder> nested = {{.depth = 1, .folder = true, .speaks = true}, {.depth = 2, .marks = kUnread}, {.depth = 2, .folder = true}, {.depth = 3, .marks = kUnread}, {.depth = 1, .marks = kSounds}};
  Check(MarksOutOfView(nested, kSpeaker) == kSounds, "a shut folder in view speaks for its own");
}
// END attention-dot-smoke

}  // namespace

int main() {
  DotRed();
  DotApartFromTheFavicon();
  DotNarrowTile();
  DotRightToLeft();
  DotShows();
  MarksOfAFolder();
  if (g_failures == 0) puts("ATTENTION_DOT_PASS");
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
