// Copyright 2026 Crescent Authors. MIT License.
// Live Folders (Arc parity): a sidebar folder that follows a feed, or that a program of the person's own fills (live-folders.toml). Its pins are the latest items,
// created unloaded and replaced as the list changes. Compiled with the browser view.
#pragma once
#include <string>

class BrowserWindowInterface;

namespace crescent {

// Folder record fields (sidebar folders pref): the feed address, and the
// items the feed last had ({id, url, title}; the pins it created; others in
// the folder are the user's and are never removed).
inline constexpr char kLiveFeedKey[] = "live_feed";
inline constexpr char kLiveItemsKey[] = "live_items";
// A folder that a program fills (live-folders.toml): the id of its [live.<id>] table. The folder keeps its items in kLiveItemsKey as a feed folder does; the browser
// keeps them out of sync (phone_sync_collect.h: CollectedPin::generated), as nothing but the program can say what they are.
inline constexpr char kLiveScriptKey[] = "live_script";
// The identities of the stored items that the person closed, unpinned, moved out of the folder or made a Favorite: no window is given them again, and the fill does not
// close or retitle a pin of theirs. An identity is forgotten once the program's answer (or the feed) no longer lists it. Feed folders and script folders alike.
inline constexpr char kLiveClosedKey[] = "live_closed";
// When the folder last took an answer from its program or feed (base::TimeToValue). A script folder without it has never loaded.
inline constexpr char kLiveUpdatedKey[] = "live_updated";
// The Profile's list of entry ids whose folder the person deleted: the file's entry does not make that folder again. (A list of text, kept by Crescent.)
inline constexpr char kLiveScriptDismissedPref[] = "crescent.live_script_dismissed";

// Asks for a feed address (RSS or Atom) and creates a Live Folder for it at
// the top of `space_id`.
void ShowNewLiveFolder(BrowserWindowInterface* window, const std::string& space_id);

// Makes the folders of live-folders.toml that are missing in the window's Profile (the first time an entry loads with its Space there; a folder the person deleted is
// not made again), and refreshes every Live Folder of the Profile that is due: a feed folder at most every 30 minutes, a script folder at its entry's `every`.
void RefreshLiveFolders(BrowserWindowInterface* window);

// The one-minute timer: runs what is due, so that no run or retry is more than a minute late. A tick that finds nothing due only compares times; every five minutes it does
// all RefreshLiveFolders does.
void TickLiveFolders(BrowserWindowInterface* window);

// "Run my programs" may have changed (the runner has been told). When it came on, every script folder of every Profile with a window is run at once.
void LiveProgramsSwitchChanged();

// "Refresh Now" in a Live Folder's menu: the folder's feed is read, or its program is run, at once (still only one at a time for the folder, whatever the number of
// windows). Does nothing for a folder that is not a Live Folder, or in a private window.
void RefreshLiveFolderNow(BrowserWindowInterface* window, const std::string& folder_id);

// Makes the folder of the entry `entry_id` of live-folders.toml in `space_id` of the window's Profile, from the Space menu's Live Folders list: for an entry whose folder
// was deleted, or whose folder was never made. The entry's id is no longer dismissed.
void MakeLiveScriptFolder(BrowserWindowInterface* window, const std::string& entry_id);

// What a Live Folder's header shows besides its name. `mark`: a small warning sign, with `tooltip` as its words; without it `tooltip` may still be a sentence for the
// folder's own tooltip ("Not updating: live-folders.toml has no [live.review]"), empty when there is nothing to say. UI thread.
struct LiveFolderNotice {
  bool mark = false;
  std::u16string tooltip;
};
LiveFolderNotice NoticeForLiveFolder(BrowserWindowInterface* window, const std::string& folder_id);

// Gives a window that opened later the Live Folder pins its Profile's other
// windows have (each window keeps its own unloaded copy). Runs once per
// window after session restore; a window that already has some of a folder's
// items is left alone, so pins the user closed stay closed.
void FillLiveFolders(BrowserWindowInterface* window);

}  // namespace crescent
