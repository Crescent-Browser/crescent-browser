// Copyright 2026 Crescent Authors. MIT License.
// Theme variables for Crescent's own pages (v0.2 step 6, docs/plans/v0.2/themes-boosts-mods.md A1): a WebUI page asks `crescentThemeReady`, gets the look of its
// tab's Space as `--crescent-*` variables (crescent/theme_vars_policy.h, native/core/config/theme_css.h), and gets them again as `crescent-theme-changed` when the
// theme, a Space's look or the tab's Space changes, exactly where the empty page's `start-page-changed` fires. The page's own `theme_vars.js` sets them on :root.
// Each data source also serves `theme.css`, linked in the page's <head>: the same variables with FIXED values (the default look), the same for every Profile and
// every Space. A request for a file does not say who asks (a trusted page such as chrome://version may link another host's stylesheet), so nothing of a person's
// look is served at a path; it comes only through the handler below, which belongs to the page's own WebUI.
//
// A page uses it by: serving theme.css (IsThemeVarsCssPath, ThemeVarsFallbackCss) and theme_vars.js (embedded with its own files), and adding the handler
// (AddThemeVariablesHandler). The empty page (start_page_ui.cc) does; the page renderer of v0.2 row 20 will.
#pragma once

#include <string>
#include <string_view>


class BrowserWindowInterface;
class Profile;

namespace content {
class WebContents;
class WebUI;
}  // namespace content

namespace crescent {

struct ThemeTokens;  // crescent/themes.h

inline constexpr char kThemeVarsCssPath[] = "theme.css";
inline constexpr char kThemeVarsScriptPath[] = "theme_vars.js";
inline constexpr char kThemeVarsReadyMessage[] = "crescentThemeReady";
inline constexpr char kThemeVarsChangedEvent[] = "crescent-theme-changed";

// Whether a request to a data source (its path, with any query or fragment) is for theme.css.
inline bool IsThemeVarsCssPath(std::string_view path) {
  path = path.substr(0, path.find_first_of("?#"));
  return path == kThemeVarsCssPath;
}

// The look the page in `contents` shows: that of its tab's own Space, a page in a Space that is not shown keeping its look. A page that is no tab (a side panel)
// takes the active Space of `owner`, the window it belongs to; with no owner, a private window and a Guest window take the Profile's current look, the Space the
// Profile last showed.
ThemeTokens ThemeTokensForContents(content::WebContents* contents, BrowserWindowInterface* owner = nullptr);

// The window an extension's page is in, as Chromium answers the extension's own chrome.windows.getCurrent(): the window that holds its tab, or the one its side panel is open
// in. Null for a page that is no extension's, or in no window. (Here because this file is compiled with the browser view, which may ask Chromium's extension system.)
BrowserWindowInterface* WindowOfExtensionPage(content::WebContents* contents);

// theme.css: the variables of the default look, in the light and dark schemes (`@media (prefers-color-scheme: light)`), as ":root { ... }". The same text for
// everyone: it takes no Profile and no Space, so no look of a person can be in it.
std::string ThemeVarsFallbackCss();

// Adds the handler for `crescentThemeReady` and `crescent-theme-changed` to `web_ui`. A page that is not in a tab says the window it is in with `owner`.
void AddThemeVariablesHandler(content::WebUI* web_ui, BrowserWindowInterface* owner = nullptr);

}  // namespace crescent
