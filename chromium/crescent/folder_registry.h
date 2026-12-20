// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include "crescent/workspace_registry.h"
#include "crescent/sidebar_outline.h"
#include "crescent/folder_sort_policy.h"
#include "components/prefs/pref_service.h"
#include <map>
#include <algorithm>
namespace crescent {
inline constexpr char kSidebarFoldersPref[] = "crescent.sidebar_folders";
inline constexpr char kLocalWelcomeFolderKey[] = "local_welcome";
inline constexpr size_t kMaxSidebarFolders = 2048;
inline constexpr size_t kMaxSidebarFolderDepth = 32;
using SidebarFolderIndex = std::map<std::string, const base::DictValue*>;
inline SidebarFolderIndex IndexSidebarFolders(const base::DictValue& data) {
  SidebarFolderIndex index;
  if (const auto* folders = data.FindList("folders")) for (const auto& value : *folders)
    if (const auto* record = value.GetIfDict(); record && record->FindString("id"))
      index.emplace(*record->FindString("id"), record);
  return index;
}
using SidebarFolderChildren = std::map<std::string, std::vector<const base::DictValue*>>;
// Built once from validated data per render; traversal visits each folder once.
inline SidebarFolderChildren IndexSidebarFolderChildren(const base::DictValue& data, std::string_view space) {
  SidebarFolderChildren children;
  if (const auto* folders = data.FindList("folders")) for (const auto& value : *folders) {
    const auto& record = value.GetDict();
    if (*record.FindString("space_id") == space) children[*record.FindString("parent_id")].push_back(&record);
  }
  return children;
}
// Snapshot from validated data. Collapsed folders still own their pins, which
// must not leak back into the native tab list. Rebuild once per sidebar pass.
inline std::set<std::string> IndexSidebarFolderIDs(const base::DictValue& data,
                                                std::string_view space) {
  std::set<std::string> ids;
  if (const auto* folders = data.FindList("folders")) for (const auto& value : *folders) {
    const auto& record = value.GetDict();
    if (*record.FindString("space_id") == space) ids.insert(*record.FindString("id"));
  }
  return ids;
}
inline std::u16string SidebarFolderPath(const SidebarFolderIndex& index, std::string_view id) {
  std::u16string path;
  std::string current(id);
  for (size_t depth = 0; !current.empty() && depth <= kMaxSidebarFolderDepth; ++depth) {
    auto it = index.find(current);
    if (it == index.end() || !it->second->FindString("name") || !it->second->FindString("parent_id")) return {};
    path = base::UTF8ToUTF16(*it->second->FindString("name")) + (path.empty() ? u"" : u" / " + path);
    current = *it->second->FindString("parent_id");
  }
  return current.empty() ? path : std::u16string();
}
inline const base::DictValue* FindSidebarFolder(const base::DictValue& data, std::string_view id) {
  const auto* folders = data.FindList("folders");
  if (!folders) return nullptr;
  for (const auto& value : *folders) {
    const auto* folder = value.GetIfDict();
    if (folder && folder->FindString("id") && *folder->FindString("id") == id) return folder;
  }
  return nullptr;
}
inline bool IsValidSidebarFolders(const base::DictValue& data, const base::DictValue& spaces) {
  if (data.empty()) return true;
  if (data.FindInt("version") != 1) return false;
  const auto* folders = data.FindList("folders");
  if (!folders || folders->size() > kMaxSidebarFolders) return false;
  std::set<std::string> ids;
  for (const auto& value : *folders) {
    const auto* record = value.GetIfDict();
    if (!record) return false;
    const auto* id = record->FindString("id");
    const auto* name = record->FindString("name");
    const auto* space = record->FindString("space_id");
    const auto* parent = record->FindString("parent_id");
    if (!id || !base::Uuid::ParseLowercase(*id).is_valid() || !ids.insert(*id).second ||
        !name || !base::IsStringUTF8(*name) || !space || !HasSpaceID(spaces, *space) || !parent || (!parent->empty() && !base::Uuid::ParseLowercase(*parent).is_valid())) return false;
    if (const auto* collapsed = record->Find("collapsed"); collapsed && !collapsed->is_bool()) return false;
    if (!IsValidOutlinePlacement(*record) || !IsValidFolderSortFields(*record)) return false;
    const auto normalized = NormalizeSpaceName(base::UTF8ToUTF16(*name));
    if (!normalized || base::UTF16ToUTF8(*normalized) != *name) return false;
  }
  const auto index = IndexSidebarFolders(data);
  for (const auto& [id, record] : index) {
    std::set<std::string> seen{id};
    const auto space = *record->FindString("space_id");
    std::string parent = *record->FindString("parent_id");
    size_t depth = 0;
    while (!parent.empty()) {
      if (++depth > kMaxSidebarFolderDepth || !seen.insert(parent).second) return false;
      auto it = index.find(parent);
      if (it == index.end() || *it->second->FindString("space_id") != space) return false;
      parent = *it->second->FindString("parent_id");
    }
  }
  return true;
}
inline bool HasWritableSidebarFolders(PrefService* prefs) {
  const auto* pref = prefs->FindPreference(kSidebarFoldersPref);
  if (!pref || !pref->IsUserModifiable()) return false;
  const auto* effective = pref->GetValue();
  if (pref->HasUserSetting() && (effective == prefs->GetDefaultPrefValue(kSidebarFoldersPref) ||
      effective == pref->GetRecommendedValue())) return false;
  return effective->is_dict() && IsValidSidebarFolders(effective->GetDict(), prefs->GetDict(kWorkspaceRegistryPref));
}
// Writes a changed copy of the Profile's folders, made with the functions below, back to the Profile: what New Folder, Move Folder, a folder dropped in the
// sidebar and the control channel do. The caller then shows it (RefreshSpaces).
inline void CommitSidebarFolders(PrefService* prefs, base::DictValue folders) { prefs->SetDict(kSidebarFoldersPref, std::move(folders)); }
// The title of its feed that a Live Folder was named after. It is a page's text: while the folder is still called that, the control channel shows the name only
// to a caller with tabs.read (native/core/control/listing.h). A rename needs no other step, since the name no longer matches.
inline constexpr char kNameFromFeedKey[] = "name_from_feed";
inline bool IsSidebarFolderNameFromFeed(const base::DictValue& folder) {
  const std::string* name = folder.FindString("name");
  const std::string* from_feed = folder.FindString(kNameFromFeedKey);
  return name && from_feed && *name == *from_feed;
}
// Records that the folder is called what its feed's title is, when it is: `title` is the feed's, in the form a folder name has.
inline void NoteSidebarFolderNameFromFeed(base::DictValue& data, std::string_view id, std::string_view title) {
  auto* folders = data.FindList("folders");
  if (!folders) return;
  for (auto& value : *folders) {
    base::DictValue& folder = value.GetDict();
    const std::string* found = folder.FindString("id");
    const std::string* name = folder.FindString("name");
    if (found && *found == id && name && *name == title) folder.Set(kNameFromFeedKey, title);
  }
}
// The record of a folder that arrives from another device (a phone's, or the Hub's at linking). Whether a folder is open is this computer's own and is not part of what sync carries, so it
// starts shut, as an import's folders do, rather than a second computer opening with every folder spread out. A folder the person makes here (CreateSidebarFolder) starts open, written as such. A record
// with no saved state reads as shut (IsSidebarFolderCollapsed), so a folder an earlier build made without the key is shut too. Renaming,
// moving or placing a folder afterwards never changes the value.
inline base::DictValue NewSyncedSidebarFolder(std::string_view id, std::string_view name, std::string_view space_id,
    std::string_view parent_id) {
  base::DictValue folder;
  folder.Set("id", id);
  folder.Set("name", name);
  folder.Set("space_id", space_id);
  folder.Set("parent_id", parent_id);
  folder.Set("collapsed", true);
  return folder;
}
// The same, for a folder that may be here already (a link write that is run again after its first try was saved): one this
// computer has keeps the open or shut it has (a record with no key is shut, as IsSidebarFolderCollapsed below reads it); only a new
// one starts shut.
inline base::DictValue NewSyncedSidebarFolderKeeping(const base::DictValue& existing, std::string_view id, std::string_view name,
    std::string_view space_id, std::string_view parent_id) {
  base::DictValue folder = NewSyncedSidebarFolder(id, name, space_id, parent_id);
  if (const base::DictValue* here = FindSidebarFolder(existing, id)) {
    folder.Set("collapsed", here->FindBool("collapsed").value_or(true));
    if (const std::string* from_feed = here->FindString(kNameFromFeedKey)) folder.Set(kNameFromFeedKey, *from_feed);
  }
  return folder;
}
inline std::optional<std::string> CreateSidebarFolder(base::DictValue& data, const base::DictValue& spaces,
    std::string_view space_id, std::u16string_view name, bool local_welcome = false) {
  const auto normalized = NormalizeSpaceName(name);
  if (!normalized || !HasSpaceID(spaces, space_id) || !IsValidSidebarFolders(data, spaces)) return std::nullopt;
  auto draft = data.Clone();
  if (draft.empty()) { draft.Set("version", 1); draft.Set("folders", base::ListValue()); }
  if (draft.FindList("folders")->size() >= kMaxSidebarFolders) return std::nullopt;
  auto folder = NewSpaceRecord(*normalized);
  const std::string id = *folder.FindString("id");
  folder.Set("space_id", space_id);
  folder.Set("parent_id", "");
  // A folder the person makes opens: a folder with no saved state is shut (IsSidebarFolderCollapsed).
  folder.Set("collapsed", false);
  if (local_welcome) folder.Set(kLocalWelcomeFolderKey, true);
  draft.FindList("folders")->Append(std::move(folder));
  if (!IsValidSidebarFolders(draft, spaces)) return std::nullopt;
  data = std::move(draft);
  return id;
}
inline std::vector<std::pair<std::string, std::u16string>> SidebarFolderParentChoices(
    const base::DictValue& data, const base::DictValue& spaces, std::string_view id) {
  std::vector<std::pair<std::string, std::u16string>> choices;
  if (!IsValidSidebarFolders(data, spaces)) return choices;
  const auto index = IndexSidebarFolders(data);
  const auto source = index.find(std::string(id));
  if (source == index.end()) return choices;
  const auto& source_space = *source->second->FindString("space_id");
  const auto& old_parent = *source->second->FindString("parent_id");
  size_t height = 0;
  std::map<std::string, size_t> depths;
  std::set<std::string> descendants;
  for (const auto& [key, record] : index) {
    if (*record->FindString("space_id") != source_space) continue;
    size_t depth = 0;
    std::string current(key);
    while (!current.empty()) {
      if (current == id) { descendants.insert(key); height = std::max(height, depth); }
      current = *index.at(current)->FindString("parent_id");
      if (!current.empty()) ++depth;
    }
    depths[key] = depth;
  }
  if (!old_parent.empty()) choices.emplace_back("", u"Top level");
  // Stable preference order; names/path labels never determine identity.
  if (const auto* folders = data.FindList("folders")) for (const auto& value : *folders) {
    const auto& record = value.GetDict();
    const auto& key = *record.FindString("id");
    if (*record.FindString("space_id") == source_space && key != old_parent &&
        !descendants.contains(key) && depths.at(key) + 1 + height <= kMaxSidebarFolderDepth)
      choices.emplace_back(key, SidebarFolderPath(index, key));
  }
  return choices;
}
inline bool MoveSidebarFolder(base::DictValue& data, const base::DictValue& spaces,
    std::string_view id, std::string_view parent) {
  const auto choices = SidebarFolderParentChoices(data, spaces, id);
  if (std::ranges::none_of(choices, [parent](const auto& choice) { return choice.first == parent; })) return false;
  auto draft = data.Clone();
  for (auto& value : *draft.FindList("folders"))
    if (*value.GetDict().FindString("id") == id) {
      value.GetDict().Set("parent_id", parent);
      // Its place was among the old list's pins (sidebar_outline.h).
      WriteOutlinePlacement(value.GetDict(), {});
    }
  if (!IsValidSidebarFolders(draft, spaces)) return false;
  data = std::move(draft);
  return true;
}
// A folder with no saved open or shut state (made by an earlier build, which wrote none) is shut, as the folders that arrive by sync are.
inline bool IsSidebarFolderCollapsed(const base::DictValue& folder) {
  return folder.FindBool("collapsed").value_or(true);
}
inline bool SetSidebarFolderCollapsed(base::DictValue& data, const base::DictValue& spaces,
    std::string_view id, bool collapsed) {
  if (!IsValidSidebarFolders(data, spaces) || !FindSidebarFolder(data, id)) return false;
  auto draft = data.Clone();
  for (auto& value : *draft.FindList("folders"))
    if (*value.GetDict().FindString("id") == id) value.GetDict().Set("collapsed", collapsed);
  data = std::move(draft);
  return true;
}
// Reveal a Library-selected nested folder without changing unrelated folders.
inline bool ExpandSidebarFolderPath(base::DictValue& data,const base::DictValue& spaces,
                                    std::string_view id) {
  if (!IsValidSidebarFolders(data, spaces) || !FindSidebarFolder(data,id)) return false;
  std::set<std::string> path;
  std::string current(id);
  while (!current.empty()) {
    path.insert(current);
    current=*FindSidebarFolder(data,current)->FindString("parent_id");
  }
  for(auto& item:*data.FindList("folders")) {
    auto& folder=item.GetDict();
    if(path.contains(*folder.FindString("id"))) folder.Set("collapsed",false);
  }
  return true;
}
inline bool RenameSidebarFolder(base::DictValue& data, const base::DictValue& spaces,
    std::string_view id, std::u16string_view name) {
  const auto normalized = NormalizeSpaceName(name);
  if (!normalized || !IsValidSidebarFolders(data, spaces) || !FindSidebarFolder(data, id)) return false;
  auto draft = data.Clone();
  for (auto& value : *draft.FindList("folders"))
    if (*value.GetDict().FindString("id") == id) value.GetDict().Set("name", base::UTF16ToUTF8(*normalized));
  if (!IsValidSidebarFolders(draft, spaces)) return false;
  data = std::move(draft);
  return true;
}
// Removes a folder and every folder inside it. Returns the removed ids, or
// nullopt when the folder is unknown or the data is invalid.
inline std::optional<std::set<std::string>> DeleteSidebarFolder(base::DictValue& data,
    const base::DictValue& spaces, std::string_view id) {
  if (!IsValidSidebarFolders(data, spaces) || !FindSidebarFolder(data, id)) return std::nullopt;
  std::set<std::string> removed{std::string(id)};
  // Children follow their parents in any order; repeat until no new id joins.
  for (bool grew = true; grew;) {
    grew = false;
    for (const auto& value : *data.FindList("folders")) {
      const auto& record = value.GetDict();
      if (removed.contains(*record.FindString("parent_id")) && removed.insert(*record.FindString("id")).second)
        grew = true;
    }
  }
  auto draft = data.Clone();
  draft.FindList("folders")->EraseIf([&](const base::Value& value) {
    return removed.contains(*value.GetDict().FindString("id"));
  });
  if (!IsValidSidebarFolders(draft, spaces)) return std::nullopt;
  data = std::move(draft);
  return removed;
}
inline bool IsFolderInSpace(const base::DictValue& data, const base::DictValue& spaces,
    std::string_view id, std::string_view space_id) {
  if (!IsValidSidebarFolders(data, spaces)) return false;
  const auto* record = FindSidebarFolder(data, id);
  return record && *record->FindString("space_id") == space_id;
}
}  // namespace crescent
