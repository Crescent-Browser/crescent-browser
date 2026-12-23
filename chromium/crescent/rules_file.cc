// Copyright 2026 Crescent Authors. MIT License.
// rules.toml in the browser: see rules_file.h.
#include "crescent/rules_file.h"

#include <algorithm>
#include <utility>

#include "base/strings/strcat.h"
#include "base/strings/utf_string_conversions.h"
#include "crescent/link_routing.h"
#include "crescent/workspace_registry.h"
#include "native/core/config/commands_map.h"  // ShownText

namespace crescent {

namespace {

// The registry's Spaces as (id, name).
std::vector<std::pair<std::string, std::string>> RegistrySpaces(const base::DictValue& registry) {
  std::vector<std::pair<std::string, std::string>> spaces;
  const base::ListValue* records = registry.FindList("spaces");
  if (!records) return spaces;
  for (const auto& value : *records) {
    const auto* record = value.GetIfDict();
    const std::string* id = record ? record->FindString("id") : nullptr;
    // A Space that is being made (the Create a Space panel) is no destination, for pins or links.
    if (!id || id->empty() || IsDraftSpaceRecord(*record)) continue;
    const std::string* name = record->FindString("name");
    spaces.emplace_back(*id, name ? *name : std::string());
  }
  return spaces;
}

std::u16string Wide(std::string_view text) { return base::UTF8ToUTF16(text); }
// What a person wrote in a file, as it is shown: controls become spaces and a long text is cut.
std::u16string Shown(std::string_view text) { return Wide(config::ShownText(text)); }

// "Links to github.com or gitlab.com containing “/pull/” open in Work".
std::u16string RuleDescription(const config::Rule& rule) {
  std::u16string text = u"Links";
  for (size_t i = 0; i < rule.sites.size(); ++i) {
    text = base::StrCat({text, i == 0 ? u" to " : u" or ", Shown(rule.sites[i])});
  }
  if (!rule.contains.empty()) text = base::StrCat({text, u" containing “", Shown(rule.contains), u"”"});
  if (!rule.title.empty()) text = base::StrCat({text, u" titled “", Shown(rule.title), u"”"});
  if (!rule.tagged.empty()) text = base::StrCat({text, u" tagged ", Shown(rule.tagged)});
  return base::StrCat({text, u" open in ", Shown(*rule.space)});
}

}  // namespace

RuleKeepShare::RuleKeepShare() = default;
RuleKeepShare::~RuleKeepShare() = default;

std::optional<int> RuleKeepShare::Set(int page, bool wants) {
  if (wants) {
    if (kept_.contains(page) || std::ranges::find(waiting_, page) != waiting_.end()) return std::nullopt;
    if (kept_.size() < kMaxRuleKeptTabsPerWindow) {
      kept_.insert(page);
    } else {
      waiting_.push_back(page);
    }
    return std::nullopt;
  }
  std::erase(waiting_, page);
  if (kept_.erase(page) == 0 || waiting_.empty()) return std::nullopt;
  const int next = waiting_.front();
  waiting_.erase(waiting_.begin());
  kept_.insert(next);
  return next;
}

// static
RulesFile& RulesFile::Get() {
  static base::NoDestructor<RulesFile> instance;
  return *instance;
}

RulesFile::RulesFile() = default;
RulesFile::~RulesFile() = default;

void RulesFile::Attach(ConfigService* service) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (service_ == service) return;
  if (service_) service_->RemoveObserver(this);
  service_ = service;
  if (!service) return;
  service->AddObserver(this);
  Look();
}

void RulesFile::Detach(ConfigService* service) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!service || service_ != service) return;
  service_->RemoveObserver(this);
  service_ = nullptr;
}

void RulesFile::ResetForTesting() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (service_) service_->RemoveObserver(this);
  service_ = nullptr;
  rules_ = config::RulesResolved();
  subscribers_.Notify();
}

base::CallbackListSubscription RulesFile::Subscribe(base::RepeatingClosure callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return subscribers_.Add(std::move(callback));
}

void RulesFile::OnConfigFileChanged(const std::string& file, const config::Value&, const config::FileStatus&) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (file == config::kRulesFileName || file == config::kLocalRulesFileName) Look();
}

void RulesFile::OnModeChanged() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Look();
}

void RulesFile::Look() {
  if (!service_) return;
  const config::RulesResolved* own = service_->rules_resolved();
  config::RulesResolved rules = service_->RulesWithMode(own ? *own : config::RulesResolved());
  if (rules == rules_) return;
  rules_ = std::move(rules);
  subscribers_.Notify();
}

config::RuleOutcome RuleOutcomeForPage(const GURL& url, std::string_view title, std::string_view profile_name, const base::DictValue& registry) {
  const config::RulesResolved& rules = RulesFile::Get().rules();
  if (rules.rules.empty()) return config::RuleOutcome();
  config::RuleSubject subject;
  if (url.is_valid() && url.SchemeIsHTTPOrHTTPS()) {
    // The host as the address has it: the core drops the one trailing dot itself.
    subject.host = std::string(url.host());
    subject.address = RouteSearchText(url);
  }
  subject.title = std::string(title);
  subject.profile = std::string(profile_name);
  for (auto& [id, name] : RegistrySpaces(registry)) subject.spaces.push_back(std::move(name));
  return config::EvaluateRules(rules, subject);
}

std::optional<std::string> RuleSpaceForLink(std::string_view profile_name, const base::DictValue& registry, const GURL& url) {
  // The title of a link that is arriving is not known.
  const config::RuleOutcome outcome = RuleOutcomeForPage(url, std::string_view(), profile_name, registry);
  if (!outcome.space) return std::nullopt;
  for (const auto& [id, name] : RegistrySpaces(registry)) {
    if (config::SameName(outcome.space->value, name)) return id;
  }
  return std::nullopt;
}

std::vector<config::NamedSpace> NamedSpacesFrom(const base::DictValue& registry, const base::DictValue& folders) {
  std::vector<config::NamedSpace> spaces;
  for (auto& [id, name] : RegistrySpaces(registry)) spaces.push_back({std::move(id), std::move(name), {}});
  const base::ListValue* records = folders.FindList("folders");
  if (!records) return spaces;
  for (const auto& value : *records) {
    const auto* record = value.GetIfDict();
    if (!record) continue;
    const std::string* id = record->FindString("id");
    const std::string* name = record->FindString("name");
    const std::string* space = record->FindString("space_id");
    const std::string* parent = record->FindString("parent_id");
    if (!id || !name || !space || !parent) continue;
    const auto at = std::ranges::find(spaces, *space, &config::NamedSpace::id);
    if (at != spaces.end()) at->folders.push_back({*id, *name, *parent});
  }
  return spaces;
}

std::vector<std::string> RuleNotesForProfile(std::string_view profile_name, const base::DictValue& registry, const base::DictValue& folders,
                                             const std::vector<std::string>& all_profile_names) {
  return config::CheckRuleNames(RulesFile::Get().rules(), profile_name, NamedSpacesFrom(registry, folders), all_profile_names);
}

RulePinPlace::RulePinPlace() = default;
RulePinPlace::RulePinPlace(const RulePinPlace&) = default;
RulePinPlace& RulePinPlace::operator=(const RulePinPlace&) = default;
RulePinPlace::~RulePinPlace() = default;

RulePinPlace DecideRulePin(const config::RuleOutcome& outcome, std::string_view current_space, const std::vector<config::NamedSpace>& spaces) {
  RulePinPlace result;
  if (!outcome.pin_to) return result;
  const config::PinPlace place = config::FindPinPlace(outcome.pin_to->value, current_space, spaces);
  if (!place.ok) {
    result.notice = Wide(place.problem);
    return result;
  }
  result.move = true;
  result.space = place.space_id;
  result.folder = place.folder_id;
  const auto space = std::ranges::find(spaces, place.space_id, &config::NamedSpace::id);
  std::u16string path;
  for (std::string folder = place.folder_id; !folder.empty() && space != spaces.end();) {
    const auto at = std::ranges::find(space->folders, folder, &config::NamedFolder::id);
    if (at == space->folders.end()) break;
    path = base::StrCat({u" › ", Wide(at->name), path});
    folder = at->parent;
  }
  const std::u16string where = base::StrCat({space == spaces.end() ? std::u16string() : Wide(space->name), path});
  result.held = base::StrCat({u"Pinned here: a tab of a group or split view is not moved to ", where});
  // "Pinned to Work › Reviews": the window stays where it is, so it says where the pin went.
  if (place.space_id != current_space) result.notice = base::StrCat({u"Pinned to ", where});
  return result;
}

bool RulePinMayMove(const RulePinPlace& place, std::string_view current_space, bool was_grouped_or_split) {
  return place.move && (!was_grouped_or_split || place.space == current_space);
}

bool PeekWithRule(const config::RuleOutcome& outcome, bool profile_setting) { return outcome.peek ? outcome.peek->value : profile_setting; }

int ArchiveHoursWithRule(const config::RuleOutcome& outcome, int profile_hours) {
  return outcome.archive_hours ? outcome.archive_hours->value : profile_hours;
}

bool AnyRuleSetsArchive(const config::RulesResolved& rules) {
  return std::ranges::any_of(rules.rules, [](const config::Rule& rule) { return rule.archive_hours.has_value(); });
}

std::optional<std::string> SharedSpaceOfARoute(const std::vector<config::FileRoute>& routes, std::string_view profile_name, const base::DictValue& registry) {
  const auto spaces = RegistrySpaces(registry);
  for (const config::FileRoute& route : routes) {
    if (!route.profile.empty() && !config::SameName(route.profile, profile_name)) continue;
    const auto count = std::ranges::count_if(spaces, [&](const auto& space) { return config::SameName(route.space, space.second); });
    if (count > 1) return route.space;
  }
  return std::nullopt;
}

std::vector<RuleRouteRow> RuleRouteRows(const config::RulesResolved& rules, std::string_view profile_name) {
  std::vector<RuleRouteRow> rows;
  for (const config::Rule& rule : rules.rules) {
    if (!rule.space || (!rule.profile.empty() && !config::SameName(rule.profile, profile_name))) continue;
    rows.push_back({RuleDescription(rule), base::StrCat({u"rules.toml: ", Wide(rule.id)})});
  }
  return rows;
}

}  // namespace crescent
