// Copyright 2026 Crescent Authors. MIT License.
// The pictures the Space pager shows beside the content while a swipe follows the fingers, and the window swap that
// follows a switch between Profiles. Pure (rectangles, scales, times); unit-tested in sidebar_policy_smoke;
// profile_handoff.cc and prism_views.cc apply it.
//
// A picture is a copy of a sidebar's tab lists, taken from their layers. Three things went wrong with the first
// version, and each is a rule here:
//  * A layer copy request is in DIP: cc applies the device scale itself. Scaling the area first asked for twice the
//    height from twice the offset on a Retina screen, and the bitmap was then stretched into a 1x rectangle.
//    PlanPictureCopy never scales the request, and a picture draws at its own DIP size, never stretched.
//  * Each part's place was kept in the capturing window's sidebar coordinates, with that Profile's Favorites height
//    taken off. A neighbour with a shorter Favorites grid then covered this window's second Favorites row. A part is
//    kept relative to the top of the lists below the Favorites, and placed from the showing window's own.
//  * A picture of another size or scale is not drawn at all (the pager slides the new content in instead).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace crescent {

struct PictureRect {
  int x = 0, y = 0, width = 0, height = 0;
  int right() const { return x + width; }
  int bottom() const { return y + height; }
  bool empty() const { return width <= 0 || height <= 0; }
  bool operator==(const PictureRect&) const = default;
};

inline std::optional<PictureRect> IntersectPictureRects(const PictureRect& a, const PictureRect& b) {
  const int left = std::max(a.x, b.x);
  const int top = std::max(a.y, b.y);
  const int end_x = std::min(a.right(), b.right());
  const int end_y = std::min(a.bottom(), b.bottom());
  if (end_x <= left || end_y <= top) return std::nullopt;
  return PictureRect{left, top, end_x - left, end_y - top};
}

// What to ask a layer's copy request for, and the bitmap it must come back as. The request area is the DIP area, as it
// is: cc applies the device scale itself, so a request in pixels would be scaled twice.
struct PictureCopyPlan {
  PictureRect request_area;  // DIP: what goes into the request.
  int pixel_width = 0;       // The bitmap a correct request returns.
  int pixel_height = 0;
};
inline PictureCopyPlan PlanPictureCopy(const PictureRect& dip_area, float scale) {
  if (scale <= 0 || dip_area.empty()) return {};
  return {dip_area, static_cast<int>(std::ceil(dip_area.width * scale)), static_cast<int>(std::ceil(dip_area.height * scale))};
}
// What cc returns for a request of `request_area` DIP at `scale` (test double of the compositor's own scaling).
inline std::pair<int, int> CcCopyPixelSize(const PictureRect& request_area, float scale) {
  return {static_cast<int>(std::ceil(request_area.width * scale)), static_cast<int>(std::ceil(request_area.height * scale))};
}

// Whether a copy's bitmap is the size the request asked for (a pixel more or less comes of the enclosing rounding).
inline bool CopyHasRequestedSize(int pixel_width, int pixel_height, float scale, const PictureRect& dip_area) {
  if (scale <= 0 || dip_area.empty()) return false;
  return std::abs(pixel_width - dip_area.width * scale) <= 1.0f && std::abs(pixel_height - dip_area.height * scale) <= 1.0f;
}

// The size a bitmap draws at: its own, in DIP. Never the rectangle it is wanted in.
inline PictureRect PictureDrawRect(int x, int y, int pixel_width, int pixel_height, float scale) {
  if (scale <= 0) return {};
  return {x, y, static_cast<int>(std::lround(pixel_width / scale)), static_cast<int>(std::lround(pixel_height / scale))};
}

// The top of the lists below the Favorites, in the sidebar's coordinates: where the pinned list's visible area starts
// once the Favorites (as tall as `favorites_bottom` in the list's own coordinates) are taken off its top.
// `scroll_top`: the pinned list's top in the sidebar; `visible_y`: how far it is scrolled.
inline int ListsTop(int scroll_top, int visible_y, int favorites_bottom) {
  return scroll_top + std::max(0, favorites_bottom - visible_y);
}

// ... and never above what shows of the lists (`viewport_top`: the sidebar's one list scroller, scrolled so that the Favorites are off its top).
inline int ListsTopIn(int lists_top, int viewport_top) { return std::max(lists_top, viewport_top); }

// A part is stored with `y` counted from the top of the lists (`ListsTop`); x is the sidebar's.
inline PictureRect StorePicturePart(const PictureRect& in_sidebar, int lists_top) {
  return {in_sidebar.x, in_sidebar.y - lists_top, in_sidebar.width, in_sidebar.height};
}
// Where a stored part shows in a sidebar whose lists start at `lists_top`.
inline PictureRect PlacePicturePart(const PictureRect& stored, int lists_top) {
  return {stored.x, lists_top + stored.y, stored.width, stored.height};
}
// The part as it shows: not beyond the lists (never over the Favorites above them or the footer below).
inline std::optional<PictureRect> ClipPicturePart(const PictureRect& placed, const PictureRect& lists) {
  return IntersectPictureRects(placed, lists);
}

// A picture was taken at one sidebar width and scale. At another, it would be stretched or misplaced.
inline bool PictureFitsSidebar(int picture_width, float picture_scale, int sidebar_width, float scale) {
  return picture_width == sidebar_width && picture_width > 0 && std::abs(picture_scale - scale) < 0.01f;
}

// A signature of what a sidebar showed: folded over its tabs' titles, counts and scroll offsets. The same
// signature means the picture taken then is still right, so a swipe need not read the lists back again.
inline uint64_t SignatureStart() { return 14695981039346656037ull; }
inline uint64_t FoldSignature(uint64_t signature, uint64_t value) {
  signature ^= value + 0x9e3779b97f4a7c15ull + (signature << 6) + (signature >> 2);
  return signature * 1099511628211ull;
}
inline bool PictureIsFresh(uint64_t picture_signature, uint64_t now_signature, bool fits) {
  return fits && picture_signature == now_signature;
}

// How long a window swap waits for the picture of the window it hides.
inline constexpr int kHidePictureWaitMs = 60;

// How long a picture may take to arrive before it is given up on (a hidden window may never get its frame): its bitmaps
// are freed and a result that comes later is not read.
inline constexpr int kPictureLifeMs = 10000;

// The window swap. The target is shown over the source, and the source is hidden once the target has presented a
// frame (or after `kFirstFrameTimeoutMs`), so the desktop never shows between them.
inline constexpr int kFirstFrameTimeoutMs = 250;
struct WindowSwapFacts {
  bool source_visible = true;
  bool source_minimized = false;
  bool source_fullscreen = false;
  bool target_fullscreen = false;
  bool source_active = true;  // Crescent is the active app and the source, or a window of its own (a dialog, a bubble), is key.
};
// Fullscreen windows live on a Space of their own, and a hidden or minimized source covers nothing: no frame to wait for.
inline bool ShouldAwaitFirstFrame(const WindowSwapFacts& facts) {
  return facts.source_visible && !facts.source_minimized && !facts.source_fullscreen && !facts.target_fullscreen;
}
inline bool ShouldCopyBounds(const WindowSwapFacts& facts) {
  return !facts.source_fullscreen && !facts.target_fullscreen;
}
// Windows keeps "maximized" as a state of a window, apart from its size, so a switch carries the state too. Elsewhere the two
// maximized facts and `source_minimized` stay false, and only the bounds are copied.
struct WindowStateFacts {
  bool source_maximized = false;  // Maximized now, or minimized while maximized.
  bool source_minimized = false;
  bool target_maximized = false;
  bool target_minimized = false;
  bool same_place = false;  // The target already has the source's bounds and restored bounds.
  bool same_bounds = false;  // It has the source's bounds, whatever its restored ones.
};
struct WindowStatePlan {
  bool restore = false;              // First: until the target is neither minimized nor maximized.
  bool set_bounds = false;           // Then give it the source's bounds:
  bool use_restored_bounds = false;  // the restored ones, where an un-maximize or un-minimize goes.
  bool maximize = false;             // Then maximize it.
  bool changes_state() const { return restore || maximize; }  // Done out of sight: no in-between size shows.
};
inline WindowStatePlan PlanWindowState(const WindowStateFacts& facts) {
  WindowStatePlan plan;
  if (facts.source_maximized && facts.target_maximized && !facts.target_minimized && facts.same_place) return plan;
  // Two ordinary windows at one place. Setting the same bounds again would end the target's snap.
  if (!facts.source_maximized && !facts.source_minimized && !facts.target_maximized && !facts.target_minimized && facts.same_bounds) return plan;
  plan.restore = facts.target_maximized || facts.target_minimized;
  plan.set_bounds = true;
  plan.use_restored_bounds = facts.source_maximized || facts.source_minimized;
  plan.maximize = facts.source_maximized;
  return plan;
}
// Windows maximizes a window on the screen its bounds are on. A restored place on another screen than the source is maximized on
// is moved, at its size, to the middle of that one.
inline PictureRect RectToMaximizeFrom(const PictureRect& restored, const PictureRect& work_area) {
  const int x = restored.x + restored.width / 2, y = restored.y + restored.height / 2;
  if (x >= work_area.x && x < work_area.right() && y >= work_area.y && y < work_area.bottom()) return restored;
  const int width = std::min(restored.width, work_area.width), height = std::min(restored.height, work_area.height);
  return {work_area.x + (work_area.width - width) / 2, work_area.y + (work_area.height - height) / 2, width, height};
}
// A hidden window is given the front one's bounds early only when neither is maximized: that would move a maximized window, or
// make a maximized size the restored one.
inline bool MayPrepareBounds(bool front_maximized, bool hidden_maximized) { return !front_maximized && !hidden_maximized; }
// The target takes the source's place in the window stack (directly above it, so windows that were above the source stay
// above), when both are ordinary windows on screen. A fullscreen window is on a Space of its own: that is not ours to order.
inline bool ShouldStackAboveSource(const WindowSwapFacts& facts) {
  return ShouldAwaitFirstFrame(facts);
}
// The target becomes the key window when the source was (the swap then looks like the same window), or when it has no
// place to take; a swap from a window that was not key leaves the key window where it is.
inline bool ShouldActivateTarget(const WindowSwapFacts& facts) {
  return !ShouldStackAboveSource(facts) || facts.source_active;
}
// A swap that left the target inactive (another Crescent window, or a dialog of another one, was key) still has to make
// it the last active browser once the source is hidden, or menu commands and new windows would go to the hidden source: it is
// activated then, unless Crescent is not the active app (activating would pull it in front of the app the person is in; the
// system makes the target key when the person comes back).
inline bool ShouldActivateAfterSwap(bool activate_target, bool source_was_last_active, bool app_active) {
  return activate_target || (source_was_last_active && app_active);
}
// Whether `from` may be hidden when its swap finishes: not when another switch made it the front window again. (A
// window is never swapped with itself: the swap is not started then.)
inline bool MayHideAfterSwap(bool from_is_front) { return !from_is_front; }

// Hiding the windows of other Profiles at startup. Only a CRASH restore needs it (the crash lost the hidden marks, which
// are written out every few seconds): after a normal quit every window comes back as it was, two Profiles' windows that
// were both on screen included; and a window made later (the Profile picker, a link sent to another Profile, a launch
// with --profile-directory) is the person's own and is never hidden. Only windows the session restore made are touched,
// only of a Profile the start itself opened (one the person opens later has its session restored then), and only by its
// FIRST restore of the run: the last exit type stays "crashed" for the whole run, and a window closed and asked for again
// is theirs too.
inline constexpr int kFirstRestoreWindowMs = 2000;  // The windows of one restore arrive together; later ones are another restore.
struct StartupWindowFacts {
  bool restored_by_session = false;  // Made by the session restore (not by the person, or a command line).
  bool last_exit_crashed = false;
  bool hidden_mark = false;          // The session recorded it as hidden: it has its own path.
  bool front_known = false;          // The Profile in front last time is recorded.
  bool is_front_profile = false;     // This window belongs to it.
  bool opened_at_start = false;      // The start opened its Profile, not the person later.
  bool first_restore_of_profile = false;  // Made by the first restore of its Profile in this run (a one-shot per Profile).
};
inline bool ShouldHideAfterCrash(const StartupWindowFacts& facts) {
  return facts.restored_by_session && facts.last_exit_crashed && !facts.hidden_mark && facts.front_known &&
         !facts.is_front_profile && facts.opened_at_start && facts.first_restore_of_profile;
}
// Whether a window that becomes active says which Profile the person is in. Not one the start itself brings up: session restore shows each Profile's window, which
// activates it, BEFORE it says that the window is a restored one, and the Profile in front last time was forgotten for whichever came up last; the ones that had
// been "in front" for a moment then stayed on the screen behind it. `restoring`: the Profile's first restore of the run is under way; `restored`: it has been;
// `ms_since_start_opened_it`: none when the start did not open it. A Profile the start opens with nothing to restore counts again after a while.
inline constexpr int kStartActivationsMs = 10000;
inline bool ActivationIsThePersons(bool restoring, bool restored, std::optional<int64_t> ms_since_start_opened_it) {
  return !restoring && (restored || !ms_since_start_opened_it || *ms_since_start_opened_it >= kStartActivationsMs);
}
// A restored window the session marked hidden stays hidden, unless it belongs to the Profile that was in front (the mark
// may be older than the swap that put it in front: marks are only written out every few seconds).
inline bool MayHideMarkedWindow(bool front_known, bool is_front_profile) { return !(front_known && is_front_profile); }

// The frame's blend is a layer, so it paints above every view of the window that has none. Views that sit in the margin
// yet must stay visible during a swipe are left out of its fills: the infobars and the split view's resize handle.
inline bool FrameBlendKeepsClear(std::string_view class_name) {
  return class_name.starts_with("InfoBar") || class_name.starts_with("MultiContentsResize");
}

// `outer` without the `holes`, as non-overlapping rectangles (what the frame's colour blend paints).
inline std::vector<PictureRect> SubtractPictureRects(const PictureRect& outer, const std::vector<PictureRect>& holes) {
  std::vector<PictureRect> rects;
  if (!outer.empty()) rects.push_back(outer);
  for (const PictureRect& hole : holes) {
    std::vector<PictureRect> next;
    for (const PictureRect& rect : rects) {
      const auto cut = IntersectPictureRects(rect, hole);
      if (!cut) {
        next.push_back(rect);
        continue;
      }
      if (cut->y > rect.y) next.push_back({rect.x, rect.y, rect.width, cut->y - rect.y});
      if (cut->bottom() < rect.bottom()) next.push_back({rect.x, cut->bottom(), rect.width, rect.bottom() - cut->bottom()});
      if (cut->x > rect.x) next.push_back({rect.x, cut->y, cut->x - rect.x, cut->height});
      if (cut->right() < rect.right()) next.push_back({cut->right(), cut->y, rect.right() - cut->right(), cut->height});
    }
    rects = std::move(next);
  }
  return rects;
}

// The toolbar and frame turn toward the next Space's colours as the content slides: a layer whose opacity follows
// the swipe, painted once. The page bar keeps its icons readable, so its tint never goes fully opaque.
inline double BlendOpacity(double offset, int width) {
  if (width <= 0) return 0;
  return std::clamp(std::abs(offset) / width, 0.0, 1.0);
}
inline constexpr int kPageBarTintAlpha = 0xCC;

// Getting the hidden windows of other Profiles ready (profile_handoff.cc, PrepareNext). The first switch to a Profile's window
// that had been waiting hidden gave it the front window's bounds and laid its whole hierarchy out at the click. When the browser
// is idle, one such window at a time (a window this feature hid; nothing is ever made, loaded or restored) gets that done early,
// so the click only has to swap windows.
inline constexpr int kPrepareFirstDelayMs = 15000;  // After the first window: the restore of startup is over by then.
inline constexpr int kPrepareGapMs = 2500;          // Between two windows: the browser is never busy for long at a time.
inline constexpr int kPrepareRetryMs = 4000;        // Not a quiet moment: look again.
inline constexpr int kPrepareMaxWaits = 30;         // About two minutes of busy moments, then it leaves the rest to the click.
inline constexpr int kPrepareIdleMs = 5000;         // No keyboard, mouse or trackpad input for this long.
inline constexpr int kAfterPresentationMs = 50;     // Work that waited for a switch's first frame starts this long after it.
inline constexpr int kSlowSwitchLogMs = 250;        // A switch slower than this writes one summary line to the log.
struct PrepareFacts {
  bool front_visible = true;      // A window of the person's is on screen.
  bool front_minimized = false;
  bool front_fullscreen = false;  // Its own macOS Space.
  bool app_active = true;         // Crescent is the app the person is in, and a window of it is key.
  bool switch_running = false;    // A switch is under way.
  bool restore_running = false;   // A session restore is running in any Profile.
  bool shutting_down = false;     // The browser is quitting.
  int64_t idle_ms = 1'000'000;    // Time since the last input.
};
inline bool MayPrepareNow(const PrepareFacts& facts) {
  return facts.front_visible && !facts.front_minimized && !facts.front_fullscreen && facts.app_active &&
         !facts.switch_running && !facts.restore_running && !facts.shutting_down && facts.idle_ms >= kPrepareIdleMs;
}
// The next Profile (by directory name) to get ready: the first after `front` in the row's order (the row lists a Profile
// once per Space), wrapping, that is not done. Nearer Profiles come first: they are the ones a click reaches first.
inline std::optional<std::string> NextProfileToPrepare(const std::vector<std::string>& row, const std::string& front,
                                                       const std::set<std::string>& done) {
  std::vector<std::string> profiles;
  for (const std::string& name : row) {
    if (!name.empty() && std::ranges::find(profiles, name) == profiles.end()) profiles.push_back(name);
  }
  const auto at = std::ranges::find(profiles, front);
  const size_t start = at == profiles.end() ? profiles.size() - 1 : static_cast<size_t>(at - profiles.begin());  // (unknown front: from the first)
  for (size_t step = 1; step <= profiles.size(); ++step) {
    const std::string& name = profiles[(start + step) % profiles.size()];
    if (name != front && !done.contains(name)) return name;
  }
  return std::nullopt;
}

}  // namespace crescent
