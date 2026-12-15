// Copyright 2026 Crescent Authors. MIT License.
// The "Snoozed" entry at the end of the tab strip (tabs on top): a tab-shaped item that is not a tab, and the card that opens from it. Tabs on top has no sidebar, so the All Snoozed panel
// (crescent/all_snoozed_policy.h) has nowhere to show; the entry lists the same sleeping pins, in the same order and with the same words. The rules, pure so they are tested without a browser
// (snoozed_tab_smoke):
// - the entry exists only in a normal window that has Spaces, is not private and has its tabs on top (and in no other window is anything built, observed or gathered for it), and is shown only
//   while at least one pin is asleep: with none it is absent (no empty state in the strip); a pin held by two windows of one Profile is one;
// - an entry that was made goes on watching only while its window may still have one (SnoozedTabStaysArmed, in any layout: vertical tabs only hide it): when the window no longer may (its Spaces
//   registry stopped being writable) the next look shuts it down, the card of a command that opened with nothing asleep included: its observers, timers and card go;
// - what it says is the count of the rows of the list ("99+" past 99) and when the first wakes, in the rows' own words ("4 · 57m", SnoozeChipText); in a strip with too little room the time goes
//   first, then the title, and the icon and the count stay; a screen reader hears "Snoozed, 4 pages sleeping, first wakes in 57 minutes" ("wakes in" for one page);
// - the count and the first wake are read in one pass over the pins (a hash set of the pins that sleep: a look-up each, no sorting), with no rows made and no list of the pins kept; the list
//   itself is AllSnoozedRows (one sort), nothing is ordered or worded here;
// - the card opens when the pointer has rested on the entry (350 ms, as the downloads list does), or at once when the entry is pressed or its key (Return, Space) is used, or when the command
//   "View All Snoozed" runs: those stay until dismissed. A hover-opened card closes 450 ms after the pointer has left both the entry and the card (room to cross the gap), never while a
//   row's menu is open; Escape, a row action, the window losing its place in front, a press outside, and the entry going away close it, whatever opened it. After Escape or a row action the
//   card does not open again until the pointer has left and come back. Escape and the window leaving the front also cancel an opening the pointer's resting has begun, so the keys and the
//   window's activation are watched from the moment the pointer rests, not only once the card is open;
// - a card that is open is not rebuilt under an open row menu: the rebuild waits until the menu is gone;
// - "View All Snoozed" (and the Space menu's and the sidebar's All Snoozed) open the card only where the strip is on screen and the window may have the entry; with vertical tabs the strip is
//   still there, unseen, and the sidebar's panel is what opens;
// - Return and Space press the entry (Chromium's buttons take only Space on this computer), with no modifier; a card closed from the keyboard gives the keyboard back to the entry when the entry
//   had it;
// - "Show in Space" goes to the Space the pin is in when the action runs, not the one it was in when the row was made; a pin that is gone does nothing visible;
// - the card's arrow is the one for the half of the window the entry is in, whichever way the window reads (a bubble mirrors the arrow it is given in a right-to-left window).
// Nothing leaves the computer for any of this, and nothing is recorded.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/strings/string_number_conversions.h"
#include "crescent/all_snoozed_policy.h"

namespace crescent {

// What the window the entry would be in is.
struct SnoozedTabWindow {
  bool normal = false;          // a normal browser window, not a popup, an app window or a Settings window
  bool off_the_record = false;  // a private window
  bool has_spaces = false;      // a window of a Profile that has Spaces (CanUseSpaces)
  bool tabs_on_top = false;     // the tab strip is the horizontal one: the sidebar is not there to show the panel
};

// Whether the window can have the entry at all. Vertical tabs show the sidebar's own panel; a private window has no Spaces and lists nothing of a private window.
inline bool SnoozedTabAvailable(const SnoozedTabWindow& window) {
  return window.normal && !window.off_the_record && window.has_spaces && window.tabs_on_top;
}

// Whether an entry that was made goes on watching: while its window may still have one, whichever layout it is in (with vertical tabs the entry only hides, and looks again when the strip comes
// back). A window that no longer may (a normal window whose Profile's Spaces registry is no longer writable or has been emptied) has its entry shut down at the next look: it lets go of what it
// watches (the tabs, the window, its timers) and closes its card, also the card that a command opened with nothing asleep.
inline bool SnoozedTabStaysArmed(const SnoozedTabWindow& window) {
  SnoozedTabWindow in_strip = window;
  in_strip.tabs_on_top = true;
  return SnoozedTabAvailable(in_strip);
}

// The count in the entry's badge: the rows of the list, "99+" beyond 99.
inline std::u16string SnoozedTabBadge(size_t count) {
  if (count > 99) return u"99+";
  std::u16string digits;
  if (count >= 10) digits += static_cast<char16_t>(u'0' + count / 10);
  digits += static_cast<char16_t>(u'0' + count % 10);
  return digits;
}

// A time left as a screen reader says it: "57m" is "57 minutes", "1h" is "1 hour", "2d" is "2 days"; anything else (the rows say "Due" for a pin that is) is left as it is.
inline std::u16string SnoozedSpokenTime(const std::u16string& chip) {
  if (chip.size() < 2) return chip;
  const std::u16string number = chip.substr(0, chip.size() - 1);
  if (!std::ranges::all_of(number, [](char16_t c) { return c >= u'0' && c <= u'9'; })) return chip;
  const bool one = number == u"1";
  switch (chip.back()) {
    case u'm': return number + (one ? u" minute" : u" minutes");
    case u'h': return number + (one ? u" hour" : u" hours");
    case u'd': return number + (one ? u" day" : u" days");
    default: return chip;
  }
}

// What a screen reader says for the entry: "Snoozed, 4 pages sleeping, first wakes in 57 minutes" ("Snoozed, 1 page sleeping, wakes in 57 minutes" for one). `soonest` is the rows' label of when
// the first wakes ("57m").
inline std::u16string SnoozedTabName(size_t count, const std::u16string& soonest) {
  std::u16string name = AllSnoozedTitle() + u", " + base::NumberToString16(count) + (count == 1 ? u" page sleeping" : u" pages sleeping");
  if (!soonest.empty()) name += (count == 1 ? u", wakes in " : u", first wakes in ") + SnoozedSpokenTime(soonest);
  return name;
}

// What the entry says in the strip. The forms, widest first: the icon, "Snoozed" and "4 · 57m"; without the time; the icon and the count only.
enum class SnoozedTabForm { kFull, kNoTime, kCountOnly };

inline std::u16string SnoozedTabBadgeText(size_t count, const std::u16string& soonest, SnoozedTabForm form) {
  std::u16string text = SnoozedTabBadge(count);
  if (form == SnoozedTabForm::kFull && !soonest.empty()) text += u" · " + soonest;
  return text;
}
inline bool SnoozedTabShowsTitle(SnoozedTabForm form) { return form != SnoozedTabForm::kCountOnly; }

// The widest form that fits the room the strip leaves the entry (the widths are the entry's own in each form): the time goes first, then the title.
inline SnoozedTabForm SnoozedTabFormFor(int room, int full_width, int no_time_width) {
  if (room >= full_width) return SnoozedTabForm::kFull;
  if (room >= no_time_width) return SnoozedTabForm::kNoTime;
  return SnoozedTabForm::kCountOnly;
}

// The little the entry needs of a pin: which it is (the Profile's key and the pin's identity: two windows of one Profile each hold a copy of it) and when it wakes.
struct SnoozedPinStamp {
  std::string profile;
  std::string id;
  int64_t until_ms = 0;
};

// What the strip shows for the pins the windows hold, in one pass over them (SnoozedTabCounter): the rows' count (a pin held twice is one), and when the first wakes. No rows are made (AllSnoozedRows
// is for the card, which makes them when it opens): the same count and first wake are the list's, which the smoke checks against it.
struct SnoozedTabSummary {
  bool shown = false;
  size_t count = 0;
  int64_t soonest_ms = 0;
  std::u16string soonest;  // SnoozeChipText: "57m", "2h", "1d"
};

// Counts the pins fed to it, one at a time, for the strip: how many sleep (a pin held twice is one) and when the first wakes. All it keeps is the identity of each pin that sleeps, in a hash set, so a
// pin costs one look-up and the whole is a single pass with no sort and no list of the pins made (the card's rows, which are sorted, are AllSnoozedRows).
class SnoozedTabCounter {
 public:
  explicit SnoozedTabCounter(int64_t now_ms);
  ~SnoozedTabCounter();
  void Add(const std::string& profile, const std::string& id, int64_t until_ms) {
    if (SnoozeStateAt(until_ms, now_ms_) != SnoozeState::kAsleep) return;
    seen_.insert(AllSnoozedPinKey(profile, id));
    if (soonest_ms_ == 0 || until_ms < soonest_ms_) soonest_ms_ = until_ms;
  }
  SnoozedTabSummary Summary(const SnoozedTabWindow& window) const {
    SnoozedTabSummary summary;
    if (!SnoozedTabAvailable(window)) return summary;
    summary.count = seen_.size();
    summary.shown = summary.count > 0;
    summary.soonest_ms = soonest_ms_;
    if (summary.shown) summary.soonest = SnoozeChipText(soonest_ms_, now_ms_);
    return summary;
  }

 private:
  int64_t now_ms_;
  int64_t soonest_ms_ = 0;
  std::unordered_set<std::string> seen_;
};

inline SnoozedTabCounter::SnoozedTabCounter(int64_t now_ms) : now_ms_(now_ms) {}
inline SnoozedTabCounter::~SnoozedTabCounter() = default;

// The same for pins already gathered (the smoke's way in): the counter over the list.
inline SnoozedTabSummary SnoozedTabSummaryFor(const SnoozedTabWindow& window, const std::vector<SnoozedPinStamp>& pins, int64_t now_ms) {
  SnoozedTabCounter counter(now_ms);
  for (const SnoozedPinStamp& pin : pins) counter.Add(pin.profile, pin.id, pin.until_ms);
  return counter.Summary(window);
}

// ------------------------------------------------------------------ the card --

inline constexpr int64_t kSnoozedCardOpenDelayMs = 350;   // the pointer rests on the entry this long before the card opens
inline constexpr int64_t kSnoozedCardCloseGraceMs = 450;  // the pointer may be away from both this long before the card closes

struct SnoozedCardState {
  bool open = false;
  bool pinned = false;        // opened by a press, a key or the command: stays until dismissed
  bool over_entry = false;
  bool over_card = false;
  bool menu_open = false;     // a row's menu is open
  bool dismissed = false;     // Escape or a row action closed it with the pointer still on the entry: not again until the pointer has left
  int64_t over_since_ms = 0;  // when the pointer came onto the entry or the card from outside both
  int64_t away_since_ms = 0;  // when the pointer left both
};

enum class SnoozedCardEvent {
  kEnterEntry,
  kLeaveEntry,
  kEnterCard,
  kLeaveCard,
  kPressEntry,         // a click on the entry
  kKeyEntry,           // Return or Space on the focused entry
  kShowPinned,         // the command View All Snoozed
  kEscape,
  kRowAction,          // a row was pressed, or an action of its menu chosen
  kMenuOpened,
  kMenuClosed,
  kWindowDeactivated,  // the window lost its place in front
  kOutsidePress,       // a press anywhere but the entry and the card
  kEntryHidden,        // nothing sleeps any more, or the window changed layout
};

inline bool SnoozedCardPointerIn(const SnoozedCardState& s) { return s.over_entry || s.over_card; }

inline SnoozedCardState SnoozedCardStep(SnoozedCardState s, SnoozedCardEvent event, int64_t now_ms) {
  const auto close = [&s, now_ms] {
    s.open = false;
    s.pinned = false;
    s.menu_open = false;
    s.dismissed = s.over_entry;
    s.over_card = false;
    if (!s.over_entry) s.away_since_ms = now_ms;
  };
  switch (event) {
    case SnoozedCardEvent::kEnterEntry:
      if (!SnoozedCardPointerIn(s)) s.over_since_ms = now_ms;
      s.over_entry = true;
      break;
    case SnoozedCardEvent::kEnterCard:
      if (!SnoozedCardPointerIn(s)) s.over_since_ms = now_ms;
      s.over_card = true;
      break;
    case SnoozedCardEvent::kLeaveEntry:
      s.over_entry = false;
      if (!s.over_card) {
        s.away_since_ms = now_ms;
        s.dismissed = false;
      }
      break;
    case SnoozedCardEvent::kLeaveCard:
      s.over_card = false;
      if (!s.over_entry) {
        s.away_since_ms = now_ms;
        s.dismissed = false;
      }
      break;
    case SnoozedCardEvent::kPressEntry:
    case SnoozedCardEvent::kKeyEntry:
      // A card that is open from the pointer's resting is kept by the press; a kept one is closed by it.
      if (s.open && s.pinned) {
        close();
      } else {
        s.open = true;
        s.pinned = true;
        s.dismissed = false;
      }
      break;
    case SnoozedCardEvent::kShowPinned:
      s.open = true;
      s.pinned = true;
      s.dismissed = false;
      break;
    case SnoozedCardEvent::kEscape:
      // Also before the card has opened: Escape while the pointer rests on the entry cancels the opening.
      if (s.open) close();
      else if (s.over_entry) s.dismissed = true;
      break;
    case SnoozedCardEvent::kRowAction:
      if (s.open) close();
      break;
    case SnoozedCardEvent::kMenuOpened:
      s.menu_open = s.open;
      break;
    case SnoozedCardEvent::kMenuClosed:
      s.menu_open = false;
      // The pointer is wherever the menu left it: the grace runs from now.
      if (!SnoozedCardPointerIn(s)) s.away_since_ms = now_ms;
      break;
    case SnoozedCardEvent::kWindowDeactivated:
      s = SnoozedCardState();
      s.away_since_ms = now_ms;
      break;
    case SnoozedCardEvent::kOutsidePress:
      if (s.open) close();
      break;
    case SnoozedCardEvent::kEntryHidden:
      s = SnoozedCardState();
      s.away_since_ms = now_ms;
      break;
  }
  return s;
}

// Time passing: the card opens once the pointer has rested on the entry, and a card that the pointer left closes after the grace.
inline SnoozedCardState SnoozedCardTick(SnoozedCardState s, int64_t now_ms) {
  if (!s.open && !s.dismissed && s.over_entry && now_ms - s.over_since_ms >= kSnoozedCardOpenDelayMs) s.open = true;
  if (s.open && !s.pinned && !s.menu_open && !SnoozedCardPointerIn(s) && now_ms - s.away_since_ms >= kSnoozedCardCloseGraceMs) {
    s.open = false;
    s.dismissed = false;
  }
  return s;
}

// How long until a tick would change something, in milliseconds (never negative); -1 when nothing is waiting, so the view needs no timer.
inline int64_t SnoozedCardNextTickMs(const SnoozedCardState& s, int64_t now_ms) {
  int64_t at = -1;
  if (!s.open && !s.dismissed && s.over_entry) at = s.over_since_ms + kSnoozedCardOpenDelayMs;
  if (s.open && !s.pinned && !s.menu_open && !SnoozedCardPointerIn(s)) at = s.away_since_ms + kSnoozedCardCloseGraceMs;
  return at < 0 ? -1 : std::max<int64_t>(0, at - now_ms);
}

// Where the "View All Snoozed" command and the other entry points open the list: in the strip's card where the window may have the entry and its strip is on screen (`tabs_on_top`), else
// (vertical tabs, a private window, a window with no strip) the sidebar's panel.
enum class SnoozedSurface { kCard, kPanel };
inline SnoozedSurface SnoozedSurfaceFor(const SnoozedTabWindow& window) { return SnoozedTabAvailable(window) ? SnoozedSurface::kCard : SnoozedSurface::kPanel; }

// Whether a key on the focused entry presses it: Return and Space, with no modifier held.
inline bool SnoozedEntryKeyPresses(bool is_return, bool is_space, bool modifier_held) { return !modifier_held && (is_return || is_space); }

// Whether the release of Space clicks the entry: only when the press of it was one that presses (no modifier held). A modifier let go before the key does not turn a refused press into a click on the
// release.
inline bool SnoozedEntrySpaceReleaseClicks(bool press_was_accepted) { return press_was_accepted; }

// Whether a card that has just closed gives the keyboard back to the entry: when the entry had it as the card opened, and the card was closed from the keyboard (Escape, or the entry's key); a
// press elsewhere has put the keyboard where the person clicked.
inline bool SnoozedCardReturnsFocus(bool entry_had_focus, SnoozedCardEvent closed_by) {
  return entry_had_focus && (closed_by == SnoozedCardEvent::kEscape || closed_by == SnoozedCardEvent::kKeyEntry);
}

// What the entry watches while the pointer decides. The window's keys (Escape) and its activation are watched while the card is open and also while the pointer rests on the entry waiting to
// open it, so that Escape or the window leaving the front cancels the opening; the pointer's place is read now and then while a hover card is open or the pointer is on the entry or the card.
inline bool SnoozedCardWatchesKeys(const SnoozedCardState& s) { return s.open || s.over_entry; }
inline bool SnoozedCardWatchesFront(const SnoozedCardState& s) { return s.open || s.over_entry; }
inline bool SnoozedCardPollsPointer(const SnoozedCardState& s) { return (s.open && !s.pinned) || s.over_entry || s.over_card; }

// The arrow to hand a bubble so that the card is under the entry and runs toward the middle of the window: a right arrow (the card runs left) when the entry is in the right half. A bubble
// mirrors the arrow it is given in a right-to-left window, so there the arrow handed over is the other.
inline bool SnoozedCardArrowIsRight(bool entry_in_right_half, bool rtl) { return entry_in_right_half != rtl; }

// "Show in Space": the Space to go to is the pin's own when the action runs (`now_in`: it may have been moved while the menu was open, so the Space the row was made with is not used), and none
// when the pin is gone or in no Space (nothing visible happens).
inline std::optional<std::string> SnoozedShowInSpaceTarget(bool pin_exists, const std::string& now_in) {
  if (!pin_exists || now_in.empty()) return std::nullopt;
  return now_in;
}

// Whether a card that is open may be built again now (the list changed, or a minute passed): not while a row's menu is open, for the menu belongs to the rows that would go.
inline bool SnoozedCardMayRebuild(const SnoozedCardState& s) { return !s.menu_open; }

}  // namespace crescent
