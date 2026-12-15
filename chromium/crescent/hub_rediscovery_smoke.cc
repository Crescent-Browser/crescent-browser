// Copyright 2026 Crescent Authors. MIT License.
// A joined Mac finds its Hub again by itself (crescent/hub_rediscovery_policy.h, issue #377): when it looks, the back-off, which Bonjour services are worth a connection and in what order, which of them wins,
// and the words. Pure, with synthetic values. The proof that a candidate is this Mac's own Hub (hello names the pinned key, the Hub signs an answer) is the sync core's, in desktop_replica_test.cc.
#include <stdio.h>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include "crescent/hub_rediscovery_policy.h"

namespace {

int g_checks = 0, g_failures = 0;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

using namespace crescent::rediscovery;

Facts Silent() {
  Facts facts;
  facts.joined = true;
  facts.local_network = true;
  facts.hub_answering = false;
  facts.now_ms = 1'000'000;
  return facts;
}

Identity Mine() {
  Identity identity;
  identity.vault_hint = "0123456789abcdef";
  identity.hub_device = "HubDeviceMine";
  identity.current_host = "192.168.0.3";
  identity.current_port = 59730;
  identity.own_addresses = {"192.168.0.77"};
  identity.interfaces = {7};  // en0
  return identity;
}

Candidate Service(const std::string& host, int port, const std::string& vh, const std::string& h) {
  Candidate one;
  one.name = "Crescent Browser";
  one.host = host;
  one.port = port;
  one.interface_index = 7;
  one.txt = {{"v", "2"}, {"min", "2"}, {"max", "2"}, {"vh", vh}, {"h", h}};
  return one;
}

void BackoffSchedule() {
  Check(DelayAfterLooks(0) == 0 && DelayAfterLooks(-1) == 0, "the first look is at once");
  Check(DelayAfterLooks(1) == 30'000, "then 30 s");
  Check(DelayAfterLooks(2) == 120'000, "then 2 min");
  Check(DelayAfterLooks(3) == 300'000 && DelayAfterLooks(4) == 300'000 && DelayAfterLooks(1000) == 300'000, "then every 5 min, for as long as the Hub is silent");
}

void WhenToLook() {
  {
    Facts facts = Silent();
    const Plan plan = Decide(Why::kPullFailed, facts);
    Check(plan.action == Action::kLookNow, "a pull that did not reach the Hub: look now (never looked)");
  }
  {
    Facts facts = Silent();
    facts.joined = false;
    Check(Decide(Why::kPullFailed, facts).action == Action::kNothing && Decide(Why::kNetworkChange, facts).action == Action::kNothing && Decide(Why::kSyncNow, facts).action == Action::kNothing,
          "no pairing that syncs (pairing, paused, removed, forgetting, quitting): nothing is looked for");
  }
  {
    Facts facts = Silent();
    facts.local_network = false;
    Check(Decide(Why::kPullFailed, facts).action == Action::kNothing && Decide(Why::kTimer, facts).action == Action::kNothing && Decide(Why::kSyncNow, facts).action == Action::kNothing,
          "offline, or on a VPN alone: nothing is looked for (the next network change decides)");
    Check(Decide(Why::kNetworkChange, facts).action == Action::kNothing, "a network change that leaves no local network looks for nothing either");
  }
  {
    Facts facts = Silent();
    facts.busy = true;
    Check(Decide(Why::kPullFailed, facts).action == Action::kNothing && Decide(Why::kSyncNow, facts).action == Action::kNothing, "a look under way is not started a second time");
  }
  {
    Facts facts = Silent();
    facts.hub_answering = true;
    Check(Decide(Why::kPullFailed, facts).action == Action::kNothing && Decide(Why::kTimer, facts).action == Action::kNothing && Decide(Why::kSyncNow, facts).action == Action::kNothing,
          "once the Hub answers, nothing is looked for, and a wait that was set is moot");
  }
  // The schedule: after each look that found nothing, the next waits as long as the table says, counted from the end of the last one.
  {
    Facts facts = Silent();
    facts.looks = 1;
    facts.last_look_end_ms = facts.now_ms - 10'000;
    Plan plan = Decide(Why::kPullFailed, facts);
    Check(plan.action == Action::kLookLater && plan.wait_ms == 20'000, "after one empty look: 30 s from its end (20 s left)");
    facts.now_ms += 20'000;
    Check(Decide(Why::kTimer, facts).action == Action::kLookNow, "and then it looks");
    facts.looks = 2;
    facts.last_look_end_ms = facts.now_ms - 1000;
    plan = Decide(Why::kPullFailed, facts);
    Check(plan.action == Action::kLookLater && plan.wait_ms == 119'000, "after two: 2 min");
    facts.looks = 3;
    plan = Decide(Why::kPullFailed, facts);
    Check(plan.action == Action::kLookLater && plan.wait_ms == 299'000, "after three: 5 min");
    facts.looks = 40;
    facts.last_look_end_ms = facts.now_ms;
    plan = Decide(Why::kPullFailed, facts);
    Check(plan.action == Action::kLookLater && plan.wait_ms == 300'000, "and 5 min it stays: no busy loop however long the Hub is gone");
  }
  // Every failed pull asks again, and must not start a look before its time (the loop pulls every few seconds).
  {
    Facts facts = Silent();
    facts.looks = 3;
    facts.last_look_end_ms = facts.now_ms - 2000;
    Check(Decide(Why::kPullFailed, facts).action == Action::kLookLater, "a pull that fails 2 s after a look does not start another");
  }
  // A network change begins again from the first step, after a short settle (the pull it wakes may reach the Hub on the saved address), and never closer than the least gap.
  {
    Facts facts = Silent();
    facts.looks = 9;
    facts.last_look_end_ms = facts.now_ms - 1000;
    const Plan change = Decide(Why::kNetworkChange, facts);
    Check(change.action == Action::kLookLater && change.wait_ms == kSettleMs && change.looks == 0, "a network change: settle 3 s, count starts over");
    facts.looks = change.looks;
    facts.now_ms += kSettleMs;
    facts.last_look_end_ms = facts.now_ms - 1000;
    const Plan after = Decide(Why::kTimer, facts);
    Check(after.action == Action::kLookLater && after.wait_ms == kMinGapMs - 1000, "but not within 5 s of the last look: " + std::to_string(after.wait_ms));
    facts.last_look_end_ms = facts.now_ms - 6000;
    Check(Decide(Why::kTimer, facts).action == Action::kLookNow, "after the gap it looks");
    facts.hub_answering = true;
    Check(Decide(Why::kTimer, facts).action == Action::kNothing, "unless the pull reached the Hub on the saved address meanwhile: then there is nothing to find");
  }
  // Sync now: begins again from the first step, at once, but a held button is no loop.
  {
    Facts facts = Silent();
    facts.looks = 5;
    facts.last_look_end_ms = facts.now_ms - 60'000;
    Plan plan = Decide(Why::kSyncNow, facts);
    Check(plan.action == Action::kLookNow && plan.looks == 0, "Sync now looks at once, whatever the back-off had reached");
    facts.last_look_end_ms = facts.now_ms - 500;
    plan = Decide(Why::kSyncNow, facts);
    Check(plan.action == Action::kLookLater && plan.wait_ms == kMinGapMs - 500, "but not within 5 s of the last look");
  }
}

void WhichNetwork() {
  Check(LocalNetwork(Connection::kWifi, true) && LocalNetwork(Connection::kEthernet, true) && LocalNetwork(Connection::kOther, true), "Wi-Fi, Ethernet, or a connection the system cannot name, with a private address");
  Check(!LocalNetwork(Connection::kNone, true), "offline is no local network");
  Check(!LocalNetwork(Connection::kWifi, false) && !LocalNetwork(Connection::kOther, false), "no private address of its own (a tailnet alone) is none either");
  Check(IsPrivateIpv4("192.168.0.10") && IsPrivateIpv4("10.0.0.1") && IsPrivateIpv4("172.16.5.5") && IsPrivateIpv4("172.31.255.255"), "private IPv4 addresses");
  Check(!IsPrivateIpv4("172.15.0.1") && !IsPrivateIpv4("172.32.0.1") && !IsPrivateIpv4("8.8.8.8") && !IsPrivateIpv4("127.0.0.1") && !IsPrivateIpv4("169.254.3.4") && !IsPrivateIpv4("100.101.12.4"),
        "public, loopback, link-local and tailnet addresses are no local route");
  Check(!IsPrivateIpv4("192.168.0") && !IsPrivateIpv4("192.168.0.1.5") && !IsPrivateIpv4("192.168.0.300") && !IsPrivateIpv4("fe80::1") && !IsPrivateIpv4("") && !IsPrivateIpv4("192.168.0.1x"), "and what is not an IPv4 literal");
}

void WhichServices() {
  const Identity mine = Mine();
  const std::string hint = mine.vault_hint, hub = mine.hub_device;
  Check(TxtMatches(Service("192.168.0.10", 59730, hint, hub).txt, mine), "a TXT record that names this vault and this Hub");
  Check(!TxtMatches(Service("192.168.0.10", 59730, "ffffffffffffffff", hub).txt, mine), "another vault's service is never connected to (the real Hub of someone else on the network)");
  Check(!TxtMatches(Service("192.168.0.10", 59730, hint, "OtherHub").txt, mine), "nor another Hub of this vault's hint");
  Check(!TxtMatches({}, mine) && !TxtMatches({{"v", "2"}}, mine) && !TxtMatches({{"vh", hint}}, mine) && !TxtMatches({{"h", hub}}, mine), "a record without the two words names nothing");
  {
    auto txt = Service("192.168.0.10", 59730, hint, hub).txt;
    txt["min"] = "3";
    txt["max"] = "4";
    Check(!TxtMatches(txt, mine), "a Hub that no longer speaks version 2");
    txt["min"] = "1";
    txt["max"] = "2";
    Check(TxtMatches(txt, mine), "one that does");
    txt["min"] = "x";
    Check(TxtMatches(txt, mine), "an unreadable bound is taken as the default");
  }
  Identity unknown = mine;
  unknown.vault_hint.clear();
  Check(!TxtMatches(Service("192.168.0.10", 59730, hint, hub).txt, unknown), "a Mac that does not know its own hint (not joined) matches nothing");
  unknown = mine;
  unknown.hub_device.clear();
  Check(!TxtMatches(Service("192.168.0.10", 59730, hint, hub).txt, unknown), "nor one that does not know its Hub");

  // Order: this Hub's services, usable addresses, not the saved route, each once, near ones first, then by address; at most four.
  std::vector<Candidate> found = {
      Service("10.1.1.5", 59730, hint, hub),         // another subnet
      Service("192.168.0.10", 59730, hint, hub),     // the new address of the Hub
      Service("192.168.0.3", 59730, hint, hub),      // the saved route: tried already, by every pull
      Service("192.168.0.10", 59730, hint, hub),     // the same service seen again on the same interface
      Service("192.168.0.11", 59730, "ffffffffffffffff", "Another"),  // another person's Hub
      Service("169.254.9.9", 59730, hint, hub),      // link-local
      Service("8.8.8.8", 59730, hint, hub),          // public
      Service("192.168.0.12", 0, hint, hub),         // no port
      Service("192.168.0.13", 59731, hint, hub),     // a second port at another address of this subnet
  };
  const std::vector<Candidate> order = Order(found, mine);
  Check(order.size() == 3, "three candidates are left: " + std::to_string(order.size()));
  if (order.size() == 3) {
    Check(order[0].host == "192.168.0.10" && order[1].host == "192.168.0.13" && order[2].host == "10.1.1.5", "the services on this Mac's own subnet first, by address, the others after");
  }
  {
    // The same address and port seen on two eligible interfaces (en0 7, en1 8) are two candidates: the probe is bound to its interface, so one that cannot carry the connection must not hide the other.
    Identity two = mine;
    two.interfaces = {7, 8};
    Candidate wifi = Service("192.168.0.10", 59730, hint, hub);
    wifi.interface_index = 8;
    const std::vector<Candidate> both = Order({wifi, Service("192.168.0.10", 59730, hint, hub)}, two);
    Check(both.size() == 2, "the same endpoint on two interfaces is tried on each: " + std::to_string(both.size()));
    if (both.size() == 2) Check(both[0].interface_index == 7 && both[1].interface_index == 8, "in interface order, whichever answered first");
    const size_t proved = FirstProved(both.size(), [&](size_t i) { return both[i].interface_index == 8; }).value_or(99);
    Check(proved == 1, "when the first interface cannot carry the connection, the second one is tried and wins");
  }
  {
    // Only a service seen and resolved on an eligible interface is a candidate: the same Hub's TXT and address through a tunnel (utun, index 9) or "local only" (every bit set) is not.
    Candidate tunnel = Service("192.168.0.10", 59730, hint, hub);
    tunnel.interface_index = 9;
    Candidate local_only = Service("192.168.0.10", 59731, hint, hub);
    local_only.interface_index = 0xFFFFFFFFu;
    Candidate unset = Service("192.168.0.10", 59732, hint, hub);
    unset.interface_index = 0;
    Check(Order({tunnel, local_only, unset}, mine).empty(), "a service seen on a tunnel, on 'local only' or on no interface is never probed");
    Check(Order({tunnel, Service("192.168.0.10", 59730, hint, hub)}, mine).size() == 1, "while the same service on en0 is");
    Identity none = mine;
    none.interfaces.clear();
    Check(Order({Service("192.168.0.10", 59730, hint, hub)}, none).empty(), "and a Mac that knows no eligible interface probes nothing");
  }
  Check(Order({Service("192.168.0.3", 59730, hint, hub)}, mine).empty(), "a Hub that is still where it was has nothing to adopt");
  Check(Order({Service("192.168.0.3", 59731, hint, hub)}, mine).size() == 1, "the same address on another port is a different route (the Hub restarted on a new port)");
  std::vector<Candidate> many;
  for (int i = 20; i < 40; ++i) many.push_back(Service("192.168.0." + std::to_string(i), 59730, hint, hub));
  Check(Order(many, mine).size() == kCandidateLimit, "at most four are tried");
  std::vector<Candidate> reversed(found.rbegin(), found.rend());
  const auto first = Order(found, mine), second = Order(reversed, mine);
  bool same = first.size() == second.size();
  for (size_t i = 0; same && i < first.size(); ++i) same = first[i].host == second[i].host && first[i].port == second[i].port;
  Check(same, "whichever answered first, the order is the same");
}

void WhichWins() {
  int proved_calls = 0;
  const auto none = FirstProved(4, [&](size_t) { ++proved_calls; return false; });
  Check(!none && proved_calls == 4, "no candidate proved: nothing wins, all four were tried");
  proved_calls = 0;
  const auto second = FirstProved(4, [&](size_t i) { ++proved_calls; return i == 1 || i == 3; });
  Check(second && *second == 1 && proved_calls == 2, "the first that proved wins and the rest are never connected to");
  Check(!FirstProved(0, [](size_t) { return true; }), "no candidates, no winner");
  const Adopted adopted = AfterAdopting(Mine(), "192.168.0.10", 59730);
  Check(adopted.changed_route && adopted.pull_now && adopted.looks == 0, "a Hub that answered at a new address: the route changed, pull at once, count starts over");
  Check(!AfterAdopting(Mine(), "192.168.0.3", 59730).changed_route, "(the same address is no change)");
  Check(adopted.answering && !adopted.plan_next_look, "and it is answering: no further look is planned while that pull runs");
}

void WhichInterfaces() {
  Check(EligibleInterface("en0", InterfaceKind::kWifi) && EligibleInterface("en7", InterfaceKind::kEthernet), "Wi-Fi and Ethernet are eligible");
  Check(EligibleInterface("en5", InterfaceKind::kUnknown) && EligibleInterface("en12", InterfaceKind::kUnknown), "a physical port the system could not classify counts when it is named en<number>");
  Check(!EligibleInterface("en", InterfaceKind::kUnknown) && !EligibleInterface("enx", InterfaceKind::kUnknown) && !EligibleInterface("en0.1", InterfaceKind::kUnknown), "and only then");
  Check(!EligibleInterface("utun3", InterfaceKind::kWifi) && !EligibleInterface("utun0", InterfaceKind::kUnknown) && !EligibleInterface("utun4", InterfaceKind::kOther), "a tunnel (every VPN and Tailscale) is never eligible, whatever type it claims");
  Check(!EligibleInterface("ipsec0", InterfaceKind::kEthernet) && !EligibleInterface("ppp0", InterfaceKind::kEthernet) && !EligibleInterface("tailscale0", InterfaceKind::kEthernet) && !EligibleInterface("wg0", InterfaceKind::kEthernet),
        "nor the older VPN kinds, nor WireGuard");
  Check(!EligibleInterface("bridge100", InterfaceKind::kEthernet) && !EligibleInterface("vmnet8", InterfaceKind::kUnknown) && !EligibleInterface("awdl0", InterfaceKind::kWifi) && !EligibleInterface("llw0", InterfaceKind::kWifi) &&
        !EligibleInterface("lo0", InterfaceKind::kUnknown) && !EligibleInterface("", InterfaceKind::kWifi), "nor a virtual bridge, AirDrop's, the loopback or no name");
  Check(!EligibleInterface("pdp_ip0", InterfaceKind::kOther) && !EligibleInterface("en0", InterfaceKind::kOther), "and what the system says is neither is not");
  // This Mac's own addresses: a good read is kept for a minute, and a failed read leaves nothing behind.
  Check(AddressesFresh(true, 1000, 1000) && AddressesFresh(true, 1000, 60'999) && !AddressesFresh(true, 1000, 61'000), "a read is trusted for a minute");
  Check(!AddressesFresh(false, 1000, 1001), "a failed read is no answer, however recent");
  Check(!AddressesFresh(true, 5000, 1000), "nor one from the future");
}

void WhichLookIsCurrent() {
  LookGate gate;
  Check(!gate.Wanted(0), "nothing is wanted before a look begins");
  const uint64_t first = gate.Begin();
  const auto guard_first = gate.Guard(first);
  Check(gate.Wanted(first) && guard_first({}), "the look that began is wanted, by the controller and by its worker");
  gate.Cancel();
  Check(!gate.Wanted(first) && !guard_first({}), "a network change or a pull that reached the Hub ends it, and its worker's commit is not wanted");
  const uint64_t second = gate.Begin();
  Check(second != first && gate.Wanted(second) && !gate.Wanted(first) && !guard_first({}), "a later look does not revive the earlier one");
  const auto guard_second = gate.Guard(second);
  const uint64_t third = gate.Begin();
  Check(!guard_second({}) && gate.Guard(third)({}), "beginning another look makes the previous one obsolete as well");
  const auto orphan = [] { LookGate other; return other.Guard(other.Begin()); }();
  Check(orphan({}), "(a worker's copy outlives the gate that made it)");
  Check(!LookGate().Guard(0)({}) && !LookGate().Guard(1)({}), "no look, no commit");
}

// Both orders in which a worker's adoption and the pull that follows a look can meet. The worker's last step commits (saves the route) only when its look is still wanted, and asking and saving are one
// step as far as a cancellation is concerned.
void BothOrderings() {
  {
    // The adoption lands first, then the pull it asked for: the route is committed, no extra look is planned, the pull's answer changes nothing.
    LookGate gate;
    const uint64_t look = gate.Begin();
    int saved = 0;
    const bool committed = gate.Guard(look)([&] { ++saved; });          // the worker's commit
    const Adopted after = AfterAdopting(Mine(), "192.168.0.10", 59730);  // the controller: a Hub found
    gate.Cancel();
    gate.Cancel();                                                       // the pull that reached the Hub (nothing left to cancel)
    Check(committed && saved == 1 && after.answering && !after.plan_next_look, "adoption first, then the pull: the route is saved and no further look is planned");
  }
  {
    // The Hub answered on the saved address while the look was proving a candidate: the look is cancelled, so the worker, which only now gets to its commit, commits nothing.
    LookGate gate;
    const uint64_t look = gate.Begin();
    const auto guard = gate.Guard(look);
    gate.Cancel();                    // the pull that reached the Hub
    int saved = 0;
    Check(!guard({}) && !guard([&] { ++saved; }) && saved == 0, "the pull first, then the worker: a cancelled look commits no route");
  }
  {
    // A network change cancels the look in the same way, and the next look is a new one.
    LookGate gate;
    const uint64_t old = gate.Begin();
    const auto guard_old = gate.Guard(old);
    gate.Cancel();
    const uint64_t fresh = gate.Begin();
    int saved = 0;
    Check(!guard_old([&] { ++saved; }) && gate.Guard(fresh)([&] { ++saved; }) && saved == 1 && old != fresh && !gate.Wanted(old), "a network change: the old look is dead, the new one commits");
  }
}

// The cancellation cannot land between "still wanted" and the save. (1) A cancel that arrives while the commit is being made waits for it: the route is saved and the cancel comes after, never in the
// middle. (2) However the two threads interleave, no commit begins after a Cancel has returned.
void CancellationDoesNotRaceTheCommit() {
  {
    LookGate gate;
    const uint64_t look = gate.Begin();
    const auto guard = gate.Guard(look);
    std::atomic<bool> in_commit{false}, release{false}, cancel_returned{false}, saved_before_cancel_returned{false};
    std::thread worker([&] {
      guard([&] {
        in_commit = true;
        while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        saved_before_cancel_returned = !cancel_returned;
      });
    });
    while (!in_commit) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::thread canceller([&] {
      gate.Cancel();
      cancel_returned = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    Check(!cancel_returned, "a cancel that arrives while the route is being saved waits for the save");
    release = true;
    worker.join();
    canceller.join();
    Check(saved_before_cancel_returned && cancel_returned && !gate.Wanted(look), "ordering 1: the commit finished (the route is saved), then the cancel took effect");
  }
  {
    LookGate gate;
    const uint64_t look = gate.Begin();
    gate.Cancel();
    int saved = 0;
    Check(!gate.Guard(look)([&] { ++saved; }) && saved == 0, "ordering 2: the cancel came first, so the commit never runs");
  }
  int committed_after_cancel = 0, commits = 0, refused = 0;
  for (int round = 0; round < 400; ++round) {
    LookGate gate;
    const uint64_t look = gate.Begin();
    const auto guard = gate.Guard(look);
    std::atomic<bool> cancel_returned{false}, go{false};
    std::atomic<int> late{0}, ran{0}, no{0};
    std::thread worker([&] {
      while (!go) {
      }
      if (!guard([&] { ran = 1; if (cancel_returned) late = 1; })) no = 1;
    });
    std::thread canceller([&] {
      while (!go) {
      }
      gate.Cancel();
      cancel_returned = true;
    });
    go = true;
    worker.join();
    canceller.join();
    committed_after_cancel += late;
    commits += ran;
    refused += no;
  }
  Check(committed_after_cancel == 0 && commits + refused == 400, "however the threads interleave, no commit begins after a cancel has returned (" + std::to_string(commits) + " saved, " + std::to_string(refused) + " refused of 400)");
}

void WhenPermissionIsDenied() {
  Facts denied = Silent();
  denied.permission_denied = true;
  Check(Decide(Why::kPullFailed, denied).action == Action::kNothing && Decide(Why::kTimer, denied).action == Action::kNothing && Decide(Why::kNetworkChange, denied).action == Action::kNothing,
        "Local Network denied: no search repeats by itself (not after a failed pull, not on the timer, not on a network change)");
  Check(Decide(Why::kSyncNow, denied).action == Action::kLookNow, "only the person's Sync now tries again");
  denied.permission_denied = false;
  Check(Decide(Why::kPullFailed, denied).action == Action::kLookNow, "and once it is allowed the Mac looks as before");
}

// Sync now pressed within kMinGapMs of the last look waits out the gap; the retry that follows is still the person's Sync now, so Local Network being denied does not suppress it (the timer's own retries are
// suppressed, as before).
void TheRetryKeepsItsReason() {
  Facts denied = Silent();
  denied.permission_denied = true;
  denied.looks = 1;
  denied.last_look_end_ms = denied.now_ms - 1000;  // a look ended a second ago
  const Plan pressed = Decide(Why::kSyncNow, denied);
  Check(pressed.action == Action::kLookLater && pressed.wait_ms > 0 && pressed.wait_ms <= kMinGapMs && pressed.then == Why::kSyncNow, "Sync now within the gap waits, and remembers that it was pressed");
  Facts later = denied;
  later.now_ms += pressed.wait_ms;
  Check(Decide(pressed.then, later).action == Action::kLookNow, "when the wait is over the retry runs although Local Network was denied");
  Check(Decide(Why::kTimer, later).action == Action::kNothing, "(the same moment as a plain timer retry: suppressed)");
  Facts open = Silent();
  open.looks = 1;
  open.last_look_end_ms = open.now_ms - 1000;
  const Plan other = Decide(Why::kPullFailed, open);
  Check(other.action == Action::kLookLater && other.then == Why::kTimer, "a failed pull's wait is an ordinary timer retry");
  Check(Decide(Why::kNetworkChange, open).then == Why::kTimer, "so is a network change's");
}

void TheWords() {
  Check(StatusLine(true) == "Finding your Hub on this network…", "one short line while it looks");
  Check(StatusLine(false).empty(), "and none otherwise");
  Check(MaybeMoved("SYNC_FAILED") && MaybeMoved("NO_ANSWER") && MaybeMoved("") && MaybeMoved("HUB_UNREADABLE_TREE"), "a pull that did not reach the Hub may mean it moved");
  Check(!MaybeMoved("DEVICE_REVOKED") && !MaybeMoved("STORE_UNAVAILABLE") && !MaybeMoved("EXISTING_HOST") && !MaybeMoved("RELATIONSHIP_MISMATCH") && !MaybeMoved("NOT_READY"), "what is wrong on this Mac, or says it was removed, is no moved Hub");
}

}  // namespace

int main() {
  BackoffSchedule();
  WhenToLook();
  WhichNetwork();
  WhichInterfaces();
  WhichLookIsCurrent();
  BothOrderings();
  CancellationDoesNotRaceTheCommit();
  WhenPermissionIsDenied();
  TheRetryKeepsItsReason();
  WhichServices();
  WhichWins();
  TheWords();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
