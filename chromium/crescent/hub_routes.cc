// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/hub_routes.h"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "base/task/thread_pool.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "components/prefs/pref_service.h"
#include "crescent/desktop_sync_join.h"
#include "crescent/phone_sync.h"
#include "crescent/sync_network.h"
#include "crescent/vpn_route.h"
#include "crescent/workspace_prefs.h"
#include "net/base/network_interfaces.h"

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
#include "crescent/sync_replica_service.h"
#include "crescent/wifi_info.h"
#endif

namespace crescent::vpn {
namespace {

// What this Mac's interfaces say, read on a worker (GetNetworkList may block).
struct Network {
  std::vector<SyncInterface> interfaces;
  LanKind lan = LanKind::kNone;
  std::string lan_address;  // the best private address on a Wi-Fi or wired interface
  bool hub_on_disk = false;  // this Mac holds a Hub of its own (running or not)
};

Network ReadNetwork() {
  Network network;
  network.hub_on_disk = DesktopSyncJoin::HasHostDataOnDisk();
  net::NetworkInterfaceList list;
  if (!net::GetNetworkList(&list, net::EXCLUDE_HOST_SCOPE_VIRTUAL_INTERFACES)) return network;
  for (const net::NetworkInterface& n : list) {
    SyncInterface interface;
    interface.name = n.name;
    interface.friendly_name = n.friendly_name;
    interface.wifi_or_ethernet = n.type == net::NetworkChangeNotifier::CONNECTION_WIFI || n.type == net::NetworkChangeNotifier::CONNECTION_ETHERNET;
    interface.address = n.address;
    network.interfaces.push_back(std::move(interface));
  }
  for (const std::string& host : ChooseLanHosts(network.interfaces)) {
    if (ClassifyAddress(host) != AddressClass::kPrivate) continue;
    network.lan_address = host;
    for (const net::NetworkInterface& n : list) {
      if (n.address.ToString() != host) continue;
      network.lan = n.type == net::NetworkChangeNotifier::CONNECTION_WIFI ? LanKind::kWifi : LanKind::kWired;
      break;
    }
    break;
  }
  return network;
}

// What the Hub Mac's own check found, this run: the provider and address it was about, and what happened.
struct Session {
  Probe host_probe = Probe::kNotRun;
  std::string host_provider;
  std::string host_address;
  bool host_hub_off = false;
  bool host_turned_off = false;
  Probe client_probe = Probe::kNotRun;
  std::string client_address;
};
Session& Current() {
  static base::NoDestructor<Session> session;
  return *session;
}

// Every TurnOff starts a new generation, and the Hub Mac's vault writes run one at a time (vpn_route.h: RouteWrites). A check (either role) records nothing once its generation is
// gone: a probe that returns after the switch was turned off, from a page that went Back or was closed, neither publishes nor shows its answer.
RouteWrites& Writes() {
  static base::NoDestructor<RouteWrites> writes;
  return *writes;
}

// A joined Mac whose person turned the route off (workspace_prefs.h: kHubVpnDeclinedPref) stays off until explicitly turned on again.
bool Declined(const std::string& vault) {
  return !vault.empty() && g_browser_process->local_state()->GetString(kHubVpnDeclinedPref) == vault;
}
void SetDeclined(const std::string& vault) {
  g_browser_process->local_state()->SetString(kHubVpnDeclinedPref, vault);
}
void ClearDeclined() {
  g_browser_process->local_state()->ClearPref(kHubVpnDeclinedPref);
}

std::string PillName(Pill pill) {
  switch (pill) {
    case Pill::kSetUp: return "setUp";
    case Pill::kChecking: return "checking";
    case Pill::kReady: return "ready";
    case Pill::kUnreachable: return "unreachable";
    case Pill::kSilent: return "silent";
  }
  return "setUp";
}

std::string DetailName(Detail detail) {
  switch (detail) {
    case Detail::kNone: return "none";
    case Detail::kNotOnVpn: return "notOnVpn";
    case Detail::kHubNoAnswer: return "hubNoAnswer";
    case Detail::kWrongDevice: return "wrongDevice";
    case Detail::kNoRecord: return "noRecord";
    case Detail::kHubOff: return "hubOff";
    case Detail::kNoAddress: return "noAddress";
    case Detail::kNotListening: return "notListening";
    case Detail::kBadAddress: return "badAddress";
    case Detail::kReady: return "ready";
    case Detail::kWentQuiet: return "wentQuiet";
  }
  return "none";
}

struct Saved {
  Provider provider = Provider::kNone;
  std::string host;
};
Saved ReadSaved() {
  Saved saved;
  const base::DictValue& dict = g_browser_process->local_state()->GetDict(kHubVpnPref);
  if (const std::string* provider = dict.FindString("provider")) saved.provider = ParseProvider(*provider);
  if (const std::string* host = dict.FindString("host")) saved.host = *host;
  if (saved.provider == Provider::kNone || !IsRouteAddress(saved.host)) return {};
  return saved;
}
void WriteSaved(Provider provider, const std::string& host) {
  g_browser_process->local_state()->SetDict(kHubVpnPref, base::DictValue().Set("provider", std::string(ProviderId(provider))).Set("host", host));
}
void ClearSaved() {
  g_browser_process->local_state()->ClearPref(kHubVpnPref);
}

bool HubRunsHere() {
  const auto kind = phone_sync::PhoneSync::Get()->view().kind;
  return kind == phone_sync::View::Kind::kOn || kind == phone_sync::View::Kind::kStarting;
}

// `last_reached`: when the Hub last answered (a joining Mac's first route); null for never or not applicable. The page words it ("Not answering · last reached 14:32").
base::DictValue LanDict(const Network& network, const std::string& address, Pill pill, base::Time last_reached = base::Time()) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  const WifiInfo wifi = network.lan == LanKind::kWifi ? ReadWifiInfo() : WifiInfo();
  const std::string ssid = MaySeeSsid(wifi.access) ? wifi.ssid : std::string();
#else
  const std::string ssid;
#endif
  base::DictValue lan;
  lan.Set("kind", network.lan == LanKind::kWifi ? "wifi" : network.lan == LanKind::kWired ? "wired" : "none");
  lan.Set("label", LanLabel(network.lan, ssid));
  if (!ssid.empty()) lan.Set("ssid", ssid);
  if (!address.empty()) lan.Set("address", address);
  lan.Set("pill", PillName(pill));
  if (!last_reached.is_null()) lan.Set("lastReached", last_reached.InMillisecondsFSinceUnixEpoch());
  return lan;
}

base::DictValue VpnDict(Provider provider, const std::string& address, const std::string& this_mac, bool saved, std::optional<bool> on_vpn, RouteStatus status,
                        base::Time last_reached = base::Time()) {
  base::DictValue vpn;
  vpn.Set("saved", saved);
  vpn.Set("provider", std::string(ProviderId(provider)));
  vpn.Set("needsTyped", NeedsTypedAddress(provider));
  if (!address.empty()) vpn.Set("address", address);
  if (!this_mac.empty()) vpn.Set("thisMac", this_mac);
  if (on_vpn.has_value()) vpn.Set("onVpn", *on_vpn);
  vpn.Set("pill", PillName(status.pill));
  vpn.Set("detail", DetailName(status.detail));
  if (!last_reached.is_null()) vpn.Set("lastReached", last_reached.InMillisecondsFSinceUnixEpoch());
  return vpn;
}

void Finish(std::string provider_hint, Reply reply, Network network) {
  base::DictValue out;
  Session& session = Current();
  const auto join = DesktopSyncJoin::Get()->view();
  const bool hub_running = HubRunsHere();
  // A Hub Mac whose Hub has stopped (or never started this run) is still the Hub Mac: its rows say the Hub is not running instead of vanishing or staying "Ready".
  const bool hub_stopped = !hub_running && network.hub_on_disk && join.vault.empty();
  if (hub_running || hub_stopped) {
    out.Set("role", "host");
    out.Set("hubRunning", hub_running);
    const Saved saved = ReadSaved();
    Provider provider = ParseProvider(provider_hint);
    if (provider == Provider::kNone) provider = saved.provider;
    std::string this_mac;
    if (provider != Provider::kNone && NeedsTypedAddress(provider)) {
      // A typed address is this Mac's only while it is still one of its own (a VPN that was switched off takes it away).
      std::string normalized;
      if (saved.provider == provider && CheckTypedAddress(saved.host, network.interfaces, &normalized) == TypedAddress::kOk) this_mac = normalized;
    } else if (const auto own = FindOwnAddress(provider, network.interfaces)) {
      this_mac = *own;
    }
    const bool recorded = saved.provider == provider && !saved.host.empty() && saved.host == this_mac;
    Probe probe = Probe::kNotRun;
    if (session.host_provider == ProviderId(provider)) probe = session.host_probe;
    if (probe == Probe::kNotRun && recorded) probe = Probe::kOk;  // recorded earlier and the address is still this Mac's: the Hub listens on every interface
    RouteStatus status = HostStatus(!this_mac.empty(), probe);
    if (session.host_hub_off && session.host_provider == ProviderId(provider)) status = {Pill::kUnreachable, Detail::kHubOff};
    if (hub_stopped) status = {Pill::kSilent, Detail::kHubOff};
    out.Set("lan", LanDict(network, network.lan_address, hub_stopped ? Pill::kSilent : Pill::kReady));
    base::DictValue vpn = VpnDict(provider, recorded ? saved.host : this_mac, this_mac, saved.provider != Provider::kNone, std::nullopt, status);
    if (session.host_turned_off) vpn.Set("declined", true);
    out.Set("vpn", std::move(vpn));
  } else if (!join.vault.empty() && !join.hosted) {  // Crescent Cloud has no route to set up
    out.Set("role", "client");
    const Provider provider = ParseProvider(join.hub_vpn_provider);
    const bool offers = join.hub_vpn_present && IsRouteAddress(join.hub_vpn_host);
    std::optional<bool> on_vpn;
    std::string own_address;  // this Mac's own address on the Hub's VPN, read from its interfaces (nothing is contacted)
    if (offers && !NeedsTypedAddress(provider)) {
      const auto own = FindOwnAddress(provider, network.interfaces);
      on_vpn = own.has_value();
      if (own) own_address = *own;
    }
    // Turned off here: the row says "Set up" (not "Ready") while the clear of a route verified earlier waits for an action that is running (DesktopSyncJoin::ClearVpn).
    const bool declined = Declined(join.vault);
    Probe probe = Probe::kNotRun;
    if (!declined && offers && join.vpn_verified && join.vpn_host == join.hub_vpn_host) probe = Probe::kOk;
    else if (!declined && session.client_address == join.hub_vpn_host) probe = session.client_probe;
    // A route verified earlier is history; what the rows say follows whether the Hub answers NOW (this Mac's own pulls: vpn_route.h: Reach).
    const Reach reach = join.reach == DesktopSyncJoin::View::Reach::kAnswering ? Reach::kAnswering
                      : join.reach == DesktopSyncJoin::View::Reach::kSilent ? Reach::kSilent : Reach::kUnknown;
    const RouteStatus status = WithReach(ClientStatus(offers, on_vpn, probe), reach);
    // The first route (the Hub's address on the network this Mac paired on): ready while the Hub answers, "not answering" (with when it last did) once it does not, and back by itself.
    const RouteStatus lan_status = ClientLanStatus(join.busy, join.route_verified || !join.last_reached.is_null(), reach);
    const bool known_address = join.route_verified || !join.last_reached.is_null() || join.last_pull_succeeded;
    out.Set("lan", LanDict(network, known_address ? join.host : std::string(), lan_status.pill, lan_status.pill == Pill::kSilent ? join.last_reached : base::Time()));
    base::DictValue vpn = VpnDict(provider, offers ? join.hub_vpn_host : std::string(), own_address, offers, on_vpn, status, status.pill == Pill::kSilent ? join.last_reached : base::Time());
    if (declined) vpn.Set("declined", true);
    out.Set("vpn", std::move(vpn));
  } else {
    out.Set("role", "none");
    out.Set("lan", LanDict(network, network.lan_address, Pill::kSetUp));
    out.Set("vpn", VpnDict(ParseProvider(provider_hint), std::string(), std::string(), false, std::nullopt, {Pill::kSetUp, Detail::kNone}));
  }
  std::move(reply).Run(std::move(out));
}

void DescribeWith(std::string provider_hint, Reply reply) {
  base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE}, base::BindOnce(&ReadNetwork),
                                               base::BindOnce(&Finish, std::move(provider_hint), std::move(reply)));
}

// ---- The Hub Mac ----

// Does the Hub that runs here answer on `address` as the Hub it answers as on this Mac's own loopback? Blocking (a worker).
Probe ProbeOwnHub(std::string address, int port) {
#if BUILDFLAG(IS_MAC)
  const auto own = HubKeyAt("127.0.0.1", port, /*allow_loopback=*/true);
  if (!own || own->empty()) return Probe::kNoAnswer;
  const auto there = HubKeyAt(address, port, /*allow_loopback=*/false);
  if (!there) return Probe::kNoAnswer;
  return *there == *own ? Probe::kOk : Probe::kWrongDevice;
#else
  return Probe::kNoAnswer;
#endif
}

// The route is written to Local State and the vault, after any write asked for before it (Writes()), and only while its check is still current: a Turn off that came while the
// probe ran or while this waited publishes nothing.
void PublishHost(uint64_t generation, Provider provider, std::string address, Reply reply, base::OnceClosure done) {
  if (!Writes().IsCurrent(generation)) {
    std::move(done).Run();
    DescribeWith(std::string(ProviderId(provider)), std::move(reply));
    return;
  }
  WriteSaved(provider, address);
  phone_sync::PhoneSync::Get()->PublishVpnRoute(std::string(ProviderId(provider)), address,
      base::BindOnce([](uint64_t generation, Provider provider, Reply reply, base::OnceClosure done, bool published) {
        if (!published) {
          // The Hub went away between the check and the record: nothing was told to a joining Mac, so nothing is kept either.
          ClearSaved();
          if (Writes().IsCurrent(generation)) {
            Session& session = Current();
            session.host_hub_off = true;
            session.host_probe = Probe::kNoAnswer;
          }
        }
        // A Turn off asked for while this was under way runs now (Writes()), and takes out what was just recorded.
        std::move(done).Run();
        DescribeWith(std::string(ProviderId(provider)), std::move(reply));
      }, generation, provider, std::move(reply), std::move(done)));
}

void FinishHostCheck(uint64_t generation, Provider provider, std::string address, Reply reply, Probe probe) {
  if (!Writes().IsCurrent(generation)) {
    // Turned off while the probe ran: nothing is recorded, and the answer is what is true now.
    DescribeWith(std::string(ProviderId(provider)), std::move(reply));
    return;
  }
  Session& session = Current();
  session.host_provider = std::string(ProviderId(provider));
  session.host_address = address;
  session.host_probe = probe;
  if (probe != Probe::kOk) {
    DescribeWith(session.host_provider, std::move(reply));
    return;
  }
  Writes().Run(base::BindOnce(&PublishHost, generation, provider, std::move(address), std::move(reply)));
}

void CheckHost(uint64_t generation, Provider provider, std::string typed, Reply reply, Network network) {
  if (!Writes().IsCurrent(generation)) {
    DescribeWith(std::string(ProviderId(provider)), std::move(reply));
    return;
  }
  Session& session = Current();
  session.host_hub_off = false;
  session.host_provider = std::string(ProviderId(provider));
  session.host_address.clear();
  const auto hub = phone_sync::PhoneSync::Get()->view();
  if (hub.kind != phone_sync::View::Kind::kOn || hub.port <= 0) {
    session.host_hub_off = true;
    session.host_probe = Probe::kNoAnswer;
    DescribeWith(session.host_provider, std::move(reply));
    return;
  }
  std::string address;
  if (NeedsTypedAddress(provider)) {
    if (CheckTypedAddress(typed, network.interfaces, &address) != TypedAddress::kOk) {
      session.host_probe = Probe::kBadAddress;
      DescribeWith(session.host_provider, std::move(reply));
      return;
    }
  } else if (const auto own = FindOwnAddress(provider, network.interfaces)) {
    address = *own;
  } else {
    session.host_probe = Probe::kNotRun;  // nothing found: "this Mac isn't on that VPN yet"
    DescribeWith(session.host_provider, std::move(reply));
    return;
  }
  session.host_probe = Probe::kRunning;
  base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE}, base::BindOnce(&ProbeOwnHub, address, hub.port),
                                               base::BindOnce(&FinishHostCheck, generation, provider, address, std::move(reply)));
}

// Takes the route out of the vault, after any publication under way (Writes()). The saved address stays while the record could not be taken out (the Hub stopped meanwhile):
// turning off is then tried again, never half done.
void RetractHost(Reply reply, base::OnceClosure done) {
  if (ReadSaved().provider == Provider::kNone) {
    std::move(done).Run();
    DescribeWith("", std::move(reply));
    return;
  }
  phone_sync::PhoneSync::Get()->RetractVpnRoute(base::BindOnce([](Reply reply, base::OnceClosure done, bool retracted) {
    if (retracted) ClearSaved();
    std::move(done).Run();
    DescribeWith("", std::move(reply));
  }, std::move(reply), std::move(done)));
}

// ---- The joining Mac ----

void FinishClientCheck(uint64_t generation, std::string address, Reply reply, std::string error) {
  if (!Writes().IsCurrent(generation)) {
    // Turned off while it ran: the answer is not kept (the clear that Turn off asked for runs after this verification: DesktopSyncJoin::ClearVpn), and nothing is asked again.
    DescribeWith("", std::move(reply));
    return;
  }
  Session& session = Current();
  session.client_address = address;
  if (error == "BUSY") {
    session.client_probe = Probe::kNotRun;
    DescribeWith("", base::BindOnce([](Reply reply, base::DictValue state) {
      state.Set("busy", true);
      std::move(reply).Run(std::move(state));
    }, std::move(reply)));
    return;
  }
  session.client_probe = error.empty() ? Probe::kOk
                       : error == "NOT_THIS_HUB" ? Probe::kWrongDevice
                       : error == "NO_PRIVATE_ROUTE" ? Probe::kBadAddress
                       : Probe::kNoAnswer;
  DescribeWith("", std::move(reply));
}

void CheckClient(uint64_t generation, Reply reply) {
  auto* join = DesktopSyncJoin::Get();
  const auto view = join->view();
  if (!view.hub_vpn_present || !IsRouteAddress(view.hub_vpn_host) || view.port <= 0) {
    Current().client_probe = Probe::kNotRun;
    DescribeWith("", std::move(reply));
    return;
  }
  Current().client_probe = Probe::kRunning;
  Current().client_address = view.hub_vpn_host;
  join->VerifyVpn(view.hub_vpn_host, view.port, base::BindOnce(&FinishClientCheck, generation, view.hub_vpn_host, std::move(reply)));
}

}  // namespace

void Describe(const std::string& provider_hint, Reply reply) {
  DescribeWith(provider_hint, std::move(reply));
}

void Check(const std::string& provider_id, const std::string& typed_address, bool turn_on, Reply reply) {
  const uint64_t generation = Writes().generation();
  if (HubRunsHere()) {
    const Provider provider = ParseProvider(provider_id);
    if (provider == Provider::kNone || (Current().host_turned_off && !turn_on)) {
      DescribeWith(provider_id, std::move(reply));
      return;
    }
    if (turn_on) Current().host_turned_off = false;
    base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE}, base::BindOnce(&ReadNetwork),
                                                 base::BindOnce(&CheckHost, generation, provider, typed_address, std::move(reply)));
    return;
  }
  if (const auto join = DesktopSyncJoin::Get()->view(); !join.vault.empty() && !join.hosted) {
    if (turn_on) ClearDeclined();
    if (!Declined(join.vault)) {
      CheckClient(generation, std::move(reply));
      return;
    }
  }
  DescribeWith("", std::move(reply));
}

void TurnOn(const std::string& provider_hint, Reply reply) {
  if (HubRunsHere()) Current().host_turned_off = false;
  else ClearDeclined();
  DescribeWith(provider_hint, std::move(reply));
}

void TurnOff(Reply reply) {
  // Any check still running belongs to the route as it was before: it records nothing now (Writes()), and this run's answers are forgotten at once.
  Writes().TurnedOff();
  Current() = Session();
  if (HubRunsHere()) {
    Current().host_turned_off = true;
    Writes().Run(base::BindOnce(&RetractHost, std::move(reply)));
    return;
  }
  auto* join = DesktopSyncJoin::Get();
  if (const std::string vault = join->view().vault; !vault.empty() && !join->view().hosted) {
    // The person's choice outlives this page and this window: Welcome and Settings do not check this Hub's route by themselves again.
    SetDeclined(vault);
    join->ClearVpn();
  }
  DescribeWith("", std::move(reply));
}

}  // namespace crescent::vpn
