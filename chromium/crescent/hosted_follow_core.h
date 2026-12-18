// Copyright 2026 Crescent Authors. MIT License.
// What following a moved library reads and does through the sync core (hosted_follow.h). The core refuses by throwing, so this is built with exceptions, and the browser's own files,
// which are not, hand it text and get plain values back. Nothing here throws.
#ifndef CRESCENT_HOSTED_FOLLOW_CORE_H_
#define CRESCENT_HOSTED_FOLLOW_CORE_H_

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/memory/scoped_refptr.h"
#include "crescent/hosted_follow_policy.h"

namespace crescent {

class HostedNetwork;
class SyncReplicaService;

namespace follow_core {

// One page of the accounts service's handover receipts, as it answered.
struct Page {
  int status = 0;
  std::string body;
};
struct Receipts {
  Receipts();
  Receipts(const Receipts&);
  Receipts& operator=(const Receipts&);
  ~Receipts();
  std::optional<int64_t> missing;  // the page still to ask for, by its `after`
  hosted_follow::Receipts state = hosted_follow::Receipts::kLater;
  std::string list;    // kHave: every receipt, oldest first, as JSON
  std::string key;     // kHave: the key of the computer or service the last one names (base64)
  std::string device;  // kHave: and that key's device id
};
// What sync::HostingReceipts makes of the pages so far.
Receipts ReadReceipts(const std::map<int64_t, Page>& pages);

struct Pairing {
  Pairing();
  Pairing(const Pairing&);
  Pairing& operator=(const Pairing&);
  ~Pairing();
  bool ok = false;
  bool removed = false;
  std::string vault, hint;  // what the Hub's Bonjour record and pairing code say for this library
  std::string computer;     // what the replica calls `device`, "" when it has not heard
  std::string vpn_host;     // the VPN address this Mac verified, if any
  int vpn_port = 0;
};
// What the open replica says, on its own sequence.
Pairing ReadPairing(SyncReplicaService* service, const std::string& device);

// The addresses a pairing code lists, when it is the code of the computer with `key` for `vault`; none otherwise. Nothing is paired.
std::vector<hosted_follow::Address> CodeRoutes(const std::string& code, const std::string& key, const std::string& vault);

// DesktopReplica::FollowHosting with the receipts, asking the new place for a longer chain first when that is needed (ChainAt). On the replica's sequence.
hosted_follow::Answer Follow(SyncReplicaService* service, const std::string& receipts, const std::optional<hosted_follow::Address>& address, bool to_cloud,
                             scoped_refptr<HostedNetwork> network, std::shared_ptr<std::atomic<bool>> cancelled);

}  // namespace follow_core
}  // namespace crescent

#endif  // CRESCENT_HOSTED_FOLLOW_CORE_H_
