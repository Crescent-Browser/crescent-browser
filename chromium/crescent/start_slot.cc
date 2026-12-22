// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/start_slot.h"

#include <algorithm>
#include <cstdio>
#include <utility>

namespace crescent {

namespace {

constexpr std::string_view kModPrefix = "mod:";
constexpr std::string_view kPageAddressStart = "chrome://crescent-start/?page=";
constexpr std::string_view kNewTabAddress = "chrome://newtab/";
constexpr std::string_view kMarkRef = "#crescent-new-tab=";
constexpr std::string_view kWaitRef = "#crescent-wait=";

struct Registry {
  std::map<std::string, ModStartAddresses> owners;
  std::map<std::string, std::string> secrets;
  ModStartPagesChanged observer = nullptr;
};

// Leaked on purpose: nothing here needs a destructor at exit.
Registry& Listed() {
  static Registry* const registry = new Registry();
  return *registry;
}

std::string_view Document(std::string_view address) { return address.substr(0, address.find_first_of("?#")); }

const SlotPage* FindPage(const SlotFacts& facts, std::string_view id) {
  for (const SlotPage& page : facts.pages) {
    if (page.id == id) return &page;
  }
  return nullptr;
}

// Why `name` (as an entry writes it) cannot be shown; empty when it can.
std::string WhyNot(const SlotFacts& facts, const std::string& name) {
  if (name.starts_with(kModPrefix)) {
    const std::string mod = name.substr(kModPrefix.size());
    if (facts.mods.contains(mod)) return std::string();
    const auto reason = facts.mod_reasons.find(mod);
    return reason != facts.mod_reasons.end() ? reason->second : "the mod " + mod + " is not installed";
  }
  const SlotPage* page = FindPage(facts, name);
  if (!page) return "there is no folder pages/" + name;
  if (!page->loaded) return page->problem.empty() ? "it has not been read" : "it does not read: " + page->problem;
  return std::string();
}

std::string AddressOf(const ModStartAddresses& mods, const std::string& name) {
  if (name.empty()) return std::string();
  if (name.starts_with(kModPrefix)) {
    const auto found = mods.find(name.substr(kModPrefix.size()));
    return found == mods.end() ? std::string() : found->second;
  }
  return std::string(kPageAddressStart) + name;
}

std::vector<std::string> Named(const config::PagesSchedule& schedule) {
  std::vector<std::string> names;
  auto add = [&names](const std::string& name) {
    if (!name.empty() && std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
  };
  for (const config::OpenEntry& entry : schedule.entries) add(entry.page);
  add(schedule.default_page);
  return names;
}

config::ScheduleAnswer Ask(const config::PagesSchedule& schedule, const std::vector<std::string>& unavailable, const SlotInputs& inputs, int64_t now) {
  config::ScheduleInputs asked;
  asked.now = now;
  asked.zone = inputs.zone ? inputs.zone(now) : config::ZoneRules();
  asked.event = inputs.event;
  asked.private_window = inputs.private_window;
  asked.safe_mode = inputs.safe_mode;
  asked.unavailable = unavailable;
  return config::AnswerSchedule(schedule, asked);
}

std::string Words(const SlotFacts& facts, const std::string& name) {
  if (name.empty()) return "Crescent's own empty page";
  if (name.starts_with(kModPrefix)) return "the start page of the mod " + name.substr(kModPrefix.size());
  const SlotPage* page = FindPage(facts, name);
  return page && !page->title.empty() ? "\"" + page->title + "\"" : "pages/" + name;
}

std::string Clock(int minute) {
  char text[8];
  std::snprintf(text, sizeof(text), "%02d:%02d", (minute / 60) % 24, minute % 60);
  return text;
}

std::string EntryWords(const config::OpenEntry& entry) {
  std::string days;
  if (entry.days != config::kAllDays) {
    for (int day = 0; day < 7; ++day) {
      if (entry.days & (1 << day)) days += (days.empty() ? "" : ", ") + std::string(config::WeekdayName(day));
    }
  }
  std::string time;
  if (entry.has_from || entry.has_to) time = Clock(entry.from_minute) + " to " + Clock(entry.to_minute);
  std::string out = entry.Label() + " in pages.toml";
  if (!days.empty() || !time.empty()) out += " (" + days + (days.empty() || time.empty() ? "" : " ") + time + ")";
  return out;
}

}  // namespace

SlotPage::SlotPage() = default;
SlotPage::SlotPage(const SlotPage&) = default;
SlotPage& SlotPage::operator=(const SlotPage&) = default;
SlotPage::SlotPage(SlotPage&&) = default;
SlotPage& SlotPage::operator=(SlotPage&&) = default;
SlotPage::~SlotPage() = default;
SlotFacts::SlotFacts() = default;
SlotFacts::SlotFacts(const SlotFacts&) = default;
SlotFacts& SlotFacts::operator=(const SlotFacts&) = default;
SlotFacts::SlotFacts(SlotFacts&&) = default;
SlotFacts& SlotFacts::operator=(SlotFacts&&) = default;
SlotFacts::~SlotFacts() = default;
SlotInputs::SlotInputs() = default;
SlotInputs::SlotInputs(const SlotInputs&) = default;
SlotInputs& SlotInputs::operator=(const SlotInputs&) = default;
SlotInputs::SlotInputs(SlotInputs&&) = default;
SlotInputs& SlotInputs::operator=(SlotInputs&&) = default;
SlotInputs::~SlotInputs() = default;
SlotAnswer::SlotAnswer() = default;
SlotAnswer::SlotAnswer(const SlotAnswer&) = default;
SlotAnswer& SlotAnswer::operator=(const SlotAnswer&) = default;
SlotAnswer::SlotAnswer(SlotAnswer&&) = default;
SlotAnswer& SlotAnswer::operator=(SlotAnswer&&) = default;
SlotAnswer::~SlotAnswer() = default;
PagesSettingsRow::PagesSettingsRow() = default;
PagesSettingsRow::PagesSettingsRow(const PagesSettingsRow&) = default;
PagesSettingsRow& PagesSettingsRow::operator=(const PagesSettingsRow&) = default;
PagesSettingsRow::PagesSettingsRow(PagesSettingsRow&&) = default;
PagesSettingsRow& PagesSettingsRow::operator=(PagesSettingsRow&&) = default;
PagesSettingsRow::~PagesSettingsRow() = default;
PagesSettings::PagesSettings() = default;
PagesSettings::PagesSettings(const PagesSettings&) = default;
PagesSettings& PagesSettings::operator=(const PagesSettings&) = default;
PagesSettings::PagesSettings(PagesSettings&&) = default;
PagesSettings& PagesSettings::operator=(PagesSettings&&) = default;
PagesSettings::~PagesSettings() = default;
SlotPage::SlotPage(std::string id, std::string title, std::string problem, bool loaded)
    : id(std::move(id)), title(std::move(title)), problem(std::move(problem)), loaded(loaded) {}

void SetModStartPagesObserver(ModStartPagesChanged observer) { Listed().observer = observer; }

void SetModStartPages(const std::string& owner, ModStartAddresses pages) {
  Registry& registry = Listed();
  ModStartAddresses& kept = registry.owners[owner];
  std::vector<std::string> gone;
  for (const auto& [mod, address] : kept) {
    const bool still = std::any_of(pages.begin(), pages.end(), [&address](const auto& page) { return SameDocumentAddress(page.second, address); });
    if (!still) gone.push_back(address);
  }
  kept = std::move(pages);
  if (registry.observer) registry.observer(owner, gone);
}

void ForgetModStartPages(const std::string& owner) { Listed().owners.erase(owner); }

ModStartAddresses ModStartPagesOf(const std::string& owner) {
  const auto found = Listed().owners.find(owner);
  return found == Listed().owners.end() ? ModStartAddresses() : found->second;
}

bool SameDocumentAddress(std::string_view a, std::string_view b) { return Document(a) == Document(b); }

void SetNewTabMark(const std::string& owner, const std::string& secret) { Listed().secrets[owner] = secret; }

void ForgetNewTabMark(const std::string& owner) { Listed().secrets.erase(owner); }

std::string MarkedAddress(std::string_view address, std::string_view secret) { return std::string(address.substr(0, address.find('#'))) + std::string(kMarkRef) + std::string(secret); }

std::string UnmarkedAddress(std::string_view address) { return std::string(address.substr(0, address.find(kMarkRef))); }

bool HasNewTabMark(const std::string& owner, std::string_view address, std::string_view tab_address) {
  const auto found = Listed().secrets.find(owner);
  if (tab_address != kNewTabAddress || found == Listed().secrets.end() || found->second.empty()) return false;
  return address.ends_with(std::string(kMarkRef) + found->second);
}

std::string WaitingAddress(std::string_view blank, std::string_view secret, int number) {
  return std::string(blank) + std::string(kWaitRef) + std::string(secret) + "." + std::to_string(number);
}

std::optional<int> WaitingNumber(std::string_view address, std::string_view secret) {
  const std::string start = std::string(kWaitRef) + std::string(secret) + ".";
  const size_t at = address.find(start);
  if (at == std::string_view::npos) return std::nullopt;
  const std::string_view digits = address.substr(at + start.size());
  if (digits.empty() || digits.size() > 9) return std::nullopt;
  int number = 0;
  for (const char digit : digits) {
    if (digit < '0' || digit > '9') return std::nullopt;
    number = number * 10 + (digit - '0');
  }
  return number;
}

bool MayFill(const FillFacts& tab) {
  return tab.loaded && tab.only_entry && tab.new_tab && !tab.pending && !tab.used && !tab.pinned && !tab.split && !tab.closing && !tab.bar_open;
}

bool IsPageUseKey(int windows_key_code, bool command_or_control) {
  // Shift, Control, Alt, the two Windows or left and right Command keys, the right Command key of a Mac, and Command of other layouts.
  if ((windows_key_code >= 16 && windows_key_code <= 18) || (windows_key_code >= 91 && windows_key_code <= 93) || windows_key_code == 224) return false;
  if (!command_or_control) return true;
  return windows_key_code == 'V' || windows_key_code == 'X' || windows_key_code == 'Z';
}

std::vector<std::string> UnavailableNames(const config::PagesSchedule& schedule, const SlotFacts& facts) {
  std::vector<std::string> unavailable;
  for (const std::string& name : Named(schedule)) {
    if (!WhyNot(facts, name).empty()) unavailable.push_back(name);
  }
  return unavailable;
}

std::string NewTabAddress(const config::PagesSchedule& schedule, const ModStartAddresses& mods, const std::vector<std::string>& unavailable, int64_t now, int32_t offset,
                          config::ScheduleEvent event, bool safe_mode) {
  config::ScheduleInputs asked;
  asked.now = now;
  asked.zone.offset = offset;
  asked.event = event;
  asked.safe_mode = safe_mode;
  asked.unavailable = unavailable;
  asked.find_next_change = false;
  return AddressOf(mods, config::AnswerSchedule(schedule, asked).page);
}

SlotAnswer AnswerSlot(const config::PagesSchedule& schedule, const SlotFacts& facts, const SlotInputs& inputs) {
  SlotAnswer answer;
  const std::vector<std::string> unavailable = UnavailableNames(schedule, facts);
  answer.schedule = Ask(schedule, unavailable, inputs, inputs.now);
  for (const size_t index : answer.schedule.skipped) {
    const config::OpenEntry& entry = schedule.entries[index];
    answer.skipped.push_back(entry.Label() + " is passed over: " + WhyNot(facts, entry.page));
  }
  // `default` that cannot be shown is not used; say so when nothing else was found.
  if (answer.schedule.why == config::ScheduleWhy::kNothing && !schedule.default_page.empty()) {
    const std::string why = WhyNot(facts, schedule.default_page);
    if (!why.empty()) answer.skipped.push_back("default is passed over: " + why);
  }
  answer.page = answer.schedule.page;
  answer.address = AddressOf(facts.mods, answer.page);
  if (answer.address.empty()) answer.page.clear();
  return answer;
}

std::vector<std::string> SlotProblems(const config::PagesSchedule& schedule, const SlotFacts& facts) {
  std::vector<std::string> problems;
  for (const std::string& name : Named(schedule)) {
    const std::string why = WhyNot(facts, name);
    if (!why.empty()) problems.push_back("\"" + name + "\": " + why);
  }
  return problems;
}

bool ScheduleNamesPages(const config::PagesSchedule& schedule) {
  const std::vector<std::string> names = Named(schedule);
  return std::any_of(names.begin(), names.end(), [](const std::string& name) { return !name.starts_with(kModPrefix); });
}

bool ScheduleNamesMods(const config::PagesSchedule& schedule) {
  const std::vector<std::string> names = Named(schedule);
  return std::any_of(names.begin(), names.end(), [](const std::string& name) { return name.starts_with(kModPrefix); });
}

PagesSettings BuildPagesSettings(const config::PagesSchedule& schedule, const std::string& schedule_error, const SlotFacts& facts, const SlotInputs& inputs) {
  PagesSettings view;
  const SlotAnswer answer = AnswerSlot(schedule, facts, inputs);
  view.now = "A new tab opens " + Words(facts, answer.page) + ".";
  switch (answer.schedule.why) {
    case config::ScheduleWhy::kRestricted:
      view.why = inputs.safe_mode ? "Safe mode is on." : "A private or Guest window always gets the empty page.";
      break;
    case config::ScheduleWhy::kEntry:
      view.why = "Because " + EntryWords(schedule.entries[answer.schedule.entry]) + " matches now.";
      break;
    case config::ScheduleWhy::kDefault:
      view.why = "No entry matches now, so default in pages.toml is used.";
      break;
    case config::ScheduleWhy::kNothing:
      view.why = schedule.entries.empty() && schedule.default_page.empty() ? "pages.toml names no page." : "No entry matches now.";
      break;
    case config::ScheduleWhy::kBadZone:
      view.why = "The time zone cannot be read: " + answer.schedule.problem;
      break;
  }
  view.notes = answer.skipped;
  if (answer.schedule.next_change) {
    const std::vector<std::string> unavailable = UnavailableNames(schedule, facts);
    const config::ScheduleAnswer then = Ask(schedule, unavailable, inputs, *answer.schedule.next_change);
    const std::string page = AddressOf(facts.mods, then.page).empty() ? std::string() : then.page;
    view.next = "From " + std::string(config::WeekdayName(then.local.weekday)) + " " + Clock(then.local.hour * 60 + then.local.minute) + ": " + Words(facts, page) + ".";
  } else {
    view.next = "Nothing changes in the next eight days.";
  }
  if (!schedule_error.empty()) {
    view.problem = "pages.toml was not read: " + schedule_error;
  } else {
    for (const std::string& warning : schedule.warnings) view.problem += (view.problem.empty() ? "" : "\n") + warning;
  }
  for (const SlotPage& page : facts.pages) {
    PagesSettingsRow row;
    row.id = page.id;
    row.title = page.title.empty() ? page.id : page.title;
    row.state = !page.loaded ? "Does not read: " + page.problem : !page.problem.empty() ? "Showing the last good version: " + page.problem : "Ready";
    if (page.id == answer.page) row.state += ". Opens now";
    row.open = page.loaded;
    row.folder = true;
    view.rows.push_back(std::move(row));
  }
  std::set<std::string> mods;
  for (const auto& [mod, address] : facts.mods) mods.insert(mod);
  for (const std::string& name : Named(schedule)) {
    if (name.starts_with(kModPrefix)) mods.insert(name.substr(kModPrefix.size()));
  }
  for (const std::string& mod : mods) {
    PagesSettingsRow row;
    row.id = std::string(kModPrefix) + mod;
    row.title = "Start page of " + mod;
    const std::string why = WhyNot(facts, row.id);
    row.state = why.empty() ? "Ready" : why;
    if (row.id == answer.page) row.state += ". Opens now";
    row.open = why.empty();
    view.rows.push_back(std::move(row));
  }
  return view;
}

}  // namespace crescent
