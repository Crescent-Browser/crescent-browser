// Copyright 2026 Crescent Authors. MIT License.
// Where the "Sidebar appearance" popover goes over the Welcome window, when its header gives up its mode switch (theme_popover_policy.h), and when its scroll hint shows and nudges (scroll_hint_policy.h).
// The block between the markers also builds outside Chromium (tools/check-policy-smokes.sh).
#include <stdio.h>

#include <algorithm>
#include <cmath>
#include <string>

#include "crescent/scroll_hint_policy.h"
#include "crescent/theme_popover_policy.h"

namespace {
int g_checks = 0, g_failures = 0;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

// BEGIN theme-popover-smoke
namespace tp = crescent::theme_popover;
using tp::Box;

std::string Show(const Box& b) { return std::to_string(b.x) + "," + std::to_string(b.y) + " " + std::to_string(b.width) + "x" + std::to_string(b.height); }

// A window on a roomy screen: the popover is centred across the left half and down the window.
void PopoverPlacement() {
  const Box screen{0, 25, 1440, 875};  // below the menu bar
  const Box window{100, 80, 1100, 720};
  const Box placed = tp::LeftHalfPlacement(window, screen, 384, 540);
  Check(placed == Box{183, 170, 384, 540}, "centred in the left half: " + Show(placed));
  Check(placed.right() <= window.x + window.width / 2, "its right edge is left of the window's middle");
  Check(placed.y + placed.height / 2 == window.y + window.height / 2, "vertically centred on the window");
  // The size it was asked for is the size it gets.
  Check(placed.width == 384 && placed.height == 540, "size kept");
  // A window at the screen's origin.
  const Box at_origin = tp::LeftHalfPlacement({0, 25, 1000, 700}, screen, 384, 500);
  Check(at_origin.x >= 12 && at_origin.right() <= 500 - 12, "kept clear of the window's edge and of its middle: " + Show(at_origin));
  // The mock-up is on the right: a popover a little wider than a quarter of the window still stays left of the middle.
  const Box wide = tp::LeftHalfPlacement({0, 25, 900, 700}, screen, 420, 500);
  Check(wide.right() <= 450 - 12 && wide.x >= 12, "a wide popover in a 900-wide window: " + Show(wide));
}

// Whatever the window and popover sizes, when the popover can fit in the left half it does, clear of the middle, and always inside the screen.
void PopoverNeverOverRight() {
  const Box screen{0, 25, 1728, 1092};
  int checked = 0;
  for (int window_width = 760; window_width <= 1700; window_width += 20) {
    for (int window_x : {0, 40, 200, 600}) {
      if (window_x + window_width > screen.right()) continue;
      for (int width : {340, 360, 384, 420}) {
        for (int height : {300, 506, 560}) {
          const Box window{window_x, 60, window_width, 740};
          const Box placed = tp::LeftHalfPlacement(window, screen, width, height);
          const bool fits = width <= window_width / 2 - 2 * tp::kGap;
          if (fits) {
            ++checked;
            Check(placed.right() <= window.x + window_width / 2, "never over the right half: " + Show(window) + " / " + Show(placed));
            Check(placed.x >= window.x, "and not outside the window on the left");
            Check(placed.x - window.x >= tp::kGap && window.x + window_width / 2 - placed.right() >= tp::kGap, "with its gap to the window's edge and to the middle: " + Show(placed));
          }
          Check(placed.x >= screen.x && placed.right() <= screen.right() && placed.y >= screen.y && placed.bottom() <= screen.bottom(), "inside the screen: " + Show(window) + " / " + Show(placed));
        }
      }
    }
  }
  Check(checked > 500, "many cases tried");
}

// The screen's edges, a popover taller than the screen, a window that is too narrow, a window that hangs over the screen.
void PopoverScreenEdges() {
  const Box screen{0, 25, 1440, 875};
  // A window low on the screen: the popover is lifted to the screen's bottom edge, not centred below it.
  const Box low = tp::LeftHalfPlacement({100, 500, 1000, 700}, screen, 384, 540);
  Check(low.bottom() == screen.bottom() && low.y == 360, "lifted off the bottom: " + Show(low));
  // A window above the menu bar (dragged up): the popover starts at the screen's top.
  const Box high = tp::LeftHalfPlacement({100, -200, 1000, 500}, screen, 384, 300);
  Check(high.y == screen.y, "pushed down to the screen's top: " + Show(high));
  // Taller than the whole screen: its top wins.
  const Box tall = tp::LeftHalfPlacement({100, 80, 1000, 700}, screen, 384, 1000);
  Check(tall.y == screen.y, "taller than the screen starts at its top: " + Show(tall));
  // Wider than the half (a narrow window): it starts at the window's left edge, so that it covers as little of the right half as it can.
  const Box narrow = tp::LeftHalfPlacement({100, 80, 600, 700}, screen, 384, 540);
  Check(narrow.x == 100, "wider than the half: from the window's left edge: " + Show(narrow));
  // The edge of what fits with its gaps: 376 fits a 800-wide window's half with kGap to spare on both sides; 377 does not, and starts at the window's edge.
  const Box just = tp::LeftHalfPlacement({100, 80, 800, 700}, screen, 376, 540);
  Check(just.x == 112 && just.right() == 488, "just fits: " + Show(just));
  const Box over = tp::LeftHalfPlacement({100, 80, 800, 700}, screen, 377, 540);
  Check(over.x == 100 && over.right() <= 500, "just too wide for its gaps: " + Show(over));
  // A window that hangs over the screen's left edge: the popover is kept on the screen, and this wins over the left half.
  const Box hanging = tp::LeftHalfPlacement({-300, 80, 1000, 700}, screen, 384, 540);
  Check(hanging.x == screen.x && hanging.right() <= screen.right(), "kept on the screen: " + Show(hanging));
  // A second display to the left, with its own origin.
  const Box left_screen{-1920, -1000, 1920, 1000};
  const Box other = tp::LeftHalfPlacement({-1700, -900, 1400, 800}, left_screen, 384, 540);
  Check(other.x >= left_screen.x && other.right() <= -1700 + 700 && other.y >= left_screen.y && other.bottom() <= left_screen.bottom(), "on another display: " + Show(other));
}

// The header: one row when the left half has room for it, else the mode switch goes to the colour field's row. And how much the body shows before it scrolls.
void PopoverHeader() {
  // The header is about 360 wide (title, three mode buttons, Shuffle, Undo, Done); with the margins and gaps it needs a 816-wide window.
  Check(tp::HeaderFits(900, 360) && tp::HeaderFits(816, 360), "fits in 900 and in 816");
  Check(!tp::HeaderFits(815, 360) && !tp::HeaderFits(760, 360), "not in 760");
  Check(tp::HeaderFits(1100, 392) && !tp::HeaderFits(1100, 520), "measured width decides");
  // The compact header (no mode switch) is narrower, so that the narrow windows have room for it.
  Check(tp::HeaderFits(700, 260), "the compact header in 700");
  Check(tp::kHeaderHeight == 32 && tp::kMargin == 12 && tp::kRowGap == 10 && tp::kFieldHeight == 190, "the measures the layout is written with");
  Check(tp::kModeButtonWidth * 3 + 2 * 2 + 6 + tp::kToolButtonWidth * 2 + 6 + 6 + tp::kDoneButtonWidth < 360, "the buttons of the header leave room for a title in 360");
}

void PopoverBody() {
  Check(tp::BodyMax(875) == tp::kBodyMaxHeight, "a roomy screen: the most");
  Check(tp::BodyMax(560) == 440 && tp::BodyMax(500) == 500 - 2 * tp::kGap - 2 * tp::kMargin - tp::kHeaderHeight - tp::kRowGap, "a short screen: what is left of it");
  Check(tp::BodyMax(100) == tp::kBodyMinHeight && tp::BodyMax(0) == tp::kBodyMinHeight, "a tiny screen: the least");
  for (int work = 300; work <= 1200; work += 25) {
    const int body = tp::BodyMax(work);
    const int total = 2 * tp::kMargin + tp::kHeaderHeight + tp::kRowGap + body;
    Check(body >= tp::kBodyMinHeight && body <= tp::kBodyMaxHeight, "within its limits");
    Check(total <= work - 2 * tp::kGap || body == tp::kBodyMinHeight, "the whole popover fits the screen unless even the least does not: " + std::to_string(work));
  }
}
// The scroll hint (scroll_hint_policy.h): shown only while there is more below.
namespace sh = crescent::scroll_hint;

void HintShows() {
  // The popover's body: 722 points of rows in a view of 440 (the most the popover shows), so 282 below the fold.
  Check(sh::HintVisible(722, 440, 0), "more below at the top: shown");
  Check(sh::HintVisible(722, 440, 140), "half way: shown");
  Check(sh::HintVisible(722, 440, 277), "five points from the end: shown");
  Check(!sh::HintVisible(722, 440, 278), "within the slack of the end: hidden");
  Check(!sh::HintVisible(722, 440, 282), "at the bottom: hidden");
  Check(!sh::HintVisible(722, 440, 300), "beyond the bottom (a rubber band): hidden");
  Check(sh::HintVisible(722, 440, 100), "and back again when scrolled up");
  // Everything fits, or nearly (within the slack): nothing to show.
  Check(!sh::HintVisible(300, 440, 0) && !sh::HintVisible(440, 440, 0), "everything fits: hidden");
  Check(!sh::HintVisible(444, 440, 0) && sh::HintVisible(445, 440, 0), "four points over: hidden; five: shown");
  // No size yet (before the first layout): not shown, not an error.
  Check(!sh::HintVisible(0, 0, 0) && !sh::HintVisible(722, 0, 0) && !sh::HintVisible(722, -5, 0), "no viewport: hidden");
  Check(sh::HintVisible(722, 440, -30), "a negative offset (pulled down at the top) is the top");
  Check(!sh::HintVisible(444, 440, -30) && sh::HintVisible(445, 440, -30), "pulled down at the top, a body that all but fits still does not show it");
  // The rule over every position of a body that scrolls: shown exactly while more than the slack remains below.
  int shown = 0;
  for (int offset = 0; offset <= 282; ++offset) {
    const bool visible = sh::HintVisible(722, 440, static_cast<float>(offset));
    Check(visible == (282 - offset > 4), "at " + std::to_string(offset));
    shown += visible;
  }
  Check(shown == 278, "shown over 278 of the 283 positions");
  // Rows coming and going change the answer: a taller body, a shorter one that now fits.
  Check(sh::HintVisible(800, 440, 282) && !sh::HintVisible(430, 440, 0), "the content changes under a still view");
}

void HintPage() {
  // One page less the overlap, and never past the end.
  Check(sh::PageDownTarget(0, 440, 722) == 282, "from the top: the end is nearer than a page");
  Check(sh::PageDownTarget(0, 440, 1200) == 400, "a page less 40 points of overlap");
  Check(sh::PageDownTarget(400, 440, 1200) == 760 && sh::PageDownTarget(760, 440, 1200) == 760, "to the end, and no further");
  Check(sh::PageDownTarget(100, 440, 722) == 282, "never past the end");
  Check(sh::PageDownTarget(0, 60, 400) == 30, "a small view: at least half a page");
  Check(sh::PageDownTarget(0, 440, 300) == 0, "nothing below: no move");
  Check(sh::PageDownTarget(-20, 440, 1200) == 380, "a negative offset counts from where it is, never past the top");
  for (float offset = 0; offset < 282; offset += 7) {
    const float target = sh::PageDownTarget(offset, 440, 722);
    Check(target > offset && target <= 282, "a click always moves down while there is more");
  }
  // Pages: from the top a body three times its view needs three clicks.
  float offset = 0;
  int clicks = 0;
  while (sh::HintVisible(1320, 440, offset) && clicks < 10) {
    offset = sh::PageDownTarget(offset, 440, 1320);
    ++clicks;
  }
  Check(clicks == 3 && offset == 880, "three clicks to the end of a body three views long");
  Check(sh::ScrollDurationMs(false) == 260 && sh::ScrollDurationMs(true) == 0, "a glide, and none with Reduce Motion");
}

// What the nudge does over time, in the order the view does it: wait, bounce, wait, bounce, wait, bounce, stop.
struct Bounces {
  int count = 0;
  int last_start_ms = 0;
  int ended_ms = 0;
};
Bounces Simulate(bool reduced, bool visible, int scroll_at_ms, int hide_at_ms) {
  Bounces result;
  int now = 0;
  bool engaged = false;
  // (Bounded: a schedule that never ends is a failure of the rule, not a hang of the smoke.)
  for (int steps = 0;; ++steps) {
    if (steps > 20) {
      result.count = -1;
      break;
    }
    const int delay = sh::NudgeDelayMs(result.count, engaged, reduced);
    if (delay < 0) break;
    const int due = now + delay;
    // The person scrolls before the bounce is due: it is cancelled (the view stops its timer when the scroll arrives).
    if (scroll_at_ms >= 0 && scroll_at_ms <= due) {
      engaged = true;
      continue;
    }
    now = due;
    const bool still_shown = visible && (hide_at_ms < 0 || now < hide_at_ms);
    if (!sh::NudgeGoes(still_shown, engaged)) break;  // no longer needed: none will be
    result.last_start_ms = now;
    now += sh::kNudgeMs;
    result.ended_ms = now;
    ++result.count;
  }
  return result;
}

void HintNudge() {
  Check(sh::NudgeDelayMs(0, false, false) == 3000, "the first bounce, three seconds after opening");
  Check(sh::NudgeDelayMs(1, false, false) == 4000 && sh::NudgeDelayMs(2, false, false) == 4000, "then four seconds apart");
  Check(sh::NudgeDelayMs(3, false, false) == -1 && sh::NudgeDelayMs(4, false, false) == -1 && sh::NudgeDelayMs(-1, false, false) == -1, "three bounces and no more");
  for (int done = 0; done < 3; ++done) {
    Check(sh::NudgeDelayMs(done, true, false) == -1, "scrolled: none, for good");
    Check(sh::NudgeDelayMs(done, false, true) == -1, "Reduce Motion: none");
    Check(sh::NudgeDelayMs(done, true, true) == -1, "both: none");
  }
  Check(sh::NudgeGoes(true, false) && !sh::NudgeGoes(false, false) && !sh::NudgeGoes(true, true) && !sh::NudgeGoes(false, true), "a due bounce goes only while shown and not scrolled");
  // The whole run: bounces start at 3.0 s, 7.6 s and 12.2 s, and it is over at 12.8 s.
  const Bounces all = Simulate(false, true, -1, -1);
  Check(all.count == 3 && all.last_start_ms == 3000 + 600 + 4000 + 600 + 4000 && all.ended_ms == all.last_start_ms + 600, "three bounces, a few seconds apart: " + std::to_string(all.last_start_ms));
  // The person scrolls (or clicks the chevron) at any time: no more bounces, ever.
  Check(Simulate(false, true, 1000, -1).count == 0, "scrolled before the first");
  Check(Simulate(false, true, 3000, -1).count == 0, "scrolled as the first is due");
  Check(Simulate(false, true, 3500, -1).count == 1, "scrolled during the first: only that one");
  Check(Simulate(false, true, 8000, -1).count == 2, "scrolled after the second");
  Check(Simulate(false, true, 13000, -1).count == 3, "scrolled after the last");
  // Reduce Motion: not once. Nothing to show when one is due: none, and none after.
  Check(Simulate(true, true, -1, -1).count == 0, "Reduce Motion: the chevron stays still");
  Check(Simulate(false, false, -1, -1).count == 0, "hidden when the first is due: none");
  Check(Simulate(false, true, -1, 5000).count == 1, "everything fits after the first: no more");
  // Scrolling is told from the hint's own scroll.
  Check(sh::ScrolledByUser(0, 10, false) && sh::ScrolledByUser(100, 0, false), "an offset that changed: the person scrolled");
  Check(!sh::ScrolledByUser(10, 10, false) && !sh::ScrolledByUser(0, 100, true), "no change, or the click's own glide: not the person");
  // The bounce itself: down and back, a half wave.
  Check(sh::NudgeOffset(0) == 0 && sh::NudgeOffset(1) == 0 && sh::NudgeOffset(-1) == 0 && sh::NudgeOffset(2) == 0, "at rest outside a bounce");
  Check(std::abs(sh::NudgeOffset(0.5f) - sh::kNudgeTravel) < 0.001f, "deepest in the middle");
  float most = 0;
  for (int i = 0; i <= 100; ++i) {
    const float progress = static_cast<float>(i) / 100;
    const float offset = sh::NudgeOffset(progress);
    Check(offset >= 0 && offset <= sh::kNudgeTravel + 0.001f, "down, never up or further than the travel");
    Check(std::abs(offset - sh::NudgeOffset(1 - progress)) < 0.001f, "the way back is the way down");
    most = std::max(most, offset);
  }
  Check(most > 4.9f, "it does reach the travel");
}

void HintMeasures() {
  // The fade and the chevron fit the smallest body there is, and the chevron sits inside the fade.
  Check(sh::kFadeHeight < tp::kBodyMinHeight / 2, "the fade is a short one");
  Check(sh::kChevronHeight + sh::kChevronInset <= sh::kFadeHeight, "the chevron is in the fade");
  Check(sh::kChevronWidth < 100 && sh::kChevronWidth >= sh::kChevronHeight, "a small chevron");
  Check(sh::kNudgeMs < sh::kNudgeGapMs && sh::kNudgeTravel < sh::kChevronInset + 8, "a gentle nudge");
  // The body of the popover: the page is always more than half of what shows, even in the smallest body.
  for (int body = tp::kBodyMinHeight; body <= tp::kBodyMaxHeight; ++body) {
    const float target = sh::PageDownTarget(0, static_cast<float>(body), static_cast<float>(body) * 4);
    Check(target >= body / 2 && target < body, "a page of the body " + std::to_string(body));
  }
}
// END theme-popover-smoke

}  // namespace

int main() {
  PopoverPlacement();
  PopoverNeverOverRight();
  PopoverScreenEdges();
  PopoverHeader();
  PopoverBody();
  HintShows();
  HintPage();
  HintNudge();
  HintMeasures();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
