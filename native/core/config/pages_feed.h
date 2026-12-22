// Copyright 2026 Crescent Authors. MIT License.
// A `feed` section's source (v0.2 step 7, row 22): RSS 2.0, Atom and JSON Feed, and the feed a web page names. Written for hostile input: it expands no entity but XML's
// five and numbers, refuses a document type with definitions of its own, never reaches for another document, and bounds depth, elements, items and every text. All text
// that comes out is one line of plain text, and every address is http or https. Design: docs/plans/v0.2/themes-boosts-mods.md, B4.
//
// Pure, C++20, standard library only, no exceptions, no file I/O, no clock (the caller passes the time).
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace crescent::config {

inline constexpr size_t kMaxFetchBytes = 2u * 1024 * 1024;
inline constexpr size_t kMaxDiscoveryBytes = 256u * 1024;  // of a web page, looked at for the feed it names
inline constexpr int kMaxXmlDepth = 32;
inline constexpr size_t kMaxXmlElements = 100000;
inline constexpr size_t kMaxFetchedText = 200;  // bytes of a title

struct FeedEntry {
  std::string title;                  // never empty
  std::string url;                    // http or https; empty when the entry names none
  std::optional<int64_t> published;   // seconds since 1970 UTC; none when not said, not readable, or more than a day ahead of now
  bool operator==(const FeedEntry&) const = default;
};

struct Feed {
  bool ok = false;      // false: nothing of it is used; `problem` says why
  bool web_page = false;  // it is a web page and not a feed: FindFeedLink may find one
  std::string problem;
  std::string title;
  std::vector<FeedEntry> entries;  // in the feed's own order, at most `limit`
};

// `base_url` is the address the bytes came from, which relative links are read against.
Feed ReadFeed(std::string_view bytes, std::string_view base_url, size_t limit, int64_t now_seconds);

// The first <link rel="alternate" type="application/rss+xml|atom+xml|feed+json" href=…> of a web page, resolved against `base_url`; empty when there is none, or it is
// not an https address. Only the first kMaxDiscoveryBytes are looked at.
std::string FindFeedLink(std::string_view html, std::string_view base_url);

// `href` as an address, read against `base_url`; empty when it is not an http or https address with a host.
std::string ResolvePageLink(std::string_view base_url, std::string_view href);

// One line of plain text out of anything: controls, bidirectional controls and runs of space become one space, bytes that are not UTF-8 are dropped, and at most `max`
// bytes are kept, cut between characters.
std::string CleanFetchedText(std::string_view text, size_t max);

// An RFC 822 date ("Sat, 12 Dec 2026 08:00:00 +0800") as seconds since 1970 UTC.
std::optional<int64_t> ParseMailDate(std::string_view text);

}  // namespace crescent::config
