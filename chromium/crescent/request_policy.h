// Copyright 2026 Crescent Authors. MIT License.
// Which requests the browser itself may send to Google (port plan PR 7).
//
// Pages are never restricted: a request a renderer makes always passes. For
// requests the browser process makes on its own, Crescent fails closed for
// Google-owned sites. Such a request passes only if its traffic annotation
// (Chromium's per-feature network label) is
// - "directed": the user asked for it (navigation, downloads, DevTools,
//   search suggestions, certificate fetches, service workers, ...), or
// - a reviewed service Crescent keeps (component and extension updates, the
//   Web Store, push messaging, spellcheck dictionaries, Safe Browsing when a
//   key is configured).
// Anything else, including features added by a future Chromium, is blocked
// with ERR_BLOCKED_BY_CLIENT and logged at VLOG(1), so it shows up in review
// (tools/chromium-network-observe.mjs). Requests to other sites are unchanged.
//
// Crescent's own first-party endpoints are pinned too: the Crescent Cloud
// accounts annotation (crescent_cloud_accounts, which carries an account
// token) may reach only the accounts service, and the hosted sync annotation
// (crescent_hosted_sync) only the two sync services (crescent/cloud_endpoints.h).
// A test run of a developer build on Windows has its own (crescent_hosted_sync_qa), which may reach only the server this computer's browser named to
// this process.
// Disable with --disable-features=CrescentRequestPolicy for debugging.
#pragma once
#include <cstdint>
#include <string_view>

#include "base/feature_list.h"

class GURL;

namespace crescent {

BASE_DECLARE_FEATURE(kCrescentRequestPolicy);

enum class RequestDecision { kAllow, kBlock };

// Chromium's annotation id hash (net/traffic_annotation): h = h * 31 + c,
// modulo 138003713.
constexpr int32_t AnnotationHash(std::string_view id) {
  uint32_t value = 0;
  for (char c : id)
    value = (value * 31u + static_cast<uint32_t>(static_cast<unsigned char>(c))) % 138003713u;
  return static_cast<int32_t>(value);
}

// Whether `host` belongs to a Google-owned site (google.com, google.co.uk,
// gstatic.com, googleapis.com, gvt1.com, ...), by registrable name.
bool IsGoogleOwnedHost(std::string_view host);

// Policy alone, without the feature switch. `from_renderer` is true when the
// request's loader belongs to a renderer (not the browser process). `run_endpoint` is the test run's sync server as this process was told it, empty
// for none.
RequestDecision DecideRequest(int32_t annotation_hash, const GURL& url, bool from_renderer, std::string_view run_endpoint = {});

// What the network service applies: DecideRequest() when the feature is on.
RequestDecision ApplyRequestPolicy(int32_t annotation_hash, const GURL& url, bool from_renderer);

}  // namespace crescent
