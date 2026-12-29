// Copyright 2026 Crescent Authors. MIT License.
// The order of a list of pins in one window's tab strip, as phone sync puts a phone's order there (crescent/phone_sync_apply.cc): pure, so that the moves can be checked without a
// browser (phone_sync_collect_smoke).
#ifndef CRESCENT_PHONE_SYNC_STRIP_H_
#define CRESCENT_PHONE_SYNC_STRIP_H_

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace crescent::phone_sync {

// One tab of a window's strip, as the order of a list sees it: its identity, the split view it is a page of (-1 for none), whether it is a Favorite.
struct StripTab {
  std::string id;
  int split = -1;
  bool favorite = false;
};

// Whether a split view moves as a whole when a round moves one of its pages to `to`: when every other page (`others`: its identity, and whether it stands there already) goes there in the same round (`going`: the
// place each pin the round moves goes to). Split views do not sync, so elsewhere the pages are pins of their own: one of them that is moved alone leaves the split, and nothing is said of the others.
inline bool SplitMovesWhole(const std::vector<std::pair<std::string, bool>>& others, const std::map<std::string, std::string>& going, const std::string& to) {
  return std::all_of(others.begin(), others.end(), [&](const std::pair<std::string, bool>& page) {
    const auto goes = going.find(page.first);
    return goes != going.end() ? goes->second == to : page.second;
  });
}

// The moves (from, to: TabStripModel::MoveWebContentsAt's indexes, in order) that put the pins `order` names in that order in `strip`, the way the sidebar's drags place a pin: each
// just after the one before it, a page of a split view never moved itself (the next pin goes after its split), the first Favorite at the front, the first other pin after the
// Favorites. nullopt when the pins would not end up in that order (a split view in the way): then nothing is to be moved at all.
inline std::optional<std::vector<std::pair<int, int>>> StripMoves(std::vector<StripTab> strip, const std::vector<std::string>& order, bool favorites) {
  std::vector<std::pair<int, int>> moves;
  auto index_of = [&strip](const std::string& id) {
    for (size_t i = 0; i < strip.size(); ++i) {
      if (strip[i].id == id) return static_cast<int>(i);
    }
    return -1;
  };
  auto move = [&](int from, int to) {
    if (from == to) return;
    StripTab tab = strip[static_cast<size_t>(from)];
    strip.erase(strip.begin() + from);
    strip.insert(strip.begin() + to, tab);
    moves.push_back({from, to});
  };
  auto move_after = [&](const std::string& id, const std::string& after) {
    const int from = index_of(id);
    int to = index_of(after);
    if (from < 0 || to < 0) return;
    const int split = strip[static_cast<size_t>(to)].split;
    while (split >= 0 && to + 1 < static_cast<int>(strip.size()) && strip[static_cast<size_t>(to) + 1].split == split) ++to;  // after the whole split view
    if (from > to) ++to;
    move(from, to);
  };
  std::string last_favorite;
  for (const StripTab& tab : strip) {
    if (tab.favorite) last_favorite = tab.id;
  }
  std::vector<std::string> present;
  std::string previous;
  for (const std::string& id : order) {
    const int at = index_of(id);
    if (at < 0) continue;  // this window lacks the copy (the pin sync adds it, at the end)
    present.push_back(id);
    if (strip[static_cast<size_t>(at)].split >= 0) {
      previous = id;
      continue;
    }
    if (!previous.empty()) {
      move_after(id, previous);
    } else if (favorites) {
      move(at, 0);
    } else if (!last_favorite.empty() && last_favorite != id && at < index_of(last_favorite)) {
      move_after(id, last_favorite);
    }
    previous = id;
  }
  std::vector<std::string> got;
  for (const StripTab& tab : strip) {
    if (std::find(present.begin(), present.end(), tab.id) != present.end()) got.push_back(tab.id);
  }
  if (got != present) {
    return std::nullopt;
  }
  return moves;
}

}  // namespace crescent::phone_sync

#endif  // CRESCENT_PHONE_SYNC_STRIP_H_
