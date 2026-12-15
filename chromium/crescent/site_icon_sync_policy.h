// Copyright 2026 Crescent Authors. MIT License.
// The choices site icon sync makes that do not need the browser (SPEC 6.12, native/core/sync/icon_sync.h): which pages a computer keeps, what keys they are looked up under, where a received
// picture is stored, when a picture is taken at all, and what a pass remembers. Header only, with synthetic values in mac_sync_smoke.cc.
#ifndef CRESCENT_SITE_ICON_SYNC_POLICY_H_
#define CRESCENT_SITE_ICON_SYNC_POLICY_H_

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <native/core/sync/bytes.h>
#include <native/core/sync/crypto.h>
#include <native/core/sync/icon_sync.h>
#include <native/core/sync/publisher.h>

#include "crescent/phone_sync_collect.h"

namespace crescent::site_icons {

// Every received picture is stored under one icon address per image, never the page's own: the next real visit to the page declares its own icon and replaces this one (SPEC 6.12).
inline constexpr char kSyncedIconUrlPrefix[] = "crescent-sync-icon://";
inline std::string SyncedIconUrl(const std::string& img) { return std::string(kSyncedIconUrlPrefix) + img; }
inline bool IsSyncedIconUrl(std::string_view url) { return url.substr(0, sizeof(kSyncedIconUrlPrefix) - 1) == kSyncedIconUrlPrefix; }

// How many pages one pass looks at in the icon store, and how long a pass may take before it is given up.
inline constexpr size_t kMaxPagesPerPass = 4096;
inline constexpr int64_t kPassTimeoutMs = 2 * 60 * 1000;
// A pass that finds the vault's icon records and this computer's pages as the last one left them looks no further, until this long has passed (a page visited meanwhile has a new icon of its own).
inline constexpr int64_t kFullLookEveryMs = 10 * 60 * 1000;

// A page this computer keeps (a pin of a Space or a folder, or a Favorite) in a Profile it syncs.
struct KeptPage {
  std::string node;     // the node's id in the browser's snapshot
  std::string profile;  // the Profile's id in the vault (crescent.profile_id)
  std::string url;      // the address as the browser holds it
};

// The pages of a snapshot that can have an icon record: the pins whose Profile is known and whose address is an http or https page (SPEC 6.12). Today tabs, the Archive and the Trash are not in
// a snapshot at all. In the snapshot's order, at most kMaxPagesPerPass.
inline std::vector<KeptPage> KeptPages(const crescent::sync::PublishSnapshot& snapshot) {
  std::vector<KeptPage> pages;
  const std::map<std::string, std::string> profile_of = phone_sync::ProfilesOfNodes(snapshot);
  for (const crescent::sync::PublishNode& node : snapshot.nodes) {
    if (node.type != "pin" || pages.size() >= kMaxPagesPerPass) continue;
    const auto profile = profile_of.find(node.id);
    if (profile == profile_of.end() || !crescent::sync::CanonicalIconUrl(node.url)) continue;
    pages.push_back({node.id, profile->second, node.url});
  }
  return pages;
}

// The keys a page is looked up under: the address the browser holds it under, then any other spelling it is given (the address as the vault has it); the first is where a new mapping is written.
// Empty keys and repeats are left out.
inline std::vector<std::string> PageKeys(const crescent::sync::Crypto& crypto, const std::string& profile, const std::vector<std::string>& urls) {
  std::vector<std::string> keys;
  for (const std::string& url : urls) {
    const std::string key = crescent::sync::IconPageKey(crypto, profile, url);
    if (key.empty()) continue;
    bool seen = false;
    for (const std::string& have : keys) seen = seen || have == key;
    if (!seen) keys.push_back(key);
  }
  return keys;
}

// The addresses a received picture is offered to the icon store for: the page's address as the browser holds it and, when that has a fragment, the same without it (a page that was opened
// on a section of itself, which the icon store keeps as another address). Each is its own call of FaviconService::SetOnDemandFavicons, which the icon store's backend answers with no write
// when that address has an icon already (of this type, or any that is not expired), checked in the same task that writes: a page that was visited after the lookup, and a fragment-less
// address that has an icon of its own, are never overwritten.
inline std::vector<std::string> MergeTargets(const std::string& url) {
  std::vector<std::string> targets = {url};
  if (const size_t hash = url.find('#'); hash != std::string::npos) targets.push_back(url.substr(0, hash));
  return targets;
}

// The picture a page should be given from the vault's records, or none: not when the icon store has an icon for the page already (never overwritten), not without a live mapping to a live
// image, and not a picture this session has already found that the sandbox cannot decode (`failed_images`, by image id: it would fail the same way again every pass). The bytes are not
// decoded yet: the sandbox does that.
struct Received {
  std::string img;
  crescent::sync::Bytes png;
};
inline std::optional<Received> PictureToReceive(const crescent::sync::IconRecords& records, const std::vector<std::string>& keys, bool store_has_icon, const std::set<std::string>& failed_images = {}) {
  if (store_has_icon) return std::nullopt;
  std::string img;
  const crescent::sync::IconImageRecord* image = crescent::sync::IconFor(records, keys, &img);
  if (!image || failed_images.count(img) > 0) return std::nullopt;
  return Received{img, image->png};
}

// The pictures of a batch the sandbox answered that did not come back (`sent`: their image ids; `decoded`: the ids it returned as 32 x 32). Only an answer counts: a sandbox that timed out or
// went away says nothing of the pictures it had not got to.
inline std::vector<std::string> UndecodableImages(const std::vector<std::string>& sent, const std::set<std::string>& decoded) {
  std::vector<std::string> failed;
  for (const std::string& img : sent) {
    if (decoded.count(img) == 0) failed.push_back(img);
  }
  return failed;
}

// An icon of a page is only taken from the icon store when its largest stored picture is at least 32 pixels across: from a computer that has only a 1x picture (16 pixels) a receiver would
// have to enlarge it, and every other computer would show a blurred icon for it (SPEC 6.12).
inline constexpr int kMinSourcePixels = 32;
inline bool SourceIsSharp(int width_px, int height_px) { return width_px >= kMinSourcePixels && height_px >= kMinSourcePixels; }

// What the pass has to look up in the icon store: every page, but not those it settled before (the store has an icon and the vault a live mapping) while the vault still has that mapping.
inline std::vector<size_t> PagesToLookUp(const std::vector<std::vector<std::string>>& keys_of_pages, const std::set<std::string>& settled_first_keys, const crescent::sync::IconRecords& records) {
  std::vector<size_t> lookups;
  for (size_t i = 0; i < keys_of_pages.size(); ++i) {
    const std::vector<std::string>& keys = keys_of_pages[i];
    if (keys.empty()) continue;
    const bool settled = settled_first_keys.count(keys.front()) > 0 && crescent::sync::IconFor(records, keys) != nullptr;
    if (!settled) lookups.push_back(i);
  }
  return lookups;
}

// What a pass compares with the last: the icon records and this computer's waiting icon commands, and nothing else of the vault's answer (its size and the pages the Hub keeps change with
// every edit, and none of that changes what a pass would do with the pictures). The text is made from what was read (kind, keys, the image a page names, the rows' sizes), in key order, for the
// host to hash.
inline std::string RecordsFingerprint(const crescent::sync::IconRecords& records) {
  std::string text;
  for (const auto& [img, image] : records.images) text += "i " + img + " " + std::to_string(static_cast<int>(image.kind)) + " " + std::to_string(image.row_bytes) + "\n";
  for (const auto& [page, record] : records.pages) text += "p " + page + " " + std::to_string(static_cast<int>(record.kind)) + " " + record.img + " " + std::to_string(record.row_bytes) + "\n";
  for (const std::string& key : records.queued) text += "q " + key + "\n";
  return text;
}

// Whether this pass has anything new to look at: the icon records and the pages are as the last complete pass left them, and the last look at everything was not long ago.
struct LastLook {
  uint64_t records_key = 0, pages_key = 0;
  int64_t at_ms = -1;
};
// The look at everything that is made every kFullLookEveryMs whatever has changed: nothing a pass has settled is trusted past it.
inline bool FullLookDue(int64_t last_full_look_ms, int64_t now_ms) { return last_full_look_ms < 0 || now_ms < last_full_look_ms || now_ms - last_full_look_ms >= kFullLookEveryMs; }
inline bool NothingNew(const LastLook& last, uint64_t records_key, uint64_t pages_key, int64_t now_ms) {
  return last.at_ms >= 0 && last.records_key == records_key && last.pages_key == pages_key && !FullLookDue(last.at_ms, now_ms);
}

// What the Hub computer remembers between runs of its clean-up (a file in the user data directory): when each record was first seen unreferenced is only worth anything while the passes
// that saw it were close together. A gap of more than kMemoryGapMs (the Hub was elsewhere and came back, the browser was not run, the clock went back, or a file with no pass time) means a
// record may have been referenced and unreferenced again in between, so nothing remembered counts and the grace period starts again. The time of the last pass is saved at most every
// kPassSaveEveryMs, which is far under the gap.
inline constexpr int64_t kMemoryGapMs = 2LL * 24 * 3600 * 1000;
inline constexpr int64_t kPassSaveEveryMs = 3600LL * 1000;
struct MemoryUpkeep {
  bool drop_since = false;  // forget when each record was first seen unreferenced
  bool save = false;        // write the memory (the time of this pass, and the dropped records)
};
inline MemoryUpkeep UpkeepOfMemory(int64_t last_pass_ms, bool has_since, int64_t now_ms) {
  MemoryUpkeep upkeep;
  const bool known = last_pass_ms > 0 && now_ms >= last_pass_ms;
  upkeep.drop_since = has_since && (!known || now_ms - last_pass_ms > kMemoryGapMs);
  upkeep.save = upkeep.drop_since || !known || now_ms - last_pass_ms >= kPassSaveEveryMs;
  return upkeep;
}

}  // namespace crescent::site_icons

#endif  // CRESCENT_SITE_ICON_SYNC_POLICY_H_
