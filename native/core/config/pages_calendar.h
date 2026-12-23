// Copyright 2026 Crescent Authors. MIT License.
// A `calendar` section's source (v0.2 step 7, row 22): the events of an iCalendar file that fall on the days a page shows. Written for hostile input: bounded lines,
// nesting, events, repeats and texts. Design: docs/plans/v0.2/themes-boosts-mods.md, B4.
//
// What is read of a repeat (RRULE): FREQ DAILY, WEEKLY, MONTHLY or YEARLY with INTERVAL, COUNT, UNTIL, WKST, BYDAY, BYMONTHDAY and BYMONTH, with EXDATE and a changed
// occurrence (RECURRENCE-ID). An event that repeats in any other way (another FREQ, another part, RDATE, a change of "this and every later one") is not shown, and is
// counted, rather than shown on days it may not be on. A time with a zone is turned into an instant by the caller (CalendarZone): the core has no zone database. A
// time with no zone is the computer's own.
//
// Pure, C++20, standard library only, no exceptions, no file I/O, no clock.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/pages_schedule.h"  // CivilDate

namespace crescent::config {

inline constexpr size_t kMaxCalendarLine = 16u * 1024;    // of one unfolded line; the rest of it is not read
inline constexpr size_t kMaxCalendarEvents = 5000;        // VEVENTs read
inline constexpr size_t kMaxCalendarShown = 50;           // events a section shows
inline constexpr int kMaxCalendarNesting = 8;             // BEGIN inside BEGIN
inline constexpr size_t kMaxRepeatSteps = 20000;          // candidates of one repeating event
inline constexpr size_t kMaxRepeatStepsAll = 200000;      // of a whole file

struct CivilTime {
  CivilDate date;
  int hour = 0;
  int minute = 0;
  int second = 0;
};

// The instant (seconds since 1970 UTC) at which the wall clock of a zone reads `time`. `zone` is the TZID as written, or empty for the computer's own. None when the
// zone is not known.
using CalendarZone = std::function<std::optional<int64_t>(std::string_view zone, const CivilTime& time)>;

struct CalendarEvent {
  std::string title;
  std::string place;       // LOCATION; may be empty
  bool all_day = false;
  CivilDate first_day;     // all_day: the first day, and the day after the last
  CivilDate end_day;
  int64_t start = 0;       // not all_day: instants
  int64_t end = 0;
  bool operator==(const CalendarEvent&) const = default;
};

struct Calendar {
  bool ok = false;
  std::string problem;
  std::vector<CalendarEvent> events;  // those on the days asked, by their start, all-day ones first; at most kMaxCalendarShown
  size_t more = 0;                    // events past the limit
  size_t not_read = 0;                // events not shown because of how they repeat or a zone that is not known
};

// The events on the `days` days from `today` (a day of the computer's own zone, which `zone("", …)` reads).
// `secret_addresses`: where the file came from, when that is a secret (RepeatsSecretAddress in secrets.h). A title that repeats it is kRepeatsSecretTitle, and a place is left
// out. No other text of the file is given.
inline constexpr char kRepeatsSecretTitle[] = "(not shown: it repeats the calendar's secret address)";
Calendar ReadCalendar(std::string_view bytes, const CivilDate& today, int days, const CalendarZone& zone, const std::vector<std::string>& secret_addresses = {});

}  // namespace crescent::config
