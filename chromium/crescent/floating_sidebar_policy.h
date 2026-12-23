// Copyright 2026 Crescent Authors. MIT License.
// The floating sidebar. With the sidebar hidden (⌘S), resting the pointer on
// the page's leading edge shows the sidebar as a card over the page, and the
// card slides away 300 ms after the pointer leaves it. Pure policy (geometry,
// times and flags), so it is unit-tested without views; floating_sidebar.cc
// applies it to a window.
// - Only the focused window reveals, and not while a menu or the address
//   popup is open. The pointer has to come to rest on the edge: crossing it on
//   the way into the window doesn't count (the same test as Chromium's
//   expand-on-hover for a collapsed tab strip). Resting on the download count
//   in the bottom corner doesn't either: it has a list of its own
//   (crescent/download_indicator_policy.h).
// - The card stays while the pointer is on it or within 30 DIP of it, and
//   while it is in use: a menu, a drag or a resize it started, a text field in
//   it, or a popup it opened under the pointer.
#pragma once
#include <algorithm>
#include <cstdlib>
#include <optional>

#include "base/numerics/safe_conversions.h"
#include "base/time/time.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"

namespace crescent {

struct FloatingSidebarMetrics {
  int edge = 14;         // The reveal strip along the page's leading edge.
  int margin = 24;       // The widest window margin beyond the page that is part of the strip.
  int inset = 7;         // The card's gap to the page's leading and bottom edges. At the top there is none: it hangs from the bar above the page.
  int radius = 12;       // The card's bottom corners. The top ones are square, against that bar.
  int exit_margin = 30;  // How far past the card the pointer may stray.
  bool on_right = false;  // The sidebar is on the right edge: everything mirrors.
  base::TimeDelta retreat_delay = base::Milliseconds(300);
  base::TimeDelta slide = base::Milliseconds(200);
  // Resting on the edge: at least `settle` and `samples` pointer samples,
  // with horizontal travel below `max_speed` DIP per millisecond.
  base::TimeDelta settle = base::Milliseconds(50);
  base::TimeDelta sample_interval = base::Milliseconds(10);
  int samples = 3;
  double max_speed = 0.25;
};

// The card's bounds over `page` (both in the window's layout coordinates,
// leading edge on the left). `shown` is the slide: 0 is just off the page's
// leading edge, 1 is in place. The card keeps the docked sidebar's width
// unless the page is too narrow for it.
inline gfx::Rect FloatingSidebarBounds(const gfx::Rect& page, int width, double shown,
                                       const FloatingSidebarMetrics& m = {}) {
  const int w = std::clamp(width, 0, std::max(0, page.width() - 2 * m.inset));
  const int h = std::max(0, page.height() - m.inset);
  const double slide = 1.0 - std::clamp(shown, 0.0, 1.0);
  const int slid = base::ClampRound(slide * (w + m.inset));
  const int x = m.on_right ? page.right() - m.inset - w + slid : page.x() + m.inset - slid;
  return gfx::Rect(x, page.y(), w, h);
}

// Whether `pointer` is on the strip that reveals the card: the page's own
// leading edge and the window's margin beyond it, down to the window's bottom.
// `page` starts below the page bars, so a hover on a bar's buttons or the
// window buttons beside it never reveals. A side panel beside the page is
// wider than a margin, so it never reveals the card either.
inline bool InFloatingSidebarEdge(const gfx::Point& pointer, const gfx::Rect& page,
                                  const FloatingSidebarMetrics& m = {}, const gfx::Rect& window = {}) {
  if (page.IsEmpty() || pointer.y() < page.y()) return false;
  const bool margin_below = !window.IsEmpty() && window.bottom() - page.bottom() <= m.margin;
  if (pointer.y() >= (margin_below ? window.bottom() : page.bottom())) return false;
  if (m.on_right) {
    const bool beyond = !window.IsEmpty() && window.right() - page.right() <= m.margin;
    return pointer.x() >= page.right() - m.edge && pointer.x() < (beyond ? window.right() : page.right());
  }
  const bool beyond = !window.IsEmpty() && page.x() - window.x() <= m.margin;
  return pointer.x() >= (beyond ? window.x() : page.x()) && pointer.x() < page.x() + m.edge;
}

// Whether the pointer has come to rest on the edge. Feed it every pointer
// sample taken while the pointer is on the edge; Reset() when it leaves.
class FloatingSidebarEdgeRest {
 public:
  bool Sample(const gfx::Point& pointer, base::TimeTicks now, const FloatingSidebarMetrics& m = {}) {
    if (!start_) {
      start_ = now;
      origin_ = pointer;
      samples_ = 1;
      return false;
    }
    ++samples_;
    const base::TimeDelta elapsed = now - *start_;
    if (elapsed <= m.settle || samples_ < m.samples) return false;
    return std::abs(pointer.x() - origin_.x()) / elapsed.InMillisecondsF() < m.max_speed;
  }
  void Reset() {
    start_.reset();
    samples_ = 0;
  }
  bool active() const { return start_.has_value(); }

 private:
  std::optional<base::TimeTicks> start_;
  gfx::Point origin_;
  int samples_ = 0;
};

struct FloatingSidebarInput {
  bool hidden = false;          // The sidebar is hidden (⌘S) in a normal window.
  bool enabled = true;          // The setting allows the edge.
  bool window_active = false;   // The window has focus.
  bool menu_open = false;       // Any menu is showing.
  bool address_popup = false;   // The address field's suggestions are open.
  bool held = false;            // The card's own menu, drag, resize, text field or popup.
  bool shown = false;           // The card is in, or coming in.
  bool pointer_in_window = false;
  gfx::Point pointer;           // In the same coordinates as `page` and `card`.
  gfx::Rect page;               // Below the page bars.
  gfx::Rect card;               // Where the card rests.
  gfx::Rect window;             // The browser view (its margins reveal too).
  gfx::Rect corner;             // The download count in the corner; empty without one.
};

enum class FloatingSidebarStep {
  kNone,          // Hidden and staying hidden.
  kWatchEdge,     // The pointer is on the edge: reveal once it rests there.
  kStay,          // Shown and staying: cancel a pending retreat.
  kRetreatSoon,   // Shown, but the pointer left: retreat after the delay.
  kRetreatNow,    // Shown, and it has to go now.
};

inline FloatingSidebarStep NextFloatingSidebarStep(const FloatingSidebarInput& in,
                                                    const FloatingSidebarMetrics& m = {}) {
  if (!in.hidden || !in.enabled) {
    return in.shown ? FloatingSidebarStep::kRetreatNow : FloatingSidebarStep::kNone;
  }
  if (!in.shown) {
    const bool may_reveal = in.window_active && !in.menu_open && !in.address_popup && in.pointer_in_window &&
                            !in.corner.Contains(in.pointer) &&
                            InFloatingSidebarEdge(in.pointer, in.page, m, in.window);
    return may_reveal ? FloatingSidebarStep::kWatchEdge : FloatingSidebarStep::kNone;
  }
  if (in.address_popup) return FloatingSidebarStep::kRetreatNow;
  // A menu or popup the card opened can take focus from the window, so this
  // comes before the focus test.
  if (in.held || in.menu_open) return FloatingSidebarStep::kStay;
  if (!in.window_active) return FloatingSidebarStep::kRetreatNow;
  gfx::Rect reach = in.card;
  reach.Outset(m.exit_margin);
  if (in.pointer_in_window && reach.Contains(in.pointer)) return FloatingSidebarStep::kStay;
  return FloatingSidebarStep::kRetreatSoon;
}

// A click on the page beside the card (not on the card) sends it away.
inline bool FloatingSidebarClickRetreats(bool shown, const gfx::Point& click, const gfx::Rect& card,
                                         const gfx::Rect& page) {
  return shown && page.Contains(click) && !card.Contains(click);
}

}  // namespace crescent
