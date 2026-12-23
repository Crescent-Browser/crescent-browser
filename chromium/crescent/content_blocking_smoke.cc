// Copyright 2026 Crescent Authors. MIT License.
// The rules of blocking ads, trackers and cookie banners that need no browser (crescent/content_blocking_policy.h): the switches' words and defaults, the key of a
// site, the list of sites with blocking off, when the shield shows, what the bubble and the command say, and what the browser tells the built-in extension.
// Synthetic addresses only. Each rule has its own check with a message that names it, so that a rule broken on purpose (the policy edited, the smoke built and run
// again; research/content-blocking/mutations) is seen failing by that message.
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#include "base/i18n/icu_util.h"
#include "base/json/json_writer.h"
#include "base/values.h"
#include "net/base/registry_controlled_domains/registry_controlled_domain.h"
#include "crescent/content_blocking_policy.h"
#include "url/gurl.h"

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  std::cout << "FAIL " << what << std::endl;
}

std::string Key(const std::string& spec) {
  const auto key = crescent::SiteKeyForSpec(spec);
  return key ? *key : "<none>";
}

}  // namespace

int main() {
  using namespace crescent;
  base::i18n::InitializeICU();  // GURL turns an international host name into punycode with ICU

  // The words are Arc's; the settings text says "computer".
  Check(BlockAdsAndTrackersTitle() == u"Block Ads & Trackers", "the first switch says Block Ads & Trackers");
  Check(BlockCookieBannersTitle() == u"Block Cookie Banners", "the second switch says Block Cookie Banners");
  Check(BlockCookieBannersCaution() == u"Blocking cookie banners may cause pages to load incorrectly.", "the caution is Arc's");
  Check(BlockingSettingsScope().find(u"computer") != std::u16string::npos && BlockingSettingsScope().find(u"Mac") == std::u16string::npos,
        "the settings text says computer, never Mac");
  Check(std::string(kBlockAdsAndTrackersPref) != kBlockCookieBannersPref && std::string(kBlockingSitesOffPref) != kBlockAdsAndTrackersPref,
        "the three preferences have their own names");

  // The key of a site: exact host, lowercase, no leading www., http and https only.
  Check(Key("https://example.com/a?b#c") == "example.com", "a key is the host");
  Check(Key("https://www.example.com/") == "example.com", "a leading www. is dropped");
  Check(Key("https://WWW.Example.COM/") == "example.com", "a key is lowercase");
  Check(Key("http://example.com:8080/x") == "example.com", "the port is not part of the key");
  Check(Key("https://sub.example.com/") == "sub.example.com", "a subdomain is its own key");
  Check(Key("https://www.sub.example.com/") == "sub.example.com", "only a leading www. is dropped");
  Check(Key("https://notwww.example.com/") == "notwww.example.com", "a host that merely contains www is kept");
  Check(Key("https://example.com.evil.net/") == "example.com.evil.net", "the key is the whole host, not a suffix");
  Check(Key("https://www.www.example.com/") == "<none>", "a doubled www. has no key (the stripped host would start with www. again)");
  Check(Key("https://127.0.0.1:5000/") == "127.0.0.1", "an IPv4 address is a host");
  Check(Key("http://[::1]/") == "<none>", "an IPv6 address has no key");
  Check(Key("https://bücher.example/") == "xn--bcher-kva.example", "an international name is keyed as punycode");
  Check(Key("ftp://example.com/") == "<none>", "ftp has no key");
  Check(Key("file:///tmp/a.html") == "<none>", "a file has no key");
  Check(Key("about:blank") == "<none>", "about:blank has no key");
  Check(Key("chrome://settings/") == "<none>", "a browser page has no key");
  Check(Key("javascript:alert(1)") == "<none>", "javascript: has no key");
  Check(Key("") == "<none>", "no address has no key");
  Check(IsSiteKey("example.com") && IsSiteKey("a-b.example.co.uk") && IsSiteKey("127.0.0.1"), "plain hosts are keys");
  Check(!IsSiteKey("") && !IsSiteKey("Example.com") && !IsSiteKey("www.example.com") && !IsSiteKey(".example.com") && !IsSiteKey("example..com") &&
            !IsSiteKey("example.com/") && !IsSiteKey("exa mple.com") && !IsSiteKey("example.com:80") && !IsSiteKey("[::1]") && !IsSiteKey("example.com."),
        "what SiteKey could not have written is not a key");

  // The list: sorted, once each, capped, and only keys.
  std::vector<std::string> sites;
  Check(SetSiteOff(sites, "b.example", true) == SiteChange::kChanged && SetSiteOff(sites, "a.example", true) == SiteChange::kChanged, "sites join the list");
  Check(sites == std::vector<std::string>({"a.example", "b.example"}), "the list stays sorted");
  Check(SetSiteOff(sites, "a.example", true) == SiteChange::kUnchanged && sites.size() == 2, "a site is listed once");
  Check(SiteIsOff(sites, "a.example") && !SiteIsOff(sites, "c.example") && !SiteIsOff(sites, "example"), "a site is off only if it is listed (never by a part of its name)");
  Check(SiteIsOff(sites, "sub.b.example") && SiteIsOff(sites, "a.sub.b.example") && CoveringSiteOff(sites, "sub.b.example") == "b.example", "a host under a listed site is off with it");
  Check(!SiteIsOff(sites, "b.example.com") && !SiteIsOff(sites, "ab.example"), "a longer name that is not under a listed site is not off");
  Check(SetSiteOff(sites, "sub.b.example", true) == SiteChange::kUnchanged && sites.size() == 2, "a host under a site that is off adds nothing");
  {
    std::vector<std::string> nested = NormalizeSitesOff({"example.com", "shop.example.com", "other.example"});
    Check(CoveringSiteOff(nested, "a.shop.example.com") == "example.com", "the widest site names the page");
    const std::vector<std::string> narrow = NormalizeSitesOff({"gov.uk", "github.io", "intranet", "127.0.0.1", "example.co.uk"});
    Check(SiteIsOff(narrow, "gov.uk") && !SiteIsOff(narrow, "service.gov.uk") && SiteIsOff(narrow, "github.io") && !SiteIsOff(narrow, "someone.github.io") &&
              !SiteIsOff(narrow, "wiki.intranet") && SiteIsOff(narrow, "shop.example.co.uk"),
          "www.gov.uk being off says nothing of the other sites of gov.uk");
    Check(!PackCanLeaveSiteAlone("gov.uk") && !PackCanLeaveSiteAlone("all-urls") && !PackCanLeaveSiteAlone("com") && !PackCanLeaveSiteAlone("intranet") &&
              PackCanLeaveSiteAlone("localhost") && PackCanLeaveSiteAlone("127.0.0.1") && PackCanLeaveSiteAlone("example.co.uk"),
          "the sites the pack cannot leave alone without leaving others alone too");
    Check(SiteIsOff({"localhost"}, "app.localhost"), "all of localhost is this computer");
    // A damaged preference: whatever passes for a key must not reach Chromium's registry lookup, which ends the browser for a name that is not a proper host.
    for (const char* bad : {"bad.123", "127", "1.2.3", "0x7f.1", "a_b", "-", "a.-", "1.2.3.4.5", "xn--", "a.0x"}) {
      const std::vector<std::string> damaged = NormalizeSitesOff({bad, "example.com"});
      Check(SiteIsOff(damaged, "example.com") && !SiteIsOff(damaged, "other.example") && MirrorValue(true, true, damaged, "s", 1).FindList("sitesOff"), std::string("a damaged entry does no harm: ") + bad);
    }
    const base::DictValue told = MirrorValue(true, true, narrow, "s", 1);
    Check(*told.FindList("narrowSites") == base::ListValue().Append("github.io").Append("gov.uk").Append("intranet"), "the extension is told which sites are narrow");
    Check(SetSiteOff(nested, "a.shop.example.com", false) == SiteChange::kChanged && nested == std::vector<std::string>{"other.example"},
          "turning blocking on for a page takes out every site that had it off there");
  }
  Check(SetSiteOff(sites, "a.example", false) == SiteChange::kChanged && !SiteIsOff(sites, "a.example") && sites.size() == 1, "a site leaves the list");
  Check(SetSiteOff(sites, "a.example", false) == SiteChange::kUnchanged, "turning on a site that is on changes nothing");
  Check(SetSiteOff(sites, "Not A Key", true) == SiteChange::kUnchanged && sites.size() == 1, "something that is not a key never joins the list");
  Check(SetSiteOff(sites, "www.example.com", true) == SiteChange::kUnchanged, "a host with www. never joins un-stripped");
  {
    std::vector<std::string> many;
    for (size_t i = 0; i < kMaxSitesOff; ++i) many.push_back("h" + std::to_string(100000 + i) + ".example");
    std::sort(many.begin(), many.end());
    Check(many.size() == kMaxSitesOff && kMaxSitesOff <= 900, "the cap fills, and leaves Chromium's 1,000 regular expressions room for the lists' own");
    Check(SetSiteOff(many, "extra.example", true) == SiteChange::kFull && many.size() == kMaxSitesOff && !SiteIsOff(many, "extra.example"), "a full list takes no more");
    Check(SetSiteOff(many, many.front(), false) == SiteChange::kChanged && SetSiteOff(many, "extra.example", true) == SiteChange::kChanged, "a full list takes one after one leaves");
  }
  {
    const std::vector<std::string> damaged = {"b.example", "A.EXAMPLE", "b.example", "www.c.example", "a.example", "", "bad key", "d.example"};
    Check(NormalizeSitesOff(damaged) == std::vector<std::string>({"a.example", "b.example", "d.example"}), "a damaged list is read back as its usable keys, sorted, once each");
    std::vector<std::string> huge;
    for (size_t i = 0; i < kMaxSitesOff + 20; ++i) huge.push_back("h" + std::to_string(100000 + i) + ".example");
    Check(NormalizeSitesOff(huge).size() == kMaxSitesOff, "a list longer than the cap is cut to it");
  }
  {
    // An empty key is not a key (without that guard IsSiteKey would read the first and last character of an empty string), nor is one that starts, ends or doubles a dot.
    const std::string empty;
    Check(!IsSiteKey(empty) && !IsSiteKey(std::string()), "an empty key is not a key");
    Check(!IsSiteKey(".") && !IsSiteKey(".a.example") && !IsSiteKey("a.example.") && !IsSiteKey("a..example"), "a key does not start or end with a dot or hold two in a row");
    Check(!SiteKey(GURL("https://")).has_value() && !SiteKey(GURL("http:///")).has_value(), "a page address with no host has no key");
    Check(NormalizeSitesOff({std::string()}).empty(), "a list of one empty key reads back as empty");
  }

  // Clearing browsing data: the production function, called with what the browser gives it. Chrome's Settings page gives a clearing of history alone an origin mask of 0 and one of
  // cookies and site data the unprotected-web bit; the browser deletes history whatever the mask says, so a mask never keeps a list whose history is gone. Extension origins are
  // a bit of their own (1 << 2 here).
  constexpr uint64_t kExtensionOnly = 1 << 2;
  constexpr bool kHistory = true;
  constexpr bool kSiteData = true;
  constexpr bool kAllTime = true;
  Check(ClearingEmptiesSitesOff(kHistory, !kSiteData, kAllTime, 0), "clearing history alone for all time (origin mask 0, as Settings gives it) empties the list");
  Check(ClearingEmptiesSitesOff(!kHistory, kSiteData, kAllTime, kOriginTypeUnprotectedWeb), "clearing cookies and site data for all time (mask 1, as Settings gives it) empties the list");
  Check(!ClearingEmptiesSitesOff(kHistory, kSiteData, !kAllTime, kOriginTypeUnprotectedWeb), "clearing the last day keeps the list");
  Check(!ClearingEmptiesSitesOff(!kHistory, !kSiteData, kAllTime, kOriginTypeUnprotectedWeb), "clearing only downloads or cached files keeps the list");
  Check(!ClearingEmptiesSitesOff(!kHistory, !kSiteData, !kAllTime, 0), "clearing nothing keeps the list");
  Check(!ClearingEmptiesSitesOff(!kHistory, kSiteData, kAllTime, kExtensionOnly), "a clear of site data of extension origins only (an extension with the browsing-data permission) keeps the list");
  Check(!ClearingEmptiesSitesOff(!kHistory, kSiteData, kAllTime, 0), "a clear of site data that names no origin type keeps the list");
  Check(ClearingEmptiesSitesOff(!kHistory, kSiteData, kAllTime, kOriginTypeProtectedWeb), "a clear of site data of protected web origins empties it");
  Check(ClearingEmptiesSitesOff(!kHistory, kSiteData, kAllTime, kOriginTypeWeb), "a clear of site data of both web origin types empties it");
  Check(ClearingEmptiesSitesOff(!kHistory, kSiteData, kAllTime, kOriginTypeUnprotectedWeb | kExtensionOnly) && ClearingEmptiesSitesOff(!kHistory, kSiteData, kAllTime, kOriginTypeWeb | kExtensionOnly),
        "web and extension origins together empty it: the web is in it");
  Check(ClearingEmptiesSitesOff(kHistory, !kSiteData, kAllTime, kExtensionOnly), "a clear of history empties it whatever the origin types: the browser deletes the history all the same");
  Check(!ClearingEmptiesSitesOff(kHistory, kSiteData, !kAllTime, kOriginTypeWeb | kExtensionOnly) && !ClearingEmptiesSitesOff(!kHistory, !kSiteData, kAllTime, kOriginTypeWeb | kExtensionOnly),
        "every other condition still has to hold with all the origin types in");

  // The list follows the data (the second review's A1): each way data is deleted, and what it takes out of the list.
  Check(HistoryDeletionEmptiesSitesOff(true, false, false), "a deletion of all history (chrome.history.deleteAll, the dialog, a policy) empties the list");
  Check(!HistoryDeletionEmptiesSitesOff(false, false, false), "a deletion of some history (a range, a page) keeps it");
  Check(!HistoryDeletionEmptiesSitesOff(true, true, false), "a deletion of some URLs over all time is not all history");
  Check(!HistoryDeletionEmptiesSitesOff(true, false, true), "the automatic expiry of old history is not the person clearing it");
  {
    // Site Settings groups hosts by Chromium's own function; this is the same call as the browser's (site_settings_handler.cc, GetEtldPlusOneForHost), with the real public suffix
    // list, so the cases below are what Chromium sends and not what the policy would guess.
    const SiteGroupOf chromium = [](const std::string& host) {
      const std::string domain = net::registry_controlled_domains::GetDomainAndRegistry(host, net::registry_controlled_domains::INCLUDE_PRIVATE_REGISTRIES);
      return domain.empty() ? host : domain;
    };
    const auto after = [&](const std::vector<std::string>& list, DataClear kind, const std::string& name) { return SitesOffAfterClear(list, kind, name, chromium); };
    using Sites = std::vector<std::string>;
    Check(chromium("www.gov.uk") == "www.gov.uk" && chromium("gov.uk") == "gov.uk" && chromium("a.example.com") == "example.com" && chromium("tenant.s3.amazonaws.com") == "tenant.s3.amazonaws.com" &&
              chromium("www.example.co.uk") == "example.co.uk",
          "the grouping the cases rest on: a registry's own www host is its own group, a private registry's tenant is its own group, a subdomain belongs to the registrable domain");

    // gov.uk and nhs.uk: Crescent stores `gov.uk` for a visit to www.gov.uk (no leading www.), Chromium sends the group `www.gov.uk`.
    Check(after({"gov.uk", "nhs.uk", "example.com"}, DataClear::kGroup, "www.gov.uk") == Sites({"example.com", "nhs.uk"}), "the group of www.gov.uk removes the key gov.uk (stored without www.)");
    Check(after({"gov.uk", "nhs.uk", "example.com"}, DataClear::kGroup, "www.nhs.uk") == Sites({"example.com", "gov.uk"}), "the group of www.nhs.uk removes the key nhs.uk");
    Check(after({"gov.uk", "service.gov.uk", "www2.gov.uk"}, DataClear::kGroup, "service.gov.uk") == Sites({"gov.uk", "www2.gov.uk"}), "a group that is a host under a registry removes that host, and not the registry's own key");
    Check(after({"gov.uk"}, DataClear::kGroup, "gov.uk") == Sites(), "and the registry's apex page, visited without www., is its own group gov.uk");
    // The raw registrable-domain call has no answer for a registry's own name; the policy then groups the host under itself (as Site Settings does), whatever the function says.
    const SiteGroupOf raw = [](const std::string& host) { return net::registry_controlled_domains::GetDomainAndRegistry(host, net::registry_controlled_domains::INCLUDE_PRIVATE_REGISTRIES); };
    Check(raw("gov.uk").empty() && raw("www.gov.uk") == "www.gov.uk", "the raw call says nothing for gov.uk itself");
    Check(SitesOffAfterClear({"gov.uk", "nhs.uk"}, DataClear::kGroup, "gov.uk", raw) == Sites({"nhs.uk"}) && SitesOffAfterClear({"gov.uk", "nhs.uk"}, DataClear::kGroup, "www.nhs.uk", raw) == Sites({"gov.uk"}),
          "a function that has no answer for a host leaves it grouped under itself");

    // The ordinary cases.
    const Sites list = {"a.example.com", "example.co.uk", "example.com", "notexample.com", "other.org", "sub.other.org", "x.example.com.au"};   // sorted, as the list is kept
    Check(after(list, DataClear::kGroup, "example.com") == Sites({"example.co.uk", "notexample.com", "other.org", "sub.other.org", "x.example.com.au"}),
          "a group (example.com) removes example.com and its subdomains, and nothing that only ends with the same letters or sits under another registry");
    Check(after(list, DataClear::kGroup, "example.co.uk") == Sites({"a.example.com", "example.com", "notexample.com", "other.org", "sub.other.org", "x.example.com.au"}),
          "a group under a two-part registry (example.co.uk) removes its keys, however they were visited");
    Check(after(list, DataClear::kGroup, "other.org") == Sites({"a.example.com", "example.co.uk", "example.com", "notexample.com", "x.example.com.au"}), "another group, the same");
    // A private registry: tenant.s3.amazonaws.com and amazonaws.com are separate groups.
    Check(after({"tenant.s3.amazonaws.com", "amazonaws.com", "other.s3.amazonaws.com"}, DataClear::kGroup, "amazonaws.com") == Sites({"other.s3.amazonaws.com", "tenant.s3.amazonaws.com"}),
          "clearing amazonaws.com does not remove the exception of a tenant of a private registry (tenant.s3.amazonaws.com is a group of its own)");
    Check(after({"tenant.s3.amazonaws.com", "amazonaws.com", "other.s3.amazonaws.com"}, DataClear::kGroup, "tenant.s3.amazonaws.com") == Sites({"amazonaws.com", "other.s3.amazonaws.com"}), "and clearing the tenant's group removes the tenant only");
    // Internationalised names, as the browser holds them (punycode); and a name with a port.
    Check(after({"xn--bcher-kva.de", "sub.xn--bcher-kva.de", "other.de"}, DataClear::kGroup, "xn--bcher-kva.de") == Sites({"other.de"}), "an internationalised name, as punycode, is grouped like any other");
    Check(after({"xn--bcher-kva.de", "other.de"}, DataClear::kHost, "xn--bcher-kva.de:8443") == Sites({"other.de"}), "a host named with a port is the host");
    // "Delete all data" is one clear for each group on the page.
    {
      Sites all = {"gov.uk", "nhs.uk", "tenant.s3.amazonaws.com", "x.example.com.au", "a.example.com"};
      for (const char* group : {"www.gov.uk", "www.nhs.uk", "tenant.s3.amazonaws.com", "example.com"}) all = after(all, DataClear::kGroup, group);
      Check(all == Sites({"x.example.com.au"}), "\"Delete all data\" is one clear for each group on the page: a host in none of them stays");
      all = after(all, DataClear::kGroup, "example.com.au");
      Check(all.empty(), "and the group that holds it takes it out");
    }
    Check(after(list, DataClear::kHost, "example.com") == Sites({"a.example.com", "example.co.uk", "notexample.com", "other.org", "sub.other.org", "x.example.com.au"}),
          "clearing one site's data (its Site Settings details page) removes that host only");
    Check(after(list, DataClear::kHost, "WWW.Example.com") == Sites({"a.example.com", "example.co.uk", "notexample.com", "other.org", "sub.other.org", "x.example.com.au"}),
          "whatever case and with or without www., as the key is made");
    Check(after(list, DataClear::kHost, "nowhere.test") == list && after(list, DataClear::kGroup, "nowhere.test") == list, "a clear of a site that is not in the list changes nothing");
    Check(after({"b.example", "A.EXAMPLE", "bad key"}, DataClear::kHost, "zzz.example") == Sites({"b.example"}), "a damaged list is read back as its usable keys first");
    Check(after(list, DataClear::kGroup, "") == list, "a group with no name removes nothing");
    // The injected function is what decides: a table says the same of a registry the real list does not know.
    const SiteGroupOf table = [](const std::string& host) { return host == "www.fixture.test" || host == "fixture.test" ? std::string("www.fixture.test") : host; };
    Check(SitesOffAfterClear({"fixture.test", "a.test"}, DataClear::kGroup, "www.fixture.test", table) == Sites({"a.test"}), "a function that groups fixture.test under www.fixture.test is believed (the smoke's own fixtures)");
  }

  // The reload after blocking is turned back on for a site: only on the acknowledgment of the LATEST write, only for the newest request for the page and the document it was
  // made on, and only within the bound; never before the acknowledgment.
  Check(ChangeAcknowledged("run1", 5, "run1", 5) && ChangeAcknowledged("run1", 5, "run1", 9), "an acknowledgment of the change, or of a later one of the same run, counts");
  Check(!ChangeAcknowledged("run1", 5, "run1", 4), "an acknowledgment of an earlier change does not");
  Check(!ChangeAcknowledged("run1", 5, "run0", 99), "nor does one from another run of the browser, whatever its number");
  Check(!ChangeAcknowledged("run1", 5, std::nullopt, std::nullopt) && !ChangeAcknowledged("run1", 5, "run1", std::nullopt) && !ChangeAcknowledged("run1", 5, std::nullopt, 9), "nor does a missing or half an acknowledgment");
  Check(!ChangeAcknowledged("", 0, "", 0), "a change with no run named is never acknowledged");
  {
    // a request: generation 2, document 40 at the URL below, navigation count 5; the page now: the same unless a test says so
    const ReloadPage request{2, 40, 5, "http://fixture.test/page.html", false};
    const auto now = [&](int generation = 2, int entry = 40, int navigation = 5, const char* url = "http://fixture.test/page.html", bool navigating = false) {
      return ReloadPage{generation, entry, navigation, url, navigating};
    };
    Check(NextReloadStep(request, now(), "run1", 3, "run1", 3, 0) == ReloadStep::kReload && NextReloadStep(request, now(), "run1", 3, "run1", 7, kReloadWaitMs - 1) == ReloadStep::kReload,
          "the page is reloaded on the acknowledgment of the latest write, at any moment within the bound");
    Check(NextReloadStep(request, now(), "run1", 3, "run1", 2, 0) == ReloadStep::kWait, "the probe of the review: the latest write is 3, the extension has acknowledged 2, the exception is still installed: wait");
    Check(NextReloadStep(request, now(), "run1", 3, std::nullopt, std::nullopt, 500) == ReloadStep::kWait && NextReloadStep(request, now(), "run1", 3, "run0", 99, 500) == ReloadStep::kWait,
          "without an acknowledgment, or with one of another run, wait");
    const ReloadPage older{1, 40, 5, "http://fixture.test/page.html", false};
    Check(NextReloadStep(older, now(), "run1", 3, "run1", 2, 100) == ReloadStep::kGiveUp && NextReloadStep(older, now(), "run1", 3, "run1", 3, 100) == ReloadStep::kGiveUp,
          "an older request for the page gives up when a newer one was made, even if its own change was acknowledged");
    Check(NextReloadStep(request, now(2, 41), "run1", 3, "run1", 3, 100) == ReloadStep::kGiveUp, "a request for a document the page no longer shows gives up (navigated before the acknowledgment)");
    Check(NextReloadStep(request, now(2, 40, 5, "http://fixture.test/other.html"), "run1", 3, "run1", 3, 100) == ReloadStep::kGiveUp,
          "and one whose entry id was reused for another address (a manual reload, a replaced entry) gives up");
    Check(NextReloadStep(request, now(2, 40, 6), "run1", 3, "run1", 3, 100) == ReloadStep::kGiveUp && NextReloadStep(request, now(2, 40, 7), "run1", 3, "run1", 3, 100) == ReloadStep::kGiveUp,
          "a main-frame navigation that started or finished since the request ends it, even when the entry id and address are the same");
    Check(NextReloadStep(request, now(2, 40, 5, "http://fixture.test/page.html", true), "run1", 3, "run1", 3, 100) == ReloadStep::kGiveUp,
          "a page with a pending navigation (a slow page being loaded: Reload() would discard it and reload this one) is not reloaded, even with the acknowledgment in");
    Check(NextReloadStep(request, now(), "run1", 3, "run1", 3, kReloadWaitMs) == ReloadStep::kGiveUp && NextReloadStep(request, now(), "run1", 3, "run1", 9, kReloadWaitMs * 10) == ReloadStep::kGiveUp,
          "an acknowledgment that is read after the bound does not reload the page");
    Check(NextReloadStep(request, now(), "run1", 3, std::nullopt, std::nullopt, kReloadWaitMs) == ReloadStep::kGiveUp, "and without one, after the bound, it gives up");
    Check(NextReloadStep(request, now(), "", 0, "", 0, 0) == ReloadStep::kWait, "no latest write (no run named) is never acknowledged");
    bool reloaded_without_acknowledgment = false;
    for (int waited = 0; waited <= kReloadWaitMs * 3; waited += 50) {
      reloaded_without_acknowledgment |= NextReloadStep(request, now(), "run1", 3, "run1", 2, waited) == ReloadStep::kReload;
      reloaded_without_acknowledgment |= NextReloadStep(request, now(), "run1", 3, std::nullopt, std::nullopt, waited) == ReloadStep::kReload;
    }
    Check(!reloaded_without_acknowledgment, "at no moment is the page reloaded without the acknowledgment of the latest write");
  }
  Check(kReloadWaitMs >= 1000 && kReloadWaitMs <= 10000 && kReloadPollMs > 0 && kReloadPollMs < kReloadWaitMs, "the bound is a few seconds and the polling is finer than it");

  // Settings: the page that shows the switches (or the line that says there is no blocker) is rebuilt when the blocker loads; no other.
  Check(kSettingsPrivacySection == 3 && BlockingAvailabilityRebuildsSection(3), "Settings' Privacy is rebuilt when the blocker's availability changes");
  Check(!BlockingAvailabilityRebuildsSection(0) && !BlockingAvailabilityRebuildsSection(1) && !BlockingAvailabilityRebuildsSection(2) && !BlockingAvailabilityRebuildsSection(4) && !BlockingAvailabilityRebuildsSection(8), "the other pages are not");

  // The shield: where the blocker is loaded and enabled, on a web page of a normal window, with a switch on.
  const GURL page("https://www.example.com/news");
  constexpr bool kNormal = false;
  constexpr bool kPrivate = true;
  constexpr bool kLoaded = true;
  constexpr bool kNotLoaded = false;
  Check(ShieldVisible(page, true, true, kNormal, kLoaded), "the shield shows with both switches on");
  Check(ShieldVisible(page, true, false, kNormal, kLoaded) && ShieldVisible(page, false, true, kNormal, kLoaded), "the shield shows with one switch on");
  Check(!ShieldVisible(page, false, false, kNormal, kLoaded), "the shield is hidden with both switches off");
  Check(!ShieldVisible(page, true, true, kPrivate, kLoaded) && ShieldVisible(page, true, true, kNormal, kLoaded), "a private window has no shield");
  Check(!ShieldVisible(GURL("chrome://settings/"), true, true, kNormal, kLoaded) && !ShieldVisible(GURL("about:blank"), true, true, kNormal, kLoaded) &&
            !ShieldVisible(GURL("file:///a.html"), true, true, kNormal, kLoaded) && !ShieldVisible(GURL(), true, true, kNormal, kLoaded),
        "the shield is hidden on a page that is not http or https");
  Check(!ShieldVisible(page, true, true, kNormal, kNotLoaded) && !ShieldVisible(page, true, false, kNormal, kNotLoaded) && !ShieldVisible(page, false, true, kNormal, kNotLoaded),
        "no shield where the blocker is not loaded and enabled in the Profile, whatever the switches say: it would promise protection nothing gives");
  Check(!ShieldVisible(page, true, true, kPrivate, kNotLoaded), "nor in a private window without the blocker");
  Check(SettingsShowsSwitches(true) && !SettingsShowsSwitches(false), "Settings shows the two switches only where the blocker is loaded");
  Check(BlockingUnavailableNote() == u"Blocking is not available on this computer.", "and says so in plain words where it is not");
  Check(ShieldTooltip(true) != ShieldTooltip(false), "the shield's tooltip says which state it is in");
  Check(ShieldAccessibleValue("example.com", true) == u"Blocking is off for example.com" && ShieldAccessibleValue("example.com", false) == u"Blocking is on for example.com",
        "a screen reader hears the state and the site");

  // The bubble and the command.
  Check(BubbleTitle("example.com") == u"Blocking on example.com", "the bubble is titled Blocking on <site>");
  Check(BubbleSwitchLabel() == u"Block ads, trackers and cookie banners", "the bubble's switch is one switch for the three");
  Check(BubbleNote() == u"Only Crescent's blocking. Extensions you installed keep working on this site.", "the bubble says it is Crescent's blocking only");
  Check(SiteCommandTitle(false) == u"Turn Off Blocking on This Site" && SiteCommandTitle(true) == u"Turn On Blocking on This Site", "the command names what it will do");
  Check(SiteCommandAvailable(page, true, false, kNormal, kLoaded) && !SiteCommandAvailable(page, false, false, kNormal, kLoaded) &&
            !SiteCommandAvailable(GURL("about:blank"), true, true, kNormal, kLoaded),
        "the command is offered where the shield shows");
  Check(!SiteCommandAvailable(page, true, true, kPrivate, kLoaded), "the command is not offered in a private window");
  Check(!SiteCommandAvailable(page, true, true, kNormal, kNotLoaded), "the command is not offered where the blocker is not loaded");

  // Who may change the list.
  Check(ActorMayChangeBlocking(BlockingActor::kUser), "the user may change blocking");
  Check(!ActorMayChangeBlocking(BlockingActor::kImport) && !ActorMayChangeBlocking(BlockingActor::kSync) && !ActorMayChangeBlocking(BlockingActor::kScript),
        "an import, a sync and a script may not (deny by default, as the command layer's policy)");
  {
    std::vector<std::string> list = {"a.example"};
    Check(SetSiteOffBy(list, "b.example", true, BlockingActor::kUser) == SiteChange::kChanged && list.size() == 2, "the user's change is made");
    Check(SetSiteOffBy(list, "c.example", true, BlockingActor::kScript) == SiteChange::kRefused && SetSiteOffBy(list, "a.example", false, BlockingActor::kSync) == SiteChange::kRefused &&
              SetSiteOffBy(list, "c.example", true, BlockingActor::kImport) == SiteChange::kRefused && list.size() == 2,
          "another actor's change is refused and the list is left as it was");
  }

  // What the extension is told.
  {
    const base::DictValue on = MirrorValue(true, true, {}, "run1", 7);
    Check(on.FindInt("v").value_or(0) == 1, "the mirror has a version");
    Check(on.FindString("session") && *on.FindString("session") == "run1" && on.FindInt("seq").value_or(0) == 7, "and the run that wrote it and the number of the write, which the extension writes back");
    Check(on.FindBool("adsAndTrackers").value_or(false) && on.FindBool("cookieBanners").value_or(false), "both switches on are told as on");
    const base::DictValue off = MirrorValue(false, true, {"b.example", "a.example", "a.example", "bad key"}, "run1", 8);
    Check(off.FindBool("adsAndTrackers").has_value() && !*off.FindBool("adsAndTrackers"), "a switch that is off is told as off, not left out");
    Check(off.FindBool("cookieBanners").value_or(false), "the other switch is unaffected");
    const base::ListValue* told = off.FindList("sitesOff");
    Check(told && told->size() == 2 && (*told)[0].GetString() == "a.example" && (*told)[1].GetString() == "b.example", "the sites are told sorted, once each, as keys only");
    const std::optional<std::string> json = base::WriteJson(off);
    Check(json && json->find("example.com") == std::string::npos && json->find("sitesOff") != std::string::npos, "the mirror carries only the sites listed");
  }

  std::cout << g_checks << " checks, " << g_failures << " failures" << std::endl;
  return g_failures == 0 ? 0 : 1;
}
