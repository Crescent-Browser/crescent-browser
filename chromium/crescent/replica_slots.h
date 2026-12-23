// Copyright 2026 Crescent Authors. MIT License.
// Where a Mac keeps the pairing it made with a Hub, per Crescent account. Pure rules (no I/O), checked by cloud_account_smoke; cloud_account.cc and desktop_sync_join.cc
// read and write the Local State that holds them (replica_slots_prefs.h).
//
// ONE PAIRING PER ACCOUNT. A joining Mac saves what it needs to sync with a Hub: a client folder in the user data folder (the replica store, its vault and markers) and, in
// Local State, which Hub it is paired with ("relationship") and whether its first full pull finished ("joined"). Several accounts can sign in to one browser in turn, so each
// account has its own slot:
//
//   Local State  crescent.account_replicas  { "<slot key>": { "relationship": <uuid>, "folder": "<folder name>", "joined": <uuid>?, "reached": <unix seconds>?, "follow": <uuid>? }, ... }
//   user data    "Crescent Sync Client <slot key>/"  for a pairing made after this layout existed
//                "Crescent Sync Client/"            for a pairing made before it (the slot's "folder" says so: it is never moved or renamed)
//
// The slot key is the account service's id for the account (never the email), written as is when it is only letters, digits, "-" and "_", and otherwise with "~XX" for each other
// byte, so no id can name another folder ("..", "/", a space). Only the signed-in account's slot is open (polled, synced); every other slot stays closed on disk, untouched,
// until its account signs in again. A pairing saved before accounts were recorded is the LEGACY slot (the three older prefs `crescent.account_replica`,
// `crescent.account_replica_owner`, `crescent.account_replica_joined`, folder "Crescent Sync Client"): it is moved into its owner's slot (a record, not a folder move) the first
// time the owner's own answer shows it is theirs, and until then it belongs to nobody and is never judged or deleted by anybody's answer.
//
// VPN route state needs no slot of its own: a joining Mac keeps its verified second route inside its replica store, in its own client folder, so it is per account with the
// folder. The Hub Mac's own route (`crescent.hub_vpn`) belongs to the one Hub this Mac hosts.
//
// HUB AND PAIRING. This Mac hosts at most one Hub (the "Crescent Sync" folder), and it belongs to one account (`crescent.hub_owner`). A Mac is either a Hub or a joining Mac,
// never both: an account can host only while NO account holds a pairing here, and can join only while no Hub of ANOTHER account is here (HubOwnerIsAnotherAccount).
#ifndef CRESCENT_REPLICA_SLOTS_H_
#define CRESCENT_REPLICA_SLOTS_H_

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>

#include "base/values.h"

namespace crescent::cloud {

// The folder of a pairing made before slots (and of every legacy pairing that moved into its owner's slot: it stays where it is).
inline constexpr char kLegacyClientFolder[] = "Crescent Sync Client";
// An id's folder name part: longer than this after encoding, it names no slot.
inline constexpr size_t kMaxSlotKeyLength = 150;

inline std::string ReplicaSlotKey(std::string_view account_id) {
  static constexpr std::string_view kHex = "0123456789ABCDEF";
  std::string key;
  for (const char c : account_id) {
    const unsigned char u = static_cast<unsigned char>(c);
    if ((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '-' || u == '_') {
      key.push_back(c);
    } else {
      key.push_back('~');
      key.push_back(kHex[u >> 4]);
      key.push_back(kHex[u & 15]);
    }
    if (key.size() > kMaxSlotKeyLength) return std::string();
  }
  return key;
}

// The account a slot key was made from. "" for a key ReplicaSlotKey cannot have made.
inline std::string AccountOfSlotKey(std::string_view key) {
  std::string account;
  const auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
  for (size_t i = 0; i < key.size(); ++i) {
    if (key[i] != '~') {
      account.push_back(key[i]);
      continue;
    }
    if (i + 2 >= key.size() || digit(key[i + 1]) < 0 || digit(key[i + 2]) < 0) return std::string();
    account.push_back(static_cast<char>(digit(key[i + 1]) * 16 + digit(key[i + 2])));
    i += 2;
  }
  return ReplicaSlotKey(account) == key ? account : std::string();
}

// The folder a NEW pairing of this slot uses. "" for no key.
inline std::string ReplicaSlotFolder(std::string_view key) {
  return key.empty() ? std::string() : std::string(kLegacyClientFolder) + " " + std::string(key);
}

// The account a folder made for a slot belongs to (ReplicaSlotFolder), whether or not the slot is recorded: "" for every other folder, the legacy one included.
inline std::string AccountOfSlotFolder(std::string_view folder) {
  const std::string prefix = std::string(kLegacyClientFolder) + " ";
  return folder.starts_with(prefix) ? AccountOfSlotKey(folder.substr(prefix.size())) : std::string();
}

// A folder name that may be one of this Mac's client folders (the legacy one, or one made for a slot).
inline bool IsClientFolderName(std::string_view name) {
  return name == kLegacyClientFolder || (name.starts_with(std::string(kLegacyClientFolder) + " ") && name.size() > sizeof(kLegacyClientFolder));
}

// Where a pairing the Hub ended ("Join your Hub again") is set aside: never deleted. The name must NOT be a client folder name (IsClientFolderName), or the set-aside folder would still count as a
// pairing of this Mac (DesktopSyncJoin::BlocksHosting, "This directory belongs to a Hub client") and block the new join.
inline std::string RetiredClientFolder(std::string_view stamp) {
  return std::string("Crescent Retired Client ") + std::string(stamp);
}

struct ReplicaSlot {
  std::string key;
  std::string folder;        // under the user data folder
  std::string relationship;  // the Hub it is paired with
  std::string joined;        // == relationship once its first full pull finished
  double reached = 0;        // unix seconds the Hub last answered, 0 for never
  // While this pairing may be changing kind (hosted_follow_policy.h: the note): the account's id of the pairing as a Personal Hub's. "" otherwise.
  std::string follow;
};

inline std::optional<ReplicaSlot> ReadSlot(const base::DictValue& slots, std::string_view key) {
  if (key.empty()) return std::nullopt;
  const base::DictValue* entry = slots.FindDict(key);
  const std::string* relationship = entry ? entry->FindString("relationship") : nullptr;
  const std::string* folder = entry ? entry->FindString("folder") : nullptr;
  if (!relationship || relationship->empty() || !folder || !IsClientFolderName(*folder)) return std::nullopt;
  ReplicaSlot slot;
  slot.key = std::string(key);
  slot.folder = *folder;
  slot.relationship = *relationship;
  if (const std::string* joined = entry->FindString("joined")) slot.joined = *joined;
  slot.reached = entry->FindDouble("reached").value_or(0);
  if (const std::string* follow = entry->FindString("follow")) slot.follow = *follow;
  return slot;
}

inline base::DictValue WriteSlot(base::DictValue slots, const ReplicaSlot& slot) {
  base::DictValue entry;
  entry.Set("relationship", slot.relationship);
  entry.Set("folder", slot.folder);
  if (!slot.joined.empty()) entry.Set("joined", slot.joined);
  if (slot.reached > 0) entry.Set("reached", slot.reached);
  if (!slot.follow.empty()) entry.Set("follow", slot.follow);
  slots.Set(slot.key, std::move(entry));
  return slots;
}

inline base::DictValue DropSlot(base::DictValue slots, std::string_view key) {
  slots.Remove(key);
  return slots;
}

// The three older prefs: the pairing saved before slots, and (when recorded) the account that made it.
struct LegacyReplica {
  std::string relationship;
  std::string owner;   // the account service's id; empty for a pairing saved before owners were recorded
  std::string joined;
};

enum class SlotKind {
  kNone,             // nothing of this account's is saved
  kOwn,              // this account's slot
  kLegacyOwn,        // the legacy pairing, recorded as this account's
  kLegacyAdoptable,  // the legacy pairing, owner unrecorded, and the Hub this account's own answer names is that pairing's Hub
  kLegacyForeign,    // the legacy pairing, recorded as another account's
  kLegacyUnproven,   // the legacy pairing, owner unrecorded, and nothing shows whose it is
};
struct SlotRef {
  SlotKind kind = SlotKind::kNone;
  ReplicaSlot slot;  // for the three "mine" kinds: the pairing as a slot (key = this account's; a legacy one is shown with its legacy folder)
};

// What this account has saved on this Mac. `evidence` is what the signed-in account's own answers say its Hub is (the service's registered Hub, this session's saved Hub): either
// matching the legacy pairing shows it is this account's.
inline SlotRef FindAccountSlot(const base::DictValue& slots, const LegacyReplica& legacy, std::string_view account_id, std::string_view evidence_a, std::string_view evidence_b = {}) {
  SlotRef result;
  const std::string key = ReplicaSlotKey(account_id);
  if (auto own = ReadSlot(slots, key)) {
    result.kind = SlotKind::kOwn;
    result.slot = std::move(*own);
    return result;
  }
  if (legacy.relationship.empty()) return result;
  const auto as_slot = [&] {
    ReplicaSlot slot;
    slot.key = key;
    slot.folder = kLegacyClientFolder;
    slot.relationship = legacy.relationship;
    slot.joined = legacy.joined;
    return slot;
  };
  if (!legacy.owner.empty()) {
    if (!account_id.empty() && legacy.owner == account_id) {
      result.kind = SlotKind::kLegacyOwn;
      result.slot = as_slot();
    } else {
      result.kind = SlotKind::kLegacyForeign;
    }
    return result;
  }
  const bool shown = (!evidence_a.empty() && evidence_a == legacy.relationship) || (!evidence_b.empty() && evidence_b == legacy.relationship);
  if (shown && !account_id.empty()) {
    result.kind = SlotKind::kLegacyAdoptable;
    result.slot = as_slot();
  } else {
    result.kind = SlotKind::kLegacyUnproven;
  }
  return result;
}

inline bool IsMine(SlotKind kind) {
  return kind == SlotKind::kOwn || kind == SlotKind::kLegacyOwn || kind == SlotKind::kLegacyAdoptable;
}
inline bool IsLegacy(SlotKind kind) {
  return kind == SlotKind::kLegacyOwn || kind == SlotKind::kLegacyAdoptable || kind == SlotKind::kLegacyForeign || kind == SlotKind::kLegacyUnproven;
}

// The slots after the legacy pairing has moved into this account's slot (the folder stays: only the record moves). `slots` unchanged when the key names no slot.
inline base::DictValue MoveLegacyIntoSlot(base::DictValue slots, const ReplicaSlot& legacy_as_slot) {
  if (legacy_as_slot.key.empty()) return slots;
  return WriteSlot(std::move(slots), legacy_as_slot);
}

// Is there a pairing of ANOTHER account (or of nobody who can be named) on this Mac? Then no account can host a Hub here until it is gone.
inline bool OtherPairingHere(const base::DictValue& slots, const LegacyReplica& legacy, std::string_view account_id, std::string_view evidence_a, std::string_view evidence_b = {}) {
  const std::string own_key = ReplicaSlotKey(account_id);
  for (const auto entry : slots) {
    if (entry.first != own_key && ReadSlot(slots, entry.first)) return true;
  }
  const SlotRef ref = FindAccountSlot(slots, legacy, account_id, evidence_a, evidence_b);
  return IsLegacy(ref.kind) && !IsMine(ref.kind);
}

// A Hub of another account is on this Mac: this account cannot join here, and must never be offered to retire it. A Hub whose owner was never recorded (made before owners
// were) is nobody's in particular, and is treated as the earlier rule did.
inline bool HubOwnerIsAnotherAccount(std::string_view hub_owner, std::string_view account_id) {
  return !hub_owner.empty() && !account_id.empty() && hub_owner != account_id;
}

// What the joined mark and the saved Hub say about a slot: joined only when the mark names the pairing's own Hub.
inline bool SlotJoined(const ReplicaSlot& slot) {
  return !slot.relationship.empty() && slot.relationship == slot.joined;
}

// How often the last-answered time is written to Local State while the Hub keeps answering.
inline constexpr double kReachedWriteIntervalSeconds = 60;
inline bool ShouldWriteReached(double stored, double now) {
  return now > 0 && now - stored >= kReachedWriteIntervalSeconds;
}

}  // namespace crescent::cloud

#endif  // CRESCENT_REPLICA_SLOTS_H_
