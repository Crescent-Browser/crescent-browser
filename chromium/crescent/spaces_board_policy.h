// Copyright 2026 Crescent Authors. MIT License.
// What a Space's card on the Library's Spaces page does with its rows, as plain rules (no views): which rows show while folders are shut, the short Profile name
// on the card's chip, and (in the drag and drop part of this header) what a row dropped on a card may do and what it says when it may not.
//
// A card lists its Space's pinned section as the sidebar draws it (SpaceOutline): folders and pins in one order, a folder's contents after it and one level deeper. Every folder
// starts shut; a click opens it in the card (the sidebar's own open and shut state is not touched). Pure; unit-tested in sidebar_policy_smoke.
#pragma once
#include <algorithm>
#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace crescent {

// One row of a card, as the rules see it.
struct BoardRowRef {
  std::string id;      // a folder's id, or a pin's
  std::string list;    // the folder it is in; empty at the top level
  bool folder = false;
};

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

}  // namespace crescent
