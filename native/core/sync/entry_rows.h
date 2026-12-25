// Copyright 2026 Crescent Authors. MIT License.
// Entry sync in the replica (docs/plans/v0.2/entry-sync.md, sections 1.2 to 1.4 and 2.1): what a computer keeps of the entry rows beside the state, and the two actions of DesktopHub and
// DesktopReplica that read and write them, `entryRecords` and `entryCommand`. The shapes, the plan and the notes are entry_sync.h's.
//
// The passes of entry_host.h ask for the two, and nothing here sends a row by itself (tests/entry_sync_callers_test.py). The guard of a joined computer lets an entry row out only as a command that `entryCommand` made: one whose
// attempt was kept, and whose whole shape is the one it makes. The `command` action refuses one, on the Hub's own computer too, since it asks none of the questions below.
//
// A command that waits is looked at again after every pull, right before it is sent (DeviceCore::SettleOutbox): when the row was written since, cannot be read any more or has no room, the
// command is taken back. Its number in the device's sequence is used all the same, by a command with no effect (EntryTakenBack), so that pins and tabs behind it go on. The Hub cannot ask
// any of this, since it reads no command: a write that reaches it between that pull and the command is replaced unseen, and the computers that hold it ask.
//
// The rows, the command and the one that takes its place are SPEC 6.15; test/vectors_more.cc holds them to vectors/entry-records.json. What is kept beside the state is this computer's own
// and is no part of the protocol.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/sync/core.h"
#include "native/core/sync/crypto.h"
#include "native/core/sync/entry_sync.h"
#include "native/core/sync/json.h"
#include "native/core/sync/model.h"
#include "native/core/sync/replica.h"
#include "native/core/sync/store.h"

namespace crescent::sync {

// Past these a row's story is given up, which costs questions and nothing else. They bound what another computer can make this one keep. The row of each command that waits comes on top.
inline constexpr size_t kMaxEntryRowsKept = 8192;
inline constexpr size_t kMaxEntryVersionsKept = 8;
inline constexpr size_t kMaxEntryKeysTakenBack = 8192;

// Beside the state, in the same transaction (core.h: RowWatch): for each `cfg.` row, the journal number of its last write, the device that made it, and what is known of the
// versions before it. The name of the attempt of each entry command that waits, and the keys whose last command was taken back. A stored state has none of this.
class EntryRows : public RowWatch {
 public:
  EntryRows();
  ~EntryRows() override;
  EntryRows(const EntryRows&) = delete;
  EntryRows& operator=(const EntryRows&) = delete;

  void Load(const State& confirmed, int64_t cursor, const std::optional<std::string>& kept) override;
  void Rebuilt(const State& confirmed, int64_t cursor) override;
  void Applying(const Crypto& crypto, const State& confirmed, const Json& command) override;
  void Applied(const Crypto& crypto, const State& confirmed, const ApplyContext& context) override;
  std::optional<std::string> ToSave(const Replica& replica) override;
  void Saved() override;
  bool Asks(const Json& command) const override;
  std::optional<Json> Instead(const Crypto& crypto, const Replica& replica, const Replica::Pending& waits) override;

  // Fills `seq`, and `unseen` or `seen`, for the row of `key` that is in `confirmed`.
  void Tell(const std::string& key, const CollectionRecord& row, EntryRecord* record) const;
  // The command `id` is about to be made for this attempt, for the row of `key`; it is saved with the command. Forget: it was not made.
  // `row`: the row it is made over, or none.
  void Name(const std::string& id, const std::string& attempt, const std::string& key, const CollectionRecord* row);
  void Forget(const std::string& id);
  // Of the command `id`; "?" when it is not known.
  std::string AttemptOf(const std::string& id) const;
  // The whole command is one that MakeEntryCommand made here, and its attempt was kept. The guard asks it before one goes out.
  bool Made(const Json& command) const;
  // Until Release: `still_wanted` (may be empty) is asked once more for the command `id`, at each look at the queue, and it is taken back when its caller does not want it any more. A command is
  // sent behind another pull, and what was right when it was made may not be right after that. A no is final in this process: when the taking back cannot be saved, nothing is sent, and each later
  // look tries it again. It is not kept: one that is still in the queue at the next start of the process follows the rule of the queue, and so does one that was not asked about.
  void HoldTo(const std::string& id, std::function<bool()> still_wanted);
  void Release();
  static void ForgetGivenUpForTesting();  // as if the process had started again
  // Why the command `id` was taken back, in this run of the process: STALE_RECORD, VAULT_FULL, NOT_WANTED (HoldTo), or UNSAFE_OP for one that was not Made. "" when it was not.
  std::string WhyTakenBack(const std::string& id) const;
  // The keys whose last command was taken back, and that were not written since. A row that is as it was does not say then that the command was dropped.
  const std::vector<std::string>& taken_back() const { return taken_back_; }

 private:
  struct Row {
    int64_t seq = 0;
    std::string writer;  // the device of the last write; empty: not known
    // True: every write of the row was read here, and each writer had seen the row it replaced, so also all before it. False: the row was loaded with a state, or a writer had not seen what
    // it replaced. Then nothing before that is known to have been seen by the writer of the row that is there now, whoever had seen it before, and `versions` are the ones since. Oldest first.
    bool whole = false;
    std::vector<std::string> versions;
    bool operator==(const Row&) const = default;
  };
  struct Attempt {
    std::string name, key;
  };
  // An entry command for the key waits. Its row is always kept, past the bound too: whether it was written since is asked before the command is sent, also after a restart.
  bool Watched(const std::string& key) const;
  bool Room(const std::string& key) const;
  int64_t LastWrite(const std::string& key, const CollectionRecord* row) const;
  std::string RefusalOf(const Crypto& crypto, const Replica& replica, const Replica::Pending& waits) const;
  std::string Write() const;
  bool Read(const std::string& text, int64_t cursor);

  std::map<std::string, Row> rows_;              // by `cfg.` key, of every kind: a later build may know it. Also of a row that vanished, so that it is not taken for a new one when it comes back
  std::map<std::string, Attempt> attempts_;      // by command id
  // Keys, the one taken back last at the end. Past the bound the first ones go: a command is only made from a plan, and a plan looks at every key, so what was taken back long before the last
  // command was planned again since. (Without the mark the plan sends such an entry again too, where there is room.)
  std::vector<std::string> taken_back_;
  std::map<std::string, std::string> why_;       // command id -> why it was taken back; not kept
  std::string held_id_;                          // HoldTo
  std::function<bool()> held_wanted_;
  int64_t loaded_at_ = 0;                        // the number of the state the replica was made from
  // The number of the last state that was taken without what came before it: a snapshot, or one whose notes were lost. 0: every write since the vault began was read here. It is kept, so a
  // restart does not raise it. Of a key that has no row and is not in `rows_`, nothing before it is known, and a new row of such a key is not the first.
  int64_t known_from_ = 0;
  bool dirty_ = false;
  std::map<std::string, std::optional<std::string>> before_;  // the rows the command being applied names, with their versions before it; none: no row
};

// ---- entryRecords ----

// The answer: {"ok":true,"vault":..,"entryBytes":n,"stateBytes":n,"stateBudget":n,"rows":{"cfg.<kind>.<id>":{"kind":"live"|"deleted"|"unsupported"|"none","version","value","bytes","seq",
// "waiting","unseen":[] or "seen":[..]}},"other":[<key>..],"takenBack":[<key>..]}. `value` is canonical JSON as text. The rows are the confirmed ones, not the view: what waits is told by
// `waiting`. A key that a waiting command names and that has no row is there with "none". `other`: the `cfg.` keys this build does not know, which only count. `takenBack`: EntryRows'.
// `unseen` is empty or not there: once a version was replaced unseen, only what was seen since is told.
Json EntryRecordsAnswer(const Crypto& crypto, const std::string& vault, const Replica& replica, const EntryRows& rows);

struct EntryVault {
  std::string vault;
  std::map<std::string, EntryRecord> records;  // for EntryPlanInput::records, of every file: the caller picks a file's keys
  std::vector<std::string> row_keys;           // for CheckEntryNotes
  EntryVaultSize size;
};
// That answer, and a record for each key of `notes` that the vault has nothing of: no row, and no command waits. Without that record nobody would say so, and what was sent would be held
// for ever. False, and nothing in `out`, when the text is not a whole answer. Never throws.
bool ReadEntryRecords(const std::string& answer, const EntryNoteMap& notes, EntryVault* out);

// ---- entryCommand ----

// The answer when the caller gave the command up before it was made, or before the sync that made it had sent it (`still_wanted` of CallTextWhile): nothing of it has an effect.
inline constexpr char kEntryNotWanted[] = "NOT_WANTED";

// The name NoteEntrySend gives: "<32 hex digits>.<number>".
bool IsEntryAttempt(std::string_view attempt);
// The arguments of `entryCommand` for a kSend or kSendDeletion: {"vault","attempt","command":{"actor","ops":[one put]},"over":<the row's version in the plan>,"overSeq":n}. False, and
// nothing in `out`, for another step or a row that cannot travel. Never throws.
bool EntryCommandArguments(const EntryStep& step, const std::string& vault, const std::string& attempt, std::string* out);

struct EntryOrder {
  std::string vault, attempt, key, over;
  int64_t over_seq = 0;
  Json row, command;
};
// "" when `args` are those arguments and nothing else. BAD_ARGS; UNSAFE_OP when the command is not the one EntryCommand makes, or EntryOpsAllowed refuses its ops.
std::string ReadEntryOrder(const Json& args, EntryOrder* out);
// Steps 4 to 6 of docs 1.4, on the state of this moment, right after a pull: QUEUE_BUSY, STALE_RECORD (the row is not the one of the plan, by its version or its journal number, or cannot be used here) or VAULT_FULL.
// Before them UNSAFE_OP, for a setting whose value the reader of settings.toml refuses. "" when the command may be made.
std::string EntryOrderRefusal(const Crypto& crypto, const EntryOrder& order, const Replica& replica, const EntryRows& rows);
// The command that takes the place of the command `id` when that is taken back: the deletion of the tenth part of a theme, whose id is made from the command's. A theme has nine parts at
// most, so nobody writes that row, also where a theme of that id is there (its head would be a valid key, and deleting it would delete the theme). Every reducer does nothing for it and
// notes nothing, and every guard there has been lets it out. If a member wrote the row by hand, that loose part goes and nothing else. Is...: it is that very command.
Json EntryTakenBack(const Crypto& crypto, const std::string& id);
bool IsEntryTakenBack(const Crypto& crypto, const Json& command);
// Step 7 without the sync: asks EntryOrderRefusal, and makes the command with its attempt in one transaction. {"ok":true,"commandId","deviceSeq"}, or a refusal. Throws what the core
// throws (STORAGE, CRYPTO), but not when the command is in the queue all the same.
Json MakeEntryCommand(const EntryOrder& order, DeviceCore* core, EntryRows* rows);
// Any op on a `cfg.` row: what the `command` action refuses.
bool TouchesEntryRows(const Json& ops);

// The answer of `entryCommand`: {"ok":true,"state":"confirmed"|"waiting","commandId","deviceSeq"}, or {"ok":false,"error":..}.
struct EntryCommandResult {
  std::optional<bool> made;  // for NoteEntrySent. Not known: call it not at all, and the rows will say
  bool confirmed = false;    // it came back from the Hub
  std::string error;         // the refusal, as it was given
};
EntryCommandResult ReadEntryCommandAnswer(const std::string& answer);

}  // namespace crescent::sync
