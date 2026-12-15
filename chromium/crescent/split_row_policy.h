// Copyright 2026 Crescent Authors. MIT License.
// A split view as one result or one row, in Arc's way (the sidebar's pinned split, the Cmd+T bar's "Switch to Split
// View"): each page's icon and short title, the titles joined by a thin "|". Pure; tested in sidebar_policy_smoke
// (SPLIT_ROW_TEXT_PASS). The row's look is in imported_pages_view.cc and command_bar.cc; a live pinned split's row is
// FolderSplitRow (folder_views.cc, crescent/split_row.h), which draws the same divider.
#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "crescent/split_layout.h"

namespace crescent {

// The divider between two pages' titles in a row's text (what a screen reader reads, a tooltip, a search): the same bar
// the row draws as a thin line.
inline constexpr char16_t kSplitTitleDivider[] = u" | ";
inline constexpr char16_t kSwitchToSplitHint[] = u"Switch to Split View";

// The pages' titles as one line, in the split's order: an empty title is left out, so "A |" never shows; none at all
// gives `fallback` (the pages' host, say).
inline std::u16string JoinSplitTitles(const std::vector<std::u16string>& titles, std::u16string_view fallback = {}) {
  std::u16string out;
  for (const std::u16string& title : titles) {
    if (title.empty()) continue;
    if (!out.empty()) out += kSplitTitleDivider;
    out += title;
  }
  return out.empty() ? std::u16string(fallback) : out;
}

// How a stored split view opens when Chromium can make only some of it: its openable pages (in their order, up to
// kMaxSplitPanes) as one split view, and every other page as an ordinary tab next to it. No page is ever left out.
// `openable[i]`: page i has an address a tab can open.
struct SplitOpenPlan {
  std::vector<size_t> split;  // the pages that join the split view (two at least, or none)
  std::vector<size_t> tabs;   // the pages that open as tabs beside it
  std::vector<size_t> lost;   // pages that cannot open at all (no usable address); the row says so
};
inline SplitOpenPlan PlanSplitOpen(const std::vector<bool>& openable, size_t max_panes = static_cast<size_t>(kMaxSplitPanes)) {
  SplitOpenPlan plan;
  for (size_t i = 0; i < openable.size(); ++i) {
    if (!openable[i]) {
      plan.lost.push_back(i);
    } else if (plan.split.size() < max_panes) {
      plan.split.push_back(i);
    } else {
      plan.tabs.push_back(i);
    }
  }
  // One page alone is no split view: it is a tab.
  if (plan.split.size() == 1) {
    plan.tabs.insert(plan.tabs.begin(), plan.split.front());
    plan.split.clear();
  }
  return plan;
}

// ----------------------------------------------------------- the Cmd+T bar --

// One open tab as the bar's search sees it.
struct BarTabCandidate {
  int tab = 0;        // its place in the window's strip
  int split = -1;     // the split view it is a page of; -1: not in one
  int score = 0;      // how well it matches what was typed (0: not at all)
  bool excluded = false;  // the page the bar was opened over, or a page of the split view it was opened over
};

// The bar's results: a split view is one result however many of its pages match, scored by the best of them, and a
// page of it never also appears alone. Where a page of a split view is excluded (the window shows that split view) the
// whole split view is. Results keep the order the first of their pages came in.
inline std::vector<BarTabCandidate> GroupBarTabs(const std::vector<BarTabCandidate>& tabs) {
  std::vector<int> shown_splits;
  for (const BarTabCandidate& tab : tabs)
    if (tab.split >= 0 && tab.excluded) shown_splits.push_back(tab.split);
  std::vector<BarTabCandidate> out;
  for (const BarTabCandidate& tab : tabs) {
    if (tab.excluded) continue;
    if (tab.split < 0) {
      out.push_back(tab);
      continue;
    }
    if (std::ranges::find(shown_splits, tab.split) != shown_splits.end()) continue;
    const auto same = std::ranges::find_if(out, [&](const BarTabCandidate& other) { return other.split == tab.split; });
    if (same == out.end()) {
      out.push_back(tab);
    } else {
      same->score = std::max(same->score, tab.score);
    }
  }
  return out;
}

}  // namespace crescent
