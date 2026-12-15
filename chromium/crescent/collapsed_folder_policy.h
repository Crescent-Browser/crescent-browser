// Copyright 2026 Crescent Authors. MIT License.
// Which pins stay visible under a collapsed folder (as in Arc): the tab you
// were on and the tabs that were loaded when the folder closed, plus any of
// its tabs you select or load while it is closed. They stay listed, even
// once unloaded, until the folder is opened again. Pure policy, so it is
// unit-tested without views.
#pragma once
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace crescent {

struct FolderMember {
  int32_t tab = 0;      // Stable tab identity (TabInterface handle), not WebContents*.
  bool active = false;  // The window's selected tab.
  bool loaded = false;  // Has a live page (not a saved, unloaded pin).
};

class CollapsedFolderKeeper {
 public:
  CollapsedFolderKeeper();
  ~CollapsedFolderKeeper();

  // Called for each folder on every sidebar rebuild. `members` are the pins in
  // the folder and every folder below it. Returns the tabs to show while it is
  // collapsed (empty when it is open).
  std::set<int32_t> Update(const std::string& folder, bool collapsed, const std::vector<FolderMember>& members) {
    if (!collapsed) {
      kept_.erase(folder);
      return {};
    }
    auto& kept = kept_[folder];
    std::set<int32_t> present;
    for (const auto& member : members) {
      present.insert(member.tab);
      if (member.active || member.loaded) kept.insert(member.tab);
    }
    // A tab moved out of the folder, closed or deleted is no longer kept.
    std::erase_if(kept, [&](int32_t tab) { return !present.contains(tab); });
    return kept;
  }

  // Folders that no longer exist (deleted, or in another Space) are dropped.
  void Retain(const std::set<std::string>& folders) {
    std::erase_if(kept_, [&](const auto& entry) { return !folders.contains(entry.first); });
  }

  size_t TrackedFolders() const { return kept_.size(); }

 private:
  std::map<std::string, std::set<int32_t>> kept_;
};

inline CollapsedFolderKeeper::CollapsedFolderKeeper() = default;
inline CollapsedFolderKeeper::~CollapsedFolderKeeper() = default;

// One sidebar pass: every folder of the Space updates the tabs it keeps,
// including folders hidden under a collapsed parent, so reopening the parent
// shows them. `tree` maps a parent id ("" for top level) to its folders;
// `direct` maps a folder to its own pins. Returns each folder's kept tabs.
struct FolderNode {
  std::string id;
  bool collapsed = false;
};
using FolderTree = std::map<std::string, std::vector<FolderNode>>;
using FolderPinsById = std::map<std::string, std::vector<FolderMember>>;
using KeptTabs = std::map<std::string, std::set<int32_t>>;

inline KeptTabs UpdateKeptTabs(CollapsedFolderKeeper& keeper, const FolderTree& tree, const FolderPinsById& direct,
                               size_t max_depth) {
  KeptTabs kept;
  // Returns the folder's subtree members (its pins and every descendant's).
  auto visit = [&](auto& self, const FolderNode& node, size_t depth) -> std::vector<FolderMember> {
    std::vector<FolderMember> members;
    if (const auto it = direct.find(node.id); it != direct.end())
      members.insert(members.end(), it->second.begin(), it->second.end());
    if (depth < max_depth)
      if (const auto it = tree.find(node.id); it != tree.end())
        for (const auto& child : it->second) {
          auto below = self(self, child, depth + 1);
          members.insert(members.end(), below.begin(), below.end());
        }
    kept[node.id] = keeper.Update(node.id, node.collapsed, members);
    return members;
  };
  if (const auto top = tree.find(""); top != tree.end())
    for (const auto& node : top->second) visit(visit, node, 0);
  return kept;
}

}  // namespace crescent
