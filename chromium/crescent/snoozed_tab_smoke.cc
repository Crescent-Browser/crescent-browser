// Copyright 2026 Crescent Authors. MIT License.
// The Snoozed entry of the tab strip and its card (crescent/snoozed_tab_policy.h): when the entry exists, its count and the words a screen reader hears, that its list is the All Snoozed
// panel's (same rows, same order), and when the card opens and closes. Synthetic pins only; nothing here reads the clock. Each rule has its own check with a message that names it, so that a
// rule broken on purpose (the policy edited, the smoke built and run again) is seen failing by that message.
#include <array>
#include <cstdint>
#include <iostream>
#include <optional>
#include <set>
#include <utility>
#include <string>
#include <vector>

#include "base/i18n/icu_util.h"
#include "base/strings/utf_string_conversions.h"
#include "crescent/all_snoozed_policy.h"
#include "crescent/snoozed_tab_policy.h"

namespace {

int g_checks = 0;
int g_failures = 0;
int64_t g_sequences = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  std::cout << "FAIL " << what << std::endl;
}

using crescent::AllSnoozedPin;
using crescent::SnoozedCardEvent;
using crescent::SnoozedCardState;
using crescent::SnoozedTabWindow;
using crescent::kMsPerDay;
using crescent::kMsPerHour;
using crescent::kMsPerMinute;

constexpr int64_t kNow = 1'800'000'000'000;  // an arbitrary instant

AllSnoozedPin Pin(std::string profile, std::string id, std::u16string title, int64_t until_ms, std::u16string space, std::vector<std::u16string> folders = {}) {
  AllSnoozedPin pin;
  pin.profile = profile;
  pin.profile_name = base::UTF8ToUTF16(profile);
  pin.id = std::move(id);
  pin.title = std::move(title);
  pin.until_ms = until_ms;
  pin.space = std::move(space);
  pin.folders = std::move(folders);
  return pin;
}

const SnoozedTabWindow kTop{.normal = true, .off_the_record = false, .has_spaces = true, .tabs_on_top = true};

std::string Order(const std::vector<AllSnoozedPin>& pins, const std::vector<crescent::AllSnoozedRow>& rows) {
  std::string out;
  for (const auto& row : rows) out += (out.empty() ? "" : ",") + pins[row.pin].id;
  return out;
}

void Availability() {
  Check(crescent::SnoozedTabAvailable(kTop), "a normal, non-private window with Spaces and tabs on top can have the entry");
  SnoozedTabWindow w = kTop;
  w.tabs_on_top = false;
  Check(!crescent::SnoozedTabAvailable(w), "with vertical tabs the sidebar's panel is used: no entry");
  w = kTop;
  w.off_the_record = true;
  Check(!crescent::SnoozedTabAvailable(w), "a private window has no entry");
  w = kTop;
  w.has_spaces = false;
  Check(!crescent::SnoozedTabAvailable(w), "a window without Spaces has no entry");
  w = kTop;
  w.normal = false;
  Check(!crescent::SnoozedTabAvailable(w), "a popup or app window has no entry");
}

// What the strip's gatherer hands over: a stamp of each pin (the Profile, the identity, the wake time).
std::vector<crescent::SnoozedPinStamp> Stamps(const std::vector<AllSnoozedPin>& pins) {
  std::vector<crescent::SnoozedPinStamp> out;
  for (const auto& pin : pins) out.push_back({pin.profile, pin.id, pin.until_ms});
  return out;
}
crescent::SnoozedTabSummary Summary(const SnoozedTabWindow& window, const std::vector<AllSnoozedPin>& pins, int64_t now) {
  return crescent::SnoozedTabSummaryFor(window, Stamps(pins), now);
}

void Shown() {
  std::vector<AllSnoozedPin> pins = {
      Pin("p", "awake", u"Awake", 0, u"Home"),
      Pin("p", "due", u"Due", kNow - kMsPerMinute, u"Home"),
  };
  auto summary = Summary(kTop, pins, kNow);
  Check(!summary.shown && summary.count == 0, "nothing asleep (awake and due pins only): the entry is absent, with no empty state");
  Check(!Summary(kTop, {}, kNow).shown, "no pins at all: absent");
  pins.push_back(Pin("p", "asleep", u"Asleep", kNow + kMsPerHour, u"Home"));
  summary = Summary(kTop, pins, kNow);
  Check(summary.shown && summary.count == 1, "one pin asleep: the entry is shown");
  Check(!Summary(kTop, pins, kNow + 2 * kMsPerHour).shown, "the pin comes due: the entry goes away");
  SnoozedTabWindow vertical = kTop;
  vertical.tabs_on_top = false;
  Check(!Summary(vertical, pins, kNow).shown, "vertical tabs: not shown though a pin sleeps");
  SnoozedTabWindow priv = kTop;
  priv.off_the_record = true;
  Check(!Summary(priv, pins, kNow).shown, "a private window: not shown though a pin sleeps");
  pins[2].until_ms = 0;
  Check(!Summary(kTop, pins, kNow).shown, "Wake Now: the entry goes away at once");
}

void CountAndWords() {
  std::vector<AllSnoozedPin> pins = {
      Pin("p", "a", u"A", kNow + kMsPerHour, u"Home"),
      // The same pin in a second window of the same Profile: one.
      Pin("p", "a", u"A", kNow + 2 * kMsPerHour, u"Home"),
      Pin("p", "b", u"B", kNow + kMsPerDay, u"Work"),
      Pin("q", "a", u"A", kNow + 3 * kMsPerHour, u"Home"),
  };
  auto summary = Summary(kTop, pins, kNow);
  Check(summary.count == 3, "the count is the rows of the list: a pin held by two windows of one Profile is one, another Profile's own");
  Check(crescent::SnoozedTabBadge(summary.count) == u"3", "the badge shows the count");
  Check(summary.soonest == u"1h", "the first wake is the soonest copy of the soonest pin, in the rows' words");
  Check(crescent::SnoozedTabName(summary.count, summary.soonest) == u"Snoozed, 3 pages sleeping, first wakes in 1 hour", "the entry is named 'Snoozed, 3 pages sleeping, first wakes in 1 hour'");
  pins.resize(1);
  summary = Summary(kTop, pins, kNow);
  Check(crescent::SnoozedTabName(summary.count, summary.soonest) == u"Snoozed, 1 page sleeping, wakes in 1 hour", "one page: 'Snoozed, 1 page sleeping, wakes in 1 hour', singular, and not 'first'");
  Check(crescent::SnoozedTabBadge(summary.count) == u"1", "one: badge 1");
  Check(crescent::SnoozedTabBadge(9) == u"9" && crescent::SnoozedTabBadge(10) == u"10" && crescent::SnoozedTabBadge(99) == u"99", "badges 9, 10 and 99 are the number");
  Check(crescent::SnoozedTabBadge(100) == u"99+" && crescent::SnoozedTabBadge(1000) == u"99+", "badges past 99 say 99+");
  Check(crescent::SnoozedTabName(120, u"5d") == u"Snoozed, 120 pages sleeping, first wakes in 5 days", "a screen reader hears the real count, not 99+");
  Check(crescent::SnoozedTabName(2, u"") == u"Snoozed, 2 pages sleeping", "no time to say: no tail");
  for (const std::u16string& text : {crescent::SnoozedTabName(3, u"57m"), crescent::SnoozedTabName(1, u"2d"), crescent::SnoozedTabBadgeText(3, u"57m", crescent::SnoozedTabForm::kFull)})
    Check(text.find(u"Mac") == std::u16string::npos, "the words never say Mac");
}

void Spoken() {
  Check(crescent::SnoozedSpokenTime(u"57m") == u"57 minutes" && crescent::SnoozedSpokenTime(u"1m") == u"1 minute", "minutes are spelled out, singular for one");
  Check(crescent::SnoozedSpokenTime(u"2h") == u"2 hours" && crescent::SnoozedSpokenTime(u"1h") == u"1 hour", "hours are spelled out, singular for one");
  Check(crescent::SnoozedSpokenTime(u"5d") == u"5 days" && crescent::SnoozedSpokenTime(u"1d") == u"1 day", "days are spelled out, singular for one");
  Check(crescent::SnoozedSpokenTime(u"11m") == u"11 minutes" && crescent::SnoozedSpokenTime(u"21h") == u"21 hours", "one is not 'ends in 1': 11 and 21 are plural");
  Check(crescent::SnoozedSpokenTime(u"Due") == u"Due" && crescent::SnoozedSpokenTime(u"") == u"" && crescent::SnoozedSpokenTime(u"m") == u"m", "what is not a number and a unit is left as it is");
}

void Forms() {
  using F = crescent::SnoozedTabForm;
  Check(crescent::SnoozedTabBadgeText(4, u"57m", F::kFull) == u"4 · 57m", "the entry says '4 · 57m': the count and when the first wakes");
  Check(crescent::SnoozedTabBadgeText(4, u"57m", F::kNoTime) == u"4" && crescent::SnoozedTabBadgeText(4, u"57m", F::kCountOnly) == u"4", "without the time it says the count");
  Check(crescent::SnoozedTabBadgeText(120, u"1d", F::kFull) == u"99+ · 1d", "past 99 it says 99+ and the time");
  Check(crescent::SnoozedTabBadgeText(4, u"", F::kFull) == u"4", "no time to say: the count alone");
  Check(crescent::SnoozedTabShowsTitle(F::kFull) && crescent::SnoozedTabShowsTitle(F::kNoTime) && !crescent::SnoozedTabShowsTitle(F::kCountOnly), "the title goes last: only the icon and the count remain");
  Check(crescent::SnoozedTabFormFor(200, 140, 100) == F::kFull && crescent::SnoozedTabFormFor(140, 140, 100) == F::kFull, "room for everything: the full form");
  Check(crescent::SnoozedTabFormFor(139, 140, 100) == F::kNoTime && crescent::SnoozedTabFormFor(100, 140, 100) == F::kNoTime, "a little less room: the time goes first");
  Check(crescent::SnoozedTabFormFor(99, 140, 100) == F::kCountOnly && crescent::SnoozedTabFormFor(0, 140, 100) == F::kCountOnly, "less still: the title goes too, the icon and the count stay");
}

void ListIsThePanels() {
  // The strip's count and first wake are the list's: over many sets of pins, with copies held by two windows and pins of two Profiles, and not asleep.
  uint64_t seed = 12345;
  const auto next = [&seed](uint64_t n) {
    seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
    return (seed >> 33) % n;
  };
  int compared = 0;
  bool same = true;
  for (int round = 0; round < 300 && same; ++round) {
    std::vector<AllSnoozedPin> pins;
    const size_t n = next(40);
    for (size_t i = 0; i < n; ++i) {
      const int64_t offset = static_cast<int64_t>(next(6)) - 1;  // -1: due, 0: awake (until 0) handled below
      AllSnoozedPin pin = Pin(next(2) ? "work" : "home", "id" + std::to_string(next(12)), u"T" + base::UTF8ToUTF16(std::to_string(next(9))), kNow + offset * 7 * kMsPerMinute * static_cast<int64_t>(1 + next(300)), u"S");
      if (next(7) == 0) pin.until_ms = 0;
      pins.push_back(pin);
    }
    const auto rows = crescent::AllSnoozedRows(pins, kNow, 2);
    const auto summary = Summary(kTop, pins, kNow);
    same = summary.count == rows.size() && summary.shown == !rows.empty() && (rows.empty() || summary.soonest == rows.front().left);
    ++compared;
  }
  Check(same, "over " + std::to_string(compared) + " sets of pins, the strip's count and first wake are the list's rows' count and first row's time");
  // A long list: the count is still the rows'.
  std::vector<AllSnoozedPin> many;
  for (int i = 0; i < 6000; ++i) many.push_back(Pin(i % 3 ? "work" : "home", "id" + std::to_string(i % 2500), u"T", kNow + (1 + i % 900) * kMsPerMinute, u"S"));
  Check(Summary(kTop, many, kNow).count == crescent::AllSnoozedRows(many, kNow, 2).size(), "a long list (6,000 copies of 2,500 pins in two Profiles): the count is the rows'");
  // Soonest first, a tie by title without case then id, across Spaces and folders; with two Profiles each row names its Profile.
  std::vector<AllSnoozedPin> pins = {
      Pin("work", "t1", u"Tax form", kNow + kMsPerDay, u"Home", {u"Admin"}),
      Pin("work", "t2", u"gym plan", kNow + kMsPerDay, u"Work"),
      Pin("home", "t3", u"Recipe", kNow + 45 * kMsPerMinute, u"Personal", {u"Trips", u"2027"}),
      Pin("home", "t4", u"Budget", kNow + 5 * kMsPerDay, u"Travel"),
      Pin("work", "t5", u"Mortgage", kNow + 5 * kMsPerHour, u"Home"),
  };
  const auto panel = crescent::AllSnoozedRows(pins, kNow, 2);
  Check(Order(pins, panel) == "t3,t5,t2,t1,t4", "the list is soonest first, a tie by title without case (the card shows these rows)");
  const auto summary = Summary(kTop, pins, kNow);
  Check(summary.count == 5 && summary.soonest == panel.front().left && summary.soonest == u"45m", "the entry says 5 and 45m: the first row's own time");
  Check(panel[0].left == u"45m" && panel[0].place == u"home · Personal › Trips › 2027", "a row says its time left and 'Profile · Space › Folder'");
}


// The counter takes the pins one at a time and keeps only the identities of those that sleep: it must give what the earlier way gave (a list of the pins, then a set of pairs), and what the
// list's rows give.
void CounterIsTheEarlierPass() {
  uint64_t seed = 7;
  const auto next = [&seed](uint64_t n) {
    seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
    return (seed >> 33) % n;
  };
  const std::vector<std::string> profiles = {"", "1", "11", "a", "a:", "work"};
  const std::vector<std::string> ids = {"", "1", ":", "1:", "a", "a:1", "1a", "x"};
  bool same = true, fed_same = true;
  int sets = 0, empty_sets = 0;
  for (int round = 0; round < 2000 && same && fed_same; ++round) {
    std::vector<AllSnoozedPin> pins;
    const size_t n = next(30);
    for (size_t i = 0; i < n; ++i) {
      AllSnoozedPin pin = Pin(profiles[next(profiles.size())], ids[next(ids.size())], u"T", kNow + (static_cast<int64_t>(next(6)) - 1) * 9 * kMsPerMinute, u"S");
      if (next(8) == 0) pin.until_ms = 0;
      pins.push_back(std::move(pin));
    }
    // The earlier way.
    std::set<std::pair<std::string, std::string>> seen;
    int64_t soonest = 0;
    for (const auto& pin : pins) {
      if (crescent::SnoozeStateAt(pin.until_ms, kNow) != crescent::SnoozeState::kAsleep) continue;
      seen.emplace(pin.profile, pin.id);
      if (soonest == 0 || pin.until_ms < soonest) soonest = pin.until_ms;
    }
    const auto summary = Summary(kTop, pins, kNow);
    same = summary.count == seen.size() && summary.soonest_ms == soonest && summary.shown == !seen.empty();
    // The counter fed pin by pin, as the view does, is the same as the list handed over.
    crescent::SnoozedTabCounter counter(kNow);
    for (const auto& pin : pins) counter.Add(pin.profile, pin.id, pin.until_ms);
    const auto fed = counter.Summary(kTop);
    fed_same = fed_same && fed.count == summary.count && fed.soonest == summary.soonest && fed.shown == summary.shown;
    ++sets;
    if (seen.empty()) ++empty_sets;
  }
  Check(same, "over " + std::to_string(sets) + " sets of pins (" + std::to_string(empty_sets) + " with none asleep), the counter's count and first wake are the earlier pass's (a set of pairs)");
  Check(fed_same, "the counter fed one pin at a time says what the list handed over says");
  crescent::SnoozedTabCounter vertical_counter(kNow);
  vertical_counter.Add("p", "a", kNow + kMsPerHour);
  SnoozedTabWindow vertical = kTop;
  vertical.tabs_on_top = false;
  Check(!vertical_counter.Summary(vertical).shown && vertical_counter.Summary(kTop).shown && vertical_counter.Summary(kTop).count == 1, "the counter says nothing for a window that may not have the entry");
  crescent::SnoozedTabCounter due(kNow);
  due.Add("p", "a", kNow - kMsPerMinute);
  due.Add("p", "b", 0);
  Check(!due.Summary(kTop).shown && due.Summary(kTop).count == 0 && due.Summary(kTop).soonest_ms == 0, "a counter that was given only pins that are due or awake counts none");
}

// An entry that was made goes on watching only while its window may still have one, in any layout; a window that stops qualifying is shut down.
void StaysArmed() {
  SnoozedTabWindow w = kTop;
  Check(crescent::SnoozedTabStaysArmed(w), "an entry in a window that may have it goes on watching");
  w.tabs_on_top = false;
  Check(crescent::SnoozedTabStaysArmed(w), "with vertical tabs the entry only hides: it goes on watching, and looks again when the strip is back");
  w = kTop;
  w.has_spaces = false;
  Check(!crescent::SnoozedTabStaysArmed(w), "a window whose Profile has lost its writable Spaces registry is shut down");
  w = kTop;
  w.off_the_record = true;
  Check(!crescent::SnoozedTabStaysArmed(w), "a private window has none to keep");
  w = kTop;
  w.normal = false;
  Check(!crescent::SnoozedTabStaysArmed(w), "a window that is no normal window has none to keep");
  // The same rule made the entry (Availability), apart from the layout: for every window the entry may be made in, it stays armed.
  bool agrees = true;
  for (int bits = 0; bits < 16; ++bits) {
    const SnoozedTabWindow window{.normal = (bits & 1) != 0, .off_the_record = (bits & 2) != 0, .has_spaces = (bits & 4) != 0, .tabs_on_top = (bits & 8) != 0};
    if (crescent::SnoozedTabAvailable(window) && !crescent::SnoozedTabStaysArmed(window)) agrees = false;
    if (crescent::SnoozedTabStaysArmed(window) != (window.normal && !window.off_the_record && window.has_spaces)) agrees = false;
  }
  Check(agrees, "whether it stays armed is whether its window may have one, the layout aside, for each of the 16 kinds of window");
}

// ------------------------------------------------------------------ the card --

// A pointer and clock model: replays events at times, ticking as the view's timer would.
struct Run {
  SnoozedCardState s;
  int64_t now = 0;
  void At(int64_t t, SnoozedCardEvent e) {
    Tick(t);
    s = crescent::SnoozedCardStep(s, e, t);
    now = t;
  }
  void Tick(int64_t t) {
    s = crescent::SnoozedCardTick(s, t);
    now = t;
  }
};

using E = SnoozedCardEvent;

void CardHover() {
  Run r;
  r.At(1000, E::kEnterEntry);
  r.Tick(1000 + crescent::kSnoozedCardOpenDelayMs - 1);
  Check(!r.s.open, "the card does not open before the pointer has rested on the entry for the hover delay");
  r.Tick(1000 + crescent::kSnoozedCardOpenDelayMs);
  Check(r.s.open && !r.s.pinned, "the card opens after the hover delay, and is not kept");
  // A pointer that leaves before the delay opens nothing.
  Run q;
  q.At(0, E::kEnterEntry);
  q.At(200, E::kLeaveEntry);
  q.Tick(2000);
  Check(!q.s.open, "a pointer that passes over the entry opens no card");
  // Entry to card: crossing the gap does not close it.
  r.At(2000, E::kLeaveEntry);
  r.Tick(2000 + crescent::kSnoozedCardCloseGraceMs - 1);
  Check(r.s.open, "a hover-opened card stays for the grace after the pointer left both entry and card");
  r.At(2000 + 100, E::kEnterCard);
  r.Tick(9000);
  Check(r.s.open, "the pointer on the card keeps it open");
  r.At(9000, E::kLeaveCard);
  r.Tick(9000 + crescent::kSnoozedCardCloseGraceMs - 1);
  Check(r.s.open, "after leaving the card, still open within the grace");
  r.Tick(9000 + crescent::kSnoozedCardCloseGraceMs);
  Check(!r.s.open, "a hover-opened card closes once the pointer has been off both entry and card for the grace");
  // Back onto the entry within the grace cancels the closing.
  Run b;
  b.At(0, E::kEnterEntry);
  b.Tick(400);
  b.At(500, E::kLeaveEntry);
  b.At(700, E::kEnterEntry);
  b.Tick(5000);
  Check(b.s.open, "the pointer back on the entry within the grace keeps the card");
}

void CardPinned() {
  // A press opens at once and keeps it.
  Run r;
  r.At(100, E::kEnterEntry);
  r.At(150, E::kPressEntry);
  Check(r.s.open && r.s.pinned, "a press on the entry opens the card at once, kept");
  r.At(200, E::kLeaveEntry);
  r.Tick(60000);
  Check(r.s.open, "a kept card stays open however long the pointer is away");
  r.At(61000, E::kPressEntry);
  Check(!r.s.open && !r.s.pinned, "pressing the entry again closes a kept card");
  // A hover-opened card that is pressed is kept; pressed again it closes.
  Run h;
  h.At(0, E::kEnterEntry);
  h.Tick(400);
  h.At(450, E::kPressEntry);
  Check(h.s.open && h.s.pinned, "a press on a card opened by hovering keeps it");
  h.At(500, E::kLeaveEntry);
  h.Tick(5000);
  Check(h.s.open, "... and it stays after the pointer leaves");
  // The keyboard.
  Run k;
  k.At(0, E::kKeyEntry);
  Check(k.s.open && k.s.pinned, "Return or Space on the focused entry opens the card, kept (no pointer needed)");
  k.At(10, E::kKeyEntry);
  Check(!k.s.open, "Return or Space again closes it");
  // The command.
  Run c;
  c.At(0, E::kShowPinned);
  Check(c.s.open && c.s.pinned, "the command View All Snoozed opens the card, kept");
  c.At(1, E::kShowPinned);
  Check(c.s.open && c.s.pinned, "... running it again leaves it open");
}

void CardCloses() {
  const std::vector<std::pair<SnoozedCardEvent, std::string>> ways = {{E::kEscape, "Escape"},
                                                                      {E::kRowAction, "a row action"},
                                                                      {E::kWindowDeactivated, "the window losing its place in front"},
                                                                      {E::kOutsidePress, "a press outside"},
                                                                      {E::kEntryHidden, "the entry going away"}};
  for (const auto& [way, name] : ways) {
    for (const bool kept : {false, true}) {
      Run r;
      r.At(0, E::kEnterEntry);
      r.At(10, E::kEnterCard);  // as a pointer on the card
      if (kept) r.At(20, E::kPressEntry);
      else r.Tick(400);
      if (!r.s.open) {
        Check(false, "setup: the card is open");
        continue;
      }
      r.At(500, way);
      Check(!r.s.open && !r.s.pinned, name + " closes the card, " + (kept ? "kept" : "opened by hovering"));
    }
  }
  // Escape or a row action with the pointer still on the entry: not again until it has left and come back.
  for (const SnoozedCardEvent e : {E::kEscape, E::kRowAction}) {
    Run r;
    r.At(0, E::kEnterEntry);
    r.Tick(400);
    r.At(500, e);
    r.Tick(5000);
    Check(!r.s.open, "after Escape or a row action, the pointer resting on the entry does not open the card again");
    r.At(5100, E::kLeaveEntry);
    r.At(5200, E::kEnterEntry);
    r.Tick(5200 + crescent::kSnoozedCardOpenDelayMs);
    Check(r.s.open, "... but it opens again once the pointer has left and come back");
  }
  // Escape before the card has opened cancels the opening.
  Run e;
  e.At(0, E::kEnterEntry);
  e.At(100, E::kEscape);
  e.Tick(5000);
  Check(!e.s.open, "Escape while the pointer rests on the entry, before the card has opened, cancels the opening");
  // A press outside a hover-opened card (the pointer is outside anyway).
  Run r;
  r.At(0, E::kEnterEntry);
  r.Tick(400);
  r.At(500, E::kLeaveEntry);
  r.At(600, E::kOutsidePress);
  Check(!r.s.open, "a press outside closes at once, before the grace is over");
  // Deactivation also forgets where the pointer was.
  Run d;
  d.At(0, E::kEnterEntry);
  d.At(10, E::kPressEntry);
  d.At(20, E::kWindowDeactivated);
  d.Tick(10000);
  Check(!d.s.open && !d.s.over_entry, "after the window is deactivated the card is closed and the pointer's place unknown (no reopening)");
}

void CardMenu() {
  Run r;
  r.At(0, E::kEnterEntry);
  r.Tick(400);
  r.At(500, E::kEnterCard);
  r.At(600, E::kMenuOpened);
  r.At(620, E::kLeaveEntry);  // the pointer went from the entry to the card, then to the menu
  r.At(650, E::kLeaveCard);   // a menu takes the pointer off the card
  r.Tick(650 + 10 * crescent::kSnoozedCardCloseGraceMs);
  Check(r.s.open, "a row's menu open: the card does not close under it");
  Check(!crescent::SnoozedCardMayRebuild(r.s), "a row's menu open: the card is not built again");
  Check(crescent::SnoozedCardNextTickMs(r.s, 650 + 10 * crescent::kSnoozedCardCloseGraceMs) == -1, "a row's menu open: no timer is waiting");
  r.At(10000, E::kMenuClosed);
  r.Tick(10000 + crescent::kSnoozedCardCloseGraceMs - 1);
  Check(r.s.open, "the menu closed with the pointer away: the grace starts then");
  r.Tick(10000 + crescent::kSnoozedCardCloseGraceMs);
  Check(!r.s.open, "... and the card closes when it is over");
  Check(crescent::SnoozedCardMayRebuild(r.s), "no menu: the card may be built again");
  // A menu closed with the pointer back on the card leaves it open.
  Run s;
  s.At(0, E::kEnterEntry);
  s.Tick(400);
  s.At(500, E::kEnterCard);
  s.At(600, E::kMenuOpened);
  s.At(700, E::kMenuClosed);
  s.Tick(99999);
  Check(s.s.open, "a menu closed with the pointer on the card: it stays");
  // A menu that opens on a card that is not open is nothing.
  Run n;
  n.At(0, E::kMenuOpened);
  Check(!n.s.menu_open, "a menu cannot be open on a card that is not");
}

void CardTimer() {
  Run r;
  Check(crescent::SnoozedCardNextTickMs(r.s, 0) == -1, "nothing happening: no timer");
  r.At(1000, E::kEnterEntry);
  Check(crescent::SnoozedCardNextTickMs(r.s, 1000) == crescent::kSnoozedCardOpenDelayMs, "the pointer on the entry: a tick when the delay ends");
  Check(crescent::SnoozedCardNextTickMs(r.s, 1100) == crescent::kSnoozedCardOpenDelayMs - 100, "... counted from the pointer's arrival");
  r.Tick(1400);
  Check(crescent::SnoozedCardNextTickMs(r.s, 1400) == -1, "an open card under the pointer: no timer");
  r.At(2000, E::kLeaveEntry);
  Check(crescent::SnoozedCardNextTickMs(r.s, 2000) == crescent::kSnoozedCardCloseGraceMs, "the pointer away from an open card: a tick when the grace ends");
  r.At(2100, E::kPressEntry);
  Check(crescent::SnoozedCardNextTickMs(r.s, 2100) == -1, "a kept card: no timer");
}

void SurfaceKeysAndFocus() {
  SnoozedTabWindow w = kTop;
  Check(crescent::SnoozedSurfaceFor(w) == crescent::SnoozedSurface::kCard, "the command opens the strip's card where the strip is on screen");
  w.tabs_on_top = false;
  Check(crescent::SnoozedSurfaceFor(w) == crescent::SnoozedSurface::kPanel, "with vertical tabs (the strip not on screen) the command opens the sidebar's panel");
  w = kTop;
  w.off_the_record = true;
  Check(crescent::SnoozedSurfaceFor(w) == crescent::SnoozedSurface::kPanel, "a window that may not have the entry (private) is not given its card, whatever its strip");
  w = kTop;
  w.has_spaces = false;
  Check(crescent::SnoozedSurfaceFor(w) == crescent::SnoozedSurface::kPanel, "... nor one with no Spaces");
  Check(crescent::SnoozedEntryKeyPresses(true, false, false), "Return presses the entry");
  Check(crescent::SnoozedEntryKeyPresses(false, true, false), "Space presses the entry");
  Check(!crescent::SnoozedEntryKeyPresses(false, false, false), "another key does not press the entry");
  Check(!crescent::SnoozedEntryKeyPresses(true, false, true) && !crescent::SnoozedEntryKeyPresses(false, true, true), "Return or Space with a modifier held (cmd, ctrl, option, shift) does not press the entry");
  // Space is pressed and then released: a press that was refused (a modifier held) is not clicked on its release, even when the modifier is let go first.
  bool press_accepted = crescent::SnoozedEntryKeyPresses(false, true, /*modifier_held=*/true);
  Check(!crescent::SnoozedEntrySpaceReleaseClicks(press_accepted), "Space pressed with a modifier and released after the modifier: not a click");
  press_accepted = crescent::SnoozedEntryKeyPresses(false, true, /*modifier_held=*/false);
  Check(crescent::SnoozedEntrySpaceReleaseClicks(press_accepted), "Space pressed and released with no modifier: a click");
  Check(crescent::SnoozedCardReturnsFocus(true, E::kEscape) && crescent::SnoozedCardReturnsFocus(true, E::kKeyEntry), "a card closed from the keyboard gives the keyboard back to the entry");
  Check(!crescent::SnoozedCardReturnsFocus(false, E::kEscape), "... only if the entry had it when the card opened");
  Check(!crescent::SnoozedCardReturnsFocus(true, E::kOutsidePress) && !crescent::SnoozedCardReturnsFocus(true, E::kRowAction) && !crescent::SnoozedCardReturnsFocus(true, E::kWindowDeactivated),
        "a press elsewhere, a row action or the window leaving the front leaves the keyboard where it is");
}

void Watching() {
  SnoozedCardState idle;
  Check(!crescent::SnoozedCardWatchesKeys(idle) && !crescent::SnoozedCardWatchesFront(idle) && !crescent::SnoozedCardPollsPointer(idle), "nothing happening: nothing is watched");
  SnoozedCardState resting = crescent::SnoozedCardStep(idle, E::kEnterEntry, 0);
  Check(crescent::SnoozedCardWatchesKeys(resting) && crescent::SnoozedCardWatchesFront(resting) && crescent::SnoozedCardPollsPointer(resting),
        "the pointer resting on the entry (the card not yet open): the keys, the window's activation and the pointer are watched");
  // What the view does with them is these steps: Escape and the window leaving the front cancel the opening.
  Run r;
  r.At(0, E::kEnterEntry);
  r.At(100, E::kEscape);
  r.Tick(5000);
  Check(!r.s.open, "Escape during the hover delay cancels the opening (the key is watched then)");
  Run d;
  d.At(0, E::kEnterEntry);
  d.At(100, E::kWindowDeactivated);
  d.Tick(5000);
  Check(!d.s.open && !crescent::SnoozedCardPollsPointer(d.s) && crescent::SnoozedCardNextTickMs(d.s, 5000) == -1, "the window leaving the front during the hover delay cancels the opening and the pending timer");
  SnoozedCardState kept = crescent::SnoozedCardStep(idle, E::kShowPinned, 0);
  Check(crescent::SnoozedCardWatchesKeys(kept) && crescent::SnoozedCardWatchesFront(kept) && !crescent::SnoozedCardPollsPointer(kept), "a kept card: keys and activation watched, the pointer not");
  SnoozedCardState hover = crescent::SnoozedCardTick(resting, crescent::kSnoozedCardOpenDelayMs);
  Check(hover.open && crescent::SnoozedCardPollsPointer(hover), "a hover card: the pointer is read now and then");
}

void ArrowAndShowInSpace() {
  Check(crescent::SnoozedCardArrowIsRight(true, false) && !crescent::SnoozedCardArrowIsRight(false, false), "an entry in the right half gets the right arrow (the card runs left), one in the left half the left arrow");
  Check(!crescent::SnoozedCardArrowIsRight(true, true) && crescent::SnoozedCardArrowIsRight(false, true), "in a right-to-left window the arrow handed over is the other (a bubble mirrors it there)");
  // The row is made while the pin is in Work; the menu is open; the pin is moved to Home; "Show in Space" runs: the Space is looked up when it runs.
  struct PinNow {
    bool exists;
    std::string space;
  };
  PinNow pin{true, "work"};
  const std::string made_in = pin.space;
  pin.space = "home";
  Check(crescent::SnoozedShowInSpaceTarget(pin.exists, pin.space) == std::optional<std::string>("home") && made_in == "work", "Show in Space goes to the Space the pin is in now (Home), not the one it was in when the row was made (Work)");
  pin.space = "work";
  Check(crescent::SnoozedShowInSpaceTarget(pin.exists, pin.space) == std::optional<std::string>("work"), "... the same one when it has not moved");
  pin.exists = false;
  Check(!crescent::SnoozedShowInSpaceTarget(pin.exists, pin.space).has_value(), "a pin that is gone: nothing is done (no Space, nothing visible)");
  Check(!crescent::SnoozedShowInSpaceTarget(true, "").has_value(), "a pin in no Space: nothing is done");
}

// Every order of up to six events, with time passing between them (a tick after each, 100 ms apart): what must hold whatever happened.
void CardAlways() {
  const std::array<SnoozedCardEvent, 14> events = {E::kEnterEntry, E::kLeaveEntry, E::kEnterCard, E::kLeaveCard, E::kPressEntry, E::kKeyEntry, E::kShowPinned,
                                     E::kEscape, E::kRowAction, E::kMenuOpened, E::kMenuClosed, E::kWindowDeactivated, E::kOutsidePress, E::kEntryHidden};
  constexpr int kEvents = 14;
  constexpr int kLength = 5;
  int64_t sequences = 1;
  for (int i = 0; i < kLength; ++i) sequences *= kEvents;
  int bad = 0;
  std::string first;
  for (int64_t n = 0; n < sequences && bad < 5; ++n) {
    SnoozedCardState s;
    int64_t t = 0;
    int64_t code = n;
    std::string trail;
    for (int i = 0; i < kLength; ++i) {
      const SnoozedCardEvent e = events.at(static_cast<size_t>(code % kEvents));
      code /= kEvents;
      t += 100;
      // Only what can happen: a card that is not open has no pointer on it and no row to act on.
      if ((e == E::kEnterCard || e == E::kLeaveCard || e == E::kRowAction) && !s.open) continue;
      if (e == E::kOutsidePress && crescent::SnoozedCardPointerIn(s)) continue;  // a press outside is not on the entry or the card
      s = crescent::SnoozedCardStep(s, e, t);
      s = crescent::SnoozedCardTick(s, t + 50);
      trail += std::to_string(static_cast<int>(e)) + ",";
      const bool hidden = e == E::kEntryHidden || e == E::kWindowDeactivated;
      std::string broken;
      if (s.pinned && !s.open) broken = "a kept card is open";
      else if (s.menu_open && !s.open) broken = "a menu is open only on an open card";
      else if (s.dismissed && s.open) broken = "a dismissed card is not open";
      else if (hidden && (s.open || s.pinned || s.menu_open)) broken = "the entry going away or the window losing its place leaves nothing open";
      else if ((e == E::kEscape || e == E::kRowAction || e == E::kOutsidePress) && s.open) broken = "Escape, a row action and a press outside leave nothing open";
      else {
        // Given time: a card nothing keeps closes, and the pointer resting on the entry opens it (unless it was dismissed).
        const SnoozedCardState later = crescent::SnoozedCardTick(s, t + 100000);
        if (later.open && !later.pinned && !later.menu_open && !crescent::SnoozedCardPointerIn(later)) broken = "a card that nothing keeps closes in time";
        else if (!later.open && !later.dismissed && later.over_entry) broken = "the pointer resting on the entry opens the card in time";
      }
      if (!broken.empty()) {
        ++bad;
        if (first.empty()) first = broken + " after " + trail;
        break;
      }
    }
  }
  Check(bad == 0, "whatever the order of events: " + first);
  Check(sequences == 537824, "the sequences run: 14^5");
  g_sequences = sequences;
}

}  // namespace

int main() {
  Availability();
  Shown();
  CountAndWords();
  Spoken();
  Forms();
  ListIsThePanels();
  CounterIsTheEarlierPass();
  StaysArmed();
  CardHover();
  CardPinned();
  CardCloses();
  CardMenu();
  CardTimer();
  SurfaceKeysAndFocus();
  Watching();
  ArrowAndShowInSpace();
  CardAlways();
  std::cout << "snoozed tab smoke: " << g_checks << " checks, " << g_sequences << " event orders, " << g_failures << " failures" << std::endl;
  if (g_failures == 0) std::cout << "SNOOZED_TAB_PASS" << std::endl;
  return g_failures == 0 ? 0 : 1;
}
