// Copyright 2026 Crescent Authors. MIT License.
// Runs every conformance vector in packages/protocol/vectors against the C++ core, with OpenSSL as the crypto provider.
// A failure prints what differed and the process exits non-zero. The same files are run by `node --test` against the reference.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "native/core/sync/crypto.h"
#include "native/core/sync/envelope.h"
#include "native/core/sync/hub.h"
#include "native/core/sync/membership.h"
#include "native/core/sync/model.h"
#include "native/core/sync/pos.h"
#include "native/core/sync/replica.h"
#include "native/core/sync/providers/openssl_crypto.h"
#include "native/core/sync/test/vectors_more.h"

using namespace crescent::sync;

namespace {

int g_failures = 0, g_checks = 0;
std::string g_section;

void Fail(const std::string& what) {
  ++g_failures;
  std::fprintf(stderr, "FAIL [%s] %s\n", g_section.c_str(), what.c_str());
}
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) Fail(what);
}
template <typename T>
void Equal(const T& actual, const T& expected, const std::string& what) {
  ++g_checks;
  if (!(actual == expected)) {
    std::ostringstream os;
    os << what << ": got [" << actual << "] expected [" << expected << "]";
    Fail(os.str());
  }
}
// Expects fn to throw ProtocolError with `code` (empty: any).
void Throws(const std::function<void()>& fn, const std::string& code, const std::string& what) {
  ++g_checks;
  try { fn(); Fail(what + ": did not throw (expected " + code + ")"); }
  catch (const ProtocolError& e) { if (!code.empty() && e.code() != code) Fail(what + ": threw " + e.code() + " (" + e.what() + "), expected " + code); }
}

// Where the vector files are: the CMake build compiles the repository path in; another build (the browser's) names it in the environment.
std::string VectorsDir() {
  if (const char* dir = std::getenv("CRESCENT_VECTORS_DIR")) return dir;
#ifdef CRESCENT_VECTORS_DIR
  return CRESCENT_VECTORS_DIR;
#else
  return std::string();
#endif
}

Json LoadVector(const std::string& name) {
  std::ifstream in(VectorsDir() + "/" + name, std::ios::binary);
  if (!in) { Fail("cannot open vector file " + name); return Json(); }
  std::stringstream ss;
  ss << in.rdbuf();
  ParseOptions options;
  options.strict_keys = false;  // vector files carry "$ref" and header names
  options.max_depth = 128;      // and wrap protocol objects in several more levels
  return ParseJson(ss.str(), options);
}

std::string Str(const Json& o, const char* key) { const Json* v = o.Get(key); return v && v->is_string() ? v->as_string() : std::string(); }
int64_t Int(const Json& o, const char* key) { const Json* v = o.Get(key); return v && v->is_int() ? v->as_int() : 0; }
const Json& At(const Json& o, const char* key) {
  const Json* v = o.Get(key);
  static const Json null;
  if (!v) { Fail(std::string("missing field ") + key); return null; }
  return *v;
}

}  // namespace

namespace crescent::sync::testing {
// Shared with vectors_more.cc.
void Report(bool ok, const std::string& what) { Check(ok, what); }
void ReportFailure(const std::string& what) { Fail(what); }
void ReportThrows(const std::function<void()>& fn, const std::string& code, const std::string& what) { Throws(fn, code, what); }
Json Vector(const std::string& name) { return LoadVector(name); }
void Section(const std::string& name) { g_section = name; }
}  // namespace crescent::sync::testing

namespace {

using crescent::sync::providers::OpenSslCrypto;

KeyPair KeyFromHex(const Crypto& crypto, const std::string& scalar_hex) { return crypto.ImportScalar(DecodeHex(scalar_hex)); }

// ---- canonical JSON, positions ----
void CanonicalJsonVectors(const Crypto& crypto) {
  g_section = "canonical-json";
  const Json v = LoadVector("canonical-json.json");
  for (const Json& c : At(v, "encode").items()) {
    const std::string name = Str(c, "name");
    try {
      const std::string text = CanonicalJson(ParseJson(Str(c, "input")));
      Equal(text, Str(c, "canonical"), name);
      Equal(Hex(crypto.Sha256(ToBytes(text))), Str(c, "sha256"), name + " hash");
      Equal(CanonicalJson(ParseJson(text)), text, name + " fixed point");
    } catch (const ProtocolError& e) { Fail(name + ": " + e.what()); }
  }
  for (const Json& c : At(v, "reject").items()) {
    const std::string input = c.Has("inputHex") ? ToString(DecodeHex(Str(c, "inputHex"))) : Str(c, "input");
    Throws([&] { CanonicalJson(ParseJson(input)); }, "", Str(c, "name"));
  }
  // nesting: the top-level value is depth 0 and a container may sit at depth 64
  auto deep = [](int n) { return std::string(n, '[') + std::string(n, ']'); };
  Equal(CanonicalJson(ParseJson(deep(65))), deep(65), "65 nested arrays");
  Throws([&] { ParseJson(deep(66)); }, "BAD_JSON", "66 nested arrays");
  Json nested = Json::MakeArray();
  for (int i = 0; i < 64; ++i) { Json outer = Json::MakeArray(); outer.Push(nested); nested = outer; }
  Check(!CanonicalJson(nested).empty(), "encode at the depth limit");
  Json over = Json::MakeArray(); over.Push(nested);
  Throws([&] { CanonicalJson(over); }, "BAD_JSON", "encode beyond the depth limit");
  // __proto__ is an ordinary key
  const Json p = ParseJson("{\"__proto__\":{\"a\":1},\"b\":2}");
  Equal(CanonicalJson(p), std::string("{\"__proto__\":{\"a\":1},\"b\":2}"), "__proto__ key");
}

void PositionVectors() {
  g_section = "positions";
  const Json v = LoadVector("positions.json");
  Equal(std::string(kPosAlphabet), Str(v, "alphabet"), "alphabet");
  Equal(static_cast<int64_t>(kMaxKey), Int(v, "maxKey"), "maxKey");
  for (const Json& c : At(v, "midpoint").items()) {
    const std::string a = Str(c, "a");
    const std::string b = Str(c, "b");
    const bool has_b = !At(c, "b").is_null();
    Equal(Midpoint(a, has_b ? &b : nullptr), Str(c, "midpoint"), "midpoint " + a + "," + b);
  }
  std::string k = Str(At(v, "append"), "first");
  Equal(KeyBetween(nullptr, nullptr), k, "first key");
  const auto& append = At(At(v, "append"), "keys").items();
  for (size_t i = 1; i < append.size(); ++i) { k = KeyBetween(&k, nullptr); Equal(k, append[i].as_string(), "append " + std::to_string(i)); }
  k = Str(At(v, "prepend"), "start");
  for (const Json& e : At(At(v, "prepend"), "keys").items()) { k = KeyBetween(nullptr, &k); Equal(k, e.as_string(), "prepend"); }
  std::string lo = Str(At(v, "between"), "lo");
  const std::string hi = Str(At(v, "between"), "hi");
  for (const Json& e : At(At(v, "between"), "keys").items()) { lo = KeyBetween(&lo, &hi); Equal(lo, e.as_string(), "between"); }
  const std::string a = Str(At(v, "bisect"), "a");
  std::string b = Str(At(v, "bisect"), "b");
  for (const Json& e : At(At(v, "bisect"), "keys").items()) { const std::string m = KeyBetween(&a, &b); Equal(m, e.as_string(), "bisect"); b = m; }
  for (const Json& bad : At(v, "invalid").items()) {
    const std::string x = Str(bad, "a"), y = Str(bad, "b");
    Throws([&] { Midpoint(x, &y); }, "", "invalid midpoint " + x + " " + y);
  }
  auto until = [](const std::function<std::string(const std::string&)>& next, int64_t* count, std::string* last) {
    *count = 0; last->clear();
    for (;;) {
      try { *last = next(*last); ++*count; } catch (const ProtocolError& e) { if (e.code() != "POS_EXHAUSTED") throw; return; }
    }
  };
  int64_t count; std::string last;
  until([](const std::string& l) { return l.empty() ? KeyBetween(nullptr, nullptr) : KeyBetween(&l, nullptr); }, &count, &last);
  // the vector's append run starts from KeyBetween(null, null) as its first element, like this one
  Equal(count, Int(At(At(v, "exhaustion"), "append"), "count"), "append count");
  Equal(last, Str(At(At(v, "exhaustion"), "append"), "last"), "append last");
  until([](const std::string& l) { const std::string start = l.empty() ? std::string("i") : l; return KeyBetween(nullptr, &start); }, &count, &last);
  Equal(count, Int(At(At(v, "exhaustion"), "prepend"), "count"), "prepend count");
  Equal(last, Str(At(At(v, "exhaustion"), "prepend"), "last"), "prepend last");
  std::string bisect_hi = "b";
  const std::string bisect_lo = "a";
  until([&](const std::string&) { const std::string m = KeyBetween(&bisect_lo, &bisect_hi); bisect_hi = m; return m; }, &count, &last);
  Equal(count, Int(At(At(v, "exhaustion"), "bisect"), "count"), "bisect count");
  Equal(last, Str(At(At(v, "exhaustion"), "bisect"), "last"), "bisect last");
  for (const Json& sp : At(v, "spread").items()) {
    const std::vector<std::string> keys = Spread(static_cast<size_t>(Int(sp, "count")));
    const auto& want = At(sp, "keys").items();
    Equal(keys.size(), want.size(), "spread size");
    for (size_t i = 0; i < keys.size() && i < want.size(); ++i) Equal(keys[i], want[i].as_string(), "spread key");
  }
  for (const Json& c : At(v, "pos").items()) {
    const std::string before = Str(c, "before"), after = Str(c, "after");
    Equal(PosBetween(At(c, "before").is_null() ? nullptr : &before, At(c, "after").is_null() ? nullptr : &after, Str(c, "suffix")), Str(c, "pos"), "posBetween");
  }
  for (const Json& c : At(v, "exhausted").items()) {
    const std::string before = Str(c, "before"), after = Str(c, "after");
    Throws([&] { PosBetween(At(c, "before").is_null() ? nullptr : &before, At(c, "after").is_null() ? nullptr : &after, Str(c, "suffix")); }, "POS_EXHAUSTED", Str(c, "name"));
  }
  const Json& r = At(v, "reindex");
  std::vector<std::string> ids;
  for (const Json& id : At(r, "ids").items()) ids.push_back(id.as_string());
  Check(ReindexCommands(ids, Str(r, "parent")) == At(r, "commands"), "reindex commands");
  std::vector<std::string> many;
  for (int64_t i = 0; i < Int(At(r, "many"), "count"); ++i) many.push_back("m" + std::to_string(i));
  const Json commands = ReindexCommands(many, "home");
  const Json& sizes = At(At(r, "many"), "commandSizes");
  Equal(commands.items().size(), sizes.items().size(), "reindex command count");
  std::string previous;
  std::vector<std::string> first, tail;
  for (size_t i = 0; i < commands.items().size() && i < sizes.items().size(); ++i) {
    Equal(static_cast<int64_t>(commands.items()[i].items().size()), sizes.items()[i].as_int(), "reindex command size");
    Check(commands.items()[i].items().size() <= kMaxReindexOps, "a reindex command has at most 256 ops");
    for (const Json& op : commands.items()[i].items()) {
      const std::string pos = Str(op, "pos");
      Check(previous.empty() || previous < pos, "one increasing key sequence across the commands");
      previous = pos;
      if (first.size() < 3) first.push_back(pos);
      tail.push_back(pos);
    }
  }
  while (tail.size() > 3) tail.erase(tail.begin());
  for (size_t i = 0; i < 3 && i < first.size() && i < tail.size(); ++i) {
    Equal(first[i], At(At(r, "many"), "firstKeys").items()[i].as_string(), std::string("first reindex keys"));
    Equal(tail[i], At(At(r, "many"), "lastKeys").items()[i].as_string(), std::string("last reindex keys"));
  }
}

// ---- envelopes, HPKE ----
void EnvelopeVectors(const Crypto& crypto) {
  g_section = "envelope";
  const Json v = LoadVector("envelope.json");
  const Bytes vault_key = DecodeHex(Str(At(v, "vaultKey"), "key"));
  const std::string vault = Str(v, "vault");
  const VaultKeys keys = DeriveKeys(crypto, vault_key, vault);
  Equal(Hex(keys.op), Str(At(v, "vaultKey"), "opKey"), "opKey");
  Equal(Hex(keys.snapshot), Str(At(v, "vaultKey"), "snapshotKey"), "snapshotKey");
  for (const Json& c : At(At(v, "kdf"), "cases").items())
    Equal(Hex(crypto.Hkdf(DecodeHex(Str(c, "ikm")), DecodeHex(Str(c, "salt")), ToBytes(Str(c, "info")), static_cast<size_t>(Int(c, "length")))), Str(c, "okm"), "hkdf case");
  const Json& command = At(v, "command");
  Equal(CanonicalJson(command), Str(v, "commandCanonical"), "command canonical");
  const Json& envelope = At(v, "envelope");
  Equal(Hex(AadBytes(envelope)), Str(v, "aadHex"), "aad");
  Equal(Hex(SigningBytes(envelope)), Str(v, "signingBytesHex"), "signing bytes");
  const Json& desk = At(At(v, "keys"), "desktop");
  const Bytes pub = DecodeHex(Str(desk, "publicKey"));
  const KeyPair imported = KeyFromHex(crypto, Str(desk, "privateKey"));
  Equal(Hex(imported.public_key), Str(desk, "publicKey"), "imported public key");
  Check(VerifyEnvelope(crypto, envelope, pub), "envelope signature verifies");
  Check(OpenCommand(crypto, vault_key, envelope) == command, "envelope opens to the command");
  for (const Json& t : At(v, "tamper").items()) Check(!VerifyEnvelope(crypto, At(t, "envelope"), pub), "tamper: " + Str(t, "name"));
  for (const char* field : {"deviceSeq", "keyEpoch", "baseSeq", "minReaderVersion"}) {
    Json changed = envelope;
    changed.Set(field, Int(envelope, field) + (std::string(field) == "keyEpoch" || std::string(field) == "minReaderVersion" ? 1 : 1));
    Throws([&] { OpenCommand(crypto, vault_key, changed, 3); }, "BAD_CIPHERTEXT", std::string("AEAD data: ") + field);
  }
  Throws([&] { OpenCommand(crypto, Bytes(32, 9), envelope); }, "BAD_CIPHERTEXT", "wrong key");
  for (const Json& r : At(v, "reject").items()) Throws([&] { CheckEnvelope(At(r, "envelope")); }, Str(r, "expect"), "reject: " + Str(r, "name"));
  for (const Json& b : At(v, "boundary").items()) {
    Json e = envelope;
    e.Set("ciphertext", Base64(Bytes(static_cast<size_t>(Int(b, "ciphertextBytes")), 1)));
    if (Str(b, "expect") == "ok") { try { CheckEnvelope(e); } catch (const ProtocolError& err) { Fail("boundary " + Str(b, "name") + ": " + err.what()); } }
    else Throws([&] { CheckEnvelope(e); }, Str(b, "expect"), "boundary: " + Str(b, "name"));
  }
  const Json& future = At(v, "futureReader");
  CheckEnvelope(At(future, "envelope"));
  Check(VerifyEnvelope(crypto, At(future, "envelope"), pub), "future-reader envelope is signed");
  Throws([&] { OpenCommand(crypto, vault_key, At(future, "envelope"), Int(future, "readerVersion")); }, Str(future, "expect"), "future reader");
  Check(OpenCommand(crypto, vault_key, At(future, "envelope"), 3).Get("id")->as_string() == "cmd-0003", "opens at reader version 3");
  {  // a snapshot's file (SPEC 6.9)
    const Json& f = At(v, "file");
    const std::string file_vault = Str(f, "vault");
    const Bytes file = DecodeHex(Str(f, "fileHex"));
    Equal(Hex(FileAad(file_vault)), Str(f, "aadHex"), "file aad");
    const SealedFile sealed = SealFile(crypto, file_vault, file, DecodeHex(Str(f, "keyHex")), DecodeHex(Str(f, "nonceHex")));
    const Json& capture = At(f, "capture");
    Equal(Hex(sealed.sealed), Str(f, "sealedHex"), "sealed file");
    Equal(sealed.hash, Str(capture, "hash"), "file hash");
    Check(sealed.bytes == Int(capture, "bytes"), "file length");
    Equal(sealed.key, Str(capture, "key"), "file key");
    Check(OpenFile(crypto, file_vault, capture, sealed.sealed) == file, "the file opens again");
    for (const Json& r : At(f, "refuse").items())
      Throws([&] { OpenFile(crypto, r.Get("vault") ? Str(r, "vault") : file_vault, At(r, "capture"), DecodeHex(Str(r, "sealedHex"))); }, Str(r, "expect"), "file: " + Str(r, "name"));
    const SealedFile a = SealFile(crypto, file_vault, file), b = SealFile(crypto, file_vault, file);
    Check(a.hash != b.hash && a.key != b.key, "every seal draws its own key and nonce");
    Throws([&] { SealFile(crypto, file_vault, Bytes(12 * 1024 * 1024, 0)); }, "TOO_LARGE", "a file over 12 MiB sealed");
  }
  {  // a state with a capture: the snapshot says reader version 3, and one that understates it is refused
    const Json& c = At(v, "captureSnapshots");
    Check(Int(At(c, "raised"), "minReaderVersion") == 3, "a capture snapshot says reader version 3");
    Check(OpenSnapshot(crypto, vault_key, At(c, "raised")) == At(c, "state"), "and opens to its state");
    Throws([&] { OpenSnapshot(crypto, vault_key, At(At(c, "understated"), "snapshot")); }, Str(At(c, "understated"), "expect"), "an understated capture snapshot");
    SnapshotParams p;
    p.vault_key = vault_key; p.vault = vault; p.key = KeyFromHex(crypto, Str(At(At(v, "keys"), "desktop"), "privateKey"));
    p.up_to = 2; p.key_epoch = 1; p.membership_index = 3; p.min_reader_version = 2; p.device_seqs = Json::MakeObject(); p.state = At(c, "state");
    Check(Int(SealSnapshot(crypto, p), "minReaderVersion") == 3, "the core raises a capture snapshot to reader version 3");
  }
  const Json& snap = At(v, "snapshot");
  const Json& snapshot = At(snap, "snapshot");
  CheckSnapshot(snapshot);
  Equal(Hex(SnapshotAad(snapshot)), Str(snap, "aadHex"), "snapshot aad");
  Equal(Hex(SnapshotSigningBytes(snapshot)), Str(snap, "signingBytesHex"), "snapshot signing bytes");
  Check(VerifySnapshot(crypto, snapshot, pub), "snapshot signature");
  Check(OpenSnapshot(crypto, vault_key, snapshot) == At(snap, "state"), "snapshot opens to its state");
  Json changed = snapshot; changed.Set("upTo", 5);
  Check(!VerifySnapshot(crypto, changed, pub), "changed snapshot does not verify");
}

void HpkeVectors(const Crypto& crypto) {
  g_section = "hpke";
  const Json v = LoadVector("hpke.json");
  const KeyPair recipient = KeyFromHex(crypto, Str(At(v, "recipient"), "privateKey"));
  const Bytes info = DecodeHex(Str(v, "infoHex"));
  const Bytes blob = DecodeBase64(Str(v, "wrap"));
  Equal(Hex(crypto.HpkeOpen(recipient.handle, recipient.public_key, info, Bytes(), blob)), Str(v, "plaintextHex"), "open the vector's wrap");
  for (const Json& w : At(v, "wrongInfo").items()) {
    const Bytes other = WrapInfo(Str(v, "vault"), w.Has("epoch") ? Int(w, "epoch") : Int(v, "epoch"), w.Has("device") ? Str(w, "device") : Str(At(v, "recipient"), "device"));
    Throws([&] { crypto.HpkeOpen(recipient.handle, recipient.public_key, other, Bytes(), blob); }, "BAD_CIPHERTEXT", "wrong info: " + Str(w, "name"));
  }
  const KeyPair eph = KeyFromHex(crypto, Str(At(v, "ephemeral"), "privateKey"));
  Equal(Hex(crypto.HpkeSeal(recipient.public_key, info, Bytes(), DecodeHex(Str(v, "plaintextHex")), &eph)), Str(v, "wrapHex"), "seal reproduces the vector's wrap");
  const Json& r = At(v, "rfc9180");
  const KeyPair e9 = KeyFromHex(crypto, Str(r, "skE"));
  const KeyPair r9 = KeyFromHex(crypto, Str(r, "skR"));
  Equal(Hex(e9.public_key), Str(r, "enc"), "RFC 9180 enc");
  Equal(Hex(r9.public_key), Str(r, "pkR"), "RFC 9180 pkR");
  Equal(Hex(crypto.HpkeSeal(r9.public_key, DecodeHex(Str(r, "info")), DecodeHex(Str(r, "aad")), DecodeHex(Str(r, "pt")), &e9)), Str(r, "enc") + Str(r, "ct"), "RFC 9180 seal");
  Equal(Hex(crypto.HpkeOpen(r9.handle, r9.public_key, DecodeHex(Str(r, "info")), DecodeHex(Str(r, "aad")), DecodeHex(Str(r, "enc") + Str(r, "ct")))), Str(r, "pt"), "RFC 9180 open");
}

// ---- membership ----
Json ChainState(const Crypto& crypto, const std::vector<Json>& prefix, const Json& record, std::string* error) {
  Json out = Json::MakeObject();
  try {
    std::optional<Chain> state;
    for (const Json& r : prefix) state = ApplyRecord(crypto, state ? &*state : nullptr, r);
    Chain next = ApplyRecord(crypto, state ? &*state : nullptr, record);
    out.Set("epoch", next.epoch); out.Set("index", next.index);
    Json active = Json::MakeArray();
    for (const auto& kv : next.members) if (kv.second.active) active.Push(Json(kv.first));
    out.Set("active", std::move(active));
  } catch (const ProtocolError& e) { *error = e.code(); }
  return out;
}
std::vector<Json> Items(const Json& a) { return a.items(); }

void MembershipVectors(const Crypto& crypto) {
  g_section = "membership";
  const Json v = LoadVector("membership.json");
  const Json& valid = At(v, "valid");
  std::vector<Json> prefix;
  const auto& results = At(valid, "results").items();
  for (size_t i = 0; i < At(valid, "records").items().size(); ++i) {
    const Json& r = At(valid, "records").items()[i];
    std::string error;
    const Json state = ChainState(crypto, prefix, r, &error);
    Check(error.empty(), "valid record " + std::to_string(i) + ": " + error);
    if (error.empty()) {
      Equal(Int(state, "epoch"), Int(results[i], "epoch"), "epoch after record " + std::to_string(i));
      Equal(Int(state, "index"), Int(results[i], "index"), "index after record " + std::to_string(i));
      Check(At(state, "active") == At(results[i], "active"), "active set after record " + std::to_string(i));
    }
    prefix.push_back(r);
  }
  for (const Json& c : At(v, "invalid").items()) {
    std::string error;
    ChainState(crypto, Items(At(c, "prefix")), At(c, "record"), &error);
    Equal(error, Str(c, "expect"), "invalid record: " + Str(c, "name"));
  }
  // wraps open to the vault key of their epoch
  const Json& keys = At(v, "keys");
  std::map<std::string, Json> records;
  records["addRecovery"] = At(valid, "records").items()[1];
  records["addPhone1"] = At(valid, "records").items()[2];
  records["addPhone2"] = At(valid, "records").items()[3];
  records["revokePhone1"] = At(valid, "records").items()[4];
  records["restorePhone"] = At(At(v, "restore"), "record");
  for (const Json& u : At(v, "unwraps").items()) {
    const Json& rec = records.at(Str(u, "record"));
    std::string wrap;
    if (Str(rec, "type") == "member.revoke") { for (const Json& w : At(rec, "wraps").items()) if (Str(w, "device") == Str(u, "device")) wrap = Str(w, "wrap"); }
    else wrap = Str(rec, "wrap");
    const Json* who = nullptr;
    for (const auto& m : keys.members()) if (Str(m.second, "device") == Str(u, "device")) who = &m.second;
    if (!who) { Fail("unwrap: unknown device"); continue; }
    const KeyPair k = KeyFromHex(crypto, Str(*who, "privateKey"));
    Equal(Hex(UnwrapVaultKey(crypto, Str(v, "vault"), Int(u, "epoch"), Str(u, "device"), k, wrap)), Str(u, "vaultKeyHex"), "unwrap " + Str(u, "record"));
  }
  const Json& crowd = At(v, "crowd");
  Equal(static_cast<int64_t>(VerifyChain(crypto, Items(At(crowd, "records"))).members.size()), Int(crowd, "ordinaryLimit"), "crowd chain size");
  Throws([&] { std::vector<Json> all = Items(At(crowd, "records")); all.push_back(At(crowd, "extra")); VerifyChain(crypto, all); }, Str(crowd, "expect"), "ordinary member limit");
  std::vector<Json> full = Items(At(crowd, "records"));
  for (const Json& r : At(crowd, "recoveryAdds").items()) full.push_back(r);
  Equal(static_cast<int64_t>(VerifyChain(crypto, full).members.size()), Int(crowd, "hardLimit"), "the Recovery Kit continues to the hard limit");
  Throws([&] { std::vector<Json> all = full; all.push_back(At(crowd, "over")); VerifyChain(crypto, all); }, Str(crowd, "expect"), "hard member limit");
  const Json& restore = At(v, "restore");
  std::vector<Json> chain = Items(At(restore, "prefix"));
  chain.push_back(At(restore, "record"));
  Equal(VerifyChain(crypto, chain).index, static_cast<int64_t>(3), "restore chain");
}

// ---- reducer, rebase ----
State RunScenario(const Json& s, std::vector<std::pair<int64_t, std::string>>* hashes, const Crypto& crypto) {
  State state;
  if (const Json* initial = s.Get("initial")) if (!initial->is_null()) state = LoadState(At(*initial, "state"), Int(*initial, "upTo"));
  for (const Json& c : At(s, "commands").items()) {
    ApplyContext ctx;
    ctx.seq = Int(c, "seq"); ctx.device = Str(c, "device"); ctx.base_seq = Int(c, "baseSeq");
    if (c.Has("minReaderVersion")) ctx.min_reader_version = Int(c, "minReaderVersion");
    ApplyCommand(&state, At(c, "command"), ctx);
    hashes->emplace_back(ctx.seq, Hex(crypto.Sha256(ToBytes(CanonicalJson(SerializeState(state))))));
  }
  return state;
}
Json ConflictJson(const Conflict& c) {
  Json o = Json::MakeObject();
  o.Set("seq", c.seq); o.Set("command", c.command); o.Set("op", c.op); o.Set("code", c.code);
  for (const auto& kv : c.extra) o.Set(kv.first, kv.second);
  return o;
}
std::string StateHash(const Crypto& crypto, const State& s) { return Hex(crypto.Sha256(ToBytes(CanonicalJson(SerializeState(s))))); }

// One scenario of reducer.json or open-tabs.json (the same format): the state, its hash after every command, and the conflict log. Returns the final state.
State CheckReducerScenario(const Json& s, const Crypto& crypto) {
  const std::string name = Str(s, "name");
  std::vector<std::pair<int64_t, std::string>> hashes;
  const State state = RunScenario(s, &hashes, crypto);
  const Json& expect = At(s, "expect");
  const Json actual_state = SerializeState(state);
  if (!(actual_state == At(expect, "state"))) Fail(name + ": serialized state differs:\n  got      " + CanonicalJson(actual_state) + "\n  expected " + CanonicalJson(At(expect, "state")));
  Equal(StateHash(crypto, state), Str(expect, "stateHash"), name + " state hash");
  const auto& checkpoints = At(s, "checkpoints").items();
  Equal(hashes.size(), checkpoints.size(), name + " checkpoint count");
  for (size_t i = 0; i < hashes.size() && i < checkpoints.size(); ++i) Equal(hashes[i].second, Str(checkpoints[i], "stateHash"), name + " checkpoint " + std::to_string(i));
  Json conflicts = Json::MakeArray();
  for (const Conflict& c : state.conflicts) conflicts.Push(ConflictJson(c));
  if (!(conflicts == At(expect, "conflicts"))) Fail(name + ": conflict log differs:\n  got      " + CanonicalJson(conflicts) + "\n  expected " + CanonicalJson(At(expect, "conflicts")));
  if (const Json* full = s.Get("fullReplayHash")) Equal(StateHash(crypto, state), full->as_string(), name + " equals the full replay");
  return state;
}

void ReducerVectors(const Crypto& crypto) {
  g_section = "reducer";
  const Json v = LoadVector("reducer.json");
  for (const Json& s : At(v, "scenarios").items()) CheckReducerScenario(s, crypto);
}

// One rebase scenario ({name, device, steps}): the confirmed and the shown state, the cursor and the pending queue after every step. Returns the replica.
Replica CheckRebaseScenario(const Json& sc, const Crypto& crypto) {
  Replica replica(Str(sc, "device"), true);
  const Replica::Opener no_open = [](const Json&) -> Json { throw ProtocolError("BAD_COMMAND", "vector entries are already open"); };
  int step_index = 0;
  for (const Json& step : At(sc, "steps").items()) {
    const std::string label = Str(sc, "name") + " step " + std::to_string(step_index++);
    if (Str(step, "event") == "remote") replica.Remote(At(step, "entries"), no_open);
    else replica.Local(At(step, "command"));
    Equal(StateHash(crypto, replica.confirmed()), Str(step, "confirmedHash"), label + " confirmed");
    Equal(StateHash(crypto, replica.View()), Str(step, "viewHash"), label + " view");
    Equal(replica.cursor(), Int(step, "cursor"), label + " cursor");
    Json pending = Json::MakeArray();
    for (const auto& p : replica.pending()) pending.Push(*p.command.Get("id"));
    Check(pending == At(step, "pending"), label + " pending queue");
  }
  return replica;
}

void RebaseVectors(const Crypto& crypto) {
  g_section = "rebase";
  const Json v = LoadVector("rebase.json");
  for (const Json& sc : At(v, "scenarios").items()) CheckRebaseScenario(sc, crypto);
}

// ---- each device's open tabs (SPEC 6.10, reader version 4) ----
Json Obj(std::initializer_list<std::pair<const char*, Json>> members) {
  Json o = Json::MakeObject();
  for (const auto& m : members) o.Set(m.first, m.second);
  return o;
}
Json Arr(std::initializer_list<Json> items) {
  Json a = Json::MakeArray();
  for (const Json& i : items) a.Push(i);
  return a;
}
Json CommandOf(const std::string& id, Json ops, int64_t at = -1) {
  Json c = Obj({{"v", Json(2)}, {"id", Json(id)}, {"actor", Obj({{"type", Json("user")}})}, {"cause", Json(id)}, {"ops", std::move(ops)}});
  if (at >= 0) c.Set("at", Json(at));
  return c;
}

void OpenTabsVectors(const Crypto& crypto) {
  g_section = "open-tabs";
  const Json v = LoadVector("open-tabs.json");
  const Json& limits = At(v, "limits");
  Equal(Int(limits, "heldPerSpace"), static_cast<int64_t>(kHeldPerSpace), "limit: open tabs per Space");
  Equal(Int(limits, "heldPerDevice"), static_cast<int64_t>(kHeldPerDevice), "limit: open tabs per device");
  Equal(Int(limits, "heldBytesPerDevice"), kHeldBytesPerDevice, "limit: bytes of open tabs per device");
  Equal(Int(limits, "deviceName"), static_cast<int64_t>(kDeviceName), "limit: a device's name");
  Equal(kReaderVersion, static_cast<int64_t>(4), "this reducer reads version 4");

  // scenarios: the format of reducer.json, and every device writes under its own name
  g_section = "open-tabs scenarios";
  Check(At(v, "scenarios").items().size() >= 9, "the open-tabs vectors carry their nine scenarios");
  for (const Json& s : At(v, "scenarios").items()) {
    const State state = CheckReducerScenario(s, crypto);
    try { ValidateSerializedState(SerializeState(state)); } catch (const ProtocolError& e) { Fail(Str(s, "name") + ": a state the reducer made is not a valid snapshot state: " + e.what()); }
    State again = state;
    Measure(&again);
    Equal(again.bytes, state.bytes, Str(s, "name") + ": the incremental state size equals a fresh measure");
    for (const Json& c : At(s, "commands").items()) {
      const Json& command = At(c, "command");
      Check(command.Get("ops")->items().size() <= 256, Str(s, "name") + " " + Str(command, "id") + ": at most 256 ops");
      Check(CanonicalJson(command).size() <= kMaxCommandBytes, Str(s, "name") + " " + Str(command, "id") + ": within the 128 KiB command limit");
    }
  }
  for (const Json& s : At(v, "scenarios").items()) {
    if (Str(s, "name") != "open-tabs-snapshot-plus-tail") continue;
    bool carries = false;
    for (const Json& n : At(At(At(s, "initial"), "state"), "nodes").items()) if (n.Has("held")) carries = true;
    Check(carries, "the snapshot of snapshot-plus-tail carries open tabs");
  }

  // rebase: one object, not a list
  g_section = "open-tabs rebase";
  {
    const Json& sc = At(v, "rebase");
    Replica replica = CheckRebaseScenario(sc, crypto);
    const Json& last = At(sc, "steps").items().back();
    Equal(Str(last, "viewHash"), Str(last, "confirmedHash"), "at the end the phone shows what the Hub has");
    const State view = replica.View();
    Check(view.nodes.count("p-1") && view.nodes.at("p-1").held && view.nodes.at("p-1").held->Get("device")->as_string() == "phone", "the phone's own row comes back held by the phone");
    Check(view.nodes.count("d-1") > 0, "the phone's tab.close of the desktop's tab did nothing");
  }

  // olderReader: a version-3 reader stops at the first command that needs version 4, a version-4 reader reads on
  g_section = "open-tabs older reader";
  {
    const Json& older = At(v, "olderReader");
    const Bytes key = DecodeHex(Str(older, "vaultKey"));
    Equal(Int(*At(older, "entries").items()[1].Get("envelope"), "minReaderVersion"), static_cast<int64_t>(4), "sealing raised minReaderVersion to what the command needs");
    for (const Json& r : At(older, "readers").items()) {
      const int64_t reader = Int(r, "readerVersion");
      const std::string label = "reader " + std::to_string(reader);
      Replica replica("reader");
      replica.Remote(At(older, "entries"), [&](const Json& envelope) { return OpenCommand(crypto, key, envelope, reader); });
      const Json& expect = At(r, "expect");
      Equal(replica.cursor(), Int(expect, "cursor"), label + " cursor");
      if (At(expect, "blocked").is_null()) Check(!replica.blocked(), label + ": not blocked");
      else {
        Check(replica.blocked().has_value(), label + ": blocked");
        if (replica.blocked()) { Equal(replica.blocked()->seq, Int(At(expect, "blocked"), "seq"), label + " blocked seq"); Equal(replica.blocked()->code, Str(At(expect, "blocked"), "code"), label + " blocked code"); }
      }
      Equal(StateHash(crypto, replica.confirmed()), Str(expect, "stateHash"), label + " state hash");
    }
  }

  // snapshots: a state with open tabs says reader version 4, and one that understates it is refused
  g_section = "open-tabs snapshots";
  {
    const Json& snapshots = At(v, "snapshots");
    const Bytes key = DecodeHex(Str(snapshots, "vaultKey"));
    const Json& raised = At(snapshots, "raised");
    Equal(Int(At(raised, "snapshot"), "minReaderVersion"), Int(raised, "minReaderVersion"), "a snapshot of open tabs says reader version 4");
    Equal(Int(raised, "minReaderVersion"), static_cast<int64_t>(4), "and that is 4");
    Check(Int(raised, "minReaderVersion") > Int(At(raised, "olderReader"), "readerVersion"), "a version-3 reader must not install it (UPDATE_REQUIRED)");
    Equal(Str(At(raised, "olderReader"), "expect"), std::string("UPDATE_REQUIRED"), "what the vector says an older reader answers");
    const Json state = OpenSnapshot(crypto, key, At(raised, "snapshot"));
    bool carries = false;
    for (const Json& n : At(state, "nodes").items()) if (n.Has("held")) carries = true;
    Check(carries, "the snapshot opens to a state with open tabs");
    ValidateSerializedState(state);
    Throws([&] { OpenSnapshot(crypto, key, At(At(snapshots, "understated"), "snapshot")); }, Str(At(snapshots, "understated"), "expect"), "an understated open-tabs snapshot");
    // a `devices` collection that is present but empty: the key alone needs reader version 4
    const Json& empty = At(snapshots, "emptyDevices");
    const Json& empty_raised = At(empty, "raised");
    Equal(Int(At(empty_raised, "snapshot"), "minReaderVersion"), static_cast<int64_t>(4), "sealing raised an empty-devices snapshot to 4");
    Check(Int(At(empty_raised, "snapshot"), "minReaderVersion") > Int(At(empty_raised, "olderReader"), "readerVersion"), "a version-3 reader must not install it (UPDATE_REQUIRED)");
    const Json empty_state = OpenSnapshot(crypto, key, At(empty_raised, "snapshot"));
    Check(At(empty_state, "collections").Has("devices"), "the snapshot opens to a state with an empty devices collection");
    ValidateSerializedState(empty_state);
    Throws([&] { OpenSnapshot(crypto, key, At(At(empty, "understated"), "snapshot")); }, Str(At(empty, "understated"), "expect"), "an understated empty-devices snapshot");
  }

  // states: open tabs only directly under Today, well formed and within the limits
  g_section = "open-tabs states";
  {
    const Json& states = At(v, "states");
    for (const Json& s : At(states, "valid").items()) {
      try { ValidateSerializedState(At(s, "state")); Check(true, ""); } catch (const ProtocolError& e) { Fail(Str(s, "name") + ": valid state refused: " + e.what()); }
    }
    for (const Json& s : At(states, "invalid").items()) Throws([&] { ValidateSerializedState(At(s, "state")); }, "BAD_SNAPSHOT", Str(s, "name"));
    Equal(RequiredStateReaderVersion(At(At(states, "valid").items()[0], "state")), static_cast<int64_t>(4), "a state with open tabs needs reader version 4");
    Equal(RequiredStateReaderVersion(Obj({{"v", Json(2)}, {"nodes", Arr({})}, {"collections", Obj({{"devices", Obj({{"d", Obj({{"value", Obj({{"name", Json("x")}})}})}})}})}, {"tombstones", Arr({})}})),
          static_cast<int64_t>(4), "a state with a device label needs reader version 4");
    Equal(RequiredStateReaderVersion(Obj({{"v", Json(2)}, {"nodes", Arr({})}, {"collections", Obj({{"devices", Obj({})}})}, {"tombstones", Arr({})}})),
          static_cast<int64_t>(4), "an empty devices collection needs reader version 4: the key alone is what a version-3 reader cannot take");
    Equal(RequiredStateReaderVersion(Obj({{"v", Json(2)}, {"nodes", Arr({})}, {"collections", Obj({{"settings", Obj({})}})}, {"tombstones", Arr({})}})),
          static_cast<int64_t>(2), "any other empty collection does not");
    Equal(RequiredStateReaderVersion(SerializeState(State())), static_cast<int64_t>(2), "an empty state needs reader version 2");
  }
}

// What each op of a command asks of a reader, and what sealing does about it (the Node suite's "the reader version a command needs").
std::string Shape(const Json& op, int64_t reader) { const char* code = CheckOpShape(op, reader); return code ? code : "ok"; }
void OpenTabsOpRules(const Crypto& crypto) {
  g_section = "open-tabs op rules";
  const Json tab = Obj({{"op", Json("node.create")}, {"id", Json("t")}, {"type", Json("tab")}, {"parent", Json("today:home")}, {"pos", Json("i")}, {"content", Obj({{"url", Json("https://e/")}, {"title", Json("t")}})}});
  Json held = tab; held.Set("hold", Json(true));
  const Json put = Obj({{"op", Json("collection.put")}, {"collection", Json("devices")}, {"key", Json("d")}, {"value", Obj({{"name", Json("x")}})}});
  const Json del = Obj({{"op", Json("collection.delete")}, {"collection", Json("devices")}, {"key", Json("d")}});
  const Json close = Obj({{"op", Json("tab.close")}, {"id", Json("t")}});
  const Json forget = Obj({{"op", Json("tab.forget")}, {"device", Json("d")}});
  const Json move = Obj({{"op", Json("node.move")}, {"id", Json("t")}, {"parent", Json("today:home")}, {"pos", Json("i")}, {"hold", Json(true)}});
  for (const Json& op : {held, move, close, forget, put, del}) {
    Equal(RequiredReaderVersion(CommandOf("a", Arr({op}))), static_cast<int64_t>(4), "needs 4: " + CanonicalJson(op));
    Check(CheckOpShape(op, 4) == nullptr, "well formed at reader 4: " + CanonicalJson(op));
  }
  Equal(RequiredReaderVersion(CommandOf("a", Arr({Obj({{"op", Json("node.setCapture")}, {"id", Json("t")}, {"capture", Json()}})}))), static_cast<int64_t>(3), "a capture still needs 3");
  Equal(RequiredReaderVersion(CommandOf("a", Arr({tab}))), static_cast<int64_t>(2), "a plain tab still needs 2");
  Equal(RequiredReaderVersion(CommandOf("a", Arr({Obj({{"hold", Json(true)}})}))), static_cast<int64_t>(4), "a hold flag counts even on an op that has no name");
  // what a reader of version 3 makes of them: INVALID_OP for hold and the devices collection, UNKNOWN_OP for tab.close and tab.forget
  Equal(Shape(held, 3), std::string("INVALID_OP"), "hold in a create, read at 3");
  Equal(Shape(move, 3), std::string("INVALID_OP"), "hold in a move, read at 3");
  Equal(Shape(put, 3), std::string("INVALID_OP"), "a devices put, read at 3");
  Equal(Shape(del, 3), std::string("INVALID_OP"), "a devices delete, read at 3");
  Equal(Shape(close, 3), std::string("UNKNOWN_OP"), "tab.close, read at 3");
  Equal(Shape(forget, 3), std::string("UNKNOWN_OP"), "tab.forget, read at 3");
  // what is refused at any version
  Json bad_hold = held; bad_hold.Set("hold", Json("yes"));
  Json false_hold = held; false_hold.Set("hold", Json(false));
  Json held_pin = held; held_pin.Set("type", Json("pin"));
  Json forged = tab; forged.Set("held", Obj({{"device", Json("d")}}));
  Json close_pos = close; close_pos.Set("pos", Json("i"));
  Json forget_space = Obj({{"op", Json("tab.forget")}, {"device", Json("a b")}});
  Json devicez = put; devicez.Set("collection", Json("devicez"));
  Json scoped = put; scoped.Set("scope", Json("all"));
  Json nameless = put; nameless.Set("value", Obj({{"platform", Json("ios")}}));
  Json long_name = put; long_name.Set("value", Obj({{"name", Json(std::string(65, 'n'))}}));
  Json bad_platform = put; bad_platform.Set("value", Obj({{"name", Json("x")}, {"platform", Json("Mac OS")}}));
  Json move_hold_false = move; move_hold_false.Set("hold", Json(false));
  for (const Json* op : {&bad_hold, &false_hold, &held_pin, &forged, &close_pos, &forget_space, &devicez, &scoped, &nameless, &long_name, &bad_platform, &move_hold_false})
    Check(CheckOpShape(*op, 4) != nullptr, "refused: " + CanonicalJson(*op));
  Json name64 = put; name64.Set("value", Obj({{"name", Json(std::string(64, 'n'))}, {"platform", Json("macos")}}));
  Json empty_name = put; empty_name.Set("value", Obj({{"name", Json("")}}));
  Json platform32 = put; platform32.Set("value", Obj({{"name", Json("x")}, {"platform", Json(std::string(32, 'a'))}}));
  Json platform33 = put; platform33.Set("value", Obj({{"name", Json("x")}, {"platform", Json(std::string(33, 'a'))}}));
  Json platform_empty = put; platform_empty.Set("value", Obj({{"name", Json("x")}, {"platform", Json("")}}));
  Check(CheckOpShape(empty_name, 4) != nullptr && CheckOpShape(platform33, 4) != nullptr && CheckOpShape(platform_empty, 4) != nullptr, "a name of no bytes, and a platform of none or of 33, are refused");
  Check(CheckOpShape(platform32, 4) == nullptr, "a platform of exactly 32 bytes");
  Check(CheckOpShape(name64, 4) == nullptr, "a name of exactly 64 bytes");
  Check(ValidDeviceRecord(name64.Get("value")) && !ValidDeviceRecord(long_name.Get("value")), "a device label's name is 1 to 64 bytes");
  const Json held_at = Obj({{"device", Json("d")}, {"at", Json(1)}}), held_negative = Obj({{"device", Json("d")}, {"at", Json(-1)}}), held_bare = Obj({{"device", Json("d")}}), held_extra = Obj({{"device", Json("d")}, {"x", Json(1)}});
  Check(ValidHeld(&held_at) && ValidHeld(&held_bare), "held is {device, at?}");
  Check(!ValidHeld(nullptr) && !ValidHeld(&bad_hold) && !ValidHeld(&held_negative) && !ValidHeld(&held_extra) && !ValidHeld(&forged), "held is an object with a device, a time that is not negative, and nothing else");

  // sealing raises minReaderVersion to what the command needs, and a version-3 reader stops at it
  const Json envelope_vectors = LoadVector("envelope.json");
  const Bytes vault_key = DecodeHex(Str(At(envelope_vectors, "vaultKey"), "key"));
  const std::string vault = Str(envelope_vectors, "vault");
  const KeyPair desktop = KeyFromHex(crypto, Str(At(At(envelope_vectors, "keys"), "desktop"), "privateKey"));
  SealParams p;
  p.vault_key = vault_key; p.vault = vault; p.device = Str(At(At(envelope_vectors, "keys"), "desktop"), "device"); p.key = desktop;
  p.device_seq = 1; p.key_epoch = 1; p.base_seq = 0; p.min_reader_version = 2; p.command = CommandOf("x1", Arr({close}));
  const Json sealed = SealCommand(crypto, p);
  Equal(Int(sealed, "minReaderVersion"), static_cast<int64_t>(4), "sealing a tab.close raises minReaderVersion to 4");
  Throws([&] { OpenCommand(crypto, vault_key, sealed, 3); }, "UPDATE_REQUIRED", "a version-3 reader does not open it");
  Check(OpenCommand(crypto, vault_key, sealed, 4) == p.command, "a version-4 reader does");
  p.command = CommandOf("x2", Arr({tab}));
  Equal(Int(SealCommand(crypto, p), "minReaderVersion"), static_cast<int64_t>(2), "a plain tab does not raise it");
  // a snapshot of a state with a held tab or a device label is sealed with 4
  SnapshotParams sp;
  sp.vault_key = vault_key; sp.vault = vault; sp.device = p.device; sp.key = desktop; sp.up_to = 2; sp.key_epoch = 1; sp.membership_index = 1; sp.min_reader_version = 2; sp.device_seqs = Json::MakeObject();
  sp.state = At(At(At(LoadVector("open-tabs.json"), "states"), "valid").items()[0], "state");
  Equal(Int(SealSnapshot(crypto, sp), "minReaderVersion"), static_cast<int64_t>(4), "the core raises a snapshot of open tabs to reader version 4");
  crypto.Release(desktop.handle);

  // only a device can hold a tab: an op applied with no usable device name (never an envelope's) makes and moves nothing
  State state;
  int64_t seq = 0;
  auto apply = [&](const std::string& device, Json ops) {
    ApplyContext ctx; ctx.seq = ++seq; ctx.device = device; ctx.base_seq = seq - 1; ctx.min_reader_version = 4;
    ApplyCommand(&state, CommandOf("c" + std::to_string(seq), std::move(ops), 5), ctx);
  };
  Json plain = Obj({{"op", Json("node.create")}, {"id", Json("plain")}, {"type", Json("tab")}, {"parent", Json("today:home")}, {"pos", Json("a")}, {"content", Obj({{"url", Json("https://e/")}, {"title", Json("t")}})}});
  apply("desktop", Arr({Obj({{"op", Json("node.create")}, {"id", Json("prof")}, {"type", Json("profile")}, {"parent", Json("root")}, {"pos", Json("i")}, {"meta", Obj({{"name", Json("P")}})}}),
                        Obj({{"op", Json("node.create")}, {"id", Json("home")}, {"type", Json("space")}, {"parent", Json("prof")}, {"pos", Json("i")}, {"meta", Obj({{"name", Json("H")}})}}), plain}));
  Check(state.conflicts.empty() && state.nodes.count("plain") && !state.nodes.at("plain").held, "a Profile, a Space and a shared Today row");
  for (const std::string& nobody : {std::string(), std::string("a b")}) {
    Json create = plain; create.Set("id", Json("mine")); create.Set("hold", Json(true));
    apply(nobody, Arr({create}));
    Check(state.conflicts.size() == 1 && state.conflicts.back().code == "INVALID_OP" && !state.nodes.count("mine"), "a hold from the device [" + nobody + "] makes no tab");
    state.conflicts.clear();
    apply(nobody, Arr({Obj({{"op", Json("node.move")}, {"id", Json("plain")}, {"parent", Json("today:home")}, {"pos", Json("b")}, {"hold", Json(true)}})}));
    Check(state.conflicts.size() == 1 && state.conflicts.back().code == "INVALID_OP" && !state.nodes.at("plain").held && state.nodes.at("plain").pos == "a", "a hold-move from the device [" + nobody + "] moves nothing");
    state.conflicts.clear();
  }
}

// The limits on a device's open tabs where the vectors do not reach: OPEN_TABS_FULL wins over STATE_FULL when an op is past both (SPEC 6.10), and a snapshot's state is held
// to the same limits per device and in bytes, each device on its own.
Json TabCreate(const std::string& id, const std::string& parent, const std::string& pos, bool hold, const std::string& title = "t") {
  Json op = Obj({{"op", Json("node.create")}, {"id", Json(id)}, {"type", Json("tab")}, {"parent", Json(parent)}, {"pos", Json(pos)}, {"content", Obj({{"url", Json("https://example.com/" + id)}, {"title", Json(title)}})}});
  if (hold) op.Set("hold", Json(true));
  return op;
}
Json SpaceCreate(const std::string& id, const std::string& pos) {
  return Obj({{"op", Json("node.create")}, {"id", Json(id)}, {"type", Json("space")}, {"parent", Json("prof")}, {"pos", Json(pos)}, {"meta", Obj({{"name", Json(id)}})}});
}
std::string LastCode(const State& state) { return state.conflicts.empty() ? std::string("none") : state.conflicts.back().code; }

void OpenTabsLimits() {
  g_section = "open-tabs limits";
  State state;
  int64_t seq = 0;
  auto apply = [&](const std::string& device, Json ops) {
    state.conflicts.clear();  // so that LastCode is about this command and never an earlier one
    ApplyContext ctx; ctx.seq = ++seq; ctx.device = device; ctx.base_seq = seq - 1; ctx.min_reader_version = 4;
    ApplyCommand(&state, CommandOf("c" + std::to_string(seq), std::move(ops), 1000 + seq), ctx);
  };
  apply("desktop", Arr({Obj({{"op", Json("node.create")}, {"id", Json("prof")}, {"type", Json("profile")}, {"parent", Json("root")}, {"pos", Json("i")}, {"meta", Obj({{"name", Json("P")}})}}), SpaceCreate("home", "a"), SpaceCreate("work", "b")}));
  Json fill = Json::MakeArray();
  for (size_t i = 0; i < kHeldPerSpace; ++i) fill.Push(TabCreate("h" + std::to_string(i), "today:home", "a", true));
  apply("desktop", fill);
  apply("desktop", Arr({TabCreate("w0", "today:work", "a", true)}));
  Check(state.conflicts.empty(), "200 open tabs in one Space and one in another are accepted");
  apply("desktop", Arr({TabCreate("h200", "today:home", "a", true)}));
  Equal(LastCode(state), std::string("OPEN_TABS_FULL"), "the 201st open tab of a device in one Space");
  apply("phone", Arr({TabCreate("p0", "today:home", "a", true)}));
  Check(state.conflicts.empty(), "another device has its own 200 in the same Space");
  // the state as full as it may be: an op past both limits is OPEN_TABS_FULL, one past only the budget is STATE_FULL
  state.bytes = kStateBudget;
  apply("desktop", Arr({TabCreate("h201", "today:home", "a", true)}));
  Equal(LastCode(state), std::string("OPEN_TABS_FULL"), "a create past both the open-tab limit and the state budget is OPEN_TABS_FULL");
  apply("desktop", Arr({TabCreate("plain", "today:home", "a", false)}));
  Equal(LastCode(state), std::string("STATE_FULL"), "and past only the state budget it is STATE_FULL");
  apply("desktop", Arr({Obj({{"op", Json("node.move")}, {"id", Json("w0")}, {"parent", Json("today:home")}, {"pos", Json("zzzzzz")}})}));
  Equal(LastCode(state), std::string("OPEN_TABS_FULL"), "a move into a full Space that also grows the state is OPEN_TABS_FULL");
  apply("desktop", Arr({Obj({{"op", Json("node.setContent")}, {"id", Json("h0")}, {"content", Obj({{"url", Json("https://example.com/h0"), }, {"title", Json(std::string(500, 't'))}})}})}));
  Equal(LastCode(state), std::string("STATE_FULL"), "a longer title past the state budget is STATE_FULL (the device is within its limits)");
  state.bytes = 0; Measure(&state);

  // a snapshot's state: per device 500, 256 KiB, each device on its own
  auto node = [](const std::string& id, const std::string& type, const std::string& parent, Json extra) {
    Json n = Obj({{"id", Json(id)}, {"type", Json(type)}, {"parent", Json(parent)}, {"pos", Json("i")}});
    for (const auto& m : extra.members()) n.Set(m.first, m.second);
    return n;
  };
  auto space = [&](const std::string& id) { return node(id, "space", "prof", Obj({{"meta", Obj({{"name", Json(id)}})}})); };
  auto held_tab = [&](const std::string& id, const std::string& space_id, const std::string& device, size_t url_bytes) {
    return node(id, "tab", "today:" + space_id, Obj({{"content", Obj({{"url", Json("https://e/" + std::string(url_bytes, 'x'))}, {"title", Json("t")}})}, {"held", Obj({{"device", Json(device)}})}}));
  };
  auto state_of = [&](const std::vector<Json>& tabs) {
    Json nodes = Json::MakeArray();
    nodes.Push(node("prof", "profile", "root", Obj({{"meta", Obj({{"name", Json("P")}})}})));
    for (const char* id : {"s1", "s2", "s3", "s4"}) nodes.Push(space(id));
    for (const Json& t : tabs) nodes.Push(t);
    return Obj({{"v", Json(2)}, {"nodes", nodes}, {"collections", Json::MakeObject()}, {"tombstones", Arr({})}});
  };
  auto tabs_of = [&](const std::string& device, size_t count, size_t url_bytes, const std::string& prefix) {  // spread over the Spaces, at most 200 in each
    std::vector<Json> out;
    for (size_t i = 0; i < count; ++i) out.push_back(held_tab(prefix + std::to_string(1000 + i), std::string("s") + std::to_string(1 + i / 200), device, url_bytes));
    return out;
  };
  auto accepted = [&](const Json& st, const std::string& what) { try { ValidateSerializedState(st); Check(true, ""); } catch (const ProtocolError& e) { Fail(what + ": refused: " + e.what()); } };
  accepted(state_of(tabs_of("d1", kHeldPerDevice, 1, "a")), "500 open tabs of one device");
  Throws([&] { ValidateSerializedState(state_of(tabs_of("d1", kHeldPerDevice + 1, 1, "a"))); }, "BAD_SNAPSHOT", "501 open tabs of one device");
  {  // two devices at 500 each: the limit is per device (the Spaces each hold at most 200 of each device's)
    std::vector<Json> both = tabs_of("d1", kHeldPerDevice, 1, "a");
    for (const Json& t : tabs_of("d2", kHeldPerDevice, 1, "b")) both.push_back(t);
    accepted(state_of(both), "two devices at 500 open tabs each");
  }
  {  // the bytes: as many tabs of one size as fit in 256 KiB are valid, one more is not
    const size_t url_bytes = 5000;
    const Json one = held_tab("t1000", "s1", "d1", url_bytes);
    const int64_t per = static_cast<int64_t>(one.Get("id")->as_string().size() + one.Get("type")->as_string().size() + one.Get("parent")->as_string().size() + one.Get("pos")->as_string().size()) + 64 +
                        static_cast<int64_t>(CanonicalJson(*one.Get("content")).size() + CanonicalJson(*one.Get("held")).size());
    const size_t fit = static_cast<size_t>(kHeldBytesPerDevice / per);
    Check(per * static_cast<int64_t>(fit) <= kHeldBytesPerDevice && per * static_cast<int64_t>(fit + 1) > kHeldBytesPerDevice, "the test's tabs are sized to straddle the byte limit");
    accepted(state_of(tabs_of("d1", fit, url_bytes, "t")), std::to_string(fit) + " open tabs that fill 256 KiB");
    Throws([&] { ValidateSerializedState(state_of(tabs_of("d1", fit + 1, url_bytes, "t"))); }, "BAD_SNAPSHOT", std::to_string(fit + 1) + " open tabs that pass 256 KiB");
    std::vector<Json> two = tabs_of("d1", fit, url_bytes, "t");
    for (const Json& t : tabs_of("d2", fit, url_bytes, "u")) two.push_back(t);
    accepted(state_of(two), "each device may fill 256 KiB");
  }
  {  // the exact byte limit of a serialized state: one tab shorter than the limit is valid, one byte more is not (a node's size counts its `held`, SPEC 6.8)
    auto bytes_of = [](const Json& n) {
      int64_t b = static_cast<int64_t>(n.Get("id")->as_string().size() + n.Get("type")->as_string().size() + n.Get("parent")->as_string().size() + n.Get("pos")->as_string().size()) + 64;
      for (const char* g : {"meta", "content", "layout", "capture", "held"}) if (const Json* grp = n.Get(g)) b += static_cast<int64_t>(CanonicalJson(*grp).size());
      return b;
    };
    const size_t url_bytes = 5000;
    const int64_t per = bytes_of(held_tab("t1000", "s1", "d1", url_bytes)), bare = bytes_of(held_tab("t1000", "s1", "d1", 0));
    size_t fit = static_cast<size_t>(kHeldBytesPerDevice / per);
    int64_t rest = kHeldBytesPerDevice - per * static_cast<int64_t>(fit);
    if (rest < bare) { --fit; rest += per; }
    std::vector<Json> exact = tabs_of("d1", fit, url_bytes, "t");
    exact.push_back(held_tab("z1000", "s1", "d1", static_cast<size_t>(rest - bare)));
    int64_t total = 0;
    for (const Json& t : exact) total += bytes_of(t);
    Equal(total, kHeldBytesPerDevice, "the test's open tabs add up to exactly 256 KiB");
    accepted(state_of(exact), "open tabs of exactly 256 KiB");
    exact.back() = held_tab("z1000", "s1", "d1", static_cast<size_t>(rest - bare) + 1);
    Throws([&] { ValidateSerializedState(state_of(exact)); }, "BAD_SNAPSHOT", "open tabs of 256 KiB and one byte");
  }
  // the version a state needs: open tabs 4, a capture only 3, neither 2
  Equal(RequiredStateReaderVersion(state_of(tabs_of("d1", 1, 1, "a"))), static_cast<int64_t>(4), "a state with one open tab and no device label needs reader version 4");
  {
    const Json capture = Obj({{"hash", Json(std::string(64, 'a'))}, {"bytes", Json(100)}, {"key", Json(std::string(43, 'A') + "=")}, {"capturedAt", Json(int64_t{1800000000000})}, {"mode", Json("page")}});
    Json pin = node("pin1", "pin", "s1", Obj({{"content", Obj({{"url", Json("https://e/")}, {"title", Json("t")}})}, {"capture", capture}}));
    Equal(RequiredStateReaderVersion(state_of({pin})), static_cast<int64_t>(3), "a state with a capture and no open tab needs reader version 3");
    std::vector<Json> both = tabs_of("d1", 1, 1, "a");
    both.push_back(pin);
    Equal(RequiredStateReaderVersion(state_of(both)), static_cast<int64_t>(4), "and with an open tab too, 4");
    Equal(RequiredStateReaderVersion(state_of({})), static_cast<int64_t>(2), "and with neither, 2");
  }
  {  // only a tab is an open tab: a split under Today is not
    auto split_state = [&](bool held_split) {
      Json split = node("sp", "split", "today:s1", Obj({{"layout", Obj({{"orientation", Json("horizontal")}, {"children", Arr({Json("m1"), Json("m2")})}, {"ratios", Arr({Json(5000), Json(5000)})}, {"focus", Json("m1")}})}}));
      if (held_split) split.Set("held", Obj({{"device", Json("d1")}}));
      Json a = node("m1", "tab", "sp", Obj({{"content", Obj({{"url", Json("https://e/1")}, {"title", Json("t")}})}}));
      Json b = node("m2", "tab", "sp", Obj({{"content", Obj({{"url", Json("https://e/2")}, {"title", Json("t")}})}}));
      b.Set("pos", Json("j"));
      return state_of({split, a, b});
    };
    accepted(split_state(false), "a split of two tabs under Today");
    Throws([&] { ValidateSerializedState(split_state(true)); }, "BAD_SNAPSHOT", "a split under Today that is held");
  }
}

// The time of the commands below (at namespace scope: GCC refuses a local variable in a lambda's default argument).
constexpr int64_t kOpenTabsLimitsAt = 7;

// The byte limit of one device's open tabs to the byte, and what a holder's own ops do to `held`.
void OpenTabsExactLimits() {
  g_section = "open-tabs exact limits";
  State state;
  int64_t seq = 0;
  constexpr int64_t kAt = kOpenTabsLimitsAt;
  auto apply = [&](const std::string& device, Json ops, int64_t at = kOpenTabsLimitsAt) {
    state.conflicts.clear();  // so that LastCode is about this command and never an earlier one
    ApplyContext ctx; ctx.seq = ++seq; ctx.device = device; ctx.base_seq = seq - 1; ctx.min_reader_version = 4;
    ApplyCommand(&state, CommandOf("c" + std::to_string(seq), std::move(ops), at), ctx);
  };
  auto url_of = [](size_t extra) { return "https://e/" + std::string(extra, 'x'); };
  auto bytes_of = [&](const std::string& id, size_t extra) {  // the size SPEC 6.8 gives a held tab under today:home, from the pieces, not from the reducer
    const Json content = Obj({{"url", Json(url_of(extra))}, {"title", Json("t")}});
    const Json held = Obj({{"device", Json("desktop")}, {"at", Json(kAt)}});
    return static_cast<int64_t>(id.size() + 3 + std::string("today:home").size() + 1) + 64 + static_cast<int64_t>(CanonicalJson(content).size() + CanonicalJson(held).size());
  };
  auto create = [&](const std::string& id, size_t extra) {
    return Obj({{"op", Json("node.create")}, {"id", Json(id)}, {"type", Json("tab")}, {"parent", Json("today:home")}, {"pos", Json("a")}, {"content", Obj({{"url", Json(url_of(extra))}, {"title", Json("t")}})}, {"hold", Json(true)}});
  };
  auto set_url = [&](const std::string& id, size_t extra) {
    return Obj({{"op", Json("node.setContent")}, {"id", Json(id)}, {"content", Obj({{"url", Json(url_of(extra))}, {"title", Json("t")}})}});
  };
  apply("desktop", Arr({Obj({{"op", Json("node.create")}, {"id", Json("prof")}, {"type", Json("profile")}, {"parent", Json("root")}, {"pos", Json("i")}, {"meta", Obj({{"name", Json("P")}})}}), SpaceCreate("home", "a")}));
  const size_t big = 5000;
  const int64_t per = bytes_of("k1000", big), bare = bytes_of("z1000", 0);
  size_t fit = static_cast<size_t>(kHeldBytesPerDevice / per);
  int64_t rest = kHeldBytesPerDevice - per * static_cast<int64_t>(fit);
  if (rest < bare) { --fit; rest += per; }
  const size_t last = static_cast<size_t>(rest - bare);
  Json ops = Json::MakeArray();
  for (size_t i = 0; i < fit; ++i) ops.Push(create("k" + std::to_string(1000 + i), big));
  ops.Push(create("z1000", last));
  apply("desktop", ops);
  Check(state.conflicts.empty(), "open tabs that add up to exactly 256 KiB are all accepted");
  int64_t held_total = 0;
  for (const auto& kv : state.nodes) if (kv.second.held) held_total += kv.second.size;
  Equal(held_total, kHeldBytesPerDevice, "and the reducer sizes them as SPEC 6.8 says, `held` included");
  apply("desktop", Arr({set_url("z1000", last)}));
  Check(state.conflicts.empty(), "rewriting one to the same size is accepted");
  apply("desktop", Arr({set_url("z1000", last + 1)}));
  Equal(LastCode(state), std::string("OPEN_TABS_FULL"), "one byte more in one of them is OPEN_TABS_FULL");
  apply("desktop", Arr({create("z1001", 0)}));
  Equal(LastCode(state), std::string("OPEN_TABS_FULL"), "another open tab of the device is OPEN_TABS_FULL");
  apply("phone", Arr({create("p1000", 0)}));
  Check(state.conflicts.empty(), "another device is not held to this device's bytes");
  const Json capture = Obj({{"hash", Json(std::string(64, 'a'))}, {"bytes", Json(100)}, {"key", Json(std::string(43, 'A') + "=")}, {"capturedAt", Json(int64_t{1800000000000})}, {"mode", Json("page")}});
  const Json set_capture = Obj({{"op", Json("node.setCapture")}, {"id", Json("z1000")}, {"capture", capture}});
  apply("desktop", Arr({set_capture}));
  Equal(LastCode(state), std::string("OPEN_TABS_FULL"), "a capture on an open tab counts against the bytes too");
  // with the whole state at its budget as well, the open-tab limit is still the one reported
  Measure(&state);
  const int64_t real_bytes = state.bytes;
  state.bytes = kStateBudget;
  apply("desktop", Arr({set_url("z1000", last + 1)}));
  Equal(LastCode(state), std::string("OPEN_TABS_FULL"), "a longer address past both limits is OPEN_TABS_FULL");
  apply("desktop", Arr({set_capture}));
  Equal(LastCode(state), std::string("OPEN_TABS_FULL"), "a capture past both limits is OPEN_TABS_FULL");
  state.bytes = real_bytes;
  // what shrinks always applies, and its holder stamps it: held.at is the command's time for a content change and a capture, kept when the command has none
  apply("desktop", Arr({set_url("z1000", 0)}), 11);
  Check(state.nodes.at("z1000").held->Get("at")->as_int() == 11, "a content change by the holder sets held.at to the command's time");
  apply("desktop", Arr({set_capture}), 13);
  Check(state.nodes.at("z1000").capture && state.nodes.at("z1000").held->Get("at")->as_int() == 13, "a capture set by the holder does too");
  apply("desktop", Arr({set_url("z1000", 1)}), -1);
  Check(state.nodes.at("z1000").held->Get("at")->as_int() == 13, "a command with no time keeps held.at");
  apply("phone", Arr({set_capture}), 99);
  Equal(LastCode(state), std::string("NOT_OWNER"), "another device's capture of an open tab is NOT_OWNER");
  Check(state.nodes.at("z1000").held->Get("at")->as_int() == 13, "and changes nothing");
}

// A command's `at` is a safe integer of milliseconds, 0 to 2^53-1, as the reference checks (Number.isSafeInteger). A parsed command can never carry more, but one built in memory can:
// it must be INVALID_COMMAND and make nothing (it used to be accepted, copied into `held`, and then made the state impossible to measure: BAD_JSON). Not a vector: the
// vector files are parsed, and the parser refuses these numbers.
void OpenTabsTimestamps() {
  g_section = "open-tabs timestamps";
  State state;
  int64_t seq = 0;
  auto apply = [&](Json command) {
    state.conflicts.clear();
    ApplyContext ctx; ctx.seq = ++seq; ctx.device = "desktop"; ctx.base_seq = seq - 1; ctx.min_reader_version = 4;
    try { ApplyCommand(&state, command, ctx); return true; }
    catch (const std::exception& e) { Fail(std::string("ApplyCommand threw: ") + e.what()); return false; }
  };
  apply(CommandOf("c0", Arr({Obj({{"op", Json("node.create")}, {"id", Json("prof")}, {"type", Json("profile")}, {"parent", Json("root")}, {"pos", Json("i")}, {"meta", Obj({{"name", Json("P")}})}}), SpaceCreate("home", "a")})));
  Check(state.conflicts.empty(), "a Profile and a Space");
  auto create = [&](const std::string& id, bool hold, Json at) {
    Json c = CommandOf("t-" + id, Arr({TabCreate(id, "today:home", "a", hold)}));
    c.Set("at", std::move(at));
    return c;
  };
  auto refused = [&](const std::string& id, bool hold, Json at, const std::string& what) {
    const bool ran = apply(create(id, hold, std::move(at)));
    Check(ran && state.conflicts.size() == 1 && state.conflicts[0].code == "INVALID_COMMAND" && state.conflicts[0].op == -1 && state.conflicts[0].seq == seq && !state.nodes.count(id),
          what + ": the command is INVALID_COMMAND and makes nothing");
  };
  refused("a1", true, Json(kMaxSafeInteger + 1), "an open tab with at = 2^53");
  Equal(state.last_seq, seq, "a refused command still uses its seq");
  refused("a2", true, Json(kMaxSafeInteger + 2), "at = 2^53 + 1");
  refused("a3", true, Json(std::numeric_limits<int64_t>::max()), "at = the largest int64");
  refused("a4", true, Json(-1), "a negative time");
  refused("a5", true, Json("1800000000000"), "a time written as text");
  refused("a6", true, Json(true), "a time that is a boolean");
  refused("a7", true, Json(), "a time that is null");
  refused("a8", false, Json(kMaxSafeInteger + 1), "a tab that is not held, with at = 2^53");  // the bound is the command's, not the open tab's
  apply(create("ok1", true, Json(kMaxSafeInteger)));
  Check(state.conflicts.empty() && state.nodes.count("ok1") && state.nodes.at("ok1").held && state.nodes.at("ok1").held->Get("at")->as_int() == kMaxSafeInteger, "at = 2^53-1 is accepted and held.at is 2^53-1");
  try { ValidateSerializedState(SerializeState(state)); Measure(&state); Check(CanonicalJson(SerializeState(state)).size() > 0, "and the state serializes, measures and validates"); }
  catch (const std::exception& e) { Fail(std::string("the state with at = 2^53-1 does not serialize and measure: ") + e.what()); }
  apply(create("ok2", true, Json(0)));
  Check(state.conflicts.empty() && state.nodes.count("ok2") && state.nodes.at("ok2").held->Get("at")->as_int() == 0, "at = 0 is accepted");
}

// Whatever the Hub orders, from whichever device, open tabs stay directly under Today, only their device changes them, and the state's size stays what a fresh measure says
// (the Node suite's random test; this one draws its own numbers).
void OpenTabsProperties() {
  g_section = "open-tabs properties";
  uint64_t seed = 7;
  auto rnd = [&](uint64_t n) { seed = (seed * 6364136223846793005ULL + 1442695040888963407ULL); return (seed >> 33) % n; };
  const std::vector<std::string> devices = {"d1", "d2", "d3"};
  State state;
  ApplyContext first; first.seq = 1; first.device = "d1"; first.min_reader_version = 4;
  ApplyCommand(&state, CommandOf("c0", Arr({Obj({{"op", Json("node.create")}, {"id", Json("prof")}, {"type", Json("profile")}, {"parent", Json("root")}, {"pos", Json("i")}, {"meta", Obj({{"name", Json("P")}})}}),
                                           Obj({{"op", Json("node.create")}, {"id", Json("home")}, {"type", Json("space")}, {"parent", Json("prof")}, {"pos", Json("a")}, {"meta", Obj({{"name", Json("home")}})}}),
                                           Obj({{"op", Json("node.create")}, {"id", Json("work")}, {"type", Json("space")}, {"parent", Json("prof")}, {"pos", Json("b")}, {"meta", Obj({{"name", Json("work")}})}})})), first);
  const std::vector<std::string> parents = {"today:home", "today:work", "home", "work", "archive:home", "trash", "fav:prof"};
  auto view = [](const Node& n) { return Obj({{"type", Json(n.type)}, {"parent", Json(n.parent)}, {"pos", Json(n.pos)}, {"content", n.content ? *n.content : Json()}, {"held", n.held ? *n.held : Json()}}); };
  int64_t checked = 0, refused_foreign = 0, held_creates = 0, held_moves = 0, own_writes = 0, own_closes = 0;
  for (int64_t seq = 2; seq < 1500; ++seq) {
    const std::string device = devices[rnd(3)];
    // creates and moves most often, a forget (which empties a device) only now and then; one in ten is a held create of a fresh id under Today (the others meet ids that are mostly taken)
    const uint64_t pick = rnd(100);
    const bool fresh = pick < 10;
    const std::string id = fresh ? "f" + std::to_string(seq) : "n" + std::to_string(rnd(30));  // few ids: most ops meet a tab that exists, often another device's
    const std::string parent = fresh ? (rnd(2) ? "today:home" : "today:work") : parents[rnd(parents.size())];
    const std::string pos(1, "abcdefgh"[rnd(8)]);
    const Json content = Obj({{"url", Json("https://e/" + id)}, {"title", Json("t")}});
    Json op;
    switch (fresh ? 0 : pick < 40 ? 0 : pick < 65 ? 1 : pick < 80 ? 2 : pick < 83 ? 3 : pick < 98 ? 4 : 5) {
      case 0: op = Obj({{"op", Json("node.create")}, {"id", Json(id)}, {"type", Json(fresh || rnd(2) ? "tab" : "pin")}, {"parent", Json(parent)}, {"pos", Json(pos)}, {"content", content}}); if (fresh || rnd(2)) op.Set("hold", Json(true)); break;
      case 1: op = Obj({{"op", Json("node.move")}, {"id", Json(id)}, {"parent", Json(parent)}, {"pos", Json(pos)}}); if (rnd(2)) op.Set("hold", Json(true)); break;
      case 2: op = Obj({{"op", Json("node.setContent")}, {"id", Json(id)}, {"content", Obj({{"url", Json("https://e/" + id + "/" + std::to_string(seq))}, {"title", Json("t")}})}}); break;
      case 3: op = Obj({{"op", Json("node.trash")}, {"id", Json(id)}}); break;
      case 4: op = Obj({{"op", Json("tab.close")}, {"id", Json(id)}}); break;
      default: op = Obj({{"op", Json("tab.forget")}, {"device", Json(devices[rnd(3)])}}); break;
    }
    const std::string kind = op.Get("op")->as_string();
    std::optional<Json> before;
    std::string holder;
    auto it = state.nodes.find(id);
    if (it != state.nodes.end() && it->second.held) { before = view(it->second); holder = it->second.held->Get("device")->as_string(); }
    ApplyContext ctx; ctx.seq = seq; ctx.device = device; ctx.base_seq = seq - 1; ctx.min_reader_version = 4;
    const bool existed = state.nodes.count(id) > 0;
    ApplyCommand(&state, CommandOf("c" + std::to_string(seq), Arr({op}), seq), ctx);
    auto after = state.nodes.find(id);
    // what the run really exercised (a count of zero here once went unnoticed): held creates and moves that applied, the holder's own writes and closes
    if (kind == "node.create" && op.Has("hold") && !existed && after != state.nodes.end() && after->second.held && after->second.held->Get("device")->as_string() == device) ++held_creates;
    if (kind == "node.move" && op.Has("hold") && existed && after != state.nodes.end() && after->second.held && after->second.held->Get("device")->as_string() == device && after->second.parent == op.Get("parent")->as_string()) ++held_moves;
    if (before && holder == device && (kind == "node.move" || kind == "node.setContent" || kind == "node.trash")) ++own_writes;
    if (before && holder == device && kind == "tab.close" && after == state.nodes.end()) ++own_closes;
    if (before && holder != device && kind != "tab.forget") {
      ++refused_foreign;
      if (after == state.nodes.end() || !(view(after->second) == *before)) Fail("seq " + std::to_string(seq) + ": " + device + " changed " + id + ", which " + holder + " has open (" + kind + ")");
    }
    for (const auto& kv : state.nodes)
      if (kv.second.held && !(kv.second.type == "tab" && kv.second.parent.rfind("today:", 0) == 0)) { Fail("seq " + std::to_string(seq) + ": " + kv.first + " is held at " + kv.second.parent); break; }
    if (seq % 100 == 0) { State fresh = state; Measure(&fresh); Equal(fresh.bytes, state.bytes, "seq " + std::to_string(seq) + ": the incremental state size equals a fresh measure"); }
    ++checked;
  }
  Check(checked == 1498 && refused_foreign > 20, "the random run exercised other devices' tabs (" + std::to_string(refused_foreign) + " attempts)");
  Check(held_creates >= 15 && held_moves >= 15 && own_writes >= 15 && own_closes >= 5,
        "the random run drew held creates (" + std::to_string(held_creates) + "), held moves (" + std::to_string(held_moves) + "), writes by the holder (" + std::to_string(own_writes) + ") and closes (" + std::to_string(own_closes) + ")");
  try { ValidateSerializedState(SerializeState(state)); Check(true, ""); } catch (const ProtocolError& e) { Fail(std::string("the random run's state is not a valid snapshot state: ") + e.what()); }
}

}  // namespace

int main() {
  OpenSslCrypto provider;
  try {
    const Crypto crypto(provider.table());
    CanonicalJsonVectors(crypto);
    PositionVectors();
    EnvelopeVectors(crypto);
    HpkeVectors(crypto);
    MembershipVectors(crypto);
    ReducerVectors(crypto);
    RebaseVectors(crypto);
    OpenTabsVectors(crypto);
    OpenTabsOpRules(crypto);
    OpenTabsLimits();
    OpenTabsExactLimits();
    OpenTabsTimestamps();
    OpenTabsProperties();
    crescent::sync::testing::RunMoreVectors(crypto);
  } catch (const ProtocolError& e) {
    Fail(std::string("unexpected ProtocolError ") + e.code() + ": " + e.what());
  } catch (const std::exception& e) {
    Fail(std::string("unexpected exception: ") + e.what());
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
