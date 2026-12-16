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

// The network traffic annotation of every request the updater makes (the release identity's, and a test copy's own for the real hosts).
inline constexpr char kAnnotationId[] = "crescent_updater";
// The annotation of a test copy's requests to a local test server (--crescent-update-pointer-url): allowed to loopback and nowhere else. The service
// uses it only when the running app is not the release identity, so the release identity can never reach loopback through the updater.
inline constexpr char kTestAnnotationId[] = "crescent_updater_test";

inline constexpr char kPointerHost[] = "crescentbrowser.com";
inline constexpr char kGitHubHost[] = "github.com";
inline constexpr char kReleaseAssetHost[] = "release-assets.githubusercontent.com";
// GitHub's older redirect host for release assets: allowed so that a host switch on GitHub's side does not break updates.
inline constexpr char kLegacyReleaseAssetHost[] = "objects.githubusercontent.com";
// On github.com only this repository's release downloads (the manifest and the installer) are fetched.
inline constexpr char kGitHubReleasePathPrefix[] = "/Crescent-Browser/crescent-browser/releases/download/";

inline bool IsLoopbackHost(std::string_view host) {
  return host == "localhost" || host == "127.0.0.1";
}

// HTTPS to the website's pointer, to this repository's release downloads on github.com, and to the hosts GitHub redirects those to.
inline bool IsUpdaterEndpoint(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIs("https") || url.has_username() || url.has_password()) return false;
  const std::string_view host = url.host();
  if (host == kGitHubHost) return url.path_piece().substr(0, sizeof(kGitHubReleasePathPrefix) - 1) == kGitHubReleasePathPrefix;
  return host == kPointerHost || host == kReleaseAssetHost || host == kLegacyReleaseAssetHost;
}

// A local test server, over HTTP or HTTPS on loopback: for a test copy's --crescent-update-* switches, and never for the release identity.
inline bool IsUpdaterTestEndpoint(const GURL& url) {
  return url.is_valid() && IsLoopbackHost(url.host()) && (url.SchemeIs("http") || url.SchemeIs("https"));
}

}  // namespace crescent::updater

#endif  // CRESCENT_UPDATER_UPDATER_ENDPOINTS_H_
