// Copyright 2026 Crescent Authors. MIT License.
// Little Crescent windows in Mission Control. With macOS's "Group windows by application" on, an app's windows are one pile, stacked in the order they have on
// the desktop, and a window behind a larger one of the same app is hidden. While Mission Control is open Crescent therefore puts its Little Crescent windows in
// front of its larger windows, and puts them back when it closes (mission_control_mac.mm). Which windows move, and where they go back to: pure rules, tested in
// sidebar_policy_smoke.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <span>
#include <vector>

namespace crescent {

// One of Crescent's windows on screen.
struct PileWindow {
  int64_t number = 0;  // the window server's number
  int64_t screen = 0;  // the display it is on: each has its own piles
  int64_t area = 0;
  bool little = false;  // a Little Crescent window
};

struct PileLift {
  int64_t window = 0;
  int64_t above = 0;  // the window it goes directly in front of
  bool operator==(const PileLift&) const = default;
};

// The Little Crescent windows a larger window hides in the pile, each with the frontmost such window. `front_to_back`: Crescent's windows in their order on
// screen. Carried out in this order, the lifts keep the Little Crescent windows' own order.
inline std::vector<PileLift> PileLifts(std::span<const PileWindow> front_to_back) {
  std::vector<PileLift> lifts;
  for (size_t i = 0; i < front_to_back.size(); ++i) {
    const PileWindow& window = front_to_back[i];
    if (!window.little) continue;
    for (const PileWindow& front : front_to_back.first(i)) {
      if (front.little || front.screen != window.screen || front.area <= window.area) continue;
      lifts.push_back({window.number, front.number});
      break;
    }
  }
  return lifts;
}

struct PileRect {
  double x = 0;
  double y = 0;
  double width = 0;
  double height = 0;
};

inline bool SamePlace(const PileRect& a, const PileRect& b) {
  constexpr double kSlack = 3;  // points
  return std::abs(a.x - b.x) <= kSlack && std::abs(a.y - b.y) <= kSlack && std::abs(a.width - b.width) <= kSlack && std::abs(a.height - b.height) <= kSlack;
}

struct ShownWindow {
  PileRect place;  // where the window is
  PileRect drawn;  // where the window server draws it
};

// Whether two windows are drawn as Mission Control draws them: neither in its place, and rearranged. Windows that all moved by the same way are on a Space that
// slides in or out, and one window alone out of its place is being dragged.
inline bool DrawnInPile(const ShownWindow& a, const ShownWindow& b) {
  if (SamePlace(a.place, a.drawn) || SamePlace(b.place, b.drawn)) return false;
  const double x = a.drawn.x - a.place.x, y = a.drawn.y - a.place.y;
  return !SamePlace({a.place.x + x, a.place.y + y, a.place.width, a.place.height}, a.drawn) ||
         !SamePlace({b.place.x + x, b.place.y + y, b.place.width, b.place.height}, b.drawn);
}

// Whether a window drawn at `rest` while Mission Control was open is on its way back to its place: Mission Control closes by moving every window there in a straight
// line, so its corner and its size have all come as far. Windows that a pile rearranges go elsewhere.
inline bool HeadingHome(const PileRect& rest, const PileRect& drawn, const PileRect& place) {
  constexpr double kFar = 20;  // points a value has to go for its share to tell anything
  double least = 1, most = 0;
  int told = 0;
  for (const auto side : {&PileRect::x, &PileRect::y, &PileRect::width, &PileRect::height}) {
    const double way = place.*side - rest.*side;
    if (std::abs(way) < kFar) continue;
    const double share = (drawn.*side - rest.*side) / way;
    least = std::min(least, share);
    most = std::max(most, share);
    ++told;
  }
  return told >= 2 && least >= 0.04 && most - least <= 0.04;
}

// Where a lifted window goes back to: directly behind the window this returns, the rearmost now of those that were in front of it (`was_behind`). One of them may
// have come forward since, when it was the one picked in Mission Control. 0: none of them is on screen, or it is behind them all already.
inline int64_t PileReturn(int64_t window, std::span<const int64_t> was_behind, std::span<const int64_t> now_front_to_back) {
  int64_t rearmost = 0;
  bool passed = false;  // `window` itself comes before `rearmost`
  bool seen = false;
  for (const int64_t number : now_front_to_back) {
    if (number == window) {
      seen = true;
    } else if (std::ranges::find(was_behind, number) != was_behind.end()) {
      rearmost = number;
      passed = seen;
    }
  }
  return passed ? rearmost : 0;
}

struct PileMove {
  int64_t window = 0;
  int64_t behind = 0;  // the window it goes directly behind
  bool operator==(const PileMove&) const = default;
};

// The moves that put the lifted windows on screen back (`lifted`: each with the windows that were in front of it), all worked out from one look at the screen: a
// move just made does not show there yet. `picked`: the one that stays in front, as it was picked in Mission Control.
inline std::vector<PileMove> PileReturns(const std::map<int64_t, std::vector<int64_t>>& lifted, std::vector<int64_t> now_front_to_back, int64_t picked) {
  std::vector<PileMove> moves;
  // Front to back, so that each finds those that were in front of it in place.
  for (const int64_t window : std::vector<int64_t>(now_front_to_back)) {
    const auto it = lifted.find(window);
    if (it == lifted.end() || window == picked) continue;
    const int64_t behind = PileReturn(window, it->second, now_front_to_back);
    if (!behind) continue;
    moves.push_back({window, behind});
    std::erase(now_front_to_back, window);
    now_front_to_back.insert(std::ranges::find(now_front_to_back, behind) + 1, window);
  }
  return moves;
}

}  // namespace crescent
