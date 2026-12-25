// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/hub_server.h"

#include <algorithm>
#include <cstdlib>

#include "native/core/sync/bytes.h"
#include "native/core/sync/hub_move.h"
#include "native/core/sync/membership.h"
#include "native/core/sync/transport.h"

namespace crescent::sync {
namespace {

constexpr size_t kBodyLimit = 1024 * 1024;
constexpr size_t kSnapshotBodyLimit = 48 * 1024 * 1024;
constexpr size_t kBlobBodyLimit = 12 * 1024 * 1024;  // a sealed file, as raw bytes (SPEC 8.8)
constexpr size_t kSweepBodyLimit = 4 * 1024 * 1024;  // a report to the hosted vault's sweep (SPEC 8.8); no desktop Hub serves it
const char kBlobPrefix[] = "/v2/blob/";

std::string Header(const HttpRequest& r, const char* name) {
  auto it = r.headers.find(name);
  return it == r.headers.end() ? std::string() : it->second;
}
bool IsOk(const Json& r) { const Json* v = r.Get("ok"); return v && v->is_bool() && v->as_bool(); }
Json Refusal(const std::string& code, const std::string& message) {
  Json r = Json::MakeObject();
  r.Set("ok", false); r.Set("error", code); r.Set("message", message);
  return r;
}
Json WithoutOk(Json r) { r.Erase("ok"); return r; }
std::string StrOf(const Json& o, const char* key) { const Json* v = o.Get(key); return v && v->is_string() ? v->as_string() : std::string(); }
int64_t IntOf(const Json& o, const char* key) { const Json* v = o.Get(key); return v && v->is_int() ? v->as_int() : 0; }
Json Args(std::initializer_list<Json> list) { Json a = Json::MakeArray(); for (const Json& j : list) a.Push(j); return a; }

struct Target {
  std::string path;
  std::map<std::string, std::string> query;
};
Target ParseTarget(const std::string& target) {
  Target t;
  const size_t q = target.find('?');
  t.path = target.substr(0, q);
  if (q == std::string::npos) return t;
  size_t at = q + 1;
  while (at <= target.size()) {
    const size_t amp = target.find('&', at);
    const std::string pair = target.substr(at, amp == std::string::npos ? std::string::npos : amp - at);
    const size_t eq = pair.find('=');
    if (!pair.empty()) t.query[pair.substr(0, eq)] = eq == std::string::npos ? std::string() : pair.substr(eq + 1);
    if (amp == std::string::npos) break;
    at = amp + 1;
  }
  return t;
}
int64_t QueryInt(const Target& t, const char* name, int64_t fallback) {
  auto it = t.query.find(name);
  if (it == t.query.end() || it->second.empty()) return fallback;
  for (char c : it->second) if (c < '0' || c > '9') return fallback;
  return std::strtoll(it->second.c_str(), nullptr, 10);
}
std::string QueryStr(const Target& t, const char* name) {
  auto it = t.query.find(name);
  return it == t.query.end() ? std::string() : it->second;
}

}  // namespace

HubServer::HubServer(const Crypto* crypto, PersistentHub* hub, DeviceCore* desktop, std::string software, HubServerEvents events)
    : crypto_(crypto), hub_(hub), desktop_(desktop), software_(std::move(software)), events_(std::move(events)), locate_budget_(events_.locate_limits) {}

HttpResponse HubServer::Respond(int status, const Json& body, const std::string& request_signature, bool sign) const {
  HttpResponse r;
  r.status = status;
  r.body = CanonicalJson(body);
  r.headers["Content-Type"] = "application/json";
  if (sign) {
    ResponseParts parts;
    parts.request_signature = request_signature; parts.status = status; parts.body = ToBytes(r.body);
    r.headers["Crescent-Hub-Signature"] = SignResponse(*crypto_, desktop_->key_handle(), parts);
  }
  return r;
}

HttpResponse HubServer::Error(const std::string& code, const std::string& message, const std::string& request_signature, bool sign, const Json* extra) const {
  Json body = Json::MakeObject();
  if (extra) for (const auto& m : extra->members()) if (m.first != "ok") body.Set(m.first, m.second);
  body.Set("error", code);
  if (!body.Has("message")) body.Set("message", message);
  const ErrorInfo* info = LookupError(code);
  return Respond(info ? info->status : 400, body, request_signature, sign);
}

size_t RequestBodyLimit(const std::string& target) {
  const std::string path = ParseTarget(target).path;
  if (path.rfind(kBlobPrefix, 0) == 0) return kBlobBodyLimit;
  if (path == "/v2/sweep") return kSweepBodyLimit;
  return path == "/v2/snapshot" || path == "/v2/bootstrap" ? kSnapshotBodyLimit : kBodyLimit;
}

size_t ResponseBodyLimit(const std::string& target) {
  const std::string path = ParseTarget(target).path;
  if (path.rfind(kBlobPrefix, 0) == 0) return kBlobBodyLimit;
  return path == "/v2/snapshot" || path == "/v2/bootstrap" || path == "/v2/pair/status" ? kSnapshotBodyLimit : kBodyLimit;
}

// SPEC 10.7. Anonymous on purpose: the asker is not named, the answer carries nothing of the vault, and what it signs is the asker's own nonce, this Hub's endpoints and the time.
HttpResponse HubServer::HandleLocate(const std::string& nonce, const std::string& peer, int64_t now) {
  if (!events_.listening_endpoints) return Error("NOT_FOUND", "this Hub does not say where it listens", "", false);
  // Before anything is looked up or signed: a source that asks too often, or too many asking at once, is told to wait. (Signed requests of paired devices are not budgeted here.)
  if (!locate_budget_.Allow(peer, now)) return Error("RATE_LIMITED", "too many locate questions; try again in a few seconds", "", false);
  bool nonce_ok = nonce.size() >= 22 && nonce.size() <= 64;
  for (char c : nonce) nonce_ok = nonce_ok && ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_');
  if (!nonce_ok) return Error("BAD_REQUEST", "nonce: 22 to 64 characters of base64url", "", false);
  std::vector<std::string> endpoints = events_.listening_endpoints();
  std::sort(endpoints.begin(), endpoints.end());
  endpoints.erase(std::unique(endpoints.begin(), endpoints.end()), endpoints.end());
  if (endpoints.empty()) return Error("UNAVAILABLE", "this Hub knows no address it listens on yet", "", false);
  if (endpoints.size() > 16) endpoints.resize(16);
  Json list = Json::MakeArray();
  for (const std::string& endpoint : endpoints) list.Push(endpoint);
  Json hub = Json::MakeObject();
  hub.Set("device", desktop_->device_id()); hub.Set("publicKey", Base64(desktop_->public_key()));
  Json body = Json::MakeObject();
  body.Set("v", 2); body.Set("hub", hub); body.Set("nonce", nonce); body.Set("time", now); body.Set("endpoints", list);
  return Respond(200, body, std::string(kLocateContext) + nonce, true);
}

HttpResponse HubServer::Handle(const HttpRequest& request, int64_t now, bool continuation) {
  const Target target = ParseTarget(request.target);
  const std::string& path = target.path;
  if (request.body.size() > RequestBodyLimit(request.target)) return Error("TOO_LARGE", "body", "", false);

  // ---- unauthenticated: hello and pairing ----
  if (path == "/v2/hello" && request.method == "GET") {
    Json hub = Json::MakeObject();
    hub.Set("device", desktop_->device_id()); hub.Set("publicKey", Base64(desktop_->public_key())); hub.Set("software", software_);
    Json protocol = Json::MakeObject();
    protocol.Set("min", kProtocolMin); protocol.Set("max", kProtocolMax);
    Json body = Json::MakeObject();
    body.Set("v", 2); body.Set("protocol", protocol); body.Set("hub", hub); body.Set("time", now);
    return Respond(200, body, "", false);
  }
  if (path == "/v2/locate" && request.method == "GET") return HandleLocate(QueryStr(target, "nonce"), request.peer, now);
  if (path == "/v2/pair/request" && request.method == "POST") {
    if (hub_->hub().frozen()) return Error("UNAVAILABLE", "the Hub is being moved to another computer", "", false);  // a new device would be lost in the move (SPEC 8.9)
    if (const std::string fence = hub_->hub().HostingFence(); !fence.empty()) return Error(fence, "the vault is moving to or from Crescent Cloud", "", false);
    Json req;
    try { req = ParseJson(request.body); } catch (const ProtocolError&) { return Error("BAD_REQUEST", "not JSON", "", false); }
    const Json result = desktop_->PairingRequest(req, now);
    if (!IsOk(result)) return Error(StrOf(result, "error"), StrOf(result, "message"), "", false);
    Json info = Json::MakeObject();
    info.Set("pairingId", *result.Get("pairingId")); info.Set("name", *result.Get("name")); info.Set("platform", *result.Get("platform")); info.Set("checkNumber", *result.Get("checkNumber")); info.Set("device", *result.Get("device"));
    if (events_.pairing_request && StrOf(result, "state") == "pending") events_.pairing_request(info);
    Log("pairing request from " + StrOf(result, "name") + " (check number " + StrOf(result, "checkNumber") + ")");
    return Respond(200, *result.Get("response"), "", false);
  }
  if (path == "/v2/pair/status" && request.method == "GET") {
    auto id = target.query.find("id");
    const Json result = desktop_->PairingStatus(id == target.query.end() ? std::string() : id->second);
    if (!IsOk(result)) return Error(StrOf(result, "error"), StrOf(result, "message"), "", false);
    HttpResponse r = Respond(200, *result.Get("response"), "", false);
    const int64_t wait = std::min<int64_t>(QueryInt(target, "wait", 0), 30);
    if (wait > 0 && StrOf(result, "state") == "pending") r.wait_ms = wait * 1000;
    return r;
  }

  // ---- authenticated ----
  const std::string device = Header(request, "crescent-device");
  const std::string signature = Header(request, "crescent-signature");
  std::string request_signature = signature;
  const std::optional<Hub::MemberView> member = hub_->hub().MemberOf(device);
  if (!continuation) {
    if (Header(request, "crescent-protocol") != "2") return Error("VERSION_UNSUPPORTED", "Crescent-Protocol must be 2", "", false);
    const std::string nonce = Header(request, "crescent-nonce");
    const std::string ts_text = Header(request, "crescent-timestamp");
    if (device.empty() || signature.empty() || nonce.empty() || ts_text.empty()) return Error("UNAUTHORIZED", "missing authentication headers", "", false);
    for (char c : ts_text) if (c < '0' || c > '9') return Error("UNAUTHORIZED", "bad timestamp", "", false);
    const int64_t ts = std::strtoll(ts_text.c_str(), nullptr, 10);
    if (ts > now + kClockSkewMs || ts < now - kClockSkewMs) return Error("UNAUTHORIZED", "the timestamp is more than five minutes off", "", false);
    if (!member) return Error("UNAUTHORIZED", "unknown device", "", false);
    RequestParts parts;
    parts.method = request.method; parts.path = request.target; parts.body = ToBytes(request.body); parts.timestamp = ts; parts.nonce = nonce; parts.device = device;
    if (!VerifyRequest(*crypto_, member->public_key, parts, signature)) return Error("BAD_SIGNATURE", "request signature", "", false);
    // A repeated (device, nonce) inside the window is a replay, before a restart or after one. A request stays acceptable for at most twice the clock skew after it
    // was first served (a clock five minutes ahead, then five behind), so that is how long it is remembered, by a hash: a long nonce costs no more.
    Bytes id = crypto_->Sha256(ToBytes(device + "\n" + nonce));
    id.resize(16);
    const PersistentHub::Nonce used = hub_->UseNonce(Hex(id), now, 2 * kClockSkewMs);
    if (used == PersistentHub::Nonce::kUsed) return Error("UNAUTHORIZED", "nonce already used", "", false);
    if (used == PersistentHub::Nonce::kUnavailable) return Error("UNAVAILABLE", "the Hub could not write its store", request_signature, true);
  }
  auto fail = [&](const Json& result) {
    Json extra = result;
    return Error(StrOf(result, "error"), StrOf(result, "message"), request_signature, true, &extra);
  };
  auto parse_body = [&](Json* out) -> bool { try { *out = ParseJson(request.body); return true; } catch (const ProtocolError&) { return false; } };
  // A write must come from the device that signed it, and that device must be an active ordinary member: the signature on the request is what
  // authenticates the sender, the one inside the entry is what makes it a command, and the two must be the same device.
  auto write_refusal = [&](const std::string& author) -> std::optional<HttpResponse> {
    if (!member || !member->active) return Error("DEVICE_REVOKED", "this device is not an active member of the vault", request_signature, true);
    if (member->role != "member") return Error("UNAUTHORIZED", "only an ordinary member writes the journal", request_signature, true);
    if (author != device) return Error("UNAUTHORIZED", "an entry must be sent by the device that signed it", request_signature, true);
    return std::nullopt;
  };

  // A device whose build follows a Hub that moves says so (SPEC 8.9); the header is outside the request signature and decides nothing but who the person is told about.
  if (Header(request, "crescent-follows") == "1" && member && member->active && member->role == "member") hub_->NoteFollows(device);
  if (path == "/v2/handover" && request.method == "GET") {
    const Json result = hub_->Call("handover", Args({Json(device)}), now);
    if (!IsOk(result)) return fail(result);
    return Respond(200, WithoutOk(result), request_signature, true);
  }
  if (path.rfind("/v2/hub/move/", 0) == 0) return HandleMove(request, path, target.query, device, request_signature, now);

  if (path == "/v2/ops" && request.method == "POST") {
    Json envelope;
    if (!parse_body(&envelope)) return Error("BAD_REQUEST", "not JSON", request_signature, true);
    if (auto refused = write_refusal(StrOf(envelope, "device"))) return *refused;
    const Json result = hub_->Call("append", Args({envelope}), now);
    if (!IsOk(result)) return fail(result);
    if (!result.Get("duplicate")->as_bool()) { Log("journal " + std::to_string(IntOf(result, "seq")) + " from " + device.substr(0, 6)); Sync(now); }
    return Respond(200, WithoutOk(result), request_signature, true);
  }
  if (path == "/v2/ops/batch" && request.method == "POST") {
    Json body;
    if (!parse_body(&body) || !body.Get("envelopes") || !body.Get("envelopes")->is_array() || body.Get("envelopes")->items().size() > 100) return Error("BAD_REQUEST", "envelopes", request_signature, true);
    for (const Json& e : body.Get("envelopes")->items()) if (auto refused = write_refusal(StrOf(e, "device"))) return *refused;
    Json receipts = Json::MakeArray();
    Json out = Json::MakeObject();
    for (const Json& e : body.Get("envelopes")->items()) {
      const Json result = hub_->Call("append", Args({e}), now);
      if (!IsOk(result)) { out.Set("error", *result.Get("error")); if (result.Has("message")) out.Set("message", *result.Get("message")); if (result.Has("expected")) out.Set("expected", *result.Get("expected")); if (result.Has("epoch")) out.Set("epoch", *result.Get("epoch")); break; }
      receipts.Push(WithoutOk(result));
    }
    out.Set("receipts", std::move(receipts));
    Sync(now);
    return Respond(200, out, request_signature, true);
  }
  if (path == "/v2/ops" && request.method == "GET") {
    const int64_t after = QueryInt(target, "after", 0), limit = QueryInt(target, "limit", 100);
    const Json result = hub_->Call("pull", Args({Json(device), Json(after), Json(limit)}), now);
    if (!IsOk(result)) return fail(result);
    HttpResponse r = Respond(200, WithoutOk(result), request_signature, true);
    const int64_t wait = std::min<int64_t>(QueryInt(target, "wait", 0), 30);
    if (wait > 0 && result.Get("entries")->items().empty()) r.wait_ms = wait * 1000;
    return r;
  }
  if (path == "/v2/ack" && request.method == "POST") {
    Json body;
    if (!parse_body(&body) || !body.Get("seq")) return Error("BAD_REQUEST", "seq", request_signature, true);
    const Json result = hub_->Call("ack", Args({Json(device), *body.Get("seq")}), now);
    if (!IsOk(result)) return fail(result);
    return Respond(200, WithoutOk(result), request_signature, true);
  }
  if (path == "/v2/bootstrap" && request.method == "GET") {
    const Json result = hub_->Call("bootstrap", Args({Json(device)}), now);
    if (!IsOk(result)) return fail(result);
    return Respond(200, WithoutOk(result), request_signature, true);
  }
  if (path == "/v2/snapshot" && request.method == "GET") {
    const Json result = hub_->Call("bootstrap", Args({Json(device)}), now);
    if (!IsOk(result)) return fail(result);
    if (result.Get("snapshot")->is_null()) return Error("NOT_FOUND", "no snapshot yet", request_signature, true);
    return Respond(200, *result.Get("snapshot"), request_signature, true);
  }
  if (path == "/v2/snapshot" && request.method == "PUT") {
    Json snapshot;
    if (!parse_body(&snapshot)) return Error("BAD_REQUEST", "not JSON", request_signature, true);
    if (auto refused = write_refusal(StrOf(snapshot, "device"))) return *refused;
    const Json result = hub_->Call("putSnapshot", Args({snapshot}), now);
    if (!IsOk(result)) return fail(result);
    return Respond(200, WithoutOk(result), request_signature, true);
  }
  // ---- files (SPEC 8.8): the body is the sealed file itself, both ways ----
  if (path.rfind(kBlobPrefix, 0) == 0) {
    const std::string hash = path.substr(sizeof(kBlobPrefix) - 1);
    if (request.method == "PUT") {
      const Json result = hub_->PutBlob(device, hash, ToBytes(request.body), now);
      if (!IsOk(result)) return fail(result);
      return Respond(200, WithoutOk(result), request_signature, true);
    }
    if (request.method == "GET") {
      Bytes sealed;
      const Json result = hub_->GetBlob(device, hash, now, &sealed);
      if (!IsOk(result)) return fail(result);
      HttpResponse r;
      r.status = 200;
      r.body.assign(sealed.begin(), sealed.end());
      r.headers["Content-Type"] = "application/octet-stream";
      ResponseParts parts;
      parts.request_signature = request_signature; parts.status = 200; parts.body = std::move(sealed);
      r.headers["Crescent-Hub-Signature"] = SignResponse(*crypto_, desktop_->key_handle(), parts);
      return r;
    }
    if (request.method == "DELETE") {
      const Json result = hub_->Call("deleteBlob", Args({Json(device), Json(hash)}), now);
      if (!IsOk(result)) return fail(result);
      return Respond(200, WithoutOk(result), request_signature, true);
    }
  }
  if (path == "/v2/blobs" && request.method == "GET") {
    const Json result = hub_->Call("listBlobs", Args({Json(device), Json(QueryStr(target, "after")), Json(QueryInt(target, "limit", 1000))}), now);
    if (!IsOk(result)) return fail(result);
    return Respond(200, WithoutOk(result), request_signature, true);
  }
  if (path == "/v2/members" && request.method == "POST") {
    Json record;
    if (!parse_body(&record)) return Error("BAD_REQUEST", "not JSON", request_signature, true);
    if (StrOf(record, "signer") != device) return Error("UNAUTHORIZED", "a membership record must be sent by its signer", request_signature, true);
    const Json result = hub_->Call("appendMember", Args({record}), now);
    if (!IsOk(result)) return fail(result);
    Sync(now);
    return Respond(200, WithoutOk(result), request_signature, true);
  }
  return Error("NOT_FOUND", "no such call", "", false);
}

// ---- moving the Hub (SPEC 8.9) ----
namespace {
constexpr char kHostedMoveRefusal[] = "this vault has been on Crescent Cloud: it moves between computers only through it";
bool IsUuid(const std::string& s) {
  if (s.size() != 36) return false;
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (i == 8 || i == 13 || i == 18 || i == 23) { if (c != '-') return false; continue; }
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}
bool IsHex64(const std::string& s) {
  if (s.size() != 64) return false;
  for (char c : s) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}
}  // namespace

Json HubServer::MoveCannotFollow(const std::string& caller) const {
  Json list = Json::MakeArray();
  try {
    const Chain chain = VerifyChain(*crypto_, hub_->hub().records());
    for (const auto& kv : chain.members) {
      if (!kv.second.active || kv.second.role != "member" || kv.first == desktop_->device_id() || kv.first == caller || hub_->hub().Follows(kv.first)) continue;
      Json item = Json::MakeObject();
      item.Set("device", kv.first);
      if (events_.device_label) {
        const Json label = events_.device_label(kv.first);
        if (label.is_object()) { item.Set("name", StrOf(label, "name")); item.Set("platform", StrOf(label, "platform")); }
      }
      list.Push(std::move(item));
    }
  } catch (const ProtocolError&) {}
  return list;
}

HttpResponse HubServer::HandleMove(const HttpRequest& request, const std::string& path, const std::map<std::string, std::string>& query, const std::string& device,
                                   const std::string& request_signature, int64_t now) {
  auto error = [&](const std::string& code, const std::string& message, const Json* extra = nullptr) { return Error(code, message, request_signature, true, extra); };
  const std::optional<Hub::MemberView> member = hub_->hub().MemberOf(device);
  if (!member || !member->active) return error("DEVICE_REVOKED", "this device is not an active member of the vault");
  if (member->role != "member") return error("UNAUTHORIZED", "only an ordinary member moves the Hub");
  if (device == desktop_->device_id()) return error("BAD_REQUEST", "the Hub cannot move to itself");
  const std::string action = path.substr(std::string("/v2/hub/move/").size());
  const bool writes = request.method == "POST";
  // A preparation nobody went on with counts as no move. Only a call that writes drops it: a status read changes nothing.
  if (writes && hub_->hub().move() && !hub_->hub().LiveMove(now)) {
    hub_->ClearMove();
    if (events_.move_changed) events_.move_changed(Json());
  }
  const std::optional<Json> move = hub_->hub().LiveMove(now);
  Json body;
  if (writes) {
    try { body = ParseJson(request.body); } catch (const ProtocolError&) { return error("BAD_REQUEST", "not JSON"); }
  }
  // A vault that has been on Crescent Cloud never moves between computers directly again: said before anything else is looked at (SPEC 8.9).
  const bool hosted = hub_->hub().HostedHistory();
  if (writes && (action == "begin" || action == "freeze" || action == "abort")) {
    if (hosted) {
      if (!DropPreparedMove()) return error("UNAVAILABLE", "the Hub could not write its store");
      Json extra = Json::MakeObject();
      extra.Set("reason", "hosted");
      return error("NOT_READY", kHostedMoveRefusal, &extra);
    }
    // A move to or from Crescent Cloud that is under way keeps the Hub, and keeps its own fence.
    if (action != "abort" && !hub_->hub().HostingFence().empty()) return error("MOVE_IN_PROGRESS", "the vault is moving to or from Crescent Cloud");
  }
  if (action == "begin" && request.method == "POST") {
    const std::string move_id = StrOf(body, "moveId"), installation = StrOf(body, "installation");
    const Json* routes = body.Get("routes");
    if (!IsUuid(move_id) || !IsHex64(installation) || StrOf(body, "name").size() > 128 || !routes || !routes->is_array() || routes->items().size() > 8) return error("BAD_REQUEST", "move");
    if (move) {
      if (StrOf(*move, "state") == "moved") return error("NOT_READY", "this Hub was handed over", nullptr);
      if (StrOf(*move, "moveId") != move_id || StrOf(*move, "to") != device) return error("MOVE_IN_PROGRESS", "another computer is becoming the Hub");
      Json r = Json::MakeObject();  // the same call again is answered the same
      r.Set("moveId", move_id); r.Set("head", hub_->hub().head()); r.Set("cannotFollow", MoveCannotFollow(device));
      return Respond(200, r, request_signature, true);
    }
    // The Hub must be whole before it is frozen: its own core level with its journal, no membership work waiting, a Recovery Kit that is saved.
    auto not_ready = [&](const std::string& reason) { Json extra = Json::MakeObject(); extra.Set("reason", reason); return error("NOT_READY", "the Hub cannot be moved now: " + reason, &extra); };
    const Json status = desktop_->Status();
    const Json* kit = status.Get("kitUnconfirmed");
    const Json* in_flight = status.Get("memberInFlight");
    if ((kit && kit->is_bool() && kit->as_bool()) || (in_flight && in_flight->is_bool() && in_flight->as_bool())) return not_ready("membership");
    bool has_recovery = false;
    try { for (const auto& kv : VerifyChain(*crypto_, hub_->hub().records()).members) has_recovery = has_recovery || (kv.second.active && kv.second.role == "recovery"); } catch (const ProtocolError&) {}
    if (!has_recovery) return not_ready("kit");
    const Json synced = Sync(now);
    const Json* complete = synced.Get("complete");
    const Json* blocked = synced.Get("blocked");
    if (!IsOk(synced) || !complete || !complete->is_bool() || !complete->as_bool() || (blocked && !blocked->is_null()) || desktop_->cursor() != hub_->hub().head()) return not_ready("level");
    Json record = Json::MakeObject();
    record.Set("state", "prepared"); record.Set("moveId", move_id); record.Set("from", desktop_->device_id()); record.Set("to", device);
    record.Set("installation", installation); record.Set("name", StrOf(body, "name")); record.Set("routes", *routes); record.Set("at", now);
    const Json stored = hub_->SetMove(record);
    if (!IsOk(stored)) return error("UNAVAILABLE", "the Hub could not write its store");
    if (events_.move_changed) events_.move_changed(record);
    Json r = Json::MakeObject();
    r.Set("moveId", move_id); r.Set("head", hub_->hub().head()); r.Set("cannotFollow", MoveCannotFollow(device));
    return Respond(200, r, request_signature, true);
  }
  if (action == "status" && request.method == "GET") {
    auto id = query.find("id");
    Json r = Json::MakeObject();
    if (!move || StrOf(*move, "to") != device || id == query.end() || StrOf(*move, "moveId") != id->second) {
      r.Set("state", "aborted");
      if (hosted) r.Set("reason", "hosted");
      return Respond(200, r, request_signature, true);
    }
    const std::string state = StrOf(*move, "state");
    r.Set("state", state == "prepared" ? "prepared" : state == "frozen" ? "freezing" : "offered");
    if (state == "offered" || state == "moved") {
      r.Set("state", "offered");
      r.Set("move", *move->Get("record"));
      Json moves = Json::MakeArray();
      for (const Json& m : hub_->hub().moves()) moves.Push(m);
      moves.Push(*move->Get("record"));
      r.Set("moves", std::move(moves));
      r.Set("head", hub_->hub().head());
      if (const Json* host = move->Get("host")) r.Set("host", *host);
    }
    return Respond(200, r, request_signature, true);
  }
  if ((action == "freeze" || action == "abort") && request.method == "POST") {
    if (!move || StrOf(*move, "to") != device || StrOf(*move, "moveId") != StrOf(body, "moveId")) return error("NOT_FOUND", "no such move");
    const std::string state = StrOf(*move, "state");
    Json r = Json::MakeObject();
    if (action == "freeze") {
      if (state == "prepared") {
        Json frozen = *move;
        frozen.Set("state", "frozen"); frozen.Set("frozenAt", now);
        const Json stored = hub_->SetMove(frozen);  // frozen in this one transaction: the Hub never restarts unfrozen by accident
        if (!IsOk(stored)) return error("UNAVAILABLE", "the Hub could not write its store");
        desktop_->PairingCancel();                  // a code that is showing would add a device the move would lose
        if (events_.move_changed) events_.move_changed(frozen);
      }
      r.Set("state", "freezing");
      return Respond(200, r, request_signature, true);
    }
    if (state != "prepared") return error("MOVE_IN_PROGRESS", "too late: the Hub has been frozen");
    hub_->ClearMove();
    if (events_.move_changed) events_.move_changed(Json());
    r.Set("state", "aborted");
    return Respond(200, r, request_signature, true);
  }
  return error("NOT_FOUND", "no such call");
}

// Called when the person's own move ended in this process (the host cleared it): nothing to keep here.
void HubServer::MoveEnded() { if (events_.move_changed) events_.move_changed(Json()); }

bool HubServer::DropPreparedMove() {
  const std::optional<Json>& move = hub_->hub().move();
  if (!move || StrOf(*move, "state") != "prepared") return true;
  if (!IsOk(hub_->ClearMove())) return false;
  if (events_.move_changed) events_.move_changed(Json());
  return true;
}

Json HubServer::MoveFreeze(int64_t now) {
  // Nothing is brought level, signed or cached for a vault that has been on Crescent Cloud, or while one of its moves there is under way.
  if (hub_->hub().HostedHistory()) {
    if (!DropPreparedMove()) return Refusal("UNAVAILABLE", "the Hub could not write its store");
    Json r = Refusal("NOT_READY", kHostedMoveRefusal);
    r.Set("reason", "hosted");
    return r;
  }
  if (const std::string fence = hub_->hub().HostingFence(); !fence.empty()) return Refusal(fence, "the vault is moving to or from Crescent Cloud");
  const std::optional<Json> move = hub_->hub().move();
  if (!move || StrOf(*move, "state") != "frozen") { Json r = Json::MakeObject(); r.Set("ok", false); r.Set("error", "NOT_READY"); r.Set("message", "no move is frozen"); return r; }
  // Everything the Hub's own device holds goes to the journal, and its tree is level with it, then the checkpoint at the head: what the new Hub is seeded from.
  const Json cp = Checkpoint(now);
  if (!IsOk(cp)) return cp;
  const std::string to = StrOf(*move, "to");
  const std::optional<Hub::MemberView> target = hub_->hub().MemberOf(to);
  if (!target || !target->active || target->role != "member") { Json r = Json::MakeObject(); r.Set("ok", false); r.Set("error", "BAD_REQUEST"); r.Set("message", "the device of the move is not an active member"); return r; }
  if (desktop_->cursor() != hub_->hub().head() || hub_->hub().SnapshotUpTo() != hub_->hub().head()) { Json r = Json::MakeObject(); r.Set("ok", false); r.Set("error", "NOT_READY"); r.Set("message", "the checkpoint is not at the head"); return r; }
  const std::vector<Json>& kept = hub_->hub().moves();
  const int64_t index = kept.empty() ? 1 : kept.back().Get("index")->as_int() + 1;
  const std::string prev = kept.empty() ? std::string(kZeroHash) : HubMoveHash(*crypto_, kept.back());
  const Json signed_record = desktop_->SignHubMove(StrOf(*move, "moveId"), target->public_key, hub_->hub().head(), index, prev);
  if (!IsOk(signed_record)) return signed_record;
  Json next = *move;
  next.Set("record", *signed_record.Get("record"));
  const Json stored = hub_->SetMove(next);
  if (!IsOk(stored)) return stored;
  Json r = Json::MakeObject();
  r.Set("ok", true); r.Set("record", *signed_record.Get("record"));
  return r;
}

// ---- moving the whole Hub to Crescent Cloud: this computer the source ----
Json HubServer::HostingUploadIntent(const std::string& move_id, const Bytes& destination, int64_t now) {
  // Read first, so that nothing is written or sent for an upload that cannot go ahead: a move to another computer that may have been offered, or another hosted move.
  if (const std::string fence = hub_->hub().HostingFence(); !fence.empty()) return Refusal(fence, "the vault is already moving to or from Crescent Cloud");
  if (const std::optional<Json> move = hub_->hub().LiveMove(now); move && StrOf(*move, "state") != "prepared")
    return Refusal("MOVE_IN_PROGRESS", "the Hub is being moved to another computer");
  if (const Json busy = NotWholeForUpload(); !busy.is_null()) return busy;
  const Json checkpoint = Checkpoint(now);
  if (!IsOk(checkpoint)) return checkpoint;
  const KeyPair key{desktop_->key_handle(), desktop_->public_key()};
  return hub_->hub().HostingUploadIntent(move_id, desktop_->device_id(), key, destination, now);
}

// The intent commits to the Hub as it stood: the Hub's own edits are all in the journal, and no membership work of its own is waiting.
Json HubServer::NotWholeForUpload() {
  const Json status = desktop_->Status();
  const Json* kit = status.Get("kitUnconfirmed");
  const Json* in_flight = status.Get("memberInFlight");
  if ((kit && kit->is_bool() && kit->as_bool()) || (in_flight && in_flight->is_bool() && in_flight->as_bool())) {
    Json r = Refusal("NOT_READY", "membership work is waiting");
    r.Set("reason", "membership");
    return r;
  }
  return Json();
}

Json HubServer::HostingFreeze(const Json& intent, const Bytes& destination, int64_t now) {
  const bool frozen_before = !hub_->hub().HostingFence().empty();
  if (!frozen_before) {
    if (const Json busy = NotWholeForUpload(); !busy.is_null()) return busy;
    // An edit still in the outbox is not in what the intent commits to: it is sent first, and the intent made again.
    if (!desktop_->OutboxNext(1).Get("envelopes")->items().empty()) return Refusal("NOT_READY", "this computer has changes its Hub has not taken");
  }
  const bool prepared = hub_->hub().move() && StrOf(*hub_->hub().move(), "state") == "prepared";
  const KeyPair key{desktop_->key_handle(), desktop_->public_key()};
  const Json result = hub_->Hosting([&](Hub& hub) { return hub.HostingFreeze(intent, desktop_->device_id(), key, destination, now); });
  if (!IsOk(result)) return result;
  if (prepared && !hub_->hub().move() && events_.move_changed) events_.move_changed(Json());
  if (!frozen_before) desktop_->PairingCancel();  // a code that is showing would add a device the move would lose
  return result;
}

Json HubServer::HostingComplete(const Json& receipt, const Bytes& destination) {
  const KeyPair key{desktop_->key_handle(), desktop_->public_key()};
  return hub_->Hosting([&](Hub& hub) { return hub.HostingComplete(receipt, desktop_->device_id(), key, destination); });
}

Json HubServer::HostingAbort(const Json& refusal, const Bytes& destination) {
  return hub_->Hosting([&](Hub& hub) { return hub.HostingAbort(refusal, desktop_->device_id(), destination); });
}

// ---- the desktop's own actions ----
// The desktop's queued envelopes, up to 50, to its Hub; `any` says there were some. True when one was not accepted: nothing after it is sent now.
bool HubServer::SendOutbox(int* sent, bool* any, bool level, int64_t now) {
  if (level) desktop_->SettleOutbox();
  const Json out = desktop_->OutboxNext(50, level);
  if (!out.Get("envelopes")) return false;
  for (const Json& e : out.Get("envelopes")->items()) {
    *any = true;
    const Json receipt = hub_->Call("append", Args({e}), now);
    const Json outcome = desktop_->OutboxResult(StrOf(e, "commandId"), receipt);
    ++*sent;
    if (StrOf(outcome, "action") != "done") return true;
  }
  return false;
}

Json HubServer::LearnMembership() { return desktop_->LearnMembership(hub_->hub().records()); }

Json HubServer::Pull(int64_t now) {
  int64_t applied = 0;
  Json result = Json::MakeObject();
  const std::string me = desktop_->device_id();
  bool caught_up = false;
  for (int page = 0; page < 64 && !caught_up; ++page) {
    const Json pulled = hub_->Call("pull", Args({Json(me), Json(desktop_->cursor()), Json(1000)}), now);
    if (!IsOk(pulled)) { result.Set("ok", false); result.Set("error", *pulled.Get("error")); return result; }
    if (pulled.Get("entries")->items().empty()) { caught_up = true; break; }
    Json in = Json::MakeObject();
    in.Set("entries", *pulled.Get("entries"));
    const Json applied_result = desktop_->ApplyJournal(in);
    if (!IsOk(applied_result)) { result.Set("ok", false); result.Set("error", *applied_result.Get("error")); result.Set("message", *applied_result.Get("message")); return result; }
    applied += IntOf(applied_result, "applied");
    hub_->Call("ack", Args({Json(me), Json(desktop_->cursor())}), now);
    std::vector<std::string> changed;
    for (const Json& c : applied_result.Get("changed")->items()) changed.push_back(c.as_string());
    // A device's label changed (a rename of a computer): no node did, and the host's sidebar shows the label, so it looks again (the list of nodes is empty then).
    const Json* labels = applied_result.Get("devices");
    const bool labels_changed = labels && labels->is_bool() && labels->as_bool();
    if (events_.state_changed && (!changed.empty() || labels_changed)) events_.state_changed(changed, *applied_result.Get("conflicts"));
    if (!applied_result.Get("blocked")->is_null()) {  // the desktop cannot read an entry: say which, and stop here (the caller must not act on a replica that is behind)
      result.Set("blocked", *applied_result.Get("blocked"));
      break;
    }
    if (desktop_->cursor() >= IntOf(pulled, "head")) caught_up = true;
  }
  result.Set("ok", true); result.Set("applied", applied); result.Set("caughtUp", caught_up);
  return result;
}

Json HubServer::Sync(int64_t now) {
  int sent = 0;
  int64_t applied = 0;
  bool caught_up = false, drained = false;
  // One pull; true when Sync ends with it, and `result` is then the answer.
  Json result;
  const auto pull = [&] {
    result = Pull(now);
    if (!IsOk(result)) return true;
    applied += IntOf(result, "applied");
    caught_up = result.Get("caughtUp")->as_bool();
    if (!result.Has("blocked")) return false;
    // The content stops there; who has access does not. The records journaled behind the entry are learned, and what that sealed again is sent.
    bool any = false;
    if (IsOk(LearnMembership())) SendOutbox(&sent, &any, /*level=*/false, now);
    result.Set("complete", false); result.Set("sent", sent); result.Set("applied", applied);
    return true;
  };
  for (int round = 0; round < 8 && !drained; ++round) {
    bool any = false;
    // The first round comes before any pull, so it ends at a command that has to be looked at on the state of the Hub's head (RowWatch::Asks). The next one goes on there.
    const bool level = caught_up;
    const bool stopped = SendOutbox(&sent, &any, level, now);
    if (pull()) return result;
    if (desktop_->OutboxNext(1).Get("envelopes")->items().empty()) drained = true;
    else if (stopped || (level && !any)) break;  // a send that was not accepted, and nothing new to try: the caller retries later
  }
  result.Set("ok", true); result.Set("sent", sent); result.Set("applied", applied);
  result.Set("caughtUp", caught_up); result.Set("complete", caught_up && drained);
  return result;
}

// Brings the desktop up to the Hub's head before it signs something on top of it; refuses when it cannot (a blocked entry, an unreachable store).
Json HubServer::SyncCurrent(int64_t now) {
  const Json synced = Sync(now);
  if (!IsOk(synced)) return synced;
  if (const Json* blocked = synced.Get("blocked")) {
    if (!blocked->is_null()) {
      Json r = Json::MakeObject();
      r.Set("ok", false); r.Set("error", StrOf(*blocked, "code").empty() ? "NOT_READY" : StrOf(*blocked, "code")); r.Set("message", "this desktop cannot read the journal up to its head: update before giving a device access");
      return r;
    }
  }
  const Json* caught_up = synced.Get("caughtUp");
  if (!caught_up || !caught_up->as_bool()) {
    Json r = Json::MakeObject();
    r.Set("ok", false); r.Set("error", "NOT_READY"); r.Set("message", "this desktop has not applied the whole journal yet");
    return r;
  }
  return synced;
}

// What removing a device needs: the membership chain at the Hub's head and the current epoch. Content that cannot be read (a blocked entry, which the device to be removed
// may have sent itself) does not stand in the way; the chain is verified on its own, and the replica stays where it stopped.
Json HubServer::SyncMembership(int64_t now) {
  const Json synced = Sync(now);
  if (!IsOk(synced)) return synced;
  const Json* blocked = synced.Get("blocked");
  if (blocked && !blocked->is_null()) return LearnMembership();
  const Json* caught_up = synced.Get("caughtUp");
  if (!caught_up || !caught_up->as_bool()) {
    Json r = Json::MakeObject();
    r.Set("ok", false); r.Set("error", "NOT_READY"); r.Set("message", "this desktop has not applied the whole journal yet");
    return r;
  }
  return synced;
}

Json HubServer::NewPairingCode(const Json& routes, int64_t now) {
  Json options = Json::MakeObject();
  options.Set("routes", routes); options.Set("now", now);
  return desktop_->PairingBegin(options);
}

Json HubServer::Checkpoint(int64_t now) {
  { const Json current = SyncCurrent(now); if (!IsOk(current)) return current; }
  const Json snap = desktop_->Snapshot();
  if (!IsOk(snap)) return snap;
  const Json stored = hub_->Call("putSnapshot", Args({*snap.Get("snapshot")}), now);
  if (!IsOk(stored)) return stored;
  Json r = Json::MakeObject();
  r.Set("ok", true); r.Set("stored", *stored.Get("stored"));
  return r;
}

// Journals a membership record the desktop signed. A device added after a key rotation (and a replacement Recovery Kit is one) starts from a snapshot of
// the new epoch, so the Hub asks for one first: make it and try again. Returns the Hub's answer, or the checkpoint's when that is what failed.
Json HubServer::SubmitMembership(const Json& record, int64_t now) {
  Json add = hub_->Call("appendMember", Args({record}), now);
  if (!IsOk(add) && StrOf(add, "error") == "SNAPSHOT_REQUIRED") {
    const Json cp = Checkpoint(now);
    if (!IsOk(cp)) return cp;
    add = hub_->Call("appendMember", Args({record}), now);
  }
  return add;
}

Json HubServer::Approve(const std::string& pairing_id, int64_t now) {
  { const Json current = SyncCurrent(now); if (!IsOk(current)) return current; }  // the desktop must hold everything the Hub holds before it signs a record on top of it
  const Json decided = desktop_->PairingDecide(pairing_id, true, now);
  if (!IsOk(decided)) return decided;
  const Json add = SubmitMembership(*decided.Get("record"), now);
  if (!IsOk(add)) { desktop_->CancelMembership(); return add; }  // the phone keeps waiting; the person may approve again
  desktop_->PairingPublish(pairing_id);  // only now may the phone read the approval
  Sync(now);
  Log("approved a device");
  Json r = Json::MakeObject();
  r.Set("ok", true);
  return r;
}

Json HubServer::Deny(const std::string& pairing_id, int64_t now) {
  const Json decided = desktop_->PairingDecide(pairing_id, false, now);
  if (!IsOk(decided)) return decided;
  Json r = Json::MakeObject();
  r.Set("ok", true);
  return r;
}

Json HubServer::CreateRecoveryKit(int64_t now) {
  { const Json current = SyncCurrent(now); if (!IsOk(current)) return current; }
  const Json kit = desktop_->CreateRecoveryKit();
  if (!IsOk(kit)) return kit;
  const Json add = SubmitMembership(*kit.Get("record"), now);  // after a revocation the new epoch needs a snapshot first, as for a new device
  if (!IsOk(add)) { desktop_->CancelMembership(); return add; }
  Sync(now);
  return kit;
}

Json HubServer::Revoke(const std::string& device, int64_t now) {
  { const Json current = SyncMembership(now); if (!IsOk(current)) return current; }
  const Json revoked = desktop_->RevokeDevice(device);
  if (!IsOk(revoked)) return revoked;
  const Json add = SubmitMembership(*revoked.Get("record"), now);
  if (!IsOk(add)) { desktop_->CancelMembership(); return add; }
  Sync(now);
  Log("revoked " + device.substr(0, 6));
  Json r = Json::MakeObject();
  r.Set("ok", true);
  return r;
}

// After a restart (or at any time): finish what a crash interrupted. A founding record the Hub never got, a membership record that was signed but not
// journaled, and an approval the phone is waiting to read.
Json HubServer::Resume(int64_t now) {
  Sync(now);  // a record the Hub already journaled comes back through here and stops being pending
  const Json pending = desktop_->PendingMembership();
  const Json* record = pending.Get("record");
  Json r = Json::MakeObject();
  r.Set("ok", true);
  if (record && !record->is_null() && hub_->hub().HostingFence().empty()) {  // a fenced Hub takes no record: it is kept, neither sent nor dropped
    if (StrOf(*record, "type") == "vault.create") {
      if (!hub_->hub().has_vault()) {
        const Json created = hub_->Call("createVault", Args({*record}), now);
        if (!IsOk(created)) { r.Set("ok", false); r.Set("error", *created.Get("error")); return r; }
      }
    } else {
      const Json add = SubmitMembership(*record, now);
      if (!IsOk(add)) {
        const std::string error = StrOf(add, "error");
        if (error == "UNAVAILABLE" || error == "RATE_LIMITED" || error == "STORAGE") {  // the Hub could not take it just now: the work is kept, and Resume tries again
          r.Set("ok", false); r.Set("error", error); r.Set("message", "the Hub could not take the pending membership record yet; it is kept");
          return r;
        }
        desktop_->CancelMembership();  // the chain moved on without it, or the Hub refuses it for good: it is not going to be journaled
        r.Set("cancelled", true);
      }
    }
    Sync(now);
  }
  const Json published = desktop_->PairingPublishJournaled();
  if (IsOk(published)) r.Set("published", *published.Get("published"));
  return r;
}

}  // namespace crescent::sync
