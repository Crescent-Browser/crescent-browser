// Copyright 2026 Crescent Authors. MIT License.
// The rules of the optional VPN route (vpn_route.h) on synthetic interface lists and addresses: no network, no browser.
#include <stdio.h>

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "crescent/vpn_route.h"

namespace {

using namespace crescent::vpn;

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

crescent::SyncInterface Interface(const char* name, const char* address, bool wifi_or_ethernet = false, const char* friendly = "") {
  crescent::SyncInterface interface;
  interface.name = name;
  interface.friendly_name = *friendly ? friendly : name;
  CHECK(interface.address.AssignFromIPLiteral(address)) << address;
  interface.wifi_or_ethernet = wifi_or_ethernet;
  return interface;
}

using Interfaces = std::vector<crescent::SyncInterface>;

void Providers() {
  for (Provider provider : {Provider::kTailscale, Provider::kZeroTier, Provider::kWireGuard, Provider::kWarp, Provider::kNetBird, Provider::kOther}) {
    Check(ParseProvider(ProviderId(provider)) == provider, "a provider's id parses back: " + std::string(ProviderId(provider)));
  }
  Check(ProviderId(Provider::kNone).empty() && ParseProvider("") == Provider::kNone && ParseProvider("openvpn") == Provider::kNone && ParseProvider("Tailscale") == Provider::kNone,
        "an unknown, empty or differently cased id is no provider");
  Check(NeedsTypedAddress(Provider::kWireGuard) && NeedsTypedAddress(Provider::kOther) && !NeedsTypedAddress(Provider::kTailscale) && !NeedsTypedAddress(Provider::kWarp) &&
            !NeedsTypedAddress(Provider::kZeroTier) && !NeedsTypedAddress(Provider::kNetBird),
        "only WireGuard and Other are typed");
}

void Classification() {
  struct Case { const char* address; AddressClass kind; };
  const Case cases[] = {
      {"192.168.18.142", AddressClass::kPrivate}, {"10.0.0.1", AddressClass::kPrivate},         {"172.16.5.5", AddressClass::kPrivate},   {"172.31.255.255", AddressClass::kPrivate},
      {"172.32.0.1", AddressClass::kPublic},     {"100.101.12.4", AddressClass::kCgnat},        {"100.64.0.0", AddressClass::kCgnat},     {"100.127.255.255", AddressClass::kCgnat},
      {"100.128.0.1", AddressClass::kPublic},    {"100.63.255.255", AddressClass::kPublic},     {"169.254.1.1", AddressClass::kLinkLocal}, {"127.0.0.1", AddressClass::kLoopback},
      {"8.8.8.8", AddressClass::kPublic},        {"", AddressClass::kInvalid},                  {"100.101.12", AddressClass::kInvalid},    {"100.101.12.4:5167", AddressClass::kInvalid},
      {"100.101.12.4 ", AddressClass::kInvalid}, {"010.0.0.1", AddressClass::kInvalid},         {"256.1.1.1", AddressClass::kInvalid},     {"::1", AddressClass::kInvalid},
      {"fd00::1", AddressClass::kInvalid},       {"1.2.3.4.5", AddressClass::kInvalid},         {"tailscale", AddressClass::kInvalid},     {"1..2.3", AddressClass::kInvalid},
  };
  for (const Case& c : cases) Check(ClassifyAddress(c.address) == c.kind, std::string("classify ") + c.address);
  Check(IsRouteAddress("100.101.12.4") && IsRouteAddress("10.147.17.5") && !IsRouteAddress("169.254.1.1") && !IsRouteAddress("127.0.0.1") && !IsRouteAddress("8.8.8.8") && !IsRouteAddress("nope"),
        "only private and CGNAT addresses are route addresses");
}

void Finding() {
  const auto en0 = Interface("en0", "192.168.18.142", true);
  const auto lo0 = Interface("lo0", "127.0.0.1");
  // Tailscale: a CGNAT address on a tunnel.
  Check(FindOwnAddress(Provider::kTailscale, {lo0, en0, Interface("utun4", "100.101.12.4")}) == "100.101.12.4", "Tailscale on macOS: CGNAT on utun");
  Check(FindOwnAddress(Provider::kTailscale, {en0, Interface("tailscale0", "100.88.1.2")}) == "100.88.1.2", "Tailscale on Linux: tailscale0");
  Check(FindOwnAddress(Provider::kTailscale, {en0, Interface("{GUID}", "100.99.0.4", false, "Tailscale")}) == "100.99.0.4", "Tailscale on Windows: the adapter is named for it");
  Check(!FindOwnAddress(Provider::kTailscale, {lo0, en0}), "no tailnet address without a tunnel");
  Check(!FindOwnAddress(Provider::kTailscale, {en0, Interface("en7", "100.70.0.2", true)}), "a CGNAT address on a physical interface is not a tailnet's (a carrier network)");
  Check(!FindOwnAddress(Provider::kTailscale, {en0, Interface("utun3", "10.8.0.2")}), "a tunnel's private address is a corporate VPN's, not a tailnet's");
  // NetBird: the same CGNAT range on its own interface.
  Check(FindOwnAddress(Provider::kNetBird, {en0, Interface("utun6", "100.76.9.1")}) == "100.76.9.1", "NetBird on macOS");
  Check(FindOwnAddress(Provider::kNetBird, {en0, Interface("wt0", "100.76.9.1")}) == "100.76.9.1", "NetBird on Linux: wt0");
  // Cloudflare WARP: 100.96.0.0/12 on a tunnel.
  Check(FindOwnAddress(Provider::kWarp, {en0, Interface("utun5", "100.96.0.2")}) == "100.96.0.2", "WARP on macOS");
  Check(!FindOwnAddress(Provider::kWarp, {en0, Interface("utun4", "100.120.12.4")}), "a CGNAT address outside WARP's 100.96.0.0/12 is not WARP's");
  Check(!FindOwnAddress(Provider::kWarp, {en0, Interface("en7", "100.96.0.2", true)}), "WARP's range on a physical interface is not WARP's");
  Check(!FindOwnAddress(Provider::kWarp, {en0}), "no WARP address without a tunnel");
  // ZeroTier: private or CGNAT on a feth or zt interface.
  Check(FindOwnAddress(Provider::kZeroTier, {en0, Interface("feth1234", "10.147.17.5")}) == "10.147.17.5", "ZeroTier on macOS: feth");
  Check(FindOwnAddress(Provider::kZeroTier, {en0, Interface("ztabcdef", "172.28.5.5")}) == "172.28.5.5", "ZeroTier on Linux: zt");
  Check(!FindOwnAddress(Provider::kZeroTier, {en0, Interface("feth1234", "8.8.8.8")}), "a public address on a ZeroTier interface is no route");
  Check(!FindOwnAddress(Provider::kZeroTier, {en0, Interface("utun4", "100.101.12.4")}), "a tailnet is not ZeroTier");
  // Typed providers and nothing.
  Check(!FindOwnAddress(Provider::kWireGuard, {en0, Interface("utun8", "10.66.66.2")}) && !FindOwnAddress(Provider::kOther, {en0, Interface("utun8", "10.66.66.2")}), "WireGuard and Other are never guessed");
  Check(!FindOwnAddress(Provider::kNone, {Interface("utun4", "100.101.12.4")}), "no provider, no address");
  Check(FindOwnAddress(Provider::kTailscale, {Interface("utun4", "::ffff:100.101.12.4")}) == "100.101.12.4", "an IPv4-mapped address counts as IPv4");
  Check(!FindOwnAddress(Provider::kTailscale, {Interface("utun4", "fd7a:115c:a1e0::1")}), "an IPv6 address is not offered");
}

void Typed() {
  const Interfaces mine = {Interface("en0", "192.168.18.142", true), Interface("utun8", "10.66.66.2"), Interface("lo0", "127.0.0.1")};
  std::string out;
  Check(CheckTypedAddress("10.66.66.2", mine, &out) == TypedAddress::kOk && out == "10.66.66.2", "an address on this Mac is accepted");
  Check(CheckTypedAddress("  10.66.66.2\n", mine, &out) == TypedAddress::kOk && out == "10.66.66.2", "surrounding spaces are ignored");
  Check(CheckTypedAddress("10.66.66.3", mine, &out) == TypedAddress::kNotOnThisMac, "another machine's address is refused");
  Check(CheckTypedAddress("8.8.8.8", mine, &out) == TypedAddress::kNotPrivate, "a public address is refused");
  Check(CheckTypedAddress("127.0.0.1", mine, &out) == TypedAddress::kNotPrivate, "loopback is refused");
  Check(CheckTypedAddress("169.254.1.1", mine, &out) == TypedAddress::kNotPrivate, "link-local is refused");
  for (const char* bad : {"", "vpn", "10.66.66", "10.66.66.2:5167", "10.66.66.2/24", "010.66.66.2", "10.66.66.256", "fd00::2"}) {
    Check(CheckTypedAddress(bad, mine, &out) == TypedAddress::kNotAnAddress, std::string("not an address: ") + bad);
  }
  Check(CheckTypedAddress("192.168.18.142", mine, nullptr) == TypedAddress::kOk, "a null output is fine");
}

void Statuses() {
  // The joining Mac.
  Check(ClientStatus(false, true, Probe::kNotRun).detail == Detail::kNoRecord && ClientStatus(false, true, Probe::kNotRun).pill == Pill::kSetUp, "no address from the Hub: set up, nothing to check");
  Check(ClientStatus(false, true, Probe::kOk).detail == Detail::kNoRecord, "an old successful check does not outlive the Hub's record");
  Check(ClientStatus(true, false, Probe::kNotRun).detail == Detail::kNotOnVpn && ClientStatus(true, false, Probe::kNotRun).pill == Pill::kSetUp, "not on the VPN: told at once, still set up");
  Check(ClientStatus(true, true, Probe::kNotRun).detail == Detail::kNone && ClientStatus(true, std::nullopt, Probe::kNotRun).pill == Pill::kSetUp, "on the VPN, not checked: set up");
  Check(ClientStatus(true, true, Probe::kRunning).pill == Pill::kChecking, "checking");
  Check(ClientStatus(true, true, Probe::kOk).pill == Pill::kReady && ClientStatus(true, true, Probe::kOk).detail == Detail::kReady, "verified");
  Check(ClientStatus(true, true, Probe::kNoAnswer).pill == Pill::kUnreachable && ClientStatus(true, true, Probe::kNoAnswer).detail == Detail::kHubNoAnswer, "on the VPN, the Hub does not answer");
  Check(ClientStatus(true, false, Probe::kNoAnswer).detail == Detail::kNotOnVpn, "no answer, and not on the VPN: say that first");
  Check(ClientStatus(true, std::nullopt, Probe::kNoAnswer).detail == Detail::kHubNoAnswer, "no answer, cannot tell if on the VPN: the Hub did not answer");
  Check(ClientStatus(true, true, Probe::kWrongDevice).detail == Detail::kWrongDevice && ClientStatus(true, true, Probe::kWrongDevice).pill == Pill::kUnreachable, "a device that is not this account's Hub is never ready");
  // The Hub Mac.
  // F9: what a verified route says follows whether the Hub answers now.
  Check(WithReach(ClientStatus(true, true, Probe::kOk), Reach::kAnswering).pill == Pill::kReady, "a verified route is ready while the Hub answers");
  Check(WithReach(ClientStatus(true, true, Probe::kOk), Reach::kSilent).pill == Pill::kSilent && WithReach(ClientStatus(true, true, Probe::kOk), Reach::kSilent).detail == Detail::kWentQuiet,
        "a route verified earlier is not ready while the Hub does not answer");
  Check(WithReach(ClientStatus(true, true, Probe::kOk), Reach::kUnknown).pill == Pill::kChecking, "a verified route is not called ready before the first answer of this run");
  Check(WithReach(ClientStatus(true, true, Probe::kNoAnswer), Reach::kSilent).pill == Pill::kUnreachable && WithReach(ClientStatus(true, true, Probe::kNoAnswer), Reach::kSilent).detail == Detail::kHubNoAnswer,
        "a failed check keeps its own words when the Hub is also silent");
  Check(WithReach(ClientStatus(false, true, Probe::kNotRun), Reach::kSilent).pill == Pill::kSetUp, "a route that was never offered stays set up");
  Check(ClientLanStatus(false, true, Reach::kAnswering).pill == Pill::kReady && ClientLanStatus(true, true, Reach::kAnswering).pill == Pill::kReady, "the routine pull does not take Ready away while it runs");
  Check(ClientLanStatus(true, true, Reach::kSilent).pill == Pill::kSilent && ClientLanStatus(true, true, Reach::kSilent).detail == Detail::kWentQuiet, "the routine pull does not turn Not answering into Checking while it runs");
  Check(ClientLanStatus(false, true, Reach::kSilent).pill == Pill::kSilent, "a home route that was verified goes quiet, it is not first unreachable");
  Check(ClientLanStatus(false, false, Reach::kSilent).pill == Pill::kUnreachable, "a home route that never answered is unreachable, not quiet");
  Check(ClientLanStatus(false, true, Reach::kUnknown).pill == Pill::kChecking && ClientLanStatus(true, false, Reach::kUnknown).pill == Pill::kChecking, "before the first answer of this run: checking");
  Check(ClientLanStatus(false, false, Reach::kUnknown).pill == Pill::kUnreachable, "nothing verified and nothing running: unreachable as before");
  Check(HostStatus(false, Probe::kNotRun).pill == Pill::kSetUp && HostStatus(false, Probe::kNotRun).detail == Detail::kNoAddress, "no address of this Mac on that VPN yet");
  Check(HostStatus(false, Probe::kNoAnswer).pill == Pill::kUnreachable, "a check that found no address failed");
  Check(HostStatus(true, Probe::kOk).pill == Pill::kReady, "the Hub answers on this Mac's VPN address");
  Check(HostStatus(true, Probe::kNoAnswer).detail == Detail::kNotListening, "the address is there but the Hub does not answer on it");
  Check(HostStatus(true, Probe::kWrongDevice).detail == Detail::kWrongDevice, "another Hub answers on that address");
  Check(HostStatus(true, Probe::kBadAddress).detail == Detail::kBadAddress && HostStatus(false, Probe::kBadAddress).detail == Detail::kBadAddress, "a bad typed address");
  Check(HostStatus(true, Probe::kRunning).pill == Pill::kChecking && HostStatus(false, Probe::kRunning).pill == Pill::kChecking, "checking");
  Check(HostStatus(true, Probe::kNotRun).pill == Pill::kSetUp, "an address, not checked yet");
}

void RowsAndLabels() {
  Check(RowsToShow(false, false).wifi && !RowsToShow(false, false).vpn, "Wi-Fi only until the switch is on");
  Check(RowsToShow(true, false).vpn && RowsToShow(false, true).vpn && RowsToShow(true, true).wifi, "the VPN row follows the switch or a known route, and Wi-Fi stays");
  // The network name is shown only when permission already exists: never asked for.
  Check(!MaySeeSsid(LocationAccess::kUnknown) && !MaySeeSsid(LocationAccess::kNotDetermined) && !MaySeeSsid(LocationAccess::kDenied) && MaySeeSsid(LocationAccess::kAuthorized),
        "the network name only with existing permission");
  Check(LanLabel(LanKind::kWifi, "Home 5G") == "Same Wi-Fi · Home 5G", "the name is in the label");
  Check(LanLabel(LanKind::kWifi, "") == "Same Wi-Fi", "without a name, the plain label");
  Check(LanLabel(LanKind::kWired, "Home 5G") == "Same network", "a wired network has no name to show");
  Check(LanLabel(LanKind::kNone, "") == "No network", "no network");
}

}  // namespace

// hub_routes.cc's order of events on the Hub Mac, with each write held open by hand until "the vault answers": a check turned off before its probe returns records nothing, a
// retraction waits for a publication already under way, and a publication waiting behind a retraction is dropped when a Turn off came after its check started.
struct HeldWrites {
  RouteWrites writes;
  std::vector<std::string> log;
  base::OnceClosure held;  // the running write's `done`

  // A publication carries its check's generation; a retraction (nullopt) always runs.
  RouteWrites::Write Write(std::string name, std::optional<uint64_t> generation) {
    return base::BindOnce(
        [](HeldWrites* self, std::string name, std::optional<uint64_t> generation, base::OnceClosure done) {
          if (generation && !self->writes.IsCurrent(*generation)) {
            self->log.push_back(name + ":dropped");
            std::move(done).Run();
            return;
          }
          self->log.push_back(name);
          self->held = std::move(done);
        },
        base::Unretained(this), std::move(name), generation);
  }
  void Answer() { std::move(held).Run(); }
};

void HostWrites() {
  {
    RouteWrites writes;
    const uint64_t check = writes.generation();
    writes.TurnedOff();  // the switch is turned off while the probe runs (then Back and in again, or Welcome closed: no page is left to undo it)
    Check(!writes.IsCurrent(check), "a check started before Turn off is no longer current: its probe publishes nothing");
    Check(writes.IsCurrent(writes.generation()), "a check started after Turn off is current");
  }
  {
    HeldWrites h;
    h.writes.Run(h.Write("publish", h.writes.generation()));
    h.writes.TurnedOff();
    h.writes.Run(h.Write("retract", std::nullopt));
    Check(h.log == std::vector<std::string>({"publish"}) && h.writes.waiting() == 1, "a retraction asked for while a publication is under way waits for it");
    h.Answer();
    Check(h.log == std::vector<std::string>({"publish", "retract"}), "and runs once the publication has landed");
    h.Answer();
    Check(!h.writes.running() && h.writes.waiting() == 0, "nothing is left running");
  }
  {
    HeldWrites h;
    h.writes.TurnedOff();
    h.writes.Run(h.Write("retract", std::nullopt));
    h.writes.Run(h.Write("publish", h.writes.generation()));  // Check connection pressed again while the retraction runs
    Check(h.log == std::vector<std::string>({"retract"}), "a publication asked for during a retraction waits for it");
    h.Answer();
    Check(h.log == std::vector<std::string>({"retract", "publish"}), "and lands after it, so the vault ends with the route the person asked for last");
    h.Answer();
    h.log.clear();
    h.writes.Run(h.Write("retract", std::nullopt));
    h.writes.Run(h.Write("publish", h.writes.generation()));
    h.writes.TurnedOff();  // turned off again before the waiting publication ran
    h.writes.Run(h.Write("retract2", std::nullopt));
    h.Answer();
    Check(h.log == std::vector<std::string>({"retract", "publish:dropped", "retract2"}), "a waiting publication whose check was turned off is dropped; the last retraction runs");
    h.Answer();
    Check(!h.writes.running() && h.writes.waiting() == 0, "the writes drain");
  }
}

// DesktopSyncJoin::ClearVpn: a clear asked for while the verification (or any action) runs waits for its answer instead of being dropped.
void QueuedClear() {
  bool waiting = false;
  Check(ClearNow(/*busy=*/false, &waiting) && !waiting, "an idle joining Mac clears at once");
  Check(!ClearNow(/*busy=*/true, &waiting) && waiting, "a clear asked for during a verification waits");
  Check(!ClearDue(/*busy=*/true, &waiting) && waiting, "it keeps waiting while another action runs (the pull that follows a verified route)");
  Check(ClearDue(/*busy=*/false, &waiting) && !waiting, "it runs once the action's answer is in");
  Check(!ClearDue(/*busy=*/false, &waiting), "and only once");
  waiting = true;
  Check(ClearNow(/*busy=*/false, &waiting) && !waiting, "a clear that runs at once takes the waiting one with it");
}

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  Providers();
  Classification();
  Finding();
  Typed();
  Statuses();
  RowsAndLabels();
  HostWrites();
  QueuedClear();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
