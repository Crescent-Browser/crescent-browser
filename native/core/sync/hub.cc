// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/hub.h"

#include "native/core/sync/bytes.h"
#include "native/core/sync/model.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <iterator>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace crescent::sync {
namespace {

constexpr int64_t kDayMs = 24LL * 60 * 60 * 1000;

Json Fail(const std::string& code, std::initializer_list<std::pair<const char*, Json>> extra = {}) {
  Json r = Json::MakeObject();
  r.Set("ok", false);
  r.Set("error", code);
  for (const auto& kv : extra) r.Set(kv.first, kv.second);
  return r;
}
Json Ok() { Json r = Json::MakeObject(); r.Set("ok", true); return r; }
bool IsSafeInt(const Json* v) { return v && v->is_int(); }
bool IsOk(const Json& r) { const Json* v = r.Get("ok"); return v && v->is_bool() && v->as_bool(); }
bool IsBlobHash(const std::string& h) {
  if (h.size() != 64) return false;
  for (char c : h) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}

}  // namespace

Json Hub::Wrapped(const ProtocolError& e) const {
  Json r = Fail(e.code());
  r.Set("message", std::string(e.what()));
  return r;
}

bool MemoryBlobStore::Put(const std::string& hash, const Bytes& sealed) {
  int64_t used = 0;
  for (const auto& kv : files_) if (kv.first != hash) used += static_cast<int64_t>(kv.second.size());
  if (quota_ >= 0 && used + static_cast<int64_t>(sealed.size()) > quota_) return false;
  files_[hash] = sealed;
  return true;
}
std::optional<Bytes> MemoryBlobStore::Get(const std::string& hash) {
  auto it = files_.find(hash);
  if (it == files_.end()) return std::nullopt;
  return it->second;
}
std::vector<std::pair<std::string, int64_t>> MemoryBlobStore::List() {
  std::vector<std::pair<std::string, int64_t>> out;
  for (const auto& kv : files_) out.emplace_back(kv.first, static_cast<int64_t>(kv.second.size()));  // std::map: by hash
  return out;
}

Json Hub::Call(const std::string& call, const Json& args, int64_t now) {
  try {
    auto arg = [&](size_t i) -> const Json* { return args.is_array() && i < args.items().size() ? &args.items()[i] : nullptr; };
    // every call has required arguments: a missing one is a bad request, never a null dereference
    const bool needs_first = call == "createVault" || call == "appendMember" || call == "append" || call == "putSnapshot" || call == "seed" || call == "pull" || call == "ack" || call == "bootstrap";
    if (needs_first && !arg(0)) return Fail("BAD_REQUEST", {{"message", Json("missing argument")}});
    if ((call == "pull" || call == "ack" || call == "bootstrap") && !arg(0)->is_string()) return Fail("BAD_REQUEST", {{"message", Json("the device must be a string")}});
    auto str = [&](size_t i) -> std::string { const Json* a = arg(i); return a && a->is_string() ? a->as_string() : std::string(); };
    if (call == "createVault") return CreateVault(*arg(0), now);
    if (call == "appendMember") return AppendMember(*arg(0), now);
    if (call == "append") return Append(*arg(0), now);
    if (call == "pull") {
      const Json* after = arg(1);
      const Json* limit = arg(2);
      if ((after && !after->is_int()) || (limit && !limit->is_int())) { MemberFor(str(0), false); throw ProtocolError("BAD_REQUEST", "cursor or limit"); }
      return Pull(str(0), after ? after->as_int() : 0, limit ? limit->as_int() : 100, now);
    }
    if (call == "ack") return Ack(str(0), arg(1) ? *arg(1) : Json(), now);
    if (call == "putSnapshot") return PutSnapshot(*arg(0), now);
    if (call == "compact") return Compact(now);
    if (call == "bootstrap") return Bootstrap(str(0), now);
    if (call == "seed") return Seed(*arg(0), now);
    if (call == "handover") return Handover(str(0), now);
    if (call == "freeze") {  // the host's call, not a protocol call (vectors/hub-move.json): `from` is the Hub's own device, which may still write
      Json move = Json::MakeObject();
      move.Set("state", "frozen"); move.Set("from", str(0)); move.Set("moveId", "");
      SetMove(move);
      return Ok();
    }
    if (call == "unfreeze") { ClearMove(); return Ok(); }
    if (call == "putBlob") {
      FilesFor(str(0), str(1));  // who may, and the hash, before the bytes are read (as the reference Hub does)
      const Json* bytes = arg(2);
      Bytes sealed;
      try { sealed = DecodeBase64(bytes && bytes->is_string() ? bytes->as_string() : std::string("!")); } catch (const ProtocolError&) { throw ProtocolError("BAD_REQUEST", "bytes"); }
      return PutBlob(str(0), str(1), sealed, now);
    }
    if (call == "getBlob") {
      Bytes sealed;
      Json r = GetBlob(str(0), str(1), now, &sealed);
      if (IsOk(r)) r.Set("bytes", Base64(sealed));
      return r;
    }
    if (call == "deleteBlob") return DeleteBlob(str(0), str(1), now);
    if (call == "listBlobs") {
      const Json* after = arg(1);
      const Json* limit = arg(2);
      if (!after || !after->is_string() || !limit || !limit->is_int()) { MemberFor(str(0), true); throw ProtocolError("BAD_REQUEST", "after or limit"); }
      return ListBlobs(str(0), after->as_string(), limit->as_int(), now);
    }
    return Fail("BAD_REQUEST", {{"message", Json("unknown call")}});
  } catch (const ProtocolError& e) {
    return Wrapped(e);
  }
}

std::optional<Hub::MemberView> Hub::MemberOf(const std::string& device) const {
  if (!chain_) return std::nullopt;
  auto it = chain_->members.find(device);
  if (it == chain_->members.end()) return std::nullopt;
  return MemberView{it->second.public_key, it->second.role, it->second.active};
}

void Hub::RefuseWhenFrozen(const std::string& device) const {
  if (!frozen()) return;
  const Json* from = move_->Get("from");
  if (from && from->is_string() && from->as_string() == device) return;
  throw ProtocolError("UNAVAILABLE", "the Hub is being moved to another computer");
}
bool Hub::frozen() const {
  if (!move_) return false;
  const Json* state = move_->Get("state");
  return state && state->is_string() && state->as_string() != "prepared";
}
void Hub::SetMove(const Json& move) { move_ = move; move_dirty_ = true; }
void Hub::ClearMove() { move_.reset(); move_dirty_ = true; }
void Hub::AddMove(const Json& record) {
  const int64_t index = record.Get("index")->as_int();
  moves_.erase(std::remove_if(moves_.begin(), moves_.end(), [&](const Json& m) { return m.Get("index")->as_int() >= index; }), moves_.end());
  moves_.push_back(record);
  changes_.push_back({"hub.moves", NumberKey(index), CanonicalJson(record), false});
  while (moves_.size() > kMaxHubMoves) {
    changes_.push_back({"hub.moves", NumberKey(moves_.front().Get("index")->as_int()), std::string(), true});
    moves_.erase(moves_.begin());
  }
}
void Hub::NoteFollows(const std::string& device) { if (follows_.insert(device).second) meta_dirty_ = true; }
Json Hub::Handover(const std::string& device, int64_t now) {
  MemberFor(device, true);
  Touch(device, now);
  Json moves = Json::MakeArray();
  for (const Json& m : moves_) moves.Push(m);
  Json membership = Json::MakeArray();
  for (const Json& r : records_) membership.Push(r);
  Json r = Ok();
  r.Set("v", 2); r.Set("moves", std::move(moves)); r.Set("membership", std::move(membership));
  return r;
}

const Member& Hub::MemberFor(const std::string& device, bool writer) const {
  if (!chain_) throw ProtocolError("NOT_FOUND", "no vault");
  auto it = chain_->members.find(device);
  if (it == chain_->members.end()) throw ProtocolError("UNAUTHORIZED", "unknown device");
  if (!it->second.active) throw ProtocolError("DEVICE_REVOKED", "device revoked");
  if (writer && it->second.role != "member") throw ProtocolError("UNAUTHORIZED", "the recovery key may not write the journal");
  return it->second;
}

// ---- files (SPEC 8.8): sealed bytes by their SHA-256, for active member-role devices only; the same checks in the same order as the reference Hub ----
BlobStore& Hub::FilesFor(const std::string& device, const std::string& hash) const {
  MemberFor(device, true);
  if (!IsBlobHash(hash)) throw ProtocolError("BAD_REQUEST", "hash");
  if (!blobs_) throw ProtocolError("UNAVAILABLE", "this Hub keeps no files");
  return *blobs_;
}

Json Hub::PutBlob(const std::string& device, const std::string& hash, const Bytes& sealed, int64_t now) {
  RefuseWhenHosting();
  RefuseWhenFrozen(device);
  BlobStore& files = FilesFor(device, hash);
  if (sealed.empty()) throw ProtocolError("BAD_REQUEST", "empty");
  if (static_cast<int64_t>(sealed.size()) > kBlobBytes) throw ProtocolError("TOO_LARGE", "file");
  if (Hex(crypto_->Sha256(sealed)) != hash) throw ProtocolError("BLOB_MISMATCH", "the bytes are not that hash");
  Json r = Ok();
  // a file kept under this hash is acknowledged when its bytes are the hash; damaged ones are replaced, so a member can put the file back (8.8)
  const std::optional<Bytes> kept = files.Get(hash);
  if (kept && Hex(crypto_->Sha256(*kept)) == hash) {
    r.Set("stored", false);
  } else {
    if (!files.Put(hash, sealed)) throw ProtocolError("STORAGE_FULL", "the Hub has no room for files");
    r.Set("stored", true);
  }
  // A put, whether or not the file was there, is a device saying it has the file and is about to name it: the sweep (SweepBlobs) starts counting from now, and what it found before is forgotten.
  NotePut(hash, now);
  Touch(device, now);  // only when the call succeeds
  return r;
}

Json Hub::GetBlob(const std::string& device, const std::string& hash, int64_t, Bytes* out) {
  BlobStore& files = FilesFor(device, hash);
  std::optional<Bytes> sealed = files.Get(hash);
  if (!sealed || Hex(crypto_->Sha256(*sealed)) != hash) throw ProtocolError("NOT_FOUND", "no such file");  // damaged is missing: put it back
  if (out) *out = std::move(*sealed);
  return Ok();
}

Json Hub::DeleteBlob(const std::string& device, const std::string& hash, int64_t) {
  RefuseWhenHosting();
  RefuseWhenFrozen(device);
  BlobStore& files = FilesFor(device, hash);
  Json r = Ok();
  const bool deleted = files.Delete(hash);
  if (blob_notes_.erase(hash) > 0) changes_.push_back({"hub.blobs", hash, std::string(), true});
  r.Set("deleted", deleted);
  return r;
}

// ---- the sweep of files nothing names (SPEC 8.8) ----
void Hub::WriteNote(const std::string& hash) {
  const BlobNote& note = blob_notes_[hash];
  Json o = Json::MakeObject();
  o.Set("put", note.put_at);
  o.Set("age", note.age_ms);
  o.Set("unnamed", note.unnamed_ms);
  o.Set("seen", note.unnamed);
  changes_.push_back({"hub.blobs", hash, CanonicalJson(o), false});
}
void Hub::NotePut(const std::string& hash, int64_t now) {
  BlobNote note;
  note.put_at = now;
  blob_notes_[hash] = note;
  WriteNote(hash);
}
BlobNote Hub::BlobNoteOf(const std::string& hash) const {
  const auto found = blob_notes_.find(hash);
  return found == blob_notes_.end() ? BlobNote() : found->second;
}

BlobSweepPlan PlanBlobSweep(const std::map<std::string, BlobNote>& notes, const std::vector<std::string>& stored, const std::set<std::string>& named, int64_t now_ms, int64_t previous_ms,
                            int64_t max_step_ms, int64_t grace_ms) {
  BlobSweepPlan plan;
  // What the Hub saw pass since its last sweep: nothing before the first, nothing for a clock set back, and at most `max_step_ms` for a clock set forward or a Hub that was off.
  const int64_t step = previous_ms <= 0 ? 0 : std::max<int64_t>(0, std::min(now_ms - previous_ms, max_step_ms));
  for (const std::string& hash : stored) {
    BlobNote note;
    const auto found = notes.find(hash);
    if (found != notes.end()) {  // (not on record: it counts as put now, with nothing counted: it is at least that old, and waiting longer loses nothing)
      note = found->second;
      // The file's age grows by what was seen pass since the sweep before, or by the part of it after a put in between (a put from a clock that is ahead of this one counts nothing yet).
      note.age_ms += note.put_at > previous_ms ? std::max<int64_t>(0, std::min(now_ms - note.put_at, step)) : step;
      note.put_at = 0;  // counted: a clock that is set back later must not make this put look like one still to count
    }
    if (named.count(hash) > 0) {
      note.unnamed = false;
      note.unnamed_ms = 0;
    } else if (note.unnamed) {
      note.unnamed_ms += step;
      if (note.unnamed_ms >= grace_ms && note.age_ms >= grace_ms) {
        plan.remove.push_back(hash);
        continue;
      }
    } else {
      note.unnamed = true;  // first found unnamed: the 30 days start now (it was named, or nothing was known, at the sweep before)
      note.unnamed_ms = 0;
    }
    plan.notes[hash] = note;
  }
  return plan;
}

Json Hub::SweepBlobs(const std::set<std::string>& named, int64_t now_ms, int64_t grace_ms, int64_t max_step_ms) {
  RefuseWhenHosting();  // the files of a move are exactly those its records commit to
  if (LiveMove(now_ms)) throw ProtocolError("MOVING", "the Hub is being moved to another computer");
  if (!blobs_) throw ProtocolError("UNAVAILABLE", "this Hub keeps no files");
  if (move_) ClearMove();  // a preparation that expired
  std::vector<std::string> stored;
  for (const auto& f : blobs_->List()) stored.push_back(f.first);
  const BlobSweepPlan plan = PlanBlobSweep(blob_notes_, stored, named, now_ms, last_sweep_ms_, max_step_ms, grace_ms);
  int64_t deleted = 0, stuck = 0, unnamed = 0;
  // Files first, then the notes: a crash (or a store that refuses the notes) after a deleted file leaves a note of a file that is not there, which the next sweep drops, and which a file put
  // again under that hash overwrites; the other way round could lose a file for nothing, or keep a file with no note for another 30 days.
  for (const std::string& hash : plan.remove) {
    bool gone = false;
    try {
      blobs_->Delete(hash);
      gone = !blobs_->Has(hash);
    } catch (const ProtocolError&) {
      gone = false;
    }
    if (gone) {
      ++deleted;
      if (blob_notes_.erase(hash) > 0) changes_.push_back({"hub.blobs", hash, std::string(), true});
    } else {
      ++stuck;  // its notes stay as they were, so the next sweep tries again
    }
  }
  for (const auto& [hash, note] : plan.notes) {
    if (note.unnamed) ++unnamed;
    const auto old = blob_notes_.find(hash);
    if (old != blob_notes_.end() && old->second == note) continue;
    blob_notes_[hash] = note;
    WriteNote(hash);
  }
  std::vector<std::string> dropped;
  for (const auto& kv : blob_notes_) {
    if (plan.notes.count(kv.first) == 0 && std::find(plan.remove.begin(), plan.remove.end(), kv.first) == plan.remove.end()) dropped.push_back(kv.first);  // a note of a file that is not there
  }
  for (const std::string& hash : dropped) {
    blob_notes_.erase(hash);
    changes_.push_back({"hub.blobs", hash, std::string(), true});
  }
  // The time of this sweep is what the next one's step is counted from (kept with the notes: a restart does not make the next step long).
  last_sweep_ms_ = now_ms;
  {
    Json at = Json::MakeObject();
    at.Set("at", now_ms);
    changes_.push_back({"hub.blobs", "_sweep", CanonicalJson(at), false});
  }
  Json r = Ok();
  r.Set("stored", static_cast<int64_t>(stored.size()));
  r.Set("named", static_cast<int64_t>(stored.size()) - unnamed - deleted - stuck);
  r.Set("unnamed", unnamed);
  r.Set("deleted", deleted);
  r.Set("stuck", stuck);
  return r;
}

Json Hub::ListBlobs(const std::string& device, const std::string& after, int64_t limit, int64_t) {
  MemberFor(device, true);
  if ((!after.empty() && !IsBlobHash(after)) || limit < 1 || limit > 1000) throw ProtocolError("BAD_REQUEST", "after or limit");
  if (!blobs_) throw ProtocolError("UNAVAILABLE", "this Hub keeps no files");
  Json list = Json::MakeArray();
  int64_t n = 0;
  bool more = false;
  for (const auto& f : blobs_->List()) {  // sorted by hash
    if (f.first <= after) continue;
    if (n == limit) { more = true; break; }
    Json o = Json::MakeObject();
    o.Set("hash", f.first); o.Set("bytes", f.second);
    list.Push(std::move(o));
    ++n;
  }
  Json r = Ok();
  r.Set("blobs", std::move(list));
  r.Set("more", more);
  return r;
}

void Hub::IndexWraps(const Json& r) {
  const std::string type = r.Get("type")->as_string();
  if (type == "member.add") wraps_.push_back({r.Get("epoch")->as_int(), r.Get("device")->as_string(), r.Get("wrap")->as_string()});
  if (type == "member.revoke") for (const Json& w : r.Get("wraps")->items()) wraps_.push_back({r.Get("epoch")->as_int(), w.Get("device")->as_string(), w.Get("wrap")->as_string()});
}

int64_t Hub::StoreRecord(const Json& r) {
  const int64_t seq = ++head_;
  journal_[seq] = Entry{seq, "member", r};
  records_.push_back(r);
  member_seqs_.push_back(seq);
  { Json e = Json::MakeObject(); e.Set("kind", "member"); e.Set("body", r); changes_.push_back({"hub.journal", NumberKey(seq), CanonicalJson(e), false}); }
  changes_.push_back({"hub.records", NumberKey(static_cast<int64_t>(records_.size())), CanonicalJson(r), false});
  meta_dirty_ = true;
  if (r.Get("type")->as_string() != "member.add") epoch_start_ = seq;  // vault.create and member.revoke begin an epoch
  IndexWraps(r);
  return seq;
}

Json Hub::CreateVault(const Json& record, int64_t now) {
  RefuseWhenHosting();
  if (chain_) throw ProtocolError("BAD_MEMBERSHIP", "vault exists");
  const Json* type = record.is_object() ? record.Get("type") : nullptr;
  if (!type || !type->is_string() || type->as_string() != "vault.create") throw ProtocolError("BAD_MEMBERSHIP", "first record must create the vault");
  chain_ = ApplyRecord(*crypto_, nullptr, record);
  Touch(record.Get("device")->as_string(), now);
  Json r = Ok();
  r.Set("seq", StoreRecord(record));
  r.Set("epoch", chain_->epoch);
  return r;
}

Json Hub::AppendMember(const Json& record, int64_t now) {
  RefuseWhenHosting();
  RefuseWhenFrozen(record.is_object() && record.Get("signer") && record.Get("signer")->is_string() ? record.Get("signer")->as_string() : std::string());
  if (!chain_) throw ProtocolError("NOT_FOUND", "no vault");
  Chain next = ApplyRecord(*crypto_, &*chain_, record);
  if (record.Get("type")->as_string() == "member.add" && next.epoch > 1 && !(snapshot_ && snapshot_->Get("keyEpoch")->as_int() == next.epoch))
    throw ProtocolError("SNAPSHOT_REQUIRED", "store a snapshot of the current epoch first");
  chain_ = next;
  Touch(record.Get("signer")->as_string(), now);
  Json r = Ok();
  r.Set("seq", StoreRecord(record));
  r.Set("epoch", next.epoch);
  return r;
}

Json Hub::Append(const Json& envelope, int64_t now) {
  RefuseWhenHosting();
  RefuseWhenFrozen(envelope.is_object() && envelope.Get("device") && envelope.Get("device")->is_string() ? envelope.Get("device")->as_string() : std::string());
  CheckEnvelope(envelope);
  if (!chain_) throw ProtocolError("NOT_FOUND", "no vault");
  if (envelope.Get("vault")->as_string() != chain_->vault) throw ProtocolError("UNAUTHORIZED", "wrong vault");
  const std::string device = envelope.Get("device")->as_string();
  const Member& member = MemberFor(device, true);
  if (!VerifyEnvelope(*crypto_, envelope, member.public_key)) throw ProtocolError("BAD_SIGNATURE", "envelope signature");
  const std::string digest = Hex(crypto_->Sha256(ToBytes(CanonicalJson(envelope))));
  const int64_t device_seq = envelope.Get("deviceSeq")->as_int();
  const std::string command_id = envelope.Get("commandId")->as_string();
  const int64_t last = last_device_seq_.count(device) ? last_device_seq_[device] : 0;
  const std::string key = device + ":" + std::to_string(device_seq);
  auto receipt = receipts_.find(key);
  if (receipt != receipts_.end()) {
    if (receipt->second.digest != digest) throw ProtocolError("COMMAND_REUSED", "deviceSeq used by different bytes");
    Touch(device, now);
    Json r = Ok(); r.Set("seq", receipt->second.seq); r.Set("duplicate", true);
    return r;
  }
  if (device_seq <= last) { Touch(device, now); Json r = Ok(); r.Set("seq", 0); r.Set("duplicate", true); return r; }  // already inside a snapshot
  if (envelope.Get("keyEpoch")->as_int() != chain_->epoch) return Fail("EPOCH_STALE", {{"epoch", Json(chain_->epoch)}});
  if (device_seq != last + 1) return Fail("DEVICE_SEQ_GAP", {{"expected", Json(last + 1)}});
  if (command_index_.count(device + std::string(1, '\0') + command_id)) throw ProtocolError("COMMAND_REUSED", "commandId used twice");
  const int64_t seq = ++head_;
  journal_[seq] = Entry{seq, "op", envelope};
  { Json e = Json::MakeObject(); e.Set("kind", "op"); e.Set("body", envelope); changes_.push_back({"hub.journal", NumberKey(seq), CanonicalJson(e), false}); }
  meta_dirty_ = true;
  receipts_[key] = Receipt{seq, digest, device, command_id};
  command_index_[device + std::string(1, '\0') + command_id] = device_seq;
  last_device_seq_[device] = device_seq;
  Touch(device, now);
  Json r = Ok(); r.Set("seq", seq); r.Set("duplicate", false);
  return r;
}

Json Hub::Pull(const std::string& device, int64_t after, int64_t limit, int64_t now) {
  MemberFor(device, false);
  if (after < 0 || limit < 1 || limit > 1000) throw ProtocolError("BAD_REQUEST", "cursor or limit");
  if (after < compacted_through_) return Fail("STALE_CURSOR", {{"compactedThrough", Json(compacted_through_)}});
  Touch(device, now);
  Json entries = Json::MakeArray();
  int64_t n = 0;
  size_t bytes = 0;
  for (auto it = journal_.upper_bound(after); it != journal_.end() && n < limit; ++it, ++n) {
    Json e = Json::MakeObject();
    e.Set("seq", it->second.seq); e.Set("kind", it->second.kind);
    e.Set(it->second.kind == "op" ? "envelope" : "record", it->second.body);
    const size_t size = CanonicalJson(e).size() + 1;  // the whole entry as it is sent, and its separator
    if (n > 0 && bytes + size > kMaxPullBytes) break;  // at least one entry, then at most a page of bytes: a short page is not the head
    bytes += size;
    entries.Push(std::move(e));
  }
  Json r = Ok();
  r.Set("head", head_); r.Set("compactedThrough", compacted_through_); r.Set("entries", std::move(entries));
  return r;
}

Json Hub::Ack(const std::string& device, const Json& seq, int64_t now) {
  RefuseWhenHosting();
  MemberFor(device, false);
  if (!IsSafeInt(&seq) || seq.as_int() < 0 || seq.as_int() > head_) throw ProtocolError("BAD_REQUEST", "ack beyond head");
  int64_t& acked = acks_[device];
  acked = std::max(acked, seq.as_int());
  meta_dirty_ = true;
  Touch(device, now);
  Json r = Ok(); r.Set("acked", acked);
  return r;
}

Json Hub::PutSnapshot(const Json& snapshot, int64_t now) {
  RefuseWhenHosting();
  RefuseWhenFrozen(snapshot.is_object() && snapshot.Get("device") && snapshot.Get("device")->is_string() ? snapshot.Get("device")->as_string() : std::string());
  CheckSnapshot(snapshot);
  if (!chain_) throw ProtocolError("NOT_FOUND", "no vault");
  if (snapshot.Get("vault")->as_string() != chain_->vault) throw ProtocolError("UNAUTHORIZED", "wrong vault");
  const std::string device = snapshot.Get("device")->as_string();
  const Member& member = MemberFor(device, true);
  if (!VerifySnapshot(*crypto_, snapshot, member.public_key)) throw ProtocolError("BAD_SIGNATURE", "snapshot signature");
  const int64_t up_to = snapshot.Get("upTo")->as_int();
  if (up_to > head_) throw ProtocolError("BAD_REQUEST", "snapshot beyond the journal");
  if (snapshot.Get("keyEpoch")->as_int() != chain_->epoch) return Fail("EPOCH_STALE", {{"epoch", Json(chain_->epoch)}});
  if (snapshot_ && up_to <= snapshot_->Get("upTo")->as_int()) { Touch(device, now); Json r = Ok(); r.Set("stored", false); return r; }
  if (up_to < epoch_start_) throw ProtocolError("BAD_REQUEST", "snapshot does not cover the start of the key epoch");
  const int64_t at_or_before = std::count_if(member_seqs_.begin(), member_seqs_.end(), [&](int64_t q) { return q <= up_to; });
  if (snapshot.Get("membershipIndex")->as_int() != at_or_before) throw ProtocolError("BAD_REQUEST", "membershipIndex is not the count of records at or before upTo");
  // the author must have been an ordinary member when the snapshot was taken (the backup bundle is cut at that point), as well as now
  const std::vector<Json> prefix(records_.begin(), records_.begin() + snapshot.Get("membershipIndex")->as_int());
  const Chain at_checkpoint = VerifyChain(*crypto_, prefix);
  {
    auto author = at_checkpoint.members.find(device);
    if (author == at_checkpoint.members.end() || !author->second.active || author->second.role != "member") throw ProtocolError("UNAUTHORIZED", "the author was not an ordinary member at the checkpoint");
  }
  // the counters are the last deviceSeq of every device ACTIVE at the checkpoint (a revoked device can no longer write): the stored snapshot's counters
  // plus the journal after it, restricted to those devices
  auto active = [&](const std::string& d) { auto m = at_checkpoint.members.find(d); return m != at_checkpoint.members.end() && m->second.active; };
  for (const auto& m : snapshot.Get("deviceSeqs")->members()) if (!active(m.first)) throw ProtocolError("BAD_SNAPSHOT", "a counter for a device that is not active at the checkpoint");
  std::map<std::string, int64_t> expected;
  int64_t base = 0, floor = 2;
  if (snapshot_) {
    base = snapshot_->Get("upTo")->as_int();
    floor = snapshot_->Get("minReaderVersion")->as_int();
    for (const auto& m : snapshot_->Get("deviceSeqs")->members()) expected[m.first] = m.second.as_int();
  }
  for (const auto& kv : journal_) {
    if (kv.first <= base || kv.first > up_to || kv.second.kind != "op") continue;
    int64_t& n = expected[kv.second.body.Get("device")->as_string()];
    n = std::max(n, kv.second.body.Get("deviceSeq")->as_int());
    floor = std::max(floor, kv.second.body.Get("minReaderVersion")->as_int());
  }
  for (auto it = expected.begin(); it != expected.end();) it = active(it->first) ? std::next(it) : expected.erase(it);
  if (snapshot.Get("minReaderVersion")->as_int() < floor) throw ProtocolError("BAD_SNAPSHOT", "minReaderVersion understates what the covered journal needs");
  const Json& given = *snapshot.Get("deviceSeqs");
  bool same = expected.size() == given.members().size();
  for (const auto& kv : expected) { const Json* g = given.Get(kv.first); if (!g || g->as_int() != kv.second) same = false; }
  if (!same) throw ProtocolError("BAD_SNAPSHOT", "deviceSeqs are not the counters at upTo");
  snapshot_ = snapshot;
  snapshot_dirty_ = true;
  Touch(device, now);  // liveness is recorded for a snapshot that was acknowledged, not for one that was refused
  Json r = Ok(); r.Set("stored", true);
  return r;
}

Json Hub::Compact(int64_t now) {
  RefuseWhenHosting();
  if (!chain_) throw ProtocolError("NOT_FOUND", "no vault");
  std::vector<std::string> stale, fresh;
  for (const auto& kv : chain_->members) {
    if (!kv.second.active || kv.second.role != "member") continue;  // the Recovery Kit holder is not a live device and never holds compaction back
    const auto seen = last_seen_.find(kv.first);
    const int64_t when = seen == last_seen_.end() ? 0 : seen->second;
    (now - when > kStaleDays * kDayMs ? stale : fresh).push_back(kv.first);
  }
  std::sort(stale.begin(), stale.end());
  Json stale_json = Json::MakeArray();
  for (const std::string& d : stale) stale_json.Push(Json(d));
  if (snapshot_) {
    int64_t through = snapshot_->Get("upTo")->as_int();
    for (const std::string& d : fresh) { auto a = acks_.find(d); through = std::min(through, a == acks_.end() ? 0 : a->second); }
    if (through > compacted_through_) {
      for (auto it = journal_.begin(); it != journal_.end() && it->first <= through;) {
        if (it->second.kind == "op") {
          receipts_.erase(it->second.body.Get("device")->as_string() + ":" + std::to_string(it->second.body.Get("deviceSeq")->as_int()));
          command_index_.erase(it->second.body.Get("device")->as_string() + std::string(1, '\0') + it->second.body.Get("commandId")->as_string());
          changes_.push_back({"hub.journal", NumberKey(it->first), std::string(), true});
          it = journal_.erase(it);
        } else {
          ++it;
        }
      }
      compacted_through_ = through;
      meta_dirty_ = true;
    }
  }
  Json r = Ok();
  r.Set("compactedThrough", compacted_through_);
  r.Set("stale", std::move(stale_json));
  return r;
}

Json Hub::Bootstrap(const std::string& device, int64_t now) {
  MemberFor(device, false);
  Touch(device, now);
  std::vector<const WrapRecord*> mine;
  for (const WrapRecord& w : wraps_) if (w.device == device) mine.push_back(&w);
  std::stable_sort(mine.begin(), mine.end(), [](const WrapRecord* a, const WrapRecord* b) { return a->epoch < b->epoch; });
  Json wraps = Json::MakeArray();
  for (const WrapRecord* w : mine) { Json x = Json::MakeObject(); x.Set("epoch", w->epoch); x.Set("wrap", w->wrap); wraps.Push(std::move(x)); }
  Json membership = Json::MakeArray();
  for (const Json& r : records_) membership.Push(r);
  Json r = Ok();
  r.Set("epoch", chain_->epoch); r.Set("head", head_); r.Set("compactedThrough", compacted_through_);
  r.Set("after", snapshot_ ? snapshot_->Get("upTo")->as_int() : compacted_through_);
  r.Set("membership", std::move(membership)); r.Set("wraps", std::move(wraps));
  r.Set("snapshot", snapshot_ ? *snapshot_ : Json());
  return r;
}

Json Hub::Seed(const Json& checkpoint, int64_t now) {
  RefuseWhenHosting();
  return SeedUnchecked(checkpoint, now);
}

Json Hub::SeedUnchecked(const Json& checkpoint, int64_t now) {
  if (chain_) throw ProtocolError("BAD_MEMBERSHIP", "vault exists");
  const Json* snapshot = checkpoint.is_object() ? checkpoint.Get("snapshot") : nullptr;
  const Json* membership = checkpoint.is_object() ? checkpoint.Get("membership") : nullptr;
  if (!snapshot) throw ProtocolError("BAD_SNAPSHOT", "no snapshot");
  CheckSnapshot(*snapshot);
  if (!membership || !membership->is_array()) throw ProtocolError("BAD_MEMBERSHIP", "membership");
  const Chain chain = VerifyChain(*crypto_, membership->items());
  const std::string author_id = snapshot->Get("device")->as_string();
  auto author = chain.members.find(author_id);
  if (author == chain.members.end() || !author->second.active || author->second.role != "member") throw ProtocolError("UNAUTHORIZED", "snapshot author");
  if (snapshot->Get("vault")->as_string() != chain.vault || !VerifySnapshot(*crypto_, *snapshot, author->second.public_key)) throw ProtocolError("BAD_SIGNATURE", "snapshot signature");
  if (snapshot->Get("membershipIndex")->as_int() != chain.index || snapshot->Get("keyEpoch")->as_int() != chain.epoch) throw ProtocolError("BAD_REQUEST", "the chain must end where the snapshot was taken");
  for (const auto& m : snapshot->Get("deviceSeqs")->members()) { auto d = chain.members.find(m.first); if (d == chain.members.end() || !d->second.active) throw ProtocolError("BAD_SNAPSHOT", "a counter for a device that is not active at the checkpoint"); }
  chain_ = chain;
  records_ = membership->items();
  member_seqs_.assign(records_.size(), 0);
  epoch_start_ = 0;
  head_ = snapshot->Get("upTo")->as_int();
  compacted_through_ = head_;
  snapshot_ = *snapshot;
  snapshot_dirty_ = true;
  for (const auto& m : snapshot->Get("deviceSeqs")->members()) last_device_seq_[m.first] = m.second.as_int();
  for (const Json& r : records_) IndexWraps(r);
  for (const auto& kv : chain.members) last_seen_[kv.first] = now;
  for (size_t i = 0; i < records_.size(); ++i) changes_.push_back({"hub.records", NumberKey(static_cast<int64_t>(i + 1)), CanonicalJson(records_[i]), false});
  meta_dirty_ = true;
  Json r = Ok();
  r.Set("head", head_); r.Set("epoch", chain.epoch);
  return r;
}

void Hub::ResetVault() {
  for (size_t i = 0; i < records_.size(); ++i) changes_.push_back({"hub.records", NumberKey(static_cast<int64_t>(i + 1)), std::string(), true});
  for (const auto& entry : journal_) changes_.push_back({"hub.journal", NumberKey(entry.first), std::string(), true});
  for (const auto& note : blob_notes_) changes_.push_back({"hub.blobs", note.first, std::string(), true});
  changes_.push_back({"hub.blobs", "_sweep", std::string(), true});
  changes_.push_back({"hub.snapshot", "current", std::string(), true});
  chain_.reset(); records_.clear(); member_seqs_.clear(); journal_.clear(); receipts_.clear(); command_index_.clear();
  last_device_seq_.clear(); acks_.clear(); last_seen_.clear(); wraps_.clear(); follows_.clear(); blob_notes_.clear(); snapshot_.reset();
  epoch_start_ = head_ = compacted_through_ = last_sweep_ms_ = 0;
  snapshot_dirty_ = false;
  meta_dirty_ = true;
}

}  // namespace crescent::sync

namespace crescent::sync {

Json Hub::MetaJson() const {
  Json m = Json::MakeObject();
  m.Set("v", 1); m.Set("head", head_); m.Set("compactedThrough", compacted_through_); m.Set("epochStart", epoch_start_);
  Json seqs = Json::MakeArray();
  for (int64_t q : member_seqs_) seqs.Push(Json(q));
  m.Set("memberSeqs", std::move(seqs));
  auto map_json = [](const std::map<std::string, int64_t>& in) { Json o = Json::MakeObject(); for (const auto& kv : in) o.Set(kv.first, Json(kv.second)); return o; };
  m.Set("acks", map_json(acks_)); m.Set("lastDeviceSeq", map_json(last_device_seq_)); m.Set("lastSeen", map_json(last_seen_));
  Json follows = Json::MakeArray();
  for (const std::string& d : follows_) follows.Push(d);
  m.Set("follows", std::move(follows));
  return m;
}

std::vector<HubChange> Hub::TakeChanges() {
  std::vector<HubChange> out = std::move(changes_);
  changes_.clear();
  if (snapshot_dirty_ && snapshot_) out.push_back({"hub.snapshot", "current", CanonicalJson(*snapshot_), false});  // its own key: not rewritten on every poll
  snapshot_dirty_ = false;
  if (move_dirty_) {
    if (move_) out.push_back({"hub.move", "state", CanonicalJson(*move_), false});
    else out.push_back({"hub.move", "state", std::string(), true});
    move_dirty_ = false;
  }
  // A Hub without the vault (one that only receives a move, or that dropped what it received) has no "hub.meta": there are no records to rebuild from.
  if (meta_dirty_ || !out.empty()) {
    if (chain_) out.push_back({"hub.meta", "state", CanonicalJson(MetaJson()), false});
    else out.push_back({"hub.meta", "state", std::string(), true});
  }
  meta_dirty_ = false;
  return out;
}

Hub Hub::FromStore(const Crypto* crypto, const Store& store) {
  Hub hub(crypto);
  // What a Hub keeps with or without the vault.
  if (const std::optional<Json> move = store.GetJson("hub.move", "state")) hub.move_ = *move;
  for (const auto& kv : store.Scan("hub.moves")) hub.moves_.push_back(ParseJson(kv.second, ParseOptions{false, 64}));
  for (const auto& kv : store.Scan("hub.blobs")) {
    const Json note = ParseJson(kv.second);
    if (kv.first == "_sweep") {
      const Json* at = note.Get("at");
      if (at && at->is_int()) hub.last_sweep_ms_ = at->as_int();
      continue;
    }
    const Json* put = note.Get("put");
    const Json* age = note.Get("age");
    const Json* unnamed_ms = note.Get("unnamed");
    const Json* seen = note.Get("seen");
    if (put && put->is_int() && age && age->is_int() && unnamed_ms && unnamed_ms->is_int() && seen && seen->is_bool()) {
      hub.blob_notes_[kv.first] = BlobNote{put->as_int(), age->as_int(), unnamed_ms->as_int(), seen->as_bool()};
    }
  }
  for (const auto& kv : store.Scan("hub.hosting")) {
    const Json value = ParseJson(kv.second, ParseOptions{false, 128});
    if (kv.first == "state") hub.hosting_ = value;
    else if (kv.first == "history") hub.hosted_history_ = true;
    else if (kv.first.rfind("end:", 0) == 0) hub.hosting_ends_[kv.first.substr(4)] = value;
    else if (kv.first.rfind("file:", 0) == 0) hub.staged_[kv.first.substr(5)] = value.is_bool() && value.as_bool();
  }
  const std::optional<Json> meta = store.GetJson("hub.meta", "state");
  if (!meta) return hub;
  for (const auto& kv : store.Scan("hub.records")) {
    ParseOptions options;
    options.strict_keys = false;
    hub.records_.push_back(ParseJson(kv.second, options));
  }
  if (hub.records_.empty()) throw ProtocolError("STORAGE", "the Hub store has state but no membership records");
  hub.chain_ = VerifyChain(*crypto, hub.records_);
  for (const Json& r : hub.records_) hub.IndexWraps(r);
  for (const auto& kv : store.Scan("hub.journal")) {
    const Json e = ParseJson(kv.second);
    const int64_t seq = std::stoll(kv.first, nullptr, 16);
    const std::string kind = e.Get("kind")->as_string();
    const Json& body = *e.Get("body");
    hub.journal_[seq] = Entry{seq, kind, body};
    if (kind == "op") {
      const std::string device = body.Get("device")->as_string();
      const int64_t device_seq = body.Get("deviceSeq")->as_int();
      hub.receipts_[device + ":" + std::to_string(device_seq)] =
          Receipt{seq, Hex(crypto->Sha256(ToBytes(CanonicalJson(body)))), device, body.Get("commandId")->as_string()};
      hub.command_index_[device + std::string(1, '\0') + body.Get("commandId")->as_string()] = device_seq;
    }
  }
  hub.head_ = meta->Get("head")->as_int();
  hub.compacted_through_ = meta->Get("compactedThrough")->as_int();
  hub.epoch_start_ = meta->Get("epochStart")->as_int();
  for (const Json& q : meta->Get("memberSeqs")->items()) hub.member_seqs_.push_back(q.as_int());
  auto read_map = [](const Json& o, std::map<std::string, int64_t>* out) { for (const auto& kv : o.members()) (*out)[kv.first] = kv.second.as_int(); };
  read_map(*meta->Get("acks"), &hub.acks_); read_map(*meta->Get("lastDeviceSeq"), &hub.last_device_seq_); read_map(*meta->Get("lastSeen"), &hub.last_seen_);
  if (const std::optional<Json> snap = store.GetJson("hub.snapshot", "current")) hub.snapshot_ = *snap;
  if (const Json* follows = meta->Get("follows")) if (follows->is_array()) for (const Json& d : follows->items()) if (d.is_string()) hub.follows_.insert(d.as_string());
  if (hub.member_seqs_.size() != hub.records_.size()) throw ProtocolError("STORAGE", "the Hub store is inconsistent");
  return hub;
}

}  // namespace crescent::sync

namespace crescent::sync {

PersistentHub::PersistentHub(const Crypto* crypto, const crescent_store* store, BlobStore* blobs)
    : crypto_(crypto), store_(store), blobs_(blobs), hub_(Hub::FromStore(crypto, store_)) {
  hub_.set_blobs(blobs_);
  for (const auto& kv : store_.Scan("hub.nonces")) nonces_[kv.first] = std::strtoll(kv.second.c_str(), nullptr, 10);
}

PersistentHub::Nonce PersistentHub::UseNonce(const std::string& id, int64_t now_ms, int64_t keep_ms) {
  std::vector<std::string> old;
  for (const auto& kv : nonces_) if (kv.second < now_ms - keep_ms) old.push_back(kv.first);
  const auto known = nonces_.find(id);
  if (known != nonces_.end() && known->second >= now_ms - keep_ms) return Nonce::kUsed;
  nonces_[id] = now_ms;
  try {
    store_.Begin();
    try {
      for (const std::string& key : old) if (key != id) store_.Del("hub.nonces", key);
      store_.Put("hub.nonces", id, std::to_string(now_ms));
      store_.Commit();
    } catch (...) { store_.Rollback(); throw; }
  } catch (const ProtocolError&) {
    return Nonce::kUnavailable;
  }
  for (const std::string& key : old) if (key != id) nonces_.erase(key);
  return Nonce::kFresh;
}

Json PersistentHub::Call(const std::string& call, const Json& args, int64_t now_ms) { return Persist(hub_.Call(call, args, now_ms)); }
Json PersistentHub::SetMove(const Json& move) { hub_.SetMove(move); return Persist(Ok()); }
Json PersistentHub::ClearMove() { hub_.ClearMove(); return Persist(Ok()); }
Json PersistentHub::AddMove(const Json& record) { hub_.AddMove(record); return Persist(Ok()); }
Json PersistentHub::NoteFollows(const std::string& device) { hub_.NoteFollows(device); return Persist(Ok()); }

Json PersistentHub::Hosting(const std::function<Json(Hub&)>& call) {
  Json result;
  try {
    result = call(hub_);
  } catch (const ProtocolError& e) {
    result = Fail(e.code());
    result.Set("message", std::string(e.what()));
    if (hub_.dirty()) {  // a refused call changes nothing: what it had begun is forgotten
      hub_ = Hub::FromStore(crypto_, store_);
      hub_.set_blobs(blobs_);
    }
  }
  const std::vector<std::string> doomed = hub_.TakeDoomedFiles();
  const std::vector<std::string> added = hub_.TakeNewFiles();
  const bool changed = hub_.dirty();
  Json persisted = Persist(std::move(result));
  // Files follow the store: those a step drops go only once it is kept, and those it added go when it is not. A stray file is harmless (the sweep finds it).
  const Json* error = persisted.Get("error");
  const bool lost = changed && error && error->is_string() && error->as_string() == "UNAVAILABLE";
  if (blobs_) {
    for (const std::string& hash : lost ? added : doomed) {
      try { blobs_->Delete(hash); } catch (const ProtocolError&) {}
    }
  }
  return persisted;
}

Json PersistentHub::PutBlob(const std::string& device, const std::string& hash, const Bytes& sealed, int64_t now_ms) {
  Json result;
  try { result = hub_.PutBlob(device, hash, sealed, now_ms); }
  catch (const ProtocolError& e) { result = Fail(e.code()); result.Set("message", std::string(e.what())); }
  const Json* stored = result.Get("stored");
  const bool written = IsOk(result) && stored && stored->is_bool() && stored->as_bool();
  Json persisted = Persist(std::move(result));
  // the call is all or nothing: when the store could not commit it, the file it wrote is taken out again
  if (written && !IsOk(persisted) && blobs_) {
    try { blobs_->Delete(hash); } catch (const ProtocolError&) { /* the answer is UNAVAILABLE either way; a stray file is found by listBlobs */ }
  }
  return persisted;
}

Json PersistentHub::GetBlob(const std::string& device, const std::string& hash, int64_t now_ms, Bytes* out) {
  Json result;
  try { result = hub_.GetBlob(device, hash, now_ms, out); }
  catch (const ProtocolError& e) { result = Fail(e.code()); result.Set("message", std::string(e.what())); }
  return Persist(std::move(result));
}

Json PersistentHub::SweepBlobs(const std::set<std::string>& named, int64_t now_ms, int64_t grace_ms, int64_t max_step_ms) {
  Json result;
  try { result = hub_.SweepBlobs(named, now_ms, grace_ms, max_step_ms); }
  catch (const ProtocolError& e) { result = Fail(e.code()); result.Set("message", std::string(e.what())); }
  return Persist(std::move(result));
}

Json PersistentHub::Persist(Json result) {
  if (!hub_.dirty()) return result;
  const std::vector<HubChange> changes = hub_.TakeChanges();
  try {
    store_.Begin();
    try {
      for (const HubChange& c : changes) {
        if (c.del) store_.Del(c.space.c_str(), c.key); else store_.Put(c.space.c_str(), c.key, c.value);
      }
      store_.Commit();
    } catch (...) { store_.Rollback(); throw; }
  } catch (const ProtocolError&) {
    hub_ = Hub::FromStore(crypto_, store_);
    hub_.set_blobs(blobs_);
    Json failure = Json::MakeObject();
    failure.Set("ok", false); failure.Set("error", "UNAVAILABLE"); failure.Set("message", "the Hub could not write its store");
    return failure;
  }
  return result;
}

}  // namespace crescent::sync
