// Copyright 2026 Crescent Authors. MIT License.
// pages.toml and the schedule (v0.2 step 7, row 19): which of your own pages opens when. The portable half. It reads no file and asks no clock: the caller passes the text
// of pages.toml, the time as a number, and what its time zone's offsets are. The browser asks it when a new tab opens (chromium/crescent/start_pages.h). Design: docs/plans/v0.2/themes-boosts-mods.md,
// B4 ("pages.toml: which page opens when") and B3 ("Start page"). The page files are in pages_map.h.
//
//   # pages.toml
//   tz = "local"              # "local" (the default), or an IANA name such as "Europe/London"
//   default = ""              # the page when nothing matches; "" is Crescent's own start page
//
//   [[open]]
//   page = "morning"          # a page's id, "mod:<user>.<name>" (a mod's start page), or "" (Crescent's own start page)
//   days = "mon-fri"          # "mon-fri", "fri-mon" (wraps), "daily", "sat", or a list: ["mon", "wed-fri"]. Left out: every day
//   from = "06:00"            # 24-hour "HH:MM", in quotes. Included
//   to = "11:00"              # Not included. "to" before "from" runs past midnight and belongs to the day it starts on
//   on = ["new_tab"]          # "launch" and "new_tab". Left out: both
//
// The entries are `[[open]]` tables, and only that form: an `open` that is anything else (`[open]`, `[open.<name>]`, a number, a list with a non-table in it, or an entry that
// holds a table, as `[open.<name>]` written after an `[[open]]` makes) is rejected (`ok == false`). That is decided from what the parser made of the file,
// never from a scan of its text. The first entry in the file that matches wins.
//
// Every entry is judged on its own, and one that is wrong in any way is left out with a warning, never kept with the wrong key ignored: `form` for `from` would
// otherwise make a rule from 06:00 an all-day rule. The file as a whole does not parse, or is larger than kMaxPagesFileBytes: then it is not read
// (`ok == false`). **Nothing here keeps the last good schedule: a rejected file comes back with `ok == false`, no entries, `tz` "local" and no `default`, and AnswerSchedule on it
// answers Crescent's own start page. The caller must replace its cached schedule and its zone only when `ok` is true, and otherwise keep what it had and show `error`.** A key
// that is not one of the above at the top is a warning, and is ignored. No message names a key or a value the person wrote: it says "an unknown key" and gives the line and column.
//
// The schedule is a function of the file, a moment and a time zone (AnswerSchedule). The answer at a moment is decided by the wall clock of the zone, so daylight saving
// needs no rule of its own: an hour that does not exist matches nothing, and one that happens twice matches both times. The zone is given as data (ZoneRules): the
// offset from UTC now and the exact instants at which it changes in the next eight days, as the system's time zone database gives them (see ZoneRules).
//
// Pure, C++20, standard library only, no exceptions, no file I/O, no clock.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace crescent::config {

// ---- Names and limits ----

inline constexpr char kPagesFileName[] = "pages.toml";
inline constexpr size_t kMaxPagesFileBytes = 64u * 1024;
inline constexpr size_t kMaxOpenEntries = 64;  // the design gives no limit
inline constexpr size_t kMaxScheduleWarnings = 20;
inline constexpr size_t kMaxTimeZoneNameBytes = 64;
inline constexpr char kLocalZone[] = "local";

// ---- Dates and times ----

// Days since 1970-01-01 of a date in the proleptic Gregorian calendar, and the date of a day number. Both are exact for years 1 to 9999.
int64_t DaysFromCivil(int64_t year, int month, int day);
struct CivilDate {
  int64_t year = 1970;
  int month = 1;
  int day = 1;
  bool operator==(const CivilDate&) const = default;
};
CivilDate CivilFromDays(int64_t days);
// 0 is Monday and 6 is Sunday. 1970-01-01 was a Thursday.
int WeekdayOfDays(int64_t days);
const char* WeekdayName(int weekday);  // "mon" to "sun"

// The wall clock of a zone at an instant: the instant (seconds since 1970-01-01 00:00:00 UTC) and the zone's offset from UTC then.
struct LocalTime {
  CivilDate date;
  int hour = 0;
  int minute = 0;
  int second = 0;
  int weekday = 3;  // 0 is Monday
  bool operator==(const LocalTime&) const = default;
};
LocalTime LocalTimeOf(int64_t instant, int32_t offset_seconds);

// The instants this reads are those of years 1970 to 9999. LocalTimeOf takes any instant without overflow (a far one is read as 2^60 seconds from 1970), but only these are meant.
inline constexpr int64_t kMaxScheduleInstant = 253402300799;  // 9999-12-31T23:59:59Z

// ---- Time zones, as data ----

// One change of a zone's offset: from `at` on, the offset is `offset` seconds east of UTC.
struct ZoneChange {
  int64_t at = 0;
  int32_t offset = 0;
  bool operator==(const ZoneChange&) const = default;
};

// How far ahead one answer looks: eight days, which holds every day of the week at least once, and never past kMaxScheduleInstant.
inline constexpr int64_t kScheduleHorizonSeconds = 8 * 24 * 60 * 60;
// `now` plus the horizon, or kMaxScheduleInstant if that is earlier. `now` must be from 0 to kMaxScheduleInstant; anything else gives `now`, so no sum overflows.
int64_t ScheduleHorizonEnd(int64_t now);

// A zone's offsets from `now` up to ScheduleHorizonEnd(now): `offset` is the one in force at `now`, `changes` are the later changes, in order, each after `now` and not
// after the end of the horizon, at most kMaxZoneChanges. A zone that never changes has none. A change exactly at `now` is already in `offset`.
//
// **The changes must be the exact instants** at which the zone's offset changes, as its time zone database gives them (ICU: BasicTimeZone::getNextTransition, from just
// after `now`, until one is past the end of the horizon; the offset of a change is the raw offset plus the daylight saving offset after it). They are not found here by
// sampling the offset: a change that is undone within the sampling step (a zone whose offset goes +1 hour for ten minutes) would be missed, and a rule would then match
// at the wrong instant. A change that leaves the offset as it was may be left out or given. The schedule asks for no more than this.
inline constexpr size_t kMaxZoneChanges = 16;
inline constexpr int32_t kMaxZoneOffsetSeconds = 24 * 60 * 60 - 1;
struct ZoneRules {
  int32_t offset = 0;
  std::vector<ZoneChange> changes;
  bool operator==(const ZoneRules&) const = default;
};
// Empty when `rules` can be used from `now`; else why not (`now` outside 0 to kMaxScheduleInstant, an offset of a day or more, a change out of order, before now or past
// the horizon, too many). `now` is looked at before any sum is made.
std::string CheckZoneRules(const ZoneRules& rules, int64_t now);
// The offset in force at `instant`, by `rules` made for a `now` that is not after it.
int32_t ZoneOffsetAt(const ZoneRules& rules, int64_t instant);

// ---- pages.toml ----

// Whether `name` has the shape of an IANA zone name: 1 to 64 bytes in 1 to 3 parts separated by "/", each of 1 to 32 of A-Z, a-z, 0-9, "_", "+" and "-", the first
// character of a part not a "-" or a "+", such as "Europe/London", "UTC" or "Etc/GMT+5". Whether the zone exists is the caller's to say.
bool IsTimeZoneName(std::string_view name);
// Says whether this computer knows a zone, for ReadPagesFile. A zone with a valid name that it does not know is a warning, and "local" is used.
using ZoneNameCheck = bool (*)(std::string_view name);

inline constexpr uint8_t kAllDays = 0x7f;  // bit 0 is Monday, bit 6 is Sunday

struct OpenEntry {
  size_t number = 0;   // 1-based place in the file (a table that was left out counts, so the number is what a person counts)
  std::string page;    // a page's id, "mod:<id>", or "" for Crescent's own start page
  uint8_t days = kAllDays;
  int from_minute = 0;    // minutes after midnight, 0 to 1439; 0 when `from` is left out
  int to_minute = 1440;   // 1 to 1439, or 1440 (midnight, the end of the day) when `to` is left out
  bool has_from = false;
  bool has_to = false;
  bool on_launch = true;
  bool on_new_tab = true;
  // "open #2".
  std::string Label() const;
  bool operator==(const OpenEntry&) const = default;
};

struct PagesSchedule {
  bool ok = false;  // false: not read; `error` says why
  std::string error;
  size_t error_line = 0;    // 1-based, for a parse error; 0 for the other reasons
  size_t error_column = 0;  // 1-based
  std::string tz = kLocalZone;
  std::string default_page;  // a page's id, "mod:<id>", or "" for Crescent's own start page
  std::vector<OpenEntry> entries;  // those that read cleanly, in the file's order, at most kMaxOpenEntries
  std::vector<std::string> warnings;  // at most kMaxScheduleWarnings
  size_t more_warnings = 0;
  bool operator==(const PagesSchedule&) const = default;
};

// Reads pages.toml. An empty text is a file with nothing in it: the schedule then always answers Crescent's own start page. `known_zone` (or null) is asked about a `tz`
// that has the shape of a zone name.
PagesSchedule ReadPagesFile(std::string_view text, ZoneNameCheck known_zone = nullptr);

// ---- The schedule ----

enum class ScheduleEvent { kLaunch, kNewTab };

struct ScheduleInputs {
  int64_t now = 0;  // seconds since 1970-01-01 00:00:00 UTC, from 0 to kMaxScheduleInstant (both included)
  ZoneRules zone;   // the offsets of the zone the schedule's `tz` names ("local": the computer's own), from `now`: exact changes, see ZoneRules
  ScheduleEvent event = ScheduleEvent::kNewTab;
  bool private_window = false;  // a private or Guest window: always Crescent's own start page
  bool safe_mode = false;       // safe mode: likewise
  // The pages that cannot be shown right now: missing, not loaded, a mod that is off or waits for approval. Each as an entry names it ("morning", "mod:alex.dashboard").
  // An entry that names one is skipped and the next that matches is tried; `default` that names one is not used.
  std::span<const std::string> unavailable;
  // False for a caller that wants only the present answer: nothing later is looked at, `next_change` is none and `check_again_by` is `now`.
  bool find_next_change = true;
};

enum class ScheduleWhy {
  kRestricted,  // a private window, or safe mode
  kEntry,       // an entry matched
  kDefault,     // no entry could be used, and `default` could
  kNothing,     // nothing: Crescent's own start page
  kBadZone,     // the zone data or the time cannot be used (`problem` says why): Crescent's own start page
};

struct ScheduleAnswer {
  ScheduleWhy why = ScheduleWhy::kNothing;
  std::string page;  // "" is Crescent's own start page; else a page's id or "mod:<id>"
  size_t entry = 0;  // for kEntry: the index into `entries` of the entry that was used
  std::vector<size_t> skipped;  // the indexes of entries that matched but name a page that cannot be shown, before the one that was used
  LocalTime local;   // the moment in the zone, which the answer was decided on
  // The first instant after `now` at which `page` is not the answer any more (in the same window, with the same unavailable pages), found in the eight days that
  // follow, the last instant of them included. None when the answer does not change in that time: it may still change after, so see `check_again_by`.
  std::optional<int64_t> next_change;
  // When to ask again, whatever else happens: `next_change` when there is one, else the end of the eight days (ScheduleHorizonEnd(now)). Always set, so a caller always
  // has a time to set a timer to. Nothing here asks again by itself: a caller also asks again when a page becomes available or not, a file changes, or the clock is set.
  // At the very end of the years (kMaxScheduleInstant) it is `now`, and there is nothing after.
  int64_t check_again_by = 0;
  std::string problem;  // for kBadZone
};

// Which page opens at `inputs.now`, and when that next changes. `schedule` is one that was read (a file that is not `ok` answers as one with no entries).
ScheduleAnswer AnswerSchedule(const PagesSchedule& schedule, const ScheduleInputs& inputs);

}  // namespace crescent::config
