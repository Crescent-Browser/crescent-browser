// Copyright 2026 Crescent Authors. MIT License.
// Arc's hover previews ("Previews: Glance"): hovering a Favorite of a
// supported app shows a small live view of it (Gmail and Outlook mail, Google
// and Outlook Calendar, GitHub, Notion, Linear, Figma), with a "+" to start a
// new email or event where the app has one.
#pragma once
#include <optional>
#include <string>
#include <string_view>

#include "url/gurl.h"
#include "url/origin.h"

namespace crescent {

struct SitePreview {
  GURL preview;              // Loaded in the preview, signed in as the Profile.
  GURL create;               // Opened by "+" (empty: no "+").
  std::u16string create_label;
  std::u16string name;       // "Gmail", for the preview's accessible name.
};

inline std::optional<SitePreview> SitePreviewFor(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIs("https")) return std::nullopt;
  const std::string_view host = url.host();
  const std::string_view path = url.path();
  if (host == "mail.google.com")
    return SitePreview{GURL("https://mail.google.com/mail/"), GURL("https://mail.google.com/mail/?view=cm&fs=1"),
                       u"New email", u"Gmail"};
  if (host == "calendar.google.com")
    return SitePreview{GURL("https://calendar.google.com/calendar/r/agenda"),
                       GURL("https://calendar.google.com/calendar/r/eventedit"), u"New event", u"Google Calendar"};
  if (host == "outlook.office.com" || host == "outlook.office365.com" || host == "outlook.live.com") {
    const std::string origin = "https://" + std::string(host);
    if (path.starts_with("/calendar"))
      return SitePreview{GURL(origin + "/calendar/view/day"), GURL(origin + "/calendar/deeplink/compose"),
                         u"New event", u"Outlook Calendar"};
    return SitePreview{GURL(origin + "/mail/"), GURL(origin + "/mail/deeplink/compose"), u"New email", u"Outlook"};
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

// Whether a preview kept loaded still shows the app it was made for, so hovering again may show it: nothing has been
// loaded yet, or the page is of the preview's own site, or of the site its first load ended on (the app's own redirect,
// to sign in or to a new address). A page it moved on to since is dropped, never shown again under the Favorite.
inline bool PreviewStillShowsApp(const GURL& preview, const GURL& landed, const GURL& current) {
  if (current.is_empty()) return true;
  const url::Origin shown = url::Origin::Create(current);
  return shown.IsSameOriginWith(url::Origin::Create(preview)) ||
         (!landed.is_empty() && shown.IsSameOriginWith(url::Origin::Create(landed)));
}

}  // namespace crescent
