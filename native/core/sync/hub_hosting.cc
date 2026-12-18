// Copyright 2026 Crescent Authors. MIT License.
// The Hub's half of a move of the whole Hub to Crescent Cloud and back (packages/hub/sql-hosting.mjs is the reference for the state machine). A personal
// Hub plays two parts: the source of an upload (freeze, then complete or abort) and the destination of a move home (receive, stage, ready, then open or discard),
// and a former Hub follows the receipts made since it left. Crescent Cloud's parts are not here.
// Every method checks everything first and changes the Hub last, so that a refusal leaves it as it was.
#include <algorithm>
#include <utility>

#include "native/core/sync/bytes.h"
#include "native/core/sync/hub.h"
#include "native/core/sync/model.h"

namespace crescent::sync {
namespace {

const char kSpace[] = "hub.hosting";

Json Fail(const std::string& code) { Json r = Json::MakeObject(); r.Set("ok", false); r.Set("error", code); return r; }
Json Ok() { Json r = Json::MakeObject(); r.Set("ok", true); return r; }
[[noreturn]] void Invalid(const std::string& message) { throw ProtocolError("BAD_HOSTING_TRANSFER", message); }
const Json& At(const Json& o, const char* key) { static const Json missing; const Json* v = o.Get(key); return v ? *v : missing; }
std::string StrOf(const Json& o, const char* key) { const Json& v = At(o, key); return v.is_string() ? v.as_string() : std::string(); }
int64_t IntOf(const Json& o, const char* key) { const Json& v = At(o, key); return v.is_int() ? v.as_int() : 0; }
std::string Phase(const std::optional<Json>& state) { return state ? StrOf(*state, "phase") : std::string(); }
Json Only(const Json& record, std::initializer_list<const char*> keys) {
  Json out = Json::MakeObject();
  for (const char* key : keys) out.Set(key, At(record, key));
  return out;
}
Json IntentOf(const Json& record) { return Only(record, {"payload", "memberSignature"}); }
Json OfferOf(const Json& record) { return Only(record, {"payload", "memberSignature", "sourceSignature"}); }
bool MoveIdOk(const std::string& s) {  // a lower-case UUID version 4
  if (s.size() != 36 || s[14] != '4' || (s[19] != '8' && s[19] != '9' && s[19] != 'a' && s[19] != 'b')) return false;
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (i == 8 || i == 13 || i == 18 || i == 23) { if (c != '-') return false; }
    else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}
// Where a chain stands after `receipt` (an object); without one, where a vault that never changed hosting does.
HostingPosition PositionOf(const Crypto& crypto, const Json& receipt) {
  HostingPosition out;
  if (receipt.is_object()) {
    out.index = IntOf(At(receipt, "payload"), "index");
    out.hash = HostingTransferHash(crypto, receipt);
  }
  return out;
}
Json PositionJson(const HostingPosition& p) { Json o = Json::MakeObject(); o.Set("index", p.index); o.Set("hash", p.hash); return o; }
HostingPosition PositionFrom(const Json& o) { HostingPosition p; p.index = IntOf(o, "index"); p.hash = StrOf(o, "hash"); return p; }
// The longer of two chains one computer holds (its Hub's and its replica's); the shorter must be its beginning.
Json Longer(const Crypto& crypto, const std::vector<Json>& records, const Json& held) {
  Json own = Json::MakeArray();
  for (const Json& r : records) own.Push(r);
  if (held.is_null()) return own;
  if (!held.is_array()) Invalid("membership history");
  const size_t n = std::min(records.size(), held.items().size());
  for (size_t i = 0; i < n; ++i)
    if (RecordHash(crypto, records[i]) != RecordHash(crypto, held.items()[i])) Invalid("membership history does not extend the known chain");
  return records.size() >= held.items().size() ? own : held;
}
// [{hash, bytes}] of the files named (null: every file kept), each read and checked against its hash: a damaged file cannot be copied or committed to.
Json VerifiedFiles(const Crypto& crypto, BlobStore* blobs, const std::map<std::string, bool>* only) {
  Json out = Json::MakeArray();
  if (!blobs) return out;
  for (const auto& [hash, bytes] : blobs->List()) {  // sorted by hash
    if (only && !only->count(hash)) continue;
    const std::optional<Bytes> kept = blobs->Get(hash);
    if (!kept || static_cast<int64_t>(kept->size()) != bytes || Hex(crypto.Sha256(*kept)) != hash) Invalid("a stored file is damaged");
    Json file = Json::MakeObject();
    file.Set("hash", hash); file.Set("bytes", bytes);
    out.Push(std::move(file));
  }
  return out;
}

}  // namespace

std::optional<Json> Hub::LiveMove(int64_t now_ms) const {
  if (move_ && StrOf(*move_, "state") == "prepared" && At(*move_, "at").is_int() && now_ms - IntOf(*move_, "at") > kPreparedKeepMs) return std::nullopt;
  return move_;
}

// ---- the authority state ----

std::string Hub::HostingFence() const {
  const std::string phase = Phase(hosting_);
  if (phase.empty() || phase == "active") return std::string();
  return phase == "moved" ? "HUB_MOVED" : "MOVE_IN_PROGRESS";
}

void Hub::RefuseWhenHosting() const {
  const std::string code = HostingFence();
  if (!code.empty()) throw ProtocolError(code, code == "HUB_MOVED" ? "this Hub handed the vault over" : "the vault is being moved to or from Crescent Cloud");
}

bool Hub::HostedHistory() const {
  if (hosted_history_) return true;
  if (!hosting_) return false;
  const Json& state = *hosting_;
  if (At(state, "receipt").is_object()) return true;
  for (const char* key : {"offer", "intent"}) if (IntOf(At(At(state, key), "payload"), "index") > 1) return true;
  return IntOf(At(state, "previous"), "index") > 0;  // a move home that continues a receipt chain
}

Json Hub::HostingStatus() const {
  Json r = Ok();
  r.Set("state", hosting_ ? *hosting_ : Json());
  r.Set("head", head_);
  r.Set("hostedHistory", HostedHistory());
  return r;
}

void Hub::SetHosting(std::optional<Json> state) {
  hosting_ = std::move(state);
  if (hosting_) changes_.push_back({kSpace, "state", CanonicalJson(*hosting_), false});
  else changes_.push_back({kSpace, "state", std::string(), true});
}

std::optional<Json> Hub::HostingEnd(const std::string& move_id) const {
  const auto found = hosting_ends_.find(move_id);
  if (found == hosting_ends_.end()) return std::nullopt;
  return found->second;
}

void Hub::EndHosting(const std::string& move_id, const Json& end) {
  hosting_ends_[move_id] = end;
  changes_.push_back({kSpace, "end:" + move_id, CanonicalJson(end), false});
}

void Hub::MarkHosted() {
  if (hosted_history_) return;
  hosted_history_ = true;
  changes_.push_back({kSpace, "history", "true", false});
}

void Hub::DropStaged() {
  for (const auto& [hash, added] : staged_) {
    if (added) doomed_.push_back(hash);
    changes_.push_back({kSpace, "file:" + hash, std::string(), true});
  }
  staged_.clear();
}

// ---- an upload, this Hub the source ----

Json Hub::HostingUploadIntent(const std::string& move_id, const std::string& device, const KeyPair& authority, const Bytes& destination, int64_t now_ms) const {
  try {
    if (!MoveIdOk(move_id)) return Fail("BAD_REQUEST");
    if (!chain_) return Fail("NOT_FOUND");
    if (const auto end = HostingEnd(move_id)) return Fail(end->Has("role") ? "MOVE_IN_PROGRESS" : "MOVE_CANCELLED");
    if (!HostingFence().empty()) return Fail(HostingFence());
    const std::optional<Json> move = LiveMove(now_ms);
    if (move && StrOf(*move, "state") != "prepared") return Fail("MOVE_IN_PROGRESS");  // an offer of the Hub may be out (SPEC 8.9)
    if (!snapshot_ || SnapshotUpTo() != head_) return Fail("NOT_READY");
    const Json receipt = hosting_ ? At(*hosting_, "receipt") : Json();
    if (receipt.is_object() && StrOf(At(receipt, "payload"), "destination") != Base64(authority.public_key)) return Fail("UNAUTHORIZED");
    HostingIntentFields fields;
    fields.source = authority.public_key;
    fields.destination = destination;
    fields.member = device;
    fields.move_id = move_id;
    fields.member_key = authority;
    fields.previous = PositionOf(*crypto_, receipt);
    fields.membership = Json::MakeArray();
    for (const Json& r : records_) fields.membership.Push(r);
    fields.checkpoint = *snapshot_;
    fields.files = VerifiedFiles(*crypto_, blobs_, nullptr);
    const Json intent = AuthorizeHostingTransfer(*crypto_, fields);
    HostingExpected expected;
    expected.source = authority.public_key;
    expected.destination = destination;
    expected.previous = fields.previous;
    expected.minimum_head = head_;
    VerifyHostingIntent(*crypto_, intent, fields.membership, expected);
    Json r = Ok();
    r.Set("intent", intent); r.Set("membership", fields.membership); r.Set("checkpoint", *snapshot_); r.Set("files", fields.files);
    return r;
  } catch (const ProtocolError& e) {
    return Wrapped(e);
  }
}

Json Hub::HostingFreeze(const Json& intent, const std::string& device, const KeyPair& authority, const Bytes& destination, int64_t now_ms) {
  const Json& proposal = At(intent, "payload");
  if (!proposal.is_object() || StrOf(proposal, "member") != device) return Fail("UNAUTHORIZED");
  const std::string move_id = StrOf(proposal, "moveId");
  if (const auto end = HostingEnd(move_id)) {
    if (!end->Has("role")) return Fail("MOVE_CANCELLED");
    if (StrOf(*end, "role") != "completed" || intent != IntentOf(At(*end, "receipt"))) return Fail("MOVE_IN_PROGRESS");
    Json r = Ok(); r.Set("offer", OfferOf(At(*end, "receipt")));
    return r;
  }
  const std::string phase = Phase(hosting_);
  if (phase == "frozen") {
    if (intent != IntentOf(At(*hosting_, "offer"))) return Fail("MOVE_IN_PROGRESS");
    Json r = Ok(); r.Set("offer", At(*hosting_, "offer"));
    return r;
  }
  if (!phase.empty() && phase != "active") return Fail("MOVE_IN_PROGRESS");
  // At most one move of the vault at a time (SPEC 8.9): a move to another computer that may have been offered keeps the Hub. One that is only prepared gives way.
  const std::optional<Json> move = LiveMove(now_ms);
  if (move && StrOf(*move, "state") != "prepared") return Fail("MOVE_IN_PROGRESS");
  if (!chain_ || !snapshot_ || SnapshotUpTo() != head_) return Fail("NOT_READY");
  const Json receipt = hosting_ ? At(*hosting_, "receipt") : Json();
  if (receipt.is_object() && StrOf(At(receipt, "payload"), "destination") != Base64(authority.public_key)) return Fail("UNAUTHORIZED");
  Json membership = Json::MakeArray();
  for (const Json& r : records_) membership.Push(r);
  HostingExpected expected;
  expected.destination = destination;
  expected.previous = PositionOf(*crypto_, receipt);
  expected.minimum_head = head_;
  const Json offer = OfferHostingTransfer(*crypto_, intent, authority, membership, expected);
  VerifyHostingCopy(*crypto_, offer, membership, *snapshot_, VerifiedFiles(*crypto_, blobs_, nullptr));
  Json state = Json::MakeObject();
  state.Set("phase", "frozen"); state.Set("offer", offer); state.Set("receipt", receipt);
  if (move_) ClearMove();
  SetHosting(std::move(state));
  Json r = Ok(); r.Set("offer", offer);
  return r;
}

Json Hub::HostingCopy() const {
  try {
    if (Phase(hosting_) != "frozen" || !snapshot_) return Fail("NOT_FOUND");
    Json membership = Json::MakeArray();
    for (const Json& r : records_) membership.Push(r);
    Json r = Ok();
    r.Set("offer", At(*hosting_, "offer")); r.Set("membership", membership); r.Set("checkpoint", *snapshot_);
    r.Set("files", VerifiedFiles(*crypto_, blobs_, nullptr));
    return r;
  } catch (const ProtocolError& e) {
    return Wrapped(e);
  }
}

Json Hub::HostingComplete(const Json& receipt, const std::string& device, const KeyPair& authority, const Bytes& destination) {
  const Json& payload = At(receipt, "payload");
  if (!payload.is_object() || StrOf(payload, "member") != device) return Fail("UNAUTHORIZED");
  const std::string move_id = StrOf(payload, "moveId");
  if (const auto end = HostingEnd(move_id); end && end->Has("role"))
    return StrOf(*end, "role") == "completed" && receipt == At(*end, "receipt") ? Ok() : Fail("MOVE_IN_PROGRESS");
  if (!hosting_ || !At(*hosting_, "offer").is_object()) return Fail("UNAUTHORIZED");
  if (Phase(hosting_) != "frozen" || OfferOf(receipt) != At(*hosting_, "offer")) return Fail("MOVE_IN_PROGRESS");
  Json membership = Json::MakeArray();
  for (const Json& r : records_) membership.Push(r);
  HostingExpected expected;
  expected.source = authority.public_key;
  expected.destination = destination;
  expected.previous = PositionOf(*crypto_, At(*hosting_, "receipt"));
  VerifyHostingReceipt(*crypto_, receipt, membership, expected);
  Json end = Json::MakeObject();
  end.Set("role", "completed"); end.Set("receipt", receipt);
  Json state = Json::MakeObject();
  state.Set("phase", "moved"); state.Set("offer", At(*hosting_, "offer")); state.Set("receipt", receipt);
  EndHosting(move_id, end);
  MarkHosted();
  SetHosting(std::move(state));
  return Ok();
}

Json Hub::HostingAbort(const Json& refusal, const std::string& device, const Bytes& destination) {
  const std::string move_id = StrOf(At(refusal, "payload"), "moveId");
  if (const auto end = HostingEnd(move_id)) {
    if (end->Has("role")) return Fail("MOVE_IN_PROGRESS");
    return StrOf(*end, "direction") == "outgoing" && refusal == At(*end, "proof") ? Ok() : Fail("MOVE_CANCELLED");
  }
  const std::string phase = Phase(hosting_);
  const bool frozen = phase == "frozen";
  if (frozen ? StrOf(At(At(*hosting_, "offer"), "payload"), "moveId") != move_id : !phase.empty() && phase != "active") return Fail("MOVE_IN_PROGRESS");
  if (frozen && StrOf(At(At(*hosting_, "offer"), "payload"), "member") != device) return Fail("UNAUTHORIZED");
  const std::string vault = frozen ? StrOf(At(At(*hosting_, "offer"), "payload"), "vault") : chain_ ? chain_->vault : std::string();
  VerifyHostingRefusal(*crypto_, refusal, vault, move_id, "to-cloud", destination);
  Json end = Json::MakeObject();
  end.Set("direction", "outgoing"); end.Set("proof", refusal);
  EndHosting(move_id, end);
  if (frozen) {
    Json state = Json::MakeObject();
    state.Set("phase", "active"); state.Set("receipt", At(*hosting_, "receipt"));
    SetHosting(std::move(state));
  }
  return Ok();
}

// ---- a move home, this Hub the destination ----

// A Hub the vault left, which other Hubs hosted since, catches up with the receipts made after the one it holds, at most kMaxFollowedReceipts new ones. The list
// may start at or before the held receipt: that entry must be exactly the held one, and only what follows is verified, link by link from this Hub's position.
// Returns the state with the last of them as the position (the state as it was when nothing is new).
Json Hub::FollowState(const Json& state, const Json& receipts, const Json& membership, const Json& known_membership, int64_t head) const {
  const Json& anchor = At(state, "receipt");
  if (!anchor.is_object()) throw ProtocolError("BAD_REQUEST", "no receipt to follow from");
  if (!receipts.is_array()) Invalid("receipt history");
  const int64_t held_index = IntOf(At(anchor, "payload"), "index");
  size_t start = 0;
  for (size_t i = 0; i < receipts.items().size(); ++i) {
    if (IntOf(At(receipts.items()[i], "payload"), "index") != held_index) continue;
    if (receipts.items()[i] != anchor) Invalid("receipt history forks from the receipt this Hub holds");
    start = i + 1;
    break;
  }
  if (start == receipts.items().size()) return state;
  Json after = Json::MakeArray();
  for (size_t i = start; i < receipts.items().size(); ++i) after.Push(receipts.items()[i]);
  const Json& payload = At(anchor, "payload");
  const int64_t tip = IntOf(payload, "membershipIndex");
  if (!membership.is_array() || tip < 1 || tip > static_cast<int64_t>(membership.items().size()) ||
      RecordHash(*crypto_, membership.items()[static_cast<size_t>(tip - 1)]) != StrOf(payload, "membershipHead"))
    Invalid("membership does not hold the tip of the receipt this Hub holds");
  HostingFollowParams params;
  params.receipts = after;
  params.membership = membership;
  params.pinned = DecodeBase64(StrOf(payload, "destination"), 65, 65);
  params.previous = PositionOf(*crypto_, anchor);
  params.known_membership = known_membership;
  params.minimum_head = std::max(head, IntOf(payload, "head"));
  params.from_head = IntOf(payload, "head");
  FollowHostingReceipts(*crypto_, params);
  Json next = state;
  next.Set("receipt", after.items().back());
  next.Set("followed", true);
  return next;
}

Json Hub::HostingFollow(const Json& receipts, const Json& membership, const Json& known_membership, int64_t head, int64_t now_ms) {
  const std::string phase = Phase(hosting_);
  if ((hosting_ ? phase != "moved" : head_ != 0) || LiveMove(now_ms)) return Fail("MOVE_IN_PROGRESS");
  if (!hosting_) return Fail("BAD_REQUEST");
  const Json next = FollowState(*hosting_, receipts, membership, Longer(*crypto_, records_, known_membership), std::max(head, head_));
  const Json& receipt = At(next, "receipt");
  Json r = Ok();
  r.Set("index", IntOf(At(receipt, "payload"), "index"));
  r.Set("hash", HostingTransferHash(*crypto_, receipt));
  r.Set("hub", StrOf(At(receipt, "payload"), "destination"));
  if (next != *hosting_) {
    MarkHosted();
    SetHosting(next);
  }
  return r;
}

Json Hub::HostingReceive(const HostingReceiveArgs& a, int64_t now_ms) {
  if (!MoveIdOk(a.move_id)) return Fail("BAD_REQUEST");
  if (const auto end = HostingEnd(a.move_id)) return Fail(end->Has("role") ? "MOVE_IN_PROGRESS" : "MOVE_CANCELLED");
  const std::string phase = Phase(hosting_);
  if (phase == "receiving" || phase == "ready") {
    const Json& current = phase == "ready" ? At(At(*hosting_, "intent"), "payload") : *hosting_;
    return StrOf(current, "moveId") == a.move_id && StrOf(current, "member") == a.device ? Ok() : Fail("MOVE_IN_PROGRESS");
  }
  // At most one move of the vault at a time (SPEC 8.9), at this computer too: its attempt to take over from another computer comes first.
  if (a.hub_move_attempt) return Fail("MOVE_IN_PROGRESS");
  if ((hosting_ ? phase != "moved" : head_ != 0) || LiveMove(now_ms)) return Fail("MOVE_IN_PROGRESS");
  if (!crypto_->ValidPublicKey(a.source)) Invalid("source key");
  std::optional<Json> state = hosting_;
  bool followed = false;
  if (!a.receipts.is_null()) {
    if (!state) return Fail("BAD_REQUEST");
    const Json next = FollowState(*state, a.receipts, a.membership, Longer(*crypto_, records_, a.known_membership), std::max(a.head, head_));
    followed = next != *state;
    state = next;
  }
  const Json receipt = state ? At(*state, "receipt") : Json();
  if (receipt.is_object()) {
    const Json& payload = At(receipt, "payload");
    const bool own_upload = StrOf(payload, "source") == Base64(a.authority);
    const Json& chased = At(*state, "followed");
    if (StrOf(payload, "destination") != Base64(a.source) || (!(chased.is_bool() && chased.as_bool()) && !own_upload)) return Fail("UNAUTHORIZED");
  }
  const HostingPosition previous = state ? PositionOf(*crypto_, receipt) : a.previous;
  Json next = Json::MakeObject();
  next.Set("phase", "receiving"); next.Set("moveId", a.move_id); next.Set("member", a.device); next.Set("source", Base64(a.source));
  next.Set("before", state ? *state : Json()); next.Set("previous", PositionJson(previous));
  if (followed) MarkHosted();
  DropStaged();
  SetHosting(std::move(next));
  return Ok();
}

Json Hub::HostingStage(const std::string& move_id, const std::string& device, const std::string& hash, const Bytes& sealed) {
  if (Phase(hosting_) != "receiving" || StrOf(*hosting_, "moveId") != move_id) return Fail("NOT_FOUND");
  if (StrOf(*hosting_, "member") != device) return Fail("UNAUTHORIZED");
  if (!blobs_) return Fail("UNAVAILABLE");
  if (sealed.empty() || static_cast<int64_t>(sealed.size()) > kBlobBytes) return Fail("BAD_REQUEST");
  if (Hex(crypto_->Sha256(sealed)) != hash) return Fail("BLOB_MISMATCH");
  const std::optional<Bytes> kept = blobs_->Get(hash);
  const bool there = kept && *kept == sealed;
  if (!there) {
    if (!blobs_->Put(hash, sealed)) return Fail("STORAGE_FULL");
    if (!kept) new_files_.push_back(hash);
  }
  const auto known = staged_.find(hash);
  const bool added = known != staged_.end() ? known->second : !kept;
  if (known == staged_.end()) {
    staged_[hash] = added;
    changes_.push_back({kSpace, "file:" + hash, added ? "true" : "false", false});
  }
  Json r = Ok();
  r.Set("stored", !there);
  return r;
}

Json Hub::HostingUnstage(const std::string& move_id, const std::string& device, const std::string& hash) {
  if (Phase(hosting_) != "receiving" || StrOf(*hosting_, "moveId") != move_id) return Fail("NOT_FOUND");
  if (StrOf(*hosting_, "member") != device) return Fail("UNAUTHORIZED");
  const auto found = staged_.find(hash);
  Json r = Ok();
  r.Set("deleted", found != staged_.end());
  if (found != staged_.end()) {
    if (found->second) doomed_.push_back(hash);
    staged_.erase(found);
    changes_.push_back({kSpace, "file:" + hash, std::string(), true});
  }
  return r;
}

Json Hub::HostingReady(const Json& intent, const std::string& device, const KeyPair& authority, const Json& membership, const Json& checkpoint,
                       const Json& known_membership, int64_t head, int64_t now_ms) {
  const Json& proposal = At(intent, "payload");
  if (!proposal.is_object() || StrOf(proposal, "member") != device) return Fail("UNAUTHORIZED");
  const std::string move_id = StrOf(proposal, "moveId");
  if (const auto end = HostingEnd(move_id); end && !end->Has("role")) return Fail("MOVE_CANCELLED");
  const std::string phase = Phase(hosting_);
  if (phase == "ready" || (phase == "active" && At(*hosting_, "ready").is_object())) {
    if (IntentOf(intent) != At(*hosting_, "intent")) return Fail("MOVE_IN_PROGRESS");
    Json r = Ok(); r.Set("ready", At(*hosting_, "ready"));
    return r;
  }
  if (phase != "receiving" || StrOf(*hosting_, "moveId") != move_id) return Fail("NOT_FOUND");
  if (StrOf(*hosting_, "member") != device) return Fail("UNAUTHORIZED");
  const Json state = *hosting_;
  HostingExpected expected;
  expected.source = DecodeBase64(StrOf(state, "source"), 65, 65);
  expected.destination = authority.public_key;
  expected.previous = PositionFrom(At(state, "previous"));
  expected.known_membership = Longer(*crypto_, records_, known_membership);
  expected.minimum_head = std::max({head, head_, IntOf(At(At(At(state, "before"), "receipt"), "payload"), "head")});
  VerifyHostingCheckpoint(*crypto_, intent, membership, checkpoint);
  VerifyHostingCopy(*crypto_, intent, membership, checkpoint, VerifiedFiles(*crypto_, blobs_, &staged_));
  const Json ready = ReadyHostingTransfer(*crypto_, intent, authority, membership, expected);
  Json seed = Json::MakeObject();
  seed.Set("membership", membership); seed.Set("snapshot", checkpoint);
  Hub(crypto_).SeedUnchecked(seed, now_ms);  // every check of a seeded Hub, before anything of this one is forgotten
  std::vector<std::string> others;
  if (blobs_) for (const auto& file : blobs_->List()) if (!staged_.count(file.first)) others.push_back(file.first);
  ResetVault();
  SeedUnchecked(seed, now_ms);
  doomed_.insert(doomed_.end(), others.begin(), others.end());  // only the files of the move are the installed Hub's
  for (const auto& entry : staged_) changes_.push_back({kSpace, "file:" + entry.first, std::string(), true});
  staged_.clear();
  Json next = Json::MakeObject();
  next.Set("phase", "ready"); next.Set("intent", IntentOf(intent)); next.Set("ready", ready); next.Set("source", At(state, "source"));
  next.Set("previous", At(state, "previous")); next.Set("before", At(state, "before"));
  if (IntOf(proposal, "index") > 1) MarkHosted();
  SetHosting(std::move(next));
  Json r = Ok(); r.Set("ready", ready);
  return r;
}

Json Hub::HostingOpen(const Json& receipt, const std::string& device, const KeyPair& authority) {
  const std::string move_id = StrOf(At(receipt, "payload"), "moveId");
  if (const auto end = HostingEnd(move_id); end && end->Has("role"))
    return StrOf(*end, "role") == "opened" && receipt == At(*end, "receipt") ? Ok() : Fail("MOVE_IN_PROGRESS");
  if (Phase(hosting_) != "ready" || StrOf(At(At(*hosting_, "intent"), "payload"), "moveId") != move_id) return Fail("NOT_FOUND");
  const Json state = *hosting_;
  if (StrOf(At(At(state, "intent"), "payload"), "member") != device) return Fail("UNAUTHORIZED");
  if (IntentOf(receipt) != At(state, "intent") || At(receipt, "destinationSignature") != At(At(state, "ready"), "destinationSignature"))
    return Fail("MOVE_IN_PROGRESS");
  Json membership = Json::MakeArray();
  for (const Json& r : records_) membership.Push(r);
  HostingExpected expected;
  expected.source = DecodeBase64(StrOf(state, "source"), 65, 65);
  expected.destination = authority.public_key;
  expected.previous = PositionFrom(At(state, "previous"));
  VerifyHostingReceipt(*crypto_, receipt, membership, expected);
  Json end = Json::MakeObject();
  end.Set("role", "opened"); end.Set("receipt", receipt);
  Json next = Json::MakeObject();
  next.Set("phase", "active"); next.Set("intent", At(state, "intent")); next.Set("ready", At(state, "ready")); next.Set("receipt", receipt);
  EndHosting(move_id, end);
  MarkHosted();
  SetHosting(std::move(next));
  return Ok();
}

// An installed copy goes on one of two proofs that this move can never commit: Crescent Cloud's signed refusal of it, or a receipt chain that goes on from the
// position of this move with another move and ends at another Hub.
Json Hub::HostingDiscard(const std::string& move_id, const Json& refusal, const std::string& device, const std::string& vault,
                         const Json& later_receipts, const Json& membership, const KeyPair& authority) {
  const std::string phase = Phase(hosting_);
  const bool installed = phase == "ready";
  const Json current = installed ? At(At(*hosting_, "intent"), "payload") : phase == "receiving" ? *hosting_ : Json();
  if (StrOf(current, "moveId") != move_id) {
    const auto end = HostingEnd(move_id);
    return end && !end->Has("role") ? Ok() : Fail("NOT_FOUND");
  }
  if (StrOf(current, "member") != device) return Fail("UNAUTHORIZED");
  const Json state = *hosting_;
  std::optional<Json> proof;
  if (!refusal.is_null()) {
    VerifyHostingRefusal(*crypto_, refusal, installed ? StrOf(current, "vault") : vault, move_id, "to-personal", DecodeBase64(StrOf(state, "source"), 65, 65));
    proof = refusal;
  } else if (!later_receipts.is_null()) {
    HostingFollowParams params;
    params.receipts = later_receipts;
    params.membership = membership;
    params.pinned = DecodeBase64(StrOf(state, "source"), 65, 65);
    params.previous = PositionFrom(At(state, "previous"));
    params.known_membership = Longer(*crypto_, records_, Json());
    params.minimum_head = head_;
    const HostingFollowed followed = FollowHostingReceipts(*crypto_, params);
    if (StrOf(At(later_receipts.items().front(), "payload"), "moveId") == move_id || followed.hub_key == authority.public_key) return Fail("MOVE_IN_PROGRESS");
    proof = later_receipts.items().back();
  } else if (installed) {
    Invalid("an installed copy is deleted only on proof");
  }
  if (proof) {
    Json end = Json::MakeObject();
    end.Set("direction", "received"); end.Set("proof", *proof);
    EndHosting(move_id, end);
  }
  if (installed) {
    std::vector<std::string> files;
    if (blobs_) for (const auto& file : blobs_->List()) files.push_back(file.first);
    ResetVault();
    doomed_.insert(doomed_.end(), files.begin(), files.end());
  }
  DropStaged();
  const Json& before = At(state, "before");
  SetHosting(before.is_object() ? std::optional<Json>(before) : std::nullopt);
  return Ok();
}

}  // namespace crescent::sync
