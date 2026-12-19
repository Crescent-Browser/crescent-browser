// Copyright 2026 Crescent Authors. MIT License.
// Which address an imported page's icon is asked from when the source browser kept none (crescent/site_icon_fetch.h), and the address a picture that came without one is stored under.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>

#include "base/strings/string_util.h"
#include "url/gurl.h"

namespace crescent {

// One request for each site; a library of thousands of pages lives on a few hundred.
inline constexpr size_t kMaxImportedSiteIcons = 600;

// "https://host/favicon.ico" for a page of a public site, else "": only https, the usual port, no user name in the address, and a name that a home or office network does not
// hand out (an address by number, a name with no dot, and the endings kept for private networks are never asked).
inline std::string SiteIconAddress(const GURL& page) {
  if (!page.is_valid() || !page.SchemeIs("https") || page.has_username() || page.has_password() || page.has_port() || page.HostIsIPAddress()) return {};
  std::string host(page.host());
  while (host.ends_with('.')) host.pop_back();
  if (host.find('.') == std::string::npos) return {};
  static constexpr auto kPrivate = std::to_array<std::string_view>(
      {".local", ".localhost", ".internal", ".intranet", ".lan", ".home", ".corp", ".private", ".home.arpa", ".test", ".invalid", ".example", ".onion", ".ts.net"});
  if (std::ranges::any_of(kPrivate, [&](std::string_view ending) { return base::EndsWith(host, ending); })) return {};
  return "https://" + host + "/favicon.ico";
}

// A site may send the request on (to "www.", or to its picture host), never to an address SiteIconAddress would not ask.
inline bool MayFollowIconRedirect(const GURL& to) { return !SiteIconAddress(to).empty(); }

// The icon store keeps icons by their own address, which Arc's pictures come without: the page's site, with the picture's id after it so that two different pictures of one site
// (a document and a spreadsheet) stay two. What the page itself says takes its place at the first visit.
inline std::string PictureIconAddress(const GURL& page, std::string_view picture_id) {
  if (!page.is_valid() || !page.SchemeIsHTTPOrHTTPS()) return {};
  return page.GetWithEmptyPath().spec() + "favicon.ico#" + std::string(picture_id.substr(0, 16));
}

}  // namespace crescent
