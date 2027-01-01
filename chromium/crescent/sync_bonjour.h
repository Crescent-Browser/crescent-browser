// Copyright 2026 Crescent Authors. MIT License.
// The Hub's Bonjour advertisement (SPEC 10.4, issue #68): the service `_crescent-hub._tcp` with the TXT record the core describes (BonjourTxt in transport.h), registered with the
// system's mDNS responder, so a paired phone can find this machine when its address changes. It carries no vault id: the TXT holds a hint only a paired device can check.
// macOS (dns_sd, sync_bonjour.cc) and Windows (windns.h, sync_bonjour_win.cc); on other systems Start returns false and the pairing code's IP routes are what a phone has.
#ifndef CRESCENT_SYNC_BONJOUR_H_
#define CRESCENT_SYNC_BONJOUR_H_

#include <stdint.h>

#include <atomic>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/raw_ptr_exclusion.h"
#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/synchronization/lock.h"
#include "base/time/time.h"

namespace crescent {

class SyncBonjour {
 public:
  using Txt = std::vector<std::pair<std::string, std::string>>;

  SyncBonjour();
  SyncBonjour(const SyncBonjour&) = delete;
  SyncBonjour& operator=(const SyncBonjour&) = delete;
  ~SyncBonjour();

  // Asks the responder to advertise `name` on `port` with `txt`. True when the responder accepted the request (it confirms, or refuses, a moment later: registered(), error()).
  // False for an empty name, a port outside 1-65535, a TXT entry longer than 255 bytes or with an empty key, a second Start, and on systems with no responder here.
  bool Start(const std::string& name, int port, const Txt& txt);
  // Withdraws the service and waits for the responder's callbacks to finish. Safe to call twice; Start may be called again.
  void Stop();
  // Asks again for an advertisement the responder refused, never took or took back: the same name, port and TXT as the last Start. True when a new request was made. False
  // for one that is registered or still waited for, and after Stop. The status() object is then a new one.
  bool Retry();

  bool running() const { return ref_ != nullptr; }
  bool registered() const;                // the responder confirmed: the service is on the network
  std::string registered_name() const;    // the name it was registered under: the responder changes it when another device has it
  int error() const;                      // 0, or the responder's error code after a refusal (also when Start was refused: then running() is false)

  // What the responder reports, shared with its callback and safe to read from any thread, also after Stop (then registered() is false). A service hands it to whatever
  // decides whether to offer a bonjour route, so that decision follows the responder (a refusal that comes later, a responder that went away) and not only the request.
  class Status : public base::RefCountedThreadSafe<Status> {
   public:
    Status();
    bool registered() const { return registered_; }
    int error() const { return error_; }
    std::string name() const;
    // The responder had it and reports it gone, with no error (not one whose first answer is still to come: that one is waited for).
    bool withdrawn() const { return withdrawn_; }
    // The responder says the service came onto the network (`added`) or left it.
    void Reported(bool added) {
      registered_ = added;
      withdrawn_ = !added;
    }

   private:
    friend class base::RefCountedThreadSafe<Status>;
    friend class SyncBonjour;
    friend struct Callbacks;
    ~Status();
    std::atomic<bool> registered_{false};
    std::atomic<bool> withdrawn_{false};
    std::atomic<int> error_{0};
    mutable base::Lock lock_;
    std::string name_;
  };
  scoped_refptr<Status> status() const { return shared_; }

 private:
  struct Native;
  struct Callbacks;

  scoped_refptr<Status> shared_;
  std::unique_ptr<Native> native_;
  std::string wanted_name_;  // what the last Start asked for; empty after Stop
  int wanted_port_ = 0;
  Txt wanted_txt_;
  RAW_PTR_EXCLUSION const void* ref_ = nullptr;      // the DNSServiceRef; null when not running
  RAW_PTR_EXCLUSION void* context_ = nullptr;        // what the responder's callback is given: a reference to Shared
};

// The other side (issue #377): a joined Mac looks for its Hub on the local network when the address it saved stops answering. Browses `_crescent-hub._tcp` in `local.` (never a wide-area or other search
// domain) for a short window, only on the interfaces it is given (Wi-Fi and Ethernet of this Mac: not a tunnel, a VPN or a virtual bridge), resolves what it finds (service, host name, IPv4 addresses on
// that same interface) and hands the lot back on the sequence that asked. It proves nothing: a service is a name and an address anyone on the network can offer, and the caller decides whether it is the Hub
// it wants (crescent/hub_rediscovery_policy.h, DesktopReplica::AdoptRoute). macOS and Windows; elsewhere Start returns false.
class SyncBonjourBrowser {
 public:
  struct Service {
    std::string name;                         // the Bonjour service name
    std::string host;                         // one IPv4 address of it, as text
    int port = 0;
    uint32_t interface_index = 0;             // the interface (if_nametoindex) it was seen and resolved on: always one of those the look was given
    std::map<std::string, std::string> txt;   // its TXT record
  };
  struct Outcome {
    std::vector<Service> services;            // every service that resolved to an IPv4 address, one entry per address
    // The system refused the look: Local Network access is denied to this app (macOS: System Settings > Privacy & Security > Local Network; kDNSServiceErr_NoAuth, _PolicyDenied, _NotPermitted).
    bool permission_denied = false;
  };
  using Done = base::OnceCallback<void(Outcome)>;

  SyncBonjourBrowser();
  SyncBonjourBrowser(const SyncBonjourBrowser&) = delete;
  SyncBonjourBrowser& operator=(const SyncBonjourBrowser&) = delete;
  ~SyncBonjourBrowser();

  // Starts a look that ends after `window` and then runs `done` (once, on the sequence this was called on, never after Stop or the destructor). One browse is made for each of `interfaces` (interface
  // indices; BrowseInterfaces drops the values that are not a real interface), asked on that interface and no other, so nothing is sent out of an interface that was not named (an excluded VPN,
  // bridge or AirDrop link); only what is seen on one of them is kept. An empty set browses nothing and is refused. False, and `done` never runs, when a look is already under way, the window is not positive, there is no interface, the responder
  // refuses (permission_denied() says whether that was the person's choice), or on a system without dns_sd.
  bool Start(base::TimeDelta window, std::set<uint32_t> interfaces, Done done);
  // Ends a look under way and waits for the responder's callbacks to finish; `done` does not run. Safe to call twice.
  void Stop();
  bool running() const { return running_; }
  // After a Start that returned false: the responder refused because Local Network access is denied.
  bool permission_denied() const { return permission_denied_; }

 private:
  struct Native;
  void Deliver(uint64_t look, Outcome outcome);

  std::unique_ptr<Native> native_;
  Done done_;
  bool running_ = false;
  bool permission_denied_ = false;
  [[maybe_unused]] uint64_t look_ = 0;  // (only the macOS browser has looks to number)
  base::WeakPtrFactory<SyncBonjourBrowser> weak_{this};
};

// The interface indices a look browses, one browse for each: only real interfaces. 0 is "any interface" to dns_sd and the values at the top of the range are its special ones (local only, P2P, unicast,
// Bluetooth LE): none of them is a Wi-Fi or Ethernet port, and one of them in the set would send the questions out of interfaces the caller never named. By value, so that the rule can be checked without the SDK.
inline std::vector<uint32_t> BrowseInterfaces(const std::set<uint32_t>& interfaces) {
  std::vector<uint32_t> kept;
  for (const uint32_t index : interfaces) {
    if (index != 0 && index < 0xFFFFFF00u) kept.push_back(index);
  }
  return kept;
}

// dns_sd's refusals that mean "Local Network access is denied" (kDNSServiceErr_NoAuth, _PolicyDenied, _NotPermitted), by value so that the rule can be checked without the SDK.
constexpr bool IsLocalNetworkDenied(int dns_sd_error) { return dns_sd_error == -65555 || dns_sd_error == -65570 || dns_sd_error == -65571; }

}  // namespace crescent

#endif  // CRESCENT_SYNC_BONJOUR_H_
