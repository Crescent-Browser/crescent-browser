// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/sync/desktop_replica.h"

#include <arpa/inet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <thread>
#include <utility>

#include "native/core/sync/desktop.h"
#include "native/core/sync/desktop_transport.h"
#include "native/core/sync/providers/openssl_crypto.h"
#include "native/core/sync/icon_sync.h"
#include "native/core/sync/look_sync.h"
#include "native/core/sync/pos.h"
#include "native/core/sync/test/icon_test_support.h"
#include "native/core/sync/config_link.h"
#include "native/core/sync/dev_record.h"
#include "native/core/sync/theme_host.h"
#include "native/core/sync/theme_sync.h"
#include "native/core/sync/transport.h"

#ifdef CRESCENT_E2E_HOST
#include CRESCENT_E2E_HOST
#else
#include "native/core/sync/test/e2e_host.h"
#endif

namespace {
using namespace crescent::sync;
using crescent::sync::providers::OpenSslCrypto;
using Clock = std::chrono::steady_clock;
std::atomic<int> checks{0};

#define CHECK_TEST(condition)                             \
  do {                                                    \
    ++checks;                                             \
    if (!(condition)) {                                   \
      std::fprintf(stderr, "Failed at line %d: %s\n",       \
                   __LINE__, #condition);                 \
      std::exit(1);                                       \
    }                                                     \
  } while (false)

int64_t Now() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count();
}

Json Object(std::initializer_list<std::pair<const char*, Json>> pairs) {
  Json object = Json::MakeObject();
  for (const auto& [key, value] : pairs) object.Set(key, value);
  return object;
}

std::string Str(const Json& value, const char* key) {
  const Json* field = value.Get(key);
  return field && field->is_string() ? field->as_string() : std::string();
}

int64_t Int(const Json& value, const char* key) {
  const Json* field = value.Get(key);
  return field && field->is_int() ? field->as_int() : -1;
}

bool True(const Json& value, const char* key = "ok") {
  const Json* field = value.Get(key);
  return field && field->is_bool() && field->as_bool();
}

HttpResponse Down() { return {.status = 0, .headers = {}, .body = {}}; }

// The tests below ask a Hub for locate answers over and over from one address (127.0.0.1): the Hub's real budget (a burst of 6 from one source) would refuse them. LocateIsBudgeted uses the real one.
LocateLimits GenerousLocateLimits() {
  LocateLimits limits;
  limits.peer_burst = 100000;
  limits.global_burst = 100000;
  return limits;
}

struct HubFixture {
  explicit HubFixture(OpenSslCrypto* provider, bool real_budget = false)
      : hub({.crypto = provider->table(),
             .device_store = device_store.table(),
             .hub_store = journal_store.table(),
             .now = Now,
             .events = {.pairing_request = [this](const Json& prompt) { pairing_prompt = prompt; },
                        .state_changed = {}, .log = {}, .move_changed = {}, .device_label = {},
                        .listening_endpoints = [this] { return endpoints; },
                        .locate_limits = real_budget ? LocateLimits() : GenerousLocateLimits()}}) {
    // Use a different key for every synthetic Hub.
    const Crypto crypto(provider->table());
    Bytes key = crypto.Random(32);
    while (!DesktopHub::ValidScalar(key)) key = crypto.Random(32);
    CHECK_TEST(True(hub.Open(key)));
    CHECK_TEST(port() > 0);
  }

  int port() const { return listener.port(); }

  Json Call(const std::string& action, Json args = Json::MakeObject()) {
    std::lock_guard lock(mutex);
    return hub.Call(action, args);
  }

  std::string Code(int disconnected_port = 0) {
    Json routes = Json::MakeArray();
    if (disconnected_port > 0) {
      routes.Push(Object({{"k", "ip"}, {"host", "127.0.0.1"}, {"port", disconnected_port}}));
    }
    routes.Push(Object({{"k", "ip"}, {"host", "127.0.0.1"}, {"port", port()}}));
    const Json code = Call("pairingCode", Object({{"routes", routes}}));
    CHECK_TEST(True(code));
    return Str(code, "url");
  }

  // `listed`: the Hub says (GET /v2/locate) that it listens there. A listener that is not listed is a relay: it forwards to this Hub, which never named its address.
  int StartListener(E2eServer& server, bool listed = true) {
    const int started = server.Start("127.0.0.1", 0, [this](const HttpRequest& request, bool continuation) {
      std::lock_guard lock(mutex);
      return hub.Handle(request, continuation);
    });
    if (listed && started > 0) {
      std::lock_guard lock(mutex);
      endpoints.push_back("127.0.0.1:" + std::to_string(started));
    }
    return started;
  }

  void Approve(const std::string& check) {
    std::lock_guard lock(mutex);
    CHECK_TEST(!check.empty() && Str(pairing_prompt, "checkNumber") == check);
    CHECK_TEST(!Str(pairing_prompt, "pairingId").empty());
    CHECK_TEST(True(hub.Call("approve", Object({{"pairingId", Str(pairing_prompt, "pairingId")}}))));
  }

  void Publish(std::initializer_list<Json> operations) {
    Json ops = Json::MakeArray();
    for (const Json& operation : operations) ops.Push(operation);
    Json command = Object({{"actor", Object({{"type", "user"}})}, {"ops", ops}});
    CHECK_TEST(True(Call("command", Object({{"command", command}}))));
  }

  E2eStore device_store;
  E2eStore journal_store;
  std::mutex mutex;
  std::vector<std::string> endpoints;  // what the Hub signs in /v2/locate
  Json pairing_prompt;
  DesktopHub hub;
  E2eServer listener;
  int port_started = StartListener(listener);
};

Json Create(const char* id, const char* type, const char* parent, const char* pos,
            const char* group, Json content) {
  return Object({{"op", "node.create"}, {"id", id}, {"type", type}, {"parent", parent},
                 {"pos", pos}, {group, content}});
}

Json Meta(const char* name) { return Object({{"name", name}}); }
Json Page(const char* title) {
  return Object({{"url", "https://example.test/"}, {"title", title}});
}

const Json* Find(const Json& nodes, const std::string& id) {
  for (const Json& node : nodes.items()) if (Str(node, "id") == id) return &node;
  return nullptr;
}

void JoinAndDeliver() {
  OpenSslCrypto provider;
  HubFixture host(&provider);
  CHECK_TEST(!True(host.Call("pairingCode")));
  CHECK_TEST(True(host.Call("confirmKit")));
  host.Publish({Create("p1", "profile", "root", "a", "meta", Meta("Same name")),
                Create("p2", "profile", "root", "b", "meta", Meta("Same name")),
                Create("s1", "space", "p1", "a", "meta", Meta("Work")),
                Create("s2", "space", "p2", "a", "meta", Meta("Work")),
                Create("f1", "folder", "s1", "a", "meta", Meta("Folder")),
                Create("pin1", "pin", "f1", "a", "content", Page("Host pin")),
                Create("pin2", "pin", "s2", "a", "content", Page("Other Profile"))});
  E2eStore disk;
  bool drop_bootstrap = false;
  bool drop_next_post = false;
  bool purge_at_next_post = false;
  size_t posts = 0;
  bool offline = false;
  const int unreachable_port = host.port() == 1 ? 2 : 1;
  bool tried_unreachable = false;
  bool original_route_down = false;
  int down_port = 0;      // nothing answers on this port
  int imposter_port = 0;  // something answers on this port that is not a Hub (a 200 with no Hub signature)
  int mitm_port = 0;      // answers hello as the Hub (the key is public) and everything else unsigned
  int sign_in_port = 0;   // a router's sign-in page: an unsigned 401 for everything
  int old_port = 0;       // this Hub's own address, but a Hub that predates /v2/locate: hello as usual, an unsigned 401 for the rest
  std::atomic<int64_t> clock_skew{0};  // this Mac's clock is off by this much (ms)
  std::map<int, int> named_to;         // requests that named this device (Crescent-Device), by the port they went to
  std::vector<int> tried;              // every port a request went to, in order
  struct Bound { int port; uint32_t interface_index; std::string target; };
  std::vector<Bound> bound;            // the requests that were asked to leave by one interface only
  std::atomic<bool> cancelled(false);
  auto config = DesktopReplica::Config{
      .crypto = provider.table(), .store = disk.table(),
      .transport = [&](const DesktopHubRoute& asked, const HttpRequest& request) {
        DesktopHubRoute route = asked;
        route.interface_index = 0;  // (this transport is the loopback test's: it records where a request was asked to go out, and does not bind)
        if (asked.interface_index != 0) bound.push_back({asked.port, asked.interface_index, request.target.substr(0, request.target.find('?'))});
        tried.push_back(route.port);
        if (request.headers.count("Crescent-Device") || request.headers.count("crescent-device")) ++named_to[route.port];
        if (original_route_down && route.port == host.port()) return Down();
        if (old_port != 0 && route.port == old_port) {
          if (request.target == "/v2/hello") return SendToDesktopHub(route, request, Clock::now() + std::chrono::seconds(6), cancelled, true);
          return HttpResponse{.status = 401, .headers = {{"content-type", "application/json"}}, .body = R"({"error":"UNAUTHORIZED"})"};
        }
        if (down_port != 0 && route.port == down_port) return Down();
        if (mitm_port != 0 && route.port == mitm_port) {
          if (request.target == "/v2/hello") return SendToDesktopHub(route, request, Clock::now() + std::chrono::seconds(6), cancelled, true);
          return HttpResponse{.status = 200, .headers = {{"content-type", "application/json"}}, .body = R"({"head":0,"entries":[]})"};
        }
        if (imposter_port != 0 && route.port == imposter_port) {
          return HttpResponse{.status = 200, .headers = {{"content-type", "application/json"}}, .body = R"({"ok":true})"};
        }
        if (sign_in_port != 0 && route.port == sign_in_port) {
          return HttpResponse{.status = 401, .headers = {{"www-authenticate", "Basic realm=\"router\""}}, .body = "Sign in"};
        }
        if (route.port == unreachable_port) {
          tried_unreachable = true;
          return Down();
        }
        if (offline || (drop_bootstrap && request.target == "/v2/bootstrap")) return Down();
        if (request.method == "POST" && request.target == "/v2/ops") {
          ++posts;
          if (purge_at_next_post) {
            purge_at_next_post = false;
            host.Publish({Object({{"op", "node.trash"}, {"id", "p1"}}),
                          Object({{"op", "node.purge"}, {"id", "p1"}})});
          }
        }
        auto response = SendToDesktopHub(route, request, Clock::now() + std::chrono::seconds(3), cancelled, true);
        if (drop_next_post && request.method == "POST" && request.target == "/v2/ops") {
          drop_next_post = false;
          CHECK_TEST(response.status == 200);
          return Down();
        }
        return response;
      },
      .now = [&] { return Now() + clock_skew.load(); }, .allow_loopback = true};
  auto client = std::make_unique<DesktopReplica>(config);
  CHECK_TEST(Str(client->Open(), "phase") == "idle");
  const Json pending = client->PairStart(host.Code(unreachable_port), "Joining Mac");
  CHECK_TEST(tried_unreachable && Int(client->Status(), "port") == host.port());
  CHECK_TEST(True(pending) && Str(pending, "state") == "pending");
  const std::string device = Str(client->Status(), "device");
  CHECK_TEST(device != Str(host.Call("status"), "device"));
  client = std::make_unique<DesktopReplica>(config);
  CHECK_TEST(Str(client->Open(), "device") == device);
  CHECK_TEST(Str(client->Status(), "checkNumber") == Str(pending, "checkNumber"));
  CHECK_TEST(Str(client->PairPoll(), "state") == "pending");
  host.Approve(Str(pending, "checkNumber"));
  drop_bootstrap = true;
  const Json approved = client->PairPoll();
  CHECK_TEST(Str(approved, "state") == "approved" && !True(approved, "synced"));
  CHECK_TEST(Str(client->Status(), "phase") == "bootstrap");
  CHECK_TEST(Str(ParseJson(client->CallText("themeRecords", "{}")), "error") == "NOT_READY");
  CHECK_TEST(Str(client->CancelPairing(), "error") == "ALREADY_JOINED");
  CHECK_TEST(!True(client->BindProfile("local", "p1")));
  client = std::make_unique<DesktopReplica>(config);
  CHECK_TEST(Str(client->Open(), "phase") == "bootstrap");
  CHECK_TEST(!True(client->Status(), "routeVerified"));
  original_route_down = true;
  drop_bootstrap = false;
  CHECK_TEST(!True(client->Sync()));
  E2eServer bootstrap_route;
  const int bootstrap_port = host.StartListener(bootstrap_route);
  CHECK_TEST(bootstrap_port > 0 && True(client->ReplaceRoute("127.0.0.1", bootstrap_port)));
  CHECK_TEST(True(client->Sync(), "complete"));
  original_route_down = false;
  CHECK_TEST(Str(client->Status(), "phase") == "selectProfile");
  CHECK_TEST(True(ParseJson(client->CallText("themeRecords", "{}"))));
  CHECK_TEST(client->Profiles().Get("profiles")->items().size() == 2);
  CHECK_TEST(True(client->BindProfile("local", "p1")));
  CHECK_TEST(!True(client->BindProfile("local", "p2")));
  CHECK_TEST(!True(client->ReadProfile("other-local")));
  Json projection = client->ReadProfile("local");
  CHECK_TEST(True(projection));
  const Json& nodes = *projection.Get("nodes");
  CHECK_TEST(Find(nodes, "f1") && Find(nodes, "pin1"));
  CHECK_TEST(!Find(nodes, "p2") && !Find(nodes, "pin2"));
  CHECK_TEST(!True(client->CapturePin("local", "evt", "fav:p1", "https://example.test/offline", "Offline")));
  CHECK_TEST(True(client->ConfirmProjection("local", Int(projection, "cursor"))));
  CHECK_TEST(Str(client->CapturePin("local", "space", "s1", "https://example.test/", "Space"), "error") == "BAD_PIN_PARENT");
  CHECK_TEST(Str(client->CapturePin("local", "folder", "f1", "https://example.test/", "Folder"), "error") == "BAD_PIN_PARENT");
  CHECK_TEST(Str(client->CapturePin("local", "wrong", "fav:p2", "https://example.test/", "Cross Profile"), "error") == "BAD_PIN_PARENT");
  CHECK_TEST(!True(client->CapturePin("local", "bad", "fav:p1", "file:///private.txt", "Private")));
  offline = true;

  // Fail exactly where the companion receipt would be written, after the
  // command data was staged. Neither record may survive this rollback.
  disk.FailAfter(3);
  CHECK_TEST(Str(client->CapturePin("local", "evt", "fav:p1", "https://example.test/offline", "Offline"), "error") == "STORAGE");
  disk.FailAfter(-1);
  client = std::make_unique<DesktopReplica>(config);
  CHECK_TEST(Int(client->Open(), "pending") == 0);
  const Json captured = client->CapturePin("local", "evt", "fav:p1", "https://user:pw@example.test/offline", "Offline");
  CHECK_TEST(True(captured) && !True(captured, "existing"));
  const std::string pin = Str(captured, "id");
  CHECK_TEST(!pin.empty() && Int(client->Status(), "pending") == 1);
  CHECK_TEST(Str(client->Status(), "captureState") == "queued");
  CHECK_TEST(!Find(*client->ReadProfile("local").Get("nodes"), pin));
  CHECK_TEST(!True(client->Sync()));
  client = std::make_unique<DesktopReplica>(config);
  CHECK_TEST(Int(client->Open(), "pending") == 1);
  CHECK_TEST(True(client->CapturePin("local", "evt", "fav:p1", "https://example.test/offline", "Offline"), "existing"));
  CHECK_TEST(!True(client->CapturePin("local", "evt", "fav:p1", "https://example.test/offline", "Changed")));

  // A distinct host operation is merged before the outbox travels. Its
  // change is still present when the committed, lost reply is retried.
  host.Publish({Object({{"op", "node.setMeta"}, {"id", "f1"}, {"meta", Meta("Changed offline")}})});
  offline = false;
  drop_next_post = true;
  CHECK_TEST(!True(client->Sync()));
  CHECK_TEST(!drop_next_post);
  const Json host_view = host.Call("tree");
  CHECK_TEST(Find(*host_view.Get("state")->Get("nodes"), pin));
  const int64_t accepted_head = Int(host.Call("devices"), "head");
  CHECK_TEST(accepted_head > 0);
  client = std::make_unique<DesktopReplica>(config);
  CHECK_TEST(Int(client->Open(), "pending") == 1);
  CHECK_TEST(True(client->Sync(), "complete"));
  CHECK_TEST(Int(client->Status(), "pending") == 0);
  CHECK_TEST(Int(host.Call("devices"), "head") == accepted_head);
  const auto final = client->ReadProfile("local");
  const Json* stored = Find(*final.Get("nodes"), pin);
  CHECK_TEST(stored && Str(*stored->Get("content"), "url") == "https://example.test/offline");
  CHECK_TEST(Str(*stored, "parent") == "fav:p1");
  CHECK_TEST(Str(client->Status(), "captureId") == pin);
  CHECK_TEST(Str(client->Status(), "captureState") == "confirmed");
  CHECK_TEST(Str(*Find(*final.Get("nodes"), "f1")->Get("meta"), "name") == "Changed offline");
  CHECK_TEST(!True(client->ConfirmProjection("local", Int(projection, "cursor"))));

  HubFixture other(&provider);
  CHECK_TEST(!True(client->ReplaceRoute("127.0.0.1", other.port())));
  CHECK_TEST(Int(client->Status(), "port") == bootstrap_port);
  E2eServer alternate;
  const int alternate_port = host.StartListener(alternate);
  CHECK_TEST(alternate_port > 0 && True(client->ReplaceRoute("127.0.0.1", alternate_port)));
  client = std::make_unique<DesktopReplica>(config);
  CHECK_TEST(Int(client->Open(), "port") == alternate_port);
  CHECK_TEST(Str(client->Status(), "device") == device);

  // The Hub came back at another address and a discovery found it (AdoptRoute): the first route moves there only when the address proves to be this device's own Hub. hello names the pinned key,
  // then the signed call decides; another Hub, nothing at all, something that is not a Hub, something that copied the key but cannot sign, and an address that is not private change nothing.
  CHECK_TEST(Str(client->Status(), "bonjourHint").size() == 16);  // (the `vh` of its Hub's TXT: transport.h BonjourHint)
  E2eServer moved;  // (kept to the end of the test: the host's listener serves it)
  int moved_port = 0;
  {
    moved_port = host.StartListener(moved);
    CHECK_TEST(moved_port > 0 && moved_port != alternate_port);
    named_to.clear();
    CHECK_TEST(Str(client->AdoptRoute("8.8.8.8", moved_port), "error") == "NO_PRIVATE_ROUTE");
    CHECK_TEST(Str(client->AdoptRoute("127.0.0.1", unreachable_port), "error") == "NO_ANSWER");
    CHECK_TEST(Str(client->AdoptRoute("127.0.0.1", other.port()), "error") == "NOT_THIS_HUB");
    imposter_port = moved_port;
    CHECK_TEST(Str(client->AdoptRoute("127.0.0.1", moved_port), "error") == "NOT_THIS_HUB");
    imposter_port = 0;
    mitm_port = moved_port;
    CHECK_TEST(Str(client->AdoptRoute("127.0.0.1", moved_port), "error") == "NOT_THIS_HUB");
    mitm_port = 0;
    // A relay: it forwards everything to this very Hub, so the Hub's own signature on the probe is genuine, but the Hub does not list the relay's address. Not adopted.
    E2eServer relay;
    const int relay_port = host.StartListener(relay, /*listed=*/false);
    CHECK_TEST(relay_port > 0);
    CHECK_TEST(Str(client->AdoptRoute("127.0.0.1", relay_port), "error") == "NOT_THIS_ADDRESS");
    // A Hub of this vault that predates the route: found, and not adopted by itself.
    old_port = moved_port;
    CHECK_TEST(Str(client->AdoptRoute("127.0.0.1", moved_port), "error") == "HUB_TOO_OLD");
    old_port = 0;
    // This Mac's clock is far from the Hub's: the answer is not fresh.
    clock_skew = 10 * 60 * 1000;
    CHECK_TEST(Str(client->AdoptRoute("127.0.0.1", moved_port), "error") == "NOT_THIS_HUB");
    clock_skew = 0;
    CHECK_TEST(named_to[moved_port] == 0);  // (the proof failed every time: no request named the device)
    // The look that asked is over (a network change, or the Hub answered on the old address). Withdrawn before the signed call: nothing of this device goes to the address.
    CHECK_TEST(Str(client->AdoptRoute("127.0.0.1", moved_port, 0, [](const std::function<void()>&) { return false; }), "error") == "CANCELLED");
    // Cancellation FIRST: the proof held and the look is withdrawn between the proof and the commit (the guard says yes to the question and no to the commit). Nothing is saved or used.
    {
      int asked = 0;
      bool committed = false;
      const CommitGuard guard = [&](const std::function<void()>& commit) {
        ++asked;
        if (!commit) return true;       // after the proof: still wanted
        return false;                   // the commit finds it withdrawn: the guard does not run it
      };
      CHECK_TEST(Str(client->AdoptRoute("127.0.0.1", moved_port, 0, guard), "error") == "CANCELLED" && asked == 2 && !committed);
      CHECK_TEST(Int(client->Status(), "port") == alternate_port);
      DesktopReplica reopened(config);
      CHECK_TEST(Int(reopened.Open(), "port") == alternate_port);  // (and nothing was written)
    }
    CHECK_TEST(Int(client->Status(), "port") == alternate_port);
    // Nothing that failed was told who this Mac is: no request named the device before the proof held (the calls that got past the proof, to be withdrawn, are the only ones to moved_port).
    CHECK_TEST(named_to[other.port()] == 0 && named_to[relay_port] == 0 && named_to[unreachable_port] == 0);
    mitm_port = 0;
    CHECK_TEST(Int(client->Status(), "port") == alternate_port);
    // Commit FIRST: the guard runs the commit and the withdrawal comes after it. The route was proved, saved and used; the withdrawal changes nothing that was done (and cannot be in the middle of it). It
    // is found on a particular interface: the proof and the first signed call are asked to leave by that one, and the route that is kept is the plain address.
    {
      bool withdrawn_after = false;
      bool ran = false;
      bound.clear();
      const CommitGuard guard = [&](const std::function<void()>& commit) {
        if (!commit) return true;
        commit();
        ran = true;
        withdrawn_after = true;  // (a network change now: too late to matter)
        return true;
      };
      CHECK_TEST(True(client->AdoptRoute("127.0.0.1", moved_port, 4242, guard)) && ran && withdrawn_after && Int(client->Status(), "port") == moved_port);
      CHECK_TEST(bound.size() >= 2 && bound.front().target == "/v2/locate" && std::all_of(bound.begin(), bound.end(), [&](const Bound& one) { return one.port == moved_port && one.interface_index == 4242; }));
      CHECK_TEST(std::any_of(bound.begin(), bound.end(), [](const Bound& one) { return one.target == "/v2/ops"; }));  // (the first signed call too)
      bound.clear();
      CHECK_TEST(True(client->Sync()) && bound.empty());  // the route that was kept is the plain address: later calls are not tied to an interface
    }
    CHECK_TEST(named_to[moved_port] > 0 && named_to[relay_port] == 0);  // (only after the proof, the signed call)
    client = std::make_unique<DesktopReplica>(config);
    CHECK_TEST(Int(client->Open(), "port") == moved_port);  // saved: the next launch starts from it
    CHECK_TEST(True(client->AdoptRoute("127.0.0.1", alternate_port)) && Int(client->Status(), "port") == alternate_port);
  }

  // A second route to the same Hub, such as a VPN address its owner chose: recorded in the vault, verified like ReplaceRoute, kept beside the
  // first route and used whenever nothing signed answers on that one.
  CHECK_TEST(True(client->HubVpnRecord()) && !True(client->HubVpnRecord(), "present"));
  CHECK_TEST(!True(client->Status(), "vpnVerified"));
  const auto vpn_record = [](const char* host) {
    return Object({{"op", "collection.put"}, {"collection", "settings"}, {"key", DesktopReplica::kHubVpnKey},
                   {"value", Object({{"v", 1}, {"provider", "tailscale"}, {"host", host}})}, {"scope", "all"}});
  };
  host.Publish({vpn_record("100.101.12.4")});
  CHECK_TEST(True(client->Sync(), "complete"));
  const Json record = client->HubVpnRecord();
  CHECK_TEST(True(record, "present") && Str(record, "provider") == "tailscale" && Str(record, "host") == "100.101.12.4");
  // A record that is not a private address is ignored, and so is one that says something else than an object.
  host.Publish({vpn_record("8.8.8.8")});
  CHECK_TEST(True(client->Sync(), "complete"));
  CHECK_TEST(True(client->HubVpnRecord()) && !True(client->HubVpnRecord(), "present"));
  host.Publish({vpn_record("100.101.12.4")});
  CHECK_TEST(True(client->Sync(), "complete") && True(client->HubVpnRecord(), "present"));
  E2eServer vpn_server;
  const int vpn_port = host.StartListener(vpn_server);
  CHECK_TEST(vpn_port > 0 && vpn_port != alternate_port);
  // Not a private address; nothing there; a Hub that is not this one (it answers hello with its own key); none of them is kept.
  CHECK_TEST(Str(client->VerifyVpnRoute("8.8.8.8", vpn_port), "error") == "NO_PRIVATE_ROUTE");
  CHECK_TEST(Str(client->VerifyVpnRoute("127.0.0.1", unreachable_port), "error") == "NO_ANSWER");
  CHECK_TEST(Str(client->VerifyVpnRoute("127.0.0.1", other.port()), "error") == "NOT_THIS_HUB");
  CHECK_TEST(!True(client->Status(), "vpnVerified") && Int(client->Status(), "port") == alternate_port);
  // Something that is not a Hub at all (a 200 with no Hub signature and no hello) is not this Hub either.
  imposter_port = vpn_port;
  CHECK_TEST(Str(client->VerifyVpnRoute("127.0.0.1", vpn_port), "error") == "NOT_THIS_HUB");
  imposter_port = 0;
  // Something that says the Hub's public key in hello, which anyone can copy, but cannot sign what the pinned key signs: not this Hub either.
  mitm_port = vpn_port;
  CHECK_TEST(Str(client->VerifyVpnRoute("127.0.0.1", vpn_port), "error") == "NOT_THIS_HUB");
  mitm_port = 0;
  CHECK_TEST(!True(client->Status(), "vpnVerified"));
  CHECK_TEST(True(client->VerifyVpnRoute("127.0.0.1", vpn_port)));
  CHECK_TEST(True(client->Status(), "vpnVerified") && Int(client->Status(), "vpnPort") == vpn_port &&
             Int(client->Status(), "port") == alternate_port);
  client = std::make_unique<DesktopReplica>(config);
  CHECK_TEST(Int(client->Open(), "vpnPort") == vpn_port && True(client->Status(), "vpnVerified"));
  // The first route is down: the same sync completes on the VPN route.
  host.Publish({Object({{"op", "node.setMeta"}, {"id", "f1"}, {"meta", Meta("Via VPN")}})});
  down_port = alternate_port;
  CHECK_TEST(True(client->Sync(), "complete"));
  CHECK_TEST(Str(*Find(*client->ReadProfile("local").Get("nodes"), "f1")->Get("meta"), "name") == "Via VPN");
  // The VPN route carried that sync, so it goes first next time. A LAN route that has just proved to be the Hub's own goes ahead of it again (found 2026-12-13: the VPN stayed preferred).
  down_port = 0;
  CHECK_TEST(True(client->AdoptRoute("127.0.0.1", moved_port)));
  host.Publish({Object({{"op", "node.setMeta"}, {"id", "f1"}, {"meta", Meta("After adopting")}})});
  tried.clear();
  CHECK_TEST(True(client->Sync(), "complete"));
  CHECK_TEST(!tried.empty() && tried.front() == moved_port);
  CHECK_TEST(True(client->AdoptRoute("127.0.0.1", alternate_port)) && Int(client->Status(), "port") == alternate_port);  // (back, for the cases that follow)
  // Something answers on the first route but it is not the Hub (the person is on another network): the VPN route still carries the sync.
  // (A fresh client, so that the first route goes first again: the one above made the VPN route the preferred one.)
  client = std::make_unique<DesktopReplica>(config);
  CHECK_TEST(True(client->Open()));
  down_port = 0;
  imposter_port = alternate_port;
  host.Publish({Object({{"op", "node.setMeta"}, {"id", "f1"}, {"meta", Meta("Past an imposter")}})});
  CHECK_TEST(True(client->Sync(), "complete"));
  CHECK_TEST(Str(*Find(*client->ReadProfile("local").Get("nodes"), "f1")->Get("meta"), "name") == "Past an imposter");
  // A router's sign-in page on the first route answers 401, which the Hub's own refusals also are: it is not signed, so the VPN route still carries the sync.
  client = std::make_unique<DesktopReplica>(config);
  CHECK_TEST(True(client->Open()));
  imposter_port = 0;
  sign_in_port = alternate_port;
  host.Publish({Object({{"op", "node.setMeta"}, {"id", "f1"}, {"meta", Meta("Past a sign-in page")}})});
  CHECK_TEST(True(client->Sync(), "complete"));
  CHECK_TEST(Str(*Find(*client->ReadProfile("local").Get("nodes"), "f1")->Get("meta"), "name") == "Past a sign-in page");
  sign_in_port = 0;
  // The VPN route is down and the first is back: that carries it. Both down: no sync. Cleared: the first route alone.
  imposter_port = 0;
  down_port = vpn_port;
  host.Publish({Object({{"op", "node.setMeta"}, {"id", "f1"}, {"meta", Meta("Back home")}})});
  CHECK_TEST(True(client->Sync(), "complete"));
  CHECK_TEST(Str(*Find(*client->ReadProfile("local").Get("nodes"), "f1")->Get("meta"), "name") == "Back home");
  offline = true;
  CHECK_TEST(!True(client->Sync()));
  offline = false;
  down_port = 0;
  CHECK_TEST(True(client->ClearVpnRoute()) && !True(client->Status(), "vpnVerified"));
  client = std::make_unique<DesktopReplica>(config);
  CHECK_TEST(!True(client->Open(), "vpnVerified") && !client->Status().Has("vpnPort"));
  down_port = alternate_port;
  CHECK_TEST(!True(client->Sync()));
  down_port = 0;
  // The Hub's owner turns the VPN route off: the record is gone from the vault.
  host.Publish({Object({{"op", "collection.delete"}, {"collection", "settings"}, {"key", DesktopReplica::kHubVpnKey}})});
  CHECK_TEST(True(client->Sync(), "complete") && !True(client->HubVpnRecord(), "present"));

  // A Space can move while this member is offline. The write's Favorites
  // parent belongs to p1 regardless of that Space's new owner.
  CHECK_TEST(True(client->ConfirmProjection("local", Int(client->ReadProfile("local"), "cursor"))));
  const Json waiting = client->CapturePin("local", "evt2", "fav:p1", "https://example.test/", "Second");
  CHECK_TEST(True(waiting));
  host.Publish({Object({{"op", "node.move"}, {"id", "s1"}, {"parent", "p2"}, {"pos", "b"}}),
                Object({{"op", "node.trash"}, {"id", "p1"}})});
  const size_t posts_before_missing = posts;
  CHECK_TEST(Str(client->Sync(), "error") == "PROFILE_MISSING");
  CHECK_TEST(posts == posts_before_missing);
  CHECK_TEST(Int(client->Status(), "pending") == 1);
  CHECK_TEST(Str(client->Status(), "phase") == "profileMissing");
  CHECK_TEST(Str(client->Status(), "captureState") == "profileMissing");
  CHECK_TEST(Str(client->CapturePin("local", "gone", "fav:p1", "https://example.test/", "Gone"), "error") == "PROFILE_MISSING");
  host.Publish({Object({{"op", "node.move"}, {"id", "p1"}, {"parent", "root"}, {"pos", "a"}})});
  CHECK_TEST(True(client->Sync(), "complete"));
  Json restored = client->ReadProfile("local");
  const auto* second_pin = Find(*restored.Get("nodes"), Str(waiting, "id"));
  CHECK_TEST(second_pin && Str(*second_pin, "parent") == "fav:p1");
  CHECK_TEST(!Find(*restored.Get("nodes"), "s1"));

  // A confirmed capture moved out of its Favorites no longer verifies.
  host.Publish({Object({{"op", "node.move"}, {"id", Str(waiting, "id")}, {"parent", "s1"}, {"pos", "b"}})});
  CHECK_TEST(True(client->Sync(), "complete"));
  CHECK_TEST(Str(client->Status(), "captureState") == "noEffect");

  // The Hub can still purge a Profile after the pull and before the push.
  // A journal acknowledgment for that now-no-op command is no proof of delivery.
  CHECK_TEST(True(client->ConfirmProjection("local", Int(client->Status(), "cursor"))));
  const Json purged = client->CapturePin("local", "evt3", "fav:p1", "https://example.test/", "Purged");
  CHECK_TEST(True(purged));
  purge_at_next_post = true;
  CHECK_TEST(Str(client->Sync(), "error") == "PROFILE_MISSING");
  CHECK_TEST(!purge_at_next_post && Int(client->Status(), "pending") == 0);
  CHECK_TEST(Str(client->Status(), "captureState") == "profileMissing");
  const Json purged_host_view = host.Call("tree");
  CHECK_TEST(!Find(*purged_host_view.Get("state")->Get("nodes"), Str(purged, "id")));

  CHECK_TEST(True(host.Call("revoke", Object({{"device", device}}))));
  CHECK_TEST(Str(client->Sync(), "error") == "DEVICE_REVOKED");
  CHECK_TEST(Str(client->Status(), "phase") == "revoked");

  auto host_config = config;
  host_config.store = host.device_store.table();
  DesktopReplica must_not_open_host(host_config);
  CHECK_TEST(Str(must_not_open_host.Open(), "error") == "RELATIONSHIP_MISMATCH");
  CHECK_TEST(True(host.Call("status")));

  // A torn or removed relationship row cannot be "repaired" by founding
  // a fresh vault in a directory that already has replica data.
  Store changed(disk.table());
  CHECK_TEST(!changed.Scan("core.meta").empty());
  changed.Begin();
  changed.Del(DesktopReplica::kSealedSpace, "relationship");
  changed.Commit();
  DesktopReplica mismatch(config);
  CHECK_TEST(Str(mismatch.Open(), "error") == "RELATIONSHIP_MISMATCH");
  CHECK_TEST(!changed.Scan("core.meta").empty());
}

void CancelUnapprovedPairing() {
  OpenSslCrypto provider;
  HubFixture previous(&provider);
  HubFixture target(&provider);
  CHECK_TEST(True(previous.Call("confirmKit")));
  CHECK_TEST(True(target.Call("confirmKit")));
  E2eStore disk;
  const std::atomic<bool> cancelled(false);
  bool offline = true;
  bool missing = false;
  int64_t offset = 0;
  const auto config = DesktopReplica::Config{
      .crypto = provider.table(), .store = disk.table(),
      .transport = [&](const DesktopHubRoute& route, const HttpRequest& request) {
        if (!offline && missing && request.target.starts_with("/v2/pair/status"))
          return HttpResponse{.status = 404, .headers = {}, .body = R"({"error":"NOT_FOUND"})"};
        return offline ? Down() :
            SendToDesktopHub(route, request, Clock::now() + std::chrono::seconds(3), cancelled, true);
      },
      .now = [&] { return Now() + offset; }, .allow_loopback = true};
  auto client = std::make_unique<DesktopReplica>(config);
  CHECK_TEST(True(client->Open()));
  CHECK_TEST(Str(client->PairStart(previous.Code(), "First attempt"), "error") == "PAIRING_REQUEST_FAILED");
  CHECK_TEST(Str(client->Status(), "phase") == "idle");
  CHECK_TEST(!Str(client->Status(), "vault").empty());
  CHECK_TEST(True(client->CancelPairing()));
  CHECK_TEST(Str(client->Status(), "vault").empty());

  offline = false;
  CHECK_TEST(Str(client->PairStart(previous.Code(), "Previous Hub"), "state") == "pending");
  const std::string previous_id = Str(client->Status(), "device");
  CHECK_TEST(!previous_id.empty());
  missing = true;
  CHECK_TEST(Str(client->PairPoll(), "error") == "PAIRING_STATUS_UNAVAILABLE");
  offset = 24 * 60 * 60 * 1000LL;
  CHECK_TEST(Str(client->PairPoll(), "error") == "INVITATION_ENDED");
  offline = true;
  CHECK_TEST(Str(client->CancelPairing(true), "error") == "PAIRING_STATUS_UNAVAILABLE");
  CHECK_TEST(Str(client->Status(), "device") == previous_id);
  offline = false;
  missing = false;
  offset = 0;
  disk.FailAfter(2);
  CHECK_TEST(Str(client->CancelPairing(), "error") == "STORAGE");
  disk.FailAfter(-1);
  client = std::make_unique<DesktopReplica>(config);
  CHECK_TEST(Str(client->Open(), "device") == previous_id);
  CHECK_TEST(Str(client->Status(), "phase") == "pairing");
  CHECK_TEST(True(client->CancelPairing()));
  client = std::make_unique<DesktopReplica>(config);
  CHECK_TEST(Str(client->Open(), "phase") == "idle");
  CHECK_TEST(Str(client->Status(), "device").empty());
  const Json pending = client->PairStart(target.Code(), "Correct Hub");
  CHECK_TEST(Str(pending, "state") == "pending");
  const std::string fresh_id = Str(client->Status(), "device");
  CHECK_TEST(!fresh_id.empty() && fresh_id != previous_id);
  target.Approve(Str(pending, "checkNumber"));
  // Cancellation checks a reachable Hub before discarding a pending
  // identity. Preserve the enrollment context if the disk rejects the
  // first signed approval write, and recover it on a subsequent check.
  disk.FailAfter(0);
  CHECK_TEST(Str(client->CancelPairing(), "error") == "STORAGE");
  disk.FailAfter(-1);
  client = std::make_unique<DesktopReplica>(config);
  CHECK_TEST(Str(client->Open(), "phase") == "pairing");
  CHECK_TEST(Str(client->CancelPairing(), "error") == "ALREADY_JOINED");
  CHECK_TEST(Str(client->Status(), "device") == fresh_id);

  // An outbox from an earlier QA build can contain a pin addressed to a
  // movable Space. Loading that disk does not grant permission to send it.
  target.Publish({Create("p1", "profile", "root", "a", "meta", Meta("Bound")),
                  Create("p2", "profile", "root", "b", "meta", Meta("Other")),
                  Create("old-space", "space", "p1", "a", "meta", Meta("Movable"))});
  CHECK_TEST(True(client->Sync(), "complete"));
  CHECK_TEST(True(client->BindProfile("local", "p1")));
  client.reset();
  {
    Store stored(disk.table());
    const auto old_relationship = stored.GetJson(DesktopReplica::kSealedSpace, "relationship");
    CHECK_TEST(old_relationship.has_value());
    Crypto crypto(provider.table());
    const auto key = crypto.ImportScalar(DecodeBase64(Str(*old_relationship, "scalar"), 32, 32));
    DeviceCore old_client(provider.table(), disk.table());
    CHECK_TEST(True(old_client.SetDeviceKey(key.handle, key.public_key)));
    Json ops = Json::MakeArray();
    ops.Push(Create("old-create", "pin", "old-space", "a", "content", Page("Old queued pin")));
    CHECK_TEST(True(old_client.Command(Object({{"id", "old-create"},
                                              {"actor", Object({{"type", "user"}})},
                                              {"ops", ops}}))));
  }
  target.Publish({Object({{"op", "node.move"}, {"id", "old-space"}, {"parent", "p2"}, {"pos", "a"}})});
  client = std::make_unique<DesktopReplica>(config);
  CHECK_TEST(Int(client->Open(), "pending") == 1);
  const int64_t head = Int(target.Call("devices"), "head");
  CHECK_TEST(Str(client->Sync(), "error") == "UNSAFE_QUEUED_CAPTURE");
  CHECK_TEST(Int(target.Call("devices"), "head") == head);
  CHECK_TEST(Int(client->Status(), "pending") == 1);
}

// A joined Mac that has linked Profiles (docs/design/mac-to-mac-sync.md): the link rows, the pull that pushes nothing, the hub.mac record, and the push guard.
struct JoinedMac {
  explicit JoinedMac(OpenSslCrypto* provider, HubFixture* hub) : hub_(hub) {
    config = DesktopReplica::Config{
        .crypto = provider->table(), .store = disk.table(),
        .transport = [this](const DesktopHubRoute& route, const HttpRequest& request) {
          if (offline) return Down();
          if (request.method == "POST" && request.target == "/v2/ops") ++posts;
          return SendToDesktopHub(route, request, Clock::now() + std::chrono::seconds(6), cancelled, true);
        },
        .now = Now, .allow_loopback = true};
    replica = std::make_unique<DesktopReplica>(config);
    CHECK_TEST(True(replica->Open()));
    const Json pending = replica->PairStart(hub->Code(), "Joined Mac");
    CHECK_TEST(Str(pending, "state") == "pending");
    hub->Approve(Str(pending, "checkNumber"));
    CHECK_TEST(Str(replica->PairPoll(), "state") == "approved");
    CHECK_TEST(True(replica->Sync(), "complete"));
  }
  void Reopen() {
    replica = std::make_unique<DesktopReplica>(config);
    CHECK_TEST(True(replica->Open()));
  }
  Json Command(const Json& ops) {
    return ParseJson(replica->CallText("command", CanonicalJson(Object({{"command", Object({{"actor", Object({{"type", "user"}})}, {"ops", ops}})}}))));
  }
  HubFixture* hub_;
  E2eStore disk;
  std::atomic<bool> cancelled{false};
  bool offline = false;
  size_t posts = 0;
  DesktopReplica::Config config;
  std::unique_ptr<DesktopReplica> replica;
};

Json Ops(std::initializer_list<Json> list) {
  Json ops = Json::MakeArray();
  for (const Json& op : list) ops.Push(op);
  return ops;
}

bool HostHas(HubFixture& host, const std::string& id) {
  return Find(*host.Call("tree").Get("state")->Get("nodes"), id) != nullptr;
}

std::string HostParent(HubFixture& host, const std::string& id) {
  const Json tree = host.Call("tree");
  const Json* node = Find(*tree.Get("state")->Get("nodes"), id);
  return node ? Str(*node, "parent") : std::string();
}

void LinkedProfiles() {
  OpenSslCrypto provider;
  HubFixture host(&provider);
  CHECK_TEST(True(host.Call("confirmKit")));
  host.Publish({Create("p1", "profile", "root", "a", "meta", Meta("Work")),
                Create("p2", "profile", "root", "b", "meta", Meta("Other")),
                Create("s1", "space", "p1", "a", "meta", Meta("Space one")),
                Create("s2", "space", "p2", "a", "meta", Meta("Space two")),
                Create("pin1", "pin", "s1", "a", "content", Page("One")),
                Create("pin2", "pin", "s2", "a", "content", Page("Two"))});
  JoinedMac mac(&provider, &host);
  DesktopReplica& r = *mac.replica;

  // No link: the phase says the first pull is done, nothing is linked, and a command is refused before anything is queued.
  CHECK_TEST(Str(r.Status(), "phase") == "selectProfile");
  CHECK_TEST(r.LinkedProfiles().empty() && r.Status().Get("links")->items().empty());
  CHECK_TEST(Str(mac.Command(Ops({Create("x", "pin", "s1", "b", "content", Page("X"))})), "error") == "NOT_LINKED");
  CHECK_TEST(Int(r.Status(), "pending") == 0);

  // The Hub's own record of itself: absent, then present, and nothing odd in it is passed on.
  CHECK_TEST(True(r.HubMacRecord()) && !True(r.HubMacRecord(), "present"));
  auto put_mac = [&](Json value) {
    host.Publish({Object({{"op", "collection.put"}, {"collection", "settings"}, {"key", DesktopReplica::kHubMacKey}, {"value", value}})});
    CHECK_TEST(True(r.SyncPull(), "complete"));
  };
  put_mac(Object({{"v", 1}, {"profile", "root"}, {"name", "Mac mini"}}));
  CHECK_TEST(!True(r.HubMacRecord(), "present"));
  put_mac(Object({{"v", 1}, {"profile", "p1"}, {"name", std::string(65, 'n')}}));
  CHECK_TEST(!True(r.HubMacRecord(), "present"));
  put_mac(Object({{"v", 2}, {"profile", "p1"}, {"name", "Mac mini"}}));
  CHECK_TEST(!True(r.HubMacRecord(), "present"));
  put_mac(Object({{"v", 1}, {"profile", "p1"}, {"name", "Mac mini"}}));
  CHECK_TEST(True(r.HubMacRecord(), "present") && Str(r.HubMacRecord(), "profile") == "p1" && Str(r.HubMacRecord(), "name") == "Mac mini");

  // Linking: only a live Hub Profile, once on each side; the same pair again changes nothing.
  CHECK_TEST(Str(r.LinkProfile("", "p1"), "error") == "BAD_LINK");
  CHECK_TEST(Str(r.LinkProfile("Default", "root"), "error") == "BAD_LINK");
  CHECK_TEST(Str(r.LinkProfile("Default", "pin1"), "error") == "PROFILE_MISSING");
  CHECK_TEST(Str(r.LinkProfile("Default", "nobody"), "error") == "PROFILE_MISSING");
  CHECK_TEST(True(r.LinkProfile("Default", "p1")));
  CHECK_TEST(True(r.LinkProfile("Default", "p1")));
  CHECK_TEST(Str(r.LinkProfile("Default", "p2"), "error") == "ALREADY_LINKED");
  CHECK_TEST(Str(r.LinkProfile("Profile 1", "p1"), "error") == "ALREADY_LINKED");
  CHECK_TEST(r.LinkedProfiles().size() == 1 && r.LinkedProfiles()[0] == (DesktopReplica::Link{"Default", "p1"}));
  CHECK_TEST(Str(r.Status(), "phase") == "ready" && r.Status().Get("links")->items().size() == 1);
  mac.Reopen();
  CHECK_TEST(mac.replica->LinkedProfiles().size() == 1 && Str(mac.replica->Status(), "phase") == "ready");
  DesktopReplica& m = *mac.replica;

  // A pull pushes nothing, though something waits in the outbox; a sync does.
  const Json made = mac.Command(Ops({Create("mine", "pin", "s1", "b", "content", Page("Mine"))}));
  CHECK_TEST(True(made) && Int(m.Status(), "pending") == 1);
  host.Publish({Object({{"op", "node.setMeta"}, {"id", "s1"}, {"meta", Meta("Renamed on the Hub")}})});
  const size_t posts_before = mac.posts;
  const Json pulled = m.SyncPull();
  CHECK_TEST(True(pulled, "complete") && mac.posts == posts_before && Int(m.Status(), "pending") == 1 && !HostHas(host, "mine"));
  CHECK_TEST(Str(*Find(*ParseJson(m.CallText("tree", "{}")).Get("state")->Get("nodes"), "s1")->Get("meta"), "name") == "Renamed on the Hub");
  CHECK_TEST(True(ParseJson(m.CallText("sync", "{}")), "complete") && mac.posts == posts_before + 1 && Int(m.Status(), "pending") == 0);
  CHECK_TEST(HostParent(host, "mine") == "s1");

  // The guard, when a command is queued: only a few kinds of op, never a Profile, never a node outside a link, nothing is queued on a refusal.
  struct Refused { const char* what; Json ops; const char* error; };
  const std::vector<Refused> refusals = {
      {"purge", Ops({Object({{"op", "node.purge"}, {"id", "mine"}})}), "UNSAFE_OP"},
      {"collection put", Ops({Object({{"op", "collection.put"}, {"collection", "settings"}, {"key", "x"}, {"value", Object({})}})}), "UNSAFE_OP"},
      {"collection delete", Ops({Object({{"op", "collection.delete"}, {"collection", "settings"}, {"key", DesktopReplica::kHubMacKey}})}), "UNSAFE_OP"},
      {"split layout", Ops({Object({{"op", "split.setLayout"}, {"id", "mine"}})}), "UNSAFE_OP"},
      {"trash of a Profile", Ops({Object({{"op", "node.trash"}, {"id", "p1"}})}), "UNSAFE_OP"},
      {"move of a Profile", Ops({Object({{"op", "node.move"}, {"id", "p1"}, {"parent", "root"}, {"pos", "z"}})}), "UNSAFE_OP"},
      {"rename of a Profile that is not linked", Ops({Object({{"op", "node.setMeta"}, {"id", "p2"}, {"meta", Meta("Mine now")}})}), "UNSAFE_OP"},
      {"a new Profile", Ops({Create("p3", "profile", "root", "c", "meta", Meta("New"))}), "UNSAFE_OP"},
      {"a pin in an unlinked Space", Ops({Create("x", "pin", "s2", "b", "content", Page("X"))}), "NOT_LINKED"},
      {"a pin in an unlinked Profile's Favorites", Ops({Create("x", "pin", "fav:p2", "b", "content", Page("X"))}), "NOT_LINKED"},
      {"a pin in the Trash", Ops({Create("x", "pin", "trash", "b", "content", Page("X"))}), "NOT_LINKED"},
      {"a Space under root", Ops({Create("x", "space", "root", "b", "meta", Meta("X"))}), "NOT_LINKED"},
      {"a move into an unlinked Space", Ops({Object({{"op", "node.move"}, {"id", "pin1"}, {"parent", "s2"}, {"pos", "b"}})}), "NOT_LINKED"},
      {"a move out of an unlinked Space", Ops({Object({{"op", "node.move"}, {"id", "pin2"}, {"parent", "s1"}, {"pos", "b"}})}), "NOT_LINKED"},
      {"text of an unlinked pin", Ops({Object({{"op", "node.setContent"}, {"id", "pin2"}, {"content", Page("Changed")}})}), "NOT_LINKED"},
      {"trash of an unlinked pin", Ops({Object({{"op", "node.trash"}, {"id", "pin2"}})}), "NOT_LINKED"},
      {"a node this device does not know", Ops({Object({{"op", "node.trash"}, {"id", "unknown"}})}), "NOT_LINKED"},
      {"a good op then a bad one", Ops({Create("fine", "pin", "s1", "c", "content", Page("Fine")), Object({{"op", "node.purge"}, {"id", "fine"}})}), "UNSAFE_OP"},
  };
  for (const Refused& refused : refusals) {
    const Json answer = mac.Command(refused.ops);
    if (Str(answer, "error") != refused.error) std::fprintf(stderr, "guard: %s -> %s\n", refused.what, CanonicalJson(answer).c_str());
    CHECK_TEST(!True(answer) && Str(answer, "error") == refused.error);
    CHECK_TEST(Int(m.Status(), "pending") == 0);
  }
  CHECK_TEST(Str(ParseJson(m.CallText("collection", "{}")), "error") == "UNKNOWN_ACTION");
  CHECK_TEST(Str(ParseJson(m.CallText("purge", "{}")), "error") == "UNKNOWN_ACTION");
  CHECK_TEST(Str(ParseJson(m.CallText("command", "[1]")), "error") == "BAD_ARGS");

  // What is allowed: create, move within and between linked Profiles' lists, text, trash, and the way back out of the Trash (the same command, in order).
  CHECK_TEST(True(mac.Command(Ops({Create("fav1", "pin", "fav:p1", "a", "content", Page("Fav")),
                                   Object({{"op", "node.setContent"}, {"id", "mine"}, {"content", Page("Mine, renamed")}}),
                                   Object({{"op", "node.move"}, {"id", "pin1"}, {"parent", "s1"}, {"pos", "z"}}),
                                   Object({{"op", "node.trash"}, {"id", "mine"}}),
                                   Object({{"op", "node.move"}, {"id", "mine"}, {"parent", "s1"}, {"pos", "y"}}),
                                   Object({{"op", "node.setContent"}, {"id", "mine"}, {"content", Page("Back")}}),
                                   Object({{"op", "node.trash"}, {"id", "fav1"}}),
                                   Object({{"op", "node.trash"}, {"id", "fav1"}})}))));
  CHECK_TEST(True(ParseJson(m.CallText("sync", "{}")), "complete") && Int(m.Status(), "pending") == 0);
  CHECK_TEST(HostParent(host, "mine") == "s1" && HostParent(host, "fav1") == "trash" && HostParent(host, "pin2") == "s2");
  // A node in the Trash may have its text written (nothing shows; a browser whose own apply failed can still hold a node another Mac trashed), but not be put anywhere unlinked.
  CHECK_TEST(True(mac.Command(Ops({Object({{"op", "node.setContent"}, {"id", "fav1"}, {"content", Page("In the Trash")}})}))));
  CHECK_TEST(Str(mac.Command(Ops({Object({{"op", "node.move"}, {"id", "fav1"}, {"parent", "s2"}, {"pos", "b"}})})), "error") == "NOT_LINKED");
  CHECK_TEST(True(ParseJson(m.CallText("sync", "{}")), "complete") && Int(m.Status(), "pending") == 0);
  // The name of a Profile this Mac has linked is the one thing of a Profile it may write (docs/design/mac-to-mac-sync.md section 5).
  CHECK_TEST(True(mac.Command(Ops({Object({{"op", "node.setMeta"}, {"id", "p1"}, {"meta", Meta("Renamed on the joined Mac")}})}))));
  CHECK_TEST(True(ParseJson(m.CallText("sync", "{}")), "complete") && Int(m.Status(), "pending") == 0);
  CHECK_TEST(Str(*Find(*ParseJson(m.CallText("tree", "{}")).Get("state")->Get("nodes"), "p1")->Get("meta"), "name") == "Renamed on the joined Mac");

  // Before it goes out, a command is checked again: what a joined Mac queued in some other way (here, through the core directly) is refused, and the Hub is not reached.
  m.Status();
  mac.replica.reset();
  {
    Store stored(mac.disk.table());
    const auto relationship = stored.GetJson(DesktopReplica::kSealedSpace, "relationship");
    CHECK_TEST(relationship.has_value());
    Crypto crypto(provider.table());
    const auto key = crypto.ImportScalar(DecodeBase64(Str(*relationship, "scalar"), 32, 32));
    DeviceCore direct(provider.table(), mac.disk.table());
    CHECK_TEST(True(direct.SetDeviceKey(key.handle, key.public_key)));
    CHECK_TEST(True(direct.Command(Object({{"id", "sneaky"}, {"actor", Object({{"type", "user"}})},
                                           {"ops", Ops({Object({{"op", "node.purge"}, {"id", "mine"}})})}}))));
  }
  mac.Reopen();
  const int64_t head = Int(host.Call("devices"), "head");
  CHECK_TEST(Str(mac.replica->Sync(), "error") == "UNSAFE_OP" && Int(host.Call("devices"), "head") == head && Int(mac.replica->Status(), "pending") == 1);
  // It is never sent by a pull either, and a Mac with such a command cannot unlink (the command would be sent into a link that is gone, or be stuck).
  CHECK_TEST(True(mac.replica->SyncPull()));
  CHECK_TEST(Str(mac.replica->UnlinkProfile("Default"), "error") == "UNSENT_CHANGES");
}

// The one collection a joined computer writes: theme records (SPEC 6.11), checked when queued and again before sending.
void ThemeCommands() {
  OpenSslCrypto provider;
  HubFixture host(&provider);
  CHECK_TEST(True(host.Call("confirmKit")));
  host.Publish({Create("p1", "profile", "root", "a", "meta", Meta("Work")), Create("s1", "space", "p1", "a", "meta", Meta("Space one"))});
  JoinedMac mac(&provider, &host);
  const Crypto crypto(provider.table());
  ThemeContent content;
  content.toml = "name = \"Harbor\"\nrules = \"prism\"\n";
  const Json put = ThemePutCommand(crypto, "harbor", content, {});
  const Json ops = *put.Get("ops");
  auto queue = [&](const Json& list) { return mac.Command(list); };

  // Not before a Profile is linked, as for any send.
  CHECK_TEST(Str(queue(ops), "error") == "NOT_LINKED");
  CHECK_TEST(True(mac.replica->LinkProfile("Default", "p1")));
  const Json head = *ops.items()[0].Get("value");
  auto setting = [](const char* key, Json value) {
    return Object({{"op", "collection.put"}, {"collection", "settings"}, {"key", key}, {"value", value}, {"scope", "all"}});
  };
  const Json trash = Object({{"op", "node.trash"}, {"id", "s1"}});
  const std::vector<std::pair<const char*, Json>> refused = {
      {"hub.mac", Ops({setting("hub.mac", Object({{"v", 1}, {"profile", "p1"}, {"name", "Mine"}}))})},
      {"hub.vpn", Ops({setting("hub.vpn", Object({{"provider", "x"}, {"host", "100.64.0.1"}}))})},
      {"another collection", Ops({Object({{"op", "collection.put"}, {"collection", "extensions"}, {"key", "theme.harbor"}, {"value", head}, {"scope", "all"}})})},
      {"a reserved id", Ops({setting("theme.prism", head)})},
      {"theme and node ops", Ops({ops.items()[0], trash})},
      {"node and theme ops", Ops({Create("x", "pin", "s1", "b", "content", Page("X")), ops.items()[0]})},
      {"a theme key and another", Ops({ops.items()[0], setting("hub.mac", Object({}))})},
      {"a bad value", Ops({setting("theme.harbor", Object({{"v", 1}}))})},
  };
  for (const auto& [what, list] : refused) {
    const Json answer = queue(list);
    if (Str(answer, "error") != "UNSAFE_OP") std::fprintf(stderr, "theme guard: %s -> %s\n", what, CanonicalJson(answer).c_str());
    CHECK_TEST(!True(answer) && Str(answer, "error") == "UNSAFE_OP" && Int(mac.replica->Status(), "pending") == 0);
  }

  // A theme passes at queue and at send; the records are in the view at once and on the Hub after a sync, and a deletion goes the same way.
  CHECK_TEST(True(queue(ops)) && Int(mac.replica->Status(), "pending") == 1);
  auto read = [](const std::string& answer) {
    const Json parsed = ParseJson(answer);
    return std::pair<std::string, std::string>(CanonicalJson(*parsed.Get("records")), CanonicalJson(*parsed.Get("queued")));
  };
  auto on_hub = [&] { return read(CanonicalJson(host.Call("themeRecords"))); };
  auto on_mac = [&] { return read(mac.replica->CallText("themeRecords", "{}")); };
  // A command still waiting counts, and is said to be waiting until the journal has brought it back.
  const auto here = on_mac();
  CHECK_TEST(ParseJson(here.first).members().size() == 2 && here.second == "[\"harbor\"]");
  CHECK_TEST(on_hub().first == "{}");
  CHECK_TEST(True(mac.replica->Sync(), "complete") && True(mac.replica->SyncPull(), "complete") && Int(mac.replica->Status(), "pending") == 0);
  CHECK_TEST(on_hub().first == here.first && on_mac().second == "[]");
  const Json gone = ThemeDeleteCommand("harbor", ThemeHash(crypto, content), {0});
  CHECK_TEST(True(queue(*gone.Get("ops"))) && True(mac.replica->Sync(), "complete") && True(mac.replica->SyncPull(), "complete"));
  CHECK_TEST(on_hub() == on_mac() && ParseJson(on_hub().first).members().size() == 1 && Int(mac.replica->Status(), "pending") == 0);

  // Before sending: what was put into the outbox some other way is held back, and never reaches the Hub.
  int smuggled = 0;
  for (const auto& [what, list] : refused) {
    HubFixture other(&provider);
    CHECK_TEST(True(other.Call("confirmKit")));
    other.Publish({Create("p1", "profile", "root", "a", "meta", Meta("Work")), Create("s1", "space", "p1", "a", "meta", Meta("Space one"))});
    JoinedMac victim(&provider, &other);
    CHECK_TEST(True(victim.replica->LinkProfile("Default", "p1")));
    victim.replica.reset();
    {
      Store stored(victim.disk.table());
      const auto relationship = stored.GetJson(DesktopReplica::kSealedSpace, "relationship");
      CHECK_TEST(relationship.has_value());
      const auto key = crypto.ImportScalar(DecodeBase64(Str(*relationship, "scalar"), 32, 32));
      DeviceCore direct(provider.table(), victim.disk.table());
      CHECK_TEST(True(direct.SetDeviceKey(key.handle, key.public_key)));
      CHECK_TEST(True(direct.Command(Object({{"id", "sneaky"}, {"actor", Object({{"type", "user"}})}, {"ops", list}}))));
    }
    victim.Reopen();
    const int64_t before = Int(other.Call("devices"), "head");
    const Json sent = victim.replica->Sync();
    if (Str(sent, "error") != "UNSAFE_OP") std::fprintf(stderr, "theme guard at send: %s -> %s\n", what, CanonicalJson(sent).c_str());
    CHECK_TEST(Str(sent, "error") == "UNSAFE_OP" && Int(other.Call("devices"), "head") == before && Int(victim.replica->Status(), "pending") == 1);
    ++smuggled;
  }
  CHECK_TEST(smuggled == static_cast<int>(refused.size()));
}

// Look records (SPEC 6.13): a joined computer sends puts of them, checked when queued and before sending, and both sides answer them.
void LookCommandsTravel() {
  OpenSslCrypto provider;
  HubFixture host(&provider);
  CHECK_TEST(True(host.Call("confirmKit")));
  host.Publish({Create("p1", "profile", "root", "a", "meta", Meta("Work")), Create("s1", "space", "p1", "a", "meta", Meta("Space one"))});
  JoinedMac mac(&provider, &host);
  const Crypto crypto(provider.table());
  const std::string key = LookKey(crypto, "s1");
  const auto write = [](const std::string& item, const std::string& value) { return *ParseJson(LookCommands({{item, value}}).at(0).args).Get("command"); };
  const Json command = write(key, R"({"color":"#3366AA","v":1})");
  CHECK_TEST(Str(mac.Command(*command.Get("ops")), "error") == "NOT_LINKED");
  CHECK_TEST(True(mac.replica->LinkProfile("Default", "p1")));
  Json beside = Json::MakeArray();
  beside.Push(command.Get("ops")->items()[0]);
  beside.Push(Create("x", "pin", "s1", "b", "content", Page("X")));
  CHECK_TEST(Str(mac.Command(beside), "error") == "UNSAFE_OP");
  CHECK_TEST(True(mac.Command(*command.Get("ops"))));
  LookRecords here, hub;
  CHECK_TEST(ReadLookRecords(mac.replica->CallText("lookRecords", "{}"), &here) && here.values.empty() && here.queued.count(key) == 1);
  CHECK_TEST(True(mac.replica->Sync(), "complete") && True(mac.replica->SyncPull(), "complete"));
  CHECK_TEST(ReadLookRecords(mac.replica->CallText("lookRecords", "{}"), &here) && here.values.count(key) == 1 && here.queued.empty());
  CHECK_TEST(ReadLookRecords(CanonicalJson(host.Call("lookRecords")), &hub) && hub.values == here.values);
  CHECK_TEST(True(host.Call("command", Object({{"command", write(key, R"({"v":1})")}}))) && True(mac.replica->SyncPull(), "complete"));
  CHECK_TEST(ReadLookRecords(mac.replica->CallText("lookRecords", "{}"), &here) && here.values.at(key) == R"({"v":1})");
}

// The vault pin (docs/plans/v0.2/sync-phase-1.md 4.4): a command that says which vault it was planned for is queued only by that vault's Hub or replica. WRONG_VAULT is
// answered before anything is queued; no vault at all is as before.
void VaultPin() {
  OpenSslCrypto provider;
  HubFixture host(&provider);
  CHECK_TEST(True(host.Call("confirmKit")));
  host.Publish({Create("p1", "profile", "root", "a", "meta", Meta("Work")), Create("s1", "space", "p1", "a", "meta", Meta("Space one"))});
  JoinedMac mac(&provider, &host);
  const Crypto crypto(provider.table());
  CHECK_TEST(True(mac.replica->LinkProfile("Default", "p1")));
  const std::string hub_vault = Str(host.Call("status"), "vault");
  const std::string mac_vault = Str(ParseJson(mac.replica->CallText("status", "{}")), "vault");
  CHECK_TEST(!hub_vault.empty() && hub_vault == mac_vault);
  const std::string other_vault = "another-" + hub_vault;
  ThemeContent content;
  content.toml = "name = \"Harbor\"\nrules = \"prism\"\n";
  auto theme = [&](const char* id) { return ThemePutCommand(crypto, id, content, {}); };
  auto on_mac = [&](const Json& command, const Json& vault) {
    Json args = Object({{"command", command}});
    if (!vault.is_null()) args.Set("vault", vault);
    return ParseJson(mac.replica->CallText("command", CanonicalJson(args)));
  };
  auto on_hub = [&](const Json& command, const Json& vault) {
    Json args = Object({{"command", command}});
    if (!vault.is_null()) args.Set("vault", vault);
    return host.Call("command", args);
  };
  auto mac_pending = [&] { return Int(mac.replica->Status(), "pending"); };
  auto hub_records = [&] { return CanonicalJson(*host.Call("themeRecords").Get("records")); };

  // The joined computer.
  Json answer = on_mac(theme("one"), Json(other_vault));
  CHECK_TEST(!True(answer) && Str(answer, "error") == "WRONG_VAULT" && mac_pending() == 0);
  answer = on_mac(theme("one"), Json(""));
  CHECK_TEST(!True(answer) && Str(answer, "error") == "WRONG_VAULT" && mac_pending() == 0);
  answer = on_mac(theme("one"), Json(7));
  CHECK_TEST(!True(answer) && Str(answer, "error") == "BAD_ARGS" && mac_pending() == 0);
  CHECK_TEST(True(on_mac(theme("one"), Json(mac_vault))) && mac_pending() == 1);
  CHECK_TEST(True(on_mac(theme("two"), Json())) && mac_pending() == 2);  // no vault: as before
  // The records are asked the same way.
  const Json records_for = Object({{"vault", other_vault}});
  CHECK_TEST(Str(ParseJson(mac.replica->CallText("themeRecords", CanonicalJson(records_for))), "error") == "WRONG_VAULT");
  CHECK_TEST(Str(ParseJson(mac.replica->CallText("themeRecords", "{\"vault\":3}")), "error") == "BAD_ARGS");
  CHECK_TEST(True(ParseJson(mac.replica->CallText("themeRecords", CanonicalJson(Object({{"vault", mac_vault}}))))));
  CHECK_TEST(True(ParseJson(mac.replica->CallText("themeRecords", "{}"))));
  CHECK_TEST(True(mac.replica->Sync(), "complete"));

  // The Hub computer.
  const std::string before = hub_records();
  answer = on_hub(theme("three"), Json(other_vault));
  CHECK_TEST(!True(answer) && Str(answer, "error") == "WRONG_VAULT" && hub_records() == before);
  answer = on_hub(theme("three"), Json(false));
  CHECK_TEST(!True(answer) && Str(answer, "error") == "BAD_ARGS" && hub_records() == before);
  CHECK_TEST(Str(host.Call("themeRecords", records_for), "error") == "WRONG_VAULT");
  CHECK_TEST(Str(host.Call("themeRecords", Object({{"vault", 1}})), "error") == "BAD_ARGS");
  CHECK_TEST(True(host.Call("themeRecords", Object({{"vault", hub_vault}}))));
  CHECK_TEST(True(on_hub(theme("three"), Json(hub_vault))) && hub_records() != before);
  const std::string after_three = hub_records();
  CHECK_TEST(True(on_hub(theme("four"), Json())) && hub_records() != after_three);  // no vault: as before
}

// Asking the replica for themes (what theme sync does each pass) must never deliver what an earlier command left queued: that queue may hold a deletion planned for
// another vault. Counted at the replica itself: its own "sync" calls and what reached the Hub.
void AskingDoesNotDeliver() {
  OpenSslCrypto provider;
  HubFixture host(&provider);
  CHECK_TEST(True(host.Call("confirmKit")));
  host.Publish({Create("p1", "profile", "root", "a", "meta", Meta("Work")), Create("s1", "space", "p1", "a", "meta", Meta("Space one"))});
  JoinedMac mac(&provider, &host);
  const Crypto crypto(provider.table());
  CHECK_TEST(True(mac.replica->LinkProfile("Default", "p1")));
  const std::string mac_vault = Str(ParseJson(mac.replica->CallText("status", "{}")), "vault");
  ThemeContent content;
  content.toml = "name = \"Harbor\"\nrules = \"prism\"\n";
  int syncs = 0;
  auto ask = [&](const std::string& action, const std::string& args) {
    return ParseJson(AskReplicaForThemes(
        [&](const std::string& what, const std::string& with) {
          if (what == "sync") ++syncs;
          return mac.replica->CallText(what, with);
        },
        action, args));
  };
  auto command = [&](const char* id, const std::string& vault) {
    return CanonicalJson(Object({{"command", ThemePutCommand(crypto, id, content, {})}, {"vault", vault}}));
  };
  auto hub_records = [&] { return CanonicalJson(*host.Call("themeRecords").Get("records")); };
  auto pending = [&] { return Int(mac.replica->Status(), "pending"); };

  // Something waits in the replica's queue: queued by a command that was not sent (as one left behind by a failed try).
  CHECK_TEST(True(ParseJson(mac.replica->CallText("command", command("one", mac_vault)))) && pending() == 1);
  const std::string before = hub_records();

  // A question, however many times, sends nothing.
  CHECK_TEST(True(ask("status", "{}")) && True(ask("themeRecords", "{}")) && True(ask("themeRecords", CanonicalJson(Object({{"vault", mac_vault}})))));
  CHECK_TEST(syncs == 0 && pending() == 1 && hub_records() == before);
  // A command refused for another vault, one that cannot be queued, and a records question for another vault: no sync either.
  CHECK_TEST(Str(ask("command", command("two", "another-" + mac_vault)), "error") == "WRONG_VAULT");
  CHECK_TEST(Str(ask("themeRecords", CanonicalJson(Object({{"vault", "another-" + mac_vault}}))), "error") == "WRONG_VAULT");
  CHECK_TEST(Str(ask("command", "{}"), "error") == "BAD_ARGS");
  CHECK_TEST(syncs == 0 && pending() == 1 && hub_records() == before);
  // The explicit flush, pinned to another vault, is refused and delivers nothing; pinned to this one it sends what waited.
  const std::string flush_other = CanonicalJson(Object({{"vault", "another-" + mac_vault}}));
  const std::string flush_this = CanonicalJson(Object({{"vault", mac_vault}}));
  CHECK_TEST(Str(ask("flush", flush_other), "error") == "WRONG_VAULT" && pending() == 1 && hub_records() == before);
  CHECK_TEST(True(ask("flush", flush_this)) && pending() == 0 && hub_records() != before);
  const std::string after_flush = hub_records();
  const int syncs_then = syncs;
  CHECK_TEST(True(ask("flush", flush_this)) && syncs == syncs_then);  // nothing waits: nothing is sent
  // And a command that was accepted, pinned to this vault, sends: its own.
  CHECK_TEST(True(ask("command", command("three", mac_vault))) && syncs == syncs_then + 1);
  CHECK_TEST(pending() == 0 && hub_records() != after_flush);
}

// A pass that the link judges paused (another party) does not flush what waits in the replica's queue; the first pass after the owner is back does. The pass is the
// host's rule in miniature: judge the link, flush only when it runs, with the vault the pass is bound to.
void PausedPassDoesNotFlush() {
  OpenSslCrypto provider;
  HubFixture host(&provider);
  CHECK_TEST(True(host.Call("confirmKit")));
  host.Publish({Create("p1", "profile", "root", "a", "meta", Meta("Work")), Create("s1", "space", "p1", "a", "meta", Meta("Space one"))});
  JoinedMac mac(&provider, &host);
  const Crypto crypto(provider.table());
  CHECK_TEST(True(mac.replica->LinkProfile("Default", "p1")));
  const std::string mac_vault = Str(ParseJson(mac.replica->CallText("status", "{}")), "vault");
  ThemeContent content;
  content.toml = "name = \"Harbor\"\nrules = \"prism\"\n";
  auto hub_records = [&] { return CanonicalJson(*host.Call("themeRecords").Get("records")); };
  auto pending = [&] { return Int(mac.replica->Status(), "pending"); };
  // A change queued while the Hub could not be reached.
  const Json queued = Object({{"command", ThemePutCommand(crypto, "queued", content, {})}, {"vault", mac_vault}});
  CHECK_TEST(True(ParseJson(mac.replica->CallText("command", CanonicalJson(queued)))) && pending() == 1);
  const std::string before = hub_records();

  const ConfigOwnerRead owner{ConfigOwnerRead::Kind::kPresent, ConfigOwner{"acct-a", mac_vault}, false};
  int flushes = 0;
  auto pass = [&](const ConfigParty& party) {
    const ConfigLinkState state = JudgeConfigLink(owner, party);
    if (!ConfigLinkRuns(state)) return state;  // paused: nothing is asked
    AskReplicaForThemes(
        [&](const std::string& what, const std::string& with) {
          if (what == "sync") ++flushes;
          return mac.replica->CallText(what, with);
        },
        "flush", PinToVault("{}", party.vault));
    return state;
  };
  // Another account's vault is open: paused. Nothing goes, the queue stays.
  CHECK_TEST(pass(ConfigParty{"acct-b", "another-" + mac_vault}) == ConfigLinkState::kOther);
  CHECK_TEST(flushes == 0 && pending() == 1 && hub_records() == before);
  // The owner is back: the first pass sends what waited.
  CHECK_TEST(pass(ConfigParty{"acct-a", mac_vault}) == ConfigLinkState::kSame);
  CHECK_TEST(flushes == 1 && pending() == 0 && hub_records() != before);
}

// Site icon records (SPEC 6.12): a joined computer may send puts of exactly the shapes, checked when queued and again before sending; only the Hub computer deletes.
void IconCommands() {
  using crescent::sync::testing::MakePng;
  OpenSslCrypto provider;
  HubFixture host(&provider);
  CHECK_TEST(True(host.Call("confirmKit")));
  host.Publish({Create("p1", "profile", "root", "a", "meta", Meta("Work")), Create("s1", "space", "p1", "a", "meta", Meta("Space one")),
                Create("pin1", "pin", "s1", "a", "content", Page("One"))});
  JoinedMac mac(&provider, &host);
  const Crypto crypto(provider.table());
  const Bytes png = MakePng(1);
  const std::string page = IconPageKey(crypto, "p1", "https://example.com/one");
  IconPublishInput input;
  input.pages = {{{page}, png}};
  const Json put = IconPublishPlan(PlanIconPublish(crypto, input)).commands.at(0);
  const Json ops = *put.Get("ops");
  CHECK_TEST(ops.items().size() == 2);
  auto setting = [](const std::string& key, Json value, const char* scope = "all") {
    return Object({{"op", "collection.put"}, {"collection", "settings"}, {"key", key.c_str()}, {"value", value}, {"scope", scope}});
  };
  CHECK_TEST(Str(mac.Command(ops), "error") == "NOT_LINKED");  // not before a Profile is linked, as for any send
  CHECK_TEST(True(mac.replica->LinkProfile("Default", "p1")));
  const Json image = *ops.items()[0].Get("value");
  const Json mapping = *ops.items()[1].Get("value");
  const std::string image_key = Str(ops.items()[0], "key"), page_key = Str(ops.items()[1], "key");
  Json wrong_picture = image;
  wrong_picture.Set("size", 16);
  const Json trash = Object({{"op", "node.trash"}, {"id", "s1"}});
  const Json del = Object({{"op", "collection.delete"}, {"collection", "settings"}, {"key", page_key.c_str()}});
  const std::vector<std::pair<const char*, Json>> refused = {
      {"a delete", Ops({del})},
      {"puts and a delete", Ops({ops.items()[0], ops.items()[1], del})},
      {"puts and a node op", Ops({ops.items()[0], ops.items()[1], trash})},
      {"a node op and puts", Ops({Create("x", "pin", "s1", "b", "content", Page("X")), ops.items()[0]})},
      {"an icon put and another key", Ops({ops.items()[0], setting("hub.mac", Object({}))})},
      {"another collection", Ops({Object({{"op", "collection.put"}, {"collection", "extensions"}, {"key", page_key.c_str()}, {"value", mapping}, {"scope", "all"}})})},
      {"the phones scope", Ops({setting(page_key, mapping, "phones")})},
      {"an image of the wrong size", Ops({setting(image_key, wrong_picture)})},
      {"an image under another hash", Ops({setting("icon." + std::string(32, '0'), image)})},
      {"a mapping of a later version", Ops({setting(page_key, Object({{"v", 2}, {"img", "x"}}))})},
      {"a mapping with an extra member", Ops({setting(page_key, Object({{"v", 1}, {"img", Str(mapping, "img").c_str()}, {"url", "https://example.com/one"}}))})},
  };
  for (const auto& [what, list] : refused) {
    const Json answer = mac.Command(list);
    if (Str(answer, "error") != "UNSAFE_OP") std::fprintf(stderr, "icon guard: %s -> %s\n", what, CanonicalJson(answer).c_str());
    CHECK_TEST(!True(answer) && Str(answer, "error") == "UNSAFE_OP" && Int(mac.replica->Status(), "pending") == 0);
  }
  // Puts pass at queue and at send; the records are in the view at once (and said to wait), and on the Hub after a sync.
  CHECK_TEST(True(mac.Command(ops)) && Int(mac.replica->Status(), "pending") == 1);
  auto read = [](const std::string& answer) {
    const Json parsed = ParseJson(answer);
    return std::pair<std::string, std::string>(CanonicalJson(*parsed.Get("records")), CanonicalJson(*parsed.Get("queued")));
  };
  const auto here = read(mac.replica->CallText("iconRecords", "{}"));
  CHECK_TEST(ParseJson(here.first).members().size() == 2 && ParseJson(here.second).items().size() == 2);
  CHECK_TEST(read(CanonicalJson(host.Call("iconRecords"))).first == "{}");
  CHECK_TEST(True(mac.replica->Sync(), "complete") && True(mac.replica->SyncPull(), "complete") && Int(mac.replica->Status(), "pending") == 0);
  const auto on_hub = read(CanonicalJson(host.Call("iconRecords")));
  CHECK_TEST(on_hub.first == here.first && read(mac.replica->CallText("iconRecords", "{}")).second == "[]");
  // The Hub computer asks for what the confirmed state keeps; a pin of a linked Profile keeps its page.
  const Json held = host.Call("iconRecords", Object({{"held", true}}));
  CHECK_TEST(True(held, "whole") && held.Get("held")->is_array());
  // ...and the clean-up it makes (nothing keeps the page, which no pin has the address of) is a delete the Hub computer sends and takes at once; the joined computer's guard would refuse it.
  IconAnswer answer;
  CHECK_TEST(ReadIconRecords(provider.table(), CanonicalJson(held), &answer) && answer.has_held && answer.held.size() == 1 && !answer.held.count(page) && answer.records.pages.size() == 1);
  IconCleanupInput cleanup;
  cleanup.records = answer.records;
  cleanup.held = answer.held;
  cleanup.whole = answer.has_held;
  cleanup.now_ms = kIconGraceMillis;
  cleanup.unreferenced_since = {{page_key, 0}};
  const IconCleanupPlan swept = PlanIconCleanup(cleanup);
  CHECK_TEST(swept.deleted == 2 && swept.commands.size() == 1 && !IconOpsAllowed(crypto, *swept.commands[0].Get("ops")));
  CHECK_TEST(True(host.Call("command", Object({{"command", swept.commands[0]}}))));
  CHECK_TEST(read(CanonicalJson(host.Call("iconRecords"))).first == "{}");
  // Before sending: what was put into the outbox some other way is held back, and never reaches the Hub.
  int smuggled = 0;
  for (const auto& [what, list] : refused) {
    HubFixture other(&provider);
    CHECK_TEST(True(other.Call("confirmKit")));
    other.Publish({Create("p1", "profile", "root", "a", "meta", Meta("Work")), Create("s1", "space", "p1", "a", "meta", Meta("Space one"))});
    JoinedMac victim(&provider, &other);
    CHECK_TEST(True(victim.replica->LinkProfile("Default", "p1")));
    victim.replica.reset();
    {
      Store stored(victim.disk.table());
      const auto relationship = stored.GetJson(DesktopReplica::kSealedSpace, "relationship");
      CHECK_TEST(relationship.has_value());
      const auto key = crypto.ImportScalar(DecodeBase64(Str(*relationship, "scalar"), 32, 32));
      DeviceCore direct(provider.table(), victim.disk.table());
      CHECK_TEST(True(direct.SetDeviceKey(key.handle, key.public_key)));
      CHECK_TEST(True(direct.Command(Object({{"id", "sneaky"}, {"actor", Object({{"type", "user"}})}, {"ops", list}}))));
    }
    victim.Reopen();
    const int64_t before = Int(other.Call("devices"), "head");
    const Json sent = victim.replica->Sync();
    if (Str(sent, "error") != "UNSAFE_OP") std::fprintf(stderr, "icon guard at send: %s -> %s\n", what, CanonicalJson(sent).c_str());
    CHECK_TEST(Str(sent, "error") == "UNSAFE_OP" && Int(other.Call("devices"), "head") == before && Int(victim.replica->Status(), "pending") == 1);
    ++smuggled;
  }
  CHECK_TEST(smuggled == static_cast<int>(refused.size()));
}

// Computer records (SPEC 6.14, docs/plans/v0.2/sync-phase-1.md 3.4): a joined computer may send exactly one op, alone in its command: a put of its own `dev.<device>` row. Not another
// device's, not a delete, not mixed with a theme op or a node op, not a row that is not live; the `configRecords` action reads the rows the way `themeRecords` reads theme rows.
void ComputerRecords() {
  OpenSslCrypto provider;
  HubFixture host(&provider);
  CHECK_TEST(True(host.Call("confirmKit")));
  host.Publish({Create("p1", "profile", "root", "a", "meta", Meta("Work")), Create("s1", "space", "p1", "a", "meta", Meta("Space one"))});
  JoinedMac mac(&provider, &host);
  const Crypto crypto(provider.table());
  const std::string hub_device = Str(host.Call("status"), "device");
  const std::string mac_device = Str(ParseJson(mac.replica->CallText("status", "{}")), "device");
  const std::string vault = Str(host.Call("status"), "vault");
  CHECK_TEST(hub_device.size() == 22 && mac_device.size() == 22 && hub_device != mac_device && !vault.empty());
  DevRecord record;
  record.os = "macos";
  record.name = "Joined Mac";
  record.on = {"themes"};
  const Json own = DevPutCommand(mac_device, record);
  const Json ops = *own.Get("command")->Get("ops");
  CHECK_TEST(RequiredReaderVersion(*own.Get("command")) == 2);
  const Json theme_ops = *ThemePutCommand(crypto, "harbor", [] { ThemeContent content; content.toml = "name = \"Harbor\"\nrules = \"prism\"\n"; return content; }(), {}).Get("ops");
  // Each case is built from the device id of the replica it is tried on, so a refusal at send time is that one rule and not "another device's row".
  auto cases_for = [&](const std::string& self_id, const std::string& other_id) {
    auto setting = [](const std::string& key, Json stored, const char* scope) {
      return Object({{"op", "collection.put"}, {"collection", "settings"}, {"key", key.c_str()}, {"value", std::move(stored)}, {"scope", scope}});
    };
    const Json self_ops = *DevPutCommand(self_id, record).Get("command")->Get("ops");
    const Json row = *self_ops.items()[0].Get("value");
    const Json del = Object({{"op", "collection.delete"}, {"collection", "settings"}, {"key", ("dev." + self_id).c_str()}});
    Json extra = row;
    extra.Set("by", "me");
    return std::vector<std::pair<const char*, Json>>{
        {"the Hub computer's row", Ops({setting("dev." + other_id, row, "all")})},
        {"a row of a device that does not exist", Ops({setting("dev." + std::string(22, 'Z'), row, "all")})},
        {"a delete of its own row", Ops({del})},
        {"its own row twice", Ops({self_ops.items()[0], self_ops.items()[0]})},
        {"its own row and another's", Ops({self_ops.items()[0], setting("dev." + other_id, row, "all")})},
        {"its own row and a theme", Ops({self_ops.items()[0], theme_ops.items()[0]})},
        {"a theme and its own row", Ops({theme_ops.items()[0], self_ops.items()[0]})},
        {"its own row and a node op", Ops({self_ops.items()[0], Object({{"op", "node.trash"}, {"id", "s1"}})})},
        {"a node op and its own row", Ops({Create("x", "pin", "s1", "b", "content", Page("X")), self_ops.items()[0]})},
        {"the phones scope", Ops({setting("dev." + self_id, row, "phones")})},
        {"a part row of its key", Ops({setting("dev." + self_id + ":0", row, "all")})},
        {"a row of a later format", Ops({setting("dev." + self_id, Object({{"v", 2}}), "all")})},
        {"a row with an extra member", Ops({setting("dev." + self_id, extra, "all")})},
        {"a row that is not a row", Ops({setting("dev." + self_id, Object({{"v", 1}}), "all")})},
        {"another collection", Ops({Object({{"op", "collection.put"}, {"collection", "extensions"}, {"key", ("dev." + self_id).c_str()}, {"value", row}, {"scope", "all"}})})},
    };
  };
  const std::vector<std::pair<const char*, Json>> refused = cases_for(mac_device, hub_device);

  // Not before a Profile is linked, as for any send.
  CHECK_TEST(Str(mac.Command(ops), "error") == "NOT_LINKED");
  CHECK_TEST(True(mac.replica->LinkProfile("Default", "p1")));
  for (const auto& [what, list] : refused) {
    const Json answer = mac.Command(list);
    if (Str(answer, "error") != "UNSAFE_OP") std::fprintf(stderr, "dev record guard: %s -> %s\n", what, CanonicalJson(answer).c_str());
    CHECK_TEST(!True(answer) && Str(answer, "error") == "UNSAFE_OP" && Int(mac.replica->Status(), "pending") == 0);
  }

  // Its own row passes at queue and at send. It is in the view at once and said to wait; on the Hub after a sync.
  auto read = [](const std::string& answer) {
    DevRecords records;
    CHECK_TEST(ReadDevRecords(answer, &records));
    return records;
  };
  CHECK_TEST(read(CanonicalJson(host.Call("configRecords"))).by_device.empty());
  CHECK_TEST(True(mac.Command(ops)) && Int(mac.replica->Status(), "pending") == 1);
  const DevRecords here = read(mac.replica->CallText("configRecords", "{}"));
  CHECK_TEST(here.by_device.size() == 1 && here.by_device.at(mac_device).kind == DevRead::Kind::kLive && here.by_device.at(mac_device).record == record);
  CHECK_TEST(here.queued == (std::set<std::string>{mac_device}));
  CHECK_TEST(read(CanonicalJson(host.Call("configRecords"))).by_device.empty());
  CHECK_TEST(True(mac.replica->Sync(), "complete") && True(mac.replica->SyncPull(), "complete") && Int(mac.replica->Status(), "pending") == 0);
  const DevRecords on_hub = read(CanonicalJson(host.Call("configRecords")));
  CHECK_TEST(on_hub.by_device.size() == 1 && on_hub.by_device.at(mac_device).record == record && on_hub.queued.empty());
  CHECK_TEST(read(mac.replica->CallText("configRecords", "{}")).queued.empty());
  // The Hub's own members are the ones whose rows are used.
  DevStatus status;
  CHECK_TEST(ReadDevStatus(CanonicalJson(host.Call("status")), &status) && status.device == hub_device && status.members.count(mac_device) == 1 && status.members.count(hub_device) == 1);
  CHECK_TEST(ActiveDevRecords(on_hub, status.members).count(mac_device) == 1 && ActiveDevRecords(on_hub, {hub_device}).empty());
  // The same row again after a change, written over the first.
  record.on = {};
  CHECK_TEST(True(mac.Command(*DevPutCommand(mac_device, record).Get("command")->Get("ops"))) && True(mac.replica->Sync(), "complete") && True(mac.replica->SyncPull(), "complete"));
  CHECK_TEST(read(CanonicalJson(host.Call("configRecords"))).by_device.at(mac_device).record.on.empty());

  // The Hub computer writes its own the same way, and could write any other key too (it is not the joined computer's guard that holds it).
  DevRecord hub_record = record;
  hub_record.name = "The Hub";
  hub_record.on = {"themes"};
  CHECK_TEST(True(host.Call("command", DevPutCommand(hub_device, hub_record))));
  CHECK_TEST(read(CanonicalJson(host.Call("configRecords"))).by_device.size() == 2);
  CHECK_TEST(True(mac.replica->SyncPull(), "complete") && read(mac.replica->CallText("configRecords", "{}")).by_device.size() == 2);

  // The records are asked for the vault the caller planned for; a command is queued only by that vault's Hub or replica.
  const Json for_other = Object({{"vault", "another-" + vault}});
  CHECK_TEST(Str(ParseJson(mac.replica->CallText("configRecords", CanonicalJson(for_other))), "error") == "WRONG_VAULT");
  CHECK_TEST(Str(ParseJson(mac.replica->CallText("configRecords", "{\"vault\":3}")), "error") == "BAD_ARGS");
  CHECK_TEST(True(ParseJson(mac.replica->CallText("configRecords", CanonicalJson(Object({{"vault", vault}}))))));
  CHECK_TEST(Str(host.Call("configRecords", for_other), "error") == "WRONG_VAULT");
  CHECK_TEST(Str(host.Call("configRecords", Object({{"vault", 1}})), "error") == "BAD_ARGS");
  CHECK_TEST(True(host.Call("configRecords", Object({{"vault", vault}}))));
  {
    Json wrong = own;
    wrong.Set("vault", "another-" + vault);
    CHECK_TEST(Str(ParseJson(mac.replica->CallText("command", CanonicalJson(wrong))), "error") == "WRONG_VAULT" && Int(mac.replica->Status(), "pending") == 0);
    Json right = own;
    right.Set("vault", vault);
    CHECK_TEST(True(ParseJson(mac.replica->CallText("command", CanonicalJson(right)))) && Int(mac.replica->Status(), "pending") == 1);
    CHECK_TEST(True(mac.replica->Sync(), "complete"));
  }

  // Before sending: what was put into the outbox some other way is held back, and never reaches the Hub. The ops are that replica's own, not the first computer's.
  int smuggled = 0;
  for (const char* what : {"the Hub computer's row", "a row of a device that does not exist", "a delete of its own row", "its own row twice", "its own row and another's",
                           "its own row and a theme", "a theme and its own row", "its own row and a node op", "a node op and its own row", "the phones scope", "a part row of its key",
                           "a row of a later format", "a row with an extra member", "a row that is not a row", "another collection"}) {
    HubFixture other(&provider);
    CHECK_TEST(True(other.Call("confirmKit")));
    other.Publish({Create("p1", "profile", "root", "a", "meta", Meta("Work")), Create("s1", "space", "p1", "a", "meta", Meta("Space one"))});
    JoinedMac victim(&provider, &other);
    CHECK_TEST(True(victim.replica->LinkProfile("Default", "p1")));
    const std::string victim_id = Str(ParseJson(victim.replica->CallText("status", "{}")), "device");
    const std::string other_hub = Str(other.Call("status"), "device");
    Json list;
    for (const auto& [name, ops_of] : cases_for(victim_id, other_hub)) {
      if (std::string(name) == what) list = ops_of;
    }
    CHECK_TEST(list.is_array());
    victim.replica.reset();
    {
      Store stored(victim.disk.table());
      const auto relationship = stored.GetJson(DesktopReplica::kSealedSpace, "relationship");
      CHECK_TEST(relationship.has_value());
      const auto key = crypto.ImportScalar(DecodeBase64(Str(*relationship, "scalar"), 32, 32));
      DeviceCore direct(provider.table(), victim.disk.table());
      CHECK_TEST(True(direct.SetDeviceKey(key.handle, key.public_key)));
      CHECK_TEST(True(direct.Command(Object({{"id", "sneaky"}, {"actor", Object({{"type", "user"}})}, {"ops", list}}))));
    }
    victim.Reopen();
    const int64_t before = Int(other.Call("devices"), "head");
    const Json sent = victim.replica->Sync();
    if (Str(sent, "error") != "UNSAFE_OP") std::fprintf(stderr, "dev record guard at send: %s -> %s\n", what, CanonicalJson(sent).c_str());
    CHECK_TEST(Str(sent, "error") == "UNSAFE_OP" && Int(other.Call("devices"), "head") == before && Int(victim.replica->Status(), "pending") == 1);
    ++smuggled;
  }
  CHECK_TEST(smuggled == static_cast<int>(refused.size()));

  // The row the command was planned from is still the row: the guarded write is accepted. A row that changes before the command is accepted is kept.
  {
    DevRecords before;
    CHECK_TEST(ReadDevRecords(mac.replica->CallText("configRecords", "{}"), &before));
    DevSeen seen;
    seen.queued = before.queued.count(mac_device) > 0;
    if (const auto found = before.by_device.find(mac_device); found != before.by_device.end()) {
      seen.present = true;
      seen.scope = found->second.scope;
      seen.value = found->second.value;
    }
    DevRecord next = record;
    next.on = {"themes"};
    std::string guarded;
    CHECK_TEST(DevGuardedPut(mac_device, next, seen, &guarded));
    Json pinned = ParseJson(guarded);
    pinned.Set("vault", vault);
    CHECK_TEST(True(ParseJson(mac.replica->CallText("command", CanonicalJson(pinned)))) && Int(mac.replica->Status(), "pending") == 1);
    CHECK_TEST(True(mac.replica->Sync(), "complete") && True(mac.replica->SyncPull(), "complete"));
    CHECK_TEST(read(CanonicalJson(host.Call("configRecords"))).by_device.at(mac_device).record.on == std::vector<std::string>{"themes"});

    CHECK_TEST(ReadDevRecords(mac.replica->CallText("configRecords", "{}"), &before));
    seen = DevSeen();
    seen.queued = before.queued.count(mac_device) > 0;
    if (const auto found = before.by_device.find(mac_device); found != before.by_device.end()) {
      seen.present = true;
      seen.scope = found->second.scope;
      seen.value = found->second.value;
    }
    Json later = Json::MakeObject();
    later.Set("v", 2);
    Json op = Object({{"op", "collection.put"}, {"collection", "settings"}, {"key", ("dev." + mac_device).c_str()}, {"value", later}, {"scope", "all"}});
    Json command = Object({{"actor", Object({{"type", "user"}, {"name", "config-sync"}})}, {"ops", Ops({std::move(op)})}});
    CHECK_TEST(True(host.Call("command", Object({{"command", std::move(command)}}))));
    CHECK_TEST(True(mac.replica->SyncPull(), "complete"));
    CHECK_TEST(DevGuardedPut(mac_device, next, seen, &guarded));
    const Json stale = ParseJson(mac.replica->CallText("command", guarded));
    CHECK_TEST(Str(stale, "error") == "STALE_RECORD" && Int(mac.replica->Status(), "pending") == 0);
    DevRecords after;
    CHECK_TEST(ReadDevRecords(mac.replica->CallText("configRecords", "{}"), &after));
    CHECK_TEST(after.by_device.at(mac_device).kind == DevRead::Kind::kUnknownVersion);
  }
}

void WatchSeesTheJournal() {
  OpenSslCrypto provider;
  HubFixture host(&provider);
  CHECK_TEST(True(host.Call("confirmKit")));
  host.Publish({Create("p1", "profile", "root", "a", "meta", Meta("Work")), Create("s1", "space", "p1", "a", "meta", Meta("Space one"))});
  JoinedMac mac(&provider, &host);
  DesktopReplica& r = *mac.replica;
  CHECK_TEST(True(r.SyncPull(), "complete"));
  const size_t posts = mac.posts;
  CHECK_TEST(!r.PrepareHostedWatch());
  // Nothing new: the long poll answers "no change" and asks for nothing to be applied or sent.
  Json quiet = r.Watch(1);
  CHECK_TEST(True(quiet) && !True(quiet, "changed"));
  const auto began = Clock::now();
  CHECK_TEST(True(r.Watch(100)) && Clock::now() - began < std::chrono::seconds(4));  // a long wait is clamped to three seconds, never an error
  // Something lands in the journal: the next watch says so, and still applies nothing (the pull is what applies it).
  host.Publish({Create("pin1", "pin", "s1", "a", "content", Page("One"))});
  Json loud = r.Watch(1);
  CHECK_TEST(True(loud) && True(loud, "changed"));
  CHECK_TEST(Int(r.Status(), "pending") == 0 && mac.posts == posts);
  CHECK_TEST(True(r.Watch(1), "changed"));  // still there: nothing was applied
  CHECK_TEST(True(r.SyncPull(), "complete"));
  CHECK_TEST(!True(r.Watch(1), "changed"));  // a pull brought it in
  // A queued command is not sent by a watch.
  CHECK_TEST(True(r.LinkProfile("Default", "p1")));
  CHECK_TEST(True(mac.Command(Ops({Create("mine", "pin", "s1", "b", "content", Page("Mine"))}))) && Int(r.Status(), "pending") == 1);
  const size_t before_watch = mac.posts;
  CHECK_TEST(True(r.Watch(1)) && mac.posts == before_watch && Int(r.Status(), "pending") == 1);
  // A Hub that does not answer: the watch fails like any call, and the replica is not harmed.
  mac.offline = true;
  const Json failed = r.Watch(1);
  CHECK_TEST(!True(failed) && Str(failed, "error") == "UNAVAILABLE");
  mac.offline = false;
  CHECK_TEST(True(r.Watch(1)));
  // Not opened: refused.
  DesktopReplica idle(mac.config);
  CHECK_TEST(Str(idle.Watch(1), "error") == "NOT_READY");
}

void QaOutboxStaysRefused() {
  OpenSslCrypto provider;
  HubFixture host(&provider);
  CHECK_TEST(True(host.Call("confirmKit")));
  host.Publish({Create("p1", "profile", "root", "a", "meta", Meta("Bound")),
                Create("p2", "profile", "root", "b", "meta", Meta("Other")),
                Create("old-space", "space", "p1", "a", "meta", Meta("Movable"))});
  JoinedMac mac(&provider, &host);
  // A pin made by an earlier QA build into a movable Space waits in the outbox.
  mac.replica.reset();
  {
    Store stored(mac.disk.table());
    const auto relationship = stored.GetJson(DesktopReplica::kSealedSpace, "relationship");
    CHECK_TEST(relationship.has_value());
    Crypto crypto(provider.table());
    const auto key = crypto.ImportScalar(DecodeBase64(Str(*relationship, "scalar"), 32, 32));
    DeviceCore old_client(provider.table(), mac.disk.table());
    CHECK_TEST(True(old_client.SetDeviceKey(key.handle, key.public_key)));
    CHECK_TEST(True(old_client.Command(Object({{"id", "old-create"}, {"actor", Object({{"type", "user"}})},
                                              {"ops", Ops({Create("old-create", "pin", "old-space", "a", "content", Page("Old queued pin"))})}}))));
  }
  mac.Reopen();
  // Linking now does not make it sendable: it was made before there was a general rule.
  CHECK_TEST(True(mac.replica->LinkProfile("Default", "p1")));
  const int64_t head = Int(host.Call("devices"), "head");
  CHECK_TEST(!True(mac.replica->Sync()) && Int(host.Call("devices"), "head") == head && Int(mac.replica->Status(), "pending") == 1);
  CHECK_TEST(Str(mac.replica->Sync(), "error") == "PROFILE_MISSING");  // the older rule: no dedicated QA binding to write into
}

void LegacyBindingIsOneLink() {
  OpenSslCrypto provider;
  HubFixture host(&provider);
  CHECK_TEST(True(host.Call("confirmKit")));
  host.Publish({Create("p1", "profile", "root", "a", "meta", Meta("Bound")), Create("p2", "profile", "root", "b", "meta", Meta("Other"))});
  JoinedMac mac(&provider, &host);
  CHECK_TEST(True(mac.replica->BindProfile("local", "p1")));
  CHECK_TEST(mac.replica->LinkedProfiles().size() == 1 && mac.replica->LinkedProfiles()[0] == (DesktopReplica::Link{"local", "p1"}));
  CHECK_TEST(Str(mac.replica->Status(), "phase") == "projectProfile");  // the QA slice's own phases stay as they were
  // The same pair as a link is the same link; another is refused; the guard is not on yet (no general rule before the first link call).
  CHECK_TEST(True(mac.replica->LinkProfile("local", "p1")) && mac.replica->LinkedProfiles().size() == 1);
  CHECK_TEST(Str(mac.replica->LinkProfile("other", "p2"), "error") == "" && mac.replica->LinkedProfiles().size() == 2);
  mac.Reopen();
  CHECK_TEST(mac.replica->LinkedProfiles().size() == 2);
}

void UnlinkAndRelink() {
  OpenSslCrypto provider;
  HubFixture host(&provider);
  CHECK_TEST(True(host.Call("confirmKit")));
  host.Publish({Create("p1", "profile", "root", "a", "meta", Meta("Work")),
                Create("s1", "space", "p1", "a", "meta", Meta("Space one"))});
  JoinedMac mac(&provider, &host);
  CHECK_TEST(Str(mac.replica->UnlinkProfile("Default"), "error") == "NOT_LINKED");
  CHECK_TEST(True(mac.replica->LinkProfile("Default", "p1")));
  CHECK_TEST(True(mac.Command(Ops({Create("a", "pin", "s1", "a", "content", Page("A"))}))));
  CHECK_TEST(Str(mac.replica->UnlinkProfile("Default"), "error") == "UNSENT_CHANGES");
  CHECK_TEST(True(mac.replica->Sync(), "complete"));
  CHECK_TEST(True(mac.replica->UnlinkProfile("Default")) && mac.replica->LinkedProfiles().empty());
  CHECK_TEST(Str(mac.Command(Ops({Create("b", "pin", "s1", "a", "content", Page("B"))})), "error") == "NOT_LINKED");
  CHECK_TEST(Str(mac.replica->Status(), "phase") == "selectProfile");
  mac.Reopen();
  CHECK_TEST(mac.replica->LinkedProfiles().empty());
  CHECK_TEST(True(mac.replica->LinkProfile("Default", "p1")) && True(mac.Command(Ops({Create("b", "pin", "s1", "b", "content", Page("B"))}))));
  CHECK_TEST(True(mac.replica->Sync(), "complete") && HostHas(host, "a") && HostHas(host, "b"));
  // A Hub that purges the linked Profile: the link stays (the host decides), nothing can be sent into it.
  host.Publish({Object({{"op", "node.trash"}, {"id", "p1"}}), Object({{"op", "node.purge"}, {"id", "p1"}})});
  CHECK_TEST(True(mac.replica->SyncPull()));
  CHECK_TEST(mac.replica->LinkedProfiles().size() == 1);
  CHECK_TEST(Str(mac.Command(Ops({Create("c", "pin", "s1", "c", "content", Page("C"))})), "error") == "NOT_LINKED");
  CHECK_TEST(Str(mac.replica->Status(), "phase") == "ready");
}

struct RawListener {
  RawListener() {
    fd = socket(AF_INET, SOCK_STREAM, 0);
    CHECK_TEST(fd >= 0);
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK_TEST(bind(fd, reinterpret_cast<sockaddr*>(&local), sizeof(local)) == 0);
    CHECK_TEST(listen(fd, 1) == 0);
    socklen_t size = sizeof(local);
    CHECK_TEST(getsockname(fd, reinterpret_cast<sockaddr*>(&local), &size) == 0);
    route = DesktopHubRoute::Parse("127.0.0.1", ntohs(local.sin_port), true);
    CHECK_TEST(route.has_value());
  }

  ~RawListener() { close(fd); }

  int Accept() const {
    pollfd ready{fd, POLLIN, 0};
    CHECK_TEST(poll(&ready, 1, 1000) == 1);
    const int peer = accept(fd, nullptr, nullptr);
    CHECK_TEST(peer >= 0);
    return peer;
  }

  int fd = -1;
  std::optional<DesktopHubRoute> route;
};

void HostedVault() {
  OpenSslCrypto provider;
  const Crypto crypto(provider.table());
  const KeyPair signer = crypto.Generate(), other = crypto.Generate();
  E2eStore founder_disk, client_disk;
  Hub vault(&crypto);
  int hosted_requests = 0;
  bool offline = false;
  bool wrong_signer = false;
  // The service's signed refusal of every write (a lapsed plan), or of new members only (a full plan).
  std::string refuse_writes, refuse_members;
  std::function<void()> before_member;  // what another computer does just before a membership record arrives
  std::string prefix;
  auto transport = [&](const HttpRequest& request) {
    ++hosted_requests;
    if (offline) return Down();
    CHECK_TEST(request.target.starts_with(prefix + "/v2/"));
    const std::string route = request.target.substr(prefix.size());
    const std::string device = request.headers.at("Crescent-Device");
    const std::string signature = request.headers.at("Crescent-Signature");
    const RequestParts signed_request{request.method, request.target, ToBytes(request.body),
        std::stoll(request.headers.at("Crescent-Timestamp")), request.headers.at("Crescent-Nonce"), device};
    const auto member = vault.MemberOf(device);
    Json body;
    int status = 200;
    if (route == "/v2/vault" && !vault.has_vault()) {
      const Json record = ParseJson(request.body);
      const auto chain = ApplyRecord(crypto, nullptr, record);
      CHECK_TEST(VerifyRequest(crypto, chain.members.at(device).public_key, signed_request, signature));
      body = vault.CreateVault(record, Now());
    } else if (!member) {
      return HttpResponse{.status = 401, .headers = {}, .body = "{}"};
    } else {
      CHECK_TEST(VerifyRequest(crypto, member->public_key, signed_request, signature));
      auto unscoped = signed_request;
      unscoped.path = route;
      CHECK_TEST(!VerifyRequest(crypto, member->public_key, unscoped, signature));
      if (!member->active) {
        body = Object({{"ok", false}, {"error", "DEVICE_REVOKED"}});
      } else if (route.starts_with("/v2/ops?after=")) {
        body = vault.Pull(device, std::stoll(route.substr(14)), 100, Now());
      } else if (!refuse_writes.empty() && request.method != "GET" && route != "/v2/ack") {
        body = Object({{"ok", false}, {"error", refuse_writes}});
      } else if (route == "/v2/members" && !refuse_members.empty()) {
        body = Object({{"ok", false}, {"error", refuse_members}});
      } else if (route == "/v2/members") {
        if (const auto act = std::exchange(before_member, nullptr)) act();
        try {
          body = vault.AppendMember(ParseJson(request.body), Now());
        } catch (const ProtocolError& error) {
          body = Object({{"ok", false}, {"error", std::string(error.code())}});
        }
      } else if (route == "/v2/ops") {
        body = vault.Append(ParseJson(request.body), Now());
      } else if (route == "/v2/ack") {
        body = vault.Ack(device, *ParseJson(request.body).Get("seq"), Now());
      } else if (route == "/v2/bootstrap") {
        body = vault.Bootstrap(device, Now());
      } else {
        CHECK_TEST(false);
      }
    }
    if (!True(body)) {
      const ErrorInfo* error = LookupError(Str(body, "error"));
      status = error ? error->status : 400;
    }
    body.Erase("ok");
    const std::string payload = CanonicalJson(body);
    return HttpResponse{.status = status, .headers = {{"Crescent-Hub-Signature",
        SignResponse(crypto, wrong_signer ? other.handle : signer.handle, {signature, status, ToBytes(payload)})}}, .body = payload};
  };
  auto config = [&](E2eStore& disk) {
    return DesktopReplica::Config{.crypto = provider.table(), .store = disk.table(),
        .transport = {}, .now = Now, .hosted_transport = transport, .hosted_realm = "production"};
  };
  auto founder = std::make_unique<DesktopReplica>(config(founder_disk));
  CHECK_TEST(True(founder->Open()));
  const Json identity = founder->Hosted("prepare", Object({{"founder", true}}));
  CHECK_TEST(True(identity) && True(identity, "founder"));
  const std::string vault_id = Str(identity, "vault");
  CHECK_TEST(Id22Ok(vault_id));
  prefix = "/v2/vaults/" + vault_id;
  const Json proof = founder->Hosted("proof", Object({{"account", "signed-account"}, {"installation", "desktop-id"}}));
  const std::string label = "crescent/v2/hosted-claim";
  const std::string claim = CanonicalJson(Object({{"account", "signed-account"}, {"installation", "desktop-id"}, {"vault", vault_id}}));
  CHECK_TEST(True(proof) && crypto.Verify(DecodeBase64(Str(identity, "publicKey")),
      ToBytes(label + '\0' + claim), DecodeBase64(Str(proof, "proof"))));
  const Json grant = Object({{"vault", vault_id}, {"hubPublicKey", Base64(signer.public_key)}});
  CHECK_TEST(True(founder->Hosted("bind", grant)));
  CHECK_TEST(!True(founder->Hosted("bind", Object({{"vault", vault_id}, {"hubPublicKey", Base64(other.public_key)}}))));
  const Json profile = Object({{"local", "Default"}, {"profile", "profile1"}, {"name", "Default"}});
  // Nobody is stopped for the Recovery Kit: the vault has one, the Profile is linked, and the code waits sealed on this computer.
  const Json made = founder->Hosted("setup", profile);
  if (!True(made)) std::fprintf(stderr, "Hosted setup: %s\n", CanonicalJson(made).c_str());
  CHECK_TEST(True(made) && !made.Has("kit"));
  CHECK_TEST(vault.records().size() == 2);
  CHECK_TEST(founder->LinkedProfiles().size() == 1 && Str(founder->Status(), "phase") != "hostedSetup");
  CHECK_TEST(True(founder->Status(), "hostedKitWaiting") && !True(founder->Status(), "hostedRecoverySaved"));
  const Json pending = founder->Hosted("recoveryKit", Json::MakeObject());
  CHECK_TEST(True(pending) && pending.Get("kit")->is_object());
  founder = std::make_unique<DesktopReplica>(config(founder_disk));
  CHECK_TEST(True(founder->Open()));
  CHECK_TEST(True(founder->Hosted("setup", profile)) && vault.records().size() == 2);
  CHECK_TEST(Str(*founder->Hosted("recoveryKit", Json::MakeObject()).Get("kit"), "code") == Str(*pending.Get("kit"), "code"));
  CHECK_TEST(Str(founder->HubMacRecord(), "profile") == "profile1");

  DesktopReplica joining(config(client_disk));
  CHECK_TEST(True(joining.Open()));
  const Json joining_identity = joining.Hosted("prepare", Json::MakeObject());
  CHECK_TEST(True(joining_identity) && !True(joining_identity, "founder"));
  CHECK_TEST(True(joining.Hosted("bind", grant)));
  CHECK_TEST(!joining.PrepareHostedWatch());
  CHECK_TEST(!True(joining.Hosted("approve", identity)));  // not in the vault yet: it lets nobody in
  const auto approval = founder->Hosted("approve", joining_identity);
  CHECK_TEST(True(approval));
  wrong_signer = true;
  CHECK_TEST(!True(joining.Hosted("accept", approval)));
  CHECK_TEST(Str(joining.Status(), "phase") == "idle");
  wrong_signer = false;
  Json expired = approval;
  expired.Set("expiresAt", Now() - 1);
  CHECK_TEST(!True(joining.Hosted("accept", expired)));
  CHECK_TEST(Str(joining.Status(), "phase") == "idle");
  CHECK_TEST(True(joining.Hosted("accept", approval), "complete"));
  CHECK_TEST(joining.Profiles().Get("profiles")->items().size() == 1);
  CHECK_TEST(True(joining.LinkProfile("Default", "profile1")));

  const int before_watch = hosted_requests;
  const int64_t before_watch_cursor = Int(joining.Status(), "cursor");
  const auto watch = joining.PrepareHostedWatch();
  const auto reconnect = joining.PrepareHostedWatch();
  CHECK_TEST(watch && reconnect && hosted_requests == before_watch);
  CHECK_TEST(watch->request.method == "GET" && watch->request.target == prefix + "/v2/watch" &&
             watch->request.body.empty() && Int(joining.Status(), "cursor") == before_watch_cursor);
  const std::string device = watch->request.headers.at("Crescent-Device");
  const auto& proof_headers = watch->request.headers;
  const std::string proof_signature = proof_headers.at("Crescent-Signature");
  const RequestParts signed_watch{watch->request.method, watch->request.target, {},
      std::stoll(proof_headers.at("Crescent-Timestamp")), proof_headers.at("Crescent-Nonce"), device};
  CHECK_TEST(VerifyRequest(crypto, vault.MemberOf(device)->public_key, signed_watch, proof_signature));
  CHECK_TEST(reconnect->request.headers.at("Crescent-Nonce") != signed_watch.nonce);
  const std::string upgrade = SignResponse(crypto, signer.handle, {proof_signature, 101, {}});
  CHECK_TEST(watch->VerifyUpgrade(crypto, 101, upgrade));
  CHECK_TEST(!watch->VerifyUpgrade(crypto, 200, upgrade));
  CHECK_TEST(!watch->VerifyUpgrade(crypto, 101, ""));
  CHECK_TEST(!reconnect->VerifyUpgrade(crypto, 101, upgrade));
  CHECK_TEST(!watch->VerifyUpgrade(crypto, 101,
      SignResponse(crypto, other.handle, {proof_signature, 101, {}})));

  auto command = Object({{"id", "offline-edit"}, {"actor", Object({{"type", "user"}})}});
  Json ops = Json::MakeArray();
  ops.Push(Object({{"op", "node.create"}, {"id", "cloudpin"}, {"type", "pin"}, {"parent", "fav:profile1"},
      {"pos", PosBetween(nullptr, nullptr, "cloud")}, {"content", Page("Offline edit")}}));
  command.Set("ops", std::move(ops));
  offline = true;
  CHECK_TEST(True(ParseJson(joining.CallText("command", CanonicalJson(Object({{"command", command}}))))));
  CHECK_TEST(!True(joining.Sync()));
  CHECK_TEST(Int(joining.Status(), "pending") == 1);
  offline = false;
  wrong_signer = true;
  CHECK_TEST(!True(joining.Sync()));
  CHECK_TEST(Int(joining.Status(), "pending") == 1);
  wrong_signer = false;
  CHECK_TEST(True(joining.Sync(), "complete"));
  CHECK_TEST(Int(joining.Status(), "pending") == 0);
  CHECK_TEST(True(founder->SyncPull(), "complete"));
  CHECK_TEST(Str(founder->Status(), "vault") == vault_id);
  // A lapsed plan stops the outbox and keeps what was not sent.
  const Json unpaid = Object({{"id", "lapsed-edit"}, {"actor", Object({{"type", "user"}})},
      {"ops", Ops({Create("lapsed-pin", "pin", "fav:profile1", "g", "content", Page("While lapsed"))})}});
  CHECK_TEST(True(ParseJson(joining.CallText("command", CanonicalJson(Object({{"command", unpaid}}))))));
  refuse_writes = "ENTITLEMENT_INACTIVE";
  const Json held = joining.Sync();
  CHECK_TEST(True(held) && !True(held, "complete") && Str(*held.Get("stopped"), "error") == "ENTITLEMENT_INACTIVE");
  CHECK_TEST(Int(joining.Status(), "pending") == 1);
  CHECK_TEST(Str(joining.Status(), "stopped") == "ENTITLEMENT_INACTIVE");
  refuse_writes.clear();
  CHECK_TEST(True(joining.Sync(), "complete") && Int(joining.Status(), "pending") == 0);
  CHECK_TEST(!joining.Status().Has("stopped"));
  // State made for one service never opens for the other.
  {
    auto elsewhere = config(client_disk);
    elsewhere.hosted_realm = "development";
    DesktopReplica wrong(std::move(elsewhere));
    CHECK_TEST(Str(wrong.Open(), "error") == "RELATIONSHIP_MISMATCH");
  }
  const Json extra_profile = Object({{"local", "Profile 2"}, {"profile", "profile2"}, {"name", "Extra Profile"}});
  offline = true;
  CHECK_TEST(True(joining.Hosted("addProfile", extra_profile), "queued"));
  CHECK_TEST(joining.LinkedProfiles().size() == 1);
  offline = false;
  CHECK_TEST(True(joining.Hosted("addProfile", extra_profile)));
  CHECK_TEST(joining.LinkedProfiles().size() == 2);
  CHECK_TEST(!True(joining.Hosted("addProfile", Object({{"local", "Profile 3"}, {"profile", "profile2"}, {"name", "Other"}}))));
  auto extra_command = Object({{"id", "extra-profile-space"}, {"actor", Object({{"type", "user"}})}});
  Json space = Json::MakeArray();
  space.Push(Create("space2", "space", "profile2", "a", "meta", Meta("Work")));
  space.Push(Create("pin2", "pin", "space2", "a", "content", Page("Extra Profile pin")));
  extra_command.Set("ops", std::move(space));
  CHECK_TEST(True(ParseJson(joining.CallText("command", CanonicalJson(Object({{"command", extra_command}}))))));
  CHECK_TEST(True(joining.Sync(), "complete"));
  CHECK_TEST(True(founder->SyncPull(), "complete"));
  CHECK_TEST(founder->Profiles().Get("profiles")->items().size() == 2);
  const auto nodes = ParseJson(founder->CallText("tree", "{}"));
  const Json* extra_pin = Find(*nodes.Get("state")->Get("nodes"), "pin2");
  CHECK_TEST(extra_pin && Str(*extra_pin, "parent") == "space2");

  // A refused approval says why and is given up, so the next computer is not BUSY behind it.
  {
    E2eStore third_disk, fourth_disk;
    DesktopReplica third(config(third_disk)), fourth(config(fourth_disk));
    CHECK_TEST(True(third.Open()) && True(fourth.Open()));
    const Json third_identity = third.Hosted("prepare", Json::MakeObject());
    const Json fourth_identity = fourth.Hosted("prepare", Json::MakeObject());
    refuse_members = "DEVICE_LIMIT";
    CHECK_TEST(Str(founder->Hosted("approve", third_identity), "error") == "DEVICE_LIMIT");
    refuse_members = "ENTITLEMENT_INACTIVE";
    CHECK_TEST(Str(founder->Hosted("approve", fourth_identity), "error") == "ENTITLEMENT_INACTIVE");
    refuse_members.clear();
    CHECK_TEST(True(founder->Hosted("approve", fourth_identity)));
    // The second computer lets one in too. The first, asked about the same one at the same moment, answers with the record that was taken.
    const Json second = joining.Hosted("approve", third_identity);
    if (!True(second)) std::fprintf(stderr, "Second computer: %s\n", CanonicalJson(second).c_str());
    CHECK_TEST(True(second));
    const size_t records = vault.records().size();
    const Json same = founder->Hosted("approve", third_identity);
    CHECK_TEST(True(same) && CanonicalJson(*same.Get("record")) == CanonicalJson(*second.Get("record")) && vault.records().size() == records);
    CHECK_TEST(True(third.Hosted("bind", grant)) && True(third.Hosted("accept", same), "complete"));
  }
  // Two computers, two joiners, one moment: the record that came second no longer fits, is made again on top of the first, and both are in.
  {
    E2eStore left_disk, right_disk;
    DesktopReplica left(config(left_disk)), right(config(right_disk));
    CHECK_TEST(True(left.Open()) && True(right.Open()));
    const Json left_identity = left.Hosted("prepare", Json::MakeObject());
    const Json right_identity = right.Hosted("prepare", Json::MakeObject());
    before_member = [&] {
      CHECK_TEST(True(joining.Hosted("approve", right_identity)));
    };
    const Json raced = founder->Hosted("approve", left_identity);
    if (!True(raced)) std::fprintf(stderr, "Raced approval: %s\n", CanonicalJson(raced).c_str());
    CHECK_TEST(True(raced) && !before_member);
    // The same joiner, let in by the other computer between this one's pull and its record.
    E2eStore both_disk;
    DesktopReplica both(config(both_disk));
    CHECK_TEST(True(both.Open()));
    const Json both_identity = both.Hosted("prepare", Json::MakeObject());
    before_member = [&] {
      CHECK_TEST(True(joining.Hosted("approve", both_identity)));
    };
    const Json twice = founder->Hosted("approve", both_identity);
    CHECK_TEST(True(twice) && vault.MemberOf(Str(both_identity, "device"))->active);
    CHECK_TEST(True(both.Hosted("bind", grant)) && True(both.Hosted("accept", twice), "complete"));
  }
  // Saved from Settings at last, or never: the code goes only once they say so.
  {
    const Json confirmed = founder->Hosted("confirmKit", profile);
    if (!True(confirmed)) std::fprintf(stderr, "Hosted confirm: %s\n", CanonicalJson(confirmed).c_str());
    CHECK_TEST(True(confirmed));
    CHECK_TEST(True(founder->Status(), "hostedRecoverySaved") && !True(founder->Status(), "hostedKitWaiting"));
    CHECK_TEST(!True(founder->Hosted("recoveryKit", Json::MakeObject())) && !True(founder->Hosted("confirmKit", profile)));
    CHECK_TEST(True(founder->Hosted("setup", profile)) && founder->LinkedProfiles().size() == 1);
  }

  // A still-unexpired approval loses its authority when the live chain revokes
  // that device before it gets to install the approval.
  E2eStore revoked_disk;
  DesktopReplica revoked(config(revoked_disk));
  CHECK_TEST(True(revoked.Open()));
  const Json revoked_identity = revoked.Hosted("prepare", Json::MakeObject());
  CHECK_TEST(True(revoked.Hosted("bind", grant)));
  const Json stale = founder->Hosted("approve", revoked_identity);
  CHECK_TEST(True(stale));
  const auto chain = VerifyChain(crypto, vault.records());
  const std::string revoked_id = Str(revoked_identity, "device");
  std::vector<RevokeTarget> remaining;
  for (const auto& [id, member] : chain.members) {
    if (id != revoked_id && member.active) remaining.push_back({id, member.public_key});
  }
  Store founder_store(founder_disk.table());
  const Json founder_state = *founder_store.GetJson(DesktopReplica::kSealedSpace, "relationship");
  const KeyPair founder_key = crypto.ImportScalar(DecodeBase64(Str(founder_state, "scalar")));
  const Json revoke = RevokeRecord(crypto, vault_id, vault.records().back(),
      chain.index + 1, chain.epoch + 1, founder_key, revoked_id, remaining, crypto.Random(32));
  crypto.Release(founder_key.handle);
  CHECK_TEST(True(vault.AppendMember(revoke, Now())));
  CHECK_TEST(!True(revoked.Hosted("accept", stale)));
  CHECK_TEST(Str(revoked.Status(), "phase") == "idle");
  crypto.Release(signer.handle);
  crypto.Release(other.handle);
}

void TransportStops() {
  CHECK_TEST(!DesktopHubRoute::Parse("127.0.0.1", 1));
  CHECK_TEST(!DesktopHubRoute::Parse("010.0.0.1", 1));
  CHECK_TEST(!DesktopHubRoute::Parse("100.128.0.1", 1));
  CHECK_TEST(!DesktopHubRoute::Parse("example.test", 1));
  CHECK_TEST(!DesktopHubRoute::Parse("1.1.1.1", 1));
  CHECK_TEST(DesktopHubRoute::Parse("100.64.0.1", 1).has_value());
  CHECK_TEST(DesktopHubRoute::Parse("192.168.0.1", 1).has_value());
  const RawListener listener;
  HttpRequest request;
  request.method = "GET";
  request.target = "/v2/ops";
  std::atomic<bool> cancelled(false);
  const auto start = Clock::now();
  auto waiting = std::async(std::launch::async, [&] {
    return SendToDesktopHub(*listener.route, request, start + std::chrono::seconds(20), cancelled, true);
  });
  const int accepted = listener.Accept();
  cancelled = true;
  CHECK_TEST(waiting.wait_for(std::chrono::seconds(1)) == std::future_status::ready);
  CHECK_TEST(waiting.get().status == 0);
  close(accepted);

  cancelled = false;
  const auto deadline = Clock::now() + std::chrono::milliseconds(100);
  CHECK_TEST(SendToDesktopHub(*listener.route, request, deadline, cancelled, true).status == 0);
  CHECK_TEST(Clock::now() - deadline < std::chrono::seconds(1));
}

// The Hub answers only so many anonymous locate questions (SPEC 10.7): a source that floods is refused with RATE_LIMITED, another source and every ordinary route are not.
void LocateIsBudgeted() {
  OpenSslCrypto provider;
  HubFixture host(&provider, /*real_budget=*/true);
  CHECK_TEST(!True(host.Call("pairingCode")));
  const auto ask = [&](const char* peer, const char* target) {
    HttpRequest request;
    request.method = "GET";
    request.target = target;
    request.peer = peer;
    std::lock_guard lock(host.mutex);
    return host.hub.Handle(request, false);
  };
  const char* locate = "/v2/locate?nonce=AAAAAAAAAAAAAAAAAAAAAA";
  int answered = 0;
  HttpResponse last;
  for (int i = 0; i < 12; ++i) {
    last = ask("192.168.0.9", locate);
    answered += last.status == 200 ? 1 : 0;
  }
  CHECK_TEST(answered == LocateLimits().peer_burst || answered == LocateLimits().peer_burst + 1);  // (a token may come back while the loop runs)
  CHECK_TEST(last.status == 429 && last.headers.count("Crescent-Hub-Signature") == 0 && last.body.find("RATE_LIMITED") != std::string::npos);
  CHECK_TEST(ask("192.168.0.10", locate).status == 200);        // another source is answered
  CHECK_TEST(ask("192.168.0.9", "/v2/hello").status == 200);    // and what the flooder asks of the other routes is not budgeted
}

// A route found on one interface leaves by that one (IP_BOUND_IF on macOS: held whatever the routing table says), and when the system refuses the interface nothing is connected.
void TransportBindsToTheInterface() {
#if defined(IP_BOUND_IF)
  const RawListener listener;
  HttpRequest request;
  request.method = "GET";
  request.target = "/v2/hello";
  const std::atomic<bool> cancelled(false);
  const auto probe = [&](uint32_t interface_index) {
    DesktopHubRoute route = *listener.route;
    route.interface_index = interface_index;
    auto waiting = std::async(std::launch::async, [&] { return SendToDesktopHub(route, request, Clock::now() + std::chrono::milliseconds(1500), cancelled, true); });
    pollfd ready{listener.fd, POLLIN, 0};
    const bool connected = poll(&ready, 1, 700) == 1;
    if (connected) close(accept(listener.fd, nullptr, nullptr));
    waiting.wait();
    return connected;
  };
  const unsigned int loopback = if_nametoindex("lo0");
  CHECK_TEST(loopback != 0);
  CHECK_TEST(probe(0));          // no interface asked for: the usual connection
  CHECK_TEST(probe(loopback));   // the interface the address is on: connects
  CHECK_TEST(!probe(0x7ffffff0u));  // an interface that does not exist: refused by the system, and nothing connects (never falls back to routing)
#endif
}

void TransportRejectsBadFraming() {
  const RawListener listener;
  const std::atomic<bool> cancelled(false);
  HttpRequest request;
  request.method = "GET";
  request.target = "/v2/ops";
  for (std::string_view answer : {
           "HTTP/1.1 302 Found\r\nContent-Length: 0\r\nLocation: http://1.1.1.1/\r\n\r\n",
           "HTTP/1.1 200 OK\r\nContent-Length: 1048577\r\n\r\n",
           "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n",
           "HTTP/1.1 200 OK\r\nContent-Length: 2\r\ncontent-length: 0\r\n\r\n{}",
       }) {
    auto waiting = std::async(std::launch::async, [&] {
      return SendToDesktopHub(*listener.route, request, Clock::now() + std::chrono::seconds(3),
                              cancelled, true);
    });
    const int peer = listener.Accept();
    pollfd ready{peer, POLLIN, 0};
    CHECK_TEST(poll(&ready, 1, 1000) == 1);
    std::array<char, 512> buffer;
    CHECK_TEST(recv(peer, buffer.data(), buffer.size(), 0) > 0);
    CHECK_TEST(send(peer, answer.data(), answer.size(), 0) == static_cast<ssize_t>(answer.size()));
    CHECK_TEST(waiting.wait_for(std::chrono::seconds(1)) == std::future_status::ready);
    CHECK_TEST(waiting.get().status == 0);
    close(peer);
  }
}
}  // namespace

int main(int argc, char** argv) {
  if (argc == 2 && std::string_view(argv[1]) == "--hosted-only") {
    HostedVault();
    std::printf("%d checks, 0 failures\n", checks.load());
    return 0;
  }
  JoinAndDeliver();
  CancelUnapprovedPairing();
  LinkedProfiles();
  ThemeCommands();
  VaultPin();
  AskingDoesNotDeliver();
  PausedPassDoesNotFlush();
  IconCommands();
  ComputerRecords();
  LookCommandsTravel();
  WatchSeesTheJournal();
  QaOutboxStaysRefused();
  LegacyBindingIsOneLink();
  UnlinkAndRelink();
  HostedVault();
  TransportStops();
  TransportBindsToTheInterface();
  LocateIsBudgeted();
  TransportRejectsBadFraming();
  std::printf("%d checks, 0 failures\n", checks.load());
}
