// Copyright 2026 Crescent Authors. MIT License.
// How long the Archive keeps a closed tab (issue #345, owner decision 2026-12-10): 60 days, like Arc. Pure, with no
// Chromium types, so that archive_expiry_smoke checks it without a browser.
//
// What the rule touches: the entries of the closed-tab history behind the Archive (sessions::tab_restore, which
// Recently Closed in the History menu shares) and the pages an import brought to the Archive (archive_export.h). It
// never touches a pin, a Favorite, an open tab, the browser's History of visited pages, or a snapshot file (that is
// snapshot_cleanup_policy.h, which waits 30 more days).
//
// Each computer's Archive is its own: nothing here is sent anywhere, and nothing is read from another computer.
#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace crescent {

inline constexpr int64_t kMillisecondsPerDay = int64_t{24} * 60 * 60 * 1000;

// An archived tab is kept this long after it closed.
inline constexpr int kArchiveKeepDays = 60;
inline constexpr int64_t kArchiveKeepMs = kArchiveKeepDays * kMillisecondsPerDay;

// The browser looks for expired entries this often while it runs (and at its start, and when the Archive opens).
inline constexpr int64_t kArchiveCheckPeriodMs = kMillisecondsPerDay;

// How often the keeper's watch ticks. Each tick removes what has expired from the Archive (cheap, so an entry past its 60
// days is not restorable for long) and asks, by the wall clock, whether the daily snapshot cleanup is due (a timer that
// counts only the time the computer is awake would fire late after a sleep). The computer waking ticks at once.
inline constexpr int64_t kArchiveWatchPeriodMs = int64_t{10} * 60 * 1000;

// The Archive's own clock. The wall clock can be moved forward by a wrong setting, a clock correction or a restored backup,
// and one jump of a year must not wipe the Archive. So each Profile keeps an "effective now" E, which moves forward only as
// fast as the wall clock is seen to move, and by at most kArchiveMaxStepMs between two ticks; entries expire against
// min(E, wall clock). Consequence: a computer asleep, or a browser quit, for longer than 2 days counts only 2 days of that
// gap, so entries are kept longer, never shorter. A clock moved back changes nothing (E stays); a clock moved forward adds 2
// days at most.
inline constexpr int64_t kArchiveMaxStepMs = int64_t{2} * kMillisecondsPerDay;

// The Profile preference that holds the clock (a dictionary of two numbers; crescent/archive_views.cc reads and writes it).
inline constexpr char kArchiveClockPref[] = "crescent.archive.expiry_clock";

struct ArchiveClock {
  int64_t effective_ms = 0;  // E: the Archive's "now" (0: none yet)
  int64_t wall_ms = 0;       // W: the wall clock at the last tick (0: none yet)
};

// One tick at the wall-clock time `now_ms`. The first tick starts the clock at `now_ms`. After that: a clock that went back
// (now before W) moves W only; otherwise E moves forward by the time since W, but by at most kArchiveMaxStepMs, and W is
// `now_ms`. An unreadable clock (0 or less) changes nothing.
inline ArchiveClock StepArchiveClock(ArchiveClock clock, int64_t now_ms) {
  if (now_ms <= 0) return clock;
  if (clock.effective_ms <= 0 || clock.wall_ms <= 0) return {now_ms, now_ms};
  const int64_t passed = now_ms - clock.wall_ms;
  if (passed >= 0) clock.effective_ms += passed < kArchiveMaxStepMs ? passed : kArchiveMaxStepMs;
  clock.wall_ms = now_ms;
  return clock;
}

// The time entries are checked against: E, but never later than the wall clock. With no clock kept yet it is the wall clock;
// with an unreadable wall clock it is 0, which expires nothing (see IsArchiveEntryExpired).
inline int64_t ArchiveExpiryNow(const ArchiveClock& clock, int64_t now_ms) {
  if (now_ms <= 0) return 0;
  if (clock.effective_ms <= 0) return now_ms;
  return clock.effective_ms < now_ms ? clock.effective_ms : now_ms;
}

// Whether the daily look is due at `now_ms`, the last having been at `last_ms` (0: none yet). Due when none was made,
// when a whole period has passed by the wall clock, and when the clock went back (so that it never waits for a time
// that has not come; the look then counts from the new time).
inline bool ArchiveSweepIsDue(int64_t last_ms, int64_t now_ms) {
  if (now_ms <= 0) return false;  // an unreadable clock looks at nothing
  if (last_ms <= 0 || now_ms < last_ms) return true;
  return now_ms - last_ms >= kArchiveCheckPeriodMs;
}

// Whether an entry that closed at `closed_ms` (milliseconds since the Unix epoch) has been in the Archive long enough
// to go at `now_ms`. Exactly 60 days is long enough; 59 days and 23 hours is not.
//
// An entry with no time (0: a window read back after a crash is one), a time before 1970, or one in the future (the
// clock was moved back, or the entry came from a file written under a wrong clock) is never old: nothing is thrown
// away on a guess. An unreadable clock (`now_ms` 0 or less) throws away nothing either: every entry with a time is
// then "in the future".
inline bool IsArchiveEntryExpired(int64_t closed_ms, int64_t now_ms) {
  if (closed_ms <= 0 || closed_ms > now_ms) return false;
  return now_ms - closed_ms >= kArchiveKeepMs;
}

// Removes from `records` those that have expired (a record is anything with a `closed_ms`: archive_export.h's
// ArchiveRecord, the pages an import brought, where 0 means no time known: such a record stays); returns how many
// went. The order of the rest is kept.
template <typename Record>
size_t DropExpiredArchiveRecords(std::vector<Record>& records, int64_t now_ms) {
  const size_t before = records.size();
  std::vector<Record> kept;
  kept.reserve(records.size());
  for (auto& record : records) {
    if (!IsArchiveEntryExpired(record.closed_ms, now_ms)) kept.push_back(std::move(record));
  }
  records = std::move(kept);
  return before - records.size();
}

}  // namespace crescent
