// Copyright 2026 Crescent Authors. MIT License.
// Which account's library each Profile of this computer has synced, read from what sync itself left in the user data folder (workspace_prefs.h: kSyncedAccountsPref).
//
// A build writes that map as it syncs (mac_sync.cc: NoteSynced). A released build did not, so a person who synced one account, signed out, upgraded and signed in with
// another would be asked the ordinary merge question, and could put the first account's pages into the second's library. So at each start the map is filled from the
// saved pairings (and the folders made for one that is not saved), their records, their link lists and the links their replicas hold, before anything is linked or added to a library.
//
// A file that is not there says nothing. A file that is there and cannot be read might have named any Profile that nothing else names, so until it can be read such a Profile
// is taken for the owner of that file's pairing or Hub: it syncs as before for them, and is kept apart from every other account. That ends without waiting: the owner of a
// pairing or of the Hub is written down (the folder may be deleted later), and where no owner can be named (a set-aside copy) it is only held, and looked at again at the next start.
//
// Header only, and the reading blocks: off the UI thread.
#ifndef CRESCENT_SYNCED_ACCOUNTS_H_
#define CRESCENT_SYNCED_ACCOUNTS_H_

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/json/json_reader.h"
#include "base/values.h"
#include "crescent/mac_sync_policy.h"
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

// The Profile folders each saved pairing's replica names as linked, by client folder: nullopt when there is a replica and it cannot be read; no entry when it was not asked.
using SavedLinks = std::map<std::string, std::optional<std::vector<std::string>>>;

// What one look found.
struct SyncedScan {
  std::map<std::string, std::string> found;      // Profile folder -> the account whose library it has synced, or kUnknownAccount: written down (FillSyncedAccounts)
  std::map<std::string, std::string> unsettled;  // held as if it were, while a set-aside copy cannot be read; never written down (the copy stays, and the next start looks again)
  bool complete = true;                          // every file that was there could be read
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

enum class FileState { kMissing, kRead, kUnreadable };

inline FileState ReadWhole(const base::FilePath& file, std::string* text) {
  {
    base::File open(file, base::File::FLAG_OPEN | base::File::FLAG_READ);
    if (!open.IsValid()) return open.error_details() == base::File::FILE_ERROR_NOT_FOUND ? FileState::kMissing : FileState::kUnreadable;
  }
  return base::ReadFileToStringWithMaxSize(file, text, 128 * 1024 * 1024) ? FileState::kRead : FileState::kUnreadable;
}

// A sync folder (a pairing's, a Hub's, or one set aside): the Profiles its record names, by their Hub ids, and the folders its link lists name. False when a file that is
// there could not be read whole.
inline bool ReadSyncFolder(const base::FilePath& folder, const std::string& account, const std::map<std::string, std::vector<std::string>>& folders_of_id,
                           std::map<std::string, Claims>* claims) {
  bool whole = true;
  std::string record;
  const FileState state = ReadWhole(folder.AppendASCII("published.json"), &record);
  if (state == FileState::kUnreadable) whole = false;
  if (state == FileState::kRead) {
    // (Also a record that is not whole: the rows of it that can be read still say whose pages these are.) A record of no bytes is one that was cut short: Readable() takes "" for
    // a file that is not there, and this one is.
    if (record.empty() || !sync::Published::Readable(record)) whole = false;
    for (const auto& [id, entry] : sync::Published::Parse(record).entries) {
      if (entry.type != "profile") continue;
      if (const auto found = folders_of_id.find(id); found != folders_of_id.end()) {
        for (const std::string& profile : found->second) Claim(claims, profile, account);
      }
    }
  }
  // Links a rejoin keeps, and Profiles made for the library that were not linked yet: {"links":[{"folder","remote"}]}.
  for (const char* name : {"relink-profiles.json", "pending-links.json"}) {
    std::string text;
    const FileState list_state = ReadWhole(folder.AppendASCII(name), &text);
    if (list_state == FileState::kMissing) continue;
    const auto read = list_state == FileState::kRead ? base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC) : std::nullopt;
    if (!read) {
      whole = false;
      continue;
    }
    const base::ListValue* links = read->FindList("links");
    if (!links) continue;
    for (const base::Value& value : *links) {
      const base::DictValue* link = value.GetIfDict();
      const std::string* profile = link ? link->FindString("folder") : nullptr;
      if (profile && !profile->empty()) Claim(claims, *profile, account);
    }
  }
  return whole;
}

// Who a folder is taken for. An account that can be named stands, whatever else synced it without saying whose it was (a set-aside copy of its own, mostly).
inline std::map<std::string, std::string> Owners(const std::map<std::string, Claims>& claims) {
  std::map<std::string, std::string> out;
  for (const auto& [folder, claim] : claims) {
    if (claim.accounts.size() == 1) out[folder] = *claim.accounts.begin();
    else if (claim.accounts.size() > 1 || claim.unnamed) out[folder] = kUnknownAccount;
  }
  return out;
}

}  // namespace synced_accounts_internal

// Profile folder -> the account whose library it has synced, or kUnknownAccount (also when more than one account claims it). Folders nothing claims are not listed. `links`:
// what the saved pairings' replicas name (SavedLinks).
inline SyncedScan ScanSyncedAccounts(const base::FilePath& user_data, const SavedPairings& pairings, const SavedLinks& links = {}) {
  namespace internal = synced_accounts_internal;
  // Which folder holds which Hub id (crescent.profile_id), and the folders set aside.
  std::map<std::string, std::vector<std::string>> folders_of_id;
  std::set<std::string> with_id, unread;  // Profiles that have synced under some id; Profiles whose id cannot be read
  std::vector<base::FilePath> retired;
  // Folders made for an account's pairing that none is recorded for: a rejoin stages the old links there (desktop_sync_join.cc: SetAsideRevoked) before the new pairing is
  // saved, and the browser may quit between the two. The folder's name says whose it is.
  std::vector<std::pair<std::string, std::string>> unrecorded;  // (folder, account)
  base::FileEnumerator folders(user_data, /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath folder = folders.Next(); !folder.empty(); folder = folders.Next()) {
    const std::string name = folder.BaseName().AsUTF8Unsafe();
    if (name.starts_with("Crescent Retired Hub ") || name.starts_with("Crescent Retired Client ")) {
      retired.push_back(folder);
      continue;
    }
    if (const std::string account = cloud::AccountOfSlotFolder(name); !account.empty()) {
      if (std::ranges::none_of(pairings.clients, [&name](const auto& client) { return client.first == name; })) unrecorded.emplace_back(name, account);
      continue;
    }
    std::string text;
    const internal::FileState state = internal::ReadWhole(folder.AppendASCII("Preferences"), &text);
    if (state == internal::FileState::kMissing) continue;
    const auto preferences = state == internal::FileState::kRead ? base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC) : std::nullopt;
    if (!preferences) {
      unread.insert(name);
      continue;
    }
    if (const std::string* id = preferences->FindStringByDottedPath("crescent.profile_id"); id && !id->empty()) {
      folders_of_id[*id].push_back(name);
      with_id.insert(name);
    }
  }
  // The pairings and the Hub first, then the set-aside copies, which name no owner.
  struct Source {
    base::FilePath folder;
    std::string account;
    bool set_aside = false, whole = true;
  };
  std::vector<Source> sources;
  for (const auto& [folder, account] : pairings.clients) sources.push_back({user_data.AppendASCII(folder), account});
  for (const auto& [folder, account] : unrecorded) sources.push_back({user_data.AppendASCII(folder), account});
  if (base::PathExists(user_data.AppendASCII("Crescent Sync"))) sources.push_back({user_data.AppendASCII("Crescent Sync"), pairings.hub_owner});
  for (const base::FilePath& folder : retired) sources.push_back({folder, std::string(), /*set_aside=*/true});
  std::map<std::string, internal::Claims> claims;
  for (Source& source : sources) {
    source.whole = internal::ReadSyncFolder(source.folder, source.account, folders_of_id, &claims);
    const auto found = links.find(source.folder.BaseName().AsUTF8Unsafe());
    if (source.set_aside || found == links.end()) continue;
    if (!found->second) {
      source.whole = false;
      continue;
    }
    for (const std::string& profile : *found->second) internal::Claim(&claims, profile, source.account);
  }
  // What nothing readable names may be named by what cannot be read.
  SyncedScan out;
  std::map<std::string, internal::Claims> written, held;
  std::set<std::string> candidates = with_id;
  candidates.insert(unread.begin(), unread.end());
  for (const Source& source : sources) {
    if (!source.whole || !unread.empty()) out.complete = false;
    for (const std::string& profile : candidates) {
      if (claims.contains(profile) || (source.whole && !unread.contains(profile))) continue;
      internal::Claim(source.set_aside ? &held : &written, profile, source.account);
    }
  }
  claims.insert(written.begin(), written.end());
  out.found = internal::Owners(claims);
  for (auto& [folder, account] : internal::Owners(held)) {
    if (!out.found.contains(folder)) out.unsettled[folder] = std::move(account);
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

// The Profile folders the Hub of `hub_owner` neither reads nor writes: they hold another account's library (mac_sync_policy.h: HoldsAnotherAccountsLibrary). `map` is
// crescent.synced_accounts and `unsettled` a scan's (SyncedScan). `published` are the folders this Hub already has as its own: one of those whose owner cannot be named is
// the Hub's library itself (a Hub used before it had an account). A Hub with no account keeps nothing apart.
inline std::set<std::string> FoldersKeptFromHub(const base::DictValue& map, const std::map<std::string, std::string>& unsettled, const std::string& hub_owner,
                                                const std::set<std::string>& published) {
  std::set<std::string> out;
  const auto judge = [&](const std::string& folder, const std::string& synced) {
    if (HoldsAnotherAccountsLibrary(synced, hub_owner) && !(synced == kUnknownAccount && published.contains(folder))) out.insert(folder);
  };
  for (const auto [folder, account] : map) {
    if (account.is_string()) judge(folder, account.GetString());
  }
  for (const auto& [folder, account] : unsettled) {
    if (!map.FindString(folder)) judge(folder, account);
  }
  return out;
}

}  // namespace crescent::mac_sync

#endif  // CRESCENT_SYNCED_ACCOUNTS_H_
