// Copyright 2026 Crescent Authors. MIT License.
// Several rows (or Favorites) dragged together: they are put at the place as one block, in the order they had. Worked out on the list without them, so that a place named by one of them, or a
// slot counted among the tiles that stay, means the same wherever they came from. Standard library only (sidebar_outline_smoke).
#pragma once
#include <algorithm>
#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace crescent {

// `order` with the items of `block` taken out (those that are in it) and all of `block` put in before the `slot`th of the rest.
template <typename T>
inline std::vector<T> WithBlockAt(std::vector<T> order, const std::vector<T>& block, size_t slot) {
  const std::set<T> taken(block.begin(), block.end());
  std::erase_if(order, [&](const T& item) { return taken.contains(item); });
  order.insert(order.begin() + static_cast<std::ptrdiff_t>(std::min(slot, order.size())), block.begin(), block.end());
  return order;
}

// The gap between two Favorites found again after a while (a question was open): how many of `now` are before it. `after` and `before` are the ones that were on its sides ("" at an end). When neither is there any more it is
// the end.
inline size_t SlotOfGap(const std::vector<std::string>& now, const std::string& after, const std::string& before) {
  if (const auto at = std::ranges::find(now, before); !before.empty() && at != now.end()) return static_cast<size_t>(at - now.begin());
  if (const auto at = std::ranges::find(now, after); !after.empty() && at != now.end()) return static_cast<size_t>(at - now.begin()) + 1;
  return now.size();
}

struct BlockPlace {
  std::string before;  // the row that stays the block goes before; empty: the end
  bool first = false;  // the start of the list
  friend bool operator==(const BlockPlace&, const BlockPlace&) = default;
};

// The place for `block` in the list of `list` (ids, top to bottom), given the row the pointer named (`before`, or the start, or neither: the end). A row of the block is not a place: the next one
// that stays is. nullopt when the list would be as it is: a drop back where they were.
inline std::optional<BlockPlace> PlaceForBlock(const std::vector<std::string>& list, const std::vector<std::string>& block, const std::string& before, bool first) {
  const std::set<std::string> taken(block.begin(), block.end());
  const auto dragged = [&](const std::string& id) { return taken.contains(id); };
  BlockPlace place{before, first};
  if (!before.empty()) {
    auto at = std::ranges::find(list, before);
    while (at != list.end() && dragged(*at)) ++at;
    if (at != list.end()) place.before = *at;
    else if (dragged(before)) place.before.clear();
  }
  const std::set<std::string> here(list.begin(), list.end());
  const bool all_here = std::ranges::all_of(block, [&](const std::string& id) { return here.contains(id); });
  if (!all_here) return place;
  std::vector<std::string> rest = list;
  std::erase_if(rest, dragged);
  const size_t slot = place.first ? 0 : static_cast<size_t>((place.before.empty() ? rest.end() : std::ranges::find(rest, place.before)) - rest.begin());
  if (WithBlockAt(list, block, slot) == list) return std::nullopt;
  return place;
}

}  // namespace crescent
