// Copyright 2026 Crescent Authors. MIT License.
// Space-level edits behind the Space menu (Arc parity): delete, export into a
// folder of another Space, adopt a Space moved in from another Profile, the
// Space's own theme colour, and the order of Spaces (a drag in the footer). Pure data edits on the workspace registry and the
// sidebar folders; tabs are handled by the caller.
#pragma once
#include <algorithm>
#include <map>
#include <set>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/strings/string_util.h"
#include "base/uuid.h"
#include "base/values.h"
#include "crescent/folder_registry.h"
#include "crescent/live_folders.h"
#include "crescent/workspace_registry.h"

namespace crescent {

// The record of Space `id`, or null.
inline const base::DictValue* FindSpaceRecord(const base::DictValue& registry, std::string_view id) {
  if (registry.empty() || !IsValidWorkspaceRegistry(registry)) return nullptr;
  for (const auto& value : *registry.FindList("spaces"))
    if (*value.GetDict().FindString("id") == id) return &value.GetDict();
  return nullptr;
}

// "#rrggbb" (either case).
inline bool IsSpaceColor(std::string_view value) {
  if (value.size() != 7 || value[0] != '#') return false;
  for (size_t i = 1; i < value.size(); ++i)
    if (!base::IsHexDigit(value[i])) return false;
  return true;
}

// Sets (or, with an empty `color`, clears) the Space's own theme colour. A
// second gradient colour from an import is dropped when the colour changes.
inline bool SetSpaceColor(base::DictValue& registry, std::string_view id, std::string_view color) {
  if (!color.empty() && !IsSpaceColor(color)) return false;
  if (registry.empty() || !IsValidWorkspaceRegistry(registry) || !HasSpaceID(registry, id)) return false;
  for (auto& value : *registry.FindList("spaces")) {
    auto& record = value.GetDict();
    if (*record.FindString("id") != id) continue;
    record.Remove("color2");
    if (color.empty()) record.Remove("color");
    else record.Set("color", base::ToUpperASCII(color));
    return true;
  }
  return false;
}

// Stores (or, with an empty dict, clears) a Space's own look: the theme
// editor's settings (see SpaceLookSettings in themes.h).
inline bool SetSpaceLook(base::DictValue& registry, std::string_view id, const base::DictValue& look) {
  if (registry.empty() || !IsValidWorkspaceRegistry(registry) || !HasSpaceID(registry, id)) return false;
  if (!look.empty() && !look.FindString("theme")) return false;
  for (auto& value : *registry.FindList("spaces")) {
    auto& record = value.GetDict();
    if (*record.FindString("id") != id) continue;
    if (look.empty()) record.Remove("look");
    else record.Set("look", look.Clone());
    return true;
  }
  return false;
}

// Moves the Space to place `index` (from 0) of the Profile's saved order: the order of the `spaces` list, which is the footer's row, Go to Space N and
// what is published to the Hub. Only the order changes: every record is kept as it is. Refuses an unknown Space and a place past the end.
inline bool MoveSpaceTo(base::DictValue& registry, std::string_view id, size_t index) {
  if (registry.empty() || !IsValidWorkspaceRegistry(registry) || !HasSpaceID(registry, id)) return false;
  auto draft = registry.Clone();
  auto* list = draft.FindList("spaces");
  if (index >= list->size()) return false;
  size_t from = 0;
  while (*(*list)[from].GetDict().FindString("id") != id) ++from;
  base::Value record = std::move((*list)[from]);
  list->erase(list->begin() + from);
  list->Insert(list->begin() + index, std::move(record));
  if (!IsValidWorkspaceRegistry(draft)) return false;
  registry = std::move(draft);
  return true;
}

// The folders of one Space, parents before children.
inline base::ListValue SpaceFolders(const base::DictValue& folders, std::string_view space) {
  base::ListValue out;
  const auto children = IndexSidebarFolderChildren(folders, space);
  std::vector<std::pair<std::string, size_t>> pending{{std::string(), 0}};
  while (!pending.empty()) {
    auto [parent, depth] = pending.back();
    pending.pop_back();
    const auto it = children.find(parent);
    if (it == children.end() || depth > kMaxSidebarFolderDepth) continue;
    for (const auto* record : it->second) {
      out.Append(record->Clone());
      pending.emplace_back(*record->FindString("id"), depth + 1);
    }
  }
  return out;
}

// Removes the Space and its folders. The last Space of a Profile cannot be
// removed (a registry always has one Space); `allow_last` replaces it with a
// new empty "Home" Space instead (used when a Profile's only Space moves away).
inline bool RemoveSpace(base::DictValue& registry, base::DictValue& folders, std::string_view id,
                        bool allow_last = false) {
  if (registry.empty() || !IsValidWorkspaceRegistry(registry) || !HasSpaceID(registry, id) ||
      !IsValidSidebarFolders(folders, registry)) {
    return false;
  }
  auto spaces = registry.Clone();
  auto* list = spaces.FindList("spaces");
  if (list->size() == 1 && !allow_last) return false;
  list->EraseIf([&](const base::Value& value) { return *value.GetDict().FindString("id") == id; });
  // Removing a real Space must leave a real one: a Profile left with only a draft (nobody can finish or remove it) is what the last-Space rule is for.
  if (!allow_last && !IsDraftSpaceId(registry, id) &&
      std::none_of(list->begin(), list->end(), [](const base::Value& value) { return !IsDraftSpaceRecord(value.GetDict()); }))
    return false;
  // allow_last: what is left must hold a REAL Space. Drafts that remain (a Create panel open in another window) do not count, so a new empty "Home" is added after them and the
  // caller sends windows to the first real Space, never into a draft. With no draft left this is the plain "list is empty" case.
  if (std::none_of(list->begin(), list->end(), [](const base::Value& value) { return !IsDraftSpaceRecord(value.GetDict()); })) list->Append(NewSpaceRecord(u"Home"));
  auto kept = folders.Clone();
  if (auto* records = kept.FindList("folders"))
    records->EraseIf([&](const base::Value& value) { return *value.GetDict().FindString("space_id") == id; });
  if (!IsValidWorkspaceRegistry(spaces) || !IsValidSidebarFolders(kept, spaces)) return false;
  registry = std::move(spaces);
  folders = std::move(kept);
  return true;
}
// A Profile's last Space removed and the Profile kept with none (Delete Space, owner decision 2026-12-13, as Arc: Settings lists it as "Not used"). The registry becomes the empty
// dictionary, which is what a Profile with no Space yet has (it is valid everywhere: sync reads it as a Profile whose Hub Home is made up, phone_sync_collect.h), and the Space's
// folders go. False, nothing changed, when `id` is not the registry's only Space.
inline bool RemoveLastSpace(base::DictValue& registry, base::DictValue& folders, std::string_view id) {
  if (registry.empty() || !IsValidWorkspaceRegistry(registry) || !HasSpaceID(registry, id) ||
      !IsValidSidebarFolders(folders, registry) || registry.FindList("spaces")->size() != 1) {
    return false;
  }
  auto kept = folders.Clone();
  if (auto* records = kept.FindList("folders"))
    records->EraseIf([&](const base::Value& value) { return *value.GetDict().FindString("space_id") == id; });
  // A folder of another Space cannot be (the registry has one Space): what is left would have no Space to stand in.
  if (auto* records = kept.FindList("folders"); records && !records->empty()) return false;
  registry = base::DictValue();
  folders = base::DictValue();
  return true;
}

// The folders as a Space's move or export has made them (`made`), with the Space's own folders as they were (`original`) beside them, so that the Space is whole while the pages move. Either may have no list at all (a Profile
// that never had a folder): then there is nothing to add. A new folder stands here as a plain one: a Live Folder's old record keeps its feed or program until it goes, so that a move or an export that stops half
// way never leaves two folders that one feed or program fills.
inline base::DictValue FoldersWithOriginalsOf(const base::DictValue& made, const base::DictValue& original, std::string_view space) {
  base::DictValue staged = made.Clone();
  base::ListValue* records = staged.FindList("folders");
  const base::ListValue* old = original.FindList("folders");
  if (records && old)
    for (auto& value : *records) {
      auto& record = value.GetDict();
      if (!FindSidebarFolder(original, *record.FindString("id")))
        for (const char* key : {kLiveFeedKey, kLiveScriptKey, kLiveItemsKey, kLiveClosedKey, kLiveUpdatedKey}) record.Remove(key);
    }
  if (records && old)
    for (const auto& value : *old)
      if (*value.GetDict().FindString("space_id") == space) records->Append(value.Clone());
  return staged;
}

// Arc's "Export Space into Folder": the Space becomes a folder (named after
// it) at the top of `target`, holding its folders; then the Space is removed.
// Each of the Space's folders gets a NEW id, as in MoveSpaceFoldersInto (a folder cannot change Space under its
// id for another computer or a phone: the old one would stay in the Space that is gone), and `renamed` maps the
// old ids to them. The caller moves the Space's tabs: Space to `target`, and a pin into its folder under the new id,
// or, outside any folder, into `folder`; the old ids are deleted (SetSidebarFolders marks them).
// The new id of each folder of Space `source`, by its old one: how a folder that changes Space is made again (a folder cannot change Space under its id for another computer).
inline std::map<std::string, std::string> NewIdsOfFoldersIn(const base::DictValue& folders, std::string_view source) {
  std::map<std::string, std::string> out;
  if (const auto* records = folders.FindList("folders"))
    for (const auto& value : *records) {
      const auto& record = value.GetDict();
      if (*record.FindString("space_id") == source) out.emplace(*record.FindString("id"), base::Uuid::GenerateRandomV4().AsLowercaseString());
    }
  return out;
}
struct ExportedSpace {
  std::string folder;                           // the new folder that stands for the Space
  std::map<std::string, std::string> renamed;   // the Space's folders: old id -> new id
};
inline std::optional<ExportedSpace> ExportSpaceIntoFolder(base::DictValue& registry, base::DictValue& folders,
                                                          std::string_view source, std::string_view target) {
  if (source == target || registry.empty() || !IsValidWorkspaceRegistry(registry) ||
      !HasSpaceID(registry, source) || !HasRealSpaceID(registry, target) ||
      !IsValidSidebarFolders(folders, registry)) {
    return std::nullopt;  // (never into a Space still being made: it is the Create panel's alone)
  }
  std::u16string name;
  for (const auto& value : *registry.FindList("spaces"))
    if (*value.GetDict().FindString("id") == source) name = base::UTF8ToUTF16(*value.GetDict().FindString("name"));
  auto draft = folders.Clone();
  const auto id = CreateSidebarFolder(draft, registry, target, name);
  if (!id) return std::nullopt;
  ExportedSpace out{*id, NewIdsOfFoldersIn(draft, source)};
  for (auto& value : *draft.FindList("folders")) {
    auto& record = value.GetDict();
    if (*record.FindString("space_id") != source) continue;
    const std::string parent = *record.FindString("parent_id");
    record.Set("id", out.renamed.at(*record.FindString("id")));
    record.Set("space_id", target);
    if (parent.empty()) record.Set("parent_id", *id);
    else if (const auto it = out.renamed.find(parent); it != out.renamed.end()) record.Set("parent_id", it->second);
  }
  // A nesting one level deeper must still fit the folder depth limit.
  if (!IsValidSidebarFolders(draft, registry)) return std::nullopt;
  auto spaces = registry.Clone();
  if (!RemoveSpace(spaces, draft, source)) return std::nullopt;
  registry = std::move(spaces);
  folders = std::move(draft);
  return out;
}

// Delete Space with "Move its tabs and folders to <Space>" (owner decision 2026-12-12): the Space's folders go to `target` as
// they are (names, nesting, order, collapsed state; a top-level folder stays at the top level, its place among the pins
// kept by the pin it sits before), then the Space is removed. The caller moves the tabs (a pin keeps its folder, under
// the id returned here), as ExportSpace does. Refuses what RemoveSpace refuses (an unknown Space, the last one) and a
// result the registry would not accept.
//
// Each moved folder gets a NEW id, and the result maps the old id to it. A folder cannot change Space under the same id
// for another computer or a phone: the sync contract keeps a folder in its Space (native/core/sync/apply.cc, "a folder
// stays in its Space"), so a changed parent would be refused there and the folder would stay in the Space that is gone.
// A new folder in the target, with the pins moved into it (a pin may move to a folder of another Space) and the old
// folder removed, is what every computer and phone applies today, with no change to the contract.
//
// The new folder of a Live Folder is made a plain folder (no feed, no program, no items): the old one keeps its own until it is removed, so that a move that stops half way
// never leaves two folders that one feed or program fills. Once every tab has moved, KeepMovedFeeds makes a feed folder's new one a feed again.
inline std::optional<std::map<std::string, std::string>> MoveSpaceFoldersInto(base::DictValue& registry,
                                                                              base::DictValue& folders,
                                                                              std::string_view source,
                                                                              std::string_view target) {
  if (source == target || registry.empty() || !IsValidWorkspaceRegistry(registry) || !HasSpaceID(registry, source) ||
      !HasRealSpaceID(registry, target) || !IsValidSidebarFolders(folders, registry)) {
    return std::nullopt;
  }
  auto draft = folders.Clone();
  std::map<std::string, std::string> renamed = NewIdsOfFoldersIn(draft, source);
  if (auto* records = draft.FindList("folders")) {
    for (auto& value : *records) {
      auto& record = value.GetDict();
      if (*record.FindString("space_id") != source) continue;
      const std::string parent = *record.FindString("parent_id");
      record.Set("id", renamed.at(*record.FindString("id")));
      record.Set("space_id", target);
      if (const auto it = renamed.find(parent); it != renamed.end()) record.Set("parent_id", it->second);
      for (const char* key : {kLiveFeedKey, kLiveScriptKey, kLiveItemsKey, kLiveClosedKey, kLiveUpdatedKey}) record.Remove(key);
    }
  }
  // A nesting inside the folders is unchanged, so the depth limit cannot be passed by the move.
  if (!IsValidSidebarFolders(draft, registry)) return std::nullopt;
  auto spaces = registry.Clone();
  if (!RemoveSpace(spaces, draft, source)) return std::nullopt;
  registry = std::move(spaces);
  folders = std::move(draft);
  return renamed;
}

// Delete Space with Move, once every tab has moved and the old folders are about to go (`before` is the folders as they were; `renamed` and `folders` are what
// MoveSpaceFoldersInto made of them): the new folder of a feed folder takes the feed and what it holds, so it stays a feed in the other Space. Never call this while an old
// folder may still stay. A program's folder stays plain: its entry is dismissed with the Space.
inline void KeepMovedFeeds(const base::DictValue& before, const std::map<std::string, std::string>& renamed, base::DictValue& folders) {
  base::ListValue* records = folders.FindList("folders");
  if (!records) return;
  for (const auto& [old_id, new_id] : renamed) {
    const base::DictValue* old = FindSidebarFolder(before, old_id);
    if (!old || !old->Find(kLiveFeedKey)) continue;
    for (base::Value& value : *records) {
      base::DictValue& record = value.GetDict();
      if (*record.FindString("id") != new_id) continue;
      for (const char* key : {kLiveFeedKey, kLiveItemsKey, kLiveClosedKey, kLiveUpdatedKey}) {
        if (const base::Value* kept = old->Find(key)) record.Set(key, kept->Clone());
      }
    }
  }
}

// A Space moved in from another Profile: its record (name, icon, colours) and
// folders join this Profile. Ids are kept unless already taken here.
struct AdoptedSpace {
  std::string space_id;
  std::map<std::string, std::string> folder_ids;  // Source folder id -> id here.
};
inline std::optional<AdoptedSpace> AdoptSpace(base::DictValue& registry, base::DictValue& folders,
                                              const base::DictValue& space, const base::ListValue& space_folders) {
  if (!IsValidWorkspaceRegistry(registry) || !IsValidSidebarFolders(folders, registry)) return std::nullopt;
  auto spaces = registry.Clone();
  if (spaces.empty()) {
    spaces.Set("version", 1);
    spaces.Set("spaces", base::ListValue());
  }
  if (spaces.FindList("spaces")->size() >= kMaxSpaces) return std::nullopt;
  AdoptedSpace out;
  auto record = space.Clone();
  const auto* source_id = space.FindString("id");
  if (!source_id) return std::nullopt;
  out.space_id = *source_id;
  if (HasSpaceID(spaces, out.space_id) || !base::Uuid::ParseLowercase(out.space_id).is_valid())
    out.space_id = base::Uuid::GenerateRandomV4().AsLowercaseString();
  record.Set("id", out.space_id);
  spaces.FindList("spaces")->Append(std::move(record));
  if (!IsValidWorkspaceRegistry(spaces)) return std::nullopt;
  auto draft = folders.Clone();
  if (draft.empty()) {
    draft.Set("version", 1);
    draft.Set("folders", base::ListValue());
  }
  const auto taken = IndexSidebarFolders(draft);
  for (const auto& value : space_folders) {
    const auto* id = value.GetDict().FindString("id");
    if (!id) return std::nullopt;
    out.folder_ids[*id] = taken.contains(*id) ? base::Uuid::GenerateRandomV4().AsLowercaseString() : *id;
  }
  for (const auto& value : space_folders) {
    auto folder = value.GetDict().Clone();
    folder.Set("id", out.folder_ids[*folder.FindString("id")]);
    folder.Set("space_id", out.space_id);
    const auto parent = *folder.FindString("parent_id");
    folder.Set("parent_id", parent.empty() ? std::string() : out.folder_ids[parent]);
    if (draft.FindList("folders")->size() >= kMaxSidebarFolders) return std::nullopt;
    draft.FindList("folders")->Append(std::move(folder));
  }
  if (!IsValidSidebarFolders(draft, spaces)) return std::nullopt;
  registry = std::move(spaces);
  if (!draft.FindList("folders")->empty() || !folders.empty()) folders = std::move(draft);
  return out;
}

}  // namespace crescent
