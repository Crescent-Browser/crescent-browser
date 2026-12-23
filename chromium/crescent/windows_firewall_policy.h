// Copyright 2026 Crescent Authors. MIT License.
// Whether Windows Firewall lets other devices reach the Hub, from what was read of it (windows_firewall.h). Pure, so that it can be checked with answers a test makes up
// (windows_firewall_smoke). The browser only reads and says: it adds no rule and asks for no elevation.
#ifndef CRESCENT_WINDOWS_FIREWALL_POLICY_H_
#define CRESCENT_WINDOWS_FIREWALL_POLICY_H_

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

namespace crescent::firewall {

// Windows's profile bits (NET_FW_PROFILE_TYPE2) and protocol numbers (NET_FW_IP_PROTOCOL).
inline constexpr int kDomain = 1, kPrivate = 2, kPublic = 4, kAllProfiles = 0x7fffffff;
inline constexpr int kTcp = 6, kAnyProtocol = 256;

struct Profile {
  int bit = kPrivate;
  bool enabled = true;                  // false also where another firewall has taken Windows's place
  bool block_all_inbound = false;       // "Block all incoming connections": no rule counts
  bool allows_by_default = false;       // inbound traffic no rule speaks of
};

// An enabled rule about inbound traffic.
struct Rule {
  bool block = false;
  int protocol = kAnyProtocol;
  int profiles = kAllProfiles;
  bool names_program = false;  // it is about one program
  bool this_program = false;   // and that program is this one
  std::string ports;           // the local ports: "" or "*" for any, else "80,443,5000-5010"
  // It holds only for some addresses, ports of the other end, interfaces or users: whether it holds here is not judged. When it would change the answer, the answer is
  // "cannot be told".
  bool narrowed = false;
  // Narrowed to some remote addresses, and to no user or computer in particular (a Store app's rule is narrowed to its user).
  bool some_addresses = false;
  // It is about a service, or a Store app and no program of ours: it can never be about this browser, and is not looked at.
  bool elsewhere = false;
};

struct Facts {
  std::vector<Profile> networks;  // the profile of each network other devices would reach the Hub on
  std::vector<Rule> rules;
};

enum class Verdict {
  kUnknown,        // nothing could be told
  kAllowed,
  kBlocked,        // a rule (or "block all incoming connections") refuses it
  kNoRule,         // nothing lets it in
  kPublicNetwork,  // refused, or not let in, on a network Windows treats as Public, and on no other
};

// Whether `ports`, a rule's local ports, covers `port`.
inline bool PortsCover(std::string_view ports, int port) {
  if (ports.empty() || ports == "*") return true;
  while (!ports.empty()) {
    const size_t comma = ports.find(',');
    std::string_view part = ports.substr(0, comma);
    ports = comma == std::string_view::npos ? std::string_view() : ports.substr(comma + 1);
    int first = -1, last = -1, value = 0;
    bool digits = false, bad = false;
    for (const char c : part) {
      if (c >= '0' && c <= '9') {
        value = value > 65535 ? value : value * 10 + (c - '0');
        digits = true;
      } else if (c == '-' && digits && first < 0) {
        first = value;
        value = 0;
        digits = false;
      } else if (c != ' ') {
        bad = true;  // (a keyword such as "RPC")
      }
    }
    if (bad || !digits) continue;
    last = value;
    if (first < 0) first = value;
    if (port >= first && port <= last) return true;
  }
  return false;
}

// One network. A rule that blocks wins over one that allows, as in Windows. kUnknown when a narrowed rule would change what the others say.
inline Verdict JudgeNetwork(const Profile& network, const std::vector<Rule>& rules, int port) {
  if (!network.enabled) return Verdict::kAllowed;
  if (network.block_all_inbound) return Verdict::kBlocked;
  bool allowed = false;  // (the rules that block are all looked at, so the answer comes after the last one)
  bool may_block = false, may_allow = false;  // narrowed rules that would count if they hold here
  for (const Rule& rule : rules) {
    if (rule.elsewhere || !(rule.profiles & network.bit) || (rule.protocol != kTcp && rule.protocol != kAnyProtocol)) continue;
    if (rule.names_program && !rule.this_program) continue;
    if (!PortsCover(rule.ports, port)) continue;
    if (rule.block) {
      if (!rule.narrowed) return Verdict::kBlocked;
      may_block = true;
      continue;
    }
    // A rule for no program in particular counts when it names the port: an open rule of another kind may carry limits that are not read here. One for some remote
    // addresses may hold for the device that asks, so "no rule" cannot be said beside it, though it names neither.
    if (rule.names_program || (!rule.ports.empty() && rule.ports != "*")) (rule.narrowed ? may_allow : allowed) = true;
    else if (rule.some_addresses) may_allow = true;
  }
  if (allowed || network.allows_by_default) return may_block ? Verdict::kUnknown : Verdict::kAllowed;
  return may_allow ? Verdict::kUnknown : Verdict::kNoRule;
}

// Every network the Hub is reached on. A refusal on a Public network alone is said as that: what the person can do about it is another thing. A network that is surely
// shut is said even when another cannot be told.
inline Verdict Judge(const Facts& facts, int port) {
  if (facts.networks.empty()) return Verdict::kUnknown;
  bool blocked = false, no_rule = false, public_only = true, blocked_all = false, unknown = false;
  for (const Profile& network : facts.networks) {
    const Verdict verdict = JudgeNetwork(network, facts.rules, port);
    if (verdict == Verdict::kAllowed) continue;
    if (verdict == Verdict::kUnknown) {
      unknown = true;
      continue;
    }
    blocked = blocked || verdict == Verdict::kBlocked;
    no_rule = no_rule || verdict == Verdict::kNoRule;
    public_only = public_only && network.bit == kPublic;
    blocked_all = blocked_all || (network.enabled && network.block_all_inbound);
  }
  if (!blocked && !no_rule) return unknown ? Verdict::kUnknown : Verdict::kAllowed;
  if (public_only && !blocked_all) return Verdict::kPublicNetwork;
  return blocked ? Verdict::kBlocked : Verdict::kNoRule;
}

// Which reading of the firewall an answer belongs to. A reading takes a while, and the Hub may have restarted on another port, or the computer moved to another network,
// before it answers: only the answer to the latest question about the present state is taken.
class CheckGate {
 public:
  uint64_t Begin() { return ++current_; }  // a reading is asked for: its number
  void Changed() { ++current_; }           // the Hub or the network changed: no reading under way counts
  bool Current(uint64_t number) const { return number == current_; }

 private:
  uint64_t current_ = 0;
};

// The line Settings shows beside the Hub; "" when there is nothing to say.
inline std::u16string Line(Verdict verdict) {
  switch (verdict) {
    case Verdict::kBlocked:
      return u"Windows Firewall is blocking other devices from reaching this Hub.";
    case Verdict::kNoRule:
      return u"Windows Firewall has no rule that lets other devices reach this Hub.";
    case Verdict::kPublicNetwork:
      return u"Windows treats this network as Public, and Windows Firewall doesn’t let other devices reach this Hub on Public networks.";
    case Verdict::kUnknown:
    case Verdict::kAllowed:
      break;
  }
  return std::u16string();
}

}  // namespace crescent::firewall

#endif  // CRESCENT_WINDOWS_FIREWALL_POLICY_H_
