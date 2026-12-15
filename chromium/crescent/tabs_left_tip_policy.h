// Copyright 2026 Crescent Authors. MIT License.
// The one-time "try tabs on the left" bubble (crescent/tabs_left_tip.h): when it
// shows, which side it speaks of (the right for a sidebar set there), and what
// its short film shows at each moment. Pure; tested in sidebar_policy_smoke
// (TABS_LEFT_TIP_PASS).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>

#include "base/time/time.h"

namespace crescent {

// Local State: the bubble was shown once, for this browser on this computer.
inline constexpr char kTabsLeftTipShownPref[] = "crescent.tabs_left_tip_shown";

// A tab shows none of its name when its title is not drawn, or has room for
// less than most of a letter (a faded sliver beside the icon).
inline constexpr int kTabsLeftTipNameWidth = 6;
inline bool TabShowsNoName(bool title_drawn, int title_width) {
  return !title_drawn || title_width < kTabsLeftTipNameWidth;
}

// A window whose strip has just been laid out.
struct TabsLeftTipWindow {
  bool shown_before = false;
  bool normal = false;          // A browser window: no popup, app, DevTools or picture-in-picture window.
  bool off_the_record = false;  // Private or guest.
  bool tabs_on_top = false;
  bool in_front = false;        // The window the person is using.
  bool popup_open = false;      // Another bubble, a dialog or a menu is up.
  int today_tabs = 0;           // The Today tabs the strip shows.
  int nameless = 0;             // Of them, those that show none of their name.
};
// Whether the bubble shows now: once ever, in a normal window with tabs on top,
// when more than half of its Today tabs show no name and nothing else is up.
// Otherwise it waits for the next time all of this holds.
inline bool TabsLeftTipDue(const TabsLeftTipWindow& window) {
  return !window.shown_before && window.normal && !window.off_the_record && window.tabs_on_top &&
         window.in_front && !window.popup_open && window.today_tabs > 0 && window.nameless * 2 > window.today_tabs;
}

// ------------------------------------------------------------------ the side --

// The side the sidebar comes to: the right where the person set it there, and in
// a right-to-left window, whatever the setting says.
inline bool TabsLeftTipOnRight(bool set_right, bool right_to_left) { return set_right || right_to_left; }
// The bubble's second line, and what a screen reader calls the film.
inline const char16_t* TabsLeftTipSubtitle(bool on_right) {
  return on_right ? u"Try tabs on the right." : u"Try tabs on the left.";
}
inline const char16_t* TabsLeftTipFilmName(bool on_right) {
  return on_right ? u"Animation: tabs move into a panel on the right with their full names, one is pinned, and the "
                    u"panel hides and comes back"
                  : u"Animation: tabs move into a panel on the left with their full names, one is pinned, and the "
                    u"panel hides and comes back";
}
// Where something `width` wide, `x` from the left of a space `space` wide, goes:
// there, or mirrored.
inline float TabsLeftTipPlace(float x, float width, float space, bool mirrored) {
  return mirrored ? space - x - width : x;
}

// ------------------------------------------------------------------ the film --

// One loop: the crowded strip, the tabs moving into a panel at the side with
// their full names, the Pin keys pressed and a row moving above the line, the
// sidebar keys pressed twice and the panel hiding and coming back.
inline constexpr base::TimeDelta kTabsLeftTipLoop = base::Seconds(9);
// With Reduce Motion the film holds this moment: the panel open, a row pinned.
inline constexpr double kTabsLeftTipStill = 0.54;

struct TabsLeftTipFrame {
  double top = 1;        // The top strip: 1 in place, 0 gone.
  double panel = 0;      // The left panel: 0 hidden, 1 open (the page makes room as it does).
  double page_up = 0;    // The page: 0 under the top strip, 1 up to the top.
  double pinned = 0;     // The row being pinned: 0 below the line, 1 above it.
  double pin_keys = 0;   // The Pin keys: how visible.
  double pin_press = 0;  // ... and how far pressed.
  double side_keys = 0;
  double side_press = 0;
  int step = -1;         // The line lit below the film, 0 to 2; -1 none.
};

namespace tabs_left_tip {
struct Key {
  double at, value;
};
// The value at `t` between the keys around it, eased in and out.
inline double Between(double t, std::initializer_list<Key> keys) {
  const Key* before = keys.begin();
  for (const Key& key : keys) {
    if (key.at >= t) {
      if (key.at == before->at) return key.value;
      const double x = (t - before->at) / (key.at - before->at);
      return before->value + (key.value - before->value) * x * x * (3 - 2 * x);
    }
    before = &key;
  }
  return before->value;
}
}  // namespace tabs_left_tip

// The moment `t` of the loop, from 0 up to 1.
inline TabsLeftTipFrame TabsLeftTipFrameAt(double t) {
  using tabs_left_tip::Between;
  t = std::clamp(t, 0.0, 1.0);
  TabsLeftTipFrame frame;
  frame.top = Between(t, {{0, 1}, {.18, 1}, {.26, 0}, {.95, 0}, {1, 1}});
  frame.panel = Between(t, {{0, 0}, {.18, 0}, {.28, 1}, {.63, 1}, {.69, 0}, {.80, 0}, {.86, 1}, {.95, 1}, {1, 0}});
  frame.page_up = Between(t, {{0, 0}, {.18, 0}, {.28, 1}, {.95, 1}, {1, 0}});
  frame.pinned = Between(t, {{0, 0}, {.43, 0}, {.50, 1}, {.96, 1}, {1, 0}});
  frame.pin_keys = Between(t, {{0, 0}, {.36, 0}, {.39, 1}, {.52, 1}, {.55, 0}, {1, 0}});
  frame.pin_press = Between(t, {{0, 0}, {.42, 0}, {.44, 1}, {.47, 0}, {1, 0}});
  frame.side_keys = Between(t, {{0, 0}, {.56, 0}, {.59, 1}, {.91, 1}, {.94, 0}, {1, 0}});
  frame.side_press = Between(t, {{0, 0}, {.61, 0}, {.63, 1}, {.66, 0}, {.76, 0}, {.80, 1}, {.83, 0}, {1, 0}});
  frame.step = t < .375 ? 0 : t < .565 ? 1 : t < .975 ? 2 : 0;
  return frame;
}
// The still frame, with Reduce Motion: no keys, and no line lit.
inline TabsLeftTipFrame TabsLeftTipStillFrame() {
  TabsLeftTipFrame frame = TabsLeftTipFrameAt(kTabsLeftTipStill);
  frame.pin_keys = frame.pin_press = frame.side_keys = frame.side_press = 0;
  frame.step = -1;
  return frame;
}
// The moment of the loop `elapsed` after the film began.
inline double TabsLeftTipMoment(base::TimeDelta elapsed) {
  const double loops = elapsed / kTabsLeftTipLoop;
  return loops <= 0 ? 0.0 : loops - static_cast<int64_t>(loops);
}

}  // namespace crescent
