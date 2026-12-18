// Copyright 2026 Crescent Authors. MIT License.
// links.toml as link-routing rules in front of every Profile's own (issue #279, PR 5a), on real PrefServices holding the Profiles' Space registries and their own
// rules, the real config service, a real file system and a real watcher. Everything lives in temporary folders; nothing of the person's is read.
//
//   * the file's rules come first, in file order, then the Profile's own; the first match wins;
//   * `profile` filters; a Space or Profile that does not exist skips the rule and is a warning (per Profile in Settings, and in config-status.json only when no
//     Profile at all has the name);
//   * a live edit of the file changes the result, and so does renaming, adding and removing a Space, with no reload of the file;
//   * a bad entry is ignored on its own, with one warning (also in the status line and config-status.json); a file that stops parsing keeps its last good rules;
//   * the file holds at most kMaxLinkRoutes routes, like a Profile's own;
//   * Settings' model: the file's rows are read-only and marked, the Profile's own rules are still editable, nothing is written to links.toml, and the Profile's
//     own list is never changed by the file;
//   * the shipped default file (passed with --shipped-defaults=<path>) parses and sets nothing, and its commented example is a good file;
//   * long values: a whole pasted address in `site`, a Space name of 72 Japanese characters, an international site name;
//   * two Spaces of one name: the first is used and the Profile is told;
//   * a file that does not parse, cannot be read or is too large: the page says so and that the last rules are still used;
//   * the browser's own start (ConfigService::StartBrowserService) reads links.toml before its first load;
//   * the rows of the file are not removable in the page's model, and removing an own rule that reads like a file rule removes only the own one;
//   * an `id` on a route changes nothing about routing; a wrong or repeated id ignores that route with its warning, and the file is never written;
//   * the Profile name that routing, Settings and the service's list use is one function (--source-dir=<path to chromium/crescent> checks the three call sites).
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <algorithm>
#include <chrono>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/files/file_util.h"
#include "base/check_op.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/i18n/icu_util.h"
#include "base/no_destructor.h"
#include "base/run_loop.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/time/time.h"
#include "base/values.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/pref_service_factory.h"
#include "components/prefs/testing_pref_store.h"
#include "crescent/config_service.h"
#include "crescent/file_settings.h"
#include "crescent/link_file_routes.h"
#include "crescent/link_routing.h"
#include "crescent/settings_features.h"
#include "crescent/workspace_registry.h"
#include "url/gurl.h"

namespace {

using crescent::ConfigService;
using crescent::ConfigServiceOptions;
using crescent::LinkFileRoutes;
namespace config = crescent::config;

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

template <typename Condition>
bool WaitUntil(Condition condition, base::TimeDelta timeout = base::Seconds(20)) {
  const base::TimeTicks deadline = base::TimeTicks::Now() + timeout;
  while (!condition()) {
    if (base::TimeTicks::Now() > deadline) return false;
    base::RunLoop loop;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), base::Milliseconds(20));
    loop.Run();
  }
  return true;
}
void Settle(base::TimeDelta how_long) {
  base::RunLoop loop;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), how_long);
  loop.Run();
}

std::string Read(const base::FilePath& path) {
  std::string text;
  base::ReadFileToString(path, &text);
  return text;
}
bool Write(const base::FilePath& path, const std::string& text) {
  base::CreateDirectory(path.DirName());
  return base::WriteFile(path, text);
}

base::FilePath& SourceDir() {  // --source-dir=<path to chromium/crescent>
  static base::NoDestructor<base::FilePath> path;
  return *path;
}

base::FilePath& ShippedDefault() {  // --shipped-defaults=<path to defaults/links.toml>
  static base::NoDestructor<base::FilePath> path;
  return *path;
}

struct World {
  World() { Check(dir.CreateUniqueTempDir(), "temp dir"); }
  base::FilePath Config() const { return dir.GetPath().AppendASCII("home/.config/crescent"); }
  base::FilePath Defaults() const { return dir.GetPath().AppendASCII("app/defaults"); }
  base::FilePath UserData() const { return dir.GetPath().AppendASCII("user-data"); }
  base::FilePath Links() const { return Config().AppendASCII("links.toml"); }
  base::FilePath Status() const { return UserData().AppendASCII("config-status.json"); }
  ConfigServiceOptions Options() const {
    ConfigServiceOptions options;
    options.config_folder = Config();
    options.defaults_folder = Defaults();
    options.status_file = Status();
    options.debounce = base::Milliseconds(40);
    return options;
  }
  base::ScopedTempDir dir;
};

// A service attached to the file's routes, loaded.
struct Attached {
  explicit Attached(ConfigServiceOptions options) : service(std::move(options)) {
    LinkFileRoutes::Get().ResetForTesting();
    LinkFileRoutes::Get().Attach(&service);
    service.Start();
    Check(WaitUntil([&] { return service.loaded(); }), "the first load arrives");
  }
  ~Attached() {
    LinkFileRoutes::Get().Detach(&service);
    LinkFileRoutes::Get().ResetForTesting();
  }
  // The service has read what is on disk now, and this thread has been told: EnsureFolderExists (which also makes the folder if it is missing) reads every
  // changed file and answers after what it found is delivered. For a check that an edit changed nothing, which must not pass only because it had not been read.
  void ReadNow() {
    bool done = false;
    service.EnsureFolderExists(base::BindLambdaForTesting([&](bool) { done = true; }));
    Check(WaitUntil([&] { return done; }), "the service reads what is on disk");
  }
  ConfigService service;
};

// One Profile: its name (as Profiles shows it), its Space registry and its own rules, in a real pref service.
struct Profile {
  explicit Profile(std::string profile_name) : name(std::move(profile_name)) {
    auto registry = base::MakeRefCounted<PrefRegistrySimple>();
    registry->RegisterDictionaryPref(crescent::kWorkspaceRegistryPref);
    registry->RegisterListPref(crescent::kLinkRoutesPref);
    auto store = base::MakeRefCounted<TestingPrefStore>();
    store->SetInitializationCompleted();
    PrefServiceFactory factory;
    factory.set_user_prefs(store);
    prefs = factory.Create(registry);
  }
  // The Spaces of this Profile, in order: (id, name).
  void SetSpaces(const std::vector<std::pair<std::string, std::string>>& spaces) {
    base::ListValue list;
    for (const auto& [id, space_name] : spaces) {
      base::DictValue record;
      record.Set("id", id);
      record.Set("name", space_name);
      list.Append(std::move(record));
    }
    base::DictValue registry;
    registry.Set("spaces", std::move(list));
    prefs->SetDict(crescent::kWorkspaceRegistryPref, std::move(registry));
  }
  void SetOwnRoutes(const std::vector<crescent::LinkRoute>& routes) { prefs->SetList(crescent::kLinkRoutesPref, crescent::WriteLinkRoutes(routes)); }
  // The Space id a link goes to, or "" when no rule matches.
  std::string Route(const std::string& url) const {
    return crescent::RouteLinkForProfile(name, prefs->GetDict(crescent::kWorkspaceRegistryPref), prefs->GetList(crescent::kLinkRoutesPref), GURL(url)).value_or("");
  }
  config::ProfileLinks Links() const {
    return LinkFileRoutes::Get().ForProfile(name, crescent::SpaceNamesFromRegistry(prefs->GetDict(crescent::kWorkspaceRegistryPref)));
  }
  std::string name;
  std::unique_ptr<PrefService> prefs;
};

bool Has(const std::vector<std::string>& lines, const std::string& line) {
  for (const std::string& l : lines)
    if (l == line) return true;
  return false;
}

const config::FileStatus* LinksStatus(const Attached& a) { return a.service.status("links.toml"); }

// ---- The routing rules ----

const char kScenario[] =
    "# my link rules\n"
    "[[route]]\nsite = \"github.com\"\nspace = \"Work\"\n"                                         // 1: every Profile
    "[[route]]\ncontains = \"jira\"\nspace = \"Home\"\nprofile = \"Personal\"\n"                    // 2: Personal only
    "[[route]]\nsite = \"example.org\"\nspace = \"Gone\"\n"                                         // 3: a Space nobody has
    "[[route]]\nsite = \"nowhere.org\"\nspace = \"Work\"\nprofile = \"Persnal\"\n"                  // 4: no such Profile
    "[[route]]\nsite = \"shared.dev\"\nspace = \"Home\"\nprofile = \"work PROFILE\"\n";             // 5: the other Profile

void FileRulesFirstThenTheProfilesOwn() {
  World w;
  Profile a("Personal"), b("Work Profile");
  a.SetSpaces({{"a-work", "Work"}, {"a-home", "Home"}});
  b.SetSpaces({{"b-work", "Work"}, {"b-home", "Home"}});
  // Personal's own rules: one that the file's rule 1 beats, one only its own rule answers.
  a.SetOwnRoutes({{crescent::LinkRouteMatch::kContains, "github", "a-home"}, {crescent::LinkRouteMatch::kSite, "own.example", "a-home"}});
  Write(w.Links(), kScenario);
  Attached attached(w.Options());
  LinkFileRoutes::Get().SetProfileNames({"Personal", "Work Profile"});

  Check(LinkFileRoutes::Get().routes().size() == 5 && LinkFileRoutes::Get().warnings().empty(), "the file reads cleanly: 5 routes");
  // File rules first: github.com goes to Work although Personal's own rule says Home; the Space is that Profile's own.
  Check(a.Route("https://github.com/crescent") == "a-work", "file rule first (Personal): " + a.Route("https://github.com/crescent"));
  Check(b.Route("https://gist.github.com/x") == "b-work", "file rule first (Work Profile), a subdomain: " + b.Route("https://gist.github.com/x"));
  // The Profile's own rules follow, and still work.
  Check(a.Route("https://own.example/") == "a-home", "the Profile's own site rule");
  Check(a.Route("https://example.net/github-notes") == "a-home", "the Profile's own contains rule (no file rule matches)");
  Check(b.Route("https://own.example/") == "", "another Profile has no such rule");
  // profile = filters, by name, without regard to case.
  Check(a.Route("https://jira.example.net/") == "a-home", "profile-limited rule applies to that Profile");
  Check(b.Route("https://jira.example.net/") == "", "…and not to the other");
  Check(a.Route("https://shared.dev/") == "" && b.Route("https://shared.dev/") == "b-home", "a rule for \"work PROFILE\" applies to Work Profile only");
  // A Space or Profile that does not exist skips the rule.
  Check(a.Route("https://example.org/") == "" && b.Route("https://example.org/") == "", "a rule whose Space nobody has is skipped");
  Check(a.Route("https://nowhere.org/") == "" && b.Route("https://nowhere.org/") == "", "a rule for a Profile that does not exist is skipped everywhere");
  Check(a.Route("https://other.example/") == "", "no rule, no Space: the link goes the usual way");

  // Warnings for the Profile being shown.
  const std::vector<std::string> want = {"route 3: this Profile has no Space named \"Gone\"", "route 4: no Profile is named \"Persnal\""};
  Check(a.Links().warnings == want, "Personal's warnings: the missing Space and the unknown Profile");
  Check(b.Links().warnings == want, "Work Profile's warnings: the same two (route 2 belongs to the other Profile and says nothing)");
  Check(a.Links().applied.size() == 2 && b.Links().applied.size() == 2, "two rules apply to each Profile");

  // config-status.json: the Profile-independent warning is there; the Space that only some Profile lacks is not.
  const std::string unmatched = "route 4: no Profile is named \\\"Persnal\\\"";
  Check(WaitUntil([&] { return Read(w.Status()).find(unmatched) != std::string::npos; }), "config-status.json lists the rule that matches no Profile");
  const std::string json = Read(w.Status());
  Check(json.find("Gone") == std::string::npos, "…and not the Profile-dependent Space warning");
  Check(LinksStatus(attached) && LinksStatus(attached)->warnings.empty(), "the service's own status of the file has no warning (they depend on the Profiles)");

  // The Profile's own list is untouched by all of this.
  Check(a.prefs->GetList(crescent::kLinkRoutesPref).size() == 2 && b.prefs->GetList(crescent::kLinkRoutesPref).empty(), "no rule was copied into a Profile's own list");
}

void LiveEditsAndSpaceChanges() {
  World w;
  Profile a("Personal");
  a.SetSpaces({{"a-work", "Work"}, {"a-home", "Home"}});
  Write(w.Links(), "[[route]]\nsite = \"github.com\"\nspace = \"Work\"\n");
  Attached attached(w.Options());
  LinkFileRoutes::Get().SetProfileNames({"Personal"});
  int notified = 0;
  auto subscription = LinkFileRoutes::Get().Subscribe(base::BindRepeating([](int* count) { ++*count; }, &notified));
  Check(a.Route("https://github.com/") == "a-work", "starts with the file's rule");

  // An edit of the file changes routing at once (the watcher and the debounce, no restart).
  Write(w.Links(), "[[route]]\nsite = \"github.com\"\nspace = \"Home\"\n[[route]]\ncontains = \"jira\"\nspace = \"work\"\n");
  Check(WaitUntil([&] { return a.Route("https://github.com/") == "a-home"; }), "a live edit changes the Space");
  Check(a.Route("https://jira.example.net/") == "a-work", "…and adds a rule");
  Check(notified >= 1, "a subscriber is told");

  // Space renames, additions and removals are followed with no reload of the file at all.
  const int before = notified;
  a.SetSpaces({{"a-work", "Office"}, {"a-home", "Home"}});
  Check(a.Route("https://jira.example.net/") == "", "renaming the Space away from the rule's name skips the rule: " + a.Route("https://jira.example.net/"));
  Check(a.Links().warnings == std::vector<std::string>{"route 2: this Profile has no Space named \"work\""}, "…and says so");
  a.SetSpaces({{"a-work", "Office"}, {"a-home", "Home"}, {"a-new", " WORK "}});
  Check(a.Route("https://jira.example.net/") == "a-new", "a new Space with the name (any case, spaces at the ends) takes the rule");
  a.SetSpaces({{"a-work", "Office"}, {"a-home", "Home"}, {"a-new", "Work"}});
  a.SetSpaces({{"a-work", "Office"}, {"a-new", "Work"}});
  Check(a.Route("https://github.com/") == "", "removing the Space skips the rule");
  Check(a.Route("https://jira.example.net/") == "a-new", "…and the other still applies");
  Check(notified == before, "Space changes need no change of the file");

  // A file that stops parsing keeps the last good rules (and says so), and a fixed file applies again.
  Write(w.Links(), "[[route]\nsite = oops\n");
  Check(WaitUntil([&] { return LinksStatus(attached) && LinksStatus(attached)->state == config::FileState::kError; }), "the broken file is noticed");
  Check(a.Route("https://jira.example.net/") == "a-new", "the last good rules stay");
  Write(w.Links(), "[[route]]\nsite = \"github.com\"\nspace = \"Office\"\n");
  Check(WaitUntil([&] { return a.Route("https://github.com/") == "a-work"; }), "a fixed file applies");
  Check(a.Route("https://jira.example.net/") == "", "…and replaces the old rules");

  // Taking the file away removes its rules.
  base::DeleteFile(w.Links());
  Check(WaitUntil([&] { return a.Route("https://github.com/") == ""; }), "deleting the file removes its rules");
  Check(LinkFileRoutes::Get().routes().empty() && LinkFileRoutes::Get().warnings().empty(), "…with no warning");
}

void BadEntriesAreIgnoredOnTheirOwn() {
  World w;
  Profile a("Personal");
  a.SetSpaces({{"a-work", "Work"}, {"a-home", "Home"}});
  Write(w.Links(),
        "[[route]]\nsite = \"first.com\"\nspace = \"Work\"\n"
        "[[route]]\nsite = \"both.com\"\ncontains = \"both\"\nspace = \"Work\"\n"      // 2: both
        "[[route]]\nspace = \"Work\"\n"                                                  // 3: neither
        "[[route]]\nsite = \"\"\nspace = \"Work\"\n"                                     // 4: empty
        "[[route]]\ncontains = \"" + std::string(201, 'a') + "\"\nspace = \"Work\"\n"  // 5: too long
        "[[route]]\nsite = \"typo.com\"\nspaec = \"Work\"\nspace = \"Work\"\n"          // 6: unknown key
        "[[route]]\nsite = 7\nspace = \"Work\"\n"                                        // 7: wrong type
        "[[route]]\nsite = \"git hub.com\"\nspace = \"Work\"\n"                          // 8: not a site
        "[[route]]\nsite = \"nospace.com\"\n"                                            // 9: no Space
        "[[route]]\nsite = \"last.com\"\nspace = \"Home\"\n");                           // 10
  Attached attached(w.Options());
  LinkFileRoutes::Get().SetProfileNames({"Personal"});
  Check(LinkFileRoutes::Get().routes().size() == 2, "only the two good entries apply");
  Check(a.Route("https://first.com/") == "a-work" && a.Route("https://last.com/") == "a-home", "…and both work (numbered by place in the file)");
  Check(a.Route("https://both.com/") == "" && a.Route("https://typo.com/") == "" && a.Route("https://nospace.com/") == "", "the bad ones do nothing");
  const std::vector<std::string>& warnings = LinkFileRoutes::Get().warnings();
  Check(warnings.size() == 8, "one warning for each bad entry: " + std::to_string(warnings.size()));
  Check(Has(warnings, "route 2: has both site and contains; use one of them") && Has(warnings, "route 3: needs site or contains") &&
            Has(warnings, "route 4: site is empty") && Has(warnings, "route 5: contains is longer than 200 bytes") &&
            Has(warnings, "route 6: unknown key \"spaec\"; use site, contains, space, profile and id") &&
            Has(warnings, "route 7: site must be text in quotes") &&
            Has(warnings, "route 8: \"git hub.com\" isn't a site; write a domain such as github.com") &&
            Has(warnings, "route 9: needs space (the name of a Space)"),
        "each warning reads as designed");
  // The same lines are in the service's status, its status line and config-status.json.
  Check(WaitUntil([&] { return LinksStatus(attached) && LinksStatus(attached)->warnings == warnings; }), "the service's status has them");
  Check(LinksStatus(attached) && LinksStatus(attached)->state == config::FileState::kOk, "the file itself is fine");
  Check(WaitUntil([&] { return Read(w.Status()).find("route 2: has both site and contains") != std::string::npos; }), "config-status.json has them");
  const config::StatusLine line = attached.service.status_line();
  Check(line.kind == config::StatusLine::Kind::kWarning && line.text.find("links.toml: route 2: has both site and contains") == 0 && line.text.find("(and 7 more)") != std::string::npos,
        "the status line shows the first one: " + line.text);

  // A site is normalized the way Settings does it: a pasted address, capitals, "www." and a port go.
  Write(w.Links(), "[[route]]\nsite = \" https://www.GitHub.com:443/org?x \"\nspace = \"Work\"\n");
  Check(WaitUntil([&] { return LinkFileRoutes::Get().routes().size() == 1 && LinkFileRoutes::Get().warnings().empty(); }), "the next edit applies");
  Check(LinkFileRoutes::Get().routes()[0].pattern == "github.com", "\"https://www.GitHub.com:443/org?x\" is github.com: " + LinkFileRoutes::Get().routes()[0].pattern);
  Check(a.Route("https://gist.github.com/x") == "a-work", "…and matches like Settings' Site is");
}

void TheCap() {
  World w;
  Profile a("Personal");
  a.SetSpaces({{"a-work", "Work"}});
  Check(config::kMaxFileRoutes == crescent::kMaxLinkRoutes && config::kMaxFileRoutePatternBytes == crescent::kMaxLinkRoutePattern, "the file's caps are Settings' caps");
  std::string text;
  for (int i = 0; i < 60; ++i) text += "[[route]]\nsite = \"s" + std::to_string(i) + ".example\"\nspace = \"Work\"\n";
  Write(w.Links(), text);
  Attached attached(w.Options());
  Check(LinkFileRoutes::Get().routes().size() == crescent::kMaxLinkRoutes, "at most as many routes as a Profile's own list holds");
  Check(a.Route("https://s49.example/") == "a-work" && a.Route("https://s50.example/") == "", "the first 50 apply, the rest do not");
  Check(LinkFileRoutes::Get().warnings().size() == 1 && LinkFileRoutes::Get().warnings()[0].find("only the first 50 routes are used; the other 10 are ignored") != std::string::npos,
        "one warning for the rest");
  // The Profile's own list has its own 50: the file's rules never use them up.
  std::vector<crescent::LinkRoute> own;
  for (size_t i = 0; i < crescent::kMaxLinkRoutes; ++i) own.push_back({crescent::LinkRouteMatch::kSite, "own" + std::to_string(i) + ".example", "a-work"});
  a.SetOwnRoutes(own);
  Check(a.Route("https://own49.example/") == "a-work", "50 own rules still all work after 50 file rules");
}

// ---- Settings' page ----

void SettingsPageRowsAreReadOnlyAndTheProfilesOwnAreEditable() {
  World w;
  Profile a("Personal");
  a.SetSpaces({{"a-work", "Work"}, {"a-home", "Home"}});
  a.SetOwnRoutes({{crescent::LinkRouteMatch::kSite, "own.example", "a-home"}});
  const std::string file_text = std::string(kScenario) + "[[route]]\nspace = \"Work\"\n";
  Write(w.Links(), file_text);
  Attached attached(w.Options());
  LinkFileRoutes::Get().SetProfileNames({"Personal", "Work Profile"});
  auto& file = LinkFileRoutes::Get();
  auto spaces = crescent::SpaceNamesFromRegistry(a.prefs->GetDict(crescent::kWorkspaceRegistryPref));

  crescent::LinkRoutesPage page = crescent::BuildLinkRoutesPage(file.file_problem(), file.warnings(), file.more_warnings(), a.Links(), spaces, a.prefs->GetList(crescent::kLinkRoutesPref), /*own_writable=*/true);
  Check(page.from_file.size() == 2, "Settings shows the two file rules that apply to this Profile");
  if (page.from_file.size() == 2) {
    Check(page.from_file[0].text == u"Links to github.com open in Work", "a file row reads like an own row: " + base::UTF16ToUTF8(page.from_file[0].text));
    Check(page.from_file[1].text == u"Links containing “jira” open in Home", "…the second too: " + base::UTF16ToUTF8(page.from_file[1].text));
    Check(page.from_file[0].route.space == "a-work", "a file row carries the Profile's own Space id");
  }
  Check(page.own.size() == 1 && page.own[0].text == u"Links to own.example open in Home", "the Profile's own rule is listed apart");
  Check(page.own_removable && page.can_add, "the Profile's own rules are editable and Add Rule… is offered");
  // The rows of the file are read-only as a property of the model Settings draws: no file row is removable, whatever the Profile may do with its own.
  bool file_rows_removable = false, own_rows_all_removable = !page.own.empty();
  for (const auto& row : page.from_file) file_rows_removable = file_rows_removable || row.removable;
  for (const auto& row : page.own) own_rows_all_removable = own_rows_all_removable && row.removable;
  Check(!file_rows_removable && own_rows_all_removable, "no file row is removable and every own row is, when the own rules may be changed");
  // Settings removes by the own list only: a file rule can't be found in it.
  Check(crescent::ReadLinkRoutes(a.prefs->GetList(crescent::kLinkRoutesPref)).size() == 1, "the own list holds only its own rule");
  // The warnings of this Profile: the file's own (the entry with neither site nor contains) and the Profile-dependent ones.
  Check(page.warnings.size() == 3 && page.warnings[0] == u"links.toml: route 6: needs site or contains", "the page lists the file's warning first");
  Check(page.warnings[1] == u"links.toml: route 3: this Profile has no Space named \"Gone\"" && page.warnings[2] == u"links.toml: route 4: no Profile is named \"Persnal\"",
        "…then this Profile's");

  // Own rules the Profile can't change (policy, a custodian): not removable, no Add Rule…
  page = crescent::BuildLinkRoutesPage(file.file_problem(), file.warnings(), file.more_warnings(), a.Links(), spaces, a.prefs->GetList(crescent::kLinkRoutesPref), /*own_writable=*/false);
  Check(!page.own_removable && !page.can_add && page.from_file.size() == 2 && page.own.size() == 1, "locked own rules stay listed, with no Remove and no Add");
  file_rows_removable = false;
  bool own_row_removable = false;
  for (const auto& row : page.from_file) file_rows_removable = file_rows_removable || row.removable;
  for (const auto& row : page.own) own_row_removable = own_row_removable || row.removable;
  Check(!file_rows_removable && !own_row_removable, "…and no row at all is removable");
  // No rules at all: the empty state, and Add Rule… still offered.
  Profile empty("Empty");
  empty.SetSpaces({{"e1", "Work"}});
  Write(w.Links(), "");
  Check(WaitUntil([&] { return file.routes().empty(); }), "the file is emptied");
  page = crescent::BuildLinkRoutesPage(file.file_problem(), file.warnings(), file.more_warnings(), empty.Links(), crescent::SpaceNamesFromRegistry(empty.prefs->GetDict(crescent::kWorkspaceRegistryPref)),
                                       empty.prefs->GetList(crescent::kLinkRoutesPref), true);
  Check(page.empty() && page.can_add && page.warnings.empty(), "the empty state shows with Add Rule… available");

  // Settings never writes links.toml, and links.toml never writes a Profile.
  Write(w.Links(), file_text);
  Check(WaitUntil([&] { return file.routes().size() == 5; }), "the file is back");
  Settle(base::Milliseconds(300));
  Check(Read(w.Links()) == file_text, "links.toml is byte for byte what the person wrote");
  Check(!base::PathExists(w.Config().AppendASCII("links.toml.bak")), "…and no backup was made");
}

void NothingIsCreatedForAnAbsentFile() {
  World w;
  Profile a("Personal");
  a.SetSpaces({{"a-work", "Work"}});
  Attached attached(w.Options());
  Settle(base::Milliseconds(300));
  Check(!base::PathExists(w.Links()) && !base::PathExists(w.Config()), "no file and no folder is made by reading or by routing");
  Check(a.Route("https://github.com/") == "" && LinkFileRoutes::Get().routes().empty(), "no file, no rules");
  Check(LinksStatus(attached) && LinksStatus(attached)->state == config::FileState::kMissing, "the file is reported missing");
}

void PreloadRoutesBeforeTheFirstLoad() {
  Profile a("Personal");
  a.SetSpaces({{"a-work", "Work"}});
  LinkFileRoutes::Get().ResetForTesting();
  config::ParseResult parsed = config::Parse("[[route]]\nsite = \"github.com\"\nspace = \"Work\"\n");
  Check(parsed.ok, "the preload text parses");
  LinkFileRoutes::Get().Preload(config::ResolveLinks(parsed.value, crescent::FileRouteNormalizer()));
  Check(a.Route("https://github.com/") == "a-work", "a link that launched the browser is routed by the file read at startup");
  LinkFileRoutes::Get().ResetForTesting();
}

void ProfileNamesCanChangeLater() {
  World w;
  Profile a("Personal");
  a.SetSpaces({{"a-work", "Work"}});
  Write(w.Links(), "[[route]]\nsite = \"x.com\"\nspace = \"Work\"\nprofile = \"Second\"\n");
  Attached attached(w.Options());
  Check(a.Links().warnings.empty(), "while no Profile names are known the rule says nothing");
  Check(Read(w.Status()).find("no Profile is named") == std::string::npos, "…and neither does config-status.json");
  LinkFileRoutes::Get().SetProfileNames({"Personal"});
  Check(a.Links().warnings == std::vector<std::string>{"route 1: no Profile is named \"Second\""}, "once the names are known the rule is reported");
  Check(WaitUntil([&] { return Read(w.Status()).find("route 1: no Profile is named") != std::string::npos; }), "config-status.json follows");
  LinkFileRoutes::Get().SetProfileNames({"Personal", "second "});
  Check(a.Links().warnings.empty(), "a Profile created or renamed to that name clears it (any case, spaces at the ends)");
  Check(WaitUntil([&] { return Read(w.Status()).find("no Profile is named") == std::string::npos; }), "…in config-status.json too");
}

// ---- Long values, international names, two Spaces of one name ----

void LongAndInternationalValues() {
  World w;
  Profile a("Personal");
  std::string japanese72;  // 72 characters, 216 bytes
  for (int i = 0; i < 24; ++i) japanese72 += "日本語";
  a.SetSpaces({{"a-work", "Work"}, {"a-jp", japanese72}});
  // A pasted address far longer than 200 bytes, as Settings' "Site is" takes it: only the host is kept.
  const std::string pasted = "https://www.GitHub.com/" + std::string(700, 'p') + "?q=" + std::string(300, 'q');
  Write(w.Links(),
        "[[route]]\nsite = \"" + pasted + "\"\nspace = \"Work\"\n"                                           // 1: a long pasted address
        "[[route]]\nsite = \"https://Bücher.example/x\"\nspace = \"" + japanese72 + "\"\n"                   // 2: an international site, a Japanese Space
        "[[route]]\nsite = \"" + std::string(260, 'a') + "\"\nspace = \"Work\"\n"                              // 3: a host that is too long
        "[[route]]\ncontains = \"" + std::string(201, 'a') + "\"\nspace = \"Work\"\n"                        // 4: contains over the limit
        "[[route]]\nsite = \"b.example\"\nspace = \"" + std::string(769, 'x') + "\"\n");                      // 5: a name over the limit
  Attached attached(w.Options());
  LinkFileRoutes::Get().SetProfileNames({"Personal"});
  const auto& routes = LinkFileRoutes::Get().routes();
  Check(routes.size() == 2, "the two long-but-fine entries apply: " + std::to_string(routes.size()));
  if (routes.size() != 2) return;
  Check(routes[0].pattern == "github.com" && routes[0].number == 1, "a long pasted address keeps its host: " + routes[0].pattern);
  Check(a.Route("https://gist.github.com/x") == "a-work", "…and matches like Settings' Site is");
  Check(routes[1].pattern == "xn--bcher-kva.example", "an international site is its punycode name, as in Settings: " + routes[1].pattern);
  Check(a.Route("https://xn--bcher-kva.example/") == "a-jp" && a.Route("https://bücher.example/page") == "a-jp" && a.Route("https://shop.BÜCHER.example/") == "a-jp",
        "…and matches a link to the international name written either way");
  Check(a.Links().applied.size() == 2 && a.Links().warnings.empty(), "a 72-character Japanese Space name is found: no warning");
  const auto& warnings = LinkFileRoutes::Get().warnings();
  Check(warnings.size() == 3 && warnings[0].starts_with("route 3: \"aaaa") && warnings[0].ends_with("isn't a site; write a domain such as github.com") &&
            warnings[1] == "route 4: contains is longer than 200 bytes" && warnings[2] == "route 5: space is longer than 768 bytes",
        "a host that is too long, a long contains and a name over the limit are refused, in bytes");
  // Settings takes the same pasted address (the same normalizer), so what the file keeps is what Settings would have stored.
  Check(crescent::NormalizeRouteSite(base::UTF8ToUTF16(pasted)).value_or("") == routes[0].pattern, "Settings' own normalizer keeps the same host");
}

void TwoSpacesOfOneNameUseTheFirstAndSay() {
  World w;
  Profile a("Personal"), b("Other");
  a.SetSpaces({{"w1", "Work"}, {"w2", " work "}, {"h", "Home"}});
  b.SetSpaces({{"b1", "Work"}, {"bh", "Home"}});
  Write(w.Links(), "[[route]]\nsite = \"github.com\"\nspace = \"WORK\"\n[[route]]\nsite = \"x.example\"\nspace = \"Home\"\n");
  Attached attached(w.Options());
  LinkFileRoutes::Get().SetProfileNames({"Personal", "Other"});
  Check(a.Route("https://github.com/") == "w1", "the first Space of that name is used: " + a.Route("https://github.com/"));
  const std::vector<std::string> want = {"route 1: this Profile has 2 Spaces named \"WORK\"; the first is used"};
  Check(a.Links().warnings == want, "…and the Profile is told");
  Check(b.Links().warnings.empty() && b.Route("https://github.com/") == "b1", "a Profile with one such Space has no warning");
  // The page lists it, with the file's name in front.
  auto& file = LinkFileRoutes::Get();
  const crescent::LinkRoutesPage page = crescent::BuildLinkRoutesPage(file.file_problem(), file.warnings(), file.more_warnings(), a.Links(),
                                                                       crescent::SpaceNamesFromRegistry(a.prefs->GetDict(crescent::kWorkspaceRegistryPref)), base::ListValue(), true);
  Check(page.warnings.size() == 1 && page.warnings[0] == u"links.toml: route 1: this Profile has 2 Spaces named \"WORK\"; the first is used", "Settings shows it");
  // It is a Profile warning: config-status.json does not carry it.
  Settle(base::Milliseconds(200));
  Check(Read(w.Status()).find("Spaces named") == std::string::npos, "config-status.json does not (it depends on the Profile)");
}

// ---- A file that cannot be read ----

void TheCardSaysWhenTheFileCannotBeRead() {
  World w;
  Profile a("Personal");
  a.SetSpaces({{"a-work", "Work"}});
  Write(w.Links(), "[[route]]\nsite = \"github.com\"\nspace = \"Work\"\n");
  Attached attached(w.Options());
  LinkFileRoutes::Get().SetProfileNames({"Personal"});
  auto& file = LinkFileRoutes::Get();
  int notified = 0;
  auto subscription = file.Subscribe(base::BindRepeating([](int* count) { ++*count; }, &notified));
  Check(file.file_problem().empty(), "a good file has no problem line");
  const std::string tail = "; the last rules that read cleanly are still used";

  Write(w.Links(), "[[route\nsite = oops\n");
  Check(WaitUntil([&] { return !file.file_problem().empty(); }), "a syntax mistake is noticed");
  const config::StatusLine line = attached.service.status_line();
  Check(file.file_problem() == line.text + tail && file.file_problem().starts_with("links.toml, line "), "the card's line is the status line's text and says the last rules stay: " + file.file_problem());
  Check(notified >= 1, "the Links page is told (its rules did not change)");
  Check(a.Route("https://github.com/") == "a-work", "the last good rules are still used");
  const auto spaces = crescent::SpaceNamesFromRegistry(a.prefs->GetDict(crescent::kWorkspaceRegistryPref));
  crescent::LinkRoutesPage page = crescent::BuildLinkRoutesPage(file.file_problem(), file.warnings(), file.more_warnings(), a.Links(), spaces, base::ListValue(), true);
  Check(page.from_file.size() == 1 && !page.warnings.empty() && page.warnings[0] == base::UTF8ToUTF16(file.file_problem()), "the card lists the line first, with the rules still shown");
  // No change of the problem, no news.
  const int before = notified;
  Write(w.Links(), "[[route\nsite = oops\n# still broken, in another way\n");
  attached.ReadNow();
  Check(notified == before, "an edit that leaves the same problem tells nobody");
  Check(file.file_problem().starts_with("links.toml, line "), "still a problem");

  // Too large: the card says so, the rules stay.
  Write(w.Links(), "[[route]]\nsite = \"github.com\"\nspace = \"Work\"\n" + std::string(1100 * 1024, '#') + "\n");
  Check(WaitUntil([&] { return file.file_problem() == "links.toml: larger than 1 MiB, not read" + tail; }), "a file over 1 MiB is named: " + file.file_problem());
  Check(a.Route("https://github.com/") == "a-work", "…and its last good rules stay");
  Check(notified > before, "…and the page was told again");

  // Fixed: the line goes away.
  Write(w.Links(), "[[route]]\nsite = \"github.com\"\nspace = \"Work\"\n");
  Check(WaitUntil([&] { return file.file_problem().empty(); }), "a fixed file clears the line");
  page = crescent::BuildLinkRoutesPage(file.file_problem(), file.warnings(), file.more_warnings(), a.Links(), spaces, base::ListValue(), true);
  Check(page.warnings.empty(), "…and the page has no warning");

  // The other states, as the status gives them.
  config::FileStatus status;
  status.name = "links.toml";
  status.state = config::FileState::kUnreadable;
  Check(crescent::LinksFileProblem(status) == "links.toml: cannot be read" + tail, "an unreadable file: " + crescent::LinksFileProblem(status));
  status.state = config::FileState::kMissing;
  Check(crescent::LinksFileProblem(status).empty(), "a missing file is no problem");
  status.state = config::FileState::kOk;
  Check(crescent::LinksFileProblem(status).empty(), "a good file is none");
  status.state = config::FileState::kSymlink;
  Check(crescent::LinksFileProblem(status).empty(), "a link that reads is none");
}

// ---- The browser's own start ----

void StartBrowserServiceReadsLinksBeforeItsFirstLoad() {
  World w;
  base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  Check(ConfigService::Get() == nullptr, "no browser service yet");
  command_line->AppendSwitchPath(crescent::kConfigDirSwitch, w.Config());
  Write(w.Links(), "[[route]]\nsite = \"github.com\"\nspace = \"Work\"\n[[route]]\nsite = \"x.example\"\nspace = \"Work\"\nprofile = \"Nobody\"\n");
  Profile a("Personal");
  a.SetSpaces({{"a-work", "Work"}});
  crescent::FileSettings::Get().ResetForTesting();
  LinkFileRoutes::Get().ResetForTesting();
  ConfigService::StartBrowserService(w.UserData());
  Check(ConfigService::Get() != nullptr && ConfigService::Get()->config_folder() == w.Config(), "the browser's service runs on the switch's folder");
  // The path a link that launched the browser takes: the routes are there when StartBrowserService returns, before the service's own first load.
  Check(!ConfigService::Get()->loaded(), "the service has not loaded yet");
  Check(LinkFileRoutes::Get().routes().size() == 2, "the file's rules are known when StartBrowserService returns");
  Check(a.Route("https://github.com/") == "a-work", "…and a link is routed by them");
  Check(WaitUntil([&] { return ConfigService::Get()->loaded(); }), "the first load arrives");
  Check(LinkFileRoutes::Get().routes().size() == 2 && a.Route("https://github.com/") == "a-work", "…and finds the same rules");
  // The service's own list of Profile names reaches the worker: config-status.json says which rule names no Profile, once, with the right text.
  LinkFileRoutes::Get().SetProfileNames({"Personal"});
  Check(WaitUntil([&] { return Read(w.Status()).find("route 2: no Profile is named") != std::string::npos; }), "config-status.json is written with the Profile warning");
  ConfigService::StopBrowserService();
  Settle(base::Milliseconds(100));
  Check(ConfigService::Get() == nullptr, "stopped");
  command_line->RemoveSwitch(crescent::kConfigDirSwitch);
  crescent::FileSettings::Get().ResetForTesting();
  LinkFileRoutes::Get().ResetForTesting();
}

// ---- Removing an own rule ----

void RemovingAnOwnRuleLeavesTheFilesRule() {
  World w;
  Profile a("Personal");
  a.SetSpaces({{"a-work", "Work"}});
  Write(w.Links(), "[[route]]\nsite = \"github.com\"\nspace = \"Work\"\n");
  const std::string file_text = Read(w.Links());
  const crescent::LinkRoute same{crescent::LinkRouteMatch::kSite, "github.com", "a-work"};
  a.SetOwnRoutes({same, {crescent::LinkRouteMatch::kSite, "other.example", "a-work"}});
  Attached attached(w.Options());
  LinkFileRoutes::Get().SetProfileNames({"Personal"});
  auto& file = LinkFileRoutes::Get();
  const auto spaces = crescent::SpaceNamesFromRegistry(a.prefs->GetDict(crescent::kWorkspaceRegistryPref));
  crescent::LinkRoutesPage page = crescent::BuildLinkRoutesPage(file.file_problem(), file.warnings(), file.more_warnings(), a.Links(), spaces, a.prefs->GetList(crescent::kLinkRoutesPref), true);
  Check(page.from_file.size() == 1 && page.own.size() == 2 && page.from_file[0].route.pattern == page.own[0].route.pattern && page.from_file[0].route.space == page.own[0].route.space,
        "a file rule and an own rule read the same");
  // Settings removes the row it was given (the own row); the same function Settings calls.
  const auto without = crescent::OwnRoutesWithout(a.prefs->GetList(crescent::kLinkRoutesPref), page.own[0].route);
  Check(without.has_value(), "the own rule is found in the own list");
  if (!without) return;
  a.prefs->SetList(crescent::kLinkRoutesPref, base::ListValue(without->Clone()));
  const auto left = crescent::ReadLinkRoutes(a.prefs->GetList(crescent::kLinkRoutesPref));
  Check(left.size() == 1 && left[0].pattern == "other.example", "only the own rule is gone");
  Check(Read(w.Links()) == file_text && file.routes().size() == 1 && a.Route("https://github.com/") == "a-work", "the file and the file's rule are untouched");
  page = crescent::BuildLinkRoutesPage(file.file_problem(), file.warnings(), file.more_warnings(), a.Links(), spaces, a.prefs->GetList(crescent::kLinkRoutesPref), true);
  Check(page.from_file.size() == 1 && page.own.size() == 1, "the page still lists the file's rule");
  // Removing a rule that is not in the own list (a file row, asked for by mistake) changes nothing.
  Check(!crescent::OwnRoutesWithout(a.prefs->GetList(crescent::kLinkRoutesPref), same).has_value(), "a rule that is only in the file is not found in the own list");
}

// ---- One name for a Profile ----

void OneProfileNameEverywhere() {
  Check(crescent::LinkRouteProfileName(u"Работа 日本") == "Работа 日本", "the name is the display name in UTF-8");
  if (SourceDir().empty()) {
    Check(false, "no --source-dir=<path to chromium/crescent> given");
    return;
  }
  // routing (quick_window.cc), the Settings card (settings_view.cc), the list the service checks the file against (quick_window.cc, from the Profile storage) and the
  // overload for a Profile (library_profile_observer.cc) all go through LinkRouteProfileName; nobody converts a display name by hand for links.toml.
  const std::string quick = Read(SourceDir().AppendASCII("quick_window.cc"));
  const std::string settings = Read(SourceDir().AppendASCII("settings_view.cc"));
  const std::string observer = Read(SourceDir().AppendASCII("library_profile_observer.cc"));
  Check(!quick.empty() && !settings.empty() && !observer.empty(), "the sources can be read");
  Check(quick.find("RouteLinkForProfile(LinkRouteProfileName(profile),") != std::string::npos, "routing a link passes LinkRouteProfileName(profile)");
  Check(quick.find("LinkRouteProfileName(entry->GetLocalProfileName())") != std::string::npos, "the list of Profile names is made with the same function");
  Check(settings.find("file.ForProfile(browser_ ? LinkRouteProfileName(browser_->GetProfile())") != std::string::npos, "the Links card looks the Profile up by LinkRouteProfileName(profile)");
  Check(observer.find("LinkRouteProfileName(LocalProfileDisplayName(profile))") != std::string::npos, "the Profile overload is the display name Profiles shows, through the same function");
  Check(quick.find("ForProfile(base::UTF16ToUTF8(") == std::string::npos && settings.find("ForProfile(browser_ ? base::UTF16ToUTF8(") == std::string::npos,
        "no call site converts the name by hand");
}

void ShippedDefaultSetsNothing() {
  if (ShippedDefault().empty()) {
    Check(false, "no --shipped-defaults=<path> given");
    return;
  }
  World w;
  const std::string shipped = Read(ShippedDefault());
  Check(!shipped.empty(), "the shipped default can be read");
  Write(w.Defaults().AppendASCII("links.toml"), shipped);
  Attached attached(w.Options());
  const config::FileStatus* status = LinksStatus(attached);
  Check(status && status->state == config::FileState::kMissing && status->defaults_error.empty() && status->warnings.empty(), "the shipped default is read and has no warning");
  const config::Value* merged = attached.service.merged("links.toml");
  Check(merged && merged->size() == 0, "…and sets nothing");
  Check(LinkFileRoutes::Get().routes().empty() && LinkFileRoutes::Get().warnings().empty(), "no rule, no warning");

  // The example the file shows, uncommented, is a good file: two rules.
  std::string example;
  size_t pos = 0;
  while (pos < shipped.size()) {
    size_t end = shipped.find('\n', pos);
    if (end == std::string::npos) end = shipped.size();
    const std::string line = shipped.substr(pos, end - pos);
    pos = end + 1;
    if (line == "# [[route]]" || line.starts_with("# site = ") || line.starts_with("# contains = ") || line.starts_with("# space = ") || line.starts_with("# profile = ") || line.starts_with("# id = "))
      example += line.substr(2) + "\n";
  }
  config::ParseResult parsed = config::Parse(example);
  Check(parsed.ok, "the commented example parses once uncommented");
  const config::LinksResolved resolved = config::ResolveLinks(parsed.value, crescent::FileRouteNormalizer());
  Check(resolved.routes.size() == 2 && resolved.warnings.empty(), "…and is two good rules with no warning");
  Check(resolved.routes.size() == 2 && resolved.routes[0].id == "github-work" && resolved.routes[1].id.empty(), "…the first with the id the example shows, the second with none");
  // The user's file over the shipped one: the user's rules apply, the default adds none.
  Write(w.Links(), example);
  Check(WaitUntil([&] { return LinkFileRoutes::Get().routes().size() == 2; }), "the user's own file applies over the shipped default");
}

// An `id` changes nothing about routing: the same rules with ids, with some ids and with none route every link to the same Space, a route with a wrong or repeated id is
// ignored with its warning (here and in config-status.json) while the others apply, and the browser never writes the id, or anything, into the file.
void RoutingIsTheSameWithAndWithoutIds() {
  const std::vector<std::string> links = {"https://github.com/crescent", "https://gist.github.com/x", "https://jira.example.net/1", "https://example.org/", "https://other.example/"};
  const std::string plain =
      "[[route]]\nsite = \"github.com\"\nspace = \"Work\"\n"
      "[[route]]\ncontains = \"jira\"\nspace = \"Home\"\nprofile = \"Personal\"\n"
      "[[route]]\nsite = \"example.org\"\nspace = \"Home\"\n";
  const std::string with_ids =
      "[[route]]\nsite = \"github.com\"\nspace = \"Work\"\nid = \"github-work\"\n"
      "[[route]]\nid = \"jira_1\"\ncontains = \"jira\"\nspace = \"Home\"\nprofile = \"Personal\"\n"
      "[[route]]\nsite = \"example.org\"\nspace = \"Home\"\nid = \"0-example\"\n";
  const std::string some_ids =
      "[[route]]\nsite = \"github.com\"\nspace = \"Work\"\nid = \"github-work\"\n"
      "[[route]]\ncontains = \"jira\"\nspace = \"Home\"\nprofile = \"Personal\"\n"
      "[[route]]\nsite = \"example.org\"\nspace = \"Home\"\nid = \"0-example\"\n";

  std::vector<std::string> want;
  const std::vector<std::pair<const char*, std::string>> files = {{"no ids", plain}, {"ids on every route", with_ids}, {"ids on some routes", some_ids}};
  for (size_t f = 0; f < files.size(); ++f) {
    World w;
    Profile a("Personal");
    a.SetSpaces({{"a-work", "Work"}, {"a-home", "Home"}});
    Write(w.Links(), files[f].second);
    Attached attached(w.Options());
    LinkFileRoutes::Get().SetProfileNames({"Personal"});
    const std::string name = files[f].first;
    Check(LinkFileRoutes::Get().routes().size() == 3 && LinkFileRoutes::Get().warnings().empty(), name + ": three routes, no warning");
    std::vector<std::string> got;
    for (const std::string& url : links) got.push_back(a.Route(url));
    if (f == 0) want = got;
    Check(want == std::vector<std::string>({"a-work", "a-work", "a-home", "a-home", ""}), name + ": the links go where the rules say");
    Check(got == want, name + ": routing is the same as without ids");
    Check(Read(w.Links()) == files[f].second, name + ": links.toml is byte for byte what the person wrote");
  }

  // A route with a wrong or repeated id is ignored on its own, in both places the warnings go; the others apply and the file is not touched.
  World w;
  Profile a("Personal");
  a.SetSpaces({{"a-work", "Work"}, {"a-home", "Home"}});
  const std::string broken =
      "[[route]]\nsite = \"github.com\"\nspace = \"Work\"\nid = \"work\"\n"           // 1: good
      "[[route]]\nsite = \"jira.example.net\"\nspace = \"Home\"\nid = \"Work\"\n"       // 2: malformed (capital)
      "[[route]]\nsite = \"example.org\"\nspace = \"Home\"\nid = \"work\"\n"            // 3: duplicate of route 1
      "[[route]]\nsite = \"other.example\"\nspace = \"Home\"\nid = 7\n"                 // 4: not text
      "[[route]]\nsite = \"last.example\"\nspace = \"Home\"\nid = \"last\"\n";          // 5: good
  Write(w.Links(), broken);
  Attached attached(w.Options());
  LinkFileRoutes::Get().SetProfileNames({"Personal"});
  Check(LinkFileRoutes::Get().routes().size() == 2, "only the two good routes apply");
  Check(a.Route("https://github.com/") == "a-work" && a.Route("https://last.example/") == "a-home", "…and both work");
  Check(a.Route("https://jira.example.net/") == "" && a.Route("https://example.org/") == "" && a.Route("https://other.example/") == "", "the routes with a bad id do nothing");
  const std::vector<std::string>& warnings = LinkFileRoutes::Get().warnings();
  Check(warnings.size() == 3 && Has(warnings, "route 3: id \"work\" is already used by route 1") && Has(warnings, "route 4: id must be text in quotes") &&
            std::any_of(warnings.begin(), warnings.end(), [](const std::string& line) { return line.starts_with("route 2: id \"Work\" isn't an id;"); }),
        "one warning for each bad id, the duplicate naming the earlier route");
  Check(WaitUntil([&] { return Read(w.Status()).find("route 3: id \\\"work\\\" is already used by route 1") != std::string::npos; }), "config-status.json has the duplicate's warning");
  Check(WaitUntil([&] { return LinksStatus(attached) && LinksStatus(attached)->warnings == warnings; }), "the service's status has them");
  Settle(base::Milliseconds(300));
  Check(Read(w.Links()) == broken, "links.toml is still byte for byte what the person wrote: no id was added, fixed or removed");
}

}  // namespace

int main(int argc, char** argv) {
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(300));
    fprintf(stderr, "FAIL the smoke did not finish in 300 seconds (a hang)\n");
    fflush(stderr);
    _exit(3);
  }).detach();
  base::AtExitManager exit_manager;
  CHECK(base::i18n::InitializeICU());  // an international site name goes through GURL's IDNA tables
  base::CommandLine::Init(argc, argv);
  // Never the person's own Omarchy folder (config_service.h).
  base::CommandLine::ForCurrentProcess()->AppendSwitchASCII(crescent::kOmarchyStateDirSwitch, "/nonexistent/omarchy");
  TestTimeouts::Initialize();
  ShippedDefault() = base::CommandLine::ForCurrentProcess()->GetSwitchValuePath("shipped-defaults");
  SourceDir() = base::CommandLine::ForCurrentProcess()->GetSwitchValuePath("source-dir");
  base::test::TaskEnvironment task_environment;
  FileRulesFirstThenTheProfilesOwn();
  LiveEditsAndSpaceChanges();
  BadEntriesAreIgnoredOnTheirOwn();
  TheCap();
  SettingsPageRowsAreReadOnlyAndTheProfilesOwnAreEditable();
  NothingIsCreatedForAnAbsentFile();
  PreloadRoutesBeforeTheFirstLoad();
  ProfileNamesCanChangeLater();
  LongAndInternationalValues();
  TwoSpacesOfOneNameUseTheFirstAndSay();
  TheCardSaysWhenTheFileCannotBeRead();
  StartBrowserServiceReadsLinksBeforeItsFirstLoad();
  RemovingAnOwnRuleLeavesTheFilesRule();
  OneProfileNameEverywhere();
  ShippedDefaultSetsNothing();
  RoutingIsTheSameWithAndWithoutIds();
  printf("links file: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
