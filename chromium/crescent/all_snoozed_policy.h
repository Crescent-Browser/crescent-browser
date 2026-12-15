// Copyright 2026 Crescent Authors. MIT License.
// "All Snoozed": the panel that lists every pin that is asleep now, across the Spaces (and Profiles) that have a window on this computer (docs/plans/all-snoozed-list.md). The rules,
// pure so they are tested without a browser (all_snoozed_smoke):
// - only a pin that is asleep is listed: one that is due is back among the pins, and is not;
// - soonest wake first, then the title as a person reads it (compared without case), then the id (crescent/snooze_policy.h SortSnoozed); a pin the windows of one Profile each hold a
//   copy of is listed once;
// - a row says the time left, the same words as the Snoozed section ("⏰ 45m"), and under the title "Space › Folder", with the Profile in front ("Work · Home") only when the person has
//   more than one Profile;
// - a screen reader hears the title, then "snoozed, 45m left, in Home" and, with more than one Profile, ", Work Profile": the words of the iPhone's list;
// - nothing asleep: "Nothing is snoozed", and what a snooze is for;
// - a look at the pins that finds the list already shown (the same signature: the same words in the same order) leaves the rows as they are, and gives them the pins it found now: which window
//   held the copy that won the tie may differ from the last pass (a window of the same Profile closed), and a row acts on the pin of the pass it was last looked at, never on one from before.
// Nothing leaves the computer for any of this, and nothing is recorded.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "crescent/all_snoozed_title.h"
#include "crescent/snooze_policy.h"

namespace crescent {

// One pin as the panel's gatherer found it, in whatever order it found it.
struct AllSnoozedPin {
  // The Profile's key (its folder's name), which with the id says which pin this is: two windows of one Profile each hold a copy of it.
  std::string profile;
  std::u16string profile_name;
  // The pin's identity (crescent::TabArchiveIdentity), as SortSnoozed's id.
  std::string id;
  std::u16string title;
  int64_t until_ms = 0;
  std::u16string space;
  // The folders it is in, outermost first; none for a pin at the top level of its Space.
  std::vector<std::u16string> folders;
};

// Which pin this is among the others: the Profile and the identity as one string that no two different pairs share (the Profile's length comes first, so "a" + "bc" and "ab" + "c" differ).
inline std::string AllSnoozedPinKey(const std::string& profile, const std::string& id) { return std::to_string(profile.size()) + ":" + profile + id; }

// What the panel shows of one pin.
struct AllSnoozedRow {
  size_t pin = 0;          // The index of the pin in what AllSnoozedRows was given.
  std::u16string left;     // "45m", "5h", "2d"
  std::u16string chip;     // "⏰ 45m": the time left, at the row's right
  std::u16string place;    // "Home › Reading", "Work · Home"
  std::u16string value;    // What a screen reader says after the title
};

inline std::u16string AllSnoozedTitle() { return u"Snoozed"; }
inline std::u16string AllSnoozedEmptyTitle() { return u"Nothing is snoozed"; }
inline std::u16string AllSnoozedEmptyDetail() { return u"Pins you snooze with Remind Me wait here until they wake."; }
// The menu item and the command.
inline std::u16string AllSnoozedMenuTitle() { return u"All Snoozed"; }
inline std::u16string AllSnoozedCommandTitle() { return std::u16string(kAllSnoozedCommandTitle); }

// A Profile's name as a row says it: trimmed, and nothing at all when the person has only one Profile (nothing to tell apart) or the Profile has no name.
inline std::u16string AllSnoozedProfileWords(const AllSnoozedPin& pin, size_t profiles) {
  if (profiles <= 1) return {};
  std::u16string name;
  base::TrimWhitespace(pin.profile_name, base::TRIM_ALL, &name);
  return name;
}

// "Space › Folder › Subfolder", with "Profile · " in front when there is more than one Profile.
inline std::u16string AllSnoozedPlace(const AllSnoozedPin& pin, size_t profiles) {
  std::u16string path;
  const auto add = [&path](const std::u16string& part) {
    if (part.empty()) return;
    if (!path.empty()) path += u" › ";
    path += part;
  };
  add(pin.space);
  for (const auto& folder : pin.folders) add(folder);
  const std::u16string profile = AllSnoozedProfileWords(pin, profiles);
  return profile.empty() ? path : profile + u" · " + path;
}

// What a screen reader says after the pin's title: "snoozed, 45m left, in Home", and ", Work Profile" when the person has more than one.
inline std::u16string AllSnoozedValue(const AllSnoozedPin& pin, const std::u16string& left, size_t profiles) {
  std::u16string value = u"snoozed, " + left + u" left";
  if (!pin.space.empty()) value += u", in " + pin.space;
  const std::u16string profile = AllSnoozedProfileWords(pin, profiles);
  if (!profile.empty()) value += u", " + profile + u" Profile";
  return value;
}

// The rows, in order. `profiles` is how many Profiles the person has (not how many have a window): it decides whether a row names its Profile.
inline std::vector<AllSnoozedRow> AllSnoozedRows(const std::vector<AllSnoozedPin>& pins, int64_t now_ms, size_t profiles) {
  std::vector<size_t> order;
  for (size_t i = 0; i < pins.size(); ++i)
    if (SnoozeStateAt(pins[i].until_ms, now_ms) == SnoozeState::kAsleep) order.push_back(i);
  const auto tab = [&pins](size_t i) { return SnoozedTab{pins[i].id, pins[i].title, pins[i].until_ms}; };
  std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
    const SnoozedTab x = tab(a), y = tab(b);
    if (SnoozedBefore(x, y)) return true;
    if (SnoozedBefore(y, x)) return false;
    // The same minute, title and id: two Profiles' pins. The Profile's key keeps the order the same on every pass.
    return pins[a].profile < pins[b].profile;
  });
  std::vector<AllSnoozedRow> rows;
  // The pins listed so far, by Profile and identity, in a hash set: a pin is looked up, not searched for in the rows (the sort above is what costs n log n; this is a pass of one look-up each).
  std::unordered_set<std::string> listed;
  listed.reserve(order.size());
  for (const size_t i : order) {
    const AllSnoozedPin& pin = pins[i];
    // The same pin in two windows of one Profile is one row (the soonest copy, which sorts first).
    if (!listed.insert(AllSnoozedPinKey(pin.profile, pin.id)).second) continue;
    AllSnoozedRow row;
    row.pin = i;
    row.left = SnoozeChipText(pin.until_ms, now_ms);
    row.chip = u"⏰ " + row.left;
    row.place = AllSnoozedPlace(pin, profiles);
    row.value = AllSnoozedValue(pin, row.left, profiles);
    rows.push_back(std::move(row));
  }
  return rows;
}

// What a pass would show, to tell whether it changed: how many Profiles there are and have a window, and each row's Profile, identity, title, time left and place, in order. Which window holds the
// pin is not in it (that is not shown), so two passes that differ only in that have the same signature.
inline std::string AllSnoozedSignature(const std::vector<AllSnoozedPin>& pins, const std::vector<AllSnoozedRow>& rows, size_t profiles, size_t listed) {
  std::string signature = std::to_string(profiles) + "/" + std::to_string(listed) + "|";
  for (const AllSnoozedRow& row : rows) {
    const AllSnoozedPin& line = pins[row.pin];
    signature += line.profile + "\x1f" + line.id + "\x1f" + base::UTF16ToUTF8(line.title) + "\x1f" + base::UTF16ToUTF8(row.chip) + "\x1f" + base::UTF16ToUTF8(row.place) + "\x1e";
  }
  return signature;
}

// What a look at the pins does with the rows that are shown. A list that is not the one shown (or the first look) is made: new rows. A list that is the one shown keeps its rows, so that a row that
// has the keyboard keeps it, but takes the pins of this pass: each row acts on the pin its row has in the list found last, so that a copy of the pin in a window that has closed since is never acted on.
enum class AllSnoozedLook { kMake, kRetarget };
inline AllSnoozedLook AllSnoozedLookFor(bool made_before, bool same_list) { return made_before && same_list ? AllSnoozedLook::kRetarget : AllSnoozedLook::kMake; }

// The list a panel or a card shows, and what a look does to it: the view keeps this and nothing else of the list. `Found` is what a pass gathers (the view's own type, with the live tab of each
// pin); the rows hold only their index in it, so replacing it is how they get the pins of the last pass. The tie between the copies of one pin that two windows of one Profile hold is broken by
// which window was in front, which can differ from one pass to the next while the words are the same.
template <typename Found>
struct AllSnoozedShown {
  bool built = false;
  std::string signature;
  Found found;
  // Takes a pass (`signature` is its AllSnoozedSignature). True when the rows are to be made again, false when the rows shown stay as they are.
  bool Look(Found now, std::string now_signature) {
    if (AllSnoozedLookFor(built, now_signature == signature) == AllSnoozedLook::kRetarget) {
      found = std::move(now);
      return false;
    }
    built = true;
    found = std::move(now);
    signature = std::move(now_signature);
    return true;
  }
};

// The card, All Snoozed and the sidebar share this display. A due pin keeps its clock and label.
enum class SnoozeRowSurface { kSidebarSection, kCardOrPage };

inline bool SnoozeWakeHandlesReturn(SnoozeRowSurface surface, bool plain_return) {
  return surface == SnoozeRowSurface::kSidebarSection && plain_return;
}

enum class SnoozeRowDisplay { kClock, kClockAndText, kWake };
inline SnoozeRowDisplay SnoozeRowDisplayFor(bool can_wake, bool has_text, bool pointer_on_row,
                                           bool row_has_focus, bool wake_has_focus) {
  if (can_wake && (pointer_on_row || row_has_focus || wake_has_focus)) return SnoozeRowDisplay::kWake;
  return has_text ? SnoozeRowDisplay::kClockAndText : SnoozeRowDisplay::kClock;
}
inline std::u16string AllSnoozedWakeName() { return u"Wake now"; }

// Whether a row of the panel is marked as a tab row of the sidebar (workspace_commands.h MarkSidebarTabRow): the up and down arrows then select no row and move the focus on, off or through no
// row, as on the sidebar's other rows (crescent/sidebar_keys.h). Unmarked, Down from a control above the list would take the focus onto a sleeping row.
inline constexpr bool kAllSnoozedRowIsATabRow = true;

// Whether the panel's Unpin acts on a pin: only while it is still pinned. The action unpins that one tab (TabStripModel::SetTabPinned), never the tab menu's toggle, which acts on the whole
// selection of tabs and would pin a tab that someone has unpinned since the menu was opened.
inline bool AllSnoozedUnpins(bool still_pinned) { return still_pinned; }

// What the panel says plainly under its list when some of the person's Profiles are not in it: a Profile with no window open has no tabs, so no snoozed pins, on this computer.
inline std::u16string AllSnoozedNote(size_t profiles, size_t listed) {
  if (listed >= profiles) return {};
  return u"Profiles with no window open on this computer are not listed.";
}

}  // namespace crescent
