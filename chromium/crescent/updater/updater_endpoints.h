// Copyright 2026 Crescent Authors. MIT License.
// Where the in-app updater may send requests (docs/plans/in-app-updater.md). Shared by the updater service, which only talks to these hosts, and by the
// network policy (crescent/request_policy.cc), which blocks the updater's traffic annotation everywhere else.
//
// The release pointer lives on the website; the signed manifest and the installer are GitHub release assets, which github.com answers with a
// redirect to release-assets.githubusercontent.com (the host a download of the published desktop-v0.1.1 installer redirects to today).
#ifndef CRESCENT_UPDATER_UPDATER_ENDPOINTS_H_
#define CRESCENT_UPDATER_UPDATER_ENDPOINTS_H_

#include <string_view>

#include "url/gurl.h"

namespace crescent::updater {

// The network traffic annotation of every request the updater makes.
inline constexpr char kAnnotationId[] = "crescent_updater";

inline constexpr char kPointerHost[] = "crescentbrowser.com";
inline constexpr char kGitHubHost[] = "github.com";
inline constexpr char kReleaseAssetHost[] = "release-assets.githubusercontent.com";

inline bool IsLoopbackHost(std::string_view host) {
  return host == "localhost" || host == "127.0.0.1";
}

// HTTPS to the three hosts above; a local test server over HTTP or HTTPS on loopback (the test copies' --crescent-update-* switches are the only
// way to make the updater ask one, and the release identity ignores them).
inline bool IsUpdaterEndpoint(const GURL& url) {
  if (!url.is_valid()) return false;
  const std::string_view host = url.host();
  if (IsLoopbackHost(host)) return url.SchemeIs("http") || url.SchemeIs("https");
  return url.SchemeIs("https") && (host == kPointerHost || host == kGitHubHost || host == kReleaseAssetHost);
}

}  // namespace crescent::updater

#endif  // CRESCENT_UPDATER_UPDATER_ENDPOINTS_H_
