// Copyright 2026 Crescent Authors. MIT License.
// A split view as one item (Arc's rules): the sidebar's row and, with tabs on
// top, the strip's handle. Hovering it highlights all of it, and a press anywhere
// but a button shows it on the page it showed last, never on the page under the
// pointer. A pinned split view closes whole: its pages unload and it stays
// pinned, and none of them can be closed or removed alone. Once every page that
// unloads has, and the window does not show it, it can be archived whole. A split
// view in Today gives each page its close button only while the window shows it;
// otherwise one button archives all of it, as a middle click and the tab menu's
// close always do. A tab's own row, and its own tab with tabs on top, are
// highlighted under the pointer in the same way, and "Close Other Tabs" and its
// neighbour say what they archive. Pure; tested in sidebar_policy_smoke
// (SPLIT_ROW_PASS). The views and what the buttons do are in split_close.cc.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include "crescent/split_layout.h"

namespace crescent {

struct SplitRowFacts {
  bool pinned = false;
  bool shown = false;           // The window shows it: one of its pages is in front.
  bool open = false;            // Pinned: shown, or some page of it here is still to be unloaded (SplitPageKeepsRowOpen).
  bool open_elsewhere = false;  // Pinned and not open here: another window has a page of it loaded, or shows one.
};

// ------------------------------------------------------------------ one unit --

// The page a press, tap or key press (Space; with tabs on top Return too) on
// any page of a split view shows (places in the tab strip). `front` is the page in front when the window shows
// the split view, which stays; -1 when it does not, and the page it showed last
// (`shown_last`) comes up.
inline int SplitPagePressShows(int front, int shown_last) { return front >= 0 ? front : shown_last; }
// Whether a restored window puts its selected tab in before the others, because
// the first one should not be in front even for a moment, as the first tab into
// an empty window is: one that comes back unloaded would load, and a page of a
// split view would count as the one shown last.
inline bool RestoreSelectedTabFirst(bool first_unloaded, bool first_in_split) {
  return first_unloaded || first_in_split;
}
// The last active time a session saves for page `page` of a split view, given
// the pages' own (any one unit) and the page it showed last. The pages are on
// screen together, so their own times don't say which was in front: that page is
// saved just after the newest of them, to come back as the one shown last after
// a restart. The others keep their own.
inline int64_t SplitSavedActiveTime(const std::vector<int64_t>& own, int page, int shown_last) {
  if (page != shown_last) return own[page];
  return *std::max_element(own.begin(), own.end()) + 1;
}
// Whether Space or Return on a tab shows anything: a tab on its own that is not
// selected; a page of a split view the window does not show. (In the sidebar
// Return shows nothing: crescent/sidebar_keys.h.)
inline bool SplitKeyShowsPage(bool selected, bool split, bool shown) { return split ? !shown : !selected; }
// The page of a folder's split view row that a press at `x` is on, given the
// pages' centres across the row: the nearest one. The pages share every point of
// the row but its own button, so no press on it falls between them.
inline int SplitRowPageAt(const std::vector<int>& centres, int x) {
  int nearest = -1;
  for (int i = 0; i < static_cast<int>(centres.size()); ++i) {
    if (nearest < 0 || std::abs(centres[i] - x) < std::abs(centres[nearest] - x)) nearest = i;
  }
  return nearest;
}
// Whether a split view is highlighted whole for the pointer on it. The one the
// window shows is drawn in front already.
inline bool SplitRowHoverShows(bool hovered, bool shown) { return hovered && !shown; }
// Whether a tab on its own is highlighted for the pointer on it, the same way:
// its row in the sidebar (Today, pinned or in a folder) and its tab with tabs on
// top. A Favorite is a tile, not a row.
inline bool TabRowHoverShows(bool hovered, bool shown, bool favorite) {
  return !favorite && SplitRowHoverShows(hovered, shown);
}
// Whether one page's part of a split view is highlighted: only while the pointer
// or the keyboard is on that page's own close button. The page in front has no
// mark.
inline bool SplitPartHighlighted(bool close_drawn, bool pointer_on_close, bool keyboard_on_close) {
  return close_drawn && (pointer_on_close || keyboard_on_close);
}
// The ink laid over the highlighted split view, and over the part its close
// button would take away (alpha, 0 to 255); stronger with Increase Contrast.
inline constexpr int SplitRowHoverAlpha(bool contrast) { return contrast ? 0x40 : 0x1A; }
inline constexpr int SplitPartHighlightAlpha(bool contrast) { return contrast ? 0x52 : 0x29; }

// ------------------------------------------------------------------- closing --

// A split view's row has one button of its own.
enum class SplitRowButton {
  kNone,
  kClose,    // "−": closes (unloads) the whole pinned split view
  kArchive,  // "×": archives every page of it
};
inline SplitRowButton SplitRowButtonFor(const SplitRowFacts& row) {
  if (!row.pinned) return row.shown ? SplitRowButton::kNone : SplitRowButton::kArchive;
  if (row.open) return SplitRowButton::kClose;
  // Archiving it from here would take it from under the window that has it open.
  return row.open_elsewhere ? SplitRowButton::kNone : SplitRowButton::kArchive;
}
// A page's own close button, on its pane of the row and on its page bar. A
// pinned split view has none: its pages are never closed one by one.
inline bool SplitPageShowsClose(bool pinned, bool shown) { return !pinned && shown; }
// Whether the row's button is drawn: while the pointer or the keyboard is on the
// row, and on the open pinned split view the window shows, as the close button
// of the tab in front is. A collapsed sidebar has no room for it.
inline bool SplitRowButtonDrawn(SplitRowButton button, bool shown, bool hovered_or_focused, bool collapsed) {
  if (button == SplitRowButton::kNone || collapsed) return false;
  return hovered_or_focused || (button == SplitRowButton::kClose && shown);
}
// A private window archives nothing: what leaves it is closed.
inline const char16_t* SplitRowButtonName(SplitRowButton button, bool off_the_record) {
  switch (button) {
    case SplitRowButton::kClose:
      return u"Close This Item";
    case SplitRowButton::kArchive:
      return off_the_record ? u"Close These Tabs" : u"Archive These Tabs";
    case SplitRowButton::kNone:
      break;
  }
  return u"";
}
inline const char16_t* SplitPageCloseName(bool off_the_record) {
  return off_the_record ? u"Close This Tab" : u"Archive This Tab";
}
// The row button whose bubble names the Close Tab key: the key acts on what the
// window shows.
inline bool SplitRowButtonNamesCloseKey(SplitRowButton button, bool shown) {
  return button == SplitRowButton::kClose && shown;
}

// ------------------------------------------------- a single pin's row button --

// A pin on its own (not a page of a split view, not a Favorite tile) has a button at the right end of its row,
// as Arc's pinned tabs do: "−" while its page is loaded, "×" once it is not.
enum class PinRowButton {
  kNone,
  kUnload,  // "−": closes the page and keeps the pin ("Close and Keep Pinned", what the Close Tab key does to a pin)
  kRemove,  // "×": takes the unloaded pin out of the sidebar, to the Archive (as removing a pinned split view does)
};
struct PinRowFacts {
  bool pinned = false;
  bool split = false;          // A page of a split view: the split view's row has the button (SplitRowButtonFor).
  bool favorite = false;       // A tile in the Favorites grid.
  bool unloaded = false;       // Its page is not loaded here (IsPinUnloaded).
  bool open_elsewhere = false; // Unloaded here while another window of the Profile has its page loaded.
  bool no_saved_url = false;   // No address to come back to (a data: page): closing it would close the pin.
};
inline PinRowButton PinRowButtonFor(const PinRowFacts& pin) {
  if (!pin.pinned || pin.split || pin.favorite) return PinRowButton::kNone;
  // "−" only where the pin is kept: a pin with no saved address is closed outright (PageCloseFor).
  if (!pin.unloaded) return pin.no_saved_url ? PinRowButton::kNone : PinRowButton::kUnload;
  // Removing it from here would take it from under the window that has its page open.
  return pin.open_elsewhere ? PinRowButton::kNone : PinRowButton::kRemove;
}
inline const char16_t* PinRowButtonName(PinRowButton button) {
  switch (button) {
    case PinRowButton::kUnload:
      return u"Close and Keep Pinned";
    case PinRowButton::kRemove:
      return u"Remove Pin";
    case PinRowButton::kNone:
      break;
  }
  return u"";
}
// Whether the button is drawn: while the pointer or the keyboard is on the row, and on the pinned page in front,
// as the close button of the tab in front is. A collapsed sidebar has no room for it.
inline bool PinRowButtonDrawn(PinRowButton button, bool activated, bool hovered_or_focused, bool collapsed) {
  if (button == PinRowButton::kNone || collapsed) return false;
  return hovered_or_focused || (button == PinRowButton::kUnload && activated);
}
// A press by pointer acts on the first click of a run only: the later clicks of a double click would otherwise
// archive the pin the first one unloaded ("−" turns into "×" under the pointer), or the next row that moved up under
// it. A key, or assistive technology, is no click and always acts.
inline bool PinRowPressActs(bool by_pointer, int click_count) { return !by_pointer || click_count <= 1; }
// The Close Tab key (what "−" does) acts on the pinned page in front; no other row's bubble names it.
inline bool PinRowButtonNamesCloseKey(PinRowButton button, bool activated) {
  return button == PinRowButton::kUnload && activated;
}

// An unloaded pin's row shows no audio or alert indicator: its page is gone, and the alert the old page raised (the speaker of a
// video that was playing) is not the row's any more. (Unloading replaces the page; the alert state kept for the old one is dropped.)
inline bool PinRowShowsAlert(bool pinned, bool unloaded) { return !(pinned && unloaded); }
// Whether a row draws its favicon. Every row of the expanded sidebar does, the active one and one with its button or its
// speaker included. Only a row that is one centred icon (the collapsed sidebar, a Favorites tile) has room for one thing,
// and a pin's alert indicator then takes the place of the favicon.
inline bool RowShowsFavicon(bool one_icon_row, bool pinned, bool alert_shown) { return !(one_icon_row && pinned && alert_shown); }

// Whether a middle click on a page of a split view archives all of it: one in
// Today, shown or not. A pinned one's pages go through its own close.
inline bool SplitMiddleClickArchives(bool pinned) { return !pinned; }
// Whether a page's own close button archives its whole split view: a Today one
// the window does not show, which has no page buttons to look at.
inline bool SplitCloseButtonArchives(bool pinned, bool shown) { return !pinned && !shown; }

// What the tab menu's close item says for the tabs it acts on.
enum class TabCloseWording {
  kClose,        // "Close", as Chromium has it
  kArchiveItem,  // a Today split view, whole
  kCloseItem,    // the same where there is no Archive (a private window)
  kArchiveTab,   // a Today tab on its own
};
struct TabCloseFacts {
  bool one_split = false;   // The tabs are all the pages of one split view, and no others.
  bool one_tab = false;     // One tab, in no split view.
  bool pinned = false;      // A pin closes to its saved page: "Close" is right.
  // The tab is in a tab group. The wording ignores it: the Archive lists a page closed out of a group like any
  // other (crescent/archive_policy.h ListedArchivePages), and the close archives it.
  bool grouped = false;
  bool has_archive = false;  // The window has an Archive (a private window does not).
  bool archivable = false;  // A page among them that the Archive can list (a web page or a file).
};
inline TabCloseWording TabMenuCloseWording(const TabCloseFacts& facts) {
  if (facts.pinned) return TabCloseWording::kClose;
  if (facts.one_split)
    return facts.has_archive && facts.archivable ? TabCloseWording::kArchiveItem : TabCloseWording::kCloseItem;
  if (facts.one_tab && facts.has_archive && facts.archivable) return TabCloseWording::kArchiveTab;
  return TabCloseWording::kClose;
}
// The words, null for Chromium's own "Close".
inline const char16_t* TabCloseWords(TabCloseWording wording) {
  switch (wording) {
    case TabCloseWording::kArchiveItem:
      return u"Archive Item";
    case TabCloseWording::kCloseItem:
      return u"Close Item";
    case TabCloseWording::kArchiveTab:
      return u"Archive Tab";
    case TabCloseWording::kClose:
      break;
  }
  return nullptr;
}

// "Close Other Tabs" and "Close Tabs Below" (with tabs on top "… to the Right",
// to the left from right to left).
enum class CloseOthers { kOthers, kBelow, kRight, kLeft };
inline CloseOthers CloseOthersKind(bool others, bool vertical, bool right_to_left) {
  if (others) return CloseOthers::kOthers;
  if (vertical) return CloseOthers::kBelow;
  return right_to_left ? CloseOthers::kLeft : CloseOthers::kRight;
}
// One tab such a command would take.
struct TakenTab {
  bool listable = false;  // A web page or a file: the Archive can list it.
  int group = 0;          // Which tab group it is in; 0 for none.
  int group_size = 0;     // How many tabs that group has.
};
// Whether the command archives anything, and says "Archive" as the tab menu's
// close item does: in a window with an Archive, it takes a tab the Archive will
// list. A tab that leaves its tab group is not listed; a group that goes whole
// is, when all of its pages can be.
inline bool CloseOthersArchives(bool has_archive, const std::vector<TakenTab>& taken) {
  if (!has_archive) return false;
  return std::ranges::any_of(taken, [&](const TakenTab& tab) {
    if (tab.group == 0) return tab.listable;
    int of_group = 0;
    bool all_listable = true;
    for (const TakenTab& other : taken) {
      if (other.group != tab.group) continue;
      ++of_group;
      all_listable &= other.listable;
    }
    return of_group == tab.group_size && all_listable;
  });
}
// The words of one that archives.
inline const char16_t* ArchiveOthersWords(CloseOthers which) {
  switch (which) {
    case CloseOthers::kOthers:
      return u"Archive Other Tabs";
    case CloseOthers::kBelow:
      return u"Archive Tabs Below";
    case CloseOthers::kRight:
      return u"Archive Tabs to the Right";
    case CloseOthers::kLeft:
      break;
  }
  return u"Archive Tabs to the Left";
}

// Whether tabs closing together are recorded as one split view, to come back as
// one: all of its two to four pages go.
inline bool SplitRecordedAsOne(size_t closing, size_t pages) {
  return pages >= 2 && pages <= static_cast<size_t>(kMaxSplitPanes) && closing == pages;
}

// -------------------------------------------------------------------- places --

// Where a tab put in at `index` goes so that it cuts no split view: past the one
// it would land inside. `splits` names each place's split view, empty for none.
inline int PlaceOutsideSplits(const std::vector<std::string>& splits, int index) {
  const int count = static_cast<int>(splits.size());
  while (index > 0 && index < count && !splits[index].empty() && splits[index - 1] == splits[index]) ++index;
  return index;
}

// One pinned tab, for where a pin joining the Favorites goes.
struct FavoritePlace {
  bool favorite = false;
  std::string split;  // Which split view it is a page of, empty for none.
};
// Where the pinned tab at `moving` goes when it joins the Favorites: right after
// the last other Favorite, at the start when there is none, and never inside a
// split view. Returns its place afterwards, among `pins` as they are now.
inline int FavoriteJoinIndex(const std::vector<FavoritePlace>& pins, int moving) {
  std::vector<std::string> splits;  // of the others, in order
  int after = 0;
  for (int i = 0; i < static_cast<int>(pins.size()); ++i) {
    if (i == moving) continue;
    splits.push_back(pins[i].split);
    if (pins[i].favorite) after = static_cast<int>(splits.size());
  }
  return PlaceOutsideSplits(splits, after);
}

// The same for a pin dropped into the Favorites grid at `slot`: it becomes the `slot`th Favorite (0 first), after the `slot` other Favorites that
// come first, and before the rest; a `slot` past the last Favorite (or none, below 0) is the end of the grid, as FavoriteJoinIndex has it.
inline int FavoriteSlotIndex(const std::vector<FavoritePlace>& pins, int moving, int slot) {
  if (slot < 0) return FavoriteJoinIndex(pins, moving);
  std::vector<std::string> splits;  // of the others, in order
  int after = 0;
  int favorites = 0;
  for (int i = 0; i < static_cast<int>(pins.size()); ++i) {
    if (i == moving) continue;
    splits.push_back(pins[i].split);
    if (pins[i].favorite && ++favorites <= slot) after = static_cast<int>(splits.size());
  }
  return PlaceOutsideSplits(splits, after);
}

// A split view's close buttons act on one press. The first press of a double
// click may put another close button under the pointer ("−" becomes "×", the
// next page or row moves up), so the presses after it do nothing on a split
// view's button, and none that began on one reaches another close button.
class CloseClicks {
 public:
  // A close button of the sidebar, or a row by the middle button, is pressed for
  // the `click`th time in a row (1: not part of a double click). `split`: a split
  // view's own button, one of its pages', or its row.
  bool Acts(int click, bool split) {
    if (click <= 1) {
      began_on_split_ = split;
      return true;
    }
    return !split && !began_on_split_;
  }

 private:
  bool began_on_split_ = false;
};

// The row's "×" also waits when it came to a resting pointer: "−" turned into
// it under the pointer, or a row moved up under it. A press by pointer acts once
// the pointer has left it, and never while the pointer still rests where the
// last split view close was asked.
class ArchiveWait {
 public:
  // The row's button now does `now`; it did `before`. `under`: the pointer is on
  // it.
  void Became(SplitRowButton before, SplitRowButton now, bool under) {
    if (before != now) waiting_ = under && before == SplitRowButton::kClose && now == SplitRowButton::kArchive;
  }
  // The pointer is on the button. `moved`: the pointer moved onto it, rather
  // than the button coming to it. `at_close`: still within a button's width of
  // where the last close was asked, so it has not left.
  void Entered(bool moved, bool at_close) { waiting_ = !moved || at_close; }
  void Left() { waiting_ = false; }
  // Whether a press by pointer acts on `button`. `unmoved`: the pointer has not
  // moved since the last split view close was asked.
  bool Acts(SplitRowButton button, bool unmoved) const {
    return button != SplitRowButton::kArchive || (!waiting_ && !unmoved);
  }

 private:
  bool waiting_ = false;
};

// What closing a pinned split view does to each page: it unloads and stays
// pinned, unless the person keeps it loaded, or it has no saved address to come
// back to. Such a page stays loaded.
inline bool SplitPageUnloads(bool has_saved_url, bool kept_loaded) { return has_saved_url && !kept_loaded; }
// A pinned split view's close runs in posted tasks, so whoever reports it says what it will do (control_browser.cc). Its pages that unload are asked first
// when they have something to run before they are left, one at a time, and no page unloads until each has agreed; a page that stays loaded is never asked.
struct SplitPageFacts {
  bool has_saved_url = false;
  bool kept_loaded = false;
  bool has_unload_handlers = false;  // "beforeunload" or "unload"
};
enum class SplitCloseReport {
  kAsking,      // a page of the split view is asked before anything is unloaded
  kUnloaded,    // the page in question unloads
  kStaysLoaded  // it stays loaded, and no page is asked
};
inline SplitCloseReport SplitCloseReportFor(const std::vector<SplitPageFacts>& pages, size_t page) {
  if (std::ranges::any_of(pages, [](const SplitPageFacts& facts) {
        return SplitPageUnloads(facts.has_saved_url, facts.kept_loaded) && facts.has_unload_handlers;
      }))
    return SplitCloseReport::kAsking;
  if (page >= pages.size() || !SplitPageUnloads(pages[page].has_saved_url, pages[page].kept_loaded)) return SplitCloseReport::kStaysLoaded;
  return SplitCloseReport::kUnloaded;
}
// After a restart, or when a closed window is reopened, a pin waits to be
// opened, also one that was open: a single pin not kept loaded, and a page of a
// pinned split view that would unload when the split view is closed. The
// selected tab loads, and so do the other pages of its split view, once it is a
// split view again (the callers load them then).
inline bool PinComesBackUnloaded(bool pinned, bool split, bool selected, bool has_saved_url, bool kept_loaded) {
  if (!pinned || selected) return false;
  return split ? SplitPageUnloads(has_saved_url, kept_loaded) : !kept_loaded;
}
// Whether a page keeps its pinned split view's row at "−": it unloads when the
// row is closed (SplitPageUnloads) and has not yet. A page that stays loaded
// never keeps the row from offering "×"; `unloaded` is closed to its saved page.
inline bool SplitPageKeepsRowOpen(bool has_saved_url, bool kept_loaded, bool unloaded) {
  return SplitPageUnloads(has_saved_url, kept_loaded) && !unloaded;
}

// How a Today split view goes to the Archive when it is in a tab group. The
// Archive leaves out part of a saved tab group, so a split view entry would stay
// hidden while the group is saved.
enum class SplitArchiveRoute {
  kEntry,           // In no group: one split view entry.
  kLeaveGroup,      // Part of a group: its pages leave the group, then one split view entry.
  kCloseWholeGroup  // The whole group: it closes as a group, which stays saved, and is the entry.
};
inline SplitArchiveRoute SplitArchiveRouteFor(size_t group_tabs, size_t split_pages) {
  if (group_tabs == 0) return SplitArchiveRoute::kEntry;
  return group_tabs == split_pages ? SplitArchiveRoute::kCloseWholeGroup : SplitArchiveRoute::kLeaveGroup;
}

// One tab a close command was given.
struct ClosingTab {
  int split = 0;       // Which split view it is a page of; 0 for none.
  bool pinned = false;
  int split_size = 0;  // How many pages that split view has.
};
// What a close command does with its tabs.
struct ClosingPlan {
  std::vector<int> unload;    // Pinned split views, each closed whole: none of their pages is removed.
  int archive = 0;            // A Today split view the command names whole and alone: archived as one.
  std::vector<size_t> close;  // The tabs (by position) that close as before.
};
inline ClosingPlan PlanClosingTabs(const std::vector<ClosingTab>& tabs) {
  ClosingPlan plan;
  for (size_t i = 0; i < tabs.size(); ++i) {
    if (tabs[i].split != 0 && tabs[i].pinned) {
      if (!std::ranges::contains(plan.unload, tabs[i].split)) plan.unload.push_back(tabs[i].split);
    } else {
      plan.close.push_back(i);
    }
  }
  if (plan.close.empty()) return plan;
  const ClosingTab& first = tabs[plan.close.front()];
  if (first.split != 0 && static_cast<int>(plan.close.size()) == first.split_size &&
      std::ranges::all_of(plan.close, [&](size_t i) { return tabs[i].split == first.split; })) {
    plan.archive = first.split;
    plan.close.clear();
  }
  return plan;
}

}  // namespace crescent
