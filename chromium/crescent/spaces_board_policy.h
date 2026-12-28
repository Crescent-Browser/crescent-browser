// Copyright 2026 Crescent Authors. MIT License.
// What a Space's card on the Library's Spaces page does with its rows, as plain rules (no views): which rows show while folders are shut, the short Profile name
// on the card's chip, and (in the drag and drop part of this header) what a row dropped on a card may do and what it says when it may not.
//
// A card lists its Space's pinned section as the sidebar draws it (SpaceOutline): folders and pins in one order, a folder's contents after it and one level deeper, each folder open or shut
// as in the sidebar. Pure; unit-tested in sidebar_policy_smoke.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "base/functional/function_ref.h"
#include "base/values.h"
#include "crescent/folder_registry.h"
#include "crescent/live_folders.h"
#include "crescent/sidebar_outline.h"

namespace crescent {

// One row of a card, as the rules see it.
struct BoardRowRef {
  std::string id;      // a folder's id, or a pin's
  std::string list;    // the folder it is in; empty at the top level
  bool folder = false;
  bool split = false;  // a pinned split view's row
};

// Whether a split view is among the rows inside `folder` (at any depth): a folder with one cannot move to another Profile (a split view is re-made there from nothing it
// carries), as a split view's own row cannot.
inline bool FolderHoldsSplitRow(const std::vector<BoardRowRef>& rows, const std::string& folder) {
  std::set<std::string> inside{folder};
  // Rows come in outline order, a folder's contents after it, so one pass finds every folder inside.
  for (const BoardRowRef& row : rows) {
    if (!inside.contains(row.list)) continue;
    if (row.split) return true;
    if (row.folder) inside.insert(row.id);
  }
  return false;
}

// Which of `rows` (top to bottom, a folder's contents after its row) show when the folders in `open` are open: a row shows when every folder above it is open. A folder's
// own row shows whether or not it is open itself.
inline std::vector<bool> BoardRowsShown(const std::vector<BoardRowRef>& rows, const std::set<std::string>& open) {
  std::map<std::string, std::string> parents;
  for (const BoardRowRef& row : rows)
    if (row.folder) parents[row.id] = row.list;
  std::vector<bool> shown;
  shown.reserve(rows.size());
  for (const BoardRowRef& row : rows) {
    bool visible = true;
    std::string list = row.list;
    // (a guard against a loop in malformed data: no list is deeper than the rows there are)
    for (size_t guard = 0; visible && !list.empty() && guard <= rows.size(); ++guard) {
      if (!open.contains(list)) visible = false;
      const auto it = parents.find(list);
      list = it == parents.end() ? std::string() : it->second;
    }
    shown.push_back(visible);
  }
  return shown;
}

// A Profile's name as the chip on a card shows it: at most `limit` characters, then "…". Never cuts a character in two (a surrogate pair); an empty name is "Profile".
inline std::u16string ShortProfileName(const std::u16string& name, size_t limit = 14) {
  if (name.empty()) return u"Profile";
  if (name.size() <= limit) return name;
  size_t end = limit;
  // A high surrogate at the cut would be left without its low half.
  if (end > 0 && name[end - 1] >= 0xD800 && name[end - 1] <= 0xDBFF) --end;
  return name.substr(0, end) + u"…";
}

// ------------------------------------------------------------ folders --

// The ids of `root` and every folder inside it, parents before children; none when `root` is not a folder of `data` (crescent.sidebar_folders).
inline std::vector<std::string> FolderSubtreeIds(const base::DictValue& data, std::string_view root) {
  std::vector<std::string> out;
  if (!FindSidebarFolder(data, root)) return out;
  std::map<std::string, std::vector<std::string>> children;
  if (const auto* folders = data.FindList("folders"))
    for (const auto& value : *folders) {
      const auto* record = value.GetIfDict();
      const auto* id = record ? record->FindString("id") : nullptr;
      const auto* parent = record ? record->FindString("parent_id") : nullptr;
      if (id && parent) children[*parent].push_back(*id);
    }
  out.emplace_back(root);
  for (size_t i = 0; i < out.size() && out.size() <= kMaxSidebarFolders; ++i)
    if (const auto it = children.find(out[i]); it != children.end())
      for (const std::string& child : it->second)
        if (std::ranges::find(out, child) == out.end()) out.push_back(child);
  return out;
}

// How many levels of folders `root` has inside it: 0 for a folder with no folder in it.
inline size_t FolderSubtreeHeight(const base::DictValue& data, std::string_view root) {
  const auto ids = FolderSubtreeIds(data, root);
  const auto index = IndexSidebarFolders(data);
  size_t height = 0;
  for (const std::string& id : ids) {
    size_t depth = 0;
    std::string at = id;
    for (size_t guard = 0; at != root && guard <= kMaxSidebarFolderDepth + 1; ++guard) {
      const auto it = index.find(at);
      if (it == index.end()) break;
      at = *it->second->FindString("parent_id");
      ++depth;
    }
    height = std::max(height, depth);
  }
  return height;
}

// How many folders a folder placed directly in `list` has above it, itself not counted, plus one: 0 for the top level ("" ), 1 for a folder at the top level, and so on.
inline size_t FolderDepth(const base::DictValue& data, std::string_view list) {
  const auto index = IndexSidebarFolders(data);
  size_t depth = 0;
  std::string at(list);
  for (size_t guard = 0; !at.empty() && guard <= kMaxSidebarFolderDepth + 1; ++guard) {
    const auto it = index.find(at);
    if (it == index.end()) break;
    ++depth;
    at = *it->second->FindString("parent_id");
  }
  return depth;
}

// Whether `root` (with what is inside it) can be copied into `list` of another Space: it nests no deeper than folders may, and the folders stay within their limit.
inline bool FolderSubtreeFitsUnder(const base::DictValue& data, std::string_view root, std::string_view list,
                                   const base::DictValue& target_data) {
  const auto ids = FolderSubtreeIds(data, root);
  if (ids.empty()) return false;
  const size_t have = target_data.FindList("folders") ? target_data.FindList("folders")->size() : 0;
  return FolderDepth(target_data, list) + FolderSubtreeHeight(data, root) <= kMaxSidebarFolderDepth &&
         have + ids.size() <= kMaxSidebarFolders;
}

// A copy of `root` and the folders inside it as folders of `to_space`, under new ids (`new_id` makes each), `root` directly in `parent_list` of that Space ("" its top level).
// Names, collapsed state, sort rules and the places of the folders inside among their pins are kept; `root` has no place yet (the drop gives it one). A folder cannot change Space
// under its own id for another computer or a phone (native/core/sync/apply.cc: a folder stays in its Space), so a move is a copy under new ids, the pins moved into it, and the old
// folders removed (space_operations.h MoveSpaceFoldersInto).
struct FolderSubtreeCopy {
  base::ListValue records;                   // parents before children
  std::map<std::string, std::string> renamed;  // old id -> new id
  std::string root;                          // the new id of `root`
};
inline std::optional<FolderSubtreeCopy> CopyFolderSubtree(const base::DictValue& data, std::string_view root, std::string_view to_space,
                                                          std::string_view parent_list, base::FunctionRef<std::string()> new_id) {
  const auto ids = FolderSubtreeIds(data, root);
  if (ids.empty()) return std::nullopt;
  FolderSubtreeCopy out;
  for (const std::string& id : ids) out.renamed.emplace(id, new_id());
  const auto index = IndexSidebarFolders(data);
  for (const std::string& id : ids) {
    auto record = index.at(id)->Clone();
    const std::string parent = *record.FindString("parent_id");
    record.Set("id", out.renamed.at(id));
    record.Set("space_id", std::string(to_space));
    if (id == root) {
      record.Set("parent_id", std::string(parent_list));
      WriteOutlinePlacement(record, {});
    } else {
      record.Set("parent_id", out.renamed.at(parent));
    }
    out.records.Append(std::move(record));
  }
  out.root = out.renamed.at(std::string(root));
  return out;
}

// A copied folder's record names pins by their identities: the one it stands before (sidebar_outline.h) and, in a live folder, the pages it made of its feed's items (live_folders.h). The pins that were
// made again under other identities are named by those: `renamed`, old to new. (A live folder that named the old ones would make every item once more.)
inline void RenamePinsInFolderRecord(base::DictValue& record, const std::map<std::string, std::string>& renamed) {
  const auto rename = [&](std::string* id) {
    if (!id) return;
    if (const auto found = renamed.find(*id); found != renamed.end()) *id = found->second;
  };
  rename(record.FindString(kFolderBeforePinKey));
  if (base::ListValue* items = record.FindList(kLiveItemsKey))
    for (base::Value& item : *items) {
      if (item.is_string()) rename(&item.GetString());
      else if (item.is_dict()) rename(item.GetDict().FindString("id"));
    }
}

// --------------------------------------------------- what a drop may do --

// How far a dragged row goes: to another place in its own Space, to another Space of its Profile, or to a Space of another Profile (where it is made again, under new ids,
// and removed from here: the pages load with that Profile's sign-ins, as no cookies or site data move).
enum class BoardReach { kSameSpace, kOtherSpace, kOtherProfile };

struct BoardDropFacts {
  bool folder = false;        // the dragged row is a folder (with what is in it)
  bool split = false;         // a split view's row (pinned, or in Today)
  bool from_today = false;    // the dragged row is a Today tab
  bool to_today = false;      // it would land in a Space's Today
  bool to_snoozed = false;    // the pointer is over a card's Snoozed section (its header or a snoozed row): nothing is dropped there
  bool grouped = false;       // the dragged tab is in a tab group
  bool holds_split = false;   // a folder with a split view inside it
  bool holds_snapshot = false;  // a saved page (snapshot) among the pages: a file in this Profile's own folder, which cannot go to another Profile
  bool not_carried = false;     // a page that another Profile cannot be given (a browser page among the tabs)
  BoardReach reach = BoardReach::kSameSpace;
  bool target_window = true;  // a normal window of the target's Profile is open (another Profile's pages are made in it)
  bool rule_blocks = false;   // into the list a sort rule orders, from that same list: no new place by hand
  bool into_itself = false;   // a folder placed in itself or in a folder inside it
  bool too_deep = false;      // the folder, with what is inside it, would nest deeper than folders may
  bool target_unwritable = false;  // the target Profile's Spaces or folders cannot be changed
  bool to_favorites = false;  // it would land in the Favorites at the top of a card
};

// Why a row cannot be dropped there: one short line the dragged copy shows (the sidebar's own words where it has them); empty when it can.
inline std::u16string BoardDropRefusal(const BoardDropFacts& facts) {
  // A pin sleeps through its menu or the Snooze command, which ask for a time; a drop has none to give.
  if (facts.to_snoozed) return u"Can't snooze by dragging";
  // The grid holds single pages (the words of the sidebar's own drag).
  if (facts.to_favorites && facts.folder) return u"Folders can't be Favorites";
  if (facts.to_favorites && facts.split) return u"Split views can't be Favorites";
  if (facts.to_today && facts.folder) return u"A folder can't go to Today";
  // A tab in a group keeps its group where it is (the sidebar's own line takes no tab of a group either).
  if (facts.grouped) return u"A tab in a tab group can't be moved here yet";
  if (facts.split && facts.reach != BoardReach::kSameSpace) return u"Split views can't move to another Space yet";
  // A split view is one row of the section it is in: it is reordered there, and neither pinned nor unpinned by a drop.
  if (facts.split && facts.from_today != facts.to_today) return u"Split views stay in their section";
  if (facts.holds_split && facts.reach == BoardReach::kOtherProfile) return u"A folder with a split view can't move to another Profile yet";
  if (facts.holds_snapshot && facts.reach == BoardReach::kOtherProfile) return u"Saved pages (snapshots) can't move to another Profile yet";
  if (facts.not_carried && facts.reach == BoardReach::kOtherProfile) return u"That page can't move to another Profile";
  if (facts.target_unwritable) return u"That Space can't be changed right now";
  if (facts.reach == BoardReach::kOtherProfile && !facts.target_window) return u"Open a window of that Profile first";
  if (facts.rule_blocks) return u"Choose Manual to reorder";
  if (facts.into_itself) return u"A folder can't go inside itself";
  if (facts.too_deep) return u"Folders can't nest that deep";
  return std::u16string();
}

// Where a card's list scrolls while a row is dragged near its top or bottom edge: a step (pixels per tick, negative up) from how far the pointer is inside `band` of the edge;
// 0 elsewhere (and outside the list: `y` above `top` or below `bottom`). The same shape as the sidebar's own.
inline int BoardListScrollStep(int top, int bottom, int y, int band = 36) {
  if (y < top || y >= bottom) return 0;
  const int from_top = y - top;
  const int from_bottom = bottom - y;
  if (from_top < band) return -((band - from_top) / 4 + 1);
  if (from_bottom <= band) return (band - from_bottom) / 4 + 1;
  return 0;
}

// Windows' wheel over something that only scrolls sideways (the footer's Space icons, the board): how far the offset goes down
// for one message. A wheel notch down, or a tilt to the right (positive `x`), shows what is further along.
inline int SidewaysWheelDelta(int x, int y) { return std::abs(x) >= std::abs(y) ? -x : y; }
// A card's own list keeps a vertical wheel while it can scroll that way (`y` positive: up).
inline bool ListKeepsWheel(int x, int y, float offset, int content_height, int visible_height) {
  if (std::abs(y) <= std::abs(x)) return false;
  return y > 0 ? offset > 0 : offset < content_height - visible_height;
}

}  // namespace crescent
