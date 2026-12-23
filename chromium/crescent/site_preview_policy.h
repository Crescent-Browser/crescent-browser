// Copyright 2026 Crescent Authors. MIT License.
// Arc's hover previews ("Previews: Glance"): hovering a Favorite of a
// supported app shows a small live view of it (Gmail and Outlook mail, Google
// and Outlook Calendar, GitHub, Notion, Linear, Figma), with a "+" to start a
// new email or event where the app has one.
#pragma once
#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/time/time.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace crescent {

// How big the card is and how small the page is drawn in it. A preview is the app's own desktop page, as one of the Space's tabs gets it: the
// same user agent and client hints (see Warm() in site_preview.cc: nothing is overridden, as a mobile identity makes Google ask for the
// password again). A desktop page does not fit 360 points, so the card is wider and the page is drawn at `zoom_factor` of its size (the card's
// own zoom level, from its delegate: the site's saved zoom neither applies to it nor is written), which gives it `width / zoom_factor` CSS pixels, about what a tablet shows.
inline constexpr int kPreviewWidth = 560;
inline constexpr int kPreviewHeight = 640;
inline constexpr double kPreviewZoomFactor = 0.78;
// The least a desktop layout is given in a preview, in CSS pixels.
inline constexpr int kPreviewMinCssWidth = 700;

struct SitePreview {
  GURL preview;              // Loaded in the preview, signed in as the Profile.
  GURL create;               // Opened by "+" (empty: no "+").
  std::u16string create_label;
  std::u16string name;       // "Gmail", for the preview's accessible name.
  int width = kPreviewWidth;    // The card, in points,
  int height = kPreviewHeight;
  double zoom_factor = kPreviewZoomFactor;  // and the page's size in it, 1 being full size.
  // What the page is given to lay itself out in.
  int CssWidth() const { return static_cast<int>(width / zoom_factor); }
  int CssHeight() const { return static_cast<int>(height / zoom_factor); }
};

namespace site_preview_internal {

inline bool IsDigits(std::string_view text) {
  return !text.empty() && text.size() <= 3 && std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

// Characters a Google `authuser` value may have (an account's number or its address) and that need no care in a query.
inline bool IsAuthUserValue(std::string_view text) {
  return !text.empty() && text.size() <= 128 && std::all_of(text.begin(), text.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '@' || c == '.' || c == '_' ||
           c == '-' || c == '+' || c == '%';
  });
}

// The number in "<prefix><number>/..." of a path ("/mail/u/" in "/mail/u/1/#inbox"), when the path starts that way.
inline std::string NumberAfter(std::string_view path, std::string_view prefix) {
  if (!path.starts_with(prefix)) return std::string();
  path.remove_prefix(prefix.size());
  const std::string_view number = path.substr(0, path.find('/'));
  return IsDigits(number) ? std::string(number) : std::string();
}

// The value of the `authuser` parameter of a query, when it has one.
inline std::string AuthUserOf(std::string_view query) {
  while (!query.empty()) {
    const std::string_view pair = query.substr(0, query.find('&'));
    query = pair.size() < query.size() ? query.substr(pair.size() + 1) : std::string_view();
    if (pair.starts_with("authuser=") && IsAuthUserValue(pair.substr(9))) return std::string(pair.substr(9));
  }
  return std::string();
}

// The Google account a page was opened as: "/u/N/" in the path (the address Gmail and Calendar show) or `authuser` in the query, the path
// first. Both empty: the browser's default account, which is what the address with neither also gets.
struct GoogleAccount {
  std::string path;   // "u/1/" or "".
  std::string query;  // "authuser=1" or "".
};
inline GoogleAccount GoogleAccountOf(const GURL& url, std::string_view product_path) {
  GoogleAccount account;
  const std::string number = NumberAfter(url.path(), std::string(product_path) + "u/");
  // Calendar also has "/calendar/b/N/", the address of a calendar of a business account.
  const std::string business = product_path == "/calendar/" ? NumberAfter(url.path(), "/calendar/b/") : std::string();
  if (!number.empty()) {
    account.path = "u/" + number + "/";
  } else if (!business.empty()) {
    account.path = "b/" + business + "/";
  } else if (const std::string user = AuthUserOf(url.query()); !user.empty()) {
    account.query = "authuser=" + user;
  }
  return account;
}
// `page` (an address with no query of its own) with the account in it, then the `extra` parameters of the page itself.
inline GURL WithGoogleAccount(const std::string& origin_and_product, const GoogleAccount& account, const std::string& page,
                              const std::string& extra = std::string()) {
  std::string query = account.query;
  if (!extra.empty()) query += (query.empty() ? "" : "&") + extra;
  return GURL(origin_and_product + account.path + page + (query.empty() ? "" : "?" + query));
}

}  // namespace site_preview_internal

// How tall the card is on a screen with `above` and `below` points free over and under the tile: `wanted`, or what the roomier side has, so that the card does not lie on the tile and the rest of
// the sidebar. The least is what the shortest screen has on the roomier side of a tile in the middle of it (768 pixels at 200%, with a taskbar): below that the system would move the card.
inline constexpr int kMinPreviewHeight = 120;
inline constexpr int kPreviewScreenGap = 16;  // the card's shadow, and some air to the edge of the screen
inline int PreviewHeightFor(int wanted, int above, int below) {
  return std::min(wanted, std::max(kMinPreviewHeight, std::max(above, below) - kPreviewScreenGap));
}

inline std::optional<SitePreview> SitePreviewFor(const GURL& url) {
  using namespace site_preview_internal;
  if (!url.is_valid() || !url.SchemeIs("https")) return std::nullopt;
  const std::string_view host = url.host();
  const std::string_view path = url.path();
  // The account the Favorite was opened as goes into the preview (Gmail's and Calendar's "/u/1/" or "authuser"), not the default one.
  if (host == "mail.google.com") {
    const GoogleAccount account = GoogleAccountOf(url, "/mail/");
    return SitePreview{WithGoogleAccount("https://mail.google.com/mail/", account, ""),
                       WithGoogleAccount("https://mail.google.com/mail/", account, "", "view=cm&fs=1"), u"New email", u"Gmail"};
  }
  if (host == "calendar.google.com") {
    const GoogleAccount account = GoogleAccountOf(url, "/calendar/");
    return SitePreview{WithGoogleAccount("https://calendar.google.com/calendar/", account, "r/agenda"),
                       WithGoogleAccount("https://calendar.google.com/calendar/", account, "r/eventedit"), u"New event",
                       u"Google Calendar"};
  }
  if (host == "outlook.office.com" || host == "outlook.office365.com" || host == "outlook.live.com") {
    const std::string origin = "https://" + std::string(host);
    // Outlook's own address has the mailbox's number after the app ("/mail/1/inbox"): kept, so the preview opens that one.
    if (path.starts_with("/calendar")) {
      const std::string number = NumberAfter(path, "/calendar/");
      const std::string app = origin + "/calendar/" + (number.empty() ? "" : number + "/");
      return SitePreview{GURL(app + "view/day"), GURL(app + "deeplink/compose"), u"New event", u"Outlook Calendar"};
    }
    const std::string number = NumberAfter(path, "/mail/");
    const std::string app = origin + "/mail/" + (number.empty() ? "" : number + "/");
    return SitePreview{GURL(app), GURL(app + "deeplink/compose"), u"New email", u"Outlook"};
  }
  if (host == "github.com")
    return SitePreview{GURL("https://github.com/notifications"), GURL(), u"", u"GitHub"};
  if (host == "notion.so" || host == "www.notion.so")
    return SitePreview{GURL("https://www.notion.so/"), GURL(), u"", u"Notion"};
  if (host == "linear.app") return SitePreview{GURL("https://linear.app/"), GURL(), u"", u"Linear"};
  if (host == "figma.com" || host == "www.figma.com")
    return SitePreview{GURL("https://www.figma.com/files/recents-and-sharing"), GURL(), u"", u"Figma"};
  return std::nullopt;
}

// Whether Chromium's hover card (the box with the page's title and host) opens when the pointer enters a row: not on a Favorite whose site has a
// preview, which shows the preview instead, as Arc does (the card used to sit over the preview's corner). Every other row, and a Favorite with no
// preview, keep their card.
inline constexpr bool HoverCardShownFor(bool favorite, bool site_has_preview) { return !(favorite && site_has_preview); }

// Whether a preview kept loaded still shows the app it was made for, so hovering again may show it: nothing has been
// loaded yet, or the page is of the preview's own site, or of the site its first load ended on (the app's own redirect,
// to sign in or to a new address). A page it moved on to since is dropped, never shown again under the Favorite.
inline bool PreviewStillShowsApp(const GURL& preview, const GURL& landed, const GURL& current) {
  if (current.is_empty()) return true;
  const url::Origin shown = url::Origin::Create(current);
  return shown.IsSameOriginWith(url::Origin::Create(preview)) ||
         (!landed.is_empty() && shown.IsSameOriginWith(url::Origin::Create(landed)));
}

// How long loaded previews stay around (docs/plans/memory.md, stage 1a). A preview that closes stays loaded, hidden, for
// `kHiddenPreviewLifetime` from the moment it was hidden, so hovering it again before then shows it at once. Each hidden
// preview has its own clock: showing another page neither starts nor stops it. When a page is requested (a new one, or a
// hidden one again), that page is promoted first, and only then are the hidden ones cut down to the newest
// `kMaxHiddenPreviews`. The page on screen is never dropped.
inline constexpr size_t kMaxHiddenPreviews = 1;
inline constexpr base::TimeDelta kHiddenPreviewLifetime = base::Seconds(45);

struct PreviewSlot {
  bool on_screen = false;
  base::TimeTicks hidden_since;  // When it last closed; meaningless while on screen.
};

enum class PreviewTrim {
  kExpired,    // The timer: hidden previews past their lifetime go.
  kCapped,     // A page was requested: those, and all but the newest `kMaxHiddenPreviews` of the rest.
  kAllHidden,  // The Mac is short of memory: every hidden preview goes.
};

// What happens when a preview closes: while the Mac is short of memory (moderate or critical pressure) every hidden one,
// the one just closed included, goes at once; otherwise only those past their lifetime, and the timer does the rest.
inline PreviewTrim PreviewTrimOnClose(bool memory_short) {
  return memory_short ? PreviewTrim::kAllHidden : PreviewTrim::kExpired;
}

// Whether a preview hidden at `hidden_since` has outlived its lifetime at `now` (the timer may run late, so this is
// asked again whenever a hidden preview is about to be reused). One with no time recorded counts as expired.
inline bool HiddenPreviewExpired(base::TimeTicks hidden_since, base::TimeTicks now) {
  return hidden_since.is_null() || now - hidden_since >= kHiddenPreviewLifetime;
}

// Which of the slots (in any order) stay at `now`. A hidden preview with no hidden_since counts as expired.
inline std::vector<bool> PreviewsToKeep(const std::vector<PreviewSlot>& slots, base::TimeTicks now, PreviewTrim trim) {
  std::vector<bool> keep(slots.size(), false);
  std::vector<size_t> hidden;
  for (size_t i = 0; i < slots.size(); ++i) {
    if (slots[i].on_screen) {
      keep[i] = true;
    } else if (trim != PreviewTrim::kAllHidden && !HiddenPreviewExpired(slots[i].hidden_since, now)) {
      hidden.push_back(i);
    }
  }
  if (trim == PreviewTrim::kCapped) {
    std::stable_sort(hidden.begin(), hidden.end(),
                     [&](size_t a, size_t b) { return slots[a].hidden_since > slots[b].hidden_since; });
    if (hidden.size() > kMaxHiddenPreviews) hidden.resize(kMaxHiddenPreviews);
  }
  for (const size_t i : hidden) keep[i] = true;
  return keep;
}

// When the next hidden preview is due to go: the earliest of their own expiries. None when nothing is hidden.
inline std::optional<base::TimeTicks> NextPreviewExpiry(const std::vector<PreviewSlot>& slots) {
  std::optional<base::TimeTicks> next;
  for (const PreviewSlot& slot : slots) {
    if (slot.on_screen) continue;
    const base::TimeTicks due = slot.hidden_since + kHiddenPreviewLifetime;
    if (!next || due < *next) next = due;
  }
  return next;
}

}  // namespace crescent
