// Copyright 2026 Crescent Authors. MIT License.
// Blocking ads, trackers and cookie banners on the computer (docs/plans/content-blocking-desktop.md, D2 and D4): the rules that do not need a browser, so that
// content_blocking_smoke tests them. Nothing here reads a preference, an address bar or the network, and nothing is recorded or sent.
//
// - Two switches for the whole browser, both on by default, in Arc's words: "Block Ads & Trackers" and "Block Cookie Banners" (with Arc's caution under the
//   second). One setting for every Profile on this computer, kept in local state.
// - A list of sites with blocking off, per Profile. The key of a site is its host, lowercase, without a leading "www.", as the phone keys it. Only http and https pages
//   have one. A site that is off is off with every host under it (example.com covers shop.example.com): the blocking pack knows no narrower rule, and the two blockers
//   and the shield must agree. Except where the hosts under it are other people's (IsNarrowSite): gov.uk, the key of www.gov.uk, is not all of the government. The phone covers
//   the exact host only. The list holds at most kMaxSitesOff sites, is sorted, has no duplicates, and is emptied when the Profile's browsing data is cleared for all
//   time (history, or cookies and other site data) *of web origins*: a clear that names only extension origins (an extension holding the browsing-data permission can
//   ask for that) does not touch it. Deleting a Profile deletes its folder, and the list with it.
// - The shield in the page bar shows only on an http or https page of a normal (not private) window, only while at least one switch is on, and only where the
//   built-in blocker is loaded and enabled in the Profile (a build or a Profile without it must not promise protection); it is slashed while the site is off. A private
//   window offers none: nothing a private window does is kept, and a list of sites is a record of where a person browses. Settings says so in words where the blocker
//   is not there.
// - Only the person changes the list (the shield's switch, the command): the actor the change names must be the user. An import, a sync or a script is refused, as the
//   command layer's policy refuses them settings (native/core/command/policy.h: deny by default). The browser has no executor for the command layer yet, so nothing is
//   journaled; the actor is carried to the one function that makes the change, so a journal can record it when the executors exist.
// - What the browser tells the built-in extension: {v, adsAndTrackers, cookieBanners, sitesOff}. A switch off or a site off is always sent as such, so the
//   extension never has to guess.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "base/json/json_writer.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "net/base/registry_controlled_domains/registry_controlled_domain.h"
#include "url/gurl.h"

namespace crescent {

// Preference names. The two switches are local state; the list is a Profile preference.
inline constexpr char kBlockAdsAndTrackersPref[] = "crescent.content_blocking.ads_and_trackers";
inline constexpr char kBlockCookieBannersPref[] = "crescent.content_blocking.cookie_banners";
inline constexpr char kBlockingSitesOffPref[] = "crescent.content_blocking.sites_off";
// Whether the blocking pack stopped ads and trackers in this Profile when it was last known (blocking_handover.h). Not a choice of the person's.
inline constexpr char kBlockingPackBlocksPref[] = "crescent.content_blocking.pack_blocks";

// The most sites one Profile's list holds (one regular expression each in the extension's rules; Chromium allows 1,000 in all).
inline constexpr size_t kMaxSitesOff = 500;

// The built-in extension's id, from the public key in its manifest (chromium/crescent/content_blocking/extension/manifest.json).
inline constexpr char kBlockingExtensionId[] = "hfipjdgedlmlcedooenenamigjaejjog";
// The key under which the mirror is written in the extension's chrome.storage.local, and the one the extension writes back when a pass is done: {session, seq} of the
// write it applied (the mirror writes both into every change).
inline constexpr char kBlockingMirrorKey[] = "crescentBlocking";
inline constexpr char kBlockingAckKey[] = "crescentBlockingAck";

inline std::u16string BlockAdsAndTrackersTitle() { return u"Block Ads & Trackers"; }
inline std::u16string BlockCookieBannersTitle() { return u"Block Cookie Banners"; }
// Arc's caution, shown under the second switch.
inline std::u16string BlockCookieBannersCaution() { return u"Blocking cookie banners may cause pages to load incorrectly."; }
inline std::u16string BlockingSettingsScope() { return u"Applies to every Profile on this computer. To turn blocking off for one site, use the shield in its address bar."; }

// A key as read back from a preference: only what SiteKey could have written. A hand-edited or damaged entry is not used.
inline bool IsSiteKey(const std::string& key) {
  if (key.empty() || key.size() > 253) return false;
  if (key != base::ToLowerASCII(key) || base::StartsWith(key, "www.")) return false;
  for (char c : key) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_';
    if (!ok) return false;
  }
  return key.front() != '.' && key.back() != '.' && key.find("..") == std::string::npos;
}

// The key of a page: its exact host, lowercase, without a leading "www.". None for a page that is not http or https, or has no host.
inline std::optional<std::string> SiteKey(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || !url.has_host()) return std::nullopt;
  std::string host = base::ToLowerASCII(url.host());  // GURL already gives the lowercase, ASCII (punycode) form
  if (host.size() > 4 && base::StartsWith(host, "www.")) host.erase(0, 4);
  if (!IsSiteKey(host)) return std::nullopt;  // an IPv6 address has no key: the extension's rules name hosts, not brackets
  return host;
}

inline std::optional<std::string> SiteKeyForSpec(const std::string& spec) { return SiteKey(GURL(spec)); }

// The list after reading it back: the usable keys, sorted, once each, and no more than the cap.
inline std::vector<std::string> NormalizeSitesOff(const std::vector<std::string>& stored) {
  std::vector<std::string> sites;
  for (const std::string& key : stored) {
    if (IsSiteKey(key)) sites.push_back(key);
  }
  std::sort(sites.begin(), sites.end());
  sites.erase(std::unique(sites.begin(), sites.end()), sites.end());
  if (sites.size() > kMaxSitesOff) sites.resize(kMaxSitesOff);
  return sites;
}

// A registry, under which anybody may have a site ("gov.uk", "github.io"). Chromium's lookup insists on a proper host name; what a damaged preference holds is not one.
inline bool IsRegistry(const std::string& site) {
  const GURL url("http://" + site);
  return url.is_valid() && url.host() == site && !url.HostIsIPAddress() &&
         net::registry_controlled_domains::HostIsRegistryIdentifier(site, net::registry_controlled_domains::INCLUDE_PRIVATE_REGISTRIES);
}

// A site that covers itself (and its "www." form) and nothing under it: a registry, or a name without a dot. Not localhost, all of which is this computer.
inline bool IsNarrowSite(const std::string& site) { return site != "localhost" && (site.find('.') == std::string::npos || IsRegistry(site)); }

// Can the blocking pack leave this site alone, and only it? It covers every host under a site. While the list has a site that it cannot, the blocker in the app does the work in
// the Profile. ("all-urls", its word for everything, is a name without a dot.)
inline bool PackCanLeaveSiteAlone(const std::string& site) { return !IsNarrowSite(site); }

// Whether `site` is `host` or a host above it ("example.com" covers "shop.example.com", never "badexample.com").
inline bool SiteCovers(const std::string& site, const std::string& host) {
  return host == site || (host.size() > site.size() && host[host.size() - site.size() - 1] == '.' && base::EndsWith(host, site) && !IsNarrowSite(site));
}

// The entry of the list that turns blocking off for a host: the host's own, or that of a host above it. The widest when there are several.
inline std::optional<std::string> CoveringSiteOff(const std::vector<std::string>& sites, const std::string& key) {
  std::optional<std::string> widest;
  for (const std::string& site : sites) {
    if (SiteCovers(site, key) && (!widest || site.size() < widest->size())) widest = site;
  }
  return widest;
}

inline bool SiteIsOff(const std::vector<std::string>& sites, const std::string& key) { return CoveringSiteOff(sites, key).has_value(); }

// Who makes a change (the command layer's actor types).
enum class BlockingActor { kUser, kImport, kSync, kScript };
inline bool ActorMayChangeBlocking(BlockingActor actor) { return actor == BlockingActor::kUser; }

enum class SiteChange { kChanged, kUnchanged, kFull, kRefused };

// Turn blocking off for a site (it joins the list) or on again (every entry that covers it leaves, so blocking is on for the page the person is looking at). The list stays
// normalized. `kRefused`: not the person's change.
inline SiteChange SetSiteOff(std::vector<std::string>& sites, const std::string& key, bool off) {
  if (!IsSiteKey(key)) return SiteChange::kUnchanged;
  if (off == SiteIsOff(sites, key)) return SiteChange::kUnchanged;
  if (off) {
    if (sites.size() >= kMaxSitesOff) return SiteChange::kFull;
    sites.insert(std::upper_bound(sites.begin(), sites.end(), key), key);
  } else {
    std::erase_if(sites, [&key](const std::string& site) { return SiteCovers(site, key); });
  }
  return SiteChange::kChanged;
}

// The same as the person's change: refused for any other actor, and the list is left as it is.
inline SiteChange SetSiteOffBy(std::vector<std::string>& sites, const std::string& key, bool off, BlockingActor actor) {
  if (!ActorMayChangeBlocking(actor)) return SiteChange::kRefused;
  return SetSiteOff(sites, key, off);
}

// The origin types of a clearing of browsing data (the browser's own bit values, pinned by static_asserts where the clearing hook uses them): unprotected and protected
// web origins. Extension origins are a bit of their own; a clear that names only those is not about where the person browses.
inline constexpr uint64_t kOriginTypeUnprotectedWeb = 1 << 0;
inline constexpr uint64_t kOriginTypeProtectedWeb = 1 << 1;
inline constexpr uint64_t kOriginTypeWeb = kOriginTypeUnprotectedWeb | kOriginTypeProtectedWeb;

// Is the list emptied by this clearing of browsing data? Yes when the person clears, from all time and for every site, what shows where they browse: history (the browser
// deletes history whatever the origin types of the clearing say, and Chrome's Settings page gives a clearing of history alone an origin mask of 0), or cookies and other site
// data (Settings gives that the unprotected-web bit, 1) of web origins. A clear of site data that names only extension origins (an extension with the browsing-data
// permission can ask for that) leaves it, as does one of one day, of downloads only, or of cached files.
inline bool ClearingEmptiesSitesOff(bool removes_history, bool removes_site_data, bool all_time, uint64_t origin_type_mask) {
  return all_time && (removes_history || (removes_site_data && (origin_type_mask & kOriginTypeWeb) != 0));
}

// The list follows the data, not one entry point. Besides the Clear Browsing Data dialog (above), data is deleted by the history service itself (`chrome.history.deleteAll()`, the
// dialog's history, an extension's deleteRange), and by Site Settings, which clears each site group and each site's data separately ("Delete all data" is one clear for every group
// on the page). What each removes from the list:
//  - a deletion of ALL history (every URL, not one of a few, and not the automatic expiry of old entries) empties it;
//  - the data of a site group (Site Settings groups hosts by eTLD+1) removes every host of the group: the eTLD+1 itself and every host under it;
//  - the data of one site (its Site Settings details page) removes that host.
// A site in the list that Site Settings shows no data for is not in any group it deletes, so "Delete all data" leaves it: its data was not there to delete.
inline bool HistoryDeletionEmptiesSitesOff(bool all_history, bool restricted_to_some_urls, bool from_expiration) {
  return all_history && !restricted_to_some_urls && !from_expiration;
}

enum class DataClear { kHost, kGroup };

// How Site Settings groups hosts: the registrable domain of a host (private registries included, so `tenant.s3.amazonaws.com` is a group of its own and `amazonaws.com` another),
// or the host itself if it has none (`www.gov.uk`: gov.uk is a registry, so Site Settings' group for it is `www.gov.uk`). Injected: the browser passes Chromium's own function
// (site_settings_handler.cc, GetEtldPlusOneForHost), the policy smoke passes the same call and a table.
using SiteGroupOf = std::function<std::string(const std::string& host)>;

// The list after a clear of the data of one host (`name`: a host as the browser names it, with or without "www." or a port) or of a site group (`name`: the group Site Settings
// sends, as `group_of` gives it). A stored key is the exact host WITHOUT a leading "www.", but the page that was visited may have had one, so the group of a key is judged under both
// spellings: the key and "www." + the key. Which spelling the person visited is not on record; a group that holds either is the group of the key.
inline std::vector<std::string> SitesOffAfterClear(const std::vector<std::string>& sites, DataClear kind, const std::string& name, const SiteGroupOf& group_of) {
  std::string key = base::ToLowerASCII(name);
  if (kind == DataClear::kHost) {
    if (const size_t colon = key.find(':'); colon != std::string::npos && key.front() != '[') key.erase(colon);
    if (key.size() > 4 && base::StartsWith(key, "www.")) key.erase(0, 4);
  }
  const auto grouped = [&group_of](const std::string& host) {
    std::string group = group_of(host);
    return group.empty() ? host : group;
  };
  std::vector<std::string> left;
  for (const std::string& site : NormalizeSitesOff(sites)) {
    bool removed = false;
    if (kind == DataClear::kHost) {
      removed = site == key;
    } else {
      removed = grouped(site) == key || grouped("www." + site) == key;
    }
    if (!removed) left.push_back(site);
  }
  return left;
}

// The shield: shown on an http or https page of a normal window while at least one switch is on, where the built-in blocker is loaded and enabled in the Profile.
inline bool ShieldVisible(const GURL& url, bool ads_and_trackers, bool cookie_banners, bool private_window, bool blocker_available) {
  return blocker_available && !private_window && SiteKey(url).has_value() && (ads_and_trackers || cookie_banners);
}

// What Settings says in place of the two switches where the blocker is not loaded (a build that does not ship it, a Profile that does not run it).
inline std::u16string BlockingUnavailableNote() { return u"Blocking is not available on this computer."; }
inline bool SettingsShowsSwitches(bool blocker_available) { return blocker_available; }

inline std::u16string ShieldTooltip(bool site_off) { return site_off ? u"Blocking is off on this site" : u"Blocking is on for this site"; }
inline std::u16string ShieldAccessibleValue(const std::string& key, bool site_off) {
  const std::u16string host(key.begin(), key.end());
  return (site_off ? u"Blocking is off for " : u"Blocking is on for ") + host;
}

// The bubble.
inline std::u16string BubbleTitle(const std::string& key) { return u"Blocking on " + std::u16string(key.begin(), key.end()); }
inline std::u16string BubbleSwitchLabel() { return u"Block ads, trackers and cookie banners"; }
inline std::u16string BubbleNote() { return u"Only Crescent's blocking. Extensions you installed keep working on this site."; }

// The command (command bar and menus): one command that names what it will do.
inline std::u16string SiteCommandTitle(bool site_off) { return site_off ? u"Turn On Blocking on This Site" : u"Turn Off Blocking on This Site"; }
// The command is offered only where the shield would show.
inline bool SiteCommandAvailable(const GURL& url, bool ads_and_trackers, bool cookie_banners, bool private_window, bool blocker_available) {
  return ShieldVisible(url, ads_and_trackers, cookie_banners, private_window, blocker_available);
}

// Turning blocking back on for a site reloads its page, but only when the extension says the change has taken effect: the exception that let the page through must be gone
// from the rules before the reload asks for anything. The browser writes {session, seq} with every change; the extension writes the same pair back when a pass that applied
// it is done. A request to reload is satisfied only by an acknowledgment of the LATEST write (not of its own: a later toggle may have changed the rules again), it is cancelled
// by a newer request for the same page, it is dropped if the page has become another document, and it ends at kReloadWaitMs whatever arrives then: the page is reloaded on the
// acknowledgment, never before it, and not at all if none comes in time (it stays as it was shown).
inline constexpr int kReloadWaitMs = 3000;   // how long the browser waits for the acknowledgment
inline constexpr int kReloadPollMs = 100;    // how often it looks

// Does the acknowledgment name this change or a later one of the same run of the browser? (A number from an earlier run says nothing.)
inline bool ChangeAcknowledged(const std::string& session, int required_seq, const std::optional<std::string>& acked_session, std::optional<int> acked_seq) {
  return !session.empty() && acked_session.has_value() && *acked_session == session && acked_seq.has_value() && *acked_seq >= required_seq;
}

// What a request to reload captured when it was made, and, in the same terms, what its page shows now: `generation` is the number of the request (each toggle for a page takes
// the next; now: the latest), `entry_id` and `committed_url` name the document on show, `navigation` counts the main-frame navigations that started or finished, and `navigating`
// (now only) says one is pending.
struct ReloadPage {
  int generation = 0;
  int entry_id = 0;
  int navigation = 0;
  std::string committed_url;
  bool navigating = false;
};

enum class ReloadStep { kWait, kReload, kGiveUp };
// `request` is what was captured, `now` what the page shows; `latest_session` and `latest_seq` are the last write the browser made (any: a later toggle, a switch); `acked_*` what
// the extension has acknowledged; `waited_ms` the time since the request. A reload is for the same document at the same navigation, and nothing else: if the page has another
// pending navigation (a slow page being loaded: Reload() would discard it and reload the old page), another document, another navigation count or a newer request, it gives up.
inline ReloadStep NextReloadStep(const ReloadPage& request, const ReloadPage& now, const std::string& latest_session, int latest_seq, const std::optional<std::string>& acked_session,
                                 std::optional<int> acked_seq, int waited_ms) {
  if (request.generation != now.generation) return ReloadStep::kGiveUp;       // a newer toggle for this page took over
  if (now.navigating) return ReloadStep::kGiveUp;                             // the page is going somewhere else
  if (request.entry_id != now.entry_id || request.committed_url != now.committed_url) return ReloadStep::kGiveUp;   // another document
  if (request.navigation != now.navigation) return ReloadStep::kGiveUp;       // a navigation started or finished since (the entry id can be reused)
  if (waited_ms >= kReloadWaitMs) return ReloadStep::kGiveUp;                 // out of time, whatever has arrived since
  return ChangeAcknowledged(latest_session, latest_seq, acked_session, acked_seq) ? ReloadStep::kReload : ReloadStep::kWait;
}

// Settings' Privacy page (the fourth of the sidebar) is the one that shows the two switches, or says there is no blocker: when the blocker loads or unloads it is rebuilt, if it is the page on show.
inline constexpr size_t kSettingsPrivacySection = 3;
inline bool BlockingAvailabilityRebuildsSection(size_t section) { return section == kSettingsPrivacySection; }

// What the browser writes into the built-in extension's chrome.storage.local, as JSON (the extension reads it as an object): the state, the run of the browser that wrote it and
// the number of the write.
inline base::DictValue MirrorValue(bool ads_and_trackers, bool cookie_banners, const std::vector<std::string>& sites_off, const std::string& session, int seq) {
  base::ListValue sites, narrow;
  for (const std::string& key : NormalizeSitesOff(sites_off)) {
    sites.Append(key);
    if (IsNarrowSite(key)) narrow.Append(key);
  }
  base::DictValue value;
  value.Set("v", 1);
  value.Set("adsAndTrackers", ads_and_trackers);
  value.Set("cookieBanners", cookie_banners);
  value.Set("sitesOff", std::move(sites));
  value.Set("narrowSites", std::move(narrow));  // those of them that do not cover the hosts under them: the extension has no list of registries
  value.Set("session", session);
  value.Set("seq", seq);
  return value;
}

}  // namespace crescent
