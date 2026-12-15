// Copyright 2026 Crescent Authors. MIT License.
// Link routing, as Arc's Air Traffic Control (port plan backlog item 5, part
// 2): ordered rules send a web link from another app straight to a Space, as
// a tab in the main window, instead of a Quick Window. The first rule that
// matches wins. Rules are kept in kLinkRoutesPref (settings_features.h) and
// edited in Settings › Links. Pure; tested in sidebar_policy_smoke.
#pragma once

#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/strings/escape.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "net/base/registry_controlled_domains/registry_controlled_domain.h"
#include "url/gurl.h"

namespace crescent {

enum class LinkRouteMatch {
  kContains,  // The link contains the text anywhere.
  kSite,      // The link's site is the domain or one of its subdomains.
};

struct LinkRoute {
  LinkRouteMatch match = LinkRouteMatch::kContains;
  std::string pattern;  // Normalized (NormalizeRoutePattern).
  std::string space;    // A Space id of the Profile.
};

inline constexpr size_t kMaxLinkRoutes = 50;
inline constexpr size_t kMaxLinkRoutePattern = 200;

// A host as Chromium writes it, without the one trailing dot a DNS host may
// carry ("github.com." is github.com).
inline std::string RouteHost(const GURL& url) {
  std::string host(url.host());
  if (host.ends_with('.')) host.pop_back();
  return host;
}

// "Site is" entry → the canonical host, through GURL: lowercase, punycode for
// an international name ("Bücher.example" → "xn--bcher-kva.example"),
// canonical IP addresses. A scheme, port, path and leading "www." go
// ("https://www.GitHub.com:443/x" → "github.com"), but "www." stays when
// only a public suffix would be left ("www.com", "www.co.uk"). Rejected:
// empty, too long, spaces, a login ("user:pass@site"), or an empty label.
inline std::optional<std::string> NormalizeRouteSite(std::u16string_view input) {
  std::string text = base::UTF16ToUTF8(base::TrimWhitespace(input, base::TRIM_ALL));
  if (text.empty() || text.find_first_of(" \t\r\n") != std::string::npos) return std::nullopt;
  if (text.find("://") == std::string::npos) text = base::StrCat({"https://", text});
  const GURL url(text);
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || url.has_username() || url.has_password())
    return std::nullopt;
  std::string host = RouteHost(url);
  // Characters a host can't hold come back escaped ("%20"): not a site.
  if (host.empty() || host.starts_with('.') || host.find("..") != std::string::npos ||
      host.find('%') != std::string::npos) {
    return std::nullopt;
  }
  if (!url.HostIsIPAddress()) {
    while (host.starts_with("www.") &&
           net::registry_controlled_domains::HostHasRegistryControlledDomain(
               host.substr(4), net::registry_controlled_domains::INCLUDE_UNKNOWN_REGISTRIES,
               net::registry_controlled_domains::INCLUDE_PRIVATE_REGISTRIES)) {
      host.erase(0, 4);
    }
  }
  if (host.size() > kMaxLinkRoutePattern) return std::nullopt;
  return host;
}

// "Link contains" entry: trimmed and lowercase.
inline std::optional<std::string> NormalizeRouteText(std::u16string_view input) {
  std::string text = base::ToLowerASCII(base::UTF16ToUTF8(base::TrimWhitespace(input, base::TRIM_ALL)));
  if (text.empty() || text.size() > kMaxLinkRoutePattern) return std::nullopt;
  return text;
}

// Normalizing a normalized pattern returns it unchanged, so a saved rule
// always reads back.
inline std::optional<std::string> NormalizeRoutePattern(LinkRouteMatch match, std::u16string_view input) {
  return match == LinkRouteMatch::kSite ? NormalizeRouteSite(input) : NormalizeRouteText(input);
}

// What "Link contains" searches: the site, path and query as a person reads
// them (percent-escapes decoded), never the scheme, a login or the fragment,
// so "http" doesn't match every link and "jira@evil.example" doesn't match
// "jira". An international site is searched in its punycode form.
inline std::string RouteSearchText(const GURL& url) {
  std::string text = base::StrCat({RouteHost(url), url.path(), url.has_query() ? "?" : "", url.query()});
  text = base::UnescapeURLComponent(text, base::UnescapeRule::SPACES | base::UnescapeRule::PATH_SEPARATORS |
                                              base::UnescapeRule::URL_SPECIAL_CHARS_EXCEPT_PATH_SEPARATORS);
  return base::ToLowerASCII(text);
}

inline bool LinkRouteMatches(const LinkRoute& route, const GURL& url) {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || route.pattern.empty()) return false;
  if (route.match == LinkRouteMatch::kContains) return RouteSearchText(url).find(route.pattern) != std::string::npos;
  const std::string host = RouteHost(url);
  // An address matches only itself: "8.8" is not a domain of 8.8.8.8.
  const bool pattern_is_ip = GURL(base::StrCat({"https://", route.pattern})).HostIsIPAddress();
  if (url.HostIsIPAddress() || pattern_is_ip) return host == route.pattern;
  return host == route.pattern || host.ends_with(base::StrCat({".", route.pattern}));
}

// The Space of the first rule that matches `url`, skipping rules whose Space
// no longer exists.
inline std::optional<std::string> RouteLink(const std::vector<LinkRoute>& routes, const GURL& url,
                                            const std::set<std::string>& spaces) {
  for (const LinkRoute& route : routes)
    if (spaces.contains(route.space) && LinkRouteMatches(route, url)) return route.space;
  return std::nullopt;
}

// Stored as [{"match": "contains"|"site", "pattern": …, "space": …}, …];
// entries that don't read back cleanly are dropped.
inline std::vector<LinkRoute> ReadLinkRoutes(const base::ListValue& list) {
  std::vector<LinkRoute> routes;
  for (const auto& value : list) {
    if (routes.size() == kMaxLinkRoutes) break;
    const auto* record = value.GetIfDict();
    const std::string* match = record ? record->FindString("match") : nullptr;
    const std::string* pattern = record ? record->FindString("pattern") : nullptr;
    const std::string* space = record ? record->FindString("space") : nullptr;
    if (!match || !pattern || !space || space->empty() || (*match != "contains" && *match != "site")) continue;
    const LinkRouteMatch kind = *match == "site" ? LinkRouteMatch::kSite : LinkRouteMatch::kContains;
    const auto normalized = NormalizeRoutePattern(kind, base::UTF8ToUTF16(*pattern));
    if (!normalized || *normalized != *pattern) continue;
    routes.push_back({kind, *pattern, *space});
  }
  return routes;
}

inline base::ListValue WriteLinkRoutes(const std::vector<LinkRoute>& routes) {
  base::ListValue list;
  for (const LinkRoute& route : routes) {
    base::DictValue record;
    record.Set("match", route.match == LinkRouteMatch::kSite ? "site" : "contains");
    record.Set("pattern", route.pattern);
    record.Set("space", route.space);
    list.Append(std::move(record));
  }
  return list;
}

// "Links containing “jira” open in Work", "Links to github.com open in Work".
inline std::u16string LinkRouteDescription(const LinkRoute& route, std::u16string_view space) {
  const std::u16string pattern = base::UTF8ToUTF16(route.pattern);
  const std::u16string target = space.empty() ? std::u16string(u"a removed Space") : std::u16string(space);
  return route.match == LinkRouteMatch::kSite
             ? base::StrCat({u"Links to ", pattern, u" open in ", target})
             : base::StrCat({u"Links containing “", pattern, u"” open in ", target});
}

}  // namespace crescent
