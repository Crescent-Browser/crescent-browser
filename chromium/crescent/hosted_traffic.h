// Copyright 2026 Crescent Authors. MIT License.
// The traffic annotation of every request to a sync service (cloud_endpoints.h: kHostedSyncAnnotationId, which request_policy.cc pins to the sync origins):
// the replica's requests (sync_replica_service.cc) and, on Windows, the watch socket (hosted_watch_socket_win.cc).
#ifndef CRESCENT_HOSTED_TRAFFIC_H_
#define CRESCENT_HOSTED_TRAFFIC_H_

#include "net/traffic_annotation/network_traffic_annotation.h"

namespace crescent {

inline constexpr auto kHostedTraffic = net::DefineNetworkTrafficAnnotation(
    "crescent_hosted_sync",
    R"(
      semantics {
        sender: "Crescent Cloud sync"
        description: "Exchanges device-signed membership records and encrypted browsing state."
        trigger: "The user enables Crescent Cloud and connects this device to their encrypted vault."
        data: "Encrypted Spaces, folders, pins and tabs, plus device signatures and vault metadata."
        destination: OTHER
        destination_other: "The Crescent Cloud sync service."
      }
      policy {
        cookies_allowed: NO
        setting: "Enable Crescent Cloud in Crescent account sync settings."
        policy_exception_justification: "No enterprise policy is implemented."
      })");

}  // namespace crescent

#endif  // CRESCENT_HOSTED_TRAFFIC_H_
