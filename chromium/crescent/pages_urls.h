// Copyright 2026 Crescent Authors. MIT License.
// The two addresses of your own pages (v0.2 step 7, row 20; docs/plans/v0.2/themes-boosts-mods.md, B4): chrome://crescent-page/<name>, and
// chrome://crescent-start/?page=<name> where the page takes the empty page's place. Pure.
#ifndef CRESCENT_PAGES_URLS_H_
#define CRESCENT_PAGES_URLS_H_

#include <optional>
#include <string>
#include <string_view>

#include <native/core/config/pages_map.h>
#include "url/gurl.h"

namespace crescent {

inline constexpr char kPageHost[] = "crescent-page";
// An `html` section's frame is served from here, apart from the page itself (chrome-untrusted).
inline constexpr char kPageHtmlHost[] = "crescent-page-html";
inline constexpr char kPageHtmlURL[] = "chrome-untrusted://crescent-page-html/";

// The page of yours that `url` is the address of, by name; nothing for any other address. The one rule: the page is drawn for the name this gives the committed address,
// and a pin it takes stays on this computer (it is never sent to a paired phone). Exactly the two forms above: no more path, query or fragment.
inline std::optional<std::string> OwnPageName(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIs("chrome") || url.has_username() || url.has_password() || url.has_port() || url.has_ref()) return std::nullopt;
  std::string_view name;
  if (url.host() == kPageHost) {
    if (url.has_query() || !url.path().starts_with('/')) return std::nullopt;
    name = url.path().substr(1);
  } else if (url.host() == "crescent-start") {
    if (url.path() != "/" || !url.query().starts_with("page=")) return std::nullopt;
    name = url.query().substr(5);
  } else {
    return std::nullopt;
  }
  if (!config::IsPageId(name)) return std::nullopt;
  return std::string(name);
}

}  // namespace crescent

#endif  // CRESCENT_PAGES_URLS_H_
