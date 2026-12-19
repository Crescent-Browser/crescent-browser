// Copyright 2026 Crescent Authors. MIT License.
// Computer records (SPEC 6.14): one `dev.<device id>` row of the `settings` collection for each desktop that has turned a config sync switch on, so a later Settings can say which of
// a person's computers has turned a switch on and which needs a newer Crescent (docs/plans/v0.2/sync-phase-1.md section 3.4). This file holds the pure parts: the shape of the record
// and how it is read, the command a computer sends for its own, which commands a joined computer may send, and the rule that decides when a computer writes. No file I/O, no clock.
//
// The record grants nothing. It never raises `minReaderVersion` (it stays 2) and never adds a scope (`all`), so a phone, or a desktop that does not know it, keeps the row and
// ignores it. Records are untrusted input: any member can write any key.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/sync/json.h"
#include "native/core/sync/model.h"
#include "native/core/sync/replica.h"

namespace crescent::sync {

inline constexpr char kDevKeyPrefix[] = "dev.";
inline constexpr char kDevActorName[] = "config-sync";
inline constexpr int64_t kDevRecordVersion = 1;
// The config sync level this build speaks (`cfg`): 1 is step 2 of the v0.2 plan. A later step that changes what a switch means raises it.
inline constexpr int64_t kDevConfigLevel = 1;
inline constexpr int64_t kMaxDevConfigLevel = 999;
inline constexpr size_t kMaxDevNameBytes = 64;
inline constexpr size_t kMaxDevSwitches = 8;
inline constexpr size_t kMaxDevSwitchChars = 16;
inline constexpr size_t kDeviceIdChars = 22;  // SPEC 2.3

// The record of one computer, as it travels: `{"v":1,"os":..,"name":..,"cfg":..,"on":[..]}`.
struct DevRecord {
  std::string os;                // "macos", "linux" or "windows"
  std::string name;              // what the person sees: 1 to 64 bytes of UTF-8, no control character
  int64_t cfg = kDevConfigLevel;
  std::vector<std::string> on;   // the sync switches on at this computer: distinct, sorted, `^[a-z]{1,16}$`, at most 8. A reader keeps names it does not know
  bool operator==(const DevRecord&) const = default;
};

// Whether a string is a device id (22 characters of the base64url alphabet, SPEC 2.3).
bool DevIdOk(std::string_view id);
// "" when the record may travel, else why not: BAD_OS, BAD_NAME, BAD_CFG or BAD_SWITCHES.
std::string DevRecordProblem(const DevRecord& record);

// "dev.<device>"; "" when `device` is not a device id.
std::string DevRecordKey(const std::string& device);
// The device id of a key that is exactly `dev.` and a device id; none for any other key (a part number, a longer id, a key of another kind).
std::optional<std::string> ParseDevKey(std::string_view key);
// The value of the row, exactly. Throws ProtocolError("BAD_RECORD") for a record DevRecordProblem refuses.
Json DevRecordValue(const DevRecord& record);

// ---- Reading ----

struct DevRead {
  enum class Kind {
    kLive,            // exactly the shape above, and scope "all"
    kUnknownVersion,  // an integer `v` other than 1: a later format, ignored and never overwritten
    kBroken,          // any other value, or a scope other than "all": ignored
  };
  Kind kind = Kind::kBroken;
  DevRecord record;     // kLive
  std::string scope;    // the row's scope; "" when the answer did not name one
  Json value;           // the raw value, so a later write can tell whether the row changed; null when there is no row
  bool operator==(const DevRead&) const = default;
};
// One row's value. Never throws.
DevRead ReadDevRecord(const Json& value);

struct DevRecords {
  std::map<std::string, DevRead> by_device;  // every key of the form `dev.<device id>`; keys that are not that are left out
  std::set<std::string> queued;              // devices whose row a command of this computer's, still waiting for the Hub, writes or deletes
  int64_t state_bytes = 0;
  int64_t state_budget = kStateBudget;
};
// What the `configRecords` action of DesktopHub and DesktopReplica answers, from a replica: {"ok":true,"records":{"dev.<device>":{"value":..,"scope":..}},"seqs":{"<device>":n},
// "queued":["<device>"],"stateBytes":n,"stateBudget":n}: the `settings` rows whose key starts "dev.", with this computer's waiting commands applied over the confirmed ones as the
// view has them (the shape of `themeRecords`, theme_sync.h, plus the scope, which the value alone does not carry).
Json DevRecordsAnswer(const State& confirmed, const std::vector<Replica::Pending>& waiting);
// That answer. False, and nothing in `out`, when the text is not one. Never throws.
bool ReadDevRecords(const std::string& answer, DevRecords* out);

// The records a reader may use: live ones of devices that are active members of the vault. A record of any other device (a revoked one, a stranger's key) is ignored.
std::map<std::string, DevRecord> ActiveDevRecords(const DevRecords& records, const std::set<std::string>& members);

// What a `status` answer says that the record needs: this computer's device id, the vault, the active members, and whether commands of this computer's wait for the Hub.
struct DevStatus {
  std::string device, vault;
  std::set<std::string> members;
  bool waiting = false;  // `core.pending` is above 0
};
// False when the text is not a successful `status` answer with a device, a vault and members.
bool ReadDevStatus(const std::string& answer, DevStatus* out);

// ---- Writing ----

// The command that writes this computer's own record: the arguments of the `command` action, `{"command":{"actor":..,"ops":[..]}}`. One op, a `collection.put` on `settings`,
// key `dev.<device>`, `scope` "all". Throws ProtocolError("BAD_RECORD") for a device that is no device id or a record DevRecordProblem refuses.
Json DevPutCommand(const std::string& device, const DevRecord& record);
// The same as the text of the `command` action's arguments (canonical JSON), for code that does not catch exceptions (the browser). False, and nothing in `out`, when DevPutCommand would throw.
bool DevPutArguments(const std::string& device, const DevRecord& record, std::string* out);

// The bytes one row takes in the state budget (SPEC 6.8): the key, the scope, the canonical value, and 32. The same count the reducer uses. A JSON null value is counted (its canonical form is `null`).
int64_t DevRowBytes(const std::string& key, const Json& value, std::string_view scope);
// Whether writing `next` for `device` fits in the budget the answer reported. The cost is what the new row adds over the row already held, and a row whose value is JSON null is
// counted at that same cost. A replacement that costs no more than the row held is allowed even when the state is already over the budget (SPEC 6.8: the slack past the budget is
// a valid state, and an op that does not grow it is not refused). A row that is not there is all added. A write that does not fit is not sent: the reducer would accept the command
// and then refuse the op with STATE_FULL.
bool DevWriteFits(const DevRecords& records, const std::string& device, const DevRecord& next);

// The row the keeper decided from, and whether a command of this computer's already waited. The core checks it again when the command is accepted and refuses the write if either changed.
struct DevSeen {
  bool queued = false;
  bool present = false;
  std::string scope;
  Json value;
};
Json DevSeenJson(const DevSeen& seen);
// False, and nothing in `out`, when `json` is not a seen-row.
bool ReadDevSeen(const Json& json, DevSeen* out);
// True when `now` (the view at the moment the command is accepted, confirmed plus waiting) is still what was seen.
bool DevWriteStillCurrent(const DevRecords& now, const std::string& device, const DevSeen& seen);
// DevPutArguments with `seen` attached, so the core can refuse a stale write. False, and nothing in `out`, when DevPutCommand would throw.
bool DevGuardedPut(const std::string& device, const DevRecord& record, const DevSeen& seen, std::string* out);
// "" when the command may be queued. "STALE_RECORD" when `args` carries a `seen` for this computer's own record and the row or the queue has changed. "BAD_ARGS" when `seen` is not a row.
// A command that is not this computer's own record is not guarded (""), seen or not.
std::string DevGuardRefusal(const Json& args, const Json& ops, const std::string& self, const State& confirmed, const std::vector<Replica::Pending>& waiting);

// What a joined computer may send of this kind: exactly one op, alone in its command, a `collection.put` of the key `dev.<self>` (its own device id) on `settings`, `scope` "all"
// and no other member, with a value of exactly the live shape. Never a delete, never another device's key, never more than one op, never a node op or a theme op beside it.
// DesktopReplica's guard (queue and send) uses it; a command with anything else in it is refused whole.
bool DevOpsAllowed(const Json& ops, const std::string& self);

// ---- When to write ----

// What this computer knows of itself: the operating system and the name the person sees.
struct DevIdentity {
  std::string os;
  std::string name;
};
// The record this computer should write, or none. `switches`: the sync switches on here, by name. `in_vault`: what the vault holds for this computer (none: no row).
// - A row of a later format (`v` above 1) is never overwritten.
// - With a switch on: a missing, broken or different row is written; the same row is not written again.
// - With every switch off: only a live row that differs is corrected (to `"on":[]`); a computer that never opted in, or whose row is missing or broken, writes nothing.
// - A record that cannot travel (a bad name, a switch name past the pattern or more than eight) is never written.
// The caller has judged that the link is in force (section 4.1, "same") and that no command of its own for the key waits.
std::optional<DevRecord> WantedDevRecord(const DevIdentity& self, const std::set<std::string>& switches, const std::optional<DevRead>& in_vault);

}  // namespace crescent::sync
