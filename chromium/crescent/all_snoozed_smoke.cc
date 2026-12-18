// Copyright 2026 Crescent Authors. MIT License.
// The All Snoozed panel's rules (crescent/all_snoozed_policy.h): which pins are listed, in what order, what each row says, what a screen reader hears, the empty state and the note about
// Profiles that are not listed. Synthetic pins only. Each rule has its own check with a message that names it, so that a rule broken on purpose (tools/ mutation runs: the policy edited, the
// smoke built and run again) is seen failing by that message.
#include <algorithm>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/i18n/icu_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "crescent/all_snoozed_policy.h"
#include "crescent/settings_shortcut_catalog.h"
#include "crescent/sidebar_commands.h"
#include "crescent/sidebar_keys.h"
#include "crescent/space_switch_policy.h"

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  std::cout << "FAIL " << what << std::endl;
}

using crescent::AllSnoozedPin;
using crescent::AllSnoozedRow;
using crescent::kMsPerDay;
using crescent::kMsPerHour;
using crescent::kMsPerMinute;

constexpr int64_t kNow = 1'800'000'000'000;  // an arbitrary instant; nothing here reads the clock

AllSnoozedPin Pin(std::string profile, std::string id, std::u16string title, int64_t until_ms, std::u16string space,
                  std::vector<std::u16string> folders = {}, std::u16string profile_name = u"") {
  AllSnoozedPin pin;
  pin.profile = std::move(profile);
  pin.profile_name = profile_name.empty() ? base::UTF8ToUTF16(pin.profile) : std::move(profile_name);
  pin.id = std::move(id);
  pin.title = std::move(title);
  pin.until_ms = until_ms;
  pin.space = std::move(space);
  pin.folders = std::move(folders);
  return pin;
}

// The ids of the rows' pins, in order, as one string ("a,b,c").
std::string Order(const std::vector<AllSnoozedPin>& pins, const std::vector<AllSnoozedRow>& rows) {
  std::string out;
  for (const auto& row : rows) out += (out.empty() ? "" : ",") + pins[row.pin].id;
  return out;
}

void Listing() {
  // Only a pin that is asleep is listed: awake (0), due (at or before now) and asleep (after now).
  std::vector<AllSnoozedPin> pins = {
      Pin("p", "awake", u"Awake", 0, u"Home"),
      Pin("p", "due", u"Due", kNow - kMsPerMinute, u"Home"),
      Pin("p", "now", u"Right now", kNow, u"Home"),
      Pin("p", "asleep", u"Asleep", kNow + kMsPerMinute, u"Home"),
  };
  auto rows = crescent::AllSnoozedRows(pins, kNow, 1);
  Check(Order(pins, rows) == "asleep", "a pin that is awake or due is not listed, one that is asleep is");
  Check(crescent::AllSnoozedRows({}, kNow, 1).empty(), "no pins, no rows");
  Check(crescent::AllSnoozedRows({Pin("p", "a", u"A", 0, u"Home")}, kNow, 1).empty(), "a list of pins that are all awake is empty");
  // The list is read against a clock that moves: a pin that comes due leaves it on the next pass, and one woken (0) leaves at once.
  Check(Order(pins, crescent::AllSnoozedRows(pins, kNow + 2 * kMsPerMinute, 1)).empty(), "a pin that comes due while the panel is open leaves the list");
  pins[3].until_ms = 0;
  Check(crescent::AllSnoozedRows(pins, kNow, 1).empty(), "a pin woken (Wake Now) is out of the list the next pass");
}

void Ordering() {
  // Soonest wake first.
  std::vector<AllSnoozedPin> pins = {
      Pin("p", "c", u"C", kNow + 3 * kMsPerDay, u"Home"),
      Pin("p", "a", u"A", kNow + 45 * kMsPerMinute, u"Home"),
      Pin("p", "b", u"B", kNow + 5 * kMsPerHour, u"Home"),
  };
  Check(Order(pins, crescent::AllSnoozedRows(pins, kNow, 1)) == "a,b,c", "soonest wake first");
  // The same time: the title compared without case ("alpha" before "Beta" before "gamma"), whatever the input order.
  pins = {
      Pin("p", "g", u"gamma", kNow + kMsPerHour, u"Home"),
      Pin("p", "b", u"Beta", kNow + kMsPerHour, u"Home"),
      Pin("p", "a", u"alpha", kNow + kMsPerHour, u"Home"),
  };
  Check(Order(pins, crescent::AllSnoozedRows(pins, kNow, 1)) == "a,b,g", "the same wake time: by title, compared without case");
  std::reverse(pins.begin(), pins.end());
  Check(Order(pins, crescent::AllSnoozedRows(pins, kNow, 1)) == "a,b,g", "the order does not depend on the order the pins were found in");
  // A title that differs only in case is the same title: then the id decides.
  pins = {
      Pin("p", "z", u"Recipe", kNow + kMsPerHour, u"Home"),
      Pin("p", "y", u"recipe", kNow + kMsPerHour, u"Home"),
      Pin("p", "x", u"RECIPE", kNow + kMsPerHour, u"Home"),
  };
  Check(Order(pins, crescent::AllSnoozedRows(pins, kNow, 1)) == "x,y,z", "the same title (case aside) and time: by id");
  // The wake time outranks the title; the title outranks the id.
  pins = {
      Pin("p", "1", u"Zebra", kNow + kMsPerHour, u"Home"),
      Pin("p", "2", u"Apple", kNow + 2 * kMsPerHour, u"Home"),
      Pin("p", "3", u"Apple", kNow + kMsPerHour, u"Home"),
      Pin("p", "0", u"Zebra", kNow + kMsPerHour, u"Home"),
  };
  Check(Order(pins, crescent::AllSnoozedRows(pins, kNow, 1)) == "3,0,1,2", "time, then title, then id");
  // Two Profiles with the same pin id, title and time: both listed, in an order that is the same on every pass.
  pins = {
      Pin("work", "same", u"Tax form", kNow + kMsPerHour, u"Admin"),
      Pin("home", "same", u"Tax form", kNow + kMsPerHour, u"Admin"),
  };
  const auto forward = crescent::AllSnoozedRows(pins, kNow, 2);
  const std::string first_forward = forward.empty() ? "" : pins[forward[0].pin].profile;
  std::reverse(pins.begin(), pins.end());
  const auto backward = crescent::AllSnoozedRows(pins, kNow, 2);
  Check(forward.size() == 2 && backward.size() == 2 && first_forward == "home" && pins[backward[0].pin].profile == "home",
        "pins of two Profiles that tie in everything are in one order on every pass");
}

void Copies() {
  // The windows of one Profile each hold a copy of a pin: one row, the soonest copy.
  std::vector<AllSnoozedPin> pins = {
      Pin("p", "a", u"Tax form", kNow + 2 * kMsPerHour, u"Admin"),
      Pin("p", "a", u"Tax form", kNow + kMsPerHour, u"Admin"),
      Pin("p", "b", u"Other", kNow + 3 * kMsPerHour, u"Admin"),
  };
  const auto rows = crescent::AllSnoozedRows(pins, kNow, 1);
  Check(rows.size() == 2 && pins[rows[0].pin].id == "a" && pins[rows[0].pin].until_ms == kNow + kMsPerHour && pins[rows[1].pin].id == "b",
        "a pin held by two windows of one Profile is one row, at its soonest wake time");
  // The same id in two Profiles is two pins.
  pins = {Pin("p", "a", u"Tax form", kNow + kMsPerHour, u"Admin"), Pin("q", "a", u"Tax form", kNow + kMsPerHour, u"Admin")};
  Check(crescent::AllSnoozedRows(pins, kNow, 2).size() == 2, "the same id in two Profiles is two pins");
}

void Words() {
  const auto one_row = [](const AllSnoozedPin& pin, size_t profiles) {
    const std::vector<AllSnoozedPin> pins = {pin};
    auto rows = crescent::AllSnoozedRows(pins, kNow, profiles);
    return rows.empty() ? AllSnoozedRow() : rows[0];
  };
  const AllSnoozedPin top = Pin("work", "a", u"Tax form", kNow + 45 * kMsPerMinute, u"Home", {}, u"Work");
  const AllSnoozedPin deep = Pin("work", "a", u"Tax form", kNow + 45 * kMsPerMinute, u"Home", {u"Admin", u"2026"}, u"Work");
  // The time left, as the Snoozed section says it, with the alarm.
  Check(one_row(top, 1).left == u"45m" && one_row(top, 1).chip == u"⏰ 45m", "the time left reads as the Snoozed section's: ⏰ 45m");
  Check(one_row(Pin("p", "a", u"A", kNow + 5 * kMsPerHour, u"Home"), 1).chip == u"⏰ 5h", "hours");
  Check(one_row(Pin("p", "a", u"A", kNow + 2 * kMsPerDay, u"Home"), 1).chip == u"⏰ 2d", "days");
  Check(one_row(Pin("p", "a", u"A", kNow + 1, u"Home"), 1).chip == u"⏰ 1m", "a minute is never 0m");
  // The second line: Space › Folder; one Profile, nothing before it.
  Check(one_row(top, 1).place == u"Home", "a pin at the top level of its Space: the Space");
  Check(one_row(Pin("p", "a", u"A", kNow + kMsPerHour, u"Home", {u"Reading"}), 1).place == u"Home › Reading", "Space › Folder");
  Check(one_row(deep, 1).place == u"Home › Admin › 2026", "a folder in a folder: Space › Folder › Folder");
  // More than one Profile: "Profile · " in front.
  Check(one_row(top, 2).place == u"Work · Home", "with more than one Profile the Profile is in front: Work · Home");
  Check(one_row(deep, 3).place == u"Work · Home › Admin › 2026", "... before the whole path");
  Check(one_row(top, 1).place.find(u"Work") == std::u16string::npos, "with one Profile the Profile is not named");
  Check(one_row(top, 0).place == u"Home", "no Profile count, no Profile named");
  Check(one_row(Pin("p", "a", u"A", kNow + kMsPerHour, u"Home", {}, u"   "), 2).place == u"Home", "a Profile with a blank name is not named, nor is a dot put in front");
  Check(one_row(Pin("p", "a", u"A", kNow + kMsPerHour, u"Home", {}, u"  Work  "), 2).place == u"Work · Home", "a Profile's name is trimmed");
  // A screen reader: the title is the label; the value after it.
  Check(one_row(top, 1).value == u"snoozed, 45m left, in Home", "the value: snoozed, 45m left, in Home");
  Check(one_row(top, 2).value == u"snoozed, 45m left, in Home, Work Profile", "with more than one Profile, the Profile too");
  Check(one_row(Pin("p", "a", u"A", kNow + kMsPerHour, u"", {}, u"Work"), 2).value == u"snoozed, 1h left, Work Profile", "a pin whose Space has no name is not said to be 'in' nothing");
  Check(one_row(deep, 1).value == u"snoozed, 45m left, in Home", "the value names the Space, not the folders");
}

void Arrows() {
  // The panel's controls in focus order: 1 Media, 2 Downloads, 3 to 5 its three rows, 6 Archived Tabs, 7 Back. The rows are marked as the sidebar's tab rows (all_snoozed_policy.h).
  const auto down = [](int at) { return at % 7 + 1; };
  const auto up = [](int at) { return at == 1 ? 7 : at - 1; };
  const auto row = [](int at) { return crescent::kAllSnoozedRowIsATabRow && at >= 3 && at <= 5; };
  Check(crescent::SidebarArrowFocus(2, down, row) == 6, "Down from the control above the list goes past the rows, not onto the first one");
  Check(crescent::SidebarArrowFocus(6, up, row) == 2, "Up from the control below the list goes past the rows");
  for (const int from : {3, 4, 5})
    Check(crescent::SidebarArrowFocus(from, down, row) == 0 && crescent::SidebarArrowFocus(from, up, row) == 0, "Up and Down from a row take the focus nowhere");
  Check(crescent::kAllSnoozedRowIsATabRow, "a sleeping row is marked as a tab row of the sidebar");
}

void Unpinning() {
  // The panel's Unpin unpins the one tab, and only while it is pinned: if it was unpinned meanwhile, doing it again would pin it.
  Check(crescent::AllSnoozedUnpins(/*still_pinned=*/true), "a pin that is still pinned is unpinned");
  Check(!crescent::AllSnoozedUnpins(/*still_pinned=*/false), "a tab that is no longer pinned is left as it is, not pinned again");
}

void Catalog() {
  // The command's name as the browser reads it: the shortcut catalog's entry, which the command bar finds by typing and Settings lists (not a helper of the policy's).
  int found = 0;
  std::u16string label;
  for (const auto& item : crescent::kSettingsShortcutCommands) {
    if (item.id == crescent::kViewAllSnoozedCommand) {
      ++found;
      label = std::u16string(item.label);
    }
  }
  Check(found == 1, "the shortcut catalog has the All Snoozed command once (found " + std::to_string(found) + ", of " + std::to_string(std::size(crescent::kSettingsShortcutCommands)) + ")");
  Check(label == u"View All Snoozed", "the catalog's entry is named View All Snoozed");
  Check(label == crescent::AllSnoozedCommandTitle(), "the catalog's entry and the policy's title are the same words");
  int same_label = 0;
  for (const auto& item : crescent::kSettingsShortcutCommands) same_label += item.label == label;
  Check(same_label == 1, "no other catalog entry has that name");
  Check(crescent::IsKeyboardParityCommand(crescent::kViewAllSnoozedCommand), "the command is one the window runs as the keyboard-parity commands run");
  // Its id is its own: no other command of the window has it, and none of them runs as this one does (2178 was once taken for it: Copy Full-Page Capture then ran the panel).
  const int others[] = {crescent::kToggleFavoriteCommand, crescent::kCopyFullPageCaptureCommand, crescent::kCapturePortraitCommand, crescent::kTakeSnapshotCommand, crescent::kOpenLivePageCommand,
                        crescent::kToggleSidebarCommand, crescent::kClearTodayCommand, crescent::kCopyCleanURLCommand, crescent::kCopyMarkdownLinkCommand, crescent::kCreateSpaceCommand,
                        crescent::kRenameSpaceCommand, crescent::kNewDocumentCommand, crescent::kCopyQuoteCommand, crescent::kViewArchiveCommand, crescent::kCommandBarCommand,
                        crescent::kSpacesMenuButtonViewId, crescent::kSeparateSplitCommand};
  bool shared = false;
  for (const int other : others) shared |= other == crescent::kViewAllSnoozedCommand;
  Check(!shared, "no other command or view id of the window is the All Snoozed command's");
  Check(!crescent::IsKeyboardParityCommand(crescent::kCopyFullPageCaptureCommand) && !crescent::IsKeyboardParityCommand(crescent::kCapturePortraitCommand) &&
            !crescent::IsKeyboardParityCommand(crescent::kTakeSnapshotCommand) && !crescent::IsKeyboardParityCommand(crescent::kOpenLivePageCommand),
        "the window commands next to it (full-page capture, portrait, snapshot, live page) are not run as keyboard-parity commands");
  // Which ids run as keyboard-parity commands, read from the production rule and the constants the header names, so that a command another change gives the next id does not
  // turn this into a stale list: (1) the block from Command Bar to Toggle Favorite, but for the one id after the last Go To Space; (2) this command; and (3) nothing else of
  // what this change is answerable for: no id between that block and this command (the other window commands 2178 to 2181 sit there), none just below the block. What lies above
  // this command is other changes' (Toggle Site Blocking is one), and is theirs to pin.
  const int gap = crescent::kGoToSpaceLastCommand + 1;
  bool block = true;
  for (int command = crescent::kCommandBarCommand; command <= crescent::kToggleFavoriteCommand; ++command)
    block &= crescent::IsKeyboardParityCommand(command) == (command != gap);
  Check(block && !crescent::IsKeyboardParityCommand(gap), "the keyboard-parity block is Command Bar to Toggle Favorite but for the one id after the last Go To Space");
  bool between = false;
  for (int command = crescent::kToggleFavoriteCommand + 1; command < crescent::kViewAllSnoozedCommand; ++command)
    between |= crescent::IsKeyboardParityCommand(command);
  Check(crescent::kViewAllSnoozedCommand > crescent::kToggleFavoriteCommand && !between && !crescent::IsKeyboardParityCommand(crescent::kCommandBarCommand - 1),
        "no id between the block and this command, and none below the block, runs as a keyboard-parity command");
  Check(crescent::IsKeyboardParityCommand(crescent::kViewAllSnoozedCommand), "and this command does");
}

void EmptyAndNotes() {
  Check(crescent::AllSnoozedTitle() == u"Snoozed", "the panel's title is Snoozed");
  Check(crescent::AllSnoozedEmptyTitle() == u"Nothing is snoozed", "the empty state's title");
  Check(crescent::AllSnoozedEmptyDetail() == u"Pins you snooze with Remind Me wait here until they wake.", "the empty state's detail");
  Check(crescent::AllSnoozedMenuTitle() == u"All Snoozed", "the Space menu's item is All Snoozed");
  Check(crescent::AllSnoozedCommandTitle() == u"View All Snoozed", "the command's name, in the command bar");
  // The words the app says never name the computer "Mac".
  bool mac = false;
  for (const auto& text : {crescent::AllSnoozedTitle(), crescent::AllSnoozedEmptyTitle(), crescent::AllSnoozedEmptyDetail(), crescent::AllSnoozedMenuTitle(),
                           crescent::AllSnoozedCommandTitle(), crescent::AllSnoozedNote(3, 1)})
    mac |= text.find(u"Mac") != std::u16string::npos;
  Check(!mac, "the app's text says computer, never Mac");
  // Profiles not in the list are said plainly, only when there are some.
  Check(crescent::AllSnoozedNote(1, 1).empty() && crescent::AllSnoozedNote(2, 2).empty(), "every Profile is listed: no note");
  Check(!crescent::AllSnoozedNote(2, 1).empty() && crescent::AllSnoozedNote(2, 1).find(u"not listed") != std::u16string::npos,
        "a Profile with no window open is not listed, and the panel says so");
  Check(crescent::AllSnoozedNote(0, 0).empty(), "no Profiles, no note");
}

// A model of one window's Space switch (crescent::SwitchSpace): the tabs in order, the tab shown last in each Space, and what a switch does with the policy's answer: brings that tab to the
// front, or makes a new one when there is none.
struct WindowModel {
  std::vector<crescent::SpaceSwitchTab> tabs;
  std::map<std::string, int> last_active;  // by Space
  int next_id = 100;
  std::optional<int> front;
  std::vector<int> woken;  // the sleeping tabs that were brought to the front

  crescent::SpaceSwitchTab* Find(int id) {
    for (auto& tab : tabs)
      if (tab.id == id) return &tab;
    return nullptr;
  }
  void Show(int id) {
    front = id;
    if (const auto* tab = Find(id); tab && tab->asleep) woken.push_back(id);
    if (const auto* tab = Find(id)) last_active[tab->space] = id;
  }
  void SwitchTo(const std::string& space) {
    std::optional<int> remembered;
    if (const auto found = last_active.find(space); found != last_active.end() && Find(found->second)) remembered = found->second;
    if (const auto chosen = crescent::SpaceSwitchTarget(space, remembered, tabs)) {
      Show(*chosen);
      return;
    }
    tabs.push_back({next_id, space, false, false});  // A new tab, which is awake.
    Show(next_id++);
  }
};

void SpaceSwitching() {
  // The exact case of the review: a pin P that sleeps and an awake tab T in Space A, T the tab the window showed last there; T moves to Space B; from B, "Show in Space" on P switches to A.
  // The window must not bring P to the front (that wakes it): it makes a new tab in A.
  WindowModel window;
  window.tabs = {{1, "A", /*asleep=*/true, false}, {2, "A", false, false}};
  window.SwitchTo("A");
  Check(window.front == 2, "a Space switch shows the awake tab, not the pin that sleeps before it");
  window.Find(2)->space = "B";  // Move To: T goes to Space B
  window.SwitchTo("B");
  window.woken.clear();
  window.SwitchTo("A");
  Check(window.woken.empty(), "Show in Space of a pin that sleeps does not bring it to the front: its reminder stays");
  Check(window.front.has_value() && *window.front != 1 && window.Find(*window.front) && window.Find(*window.front)->space == "A" && !window.Find(*window.front)->asleep,
        "... it shows Space A with a new tab, which is awake");
  Check(window.Find(1) && window.Find(1)->asleep, "... and the pin still sleeps");
  // Switching again uses that new tab; it is the tab shown last there.
  const int made = *window.front;
  window.SwitchTo("B");
  window.SwitchTo("A");
  Check(window.front == made && window.woken.empty(), "a later switch to Space A shows the tab that was made, not another");

  // The policy itself.
  using crescent::SpaceSwitchTab;
  using crescent::SpaceSwitchTarget;
  const std::vector<SpaceSwitchTab> mixed = {{1, "A", true, false}, {2, "B", false, false}, {3, "A", false, true}, {4, "A", false, false}};
  Check(SpaceSwitchTarget("A", std::nullopt, mixed) == 4, "no tab remembered: the first awake tab of the Space, a loaded one before an unloaded one, never one that sleeps");
  Check(SpaceSwitchTarget("A", 3, mixed) == 3, "the tab shown last in the Space, when it is awake and still there");
  Check(SpaceSwitchTarget("A", 1, mixed) == 4, "the tab shown last, when it sleeps: not that one");
  Check(SpaceSwitchTarget("A", 2, mixed) == 4, "the tab shown last, when it has gone to another Space: the Space's own");
  Check(SpaceSwitchTarget("A", 99, mixed) == 4, "the tab shown last, when it is gone");
  Check(!SpaceSwitchTarget("C", std::nullopt, mixed), "a Space with no tab: none, and a new one is made");
  Check(!SpaceSwitchTarget("A", std::nullopt, {{1, "A", true, false}, {5, "A", true, true}}), "a Space whose tabs all sleep: none, and a new one is made");
  Check(SpaceSwitchTarget("A", std::nullopt, {{1, "A", false, true}, {2, "A", false, true}}) == 1, "unloaded tabs only: the first");
  Check(SpaceSwitchTarget("A", std::nullopt, {{1, "A", false, true}, {2, "A", false, false}}) == 2, "an unloaded tab and a loaded one: the loaded one");
}


// ---------------------------------------------------------------- looking again --

// The rows' pins are looked up by Profile and identity, as one string: the key must tell two different pins apart whatever their characters, and the rows must be the ones the earlier way of
// looking up (a set of pairs) made.
void KeyAndDedupe() {
  // Every pair of short strings over an alphabet that has the key's own separator and digits in it: as many keys as pairs.
  const std::vector<std::string> alphabet = {"a", "1", ":", "11", "a:", ":1"};
  std::vector<std::string> words = {""};
  for (const auto& x : alphabet) words.push_back(x);
  for (const auto& x : alphabet)
    for (const auto& y : alphabet) words.push_back(x + y);
  std::set<std::string> keys;
  std::set<std::pair<std::string, std::string>> pairs;
  for (const auto& profile : words)
    for (const auto& id : words) {
      keys.insert(crescent::AllSnoozedPinKey(profile, id));
      pairs.emplace(profile, id);
    }
  Check(keys.size() == pairs.size(), "no two different (Profile, identity) pairs have the same key: " + std::to_string(pairs.size()) + " pairs, " + std::to_string(keys.size()) + " keys");
  Check(crescent::AllSnoozedPinKey("a", "bc") != crescent::AllSnoozedPinKey("ab", "c") && crescent::AllSnoozedPinKey("1", "1") != crescent::AllSnoozedPinKey("11", ""),
        "the Profile's length is in the key: 'a'+'bc' is not 'ab'+'c'");

  // The rows against the earlier way of making them (a sort, then a set of pairs to skip a pin that is already listed), over many sets of pins with ids that have colons and digits in them.
  uint64_t seed = 2026;
  const auto next = [&seed](uint64_t n) {
    seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
    return (seed >> 33) % n;
  };
  const std::vector<std::string> profiles = {"", "1", "11", "a", "a:", "work"};
  const std::vector<std::string> ids = {"", "1", ":", "1:", "a", "a:1", "1a", "x"};
  size_t compared = 0, pins_compared = 0;
  bool same = true;
  for (int round = 0; round < 1500 && same; ++round) {
    std::vector<AllSnoozedPin> pins;
    const size_t n = next(30);
    for (size_t i = 0; i < n; ++i) {
      AllSnoozedPin pin = Pin(profiles[next(profiles.size())], ids[next(ids.size())], u"T" + base::UTF8ToUTF16(std::to_string(next(4))), kNow + static_cast<int64_t>(next(5)) * 7 * kMsPerMinute - kMsPerMinute * static_cast<int64_t>(next(2)), u"S");
      if (next(9) == 0) pin.until_ms = 0;
      pins.push_back(std::move(pin));
    }
    // The earlier way: the same sort, then a set of pairs.
    std::vector<size_t> order;
    for (size_t i = 0; i < pins.size(); ++i)
      if (crescent::SnoozeStateAt(pins[i].until_ms, kNow) == crescent::SnoozeState::kAsleep) order.push_back(i);
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
      const crescent::SnoozedTab x{pins[a].id, pins[a].title, pins[a].until_ms}, y{pins[b].id, pins[b].title, pins[b].until_ms};
      if (crescent::SnoozedBefore(x, y)) return true;
      if (crescent::SnoozedBefore(y, x)) return false;
      return pins[a].profile < pins[b].profile;
    });
    std::vector<size_t> earlier;
    std::set<std::pair<std::string, std::string>> listed;
    for (const size_t i : order)
      if (listed.emplace(pins[i].profile, pins[i].id).second) earlier.push_back(i);
    const auto rows = crescent::AllSnoozedRows(pins, kNow, 2);
    std::vector<size_t> now;
    for (const auto& row : rows) now.push_back(row.pin);
    same = now == earlier;
    ++compared;
    pins_compared += pins.size();
  }
  Check(same, "over " + std::to_string(compared) + " sets of pins (" + std::to_string(pins_compared) + " pins, ids with colons and digits), the rows are the ones the earlier way of looking pins up made");
}

// The signature is what a pass shows, not which window holds the pin.
void Signature() {
  const std::vector<AllSnoozedPin> one = {Pin("p", "a", u"Tax form", kNow + kMsPerHour, u"Home")};
  const auto sign = [](const std::vector<AllSnoozedPin>& pins, size_t profiles = 1, size_t listed = 1) {
    return crescent::AllSnoozedSignature(pins, crescent::AllSnoozedRows(pins, kNow, profiles), profiles, listed);
  };
  const std::string base_signature = sign(one);
  Check(!base_signature.empty() && base_signature == sign(one), "a pass that finds the same list has the same signature");
  Check(sign({Pin("p", "a", u"Tax form", kNow + kMsPerHour, u"Home"), Pin("p", "a", u"Tax form", kNow + kMsPerHour, u"Home")}) == base_signature,
        "the copy of the pin that a second window holds is not in the signature (one row)");
  Check(sign({Pin("p", "a", u"Tax form", kNow + 3 * kMsPerHour, u"Home")}) != base_signature, "the time left changes it");
  Check(sign({Pin("p", "a", u"Tax", kNow + kMsPerHour, u"Home")}) != base_signature, "the title changes it");
  Check(sign({Pin("p", "a", u"Tax form", kNow + kMsPerHour, u"Work")}) != base_signature, "the Space changes it");
  Check(sign({Pin("p", "a", u"Tax form", kNow + kMsPerHour, u"Home", {u"Admin"})}) != base_signature, "the folders change it");
  Check(sign({Pin("q", "a", u"Tax form", kNow + kMsPerHour, u"Home")}) != base_signature, "the Profile changes it");
  Check(sign({Pin("p", "b", u"Tax form", kNow + kMsPerHour, u"Home")}) != base_signature, "the pin's identity changes it");
  Check(sign(one, 1, 1) != sign(one, 2, 1) && sign(one, 2, 1) != sign(one, 2, 2), "how many Profiles there are, and have a window, change it (the note under the list)");
  Check(sign({}) != base_signature, "no pin asleep changes it");
  const std::vector<AllSnoozedPin> two = {Pin("p", "a", u"A", kNow + kMsPerHour, u"Home"), Pin("p", "b", u"B", kNow + 2 * kMsPerHour, u"Home")};
  const std::vector<AllSnoozedPin> swapped = {Pin("p", "a", u"A", kNow + 2 * kMsPerHour, u"Home"), Pin("p", "b", u"B", kNow + kMsPerHour, u"Home")};
  Check(sign(two) != sign(swapped), "the order of the rows changes it");
}

// A model of what a panel or card does with the pins it finds, with the real rules in it (AllSnoozedShown is what the view keeps): windows of one Profile, each holding a copy of the pins; the
// pin's reminder is shared by its copies; the copy that wins the tie is the front window's. A row acts on the tab of the window it was last found in.
struct Found {
  std::vector<AllSnoozedPin> pins;
  std::vector<int> window;  // window[i]: the window whose tab is pins[i]
  std::vector<AllSnoozedRow> rows;
  size_t profiles = 1, listed = 1;
};
struct World {
  struct Window {
    int id;
    std::vector<std::string> pins;
  };
  std::vector<Window> windows;              // in the order of activation, the front one first
  std::map<std::string, int64_t> until;     // a pin's reminder (0: awake)
  Found Gather() const {
    Found found;
    for (const Window& window : windows)
      for (const std::string& id : window.pins) {
        const auto at = until.find(id);
        if (at == until.end() || at->second == 0) continue;
        found.pins.push_back(Pin("p", id, base::UTF8ToUTF16("Page " + id), at->second, u"Home"));
        found.window.push_back(window.id);
      }
    found.rows = crescent::AllSnoozedRows(found.pins, kNow, 1);
    return found;
  }
  bool Open(int id) const { return std::any_of(windows.begin(), windows.end(), [id](const Window& w) { return w.id == id; }); }
};
struct Panel {
  crescent::AllSnoozedShown<Found> shown;
  int makes = 0;
  void Look(const World& world) {
    Found now = world.Gather();
    std::string signature = crescent::AllSnoozedSignature(now.pins, now.rows, now.profiles, now.listed);
    if (shown.Look(std::move(now), std::move(signature))) ++makes;
  }
  // The window the row at `index` acts on, or -1.
  int Target(size_t index) const { return index < shown.found.rows.size() ? shown.found.window[shown.found.rows[index].pin] : -1; }
};

void Looking() {
  using crescent::AllSnoozedLook;
  using crescent::AllSnoozedLookFor;
  Check(AllSnoozedLookFor(false, false) == AllSnoozedLook::kMake && AllSnoozedLookFor(false, true) == AllSnoozedLook::kMake, "the first look makes the rows, whatever it finds");
  Check(AllSnoozedLookFor(true, false) == AllSnoozedLook::kMake, "a list that is not the one shown is made again");
  Check(AllSnoozedLookFor(true, true) == AllSnoozedLook::kRetarget, "a list that is the one shown keeps its rows and takes the pins of this pass");

  // The sequence of the review. Two windows A (1) and B (2) of one Profile each hold the pin; the panel is open in A; B is in front and the reminder is changed there, so the panel looks again and
  // B's copy is the one that wins the tie; B closes; the panel looks again: the same words, a different window's tab. The row must act on A's tab, the one that is still there.
  World world;
  world.windows = {{1, {"tax"}}, {2, {"tax"}}};
  world.until["tax"] = kNow + 3 * kMsPerHour;
  Panel panel;
  panel.Look(world);
  Check(panel.makes == 1 && panel.Target(0) == 1, "the panel opens in window A: the row acts on A's copy of the pin");
  world.windows = {{2, {"tax"}}, {1, {"tax"}}};  // B comes to the front
  world.until["tax"] = kNow + kMsPerHour;        // and the reminder is changed there
  panel.Look(world);
  Check(panel.makes == 2 && panel.Target(0) == 2, "B in front and the reminder changed: the list is made again, B's copy wins the tie");
  world.windows = {{1, {"tax"}}};  // B closes
  panel.Look(world);
  Check(panel.makes == 2, "B closes: the words are the same, so the rows are not made again (a row with the keyboard keeps it)");
  Check(world.Open(panel.Target(0)) && panel.Target(0) == 1, "B closes: the row acts on the pin of window A, which is there, not on B's tab, which is gone");

  // Any order of openings, closings, windows coming to the front and reminders changing: after each look every row acts on the copy of the pin the last pass found, in a window that is open; and
  // the rows are made only for a list that is not the one shown.
  uint64_t seed = 99;
  const auto next = [&seed](uint64_t n) {
    seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
    return (seed >> 33) % n;
  };
  const std::vector<std::string> ids = {"a", "b", "c"};
  World w;
  Panel p;
  int next_window = 1, looks = 0, ties = 0;
  bool follows = true, open = true, remade_only_when_changed = true;
  for (int step = 0; step < 6000; ++step) {
    switch (next(5)) {
      case 0: {  // a window opens with some of the pins, in front
        World::Window window{next_window++, {}};
        for (const auto& id : ids)
          if (next(2)) window.pins.push_back(id);
        w.windows.insert(w.windows.begin(), std::move(window));
        break;
      }
      case 1:  // a window closes
        if (!w.windows.empty()) w.windows.erase(w.windows.begin() + static_cast<long>(next(w.windows.size())));
        break;
      case 2:  // a window comes to the front
        if (!w.windows.empty()) {
          const size_t at = next(w.windows.size());
          std::rotate(w.windows.begin(), w.windows.begin() + static_cast<long>(at), w.windows.begin() + static_cast<long>(at) + 1);
        }
        break;
      case 3:  // a reminder changes (or the pin is woken, or put back to sleep)
        w.until[ids[next(ids.size())]] = next(4) == 0 ? 0 : kNow + static_cast<int64_t>(1 + next(3)) * kMsPerHour;
        break;
      default:
        break;
    }
    const Found before = p.shown.found;
    const bool was_built = p.shown.built;
    const std::string before_signature = p.shown.signature;
    const int made = p.makes;
    p.Look(w);
    ++looks;
    const Found now = w.Gather();
    for (size_t i = 0; i < now.rows.size(); ++i) {
      follows = follows && p.Target(i) == now.window[now.rows[i].pin];
      open = open && w.Open(p.Target(i));
    }
    follows = follows && p.shown.found.rows.size() == now.rows.size();
    const std::string signature = crescent::AllSnoozedSignature(now.pins, now.rows, now.profiles, now.listed);
    const bool same = was_built && signature == before_signature;
    remade_only_when_changed = remade_only_when_changed && (p.makes != made) == !same;
    if (same) {
      bool differs = false;
      for (size_t i = 0; i < now.rows.size(); ++i) differs = differs || before.window[before.rows[i].pin] != now.window[now.rows[i].pin];
      if (differs) ++ties;
    }
  }
  Check(follows, "after any look, each row acts on the copy of its pin that the last pass found");
  Check(open, "after any look, each row acts on a tab in a window that is open (never one of a window that has closed)");
  Check(remade_only_when_changed, "the rows are made again for a list that is not the one shown, and for no other");
  Check(ties > 100, "the model met the tie (the same words, another window's copy) " + std::to_string(ties) + " times in " + std::to_string(looks) + " looks");
}

}  // namespace

void WakeIcon() {
  using crescent::SnoozeRowSurface;
  using crescent::SnoozeWakeHandlesReturn;
  Check(SnoozeWakeHandlesReturn(SnoozeRowSurface::kSidebarSection, true), "sidebar handles plain Return on Wake now");
  Check(!SnoozeWakeHandlesReturn(SnoozeRowSurface::kCardOrPage, true), "card and page leave Return on Wake now to the platform");
  Check(!SnoozeWakeHandlesReturn(SnoozeRowSurface::kSidebarSection, false), "sidebar leaves other wake keys to the platform");
  using crescent::SnoozeRowDisplay;
  using crescent::SnoozeRowDisplayFor;
  Check(SnoozeRowDisplayFor(true, true, false, false, false) == SnoozeRowDisplay::kClockAndText,
        "a sleeping row at rest shows the alarm and time");
  Check(SnoozeRowDisplayFor(true, true, true, false, false) == SnoozeRowDisplay::kWake, "hover replaces the time with Wake now");
  Check(SnoozeRowDisplayFor(true, true, false, true, false) == SnoozeRowDisplay::kWake, "row focus reveals Wake now");
  Check(SnoozeRowDisplayFor(true, true, false, false, true) == SnoozeRowDisplay::kWake, "button focus keeps Wake now visible");
  Check(SnoozeRowDisplayFor(true, false, false, false, false) == SnoozeRowDisplay::kClock, "the clock stands alone without a time");
  Check(SnoozeRowDisplayFor(true, false, true, false, false) == SnoozeRowDisplay::kWake, "a sleeping pin can wake without a label");
  Check(SnoozeRowDisplayFor(false, true, true, true, false) == SnoozeRowDisplay::kClockAndText, "a due pin keeps its clock and Due on hover and focus");
  Check(crescent::AllSnoozedWakeName() == u"Wake now", "the wake button is named 'Wake now', as the menu's item says it");
}

// The page's search, its Wakes buckets, and what the chips of its filter panel keep (crescent/all_snoozed_policy.h).
void SearchAndFilter() {
  using crescent::AllSnoozedFilter;
  using crescent::AllSnoozedWake;
  // Search: the title or the address, compared without case; nothing typed keeps everything.
  Check(crescent::AllSnoozedSearchKeeps(u"", u"Tax form", u"example.com/a"), "nothing typed keeps every pin");
  Check(crescent::AllSnoozedSearchKeeps(u"   ", u"Tax form", u"example.com/a"), "only spaces typed keeps every pin");
  Check(crescent::AllSnoozedSearchKeeps(u"TAX", u"Tax form", u"example.com/a"), "the search finds a title without regard to case");
  Check(crescent::AllSnoozedSearchKeeps(u"example", u"Tax form", u"www.Example.com/a"), "the search finds an address");
  Check(crescent::AllSnoozedSearchKeeps(u" tax ", u"Tax form", u""), "spaces around the words typed are not searched for");
  Check(!crescent::AllSnoozedSearchKeeps(u"recipe", u"Tax form", u"example.com/a"), "a word in neither the title nor the address keeps no pin");

  // Wake buckets, against fixed midnights: today ends 5h after now, tomorrow ends a day after that.
  const crescent::AllSnoozedDayEdges edges{kNow + 5 * kMsPerHour, kNow + 5 * kMsPerHour + kMsPerDay};
  const auto bucket = [&](int64_t after) { return crescent::AllSnoozedWakeOf(kNow + after, kNow, edges); };
  Check(bucket(kMsPerMinute) == AllSnoozedWake::kWithinHour, "a pin that wakes in a minute is within the hour");
  Check(bucket(kMsPerHour) == AllSnoozedWake::kWithinHour, "a pin that wakes in exactly an hour is within the hour");
  Check(bucket(kMsPerHour + 1) == AllSnoozedWake::kToday, "a pin that wakes just after the hour, before midnight, is today");
  Check(bucket(5 * kMsPerHour - 1) == AllSnoozedWake::kToday, "the last moment before midnight is today");
  Check(bucket(5 * kMsPerHour) == AllSnoozedWake::kTomorrow, "midnight itself is tomorrow");
  Check(bucket(5 * kMsPerHour + kMsPerDay - 1) == AllSnoozedWake::kTomorrow, "the last moment of tomorrow is tomorrow");
  Check(bucket(5 * kMsPerHour + kMsPerDay) == AllSnoozedWake::kLater, "the midnight that ends tomorrow is later");
  Check(bucket(30 * kMsPerDay) == AllSnoozedWake::kLater, "a pin that wakes in a month is later");
  // The hour wins over the day: 20 minutes to the wake, a minute to midnight, is still "Within an Hour".
  const crescent::AllSnoozedDayEdges soon{kNow + kMsPerMinute, kNow + kMsPerMinute + kMsPerDay};
  Check(crescent::AllSnoozedWakeOf(kNow + 20 * kMsPerMinute, kNow, soon) == AllSnoozedWake::kWithinHour, "the first hour is its own bucket even across midnight");
  // Every pin is in exactly one bucket, in order of time.
  int64_t last = -1;
  bool in_order = true;
  for (int64_t after = kMsPerMinute; after < 40 * kMsPerDay; after += 7 * kMsPerMinute) {
    const int64_t at = static_cast<int64_t>(bucket(after));
    in_order = in_order && at >= last;
    last = at;
  }
  Check(in_order, "the buckets run Within an Hour, Today, Tomorrow, Later as the time grows");
  Check(crescent::AllSnoozedWakeWords(AllSnoozedWake::kWithinHour) == u"Within an Hour" && crescent::AllSnoozedWakeWords(AllSnoozedWake::kToday) == u"Today" &&
        crescent::AllSnoozedWakeWords(AllSnoozedWake::kTomorrow) == u"Tomorrow" && crescent::AllSnoozedWakeWords(AllSnoozedWake::kLater) == u"Later",
        "the chips of the Wakes row say Within an Hour, Today, Tomorrow, Later");
  // The real midnights: after now, a day apart (give or take a clock change), and each at local 00:00.
  const crescent::AllSnoozedDayEdges real = crescent::AllSnoozedEdgesAt(kNow);
  Check(real.today_end_ms > kNow && real.today_end_ms - kNow <= 25 * kMsPerHour, "tonight's midnight is within the next 25 hours");
  Check(real.tomorrow_end_ms - real.today_end_ms >= 23 * kMsPerHour && real.tomorrow_end_ms - real.today_end_ms <= 25 * kMsPerHour, "the next midnight is a day on");
  base::Time::Exploded local;
  base::Time::FromMillisecondsSinceUnixEpoch(real.today_end_ms).LocalExplode(&local);
  Check(local.hour == 0 && local.minute == 0, "the day ends at local midnight");

  // Filter: OR within a row, AND across rows, a row with nothing on filters nothing.
  AllSnoozedPin a = Pin("work", "a", u"A", kNow + kMsPerHour, u"Home");
  a.space_id = "s1";
  AllSnoozedPin b = Pin("home", "b", u"B", kNow + kMsPerHour, u"Home");
  b.space_id = "s1";  // the same id as a's Space, in another Profile
  AllSnoozedFilter filter;
  Check(crescent::AllSnoozedFilterKeeps(filter, a, AllSnoozedWake::kToday) && filter.count() == 0, "no chip on keeps every pin");
  filter.profiles = {"work"};
  Check(crescent::AllSnoozedFilterKeeps(filter, a, AllSnoozedWake::kToday) && !crescent::AllSnoozedFilterKeeps(filter, b, AllSnoozedWake::kToday), "a Profile chip keeps that Profile's pins");
  filter.profiles = {"work", "home"};
  Check(crescent::AllSnoozedFilterKeeps(filter, a, AllSnoozedWake::kToday) && crescent::AllSnoozedFilterKeeps(filter, b, AllSnoozedWake::kToday), "two Profile chips are alternatives");
  filter = {};
  filter.spaces = {crescent::AllSnoozedPinKey("work", "s1")};
  Check(crescent::AllSnoozedFilterKeeps(filter, a, AllSnoozedWake::kToday) && !crescent::AllSnoozedFilterKeeps(filter, b, AllSnoozedWake::kToday),
        "a Space chip is one Space of one Profile: another Profile's Space of the same id is not kept");
  filter = {};
  filter.wakes = {AllSnoozedWake::kTomorrow, AllSnoozedWake::kLater};
  Check(!crescent::AllSnoozedFilterKeeps(filter, a, AllSnoozedWake::kToday) && crescent::AllSnoozedFilterKeeps(filter, a, AllSnoozedWake::kTomorrow) &&
        crescent::AllSnoozedFilterKeeps(filter, a, AllSnoozedWake::kLater), "Wakes chips are alternatives");
  filter.profiles = {"work"};
  filter.spaces = {crescent::AllSnoozedPinKey("work", "s1")};
  Check(crescent::AllSnoozedFilterKeeps(filter, a, AllSnoozedWake::kLater) && !crescent::AllSnoozedFilterKeeps(filter, a, AllSnoozedWake::kToday) &&
        !crescent::AllSnoozedFilterKeeps(filter, b, AllSnoozedWake::kLater), "the rows are all required: Profile and Space and Wake");
  Check(filter.count() == 4, "the Filter button counts every chip on");
  // A chip that is gone leaves the filter.
  crescent::AllSnoozedPruneFilter(filter, {"home"}, {crescent::AllSnoozedPinKey("work", "s1")});
  Check(filter.profiles.empty() && filter.spaces.size() == 1 && filter.wakes.size() == 2, "a Profile or Space that is no longer offered leaves the filter, the other chips stay");
  Check(!crescent::AllSnoozedShowsProfileRow(0) && !crescent::AllSnoozedShowsProfileRow(1) && crescent::AllSnoozedShowsProfileRow(2), "the Profiles row shows only with more than one Profile listed");
  Check(crescent::AllSnoozedKeptSignature({true, false, true}) == "101" && crescent::AllSnoozedKeptSignature({true, true}) != crescent::AllSnoozedKeptSignature({true, false}),
        "which rows stay is part of what the page compares");

  // The Space's icon is in front of its name in the row, and only when it has one.
  AllSnoozedPin with_icon = Pin("p", "i", u"T", kNow + kMsPerHour, u"Home", {u"Reading"});
  with_icon.space_icon = u"🏠";
  Check(crescent::AllSnoozedPlace(with_icon, 1) == u"🏠 Home › Reading", "a Space's icon comes before its name in the row's place");
  Check(crescent::AllSnoozedPlace(with_icon, 2) == u"p · 🏠 Home › Reading", "with several Profiles the Profile still comes first");
  with_icon.space_icon.clear();
  Check(crescent::AllSnoozedPlace(with_icon, 1) == u"Home › Reading", "a Space with no icon is its name alone");
  with_icon.space_icon = u"🏠";
  Check(crescent::AllSnoozedValue(with_icon, u"45m", 1) == u"snoozed, 45m left, in Home", "a screen reader hears the Space's name, not its icon");

  // The Spaces chips: icon and name; two Profiles with a Space of one name also name their Profile.
  std::vector<crescent::AllSnoozedSpaceOption> options = {
      {"work", "s1", u"Work", u"Home", u"🏠"}, {"work", "s2", u"Work", u"Plans", u""}, {"home", "s1", u"Personal", u"Home", u"🌎"}};
  auto chips = crescent::AllSnoozedSpaceChips(options, 2);
  Check(chips.size() == 3 && chips[0].text == u"🏠 Home · Work" && chips[0].name == u"Home, Work Profile" && chips[2].text == u"🌎 Home · Personal",
        "Spaces of one name in two Profiles say which Profile they are in");
  Check(chips[1].text == u"Plans" && chips[1].name == u"Plans", "a Space with no icon and a name of its own is its name alone");
  Check(chips[0].key == crescent::AllSnoozedPinKey("work", "s1") && chips[0].key != chips[2].key, "the chips' keys tell two Profiles' Spaces of one id apart");
  chips = crescent::AllSnoozedSpaceChips(options, 1);
  Check(chips[0].text == u"🏠 Home", "with one Profile the chips do not name it");
}

int main() {
  // Case folding needs ICU's data.
  if (!base::i18n::InitializeICU()) {
    std::cout << "FAIL ICU did not start" << std::endl;
    return 1;
  }
  Listing();
  Ordering();
  WakeIcon();
  Copies();
  Words();
  Arrows();
  Unpinning();
  Catalog();
  EmptyAndNotes();
  SpaceSwitching();
  KeyAndDedupe();
  Signature();
  Looking();
  SearchAndFilter();
  std::cout << g_checks << " checks, " << g_failures << " failures" << std::endl;
  if (g_failures) return 1;
  std::cout << "ALL_SNOOZED_POLICY_PASS (" << g_checks << " checks)" << std::endl;
  return 0;
}
