// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/hosting_transfer.h"

#include <initializer_list>
#include <utility>
#include <vector>

#include "native/core/sync/envelope.h"
#include "native/core/sync/model.h"

namespace crescent::sync {
namespace {

[[noreturn]] void Invalid(const std::string& message) { throw ProtocolError("BAD_HOSTING_TRANSFER", message); }
bool ExactKeys(const Json& value, std::initializer_list<const char*> keys) {
  if (!value.is_object() || value.members().size() != keys.size()) return false;
  for (const char* key : keys) if (!value.Has(key)) return false;
  return true;
}
const Json& At(const Json& object, const char* key) { static const Json missing; const Json* v = object.Get(key); return v ? *v : missing; }
std::string StrAt(const Json& object, const char* key) { const Json& v = At(object, key); return v.is_string() ? v.as_string() : std::string(); }
int64_t IntAt(const Json& object, const char* key) { const Json& v = At(object, key); return v.is_int() ? v.as_int() : 0; }
bool ValidInt(const Json& v, int64_t min) { return v.is_int() && v.as_int() >= min && v.as_int() <= kMaxSafeInteger; }
bool Hex64(const std::string& s) {
  if (s.size() != 64) return false;
  for (char c : s) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}
bool IsHash64(const Json& v) { return v.is_string() && Hex64(v.as_string()); }
bool Uuid4(const std::string& s) {
  if (s.size() != 36) return false;
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (i == 8 || i == 13 || i == 18 || i == 23) { if (c != '-') return false; continue; }
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return s[14] == '4' && (s[19] == '8' || s[19] == '9' || s[19] == 'a' || s[19] == 'b');
}
bool Direction(const std::string& s) { return s == "to-cloud" || s == "to-personal"; }

Bytes PublicKey(const Crypto& crypto, const Json& text) {
  if (text.is_string()) {
    try {
      Bytes key = DecodeBase64(text.as_string(), 65, 65);
      if (crypto.ValidPublicKey(key)) return key;
    } catch (const ProtocolError&) {}  // untrusted input is refused uniformly
  }
  Invalid("transport public key");
}

Bytes RoleBytes(const Json& payload, const char* role) {
  Bytes out = ToBytes(std::string("crescent/v2/hosting-transfer/") + role);
  out.push_back(0);
  Append(&out, CanonicalJson(payload));
  return out;
}
void VerifyRole(const Crypto& crypto, const Json& payload, const char* role, const Json& proof, const Bytes& key) {
  bool ok = false;
  if (proof.is_string()) {
    try { ok = crypto.Verify(key, RoleBytes(payload, role), DecodeBase64(proof.as_string(), 64, 64)); } catch (const ProtocolError&) {}
  }
  if (!ok) Invalid(std::string(role) + " signature");
}
std::string SignRole(const Crypto& crypto, const Json& payload, const char* role, const KeyPair& key) {
  return Base64(crypto.Sign(key.handle, RoleBytes(payload, role)));
}

Json IntentOf(const Json& record) {
  Json intent = Json::MakeObject();
  intent.Set("payload", At(record, "payload"));
  intent.Set("memberSignature", At(record, "memberSignature"));
  return intent;
}

HostingPins CheckTransfer(const Crypto& crypto, const Json& p) {
  if (!ExactKeys(p, {"v", "type", "vault", "moveId", "index", "prev", "source", "destination", "member", "head", "membershipIndex",
                     "membershipHead", "epoch", "checkpoint", "inventory"}) ||
      !At(p, "v").is_int() || At(p, "v").as_int() != 2 || StrAt(p, "type") != "host.transfer" || !Id22Ok(StrAt(p, "vault")) ||
      !Id22Ok(StrAt(p, "member")) || !Uuid4(StrAt(p, "moveId"))) Invalid("receipt fields");
  for (const char* key : {"index", "head", "membershipIndex", "epoch"}) if (!ValidInt(At(p, key), 1)) Invalid("receipt fields");
  for (const char* key : {"prev", "checkpoint", "membershipHead"}) if (!IsHash64(At(p, key))) Invalid("receipt fields");
  if ((IntAt(p, "index") == 1) != (StrAt(p, "prev") == kZeroHash)) Invalid("receipt previous hash");
  const Json& inventory = At(p, "inventory");
  if (!ExactKeys(inventory, {"hash", "items", "bytes"}) || !IsHash64(At(inventory, "hash")) || !ValidInt(At(inventory, "items"), 0) ||
      !ValidInt(At(inventory, "bytes"), 0)) Invalid("inventory commitment");
  HostingPins pins;
  pins.source = PublicKey(crypto, At(p, "source"));
  pins.destination = PublicKey(crypto, At(p, "destination"));
  if (pins.source == pins.destination) Invalid("the transport pins are identical");
  return pins;
}

// `known` is a prefix of `membership`, which is at least as long (the caller has checked both lengths).
void CheckKnown(const Crypto& crypto, const Json& known, const Json& membership, const char* message) {
  for (size_t i = 0; i < known.items().size(); ++i)
    if (RecordHash(crypto, known.items()[i]) != RecordHash(crypto, membership.items()[i])) Invalid(message);
}

Bytes CheckRefusal(const Crypto& crypto, const Json& p) {
  if (!ExactKeys(p, {"v", "type", "vault", "moveId", "direction", "authority"}) || !At(p, "v").is_int() || At(p, "v").as_int() != 2 ||
      StrAt(p, "type") != "host.refusal" || !Id22Ok(StrAt(p, "vault")) || !Uuid4(StrAt(p, "moveId")) || !Direction(StrAt(p, "direction")))
    Invalid("refusal fields");
  return PublicKey(crypto, At(p, "authority"));
}

// Every field of `descriptor` is the payload's.
void CheckCommits(const Json& committed, const Json& descriptor, const char* message) {
  for (const auto& member : descriptor.members()) if (At(committed, member.first.c_str()) != member.second) Invalid(message);
}

}  // namespace

Bytes HostedClaimBytes(const std::string& account, const std::string& installation, const std::string& vault) {
  Json claim = Json::MakeObject();
  claim.Set("account", account);
  claim.Set("installation", installation);
  claim.Set("vault", vault);
  std::string message = "crescent/v2/hosted-claim";
  message.push_back('\0');
  message += CanonicalJson(claim);
  return ToBytes(message);
}

std::string HostingTransferHash(const Crypto& crypto, const Json& value) { return Hex(crypto.Sha256(ToBytes(CanonicalJson(value)))); }

Json DescribeHostingInventory(const Crypto& crypto, const Json& files) {
  if (!files.is_array()) Invalid("file inventory");
  Bytes preimage = ToBytes("crescent/v2/hosting-inventory");
  preimage.push_back(0);
  std::string last;
  int64_t items = 0, bytes = 0;
  for (const Json& file : files.items()) {
    if (!ExactKeys(file, {"hash", "bytes"}) || !IsHash64(At(file, "hash")) || StrAt(file, "hash") <= last || !ValidInt(At(file, "bytes"), 1) ||
        IntAt(file, "bytes") > kBlobBytes) Invalid("file inventory");
    last = StrAt(file, "hash");
    Append(&preimage, last + ":" + std::to_string(IntAt(file, "bytes")) + "\n");
    ++items;
    bytes += IntAt(file, "bytes");
    if (bytes > kMaxSafeInteger) Invalid("inventory size");
  }
  Json out = Json::MakeObject();
  out.Set("hash", Hex(crypto.Sha256(preimage))); out.Set("items", items); out.Set("bytes", bytes);
  return out;
}

Json DescribeHostingCheckpoint(const Crypto& crypto, const Json& membership, const Json& snapshot) {
  if (!membership.is_array()) Invalid("membership history");
  const Chain chain = VerifyChain(crypto, membership.items());
  CheckSnapshot(snapshot);
  const auto author = chain.members.find(StrAt(snapshot, "device"));
  if (StrAt(snapshot, "vault") != chain.vault || IntAt(snapshot, "membershipIndex") != chain.index || IntAt(snapshot, "keyEpoch") != chain.epoch ||
      author == chain.members.end() || !author->second.active || author->second.role != "member" ||
      !VerifySnapshot(crypto, snapshot, author->second.public_key)) Invalid("invalid checkpoint for the membership tip");
  bool recovery = false;
  for (const auto& entry : chain.members) recovery = recovery || (entry.second.active && entry.second.role == "recovery");
  if (!recovery) Invalid("an active Recovery Kit is required");
  Json out = Json::MakeObject();
  out.Set("vault", chain.vault); out.Set("head", IntAt(snapshot, "upTo")); out.Set("epoch", chain.epoch);
  out.Set("membershipIndex", chain.index); out.Set("membershipHead", chain.head); out.Set("checkpoint", HostingTransferHash(crypto, snapshot));
  return out;
}

Json AuthorizeHostingTransfer(const Crypto& crypto, const HostingIntentFields& f) {
  Json payload = DescribeHostingCheckpoint(crypto, f.membership, f.checkpoint);
  payload.Set("v", 2); payload.Set("type", "host.transfer");
  payload.Set("moveId", f.move_id); payload.Set("index", f.previous.index + 1); payload.Set("prev", f.previous.hash);
  payload.Set("source", Base64(f.source)); payload.Set("destination", Base64(f.destination)); payload.Set("member", f.member);
  payload.Set("inventory", DescribeHostingInventory(crypto, f.files));
  CheckTransfer(crypto, payload);
  Json intent = Json::MakeObject();
  intent.Set("memberSignature", SignRole(crypto, payload, "member", f.member_key));
  intent.Set("payload", std::move(payload));
  return intent;
}

HostingPins VerifyHostingIntent(const Crypto& crypto, const Json& intent, const Json& membership, const HostingExpected& expected) {
  if (!ExactKeys(intent, {"payload", "memberSignature"})) Invalid("intent shape");
  if (!membership.is_array() || !expected.known_membership.is_array()) Invalid("membership history");
  const Json& payload = At(intent, "payload");
  const HostingPins pins = CheckTransfer(crypto, payload);
  if (expected.source != pins.source || expected.destination != pins.destination) Invalid("transport pin mismatch");
  if (IntAt(payload, "index") != expected.previous.index + 1 || StrAt(payload, "prev") != expected.previous.hash ||
      IntAt(payload, "head") < expected.minimum_head) Invalid("receipt rollback or fork");
  const auto& records = membership.items();
  const size_t tip = static_cast<size_t>(IntAt(payload, "membershipIndex"));
  if (tip > records.size() || RecordHash(crypto, records[tip - 1]) != StrAt(payload, "membershipHead") ||
      expected.known_membership.items().size() > tip) Invalid("membership tip does not match");
  CheckKnown(crypto, expected.known_membership, membership, "membership history does not extend the known chain");
  const Chain chain = VerifyChain(crypto, std::vector<Json>(records.begin(), records.begin() + static_cast<std::ptrdiff_t>(tip)));
  if (chain.vault != StrAt(payload, "vault") || chain.epoch != IntAt(payload, "epoch")) Invalid("membership identity");
  const auto member = chain.members.find(StrAt(payload, "member"));
  if (member == chain.members.end() || !member->second.active || member->second.role != "member") Invalid("consent requires an active ordinary member");
  VerifyRole(crypto, payload, "member", At(intent, "memberSignature"), member->second.public_key);
  return pins;
}

HostingPins VerifyHostingOffer(const Crypto& crypto, const Json& offer, const Json& membership, const HostingExpected& expected) {
  if (!ExactKeys(offer, {"payload", "memberSignature", "sourceSignature"})) Invalid("offer shape");
  const HostingPins pins = VerifyHostingIntent(crypto, IntentOf(offer), membership, expected);
  VerifyRole(crypto, At(offer, "payload"), "source", At(offer, "sourceSignature"), pins.source);
  return pins;
}

Json OfferHostingTransfer(const Crypto& crypto, const Json& intent, const KeyPair& source_key, const Json& membership, HostingExpected expected) {
  expected.source = source_key.public_key;
  VerifyHostingIntent(crypto, intent, membership, expected);
  Json offer = intent;
  offer.Set("sourceSignature", SignRole(crypto, At(intent, "payload"), "source", source_key));
  return offer;
}

Json AcceptHostingTransfer(const Crypto& crypto, const Json& offer, const KeyPair& destination_key, const Json& membership, HostingExpected expected) {
  expected.destination = destination_key.public_key;
  VerifyHostingOffer(crypto, offer, membership, expected);
  Json receipt = offer;
  receipt.Set("destinationSignature", SignRole(crypto, At(offer, "payload"), "destination", destination_key));
  return receipt;
}

HostingAccepted VerifyHostingReceipt(const Crypto& crypto, const Json& receipt, const Json& membership, const HostingExpected& expected) {
  if (!ExactKeys(receipt, {"payload", "memberSignature", "sourceSignature", "destinationSignature"})) Invalid("receipt shape");
  Json offer = receipt;
  offer.Erase("destinationSignature");
  const HostingPins pins = VerifyHostingOffer(crypto, offer, membership, expected);
  VerifyRole(crypto, At(receipt, "payload"), "destination", At(receipt, "destinationSignature"), pins.destination);
  HostingAccepted out;
  out.index = IntAt(At(receipt, "payload"), "index");
  out.hash = HostingTransferHash(crypto, receipt);
  out.source = pins.source; out.destination = pins.destination;
  return out;
}

HostingAccepted VerifyHostingReceiptAuthorities(const Crypto& crypto, const Json& receipt) {
  if (!ExactKeys(receipt, {"payload", "memberSignature", "sourceSignature", "destinationSignature"})) Invalid("receipt shape");
  const Json& payload = At(receipt, "payload");
  const HostingPins pins = CheckTransfer(crypto, payload);
  if (!At(receipt, "memberSignature").is_string()) Invalid("member signature encoding");
  VerifyRole(crypto, payload, "source", At(receipt, "sourceSignature"), pins.source);
  VerifyRole(crypto, payload, "destination", At(receipt, "destinationSignature"), pins.destination);
  HostingAccepted out;
  out.index = IntAt(payload, "index");
  out.hash = HostingTransferHash(crypto, receipt);
  out.source = pins.source; out.destination = pins.destination;
  return out;
}

Json ReadyHostingTransfer(const Crypto& crypto, const Json& intent, const KeyPair& destination_key, const Json& membership, HostingExpected expected) {
  expected.destination = destination_key.public_key;
  Json ready = IntentOf(intent);
  VerifyHostingIntent(crypto, ready, membership, expected);
  ready.Set("destinationSignature", SignRole(crypto, At(intent, "payload"), "destination", destination_key));
  return ready;
}

HostingPins VerifyHostingReady(const Crypto& crypto, const Json& ready, const Json& membership, const HostingExpected& expected) {
  if (!ExactKeys(ready, {"payload", "memberSignature", "destinationSignature"})) Invalid("ready shape");
  const HostingPins pins = VerifyHostingIntent(crypto, IntentOf(ready), membership, expected);
  VerifyRole(crypto, At(ready, "payload"), "destination", At(ready, "destinationSignature"), pins.destination);
  return pins;
}

Json SwitchHostingTransfer(const Crypto& crypto, const Json& ready, const KeyPair& source_key, const Json& membership, HostingExpected expected) {
  expected.source = source_key.public_key;
  const HostingPins pins = VerifyHostingReady(crypto, ready, membership, expected);
  Json receipt = IntentOf(ready);
  receipt.Set("sourceSignature", SignRole(crypto, At(ready, "payload"), "source", source_key));
  receipt.Set("destinationSignature", At(ready, "destinationSignature"));
  expected.destination = pins.destination;
  VerifyHostingReceipt(crypto, receipt, membership, expected);
  return receipt;
}

Json RefuseHostingTransfer(const Crypto& crypto, const std::string& vault, const std::string& move_id, const std::string& direction, const KeyPair& authority_key) {
  Json payload = Json::MakeObject();
  payload.Set("v", 2); payload.Set("type", "host.refusal"); payload.Set("vault", vault); payload.Set("moveId", move_id);
  payload.Set("direction", direction); payload.Set("authority", Base64(authority_key.public_key));
  CheckRefusal(crypto, payload);
  Json refusal = Json::MakeObject();
  refusal.Set("signature", SignRole(crypto, payload, "refusal", authority_key));
  refusal.Set("payload", std::move(payload));
  return refusal;
}

Json VerifyHostingRefusal(const Crypto& crypto, const Json& refusal, const std::string& vault, const std::string& move_id, const std::string& direction, const Bytes& authority) {
  if (!ExactKeys(refusal, {"payload", "signature"})) Invalid("refusal shape");
  const Json& payload = At(refusal, "payload");
  const Bytes key = CheckRefusal(crypto, payload);
  if (StrAt(payload, "vault") != vault || StrAt(payload, "moveId") != move_id || StrAt(payload, "direction") != direction || authority != key)
    Invalid("refusal names another move or authority");
  VerifyRole(crypto, payload, "refusal", At(refusal, "signature"), key);
  return payload;
}

HostingFollowed FollowHostingReceipts(const Crypto& crypto, const HostingFollowParams& p) {
  if (!p.receipts.is_array() || p.receipts.items().empty() || p.receipts.items().size() > kMaxFollowedReceipts || !p.membership.is_array() ||
      !p.known_membership.is_array() || p.from_head < 0 || p.from_head > kMaxSafeInteger) Invalid("receipt history");
  Bytes source = p.pinned;
  int64_t head = p.from_head;
  HostingPosition accepted = p.previous;
  for (const Json& receipt : p.receipts.items()) {
    HostingExpected expected;
    expected.source = source;
    expected.destination = CheckTransfer(crypto, At(receipt, "payload")).destination;
    expected.previous = accepted;
    expected.minimum_head = head;
    const HostingAccepted next = VerifyHostingReceipt(crypto, receipt, p.membership, expected);
    accepted.index = next.index; accepted.hash = next.hash;
    source = next.destination;
    head = IntAt(At(receipt, "payload"), "head");
  }
  const Json& final_payload = At(p.receipts.items().back(), "payload");
  if (head < p.minimum_head || p.known_membership.items().size() > static_cast<size_t>(IntAt(final_payload, "membershipIndex")))
    Invalid("receipt rolls back the known vault");
  CheckKnown(crypto, p.known_membership, p.membership, "receipt rolls back the known vault");
  HostingFollowed out;
  out.index = accepted.index; out.hash = accepted.hash; out.hub_key = source; out.head = head;
  return out;
}

HostingPin FollowHostingPin(const Crypto& crypto, const HostingPinParams& p) {
  if (!p.receipts.is_array() || p.receipts.items().size() > kMaxHostingHistory || !p.membership.is_array()) Invalid("receipt history");
  const std::vector<Json>& all = p.receipts.items();
  HostingPin out;
  if (all.empty()) return out;
  const std::string pinned = Base64(p.pinned);
  // The vault may be where this device looks already (it left and came back unseen): nothing to change. What this device learned there since is newer than any receipt.
  if (StrAt(At(all.back(), "payload"), "destination") == pinned) return out;
  std::vector<size_t> starts;  // where the part this device has not seen can begin
  if (p.position) {
    size_t i = 0;
    for (; i < all.size() && IntAt(At(all[i], "payload"), "index") <= p.position->index; ++i)
      if (IntAt(At(all[i], "payload"), "index") == p.position->index && HostingTransferHash(crypto, all[i]) != p.position->hash) Invalid("receipt history forks");
    if (i == all.size()) return out;
    starts.push_back(i);
  } else {
    // The pinned key may have handed the vault over more than once; an old handover is refused by what this device knows.
    for (size_t i = 0; i < all.size(); ++i) if (StrAt(At(all[i], "payload"), "source") == pinned) starts.push_back(i);
    if (starts.empty()) Invalid("no receipt leaves the Hub this device follows");
  }
  for (size_t k = 0; k < starts.size(); ++k) {
    try {
      const Json& first = At(all[starts[k]], "payload");
      HostingPosition previous = p.position ? *p.position : HostingPosition{IntAt(first, "index") - 1, StrAt(first, "prev")};
      if (previous.index < 0 || (previous.index == 0) != (previous.hash == kZeroHash)) Invalid("receipt history");
      Bytes source = p.pinned;
      int64_t head = 0;
      for (size_t at = starts[k]; at < all.size(); at += kMaxFollowedReceipts) {
        const bool last = all.size() - at <= kMaxFollowedReceipts;
        HostingFollowParams batch;
        batch.receipts = Json::MakeArray();
        for (size_t i = at; i < all.size() && i < at + kMaxFollowedReceipts; ++i) batch.receipts.Push(all[i]);
        batch.membership = p.membership;
        batch.pinned = source;
        batch.previous = previous;
        batch.from_head = head;
        if (last) { batch.known_membership = p.known_membership; batch.minimum_head = p.minimum_head; }
        out.followed = FollowHostingReceipts(crypto, batch);
        previous = {out.followed.index, out.followed.hash};
        source = out.followed.hub_key;
        head = out.followed.head;
      }
      break;
    } catch (const ProtocolError& e) {
      if (e.code() == "CRYPTO" || k + 1 == starts.size()) throw;
    }
  }
  const Json& last = At(all.back(), "payload");
  const std::string member = StrAt(last, "member");
  // The member of a move is the computer's own key: the move left it (an upload) or arrived at it (a move home).
  if (DeviceIdOf(crypto, DecodeBase64(StrAt(last, "source"), 65, 65)) == member) out.to_cloud = true;
  else if (DeviceIdOf(crypto, DecodeBase64(StrAt(last, "destination"), 65, 65)) != member) Invalid("a receipt between neither end and its member");
  out.moved = true;
  return out;
}

Json VerifyHostingCheckpoint(const Crypto& crypto, const Json& offer, const Json& membership, const Json& snapshot) {
  const Json& payload = At(offer, "payload");
  CheckTransfer(crypto, payload);
  Json descriptor = DescribeHostingCheckpoint(crypto, membership, snapshot);
  CheckCommits(payload, descriptor, "checkpoint diverges from the frozen head");
  return descriptor;
}

Json VerifyHostingCopy(const Crypto& crypto, const Json& offer, const Json& membership, const Json& snapshot, const Json& files) {
  VerifyHostingCheckpoint(crypto, offer, membership, snapshot);
  Json inventory = DescribeHostingInventory(crypto, files);
  CheckCommits(At(At(offer, "payload"), "inventory"), inventory, "inventory is incomplete or divergent");
  return inventory;
}

}  // namespace crescent::sync
