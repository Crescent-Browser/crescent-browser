// Copyright 2026 Crescent Authors. MIT License.
// A joined Mac finds its Hub again on the local network by itself (issue #377; the rules are hub_rediscovery_policy.h). The Hub's address on the home network changes (a cable pulled and the Hub Mac
// moves to Wi-Fi, a new lease, a router that restarted): the route saved at pairing then answers nothing. The Hub keeps advertising `_crescent-hub._tcp` on Bonjour, so when a pull does not reach it,
// when the network changes and when the person presses Sync now, this Mac browses for it, and keeps an address only when it PROVES to be this account's own Hub (DesktopSyncJoin::AdoptRoute: hello
// names the pinned Hub key, and the Hub signs an answer to this Mac's request). Another person's Hub on the network, and a Hub of another account on it, are never adopted; a service that copies the
// TXT record is stopped by the signature. On success the address is the route, it is saved (the next launch starts from it), Settings shows it and a pull runs at once.
// It looks at once, then after 30 s, 2 min and every 5 min while the Hub stays silent, only with a local network, and stops when a pull reaches the Hub. UI thread only.
// The proof is made before anything of this Mac is told to an address (DesktopReplica::AdoptRoute: an anonymous challenge the Hub signs together with the addresses it listens on), the look stays on the
// interfaces of this Mac's own Wi-Fi and Ethernet in `local.`, a network change ends the look under way and everything it started, and a refusal by the system (Local Network denied) is a state of its own.
#ifndef CRESCENT_HUB_REDISCOVERY_H_
#define CRESCENT_HUB_REDISCOVERY_H_

#include <memory>
#include <set>
#include <string>
#include <vector>

#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/timer/timer.h"
#include "crescent/hub_rediscovery_policy.h"
#include "crescent/sync_bonjour.h"
#include "net/base/network_change_notifier.h"

namespace crescent {

// This Mac's own local network, as one read of its interfaces found it. `ok` false: the system could not list them (not an empty network).
struct OwnNetwork {
  bool ok = false;
  std::vector<std::string> addresses;  // private IPv4 addresses on Wi-Fi or Ethernet
  std::set<uint32_t> interfaces;       // those interfaces' indices
};
// This Mac's own private IPv4 addresses on Wi-Fi or Ethernet, and those interfaces' indices (what Bonjour is held to). GetNetworkList may block: a worker reads it. A failed read says so (ok false): that is
// not an empty network. A tunnel, VPN or virtual interface is never one of them, whatever type the system gives it, and neither is an interface of unknown type that is not a physical port.
OwnNetwork ReadOwnNetwork();

class HubRediscovery {
 public:
  static HubRediscovery* Get();

  // The outcome of a pull of the Hub (MacSync): reached it, or did not, with the sync core's code.
  void PullDone(bool reached, const std::string& error);
  // This Mac's connection changed (Wi-Fi to Ethernet, another network, a new address).
  void NetworkChanged();
  // The person pressed Sync now.
  void SyncNowAsked();
  // The pairing closed (sign-out, removed, forgotten, switched): everything starts over for the next one.
  void PairingClosed();
  bool looking() const { return looking_; }

 private:
  friend class base::NoDestructor<HubRediscovery>;
  HubRediscovery();
  ~HubRediscovery();

  rediscovery::Facts CurrentFacts() const;
  void Consider(rediscovery::Why why);
  void StartLook();
  void OnNetwork(uint64_t look, OwnNetwork own);
  void OnBrowsed(uint64_t look, std::vector<std::string> own_addresses, std::set<uint32_t> interfaces, SyncBonjourBrowser::Outcome outcome);
  // Ends the look under way and everything it started (the browse, the probe on a worker: its commit asks the gate).
  void CancelLook();
  void SetPermissionDenied(bool denied);
  void VerifyNext(uint64_t look);
  void OnVerified(uint64_t look, std::string code);
  void EndLook(bool found);
  void SetLooking(bool on);
  static int64_t NowMs();

  bool answering_ = false;          // the last pull reached the Hub
  bool looking_ = false;            // a look (the browse or the checks that follow) is under way
  bool addresses_known_ = false;    // `has_private_ipv4_` is from a good read of this Mac's interfaces, taken at `addresses_read_ms_` (a failed read leaves nothing)
  int64_t addresses_read_ms_ = 0;
  bool has_private_ipv4_ = false;
  bool permission_denied_ = false;  // the system refused the browse: Local Network access is denied (only Sync now tries again)
  int looks_ = 0;                   // looks that found nothing since the Hub last answered
  int64_t last_look_end_ms_ = -1;
  rediscovery::LookGate gate_;      // the look under way (answers of an earlier one, of a closed pairing or of another network are dropped by it, and a worker's commit asks it)
  int busy_retries_ = 0;
  rediscovery::Identity identity_;
  std::vector<rediscovery::Candidate> order_;
  size_t next_ = 0;
  std::unique_ptr<SyncBonjourBrowser> browser_;
  base::OneShotTimer timer_;
  base::WeakPtrFactory<HubRediscovery> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_HUB_REDISCOVERY_H_
