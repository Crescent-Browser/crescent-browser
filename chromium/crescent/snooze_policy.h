// Copyright 2026 Crescent Authors. MIT License.
// Snooze: a pinned tab can sleep until a time and then come back to its
// folder with a "Due" label (docs/implementation-status.md). The rules, pure
// so they are tested without a browser (sidebar_policy_smoke):
// - a tab keeps one number, `until_ms` (milliseconds since the Unix epoch,
//   0 for none). Later than now it is asleep; at or before now it is due;
//   opening it, "Dismiss" or "Wake Now" set it back to 0;
// - the label is the time left: "45m", "5h", "2d";
// - the menu offers four times and a custom one.
#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "base/i18n/case_conversion.h"
#include "base/strings/string_number_conversions.h"
#include "base/time/time.h"

namespace crescent {

inline constexpr int64_t kMsPerMinute = 60 * 1000;
inline constexpr int64_t kMsPerHour = 60 * kMsPerMinute;
inline constexpr int64_t kMsPerDay = 24 * kMsPerHour;
// A year ahead is as far as a snooze goes, and a stored time past year 2100
// is not one.
inline constexpr int64_t kMaxSnoozeMs = 365 * kMsPerDay;
inline constexpr int64_t kMaxStoredSnoozeMs = 4102444800000;
// The hour "Tomorrow" and "Next week" wake at (local time).
inline constexpr int kSnoozeWakeHour = 9;

enum class SnoozeState { kNone, kAsleep, kDue };

inline SnoozeState SnoozeStateAt(int64_t until_ms, int64_t now_ms) {
  if (until_ms <= 0) return SnoozeState::kNone;
  return until_ms > now_ms ? SnoozeState::kAsleep : SnoozeState::kDue;
}

// A stored value that can be trusted: none, or a time after 1970 and before 2100.
inline bool IsValidSnoozeUntil(int64_t until_ms) { return until_ms == 0 || (until_ms > 0 && until_ms < kMaxStoredSnoozeMs); }

// The label on a snoozed tab: minutes under an hour (rounded up, never "0m"),
// then hours, then days, each to the nearest ("3h" right after choosing 3 hours,
// "1h" for 61 minutes). A tab that is due says "Due".
inline std::u16string SnoozeChipText(int64_t until_ms, int64_t now_ms) {
  switch (SnoozeStateAt(until_ms, now_ms)) {
    case SnoozeState::kNone: return {};
    case SnoozeState::kDue: return u"Due";
    case SnoozeState::kAsleep: break;
  }
  const int64_t left = until_ms - now_ms;
  const int64_t minutes = std::max<int64_t>(1, (left + kMsPerMinute - 1) / kMsPerMinute);
  if (minutes < 60) return base::NumberToString16(minutes) + u"m";
  const int64_t hours = (left + kMsPerHour / 2) / kMsPerHour;
  if (hours < 24) return base::NumberToString16(std::max<int64_t>(1, hours)) + u"h";
  return base::NumberToString16(std::max<int64_t>(1, (left + kMsPerDay / 2) / kMsPerDay)) + u"d";
}

// One snoozed tab, for ordering the Snoozed section.
struct SnoozedTab {
  std::string id;
  std::u16string title;
  int64_t until_ms = 0;
};

// Whether `a` wakes before `b`: soonest first; the same minute by title (as a person reads it), then id. (The Snoozed section's order, and the order of the All Snoozed panel,
// crescent/all_snoozed_policy.h.)
inline bool SnoozedBefore(const SnoozedTab& a, const SnoozedTab& b) {
  if (a.until_ms != b.until_ms) return a.until_ms < b.until_ms;
  const std::u16string x = base::i18n::FoldCase(a.title), y = base::i18n::FoldCase(b.title);
  if (x != y) return x < y;
  return a.id < b.id;
}

inline void SortSnoozed(std::vector<SnoozedTab>& tabs) { std::stable_sort(tabs.begin(), tabs.end(), SnoozedBefore); }

enum class SnoozeUnit { kMinutes, kHours, kDays, kWeeks };

// "In 2 hours": the wake time of a custom snooze, or nothing for an amount
// that isn't a whole number from one up to a year.
inline std::optional<int64_t> CustomSnoozeUntil(int64_t now_ms, int64_t amount, SnoozeUnit unit) {
  if (amount < 1) return std::nullopt;
  int64_t unit_ms = kMsPerMinute;
  switch (unit) {
    case SnoozeUnit::kMinutes: unit_ms = kMsPerMinute; break;
    case SnoozeUnit::kHours: unit_ms = kMsPerHour; break;
    case SnoozeUnit::kDays: unit_ms = kMsPerDay; break;
    case SnoozeUnit::kWeeks: unit_ms = 7 * kMsPerDay; break;
  }
  if (amount > kMaxSnoozeMs / unit_ms) return std::nullopt;
  return now_ms + amount * unit_ms;
}

// A menu entry: its words and when it wakes. `weekday`: the time reads with
// the day ("Mon 9:00 am").
struct SnoozePreset {
  std::u16string title;
  int64_t until_ms = 0;
  bool weekday = false;
  bool operator==(const SnoozePreset&) const = default;
};

namespace snooze_internal {
// 9:00 local time on the calendar day `days` after today's.
inline base::Time MorningIn(base::Time now, int days) {
  base::Time::Exploded today;
  now.LocalExplode(&today);
  // From local noon, so an hour of daylight saving never changes the day.
  today.hour = 12;
  today.minute = today.second = today.millisecond = 0;
  base::Time noon;
  if (!base::Time::FromLocalExploded(today, &noon)) noon = now;
  base::Time::Exploded day;
  (noon + base::Days(days)).LocalExplode(&day);
  day.hour = kSnoozeWakeHour;
  day.minute = day.second = day.millisecond = 0;
  base::Time out;
  // 9:00 does not exist on a day the clocks skip it: use noon-9h.
  if (!base::Time::FromLocalExploded(day, &out)) out = noon + base::Days(days) - base::Hours(3);
  return out;
}
}  // namespace snooze_internal

// In 1 hour, in 3 hours, tomorrow 9:00, next week's Monday 9:00 ("next week"
// is at least two days off, so on a Sunday it is not the same as tomorrow).
inline std::vector<SnoozePreset> SnoozePresets(base::Time now) {
  base::Time::Exploded local;
  now.LocalExplode(&local);
  int to_monday = (1 - local.day_of_week + 7) % 7;
  if (to_monday < 2) to_monday += 7;
  return {
      {u"In 1 hour", (now + base::Hours(1)).InMillisecondsSinceUnixEpoch(), false},
      {u"In 3 hours", (now + base::Hours(3)).InMillisecondsSinceUnixEpoch(), false},
      {u"Tomorrow", snooze_internal::MorningIn(now, 1).InMillisecondsSinceUnixEpoch(), false},
      {u"Next week", snooze_internal::MorningIn(now, to_monday).InMillisecondsSinceUnixEpoch(), true},
  };
}

// "Mon": a day of the week as the menus write it (0 is Sunday).
inline std::u16string SnoozeWeekday(int day_of_week) {
  switch (day_of_week) {
    case 0: return u"Sun";
    case 1: return u"Mon";
    case 2: return u"Tue";
    case 3: return u"Wed";
    case 4: return u"Thu";
    case 5: return u"Fri";
    case 6: return u"Sat";
    default: return {};
  }
}

// The chips of the Move to panel ("Remind me"): 1h, 3h, Tomorrow, Next week.
// The same times as the menu, in the same order.
inline std::u16string SnoozeChipName(size_t preset) {
  switch (preset) {
    case 0: return u"1h";
    case 1: return u"3h";
    case 2: return u"Tomorrow";
    case 3: return u"Next week";
    default: return {};
  }
}

}  // namespace crescent
