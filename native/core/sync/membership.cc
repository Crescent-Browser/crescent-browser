// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/membership.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "native/core/sync/envelope.h"

namespace crescent::sync {

const char kZeroHash[] = "0000000000000000000000000000000000000000000000000000000000000000";

namespace {
bool Contains(std::initializer_list<const char*> list, const std::string& s) {
  for (const char* x : list) if (s == x) return true;
  return false;
}
bool Hex64(const std::string& s) {
  if (s.size() != 64) return false;
  for (char c : s) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}
std::vector<std::string> Fields(const std::string& type) {
  if (type == "vault.create") return {"v", "type", "vault", "index", "prev", "epoch", "signer", "device", "publicKey", "role", "nonce", "signature"};
  if (type == "member.add") return {"v", "type", "vault", "index", "prev", "epoch", "signer", "device", "publicKey", "role", "wrap", "signature"};
  if (type == "member.revoke") return {"v", "type", "vault", "index", "prev", "epoch", "signer", "device", "wraps", "signature"};
  return {};
}
std::string StrAt(const Json& o, const char* key) { const Json* v = o.Get(key); return v && v->is_string() ? v->as_string() : std::string(); }
}  // namespace

std::string VaultIdOf(const Crypto& crypto, const Bytes& founder_public_key, const Bytes& nonce) {
  Bytes data = ToBytes(std::string("crescent/v2/vault"));
  data.push_back(0);
  Append(&data, founder_public_key);
  Append(&data, nonce);
  Bytes digest = crypto.Sha256(data);
  digest.resize(16);
  return Base64Url(digest);
}

std::string DeviceIdOf(const Crypto& crypto, const Bytes& public_key) {
  Bytes digest = crypto.Sha256(public_key);
  digest.resize(16);
  return Base64Url(digest);
}

Bytes RecordSigningBytes(const Json& record) {
  Json copy = record;
  copy.Erase("signature");
  Bytes out = ToBytes("crescent/v2/member");
  out.push_back(0);
  Append(&out, CanonicalJson(copy));
  return out;
}
std::string RecordHash(const Crypto& crypto, const Json& record) { return Hex(crypto.Sha256(ToBytes(CanonicalJson(record)))); }

Bytes WrapInfo(const std::string& vault, int64_t epoch, const std::string& device) {
  Json body = Json::MakeObject();
  body.Set("vault", vault); body.Set("epoch", epoch); body.Set("device", device);
  Bytes out = ToBytes("crescent/v2/wrap");
  out.push_back(0);
  Append(&out, CanonicalJson(body));
  return out;
}

std::string WrapVaultKey(const Crypto& crypto, const std::string& vault, int64_t epoch, const std::string& device, const Bytes& public_key,
                         const Bytes& vault_key, const KeyPair* ephemeral) {
  return Base64(crypto.HpkeSeal(public_key, WrapInfo(vault, epoch, device), Bytes(), vault_key, ephemeral));
}
Bytes UnwrapVaultKey(const Crypto& crypto, const std::string& vault, int64_t epoch, const std::string& device, const KeyPair& key, const std::string& wrap) {
  return crypto.HpkeOpen(key.handle, key.public_key, WrapInfo(vault, epoch, device), Bytes(), DecodeBase64(wrap, kWrapBytes, kWrapBytes));
}

Json SignRecord(const Crypto& crypto, Json record, const KeyPair& signer) {
  record.Erase("signature");
  const Bytes sig = crypto.Sign(signer.handle, RecordSigningBytes(record));
  record.Set("signature", Base64(sig));
  return record;
}

Json CreateRecord(const Crypto& crypto, const KeyPair& key, const Bytes& nonce_in) {
  const std::string device = DeviceIdOf(crypto, key.public_key);
  const Bytes nonce = nonce_in.empty() ? crypto.Random(16) : nonce_in;
  Json r = Json::MakeObject();
  r.Set("v", 2); r.Set("type", "vault.create"); r.Set("vault", VaultIdOf(crypto, key.public_key, nonce)); r.Set("index", 1); r.Set("prev", kZeroHash); r.Set("epoch", 1);
  r.Set("signer", device); r.Set("device", device); r.Set("publicKey", Base64(key.public_key)); r.Set("role", "member"); r.Set("nonce", Base64(nonce));
  return SignRecord(crypto, std::move(r), key);
}

Json AddRecord(const Crypto& crypto, const AddParams& p) {
  const std::string signer = DeviceIdOf(crypto, p.signer.public_key);
  const std::string device = DeviceIdOf(crypto, p.public_key);
  Json r = Json::MakeObject();
  r.Set("v", 2); r.Set("type", "member.add"); r.Set("vault", p.vault); r.Set("index", p.index); r.Set("prev", RecordHash(crypto, p.prev)); r.Set("epoch", p.epoch);
  r.Set("signer", signer); r.Set("device", device); r.Set("publicKey", Base64(p.public_key)); r.Set("role", p.role);
  r.Set("wrap", WrapVaultKey(crypto, p.vault, p.epoch, device, p.public_key, p.vault_key, p.ephemeral));
  return SignRecord(crypto, std::move(r), p.signer);
}

Json RevokeRecord(const Crypto& crypto, const std::string& vault, const Json& prev, int64_t index, int64_t new_epoch, const KeyPair& signer,
                  const std::string& device, const std::vector<RevokeTarget>& remaining, const Bytes& new_vault_key) {
  std::vector<RevokeTarget> sorted = remaining;
  std::sort(sorted.begin(), sorted.end(), [](const RevokeTarget& a, const RevokeTarget& b) { return a.device < b.device; });
  Json wraps = Json::MakeArray();
  for (const RevokeTarget& t : sorted) {
    Json w = Json::MakeObject();
    w.Set("device", t.device);
    w.Set("wrap", WrapVaultKey(crypto, vault, new_epoch, t.device, t.public_key, new_vault_key));
    wraps.Push(std::move(w));
  }
  Json r = Json::MakeObject();
  r.Set("v", 2); r.Set("type", "member.revoke"); r.Set("vault", vault); r.Set("index", index); r.Set("prev", RecordHash(crypto, prev)); r.Set("epoch", new_epoch);
  r.Set("signer", DeviceIdOf(crypto, signer.public_key)); r.Set("device", device); r.Set("wraps", std::move(wraps));
  return SignRecord(crypto, std::move(r), signer);
}

void CheckRecordShape(const Crypto& crypto, const Json& r) {
  auto bad = [](const char* why) { throw ProtocolError("BAD_MEMBERSHIP", why); };
  if (!r.is_object()) bad("type");
  const Json* type = r.Get("type");
  if (!type || !type->is_string()) bad("type");
  const std::vector<std::string> fields = Fields(type->as_string());
  if (fields.empty()) bad("type");
  if (r.members().size() != fields.size()) bad("fields");
  for (const auto& m : r.members()) if (std::find(fields.begin(), fields.end(), m.first) == fields.end()) bad("fields");
  const Json* v = r.Get("v");
  if (!v->is_int() || v->as_int() != 2 || !r.Get("vault")->is_string() || !Id22Ok(r.Get("vault")->as_string()) || !r.Get("signer")->is_string() ||
      !Id22Ok(r.Get("signer")->as_string()) || !r.Get("device")->is_string() || !Id22Ok(r.Get("device")->as_string())) bad("ids");
  const Json* index = r.Get("index");
  const Json* epoch = r.Get("epoch");
  const Json* prev = r.Get("prev");
  if (!index->is_int() || index->as_int() < 1 || !epoch->is_int() || epoch->as_int() < 1 || !prev->is_string() || !Hex64(prev->as_string())) bad("numbers");
  if (!r.Get("signature")->is_string()) bad("signature");
  try { DecodeBase64(r.Get("signature")->as_string(), 64, 64); } catch (const ProtocolError&) { bad("signature"); }
  if (type->as_string() != "member.revoke") {
    const Json* role = r.Get("role");
    if (!role->is_string() || !Contains({"member", "recovery"}, role->as_string())) bad("role");
    const Json* pub = r.Get("publicKey");
    if (!pub->is_string()) bad("publicKey");
    Bytes key;
    try { key = DecodeBase64(pub->as_string(), 65, 65); } catch (const ProtocolError&) { bad("publicKey"); }
    if (!crypto.ValidPublicKey(key)) bad("publicKey");
  }
  if (type->as_string() == "vault.create") {
    const Json* nonce = r.Get("nonce");
    if (!nonce->is_string()) bad("nonce");
    try { DecodeBase64(nonce->as_string(), 16, 16); } catch (const ProtocolError&) { bad("nonce"); }
  }
  if (type->as_string() == "member.add") {
    const Json* wrap = r.Get("wrap");
    if (!wrap->is_string()) bad("wrap");
    try { DecodeBase64(wrap->as_string(), kWrapBytes, kWrapBytes); } catch (const ProtocolError&) { bad("wrap"); }
  }
  if (type->as_string() == "member.revoke") {
    const Json* wraps = r.Get("wraps");
    if (!wraps->is_array() || wraps->items().empty() || wraps->items().size() > kMaxActiveMembers) bad("wraps");
    for (const Json& w : wraps->items()) {
      if (!w.is_object() || w.members().size() != 2 || !w.Get("device") || !w.Get("wrap") || !w.Get("device")->is_string() || !Id22Ok(w.Get("device")->as_string()) || !w.Get("wrap")->is_string()) bad("wraps");
      try { DecodeBase64(w.Get("wrap")->as_string(), kWrapBytes, kWrapBytes); } catch (const ProtocolError&) { bad("wraps"); }
    }
  }
}

Chain ApplyRecord(const Crypto& crypto, const Chain* state, const Json& r) {
  CheckRecordShape(crypto, r);
  auto bad = [](const char* why, const char* code = "BAD_MEMBERSHIP") { throw ProtocolError(code, why); };
  const std::string type = r.Get("type")->as_string();
  Bytes pub;
  if (r.Has("publicKey")) pub = DecodeBase64(r.Get("publicKey")->as_string(), 65, 65);
  const std::string device = r.Get("device")->as_string();
  const std::string signer_id = r.Get("signer")->as_string();
  const std::string role = r.Has("role") ? r.Get("role")->as_string() : std::string();
  const int64_t index = r.Get("index")->as_int(), epoch = r.Get("epoch")->as_int();
  const Bytes signature = DecodeBase64(r.Get("signature")->as_string(), 64, 64);
  if (type == "vault.create") {
    if (state) bad("vault exists");
    if (index != 1 || r.Get("prev")->as_string() != kZeroHash || epoch != 1 || role != "member" || signer_id != device || DeviceIdOf(crypto, pub) != device) bad("founding record");
    if (VaultIdOf(crypto, pub, DecodeBase64(r.Get("nonce")->as_string(), 16, 16)) != r.Get("vault")->as_string()) bad("the vault id is not derived from the founder key and nonce");
    if (!crypto.Verify(pub, RecordSigningBytes(r), signature)) bad("signature", "BAD_SIGNATURE");
    Chain c;
    c.vault = r.Get("vault")->as_string(); c.epoch = 1; c.index = 1; c.head = RecordHash(crypto, r);
    c.members[device] = Member{pub, "member", true};
    return c;
  }
  if (!state) bad("first record must create the vault");
  if (r.Get("vault")->as_string() != state->vault || index != state->index + 1 || r.Get("prev")->as_string() != state->head) bad("chain link");
  auto signer_it = state->members.find(signer_id);
  if (signer_it == state->members.end()) bad("signer is not a member", "UNAUTHORIZED");
  const Member& signer = signer_it->second;
  if (!signer.active) bad("signer was revoked", "DEVICE_REVOKED");
  if (!crypto.Verify(signer.public_key, RecordSigningBytes(r), signature)) bad("signature", "BAD_SIGNATURE");
  Chain next = *state;
  next.index = index;
  next.head = RecordHash(crypto, r);
  size_t active = 0;
  bool recovery_active = false;
  size_t members_active = 0;
  for (const auto& kv : state->members) {
    if (!kv.second.active) continue;
    ++active;
    if (kv.second.role == "recovery") recovery_active = true;
    if (kv.second.role == "member") ++members_active;
  }
  if (type == "member.add") {
    if (epoch != state->epoch) bad("epoch");
    if (state->members.count(device) || DeviceIdOf(crypto, pub) != device) bad("device");
    if (active >= (signer.role == "recovery" ? kRecoveryAddLimit : kOrdinaryAddLimit)) bad("too many active devices");
    if (signer.role == "recovery" && role != "member") bad("recovery key may only restore a member");
    if (role == "recovery" && recovery_active) bad("one recovery key at a time");
    if (role == "member" && members_active >= 1 && signer.role != "recovery" && !recovery_active) bad("Recovery Kit required before a second device", "RECOVERY_REQUIRED");
    next.members[device] = Member{pub, role, true};
  } else {
    if (signer.role == "recovery") bad("recovery key may not revoke");
    auto target = state->members.find(device);
    if (target == state->members.end() || !target->second.active) bad("target not active");
    if (epoch != state->epoch + 1) bad("epoch");
    next.members[device].active = false;
    std::vector<std::string> remaining, wrapped;
    for (const auto& kv : next.members) if (kv.second.active) remaining.push_back(kv.first);
    bool writer_left = false;
    for (const auto& kv : next.members) if (kv.second.active && kv.second.role == "member") writer_left = true;
    if (!writer_left) bad("a revocation must leave a member that can write");
    std::sort(remaining.begin(), remaining.end());
    for (const Json& w : r.Get("wraps")->items()) wrapped.push_back(w.Get("device")->as_string());
    if (wrapped != remaining) bad("wraps must cover exactly the remaining devices");
    next.epoch = epoch;
  }
  return next;
}

Chain VerifyChain(const Crypto& crypto, const std::vector<Json>& records) {
  std::optional<Chain> state;
  for (const Json& r : records) state = ApplyRecord(crypto, state ? &*state : nullptr, r);
  if (!state) throw ProtocolError("BAD_MEMBERSHIP", "empty chain");
  return *state;
}

std::optional<std::string> WrapFor(const std::vector<Json>& records, const std::string& device, int64_t epoch) {
  for (const Json& r : records) {
    const std::string type = StrAt(r, "type");
    if (type == "member.add" && StrAt(r, "device") == device && r.Get("epoch")->as_int() == epoch) return r.Get("wrap")->as_string();
    if (type == "member.revoke" && r.Get("epoch")->as_int() == epoch) {
      for (const Json& w : r.Get("wraps")->items()) if (w.Get("device")->as_string() == device) return w.Get("wrap")->as_string();
    }
  }
  return std::nullopt;
}

}  // namespace crescent::sync
