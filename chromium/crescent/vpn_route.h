// Copyright 2026 Crescent Authors. MIT License.
// The optional "reach your Hub away from home" route (Welcome's Hub and connecting steps, Settings > Account): the providers a person can name, how this Mac's own address on one is
// found from its interfaces, how a typed address is checked, and the plain words the page shows for each outcome. Pure rules, no I/O: the checks that touch the network are in
// hub_routes.cc, and the sync core (native/core/sync/desktop_replica.h) is what decides whether an address is the person's own Hub.
#ifndef CRESCENT_VPN_ROUTE_H_
#define CRESCENT_VPN_ROUTE_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/containers/circular_deque.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "crescent/sync_network.h"

namespace crescent::vpn {

enum class Provider { kNone, kTailscale, kZeroTier, kWireGuard, kWarp, kNetBird, kOther };

// The stable ids the page and the settings record use: "tailscale", "zerotier", "wireguard", "warp", "netbird", "other". "" for kNone.
std::string_view ProviderId(Provider provider);
// An unknown or empty id is kNone.
Provider ParseProvider(std::string_view id);
// WireGuard and any other VPN: nothing in an interface list says which VPN a tunnel belongs to, so this Mac's address is typed.
bool NeedsTypedAddress(Provider provider);

// What an address can be in a route. Only kPrivate and kCgnat are ever used as a Hub route: they are what a VPN assigns.
enum class AddressClass { kInvalid, kLoopback, kLinkLocal, kPrivate, kCgnat, kPublic };
AddressClass ClassifyAddress(std::string_view address);
bool IsRouteAddress(std::string_view address);

// This Mac's own IPv4 address on `provider`'s network (kTailscale, kZeroTier, kWarp, kNetBird), from the interface list; nullopt when it has none, or the provider cannot be told
// from its interfaces. Tailscale and NetBird both hand out 100.64.0.0/10 on a tunnel (utun, tailscale0, wt0) and cannot be told apart by address: either is found when
// the person says it is that one. Cloudflare WARP's range, 100.96.0.0/12, lies inside it (a Tailscale address can fall in it too): a WARP address is a CGNAT address in that range on a
// tunnel, and only the check that follows tells the two apart. ZeroTier's is whatever its network managers assign (private addresses, on a feth or zt interface).
// Heuristics from the interface names and ranges each client is documented to use: they are checked against real clients only on a real Mac (docs/qa/two-mac-hub-setup.md).
std::optional<std::string> FindOwnAddress(Provider provider, const std::vector<SyncInterface>& interfaces);

// A typed address (WireGuard, Other): it must be an IPv4 route address and be one of this Mac's own, so a typo or another machine's address cannot be recorded.
enum class TypedAddress { kOk, kNotAnAddress, kNotPrivate, kNotOnThisMac };
TypedAddress CheckTypedAddress(std::string_view text, const std::vector<SyncInterface>& interfaces, std::string* normalized);

// What the row shows. kSetUp: not done yet (or the person must do something); kChecking: a check is running; kReady: verified AND answering now; kUnreachable: tried and failed;
// kSilent: verified earlier but the Hub is not answering now ("Not answering", with when it last did). It goes back to kReady by itself when the Hub answers again.
enum class Pill { kSetUp, kChecking, kReady, kUnreachable, kSilent };
enum class Probe { kNotRun, kRunning, kOk, kNoAnswer, kWrongDevice, kBadAddress };
enum class Detail {
  kNone,
  kNotOnVpn,       // client: this Mac is not on that VPN (as far as its interfaces say)
  kHubNoAnswer,    // client: on the VPN, but nothing answered at the Hub's address
  kWrongDevice,    // something answered, and it is not this account's own Hub
  kNoRecord,       // client: the Hub has not offered a VPN address
  kHubOff,         // host: the Hub is not running on this Mac, so there is nothing to reach
  kNoAddress,      // host: no address of this Mac on that VPN
  kNotListening,   // host: this Mac has the address but the Hub does not answer on it
  kBadAddress,     // a typed address that is not usable
  kReady,
  kWentQuiet,      // client: verified earlier, but the Hub did not answer the last time this Mac asked
};
struct RouteStatus {
  Pill pill = Pill::kSetUp;
  Detail detail = Detail::kNone;
};
// The joining Mac: the Hub offered an address; `on_vpn` is what this Mac's interfaces say (nullopt: cannot be told); `probe` is the last check.
RouteStatus ClientStatus(bool hub_offers, std::optional<bool> on_vpn, Probe probe);
// Does the Hub answer NOW, as far as this Mac's own pulls can tell? kUnknown until a pull has finished since this run began (or since the account was switched to this
// pairing); then the last one decides: kAnswering after one that got an answer, kSilent after one that did not. A verified record is history, not an answer: the rows follow this.
// The once-a-minute routine pull does not change what the rows say while it is running (the previous answer stands until the new one arrives), so they never flicker.
enum class Reach { kUnknown, kAnswering, kSilent };
// A route's status once `reach` is known: a status that says "verified" (kReady) becomes kSilent while the Hub is not answering and kChecking until the first answer; anything else is as it was.
RouteStatus WithReach(RouteStatus status, Reach reach);
// The joining Mac's first route (the Hub's address on the home network, the one it paired on). `verified_before`: this Mac verified that route earlier, or reached the Hub at least once
// (so "not answering" is a change, not the first try). `busy`: a pull is running now.
RouteStatus ClientLanStatus(bool busy, bool verified_before, Reach reach);
// The Hub Mac: whether this Mac's address on the VPN is known, and the last check of the running Hub on it.
RouteStatus HostStatus(bool has_address, Probe probe);

// Which rows the left side lists: Wi-Fi always, the VPN once the person turned the switch on or a route is already known.
struct Rows {
  bool wifi = true;
  bool vpn = false;
};
Rows RowsToShow(bool switch_on, bool route_known);

// What Same Wi-Fi shows. `ssid` is passed only when the Mac may read it (see MaySeeSsid); an empty one gives the plain label.
enum class LocationAccess { kUnknown, kNotDetermined, kDenied, kAuthorized };
// Since macOS 14, CoreWLAN gives no network name to an app that has no Location Services authorization, and asking for it can raise a system prompt. The name is read only
// when the permission already exists; nothing here ever asks.
bool MaySeeSsid(LocationAccess access);
enum class LanKind { kNone, kWifi, kWired };
std::string LanLabel(LanKind kind, std::string_view ssid);

// The Hub Mac's checks and its writes of the route (hub_routes.cc), so that a route turned off stays off.
// - Every TurnOff starts a new generation. A check takes the generation when it starts and records nothing (no row, no Local State, no vault record) unless that generation is still
//   the current one when it would: a probe that returns after the switch was turned off, even for a page that has gone (Back, or Welcome closed), publishes nothing.
// - The writes (publish the route, take it out) run one at a time, in the order they were asked for: a retraction asked for while a publication is under way runs after it has
//   landed, and a publication asked for after a retraction waits until that retraction is done. A write is handed `done`, and must run it once it has finished.
// One per process, on the UI sequence.
class RouteWrites {
 public:
  using Write = base::OnceCallback<void(base::OnceClosure done)>;
  RouteWrites();
  RouteWrites(const RouteWrites&) = delete;
  RouteWrites& operator=(const RouteWrites&) = delete;
  ~RouteWrites();

  uint64_t generation() const { return generation_; }
  bool IsCurrent(uint64_t generation) const { return generation == generation_; }
  void TurnedOff() { ++generation_; }
  // Runs `write` now when no other write is running, else after the ones asked for before it.
  void Run(Write write);
  bool running() const { return running_; }
  size_t waiting() const { return queued_.size(); }

 private:
  void Next();

  uint64_t generation_ = 0;
  bool running_ = false;
  base::circular_deque<Write> queued_;
  base::WeakPtrFactory<RouteWrites> weak_{this};
};

// A joining Mac's "forget the verified VPN route" (DesktopSyncJoin::ClearVpn) is never dropped. Asked for while another action runs (most often the very verification it undoes),
// it waits instead: ClearNow says whether it runs at once, and otherwise marks it `waiting`; ClearDue, after each action's answer, says whether the waiting one runs now (and
// unmarks it). So a route turned off while it was being verified is cleared once the verification is in, never kept.
bool ClearNow(bool busy, bool* waiting);
bool ClearDue(bool busy, bool* waiting);

}  // namespace crescent::vpn

#endif  // CRESCENT_VPN_ROUTE_H_
