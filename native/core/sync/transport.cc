// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/transport.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <string>
#include <utility>

namespace crescent::sync {
namespace {
const std::map<std::string, ErrorInfo>& Table() {
  static const std::map<std::string, ErrorInfo> t = {
      {"BAD_REQUEST", {400, false}}, {"BAD_ENVELOPE", {400, false}}, {"BAD_MEMBERSHIP", {400, false}}, {"BAD_SNAPSHOT", {400, false}},
      {"BAD_SIGNATURE", {401, false}}, {"UNAUTHORIZED", {401, false}}, {"DEVICE_REVOKED", {403, false}}, {"RECOVERY_REQUIRED", {403, false}},
      {"NOT_FOUND", {404, false}}, {"COMMAND_REUSED", {409, false}}, {"DEVICE_SEQ_GAP", {409, false}}, {"EPOCH_STALE", {409, false}},
      {"SNAPSHOT_REQUIRED", {409, false}}, {"STALE_CURSOR", {410, false}}, {"TOO_LARGE", {413, false}}, {"VERSION_UNSUPPORTED", {426, false}},
      {"RATE_LIMITED", {429, true}}, {"UNAVAILABLE", {503, true}},
      {"BLOB_MISMATCH", {400, false}}, {"STORAGE_FULL", {507, false}},  // files (SPEC 8.8)
      {"HUB_MOVED", {410, false}}, {"MOVE_IN_PROGRESS", {409, false}}, {"NOT_READY", {409, false}},  // moving the Hub (SPEC 8.9)
      {"BAD_HOSTING_TRANSFER", {400, false}}, {"ENTITLEMENT_INACTIVE", {403, false}}, {"DEVICE_LIMIT", {403, false}},
      {"MOVE_CANCELLED", {409, false}},  // a hosted vault: its plan, its seats, and moves to or from it (SPEC 8.9)
      {"MOVING", {409, false}}, {"CHANGED", {409, false}}, {"NOT_DUE", {409, false}}, {"NOT_SYNCED", {409, false}},  // a hosted vault's sweep (SPEC 8.8)
  };
  return t;
}
Bytes Join(std::initializer_list<std::string> lines) {
  std::string out;
  bool first = true;
  for (const std::string& l : lines) { if (!first) out += '\n'; first = false; out += l; }
  return ToBytes(out);
}
}  // namespace

const ErrorInfo* LookupError(const std::string& code) {
  auto it = Table().find(code);
  return it == Table().end() ? nullptr : &it->second;
}
Json ErrorTable() {
  Json t = Json::MakeObject();
  for (const auto& kv : Table()) { Json e = Json::MakeObject(); e.Set("status", kv.second.status); e.Set("retry", kv.second.retry); t.Set(kv.first, std::move(e)); }
  return t;
}

Bytes RequestSigningBytes(const Crypto& crypto, const RequestParts& p) {
  std::string method = p.method;
  std::transform(method.begin(), method.end(), method.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
  return Join({"crescent/v2/request", method, p.path, Hex(crypto.Sha256(p.body)), std::to_string(p.timestamp), p.nonce, p.device});
}
std::string SignRequest(const Crypto& crypto, uint64_t key_handle, const RequestParts& p) { return Base64(crypto.Sign(key_handle, RequestSigningBytes(crypto, p))); }
bool VerifyRequest(const Crypto& crypto, const Bytes& pub, const RequestParts& p, const std::string& signature) {
  try { return crypto.Verify(pub, RequestSigningBytes(crypto, p), DecodeBase64(signature, 64, 64)); } catch (const ProtocolError&) { return false; }
}

Bytes ResponseSigningBytes(const Crypto& crypto, const ResponseParts& p) {
  return Join({"crescent/v2/response", p.request_signature, std::to_string(p.status), Hex(crypto.Sha256(p.body))});
}
std::string SignResponse(const Crypto& crypto, uint64_t key_handle, const ResponseParts& p) { return Base64(crypto.Sign(key_handle, ResponseSigningBytes(crypto, p))); }
bool VerifyResponse(const Crypto& crypto, const Bytes& pub, const ResponseParts& p, const std::string& signature) {
  try { return crypto.Verify(pub, ResponseSigningBytes(crypto, p), DecodeBase64(signature, 64, 64)); } catch (const ProtocolError&) { return false; }
}

std::string CheckLocateAnswer(const Crypto& crypto, const Bytes& hub_public_key, const std::string& nonce, int status, const std::string& signature, const std::string& body, int64_t now_ms,
                              const std::string& endpoint) {
  if (status != 200 || signature.empty() || !VerifyResponse(crypto, hub_public_key, ResponseParts{std::string(kLocateContext) + nonce, status, ToBytes(body)}, signature)) return "NOT_THIS_HUB";
  try {
    const Json answer = ParseJson(body);
    const Json* hub = answer.Get("hub");
    const Json* key = hub && hub->is_object() ? hub->Get("publicKey") : nullptr;
    const Json* n = answer.Get("nonce");
    const Json* time = answer.Get("time");
    const Json* endpoints = answer.Get("endpoints");
    if (!key || !key->is_string() || key->as_string() != Base64(hub_public_key) || !n || !n->is_string() || n->as_string() != nonce || !endpoints || !endpoints->is_array()) return "NOT_THIS_HUB";
    if (!time || !time->is_int() || time->as_int() > now_ms + kClockSkewMs || time->as_int() < now_ms - kClockSkewMs) return "NOT_THIS_HUB";
    for (const Json& one : endpoints->items()) {
      if (one.is_string() && one.as_string() == endpoint) return std::string();
    }
    return "NOT_THIS_ADDRESS";
  } catch (const ProtocolError&) {
    return "NOT_THIS_HUB";
  }
}

Json Negotiate(int64_t cmin, int64_t cmax, int64_t hmin, int64_t hmax) {
  Json r = Json::MakeObject();
  const int64_t version = std::min(cmax, hmax);
  if (version < std::max(cmin, hmin)) {
    Json client = Json::MakeObject(); client.Set("min", cmin); client.Set("max", cmax);
    Json hub = Json::MakeObject(); hub.Set("min", hmin); hub.Set("max", hmax);
    r.Set("ok", false); r.Set("error", "VERSION_UNSUPPORTED"); r.Set("client", client); r.Set("hub", hub); r.Set("hint", cmax < hmin ? "update-app" : "update-hub");
    return r;
  }
  r.Set("ok", true); r.Set("version", version);
  return r;
}

std::string BonjourHint(const Crypto& crypto, const std::string& vault) {
  Bytes data = ToBytes("crescent/v2/bonjour");
  data.push_back(0);
  Append(&data, vault);
  Bytes digest = crypto.Sha256(data);
  digest.resize(8);
  return Hex(digest);
}
Json BonjourTxt(const Crypto& crypto, const std::string& vault, const std::string& hub_device) {
  Json t = Json::MakeObject();
  t.Set("v", "2"); t.Set("min", std::to_string(kProtocolMin)); t.Set("max", std::to_string(kProtocolMax)); t.Set("vh", BonjourHint(crypto, vault)); t.Set("h", hub_device);
  return t;
}

}  // namespace crescent::sync
