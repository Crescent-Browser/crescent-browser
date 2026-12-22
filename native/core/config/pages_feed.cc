// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/pages_feed.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <utility>

#include "native/core/config/internal.h"  // DecodeAt, AppendUtf8, ValidUtf8
#include "native/core/config/jsonc.h"
#include "native/core/config/pages_map.h"  // ParsePageTime, kMaxPageAddressBytes
#include "native/core/config/pages_schedule.h"  // DaysFromCivil
#include "native/core/config/provider_rows.h"  // IsPlainWebAddress
#include "native/core/config/toml.h"

namespace crescent::config {

namespace {

constexpr size_t kMaxNodeText = 8 * 1024;  // of one element: a title, a link or a date is far shorter
constexpr size_t kMaxAttributes = 32;

bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

std::string LowerAscii(std::string_view text) {
  std::string lower(text);
  for (char& c : lower) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return lower;
}

std::string_view Trim(std::string_view text) {
  while (!text.empty() && IsSpace(text.front())) text.remove_prefix(1);
  while (!text.empty() && IsSpace(text.back())) text.remove_suffix(1);
  return text;
}

// ---- Entities ----

// `text` from the "&" on. The bytes used, and what they stand for appended to `out`; 0 when it is not one of XML's five or a number.
size_t ReadEntity(std::string_view text, std::string* out) {
  const size_t end = text.substr(0, 12).find(';');
  if (end == std::string_view::npos || end < 2) return 0;
  const std::string_view name = text.substr(1, end - 1);
  constexpr std::array<std::pair<std::string_view, char>, 5> kNamed = {{{"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}}};
  for (const auto& [word, c] : kNamed) {
    if (name == word) {
      *out += c;
      return end + 1;
    }
  }
  if (name.front() != '#') return 0;
  const bool hex = name.size() > 1 && (name[1] == 'x' || name[1] == 'X');
  const std::string_view digits = name.substr(hex ? 2 : 1);
  if (digits.empty()) return 0;
  uint32_t value = 0;
  for (const char c : digits) {
    int digit = -1;
    if (c >= '0' && c <= '9') digit = c - '0';
    if (hex && c >= 'a' && c <= 'f') digit = c - 'a' + 10;
    if (hex && c >= 'A' && c <= 'F') digit = c - 'A' + 10;
    if (digit < 0) return 0;
    value = value * (hex ? 16 : 10) + static_cast<uint32_t>(digit);
    if (value > 0x10FFFF) return 0;
  }
  if (value == 0 || (value >= 0xD800 && value <= 0xDFFF)) return 0;
  internal::AppendUtf8(out, value);
  return end + 1;
}

void AppendDecoded(std::string_view text, std::string* out) {
  for (size_t i = 0; i < text.size();) {
    if (text[i] == '&') {
      if (const size_t used = ReadEntity(text.substr(i), out); used != 0) {
        i += used;
        continue;
      }
    }
    *out += text[i++];
  }
}

// ---- Attributes, of XML and of HTML ----

struct Attribute {
  std::string name;  // lower case
  std::string value;
};

// The attributes after a tag's name, up to its ">" (not included in `text`). Unquoted values and names with no value are taken, as HTML has them.
std::vector<Attribute> ReadAttributes(std::string_view text) {
  std::vector<Attribute> attributes;
  size_t i = 0;
  while (i < text.size() && attributes.size() < kMaxAttributes) {
    while (i < text.size() && (IsSpace(text[i]) || text[i] == '/')) ++i;
    const size_t start = i;
    while (i < text.size() && !IsSpace(text[i]) && text[i] != '=' && text[i] != '/') ++i;
    if (i == start) {
      if (i < text.size()) ++i;
      continue;
    }
    Attribute attribute;
    attribute.name = LowerAscii(text.substr(start, i - start));
    while (i < text.size() && IsSpace(text[i])) ++i;
    if (i < text.size() && text[i] == '=') {
      ++i;
      while (i < text.size() && IsSpace(text[i])) ++i;
      std::string_view value;
      if (i < text.size() && (text[i] == '"' || text[i] == '\'')) {
        const size_t close = text.find(text[i], i + 1);
        value = text.substr(i + 1, close == std::string_view::npos ? close : close - i - 1);
        i = close == std::string_view::npos ? text.size() : close + 1;
      } else {
        const size_t from = i;
        while (i < text.size() && !IsSpace(text[i])) ++i;
        value = text.substr(from, i - from);
      }
      AppendDecoded(value.substr(0, kMaxNodeText), &attribute.value);
    }
    attributes.push_back(std::move(attribute));
  }
  return attributes;
}

std::string AttributeOf(const std::vector<Attribute>& attributes, std::string_view name) {
  for (const Attribute& attribute : attributes) {
    if (attribute.name == name) return attribute.value;
  }
  return std::string();
}

// The place of the ">" that closes the tag starting at `from`, past any quoted ">"; npos when there is none.
size_t TagEnd(std::string_view text, size_t from) {
  char quote = 0;
  for (size_t i = from; i < text.size(); ++i) {
    const char c = text[i];
    if (quote != 0) {
      if (c == quote) quote = 0;
    } else if (c == '"' || c == '\'') {
      quote = c;
    } else if (c == '>') {
      return i;
    }
  }
  return std::string_view::npos;
}

// ---- XML ----

struct Node {
  std::string name;
  std::vector<Attribute> attributes;
  std::string text;  // its own words and CDATA, decoded, without those of its elements
  std::vector<size_t> children;
};

// Every element of the document, the root first. Children are places in the same list, so nothing is freed by recursion.
struct Document {
  std::vector<Node> nodes;
  std::string problem;
};

void AddText(Node* node, std::string_view text) {
  if (node->text.size() < kMaxNodeText) node->text += text.substr(0, kMaxNodeText - node->text.size());
}

Document ReadXml(std::string_view text) {
  Document document;
  std::vector<size_t> open;
  bool closed_root = false;
  const auto fail = [&](const char* why) {
    document.nodes.clear();
    document.problem = why;
    return document;
  };
  size_t i = 0;
  while (i < text.size()) {
    if (text[i] != '<') {
      const size_t next = std::min(text.find('<', i), text.size());
      const std::string_view words = text.substr(i, next - i);
      i = next;
      if (open.empty()) {
        if (!Trim(words).empty()) return fail("is not XML");
        continue;
      }
      std::string decoded;
      AppendDecoded(words.substr(0, kMaxNodeText), &decoded);
      AddText(&document.nodes[open.back()], decoded);
      continue;
    }
    const std::string_view rest = text.substr(i);
    const auto skip = [&](std::string_view start, std::string_view end, std::string_view* inside) {
      const size_t at = text.find(end, i + start.size());
      if (at == std::string_view::npos) return false;
      if (inside) *inside = text.substr(i + start.size(), at - i - start.size());
      i = at + end.size();
      return true;
    };
    if (rest.starts_with("<?")) {
      if (!skip("<?", "?>", nullptr)) return fail("is cut short");
    } else if (rest.starts_with("<!--")) {
      if (!skip("<!--", "-->", nullptr)) return fail("is cut short");
    } else if (rest.starts_with("<![CDATA[")) {
      std::string_view inside;
      if (!skip("<![CDATA[", "]]>", &inside)) return fail("is cut short");
      if (!open.empty()) AddText(&document.nodes[open.back()], inside);
    } else if (rest.starts_with("<!")) {
      const size_t end = TagEnd(text, i);
      if (end == std::string_view::npos) return fail("is cut short");
      if (text.substr(i, end - i).find('[') != std::string_view::npos) return fail("has a document type with definitions of its own, which is not read");
      i = end + 1;
    } else if (rest.starts_with("</")) {
      const size_t end = text.find('>', i);
      if (end == std::string_view::npos) return fail("is cut short");
      const std::string_view name = Trim(text.substr(i + 2, end - i - 2));
      if (open.empty() || document.nodes[open.back()].name != name) return fail("is not well formed");
      open.pop_back();
      closed_root = open.empty();
      i = end + 1;
    } else {
      const size_t end = TagEnd(text, i);
      if (end == std::string_view::npos) return fail("is cut short");
      std::string_view tag = text.substr(i + 1, end - i - 1);
      const bool empty = tag.ends_with('/');
      if (empty) tag.remove_suffix(1);
      size_t length = 0;
      while (length < tag.size() && !IsSpace(tag[length])) ++length;
      if (length == 0 || closed_root) return fail("is not well formed");
      if (document.nodes.size() >= kMaxXmlElements) return fail("has too many elements");
      if (open.size() >= static_cast<size_t>(kMaxXmlDepth)) return fail("is nested too deeply");
      Node node;
      node.name = std::string(tag.substr(0, length));
      node.attributes = ReadAttributes(tag.substr(length));
      const size_t place = document.nodes.size();
      document.nodes.push_back(std::move(node));
      if (!open.empty()) document.nodes[open.back()].children.push_back(place);
      if (!empty) {
        open.push_back(place);
      } else if (open.empty()) {
        closed_root = true;
      }
      i = end + 1;
    }
  }
  if (document.nodes.empty()) return fail("is not XML");
  if (!open.empty()) return fail("is cut short");
  return document;
}

const Node* Child(const Document& document, const Node& node, std::string_view name) {
  for (const size_t child : node.children) {
    if (document.nodes[child].name == name) return &document.nodes[child];
  }
  return nullptr;
}

// Text that says it is HTML, as Atom's type="html": the tags go, and the entities of HTML that are also XML's are read.
std::string StripTags(std::string_view html) {
  std::string plain;
  bool inside = false;
  for (const char c : html) {
    if (c == '<') {
      inside = true;
      plain += ' ';
    } else if (c == '>') {
      inside = false;
    } else if (!inside) {
      plain += c;
    }
  }
  std::string decoded;
  AppendDecoded(plain, &decoded);
  return decoded;
}

std::string TitleOf(const Node* node) {
  if (node == nullptr) return std::string();
  return CleanFetchedText(AttributeOf(node->attributes, "type") == "html" ? StripTags(node->text) : node->text, kMaxFetchedText);
}

std::optional<int64_t> ReadDate(std::string_view text) {
  text = Trim(text);
  if (std::optional<int64_t> time = ParsePageTime(text)) return time;
  return ParseMailDate(text);
}

void Keep(Feed* feed, FeedEntry entry, int64_t now_seconds) {
  if (entry.title.empty() && entry.url.empty()) return;
  if (entry.title.empty()) entry.title = "(no title)";
  // A date that lies: nothing was published tomorrow.
  if (entry.published && (*entry.published < 0 || *entry.published > now_seconds + 86400)) entry.published.reset();
  feed->entries.push_back(std::move(entry));
}

Feed ReadRss(const Document& document, std::string_view base, size_t limit, int64_t now) {
  Feed feed;
  const Node* channel = Child(document, document.nodes.front(), "channel");
  if (channel == nullptr) {
    feed.problem = "is an RSS document with no channel";
    return feed;
  }
  feed.ok = true;
  feed.title = TitleOf(Child(document, *channel, "title"));
  for (const size_t place : channel->children) {
    const Node& item = document.nodes[place];
    if (item.name != "item") continue;
    if (feed.entries.size() >= limit) break;
    FeedEntry entry;
    entry.title = TitleOf(Child(document, item, "title"));
    if (const Node* link = Child(document, item, "link")) entry.url = ResolvePageLink(base, link->text);
    if (entry.url.empty()) {
      const Node* guid = Child(document, item, "guid");
      if (guid != nullptr && AttributeOf(guid->attributes, "ispermalink") != "false" && (Trim(guid->text).starts_with("http://") || Trim(guid->text).starts_with("https://"))) {
        entry.url = ResolvePageLink(base, guid->text);
      }
    }
    const Node* date = Child(document, item, "pubDate");
    if (date == nullptr) date = Child(document, item, "dc:date");
    if (date != nullptr) entry.published = ReadDate(date->text);
    Keep(&feed, std::move(entry), now);
  }
  return feed;
}

Feed ReadAtom(const Document& document, std::string_view prefix, std::string_view base, size_t limit, int64_t now) {
  Feed feed;
  feed.ok = true;
  const auto named = [&](std::string_view name) { return std::string(prefix) + std::string(name); };
  const Node& root = document.nodes.front();
  feed.title = TitleOf(Child(document, root, named("title")));
  for (const size_t place : root.children) {
    const Node& item = document.nodes[place];
    if (item.name != named("entry")) continue;
    if (feed.entries.size() >= limit) break;
    FeedEntry entry;
    entry.title = TitleOf(Child(document, item, named("title")));
    for (const size_t child : item.children) {
      const Node& link = document.nodes[child];
      if (link.name != named("link")) continue;
      const std::string rel = AttributeOf(link.attributes, "rel");
      if (!rel.empty() && rel != "alternate") continue;
      entry.url = ResolvePageLink(base, AttributeOf(link.attributes, "href"));
      if (!entry.url.empty()) break;
    }
    const Node* date = Child(document, item, named("published"));
    if (date == nullptr) date = Child(document, item, named("updated"));
    if (date != nullptr) entry.published = ReadDate(date->text);
    Keep(&feed, std::move(entry), now);
  }
  return feed;
}

Feed ReadJsonFeed(std::string_view text, std::string_view base, size_t limit, int64_t now) {
  Feed feed;
  ParseOptions options;
  options.json_strict = true;
  options.max_bytes = kMaxFetchBytes;
  options.max_depth = kMaxXmlDepth;
  const ParseResult parsed = ParseJsonc(text, options);
  if (!parsed.ok || !parsed.value.IsTable()) {
    feed.problem = "is not a JSON object Crescent can read";
    return feed;
  }
  const Value* version = parsed.value.Find("version");
  const Value* items = parsed.value.Find("items");
  if (version == nullptr || !version->IsString() || !version->string_value().starts_with("https://jsonfeed.org/version/") || items == nullptr || !items->IsArray()) {
    feed.problem = "is JSON but not a JSON Feed";
    return feed;
  }
  feed.ok = true;
  const auto text_of = [](const Value& table, std::string_view key) {
    const Value* value = table.Find(key);
    return value != nullptr && value->IsString() ? value->string_value() : std::string();
  };
  feed.title = CleanFetchedText(text_of(parsed.value, "title"), kMaxFetchedText);
  for (size_t i = 0; i < items->size() && feed.entries.size() < limit; ++i) {
    const Value& item = items->item(i);
    if (!item.IsTable()) continue;
    FeedEntry entry;
    entry.title = CleanFetchedText(text_of(item, "title"), kMaxFetchedText);
    if (entry.title.empty()) entry.title = CleanFetchedText(text_of(item, "summary"), kMaxFetchedText);
    if (entry.title.empty()) entry.title = CleanFetchedText(text_of(item, "content_text"), kMaxFetchedText);
    entry.url = ResolvePageLink(base, text_of(item, "url"));
    if (entry.url.empty()) entry.url = ResolvePageLink(base, text_of(item, "external_url"));
    entry.published = ReadDate(text_of(item, "date_published"));
    Keep(&feed, std::move(entry), now);
  }
  return feed;
}

bool LooksLikeWebPage(std::string_view text) {
  const std::string start = LowerAscii(text.substr(0, 4096));
  return start.starts_with("<!doctype html") || start.find("<html") != std::string::npos;
}

// The encoding the XML declaration names, lower case; empty when it names none.
std::string DeclaredEncoding(std::string_view text) {
  if (!text.starts_with("<?xml")) return std::string();
  const size_t end = text.substr(0, 256).find("?>");
  if (end == std::string_view::npos) return std::string();
  return LowerAscii(AttributeOf(ReadAttributes(text.substr(5, end - 5)), "encoding"));
}

}  // namespace

std::string CleanFetchedText(std::string_view text, size_t max) {
  std::string clean;
  bool space = false;
  for (size_t i = 0; i < text.size();) {
    const internal::Decoded decoded = internal::DecodeAt(text, i);
    if (!decoded.valid) {
      ++i;
      continue;
    }
    const uint32_t c = decoded.code;
    const bool blank = c <= 0x20 || (c >= 0x7F && c <= 0xA0) || c == 0x2028 || c == 0x2029;
    // Bidirectional controls and marks, which could make a text read in another order, and the byte order mark.
    const bool dropped = c == 0x061C || c == 0x200E || c == 0x200F || (c >= 0x202A && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069) || c == 0xFEFF;
    if (blank) {
      space = !clean.empty();
    } else if (!dropped) {
      if (clean.size() + decoded.length + (space ? 1u : 0u) > max) break;
      if (space) clean += ' ';
      space = false;
      clean += text.substr(i, decoded.length);
    }
    i += decoded.length;
  }
  return clean;
}

std::string ResolvePageLink(std::string_view base_url, std::string_view href) {
  href = Trim(href);
  if (href.empty() || href.size() > kMaxPageAddressBytes) return std::string();
  std::string address;
  const size_t colon = href.find(':');
  if (colon != std::string_view::npos && colon < href.find_first_of("/?#")) {
    address = std::string(href);  // has a scheme of its own: only http and https pass below
  } else {
    const size_t scheme = base_url.find("://");
    if (scheme == std::string_view::npos) return std::string();
    const size_t path = std::min(base_url.find_first_of("/?#", scheme + 3), base_url.size());
    const std::string_view without_query = base_url.substr(0, std::min(base_url.find_first_of("?#"), base_url.size()));
    if (href.starts_with("//")) {
      address = std::string(base_url.substr(0, scheme + 1)) + std::string(href);
    } else if (href.starts_with('/')) {
      address = std::string(base_url.substr(0, path)) + std::string(href);
    } else if (href.starts_with('?') || href.starts_with('#')) {
      address = std::string(without_query) + std::string(href);
    } else {
      const size_t slash = without_query.rfind('/');
      address = slash == std::string_view::npos || slash < path ? std::string(base_url.substr(0, path)) + "/" : std::string(without_query.substr(0, slash + 1));
      address += href;
    }
  }
  return IsPlainWebAddress(address, kMaxPageAddressBytes) ? address : std::string();
}

std::optional<int64_t> ParseMailDate(std::string_view text) {
  std::vector<std::string_view> words;
  for (size_t i = 0; i < text.size() && words.size() < 8;) {
    // "12-Dec-26" is three words, and the "-" of an offset is part of its word.
    const bool date = words.size() < 4;
    while (i < text.size() && (IsSpace(text[i]) || text[i] == ',' || (date && text[i] == '-'))) ++i;
    const size_t start = i;
    while (i < text.size() && !IsSpace(text[i]) && text[i] != ',' && !(date && text[i] == '-')) ++i;
    if (i > start) words.push_back(text.substr(start, i - start));
  }
  const auto number = [](std::string_view word) -> std::optional<int> {
    if (word.empty() || word.size() > 4) return std::nullopt;
    int value = 0;
    for (const char c : word) {
      if (c < '0' || c > '9') return std::nullopt;
      value = value * 10 + (c - '0');
    }
    return value;
  };
  size_t at = 0;
  if (!words.empty() && !number(words.front())) at = 1;  // the day's name
  if (words.size() < at + 4) return std::nullopt;
  const std::optional<int> day = number(words[at]);
  constexpr std::array<std::string_view, 12> kMonths = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};
  const std::string month_name = LowerAscii(words[at + 1].substr(0, 3));
  const auto month = std::ranges::find(kMonths, month_name);
  std::optional<int> year = number(words[at + 2]);
  const std::string_view clock = words[at + 3];
  if (!day || month == kMonths.end() || !year || clock.size() < 5 || clock[2] != ':') return std::nullopt;
  if (words[at + 2].size() == 2) *year += *year < 70 ? 2000 : 1900;
  const std::optional<int> hour = number(clock.substr(0, 2));
  const std::optional<int> minute = number(clock.substr(3, 2));
  std::optional<int> second = 0;
  if (clock.size() >= 8 && clock[5] == ':') second = number(clock.substr(6, 2));
  if (!hour || !minute || !second || *day < 1 || *day > 31 || *hour > 23 || *minute > 59 || *second > 60 || *year < 1970 || *year > 9999) return std::nullopt;
  int offset = 0;
  if (words.size() > at + 4) {
    const std::string_view zone = words[at + 4];
    if ((zone.starts_with('+') || zone.starts_with('-')) && zone.size() == 5) {
      const std::optional<int> hhmm = number(zone.substr(1));
      if (!hhmm) return std::nullopt;
      offset = (*hhmm / 100 * 60 + *hhmm % 100) * 60 * (zone.front() == '-' ? -1 : 1);
    } else {
      constexpr std::array<std::pair<std::string_view, int>, 11> kZones = {
          {{"gmt", 0}, {"ut", 0}, {"z", 0}, {"est", -5}, {"edt", -4}, {"cst", -6}, {"cdt", -5}, {"mst", -7}, {"mdt", -6}, {"pst", -8}, {"pdt", -7}}};
      const std::string name = LowerAscii(zone);
      const auto found = std::ranges::find(kZones, name, &std::pair<std::string_view, int>::first);
      if (found != kZones.end()) offset = found->second * 3600;
      else if (name != "utc") return std::nullopt;
    }
  }
  const int64_t days = DaysFromCivil(*year, static_cast<int>(month - kMonths.begin()) + 1, *day);
  return days * 86400 + *hour * 3600 + *minute * 60 + *second - offset;
}

Feed ReadFeed(std::string_view bytes, std::string_view base_url, size_t limit, int64_t now_seconds) {
  Feed feed;
  if (bytes.size() > kMaxFetchBytes) {
    feed.problem = "is larger than 2 MiB";
    return feed;
  }
  if (bytes.starts_with("\xEF\xBB\xBF")) bytes.remove_prefix(3);
  const std::string_view text = Trim(bytes);
  if (text.empty()) {
    feed.problem = "is empty";
    return feed;
  }
  if (text.front() == '{') return ReadJsonFeed(text, base_url, limit, now_seconds);
  if (LooksLikeWebPage(text)) {
    feed.web_page = true;
    feed.problem = "is a web page, not a feed";
    return feed;
  }
  const std::string encoding = DeclaredEncoding(text);
  if (!encoding.empty() && encoding != "utf-8" && encoding != "us-ascii" && encoding != "utf8") {
    feed.problem = "is not written in UTF-8, which is all Crescent reads";
    return feed;
  }
  if (!internal::ValidUtf8(text)) {
    feed.problem = "is not UTF-8";
    return feed;
  }
  const Document document = ReadXml(text);
  if (document.nodes.empty()) {
    feed.problem = document.problem;
    return feed;
  }
  const std::string_view root = document.nodes.front().name;
  if (root == "rss") return ReadRss(document, base_url, limit, now_seconds);
  // Atom, with or without a prefix for its namespace.
  if (root == "feed" || root.ends_with(":feed")) return ReadAtom(document, root.substr(0, root.size() - 4), base_url, limit, now_seconds);
  feed.problem = root == "rdf:RDF" ? "is RSS 1.0, which Crescent does not read" : "is XML but not an RSS or Atom feed";
  return feed;
}

std::string FindFeedLink(std::string_view html, std::string_view base_url) {
  html = html.substr(0, kMaxDiscoveryBytes);
  const std::string lower = LowerAscii(html);
  for (size_t at = lower.find('<'); at != std::string::npos; at = lower.find('<', at + 1)) {
    const std::string_view rest = std::string_view(lower).substr(at);
    if (rest.starts_with("<!--")) {
      const size_t end = lower.find("-->", at + 4);
      if (end == std::string::npos) break;
      at = end + 2;
      continue;
    }
    bool raw = false;
    for (const std::string_view name : {std::string_view("script"), std::string_view("style")}) {
      if (!rest.substr(1).starts_with(name)) continue;
      const size_t end = lower.find("</" + std::string(name), at + 1);
      at = end == std::string::npos ? lower.size() - 1 : end;
      raw = true;
    }
    if (raw) continue;
    if (!rest.starts_with("<link") || rest.size() < 6 || !(IsSpace(rest[5]) || rest[5] == '/')) continue;
    const size_t end = TagEnd(html, at);
    if (end == std::string_view::npos) break;
    const std::vector<Attribute> attributes = ReadAttributes(html.substr(at + 5, end - at - 5));
    const std::string rel = " " + LowerAscii(AttributeOf(attributes, "rel")) + " ";
    const std::string type = LowerAscii(Trim(AttributeOf(attributes, "type")));
    if (rel.find(" alternate ") != std::string::npos && (type == "application/rss+xml" || type == "application/atom+xml" || type == "application/feed+json")) {
      const std::string address = ResolvePageLink(base_url, AttributeOf(attributes, "href"));
      if (PageFetchHost(address)) return address;
    }
    at = end;
  }
  return std::string();
}

}  // namespace crescent::config
