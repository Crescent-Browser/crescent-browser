// Copyright 2026 Crescent Authors. MIT License.
// The hint that a scrolling panel has more below its fold (space_theme_editor.cc: the "Sidebar appearance" popover scrolls, and its lower rows are out of sight): a small down chevron at the bottom
// of the panel over a short fade of its background. This header decides when the hint shows, how far a click on it scrolls, and when the chevron bounces to catch the eye. Pure (plain numbers), so that
// tools/check-policy-smokes.sh checks it with no Chromium build.
//
// The rules, in short:
//  - shown only while there is more content below the visible part (not when everything fits, not once scrolled to the bottom; it comes back when the person scrolls up again);
//  - a click on the chevron scrolls down about one page;
//  - a few seconds after the panel opens the chevron bounces (down and back), up to three times, a few seconds apart; it stops for good as soon as the person scrolls (or clicks the chevron), or when
//    it is no longer needed (nothing below when a bounce is due); and it never moves when Reduce Motion is on (the chevron is then still, and a click scrolls at once).
#pragma once

#include <algorithm>
#include <cmath>

namespace crescent::scroll_hint {

// Measures, in points. The fade covers the lowest kFadeHeight of the panel; the chevron's button sits in it, kChevronInset above the panel's bottom edge, centred.
inline constexpr int kFadeHeight = 28;
inline constexpr int kChevronWidth = 32;
inline constexpr int kChevronHeight = 22;
inline constexpr int kChevronInset = 2;
// Within this much of the end of the content counts as being at the end (a rounded layout, a fraction of a row).
inline constexpr float kBottomSlack = 4;

// Whether there is more below what is visible: `content` is the height of everything, `viewport` the height of what shows and `offset` how far down the content is scrolled (all in points). False before the
// panel has a size (`viewport` 0), when everything fits, and when scrolled to the bottom (within kBottomSlack of it).
inline constexpr bool HintVisible(float content, float viewport, float offset) {
  if (viewport <= 0) return false;
  return content - (std::max(offset, 0.f) + viewport) > kBottomSlack;
}

// A click on the chevron scrolls down one page less kPageOverlap (so that the last row of the page before stays in sight), but at least half a page, and never past the end. Returns the new offset.
inline constexpr float kPageOverlap = 40;
inline constexpr float PageDownTarget(float offset, float viewport, float content) {
  const float page = std::max(viewport - kPageOverlap, viewport / 2);
  const float end = std::max(0.f, content - viewport);
  return std::clamp(offset + page, 0.f, end);
}
// How long that scroll takes: a short glide, none with Reduce Motion.
inline constexpr int kScrollMs = 260;
inline constexpr int ScrollDurationMs(bool reduced_motion) { return reduced_motion ? 0 : kScrollMs; }

// The nudge: the chevron bounces down and back, kNudges times. The first bounce starts kFirstNudgeDelayMs after the panel opens, each later one kNudgeGapMs after the one before ended, and a bounce takes
// kNudgeMs. It moves kNudgeTravel points at the deepest.
inline constexpr int kNudges = 3;
inline constexpr int kFirstNudgeDelayMs = 3000;
inline constexpr int kNudgeGapMs = 4000;
inline constexpr int kNudgeMs = 600;
inline constexpr float kNudgeTravel = 5;

// Milliseconds until the next bounce is due, `done` bounces having gone: kFirstNudgeDelayMs before the first, kNudgeGapMs between the others; -1 for none, ever again: all done, the person has scrolled
// (`engaged`), or Reduce Motion is on.
inline constexpr int NudgeDelayMs(int done, bool engaged, bool reduced_motion) {
  if (engaged || reduced_motion || done < 0 || done >= kNudges) return -1;
  return done == 0 ? kFirstNudgeDelayMs : kNudgeGapMs;
}

// A bounce is due: it goes only while the hint is shown (there is more below) and the person has not scrolled. When it does not go, it is no longer needed, and no later one is either.
inline constexpr bool NudgeGoes(bool hint_visible, bool engaged) { return hint_visible && !engaged; }

// How far down the chevron is `progress` (0 to 1) through a bounce: down and back, a half wave, so 0 at both ends and kNudgeTravel in the middle.
inline float NudgeOffset(float progress) {
  if (progress <= 0 || progress >= 1) return 0;
  return kNudgeTravel * std::sin(3.14159265358979f * progress);
}

// The person scrolled: the offset changed, and not because the hint's own click did it. (Scrolling by the wheel, the trackpad, the scroll bar or a key moving the focus down all count.)
inline constexpr bool ScrolledByUser(float before, float after, bool by_hint) { return before != after && !by_hint; }

}  // namespace crescent::scroll_hint
