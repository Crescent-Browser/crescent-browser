// Copyright 2026 Crescent Authors. MIT License.
// The traffic annotation of every request to a sync service (cloud_endpoints.h: kHostedSyncAnnotationId, which request_policy.cc pins to the sync origins):
// the replica's requests (sync_replica_service.cc) and, on Windows, the watch socket (hosted_watch_socket_win.cc). HostedTrafficFor picks a test run's own tag
// for its server on this computer.
#ifndef CRESCENT_HOSTED_TRAFFIC_H_
#define CRESCENT_HOSTED_TRAFFIC_H_

#include "build/build_config.h"
#include "crescent/cloud_endpoints.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "url/gurl.h"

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

#if BUILDFLAG(IS_WIN) && !defined(OFFICIAL_BUILD)
inline constexpr auto kTestHostedTraffic = net::DefineNetworkTrafficAnnotation(
    "crescent_hosted_sync_qa",
    R"(
      semantics {
        sender: "Crescent Cloud sync, test run"
        description: "The same exchange with a test server on this computer."
        trigger: "A test run of a developer build (tools/windows-cloud-sync-qa.mjs)."
        data: "Test data: encrypted browsing state, device signatures and vault metadata."
        destination: LOCAL
      }
      policy {
        cookies_allowed: NO
        setting: "Only with the test run's command line switches, in a developer build."
        policy_exception_justification: "Not in an official build."
      })");
#endif

// The tag of a request to `url`. Only a test run is ever bound at a server on this computer (sync_cloud_qa.h).
inline net::NetworkTrafficAnnotationTag HostedTrafficFor(const GURL& url) {
#if BUILDFLAG(IS_WIN) && !defined(OFFICIAL_BUILD)
  if (cloud::IsTestSyncEndpoint(url)) return kTestHostedTraffic;
#endif
  return kHostedTraffic;
}

}  // namespace crescent

#endif  // CRESCENT_HOSTED_TRAFFIC_H_
