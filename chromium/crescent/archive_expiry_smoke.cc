// Copyright 2026 Crescent Authors. MIT License.
// The Archive's 60 days (crescent/archive_expiry_policy.h), checked without a browser. Prints "ARCHIVE_EXPIRY_PASS <n>" and
// exits 0 when every check holds.
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "crescent/archive_expiry_policy.h"

namespace {

int g_checks = 0, g_failures = 0;
#define EXPECT(x)                                                    \
  do {                                                               \
    ++g_checks;                                                      \
    if (!(x)) {                                                      \
      ++g_failures;                                                  \
      std::cerr << "FAIL line " << __LINE__ << ": " << #x << '\n';   \
    }                                                                \
  } while (0)

constexpr int64_t kDay = crescent::kMillisecondsPerDay;
constexpr int64_t kHour = kDay / 24;
// A moment well after 1970 that the cases count back from: 2026-12-10.
constexpr int64_t kNow = 1796860800000;

// Stands in for archive_export.h's ArchiveRecord (the rule needs only its time) and carries what the cases check.
struct Record {
  std::string id;
  int64_t closed_ms = 0;
};

void Constants() {
  EXPECT(crescent::kArchiveKeepDays == 60);
  EXPECT(crescent::kArchiveKeepMs == 60 * kDay);
  EXPECT(kDay == 86400000);
  EXPECT(crescent::kArchiveCheckPeriodMs == kDay);
}

void TheAge() {
  using crescent::IsArchiveEntryExpired;
  // 59 days 23 hours is kept; 60 days goes.
  EXPECT(!IsArchiveEntryExpired(kNow - (59 * kDay + 23 * kHour), kNow));
  EXPECT(IsArchiveEntryExpired(kNow - 60 * kDay, kNow));
  // To the millisecond.
  EXPECT(!IsArchiveEntryExpired(kNow - 60 * kDay + 1, kNow));
  EXPECT(IsArchiveEntryExpired(kNow - 60 * kDay - 1, kNow));
  EXPECT(IsArchiveEntryExpired(kNow - 61 * kDay, kNow));
  EXPECT(IsArchiveEntryExpired(kNow - 400 * kDay, kNow));
  // New entries stay.
  EXPECT(!IsArchiveEntryExpired(kNow, kNow));
  EXPECT(!IsArchiveEntryExpired(kNow - kDay, kNow));
  EXPECT(!IsArchiveEntryExpired(kNow - 30 * kDay, kNow));
}

void ClockAndMissingTimes() {
  using crescent::IsArchiveEntryExpired;
  // A time in the future (the clock moved back since it closed, or a file written under a wrong clock) is never old.
  EXPECT(!IsArchiveEntryExpired(kNow + 1, kNow));
  EXPECT(!IsArchiveEntryExpired(kNow + kDay, kNow));
  EXPECT(!IsArchiveEntryExpired(kNow + 400 * kDay, kNow));
  // The clock moved back a year: what closed a month ago is "in the future" and stays; nothing is thrown away.
  EXPECT(!IsArchiveEntryExpired(kNow - 30 * kDay, kNow - 365 * kDay));
  EXPECT(!IsArchiveEntryExpired(kNow - 61 * kDay, kNow - 365 * kDay));
  // Given a time that is 60 days on, the rule alone says it goes; the Archive's own clock (TheArchiveClock) is what keeps a
  // wall clock that jumped from being that time.
  EXPECT(IsArchiveEntryExpired(kNow, kNow + 60 * kDay));
  // No time, a time before 1970, an unreadable clock.
  EXPECT(!IsArchiveEntryExpired(0, kNow));
  EXPECT(!IsArchiveEntryExpired(-1, kNow));
  EXPECT(!IsArchiveEntryExpired(-400 * kDay, kNow));
  EXPECT(!IsArchiveEntryExpired(kNow - 61 * kDay, 0));
  EXPECT(!IsArchiveEntryExpired(kNow - 61 * kDay, -5));
  EXPECT(!IsArchiveEntryExpired(1, 1));
}

void Records() {
  using crescent::DropExpiredArchiveRecords;
  // Newest first, as the Archive keeps them: two pages that go, three that stay (one of them given to the Archive
  // from a pin a day ago, one with no time known).
  std::vector<Record> records = {
      {"given-from-a-pin-yesterday", kNow - kDay},
      {"week-old", kNow - 7 * kDay},
      {"just-inside", kNow - (59 * kDay + 23 * kHour)},
      {"just-outside", kNow - 60 * kDay},
      {"old", kNow - 200 * kDay},
      {"no-time", 0},
  };
  EXPECT(DropExpiredArchiveRecords(records, kNow) == 2);
  EXPECT(records.size() == 4);
  EXPECT(records[0].id == "given-from-a-pin-yesterday");
  EXPECT(records[1].id == "week-old");
  EXPECT(records[2].id == "just-inside");
  EXPECT(records[3].id == "no-time");
  // Run again at the same time: nothing more goes.
  EXPECT(DropExpiredArchiveRecords(records, kNow) == 0);
  EXPECT(records.size() == 4);
  // A day later the page just inside has gone too.
  EXPECT(DropExpiredArchiveRecords(records, kNow + kDay) == 1);
  EXPECT(records.size() == 3);
  EXPECT(records[2].id == "no-time");
  // A clock that moved back keeps every record, the old ones too.
  std::vector<Record> all = {{"a", kNow - 100 * kDay}, {"b", kNow - 2 * kDay}, {"c", kNow + 5 * kDay}};
  EXPECT(DropExpiredArchiveRecords(all, kNow - 400 * kDay) == 0);
  EXPECT(all.size() == 3);
  // The future record stays whatever the clock reads.
  EXPECT(DropExpiredArchiveRecords(all, kNow) == 1);
  EXPECT(all.size() == 2 && all[0].id == "b" && all[1].id == "c");
  // Nothing in, nothing out.
  std::vector<Record> none;
  EXPECT(DropExpiredArchiveRecords(none, kNow) == 0 && none.empty());
  // Everything old: all go, and the list is empty.
  std::vector<Record> old_only = {{"x", kNow - 61 * kDay}, {"y", kNow - 90 * kDay}};
  EXPECT(DropExpiredArchiveRecords(old_only, kNow) == 2 && old_only.empty());
  // An unreadable clock removes nothing.
  std::vector<Record> any = {{"x", kNow - 61 * kDay}};
  EXPECT(DropExpiredArchiveRecords(any, 0) == 0 && any.size() == 1);
}

void TheArchiveClock() {
  using crescent::ArchiveClock;
  using crescent::ArchiveExpiryNow;
  using crescent::StepArchiveClock;
  EXPECT(crescent::kArchiveMaxStepMs == 2 * kDay);
  // The first tick starts the clock at the wall clock; with none kept, the wall clock is what entries are checked against.
  ArchiveClock c = StepArchiveClock({}, kNow);
  EXPECT(c.effective_ms == kNow && c.wall_ms == kNow);
  EXPECT(ArchiveExpiryNow({}, kNow) == kNow);
  EXPECT(ArchiveExpiryNow(c, kNow) == kNow);
  // Normal running tracks real time: ticks every ten minutes for a day, then a day at a time for a month.
  for (int i = 1; i <= 144; ++i) c = StepArchiveClock(c, kNow + i * 10 * 60 * 1000);
  EXPECT(c.effective_ms == kNow + kDay && c.wall_ms == kNow + kDay);
  for (int i = 2; i <= 30; ++i) c = StepArchiveClock(c, kNow + i * kDay);
  EXPECT(c.effective_ms == kNow + 30 * kDay && c.wall_ms == kNow + 30 * kDay);
  EXPECT(ArchiveExpiryNow(c, kNow + 30 * kDay) == kNow + 30 * kDay);
  // A gap of exactly two days counts whole; of three, two days.
  EXPECT(StepArchiveClock(c, c.wall_ms + 2 * kDay).effective_ms == c.effective_ms + 2 * kDay);
  EXPECT(StepArchiveClock(c, c.wall_ms + 3 * kDay).effective_ms == c.effective_ms + 2 * kDay);
  // The wall clock jumps forward a year: the Archive's clock gains two days, not a year, and the wall clock is then followed.
  const int64_t before = c.effective_ms;
  ArchiveClock jumped = StepArchiveClock(c, c.wall_ms + 365 * kDay);
  EXPECT(jumped.effective_ms == before + 2 * kDay);
  EXPECT(jumped.wall_ms == c.wall_ms + 365 * kDay);
  EXPECT(ArchiveExpiryNow(jumped, jumped.wall_ms) == before + 2 * kDay);
  // What closed 59 days before the jump is not yet old at the Archive's clock (two days on it is 61: it goes at the jump's
  // end), while one that closed 10 days before stays whatever the wall clock reads.
  using crescent::IsArchiveEntryExpired;
  EXPECT(!IsArchiveEntryExpired(before - 10 * kDay, ArchiveExpiryNow(jumped, jumped.wall_ms)));
  EXPECT(IsArchiveEntryExpired(before - 59 * kDay, ArchiveExpiryNow(jumped, jumped.wall_ms)));
  EXPECT(!IsArchiveEntryExpired(before - 57 * kDay, ArchiveExpiryNow(jumped, jumped.wall_ms)));
  // After the jump, running goes on at real speed.
  ArchiveClock after = StepArchiveClock(jumped, jumped.wall_ms + kHour);
  EXPECT(after.effective_ms == jumped.effective_ms + kHour);
  // The clock goes back a year, then forward again: nothing moves while it is behind, and real time counts once it runs on.
  ArchiveClock back = StepArchiveClock(c, c.wall_ms - 365 * kDay);
  EXPECT(back.effective_ms == c.effective_ms && back.wall_ms == c.wall_ms - 365 * kDay);
  EXPECT(ArchiveExpiryNow(back, back.wall_ms) == back.wall_ms);  // checked against the earlier wall clock: nothing is old
  EXPECT(!IsArchiveEntryExpired(kNow - 100 * kDay, ArchiveExpiryNow(back, back.wall_ms)));
  ArchiveClock forward = StepArchiveClock(back, back.wall_ms + kHour);
  EXPECT(forward.effective_ms == c.effective_ms + kHour);
  EXPECT(ArchiveExpiryNow(forward, forward.wall_ms) == forward.wall_ms);  // never later than the wall clock
  // The clock goes back and then jumps forward a year: two days at most.
  ArchiveClock far = StepArchiveClock(back, back.wall_ms + 400 * kDay);
  EXPECT(far.effective_ms == c.effective_ms + 2 * kDay);
  // An unreadable clock (0 or less) changes nothing and expires nothing.
  EXPECT(StepArchiveClock(c, 0).effective_ms == c.effective_ms && StepArchiveClock(c, 0).wall_ms == c.wall_ms);
  EXPECT(StepArchiveClock(c, -5).effective_ms == c.effective_ms);
  EXPECT(StepArchiveClock({}, 0).effective_ms == 0);
  EXPECT(ArchiveExpiryNow(c, 0) == 0);
  EXPECT(!IsArchiveEntryExpired(kNow - 100 * kDay, ArchiveExpiryNow(c, 0)));
  // A damaged state (one of the two numbers missing) starts over at the wall clock.
  EXPECT(StepArchiveClock({kNow, 0}, kNow + kDay).effective_ms == kNow + kDay);
  EXPECT(StepArchiveClock({0, kNow}, kNow + kDay).effective_ms == kNow + kDay);
}

}  // namespace

void SweepDue() {
  using crescent::ArchiveSweepIsDue;
  EXPECT(crescent::kArchiveWatchPeriodMs == 10 * 60 * 1000);
  EXPECT(ArchiveSweepIsDue(0, kNow));                       // none yet
  EXPECT(!ArchiveSweepIsDue(kNow, kNow));                   // just now
  EXPECT(!ArchiveSweepIsDue(kNow - kDay + 1, kNow));        // a millisecond short of a day
  EXPECT(ArchiveSweepIsDue(kNow - kDay, kNow));             // exactly a day
  EXPECT(ArchiveSweepIsDue(kNow - 30 * kDay, kNow));        // the computer slept for a month: by the wall clock it is due
  EXPECT(ArchiveSweepIsDue(kNow + kHour, kNow));            // the clock went back: not waited for
  EXPECT(ArchiveSweepIsDue(kNow + 400 * kDay, kNow));
  EXPECT(!ArchiveSweepIsDue(0, 0));                         // an unreadable clock looks at nothing
  EXPECT(!ArchiveSweepIsDue(kNow, 0));
  EXPECT(!ArchiveSweepIsDue(0, -5));
  // The watch asks often enough that a due look waits at most one watch period.
  EXPECT(crescent::kArchiveWatchPeriodMs * 100 < crescent::kArchiveCheckPeriodMs);
  EXPECT(crescent::kArchiveWatchPeriodMs < crescent::kArchiveMaxStepMs);  // ticks come far oftener than the step cap
}

int main() {
  Constants();
  TheAge();
  ClockAndMissingTimes();
  Records();
  TheArchiveClock();
  SweepDue();
  if (g_failures) {
    std::cerr << g_failures << " of " << g_checks << " checks failed\n";
    return 1;
  }
  std::cout << "ARCHIVE_EXPIRY_PASS " << g_checks << '\n';
  return 0;
}
