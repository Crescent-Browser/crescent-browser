// Copyright 2026 Crescent Authors. MIT License.
// Quick Window (Arc's Little Arc; port plan backlog item 5): a link opened
// from another app shows in a small window of its own. ⌘O, or the "Open in"
// button, moves the page into the main window. Pure rules; tested in
// sidebar_policy_smoke. The window is crescent/quick_window.h.
#pragma once

#include <algorithm>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "base/i18n/case_conversion.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/time/time.h"
#include "base/values.h"
#include "build/build_config.h"
#include "ui/gfx/geometry/rect.h"

namespace crescent {

// A link handed to Crescent by another app.
struct ExternalLinkFacts {
  bool setting_on = true;      // Settings › Links, kQuickWindowPref.
  bool off_the_record = false; // Guest, or a forced private Profile.
  bool untrusted_launch = false;  // Wrapped in the browser's own scheme, or a .webloc.
  bool web = true;             // http or https.
  // A normal window of the Profile is open (or a session restore is about to
  // open one). Without one, the link opens Crescent's window as before, which
  // restores the session when the startup settings say so.
  bool window_open = true;
};

// "Open Link in Little Crescent" on a page's right-click menu: a web link, or a
// local file link from a local file page. A web page never gets a file: link
// opened for it, and nothing else (javascript:, data:, a browser page) opens.
inline bool LinkOpensInLittleCrescent(bool link_valid, std::string_view link_scheme, std::string_view source_scheme) {
  if (!link_valid) return false;
  if (link_scheme == "http" || link_scheme == "https") return true;
  return link_scheme == "file" && source_scheme == "file";
}

enum class ExternalLinkDestination {
  kAsBefore,     // Chromium's own handling: a tab (in a new window if none).
  kRoutedSpace,  // A tab in the Space a link routing rule names (link_routing.h).
  kQuickWindow,
};

// Only plain web links are routed or open in a Quick Window, and only beside
// an open window. Files, internal pages, wrapped links and private Profiles
// keep Chromium's own handling. A matching routing rule applies even with
// Quick Windows off.
inline ExternalLinkDestination ExternalLinkDestinationFor(const ExternalLinkFacts& link, bool routed, bool by_rule = false) {
  if (link.off_the_record || link.untrusted_launch || !link.web)
    return ExternalLinkDestination::kAsBefore;
  if (!link.window_open) return by_rule ? ExternalLinkDestination::kRoutedSpace : ExternalLinkDestination::kAsBefore;
  if (routed) return ExternalLinkDestination::kRoutedSpace;
  return link.setting_on ? ExternalLinkDestination::kQuickWindow : ExternalLinkDestination::kAsBefore;
}

inline bool OpensInQuickWindow(const ExternalLinkFacts& link) {
  return ExternalLinkDestinationFor(link, false) == ExternalLinkDestination::kQuickWindow;
}

inline constexpr int kQuickWindowWidth = 1000;
inline constexpr int kQuickWindowHeight = 720;
inline constexpr int kQuickWindowMargin = 40;  // Kept free around it.
inline constexpr int kQuickWindowCascade = 24;  // Each open one steps down-right.
inline constexpr int kQuickWindowCascadeSteps = 6;

// The page area, centred in the work area and smaller on a small screen (a
// popup's title bar and location bar come on top, within the margin); with
// `open` Quick Windows already showing, it steps down-right so they don't
// stack exactly.
inline gfx::Rect QuickWindowBounds(const gfx::Rect& work_area, int open) {
  const int width = std::max(1, std::min(kQuickWindowWidth, work_area.width() - 2 * kQuickWindowMargin));
  const int height = std::max(1, std::min(kQuickWindowHeight, work_area.height() - 2 * kQuickWindowMargin));
  const int step = kQuickWindowCascade * (std::max(0, open) % kQuickWindowCascadeSteps);
  gfx::Rect bounds(work_area.x() + (work_area.width() - width) / 2 + step,
                   work_area.y() + (work_area.height() - height) / 2 + step, width, height);
  bounds.AdjustToFit(work_area);
  return bounds;
}

// "Open in Work", or "Open in Window" when Spaces are off or unnamed.
inline std::u16string QuickWindowOpenLabel(std::u16string_view space) {
  return space.empty() ? std::u16string(u"Open in Window") : base::StrCat({u"Open in ", space});
}

// Use the window's optical center when the preview fits there. Clamp it into
// the address field when decorations or the narrow window consume one side.
inline gfx::Rect QuickWindowAddressPreviewBounds(const gfx::Rect& safe, int window_center_x, int text_width) {
  const int width = std::clamp(text_width, 0, safe.width());
  const int x = std::clamp(window_center_x - width / 2, safe.x(), safe.right() - width);
  return gfx::Rect(x, safe.y(), width, safe.height());
}


// ------------------------------------------------------- idle and hotkey --

// (Not under `crescent.quick_window`, which is a boolean of its own: a preference can't be a leaf and a folder.)
// Per Profile: a Quick Window left alone this long (in minutes; 0 never) closes, and its page goes to the Archive (as an
// imported record, crescent/archive_export.h), in the main window's current Space.
inline constexpr char kQuickWindowIdlePref[] = "crescent.quick_window_idle_minutes";
inline constexpr int kQuickWindowIdleChoices[] = {0, 10, 60, 720};
inline bool IsQuickWindowIdleChoice(int minutes) {
  for (const int choice : kQuickWindowIdleChoices)
    if (choice == minutes) return true;
  return false;
}
// "Left alone": the window has not been the active one for `inactive`. A window that is active, or whose setting is off
// (or not one of the choices), never expires.
inline bool QuickWindowIdleExpired(int idle_minutes, base::TimeDelta inactive) {
  return IsQuickWindowIdleChoice(idle_minutes) && idle_minutes > 0 && inactive >= base::Minutes(idle_minutes);
}

// Per Profile: a key combination that works from any app and opens a Quick Window on the Start Page.
inline constexpr char kQuickWindowHotkeyPref[] = "crescent.quick_window_hotkey";
enum class QuickWindowHotkey { kOff = 0, kControlOptionSpace = 1, kControlOptionCommandSpace = 2 };
inline QuickWindowHotkey QuickWindowHotkeyFromInt(int value) {
  return value == 1 ? QuickWindowHotkey::kControlOptionSpace
         : value == 2 ? QuickWindowHotkey::kControlOptionCommandSpace
                      : QuickWindowHotkey::kOff;
}
// What a combination is called in Settings.
inline std::u16string QuickWindowHotkeyLabel(QuickWindowHotkey key) {
  switch (key) {
#if BUILDFLAG(IS_MAC)
    case QuickWindowHotkey::kControlOptionSpace: return u"⌃⌥Space";
    case QuickWindowHotkey::kControlOptionCommandSpace: return u"⌃⌥⌘Space";
#else
    // The keys settings.toml names (control_option_space). Ctrl+Alt is AltGr on some keyboards, so AltGr+Space opens it too while the person has it on.
    // Shift stands in for Command: Windows keeps the combinations of its own key for itself.
    case QuickWindowHotkey::kControlOptionSpace: return u"Ctrl+Alt+Space";
    case QuickWindowHotkey::kControlOptionCommandSpace: return u"Ctrl+Alt+Shift+Space";
#endif
    case QuickWindowHotkey::kOff: break;
  }
  return u"Off";
}

// ------------------------------------------------- a Space for each site --

// Per Profile: the picker marks the Space the person last picked for its site
// (Settings › Links turns it off). The list is the memory: newest
// first, at most kQuickWindowSiteSpaceLimit sites, each {"site", "space"}.
inline constexpr char kQuickWindowRememberSitePref[] = "crescent.quick_window_remember_site";
inline constexpr char kQuickWindowSiteSpacesPref[] = "crescent.quick_window_site_spaces";
inline constexpr size_t kQuickWindowSiteSpaceLimit = 200;

struct SiteSpace {
  std::string site;   // lower case registrable domain (or host when it has none)
  std::string space;  // a Space id
  bool operator==(const SiteSpace&) const = default;
};

// A site as the list names it: lower case, plain, no longer than a host can be.
// Empty when `site` is empty, too long or has anything but letters, digits and
// ". - _ :[]" (an IPv6 host keeps its brackets), so a URL that has no host (a
// Start Page, a data: page) is never remembered. A DNS name's trailing dot is
// dropped: "example.com." is the site "example.com" names.
inline std::string QuickWindowSiteKey(std::string_view site) {
  if (site.ends_with('.')) site.remove_suffix(1);
  if (site.empty() || site.size() > 253) return std::string();
  std::string key;
  for (const char c : site) {
    const bool plain = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_' ||
                       c == ':' || c == '[' || c == ']';
    if (c >= 'A' && c <= 'Z') {
      key.push_back(static_cast<char>(c - 'A' + 'a'));
    } else if (plain) {
      key.push_back(c);
    } else {
      return std::string();
    }
  }
  return key;
}

// What the preference holds: well-formed entries only, first one wins for a
// site, within the limit.
inline std::vector<SiteSpace> ReadSiteSpaces(const base::ListValue& list) {
  std::vector<SiteSpace> entries;
  for (const base::Value& value : list) {
    if (entries.size() >= kQuickWindowSiteSpaceLimit) break;
    const base::DictValue* record = value.GetIfDict();
    const std::string* site = record ? record->FindString("site") : nullptr;
    const std::string* space = record ? record->FindString("space") : nullptr;
    if (!site || !space || site->empty() || space->empty() || space->size() > 128 || QuickWindowSiteKey(*site) != *site)
      continue;
    if (std::ranges::any_of(entries, [&](const SiteSpace& entry) { return entry.site == *site; })) continue;
    entries.push_back({*site, *space});
  }
  return entries;
}

inline base::ListValue WriteSiteSpaces(const std::vector<SiteSpace>& entries) {
  base::ListValue list;
  for (const SiteSpace& entry : entries) {
    base::DictValue record;
    record.Set("site", entry.site);
    record.Set("space", entry.space);
    list.Append(std::move(record));
  }
  return list;
}

// `site` now goes to `space`: first in the list, the oldest dropped past the
// limit. Nothing changes for a site that isn't plain (QuickWindowSiteKey).
inline std::vector<SiteSpace> RememberSiteSpace(std::vector<SiteSpace> entries, std::string_view site,
                                                std::string_view space) {
  const std::string key = QuickWindowSiteKey(site);
  if (key.empty() || space.empty()) return entries;
  std::erase_if(entries, [&](const SiteSpace& entry) { return entry.site == key; });
  entries.insert(entries.begin(), {key, std::string(space)});
  if (entries.size() > kQuickWindowSiteSpaceLimit) entries.resize(kQuickWindowSiteSpaceLimit);
  return entries;
}

inline std::vector<SiteSpace> ForgetSiteSpace(std::vector<SiteSpace> entries, std::string_view site) {
  const std::string key = QuickWindowSiteKey(site);
  std::erase_if(entries, [&](const SiteSpace& entry) { return entry.site == key; });
  return entries;
}

// Entries for Spaces that are gone leave the list.
inline std::vector<SiteSpace> PruneSiteSpaces(std::vector<SiteSpace> entries, const std::set<std::string>& spaces) {
  std::erase_if(entries, [&](const SiteSpace& entry) { return !spaces.contains(entry.space); });
  return entries;
}

// The picker marks the remembered Space while the setting is on and that
// Space still belongs to the Profile.
inline std::string RememberedQuickWindowSpace(bool remember_on, const std::vector<SiteSpace>& entries,
                                              std::string_view site, const std::set<std::string>& spaces) {
  if (remember_on) {
    const std::string key = QuickWindowSiteKey(site);
    for (const SiteSpace& entry : entries) {
      if (!key.empty() && entry.site == key && spaces.contains(entry.space)) return entry.space;
    }
  }
  return {};
}

// Fold the query once, then compare each Space's name in display order.
inline std::u16string QuickWindowSpaceQuery(std::u16string_view query) {
  return base::i18n::FoldCase(base::TrimWhitespace(query, base::TRIM_ALL));
}

inline bool QuickWindowSpaceMatches(std::u16string_view name, std::u16string_view folded_query) {
  return folded_query.empty() || base::i18n::FoldCase(name).find(folded_query) != std::u16string::npos;
}

}  // namespace crescent
