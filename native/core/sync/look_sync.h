// Copyright 2026 Crescent Authors. MIT License.
// Look records (SPEC 6.13): how a person's Profiles and Spaces look, shared between their desktops as records of the `settings` collection, so that a computer that joins looks like the one
// the library came from and nobody chooses a theme twice. This file holds the pure parts: the keys, which values are records, which ops a joined computer may send for them, and the plan that
// compares what this computer has with what the vault has. What a look says (a theme's id, its options, a Space's colours) is the host's: it writes it and checks it before it uses it.
//
// Records: `look.<node>` (a Profile's or a Space's look) and `layout.<node>` (where a Profile has its tabs), <node> being the first 32 hex digits of SHA-256 of the node's id. The value is an
// object with "v":1 and the look's members; with "v":1 alone the node has no look of its own. A client that does not know them keeps and ignores them, so no reader version is needed.
// One more record of the same kind, `order.spaces`, is the order of the whole Space row, across Profiles (crescent/space_row_shared_policy.h makes and reads it).
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/sync/crypto.h"
#include "native/core/sync/json.h"
#include "native/core/sync/model.h"
#include "native/core/sync/replica.h"

namespace crescent::sync {

inline constexpr char kLookPrefix[] = "look.";
inline constexpr char kLayoutPrefix[] = "layout.";
inline constexpr char kSpaceRowKey[] = "order.spaces";
inline constexpr char kLookActorName[] = "look-sync";
inline constexpr int64_t kLookRecordVersion = 1;
inline constexpr size_t kMaxLookValueBytes = 4096;  // a `settings` value (SPEC 6.4)
inline constexpr size_t kMaxLookRecords = 1024;
inline constexpr size_t kMaxLookCommandOps = 64;

// The functions below never throw, for hosts that cannot unwind: what cannot be made or read is "" or empty.

// "look.<32 hex>" or "layout.<32 hex>" for a node of the vault.
std::string LookKey(const Crypto& crypto, std::string_view node_id);
std::string LayoutKey(const Crypto& crypto, std::string_view profile_id);
bool IsLookKey(std::string_view key);
// The canonical JSON of a record's value, from the host's JSON text of it ("v" included): "" when it cannot be one (a number with a fraction, a member name outside 2.1, too large).
std::string LookValueText(const std::string& json);

// What the `lookRecords` action of DesktopHub and DesktopReplica answers: {"ok":true,"records":{key:value},"queued":[key]}: the rows of the confirmed state, and the keys that a command of this
// computer's, still waiting for the Hub, writes.
Json LookRecordsAnswer(const State& confirmed, const std::vector<Replica::Pending>& waiting);

// Every op a `collection.put` on `settings` of a look record this version writes, with `scope` "all" and no other member. DesktopReplica's guard (queue and send) uses it.
bool LookOpsAllowed(const Json& ops);

// ---- The plan ----

struct LookRecords {
  std::map<std::string, std::string> values;  // key -> the canonical JSON of the value
  std::set<std::string> later;                // keys of a later format (or of no format): never read, never written over
  std::set<std::string> queued;
};
// That answer. False, and nothing in `out`, when the text is not one. Never throws.
bool ReadLookRecords(const std::string& answer, LookRecords* out);

// One node of this computer's. `mine`: the canonical JSON of its record, or "" when the person chose nothing.
struct LookItem {
  std::string key;
  std::string mine;
  bool once = false;  // a layout: sent by the computer that leads, and taken by another only where nothing was chosen yet, once
};
// What this computer and the vault had when they last agreed, per key: two fingerprints, because what a host makes of a record can be told differently from the record (a theme it has not got).
struct LookMemory {
  std::string mine, theirs;
  bool operator==(const LookMemory&) const = default;
};
std::string LookFingerprint(const Crypto& crypto, std::string_view text);

struct LookPlan {
  std::vector<LookItem> take;       // `mine` is the vault's record to use here ("" for none); the host remembers it with RememberLook once it did
  std::vector<LookItem> send;       // `mine` is the value to write
  std::map<std::string, LookMemory> agreed;  // keys that are in step and were not remembered so
};
// `leads`: the Hub computer, or the one that made the library. Where nothing is remembered a look it has beats the vault's; any other computer takes the vault's. After that a change made here is
// sent, also over a newer record (the last one to reach the Hub wins), and a record that changed while nothing did here is taken. Nothing is done for a key with a waiting command.
LookPlan PlanLooks(const Crypto& crypto, const std::vector<LookItem>& items, const LookRecords& records, const std::map<std::string, LookMemory>& memory, bool leads);
// The commands that write `send`: the arguments of the `command` action, and the keys it writes.
struct LookCommand {
  std::string args;
  std::vector<std::string> keys;
};
std::vector<LookCommand> LookCommands(const std::vector<LookItem>& send);

}  // namespace crescent::sync
