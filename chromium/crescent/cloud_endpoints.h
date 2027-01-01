// Copyright 2026 Crescent Authors. MIT License.
// Crescent Cloud accounts endpoints. Shared by the sign-in client
// (cloud_account_policy.h), which only talks to these origins, and by the
// network policy (request_policy.cc), which blocks the accounts traffic
// annotation everywhere else, so an account token can't be sent to another
// host.
#ifndef CRESCENT_CLOUD_ENDPOINTS_H_
#define CRESCENT_CLOUD_ENDPOINTS_H_

#include <optional>
#include <string_view>

#include "build/build_config.h"
#include "url/gurl.h"

namespace crescent::cloud {

inline constexpr char kProductionAccountsOrigin[] = "https://accounts.crescentbrowser.com";
inline constexpr char kDevelopmentAccountsOrigin[] = "https://accounts-dev.crescentbrowser.com";

// Hosted sync (Crescent Cloud). Each deployed accounts service has its own sync service; a local accounts server has none (a test maps the dev
// hosts to loopback with --host-resolver-rules). The account token never goes to these origins: their requests are signed by the device's own key.
inline constexpr char kProductionSyncOrigin[] = "https://sync.crescentbrowser.com";
inline constexpr char kDevelopmentSyncOrigin[] = "https://sync-dev.crescentbrowser.com";
// The traffic annotation of every request to a deployed sync service.
inline constexpr char kHostedSyncAnnotationId[] = "crescent_hosted_sync";
// A test run's requests to its own server on this computer carry this one instead. The network service lets it through only to the server named on its own command line by this switch,
// which the browser forwards to it for a verified test run alone (sync_qa_folder.h: ForwardSyncQaRun).
inline constexpr char kTestSyncAnnotationId[] = "crescent_hosted_sync_qa";
inline constexpr char kSyncQaEndpointSwitch[] = "crescent-sync-qa-endpoint";

inline std::optional<std::string_view> HostedSyncOrigin(const GURL& accounts_origin) {
  if (accounts_origin == GURL(kProductionAccountsOrigin)) return kProductionSyncOrigin;
  if (accounts_origin == GURL(kDevelopmentAccountsOrigin)) return kDevelopmentSyncOrigin;
  return std::nullopt;
}

// Sealed hosted state is marked with this and never opens for the other service.
inline std::string_view HostedRealm(const GURL& accounts_origin) {
  return accounts_origin == GURL(kProductionAccountsOrigin) ? "production" : "development";
}

inline bool IsHostedSyncEndpoint(const GURL& url) {
  return url.is_valid() && (url.SchemeIs("https") || url.SchemeIs("wss")) && url.IntPort() < 0 &&
         (url.host() == GURL(kProductionSyncOrigin).host() || url.host() == GURL(kDevelopmentSyncOrigin).host());
}

#if BUILDFLAG(IS_WIN) && !defined(OFFICIAL_BUILD)
// A test run's stand-in for the sync service (tools/windows-cloud-sync-qa.mjs): a server on this computer only, by its number. Not in an official build.
// Only a test run is ever bound at one (sync_cloud_qa.h).
inline bool IsTestSyncEndpoint(const GURL& url) {
  return url.is_valid() && (url.SchemeIs("http") || url.SchemeIs("ws")) && url.host() == "127.0.0.1" && url.IntPort() > 0;
}
// Whether `url` (a route of the service, or its watch socket) is on the one server the run named.
inline bool IsRunSyncEndpoint(const GURL& url, const GURL& run) {
  return IsTestSyncEndpoint(url) && IsTestSyncEndpoint(run) && url.IntPort() == run.IntPort();
}
#endif

// The network traffic annotation of every request to the accounts service.
inline constexpr char kAccountsAnnotationId[] = "crescent_cloud_accounts";

inline bool IsLoopbackHost(std::string_view host) {
  return host == "localhost" || host == "127.0.0.1";
}

// Production and dev over HTTPS; a local accounts server (`npm run dev`) over
// HTTP or HTTPS on localhost.
inline bool IsAccountsEndpoint(const GURL& url) {
  if (!url.is_valid()) return false;
  const std::string_view host = url.host();
  if (IsLoopbackHost(host)) return url.SchemeIs("http") || url.SchemeIs("https");
  return url.SchemeIs("https") &&
         (host == "accounts.crescentbrowser.com" ||
          host == "accounts-dev.crescentbrowser.com");
}

}  // namespace crescent::cloud

#endif  // CRESCENT_CLOUD_ENDPOINTS_H_
