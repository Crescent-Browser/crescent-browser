// Copyright 2026 Crescent Authors. MIT License.
// The shared record-and-plan code (docs/plans/v0.2/sync-phase-1.md section 6): how a kind of record that a computer keeps as entries (a theme folder, later others)
// travels as rows of the vault, which commands a joined computer may send for it, and the plan that brings the computer's entries and the vault's records together.
// Pure: no file I/O, no clock.
//
// A kind is described by plain data (RecordKind). The engine works on a payload, a string, and on its hash; it never looks inside. What a payload means, and whether
// it may travel, is the kind's own business (RecordKind::payload_problem, and what the host says of each entry). theme_sync.h is the first kind and keeps every
// name it had as a thin call into this code.
//
// An entry travels as a head row `<prefix><id>` and, for a live one, the base64 of the payload in `<prefix><id>:<i>`. A deletion is a head that says so: a record
// that is missing never deletes anything.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/sync/crescent_sync.h"
#include "native/core/sync/crypto.h"
#include "native/core/sync/json.h"
#include "native/core/sync/model.h"
#include "native/core/sync/replica.h"

namespace crescent::sync {

// ---- A kind ----

struct RecordKind {
  const char* collection;  // "settings"
  const char* prefix;      // "theme."
  const char* actor;       // "theme-sync": the name in a command's actor
  // The name of the base's member in the saved memory (record_host.h: WriteRecordMemory); "themes" for themes.
  const char* memory_key;
  int64_t version;                // the head's `v`
  size_t max_payload_bytes;       // 24 KiB
  size_t part_chars, max_parts;   // 4000, 9; at most 10 parts (a part number is one digit)
  size_t max_live;                // records in the vault
  size_t max_live_bytes;          // their payloads together
  size_t max_local;               // entries on one computer: nothing is downloaded past this
  bool (*id_ok)(std::string_view id);  // an id that may travel
  // Why a payload cannot travel, or empty. Run on what is received (RecordsFrom). The entries of this computer carry their own RecordEntry::problem, which the host judged
  // on what it knows of the entry.
  std::string (*payload_problem)(std::string_view payload);
};

// "<prefix><id>" or "<prefix><id>:<digit>" with an id the kind lets travel; none for any other key.
struct RecordKey {
  std::string id;
  int part = -1;  // -1: the head
};
std::optional<RecordKey> ParseRecordKey(const RecordKind& kind, std::string_view key);

// ---- Records ----

struct Record {
  enum class Kind {
    kNone,            // part rows without a head
    kBroken,          // a head this build cannot use: ignored, as if there were none
    kUnknownVersion,  // a later format: ignored and never overwritten
    kLive,
    kDeleted,
  };
  Kind kind = Kind::kNone;
  std::string hash;     // kLive: of the payload; kDeleted: of the version deleted; kBroken: what the head says, if it says one
  size_t bytes = 0;     // kLive: the payload's length
  std::string payload;  // kLive
  std::string problem;  // kBroken: why
  std::set<int> parts;  // the part rows there are, whatever the head says: a write removes those it does not replace
  std::map<int, int64_t> row_bytes;  // what each row counts for in the synced state, at least (SPEC 6.8), by part number; -1: the head
  bool queued = false;  // a command of this computer's for it still waits for the Hub (the rows already show it)
  // The head row's journal seq, from ReadRecords: it differs after every write, also one that changes nothing. 0 when not known: there is no head, or the state was
  // loaded since the row was written (a serialized state carries no seq, so a restart forgets it).
  int64_t seq = 0;
};
// The records by id, from {"<prefix><id>": value, ...}. Keys that are not the kind's, and ids that may not travel, are left out. Records are untrusted input.
std::map<std::string, Record> RecordsFrom(const RecordKind& kind, const Crypto& crypto, const Json& records);
// The hex SHA-256 of a payload.
std::string RecordHash(const Crypto& crypto, std::string_view payload);
// The command that writes one record (the head, every part, and the removal of part rows left over), so it applies at one place in the journal. Throws
// ProtocolError("BAD_RECORD") for an id that may not travel or a payload that is empty, past the kind's size or needs more parts than it has. Whether the payload
// may travel at all is not asked here: the caller has judged it (RecordEntry::problem). `present`: the part rows the records have now.
Json RecordPutCommand(const RecordKind& kind, const Crypto& crypto, const std::string& id, const std::string& payload, const std::set<int>& present);
// The command that says a record was deleted. `deleted`: the hash of the version deleted.
Json RecordDeleteCommand(const RecordKind& kind, const std::string& id, const std::string& deleted, const std::set<int>& present);

// What a joined computer may send of the kind's rows: every op a collection.put or collection.delete of a key of the kind, with a value of exactly the shapes above.
// DesktopReplica's guard (queue and send) uses it; a command with anything else in it is refused whole.
bool RecordOpsAllowed(const RecordKind& kind, const Json& ops);

// ---- The plan (design: the three-way rules) ----

// One entry, as the host found it. An entry that is not there has none (unless it only just went: `gone`).
struct RecordEntry {
  // There, but nothing is to be done with it now: it or a file of it is a link, a file has a second hard link, it cannot be read, it is past the entries the loader reads,
  // it changed or went away less than the quiet time ago. It is not sent, not overwritten and not removed.
  bool held = false;
  bool loads = true;  // the entry is usable, judged on these very bytes. Only one that is usable is sent.
  // The payload of what is here, or empty when it has none (it is not text): nothing is sent, and the entry has no hash.
  std::string payload;
  // The host's judgement of the payload, when the entry is looked at (not held): why it cannot travel, or empty when it can. Read only for an entry that is not held.
  std::string problem;
  // The entry is not there any more, for less than the quiet time. It is held like `held`, and counts as removed when the plan asks whether every entry is going.
  bool gone = false;
  // `held`, because the file system gave no answer about the entry or one of its files (an error, not "not there"). Whether it is there is not known. While any remembered
  // entry is in this state the plan sends no removal: the count that decides whether to ask "delete all?" would be short by one, and the one that cannot be seen may be the
  // one that was removed. It implies `held` (the plan treats it so even where `held` was left false), and it is never "back": a pass that could not look at the entry
  // changes nothing remembered about it, a question about deleting it included.
  bool unlooked = false;
};

// What is remembered of one entry. The host stores every member and gives them back as they were.
struct RecordBaseEntry {
  std::string hash;  // the version the entry and the record last had in common; after a send, the one sent
  // Remembered from before sync was turned on: this entry may not delete anything, here or in the vault. Cleared once the two are in step again.
  bool no_delete = false;
  // The last send, until the records show it or either side changes: the entry's hash that was sent, and the record it was sent over (its head's hash,
  // "deleted:<hash>" for a deletion on record, "" for none) with that head's Record::seq. While both are as they were, the send did not take (the synced state
  // was full) and is not made again, except once each time the state has become smaller.
  std::string sent{};
  std::string sent_over{};
  int64_t sent_seq = 0;
  int64_t sent_bytes = 0;  // with `sent`: the largest the synced state has been seen at since the send, starting at its size then
  // The entry was only ever sent from here and the records have not held that version yet. If something else turns up there, it is another computer's own entry of the
  // same name: nothing is remembered about it.
  bool only_sent = false;
  bool mass_held = false;  // gone from here with every other synced entry: its deletion waits for the person's yes, also if others come back meanwhile
  bool operator==(const RecordBaseEntry&) const = default;
};
using RecordBase = std::map<std::string, RecordBaseEntry>;
// For the moment sync is turned on: the first pass, and any later one for the same entries, deletes nothing. The host saves the base before its first plan.
void HoldRecordDeletions(RecordBase* base);

enum class RecordPlace {
  kReady,     // there, readable, not a link
  kMissing,   // not there: it can be made. Nothing is taken to have been deleted.
  kUnusable,  // unreadable or a link: nothing at all is done
};

struct RecordSyncInput {
  RecordPlace place = RecordPlace::kUnusable;
  std::map<std::string, RecordEntry> entries;  // by name
  std::map<std::string, Record> records;       // ReadRecords
  RecordBase base;
  // The place is not the one the base was made with (the host keeps its device and inode beside the base): this pass reads no entry of the base, so nothing is deleted, an
  // entry equal to its record is in step again and another one is DIFFERENT_THEME. The host forgets the whole base before it does this pass's steps.
  bool place_changed = false;
  // The ids whose deletion the person said yes to, of those the steps said MASS_DELETE_HELD for. Only these are released.
  std::set<std::string> confirm_mass_delete;
  // The synced state's size and its budget (SPEC 6.8), from ReadRecords: nothing is sent that could pass it.
  int64_t state_bytes = 0;
  int64_t state_budget = kStateBudget;
};

// What a kind's records action (for themes `themeRecords`: DesktopHub, DesktopReplica) answers, from a replica: {"ok":true,"records":{"<prefix><id>":..},"seqs":{"<id>":n},"queued":["<id>"],"stateBytes":n,
// "stateBudget":n}. The kind's rows of the collection, with this computer's waiting commands applied over the confirmed ones as the view has them; `seqs`: the journal seq
// of each head row, where known (Record::seq); `queued`: the ids the waiting commands write; `stateBytes`: the whole state's size with them, never under the view's (while
// commands wait it can be over). Only the kind's rows are copied. `with_scope`: each record is {"value":..,"scope":..} instead of the value alone, so a reader can refuse a row
// whose scope is not "all" (computer records). Theme records leave it off.
Json RecordsAnswer(const RecordKind& kind, const State& confirmed, const std::vector<Replica::Pending>& waiting, bool with_scope = false);
// That answer into `input`: records (with their seq and queued), state_bytes and state_budget. False, and no records, when the answer is not one: then do not plan. Never throws.
bool ReadRecords(const RecordKind& kind, const crescent_crypto* crypto, const std::string& answer, RecordSyncInput* input);

struct RecordStep {
  enum class Action {
    kNone,
    kSend,       // run `command`
    kDownload,   // make the entry with `payload`; stop if it has appeared
    kTake,       // back the entry up, then give it `payload`
    kTombstone,  // run `command`
    kRemove,     // move the whole entry to the backups
  };
  std::string id;
  Action action = Action::kNone;
  bool synced = false;  // once done, the entry is kept the same on this person's computers
  // Why it is not synced; empty when it is, or when there is nothing to say: "HELD", "NOT_LOADING", RecordEntry::problem, "DIFFERENT_THEME" (another computer has another
  // entry of this name), "DELETED_ELSEWHERE", "NEWER_RECORD", "BAD_RECORD", "VAULT_FULL" (a limit, the synced state's budget, or a send that did not take),
  // "TOO_MANY_FOLDERS", "MASS_DELETE_HELD" (every synced entry was gone from here at once: nothing is deleted until the person says so). These words are the engine's
  // for every kind; a kind says them to the person in its own sentences (ThemeReasonText).
  std::string reason;
  // The hash of the entry the plan was made from, empty when there was none (or it has no payload): look again before writing, and stop if it differs.
  std::string expected;
  std::string hash;     // of what the entry and the record hold once done (kSend, kDownload, kTake); the version deleted (kTombstone)
  std::string payload;  // kSend, kDownload, kTake
  std::string command;  // kSend, kTombstone: the arguments of the `command` action
  // The base entry of this id once the step is done; none: drop it. For kSend and kTombstone "done" means the `command` action answered ok. Do not wait for the
  // records to show it: the entry of a send says what was sent over what, so one that did not take is neither repeated blindly nor overwritten by the old version.
  std::optional<RecordBaseEntry> base;
};
// One step for every id there is an entry, a record or a base entry of (none when the place is unusable). Never throws: a failure gives no steps.
std::vector<RecordStep> PlanRecordSync(const RecordKind& kind, const crescent_crypto* crypto, const RecordSyncInput& input);
// The step is done: `base` is brought up to date. Call it for the kNone steps too.
void FinishRecordStep(const RecordStep& step, RecordBase* base);

}  // namespace crescent::sync
