// Copyright 2026 Crescent Authors. MIT License.
// Local State glue for the config link (native/core/sync/config_link.h; docs/plans/v0.2/sync-phase-1.md 3.1): reads and writes `crescent.config_sync`, the one
// dictionary that says which account's vault this computer's config folder syncs with. UI thread only.
//
//   {"v": 1, "owner": {"account": "<the account service's id, or empty>", "vault": "<vault id>"}}
//
// The dictionary is written whole, so a change is one write (as replica_slots_prefs.h does for the pairings). Reading has three answers: absent (no entry at all), present
// (exactly this shape, with a vault) and unreadable (anything else: a later `v`, a value that is not a dictionary, an empty dictionary). Unreadable is never read as absent.
#ifndef CRESCENT_CONFIG_LINK_PREFS_H_
#define CRESCENT_CONFIG_LINK_PREFS_H_

#include <string>

#include "base/values.h"
#include "components/prefs/pref_service.h"
#include "crescent/workspace_prefs.h"
#include <native/core/sync/config_link.h>

namespace crescent {

inline constexpr int kConfigLinkVersion = 1;

// Reads a dictionary that is stored. An empty one is not "absent" (nothing here writes one); it is unreadable like any other shape that is not this one.
inline sync::ConfigOwnerRead ReadConfigLinkDict(const base::DictValue& dict) {
  sync::ConfigOwnerRead read;
  read.kind = sync::ConfigOwnerRead::Kind::kUnreadable;
  const std::optional<int> version = dict.FindInt("v");
  if (!version) return read;
  if (*version > kConfigLinkVersion) {
    read.newer = true;
    return read;
  }
  if (*version != kConfigLinkVersion || dict.size() != 2u) return read;
  const base::DictValue* owner = dict.FindDict("owner");
  if (!owner || owner->size() != 2) return read;
  const std::string* account = owner->FindString("account");
  const std::string* vault = owner->FindString("vault");
  if (!account || !vault || vault->empty()) return read;
  read.kind = sync::ConfigOwnerRead::Kind::kPresent;
  read.owner = sync::ConfigOwner{*account, *vault};
  return read;
}

// Reads whatever is stored: nothing is absent; a value that is not a dictionary is unreadable.
inline sync::ConfigOwnerRead ReadConfigLinkValue(const base::Value* stored) {
  if (!stored) return sync::ConfigOwnerRead();
  if (!stored->is_dict()) {
    sync::ConfigOwnerRead read;
    read.kind = sync::ConfigOwnerRead::Kind::kUnreadable;
    return read;
  }
  return ReadConfigLinkDict(stored->GetDict());
}

inline base::DictValue ConfigLinkDict(const sync::ConfigOwner& owner) {
  return base::DictValue().Set("v", kConfigLinkVersion).Set("owner", base::DictValue().Set("account", owner.account).Set("vault", owner.vault));
}

// Whether Local State was really read. A store that failed to read (or is waiting, or cannot be written) may be an empty one that only looks like "no link": nothing is read
// from it. A store that was just created (a fresh install) is fine: there was no file, and no link in it.
inline bool ConfigLinkStoreUsable(PrefService::PrefInitializationStatus status, bool read_only) {
  return !read_only && (status == PrefService::INITIALIZATION_STATUS_SUCCESS || status == PrefService::INITIALIZATION_STATUS_CREATED_NEW_PREF_STORE);
}

// Whether the Move may write the owner into this Local State at all (finding 5 of the third review): the pref is registered, the owner names a vault, and the store was really
// read and can be written (ConfigLinkStoreUsable). A store that reports an initialization failure reads as unreadable (ReadConfigLink), so a Move written into it could report
// success while the next gate offered the question again instead of the unconfirmed pause. Checked before anything is written.
inline bool ConfigLinkMayBeWritten(const PrefService* local, const sync::ConfigOwner& owner) {
  return local && !owner.vault.empty() && local->FindPreference(kConfigSyncPref) &&
         ConfigLinkStoreUsable(local->GetInitializationStatus(), local->ReadOnly());
}

inline sync::ConfigOwnerRead ReadConfigLink(const PrefService* local) {
  const PrefService::Preference* pref = local ? local->FindPreference(kConfigSyncPref) : nullptr;
  if (!pref) {
    // A pref that is not there cannot be read: not "absent", which would let a link be adopted over it.
    sync::ConfigOwnerRead read;
    read.kind = sync::ConfigOwnerRead::Kind::kUnreadable;
    return read;
  }
  if (!ConfigLinkStoreUsable(local->GetInitializationStatus(), local->ReadOnly())) {
    sync::ConfigOwnerRead read;
    read.kind = sync::ConfigOwnerRead::Kind::kUnreadable;
    return read;
  }
  // GetDict() and GetValue() answer the registered default when a stored value is of another type, which would read as absent. Whether any store holds the pref
  // is asked without looking at the type (IsDefaultValue), so a stored value that is not a dictionary comes out as a stored, empty one: unreadable.
  if (pref->IsDefaultValue()) return sync::ConfigOwnerRead();
  return ReadConfigLinkValue(pref->GetValue());
}

// Writes the owner and reads it back. False: it did not take (the caller treats the link as not stored). An owner with no vault is never written.
inline bool WriteConfigLink(PrefService* local, const sync::ConfigOwner& owner) {
  if (!local || owner.vault.empty() || !local->FindPreference(kConfigSyncPref)) return false;
  local->SetDict(kConfigSyncPref, ConfigLinkDict(owner));
  // The write to disk is asked for now, so that the time it can be lost in is short. Nothing checks that it arrived, and nothing needs to: a link lost with a crash reads as
  // absent after the restart, and adoption (4.2) then reads the theme memory, which still names the vault the lost link was written for (a pass saves the memory before it
  // sends anything). An account that signed in meanwhile is therefore judged another party (kOther) and nothing is sent.
  local->CommitPendingWrite();
  const sync::ConfigOwnerRead stored = ReadConfigLink(local);
  return stored.kind == sync::ConfigOwnerRead::Kind::kPresent && stored.owner == owner;
}

}  // namespace crescent

#endif  // CRESCENT_CONFIG_LINK_PREFS_H_
