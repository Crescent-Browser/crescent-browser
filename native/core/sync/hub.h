// Copyright 2026 Crescent Authors. MIT License.
// The Hub's journal rules (SPEC 8) held in memory. The persistent in-browser Hub wraps this with a store; the vectors in
// packages/protocol/vectors/hub.json define the answers, and packages/protocol/src/refhub.mjs is the reference.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "native/core/sync/crypto.h"
#include "native/core/sync/envelope.h"
#include "native/core/sync/hub_move.h"
#include "native/core/sync/json.h"
#include "native/core/sync/membership.h"
#include "native/core/sync/store.h"

namespace crescent::sync {

constexpr int64_t kStaleDays = 90;
// How long a stored file that no node of the tree names is kept before a desktop Hub deletes it (SPEC 8.8). Counted from the first sweep that found it unnamed, and never from less than this long after
// the file was last put (a device that still has the file and whose command is late puts it back, so the file is not lost). Only time the Hub observed counts (PlanBlobSweep): the time between two
// sweeps counts for at most kFileSweepMaxStepMs, so a clock set forward (or a Hub that was off for a month) shortens nothing.
constexpr int64_t kUnusedFileGraceMs = 30LL * 24 * 60 * 60 * 1000;
constexpr int64_t kFileSweepMaxStepMs = 12LL * 60 * 60 * 1000;  // twice the host's sweep period (publisher.h kFileSweepEverySeconds, six hours)
constexpr size_t kMaxPullBytes = 1024 * 1024 - 1024;  // a pull page holds at most this many bytes of entries (and at least one): the rest of the 1 MiB body is for head, compactedThrough and the braces

// One change of what a persistent Hub keeps in the host's store: spaces "hub.journal" (seq -> {kind, body}), "hub.records" (index -> record), "hub.meta" (key "state"),
// "hub.blobs" (hash -> BlobNote, and "_sweep": the time of the last sweep of unused files) and, for a move of the Hub, "hub.move" and "hub.moves". A PersistentHub also keeps "hub.nonces" (UseNonce).
struct HubChange { std::string space, key, value; bool del = false; };

// Where a Hub keeps its sealed files (SPEC 8.8). They are the host's (files on disk in the browser), outside the journal's store: a file of up to 12 MiB
// is never part of a store transaction, and the Hub never holds them all in memory. A call that cannot read or write throws ProtocolError("STORAGE").
class BlobStore {
 public:
  virtual ~BlobStore() = default;
  virtual bool Has(const std::string& hash) = 0;
  // Keeps the file, replacing what is kept under that hash. false: the host has no room for it (its own limit counts every other file, or the
  // disk), which the Hub answers STORAGE_FULL.
  virtual bool Put(const std::string& hash, const Bytes& sealed) = 0;
  // The bytes kept under the hash, as stored: the Hub checks them against the hash.
  virtual std::optional<Bytes> Get(const std::string& hash) = 0;
  virtual bool Delete(const std::string& hash) = 0;
  // Every file and its length, sorted by hash.
  virtual std::vector<std::pair<std::string, int64_t>> List() = 0;
};

// What a Hub keeps of each stored file besides the bytes (the host's store, space "hub.blobs", key = hash; the key "_sweep" holds the time of the last sweep). Times are not dates: the sweep only counts
// time it observed between its own runs (PlanBlobSweep), so a clock that jumps cannot make a file old.
struct BlobNote {
  int64_t put_at = 0;      // the Hub's clock when the file was last put, until the next sweep has counted it (then 0): used only for the part of that sweep's window that came after the put
  int64_t age_ms = 0;      // observed time since the last put
  int64_t unnamed_ms = 0;  // observed time since the sweep that first found no node naming it (counted only while `unnamed`)
  bool unnamed = false;    // no node named it at the last sweep
  bool operator==(const BlobNote& other) const { return put_at == other.put_at && age_ms == other.age_ms && unnamed_ms == other.unnamed_ms && unnamed == other.unnamed; }
};
// The sweep's decisions (SPEC 8.8), pure: no clock but the times given, no store. `notes` is what the Hub kept, `stored` the hashes of the files the Hub has, `named` the hashes the tree names now or
// named at any time since the last sweep (the host reads them from the journal).
//  - The step is the time observed since the previous sweep: `now_ms - previous_ms`, never negative (a clock set back counts nothing), at most `max_step_ms` (a clock set forward, or a Hub that
//    was off, counts little), and nothing at the first sweep (`previous_ms` 0). Both ages are sums of steps, never differences of dates.
//  - A file the notes know nothing of counts as put now and is not stepped; a put after the previous sweep counts only the time after the put (and is then forgotten: put_at is 0 after a sweep).
//  - A named file has no unnamed time. One first found unnamed starts counting at that sweep (it was named, or not known, at the one before); one that was unnamed at the last sweep too adds the step.
//  - A file is removed when it has been unnamed for `grace_ms` or more AND was last put `grace_ms` or more ago (both observed); any other stays.
//  - Notes of files that are not stored are dropped.
struct BlobSweepPlan {
  std::map<std::string, BlobNote> notes;  // what to keep, for every stored file that stays
  std::vector<std::string> remove;        // the files to delete
};
BlobSweepPlan PlanBlobSweep(const std::map<std::string, BlobNote>& notes, const std::vector<std::string>& stored, const std::set<std::string>& named, int64_t now_ms, int64_t previous_ms,
                            int64_t max_step_ms, int64_t grace_ms);

// Files in memory, with a room in bytes (no limit unless one is set): for tests and tools.
class MemoryBlobStore : public BlobStore {
 public:
  void set_quota(int64_t bytes) { quota_ = bytes; }  // < 0: no limit
  bool Has(const std::string& hash) override { return files_.count(hash) > 0; }
  bool Put(const std::string& hash, const Bytes& sealed) override;
  std::optional<Bytes> Get(const std::string& hash) override;
  bool Delete(const std::string& hash) override { return files_.erase(hash) > 0; }
  std::vector<std::pair<std::string, int64_t>> List() override;

 private:
  std::map<std::string, Bytes> files_;
  int64_t quota_ = -1;
};

class Hub {
 public:
  explicit Hub(const Crypto* crypto) : crypto_(crypto) {}
  // Rebuilds a Hub from what a previous one stored (an empty store gives an empty Hub); everything is re-verified on the way in.
  static Hub FromStore(const Crypto* crypto, const Store& store);
  // What changed since the last call, for the host's store (journal entries put or deleted; "hub.meta" is rewritten whenever anything changed).
  std::vector<HubChange> TakeChanges();
  bool dirty() const { return !changes_.empty() || meta_dirty_ || snapshot_dirty_ || move_dirty_; }

  // The calls of SPEC 8.3 and 8.8 with the arguments of vectors/hub.json (a file in base64 there); every answer is {"ok":true,...} or {"ok":false,"error":CODE,...}.
  Json Call(const std::string& call, const Json& args, int64_t now_ms);

  // The host's files (not owned; it outlives the Hub). Without them the file calls answer UNAVAILABLE.
  void set_blobs(BlobStore* blobs) { blobs_ = blobs; }
  BlobStore* blobs() const { return blobs_; }

  Json CreateVault(const Json& record, int64_t now);
  Json AppendMember(const Json& record, int64_t now);
  Json Append(const Json& envelope, int64_t now);
  Json Pull(const std::string& device, int64_t after, int64_t limit, int64_t now);
  Json Ack(const std::string& device, const Json& seq, int64_t now);
  Json PutSnapshot(const Json& snapshot, int64_t now);
  Json Compact(int64_t now);
  Json Bootstrap(const std::string& device, int64_t now);
  Json Seed(const Json& checkpoint, int64_t now);
  // GET /v2/handover: {"moves":[...],"membership":[the whole chain]} for an active ordinary member.
  Json Handover(const std::string& device, int64_t now);
  // Files (SPEC 8.8), for active member-role devices. GetBlob answers {"ok":true} and fills `out`.
  Json PutBlob(const std::string& device, const std::string& hash, const Bytes& sealed, int64_t now);
  Json GetBlob(const std::string& device, const std::string& hash, int64_t now, Bytes* out);
  Json DeleteBlob(const std::string& device, const std::string& hash, int64_t now);
  // A page of the files after `after` ("" from the start), sorted by hash: {"blobs":[{hash,bytes}],"more":bool}; limit 1-1000.
  Json ListBlobs(const std::string& device, const std::string& after, int64_t limit, int64_t now);
  // The desktop Hub's own sweep of the files nothing names (SPEC 8.8), given the hashes the tree names now or named since the last sweep (read by the caller at one journal head, from the Hub's own
  // journal): deletes those PlanBlobSweep says and keeps its notes and the time of this sweep. {"ok":true,"stored":n,"named":n,"unnamed":n,"deleted":n,"stuck":n}; a file that could not be deleted
  // keeps its notes and is tried again at the next sweep. MOVING while a move of the Hub is under way (any state: SPEC 8.9), UNAVAILABLE without files.
  Json SweepBlobs(const std::set<std::string>& named, int64_t now_ms, int64_t grace_ms, int64_t max_step_ms = kFileSweepMaxStepMs);
  // What this Hub keeps of a file besides the bytes (a hash it has no note of: all zeros), and when it last swept (0: never). For tests and tools.
  BlobNote BlobNoteOf(const std::string& hash) const;
  int64_t LastSweepAt() const { return last_sweep_ms_; }

  // ---- Moving the Hub (SPEC 8.9) ----
  // The move under way, as the host keeps it in the Hub's store (space "hub.move", one JSON object with at least "state": "prepared" | "frozen" | "offered" | "moved" and "from",
  // the Hub's own device). While the state is anything but "prepared" the Hub is FROZEN: every write of another device is UNAVAILABLE (retried by every client), reads go on, and the
  // Hub's own device may still send what its outbox holds and store its checkpoint. Persisted with the next TakeChanges, with whatever else that call changed.
  const std::optional<Json>& move() const { return move_; }
  void SetMove(const Json& move);
  void ClearMove();
  bool frozen() const;
  // The hub.move records this Hub keeps, oldest first, at most kMaxHubMoves (space "hub.moves").
  const std::vector<Json>& moves() const { return moves_; }
  void AddMove(const Json& record);
  // Devices that said (header Crescent-Follows) that they follow a Hub that moves.
  bool Follows(const std::string& device) const { return follows_.count(device) > 0; }
  void NoteFollows(const std::string& device);

  int64_t head() const { return head_; }
  // What the transport needs to authenticate a request: the device's key and role, if it is (or was) a member.
  struct MemberView { Bytes public_key; std::string role; bool active = false; };
  std::optional<MemberView> MemberOf(const std::string& device) const;
  bool has_vault() const { return chain_.has_value(); }
  // The membership records journaled so far, in order. The desktop that hosts this Hub reads them when its replica cannot get that far in the journal.
  const std::vector<Json>& records() const { return records_; }
  // How far a device has said it applied the journal (the "ack" call, SPEC 7.4), and when it last made a call that counted (ms): 0 for never.
  int64_t AckOf(const std::string& device) const { return Of(acks_, device); }
  int64_t LastSeenOf(const std::string& device) const { return Of(last_seen_, device); }
  // How far the journal has been compacted, and how far the stored snapshot reaches (0 without one).
  int64_t compacted_through() const { return compacted_through_; }
  int64_t SnapshotUpTo() const { return snapshot_ ? snapshot_->Get("upTo")->as_int() : 0; }

 private:
  struct Receipt { int64_t seq = 0; std::string digest, device, command_id; };
  struct WrapRecord { int64_t epoch = 0; std::string device, wrap; };
  struct Entry { int64_t seq = 0; std::string kind; Json body; };

  static int64_t Of(const std::map<std::string, int64_t>& values, const std::string& device) {
    const auto found = values.find(device);
    return found == values.end() ? 0 : found->second;
  }
  const Member& MemberFor(const std::string& device, bool writer) const;
  void Touch(const std::string& device, int64_t now) { last_seen_[device] = now; meta_dirty_ = true; }
  Json MetaJson() const;
  int64_t StoreRecord(const Json& record);
  void IndexWraps(const Json& record);
  Json Wrapped(const ProtocolError& e) const;
  BlobStore& FilesFor(const std::string& device, const std::string& hash) const;
  void NotePut(const std::string& hash, int64_t now);
  void WriteNote(const std::string& hash);
  void RefuseWhenFrozen(const std::string& device) const;  // UNAVAILABLE for a write of any device but the Hub's own while a move has frozen the Hub  // the member check, the hash's form, the host's files

  const Crypto* crypto_;
  BlobStore* blobs_ = nullptr;
  std::optional<Chain> chain_;
  std::vector<Json> records_;
  std::vector<int64_t> member_seqs_;  // seq of each membership record (0 = at or before a seed point)
  int64_t epoch_start_ = 0;           // seq of the record that began the current key epoch (0 = at or before a seed point)
  int64_t head_ = 0;
  std::map<int64_t, Entry> journal_;
  std::map<std::string, Receipt> receipts_;  // "device:deviceSeq"
  std::map<std::string, int64_t> command_index_;  // "device\0commandId" -> deviceSeq, for the receipts still held
  std::map<std::string, int64_t> last_device_seq_, acks_, last_seen_;
  int64_t compacted_through_ = 0;
  std::optional<Json> snapshot_;
  std::vector<WrapRecord> wraps_;
  std::vector<HubChange> changes_;
  bool meta_dirty_ = false;
  bool snapshot_dirty_ = false;
  std::optional<Json> move_;
  bool move_dirty_ = false;
  std::vector<Json> moves_;
  std::set<std::string> follows_;
  std::map<std::string, BlobNote> blob_notes_;  // "hub.blobs": hash -> BlobNote, kept with the journal (a compaction leaves it alone)
  int64_t last_sweep_ms_ = 0;                    // "hub.blobs" key "_sweep": the Hub's clock at the last sweep
};

// A Hub whose every call is persisted to the host's store in ONE transaction (a call that fails to persist is rolled back and answers STORAGE, and the
// in-memory Hub is rebuilt from what the store holds). This is what runs inside the desktop browser process.
class PersistentHub {
 public:
  PersistentHub(const Crypto* crypto, const crescent_store* store, BlobStore* blobs = nullptr);
  Json Call(const std::string& call, const Json& args, int64_t now_ms);
  // The move under way, and the records, written in one transaction with nothing else (a failure answers UNAVAILABLE and the Hub is rebuilt from the store).
  Json SetMove(const Json& move);
  Json ClearMove();
  Json AddMove(const Json& record);
  Json NoteFollows(const std::string& device);
  Hub& hub() { return hub_; }
  // A file call with the bytes as they travel (no base64): the transport's PUT and GET /v2/blob/<hash>. Answers as Call does; GetBlob fills `out`.
  // A put whose store commit fails takes the file it wrote back out, as the rest of the call is rolled back.
  Json PutBlob(const std::string& device, const std::string& hash, const Bytes& sealed, int64_t now_ms);
  Json GetBlob(const std::string& device, const std::string& hash, int64_t now_ms, Bytes* out);
  // Hub::SweepBlobs, its answer and the notes it changed written in one transaction (a failed write answers UNAVAILABLE and the Hub is rebuilt from the store).
  Json SweepBlobs(const std::set<std::string>& named, int64_t now_ms, int64_t grace_ms, int64_t max_step_ms = kFileSweepMaxStepMs);

  // The requests the transport has accepted, so that none is good a second time (SPEC 10.1: a repeated (device, nonce) inside the clock window is refused). Kept in
  // the store, so that a restart does not forget them. `id` names the request (a hash of the device and nonce); what was used more than `keep_ms` ago is dropped, a
  // request that old being refused for its age. kFresh: recorded now. kUsed: seen before. kUnavailable: the store could not keep it, and the request must not be acted
  // on (it counts as used for as long as this object lives).
  enum class Nonce { kFresh, kUsed, kUnavailable };
  Nonce UseNonce(const std::string& id, int64_t now_ms, int64_t keep_ms);

 private:
  Json Persist(Json result);  // writes what the call changed in one transaction, or answers UNAVAILABLE and rebuilds the Hub

  const Crypto* crypto_;
  Store store_;
  BlobStore* blobs_;
  Hub hub_;
  std::map<std::string, int64_t> nonces_;  // "hub.nonces": request id -> when it was used
};

}  // namespace crescent::sync
