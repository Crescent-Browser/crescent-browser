// Copyright 2026 Crescent Authors. MIT License.
// Live rows: how the items a person's program puts in a Live Folder are drawn and what can be done with them (live-folders.toml, v0.2 step 3). The rules as plain
// functions: the order of a folder's rows, the menu of a live row, what a command on a row does and what a drop does. Which pins of a folder are live rows is read
// from the folder's record (LiveRowsOf, crescent/live_script_state.h).
#ifndef CRESCENT_LIVE_ROW_POLICY_H_
#define CRESCENT_LIVE_ROW_POLICY_H_

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace crescent {

// ---- The order of a folder's rows ----

// A folder's pin rows, as indexes into them: the person's own, in the order they had, and the live rows, which sit below them in the program's order.
struct LiveRowOrder {
  std::vector<size_t> own;
  std::vector<size_t> live;
};

// `identities`: the folder's pin rows as they are (empty for a row that can never be live: a split view's). `live`: the folder's live identities in the program's
// order. A live identity no row has is skipped.
inline LiveRowOrder OrderLiveRows(const std::vector<std::string>& identities, const std::vector<std::string>& live) {
  LiveRowOrder order;
  std::vector<bool> taken(identities.size(), false);
  for (const std::string& identity : live) {
    if (identity.empty()) continue;
    for (size_t i = 0; i < identities.size(); ++i) {
      if (taken[i] || identities[i] != identity) continue;
      taken[i] = true;
      order.live.push_back(i);
    }
  }
  for (size_t i = 0; i < identities.size(); ++i) {
    if (!taken[i]) order.own.push_back(i);
  }
  return order;
}

// ---- The menu of a live row ----

enum class LiveRowMenuItem { kOpen, kKeepAsPin, kRemove };

inline constexpr std::array<LiveRowMenuItem, 3> kLiveRowMenu = {LiveRowMenuItem::kOpen, LiveRowMenuItem::kKeepAsPin, LiveRowMenuItem::kRemove};

inline std::u16string_view LiveRowMenuLabel(LiveRowMenuItem item) {
  switch (item) {
    case LiveRowMenuItem::kOpen:
      return u"Open";
    case LiveRowMenuItem::kKeepAsPin:
      return u"Keep as Pin";
    case LiveRowMenuItem::kRemove:
      return u"Remove";
  }
  return std::u16string_view();
}

// ---- What a command does on a live row ----

// The things that can be asked of a pin, by a key, a menu or a press on its row.
enum class PinCommand {
  kOpen,       // a click, or Open
  kClosePage,  // Cmd+W and the row's "−": the page unloads and the row stays
  kPinToggle,  // Cmd+D
  kRemove,     // the row's "×"
  kEdit,       // Rename, the emoji, the pinned address
  kSnooze,
  kMove,       // Move To, Move to Folder, Move to Space
  kFavorite,
  kJoinSplit,  // dropped onto a row, or a row dropped onto it
  kSelect,     // ⌘- or ⇧-click, a folder's ⌘-click: several rows for one command
};

enum class LiveRowResult { kAsAnyPin, kKeepAsPin, kRemove, kNothing };

inline LiveRowResult LiveRowCommand(PinCommand command) {
  switch (command) {
    case PinCommand::kOpen:
    case PinCommand::kClosePage:
      return LiveRowResult::kAsAnyPin;
    case PinCommand::kPinToggle:
      return LiveRowResult::kKeepAsPin;
    case PinCommand::kRemove:
      return LiveRowResult::kRemove;
    case PinCommand::kEdit:
    case PinCommand::kSnooze:
    case PinCommand::kMove:
    case PinCommand::kFavorite:
    case PinCommand::kJoinSplit:
    case PinCommand::kSelect:
      return LiveRowResult::kNothing;
  }
  return LiveRowResult::kNothing;
}

// The pin command on a selection whose front tab is a live row: the row is kept, and the command then goes on to the selection as it would for any pins when a
// selected tab is not pinned yet, so that it is pinned with the others. With none left to pin, going on would unpin the lot, the kept row too, so it stops.
// `selected_pinned`: for each selected tab, whether it is pinned (after the row was kept).
inline bool PinCommandGoesOn(const std::vector<bool>& selected_pinned) {
  return std::ranges::find(selected_pinned, false) != selected_pinned.end();
}

// ---- What a drop does ----

enum class LiveRowDrop {
  kAsAnyPin,      // the drop goes where it was aimed
  kEndOfOwnPins,  // aimed among the live rows: it goes to the end of the person's own pins in that folder
  kRefused,       // a live row dropped inside its own folder: nothing happens
};

// A row dragged from the list `from_list` and dropped into `to_list` ("" the top level). `dragged_live`: it is a live row. `aimed_at_live`: the row the drop is beside
// is one. A live row dragged out of its folder moves as any pin does (the program's next answer treats it as taken out).
inline LiveRowDrop DropWithLiveRows(bool dragged_live, std::string_view from_list, std::string_view to_list, bool aimed_at_live) {
  if (dragged_live && from_list == to_list) return LiveRowDrop::kRefused;
  return aimed_at_live ? LiveRowDrop::kEndOfOwnPins : LiveRowDrop::kAsAnyPin;
}

}  // namespace crescent

#endif  // CRESCENT_LIVE_ROW_POLICY_H_
