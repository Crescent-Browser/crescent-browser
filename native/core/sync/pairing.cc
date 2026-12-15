// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/pairing.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>

#include "native/core/sync/envelope.h"

namespace crescent::sync {
namespace {

Bytes Labeled(const char* label, const Json& body) {
  Bytes out = ToBytes(label);
  out.push_back(0);
  Append(&out, CanonicalJson(body));
  return out;
}
[[noreturn]] void BadQr(const std::string& why) { throw ProtocolError("BAD_QR", "bad pairing payload: " + why); }
[[noreturn]] void BadApproval(const std::string& why) { throw ProtocolError("BAD_APPROVAL", why); }

}  // namespace

Bytes PairKey(const Crypto& crypto, const Bytes& secret, const std::string& vault) {
  return crypto.Hkdf(secret, ToBytes(vault), ToBytes("crescent/v2/pair"), 32);
}

std::string QrText(const Json& payload) { return "crescent-pair://v2?d=" + Base64Url(ToBytes(CanonicalJson(payload))); }

Json ParseQr(const Crypto& crypto, const std::string& raw) {
  size_t a = 0, b = raw.size();
  while (a < b && std::isspace(static_cast<unsigned char>(raw[a]))) ++a;
  while (b > a && std::isspace(static_cast<unsigned char>(raw[b - 1]))) --b;
  const std::string text = raw.substr(a, b - a);
  static const std::string kPrefix = "crescent-pair://v2?d=";
  if (text.compare(0, kPrefix.size(), kPrefix) != 0 || text.size() == kPrefix.size()) throw ProtocolError("BAD_QR", "not a Crescent pairing code");
  const std::string data = text.substr(kPrefix.size());
  for (unsigned char c : data) if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) throw ProtocolError("BAD_QR", "not a Crescent pairing code");
  Json p;
  try { p = ParseJson(ToString(DecodeBase64Url(data))); } catch (const ProtocolError&) { BadQr("not canonical JSON"); }
  if (!p.is_object()) BadQr("not an object");
  if (p.members().size() != 6) BadQr("fields");
  for (const char* k : {"v", "vault", "hub", "s", "exp", "routes"}) if (!p.Has(k)) BadQr("fields");
  if (!p.Get("v")->is_int() || p.Get("v")->as_int() != 2) BadQr("version");
  if (!p.Get("vault")->is_string() || !Id22Ok(p.Get("vault")->as_string())) BadQr("vault");
  try {
    if (!p.Get("hub")->is_string() || !crypto.ValidPublicKey(DecodeBase64(p.Get("hub")->as_string(), 65, 65))) BadQr("hub key");
    if (!p.Get("s")->is_string()) BadQr("secret");
    DecodeBase64(p.Get("s")->as_string(), 16, 16);
  } catch (const ProtocolError& e) { if (e.code() == "BAD_QR") throw; BadQr(e.what()); }
  if (!p.Get("exp")->is_int() || p.Get("exp")->as_int() < 0) BadQr("exp");
  const Json* routes = p.Get("routes");
  if (!routes->is_array() || routes->items().empty() || routes->items().size() > 8) BadQr("routes");
  for (const Json& r : routes->items()) {
    if (!r.is_object()) BadQr("route");
    const Json* k = r.Get("k");
    if (k && k->is_string() && k->as_string() == "bonjour" && r.members().size() == 1) continue;
    if (k && k->is_string() && k->as_string() == "ip" && r.members().size() == 3) {
      const Json* host = r.Get("host");
      const Json* port = r.Get("port");
      if (host && host->is_string() && port && port->is_int() && port->as_int() >= 1 && port->as_int() <= 65535 && !host->as_string().empty() && host->as_string().size() <= 255) {
        bool ok = true;
        for (unsigned char c : host->as_string()) if (!(std::isalnum(c) || c == '.' || c == '_' || c == ':' || c == '-')) ok = false;
        if (ok) continue;
      }
    }
    BadQr("route");
  }
  return p;
}

std::string RequestMac(const Crypto& crypto, const Bytes& key, const Json& body) { return Base64(crypto.HmacSha256(key, Labeled("crescent/v2/pair-request", body))); }
std::string ResponseMac(const Crypto& crypto, const Bytes& key, const Json& body) { return Base64(crypto.HmacSha256(key, Labeled("crescent/v2/pair-response", body))); }

std::string CheckNumber(const Crypto& crypto, const Bytes& secret, const Bytes& hub_public, const Bytes& device_public) {
  Bytes data = ToBytes("crescent/v2/sas");
  data.push_back(0);
  Append(&data, hub_public);
  Append(&data, device_public);
  const Bytes h = crypto.HmacSha256(secret, data);
  const uint32_t n = ((static_cast<uint32_t>(h[0]) << 24) | (h[1] << 16) | (h[2] << 8) | h[3]) % 1000000u;
  std::string s = std::to_string(n);
  s.insert(0, 6 - s.size(), '0');
  return s.substr(0, 3) + " " + s.substr(3);
}

bool SameMac(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  unsigned char diff = 0;
  for (size_t i = 0; i < a.size(); ++i) diff |= static_cast<unsigned char>(a[i] ^ b[i]);
  return diff == 0;
}

Approved VerifyApproval(const Crypto& crypto, const Json& response, const Bytes& secret, const std::string& vault, const Bytes& hub_public, const KeyPair& own) {
  Json unsigned_part = response;
  const Json* mac = response.Get("mac");
  unsigned_part.Erase("mac");
  if (!mac || !mac->is_string() || !SameMac(mac->as_string(), ResponseMac(crypto, PairKey(crypto, secret, vault), unsigned_part))) BadApproval("bad MAC");
  const Json* state = response.Get("state");
  if (!state || !state->is_string() || state->as_string() != "approved") BadApproval("not approved");
  const Json* membership = response.Get("membership");
  if (!membership || !membership->is_array()) BadApproval("no chain");
  const Chain chain = VerifyChain(crypto, membership->items());
  if (chain.vault != vault) BadApproval("other vault");
  const Json* record = response.Get("record");
  if (!record || !record->is_object()) BadApproval("no record");
  // the record read below must BE the verified end of the chain (verification covers `membership`, not a separate `record` field)
  if (CanonicalJson(membership->items().back()) != CanonicalJson(*record)) BadApproval("record is not the end of the chain");
  const std::string own_device = DeviceIdOf(crypto, own.public_key);
  const Json* type = record->Get("type");
  if (!type || !type->is_string() || type->as_string() != "member.add" || !record->Get("device") || record->Get("device")->as_string() != own_device ||
      !record->Get("publicKey") || record->Get("publicKey")->as_string() != Base64(own.public_key)) BadApproval("record is not for this device");
  if (!record->Get("role") || record->Get("role")->as_string() != "member") BadApproval("record does not make this device an ordinary member");
  if (record->Get("signer")->as_string() != DeviceIdOf(crypto, hub_public)) BadApproval("record not signed by the Hub key from the code");
  Approved out;
  out.vault_key = UnwrapVaultKey(crypto, vault, record->Get("epoch")->as_int(), own_device, own, record->Get("wrap")->as_string());
  out.epoch = record->Get("epoch")->as_int();
  out.chain = chain;
  out.membership = membership->items();
  return out;
}

}  // namespace crescent::sync
