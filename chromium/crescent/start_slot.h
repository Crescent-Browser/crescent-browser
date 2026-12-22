// Copyright 2026 Crescent Authors. MIT License.
// The start page slot (v0.2 step 7, row 21; docs/plans/v0.2/themes-boosts-mods.md, B3 and B4): which address a new tab gets, from pages.toml, the pages that can be shown and the
// start pages of the mods that are on; what Settings > Pages says of it; and the process-wide list of mod start page addresses, which the empty-page checks ask.
// Pure: the standard library and the core. The files, the zone and the browser are crescent/start_pages.h. UI thread.
#ifndef CRESCENT_START_SLOT_H_
#define CRESCENT_START_SLOT_H_

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <native/core/config/pages_schedule.h>

namespace crescent {

// ---- Mod start pages ----

// The start page addresses (chrome-extension://...) of the mods that are on, by owner (a Profile's folder) and mod id. The mods service keeps them.
using ModStartAddresses = std::map<std::string, std::string>;  // mod id -> address

// What happens after a change: `gone` are addresses that are no longer anybody's in this owner. Set once by the browser, null in the tests of the rest.
using ModStartPagesChanged = void (*)(const std::string& owner, const std::vector<std::string>& gone);
void SetModStartPagesObserver(ModStartPagesChanged observer);

void SetModStartPages(const std::string& owner, ModStartAddresses pages);
// The owner's Profile is going: forgotten without telling anybody.
void ForgetModStartPages(const std::string& owner);
ModStartAddresses ModStartPagesOf(const std::string& owner);
// Whether two addresses are the same document, by the same rule.
bool SameDocumentAddress(std::string_view a, std::string_view b);

// ---- The mark ----
// An address alone never makes a tab an empty one. Crescent's own rewrite of chrome://newtab ends the address of a page or a mod's start page with a fragment that holds a
// secret of this Profile, and the tab's own (virtual) address stays chrome://newtab. Both together are the mark. A policy's or an extension's new tab page has no
// secret, and a page opened by hand says its own address. A tab the person used gets the address without the mark as its own, so a session saves it as it was.

void SetNewTabMark(const std::string& owner, const std::string& secret);
void ForgetNewTabMark(const std::string& owner);
// `address` as a new tab loads it.
std::string MarkedAddress(std::string_view address, std::string_view secret);
// `address` without the mark's fragment; any other fragment stays.
std::string UnmarkedAddress(std::string_view address);
// Whether a tab whose document is `address` and whose own address is `tab_address` carries the owner's mark.
bool HasNewTabMark(const std::string& owner, std::string_view address, std::string_view tab_address);

// The empty page a new tab gets before the files are read: `number` says which navigation waited.
std::string WaitingAddress(std::string_view blank, std::string_view secret, int number);
std::optional<int> WaitingNumber(std::string_view address, std::string_view secret);

// What the browser finds of a tab that waited. Only an untouched one is filled.
struct FillFacts {
  bool loaded = false;       // the document of the committed entry is the one shown
  bool only_entry = false;   // the tab's one entry: it was not navigated
  bool pending = false;      // something else is on its way
  bool new_tab = false;      // its own address is still chrome://newtab
  bool used = false;         // a key, a click or a scroll in it
  bool pinned = false;       // a pin or a Favorite
  bool split = false;
  bool closing = false;
  bool bar_open = false;     // the command bar is open over it
};
bool MayFill(const FillFacts& tab);
// Whether a key press in a page is use of the page: not a modifier alone, and not a shortcut with Cmd or Ctrl other than cut, paste and undo, which change a field.
bool IsPageUseKey(int windows_key_code, bool command_or_control);

// ---- The decision ----

// What can be shown now.
struct SlotPage {
  SlotPage();
  SlotPage(const SlotPage&);
  SlotPage& operator=(const SlotPage&);
  SlotPage(SlotPage&&);
  SlotPage& operator=(SlotPage&&);
  ~SlotPage();
  SlotPage(std::string id, std::string title, std::string problem, bool loaded);
  std::string id;
  std::string title;    // may be empty
  std::string problem;  // why page.toml as it is now was not taken; empty when it was
  bool loaded = false;  // a version reads; without one the page is not shown
};
struct SlotFacts {
  SlotFacts();
  SlotFacts(const SlotFacts&);
  SlotFacts& operator=(const SlotFacts&);
  SlotFacts(SlotFacts&&);
  SlotFacts& operator=(SlotFacts&&);
  ~SlotFacts();
  std::vector<SlotPage> pages;
  ModStartAddresses mods;                                // the mods whose start page can be opened now
  std::map<std::string, std::string> mod_reasons;        // mod id -> why it cannot, in words; a mod that is not here and not in `mods` is "not installed"
};
struct SlotInputs {
  SlotInputs();
  SlotInputs(const SlotInputs&);
  SlotInputs& operator=(const SlotInputs&);
  SlotInputs(SlotInputs&&);
  SlotInputs& operator=(SlotInputs&&);
  ~SlotInputs();
  int64_t now = 0;
  // The zone rules of the schedule's `tz` from `now` (pages_schedule.h).
  std::function<config::ZoneRules(int64_t now)> zone;
  config::ScheduleEvent event = config::ScheduleEvent::kNewTab;
  bool private_window = false;
  bool safe_mode = false;
};
struct SlotAnswer {
  SlotAnswer();
  SlotAnswer(const SlotAnswer&);
  SlotAnswer& operator=(const SlotAnswer&);
  SlotAnswer(SlotAnswer&&);
  SlotAnswer& operator=(SlotAnswer&&);
  ~SlotAnswer();
  std::string address;  // empty: Crescent's own empty page
  std::string page;     // "", a page's id or "mod:<id>": what `address` is
  config::ScheduleAnswer schedule;
  std::vector<std::string> skipped;  // the entries passed over because what they name cannot be shown, in words
};
// What the schedule names that cannot be shown now, as AnswerSchedule takes it. Worked out when pages or mods change, not for each new tab.
std::vector<std::string> UnavailableNames(const config::PagesSchedule& schedule, const SlotFacts& facts);

// A new tab's address now, empty for the empty page: only the present moment is asked. `offset` is the zone's offset from UTC at `now`.
std::string NewTabAddress(const config::PagesSchedule& schedule, const ModStartAddresses& mods, const std::vector<std::string>& unavailable, int64_t now, int32_t offset,
                          config::ScheduleEvent event, bool safe_mode);

// Never reads a file and never waits. For Settings: it also keeps why. The address of a page of yours is chrome://crescent-start/?page=<id>.
SlotAnswer AnswerSlot(const config::PagesSchedule& schedule, const SlotFacts& facts, const SlotInputs& inputs);

// What names in the schedule cannot be shown, for a status document: "\"morning\": there is no folder pages/morning". Says nothing of the time.
std::vector<std::string> SlotProblems(const config::PagesSchedule& schedule, const SlotFacts& facts);

// The pages the schedule names (not ""), for what has to be loaded first.
bool ScheduleNamesPages(const config::PagesSchedule& schedule);
bool ScheduleNamesMods(const config::PagesSchedule& schedule);

// ---- Settings > Pages ----

struct PagesSettingsRow {
  PagesSettingsRow();
  PagesSettingsRow(const PagesSettingsRow&);
  PagesSettingsRow& operator=(const PagesSettingsRow&);
  PagesSettingsRow(PagesSettingsRow&&);
  PagesSettingsRow& operator=(PagesSettingsRow&&);
  ~PagesSettingsRow();
  std::string id;     // a page's id or "mod:<id>"
  std::string title;
  std::string state;  // one line
  bool open = false;  // whether Open may be pressed
  bool folder = false;
};
struct PagesSettings {
  PagesSettings();
  PagesSettings(const PagesSettings&);
  PagesSettings& operator=(const PagesSettings&);
  PagesSettings(PagesSettings&&);
  PagesSettings& operator=(PagesSettings&&);
  ~PagesSettings();
  std::string now;       // which opens now
  std::string why;       // and why
  std::string next;      // what comes next
  std::string problem;   // pages.toml cannot be read, or has warnings; empty otherwise
  std::vector<std::string> notes;  // the entries passed over
  std::vector<PagesSettingsRow> rows;
};
// `schedule_error` is why the file as it is now was not taken (the schedule passed is then the last good one). A mod's row is shown for a mod the schedule names or that is on.
PagesSettings BuildPagesSettings(const config::PagesSchedule& schedule, const std::string& schedule_error, const SlotFacts& facts, const SlotInputs& inputs);

}  // namespace crescent

#endif  // CRESCENT_START_SLOT_H_
