// Copyright 2026 Crescent Authors. MIT License.
// Allow/deny fixtures for crescent/request_policy.h, without a network.
#include <iostream>

#include "base/check.h"
#include "base/check_op.h"
#include "build/build_config.h"
#include "crescent/request_policy.h"
#include "url/gurl.h"

namespace {

using crescent::AnnotationHash;
using crescent::DecideRequest;
using crescent::RequestDecision;

bool Allowed(const char* annotation, const char* url, bool from_renderer = false) {
  return DecideRequest(AnnotationHash(annotation), GURL(url), from_renderer) == RequestDecision::kAllow;
}

void Hashes() {
  // Values from tools/traffic_annotation/summary/annotations.xml, as seen in
  // NetLog "traffic_annotation" fields.
  CHECK_EQ(AnnotationHash("update_client"), 54845618);
  CHECK_EQ(AnnotationHash("network_time_component"), 46188932);
  CHECK_EQ(AnnotationHash("gaia_auth_list_accounts"), 35565745);
  CHECK_EQ(AnnotationHash("aim_eligibility_fetch"), 109231476);
  std::cout << "ANNOTATION_HASH_PASS\n";
}

void GoogleHosts() {
  for (const char* host : {"google.com", "www.google.com", "www.google.co.uk", "accounts.google.de",
                           "update.googleapis.com", "edgedl.me.gvt1.com", "fonts.gstatic.com",
                           "lh3.googleusercontent.com", "stats.g.doubleclick.net", "i.ytimg.com", "dns.google",
                           "pki.goog"})
    CHECK(crescent::IsGoogleOwnedHost(host)) << host;
  for (const char* host : {"example.com", "notgoogle.com", "google.com.evil.example", "googlez.com",
                           "github.com", "localhost", "127.0.0.1", ""})
    CHECK(!crescent::IsGoogleOwnedHost(host)) << host;
  std::cout << "GOOGLE_HOSTS_PASS\n";
}

void Decisions() {
  // Pages are never restricted.
  CHECK(Allowed("blink_resource_loader", "https://www.google.com/async/x", /*from_renderer=*/true));
  CHECK(Allowed("missing", "https://www.gstatic.com/x.js", /*from_renderer=*/true));
  // What the user asked for.
  CHECK(Allowed("navigation_url_loader", "https://www.google.com/search?q=x"));
  CHECK(Allowed("omnibox_suggest", "https://www.google.com/complete/search?q=x"));
  CHECK(Allowed("download_manager_resume", "https://dl.google.com/x.dmg"));
  CHECK(Allowed("dns_over_https", "https://dns.google/dns-query"));
  CHECK(Allowed("certificate_verifier_url_loader", "http://pki.goog/x.crt"));
  // Reviewed services.
  CHECK(Allowed("update_client", "https://update.googleapis.com/service/update2/json"));
  CHECK(Allowed("update_client", "https://edgedl.me.gvt1.com/edgedl/x.crx3"));
  CHECK(Allowed("extension_crx_fetcher", "https://clients2.googleusercontent.com/crx/blobs/x"));
  CHECK(Allowed("gcm_checkin", "https://android.clients.google.com/checkin"));
  // Background traffic seen in the idle NetLog, and unknown future traffic.
  CHECK(!Allowed("network_time_component", "https://clients2.google.com/time/1/current"));
  CHECK(!Allowed("gaia_auth_list_accounts", "https://accounts.google.com/ListAccounts"));
  CHECK(!Allowed("aim_eligibility_fetch", "https://www.google.com/async/folae"));
  CHECK(!Allowed("safe_browsing_extended_reporting", "https://safebrowsing.google.com/x"));
  CHECK(!Allowed("some_future_feature", "https://www.google.co.jp/x"));
  CHECK(!Allowed("some_future_feature", "wss://www.google.com/x"));
  // Other sites and non-web schemes are not this policy's business.
  CHECK(Allowed("some_future_feature", "https://example.com/x"));
  CHECK(Allowed("crescent_live_folder", "https://api.github.com/x"));
  CHECK(Allowed("some_future_feature", "data:text/plain,x"));
  std::cout << "REQUEST_POLICY_ALLOW_DENY_PASS\n";
}

// Crescent Cloud accounts requests carry an account token: the accounts
// service only, never another host, whatever the scheme says.
void FirstPartyAccounts() {
  CHECK(Allowed("crescent_cloud_accounts", "https://accounts.crescentbrowser.com/api/auth/device/code"));
  CHECK(Allowed("crescent_cloud_accounts", "https://accounts-dev.crescentbrowser.com/api/auth/get-session"));
  CHECK(Allowed("crescent_cloud_accounts", "http://localhost:8790/api/auth/device/token"));
  CHECK(Allowed("crescent_cloud_accounts", "http://127.0.0.1:8790/api/auth/sign-out"));
  CHECK(!Allowed("crescent_cloud_accounts", "http://accounts.crescentbrowser.com/api/auth/get-session"));
  CHECK(!Allowed("crescent_cloud_accounts", "https://crescentbrowser.com/api/auth/get-session"));
  CHECK(!Allowed("crescent_cloud_accounts", "https://evil.example/api/auth/get-session"));
  CHECK(!Allowed("crescent_cloud_accounts", "https://accounts.google.com/x"));
  // Pages are still never restricted, and the Google rules are unchanged.
  CHECK(crescent::DecideRequest(crescent::AnnotationHash("crescent_cloud_accounts"),
                                GURL("https://evil.example/x"), /*from_renderer=*/true) ==
        crescent::RequestDecision::kAllow);
  CHECK(!Allowed("gaia_auth_list_accounts", "https://accounts.google.com/ListAccounts"));
  std::cout << "FIRST_PARTY_ACCOUNTS_ENDPOINT_PASS\n";
}

// Hosted sync requests carry a device's signature: the two sync services only.
void FirstPartyHostedSync() {
  CHECK(Allowed("crescent_hosted_sync", "https://sync.crescentbrowser.com/v2/vaults/a/v2/hello"));
  CHECK(Allowed("crescent_hosted_sync", "https://sync-dev.crescentbrowser.com/v2/vault"));
  CHECK(!Allowed("crescent_hosted_sync", "http://sync.crescentbrowser.com/v2/vault"));
  CHECK(!Allowed("crescent_hosted_sync", "https://accounts.crescentbrowser.com/x"));
  // The tag of the deployed services never reaches this computer, in any build.
  CHECK(!Allowed("crescent_hosted_sync", "http://127.0.0.1:8787/v2/vault"));
  CHECK(!Allowed("crescent_hosted_sync", "ws://127.0.0.1:8787/v2/watch"));
  // A test run's tag is off unless this process was told the run's server (tools/windows-cloud-sync-qa.mjs), and then reaches that one only.
  const auto test_tag = [](std::string_view url, std::string_view run) {
    return crescent::DecideRequest(crescent::AnnotationHash("crescent_hosted_sync_qa"), GURL(url), false, run) == crescent::RequestDecision::kAllow;
  };
  CHECK(!test_tag("http://127.0.0.1:8787/v2/vault", ""));
  CHECK(!test_tag("https://sync.crescentbrowser.com/v2/vault", ""));
#if BUILDFLAG(IS_WIN) && !defined(OFFICIAL_BUILD)
  CHECK(test_tag("http://127.0.0.1:8787/v2/vault", "http://127.0.0.1:8787/"));
  CHECK(test_tag("ws://127.0.0.1:8787/v2/watch", "http://127.0.0.1:8787/"));
  CHECK(!test_tag("http://127.0.0.1:8788/v2/vault", "http://127.0.0.1:8787/"));
  CHECK(!test_tag("http://localhost:8787/v2/vault", "http://127.0.0.1:8787/"));
  CHECK(!test_tag("http://127.0.0.1/v2/vault", "http://127.0.0.1:8787/"));
  CHECK(!test_tag("https://sync.crescentbrowser.com/v2/vault", "http://127.0.0.1:8787/"));
  CHECK(!test_tag("http://10.0.0.1:8787/v2/vault", "http://10.0.0.1:8787/"));
#else
  CHECK(!test_tag("http://127.0.0.1:8787/v2/vault", "http://127.0.0.1:8787/"));
#endif
  CHECK(!Allowed("crescent_hosted_sync", "https://sync.crescentbrowser.com.evil.example/x"));
  std::cout << "FIRST_PARTY_HOSTED_SYNC_ENDPOINT_PASS\n";
}

// The in-app updater's requests (crescent/updater/updater_endpoints.h): the website's release pointer and GitHub's release assets only.
void FirstPartyUpdater() {
  CHECK(Allowed("crescent_updater", "https://crescentbrowser.com/releases.json"));
  CHECK(Allowed("crescent_updater", "https://github.com/Crescent-Browser/crescent-browser/releases/download/desktop-v0.1.1/Crescent-Browser-v0.1.1-macos-arm64.dmg.update.json"));
  // The blocking pack: its own repository's releases and nothing else, the app's own included.
  CHECK(Allowed("crescent_blocking_pack", "https://github.com/Crescent-Browser/crescent-blocking-pack/releases/latest/download/pack-manifest.json"));
  CHECK(Allowed("crescent_blocking_pack", "https://release-assets.githubusercontent.com/github-production-release-asset/1/2?sp=r"));
  CHECK(!Allowed("crescent_blocking_pack", "https://github.com/Crescent-Browser/crescent-browser/releases/download/desktop-v0.1.1/x.crx"));
  CHECK(Allowed("crescent_blocking_pack", "https://github.com/Crescent-Browser/crescent-blocking-pack/releases/download/v1/pack.crx"));
  CHECK(!Allowed("crescent_blocking_pack", "https://github.com/Crescent-Browser/crescent-blocking-pack/issues"));
  CHECK(!Allowed("crescent_blocking_pack", "https://github.com/Crescent-Browser/crescent-blocking-pack/releases/tag/v1"));
  CHECK(!Allowed("crescent_blocking_pack", "https://github.com:8443/Crescent-Browser/crescent-blocking-pack/releases/download/v1/pack.crx"));
  CHECK(!Allowed("crescent_blocking_pack", "http://127.0.0.1:8080/pack-manifest.json"));
  CHECK(Allowed("crescent_blocking_pack_test", "http://127.0.0.1:8080/pack-manifest.json"));
  CHECK(!Allowed("crescent_blocking_pack_test", "https://github.com/Crescent-Browser/crescent-blocking-pack/releases/latest/download/pack-manifest.json"));
  CHECK(Allowed("crescent_updater", "https://release-assets.githubusercontent.com/github-production-release-asset/1/2?sp=r"));
  CHECK(Allowed("crescent_updater", "https://objects.githubusercontent.com/github-production-release-asset/1/2?sp=r"));
  CHECK(!Allowed("crescent_updater", "http://127.0.0.1:8791/releases.json"));  // loopback is a test copy's, by its own annotation
  CHECK(!Allowed("crescent_updater", "https://github.com/Crescent-Browser/other-repository/releases/download/x/y"));
  CHECK(!Allowed("crescent_updater", "https://github.com/Crescent-Browser/crescent-browser/issues"));
  CHECK(!Allowed("crescent_updater", "https://github.com/Crescent-Browser/crescent-browser/releases/download"));
  CHECK(!Allowed("crescent_updater", "https://user@crescentbrowser.com/releases.json"));
  CHECK(Allowed("crescent_updater_test", "http://127.0.0.1:8791/releases.json"));
  CHECK(Allowed("crescent_updater_test", "https://localhost:8791/x"));
  CHECK(!Allowed("crescent_updater_test", "https://crescentbrowser.com/releases.json"));
  CHECK(!Allowed("crescent_updater_test", "http://127.0.0.1.evil.example/x"));
  CHECK(!Allowed("crescent_updater", "http://crescentbrowser.com/releases.json"));
  CHECK(!Allowed("crescent_updater", "http://github.com/x"));
  CHECK(!Allowed("crescent_updater", "https://accounts.crescentbrowser.com/x"));
  CHECK(!Allowed("crescent_updater", "https://raw.githubusercontent.com/x"));
  CHECK(!Allowed("crescent_updater", "https://evil.example/x"));
  CHECK(!Allowed("crescent_updater", "https://github.com.evil.example/x"));
  CHECK(!Allowed("crescent_updater", "https://www.google.com/x"));
  // Only the updater's own annotation is pinned: another feature may still reach github.com.
  CHECK(Allowed("crescent_live_folder", "https://github.com/x"));
  CHECK(crescent::DecideRequest(crescent::AnnotationHash("crescent_updater"), GURL("https://evil.example/x"), /*from_renderer=*/true) ==
        crescent::RequestDecision::kAllow);
  std::cout << "FIRST_PARTY_UPDATER_ENDPOINT_PASS\n";
}

}  // namespace

int main() {
  Hashes();
  GoogleHosts();
  Decisions();
  FirstPartyAccounts();
  FirstPartyHostedSync();
  FirstPartyUpdater();
  return 0;
}
