// Copyright 2026 Crescent Authors. MIT License.
// Synthetic checks of what the start after an unclean exit restores (crash_recovery.h): pins only, not twice.
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "base/at_exit.h"
#include "base/check.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/time/time.h"
#include "components/sessions/core/session_types.h"
#include "crescent/archive_keys.h"
#include "crescent/crash_recovery.h"
#include "crescent/pin_state.h"
#include "url/gurl.h"

namespace {

using crescent::PresentPins;
using crescent::RecoveryMode;
using crescent::RecoveryTab;

RecoveryTab Make(bool pinned, const std::string& identity, const std::string& url, const std::string& space, int split) {
  RecoveryTab tab;
  tab.pinned = pinned;
  tab.identity = identity;
  tab.url = url;
  tab.space_id = space;
  tab.split = split;
  return tab;
}
RecoveryTab Pin(const std::string& identity, const std::string& url, const std::string& space = "space-a", int split = -1) {
  return Make(true, identity, url, space, split);
}
RecoveryTab Today(const std::string& url, int split = -1) { return Make(false, "", url, "space-a", split); }

void TestPinsOnlyAndPresent() {
  const std::vector<RecoveryTab> tabs = {Pin("id-1", "https://one.example/"), Today("https://today.example/"),
                                         Pin("", "https://old.example/"), Today("https://other.example/")};
  // Pins-only: the pins, the Today tabs left for the bubble.
  CHECK(crescent::TabsToRestore(tabs, RecoveryMode::kPinsOnly, PresentPins()) == std::vector<bool>({true, false, true, false}));
  // The bubble's Restore with nothing there: everything.
  CHECK(crescent::TabsToRestore(tabs, RecoveryMode::kAll, PresentPins()) == std::vector<bool>({true, true, true, true}));
  // A pin with identity is skipped when its identity is there (whatever its address has become).
  PresentPins present;
  present.Add("id-1", "https://moved.example/", "space-a");
  CHECK(crescent::TabsToRestore(tabs, RecoveryMode::kAll, present) == std::vector<bool>({false, true, true, true}));
  CHECK(crescent::TabsToRestore(tabs, RecoveryMode::kPinsOnly, present) == std::vector<bool>({false, false, true, false}));
  // A pin with identity is not matched by address alone.
  PresentPins by_address;
  by_address.Add("", "https://one.example/", "space-a");
  CHECK(crescent::TabsToRestore(tabs, RecoveryMode::kAll, by_address)[0]);
  // A pin without identity is matched by saved address and Space; another Space is another pin.
  PresentPins old_pin;
  old_pin.Add("id-new", "https://old.example/", "space-a");
  CHECK(!crescent::TabsToRestore(tabs, RecoveryMode::kAll, old_pin)[2]);
  PresentPins other_space;
  other_space.Add("id-new", "https://old.example/", "space-b");
  CHECK(crescent::TabsToRestore(tabs, RecoveryMode::kAll, other_space)[2]);
  // A Today tab is never matched against pins, even at the address of one.
  PresentPins same_address;
  same_address.Add("id-2", "https://today.example/", "space-a");
  CHECK(crescent::TabsToRestore(tabs, RecoveryMode::kAll, same_address)[1]);
  // A pin with neither identity nor address is kept (nothing to match it by).
  CHECK(crescent::TabsToRestore({Pin("", "")}, RecoveryMode::kAll, old_pin)[0]);
}

void TestSplits() {
  // A pinned split view (two panes) beside a pin and a Today split view.
  const std::vector<RecoveryTab> tabs = {Pin("a", "https://a.example/", "space-a", 0), Pin("b", "https://b.example/", "space-a", 0),
                                         Pin("c", "https://c.example/"), Today("https://t1.example/", 1), Today("https://t2.example/", 1)};
  CHECK(crescent::TabsToRestore(tabs, RecoveryMode::kPinsOnly, PresentPins()) == std::vector<bool>({true, true, true, false, false}));
  CHECK(crescent::TabsToRestore(tabs, RecoveryMode::kAll, PresentPins()) == std::vector<bool>({true, true, true, true, true}));
  // One pane there: both are skipped (it is there as a whole), in either mode.
  PresentPins one_pane;
  one_pane.Add("b", "https://b.example/", "space-a");
  CHECK(crescent::TabsToRestore(tabs, RecoveryMode::kAll, one_pane) == std::vector<bool>({false, false, true, true, true}));
  CHECK(crescent::TabsToRestore(tabs, RecoveryMode::kPinsOnly, one_pane) == std::vector<bool>({false, false, true, false, false}));
  // A split view with one pinned pane is a pinned one: kept whole in pins-only mode.
  const std::vector<RecoveryTab> mixed = {Pin("a", "https://a.example/", "space-a", 0), Today("https://t.example/", 0)};
  CHECK(crescent::TabsToRestore(mixed, RecoveryMode::kPinsOnly, PresentPins()) == std::vector<bool>({true, true}));
  PresentPins pinned_pane;
  pinned_pane.Add("a", "", "space-a");
  CHECK(crescent::TabsToRestore(mixed, RecoveryMode::kAll, pinned_pane) == std::vector<bool>({false, false}));
}

// A pin removed since the session was written does not come back, whatever else is there.
void TestRemoved() {
  const std::vector<RecoveryTab> tabs = {Pin("a", "https://a.example/"), Pin("b", "https://b.example/"), Make(false, "c", "https://c.example/", "space-a", -1),
                                         Pin("d", "https://d.example/", "space-a", 0), Pin("e", "https://e.example/", "space-a", 0)};
  PresentPins removed;
  removed.Removed("a");
  removed.Removed("c");
  removed.Removed("");
  CHECK(!removed.empty());
  // No window holds anything: a removed pin still stays away, a Today tab of that identity comes back as it was.
  CHECK(crescent::TabsToRestore(tabs, RecoveryMode::kAll, removed) == std::vector<bool>({false, true, true, true, true}));
  CHECK(crescent::TabsToRestore(tabs, RecoveryMode::kPinsOnly, removed) == std::vector<bool>({false, true, false, true, true}));
  // One pane of a pinned split view removed: the other is still a pin.
  PresentPins one_pane;
  one_pane.Removed("d");
  CHECK(crescent::TabsToRestore(tabs, RecoveryMode::kAll, one_pane) == std::vector<bool>({true, true, true, false, true}));
}

// A tab as the session saved it: a pin at its saved address, with two pages of history and the second in front.
std::unique_ptr<sessions::SessionTab> Saved(bool pinned, const std::string& identity, int id, const std::string& url, int split = -1) {
  auto tab = std::make_unique<sessions::SessionTab>();
  tab->tab_id = SessionID::FromSerializedValue(id);
  tab->pinned = pinned;
  for (const std::string& page : {url, url + "later"}) {
    sessions::SerializedNavigationEntry entry;
    entry.set_virtual_url(GURL(page));
    tab->navigations.push_back(entry);
  }
  tab->current_navigation_index = 1;
  tab->extra_data = {{crescent::kArchiveTabIdentityKey, identity}, {"crescent.space_id.v1", "space-a"}, {"crescent.pin_name.v1", "Mine"},
                     {crescent::kRecoverySavedURLKey, url}, {crescent::kRecoveryStashedKey, "1"}, {crescent::kRecoveryFavoriteKey, "1"},
                     {crescent::kRecoveryFolderKey, "folder-a"}, {crescent::kRecoverySnoozeKey, "5"}, {crescent::kRecoveryPinAddedKey, "6"},
                     {crescent::kRecoveryPinOpenedKey, "7"}};
  if (split >= 0) tab->split_id = split_tabs::SplitTabId::GenerateNew();
  return tab;
}
std::vector<RecoveryTab> AsRecovery(const sessions::SessionWindow& window) {
  std::vector<RecoveryTab> out;
  std::map<split_tabs::SplitTabId, int> splits;  // as session_restore.cc numbers them
  for (const auto& tab : window.tabs) {
    const auto identity = tab->extra_data.find(crescent::kArchiveTabIdentityKey);
    out.push_back(Make(tab->pinned, identity == tab->extra_data.end() ? std::string() : identity->second,
                       tab->navigations.back().virtual_url().spec(), "space-a",
                       tab->split_id ? splits.try_emplace(*tab->split_id, static_cast<int>(splits.size())).first->second : -1));
  }
  return out;
}

// A crash just after an unpin: the session still says "pinned", the removal is written. The page left open comes back as the ordinary tab it was, with its history;
// a closed pin, the copies another window held and a note of some other tab do not.
void TestUnpinned() {
  sessions::SessionWindow window;
  window.tabs.push_back(Saved(true, "a", 11, "https://a.example/"));      // unpinned: its page stayed open
  window.tabs.push_back(Saved(true, "a", 21, "https://a.example/"));      // another window's copy of it, never loaded
  window.tabs.push_back(Saved(true, "b", 12, "https://b.example/"));      // closed, or removed by another computer
  window.tabs.push_back(Saved(true, "kept", 13, "https://k.example/"));   // still a pin
  window.tabs.push_back(Saved(true, "b", 14, "https://b.example/", 0));   // (a note of another pin's tab under this id)
  PresentPins present;
  present.Removed("a");
  present.Removed("b");
  present.Unpinned("a", 11);
  present.Unpinned("a", 14);
  present.Unpinned("", 13);
  CHECK(!present.WasUnpinned("b", 14));
  CHECK(!present.WasUnpinned("", 13));
  // Before it is made ordinary (the pins-only start): no removed pin comes back, the unpinned one neither.
  CHECK(crescent::TabsToRestore(AsRecovery(window), RecoveryMode::kPinsOnly, present) == std::vector<bool>({false, false, false, true, false}));
  crescent::MakeUnpinned(window, present);
  // The bubble's Restore: that one tab, once, and not as a pin.
  CHECK(crescent::TabsToRestore(AsRecovery(window), RecoveryMode::kAll, present) == std::vector<bool>({true, false, false, true, false}));
  const sessions::SessionTab& tab = *window.tabs[0];
  CHECK(!tab.pinned);
  CHECK_EQ(tab.navigations.size(), 2u);
  CHECK_EQ(tab.current_navigation_index, 1);
  CHECK_EQ(tab.navigations[0].virtual_url().spec(), "https://a.example/");
  // Nothing of the pin but what an unpin leaves: the name, and the saved address waiting to be taken back.
  CHECK(!tab.extra_data.contains(crescent::kArchiveTabIdentityKey));
  CHECK_EQ(tab.extra_data.at("crescent.pin_name.v1"), "Mine");
  CHECK_EQ(tab.extra_data.at("crescent.space_id.v1"), "space-a");
  CHECK_EQ(tab.extra_data.at(crescent::kRecoverySavedURLKey), "");
  CHECK_EQ(tab.extra_data.at(crescent::kRecoveryFolderKey), "");
  for (const char* key : {crescent::kRecoveryStashedKey, crescent::kRecoveryFavoriteKey, crescent::kRecoverySnoozeKey, crescent::kRecoveryPinAddedKey,
                          crescent::kRecoveryPinOpenedKey})
    CHECK_EQ(tab.extra_data.at(key), "0");
  const auto kept = crescent::ReadKeptPin(tab.extra_data.at(crescent::kRecoveryKeptPinKey));
  CHECK(kept && kept->saved_url == GURL("https://a.example/"));
  // Every other tab is as it was saved.
  for (size_t i = 1; i < window.tabs.size(); ++i) {
    CHECK(window.tabs[i]->pinned);
    CHECK(window.tabs[i]->extra_data.contains(crescent::kArchiveTabIdentityKey));
  }
  // A pinned split view unpinned: both pages come back.
  sessions::SessionWindow split;
  split.tabs.push_back(Saved(true, "l", 31, "https://l.example/", 0));
  split.tabs.push_back(Saved(true, "r", 32, "https://r.example/", 0));
  split.tabs[1]->split_id = split.tabs[0]->split_id;
  PresentPins both;
  both.Removed("l");
  both.Removed("r");
  both.Unpinned("l", 31);
  both.Unpinned("r", 32);
  crescent::MakeUnpinned(split, both);
  CHECK(split.tabs[0]->split_id && split.tabs[0]->split_id == split.tabs[1]->split_id);  // unpinned together: still one split view
  CHECK(crescent::TabsToRestore(AsRecovery(split), RecoveryMode::kAll, both) == std::vector<bool>({true, true}));
  // Its pages were taken apart and only one unpinned, the session not yet written: the pins-only start has put the other back.
  sessions::SessionWindow parted;
  parted.tabs.push_back(Saved(true, "l", 31, "https://l.example/", 0));
  parted.tabs.push_back(Saved(true, "r", 32, "https://r.example/", 0));
  parted.tabs[1]->split_id = parted.tabs[0]->split_id;
  PresentPins one;
  one.Removed("l");
  one.Unpinned("l", 31);
  one.Add("r", "https://r.example/", "space-a");
  crescent::MakeUnpinned(parted, one);
  CHECK(!parted.tabs[0]->split_id && !parted.tabs[1]->split_id);
  CHECK(crescent::TabsToRestore(AsRecovery(parted), RecoveryMode::kAll, one) == std::vector<bool>({true, false}));
}

// A second crash while "Restore pages?" is still open: the pin the pins-only start put back has a new tab id, nothing is saved, and the session to recover is still the
// first one. The unpin is noted as that session knows the tab too.
void TestUnpinnedAfterSecondCrash() {
  sessions::SessionWindow window;
  window.tabs.push_back(Saved(true, "b", 11, "https://a.example/"));  // the first run's session, which has the pin as b
  // The pins-only start: its tab 501 is that session's 11. The put-back pass has since renamed b to the saved a.
  const std::map<int, crescent::SessionOrigin> restored_from = {{501, {11, "b", "a"}}};
  const std::vector<std::pair<std::string, int>> notes = crescent::UnpinNotes("a", 501, restored_from);
  CHECK(notes == (std::vector<std::pair<std::string, int>>{{"a", 501}, {"b", 11}}));
  CHECK(crescent::UnpinNotes("a", 502, restored_from).size() == 1u);
  std::set<std::string> gone = {"a"};
  crescent::AddFormerIdentities(gone, restored_from);
  CHECK(gone == (std::set<std::string>{"a", "b"}));
  std::set<std::string> other = {"c"};
  crescent::AddFormerIdentities(other, restored_from);
  CHECK(other == (std::set<std::string>{"c"}));
  PresentPins present;
  for (const std::string& identity : gone) present.Removed(identity);
  for (const auto& [identity, tab] : notes) present.Unpinned(identity, tab);
  // The next pins-only start leaves it out, and its Restore brings the ordinary tab.
  CHECK(crescent::TabsToRestore(AsRecovery(window), RecoveryMode::kPinsOnly, present) == std::vector<bool>({false}));
  crescent::MakeUnpinned(window, present);
  CHECK(!window.tabs[0]->pinned);
  CHECK(crescent::TabsToRestore(AsRecovery(window), RecoveryMode::kAll, present) == std::vector<bool>({true}));
}

// The same run, no second crash: the pins-only start put the pin back, the person unpinned it (its tab stays open) and then answers Restore. The note matches the saved tab, which is
// open already, or was closed by the person since: it is not restored either way.
void TestUnpinnedThenRestore() {
  sessions::SessionWindow window;
  window.tabs.push_back(Saved(true, "a", 11, "https://a.example/"));
  window.tabs.push_back(Saved(true, "b", 12, "https://b.example/", 0));  // two panes, pinned: the person separates them and unpins one
  window.tabs.push_back(Saved(true, "c", 13, "https://c.example/", 0));
  window.tabs.push_back(Saved(true, "d", 14, "https://d.example/"));     // removed by another computer before this run: not put back
  const std::map<int, crescent::SessionOrigin> restored_from = {{501, {11, "a", "a"}}, {502, {12, "b", "b"}}, {503, {13, "c", "c"}}};
  PresentPins present;
  present.Removed("a");
  present.Removed("b");
  present.Removed("d");
  present.Unpinned("a", 11);
  present.Unpinned("b", 12);
  present.Unpinned("d", 14);
  present.Add("c", "https://c.example/", "space-a");
  crescent::AddPutBack(present, restored_from);
  crescent::MakeUnpinned(window, present);
  CHECK(window.tabs[0]->pinned && window.tabs[1]->pinned && !window.tabs[3]->pinned);
  CHECK(crescent::TabsToRestore(AsRecovery(window), RecoveryMode::kAll, present) == std::vector<bool>({false, false, false, true}));
  // Renamed by the put-back pass and still a pin: the saved entry has the old identity, and is that pin, not a second one.
  sessions::SessionWindow renamed;
  renamed.tabs.push_back(Saved(true, "b", 11, "https://a.example/"));
  PresentPins live;
  live.Add("a", "https://a.example/", "space-a");
  crescent::AddPutBack(live, {{501, {11, "b", "a"}}});
  crescent::MakeUnpinned(renamed, live);
  CHECK(crescent::TabsToRestore(AsRecovery(renamed), RecoveryMode::kAll, live) == std::vector<bool>({false}));
}

void TestSelectedTab() {
  const std::vector<bool> keep = {true, false, true, false, true};
  CHECK_EQ(crescent::SelectedAfterTrim(keep, 0), 0);
  CHECK_EQ(crescent::SelectedAfterTrim(keep, 2), 1);   // kept: its own place
  CHECK_EQ(crescent::SelectedAfterTrim(keep, 1), 1);   // dropped: the next kept one
  CHECK_EQ(crescent::SelectedAfterTrim(keep, 3), 2);
  CHECK_EQ(crescent::SelectedAfterTrim(keep, 9), 2);   // out of range: the last
  CHECK_EQ(crescent::SelectedAfterTrim({false, false}, 1), 0);
}

void TestTodayOnly() {
  // The window a person asks for after closing the last one: the Today tabs, in order; the pins are the Profile's to give.
  const std::vector<RecoveryTab> tabs = {Pin("a", "https://a.example/"), Pin("", "https://old.example/"),
                                         Today("https://t1.example/"), Pin("b", "https://b.example/", "space-a", 0),
                                         Today("https://half.example/", 0), Today("https://s1.example/", 1),
                                         Today("https://s2.example/", 1), Today("https://t2.example/")};
  // A split view with one pinned pane is a pinned one and is left out whole.
  const std::vector<bool> keep = crescent::TabsToRestore(tabs, RecoveryMode::kTodayOnly, PresentPins());
  CHECK(keep == std::vector<bool>({false, false, true, false, false, true, true, true}));
  // The selected tab was a Today tab: it stays selected. It was a pin: the next Today tab, or the last one.
  CHECK_EQ(crescent::SelectedAfterTrim(keep, 5), 1);
  CHECK_EQ(crescent::SelectedAfterTrim(keep, 0), 0);
  CHECK_EQ(crescent::SelectedAfterTrim(keep, 4), 1);
  CHECK_EQ(crescent::SelectedAfterTrim({true, false}, 1), 0);
  // Every Today tab was closed before the window: nothing is left of it.
  const std::vector<bool> none = crescent::TabsToRestore({Pin("a", "https://a.example/"), Pin("b", "https://b.example/")},
                                                         RecoveryMode::kTodayOnly, PresentPins());
  CHECK(none == std::vector<bool>({false, false}));
  CHECK_EQ(crescent::SelectedAfterTrim(none, 1), 0);
}

void TestGuardLifecycle() {
  crescent::CrashPinsGuard guard;
  const std::string first = "/profiles/Default", second = "/profiles/Profile 2";
  CHECK(!guard.Active(first));
  guard.Begin(first);
  guard.Begin(first);  // idempotent
  CHECK(guard.Active(first));
  CHECK(!guard.Active(second));  // per Profile
  guard.Begin(second);
  guard.End(first);  // finished
  CHECK(!guard.Active(first));
  CHECK(guard.Active(second));
  guard.End(second);  // failed or finished: the same
  guard.End(second);
  CHECK(!guard.Active(second));
  // The process-wide guard is the one sync reads.
  CHECK(!crescent::CrashPinsRestoreActive(first));
  crescent::CrashPins().Begin(first);
  CHECK(crescent::CrashPinsRestoreActive(first));
  crescent::CrashPins().End(first);
  CHECK(!crescent::CrashPinsRestoreActive(first));
  // Only an unclean exit, in a Profile that keeps a session, restores by itself.
  CHECK(crescent::RestoresPinsAtCrashedStart(true, false));
  CHECK(!crescent::RestoresPinsAtCrashedStart(false, false));
  CHECK(!crescent::RestoresPinsAtCrashedStart(true, true));
}

void TestWindowMap() {
  crescent::RestoredWindows windows;
  const std::string profile = "/profiles/Default";
  CHECK(!windows.Find(profile, 7));
  windows.Note(profile, 7, 101);
  windows.Note(profile, 9, 103);
  CHECK_EQ(*windows.Find(profile, 7), 101);
  CHECK(!windows.Find("/profiles/Other", 7));
  CHECK(windows.Claimed(profile, 103));
  CHECK(!windows.Claimed(profile, 102));
  windows.Clear(profile);
  CHECK(!windows.Find(profile, 7));
  CHECK(!windows.Claimed(profile, 101));
}

void TestBackUp() {
  base::ScopedTempDir dir;
  CHECK(dir.CreateUniqueTempDir());
  const base::FilePath profile = dir.GetPath();
  const base::FilePath sessions(FILE_PATH_LITERAL("Sessions"));
  CHECK(base::CreateDirectory(profile.Append(sessions)));
  // Nothing to copy: no copy.
  CHECK(crescent::BackUpLastSession(profile, sessions, {sessions}, base::Time::FromMillisecondsSinceUnixEpoch(1000), 2).empty());
  CHECK(base::WriteFile(profile.Append(sessions).AppendASCII("Session_13"), "session"));
  CHECK(base::WriteFile(profile.Append(sessions).AppendASCII("Tabs_13"), "tabs"));
  const base::FilePath first = crescent::BackUpLastSession(profile, sessions, {sessions}, base::Time::FromMillisecondsSinceUnixEpoch(1700000000001), 2);
  CHECK(!first.empty());
  std::string text;
  CHECK(base::ReadFileToString(first.Append(sessions).AppendASCII("Session_13"), &text));
  CHECK_EQ(text, "session");
  CHECK(base::ReadFileToString(first.Append(sessions).AppendASCII("Tabs_13"), &text));
  CHECK_EQ(text, "tabs");
  // The copy folder is not scanned as session files by a later copy (only files are), and the newest two stay.
  const base::FilePath second = crescent::BackUpLastSession(profile, sessions, {sessions}, base::Time::FromMillisecondsSinceUnixEpoch(1700000000002), 2);
  const base::FilePath third = crescent::BackUpLastSession(profile, sessions, {sessions}, base::Time::FromMillisecondsSinceUnixEpoch(1700000000003), 2);
  CHECK(!base::PathExists(first));
  CHECK(base::PathExists(second));
  CHECK(base::PathExists(third));
  // The original files are untouched.
  CHECK(base::PathExists(profile.Append(sessions).AppendASCII("Session_13")));
}

}  // namespace

int main() {
  base::AtExitManager at_exit;
  TestPinsOnlyAndPresent();
  TestSplits();
  TestRemoved();
  TestUnpinned();
  TestUnpinnedAfterSecondCrash();
  TestUnpinnedThenRestore();
  TestSelectedTab();
  TestTodayOnly();
  TestGuardLifecycle();
  TestWindowMap();
  TestBackUp();
  std::cout << "crash_recovery_smoke: ok\n";
  return 0;
}
