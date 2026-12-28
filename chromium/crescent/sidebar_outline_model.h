// Copyright 2026 Crescent Authors. MIT License.
// The outline of one Space's pinned section as a list of rows with stable keys, and what changed between two outlines.
// (docs/sidebar-rows-design.md 3.1.) The Spaces page keeps one per card: a refresh builds the Space's rows again, asks
// DiffOutline what is different, and the row list below it moves, adds or repaints only those rows. A rename, a title
// that changed or a page that came to the front is an update of one row, never a rebuild; a pin that moved is a move.
//
// Standard library only (the rows' facts are plain values), so it builds in the sidebar_outline_smoke target like the
// other portable smokes. The ordering of folders and pins is sidebar_outline.h's; this is what is done with the order.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace crescent {

// A card's list has the Space's pinned rows (folders, pins, imported pins not made yet), then, when the Space has snoozed pins, the Snoozed section (its header line with "Wake All" at the end, and
// a row for each sleeping pin under it), then, when its Profile has a window, the divider (Arc's "↓ Clear" line), "New Tab" and the Space's Today tabs under it.
enum class OutlineKind { kFolder, kPin, kPending, kToday, kDivider, kSnoozeHeader, kSnoozed, kNewTab };

// What a row says and paints. Two rows with the same key and equal data need nothing done to them.
struct OutlineRowData {
  std::u16string title;     // a folder's name, a pin's row text, a split view's pages ("A | B")
  bool split = false;       // a pinned split view: one row
  bool ruled = false;       // a folder a sort rule orders
  bool active = false;      // the page in front of its window
  bool selected = false;    // one of the window's selected tabs
  int alpha = 255;          // how strong the row is drawn: a page that is not loaded is dimmer when the Profile asks for it
  bool attention = false;   // the page wants the person (the red dot on its icon)
  int alert = -1;           // the page's alert (a speaker, a camera, ...): tabs::TabAlert, -1 for none
  std::vector<std::pair<bool, int>> panes;  // the same two of each page of a split view
  std::string address;      // the page's address (what its icon is looked up by)
  bool has_icon = false;    // the page has an icon of its own yet
  int64_t handle = 0;       // the tab's handle (0 for a folder or a pin not made yet)
  int count = 0;            // the divider's: how many Today rows are under it (Clear shows while there are some); the Snoozed header's: how many snoozed rows; a folder's: how many tabs in it are due
  std::u16string where;     // a snoozed row's: the folder its pin wakes to
  std::u16string chip;      // a snoozed row's time left ("15h", "45m"), "Due" on a pin in a folder whose snooze is over
  friend bool operator==(const OutlineRowData&, const OutlineRowData&) = default;
};

struct OutlineEntry {
  OutlineKind kind = OutlineKind::kPin;
  std::string id;    // a folder's id; a pin's identity; a pending imported pin's id
  std::string list;  // the folder it is in ("" at the top level of the Space)
  size_t depth = 0;  // 0 at the top level
  bool kept = false;  // it stays in view under its shut folder (collapsed_folder_policy.h)
  OutlineRowData data;
  friend bool operator==(const OutlineEntry&, const OutlineEntry&) = default;
};

// The key of every row: "f:<id>#0" for a folder, "p:<id>#<n>" for a pin, "n:<id>#<n>" for a pending one, "t:<id>#<n>" for a Today tab, "d:<id>#0" for the divider, "w:<id>#0" for "New Tab", "z:<id>#0" for the Snoozed
// header and "s:<id>#<n>" for a snoozed pin, where n counts the rows of the same kind and id before it (two pins of one address keep apart; a key does not change with the title or the place).
inline std::vector<std::string> OutlineKeys(const std::vector<OutlineEntry>& rows) {
  std::vector<std::string> keys;
  keys.reserve(rows.size());
  std::map<std::string, size_t> seen;
  for (const OutlineEntry& row : rows) {
    const char* tag = row.kind == OutlineKind::kFolder  ? "f:"
                      : row.kind == OutlineKind::kPin   ? "p:"
                      : row.kind == OutlineKind::kToday ? "t:"
                      : row.kind == OutlineKind::kDivider ? "d:"
                      : row.kind == OutlineKind::kSnoozeHeader ? "z:"
                      : row.kind == OutlineKind::kSnoozed ? "s:"
                      : row.kind == OutlineKind::kNewTab ? "w:"
                                                        : "n:";
    const std::string base = std::string(tag) + row.id;
    keys.push_back(base + "#" + std::to_string(seen[base]++));
  }
  return keys;
}

// Which rows show when the folders in `open` (ids) are open: a row shows when every folder it is in, up to the top, is open, or when it is kept in view under
// the shut one (its folder's own row showing); an open folder in a shut one shows only what is kept too. A folder's own row shows whether or not it is open itself. The Snoozed header is a folder in this respect: the snoozed rows after it (their `list` is its id) show while it is open. Rows come in outline
// order (a folder's contents after it), so one pass is enough.
// A row whose folder is not among the rows shows when that folder is open (the same answer spaces_board_policy.h's BoardRowsShown gives).
inline std::vector<size_t> FlattenOutline(const std::vector<OutlineEntry>& rows, const std::set<std::string>& open) {
  std::vector<size_t> shown;
  shown.reserve(rows.size());
  struct Above {
    bool shown = false;  // the folder's own row shows
    bool open = false;   // and so does all it holds: it is open, and in no shut folder
  };
  std::unordered_map<std::string, Above> folders;  // by folder id
  for (size_t i = 0; i < rows.size(); ++i) {
    const OutlineEntry& row = rows[i];
    bool visible = true;
    if (!row.list.empty()) {
      const auto parent = folders.find(row.list);
      visible = parent != folders.end() ? parent->second.shown && (parent->second.open || row.kept) : open.contains(row.list);
    }
    if (visible) shown.push_back(i);
    if (row.kind == OutlineKind::kFolder || row.kind == OutlineKind::kSnoozeHeader) {
      const auto parent = folders.find(row.list);
      folders[row.id] = {visible, open.contains(row.id) && (row.list.empty() || parent == folders.end() || parent->second.open)};
    }
  }
  return shown;
}

enum class OutlineOpType { kRemove, kInsert, kMove, kUpdate };

struct OutlineOp {
  OutlineOpType type = OutlineOpType::kUpdate;
  std::string key;
  size_t from = 0;  // the place in the old rows (a remove, a move, an update)
  size_t to = 0;    // the place in the new rows (an insert, a move, an update)
};

// The difference between two outlines, as the minimal number of rows that have to be taken out, put in, moved or repainted:
// - a row only the old outline has is a remove; a row only the new one has is an insert;
// - of the rows both have, the longest run that keeps its order and its folder stays; every other is a move (it was moved, or it
//   moved into or out of a folder, or another row came to be in front of it and it kept place by that);
// - a row both have whose facts differ is an update (it may also be a move).
// Ops come in this order: removes (old places, first to last), inserts (new places), moves (new places), updates (new places).
struct OutlineDiff {
  std::vector<OutlineOp> ops;
  bool empty() const { return ops.empty(); }
  size_t count(OutlineOpType type) const {
    return static_cast<size_t>(std::count_if(ops.begin(), ops.end(), [type](const OutlineOp& op) { return op.type == type; }));
  }
  // Whether rows came, went or moved (the list's geometry is made again); false for updates alone (rows are painted again in place).
  bool structural() const {
    return std::any_of(ops.begin(), ops.end(), [](const OutlineOp& op) { return op.type != OutlineOpType::kUpdate; });
  }
};

inline OutlineDiff DiffOutline(const std::vector<OutlineEntry>& old_rows, const std::vector<OutlineEntry>& new_rows) {
  OutlineDiff diff;
  const std::vector<std::string> old_keys = OutlineKeys(old_rows);
  const std::vector<std::string> new_keys = OutlineKeys(new_rows);
  std::unordered_map<std::string, size_t> old_at, new_at;
  old_at.reserve(old_keys.size());
  new_at.reserve(new_keys.size());
  for (size_t i = 0; i < old_keys.size(); ++i) old_at.emplace(old_keys[i], i);
  for (size_t j = 0; j < new_keys.size(); ++j) new_at.emplace(new_keys[j], j);
  for (size_t i = 0; i < old_keys.size(); ++i)
    if (!new_at.contains(old_keys[i])) diff.ops.push_back({OutlineOpType::kRemove, old_keys[i], i, 0});
  for (size_t j = 0; j < new_keys.size(); ++j)
    if (!old_at.contains(new_keys[j])) diff.ops.push_back({OutlineOpType::kInsert, new_keys[j], 0, j});
  // The rows both have, in the new order, by their place in the old: the longest increasing run of those keeps its place.
  std::vector<size_t> common_new, common_old;
  for (size_t j = 0; j < new_keys.size(); ++j) {
    const auto it = old_at.find(new_keys[j]);
    if (it == old_at.end()) continue;
    common_new.push_back(j);
    common_old.push_back(it->second);
  }
  std::vector<bool> stays(common_old.size(), false);
  {
    // Patience sorting: tails[k] is the index into common_old of the smallest tail of an increasing run of length k + 1.
    std::vector<size_t> tails;
    std::vector<size_t> previous(common_old.size(), common_old.size());
    for (size_t k = 0; k < common_old.size(); ++k) {
      const auto at = std::lower_bound(tails.begin(), tails.end(), common_old[k],
                                       [&](size_t tail, size_t value) { return common_old[tail] < value; });
      const size_t length = static_cast<size_t>(at - tails.begin());
      if (length > 0) previous[k] = tails[length - 1];
      if (at == tails.end()) tails.push_back(k);
      else *at = k;
    }
    if (!tails.empty())
      for (size_t k = tails.back(); k < common_old.size(); k = previous[k]) stays[k] = true;
  }
  for (size_t k = 0; k < common_new.size(); ++k) {
    const size_t j = common_new[k], i = common_old[k];
    const bool in_place = stays[k] && old_rows[i].list == new_rows[j].list && old_rows[i].depth == new_rows[j].depth && old_rows[i].kept == new_rows[j].kept;
    if (!in_place) diff.ops.push_back({OutlineOpType::kMove, new_keys[j], i, j});
  }
  for (size_t k = 0; k < common_new.size(); ++k) {
    const size_t j = common_new[k], i = common_old[k];
    if (!(old_rows[i].data == new_rows[j].data)) diff.ops.push_back({OutlineOpType::kUpdate, new_keys[j], i, j});
  }
  return diff;
}

}  // namespace crescent
