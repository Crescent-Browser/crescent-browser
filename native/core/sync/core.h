// Copyright 2026 Crescent Authors. MIT License.
// The device core (SPEC 7, 9, 11): what one device (desktop or phone) keeps and does: its key, the vault chain and keys, the replicated state with
// its pending commands, the outbox of sealed envelopes, pairing on both sides, revocation, the Recovery Kit and restore. Everything it keeps is in the
// host's store; each call that changes anything commits in ONE store transaction or changes nothing. Every answer is {"ok":true,...} or
// {"ok":false,"error":CODE,...}; only crypto and storage failures are exceptions (ProtocolError "CRYPTO" / "STORAGE").
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "native/core/sync/bytes.h"
#include "native/core/sync/client.h"
#include "native/core/sync/crypto.h"
#include "native/core/sync/hub_move.h"
#include "native/core/sync/json.h"
#include "native/core/sync/kit.h"
#include "native/core/sync/membership.h"
#include "native/core/sync/replica.h"
#include "native/core/sync/store.h"

namespace crescent::sync {

constexpr int64_t kPairingKeepMs = 24LL * 60 * 60 * 1000;  // how long a finished pairing's answer is kept for a phone that has not read it

// The spaces of a device's store that hold secrets, which a host keeps in storage the platform protects: the vault keys (core.keys), the Recovery Kit until it is
// confirmed saved (core.meta), and the key of each saved page's file (SPEC 6.9), which is part of the replicated tree (core.state) and of the commands waiting to be
// delivered (core.pending). The other spaces hold ids, public records and sealed bytes.
// How many ids of what tab.close and tab.forget removed the core keeps (the evidence of removals.h: a thing that is merely absent was not necessarily removed).
constexpr size_t kRemovedNoted = 4096;
constexpr const char* kSecretSpaces[] = {"core.keys", "core.meta", "core.state", "core.pending"};

// What a member that reports the hosted vault's sweep keeps of the journal entries it applies (SPEC 8.8, the reporter's duties; sweep_report.h). The core tells it which nodes
// each entry created or changed and has it saved inside the transaction that saves the cursor, so neither is ever kept without the other, and nothing is acknowledged before both are.
class JournalRecord {
 public:
  virtual ~JournalRecord() = default;
  // A node of the confirmed tree that the entry at `seq` created or changed, as that change left it.
  virtual void Changed(const Node& node, int64_t seq) = 0;
  // Every entry after `after` up to `through` has been applied, and Changed was told what each did.
  virtual void Applied(int64_t after, int64_t through) = 0;
  // Inside the store transaction that saves `cursor` in the journal `journal` names (a vault at one place; a move changes it). Throws to undo the whole save.
  virtual void Save(Store& store, const std::string& journal, int64_t cursor) = 0;
};

// What a desktop keeps of some rows beside the state (entry_rows.h), which a stored state does not hold: it is told of each command of the journal, and what it keeps is saved with the
// cursor, in one transaction. A core without one, and a build that knows none, write the store without the mark that says so, and then nothing that was kept is believed.
class RowWatch {
 public:
  virtual ~RowWatch() = default;
  // The core was loaded from its store. `kept`: what ToSave gave with this very state; none: nothing is known of the rows but the state.
  virtual void Load(const State& confirmed, int64_t cursor, const std::optional<std::string>& kept) = 0;
  // The replica was made anew from another state (a snapshot). The commands that wait are still the same.
  virtual void Rebuilt(const State& confirmed, int64_t cursor) = 0;
  // Before and after the replica applies one command of the journal.
  virtual void Applying(const Crypto& crypto, const State& confirmed, const Json& command) = 0;
  virtual void Applied(const Crypto& crypto, const State& confirmed, const ApplyContext& context) = 0;
  // What is to be kept now, or none when the store has it already. Saved: it is on the disk.
  virtual std::optional<std::string> ToSave(const Replica& replica) = 0;
  virtual void Saved() = 0;
  // Whether a queued command is one that is looked at once more before it is sent (SettleOutbox), so that it waits while the replica is not level with the Hub.
  virtual bool Asks(const Json& command) const = 0;
  // What goes out in the place of a queued command that must not have its effect any more, with the same id; none: the command itself.
  virtual std::optional<Json> Instead(const Crypto& crypto, const Replica& replica, const Replica::Pending& waits) = 0;
};

class DeviceCore {
 public:
  // Loads what an earlier run stored (an empty store is a new device). The tables must outlive the object.
  DeviceCore(const crescent_crypto* crypto, const crescent_store* store);
  ~DeviceCore();
  DeviceCore(const DeviceCore&) = delete;
  DeviceCore& operator=(const DeviceCore&) = delete;

  // The record of what entries name, for a host that reports the hosted vault's sweep; it must outlive the core. Without one nothing is kept.
  void set_record(JournalRecord* record) { record_ = record; }
  // Loads it at once. It must outlive the core.
  void set_rows(RowWatch* rows);
  // Which journal the cursor is a position in: the vault, and the moves of it this device has followed.
  std::string JournalName() const;

  // Which key handle is this device's key. The public key must match the one stored (KEY_MISMATCH otherwise).
  Json SetDeviceKey(uint64_t handle, const Bytes& public_key);
  Json Status() const;

  // ---- vault, Recovery Kit, revocation (desktop) ----
  Json CreateVault();
  Json CreateRecoveryKit();
  Json RevokeDevice(const std::string& device);
  // A membership record this device made (a Kit, a revocation, an approval) that the journal has not delivered yet, and a Recovery Kit the person has
  // not confirmed saving. After a crash these are how the work is resumed: resubmit `record` to the Hub, or cancel it; the Kit code stays available until
  // ConfirmKitSaved().
  // `record` is the one to resubmit (type "vault.create": createVault; otherwise appendMember), `pairingId` is the approval waiting on it, `kit` the code not yet confirmed.
  Json PendingMembership() const;
  Json ConfirmKitSaved();
  Json CancelMembership();

  // ---- moving the Hub (SPEC 8.9) ----
  // A device that follows a Hub: the records and the whole chain the Hub it asked offers (GET /v2/handover). The chain must extend the one this device knows
  // (LearnMembership); then VerifyHubMoves against the Hub key this device pinned; then, in ONE store transaction, the pin, the index and hash of the last record, and
  // `rebaseAfterMove` when that record's `upTo` is below this device's cursor. {"ok":true,"index":n,"to":device,"rebase":bool}; an error changes nothing.
  Json AcceptHubMoves(const std::vector<Json>& moves, const std::vector<Json>& membership);
  // The Hub being left, which this device is: the signed record that hands the Hub to `to_public_key` (a member of the chain), on top of the whole chain it knows.
  // {"ok":true,"record":{...}}. Nothing is stored (the Hub keeps the record).
  Json SignHubMove(const std::string& move_id, const Bytes& to_public_key, int64_t up_to, int64_t index, const std::string& prev);
  int64_t hub_move_index() const { return hub_move_index_; }
  const std::string& hub_move_hash() const { return hub_move_hash_; }
  bool rebase_after_move() const { return rebase_after_move_; }

  // ---- moving the whole Hub (README, "Moving the whole Hub to Crescent Cloud and back") ----
  // A device that follows a Hub, after the vault moved to Crescent Cloud or to a computer: `receipts` are the vault's (an array, oldest first; they may start before the
  // ones this device saw) and `membership` the chain, which must extend the one this device knows (none: that very chain). They are verified from the Hub key this device pinned (hosting_transfer.h:
  // FollowHostingPin); then, in ONE store transaction, the chain, the pin and the position. The commands waiting stay queued and go to the new Hub.
  // {"ok":true,"moved":false} when there is nothing to change, else {"ok":true,"moved":true,"to":"cloud"|"computer","hubPublicKey":..,"index":n}; an error changes nothing.
  Json AcceptHostingMove(const Json& receipts, const std::vector<Json>& membership);

  // ---- commands and delivery (SPEC 7) ----
  // {"id"?,"actor","cause"?,"at"?,"ops"} -> {"ok":true,"commandId","deviceSeq","existing"?}
  Json Command(const Json& command);
  std::string NewId() const;  // a fresh id, for a command whose maker has to know it first
  // Right after a pull that reached the Hub's head, and before OutboxNext: a queued command that RowWatch::Instead takes back is sealed again under its own deviceSeq and id with what goes
  // in its place. The Hub had not taken it (it would be in the journal), and its number has to be used, or nothing behind it could go. Throws STORAGE or CRYPTO, with nothing changed.
  void SettleOutbox();
  // `level`: false when the replica may be behind the Hub: then it ends before the first command that RowWatch::Asks about.
  Json OutboxNext(int max, bool level = true) const;
  Json OutboxResult(const std::string& command_id, const Json& receipt);
  Json ApplyJournal(const Json& entries);
  // The chain of membership records as the Hub holds it, learned ahead of the content: for a replica stopped at an entry it cannot read, who has access and under which key
  // does not wait for that entry (it may have been sent by the very device to be removed). The records must be a chain that extends the one this device knows; the keys
  // they wrap to this device are installed, a change this device made that they hold is no longer waiting, and queued commands are sealed under the newest epoch. The
  // cursor, the replicated state and what each journal entry is checked against are untouched: the replay meets these records in their turn and accepts only them.
  // {"ok":true,"learned":n}
  Json LearnMembership(const std::vector<Json>& membership);
  Json Bootstrap(const Json& answer);
  Json Snapshot();
  Json ExportBackup() const;
  // What a journal entry's envelope, or a snapshot of this vault, holds, opened with the key of its epoch: {"ok":true,"command":…} or {"ok":true,"state":…,"upTo":n}, or
  // {"ok":false,"error":CODE}. For reading again what ApplyJournal or Bootstrap has taken (they make the checks of who wrote it): nothing is changed.
  Json OpenEntry(const Json& envelope) const;
  Json OpenCheckpoint(const Json& snapshot) const;
  Json ViewJson() const;
  Json ConfirmedViewJson() const;
  // What the CONFIRMED state shows of removals (removals.h: RemovalEvidence): {"hidden":[ids in the Trash or under something that is],"purged":[tombstones],"closed":[ids that tab.close or tab.forget
  // of another device removed while this device applied the journal: the newest 4096, kept here in the store and not in the replicated state]}. For a tree answer to carry (desktop.cc).
  Json RemovalEvidenceJson() const;
  Json NodeJson(const std::string& id) const;
  // Who last placed each node (made it, moved it, put it in the Trash): {"ok":true,"by":{"<node id>":"<device id>"}}. A node this device does not have, or whose placement this device did not see
  // written, is left out. Not part of the replicated state: for telling the person which device did something.
  Json PlacedByJson(const std::vector<std::string>& ids) const;
  Json ChildrenJson(const std::string& parent) const;
  Json StateHash(bool view) const;
  Json ReindexCommands(const std::string& parent) const;

  // ---- pairing, desktop side (this device is the Hub) ----
  Json PairingBegin(const Json& options);                       // {"routes":[…],"ttlMs"?,"now"}
  Json PairingRequest(const Json& request, int64_t now_ms);
  Json PairingStatus(const std::string& pairing_id) const;      // the current answer for the phone's poll
  // `now_ms`: an approval after the code's deadline is refused (the code is the only thing that vouches for the phone).
  Json PairingDecide(const std::string& pairing_id, bool approve, int64_t now_ms);
  // Ends the code that is showing: a phone that scanned or copied it is refused from now on, and a request of it that nobody has decided is dropped. Without a code it does nothing.
  Json PairingCancel();
  // The approval is served to the phone only once its record is journaled: call this after the Hub accepted it.
  Json PairingPublish(const std::string& pairing_id);
  // After a restart: publishes every staged approval whose record the journal has delivered. Returns {"published":[pairing ids]}.
  Json PairingPublishJournaled();

  // ---- pairing, phone side ----
  Json PairingMakeRequest(const std::string& qr_text, const std::string& device_name, const std::string& platform);
  Json PairingAccept(const Json& response);
  // Initial enrollment on a hosted Hub. The caller verifies the hosted transport before installing the signed membership.
  Json AcceptHostedMembership(const Json& args);
  // ---- restore ----
  Json RestoreWithKit(const std::string& kit, const Json& backup);

  // The pairing this phone is in the middle of (an id the desktop gave it), or empty.
  std::string PairingIdInProgress() const;
  const std::string& device_id() const { return device_id_; }
  const std::string& vault() const { return vault_; }
  const Crypto& crypto() const { return crypto_; }
  const Bytes& public_key() const { return key_.public_key; }
  uint64_t key_handle() const { return key_.handle; }
  const std::vector<Json>& chain_records() const { return records_; }
  // The Hub's public key this device pinned when it paired (a phone); empty on a desktop, which is the Hub itself.
  const Bytes& hub_public_key() const { return hub_public_; }
  int64_t cursor() const { return replica_ ? replica_->cursor() : 0; }
  // The replicated state and the commands waiting over it, to read a part of either without serialising the whole view. Null before there is a state.
  const Replica* replica() const { return replica_.get(); }

 private:
  friend class DesktopReplica;
  // The joining desktop uses this to commit its capture receipt together
  // with the outbox row. Both records must be in this same device store.
  struct CaptureReceipt { const char* space; std::string key; Json value; };
  Json CommandWithReceipt(const Json& command, const CaptureReceipt* receipt);
  // AcceptHostingMove for a computer: `pinned` is the key its relationship holds (the founder of a vault made at the service holds none in the core), and `also` gives
  // the rows to commit with the new pin, from the answer. It may throw to refuse, with nothing changed.
  Json FollowHosting(const Bytes& pinned, const Json& receipts, const std::vector<Json>& membership,
                     const std::function<std::vector<CaptureReceipt>(const Json& answer)>& also);
  struct PendingEntry { Json command; int64_t base_seq = 0; Json envelope; bool delivered = false; };
  struct PairSession { Bytes secret; int64_t expires = 0; int attempts = 0; std::string bound_device; std::string pairing_id; };
  struct Joiner { std::string device, name, platform; Bytes public_key; std::string state; Json response; Json staged; int64_t at = 0; };

  void Load();
  void Save(const CaptureReceipt* receipt = nullptr, const std::vector<CaptureReceipt>* rows = nullptr);  // the whole device state, one transaction
  // Takes a longer chain that was checked to extend the known one: its keys, a waiting change it holds, this device's revocation.
  void Adopt(const std::vector<Json>& membership);
  void LoadRows();
  void Reload();                     // drop memory, read the store again (after a failed save)
  void BuildReplica(const Json& state, int64_t cursor, int64_t floor);
  Json Fail(const std::string& code, const std::string& message) const;
  void RequireKey() const;
  void RequireMember() const;
  bool StoredJoiner(const std::string& id) const;
  // The founding record while the journal has not delivered it back (a crash between creating the vault and journaling it resumes from here).
  std::optional<Json> FoundingRecord() const;
  void SetLastSnapshot(const Json& snapshot) { last_snapshot_ = snapshot; snapshot_dirty_ = true; }
  Chain KnownChain() const;          // the whole known chain
  int64_t KnownEpoch() const;
  const Bytes& VaultKey(int64_t epoch) const;
  void Reseal();
  // Vault keys the known chain wraps to this device and the core does not hold yet (throws when a wrap does not open: nothing is changed).
  std::map<int64_t, Bytes> LearnFrom(const std::vector<Json>& records) const;
  void Learn();
  Json SealEntry(const PendingEntry& e, int64_t device_seq, int64_t epoch) const;
  Json BoundedConflicts(size_t after_seq) const;

  Crypto crypto_;
  Store store_;
  JournalRecord* record_ = nullptr;
  RowWatch* rows_ = nullptr;
  bool rows_kept_ = false;                   // the store was last written by a build with a RowWatch, so what that kept is of this very state
  KeyPair key_;
  bool has_key_ = false;
  std::string device_id_, vault_, role_ = "none";
  Bytes stored_public_;
  Bytes hub_public_;
  bool hosted_hub_ = false;
  int64_t hub_move_index_ = 0;               // the last hub.move this device accepted, or made the Hub of (SPEC 8.9)
  std::string hub_move_hash_;
  bool rebase_after_move_ = false;           // a move placed the Hub below this device's cursor: bootstrap from the Hub and send this device's state as a union
  int64_t hosting_index_ = 0;                // the last receipt of a move of the whole Hub this device followed
  std::string hosting_hash_;
  std::vector<Json> records_;                // the known chain
  size_t k_ = 0;                             // membership entries consumed from the journal stream
  std::optional<Chain> state_;               // the chain after k_ records
  std::map<int64_t, Bytes> keys_;            // epoch -> vault key (the host protects this store space)
  std::unique_ptr<Replica> replica_;
  std::map<int64_t, PendingEntry> pending_;  // deviceSeq -> entry
  std::map<std::string, int64_t> ids_;       // command id -> deviceSeq, for commands made on this device
  std::map<std::string, int64_t> counters_;  // last deviceSeq consumed per device
  int64_t next_device_seq_ = 1;
  int64_t reader_floor_ = 2;
  int64_t anchor_index_ = 0;
  std::string anchor_hash_;
  std::optional<Json> last_snapshot_;
  std::optional<Json> blocked_;              // {seq, code} of the replica
  std::optional<Json> member_in_flight_;     // a membership record this device made that the journal has not delivered yet
  std::optional<Json> pending_kit_;          // {code, file}: a Recovery Kit made but not yet confirmed as saved
  std::optional<Json> phone_pairing_;        // phone side: {secret, hub, vault, device name…}
  std::optional<PairSession> session_;       // desktop side
  std::map<std::string, Joiner> joiners_;
  size_t saved_records_ = 0;
  std::set<int64_t> saved_keys_;
  std::set<int64_t> saved_pending_;
  std::set<std::string> saved_ids_;
  std::vector<std::string> removed_noted_;  // ids a tab.close or tab.forget removed from the confirmed tree as the journal was applied, oldest first (at most kRemovedNoted)
  std::map<std::string, std::string> trashed_in_;  // a Space, folder or split in the Trash -> the Profile it was live in when it went there, where its mark does not say it (none, or another's)
  bool removed_dirty_ = false;               // removed_noted_ or trashed_in_ changed since it was stored
  std::set<int64_t> dirty_pending_;          // pending rows to rewrite on the next save
  bool state_dirty_ = true;                  // the confirmed state changed since it was stored
  bool needs_bootstrap_ = false;             // paired (enrolled by the desktop) but the first bootstrap has not completed
  bool snapshot_dirty_ = false;              // last_snapshot_ changed since it was stored (it has its own row: it can be megabytes)
  bool joiners_dirty_ = false;               // a finished or staged pairing changed since it was stored
  std::set<std::string> saved_joiners_;
  bool mutated_ = false;
};

// Parses a Recovery Kit given as the code ("CRKIT2-…") or the file JSON.
Kit ParseKitText(const Crypto& crypto, const std::string& text);

}  // namespace crescent::sync
