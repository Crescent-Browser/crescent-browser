// Copyright 2026 Crescent Authors. MIT License.
// Tests for pages.toml and the schedule (pages_schedule.h): dates and weekdays, zone names and zone data, every key of an entry with its wrong values, the schedule over day
// boundaries, weekdays, entries that run past midnight, overlaps, skipped pages, launch against new tab, private windows, daylight saving in both directions in three zones,
// the "next change" answer (also against a minute-by-minute search), hostile input, and that the shipped example reads cleanly. The argument is the shipped example.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/pages_schedule.h"
#include "native/core/config/toml.h"
#include "native/core/config/toml_lines.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;
const char* g_section = "";

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section, what.substr(0, 700).c_str());
  }
}
void CheckEq(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\""); }
bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

std::string Joined(const std::vector<std::string>& lines) {
  std::string out;
  for (const std::string& line : lines) out += line + " | ";
  return out;
}

std::string Repeated(const std::string& text, size_t count) {
  std::string out;
  out.reserve(text.size() * count);
  for (size_t i = 0; i < count; ++i) out += text;
  return out;
}

int64_t Utc(int64_t year, int month, int day, int hour = 0, int minute = 0, int second = 0) { return DaysFromCivil(year, month, day) * 86400 + hour * 3600 + minute * 60 + second; }

// ---- Zones ----

// A zone given as the offset it starts with and its changes, as a database has them.
struct TestZone {
  int32_t first = 0;
  std::vector<ZoneChange> changes;
  int32_t OffsetAt(int64_t instant) const {
    int32_t offset = first;
    for (const ZoneChange& change : changes) {
      if (change.at <= instant) offset = change.offset;
    }
    return offset;
  }
};

TestZone Fixed(int32_t offset) { return {offset, {}}; }
// America/New_York in 2026: 02:00 EST to 03:00 EDT on March 8, 02:00 EDT to 01:00 EST on November 1.
TestZone NewYork() { return {-18000, {{Utc(2026, 3, 8, 7), -14400}, {Utc(2026, 11, 1, 6), -18000}}}; }
// Europe/London in 2026: 01:00 GMT to 02:00 BST on March 29, 02:00 BST to 01:00 GMT on October 25.
TestZone London() { return {0, {{Utc(2026, 3, 29, 1), 3600}, {Utc(2026, 10, 25, 1), 0}}}; }
// Australia/Sydney in 2026 (the south): 03:00 AEDT to 02:00 AEST on April 5, 02:00 AEST to 03:00 AEDT on October 4.
TestZone Sydney() { return {39600, {{Utc(2026, 4, 4, 16), 36000}, {Utc(2026, 10, 3, 16), 39600}}}; }

// What a caller passes: the offset in force at `now` and the exact changes after it, up to the end of the horizon, as a time zone database gives them.
ZoneRules RulesOf(const TestZone& zone, int64_t now) {
  ZoneRules rules;
  rules.offset = zone.OffsetAt(now);
  for (const ZoneChange& change : zone.changes) {
    if (change.at > now && change.at <= ScheduleHorizonEnd(now)) rules.changes.push_back(change);
  }
  Check(CheckZoneRules(rules, now).empty(), "rules for " + std::to_string(now) + ": " + CheckZoneRules(rules, now));
  return rules;
}

PagesSchedule Sched(const std::string& text) {
  PagesSchedule schedule = ReadPagesFile(text);
  Check(schedule.ok && schedule.warnings.empty(), "the schedule reads cleanly: " + schedule.error + Joined(schedule.warnings) + "\n" + text);
  return schedule;
}

ScheduleAnswer Ask(const PagesSchedule& schedule, const TestZone& zone, int64_t now, ScheduleEvent event = ScheduleEvent::kNewTab, const std::vector<std::string>& unavailable = {},
                   bool private_window = false, bool safe_mode = false) {
  ScheduleInputs inputs;
  inputs.now = now;
  inputs.zone = RulesOf(zone, now);
  inputs.event = event;
  inputs.unavailable = unavailable;
  inputs.private_window = private_window;
  inputs.safe_mode = safe_mode;
  return AnswerSchedule(schedule, inputs);
}

// The page at `now` and when it next changes, in a fixed-offset zone whose local time is given.
struct Local {
  int64_t year;
  int month, day, hour, minute, second;
};
int64_t At(const TestZone& zone, Local when) { return Utc(when.year, when.month, when.day, when.hour, when.minute, when.second) - zone.OffsetAt(Utc(when.year, when.month, when.day, when.hour, when.minute, when.second)); }

void Expect(const PagesSchedule& schedule, const TestZone& zone, int64_t now, const std::string& page, std::optional<int64_t> next, const std::string& what,
            ScheduleEvent event = ScheduleEvent::kNewTab, const std::vector<std::string>& unavailable = {}) {
  const ScheduleAnswer answer = Ask(schedule, zone, now, event, unavailable);
  Check(answer.page == page, what + ": the page is \"" + answer.page + "\", want \"" + page + "\"");
  Check(answer.next_change == next, what + ": the next change is " + (answer.next_change ? std::to_string(*answer.next_change) : std::string("none")) + ", want " +
                                       (next ? std::to_string(*next) : std::string("none")));
}

// ---- Dates ----

void Dates() {
  g_section = "dates";
  Check(DaysFromCivil(1970, 1, 1) == 0 && DaysFromCivil(1970, 1, 2) == 1 && DaysFromCivil(1969, 12, 31) == -1 && DaysFromCivil(2000, 1, 1) == 10957, "known days");
  Check(Utc(2000, 1, 1) == 946684800 && Utc(2026, 12, 21) == 1797811200 && Utc(2028, 2, 29) == 1835395200 && Utc(9999, 12, 31, 23, 59, 59) == 253402300799 && Utc(2026, 3, 8, 7) == 1772953200 &&
            Utc(2026, 11, 1, 6) == 1793512800 && Utc(2026, 3, 29, 1) == 1774746000 && Utc(2026, 10, 25, 1) == 1792890000,
        "known instants, against the values a calendar library gives");
  // Every day of years 1 to 9999 goes there and back, and one day follows the other.
  int64_t previous = DaysFromCivil(1, 1, 1) - 1;
  bool round_trip = true;
  bool in_order = true;
  for (int year = 1; year <= 9999 && round_trip && in_order; ++year) {
    for (int month = 1; month <= 12; ++month) {
      const int days = month == 2 ? ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0 ? 29 : 28) : (month == 4 || month == 6 || month == 9 || month == 11) ? 30 : 31;
      for (int day = 1; day <= days; ++day) {
        const int64_t number = DaysFromCivil(year, month, day);
        in_order = in_order && number == previous + 1;
        previous = number;
        round_trip = round_trip && CivilFromDays(number) == CivilDate{year, month, day};
      }
    }
  }
  Check(round_trip && in_order, "every day of years 1 to 9999 round-trips and counts on by one");
  Check(WeekdayOfDays(0) == 3 && WeekdayOfDays(-1) == 2 && WeekdayOfDays(-7) == 3 && WeekdayOfDays(DaysFromCivil(2026, 12, 21)) == 0 && WeekdayOfDays(DaysFromCivil(2000, 1, 1)) == 5 &&
            WeekdayOfDays(DaysFromCivil(2024, 2, 29)) == 3 && WeekdayOfDays(DaysFromCivil(2026, 12, 27)) == 6,
        "weekdays (0 is Monday)");
  CheckEq(WeekdayName(0), "mon", "mon");
  CheckEq(WeekdayName(6), "sun", "sun");
  CheckEq(WeekdayName(7), "", "no day 7");
  CheckEq(WeekdayName(-1), "", "no day -1");

  LocalTime time = LocalTimeOf(0, -18000);
  Check(time.date == CivilDate{1969, 12, 31} && time.hour == 19 && time.minute == 0 && time.second == 0 && time.weekday == 2, "the epoch in New York is Wednesday evening");
  time = LocalTimeOf(Utc(2026, 12, 31, 23, 59, 59), 0);
  Check(time.date == CivilDate{2026, 12, 31} && time.hour == 23 && time.minute == 59 && time.second == 59 && time.weekday == 3, "the last second of 2026");
  time = LocalTimeOf(Utc(2026, 12, 31, 23, 59, 59), 1);
  Check(time.date == CivilDate{2027, 1, 1} && time.hour == 0 && time.minute == 0 && time.second == 0 && time.weekday == 4, "one second east is the next year");
  time = LocalTimeOf(Utc(2028, 2, 29, 12), -43200);
  Check(time.date == CivilDate{2028, 2, 29} && time.hour == 0 && time.weekday == 1, "a leap day, twelve hours west");
  time = LocalTimeOf(Utc(2028, 2, 28, 12), 50400);
  Check(time.date == CivilDate{2028, 2, 29} && time.hour == 2 && time.weekday == 1, "a leap day, fourteen hours east");
  time = LocalTimeOf(Utc(2026, 12, 21, 0, 0, 0) - 1, 0);
  Check(time.date == CivilDate{2026, 12, 20} && time.hour == 23 && time.minute == 59 && time.second == 59 && time.weekday == 6, "one second before Monday is Sunday night");
  time = LocalTimeOf(Utc(2026, 12, 21, 0, 0, 0), -1);
  Check(time.date == CivilDate{2026, 12, 20} && time.hour == 23 && time.minute == 59 && time.second == 59, "a negative offset into the day before");
}

void ZoneNames() {
  g_section = "zone names";
  for (const char* good : {"UTC", "GMT", "Europe/London", "America/New_York", "America/Argentina/Buenos_Aires", "Etc/GMT+5", "Etc/GMT-14", "EST5EDT", "Asia/Ho_Chi_Minh", "America/Port-au-Prince", "a", "0/0/0"}) {
    Check(IsTimeZoneName(good), std::string("a zone name: ") + good);
  }
  for (const char* bad : {"", "/", "/Europe", "Europe/", "Europe//London", "a/b/c/d", "Europe/Lon don", "../etc/passwd", "Europe/..", ".", "Europe/London.x", "-x", "Europe/-x", "Etc/+5", "Europe/Lon\xC3\xA9",
                          "local ", "UTC\n", "UTC\\x", "a:b", "~/x"}) {
    Check(!IsTimeZoneName(bad), std::string("not a zone name: ") + bad);
  }
  Check(IsTimeZoneName(std::string(32, 'a')) && !IsTimeZoneName(std::string(33, 'a')), "a part is at most 32 bytes");
  Check(IsTimeZoneName(std::string(32, 'a') + "/" + std::string(31, 'b')) && !IsTimeZoneName(std::string(32, 'a') + "/" + std::string(32, 'b')), "a name is at most 64 bytes");
}

// ---- Zone data ----

void Zones() {
  g_section = "zone data";
  ZoneRules rules;
  Check(CheckZoneRules(rules, 1000).empty(), "a zone with no change");
  rules.offset = 86399;
  Check(CheckZoneRules(rules, 1000).empty(), "an offset of 23:59:59");
  rules.offset = -86399;
  Check(CheckZoneRules(rules, 1000).empty(), "an offset of -23:59:59");
  rules.offset = 86400;
  Check(Has(CheckZoneRules(rules, 1000), "a day or more"), "an offset of a day");
  rules.offset = -86400;
  Check(Has(CheckZoneRules(rules, 1000), "a day or more"), "an offset of minus a day");
  rules.offset = 0;
  rules.changes = {{1000, 3600}};
  Check(Has(CheckZoneRules(rules, 1000), "not after the present"), "a change at now belongs to the offset");
  rules.changes = {{999, 3600}};
  Check(Has(CheckZoneRules(rules, 1000), "not after the present"), "a change before now");
  rules.changes = {{1001, 3600}};
  Check(CheckZoneRules(rules, 1000).empty(), "a change one second ahead");
  rules.changes = {{1000 + kScheduleHorizonSeconds, 3600}};
  Check(CheckZoneRules(rules, 1000).empty(), "a change at the horizon");
  rules.changes = {{1000 + kScheduleHorizonSeconds + 1, 3600}};
  Check(Has(CheckZoneRules(rules, 1000), "more than eight days ahead"), "a change past the horizon");
  rules.changes = {{2000, 3600}, {1500, 0}};
  Check(Has(CheckZoneRules(rules, 1000), "not in order"), "changes out of order");
  rules.changes = {{2000, 3600}, {2000, 0}};
  Check(Has(CheckZoneRules(rules, 1000), "not in order"), "two changes at once");
  rules.changes = {{2000, 90000}};
  Check(Has(CheckZoneRules(rules, 1000), "a day or more"), "a change to a day's offset");
  rules.changes.clear();
  for (int i = 0; i < 16; ++i) rules.changes.push_back({2000 + i, i % 2 ? 0 : 3600});
  Check(CheckZoneRules(rules, 1000).empty(), "16 changes");
  rules.changes.push_back({2016, 0});
  Check(Has(CheckZoneRules(rules, 1000), "more than 16 times"), "17 changes");

  CheckEq(std::to_string(ZoneOffsetAt({3600, {{100, 7200}, {200, 0}}}, 50)), "3600", "before the first change");
  CheckEq(std::to_string(ZoneOffsetAt({3600, {{100, 7200}, {200, 0}}}, 100)), "7200", "at the first change");
  CheckEq(std::to_string(ZoneOffsetAt({3600, {{100, 7200}, {200, 0}}}, 199)), "7200", "between");
  CheckEq(std::to_string(ZoneOffsetAt({3600, {{100, 7200}, {200, 0}}}, 5000)), "0", "after the last");

  // The end of the horizon, and the ends of the years.
  CheckEq(std::to_string(ScheduleHorizonEnd(1000)), std::to_string(1000 + kScheduleHorizonSeconds), "the horizon is eight days");
  CheckEq(std::to_string(ScheduleHorizonEnd(kMaxScheduleInstant)), std::to_string(kMaxScheduleInstant), "no horizon at the last second");
  CheckEq(std::to_string(ScheduleHorizonEnd(kMaxScheduleInstant - 5)), std::to_string(kMaxScheduleInstant), "a horizon cut at the end of the years");
  CheckEq(std::to_string(ScheduleHorizonEnd(kMaxScheduleInstant - kScheduleHorizonSeconds)), std::to_string(kMaxScheduleInstant), "a horizon that just reaches it");
  CheckEq(std::to_string(ScheduleHorizonEnd(INT64_MAX)), std::to_string(INT64_MAX), "no sum is made with a time out of range (high)");
  CheckEq(std::to_string(ScheduleHorizonEnd(INT64_MIN)), std::to_string(INT64_MIN), "no sum is made with a time out of range (low)");
  CheckEq(std::to_string(ScheduleHorizonEnd(-1)), "-1", "a time before 1970 is returned as it is");
  {
    ZoneRules none;
    for (const int64_t bad : {int64_t{-1}, kMaxScheduleInstant + 1, INT64_MAX, INT64_MIN}) {
      Check(Has(CheckZoneRules(none, bad), "outside the years 1970 to 9999"), "the time " + std::to_string(bad) + " is refused before any sum is made");
    }
    Check(CheckZoneRules(none, 0).empty() && CheckZoneRules(none, kMaxScheduleInstant).empty(), "the first and the last second are fine");
    ZoneRules late;
    late.changes = {{kMaxScheduleInstant, 3600}};
    Check(CheckZoneRules(late, kMaxScheduleInstant - 10).empty(), "a change at the very end");
    late.changes = {{kMaxScheduleInstant + 1, 3600}};
    Check(Has(CheckZoneRules(late, kMaxScheduleInstant - 10), "more than eight days ahead"), "a change past the end of the years");
  }
  // The wall clock of any instant is made without overflow.
  CheckEq(std::to_string(LocalTimeOf(INT64_MAX, 86399).weekday >= 0), "1", "LocalTimeOf at INT64_MAX");
  CheckEq(std::to_string(LocalTimeOf(INT64_MIN, -86399).weekday >= 0), "1", "LocalTimeOf at INT64_MIN");

  // The changes are the exact ones. A zone whose offset goes up for ten minutes is passed as it is, and the rule matches at the first instant.
  {
    const PagesSchedule rule = Sched("[[open]]\npage = \"blip\"\nfrom = \"01:10\"\nto = \"01:20\"\n");
    TestZone blip = {0, {{Utc(2026, 5, 2, 0, 10), 3600}, {Utc(2026, 5, 2, 0, 20), 0}}};
    const int64_t now = Utc(2026, 5, 2);
    Expect(rule, blip, now, "", Utc(2026, 5, 2, 0, 10), "the offset is +1 hour from 00:10 to 00:20: 01:10 local is 00:10 UTC");
    Expect(rule, blip, Utc(2026, 5, 2, 0, 10), "blip", Utc(2026, 5, 2, 0, 20), "and it ends when the offset goes back");
    // A caller that left the first change out would be told 01:10 UTC: that is why the changes must be exact.
    TestZone left_out = {0, {}};
    Expect(rule, left_out, now, "", Utc(2026, 5, 2, 1, 10), "(a zone with the change left out matches an hour late)");
  }
}

// ---- pages.toml ----

void ScheduleFile() {
  g_section = "pages.toml";
  PagesSchedule file = ReadPagesFile("");
  Check(file.ok && file.tz == "local" && file.default_page.empty() && file.entries.empty() && file.warnings.empty(), "an empty file");
  file = ReadPagesFile("# nothing\n");
  Check(file.ok && file.entries.empty(), "a comment");

  file = ReadPagesFile(
      "tz = \"Europe/London\"\ndefault = \"home\"\n\n[[open]]\npage = \"morning\"\ndays = \"mon-fri\"\nfrom = \"06:00\"\nto = \"11:00\"\n\n[[open]]\npage = \"weekend\"\ndays = \"sat-sun\"\n\n"
      "[[open]]\npage = \"mod:alex.dashboard\"\ndays = [\"mon\", \"wed\"]\nfrom = \"22:00\"\nto = \"02:00\"\non = [\"new_tab\"]\n");
  Check(file.ok && file.warnings.empty() && file.tz == "Europe/London" && file.default_page == "home" && file.entries.size() == 3, "the plan's example: " + file.error + Joined(file.warnings));
  const OpenEntry& morning = file.entries[0];
  Check(morning.page == "morning" && morning.days == 0x1f && morning.from_minute == 360 && morning.to_minute == 660 && morning.has_from && morning.has_to && morning.on_launch && morning.on_new_tab &&
            morning.number == 1,
        "the first entry");
  Check(file.entries[1].days == 0x60 && !file.entries[1].has_from && !file.entries[1].has_to && file.entries[1].from_minute == 0 && file.entries[1].to_minute == 1440, "weekend: all day");
  Check(file.entries[2].page == "mod:alex.dashboard" && file.entries[2].days == 0x05 && file.entries[2].from_minute == 1320 && file.entries[2].to_minute == 120 && !file.entries[2].on_launch &&
            file.entries[2].on_new_tab && file.entries[2].number == 3,
        "a mod's page, a list of days, past midnight, new tab only");
  CheckEq(file.entries[0].Label(), "open #1", "label");

  // tz.
  Check(ReadPagesFile("tz = \"local\"\n").tz == "local" && ReadPagesFile("tz = \"UTC\"\n").tz == "UTC" && ReadPagesFile("tz = \"Etc/GMT+5\"\n").tz == "Etc/GMT+5", "zones");
  for (const char* bad : {"tz = 4\n", "tz = \"\"\n", "tz = \"Europe London\"\n", "tz = \"../x\"\n", "tz = \"Local\"\n", "tz = [\"UTC\"]\n"}) {
    file = ReadPagesFile(bad);
    Check(file.ok && file.tz == "local" && file.warnings.size() == 1 && Has(file.warnings[0], "local is used"), std::string("a wrong tz: ") + bad + Joined(file.warnings));
  }
  file = ReadPagesFile("tz = \"Nowhere/Land\"\n", [](std::string_view name) { return name != "Nowhere/Land"; });
  Check(file.tz == "local" && file.warnings.size() == 1 && Has(file.warnings[0], "tz is not a time zone this computer knows; local is used"), "a zone this computer does not know");
  file = ReadPagesFile("tz = \"Europe/London\"\n", [](std::string_view name) { return name != "Nowhere/Land"; });
  Check(file.tz == "Europe/London" && file.warnings.empty(), "a zone this computer knows");
  file = ReadPagesFile("tz = \"Nowhere/Land\"\n");
  Check(file.tz == "Nowhere/Land" && file.warnings.empty(), "with no check, the shape is enough");

  // default.
  Check(ReadPagesFile("default = \"home\"\n").default_page == "home" && ReadPagesFile("default = \"mod:a.b\"\n").default_page == "mod:a.b" && ReadPagesFile("default = \"\"\n").default_page.empty(), "default");
  for (const char* bad : {"default = 3\n", "default = \"Home\"\n", "default = \"mod:a\"\n", "default = \"a b\"\n", "default = [\"a\"]\n"}) {
    file = ReadPagesFile(bad);
    Check(file.ok && file.default_page.empty() && file.warnings.size() == 1 && Has(file.warnings[0], "default must be a page's id"), std::string("a wrong default: ") + bad);
  }
  file = ReadPagesFile("tz = \"local\"\ndeault = \"a\"\n");
  Check(file.warnings.size() == 1 && Has(file.warnings[0], "an unknown key; pages.toml takes tz, default and the entries [[open]]"), "an unknown key at the top");
  file = ReadPagesFile("v = 1\n");
  Check(file.ok && file.warnings.size() == 1 && Has(file.warnings[0], "an unknown key"), "pages.toml has no v");

  // Not read.
  file = ReadPagesFile("tz = \n");
  Check(!file.ok && file.error_line == 1 && file.error_column > 0, "a parse error has a line and column");
  file = ReadPagesFile("\n\n[[open]\n");
  Check(!file.ok && file.error_line == 3, "line 3");
  file = ReadPagesFile(std::string(kMaxPagesFileBytes + 1, ' '));
  Check(!file.ok && Has(file.error, "larger than 64 KiB"), "over 64 KiB");
  file = ReadPagesFile("# " + std::string(kMaxPagesFileBytes - 3, 'x') + "\n");
  Check(file.ok, "exactly 64 KiB");
  file = ReadPagesFile("tz = \"\xC3\"\n");
  Check(!file.ok, "invalid UTF-8");
  file = ReadPagesFile("\xEF\xBB\xBF[[open]]\npage = \"a\"\n");
  Check(file.ok && file.entries.size() == 1, "a byte order mark");
  Check(!file.entries.empty() && file.entries[0].days == kAllDays && file.entries[0].on_launch && file.entries[0].on_new_tab, "the defaults of an entry");
}

// One entry's lines; the file is left with the warnings it has.
PagesSchedule Entry(const std::string& lines) { return ReadPagesFile("[[open]]\n" + lines + "\n"); }
void EntryLeftOut(const std::string& lines, const std::string& part, const std::string& what) {
  const PagesSchedule file = Entry(lines);
  Check(file.ok && file.entries.empty() && file.warnings.size() == 1 && Has(file.warnings[0], part), what + ": " + Joined(file.warnings) + " want " + part);
}
OpenEntry EntryOf(const std::string& lines, const std::string& what) {
  const PagesSchedule file = Entry(lines);
  Check(file.ok && file.entries.size() == 1 && file.warnings.empty(), what + ": " + Joined(file.warnings));
  return file.entries.empty() ? OpenEntry() : file.entries[0];
}

void Entries() {
  g_section = "entries";
  EntryLeftOut("days = \"mon\"", "open #1: needs page, the page to open", "no page");
  EntryLeftOut("page = 3", "page must be a page's id", "page a number");
  EntryLeftOut("page = \"Morning\"", "page must be a page's id", "page in capitals");
  EntryLeftOut("page = \"mod:alex\"", "page must be a page's id", "a mod page with no name");
  EntryLeftOut("page = \"a b\"", "page must be a page's id", "a space");
  EntryLeftOut("page = \"morning\"\nfrom = \"06:00\"\nform = \"x\"", "an unknown key; an entry takes page, days, from, to and on. The entry is left out, so a misspelled key does not widen it", "a misspelled key");
  EntryLeftOut("page = \"morning\"\nday = \"mon\"", "an unknown key", "day for days");
  EntryLeftOut("page = \"morning\"\nid = \"x\"", "an unknown key", "id in an [[open]]");
  Check(EntryOf("page = \"\"", "an empty page").page.empty(), "page = \"\" is Crescent's own start page");

  // days
  const auto days = [](const std::string& value) { return EntryOf("page = \"a\"\ndays = " + value, "days = " + value).days; };
  Check(days("\"mon\"") == 0x01 && days("\"tue\"") == 0x02 && days("\"wed\"") == 0x04 && days("\"thu\"") == 0x08 && days("\"fri\"") == 0x10 && days("\"sat\"") == 0x20 && days("\"sun\"") == 0x40, "each day");
  Check(days("\"daily\"") == 0x7f && days("\"mon-sun\"") == 0x7f && days("\"MON\"") == 0x01 && days("\"Daily\"") == 0x7f && days("\"Fri-Mon\"") == 0x71, "daily, the whole week, capitals");
  Check(days("\"mon-fri\"") == 0x1f && days("\"sat-sun\"") == 0x60 && days("\"fri-mon\"") == 0x71 && days("\"sun-mon\"") == 0x41 && days("\"mon-mon\"") == 0x01 && days("\"tue-mon\"") == 0x7f, "ranges, which may wrap");
  Check(days("[\"mon\", \"wed\"]") == 0x05 && days("[\"mon-wed\", \"fri\"]") == 0x17 && days("[\"mon\", \"mon\"]") == 0x01 && days("[\"sat\", \"sun-mon\"]") == 0x61 && days("[\"daily\"]") == 0x7f, "lists");
  for (const char* bad : {"\"monday\"", "\"mo\"", "\"mon,wed\"", "\"mon - fri\"", "\"mon-\"", "\"-fri\"", "\"mon-fri-sun\"", "\"\"", "\"weekdays\"", "\"funday\"", "\"mon-xyz\""}) {
    EntryLeftOut(std::string("page = \"a\"\ndays = ") + bad, "days has", std::string("a wrong day: ") + bad);
  }
  EntryLeftOut("page = \"a\"\ndays = []", "days is an empty list, which would match no day; leave days out for every day", "an empty list of days");
  EntryLeftOut("page = \"a\"\ndays = [1]", "days must hold text in quotes only", "a list of numbers");
  EntryLeftOut("page = \"a\"\ndays = [\"mon\", 2]", "days must hold text in quotes only", "a number in a list");
  EntryLeftOut("page = \"a\"\ndays = 1", "days must be text in quotes or a list of them", "days a number");
  EntryLeftOut("page = \"a\"\ndays = [\"mon\", \"nope\"]", "days has a piece that is not a day", "one wrong day in a list");
  EntryLeftOut("page = \"a\"\ndays = true", "days must be text in quotes", "days a bool");

  // from and to
  OpenEntry entry = EntryOf("page = \"a\"\nfrom = \"06:00\"\nto = \"11:30\"", "from and to");
  Check(entry.has_from && entry.has_to && entry.from_minute == 360 && entry.to_minute == 690, "from and to");
  entry = EntryOf("page = \"a\"\nfrom = \"00:00\"\nto = \"23:59\"", "the day");
  Check(entry.from_minute == 0 && entry.to_minute == 1439, "00:00 to 23:59");
  entry = EntryOf("page = \"a\"\nfrom = \"23:59\"", "from alone");
  Check(entry.has_from && !entry.has_to && entry.from_minute == 1439 && entry.to_minute == 1440, "from alone runs to midnight");
  entry = EntryOf("page = \"a\"\nto = \"09:00\"", "to alone");
  Check(!entry.has_from && entry.has_to && entry.from_minute == 0 && entry.to_minute == 540, "to alone starts at midnight");
  entry = EntryOf("page = \"a\"\nfrom = \"00:00\"", "from midnight alone");
  Check(entry.has_from && entry.from_minute == 0 && entry.to_minute == 1440, "from = 00:00 alone is all day");
  entry = EntryOf("page = \"a\"\nfrom = \"22:00\"\nto = \"02:00\"", "past midnight");
  Check(entry.from_minute == 1320 && entry.to_minute == 120, "to before from");
  entry = EntryOf("page = \"a\"\nfrom = \"22:00\"\nto = \"00:00\"", "to midnight");
  Check(entry.from_minute == 1320 && entry.to_minute == 0 && entry.has_to, "to = 00:00 after a from is midnight");
  for (const char* bad : {"\"6:00\"", "\"06:0\"", "\"0600\"", "\"06:00:00\"", "\"24:00\"", "\"06:60\"", "\"-6:00\"", "\"06-00\"", "\"6am\"", "\"\"", "\"06:00 \"", "\" 06:00\"", "\"ab:cd\"", "6", "true", "[\"06:00\"]"}) {
    EntryLeftOut(std::string("page = \"a\"\nfrom = ") + bad, "from must be a time of day in quotes as HH:MM on a 24-hour clock", std::string("a wrong from: ") + bad);
    EntryLeftOut(std::string("page = \"a\"\nto = ") + bad, "to must be a time of day in quotes as HH:MM", std::string("a wrong to: ") + bad);
  }
  EntryLeftOut("page = \"a\"\nfrom = 06:00:00", "from must be in quotes, such as from = \"06:00\"", "a TOML time of day");
  EntryLeftOut("page = \"a\"\nto = 11:00:00", "to must be in quotes", "a TOML time of day, to");
  EntryLeftOut("page = \"a\"\nfrom = \"06:00\"\nto = \"06:00\"", "from and to are the same time, which is no time at all", "from the same as to");
  EntryLeftOut("page = \"a\"\nfrom = \"00:00\"\nto = \"00:00\"", "from and to are the same time", "midnight to midnight");
  EntryLeftOut("page = \"a\"\nto = \"00:00\"", "to = \"00:00\" with no from is an empty time", "to midnight alone");

  // on
  entry = EntryOf("page = \"a\"\non = [\"launch\"]", "launch");
  Check(entry.on_launch && !entry.on_new_tab, "launch only");
  entry = EntryOf("page = \"a\"\non = [\"new_tab\"]", "new_tab");
  Check(!entry.on_launch && entry.on_new_tab, "new_tab only");
  entry = EntryOf("page = \"a\"\non = [\"new_tab\", \"launch\", \"launch\"]", "both");
  Check(entry.on_launch && entry.on_new_tab, "both");
  EntryLeftOut("page = \"a\"\non = []", "on is an empty list, which would match no event; leave on out for both", "an empty on");
  EntryLeftOut("page = \"a\"\non = \"launch\"", "on is a list of \"launch\" and \"new_tab\", such as on = [\"new_tab\"]", "on as text");
  EntryLeftOut("page = \"a\"\non = [\"startup\"]", "an item is neither", "an unknown event");
  EntryLeftOut("page = \"a\"\non = [\"launch\", \"Launch\"]", "an item is neither", "an event in capitals");
  EntryLeftOut("page = \"a\"\non = [1]", "on is a list of", "a number as an event");

  // Entries that are wrong leave the others alone, and keep their numbers.
  PagesSchedule file = ReadPagesFile("[[open]]\npage = \"a\"\n[[open]]\npage = 3\n[[open]]\npage = \"c\"\ndays = \"nope\"\n[[open]]\npage = \"d\"\n");
  Check(file.ok && file.entries.size() == 2 && file.entries[0].page == "a" && file.entries[1].page == "d" && file.entries[0].number == 1 && file.entries[1].number == 4, "a left-out entry keeps its place in the count");
  Check(file.warnings.size() == 2 && Has(file.warnings[0], "open #2: page must be") && Has(file.warnings[1], "open #3: days has a piece that is not a day"), "each warning names the entry: " + Joined(file.warnings));

  // One form only: `open` is a list of tables, decided from what the parser made of the file. Any other shape is a file error, and the last good schedule stays.
  const auto refused = [&](const std::string& text, const std::string& what) {
    const PagesSchedule got = ReadPagesFile(text);
    Check(!got.ok && got.entries.empty() && got.warnings.empty() && !got.error.empty() && got.tz == kLocalZone && got.default_page.empty(), what + ": " + got.error + Joined(got.warnings));
    return got;
  };
  refused("[open]\npage = \"a\"\n", "[open] is refused");
  refused("[open.weekend]\npage = \"weekend\"\ndays = \"sat-sun\"\n[open.morning]\npage = \"morning\"\n", "[open.<name>] tables are refused");
  file = refused("[open]\npage = \"a\"\n[open.weekend]\npage = \"b\"\ndays = \"sat-sun\"\n", "a scalar and keyed rules together (the valid keyed rule is not thrown away without an error)");
  Check(file.error_line == 1 && file.error_column == 1, "the place of the first header: " + std::to_string(file.error_line));
  refused("open = {page = \"a\"}\n", "an inline table");
  refused("open = 5\n", "a number");
  refused("open = \"a\"\n", "text");
  refused("open = true\n", "a boolean");
  refused("open = [1, \"x\"]\n", "a list of non-tables");
  refused("open = [{page = \"a\"}, 3]\n", "a list with one non-table in it");
  refused("tz = \"Europe/London\"\ndefault = \"home\"\n[open.a]\npage = \"a\"\n", "the file's other keys are not kept when open is refused");
  file = refused("[[open]]\npage = \"a\"\n[open.b]\npage = \"b\"\n", "[[open]] and then [open.b]");
  Check(file.error_line == 3 && file.error_column == 1, "with the place of the second form: " + std::to_string(file.error_line));
  refused("[[open]]\npage = \"a\"\n[open.b.c]\npage = \"b\"\n", "a deeper table after [[open]]");
  refused("[[open]]\npage = \"a\"\n[[open.b]]\npage = \"b\"\n", "an array of tables under an [[open]]");
  refused("[[open]]\npage = \"a\"\nnote = {x = 1}\n", "an entry with an inline table in it");
  refused("open = [{page = \"a\", days = [[{x = 1}]]}, {page = \"b\"}]\n", "a table two levels down in an entry does not let the other entry load");
  refused("open = [{page = \"a\"}, {page = \"b\", days = [[[{x = 1}]]]}]\n", "a table three levels down");
  refused("open = [{page = \"a\", days = [\"mon\", [\"tue\", {x = 1}]]}]\n", "a table in a list in a list");
  refused("[[open]]\npage = \"a\"\n[[open]]\npage = \"b\"\n[open.c.d]\npage = \"c\"\n", "a table made by a deeper header after the entries");
  file = ReadPagesFile("open = [{page = \"a\", days = [[\"mon\"]]}]\n");
  Check(file.ok && file.entries.empty() && file.warnings.size() == 1, "a list in a list with no table is an entry's own mistake, not a refusal of the file: " + file.error + Joined(file.warnings));
  // A refusal says so plainly, and does not claim that the old schedule was kept (this function keeps nothing).
  file = ReadPagesFile("open = 5\n");
  Check(!file.ok && Has(file.error, "The whole file is rejected") && Has(file.error, "when Crescent reads pages.toml, it keeps using the schedule it had") && !Has(file.error, "stays"), "the refusal's words: " + file.error);
  file = ReadPagesFile("[[open]\n");
  Check(!file.ok && Has(file.error, "The whole file is rejected"), "a file that does not parse is rejected in the same words: " + file.error);
  file = ReadPagesFile(std::string(70 * 1024, '#'));
  Check(!file.ok && Has(file.error, "larger than 64 KiB") && Has(file.error, "rejected"), "and so is one that is too large");
  refused("[open.b]\npage = \"b\"\n[[open]]\npage = \"a\"\n", "[open.b] and then [[open]]");
  refused("[ open . b ]\npage = \"b\"\n[[ open ]]\npage = \"a\"\n", "spaces in the headers");
  refused("[[\"open\"]]\npage = \"a\"\n[\"open\".b]\npage = \"b\"\n", "quotes in the headers");
  // The text scanner and the parser can disagree, so the scanner decides nothing.
  refused("\xEF\xBB\xBF[[open]]\npage = \"a\"\n[open.b]\npage = \"b\"\n", "a byte order mark before [[open]] does not hide the first header");
  refused("[[\"\\u006fpen\"]]\npage = \"a\"\n[open.b]\npage = \"b\"\n", "an escaped name for open");
  refused("[[\"\\u006fpen\"]]\npage = \"a\"\n[\"\\u006fpen\".b]\npage = \"b\"\n", "an escaped name in both");
  file = ReadPagesFile("[[open]]\npage = \"a\"\n[\"open.b\"]\npage = \"b\"\n");
  Check(file.ok && file.entries.size() == 1 && file.warnings.size() == 1 && Has(file.warnings[0], "unknown key"), "[\"open.b\"] is one quoted key, not a second form: " + file.error + Joined(file.warnings));
  file = ReadPagesFile("[\"open.b\"]\npage = \"b\"\n[[open]]\npage = \"a\"\n");
  Check(file.ok && file.entries.size() == 1 && file.entries[0].page == "a", "the quoted key before [[open]]: " + file.error);
  file = ReadPagesFile("\"open.b\".page = \"b\"\n");
  Check(file.ok && file.entries.empty(), "a quoted dotted key alone is a key like any other: " + file.error);
  file = ReadPagesFile("# [open.x] is only a comment\n[[open]]\npage = \"a\"\nnote = \"\"\"\n[open.y]\n\"\"\"\n");
  Check(file.ok && file.entries.empty() && file.warnings.size() == 1, "a header inside a comment or a string is not a second form: " + file.error + Joined(file.warnings));
  file = ReadPagesFile("[[open]]\npage = \"a\"\nnote = \"\"\"\n\\\"\"\"\n[open.y]\n\"\"\"\n");
  Check(file.ok && file.entries.empty() && file.warnings.size() == 1, "an escaped quote in a multi-line string does not expose a fake header: " + file.error + Joined(file.warnings));
  file = ReadPagesFile("[[open]]\npage = \"a\"\nnote = \"\"\"\n\\\"\\\"\\\"\n[open.y]\n\"\"\"\n[[open]]\npage = \"b\"\n");
  Check(file.ok && file.entries.size() == 1 && file.entries[0].page == "b", "three escaped quotes in a row are not a close: " + file.error + Joined(file.warnings));
  // An escaped name is not decoded by the scan, so when the scan and the parser disagree about the entries no place is given, rather than another entry's.
  file = ReadPagesFile("[[\"\\u006fpen\"]]\npage = \"a\"\nfrom = \"x\"\n[[open]]\npage = \"b\"\n");
  Check(file.ok && file.entries.size() == 1 && file.warnings.size() == 1 && Has(file.warnings[0], "open #1: from must be") && !Has(file.warnings[0], "(line"),
        "a bad entry under an escaped header has no place, and not the next entry's: " + Joined(file.warnings));
  file = ReadPagesFile("[[open]]\npage = \"a\"\nfrom = \"x\"\n[[\"\\u006fpen\"]]\npage = \"b\"\n");
  Check(file.ok && file.warnings.size() == 1 && !Has(file.warnings[0], "(line"), "and the same when the escaped one comes second: " + Joined(file.warnings));
  file = ReadPagesFile("[[open]]\npage = \"a\"\nfrom = \"x\"\n[[open]]\npage = \"b\"\n");
  Check(file.ok && file.warnings.size() == 1 && Has(file.warnings[0], "(line 3, column 1)"), "a file with no escape keeps its places: " + Joined(file.warnings));
  file = ReadPagesFile("[[open]]\npage = \"a\"\n\"fr\\u006fm\" = \"x\"\n");
  Check(file.ok && file.warnings.size() == 1 && Has(file.warnings[0], "open #1: from must be") && !Has(file.warnings[0], "(line"), "an escaped key is not placed by a guess: " + Joined(file.warnings));
  // The places are a best effort from the scan of the lines, and the scan knows a byte order mark and an escaped quote in a multi-line string too.
  file = ReadPagesFile("\xEF\xBB\xBF[open.b]\npage = \"b\"\n");
  Check(!file.ok && file.error_line == 1 && file.error_column == 1, "a byte order mark does not move the first header: " + std::to_string(file.error_line) + ":" + std::to_string(file.error_column));
  file = ReadPagesFile("[[open]]\npage = \"a\"\nnote = \"\"\"\n\\\"\"\"\n[[open]]\n\"\"\"\n[[open]]\npage = \"b\"\nfrom = \"x\"\n");
  Check(file.ok && file.warnings.size() == 2 && Has(file.warnings[1], "open #2: from must be") && Has(file.warnings[1], "(line 9, column 1)"),
        "a header-like line in a multi-line string with an escaped quote is not a header: " + Joined(file.warnings));
  // The shapes that are read.
  file = ReadPagesFile("[[open]]\npage = \"a\"\n[[open]]\npage = \"b\"\n");
  Check(file.ok && file.entries.size() == 2, "[[open]] alone");
  file = ReadPagesFile("open = [{page = \"a\"}, {page = \"b\", days = \"sat\"}]\n");
  Check(file.ok && file.warnings.empty() && file.entries.size() == 2, "a list of inline tables is the same value as [[open]]: " + file.error + Joined(file.warnings));
  file = ReadPagesFile("open = []\n");
  Check(file.ok && file.entries.empty() && file.warnings.empty(), "an empty list is no entries");
  file = ReadPagesFile("tz = \"local\"\n");
  Check(file.ok && file.entries.empty(), "no open at all");

  // 64 entries.
  std::string text;
  for (int i = 0; i < 66; ++i) text += "[[open]]\npage = \"p" + std::to_string(i) + "\"\n";
  file = ReadPagesFile(text);
  Check(file.ok && file.entries.size() == kMaxOpenEntries && file.warnings.size() == 2 && Has(file.warnings[0], "open #65: at most 64 entries are used; this one is ignored"), "at most 64 entries");
  text = "[[open]]\npage = 3\n";
  for (int i = 0; i < 64; ++i) text += "[[open]]\npage = \"p" + std::to_string(i) + "\"\n";
  file = ReadPagesFile(text);
  Check(file.entries.size() == 64 && file.warnings.size() == 1, "an entry that is left out does not use up the limit");
  // Warnings are cut at 20.
  text.clear();
  for (int i = 0; i < 30; ++i) text += "[[open]]\npage = 3\n";
  file = ReadPagesFile(text);
  Check(file.warnings.size() == kMaxScheduleWarnings && file.more_warnings == 10, "20 warnings and the count of the rest");
}

// ---- The schedule ----

const TestZone kTokyo = Fixed(32400);

void Weekdays() {
  g_section = "schedule: days and times";
  const PagesSchedule file = Sched("[[open]]\npage = \"morning\"\ndays = \"mon-fri\"\nfrom = \"06:00\"\nto = \"11:00\"\n[[open]]\npage = \"weekend\"\ndays = \"sat-sun\"\n");
  const auto at = [&](int day, int hour, int minute, int second) { return At(kTokyo, {2026, 12, day, hour, minute, second}); };  // December 2026: the 21st is a Monday
  Expect(file, kTokyo, at(21, 5, 59, 59), "", at(21, 6, 0, 0), "Monday just before 06:00");
  Expect(file, kTokyo, at(21, 6, 0, 0), "morning", at(21, 11, 0, 0), "Monday at 06:00: from is included");
  Expect(file, kTokyo, at(21, 10, 59, 59), "morning", at(21, 11, 0, 0), "Monday just before 11:00");
  Expect(file, kTokyo, at(21, 11, 0, 0), "", at(22, 6, 0, 0), "Monday at 11:00: to is not included");
  Expect(file, kTokyo, at(21, 0, 0, 0), "", at(21, 6, 0, 0), "Monday at midnight");
  Expect(file, kTokyo, at(21, 23, 59, 59), "", at(22, 6, 0, 0), "Monday at the end of the day");
  Expect(file, kTokyo, at(25, 11, 0, 0), "", at(26, 0, 0, 0), "Friday at 11:00 waits for Saturday");
  Expect(file, kTokyo, at(26, 0, 0, 0), "weekend", at(28, 0, 0, 0), "Saturday at midnight");
  Expect(file, kTokyo, at(26, 12, 0, 0), "weekend", at(28, 0, 0, 0), "Saturday noon: the weekend ends at Monday's midnight");
  Expect(file, kTokyo, at(27, 23, 59, 59), "weekend", at(28, 0, 0, 0), "Sunday at the end of the day");
  Expect(file, kTokyo, at(28, 0, 0, 0), "", at(28, 6, 0, 0), "Monday at midnight again");
  const ScheduleAnswer answer = Ask(file, kTokyo, at(21, 7, 30, 0));
  Check(answer.why == ScheduleWhy::kEntry && answer.entry == 0 && answer.skipped.empty() && answer.problem.empty() && answer.local.weekday == 0 && answer.local.hour == 7 && answer.local.minute == 30 &&
            answer.local.date == CivilDate{2026, 12, 21},
        "the answer says which entry and the local time");
  Check(Ask(file, kTokyo, at(21, 12, 0, 0)).why == ScheduleWhy::kNothing, "nothing matched");

  // No entry: always Crescent's own start page, and it never changes.
  Expect(Sched(""), kTokyo, at(21, 7, 0, 0), "", std::nullopt, "no entries");
  // All day, every day.
  Expect(Sched("[[open]]\npage = \"a\"\n"), kTokyo, at(21, 7, 0, 0), "a", std::nullopt, "an entry with no day and no time never changes");
  // One day of the week: the answer changes at the next midnight that starts or ends it.
  const PagesSchedule sunday = Sched("[[open]]\npage = \"a\"\ndays = \"sun\"\n");
  Expect(sunday, kTokyo, at(21, 7, 0, 0), "", at(27, 0, 0, 0), "Monday, with a Sunday rule: six days ahead");
  Expect(sunday, kTokyo, at(27, 12, 0, 0), "a", at(28, 0, 0, 0), "Sunday");
  Expect(sunday, kTokyo, at(27, 0, 0, 0), "a", at(28, 0, 0, 0), "Sunday at midnight");
  Expect(sunday, kTokyo, at(26, 23, 59, 59), "", at(27, 0, 0, 0), "one second before Sunday");

  // from alone runs to midnight; to alone starts at midnight.
  const PagesSchedule from = Sched("[[open]]\npage = \"a\"\nfrom = \"18:00\"\n");
  Expect(from, kTokyo, at(21, 17, 59, 59), "", at(21, 18, 0, 0), "from alone, before");
  Expect(from, kTokyo, at(21, 18, 0, 0), "a", at(22, 0, 0, 0), "from alone, at");
  Expect(from, kTokyo, at(21, 23, 59, 59), "a", at(22, 0, 0, 0), "from alone, to the end of the day");
  Expect(from, kTokyo, at(22, 0, 0, 0), "", at(22, 18, 0, 0), "from alone, the next midnight");
  const PagesSchedule to = Sched("[[open]]\npage = \"a\"\nto = \"09:00\"\n");
  Expect(to, kTokyo, at(21, 0, 0, 0), "a", at(21, 9, 0, 0), "to alone, at midnight");
  Expect(to, kTokyo, at(21, 8, 59, 59), "a", at(21, 9, 0, 0), "to alone, just before");
  Expect(to, kTokyo, at(21, 9, 0, 0), "", at(22, 0, 0, 0), "to alone, at");
  // The whole day as 00:00 to 23:59 leaves the last minute out.
  const PagesSchedule almost = Sched("[[open]]\npage = \"a\"\nfrom = \"00:00\"\nto = \"23:59\"\n");
  Expect(almost, kTokyo, at(21, 23, 58, 59), "a", at(21, 23, 59, 0), "00:00 to 23:59, last minute");
  Expect(almost, kTokyo, at(21, 23, 59, 0), "", at(22, 0, 0, 0), "00:00 to 23:59, the minute left out");
  // A range that wraps the week, a list.
  const PagesSchedule wrap = Sched("[[open]]\npage = \"a\"\ndays = \"fri-mon\"\n");
  Expect(wrap, kTokyo, at(21, 12, 0, 0), "a", at(22, 0, 0, 0), "fri-mon covers Monday");
  Expect(wrap, kTokyo, at(22, 12, 0, 0), "", at(25, 0, 0, 0), "fri-mon leaves Tuesday");
  Expect(wrap, kTokyo, at(25, 12, 0, 0), "a", at(29, 0, 0, 0), "fri-mon starts on Friday and runs to Tuesday's midnight");
  Expect(Sched("[[open]]\npage = \"a\"\ndays = [\"mon\", \"wed-thu\"]\n"), kTokyo, at(23, 1, 0, 0), "a", at(25, 0, 0, 0), "a list: Wednesday and Thursday run together");
  // The same page in two entries that follow one another does not change at the join.
  const PagesSchedule join = Sched("[[open]]\npage = \"a\"\nfrom = \"06:00\"\nto = \"09:00\"\n[[open]]\npage = \"a\"\nfrom = \"09:00\"\nto = \"12:00\"\n");
  Expect(join, kTokyo, at(21, 7, 0, 0), "a", at(21, 12, 0, 0), "two entries for one page join");
  Expect(join, kTokyo, at(21, 9, 0, 0), "a", at(21, 12, 0, 0), "at the join");
}

void PastMidnight() {
  g_section = "schedule: past midnight";
  const PagesSchedule file = Sched("[[open]]\npage = \"late\"\ndays = [\"mon\", \"wed\"]\nfrom = \"22:00\"\nto = \"02:00\"\n");
  const auto at = [&](int day, int hour, int minute, int second) { return At(kTokyo, {2026, 12, day, hour, minute, second}); };  // the 21st is a Monday
  Expect(file, kTokyo, at(21, 21, 59, 59), "", at(21, 22, 0, 0), "Monday before 22:00");
  Expect(file, kTokyo, at(21, 22, 0, 0), "late", at(22, 2, 0, 0), "Monday at 22:00: it runs into Tuesday");
  Expect(file, kTokyo, at(21, 23, 59, 59), "late", at(22, 2, 0, 0), "Monday at the end of the day");
  Expect(file, kTokyo, at(22, 0, 0, 0), "late", at(22, 2, 0, 0), "Tuesday at midnight: it belongs to Monday");
  Expect(file, kTokyo, at(22, 1, 59, 59), "late", at(22, 2, 0, 0), "Tuesday just before 02:00");
  Expect(file, kTokyo, at(22, 2, 0, 0), "", at(23, 22, 0, 0), "Tuesday at 02:00: to is not included");
  Expect(file, kTokyo, at(22, 22, 0, 0), "", at(23, 22, 0, 0), "Tuesday at 22:00: Tuesday is not a day of the rule");
  Expect(file, kTokyo, at(23, 1, 0, 0), "", at(23, 22, 0, 0), "Wednesday at 01:00: Tuesday is not a day of the rule");
  Expect(file, kTokyo, at(23, 22, 0, 0), "late", at(24, 2, 0, 0), "Wednesday at 22:00");
  Expect(file, kTokyo, at(24, 1, 30, 0), "late", at(24, 2, 0, 0), "Thursday at 01:30 belongs to Wednesday");
  Expect(file, kTokyo, at(24, 2, 0, 0), "", at(28, 22, 0, 0), "Thursday at 02:00: nothing until next Monday");
  Expect(file, kTokyo, at(21, 1, 0, 0), "", at(21, 22, 0, 0), "Monday at 01:00: Sunday is not a day of the rule");
  // Sunday's run into Monday.
  const PagesSchedule sunday = Sched("[[open]]\npage = \"late\"\ndays = \"sun\"\nfrom = \"23:00\"\nto = \"01:00\"\n");
  Expect(sunday, kTokyo, at(21, 0, 30, 0), "late", at(21, 1, 0, 0), "Monday at 00:30 belongs to Sunday (the week wraps)");
  Expect(sunday, kTokyo, at(27, 23, 30, 0), "late", at(28, 1, 0, 0), "Sunday at 23:30");
  // Until midnight.
  const PagesSchedule eve = Sched("[[open]]\npage = \"eve\"\nfrom = \"22:00\"\nto = \"00:00\"\n");
  Expect(eve, kTokyo, at(21, 21, 59, 59), "", at(21, 22, 0, 0), "to = 00:00: before");
  Expect(eve, kTokyo, at(21, 23, 59, 59), "eve", at(22, 0, 0, 0), "to = 00:00: the last second");
  Expect(eve, kTokyo, at(22, 0, 0, 0), "", at(22, 22, 0, 0), "to = 00:00: midnight is not included");
  // Over a year's end and a leap day.
  Expect(Sched("[[open]]\npage = \"ny\"\nfrom = \"23:00\"\nto = \"01:00\"\n"), kTokyo, At(kTokyo, {2026, 12, 31, 23, 30, 0}), "ny", At(kTokyo, {2027, 1, 1, 1, 0, 0}), "New Year's Eve");
  Expect(Sched("[[open]]\npage = \"leap\"\nfrom = \"23:00\"\nto = \"01:00\"\n"), kTokyo, At(kTokyo, {2028, 2, 28, 23, 30, 0}), "leap", At(kTokyo, {2028, 2, 29, 1, 0, 0}), "the night into a leap day");
  Expect(Sched("[[open]]\npage = \"leap\"\nfrom = \"23:00\"\nto = \"01:00\"\n"), kTokyo, At(kTokyo, {2027, 2, 28, 23, 30, 0}), "leap", At(kTokyo, {2027, 3, 1, 1, 0, 0}), "the night into March in a year with no leap day");
}

void Overlaps() {
  g_section = "schedule: overlaps and skips";
  const auto at = [&](int hour, int minute) { return At(kTokyo, {2026, 12, 21, hour, minute, 0}); };
  const PagesSchedule overlap = Sched("[[open]]\npage = \"a\"\nfrom = \"06:00\"\nto = \"09:00\"\n[[open]]\npage = \"b\"\nfrom = \"08:00\"\nto = \"12:00\"\n");
  Expect(overlap, kTokyo, at(7, 0), "a", at(9, 0), "only the first");
  Expect(overlap, kTokyo, at(8, 30), "a", at(9, 0), "both: the first wins, and the second takes over when it ends");
  Expect(overlap, kTokyo, at(9, 0), "b", at(12, 0), "only the second");
  ScheduleAnswer answer = Ask(overlap, kTokyo, at(8, 30));
  Check(answer.why == ScheduleWhy::kEntry && answer.entry == 0, "the first entry in the file");
  // The more specific entry does not win just for being later in the file or shorter.
  const PagesSchedule broad = Sched("[[open]]\npage = \"broad\"\n[[open]]\npage = \"narrow\"\nfrom = \"08:00\"\nto = \"09:00\"\n");
  Expect(broad, kTokyo, at(8, 30), "broad", std::nullopt, "an entry above hides every one below it");

  // Skipped: a page that cannot be shown.
  Expect(overlap, kTokyo, at(7, 0), "", at(8, 0), "a is skipped; b is not yet", ScheduleEvent::kNewTab, {"a"});
  answer = Ask(overlap, kTokyo, at(7, 0), ScheduleEvent::kNewTab, {"a"});
  Check(answer.why == ScheduleWhy::kNothing && answer.skipped == std::vector<size_t>({0}), "the skipped entry is named");
  answer = Ask(overlap, kTokyo, at(8, 30), ScheduleEvent::kNewTab, {"a"});
  Check(answer.why == ScheduleWhy::kEntry && answer.page == "b" && answer.entry == 1 && answer.skipped == std::vector<size_t>({0}), "the next matching entry is tried");
  Expect(overlap, kTokyo, at(8, 30), "b", at(12, 0), "b to its end: a's end changes nothing", ScheduleEvent::kNewTab, {"a"});
  Expect(overlap, kTokyo, at(8, 30), "a", at(9, 0), "b is skipped: a, then nothing", ScheduleEvent::kNewTab, {"b"});
  Expect(overlap, kTokyo, at(9, 30), "", std::nullopt, "everything is skipped: nothing, and it does not change", ScheduleEvent::kNewTab, {"a", "b"});
  // A mod's page is skipped by its whole name.
  const PagesSchedule mod = Sched("[[open]]\npage = \"mod:alex.dashboard\"\n[[open]]\npage = \"home\"\n");
  Expect(mod, kTokyo, at(7, 0), "mod:alex.dashboard", std::nullopt, "a mod's page");
  Expect(mod, kTokyo, at(7, 0), "home", std::nullopt, "a mod's page that is off", ScheduleEvent::kNewTab, {"mod:alex.dashboard"});
  Expect(mod, kTokyo, at(7, 0), "mod:alex.dashboard", std::nullopt, "another page that is off changes nothing", ScheduleEvent::kNewTab, {"home"});
  Expect(mod, kTokyo, at(7, 0), "mod:alex.dashboard", std::nullopt, "a page named like the mod's id only", ScheduleEvent::kNewTab, {"alex.dashboard"});

  // The page that is Crescent's own start page can always be shown.
  const PagesSchedule blank = Sched("[[open]]\npage = \"\"\ndays = \"sat\"\n[[open]]\npage = \"weekend\"\ndays = \"sat-sun\"\n");
  const int64_t saturday = At(kTokyo, {2026, 12, 26, 12, 0, 0});
  Expect(blank, kTokyo, saturday, "", At(kTokyo, {2026, 12, 27, 0, 0, 0}), "an entry for the start page keeps the later entries from taking Saturday");
  answer = Ask(blank, kTokyo, saturday);
  Check(answer.why == ScheduleWhy::kEntry && answer.entry == 0, "that is an entry's answer, not 'nothing'");
  Expect(blank, kTokyo, At(kTokyo, {2026, 12, 27, 12, 0, 0}), "weekend", At(kTokyo, {2026, 12, 28, 0, 0, 0}), "Sunday");

  // default.
  const PagesSchedule with_default = Sched("default = \"home\"\n[[open]]\npage = \"morning\"\nfrom = \"06:00\"\nto = \"11:00\"\n");
  Expect(with_default, kTokyo, at(5, 0), "home", at(6, 0), "default before");
  Expect(with_default, kTokyo, at(7, 0), "morning", at(11, 0), "the entry, and the default after it");
  Expect(with_default, kTokyo, at(12, 0), "home", At(kTokyo, {2026, 12, 22, 6, 0, 0}), "default after");
  Check(Ask(with_default, kTokyo, at(12, 0)).why == ScheduleWhy::kDefault && Ask(with_default, kTokyo, at(7, 0)).why == ScheduleWhy::kEntry, "why: default and entry");
  Expect(with_default, kTokyo, at(12, 0), "", At(kTokyo, {2026, 12, 22, 6, 0, 0}), "default that cannot be shown: nothing, until the entry's next start", ScheduleEvent::kNewTab, {"home"});
  answer = Ask(with_default, kTokyo, at(12, 0), ScheduleEvent::kNewTab, {"home"});
  Check(answer.why == ScheduleWhy::kNothing, "Crescent's own start page when the default cannot be shown");
  Expect(with_default, kTokyo, at(7, 0), "", std::nullopt, "the entry and the default are both skipped: nothing at all", ScheduleEvent::kNewTab, {"morning", "home"});
  Expect(Sched("default = \"mod:alex.dash\"\n"), kTokyo, at(7, 0), "mod:alex.dash", std::nullopt, "a mod's page as default");
  // A file that was not read answers as an empty one.
  const PagesSchedule broken = ReadPagesFile("tz = \n");
  Expect(broken, kTokyo, at(7, 0), "", std::nullopt, "a schedule that was not read");
}

void Events() {
  g_section = "schedule: launch and new tab";
  const PagesSchedule file = Sched("[[open]]\npage = \"a\"\non = [\"new_tab\"]\n[[open]]\npage = \"b\"\non = [\"launch\"]\n");
  const int64_t now = At(kTokyo, {2026, 12, 21, 7, 0, 0});
  Expect(file, kTokyo, now, "a", std::nullopt, "a new tab", ScheduleEvent::kNewTab);
  Expect(file, kTokyo, now, "b", std::nullopt, "a launch", ScheduleEvent::kLaunch);
  const PagesSchedule both = Sched("[[open]]\npage = \"a\"\n");
  Expect(both, kTokyo, now, "a", std::nullopt, "no on: a launch", ScheduleEvent::kLaunch);
  Expect(both, kTokyo, now, "a", std::nullopt, "no on: a new tab", ScheduleEvent::kNewTab);
  const PagesSchedule only_launch = Sched("[[open]]\npage = \"a\"\non = [\"launch\"]\nfrom = \"06:00\"\nto = \"09:00\"\n");
  Expect(only_launch, kTokyo, now, "", std::nullopt, "an entry for launch is no answer for a new tab: it never changes for new tabs", ScheduleEvent::kNewTab);
  Expect(only_launch, kTokyo, now, "a", At(kTokyo, {2026, 12, 21, 9, 0, 0}), "and it is for a launch", ScheduleEvent::kLaunch);

  // Private and Guest windows, and safe mode, always get Crescent's own start page.
  const PagesSchedule always = Sched("default = \"home\"\n[[open]]\npage = \"a\"\n");
  ScheduleAnswer answer = Ask(always, kTokyo, now, ScheduleEvent::kNewTab, {}, true, false);
  Check(answer.why == ScheduleWhy::kRestricted && answer.page.empty() && !answer.next_change && answer.entry == 0 && answer.skipped.empty(), "a private window");
  answer = Ask(always, kTokyo, now, ScheduleEvent::kLaunch, {}, false, true);
  Check(answer.why == ScheduleWhy::kRestricted && answer.page.empty() && !answer.next_change, "safe mode");
  answer = Ask(always, kTokyo, now, ScheduleEvent::kNewTab, {}, true, true);
  Check(answer.why == ScheduleWhy::kRestricted, "both");
  answer = Ask(always, kTokyo, now);
  Check(answer.page == "a" && answer.why == ScheduleWhy::kEntry, "and neither is the normal case");
  answer = Ask(Sched("[[open]]\npage = \"a\"\nfrom = \"06:00\"\nto = \"09:00\"\n"), kTokyo, now, ScheduleEvent::kNewTab, {}, true, false);
  Check(answer.local.hour == 7 && !answer.next_change, "the local time is still said, and nothing changes");
}

void BadInput() {
  g_section = "schedule: bad data";
  const PagesSchedule file = Sched("[[open]]\npage = \"a\"\n");
  ScheduleInputs inputs;
  inputs.now = Utc(2026, 12, 21);
  ScheduleAnswer answer = AnswerSchedule(file, inputs);
  Check(answer.why == ScheduleWhy::kEntry && answer.page == "a", "a zone with no change and offset 0 is fine");
  inputs.zone.offset = 86400;
  answer = AnswerSchedule(file, inputs);
  Check(answer.why == ScheduleWhy::kBadZone && answer.page.empty() && Has(answer.problem, "a day or more") && !answer.next_change, "an offset of a day");
  inputs.zone.offset = 0;
  inputs.zone.changes = {{inputs.now, 3600}};
  answer = AnswerSchedule(file, inputs);
  Check(answer.why == ScheduleWhy::kBadZone && Has(answer.problem, "not after the present"), "a change at now");
  inputs.zone.changes = {{inputs.now + 100, 3600}, {inputs.now + 50, 0}};
  answer = AnswerSchedule(file, inputs);
  Check(answer.why == ScheduleWhy::kBadZone && Has(answer.problem, "not in order"), "changes out of order");
  inputs.zone.changes = {{inputs.now + kScheduleHorizonSeconds + 1, 3600}};
  answer = AnswerSchedule(file, inputs);
  Check(answer.why == ScheduleWhy::kBadZone, "a change past the horizon");
  inputs.zone.changes.clear();
  for (const int64_t now : {int64_t{-1}, int64_t{-100000000}, kMaxScheduleInstant + 1, INT64_MAX, INT64_MIN}) {
    inputs.now = now;
    answer = AnswerSchedule(file, inputs);
    Check(answer.why == ScheduleWhy::kBadZone && Has(answer.problem, "outside the years 1970 to 9999") && answer.check_again_by == now, "a time outside the years: " + std::to_string(now));
  }
  // Both ends of the years are inside: the first second and the last.
  for (const int64_t now : {int64_t{0}, int64_t{1}, kMaxScheduleInstant - kScheduleHorizonSeconds - 86400, kMaxScheduleInstant - kScheduleHorizonSeconds, kMaxScheduleInstant - 86400,
                            kMaxScheduleInstant - 1, kMaxScheduleInstant}) {
    inputs.now = now;
    answer = AnswerSchedule(file, inputs);
    Check(answer.why == ScheduleWhy::kEntry && answer.page == "a", "a time near an end of the years is answered: " + std::to_string(now));
  }
  // A bad zone says so even for a private window: it is the caller's mistake to find.
  inputs.now = Utc(2026, 12, 21);
  inputs.zone.offset = 90000;
  inputs.private_window = true;
  Check(AnswerSchedule(file, inputs).why == ScheduleWhy::kBadZone, "a bad zone is said for a private window too");
}

// ---- Daylight saving ----

void DaylightSaving() {
  g_section = "daylight saving";
  const TestZone ny = NewYork();
  const auto z = [](int64_t year, int month, int day, int hour, int minute, int second = 0) { return Utc(year, month, day, hour, minute, second); };

  // Spring forward in New York: at 07:00Z the clock goes from 01:59:59 EST to 03:00:00 EDT. 02:00 to 03:00 does not exist.
  const PagesSchedule gap = Sched("[[open]]\npage = \"gap\"\nfrom = \"02:00\"\nto = \"03:00\"\n");
  bool never = true;
  for (int64_t t = z(2026, 3, 8, 5, 0); t < z(2026, 3, 8, 10, 0); t += 60) never = never && Ask(gap, ny, t).page.empty();
  Check(never, "an hour that does not exist matches nothing, minute by minute");
  Expect(gap, ny, z(2026, 3, 7, 6, 59, 59), "", z(2026, 3, 7, 7, 0), "the day before: it is 01:59:59");
  Expect(gap, ny, z(2026, 3, 7, 7, 0), "gap", z(2026, 3, 7, 8, 0), "the day before: 02:00 EST exists");
  Expect(gap, ny, z(2026, 3, 8, 5, 0), "", z(2026, 3, 9, 6, 0), "on the day: the next 02:00 is on Monday, 06:00Z in EDT");
  Expect(gap, ny, z(2026, 3, 9, 6, 0), "gap", z(2026, 3, 9, 7, 0), "Monday at 02:00 EDT");
  // A rule from 01:30 to 03:30 spans the gap: nothing changes at the jump.
  const PagesSchedule span = Sched("[[open]]\npage = \"span\"\nfrom = \"01:30\"\nto = \"03:30\"\n");
  Expect(span, ny, z(2026, 3, 8, 6, 30), "span", z(2026, 3, 8, 7, 30), "01:30 EST to 03:30 EDT is one hour");
  Expect(span, ny, z(2026, 3, 8, 6, 59, 59), "span", z(2026, 3, 8, 7, 30), "just before the jump");
  Expect(span, ny, z(2026, 3, 8, 7, 0), "span", z(2026, 3, 8, 7, 30), "just after the jump");
  Expect(span, ny, z(2026, 3, 8, 7, 30), "", z(2026, 3, 9, 5, 30), "the end, and the next day's start (01:30 EDT is 05:30Z)");
  // A rule that starts inside the gap starts when the clock jumps over it.
  const PagesSchedule after = Sched("[[open]]\npage = \"after\"\nfrom = \"02:30\"\nto = \"04:00\"\n");
  Expect(after, ny, z(2026, 3, 8, 6, 0), "", z(2026, 3, 8, 7, 0), "a rule that starts in the gap starts at the jump");
  Expect(after, ny, z(2026, 3, 8, 6, 59, 59), "", z(2026, 3, 8, 7, 0), "one second before");
  Expect(after, ny, z(2026, 3, 8, 7, 0), "after", z(2026, 3, 8, 8, 0), "at the jump: 03:00 EDT is after 02:30");
  Expect(after, ny, z(2026, 3, 8, 8, 0), "", z(2026, 3, 9, 6, 30), "it ends at 04:00 EDT");
  // A rule that ends inside the gap ends at the jump.
  const PagesSchedule before = Sched("[[open]]\npage = \"before\"\nfrom = \"01:00\"\nto = \"02:30\"\n");
  Expect(before, ny, z(2026, 3, 8, 6, 0), "before", z(2026, 3, 8, 7, 0), "a rule that ends in the gap ends at the jump");
  Expect(before, ny, z(2026, 3, 8, 7, 0), "", z(2026, 3, 9, 5, 0), "after the jump");

  // Fall back: at 06:00Z the clock goes from 01:59:59 EDT back to 01:00:00 EST. 01:00 to 02:00 happens twice.
  const PagesSchedule twice = Sched("[[open]]\npage = \"twice\"\nfrom = \"01:30\"\nto = \"02:00\"\n");
  Expect(twice, ny, z(2026, 11, 1, 5, 30), "twice", z(2026, 11, 1, 6, 0), "the first 01:30 (EDT): it ends when the clock goes back to 01:00");
  Expect(twice, ny, z(2026, 11, 1, 5, 59, 59), "twice", z(2026, 11, 1, 6, 0), "the first 01:59:59");
  Expect(twice, ny, z(2026, 11, 1, 6, 0), "", z(2026, 11, 1, 6, 30), "01:00 EST");
  Expect(twice, ny, z(2026, 11, 1, 6, 29, 59), "", z(2026, 11, 1, 6, 30), "01:29:59 EST");
  Expect(twice, ny, z(2026, 11, 1, 6, 30), "twice", z(2026, 11, 1, 7, 0), "the second 01:30 (EST): it matches again");
  Expect(twice, ny, z(2026, 11, 1, 6, 59, 59), "twice", z(2026, 11, 1, 7, 0), "the second 01:59:59");
  Expect(twice, ny, z(2026, 11, 1, 7, 0), "", z(2026, 11, 2, 6, 30), "02:00 EST: the next 01:30 is Monday, 06:30Z in EST");
  // A rule over the whole repeated hour is one run of two hours.
  const PagesSchedule hour = Sched("[[open]]\npage = \"hour\"\nfrom = \"01:00\"\nto = \"02:00\"\n");
  Expect(hour, ny, z(2026, 11, 1, 5, 0), "hour", z(2026, 11, 1, 7, 0), "01:00 EDT to 02:00 EST: it matches both times, and nothing changes at the jump");
  Expect(hour, ny, z(2026, 11, 1, 6, 0), "hour", z(2026, 11, 1, 7, 0), "at the jump");
  // A rule before it that ends in the repeated hour ends twice? No: it ends once, the first time the clock reaches it, and comes back if the clock goes back before it.
  const PagesSchedule early = Sched("[[open]]\npage = \"early\"\nfrom = \"00:30\"\nto = \"01:30\"\n");
  Expect(early, ny, z(2026, 11, 1, 4, 30), "early", z(2026, 11, 1, 5, 30), "00:30 EDT to 01:30 EDT");
  Expect(early, ny, z(2026, 11, 1, 5, 30), "", z(2026, 11, 1, 6, 0), "at 01:30 EDT it stops, and when the clock goes back to 01:00 it matches again");
  Expect(early, ny, z(2026, 11, 1, 6, 0), "early", z(2026, 11, 1, 6, 30), "01:00 EST: the rule matches again until 01:30 EST");
  Expect(early, ny, z(2026, 11, 1, 6, 30), "", z(2026, 11, 2, 5, 30), "01:30 EST: over until Monday's 00:30 (05:30Z)");
  // A day is 23 or 25 hours long.
  const PagesSchedule sunday = Sched("[[open]]\npage = \"sunday\"\ndays = \"sun\"\n");
  Expect(sunday, ny, z(2026, 3, 8, 12, 0), "sunday", z(2026, 3, 9, 4, 0), "Sunday March 8 is 23 hours (05:00Z to 04:00Z)");
  Expect(sunday, ny, z(2026, 11, 1, 12, 0), "sunday", z(2026, 11, 2, 5, 0), "Sunday November 1 is 25 hours (04:00Z to 05:00Z)");
  Expect(sunday, ny, z(2026, 3, 8, 4, 59, 59), "", z(2026, 3, 8, 5, 0), "Saturday's last second in EST");
  // The weekday is the zone's, not UTC's.
  Check(Ask(sunday, ny, z(2026, 3, 9, 3, 0)).page == "sunday", "03:00Z on Monday is still Sunday evening in New York");
  Check(Ask(sunday, ny, z(2026, 3, 9, 4, 0)).page.empty(), "04:00Z on Monday is Monday in New York");

  // London, east of Greenwich: 01:00Z on March 29, 01:00 GMT goes to 02:00 BST. The hour from 01:00 to 02:00 does not exist.
  const TestZone london = London();
  const PagesSchedule london_rule = Sched("[[open]]\npage = \"l\"\nfrom = \"01:30\"\nto = \"02:30\"\n");
  Expect(london_rule, london, z(2026, 3, 29, 0, 30), "", z(2026, 3, 29, 1, 0), "London: 01:30 does not exist, the rule starts at the jump");
  Expect(london_rule, london, z(2026, 3, 29, 1, 0), "l", z(2026, 3, 29, 1, 30), "London: at the jump it is 02:00 BST");
  Expect(london_rule, london, z(2026, 3, 29, 1, 30), "", z(2026, 3, 30, 0, 30), "London: the next 01:30 is Monday, in BST that is 00:30Z");
  // October 25: 02:00 BST goes back to 01:00 GMT.
  Expect(london_rule, london, z(2026, 10, 24, 23, 30), "", z(2026, 10, 25, 0, 30), "London: October 25, 01:30 BST");
  Expect(london_rule, london, z(2026, 10, 25, 0, 30), "l", z(2026, 10, 25, 1, 0), "London: 01:30 BST, until the clock goes back");
  Expect(london_rule, london, z(2026, 10, 25, 1, 0), "", z(2026, 10, 25, 1, 30), "London: 01:00 GMT");
  Expect(london_rule, london, z(2026, 10, 25, 1, 30), "l", z(2026, 10, 25, 2, 30), "London: 01:30 GMT, the second time");
  Expect(london_rule, london, z(2026, 10, 25, 2, 30), "", z(2026, 10, 26, 1, 30), "London: and then Monday");

  // Sydney, in the south: summer time starts in October and ends in April, the other way round. April 5: 03:00 AEDT goes back to 02:00 AEST.
  const TestZone sydney = Sydney();
  const PagesSchedule sydney_rule = Sched("[[open]]\npage = \"s\"\nfrom = \"02:30\"\nto = \"03:00\"\n");
  Expect(sydney_rule, sydney, z(2026, 4, 4, 15, 30), "s", z(2026, 4, 4, 16, 0), "Sydney: 02:30 AEDT, until the clock goes back to 02:00");
  Expect(sydney_rule, sydney, z(2026, 4, 4, 16, 0), "", z(2026, 4, 4, 16, 30), "Sydney: 02:00 AEST");
  Expect(sydney_rule, sydney, z(2026, 4, 4, 16, 30), "s", z(2026, 4, 4, 17, 0), "Sydney: 02:30 AEST, the second time");
  Expect(sydney_rule, sydney, z(2026, 4, 4, 17, 0), "", z(2026, 4, 5, 16, 30), "Sydney: the next day's 02:30 AEST is 16:30Z");
  // October 4: 02:00 AEST goes forward to 03:00 AEDT; 02:00 to 03:00 does not exist.
  const PagesSchedule sydney_gap = Sched("[[open]]\npage = \"g\"\nfrom = \"02:00\"\nto = \"03:00\"\n");
  never = true;
  for (int64_t t = z(2026, 10, 3, 14, 0); t < z(2026, 10, 3, 20, 0); t += 60) never = never && Ask(sydney_gap, sydney, t).page.empty();
  Check(never, "Sydney: the hour that does not exist matches nothing");
  Expect(sydney_gap, sydney, z(2026, 10, 2, 16, 30), "g", z(2026, 10, 2, 17, 0), "Sydney: October 3 at 02:30 AEST is the day before it");
  Expect(sydney_gap, sydney, z(2026, 10, 3, 16, 0), "", z(2026, 10, 4, 15, 0), "Sydney: the next 02:00 is on October 5, 15:00Z the day before, in AEDT");

  // The same schedule in a zone with no daylight saving is not touched by it.
  Expect(twice, Fixed(-18000), z(2026, 11, 1, 6, 30), "twice", z(2026, 11, 1, 7, 0), "a fixed zone: 01:30 once");
  Expect(twice, Fixed(-18000), z(2026, 11, 1, 5, 30), "", z(2026, 11, 1, 6, 30), "a fixed zone: nothing at 05:30Z");

  // The zone's own offset is what the schedule reads, and `tz` is only its name.
  Check(Ask(Sched("tz = \"Asia/Tokyo\"\n[[open]]\npage = \"a\"\nfrom = \"09:00\"\nto = \"10:00\"\n"), Fixed(32400), z(2026, 12, 21, 0, 30)).page == "a", "the caller gives the zone named by tz");
  // Extreme offsets.
  const PagesSchedule friday = Sched("[[open]]\npage = \"fri\"\ndays = \"fri\"\n");
  Check(Ask(friday, Fixed(50400), z(2026, 12, 31, 12, 0)).page == "fri", "Kiritimati (+14:00) is already Friday January 1");
  Check(Ask(friday, Fixed(-43200), z(2026, 12, 31, 12, 0)).page.empty(), "Baker Island (-12:00) is still Thursday");
  Check(Ask(friday, Fixed(-43200), z(2027, 1, 1, 12, 0)).page == "fri" && Ask(friday, Fixed(-43200), z(2027, 1, 1, 12, 0)).local.date == CivilDate{2027, 1, 1}, "Baker Island at noon UTC on Friday");
  Check(Ask(friday, Fixed(86399), z(2026, 12, 31, 0, 0)).local.weekday == 3, "an offset of 23:59:59 east");
  Check(Ask(friday, Fixed(-86399), z(2027, 1, 1, 23, 59, 59)).local.weekday == 4 && Ask(friday, Fixed(-86399), z(2027, 1, 1, 23, 59, 59)).local.second == 0, "an offset of 23:59:59 west");
}

// ---- Against a search, minute by minute ----

// The pages as an independent reader would have them: for each entry the minutes of the week it covers, written out one by one.
struct Oracle {
  struct Entry {
    std::vector<bool> minutes = std::vector<bool>(7 * 1440, false);
    std::string page;
    bool launch = true;
    bool new_tab = true;
  };
  std::vector<Entry> entries;
  std::string default_page;
  explicit Oracle(const PagesSchedule& schedule) : default_page(schedule.default_page) {
    for (const OpenEntry& open : schedule.entries) {
      Entry entry;
      entry.page = open.page;
      entry.launch = open.on_launch;
      entry.new_tab = open.on_new_tab;
      for (int day = 0; day < 7; ++day) {
        if (!(open.days & (1 << day))) continue;
        const int start = open.has_from ? open.from_minute : 0;
        const int end = open.has_to ? open.to_minute : 1440;
        if (end > start) {
          for (int m = start; m < end; ++m) entry.minutes[static_cast<size_t>(day * 1440 + m)] = true;
        } else {
          for (int m = start; m < 1440; ++m) entry.minutes[static_cast<size_t>(day * 1440 + m)] = true;
          for (int m = 0; m < end; ++m) entry.minutes[static_cast<size_t>(((day + 1) % 7) * 1440 + m)] = true;
        }
      }
      entries.push_back(std::move(entry));
    }
  }
  std::string PageAt(const TestZone& zone, int64_t instant, ScheduleEvent event, const std::vector<std::string>& unavailable) const {
    const LocalTime local = LocalTimeOf(instant, zone.OffsetAt(instant));
    const size_t minute = static_cast<size_t>(local.weekday * 1440 + local.hour * 60 + local.minute);
    const auto usable = [&](const std::string& page) { return page.empty() || std::find(unavailable.begin(), unavailable.end(), page) == unavailable.end(); };
    for (const Entry& entry : entries) {
      if (!(event == ScheduleEvent::kLaunch ? entry.launch : entry.new_tab) || !entry.minutes[minute] || !usable(entry.page)) continue;
      return entry.page;
    }
    return usable(default_page) ? default_page : std::string();
  }
};

void AgainstASearch() {
  g_section = "against a search";
  const std::vector<std::string> texts = {
      "[[open]]\npage = \"morning\"\ndays = \"mon-fri\"\nfrom = \"06:00\"\nto = \"11:00\"\n[[open]]\npage = \"weekend\"\ndays = \"sat-sun\"\n",
      "default = \"home\"\n[[open]]\npage = \"late\"\ndays = [\"mon\", \"wed\"]\nfrom = \"22:00\"\nto = \"02:00\"\n[[open]]\npage = \"early\"\nto = \"01:30\"\n",
      "[[open]]\npage = \"a\"\nfrom = \"01:30\"\nto = \"02:30\"\n[[open]]\npage = \"b\"\nfrom = \"02:00\"\nto = \"03:30\"\ndays = \"sun\"\n[[open]]\npage = \"c\"\nfrom = \"23:00\"\nto = \"00:30\"\n",
      "[[open]]\npage = \"\"\ndays = \"sat\"\nfrom = \"10:00\"\nto = \"12:00\"\n[[open]]\npage = \"mod:alex.dash\"\ndays = \"fri-mon\"\n[[open]]\npage = \"x\"\non = [\"launch\"]\n",
      "[[open]]\npage = \"a\"\nfrom = \"00:00\"\nto = \"23:59\"\n[[open]]\npage = \"b\"\nfrom = \"12:00\"\n",
      "[[open]]\npage = \"a\"\ndays = \"sun\"\n[[open]]\npage = \"b\"\ndays = \"sun\"\nfrom = \"01:00\"\nto = \"02:00\"\n",
      "[[open]]\npage = \"a\"\nfrom = \"02:00\"\nto = \"03:00\"\n[[open]]\npage = \"a\"\nfrom = \"03:00\"\nto = \"04:00\"\n[[open]]\npage = \"b\"\nfrom = \"04:00\"\nto = \"05:00\"\ndays = \"mon-fri\"\n",
  };
  const std::vector<std::vector<std::string>> unavailable_sets = {{}, {"a"}, {"morning", "home"}, {"b", "mod:alex.dash"}};
  const std::vector<std::pair<std::string, TestZone>> zones = {{"New York", NewYork()}, {"London", London()}, {"Sydney", Sydney()}, {"Tokyo", Fixed(32400)}, {"Kiritimati", Fixed(50400)}};
  uint64_t seed = 12345;
  const auto next_random = [&]() {
    seed = seed * 6364136223846793005ull + 1442695040888963407ull;
    return seed >> 33;
  };
  size_t samples = 0;
  size_t found = 0;
  for (size_t t = 0; t < texts.size(); ++t) {
    const PagesSchedule schedule = Sched(texts[t]);
    const Oracle oracle(schedule);
    for (const auto& [name, zone] : zones) {
      std::vector<int64_t> starts;
      for (const ZoneChange& change : zone.changes) {
        for (const int64_t delta : {-8 * 86400 - 60, -3 * 86400, -3 * 3600, -60, 0, 60, 3600, 5 * 3600}) starts.push_back(change.at + delta);
      }
      for (int i = 0; i < 6; ++i) starts.push_back(Utc(2026, 1, 1) + static_cast<int64_t>(next_random() % (365 * 1440)) * 60);
      for (const int64_t start : starts) {
        const std::vector<std::string>& unavailable = unavailable_sets[(next_random() % unavailable_sets.size())];
        const ScheduleEvent event = next_random() % 2 ? ScheduleEvent::kLaunch : ScheduleEvent::kNewTab;
        const ScheduleAnswer answer = Ask(schedule, zone, start, event, unavailable);
        const std::string now_page = oracle.PageAt(zone, start, event, unavailable);
        std::optional<int64_t> first;
        for (int64_t probe = start + 60; probe < start + kScheduleHorizonSeconds; probe += 60) {
          if (oracle.PageAt(zone, probe, event, unavailable) != now_page) {
            first = probe;
            break;
          }
        }
        ++samples;
        if (first) ++found;
        const bool same = answer.page == now_page && answer.next_change == first;
        Check(same, "schedule " + std::to_string(t) + " in " + name + " at " + std::to_string(start) + ": page \"" + answer.page + "\" (want \"" + now_page + "\"), next " +
                        (answer.next_change ? std::to_string(*answer.next_change) : std::string("none")) + " (want " + (first ? std::to_string(*first) : std::string("none")) + ")");
      }
    }
  }
  Check(samples > 400 && found > 200, "the search ran over " + std::to_string(samples) + " starts, with a change found in " + std::to_string(found));
}

// ---- Hostile input ----

void Hostile() {
  g_section = "hostile";
  // 64 entries with every boundary different, a zone with 16 changes: still quick, and right.
  std::string text;
  for (int i = 0; i < 64; ++i) {
    char from[8], to[8];
    std::snprintf(from, sizeof from, "%02d:%02d", i % 24, (i * 7) % 60);
    std::snprintf(to, sizeof to, "%02d:%02d", (i + 5) % 24, (i * 11 + 1) % 60);
    text += "[[open]]\npage = \"p" + std::to_string(i) + "\"\nfrom = \"" + from + "\"\nto = \"" + to + "\"\n";
  }
  const PagesSchedule busy = ReadPagesFile(text);
  Check(busy.ok && busy.entries.size() == 64, "64 entries");
  const int64_t now = Utc(2026, 6, 1);
  ScheduleInputs inputs;
  inputs.now = now;
  inputs.zone.offset = 0;
  for (int i = 0; i < 16; ++i) inputs.zone.changes.push_back({now + 3600 * (i + 1) * 11, i % 2 ? 0 : 3600});
  Check(CheckZoneRules(inputs.zone, now).empty(), "16 changes");
  const ScheduleAnswer answer = AnswerSchedule(busy, inputs);
  Check(answer.why != ScheduleWhy::kBadZone && answer.next_change.has_value(), "a busy schedule in a busy zone answers");

  // Hostile files.
  Check(!ReadPagesFile(Repeated("[", 200)).ok, "brackets");
  Check(!ReadPagesFile("open = " + Repeated("[", 200) + Repeated("]", 200)).ok, "arrays nested 200 deep");
  Check(!ReadPagesFile("open = [" + Repeated("{a = ", 100) + "1" + Repeated("}", 100) + "]").ok, "inline tables nested deep");
  PagesSchedule file = ReadPagesFile("[[open]]\npage = \"a\"\ndays = [" + Repeated("\"mon\",", 5000) + "\"tue\"]\n");
  Check(file.ok && file.entries.size() == 1 && file.entries[0].days == 0x03, "a list of 5,001 days");
  file = ReadPagesFile("[[open]]\npage = \"" + std::string(60000, 'a') + "\"\n");
  Check(file.ok && file.entries.empty() && file.warnings.size() == 1 && file.warnings[0].size() < 400, "a page id of 60,000 bytes");
  file = ReadPagesFile(std::string(60000, 'k') + " = 1\n");
  Check(file.ok && file.warnings.size() == 1 && file.warnings[0].size() < 400, "a key of 60,000 bytes is shown cut");
  file = ReadPagesFile(Repeated("[[open]]\npage = \"a\"\n", 3000).substr(0, kMaxPagesFileBytes));
  Check(file.ok && file.entries.size() == kMaxOpenEntries && file.warnings.size() == kMaxScheduleWarnings && file.more_warnings > 1000, "thousands of entries: 64 are used, 20 warnings, the count");
  for (const char* bytes : {"\xC0\xAF", "\xE2\x82", "\xF8\x88\x80\x80\x80", "\xFF\xFE", "\xED\xA0\x80"}) Check(!ReadPagesFile(std::string("[[open]]\npage = \"") + bytes + "\"\n").ok, "invalid UTF-8");
  Check(!ReadPagesFile(std::string("tz = \"a\0b\"\n", 11)).ok, "a NUL");
  file = ReadPagesFile("[[open]]\npage = \"a\"\nfrom = \"06:00\\u0000\"\n");
  Check(file.entries.empty() && file.warnings.size() == 1, "a NUL in a time");
}

// ---- The shipped example ----

// ---- The end of the horizon, and the ends of the years ----

void Horizon() {
  g_section = "schedule: the horizon";
  const TestZone ny = NewYork();
  // A rule on Sundays at 02:30 for one minute. On March 8 that time does not exist in New York, so the first match is March 15 at 02:30 EDT: 06:30 UTC, exactly eight
  // days after the start of the first question.
  const PagesSchedule sunday = Sched("[[open]]\npage = \"early\"\ndays = \"sun\"\nfrom = \"02:30\"\nto = \"02:31\"\n");
  const int64_t start = Utc(2026, 3, 7, 6, 30);
  const int64_t match = Utc(2026, 3, 15, 6, 30);
  Check(match == start + kScheduleHorizonSeconds, "the match is exactly at the end of the horizon");
  ScheduleAnswer answer = Ask(sunday, ny, start);
  Check(answer.page.empty() && answer.next_change == std::optional<int64_t>(match), "the instant at the end of the horizon is looked at: the next change is " +
                                                                               (answer.next_change ? std::to_string(*answer.next_change) : std::string("none")));
  Check(answer.check_again_by == match, "and it is when to ask again");
  answer = Ask(sunday, ny, match);
  Check(answer.page == "early" && answer.next_change == std::optional<int64_t>(match + 60), "asked at that time, the rule is on and ends a minute later");
  // One second earlier: the match is one second past the horizon. There is no next change to give, but there is a time to ask again, and asking then finds it.
  answer = Ask(sunday, ny, start - 1);
  Check(answer.page.empty() && !answer.next_change, "one second earlier: the change is past the horizon, so none is given");
  Check(answer.check_again_by == start - 1 + kScheduleHorizonSeconds, "but there is a time to ask again: the end of the horizon");
  answer = Ask(sunday, ny, answer.check_again_by);
  Check(answer.page.empty() && answer.next_change == std::optional<int64_t>(match), "asked then, the change is one second ahead");
  // A rule that is on at the start and ends exactly at the end of the horizon.
  const PagesSchedule ends = Sched("[[open]]\npage = \"a\"\nfrom = \"00:00\"\nto = \"10:00\"\n");
  const int64_t noon = Utc(2026, 5, 4, 2);
  answer = Ask(ends, Fixed(0), noon);
  Check(answer.page == "a" && answer.next_change == std::optional<int64_t>(Utc(2026, 5, 4, 10)), "an ordinary rule ends the same day");
  const PagesSchedule weekly = Sched("[[open]]\npage = \"a\"\ndays = \"mon\"\nfrom = \"00:00\"\nto = \"10:00\"\n");
  answer = Ask(weekly, Fixed(0), Utc(2026, 5, 4, 10));  // a Monday, as it ends
  Check(answer.page.empty() && answer.next_change == std::optional<int64_t>(Utc(2026, 5, 11)), "next Monday is seven days ahead, inside the horizon");
  const PagesSchedule long_wait = Sched("[[open]]\npage = \"a\"\ndays = \"mon\"\nfrom = \"10:00\"\nto = \"11:00\"\n");
  answer = Ask(long_wait, Fixed(0), Utc(2026, 5, 4, 11));
  Check(answer.page.empty() && answer.next_change == std::optional<int64_t>(Utc(2026, 5, 11, 10)), "a week away is found");
  // A change of the zone exactly at the end of the horizon is a change of the offset, and so of the answer.
  TestZone at_end = {0, {{Utc(2026, 5, 12), 3600}}};
  const PagesSchedule one_am = Sched("[[open]]\npage = \"a\"\nfrom = \"01:00\"\nto = \"02:00\"\n");
  Expect(one_am, at_end, Utc(2026, 5, 4), "", Utc(2026, 5, 4, 1), "01:00 on the first day, before the change");
  answer = Ask(Sched("[[open]]\npage = \"a\"\nfrom = \"01:00\"\nto = \"02:00\"\ndays = \"tue\"\n"), at_end, Utc(2026, 5, 5, 3));
  Check(answer.page.empty() && answer.next_change == std::optional<int64_t>(Utc(2026, 5, 12)) && answer.check_again_by == Utc(2026, 5, 12),
        "a change of the zone at the end of the horizon is looked at: the rule starts at 00:00 UTC there (01:00 local): " + (answer.next_change ? std::to_string(*answer.next_change) : std::string("none")));
  // Always a time to ask again.
  answer = Ask(Sched(""), Fixed(0), noon);
  Check(!answer.next_change && answer.check_again_by == noon + kScheduleHorizonSeconds, "no entry: ask again at the end of the horizon");
  answer = Ask(Sched("default = \"home\"\n"), Fixed(0), noon);
  Check(!answer.next_change && answer.check_again_by == noon + kScheduleHorizonSeconds, "a default only: the same");
  answer = Ask(ends, Fixed(0), noon, ScheduleEvent::kNewTab, {}, true);
  Check(answer.why == ScheduleWhy::kRestricted && !answer.next_change && answer.check_again_by == noon + kScheduleHorizonSeconds, "a private window: the same");
  answer = Ask(ends, Fixed(0), noon);
  Check(answer.next_change && answer.check_again_by == *answer.next_change, "with a change, it is the change");
  PagesSchedule broken = ReadPagesFile("[[open]\n");
  answer = Ask(broken, Fixed(0), noon);
  Check(answer.page.empty() && answer.check_again_by == noon + kScheduleHorizonSeconds, "a file that was not read answers with no entries");

  // The ends of the years. An all-day rule at 9999-12-31 12:00 UTC is on.
  const PagesSchedule all_day = Sched("[[open]]\npage = \"a\"\n");
  answer = Ask(all_day, Fixed(0), Utc(9999, 12, 31, 12));
  Check(answer.why == ScheduleWhy::kEntry && answer.page == "a" && !answer.next_change && answer.check_again_by == kMaxScheduleInstant, "9999-12-31 12:00 UTC: the rule, and the end of the years to ask again");
  answer = Ask(all_day, Fixed(0), kMaxScheduleInstant);
  Check(answer.why == ScheduleWhy::kEntry && answer.page == "a" && !answer.next_change && answer.check_again_by == kMaxScheduleInstant, "the last second");
  answer = Ask(all_day, Fixed(0), 0);
  Check(answer.why == ScheduleWhy::kEntry && answer.page == "a" && answer.check_again_by == kScheduleHorizonSeconds, "the first second");
  const PagesSchedule evening = Sched("[[open]]\npage = \"a\"\nfrom = \"22:00\"\nto = \"23:00\"\n");
  answer = Ask(evening, Fixed(0), Utc(9999, 12, 31, 21, 30));
  Check(answer.page.empty() && answer.next_change == std::optional<int64_t>(Utc(9999, 12, 31, 22)), "a change before the end of the years is found");
  answer = Ask(evening, Fixed(0), Utc(9999, 12, 31, 23, 30));
  Check(answer.page.empty() && !answer.next_change && answer.check_again_by == kMaxScheduleInstant, "no change is looked for past the end of the years");
  const PagesSchedule morning = Sched("[[open]]\npage = \"a\"\nfrom = \"00:00\"\nto = \"06:00\"\n");
  answer = Ask(morning, Fixed(0), Utc(9999, 12, 31, 23, 0));
  Check(answer.page.empty() && !answer.next_change && answer.check_again_by == kMaxScheduleInstant, "tomorrow's rule is past the end, and is not given");
  // A zone far east at the end: local time is already in year 10000.
  const TestZone far_east = Fixed(kMaxZoneOffsetSeconds);
  answer = Ask(all_day, far_east, kMaxScheduleInstant);
  Check(answer.why == ScheduleWhy::kEntry && answer.page == "a" && answer.local.date.year == 10000 && answer.local.date.month == 1 && answer.local.date.day == 1, "the wall clock past the last day is still made");
  answer = Ask(morning, far_east, Utc(9999, 12, 31, 1, 0, 1));
  Check(answer.page == "a" && answer.why == ScheduleWhy::kEntry && answer.local.date.year == 10000 && answer.local.hour == 1, "a zone with an offset of 23:59:59 at the end: it is 01:00 in the year 10000, and the rule is on");
  TestZone west = Fixed(-kMaxZoneOffsetSeconds);
  answer = Ask(all_day, west, 0);
  Check(answer.why == ScheduleWhy::kEntry && answer.local.date.year == 1969, "and at the start, a zone to the west is in 1969");
  // A change of the zone at the very end of the years.
  TestZone edge = {0, {{kMaxScheduleInstant, 3600}}};
  answer = Ask(all_day, edge, kMaxScheduleInstant - 10);
  Check(answer.why == ScheduleWhy::kEntry && answer.check_again_by == kMaxScheduleInstant, "a zone change on the last second");
  // Out of range, whatever the zone says: no arithmetic is made with it.
  ScheduleInputs inputs;
  inputs.now = INT64_MAX;
  answer = AnswerSchedule(all_day, inputs);
  Check(answer.why == ScheduleWhy::kBadZone && Has(answer.problem, "outside the years"), "INT64_MAX is refused");
  inputs.now = INT64_MIN;
  inputs.zone.changes = {{INT64_MIN, 0}, {INT64_MAX, 0}};
  answer = AnswerSchedule(all_day, inputs);
  Check(answer.why == ScheduleWhy::kBadZone && Has(answer.problem, "outside the years"), "INT64_MIN with extreme changes is refused");
}

// ---- Where things are in the text ----

void TomlPlaces() {
  g_section = "toml lines";
  const std::vector<TomlTablePlace> places =
      ScanTomlLines("top = 1\n  # a comment\n\"quoted key\" = 2\n[one]\na = [\n  1,\n  [2],\n]\nb = \"\"\"\n[not.a.header]\nx = 1\n\"\"\"\nc = 3 # [[nor.this\n[[many]]\nk = { x = 1 }\n"
                    "[[many]]\r\nk = 2\r\n['a b'.\"c\"]\nz = 1\n");
  Check(places.size() == 5, "five tables: " + std::to_string(places.size()));
  Check(places[0].name.empty() && places[0].line == 0 && places[0].keys.size() == 2, "the top has two keys");
  Check(places[0].Find("top") && places[0].Find("top")->line == 1 && places[0].Find("top")->column == 1, "top is at 1:1");
  Check(places[0].Find("quoted key") && places[0].Find("quoted key")->line == 3, "a key in quotes is found without them, at its line");
  Check(places[1].name == "one" && !places[1].array && places[1].line == 4 && places[1].column == 1, "[one] at line 4");
  Check(places[1].keys.size() == 3 && places[1].Find("a")->line == 5 && places[1].Find("b")->line == 9 && places[1].Find("c")->line == 13, "a list and a multi-line string do not hide or invent keys");
  Check(places[2].name == "many" && places[2].array && places[2].line == 14 && places[3].line == 16 && places[3].array, "two [[many]]");
  Check(places[3].Find("k") && places[3].Find("k")->line == 17, "CRLF lines are counted");
  Check(places[4].name == "ab.c" && places[4].line == 18, "spaces and quotes in a header's name are taken off");
  Check(FindTomlTable(places, "many", true, 1) == &places[3] && FindTomlTable(places, "many", true, 2) == nullptr && FindTomlTable(places, "many", false) == nullptr && FindTomlTable(places, "one", false) == &places[1],
        "tables are found by name, form and number");
  CheckEq(PlaceText(4, 7), " (line 4, column 7)", "a place as words");
  CheckEq(PlaceText(0, 7), "", "no place, no words");
  Check(IsPlainKey("tz") && IsPlainKey("a_b-C9") && !IsPlainKey("") && !IsPlainKey("a b") && !IsPlainKey("a.b") && !IsPlainKey(std::string(33, 'a')) && IsPlainKey(std::string(32, 'a')), "plain keys");
  CheckEq(KeyForMessage("tz"), "\"tz\"", "a plain key is shown");
  CheckEq(KeyForMessage("https://e.test/?token=abc"), "a key that is not a plain word", "any other is not");
  Check(ScanTomlLines("").size() == 1 && ScanTomlLines("[unclosed").size() == 2, "empty text and a header that is not closed do not fail");
  // Hostile text: no crash, one entry for the top at least.
  Check(!ScanTomlLines(std::string(100000, '[')).empty(), "a hundred thousand brackets");
  Check(!ScanTomlLines("a = \"\"\"\n" + std::string(100000, 'x')).empty(), "a string that is never closed");
  Check(!ScanTomlLines(std::string("\0\0\0=", 4)).empty(), "NUL bytes");
}

// ---- What a message shows ----

// A token that must never be repeated.
constexpr char kToken[] = "https://e.test/?token=abc";

bool NoToken(const std::string& text) { return !Has(text, "token") && !Has(text, "abc") && !Has(text, "e.test"); }

void Diagnostics() {
  g_section = "diagnostics";
  const std::string t = kToken;
  const std::string inputs[] = {
      "tz = \"" + t + "\"\n",
      "tz = \"" + t + "\"\n", "default = \"" + t + "\"\n", "\"" + t + "\" = 1\n",
      "[[open]]\npage = \"" + t + "\"\n", "[[open]]\npage = \"a\"\ndays = \"" + t + "\"\n", "[[open]]\npage = \"a\"\ndays = [\"mon\", \"" + t + "\"]\n",
      "[[open]]\npage = \"a\"\nfrom = \"" + t + "\"\n", "[[open]]\npage = \"a\"\nto = \"" + t + "\"\n", "[[open]]\npage = \"a\"\non = [\"" + t + "\"]\n",
      "[[open]]\npage = \"a\"\n\"" + t + "\" = 1\n", "[open.\"" + t + "\"]\npage = \"a\"\n", "[open.a]\npage = \"a\"\n\"" + t + "\" = 1\n",
      "open = \"" + t + "\"\n", "[[open]]\npage = \"a\"\nfrom = \"" + t + "\"\nto = \"" + t + "\"\n",
      "tz = \"Local" + t + "\"\n"};
  for (const std::string& text : inputs) {
    const PagesSchedule file = ReadPagesFile(text, [](std::string_view) { return false; });
    Check(NoToken(file.error + Joined(file.warnings)), "no value or key is repeated: " + text + " -> " + file.error + Joined(file.warnings));
    Check(file.ok ? !file.warnings.empty() : !file.error.empty(), "and something is said: " + text);
  }
  // Parser errors: a key written in quotes is not repeated.
  for (const std::string& text : {"\"" + t + "\" = 1\n\"" + t + "\" = 2\n", "[\"" + t + "\"]\n[\"" + t + "\"]\n", "\"" + t + "\" = 1\n[\"" + t + "\".x]\n", "[[\"" + t + "\"]]\n[\"" + t + "\"]\n", "\"" + t + "\" = 1\n[\"" + t + "\"]\n",
                                  "[\"" + t + "\"]\nx = 1\n[[\"" + t + "\"]]\n", "a.\"" + t + "\" = 1\na.\"" + t + "\".b = 2\n", "a = 1\n[a.\"" + t + "\"]\n"}) {
    const PagesSchedule file = ReadPagesFile(text);
    Check(!file.ok && NoToken(file.error) && file.error_line > 0, "a parse error does not repeat the key: " + text + " -> " + file.error);
  }
  // No key is named, plain or quoted: a message says "an unknown key" or "a key", with the place.
  for (const char* name : {"private_token", "\"private_token\"", "\"private\\u005ftoken\""}) {
    const std::string key = name;
    const std::string cases[] = {key + " = 1\n", "[[open]]\npage = \"a\"\n" + key + " = 1\n", key + " = 1\n" + key + " = 2\n", "[[open]]\npage = \"a\"\n" + key + " = 1\n" + key + " = 2\n",
                                 key + " = 1\n[" + key + "]\n", "[" + key + "]\n[" + key + "]\n", key + " = 1\n[" + key + ".x]\n", key + ".a = 1\n" + key + ".a = 2\n",
                                 key + ".a = 1\n" + key + ".a.b = 2\n", "[[" + key + "]]\n[" + key + "]\n", "open = []\n[[open]]\npage = \"a\"\n[open." + key + "]\n"};
    for (const std::string& text : cases) {
      const PagesSchedule got = ReadPagesFile(text);
      Check(!Has(got.error + Joined(got.warnings), "private") && !Has(got.error + Joined(got.warnings), "token"), "no key is named: " + text + " -> " + got.error + Joined(got.warnings));
      Check(got.ok ? !got.warnings.empty() : !got.error.empty(), "and something is said: " + text);
    }
  }
  PagesSchedule file = ReadPagesFile("private_token = 1\n");
  Check(file.ok && file.warnings.size() == 1 && Has(file.warnings[0], "an unknown key; pages.toml takes") && Has(file.warnings[0], "(line 1, column 1)"), "an unknown key at the top: " + Joined(file.warnings));
  file = ReadPagesFile("a = 1\n\"a\" = 2\n");
  Check(!file.ok && Has(file.error, "a key is defined twice") && file.error_line == 2, "a key given twice: " + file.error);
  file = ReadPagesFile("[a]\n[a]\n");
  Check(!file.ok && Has(file.error, "a table is defined twice"), "a table given twice: " + file.error);
  // The parser still names a plain key for the files that do not ask for it to be hidden (ParseOptions::name_keys).
  const ParseResult named = Parse("a = 1\na = 2\n");
  Check(!named.ok && Has(named.error.message, "key \"a\" is defined twice"), "a plain key is named for the other files: " + named.error.message);
  ParseOptions hidden;
  hidden.name_keys = false;
  Check(!Parse("a = 1\na = 2\n", hidden).ok && Has(Parse("a = 1\na = 2\n", hidden).error.message, "a key is defined twice"), "and not when the caller asks");
  file = ReadPagesFile("a = 1\n[a.b]\n");
  Check(!file.ok && Has(file.error, "a key is a value, not a table"), "a plain key is not named in a table error: " + file.error);

  // Where: the line and the column of the key, or of the entry.
  file = ReadPagesFile("# pages\ntz = \"nope nope\"\ndefault = 4\nsurprise = 1\n");
  Check(file.ok && file.warnings.size() == 3 && Has(file.warnings[0], "(line 4, column 1)") && Has(file.warnings[1], "(line 2, column 1)") && Has(file.warnings[2], "(line 3, column 1)"),
        "top keys: " + Joined(file.warnings));
  file = ReadPagesFile("\n[[open]]\npage = \"a\"\n\n[[open]]\npage = \"b\"\n  from = \"6am\"\n");
  Check(file.ok && file.warnings.size() == 1 && Has(file.warnings[0], "open #2: from must be") && Has(file.warnings[0], "(line 7, column 3)"), "an entry's key: " + Joined(file.warnings));
  file = ReadPagesFile("[[open]]\npage = \"a\"\nbogus = 1\n");
  Check(file.warnings.size() == 1 && Has(file.warnings[0], "an unknown key") && Has(file.warnings[0], "(line 3, column 1)"), "an unknown key of an entry: " + Joined(file.warnings));
  file = ReadPagesFile("[[open]]\nfrom = \"06:00\"\n");
  Check(file.warnings.size() == 1 && Has(file.warnings[0], "needs page") && Has(file.warnings[0], "(line 2, column 1)") == false && Has(file.warnings[0], "(line 1, column 1)"), "a missing key: the entry's own line: " + Joined(file.warnings));
}

void ShippedExample(const char* path) {
  g_section = "shipped example";
  std::ifstream in(path, std::ios::binary);
  Check(static_cast<bool>(in), std::string("the example opens: ") + path);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const PagesSchedule file = ReadPagesFile(text);
  Check(file.ok && file.warnings.empty() && file.more_warnings == 0, "it reads without a warning: " + Joined(file.warnings) + file.error);
  Check(file.tz == "local" && file.default_page.empty() && file.entries.size() == 3, "its entries");
  Check(file.entries.size() == 3 && file.entries[0].page == "morning" && file.entries[1].page == "weekend" && file.entries[2].page == "mod:alex.dashboard" && file.entries[2].to_minute == 120, "its pages");
  Check(Has(text, "Copyright 2026 Crescent Authors. MIT License."), "the file has the license line");
}

}  // namespace

int main(int argc, char** argv) {
  Dates();
  ZoneNames();
  Zones();
  ScheduleFile();
  Entries();
  Weekdays();
  PastMidnight();
  Overlaps();
  Events();
  BadInput();
  DaylightSaving();
  AgainstASearch();
  Horizon();
  TomlPlaces();
  Diagnostics();
  Hostile();
  if (argc > 1) {
    ShippedExample(argv[1]);
  } else {
    Check(false, "no path to the shipped example was given");
  }
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
