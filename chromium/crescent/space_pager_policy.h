// Copyright 2026 Crescent Authors. MIT License.
// The Space pager: a sideways two-finger swipe over the sidebar moves the
// Space's content with the fingers, one to one. On release it settles on
// Arc's curve, cubic-bezier(0.27, 1, 0.18, 1), at 320 ms a page: past 30% of
// the sidebar's width, or flicked towards a neighbour, it goes on to that
// Space; otherwise it springs back. Where there is no neighbour the content
// resists. Next and Previous wrap from the last Space to the first when there
// are more than two. Pure (positions, times and choices), unit-tested in
// sidebar_policy_smoke; profile_handoff.cc applies it.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>

#include "base/time/time.h"

namespace crescent {

struct SpacePagerMetrics {
  base::TimeDelta page = base::Milliseconds(320);
  double commit_fraction = 0.3;  // Of the sidebar's width.
  double flick_speed = 0.5;      // DIP per millisecond.
  double flick_distance = 16;    // DIP moved before a flick counts.
  double resistance = 0.3;       // Movement kept where there is no neighbour.
};

// Arc's curve, cubic-bezier(0.27, 1, 0.18, 1).
inline constexpr double kSpacePagerCurve[4] = {0.27, 1, 0.18, 1};

// Only footer icons supply a direction. A missing or unchanged stop has none.
inline int SpaceIconDirection(int from, int to, int count) {
  if (from < 0 || to < 0 || from >= count || to >= count) return 0;
  return (to > from) - (to < from);
}

inline bool ShouldSlideSpace(int icon_direction, bool reduced_motion, bool lists_visible) {
  return icon_direction != 0 && !reduced_motion && lists_visible;
}

// A Profile can finish loading after the source sidebar closes. Each request
// owns its ticket. Only another selection on that sidebar supersedes it.
struct SpaceIconSelection {
  bool superseded = false;
};

inline void SupersedeSpaceIconSelection(const std::shared_ptr<SpaceIconSelection>& pending) {
  if (pending) pending->superseded = true;
}

inline std::shared_ptr<const SpaceIconSelection> NewSpaceIconSelection(
    std::shared_ptr<SpaceIconSelection>& pending) {
  SupersedeSpaceIconSelection(pending);
  return pending = std::make_shared<SpaceIconSelection>();
}

// A new list enters from its icon's side. When retargeting, keep the distance
// still on screen, even if the new icon is on the opposite side.
inline double SpaceSlideStart(int direction, int width, std::optional<double> current) {
  return direction * std::min<double>(width, current ? std::abs(*current) : width);
}

// Where the content is for `travel` DIP of finger movement (positive: to the
// right, towards the previous Space). One to one towards a neighbour, resisted
// otherwise, never past one page.
inline double SpacePagerOffset(double travel, int width, bool has_previous, bool has_next,
                               const SpacePagerMetrics& m = {}) {
  if (width <= 0) return 0;
  const bool open = travel > 0 ? has_previous : has_next;
  const double offset = open ? travel : travel * m.resistance;
  return std::clamp(offset, -static_cast<double>(width), static_cast<double>(width));
}

// On release: -1 for the previous Space, +1 for the next, 0 to spring back.
// `velocity` is the offset's speed in DIP per millisecond.
inline int SpacePagerTarget(double offset, double velocity, int width, bool has_previous, bool has_next,
                            const SpacePagerMetrics& m = {}) {
  if (width <= 0 || offset == 0) return 0;
  const int direction = offset > 0 ? -1 : 1;
  if (!(direction < 0 ? has_previous : has_next)) return 0;
  const bool towards = velocity * offset > 0;
  const bool fast = std::abs(velocity) >= m.flick_speed;
  // Flicked back towards where it started: stay.
  if (fast && !towards) return 0;
  const bool far = std::abs(offset) >= m.commit_fraction * width;
  const bool flick = fast && towards && std::abs(offset) >= m.flick_distance;
  return far || flick ? direction : 0;
}

// Windows sends a touchpad's two fingers, a tilt wheel and a horizontal wheel as wheel messages: one axis each, in units of a
// wheel notch, with no begin, no end and no mark on momentum. A short pause ends the gesture, and it steps at most once.
struct SpaceWheelMetrics {
  int notch = 120;                     // A tilt or horizontal wheel sends whole ones (ui::MouseWheelEvent::kWheelDelta).
  double dip_per_delta = 100.0 / 120;  // As far as a list scrolls for the same delta.
  int decide = 30;                     // Delta, both axes together, before a touchpad's gesture is sideways or not.
  int vertical_again = 90;             // Delta of vertical messages in a row, after a step, that is a scroll of its own.
  int64_t pause_ms = 200;
};

enum class SpaceWheelUse {
  kLeave,   // Not the swipe's: a vertical scroll.
  kTake,    // The gesture's, with nothing to do.
  kFollow,  // The lists follow `travel`.
  kNotch,   // A wheel's tick: one step towards `direction`.
};
struct SpaceWheelResult {
  SpaceWheelUse use = SpaceWheelUse::kLeave;
  double travel = 0;  // In all, DIP; positive: to the right, towards the previous Space.
  int direction = 0;  // -1 for the previous Space, +1 for the next.
};

// One for the whole browser: after a step to another Profile the rest of the gesture arrives at that Profile's window.
class SpaceWheelGesture {
 public:
  // `x`: positive to the right, as Windows counts it (natural scrolling: the fingers go left). `y`: positive up.
  SpaceWheelResult Add(int x, int y, int64_t time_ms, const SpaceWheelMetrics& m = {}) {
    if (state_ != State::kIdle && time_ms - last_ms_ >= m.pause_ms) Reset();
    last_ms_ = time_ms;
    if (x == 0 && y == 0) return {state_ == State::kSideways || state_ == State::kSpent || state_ == State::kNotched ? SpaceWheelUse::kTake : SpaceWheelUse::kLeave};
    switch (state_) {
      case State::kVertical:
        return {};
      case State::kSpent:
        vertical_run_ = x != 0 ? 0 : vertical_run_ + std::abs(y);
        if (vertical_run_ < m.vertical_again) return {SpaceWheelUse::kTake};
        state_ = State::kVertical;
        return {};
      case State::kNotched:  // A wheel has no momentum: turned back it steps back, and a vertical turn is a scroll at once.
        if (x == 0) {
          state_ = State::kVertical;
          return {};
        }
        if (x % m.notch == 0 && (x > 0) != (notch_ > 0)) return Notch(x);
        return {SpaceWheelUse::kTake};
      case State::kSideways:
        sum_x_ += x;
        return Follow(m);
      case State::kIdle:
        if (y == 0 && x % m.notch == 0) return Notch(x);
        state_ = State::kUndecided;
        [[fallthrough]];
      case State::kUndecided:
        sum_x_ += x;
        abs_x_ += std::abs(x);
        abs_y_ += std::abs(y);
        if (abs_x_ + abs_y_ < m.decide) return {x != 0 ? SpaceWheelUse::kTake : SpaceWheelUse::kLeave};
        if (abs_x_ > 2 * abs_y_ && sum_x_ != 0) {
          state_ = State::kSideways;
          return Follow(m);
        }
        state_ = State::kVertical;
        return {};
    }
    return {};
  }
  // A message that can begin a swipe the lists follow: neither a wheel's whole tick nor a vertical scroll.
  static bool MaySwipe(int x, int y, const SpaceWheelMetrics& m = {}) { return x != 0 && (y != 0 || x % m.notch != 0); }
  bool idle(int64_t time_ms, const SpaceWheelMetrics& m = {}) const { return state_ == State::kIdle || time_ms - last_ms_ >= m.pause_ms; }
  bool following() const { return state_ == State::kSideways; }
  // The gesture has stepped, or may not: what is left of it is taken and does nothing.
  void Spend(int64_t time_ms) {
    Reset();
    state_ = State::kSpent;
    last_ms_ = time_ms;
  }
  // There is nothing to swipe to: the gesture is left alone.
  void Leave() { state_ = State::kVertical; }
  void Reset() { *this = SpaceWheelGesture(); }

 private:
  enum class State { kIdle, kUndecided, kSideways, kSpent, kNotched, kVertical };
  SpaceWheelResult Notch(int x) {
    state_ = State::kNotched;
    notch_ = x > 0 ? 1 : -1;
    return {SpaceWheelUse::kNotch, 0, notch_};
  }
  SpaceWheelResult Follow(const SpaceWheelMetrics& m) const { return {SpaceWheelUse::kFollow, -sum_x_ * m.dip_per_delta}; }

  State state_ = State::kIdle;
  int64_t last_ms_ = 0;
  int sum_x_ = 0, abs_x_ = 0, abs_y_ = 0, vertical_run_ = 0, notch_ = 0;
};

// The stop after `index` going `direction`, among `count` stops in order;
// wraps around only when there are more than two.
inline std::optional<int> NextSpaceStop(int index, int direction, int count) {
  if (index < 0 || index >= count || direction == 0) return std::nullopt;
  const int next = index + (direction > 0 ? 1 : -1);
  if (next >= 0 && next < count) return next;
  if (count > 2) return (next + count) % count;
  return std::nullopt;
}

// How long a slide from `from` to `to` takes: 320 ms for a whole page, never
// less than a quarter of that.
inline base::TimeDelta SpacePagerDuration(double from, double to, int width, const SpacePagerMetrics& m = {}) {
  if (width <= 0) return base::TimeDelta();
  const double pages = std::abs(to - from) / width;
  return m.page * std::clamp(pages, 0.25, 1.0);
}

}  // namespace crescent
