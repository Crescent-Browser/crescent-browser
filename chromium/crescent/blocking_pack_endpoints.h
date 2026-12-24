// Copyright 2026 Crescent Authors. MIT License.
// Where the blocking pack is fetched from (blocking_pack_service.cc). Shared with the network policy (request_policy.cc), which blocks its traffic annotation everywhere else.
#pragma once

#include <string_view>

#include "crescent/updater/updater_endpoints.h"
#include "url/gurl.h"

namespace crescent {

inline constexpr char kBlockingPackAnnotationId[] = "crescent_blocking_pack";
// The annotation of a test copy's requests to its loopback server (--crescent-blocking-pack-url).
inline constexpr char kBlockingPackTestAnnotationId[] = "crescent_blocking_pack_test";

// The pack has a repository of its own, under its own licence. The newest release holds the signed description under one name.
inline constexpr char kBlockingPackPathPrefix[] = "/Crescent-Browser/crescent-blocking-pack/releases/download/";
inline constexpr char kBlockingPackManifestPath[] = "/Crescent-Browser/crescent-blocking-pack/releases/latest/download/pack-manifest.json";
inline constexpr char kBlockingPackManifestUrl[] = "https://github.com/Crescent-Browser/crescent-blocking-pack/releases/latest/download/pack-manifest.json";

inline bool IsPlainHttps(const GURL& url) {
  return url.is_valid() && url.SchemeIs("https") && !url.has_username() && !url.has_password() && !url.has_port();
}

// Where a request may start: the newest description, or a file of one of that repository's releases.
inline bool IsBlockingPackAddress(const GURL& url) {
  return IsPlainHttps(url) && url.host() == updater::kGitHubHost && (url.path() == kBlockingPackManifestPath || url.path().starts_with(kBlockingPackPathPrefix));
}

// Where one may go: that, and the hosts GitHub answers it from. The network policy asks this of every request and redirect; that a request starts at the repository, and is only
// sent on by it, is the service's check of the address it asks for (IsBlockingPackAddress).
inline bool IsBlockingPackEndpoint(const GURL& url) {
  return IsBlockingPackAddress(url) || (IsPlainHttps(url) && (url.host() == updater::kReleaseAssetHost || url.host() == updater::kLegacyReleaseAssetHost));
}

}  // namespace crescent
