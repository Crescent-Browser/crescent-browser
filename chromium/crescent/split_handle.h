// Copyright 2026 Crescent Authors. MIT License.
// Tabs on top: a split view is one handle in the strip that names all its
// pages. Each page's tab is a part of it (its picture and name, still its own
// tab to assistive technology and the keyboard), the parts draw as one shape,
// and it behaves and closes as the sidebar's row does (crescent/split_row.h).
// A narrow handle gives up names before pictures, and never leaves a page out.
// Pure; tested in sidebar_policy_smoke (SPLIT_HANDLE_PASS). Applied by the tab
// strip's views (patch 0006). Also the keyboard moves of both strips.
#pragma once

#include <algorithm>
#include <vector>

#include "crescent/split_row.h"

namespace crescent {

// ----------------------------------------------------------------- widths --
// In DIP, as wide as a part's own tab view, which overlaps its neighbours by
// the strip's tab overlap.
inline constexpr int kSplitPartWidth = 176;        // with room for a name
inline constexpr int kSplitPartMinWidth = 40;      // the picture alone
inline constexpr int kSplitPartCloseWidth = 76;    // the picture and the page's close button
inline constexpr int kSplitPinnedPartWidth = 128;  // a pinned split view's, with room for a name
inline constexpr int kSplitPinnedNamedWidth = 88;  // narrower, a pinned part shows its picture only
inline constexpr int kSplitHandleButtonRoom = 18;  // for the handle's "−" or "×", added to the last part

// The narrowest a part gets. The split view the window shows keeps room in each
// part for a close button beside the picture, as the tab in front keeps its own.
inline int SplitPartMinimumWidth(bool shown) { return shown ? kSplitPartCloseWidth : kSplitPartMinWidth; }

// Whether the handle keeps room at its end for its own button
// (SplitRowButtonFor, which gives a Today split view the window shows none), so
// that drawing the button moves no part under the pointer. A pinned split view
// always does; a Today one only while every part stays wide enough beside it.
// `width` is the handle's, negative when it takes what it likes.
inline bool SplitHandleHasButtonRoom(SplitRowButton button, bool pinned, int width, int parts, int overlap) {
  if (button == SplitRowButton::kNone || parts <= 0) return false;
  if (pinned || width < 0) return true;
  return (width - kSplitHandleButtonRoom + (parts - 1) * overlap) / parts >= kSplitPartCloseWidth;
}

// The widths of the `parts` of a handle `width` wide, each overlapping the one
// before it by `overlap`: even shares that fill it, the last taking what
// rounding leaves, and `room` more for the handle's button.
inline std::vector<int> SplitPartWidths(int width, int parts, int overlap, int room) {
  if (parts <= 0) return {};
  const int shared = std::max(0, width + (parts - 1) * overlap - room);
  std::vector<int> widths(parts, shared / parts);
  widths.back() = shared - (parts - 1) * (shared / parts) + room;
  return widths;
}

// The room the pinned tabs are laid out for in a strip with `available` DIP
// for tabs: what the Today tabs leave when as wide as they like
// (`today_liked`), else up to half the strip, as the strip itself divides it,
// but no names that would make the Today tabs scroll (`today_least`, as narrow
// as they get). The pinned split views' parts are sized for it.
inline int SplitPinnedBudget(int available, int today_liked, int today_least, int overlap) {
  const auto left = [&](int today) { return available - std::max(0, today - overlap); };
  return std::max({0, left(today_liked), std::min(available / 2, left(today_least))});
}
// The width of every part of the pinned split views: the full one while all the
// pinned tabs fit the budget, then an even share of what is left, and the
// picture's width alone once a share has no room for a name. `other` is what
// everything else takes: the other pinned tabs and each handle's button room,
// less the overlaps. A budget of nothing (the Today tabs need the whole strip)
// leaves the picture; a negative one (none told yet, no window) the full width.
inline int SplitPinnedPartWidthFor(int budget, int other, int parts, int picture_only) {
  if (budget < 0 || parts <= 0) return kSplitPinnedPartWidth;
  const int share = (budget - other) / parts;
  if (share >= kSplitPinnedPartWidth) return kSplitPinnedPartWidth;
  return share >= kSplitPinnedNamedWidth ? share : picture_only;
}

// ---------------------------------------------------------- inside a part --

struct SplitPartFacts {
  int width = 0;           // Inside the part's padding, less the handle's button room.
  bool favicon = false;    // It has a picture (the site's icon or the person's emoji).
  bool alert = false;      // Sound, camera, microphone and the like.
  bool may_close = false;  // SplitPageShowsClose.
  bool in_front = false;   // The page the keyboard is on.
};
struct SplitPartSizes {
  int icon = 16;
  int alert = 16;
  int close = 14;
  int before_title = 8;
  int after_title = 4;  // Also between two pictures or buttons.
  int min_title = 24;
};
struct SplitPartShows {
  bool icon = false;
  bool alert = false;
  bool title = false;
  bool close = false;
  bool centered = false;  // One picture in the middle of the part.
};
// The picture and the sound or camera mark come first, then the close button
// of the page in front, then the name; another page's close button only where
// its name fits beside it. A part too narrow for anything keeps one picture in
// its middle, the mark before the icon.
inline SplitPartShows SplitPartShowsIn(const SplitPartFacts& part, const SplitPartSizes& size) {
  SplitPartShows shows;
  const int mark = part.alert ? size.alert + size.after_title : 0;
  const int picture = part.favicon ? size.icon : 0;
  const int with_close = picture + mark + size.after_title + size.close;
  const int named_with_close = with_close + size.before_title + size.min_title;
  shows.close = part.may_close && part.width >= with_close && (part.in_front || part.width >= named_with_close);
  int room = part.width - (shows.close ? size.after_title + size.close : 0);
  shows.alert = part.alert && room >= size.alert;
  if (shows.alert) room -= size.alert;
  const int icon_room = size.icon + (shows.alert ? size.after_title : 0);
  shows.icon = part.favicon && room >= icon_room;
  if (shows.icon) room -= icon_room;
  const int before = shows.icon ? size.before_title : (shows.alert ? size.after_title : 0);
  shows.title = (shows.icon || !part.favicon) && room >= before + size.min_title;
  if (!shows.icon && !shows.alert && !shows.title && !shows.close) {
    shows.alert = part.alert;
    shows.icon = !part.alert && part.favicon;
    shows.centered = shows.alert || shows.icon;
  } else if (!shows.title && !shows.close && !(shows.icon && shows.alert)) {
    shows.centered = true;
  }
  return shows;
}

// Which sides of a part meet another part, so that the parts draw as one
// shape. `leftmost` and `rightmost` are as seen, in either writing direction.
struct SplitPartJoins {
  bool left = false;
  bool right = false;
};
inline SplitPartJoins SplitPartJoinsFor(bool split, bool leftmost, bool rightmost) {
  if (!split) return {};
  return {.left = !leftmost, .right = !rightmost};
}

// ------------------------------------------------------------------ moves --

// A keyboard move of a page to the start or the end moves its whole split view
// there, as a drag does: where its first page lands in a section (the pinned
// tabs, Today, or a focused group) that runs from `begin` to before `end`.
inline int SplitEndIndex(bool to_start, int begin, int end, int pages) { return to_start ? begin : end - pages; }

// How a single tab's one-place keyboard move begins, from the tab next to it in
// the tab strip.
enum class TabStep {
  kAtEdge,      // No neighbour in its section: it can only leave its tab group.
  kPastHidden,  // The neighbour is another Space's, which has no row here: joining its group would take the tab to that
                // Space. The tab strip's own move, which looks past such tabs, takes the step.
  kBeside,      // A row beside it: into or out of a group, over the row (the whole of a split view), or past a group.
};
inline TabStep TabStepFor(bool has_neighbour, bool same_section, bool neighbour_in_space) {
  if (!has_neighbour || !same_section) return TabStep::kAtEdge;
  return neighbour_in_space ? TabStep::kBeside : TabStep::kPastHidden;
}

// How many places a tab group's keyboard move takes it: past all of what is
// next to it, which is a tab group, a split view (moving into it would cut it
// apart) or one tab. `group_tabs` and `split_pages` are of that neighbour, 0
// when it is in none.
inline int GroupStepLength(int group_tabs, int split_pages) {
  if (group_tabs > 0) return group_tabs;
  return std::max(1, split_pages);
}

}  // namespace crescent
