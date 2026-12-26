// Copyright 2026 Crescent Authors. MIT License.
// Which account's library each Profile of this computer has synced, read from what sync itself left in the user data folder (workspace_prefs.h: kSyncedAccountsPref).
//
// A build writes that map as it syncs (mac_sync.cc: NoteSynced). A released build did not, so a person who synced one account, signed out, upgraded and signed in with
// another would be asked the ordinary merge question, and could put the first account's pages into the second's library. So at each start the map is filled from the
// saved pairings (and the folders made for one that is not saved), their records, their link lists and the links their replicas hold, before anything is linked or added to a library.
//
// A file that is not there says nothing. A file that is there and cannot be read might have named any Profile that nothing else names, so until it can be read such a Profile
// is taken for the owner of that file's pairing or Hub: it syncs as before for them, and is kept apart from every other account. That is a guess, and is never written down: a
// file another program holds for a moment would name a Profile for ever. It is held for this look and made again by the next, until the file is read or is gone.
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
#include "base/files/important_file_writer.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/values.h"
#include "crescent/mac_sync_policy.h"
#include "crescent/private_folder.h"
#include "crescent/replica_slots.h"
#include "native/core/sync/publisher.h"

namespace crescent::mac_sync {

// The owner of a library this computer synced and cannot name. No account's id, so every account takes such a Profile for another's (mac_sync_policy.h:
// HoldsAnotherAccountsLibrary): kept apart, never merged by default.
inline constexpr char kUnknownAccount[] = "?";

// Written into a folder before it is set aside, so that it goes with it in the one rename: whose what is in it is, which its files alone no longer say once it is set aside.
// A Hub's says whose each Profile is that nothing but it had synced: {"owners":{folder:account}}. A pairing's says whose it was and what it had linked, which its replica
// (not read once set aside) may alone have named: {"account":id,"links":[{"folder","remote"}]}.
inline constexpr char kSetAsideFile[] = "set-aside.json";

// What Local State says of the pairings saved here.
struct SavedPairings {
  std::vector<std::pair<std::string, std::string>> clients;  // (client folder, account id; "" when not recorded)
  std::string hub_owner;                                     // the account this computer's Hub belongs to, "" when not recorded
  bool without_hub = false;                                  // what this computer's Hub holds is the question (JudgeHubClaim), not one of the answers
  std::vector<std::pair<std::string, std::string>> relationships;  // (relationship, account id) of the same pairings: WithSetAsidePairings
  // The set-aside pairings whose binding file WithSetAsidePairings read, or found there was none. nullopt: it has not looked. A scan does not read the file again: one that
  // could not be read then has not been matched, and its replica has not been asked, however readable it is by now.
  std::optional<std::set<std::string>> bindings_read;
};

// The Profile folders each saved pairing's replica names as linked, by client folder: nullopt when there is a replica and it cannot be read; no entry when it was not asked.
using SavedLinks = std::map<std::string, std::optional<std::vector<std::string>>>;

// What one look found.
struct SyncedScan {
  std::map<std::string, std::string> found;      // Profile folder -> the account whose library it has synced, or kUnknownAccount: written down (FillSyncedAccounts)
  std::map<std::string, std::string> unsettled;  // held as if it were, while a file cannot be read; never written down (the next look makes it again, or not). Never a folder of `found`.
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
      out.relationships.emplace_back(slot->relationship, cloud::AccountOfSlotKey(slot->key));
      folders.insert(slot->folder);
    }
  }
  if (!legacy.relationship.empty() && !folders.contains(cloud::kLegacyClientFolder)) out.clients.emplace_back(cloud::kLegacyClientFolder, legacy.owner);
  if (!legacy.relationship.empty()) out.relationships.emplace_back(legacy.relationship, legacy.owner);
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

// What kSetAsideFile says. `readable` false: it is there and cannot be read, and might name anybody.
struct SetAsideRecord {
  std::map<std::string, std::string> owners;  // Profile folder -> account
  std::string account;                        // whose pairing it was
  std::vector<std::string> links;             // the Profile folders that pairing had linked
  bool readable = true;
};

inline SetAsideRecord ReadSetAsideRecord(const base::FilePath& folder) {
  SetAsideRecord out;
  std::string text;
  const FileState state = ReadWhole(folder.AppendASCII(kSetAsideFile), &text);
  if (state == FileState::kMissing) return out;
  const auto read = state == FileState::kRead ? base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC) : std::nullopt;
  if (!read) {
    out.readable = false;
    return out;
  }
  if (const std::string* account = read->FindString("account")) out.account = *account;
  if (const base::DictValue* owners = read->FindDict("owners")) {
    for (const auto [profile, account] : *owners) {
      if (account.is_string() && !account.GetString().empty()) out.owners[profile] = account.GetString();
    }
  }
  if (const base::ListValue* links = read->FindList("links")) {
    for (const base::Value& value : *links) {
      const base::DictValue* link = value.GetIfDict();
      const std::string* profile = link ? link->FindString("folder") : nullptr;
      if (profile && !profile->empty()) out.links.push_back(*profile);
    }
  }
  return out;
}

// A sync folder (a pairing's, a Hub's, or one set aside): the Profiles its record names, by their Hub ids, and the folders its link lists name. `set_aside` is its
// kSetAsideFile, read by the caller. False when a file that is there could not be read whole.
inline bool ReadSyncFolder(const base::FilePath& folder, const std::string& account, const SetAsideRecord& set_aside,
                           const std::map<std::string, std::vector<std::string>>& folders_of_id, std::map<std::string, Claims>* claims) {
  bool whole = set_aside.readable;
  for (const std::string& profile : set_aside.links) Claim(claims, profile, account);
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

// The Profile folders of this computer, by what each says of its Hub id (crescent.profile_id), and the folders beside them that hold sync files of their own.
struct ProfileFolders {
  std::map<std::string, std::vector<std::string>> of_id;  // Hub id -> the folders that hold it
  std::set<std::string> with_id, unread;                  // Profiles that have synced under some id; Profiles whose id cannot be read
  std::vector<base::FilePath> retired;                    // set aside
  // Folders made for an account's pairing that none is recorded for: a rejoin stages the old links there (desktop_sync_join.cc: SetAsideRevoked) before the new pairing is
  // saved, and the browser may quit between the two. The folder's name says whose it is.
  std::vector<std::pair<std::string, std::string>> accounts;  // (folder, account)
};

inline ProfileFolders FindProfileFolders(const base::FilePath& user_data) {
  ProfileFolders out;
  base::FileEnumerator folders(user_data, /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath folder = folders.Next(); !folder.empty(); folder = folders.Next()) {
    const std::string name = folder.BaseName().AsUTF8Unsafe();
    if (name.starts_with("Crescent Retired Hub ") || name.starts_with("Crescent Retired Client ")) {
      out.retired.push_back(folder);
      continue;
    }
    if (const std::string account = cloud::AccountOfSlotFolder(name); !account.empty()) {
      out.accounts.emplace_back(name, account);
      continue;
    }
    std::string text;
    const FileState state = ReadWhole(folder.AppendASCII("Preferences"), &text);
    if (state == FileState::kMissing) continue;
    const auto preferences = state == FileState::kRead ? base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC) : std::nullopt;
    if (!preferences) {
      out.unread.insert(name);
      continue;
    }
    if (const std::string* id = preferences->FindStringByDottedPath("crescent.profile_id"); id && !id->empty()) {
      out.of_id[*id].push_back(name);
      out.with_id.insert(name);
    }
  }
  return out;
}

}  // namespace synced_accounts_internal

// The record of a Hub that is set aside (kSetAsideFile), "" when there is nothing to say.
inline std::string HubSetAsideRecord(const std::map<std::string, std::string>& owners) {
  if (owners.empty()) return std::string();
  base::DictValue all;
  for (const auto& [folder, account] : owners) all.Set(folder, account);
  return base::WriteJson(base::DictValue().Set("owners", std::move(all))).value_or(std::string());
}

// The record of a pairing that is set aside, "" when there is nothing to say.
inline std::string ClientSetAsideRecord(const std::string& account, const base::ListValue& links) {
  if (account.empty() && links.empty()) return std::string();
  base::DictValue record;
  if (!account.empty()) record.Set("account", account);
  if (!links.empty()) record.Set("links", links.Clone());
  return base::WriteJson(record).value_or(std::string());
}

// Writes `record` into `folder` ("" removes one an earlier try left). False when it could not be: the folder is then not to be set aside.
inline bool WriteSetAsideRecord(const base::FilePath& folder, const std::string& record) {
  const base::FilePath file = folder.AppendASCII(kSetAsideFile);
  return record.empty() ? base::DeleteFile(file) : base::ImportantFileWriter::WriteFileAtomically(file, record, "CrescentSetAside");
}

// Sets `folder` aside as `to`, with its record inside it first. False: it is where it was.
inline bool SetAsideFolder(const base::FilePath& folder, const base::FilePath& to, const std::string& record) {
  if (!WriteSetAsideRecord(folder, record)) return false;
  if (base::ReplaceFile(folder, to, nullptr)) return true;
  base::DeleteFile(folder.AppendASCII(kSetAsideFile));  // (it stays in use: the record would be of another time when it is set aside)
  return false;
}

// Sets a pairing's folder aside as `to`. Its record goes into it first: whose it was, and what it had linked, by its store (`saved`: {"links":[{"folder","remote"}]} or "") and
// by its list of Profiles not linked yet. `links` gets those pairs, for the next pairing. False: the folder is where it was.
inline bool SetAsideClient(const base::FilePath& from, const base::FilePath& to, const std::string& account, const std::string& saved, base::ListValue* links) {
  std::string pending;
  if (!base::ReadFileToString(from.AppendASCII(kPendingFile), &pending)) pending.clear();
  for (const std::string* text : std::initializer_list<const std::string*>{&saved, &pending}) {
    const auto read = base::JSONReader::ReadDict(*text, base::JSON_PARSE_RFC);
    const base::ListValue* list = read ? read->FindList("links") : nullptr;
    if (!list) continue;
    for (const base::Value& value : *list) links->Append(value.Clone());
  }
  if (!WriteSetAsideRecord(from, ClientSetAsideRecord(account, *links))) return false;
  if (RenameFolder(from, to)) return true;
  base::DeleteFile(from.AppendASCII(kSetAsideFile));
  return false;
}

// A pairing set aside by a build that wrote no record into it, while this computer still has it saved (a rejoin cut short right after the rename): its binding file names the
// relationship, so whose it was is known, and it is read like a saved pairing, its replica's links too. One whose relationship nothing here has saved stays unnamed.
inline SavedPairings WithSetAsidePairings(const base::FilePath& user_data, SavedPairings pairings) {
  namespace internal = synced_accounts_internal;
  pairings.bindings_read.emplace();
  base::FileEnumerator folders(user_data, /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath folder = folders.Next(); !folder.empty(); folder = folders.Next()) {
    const std::string name = folder.BaseName().AsUTF8Unsafe();
    if (!name.starts_with("Crescent Retired Client ")) continue;
    std::string relationship;
    const internal::FileState state = internal::ReadWhole(folder.AppendASCII("account"), &relationship);
    if (state == internal::FileState::kUnreadable) continue;
    pairings.bindings_read->insert(name);
    if (state == internal::FileState::kMissing) continue;
    for (const auto& [saved, account] : pairings.relationships) {
      if (saved != relationship) continue;
      pairings.clients.emplace_back(name, account);
      break;
    }
  }
  return pairings;
}

namespace synced_accounts_internal {

// ScanSyncedAccounts, with the Profile folders already read.
inline SyncedScan ScanFolders(const base::FilePath& user_data, const ProfileFolders& folders, SavedPairings pairings, const SavedLinks& links) {
  namespace internal = synced_accounts_internal;
  if (!pairings.bindings_read) pairings = WithSetAsidePairings(user_data, std::move(pairings));
  // The pairings and the Hub first, then the set-aside copies, which name no owner but for what their record says (kSetAsideFile).
  struct Source {
    base::FilePath folder;
    std::string account;
    bool set_aside = false, whole = true, record_lost = false;
    std::optional<SetAsideRecord> record;  // read already
  };
  std::vector<Source> sources;
  for (const auto& [folder, account] : pairings.clients) sources.push_back({user_data.AppendASCII(folder), account});
  for (const auto& [folder, account] : folders.accounts) {
    if (std::ranges::none_of(pairings.clients, [&folder](const auto& client) { return client.first == folder; })) sources.push_back({user_data.AppendASCII(folder), account});
  }
  if (!pairings.without_hub && base::PathExists(user_data.AppendASCII("Crescent Sync"))) sources.push_back({user_data.AppendASCII("Crescent Sync"), pairings.hub_owner});
  std::map<std::string, internal::Claims> claims;
  for (const base::FilePath& folder : folders.retired) {
    const internal::SetAsideRecord record = internal::ReadSetAsideRecord(folder);
    for (const auto& [profile, owner] : record.owners) internal::Claim(&claims, profile, owner);
    // (its binding file held by another program, or set aside since WithSetAsidePairings looked: it may be a saved pairing's at the next look)
    const std::string name = folder.BaseName().AsUTF8Unsafe();
    const bool lost = !record.readable || (name.starts_with("Crescent Retired Client ") && !pairings.bindings_read->contains(name));
    // (A saved pairing's by its binding file is among the sources already, and is read once.)
    const auto saved = std::ranges::find_if(sources, [&folder](const Source& source) { return source.folder.BaseName() == folder.BaseName(); });
    if (saved != sources.end()) {
      if (saved->account.empty()) saved->account = record.account;
      saved->record_lost = lost;
      saved->record = record;
      continue;
    }
    sources.push_back({folder, record.account, /*set_aside=*/true, /*whole=*/true, /*record_lost=*/lost, record});
  }
  for (Source& source : sources) {
    const SetAsideRecord record = source.record ? *source.record : internal::ReadSetAsideRecord(source.folder);
    source.whole = internal::ReadSyncFolder(source.folder, source.account, record, folders.of_id, &claims) && !source.record_lost;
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
  std::map<std::string, internal::Claims> guessed;
  std::set<std::string> candidates = folders.with_id;
  candidates.insert(folders.unread.begin(), folders.unread.end());
  for (const Source& source : sources) {
    if (!source.whole || !folders.unread.empty()) out.complete = false;
    for (const std::string& profile : candidates) {
      if (claims.contains(profile) || (source.whole && !folders.unread.contains(profile))) continue;
      internal::Claim(&guessed, profile, source.account);
    }
  }
  out.found = internal::Owners(claims);
  out.unsettled = internal::Owners(guessed);  // (only Profiles nothing names: none of them is in `found`)
  // (a guess is no better than a name while a set-aside copy that may be anybody's is not read)
  if (std::ranges::any_of(sources, &Source::record_lost)) {
    for (auto& [folder, account] : out.unsettled) account = kUnknownAccount;
  }
  // A name is written down only when nothing unread could name another account for the same Profile: what is written stays (FillSyncedAccounts), so a later look that could
  // read the other claim would change nothing. Until then the Profile is held as nobody can tell whose.
  for (auto named = out.found.begin(); named != out.found.end();) {
    const bool contested = named->second != kUnknownAccount && std::ranges::any_of(sources, [&](const Source& source) {
      return source.record_lost || (!source.account.empty() && source.account != named->second && (!source.whole || folders.unread.contains(named->first)));
    });
    if (!contested) {
      ++named;
      continue;
    }
    out.unsettled[named->first] = kUnknownAccount;
    named = out.found.erase(named);
  }
  return out;
}

}  // namespace synced_accounts_internal

// Profile folder -> the account whose library it has synced, or kUnknownAccount (also when more than one account claims it). Folders nothing claims are not listed. `links`:
// what the saved pairings' replicas name (SavedLinks).
inline SyncedScan ScanSyncedAccounts(const base::FilePath& user_data, const SavedPairings& pairings, const SavedLinks& links = {}) {
  return synced_accounts_internal::ScanFolders(user_data, synced_accounts_internal::FindProfileFolders(user_data), pairings, links);
}

// Adds what was found to the map: the one place a name is given to a folder. An account already written down stays, and an unknown owner gives way to one that can be named;
// `linked`: the folder is linked to that account's library now, which is written over what was. `held` is what a look holds (SyncedScan::unsettled): a name that what could not
// be read may contradict is written as unknown, which a look that reads everything names. True when the map changed.
inline bool FillSyncedAccounts(base::DictValue* map, const std::map<std::string, std::string>& found, const std::map<std::string, std::string>& held = {}, bool linked = false) {
  bool changed = false;
  for (const auto& [folder, account] : found) {
    const std::string* known = map->FindString(folder);
    if (known && (*known == account || (!linked && *known != kUnknownAccount))) continue;
    const auto hold = held.find(folder);
    const std::string name = hold == held.end() || hold->second == account ? account : std::string(kUnknownAccount);
    if (known && *known == name) continue;
    map->Set(folder, name);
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

// What a claim of this computer as the Personal Hub of `account` finds here (cloud_account.cc: before the Hub here is given the account). A Hub that was turned on with no
// account took every Profile there was, another account's included, and what its vault holds is what the account's devices would join: leaving a folder out of later rounds
// takes nothing out of it.
struct HubClaim {
  bool set_aside = false;                  // the vault here is not shown to hold only this account's library and nobody's: it is moved aside whole, never deleted
  bool eligible = false;                   // the Profile the Hub starts from is one it reads: a Profile the Hub leaves out is one no other computer can be linked to
  std::map<std::string, std::string> own;  // (set_aside) the Profiles that nothing but that vault has synced: written down as the account's, so that the new Hub takes them
};

// `map` is crescent.synced_accounts, filled (LearnSyncedAccounts); `pairings` as Local State has them now; `held` what that run's looks hold, which asked the pairings'
// replicas, as this one does not.
inline HubClaim JudgeHubClaim(const base::FilePath& user_data, SavedPairings pairings, const base::DictValue& map, const std::string& account, const std::string& primary,
                              const std::map<std::string, std::string>& held = {}) {
  namespace internal = synced_accounts_internal;
  const base::FilePath hub = user_data.AppendASCII("Crescent Sync");
  HubClaim out;
  const bool vault = base::PathExists(hub.AppendASCII("hub.sqlite"));
  // A Hub that is the account's already keeps other accounts out by itself (FoldersKeptFromHub).
  const bool nobodys = pairings.hub_owner.empty(), theirs = pairings.hub_owner == account;
  // The Profiles the Hub here has read: those its record and link lists name, and every one it has ever read (profiles.json: {"profiles":{id:folder}}).
  std::map<std::string, internal::Claims> read;
  bool whole = true;
  const internal::ProfileFolders folders = internal::FindProfileFolders(user_data);  // once: the Hub's read and the others' are judged by the same
  if (vault) {
    whole = internal::ReadSyncFolder(hub, std::string(), internal::ReadSetAsideRecord(hub), folders.of_id, &read);
    std::string text;
    const internal::FileState state = internal::ReadWhole(hub.AppendASCII("profiles.json"), &text);
    if (state != internal::FileState::kMissing) {
      const auto known = state == internal::FileState::kRead ? base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC) : std::nullopt;
      const base::DictValue* profiles = known ? known->FindDict("profiles") : nullptr;
      if (!profiles) whole = false;
      else {
        for (const auto [id, folder] : *profiles) {
          if (folder.is_string()) read[folder.GetString()];
        }
      }
    }
  }
  // Another account's Hub, or one that cannot be read, is not given to this account.
  out.set_aside = vault && !theirs && (!nobodys || !whole);
  // What everything but that Hub says of the Profiles it read.
  pairings.without_hub = true;
  const SyncedScan others = internal::ScanFolders(user_data, folders, pairings, SavedLinks());
  for (const auto& [folder, claim] : read) {
    const std::string* written = map.FindString(folder);
    std::string said = written && *written != kUnknownAccount ? *written : std::string();
    if (said.empty()) {
      if (const auto found = others.found.find(folder); found != others.found.end()) said = found->second;
      else if (const auto unread = others.unsettled.find(folder); unread != others.unsettled.end()) said = unread->second;
      if (const auto hold = held.find(folder); hold != held.end()) said = said.empty() || said == hold->second ? hold->second : std::string(kUnknownAccount);
    }
    // (Nothing but the Hub names it: nobody's library, which the account takes with the Hub.)
    if (!theirs && !said.empty() && said != account) out.set_aside = true;
    else if (nobodys) out.own[folder] = account;
  }
  if (!out.set_aside) out.own.clear();
  // Whether the account's Hub, this one or the empty one, reads the Profile it starts from (FoldersKeptFromHub, with what will be written down).
  base::DictValue judged = map.Clone();
  FillSyncedAccounts(&judged, others.found, held);
  FillSyncedAccounts(&judged, out.own, held);
  std::map<std::string, std::string> unsettled = held;
  unsettled.insert(others.unsettled.begin(), others.unsettled.end());
  std::set<std::string> published;
  if (!out.set_aside) {
    for (const auto& [folder, claim] : read) published.insert(folder);
  }
  out.eligible = !FoldersKeptFromHub(judged, unsettled, account, published).contains(primary);
  return out;
}

}  // namespace crescent::mac_sync

#endif  // CRESCENT_SYNCED_ACCOUNTS_H_
