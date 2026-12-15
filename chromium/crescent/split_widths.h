// Copyright 2026 Crescent Authors. MIT License.
// Saved widths of splits of three or four pages. Dragging a divider (crescent/split_layout.h)
// changes the pages' shares of the row; a split of two keeps Chromium's own ratio, which Chromium
// saves with the session. For the larger ones the shares are kept in the Profile, by the pages'
// identities in order, so the same split comes back as it was left, also after a restart. A split
// with another page, or the pages in another order, is another split and starts even.
// Pure, tested in sidebar_policy_smoke; the Profile's store is read and written in folder_views.cc.
#pragma once

#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

#include "base/values.h"
#include "crescent/split_layout.h"

namespace tabs {
class TabInterface;
}
class BrowserWindowInterface;

namespace crescent {

inline constexpr char kSplitWidthsPref[] = "crescent.split_widths";
// The newest splits kept; an older one is forgotten.
inline constexpr size_t kMaxSavedSplitWidths = 64;
inline constexpr size_t kMaxSplitIdentityLength = 128;

// The key of a split: its pages' identities in order, joined. Empty (nothing to save) for fewer than
// three pages, more than four, or an identity that is empty or too long.
inline std::string SplitWidthsKey(const std::vector<std::string>& identities) {
  if (identities.size() < 3 || identities.size() > static_cast<size_t>(kMaxSplitPanes)) return std::string();
  std::string key;
  for (const std::string& identity : identities) {
    if (identity.empty() || identity.size() > kMaxSplitIdentityLength || identity.find('|') != std::string::npos)
      return std::string();
    if (!key.empty()) key += '|';
    key += identity;
  }
  return key;
}

// Shares that can be kept: `count` of them, each at least the smallest a divider drag allows
// (a little under, for rounding), adding up to one.
inline bool IsValidSplitWidths(const std::vector<double>& widths, size_t count) {
  if (widths.size() != count || count < 3 || count > static_cast<size_t>(kMaxSplitPanes)) return false;
  double total = 0;
  for (double share : widths) {
    if (!std::isfinite(share) || share < kMinPaneFraction * 0.9 || share > 1) return false;
    total += share;
  }
  return std::abs(total - 1.0) < 0.01;
}

// The saved shares of a split (normalized to add up to exactly one), or none.
inline std::vector<double> ReadSplitWidths(const base::DictValue& store, const std::string& key, size_t count) {
  std::vector<double> widths;
  const base::ListValue* entries = store.FindList("entries");
  if (key.empty() || !entries) return widths;
  for (const base::Value& value : *entries) {
    const base::DictValue* entry = value.GetIfDict();
    const std::string* entry_key = entry ? entry->FindString("key") : nullptr;
    const base::ListValue* list = entry ? entry->FindList("widths") : nullptr;
    if (!entry_key || *entry_key != key || !list) continue;
    for (const base::Value& share : *list) {
      if (!share.is_double() && !share.is_int()) return {};
      widths.push_back(share.GetDouble());
    }
    if (!IsValidSplitWidths(widths, count)) return {};
    double total = 0;
    for (double share : widths) total += share;
    for (double& share : widths) share /= total;
    return widths;
  }
  return widths;
}

// Keeps a split's shares as the newest entry (an earlier one of the same split is replaced, the oldest past
// kMaxSavedSplitWidths forgotten). False, and nothing written, for a key or shares that can't be kept.
inline bool WriteSplitWidths(base::DictValue& store, const std::string& key, const std::vector<double>& widths) {
  if (key.empty() || !IsValidSplitWidths(widths, widths.size())) return false;
  base::ListValue kept;
  if (const base::ListValue* entries = store.FindList("entries")) {
    for (const base::Value& value : *entries) {
      const base::DictValue* entry = value.GetIfDict();
      const std::string* entry_key = entry ? entry->FindString("key") : nullptr;
      if (entry_key && *entry_key != key) kept.Append(value.Clone());
    }
  }
  base::ListValue list;
  for (double share : widths) list.Append(share);
  kept.Append(base::DictValue().Set("key", key).Set("widths", std::move(list)));
  while (kept.size() > kMaxSavedSplitWidths) kept.erase(kept.begin());
  store.Set("entries", std::move(kept));
  return true;
}

// The Profile's saved shares for the split of these pages in order, or none (a private window keeps none).
std::vector<double> SavedSplitWidths(BrowserWindowInterface* browser, const std::vector<tabs::TabInterface*>& panes);
// Keeps them after a divider drag ends.
void SaveSplitWidths(BrowserWindowInterface* browser, const std::vector<tabs::TabInterface*>& panes,
                     const std::vector<double>& widths);

}  // namespace crescent
