// Copyright 2026 Crescent Authors. MIT License.
// What the browser does with its Live Folders, for every Profile: makes the folders of live-folders.toml, runs what is due, takes the answers into every window of the
// Profile, gives a window that opens later the folder's pins, and stops the runs of a Profile that has no window left. Windows, pins, the network and the program runner are
// behind the interfaces below: crescent/live_folders.cc gives the browser's, and live_script_smoke gives stand-ins and runs this very code. What a folder holds and says as plain
// functions is crescent/live_script_state.h. UI thread.
#ifndef CRESCENT_LIVE_FOLDER_ENGINE_H_
#define CRESCENT_LIVE_FOLDER_ENGINE_H_

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "crescent/live_folders.h"
#include "crescent/live_script_state.h"
#include "crescent/script_runner.h"
#include <native/core/config/live_folders_map.h>

class GURL;
class PrefService;

namespace crescent {

// The name a feed folder has until its feed gives one.
inline constexpr char kLiveFeedPlaceholderName[] = "Live Folder";

// How often a feed folder is read, and how often a tick does the whole pass (makes folders whose Space has come, writes the status) and not only the runs that are due.
inline constexpr base::TimeDelta kLiveFeedEvery = base::Minutes(30);
inline constexpr base::TimeDelta kLiveFullPassEvery = base::Minutes(5);

// An unloaded pin of a Live Folder, to be made in a window.
struct LivePin {
  std::string identity, url, title, folder;
};

// What a feed's address gave: the feed's title, and its items as the folder shows them.
struct LiveFeedAnswer {
  std::string title;
  std::vector<config::LiveItem> items;
};

// A tab of a window, pinned or not.
struct LiveTab {
  std::string identity;
  std::string folder;  // the sidebar folder it is in: "" for none, and for a Favorite
  bool pinned = false;
  bool unloaded = false;  // it has not loaded (or was unloaded again): there is no page to keep
};

// A pin as the Profile keeps it, whatever windows are open (crescent/window_pins.h).
struct LiveKeptPin {
  std::string identity, url;
  std::string folder;  // as LiveTab's
};

// One normal window of a Profile that can show Spaces.
class LiveFolderWindow {
 public:
  virtual ~LiveFolderWindow() = default;
  // The pins and tabs the window holds. `tab` below is a place in what this last gave.
  virtual std::vector<LiveTab> Tabs() = 0;
  virtual void AddPins(const std::vector<LivePin>& pins, const std::string& space_id) = 0;
  // Closes the pinned tab, as the fill closes its own (not as the person does).
  virtual void ClosePin(size_t tab) = 0;
  // The pin takes the title when it is not open yet; returns whether it did.
  virtual bool RetitleUnopened(size_t tab, const std::string& title) = 0;
  // Keep as Pin: the pinned tab becomes the person's own pin. It gets a new identity, goes to the end of the person's pins in its folder, and the Profile's other
  // windows are given that pin. Returns the new identity; empty when nothing was done.
  virtual std::string MakeOwnPin(size_t tab) = 0;
  // The window's copy of a pin that is one no more goes now: closed, or (`keep_page`) left open as an ordinary tab under an identity of its own.
  virtual void LetGoOfCopy(size_t tab, bool keep_page) = 0;
  // The pinned tabs at `closing` are about to close: a window that would be left without a tab, or a Space without one while others have some, is given one first.
  virtual void MakeRoomFor(const std::vector<size_t>& closing) = 0;
  // The sidebar is drawn again.
  virtual void Redraw() = 0;
};

// One Profile.
class LiveFolderProfile {
 public:
  virtual ~LiveFolderProfile() = default;
  // Names the Profile for as long as the browser runs (its path).
  virtual std::string Key() = 0;
  // As live-folders.toml names it.
  virtual std::string Name() = 0;
  virtual bool IsPrivate() = 0;
  virtual PrefService* Prefs() = 0;
  virtual std::vector<std::unique_ptr<LiveFolderWindow>> Windows() = 0;
  // The pins the Profile keeps.
  virtual std::vector<LiveKeptPin> KeptPins() = 0;
  // The Profile stops keeping the pin (crescent/window_pins.h).
  virtual void ForgetPin(const std::string& identity) = 0;
  // `identity` names no pin any more, though one of the tabs that held it may stay under another: the Profile stops keeping it, and no later report of it makes it
  // a pin again (crescent/window_pins.h NotifyPinGone).
  virtual void DropPin(const std::string& identity) = 0;
  virtual void UpdatePinTitle(const std::string& identity, const std::string& title) = 0;
  // The identity of a new item, made from `text`.
  virtual std::string IdentityFor(const std::string& text) = 0;
  // Reads the feed at `address`; `done` gets nothing when it could not be read or is not a feed.
  virtual void FetchFeed(const GURL& address, base::OnceCallback<void(std::optional<LiveFeedAnswer>)> done) = 0;
};

// The browser.
class LiveFolderHost {
 public:
  virtual ~LiveFolderHost() = default;
  // The Profiles that have a window, and one of them by its key (null when it has no window).
  virtual std::vector<std::string> ProfileKeys() = 0;
  virtual std::unique_ptr<LiveFolderProfile> FindProfile(const std::string& key) = 0;
  // ScriptRunner::Run, Cancel and CancelUnlessStarted.
  virtual uint64_t RunProgram(ScriptRequest request, base::OnceCallback<void(ScriptResult)> done) = 0;
  virtual void CancelProgram(uint64_t run) = 0;
  virtual void CancelProgramUnlessStarted(uint64_t run) = 0;
  // ScriptRunner::StartRefusal: why no program can start now; empty when they can.
  virtual std::string ProgramsRefusal() = 0;
  // Where `file`, which declares an entry (config::LiveFolderEntry::file), is; empty when there is no config folder.
  virtual base::FilePath DeclaringFile(const std::string& file) = 0;
  virtual base::TimeTicks Ticks() = 0;
  virtual base::Time Now() = 0;
  // Writes a time for the person to read.
  virtual std::string ClockText(base::Time time) = 0;
};

// A feed address the browser reads: http or https, a real host, no user name or password.
bool IsLiveFeedAddress(const GURL& url);

// The person closed (or unpinned) the pin `identity` in a Profile with these prefs: a Live Folder that holds it as an item does not give it back while it stays listed.
// Only the person's unpin comes here (crescent/window_pins.cc); the fill closing its own pins does not.
void NoteLiveItemRemoved(PrefService* prefs, const std::string& identity);

class LiveFolderEngine {
 public:
  explicit LiveFolderEngine(LiveFolderHost* host);
  LiveFolderEngine(const LiveFolderEngine&) = delete;
  LiveFolderEngine& operator=(const LiveFolderEngine&) = delete;
  ~LiveFolderEngine();

  // The whole pass for a Profile: makes the folders the file's entries lack, runs what is due, writes the status and draws what changed. Does nothing for a private
  // Profile, or one with no window.
  void Refresh(LiveFolderProfile& profile);
  // The timer's pass: runs what is due, and every kLiveFullPassEvery does the whole pass.
  void Tick(LiveFolderProfile& profile);
  // "Refresh Now" in a folder's menu.
  void RefreshNow(LiveFolderProfile& profile, const std::string& folder_id);
  // The Space menu's Live Folders: the entry is no longer dismissed, and its folder is made.
  void MakeScriptFolder(LiveFolderProfile& profile, const std::string& entry_id);
  // Gives a window that opened later the Live Folder pins, except those the person closed. A window that has some of a folder's items is left alone.
  void Fill(LiveFolderProfile& profile, LiveFolderWindow& window);
  // "Run my programs" may have changed. When it came on, every script folder of every Profile with a window is due at once. The first look refreshes every
  // Profile with a window, so a folder that was due while the switch was not yet read runs then, without making the others due.
  void SwitchChanged();
  // The Profile's last window closed: its program runs that wait or run are cancelled, and nothing is recorded for them.
  void LastWindowClosed(const std::string& profile_key);
  // Keep as Pin on the live row at `tab` of `window` (a place in what its Tabs() last gave): the row becomes the person's pin under a new identity, and the old
  // identity is closed, so the program never adds that address to the folder again. The other windows' copies of the old identity go at once, as after an unpin,
  // so that none of them is a pin the person could change before the next pin-sync pass. False when the tab is no live row.
  bool KeepAsPin(LiveFolderProfile& profile, LiveFolderWindow& window, size_t tab);
  // Remove on a live row: its identity stays closed while the program lists it, and its tabs close in every window, with no Archive entry.
  bool RemoveRow(LiveFolderProfile& profile, const std::string& folder_id, const std::string& identity);
  // What a folder's header shows besides its name.
  LiveFolderNotice Notice(LiveFolderProfile& profile, const std::string& folder_id);

 private:
  struct Running {
    uint64_t token = 0;        // names this run to its answer
    std::string profile;       // the Profile it is for
    uint64_t program_run = 0;  // ScriptRunner's number; 0 for a feed
    bool program = false;
  };

  bool MakeMissingFolders(LiveFolderProfile& profile);
  // Starts what is due. True when something may have changed what a header says.
  bool RunDue(LiveFolderProfile& profile);
  void RunFeed(LiveFolderProfile& profile, const std::string& folder_id, const GURL& address, bool force);
  bool RunScript(LiveFolderProfile& profile, const std::string& folder_id, const config::LiveFolderEntry& entry, bool force);
  // The run `token` of the folder, taken off the list; none when it was cancelled or another has taken its place.
  std::optional<Running> Take(const std::string& folder_id, uint64_t token);
  void ScriptRan(std::string folder_id, std::string entry_id, std::string input, uint64_t token, ScriptResult result);
  void FeedRead(std::string folder_id, uint64_t token, std::optional<LiveFeedAnswer> answer);
  void Apply(LiveFolderProfile& profile, const std::string& folder_id, const std::string& feed_title, const std::vector<config::LiveItem>& items);
  void Publish(LiveFolderProfile& profile);
  void RedrawAll(LiveFolderProfile& profile);
  void RedrawIfNoticesChanged(LiveFolderProfile& profile);

  const raw_ptr<LiveFolderHost> host_;
  std::map<std::string, Running> runs_;                // by folder id
  std::map<std::string, base::TimeTicks> last_full_;   // by Profile key
  std::map<std::string, std::u16string> drawn_;        // by folder id: the notice the windows drew
  std::optional<bool> programs_allowed_;
  uint64_t last_token_ = 0;
  base::WeakPtrFactory<LiveFolderEngine> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_LIVE_FOLDER_ENGINE_H_
