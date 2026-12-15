// Copyright 2026 Crescent Authors. MIT License.
// A joined Mac finds its Hub again on the local network by itself (issue #377). The Hub's address on the home network changes often (a cable pulled and the Mac moves to Wi-Fi, a new lease, a router
// that restarted, a private Wi-Fi address): the address saved at pairing then answers nothing, and nobody should have to type another. The Hub keeps advertising `_crescent-hub._tcp` on Bonjour, so
// this Mac browses for it, and keeps an address only when it PROVES to be this account's own Hub (DesktopReplica::AdoptRoute: hello names the pinned Hub key, and the Hub signs an answer to this
// Mac's request). A Bonjour name, a TXT record and an address are only things to try; anyone on the network can copy them.
//
// Pure: no browser, no network, no clock of its own. The host (hub_rediscovery.cc) gathers the facts and does what this says; hub_rediscovery_smoke.cc checks the rules.
//   - When to look: only while this Mac has a local network (Wi-Fi or Ethernet with a private IPv4 address; never offline, never on a VPN alone) and a joined pairing that syncs, and only while the
//     Hub is not answering. Right away, then after 30 s, 2 min and every 5 min, for as long as the Hub stays silent; it stops the moment a pull reaches the Hub. A network change, a restart of the
//     look and "Sync now" begin again from the first step, but never closer than kMinGapMs to the last look, so a flapping network or a held button is no loop.
//   - Which network: only the interfaces of this Mac's own Wi-Fi and Ethernet (EligibleInterface), in `local.` (never a VPN, a tunnel, a virtual bridge or a wide-area search domain), and only a service seen
//     AND resolved on one of those interfaces is a candidate. A network change ends the look under way and every probe it started (LookGate: nothing a look started before can commit once it is over).
//   - Which services are worth a connection: the TXT record names this vault (`vh`) and this Hub (`h`), the way the phone's BonjourRoutes.swift does. At most kCandidateLimit are tried, those on
//     this Mac's own subnets first, and never the address that is already the route.
#ifndef CRESCENT_HUB_REDISCOVERY_POLICY_H_
#define CRESCENT_HUB_REDISCOVERY_POLICY_H_

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "base/synchronization/lock.h"

namespace crescent::rediscovery {

// The wait before the next look, by how many looks have found nothing since the Hub last answered (0: none yet, look now).
inline constexpr int64_t kFirstRetryMs = 30 * 1000;
inline constexpr int64_t kSecondRetryMs = 2 * 60 * 1000;
inline constexpr int64_t kSteadyRetryMs = 5 * 60 * 1000;
// No two looks start closer than this, whatever asks (a flapping network, a held "Sync now").
inline constexpr int64_t kMinGapMs = 5 * 1000;
// A network change waits this long before the look is decided: the pull the same change wakes may well reach the Hub on its saved address, and then there is nothing to find.
inline constexpr int64_t kSettleMs = 3 * 1000;
// How long one look listens for services, and how many candidates it connects to.
inline constexpr int64_t kBrowseWindowMs = 4 * 1000;
inline constexpr size_t kCandidateLimit = 4;

inline int64_t DelayAfterLooks(int looks) {
  if (looks <= 0) return 0;
  if (looks == 1) return kFirstRetryMs;
  if (looks == 2) return kSecondRetryMs;
  return kSteadyRetryMs;
}

enum class Why {
  kPullFailed,      // a pull of the Hub did not reach it
  kNetworkChange,   // the connection type or an address of this Mac changed
  kSyncNow,         // the person pressed Sync now
  kTimer,           // the wait set earlier is over
};

// What the host knows now. The host fills it in; nothing here reads a system.
struct Facts {
  bool joined = false;           // a pairing that syncs: a vault, not pairing, not paused, not removed by the Hub, not being forgotten, this run not quitting
  bool hub_answering = false;    // the last pull reached the Hub
  bool local_network = false;    // LocalNetwork() below
  bool busy = false;             // a look or a verification is under way (it plans the next one when it ends)
  bool permission_denied = false;  // the system said Local Network access is denied to this app: no search repeats by itself (only the person's Sync now tries again)
  int looks = 0;                 // looks that found nothing since the Hub last answered
  int64_t now_ms = 0;
  int64_t last_look_end_ms = -1; // when the last look ended (-1: never)
};

enum class Action { kLookNow, kLookLater, kNothing };
struct Plan {
  Action action = Action::kNothing;
  int64_t wait_ms = 0;  // kLookLater: the host asks again, with the reason in `then`, after this long
  // kLookLater: why the host asks again. The person's own "Sync now" keeps its reason across the wait (it was pressed within kMinGapMs of the last look): the system's refusal of Local Network is
  // overridden by that press, and the press must not become an automatic retry that the refusal then suppresses.
  Why then = Why::kTimer;
  int looks = 0;        // the count the host keeps from here on (a network change or Sync now begin again from 0)
};

inline Plan Decide(Why why, const Facts& facts) {
  Plan plan;
  plan.looks = facts.looks;
  if (!facts.joined || !facts.local_network || facts.busy) return plan;
  if (facts.permission_denied && why != Why::kSyncNow) return plan;
  if (why == Why::kNetworkChange) {
    plan.looks = 0;
    plan.action = Action::kLookLater;
    plan.wait_ms = kSettleMs;
    return plan;
  }
  if (facts.hub_answering) return plan;  // (the Hub is there: a pull that failed a moment ago has since been answered, a timer that was set is moot)
  if (why == Why::kSyncNow) plan.looks = 0;
  // The wait the schedule asks for since the last look ended, and the least gap between two looks; never looked: now.
  int64_t left = 0;
  if (facts.last_look_end_ms >= 0) {
    const int64_t since = std::max<int64_t>(0, facts.now_ms - facts.last_look_end_ms);
    left = std::max<int64_t>(0, std::max(DelayAfterLooks(plan.looks) - since, kMinGapMs - since));
  }
  if (left == 0) {
    plan.action = Action::kLookNow;
  } else {
    plan.action = Action::kLookLater;
    plan.wait_ms = left;
    if (why == Why::kSyncNow) plan.then = Why::kSyncNow;
  }
  return plan;
}

// ---- Which network ----

enum class Connection { kNone, kWifi, kEthernet, kOther };

inline bool IsPrivateIpv4(const std::string& text) {
  // Four decimal numbers of one to three digits, each at most 255, joined by dots, and nothing else.
  std::array<unsigned, 4> part = {0, 0, 0, 0};
  int index = 0, digits = 0;
  for (const char c : text) {
    if (c == '.') {
      if (digits == 0 || index == 3) return false;
      ++index;
      digits = 0;
    } else if (c >= '0' && c <= '9' && digits < 3) {
      part[index] = part[index] * 10 + static_cast<unsigned>(c - '0');
      ++digits;
    } else {
      return false;
    }
  }
  if (index != 3 || digits == 0 || part[0] > 255 || part[1] > 255 || part[2] > 255 || part[3] > 255) return false;
  return part[0] == 10 || (part[0] == 172 && part[1] >= 16 && part[1] <= 31) || (part[0] == 192 && part[1] == 168);
}

// A local network: a connection (Wi-Fi, Ethernet, or one the system cannot name) and a private IPv4 address of this Mac's own. A tailnet or other VPN alone has none, and nothing on it is found by Bonjour.
inline bool LocalNetwork(Connection connection, bool has_private_ipv4) {
  return connection != Connection::kNone && has_private_ipv4;
}

// How the system names an interface's kind (net::NetworkChangeNotifier::ConnectionType), for deciding which interfaces Bonjour may use.
enum class InterfaceKind { kWifi, kEthernet, kUnknown, kOther };

// An interface of this Mac's own local network: Wi-Fi or Ethernet, never a tunnel or other virtual interface by its name (macOS: utun is every VPN and Tailscale, ipsec and ppp the older ones, bridge a VM's,
// awdl and llw Apple's peer-to-peer ones, lo the loopback), whatever type is claimed for it. A physical port the system could not classify (kind unknown) counts when it is named like one (en0, en5).
inline bool EligibleInterface(const std::string& name, InterfaceKind kind) {
  static const char* const kNeverPrefixes[] = {"lo", "utun", "ipsec", "ppp", "tun", "tap", "gif", "stf", "awdl", "llw", "anpi", "bridge", "vmnet", "vboxnet", "veth", "docker", "wg", "tailscale", "ap", "XHC", "p2p"};
  for (const char* prefix : kNeverPrefixes) {
    if (name.rfind(prefix, 0) == 0) return false;
  }
  if (name.empty()) return false;
  if (kind == InterfaceKind::kWifi || kind == InterfaceKind::kEthernet) return true;
  if (kind != InterfaceKind::kUnknown || name.size() < 3 || name.compare(0, 2, "en") != 0) return false;
  for (size_t i = 2; i < name.size(); ++i) {
    if (name[i] < '0' || name[i] > '9') return false;
  }
  return true;
}

// This Mac's own private addresses are read from the system by a worker, which can fail; a failure is not an answer. Only a good read is remembered, and only for a while (the network changes too, and
// not every change is announced); a failed read leaves nothing behind, so the next look, timer or Sync now reads again.
inline constexpr int64_t kAddressesTtlMs = 60 * 1000;
inline bool AddressesFresh(bool known, int64_t read_at_ms, int64_t now_ms) { return known && now_ms - read_at_ms >= 0 && now_ms - read_at_ms < kAddressesTtlMs; }

// ---- Which look is current ----

// A look has a number. A new look, a network change, a pairing that closed and a pull that reached the Hub each make the earlier look's number obsolete, and whatever it started (a browse, a probe that is
// under way on a worker, the commit of a route) asks before it changes anything. Shared with the worker (valid after this gate is gone).
// Asking and changing are ONE step for the commit: Guard(look)(commit) runs `commit` while holding the lock that Begin and Cancel take, so a cancellation either comes first (the commit does not run) or
// after the commit has finished (the route was good when it was saved). There is no moment in between in which the route is being saved for a look that was withdrawn. A cancelling thread waits for a
// commit under way (one small write on the worker; it waits for nothing on the cancelling thread, so no deadlock).
struct LookGate {
  struct Shared {
    base::Lock lock;
    std::atomic<uint64_t> current{0};
  };
  uint64_t last = 0;
  std::shared_ptr<Shared> shared;  // made by the first Begin (no constructor to do it: the build's style rules)

  uint64_t Begin() {
    if (!shared) shared = std::make_shared<Shared>();
    base::AutoLock lock(shared->lock);
    shared->current.store(++last);
    return last;
  }
  // Nothing under way is wanted any more (the next Begin starts a new number). Returns after any commit that was under way has finished.
  void Cancel() {
    if (!shared) return;
    base::AutoLock lock(shared->lock);
    shared->current.store(0);
  }
  bool Wanted(uint64_t look) const { return look != 0 && shared && shared->current.load() == look; }
  // What a worker asks (thread safe, valid after this gate is gone): `guard({})` says whether the look is still wanted; `guard(commit)` runs `commit` only if it is, atomically with respect to Cancel and
  // Begin, and says whether it ran. Not wanted when no look ever began.
  std::function<bool(const std::function<void()>&)> Guard(uint64_t look) const {
    return [shared = shared, look](const std::function<void()>& commit) {
      if (look == 0 || !shared) return false;
      base::AutoLock lock(shared->lock);
      if (shared->current.load() != look) return false;
      if (commit) commit();
      return true;
    };
  }
};

// ---- Which services ----

struct Candidate {
  std::string name;   // the Bonjour service name (shown nowhere, never trusted)
  std::string host;   // an IPv4 literal
  int port = 0;
  uint32_t interface_index = 0;  // the interface the service was seen and resolved on
  std::map<std::string, std::string> txt;
};

// What this Mac knows of its own Hub: DesktopReplica::Status().
struct Identity {
  std::string vault_hint;        // `bonjourHint`: what the Hub's TXT `vh` says for this vault
  std::string hub_device;        // `hubDevice`: what the Hub's TXT `h` says
  std::string current_host;      // the saved route
  int current_port = 0;
  std::vector<std::string> own_addresses;  // this Mac's private IPv4 addresses, to prefer the services on its own subnets
  std::set<uint32_t> interfaces;           // the interfaces of this Mac's own Wi-Fi and Ethernet (EligibleInterface): a service seen anywhere else is never a candidate
};

inline bool ValidPort(int port) { return port >= 1 && port <= 65535; }

// An address worth a connection from here: a private IPv4 literal. (The core accepts only those; the rest, a link-local address a device made up for itself, a loopback, is dropped before a socket opens.)
inline bool UsableHost(const std::string& host) { return IsPrivateIpv4(host); }

// The TXT record is the Hub's own words (transport.h: BonjourTxt): v, min, max, vh (the vault's hint), h (the Hub's device id). A service that does not name this vault and this Hub, or whose version range
// leaves out 2, is not this Hub and is never connected to. This is a cheap filter, not a proof.
inline bool TxtMatches(const std::map<std::string, std::string>& txt, const Identity& identity) {
  if (identity.vault_hint.empty() || identity.hub_device.empty()) return false;
  const auto vh = txt.find("vh");
  const auto h = txt.find("h");
  if (vh == txt.end() || h == txt.end() || vh->second != identity.vault_hint || h->second != identity.hub_device) return false;
  const auto number = [&](const char* key, int fallback) {
    const auto found = txt.find(key);
    if (found == txt.end() || found->second.empty() || found->second.size() > 4) return fallback;
    int value = 0;
    for (char c : found->second) {
      if (c < '0' || c > '9') return fallback;
      value = value * 10 + (c - '0');
    }
    return value;
  };
  return number("min", 2) <= 2 && 2 <= number("max", 2);
}

inline std::string Subnet24(const std::string& host) {
  const size_t last = host.rfind('.');
  return last == std::string::npos ? host : host.substr(0, last);
}

// The candidates to connect to, in order: this Hub's services only (TXT), an address worth a connection, not the route that is already saved, each address and port once per interface (the probe is
// bound to the interface the service was seen on, so the same address on Ethernet and on Wi-Fi are two ways in: one that cannot carry the connection must not hide the other), those on this Mac's own /24
// first (then by address and interface, so the order never depends on which answer came first), at most kCandidateLimit.
inline std::vector<Candidate> Order(std::vector<Candidate> found, const Identity& identity) {
  std::vector<Candidate> kept;
  for (Candidate& one : found) {
    if (!ValidPort(one.port) || !UsableHost(one.host) || !TxtMatches(one.txt, identity) || identity.interfaces.count(one.interface_index) == 0) continue;
    if (one.host == identity.current_host && one.port == identity.current_port) continue;
    const bool twice = std::any_of(kept.begin(), kept.end(), [&](const Candidate& have) { return have.host == one.host && have.port == one.port && have.interface_index == one.interface_index; });
    if (!twice) kept.push_back(std::move(one));
  }
  const auto near_us = [&](const Candidate& one) {
    return std::any_of(identity.own_addresses.begin(), identity.own_addresses.end(), [&](const std::string& mine) { return Subnet24(mine) == Subnet24(one.host); });
  };
  std::stable_sort(kept.begin(), kept.end(), [&](const Candidate& a, const Candidate& b) {
    const bool na = near_us(a), nb = near_us(b);
    if (na != nb) return na;
    return std::tie(a.host, a.port, a.interface_index) < std::tie(b.host, b.port, b.interface_index);
  });
  if (kept.size() > kCandidateLimit) kept.resize(kCandidateLimit);
  return kept;
}

// The first candidate that proved to be this Mac's Hub wins, and the look ends there: the rest are not connected to. `proved(i)` is asked in order. Returns the index or nullopt.
template <typename Proved>
std::optional<size_t> FirstProved(size_t count, Proved proved) {
  for (size_t i = 0; i < count; ++i) {
    if (proved(i)) return i;
  }
  return std::nullopt;
}

// The proof already made the address the route (and saved it); what remains is whether anything must wait for the next look. A route that changed is a Hub that answered somewhere new: the pull is
// asked for at once, and the count of unsuccessful looks starts over.
struct Adopted {
  bool changed_route = false;
  bool pull_now = false;
  int looks = 0;
  // The Hub answered, so it is answering now: no further look is planned while the pull that follows runs (a pull that then fails plans one again).
  bool answering = true;
  bool plan_next_look = false;
};
inline Adopted AfterAdopting(const Identity& identity, const std::string& host, int port) {
  Adopted result;
  result.changed_route = host != identity.current_host || port != identity.current_port;
  result.pull_now = true;
  result.looks = 0;
  return result;
}

// The one short line Settings shows while this runs; empty otherwise (Settings stays short).
inline std::string StatusLine(bool looking) {
  return looking ? "Finding your Hub on this network…" : std::string();
}

// What Settings says when the system will not let this app use the local network (and nothing searches by itself): where to allow it, in one line.
inline std::string LocalNetworkDeniedLine() {
  return "Crescent can’t look for your Hub: allow Local Network for Crescent in System Settings › Privacy & Security › Local Network.";
}

// A failed pull says the Hub did not answer; some failures say instead that something of this Mac's own is wrong (its store, another pairing's files) or that the Hub answered and refused. Only the
// first kind is a Hub that may have moved. `error` is the pull's code (MacSync: pull_error).
inline bool MaybeMoved(const std::string& error) {
  static const char* const kNotMoved[] = {"DEVICE_REVOKED", "NOT_READY", "STORE_UNAVAILABLE", "EXISTING_HOST", "RELATIONSHIP_MISMATCH", "PROFILE_MISSING"};
  for (const char* code : kNotMoved) {
    if (error == code) return false;
  }
  return true;
}

}  // namespace crescent::rediscovery

#endif  // CRESCENT_HUB_REDISCOVERY_POLICY_H_
