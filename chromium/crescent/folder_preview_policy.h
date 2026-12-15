// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include "crescent/folder_registry.h"
#include <vector>
#include "base/i18n/case_conversion.h"
#include "base/strings/string_util.h"
namespace crescent {
// Validate before indexing: corrupted cycles or cross-Space parents fail closed.
inline std::set<std::string> PreviewFolderIDs(const base::DictValue& folders,
    const base::DictValue& spaces, std::string_view root, std::string_view space) {
  if (!IsFolderInSpace(folders, spaces, root, space)) return {};
  const auto children = IndexSidebarFolderChildren(folders, space);
  std::set<std::string> result{std::string(root)};
  std::vector<std::string> queue{std::string(root)};
  for (size_t n = 0; n < queue.size(); ++n) {
    const auto it = children.find(queue[n]);
    if (it == children.end()) continue;
    for (const auto* child : it->second) {
      const auto& id = *child->FindString("id");
      if (result.insert(id).second) queue.push_back(id);
    }
  }
  return result;
}
// A preview's line: a pin's name, or the names of a pinned split view's pages,
// which are one item there.
inline std::u16string FolderPreviewLine(const std::vector<std::u16string>& names) {
  return base::JoinString(names, u" | ");
}
inline bool FolderPreviewMatches(std::u16string_view title,
    std::u16string_view url, std::u16string_view query) {
  const auto folded = base::i18n::FoldCase(query);
  return folded.empty() || base::i18n::FoldCase(title).find(folded) != std::u16string::npos ||
      base::i18n::FoldCase(url).find(folded) != std::u16string::npos;
}
}  // namespace crescent
