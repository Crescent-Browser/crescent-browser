// Copyright 2026 Crescent Authors. MIT License.
// links.toml as link-routing rules in front of every Profile's own (issue #279, PR 5a).
//
// The file belongs to the person, not to a Profile, but a Space exists in one Profile. So the file names a Space by its NAME and the browser looks the name up in the
// Profile a link is routed for, when it is routed (not when the file is read): renaming, adding or removing a Space changes the result at once. The rules of the
// file, in file order and only those that apply to the Profile (no `profile`, or `profile` naming it) whose Space name is one of its Spaces, come first; the
// Profile's own rules (kLinkRoutesPref, edited in Settings › Links) follow, unchanged. The first rule that matches wins, as before. The parsing and the checks of
// each entry, the cap and the name-matching rules are in native/core/config/links_map.h; this file adds what needs Chromium: GURL normalization of the patterns
// (the same as Settings' "Site is" and "Link contains"), the Space registry, the service's live reload, and the model Settings › Links draws.
//
// Settings never writes links.toml, and a Profile's own rules are never copied into it. Settings > Links can copy the file's routes to the clipboard as rules.toml
// text (config::LinksAsRules), which writes nothing.
//
// Everything here runs on the UI thread. The entries of the file are checked and normalized once, on the config service's file sequence (the service hands the result
// over with the file's value, ConfigService::links_resolved); nothing here normalizes them again.
#ifndef CRESCENT_LINK_FILE_ROUTES_H_
#define CRESCENT_LINK_FILE_ROUTES_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/no_destructor.h"
#include "base/memory/raw_ptr.h"
#include "base/sequence_checker.h"
#include "base/strings/utf_string_conversions.h"
#include "base/values.h"
#include "crescent/config_service.h"
#include "crescent/link_routing.h"
#include <native/core/config/links_map.h>

class Profile;

namespace crescent {

// The normalization Settings applies to the text a person types (NormalizeRoutePattern), for the patterns of the file. Safe on any thread.
std::optional<std::string> NormalizeFileRoutePattern(config::LinkMatch match, std::string_view text);
config::PatternNormalizer FileRouteNormalizer();

// The name links.toml's `profile` is compared with: the Profile's name as Profiles shows it (the local profile name), in UTF-8. Settings, the routing of a link
// (quick_window.cc) and the list of Profile names the service checks the file against all use this one function (links_file_smoke checks that they do). The overload
// for a Profile is in library_profile_observer.cc.
inline std::string LinkRouteProfileName(std::u16string_view display_name) { return base::UTF16ToUTF8(display_name); }
std::string LinkRouteProfileName(Profile* profile);

// The Profile's own list without `route` (the first rule that is the same, as Settings' Remove has always found it), or none when the list holds no such rule. The
// file's rules are never in this list, so a rule of the file that reads the same as an own rule is untouched by removing the own one.
std::optional<base::ListValue> OwnRoutesWithout(const base::ListValue& own, const LinkRoute& route);

// The Spaces of a Profile as its registry (kWorkspaceRegistryPref) holds them, in the registry's order. A record without a name has an empty one, which matches
// nothing.
std::vector<config::SpaceName> SpaceNamesFromRegistry(const base::DictValue& registry);

// The rules a link is routed by: the file's rules that apply (`links`), then the Profile's own (`own`, kLinkRoutesPref). The first match wins (RouteLink).
std::vector<LinkRoute> EffectiveLinkRoutes(const config::ProfileLinks& links, const base::ListValue& own);

// The Space (its id) a link goes to for the Profile named `profile_name`, whose Spaces are in `registry` and whose own rules are `own`: rules.toml's rules that set
// `space` first (crescent/rules_file.h), then links.toml's rules that apply to it (names looked up in the registry now), then its own; the first match wins. None when no rule matches (or a rule's Space no longer exists).
std::optional<std::string> RouteLinkForProfile(std::string_view profile_name, const base::DictValue& registry, const base::ListValue& own, const GURL& url);

// What the Links page says when links.toml itself could not be read: "links.toml, line 3: <message>; the last rules that read cleanly are still used". Empty when the
// file is fine (or missing). Made from the same text as the status line (config::SummarizeStatus).
std::string LinksFileProblem(const config::FileStatus& status);

// What Settings › Links › Link Routing shows for one Profile.
struct LinkRoutesPage {
  struct Row {
    LinkRoute route;
    size_t number = 0;  // a row of links.toml: the route's number in the file
    std::u16string text;  // "Links to github.com open in Work"
    bool removable = false;  // Settings draws a Remove for this row: never for a row of the file, and for an own row only when the Profile's own rules may be changed
  };
  std::vector<Row> from_file;  // read-only: each is marked "From links.toml" and has no Remove
  std::vector<Row> own;        // the Profile's own rules
  bool own_removable = false;  // the Profile's own rules may be removed (its preference is not controlled by policy and so on)
  bool can_add = false;        // "Add Rule…" is offered
  std::vector<std::u16string> warnings;  // first the file's own problem (it does not parse, cannot be read, is too large), then what is wrong in links.toml, and which of its rules this Profile does not use, and why
  bool empty() const { return from_file.empty() && own.empty(); }
};
// `file_problem` is LinksFileProblem's line, `file_warnings` the file's own (an entry that is wrong), `file_more` how many more there were; `links` is the file as it
// applies to this Profile (its warnings are the Profile-dependent ones). `own_writable`: the Profile's own rules may be changed. The file's rows are read-only by
// construction: LinkRoutesPage::Row has no way to remove one, and Settings draws a Remove only for `own` rows.
LinkRoutesPage BuildLinkRoutesPage(const std::string& file_problem, const std::vector<std::string>& file_warnings, size_t file_more, const config::ProfileLinks& links,
                                   const std::vector<config::SpaceName>& spaces, const base::ListValue& own, bool own_writable);

class LinkFileRoutes : public ConfigObserver {
 public:
  static LinkFileRoutes& Get();
  LinkFileRoutes(const LinkFileRoutes&) = delete;
  LinkFileRoutes& operator=(const LinkFileRoutes&) = delete;

  // Follows `service`'s links.toml from now on (its current value is taken at once when it has been loaded).
  void Attach(ConfigService* service);
  // Startup: the links.toml the browser read before any window exists (resolved by the Worker that read it), so a link that launched the browser is routed by it.
  void Preload(config::LinksResolved resolved);
  // Stops following `service` (a different one stays attached). The rules stay until the next attach.
  void Detach(ConfigService* service);
  // Tests only: no service, no rules, no Profile names.
  void ResetForTesting();

  // The file's rules that read cleanly (in file order), and what is wrong with the rest of the file.
  const std::vector<config::FileRoute>& routes() const { return routes_; }
  // LinksFileProblem of the file's last status (empty before the service's first load).
  const std::string& file_problem() const { return file_problem_; }
  const std::vector<std::string>& warnings() const { return warnings_; }
  size_t more_warnings() const { return more_warnings_; }

  // Every Profile's name as Profiles shows it; the browser tells this whenever a Profile is added, renamed, removed, or shown or left out of the list. Empty: not
  // known (a rule for another Profile is then never reported as naming no Profile). The service checks the rules against it (ConfigService::SetProfileNames).
  void SetProfileNames(std::vector<std::string> names);
  const std::vector<std::string>& profile_names() const { return profile_names_; }

  // The file's rules as they apply to the Profile named `profile_name` with these Spaces.
  config::ProfileLinks ForProfile(std::string_view profile_name, const std::vector<config::SpaceName>& spaces) const;

  // `callback` runs after the file's rules, or the list of Profile names, changed.
  base::CallbackListSubscription Subscribe(base::RepeatingClosure callback);

  // ConfigObserver
  void OnConfigFileChanged(const std::string& file, const config::Value& merged, const config::FileStatus& status) override;

 private:
  friend class base::NoDestructor<LinkFileRoutes>;
  LinkFileRoutes();
  ~LinkFileRoutes() override;

  // Returns whether the rules or their warnings are different from before.
  bool Apply(config::LinksResolved resolved);
  // Returns whether the file's own problem is different from before.
  bool SetFileProblem(std::string problem);

  raw_ptr<ConfigService> service_ = nullptr;
  std::vector<config::FileRoute> routes_;
  std::vector<std::string> warnings_;
  size_t more_warnings_ = 0;
  std::string file_problem_;
  std::vector<std::string> profile_names_;
  base::RepeatingClosureList subscribers_;
  SEQUENCE_CHECKER(sequence_checker_);
};

}  // namespace crescent

#endif  // CRESCENT_LINK_FILE_ROUTES_H_
