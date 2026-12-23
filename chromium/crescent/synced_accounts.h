// Copyright 2026 Crescent Authors. MIT License.
// Which account's library each Profile of this computer has synced, read from what sync itself left in the user data folder (workspace_prefs.h: kSyncedAccountsPref).
//
// A build writes that map as it syncs (mac_sync.cc: NoteSynced). A released build did not, so a person who synced one account, signed out, upgraded and signed in with
// another would be asked the ordinary merge question, and could put the first account's pages into the second's library. So at each start the map is filled from the
// saved pairings, their records and their link lists, before anything is linked or added to a library.
//
// Header only, and the reading blocks: off the UI thread.
#ifndef CRESCENT_SYNCED_ACCOUNTS_H_
#define CRESCENT_SYNCED_ACCOUNTS_H_

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/json/json_reader.h"
#include "base/values.h"
#include "crescent/replica_slots.h"
#include "native/core/sync/publisher.h"

namespace crescent::mac_sync {

// The owner of a library this computer synced and cannot name. No account's id, so every account takes such a Profile for another's (mac_sync_policy.h:
// HoldsAnotherAccountsLibrary): kept apart, never merged by default.
inline constexpr char kUnknownAccount[] = "?";

// What Local State says of the pairings saved here.
struct SavedPairings {
  std::vector<std::pair<std::string, std::string>> clients;  // (client folder, account id; "" when not recorded)
  std::string hub_owner;                                     // the account this computer's Hub belongs to, "" when not recorded
};

// `slots` is crescent.account_replicas; `legacy` the pairing saved before slots.
inline SavedPairings PairingsIn(const base::DictValue& slots, const cloud::LegacyReplica& legacy, const std::string& hub_owner) {
  SavedPairings out;
  out.hub_owner = hub_owner;
  std::set<std::string> folders;
  for (const auto entry : slots) {
    if (const auto slot = cloud::ReadSlot(slots, entry.first)) {
      out.clients.emplace_back(slot->folder, cloud::AccountOfSlotKey(slot->key));
      folders.insert(slot->folder);
    }
  }
  if (!legacy.relationship.empty() && !folders.contains(cloud::kLegacyClientFolder)) out.clients.emplace_back(cloud::kLegacyClientFolder, legacy.owner);
  return out;
}

namespace synced_accounts_internal {

// Who claims a Profile folder: the accounts that can be named, and whether something synced it for one that cannot.
struct Claims {
  std::set<std::string> accounts;
  bool unnamed = false;
};

inline void Claim(std::map<std::string, Claims>* claims, const std::string& folder, const std::string& account) {
  Claims& one = (*claims)[folder];
  if (account.empty()) one.unnamed = true;
  else one.accounts.insert(account);
}

inline std::optional<base::DictValue> ReadObject(const base::FilePath& file) {
  std::string text;
  if (!base::ReadFileToStringWithMaxSize(file, &text, 128 * 1024 * 1024)) return std::nullopt;
  return base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
}

// A sync folder (a pairing's, a Hub's, or one set aside): the Profiles its record names, by their Hub ids, and the folders its link lists name.
inline void ReadSyncFolder(const base::FilePath& folder, const std::string& account, const std::map<std::string, std::vector<std::string>>& folders_of_id,
                           std::map<std::string, Claims>* claims) {
  std::string record;
  // (Also a record that is not whole: the rows of it that can be read still say whose pages these are.)
  if (base::ReadFileToStringWithMaxSize(folder.AppendASCII("published.json"), &record, 128 * 1024 * 1024)) {
    for (const auto& [id, entry] : sync::Published::Parse(record).entries) {
      if (entry.type != "profile") continue;
      if (const auto found = folders_of_id.find(id); found != folders_of_id.end()) {
        for (const std::string& profile : found->second) Claim(claims, profile, account);
      }
    }
  }
  // Links a rejoin keeps, and Profiles made for the library that were not linked yet: {"links":[{"folder","remote"}]}.
  for (const char* name : {"relink-profiles.json", "pending-links.json"}) {
    const auto read = ReadObject(folder.AppendASCII(name));
    const base::ListValue* links = read ? read->FindList("links") : nullptr;
    if (!links) continue;
    for (const base::Value& value : *links) {
      const base::DictValue* link = value.GetIfDict();
      const std::string* profile = link ? link->FindString("folder") : nullptr;
      if (profile && !profile->empty()) Claim(claims, *profile, account);
    }
  }
}

}  // namespace synced_accounts_internal

// Profile folder -> the account whose library it has synced, or kUnknownAccount (also when more than one account claims it). Folders nothing claims are not listed.
inline std::map<std::string, std::string> ReadSyncedAccounts(const base::FilePath& user_data, const SavedPairings& pairings) {
  namespace internal = synced_accounts_internal;
  // Which folder holds which Hub id (crescent.profile_id), and the folders set aside.
  std::map<std::string, std::vector<std::string>> folders_of_id;
  std::vector<base::FilePath> retired;
  base::FileEnumerator folders(user_data, /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath folder = folders.Next(); !folder.empty(); folder = folders.Next()) {
    const std::string name = folder.BaseName().AsUTF8Unsafe();
    if (name.starts_with("Crescent Retired Hub ") || name.starts_with("Crescent Retired Client ")) {
      retired.push_back(folder);
      continue;
    }
    const auto preferences = internal::ReadObject(folder.AppendASCII("Preferences"));
    if (!preferences) continue;
    if (const std::string* id = preferences->FindStringByDottedPath("crescent.profile_id"); id && !id->empty()) folders_of_id[*id].push_back(name);
  }
  std::map<std::string, internal::Claims> claims;
  for (const auto& [folder, account] : pairings.clients) {
    internal::ReadSyncFolder(user_data.AppendASCII(folder), account, folders_of_id, &claims);
  }
  internal::ReadSyncFolder(user_data.AppendASCII("Crescent Sync"), pairings.hub_owner, folders_of_id, &claims);
  for (const base::FilePath& folder : retired) internal::ReadSyncFolder(folder, std::string(), folders_of_id, &claims);
  std::map<std::string, std::string> out;
  for (const auto& [folder, claim] : claims) {
    // An account that can be named stands, whatever else synced it without saying whose it was (a set-aside copy of its own, mostly).
    if (claim.accounts.size() == 1) out[folder] = *claim.accounts.begin();
    else if (claim.accounts.size() > 1 || claim.unnamed) out[folder] = kUnknownAccount;
  }
  return out;
}

// Adds what was found to the map. An account already written down stays; an unknown owner gives way to one that can be named. True when the map changed.
inline bool FillSyncedAccounts(base::DictValue* map, const std::map<std::string, std::string>& found) {
  bool changed = false;
  for (const auto& [folder, account] : found) {
    const std::string* known = map->FindString(folder);
    if (known && (*known != kUnknownAccount || account == kUnknownAccount)) continue;
    map->Set(folder, account);
    changed = true;
  }
  return changed;
}

}  // namespace crescent::mac_sync

#endif  // CRESCENT_SYNCED_ACCOUNTS_H_
