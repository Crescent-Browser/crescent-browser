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
// - the page's search field keeps the pins whose title or address has the words typed (compared without case), and its filter panel keeps the pins a chip row allows: Profiles (only with more than
//   one Profile listed), Spaces, and Wakes. Within a row the chips are alternatives (any one matches), between rows all must match, and a row with no chip on filters nothing;
// - a Wakes chip is one of four buckets of the time left that do not overlap: "Within an Hour" (an hour or less from now), "Today" (more than an hour from now, before tonight's midnight),
//   "Tomorrow" (after midnight, before the midnight that ends tomorrow) and "Later" (after that);
// - a row names its Space with the Space's icon in front ("🏠 Home") when the Space has one.
// Nothing leaves the computer for any of this, and nothing is recorded.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/i18n/case_conversion.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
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
  // The Space's id in its Profile (with `profile`, which Space the filter's chip means) and its icon as the Space bar draws it (an emoji); empty for a Space with none.
  std::string space_id;
  std::u16string space_icon;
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

// "🏠 Space › Folder › Subfolder" (the Space's icon first, when it has one), with "Profile · " in front when there is more than one Profile.
inline std::u16string AllSnoozedPlace(const AllSnoozedPin& pin, size_t profiles) {
  std::u16string path;
  const auto add = [&path](const std::u16string& part) {
    if (part.empty()) return;
    if (!path.empty()) path += u" › ";
    path += part;
  };
  if (!pin.space.empty()) add(pin.space_icon.empty() ? pin.space : pin.space_icon + u" " + pin.space);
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

// ---- The page's search and filter ----

// When a pin wakes, as a chip of the Wakes row says it. Every pin asleep is in exactly one.
enum class AllSnoozedWake { kWithinHour, kToday, kTomorrow, kLater };
inline std::u16string AllSnoozedWakeWords(AllSnoozedWake wake) {
  switch (wake) {
    case AllSnoozedWake::kWithinHour: return u"Within an Hour";
    case AllSnoozedWake::kToday: return u"Today";
    case AllSnoozedWake::kTomorrow: return u"Tomorrow";
    case AllSnoozedWake::kLater: return u"Later";
  }
  return {};
}
inline constexpr AllSnoozedWake kAllSnoozedWakes[] = {AllSnoozedWake::kWithinHour, AllSnoozedWake::kToday, AllSnoozedWake::kTomorrow, AllSnoozedWake::kLater};

// The two midnights the buckets are cut at: the one that ends today and the one that ends tomorrow, in the person's time zone.
struct AllSnoozedDayEdges {
  int64_t today_end_ms = 0;
  int64_t tomorrow_end_ms = 0;
};
// Midnight is found from a point well inside the next day (36 hours on), so that a day of 23 or 25 hours (a clock change) still ends at midnight.
inline AllSnoozedDayEdges AllSnoozedEdgesAt(int64_t now_ms) {
  const base::Time now = base::Time::FromMillisecondsSinceUnixEpoch(now_ms);
  const base::Time today_end = (now.LocalMidnight() + base::Hours(36)).LocalMidnight();
  const base::Time tomorrow_end = (today_end + base::Hours(36)).LocalMidnight();
  return {today_end.InMillisecondsSinceUnixEpoch(), tomorrow_end.InMillisecondsSinceUnixEpoch()};
}
// The bucket a pin that wakes at `until_ms` is in. The first hour comes first, so a pin that wakes in 20 minutes at 23:50 is "Within an Hour", not "Today" or "Tomorrow".
inline AllSnoozedWake AllSnoozedWakeOf(int64_t until_ms, int64_t now_ms, const AllSnoozedDayEdges& edges) {
  if (until_ms - now_ms <= kMsPerHour) return AllSnoozedWake::kWithinHour;
  if (until_ms < edges.today_end_ms) return AllSnoozedWake::kToday;
  if (until_ms < edges.tomorrow_end_ms) return AllSnoozedWake::kTomorrow;
  return AllSnoozedWake::kLater;
}

// What the panel's chips have on. Profiles and Spaces are keys (a Profile's key; AllSnoozedPinKey of the Profile's key and the Space's id: two Profiles may each have a Space of one id).
struct AllSnoozedFilter {
  std::set<std::string> profiles;
  std::set<std::string> spaces;
  std::set<AllSnoozedWake> wakes;
  bool profiles_on() const { return !profiles.empty(); }
  bool spaces_on() const { return !spaces.empty(); }
  bool wakes_on() const { return !wakes.empty(); }
  // How many chips are on: what the Filter button shows while the panel is folded.
  size_t count() const { return profiles.size() + spaces.size() + wakes.size(); }
  bool operator==(const AllSnoozedFilter&) const = default;
};
inline std::string AllSnoozedSpaceKey(const AllSnoozedPin& pin) { return AllSnoozedPinKey(pin.profile, pin.space_id); }
// Whether a pin that wakes in `wake` stays in the list: all rows that have a chip on must allow it.
inline bool AllSnoozedFilterKeeps(const AllSnoozedFilter& filter, const AllSnoozedPin& pin, AllSnoozedWake wake) {
  if (filter.profiles_on() && !filter.profiles.contains(pin.profile)) return false;
  if (filter.spaces_on() && !filter.spaces.contains(AllSnoozedSpaceKey(pin))) return false;
  if (filter.wakes_on() && !filter.wakes.contains(wake)) return false;
  return true;
}
// Whether the words typed are in the pin's title or its address (`address` as the row shows it, without a password in it). Nothing typed keeps every pin.
inline bool AllSnoozedSearchKeeps(std::u16string_view query, std::u16string_view title, std::u16string_view address) {
  std::u16string needle;
  base::TrimWhitespace(base::i18n::ToLower(query), base::TRIM_ALL, &needle);
  if (needle.empty()) return true;
  return base::i18n::ToLower(title).find(needle) != std::u16string::npos || base::i18n::ToLower(address).find(needle) != std::u16string::npos;
}
// Which rows stay, as one string that two lists with the same rows standing share: the page looks again at a list that is the same, and this tells it a filter, a search or the clock changed what stays.
inline std::string AllSnoozedKeptSignature(const std::vector<bool>& kept) {
  std::string out;
  for (const bool one : kept) out += one ? '1' : '0';
  return out;
}
inline std::u16string AllSnoozedFilterName() { return u"Filter Snoozed"; }
inline std::u16string AllSnoozedSearchName() { return u"Search Snoozed"; }
inline std::u16string AllSnoozedSearchPlaceholder() { return u"Search Snoozed…"; }
// What the list says when pins are asleep but the search and the chips keep none of them.
inline std::u16string AllSnoozedNoMatch() { return u"No matching snoozed tabs."; }

// One Space of a listed Profile, as the Spaces row of the panel offers it.
struct AllSnoozedSpaceOption {
  std::string profile, id;
  std::u16string profile_name, name, icon;
};
// A chip of the panel: the key the filter holds, the words on it, and the name a screen reader says.
struct AllSnoozedChip {
  std::string key;
  std::u16string text, name;
  bool operator==(const AllSnoozedChip&) const = default;
};
// The Spaces chips: the Space's icon, then its name. When two Profiles each have a Space of one name, the chip also says its Profile ("Home · Work"), so that they can be told apart; a screen reader
// hears "Home, Work Profile". `profiles` is how many Profiles the person has (with one there is nothing to tell apart).
inline std::vector<AllSnoozedChip> AllSnoozedSpaceChips(const std::vector<AllSnoozedSpaceOption>& options, size_t profiles) {
  std::vector<AllSnoozedChip> chips;
  for (const AllSnoozedSpaceOption& option : options) {
    bool clash = false;
    if (profiles > 1)
      for (const AllSnoozedSpaceOption& other : options) clash = clash || (other.profile != option.profile && other.name == option.name);
    std::u16string text = option.icon.empty() ? option.name : option.icon + u" " + option.name;
    std::u16string name = option.name;
    if (clash) {
      std::u16string profile;
      base::TrimWhitespace(option.profile_name, base::TRIM_ALL, &profile);
      if (!profile.empty()) {
        text += u" · " + profile;
        name += u", " + profile + u" Profile";
      }
    }
    chips.push_back({AllSnoozedPinKey(option.profile, option.id), std::move(text), std::move(name)});
  }
  return chips;
}
// The Profiles row is there only when more than one Profile is listed (has a window open on this computer).
inline bool AllSnoozedShowsProfileRow(size_t listed) { return listed > 1; }
// Chips of the filter that no longer exist (a Space deleted, a Profile whose window closed) go, so that nothing is filtered by a chip that is not shown.
inline void AllSnoozedPruneFilter(AllSnoozedFilter& filter, const std::set<std::string>& profile_keys, const std::set<std::string>& space_keys) {
  std::erase_if(filter.profiles, [&](const std::string& key) { return !profile_keys.contains(key); });
  std::erase_if(filter.spaces, [&](const std::string& key) { return !space_keys.contains(key); });
}

}  // namespace crescent
