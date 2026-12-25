// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include "crescent/url_display.h"
#include <string>
#include <string_view>
#include <vector>
#include "base/strings/escape.h"
#include "base/strings/string_util.h"
#include "url/gurl.h"

namespace crescent {
inline constexpr size_t kMaxQuoteLength = 8192;
inline bool CanOfferQuote(const GURL& url, std::u16string_view selection,
                          bool automatic, bool off_the_record) {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || selection.empty() ||
      selection.size() > kMaxQuoteLength) return false;
  if (!automatic) return true;
  if (off_the_record) return false;
  for (const char* host : {"mail.google.com", "slack.com", "notion.so", "notion.site",
                            "youtube.com", "youtu.be", "atlassian.net"})
    if (url.DomainIs(host)) return false;
  return true;
}
inline std::u16string QuoteClipboardText(std::u16string_view selection,
                                       std::u16string_view highlight_url) {
  if (selection.empty() || selection.size() > kMaxQuoteLength || highlight_url.empty()) return {};
  return u"“" + std::u16string(selection) + u"”\n\n" + std::u16string(highlight_url);
}
inline bool IsTrackingKey(std::string_view key) {
  return key.starts_with("utm_") || key == "fbclid" || key == "gclid" ||
         key == "dclid" || key == "msclkid" || key == "mc_cid" || key == "mc_eid";
}
inline GURL CleanCopyURL(const GURL& input) {
  if (!input.is_valid()) return GURL();
  // Virtual source URLs store their inner authority in the path. Unwrap all
  // source prefixes before cleaning so credentials cannot hide inside one.
  std::string_view raw = input.spec();
  std::string wrappers;
  while (base::StartsWith(raw, "view-source:", base::CompareCase::INSENSITIVE_ASCII)) {
    wrappers += "view-source:";
    raw.remove_prefix(12);
  }
  if (!wrappers.empty()) {
    const GURL inner = CleanCopyURL(GURL(raw));
    return inner.is_valid() ? GURL(wrappers + inner.spec()) : GURL();
  }
  GURL result = WithoutUserInfo(input);
  if (!result.SchemeIsHTTPOrHTTPS() || !result.has_query()) return result;
  const std::string query = result.GetQuery();
  std::vector<std::string_view> parts;
  std::vector<std::string> keys;
  size_t start = 0;
  do {
    const size_t end = query.find('&', start);
    const auto part = std::string_view(query).substr(start,
        end == std::string::npos ? end : end - start);
    parts.push_back(part);
    keys.push_back(base::ToLowerASCII(base::UnescapeBinaryURLComponent(
        part.substr(0, part.find('=')))));
    // Removing even a tracking key can invalidate a signed resource URL.
    if (keys.back() == "x-amz-signature" || keys.back() == "x-goog-signature" ||
        keys.back() == "signature" || keys.back() == "sig") return result;
    if (end == std::string::npos) break;
    start = end + 1;
  } while (true);
  std::string cleaned;
  bool removed = false;
  bool first = true;
  for (size_t i = 0; i < parts.size(); ++i) {
    if (IsTrackingKey(keys[i])) { removed = true; continue; }
    if (!first) cleaned += '&';
    cleaned += parts[i];
    first = false;
  }
  if (!removed) return result;
  GURL::Replacements replacement;
  if (first) replacement.ClearQuery();
  else replacement.SetQueryStr(cleaned);
  return result.ReplaceComponents(replacement);
}
// The address a page shows: `visible` (what the address bar has: a page the browser itself is
// loading counts, one a script started does not, as GetVisibleURL decides), else the last
// committed one when there is no visible address.
inline const GURL& ShownAddress(const GURL& visible, const GURL& committed) {
  return visible.is_empty() || !visible.is_valid() ? committed : visible;
}
// Whether `shown` has a link worth copying: not an empty or blank page, not an address that is
// itself the content (data:, javascript:), not an error page's own address.
inline bool HasCopyableAddress(const GURL& shown) {
  return shown.is_valid() && !shown.is_empty() && !shown.IsAboutBlank() && !shown.SchemeIs("data") &&
         !shown.SchemeIs("javascript") && !shown.SchemeIs("chrome-error") &&
         CleanCopyURL(shown).is_valid();
}
// CommonMark link text is literal; angle destinations permit parentheses.
// See https://spec.commonmark.org/0.31.2/#links and #backslash-escapes.
inline std::string MarkdownCopyLink(const GURL& input, std::string_view title) {
  const GURL url = CleanCopyURL(input);
  if (!url.is_valid() || url.SchemeIs("javascript") || url.SchemeIs("data"))
    return {};
  std::string normalized;
  bool space = false;
  for (unsigned char c : title) {
    if (c <= 32 || c == 127) { space = !normalized.empty(); continue; }
    if (space) normalized += ' ';
    normalized += c;
    space = false;
  }
  if (normalized.empty()) normalized = url.spec();
  std::string label;
  for (unsigned char c : normalized) {
    if ((c >= '!' && c <= '/') || (c >= ':' && c <= '@') ||
        (c >= '[' && c <= '`') || (c >= '{' && c <= '~')) label += '\\';
    label += c;
  }
  std::string destination;
  for (char c : url.spec()) {
    // Backslash escapes also prevent entity decoding from changing a URL.
    if (c == '\\' || c == '<' || c == '>' || c == '&') destination += '\\';
    destination += c;
  }
  return "[" + label + "](<" + destination + ">)";
}
}  // namespace crescent
