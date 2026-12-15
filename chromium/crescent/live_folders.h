// Copyright 2026 Crescent Authors. MIT License.
// Live Folders (Arc parity): a sidebar folder that follows a feed. Its pins
// are the feed's latest items, created unloaded and replaced as the feed
// changes. Compiled with the browser view.
#pragma once
#include <string>

class BrowserWindowInterface;

namespace crescent {

// Folder record fields (sidebar folders pref): the feed address, and the
// items the feed last had ({id, url, title}; the pins it created; others in
// the folder are the user's and are never removed).
inline constexpr char kLiveFeedKey[] = "live_feed";
inline constexpr char kLiveItemsKey[] = "live_items";

// Asks for a feed address (RSS or Atom) and creates a Live Folder for it at
// the top of `space_id`.
void ShowNewLiveFolder(BrowserWindowInterface* window, const std::string& space_id);

// Refreshes every Live Folder of the window's Profile that is due (at most
// every 30 minutes each).
void RefreshLiveFolders(BrowserWindowInterface* window);

// Gives a window that opened later the Live Folder pins its Profile's other
// windows have (each window keeps its own unloaded copy). Runs once per
// window after session restore; a window that already has some of a folder's
// items is left alone, so pins the user closed stay closed.
void FillLiveFolders(BrowserWindowInterface* window);

}  // namespace crescent
