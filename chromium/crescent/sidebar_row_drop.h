// Copyright 2026 Crescent Authors. MIT License.
// Where a row dragged in the sidebar lands, and when it joins another row.
//
// Joining (the pointer is over a page's row, either section): the row's middle
// half joins the dragged page to it, as one more page of a split view (a split
// of four takes nothing more, and says so); its top and bottom quarters still
// reorder. Only a single page joins: a split view never merges into another
// row (RowJoinAnswer).
//
// Placing a pin or folder dragged out of the folders in the pinned outline
// (study D1, part 2). The pinned section is read as rows, top to bottom: pins
// (a loose pin, or a pin in a folder) and folder header rows.
// - Over a pin row that can't be joined: its top half places the drop before
//   that pin, the bottom half after it, in the list the pin sits in.
// - Over a folder's header row: the middle half drops into the folder (at
//   the end of its list); the top quarter places the drop before the folder;
//   the bottom quarter places it first inside an open folder, or after a
//   closed one.
// - Between rows, the nearer row decides; below the last row, the drop goes
//   at the end of the Space's top level.
// Then the moved item takes its place in that list's order, and the list's
// folders get placements that reproduce it (sidebar_outline.h).
// Pure; unit-tested in sidebar_policy_smoke.
#pragma once
#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "crescent/sidebar_outline.h"
#include "crescent/split_layout.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"

namespace crescent {

// One page of a row, as joining rows sees it.
struct JoinPage {
  std::string identity;   // The pin's or tab's identity.
  bool favorite = false;
  bool grouped = false;   // In a tab group.
  bool in_space = true;   // In the window's Space.
  bool closing = false;   // A pin closed on purpose, its page still asking whether to leave.
  bool split = false;     // A page of a split view.
};

// A row's answer to a dragged row over its middle: no join (the row only
// places the drop), the drop joins it, or it is a split view that is full.
enum class RowJoin { kNo, kYes, kFull };

// A page that can be in a joined row: not a Favorite, a tab group's tab, a
// closing pin or another Space's page.
inline bool IsJoinablePage(const JoinPage& page) {
  return !page.identity.empty() && !page.favorite && !page.grouped && page.in_space && !page.closing;
}

// Whether a drag of `dragged` can join rows at all: a single page's row. A
// split view never merges into another row, and several rows don't join one.
inline bool CanDragJoinRows(const std::vector<JoinPage>& dragged) {
  return dragged.size() == 1 && !dragged.front().split && IsJoinablePage(dragged.front());
}

// Whether the dragged row can join the row holding `target`: never its own row
// or another copy of itself; a split view of four takes nothing more.
inline RowJoin RowJoinAnswer(const std::vector<JoinPage>& dragged, const std::vector<JoinPage>& target) {
  if (!CanDragJoinRows(dragged) || target.empty()) return RowJoin::kNo;
  for (const JoinPage& page : target)
    if (!IsJoinablePage(page) || page.identity == dragged.front().identity) return RowJoin::kNo;
  return target.size() < static_cast<size_t>(kMaxSplitPanes) ? RowJoin::kYes : RowJoin::kFull;
}

// The band at the top and bottom of a row that places a drop before or after
// it, as for tab drops (sidebar_drop_resolver.h).
inline int SidebarRowBand(const gfx::Rect& rect) {
  return std::max(0, rect.height() / 4);
}

enum class RowBand { kTop, kMiddle, kBottom };
inline RowBand RowBandAt(const gfx::Rect& row, int y) {
  const int band = SidebarRowBand(row);
  if (y < row.y() + band) return RowBand::kTop;
  return y >= row.bottom() - band ? RowBand::kBottom : RowBand::kMiddle;
}

// Joining a row of `pages` pages puts the dragged page at one of pages + 1 places: 0 before the first page, k between page k - 1 and page k,
// `pages` after the last. The row's preview is pages + 1 equal segments, and the place is the segment under the pointer at `x`, counted from the
// right in a right-to-left window (`row` is the whole row, not the part that shows; the real panes under the preview are not read). With
// `previous` (the place shown for this row on the last move), a pointer within min(6 px, segment / 6) of that segment keeps it, so that the
// preview does not flicker on a boundary.
inline constexpr int kJoinSlotHysteresis = 6;
inline int JoinSlotAt(const gfx::Rect& row, int pages, int x, bool rtl, std::optional<int> previous = std::nullopt) {
  const int last = std::max(pages, 0);
  if (row.width() <= 0) return last;
  const long long count = last + 1;
  const long long width = row.width();
  // Pixels from the row's start edge (its mirror image in a right-to-left window).
  const long long d = rtl ? row.right() - 1 - x : x - row.x();
  if (previous && *previous >= 0 && *previous <= last && d >= 0 && d < width) {
    const long long margin = std::min<long long>(kJoinSlotHysteresis, width / count / 6);
    if (d * count >= *previous * width - margin * count && d * count < (*previous + 1) * width + margin * count)
      return *previous;
  }
  if (d <= 0) return 0;
  return static_cast<int>(std::min<long long>(d * count / width, last));
}

// The start (a distance from the row's start edge) of segment `index` of the `count` equal segments a row of `width` is drawn as: the first pixel
// JoinSlotAt gives that place, so that the preview's boundaries are the places' (a pixel is in segment `index` from this edge to the next).
inline int JoinSegmentEdge(int width, int count, int index) {
  return count > 0 ? static_cast<int>((static_cast<long long>(std::max(width, 0)) * index + count - 1) / count) : 0;
}

// The index MoveWebContentsAt takes to put the dragged page, now at `from`, just before the page at `anchor`, or, with no anchor, just after the
// row's last page at `last`.
inline int JoinMoveIndex(int from, std::optional<int> anchor, int last) {
  if (anchor) return from < *anchor ? *anchor - 1 : *anchor;
  return from < last ? last : last + 1;
}

// Where a row that moves along as it is dragged goes: its slot among the other
// rows (`rows`, top to bottom) with the pointer at `y`: i for before rows[i],
// rows.size() for the end; between two rows, between them. A row that `joins`
// (a single page's) goes before a row in its top quarter and after it in the
// bottom quarter, and over the middle half stays where it is (nullopt), so
// that the row under the pointer can be joined. Any other (a split view) goes
// before a row in its top half and after it in the bottom half.
inline std::optional<size_t> RowSlotAt(const std::vector<gfx::Rect>& rows, int y, bool joins) {
  for (size_t i = 0; i < rows.size(); ++i) {
    if (y < rows[i].y()) return i;
    if (y >= rows[i].bottom()) continue;
    if (!joins) return y < rows[i].CenterPoint().y() ? i : i + 1;
    const RowBand band = RowBandAt(rows[i], y);
    if (band == RowBand::kMiddle) return std::nullopt;
    return band == RowBand::kTop ? i : i + 1;
  }
  return rows.size();
}

// A split view's pinned row moves whole (TabStripModel::MoveSplitTo, which
// CHECKs that no other split view is broken): the index its first page takes,
// counted without the `size` pages that move, so that the row sits just before
// the neighbouring row, whose pages are those from `neighbour_first` to
// `neighbour_last`, or just after it. `from` is its first page's index now.
inline int SplitRowTargetIndex(int from, int size, int neighbour_first, int neighbour_last, bool before) {
  const int to = before ? neighbour_first : neighbour_last + 1;
  return from < to ? to - size : to;
}

// A folder among the pinned rows, with what it shows. `holds`: its saved
// place is before the pin under it (sidebar_outline.h), so a row placed before
// that pin goes above the folder. `header`: its header row's height.
struct SidebarFolderBlock {
  gfx::Rect rect;
  bool holds = false;
  int header = 0;
  std::string id;
};

// Over a folder, a pinned row that moves as it is dragged keeps its place, so
// the folder does not move out from under a pointer on its way into it. Only
// the top band of its header still reorders: the row goes above the folder.
// The row right under a folder that holds its place (of `rows`, top to bottom)
// keeps it still too where it would place the row before that one (RowSlotAt:
// the top quarter for a row that `joins`, else the top half): a moving row has
// no place between the two, only above both. Under any other folder that is a
// place like any other.
inline bool KeepsStillOverFolder(const std::vector<SidebarFolderBlock>& folders, const std::vector<gfx::Rect>& rows,
                                 int y, bool joins) {
  return std::ranges::any_of(folders, [&](const SidebarFolderBlock& folder) {
    int end = folder.rect.bottom();
    for (const gfx::Rect& row : rows) {
      if (!folder.holds) break;
      if (row.y() < folder.rect.bottom()) continue;
      // The row under it, with no more than the rows' spacing between.
      if (row.y() - folder.rect.bottom() < SidebarRowBand(row))
        end = joins ? row.y() + SidebarRowBand(row) : row.CenterPoint().y();
      break;
    }
    return y >= folder.rect.y() + std::max(0, folder.header / 4) && y < end;
  });
}

// What a drag of pinned rows does with the folders that sat just before the
// dragged pins (`folders`, those of them shown), with the pointer at `y`. While
// they are in their places (`left` false), the pointer in the top band of one's
// header, or above it, asks for the row above the folder: the folders leave the
// dragged pins. Once left, with the pins back in their first order, the pointer
// in the bottom band of each of them, or below, asks for the row under them
// again. A moving row has no place between two such folders.
enum class PinRowFolderStep { kKeep, kLeave, kReturn };
inline PinRowFolderStep PinRowFolderStepAt(const std::vector<SidebarFolderBlock>& folders, int y, bool left,
                                           bool first_order) {
  if (folders.empty() || (left && !first_order)) return PinRowFolderStep::kKeep;
  const auto band = [](const SidebarFolderBlock& folder) { return std::max(0, folder.header / 4); };
  if (!left) {
    const bool above = std::ranges::any_of(
        folders, [&](const SidebarFolderBlock& folder) { return y < folder.rect.y() + band(folder); });
    return above ? PinRowFolderStep::kLeave : PinRowFolderStep::kKeep;
  }
  const bool below = std::ranges::all_of(
      folders, [&](const SidebarFolderBlock& folder) { return y >= folder.rect.bottom() - band(folder); });
  return below ? PinRowFolderStep::kReturn : PinRowFolderStep::kKeep;
}

struct SidebarRow {
  gfx::Rect rect;          // Screen coordinates.
  bool folder = false;     // A folder's header row; otherwise a pin.
  bool expanded = false;   // A folder showing its contents.
  std::string id;          // The folder's id, or the pin's identity.
  std::string list;        // The list it sits in: "" for the top level, else its folder.
  int depth = 0;           // 0 in the top level.
  RowJoin join = RowJoin::kNo;  // A pin row's answer to the dragged row.
};

// kJoin: onto a page's row, which the dragged page joins in a split view.
// kFull: onto a split view of four, which takes nothing: the drop does nothing.
enum class RowDropKind { kNone, kBefore, kAfter, kInto, kFirstIn, kEnd, kJoin, kFull };

struct RowDrop {
  RowDropKind kind = RowDropKind::kNone;
  size_t row = 0;  // Into the rows, for every kind but kNone and kEnd.
  friend bool operator==(const RowDrop&, const RowDrop&) = default;
};

// `rows` top to bottom; `area` the pinned section's visible bounds.
inline RowDrop ResolveRowDrop(const std::vector<SidebarRow>& rows, const gfx::Point& point,
                              const gfx::Rect& area) {
  if (!area.Contains(point)) return {};
  if (rows.empty()) return {RowDropKind::kEnd, 0};
  const int y = point.y();
  std::optional<size_t> hit;
  for (size_t i = 0; i < rows.size(); ++i) {
    if (y >= rows[i].rect.y() && y < rows[i].rect.bottom()) {
      hit = i;
      break;
    }
  }
  if (!hit) {
    if (y >= rows.back().rect.bottom()) return {RowDropKind::kEnd, 0};
    // In a gap: the nearer of the rows around it.
    size_t below = 0;
    while (below < rows.size() && rows[below].rect.y() <= y) ++below;
    if (below == 0) return {RowDropKind::kBefore, 0};
    const size_t above = below - 1;
    if (below >= rows.size()) return {RowDropKind::kAfter, above};
    if (y - rows[above].rect.bottom() >= rows[below].rect.y() - y) return {RowDropKind::kBefore, below};
    // Just under an open folder's header is the start of its contents.
    return {rows[above].folder && rows[above].expanded ? RowDropKind::kFirstIn : RowDropKind::kAfter, above};
  }
  const SidebarRow& row = rows[*hit];
  const RowBand band = RowBandAt(row.rect, y);
  if (!row.folder) {
    if (row.join != RowJoin::kNo) {
      if (band == RowBand::kTop) return {RowDropKind::kBefore, *hit};
      if (band == RowBand::kBottom) return {RowDropKind::kAfter, *hit};
      return {row.join == RowJoin::kYes ? RowDropKind::kJoin : RowDropKind::kFull, *hit};
    }
    return {y < row.rect.CenterPoint().y() ? RowDropKind::kBefore : RowDropKind::kAfter, *hit};
  }
  if (band == RowBand::kTop) return {RowDropKind::kBefore, *hit};
  if (band == RowBand::kBottom)
    return {row.expanded ? RowDropKind::kFirstIn : RowDropKind::kAfter, *hit};
  return {RowDropKind::kInto, *hit};
}

// A drop as a place in one list: `list` ("" the top level), and the item it
// goes before (empty: at the end; `first`: at the start).
struct RowPlace {
  std::string list;
  std::string before;   // An item id of `list`, or empty.
  bool first = false;
  friend bool operator==(const RowPlace&, const RowPlace&) = default;
};

// The item after `row` in its own list; empty at the end of the list. Rows
// are in display order, so a folder's contents follow its header, deeper.
inline std::string NextInList(const std::vector<SidebarRow>& rows, size_t row) {
  for (size_t i = row + 1; i < rows.size(); ++i) {
    if (rows[i].depth > rows[row].depth) continue;
    return rows[i].depth == rows[row].depth ? rows[i].id : std::string();
  }
  return std::string();
}

inline std::optional<RowPlace> RowDropPlace(const std::vector<SidebarRow>& rows, const RowDrop& drop) {
  switch (drop.kind) {
    case RowDropKind::kNone: return std::nullopt;
    case RowDropKind::kEnd: return RowPlace{"", "", false};
    case RowDropKind::kBefore: return RowPlace{rows[drop.row].list, rows[drop.row].id, false};
    case RowDropKind::kAfter: return RowPlace{rows[drop.row].list, NextInList(rows, drop.row), false};
    case RowDropKind::kInto: return RowPlace{rows[drop.row].id, "", false};
    case RowDropKind::kFirstIn: return RowPlace{rows[drop.row].id, "", true};
    // A join, or a full split's refusal, is not a place in a list.
    case RowDropKind::kJoin:
    case RowDropKind::kFull: return std::nullopt;
  }
  return std::nullopt;
}

// `order`: a list's items in display order (sidebar_outline.h). Returns it
// with `moved` taken out and put at `place` (which names this list).
inline std::vector<SourceItem> MoveInOrder(std::vector<SourceItem> order, const SourceItem& moved,
                                           const RowPlace& place) {
  const auto was = std::ranges::find_if(order, [&](const SourceItem& item) {
    return item.id == moved.id && item.folder == moved.folder;
  });
  const auto old_index = was - order.begin();
  std::erase_if(order, [&](const SourceItem& item) { return item.id == moved.id && item.folder == moved.folder; });
  auto at = order.end();
  if (!place.before.empty() && place.before == moved.id) {
    // Before itself: the slot it already holds.
    at = order.begin() + std::min<std::ptrdiff_t>(old_index, std::ssize(order));
  } else if (place.first) {
    at = order.begin();
  } else if (!place.before.empty()) {
    at = std::ranges::find_if(order, [&](const SourceItem& item) { return item.id == place.before; });
  }
  order.insert(at, moved);
  return order;
}

// A list's order with `item` put right below the row `below` (a pin's, or a folder's), at the same level; at the end when that row is not there.
inline std::vector<SourceItem> PutBelow(std::vector<SourceItem> order, const SourceItem& item, const SourceItem& below) {
  const auto same = [](const SourceItem& a, const SourceItem& b) { return a.id == b.id && a.folder == b.folder; };
  std::erase_if(order, [&](const SourceItem& other) { return same(other, item); });
  auto at = std::ranges::find_if(order, [&](const SourceItem& other) { return same(other, below); });
  order.insert(at == order.end() ? at : at + 1, item);
  return order;
}

// Folders that share a gap between pins keep the order of the folders array
// (OrderOutlineList), so a drop reorders the array too: the folders named in
// `order` take, in that order, the array slots they already hold. Every
// other record keeps its slot.
inline void OrderFolderRecords(base::DictValue& data, const std::vector<SourceItem>& order) {
  base::ListValue* folders = data.FindList("folders");
  if (!folders) return;
  std::vector<std::string> ids;
  for (const auto& item : order)
    if (item.folder) ids.push_back(item.id);
  std::vector<size_t> slots;
  std::vector<std::optional<base::Value>> records(ids.size());
  for (size_t i = 0; i < folders->size(); ++i) {
    const base::DictValue* record = (*folders)[i].GetIfDict();
    const std::string* id = record ? record->FindString("id") : nullptr;
    const auto it = id ? std::ranges::find(ids, *id) : ids.end();
    if (it == ids.end() || records[it - ids.begin()]) continue;
    slots.push_back(i);
    records[it - ids.begin()] = (*folders)[i].Clone();
  }
  size_t next = 0;
  for (auto& record : records)
    if (record) (*folders)[slots[next++]] = std::move(*record);
}

// For a dragged folder: whether `list` is the folder itself or inside it.
// `parents` maps each folder id to its parent ("" at the top level).
template <typename Parents>
inline bool IsWithinFolder(const Parents& parents, std::string list, const std::string& folder) {
  for (size_t guard = 0; guard <= parents.size() && !list.empty(); ++guard) {
    if (list == folder) return true;
    const auto it = parents.find(list);
    if (it == parents.end()) return false;
    list = it->second;
  }
  return false;
}

// Where the area that takes a drop on Today ends, below the list's viewport (`list_bottom`): the empty space under Today's rows runs down to the
// footer (`footer_top`) when its rows end in the viewport. When some are hidden below it (the list is scrolled), the footer's background is not the
// space after the last row, and a drop there must not reach a row nobody can see: the area ends with the viewport.
inline int TodayDropBottom(int list_bottom, int footer_top, bool rows_hidden_below) {
  return rows_hidden_below ? list_bottom : std::max(list_bottom, footer_top);
}

// The line a drag shows among a list of rows that stay where they are (Today's): `rows` are the rows that are not being dragged, top to
// bottom, in screen coordinates. The drop goes before row `slot`, or after the last row (`slot` == rows.size()). The line is the 8 px high
// hit box of a 2 px line that lies just above row `slot`, or just under the last row; it takes that row's x and width. Nothing to draw (an
// empty rect) in an empty list.
inline gfx::Rect InsertionLineFor(const std::vector<gfx::Rect>& rows, size_t slot) {
  if (rows.empty()) return gfx::Rect();
  if (slot < rows.size()) return gfx::Rect(rows[slot].x(), rows[slot].y() - 5, rows[slot].width(), 8);
  return gfx::Rect(rows.back().x(), rows.back().bottom() - 3, rows.back().width(), 8);
}

// The line a drag shows in a Today with no row that stays: just under Today's divider, where the first row would be, drawn as InsertionLineFor
// draws a line above a first row (the same 8 px hit box, 5 px above the top of `today`, inset 8 px at each side as the pinned list's end
// line is). `today` is Today's own bounds (its top is the first row's place), not what shows of it: an empty Today may be no taller than that.
// The sidebar's drags (ResolveRowDragTarget, ShowSectionDrop) draw it; the Spaces page's empty Today draws the same line under its divider
// (TodayInsertionLine).
inline gfx::Rect EmptyTodayLine(const gfx::Rect& today) {
  return gfx::Rect(today.x() + 8, today.y() - 5, std::max(0, today.width() - 16), 8);
}

// The order of rows top to bottom as they show, from their rects in whatever order the views were found: a view's place among its siblings is not
// where it shows (a tab moved to another place in Today keeps its view at the end of the container's children, and the layout puts it by the tab
// strip's order), so a walk of the views finds the rows out of order and the places above (InsertionSlotAt) need them sorted. Returns the indexes
// of `rects`, topmost first; rects with the same top keep their order.
inline std::vector<size_t> RowOrderByTop(const std::vector<gfx::Rect>& rects) {
  std::vector<size_t> order(rects.size());
  for (size_t i = 0; i < order.size(); ++i) order[i] = i;
  std::stable_sort(order.begin(), order.end(), [&rects](size_t a, size_t b) { return rects[a].y() < rects[b].y(); });
  return order;
}

// The place under a pointer at `y` among those rows: before the first row whose middle is below the pointer, else after the last. Rows are
// about as tall as each other, so between two rows that is the gap the pointer is nearer, and every y has exactly one place.
inline size_t InsertionSlotAt(const std::vector<gfx::Rect>& rows, int y) {
  for (size_t i = 0; i < rows.size(); ++i)
    if (y < rows[i].CenterPoint().y()) return i;
  return rows.size();
}

// Where a drop among Today's rows lands, for the sidebar and for a card of the Spaces page alike: `rows` are the rows that stay, top to bottom, and
// `join_of(i)` what row i says to the dragged row. Over a row that a page can join, its middle half joins it (`join`: that row) and its quarters
// place the drop before or after it; anywhere else the nearest gap has it (InsertionSlotAt). `slot`: the place, when nothing is joined.
struct TodayDrop {
  size_t slot = 0;
  std::optional<size_t> join;
  friend bool operator==(const TodayDrop&, const TodayDrop&) = default;
};
template <typename JoinOf>
inline TodayDrop TodayDropAt(const std::vector<gfx::Rect>& rows, int y, JoinOf&& join_of) {
  TodayDrop drop{InsertionSlotAt(rows, y), std::nullopt};
  for (size_t i = 0; i < rows.size(); ++i) {
    if (y < rows[i].y() || y >= rows[i].bottom()) continue;
    if (join_of(i) == RowJoin::kNo) break;
    const RowBand band = RowBandAt(rows[i], y);
    if (band == RowBand::kMiddle) drop.join = i;
    else drop.slot = band == RowBand::kTop ? i : i + 1;
    break;
  }
  return drop;
}

// The order in which `count` dragged rows are put at one place so that they keep the order they had: each goes before the same row (or at the
// end, one after another), so the first goes first; but when the place is the start of a list (`first`), each goes to the very front, so the last
// goes first. Indexes into the dragged rows, in the order the moves are made.
inline std::vector<size_t> PlacementOrder(size_t count, bool first) {
  std::vector<size_t> order(count);
  for (size_t i = 0; i < count; ++i) order[i] = first ? count - 1 - i : i;
  return order;
}

// What a drag of pinned rows does to the folders placed just before them once it is over (folder_views.cc FinishPinRowDrag). The folders leave the
// dragged pins while the rows move (they must not follow them), and:
//  - pins that left the window for another one (`all_here` false: a tear-off, a drop into another window's strip) leave the folders as they were:
//    the window gets its copies of them back where they were, and a folder anchored to the pin after them would show below them;
//  - pins dropped elsewhere in this window, or in a different order, leave them for good;
//  - a drag called off with the pins in their first order puts them back.
enum class PinRowFolders { kKeepLeft, kPutBack, kNothing };
inline PinRowFolders PinRowFoldersAfterDrag(bool all_here, bool moved_away, bool first_order, bool called_off) {
  if (!all_here) return PinRowFolders::kPutBack;
  if (moved_away || !first_order) return PinRowFolders::kKeepLeft;
  return called_off ? PinRowFolders::kPutBack : PinRowFolders::kNothing;
}

}  // namespace crescent
