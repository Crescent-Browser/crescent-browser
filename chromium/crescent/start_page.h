// Copyright 2026 Crescent Authors. MIT License.
// The empty page's address, for the Chromium code that sends a new tab to it
// (chrome/browser/search/search.cc). Everything else about the page is in
// crescent/start_page_policy.h and start_page_ui.cc.
#pragma once

#include <string>

#include "base/command_line.h"
#include "components/prefs/pref_service.h"
#include "crescent/start_page_urls.h"
#include "url/gurl.h"

class Profile;

namespace content {
class WebUIConfigMap;
}

namespace crescent {

inline bool IsBlankStartPageURL(const GURL& url) {
  return url.SchemeIs("chrome") && url.host() == kStartPageHost && url.query() == "blank";
}
// Shows Chromium's own New Tab Page instead, to compare the two. A developer switch only: no Settings choice,
// pref or policy of Crescent's brings back a page with a logo or a search field (owner decision 2026-12-06).
// A policy's or an extension's new tab page replaces chrome://newtab before this rewrite runs, and stays.
inline constexpr char kStockNewTabPageSwitch[] = "crescent-stock-new-tab-page";

inline bool StockNewTabPageRequested() {
  return base::CommandLine::InitializedForCurrentProcess() &&
         base::CommandLine::ForCurrentProcess()->HasSwitch(kStockNewTabPageSwitch);
}

inline bool IsStartPageURL(const GURL& url) {
  return url.SchemeIs("chrome") && url.host() == kStartPageHost;
}

// A page a new tab shows before it has one of its own: the empty page, or
// Chromium's New Tab Page under any of its names. Not chrome://crescent-start/?page=: that address alone does not make a tab an empty one (the mark does, start_slot.h).
inline bool IsNewTabPageURL(const GURL& url) {
  if (!url.SchemeIs("chrome")) return false;
  if (url.host() == kStartPageHost && url.query().starts_with("page=")) return false;
  const std::string host(url.host());
  return host == "newtab" || host == "new-tab-page" || host == "new-tab-page-third-party" ||
         host == kStartPageHost;
}

// The address a new tab gets where the empty page would show (crescent/start_slot.h): the empty page, one of the person's pages or a mod's start page. The browser sets the
// provider when it registers chrome://crescent-start; until then, and in every program without it, the empty page.
using StartPageProvider = GURL (*)(Profile* profile);
void SetStartPageProvider(StartPageProvider provider);
GURL StartPageUrlFor(Profile* profile);

// Registers chrome://crescent-start (start_page_ui.cc).
void RegisterStartPageWebUIConfig(content::WebUIConfigMap& map);

}  // namespace crescent
