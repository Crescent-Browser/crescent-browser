// Copyright 2026 Crescent Authors. MIT License.
// The driver of a move of the whole Hub (hosting_move.h), against a sync service and an accounts service played by the test. The computer is a real DesktopHub or a real hosted
// DesktopReplica; the service's copy of the vault is a Hub and its records are the real signed ones. Every network call is made to fail in each way (lost before or after it took
// effect, refused, unsigned, signed by another key) and every durable write is followed or preceded by a crash, one run each, and every run ends in the same check: exactly one place
// serves the vault, no edit is lost or doubled, and every file opens.
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "native/core/sync/crescent_sync.h"
#include "native/core/sync/desktop.h"
#include "native/core/sync/desktop_replica.h"
#include "native/core/sync/envelope.h"
#include "native/core/sync/hosting_move.h"
#include "native/core/sync/hosting_transfer.h"
#include "native/core/sync/hub_client.h"
#include "native/core/sync/hub_move.h"
#include "native/core/sync/membership.h"
#include "native/core/sync/providers/openssl_crypto.h"
#ifdef CRESCENT_TEST_BROWSER_FOLLOW  // set by the CMake build alone, which has the stand-ins in test/follow
#include "crescent/hosted_follow_core.h"
#include "crescent/sync_replica_service.h"
#endif
#include "native/core/sync/publisher.h"
#include "native/core/sync/store.h"
#include "native/core/sync/transport.h"

using namespace crescent::sync;
using crescent::sync::providers::OpenSslCrypto;

namespace {

int g_failures = 0, g_checks = 0, g_runs = 0;
std::string g_scenario;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures < 40) std::fprintf(stderr, "FAIL [%s] %s\n", g_scenario.c_str(), what.c_str());
  }
}
const Json& At(const Json& o, const char* k) { static const Json none; const Json* v = o.Get(k); return v ? *v : none; }
std::string S(const Json& o, const char* k) { const Json& v = At(o, k); return v.is_string() ? v.as_string() : std::string(); }
int64_t IntOf(const Json& o, const char* k) { const Json& v = At(o, k); return v.is_int() ? v.as_int() : 0; }
bool True(const Json& o, const char* k) { const Json& v = At(o, k); return v.is_bool() && v.as_bool(); }
bool Ok(const Json& r) { return True(r, "ok"); }
Json Must(const Json& r, const std::string& what) { Check(Ok(r), what + ": " + CanonicalJson(r).substr(0, 300)); return r; }
Json Object(std::initializer_list<std::pair<const char*, Json>> fields) {
  Json o = Json::MakeObject();
  for (const auto& f : fields) o.Set(f.first, f.second);
  return o;
}
Json List(std::initializer_list<Json> items) { Json a = Json::MakeArray(); for (const Json& i : items) a.Push(i); return a; }
Json ArrayOf(const std::vector<Json>& items) { Json a = Json::MakeArray(); for (const Json& i : items) a.Push(i); return a; }
Json FilesOf(BlobStore* blobs) {
  Json a = Json::MakeArray();
  for (const auto& [hash, bytes] : blobs->List()) a.Push(Object({{"hash", Json(hash)}, {"bytes", Json(bytes)}}));
  return a;
}

int64_t g_now = 1'800'000'000'000;
int64_t Now() { return ++g_now; }

Json Command(const std::string& id, std::initializer_list<Json> ops) {
  return Object({{"id", Json(id)}, {"actor", Object({{"type", Json("user")}})}, {"ops", List(ops)}});
}
Json PinCommand(const std::string& id) {
  return Command("cmd-" + id, {Object({{"op", Json("node.create")}, {"id", Json(id)}, {"type", Json("pin")}, {"parent", Json("sa")}, {"pos", Json("n")},
                                       {"content", Object({{"url", Json("https://example.com/" + id)}, {"title", Json(id)}})}})});
}
Json SpaceOp() {
  return Object({{"op", Json("node.create")}, {"id", Json("sa")}, {"type", Json("space")}, {"parent", Json("pa")}, {"pos", Json("a")}, {"meta", Object({{"name", Json("Home")}})}});
}
Json ProfileOp() {
  return Object({{"op", Json("node.create")}, {"id", Json("pa")}, {"type", Json("profile")}, {"parent", Json("root")}, {"pos", Json("a")}, {"meta", Object({{"name", Json("Default")}})}});
}

// ---- the power: a crash at one durable write ----
struct Power {
  int writes = 0;       // durable writes so far: committed transactions, files kept
  int crash_at = -1;    // the write the computer dies at
  bool after = false;   // after it is durable, else before
  bool dead = false;    // nothing it does from here has any effect, until it is started again
  // Returns false when the write must not happen. `dies`: the computer dies once it has happened.
  bool Write(bool* dies) {
    *dies = false;
    if (dead) return false;
    if (++writes != crash_at) return true;
    if (!after) { dead = true; return false; }
    *dies = true;
    return true;
  }
};

struct CrashStore {
  MemoryStore rows;
  Power* power;
  crescent_store table{};
  explicit CrashStore(Power* p) : power(p) {
    table.struct_size = sizeof(table);
    table.user = this;
    table.begin = [](void* u) { auto* s = static_cast<CrashStore*>(u); return s->power->dead ? 1 : s->rows.table()->begin(s->rows.table()->user); };
    table.commit = [](void* u) {
      auto* s = static_cast<CrashStore*>(u);
      bool dies = false;
      if (!s->power->Write(&dies)) { s->rows.table()->rollback(s->rows.table()->user); return 1; }
      const int r = s->rows.table()->commit(s->rows.table()->user);
      if (dies) s->power->dead = true;
      return r;
    };
    table.rollback = [](void* u) { auto* s = static_cast<CrashStore*>(u); return s->rows.table()->rollback(s->rows.table()->user); };
    table.put = [](void* u, const char* space, const uint8_t* key, size_t key_len, const uint8_t* value, size_t value_len) {
      auto* s = static_cast<CrashStore*>(u);
      return s->power->dead ? 1 : s->rows.table()->put(s->rows.table()->user, space, key, key_len, value, value_len);
    };
    table.get = [](void* u, const char* space, const uint8_t* key, size_t key_len, crescent_buffer* out) {
      auto* s = static_cast<CrashStore*>(u);
      return s->power->dead ? 1 : s->rows.table()->get(s->rows.table()->user, space, key, key_len, out);
    };
    table.del = [](void* u, const char* space, const uint8_t* key, size_t key_len) {
      auto* s = static_cast<CrashStore*>(u);
      return s->power->dead ? 1 : s->rows.table()->del(s->rows.table()->user, space, key, key_len);
    };
    table.scan = [](void* u, const char* space, const uint8_t* prefix, size_t prefix_len, crescent_scan_fn fn, void* ctx) {
      auto* s = static_cast<CrashStore*>(u);
      return s->power->dead ? 1 : s->rows.table()->scan(s->rows.table()->user, space, prefix, prefix_len, fn, ctx);
    };
  }
  CrashStore(const CrashStore&) = delete;
  bool Clear() {
    bool dies = false;
    if (!power->Write(&dies)) return false;
    rows.Load(Json::MakeObject());
    if (dies) power->dead = true;
    return true;
  }
};

struct CrashBlobs : BlobStore {
  MemoryBlobStore files;
  Power* power;
  explicit CrashBlobs(Power* p) : power(p) {}
  bool Has(const std::string& hash) override { return !power->dead && files.Has(hash); }
  bool Put(const std::string& hash, const Bytes& sealed) override {
    bool dies = false;
    if (!power->Write(&dies)) return false;
    const bool r = files.Put(hash, sealed);
    if (dies) power->dead = true;
    return r;
  }
  std::optional<Bytes> Get(const std::string& hash) override { return power->dead ? std::nullopt : files.Get(hash); }
  bool Delete(const std::string& hash) override { return !power->dead && files.Delete(hash); }
  std::vector<std::pair<std::string, int64_t>> List() override { return files.List(); }
};

// ---- the sync service, played ----
struct Booking {
  std::string move_id, direction, source, destination, state, member;  // registered, staged, paused; activated, completed, closed
  int64_t deadline = 0;
};
struct Outcome {
  std::string result, direction, source, destination;
  Json evidence;
};

struct Service {
  OpenSslCrypto provider;
  Crypto crypto;
  KeyPair key;
  std::unique_ptr<MemoryStore> store;
  std::unique_ptr<MemoryBlobStore> files;
  std::unique_ptr<PersistentHub> hub;
  std::string vault;
  std::string booked_vault;  // the vault of the latest booking: an upload books one the service does not hold yet
  std::string phase;  // "", "active", "staged", "paused", "moved"
  Json receipt;
  Json offer, intent, staged_membership, staged_checkpoint;
  MemoryBlobStore staged;
  std::optional<Booking> booking;
  std::map<std::string, Outcome> outcomes;
  std::vector<Json> published;  // every receipt, as the accounts service publishes them
  bool retired = false, lapsed = false;
  int short_listings = 0;  // listings of a paused service that leave one file out
  static constexpr int64_t kPauseMs = 15 * 60 * 1000;

  Service() : crypto(provider.table()), key(crypto.Generate()) { Empty(); }
  std::string Key() const { return Base64(key.public_key); }
  void Empty() {
    store = std::make_unique<MemoryStore>();
    files = std::make_unique<MemoryBlobStore>();
    hub = std::make_unique<PersistentHub>(&crypto, store->table(), files.get());
  }
  Hub& state() { return hub->hub(); }
  HostingPosition Position() const {
    HostingPosition p;
    if (receipt.is_object()) { p.index = IntOf(At(receipt, "payload"), "index"); p.hash = HostingTransferHash(crypto, receipt); }
    return p;
  }
  std::string KitDevice() {
    const Json members = ActiveMembers(state().records());
    for (const Json& member : members.items())
      if (S(member, "role") == "recovery") return S(member, "device");
    return std::string();
  }
  bool Recovery() {
    return !KitDevice().empty();
  }

  Json Fail(const std::string& code) { return Object({{"ok", Json(false)}, {"error", Json(code)}}); }
  Json Done(std::initializer_list<std::pair<const char*, Json>> fields = {}) {
    Json r = Object({{"ok", Json(true)}});
    for (const auto& f : fields) r.Set(f.first, f.second);
    return r;
  }

  // ---- what the accounts service does to it ----
  Json Book(const std::string& move_id, const std::string& direction, const std::string& source, const std::string& destination, const std::string& member) {
    CloseStalled();
    if (outcomes.count(move_id)) return Fail("MOVE_CANCELLED");
    if (booking && (booking->state == "registered" || booking->state == "staged" || booking->state == "paused")) {
      const Booking& b = *booking;
      return b.move_id == move_id && b.direction == direction && b.source == source && b.destination == destination ? Done() : Fail("MOVE_IN_PROGRESS");
    }
    if (direction == "to-cloud") {
      if (!retired && !vault.empty() && state().head()) return Fail("MOVE_IN_PROGRESS");
    } else if (retired || vault.empty() || !state().head() || (!phase.empty() && phase != "active")) {
      return Fail("NOT_READY");
    }
    booking = Booking{move_id, direction, source, destination, "registered", member, 0};
    return Done();
  }
  void Close() {
    Booking& b = *booking;
    const Json refusal = RefuseHostingTransfer(crypto, booked_vault, b.move_id, b.direction, key);
    outcomes[b.move_id] = Outcome{"refused", b.direction, b.source, b.destination, refusal};
    if (b.direction == "to-cloud") {
      phase = receipt.is_object() ? "active" : "";
      offer = Json();
      staged = MemoryBlobStore();
    } else {
      phase = "active";
      intent = Json();
    }
    b.state = "closed";
  }
  void CloseStalled() {
    if (booking && booking->direction == "to-personal" && booking->state == "paused" && g_now > booking->deadline) Close();
  }
  bool OpenBooking(const std::string& move_id) const {
    return booking && booking->move_id == move_id && (booking->state == "registered" || booking->state == "staged" || booking->state == "paused");
  }

  // ---- its routes ----
  std::optional<Bytes> KeyFor(const std::string& device, const std::string& route, const std::string& body) {
    if (!vault.empty()) if (const auto member = state().MemberOf(device)) return member->public_key;
    const bool incoming = booking && booking->direction == "to-cloud";
    if (!incoming) return std::nullopt;
    if (route == "/v2/hosting/activate" || route.rfind("/v2/hosting/", 0) == 0) {
      const Json* records = staged_membership.is_array() ? &staged_membership : nullptr;
      Json parsed;
      if (route == "/v2/hosting/preflight" || route == "/v2/hosting/prepare") { parsed = ParseJson(body); records = parsed.Get("membership"); }
      if (records) for (const Json& record : records->items())
        if (S(record, "device") == device && record.Get("publicKey")) return DecodeBase64(S(record, "publicKey"), 65, 65);
    }
    if (route == "/v2/vault") {
      const Json record = ParseJson(body);
      return DecodeBase64(S(record, "publicKey"), 65, 65);
    }
    return std::nullopt;
  }
  bool Signed(const HttpRequest& request, const Bytes& public_key) {
    RequestParts parts;
    parts.method = request.method; parts.path = request.target; parts.body = ToBytes(request.body);
    parts.timestamp = std::stoll(request.headers.at("Crescent-Timestamp")); parts.nonce = request.headers.at("Crescent-Nonce"); parts.device = request.headers.at("Crescent-Device");
    return DeviceIdOf(crypto, public_key) == parts.device && VerifyRequest(crypto, public_key, parts, request.headers.at("Crescent-Signature"));
  }
  static HttpResponse Unsigned(int status, const std::string& code) {
    return HttpResponse{.status = status, .headers = {}, .body = "{\"error\":\"" + code + "\"}"};
  }
  HttpResponse Sign(const HttpRequest& request, int status, const std::string& payload, const KeyPair& with) {
    return HttpResponse{.status = status,
                        .headers = {{"Crescent-Hub-Signature", SignResponse(crypto, with.handle, {request.headers.at("Crescent-Signature"), status, ToBytes(payload)})}},
                        .body = payload};
  }
  static std::pair<int, std::string> Wire(Json body) {
    int status = 200;
    if (!Ok(body)) { const ErrorInfo* error = LookupError(S(body, "error")); status = error ? error->status : 400; }
    body.Erase("ok");
    return {status, CanonicalJson(body)};
  }

  HttpResponse Handle(const HttpRequest& request) {
    const size_t at = request.target.find("/v2/", 1);
    const std::string route = request.target.substr(at);
    const std::string name = request.target.substr(11, at - 11);
    const std::string device = request.headers.at("Crescent-Device");
    if (route == "/v2/hosting/switch" || route == "/v2/hosting/outcome" || route == "/v2/hosting/acknowledge") return MoveScoped(request, route);
    const bool founding = route == "/v2/vault";
    const bool incoming = booking && booking->direction == "to-cloud";
    if (retired && !incoming) return Unsigned(404, "NOT_FOUND");
    if (vault.empty() && !incoming && !founding) return Unsigned(404, "NOT_FOUND");
    const std::optional<Bytes> public_key = founding ? std::optional<Bytes>(DecodeBase64(S(ParseJson(request.body), "publicKey"), 65, 65)) : KeyFor(device, route, request.body);
    if (!public_key || !Signed(request, *public_key)) return Unsigned(401, "UNAUTHORIZED");
    if (!vault.empty()) if (const auto member = state().MemberOf(device); member && !member->active) {  // removed: only a move's own key still answers (above)
      const auto [status, payload] = Wire(Fail("DEVICE_REVOKED"));
      return Sign(request, status, payload, key);
    }
    if (route.rfind("/v2/blob/", 0) == 0 && request.method == "GET") {
      const std::optional<Bytes> file = files->Get(route.substr(9));
      if (file) return Sign(request, 200, ToString(*file), key);
      const auto [status, payload] = Wire(Fail("NOT_FOUND"));
      return Sign(request, status, payload, key);
    }
    if (founding) vault = name;
    const auto [status, payload] = Wire(Answer(request, route, device));
    return Sign(request, status, payload, key);
  }

  Json Answer(const HttpRequest& request, const std::string& route, const std::string& device) {
    CloseStalled();
    if (route.rfind("/v2/hosting/", 0) == 0) return Hosting(request, route, device);
    if (route == "/v2/status") {
      int64_t bytes = 0;
      for (const auto& file : files->List()) bytes += file.second;
      return Done({{"bytes", Json(bytes + 4096)}, {"state", Json(lapsed ? "lapsed" : "active")}});
    }
    if (route.rfind("/v2/ops?after=", 0) == 0) return hub->Call("pull", List({Json(device), Json(static_cast<int64_t>(std::stoll(route.substr(14)))), Json(100)}), Now());
    if (route.rfind("/v2/blobs?after=", 0) == 0) {
      const size_t limit = route.find("&limit=");
      Json listed = hub->Call("listBlobs", List({Json(device), Json(route.substr(16, limit - 16)), Json(static_cast<int64_t>(std::stoll(route.substr(limit + 7))))}), Now());
      if (short_listings && phase == "paused") {
        --short_listings;
        std::vector<Json> all = At(listed, "blobs").items();
        all.pop_back();
        listed.Set("blobs", ArrayOf(all));
      }
      return listed;
    }
    if (route == "/v2/handover" && request.method == "GET") return hub->Call("handover", List({Json(device)}), Now());
    if (route == "/v2/bootstrap") return hub->Call("bootstrap", List({Json(device)}), Now());
    if (route == "/v2/snapshot" && request.method == "GET") {
      const std::optional<Json> kept = state().snapshot();
      if (!kept) return Fail("NOT_FOUND");
      Json answer = *kept;
      answer.Set("ok", true);
      return answer;
    }
    const Json body = ParseJson(request.body);
    const bool booked = booking && booking->direction == "to-personal" && booking->state == "registered" && booking->member == device;
    if (phase == "paused") return Fail("MOVE_IN_PROGRESS");
    if (phase == "moved") return Fail("HUB_MOVED");
    if (lapsed) {
      const bool exporting = route == "/v2/snapshot" && booked && IntOf(body, "upTo") == state().head();
      const bool repair = route == "/v2/members" && booked && !Recovery() && S(body, "type") == "member.add" && S(body, "role") == "recovery";
      if (!exporting && !repair) return Fail("ENTITLEMENT_INACTIVE");
    }
    if (route == "/v2/vault") return hub->Call("createVault", List({body}), Now());
    if (route == "/v2/members") return hub->Call("appendMember", List({body}), Now());
    if (route == "/v2/ops") return hub->Call("append", List({body}), Now());
    if (route == "/v2/ack") return hub->Call("ack", List({Json(device), *body.Get("seq")}), Now());
    if (route == "/v2/snapshot" && request.method == "PUT") return hub->Call("putSnapshot", List({body}), Now());
    return Fail("NOT_FOUND");
  }

  std::optional<Json> Ended(const std::string& move_id) {
    const auto found = outcomes.find(move_id);
    if (found == outcomes.end()) return std::nullopt;
    return Fail(found->second.result == "refused" ? "MOVE_CANCELLED" : "MOVE_IN_PROGRESS");
  }
  bool Committed(const std::string& move_id) const {
    const auto found = outcomes.find(move_id);
    return found != outcomes.end() && found->second.result == "committed";
  }

  Json Hosting(const HttpRequest& request, const std::string& route, const std::string& device) {
    try {
      if (route == "/v2/hosting/status") {
        Json current = Json();
        if (!phase.empty()) current = Object({{"phase", Json(phase)}, {"receipt", receipt}});
        return Done({{"state", current}, {"head", Json(state().head())}});
      }
      if (route.find("/blob/") != std::string::npos) {
        const std::string move_id = route.substr(12, 36), hash = route.substr(route.rfind('/') + 1);
        if (auto ended = Ended(move_id)) return *ended;
        if (!OpenBooking(move_id) || booking->state != "staged") return Fail("NOT_FOUND");
        if (lapsed) return Fail("ENTITLEMENT_INACTIVE");
        const Bytes sealed = ToBytes(request.body);
        if (Hex(crypto.Sha256(sealed)) != hash) return Fail("BLOB_MISMATCH");
        const bool there = staged.Has(hash);
        staged.Put(hash, sealed);
        return Done({{"stored", Json(!there)}});
      }
      const Json body = ParseJson(request.body);
      if (route == "/v2/hosting/preflight" || route == "/v2/hosting/prepare") {
        const Json& record = route == "/v2/hosting/prepare" ? At(body, "offer") : At(body, "intent");
        const std::string move_id = S(At(record, "payload"), "moveId");
        if (outcomes.count(move_id)) {
          if (Committed(move_id) && route == "/v2/hosting/preflight") return Done({{"ready", Json(true)}});
          if (Committed(move_id)) return Done({{"receipt", outcomes[move_id].evidence}});
          return Fail("MOVE_CANCELLED");
        }
        if (!OpenBooking(move_id) || booking->direction != "to-cloud") return Fail("NOT_FOUND");
        if (lapsed) return Fail("ENTITLEMENT_INACTIVE");
        HostingExpected expected;
        expected.source = DecodeBase64(booking->source, 65, 65);
        expected.destination = key.public_key;
        expected.previous = Position();
        if (route == "/v2/hosting/preflight") {
          VerifyHostingIntent(crypto, record, At(body, "membership"), expected);
          return Done({{"ready", Json(true)}});
        }
        if (booking->state == "staged" && record != offer) return Fail("MOVE_IN_PROGRESS");
        VerifyHostingOffer(crypto, record, At(body, "membership"), expected);
        VerifyHostingCheckpoint(crypto, record, At(body, "membership"), At(body, "checkpoint"));
        offer = record;
        staged_membership = At(body, "membership");
        staged_checkpoint = At(body, "checkpoint");
        booking->state = "staged";
        phase = "staged";
        return Done({{"staged", Json(true)}});
      }
      if (route == "/v2/hosting/activate") {
        const std::string move_id = S(body, "moveId");
        if (Committed(move_id)) return Done({{"receipt", outcomes[move_id].evidence}});
        if (auto ended = Ended(move_id)) return *ended;
        if (!OpenBooking(move_id)) return Fail("NOT_FOUND");
        if (booking->state != "staged") return Fail("NOT_READY");
        try {
          VerifyHostingCopy(crypto, offer, staged_membership, staged_checkpoint, FilesOf(&staged));
        } catch (const ProtocolError&) {
          return Fail("NOT_READY");
        }
        if (lapsed) return Fail("ENTITLEMENT_INACTIVE");
        HostingExpected expected;
        expected.source = DecodeBase64(booking->source, 65, 65);
        expected.previous = Position();
        const Json made = AcceptHostingTransfer(crypto, offer, key, staged_membership, expected);
        Empty();
        Must(hub->Call("seed", List({Object({{"membership", staged_membership}, {"snapshot", staged_checkpoint}})}), Now()), "the service installs the copy");
        for (const auto& [hash, bytes] : staged.List()) files->Put(hash, *staged.Get(hash));
        staged = MemoryBlobStore();
        vault = booked_vault;
        retired = false;
        phase = "active";
        receipt = made;
        published.push_back(made);
        booking->state = "activated";
        outcomes[move_id] = Outcome{"committed", "to-cloud", booking->source, booking->destination, made};
        return Done({{"receipt", made}});
      }
      if (route == "/v2/hosting/pause") {
        const Json& record = At(body, "intent");
        const std::string move_id = S(At(record, "payload"), "moveId");
        if (auto ended = Ended(move_id)) return *ended;
        if (!OpenBooking(move_id) || booking->direction != "to-personal") return Fail("NOT_FOUND");
        if (booking->member != device) return Fail("UNAUTHORIZED");
        if (booking->state == "paused") return record == intent ? Done({{"paused", Json(true)}, {"deadline", Json(booking->deadline)}}) : Fail("MOVE_IN_PROGRESS");
        const std::optional<Json> checkpoint = state().snapshot();
        if (!checkpoint || IntOf(*checkpoint, "upTo") != state().head()) return Fail("NOT_READY");
        HostingExpected expected;
        expected.source = key.public_key;
        expected.destination = DecodeBase64(booking->destination, 65, 65);
        expected.previous = Position();
        expected.minimum_head = state().head();
        const Json records = ArrayOf(state().records());
        VerifyHostingIntent(crypto, record, records, expected);
        VerifyHostingCopy(crypto, record, records, *checkpoint, FilesOf(files.get()));
        intent = record;
        phase = "paused";
        booking->state = "paused";
        booking->deadline = g_now + kPauseMs;
        return Done({{"paused", Json(true)}, {"deadline", Json(booking->deadline)}});
      }
    } catch (const ProtocolError& e) {
      return Fail(e.code());
    }
    return Fail("NOT_FOUND");
  }

  // switch, outcome and acknowledge: signed with the pin of the move, answered unsigned.
  HttpResponse MoveScoped(const HttpRequest& request, const std::string& route) {
    const Json body = ParseJson(request.body);
    const std::string move_id = route == "/v2/hosting/switch" ? S(At(At(body, "ready"), "payload"), "moveId") : S(body, "moveId");
    std::string pin;
    if (const auto found = outcomes.find(move_id); found != outcomes.end()) pin = found->second.direction == "to-cloud" ? found->second.source : found->second.destination;
    else if (booking && booking->move_id == move_id) pin = booking->direction == "to-cloud" ? booking->source : booking->destination;
    if (pin.empty()) return Unsigned(404, "NOT_FOUND");
    if (!Signed(request, DecodeBase64(pin, 65, 65))) return Unsigned(401, "UNAUTHORIZED");
    const auto plain = [](Json answer) {
      const auto [status, payload] = Wire(std::move(answer));
      return HttpResponse{.status = status, .headers = {}, .body = payload};
    };
    CloseStalled();
    const auto recorded = outcomes.find(move_id);
    if (route == "/v2/hosting/acknowledge") return plain(recorded == outcomes.end() ? Fail("NOT_READY") : Done());
    if (route == "/v2/hosting/outcome") {
      if (recorded != outcomes.end()) {
        Json view = Object({{"moveId", Json(move_id)}, {"result", Json(recorded->second.result)}});
        view.Set(recorded->second.result == "committed" ? "receipt" : "refusal", recorded->second.evidence);
        return plain(Done({{"outcome", view}}));
      }
      if (!OpenBooking(move_id)) return plain(Fail("NOT_FOUND"));
      return plain(Done({{"outcome", Object({{"moveId", Json(move_id)}, {"result", Json("open")}, {"state", Json(booking->state)}})}}));
    }
    const auto terminal = [&](const Outcome& outcome) {
      if (outcome.result == "committed") return Done({{"receipt", outcome.evidence}});
      Json r = Fail("MOVE_CANCELLED");
      r.Set("refusal", outcome.evidence);
      return r;
    };
    if (recorded != outcomes.end()) return plain(terminal(recorded->second));
    if (!booking || booking->move_id != move_id || booking->direction != "to-personal") return plain(Fail("NOT_FOUND"));
    if (booking->state == "registered") return plain(Fail("NOT_READY"));
    if (booking->state != "paused") return plain(Fail("MOVE_IN_PROGRESS"));
    const Json& ready = At(body, "ready");
    if (S(At(ready, "payload"), "moveId") != move_id || At(ready, "payload") != At(intent, "payload")) return plain(Fail("MOVE_IN_PROGRESS"));
    try {
      HostingExpected expected;
      expected.destination = DecodeBase64(booking->destination, 65, 65);
      expected.previous = Position();
      const Json made = SwitchHostingTransfer(crypto, ready, key, ArrayOf(state().records()), expected);
      receipt = made;
      published.push_back(made);
      phase = "moved";
      booking->state = "completed";
      retired = true;
      outcomes[move_id] = Outcome{"committed", "to-personal", booking->source, booking->destination, made};
      return plain(Done({{"receipt", made}}));
    } catch (const ProtocolError& e) {
      return plain(Fail(e.code()));
    }
  }
};

// ---- the accounts service, played ----
constexpr char kPlacement[] = "6f9b4c1e-2d3a-4b5c-8d7e-1a2b3c4d5e6f";  // the relationship of the account's placement

// As strict as the real one about what a booking and a cancel have to name: a driver that leaves something out, or changes it between two tries, is refused here too.
struct Accounts {
  // A move it has heard of, and the placement it was named with.
  struct Row {
    std::string direction, relationship;
    int64_t sequence = 0;
  };
  Service* service;
  std::set<std::string> closed;
  std::map<std::string, Row> rows;  // move id -> what it was booked, or cancelled, with
  int64_t unbooked = 0;             // moves cancelled before they were booked: each advances the placement
  std::vector<Json> requests;       // every request that reached it
  bool stopping = false;
  bool strangers = false;  // no claim to have founded a vault is taken
  const char* refuses = nullptr;  // every booking is refused with this, and what it had booked is closed
  explicit Accounts(Service* s) : service(s) {}
  static Json Reply(int status, Json body) { return Object({{"status", Json(status)}, {"body", std::move(body)}}); }
  static Json Error(int status, const char* code) { return Reply(status, Object({{"error", Json(code)}})); }
  int64_t Sequence() const { return static_cast<int64_t>(service->published.size()) + unbooked; }
  // POST /api/hub-setup {"action":"lookup"}.
  Json Lookup() const {
    return Reply(200, Object({{"role", Json("host")}, {"hosting", Json("local")}, {"relationship", Json(kPlacement)}, {"ready", Json(true)}, {"initialized", Json(true)},
                              {"canRelease", Json(false)}, {"moveSeq", Json(Sequence())}, {"move", Json()}}));
  }
  // GET /api/hosted-hub/handover?after=<index>: eight receipts to a page.
  Json Handover(int64_t after) const {
    if (service->published.empty()) return Error(404, "not_found");
    std::vector<Json> page;
    bool more = false;
    for (const Json& receipt : service->published) {
      if (IntOf(At(receipt, "payload"), "index") <= after) continue;
      if (page.size() == 8) {
        more = true;
        break;
      }
      page.push_back(receipt);
    }
    return Reply(200, Object({{"hosting", Json("cloud")}, {"relationship", Json(kPlacement)}, {"vault", Json(service->booked_vault)}, {"hubPublicKey", Json(service->Key())},
                              {"moves", ArrayOf(page)}, {"more", Json(more)}}));
  }
  static bool Names(const Json& request) {
    const Json* sequence = request.Get("sequence");
    return S(request, "relationship").size() == 36 && sequence && sequence->is_int() && sequence->as_int() >= 0;
  }
  static Row Named(const Json& request) { return Row{S(request, "direction"), S(request, "relationship"), IntOf(request, "sequence")}; }
  bool Current(const Json& request) const { return S(request, "relationship") == kPlacement && IntOf(request, "sequence") == Sequence(); }
  // Another move of the account is under way.
  bool Busy(const std::string& move_id) const {
    return std::any_of(rows.begin(), rows.end(), [&](const auto& row) { return row.first != move_id && !closed.count(row.first) && !service->outcomes.count(row.first); });
  }
  // That the account founded the vault it uploads: the vault's founding record, and a claim signed with the key that signs the move. That key is the founder's own, or the one the
  // vault's moves between computers lead to from it, shown by the chain and the moves.
  bool Founder(const Json& request) {
    const Json* record = request.Get("record");
    const Json* membership = request.Get("membership");
    const Json* moves = request.Get("moves");
    if (!record || S(*record, "type") != "vault.create" || S(*record, "vault") != S(request, "vault") || S(request, "proof").empty()) return false;
    const Bytes source = DecodeBase64(S(request, "sourcePublicKey"), 65, 65), founder = DecodeBase64(S(*record, "publicKey"), 65, 65);
    std::string claim = "crescent/v2/hosted-claim";
    claim.push_back('\0');
    claim += CanonicalJson(Object({{"account", Json("account-1")}, {"installation", Json("installation-1")}, {"vault", At(request, "vault")}}));
    if (!service->crypto.Verify(source, ToBytes(claim), DecodeBase64(S(request, "proof"), 64, 64))) return false;
    if (!membership && !moves) return source == founder;
    if (!membership || !moves || !membership->is_array() || !moves->is_array() || membership->items().empty()) return false;
    const std::vector<Json>& handed = moves->items();
    if (handed.empty() || handed.size() > kMaxHubMoves || S(handed.front(), "prev") != kZeroHash || S(handed.front(), "from") != S(*record, "device") ||
        CanonicalJson(membership->items().front()) != CanonicalJson(*record))
      return false;
    for (size_t i = 0; i < handed.size(); ++i)
      if (IntOf(handed[i], "index") != static_cast<int64_t>(i + 1)) return false;
    try {
      return VerifyHubMoves(service->crypto, membership->items(), founder, 0, kZeroHash, handed).hub_key == source;
    } catch (const ProtocolError&) {
      return false;
    }
  }
  // The proof of a move home: an active member of the vault signed all the move says.
  bool Member(const Json& request) {
    const auto member = service->state().MemberOf(S(request, "device"));
    if (!member || !member->active || S(request, "memberProof").empty()) return false;
    std::string message = "crescent/v2/hosted-move";
    message.push_back('\0');
    message += CanonicalJson(Object({{"account", Json("account-1")}, {"destination", At(request, "destinationPublicKey")}, {"device", At(request, "device")},
                                     {"installation", Json("installation-1")}, {"moveId", At(request, "moveId")}, {"source", At(request, "sourcePublicKey")},
                                     {"vault", At(request, "vault")}}));
    return service->crypto.Verify(member->public_key, ToBytes(message), DecodeBase64(S(request, "memberProof"), 64, 64));
  }
  Json Booking(const std::string& phase) {
    Json body = Object({{"phase", Json(phase)}, {"hubPublicKey", Json(service->Key())}});
    if (stopping) body.Set("stopping", true);
    return Reply(200, body);
  }
  Json Handle(const Json& request) {
    requests.push_back(request);
    const std::string action = S(request, "action"), move_id = S(request, "moveId");
    const auto ended = service->outcomes.find(move_id);
    if (action == "prepare") {
      if (!Names(request)) return Error(400, "invalid_move");
      const auto row = rows.find(move_id);
      if (row != rows.end()) {
        if (row->second.relationship != S(request, "relationship") || row->second.sequence != IntOf(request, "sequence")) return Error(409, "move_conflict");
      } else if (!Current(request) || Busy(move_id)) {
        return Error(409, "move_conflict");
      }
      if (refuses) {
        if (service->OpenBooking(move_id)) service->Close();
        return Error(409, refuses);
      }
      if (ended != service->outcomes.end()) return ended->second.result == "committed" ? Booking("committed") : Error(409, "move_cancelled");
      if (closed.count(move_id)) return Error(409, "move_cancelled");
      const std::string direction = S(request, "direction");
      // A vault that was never here has to be shown to be the account's own.
      if (direction == "to-cloud" && service->vault.empty() && service->published.empty() && (strangers || !Founder(request))) return Error(403, "founder_proof_required");
      if (direction == "to-personal") {
        if (S(request, "sourcePublicKey") != service->Key()) return Error(409, "move_unavailable");
        if (!Member(request)) return Error(403, "member_proof_required");
      }
      service->booked_vault = S(request, "vault");
      const Json answer = service->Book(move_id, direction, S(request, "sourcePublicKey"),
                                        direction == "to-personal" ? S(request, "destinationPublicKey") : service->Key(), S(request, "device"));
      if (!Ok(answer)) return Reply(409, Object({{"error", Json("move_retry")}, {"reason", At(answer, "error")}}));
      rows[move_id] = Named(request);
      return Booking("prepared");
    }
    if (action == "cancel") {
      if (ended != service->outcomes.end()) return ended->second.result == "committed" ? Error(409, "move_finished") : Booking("cancelled");
      if (!rows.count(move_id)) {
        // Never booked: the cancel names all a booking would, and takes the placement's next place.
        const std::string direction = S(request, "direction");
        if ((direction != "to-cloud" && direction != "to-personal") || !Names(request) || !Current(request) || Busy(move_id)) return Error(409, "move_conflict");
        if (direction == "to-personal") {
          for (const char* field : {"vault", "device", "sourcePublicKey", "destinationPublicKey"})
            if (S(request, field).empty()) return Error(409, "move_conflict");
          if (!Member(request)) return Error(403, "member_proof_required");
        }
        rows[move_id] = Named(request);
        ++unbooked;
      }
      service->CloseStalled();
      if (service->OpenBooking(move_id)) service->Close();
      closed.insert(move_id);
      return Booking("cancelled");
    }
    if (action == "commit") {
      if (ended == service->outcomes.end()) return Error(409, "receipt_unconfirmed");
      return ended->second.result == "committed" ? Booking("committed") : Error(409, "move_cancelled");
    }
    if (action == "progress") return service->OpenBooking(move_id) ? Booking("prepared") : Error(409, "move_conflict");
    return Error(400, "bad_request");
  }
};

// ---- the network, and what goes wrong on it ----
enum class Fault { kNone, kLostBefore, kLostAfter, kRefused, kRefusedByService, kNotFound, kUnsigned, kForged };
const char* FaultName(Fault f) {
  switch (f) {
    case Fault::kNone: return "none";
    case Fault::kLostBefore: return "lost before";
    case Fault::kLostAfter: return "lost after";
    case Fault::kRefused: return "refused";
    case Fault::kRefusedByService: return "refused, signed";
    case Fault::kNotFound: return "not found, unsigned";
    case Fault::kUnsigned: return "unsigned";
    case Fault::kForged: return "wrongly signed";
  }
  return "";
}
struct Network {
  Service service;
  Accounts accounts{&service};
  Power* power = nullptr;
  int calls = 0, fault_at = -1;
  Fault fault = Fault::kNone;
  bool offline = false;
  bool gone = false;  // every question about the outcome is answered by something that knows no such move
  std::string lose_once;  // the next request of this route is handled, and its answer lost
  Json removal;           // a record another computer made to remove this one, for when the test has the service take it
  std::vector<std::string> log;                 // the calls of the computer, in order
  std::function<void(const std::string&)> saw;  // told before each is handled

  std::optional<Fault> Next(const std::string& name) {
    log.push_back(name);
    if (saw) saw(name);
    if (offline || (power && power->dead)) return std::nullopt;
    return ++calls == fault_at ? fault : Fault::kNone;
  }

  HttpResponse Send(const HttpRequest& request) {
    const std::string route = request.target.substr(request.target.find("/v2/", 1));
    const std::optional<Fault> now = Next(route.substr(0, route.find('?')));
    const HttpResponse lost{.status = 0, .headers = {}, .body = {}};
    if (!now || *now == Fault::kLostBefore) return lost;
    const bool move_scoped = route == "/v2/hosting/switch" || route == "/v2/hosting/outcome" || route == "/v2/hosting/acknowledge";
    if (*now == Fault::kRefused) return Service::Unsigned(503, "UNAVAILABLE");
    if (*now == Fault::kNotFound || (gone && route == "/v2/hosting/outcome")) return Service::Unsigned(404, "NOT_FOUND");
    if (*now == Fault::kRefusedByService) {  // a refusal signed by the service's own key: still no proof of anything
      const std::string payload = "{\"error\":\"MOVE_CANCELLED\"}";
      if (move_scoped) return HttpResponse{.status = 409, .headers = {}, .body = payload};
      return service.Sign(request, 409, payload, service.key);
    }
    HttpResponse response = service.Handle(request);
    if (route == lose_once) {
      lose_once.clear();
      if (*now == Fault::kNone) return lost;
    }
    if (*now == Fault::kLostAfter) return lost;
    if (*now == Fault::kUnsigned) {
      response.headers.clear();
      if (move_scoped) response.body = "{}";
    }
    if (*now == Fault::kForged) {
      const KeyPair other = service.crypto.Generate();
      if (move_scoped) {
        // Receipts and refusals another key signed, whatever the truth is.
        const Json body = ParseJson(request.body);
        const std::string move_id = route == "/v2/hosting/switch" ? S(At(At(body, "ready"), "payload"), "moveId") : S(body, "moveId");
        const Json refusal = RefuseHostingTransfer(service.crypto, service.booked_vault, move_id, "to-personal", other);
        Json forged = Object({{"payload", At(At(body, "ready"), "payload")}, {"memberSignature", At(At(body, "ready"), "memberSignature")},
                              {"sourceSignature", Json(Base64(Bytes(64, 1)))}, {"destinationSignature", At(At(body, "ready"), "destinationSignature")}});
        if (route == "/v2/hosting/switch") response = HttpResponse{.status = 200, .headers = {}, .body = CanonicalJson(Object({{"receipt", forged}}))};
        else if (route == "/v2/hosting/outcome")
          response = HttpResponse{.status = 200, .headers = {}, .body = CanonicalJson(Object({{"outcome", Object({{"result", Json("refused")}, {"refusal", refusal}})}}))};
        else response = Service::Unsigned(409, "NOT_READY");
      } else {
        response.headers["Crescent-Hub-Signature"] = SignResponse(service.crypto, other.handle, {request.headers.at("Crescent-Signature"), response.status, ToBytes(response.body)});
      }
      service.crypto.Release(other.handle);
    }
    return response;
  }

  // A request of the accounts service, with what goes wrong on the way.
  Json Ask(const Json& request) {
    return Accounted("accounts " + S(request, "action"), [&] { return accounts.Handle(request); });
  }
  Json Lookup() {
    return Accounted("accounts lookup", [&] { return accounts.Lookup(); });
  }
  Json Handover(int64_t after) {
    return Accounted("accounts handover", [&] { return accounts.Handover(after); });
  }
  Json Accounted(const std::string& name, const std::function<Json()>& handle) {
    const std::optional<Fault> now = Next(name);
    const Json lost = Object({{"status", Json(0)}});
    if (!now || *now == Fault::kLostBefore) return lost;
    if (*now == Fault::kRefused) return Accounts::Error(503, "hosted_unavailable");
    if (*now == Fault::kNotFound) return Accounts::Error(404, "not_found");
    if (*now == Fault::kRefusedByService) return Accounts::Error(409, "move_retry");
    const Json answer = handle();
    if (*now == Fault::kLostAfter) return lost;
    if (lose_once == name) {
      lose_once.clear();
      return lost;
    }
    if (*now == Fault::kUnsigned || *now == Fault::kForged) return Object({{"status", Json(200)}, {"body", Json("not a booking")}});
    return answer;
  }
};

// ---- the computer: its stores, its keys, and the host of the driver ----
struct Computer : HostingMoveHost {
  OpenSslCrypto provider;
  Crypto crypto;
  Network* net;
  Power power;
  CrashStore device{&power}, journal{&power}, replica_rows{&power}, record{&power}, home_device{&power}, home_journal{&power};
  CrashBlobs files{&power}, home_files{&power};
  Bytes scalar = Bytes(32, 0x21);
  std::optional<Bytes> kept_key;
  Json prompt;  // the pairing request the Hub shows
  std::unique_ptr<DesktopHub> hub;
  std::unique_ptr<DesktopReplica> replica;
  std::unique_ptr<HostingMove> mover;
  int64_t free_bytes = int64_t{1} << 40;
  size_t booking_limit = 1 << 20;
  bool used_fresh = false;
  bool hub_attempt = false;
  bool replica_gone = false;  // it cannot be opened
  std::vector<std::string> acked;                      // the edits this computer was told were made
  std::vector<std::pair<std::string, Bytes>> pages;    // the vault's files

  explicit Computer(Network* n) : crypto(provider.table()), net(n) { n->power = &power; }

  DesktopHub::Config HubConfig(const crescent_store* dev, const crescent_store* rows, BlobStore* blobs) {
    DesktopHub::Config config;
    config.crypto = provider.table();
    config.device_store = dev;
    config.hub_store = rows;
    config.blobs = blobs;
    config.now = Now;
    config.events = DesktopHub::TextEvents([this](const std::string& kind, const std::string& json) { if (kind == "pairing") prompt = ParseJson(json); }, nullptr);
    return config;
  }
  Json OpenHub() {
    hub = std::make_unique<DesktopHub>(HubConfig(&device.table, &journal.table, &files));
    return hub->Open(scalar);
  }
  void OpenReplica() {
    replica = std::make_unique<DesktopReplica>(DesktopReplica::Config{.crypto = provider.table(), .store = &replica_rows.table, .transport = {}, .now = Now,
                                                                      .allow_loopback = false, .hosted_transport = [this](const HttpRequest& r) {
                                                                        Check(!stepping || Signed(), "a signed-out driver makes the replica send " + r.target);
                                                                        return net->Send(r);
                                                                      },
                                                                      .hosted_realm = "production"});
    Must(replica->Open(), "the replica opens");
  }
  void NewMover() {
    HostingMove::Config config;
    config.crypto = provider.table();
    config.store = &record.table;
    config.realm = "production";
    config.account = account;
    config.installation = account.empty() ? "" : "installation-1";
    config.service = [this](const HttpRequest& r) {
      Check(Signed() || r.target.ends_with("/v2/hosting/outcome") || r.target.ends_with("/v2/hosting/acknowledge"), "a signed-out driver sends " + r.target);
      return net->Send(r);
    };
    config.now = [] { return Now(); };
    config.free_bytes = [this] { return free_bytes; };
    config.host = this;
    config.booking_limit = booking_limit;
    mover = std::make_unique<HostingMove>(std::move(config));
  }

  // The move is account-1's. Signed out (""), or with another account, the host makes a new driver.
  std::string account = "account-1";
  bool stepping = false;
  bool Signed() const { return account == "account-1"; }
  void SignAs(const std::string& who) {
    account = who;
    mover.reset();
    NewMover();
  }
  Json Step() {
    stepping = true;
    Json answer = mover->Step();
    stepping = false;
    return answer;
  }

  // ---- HostingMoveHost ----
  Json Accounts(const Json& request) override {
    Check(Signed(), "the accounts service is asked for an account that is not signed in: " + S(request, "action"));
    return net->Ask(request);
  }
  Json Placement() override {
    Check(Signed(), "the accounts service is asked where an account that is not signed in is placed");
    return HostingPlacement(net->Lookup());
  }
  DesktopHub* Hub() override { return hub.get(); }
  bool at_home = false;  // the Hub is the one a move home made
  HostingHubStores HubStores() override {
    if (!at_home) return {&device.table, &journal.table, &files};
    if (used_fresh) return {&home_device.table, &home_journal.table, &home_files};
    return {&home_device.table, &journal.table, &files};
  }
  Bytes HubKeyScalar() override { return at_home ? *kept_key : scalar; }
  const crescent_store* EmptyReplicaStore(const std::string&) override { return replica_rows.Clear() ? &replica_rows.table : nullptr; }
  std::vector<std::pair<std::string, std::string>> Links() override { return {{"Default", "pa"}}; }
  DesktopReplica* Replica() override { return replica_gone ? nullptr : replica.get(); }
  const crescent_store* ReplicaStore() override { return &replica_rows.table; }
  HostingHubStores HomeStores(const std::string&, bool fresh) override {
    used_fresh = fresh;
    if (fresh) return {nullptr, &home_journal.table, &home_files};
    return {nullptr, &journal.table, &files};
  }
  const crescent_store* EmptyDeviceStore(const std::string&) override { return home_device.Clear() ? &home_device.table : nullptr; }
  bool KeepHubKey(const std::string&, const Bytes& key) override {
    bool dies = false;
    if (!power.Write(&dies)) return false;
    kept_key = key;
    if (dies) power.dead = true;
    return true;
  }
  Json Receipts() override {
    Check(Signed(), "the accounts service is asked for receipts for an account that is not signed in");
    return HostingReceipts([this](int64_t after) { return net->Handover(after); });
  }
  bool HubMoveAttempt() override { return hub_attempt; }

  // ---- what the person does ----
  Json HubCommand(const Json& command) { return hub->Call("command", Object({{"command", command}})); }
  Json ReplicaCommand(const Json& command) { return ParseJson(replica->CallText("command", CanonicalJson(Object({{"command", command}})))); }
  void Edit(const std::string& id) {
    if (power.dead) return;
    const Json made = replica ? ReplicaCommand(PinCommand(id)) : hub ? HubCommand(PinCommand(id)) : Json::MakeObject();
    if (Ok(made)) acked.push_back(id);
  }
  void Page(BlobStore* blobs, const std::string& text) {
    const Bytes sealed = ToBytes(text);
    const std::string hash = Hex(crypto.Sha256(sealed));
    blobs->Put(hash, sealed);
    pages.push_back({hash, sealed});
  }

  // Started again after a crash: everything in memory is gone.
  void Reboot(bool upload) {
    mover.reset();
    replica.reset();
    hub.reset();
    power.dead = false;
    if (upload) Must(OpenHub(), "the Hub opens again");
    if (!upload) OpenReplica();
    NewMover();
  }
};

// ---- the two beginnings ----
// A computer that is its own Hub, with a Profile, a Space, two pins and three saved pages.
void OwnHub(Computer& c) {
  Must(c.OpenHub(), "the Hub is founded");
  Must(c.hub->Call("confirmKit", Json::MakeObject()), "its Kit is saved");
  Must(c.HubCommand(Command("cmd-space", {ProfileOp(), SpaceOp()})), "a Profile and a Space");
  c.Edit("pin1");
  c.Edit("pin2");
  for (const char* text : {"saved page one", "saved page two", "saved page three"}) c.Page(&c.files, text);
}

// A vault made at Crescent Cloud that never moved, this computer its founder.
void CloudBorn(Computer& c) {
  c.OpenReplica();
  Service& service = c.net->service;
  const Json identity = Must(c.replica->Hosted("prepare", Object({{"founder", Json(true)}})), "prepare");
  Must(c.replica->Hosted("proof", Object({{"account", Json("account-1")}, {"installation", Json("installation-1")}})), "proof");
  Must(c.replica->Hosted("bind", Object({{"vault", At(identity, "vault")}, {"hubPublicKey", Json(service.Key())}})), "bind");
  service.booked_vault = S(identity, "vault");
  const Json profile = Object({{"local", Json("Default")}, {"profile", Json("pa")}, {"name", Json("Default")}});
  Must(c.replica->Hosted("setup", profile), "setup");
  Must(c.replica->Hosted("confirmKit", profile), "its Kit is saved");
  Must(c.ReplicaCommand(Command("cmd-space", {SpaceOp()})), "a Space");
  c.Edit("pin1");
  c.Edit("pin2");
  Must(c.replica->Sync(), "sent");
  for (const char* text : {"saved page one", "saved page two", "saved page three"}) {
    const Bytes sealed = ToBytes(text);
    const std::string hash = Hex(c.crypto.Sha256(sealed));
    Must(service.hub->PutBlob(S(identity, "device"), hash, sealed, Now()), "a saved page's file");
    c.pages.push_back({hash, sealed});
  }
  Check(service.published.empty(), "made at Crescent Cloud and never moved");
}

// The plan ends with edits of this computer unsent.
void Lapse(Computer& c) {
  c.net->service.lapsed = true;
  c.Edit("queued1");
  c.Edit("queued2");
  c.replica->Sync();
  Check(S(c.replica->Status(), "stopped") == "ENTITLEMENT_INACTIVE" && IntOf(c.replica->Status(), "pending") == 2, "both edits wait");
}

// ---- running a move ----
struct End {
  Json answer;
  std::vector<std::string> states;
  int steps = 0;
};
// Steps until the move is over, waiting as long as each step asks, restarting after a crash. `at_step` is what else happens at a step.
End Drive(Computer& c, bool upload, const std::function<void(const Json&, int)>& at_step = {}, int most = 400) {
  End end;
  bool edited_midway = false;
  for (int i = 0; i < most; ++i) {
    Json answer = c.Step();
    ++end.steps;
    if (c.power.dead) {
      c.Reboot(upload);
      continue;
    }
    if (!Ok(answer)) {
      Check(false, "a step failed: " + CanonicalJson(answer));
      break;
    }
    // The screens have a text for each of the codes hosting_move.h lists, and for no other.
    static const std::set<std::string> listed = {"offline", "unconfirmed", "disk", "planEnded", "deviceLimit", "storageFull", "account", "realm", "updateRequired", "store", "files",
                                                 "membership", "otherMove", "notMember", "notFounder", "notTarget", "unavailable", "refused", "timedOut", "pinMismatch", "conflict",
                                                 "replica", "removing"};
    Check(S(answer, "problem").empty() || listed.count(S(answer, "problem")), "a problem no screen knows: " + S(answer, "problem"));
    const std::string state = S(answer, "state");
    if (end.states.empty() || end.states.back() != state) end.states.push_back(state);
    end.answer = answer;
    if (state == "done" || state == "cancelled" || state == "failed") return end;
    if (state == "kit" && answer.Has("kit")) Must(c.mover->KitSaved(), "the Kit is saved");
    if (!edited_midway && (state == "copying" || state == "switching")) {
      edited_midway = true;
      c.Edit("midway");
      if (c.replica) c.replica->Sync();
      if (c.power.dead) { c.Reboot(upload); continue; }
    }
    if (at_step) at_step(answer, i);
    g_now += IntOf(answer, "nextDelayMs");
  }
  Check(false, "the move did not end: " + CanonicalJson(end.answer));
  return end;
}

void Begin(Computer& c, const char* direction) {
  c.NewMover();
  Must(c.mover->Start(direction), "the move starts");
  c.net->calls = 0;
  c.net->log.clear();
  c.power.writes = 0;
}

// ---- the invariant ----
bool Holds(const Json& view, const std::string& id) { return CanonicalJson(view, 96).find("\"" + id + "\"") != std::string::npos; }

void FilesOpen(Computer& c, BlobStore* at, const std::string& where) {
  for (const auto& [hash, sealed] : c.pages) {
    const std::optional<Bytes> kept = at->Get(hash);
    Check(kept && *kept == sealed, "a file does not open " + where);
  }
}
void Settle(Computer& c) {
  for (int i = 0; i < 4; ++i) c.replica->Sync();
}
void ServiceHolds(Computer& c, const std::string& where) {
  Service& service = c.net->service;
  c.OpenReplica();
  Settle(c);
  Check(IntOf(c.replica->Status(), "pending") == 0, "edits still wait " + where + ": " + CanonicalJson(c.replica->Status()));
  const Json view = ParseJson(c.replica->CallText("tree", "{}"), ParseOptions{false, 128});
  for (const std::string& id : c.acked) Check(Holds(view, id), "an edit is lost " + where + ": " + id);
  FilesOpen(c, service.files.get(), where);
}

// After a move, however it ended: one place serves, nothing is lost, every file opens.
void CheckUpload(Computer& c, const std::string& state) {
  c.net->power = nullptr;
  c.net->fault_at = -1;
  c.net->saw = nullptr;
  c.mover.reset();
  c.replica.reset();
  c.hub.reset();
  Must(c.OpenHub(), "the Hub opens");
  Service& service = c.net->service;
  const std::string fence = c.hub->hub()->hub().HostingFence();
  if (state == "done") {
    Check(fence == "HUB_MOVED", "the computer's Hub is fenced for good: " + fence);
    Check(!Ok(c.HubCommand(PinCommand("after"))), "the old Hub takes no write");
    Check(service.phase == "active" && !service.retired, "the service serves: " + service.phase);
    ServiceHolds(c, "at the service");
  } else {
    Check(fence.empty(), "the Hub serves again: " + fence);
    Check(service.vault.empty() || service.phase.empty() || service.retired, "the service does not serve: " + service.phase);
    c.Edit("after");
    Check(!c.acked.empty() && c.acked.back() == "after", "the Hub takes a write");
    const Json view = c.hub->Call("tree", Json::MakeObject());
    for (const std::string& id : c.acked) Check(Holds(view, id), "an edit is lost at the computer: " + id);
    FilesOpen(c, &c.files, "at the computer");
  }
}

void CheckHome(Computer& c, const std::string& state) {
  c.net->power = nullptr;
  c.net->fault_at = -1;
  c.net->saw = nullptr;
  c.mover.reset();
  Service& service = c.net->service;
  service.lapsed = service.lapsed && state != "done";
  CrashStore& rows = c.used_fresh ? c.home_journal : c.journal;
  CrashBlobs& blobs = c.used_fresh ? c.home_files : c.files;
  if (state == "done") {
    Check(service.retired && service.phase == "moved", "the service serves no more: " + service.phase);
    Check(c.kept_key.has_value(), "the new Hub's key is kept");
    if (!c.kept_key) return;
    DesktopHub home(c.HubConfig(&c.home_device.table, &rows.table, &blobs));
    const Json opened = Must(home.Open(*c.kept_key), "the computer's Hub opens");
    Check(S(opened, "state") == "opened", "it is the vault that came home");
    Check(home.hub()->hub().HostingFence().empty(), "it serves: " + home.hub()->hub().HostingFence());
    Must(home.Call("sync", Json::MakeObject()), "what waited goes into the journal");
    Must(home.Call("command", Object({{"command", PinCommand("after")}})), "and it takes a write");
    const Json view = home.Call("tree", Json::MakeObject());
    for (const std::string& id : c.acked) Check(Holds(view, id), "an edit is lost at the computer: " + id);
    Check(Holds(view, "after"), "the write is there");
    Check(IntOf(home.Call("status", Json::MakeObject()).Get("core") ? *home.Call("status", Json::MakeObject()).Get("core") : Json(), "outbox") == 0, "nothing waits");
    FilesOpen(c, &blobs, "at the computer");
    return;
  }
  Check(!service.retired && service.phase != "paused" && service.phase != "moved", "the service serves: " + service.phase);
  {
    PersistentHub held(&c.crypto, &rows.table, &blobs);
    const std::string hosting = S(At(held.hub().HostingStatus(), "state"), "phase");
    Check(hosting.empty() || hosting == "moved", "no copy is left open or installed here: " + hosting);
  }
  service.lapsed = false;
  c.replica.reset();
  c.OpenReplica();
  c.Edit("after");
  ServiceHolds(c, "at the service");
}

// ---- clean runs ----
void UploadCompletes() {
  g_scenario = "upload";
  Network net;
  Computer c(&net);
  OwnHub(c);
  Begin(c, "upload");
  const End end = Drive(c, true);
  Check(S(end.answer, "state") == "done" && True(end.answer, "applied"), "done: " + CanonicalJson(end.answer));
  const std::vector<std::string> expected = {"accounts lookup", "accounts prepare", "/v2/hosting/preflight", "accounts progress", "/v2/hosting/prepare"};
  Check(net.log.size() > 7 && std::vector<std::string>(net.log.begin(), net.log.begin() + 5) == expected, "asks the placement, books, preflights, then prepares");
  Check(net.log.back() == "accounts commit" && net.log[net.log.size() - 2] == "/v2/hosting/acknowledge", "acknowledges, then tells the accounts service");
  Check(IntOf(At(At(end.answer, "progress"), "files"), "done") == 3, "three files");
  CheckUpload(c, "done");
  c.NewMover();
  Check(S(Must(c.mover->Clear(), "the move is forgotten"), "state") == "idle", "idle");
}

void HomeFromCloudBorn(bool lapsed) {
  g_scenario = lapsed ? "home, plan ended, edits queued" : "home, born at the service";
  Network net;
  Computer c(&net);
  CloudBorn(c);
  if (lapsed) Lapse(c);
  Begin(c, "home");
  const End end = Drive(c, false);
  Check(S(end.answer, "state") == "done", "done: " + CanonicalJson(end.answer));
  Check(net.log.back() == "accounts commit" && net.log[net.log.size() - 2] == "/v2/hosting/acknowledge", "acknowledges, then tells the accounts service");
  const auto at = [&](const std::string& name) { return std::find(net.log.begin(), net.log.end(), name) - net.log.begin(); };
  Check(at("accounts prepare") < at("/v2/hosting/pause") && at("/v2/hosting/pause") < at("/v2/hosting/switch"), "books, pauses, switches");
  Check(net.service.published.size() == 1 && IntOf(At(net.service.published.front(), "payload"), "index") == 1, "the vault's first receipt");
  CheckHome(c, "done");
}

// The vault of a plan that ended and has no Recovery Kit: it gets one, which the person saves, before it can leave.
void HomeWithoutKit() {
  g_scenario = "home without a Recovery Kit";
  Network net;
  Computer c(&net);
  CloudBorn(c);
  {
    // The Kit is revoked (as a person may before making a new one), and the plan ends.
    const std::string kit_device = net.service.KitDevice();
    Store rows(&c.replica_rows.table);
    const Json relationship = *rows.GetJson("desktop.client", "relationship");
    DeviceCore core(c.provider.table(), &c.replica_rows.table);
    const KeyPair key = c.crypto.ImportScalar(DecodeBase64(S(relationship, "scalar"), 32, 32));
    Must(core.SetDeviceKey(key.handle, key.public_key), "the key");
    const Json revoked = Must(core.RevokeDevice(kit_device), "the Kit is revoked");
    Must(net.service.hub->Call("appendMember", List({At(revoked, "record")}), Now()), "the service takes it");
  }
  c.replica.reset();
  c.OpenReplica();
  Must(c.replica->Sync(), "the computer learns of it");
  Check(!net.service.Recovery(), "no active Kit");
  Lapse(c);
  Begin(c, "home");
  Json shown;
  const End end = Drive(c, false, [&](const Json& answer, int) {
    if (S(answer, "state") == "kit" && answer.Has("kit")) shown = At(answer, "kit");
  });
  Check(std::find(end.states.begin(), end.states.end(), "kit") != end.states.end(), "it stops to show a Kit");
  Check(S(end.answer, "state") == "done", "done: " + CanonicalJson(end.answer));
  CheckHome(c, "done");
}

// The same, but the person has not saved the Kit: nothing goes on, and after a restart the same code is shown.
void KitWaitsForThePerson() {
  g_scenario = "the Kit waits";
  Network net;
  Computer c(&net);
  CloudBorn(c);
  const std::string kit_device = net.service.KitDevice();
  {
    Store rows(&c.replica_rows.table);
    DeviceCore core(c.provider.table(), &c.replica_rows.table);
    const KeyPair key = c.crypto.ImportScalar(DecodeBase64(S(*rows.GetJson("desktop.client", "relationship"), "scalar"), 32, 32));
    Must(core.SetDeviceKey(key.handle, key.public_key), "the key");
    Must(net.service.hub->Call("appendMember", List({At(Must(core.RevokeDevice(kit_device), "revoked"), "record")}), Now()), "taken");
  }
  c.replica.reset();
  c.OpenReplica();
  Must(c.replica->Sync(), "learned");
  Begin(c, "home");
  std::string code;
  for (int i = 0; i < 40 && code.empty(); ++i) {
    const Json answer = c.mover->Step();
    if (S(answer, "state") == "kit") code = S(At(answer, "kit"), "code");
    g_now += IntOf(answer, "nextDelayMs");
  }
  Check(code.rfind("CRKIT2-", 0) == 0, "a Kit code to save: " + code);
  for (int i = 0; i < 3; ++i) Check(S(c.mover->Step(), "state") == "kit", "it waits");
  c.Reboot(false);
  const Json again = c.mover->Step();
  Check(S(At(again, "kit"), "code") == code, "the same code after a restart");
  Check(std::find(net.log.begin(), net.log.end(), "/v2/hosting/pause") == net.log.end(), "nothing is paused");
  c.SignAs("");  // saving the Kit is this computer's own business
  Must(c.mover->KitSaved(), "saved");
  c.SignAs("account-1");
  const End end = Drive(c, false);
  Check(S(end.answer, "state") == "done", "done");
  CheckHome(c, "done");
}

void UploadThenHome() {
  g_scenario = "upload, then home";
  Network net;
  Computer c(&net);
  OwnHub(c);
  Begin(c, "upload");
  Check(S(Drive(c, true).answer, "state") == "done", "uploaded");
  c.mover.reset();
  c.hub.reset();
  c.OpenReplica();
  Settle(c);
  c.Edit("at-the-service");
  Must(c.replica->Sync(), "sent to the service");
  c.NewMover();
  Must(c.mover->Clear(), "the first move is over");
  Begin(c, "home");
  const End end = Drive(c, false);
  Check(S(end.answer, "state") == "done", "came home: " + CanonicalJson(end.answer));
  Check(!c.used_fresh, "into the Hub store it uploaded from");
  Check(net.service.published.size() == 2 && IntOf(At(net.service.published.back(), "payload"), "index") == 2, "the second receipt of the vault");
  CheckHome(c, "done");
}

// ---- the computers and phones that follow ----
// Another computer of the vault: joined to a computer's Hub, or enrolled at the service. It learns of a move of the whole Hub only from the receipts.
struct Follower {
  OpenSslCrypto provider;
  MemoryStore rows;
  Network* net;
  std::unique_ptr<DesktopReplica> replica;
  DesktopHub* reached = nullptr;  // the computer it reaches, when it is not the service
  explicit Follower(Network* n) : net(n) {}

  HttpResponse ToComputer(const HttpRequest& request) {
    if (!reached) return HttpResponse{.status = 0, .headers = {}, .body = {}};
    const auto lower = [](const std::map<std::string, std::string>& headers) {
      std::map<std::string, std::string> out;
      for (const auto& [k, v] : headers) { std::string name = k; for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); out[name] = v; }
      return out;
    };
    HttpRequest wire = request;
    wire.headers = lower(request.headers);
    HttpResponse answer = reached->Handle(wire, false);
    answer.headers = lower(answer.headers);
    return answer;
  }
  void Open(bool hosted) {
    DesktopReplica::Config config{.crypto = provider.table(), .store = rows.table(), .transport = {}, .now = Now, .allow_loopback = true};
    if (hosted) {
      config.hosted_transport = [this](const HttpRequest& r) { return net->Send(r); };
      config.hosted_realm = "production";
    } else {
      config.transport = [this](const DesktopHubRoute&, const HttpRequest& r) { return ToComputer(r); };
    }
    replica = std::make_unique<DesktopReplica>(std::move(config));
    Must(replica->Open(), "the follower opens");
  }
  void Join(Computer& c) {  // paired with a computer's Hub
    reached = c.hub.get();
    Open(false);
    const Json code = c.hub->Call("pairingCode", Object({{"routes", List({Object({{"k", Json("ip")}, {"host", Json("127.0.0.1")}, {"port", Json(4242)}})})}}));
    Must(code, "a pairing code");
    Check(S(replica->PairStart(S(code, "url"), "Second Mac"), "state") == "pending", "pairing waits");
    Must(c.hub->Call("approve", Object({{"pairingId", At(c.prompt, "pairingId")}})), "approved");
    Check(S(replica->PairPoll(), "state") == "approved", "a member");
    Settle();
    Must(replica->LinkProfile("Default", "pa"), "its Profile");
  }
  void Enrol(Computer& c) {  // enrolled at the service, approved by its founder there
    Open(true);
    const Json identity = Must(replica->Hosted("prepare", Json::MakeObject()), "prepare");
    const Json status = c.replica->Status();
    Must(replica->Hosted("bind", Object({{"vault", At(status, "vault")}, {"hubPublicKey", At(status, "hubPublicKey")}})), "bind");
    Must(replica->Hosted("accept", Must(c.replica->Hosted("approve", identity), "approved")), "it joins");
    Settle();
    Must(replica->LinkProfile("Default", "pa"), "its Profile");
  }
  void Settle() { for (int i = 0; i < 4; ++i) replica->Sync(); }
  void Edit(const std::string& id) { Must(ParseJson(replica->CallText("command", CanonicalJson(Object({{"command", PinCommand(id)}})))), "an edit on the follower"); }
  Json Status() { return replica->Status(); }
  bool WaitsQuietly(int64_t edits) { return !Status().Has("stopped") && IntOf(Status(), "pending") == edits; }
  Json Follow(const std::vector<Json>& receipts, const char* host = "127.0.0.1", int port = 4243) {
    return replica->FollowHosting(ArrayOf(receipts), ArrayOf(net->service.state().records()), "production", host, port);
  }
  std::string Tree() { return CanonicalJson(ParseJson(replica->CallText("tree", "{}"), ParseOptions{false, 128}), 96); }
};

// Another computer took the vault home and uploaded it again while this one was away: the old Hub follows the receipts before it receives.
void FormerHubFollows() {
  g_scenario = "a former Hub follows";
  Network net;
  Computer c(&net);
  OwnHub(c);
  Begin(c, "upload");
  Check(S(Drive(c, true).answer, "state") == "done", "uploaded");
  c.mover.reset();
  c.hub.reset();
  c.OpenReplica();
  Settle(c);

  // The other computer, played by the test: its consent to take the vault home, and its upload back, signed with its own key.
  Service& service = net.service;
  const KeyPair other = c.crypto.Generate();
  const Json approved = [&] {
    Json identity = Object({{"device", Json(DeviceIdOf(c.crypto, other.public_key))}, {"publicKey", Json(Base64(other.public_key))}});
    identity.Set("nonce", Hex(c.crypto.Random(16)));
    return c.replica->Hosted("approve", identity);
  }();
  Must(approved, "the other computer joins");
  Must(c.replica->Sync(), "level");
  Must(c.replica->Hosted("held", Json::MakeObject()), "held");
  {
    DeviceCore core(c.provider.table(), &c.replica_rows.table);
    Store rows(&c.replica_rows.table);
    const KeyPair mine = c.crypto.ImportScalar(DecodeBase64(S(*rows.GetJson("desktop.client", "relationship"), "scalar"), 32, 32));
    Must(core.SetDeviceKey(mine.handle, mine.public_key), "the key");
    Must(core.Status(), "status");
    const Json checkpoint = At(Must(core.Snapshot(), "a checkpoint"), "snapshot");
    Must(service.hub->Call("putSnapshot", List({checkpoint}), Now()), "stored");
    const Json records = ArrayOf(service.state().records());
    // Home to the other computer: this computer's consent stands for an ordinary member of the chain.
    HostingIntentFields home;
    home.source = service.key.public_key;
    home.destination = other.public_key;
    home.member = core.device_id();
    home.move_id = "11111111-1111-4111-8111-111111111111";
    home.member_key = mine;
    home.previous = service.Position();
    home.membership = records;
    home.checkpoint = checkpoint;
    home.files = FilesOf(service.files.get());
    const Json intent = AuthorizeHostingTransfer(c.crypto, home);
    HostingExpected expected;
    expected.source = service.key.public_key;
    expected.destination = other.public_key;
    expected.previous = home.previous;
    const Json ready = ReadyHostingTransfer(c.crypto, intent, other, records, expected);
    HostingExpected switching;
    switching.destination = other.public_key;
    switching.previous = home.previous;
    service.receipt = SwitchHostingTransfer(service.crypto, ready, service.key, records, switching);
    service.published.push_back(service.receipt);
    // And back again from the other computer.
    HostingIntentFields back = home;
    back.source = other.public_key;
    back.destination = service.key.public_key;
    back.move_id = "22222222-2222-4222-8222-222222222222";
    back.previous = service.Position();
    const Json second = AuthorizeHostingTransfer(c.crypto, back);
    HostingExpected offering;
    offering.destination = service.key.public_key;
    offering.previous = back.previous;
    const Json offer = OfferHostingTransfer(c.crypto, second, other, records, offering);
    HostingExpected accepting;
    accepting.source = other.public_key;
    accepting.previous = back.previous;
    service.receipt = AcceptHostingTransfer(service.crypto, offer, service.key, records, accepting);
    service.published.push_back(service.receipt);
  }
  c.crypto.Release(other.handle);
  c.replica.reset();
  c.OpenReplica();
  Settle(c);
  // A computer that joins now has seen none of those handovers, and an old one shown to it moves nothing. Its joining and an edit are newer than all of them.
  Follower late(&net);
  late.Enrol(c);
  c.Edit("since");
  Settle(c);
  const std::vector<Json> three = net.service.published;
  Check(three.size() == 3 && !True(Must(late.Follow(three), "the whole history"), "moved"), "the vault is where it looks");
  Check(S(late.Follow({three[0], three[1]}), "error") == "BAD_HOSTING_TRANSFER", "a handover from before it joined is refused");
  c.NewMover();
  Must(c.mover->Clear(), "over");
  Begin(c, "home");
  const End end = Drive(c, false);
  Check(S(end.answer, "state") == "done", "came home: " + CanonicalJson(end.answer));
  Check(net.service.published.size() == 4, "four receipts");
  const Json followed = Must(late.Follow(net.service.published), "it follows the one handover it has not seen");
  Check(True(followed, "moved") && S(followed, "to") == "computer" && IntOf(followed, "index") == 4, "home: " + CanonicalJson(followed));
  CheckHome(c, "done");
}

// A computer that gave its Hub away by a move between computers keeps that old store for good: the move home takes a new one and never touches it.
void OldHubStoreStays() {
  g_scenario = "an old Hub store";
  Network net;
  Computer c(&net);
  CloudBorn(c);
  {
    Computer old(&net);
    net.power = &c.power;
    old.scalar = Bytes(32, 0x33);
    OwnHub(old);
    // The row a finished move between computers leaves.
    Must(old.hub->hub()->SetMove(Object({{"moveId", Json("33333333-3333-4333-8333-333333333333")}, {"state", Json("moved")}, {"to", Json("x")}})), "moved");
    c.journal.rows.Load(old.journal.rows.Dump());
    c.files.files = old.files.files;
  }
  const std::string before = CanonicalJson(c.journal.rows.Dump());
  Begin(c, "home");
  const End end = Drive(c, false);
  Check(S(end.answer, "state") == "done", "done: " + CanonicalJson(end.answer));
  Check(c.used_fresh, "into a new store");
  Check(CanonicalJson(c.journal.rows.Dump()) == before, "the old one is not touched");
  CheckHome(c, "done");
}

// ---- cancel ----
void CancelAt(bool upload, const std::string& call) {
  g_scenario = std::string(upload ? "upload" : "home") + " cancelled at " + call;
  Network net;
  Computer c(&net);
  if (upload) OwnHub(c);
  else CloudBorn(c);
  Begin(c, upload ? "upload" : "home");
  bool asked = false, refused = false;
  // The driver is called from one sequence: the person's tap arrives between two steps, the first after the call was made.
  const End end = Drive(c, upload, [&](const Json&, int) {
    if (asked || std::none_of(net.log.begin(), net.log.end(), [&](const std::string& name) { return name.rfind(call, 0) == 0; })) return;
    asked = true;
    const Json cancelled = c.mover->Cancel();
    refused = !Ok(cancelled);
    if (refused) Check(S(cancelled, "error") == "TOO_LATE", CanonicalJson(cancelled));
  });
  Check(asked, "the call was made");
  const bool too_late = call == "/v2/hosting/activate" || call == "/v2/hosting/switch" || call == "/v2/hosting/acknowledge";
  Check(refused == too_late, "cancel is refused only once the switch may have been sent");
  const std::string expected = too_late ? "done" : "cancelled";
  Check(S(end.answer, "state") == expected, expected + " expected: " + CanonicalJson(end.answer));
  if (upload) CheckUpload(c, S(end.answer, "state"));
  else CheckHome(c, S(end.answer, "state"));
}

// ---- answers that prove nothing ----
// The answer to the switch is lost, and the service cannot be reached for a day: nothing is opened, deleted or unfrozen, whatever the person or the computer does.
void SwitchAnswerLost(bool upload) {
  g_scenario = std::string(upload ? "activate" : "switch") + " answer lost for a day";
  Network net;
  Computer c(&net);
  if (upload) OwnHub(c);
  else CloudBorn(c);
  Begin(c, upload ? "upload" : "home");
  const std::string call = upload ? "/v2/hosting/activate" : "/v2/hosting/switch";
  bool cut = false;
  net.saw = [&](const std::string& name) {
    if (name == call && !cut) {
      cut = true;
      net.fault = Fault::kLostAfter;
      net.fault_at = net.calls + 1;
    }
  };
  for (int i = 0; i < 100 && !cut; ++i) g_now += IntOf(c.mover->Step(), "nextDelayMs");
  net.offline = true;
  for (int i = 0; i < 24; ++i) {
    g_now += 60 * 60 * 1000;
    const Json answer = c.mover->Step();
    Check(S(answer, "state") == "checking" && !True(answer, "canCancel"), "it keeps checking: " + CanonicalJson(answer));
    Check(S(c.mover->Cancel(), "error") == "TOO_LATE", "no cancel");
    if (i % 6 == 0) c.Reboot(upload);
  }
  if (upload) Check(c.hub->hub()->hub().HostingFence() == "MOVE_IN_PROGRESS", "the Hub stays frozen");
  else {
    PersistentHub held(&c.crypto, &c.journal.table, &c.files);
    Check(S(At(held.hub().HostingStatus(), "state"), "phase") == "ready", "the copy stays installed and closed");
  }
  net.offline = false;
  const End end = Drive(c, upload);
  Check(S(end.answer, "state") == "done", "the receipt ends it: " + CanonicalJson(end.answer));
  if (upload) CheckUpload(c, "done");
  else CheckHome(c, "done");
}

// A "not found" is not signed, so it says nothing: a captive portal or a wrong server answers it as readily as the service. The note that the request may have left holds everything.
void UnsignedNotFound(bool upload) {
  g_scenario = std::string(upload ? "activate" : "switch") + " answer lost, then nothing is found";
  Network net;
  Computer c(&net);
  if (upload) OwnHub(c);
  else CloudBorn(c);
  Begin(c, upload ? "upload" : "home");
  const std::string call = upload ? "/v2/hosting/activate" : "/v2/hosting/switch";
  bool cut = false;
  net.saw = [&](const std::string& name) {
    if (name == call && !cut) {
      cut = true;
      net.fault = Fault::kLostBefore;
      net.fault_at = net.calls + 1;
    }
  };
  for (int i = 0; i < 100 && !cut; ++i) g_now += IntOf(c.mover->Step(), "nextDelayMs");
  net.gone = true;
  for (int i = 0; i < 6; ++i) {
    g_now += 60 * 1000;
    const Json answer = c.mover->Step();
    Check(S(answer, "state") == "checking" && !True(answer, "canCancel"), "it keeps checking: " + CanonicalJson(answer));
    if (i % 3 == 0) c.Reboot(upload);
  }
  if (upload) Check(c.hub->hub()->hub().HostingFence() == "MOVE_IN_PROGRESS", "the Hub stays frozen");
  else {
    PersistentHub held(&c.crypto, &c.journal.table, &c.files);
    Check(S(At(held.hub().HostingStatus(), "state"), "phase") == "ready", "the copy stays installed and closed");
  }
  net.gone = false;
  const End end = Drive(c, upload);
  Check(S(end.answer, "state") == "done", "the service's proof ends it: " + CanonicalJson(end.answer));
  if (upload) CheckUpload(c, "done");
  else CheckHome(c, "done");
}

// ---- time and space ----
void PauseRunsOut() {
  // The computer sleeps past the deadline with its copy still to install: it asks the service, which closed the pause, and says why.
  for (const bool answered : {true, false}) {
    g_scenario = answered ? "the pause runs out" : "the pause runs out, its answer lost";
    Network net;
    Computer c(&net);
    CloudBorn(c);
    Begin(c, "home");
    bool paused = false;
    net.saw = [&](const std::string& name) {
      if (name == "/v2/hosting/pause" && !paused && !answered) {
        net.fault = Fault::kLostAfter;
        net.fault_at = net.calls + 1;
      }
    };
    const End end = Drive(c, false, [&](const Json&, int) {
      if (!paused && std::find(net.log.begin(), net.log.end(), "/v2/hosting/pause") != net.log.end()) {
        paused = true;
        g_now += 20 * 60 * 1000;
      }
    });
    // Without the answer there is no deadline to name: only the service's refusal.
    Check(S(end.answer, "state") == "cancelled" && S(end.answer, "problem") == (answered ? "timedOut" : "refused"), "cancelled by the pause: " + CanonicalJson(end.answer));
    Check(std::find(net.log.begin(), net.log.end(), "/v2/hosting/switch") == net.log.end(), "nothing was switched");
    CheckHome(c, "cancelled");
  }
}

void NoRoom() {
  g_scenario = "not enough space before booking";
  Network net;
  Computer c(&net);
  CloudBorn(c);
  c.free_bytes = 1024 * 1024;
  Begin(c, "home");
  Json answer;
  for (int i = 0; i < 3; ++i) answer = c.mover->Step();
  Check(S(answer, "state") == "starting" && S(answer, "problem") == "disk" && IntOf(answer, "needBytes") > 1073741824 && IntOf(answer, "freeBytes") == 1024 * 1024,
        "it says what it needs: " + CanonicalJson(answer));
  Check(std::find(net.log.begin(), net.log.end(), "accounts prepare") == net.log.end(), "nothing is booked");
  c.free_bytes = int64_t{1} << 40;
  Must(c.mover->Retry(), "try again");
  Check(S(Drive(c, false).answer, "state") == "done", "with room it goes");
  CheckHome(c, "done");
}

void RunsOutOfSpace() {
  g_scenario = "out of space while copying";
  Network net;
  Computer c(&net);
  CloudBorn(c);
  c.files.files.set_quota(20);  // room for the first file only
  Begin(c, "home");
  const End end = Drive(c, false);
  Check(S(end.answer, "state") == "cancelled" && S(end.answer, "problem") == "disk", "cancelled for space: " + CanonicalJson(end.answer));
  Check(c.files.files.List().empty(), "what was fetched is gone");
  c.files.files.set_quota(-1);
  CheckHome(c, "cancelled");
}

// ---- records and accounts ----
void NewerRecordStays() {
  g_scenario = "a record from a newer version";
  Network net;
  Computer c(&net);
  CloudBorn(c);
  Begin(c, "home");
  Store rows(&c.record.table);
  Json record = *rows.GetJson("hosting.move", "move");
  record.Set("v", 2);
  rows.Begin();
  rows.PutJson("hosting.move", "move", record);
  rows.Commit();
  const std::string before = CanonicalJson(c.record.rows.Dump());
  for (int i = 0; i < 3; ++i) Check(S(c.mover->Step(), "problem") == "updateRequired", "it stops");
  Check(S(c.mover->Start("home"), "error") == "MOVE_IN_PROGRESS" && !Ok(c.mover->Cancel()) && !Ok(c.mover->Clear()), "nothing starts, cancels or forgets it");
  Check(net.log.empty() && CanonicalJson(c.record.rows.Dump()) == before, "nothing is touched and nothing is sent");
}

void AnotherAccount() {
  g_scenario = "another account";
  Network net;
  Computer c(&net);
  CloudBorn(c);
  Begin(c, "home");
  HostingMove::Config config;
  config.crypto = c.provider.table();
  config.store = &c.record.table;
  config.realm = "production";
  config.account = "account-2";
  config.installation = "installation-1";
  config.service = [&](const HttpRequest& r) { return net.Send(r); };
  config.now = [] { return Now(); };
  config.host = &c;
  HostingMove other(std::move(config));
  Check(S(other.Step(), "problem") == "account" && net.log.empty(), "nothing is asked for another account");
  Check(S(Drive(c, false).answer, "state") == "done", "its own account goes on");
  CheckHome(c, "done");
}

// The computer's Hub as it is after a move home, on the stores the move staged.
void OpenHome(Computer& c) {
  c.mover.reset();
  c.hub = std::make_unique<DesktopHub>(c.HubConfig(&c.home_device.table, &c.journal.table, &c.files));
  Must(c.hub->Open(*c.kept_key), "the computer's Hub opens");
}
bool HoldsAll(const Json& view, std::initializer_list<const char*> ids) {
  for (const char* id : ids) if (!Holds(view, id)) return false;
  return true;
}

// The computer it is joined to takes the vault to the service, and later home again. Both times the follower goes on where the receipts say, with what it had queued.
void FollowerOfAComputer() {
  g_scenario = "a follower of a computer";
  Network net;
  Computer c(&net);
  OwnHub(c);
  Follower f(&net);
  f.Join(c);
  f.Edit("f1");
  f.Settle();
  Begin(c, "upload");
  bool edited = false;
  const End up = Drive(c, true, [&](const Json& answer, int) {
    if (edited || S(answer, "state") != "copying") return;
    edited = true;
    f.Edit("f2");  // the Hub is frozen: it waits, and nothing is reported stopped
    f.replica->Sync();
    Check(f.WaitsQuietly(1), "it waits quietly: " + CanonicalJson(f.Status()));
  });
  Check(edited && S(up.answer, "state") == "done", "uploaded");
  f.Edit("f3");
  f.replica->Sync();
  Check(S(f.Status(), "stopped") == "HUB_MOVED", "the old Hub says it moved: " + CanonicalJson(f.Status()));

  const std::vector<Json> first = net.service.published;
  Json forged = first.front();
  forged.Set("sourceSignature", At(forged, "destinationSignature"));
  Check(S(f.Follow({forged}), "error") == "BAD_HOSTING_TRANSFER", "a receipt the pinned Hub did not sign moves nothing");
  Check(S(f.Follow({}), "error").empty() && !True(f.Follow({}), "moved"), "no receipt, nothing to do");
  Check(f.Status().Has("host") && !True(f.Status(), "hosted"), "still joined to the computer");

  const Json followed = Must(f.Follow(first), "it follows");
  Check(True(followed, "moved") && S(followed, "to") == "cloud" && S(followed, "hubPublicKey") == net.service.Key(), "to the service: " + CanonicalJson(followed));
  f.reached = nullptr;
  f.Open(true);
  f.Settle();
  Check(f.WaitsQuietly(0) && True(f.Status(), "hosted"), "what waited is there: " + CanonicalJson(f.Status()));
  Check(!True(Must(f.Follow(first), "asked again"), "moved"), "the same receipts move nothing again");

  // Home again: the list the follower is given starts with what it saw.
  c.mover.reset();
  c.hub.reset();
  c.OpenReplica();
  Settle(c);
  c.NewMover();
  Must(c.mover->Clear(), "over");
  Begin(c, "home");
  Check(S(Drive(c, false).answer, "state") == "done", "came home");
  f.Edit("f4");
  f.replica->Sync();
  Check(f.WaitsQuietly(1), "the retired service proves nothing: " + CanonicalJson(f.Status()));
  std::vector<Json> forked = net.service.published;
  forked.front().Set("memberSignature", At(forked.back(), "memberSignature"));
  Check(S(f.Follow(forked), "error") == "BAD_HOSTING_TRANSFER", "a history that forks from what it followed");
  Check(S(f.Follow(net.service.published, "", 0), "error") == "NO_PRIVATE_ROUTE" && True(f.Status(), "hosted"), "without an address nothing changes");
  const Json home = Must(f.Follow(net.service.published), "it follows home");
  Check(True(home, "moved") && S(home, "to") == "computer" && IntOf(home, "index") == 2, "to the computer: " + CanonicalJson(home));
  OpenHome(c);
  f.reached = c.hub.get();
  f.Open(false);
  f.Settle();
  Check(f.WaitsQuietly(0) && !True(f.Status(), "hosted"), "what waited is there: " + CanonicalJson(f.Status()));
  Must(c.hub->Call("sync", Json::MakeObject()), "sync");
  Check(HoldsAll(c.hub->Call("tree", Json::MakeObject()), {"f1", "f2", "f3", "f4", "pin1", "midway"}) || HoldsAll(c.hub->Call("tree", Json::MakeObject()), {"f1", "f2", "f3", "f4", "pin1"}),
        "every edit is at the computer");

  // One joined after all that trusts the same key the computer had before the first move. That move's receipt alone is old news, which what the newcomer holds shows.
  Follower late(&net);
  late.Join(c);
  const Json chain = ArrayOf(c.hub->hub()->hub().records());
  const Json replayed = late.replica->FollowHosting(ArrayOf(first), chain, "production", "127.0.0.1", 4243);
  Check(S(replayed, "error") == "BAD_HOSTING_TRANSFER" && !True(late.Status(), "hosted"), "an old handover is not followed again: " + CanonicalJson(replayed));
  const Json whole = late.replica->FollowHosting(ArrayOf(net.service.published), chain, "production", "127.0.0.1", 4243);
  Check(Ok(whole) && !True(whole, "moved"), "the whole history ends where it looks: " + CanonicalJson(whole));
}

// A follower of the service, when the vault goes to a computer: the receipts are all there is, and the C interface a phone uses reads them the same way.
void FollowerOfTheService() {
  g_scenario = "a follower of the service";
  Network net;
  Computer c(&net);
  CloudBorn(c);
  Follower f(&net);
  f.Enrol(c);
  f.Edit("f1");
  f.Settle();
  Settle(c);
  Begin(c, "home");
  bool edited = false;
  const End end = Drive(c, false, [&](const Json& answer, int) {
    if (edited || std::find(net.log.begin(), net.log.end(), "/v2/hosting/pause") == net.log.end()) return;
    edited = true;
    Check(net.service.phase == "paused", "paused: " + net.service.phase + " " + S(answer, "state"));
    f.Edit("f2");  // the service is paused
    f.replica->Sync();
    Check(f.WaitsQuietly(1), "it waits quietly: " + CanonicalJson(f.Status()));
  });
  Check(edited && S(end.answer, "state") == "done", "came home: " + CanonicalJson(end.answer));
  f.Edit("f3");
  f.replica->Sync();
  Check(f.WaitsQuietly(2), "the retired service proves nothing: " + CanonicalJson(f.Status()));

  {
    MemoryStore copy;
    copy.Load(f.rows.Dump());
    Store rows(copy.table());
    OpenSslCrypto provider;
    const Crypto crypto(provider.table());
    const KeyPair key = crypto.ImportScalar(DecodeBase64(S(*rows.GetJson("desktop.client", "relationship"), "scalar"), 32, 32));
    crescent_core* core = nullptr;
    Check(crescent_core_open(provider.table(), copy.table(), &core) == CRESCENT_OK, "a core");
    crescent_buffer out{};
    Check(crescent_core_set_device_key(core, key.handle, key.public_key.data(), &out) == CRESCENT_OK, "its key");
    crescent_buffer_free(&out);
    const std::string receipts = CanonicalJson(ArrayOf(net.service.published)), chain = CanonicalJson(ArrayOf(net.service.state().records()));
    for (const bool moves : {true, false}) {  // and asked again
      Check(crescent_core_accept_hosting_move(core, receipts.c_str(), chain.c_str(), &out) == CRESCENT_OK, "accepts");
      const Json answer = ParseJson(std::string(reinterpret_cast<const char*>(out.data), out.size));
      Check(Ok(answer) && True(answer, "moved") == moves, "through the C interface: " + CanonicalJson(answer));
      crescent_buffer_free(&out);
    }
    crescent_core_close(core);  // and releases the key it was given
  }

  const Json home = Must(f.Follow(net.service.published), "it follows");
  Check(True(home, "moved") && S(home, "to") == "computer", "to the computer: " + CanonicalJson(home));
  OpenHome(c);
  f.reached = c.hub.get();
  f.Open(false);
  f.Settle();
  Check(f.WaitsQuietly(0), "what waited is there: " + CanonicalJson(f.Status()));
  Check(HoldsAll(c.hub->Call("tree", Json::MakeObject()), {"f1", "f2", "f3", "pin1"}), "every edit is at the computer");
}

// ---- nobody signed in, or somebody else ----
bool Called(const Network& net, const std::string& call) {
  return std::any_of(net.log.begin(), net.log.end(), [&](const std::string& name) { return name.rfind(call, 0) == 0; });
}
std::vector<Json> Requests(const Network& net, const std::string& action) {
  std::vector<Json> found;
  for (const Json& request : net.accounts.requests)
    if (S(request, "action") == action) found.push_back(request);
  return found;
}

std::string CopyPhase(Computer& c) {
  PersistentHub held(&c.crypto, &c.journal.table, &c.files);
  return S(At(held.hub().HostingStatus(), "state"), "phase");
}
void StepUntil(Computer& c, const std::function<bool()>& there) {
  for (int i = 0; i < 200; ++i) {
    g_now += IntOf(c.Step(), "nextDelayMs");
    if (there()) return;
  }
  Check(false, "the move never got there");
}
Json Steps(Computer& c, int count) {
  Json answer;
  for (int i = 0; i < count; ++i) {
    answer = c.Step();
    g_now += IntOf(answer, "nextDelayMs");
  }
  return answer;
}
bool OnlyAskedWhatBecameOfIt(const Network& net) {
  return std::all_of(net.log.begin(), net.log.end(), [](const std::string& name) { return name == "/v2/hosting/outcome" || name == "/v2/hosting/acknowledge"; });
}

// The person signs out, or in to another account, while this computer's Hub is frozen (an upload) or its copy is installed and closed (a move home). Only the outcome is asked, and
// only proof changes anything: when the service closes the move, that ends it here too, and telling the accounts service waits for the account.
void SignedOutUntilStopped(bool upload, const std::string& who) {
  g_scenario = std::string(upload ? "upload" : "home") + (who.empty() ? ", signed out until stopped" : ", another account until stopped");
  Network net;
  Computer c(&net);
  if (upload) OwnHub(c);
  else CloudBorn(c);
  Begin(c, upload ? "upload" : "home");
  StepUntil(c, [&] { return upload ? Called(net, "/v2/hosting/prepare") : CopyPhase(c) == "ready"; });
  c.SignAs(who);
  net.log.clear();
  const std::string record = CanonicalJson(c.record.rows.Dump());
  for (const bool gone : {false, true}) {
    net.gone = gone;  // "still open", then an unsigned "no such move": neither proves anything
    const Json answer = Steps(c, 3);
    Check(S(answer, "problem") == "account", "it waits for the account: " + CanonicalJson(answer));
    c.Reboot(upload);
  }
  net.gone = false;
  Check(!net.log.empty() && OnlyAskedWhatBecameOfIt(net), "the service is asked what became of it");
  Check(CanonicalJson(c.record.rows.Dump()) == record, "and nothing of the move changes");
  if (upload) Check(c.hub->hub()->hub().HostingFence() == "MOVE_IN_PROGRESS", "the Hub stays frozen");
  else Check(CopyPhase(c) == "ready", "the copy stays installed and closed");

  net.service.Close();  // as the service does for a move nobody has named for a day
  const Json answer = Steps(c, 8);
  Check(S(answer, "state") == "finishing" && S(answer, "problem") == "account" && !True(answer, "applied"), "applied, not yet told: " + CanonicalJson(answer));
  Check(OnlyAskedWhatBecameOfIt(net), "nothing else is asked for");
  if (upload) {
    Check(c.hub->hub()->hub().HostingFence().empty(), "the Hub serves again");
    c.Edit("signed-out");
    Check(!c.acked.empty() && c.acked.back() == "signed-out", "and takes a write");
  } else {
    Check(CopyPhase(c).empty() && c.files.files.List().empty(), "the copy is dropped");
  }
  c.SignAs("account-1");
  const End end = Drive(c, upload);
  Check(S(end.answer, "state") == "cancelled" && S(end.answer, "problem") == "refused", "then told: " + CanonicalJson(end.answer));
  if (upload) CheckUpload(c, "cancelled");
  else CheckHome(c, "cancelled");
}

// The answer to the switch is lost and the person is signed out: the receipt is applied all the same.
void SignedOutAfterTheSwitch(bool upload) {
  g_scenario = std::string(upload ? "activate" : "switch") + " answer lost, then signed out";
  Network net;
  Computer c(&net);
  if (upload) OwnHub(c);
  else CloudBorn(c);
  const std::string call = upload ? "/v2/hosting/activate" : "/v2/hosting/switch";
  net.lose_once = call;
  Begin(c, upload ? "upload" : "home");
  StepUntil(c, [&] { return Called(net, call); });
  c.SignAs("");
  net.log.clear();
  const Json answer = Steps(c, 8);
  Check(S(answer, "state") == "finishing" && S(answer, "problem") == "account" && True(answer, "applied"), "applied: " + CanonicalJson(answer));
  Check(OnlyAskedWhatBecameOfIt(net), "nothing else is asked for");
  if (upload) Check(c.hub->hub()->hub().HostingFence() == "HUB_MOVED", "the Hub is fenced for good");
  else Check(c.kept_key.has_value(), "the computer's Hub is staged");
  c.SignAs("account-1");
  Check(S(Drive(c, upload).answer, "state") == "done", "then told");
  if (upload) CheckUpload(c, "done");
  else CheckHome(c, "done");
}

// The answer to a step before that is lost: asking what became of the move meanwhile does not forget what was being done, and the right account goes on from there.
void SignedOutThenBack(bool upload) {
  g_scenario = std::string(upload ? "prepare" : "pause") + " answer lost, signed out, then back";
  Network net;
  Computer c(&net);
  if (upload) OwnHub(c);
  else CloudBorn(c);
  const std::string call = upload ? "/v2/hosting/prepare" : "/v2/hosting/pause";
  net.lose_once = call;
  Begin(c, upload ? "upload" : "home");
  StepUntil(c, [&] { return Called(net, call); });
  c.SignAs("");
  const std::string record = CanonicalJson(c.record.rows.Dump());
  Check(S(Steps(c, 3), "problem") == "account" && CanonicalJson(c.record.rows.Dump()) == record, "nothing of the move changes");
  c.SignAs("account-1");
  const End end = Drive(c, upload);
  Check(S(end.answer, "state") == "done", "done: " + CanonicalJson(end.answer));
  if (upload) CheckUpload(c, "done");
  else CheckHome(c, "done");
}

void NothingStartsSignedOut() {
  g_scenario = "nobody signed in";
  Network net;
  Computer c(&net);
  CloudBorn(c);
  c.SignAs("");
  Check(S(c.mover->Start("home"), "error") == "BAD_CONFIG", "a new move is an account's");
  Check(S(c.mover->Status(), "state") == "idle" && S(c.Step(), "state") == "idle" && Ok(c.mover->Retry()), "there is no move");
  // A move nothing was asked for yet is this computer's alone to put down.
  c.SignAs("account-1");
  Begin(c, "home");
  c.SignAs("");
  Must(c.mover->Cancel(), "cancel");
  const Json dropped = c.Step();
  Check(S(dropped, "state") == "cancelled" && net.log.empty(), "dropped without a call: " + CanonicalJson(dropped));
  Check(S(Must(c.mover->Clear(), "forgotten"), "state") == "idle", "idle");
  // One that was asked for and never answered waits: only the accounts service knows whether it was booked.
  c.SignAs("account-1");
  net.saw = [&](const std::string& name) {
    if (name != "accounts prepare") return;
    net.fault = Fault::kLostAfter;
    net.fault_at = net.calls + 1;
  };
  Begin(c, "home");
  c.Step();
  net.saw = nullptr;
  c.SignAs("");
  net.log.clear();
  Check(S(c.Step(), "problem") == "account", "it waits");
  Must(c.mover->Cancel(), "cancel is kept");
  const Json waiting = Steps(c, 3);
  Check(S(waiting, "state") == "cancelling" && S(waiting, "problem") == "account" && net.log.empty(), "nothing is asked: " + CanonicalJson(waiting));
  c.SignAs("account-1");
  Check(S(Drive(c, false).answer, "state") == "cancelled", "the account stops it");
  CheckHome(c, "cancelled");
}

// ---- removed from the vault ----
// The record another computer of the vault makes to remove this one.
Json RemovalOf(Follower& by, const std::string& device);
Json Removal(Follower& by, Computer& c) {
  std::string device;
  Must(c.replica->WithDeviceKey([&](const KeyPair&, const std::string& id) {
    device = id;
    return Object({{"ok", Json(true)}});
  }), "this computer's ID");
  return RemovalOf(by, device);
}
Json RemovalOf(Follower& by, const std::string& device) {
  MemoryStore copy;  // made on a copy: the other computer's own state is not the test's business
  copy.Load(by.rows.Dump());
  Store rows(copy.table());
  const Crypto crypto(by.provider.table());
  const KeyPair key = crypto.ImportScalar(DecodeBase64(S(*rows.GetJson("desktop.client", "relationship"), "scalar"), 32, 32));
  DeviceCore core(by.provider.table(), copy.table());
  Must(core.SetDeviceKey(key.handle, key.public_key), "the key");
  return At(Must(core.RevokeDevice(device), "removed"), "record");
}
void RemovedByAnother(Computer& c) {
  CloudBorn(c);
  Follower other(c.net);
  other.Enrol(c);
  Settle(c);
  c.net->removal = Removal(other, c);
}
void TakeRemoval(Network& net) {
  Must(net.service.hub->Call("appendMember", List({net.removal}), Now()), "the service takes the removal");
  net.removal = Json();
}
// The service takes it while this computer is fetching.
void RemovedOnceFetching(Computer& c) {
  Network& net = *c.net;
  net.saw = [&net](const std::string& name) {
    if (!net.removal.is_null() && name.rfind("/v2/blob/", 0) == 0) TakeRemoval(net);
  };
}
// A removed computer takes no edit: what matters is that nothing is left of the copy and that the service serves.
void CheckRemoved(Computer& c, const std::string&) {
  c.net->power = nullptr;
  c.net->fault_at = -1;
  c.net->saw = nullptr;
  c.mover.reset();
  Check(CopyPhase(c).empty() && c.files.files.List().empty(), "the copy is dropped");
  const std::string& phase = c.net->service.phase;  // empty when no booking ever reached the service
  Check(!c.net->service.retired && (phase.empty() || phase == "active"), "the service serves: " + phase);
}

void RemovedWhileFetching(bool person_cancels) {
  g_scenario = person_cancels ? "removed from the vault while fetching, cancelled" : "removed from the vault while fetching";
  Network net;
  Computer c(&net);
  RemovedByAnother(c);
  Begin(c, "home");
  RemovedOnceFetching(c);
  StepUntil(c, [&] { return net.removal.is_null(); });
  Check(S(c.mover->Status(), "problem") == "notMember", "it says so: " + CanonicalJson(c.mover->Status()));
  c.replica->Sync();  // and learns it on a pull
  Check(S(c.replica->Sync(), "error") == "DEVICE_REVOKED", "it knows it was removed");
  if (person_cancels) Must(c.mover->Cancel(), "cancel");
  const End end = Drive(c, false);
  Check(S(end.answer, "state") == "cancelled" && (person_cancels || S(end.answer, "problem") == "notMember"), "it ends: " + CanonicalJson(end.answer));
  CheckRemoved(c, "cancelled");
}

void RemovedBeforeBooking() {
  g_scenario = "removed from the vault before booking";
  Network net;
  Computer c(&net);
  RemovedByAnother(c);
  Begin(c, "home");
  TakeRemoval(net);
  c.replica->Sync();
  const End end = Drive(c, false);
  Check(S(end.answer, "state") == "failed" && S(end.answer, "problem") == "notMember", "not a member: " + CanonicalJson(end.answer));
  Check(!Called(net, "accounts"), "nothing is booked, and nothing is signed for it");
}

// The answer to the booking was lost and the computer was removed before it asked again: the booking does not stay, to keep the next computer waiting.
void RemovedAfterALostBooking() {
  g_scenario = "removed from the vault after a lost booking";
  Network net;
  Computer c(&net);
  RemovedByAnother(c);
  Begin(c, "home");
  net.lose_once = "accounts prepare";
  StepUntil(c, [&] { return Called(net, "accounts prepare"); });
  const std::string move_id = S(c.mover->Status(), "moveId");
  Check(net.service.OpenBooking(move_id), "it is booked, unknown to the computer");
  TakeRemoval(net);
  c.replica->Sync();
  const End end = Drive(c, false);
  Check(S(end.answer, "state") == "cancelled" && S(end.answer, "problem") == "notMember", "stopped: " + CanonicalJson(end.answer));
  Check(!net.service.OpenBooking(move_id), "the booking is gone");
  CheckRemoved(c, "cancelled");
}

// ---- showing that the account founded the vault ----
// `c` becomes a computer whose Hub took over from another computer's, by the calls the two make.
void HandedOver(Computer& c) {
  Network& net = *c.net;
  Computer old(&net);
  net.power = &c.power;
  OwnHub(old);
  Follower taking(&net);
  taking.Join(old);
  const Json move_id("00000000-0000-4000-8000-000000000001");
  const auto ask = [&](const char* method, const std::string& path, const Json& body) {
    const Json answer = taking.replica->HubCall(method, path, body.is_null() ? std::string() : CanonicalJson(body));
    Check(IntOf(answer, "status") == 200, "the take-over call " + path + ": " + CanonicalJson(answer));
    return At(answer, "body");
  };
  ask("POST", "/v2/hub/move/begin",
      Object({{"v", Json(2)}, {"moveId", move_id}, {"installation", Json(std::string(64, 'a'))}, {"name", Json("Second Mac")}, {"routes", Json::MakeArray()}}));
  ask("POST", "/v2/hub/move/freeze", Object({{"moveId", move_id}}));
  const Json record = At(Must(old.hub->Call("moveFreeze", Json::MakeObject()), "the record"), "record");
  Must(old.hub->Call("moveOffered", Object({{"moveId", move_id}, {"host", Object({{"devices", Json::MakeObject()}, {"deletedProfiles", Json::MakeArray()}})}})), "offered");
  const Json moves = At(ask("GET", "/v2/hub/move/status?id=00000000-0000-4000-8000-000000000001", Json()), "moves");
  taking.Settle();
  const Json bootstrap = ask("GET", "/v2/bootstrap", Json());
  const Json staged = Must(DesktopHub::StageFromReplica(taking.provider.table(), taking.rows.table(), &c.device.table, &c.journal.table, bootstrap, moves.items(), Now()),
                           "the new Hub's stores");
  c.scalar = DecodeBase64(S(staged, "scalar"), 32, 32);
  for (const auto& [hash, sealed] : old.pages) c.files.Put(hash, sealed);
  c.pages = old.pages;
  c.acked = old.acked;
  taking.replica.reset();
  Must(c.OpenHub(), "the Hub it took over opens");
}

// The first upload of a Hub shows who founded the vault; a Hub that took over from another computer shows how the founder's key led to its own.
void FirstUpload(bool handed_over) {
  g_scenario = handed_over ? "the first upload of a Hub taken over from another computer" : "the first upload of the founder's Hub";
  Network net;
  Computer c(&net);
  if (handed_over) HandedOver(c);
  else OwnHub(c);
  Begin(c, "upload");
  const End end = Drive(c, true);
  Check(S(end.answer, "state") == "done", "done: " + CanonicalJson(end.answer));
  const std::vector<Json> prepares = Requests(net, "prepare");
  Check(!prepares.empty(), "booked");
  if (!prepares.empty()) {
    const Json& request = prepares.front();
    Check(S(At(request, "record"), "type") == "vault.create" && !S(request, "proof").empty(), "the founding record and a claim");
    Check(request.Has("moves") == handed_over && request.Has("membership") == handed_over, "the chain and moves only of a Hub that was handed over");
    if (handed_over && request.Has("moves")) Check(At(request, "moves").items().size() == 1, "one move between computers");
  }
  CheckUpload(c, "done");
}

// The service cannot tell that the account founded the vault: the move ends and says so, and the Hub goes on as before.
void NotTheFounders(bool too_long) {
  g_scenario = too_long ? "a taken-over Hub whose history is too long to send" : "a vault the service does not take for the account's";
  Network net;
  Computer c(&net);
  if (too_long) {
    HandedOver(c);
    c.booking_limit = 100;
  } else {
    OwnHub(c);
    net.accounts.strangers = true;
  }
  Begin(c, "upload");
  const End end = Drive(c, true, {}, 40);
  Check(S(end.answer, "state") == "failed" && S(end.answer, "problem") == "notFounder", "not the founder's: " + CanonicalJson(end.answer));
  const std::vector<Json> prepares = Requests(net, "prepare");
  Check(prepares.size() == 1 && (!too_long || (!prepares.front().Has("moves") && !prepares.front().Has("membership"))), "asked once");
  Check(!net.service.OpenBooking(S(end.answer, "moveId")) && !Called(net, "/v2/hosting/"), "nothing began");
  Must(c.mover->Clear(), "cleared");
  CheckUpload(c, "failed");
}

// A vault that has been at Crescent Cloud is known there: an upload after a move home shows nothing about its founding.
void UploadAgain(bool handed_over) {
  g_scenario = handed_over ? "a taken-over Hub uploaded again after a move home" : "uploaded again after a move home";
  Network net;
  Computer c(&net);
  if (handed_over) HandedOver(c);
  else OwnHub(c);
  Begin(c, "upload");
  Check(S(Drive(c, true).answer, "state") == "done", "uploaded");
  Must(c.mover->Clear(), "cleared");
  c.mover.reset();
  c.hub.reset();
  c.OpenReplica();
  Settle(c);
  c.NewMover();
  Must(c.mover->Start("home"), "home");
  Check(S(Drive(c, false).answer, "state") == "done", "home");
  Must(c.mover->Clear(), "cleared");
  c.mover.reset();
  c.replica.reset();
  Check(c.kept_key.has_value(), "the new key");
  if (!c.kept_key) return;
  c.at_home = true;
  const HostingHubStores home = c.HubStores();
  c.hub = std::make_unique<DesktopHub>(c.HubConfig(home.device_store, home.hub_store, home.blobs));
  Must(c.hub->Open(c.HubKeyScalar()), "the Hub opens at home");
  net.accounts.strangers = true;  // and no claim would be taken now: none is asked for
  c.NewMover();
  Must(c.mover->Start("upload"), "uploaded again");
  const End end = Drive(c, true);
  Check(S(end.answer, "state") == "done", "done: " + CanonicalJson(end.answer));
  Check(net.service.published.size() == 3, "the third receipt of the vault");
}

// ---- Profiles and device names, through Crescent Cloud and back ----
std::string ParentOf(const Json& view, const std::string& id) {
  for (const Json& node : At(At(view, "state"), "nodes").items()) {
    if (S(node, "id") == id) return S(node, "parent");
  }
  return "";
}
// What was deleted before the upload is still deleted after a move home, what was made at Crescent Cloud is there, no computer can delete a Profile there, and a name a device wrote there is
// in the vault. `kept`: the Hub store the computer uploaded from is still there; else it is empty, as on a computer that never was the Hub.
void ProfilesAndNamesComeHome(bool kept) {
  g_scenario = kept ? "Profiles and names, home on the kept Hub" : "Profiles and names, home on an empty Hub";
  Network net;
  Computer c(&net);
  OwnHub(c);
  Must(c.HubCommand(Command("cmd-work", {Object({{"op", Json("node.create")}, {"id", Json("pw")}, {"type", Json("profile")}, {"parent", Json("root")}, {"pos", Json("b")},
                                                 {"meta", Object({{"name", Json("Work")}})}})})),
       "a second Profile");
  Must(c.HubCommand(Command("cmd-delete", {Object({{"op", Json("node.trash")}, {"id", Json("pw")}})})), "deleted before the upload");
  Begin(c, "upload");
  Check(S(Drive(c, true).answer, "state") == "done", "uploaded");
  Must(c.mover->Clear(), "cleared");
  c.mover.reset();
  c.hub.reset();
  c.OpenReplica();
  Settle(c);
  const Json refused = c.ReplicaCommand(Command("cmd-there", {Object({{"op", Json("node.trash")}, {"id", Json("pa")}})}));
  Check(!Ok(refused) && S(refused, "error") == "UNSAFE_OP", "a computer cannot delete a Profile from the vault at Crescent Cloud: " + CanonicalJson(refused));
  Must(c.replica->Hosted("addProfile", Object({{"local", Json("Profile 2")}, {"profile", Json("pn")}, {"name", Json("Made there")}})), "a Profile made at Crescent Cloud");
  const std::string device = S(c.replica->Status(), "device");
  const Json label = Object({{"name", Json("Desk Mac")}, {"platform", Json("macos")}});
  Must(c.ReplicaCommand(Command("cmd-name", {Object({{"op", Json("collection.put")}, {"collection", Json("devices")}, {"key", Json(device)}, {"value", label}})})), "this computer's name, written there");
  Settle(c);
  Check(IntOf(c.replica->Status(), "pending") == 0, "sent");
  if (!kept) {
    Check(c.journal.Clear(), "no Hub store kept");
    c.files.files = MemoryBlobStore();
  }
  c.NewMover();
  Must(c.mover->Start("home"), "home");
  const End end = Drive(c, false);
  Check(S(end.answer, "state") == "done", "done: " + CanonicalJson(end.answer));
  CheckHome(c, "done");
  if (!c.kept_key) return;
  DesktopHub home(c.HubConfig(&c.home_device.table, c.used_fresh ? &c.home_journal.table : &c.journal.table, c.used_fresh ? &c.home_files : &c.files));
  Must(home.Open(*c.kept_key), "the computer's Hub opens");
  const Json view = home.Call("tree", Json::MakeObject());
  Check(ParentOf(view, "pw") == "trash", "the Profile deleted before the upload stays in the Trash: " + ParentOf(view, "pw"));
  Check(ParentOf(view, "pa") == "root" && ParentOf(view, "pn") == "root", "the others are there, the one made at Crescent Cloud too");
  Check(HubDeviceLabel(view, device) == CanonicalJson(label), "the name written there is in the vault: " + HubDeviceLabel(view, device));
}

// ---- what is left of a move that did not happen ----
// A computer that uploaded its Hub, whose vault took another file since.
void Uploaded(Computer& c) {
  OwnHub(c);
  Begin(c, "upload");
  Check(S(Drive(c, true).answer, "state") == "done", "uploaded");
  const std::string device = c.hub->core()->device_id();
  c.mover.reset();
  c.hub.reset();
  c.OpenReplica();
  Settle(c);
  const Bytes sealed = ToBytes("saved page four");
  const std::string hash = Hex(c.crypto.Sha256(sealed));
  Must(c.net->service.hub->PutBlob(device, hash, sealed, Now()), "a file the vault took at the service");
  c.pages.push_back({hash, sealed});
}
// Once it is fetching, every file's answer is lost, the question about the outcome is answered "no such move", and the accounts service takes no booking any more.
void RefusedOnceFetching(Computer& c) {
  Network& net = *c.net;
  net.saw = [&net](const std::string& name) {
    if (net.power->dead || name.rfind("/v2/blob/", 0) != 0) return;  // (a dead computer's request reaches nobody)
    net.accounts.refuses = "not_target";
    net.gone = true;
    net.lose_once = name;
  };
}
void BookingRefusedAfterTheCopyStarted() {
  g_scenario = "a booking refused after the copy started";
  Network net;
  Computer c(&net);
  Uploaded(c);
  const Json before = c.journal.rows.Dump();
  const auto files = c.files.files.List();
  Begin(c, "home");
  RefusedOnceFetching(c);
  const End end = Drive(c, false);
  Check(S(end.answer, "state") == "failed" && S(end.answer, "problem") == "notTarget", "refused: " + CanonicalJson(end.answer));
  Check(c.files.files.List() == files, "what was fetched is gone");
  Check(c.journal.rows.Dump() == before, "the old Hub store is as it was");
  net.saw = nullptr;
  net.gone = false;
  net.accounts.refuses = nullptr;
  Must(c.mover->Clear(), "over");
  Begin(c, "home");
  Check(S(Drive(c, false).answer, "state") == "done", "the next move home goes");
  Check(!c.used_fresh, "into the same store");
  CheckHome(c, "done");
}

// ---- a listing that is out of date ----
// A listing that is not what the intent commits to is not kept.
void ShortListing() {
  g_scenario = "a listing that leaves a file out";
  Network net;
  Computer c(&net);
  CloudBorn(c);
  net.service.short_listings = 1;
  Begin(c, "home");
  const End end = Drive(c, false);
  Check(net.service.short_listings == 0 && S(end.answer, "state") == "done", "the list is asked for again: " + CanonicalJson(end.answer));
  CheckHome(c, "done");
}
// A file the service let go of after it listed it.
void FileGoneAfterListing() {
  g_scenario = "a file gone after the listing";
  Network net;
  Computer c(&net);
  CloudBorn(c);
  Begin(c, "home");
  bool gone = false;
  net.saw = [&](const std::string& name) {
    if (gone || name.rfind("/v2/blob/", 0) != 0) return;
    for (auto page = c.pages.begin(); page != c.pages.end(); ++page) {
      if (name.ends_with(page->first)) continue;
      net.service.files->Delete(page->first);
      c.pages.erase(page);
      gone = true;
      break;
    }
  };
  const End end = Drive(c, false);
  Check(gone && S(end.answer, "state") == "done", "the list is asked for again: " + CanonicalJson(end.answer));
  CheckHome(c, "done");
}

// ---- cancelling what the accounts service may never have booked ----
// The booking is lost, on its way there or on its way back, and the person cancels.
void CancelAfterALostBooking(bool upload, Fault lost) {
  g_scenario = std::string(upload ? "upload" : "home") + " cancelled, the booking " + FaultName(lost);
  Network net;
  Computer c(&net);
  if (upload) OwnHub(c);
  else CloudBorn(c);
  Begin(c, upload ? "upload" : "home");
  net.saw = [&net, lost](const std::string& name) {
    net.fault = lost;
    net.fault_at = name == "accounts prepare" ? net.calls + 1 : -1;
  };
  StepUntil(c, [&] { return Called(net, "accounts prepare"); });
  net.saw = nullptr;
  net.fault_at = -1;
  const std::string move_id = S(c.mover->Status(), "moveId");
  Must(c.mover->Cancel(), "cancel");
  const End end = Drive(c, upload, {}, 40);
  Check(S(end.answer, "state") == "cancelled", "cancelled: " + CanonicalJson(end.answer));
  Check(net.accounts.closed.count(move_id) && !net.service.OpenBooking(move_id), "the accounts service holds nothing of it open");
  Check(net.accounts.unbooked == (lost == Fault::kLostBefore ? 1 : 0), "the placement moves on for a move cancelled before it was booked");
  if (upload) CheckUpload(c, "cancelled");
  else CheckHome(c, "cancelled");
}

// The computer is removed from the vault after its booking was lost on the way: it can prove nothing now, and there is nothing to cancel.
void RemovedAfterAnUnheardBooking(bool person_cancels) {
  g_scenario = std::string("removed after a booking that never arrived") + (person_cancels ? ", cancelled" : "");
  Network net;
  Computer c(&net);
  RemovedByAnother(c);
  Begin(c, "home");
  net.saw = [&net](const std::string& name) {
    net.fault = Fault::kLostBefore;
    net.fault_at = name == "accounts prepare" ? net.calls + 1 : -1;
  };
  StepUntil(c, [&] { return Called(net, "accounts prepare"); });
  net.saw = nullptr;
  net.fault_at = -1;
  TakeRemoval(net);
  c.replica->Sync();
  if (person_cancels) Must(c.mover->Cancel(), "cancel");
  const End end = Drive(c, false, {}, 40);
  Check(S(end.answer, "state") == "cancelled" && (person_cancels || S(end.answer, "problem") == "notMember"), "it ends: " + CanonicalJson(end.answer));
  Check(net.accounts.rows.empty(), "nothing was ever booked");
  const std::vector<Json> cancels = Requests(net, "cancel");
  Check(!cancels.empty() && !cancels.back().Has("memberProof"), "a removed computer signs none");
  CheckRemoved(c, "cancelled");
}

// A booked move home ended at the sync service, and only the accounts service is still to be told: that needs no replica, so one that cannot be opened does not hold it up.
void ToldWithoutTheReplica() {
  g_scenario = "a stopped move home told without the replica";
  Network net;
  Computer c(&net);
  CloudBorn(c);
  Begin(c, "home");
  StepUntil(c, [&] { return Called(net, "accounts prepare"); });
  Must(c.mover->Cancel(), "cancel");
  net.saw = [&](const std::string& name) { c.replica_gone = c.replica_gone || name == "/v2/hosting/acknowledge"; };
  const End end = Drive(c, false, {}, 40);
  Check(c.replica_gone && S(end.answer, "state") == "cancelled", "it ends: " + CanonicalJson(end.answer));
  net.saw = nullptr;
  c.replica_gone = false;
  CheckHome(c, "cancelled");
}

// Another move of the account is open when this one, never booked, is cancelled: the cancel waits, and goes through once the other is over and has taken the placement's place.
void CancelBehindAnotherMove(bool upload) {
  g_scenario = std::string(upload ? "upload" : "home") + " cancelled behind another move";
  Network net;
  Computer c(&net);
  if (upload) OwnHub(c);
  else CloudBorn(c);
  Begin(c, upload ? "upload" : "home");
  net.saw = [&net](const std::string& name) {
    net.fault = Fault::kLostBefore;
    net.fault_at = name == "accounts prepare" ? net.calls + 1 : -1;
  };
  StepUntil(c, [&] { return Called(net, "accounts prepare"); });
  net.saw = nullptr;
  net.fault_at = -1;
  net.accounts.rows["another"] = Accounts::Row{"to-personal", kPlacement, net.accounts.Sequence()};
  Must(c.mover->Cancel(), "cancel");
  Json answer = Steps(c, 4);
  Check(S(answer, "state") == "cancelling" && S(answer, "problem") == "unconfirmed", "it waits: " + CanonicalJson(answer));
  net.accounts.closed.insert("another");
  ++net.accounts.unbooked;  // as the other move's end does to the placement
  const End end = Drive(c, upload, {}, 40);
  Check(S(end.answer, "state") == "cancelled", "cancelled: " + CanonicalJson(end.answer));
  if (upload) CheckUpload(c, "cancelled");
  else CheckHome(c, "cancelled");
}

// ---- the published receipts ----
// They are read from the listing page by page, the receipts themselves under "moves", and taken whole or not at all.
void ReceiptPages() {
  g_scenario = "the pages of receipts";
  std::vector<int64_t> asked;
  const auto read = [&](int total, const std::function<void(Json&)>& spoil = {}) {
    asked.clear();
    return HostingReceipts([&](int64_t after) {
      asked.push_back(after);
      std::vector<Json> page;
      for (int64_t index = after + 1; index <= total && page.size() < 8; ++index) page.push_back(Object({{"payload", Object({{"index", Json(index)}})}}));
      Json answer = Object({{"status", Json(200)}, {"body", Object({{"moves", ArrayOf(page)}, {"more", Json(after + 8 < total)}})}});
      if (spoil) spoil(answer);
      return answer;
    });
  };
  const Json all = read(20);
  Check(all.items().size() == 20 && IntOf(At(all.items().back(), "payload"), "index") == 20, "every page: " + CanonicalJson(all));
  Check(asked == std::vector<int64_t>{0, 8, 16}, "each asked after the last receipt of the one before");
  Check(read(8).items().size() == 8 && asked.size() == 1, "one page that says it is the last");
  Check(read(20, [&](Json& answer) { if (asked.size() == 2) answer = Object({{"status", Json(0)}}); }).items().empty(), "a page that does not come: none of them");
  Check(read(20, [](Json& answer) { answer = Accounts::Error(404, "not_found"); }).items().empty() && asked.size() == 1, "there are none");
  Check(read(3, [](Json& answer) { answer.Set("body", Object({{"receipts", At(At(answer, "body"), "moves")}})); }).items().empty(), "the receipts are under moves");
  Check(read(20, [](Json& answer) {
          answer.Set("body", Object({{"moves", ArrayOf({Object({{"payload", Object({{"index", Json(2)}})}}), Object({{"payload", Object({{"index", Json(1)}})}})})},
                                     {"more", Json(false)}}));
        }).items().empty(),
        "not oldest first: none of them");
}

// ---- the placement a move names ----
// Every booking of a move repeats the placement its first one named, even when the account's has moved on since.
void PlacementIsKept(bool upload) {
  g_scenario = std::string(upload ? "upload" : "home") + ", the placement is kept with the move";
  Network net;
  Computer c(&net);
  if (upload) OwnHub(c);
  else CloudBorn(c);
  net.lose_once = "accounts prepare";
  Begin(c, upload ? "upload" : "home");
  StepUntil(c, [&] { return Called(net, "accounts prepare"); });
  ++net.accounts.unbooked;  // the account's placement moves on
  const End end = Drive(c, upload);
  Check(S(end.answer, "state") == "done", "done: " + CanonicalJson(end.answer));
  const std::vector<Json> prepares = Requests(net, "prepare");
  Check(prepares.size() >= 2, "booked twice");
  for (const Json& request : prepares)
    Check(S(request, "relationship") == kPlacement && At(request, "sequence").is_int() && IntOf(request, "sequence") == 0, "the same placement: " + CanonicalJson(request));
  Check(std::count_if(net.log.begin(), net.log.end(), [](const std::string& name) { return name == "accounts lookup"; }) == 1, "asked once");
  if (upload) CheckUpload(c, "done");
  else CheckHome(c, "done");
}

// Without a placement nothing is asked of the move: it waits, and can be put down at once. The next move asks again.
void NoPlacement(bool upload) {
  g_scenario = std::string(upload ? "upload" : "home") + " without a placement";
  Network net;
  Computer c(&net);
  if (upload) OwnHub(c);
  else CloudBorn(c);
  Begin(c, upload ? "upload" : "home");
  const auto placement_fails = [&](Fault fault, const std::string& problem) {
    net.saw = [&net, fault](const std::string& name) {
      net.fault = fault;
      net.fault_at = name == "accounts lookup" ? net.calls + 1 : -1;
    };
    Json answer;
    for (int i = 0; i < 6 && S(answer, "problem").empty(); ++i) {
      answer = c.Step();
      g_now += IntOf(answer, "nextDelayMs");
    }
    Check(S(answer, "problem") == problem && S(answer, "state") == "starting", "it waits: " + CanonicalJson(answer));
  };
  placement_fails(Fault::kLostBefore, "offline");
  placement_fails(Fault::kRefused, "unavailable");
  placement_fails(Fault::kUnsigned, "unavailable");
  Check(Requests(net, "prepare").empty() && Requests(net, "cancel").empty(), "nothing is asked of the move");
  net.saw = nullptr;
  net.fault_at = -1;
  Must(c.mover->Cancel(), "put down");
  const End end = Drive(c, upload);
  Check(S(end.answer, "state") == "cancelled" && net.accounts.requests.empty(), "the service never heard of it: " + CanonicalJson(end.answer));
  Must(c.mover->Clear(), "cleared");
  net.log.clear();
  Must(c.mover->Start(upload ? "upload" : "home"), "a new move");
  Check(S(Drive(c, upload).answer, "state") == "done", "done");
  Check(Called(net, "accounts lookup"), "it asks again");
  if (upload) CheckUpload(c, "done");
  else CheckHome(c, "done");
}

// Back to the service soon after a move home: it first deletes the copy that move left there. The move says so, waits, can be cancelled, and goes on by itself with the same ID.
void StillRemoving(bool cancel) {
  g_scenario = std::string("upload while the last copy is being removed") + (cancel ? ", cancelled" : "");
  Network net;
  Computer c(&net);
  OwnHub(c);
  net.accounts.refuses = "retirement_pending";
  Begin(c, "upload");
  StepUntil(c, [&] { return Called(net, "accounts prepare"); });
  const Json waiting = Steps(c, 5);
  Check(S(waiting, "state") == "starting" && S(waiting, "problem") == "removing" && IntOf(waiting, "nextDelayMs") > 0, "it waits: " + CanonicalJson(waiting));
  const std::vector<Json> asked = Requests(net, "prepare");
  Check(asked.size() >= 2, "it keeps asking");
  if (cancel) Must(c.mover->Cancel(), "put down");
  net.accounts.refuses = nullptr;
  const End end = Drive(c, true);
  Check(S(end.answer, "state") == (cancel ? "cancelled" : "done") && S(end.answer, "problem").empty(), "it ends: " + CanonicalJson(end.answer));
  for (const Json& request : Requests(net, "prepare")) Check(S(request, "moveId") == S(asked[0], "moveId"), "the same move: " + CanonicalJson(request));
  CheckUpload(c, cancel ? "cancelled" : "done");
}

// ---- a follower that is behind ----
// Somebody joined while this follower was away, so the receipts stand on a longer chain than it knows: it asks the place the vault is at now.
void FollowerBehind(bool to_cloud) {
  g_scenario = std::string("a follower behind, the vault gone to ") + (to_cloud ? "the service" : "a computer");
  Network net;
  Computer c(&net);
  if (to_cloud) OwnHub(c);
  else CloudBorn(c);
  Follower f(&net), newer(&net);
  if (to_cloud) {
    f.Join(c);
    newer.Join(c);
  } else {
    f.Enrol(c);
    Settle(c);
    newer.Enrol(c);
    Settle(c);
  }
  Begin(c, to_cloud ? "upload" : "home");
  Check(S(Drive(c, to_cloud).answer, "state") == "done", "moved");
  const Json receipts = ArrayOf(net.service.published);
  const Json short_of = f.replica->FollowHosting(receipts, Json::MakeArray(), "production", "127.0.0.1", 4243);
  Check(S(short_of, "error") == "BAD_HOSTING_TRANSFER", "its own chain is too short: " + CanonicalJson(short_of));
  if (!to_cloud) {
    OpenHome(c);
    f.reached = c.hub.get();
  }
  const Json chain = f.replica->ChainAt([&](const HttpRequest& r) { return to_cloud ? net.Send(r) : f.ToComputer(r); }, to_cloud);
  Must(chain, "the chain at the new place");
  const Json followed = f.replica->FollowHosting(receipts, At(chain, "membership"), "production", "127.0.0.1", 4243);
  Check(Ok(followed) && True(followed, "moved"), "it follows: " + CanonicalJson(followed));
  const Json level = newer.replica->FollowHosting(receipts, Json::MakeArray(), "production", "127.0.0.1", 4243);
  Check(Ok(level) && True(level, "moved"), "no chain offered stands for its own: " + CanonicalJson(level));
}

// ---- the browser's own calls for following (chromium/crescent/hosted_follow_core.cc) ----
#ifdef CRESCENT_TEST_BROWSER_FOLLOW
namespace fc = crescent::follow_core;
namespace hf = crescent::hosted_follow;

// One page of receipts as the browser keeps it: the status, and the body as it came.
fc::Page PageOf(const Json& reply) { return fc::Page{static_cast<int>(IntOf(reply, "status")), CanonicalJson(At(reply, "body"))}; }
std::shared_ptr<crescent::HostedNetwork> ServiceOf(Network& net) {
  auto network = std::make_shared<crescent::HostedNetwork>();
  network->answer = [&net](const HttpRequest& r) { return net.Send(r); };
  return network;
}

// Following to Crescent Cloud: the receipts from the account, what is read of the open pairing, and the follow, with the chain asked of the service.
void BrowserFollowsToTheService() {
  g_scenario = "the browser follows to the service";
  Network net;
  Computer c(&net);
  OwnHub(c);
  Follower f(&net), newer(&net);
  f.Join(c);
  Follower gone(&net);
  gone.Join(c);
  newer.Join(c);  // records `f` has not seen: its own chain is too short
  f.Edit("unsent");
  Must(c.hub->Call("revoke", Object({{"device", At(gone.Status(), "device")}})), "one is removed");
  gone.replica->Sync();

  std::map<int64_t, fc::Page> pages;
  const fc::Receipts first = fc::ReadReceipts(pages);
  Check(first.missing == std::optional<int64_t>(0), "the first page is asked for");
  pages[0] = PageOf(net.accounts.Handover(0));
  Check(fc::ReadReceipts(pages).state == hf::Receipts::kNone && !fc::ReadReceipts(pages).missing, "a library that never moved has none");
  for (const fc::Page& bad : {fc::Page{404, R"({"error":"other"})"}, fc::Page{404, "<html>"}, fc::Page{500, R"({"error":"not_found"})"}, fc::Page{0, ""},
                              fc::Page{200, R"({"receipts":[],"more":false})"}}) {
    pages[0] = bad;
    Check(fc::ReadReceipts(pages).state == hf::Receipts::kLater, "no receipts and no word that there are none: " + std::to_string(bad.status) + " " + bad.body);
  }

  Begin(c, "upload");
  Check(S(Drive(c, true).answer, "state") == "done", "moved");
  pages[0] = PageOf(net.accounts.Handover(0));
  const fc::Receipts receipts = fc::ReadReceipts(pages);
  Check(receipts.state == hf::Receipts::kHave && !receipts.missing && receipts.key == net.service.Key() && !receipts.device.empty() && !receipts.list.empty(), "the receipts, and who has it now");

  crescent::SyncReplicaService service(f.replica.get());
  const fc::Pairing pairing = fc::ReadPairing(&service, receipts.device);
  Check(pairing.ok && !pairing.removed && pairing.vault == S(f.Status(), "vault") && pairing.hint == S(f.Status(), "bonjourHint") && !pairing.hint.empty(), "the open pairing");
  crescent::SyncReplicaService removed(gone.replica.get());
  const fc::Pairing out = fc::ReadPairing(&removed, receipts.device);
  Check(out.ok && out.removed, "a removed Mac reads as removed: " + CanonicalJson(gone.Status()));

  auto cancelled = std::make_shared<std::atomic<bool>>(true);
  const std::string before = CanonicalJson(f.Status());
  Check(fc::Follow(&service, receipts.list, std::nullopt, true, ServiceOf(net), cancelled).followed == hf::Followed::kFailed, "dropped: nothing is asked");
  *cancelled = false;
  Check(fc::Follow(&service, receipts.list, std::nullopt, true, nullptr, cancelled).followed == hf::Followed::kFailed, "no service to ask");
  Check(CanonicalJson(f.Status()) == before, "and nothing changed");
  const hf::Answer answer = fc::Follow(&service, receipts.list, std::nullopt, true, ServiceOf(net), cancelled);
  Check(answer.followed == hf::Followed::kMoved && answer.to_cloud, "followed to Crescent Cloud");
  f.Open(true);
  f.Settle();
  c.mover.reset();  // the computer that moved it, looking at the service now
  c.hub.reset();
  c.OpenReplica();
  Settle(c);
  Check(f.WaitsQuietly(0) && HoldsAll(ParseJson(c.replica->CallText("tree", "{}"), ParseOptions{false, 128}), {"unsent", "pin1"}), "what waited is there: " + CanonicalJson(f.Status()));
  crescent::SyncReplicaService again(f.replica.get());
  Check(fc::Follow(&again, receipts.list, std::nullopt, true, ServiceOf(net), cancelled).followed == hf::Followed::kNotMoved, "there already");
}

// Following home to a computer: its address from the pairing code it makes, only from that computer's own, and nothing without an address.
void BrowserFollowsToAComputer() {
  g_scenario = "the browser follows to a computer";
  Network net;
  Computer c(&net);
  CloudBorn(c);
  Follower f(&net);
  f.Enrol(c);
  // The computer's own name, written while it was on the service: the move home gives it the computer's device key, so that is the id the name is under.
  const std::string computer = S(c.replica->Status(), "device");
  const Json label = Object({{"op", Json("collection.put")}, {"collection", Json("devices")}, {"key", Json(computer)},
                             {"value", Object({{"name", Json("Study Mac")}, {"platform", Json("mac")}})}});
  Must(c.ReplicaCommand(Command("cmd-label", {label})), "its label");
  Settle(c);
  f.Settle();
  f.Edit("unsent");
  Begin(c, "home");
  Check(S(Drive(c, false).answer, "state") == "done", "came home");
  OpenHome(c);
  const std::map<int64_t, fc::Page> pages{{0, PageOf(net.accounts.Handover(0))}};
  const fc::Receipts receipts = fc::ReadReceipts(pages);
  Check(receipts.state == hf::Receipts::kHave && receipts.device == computer, "the receipts name that computer");

  crescent::SyncReplicaService service(f.replica.get());
  const fc::Pairing pairing = fc::ReadPairing(&service, receipts.device);
  Check(pairing.ok && pairing.computer == "Study Mac", "the computer's name: " + pairing.computer);

  const Json code = c.hub->Call("pairingCode", Object({{"routes", List({Object({{"k", Json("ip")}, {"host", Json("192.168.1.20")}, {"port", Json(4243)}})})}}));
  Must(code, "a pairing code");
  const std::vector<hf::Address> found = fc::CodeRoutes(S(code, "url"), receipts.key, pairing.vault);
  Check(found == std::vector<hf::Address>{{"192.168.1.20", 4243}}, "its address: " + std::to_string(found.size()));
  Check(fc::CodeRoutes(S(code, "url"), net.service.Key(), pairing.vault).empty(), "not from another computer's code");
  Check(fc::CodeRoutes(S(code, "url"), receipts.key, "another").empty(), "not from another library's");
  Check(fc::CodeRoutes("crescent://nothing", receipts.key, pairing.vault).empty() && fc::CodeRoutes(S(code, "url"), "", pairing.vault).empty(), "nothing from nothing");

  auto cancelled = std::make_shared<std::atomic<bool>>(false);
  const std::string before = CanonicalJson(f.Status());
  Check(fc::Follow(&service, receipts.list, std::nullopt, false, nullptr, cancelled).followed == hf::Followed::kNoAddress, "a computer, and no address");
  Check(fc::Follow(&service, "[]x", std::nullopt, false, nullptr, cancelled).followed == hf::Followed::kFailed && CanonicalJson(f.Status()) == before, "nothing changed");
  const hf::Answer answer = fc::Follow(&service, receipts.list, hf::Address{"127.0.0.1", 4243}, false, nullptr, cancelled);
  Check(answer.followed == hf::Followed::kMoved && !answer.to_cloud, "followed to the computer");
  f.reached = c.hub.get();
  f.Open(false);
  f.Settle();
  Check(f.WaitsQuietly(0) && HoldsAll(c.hub->Call("tree", Json::MakeObject()), {"unsent", "pin1"}), "what waited is there: " + CanonicalJson(f.Status()));
}
#endif

// ---- removed while away, and the vault moved afterwards ----
// The chain this follower knows is too short, and the place the vault went to gives a removed computer no chain. It comes out as removed, on that place's signed word only.
void FollowerRemovedBeforeTheMove(bool to_cloud) {
  g_scenario = std::string("a follower removed before the vault went to ") + (to_cloud ? "the service" : "a computer");
  Network net;
  Computer c(&net);
  if (to_cloud) OwnHub(c);
  else CloudBorn(c);
  Follower f(&net), other(&net);
  if (to_cloud) {
    f.Join(c);
    other.Join(c);
    f.Edit("unsent");
    Must(c.hub->Call("revoke", Object({{"device", At(f.Status(), "device")}})), "removed at the computer");
  } else {
    f.Enrol(c);
    Settle(c);
    other.Enrol(c);
    Settle(c);
    f.Edit("unsent");
    Must(net.service.hub->Call("appendMember", List({RemovalOf(other, S(f.Status(), "device"))}), Now()), "removed at the service");
    Settle(c);
  }
  Begin(c, to_cloud ? "upload" : "home");
  Check(S(Drive(c, to_cloud).answer, "state") == "done", "moved");
  const Json receipts = ArrayOf(net.service.published);
  const Json short_of = f.replica->FollowHosting(receipts, Json::MakeArray(), "production", "127.0.0.1", 4243);
  Check(S(short_of, "error") == "BAD_HOSTING_TRANSFER", "its own chain is too short: " + CanonicalJson(short_of));
  if (!to_cloud) {
    OpenHome(c);
    f.reached = c.hub.get();
  }
  const Transport place = [&](const HttpRequest& r) { return to_cloud ? net.Send(r) : f.ToComputer(r); };
  const auto removed = [&] { return S(f.Status(), "phase") == "revoked"; };
  const auto altered = [&](const std::function<void(const HttpRequest&, HttpResponse&)>& change) {
    return f.replica->ChainAt([&](const HttpRequest& r) {
      HttpResponse answer = place(r);
      change(r, answer);
      return answer;
    }, to_cloud, receipts);
  };
  const Json unsigned_word = altered([](const HttpRequest&, HttpResponse& answer) { answer.headers.clear(); });
  Check(S(unsigned_word, "error") == "UNAVAILABLE" && !removed(), "an unsigned word removes nothing: " + CanonicalJson(unsigned_word));
  const Json forged = altered([&](const HttpRequest& r, HttpResponse& answer) {
    const KeyPair stranger = net.service.crypto.Generate();
    answer.headers.clear();
    answer.headers["crescent-hub-signature"] = SignResponse(net.service.crypto, stranger.handle, {r.headers.at("Crescent-Signature"), answer.status, ToBytes(answer.body)});
    net.service.crypto.Release(stranger.handle);
  });
  Check(S(forged, "error") == "UNAVAILABLE" && !removed(), "nor does a stranger's signature: " + CanonicalJson(forged));
  const Json nobodys = f.replica->ChainAt(place, to_cloud, List({receipts.items().front().Get("payload") ? Object({{"payload", At(receipts.items().front(), "payload")}}) : Json()}));
  Check(S(nobodys, "error") == "BAD_HOSTING_TRANSFER" && !removed(), "nor handovers that do not verify: " + CanonicalJson(nobodys));
  Check(S(f.replica->ChainAt(place, to_cloud), "error") == "DEVICE_REVOKED" && !removed(), "without the handovers the refusal is only passed on");
  const Json told = f.replica->ChainAt(place, to_cloud, receipts);
  Check(S(told, "error") == "DEVICE_REVOKED" && removed(), "the place that holds it says so: it is removed: " + CanonicalJson(told));
  const Json after = f.replica->FollowHosting(receipts, Json::MakeArray(), "production", "127.0.0.1", 4243);
  Check(S(after, "error") == "DEVICE_REVOKED" && IntOf(f.Status(), "pending") == 1, "and stays so, with what it never sent: " + CanonicalJson(after));
}

// ---- the matrix ----
struct Shape {
  const char* name;
  bool upload;
  std::function<void(Computer&)> setup;
  const char* cancel_after = nullptr;    // the person taps cancel once this call was made
  const char* sign_out_after = nullptr;  // signs out once this call was made, and in again when the move has waited for it
  bool stopped = false;                  // signed out, the service closes the move
  const char* lose = nullptr;            // the answer to this call is lost, besides the one fault
  const char* ends = nullptr;            // else "cancelled" when cancelled or stopped, else "done"
  void (*hook)(Computer&) = nullptr;     // what else happens on the network
  bool removed = false;                  // the computer is removed: it learns it, and may end as "not a member"
};
void Run(const Shape& shape, int fault_at, Fault fault, int crash_at, bool after, int* calls, int* writes) {
  ++g_runs;
  Network net;
  Computer c(&net);
  shape.setup(c);
  Begin(c, shape.upload ? "upload" : "home");
  if (shape.lose) net.lose_once = shape.lose;
  if (shape.hook) shape.hook(c);
  net.fault_at = fault_at;
  net.fault = fault;
  c.power.crash_at = crash_at;
  c.power.after = after;
  bool cancelled = false, left = false;
  int waited = 0;
  const End end = Drive(c, shape.upload, [&](const Json& answer, int) {
    if (shape.sign_out_after && !left && Called(net, shape.sign_out_after)) {
      left = true;
      c.SignAs("");
      if (shape.stopped) net.service.Close();
      return;
    }
    if (!c.Signed() && S(answer, "problem") == "account" && (S(answer, "state") == "finishing" || ++waited >= 3)) c.SignAs("account-1");
    if (cancelled || !shape.cancel_after || !Called(net, shape.cancel_after)) return;
    if (shape.removed) c.replica->Sync();
    const Json tap = c.mover->Cancel();
    if (c.power.dead) c.Reboot(shape.upload);  // died while keeping the tap: it is tapped again
    else cancelled = Ok(tap);
  });
  if (calls) *calls = net.calls;
  if (writes) *writes = c.power.writes;
  c.power.crash_at = -1;
  // One fault, once: the move still gets to the other side, or, when cancelled or stopped, all the way back.
  const std::string state = S(end.answer, "state"), expected = shape.ends ? shape.ends : shape.cancel_after || shape.stopped ? "cancelled" : "done";
  const bool right = state == expected || (shape.removed && state == "failed" && S(end.answer, "problem") == "notMember");
  Check(right, expected + " expected: " + CanonicalJson(end.answer));
  if (!right && std::getenv("CRESCENT_TRACE"))
    for (const std::string& line : net.log) std::fprintf(stderr, "  %s\n", line.c_str());
  if (shape.removed) CheckRemoved(c, state);
  else if (shape.upload) CheckUpload(c, state);
  else CheckHome(c, state);
}

void Matrix(const Shape& shape) {
  g_scenario = shape.name;
  int calls = 0, writes = 0;
  Run(shape, -1, Fault::kNone, -1, false, &calls, &writes);
  for (int at = 1; at <= calls; ++at) {
    for (const Fault fault : {Fault::kLostBefore, Fault::kLostAfter, Fault::kRefused, Fault::kRefusedByService, Fault::kNotFound, Fault::kUnsigned, Fault::kForged}) {
      g_scenario = std::string(shape.name) + ", call " + std::to_string(at) + " " + FaultName(fault);
      Run(shape, at, fault, -1, false, nullptr, nullptr);
    }
  }
  for (int at = 1; at <= writes; ++at) {
    for (const bool after : {false, true}) {
      g_scenario = std::string(shape.name) + ", crash " + (after ? "after" : "before") + " write " + std::to_string(at);
      Run(shape, -1, Fault::kNone, at, after, nullptr, nullptr);
    }
  }
  std::printf("%s: %d calls and %d durable writes, each failed every way\n", shape.name, calls, writes);
}

}  // namespace

int main() {
  UploadCompletes();
  HomeFromCloudBorn(false);
  HomeFromCloudBorn(true);
  HomeWithoutKit();
  KitWaitsForThePerson();
  UploadThenHome();
  FormerHubFollows();
  OldHubStoreStays();
  FollowerOfAComputer();
  FollowerOfTheService();
  CancelAt(true, "accounts prepare");
  CancelAt(true, "/v2/hosting/preflight");
  CancelAt(true, "/v2/hosting/prepare");
  CancelAt(true, "/v2/hosting/activate");
  CancelAt(false, "accounts prepare");
  CancelAt(false, "/v2/hosting/status");
  CancelAt(false, "/v2/blob/" );
  CancelAt(false, "/v2/hosting/pause");
  CancelAt(false, "/v2/hosting/switch");
  SwitchAnswerLost(true);
  SwitchAnswerLost(false);
  UnsignedNotFound(true);
  UnsignedNotFound(false);
  StillRemoving(false);
  StillRemoving(true);
  for (const bool upload : {true, false}) {
    PlacementIsKept(upload);
    NoPlacement(upload);
    CancelAfterALostBooking(upload, Fault::kLostBefore);
    CancelAfterALostBooking(upload, Fault::kLostAfter);
    CancelBehindAnotherMove(upload);
  }
  ToldWithoutTheReplica();
  RemovedAfterAnUnheardBooking(false);
  RemovedAfterAnUnheardBooking(true);
  for (const bool handed_over : {false, true}) {
    FirstUpload(handed_over);
    UploadAgain(handed_over);
  }
  NotTheFounders(false);
  NotTheFounders(true);
  ProfilesAndNamesComeHome(true);
  ProfilesAndNamesComeHome(false);
  ReceiptPages();
  PauseRunsOut();
  NoRoom();
  RunsOutOfSpace();
  NewerRecordStays();
  AnotherAccount();
  for (const bool upload : {true, false}) {
    for (const char* who : {"", "account-2"}) SignedOutUntilStopped(upload, who);
    SignedOutAfterTheSwitch(upload);
    SignedOutThenBack(upload);
  }
  NothingStartsSignedOut();
  RemovedWhileFetching(false);
  RemovedWhileFetching(true);
  RemovedBeforeBooking();
  RemovedAfterALostBooking();
  BookingRefusedAfterTheCopyStarted();
  ShortListing();
  FileGoneAfterListing();
  FollowerBehind(true);
  FollowerBehind(false);
#ifdef CRESCENT_TEST_BROWSER_FOLLOW
  BrowserFollowsToTheService();
  BrowserFollowsToAComputer();
#endif
  FollowerRemovedBeforeTheMove(true);
  FollowerRemovedBeforeTheMove(false);
  Matrix({"matrix: upload", true, OwnHub});
  Matrix({"matrix: home, born at the service", false, CloudBorn});
  const auto lapsed = [](Computer& c) { CloudBorn(c); Lapse(c); };
  Matrix({"matrix: home, plan ended, edits queued", false, lapsed});
  Matrix({"matrix: upload cancelled while copying", true, OwnHub, "/v2/hosting/prepare"});
  Matrix({"matrix: home cancelled while fetching", false, CloudBorn, "/v2/blob/"});
  Matrix({"matrix: home cancelled after the pause", false, lapsed, "/v2/hosting/pause"});
  Matrix({.name = "matrix: upload, signed out while frozen, stopped", .upload = true, .setup = OwnHub, .sign_out_after = "/v2/hosting/prepare", .stopped = true});
  Matrix({.name = "matrix: home, signed out while paused, stopped", .upload = false, .setup = CloudBorn, .sign_out_after = "/v2/hosting/pause", .stopped = true});
  Matrix({.name = "matrix: upload, signed out after the activation", .upload = true, .setup = OwnHub, .sign_out_after = "/v2/hosting/activate", .lose = "/v2/hosting/activate"});
  Matrix({.name = "matrix: home, signed out after the switch", .upload = false, .setup = CloudBorn, .sign_out_after = "/v2/hosting/switch", .lose = "/v2/hosting/switch"});
  Matrix({.name = "matrix: home, booking refused after the copy started", .upload = false, .setup = Uploaded, .ends = "failed", .hook = RefusedOnceFetching});
  Matrix({.name = "matrix: home cancelled after the computer was removed", .upload = false, .setup = RemovedByAnother, .cancel_after = "/v2/blob/",
          .hook = RemovedOnceFetching, .removed = true});
  std::printf("matrix: %d runs\n", g_runs);
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
