// Copyright 2026 Crescent Authors. MIT License.
// Crescent Cloud accounts endpoints. Shared by the sign-in client
// (cloud_account_policy.h), which only talks to these origins, and by the
// network policy (request_policy.cc), which blocks the accounts traffic
// annotation everywhere else, so an account token can't be sent to another
// host.
#ifndef CRESCENT_CLOUD_ENDPOINTS_H_
#define CRESCENT_CLOUD_ENDPOINTS_H_

#include <string_view>

#include "url/gurl.h"

namespace crescent::cloud {

inline constexpr char kProductionAccountsOrigin[] = "https://accounts.crescentbrowser.com";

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
