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
