// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/pages_calendar.h"

#include <algorithm>
#include <array>
#include <set>
#include <utility>

#include "native/core/config/pages_feed.h"  // CleanFetchedText, kMaxFetchBytes, kMaxFetchedText
#include "native/core/config/secrets.h"     // RepeatsSecretAddress

namespace crescent::config {

namespace {

constexpr int64_t kDay = 86400;
constexpr int64_t kLongestEventDays = 366;

char Upper(char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; }

std::string UpperText(std::string_view text) {
  std::string upper(text);
  std::ranges::transform(upper, upper.begin(), Upper);
  return upper;
}

struct Property {
  std::string name;   // upper case
  std::string zone;   // TZID
  bool range = false;  // RANGE=…
  std::string value;
};

// NAME(;PARAM=value or "value")*:VALUE
std::optional<Property> ReadProperty(std::string_view line) {
  Property property;
  size_t i = 0;
  while (i < line.size() && line[i] != ';' && line[i] != ':') ++i;
  if (i == 0 || i == line.size()) return std::nullopt;
  property.name = UpperText(line.substr(0, i));
  while (i < line.size() && line[i] == ';') {
    const size_t name_at = ++i;
    while (i < line.size() && line[i] != '=' && line[i] != ';' && line[i] != ':') ++i;
    const std::string name = UpperText(line.substr(name_at, i - name_at));
    std::string value;
    if (i < line.size() && line[i] == '=') {
      ++i;
      bool quoted = false;
      for (; i < line.size() && (quoted || (line[i] != ';' && line[i] != ':')); ++i) {
        if (line[i] == '"') {
          quoted = !quoted;
        } else {
          value += line[i];
        }
      }
    }
    if (name == "TZID") property.zone = value;
    if (name == "RANGE") property.range = true;
  }
  if (i == line.size()) return std::nullopt;
  property.value = std::string(line.substr(i + 1));
  return property;
}

std::string Unescape(std::string_view text) {
  std::string plain;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '\\' && i + 1 < text.size()) {
      const char next = text[++i];
      plain += next == 'n' || next == 'N' ? ' ' : next;
    } else {
      plain += text[i];
    }
  }
  return plain;
}

std::optional<int> Digits(std::string_view text) {
  if (text.empty() || text.size() > 6) return std::nullopt;
  int number = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return std::nullopt;
    number = number * 10 + (c - '0');
  }
  return number;
}

struct When {
  CivilTime time;
  bool date_only = false;
  bool utc = false;
  std::string zone;
};

// 20261213, 20261213T080000 or 20261213T080000Z. Years 1601 to 2200: a yearly birthday starts long ago.
std::optional<When> ReadWhen(std::string_view text, const std::string& zone) {
  When when;
  when.zone = zone;
  if (text.size() != 8 && text.size() != 15 && !(text.size() == 16 && text.back() == 'Z')) return std::nullopt;
  const std::optional<int> year = Digits(text.substr(0, 4));
  const std::optional<int> month = Digits(text.substr(4, 2));
  const std::optional<int> day = Digits(text.substr(6, 2));
  if (!year || !month || !day || *year < 1601 || *year > 2200 || *month < 1 || *month > 12 || *day < 1) return std::nullopt;
  when.time.date = {*year, *month, *day};
  if (CivilFromDays(DaysFromCivil(*year, *month, *day)) != when.time.date) return std::nullopt;  // no 31 April
  if (text.size() == 8) {
    when.date_only = true;
    return when;
  }
  const std::optional<int> hour = Digits(text.substr(9, 2));
  const std::optional<int> minute = Digits(text.substr(11, 2));
  const std::optional<int> second = Digits(text.substr(13, 2));
  if (text[8] != 'T' || !hour || !minute || !second || *hour > 23 || *minute > 59 || *second > 60) return std::nullopt;
  when.time.hour = *hour;
  when.time.minute = *minute;
  when.time.second = std::min(*second, 59);
  when.utc = text.size() == 16;
  return when;
}

// P1DT2H30M and the like, in seconds. None for a negative or unreadable one.
std::optional<int64_t> ReadDuration(std::string_view text) {
  if (text.starts_with('+')) text.remove_prefix(1);
  if (!text.starts_with('P')) return std::nullopt;
  int64_t seconds = 0;
  int64_t number = 0;
  bool have = false;
  for (const char c : text.substr(1)) {
    if (c >= '0' && c <= '9') {
      number = number * 10 + (c - '0');
      if (number > 1000000) return std::nullopt;
      have = true;
      continue;
    }
    if (c == 'T') continue;
    const int64_t unit = c == 'W' ? 7 * kDay : c == 'D' ? kDay : c == 'H' ? 3600 : c == 'M' ? 60 : c == 'S' ? 1 : 0;
    if (unit == 0 || !have) return std::nullopt;
    seconds += number * unit;
    number = 0;
    have = false;
  }
  return have ? std::nullopt : std::optional<int64_t>(seconds);
}

enum class Frequency { kDaily, kWeekly, kMonthly, kYearly };

struct Weekday {
  int day = 0;      // 0 is Monday
  int ordinal = 0;  // 2 in "2MO", -1 in "-1FR"; 0 for every one
};

struct Rule {
  Frequency frequency = Frequency::kDaily;
  int64_t interval = 1;
  std::optional<int64_t> count;
  std::optional<When> until;
  int week_start = 0;
  std::vector<Weekday> by_day;
  std::vector<int> by_month_day;
  std::vector<int> by_month;
};

std::optional<int> WeekdayCode(std::string_view code) {
  constexpr std::array<std::string_view, 7> kDays = {"MO", "TU", "WE", "TH", "FR", "SA", "SU"};
  const auto found = std::ranges::find(kDays, code);
  return found == kDays.end() ? std::nullopt : std::optional<int>(static_cast<int>(found - kDays.begin()));
}

std::vector<std::string_view> Split(std::string_view text, char at) {
  std::vector<std::string_view> parts;
  while (!text.empty() && parts.size() < 400) {
    const size_t end = text.find(at);
    parts.push_back(text.substr(0, end));
    if (end == std::string_view::npos) break;
    text.remove_prefix(end + 1);
  }
  return parts;
}

std::optional<int> Signed(std::string_view text) {
  const bool negative = text.starts_with('-');
  if (negative || text.starts_with('+')) text.remove_prefix(1);
  const std::optional<int> number = Digits(text);
  if (!number) return std::nullopt;
  return negative ? -*number : *number;
}

// None for a rule this does not read.
std::optional<Rule> ReadRule(std::string_view text) {
  Rule rule;
  bool frequency = false;
  const std::string upper = UpperText(text);
  for (const std::string_view part : Split(upper, ';')) {
    if (part.empty()) continue;
    const size_t equals = part.find('=');
    if (equals == std::string_view::npos) return std::nullopt;
    const std::string_view name = part.substr(0, equals);
    const std::string_view value = part.substr(equals + 1);
    if (name == "FREQ") {
      frequency = true;
      if (value == "DAILY") rule.frequency = Frequency::kDaily;
      else if (value == "WEEKLY") rule.frequency = Frequency::kWeekly;
      else if (value == "MONTHLY") rule.frequency = Frequency::kMonthly;
      else if (value == "YEARLY") rule.frequency = Frequency::kYearly;
      else return std::nullopt;
    } else if (name == "INTERVAL" || name == "COUNT") {
      const std::optional<int> number = Digits(value);
      if (!number || *number < 1) return std::nullopt;
      if (name == "INTERVAL") rule.interval = *number;
      else rule.count = *number;
    } else if (name == "UNTIL") {
      rule.until = ReadWhen(value, std::string());
      if (!rule.until) return std::nullopt;
    } else if (name == "WKST") {
      const std::optional<int> day = WeekdayCode(value);
      if (!day) return std::nullopt;
      rule.week_start = *day;
    } else if (name == "BYDAY") {
      for (const std::string_view item : Split(value, ',')) {
        if (item.size() < 2) return std::nullopt;
        const std::optional<int> day = WeekdayCode(item.substr(item.size() - 2));
        const std::optional<int> ordinal = item.size() == 2 ? std::optional<int>(0) : Signed(item.substr(0, item.size() - 2));
        if (!day || !ordinal || *ordinal < -5 || *ordinal > 5) return std::nullopt;
        rule.by_day.push_back({*day, *ordinal});
      }
    } else if (name == "BYMONTHDAY" || name == "BYMONTH") {
      for (const std::string_view item : Split(value, ',')) {
        const std::optional<int> number = Signed(item);
        if (!number || *number == 0 || *number > (name == "BYMONTH" ? 12 : 31) || *number < (name == "BYMONTH" ? 1 : -31)) return std::nullopt;
        (name == "BYMONTH" ? rule.by_month : rule.by_month_day).push_back(*number);
      }
    } else {
      return std::nullopt;
    }
  }
  // A value written twice names nothing new: what is expanded is bounded by the values there are, not by how often they are written.
  const auto once = [](auto* values, auto key) {
    std::ranges::sort(*values, {}, key);
    const auto repeated = std::ranges::unique(*values, {}, key);
    values->erase(repeated.begin(), repeated.end());
  };
  once(&rule.by_day, [](const Weekday& day) { return std::pair<int, int>(day.ordinal, day.day); });
  once(&rule.by_month_day, [](int day) { return day; });
  once(&rule.by_month, [](int month) { return month; });
  if (!frequency || (!rule.by_day.empty() && !rule.by_month_day.empty())) return std::nullopt;
  const bool ordinals = std::ranges::any_of(rule.by_day, [](const Weekday& day) { return day.ordinal != 0; });
  if (ordinals && (rule.frequency == Frequency::kDaily || rule.frequency == Frequency::kWeekly)) return std::nullopt;
  if (rule.frequency == Frequency::kYearly && !rule.by_day.empty() && rule.by_month.empty()) return std::nullopt;
  if (rule.frequency == Frequency::kWeekly && !rule.by_month_day.empty()) return std::nullopt;
  return rule;
}

int DaysInMonth(int64_t year, int month) {
  return static_cast<int>(DaysFromCivil(month == 12 ? year + 1 : year, month == 12 ? 1 : month + 1, 1) - DaysFromCivil(year, month, 1));
}

// The days of one month a monthly or yearly rule names. `start` is the event's first day.
void MonthDays(const Rule& rule, int64_t year, int month, const CivilDate& start, std::vector<int64_t>* out) {
  const int length = DaysInMonth(year, month);
  const int64_t first = DaysFromCivil(year, month, 1);
  if (!rule.by_month_day.empty()) {
    for (const int wanted : rule.by_month_day) {
      const int day = wanted > 0 ? wanted : length + wanted + 1;
      if (day >= 1 && day <= length) out->push_back(first + day - 1);
    }
  } else if (!rule.by_day.empty()) {
    for (const Weekday& weekday : rule.by_day) {
      const int64_t one = first + (weekday.day - WeekdayOfDays(first) + 7) % 7;
      const int count = static_cast<int>((first + length - 1 - one) / 7) + 1;
      if (weekday.ordinal == 0) {
        for (int i = 0; i < count; ++i) out->push_back(one + 7 * i);
      } else {
        const int i = weekday.ordinal > 0 ? weekday.ordinal - 1 : count + weekday.ordinal;
        if (i >= 0 && i < count) out->push_back(one + 7 * i);
      }
    }
  } else if (start.day <= length) {
    out->push_back(first + start.day - 1);
  }
}

// The days of the `period`th repeat of the rule, in order. Returns how many candidates it took to find them, at least one.
size_t PeriodDays(const Rule& rule, int64_t period, const CivilDate& start, std::vector<int64_t>* out) {
  out->clear();
  const int64_t first = DaysFromCivil(start.year, start.month, start.day);
  const int64_t step = period * rule.interval;
  switch (rule.frequency) {
    case Frequency::kDaily: {
      const int64_t day = first + step;
      const CivilDate date = CivilFromDays(day);
      const bool weekday = rule.by_day.empty() || std::ranges::any_of(rule.by_day, [&](const Weekday& w) { return w.day == WeekdayOfDays(day); });
      const bool month = rule.by_month.empty() || std::ranges::find(rule.by_month, date.month) != rule.by_month.end();
      const bool month_day = rule.by_month_day.empty() || std::ranges::any_of(rule.by_month_day, [&](int wanted) {
        return date.day == (wanted > 0 ? wanted : DaysInMonth(date.year, date.month) + wanted + 1);
      });
      if (weekday && month && month_day) out->push_back(day);
      break;
    }
    case Frequency::kWeekly: {
      const int64_t week = first - (WeekdayOfDays(first) - rule.week_start + 7) % 7 + 7 * step;
      if (rule.by_day.empty()) {
        out->push_back(first + 7 * step);
      } else {
        for (const Weekday& weekday : rule.by_day) out->push_back(week + (weekday.day - rule.week_start + 7) % 7);
      }
      if (!rule.by_month.empty()) {
        std::erase_if(*out, [&](int64_t day) { return std::ranges::find(rule.by_month, CivilFromDays(day).month) == rule.by_month.end(); });
      }
      break;
    }
    case Frequency::kMonthly: {
      const int64_t months = start.year * 12 + start.month - 1 + step;
      const int month = static_cast<int>(months % 12) + 1;
      if (!rule.by_month.empty() && std::ranges::find(rule.by_month, month) == rule.by_month.end()) break;
      MonthDays(rule, months / 12, month, start, out);
      break;
    }
    case Frequency::kYearly: {
      const int64_t year = start.year + step;
      if (rule.by_month.empty()) {
        if (!rule.by_month_day.empty()) {
          MonthDays(rule, year, start.month, start, out);
        } else if (start.day <= DaysInMonth(year, start.month)) {
          out->push_back(DaysFromCivil(year, start.month, start.day));
        }
      } else {
        for (const int month : rule.by_month) MonthDays(rule, year, month, start, out);
      }
      break;
    }
  }
  const size_t candidates = std::max<size_t>(1, out->size());
  std::ranges::sort(*out);
  out->erase(std::unique(out->begin(), out->end()), out->end());
  return candidates;
}

// How many whole periods lie before the day `from`, less two: where a rule with no COUNT may start.
int64_t PeriodsBefore(const Rule& rule, const CivilDate& start, int64_t from) {
  const int64_t first = DaysFromCivil(start.year, start.month, start.day);
  if (from <= first) return 0;
  const CivilDate date = CivilFromDays(from);
  int64_t units = 0;
  switch (rule.frequency) {
    case Frequency::kDaily: units = from - first; break;
    case Frequency::kWeekly: units = (from - first) / 7; break;
    case Frequency::kMonthly: units = (date.year - start.year) * 12 + date.month - start.month; break;
    case Frequency::kYearly: units = date.year - start.year; break;
  }
  return std::max<int64_t>(0, units / rule.interval - 2);
}

struct Raw {
  std::string uid;
  std::string title;
  std::string place;
  std::optional<When> start;
  std::optional<When> end;
  std::optional<int64_t> duration;
  std::string rule;
  std::vector<When> except;
  std::optional<When> replaces;  // RECURRENCE-ID
  bool cancelled = false;
  bool unreadable = false;
};

// A text of the file, for the page. It is looked at whole, before it is cut.
std::string FetchedText(std::string_view value, const std::vector<std::string>& secret_addresses, std::string_view instead) {
  const std::string text = Unescape(value);
  if (!secret_addresses.empty() && RepeatsSecretAddress(text, secret_addresses)) return std::string(instead);
  return CleanFetchedText(text, kMaxFetchedText);
}

void Take(const Property& property, const std::vector<std::string>& secret_addresses, Raw* event) {
  const std::string& name = property.name;
  if (name == "SUMMARY") {
    event->title = FetchedText(property.value, secret_addresses, kRepeatsSecretTitle);
  } else if (name == "LOCATION") {
    event->place = FetchedText(property.value, secret_addresses, std::string_view());
  } else if (name == "UID") {
    event->uid = property.value.substr(0, 512);
  } else if (name == "DTSTART") {
    event->start = ReadWhen(property.value, property.zone);
    event->unreadable = event->unreadable || !event->start;
  } else if (name == "DTEND") {
    event->end = ReadWhen(property.value, property.zone);
  } else if (name == "DURATION") {
    event->duration = ReadDuration(property.value);
  } else if (name == "RRULE") {
    event->unreadable = event->unreadable || !event->rule.empty();
    event->rule = property.value.substr(0, 2048);
  } else if (name == "RDATE") {
    event->unreadable = true;
  } else if (name == "EXDATE") {
    for (const std::string_view item : Split(property.value, ',')) {
      if (const std::optional<When> when = ReadWhen(item, property.zone); when && event->except.size() < 1000) event->except.push_back(*when);
    }
  } else if (name == "RECURRENCE-ID") {
    event->replaces = ReadWhen(property.value, property.zone);
    event->unreadable = event->unreadable || property.range || !event->replaces;
  } else if (name == "STATUS") {
    event->cancelled = UpperText(property.value) == "CANCELLED";
  }
}

std::optional<int64_t> Instant(const When& when, const CalendarZone& zone) {
  if (when.utc) {
    return DaysFromCivil(when.time.date.year, when.time.date.month, when.time.date.day) * kDay + when.time.hour * 3600 + when.time.minute * 60 + when.time.second;
  }
  return zone(when.zone, when.time);
}

// What names one occurrence: the day, for an all-day event, else the instant.
std::optional<int64_t> Occurrence(const When& when, const CalendarZone& zone) {
  if (when.date_only) return DaysFromCivil(when.time.date.year, when.time.date.month, when.time.date.day);
  return Instant(when, zone);
}

struct Window {
  int64_t first_day = 0;  // days since 1970
  int64_t end_day = 0;
  int64_t start = 0;  // instants of the computer's own zone
  int64_t end = 0;
};

}  // namespace

Calendar ReadCalendar(std::string_view bytes, const CivilDate& today, int days, const CalendarZone& zone, const std::vector<std::string>& secret_addresses) {
  Calendar calendar;
  if (bytes.size() > kMaxFetchBytes) {
    calendar.problem = "is larger than 2 MiB";
    return calendar;
  }
  if (bytes.starts_with("\xEF\xBB\xBF")) bytes.remove_prefix(3);

  // ---- The events as written ----
  std::vector<Raw> events;
  std::vector<std::string> open;
  bool saw_calendar = false;
  bool too_many = false;
  std::string line;
  const auto read_line = [&]() {
    const std::optional<Property> property = ReadProperty(line);
    if (!property) return true;
    if (property->name == "BEGIN") {
      if (open.size() >= static_cast<size_t>(kMaxCalendarNesting)) return false;
      open.push_back(UpperText(property->value));
      if (open.size() == 1 && open.front() == "VCALENDAR") saw_calendar = true;
      if (open.back() == "VEVENT") {
        if (events.size() >= kMaxCalendarEvents) {
          too_many = true;
          open.back() = "IGNORED";
        } else {
          events.emplace_back();
        }
      }
    } else if (property->name == "END") {
      if (!open.empty()) open.pop_back();
    } else if (!open.empty() && open.back() == "VEVENT") {
      Take(*property, secret_addresses, &events.back());
    }
    return true;
  };
  bool nested_too_deeply = false;
  for (size_t at = 0; at <= bytes.size() && !nested_too_deeply;) {
    const size_t newline = std::min(bytes.find('\n', at), bytes.size());
    std::string_view physical = bytes.substr(at, newline - at);
    if (physical.ends_with('\r')) physical.remove_suffix(1);
    at = newline + 1;
    if (!physical.empty() && (physical.front() == ' ' || physical.front() == '\t')) {
      if (line.size() < kMaxCalendarLine) line += physical.substr(1, kMaxCalendarLine - line.size());
      continue;
    }
    if (!line.empty()) nested_too_deeply = !read_line();
    line = std::string(physical.substr(0, kMaxCalendarLine));
  }
  if (!line.empty() && !nested_too_deeply) nested_too_deeply = !read_line();
  if (nested_too_deeply) {
    calendar.problem = "is nested too deeply";
    return calendar;
  }
  if (!saw_calendar) {
    calendar.problem = "is not an iCalendar file";
    return calendar;
  }

  // ---- The days asked ----
  Window window;
  window.first_day = DaysFromCivil(today.year, today.month, today.day);
  window.end_day = window.first_day + std::max(days, 1);
  const std::optional<int64_t> start = zone(std::string_view(), {today, 0, 0, 0});
  const std::optional<int64_t> end = zone(std::string_view(), {CivilFromDays(window.end_day), 0, 0, 0});
  if (!start || !end) {
    calendar.problem = "cannot be placed in this computer's time zone";
    return calendar;
  }
  window.start = *start;
  window.end = *end;

  // The occurrences that another event replaces.
  std::set<std::pair<std::string, int64_t>> replaced;
  for (const Raw& event : events) {
    if (!event.replaces || event.uid.empty()) continue;
    if (const std::optional<int64_t> which = Occurrence(*event.replaces, zone)) replaced.insert({event.uid, *which});
  }

  size_t steps_left = kMaxRepeatStepsAll;
  bool out_of_steps = false;
  for (const Raw& event : events) {
    if (event.cancelled) continue;
    if (event.unreadable) {
      ++calendar.not_read;
      continue;
    }
    if (!event.start) continue;
    const When& first = *event.start;
    const int64_t first_day = DaysFromCivil(first.time.date.year, first.time.date.month, first.time.date.day);

    // How long it lasts: days for an all-day event, seconds otherwise. An end before the start is none at all.
    int64_t length = 0;
    if (first.date_only) {
      if (event.end) {
        length = DaysFromCivil(event.end->time.date.year, event.end->time.date.month, event.end->time.date.day) - first_day;
      } else if (event.duration) {
        length = *event.duration / kDay;
      }
      length = std::clamp<int64_t>(length, 1, kLongestEventDays);
    } else {
      if (event.end && !event.end->date_only) {
        const std::optional<int64_t> a = Instant(first, zone);
        const std::optional<int64_t> b = Instant(*event.end, zone);
        if (!a || !b) {
          ++calendar.not_read;
          continue;
        }
        length = *b - *a;
      } else if (event.duration) {
        length = *event.duration;
      }
      length = std::clamp<int64_t>(length, 0, kLongestEventDays * kDay);
    }

    std::set<int64_t> except;
    for (const When& when : event.except) {
      if (const std::optional<int64_t> which = Occurrence(when, zone)) except.insert(*which);
    }

    // The days an occurrence may begin on to reach the window, a zone's difference included.
    const int64_t lowest = window.first_day - (first.date_only ? length : length / kDay + 1) - 2;
    const int64_t highest = window.end_day + 2;
    std::vector<CalendarEvent> found;
    bool failed = false;

    // One occurrence, on the day `day`. False when nothing later can matter.
    const auto take = [&](int64_t day) {
      if (day > highest) return false;
      if (day < lowest) return true;
      CalendarEvent shown;
      shown.title = event.title.empty() ? std::string("(no title)") : event.title;
      shown.place = event.place;
      int64_t which = day;
      if (first.date_only) {
        shown.all_day = true;
        shown.first_day = CivilFromDays(day);
        shown.end_day = CivilFromDays(day + length);
        if (day >= window.end_day || day + length <= window.first_day) return true;
      } else {
        When when = first;
        when.time.date = CivilFromDays(day);
        const std::optional<int64_t> instant = Instant(when, zone);
        if (!instant) {
          failed = true;
          return false;
        }
        which = *instant;
        shown.start = *instant;
        shown.end = *instant + length;
        const bool over = length == 0 ? shown.start < window.start : shown.end <= window.start;
        if (over || shown.start >= window.end) return true;
      }
      if (except.contains(which) || (!event.rule.empty() && !event.replaces && replaced.contains({event.uid, which}))) return true;
      found.push_back(std::move(shown));
      return found.size() <= kMaxCalendarShown * 4;
    };

    if (event.rule.empty() || event.replaces) {
      take(first_day);
    } else {
      const std::optional<Rule> rule = ReadRule(event.rule);
      if (!rule) {
        ++calendar.not_read;
        continue;
      }
      // UNTIL: a date for an all-day event; else an instant.
      std::optional<int64_t> until_day;
      std::optional<int64_t> until_instant;
      if (rule->until) {
        until_day = DaysFromCivil(rule->until->time.date.year, rule->until->time.date.month, rule->until->time.date.day);
        if (!rule->until->date_only && !first.date_only) {
          When until = *rule->until;
          if (!until.utc) until.zone = first.zone;
          until_instant = Instant(until, zone);
        }
      }
      int64_t period = rule->count ? 0 : PeriodsBefore(*rule, first.time.date, lowest);
      int64_t made = 0;
      size_t steps = 0;
      std::vector<int64_t> in_period;
      bool more = true;
      // The start itself is always an occurrence, whatever the rule names.
      if (period == 0) {
        PeriodDays(*rule, 0, first.time.date, &in_period);
        if (!std::ranges::binary_search(in_period, first_day)) {
          ++made;
          more = take(first_day);
        }
      }
      for (; more; ++period) {
        if (steps > kMaxRepeatSteps || steps_left == 0) {
          out_of_steps = true;
          break;
        }
        const size_t candidates = PeriodDays(*rule, period, first.time.date, &in_period);
        steps += candidates;
        steps_left -= std::min(steps_left, candidates);
        // A rule that names no day in years (30 February) ends at the window too.
        const int64_t reach = first_day + period * rule->interval *
                                              (rule->frequency == Frequency::kDaily ? 1 : rule->frequency == Frequency::kWeekly ? 7 : rule->frequency == Frequency::kMonthly ? 28 : 365);
        if (reach > highest + 400) break;
        for (const int64_t day : in_period) {
          if (day < first_day) continue;
          if (rule->count && made >= *rule->count) {
            more = false;
            break;
          }
          if (until_day && day > *until_day + (until_instant ? 1 : 0)) {
            more = false;
            break;
          }
          if (until_instant && day >= *until_day - 1) {
            When when = first;
            when.time.date = CivilFromDays(day);
            const std::optional<int64_t> instant = Instant(when, zone);
            if (instant && *instant > *until_instant) {
              more = false;
              break;
            }
          }
          ++made;
          if (!take(day)) {
            more = false;
            break;
          }
        }
      }
      if (out_of_steps) failed = true;
      out_of_steps = false;
    }
    if (failed) {
      ++calendar.not_read;
      continue;
    }
    for (CalendarEvent& shown : found) calendar.events.push_back(std::move(shown));
    if (calendar.events.size() > kMaxCalendarEvents) break;
  }

  const auto order = [&](const CalendarEvent& event) {
    const int64_t at = event.all_day ? DaysFromCivil(event.first_day.year, event.first_day.month, event.first_day.day) * kDay : event.start;
    return std::pair<int64_t, int>(at, event.all_day ? 0 : 1);
  };
  std::ranges::stable_sort(calendar.events, [&](const CalendarEvent& a, const CalendarEvent& b) { return order(a) < order(b); });
  if (calendar.events.size() > kMaxCalendarShown) {
    calendar.more = calendar.events.size() - kMaxCalendarShown;
    calendar.events.resize(kMaxCalendarShown);
  }
  if (too_many) calendar.problem = "only the first " + std::to_string(kMaxCalendarEvents) + " events of the file were read";
  calendar.ok = true;
  return calendar;
}

}  // namespace crescent::config
