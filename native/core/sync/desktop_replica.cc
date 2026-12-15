// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/desktop_replica.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <functional>
#include <utility>

#include "native/core/sync/desktop.h"
#include "native/core/sync/envelope.h"
#include "native/core/sync/pairing.h"
#include "native/core/sync/pos.h"
#include "native/core/sync/dev_record.h"
#include "native/core/sync/icon_sync.h"
#include "native/core/sync/theme_sync.h"
#include "native/core/sync/transport.h"

namespace crescent::sync {
namespace {

constexpr char kRelationshipKey[] = "relationship";

Json Ok() {
  Json result = Json::MakeObject();
  result.Set("ok", true);
  return result;
}

Json Fail(const std::string& code) {
  Json result = Json::MakeObject();
  result.Set("ok", false);
  result.Set("error", code);
  return result;
}

std::string Str(const Json& object, const char* name) {
  const Json* field = object.Get(name);
  return field && field->is_string() ? field->as_string() : std::string();
}

int64_t Int(const Json& object, const char* name, int64_t fallback = -1) {
  const Json* field = object.Get(name);
  return field && field->is_int() ? field->as_int() : fallback;
}

bool True(const Json& object, const char* name) {
  const Json* field = object.Get(name);
  return field && field->is_bool() && field->as_bool();
}

bool Id(const std::string& id) {
  return CommandIdOk(id) && id != "root" && id != "trash";
}

// A local Profile's name for the host (its folder under the user data directory): any short text without control characters.
bool LocalNameOk(const std::string& name) {
  if (name.empty() || name.size() > 128) return false;
  return std::none_of(name.begin(), name.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7f; });
}

// A list key's owner: the Profile of "fav:<profile>", the Space of "today:<space>" or "archive:<space>", else the key itself (a node id).
std::string OwnerKey(const std::string& key) {
  for (const char* prefix : {"fav:", "today:", "archive:"}) {
    const std::string p(prefix);
    if (key.compare(0, p.size(), p) == 0) return key.substr(p.size());
  }
  return key;
}

std::string PinId(const Crypto& crypto, const std::string& device,
                  const std::string& event) {
  return Hex(crypto.Sha256(ToBytes("crescent/desktop/pin/v1\n" + device + "\n" + event)));
}

bool EditableRole(const DeviceCore* core) {
  return core && Str(core->Status(), "role") == "member";
}

}  // namespace

std::optional<DesktopHubRoute> DesktopHubRoute::Parse(std::string_view host,
                                                       int64_t port,
                                                       bool allow_loopback) {
  if (port < 1 || port > 65535) return std::nullopt;
  DesktopHubRoute route{{}, static_cast<uint16_t>(port)};
  for (size_t i = 0; i < route.address.size(); ++i) {
    const size_t end = host.find('.');
    const auto octet = host.substr(0, end);
    if (octet.empty() || octet.size() > 3 || (octet.size() > 1 && octet.front() == '0') ||
        (end == std::string_view::npos) != (i == route.address.size() - 1)) {
      return std::nullopt;
    }
    unsigned value = 0;
    const auto parsed = std::from_chars(octet.data(), octet.data() + octet.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != octet.data() + octet.size() || value > 255) {
      return std::nullopt;
    }
    route.address[i] = static_cast<uint8_t>(value);
    if (end != std::string_view::npos) host.remove_prefix(end + 1);
  }
  const uint8_t a = route.address[0];
  const uint8_t b = route.address[1];
  const bool local = a == 10 || (a == 127 && allow_loopback) ||
                     (a == 172 && b >= 16 && b <= 31) ||
                     (a == 192 && b == 168) || (a == 169 && b == 254) ||
                     (a == 100 && b >= 64 && b <= 127);
  return local ? std::optional<DesktopHubRoute>(route) : std::nullopt;
}

std::string DesktopHubRoute::Host() const {
  return std::to_string(address[0]) + "." + std::to_string(address[1]) + "." +
         std::to_string(address[2]) + "." + std::to_string(address[3]);
}

DesktopReplica::DesktopReplica(Config config) : config_(std::move(config)) {}
DesktopReplica::~DesktopReplica() = default;

Json DesktopReplica::Open() {
  if (opened_) return Status();
  if (!config_.crypto || !config_.store || !config_.transport || !config_.now) return Fail("BAD_CONFIG");
  try {
    crypto_ = std::make_unique<Crypto>(config_.crypto);
    store_ = std::make_unique<Store>(config_.store);
    const auto stored = store_->GetJson(kSealedSpace, kRelationshipKey);
    if (!stored) {
      // A missing relationship in a store with device rows is a failure, never a
      // new replica. This also prevents using a host's database for a client.
      for (const char* space : {"core.meta", "core.state", "core.keys", "core.chain", "core.pending",
                                "core.ids", "core.pairings", "core.snapshot", kSealedSpace}) {
        if (!store_->Scan(space).empty()) return Fail("RELATIONSHIP_MISMATCH");
      }
    } else {
      state_ = *stored;
      route_ = DesktopHubRoute::Parse(Str(state_, "host"), Int(state_, "port"),
                                     config_.allow_loopback);
      // A second route that no longer parses is dropped, never a reason to refuse the relationship.
      vpn_route_ = True(state_, "vpnVerified")
          ? DesktopHubRoute::Parse(Str(state_, "vpnHost"), Int(state_, "vpnPort"), config_.allow_loopback)
          : std::nullopt;
      const int64_t version = Int(state_, "version");
      if ((version != 1 && version != 2) || !route_ || !LoadIdentity()) {
        return Fail("RELATIONSHIP_MISMATCH");
      }
    }
    opened_ = true;
    return Status();
  } catch (const ProtocolError& error) {
    opened_ = false;
    return Fail(error.code());
  } catch (...) {
    opened_ = false;
    return Fail("STORE_UNREADABLE");
  }
}

bool DesktopReplica::LoadIdentity() {
  const Bytes scalar = DecodeBase64(Str(state_, "scalar"), 32, 32);
  const Bytes hub_key = DecodeBase64(Str(state_, "hubKey"), 65, 65);
  const std::string vault = Str(state_, "vault");
  if (!DesktopHub::ValidScalar(scalar) || !crypto_->ValidPublicKey(hub_key) ||
      !Id22Ok(vault)) return false;
  const auto meta = store_->GetJson("core.meta", "state");
  const std::string local = Str(state_, "localProfile");
  const std::string remote = Str(state_, "remoteProfile");
  const int64_t applied = Int(state_, "appliedCursor", -2);
  // Links (state version 2): each a local folder name and a Hub Profile id, none twice.
  if (const Json* links = state_.Get("links")) {
    if (!links->is_array() || Int(state_, "version") != 2) return false;
    std::set<std::string> locals, remotes;
    for (const Json& link : links->items()) {
      const std::string l = Str(link, "local"), r = Str(link, "remote");
      if (!LocalNameOk(l) || !Id(r) || !locals.insert(l).second || !remotes.insert(r).second) return false;
    }
  }
  if (applied < -1 || local.empty() != remote.empty() ||
      (!local.empty() && (!Id(local) || !Id(remote))) ||
      (local.empty() && applied != -1) ||
      (True(state_, "enrolled") && (!meta || Str(*meta, "vault").empty())) ||
      (!local.empty() && (!meta || Str(*meta, "vault").empty())) ||
      (meta && applied > Int(*meta, "cursor")) ||
      (meta && !Str(*meta, "vault").empty() && Int(*meta, "cursor") > 0 &&
       !store_->Get("core.state", "confirmed"))) return false;
  if (meta) {
    if (Int(*meta, "v") != 1 || Str(*meta, "device") != Str(state_, "device")) return false;
    const auto* pending = meta->Get("phonePairing");
    if (pending && !pending->is_null() &&
        (Str(*pending, "vault") != vault || Str(*pending, "hub") != Str(state_, "hubKey") ||
         DecodeBase64(Str(*pending, "secret"), 16, 16).size() != 16)) return false;
  } else if (!store_->Scan("core.state").empty() || !store_->Scan("core.pending").empty() ||
             !store_->Scan("core.chain").empty() || !store_->Scan("core.keys").empty() ||
             !store_->Scan("core.ids").empty()) {
    return false;
  }
  core_ = std::make_unique<DeviceCore>(config_.crypto, config_.store);
  const KeyPair key = crypto_->ImportScalar(scalar);
  if (key.public_key == hub_key || DeviceIdOf(*crypto_, key.public_key) != Str(state_, "device")) {
    crypto_->Release(key.handle);
    return false;
  }
  Json assigned;
  try {
    assigned = core_->SetDeviceKey(key.handle, key.public_key);
  } catch (...) {
    crypto_->Release(key.handle);
    throw;
  }
  if (!True(assigned, "ok")) {
    crypto_->Release(key.handle);
    return false;
  }
  const std::string role = Str(core_->Status(), "role");
  if (core_->vault().empty()) {
    if (role != "none") return false;
  } else if (core_->vault() != vault || core_->hub_public_key() != hub_key ||
             (role != "member" && role != "revoked")) {
    return false;
  }
  client_ = std::make_unique<HubClient>(
      crypto_.get(), core_.get(), [this](const HttpRequest& request) { return SendWithFallback(request); },
      config_.now);
  // The default limits (64 pages, 6 rounds, 100 envelopes): a joined Mac's first pull or a large send is not cut short. Each call is still bounded by the transport's deadline,
  // and `complete` false means call again.
  return true;
}

void DesktopReplica::SaveRelationship(Json state) {
  store_->Begin();
  try {
    store_->PutJson(kSealedSpace, kRelationshipKey, state);
    store_->Commit();
  } catch (...) {
    store_->Rollback();
    throw;
  }
  state_ = std::move(state);
}

Json DesktopReplica::Status() const {
  if (!opened_) return Fail("NOT_READY");
  Json result = Ok();
  result.Set("role", "join");
  if (!core_) {
    result.Set("phase", "idle");
    return result;
  }
  const Json status = core_->Status();
  std::string phase = core_->PairingIdInProgress().empty() ? "idle" : "pairing";
  if (Str(status, "role") == "revoked") phase = "revoked";
  else if (!core_->vault().empty()) {
    if (!status.Get("blocked")->is_null()) phase = "blocked";
    else if (True(status, "needsBootstrap")) phase = "bootstrap";
    else if (Str(state_, "localProfile").empty()) phase = LinkedProfiles().empty() ? "selectProfile" : "ready";
    else if (!BoundProfilePresent()) phase = "profileMissing";
    else if (Int(state_, "appliedCursor") != core_->cursor()) phase = "projectProfile";
    else phase = "ready";
  }
  result.Set("phase", phase);
  if (phase == "pairing" && !core_->PairingIdInProgress().empty()) {
    const Bytes secret = DecodeBase64(Str(*core_->phone_pairing_, "secret"), 16, 16);
    const Bytes hub_key = DecodeBase64(Str(state_, "hubKey"), 65, 65);
    result.Set("checkNumber", CheckNumber(*crypto_, secret, hub_key, core_->public_key()));
  }
  result.Set("device", core_->device_id());
  result.Set("vault", Str(state_, "vault"));
  result.Set("hubDevice", DeviceIdOf(*crypto_, DecodeBase64(Str(state_, "hubKey"), 65, 65)));
  // What the Hub's Bonjour TXT carries for this vault (`vh`) and this Hub (`h`): a discovery takes a service for a candidate only when both match (transport.h: BonjourTxt). Not secret; anyone on the network sees them.
  result.Set("bonjourHint", BonjourHint(*crypto_, Str(state_, "vault")));
  result.Set("host", route_->Host());
  result.Set("port", static_cast<int64_t>(route_->port));
  result.Set("routeVerified", True(state_, "routeVerified"));
  if (vpn_route_) {
    result.Set("vpnHost", vpn_route_->Host());
    result.Set("vpnPort", static_cast<int64_t>(vpn_route_->port));
  }
  result.Set("vpnVerified", vpn_route_.has_value());
  result.Set("cursor", core_->cursor());
  result.Set("appliedCursor", Int(state_, "appliedCursor"));
  result.Set("localProfile", Str(state_, "localProfile"));
  result.Set("remoteProfile", Str(state_, "remoteProfile"));
  {
    Json links = Json::MakeArray();
    for (const Link& link : LinkedProfiles()) {
      Json one = Json::MakeObject();
      one.Set("local", link.local);
      one.Set("remote", link.remote);
      links.Push(std::move(one));
    }
    result.Set("links", std::move(links));
  }
  result.Set("pending", Int(status, "pending", 0));
  result.Set("lastSuccess", Int(state_, "lastSuccess"));
  result.Set("blocked", *status.Get("blocked"));
  // In this slice every command authored by the replica is a pin capture.
  // Its persisted device sequence also identifies the latest test pin after restart.
  const auto latest = std::max_element(core_->ids_.begin(), core_->ids_.end(),
      [](const auto& older, const auto& newer) { return older.second < newer.second; });
  if (latest != core_->ids_.end()) {
    result.Set("captureId", latest->first);
    result.Set("captureState", CaptureState(latest->first, latest->second));
  }
  return result;
}

HttpResponse DesktopReplica::Send(const DesktopHubRoute& route, const HttpRequest& request) {
  if (request.method == "POST" && request.target == "/v2/ops") {
    push_refusal_ = PushRefusal(request);
    if (!push_refusal_.empty()) return {.status = 0, .headers = {}, .body = {}};
  }
  auto response = config_.transport(route, request);
  if (response.body.size() > ResponseBodyLimit(request.target)) {
    return {.status = 0, .headers = {}, .body = {}};
  }
  return response;
}

namespace {
// A Hub's answer carries its signature header. Anything else that answered (a router's web page, another device) is not the Hub.
bool CarriesHubSignature(const HttpResponse& response) {
  return response.status != 0 && response.headers.contains("crescent-hub-signature");
}
}  // namespace

HttpResponse DesktopReplica::SendWithFallback(const HttpRequest& request) {
  if (!vpn_route_ || *vpn_route_ == *route_) return Send(*route_, request);
  const DesktopHubRoute& first = prefer_vpn_ ? *vpn_route_ : *route_;
  const DesktopHubRoute& second = prefer_vpn_ ? *route_ : *vpn_route_;
  HttpResponse answer = Send(first, request);
  if (CarriesHubSignature(answer)) return answer;
  // An unsigned answer may be the Hub's own refusal (401, 426), or another device now at that address (a router's sign-in page answers 401 too): the other route is tried either way.
  HttpResponse other = Send(second, request);
  if (CarriesHubSignature(other)) {
    prefer_vpn_ = !prefer_vpn_;
    return other;
  }
  // Neither answered as the Hub: a refusal the Hub would make is reported first, else the first route's answer (what the client can say about it is the same either way).
  const auto refusal = [](const HttpResponse& response) { return response.status == 401 || response.status == 426; };
  if (refusal(answer)) return answer;
  if (refusal(other)) return other;
  return answer.status != 0 ? answer : other;
}

Json DesktopReplica::PairStart(const std::string& code, const std::string& name) {
  if (!opened_) return Fail("NOT_READY");
  if (core_ && !core_->vault().empty()) return Fail("ALREADY_JOINED");
  if (core_ && !core_->PairingIdInProgress().empty()) return Fail("PAIRING_IN_PROGRESS");
  if (code.size() > 4096 || name.empty() || name.size() > 64) return Fail("BAD_REQUEST");
  try {
    const Json qr = ParseQr(*crypto_, code);
    if (Int(qr, "exp") <= config_.now()) return Fail("PAIRING_EXPIRED");
    std::vector<DesktopHubRoute> routes;
    for (const Json& listed : qr.Get("routes")->items()) {
      if (Str(listed, "k") != "ip") continue;
      const auto route = DesktopHubRoute::Parse(Str(listed, "host"), Int(listed, "port"),
                                                config_.allow_loopback);
      if (route && std::find(routes.begin(), routes.end(), *route) == routes.end()) {
        routes.push_back(*route);
      }
    }
    if (routes.empty()) return Fail("NO_PRIVATE_ROUTE");
    // A retry prefers the last route tried for this same pinned Hub.
    if (route_) {
      const auto found = std::find(routes.begin(), routes.end(), *route_);
      if (found != routes.end()) std::rotate(routes.begin(), found, found + 1);
    }
    const std::string vault = Str(qr, "vault");
    const std::string hub_key = Str(qr, "hub");
    Json state = state_;
    if (core_) {
      if (vault != Str(state, "vault") || hub_key != Str(state, "hubKey")) {
        return Fail("RELATIONSHIP_MISMATCH");
      }
    } else {
      Bytes scalar;
      for (int i = 0; i < 16 && !DesktopHub::ValidScalar(scalar); ++i) scalar = crypto_->Random(32);
      if (!DesktopHub::ValidScalar(scalar)) return Fail("CRYPTO");
      const KeyPair key = crypto_->ImportScalar(scalar);
      state = Json::MakeObject();
      state.Set("version", 1);
      state.Set("device", DeviceIdOf(*crypto_, key.public_key));
      crypto_->Release(key.handle);
      state.Set("scalar", Base64(scalar));
      state.Set("vault", vault);
      state.Set("hubKey", hub_key);
      state.Set("appliedCursor", -1);
    }
    for (const auto& route : routes) {
      // Persist the attempt's route before any request can be approved.
      // A crash after accepting a pending response can poll it at this route.
      state.Set("invitationExpires", Int(qr, "exp"));
      state.Set("host", route.Host());
      state.Set("port", static_cast<int64_t>(route.port));
      SaveRelationship(state);
      route_ = route;
      if (!core_) {
        opened_ = false;
        if (!LoadIdentity()) return Fail("RELATIONSHIP_MISMATCH");
        opened_ = true;
      }
      Json result = client_->PairStart(code, name, "macos");
      if (True(result, "ok")) return result;
    }
    // Pairing error bodies from the wire are unauthenticated. Keep them out
    // of the UI and diagnostic records.
    return Fail("PAIRING_REQUEST_FAILED");
  } catch (const ProtocolError& error) {
    // The exception may contain input text.
    return Fail(error.code());
  }
}

Json DesktopReplica::PairPoll() {
  if (!opened_ || !client_) return Fail("NOT_READY");
  if (!core_->vault().empty()) return Fail("ALREADY_JOINED");
  try {
    Json result = client_->PairPoll();
    if (!True(result, "ok")) {
      // Never discard a pending identity on an unsigned status response alone.
      if (Str(result, "error") == "NOT_FOUND" &&
          Int(state_, "invitationExpires") <= config_.now())
        return Fail("INVITATION_ENDED");
      return Fail("PAIRING_STATUS_UNAVAILABLE");
    }
    if (Str(result, "state") == "approved") {
      Json state = state_;
      state.Set("enrolled", true);
      if (True(result, "synced")) {
        state.Set("lastSuccess", config_.now());
        state.Set("routeVerified", true);
      }
      SaveRelationship(std::move(state));
    }
    return result;
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  }
}

Json DesktopReplica::CancelPairing(bool expired_only) {
  if (!opened_) return Fail("NOT_READY");
  if (!core_) return Ok();
  if (!core_->vault().empty() || True(state_, "enrolled")) return Fail("ALREADY_JOINED");
  if (!core_->PairingIdInProgress().empty()) {
    // Detect an approval already committed by a reachable Hub. An offline
    // cancellation is local and cannot cancel any approval there.
    const Json probe = PairPoll();
    if (!core_->vault().empty()) return Fail("ALREADY_JOINED");
    if (expired_only && Str(probe, "error") != "INVITATION_ENDED")
      return Fail("PAIRING_STATUS_UNAVAILABLE");
    if (!True(probe, "ok") && Str(probe, "error") != "PAIRING_STATUS_UNAVAILABLE" &&
        Str(probe, "error") != "INVITATION_ENDED") {
      return probe;
    }
  }
  if (Str(core_->Status(), "role") != "none" || !core_->ids_.empty() ||
      !core_->pending_.empty()) return Fail("RELATIONSHIP_MISMATCH");
  try {
    store_->Begin();
    try {
      // PairingMakeRequest may have written an empty confirmed tree
      // along with the tentative device’s meta and pairing secret.
      store_->Del("core.state", "confirmed");
      store_->Del("core.meta", "state");
      store_->Del(kSealedSpace, kRelationshipKey);
      store_->Commit();
    } catch (...) {
      store_->Rollback();
      throw;
    }
    client_.reset();
    core_.reset();
    state_ = Json();
    route_.reset();
    return Ok();
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  }
}

Json DesktopReplica::Sync() {
  if (!opened_ || !client_ || core_->vault().empty()) return Fail("NOT_READY");
  if (!EditableRole(core_.get())) return Fail("DEVICE_REVOKED");
  try {
    push_refusal_.clear();
    Json result = client_->Sync();
    if (!push_refusal_.empty()) return Fail(push_refusal_);
    if (True(result, "ok") && True(result, "complete")) {
      Json state = state_;
      state.Set("enrolled", true);
      state.Set("lastSuccess", config_.now());
      state.Set("routeVerified", true);
      SaveRelationship(std::move(state));
      const Json status = Status();
      if (Str(status, "phase") == "profileMissing") return Fail("PROFILE_MISSING");
    }
    return result;
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  }
}

Json DesktopReplica::SyncPull() {
  if (!opened_ || !client_ || core_->vault().empty()) return Fail("NOT_READY");
  if (!EditableRole(core_.get())) return Fail("DEVICE_REVOKED");
  try {
    Json result = client_->Sync(/*push=*/false);
    if (True(result, "ok") && True(result, "complete")) {
      Json state = state_;
      state.Set("enrolled", true);
      state.Set("lastSuccess", config_.now());
      state.Set("routeVerified", true);
      SaveRelationship(std::move(state));
    }
    return result;
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  }
}

Json DesktopReplica::Watch(int wait_seconds) {
  if (!opened_ || !client_ || core_->vault().empty()) return Fail("NOT_READY");
  if (!EditableRole(core_.get())) return Fail("DEVICE_REVOKED");
  try {
    return client_->Watch(wait_seconds);
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  }
}

Json DesktopReplica::ReplaceRoute(std::string_view host, int64_t port) {
  return ReplaceRouteIf(host, port, 0, {});
}

Json DesktopReplica::ReplaceRouteIf(std::string_view host, int64_t port, uint32_t interface_index, const CommitGuard& guard) {
  if (!opened_ || !EditableRole(core_.get())) return Fail("NOT_READY");
  auto replacement = DesktopHubRoute::Parse(host, port, config_.allow_loopback);
  if (!replacement) return Fail("NO_PRIVATE_ROUTE");
  replacement->interface_index = interface_index;
  try {
    HubClient candidate(crypto_.get(), core_.get(), [&](const HttpRequest& request) {
      return Send(*replacement, request);
    }, config_.now);
    const Json answer = candidate.Call("GET", "/v2/ops?after=" + std::to_string(core_->cursor()) + "&limit=1", nullptr);
    const int64_t status = Int(answer, "status");
    const Json* body = answer.Get("body");
    if (!body || !body->is_object() ||
        (status != 200 && (status != 410 || Str(*body, "error") != "STALE_CURSOR"))) {
      return Fail("ROUTE_UNVERIFIED");
    }
    Json state = state_;
    state.Set("host", replacement->Host());
    state.Set("port", static_cast<int64_t>(replacement->port));
    state.Set("routeVerified", true);
    DesktopHubRoute kept = *replacement;
    kept.interface_index = 0;  // (the interface was where it was found; what is kept is the address)
    const std::function<void()> commit = [&] {
      SaveRelationship(std::move(state));
      route_ = kept;
      prefer_vpn_ = false;  // the route just proved is the first one to try: a VPN route that answered the last pull does not go ahead of it
    };
    if (guard) {
      // The answer came a while after the question: whoever asked may not want the route any more. The decision and the save are one step for whoever can withdraw (a network change, a pull that
      // reached the Hub): a withdrawal either comes first, and nothing is saved, or comes after, and the route was a good one when it was saved.
      if (!guard(commit)) return Fail("CANCELLED");
    } else {
      commit();
    }
    return Status();
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  }
}

std::string DesktopReplica::HelloRefusal(const DesktopHubRoute& route) {
  HttpRequest hello;
  hello.method = "GET";
  hello.target = "/v2/hello";
  const HttpResponse greeting = Send(route, hello);
  if (greeting.status == 0) return "NO_ANSWER";
  bool hub_key_matches = false;
  try {
    const Json body = ParseJson(greeting.body);
    const Json* hub = body.Get("hub");
    hub_key_matches = hub && hub->is_object() && Str(*hub, "publicKey") == Str(state_, "hubKey");
  } catch (const ProtocolError&) {
  }
  return hub_key_matches ? std::string() : std::string("NOT_THIS_HUB");
}

// SPEC 10.7. The proof that an address is one the Hub itself stands behind, asked anonymously: a fresh nonce is all this Mac says (no device id, no cursor, nothing of the vault), and the answer is the
// pinned Hub key's signature over that nonce, the endpoints the Hub listens on and its clock. An address a relay or another Hub merely forwards to the real Hub is not among them.
std::string DesktopReplica::LocateRefusal(const DesktopHubRoute& route) {
  const std::string nonce = Base64Url(crypto_->Random(16));
  HttpRequest request;
  request.method = "GET";
  request.target = "/v2/locate?nonce=" + nonce;
  const HttpResponse answer = Send(route, request);
  if (answer.status == 0 || answer.status == 429) return "NO_ANSWER";  // (429: the Hub is answering too many of these just now; the next look asks again)
  std::string signature;
  for (const auto& header : answer.headers) {
    std::string name = header.first;
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (name == "crescent-hub-signature") signature = header.second;
  }
  const Bytes hub_key = DecodeBase64(Str(state_, "hubKey"), 65, 65);
  if (signature.empty() || answer.status != 200) {
    // Nothing signed. A Hub of this vault that predates the route says so with its own refusal (hello names the pinned key): that is not adopted either, and the caller is told why.
    if (signature.empty() && (answer.status == 401 || answer.status == 404 || answer.status == 400 || answer.status == 426) && HelloRefusal(route).empty()) return "HUB_TOO_OLD";
    return "NOT_THIS_HUB";
  }
  return CheckLocateAnswer(*crypto_, hub_key, nonce, static_cast<int>(answer.status), signature, answer.body, config_.now(), route.Host() + ":" + std::to_string(route.port));
}

Json DesktopReplica::AdoptRoute(std::string_view host, int64_t port, uint32_t interface_index, const CommitGuard& guard) {
  if (!opened_ || !core_ || core_->vault().empty() || !EditableRole(core_.get())) return Fail("NOT_READY");
  auto candidate = DesktopHubRoute::Parse(host, port, config_.allow_loopback);
  if (!candidate) return Fail("NO_PRIVATE_ROUTE");
  candidate->interface_index = interface_index;
  try {
    // The proof comes first and says nothing about this Mac: only then is the address saved and the normal signed call made (which names this device and its cursor to a Hub that has just
    // shown, by its own key, that it stands behind this very address).
    if (const std::string refusal = LocateRefusal(*candidate); !refusal.empty()) return Fail(refusal);
    if (guard && !guard({})) return Fail("CANCELLED");  // (the look that asked is over: nothing of this device goes to the address)
    const Json adopted = ReplaceRouteIf(host, port, interface_index, guard);
    if (!True(adopted, "ok")) {
      // (a Hub that said it holds the pinned key but did not sign this device's request is not the Hub that holds the key)
      return Fail(Str(adopted, "error") == "ROUTE_UNVERIFIED" ? "NOT_THIS_HUB" : Str(adopted, "error"));
    }
    return adopted;
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  }
}

Json DesktopReplica::VerifyVpnRoute(std::string_view host, int64_t port) {
  if (!opened_ || !EditableRole(core_.get())) return Fail("NOT_READY");
  const auto candidate = DesktopHubRoute::Parse(host, port, config_.allow_loopback);
  if (!candidate) return Fail("NO_PRIVATE_ROUTE");
  try {
    // First, does anything speaking this protocol answer there, and is it the Hub this device pinned? (hello is unauthenticated and says
    // which key the answering Hub holds; it only tells the two failures apart, the signed call below is what decides.)
    if (const std::string refusal = HelloRefusal(*candidate); !refusal.empty()) return Fail(refusal);
    HubClient probe(crypto_.get(), core_.get(), [&](const HttpRequest& request) {
      return Send(*candidate, request);
    }, config_.now);
    const Json answer = probe.Call("GET", "/v2/ops?after=" + std::to_string(core_->cursor()) + "&limit=1", nullptr);
    const int64_t status = Int(answer, "status");
    const Json* body = answer.Get("body");
    if (status == 0) return Fail("NOT_THIS_HUB");  // it answered hello as the Hub but did not sign this: not the Hub that holds the key
    if (!body || !body->is_object() ||
        (status != 200 && (status != 410 || Str(*body, "error") != "STALE_CURSOR"))) {
      return Fail("NOT_THIS_HUB");
    }
    Json state = state_;
    state.Set("vpnHost", candidate->Host());
    state.Set("vpnPort", static_cast<int64_t>(candidate->port));
    state.Set("vpnVerified", true);
    SaveRelationship(std::move(state));
    vpn_route_ = candidate;
    return Status();
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  }
}

Json DesktopReplica::ClearVpnRoute() {
  if (!opened_) return Fail("NOT_READY");
  if (!True(state_, "vpnVerified") && !vpn_route_) return Ok();
  try {
    Json state = state_;
    state.Erase("vpnHost");
    state.Erase("vpnPort");
    state.Erase("vpnVerified");
    SaveRelationship(std::move(state));
    vpn_route_.reset();
    prefer_vpn_ = false;
    return Status();
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  }
}

Json DesktopReplica::HubVpnRecord() const {
  Json result = Ok();
  result.Set("present", false);
  if (!opened_ || !core_ || core_->vault().empty()) return result;
  const Json view = core_->ConfirmedViewJson();
  const Json* state = view.Get("state");
  const Json* collections = state ? state->Get("collections") : nullptr;
  const Json* settings = collections ? collections->Get("settings") : nullptr;
  const Json* entry = settings ? settings->Get(kHubVpnKey) : nullptr;
  const Json* value = entry ? entry->Get("value") : nullptr;
  if (!value || !value->is_object()) return result;
  const std::string host = Str(*value, "host");
  // Only what a private route could be is passed on; anything else in the record is ignored.
  if (!DesktopHubRoute::Parse(host, 1, config_.allow_loopback)) return result;
  result.Set("present", true);
  result.Set("provider", Str(*value, "provider"));
  result.Set("host", host);
  return result;
}

Json DesktopReplica::HubMacRecord() const {
  Json result = Ok();
  result.Set("present", false);
  if (!opened_ || !core_ || core_->vault().empty() || !core_->replica_) return result;
  const auto& collections = core_->replica_->confirmed().collections;
  const auto settings = collections.find("settings");
  if (settings == collections.end()) return result;
  const auto entry = settings->second.find(kHubMacKey);
  if (entry == settings->second.end()) return result;
  const Json& value = entry->second.value;
  if (!value.is_object() || Int(value, "v") != 1) return result;
  const std::string profile = Str(value, "profile");
  const std::string name = Str(value, "name");
  // Only what a Profile id and a computer's name could be is passed on; anything else in the record is ignored.
  if (!Id(profile) || name.empty() || name.size() > 64) return result;
  result.Set("present", true);
  result.Set("profile", profile);
  result.Set("name", name);
  return result;
}

bool DesktopReplica::Ready() const {
  if (!opened_ || !EditableRole(core_.get()) || core_->vault().empty()) return false;
  const Json status = core_->Status();
  return !True(status, "needsBootstrap") && status.Get("blocked")->is_null();
}

bool DesktopReplica::BoundProfilePresent() const {
  const auto& nodes = core_->replica_->confirmed().nodes;
  const auto profile = nodes.find(Str(state_, "remoteProfile"));
  return profile != nodes.end() && profile->second.type == "profile" &&
         profile->second.parent == "root";
}

std::string DesktopReplica::CaptureState(const std::string& id, int64_t device_seq) const {
  if (!Ready()) return "unverified";
  if (!BoundProfilePresent()) return "profileMissing";
  if (core_->pending_.contains(device_seq)) return "queued";
  const auto& nodes = core_->replica_->confirmed().nodes;
  const auto pin = nodes.find(id);
  return pin != nodes.end() && pin->second.type == "pin" &&
         pin->second.parent == "fav:" + Str(state_, "remoteProfile") ? "confirmed" : "noEffect";
}

namespace {
bool OnlyOwnTabOps(const Json& ops);  // (below, with the guard)
}  // namespace

std::string DesktopReplica::PushRefusal(const HttpRequest& request) const {
  const Json envelope = ParseJson(request.body);
  const std::string id = Str(envelope, "commandId");
  const auto seq = core_->ids_.find(id);
  if (seq == core_->ids_.end()) return "UNSAFE_QUEUED_CAPTURE";
  const auto queued = core_->pending_.find(seq->second);
  if (queued == core_->pending_.end()) return "UNSAFE_QUEUED_CAPTURE";
  const Json* ops = queued->second.command.Get("ops");
  if (!ops || !ops->is_array()) return "UNSAFE_QUEUED_CAPTURE";
  // A command made after the first link went through CallText, which checked it against the linked Profiles; before it, the older rule below stands (an outbox left by an earlier QA
  // build is still refused, as it was). The general rule is checked again here, on what can be told without the state at the time it was queued.
  if ((state_.Has("guardFloor") && seq->second > Int(state_, "guardFloor", 0)) || OnlyOwnTabOps(*ops)) return GeneralRefusal(*ops, /*at_send=*/true);
  if (!BoundProfilePresent()) return "PROFILE_MISSING";
  if (ops->items().size() != 1) return "UNSAFE_QUEUED_CAPTURE";
  const Json& op = ops->items().front();
  // Earlier QA builds could have queued a write into a movable Space or
  // folder. Leave that outbox intact and never send those writes.
  if (Str(op, "op") != "node.create" || Str(op, "type") != "pin" ||
      Str(op, "id") != id || Str(op, "parent") != "fav:" + Str(state_, "remoteProfile")) {
    return "UNSAFE_QUEUED_CAPTURE";
  }
  return {};
}

std::set<std::string> DesktopReplica::LinkedRemotes() const {
  std::set<std::string> remotes;
  for (const Link& link : LinkedProfiles()) remotes.insert(link.remote);
  return remotes;
}

namespace {
// Where a node is, for the guard: the live Profile it is under, or hidden (in the Trash, or under something that is), or not known. `overlay` holds what the ops of the command
// being checked have already done.
class TreeGuard {
 public:
  TreeGuard(const State& view, std::set<std::string> linked) : view_(view), linked_(std::move(linked)) {}
  struct Where {
    enum Kind { kProfile, kHidden, kUnknown } kind = kUnknown;
    std::string profile;
  };
  bool Has(const std::string& id) const { return overlay_.count(id) > 0 || view_.nodes.count(id) > 0; }
  std::string TypeOf(const std::string& id) const {
    if (const auto o = overlay_.find(id); o != overlay_.end()) return o->second.first;
    const auto n = view_.nodes.find(id);
    return n == view_.nodes.end() ? std::string() : n->second.type;
  }
  Where Locate(const std::string& id) const {
    std::string at = id;
    for (size_t step = 0; step <= view_.nodes.size() + overlay_.size() + 2; ++step) {
      std::string type, parent;
      if (const auto o = overlay_.find(at); o != overlay_.end()) {
        type = o->second.first;
        parent = o->second.second;
      } else if (const auto n = view_.nodes.find(at); n != view_.nodes.end()) {
        type = n->second.type;
        parent = n->second.parent;
      } else {
        return {};
      }
      if (type == "profile") return parent == "root" ? Where{Where::kProfile, at} : Where{Where::kHidden, {}};
      if (parent == "trash") return {Where::kHidden, {}};
      if (parent == "root") return {};
      at = OwnerKey(parent);
    }
    return {};
  }
  // Where a list key leads: "fav:<profile>" is that Profile, "today:" / "archive:" its Space's, anything else is a node.
  Where LocateList(const std::string& key) const {
    if (key == "root") return {};
    if (key == "trash") return {Where::kHidden, {}};
    if (key.compare(0, 4, "fav:") == 0) return Locate(key.substr(4));
    return Locate(OwnerKey(key));
  }
  bool Linked(const Where& where) const { return where.kind == Where::kProfile && linked_.count(where.profile) > 0; }
  void Put(const std::string& id, const std::string& type, const std::string& parent) { overlay_[id] = {type, parent}; }
  void Move(const std::string& id, const std::string& parent) {
    overlay_[id] = {TypeOf(id), parent};
  }

 private:
  const State& view_;
  std::set<std::string> linked_;
  std::map<std::string, std::pair<std::string, std::string>> overlay_;
};

bool AllowedOp(const std::string& op) {
  return op == "node.create" || op == "node.move" || op == "node.setMeta" || op == "node.setContent" || op == "node.trash";
}

// Whether a command is nothing but this computer's own open-tab and label ops (no node is created, moved or written): it needs no linked Profile, since it names none, and takes nothing of
// any Profile's.
bool OnlyOwnTabOps(const Json& ops) {
  if (!ops.is_array() || ops.items().empty()) return false;
  for (const Json& op : ops.items()) {
    const std::string name = Str(op, "op");
    if (name != "tab.close" && name != "tab.forget" && !((name == "collection.put" || name == "collection.delete") && Str(op, "collection") == "devices")) return false;
  }
  return true;
}

// The device whose open tab `id` is in `view` (SPEC 6.10), "" when it is not one (or not there).
std::string HolderOf(const State& view, const std::string& id) {
  const auto n = view.nodes.find(id);
  if (n == view.nodes.end() || !n->second.held || !n->second.held->is_object()) return std::string();
  return Str(*n->second.held, "device");
}
}  // namespace

std::string DesktopReplica::GeneralRefusal(const Json& ops, bool at_send) const {
  // The one collection a joined computer writes: theme records (SPEC 6.11), site icon puts (6.12) and its own computer record (6.13). A command with any collection op is a theme command
  // through and through, or an icon command through and through (puts only: the Hub computer alone deletes), or exactly one put of its own `dev.<device>` row and nothing else, or it is
  // refused; it touches no node, so the rule is the same at both moments.
  // A later build may only widen this rule. A queued command it refuses at send time holds back every later one, and cannot simply be dropped: the Hub takes this
  // device's commands with consecutive numbers (SPEC 3.1), and one it may already have accepted cannot be given other bytes.
  // The open tabs of this computer (SPEC 6.10, docs/device-open-tabs.md) are the other thing it writes, and only its own: a device's label under its own key (`devices`), the closing of
  // its own open tab, and `tab.forget` of itself. They may share a command with node ops (the publisher batches by size), so they are told apart op by op; a command with any other
  // collection op is a theme command through and through, or it is refused.
  const std::string self = core_->device_id();
  for (const Json& op : ops.items()) {
    const std::string name = Str(op, "op");
    if (name.rfind("collection.", 0) != 0) continue;
    if (Str(op, "collection") != "devices") {
      return ThemeOpsAllowed(ops) || (crypto_ && IconOpsAllowed(*crypto_, ops)) || DevOpsAllowed(ops, self) ? std::string() : "UNSAFE_OP";
    }
    if ((name != "collection.put" && name != "collection.delete") || self.empty() || Str(op, "key") != self) return "UNSAFE_OP";  // another device's label is its own to write
  }
  // The op kinds are the same at every moment; the rest of the rule needs the state as it was when the command was queued, which the view no longer shows for what the command
  // itself changed (a node it trashed is in the Trash now). At send time only the destinations are checked, against the view, which is how the Hub will see them.
  for (const Json& op : ops.items()) {
    const std::string name = Str(op, "op");
    if (name.rfind("collection.", 0) == 0) continue;  // (this device's own label: checked above)
    if (name == "tab.forget") {
      if (self.empty() || Str(op, "device") != self) return "UNSAFE_OP";  // never another device's rows
      continue;
    }
    if (name == "tab.close") {
      if (!Id(Str(op, "id"))) return "UNSAFE_OP";
      continue;
    }
    if (!AllowedOp(name)) return "UNSAFE_OP";
    if (name == "node.create" && Str(op, "type") == "profile") return "UNSAFE_OP";
    // `hold` makes a node this device's open tab: only a tab directly under a Space's Today.
    if (op.Has("hold") && (!(name == "node.create" || name == "node.move") || Str(op, "parent").rfind("today:", 0) != 0)) return "UNSAFE_OP";
  }
  const State view = core_->replica_->View();
  TreeGuard guard(view, LinkedRemotes());
  if (at_send) {
    // A place under a node that is in the Trash now, or gone (another device threw it away or purged it since the command was queued), is harmless: the node lands in the Trash's
    // subtree or is refused by the reducer. What is refused is a place in a live Profile that is not linked.
    for (const Json& op : ops.items()) {
      const std::string name = Str(op, "op");
      if (name == "node.create" || name == "node.move") {
        const auto where = guard.LocateList(Str(op, "parent"));
        if (where.kind == TreeGuard::Where::kProfile && !guard.Linked(where)) return "NOT_LINKED";
      }
    }
    return {};
  }
  for (const Json& op : ops.items()) {
    const std::string name = Str(op, "op");
    if (name.rfind("collection.", 0) == 0 || name == "tab.forget") continue;
    const std::string id = Str(op, "id");
    if (!Id(id)) return "UNSAFE_OP";
    if (name == "tab.close") {
      // Its own open tab, wherever it is (a Profile that is no longer linked still has its rows on the Hub: closing one is this device's alone to do, and touches nothing of anyone else's).
      if (!guard.Has(id) || HolderOf(view, id) != self || self.empty()) return "UNSAFE_OP";
      guard.Move(id, "trash");  // (it is gone after this command)
      continue;
    }
    // Another device's open tab is never written (a pin another computer or a phone unpinned is one): the Hub would answer NOT_OWNER.
    if (const std::string holder = HolderOf(view, id); !holder.empty() && holder != self && name != "node.create") return "UNSAFE_OP";
    if (name == "node.create") {
      if (guard.Has(id)) continue;  // already there (a replay): the reducer refuses it, nothing is touched
      if (!guard.Linked(guard.LocateList(Str(op, "parent")))) return "NOT_LINKED";
      guard.Put(id, Str(op, "type"), Str(op, "parent"));
      continue;
    }
    if (!guard.Has(id)) return "NOT_LINKED";  // a node this device does not know cannot be shown to be inside a link
    const auto here = guard.Locate(id);
    // Never a Profile's place or its Trash. Its NAME is the one thing of it a joined Mac sends (docs/design/mac-to-mac-sync.md section 5): setMeta of a Profile this Mac has linked.
    if (guard.TypeOf(id) == "profile" && !(name == "node.setMeta" && guard.Linked(here))) return "UNSAFE_OP";
    if (name == "node.move") {
      // Into a linked Profile, from one (or from the Trash: a node coming back).
      if (!guard.Linked(guard.LocateList(Str(op, "parent")))) return "NOT_LINKED";
      if (here.kind != TreeGuard::Where::kHidden && !guard.Linked(here)) return "NOT_LINKED";
      guard.Move(id, Str(op, "parent"));
      continue;
    }
    if (name == "node.trash") {
      if (here.kind != TreeGuard::Where::kHidden && !guard.Linked(here)) return "NOT_LINKED";
      guard.Move(id, "trash");
      continue;
    }
    // setMeta, setContent: a node of a linked Profile. A node in the Trash is allowed too: only text changes, nothing shows, and the publisher writes only nodes of its own record (a
    // browser whose apply action failed can still have the node, which another Mac has trashed, and a refusal here would stop every later send).
    if (here.kind != TreeGuard::Where::kHidden && !guard.Linked(here)) return "NOT_LINKED";
  }
  return {};
}

std::map<std::string, HubNode> DesktopReplica::ProfileNodes() const {
  return HubNodes(core_->ConfirmedViewJson());
}

std::vector<DesktopReplica::Link> DesktopReplica::LinkedProfiles() const {
  std::vector<Link> links;
  if (const Json* list = state_.Get("links"); list && list->is_array()) {
    for (const Json& one : list->items()) links.push_back({Str(one, "local"), Str(one, "remote")});
  }
  // An earlier QA build's single binding is one link (it was a dedicated Profile bound to a Hub Profile).
  const std::string local = Str(state_, "localProfile"), remote = Str(state_, "remoteProfile");
  if (!local.empty() && !remote.empty() && std::none_of(links.begin(), links.end(), [&](const Link& l) { return l.remote == remote || l.local == local; })) {
    links.push_back({local, remote});
  }
  return links;
}

Json DesktopReplica::LinkProfile(const std::string& local_profile, const std::string& remote_profile) {
  if (!Ready()) return Fail("NOT_READY");
  if (!LocalNameOk(local_profile) || !Id(remote_profile)) return Fail("BAD_LINK");
  try {
    const std::vector<Link> links = LinkedProfiles();
    for (const Link& link : links) {
      if (link.local == local_profile && link.remote == remote_profile) return Ok();
      if (link.local == local_profile || link.remote == remote_profile) return Fail("ALREADY_LINKED");
    }
    const auto nodes = core_->replica_->confirmed().nodes;
    const auto found = nodes.find(remote_profile);
    if (found == nodes.end() || found->second.type != "profile" || found->second.parent != "root") return Fail("PROFILE_MISSING");
    Json state = state_;
    Json list = Json::MakeArray();
    if (const Json* existing = state.Get("links"); existing && existing->is_array()) list = *existing;
    Json one = Json::MakeObject();
    one.Set("local", local_profile);
    one.Set("remote", remote_profile);
    list.Push(std::move(one));
    state.Set("links", std::move(list));
    state.Set("version", 2);
    // Everything queued up to now was made before there was a general rule: it stays under the older one (an outbox left by an earlier QA build is still refused).
    if (!state.Has("guardFloor")) state.Set("guardFloor", core_->next_device_seq_ - 1);
    SaveRelationship(std::move(state));
    return Ok();
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  }
}

Json DesktopReplica::UnlinkProfile(const std::string& local_profile) {
  if (!Ready()) return Fail("NOT_READY");
  try {
    const Json* list = state_.Get("links");
    if (!list || !list->is_array()) return Fail("NOT_LINKED");
    Json kept = Json::MakeArray();
    bool found = false;
    for (const Json& one : list->items()) {
      if (Str(one, "local") == local_profile) found = true;
      else kept.Push(one);
    }
    if (!found) return Fail("NOT_LINKED");
    if (!core_->pending_.empty()) return Fail("UNSENT_CHANGES");
    Json state = state_;
    state.Set("links", std::move(kept));
    SaveRelationship(std::move(state));
    return Ok();
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  }
}

std::string DesktopReplica::CallText(const std::string& action, const std::string& args_json) {
  auto refuse = [](const std::string& code, const std::string& message = std::string()) {
    Json r = Fail(code);
    if (!message.empty()) r.Set("message", message);
    return CanonicalJson(r);
  };
  Json args;
  try {
    ParseOptions options;
    options.strict_keys = false;
    options.max_depth = 64;
    args = args_json.empty() ? Json::MakeObject() : ParseJson(args_json, options);
  } catch (...) {
    return refuse("BAD_ARGS", "the arguments are not JSON");
  }
  if (!args.is_object()) return refuse("BAD_ARGS", "the arguments are not an object");
  try {
    if (!opened_ || !core_ || core_->vault().empty()) return refuse("NOT_READY");
    if (action == "status") {
      Json r = Ok();
      r.Set("device", core_->device_id());
      r.Set("vault", core_->vault());
      r.Set("core", core_->Status());
      // The verified chain this computer holds: who can still write (the sidebar's "On your other computers" shows only an active member's tabs).
      r.Set("members", ActiveMembers(core_->chain_records()));
      return CanonicalJson(r);
    }
    if (action == "tree") return CanonicalJson(core_->ViewJson());
    if (action == "themeRecords") {
      // The records of the vault the caller planned for, or none.
      if (const Json* vault = args.Get("vault")) {
        if (!vault->is_string()) return refuse("BAD_ARGS", "vault must be a string");
        if (vault->as_string() != core_->vault()) return refuse("WRONG_VAULT", "the records asked for are of another vault");
      }
      // Not during a bootstrap: records half arrived would read as themes that were never sent.
      if (!Ready() || !core_->replica_) return refuse("NOT_READY");
      return CanonicalJson(ThemeRecordsAnswer(core_->replica_->confirmed(), core_->replica_->pending()));
    }
    if (action == "configRecords") {
      // The computer records (SPEC 6.13) of the vault the caller planned for, or none; not during a bootstrap, as themeRecords.
      if (const Json* vault = args.Get("vault")) {
        if (!vault->is_string()) return refuse("BAD_ARGS", "vault must be a string");
        if (vault->as_string() != core_->vault()) return refuse("WRONG_VAULT", "the records asked for are of another vault");
      }
      if (!Ready() || !core_->replica_) return refuse("NOT_READY");
      return CanonicalJson(DevRecordsAnswer(core_->replica_->confirmed(), core_->replica_->pending()));
    }
    if (action == "iconRecords") {
      if (!Ready() || !core_->replica_) return refuse("NOT_READY");
      const Json* held = args.Get("held");
      return CanonicalJson(IconRecordsAnswer(*crypto_, core_->replica_->confirmed(), core_->replica_->pending(), held && held->is_bool() && held->as_bool()));
    }
    if (action == "sync") {
      // A caller that planned from one vault's records says so; what waits in the queue is sent only to that vault.
      if (const Json* vault = args.Get("vault")) {
        if (!vault->is_string()) return refuse("BAD_ARGS", "vault must be a string");
        if (vault->as_string() != core_->vault()) return refuse("WRONG_VAULT", "the queue was to be sent for another vault");
      }
      return CanonicalJson(Sync());
    }
    if (action == "command") {
      if (!Ready()) return refuse("NOT_READY");
      const Json* command = args.Get("command");
      if (!command || !command->is_object()) return refuse("BAD_ARGS", "command is required");
      // A caller that planned its command from one vault's records says so; a command for another vault is never queued here.
      if (const Json* vault = args.Get("vault")) {
        if (!vault->is_string()) return refuse("BAD_ARGS", "vault must be a string");
        if (vault->as_string() != core_->vault()) return refuse("WRONG_VAULT", "the command was planned for another vault");
      }
      const Json* ops = command->Get("ops");
      if (!ops || !ops->is_array()) return refuse("BAD_ARGS", "ops is required");
      if ((!state_.Has("guardFloor") || LinkedProfiles().empty()) && !OnlyOwnTabOps(*ops)) return refuse("NOT_LINKED", "no Profile is linked");
      const std::string refused = GeneralRefusal(*ops, /*at_send=*/false);
      if (!refused.empty()) return refuse(refused);
      // The keeper decided from one reading of the row. On this sequence, before the command is queued, that row and the queue are read again: a later-format row (or any
      // other change) that arrived after configRecords answered is not overwritten. A command with no `seen` is the older shape and is not guarded.
      if (!core_->replica_) return refuse("NOT_READY");
      const std::string guard = DevGuardRefusal(args, *ops, core_->device_id(), core_->replica_->confirmed(), core_->replica_->pending());
      if (guard == "BAD_ARGS") return refuse("BAD_ARGS", "seen is not a row");
      if (!guard.empty()) return refuse(guard, "the computer record changed");
      return CanonicalJson(core_->Command(*command));
    }
    return refuse("UNKNOWN_ACTION", action);
  } catch (const ProtocolError& error) {
    return refuse(error.code());
  } catch (...) {
    return refuse("INTERNAL");
  }
}

Json DesktopReplica::Profiles() const {
  if (!Ready()) return Fail("NOT_READY");
  Json profiles = Json::MakeArray();
  for (const auto& [id, node] : ProfileNodes()) {
    if (node.type != "profile" || node.parent != "root") continue;
    Json profile = Json::MakeObject();
    profile.Set("id", id);
    profile.Set("name", Str(ParseJson(node.meta), "name"));
    profiles.Push(std::move(profile));
  }
  Json result = Ok();
  result.Set("profiles", std::move(profiles));
  return result;
}

Json DesktopReplica::BindProfile(const std::string& local_profile, const std::string& remote_profile) {
  if (!Ready() || !Id(local_profile) || !Id(remote_profile)) return Fail("BAD_PROFILE_BINDING");
  if (!Str(state_, "localProfile").empty()) {
    if (local_profile != Str(state_, "localProfile") || remote_profile != Str(state_, "remoteProfile")) {
      return Fail("PROFILE_ALREADY_BOUND");
    }
    return BoundProfilePresent() ? Ok() : Fail("PROFILE_MISSING");
  }
  try {
    const auto nodes = ProfileNodes();
    const auto found = nodes.find(remote_profile);
    if (found == nodes.end() || found->second.type != "profile" ||
        found->second.parent != "root") return Fail("PROFILE_MISSING");
    Json state = state_;
    state.Set("localProfile", local_profile);
    state.Set("remoteProfile", remote_profile);
    SaveRelationship(std::move(state));
    return Ok();
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  }
}

Json DesktopReplica::ReadProfile(const std::string& local_profile) const {
  if (!Ready() || local_profile.empty() || local_profile != Str(state_, "localProfile")) {
    return Fail("BAD_PROFILE_BINDING");
  }
  const auto nodes = ProfileNodes();
  const auto profile = nodes.find(Str(state_, "remoteProfile"));
  if (profile == nodes.end() || profile->second.type != "profile" ||
      profile->second.parent != "root") return Fail("PROFILE_MISSING");
  const std::string& id = profile->first;
  const std::string favorites = "fav:" + id;
  // Walk from the selected Profile and Favorites. Never traverse into
  // Today, Archive, splits, or another Profile.
  std::map<std::string, std::vector<std::string>> children;
  for (const auto& [child, node] : nodes) children[node.parent].push_back(child);
  Json projection = Json::MakeArray();
  std::vector<std::string> search{favorites, id};
  while (!search.empty()) {
    std::string current = std::move(search.back());
    search.pop_back();
    if (current != favorites) {
      const auto& node = nodes.at(current);
      Json item = Json::MakeObject();
      item.Set("id", current);
      item.Set("type", node.type);
      item.Set("parent", node.parent);
      item.Set("pos", node.pos);
      if (!node.meta.empty()) item.Set("meta", ParseJson(node.meta));
      if (!node.content.empty()) item.Set("content", ParseJson(node.content));
      projection.Push(std::move(item));
    }
    const auto found = children.find(current);
    if (found == children.end()) continue;
    auto& siblings = found->second;
    std::sort(siblings.begin(), siblings.end(), [&](const std::string& a, const std::string& b) {
      if (nodes.at(a).pos != nodes.at(b).pos) return nodes.at(a).pos > nodes.at(b).pos;
      return a > b;
    });
    for (const std::string& child : siblings) {
      const auto& node = nodes.at(child);
      if (node.type == "space" || node.type == "folder" || node.type == "pin") search.push_back(child);
    }
  }
  Json result = Ok();
  result.Set("profile", id);
  result.Set("cursor", core_->cursor());
  result.Set("nodes", std::move(projection));
  return result;
}

Json DesktopReplica::ConfirmProjection(const std::string& local_profile, int64_t cursor) {
  if (!Ready() || local_profile.empty() || local_profile != Str(state_, "localProfile")) return Fail("BAD_PROFILE_BINDING");
  if (!BoundProfilePresent()) return Fail("PROFILE_MISSING");
  if (cursor != core_->cursor()) return Fail("STALE_PROJECTION");
  try {
    Json state = state_;
    state.Set("appliedCursor", cursor);
    SaveRelationship(std::move(state));
    return Ok();
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  }
}

Json DesktopReplica::CapturePin(const std::string& local_profile, const std::string& event_id,
                                const std::string& parent, const std::string& url, const std::string& title) {
  if (!Ready() || local_profile.empty() || local_profile != Str(state_, "localProfile")) return Fail("BAD_PROFILE_BINDING");
  if (!Id(event_id) || url.size() > 8192 || title.size() > 16384) return Fail("BAD_EVENT");
  if (parent != "fav:" + Str(state_, "remoteProfile")) return Fail("BAD_PIN_PARENT");
  if (!BoundProfilePresent()) return Fail("PROFILE_MISSING");
  try {
    const std::string id = PinId(*crypto_, core_->device_id(), event_id);
    const auto content = PublishPinContent(url, title);
    if (!content) return Fail("BAD_PIN");
    // The receipt fingerprints only the sanitized content this event can publish.
    Json input = Json::MakeArray();
    input.Push(parent);
    input.Push(*content);
    const std::string digest = Hex(crypto_->Sha256(ToBytes(CanonicalJson(input))));
    const std::string receipt_key = "pin:" + id;
    const auto receipt = store_->GetJson(kSealedSpace, receipt_key);
    if (receipt) {
      const auto seq = core_->ids_.find(id);
      if (!receipt->is_string() || receipt->as_string() != digest || seq == core_->ids_.end()) {
        return Fail("CAPTURE_MISMATCH");
      }
      Json result = Ok();
      result.Set("id", id);
      result.Set("existing", true);
      result.Set("captureState", CaptureState(id, seq->second));
      return result;
    }
    if (Int(state_, "appliedCursor") != core_->cursor()) return Fail("STALE_PROJECTION");
    const auto nodes = HubNodes(core_->ViewJson());  // include earlier local creates when appending
    if (nodes.contains(id) || core_->ids_.contains(id)) return Fail("CAPTURE_MISMATCH");
    std::string last;
    for (const auto& [node_id, node] : nodes) {
      if (node.parent == parent && node.pos > last) last = node.pos;
    }
    const std::string suffix = Hex(crypto_->Sha256(ToBytes(core_->device_id()))).substr(0, 8);
    const std::string pos = PosBetween(last.empty() ? nullptr : &last, nullptr, suffix);
    Json create = Json::MakeObject();
    create.Set("op", "node.create");
    create.Set("id", id);
    create.Set("type", "pin");
    create.Set("parent", parent);
    create.Set("pos", pos);
    create.Set("content", *content);
    Json command = Json::MakeObject();
    command.Set("id", id);
    Json actor = Json::MakeObject();
    actor.Set("type", "user");
    command.Set("actor", std::move(actor));
    Json ops = Json::MakeArray();
    ops.Push(std::move(create));
    command.Set("ops", std::move(ops));
    const DeviceCore::CaptureReceipt capture{kSealedSpace, receipt_key, Json(digest)};
    Json result = core_->CommandWithReceipt(command, &capture);
    if (True(result, "ok")) {
      result.Set("id", id);
      result.Set("captureState", "queued");
    }
    return result;
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  }
}

}  // namespace crescent::sync

// ---- Moving the Hub (SPEC 8.9) ----
namespace crescent::sync {

Json DesktopReplica::HubCall(const std::string& method, const std::string& target, const std::string& body_json) {
  if (!Ready() || !client_) return Fail("NOT_READY");
  try {
    if (body_json.empty()) return client_->Call(method, target, nullptr);
    const Json body = ParseJson(body_json);
    return client_->Call(method, target, &body);
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  }
}

Json DesktopReplica::CopyHubFiles(BlobStore* into, int max) {
  if (!Ready() || !client_ || !into) return Fail("NOT_READY");
  try {
    const Json listed = client_->ListFiles();
    if (!True(listed, "ok")) return listed;
    int64_t total = 0, have = 0, fetched = 0;
    for (const Json& file : listed.Get("blobs")->items()) {
      ++total;
      const std::string hash = Str(file, "hash");
      if (into->Has(hash)) { ++have; continue; }
      if (fetched >= max) continue;
      Bytes sealed;
      const Json got = client_->GetFile(hash, &sealed);
      if (!True(got, "ok")) return got;
      if (!into->Put(hash, sealed)) return Fail("STORAGE_FULL");
      ++fetched; ++have;
    }
    Json r = Ok();
    r.Set("total", total); r.Set("have", have); r.Set("complete", have == total);
    return r;
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  }
}

Json DesktopReplica::StageFromHub(const crescent_crypto* crypto_table, const crescent_store* device_store, const crescent_store* replica_store, const Bytes& scalar,
                                  const Json& move_record, const DesktopHubRoute& route, const std::vector<std::pair<std::string, std::string>>& links, int64_t now) {
  try {
    if (!crypto_table || !device_store || !replica_store) return Fail("BAD_CONFIG");
    const Crypto crypto(crypto_table);
    const Store device(device_store), replica(replica_store);
    for (const char* space : {"core.meta", "core.state", "core.keys", "core.chain", "core.pending", "core.ids", "core.pairings", "core.snapshot", kSealedSpace}) {
      if (!replica.Scan(space).empty()) return Fail("STORES_NOT_EMPTY");
    }
    if (!DesktopHub::ValidScalar(scalar)) return Fail("KEY_MISMATCH");
    DeviceCore core(crypto_table, device_store);
    if (core.vault().empty() || !core.hub_public_key().empty()) return Fail("NOT_READY");
    KeyPair key = crypto.ImportScalar(scalar);
    const bool same = DeviceIdOf(crypto, key.public_key) == core.device_id();
    crypto.Release(key.handle);
    if (!same) return Fail("KEY_MISMATCH");
    const Json status = core.Status();
    if (Str(status, "role") != "member") return Fail("NOT_READY");
    if (Int(status, "pending") != 0 || Int(status, "outbox") != 0) return Fail("UNSENT_CHANGES");
    const Json waiting = core.PendingMembership();
    if ((waiting.Get("record") && !waiting.Get("record")->is_null()) || (waiting.Get("kit") && !waiting.Get("kit")->is_null())) return Fail("PENDING_MEMBERSHIP");
    const std::optional<Json> meta = device.GetJson("core.meta", "state");
    if (!meta) return Fail("NOT_READY");
    HubMoveAccepted accepted;
    try {
      // (This core has no key set: it is only read. Its public key is the one its meta holds, which the scalar was checked against above.)
      accepted = VerifyHubMoves(crypto, core.chain_records(), DecodeBase64(Str(*meta, "publicKey"), 65, 65), core.hub_move_index(), core.hub_move_hash(), {move_record});
    } catch (const ProtocolError& e) {
      if (e.code() == "CRYPTO" || e.code() == "STORAGE") throw;
      return Fail(e.code() == "NOT_THIS_HUB" ? "BAD_HUB_MOVE" : e.code());
    }
    Json state = Json::MakeObject();
    state.Set("version", 2);
    state.Set("device", core.device_id());
    state.Set("scalar", Base64(scalar));
    state.Set("vault", core.vault());
    state.Set("hubKey", Base64(accepted.hub_key));
    state.Set("appliedCursor", -1);
    state.Set("host", route.Host());
    state.Set("port", static_cast<int64_t>(route.port));
    state.Set("enrolled", true);
    state.Set("routeVerified", true);
    state.Set("lastSuccess", now);
    state.Set("guardFloor", std::max<int64_t>(0, Int(*meta, "nextDeviceSeq") - 1));
    Json list = Json::MakeArray();
    for (const auto& link : links) {
      Json one = Json::MakeObject();
      one.Set("local", link.first); one.Set("remote", link.second);
      list.Push(std::move(one));
    }
    state.Set("links", std::move(list));
    replica.Begin();
    try {
      for (const char* space : {"core.state", "core.chain", "core.keys", "core.ids"}) {
        for (const auto& kv : device.Scan(space)) replica.Put(space, kv.first, kv.second);
      }
      Json next = *meta;
      next.Set("hubKey", Base64(accepted.hub_key));
      next.Set("hubMoveIndex", accepted.index);
      next.Set("hubMoveHash", accepted.hash);
      next.Set("rebaseAfterMove", false);
      next.Set("phonePairing", Json());
      replica.PutJson("core.meta", "state", next);
      replica.PutJson(kSealedSpace, kRelationshipKey, state);
      replica.Commit();
    } catch (...) {
      replica.Rollback();
      throw;
    }
    return Ok();
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  } catch (const std::exception& e) {
    return Fail("INTERNAL");
  } catch (...) {
    return Fail("INTERNAL");
  }
}

}  // namespace crescent::sync
