// Copyright 2026 Crescent Authors. MIT License.
// Where the Hub's device key is kept in its device store (a space of its own, sealed by OSCrypt), and which spaces of that store are sealed. The Hub service (sync_hub_service.cc) opens its
// vault with these, and the code that moves a Hub between two computers (sync_replica_service.cc: StageHub, StageReplicaFromHub; docs/design/hub-switch.md) writes and reads the same
// rows, so the three agree by construction.
#ifndef CRESCENT_SYNC_HUB_KEYS_H_
#define CRESCENT_SYNC_HUB_KEYS_H_

#include <iterator>
#include <string>
#include <vector>

#include <native/core/sync/core.h>

namespace crescent {

inline constexpr char kHubKeySpace[] = "host.key";  // the device's private key, sealed, in the device store
inline constexpr char kHubKeyName[] = "device";

// The core's spaces that hold secrets (sync::kSecretSpaces) and the device key's own.
inline std::vector<std::string> HubSealedSpaces() {
  std::vector<std::string> spaces(std::begin(sync::kSecretSpaces), std::end(sync::kSecretSpaces));
  spaces.push_back(kHubKeySpace);
  return spaces;
}

}  // namespace crescent

#endif  // CRESCENT_SYNC_HUB_KEYS_H_
