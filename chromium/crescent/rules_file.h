// Copyright 2026 Crescent Authors. MIT License.
// rules.toml in the browser (native/core/config/rules_map.h): the rules as the config service last read them, and what they decide for one page. The names a rule
// writes (a Space, a folder, a Profile) are looked up when the thing happens, in the Profile it happens in, so renaming or adding one changes the result at once.
// Nothing is done at an edit of the file: the next link, Cmd+D, click or archive pass sees the new rules. The callers leave Private and Guest windows out.
//
// The window half (Cmd+D's move, the tags kept per page, Keep Loaded, the notes) is crescent/rules_browser.h.
//
// Everything here runs on the UI thread. The file is resolved on the config service's file sequence (ConfigService::rules_resolved).
#ifndef CRESCENT_RULES_FILE_H_
#define CRESCENT_RULES_FILE_H_

#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/no_destructor.h"
#include "base/sequence_checker.h"
#include "base/values.h"
#include "crescent/config_service.h"
#include "url/gurl.h"
#include <native/core/config/rules_map.h>

namespace crescent {

// At most this many tabs of one window are kept loaded by rules; the rest are not, and config-status.json says so.
inline constexpr size_t kMaxRuleKeptTabsPerWindow = 25;

// Which pages of one window hold the places a rule's Keep Loaded has: the first kMaxRuleKeptTabsPerWindow that ask, and when one of them lets go, the one that has
// waited longest. A page is a number the window gives it. One call looks at one page only, never at all of them.
class RuleKeepShare {
 public:
  RuleKeepShare();
  RuleKeepShare(const RuleKeepShare&) = delete;
  RuleKeepShare& operator=(const RuleKeepShare&) = delete;
  ~RuleKeepShare();

  // `page` asks for a place, or gives up the one it has or waits for. Returns the other page that got a place by this, if one did.
  std::optional<int> Set(int page, bool wants);
  bool kept(int page) const { return kept_.contains(page); }
  // More pages ask than there are places.
  bool over() const { return !waiting_.empty(); }

 private:
  std::set<int> kept_;
  std::vector<int> waiting_;  // in the order they asked
};

class RulesFile : public ConfigObserver {
 public:
  static RulesFile& Get();
  RulesFile(const RulesFile&) = delete;
  RulesFile& operator=(const RulesFile&) = delete;

  // As LinkFileRoutes: follows `service`'s rules.toml, and lets go. There is no startup read: the file is read on the service's own sequence.
  void Attach(ConfigService* service);
  void Detach(ConfigService* service);
  void ResetForTesting();

  const config::RulesResolved& rules() const { return rules_; }
  ConfigService* service() const { return service_; }

  // `callback` runs after the rules changed.
  base::CallbackListSubscription Subscribe(base::RepeatingClosure callback);

  // ConfigObserver
  void OnConfigFileChanged(const std::string& file, const config::Value& merged, const config::FileStatus& status) override;
  void OnModeChanged() override;

 private:
  friend class base::NoDestructor<RulesFile>;
  RulesFile();
  ~RulesFile() override;

  // Takes the rules as they are now, with those of the mode that is on over them, and says so when they are different from before.
  void Look();

  raw_ptr<ConfigService> service_ = nullptr;
  config::RulesResolved rules_;
  base::RepeatingClosureList subscribers_;
  SEQUENCE_CHECKER(sequence_checker_);
};

// What the rules say of the page at `url` titled `title` (empty when not known) in the Profile named `profile_name`, whose Spaces are in `registry`. `site` and
// `contains` see http and https addresses only.
config::RuleOutcome RuleOutcomeForPage(const GURL& url, std::string_view title, std::string_view profile_name, const base::DictValue& registry);

// The Space (its id) a rule sends a link from another app to, if one does: the first rule that sets `space` whose one Space of that name the Profile has.
std::optional<std::string> RuleSpaceForLink(std::string_view profile_name, const base::DictValue& registry, const GURL& url);

// The Spaces and folders of a Profile (kWorkspaceRegistryPref and kSidebarFoldersPref), in their order.
std::vector<config::NamedSpace> NamedSpacesFrom(const base::DictValue& registry, const base::DictValue& folders);

// What the Profile lacks of what rules name (config::CheckRuleNames), from its preferences.
std::vector<std::string> RuleNotesForProfile(std::string_view profile_name, const base::DictValue& registry, const base::DictValue& folders,
                                             const std::vector<std::string>& all_profile_names);

// What Cmd+D does with a tab that became a pin, by `outcome`'s pin_to.
struct RulePinPlace {
  RulePinPlace();
  RulePinPlace(const RulePinPlace&);
  RulePinPlace& operator=(const RulePinPlace&);
  ~RulePinPlace();
  bool move = false;  // the pin goes to `space` and `folder` (empty: the Space's top level)
  std::string space;
  std::string folder;
  std::u16string notice;  // shown to the person: where it went in another Space, or what the rule names that is not there
  std::u16string held;    // shown instead when the tab cannot be moved there and stays a pin where it is
};
RulePinPlace DecideRulePin(const config::RuleOutcome& outcome, std::string_view current_space, const std::vector<config::NamedSpace>& spaces);
// Whether a new pin may go to `place`, by what the tab was before the pin was made: a tab that was in a tab group or a split view does not leave its Space.
bool RulePinMayMove(const RulePinPlace& place, std::string_view current_space, bool was_grouped_or_split);

// Whether links on a page with `outcome` open in Peek when the Profile's own switch is `profile_setting`.
bool PeekWithRule(const config::RuleOutcome& outcome, bool profile_setting);

// How long a tab with `outcome` may sit unused before it is archived, in hours (0: never), when the Profile's choice is `profile_hours`.
int ArchiveHoursWithRule(const config::RuleOutcome& outcome, int profile_hours);
// Whether any rule sets archive_after: the archive pass runs for them even when the Profile's own choice is Never.
bool AnyRuleSetsArchive(const config::RulesResolved& rules);

// The name of the first Space that two Spaces of the Profile share and a route of links.toml for this Profile names. links.toml sends such a link to the first of
// them and a rule refuses the name, so no rules are given for the routes while there is one.
std::optional<std::string> SharedSpaceOfARoute(const std::vector<config::FileRoute>& routes, std::string_view profile_name, const base::DictValue& registry);

// The rows Settings > Links draws for rules.toml: each rule with `space` that applies to the Profile, read only, in the order they are asked.
struct RuleRouteRow {
  std::u16string text;    // "Links to github.com open in Work"
  std::u16string source;  // "rules.toml: jira-links"
};
std::vector<RuleRouteRow> RuleRouteRows(const config::RulesResolved& rules, std::string_view profile_name);

}  // namespace crescent

#endif  // CRESCENT_RULES_FILE_H_
