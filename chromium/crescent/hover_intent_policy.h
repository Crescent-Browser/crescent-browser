// Copyright 2026 Crescent Authors. MIT License.
// When a hover should open or close a preview. Shared by Favorites' live
// previews and folder popups. Pure policy (times and geometry only), so it is
// unit-tested without views:
// - A first preview waits for the pointer to rest (500 ms). Moving on to
//   another tile while one is open, or just after one closed, takes 120 ms.
// - Leaving the tile towards the preview (inside the triangle from where the
//   pointer left to the preview's near edge) keeps it open for 350 ms;
//   leaving any other way closes it after 150 ms.
// Rows that slide under a still pointer are not a hover: callers ignore
// synthesized enter events (ui::Event::IsSynthesized()).
#pragma once
#include <algorithm>
#include <cmath>
#include <optional>

#include "base/time/time.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect_f.h"

namespace crescent {

struct HoverIntentTiming {
  base::TimeDelta rest = base::Milliseconds(500);
  base::TimeDelta warm = base::Milliseconds(120);
  base::TimeDelta warm_window = base::Seconds(1);
  base::TimeDelta aim = base::Milliseconds(350);
  base::TimeDelta leave = base::Milliseconds(150);
  // A pointer that keeps coming nearer to the card is waited for, however slow it is: `aim` counts from its last step nearer.
  bool follow = false;
};

// A Favorite's preview or media card.
inline HoverIntentTiming FavoriteHoverTiming() {
  HoverIntentTiming timing;
  timing.follow = true;
  return timing;
}

// A folder's preview waits for the pointer to rest on its row for a full second (owner 2026-12-15), also when a
// preview is open or one just closed: moving down the folder list does not open each folder in turn.
inline HoverIntentTiming FolderPreviewHoverTiming() {
  HoverIntentTiming timing;
  timing.rest = base::Seconds(1);
  timing.warm = base::Seconds(1);
  return timing;
}

// Whether a waiting hover may open the folder's preview now: not while a menu is open, a row is being dragged or
// the pointer has left.
inline bool FolderPreviewMayOpen(bool pointer_inside, bool menu_open, bool dragging) {
  return pointer_inside && !menu_open && !dragging;
}

inline base::TimeDelta HoverShowDelay(bool preview_open, std::optional<base::TimeTicks> last_closed,
                                      base::TimeTicks now, const HoverIntentTiming& timing = {}) {
  const bool warm = preview_open || (last_closed && now - *last_closed <= timing.warm_window);
  return warm ? timing.warm : timing.rest;
}

namespace internal {
inline float Cross(gfx::PointF a, gfx::PointF b, gfx::PointF p) {
  return (b.x() - a.x()) * (p.y() - a.y()) - (b.y() - a.y()) * (p.x() - a.x());
}
}  // namespace internal

// Whether `point` lies in the triangle from `origin` (where the pointer left
// the tile) to the edge of `card` that faces it.
inline bool InAimTriangle(gfx::PointF origin, gfx::PointF point, const gfx::RectF& card) {
  gfx::PointF a, b;
  if (origin.y() <= card.y()) {
    a = card.origin(); b = card.top_right();
  } else if (origin.y() >= card.bottom()) {
    a = card.bottom_left(); b = card.bottom_right();
  } else if (origin.x() <= card.x()) {
    a = card.origin(); b = card.bottom_left();
  } else if (origin.x() >= card.right()) {
    a = card.top_right(); b = card.bottom_right();
  } else {
    return true;  // Started inside the card.
  }
  const float d1 = internal::Cross(origin, a, point);
  const float d2 = internal::Cross(a, b, point);
  const float d3 = internal::Cross(b, origin, point);
  const bool negative = d1 < 0 || d2 < 0 || d3 < 0;
  const bool positive = d1 > 0 || d2 > 0 || d3 > 0;
  return !(negative && positive);
}

// Tracks one open preview after the pointer leaves its tile and card.
class HoverLeaveTracker {
 public:
  explicit HoverLeaveTracker(HoverIntentTiming timing = {}) : timing_(timing) {}

  // The pointer is over the tile or the card.
  void Inside(gfx::PointF point) {
    last_inside_ = point;
    deadline_.reset();
    nearest_.reset();
  }

  // The pointer is outside both. Returns true once the preview should close.
  bool Outside(gfx::PointF point, const gfx::RectF& card, base::TimeTicks now) {
    const bool aiming = last_inside_ && InAimTriangle(*last_inside_, point, card);
    if (timing_.follow && aiming) {
      const float distance = DistanceTo(point, card);
      if (!nearest_ || distance < *nearest_) {
        nearest_ = distance;
        deadline_ = now + timing_.aim;
      }
    }
    if (!deadline_) {
      deadline_ = now + (aiming ? timing_.aim : timing_.leave);
    } else if (!aiming) {
      deadline_ = std::min(*deadline_, now + timing_.leave);
    }
    return now >= *deadline_;
  }

 private:
  static float DistanceTo(gfx::PointF point, const gfx::RectF& card) {
    const float x = std::max({card.x() - point.x(), 0.f, point.x() - card.right()});
    const float y = std::max({card.y() - point.y(), 0.f, point.y() - card.bottom()});
    return std::hypot(x, y);
  }

  HoverIntentTiming timing_;
  std::optional<gfx::PointF> last_inside_;
  std::optional<float> nearest_;  // how near to the card the pointer has come since
  std::optional<base::TimeTicks> deadline_;
};

}  // namespace crescent
