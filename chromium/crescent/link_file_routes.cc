// Copyright 2026 Crescent Authors. MIT License.
// links.toml as link-routing rules in front of every Profile's own: see link_file_routes.h.
#include "crescent/link_file_routes.h"

#include <algorithm>
#include <set>
#include <utility>

#include "base/logging.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "crescent/rules_file.h"

namespace crescent {

namespace {

LinkRouteMatch ToRouteMatch(config::LinkMatch match) {
  return match == config::LinkMatch::kSite ? LinkRouteMatch::kSite : LinkRouteMatch::kContains;
}

std::u16string SpaceNameById(const std::vector<config::SpaceName>& spaces, const std::string& id) {
  for (const config::SpaceName& space : spaces)
    if (space.id == id) return base::UTF8ToUTF16(space.name);
  return std::u16string();
}

}  // namespace

std::optional<std::string> NormalizeFileRoutePattern(config::LinkMatch match, std::string_view text) {
  return NormalizeRoutePattern(ToRouteMatch(match), base::UTF8ToUTF16(text));
}

config::PatternNormalizer FileRouteNormalizer() { return &NormalizeFileRoutePattern; }

std::vector<config::SpaceName> SpaceNamesFromRegistry(const base::DictValue& registry) {
  std::vector<config::SpaceName> spaces;
  const base::ListValue* records = registry.FindList("spaces");
  if (!records) return spaces;
  for (const auto& value : *records) {
    const auto* record = value.GetIfDict();
    const std::string* id = record ? record->FindString("id") : nullptr;
    if (!id || id->empty()) continue;
    const std::string* name = record->FindString("name");
    spaces.push_back({*id, name ? *name : std::string()});
  }
  return spaces;
}

std::optional<base::ListValue> OwnRoutesWithout(const base::ListValue& own, const LinkRoute& route) {
  std::vector<LinkRoute> routes = ReadLinkRoutes(own);
  const auto it = std::ranges::find_if(routes, [&route](const LinkRoute& other) {
    return other.match == route.match && other.pattern == route.pattern && other.space == route.space;
  });
  if (it == routes.end()) return std::nullopt;
  routes.erase(it);
  return WriteLinkRoutes(routes);
}

std::vector<LinkRoute> EffectiveLinkRoutes(const config::ProfileLinks& links, const base::ListValue& own) {
  std::vector<LinkRoute> routes;
  for (const config::AppliedRoute& applied : links.applied)
    routes.push_back({ToRouteMatch(applied.route.match), applied.route.pattern, applied.space_id});
  for (LinkRoute& route : ReadLinkRoutes(own)) routes.push_back(std::move(route));
  return routes;
}

std::optional<std::string> RouteLinkForProfile(std::string_view profile_name, const base::DictValue& registry, const base::ListValue& own, const GURL& url) {
  // rules.toml first, then links.toml, then the Profile's own rules; the first match wins.
  if (std::optional<std::string> space = RuleSpaceForLink(profile_name, registry, url)) return space;
  const std::vector<config::SpaceName> spaces = SpaceNamesFromRegistry(registry);
  const std::vector<LinkRoute> routes = EffectiveLinkRoutes(LinkFileRoutes::Get().ForProfile(profile_name, spaces), own);
  if (routes.empty()) return std::nullopt;
  std::set<std::string> ids;
  for (const config::SpaceName& space : spaces) ids.insert(space.id);
  return RouteLink(routes, url, ids);
}

std::string LinksFileProblem(const config::FileStatus& status) {
  if (status.state != config::FileState::kError && status.state != config::FileState::kUnreadable && status.state != config::FileState::kTooLarge) return std::string();
  return config::SummarizeStatus({status}).text + "; the last rules that read cleanly are still used";
}

LinkRoutesPage BuildLinkRoutesPage(const std::string& file_problem, const std::vector<std::string>& file_warnings, size_t file_more, const config::ProfileLinks& links,
                                   const std::vector<config::SpaceName>& spaces, const base::ListValue& own, bool own_writable) {
  LinkRoutesPage page;
  for (const config::AppliedRoute& applied : links.applied) {
    const LinkRoute route{ToRouteMatch(applied.route.match), applied.route.pattern, applied.space_id};
    page.from_file.push_back({route, applied.route.number, LinkRouteDescription(route, SpaceNameById(spaces, applied.space_id)), /*removable=*/false});
  }
  const std::vector<LinkRoute> own_routes = ReadLinkRoutes(own);
  for (const LinkRoute& route : own_routes) page.own.push_back({route, 0, LinkRouteDescription(route, SpaceNameById(spaces, route.space)), own_writable});
  page.own_removable = own_writable;
  page.can_add = own_writable && !spaces.empty() && own_routes.size() < kMaxLinkRoutes;
  // The status line and the page name the file in front of each, as they do for every file. The line that says the file itself could not be read already does.
  if (!file_problem.empty()) page.warnings.push_back(base::UTF8ToUTF16(file_problem));
  for (const std::string& line : file_warnings) page.warnings.push_back(base::UTF8ToUTF16(std::string(config::kLinksFileName) + ": " + line));
  for (const std::string& line : links.warnings) page.warnings.push_back(base::UTF8ToUTF16(std::string(config::kLinksFileName) + ": " + line));
  const size_t more = file_more + links.more_warnings;
  if (more > 0) page.warnings.push_back(base::StrCat({u"(and ", base::NumberToString16(more), u" more)"}));
  return page;
}

// static
LinkFileRoutes& LinkFileRoutes::Get() {
  static base::NoDestructor<LinkFileRoutes> instance;
  return *instance;
}

LinkFileRoutes::LinkFileRoutes() = default;
LinkFileRoutes::~LinkFileRoutes() = default;

void LinkFileRoutes::Attach(ConfigService* service) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (service_ == service) return;
  if (service_) service_->RemoveObserver(this);
  service_ = service;
  if (!service) return;
  service->AddObserver(this);
  bool changed = false;
  if (const config::LinksResolved* resolved = service->links_resolved()) changed = Apply(*resolved);
  if (const config::FileStatus* status = service->status(config::kLinksFileName)) changed = SetFileProblem(LinksFileProblem(*status)) || changed;
  if (!profile_names_.empty()) service->SetProfileNames(profile_names_);
  if (changed) subscribers_.Notify();
}

void LinkFileRoutes::Preload(config::LinksResolved resolved) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  Apply(std::move(resolved));
}

void LinkFileRoutes::Detach(ConfigService* service) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!service || service_ != service) return;
  service_->RemoveObserver(this);
  service_ = nullptr;
}

void LinkFileRoutes::ResetForTesting() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (service_) service_->RemoveObserver(this);
  service_ = nullptr;
  routes_.clear();
  warnings_.clear();
  more_warnings_ = 0;
  file_problem_.clear();
  profile_names_.clear();
  subscribers_.Notify();
}

void LinkFileRoutes::SetProfileNames(std::vector<std::string> names) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (names == profile_names_) return;
  profile_names_ = std::move(names);
  if (service_) service_->SetProfileNames(profile_names_);
  subscribers_.Notify();
}

config::ProfileLinks LinkFileRoutes::ForProfile(std::string_view profile_name, const std::vector<config::SpaceName>& spaces) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return config::ApplyToProfile(routes_, profile_name, spaces, profile_names_);
}

base::CallbackListSubscription LinkFileRoutes::Subscribe(base::RepeatingClosure callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return subscribers_.Add(std::move(callback));
}

void LinkFileRoutes::OnConfigFileChanged(const std::string& file, const config::Value&, const config::FileStatus& status) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (file != config::kLinksFileName || !service_) return;
  // The service resolved the file once, on its own sequence, before it told anyone. A file that does not parse keeps its last good rules (the service's value is
  // that); an edit that changes nothing tells nobody. A change of the file's own problem alone (it stopped parsing) is news for the Links page.
  bool changed = false;
  if (const config::LinksResolved* resolved = service_->links_resolved()) changed = Apply(*resolved);
  changed = SetFileProblem(LinksFileProblem(status)) || changed;
  if (changed) subscribers_.Notify();
}

bool LinkFileRoutes::SetFileProblem(std::string problem) {
  if (problem == file_problem_) return false;
  file_problem_ = std::move(problem);
  return true;
}

bool LinkFileRoutes::Apply(config::LinksResolved resolved) {
  const bool changed = resolved.routes != routes_ || resolved.warnings != warnings_ || resolved.more_warnings != more_warnings_;
  routes_ = std::move(resolved.routes);
  warnings_ = std::move(resolved.warnings);
  more_warnings_ = resolved.more_warnings;
  return changed;
}

}  // namespace crescent
