// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/request_policy.h"

#include <algorithm>
#include <array>
#include <string>

#include "base/command_line.h"
#include "build/build_config.h"
#include "crescent/cloud_endpoints.h"
#include "crescent/blocking_pack_endpoints.h"
#include "crescent/updater/updater_endpoints.h"
#include "net/base/registry_controlled_domains/registry_controlled_domain.h"
#include "url/gurl.h"

namespace crescent {

BASE_FEATURE(kCrescentRequestPolicy, base::FEATURE_ENABLED_BY_DEFAULT);

namespace {

// Registrable names (the label before the public suffix) of Google-owned
// sites, so every country domain matches too.
constexpr auto kGoogleNames = std::to_array<std::string_view>({
    "1e100",           "android",         "app-measurement", "doubleclick",
    "ggpht",           "google",          "google-analytics", "googleadservices",
    "googleapis",      "googleblog",      "googleoptimize",  "googlesource",
    "googlesyndication", "googletagmanager", "googletagservices", "googleusercontent",
    "googlevideo",     "googlezip",       "gstatic",         "gvt1",
    "gvt2",            "gvt3",            "recaptcha",       "withgoogle",
    "youtube",         "ytimg",
});

// Requests the user asked for, wherever they go.
constexpr auto kDirected = std::to_array<int32_t>({
    AnnotationHash("navigation_url_loader"),
    AnnotationHash("back_navigation_cache_query"),
    AnnotationHash("download_manager_resume"),
    AnnotationHash("download_web_contents_frame"),
    AnnotationHash("download_bubble_retry_download"),
    AnnotationHash("downloads_api_run_async"),
    AnnotationHash("downloads_dom_handler"),
    AnnotationHash("drag_download_file"),
    AnnotationHash("parallel_download_job"),
    AnnotationHash("renderer_initiated_download"),
    AnnotationHash("devtools_cdp_network_resource"),
    AnnotationHash("devtools_http_handler"),
    AnnotationHash("devtools_network_resource"),
    AnnotationHash("dns_over_https"),
    AnnotationHash("certificate_verifier_url_loader"),
    AnnotationHash("certificate_verifier_url_request"),
    AnnotationHash("sigined_exchange_cert_fetcher"),
    AnnotationHash("websocket_stream"),
    AnnotationHash("service_worker_navigation_preload"),
    AnnotationHash("service_worker_race_network_request"),
    AnnotationHash("service_worker_script_load"),
    AnnotationHash("service_worker_update_checker"),
    AnnotationHash("speculation_rules_prefetch"),
    AnnotationHash("speculation_rules_prefetch_probe"),
    AnnotationHash("search_prefetch_service"),
    AnnotationHash("favicon_loader"),
    AnnotationHash("payment_manifest_downloader"),
    AnnotationHash("web_app_origin_association_download"),
    AnnotationHash("webauthn_rp_id_check"),
    AnnotationHash("omnibox_navigation_observer"),
    AnnotationHash("omnibox_result_change"),
    AnnotationHash("omnibox_suggest"),
    AnnotationHash("omnibox_suggest_deletion"),
    AnnotationHash("omnibox_zerosuggest"),
    AnnotationHash("translate_url_fetcher"),
    AnnotationHash("crescent_live_folder"),
});

// Background services Crescent keeps, after review.
constexpr auto kReviewedServices = std::to_array<int32_t>({
    // Component updates (CRLSet, CT log list, ...), checks and downloads.
    AnnotationHash("update_client"),
    // Extension updates, Web Store installs and content verification.
    AnnotationHash("extension_crx_fetcher"),
    AnnotationHash("extension_manifest_fetcher"),
    AnnotationHash("content_hash_verification_job"),
    AnnotationHash("webstore_install_helper"),
    AnnotationHash("webstore_installer"),
    // Push messaging for sites the user allowed.
    AnnotationHash("gcm_checkin"),
    AnnotationHash("gcm_registration"),
    AnnotationHash("gcm_unregistration"),
    // Spellcheck dictionaries.
    AnnotationHash("spellcheck_hunspell_dictionary"),
    // Safe Browsing lists and lookups. They only run when a key is configured
    // (crescent/safe_browsing_availability.h); reports and uploads are not here.
    AnnotationHash("safe_browsing_v4_update"),
    AnnotationHash("safe_browsing_v4_get_hash"),
    AnnotationHash("safe_browsing_v5_update"),
    AnnotationHash("safe_browsing_v5_get_hash"),
    AnnotationHash("safe_browsing_ohttp_key_fetch"),
    AnnotationHash("safe_browsing_hashprefix_realtime_lookup_ohttp"),
});

bool Contains(const auto& list, const auto& value) {
  return std::ranges::find(list, value) != list.end();
}

}  // namespace

bool IsGoogleOwnedHost(std::string_view host) {
  // Public suffixes only, so a private registry under a Google domain (for
  // example on googleusercontent.com) still counts as Google.
  const std::string domain = net::registry_controlled_domains::GetDomainAndRegistry(
      host, net::registry_controlled_domains::EXCLUDE_PRIVATE_REGISTRIES);
  if (domain.empty()) return false;
  const std::string_view view(domain);
  const size_t dot = view.find('.');
  // Google's own top-level domains (dns.google, pki.goog) count as a whole.
  const std::string_view registry = dot == std::string_view::npos ? std::string_view() : view.substr(dot + 1);
  return registry == "google" || registry == "goog" || Contains(kGoogleNames, view.substr(0, dot));
}

RequestDecision DecideRequest(int32_t annotation_hash, const GURL& url, bool from_renderer, std::string_view run_endpoint) {
  if (from_renderer || (!url.SchemeIsHTTPOrHTTPS() && !url.SchemeIsWSOrWSS())) return RequestDecision::kAllow;
  // Crescent's own first-party endpoint. Accounts requests carry an account
  // token, so they may reach the Crescent Cloud accounts service only.
  if (annotation_hash == AnnotationHash(cloud::kAccountsAnnotationId))
    return cloud::IsAccountsEndpoint(url) ? RequestDecision::kAllow : RequestDecision::kBlock;
  if (annotation_hash == AnnotationHash(cloud::kHostedSyncAnnotationId))
    return cloud::IsHostedSyncEndpoint(url) ? RequestDecision::kAllow : RequestDecision::kBlock;
  // A test run's: its one server, and nothing at all unless this process was told it.
  if (annotation_hash == AnnotationHash(cloud::kTestSyncAnnotationId)) {
#if BUILDFLAG(IS_WIN) && !defined(OFFICIAL_BUILD)
    if (cloud::IsRunSyncEndpoint(url, GURL(run_endpoint))) return RequestDecision::kAllow;
#endif
    return RequestDecision::kBlock;
  }
  // The in-app updater's requests (crescent/updater): the website's release pointer and GitHub's release assets, nowhere else.
  if (annotation_hash == AnnotationHash(updater::kAnnotationId))
    return updater::IsUpdaterEndpoint(url) ? RequestDecision::kAllow : RequestDecision::kBlock;
  // A test copy's updater test (--crescent-update-pointer-url): its own annotation, loopback only.
  if (annotation_hash == AnnotationHash(updater::kTestAnnotationId))
    return updater::IsUpdaterTestEndpoint(url) ? RequestDecision::kAllow : RequestDecision::kBlock;
  // The blocking pack's description and file (crescent/blocking_pack_service.cc): its own repository's releases on GitHub; a test copy's, loopback only.
  if (annotation_hash == AnnotationHash(kBlockingPackAnnotationId))
    return IsBlockingPackEndpoint(url) ? RequestDecision::kAllow : RequestDecision::kBlock;
  if (annotation_hash == AnnotationHash(kBlockingPackTestAnnotationId))
    return updater::IsUpdaterTestEndpoint(url) ? RequestDecision::kAllow : RequestDecision::kBlock;
  if (!IsGoogleOwnedHost(url.host())) return RequestDecision::kAllow;
  if (Contains(kDirected, annotation_hash) || Contains(kReviewedServices, annotation_hash))
    return RequestDecision::kAllow;
  return RequestDecision::kBlock;
}

RequestDecision ApplyRequestPolicy(int32_t annotation_hash, const GURL& url, bool from_renderer) {
  if (!base::FeatureList::IsEnabled(kCrescentRequestPolicy)) return RequestDecision::kAllow;
  std::string run_endpoint;
#if BUILDFLAG(IS_WIN) && !defined(OFFICIAL_BUILD)
  if (annotation_hash == AnnotationHash(cloud::kTestSyncAnnotationId))
    run_endpoint = base::CommandLine::ForCurrentProcess()->GetSwitchValueASCII(cloud::kSyncQaEndpointSwitch);
#endif
  return DecideRequest(annotation_hash, url, from_renderer, run_endpoint);
}

}  // namespace crescent
