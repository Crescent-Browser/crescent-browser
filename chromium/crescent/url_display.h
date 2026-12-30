// Copyright 2026 Crescent Authors. MIT License.
// The one place an address loses its user name and password. A page can be opened as https://user:password@host/, and
// Chromium keeps that address as the page's own; none of it belongs on a screen, in a screen reader's mouth, on the
// clipboard, in a shared link or an export, in what Quick Window remembers, in the Archive's rows or its search, or in
// what one Profile gives another. Everything that formats an address for a person or another store goes through here
// (WithoutUserInfo for an address that is kept or compared as one, DisplaySpec for its text), so that a new place
// cannot forget it. Pure; tested in pin_state_smoke (URL_DISPLAY_PASS).
#pragma once

#include <string>
#include <string_view>

#include "url/gurl.h"

namespace crescent {

// `url` without a user name or password, its other parts as they were (port, IPv6 or punycode host, path, query and
// fragment, an "@" in any of them). view-source: and blob: addresses hold a page's address, authority and all, as text
// inside their own (Chromium does not parse it): the page inside is the one cleaned, a wrapper inside a wrapper one at
// a time, the wrapper's own #fragment kept, and a malformed address inside makes the whole one empty (a wrapper with no "@" inside
// has no sign-in and is returned as it was, valid or not inside). (A filesystem:
// address has its sign-in dropped when Chromium parses it, so it needs no wrapper rule; a view-source: of one is
// rebuilt from the parsed address.) An address with no sign-in is returned as given, except a view-source: or blob: wrapper with an "@" anywhere
// inside, which is rebuilt in the canonical spelling of its page (the same page: `view-source:https://EXAMPLE.test:443/a@b` comes back as
// `view-source:https://example.test/a@b`). An invalid address is returned
// as an EMPTY one, never as it was: its text is whatever was typed (`sample:marker@`), and nothing here can say where
// a sign-in is in it.
inline GURL WithoutUserInfo(const GURL& url) {
  if (!url.is_valid()) return GURL();
  if (url.SchemeIs("view-source") || url.SchemeIs("blob")) {
    // No "@" anywhere inside: no sign-in can be there, and the address is exactly what it was (an opaque-origin blob:null/<id> is no page address to parse).
    if (url.GetContent().find('@') == std::string_view::npos) return url;
    const GURL clean = WithoutUserInfo(GURL(url.GetContent()));
    if (!clean.is_valid()) return GURL();
    // Always rebuilt from the parsed page (never the wrapper's text as it was: Chromium normalises the page inside, so equal pages can differ in the text).
    const GURL rebuilt(std::string(url.scheme()) + ":" + clean.spec() + (url.has_ref() ? "#" + std::string(url.ref()) : std::string()));
    if (!rebuilt.is_valid()) return GURL();
    return rebuilt == url ? url : rebuilt;
  }
  if (!url.has_username() && !url.has_password()) return url;
  GURL::Replacements credentials;
  credentials.ClearUsername();
  credentials.ClearPassword();
  return url.ReplaceComponents(credentials);
}

// The address as text for a person or a store: empty for an invalid one (GURL::spec() of an invalid address is a
// crash, so none is asked for one).
inline std::string DisplaySpec(const GURL& url) {
  const GURL clean = WithoutUserInfo(url);
  return clean.is_valid() ? clean.spec() : std::string();
}

// What an address is called when its page's title is not known: its site ("youtube.com", without "www."), else the address.
inline std::string SiteName(const GURL& url) {
  std::string host = url.is_valid() && url.SchemeIsHTTPOrHTTPS() ? std::string(url.host()) : std::string();
  if (host.starts_with("www.")) host.erase(0, 4);
  return host.empty() ? DisplaySpec(url) : host;
}

}  // namespace crescent
