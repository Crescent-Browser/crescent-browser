// Copyright 2026 Crescent Authors. MIT License.
// Which row of an open command bar is selected after its rows were made again. Return runs the selected row, so one rule holds: Return never runs a row that the person
// did not see selected. A row is known by what it is and what it runs (its identity, BarRowIdentity), never by its number in the list.
//
//   * The person typed: the first row, as in every address bar. The results of that text go on arriving (history, suggestions, a provider's rows), and the first of them
//     stays the one Return runs, until the person chooses a row (an arrow key, the pointer).
//   * A chosen row stays selected wherever later results move it.
//   * Something else made the rows again (menus.toml, commands.jsonc, a mode, a mod's panel): the row that was selected stays selected, chosen or not.
//   * When that row is gone, or runs something else now, the selection is lost: no row is selected, whatever arrives, until the person types, points, or presses a key.
//     Return then selects the first row and runs nothing (command_bar.cc).
//   * The person deleted the selected row (Shift+Delete): the next row that is still there is selected.
//   * The row that is to stay selected keeps a place in the list, however many better rows arrive (BarOrderKeeping).
//
// Pure: the standard library and the portable core only. Tested by native/core/config/test/command_bar_selection_test.cc.
#ifndef CRESCENT_COMMAND_BAR_SELECTION_H_
#define CRESCENT_COMMAND_BAR_SELECTION_H_

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <native/core/config/commands_map.h>
#include <native/core/config/provider_cache.h>

namespace crescent {

// Why the rows were made again.
enum class BarRefresh {
  kResults,    // for the text the person typed: the first rows for it, or later results
  kElsewhere,  // something other than the typed text changed
};

struct BarSelection {
  int index = -1;       // the selected row, or -1
  bool chosen = false;  // the person chose it, or it was kept on a row that is not the first
  bool lost = false;    // the row that was selected is gone: nothing is selected until the person acts
  bool fresh = false;   // the text (or the scope) is new and has no rows yet: its first list with a row in it selects the first one, whatever else changed meanwhile
  bool operator==(const BarSelection&) const = default;
};

// One text for all that makes a row what it is and what Return does with it. Each part carries its length, so two lists of parts never give one text.
inline std::string BarRowIdentity(std::initializer_list<std::string_view> parts) {
  std::string out;
  for (const std::string_view part : parts) {
    out += std::to_string(part.size());
    out += ':';
    out += part;
  }
  return out;
}

// The address a search opens, without the statistics of the search box (gs_lcrp and aqs), which change while results arrive. Every other parameter stays: one of them can
// lead to another page for the same words.
inline std::string BarSearchAddress(std::string_view address) {
  const size_t hash = std::min(address.find('#'), address.size());
  const size_t question = address.find('?');
  if (question >= hash) return std::string(address);  // no parameters
  std::string out(address.substr(0, question));
  char before = '?';
  for (size_t at = question + 1; at < hash;) {
    const size_t end = std::min(address.find('&', at), hash);
    const std::string_view part = address.substr(at, end - at);
    const std::string_view name = part.substr(0, part.find('='));
    if (name != "gs_lcrp" && name != "aqs") {
      out += before;
      out += part;
      before = '&';
    }
    at = end + 1;
  }
  out += address.substr(hash);
  return out;
}

// The names of local/paths.toml in `content`, each with what it leads to now.
inline std::string BarNamedPlaces(std::string_view content, const config::CommandContext& places) {
  constexpr std::string_view kStart = "{path:";
  std::string out;
  for (size_t at = content.find(kStart); at != std::string_view::npos; at = content.find(kStart, at + 1)) {
    const std::string_view rest = content.substr(at + kStart.size());
    const std::string_view name = rest.substr(0, rest.find('}'));
    for (const auto& place : places.paths) {
      if (place.first == name) out += BarRowIdentity({name, place.second});
    }
  }
  return out;
}

// What running `entry` does, as one text: the entry without its names (a new title is no other command), where the places it names are, and the same of each entry its
// steps name.
inline std::string BarEntryRuns(const config::CommandEntry& entry, const std::vector<config::CommandEntry>& entries, const config::CommandContext& places) {
  const auto content = [&places](config::CommandEntry one) {
    one.title.clear();
    one.aliases.clear();
    const std::string text = config::ProviderCacheContent(one);
    return BarRowIdentity({text, BarNamedPlaces(text, places)});
  };
  std::string out = BarRowIdentity({content(entry)});
  for (const config::CommandStep& step : entry.steps) {
    if (step.kind != config::StepKind::kCommand) continue;
    for (const config::CommandEntry& named : entries) {
      if (named.id == step.command) out += BarRowIdentity({named.id, content(named)});
    }
  }
  return out;
}

// Where `row` is in `rows`, or -1. Two rows can be one command (in a group and in the list below it): the nearest to `from`.
inline int BarRowIn(const std::vector<std::string>& rows, std::string_view row, int from) {
  int found = -1;
  for (size_t i = 0; i < rows.size(); ++i) {
    const int at = static_cast<int>(i);
    if (rows[i] != row) continue;
    if (found < 0 || (at > from ? at - from : from - at) < from - found) found = at;
  }
  return found;
}

// The selection in `rows` (their identities, in order). `before` is the selection until now, in the list `shown`; `first` is the row a new text selects: 0, or -1 for
// none; `deleted` is the row the person deleted last, or empty.
inline BarSelection BarSelectionAfter(BarRefresh why, const BarSelection& before, const std::vector<std::string>& shown, const std::vector<std::string>& rows, int first,
                                      std::string_view deleted = {}) {
  if (before.fresh) return {.index = first, .fresh = rows.empty()};
  if (before.lost) return before;
  const size_t at = before.index < 0 ? shown.size() : static_cast<size_t>(before.index);
  const bool taken = at < shown.size() && !deleted.empty() && shown[at] == deleted && BarRowIn(rows, deleted, 0) < 0;  // the person took the selected row away
  if (why == BarRefresh::kResults && !before.chosen && !taken) return {.index = first, .fresh = rows.empty()};
  if (at >= shown.size()) return {};
  if (const int kept = BarRowIn(rows, shown[at], before.index); kept >= 0) return {.index = kept, .chosen = before.chosen || kept > 0};
  if (!taken) return {.lost = true};
  // The next one that is still there, else the one before it. An empty list is an ordinary empty list.
  if (rows.empty()) return {.fresh = true};
  for (size_t i = at + 1; i < shown.size(); ++i) {
    if (const int next = BarRowIn(rows, shown[i], before.index); next >= 0) return {.index = next, .chosen = true};
  }
  for (size_t i = at; i > 0; --i) {
    if (const int next = BarRowIn(rows, shown[i - 1], before.index); next >= 0) return {.index = next, .chosen = true};
  }
  return {.lost = true};
}

// `order` cut to `limit`. `kept`, the row that is to stay selected, takes the last place when it would not have one.
inline std::vector<size_t> BarOrderKeeping(std::vector<size_t> order, size_t limit, std::optional<size_t> kept) {
  if (order.size() > limit) order.resize(limit);
  if (!kept || limit == 0 || std::find(order.begin(), order.end(), *kept) != order.end()) return order;
  if (order.size() == limit) order.pop_back();
  order.push_back(*kept);
  return order;
}

// Where the pointer was last, on the screen. Pointing at a row chooses it, the selected one too, but only when the pointer moved: a list made again, or scrolled, under a
// still pointer chooses nothing.
class BarPointer {
 public:
  bool Moved(int x, int y) {
    const bool moved = !known_ || x != x_ || y != y_;
    known_ = true;
    x_ = x;
    y_ = y;
    return moved;
  }

 private:
  bool known_ = false;
  int x_ = 0;
  int y_ = 0;
};

}  // namespace crescent

#endif  // CRESCENT_COMMAND_BAR_SELECTION_H_
