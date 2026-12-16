// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/hub_rediscovery.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/values.h"
#include "crescent/desktop_sync_join.h"
#include "crescent/mac_sync.h"
#include "net/base/ip_address.h"
#include "net/base/network_interfaces.h"

namespace crescent {
namespace {

// This Mac's own private IPv4 addresses on Wi-Fi or Ethernet, and those interfaces' indices (what Bonjour is held to). GetNetworkList may block: a worker reads it. A failed read says so (ok false): that is
// not an empty network. A tunnel, VPN or virtual interface is never one of them, whatever type the system gives it, and neither is an interface of unknown type that is not a physical port.
OwnNetwork ReadOwnNetwork() {
  OwnNetwork own;
  net::NetworkInterfaceList list;
  if (!net::GetNetworkList(&list, net::EXCLUDE_HOST_SCOPE_VIRTUAL_INTERFACES)) return own;
  own.ok = true;
  for (const net::NetworkInterface& one : list) {
    if (!one.address.IsIPv4()) continue;
    rediscovery::InterfaceKind kind = rediscovery::InterfaceKind::kOther;
    switch (one.type) {
      case net::NetworkChangeNotifier::CONNECTION_WIFI: kind = rediscovery::InterfaceKind::kWifi; break;
      case net::NetworkChangeNotifier::CONNECTION_ETHERNET: kind = rediscovery::InterfaceKind::kEthernet; break;
      case net::NetworkChangeNotifier::CONNECTION_UNKNOWN: kind = rediscovery::InterfaceKind::kUnknown; break;
      default: break;
    }
    if (!rediscovery::EligibleInterface(one.name, kind) || one.interface_index == 0) continue;
    const std::string text = one.address.ToString();
    if (!rediscovery::IsPrivateIpv4(text)) continue;
    own.addresses.push_back(text);
    own.interfaces.insert(one.interface_index);
  }
  return own;
}

rediscovery::Connection ConnectionNow() {
  switch (net::NetworkChangeNotifier::GetConnectionType()) {
    case net::NetworkChangeNotifier::CONNECTION_NONE: return rediscovery::Connection::kNone;
    case net::NetworkChangeNotifier::CONNECTION_WIFI: return rediscovery::Connection::kWifi;
    case net::NetworkChangeNotifier::CONNECTION_ETHERNET: return rediscovery::Connection::kEthernet;
    default: return rediscovery::Connection::kOther;
  }
}

}  // namespace

HubRediscovery* HubRediscovery::Get() {
  static base::NoDestructor<HubRediscovery> instance;
  return instance.get();
}

HubRediscovery::HubRediscovery() = default;
HubRediscovery::~HubRediscovery() = default;

int64_t HubRediscovery::NowMs() {
  return base::TimeTicks::Now().since_origin().InMilliseconds();
}

rediscovery::Facts HubRediscovery::CurrentFacts() const {
  rediscovery::Facts facts;
  auto* join = DesktopSyncJoin::Get();
  const auto view = join->view();
  // A pairing that syncs: it holds the Hub's vault and is in none of the states in which nothing is pulled or the Hub is not this Mac's to find.
  const bool open = !view.vault.empty() && view.phase != "pairing" && view.phase != "revoked" && view.phase != "paused" && view.phase != "idle" && view.phase != "hostData" &&
                    view.phase != "relationshipMismatch" && view.phase != "unavailable";
  facts.joined = open && !view.hosted && !join->shut_down() && !join->forgetting() && !mac_sync::MacSync::Get()->move_paused() &&
                 !view.bonjour_hint.empty() && !view.hub_device.empty();
  facts.hub_answering = answering_;
  // (an address read that failed, or is old, says nothing: the look reads again, and what it finds decides)
  facts.local_network = rediscovery::LocalNetwork(ConnectionNow(), rediscovery::AddressesFresh(addresses_known_, addresses_read_ms_, NowMs()) ? has_private_ipv4_ : true);
  facts.permission_denied = permission_denied_;
  facts.busy = looking_;
  facts.looks = looks_;
  facts.now_ms = NowMs();
  facts.last_look_end_ms = last_look_end_ms_;
  return facts;
}

void HubRediscovery::PullDone(bool reached, const std::string& error) {
  if (reached) {
    answering_ = true;
    looks_ = 0;
    timer_.Stop();
    // The Hub answered on the saved address while this was looking (a slow wake of the network): nothing is left to find, and what the look started (a probe on a worker) must not commit a route.
    if (looking_) CancelLook();
    return;
  }
  answering_ = false;
  if (!rediscovery::MaybeMoved(error)) return;
  Consider(rediscovery::Why::kPullFailed);
}

void HubRediscovery::NetworkChanged() {
  addresses_known_ = false;  // (the addresses are read again by the next look)
  // Whatever was found, or is being checked, was found on the network that is gone: the candidates and the probes under way are dropped, and a probe on a worker that gets as far as saving a route finds
  // that it is no longer wanted.
  CancelLook();
  Consider(rediscovery::Why::kNetworkChange);
}

void HubRediscovery::SyncNowAsked() {
  Consider(rediscovery::Why::kSyncNow);
}

void HubRediscovery::PairingClosed() {
  timer_.Stop();
  CancelLook();
  answering_ = false;
  looks_ = 0;
  last_look_end_ms_ = -1;
  SetPermissionDenied(false);
}

void HubRediscovery::CancelLook() {
  gate_.Cancel();
  browser_.reset();
  order_.clear();
  next_ = 0;
  busy_retries_ = 0;
  SetLooking(false);
}

void HubRediscovery::SetPermissionDenied(bool denied) {
  if (permission_denied_ == denied) return;
  permission_denied_ = denied;
  mac_sync::MacSync::Get()->SetLocalNetworkDenied(denied);
}

void HubRediscovery::Consider(rediscovery::Why why) {
  const rediscovery::Plan plan = rediscovery::Decide(why, CurrentFacts());
  looks_ = plan.looks;
  switch (plan.action) {
    case rediscovery::Action::kLookNow:
      timer_.Stop();
      StartLook();
      break;
    case rediscovery::Action::kLookLater:
      // Always from the newest plan: it is counted from the end of the last look, so a pull that fails every few seconds only moves the same moment.
      // The reason is kept across the wait: Sync now pressed too soon after a look is still the person's request when the wait is over (Local Network being denied suppresses only automatic retries).
      timer_.Start(FROM_HERE, base::Milliseconds(plan.wait_ms), base::BindOnce(&HubRediscovery::Consider, base::Unretained(this), plan.then));
      break;
    case rediscovery::Action::kNothing:
      break;
  }
}

void HubRediscovery::StartLook() {
  if (looking_) return;
  SetLooking(true);
  busy_retries_ = 0;
  const uint64_t look = gate_.Begin();
  base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::BEST_EFFORT}, base::BindOnce(&ReadOwnNetwork),
                                               base::BindOnce(&HubRediscovery::OnNetwork, weak_.GetWeakPtr(), look));
}

void HubRediscovery::OnNetwork(uint64_t look, OwnNetwork own) {
  if (!gate_.Wanted(look) || !looking_) return;
  if (!own.ok) {
    // The system could not list this Mac's interfaces just now. That is no answer ("no private address" would switch the search off until the network changed): nothing is remembered, the look counts as one that
    // found nothing, and the next failed pull, timer or Sync now reads them again.
    addresses_known_ = false;
    mac_sync::MacSync::Get()->TraceHub(base::DictValue().Set("event", "rediscovery").Set("what", "interfaces-unreadable"));
    EndLook(false);
    return;
  }
  has_private_ipv4_ = !own.addresses.empty();
  addresses_known_ = true;
  addresses_read_ms_ = NowMs();
  if (!rediscovery::LocalNetwork(ConnectionNow(), has_private_ipv4_)) {
    // Offline, or only on a VPN: nothing on the local network to find. It counts as a look, so that a Mac that stays so is not asked again every few seconds.
    mac_sync::MacSync::Get()->TraceHub(base::DictValue().Set("event", "rediscovery").Set("what", "no-local-network"));
    EndLook(false);
    return;
  }
  browser_ = std::make_unique<SyncBonjourBrowser>();
  std::set<uint32_t> interfaces = own.interfaces;
  if (!browser_->Start(base::Milliseconds(rediscovery::kBrowseWindowMs), std::move(interfaces), base::BindOnce(&HubRediscovery::OnBrowsed, weak_.GetWeakPtr(), look, own.addresses, own.interfaces))) {
    const bool denied = browser_->permission_denied();
    mac_sync::MacSync::Get()->TraceHub(base::DictValue().Set("event", "rediscovery").Set("what", denied ? "local-network-denied" : "browse-refused"));
    if (denied) SetPermissionDenied(true);
    EndLook(false);
  }
}

void HubRediscovery::OnBrowsed(uint64_t look, std::vector<std::string> own_addresses, std::set<uint32_t> interfaces, SyncBonjourBrowser::Outcome outcome) {
  if (!gate_.Wanted(look) || !looking_) return;
  browser_.reset();
  if (outcome.permission_denied && outcome.services.empty()) {
    // The system answered the browse with a refusal: Local Network is denied to this app. It is said once in Settings, and nothing searches again by itself until the person presses Sync now.
    mac_sync::MacSync::Get()->TraceHub(base::DictValue().Set("event", "rediscovery").Set("what", "local-network-denied"));
    SetPermissionDenied(true);
    EndLook(false);
    return;
  }
  SetPermissionDenied(false);
  std::vector<SyncBonjourBrowser::Service> services = std::move(outcome.services);
  const auto view = DesktopSyncJoin::Get()->view();
  identity_ = rediscovery::Identity();
  identity_.vault_hint = view.bonjour_hint;
  identity_.hub_device = view.hub_device;
  identity_.current_host = view.host;
  identity_.current_port = view.port;
  identity_.own_addresses = std::move(own_addresses);
  identity_.interfaces = std::move(interfaces);
  std::vector<rediscovery::Candidate> found;
  for (SyncBonjourBrowser::Service& service : services) {
    rediscovery::Candidate one;
    one.name = std::move(service.name);
    one.host = std::move(service.host);
    one.port = service.port;
    one.interface_index = service.interface_index;
    one.txt = std::move(service.txt);
    found.push_back(std::move(one));
  }
  order_ = rediscovery::Order(std::move(found), identity_);
  next_ = 0;
  mac_sync::MacSync::Get()->TraceHub(base::DictValue().Set("event", "rediscovery").Set("what", "browsed").Set("services", static_cast<int>(services.size())).Set("candidates", static_cast<int>(order_.size())));
  VerifyNext(look);
}

void HubRediscovery::VerifyNext(uint64_t look) {
  if (!gate_.Wanted(look) || !looking_) return;
  if (next_ >= order_.size()) {
    EndLook(false);
    return;
  }
  const rediscovery::Candidate& one = order_[next_];
  // The probe runs on a worker; the route it would save is committed only while this look is still the current one (a network change, or a pull that reached the Hub, ends it).
  DesktopSyncJoin::Get()->AdoptRoute(one.host, one.port, one.interface_index, gate_.Guard(look), base::BindOnce(&HubRediscovery::OnVerified, weak_.GetWeakPtr(), look));
}

void HubRediscovery::OnVerified(uint64_t look, std::string code) {
  if (!gate_.Wanted(look) || !looking_) return;
  if (next_ >= order_.size()) {
    EndLook(false);
    return;
  }
  const rediscovery::Candidate one = order_[next_];
  mac_sync::MacSync::Get()->TraceHub(base::DictValue().Set("event", "rediscovery").Set("what", "candidate").Set("host", one.host).Set("port", one.port).Set("result", code.empty() ? "adopted" : code));
  if (code.empty()) {
    // The first candidate that proved to be this Mac's own Hub wins: the rest are never connected to. It is the route now and saved; the pull that follows is asked for at once.
    EndLook(true);
    return;
  }
  if (code == "BUSY" && busy_retries_ < 5) {
    // Another action of the pairing is running (a pull): the same candidate again in a moment.
    ++busy_retries_;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&HubRediscovery::VerifyNext, weak_.GetWeakPtr(), look), base::Seconds(2));
    return;
  }
  if (code == "UNAVAILABLE" || code == "BUSY") {
    EndLook(false);
    return;
  }
  ++next_;
  busy_retries_ = 0;
  VerifyNext(look);
}

void HubRediscovery::EndLook(bool found) {
  rediscovery::Adopted after;
  if (found && next_ < order_.size()) after = rediscovery::AfterAdopting(identity_, order_[next_].host, order_[next_].port);
  gate_.Cancel();
  browser_.reset();
  order_.clear();
  next_ = 0;
  last_look_end_ms_ = NowMs();
  looks_ = found ? after.looks : looks_ + 1;
  SetLooking(false);
  if (found) {
    // The Hub answered at this address, so it is answering now: no look is planned for 5 s from now while the pull this asks for runs (one that fails plans one: PullDone). Whatever timer was set is moot.
    answering_ = after.answering;
    if (after.answering) timer_.Stop();
    mac_sync::MacSync::Get()->HubFoundAgain();
    if (!after.plan_next_look) return;
  }
  Consider(rediscovery::Why::kTimer);
}

void HubRediscovery::SetLooking(bool on) {
  if (looking_ == on) return;
  looking_ = on;
  mac_sync::MacSync::Get()->SetFindingHub(on);
}

}  // namespace crescent
