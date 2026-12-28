// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <utility>
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/uuid.h"
#include "base/values.h"
namespace crescent {
inline constexpr char kWorkspaceRegistryPref[] = "crescent.workspace_registry";
// The Profile's own id for phone sync (a lowercase UUID, made when it is first needed): a Profile has no other stable id, only the directory it is in.
inline constexpr char kProfileSyncIdPref[] = "crescent.profile_id";
// Set when the person deleted the Profile's last Space (Delete Space, space_menu.cc): the registry is empty on purpose, and the Hub's nodes of the Space are to be trashed on the next look even when no window of the Profile is
// open to read it (crescent/phone_sync_collect.h EmptiedOnPurpose). Cleared when the Profile gets a Space again.
inline constexpr char kProfileSpacesRemovedPref[] = "crescent.spaces_removed";
// The id of the Space that went with it: what that Space left in the Profile's Archive is still under that id, and goes to the Profile's next first Space (GiveProfileItsFirstSpace). Empty when none.
inline constexpr char kProfileRemovedSpacePref[] = "crescent.removed_space";
// The id of the last Space the person deleted from the Profile, kept after the Profile has a Space again (nothing clears it; the next such deletion replaces it): the publisher trashes what the Hub still holds in THAT Space,
// with the Hub's own places checked (a Favorite a phone promoted out of it stays), whether the Profile has a window open or not and whether it was reopened before the deletion was sent (phone_sync_collect.h removed_space).
inline constexpr char kProfileTrashedSpacePref[] = "crescent.trashed_space";
// The pins the Profile keeps (crescent/kept_pins.h), as a list: what its windows are built from is lost when the browser quits, and a session restore that brings back only some of
// them must not read as the person having unpinned the rest.
inline constexpr char kKeptPinsPref[] = "crescent.kept_pins";
// The marks of the changes of the three lists above and below this one, by which sync knows whether these preferences and its own record are of one time (native/core/sync/publisher.h: ProfileStamp).
inline constexpr char kSyncMarksPref[] = "crescent.sync_marks";
// The identities of the pins removed from the Profile on this computer (a list, newest last, the last 4096): what tells sync a removal from a pin the last session lost
// (native/core/sync/publisher.h: PublishSnapshot::removed_pins).
inline constexpr char kRemovedPinsPref[] = "crescent.removed_pins";
// The deletions the person made here that sync has not finished with (crescent/removal_markers.h): a list of {"id","thing","type"[,"vault","hub"][,"to","to_profile"]}. A pin, folder or Space is trashed on the other
// computers only when one names it.
inline constexpr char kRemovalMarkersPref[] = "crescent.removal_markers";
inline constexpr size_t kMaxSpaces = 1024;
inline std::optional<std::u16string> NormalizeSpaceName(std::u16string_view value) {
  std::u16string name;
  base::TrimWhitespace(value, base::TRIM_ALL, &name);
  if (name.empty() || name.size() > 256) return std::nullopt;
  std::string utf8;
  if (!base::UTF16ToUTF8(name.data(), name.size(), &utf8) ||
      !base::IsStringUTF8(utf8)) return std::nullopt;
  for (char16_t c : name) if (c < 32 || c == 127) return std::nullopt;
  return name;
}
inline bool IsValidWorkspaceRegistry(const base::DictValue& data) {
  if (data.empty()) return true;
  if (data.FindInt("version") != 1) return false;
  const auto* spaces = data.FindList("spaces");
  if (!spaces || spaces->empty() || spaces->size() > kMaxSpaces) return false;
  std::set<std::string> ids;
  for (const auto& value : *spaces) {
    const auto* space = value.GetIfDict();
    if (!space) return false;
    const auto* id = space->FindString("id");
    const auto* name = space->FindString("name");
    if (!id || !base::Uuid::ParseLowercase(*id).is_valid() || !ids.insert(*id).second ||
        !name || !base::IsStringUTF8(*name)) return false;
    const auto normalized = NormalizeSpaceName(base::UTF8ToUTF16(*name));
    if (!normalized || base::UTF16ToUTF8(*normalized) != *name) return false;
  }
  return true;
}
// Unknown or legacy tab membership is displayed in Home without rewriting
// its original metadata. An invalid registry disables filtering altogether.
inline std::string ResolveSpaceID(const base::DictValue& data, std::string_view id) {
  if (data.empty() || !IsValidWorkspaceRegistry(data)) return {};
  const auto& spaces = *data.FindList("spaces");
  for (const auto& space : spaces)
    if (*space.GetDict().FindString("id") == id) return std::string(id);
  return *spaces[0].GetDict().FindString("id");
}
inline bool HasSpaceID(const base::DictValue& data, std::string_view id) {
  return !id.empty() && ResolveSpaceID(data, id) == id;
}
// The registry record's flag for a Space a joined Mac keeps only as a place to open pages in, while the Hub's copy of its Profile has no Space (a Profile whose last Space was deleted elsewhere): it is not sent to the Hub
// until the person renames it, gives it an icon, or puts a pin or a folder in it (phone_sync_collect.cc), so that a Mac that joins an empty Profile does not make it a Space on every computer.
inline constexpr char kSpaceStandInKey[] = "standin";
inline bool IsStandInSpaceRecord(const base::DictValue& record) { return record.FindBool(kSpaceStandInKey).value_or(false); }
// Whether `id` names a stand-in of the registry `data`.
inline bool IsStandInSpaceId(const base::DictValue& data, std::string_view id) {
  const base::ListValue* spaces = data.FindList("spaces");
  if (!spaces) return false;
  for (const base::Value& value : *spaces) {
    const base::DictValue* record = value.GetIfDict();
    const std::string* found = record ? record->FindString("id") : nullptr;
    if (found && *found == id) return IsStandInSpaceRecord(*record);
  }
  return false;
}
// The Hub's id of a Space that a link bound to the Hub's own (the starter Space that became the Hub Profile's first): kept in the Space's own record, so that ids.json lost does not leave the Space doubled. Exact
// only: used when the id is the live Space of the Hub's own Profile, never by name or address. A reader that does not know the key (an older version, a copied folder) ignores it, as it does "standin".
inline constexpr char kSpaceHubIdKey[] = "hub_id";
inline bool SetSpaceHubId(base::DictValue& registry, std::string_view raw, std::string_view hub_id) {
  base::ListValue* spaces = registry.FindList("spaces");
  if (!spaces) return false;
  for (base::Value& value : *spaces) {
    base::DictValue* record = value.GetIfDict();
    const std::string* id = record ? record->FindString("id") : nullptr;
    if (!id || *id != raw) continue;
    const std::string* have = record->FindString(kSpaceHubIdKey);
    if (have && *have == hub_id) return false;
    record->Set(kSpaceHubIdKey, std::string(hub_id));
    return true;
  }
  return false;
}
// The pins the browser put into a stand-in because the Space they were in was lost (the kept pins that come back into the first Space): they are not the person's own pins in it, so they do not make it theirs
// (phone_sync_collect.cc: StandInIsClaimed). A list of the pins' identities, in the stand-in's record; it goes with the flag.
inline constexpr char kSpaceStandInPinsKey[] = "standin_pins";
inline std::set<std::string> StandInInheritedPins(const base::DictValue& record) {
  std::set<std::string> out;
  if (const base::ListValue* list = record.FindList(kSpaceStandInPinsKey)) {
    for (const base::Value& value : *list) if (value.is_string()) out.insert(value.GetString());
  }
  return out;
}
// True when `space` is a stand-in of `registry` and its list of such pins changed.
inline bool NoteStandInInheritedPins(base::DictValue& registry, std::string_view space, const std::set<std::string>& identities) {
  base::ListValue* spaces = registry.FindList("spaces");
  if (!spaces) return false;
  for (base::Value& value : *spaces) {
    base::DictValue* record = value.GetIfDict();
    const std::string* id = record ? record->FindString("id") : nullptr;
    if (!id || *id != space || !IsStandInSpaceRecord(*record)) continue;
    std::set<std::string> all = StandInInheritedPins(*record);
    const size_t before = all.size();
    all.insert(identities.begin(), identities.end());
    if (all.size() == before) return false;
    base::ListValue list;
    for (const std::string& identity : all) list.Append(identity);
    record->Set(kSpaceStandInPinsKey, std::move(list));
    return true;
  }
  return false;
}
// Whether nothing of this Space is the person's: it is as the browser made it (NewSpaceRecord: an id and the name Home), with or without the stand-in flag, which the person did not choose. A name,
// an icon, a colour or a look of their own makes it theirs.
inline bool IsUntouchedSpaceRecord(const base::DictValue& record) {
  const std::string* name = record.FindString("name");
  // (What sync notes in the record is not the person's either: the flag, the pins put into a stand-in, the Hub's id of the Space.)
  size_t own = record.size();
  for (const char* noted : {kSpaceStandInKey, kSpaceStandInPinsKey, kSpaceHubIdKey}) own -= record.contains(noted) ? 1u : 0u;
  return name && *name == "Home" && own == 2u;
}
// The registry record's flag for a Space that is still being made (the sidebar's Create a Space panel owns it: space_create_policy.h). A draft is invisible to everything but that one panel:
// no list, chooser or destination (Export, Move to, Delete, sync, the native menus) offers it or lands in it.
inline constexpr char kSpaceDraftKey[] = "draft";
inline bool IsDraftSpaceRecord(const base::DictValue& record) { return record.FindBool(kSpaceDraftKey).value_or(false); }
// Whether `id` names a Space that is still being made.
inline bool IsDraftSpaceId(const base::DictValue& data, std::string_view id) {
  if (data.empty() || !IsValidWorkspaceRegistry(data)) return false;
  for (const auto& space : *data.FindList("spaces"))
    if (*space.GetDict().FindString("id") == id) return IsDraftSpaceRecord(space.GetDict());
  return false;
}
// The Spaces of a registry that are not drafts.
inline size_t RealSpaceCount(const base::DictValue& registry) {
  if (registry.empty() || !IsValidWorkspaceRegistry(registry)) return 0;
  size_t count = 0;
  for (const auto& value : *registry.FindList("spaces"))
    if (!IsDraftSpaceRecord(value.GetDict())) ++count;
  return count;
}
// Whether `id` names a Space that exists and is not a draft: the only kind anything may be sent to.
inline bool HasRealSpaceID(const base::DictValue& data, std::string_view id) { return HasSpaceID(data, id) && !IsDraftSpaceId(data, id); }
// The Profile's main Space for what a deleted Space leaves behind (owner decision 2026-12-06; unless the person chose to move its tabs to another Space, owner 2026-12-12): the first Space in registry order that is not `deleting`
// and not a draft (a draft is a Space nobody has created yet: a window or an Archive landing there would have no Create panel). A deleted Space's pages go to the
// Archive under it, and a window showing the deleted Space moves to it. Empty when the registry is empty or invalid, or `deleting` is its only real Space (nothing can receive the pages: the
// last Space is never deleted).
inline std::string MainSpaceExcept(const base::DictValue& data, std::string_view deleting) {
  if (data.empty() || !IsValidWorkspaceRegistry(data)) return {};
  for (const auto& space : *data.FindList("spaces")) {
    const std::string& id = *space.GetDict().FindString("id");
    if (id != deleting && !IsDraftSpaceRecord(space.GetDict())) return id;
  }
  return {};
}
// Closing a Space's last tab keeps an empty tab when other Spaces still
// occupy the window. The whole-window rule lives in last_tab_policy.h.
inline bool SpaceNeedsSurvivor(std::string_view active,
    const std::vector<std::pair<std::string, bool>>& tabs) {
  bool has_other = false;
  for (const auto& [space, closing] : tabs) {
    if (space != active) has_other = true;
    else if (!closing) return false;
  }
  return has_other;
}
// A move must keep every member of a split in one known source Space and
// resolve the destination in this Profile, without relying on display names.
inline bool IsValidSpaceMove(const base::DictValue& registry,
    const std::vector<std::string>& source_spaces, std::string_view destination) {
  if (source_spaces.empty() || !HasRealSpaceID(registry, destination)) return false;  // never into a draft
  const auto& source = source_spaces.front();
  if (!HasSpaceID(registry, source) || source == destination) return false;
  for (const auto& space : source_spaces) if (space != source) return false;
  return true;
}
inline base::DictValue NewSpaceRecord(std::u16string_view name) {
  base::DictValue space;
  space.Set("id", base::Uuid::GenerateRandomV4().AsLowercaseString());
  space.Set("name", base::UTF16ToUTF8(name));
  return space;
}
inline bool InitializeWorkspaceRegistry(base::DictValue& data) {
  if (!IsValidWorkspaceRegistry(data)) return false;
  if (!data.empty()) return true;
  base::DictValue draft;
  draft.Set("version", 1);
  base::ListValue spaces;
  spaces.Append(NewSpaceRecord(u"Home"));
  draft.Set("spaces", std::move(spaces));
  data = std::move(draft);
  return true;
}
// A Home made for a Profile that has been read for the Hub before (it has its sync id) and has no Space with no mark that the person deleted the last one: its Spaces were lost, not deleted. The Home is a stand-in (not sent
// while it is untouched, bound to the first Space the Hub has: docs/plans/removals-without-questions.md, 7.9). Every place that makes a first Home for a Profile that may be one of those calls this.
inline void MarkStandInIfSpacesWereLost(base::DictValue& fresh_registry, bool has_sync_id, bool spaces_removed) {
  if (!has_sync_id || spaces_removed) return;
  base::ListValue* spaces = fresh_registry.FindList("spaces");
  if (spaces && spaces->size() == 1 && spaces->front().is_dict()) spaces->front().GetDict().Set("standin", true);
}
inline bool RenameSpace(base::DictValue& data, std::string_view id,
                        std::u16string_view value) {
  const auto name = NormalizeSpaceName(value);
  if (!name || data.empty() || !IsValidWorkspaceRegistry(data)) return false;
  auto draft = data.Clone();
  for (auto& space : *draft.FindList("spaces")) {
    auto& record = space.GetDict();
    if (*record.FindString("id") != id) continue;
    const std::string* was = record.FindString("name");
    if (!was || *was != base::UTF16ToUTF8(*name)) record.Remove(kSpaceStandInKey);  // named by the person: theirs (the same name again is not a rename)
    record.Set("name", base::UTF16ToUTF8(*name));
    if (!IsValidWorkspaceRegistry(draft)) return false;
    data = std::move(draft);
    return true;
  }
  return false;
}
// The caller owns the Profile boundary. Mutate atomically and retain unknown
// fields; malformed or newer-version saved data is never silently overwritten.
inline std::optional<std::string> CreateSpace(base::DictValue& data,
                                            std::u16string_view value) {
  const auto name = NormalizeSpaceName(value);
  if (!name || !IsValidWorkspaceRegistry(data)) return std::nullopt;
  auto draft = data.Clone();
  if (!InitializeWorkspaceRegistry(draft)) return std::nullopt;
  auto* spaces = draft.FindList("spaces");
  if (spaces->size() >= kMaxSpaces) return std::nullopt;
  auto space = NewSpaceRecord(*name);
  const std::string id = *space.FindString("id");
  spaces->Append(std::move(space));
  if (!IsValidWorkspaceRegistry(draft)) return std::nullopt;
  data = std::move(draft);
  return id;
}
}  // namespace crescent
