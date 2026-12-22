// Copyright 2026 Crescent Authors. MIT License.
// pages.toml and the schedule: see pages_schedule.h.
#include "native/core/config/pages_schedule.h"

#include <algorithm>
#include <array>
#include <utility>

#include "native/core/config/commands_map.h"  // ShownText
#include "native/core/config/entry_id.h"
#include "native/core/config/pages_map.h"  // IsPageRef
#include "native/core/config/toml.h"
#include "native/core/config/toml_lines.h"

namespace crescent::config {

namespace {

constexpr int64_t kSecondsPerDay = 24 * 60 * 60;

int64_t FloorDiv(int64_t a, int64_t b) {
  const int64_t q = a / b;
  return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q;
}

}  // namespace

// ---- Dates and times ----

int64_t DaysFromCivil(int64_t year, int month, int day) {
  const int64_t y = month <= 2 ? year - 1 : year;
  const int64_t era = FloorDiv(y, 400);
  const int64_t year_of_era = y - era * 400;
  const int64_t day_of_year = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
  const int64_t day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
  return era * 146097 + day_of_era - 719468;
}

CivilDate CivilFromDays(int64_t days) {
  const int64_t z = days + 719468;
  const int64_t era = FloorDiv(z, 146097);
  const int64_t day_of_era = z - era * 146097;
  const int64_t year_of_era = (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
  const int64_t day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
  const int64_t mp = (5 * day_of_year + 2) / 153;
  CivilDate date;
  date.day = static_cast<int>(day_of_year - (153 * mp + 2) / 5 + 1);
  date.month = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
  date.year = year_of_era + era * 400 + (date.month <= 2 ? 1 : 0);
  return date;
}

int WeekdayOfDays(int64_t days) { return static_cast<int>(((days % 7) + 7 + 3) % 7); }

const char* WeekdayName(int weekday) {
  static constexpr std::array<const char*, 7> kNames = {"mon", "tue", "wed", "thu", "fri", "sat", "sun"};
  return weekday >= 0 && weekday < 7 ? kNames[static_cast<size_t>(weekday)] : "";
}

LocalTime LocalTimeOf(int64_t instant, int32_t offset_seconds) {
  // Far past any year this means, and far from overflow: an instant of INT64_MAX is read as this one.
  constexpr int64_t kFar = int64_t{1} << 60;
  instant = std::clamp(instant, -kFar, kFar);
  const int64_t local = instant + offset_seconds;
  const int64_t days = FloorDiv(local, kSecondsPerDay);
  const int64_t second_of_day = local - days * kSecondsPerDay;
  LocalTime time;
  time.date = CivilFromDays(days);
  time.hour = static_cast<int>(second_of_day / 3600);
  time.minute = static_cast<int>(second_of_day % 3600 / 60);
  time.second = static_cast<int>(second_of_day % 60);
  time.weekday = WeekdayOfDays(days);
  return time;
}

// ---- Time zones ----

int64_t ScheduleHorizonEnd(int64_t now) {
  if (now < 0 || now > kMaxScheduleInstant) return now;
  return std::min(now + kScheduleHorizonSeconds, kMaxScheduleInstant);
}

std::string CheckZoneRules(const ZoneRules& rules, int64_t now) {
  // `now` first: no sum below is made with a number that is not one of the years 1970 to 9999.
  if (now < 0 || now > kMaxScheduleInstant) return "the time is outside the years 1970 to 9999";
  if (rules.offset > kMaxZoneOffsetSeconds || rules.offset < -kMaxZoneOffsetSeconds) return "the zone's offset is a day or more";
  if (rules.changes.size() > kMaxZoneChanges) return "the zone changes more than " + std::to_string(kMaxZoneChanges) + " times in eight days";
  const int64_t end = ScheduleHorizonEnd(now);
  int64_t last = now;
  for (const ZoneChange& change : rules.changes) {
    if (change.offset > kMaxZoneOffsetSeconds || change.offset < -kMaxZoneOffsetSeconds) return "the zone's offset is a day or more";
    if (change.at <= last) return "the zone's changes are not in order, or one is not after the present";
    if (change.at > end) return "the zone has a change more than eight days ahead";
    last = change.at;
  }
  return std::string();
}

int32_t ZoneOffsetAt(const ZoneRules& rules, int64_t instant) {
  int32_t offset = rules.offset;
  for (const ZoneChange& change : rules.changes) {
    if (change.at > instant) break;
    offset = change.offset;
  }
  return offset;
}

// ---- pages.toml ----

bool IsTimeZoneName(std::string_view name) {
  if (name.empty() || name.size() > kMaxTimeZoneNameBytes) return false;
  size_t parts = 0;
  size_t length = 0;
  for (size_t i = 0; i <= name.size(); ++i) {
    if (i == name.size() || name[i] == '/') {
      if (length == 0) return false;
      length = 0;
      if (++parts > 3) return false;
      continue;
    }
    const char c = name[i];
    const bool word = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    // A part does not start with "+" or "-"; "Etc/GMT+5" and "Etc/GMT-14" have theirs inside.
    if (length == 0 ? !word : !(word || c == '+' || c == '-')) return false;
    if (++length > 32) return false;
  }
  return true;
}

std::string OpenEntry::Label() const { return "open #" + std::to_string(number); }

namespace {


class Warner {
 public:
  explicit Warner(PagesSchedule* schedule) : schedule_(schedule) {}
  void operator()(std::string line) {
    if (schedule_->warnings.size() < kMaxScheduleWarnings) {
      schedule_->warnings.push_back(std::move(line));
    } else {
      ++schedule_->more_warnings;
    }
  }

 private:
  PagesSchedule* schedule_;
};

// "mon" to "sun", in any capitals, as a number from 0 (Monday); -1 for anything else.
int DayNumber(std::string_view name) {
  if (name.size() != 3) return -1;
  std::string lower;
  for (const char c : name) lower += (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
  for (int day = 0; day < 7; ++day) {
    if (lower == WeekdayName(day)) return day;
  }
  return -1;
}

// One piece of `days`: a day, a range of days (which may wrap past Sunday) or "daily". False when it is none of these.
bool ReadDayPiece(std::string_view piece, uint8_t* mask) {
  std::string lower;
  for (const char c : piece) lower += (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
  if (lower == "daily") {
    *mask |= kAllDays;
    return true;
  }
  const size_t dash = piece.find('-');
  if (dash == std::string_view::npos) {
    const int day = DayNumber(piece);
    if (day < 0) return false;
    *mask = static_cast<uint8_t>(*mask | (1u << day));
    return true;
  }
  const int first = DayNumber(piece.substr(0, dash));
  const int last = DayNumber(piece.substr(dash + 1));
  if (first < 0 || last < 0) return false;
  for (int day = first;; day = (day + 1) % 7) {
    *mask = static_cast<uint8_t>(*mask | (1u << day));
    if (day == last) break;
  }
  return true;
}

constexpr char kDaysAdvice[] = "days is a day (mon to sun), a range such as mon-fri, \"daily\", or a list of those";

bool ReadDays(const Value& value, uint8_t* days, std::string* problem) {
  uint8_t mask = 0;
  // The piece that is wrong is not repeated: a message never shows what was written, only what is expected.
  const auto piece_problem = [&](std::string_view) {
    *problem = std::string("days has a piece that is not a day, a range of days or \"daily\"; ") + kDaysAdvice;
    return false;
  };
  if (value.IsString()) {
    if (!ReadDayPiece(value.string_value(), &mask)) return piece_problem(value.string_value());
  } else if (value.IsArray()) {
    if (value.size() == 0) {
      *problem = "days is an empty list, which would match no day; leave days out for every day";
      return false;
    }
    for (size_t i = 0; i < value.size(); ++i) {
      if (!value.item(i).IsString()) {
        *problem = "days must hold text in quotes only; " + std::string(kDaysAdvice);
        return false;
      }
      if (!ReadDayPiece(value.item(i).string_value(), &mask)) return piece_problem(value.item(i).string_value());
    }
  } else {
    *problem = std::string("days must be text in quotes or a list of them; ") + kDaysAdvice;
    return false;
  }
  *days = mask;
  return true;
}

// "HH:MM": two digits, a colon, two digits; the hour 00 to 23 and the minute 00 to 59.
bool ReadClock(const Value& value, std::string_view key, int* minutes, std::string* problem) {
  if (value.IsDateTime()) {
    *problem = std::string(key) + " must be in quotes, such as " + std::string(key) + " = \"06:00\"";
    return false;
  }
  const auto bad = [&] {
    *problem = std::string(key) + " must be a time of day in quotes as HH:MM on a 24-hour clock, such as \"06:00\" or \"22:30\"";
    return false;
  };
  if (!value.IsString()) return bad();
  const std::string& text = value.string_value();
  const auto digit = [&](size_t i) { return text[i] >= '0' && text[i] <= '9'; };
  if (text.size() != 5 || text[2] != ':' || !digit(0) || !digit(1) || !digit(3) || !digit(4)) return bad();
  const int hour = (text[0] - '0') * 10 + (text[1] - '0');
  const int minute = (text[3] - '0') * 10 + (text[4] - '0');
  if (hour > 23 || minute > 59) return bad();
  *minutes = hour * 60 + minute;
  return true;
}

bool ReadOn(const Value& value, OpenEntry* entry, std::string* problem) {
  constexpr char kAdvice[] = "on is a list of \"launch\" and \"new_tab\"";
  if (!value.IsArray()) {
    *problem = std::string(kAdvice) + ", such as on = [\"new_tab\"]";
    return false;
  }
  if (value.size() == 0) {
    *problem = "on is an empty list, which would match no event; leave on out for both";
    return false;
  }
  bool launch = false;
  bool new_tab = false;
  for (size_t i = 0; i < value.size(); ++i) {
    const Value& item = value.item(i);
    if (item.IsString() && item.string_value() == "launch") {
      launch = true;
    } else if (item.IsString() && item.string_value() == "new_tab") {
      new_tab = true;
    } else {
      *problem = std::string(kAdvice) + (item.IsString() ? "; an item is neither" : std::string());
      return false;
    }
  }
  entry->on_launch = launch;
  entry->on_new_tab = new_tab;
  return true;
}

constexpr char kOpenKeys[] = "page, days, from, to and on";

// Reads one entry. When it is wrong, `*bad_key` is the key it was reading (so a message can say where), and `*problem` says what is expected.
bool ReadEntry(const Value& table, OpenEntry* entry, std::string* problem, std::string* bad_key) {
  for (size_t i = 0; i < table.size(); ++i) {
    const std::string& key = table.key(i);
    if (key != "page" && key != "days" && key != "from" && key != "to" && key != "on") {
      *bad_key = key;
      *problem = std::string("an unknown key; an entry takes ") + kOpenKeys + ". The entry is left out, so a misspelled key does not widen it";
      return false;
    }
  }
  *bad_key = "page";
  const Value* page = table.Find("page");
  if (page == nullptr) {
    *problem = "needs page, the page to open: page = \"morning\"";
    return false;
  }
  if (!page->IsString() || (!page->string_value().empty() && !IsPageRef(page->string_value()))) {
    *problem = "page must be a page's id (a-z, 0-9 and -), \"mod:<user>.<name>\", or \"\" for Crescent's own start page";
    return false;
  }
  entry->page = page->string_value();
  *bad_key = "days";
  if (const Value* days = table.Find("days"); days != nullptr && !ReadDays(*days, &entry->days, problem)) return false;
  *bad_key = "from";
  if (const Value* from = table.Find("from")) {
    if (!ReadClock(*from, "from", &entry->from_minute, problem)) return false;
    entry->has_from = true;
  }
  *bad_key = "to";
  if (const Value* to = table.Find("to")) {
    if (!ReadClock(*to, "to", &entry->to_minute, problem)) return false;
    entry->has_to = true;
    if (entry->has_from && entry->to_minute == entry->from_minute) {
      *problem = "from and to are the same time, which is no time at all; leave both out for all day";
      return false;
    }
    if (!entry->has_from && entry->to_minute == 0) {
      *problem = "to = \"00:00\" with no from is an empty time; write from, or a later to";
      return false;
    }
  }
  *bad_key = "on";
  if (const Value* on = table.Find("on"); on != nullptr && !ReadOn(*on, entry, problem)) return false;
  bad_key->clear();
  return true;
}

// The same said of every refusal of the file: nothing of it is used, and nothing here has kept the schedule the caller had (the caller does, see ReadPagesFile).
constexpr char kRejected[] = ". The whole file is rejected; when Crescent reads pages.toml, it keeps using the schedule it had until this is fixed";

std::vector<std::string> KeysOf(const Value& table) {
  std::vector<std::string> keys;
  for (size_t i = 0; i < table.size(); ++i) keys.push_back(table.key(i));
  return keys;
}

// Whether a table is anywhere inside a value, at any depth: a table itself, or a list that has one in it, however deep.
bool HoldsTable(const Value& value) {
  if (value.IsTable()) return true;
  for (size_t i = 0; value.IsArray() && i < value.size(); ++i) {
    if (HoldsTable(value.item(i))) return true;
  }
  return false;
}

// Empty when `open` is a list of tables that hold only values; else why the file is rejected. `[open]`, `[open.x]`, an inline table, a number or text, a list with
// anything but tables in it, and a table anywhere inside an entry (what `[open.x]` after `[[open]]` makes, or `days = [[{x = 1}]]`) are all refused.
std::string OpenShapeProblem(const Value& open) {
  if (!open.IsArray()) return std::string("open must be a list of [[open]] entries; another form (such as [open] or [open.<name>]) is not read") + kRejected;
  for (size_t i = 0; i < open.size(); ++i) {
    const Value& entry = open.item(i);
    if (!entry.IsTable()) return std::string("open must hold only [[open]] tables") + kRejected;
    for (size_t k = 0; k < entry.size(); ++k) {
      if (HoldsTable(entry.item(k))) return std::string("an [[open]] entry holds a table (such as [open.<name>] written after it); the file mixes two forms") + kRejected;
    }
  }
  return std::string();
}

}  // namespace

PagesSchedule ReadPagesFile(std::string_view text, ZoneNameCheck known_zone) {
  PagesSchedule schedule;
  if (text.size() > kMaxPagesFileBytes) {
    schedule.error = std::string("pages.toml is larger than 64 KiB") + kRejected;
    return schedule;
  }
  ParseOptions options;
  options.max_bytes = kMaxPagesFileBytes;
  options.name_keys = false;  // no key the person wrote is named in a message
  ParseResult parsed = Parse(text, options);
  const std::vector<TomlTablePlace> places = ScanTomlLines(text);
  if (!parsed.ok) {
    schedule.error = parsed.error.message + kRejected;
    schedule.error_line = parsed.error.line;
    schedule.error_column = parsed.error.column;
    return schedule;
  }
  schedule.ok = true;
  Warner warn(&schedule);
  const Value& root = parsed.value;
  const TomlTablePlace& top = places.front();
  const auto top_place = [&](std::string_view key) {
    const TomlKeyPlace* place = top.Find(key);
    return place == nullptr ? std::string() : PlaceText(place->line, place->column);
  };
  for (size_t i = 0; i < root.size(); ++i) {
    const std::string& key = root.key(i);
    if (key != "tz" && key != "default" && key != "open") {
      warn("an unknown key; pages.toml takes tz, default and the entries [[open]]" + top_place(key));
    }
  }
  if (const Value* tz = root.Find("tz")) {
    // What was written is not repeated: it may be an address with a token in it.
    const std::string where = top_place("tz");
    if (!tz->IsString()) {
      warn("tz must be text in quotes, such as \"local\" or \"Europe/London\"; local is used" + where);
    } else if (tz->string_value() != kLocalZone) {
      std::string lower;
      for (const char c : tz->string_value()) lower += (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
      if (!IsTimeZoneName(tz->string_value()) || lower == kLocalZone) {
        warn("tz is not a time zone's name, such as \"Europe/London\" (or write \"local\" in lower case); local is used" + where);
      } else if (known_zone != nullptr && !known_zone(tz->string_value())) {
        warn("tz is not a time zone this computer knows; local is used" + where);
      } else {
        schedule.tz = tz->string_value();
      }
    }
  }
  if (const Value* page = root.Find("default")) {
    if (!page->IsString() || (!page->string_value().empty() && !IsPageRef(page->string_value()))) {
      warn("default must be a page's id (a-z, 0-9 and -), \"mod:<user>.<name>\", or \"\" for Crescent's own start page; Crescent's own start page is used" + top_place("default"));
    } else {
      schedule.default_page = page->string_value();
    }
  }
  const Value* open = root.Find("open");
  if (open == nullptr) return schedule;

  // One form: `[[open]]`, a list of tables. It is decided here, from what the parser made of the file, and never from a scan of the text: a scan and the parser can
  // disagree (a byte order mark, an escaped name, a quoted key with a dot in it, a header-like line in a multi-line string). Any other shape of `open` is not guessed at: the
  // file is not read and the last good schedule stays. The place is a best effort for the message.
  const std::string open_problem = OpenShapeProblem(*open);
  if (!open_problem.empty()) {
    schedule.ok = false;
    schedule.warnings.clear();
    schedule.more_warnings = 0;
    schedule.tz = kLocalZone;
    schedule.default_page.clear();
    schedule.error = open_problem;
    const TomlTablePlace* place = nullptr;
    for (const TomlTablePlace& table : places) {
      if (table.line != 0 && ((!table.array && table.name == "open") || table.name.rfind("open.", 0) == 0)) {
        place = &table;
        break;
      }
    }
    if (place != nullptr) {
      schedule.error_line = place->line;
      schedule.error_column = place->column;
    } else if (const TomlKeyPlace* key = top.Find("open")) {
      schedule.error_line = key->line;
      schedule.error_column = key->column;
    }
    return schedule;
  }
  const bool scan_agrees = CountTomlTables(places, "open", true) == open->size();
  for (size_t i = 0; i < open->size(); ++i) {
    const Value& table = open->item(i);
    // A place only when the scan and the parser saw the same entries: the scan does not decode an escaped name, and one that disagrees must not point at another entry.
    const TomlTablePlace* place = scan_agrees ? FindTomlTable(places, "open", true, i) : nullptr;
    if (place != nullptr && !TomlKeysAgree(*place, KeysOf(table))) place = nullptr;
    OpenEntry entry;
    entry.number = i + 1;
    const std::string header = place == nullptr ? std::string() : PlaceText(place->line, place->column);
    std::string problem;
    std::string bad_key;
    if (!ReadEntry(table, &entry, &problem, &bad_key)) {
      const TomlKeyPlace* key = place == nullptr ? nullptr : place->Find(bad_key);
      warn(entry.Label() + ": " + problem + (key != nullptr ? PlaceText(key->line, key->column) : header));
      continue;
    }
    if (schedule.entries.size() >= kMaxOpenEntries) {
      warn(entry.Label() + ": at most " + std::to_string(kMaxOpenEntries) + " entries are used; this one is ignored" + header);
      continue;
    }
    schedule.entries.push_back(std::move(entry));
  }
  return schedule;
}

// ---- The schedule ----

namespace {

struct Pick {
  ScheduleWhy why = ScheduleWhy::kNothing;
  std::string page;
  size_t entry = 0;
  std::vector<size_t> skipped;
};

bool Matches(const OpenEntry& entry, ScheduleEvent event, int weekday, int minute) {
  if (event == ScheduleEvent::kLaunch ? !entry.on_launch : !entry.on_new_tab) return false;
  const auto on_day = [&](int day) { return (entry.days >> day & 1) != 0; };
  if (entry.has_to && entry.to_minute < entry.from_minute) {
    // Past midnight: the part before midnight belongs to the day it starts on, and so does the part after it.
    return (on_day(weekday) && minute >= entry.from_minute) || (on_day((weekday + 6) % 7) && minute < entry.to_minute);
  }
  return on_day(weekday) && minute >= entry.from_minute && minute < entry.to_minute;
}

bool IsUnavailable(std::span<const std::string> unavailable, std::string_view page) {
  return !page.empty() && std::ranges::find(unavailable, page) != unavailable.end();
}

Pick Decide(const PagesSchedule& schedule, const ScheduleInputs& inputs, int64_t instant, int32_t offset) {
  Pick pick;
  const LocalTime local = LocalTimeOf(instant, offset);
  const int minute = local.hour * 60 + local.minute;
  if (schedule.ok) {
    for (size_t i = 0; i < schedule.entries.size(); ++i) {
      const OpenEntry& entry = schedule.entries[i];
      if (!Matches(entry, inputs.event, local.weekday, minute)) continue;
      if (IsUnavailable(inputs.unavailable, entry.page)) {
        pick.skipped.push_back(i);
        continue;
      }
      pick.why = ScheduleWhy::kEntry;
      pick.page = entry.page;
      pick.entry = i;
      return pick;
    }
    if (!schedule.default_page.empty() && !IsUnavailable(inputs.unavailable, schedule.default_page)) {
      pick.why = ScheduleWhy::kDefault;
      pick.page = schedule.default_page;
    }
  }
  return pick;
}

}  // namespace

ScheduleAnswer AnswerSchedule(const PagesSchedule& schedule, const ScheduleInputs& inputs) {
  ScheduleAnswer answer;
  answer.check_again_by = inputs.now;
  // The time and the zone data are judged before any sum is made with them.
  if (std::string problem = CheckZoneRules(inputs.zone, inputs.now); !problem.empty()) {
    answer.why = ScheduleWhy::kBadZone;
    answer.problem = std::move(problem);
    return answer;
  }
  const int32_t first_offset = inputs.zone.offset;
  const int64_t horizon = ScheduleHorizonEnd(inputs.now);
  answer.check_again_by = horizon;
  answer.local = LocalTimeOf(inputs.now, first_offset);
  if (inputs.private_window || inputs.safe_mode) {
    answer.why = ScheduleWhy::kRestricted;
    return answer;
  }
  Pick now = Decide(schedule, inputs, inputs.now, first_offset);
  answer.why = now.why;
  answer.page = now.page;
  answer.entry = now.entry;
  answer.skipped = std::move(now.skipped);
  if (!inputs.find_next_change) {
    answer.check_again_by = inputs.now;
    return answer;
  }

  // When does the page change? The answer is a function of the wall clock, so it changes only when the clock reaches a time an entry names (or midnight, which moves the
  // day), or where the zone's offset changes and the clock jumps. Those instants are listed for each stretch of constant offset, and the answer at each is compared. The
  // search runs to the end of the horizon and includes it: an instant exactly there is looked at. When nothing changes by then, `check_again_by` is that end.
  std::vector<int> minutes = {0};
  for (const OpenEntry& entry : schedule.entries) {
    if (entry.has_from) minutes.push_back(entry.from_minute);
    if (entry.has_to) minutes.push_back(entry.to_minute);
  }
  std::ranges::sort(minutes);
  minutes.erase(std::unique(minutes.begin(), minutes.end()), minutes.end());

  std::vector<int64_t> candidates;
  for (size_t i = 0; i <= inputs.zone.changes.size(); ++i) {
    const bool last = i == inputs.zone.changes.size();
    const int64_t start = i == 0 ? inputs.now : inputs.zone.changes[i - 1].at;
    const int64_t end = last ? horizon : inputs.zone.changes[i].at;
    const int32_t offset = i == 0 ? first_offset : inputs.zone.changes[i - 1].offset;
    if (start > inputs.now) candidates.push_back(start);
    for (int64_t day = FloorDiv(start + offset, kSecondsPerDay); day <= FloorDiv(end + offset, kSecondsPerDay); ++day) {
      for (const int minute : minutes) {
        const int64_t at = day * kSecondsPerDay + minute * 60 - offset;
        if (at > inputs.now && at >= start && (at < end || (last && at <= end))) candidates.push_back(at);
      }
    }
  }
  std::ranges::sort(candidates);
  candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
  for (const int64_t at : candidates) {
    if (Decide(schedule, inputs, at, ZoneOffsetAt(inputs.zone, at)).page != answer.page) {
      answer.next_change = at;
      answer.check_again_by = at;
      break;
    }
  }
  return answer;
}

}  // namespace crescent::config
