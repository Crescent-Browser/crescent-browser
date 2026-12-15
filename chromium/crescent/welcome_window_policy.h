// Copyright 2026 Crescent Authors. MIT License.
// Where the main Welcome page may be shown (chrome://crescent-welcome/): only in its own setup window (the ProfilePicker's first-run window), never as a tab of a
// browser window. Pure, so that mac_sync_smoke can check it without a browser. No Chromium types.
//
// Why: Welcome is the first-run flow, with its own window, keep-alive and shutdown handling and no tab strip. A tab of it inside a browser window shows setup next to
// a half-finished browser and cannot be completed the way the window can. The app itself always opens it through ProfilePicker; a test harness that opens it as a tab
// (a debugging-port createTarget) or a stale restored tab must be moved out of the tab strip, not left there.
#ifndef CRESCENT_WELCOME_WINDOW_POLICY_H_
#define CRESCENT_WELCOME_WINDOW_POLICY_H_

#include <string_view>

namespace crescent::welcome_window {

// What a navigation committed to chrome://crescent-welcome/<path> is. Only the main page (an empty path, or "welcome.html") is Welcome; Getting Started ("guide"),
// the practice page and every resource they load are other pages of the same WebUI and stay ordinary tabs.
inline bool IsMainWelcomePath(std::string_view path_without_leading_slash) {
  path_without_leading_slash = path_without_leading_slash.substr(0, path_without_leading_slash.find_first_of("?#"));
  return path_without_leading_slash.empty() || path_without_leading_slash == "welcome.html";
}

struct Facts {
  bool main_welcome_page = false;  // the committed address is the main page (IsMainWelcomePath)
  bool in_tab_strip = false;       // the page is a tab of a browser window (the picker's contents are not in any tab strip)
  bool regular_profile = false;    // Incognito and Guest windows never get the setup window
  bool picker_available = false;   // this build shows Welcome in the ProfilePicker window (ENABLE_DICE_SUPPORT); elsewhere the tab is the only place
  bool already_moved = false;      // this page was moved once (never loops)
};

// Close the tab and show the window instead.
inline bool MoveToWindow(const Facts& f) {
  return f.main_welcome_page && f.in_tab_strip && f.regular_profile && f.picker_available && !f.already_moved;
}

// A window that is the only one tab: the tab goes to a new tab page rather than closing the window with it.
inline bool KeepWindowOpen(int tabs_in_window) { return tabs_in_window <= 1; }

}  // namespace crescent::welcome_window

#endif  // CRESCENT_WELCOME_WINDOW_POLICY_H_
