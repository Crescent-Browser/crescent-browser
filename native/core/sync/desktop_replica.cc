// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/desktop_replica.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <functional>
#include <utility>

#include "native/core/sync/desktop.h"
#include "native/core/sync/envelope.h"
#include "native/core/sync/hosting_transfer.h"
#include "native/core/sync/pairing.h"
#include "native/core/sync/pos.h"
#include "native/core/sync/dev_record.h"
#include "native/core/sync/icon_sync.h"
#include "native/core/sync/look_sync.h"
#include "native/core/sync/theme_sync.h"
#include "native/core/sync/transport.h"

namespace crescent::sync {
namespace {

constexpr char kRelationshipKey[] = "relationship";
constexpr char kHostedProfileCommand[] = "hosted-initial-profile";
constexpr std::string_view kHostedAdditionalProfile = "hosted-add-profile-";

std::string HostedProfileCommandId(const Crypto& crypto, const std::string& remote) {
  return std::string(kHostedAdditionalProfile) + Hex(crypto.Sha256(ToBytes(remote)));
}

// What the hosted service said no to (ENTITLEMENT_INACTIVE, DEVICE_LIMIT, ..), so the host can say what happened. Only a signed answer carries a
// body; anything else is what HubClient says about it (UNAVAILABLE, or UNAUTHORIZED for a device the service does not take).
std::string RefusalCode(const Json& answer) {
  const Json* body = answer.Get("body");
  const Json* error = body && body->is_object() ? body->Get("error") : answer.Get("error");
  return error && error->is_string() && !error->as_string().empty() ? error->as_string() : "UNAVAILABLE";
}

// A sync that did not finish: its own refusal, what stopped the outbox (unsent commands stay queued), or UNAVAILABLE.
std::string SyncRefusal(const Json& result) {
  const Json* stopped = result.Get("stopped");
  const Json& from = stopped && stopped->is_object() ? *stopped : result;
  const Json* error = from.Get("error");
  return error && error->is_string() && !error->as_string().empty() ? error->as_string() : "UNAVAILABLE";
}

std::string HostedProfileReceipt(const std::string& remote) {
  return "hosted-profile:" + remote;
}

Json Ok() {
  Json result = Json::MakeObject();
  result.Set("ok", true);
  return result;
}

// The key the handovers after number `after` lead to from `pinned`, by their two transport signatures alone: what receipts prove without the chain under them.
Bytes KeyHandedTo(const Crypto& crypto, Bytes pinned, int64_t after, const Json& receipts) {
  for (const Json& receipt : receipts.items()) {
    const Json* payload = receipt.is_object() ? receipt.Get("payload") : nullptr;
    const Json* index = payload && payload->is_object() ? payload->Get("index") : nullptr;
    const Json* source = payload && payload->is_object() ? payload->Get("source") : nullptr;
    if (!index || !index->is_int() || index->as_int() <= after || !source || !source->is_string() || source->as_string() != Base64(pinned)) continue;
    pinned = VerifyHostingReceiptAuthorities(crypto, receipt).destination;
  }
  return pinned;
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
  if (!config_.crypto || !config_.store || (!config_.transport && !config_.hosted_transport) || !config_.now) return Fail("BAD_CONFIG");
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
      const bool hosted = static_cast<bool>(config_.hosted_transport);
      if (hosted != True(state_, "hosted") || (hosted && Str(state_, "realm") != config_.hosted_realm) ||
          (version != 1 && version != 2) || (!hosted && !route_) || !LoadIdentity()) {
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
  const std::string vault = Str(state_, "vault");
  const bool hosted = True(state_, "hosted");
  const bool founder = hosted && True(state_, "founder");
  const Bytes hub_key = Str(state_, "hubKey").empty()
      ? Bytes() : DecodeBase64(Str(state_, "hubKey"), 65, 65);
  if (!DesktopHub::ValidScalar(scalar) ||
      ((!hosted || !vault.empty() || !hub_key.empty()) &&
       (!Id22Ok(vault) || !crypto_->ValidPublicKey(hub_key)))) return false;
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
  // A library on Crescent Cloud keeps the record its sweep is reported from (sweep_report.h).
  if (hosted) core_->set_record(&sweep_record_);
  core_->set_rows(&entry_rows_);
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
  } else if ((!vault.empty() && core_->vault() != vault) || (!founder && core_->hub_public_key() != hub_key) ||
             (founder && !core_->hub_public_key().empty()) || (role != "member" && role != "revoked")) {
    return false;
  }
  ConfigureClient();
  return true;
}

std::string DesktopReplica::HostedPrefix() const {
  const std::string vault = Str(state_, "vault");
  return vault.empty() ? std::string() : "/v2/vaults/" + vault;
}

void DesktopReplica::ConfigureClient() {
  const bool hosted = True(state_, "hosted");
  client_.reset();
  if (hosted && HostedPrefix().empty()) return;
  client_ = std::make_unique<HubClient>(
      crypto_.get(), core_.get(), [this](const HttpRequest& request) { return SendWithFallback(request); },
      config_.now, hosted ? HostedPrefix() : std::string(),
      hosted ? DecodeBase64(Str(state_, "hubKey"), 65, 65) : Bytes());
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
  else if (!core_->vault().empty() && (!True(state_, "hosted") || True(state_, "enrolled"))) {
    if (!status.Get("blocked")->is_null()) phase = "blocked";
    else if (True(status, "needsBootstrap")) phase = "bootstrap";
    else if (True(state_, "founder") && LinkedProfiles().empty()) phase = "hostedSetup";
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
  if (!Str(state_, "hubKey").empty()) {
    result.Set("hubPublicKey", Str(state_, "hubKey"));  // public; the hosted socket's owner reopens it when this changes
    result.Set("hubDevice", DeviceIdOf(*crypto_, DecodeBase64(Str(state_, "hubKey"), 65, 65)));
  }
  // What the Hub's Bonjour TXT carries for this vault (`vh`) and this Hub (`h`): a discovery takes a service for a candidate only when both match (transport.h: BonjourTxt). Not secret; anyone on the network sees them.
  result.Set("bonjourHint", BonjourHint(*crypto_, Str(state_, "vault")));
  if (route_) {
    result.Set("host", route_->Host());
    result.Set("port", static_cast<int64_t>(route_->port));
  }
  result.Set("hosted", True(state_, "hosted"));
  result.Set("hostedFounder", True(state_, "founder"));
  result.Set("hostedRecoverySaved", True(state_, "recoverySaved"));
  result.Set("hostedKitWaiting", KitWaiting());
  result.Set("routeVerified", True(state_, "routeVerified"));
  if (!stopped_.empty()) result.Set("stopped", stopped_);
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
  if (True(state_, "hosted")) {
    const std::string prefix = HostedPrefix();
    if (prefix.empty() || request.target.compare(0, prefix.size(), prefix) != 0 ||
        request.target.compare(prefix.size(), 4, "/v2/") != 0) return {.status = 0, .headers = {}, .body = {}};
    HttpRequest inner = request;
    inner.target.erase(0, prefix.size());
    if (inner.method == "POST" && inner.target == "/v2/ops") {
      push_refusal_ = PushRefusal(inner);
      if (!push_refusal_.empty()) return {.status = 0, .headers = {}, .body = {}};
    }
    HttpResponse response = config_.hosted_transport(request);
    if (response.body.size() > ResponseBodyLimit(inner.target)) return {.status = 0, .headers = {}, .body = {}};
    return response;
  }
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

// A signed refusal means the record is not in the journal and never will be as it is: it is dropped, so a later approval starts clean (a full
// vault would otherwise answer BUSY for every other computer). No signed answer: it may have landed, so it is kept and sent again.
Json DesktopReplica::MembershipRefused(const Json& answer) {
  const Json* body = answer.Get("body");
  if (body && body->is_object()) core_->CancelMembership();
  return Fail(RefusalCode(answer));
}

Json DesktopReplica::HostedPrepare(bool founder) {
  if (!core_) {
    Bytes scalar;
    for (int i = 0; i < 16 && !DesktopHub::ValidScalar(scalar); ++i)
      scalar = crypto_->Random(32);
    if (!DesktopHub::ValidScalar(scalar)) return Fail("CRYPTO");
    const KeyPair key = crypto_->ImportScalar(scalar);
    Json state = Json::MakeObject();
    state.Set("version", 2);
    state.Set("device", DeviceIdOf(*crypto_, key.public_key));
    crypto_->Release(key.handle);
    state.Set("scalar", Base64(scalar));
    state.Set("appliedCursor", -1);
    state.Set("hosted", true);
    state.Set("realm", config_.hosted_realm);
    state.Set("founder", founder);
    state.Set("enrollmentNonce", Hex(crypto_->Random(16)));
    SaveRelationship(std::move(state));
    if (!LoadIdentity()) {
      opened_ = false;
      return Fail("RELATIONSHIP_MISMATCH");
    }
  }
  Json result = Ok();
  if (True(state_, "founder")) {
    if (const auto record = core_->FoundingRecord())
      result.Set("record", *record);
    else if (core_->vault().empty())
      result = core_->CreateVault();
    if (!True(result, "ok")) return result;
    result.Set("vault", core_->vault());
  }
  result.Set("founder", True(state_, "founder"));
  result.Set("enrolled", True(state_, "enrolled"));
  result.Set("device", core_->device_id());
  result.Set("publicKey", Base64(core_->public_key()));
  result.Set("nonce", Str(state_, "enrollmentNonce"));
  return result;
}

Json DesktopReplica::HostedBind(const Json& grant) {
  const std::string vault = Str(grant, "vault");
  const std::string key = Str(grant, "hubPublicKey");
  if (!core_ || !Id22Ok(vault) ||
      !crypto_->ValidPublicKey(DecodeBase64(key, 65, 65))) return Fail("BAD_BINDING");
  if ((!Str(state_, "vault").empty() && Str(state_, "vault") != vault) ||
      (!Str(state_, "hubKey").empty() && Str(state_, "hubKey") != key) ||
      (True(state_, "founder") && core_->vault() != vault)) {
    return Fail("RELATIONSHIP_MISMATCH");
  }
  if (Str(state_, "vault") == vault && Str(state_, "hubKey") == key) return Ok();
  Json state = state_;
  state.Set("vault", vault);
  state.Set("hubKey", key);
  SaveRelationship(std::move(state));
  ConfigureClient();
  return Ok();
}

Json DesktopReplica::HostedSetup(const Json& profile) {
  if (!client_ || !True(state_, "founder")) return Fail("NOT_READY");
  if (const auto record = core_->FoundingRecord()) {
    // If the service accepted this record before a crash, pull it first.
    const Json pulled = client_->Sync(false);
    if (!True(pulled, "ok")) {
      const Json answer = client_->Call("POST", "/v2/vault", &*record);
      const int64_t status = Int(answer, "status");
      if (status != 200 && status != 201 && status != 409) return Fail(RefusalCode(answer));
    }
  }
  Json result = SyncPull();
  if (!True(result, "ok") || !True(result, "complete") || core_->cursor() < 1)
    return Fail(SyncRefusal(result));

  if (True(state_, "recoverySaved")) {
    // Clear the locally sealed copy only after the acknowledgement is durable.
    result = core_->ConfirmKitSaved();
    if (!True(result, "ok")) return result;
  } else {
    // The vault always gets a Recovery Kit, and the person is not stopped for it: its code stays sealed on this computer until they save it from Settings
    // (`recoveryKit`, then `confirmKit`), if they want to.
    Json pending = core_->PendingMembership();
    const Json* kit = pending.Get("kit");
    if (!kit || kit->is_null()) {
      const Json created = core_->CreateRecoveryKit();
      if (!True(created, "ok")) return created;
      pending = core_->PendingMembership();
    }
    const Json* record = pending.Get("record");
    if (record && !record->is_null()) {
      const Json answer = client_->Call("POST", "/v2/members", record);
      if (Int(answer, "status") != 200) return MembershipRefused(answer);
      result = client_->Sync(false);
      if (!True(result, "ok") || !True(result, "complete") ||
          !core_->PendingMembership().Get("record")->is_null()) return Fail(SyncRefusal(result));
    }
  }

  if (!LinkedProfiles().empty()) return Ok();
  const std::string local = Str(profile, "local");
  const std::string remote = Str(profile, "profile");
  const std::string name = Str(profile, "name");
  if (!LocalNameOk(local) || !Id(remote) || name.empty() || name.size() > 192)
    return Fail("BAD_PROFILE_BINDING");
  if (!core_->ids_.contains(kHostedProfileCommand)) {
    Json create = Json::MakeObject();
    create.Set("op", "node.create"); create.Set("id", remote);
    create.Set("type", "profile"); create.Set("parent", "root");
    create.Set("pos", PosBetween(nullptr, nullptr, "cloud"));
    Json metadata = Json::MakeObject();
    metadata.Set("name", name); create.Set("meta", metadata);
    Json setting = Json::MakeObject();
    setting.Set("op", "collection.put"); setting.Set("collection", "settings");
    setting.Set("key", kHubMacKey); setting.Set("scope", "all");
    Json value = Json::MakeObject();
    value.Set("v", 1); value.Set("profile", remote); value.Set("name", "Crescent Cloud");
    setting.Set("value", std::move(value));
    Json ops = Json::MakeArray();
    ops.Push(std::move(create)); ops.Push(std::move(setting));
    Json command = Json::MakeObject();
    command.Set("id", kHostedProfileCommand);
    Json actor = Json::MakeObject();
    actor.Set("type", "user");
    command.Set("actor", std::move(actor));
    command.Set("ops", std::move(ops));
    result = core_->Command(command);
    if (!True(result, "ok")) return result;
  }
  result = Sync();
  if (!True(result, "ok") || !True(result, "complete")) return Fail(SyncRefusal(result));
  return LinkProfile(local, remote);
}

Json DesktopReplica::HostedAddProfile(const Json& profile) {
  if (!Ready() || LinkedProfiles().empty()) return Fail("NOT_READY");
  const std::string local = Str(profile, "local");
  const std::string remote = Str(profile, "profile");
  const std::string name = Str(profile, "name");
  if (!LocalNameOk(local) || !Id(remote) || name.empty() || name.size() > 192)
    return Fail("BAD_PROFILE_BINDING");
  for (const Link& link : LinkedProfiles()) {
    if (link.local == local && link.remote == remote) return Ok();
    if (link.local == local || link.remote == remote) return Fail("ALREADY_LINKED");
  }
  const std::string receipt_key = HostedProfileReceipt(remote);
  const auto receipt = store_->GetJson(kSealedSpace, receipt_key);
  if (receipt && (!receipt->is_string() || receipt->as_string() != local))
    return Fail("ALREADY_LINKED");
  if (!receipt) {
    const auto nodes = HubNodes(core_->ViewJson());
    if (nodes.contains(remote)) return Fail("ALREADY_LINKED");
    std::string last;
    for (const auto& [id, node] : nodes) {
      if (node.parent == "root" && node.pos > last) last = node.pos;
    }
    const std::string suffix = Hex(crypto_->Sha256(ToBytes(core_->device_id()))).substr(0, 8);
    Json create = Json::MakeObject();
    create.Set("op", "node.create");
    create.Set("id", remote);
    create.Set("type", "profile");
    create.Set("parent", "root");
    create.Set("pos", PosBetween(last.empty() ? nullptr : &last, nullptr, suffix));
    Json meta = Json::MakeObject();
    meta.Set("name", name);
    create.Set("meta", std::move(meta));
    Json actor = Json::MakeObject();
    actor.Set("type", "user");
    Json ops = Json::MakeArray();
    ops.Push(std::move(create));
    Json command = Json::MakeObject();
    command.Set("id", HostedProfileCommandId(*crypto_, remote));
    command.Set("actor", std::move(actor));
    command.Set("ops", std::move(ops));
    const DeviceCore::CaptureReceipt source{kSealedSpace, receipt_key, Json(local)};
    const Json queued = core_->CommandWithReceipt(command, &source);
    if (!True(queued, "ok")) return queued;
  }
  const Json synced = Sync();
  if (!True(synced, "ok") || !True(synced, "complete")) {
    Json result = Ok();
    result.Set("queued", true);
    result.Set("reason", SyncRefusal(synced));
    return result;
  }
  return LinkProfile(local, remote);
}

// The code of the Recovery Kit made with the vault is still here, and the kit is a way back in (the journal holds its record).
bool DesktopReplica::KitWaiting() const {
  if (!core_ || core_->vault().empty() || !True(state_, "hosted") || !True(state_, "founder") || True(state_, "recoverySaved")) return false;
  const Json pending = core_->PendingMembership();
  return pending.Get("kit")->is_object() && pending.Get("record")->is_null();
}

// Any computer that is in the vault lets another one in: the accounts service tells it only of computers signed in to this account.
Json DesktopReplica::HostedApprove(const Json& request) {
  if (!Ready() || !client_ || !True(state_, "hosted") || !True(state_, "enrolled") || LinkedProfiles().empty()) return Fail("NOT_READY");
  const std::string device = Str(request, "device");
  const Bytes key = DecodeBase64(Str(request, "publicKey"), 65, 65);
  if (!crypto_->ValidPublicKey(key) || device != DeviceIdOf(*crypto_, key) ||
      device == core_->device_id()) return Fail("BAD_BINDING");
  const Json answer = LetIn(device, key);
  // Two computers let the same one in, or two different ones, at the same moment: the journal took the other's record first, so this one no longer fits. Once more, on top of it.
  const std::string refused = Str(answer, "error");
  return refused == "BAD_CHAIN" || refused == "BAD_MEMBERSHIP" ? LetIn(device, key) : answer;
}

Json DesktopReplica::LetIn(const std::string& device, const Bytes& key) {
  const Json pulled = client_->Sync(false);
  if (!True(pulled, "ok") || !True(pulled, "complete")) return Fail(SyncRefusal(pulled));
  const Chain chain = core_->KnownChain();
  const auto existing = chain.members.find(device);
  Json record;
  if (existing != chain.members.end()) {
    // Another computer let it in first: this one's own record for it, if it still waits, can never be taken (the pull above clears a record that was).
    const Json pending = core_->PendingMembership();
    const Json* inflight = pending.Get("record");
    if (inflight && !inflight->is_null() && Str(*inflight, "type") == "member.add" && Str(*inflight, "device") == device) core_->CancelMembership();
    if (!existing->second.active || existing->second.role != "member" ||
        existing->second.public_key != key) return Fail("BAD_MEMBERSHIP");
    for (const Json& entry : core_->chain_records())
      if (Str(entry, "type") == "member.add" && Str(entry, "device") == device) record = entry;
  } else {
    const Json pending = core_->PendingMembership();
    const Json* inflight = pending.Get("record");
    const bool resubmit = inflight && !inflight->is_null() &&
        Str(*inflight, "type") == "member.add" && Str(*inflight, "device") == device;
    // An approval of another computer that never reached the journal (the pull above would have cleared it): it is given up.
    if (!resubmit && inflight && !inflight->is_null()) core_->CancelMembership();
    if (resubmit) {
      record = *inflight;
    } else {
      AddParams p;
      p.vault = chain.vault;
      p.prev = core_->chain_records().back();
      p.index = chain.index + 1;
      p.epoch = chain.epoch;
      p.signer = core_->key_;
      p.public_key = key;
      p.vault_key = core_->VaultKey(chain.epoch);
      record = AddRecord(*crypto_, p);
      ApplyRecord(*crypto_, &chain, record);
      core_->member_in_flight_ = record;
      core_->mutated_ = true;
      try { core_->Save(); } catch (...) { core_->Reload(); throw; }
    }
    Json answer = client_->Call("POST", "/v2/members", &record);
    if (RefusalCode(answer) == "SNAPSHOT_REQUIRED") {
      const Json snapshot = client_->PutSnapshot();
      if (!True(snapshot, "ok")) return Fail(RefusalCode(snapshot));
      answer = client_->Call("POST", "/v2/members", &record);
    }
    if (Int(answer, "status") != 200) return MembershipRefused(answer);
    const Json observed = client_->Sync(false);
    if (!True(observed, "ok") || !True(observed, "complete")) return Fail(SyncRefusal(observed));
  }
  if (record.is_null()) return Fail("BAD_MEMBERSHIP");
  Json membership = Json::MakeArray();
  bool found = false;
  for (const Json& entry : core_->chain_records()) {
    membership.Push(entry);
    if (RecordHash(*crypto_, entry) == RecordHash(*crypto_, record)) {
      found = true;
      break;
    }
  }
  if (!found) return Fail("UNAVAILABLE");
  Json result = Ok();
  result.Set("record", std::move(record));
  result.Set("membership", std::move(membership));
  return result;
}

Json DesktopReplica::HostedHeld() const {
  if (!core_ || !client_ || core_->vault().empty()) return Fail("NOT_READY");
  Json membership = Json::MakeArray();
  for (const Json& entry : core_->chain_records()) membership.Push(entry);
  Json result = Ok();
  result.Set("membership", std::move(membership));
  result.Set("head", core_->cursor());
  return result;
}

Json DesktopReplica::HostedHomeIntent(const Json& arguments) {
  if (!core_ || !client_ || core_->vault().empty()) return Fail("NOT_READY");
  const Json* previous = arguments.Get("previous");
  const Json* files = arguments.Get("files");
  if (!previous || !previous->is_object() || !files || !files->is_array()) return Fail("BAD_REQUEST");
  // Where the receipt chain stands: the receipt the vault last moved by, or none, for a vault that was made at the service and never moved (index 0, the zero hash).
  const int64_t index = Int(*previous, "index");
  const std::string hash = Str(*previous, "hash");
  if (index < 0 || hash.size() != 64 || hash.find_first_not_of("0123456789abcdef") != std::string::npos || (index == 0) != (hash == kZeroHash))
    return Fail("BAD_REQUEST");
  // The move home stages from this replica, so it must hold everything the checkpoint covers.
  const Json observed = client_->Sync(false);
  if (!True(observed, "ok") || !True(observed, "complete")) return Fail(SyncRefusal(observed));
  const Json status = core_->Status();
  if (Str(status, "role") != "member" || True(status, "memberInFlight") || True(status, "kitUnconfirmed")) return Fail("NOT_READY");
  const Json made = core_->Snapshot();
  if (!True(made, "ok")) return Fail(Str(made, "error"));
  Json checkpoint = *made.Get("snapshot");
  const Json answer = client_->Call("PUT", "/v2/snapshot", &checkpoint);
  if (Int(answer, "status") != 200) return Fail(RefusalCode(answer));
  // The service keeps the first checkpoint it took of a head: one of an earlier try whose answer was lost, or another device's. The pause holds the consent to that one.
  const Json* taken = answer.Get("body");
  if (taken && taken->Get("stored") && !True(*taken, "stored")) {
    const Json kept = client_->Call("GET", "/v2/snapshot", nullptr);
    if (Int(kept, "status") != 200 || !kept.Get("body")) return Fail(RefusalCode(kept));
    if (Int(*kept.Get("body"), "upTo") != Int(checkpoint, "upTo")) return Fail("NOT_READY");
    checkpoint = *kept.Get("body");
  }
  HostingIntentFields fields;
  fields.source = DecodeBase64(Str(state_, "hubKey"), 65, 65);
  fields.destination = core_->public_key();
  fields.member = core_->device_id();
  fields.move_id = Str(arguments, "moveId");
  fields.member_key = core_->key_;
  fields.previous = {index, hash};
  Json result = HostedHeld();
  fields.membership = *result.Get("membership");
  fields.checkpoint = std::move(checkpoint);
  fields.files = *files;
  result.Set("intent", AuthorizeHostingTransfer(*crypto_, fields));
  result.Set("checkpoint", std::move(fields.checkpoint));
  result.Erase("head");
  return result;
}

// Every transfer needs an active Recovery Kit (hosting_transfer.h). The vault of a plan that ended may have none, and only the member booked to take it home may add
// one then, after it stored the checkpoint of the head.
Json DesktopReplica::HostedRepairKit() {
  if (!core_ || !client_ || core_->vault().empty()) return Fail("NOT_READY");
  auto has_kit = [this] {
    const Json members = ActiveMembers(core_->chain_records());
    for (const Json& member : members.items())
      if (Str(member, "role") == "recovery") return true;
    return false;
  };
  Json result = SyncPull();
  if (!True(result, "ok") || !True(result, "complete")) return Fail(SyncRefusal(result));
  Json pending = core_->PendingMembership();
  const Json* kit = pending.Get("kit");
  const bool shown = kit && !kit->is_null();
  if (!shown && has_kit()) {
    result = Ok();
    result.Set("needed", false);
    return result;
  }
  if (!shown) {
    if (True(core_->Status(), "memberInFlight")) return Fail("NOT_READY");
    const Json made = core_->Snapshot();
    if (!True(made, "ok")) return Fail(Str(made, "error"));
    const Json stored = client_->Call("PUT", "/v2/snapshot", made.Get("snapshot"));
    if (Int(stored, "status") != 200) return Fail(RefusalCode(stored));
    const Json created = core_->CreateRecoveryKit();
    if (!True(created, "ok")) return created;
    pending = core_->PendingMembership();
    kit = pending.Get("kit");
    if (!kit || kit->is_null()) return Fail("NOT_READY");
  }
  const Json code = *kit;
  const Json* record = pending.Get("record");
  if (record && !record->is_null()) {
    const Json answer = client_->Call("POST", "/v2/members", record);
    if (Int(answer, "status") != 200) return MembershipRefused(answer);
    result = SyncPull();
    if (!True(result, "ok") || !True(result, "complete") || !core_->PendingMembership().Get("record")->is_null())
      return Fail(SyncRefusal(result));
  }
  result = Ok();
  result.Set("needed", true);
  result.Set("kit", code);
  return result;
}

Json DesktopReplica::FollowHosting(const Json& receipts, const Json& membership, const std::string& realm, const std::string& host, int64_t port) {
  if (!opened_ || !core_ || core_->vault().empty() || !True(state_, "enrolled") || !membership.is_array()) return Fail("NOT_READY");
  try {
    // (The relationship's pin, not the core's: the founder of a vault made at the service holds none in the core.)
    const Json answer = core_->FollowHosting(DecodeBase64(Str(state_, "hubKey"), 65, 65), receipts, membership.items(), [&](const Json& moved) {
      Json state = state_;
      state.Set("hubKey", Str(moved, "hubPublicKey"));
      state.Set("founder", false);
      for (const char* key : {"host", "port", "vpnHost", "vpnPort", "vpnVerified", "invitationExpires", "hosted", "realm"}) state.Erase(key);
      if (Str(moved, "to") == "cloud") {
        if (realm.empty()) throw ProtocolError("BAD_REQUEST", "no service realm");
        state.Set("hosted", true);
        state.Set("realm", realm);
      } else {
        const auto route = DesktopHubRoute::Parse(host, port, config_.allow_loopback);
        if (!route) throw ProtocolError("NO_PRIVATE_ROUTE", "no address of the computer that has the vault");
        state.Set("host", route->Host());
        state.Set("port", static_cast<int64_t>(route->port));
        state.Set("routeVerified", false);  // until something the new Hub signed comes from there
      }
      Json history = Json::MakeObject();  // the vault has been on the hosted service: it never moves between computers directly again (SPEC 8.9)
      history.Set("history", true);
      history.Set("receipt", receipts.items().back());
      return std::vector<DeviceCore::CaptureReceipt>{{kSealedSpace, kRelationshipKey, std::move(state)}, {kSealedSpace, kHostingKey, std::move(history)}};
    });
    if (True(answer, "moved")) opened_ = false;
    return answer;
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  } catch (const std::exception&) {
    return Fail("INTERNAL");
  }
}

Json DesktopReplica::ChainAt(const Transport& send, bool hosted, const Json& receipts) {
  if (!opened_ || !core_ || core_->vault().empty() || !send) return Fail("NOT_READY");
  if (!EditableRole(core_.get())) return Fail("DEVICE_REVOKED");
  try {
    HubClient place(crypto_.get(), core_.get(), send, config_.now, hosted ? HostedPrefix() : std::string());
    const HttpRequest request = place.HandoverRequest();
    const HttpResponse response = send(request);
    if (response.status == 0) return Fail("UNAVAILABLE");
    // No signature of a chain is looked at: the key pinned here is the old place's. The chain says who signed each of its records, and FollowHosting checks that.
    const Json body = ParseJson(response.body);
    const Json* membership = body.Get("membership");
    if (response.status != 200 || !membership || !membership->is_array()) {
      const std::string code = RefusalCode(body);
      if (code != "DEVICE_REVOKED" || !receipts.is_array() || receipts.items().empty()) return Fail(code);
      // "You were removed" would sign this computer out, so it is believed only from the computer or service that holds the library now.
      const auto history = store_->GetJson(kSealedSpace, kHostingKey);
      const Json* last = history ? history->Get("receipt") : nullptr;
      const Json* seen = last && last->is_object() ? last->Get("payload") : nullptr;
      const Bytes key = KeyHandedTo(*crypto_, DecodeBase64(Str(state_, "hubKey"), 65, 65), seen ? Int(*seen, "index") : 0, receipts);
      const auto asked = request.headers.find("Crescent-Signature");
      std::string signature;
      for (const auto& header : response.headers) {
        std::string name = header.first;
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (name == "crescent-hub-signature") signature = header.second;
      }
      if (asked == request.headers.end() || !VerifyResponse(*crypto_, key, ResponseParts{asked->second, response.status, ToBytes(response.body)}, signature)) return Fail("UNAVAILABLE");
      core_->OutboxResult("", body);
      return Fail(code);
    }
    Json result = Ok();
    result.Set("membership", *membership);
    return result;
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  }
}

Json DesktopReplica::WithDeviceKey(const std::function<Json(const KeyPair& key, const std::string& device)>& use) {
  if (opened_ && core_ && client_ && True(state_, "hosted") && !core_->vault().empty() && !EditableRole(core_.get())) return Fail("DEVICE_REVOKED");
  return WithMoveKey(use);
}

Json DesktopReplica::WithMoveKey(const std::function<Json(const KeyPair& key, const std::string& device)>& use) {
  if (!opened_ || !core_ || !client_ || core_->vault().empty() || !True(state_, "hosted")) return Fail("NOT_READY");
  try {
    return use(KeyPair{core_->key_handle(), core_->public_key()}, core_->device_id());
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  }
}

Json DesktopReplica::HostedFiles() {
  if (!opened_ || !client_ || core_->vault().empty() || !True(state_, "hosted")) return Fail("NOT_READY");
  try {
    return client_->ListFiles();
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  }
}

Json DesktopReplica::HostedFile(const std::string& hash, Bytes* sealed) {
  if (!opened_ || !client_ || core_->vault().empty() || !True(state_, "hosted")) return Fail("NOT_READY");
  try {
    return client_->GetFile(hash, sealed);
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  }
}

// Tells the vault which of its saved-page files nothing names (SPEC 8.8). Only a member that is enrolled and level reports; whatever the vault answers, sync goes on as it was.
Json DesktopReplica::HostedSweep() {
  if (!client_ || !core_ || core_->vault().empty() || !True(state_, "hosted") || !True(state_, "enrolled")) return Fail("NOT_READY");
  if (!EditableRole(core_.get())) return Fail("DEVICE_REVOKED");
  return SweepRound({.client = client_.get(), .core = core_.get(), .store = store_.get(), .now_ms = config_.now(), .files = config_.files});
}

Json DesktopReplica::Hosted(const std::string& action, const Json& arguments) {
  if (!opened_ || !config_.hosted_transport) return Fail("NOT_READY");
  try {
    if (action == "sweep") return HostedSweep();
    if (action == "held") return HostedHeld();
    if (action == "homeIntent") return HostedHomeIntent(arguments);
    if (action == "repairKit") return HostedRepairKit();
    if (action == "confirmRepairKit") {
      // Only once the journal holds the Kit's record: until then the code is not a way back in.
      if (!core_ || !core_->PendingMembership().Get("record")->is_null()) return Fail("NOT_READY");
      return core_->ConfirmKitSaved();
    }
    if (action == "prepare") return HostedPrepare(True(arguments, "founder"));
    if (action == "proof") {
      if (!core_ || !True(state_, "founder")) return Fail("NOT_READY");
      const auto record = core_->FoundingRecord();
      if (!record) return Fail("NOT_READY");
      const Bytes claim = HostedClaimBytes(Str(arguments, "account"), Str(arguments, "installation"), core_->vault());
      Json result = Ok();
      result.Set("record", *record);
      result.Set("proof", Base64(crypto_->Sign(core_->key_handle(), claim)));
      return result;
    }
    if (action == "bind") return HostedBind(arguments);
    if (action == "setup") return HostedSetup(arguments);
    if (action == "approve") return HostedApprove(arguments);
    if (action == "addProfile") return HostedAddProfile(arguments);
    if (action == "recoveryKit") {
      if (!KitWaiting()) return Fail("NOT_READY");
      Json result = Ok();
      result.Set("kit", *core_->PendingMembership().Get("kit"));
      return result;
    }
    if (action == "confirmKit") {
      if (!LocalNameOk(Str(arguments, "local")) || !Id(Str(arguments, "profile")))
        return Fail("BAD_PROFILE_BINDING");
      if (!KitWaiting()) return Fail("NOT_READY");
      Json state = state_;
      state.Set("recoverySaved", true);
      SaveRelationship(std::move(state));
      return HostedSetup(arguments);
    }
    if (action == "accept") {
      if (!core_ || !client_ || True(state_, "founder")) return Fail("NOT_READY");
      if (core_->vault().empty()) {
        const Json* expiry = arguments.Get("expiresAt");
        if (expiry && (!expiry->is_int() || expiry->as_int() <= config_.now()))
          return Fail("INVITATION_ENDED");
        // A broker response alone cannot install keys. Verify a current
        // bootstrap signed by the pinned service, then let the core verify
        // the live chain and the approved record against this device's key.
        const Json answer = client_->Call("GET", "/v2/bootstrap", nullptr);
        const Json* body = answer.Get("body");
        const Json* live = body ? body->Get("membership") : nullptr;
        if (Int(answer, "status") != 200 || !live || !live->is_array())
          return Fail(Int(answer, "status") == 200 ? "UNAVAILABLE" : RefusalCode(answer));
        if (expiry && expiry->as_int() <= config_.now()) return Fail("INVITATION_ENDED");
        Json grant = arguments;
        grant.Set("vault", Str(state_, "vault"));
        grant.Set("hubPublicKey", Str(state_, "hubKey"));
        grant.Set("membership", *live);
        const Json result = core_->AcceptHostedMembership(grant);
        if (!True(result, "ok")) return result;
      }
      return SyncPull();
    }
    return Fail("UNKNOWN_ACTION");
  } catch (const ProtocolError& error) {
    return Fail(error.code());
  }
}

Json DesktopReplica::PairStart(const std::string& code, const std::string& name) {
  if (!opened_ || config_.hosted_transport) return Fail("NOT_READY");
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
    if (True(result, "ok")) {
      // A hosted service that refused the outbox (a lapsed plan, a full vault): the host says so until a send goes through.
      if (result.Has("stopped")) stopped_ = SyncRefusal(result);
      else if (True(result, "complete")) stopped_.clear();
    }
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

std::optional<HostedWatchRequest> DesktopReplica::PrepareHostedWatch() {
  if (!client_ || !True(state_, "hosted") || !True(state_, "enrolled") ||
      !Ready()) return std::nullopt;
  return client_->PrepareHostedWatch();
}

Json DesktopReplica::ReplaceRoute(std::string_view host, int64_t port) {
  return ReplaceRouteIf(host, port, 0, {});
}

Json DesktopReplica::ReplaceRouteIf(std::string_view host, int64_t port, uint32_t interface_index, const CommitGuard& guard) {
  if (!opened_ || !EditableRole(core_.get())) return Fail("NOT_READY");
  if (config_.hosted_transport) return Fail("NO_PRIVATE_ROUTE");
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
  if (config_.hosted_transport) return Fail("NO_PRIVATE_ROUTE");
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
  // An entry row goes out only in a command that `entryCommand` made, whatever else holds for this queue (SPEC 6.15). One that was taken back
  // changes nothing anywhere, and its number has to be used.
  if (TouchesEntryRows(*ops)) return entry_rows_.Made(queued->second.command) ? "" : "UNSAFE_OP";
  if (IsEntryTakenBack(*crypto_, queued->second.command)) return {};
  // Only the founder setup method can queue this reserved command.
  if (True(state_, "founder") && id == kHostedProfileCommand) return {};
  // Queued while this computer was itself the Hub, before it uploaded the vault: no link rule applied to them then. Held to one now they would wait for ever.
  if (state_.Has("carriedSeq") && seq->second <= Int(state_, "carriedSeq", 0)) return {};
  if (True(state_, "hosted") && id.starts_with(kHostedAdditionalProfile) &&
      ops->items().size() == 1) {
    const Json& create = ops->items().front();
    const std::string remote = Str(create, "id");
    if (Str(create, "op") == "node.create" && Str(create, "type") == "profile" &&
        Str(create, "parent") == "root" && Id(remote) &&
        id == HostedProfileCommandId(*crypto_, remote) &&
        store_->Get(kSealedSpace, HostedProfileReceipt(remote))) return {};
  }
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
  // The one collection a joined computer writes: theme records (SPEC 6.11), site icon puts (6.12), look puts (6.13), its own computer record (6.14) and one entry row. A command
  // with any collection op is a theme command through and through, or an icon command through and through (puts only: the Hub computer alone deletes), or a
  // look command through and through, or exactly one put of its own `dev.<device>` row and nothing else, or it is refused; it touches no node, so the rule is
  // the same at both moments.
  // A later build may only widen this rule. A queued command it refuses at send time holds back every later one, and cannot simply be dropped: the Hub takes this
  // device's commands with consecutive numbers (SPEC 3.1), and one it may already have accepted cannot be given other bytes. (An entry row is another matter: DeviceCore::SettleOutbox.)
  // The open tabs of this computer (SPEC 6.10, docs/device-open-tabs.md) are the other thing it writes, and only its own: a device's label under its own key (`devices`), the closing of
  // its own open tab, and `tab.forget` of itself. They may share a command with node ops (the publisher batches by size), so they are told apart op by op; a command with any other
  // collection op is a theme command through and through, or it is refused.
  const std::string self = core_->device_id();
  for (const Json& op : ops.items()) {
    const std::string name = Str(op, "op");
    if (name.rfind("collection.", 0) != 0) continue;
    if (Str(op, "collection") != "devices") {
      return ThemeOpsAllowed(ops) || LookOpsAllowed(ops) || (crypto_ && IconOpsAllowed(*crypto_, ops)) || DevOpsAllowed(ops, self) ? std::string() : "UNSAFE_OP";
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
      if (link.local == local_profile && link.remote == remote_profile) {
        // A single binding of an earlier build is a link, and has no floor yet. From here on the general rule holds, as after any link.
        if (!state_.Has("guardFloor")) {
          Json state = state_;
          state.Set("guardFloor", core_->next_device_seq_ - 1);
          SaveRelationship(std::move(state));
        }
        return Ok();
      }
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

// docs/plans/v0.2/entry-sync.md 1.4. All of it is one call on this sequence, so nothing of this computer's comes between the pull and the command.
Json DesktopReplica::MakeEntry(const Json& args, const std::function<bool()>& still_wanted) {
  EntryOrder order;
  if (const std::string refused = ReadEntryOrder(args, &order); !refused.empty()) return Fail(refused);
  if (order.vault != core_->vault()) return Fail("WRONG_VAULT");
  // Without a link the queue is held to the older rule (PushRefusal), and the row would wait in it for ever and hold up all that follows.
  if (!state_.Has("guardFloor") || LinkedProfiles().empty()) return Fail("NOT_LINKED");
  const Json pulled = SyncPull();
  if (!True(pulled, "ok") || !True(pulled, "complete")) {
    Json r = Fail("NOT_CONNECTED");
    r.Set("message", SyncRefusal(pulled));
    return r;
  }
  if (!Ready()) return Fail("NOT_READY");
  if (still_wanted && !still_wanted()) return Fail(kEntryNotWanted);  // the pull can have taken long
  Json made = MakeEntryCommand(order, core_.get(), &entry_rows_);
  if (!True(made, "ok")) return made;
  // It is durable from here on, so whatever becomes of the sync, the answer says that it was made.
  entry_rows_.HoldTo(Str(made, "commandId"), still_wanted);  // the sync pulls once more before it sends
  const Json synced = Sync();
  entry_rows_.Release();
  // The row was written between the two pulls, or the caller gave the command up there, and it never left.
  if (const std::string why = entry_rows_.WhyTakenBack(Str(made, "commandId")); !why.empty()) return Fail(why);
  made.Set("state", True(synced, "ok") && True(synced, "complete") ? "confirmed" : "waiting");
  return made;
}

std::string DesktopReplica::CallText(const std::string& action, const std::string& args_json) { return CallTextWhile(action, args_json, nullptr); }

std::string DesktopReplica::CallTextWhile(const std::string& action, const std::string& args_json, const std::function<bool()>& still_wanted) {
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
    if (action == "tree") {
      Json view = core_->ViewJson();
      if (core_->replica_) view.Set("evidence", core_->RemovalEvidenceJson());  // (removals.h: what the confirmed state shows of removals)
      return CanonicalJson(view);
    }
    if (action == "confirmedTree") return CanonicalJson(core_->ConfirmedViewJson());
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
      // The computer records (SPEC 6.14) of the vault the caller planned for, or none; not during a bootstrap, as themeRecords.
      if (const Json* vault = args.Get("vault")) {
        if (!vault->is_string()) return refuse("BAD_ARGS", "vault must be a string");
        if (vault->as_string() != core_->vault()) return refuse("WRONG_VAULT", "the records asked for are of another vault");
      }
      if (!Ready() || !core_->replica_) return refuse("NOT_READY");
      return CanonicalJson(DevRecordsAnswer(core_->replica_->confirmed(), core_->replica_->pending()));
    }
    if (action == "entryRecords") {
      if (const Json* vault = args.Get("vault")) {
        if (!vault->is_string()) return refuse("BAD_ARGS", "vault must be a string");
        if (vault->as_string() != core_->vault()) return refuse("WRONG_VAULT", "the records asked for are of another vault");
      }
      if (!Ready() || !core_->replica_) return refuse("NOT_READY");
      return CanonicalJson(EntryRecordsAnswer(*crypto_, core_->vault(), *core_->replica_, entry_rows_));
    }
    if (action == "entryCommand") return CanonicalJson(MakeEntry(args, still_wanted));
    if (action == "iconRecords") {
      if (!Ready() || !core_->replica_) return refuse("NOT_READY");
      const Json* held = args.Get("held");
      return CanonicalJson(IconRecordsAnswer(*crypto_, core_->replica_->confirmed(), core_->replica_->pending(), held && held->is_bool() && held->as_bool()));
    }
    if (action == "lookRecords") {
      if (!Ready() || !core_->replica_) return refuse("NOT_READY");
      return CanonicalJson(LookRecordsAnswer(core_->replica_->confirmed(), core_->replica_->pending()));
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
      const std::string command_id = Str(*command, "id");
      if (True(state_, "hosted") &&
          (command_id == kHostedProfileCommand || command_id.starts_with(kHostedAdditionalProfile)))
        return refuse("UNSAFE_OP");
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

Json DesktopReplica::StageFromUpload(const crescent_crypto* crypto_table, const crescent_store* device_store, const crescent_store* hub_store,
                                     const crescent_store* replica_store, const Bytes& scalar, const std::string& realm,
                                     const std::vector<std::pair<std::string, std::string>>& links) {
  try {
    if (!crypto_table || !device_store || !hub_store || !replica_store || realm.empty()) return Fail("BAD_CONFIG");
    const Crypto crypto(crypto_table);
    const Store device(device_store), hub_rows(hub_store), replica(replica_store);
    for (const char* space : {"core.meta", "core.state", "core.keys", "core.chain", "core.pending", "core.ids", "core.pairings", "core.snapshot", kSealedSpace}) {
      if (!replica.Scan(space).empty()) return Fail("STORES_NOT_EMPTY");
    }
    if (!DesktopHub::ValidScalar(scalar)) return Fail("KEY_MISMATCH");
    // The Hub's receipt is the only evidence that the vault moved: nothing less repoints this computer.
    const Hub hub = Hub::FromStore(&crypto, hub_rows);
    const Json* receipt = hub.hosting() && Str(*hub.hosting(), "phase") == "moved" ? hub.hosting()->Get("receipt") : nullptr;
    const Json* payload = receipt ? receipt->Get("payload") : nullptr;
    if (!payload) return Fail("NOT_READY");
    DeviceCore core(crypto_table, device_store);
    if (core.vault().empty() || !core.hub_public_key().empty() || Str(*payload, "vault") != core.vault() || Str(*payload, "member") != core.device_id())
      return Fail("NOT_READY");
    KeyPair key = crypto.ImportScalar(scalar);
    const bool same = DeviceIdOf(crypto, key.public_key) == core.device_id();
    crypto.Release(key.handle);
    if (!same) return Fail("KEY_MISMATCH");
    if (Str(core.Status(), "role") != "member") return Fail("NOT_READY");
    const Json waiting = core.PendingMembership();
    if ((waiting.Get("record") && !waiting.Get("record")->is_null()) || (waiting.Get("kit") && !waiting.Get("kit")->is_null())) return Fail("PENDING_MEMBERSHIP");
    const std::optional<Json> meta = device.GetJson("core.meta", "state");
    if (!meta) return Fail("NOT_READY");

    Json state = Json::MakeObject();
    state.Set("version", 2);
    state.Set("device", core.device_id());
    state.Set("scalar", Base64(scalar));
    state.Set("vault", core.vault());
    state.Set("hubKey", Str(*payload, "destination"));
    state.Set("appliedCursor", -1);
    state.Set("hosted", true);
    state.Set("realm", realm);
    state.Set("founder", true);  // the computer that approves devices and keeps the vault for its owner
    state.Set("enrollmentNonce", Hex(crypto.Random(16)));
    state.Set("enrolled", true);
    state.Set("recoverySaved", true);
    const int64_t queued = std::max<int64_t>(0, Int(*meta, "nextDeviceSeq") - 1);
    state.Set("guardFloor", queued);
    state.Set("carriedSeq", queued);  // what still waits goes to Crescent Cloud as the Hub would have taken it
    Json list = Json::MakeArray();
    for (const auto& link : links) {
      Json one = Json::MakeObject();
      one.Set("local", link.first); one.Set("remote", link.second);
      list.Push(std::move(one));
    }
    state.Set("links", std::move(list));
    Json history = Json::MakeObject();
    history.Set("history", true);
    history.Set("receipt", *receipt);
    replica.Begin();
    try {
      for (const char* space : {"core.state", "core.chain", "core.keys", "core.ids", "core.pending"}) {
        for (const auto& kv : device.Scan(space)) replica.Put(space, kv.first, kv.second);
      }
      Json next = *meta;
      next.Set("phonePairing", Json());
      replica.PutJson("core.meta", "state", next);
      replica.PutJson(kSealedSpace, kRelationshipKey, state);
      replica.PutJson(kSealedSpace, kHostingKey, history);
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
