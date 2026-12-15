// Copyright 2026 Crescent Authors. MIT License.
// Reopen Closed Tab on a split view that is partly open ("Rejoin as it was"):
// the pages it brings back join the open ones into the split view they were in,
// in its order. Where the open pages can no longer take them (one is in another
// split view, another window, another Space or the pins, or two of them stand
// apart), the pages brought back are a split view of their own, or, alone, a
// tab. Each page that closes keeps the pages its split view had then
// (crescent/archive_keys.h kSplitPagesKey). Pure; tested in sidebar_policy_smoke
// (SPLIT_REJOIN_PASS); the browser's side is in archive_views.cc.
#pragma once

#include <algorithm>
#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/uuid.h"
#include "crescent/split_layout.h"

namespace crescent {

// Two to four different, well-formed identities.
inline bool AreSplitPages(const std::vector<std::string>& pages) {
  if (pages.size() < 2 || pages.size() > static_cast<size_t>(kMaxSplitPanes)) return false;
  std::set<std::string> seen;
  return std::ranges::all_of(pages, [&seen](const std::string& page) {
    return base::Uuid::ParseLowercase(page).is_valid() && seen.insert(page).second;
  });
}
// A split view's pages as one value, their identities in the split view's order;
// empty for what is no split view. And back.
inline std::string WriteSplitPages(const std::vector<std::string>& pages) {
  return AreSplitPages(pages) ? base::JoinString(pages, "|") : std::string();
}
inline std::vector<std::string> ReadSplitPages(std::string_view value) {
  if (value.size() > 40 * static_cast<size_t>(kMaxSplitPanes)) return {};
  std::vector<std::string> pages =
      base::SplitString(value, "|", base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL);
  return AreSplitPages(pages) ? pages : std::vector<std::string>();
}

// A split view's layout as one value: "stacked" or "side", and the share of its first page. And back; nothing for
// a value that is no layout.
struct SplitLayoutMark {
  bool stacked = false;
  double ratio = 0.5;
  bool operator==(const SplitLayoutMark&) const = default;
};
inline std::string WriteSplitLayout(const SplitLayoutMark& layout) {
  if (!(layout.ratio > 0.0 && layout.ratio < 1.0)) return std::string();
  return std::string(layout.stacked ? "stacked:" : "side:") + base::NumberToString(layout.ratio);
}
inline std::optional<SplitLayoutMark> ReadSplitLayout(std::string_view value) {
  if (value.size() > 40) return std::nullopt;
  SplitLayoutMark layout;
  if (value.starts_with("stacked:")) layout.stacked = true;
  else if (!value.starts_with("side:")) return std::nullopt;
  const std::string_view number = value.substr(value.find(':') + 1);
  double ratio = 0;
  if (!base::StringToDouble(number, &ratio) || !(ratio > 0.0 && ratio < 1.0)) return std::nullopt;
  layout.ratio = ratio;
  return layout;
}

// The split view the pages of a closed record were in: the longest list one of
// them kept that has every page of the record, else the record's own pages. Empty
// when that is no split view.
inline std::vector<std::string> SplitLineup(const std::vector<std::string>& record,
                                            const std::vector<std::vector<std::string>>& kept) {
  std::vector<std::string> lineup = record;
  size_t longest = 0;
  for (const auto& list : kept) {
    if (list.size() <= longest) continue;
    if (std::ranges::all_of(record, [&list](const std::string& page) {
          return std::ranges::find(list, page) != list.end();
        })) {
      lineup = list;
      longest = list.size();
    }
  }
  return AreSplitPages(lineup) ? lineup : std::vector<std::string>();
}

// One open page of the lineup, as the window that reopens sees it.
struct RejoinOpenPage {
  // In that window, in the Space it shows, and not among the pins.
  bool here = false;
  // Its split view, empty for none, and how many pages that has.
  std::string split;
  size_t split_size = 0;
};
enum class RejoinAnswer {
  kNone,      // Nothing of the split view is open: the record comes back as it is.
  kJoin,      // The pages brought back join the open ones.
  kOwnSplit,  // The open ones cannot take them: those brought back keep to themselves.
};
// `open`: every open page of the lineup. They can take the others when all are
// here and either one stands alone, or all are one split view with no other page.
inline RejoinAnswer RejoinAnswerFor(const std::vector<RejoinOpenPage>& open) {
  if (open.empty()) return RejoinAnswer::kNone;
  const std::string& split = open.front().split;
  for (const RejoinOpenPage& page : open) {
    if (!page.here || page.split != split) return RejoinAnswer::kOwnSplit;
    if (split.empty() ? open.size() != 1 : page.split_size != open.size()) return RejoinAnswer::kOwnSplit;
  }
  return RejoinAnswer::kJoin;
}

// The order of the split view made again: the open pages as they stand now, each
// page brought back after the nearest one that came before it in the split view,
// and first of all when none did. With nothing open, the split view's own order.
inline std::vector<std::string> RejoinedOrder(std::vector<std::string> open,
                                              const std::vector<std::string>& lineup,
                                              const std::set<std::string>& back) {
  for (size_t i = 0; i < lineup.size(); ++i) {
    if (!back.contains(lineup[i]) || std::ranges::find(open, lineup[i]) != open.end()) continue;
    auto at = open.begin();
    for (size_t before = i; before-- > 0;) {
      if (const auto found = std::ranges::find(open, lineup[before]); found != open.end()) {
        at = found + 1;
        break;
      }
    }
    open.insert(at, lineup[i]);
  }
  return open;
}

// The share of the first page of a split view of two made again, given the share
// the first of the same two had: the other way round when they changed places.
inline double RejoinedRatio(const std::vector<std::string>& order, const std::vector<std::string>& lineup,
                            double ratio) {
  if (order.size() != 2 || lineup.size() != 2) return 0.5;
  return order[0] == lineup[1] && order[1] == lineup[0] ? 1.0 - ratio : ratio;
}

}  // namespace crescent
