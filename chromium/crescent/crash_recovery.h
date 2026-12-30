// Copyright 2026 Crescent Authors. MIT License.
#pragma once

// The start after an unclean exit (crash, force quit, power cut, SIGKILL).
//
// The last session comes back by itself, as after a quit: the pins and the Today
// tabs, in their windows, in every Profile (ExitTypeService,
// chrome/browser/sessions). Chromium would ask first, in each Profile's window,
// and write no session until it is answered; a person who goes between the Spaces
// of several Profiles has those windows one behind the other, answers the one in
// front, and would lose the tabs of the others.
//
// It still asks ("Restore pages?") when the last starts each stopped soon, as what
// comes back may be what stops the browser (the pages come back without an answer
// once that start has lasted), and when the setting for the start is not to open
// the last session. A pin is a saved item (Cmd+D) and
// does not wait for that answer: the start restores the pins at once, unloaded, in
// the windows they were in (a "pins only" session restore), and the bubble's
// Restore adds only what is not there yet. Everything that decides what to restore
// is here, with no browser types, so it is checked by crash_recovery_smoke.cc.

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

namespace crescent {

// How many starts in a row brought a Profile's session back and then stopped before
// they had lasted: kStartLasted, and longer while restored pages are still loading
// in the background, for five minutes at most. A start that lasts, and a quit, end the row.
inline constexpr char kQuickStopsPref[] = "crescent.quick_stops";
inline constexpr base::TimeDelta kStartLasted = base::Seconds(60);
inline constexpr bool AsksBeforeReopening(int quick_stops) { return quick_stops >= 3; }

// What the question says under "Restore pages?": that nothing is gone, and what happens without an answer.
inline constexpr char16_t kPagesWaitText[] =
    u"Crescent stopped soon after its last few starts, so your tabs wait. They are saved, and open by themselves in a minute.";
inline constexpr char16_t kPagesSavedText[] = u"Crescent did not close properly. Your tabs from last time are saved.";

// The Profiles the start itself opens (their windows were open when the browser last ran): only their windows may be
// hidden again behind the one in front (crescent/space_picture_policy.h). One opened later is one the person asked for.
void NoteOpenedAtStart(const std::string& profile_key);
bool WasOpenedAtStart(const std::string& profile_key);
// How long ago the start opened it; nullopt for one it did not open.
std::optional<base::TimeDelta> SinceOpenedAtStart(const std::string& profile_key);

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
  // Only the pins (the start after an unclean exit, when it asks about the rest).
  kPinsOnly,
  // Only the Today tabs (a window asked for after the last one was closed: it
  // gets the pins the Profile keeps, which the file's may be older than).
  kTodayOnly,
};

// Whether a start restores the pins alone: one after an unclean exit that asks, for a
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
  bool empty() const { return keys_.empty(); }

 private:
  std::set<std::string> keys_;
};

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
    keep.push_back(wanted && !held);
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
// Returns the folder made, or an empty path when there was nothing to copy, or (on Windows) a file of it could not be read.
base::FilePath BackUpLastSession(const base::FilePath& profile_dir,
                                 const base::FilePath& sessions_dir_name,
                                 const std::vector<base::FilePath>& source_dir_names,
                                 base::Time now,
                                 size_t keep);

}  // namespace crescent
