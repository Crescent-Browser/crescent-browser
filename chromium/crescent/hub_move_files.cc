// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/hub_move_files.h"

#include <set>
#include <string_view>
#include <utility>
#include <vector>

#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/strings/string_number_conversions.h"
#include "base/values.h"
#include "components/prefs/pref_service.h"
#include "crescent/held_folders.h"
#include "crescent/phone_sync_collect.h"
#include "crescent/phone_sync_files.h"
#include "crescent/phone_sync_model.h"
#include "crescent/private_folder.h"
#include "crescent/profile_delete_policy.h"
#include "crescent/removal_ledger.h"
#include "crescent/replica_slots_prefs.h"
#include "crescent/workspace_prefs.h"
#include <native/core/sync/publisher.h>

namespace crescent::hub_move {
namespace {

std::optional<base::DictValue> ReadDict(const std::string& text) { return base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC); }
std::string StrOf(const base::DictValue& dict, const char* key) {
  const std::string* value = dict.FindString(key);
  return value ? *value : std::string();
}

}  // namespace

bool WriteWhole(const base::FilePath& path, const std::string& text) {
  return base::ImportantFileWriter::WriteFileAtomically(path, text, "CrescentHubMove");
}

// ids.json is kept twice (phone_sync_collect.h: WriteIdsFile). A move of the Hub carries what is read of the two, and writes both copies where it goes, so that the new Hub is as well kept as the old one was.
// True when there is no ids.json at all, or it was carried; false when one is there and what is read of it is empty or not whole (the move waits).
namespace {
bool CarryIds(const base::FilePath& from_folder, const base::FilePath& to_folder) {
  const base::FilePath from = from_folder.AppendASCII("ids.json");
  if (!base::PathExists(from) && !base::PathExists(from.AddExtensionASCII("backup"))) return true;
  const std::optional<std::string> text = phone_sync::ReadIdsFile(from);
  if (!text || text->empty() || !phone_sync::NodeIds::Read(*text)) return false;
  return phone_sync::WriteIdsFile(to_folder.AppendASCII("ids.json"), *text);
}
}  // namespace

std::string ClientFolderOf(const std::string& account) { return cloud::ReplicaSlotFolder(cloud::ReplicaSlotKey(account)); }

std::vector<base::FilePath> HubStoreFolders(const base::FilePath& user_data) {
  std::vector<base::FilePath> folders = {user_data.AppendASCII(kHubFolder)};
  base::FileEnumerator retired(user_data, /*recursive=*/false, base::FileEnumerator::DIRECTORIES, base::FilePath::FromASCII(RetiredHubFolder("*")).value());
  for (base::FilePath folder = retired.Next(); !folder.empty(); folder = retired.Next()) folders.push_back(folder);
  return folders;
}

// The Hub Profiles of this computer as links of a joined computer: the Profile folders the Hub's host knew (profiles.json) that still exist, minus the ones the person deleted.
// A folder that is pending or a rejoin's pair (held_folders.h: the lists this Hub carries), or kept apart AND holding a held pair's id (GuardedKeptOnDisk: the Hub never collected it), is never a link,
// whatever profiles.json or its own id says: it holds a Hub Profile's id and is not linked (mac_sync_policy.h: the invariant); the lists go back into the new client folder as lists (FinishStagedClient).
// Any other kept-apart folder was collected by the Hub like its own Profiles (owner decision D4) and is linked like one. nullopt when the lists cannot be read (or are damaged): no link is made on a guess.
std::optional<std::string> LinksOfHub(const base::FilePath& user_data) {
  const base::FilePath hub = user_data.AppendASCII(kHubFolder);
  base::ListValue links;
  const std::optional<mac_sync::HeldFolders> held_lists = mac_sync::ReadHeldFolders(hub);
  if (!held_lists) return std::nullopt;
  std::set<std::string> held = held_lists->Folders();
  for (const std::string& folder : mac_sync::GuardedKeptOnDisk(user_data, *held_lists)) held.insert(folder);
  const auto known_text = phone_sync::ReadSyncFile(hub.AppendASCII("profiles.json"));
  const auto deleted_text = phone_sync::ReadSyncFile(hub.AppendASCII("deleted-profiles.json"));
  if (!known_text || known_text->empty()) return std::string("[]");
  const KnownProfiles known = ParseKnownProfiles(*known_text);
  std::set<std::string> deleted;
  if (deleted_text && !deleted_text->empty()) {
    if (const auto list = ParseDeletedList(*deleted_text)) {
      for (const auto& profile : *list) deleted.insert(profile.id);
    }
  }
  std::set<std::string> linked_ids, linked_folders;
  for (const auto& [id, folder] : known.folders) {
    if (deleted.count(id) || !IsPlainFolderName(folder) || !base::DirectoryExists(user_data.AppendASCII(folder)) || !MayLinkAtDemotion(folder, held)) continue;
    links.Append(base::DictValue().Set("local", folder).Set("remote", id));
    linked_ids.insert(id);
    linked_folders.insert(folder);
  }
  // Every other Profile folder whose own id is a live Profile of the Hub is that Profile: it is linked too. profiles.json can miss one (a Profile the Hub published while an older
  // deleted list, carried from another computer, named its id: found on two real Macs 2026-12-08, the demoted computer then offered to Add a Profile it already had, which would have
  // made it twice). A folder this computer itself listed as deleted (the same id in the same folder) is left out.
  std::set<std::string> live;
  if (const auto record = phone_sync::ReadSyncFile(hub.AppendASCII("published.json")); record && !record->empty()) {
    if (const auto parsed = base::JSONReader::ReadDict(*record, base::JSON_PARSE_RFC)) {
      if (const base::ListValue* nodes = parsed->FindList("nodes")) {
        for (const base::Value& value : *nodes) {
          const base::DictValue* node = value.GetIfDict();
          if (!node || StrOf(*node, "t") != "profile" || node->FindInt("d").value_or(0) != 0) continue;
          live.insert(StrOf(*node, "id"));
        }
      }
    }
  }
  std::set<std::pair<std::string, std::string>> deleted_here;
  if (deleted_text && !deleted_text->empty()) {
    if (const auto list = ParseDeletedList(*deleted_text)) {
      for (const auto& profile : *list) deleted_here.insert({profile.id, profile.folder});
    }
  }
  base::FileEnumerator folders(user_data, /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath dir = folders.Next(); !dir.empty(); dir = folders.Next()) {
    const std::string folder = dir.BaseName().AsUTF8Unsafe();
    if (!IsPlainFolderName(folder) || linked_folders.count(folder) || !MayLinkAtDemotion(folder, held)) continue;
    std::string text;
    if (!base::ReadFileToString(dir.AppendASCII("Preferences"), &text)) continue;
    const auto prefs = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
    const std::string* id = prefs ? prefs->FindStringByDottedPath("crescent.profile_id") : nullptr;
    if (!id || id->empty() || !live.count(*id) || linked_ids.count(*id) || deleted_here.count({*id, folder})) continue;
    links.Append(base::DictValue().Set("local", folder).Set("remote", *id));
    linked_ids.insert(*id);
    linked_folders.insert(folder);
  }
  return base::WriteJson(links).value_or("[]");
}

std::vector<std::string> LinkedFolders(const std::string& links_json) {
  std::vector<std::string> folders;
  if (const auto answer = ReadDict(links_json)) {
    if (const base::ListValue* list = answer->FindList("links")) {
      for (const base::Value& value : *list) {
        if (const base::DictValue* one = value.GetIfDict()) folders.push_back(StrOf(*one, "local"));
      }
    }
  }
  return folders;
}

bool WriteStagedHubRecords(const base::FilePath& staged, const HubRecords& in) {
  bool ok = true;
  // The pairing's links, {folder, Hub Profile id}.
  std::vector<std::pair<std::string, std::string>> links;
  {
    const auto answer = ReadDict(in.links_json);
    if (answer && answer->FindBool("ok").value_or(false)) {
      if (const base::ListValue* list = answer->FindList("links")) {
        for (const base::Value& value : *list) {
          const base::DictValue* one = value.GetIfDict();
          if (!one) continue;
          const std::string local = StrOf(*one, "local"), remote = StrOf(*one, "remote");
          if (local.empty() || remote.empty() || !IsPlainFolderName(local)) continue;
          links.emplace_back(local, remote);
        }
      }
    } else {
      ok = false;
    }
  }
  // What this computer's own joined-computer record says it told the Hub becomes the record of what this Hub told its browser (the same format: SPEC-wise the same `Published`), and the ids
  // of what other devices made: both carried so that the new Hub's first publish sends nothing it should not.
  if (!CarryIds(in.client_dir, staged)) ok = false;
  if (!phone_sync::CarrySyncFile(in.client_dir, staged, kRemovalsFile)) ok = false;  // what has come of the person's deletions goes with the Hub (same vault)
  for (const char* name : {"published.json"}) {
    const base::FilePath from = in.client_dir.AppendASCII(name);
    if (!base::PathExists(from)) continue;
    std::string text;
    if (!base::ReadFileToString(from, &text) || text.empty()) {
      ok = false;
      continue;
    }
    if (std::string_view(name) == "published.json") {
      for (const auto& [local, remote] : links) {
        if (!in.gone_folders.count(local)) continue;
        const sync::ReleaseResult released = sync::ReleaseProfile(text, remote);
        if (released.error.empty()) text = released.record;
      }
    }
    if (!WriteWhole(staged.AppendASCII(name), text)) ok = false;
  }
  // The Profiles this Hub reads: the ones linked to a Hub Profile, by the Hub's id.
  if (!WriteWhole(staged.AppendASCII("profiles.json"), SerializeKnownProfiles(KnownFromLinks(links, in.gone_folders)))) ok = false;
  // What each device called itself: the earlier Hub's list, with that Hub in it and this computer out of it (it is the Hub: the list holds the others).
  {
    phone_sync::DeviceLabels labels = in.devices.empty() ? phone_sync::DeviceLabels() : phone_sync::ParseDeviceLabels(in.devices);
    labels = phone_sync::WithTreeLabels(std::move(labels), in.vault_tree);
    labels.erase(in.own_device);
    // The previous Hub keeps its name on the new Hub's list: what the Hub called itself, else what this list already held for it, else "Mac" or, for a PC, "Computer" (never an id or "Phone").
    if (!in.previous_hub.empty()) {
      const auto known = labels.find(in.previous_hub);
      const char* platform = in.previous_platform == "windows" ? "windows" : "macos";
      labels[in.previous_hub] = {phone_sync::FormerHubName(in.previous_name, known == labels.end() ? std::string_view() : std::string_view(known->second.name), platform), platform,
                                 known == labels.end() ? 0 : known->second.joined};
    }
    if (!WriteWhole(staged.AppendASCII("devices.json"), phone_sync::SerializeDeviceLabels(labels))) ok = false;
  }
  if (!in.deleted.empty() && ParseDeletedList(in.deleted)) {
    if (!WriteWhole(staged.AppendASCII("deleted-profiles.json"), in.deleted)) ok = false;
  }
  if (in.port > 0 && !WriteWhole(staged.AppendASCII("port"), base::NumberToString(in.port))) ok = false;
  return ok && WriteWhole(staged.AppendASCII(mac_sync::kStagedCompleteFile), "1");
}

bool FinishStagedClient(const base::FilePath& hub, const base::FilePath& partial, const base::FilePath& staging, const base::FilePath& user_data, const std::string& relationship) {
  // The markers a pairing of this account's slot has (desktop_sync_join.cc: it opens a folder that has them).
  return WriteWhole(partial.AppendASCII("account"), relationship) && WriteWhole(partial.AppendASCII("join-role"), "join\n") &&
         WriteWhole(partial.AppendASCII("enabled"), "enabled\n") && WriteWhole(partial.AppendASCII("first-join.json"), "{\"done\":true}") &&
         // The pending and rejoin pairs this Hub held go back as lists of the new client folder (and the guarded kept-apart folders), and are never links (LinksOfHub left them out).
         mac_sync::CarryToClient(hub, partial, user_data) && RenameFolder(partial, staging);
}

bool CopyHubRecords(const base::FilePath& hub, const base::FilePath& staging) {
  // What this Hub last told its browser and the ids it knows: the joined computer's own record, so that its first round sends nothing it should not and brings nothing back.
  if (!CarryIds(hub, staging)) return false;
  if (!phone_sync::CarrySyncFile(hub, staging, kRemovalsFile)) return false;
  for (const char* name : {"published.json"}) {
    const base::FilePath from = hub.AppendASCII(name);
    if (!base::PathExists(from)) continue;
    std::string text;
    if (!base::ReadFileToString(from, &text) || text.empty() || !WriteWhole(staging.AppendASCII(name), text)) return false;
  }
  return WriteWhole(staging.AppendASCII(kRecordsDone), "1");
}

bool PlaceStagedClient(const base::FilePath& staging, const base::FilePath& client) {
  if (base::PathExists(client)) return false;  // never written over
  return RenameFolder(staging, client);
}

bool SetHubAside(const base::FilePath& hub, const base::FilePath& retired) {
  if (!base::PathExists(hub)) return true;
  if (base::PathExists(retired) || base::IsLink(hub)) return false;
  return RenameFolder(hub, retired);
}

bool HoldsHubStores(const base::FilePath& hub) {
  return base::PathExists(hub.AppendASCII("hub.sqlite")) || base::PathExists(hub.AppendASCII("device.sqlite"));
}

bool SetAsideFolder(const base::FilePath& hub, const base::FilePath& aside) {
  if (!base::PathExists(hub)) return true;
  base::FilePath to = aside;
  for (int n = 2; base::PathExists(to) && n < 100; ++n) to = base::FilePath(aside.value() + base::FilePath::FromASCII("-" + base::NumberToString(n)).value());
  return !base::PathExists(to) && RenameFolder(hub, to);
}

DemoteDisk ReadDemoteFiles(const base::FilePath& user_data, const std::string& move_id, const std::string& stamp, const std::string& account) {
  DemoteDisk disk;
  disk.hub_folder = base::PathExists(user_data.AppendASCII(kHubFolder));
  disk.hub_stores = HoldsHubStores(user_data.AppendASCII(kHubFolder));
  disk.retired_hub = base::PathExists(user_data.AppendASCII(RetiredHubFolder(stamp)));
  const base::FilePath staging = user_data.AppendASCII(StagedClientFolder(move_id));
  disk.staging_folder = base::PathExists(staging);
  disk.records_copied = base::PathExists(staging.AppendASCII(kRecordsDone));
  disk.client_folder = base::PathExists(user_data.AppendASCII(ClientFolderOf(account)).AppendASCII("replica.sqlite"));
  return disk;
}

void ReadDemotePrefs(PrefService* local, const std::string& account, const std::string& relationship, DemoteDisk* disk) {
  const cloud::SlotRef ref = cloud::AccountSlot(local, account, "");
  disk->slot = cloud::IsMine(ref.kind) && ref.slot.relationship == relationship && cloud::SlotJoined(ref.slot);
  disk->owner_cleared = local->GetString(kHubOwnerPref).empty();
  disk->vpn_cleared = local->GetDict(kHubVpnPref).empty();
}

bool DemotePrefStep(PrefService* local, DemoteStep step, const std::string& account, const std::string& relationship) {
  switch (step) {
    case DemoteStep::kWriteSlot: {
      cloud::ReplicaSlot slot;
      slot.key = cloud::ReplicaSlotKey(account);
      slot.folder = ClientFolderOf(account);
      slot.relationship = relationship;
      slot.joined = slot.relationship;  // the first full pull is the Hub's own state: joined
      cloud::SaveSlot(local, slot);
      local->CommitPendingWrite();
      return !slot.key.empty();
    }
    case DemoteStep::kClearOwner:
      local->ClearPref(kHubOwnerPref);
      local->CommitPendingWrite();
      return true;
    case DemoteStep::kClearVpn:
      local->ClearPref(kHubVpnPref);
      local->CommitPendingWrite();
      return true;
    default:
      return false;
  }
}

SwapDisk ReadSwapFiles(const base::FilePath& user_data, const std::string& account, const std::string& staged, const std::string& stamp) {
  SwapDisk disk;
  disk.client_folder = base::PathExists(user_data.AppendASCII(ClientFolderOf(account)));
  disk.retired_client = base::PathExists(user_data.AppendASCII(cloud::RetiredClientFolder(stamp)));
  disk.staged_folder = base::PathExists(user_data.AppendASCII(staged));
  disk.hub_folder = base::PathExists(user_data.AppendASCII(kHubFolder));
  disk.hub_stores = HoldsHubStores(user_data.AppendASCII(kHubFolder));
  disk.stale_aside = base::PathExists(user_data.AppendASCII(StaleHubRecordsFolder(stamp)));
  disk.enabled_mark = base::PathExists(user_data.AppendASCII(kHubFolder).AppendASCII("enabled"));
  return disk;
}

void ReadSwapPrefs(PrefService* local, const std::string& account, SwapDisk* disk) {
  disk->slot = cloud::IsMine(cloud::AccountSlot(local, account, "").kind);
  disk->owner_set = local->GetString(kHubOwnerPref) == account;
  disk->vpn_cleared = local->GetDict(kHubVpnPref).empty();
}

bool PlaceStagedHub(const base::FilePath& staged, const base::FilePath& hub, const base::FilePath& retired_client) {
  // The marker says the lists travelled, so that the Hub's start does not carry them again (mac_sync_policy.h: the invariant; a pair whose folder the Hub's own links name is not held). A
  // repeat of the step writes the same.
  if (base::PathExists(hub)) return false;
  std::set<std::string> linked;
  if (std::string known_text; base::ReadFileToString(staged.AppendASCII("profiles.json"), &known_text)) {
    for (const auto& entry : ParseKnownProfiles(known_text).folders) linked.insert(entry.second);
  }
  return mac_sync::CarryToHub(retired_client, staged, linked) && mac_sync::MarkHeldCarried(staged) && RenameFolder(staged, hub);
}

bool WriteEnabledMark(const base::FilePath& hub) { return WriteWhole(hub.AppendASCII("enabled"), "1"); }

bool SwapPrefStep(PrefService* local, SwapStep step, const std::string& account) {
  switch (step) {
    case SwapStep::kSetOwner:
      local->SetString(kHubOwnerPref, account);
      local->CommitPendingWrite();
      return true;
    case SwapStep::kClearVpn:
      local->ClearPref(kHubVpnPref);  // it named the old Hub's address
      local->CommitPendingWrite();
      return true;
    default:
      return false;
  }
}

}  // namespace crescent::hub_move
