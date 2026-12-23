// Copyright 2026 Crescent Authors. MIT License.
#pragma once

// Saved pins after an unclean exit (crash, force quit, SIGKILL).
//
// Chromium starts such a launch with one new window and a "Restore pages?"
// bubble, and its session service writes nothing until the person answers. A
// pin is a saved item (Cmd+D): it must not wait for that answer. The start
// restores the pins of the last session at once, unloaded, in the windows they
// were in (a "pins only" session restore), and the bubble's Restore adds only
// what is not there yet. Everything that decides what to restore is here, with
// no browser types, so it is checked by crash_recovery_smoke.cc.

#include <algorithm>
#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/time/time.h"

class Profile;
namespace sessions {
struct SessionWindow;
}
namespace content {
class WebContents;
}

namespace crescent {

// One tab of a saved session window, as far as recovery is concerned.
struct RecoveryTab {
  RecoveryTab();
  RecoveryTab(const RecoveryTab&);
  RecoveryTab& operator=(const RecoveryTab&);
  ~RecoveryTab();

  bool pinned = false;
  // The pin's identity (kArchiveTabIdentityKey); empty for a pin an older build
  // saved.
  std::string identity;
  // Its saved address (kSavedURLKey), or the page's own when it has none.
  std::string url;
  std::string space_id;
  // Tabs with the same value (0 or more) are the panes of one split view; -1 is
  // a tab that is in none.
  int split = -1;
};

enum class RecoveryMode {
  // Every tab, minus the pins that are already there (the bubble's Restore).
  kAll,
  // Only the pins (the start after an unclean exit).
  kPinsOnly,
  // Only the Today tabs (a window asked for after the last one was closed: it
  // gets the pins the Profile keeps, which the file's may be older than).
  kTodayOnly,
};

// Whether a start restores the pins by itself: one after an unclean exit, for a
// Profile that keeps a session (not a guest or Incognito one).
inline bool RestoresPinsAtCrashedStart(bool post_crash_launch, bool off_the_record) {
  return post_crash_launch && !off_the_record;
}

// The pins a window already has. A pin is matched by its identity; one without
// identity (an older build's) by its saved address and Space. A pin that is
// added is known by both, so a session's older pin finds a live pin that has
// since been given an identity.
class PresentPins {
 public:
  PresentPins();
  ~PresentPins();

  void Add(const std::string& identity, const std::string& url, const std::string& space_id) {
    if (!identity.empty()) keys_.insert("i\n" + identity);
    if (!url.empty()) keys_.insert("u\n" + space_id + "\n" + url);
  }
  bool Has(const RecoveryTab& tab) const {
    if (!tab.identity.empty()) return keys_.contains("i\n" + tab.identity);
    return !tab.url.empty() && keys_.contains("u\n" + tab.space_id + "\n" + tab.url);
  }
  // A pin removed from the Profile since the session was written (unpinned, closed, removed on another computer): it does not come back as a pin, in any window.
  void Removed(const std::string& identity) {
    if (!identity.empty()) removed_.insert(identity);
  }
  bool IsRemoved(const RecoveryTab& tab) const { return removed_.contains(tab.identity); }
  // A removed pin whose page an unpin left open, by its tab's id in the session: that one tab of the saved session is an ordinary tab now (MakeUnpinned).
  void Unpinned(const std::string& identity, int session_tab) {
    if (!identity.empty()) unpinned_.insert({identity, session_tab});
  }
  bool WasUnpinned(const std::string& identity, int session_tab) const { return unpinned_.contains({identity, session_tab}); }
  // A saved tab that this run's pins-only start has put back: what became of the tab since is what it is, so the Restore that follows does not make it again (MakeUnpinned).
  void PutBack(int session_tab) { put_back_.insert(session_tab); }
  bool WasPutBack(int session_tab) const { return put_back_.contains(session_tab); }
  bool empty() const { return keys_.empty() && removed_.empty(); }

 private:
  std::set<std::string> keys_, removed_;
  std::set<std::pair<std::string, int>> unpinned_;
  std::set<int> put_back_;
};

// The keys of a saved tab's data that only a pin has (chrome/browser/ui/tabs/crescent_stash.h, which this does not see; window_pins.cc checks they are the same).
inline constexpr char kRecoverySavedURLKey[] = "crescent.saved_url.v1";
inline constexpr char kRecoveryKeptPinKey[] = "crescent.kept_pin.v1";
inline constexpr char kRecoveryStashedKey[] = "crescent.stashed.v1";
inline constexpr char kRecoveryFavoriteKey[] = "crescent.favorite.v1";
inline constexpr char kRecoveryFolderKey[] = "crescent.folder_id.v1";
inline constexpr char kRecoverySnoozeKey[] = "crescent.snooze_until.v1";
inline constexpr char kRecoveryPinAddedKey[] = "crescent.pin_added.v1";
inline constexpr char kRecoveryPinOpenedKey[] = "crescent.pin_opened.v1";

// The session was written while a page was still a pin and the person unpinned it just before a crash: its saved tab is made the ordinary tab the unpin left, with its
// history. It keeps its name and emoji and waits to be pinned again at its saved address, as after any unpin (crescent_stash.cc SetPinned), and takes an identity of
// its own when restored: the pin's is a removed one.
void MakeUnpinned(sessions::SessionWindow& window, const PresentPins& present);

// Tells `present` the pins removed from `profile` that a saved session may still hold, an unpin still waiting to be carried out included. Every restore asks it
// (chrome/browser/sessions/session_restore.cc); it is defined with the window pins (window_pins.cc).
void AddRemovedPins(Profile* profile, PresentPins* present);
// Says a pin was brought back by a session restore, which tells it from one made since (kept_pins.h). `pins_only_from`: after the start that restores the pins only,
// the id the tab had in that session, which stays the one to recover until the crash question is answered; 0 otherwise. Defined with the window pins too.
void NotePinRestored(content::WebContents* contents, int pins_only_from);
// The same for a tab that is not pinned. One of a session older than the pin that has its identity gets one of its own at once: moved to another Space with the pin's, it would read as
// the pin being unpinned.
void NoteTabRestored(content::WebContents* contents);

// What a tab the pins-only start put back was in the session it came from, which stays the one to recover until the crash question is answered.
struct SessionOrigin {
  int tab = 0;           // its id there
  std::string identity;  // its pin's identity there
  std::string pin;       // the identity of that pin now: the put-back pass may have given it the saved one (kept_pins.h)
};

// The notes (pin identity, session tab id) of a tab an unpin of `identity` leaves open (kUnpinnedTabsPref): as it is now, and as the session it was put back from has
// it (`restored_from`: id now -> that), which is all a second crash before the question is answered leaves to know it by.
inline std::vector<std::pair<std::string, int>> UnpinNotes(const std::string& identity, int tab, const std::map<int, SessionOrigin>& restored_from) {
  std::vector<std::pair<std::string, int>> notes = {{identity, tab}};
  if (const auto from = restored_from.find(tab); from != restored_from.end()) notes.emplace_back(from->second.identity, from->second.tab);
  return notes;
}

// A renamed pin that is gone (`gone`: the identities being noted as removed) is gone under the identity the session to recover has it by too.
inline void AddFormerIdentities(std::set<std::string>& gone, const std::map<int, SessionOrigin>& restored_from) {
  std::set<std::string> former;
  for (const auto& [tab, from] : restored_from)
    if (from.pin != from.identity && gone.contains(from.pin)) former.insert(from.identity);
  gone.merge(former);
}

// Tells `present` the saved tabs the pins-only start of this run put back in the Profile (`restored_from`: id now -> what it was in that session). A pin renamed since
// is there under its new identity: the saved entry, with the old one, is not a second pin to make.
inline void AddPutBack(PresentPins& present, const std::map<int, SessionOrigin>& restored_from) {
  for (const auto& [tab, from] : restored_from) {
    present.PutBack(from.tab);
    if (from.pin != from.identity) present.Add(from.identity, std::string(), std::string());
  }
}

// Which tabs of a saved window to restore, in order. The panes of a split view
// are kept or skipped together: the split is skipped when any pane of it is
// already there (it was put there as a whole), and a split view with any pane
// pinned is a pinned one (it is pinned as a whole): kept in pins-only mode, left
// out in Today-only mode.
inline std::vector<bool> TabsToRestore(const std::vector<RecoveryTab>& tabs,
                                       RecoveryMode mode,
                                       const PresentPins& present) {
  std::map<int, std::pair<bool, bool>> splits;  // pinned, present
  for (const RecoveryTab& tab : tabs) {
    if (tab.split < 0) continue;
    auto& [pinned, held] = splits[tab.split];
    pinned = pinned || tab.pinned;
    held = held || (tab.pinned && present.Has(tab));
  }
  std::vector<bool> keep;
  keep.reserve(tabs.size());
  for (const RecoveryTab& tab : tabs) {
    bool pinned = tab.pinned;
    bool held = tab.pinned && present.Has(tab);
    if (tab.split >= 0) {
      pinned = splits[tab.split].first;
      held = splits[tab.split].second;
    }
    const bool wanted = mode == RecoveryMode::kAll || pinned == (mode == RecoveryMode::kPinsOnly);
    keep.push_back(wanted && !held && !(pinned && present.IsRemoved(tab)));
  }
  return keep;
}

// The selected tab's index once the tabs that are not kept are gone: its own
// place when it is kept, otherwise the next kept tab's (the last one if none
// follows). 0 when nothing is kept.
inline int SelectedAfterTrim(const std::vector<bool>& keep, int selected) {
  int kept_before = 0;
  int kept = 0;
  for (size_t i = 0; i < keep.size(); ++i) {
    if (!keep[i]) continue;
    ++kept;
    if (static_cast<int>(i) < selected) ++kept_before;
  }
  return kept == 0 ? 0 : std::min(kept_before, kept - 1);
}

// The Profiles whose pins are being brought back after an unclean exit. A
// Profile in it is "restoring" to everything that reads its windows to publish
// them (Mac sync, phone sync): until its pins are back it has none, and
// publishing that would tell the Hub they were deleted. Keyed by the Profile's
// folder, so a Profile that is gone leaves nothing dangling.
class CrashPinsGuard {
 public:
  CrashPinsGuard();
  ~CrashPinsGuard();

  // Idempotent.
  void Begin(const std::string& profile_key) { active_.insert(profile_key); }
  // Called when the restore is over, however it ended. Idempotent.
  void End(const std::string& profile_key) { active_.erase(profile_key); }
  bool Active(const std::string& profile_key) const { return active_.contains(profile_key); }

 private:
  std::set<std::string> active_;
};

// The process-wide guard, which sync reads.
CrashPinsGuard& CrashPins();
inline bool CrashPinsRestoreActive(const std::string& profile_key) {
  return CrashPins().Active(profile_key);
}

// Which window the pins of each saved session window were put in, so the
// bubble's Restore puts the rest of that window's tabs in the same one. The
// ids are the session's window id and the browser's own session id.
class RestoredWindows {
 public:
  RestoredWindows();
  ~RestoredWindows();

  void Note(const std::string& profile_key, int session_window, int browser) {
    windows_[profile_key][session_window] = browser;
  }
  std::optional<int> Find(const std::string& profile_key, int session_window) const {
    const auto profile = windows_.find(profile_key);
    if (profile == windows_.end()) return std::nullopt;
    const auto it = profile->second.find(session_window);
    if (it == profile->second.end()) return std::nullopt;
    return it->second;
  }
  // The browser holds the pins of some saved window.
  bool Claimed(const std::string& profile_key, int browser) const {
    const auto profile = windows_.find(profile_key);
    if (profile == windows_.end()) return false;
    return std::ranges::any_of(profile->second, [browser](const auto& entry) { return entry.second == browser; });
  }
  void Clear(const std::string& profile_key) { windows_.erase(profile_key); }

 private:
  std::map<std::string, std::map<int, int>> windows_;
};

RestoredWindows& CrashPinWindows();

// A copy of the last session's files, made before the session service starts
// writing again after an unclean exit: Sessions/crescent-crash-<ms>/<folder>/.
// The newest `keep` copies stay. Chromium's own cleanup only looks at files, so
// it leaves these folders alone. Blocking: call it from a thread pool task.
// Returns the folder made, or an empty path when there was nothing to copy.
base::FilePath BackUpLastSession(const base::FilePath& profile_dir,
                                 const base::FilePath& sessions_dir_name,
                                 const std::vector<base::FilePath>& source_dir_names,
                                 base::Time now,
                                 size_t keep);

}  // namespace crescent
