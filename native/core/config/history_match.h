// Copyright 2026 Crescent Authors. MIT License.
// The rules of the two features that read history (v0.2 step 7, row 23; docs/plans/v0.2/themes-boosts-mods.md, B2 "History" and B4 "History"): whether an entry of a feed
// has been opened (an `unwatched` section), which hosts an `unwatched` section reads, when the person's agreement for them stands, and the bounds of
// chrome.crescent.history. Nothing here reads history: the browser asks Chromium's and brings the addresses here.
//
// When is an entry opened? When the history holds an address with the same watch key. In doubt it is not. The key of an address:
//   * http and https only; no user name or password; no control character or space;
//   * the host in small letters, without a final dot and without a leading "www." (and, for YouTube, "m."); http and https are the same page, and so is the port 80 or
//     443 that goes with each;
//   * the path and the whole query as written. A query key that is not the video's name is kept, so an address with other tracking words is another one;
//   * the fragment is dropped, except one that starts "#/" or "#!", which some sites use to name the page;
//   * on youtube.com, youtu.be and their www. and m. names, a video is its id: /watch?v=ID (one v), /shorts/ID, /live/ID and youtu.be/ID are one video. In the
//     query, a percent-written letter, digit, "-", ".", "_" or "~" is the character itself, so "%76=ID" names v too.
// Redirects are not followed: an entry whose link sends the browser elsewhere is the link's own address, and history lists where a visit ended.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/pages_map.h"

namespace crescent::config {

// ---- unwatched ----

// The most addresses of one site that a section's comparison looks at, the newest first. An older visit is not seen, and the entry counts as not opened.
inline constexpr int kMaxUnwatchedHistory = 20000;

// The key of `url`; none when it is not an address that can be compared.
std::optional<std::string> WatchKey(std::string_view url);
// The host of an http or https address, in small letters, without a final dot; none for any other address.
std::optional<std::string> WebHost(std::string_view url);
// The site of a host: small letters, no final dot, no leading "www." (and no "m." before youtube.com).
std::string HistorySite(std::string_view host);
// The hosts whose history is read for a feed on `feed_host`, the addresses under each included: its site; for YouTube, "youtube.com" and "youtu.be". In byte order.
std::vector<std::string> HistorySitesFor(std::string_view feed_host);
// Every host the page's `unwatched` sections read, once each, in byte order. What the person agrees to.
std::vector<std::string> UnwatchedHistoryHosts(const PageFile& file);
// The agreement stands only for exactly the hosts the page reads now: not for more, not for fewer, and not for none.
bool HistoryAgreementStands(const std::vector<std::string>& agreed, const std::vector<std::string>& current);
// Whether the history of `url` was read, for a section that reads `sites`: its site is one of them. An entry on another site counts as not opened.
bool IsOnHistorySites(std::string_view url, const std::vector<std::string>& sites);

// ---- chrome.crescent.history ----

inline constexpr size_t kMaxModHistoryUrls = 200;       // history.visited
inline constexpr int kMaxModHistoryResults = 100;       // history.search, and its default
inline constexpr int kModHistoryDays = 90;              // no call reaches further back
inline constexpr size_t kMaxModHistoryText = 200;       // bytes of history.search's text
inline constexpr size_t kMaxModHistoryUrlBytes = 2048;  // of one address of history.visited
// The most visits of one site that a call looks through, the newest first: history.visited and history.search read the same ones.
inline constexpr int kMaxModHistoryRead = 5000;

// Whether `host` is `site` or a name under it. Both as WebHost gives them.
bool IsHostOrUnder(std::string_view host, std::string_view site);
// Whether an address may be asked about by a mod that names `history_hosts`: http or https, and its host is one of them or under one.
bool IsModHistoryAddress(std::string_view url, const std::vector<std::string>& history_hosts);

}  // namespace crescent::config
