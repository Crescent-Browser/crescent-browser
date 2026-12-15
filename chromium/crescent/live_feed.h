// Copyright 2026 Crescent Authors. MIT License.
// A Live Folder's feed (crescent/live_folders.cc), read from the parsed XML: RSS 2.0 (<rss><channel><item>) and Atom
// (<feed><entry>). Pure; tested in sidebar_policy_smoke.
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "base/strings/string_util.h"
#include "base/values.h"
#include "services/data_decoder/public/cpp/safe_xml_parser.h"
#include "url/gurl.h"

namespace crescent {

struct FeedItem {
  std::string title, url;
};

struct Feed {
  std::string title;
  std::vector<FeedItem> items;
};

inline std::string FeedText(const base::Value* element) {
  std::string text;
  if (element) data_decoder::GetXmlElementText(*element, &text);
  base::TrimWhitespaceASCII(text, base::TRIM_ALL, &text);
  return text;
}

// The feed's items that are web pages (no user name or password in the address), the first `limit` of them; nothing when
// the document isn't a feed. The two are different: a feed without items empties its folder, while a well-formed reply
// that is something else (an error or sign-in page served as XML) says nothing about what the feed holds.
inline std::optional<Feed> ReadFeed(const base::Value& root, size_t limit) {
  std::string tag;
  if (!data_decoder::GetXmlElementTagName(root, &tag)) return std::nullopt;
  Feed feed;
  std::vector<const base::Value*> entries;
  if (tag == "rss") {
    const auto* channel = data_decoder::GetXmlElementChildWithTag(root, "channel");
    if (!channel) return std::nullopt;
    feed.title = FeedText(data_decoder::GetXmlElementChildWithTag(*channel, "title"));
    data_decoder::GetAllXmlElementChildrenWithTag(*channel, "item", &entries);
    for (const auto* entry : entries) {
      feed.items.push_back({FeedText(data_decoder::GetXmlElementChildWithTag(*entry, "title")),
                            FeedText(data_decoder::GetXmlElementChildWithTag(*entry, "link"))});
    }
  } else if (tag == "feed") {
    feed.title = FeedText(data_decoder::GetXmlElementChildWithTag(root, "title"));
    data_decoder::GetAllXmlElementChildrenWithTag(root, "entry", &entries);
    for (const auto* entry : entries) {
      std::vector<const base::Value*> links;
      data_decoder::GetAllXmlElementChildrenWithTag(*entry, "link", &links);
      std::string url;
      for (const auto* link : links) {
        const auto rel = data_decoder::GetXmlElementAttribute(*link, "rel");
        if (rel.empty() || rel == "alternate") {
          url = data_decoder::GetXmlElementAttribute(*link, "href");
          break;
        }
      }
      feed.items.push_back({FeedText(data_decoder::GetXmlElementChildWithTag(*entry, "title")), url});
    }
  } else {
    return std::nullopt;
  }
  std::erase_if(feed.items, [](const FeedItem& item) {
    const GURL url(item.url);
    return !url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || url.has_username() || url.has_password();
  });
  if (feed.items.size() > limit) feed.items.resize(limit);
  return feed;
}

}  // namespace crescent
