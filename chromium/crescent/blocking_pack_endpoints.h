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
inline constexpr char kBlockingPackPathPrefix[] = "/Crescent-Browser/crescent-blocking-pack/releases/";
inline constexpr char kBlockingPackManifestUrl[] = "https://github.com/Crescent-Browser/crescent-blocking-pack/releases/latest/download/pack-manifest.json";

// That repository's releases on github.com, and the hosts GitHub redirects their files to.
inline bool IsBlockingPackEndpoint(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIs("https") || url.has_username() || url.has_password()) return false;
  const std::string_view host = url.host();
  if (host == updater::kGitHubHost) return url.path().starts_with(kBlockingPackPathPrefix);
  return host == updater::kReleaseAssetHost || host == updater::kLegacyReleaseAssetHost;
}

}  // namespace crescent
