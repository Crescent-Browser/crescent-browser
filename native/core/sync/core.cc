// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/core.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <functional>
#include <iterator>

#include "native/core/sync/envelope.h"
#include "native/core/sync/hosting_transfer.h"
#include "native/core/sync/kit.h"
#include "native/core/sync/model.h"
#include "native/core/sync/pairing.h"
#include "native/core/sync/pos.h"
#include "native/core/sync/removals.h"

namespace crescent::sync {
namespace {

ParseOptions Relaxed() {
  ParseOptions o;
  o.strict_keys = false;
  o.max_depth = 128;
  return o;
}
Json ParseStored(const std::string& text) { return ParseJson(text, Relaxed()); }
Json Ok() { Json r = Json::MakeObject(); r.Set("ok", true); return r; }
std::string StrOf(const Json& o, const char* key) { const Json* v = o.Get(key); return v && v->is_string() ? v->as_string() : std::string(); }
int64_t IntOf(const Json& o, const char* key) { const Json* v = o.Get(key); return v && v->is_int() ? v->as_int() : 0; }
constexpr char kRowsKey[] = "rows";  // in core.state, which a host protects: the hash of a short value gives the value away
Json IdList(const std::vector<std::string>& ids) { Json a = Json::MakeArray(); for (const std::string& i : ids) a.Push(Json(i)); return a; }

}  // namespace

Kit ParseKitText(const Crypto& crypto, const std::string& text) {
  size_t a = 0;
  while (a < text.size() && std::isspace(static_cast<unsigned char>(text[a]))) ++a;
  if (a < text.size() && text[a] == '{') {
    Json file;
    try { file = ParseJson(text); } catch (const ProtocolError&) { throw ProtocolError("BAD_KIT", "the Kit file is not JSON"); }
    if (StrOf(file, "type") != "recovery-kit" || IntOf(file, "v") != 2 || !file.Has("vault") || !file.Has("recoveryKey")) throw ProtocolError("BAD_KIT", "not a Recovery Kit file");
    Kit kit;
    kit.vault_bytes = DecodeBase64Url(StrOf(file, "vault"));
    kit.recovery_private = DecodeBase64(StrOf(file, "recoveryKey"), 32, 32);
    if (kit.vault_bytes.size() != 16) throw ProtocolError("BAD_KIT", "vault id length");
    return kit;
  }
  return ParseKitCode(crypto, text);
}

DeviceCore::DeviceCore(const crescent_crypto* crypto, const crescent_store* store) : crypto_(crypto), store_(store) { Load(); }
DeviceCore::~DeviceCore() {
  if (has_key_ && key_.handle) crypto_.Release(key_.handle);
}

Json DeviceCore::Fail(const std::string& code, const std::string& message) const {
  Json r = Json::MakeObject();
  r.Set("ok", false); r.Set("error", code); r.Set("message", message);
  return r;
}
void DeviceCore::RequireKey() const { if (!has_key_) throw ProtocolError("NOT_READY", "no device key"); }
void DeviceCore::RequireMember() const {
  RequireKey();
  if (vault_.empty()) throw ProtocolError("NOT_READY", "no vault");
  if (role_ == "revoked") throw ProtocolError("DEVICE_REVOKED", "this device was revoked");
  if (role_ != "member") throw ProtocolError("NOT_READY", "this device is not an ordinary member of a vault");
}
std::string DeviceCore::NewId() const {
  Bytes b = crypto_.Random(16);
  b[6] = (b[6] & 0x0f) | 0x40;
  b[8] = (b[8] & 0x3f) | 0x80;
  const std::string h = Hex(b);
  return h.substr(0, 8) + "-" + h.substr(8, 4) + "-" + h.substr(12, 4) + "-" + h.substr(16, 4) + "-" + h.substr(20);
}

Chain DeviceCore::KnownChain() const { return VerifyChain(crypto_, records_); }
int64_t DeviceCore::KnownEpoch() const { return records_.empty() ? 0 : KnownChain().epoch; }
const Bytes& DeviceCore::VaultKey(int64_t epoch) const {
  auto it = keys_.find(epoch);
  if (it == keys_.end()) throw ProtocolError("NOT_READY", "no vault key for epoch " + std::to_string(epoch));
  return it->second;
}
std::map<int64_t, Bytes> DeviceCore::LearnFrom(const std::vector<Json>& records) const {
  std::map<int64_t, Bytes> learned;
  for (const Json& r : records) {
    const std::string type = StrOf(r, "type");
    if (type != "member.add" && type != "member.revoke") continue;
    const int64_t epoch = IntOf(r, "epoch");
    if (keys_.count(epoch) || learned.count(epoch)) continue;
    const std::optional<std::string> wrap = WrapFor(records, device_id_, epoch);
    if (wrap) learned[epoch] = UnwrapVaultKey(crypto_, vault_, epoch, device_id_, key_, *wrap);
  }
  return learned;
}
void DeviceCore::Learn() {
  for (auto& kv : LearnFrom(records_)) { keys_[kv.first] = std::move(kv.second); mutated_ = true; }
}

// ---- persistence ----
void DeviceCore::BuildReplica(const Json& state, int64_t cursor, int64_t floor) {
  std::set<std::string> ids;
  for (const auto& kv : ids_) ids.insert(kv.first);
  replica_ = std::make_unique<Replica>(device_id_, false, ids);
  if (state.is_object()) replica_->LoadSnapshot(state, cursor, floor);
  else replica_->LoadSnapshot(SerializeState(State()), 0, floor);
  for (const auto& kv : pending_) replica_->mutable_pending().push_back({kv.second.command, kv.second.base_seq});
  if (rows_) rows_->Rebuilt(replica_->confirmed(), replica_->cursor());
}

void DeviceCore::set_rows(RowWatch* rows) {
  rows_ = rows;
  LoadRows();
}
void DeviceCore::LoadRows() {
  if (!rows_) return;
  std::optional<std::string> kept;
  // What cannot be read (a sealed value that does not open) is a story that is not known, and nothing else: the state and the queue are read by themselves. The next save writes it anew.
  if (rows_kept_) try { kept = store_.Get("core.state", kRowsKey); } catch (const ProtocolError&) {}
  rows_->Load(replica_->confirmed(), replica_->cursor(), kept);
}

// A pairing is kept in the store once the phone may still need to read its outcome: it is approved, denied or staged for the journal.
bool DeviceCore::StoredJoiner(const std::string& id) const {
  auto it = joiners_.find(id);
  return it != joiners_.end() && (it->second.state != "pending" || !it->second.staged.is_null());
}

void DeviceCore::Load() {
  const std::optional<Json> meta = store_.GetJson("core.meta", "state");
  records_.clear(); keys_.clear(); pending_.clear(); ids_.clear(); counters_.clear(); state_.reset(); replica_.reset();
  saved_records_ = 0; saved_keys_.clear(); saved_pending_.clear(); saved_ids_.clear(); dirty_pending_.clear(); state_dirty_ = true; k_ = 0;
  removed_noted_.clear(); trashed_in_.clear(); removed_dirty_ = false;
  hub_move_index_ = 0; hub_move_hash_ = kZeroHash; rebase_after_move_ = false;
  needs_bootstrap_ = false; last_snapshot_.reset(); blocked_.reset(); member_in_flight_.reset(); pending_kit_.reset(); phone_pairing_.reset(); hub_public_.clear(); hosting_index_ = 0; hosting_hash_.clear();
  hosted_hub_ = false; rows_kept_ = false;
  joiners_.clear(); session_.reset(); snapshot_dirty_ = false; joiners_dirty_ = false; saved_joiners_.clear();
  if (!meta) { role_ = "none"; vault_.clear(); next_device_seq_ = 1; reader_floor_ = 2; mutated_ = false; BuildReplica(Json(), 0, 2); LoadRows(); return; }
  device_id_ = StrOf(*meta, "device");
  stored_public_ = DecodeBase64(StrOf(*meta, "publicKey"), 65, 65);
  vault_ = StrOf(*meta, "vault");
  role_ = StrOf(*meta, "role");
  needs_bootstrap_ = meta->Has("needsBootstrap") && meta->Get("needsBootstrap")->is_bool() && meta->Get("needsBootstrap")->as_bool();
  k_ = static_cast<size_t>(IntOf(*meta, "k"));
  next_device_seq_ = IntOf(*meta, "nextDeviceSeq");
  reader_floor_ = IntOf(*meta, "readerFloor");
  anchor_index_ = IntOf(*meta, "anchorIndex");
  anchor_hash_ = StrOf(*meta, "anchorHash");
  if (const Json* c = meta->Get("counters")) for (const auto& kv : c->members()) counters_[kv.first] = kv.second.as_int();
  if (meta->Has("hubKey") && !StrOf(*meta, "hubKey").empty()) hub_public_ = DecodeBase64(StrOf(*meta, "hubKey"), 65, 65);
  hosting_index_ = IntOf(*meta, "hostingIndex");
  hosting_hash_ = StrOf(*meta, "hostingHash");
  hosted_hub_ = meta->Has("hostedHub") && meta->Get("hostedHub")->is_bool() && meta->Get("hostedHub")->as_bool();
  hub_move_index_ = IntOf(*meta, "hubMoveIndex");
  hub_move_hash_ = StrOf(*meta, "hubMoveHash");
  if (hub_move_hash_.empty()) hub_move_hash_ = kZeroHash;
  rows_kept_ = IntOf(*meta, "rowsKept") == 1;
  rebase_after_move_ = meta->Has("rebaseAfterMove") && meta->Get("rebaseAfterMove")->is_bool() && meta->Get("rebaseAfterMove")->as_bool();
  if (const Json* b = meta->Get("blocked")) if (!b->is_null()) blocked_ = *b;
  if (const Json* m = meta->Get("memberInFlight")) if (!m->is_null()) member_in_flight_ = *m;
  if (const Json* kit = meta->Get("pendingKit")) if (!kit->is_null()) pending_kit_ = *kit;
  if (const Json* p = meta->Get("phonePairing")) if (!p->is_null()) phone_pairing_ = *p;
  if (const std::optional<Json> snap = store_.GetJson("core.snapshot", "last")) last_snapshot_ = *snap;
  for (const auto& kv : store_.Scan("core.pairings")) {  // approvals the phone may still be waiting to read (finished ones, and ones staged for the journal)
    const Json row = ParseStored(kv.second);
    Joiner j;
    j.device = StrOf(row, "device"); j.name = StrOf(row, "name"); j.platform = StrOf(row, "platform"); j.state = StrOf(row, "state");
    j.public_key = DecodeBase64(StrOf(row, "publicKey"), 65, 65); j.response = *row.Get("response"); j.staged = *row.Get("staged"); j.at = IntOf(row, "at");
    joiners_[kv.first] = std::move(j);
    saved_joiners_.insert(kv.first);
  }
  for (const auto& kv : store_.Scan("core.chain")) records_.push_back(ParseStored(kv.second));
  saved_records_ = records_.size();
  for (const auto& kv : store_.Scan("core.keys")) { const int64_t e = std::stoll(kv.first, nullptr, 16); keys_[e] = DecodeBase64(kv.second, 32, 32); saved_keys_.insert(e); }
  for (const auto& kv : store_.Scan("core.ids")) { ids_[kv.first] = std::stoll(kv.second); saved_ids_.insert(kv.first); }
  if (const std::optional<Json> noted = store_.GetJson("core.removed", "list"); noted && noted->is_array()) {
    for (const Json& id : noted->items()) if (id.is_string()) removed_noted_.push_back(id.as_string());
  }
  if (const std::optional<Json> noted = store_.GetJson("core.removed", "in"); noted) trashed_in_ = TrashedInOf(*noted);
  for (const auto& kv : store_.Scan("core.pending")) {
    const Json e = ParseStored(kv.second);
    const int64_t seq = std::stoll(kv.first, nullptr, 16);
    pending_[seq] = PendingEntry{*e.Get("command"), IntOf(e, "baseSeq"), *e.Get("envelope"), e.Get("delivered")->as_bool()};
    saved_pending_.insert(seq);
  }
  if (k_ > 0) state_ = VerifyChain(crypto_, std::vector<Json>(records_.begin(), records_.begin() + std::min(k_, records_.size())));
  const std::optional<Json> confirmed = store_.GetJson("core.state", "confirmed");
  if (confirmed) BuildReplica(*confirmed, IntOf(*meta, "cursor"), reader_floor_);
  else BuildReplica(Json(), 0, reader_floor_);
  LoadRows();
  state_dirty_ = false;
  mutated_ = false;
}

void DeviceCore::Reload() { Load(); if (has_key_) device_id_ = DeviceIdOf(crypto_, key_.public_key); }

void DeviceCore::Save(const CaptureReceipt* receipt, const std::vector<CaptureReceipt>* rows) {
  Json meta = Json::MakeObject();
  meta.Set("v", 1); meta.Set("device", device_id_); meta.Set("publicKey", Base64(has_key_ ? key_.public_key : stored_public_)); meta.Set("vault", vault_); meta.Set("role", role_);
  meta.Set("k", static_cast<int64_t>(k_)); meta.Set("nextDeviceSeq", next_device_seq_); meta.Set("readerFloor", replica_ ? replica_->reader_floor() : reader_floor_);
  meta.Set("anchorIndex", anchor_index_); meta.Set("anchorHash", anchor_hash_); meta.Set("needsBootstrap", needs_bootstrap_);
  meta.Set("hubKey", hub_public_.empty() ? std::string() : Base64(hub_public_));
  if (hosted_hub_) meta.Set("hostedHub", true);
  if (hosting_index_) { meta.Set("hostingIndex", hosting_index_); meta.Set("hostingHash", hosting_hash_); }
  meta.Set("hubMoveIndex", hub_move_index_); meta.Set("hubMoveHash", hub_move_hash_.empty() ? std::string(kZeroHash) : hub_move_hash_); meta.Set("rebaseAfterMove", rebase_after_move_);
  Json counters = Json::MakeObject();
  for (const auto& kv : counters_) counters.Set(kv.first, Json(kv.second));
  meta.Set("counters", std::move(counters));
  meta.Set("blocked", blocked_ ? *blocked_ : Json());
  meta.Set("memberInFlight", member_in_flight_ ? *member_in_flight_ : Json());
  meta.Set("pendingKit", pending_kit_ ? *pending_kit_ : Json());
  meta.Set("phonePairing", phone_pairing_ ? *phone_pairing_ : Json());
  meta.Set("cursor", replica_->cursor());
  const bool with_rows = rows_ && !vault_.empty();
  if (with_rows) meta.Set("rowsKept", 1);
  store_.Begin();
  try {
    store_.PutJson("core.meta", "state", meta);
    if (state_dirty_) store_.PutJson("core.state", "confirmed", SerializeState(replica_->confirmed()));  // the state alone: a wrapper would cost a level of depth
    if (with_rows) if (const std::optional<std::string> kept = rows_->ToSave(*replica_)) store_.Put("core.state", kRowsKey, *kept);
    if (snapshot_dirty_ && last_snapshot_) store_.PutJson("core.snapshot", "last", *last_snapshot_);
    if (removed_dirty_) {
      Json list = Json::MakeArray();
      for (const std::string& id : removed_noted_) list.Push(Json(id));
      store_.PutJson("core.removed", "list", list);
      store_.PutJson("core.removed", "in", TrashedInToJson(trashed_in_));
    }
    if (joiners_dirty_) {
      for (const std::string& id : saved_joiners_) if (!StoredJoiner(id)) store_.Del("core.pairings", id);
      for (const auto& kv : joiners_) {
        if (!StoredJoiner(kv.first)) continue;
        Json row = Json::MakeObject();
        row.Set("device", kv.second.device); row.Set("name", kv.second.name); row.Set("platform", kv.second.platform); row.Set("state", kv.second.state);
        row.Set("publicKey", Base64(kv.second.public_key)); row.Set("response", kv.second.response); row.Set("staged", kv.second.staged); row.Set("at", kv.second.at);
        store_.PutJson("core.pairings", kv.first, row);
      }
    }
    for (size_t i = saved_records_; i < records_.size(); ++i) store_.PutJson("core.chain", NumberKey(static_cast<int64_t>(i + 1)), records_[i]);
    for (const auto& kv : keys_) if (!saved_keys_.count(kv.first)) store_.Put("core.keys", NumberKey(kv.first), Base64(kv.second));
    for (const auto& kv : ids_) if (!saved_ids_.count(kv.first)) store_.Put("core.ids", kv.first, std::to_string(kv.second));
    for (int64_t seq : saved_pending_) if (!pending_.count(seq)) store_.Del("core.pending", NumberKey(seq));
    for (const auto& kv : pending_) {
      if (saved_pending_.count(kv.first) && !dirty_pending_.count(kv.first)) continue;  // unchanged rows are not rewritten
      Json e = Json::MakeObject();
      e.Set("command", kv.second.command); e.Set("baseSeq", kv.second.base_seq); e.Set("envelope", kv.second.envelope); e.Set("delivered", kv.second.delivered);
      store_.PutJson("core.pending", NumberKey(kv.first), e);
    }
    if (receipt) store_.PutJson(receipt->space, receipt->key, receipt->value);
    if (rows) for (const CaptureReceipt& row : *rows) store_.PutJson(row.space, row.key, row.value);
    if (record_) record_->Save(store_, JournalName(), replica_->cursor());
    store_.Commit();
  } catch (...) {
    store_.Rollback();
    throw;
  }
  saved_records_ = records_.size();
  for (const auto& kv : keys_) saved_keys_.insert(kv.first);
  for (const auto& kv : ids_) saved_ids_.insert(kv.first);
  saved_pending_.clear();
  for (const auto& kv : pending_) saved_pending_.insert(kv.first);
  dirty_pending_.clear();
  if (with_rows) { rows_->Saved(); rows_kept_ = true; }
  state_dirty_ = false;
  removed_dirty_ = false;
  snapshot_dirty_ = false;
  if (joiners_dirty_) {
    saved_joiners_.clear();
    for (const auto& kv : joiners_) if (StoredJoiner(kv.first)) saved_joiners_.insert(kv.first);
    joiners_dirty_ = false;
  }
  mutated_ = false;
}

std::string DeviceCore::JournalName() const {
  return vault_ + " " + Base64(hub_public_) + " " + std::to_string(hosting_index_) + " " + std::to_string(hub_move_index_);
}

// ---- key, status ----
Json DeviceCore::SetDeviceKey(uint64_t handle, const Bytes& public_key) {
  if (public_key.size() != 65) return Fail("BAD_REQUEST", "public key length");
  if (!stored_public_.empty() && stored_public_ != public_key) return Fail("KEY_MISMATCH", "the key is not the one this device was set up with");
  // a point on the curve, and a handle that signs for it: a setup that cannot sign what it publishes must fail now, before anything is stored
  if (!crypto_.ValidPublicKey(public_key)) return Fail("BAD_REQUEST", "the public key is not a P-256 point");
  try {
    const Bytes probe = ToBytes("crescent/v2/key-check");
    if (!crypto_.Verify(public_key, probe, crypto_.Sign(handle, probe))) return Fail("KEY_MISMATCH", "the key handle does not sign for this public key");
  } catch (const ProtocolError& e) {
    if (e.code() == "STORAGE") throw;
    return Fail("KEY_MISMATCH", "the key handle cannot sign");
  }
  const std::string device = DeviceIdOf(crypto_, public_key);
  if (stored_public_.empty()) {
    // the first identity is written before it is believed: a failed write leaves this object as it was
    store_.Begin();
    try {
      Json meta = Json::MakeObject(); meta.Set("v", 1); meta.Set("device", device); meta.Set("publicKey", Base64(public_key)); meta.Set("vault", ""); meta.Set("role", "none");
      meta.Set("k", 0); meta.Set("nextDeviceSeq", 1); meta.Set("readerFloor", 2); meta.Set("anchorIndex", 0); meta.Set("anchorHash", ""); meta.Set("counters", Json::MakeObject()); meta.Set("cursor", 0);
      store_.PutJson("core.meta", "state", meta);
      store_.Commit();
    } catch (...) { store_.Rollback(); throw; }
    stored_public_ = public_key;
  }
  if (has_key_ && key_.handle && key_.handle != handle) crypto_.Release(key_.handle);
  key_.handle = handle;
  key_.public_key = public_key;
  has_key_ = true;
  device_id_ = device;
  if (replica_) replica_->set_device(device_id_);  // a fresh device builds its replica before it has an id
  Json r = Ok();
  r.Set("device", device_id_); r.Set("publicKey", Base64(public_key));
  return r;
}

Json DeviceCore::Status() const {
  Json r = Ok();
  r.Set("vault", vault_.empty() ? Json() : Json(vault_)); r.Set("device", device_id_); r.Set("role", role_);
  r.Set("epoch", records_.empty() ? Json(0) : Json(KnownEpoch()));
  r.Set("cursor", replica_ ? replica_->cursor() : 0);
  r.Set("pending", static_cast<int64_t>(replica_ ? replica_->pending().size() : 0));
  int64_t outbox = 0;
  for (const auto& kv : pending_) if (!kv.second.delivered) ++outbox;
  r.Set("outbox", outbox);
  r.Set("membershipIndex", static_cast<int64_t>(k_)); r.Set("known", static_cast<int64_t>(records_.size()));
  r.Set("readerFloor", replica_ ? replica_->reader_floor() : reader_floor_);
  r.Set("blocked", blocked_ ? *blocked_ : Json());
  r.Set("memberInFlight", member_in_flight_ ? Json(true) : Json(false));
  r.Set("kitUnconfirmed", pending_kit_ ? Json(true) : Json(false));
  r.Set("needsBootstrap", needs_bootstrap_);
  r.Set("hubPublicKey", hub_public_.empty() ? Json() : Json(Base64(hub_public_)));
  r.Set("hostedHub", hosted_hub_);
  return r;
}

// ---- vault, kit, revoke ----
Json DeviceCore::CreateVault() {
  RequireKey();
  if (!vault_.empty()) {
    // a founder that never saw its record come back from the journal gets it again: the Hub may not have it
    if (const std::optional<Json> founding = FoundingRecord()) {
      Json r = Ok();
      r.Set("vault", vault_); r.Set("record", *founding); r.Set("existing", true);
      return r;
    }
    return Fail("BAD_REQUEST", "this device already has a vault");
  }
  try {
    const Json record = CreateRecord(crypto_, key_);
    vault_ = StrOf(record, "vault");
    records_ = {record};
    keys_[1] = crypto_.Random(32);
    role_ = "member";
    anchor_index_ = 1; anchor_hash_ = RecordHash(crypto_, record);
    mutated_ = true; state_dirty_ = true;
    Save();
    Json r = Ok();
    r.Set("vault", vault_); r.Set("record", record);
    return r;
  } catch (...) { Reload(); throw; }
}

std::optional<Json> DeviceCore::FoundingRecord() const {
  if (vault_.empty() || records_.size() != 1 || k_ != 0 || role_ != "member") return std::nullopt;
  if (StrOf(records_[0], "type") != "vault.create" || StrOf(records_[0], "device") != device_id_) return std::nullopt;
  return records_[0];
}

Json DeviceCore::CreateRecoveryKit() {
  RequireMember();
  if (member_in_flight_) return Fail("BUSY", "a membership change is waiting for the journal: apply it first");
  const Chain chain = KnownChain();
  for (const auto& kv : chain.members) if (kv.second.active && kv.second.role == "recovery") return Fail("BAD_REQUEST", "a Recovery Kit already exists");
  // the temporary key is released exactly once, whatever happens below
  struct Temporary {
    const Crypto& c; KeyPair key;
    ~Temporary() { if (key.handle) c.Release(key.handle); }
  } temp{crypto_, KeyPair()};
  KeyPair& recovery = temp.key;
  Bytes scalar;
  for (int attempt = 0; attempt < 8 && !recovery.handle; ++attempt) {
    scalar = crypto_.Random(32);
    try { recovery = crypto_.ImportScalar(scalar); } catch (const ProtocolError&) { recovery = KeyPair(); }
  }
  if (!recovery.handle) throw ProtocolError("CRYPTO", "could not make a recovery key");
  try {
    AddParams p;
    p.vault = vault_; p.prev = records_.back(); p.index = static_cast<int64_t>(records_.size()) + 1; p.epoch = chain.epoch;
    p.signer = key_; p.public_key = recovery.public_key; p.role = "recovery"; p.vault_key = VaultKey(chain.epoch);
    const Json record = AddRecord(crypto_, p);
    ApplyRecord(crypto_, &chain, record);  // the same rules the Hub applies
    Kit kit{DecodeBase64Url(vault_), scalar};
    const std::string device = DeviceIdOf(crypto_, recovery.public_key);
    Json kit_info = Json::MakeObject();
    kit_info.Set("code", KitCode(crypto_, kit)); kit_info.Set("file", KitFile(vault_, scalar));
    member_in_flight_ = record;
    pending_kit_ = kit_info;  // kept until the person confirms they saved it: a crash before it was shown does not lose the only recovery route
    mutated_ = true;
    Save();
    Json r = Ok();
    r.Set("code", *kit_info.Get("code")); r.Set("file", *kit_info.Get("file")); r.Set("record", record); r.Set("recoveryDevice", device);
    return r;
  } catch (const ProtocolError& e) {
    if (mutated_) Reload();
    if (e.code() == "CRYPTO" || e.code() == "STORAGE" || e.code() == "NOT_READY") throw;
    return Fail(e.code(), e.what());
  }
}

Json DeviceCore::RevokeDevice(const std::string& device) {
  RequireMember();
  if (member_in_flight_) return Fail("BUSY", "a membership change is waiting for the journal: apply it first");
  try {
    const Chain chain = KnownChain();
    auto target = chain.members.find(device);
    if (target == chain.members.end() || !target->second.active) return Fail("BAD_MEMBERSHIP", "not an active device");
    // A new Kit is signed on top of the whole journal: while the replica is stopped, the old Kit's key stays.
    if (blocked_ && target->second.role == "recovery") return Fail("NOT_READY", "the Recovery Kit can be replaced once this device has applied the whole journal");
    std::vector<RevokeTarget> remaining;
    for (const auto& kv : chain.members) if (kv.second.active && kv.first != device) remaining.push_back({kv.first, kv.second.public_key});
    const Bytes new_key = crypto_.Random(32);
    const Json record = RevokeRecord(crypto_, vault_, records_.back(), static_cast<int64_t>(records_.size()) + 1, chain.epoch + 1, key_, device, remaining, new_key);
    ApplyRecord(crypto_, &chain, record);
    // the new key is NOT installed here: it is learned from the wrap in the record the journal accepts, so a rotation that lost the race to another
    // member's never shadows the winner's key
    member_in_flight_ = record;
    mutated_ = true;
    Save();
    Json r = Ok();
    r.Set("record", record);
    return r;
  } catch (const ProtocolError& e) {
    if (mutated_) Reload();
    if (e.code() == "CRYPTO" || e.code() == "STORAGE" || e.code() == "NOT_READY") throw;
    return Fail(e.code(), e.what());
  }
}

// ---- commands and delivery ----
Json DeviceCore::SealEntry(const PendingEntry& e, int64_t device_seq, int64_t epoch) const {
  SealParams p;
  p.vault_key = VaultKey(epoch); p.vault = vault_; p.device = device_id_; p.key = key_;
  p.device_seq = device_seq; p.key_epoch = epoch; p.base_seq = e.base_seq; p.command = e.command;
  return SealCommand(crypto_, p);
}

Json DeviceCore::Command(const Json& input) { return CommandWithReceipt(input, nullptr); }

Json DeviceCore::CommandWithReceipt(const Json& input, const CaptureReceipt* receipt) {
  try { RequireMember(); } catch (const ProtocolError& e) { return Fail(e.code(), e.what()); }
  if (!input.is_object()) return Fail("BAD_COMMAND", "not an object");
  Json full = Json::MakeObject();
  const std::string id = input.Has("id") ? StrOf(input, "id") : NewId();
  if (id.empty() || !CommandIdOk(id)) return Fail("BAD_COMMAND", "command id");
  auto known = ids_.find(id);
  if (known != ids_.end()) {  // a retry of a command already made here: not made twice (SPEC 6.6a)
    Json r = Ok();
    r.Set("commandId", id); r.Set("deviceSeq", known->second); r.Set("existing", true);
    return r;
  }
  full.Set("v", 2); full.Set("id", id);
  if (const Json* a = input.Get("actor")) full.Set("actor", *a);
  full.Set("cause", input.Has("cause") ? *input.Get("cause") : Json(id));
  if (const Json* at = input.Get("at")) full.Set("at", *at);
  if (const Json* ops = input.Get("ops")) full.Set("ops", *ops);
  if (!ValidateCommand(full) || !ValidateAuthoredOps(full)) return Fail("BAD_COMMAND", "the command is not valid");
  try {
    const int64_t epoch = KnownEpoch();
    PendingEntry entry;
    entry.command = full; entry.base_seq = replica_->cursor();
    entry.envelope = SealEntry(entry, next_device_seq_, epoch);  // may throw TOO_LARGE before anything changes
    mutated_ = true;
    replica_->Local(full);
    const int64_t seq = next_device_seq_++;
    pending_[seq] = entry;
    dirty_pending_.insert(seq);
    ids_[id] = seq;
    Save(receipt);
    Json r = Ok();
    r.Set("commandId", id); r.Set("deviceSeq", seq);
    return r;
  } catch (const ProtocolError& e) {
    if (mutated_) Reload();
    if (e.code() == "CRYPTO" || e.code() == "STORAGE") throw;
    return Fail(e.code(), e.what());
  }
}

void DeviceCore::SettleOutbox() {
  if (!rows_ || !replica_) return;
  try {
    for (auto& [seq, entry] : pending_) {
      if (entry.delivered) continue;
      std::optional<Json> instead = rows_->Instead(crypto_, *replica_, {entry.command, entry.base_seq});
      if (!instead) continue;
      mutated_ = true;
      const std::string id = StrOf(entry.command, "id");
      for (Replica::Pending& waits : replica_->mutable_pending()) if (StrOf(waits.command, "id") == id) waits.command = *instead;
      entry.command = std::move(*instead);
      entry.envelope = SealEntry(entry, seq, KnownEpoch());
      dirty_pending_.insert(seq);
    }
    if (mutated_) Save();
  } catch (...) { Reload(); throw; }
}

Json DeviceCore::OutboxNext(int max, bool level) const {
  Json envelopes = Json::MakeArray();
  int n = 0;
  for (const auto& kv : pending_) {
    if (kv.second.delivered) continue;
    if (!level && rows_ && rows_->Asks(kv.second.command)) break;
    if (n++ >= max) break;
    envelopes.Push(kv.second.envelope);
  }
  Json r = Ok();
  r.Set("envelopes", std::move(envelopes));
  return r;
}

Json DeviceCore::OutboxResult(const std::string& command_id, const Json& receipt) {
  PendingEntry* entry = nullptr;
  int64_t seq = 0;
  for (auto& kv : pending_) if (StrOf(kv.second.command, "id") == command_id) { entry = &kv.second; seq = kv.first; }
  Json r = Ok();
  const Json* ok = receipt.Get("ok");
  const std::string error = StrOf(receipt, "error");
  if (error == "DEVICE_REVOKED") {  // the Hub's answer about this device, whichever call it came on (an empty command id is a refused pull)
    if (role_ != "revoked") {
      role_ = "revoked";
      try { mutated_ = true; Save(); } catch (...) { Reload(); throw; }
    }
    r.Set("action", "stop");
    return r;
  }
  if (!entry) { r.Set("action", "done"); return r; }  // already confirmed or unknown: nothing to deliver
  std::string action = "stop";
  if ((ok && ok->is_bool() && ok->as_bool()) || (!receipt.Has("error") && receipt.Has("seq"))) {
    entry->delivered = true;
    dirty_pending_.insert(seq);
    action = "done";
  } else if (error == "EPOCH_STALE") {
    if (IntOf(receipt, "epoch") > KnownEpoch()) action = "pull";
    else { try { Reseal(); action = "reseal"; } catch (const ProtocolError&) { action = "pull"; } }
  } else if (error == "RATE_LIMITED" || error == "UNAVAILABLE" || error == "MOVE_IN_PROGRESS") {
    // (MOVE_IN_PROGRESS: the Hub takes no write while the vault is moved. The command waits, and goes to whichever place serves after the move.)
    action = "retry";
  }
  try { mutated_ = true; Save(); } catch (...) { Reload(); throw; }
  r.Set("action", action);
  return r;
}

void DeviceCore::Reseal() {
  const int64_t epoch = KnownEpoch();
  for (auto& kv : pending_) {
    if (kv.second.delivered || IntOf(kv.second.envelope, "keyEpoch") == epoch) continue;
    kv.second.envelope = SealEntry(kv.second, kv.first, epoch);
    dirty_pending_.insert(kv.first);
    mutated_ = true;
  }
}

// The conflicts the entries applied in this call produced: chosen by journal sequence number, because the bounded log drops its oldest items.
Json DeviceCore::BoundedConflicts(size_t after_seq) const {
  Json codes = Json::MakeArray();
  const auto& all = replica_->confirmed().conflicts;
  for (size_t i = 0; i < all.size(); ++i) {
    if (static_cast<size_t>(all[i].seq) <= after_seq) continue;
    Json c = Json::MakeObject();
    c.Set("seq", all[i].seq); c.Set("command", all[i].command); c.Set("op", all[i].op); c.Set("code", all[i].code);
    codes.Push(std::move(c));
  }
  return codes;
}

Json DeviceCore::ApplyJournal(const Json& input) {
  try { RequireKey(); } catch (const ProtocolError& e) { return Fail(e.code(), e.what()); }
  if (vault_.empty()) return Fail("NOT_READY", "no vault");
  const Json* entries = input.is_object() ? input.Get("entries") : nullptr;
  if (!entries || !entries->is_array()) return Fail("BAD_REQUEST", "entries");
  for (const Json& e : entries->items()) if (!e.is_object()) return Fail("BAD_REQUEST", "an entry is not an object");
  try {
    const State before_view = replica_->View();
    const int64_t cursor_before = replica_->cursor();
    mutated_ = true;
    const Replica::MemberFn on_member = [&](const Json& record, int64_t) {
      // the record, the chain state and the key it carries are installed together or not at all
      const bool append = k_ >= records_.size();
      if (!append && RecordHash(crypto_, record) != RecordHash(crypto_, records_[k_])) throw ProtocolError("BAD_MEMBERSHIP", "a membership entry that is not the next record of the verified chain");
      const Chain next_state = ApplyRecord(crypto_, state_ ? &*state_ : nullptr, record);
      std::vector<Json> next_records;
      if (append) { next_records = records_; next_records.push_back(record); }
      const std::map<int64_t, Bytes> learned = LearnFrom(append ? next_records : records_);
      state_ = next_state;
      if (append) records_ = std::move(next_records);
      for (const auto& kv : learned) keys_[kv.first] = kv.second;
      ++k_;
      if (member_in_flight_ && RecordHash(crypto_, record) == RecordHash(crypto_, *member_in_flight_)) member_in_flight_.reset();
      const auto me = state_->members.find(device_id_);
      if (me != state_->members.end() && !me->second.active) role_ = "revoked";
    };
    const Replica::Opener open = [&](const Json& envelope) -> Json {
      CheckEnvelope(envelope);  // the shape first: nothing below reads a field that is not there
      const std::string author = envelope.Get("device")->as_string();
      auto m = state_ ? state_->members.find(author) : std::map<std::string, Member>::iterator();
      const int64_t seq = envelope.Get("deviceSeq")->as_int();
      auto counter = counters_.find(author);
      if (!state_ || m == state_->members.end() || !m->second.active || m->second.role != "member" || envelope.Get("vault")->as_string() != vault_ ||
          envelope.Get("keyEpoch")->as_int() != state_->epoch || seq != (counter == counters_.end() ? 0 : counter->second) + 1 || !VerifyEnvelope(crypto_, envelope, m->second.public_key))
        throw ProtocolError("BAD_SIGNATURE", "an entry that is not the next command of an ordinary member of this vault in the current epoch");
      try {
        Json command = OpenCommand(crypto_, VaultKey(envelope.Get("keyEpoch")->as_int()), envelope, kReaderVersion);
        counters_[author] = seq;  // advanced only when the entry is consumed
        return command;
      } catch (const ProtocolError& e) {
        if (e.code() == "INVALID_COMMAND") counters_[author] = seq;  // consumed too: it uses its seq and its counter
        throw;
      }
    };
    // A node that left the tree with no tombstone was removed by tab.close or tab.forget of another device (SPEC 6.10): nothing in the tree shows it afterwards, so the id is noted here, as
    // evidence that its absence is a removal and not a loss (removals.h: RemovalEvidence). A purge leaves a tombstone, which is that evidence itself.
    const auto note_removed = [&](const State& state, const std::string& id) {
      if (state.tombstones.count(id)) return;
      removed_noted_.erase(std::remove(removed_noted_.begin(), removed_noted_.end(), id), removed_noted_.end());
      removed_noted_.push_back(id);
      if (removed_noted_.size() > kRemovedNoted) removed_noted_.erase(removed_noted_.begin(), removed_noted_.begin() + static_cast<std::ptrdiff_t>(removed_noted_.size() - kRemovedNoted));
      removed_dirty_ = true;
    };
    // What went into the Trash: the Profile it was live in at that moment, for a container whose mark does not say it. A mark names the Profile the person saw it in, and somebody may have moved it to another
    // meanwhile; a split that the reducer dissolved has no mark. What is found under it later (publisher.h: RescueOrphans) belongs where the container was, not where the mark says.
    const auto note_trashed = [&](const State& state, const ApplyObserver::Change& change) {
      const auto node = state.nodes.find(change.id);
      if (node == state.nodes.end() || node->second.parent != "trash") {
        if (trashed_in_.erase(change.id)) removed_dirty_ = true;
        return;
      }
      if (change.was_parent.empty() || change.was_parent == "trash" || (node->second.type != "space" && node->second.type != "folder" && node->second.type != "split")) return;  // (marked again: it was live where it was)
      std::string at = change.was_parent;
      for (size_t step = 0; step <= state.nodes.size(); ++step) {
        const size_t colon = at.find(':');
        if (colon != std::string::npos) at = at.substr(colon + 1);
        const auto up = state.nodes.find(at);
        if (up == state.nodes.end() || up->second.parent == "trash") return;  // (it was hidden already: nothing to say)
        if (up->second.parent == "root") break;
        at = up->second.parent;
      }
      const std::optional<std::string> tag = RemovalPosProfileTag(node->second.pos);
      if (tag && *tag == ProfileTag(at)) return;
      trashed_in_[change.id] = at;
      removed_dirty_ = true;
    };
    const Replica::ChangeFn on_change = [&](int64_t seq, const State& state, const ApplyObserver::Change& change) {
      if (change.removed) {
        if (trashed_in_.erase(change.id)) removed_dirty_ = true;
        note_removed(state, change.id);
        return;
      }
      if (change.created) {  // an id made again is no longer one that was closed
        const auto at = std::find(removed_noted_.begin(), removed_noted_.end(), change.id);
        if (at != removed_noted_.end()) { removed_noted_.erase(at); removed_dirty_ = true; }
      }
      if (change.placement) note_trashed(state, change);
      if (!record_) return;
      const auto node = state.nodes.find(change.id);
      if (node != state.nodes.end()) record_->Changed(node->second, seq);
    };
    Replica::CommandFn on_command;
    if (rows_) on_command = [&](const State& state, const Json& command, const ApplyContext& context, bool applied) {
      if (applied) rows_->Applied(crypto_, state, context);
      else rows_->Applying(crypto_, state, command);
    };
    replica_->Remote(*entries, open, on_member, on_change, on_command);
    if (record_) record_->Applied(cursor_before, replica_->cursor());
    // pending entries the journal has confirmed are gone from the replica: drop ours too
    std::set<std::string> still;
    for (const auto& p : replica_->pending()) still.insert(StrOf(p.command, "id"));
    for (auto it = pending_.begin(); it != pending_.end();) it = still.count(StrOf(it->second.command, "id")) ? std::next(it) : pending_.erase(it);
    state_dirty_ = true;
    blocked_.reset();
    if (replica_->blocked()) { Json b = Json::MakeObject(); b.Set("seq", replica_->blocked()->seq); b.Set("code", replica_->blocked()->code); blocked_ = b; }
    if (role_ == "member" && KnownEpoch() > 0) Reseal();
    Save();
    // what changed in the view
    const State after_view = replica_->View();
    std::vector<std::string> changed;
    for (const auto& kv : after_view.nodes) {
      auto old = before_view.nodes.find(kv.first);
      if (old == before_view.nodes.end() ||
          old->second.parent != kv.second.parent || old->second.pos != kv.second.pos || old->second.type != kv.second.type ||
          (old->second.meta ? CanonicalJson(*old->second.meta) : "") != (kv.second.meta ? CanonicalJson(*kv.second.meta) : "") ||
          (old->second.content ? CanonicalJson(*old->second.content) : "") != (kv.second.content ? CanonicalJson(*kv.second.content) : "") ||
          (old->second.layout ? CanonicalJson(*old->second.layout) : "") != (kv.second.layout ? CanonicalJson(*kv.second.layout) : "") ||
          // who holds a Today tab open, and when (SPEC 6.10): a device claiming a shared tab where it already is changes nothing else
          (old->second.held ? CanonicalJson(*old->second.held) : "") != (kv.second.held ? CanonicalJson(*kv.second.held) : ""))
        changed.push_back(kv.first);
    }
    for (const auto& kv : before_view.nodes) if (!after_view.nodes.count(kv.first)) changed.push_back(kv.first);
    // The devices' own labels (SPEC 6.10) are a collection, not a node: a rename of a computer changes no node, and the sidebar's "On your other computers" shows the label.
    bool devices_changed = false;
    {
      static const std::map<std::string, CollectionRecord> kNone;
      const auto of = [](const State& state) -> const std::map<std::string, CollectionRecord>& {
        const auto found = state.collections.find("devices");
        return found == state.collections.end() ? kNone : found->second;
      };
      const auto& before = of(before_view);
      const auto& after = of(after_view);
      devices_changed = before.size() != after.size();
      for (auto it = after.begin(); !devices_changed && it != after.end(); ++it) {
        const auto old = before.find(it->first);
        devices_changed = old == before.end() || CanonicalJson(old->second.value) != CanonicalJson(it->second.value);
      }
    }
    Json r = Ok();
    r.Set("cursor", replica_->cursor()); r.Set("applied", replica_->cursor() - cursor_before); r.Set("changed", IdList(changed)); r.Set("devices", devices_changed);
    r.Set("conflicts", BoundedConflicts(static_cast<size_t>(cursor_before))); r.Set("blocked", blocked_ ? *blocked_ : Json());
    r.Set("role", role_);
    return r;
  } catch (const ProtocolError& e) {
    if (mutated_) Reload();
    if (e.code() == "CRYPTO" || e.code() == "STORAGE") throw;
    return Fail(e.code(), e.what());
  }
}

Json DeviceCore::LearnMembership(const std::vector<Json>& membership) {
  try { RequireKey(); } catch (const ProtocolError& e) { return Fail(e.code(), e.what()); }
  if (vault_.empty()) return Fail("NOT_READY", "no vault");
  try {
    if (membership.size() < records_.size()) return Fail("BAD_MEMBERSHIP", "the chain is shorter than the one this device knows");
    for (size_t i = 0; i < records_.size(); ++i)
      if (RecordHash(crypto_, records_[i]) != RecordHash(crypto_, membership[i])) return Fail("BAD_MEMBERSHIP", "the chain does not extend the one this device knows");
    const size_t added = membership.size() - records_.size();
    if (added) {
      Adopt(membership);
      Save();
    }
    Json r = Ok();
    r.Set("learned", static_cast<int64_t>(added));
    return r;
  } catch (const ProtocolError& e) {
    if (mutated_) Reload();
    if (e.code() == "CRYPTO" || e.code() == "STORAGE") throw;
    return Fail(e.code(), e.what());
  }
}

void DeviceCore::Adopt(const std::vector<Json>& membership) {
  const size_t added = membership.size() - records_.size();
  if (!added) return;
  const Chain chain = VerifyChain(crypto_, membership);  // every link and signature, the same rules the Hub applies
  std::map<int64_t, Bytes> learned = LearnFrom(membership);
  mutated_ = true;
  records_ = membership;
  for (auto& kv : learned) keys_[kv.first] = std::move(kv.second);
  if (member_in_flight_) {
    const std::string waiting = RecordHash(crypto_, *member_in_flight_);
    for (size_t i = records_.size() - added; i < records_.size(); ++i)
      if (RecordHash(crypto_, records_[i]) == waiting) { member_in_flight_.reset(); break; }
  }
  const auto me = chain.members.find(device_id_);
  if (me != chain.members.end() && !me->second.active) role_ = "revoked";
  if (role_ == "member") Reseal();
}

// ---- moving the whole Hub ----
Json DeviceCore::AcceptHostingMove(const Json& receipts, const std::vector<Json>& membership) {
  return FollowHosting(hub_public_, receipts, membership, {});
}

Json DeviceCore::FollowHosting(const Bytes& pinned, const Json& receipts, const std::vector<Json>& offered,
                               const std::function<std::vector<CaptureReceipt>(const Json& answer)>& also) {
  try { RequireKey(); } catch (const ProtocolError& e) { return Fail(e.code(), e.what()); }
  if (vault_.empty() || pinned.empty()) return Fail("NOT_READY", "this device has no Hub it follows");
  if (role_ == "revoked") return Fail("DEVICE_REVOKED", "this device was revoked");
  if (role_ != "member") return Fail("NOT_READY", "this device is not a member");
  try {
    const std::vector<Json> membership = offered.empty() ? records_ : offered;  // none offered: the chain this device knows
    if (membership.size() < records_.size()) return Fail("BAD_MEMBERSHIP", "the chain is shorter than the one this device knows");
    for (size_t i = 0; i < records_.size(); ++i)
      if (RecordHash(crypto_, records_[i]) != RecordHash(crypto_, membership[i])) return Fail("BAD_MEMBERSHIP", "the chain does not extend the one this device knows");
    HostingPinParams params;
    params.receipts = receipts;
    params.membership = Json::MakeArray();
    for (const Json& record : membership) params.membership.Push(record);
    params.known_membership = Json::MakeArray();
    for (const Json& record : records_) params.known_membership.Push(record);
    params.pinned = pinned;
    if (hosting_index_) params.position = HostingPosition{hosting_index_, hosting_hash_};
    params.minimum_head = cursor();
    const HostingPin found = FollowHostingPin(crypto_, params);
    Json r = Ok();
    r.Set("moved", found.moved);
    if (!found.moved) return r;
    if (DeviceIdOf(crypto_, found.followed.hub_key) == device_id_) return Fail("NOT_READY", "this device is the new Hub");
    mutated_ = true;
    Adopt(membership);
    if (role_ == "revoked") { Save(); return Fail("DEVICE_REVOKED", "this device was revoked"); }
    hub_public_ = found.followed.hub_key;
    hosted_hub_ = found.to_cloud;
    hosting_index_ = found.followed.index;
    hosting_hash_ = found.followed.hash;
    r.Set("to", found.to_cloud ? "cloud" : "computer");
    r.Set("hubPublicKey", Base64(hub_public_));
    r.Set("index", hosting_index_);
    const std::vector<CaptureReceipt> rows = also ? also(r) : std::vector<CaptureReceipt>();
    Save(nullptr, &rows);
    return r;
  } catch (const ProtocolError& e) {
    if (mutated_) Reload();
    if (e.code() == "CRYPTO" || e.code() == "STORAGE") throw;
    return Fail(e.code(), e.what());
  }
}

// ---- moving the Hub (SPEC 8.9) ----
Json DeviceCore::AcceptHubMoves(const std::vector<Json>& moves, const std::vector<Json>& membership) {
  try { RequireKey(); } catch (const ProtocolError& e) { return Fail(e.code(), e.what()); }
  if (vault_.empty() || hub_public_.empty()) return Fail("NOT_READY", "this device has no Hub it follows");
  if (role_ == "revoked") return Fail("DEVICE_REVOKED", "this device was revoked");
  try {
    // The chain first: it must extend what this device knows, and the check below is made against it as it is then. Nothing is kept unless the records are good too.
    const Json learned = LearnMembership(membership);
    if (!(learned.Get("ok") && learned.Get("ok")->is_bool() && learned.Get("ok")->as_bool())) return learned;
    HubMoveAccepted accepted;
    try {
      accepted = VerifyHubMoves(crypto_, records_, hub_public_, hub_move_index_, hub_move_hash_, moves);
    } catch (const ProtocolError& e) {
      if (e.code() == "CRYPTO" || e.code() == "STORAGE") throw;
      // The chain was good, so what it taught this device stays (it would have been learned from any Hub); the pin does not change.
      return Fail(e.code(), e.what());
    }
    hub_public_ = accepted.hub_key;
    hub_move_index_ = accepted.index;
    hub_move_hash_ = accepted.hash;
    if (accepted.up_to < cursor()) rebase_after_move_ = true;
    mutated_ = true;
    Save();
    Json r = Ok();
    r.Set("index", accepted.index); r.Set("to", accepted.to); r.Set("rebase", rebase_after_move_);
    return r;
  } catch (const ProtocolError& e) {
    if (mutated_) Reload();
    if (e.code() == "CRYPTO" || e.code() == "STORAGE") throw;
    return Fail(e.code(), e.what());
  }
}

Json DeviceCore::SignHubMove(const std::string& move_id, const Bytes& to_public_key, int64_t up_to, int64_t index, const std::string& prev) {
  try { RequireMember(); } catch (const ProtocolError& e) { return Fail(e.code(), e.what()); }
  if (!hub_public_.empty()) return Fail("NOT_READY", "only the Hub signs a planned move");
  try {
    const Chain chain = KnownChain();
    HubMoveFields f;
    f.vault = vault_; f.index = index; f.prev = prev; f.to_public_key = to_public_key;
    f.membership_index = chain.index; f.membership_head = chain.head; f.up_to = up_to; f.epoch = chain.epoch; f.move_id = move_id;
    Json r = Ok();
    r.Set("record", MakeHubMove(crypto_, key_, f));
    return r;
  } catch (const ProtocolError& e) {
    if (e.code() == "CRYPTO" || e.code() == "STORAGE") throw;
    return Fail(e.code(), e.what());
  }
}

// ---- bootstrap, snapshot, backup ----
Json DeviceCore::Bootstrap(const Json& b) {
  try { RequireKey(); } catch (const ProtocolError& e) { return Fail(e.code(), e.what()); }
  if (vault_.empty() || anchor_hash_.empty()) return Fail("NOT_READY", "no trusted record to anchor on");
  if (!b.is_object() || !b.Get("membership") || !b.Get("membership")->is_array() || !b.Get("after") || !b.Get("after")->is_int()) return Fail("BAD_REQUEST", "not a bootstrap answer");
  try {
    std::vector<Json> membership = b.Get("membership")->items();
    const Chain chain = VerifyChain(crypto_, membership);
    if (chain.vault != vault_) return Fail("BAD_MEMBERSHIP", "another vault");
    if (anchor_index_ < 1 || static_cast<size_t>(anchor_index_) > membership.size() || RecordHash(crypto_, membership[anchor_index_ - 1]) != anchor_hash_) return Fail("BAD_MEMBERSHIP", "the chain does not contain the trusted record");
    for (size_t i = 0; i < records_.size() && i < membership.size(); ++i)
      if (RecordHash(crypto_, records_[i]) != RecordHash(crypto_, membership[i])) return Fail("BAD_MEMBERSHIP", "the chain does not extend the one this device knows");
    if (membership.size() < records_.size() && k_ > membership.size()) return Fail("BAD_MEMBERSHIP", "the chain is shorter than what this device consumed");
    mutated_ = true;
    if (membership.size() > records_.size()) records_ = membership;
    Learn();
    const Json* snapshot = b.Get("snapshot");
    std::vector<PendingEntry> keep;
    for (auto& kv : pending_) keep.push_back(kv.second);
    if (snapshot && !snapshot->is_null()) {
      CheckSnapshot(*snapshot);
      if (IntOf(*snapshot, "minReaderVersion") > kReaderVersion) { Reload(); return Fail("UPDATE_REQUIRED", "the snapshot needs a newer reader"); }
      const size_t index = static_cast<size_t>(IntOf(*snapshot, "membershipIndex"));
      if (StrOf(*snapshot, "vault") != vault_ || index > records_.size()) { Reload(); return Fail("BAD_SNAPSHOT", "the snapshot does not match the verified chain"); }
      const Chain at = VerifyChain(crypto_, std::vector<Json>(records_.begin(), records_.begin() + index));
      if (at.epoch != IntOf(*snapshot, "keyEpoch")) { Reload(); return Fail("BAD_SNAPSHOT", "the snapshot epoch is not the chain epoch at its checkpoint"); }
      auto author = at.members.find(StrOf(*snapshot, "device"));
      if (author == at.members.end() || !author->second.active || author->second.role != "member" || !VerifySnapshot(crypto_, *snapshot, author->second.public_key)) { Reload(); return Fail("BAD_SIGNATURE", "snapshot"); }
      const Json state = OpenSnapshot(crypto_, VaultKey(IntOf(*snapshot, "keyEpoch")), *snapshot);
      ValidateSerializedState(state);
      // commands this device made that the snapshot already contains are not pending any more: nothing after `upTo` can confirm them
      const Json* mine = snapshot->Get("deviceSeqs")->Get(device_id_);
      const int64_t covered = mine ? mine->as_int() : 0;
      for (auto it = pending_.begin(); it != pending_.end();) it = it->first <= covered ? pending_.erase(it) : std::next(it);
      BuildReplica(state, IntOf(*snapshot, "upTo"), IntOf(*snapshot, "minReaderVersion"));
      k_ = index;
      counters_.clear();
      for (const auto& m : snapshot->Get("deviceSeqs")->members()) counters_[m.first] = m.second.as_int();
      SetLastSnapshot(*snapshot);
    } else {
      BuildReplica(Json(), 0, 2);
      k_ = 0;
      counters_.clear();
    }
    state_.reset();
    if (k_ > 0) state_ = VerifyChain(crypto_, std::vector<Json>(records_.begin(), records_.begin() + k_));
    state_dirty_ = true;
    const auto me = chain.members.find(device_id_);
    if (me != chain.members.end() && me->second.active && me->second.role == "member") role_ = "member";
    needs_bootstrap_ = false;
    if (!trashed_in_.empty()) { trashed_in_.clear(); removed_dirty_ = true; }  // (a snapshot says nothing of how things came to the Trash: the marks do)
    Save();
    Json r = Ok();
    r.Set("cursor", replica_->cursor()); r.Set("after", *b.Get("after"));
    return r;
  } catch (const ProtocolError& e) {
    if (mutated_) Reload();
    if (e.code() == "CRYPTO" || e.code() == "STORAGE") throw;
    return Fail(e.code(), e.what());
  }
}

Json DeviceCore::Snapshot() {
  try { RequireMember(); } catch (const ProtocolError& e) { return Fail(e.code(), e.what()); }
  if (!state_) return Fail("NOT_READY", "apply the journal first: no membership record consumed yet");
  // the checkpoint is signed at the membership index applied here: this device must already be an ordinary member there, or a restore would not find its author
  const auto self = state_->members.find(device_id_);
  if (self == state_->members.end() || !self->second.active || self->second.role != "member") return Fail("NOT_READY", "this device's own membership is not in the applied journal yet");
  if (replica_->blocked()) return Fail("NOT_READY", "the replica is blocked");
  try {
    Json seqs = Json::MakeObject();
    for (const auto& kv : counters_) {
      auto m = state_->members.find(kv.first);
      if (m != state_->members.end() && m->second.active) seqs.Set(kv.first, Json(kv.second));
    }
    SnapshotParams p;
    p.vault_key = VaultKey(state_->epoch); p.vault = vault_; p.device = device_id_; p.key = key_;
    p.up_to = replica_->cursor(); p.key_epoch = state_->epoch; p.membership_index = static_cast<int64_t>(k_); p.min_reader_version = replica_->reader_floor();
    p.device_seqs = seqs; p.state = SerializeState(replica_->confirmed());
    if (p.up_to < 1) return Fail("NOT_READY", "nothing to checkpoint yet");
    const Json snapshot = SealSnapshot(crypto_, p);
    SetLastSnapshot(snapshot);
    mutated_ = true;
    Save();
    Json r = Ok();
    r.Set("snapshot", snapshot);
    return r;
  } catch (const ProtocolError& e) {
    if (mutated_) Reload();
    if (e.code() == "CRYPTO" || e.code() == "STORAGE") throw;
    return Fail(e.code(), e.what());
  }
}

Json DeviceCore::ExportBackup() const {
  if (!last_snapshot_) return Fail("NOT_FOUND", "no snapshot yet");
  try {
    Json r = Ok();
    r.Set("backup", ::crescent::sync::ExportBackup(crypto_, records_, *last_snapshot_));
    return r;
  } catch (const ProtocolError& e) { return Fail(e.code(), e.what()); }
}

Json DeviceCore::OpenEntry(const Json& envelope) const {
  try {
    CheckEnvelope(envelope);  // the shape first: nothing below reads a field that is not there
    Json r = Ok();
    r.Set("command", OpenCommand(crypto_, VaultKey(IntOf(envelope, "keyEpoch")), envelope, kReaderVersion));
    return r;
  } catch (const ProtocolError& e) { return Fail(e.code(), e.what()); }
}

Json DeviceCore::OpenCheckpoint(const Json& snapshot) const {
  try {
    CheckSnapshot(snapshot);
    const Json state = OpenSnapshot(crypto_, VaultKey(IntOf(snapshot, "keyEpoch")), snapshot);
    ValidateSerializedState(state);
    Json r = Ok();
    r.Set("state", state);
    r.Set("upTo", IntOf(snapshot, "upTo"));
    return r;
  } catch (const ProtocolError& e) { return Fail(e.code(), e.what()); }
}

// ---- views ----
Json DeviceCore::ViewJson() const { Json r = Ok(); r.Set("state", SerializeState(replica_->View())); return r; }
Json DeviceCore::ConfirmedViewJson() const { Json r = Ok(); r.Set("state", SerializeState(replica_->confirmed())); return r; }

Json DeviceCore::RemovalEvidenceJson() const {
  const State& confirmed = replica_->confirmed();
  Json hidden = Json::MakeArray(), purged = Json::MakeArray(), closed = Json::MakeArray();
  // In the Trash or under something that is, each node looked at once: what the chain above it showed is remembered for all of it.
  std::map<std::string, bool> known;
  for (const auto& [id, node] : confirmed.nodes) {
    std::vector<std::string> path;
    std::string at = id;
    bool in_trash = false;
    for (size_t step = 0; step <= confirmed.nodes.size(); ++step) {
      if (const auto seen = known.find(at); seen != known.end()) { in_trash = seen->second; break; }
      const auto here = confirmed.nodes.find(at);
      if (here == confirmed.nodes.end()) break;
      path.push_back(at);
      if (here->second.parent == "trash") { in_trash = true; break; }
      const size_t colon = here->second.parent.find(':');  // today:X, fav:X, archive:X belong to X
      at = colon == std::string::npos ? here->second.parent : here->second.parent.substr(colon + 1);
    }
    for (const std::string& step : path) known[step] = in_trash;
    if (in_trash) hidden.Push(Json(id));
  }
  for (const std::string& id : confirmed.tombstones) purged.Push(Json(id));
  for (const std::string& id : removed_noted_) closed.Push(Json(id));
  Json r = Json::MakeObject();
  r.Set("hidden", std::move(hidden));
  r.Set("purged", std::move(purged));
  r.Set("closed", std::move(closed));
  r.Set("in", TrashedInToJson(trashed_in_));
  return r;
}
Json DeviceCore::NodeJson(const std::string& id) const {
  const State view = replica_->View();
  auto it = view.nodes.find(id);
  if (it == view.nodes.end()) return Fail("NODE_MISSING", id);
  Json one = Json::MakeObject();
  const Json whole = SerializeState(view);
  for (const Json& n : whole.Get("nodes")->items()) if (StrOf(n, "id") == id) one = n;
  Json r = Ok();
  r.Set("node", one);
  return r;
}
Json DeviceCore::PlacedByJson(const std::vector<std::string>& ids) const {
  const State view = replica_->View();
  Json by = Json::MakeObject();
  for (const std::string& id : ids) {
    const auto it = view.nodes.find(id);
    if (it != view.nodes.end() && it->second.writes[0].set && !it->second.writes[0].device.empty()) by.Set(id, it->second.writes[0].device);
  }
  Json r = Ok();
  r.Set("by", std::move(by));
  return r;
}
Json DeviceCore::ChildrenJson(const std::string& parent) const {
  const State view = replica_->View();
  Json list = Json::MakeArray();
  const Json whole = SerializeState(view);
  std::map<std::string, Json> by_id;
  for (const Json& n : whole.Get("nodes")->items()) by_id[StrOf(n, "id")] = n;
  for (const Node* n : Children(view, parent)) list.Push(by_id[n->id]);
  Json r = Ok();
  r.Set("children", std::move(list));
  return r;
}
Json DeviceCore::StateHash(bool view) const {
  const Json state = SerializeState(view ? replica_->View() : replica_->confirmed());
  Json r = Ok();
  r.Set("hash", Hex(crypto_.Sha256(ToBytes(CanonicalJson(state)))));
  return r;
}
Json DeviceCore::ReindexCommands(const std::string& parent) const {
  const State view = replica_->View();
  std::vector<std::string> ids;
  for (const Node* n : Children(view, parent)) ids.push_back(n->id);
  Json r = Ok();
  r.Set("commands", ::crescent::sync::ReindexCommands(ids, parent));
  return r;
}

// ---- pairing, desktop ----
Json DeviceCore::PairingBegin(const Json& options) {
  try { RequireMember(); } catch (const ProtocolError& e) { return Fail(e.code(), e.what()); }
  const int64_t now = IntOf(options, "now");
  const int64_t ttl = options.Has("ttlMs") ? IntOf(options, "ttlMs") : kPairTtlMs;
  if (ttl < 1000 || ttl > kPairTtlMs) return Fail("BAD_REQUEST", "ttlMs");
  const Json* routes = options.Get("routes");
  if (!routes || !routes->is_array() || routes->items().empty()) return Fail("BAD_REQUEST", "routes");
  PairSession s;
  s.secret = crypto_.Random(16);
  s.expires = now + ttl;
  Json payload = Json::MakeObject();
  payload.Set("v", 2); payload.Set("vault", vault_); payload.Set("hub", Base64(key_.public_key)); payload.Set("s", Base64(s.secret)); payload.Set("exp", s.expires); payload.Set("routes", *routes);
  const std::string url = QrText(payload);
  try { ParseQr(crypto_, url); } catch (const ProtocolError& e) { return Fail("BAD_REQUEST", e.what()); }  // our own code must parse
  session_ = s;
  // an undecided request of an earlier code is dropped; an approval the phone has not read yet is kept for a day, whatever code is showing now
  for (auto it = joiners_.begin(); it != joiners_.end();) {
    const bool finished = it->second.state != "pending";
    const bool unresolved = !finished && it->second.staged.is_null();
    it = (unresolved || (finished && it->second.at + kPairingKeepMs < now)) ? joiners_.erase(it) : std::next(it);
  }
  joiners_dirty_ = true;
  Json r = Ok();
  r.Set("url", url); r.Set("expires", s.expires);
  return r;
}

Json DeviceCore::PairingCancel() {
  if (!session_) return Ok();
  for (auto it = joiners_.begin(); it != joiners_.end();) {
    const bool unresolved = it->second.state == "pending" && it->second.staged.is_null();
    it = unresolved ? joiners_.erase(it) : std::next(it);
  }
  joiners_dirty_ = true;
  try { mutated_ = true; Save(); } catch (...) { Reload(); throw; }
  session_.reset();
  return Ok();
}

Json DeviceCore::PairingRequest(const Json& request, int64_t now) {
  if (!session_) return Fail("UNAUTHORIZED", "no pairing code is showing");
  PairSession& s = *session_;
  if (now > s.expires) return Fail("UNAUTHORIZED", "the pairing code expired");
  if (s.attempts >= kPairMaxAttempts) return Fail("UNAUTHORIZED", "the pairing code is spent");
  try {
    Json body = request;
    const std::string mac = StrOf(request, "mac");
    body.Erase("mac");
    if (!request.is_object() || IntOf(request, "v") != 2 || StrOf(request, "vault") != vault_ || !request.Has("publicKey")) { ++s.attempts; return Fail("BAD_REQUEST", "request"); }
    const Bytes key = PairKey(crypto_, s.secret, vault_);
    if (!SameMac(RequestMac(crypto_, key, body), mac)) { ++s.attempts; return Fail("UNAUTHORIZED", "bad MAC"); }
    const Bytes pub = DecodeBase64(StrOf(request, "publicKey"), 65, 65);
    const std::string device = StrOf(request, "device");
    const std::string platform = StrOf(request, "platform");
    if (!crypto_.ValidPublicKey(pub) || device != DeviceIdOf(crypto_, pub) || StrOf(request, "name").empty() || StrOf(request, "name").size() > 64 ||
        (platform != "ios" && platform != "android" && platform != "macos" && platform != "windows" && platform != "linux")) { ++s.attempts; return Fail("BAD_REQUEST", "request fields"); }
    if (!s.bound_device.empty() && s.bound_device != device) return Fail("UNAUTHORIZED", "the code is already in use by another device");
    if (s.bound_device.empty()) {
      s.bound_device = device;
      s.pairing_id = Base64Url(crypto_.Random(16));
      Joiner j{device, StrOf(request, "name"), platform, pub, "pending", Json(), Json()};
      Json pending = Json::MakeObject();
      pending.Set("v", 2); pending.Set("state", "pending"); pending.Set("pairingId", s.pairing_id);
      pending.Set("mac", ResponseMac(crypto_, key, pending));
      j.response = pending;
      joiners_[s.pairing_id] = j;
    }
    const Joiner& j = joiners_.at(s.pairing_id);
    Json r = Ok();
    r.Set("state", j.state); r.Set("pairingId", s.pairing_id); r.Set("response", j.response);
    r.Set("checkNumber", CheckNumber(crypto_, s.secret, key_.public_key, j.public_key));
    r.Set("name", j.name); r.Set("platform", j.platform); r.Set("device", j.device);
    return r;
  } catch (const ProtocolError& e) { ++s.attempts; return Fail("BAD_REQUEST", e.what()); }
}

Json DeviceCore::PairingStatus(const std::string& pairing_id) const {
  auto it = joiners_.find(pairing_id);
  if (it == joiners_.end()) return Fail("NOT_FOUND", "no such pairing");
  Json r = Ok();
  r.Set("state", it->second.state); r.Set("response", it->second.response);
  return r;
}

Json DeviceCore::PairingDecide(const std::string& pairing_id, bool approve, int64_t now) {
  auto it = joiners_.find(pairing_id);
  if (it == joiners_.end() || !session_) return Fail("NOT_FOUND", "no such pairing");
  Joiner& j = it->second;
  if (j.state != "pending") return Fail("BAD_REQUEST", "already decided");
  if (approve && now > session_->expires) return Fail("UNAUTHORIZED", "the pairing code expired before it was approved");
  try { RequireMember(); } catch (const ProtocolError& e) { return Fail(e.code(), e.what()); }
  const Bytes key = PairKey(crypto_, session_->secret, vault_);
  if (!approve) {
    Json denied = Json::MakeObject();
    denied.Set("v", 2); denied.Set("state", "denied"); denied.Set("pairingId", pairing_id);
    denied.Set("mac", ResponseMac(crypto_, key, denied));
    j.state = "denied"; j.response = denied; j.at = now;
    joiners_dirty_ = true;
    try { mutated_ = true; Save(); } catch (...) { Reload(); throw; }
    session_.reset();
    Json r = Ok();
    r.Set("response", denied); r.Set("record", Json());
    return r;
  }
  if (member_in_flight_) return Fail("BUSY", "a membership change is waiting for the journal: apply it first");
  try {
    const Chain chain = KnownChain();
    AddParams p;
    p.vault = vault_; p.prev = records_.back(); p.index = static_cast<int64_t>(records_.size()) + 1; p.epoch = chain.epoch;
    p.signer = key_; p.public_key = j.public_key; p.role = "member"; p.vault_key = VaultKey(chain.epoch);
    const Json record = AddRecord(crypto_, p);
    ApplyRecord(crypto_, &chain, record);  // RECOVERY_REQUIRED, the member limit, ...
    Json membership = Json::MakeArray();
    for (const Json& r : records_) membership.Push(r);
    membership.Push(record);
    Json approved = Json::MakeObject();
    approved.Set("v", 2); approved.Set("state", "approved"); approved.Set("pairingId", pairing_id); approved.Set("record", record); approved.Set("membership", std::move(membership));
    approved.Set("mac", ResponseMac(crypto_, key, approved));
    member_in_flight_ = record;
    j.staged = approved;  // not served to the phone until the Hub has journaled the record (PairingPublish)
    j.at = now;
    joiners_dirty_ = true;
    mutated_ = true;
    Save();
    Json r = Ok();
    r.Set("response", approved); r.Set("record", record);
    return r;
  } catch (const ProtocolError& e) {
    if (mutated_) Reload();
    if (e.code() == "CRYPTO" || e.code() == "STORAGE") throw;
    return Fail(e.code(), e.what());
  }
}

Json DeviceCore::PairingPublish(const std::string& pairing_id) {
  auto it = joiners_.find(pairing_id);
  if (it == joiners_.end() || it->second.staged.is_null()) return Fail("NOT_FOUND", "nothing staged to publish");
  try {
    it->second.state = "approved";
    it->second.response = it->second.staged;
    it->second.staged = Json();
    joiners_dirty_ = true;
    mutated_ = true;
    Save();  // an approval the phone has not read yet survives a restart
  } catch (...) { Reload(); throw; }
  session_.reset();
  Json r = Ok();
  r.Set("response", joiners_.at(pairing_id).response);
  return r;
}

Json DeviceCore::PairingPublishJournaled() {
  Json published = Json::MakeArray();
  try {
    for (auto& kv : joiners_) {
      if (kv.second.staged.is_null()) continue;
      const Json* record = kv.second.staged.Get("record");
      bool journaled = false;
      if (record) for (const Json& known : records_) if (RecordHash(crypto_, known) == RecordHash(crypto_, *record)) journaled = true;
      if (!journaled) continue;
      kv.second.state = "approved";
      kv.second.response = kv.second.staged;
      kv.second.staged = Json();
      published.Push(Json(kv.first));
      joiners_dirty_ = true;
      mutated_ = true;
    }
    if (mutated_) Save();
  } catch (...) { Reload(); throw; }
  Json r = Ok();
  r.Set("published", std::move(published));
  return r;
}

Json DeviceCore::PendingMembership() const {
  Json r = Ok();
  const std::optional<Json> founding = member_in_flight_ ? std::nullopt : FoundingRecord();
  r.Set("record", member_in_flight_ ? *member_in_flight_ : founding ? *founding : Json());
  std::string pairing_id;
  if (member_in_flight_) for (const auto& kv : joiners_) if (!kv.second.staged.is_null() && StrOf(kv.second.staged, "pairingId") == kv.first) pairing_id = kv.first;
  r.Set("pairingId", pairing_id.empty() ? Json() : Json(pairing_id));
  r.Set("kit", pending_kit_ ? *pending_kit_ : Json());
  return r;
}

Json DeviceCore::ConfirmKitSaved() {
  if (!pending_kit_) return Ok();
  try { pending_kit_.reset(); mutated_ = true; Save(); } catch (...) { Reload(); throw; }
  return Ok();
}

Json DeviceCore::CancelMembership() {
  if (!member_in_flight_) return Ok();
  try {
    member_in_flight_.reset();
    for (auto& kv : joiners_) kv.second.staged = Json();  // a staged approval goes back to waiting for the person
    joiners_dirty_ = true;
    // a Kit whose record never reached the journal is not a recovery route: drop its code too
    if (pending_kit_) {
      const Chain chain = KnownChain();
      bool journaled = false;
      for (const auto& m : chain.members) if (m.second.role == "recovery" && m.second.active) journaled = true;
      if (!journaled) pending_kit_.reset();
    }
    mutated_ = true;
    Save();
  } catch (...) { Reload(); throw; }
  return Ok();
}

std::string DeviceCore::PairingIdInProgress() const { return phone_pairing_ ? StrOf(*phone_pairing_, "pairingId") : std::string(); }

// ---- pairing, phone ----
Json DeviceCore::PairingMakeRequest(const std::string& qr_text, const std::string& name, const std::string& platform) {
  try { RequireKey(); } catch (const ProtocolError& e) { return Fail(e.code(), e.what()); }
  if (!vault_.empty()) return Fail("BAD_REQUEST", "this device already belongs to a vault");
  if (name.empty() || name.size() > 64) return Fail("BAD_REQUEST", "device name");
  try {
    const Json payload = ParseQr(crypto_, qr_text);
    const Bytes secret = DecodeBase64(StrOf(payload, "s"), 16, 16);
    const std::string vault = StrOf(payload, "vault");
    Json req = Json::MakeObject();
    req.Set("v", 2); req.Set("vault", vault); req.Set("device", device_id_); req.Set("publicKey", Base64(key_.public_key)); req.Set("name", name); req.Set("platform", platform);
    req.Set("nonce", Base64(crypto_.Random(16)));
    const Bytes key = PairKey(crypto_, secret, vault);
    Json signed_request = req;
    signed_request.Set("mac", RequestMac(crypto_, key, req));
    Json ctx = Json::MakeObject();
    ctx.Set("secret", Base64(secret)); ctx.Set("hub", StrOf(payload, "hub")); ctx.Set("vault", vault); ctx.Set("exp", IntOf(payload, "exp"));
    phone_pairing_ = ctx;
    mutated_ = true;
    Save();
    Json r = Ok();
    r.Set("request", signed_request); r.Set("hubPublicKey", StrOf(payload, "hub")); r.Set("routes", *payload.Get("routes"));
    r.Set("checkNumber", CheckNumber(crypto_, secret, DecodeBase64(StrOf(payload, "hub"), 65, 65), key_.public_key));
    r.Set("expires", IntOf(payload, "exp"));
    return r;
  } catch (const ProtocolError& e) {
    if (mutated_) Reload();
    if (e.code() == "CRYPTO" || e.code() == "STORAGE") throw;
    return Fail(e.code() == "BAD_QR" ? "BAD_REQUEST" : e.code(), e.what());
  }
}

Json DeviceCore::PairingAccept(const Json& response) {
  if (!phone_pairing_) return Fail("NOT_READY", "no pairing in progress");
  try {
    const Bytes secret = DecodeBase64(StrOf(*phone_pairing_, "secret"), 16, 16);
    const std::string vault = StrOf(*phone_pairing_, "vault");
    const Bytes hub_public = DecodeBase64(StrOf(*phone_pairing_, "hub"), 65, 65);
    const std::string state = StrOf(response, "state");
    if (state == "pending" || state == "denied") {
      Json body = response;
      const std::string mac = StrOf(response, "mac");
      body.Erase("mac");
      if (!SameMac(ResponseMac(crypto_, PairKey(crypto_, secret, vault), body), mac)) return Fail("UNAUTHORIZED", "bad MAC");
      if (state == "denied") { phone_pairing_.reset(); mutated_ = true; Save(); }
      else if (StrOf(response, "pairingId") != StrOf(*phone_pairing_, "pairingId")) {  // remembered, so a phone that restarts mid-pairing can keep asking
        phone_pairing_->Set("pairingId", StrOf(response, "pairingId"));
        mutated_ = true; Save();
      }
      Json r = Ok();
      r.Set("state", state); r.Set("pairingId", StrOf(response, "pairingId"));
      return r;
    }
    const Approved approved = VerifyApproval(crypto_, response, secret, vault, hub_public, key_);
    mutated_ = true;
    vault_ = vault;
    records_ = approved.membership;
    keys_[approved.epoch] = approved.vault_key;
    role_ = "member";
    const Json& own = approved.membership.back();
    anchor_index_ = static_cast<int64_t>(approved.membership.size()); anchor_hash_ = RecordHash(crypto_, own);
    k_ = 0; state_.reset(); counters_.clear();
    hub_public_ = hub_public;  // pinned: from now on only this key's signatures are believed
    needs_bootstrap_ = true;   // kept in the store with the enrolment: a bootstrap that fails now is retried by the next sync, even after a restart
    phone_pairing_.reset();
    BuildReplica(Json(), 0, 2);
    Save();
    Json r = Ok();
    r.Set("state", "approved"); r.Set("epoch", approved.epoch);
    return r;
  } catch (const ProtocolError& e) {
    if (mutated_) Reload();
    if (e.code() == "CRYPTO" || e.code() == "STORAGE") throw;
    return Fail(e.code() == "BAD_APPROVAL" ? "UNAUTHORIZED" : e.code(), e.what());
  }
}

Json DeviceCore::AcceptHostedMembership(const Json& args) {
  try {
    RequireKey();
    if (!vault_.empty()) return Fail("NOT_READY", "this device already has a vault");
    const std::string vault = StrOf(args, "vault");
    const Bytes hub_key = DecodeBase64(StrOf(args, "hubPublicKey"), 65, 65);
    const Json* membership = args.Get("membership");
    const Json* record = args.Get("record");
    if (!Id22Ok(vault) || !crypto_.ValidPublicKey(hub_key) || !membership || !membership->is_array() ||
        !record || !record->is_object()) return Fail("BAD_MEMBERSHIP", "invalid hosted enrollment");
    const std::vector<Json>& records = membership->items();
    const Chain chain = VerifyChain(crypto_, records);
    const int64_t own_index = IntOf(*record, "index");
    const auto own = chain.members.find(device_id_);
    if (chain.vault != vault || own_index <= 1 || own_index > static_cast<int64_t>(records.size()) ||
        RecordHash(crypto_, *record) != RecordHash(crypto_, records[own_index - 1]) ||
        StrOf(*record, "type") != "member.add" || StrOf(*record, "device") != device_id_ ||
        own == chain.members.end() || !own->second.active || own->second.role != "member" || own->second.public_key != key_.public_key)
      return Fail("BAD_MEMBERSHIP", "the hosted vault has not enrolled this device");

    const int64_t own_epoch = IntOf(*record, "epoch");
    const std::optional<std::string> wrap = WrapFor(records, device_id_, own_epoch);
    if (!wrap) return Fail("BAD_MEMBERSHIP", "the enrollment has no key for this device");
    Bytes vault_key = UnwrapVaultKey(crypto_, vault, own_epoch, device_id_, key_, *wrap);

    mutated_ = true;
    vault_ = vault;
    records_ = records;
    keys_[own_epoch] = std::move(vault_key);
    Learn();
    VaultKey(chain.epoch);
    role_ = "member";
    anchor_index_ = own_index;
    anchor_hash_ = RecordHash(crypto_, *record);
    hub_public_ = hub_key;
    hosted_hub_ = true;
    needs_bootstrap_ = true;
    phone_pairing_.reset();
    BuildReplica(Json(), 0, 2);
    Save();
    return Ok();
  } catch (const ProtocolError& e) {
    if (mutated_) Reload();
    if (e.code() == "CRYPTO" || e.code() == "STORAGE") throw;
    return Fail(e.code(), e.what());
  }
}

// ---- restore ----
Json DeviceCore::RestoreWithKit(const std::string& kit_text, const Json& backup) {
  try { RequireKey(); } catch (const ProtocolError& e) { return Fail(e.code(), e.what()); }
  if (!vault_.empty()) return Fail("BAD_REQUEST", "this device already belongs to a vault");
  try {
    const Kit kit = ParseKitText(crypto_, kit_text);
    Restored restored = RestoreFromBackup(crypto_, kit, backup, kReaderVersion);
    try {
      const std::vector<Json> chain = backup.Get("membership")->items();
      AddParams p;
      p.vault = restored.chain.vault; p.prev = chain.back(); p.index = restored.chain.index + 1; p.epoch = restored.epoch;
      p.signer = restored.recovery_key; p.public_key = key_.public_key; p.role = "member"; p.vault_key = restored.vault_key;
      const Json record = AddRecord(crypto_, p);
      ApplyRecord(crypto_, &restored.chain, record);
      mutated_ = true;
      vault_ = restored.chain.vault;
      records_ = chain;
      keys_[restored.epoch] = restored.vault_key;
      role_ = "member";
      anchor_index_ = restored.chain.index + 1; anchor_hash_ = RecordHash(crypto_, record);
      k_ = chain.size();
      state_ = restored.chain;
      counters_.clear();
      for (const auto& m : backup.Get("snapshot")->Get("deviceSeqs")->members()) counters_[m.first] = m.second.as_int();
      SetLastSnapshot(*backup.Get("snapshot"));
      BuildReplica(restored.state, IntOf(*backup.Get("snapshot"), "upTo"), IntOf(*backup.Get("snapshot"), "minReaderVersion"));
      member_in_flight_ = record;
      state_dirty_ = true;
      Save();
      crypto_.Release(restored.recovery_key.handle);
      Json seed = Json::MakeObject();
      seed.Set("membership", *backup.Get("membership")); seed.Set("snapshot", *backup.Get("snapshot"));
      Json r = Ok();
      r.Set("record", record); r.Set("seed", seed);
      return r;
    } catch (...) { crypto_.Release(restored.recovery_key.handle); throw; }
  } catch (const ProtocolError& e) {
    if (mutated_) Reload();
    if (e.code() == "CRYPTO" || e.code() == "STORAGE") throw;
    return Fail(e.code() == "BAD_KIT" ? "BAD_REQUEST" : e.code(), e.what());
  }
}

}  // namespace crescent::sync
