// Copyright 2026 Crescent Authors. MIT License.
// rules.toml in the browser (rules_file.h), on real PrefServices holding a Profile's Space registry and folders, the real config service, a real file system and a
// real watcher. Everything lives in temporary folders; nothing of the person's is read.
//
//   * with no rules.toml a link is routed as links.toml and the Profile's own rules say;
//   * `space`: rules.toml before links.toml before the Profile's own; a missing or a shared Space name leaves the page to the next; site matching is links.toml's;
//   * `peek`, `archive_after`, `keep_loaded` and tags: what each decides for a page, and without a rule;
//   * `pin_to`: the folder and Space, "./Folder", a notice for another Space, a missing Space or folder moves nothing, and a tab of a group or split view stays;
//   * a Space that is being made is no destination; what a file holds is shown with no control characters;
//   * the places of `keep_loaded`: the first 25 pages that ask, then the one that waited longest;
//   * local/rules.toml over rules.toml, an edit applies to the next act, and the browser's own start reads rules.toml off the UI thread;
//   * what a Profile lacks is in config-status.json;
//   * Copy as Rules: the text, pasted into rules.toml, sends the same links to the same Spaces, and making it writes no file.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/check_op.h"
#include "base/command_line.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/i18n/icu_util.h"
#include "base/run_loop.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/time/time.h"
#include "base/values.h"
#include "build/build_config.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/pref_service_factory.h"
#include "components/prefs/testing_pref_store.h"
#include "crescent/config_service.h"
#include "crescent/file_settings.h"
#include "crescent/folder_registry.h"
#include "crescent/link_file_routes.h"
#include "crescent/link_routing.h"
#include "crescent/rules_file.h"
#include "crescent/settings_features.h"
#include "crescent/workspace_registry.h"
#include "url/gurl.h"

namespace {

using crescent::ConfigService;
using crescent::ConfigServiceOptions;
using crescent::LinkFileRoutes;
using crescent::RulesFile;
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

bool Has(const std::vector<std::string>& lines, const std::string& line) {
  for (const std::string& l : lines)
    if (l == line) return true;
  return false;
}

struct World {
  World() { Check(dir.CreateUniqueTempDir(), "temp dir"); }
  base::FilePath Config() const { return dir.GetPath().AppendASCII("home/.config/crescent"); }
  base::FilePath Defaults() const { return dir.GetPath().AppendASCII("app/defaults"); }
  base::FilePath UserData() const { return dir.GetPath().AppendASCII("user-data"); }
  base::FilePath Links() const { return Config().AppendASCII("links.toml"); }
  base::FilePath Rules() const { return Config().AppendASCII("rules.toml"); }
  base::FilePath LocalRules() const { return Config().AppendASCII("local").AppendASCII("rules.toml"); }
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

// A service attached to both files' rules, loaded.
struct Attached {
  explicit Attached(ConfigServiceOptions options) : service(std::move(options)) {
    LinkFileRoutes::Get().ResetForTesting();
    RulesFile::Get().ResetForTesting();
    LinkFileRoutes::Get().Attach(&service);
    RulesFile::Get().Attach(&service);
    service.Start();
    Check(WaitUntil([&] { return service.loaded(); }), "the first load arrives");
  }
  ~Attached() {
    LinkFileRoutes::Get().Detach(&service);
    RulesFile::Get().Detach(&service);
    LinkFileRoutes::Get().ResetForTesting();
    RulesFile::Get().ResetForTesting();
  }
  ConfigService service;
};

// One Profile: its name, its Space registry, its folders and its own link rules.
struct Profile {
  explicit Profile(std::string profile_name) : name(std::move(profile_name)) {
    auto registry = base::MakeRefCounted<PrefRegistrySimple>();
    registry->RegisterDictionaryPref(crescent::kWorkspaceRegistryPref);
    registry->RegisterDictionaryPref(crescent::kSidebarFoldersPref);
    registry->RegisterListPref(crescent::kLinkRoutesPref);
    auto store = base::MakeRefCounted<TestingPrefStore>();
    store->SetInitializationCompleted();
    PrefServiceFactory factory;
    factory.set_user_prefs(store);
    prefs = factory.Create(registry);
  }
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
  // (id, name, space id, parent folder id)
  void SetFolders(const std::vector<std::vector<std::string>>& folders) {
    base::ListValue list;
    for (const auto& folder : folders) {
      base::DictValue record;
      record.Set("id", folder[0]);
      record.Set("name", folder[1]);
      record.Set("space_id", folder[2]);
      record.Set("parent_id", folder[3]);
      list.Append(std::move(record));
    }
    base::DictValue value;
    value.Set("folders", std::move(list));
    prefs->SetDict(crescent::kSidebarFoldersPref, std::move(value));
  }
  const base::DictValue& Registry() const { return prefs->GetDict(crescent::kWorkspaceRegistryPref); }
  std::vector<config::NamedSpace> Named() const { return crescent::NamedSpacesFrom(Registry(), prefs->GetDict(crescent::kSidebarFoldersPref)); }
  std::string Route(const std::string& url) const {
    return crescent::RouteLinkForProfile(name, Registry(), prefs->GetList(crescent::kLinkRoutesPref), GURL(url)).value_or("");
  }
  config::RuleOutcome Page(const std::string& url, const std::string& title = std::string()) const {
    return crescent::RuleOutcomeForPage(GURL(url), title, name, Registry());
  }
  crescent::RulePinPlace Pin(const std::string& url, const std::string& current) const {
    return crescent::DecideRulePin(Page(url), current, Named());
  }
  std::string name;
  std::unique_ptr<PrefService> prefs;
};

void Standard(Profile& a) {
  a.SetSpaces({{"a-home", "Home"}, {"a-work", "Work"}, {"a-play", "Play"}, {"a-twin", "Twin"}, {"a-twin2", "twin"}});
  a.SetFolders({{"f1", "Reviews", "a-work", ""}, {"f2", "Old", "a-work", "f1"}, {"f3", "Reviews", "a-play", ""}});
}

void NoFileChangesNothing() {
  World w;
  Profile a("Personal");
  Standard(a);
  Write(w.Links(), "[[route]]\nsite = \"github.com\"\nspace = \"Work\"\n");
  a.prefs->SetList(crescent::kLinkRoutesPref, crescent::WriteLinkRoutes({{crescent::LinkRouteMatch::kSite, "own.example", "a-play"}}));
  Attached attached(w.Options());
  Check(RulesFile::Get().rules().rules.empty(), "no rules.toml, no rules");
  Check(a.Route("https://github.com/x") == "a-work" && a.Route("https://own.example/") == "a-play" && a.Route("https://other.example/").empty(),
        "links are routed as without rules.toml");
  Check(!a.Page("https://github.com/x").space && !a.Pin("https://github.com/x", "a-home").move && a.Pin("https://github.com/x", "a-home").notice.empty(),
        "a pin stays where it is made");
  Check(crescent::RuleRouteRows(RulesFile::Get().rules(), a.name).empty(), "Settings has no rule row");
}

void SpaceOrderAndFallbacks() {
  World w;
  Profile a("Personal");
  Standard(a);
  Write(w.Links(), "[[route]]\nsite = \"github.com\"\nspace = \"Work\"\n[[route]]\nsite = \"twin.example\"\nspace = \"Work\"\n[[route]]\nsite = \"gone.example\"\nspace = \"Work\"\n");
  Write(w.Rules(),
        "[rule.gh]\nsite = \"github.com\"\nspace = \"Play\"\n"
        "[rule.twin]\nsite = \"twin.example\"\nspace = \"Twin\"\n"
        "[rule.gone]\nsite = \"gone.example\"\nspace = \"Nowhere\"\n"
        "[rule.other]\nsite = \"other.example\"\nprofile = \"Work Profile\"\nspace = \"Play\"\n"
        "[rule.own]\ncontains = \"own\"\nspace = \"Home\"\n");
  a.prefs->SetList(crescent::kLinkRoutesPref, crescent::WriteLinkRoutes({{crescent::LinkRouteMatch::kSite, "own.example", "a-play"}}));
  Attached attached(w.Options());
  Check(a.Route("https://gist.github.com/x") == "a-play", "rules.toml comes before links.toml, and a site takes its subdomains");
  Check(a.Route("https://GitHub.com./x") == "a-play", "one trailing dot is the same site");
  // A rule's `site` matches what links.toml's and Settings' Site match, whatever way the host is written.
  const crescent::LinkRoute settings_site{crescent::LinkRouteMatch::kSite, "github.com", "a-play"};
  for (const char* url : {"https://github.com../x", "https://a.b.github.com/x", "https://github.com:8443/x", "https://user@github.com/x", "https://github.community/x",
                          "https://example.org/github.com"}) {
    Check(crescent::LinkRouteMatches(settings_site, GURL(url)) == (a.Route(url) == "a-play"), std::string("a site matches as Settings' Site does: ") + url);
  }
  Check(a.Route("https://notgithub.com/x").empty(), "another site that ends alike is not matched");
  Check(a.Route("https://twin.example/") == "a-work", "a name two Spaces share is refused: links.toml applies");
  Check(a.Route("https://gone.example/") == "a-work", "a Space that is not there: links.toml applies");
  Check(a.Route("https://other.example/").empty(), "a rule for another Profile does nothing");
  Check(a.Route("https://own.example/") == "a-home", "rules.toml comes before the Profile's own rules");
  Check(a.Route("file:///tmp/own").empty(), "only http and https addresses are matched");
  const auto rows = crescent::RuleRouteRows(RulesFile::Get().rules(), a.name);
  Check(rows.size() == 4 && rows[0].text == u"Links to github.com open in Play" && rows[0].source == u"rules.toml: gh",
        "Settings lists this Profile's space rules");
  const auto notes = crescent::RuleNotesForProfile(a.name, a.Registry(), a.prefs->GetDict(crescent::kSidebarFoldersPref), {"Personal"});
  Check(Has(notes, "rule gone: Profile Personal has no Space named Nowhere"), "a missing Space is a note");
  Check(Has(notes, "rule twin: Profile Personal has 2 Spaces named Twin"), "a shared name is a note");
  Check(Has(notes, "rule other: no Profile is named \"Work Profile\""), "a Profile that is not there is a note");
  // local/rules.toml lies over the file, and an edit applies to the next link.
  Write(w.LocalRules(), "[rule.gh]\nsite = \"github.com\"\nspace = \"Home\"\n");
  Check(WaitUntil([&] { return a.Route("https://github.com/") == "a-home"; }), "local/rules.toml replaces the rule of the same id");
  Write(w.LocalRules(), "");
  Write(w.Rules(), "[rule.gh]\nsite = \"github.com\"\nspace = \"Work\"\n");
  Check(WaitUntil([&] { return a.Route("https://github.com/") == "a-work" && a.Route("https://own.example/") == "a-play"; }), "an edit applies to the next link");
  // A rename of the Space is seen without a reload of the file.
  a.SetSpaces({{"a-home", "Home"}, {"a-work", "Job"}});
  Check(a.Route("https://github.com/").empty(), "after a rename neither file's rule finds the Space");
  Check(!crescent::RuleSpaceForLink(a.name, a.Registry(), GURL("https://github.com/")).has_value(), "the renamed Space is not found by its old name");
}

void PinTo() {
  World w;
  Profile a("Personal");
  Standard(a);
  Write(w.Rules(),
        "[rule.gh]\nsite = \"github.com\"\npin_to = \"Work/Reviews/Old\"\n"
        "[rule.here]\nsite = \"here.example\"\npin_to = \"./Reviews\"\n"
        "[rule.top]\nsite = \"top.example\"\npin_to = \"Play\"\n"
        "[rule.folder]\nsite = \"nofolder.example\"\npin_to = \"Work/Missing\"\n"
        "[rule.space]\nsite = \"nospace.example\"\npin_to = \"Nowhere\"\n"
        "[rule.twin]\nsite = \"twin.example\"\npin_to = \"Twin\"\n");
  Attached attached(w.Options());
  auto place = a.Pin("https://github.com/x", "a-work");
  Check(place.move && place.space == "a-work" && place.folder == "f2" && place.notice.empty(), "the folder in the tab's own Space, silently");
  place = a.Pin("https://github.com/x", "a-home");
  Check(place.move && place.space == "a-work" && place.folder == "f2" && place.notice == u"Pinned to Work › Reviews › Old",
        "another Space is said: " + base::UTF16ToUTF8(place.notice));
  place = a.Pin("https://here.example/", "a-play");
  Check(place.move && place.space == "a-play" && place.folder == "f3" && place.notice.empty(), "./ is the tab's own Space");
  place = a.Pin("https://here.example/", "a-home");
  Check(!place.move && !place.notice.empty(), "./ a folder the Space lacks: nothing moves, and it is said");
  place = a.Pin("https://top.example/", "a-home");
  Check(place.move && place.space == "a-play" && place.folder.empty() && place.notice == u"Pinned to Play", "a Space's top level");
  // A tab that was in a group or a split view before the pin does not leave its Space.
  place = a.Pin("https://github.com/x", "a-home");
  Check(crescent::RulePinMayMove(place, "a-home", false) && !crescent::RulePinMayMove(place, "a-home", true) && crescent::RulePinMayMove(place, "a-work", true),
        "a group or split view holds a tab in its Space");
  Check(place.held == u"Pinned here: a tab of a group or split view is not moved to Work › Reviews › Old", "and it is said: " + base::UTF16ToUTF8(place.held));
  for (const char* url : {"https://nofolder.example/", "https://nospace.example/", "https://twin.example/"}) {
    place = a.Pin(url, "a-home");
    Check(!place.move && !place.notice.empty(), std::string("nothing moves and it is said: ") + url);
  }
  const auto notes = crescent::RuleNotesForProfile(a.name, a.Registry(), a.prefs->GetDict(crescent::kSidebarFoldersPref), {"Personal"});
  Check(Has(notes, "rule space: Profile Personal: No Space named Nowhere in this Profile"), "a pin's missing Space is a note");
  Check(Has(notes, "rule twin: Profile Personal: This Profile has 2 Spaces named Twin"), "…a shared name too");
  Check(Has(notes, "rule folder: Profile Personal: Work has no folder Missing"), "…and a missing folder");
  attached.service.SetRulesNotes(notes);
  Check(WaitUntil([&] { return Read(w.Status()).find("No Space named Nowhere") != std::string::npos; }), "config-status.json has the notes");
  attached.service.SetRulesNotes({});
  Check(WaitUntil([&] { return Read(w.Status()).find("No Space named Nowhere") == std::string::npos; }), "…until they are fixed");
}

void StartBrowserServiceReadsNoRulesOnItsOwnThread() {
  for (const bool with_file : {true, false}) {
    World w;
    base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
    command_line->AppendSwitchPath(crescent::kConfigDirSwitch, w.Config());
    if (with_file) Write(w.Rules(), "[rule.gh]\nsite = \"github.com\"\nspace = \"Work\"\n");
    Profile a("Personal");
    Standard(a);
    crescent::FileSettings::Get().ResetForTesting();
    LinkFileRoutes::Get().ResetForTesting();
    RulesFile::Get().ResetForTesting();
    ConfigService::StartBrowserService(w.UserData());
    // rules.toml is on disk and not yet read: it was not read on this thread. A link from another app waits for loaded() (quick_window.cc).
    Check(ConfigService::Get() && !ConfigService::Get()->loaded(), "the service has not loaded yet");
    Check(RulesFile::Get().rules().rules.empty() && a.Route("https://github.com/").empty(), "nothing of rules.toml is read at the start");
    Check(WaitUntil([&] { return ConfigService::Get()->loaded(); }), "the first load arrives");
    Check(a.Route("https://github.com/") == (with_file ? "a-work" : ""), with_file ? "…and brings the rules" : "with neither file there are none");
    ConfigService::StopBrowserService();
    Settle(base::Milliseconds(100));
    command_line->RemoveSwitch(crescent::kConfigDirSwitch);
    crescent::FileSettings::Get().ResetForTesting();
    LinkFileRoutes::Get().ResetForTesting();
    RulesFile::Get().ResetForTesting();
  }
}

// The Create a Space panel's Space is in the registry and is not one yet.
void ASpaceBeingMadeIsNoDestination() {
  World w;
  Profile a("Personal");
  Standard(a);
  Write(w.Rules(), "[rule.gh]\nsite = \"github.com\"\nspace = \"New\"\npin_to = \"New\"\n");
  Attached attached(w.Options());
  base::DictValue registry = a.Registry().Clone();
  base::DictValue record;
  record.Set("id", "a-new");
  record.Set("name", "New");
  record.Set(crescent::kSpaceDraftKey, true);
  registry.FindList("spaces")->Append(std::move(record));
  a.prefs->SetDict(crescent::kWorkspaceRegistryPref, std::move(registry));
  Check(a.Route("https://github.com/").empty(), "a link does not go to a Space being made");
  Check(!a.Pin("https://github.com/", "a-home").move, "nor a pin");
  for (const config::NamedSpace& space : a.Named()) Check(space.id != "a-new", "it is not among the Spaces");
}

void WhatAFileHoldsIsShownCleanly() {
  World w;
  Write(w.Rules(), "[rule.odd]\nsite = \"a.com\"\nspace = \"Wo\\nr\\u0007k\"\n");
  Attached attached(w.Options());
  const auto rows = crescent::RuleRouteRows(RulesFile::Get().rules(), "Personal");
  Check(rows.size() == 1, "one row");
  if (rows.size() == 1) Check(rows[0].text.find(u'\n') == std::u16string::npos && rows[0].text.find(u'\a') == std::u16string::npos, "no control character is shown");
}

void KeepPlaces() {
  crescent::RuleKeepShare share;
  const int places = static_cast<int>(crescent::kMaxRuleKeptTabsPerWindow);
  for (int page = 0; page < places + 2; ++page) Check(!share.Set(page, true).has_value(), "asking takes no place from another");
  Check(share.kept(0) && share.kept(places - 1) && !share.kept(places) && share.over(), "the first to ask have the places");
  Check(!share.Set(0, true).has_value() && share.kept(0), "asking again changes nothing");
  Check(share.Set(3, false) == std::optional<int>(places) && !share.kept(3) && share.kept(places) && share.over(), "a free place goes to who waited longest");
  Check(!share.Set(places + 1, false).has_value() && !share.over(), "one that stops waiting takes none");
  Check(!share.Set(4, false).has_value() && !share.kept(4), "with nobody waiting the place stays free");
  Check(!share.Set(99, true).has_value() && share.kept(99), "…for the next to ask");
}

// peek, archive_after, keep_loaded and tags: what each decides for a page now, and the fallbacks without a rule.
void PeekArchiveKeepAndTags() {
  World w;
  Profile a("Personal");
  Standard(a);
  Write(w.Rules(),
        "[rule.work]\nsite = \"github.com\"\ntag = [\"+work\"]\n"
        "[rule.quiet]\ntagged = \"work\"\npeek = false\n"
        "[rule.loud]\nsite = \"docs.example\"\npeek = true\n"
        "[rule.short]\nsite = \"news.example\"\narchive_after = \"12h\"\n"
        "[rule.never]\ntitle = \"RFC\"\narchive_after = \"never\"\nkeep_loaded = true\n");
  Attached attached(w.Options());
  Check(!crescent::PeekWithRule(a.Page("https://github.com/x"), true), "peek = false keeps Peek off though the switch is on");
  Check(crescent::PeekWithRule(a.Page("https://docs.example/"), false), "peek = true turns it on though the switch is off");
  Check(crescent::PeekWithRule(a.Page("https://other.example/"), true) && !crescent::PeekWithRule(a.Page("https://other.example/"), false),
        "no rule: the switch decides");
  Check(a.Page("https://github.com/x").tags.contains("work") && a.Page("https://other.example/").tags.empty(), "tags are each page's own");
  Check(crescent::ArchiveHoursWithRule(a.Page("https://news.example/"), 0) == 12, "a rule's time applies though the Profile says never");
  Check(crescent::ArchiveHoursWithRule(a.Page("https://other.example/"), 24) == 24, "no rule: the Profile's time");
  Check(crescent::ArchiveHoursWithRule(a.Page("https://other.example/", "An RFC draft"), 24) == 0, "never, by the title of this moment");
  Check(crescent::AnyRuleSetsArchive(RulesFile::Get().rules()), "the pass runs for the rules");
  const config::RuleOutcome kept = a.Page("https://other.example/", "rfc");
  Check(kept.keep_loaded && kept.keep_loaded->value && kept.keep_loaded->rule == "never", "keep_loaded, with the rule that says so");
  Check(!a.Page("https://other.example/").keep_loaded, "…and not once the title changed");
  Write(w.Rules(), "[rule.work]\nsite = \"github.com\"\ntag = [\"+work\"]\n");
  Check(WaitUntil([&] { return !crescent::AnyRuleSetsArchive(RulesFile::Get().rules()); }), "an edit applies to the next pass");
  Check(crescent::PeekWithRule(a.Page("https://github.com/x"), true), "…and to the next click");

  // A mode's rules are laid over the person's own while it is on, and go with it.
  Write(w.Config().AppendASCII("modes").AppendASCII("focus.toml"),
        "[rule.work]\ndisabled = true\n[rule.quiet]\nsite = \"github.com\"\npeek = false\n");
  ConfigService& service = attached.service;
  Check(WaitUntil([&] { return service.FindMode("focus") != nullptr; }), "the mode is read");
  Check(crescent::PeekWithRule(a.Page("https://github.com/x"), true) && a.Page("https://github.com/x").tags.contains("work"), "a mode that is not on changes no rule");
  Check(service.SetActiveMode("focus") && !crescent::PeekWithRule(a.Page("https://github.com/x"), true) && a.Page("https://github.com/x").tags.empty(),
        "with the mode on its rule applies, and the one it turns off does not");
  Check(service.SetActiveMode("") && crescent::PeekWithRule(a.Page("https://github.com/x"), true) && a.Page("https://github.com/x").tags.contains("work"),
        "and off gives back the person's own");
}

const char kRoutes[] =
    "[[route]]\nsite = \"github.com\"\nspace = \"Work\"\n"
    "[[route]]\ncontains = \"jira\"\nspace = \"Play\"\nprofile = \"Personal\"\n";
const char kOwnRules[] = "# mine\n[rule.keep]\nsite = \"keep.example\"\nkeep_loaded = true\n";

void CopyAsRulesKeepsEveryRoute() {
  World w;
  Profile a("Personal");
  Standard(a);
  Write(w.Links(), kRoutes);
  Write(w.Rules(), kOwnRules);
  Attached attached(w.Options());
  const std::vector<std::string> urls = {"https://gist.github.com/x", "https://a.example/JIRA/1", "https://other.example/"};
  std::vector<std::string> before;
  for (const auto& url : urls) before.push_back(a.Route(url));
  Check(attached.service.links_resolved() != nullptr, "the routes are read");
  if (!attached.service.links_resolved()) return;
  const config::LinksAsRulesText copy = config::LinksAsRules(*attached.service.links_resolved(), crescent::FileRouteNormalizer());
  Check(copy.ok, "the routes are given as rules: " + copy.problem);
  Settle(base::Milliseconds(200));
  Check(Read(w.Links()) == kRoutes && Read(w.Rules()) == kOwnRules, "no file is written");
  // The person pastes it and takes the routes out.
  Write(w.Rules(), std::string(kOwnRules) + copy.text);
  Write(w.Links(), "");
  Check(WaitUntil([&] { return LinkFileRoutes::Get().routes().empty() && RulesFile::Get().rules().rules.size() == 3; }), "both files are read again");
  for (size_t i = 0; i < urls.size(); ++i) Check(a.Route(urls[i]) == before[i], "the same link goes to the same Space: " + urls[i]);
}

// A route to a name two Spaces share goes to the first of them in links.toml and nowhere as a rule: Settings gives no rules then.
void ASharedNameStopsTheCopy() {
  Profile a("Personal");
  Standard(a);
  config::FileRoute route;
  route.pattern = "github.com";
  route.space = "Twin";
  Check(crescent::SharedSpaceOfARoute({route}, a.name, a.Registry()) == std::optional<std::string>("Twin"), "a shared name is found");
  route.profile = "Other";
  Check(!crescent::SharedSpaceOfARoute({route}, a.name, a.Registry()), "another Profile's route is not this one's");
  route.profile = "Personal";
  route.space = "Work";
  Check(!crescent::SharedSpaceOfARoute({route}, a.name, a.Registry()), "a name one Space has is copied");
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
  CHECK(base::i18n::InitializeICU());
  base::CommandLine::Init(argc, argv);
  // Never the person's own Omarchy folder (config_service.h).
  base::CommandLine::ForCurrentProcess()->AppendSwitchASCII(crescent::kOmarchyStateDirSwitch, "/nonexistent/omarchy");
  TestTimeouts::Initialize();
  base::test::TaskEnvironment task_environment;
  NoFileChangesNothing();
  SpaceOrderAndFallbacks();
  PinTo();
  StartBrowserServiceReadsNoRulesOnItsOwnThread();
  ASpaceBeingMadeIsNoDestination();
  WhatAFileHoldsIsShownCleanly();
  KeepPlaces();
  PeekArchiveKeepAndTags();
  CopyAsRulesKeepsEveryRoute();
  ASharedNameStopsTheCopy();
  printf("rules file: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
