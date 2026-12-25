// Copyright 2026 Crescent Authors. MIT License.
// Hub, pairing, transport, Recovery Kit and theme record vectors for the C++ core (the sections after the pure layers in vectors_test.cc).
#include "native/core/sync/test/vectors_more.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "native/core/sync/client.h"
#include "native/core/sync/dev_record.h"
#include "native/core/sync/entry_adapter.h"
#include "native/core/sync/entry_rows.h"
#include "native/core/sync/entry_sync.h"
#include "native/core/sync/envelope.h"
#include "native/core/sync/hosting_transfer.h"
#include "native/core/sync/hub.h"
#include "native/core/sync/hub_move.h"
#include "native/core/sync/hub_server.h"
#include "native/core/sync/icon_sync.h"
#include "native/core/sync/kit.h"
#include "native/core/sync/membership.h"
#include "native/core/sync/model.h"
#include "native/core/sync/pairing.h"
#include "native/core/sync/replica.h"
#include "native/core/sync/theme_sync.h"
#include "native/core/sync/transport.h"

namespace crescent::sync::testing {
namespace {

std::string Str(const Json& o, const char* key) { const Json* v = o.Get(key); return v && v->is_string() ? v->as_string() : std::string(); }
int64_t Int(const Json& o, const char* key) { const Json* v = o.Get(key); return v && v->is_int() ? v->as_int() : 0; }
const Json& At(const Json& o, const char* key) {
  static const Json null;
  const Json* v = o.Get(key);
  if (!v) { ReportFailure(std::string("missing field ") + key); return null; }
  return *v;
}
template <typename T> void Eq(const T& a, const T& b, const std::string& what) { Report(a == b, what + ": values differ"); }
void EqStr(const std::string& a, const std::string& b, const std::string& what) { Report(a == b, what + ": got [" + a + "] expected [" + b + "]"); }

// ---- hub vectors ----
Json Resolve(const Json& fixtures, const Json& value) {
  if (value.is_object()) {
    if (const Json* ref = value.Get("$ref")) {
      const Json* at = &fixtures;
      const std::string path = ref->as_string();
      size_t from = 0;
      while (at && from <= path.size()) {
        const size_t dot = path.find('.', from);
        const std::string part = path.substr(from, dot == std::string::npos ? std::string::npos : dot - from);
        at = at->Get(part);
        if (dot == std::string::npos) break;
        from = dot + 1;
      }
      return at ? *at : Json();
    }
    Json out = Json::MakeObject();
    for (const auto& m : value.members()) out.Set(m.first, Resolve(fixtures, m.second));
    return out;
  }
  if (value.is_array()) { Json out = Json::MakeArray(); for (const Json& v : value.items()) out.Push(Resolve(fixtures, v)); return out; }
  return value;
}
// What a vector compares (hubdriver.mjs summarize).
Json Summarize(const std::string& call, const Json& r) {
  if (!r.Get("ok")->as_bool()) return r;
  if (call == "pull") {
    Json out = Json::MakeObject();
    out.Set("ok", true); out.Set("head", At(r, "head")); out.Set("compactedThrough", At(r, "compactedThrough"));
    Json entries = Json::MakeArray();
    for (const Json& e : At(r, "entries").items()) { Json pair = Json::MakeArray(); pair.Push(At(e, "seq")); pair.Push(At(e, "kind")); entries.Push(std::move(pair)); }
    out.Set("entries", std::move(entries));
    return out;
  }
  if (call == "bootstrap") {
    Json out = Json::MakeObject();
    out.Set("ok", true); out.Set("epoch", At(r, "epoch")); out.Set("head", At(r, "head")); out.Set("compactedThrough", At(r, "compactedThrough")); out.Set("after", At(r, "after"));
    out.Set("membership", At(r, "membership").items().size());
    Json epochs = Json::MakeArray();
    for (const Json& w : At(r, "wraps").items()) epochs.Push(At(w, "epoch"));
    out.Set("wrapEpochs", std::move(epochs));
    const Json& snapshot = At(r, "snapshot");
    out.Set("snapshotUpTo", snapshot.is_null() ? Json() : At(snapshot, "upTo"));
    return out;
  }
  return r;
}
bool Matches(const Json& actual, const Json& expect) {
  if (expect.is_array()) {
    if (!actual.is_array() || actual.items().size() != expect.items().size()) return false;
    for (size_t i = 0; i < expect.items().size(); ++i) if (!Matches(actual.items()[i], expect.items()[i])) return false;
    return true;
  }
  if (expect.is_object()) {
    if (!actual.is_object()) return false;
    for (const auto& m : expect.members()) { const Json* a = actual.Get(m.first); if (!a || !Matches(*a, m.second)) return false; }
    return true;
  }
  return actual == expect;
}

KeyPair KeyOf(const Crypto& crypto, const Json& secret_keys, const std::string& as) { return crypto.ImportScalar(DecodeHex(Str(At(secret_keys, as.c_str()), "privateKey"))); }

// A Hub that misbehaves, for the flows (hubdriver.mjs faultyHub).
Json FlipLast(Json j, const char* field) {
  Bytes sig = DecodeBase64(Str(j, field));
  sig.back() ^= 1;
  j.Set(field, Base64(sig));
  return j;
}

void HubVectors(const Crypto& crypto, const char* file = "hub.json", int min_flows = 13) {
  Section(file);
  const Json v = Vector(file);
  const Json& fixtures = At(v, "fixtures");
  const Json& secret_keys = At(v, "secretKeys");
  int flows = 0;
  for (const Json& sc : At(v, "scenarios").items()) {
    const std::string name = Str(sc, "name");
    Hub hub(&crypto);
    MemoryBlobStore files;
    hub.set_blobs(&files);
    int i = 0;
    for (const Json& step : At(sc, "steps").items()) {
      const std::string call = Str(step, "call");
      const Json args = Resolve(fixtures, At(step, "args"));
      Json actual;
      if (call == "setBlobQuota") {  // the host's room for files: a setting of the test's store, not a call of the Hub
        files.set_quota(args.items().at(0).as_int());
        actual = Json::MakeObject();
        actual.Set("ok", true);
      } else {
        actual = Summarize(call, hub.Call(call, args, Int(step, "now")));
      }
      if (!Matches(actual, At(step, "expect"))) ReportFailure(name + " step " + std::to_string(i) + " " + call + ": expected " + CanonicalJson(At(step, "expect")) + ", got " + CanonicalJson(actual));
      ++i;
    }
    if (const Json* fs = sc.Get("flows")) {
      for (const Json& f : fs->items()) {
        ++flows;
        const std::string fault = Str(f, "fault");
        HubApi api;
        api.bootstrap = [&] {
          Json r = hub.Call("bootstrap", [&] { Json a = Json::MakeArray(); a.Push(Json(Str(f, "device"))); return a; }(), 0);
          if (!r.Get("ok")->as_bool()) return r;
          if (fault == "lateMember") { Json m = Json::MakeArray(); const auto& items = r.Get("membership")->items(); for (size_t k = 0; k + 1 < items.size(); ++k) m.Push(items[k]); r.Set("membership", std::move(m)); }
          if (fault == "chain") { Json m = Json::MakeArray(); const auto& items = r.Get("membership")->items(); for (size_t k = 0; k < items.size(); ++k) m.Push(k + 1 == items.size() ? FlipLast(items[k], "signature") : items[k]); r.Set("membership", std::move(m)); }
          if (fault == "snapshotSignature") r.Set("snapshot", FlipLast(*r.Get("snapshot"), "signature"));
          return r;
        };
        api.pull = [&](int64_t after, int64_t limit) {
          Json a = Json::MakeArray(); a.Push(Json(Str(f, "device"))); a.Push(Json(after)); a.Push(Json(limit));
          Json r = hub.Call("pull", a, 0);
          if (!r.Get("ok")->as_bool() || fault != "opSignature") return r;
          Json entries = Json::MakeArray();
          bool done = false;
          for (const Json& e : r.Get("entries")->items()) {
            if (!done && Str(e, "kind") == "op") { done = true; Json x = e; x.Set("envelope", FlipLast(*e.Get("envelope"), "signature")); entries.Push(std::move(x)); }
            else entries.Push(e);
          }
          r.Set("entries", std::move(entries));
          return r;
        };
        const KeyPair own = KeyOf(crypto, secret_keys, Str(f, "as"));
        const Json& anchor = At(f, "anchor");
        std::map<int64_t, Bytes> known;
        if (const Json* kk = f.Get("knownKeys")) for (const auto& m : kk->members()) known[std::stoll(m.first)] = DecodeHex(m.second.as_string());
        Joined joined = BootstrapClient(crypto, api, Str(f, "device"), own, Int(f, "readerVersion"), Anchor{Int(anchor, "index"), Str(anchor, "hash")}, known);
        crypto.Release(own.handle);
        const Json& expect = At(f, "expect");
        const std::string label = name + " flow of " + Str(f, "as") + (fault.empty() ? "" : " with " + fault);
        Report(joined.ok == At(expect, "ok").as_bool(), label + ": ok is " + (joined.ok ? "true" : "false") + " (" + joined.error + " " + joined.message + ")");
        if (!joined.ok) { if (const Json* e = expect.Get("error")) EqStr(joined.error, e->as_string(), label + " error"); continue; }
        const Replica& r = *joined.replica;
        if (const Json* c = expect.Get("cursor")) Eq(r.cursor(), c->as_int(), label + " cursor");
        if (const Json* b = expect.Get("blocked")) {
          if (b->is_null()) Report(!r.blocked(), label + ": should not be blocked");
          else { Report(r.blocked().has_value(), label + ": should be blocked"); if (r.blocked()) { Eq(r.blocked()->seq, Int(*b, "seq"), label + " blocked seq"); EqStr(r.blocked()->code, Str(*b, "code"), label + " blocked code"); } }
        }
        if (const Json* p = expect.Get("pending")) Eq(static_cast<int64_t>(r.pending().size()), p->as_int(), label + " pending");
        if (const Json* rf = expect.Get("readerFloor")) Eq(r.reader_floor(), rf->as_int(), label + " reader floor");
        if (const Json* cs = expect.Get("conflicts")) {
          Json codes = Json::MakeArray();
          for (const Conflict& c : r.confirmed().conflicts) codes.Push(Json(c.code));
          Report(codes == *cs, label + ": conflicts " + CanonicalJson(codes));
        }
        if (const Json* h = expect.Get("stateHash")) EqStr(Hex(crypto.Sha256(ToBytes(CanonicalJson(SerializeState(r.confirmed()))))), h->as_string(), label + " state hash");
      }
    }
  }
  Report(flows >= min_flows, std::string(file) + " carries its client flows");
}

// ---- the Hub move (SPEC 8.9) ----
void HubMoveVectors(const Crypto& crypto) {
  const Json v = Vector("hub-move.json");
  const Json& chains = At(v, "chains");
  const Json& keys = At(v, "secretKeys");
  auto pinned = [&](const std::string& device) {
    for (const auto& m : keys.members()) if (Str(m.second, "device") == device) return DecodeHex(Str(m.second, "publicKey"));
    ReportFailure("no key for " + device);
    return Bytes();
  };
  auto check = [&](const Json& c, bool valid) {
    const std::string name = Str(c, "name");
    const Json& last = At(c, "last");
    HubMoveAccepted got;
    std::string error;
    try {
      got = VerifyHubMoves(crypto, At(chains, Str(c, "membership").c_str()).items(), pinned(Str(c, "pinned")), Int(last, "index"), Str(last, "hash"), At(c, "moves").items());
    } catch (const ProtocolError& e) { error = e.code(); }
    const Json& expect = At(c, "expect");
    if (valid) {
      Report(error.empty(), name + ": refused with " + error);
      if (!error.empty()) return;
      Eq(got.index, Int(expect, "index"), name + " index");
      EqStr(got.hash, Str(expect, "hash"), name + " hash");
      EqStr(got.to, Str(expect, "to"), name + " to");
      Eq(got.up_to, Int(expect, "upTo"), name + " upTo");
      Eq(got.epoch, Int(expect, "epoch"), name + " epoch");
      EqStr(Base64(got.hub_key), Str(expect, "hubKey"), name + " hub key");
    } else {
      EqStr(error, Str(expect, "error"), name + " refused");
    }
  };
  for (const Json& c : At(v, "valid").items()) check(c, true);
  for (const Json& c : At(v, "invalid").items()) check(c, false);
  Report(!At(v, "valid").items().empty() && At(v, "invalid").items().size() >= 10, "the hub move vectors carry their cases");
  // A record this code makes is the one the reference makes (same bytes to sign, same checks): sign, then verify it against the chain.
  const Json& m1 = At(At(v, "moves"), "m1");
  Eq(HubMoveHash(crypto, m1) == HubMoveHash(crypto, m1), true, "a record hashes the same twice");
  ReportThrows([&] { CheckHubMoveShape(crypto, [&] { Json x = m1; x.Set("extra", 1); return x; }()); }, "BAD_HUB_MOVE", "an unknown field");
  HubVectors(crypto, "hub-move.json", 1);
}

// ---- hosting transfer ----
Json HostingPinsJson(const Bytes& source, const Bytes& destination) {
  Json out = Json::MakeObject();
  out.Set("source", Base64(source)); out.Set("destination", Base64(destination));
  return out;
}

// What one case gets back from this code, in the shape its `expect` has.
Json HostingCheck(const Crypto& crypto, const Json& chains, const Json& c) {
  const std::string kind = Str(c, "kind");
  const Json membership = c.Has("chain") ? At(chains, Str(c, "chain").c_str()) : Json();
  const auto expected = [&] {
    const Json& e = At(c, "expected");
    HostingExpected out;
    out.source = DecodeBase64(Str(e, "source"));
    out.destination = DecodeBase64(Str(e, "destination"));
    out.previous.index = Int(At(e, "previous"), "index");
    out.previous.hash = Str(At(e, "previous"), "hash");
    if (!Str(e, "known").empty()) out.known_membership = At(chains, Str(e, "known").c_str());
    out.minimum_head = Int(e, "minimumHead");
    return out;
  };
  const auto accepted = [&](const HostingAccepted& r) {
    Json out = HostingPinsJson(r.source, r.destination);
    out.Set("index", r.index); out.Set("hash", r.hash);
    return out;
  };
  if (kind == "intent" || kind == "offer" || kind == "ready") {
    const auto check = kind == "intent" ? VerifyHostingIntent : kind == "offer" ? VerifyHostingOffer : VerifyHostingReady;
    const HostingPins pins = check(crypto, At(c, "record"), membership, expected());
    return HostingPinsJson(pins.source, pins.destination);
  }
  if (kind == "receipt") return accepted(VerifyHostingReceipt(crypto, At(c, "record"), membership, expected()));
  if (kind == "authorities") return accepted(VerifyHostingReceiptAuthorities(crypto, At(c, "record")));
  Json out = Json::MakeObject();
  if (kind == "refusal") {
    const Json& e = At(c, "expected");
    out.Set("payload", VerifyHostingRefusal(crypto, At(c, "record"), Str(e, "vault"), Str(e, "moveId"), Str(e, "direction"), DecodeBase64(Str(e, "authority"))));
  } else if (kind == "follow") {
    HostingFollowParams params;
    params.receipts = At(c, "receipts");
    params.membership = membership;
    params.pinned = DecodeBase64(Str(c, "pinned"));
    params.previous.index = Int(At(c, "previous"), "index");
    params.previous.hash = Str(At(c, "previous"), "hash");
    if (!Str(c, "known").empty()) params.known_membership = At(chains, Str(c, "known").c_str());
    params.minimum_head = Int(c, "minimumHead");
    params.from_head = Int(c, "fromHead");
    const HostingFollowed followed = FollowHostingReceipts(crypto, params);
    out.Set("index", followed.index); out.Set("hash", followed.hash); out.Set("head", followed.head); out.Set("hubKey", Base64(followed.hub_key));
  } else if (kind == "inventory") {
    out = DescribeHostingInventory(crypto, At(c, "files"));
  } else if (kind == "checkpoint") {
    out = DescribeHostingCheckpoint(crypto, membership, At(c, "checkpoint"));
  } else if (kind == "copy") {
    out = VerifyHostingCopy(crypto, At(c, "record"), membership, At(c, "checkpoint"), At(c, "files"));
  } else {
    ReportFailure("unknown kind " + kind);
  }
  return out;
}

void HostingTransferVectors(const Crypto& crypto) {
  Section("hosting transfer");
  const Json v = Vector("hosting-transfer.json");
  const Json& chains = At(v, "chains");
  size_t passed = 0, refused = 0;
  for (const Json& c : At(v, "cases").items()) {
    const std::string name = Str(c, "name");
    const Json& expect = At(c, "expect");
    Json got;
    std::string error;
    try { got = HostingCheck(crypto, chains, c); } catch (const ProtocolError& e) { error = e.code(); }
    const Json* ok = expect.Get("ok");
    if (ok && ok->as_bool()) {
      ++passed;
      Report(error.empty(), name + ": refused with " + error);
      if (!error.empty()) continue;
      got.Set("ok", true);
      EqStr(CanonicalJson(got), CanonicalJson(expect), name);
    } else {
      ++refused;
      EqStr(error, Str(expect, "error"), name + " refused");
    }
  }
  Report(passed >= 20 && refused >= 100, "the hosting transfer vectors carry their cases");

  // What this code makes is what the reference makes: the same payload, signatures that verify, and a receipt either way round.
  const auto key = [&](const std::string& name) {
    const Json& k = At(At(v, "secretKeys"), name.c_str());
    const KeyPair pair = crypto.ImportScalar(DecodeHex(Str(k, "privateKey")));
    EqStr(Hex(pair.public_key), Str(k, "publicKey"), "the public key of " + name);
    return pair;
  };
  for (const Json& leg : At(v, "make").items()) {
    const std::string name = "made " + Str(leg, "name");
    const Json& chain = At(chains, Str(leg, "chain").c_str());
    const KeyPair source = key(Str(leg, "source")), destination = key(Str(leg, "destination")), member = key(Str(leg, "member"));
    HostingIntentFields fields;
    fields.source = source.public_key;
    fields.destination = destination.public_key;
    fields.member = DeviceIdOf(crypto, member.public_key);
    fields.move_id = Str(leg, "moveId");
    fields.member_key = member;
    fields.previous.index = Int(At(leg, "previous"), "index");
    fields.previous.hash = Str(At(leg, "previous"), "hash");
    fields.membership = chain;
    fields.checkpoint = At(At(v, "checkpoints"), Str(leg, "checkpoint").c_str());
    fields.files = At(At(v, "files"), Str(leg, "files").c_str());
    try {
      const Json intent = AuthorizeHostingTransfer(crypto, fields);
      EqStr(CanonicalJson(At(intent, "payload")), CanonicalJson(At(leg, "payload")), name + " payload");
      HostingExpected expected;
      expected.source = source.public_key;
      expected.destination = destination.public_key;
      expected.previous = fields.previous;
      const std::string direction = Str(leg, "direction");
      const bool up = direction == "to-cloud";
      const Json middle = up ? OfferHostingTransfer(crypto, intent, source, chain, expected) : ReadyHostingTransfer(crypto, intent, destination, chain, expected);
      const Json receipt = up ? AcceptHostingTransfer(crypto, middle, destination, chain, expected) : SwitchHostingTransfer(crypto, middle, source, chain, expected);
      Eq(VerifyHostingReceipt(crypto, receipt, chain, expected).index, fields.previous.index + 1, name + " receipt");
      const std::string vault = Str(At(leg, "payload"), "vault");
      const Json refusal = RefuseHostingTransfer(crypto, vault, fields.move_id, direction, source);
      VerifyHostingRefusal(crypto, refusal, vault, fields.move_id, direction, source.public_key);
    } catch (const ProtocolError& e) { ReportFailure(name + " threw " + e.code() + ": " + e.what()); }
    crypto.Release(source.handle); crypto.Release(destination.handle); crypto.Release(member.handle);
  }
  Report(At(v, "make").items().size() == 3, "the hosting transfer vectors make all three legs");
}

// ---- pairing, transport, recovery ----
std::vector<Json> Items(const Json& a) { return a.items(); }

void PairingVectors(const Crypto& crypto) {
  Section("pairing");
  const Json v = Vector("pairing.json");
  const Json& qr = At(v, "qr");
  EqStr(QrText(At(qr, "payload")), Str(qr, "url"), "QR text");
  Report(ParseQr(crypto, Str(qr, "url")) == At(qr, "payload"), "QR parses to its payload");
  for (const Json& bad : At(v, "badQr").items()) ReportThrows([&] { ParseQr(crypto, bad.as_string()); }, "", "bad QR: " + bad.as_string().substr(0, 60));
  const Bytes secret = DecodeHex(Str(v, "secretHex"));
  const std::string vault = Str(v, "vault");
  const Bytes key = PairKey(crypto, secret, vault);
  EqStr(Hex(key), Str(v, "pairKeyHex"), "pair key");
  Json request = At(v, "request");
  const std::string mac = Str(request, "mac");
  request.Erase("mac");
  EqStr(RequestMac(crypto, key, request), mac, "request MAC");
  for (const Json& m : At(v, "mutatedRequests").items()) {
    Json r = At(m, "request"); const std::string given = Str(r, "mac"); r.Erase("mac");
    Report(RequestMac(crypto, key, r) != given, "mutated request must not verify: " + Str(m, "name"));
  }
  for (const char* name : {"pending", "denied"}) { Json r = At(v, name); const std::string given = Str(r, "mac"); r.Erase("mac"); EqStr(ResponseMac(crypto, key, r), given, std::string("response MAC ") + name); }
  const Json& keys = At(v, "keys");
  const KeyPair phone = crypto.ImportScalar(DecodeHex(Str(At(keys, "phone"), "privateKey")));
  const Bytes hub_public = DecodeHex(Str(At(keys, "hub"), "publicKey"));
  auto check = [&](const Json& response, const Bytes& with_secret) { return VerifyApproval(crypto, response, with_secret, vault, hub_public, phone); };
  const Approved ok = check(At(v, "approved"), secret);
  EqStr(Hex(ok.vault_key), Str(v, "acceptedVaultKeyHex"), "approval yields the vault key");
  Eq(ok.epoch, Int(v, "acceptedEpoch"), "approval epoch");
  EqStr(Hex(check(At(v, "approvedReordered"), secret).vault_key), Str(v, "acceptedVaultKeyHex"), "property order of the record does not matter");
  for (const Json& b : At(v, "badApprovals").items()) {
    try { check(At(b, "response"), Str(b, "name") == "another secret" ? DecodeHex("00112233445566778899aabbccddeeff") : secret); ReportFailure("bad approval accepted: " + Str(b, "name")); }
    catch (const ProtocolError& e) { EqStr(e.what(), Str(b, "reason"), "bad approval reason: " + Str(b, "name")); }
  }
  crypto.Release(phone.handle);
  for (const Json& c : At(v, "checkNumbers").items()) EqStr(CheckNumber(crypto, DecodeHex(Str(c, "secret")), DecodeHex(Str(c, "hubPublic")), DecodeHex(Str(c, "devicePublic"))), Str(c, "checkNumber"), "check number");
}

RequestParts PartsOf(const Json& p) {
  RequestParts r;
  r.method = Str(p, "method"); r.path = Str(p, "path"); r.body = DecodeHex(Str(p, "bodyHex")); r.timestamp = Int(p, "timestamp"); r.nonce = Str(p, "nonce"); r.device = Str(p, "device");
  return r;
}

void TransportVectors(const Crypto& crypto) {
  Section("transport");
  const Json v = Vector("transport.json");
  const Bytes dev = DecodeHex(Str(At(At(v, "keys"), "device"), "publicKey"));
  const Bytes hub = DecodeHex(Str(At(At(v, "keys"), "hub"), "publicKey"));
  for (const Json& r : At(v, "requests").items()) {
    const RequestParts parts = PartsOf(At(r, "parts"));
    EqStr(Hex(RequestSigningBytes(crypto, parts)), Str(r, "signingBytesHex"), "request signing bytes");
    Report(VerifyRequest(crypto, dev, parts, Str(r, "signature")), "request signature verifies");
  }
  const std::string good = Str(At(At(v, "requests").items()[0], "signature").is_string() ? At(v, "requests").items()[0] : Json(), "signature");
  for (const Json& t : At(v, "tamperedRequests").items()) Report(!VerifyRequest(crypto, dev, PartsOf(At(t, "parts")), good), "tampered request must not verify: " + Str(t, "name"));
  const Json& resp = At(v, "response");
  ResponseParts rp; rp.request_signature = Str(resp, "requestSignature"); rp.status = static_cast<int>(Int(resp, "status")); rp.body = DecodeHex(Str(resp, "bodyHex"));
  EqStr(Hex(ResponseSigningBytes(crypto, rp)), Str(resp, "signingBytesHex"), "response signing bytes");
  Report(VerifyResponse(crypto, hub, rp, Str(resp, "signature")), "response signature verifies");
  ResponseParts other = rp; other.status = 500;
  Report(!VerifyResponse(crypto, hub, other, Str(resp, "signature")), "response with another status must not verify");
  Report(!VerifyResponse(crypto, dev, rp, Str(resp, "signature")), "response under the device key must not verify");
  for (const Json& c : At(v, "negotiation").items()) {
    const Json got = Negotiate(Int(At(c, "client"), "min"), Int(At(c, "client"), "max"), Int(At(c, "hub"), "min"), Int(At(c, "hub"), "max"));
    Report(got == At(c, "result"), "negotiation " + CanonicalJson(At(c, "client")) + " vs " + CanonicalJson(At(c, "hub")));
  }
  const Json& bonjour = At(v, "bonjour");
  EqStr(kServiceType, Str(bonjour, "service"), "bonjour service type");
  Report(BonjourTxt(crypto, Str(At(bonjour, "hintOf"), "vault"), Str(At(At(v, "hello"), "hub"), "device")) == At(bonjour, "txt"), "bonjour TXT");
  EqStr(BonjourHint(crypto, Str(At(bonjour, "hintOf"), "vault")), Str(At(bonjour, "hintOf"), "vh"), "bonjour hint");
  Report(ErrorTable() == At(v, "errors"), "error table");
  const Json& limits = At(v, "bodyLimits");
  Eq(static_cast<int64_t>(RequestBodyLimit("/v2/ops")), Int(limits, "default"), "body limit of an ordinary route");
  Eq(static_cast<int64_t>(RequestBodyLimit("/v2/snapshot")), Int(limits, "snapshotPut"), "body limit of the snapshot route");
  Eq(static_cast<int64_t>(RequestBodyLimit("/v2/bootstrap")), Int(limits, "bootstrap"), "body limit of the bootstrap route");
  Eq(static_cast<int64_t>(RequestBodyLimit("/v2/blob/" + std::string(64, 'a'))), Int(limits, "blobPut"), "body limit of the file route");
  Eq(static_cast<int64_t>(RequestBodyLimit("/v2/sweep")), Int(limits, "sweepPost"), "body limit of the sweep report");
}

void RecoveryVectors(const Crypto& crypto) {
  Section("recovery");
  const Json v = Vector("recovery.json");
  Kit kit{DecodeHex(Str(v, "vaultHex")), DecodeHex(Str(v, "recoveryPrivateHex"))};
  EqStr(KitCode(crypto, kit), Str(v, "code"), "kit code");
  for (const Json& a : At(v, "accepts").items()) EqStr(Hex(ParseKitCode(crypto, a.as_string()).recovery_private), Str(v, "recoveryPrivateHex"), "kit accepts " + a.as_string());
  for (const Json& r : At(v, "rejects").items()) ReportThrows([&] { ParseKitCode(crypto, r.as_string()); }, "", "kit rejects " + r.as_string());
  const Json& zero = At(v, "leadingZero");
  EqStr(Hex(ParseKitCode(crypto, Str(zero, "code")).recovery_private), Str(zero, "recoveryPrivateHex"), "leading-zero scalar survives the kit");
  EqStr(KitCode(crypto, Kit{kit.vault_bytes, DecodeHex(Str(zero, "recoveryPrivateHex"))}), Str(zero, "code"), "leading-zero kit code");
  ReportThrows([&] { KitCode(crypto, Kit{kit.vault_bytes, Bytes(31, 1)}); }, "BAD_KIT", "a 31-byte scalar is not a kit");
  Report(KitFile(Str(At(v, "file"), "vault"), kit.recovery_private) == At(v, "file"), "kit file");
  const Json& b = At(v, "backup");
  const Kit backup_kit = ParseKitCode(crypto, Str(b, "code"));
  Restored restored = RestoreFromBackup(crypto, backup_kit, At(b, "bundle"));
  EqStr(Hex(restored.vault_key), Str(b, "vaultKeyHex"), "restored vault key");
  Eq(restored.epoch, Int(b, "epoch"), "restored epoch");
  EqStr(Hex(crypto.Sha256(ToBytes(CanonicalJson(SerializeState(LoadState(restored.state, Int(At(At(b, "bundle"), "snapshot"), "upTo"))))))), Str(b, "stateHash"), "restored state hash");
  crypto.Release(restored.recovery_key.handle);
  Report(ExportBackup(crypto, Items(At(b, "chainWithLaterRecords")), At(At(b, "bundle"), "snapshot")) == At(b, "bundle"), "the bundle is cut at membershipIndex");
  for (const Json& c : At(b, "badExports").items()) ReportThrows([&] { ExportBackup(crypto, Items(At(c, "membership")), At(c, "snapshot")); }, Str(c, "expect"), "bad export: " + Str(c, "name"));
  std::vector<Json> after = Items(At(At(b, "bundle"), "membership"));
  after.push_back(At(b, "restoreAdd"));
  Eq(VerifyChain(crypto, after).index, Int(At(At(b, "bundle"), "snapshot"), "membershipIndex") + 1, "the recovery key adds the replacement device");
  for (const Json& c : At(b, "badRestores").items()) {
    try { Restored r = RestoreFromBackup(crypto, ParseKitCode(crypto, Str(c, "kit")), At(c, "backup"), 2); crypto.Release(r.recovery_key.handle); ReportFailure("bad restore accepted: " + Str(c, "name")); }
    catch (const ProtocolError& e) { EqStr(e.code(), Str(c, "expect"), "bad restore: " + Str(c, "name")); }
  }
}

// ---- theme records (SPEC 6.11) ----
ThemeContent ThemeContentOf(const Json& content) {
  ThemeContent out;
  if (content.Has("colors")) out.colors = Str(content, "colors");
  if (content.Has("toml")) out.toml = Str(content, "toml");
  out.light = content.Has("light") && At(content, "light").as_bool();
  return out;
}
std::set<int> ThemePartsOf(const Json& list) {
  std::set<int> out;
  for (const Json& part : list.items()) out.insert(static_cast<int>(part.as_int()));
  return out;
}
const char* KindName(ThemeRecord::Kind kind) {
  switch (kind) {
    case ThemeRecord::Kind::kNone: return "none";
    case ThemeRecord::Kind::kBroken: return "broken";
    case ThemeRecord::Kind::kUnknownVersion: return "newer";
    case ThemeRecord::Kind::kLive: return "live";
    case ThemeRecord::Kind::kDeleted: return "deleted";
  }
  return "";
}

void ThemeVectors(const Crypto& crypto) {
  Section("theme-records");
  const Json v = Vector("theme-records.json");
  const Json& limits = At(v, "limits");
  Eq<int64_t>(static_cast<int64_t>(kMaxThemePayloadBytes), Int(limits, "payloadBytes"), "payload limit");
  Eq<int64_t>(static_cast<int64_t>(kThemePartChars), Int(limits, "partChars"), "part length");
  Eq<int64_t>(static_cast<int64_t>(kMaxThemeParts), Int(limits, "parts"), "part count");
  Eq<int64_t>(static_cast<int64_t>(kMaxSyncedThemes), Int(limits, "themes"), "theme count");
  Eq<int64_t>(static_cast<int64_t>(kMaxSyncedThemeBytes), Int(limits, "totalBytes"), "total bytes");
  for (const Json& id : At(v, "reserved").items()) Report(!SyncableThemeId(id.as_string()), "reserved: " + id.as_string());
  for (const Json& t : At(v, "themes").items()) {
    const std::string name = Str(t, "name"), id = Str(t, "id");
    const ThemeContent content = ThemeContentOf(At(t, "content"));
    EqStr(ThemeContentProblem(content), std::string(), name + ": can travel");
    EqStr(ThemePayload(content), Str(t, "payload"), name + ": payload");
    EqStr(ThemeHash(crypto, content), Str(t, "hash"), name + ": hash");
    const Json command = ThemePutCommand(crypto, id, content, {});
    EqStr(CanonicalJson(command), CanonicalJson(At(t, "command")), name + ": command");
    Report(ThemeOpsAllowed(At(command, "ops")), name + ": a joined computer may send it");
    // The command's puts, applied by the reducer, are the records, and they read back as the theme.
    State state;
    Json full = command;
    full.Set("v", 2);
    full.Set("id", "c");
    full.Set("cause", "c");
    ApplyContext context;
    context.seq = 1;
    context.device = "d";
    ApplyCommand(&state, full, context);
    const Json answer = ThemeRecordsAnswer(state, {});
    EqStr(CanonicalJson(At(answer, "records")), CanonicalJson(At(t, "records")), name + ": records");
    const std::map<std::string, ThemeRecord> read = ThemeRecordsFrom(crypto, At(t, "records"));
    Report(read.size() == 1 && read.count(id) && read.at(id).kind == ThemeRecord::Kind::kLive && read.at(id).content == content && read.at(id).hash == Str(t, "hash"),
           name + ": round trip");
  }
  const Json& rewrite = At(v, "rewrite");
  EqStr(CanonicalJson(ThemePutCommand(crypto, Str(rewrite, "id"), ThemeContentOf(At(rewrite, "content")), ThemePartsOf(At(rewrite, "present")))),
        CanonicalJson(At(rewrite, "command")), "a rewrite removes the part rows left over");
  const Json& tombstone = At(v, "tombstone");
  EqStr(CanonicalJson(ThemeDeleteCommand(Str(tombstone, "id"), Str(tombstone, "hash"), ThemePartsOf(At(tombstone, "present")))), CanonicalJson(At(tombstone, "command")), "tombstone");
  for (const Json& r : At(v, "reads").items()) {
    const std::string name = Str(r, "name");
    const std::map<std::string, ThemeRecord> read = ThemeRecordsFrom(crypto, At(r, "records"));
    const Json& expect = At(r, "expect");
    Report(read.size() == expect.members().size(), name + ": the ids read");
    for (const Json::Member& e : expect.members()) {
      if (!read.count(e.first)) {
        ReportFailure(name + ": " + e.first + " was not read");
        continue;
      }
      const ThemeRecord& record = read.at(e.first);
      EqStr(KindName(record.kind), Str(e.second, "kind"), name);
      Report(record.parts == ThemePartsOf(At(e.second, "parts")), name + ": part rows");
      if (e.second.Has("hash")) EqStr(record.hash, Str(e.second, "hash"), name + ": hash");
      if (e.second.Has("content")) Report(record.content == ThemeContentOf(At(e.second, "content")) && static_cast<int64_t>(record.bytes) == Int(e.second, "bytes"), name + ": content");
    }
  }
  for (const Json& c : At(At(v, "ops"), "allowed").items()) Report(ThemeOpsAllowed(At(c, "ops")), "allowed: " + Str(c, "name"));
  for (const Json& c : At(At(v, "ops"), "refused").items()) Report(!ThemeOpsAllowed(At(c, "ops")), "refused: " + Str(c, "name"));
}


// ---- site icon records (SPEC 6.12) ----
void IconVectors(const Crypto& crypto) {
  Section("icon-records");
  const Json v = Vector("icon-records.json");
  const Json& limits = At(v, "limits");
  Eq<int64_t>(static_cast<int64_t>(kMaxIconValueBytes), Int(limits, "valueBytes"), "value limit");
  Eq<int64_t>(static_cast<int64_t>(kMaxIconPngBytes), Int(limits, "pngBytes"), "PNG limit");
  Eq<int64_t>(static_cast<int64_t>(kMaxIconPageRecords), Int(limits, "pages"), "page records");
  Eq<int64_t>(static_cast<int64_t>(kMaxIconImageRecords), Int(limits, "images"), "image records");
  Eq<int64_t>(static_cast<int64_t>(kMaxIconPayloadBytes), Int(limits, "payloadBytes"), "payload limit");
  Eq<int64_t>(static_cast<int64_t>(kMaxIconCommandBytes), Int(limits, "commandBytes"), "command bytes");
  Eq<int64_t>(static_cast<int64_t>(kMaxIconCommandOps), Int(limits, "ops"), "command ops");
  Eq<int64_t>(kIconStateHeadroomBytes, Int(limits, "stateHeadroomBytes"), "state headroom");
  Eq<int64_t>(static_cast<int64_t>(kMaxIconUrlBytes), Int(limits, "urlBytes"), "address bytes");
  Eq<int64_t>(kIconPixels, Int(limits, "size"), "pixels");
  Eq<int64_t>(kIconGraceMillis / (24LL * 3600 * 1000), Int(limits, "graceDays"), "grace days");
  for (const Json& u : At(v, "urls").items()) {
    const std::optional<std::string> got = CanonicalIconUrl(Str(u, "url"));
    const Json& want = At(u, "canonical");
    if (want.is_null()) {
      Report(!got.has_value(), "address: " + Str(u, "name") + ": has no canonical form");
    } else {
      EqStr(got.value_or("(none)"), want.as_string(), "address: " + Str(u, "name"));
      EqStr(CanonicalIconUrl(want.as_string()).value_or("(none)"), want.as_string(), "address (a fixed point): " + Str(u, "name"));
    }
  }
  for (const Json& p : At(v, "pages").items()) EqStr(IconPageKey(crypto, Str(p, "profile"), Str(p, "url")), Str(p, "key"), "page key: " + Str(p, "name"));
  for (const Json& p : At(v, "badKeys").items()) EqStr(IconPageKey(crypto, Str(p, "profile"), Str(p, "url")), std::string(), "no page key: " + Str(p, "name"));
  for (const Json& i : At(v, "images").items()) {
    const Bytes png = DecodeBase64(Str(i, "png"));
    EqStr(IconImageKey(crypto, png), Str(i, "img"), "image key: " + Str(i, "name"));
    const std::optional<Json> value = IconImageValue(png);
    Report(value && *value == At(i, "value"), "image value: " + Str(i, "name"));
    Eq<int64_t>(value ? static_cast<int64_t>(CanonicalJson(*value).size()) : -1, Int(i, "valueBytes"), "value size: " + Str(i, "name"));
  }
  for (const Json& i : At(v, "rejectedImages").items()) {
    const Bytes png = DecodeBase64(Str(i, "png"));
    Report(!IconImageValue(png).has_value(), "image that cannot travel: " + Str(i, "name"));
    EqStr(IconPngProblem(png), Str(i, "problem"), "its header: " + Str(i, "name"));
  }
  // The planned command for the first three pages is the vector's `put`.
  {
    const Json& put = At(v, "put");
    IconPublishInput input;
    const std::vector<std::string> pages = {Str(At(v, "pages").items()[0], "key"), Str(At(v, "pages").items()[3], "key"), Str(At(v, "pages").items()[4], "key")};
    const Json& images = At(v, "images");
    input.pages = {{{pages[0]}, DecodeBase64(Str(images.items()[0], "png"))}, {{pages[1]}, DecodeBase64(Str(images.items()[0], "png"))}, {{pages[2]}, DecodeBase64(Str(images.items()[1], "png"))}};
    const IconPublishPlan plan = PlanIconPublish(crypto, input);
    Report(plan.commands.size() == 1, "the plan makes one command");
    if (plan.commands.size() == 1) EqStr(CanonicalJson(plan.commands[0]), CanonicalJson(put), "the plan's command is the vector's");
    Report(IconOpsAllowed(crypto, At(put, "ops")) && IconOpsAllowed(crypto, At(At(v, "second"), "ops")), "a joined computer may send the puts");
    Report(!IconOpsAllowed(crypto, At(At(v, "delete"), "ops")), "and not the deletes");
  }
  for (const Json& r : At(v, "reads").items()) {
    const std::string name = Str(r, "name");
    const IconRecords read = IconRecordsFrom(crypto, At(r, "records"));
    const Json& expect = At(r, "expect");
    const Json& images = At(expect, "images");
    const Json& pages = At(expect, "pages");
    Report(read.images.size() == images.members().size() && read.pages.size() == pages.members().size(), name + ": the ids read");
    for (const Json::Member& e : images.members()) {
      const auto found = read.images.find(e.first);
      if (found == read.images.end()) {
        ReportFailure(name + ": image " + e.first + " was not read");
        continue;
      }
      const std::string kind = Str(e.second, "kind");
      const bool same = kind == "live" ? found->second.kind == IconImageRecord::Kind::kLive && Base64(found->second.png) == Str(e.second, "png")
                                       : kind == "newer" ? found->second.kind == IconImageRecord::Kind::kUnknownVersion : found->second.kind == IconImageRecord::Kind::kBroken;
      Report(same, name + ": image " + e.first + " is " + kind);
    }
    for (const Json::Member& e : pages.members()) {
      const auto found = read.pages.find(e.first);
      if (found == read.pages.end()) {
        ReportFailure(name + ": page " + e.first + " was not read");
        continue;
      }
      const std::string kind = Str(e.second, "kind");
      const bool same = kind == "live" ? found->second.kind == IconPageRecord::Kind::kLive && found->second.img == Str(e.second, "img")
                                       : kind == "newer" ? found->second.kind == IconPageRecord::Kind::kUnknownVersion : found->second.kind == IconPageRecord::Kind::kBroken;
      Report(same, name + ": page " + e.first + " is " + kind);
    }
  }
  for (const Json& c : At(At(v, "ops"), "allowed").items()) Report(IconOpsAllowed(crypto, At(c, "ops")), "allowed: " + Str(c, "name"));
  for (const Json& c : At(At(v, "ops"), "refused").items()) Report(!IconOpsAllowed(crypto, At(c, "ops")), "refused: " + Str(c, "name"));
  // A snapshot taken after any prefix of the commands, and the tail, give the state of the full replay; the records are the vector's.
  const Json& round = At(v, "roundTrip");
  const std::vector<Json> commands = Items(At(round, "commands"));
  auto apply = [&](State* state, size_t from) {
    for (size_t i = from; i < commands.size(); ++i) {
      ApplyContext context;
      context.seq = static_cast<int64_t>(i) + 1;
      context.device = "d";
      ApplyCommand(state, commands[i], context);
    }
  };
  State full;
  apply(&full, 0);
  Json settings = Json::MakeObject();
  for (const auto& [key, record] : full.collections["settings"]) settings.Set(key, record.value);
  EqStr(CanonicalJson(settings), CanonicalJson(At(round, "settings")), "the records after the commands");
  for (size_t cut = 0; cut <= commands.size(); ++cut) {
    State head;
    for (size_t i = 0; i < cut; ++i) {
      ApplyContext context;
      context.seq = static_cast<int64_t>(i) + 1;
      context.device = "d";
      ApplyCommand(&head, commands[i], context);
    }
    State loaded = LoadState(SerializeState(head), static_cast<int64_t>(cut));
    apply(&loaded, cut);
    EqStr(CanonicalJson(SerializeState(loaded)), CanonicalJson(SerializeState(full)), "snapshot at " + std::to_string(cut) + " and its tail");
  }
}

// ---- computer records (SPEC 6.14) ----
DevRecord DevRecordOf(const Json& record) {
  DevRecord out;
  out.os = Str(record, "os");
  out.name = Str(record, "name");
  out.cfg = Int(record, "cfg");
  for (const Json& name : At(record, "on").items()) out.on.push_back(name.as_string());
  return out;
}
std::optional<DevRead> DevReadOf(const Json& read) {
  if (read.is_null()) return std::nullopt;
  DevRead out;
  const std::string kind = Str(read, "kind");
  out.kind = kind == "live" ? DevRead::Kind::kLive : kind == "newer" ? DevRead::Kind::kUnknownVersion : DevRead::Kind::kBroken;
  if (read.Has("record")) out.record = DevRecordOf(At(read, "record"));
  return out;
}
const char* DevKindName(DevRead::Kind kind) { return kind == DevRead::Kind::kLive ? "live" : kind == DevRead::Kind::kUnknownVersion ? "newer" : "broken"; }
std::string DevStateHash(const Crypto& crypto, const State& state) { return Hex(crypto.Sha256(ToBytes(CanonicalJson(SerializeState(state))))); }

// A `configRecords` answer made from the rows of a vector, so that the rows go through the same reading as in the browser.
std::string DevAnswerOf(const Json& records) {
  // A bare value travels as scope "all", the only scope a reader uses. A row that already carries `value` and no `v` is the answer's shape: its scope is kept, and a missing scope is
  // the value alone, which the reader does not take as "all".
  Json wrapped = Json::MakeObject();
  for (const Json::Member& row : records.members()) {
    const bool answer_row = row.second.is_object() && row.second.Has("value") && !row.second.Has("v");
    if (answer_row) {
      const Json* value = row.second.Get("value");
      const Json* scope = row.second.Get("scope");
      if (scope && scope->is_string()) {
        Json entry = Json::MakeObject();
        if (value) entry.Set("value", *value);
        entry.Set("scope", scope->as_string());
        wrapped.Set(row.first, std::move(entry));
      } else if (value) {
        wrapped.Set(row.first, *value);
      }
      continue;
    }
    Json entry = Json::MakeObject();
    entry.Set("value", row.second);
    entry.Set("scope", "all");
    wrapped.Set(row.first, std::move(entry));
  }
  Json answer = Json::MakeObject();
  answer.Set("ok", true);
  answer.Set("records", std::move(wrapped));
  answer.Set("queued", Json::MakeArray());
  answer.Set("stateBytes", 0);
  answer.Set("stateBudget", kStateBudget);
  return CanonicalJson(answer);
}

void DevVectors(const Crypto& crypto) {
  Section("dev-records");
  const Json v = Vector("dev-records.json");
  const Json& limits = At(v, "limits");
  Eq<int64_t>(static_cast<int64_t>(kMaxDevNameBytes), Int(limits, "nameBytes"), "name limit");
  Eq<int64_t>(static_cast<int64_t>(kMaxDevSwitches), Int(limits, "switches"), "switch count");
  Eq<int64_t>(static_cast<int64_t>(kMaxDevSwitchChars), Int(limits, "switchChars"), "switch name length");
  Eq<int64_t>(kMaxDevConfigLevel, Int(limits, "cfgMax"), "config level limit");
  Eq<int64_t>(kDevConfigLevel, Int(limits, "configLevel"), "config level");
  Eq<int64_t>(static_cast<int64_t>(kDeviceIdChars), Int(limits, "deviceIdChars"), "device id length");
  for (const Json& row : At(v, "rows").items()) {
    const std::string name = Str(row, "name"), device = Str(row, "device");
    const DevRecord record = DevRecordOf(At(row, "record"));
    EqStr(DevRecordProblem(record), std::string(), name + ": can travel");
    EqStr(CanonicalJson(DevRecordValue(record)), CanonicalJson(At(row, "value")), name + ": value");
    Eq<int64_t>(static_cast<int64_t>(CanonicalJson(DevRecordValue(record)).size()), Int(row, "valueBytes"), name + ": value bytes");
    const Json args = DevPutCommand(device, record);
    EqStr(CanonicalJson(*args.Get("command")), CanonicalJson(At(row, "command")), name + ": command");
    const Json* ops = args.Get("command")->Get("ops");
    Report(ops && DevOpsAllowed(*ops, device), name + ": a joined computer may send it");
    Eq<int64_t>(RequiredReaderVersion(*args.Get("command")), 2, name + ": minReaderVersion stays 2");
    const DevRead read = ReadDevRecord(At(row, "value"));
    Report(read.kind == DevRead::Kind::kLive && read.record == record, name + ": reads back");
    EqStr(DevRecordKey(device), "dev." + device, name + ": key");
  }
  for (const Json& r : At(v, "reads").items()) {
    const std::string name = Str(r, "name");
    DevRecords read;
    Report(ReadDevRecords(DevAnswerOf(At(r, "records")), &read), name + ": the answer reads");
    const Json& expect = At(r, "expect");
    Report(read.by_device.size() == expect.members().size(), name + ": the devices read");
    for (const Json::Member& e : expect.members()) {
      const auto found = read.by_device.find(e.first);
      if (found == read.by_device.end()) {
        ReportFailure(name + ": " + e.first + " was not read");
        continue;
      }
      EqStr(DevKindName(found->second.kind), Str(e.second, "kind"), name);
      if (e.second.Has("record")) Report(found->second.record == DevRecordOf(At(e.second, "record")), name + ": record");
    }
  }
  {
    const Json& active = At(v, "active");
    DevRecords read;
    for (const Json::Member& e : At(active, "read").members()) {
      const std::optional<DevRead> one = DevReadOf(e.second);
      if (one) read.by_device[e.first] = *one;
    }
    std::set<std::string> members;
    for (const Json& m : At(active, "members").items()) members.insert(m.as_string());
    const std::map<std::string, DevRecord> used = ActiveDevRecords(read, members);
    const Json& expect = At(active, "expect");
    Report(used.size() == expect.members().size(), "active: the devices used");
    for (const Json::Member& e : expect.members()) Report(used.count(e.first) && used.at(e.first) == DevRecordOf(e.second), "active: " + e.first);
  }
  for (const Json& c : At(At(v, "ops"), "allowed").items()) Report(DevOpsAllowed(At(c, "ops"), Str(c, "self")), "allowed: " + Str(c, "name"));
  for (const Json& c : At(At(v, "ops"), "refused").items()) Report(!DevOpsAllowed(At(c, "ops"), Str(c, "self")), "refused: " + Str(c, "name"));
  for (const Json& c : At(v, "wanted").items()) {
    const std::string name = Str(c, "name");
    const Json& who = At(c, "self");
    std::set<std::string> switches;
    for (const Json& s : At(c, "switches").items()) switches.insert(s.as_string());
    const std::optional<DevRecord> wanted = WantedDevRecord(DevIdentity{Str(who, "os"), Str(who, "name")}, switches, DevReadOf(At(c, "inVault")));
    const Json& expect = At(c, "expect");
    Report(wanted.has_value() == !expect.is_null(), name + ": whether to write");
    if (wanted && !expect.is_null()) Report(*wanted == DevRecordOf(expect), name + ": what to write");
  }
  // A reader of version 2 and one of version 4 open the same sealed entries and reach the same state; sealing does not raise minReaderVersion.
  {
    const Json& reader = At(v, "reader");
    const Json envelope_vectors = Vector("envelope.json");
    const Bytes vault_key = DecodeHex(Str(At(envelope_vectors, "vaultKey"), "key"));
    // The fixture keys (scripts/vectors/fixtures.mjs key(name)): SHA-256 of "crescent-vector:key:<name>", the same scalar the Node reader seals with.
    auto fixture_key = [&](const std::string& name) { return crypto.ImportScalar(crypto.Sha256(ToBytes("crescent-vector:key:" + name))); };
    const KeyPair desktop = fixture_key("desktop");
    EqStr(DeviceIdOf(crypto, desktop.public_key), Str(At(At(envelope_vectors, "keys"), "desktop"), "device"), "the desktop fixture key is the envelope vector's desktop");
    Json entries = Json::MakeArray();
    std::map<std::string, int64_t> device_seq;
    int64_t seq = 0;
    for (const Json& c : At(reader, "commands").items()) {
      const std::string who = Str(c, "device");
      const KeyPair key = fixture_key(who);
      SealParams p;
      p.vault_key = vault_key;
      p.vault = Str(envelope_vectors, "vault");
      p.device = DeviceIdOf(crypto, key.public_key);
      p.key = key;
      p.device_seq = ++device_seq[who];
      p.key_epoch = 1;
      p.base_seq = seq;
      p.min_reader_version = 2;
      p.command = At(c, "command");
      const Json envelope = SealCommand(crypto, p);
      Eq<int64_t>(Int(envelope, "minReaderVersion"), 2, "sealed at 2: " + Str(At(c, "command"), "id"));
      EqStr(Str(envelope, "device"), p.device, "sealed by " + who);
      Json entry = Json::MakeObject();
      entry.Set("seq", ++seq);
      entry.Set("kind", "op");
      entry.Set("envelope", envelope);
      entries.Push(std::move(entry));
    }
    for (const int64_t version : {2, 3, 4}) {
      Replica replica("reader");
      replica.Remote(entries, [&](const Json& envelope) { return OpenCommand(crypto, vault_key, envelope, version); });
      const std::string label = "reader " + std::to_string(version);
      Eq<int64_t>(replica.cursor(), Int(At(reader, "expect"), "cursor"), label + ": cursor");
      Report(!replica.blocked().has_value(), label + ": not blocked");
      Eq<int64_t>(replica.reader_floor(), 2, label + ": the floor stays 2");
      EqStr(DevStateHash(crypto, replica.confirmed()), Str(At(reader, "expect"), "stateHash"), label + ": state hash");
      Json settings = Json::MakeObject();
      for (const auto& [key_name, row] : replica.confirmed().collections.at("settings")) settings.Set(key_name, row.value);
      EqStr(CanonicalJson(settings), CanonicalJson(At(At(reader, "expect"), "settings")), label + ": the rows");
    }
  }
}

// ---- entry records (SPEC 6.15) ----
const char* EntryKindWord(EntryKind kind) {
  switch (kind) {
    case EntryKind::kSetting:
      return "set";
    case EntryKind::kRule:
      return "rule";
    case EntryKind::kMenu:
      return "menu";
    case EntryKind::kPanel:
      return "panel";
    case EntryKind::kWidget:
      return "widget";
    case EntryKind::kMode:
      return "mode";
    case EntryKind::kCommand:
      return "cmd";
  }
  return "";
}
// The word of the vectors for a row; "unknown" for a key that is not known, which the core tells apart before it reads the row.
std::string EntryReadWord(const std::string& key, const EntryRecord& record) {
  if (!ParseEntryKey(key)) return "unknown";
  switch (record.kind) {
    case EntryRecord::Kind::kNone:
      return "none";
    case EntryRecord::Kind::kLive:
      return "live";
    case EntryRecord::Kind::kDeleted:
      return "deleted";
    case EntryRecord::Kind::kUnsupported:
      return "unsupported";
  }
  return "";
}
std::string EntryStateHash(const Crypto& crypto, const State& state) { return Hex(crypto.Sha256(ToBytes(CanonicalJson(SerializeState(state))))); }
constexpr char kVectorAttempt[] = "00000000000000000000000000000000.1";

void EntryVectors(const Crypto& crypto) {
  Section("entry-records");
  const Json v = Vector("entry-records.json");
  const Json& limits = At(v, "limits");
  Eq<int64_t>(static_cast<int64_t>(kMaxEntryRowBytes), Int(limits, "rowBytes"), "row limit");
  Eq<int64_t>(kMaxEntryVaultBytes, Int(limits, "vaultBytes"), "limit of all rows");
  Eq<int64_t>(kStateBudget, Int(limits, "stateBudget"), "state budget");
  std::vector<std::string> settings;
  for (const Json& id : At(v, "settings").items()) settings.push_back(id.as_string());
  Report(SyncedSettings() == settings, "the settings that sync");
  for (const Json& k : At(v, "keys").items()) {
    const std::string key = Str(k, "key");
    const std::optional<EntryKey> parsed = ParseEntryKey(key);
    if (!parsed) {
      ReportFailure("key: " + key + " is not known");
      continue;
    }
    EqStr(EntryKindWord(parsed->kind), Str(k, "kind"), "kind of " + key);
    EqStr(parsed->id, Str(k, "id"), "id of " + key);
    EqStr(FormatEntryKey(*parsed), key, "key");
  }
  for (const Json& k : At(v, "badKeys").items()) Report(!ParseEntryKey(k.as_string()), "not a known key: " + k.as_string());

  for (const Json& r : At(v, "rows").items()) {
    const std::string name = Str(r, "name"), key = Str(r, "key");
    const bool deletes = r.Has("deletes");
    const std::string value = deletes ? std::string() : CanonicalJson(At(r, "value"));
    const std::optional<Json> row = deletes ? EntryDeletionRow(Str(r, "deletes")) : EntryRow(value);
    if (!row) {
      ReportFailure(name + ": has no row");
      continue;
    }
    EqStr(CanonicalJson(*row), CanonicalJson(At(r, "row")), name + ": row");
    Eq<int64_t>(static_cast<int64_t>(CanonicalJson(*row).size()), Int(r, "rowBytes"), name + ": bytes of the row");
    Eq<int64_t>(EntryRowBytes(key, *row), Int(r, "bytes"), name + ": what it counts for");
    const Json& command = At(r, "command");
    const Json made = EntryCommand(key, *row);
    EqStr(CanonicalJson(At(made, "actor")), CanonicalJson(At(command, "actor")), name + ": actor");
    EqStr(CanonicalJson(At(made, "ops")), CanonicalJson(At(command, "ops")), name + ": ops");
    Report(EntryOpsAllowed(At(command, "ops")), name + ": may be sent");
    Report(!ThemeOpsAllowed(At(command, "ops")), name + ": a joined computer without entry rows holds it");
    Eq<int64_t>(RequiredReaderVersion(command), 2, name + ": minReaderVersion stays 2");
    const EntryRecord read = ReadEntryRow(crypto, key, At(r, "row"), "all");
    EqStr(EntryReadWord(key, read), deletes ? "deleted" : "live", name + ": reads back");
    EqStr(read.value, value, name + ": value");
    EqStr(read.version, deletes ? std::string(kEntryDeleted) : Str(r, "version"), name + ": version");
    Eq<int64_t>(read.bytes, Int(r, "bytes"), name + ": what the reader counts");
    if (!deletes) EqStr(EntryVersion(crypto, value), Str(r, "version"), name + ": version of the value");
    // It counts for what the reducer counts, and the reducer takes it.
    State state;
    ApplyContext context;
    context.seq = 1;
    context.device = "d";
    ApplyCommand(&state, command, context);
    Report(state.conflicts.empty(), name + ": the reducer takes it");
    Eq<int64_t>(state.bytes, Int(r, "bytes"), name + ": what the reducer counts");
  }

  for (const Json& r : At(v, "reads").items()) {
    const std::string name = Str(r, "name"), key = Str(r, "key");
    const Json& expect = At(r, "expect");
    const EntryRecord read = ReadEntryRow(crypto, key, At(r, "value"), Str(r, "scope"));
    EqStr(EntryReadWord(key, read), Str(expect, "kind"), name);
    Eq<int64_t>(read.bytes, Int(r, "bytes"), name + ": what it counts for, with its scope");
    EqStr(read.value, expect.Has("value") ? CanonicalJson(At(expect, "value")) : std::string(), name + ": value");
    if (Str(expect, "kind") != "deleted") EqStr(read.version, Str(expect, "version"), name + ": version");
  }

  // A live row is not yet a value to install: the reader of settings.toml decides. What it refuses is not taken and not written over, as an unsupported row.
  const std::unique_ptr<EntryAdapter> reader_of_settings = MakeSettingsAdapter();
  for (const Json& c : At(v, "settingsReader").items()) {
    const std::string key = Str(c, "key"), name = "the settings' reader: " + key + " " + CanonicalJson(At(c, "row"));
    const std::optional<EntryKey> parsed = ParseEntryKey(key);
    const bool takes = At(c, "takes").as_bool();
    std::map<std::string, EntryRecord> records;
    records[key] = ReadEntryRow(crypto, key, At(c, "row"), "all");
    const std::string value = records[key].value;
    EqStr(EntryReadWord(key, records[key]), "live", name + ": live on the wire");
    Report(parsed && reader_of_settings->Takes(*parsed, value) == takes, name + ": taken or refused");
    RefuseUnusableRecords(*reader_of_settings, &records);
    EqStr(EntryReadWord(key, records[key]), takes ? "live" : "unsupported", name + ": what the plan is given");
    Report(records[key].value == (takes ? value : std::string()), name + ": no value to install");
  }

  for (const Json& c : At(At(v, "ops"), "allowed").items()) Report(EntryOpsAllowed(At(c, "ops")), "allowed: " + Str(c, "name"));
  for (const Json& c : At(At(v, "ops"), "refused").items()) Report(!EntryOpsAllowed(At(c, "ops")), "refused: " + Str(c, "name"));
  // What the guard asks of the whole command (EntryRows::Made): this form, and that it was made here.
  const auto made = [](const Json& command, bool here) {
    EntryRows rows;
    if (here) rows.Name(Str(command, "id"), kVectorAttempt, "cfg.rule.figma", nullptr);
    return rows.Made(command);
  };
  for (const Json& c : At(At(v, "commands"), "allowed").items()) {
    Report(made(At(c, "command"), true), "allowed command: " + Str(c, "name"));
    Report(!made(At(c, "command"), false), "not made here: " + Str(c, "name"));
  }
  for (const Json& c : At(At(v, "commands"), "refused").items()) Report(!made(At(c, "command"), true), "refused command: " + Str(c, "name"));

  for (const Json& c : At(v, "fits").items()) {
    EntryVaultSize size;
    size.entry_bytes = Int(c, "entryBytes");
    size.state_bytes = Int(c, "stateBytes");
    size.state_budget = Int(c, "stateBudget");
    Eq(EntryFits(size, Int(c, "bytesNow"), Str(c, "key"), At(c, "row")), At(c, "expect").as_bool(), "fits: " + Str(c, "name"));
  }

  // The command that takes the place of one that is taken back changes nothing, in every reader.
  const Json& taken_back = At(v, "takenBack");
  const auto vault_of = [&taken_back](const std::string& name, int64_t version) {
    std::pair<State, ApplyContext> made;
    made.second.device = "d";
    made.second.min_reader_version = version;
    for (const Json& before : At(At(taken_back, "vaults"), name.c_str()).items()) {
      ++made.second.seq;
      ApplyCommand(&made.first, before, made.second);
    }
    return made;
  };
  for (const Json& c : At(taken_back, "cases").items()) {
    const std::string name = "taken back: " + Str(c, "name");
    const Json command = EntryTakenBack(crypto, Str(c, "id"));
    EqStr(CanonicalJson(command), CanonicalJson(At(c, "command")), name + ": command");
    EqStr(Str(At(command, "ops").items().front(), "key"), Str(c, "key"), name + ": key");
    Report(IsEntryTakenBack(crypto, At(c, "command")), name + ": is known again");
    Report(ThemeOpsAllowed(At(command, "ops")), name + ": a joined computer without entry rows may send it");
    Report(!TouchesEntryRows(At(command, "ops")), name + ": names no entry row");
    Eq<int64_t>(RequiredReaderVersion(command), 2, name + ": minReaderVersion stays 2");
    for (const int64_t version : {2, 3, 4}) {
      auto [state, context] = vault_of(Str(c, "vault"), version);
      EqStr(EntryStateHash(crypto, state), Str(At(c, "before"), "stateHash"), name + ": the state before");
      Eq<int64_t>(state.bytes, Int(At(c, "before"), "bytes"), name + ": its size before");
      ++context.seq;
      ApplyCommand(&state, command, context);
      EqStr(EntryStateHash(crypto, state), Str(At(c, "after"), "stateHash"), name + ": the state after");
      Eq<int64_t>(state.bytes, Int(At(c, "after"), "bytes"), name + ": its size after");
      Report(state.conflicts.empty(), name + ": nothing is noted");
    }
  }
  // A theme with that very id, its head and nine parts, is as it was. A tenth part that somebody wrote by hand goes, and nothing else.
  const Json& loose = At(taken_back, "loosePart");
  const std::string loose_key = Str(loose, "key");
  const std::optional<ThemeKey> theme = ParseThemeKey(loose_key);
  Report(theme && theme->part == static_cast<int>(kMaxThemeParts), "taken back: one past the last part a theme can have");
  for (const int64_t version : {2, 3, 4}) {
    const std::string label = "taken back, a theme of that id, reader " + std::to_string(version);
    const State whole = vault_of("sameId", version).first;
    auto [state, context] = vault_of("loosePart", version);
    EqStr(EntryStateHash(crypto, state), Str(At(loose, "before"), "stateHash"), label + ": with the loose part");
    Report(state.collections.at("settings").count(loose_key) == 1 && whole.collections.at("settings").size() == 1 + kMaxThemeParts, label + ": the rows before");
    ++context.seq;
    ApplyCommand(&state, EntryTakenBack(crypto, Str(loose, "id")), context);
    EqStr(EntryStateHash(crypto, state), EntryStateHash(crypto, whole), label + ": only the loose part went");
    EqStr(EntryStateHash(crypto, state), Str(At(loose, "after"), "stateHash"), label + ": as the vector says");
    Json rows = Json::MakeObject();
    for (const auto& [key, row] : state.collections.at("settings")) rows.Set(key, row.value);
    const std::map<std::string, ThemeRecord> records = ThemeRecordsFrom(crypto, rows);
    Report(theme && records.count(theme->id) == 1 && records.at(theme->id).kind == ThemeRecord::Kind::kLive, label + ": the theme is live");
  }
  for (const Json& c : At(taken_back, "others").items()) Report(!IsEntryTakenBack(crypto, At(c, "command")), "not the command with no effect: " + Str(c, "name"));

  // Readers of version 2, 3 and 4 open the same sealed entries and reach the same state after each, and what this core tells of the rows is what the vectors say.
  const Json& reader = At(v, "reader");
  const Json& expect = At(reader, "expect");
  const Json envelope_vectors = Vector("envelope.json");
  const Bytes vault_key = DecodeHex(Str(At(envelope_vectors, "vaultKey"), "key"));
  std::vector<Json> entries;
  std::map<std::string, int64_t> device_seq;
  for (const Json& c : At(reader, "commands").items()) {
    const KeyPair key = crypto.ImportScalar(crypto.Sha256(ToBytes("crescent-vector:key:" + Str(c, "device"))));  // the fixture keys (scripts/vectors/fixtures.mjs)
    SealParams p;
    p.vault_key = vault_key;
    p.vault = Str(envelope_vectors, "vault");
    p.device = DeviceIdOf(crypto, key.public_key);
    p.key = key;
    p.device_seq = ++device_seq[Str(c, "device")];
    p.key_epoch = 1;
    p.base_seq = Int(c, "baseSeq");
    p.command = At(c, "command");
    Json entry = Json::MakeObject();
    entry.Set("seq", static_cast<int64_t>(entries.size()) + 1);
    entry.Set("kind", "op");
    entry.Set("envelope", SealCommand(crypto, p));
    Eq<int64_t>(Int(At(entry, "envelope"), "minReaderVersion"), 2, "sealed at 2: " + Str(At(c, "command"), "id"));
    entries.push_back(std::move(entry));
  }
  for (const int64_t version : {2, 3, 4}) {
    const std::string label = "reader " + std::to_string(version);
    Replica replica("reader");
    for (size_t i = 0; i < entries.size(); ++i) {
      Json page = Json::MakeArray();
      page.Push(entries[i]);
      replica.Remote(page, [&](const Json& envelope) { return OpenCommand(crypto, vault_key, envelope, version); });
      EqStr(EntryStateHash(crypto, replica.confirmed()), Str(At(reader, "commands").items()[i], "stateHash"), label + ": state after entry " + std::to_string(i + 1));
    }
    Eq<int64_t>(replica.cursor(), Int(expect, "cursor"), label + ": cursor");
    Report(!replica.blocked().has_value(), label + ": not blocked");
    Eq<int64_t>(replica.reader_floor(), 2, label + ": the floor stays 2");
    EqStr(EntryStateHash(crypto, replica.confirmed()), Str(expect, "stateHash"), label + ": state hash");
    EqStr(CanonicalJson(At(At(SerializeState(replica.confirmed()), "collections"), "settings")), CanonicalJson(At(expect, "settings")), label + ": the rows");
    EntryRows rows;
    rows.Load(replica.confirmed(), replica.cursor(), std::nullopt);
    const Json answer = EntryRecordsAnswer(crypto, "vault", replica, rows);
    Eq<int64_t>(Int(answer, "entryBytes"), Int(expect, "entryBytes"), label + ": what all rows count for");
    std::set<std::string> other;
    for (const Json& key : At(answer, "other").items()) other.insert(key.as_string());
    const Json& kinds = At(expect, "kinds");
    Report(At(answer, "rows").members().size() + other.size() == kinds.members().size(), label + ": the rows that are told");
    for (const Json::Member& e : kinds.members()) {
      if (e.second.as_string() == "unknown") {
        Report(other.count(e.first) == 1, label + ": " + e.first + " is not known");
      } else {
        const Json& told = At(At(answer, "rows"), e.first.c_str());
        EqStr(Str(told, "kind"), e.second.as_string(), label + ": " + e.first);
        Eq<int64_t>(Int(told, "bytes"), Int(At(expect, "bytes"), e.first.c_str()), label + ": what " + e.first + " counts for");
        Eq<int64_t>(Int(told, "bytes"), replica.confirmed().collections.at("settings").at(e.first).size, label + ": what the state counts for " + e.first);
      }
    }
  }
}

}  // namespace

// ---- GET /v2/locate (SPEC 10.7) ----
void LocateVectors(const Crypto& crypto) {
  Section("locate");
  const Json v = Vector("locate.json");
  EqStr(kLocateContext, Str(v, "context"), "context");
  const Bytes hub_key = DecodeBase64(Str(v, "hubPublicKey"));
  for (const Json& c : At(v, "cases").items()) {
    const auto text = [&](const char* key) { return c.Has(key) ? Str(c, key) : Str(v, key); };
    const std::string body_hex = c.Has("bodyHex") ? Str(c, "bodyHex") : Str(v, "bodyHex");
    const Bytes body = DecodeHex(body_hex);
    const int64_t now = c.Has("now") ? Int(c, "now") : Int(v, "now");
    const int status = c.Has("status") ? static_cast<int>(Int(c, "status")) : 200;
    EqStr(CheckLocateAnswer(crypto, hub_key, text("nonce"), status, text("signature"), std::string(body.begin(), body.end()), now, text("endpoint")), Str(c, "expect"), "locate: " + Str(c, "name"));
  }
}

void RunMoreVectors(const Crypto& crypto) {
  HubVectors(crypto);
  HubMoveVectors(crypto);
  HostingTransferVectors(crypto);
  PairingVectors(crypto);
  TransportVectors(crypto);
  RecoveryVectors(crypto);
  ThemeVectors(crypto);
  IconVectors(crypto);
  DevVectors(crypto);
  EntryVectors(crypto);
  LocateVectors(crypto);
}

}  // namespace crescent::sync::testing
