// Copyright 2026 Crescent Authors. MIT License.
// hosted_follow_core.h. Every check of a move is the core's (DesktopReplica::FollowHosting and ChainAt); here is only the way to them.
#include "crescent/hosted_follow_core.h"

#include <chrono>
#include <utility>

#include "base/time/time.h"
#include "crescent/sync_replica_service.h"
#include <native/core/sync/bytes.h>
#include <native/core/sync/desktop_replica.h>
#include <native/core/sync/desktop_transport.h>
#include <native/core/sync/hosting_move.h>
#include <native/core/sync/json.h>
#include <native/core/sync/membership.h>
#include <native/core/sync/pairing.h>
#include <native/core/sync/providers/openssl_crypto.h>
#include <native/core/sync/publisher.h>

namespace crescent::follow_core {

namespace hf = hosted_follow;

namespace {

// One request to the place the library is at now.
constexpr base::TimeDelta kRequestBudget = base::Seconds(20);

sync::Json ParseOrNull(const std::string& text) {
  try {
    return sync::ParseJson(text);
  } catch (...) {
    return sync::Json();
  }
}
const sync::Json* Field(const sync::Json& object, const char* key) { return object.is_object() ? object.Get(key) : nullptr; }
std::string Text(const sync::Json& object, const char* key) {
  const sync::Json* value = Field(object, key);
  return value && value->is_string() ? value->as_string() : std::string();
}
int64_t Number(const sync::Json& object, const char* key) {
  const sync::Json* value = Field(object, key);
  return value && value->is_int() ? value->as_int() : 0;
}
bool Yes(const sync::Json& object, const char* key) {
  const sync::Json* value = Field(object, key);
  return value && value->is_bool() && value->as_bool();
}
int Port(const sync::Json& object, const char* key) {
  const int64_t port = Number(object, key);
  return port > 0 && port <= 65535 ? static_cast<int>(port) : 0;
}

}  // namespace

Receipts::Receipts() = default;
Receipts::Receipts(const Receipts&) = default;
Receipts& Receipts::operator=(const Receipts&) = default;
Receipts::~Receipts() = default;
Pairing::Pairing() = default;
Pairing::Pairing(const Pairing&) = default;
Pairing& Pairing::operator=(const Pairing&) = default;
Pairing::~Pairing() = default;

Receipts ReadReceipts(const std::map<int64_t, Page>& pages) {
  Receipts out;
  try {
    // A page not fetched yet reads as unanswered and is named.
    const sync::Json all = sync::HostingReceipts([&](int64_t after) {
      sync::Json answer = sync::Json::MakeObject();
      const auto found = pages.find(after);
      if (found == pages.end()) {
        out.missing = after;
        return answer;
      }
      answer.Set("status", sync::Json(static_cast<int64_t>(found->second.status)));
      answer.Set("body", ParseOrNull(found->second.body));
      return answer;
    });
    if (out.missing) return out;
    if (all.is_array() && !all.items().empty()) {
      const sync::Json* payload = Field(all.items().back(), "payload");
      out.key = payload ? Text(*payload, "destination") : std::string();
      sync::providers::OpenSslCrypto provider;
      const sync::Crypto crypto(provider.table());
      out.device = sync::DeviceIdOf(crypto, sync::DecodeBase64(out.key, 65, 65));
      out.list = sync::CanonicalJson(all);
      out.state = hf::Receipts::kHave;
      return out;
    }
    // The library never moved.
    const auto first = pages.find(0);
    if (first != pages.end() && first->second.status == 404 && Text(ParseOrNull(first->second.body), "error") == "not_found") out.state = hf::Receipts::kNone;
  } catch (...) {
    out = Receipts();
  }
  return out;
}

Pairing ReadPairing(SyncReplicaService* service, const std::string& device) {
  Pairing out;
  try {
    const sync::Json status = ParseOrNull(service->Status());
    if (!Yes(status, "ok")) return out;
    out.removed = Text(status, "phase") == "revoked";
    out.vault = Text(status, "vault");
    out.hint = Text(status, "bonjourHint");
    out.vpn_host = Text(status, "vpnHost");
    out.vpn_port = Port(status, "vpnPort");
    out.computer = Text(ParseOrNull(sync::HubDeviceLabel(ParseOrNull(service->CallText("tree", "{}")), device)), "name");
    out.ok = true;
  } catch (...) {
    out = Pairing();
  }
  return out;
}

std::vector<hf::Address> CodeRoutes(const std::string& code, const std::string& key, const std::string& vault) {
  std::vector<hf::Address> found;
  try {
    sync::providers::OpenSslCrypto provider;
    const sync::Crypto crypto(provider.table());
    const sync::Json payload = sync::ParseQr(crypto, code);
    const sync::Json* routes = Field(payload, "routes");
    if (key.empty() || vault.empty() || Text(payload, "hub") != key || Text(payload, "vault") != vault || !routes || !routes->is_array()) return found;
    for (const sync::Json& route : routes->items()) {
      if (Text(route, "k") == "ip") found.push_back({Text(route, "host"), Port(route, "port")});
    }
  } catch (...) {
    found.clear();
  }
  return found;
}

hf::Answer Follow(SyncReplicaService* service, const std::string& receipts, const std::optional<hf::Address>& address, bool to_cloud, scoped_refptr<HostedNetwork> network,
                  std::shared_ptr<std::atomic<bool>> cancelled) {
  hf::Answer out;
  try {
    const sync::Json list = sync::ParseJson(receipts);
    const std::string realm = network ? network->realm() : std::string();
    const std::string host = address ? address->host : std::string();
    const int port = address ? address->port : 0;
    service->Lend(kRequestBudget, [&](const LentReplica& lent) {
      const auto step = [](const sync::Json& answer) {
        return hf::Step{.ok = Yes(answer, "ok"), .moved = Yes(answer, "moved"), .to_cloud = Text(answer, "to") == "cloud", .error = Text(answer, "error")};
      };
      const hf::Step last = hf::FollowWithChain<sync::Json>(
          sync::Json::MakeArray(),
          [&](const sync::Json& membership) { return step(lent.replica->FollowHosting(list, membership, realm, host, port)); },
          [&] {
            hf::ChainAnswer<sync::Json> chain;
            std::optional<sync::DesktopHubRoute> route;
            if (!to_cloud) route = sync::DesktopHubRoute::Parse(host, port, false);
            if (to_cloud ? !network : !route) {
              chain.error = to_cloud ? "UNAVAILABLE" : "NO_PRIVATE_ROUTE";
              return chain;
            }
            const sync::Transport send = [&](const sync::HttpRequest& request) {
              if (to_cloud) return SendMoveRequest(network, cancelled, kRequestBudget, [cancelled] { return cancelled->load(); }, request);
              return sync::SendToDesktopHub(*route, request, std::chrono::steady_clock::now() + std::chrono::milliseconds(kRequestBudget.InMilliseconds()), *cancelled);
            };
            const sync::Json answer = lent.replica->ChainAt(send, to_cloud, list);
            chain.ok = Yes(answer, "ok");
            chain.error = Text(answer, "error");
            if (const sync::Json* membership = Field(answer, "membership")) chain.membership = *membership;
            return chain;
          });
      out.followed = hf::FollowedOf(last);
      out.to_cloud = last.to_cloud;
    });
  } catch (...) {
    out = hf::Answer();
  }
  return out;
}

}  // namespace crescent::follow_core
