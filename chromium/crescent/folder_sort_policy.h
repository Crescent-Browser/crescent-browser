// Copyright 2026 Crescent Authors. MIT License.
// A sort rule for one folder (docs/implementation-status.md, "Sort a folder"):
// the folder's menu offers Manual (the order you dragged), Name, Website,
// Recently opened and Newest or Oldest added. A rule changes what the sidebar
// shows, never the order underneath, so choosing Manual brings your own order
// back. A folder holds tabs and subfolders; with "Folders Above Tabs" (the
// default) the subfolders come first in their own order. Pure, tested in
// sidebar_policy_smoke.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/i18n/case_conversion.h"
#include "base/values.h"

namespace crescent {

// Stored in a folder's record (crescent.sidebar_folders): both are optional.
inline constexpr char kFolderSortKey[] = "sort";
inline constexpr char kFolderFoldersFirstKey[] = "folders_first";

enum class FolderSort { kManual, kNameAsc, kNameDesc, kSite, kRecent, kNewest, kOldest };

inline constexpr std::array<FolderSort, 7> kFolderSorts = {FolderSort::kManual, FolderSort::kNameAsc, FolderSort::kNameDesc,
                                                             FolderSort::kSite,   FolderSort::kRecent,  FolderSort::kNewest,
                                                             FolderSort::kOldest};

inline const char* FolderSortId(FolderSort sort) {
  switch (sort) {
    case FolderSort::kManual: return "manual";
    case FolderSort::kNameAsc: return "name_asc";
    case FolderSort::kNameDesc: return "name_desc";
    case FolderSort::kSite: return "site";
    case FolderSort::kRecent: return "recent";
    case FolderSort::kNewest: return "newest";
    case FolderSort::kOldest: return "oldest";
  }
  return "manual";
}

inline std::optional<FolderSort> ParseFolderSort(std::string_view id) {
  for (const FolderSort sort : kFolderSorts)
    if (id == FolderSortId(sort)) return sort;
  return std::nullopt;
}

inline std::u16string FolderSortLabel(FolderSort sort) {
  switch (sort) {
    case FolderSort::kManual: return u"Manual (my order)";
    case FolderSort::kNameAsc: return u"Name, A → Z";
    case FolderSort::kNameDesc: return u"Name, Z → A";
    case FolderSort::kSite: return u"Website, A → Z";
    case FolderSort::kRecent: return u"Recently opened";
    case FolderSort::kNewest: return u"Newest added first";
    case FolderSort::kOldest: return u"Oldest added first";
  }
  return {};
}

// Whether a folder record's sort fields are well formed (a missing field is).
inline bool IsValidFolderSortFields(const base::DictValue& folder) {
  if (const auto* sort = folder.Find(kFolderSortKey))
    if (!sort->is_string() || !ParseFolderSort(sort->GetString())) return false;
  if (const auto* first = folder.Find(kFolderFoldersFirstKey))
    if (!first->is_bool()) return false;
  return true;
}

inline FolderSort ReadFolderSort(const base::DictValue& folder) {
  if (const auto* sort = folder.FindString(kFolderSortKey))
    if (const auto parsed = ParseFolderSort(*sort)) return *parsed;
  return FolderSort::kManual;
}

inline bool ReadFoldersFirst(const base::DictValue& folder) { return folder.FindBool(kFolderFoldersFirstKey).value_or(true); }

// Manual is the default, so it is stored as nothing.
inline void WriteFolderSort(base::DictValue& folder, FolderSort sort) {
  if (sort == FolderSort::kManual) folder.Remove(kFolderSortKey);
  else folder.Set(kFolderSortKey, FolderSortId(sort));
}

inline void WriteFoldersFirst(base::DictValue& folder, bool first) {
  if (first) folder.Remove(kFolderFoldersFirstKey);  // The default.
  else folder.Set(kFolderFoldersFirstKey, false);
}

// With "Folders Above Tabs" off, a subfolder sorts in among the tabs for the
// rules that give it a place: by its name, or by its most recently opened tab.
// Website and added dates are not a folder's, so it stays on top for those.
inline bool FoldersCanMix(FolderSort sort) {
  return sort == FolderSort::kNameAsc || sort == FolderSort::kNameDesc || sort == FolderSort::kRecent;
}

// What a rule looks at, for one row (a tab, or a split view's first pane) or
// one subfolder, listed in the folder's manual order.
struct SortItem {
  bool folder = false;
  size_t index = 0;  // Into the caller's pins or folders (as OutlineItem).
  std::u16string name;
  std::string site;        // The page's site (a tab); empty for a subfolder.
  int64_t opened_ms = 0;   // When it was last in front; 0 never. A subfolder: its newest tab.
  int64_t added_ms = 0;    // When it joined the folder; 0 unknown.
};

struct SortedItem {
  bool folder = false;
  size_t index = 0;
  bool operator==(const SortedItem&) const = default;
};

// "Tab 2" before "Tab 10": digit runs compare as numbers, the rest folded.
inline bool NaturalLess(std::u16string_view a, std::u16string_view b) {
  const std::u16string x = base::i18n::FoldCase(a), y = base::i18n::FoldCase(b);
  size_t i = 0, j = 0;
  while (i < x.size() && j < y.size()) {
    const bool dx = x[i] >= u'0' && x[i] <= u'9', dy = y[j] >= u'0' && y[j] <= u'9';
    if (dx && dy) {
      size_t ei = i, ej = j;
      while (ei < x.size() && x[ei] >= u'0' && x[ei] <= u'9') ++ei;
      while (ej < y.size() && y[ej] >= u'0' && y[ej] <= u'9') ++ej;
      size_t si = i, sj = j;
      while (si + 1 < ei && x[si] == u'0') ++si;  // leading zeros
      while (sj + 1 < ej && y[sj] == u'0') ++sj;
      if (ei - si != ej - sj) return ei - si < ej - sj;
      for (size_t k = 0; k < ei - si; ++k)
        if (x[si + k] != y[sj + k]) return x[si + k] < y[sj + k];
      i = ei;
      j = ej;
      continue;
    }
    if (x[i] != y[j]) return x[i] < y[j];
    ++i;
    ++j;
  }
  return (x.size() - i) < (y.size() - j);
}

// `items` in manual order, back in the order the rule shows. Equal items keep
// their manual order. Manual returns it as it is.
inline std::vector<SortedItem> SortFolderItems(const std::vector<SortItem>& items, FolderSort sort, bool folders_first) {
  std::vector<SortedItem> out;
  out.reserve(items.size());
  if (sort == FolderSort::kManual) {
    for (const SortItem& item : items) out.push_back({item.folder, item.index});
    return out;
  }
  const bool mix = !folders_first && FoldersCanMix(sort);
  std::vector<const SortItem*> rows;
  for (const SortItem& item : items) rows.push_back(&item);
  if (!mix) {
    // Subfolders first, in their own order; then the tabs by the rule.
    std::stable_partition(rows.begin(), rows.end(), [](const SortItem* item) { return item->folder; });
  }
  const auto begin = mix ? rows.begin() : std::find_if(rows.begin(), rows.end(), [](const SortItem* item) { return !item->folder; });
  const auto less = [sort](const SortItem* a, const SortItem* b) {
    switch (sort) {
      case FolderSort::kNameAsc: return NaturalLess(a->name, b->name);
      case FolderSort::kNameDesc: return NaturalLess(b->name, a->name);
      case FolderSort::kSite: {
        // A page without a site goes last.
        if (a->site.empty() != b->site.empty()) return !a->site.empty();
        if (a->site != b->site) return a->site < b->site;
        return NaturalLess(a->name, b->name);
      }
      case FolderSort::kRecent: {
        if ((a->opened_ms == 0) != (b->opened_ms == 0)) return a->opened_ms != 0;  // Never opened: last.
        return a->opened_ms > b->opened_ms;
      }
      case FolderSort::kNewest:
      case FolderSort::kOldest: {
        if ((a->added_ms == 0) != (b->added_ms == 0)) return a->added_ms != 0;  // Undated: after the dated.
        return sort == FolderSort::kNewest ? a->added_ms > b->added_ms : a->added_ms < b->added_ms;
      }
      case FolderSort::kManual: break;
    }
    return false;
  };
  std::stable_sort(begin, rows.end(), less);
  for (const SortItem* item : rows) out.push_back({item->folder, item->index});
  return out;
}

// Whether the rows may be dragged into a new order inside the folder: not
// while a rule decides the order.
inline bool CanReorderWithin(FolderSort sort) { return sort == FolderSort::kManual; }

}  // namespace crescent
