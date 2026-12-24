// Copyright 2026 Crescent Authors. MIT License.
// Live theme reload and Follow Omarchy (issue #281, PR 3), through the browser's own start and watchers, all with temporary folders (the config folder and
// Omarchy's state folder are named by switch):
//   * an edit, a new folder and a removed folder show without a restart, and "changed" is told once, and not at all for a save that changes nothing;
//   * a theme that stops loading keeps its last good version, with the reason in config-status.json and in the pickers' line, until it is fixed;
//   * linked themes folders, theme folders and theme files are followed through their targets;
//   * Follow Omarchy is offered only where Omarchy has a current theme, follows its staged theme swaps, keeps the last good colours, and becomes missing with the
//     folder; nothing else Omarchy writes is read;
//   * grain, glow, light or dark and texture follow a theme file's edits wherever the person has not changed them, and "Theme's own" texture goes back to that;
//   * editing a theme runs no theme-changed hook;
//   * on macOS an edit still shows while a new watcher's events are held back, and the looking for them ends once the watcher has been heard from;
//   * a save is not overtaken by a reload, links to nowhere are retried less and less often, and only a few theme lists are kept.
#include <algorithm>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_writer.h"
#include "base/memory/raw_ptr.h"
#include "base/run_loop.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "base/values.h"
#include "build/build_config.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/testing_pref_service.h"
#include "crescent/config_service.h"
#include "crescent/hook_events.h"
#include "crescent/smoke_files.h"
#include "crescent/theme_choices.h"
#include "crescent/theme_files.h"
#include "crescent/theme_mixer.h"
#include "crescent/theme_save.h"
#include "crescent/theme_test_support.h"
#include "crescent/themes.h"
#include "crescent/workspace_prefs.h"

namespace {

using crescent::ConfigService;
using crescent::PrismColor;
using crescent::PrismRGB;
using crescent::Theme;
using crescent::ThemeRef;
using crescent::ThemeSettings;
namespace config = crescent::config;

int checks = 0;
int failures = 0;
void Require(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAIL " << what << "\n";
  }
}

template <typename Condition>
bool WaitUntil(Condition condition, base::TimeDelta timeout = base::Seconds(10)) {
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
// Long enough for the watcher, the quiet moment and the read: what has not happened by then does not.
void Quiet() { Settle(base::Milliseconds(1800)); }

std::string Read(const base::FilePath& path) {
  std::string text;
  base::ReadFileToString(path, &text);
  return text;
}
void Write(const base::FilePath& path, const std::string& text) {
  base::CreateDirectory(path.DirName());
  Require(base::WriteFile(path, text), "write " + path.AsUTF8Unsafe());
}
std::string Json(const base::DictValue& dict) {
  std::string out;
  base::JSONWriter::Write(dict, &out);
  return out;
}

std::string Harbor(const std::string& primary, const std::string& extra = std::string()) {
  return "name = \"Harbor\"\nbase = \"afterglow\"\ndefault_shade = \"storm\"\n" + extra + "\n[shades.storm]\nname = \"Storm\"\nprimary = \"" + primary +
         "\"\nsecondary = \"#2B3A4C\"\naccent = \"#5B8FD6\"\n";
}
std::string Colors(const std::string& accent, const std::string& background = "#1a1b26") {
  return "mode = \"dark\"\nbackground = \"" + background + "\"\nforeground = \"#c0caf5\"\naccent = \"" + accent +
         "\"\nred = \"#f7768e\"\nblue = \"#7aa2f7\"\ngreen = \"#9ece6a\"\n";
}

// macOS may hold a new watcher's events back for 20 seconds and more, and the folders are read in its place every second until then. Counting reads, or seeing
// that none happens, means nothing before every watcher has been heard from: where one is not in time, that is a failure of its own.
bool WatchersHeard() {
  const bool heard = WaitUntil([] { return ConfigService::AllWatchersHeardForTesting(); }, base::Seconds(30));
  Require(heard, "every watcher is heard from within 30 s (macOS is holding events back, so reads cannot be counted)");
  return heard;
}
// The reads that something asked for: not those made in the place of a watcher that was not yet heard from.
int Reads() { return ConfigService::ReloadsForTesting() - ConfigService::UnheardReloadsForTesting(); }

// A wait that times out says which part failed: ReloadAll reads without the watcher.
template <typename Condition>
bool Shows(ConfigService* service, Condition condition, const std::string& what) {
  const bool ok = WaitUntil(condition);
  std::string why;
  if (!ok) {
    service->ReloadAll();
    why = WaitUntil(condition) ? ": the watcher missed it (ReloadAll shows it)" : ": ReloadAll does not show it either (the reader)";
  }
  Require(ok, what + why);
  return ok;
}

// A browser's folders and its config service, started as the browser starts it.
struct Browser {
  Browser() {
    Require(dir.CreateUniqueTempDir(), "temp dir");
    // The real path: macOS's temporary folder is behind a link, and watchers report real paths.
    root = base::MakeAbsoluteFilePath(dir.GetPath());
    crescent::SetUserThemes({});
  }
  ~Browser() { Stop(); }

  base::FilePath Config() const { return root.AppendASCII("config"); }
  base::FilePath Themes() const { return Config().AppendASCII("themes"); }
  base::FilePath Theme(const std::string& id) const { return Themes().AppendASCII(id); }
  base::FilePath ThemeFile(const std::string& id) const { return Theme(id).AppendASCII("crescent.toml"); }
  base::FilePath Outside() const { return root.AppendASCII("outside"); }
  base::FilePath Omarchy() const { return root.AppendASCII("state").AppendASCII("omarchy"); }
  base::FilePath Current() const { return Omarchy().AppendASCII("current"); }
  base::FilePath Status() const { return root.AppendASCII("user-data").AppendASCII(crescent::kConfigStatusFileName); }

  // `at_profile_load` runs where the browser loads its first Profile: after the service is started, before its own first load has arrived.
  void Start(base::OnceClosure at_profile_load = base::DoNothing()) {
    base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
    command_line->AppendSwitchPath(crescent::kConfigDirSwitch, Config());
    command_line->AppendSwitchPath(crescent::kOmarchyStateDirSwitch, Omarchy());
    ConfigService::StartBrowserService(root.AppendASCII("user-data"));
    running = true;
    service = ConfigService::Get();
    std::move(at_profile_load).Run();
    Require(WaitUntil([&] { return service->loaded(); }), "the service loads");
    // Watches begin a moment after they are asked for.
    Settle(base::Milliseconds(1400));
    themes_subscription = crescent::SubscribeUserThemes(base::BindLambdaForTesting([this] {
      ++changes;
      changed.assign(crescent::ChangedUserThemes().begin(), crescent::ChangedUserThemes().end());
    }));
    service_subscription = service->Subscribe(base::BindLambdaForTesting([this] { ++told; }));
  }
  void Stop() {
    if (!running) return;
    running = false;
    themes_subscription = {};
    service_subscription = {};
    service = nullptr;
    ConfigService::StopBrowserService();
    base::RunLoop().RunUntilIdle();
    base::CommandLine::ForCurrentProcess()->RemoveSwitch(crescent::kConfigDirSwitch);
    base::CommandLine::ForCurrentProcess()->RemoveSwitch(crescent::kOmarchyStateDirSwitch);
    crescent::SetUserThemes({});
  }

  const config::ThemeStatus* StatusOf(const std::string& id) const {
    for (const config::ThemeStatus& status : service->themes())
      // A folder named like Follow Omarchy is listed too, as skipped: that one is not the theme.
      if (status.id == id && (id == config::kOmarchyThemeId ? status.followed : status.user)) return &status;
    return nullptr;
  }
  std::string KeptLine(const std::string& prefer = std::string()) const { return config::KeptThemeLine(service->themes(), prefer); }

  // Omarchy's own way of switching: the next theme is made beside the current one, takes its place, and the generation is written.
  void Swap(const std::string& colors) {
    const base::FilePath next = Current().AppendASCII("next-theme");
    const base::FilePath theme = Current().AppendASCII("theme");
    Write(next.AppendASCII("colors.toml"), colors);
    base::DeletePathRecursively(theme);
    Require(base::Move(next, theme), "the swap");
    Write(Current().AppendASCII("theme.generation"), std::to_string(++generation) + "\n");
  }

  base::ScopedTempDir dir;
  base::FilePath root;
  raw_ptr<ConfigService> service = nullptr;
  bool running = false;
  int generation = 0;
  int changes = 0;  // SetUserThemes' "changed"
  int told = 0;     // the service's
  std::vector<std::string> changed;
  base::CallbackListSubscription themes_subscription, service_subscription;
};

void Register(TestingPrefServiceSimple* prefs) {
  prefs->registry()->RegisterStringPref(crescent::kThemePref, "prism");
  prefs->registry()->RegisterDictionaryPref(crescent::kThemeOptionsPref);
  prefs->registry()->RegisterStringPref(crescent::kAppearanceModePref, "spectrum");
  prefs->registry()->RegisterDictionaryPref(crescent::kWorkspaceRegistryPref);
}
base::DictValue Space(const std::string& id, const ThemeSettings& look) {
  ThemeSettings own = look;
  own.space_look = true;
  base::DictValue space;
  space.Set("id", id);
  space.Set("look", crescent::SpaceLookDict(own));
  return space;
}
std::string Stored(const TestingPrefServiceSimple& prefs) {
  return prefs.GetString(crescent::kThemePref) + " " + Json(prefs.GetDict(crescent::kThemeOptionsPref));
}

PrismColor Primary(const std::string& id) {
  const crescent::UserTheme* own = crescent::FindUserTheme(id);
  if (!own) return 0;
  for (const auto& preset : own->data.presets)
    if (preset.id == "storm") return preset.primary;
  return 0;
}
uint32_t Accent() {
  const crescent::UserTheme* own = crescent::FindUserTheme(config::kOmarchyThemeId);
  return own && own->data.palette ? own->data.palette->accent : 0;
}

std::vector<std::string> CardNames() {
  std::vector<std::string> names;
  for (const auto& card : crescent::ProfileThemeCards(ThemeSettings())) {
    names.push_back(base::UTF16ToUTF8(card.name) + (card.tag.empty() ? "" : " (" + base::UTF16ToUTF8(card.tag) + ")"));
  }
  return names;
}
std::string Cards() {
  std::string all;
  for (const std::string& name : CardNames()) all += name + "|";
  return all;
}

const PrismColor kFirst = PrismRGB(0x5F, 0x78, 0x94);
const PrismColor kSecond = PrismRGB(0xA0, 0x30, 0x50);

void EditsAndFolders() {
  Browser browser;
  Write(browser.ThemeFile("harbor"), Harbor("#5F7894"));
  Write(browser.ThemeFile("night"), "name = \"Night\"\nbase = \"meridian\"\n");
  browser.Start();
  Require(Primary("harbor") == kFirst && browser.changes == 0, "as read at start");
  const crescent::UserTheme* night = crescent::FindUserTheme("night");

  TestingPrefServiceSimple prefs;
  Register(&prefs);
  Require(crescent::WriteThemeSettings(&prefs, crescent::ReadThemeSettings(&prefs, crescent::FindUserTheme("harbor")->Ref())), "chosen");
  const ThemeSettings before = crescent::ReadThemeSettings(&prefs);
  const uint32_t sidebar = crescent::ResolveTheme(before, false).sidebar_top;

  // An edit.
  const base::TimeTicks saved = base::TimeTicks::Now();
  Write(browser.ThemeFile("harbor"), Harbor("#A03050"));
  Shows(browser.service, [&] { return Primary("harbor") == kSecond; }, "an edit is installed");
  const base::TimeDelta edit_took = base::TimeTicks::Now() - saved;
  Require(edit_took < base::Seconds(5), "an edit shows within a few seconds: " + std::to_string(edit_took.InMilliseconds()) + " ms");
  Quiet();
  Require(browser.changes == 1, "changed is told once: " + std::to_string(browser.changes));
  Require(browser.changed == std::vector<std::string>{"harbor"}, "and names only the theme that changed");
  Require(night && night->data.name == u"Night" && browser.StatusOf("harbor") && browser.StatusOf("harbor")->error.empty(), "the rest is as it was");
  Require(crescent::ResolveTheme(crescent::ReadThemeSettings(&prefs), false).sidebar_top != sidebar, "the chosen theme draws the new colour");

  // The same bytes again.
  browser.changes = 0;
  browser.told = 0;
  Write(browser.ThemeFile("harbor"), Harbor("#A03050"));
  Quiet();
  Require(browser.changes == 0 && browser.told == 0, "a save that changes nothing installs nothing");
  std::vector<crescent::UserTheme> same(crescent::UserThemes().begin(), crescent::UserThemes().end());
  const crescent::UserTheme* held = crescent::FindUserTheme("harbor");
  crescent::SetUserThemes(same);
  Require(browser.changes == 0 && crescent::FindUserTheme("harbor") == held, "and the same list given again is the one installed already");

  // A new folder.
  Write(browser.ThemeFile("reef"), "name = \"Reef\"\nbase = \"lumen\"\n");
  Require(WaitUntil([] { return crescent::FindUserTheme("reef") != nullptr; }), "a new folder is listed");
  Require(Cards().find("|Harbor (yours)|Night (yours)|Reef (yours)|Custom") != std::string::npos, "with a card: " + Cards());

  // Removed: missing, and nothing stored is touched.
  const std::string stored = Stored(prefs);
  base::DictValue space;
  space.Set("look", crescent::SpaceLookDict(before));
  const std::string look = Json(space);
  Require(base::DeletePathRecursively(browser.Theme("harbor")), "removed");
  Require(WaitUntil([] { return crescent::FindUserTheme("harbor") == nullptr; }), "a removed folder is no longer listed");
  const ThemeSettings missing = crescent::ReadThemeSettings(&prefs);
  Require(crescent::ThemeMissing(missing.theme) && crescent::ThemeName(missing.theme) == u"Harbor" && missing.theme.rules == Theme::kAfterglow, "it is missing");
  Require(browser.StatusOf("harbor") == nullptr && browser.KeptLine().empty(), "a removed theme is not a broken one");
  crescent::WriteThemeSettings(&prefs, missing);
  Require(Stored(prefs) == stored, "the stored choice stays byte for byte: " + Stored(prefs));
  const auto from_space = crescent::SpaceLookSettings(space, crescent::AppearanceMode::kSpectrum);
  Require(from_space && Json(crescent::SpaceLookDict(*from_space, space.FindDict("look"))) == Json(*space.FindDict("look")) && Json(space) == look, "a Space's too");

  // Back again: it shows with nothing done.
  Write(browser.ThemeFile("harbor"), Harbor("#A03050"));
  Require(WaitUntil([] { return crescent::FindUserTheme("harbor") != nullptr; }), "the folder comes back");
  const ThemeSettings back = crescent::ReadThemeSettings(&prefs);
  Require(!crescent::ThemeMissing(back.theme) && crescent::ThemePresetInEffect(back.theme, back.preset).primary == kSecond, "and the choice shows it");

  // Renamed: the old name is missing, the new one listed.
  Require(base::Move(browser.Theme("reef"), browser.Theme("shoal")), "renamed");
  Require(WaitUntil([] { return crescent::FindUserTheme("shoal") && !crescent::FindUserTheme("reef"); }), "a renamed folder is another theme");

  // Which Profiles are painted again: those whose theme, or whose Space's look, changed.
  base::DictValue registry;
  base::ListValue spaces;
  spaces.Append(space.Clone());
  registry.Set("spaces", std::move(spaces));
  const std::vector<std::string> harbor_id = {"harbor"}, night_id = {"night"};
  Require(crescent::SpaceLooksUse(registry, harbor_id) && !crescent::SpaceLooksUse(registry, night_id) && !crescent::SpaceLooksUse(base::DictValue(), harbor_id),
          "the Spaces that use a theme");
}

void BrokenAndFixed() {
  Browser browser;
  Write(browser.ThemeFile("harbor"), Harbor("#5F7894"));
  Write(browser.ThemeFile("tide"), "name = \"Tide\"\nbase = \"harbor\"\n");
  browser.Start();
  const std::vector<crescent::UserTheme> good(crescent::UserThemes().begin(), crescent::UserThemes().end());

  Write(browser.ThemeFile("harbor"), "name = \"Harbor\"\n[shades.\n");
  Require(WaitUntil([&] { return browser.StatusOf("harbor") && browser.StatusOf("harbor")->kept; }), "a broken file is reported");
  const config::ThemeStatus* status = browser.StatusOf("harbor");
  Require(status && !status->error.empty() && status->name == "Harbor", "with the reason, under the theme's name");
  Require(std::ranges::equal(crescent::UserThemes(), good) && Primary("harbor") == kFirst, "and the last good version stays");
  Require(browser.changes == 0, "nothing on screen changes");
  Require(browser.told > 0, "the pickers are told");
  const std::string line = browser.KeptLine("harbor");
  Require(line.starts_with("Harbor couldn't be loaded: line ") && line.find(". Showing the last version that worked.") != std::string::npos, "the line: " + line);
  Require(browser.KeptLine("tide").starts_with("Tide couldn't be loaded: "), "the theme in use comes first: " + browser.KeptLine("tide"));
  Require(line.find("(and 1 more)") != std::string::npos, "the theme based on it is kept too, and counted");
  Require(WaitUntil([&] { return Read(browser.Status()).find("\"id\": \"harbor\", \"source\": \"user\", \"ok\": false, \"error\": \"line ") != std::string::npos; }),
          "config-status.json has the error: " + Read(browser.Status()));
  Require(Read(browser.Status()).find("\"showingLastGood\": true") != std::string::npos, "and says what is shown");

  // Unreadable and refused count the same.
  Write(browser.ThemeFile("harbor"), "base = \"afterglow\"\n");
  Require(WaitUntil([&] { return browser.StatusOf("harbor") && browser.StatusOf("harbor")->error == "it has no name"; }) && Primary("harbor") == kFirst,
          "a file the reader refuses");
  Require(base::DeleteFile(browser.ThemeFile("harbor")), "the file goes, the folder stays");
  Require(WaitUntil([&] { return browser.StatusOf("harbor") && browser.StatusOf("harbor")->error == "its file is missing"; }) && Primary("harbor") == kFirst,
          "a folder with nothing to read");

  Write(browser.ThemeFile("harbor"), Harbor("#A03050"));
  Require(WaitUntil([] { return Primary("harbor") == kSecond; }), "fixed");
  Require(browser.StatusOf("harbor") && browser.StatusOf("harbor")->error.empty() && !browser.StatusOf("harbor")->kept && browser.KeptLine().empty(), "and the line goes");

  // Never loaded: no card, nothing kept.
  Write(browser.ThemeFile("wreck"), "name = \"Wreck\"\n[oops\n");
  Require(WaitUntil([&] { return browser.StatusOf("wreck") != nullptr; }), "a broken new folder has a status");
  Require(!browser.StatusOf("wreck")->kept && !crescent::FindUserTheme("wreck") && Cards().find("Wreck") == std::string::npos && browser.KeptLine().empty(),
          "a theme that never loaded has no card and no last good version");
}

void SaveThenWatcher() {
  Browser browser;
  Write(browser.ThemeFile("harbor"), Harbor("#5F7894"));
  browser.Start();
  // A theme that is only standing in survives a save, which reads the folder again.
  Write(browser.ThemeFile("harbor"), "[oops\n");
  Require(WaitUntil([&] { return browser.StatusOf("harbor") && browser.StatusOf("harbor")->kept; }), "harbor is broken");
  browser.changes = 0;

  auto save = [&](const ThemeSettings& look, const std::string& name) {
    crescent::ConfigThemeResult result;
    base::RunLoop loop;
    browser.service->SaveTheme(crescent::MakeSavedTheme(look, browser.service->themes(), name),
                               base::BindLambdaForTesting([&](crescent::ConfigThemeResult answer) {
                                 result = std::move(answer);
                                 loop.Quit();
                               }));
    loop.Run();
    return result;
  };
  ThemeSettings look = crescent::DefaultThemeSettings(Theme::kAfterglow);
  look.custom1 = PrismRGB(0xC2, 0x3A, 0x6B);
  const auto saved = save(look, "Evening");
  Require(saved.ok && crescent::FindUserTheme("evening"), "saved and listed: " + saved.message);
  Quiet();
  Require(browser.changes == 1, "installed once: " + std::to_string(browser.changes));
  Require(std::ranges::count_if(crescent::UserThemes(), [](const crescent::UserTheme& theme) { return theme.id == "evening"; }) == 1, "one theme");
  Require(Primary("harbor") == kFirst && browser.StatusOf("harbor") && browser.StatusOf("harbor")->kept, "the kept theme is still kept");

  // The reserved name is not a folder Crescent makes.
  const auto reserved = save(look, "Omarchy");
  Require(reserved.ok && reserved.id == "omarchy-2", "a theme named Omarchy gets another folder: " + reserved.id + " " + reserved.message);
}

void LinkedFolders() {
  {
    // The themes folder itself is a link.
    Browser browser;
    const base::FilePath elsewhere = browser.Outside().AppendASCII("themes");
    Write(elsewhere.AppendASCII("harbor").AppendASCII("crescent.toml"), Harbor("#5F7894"));
    base::CreateDirectory(browser.Config());
    Require(crescent::MakeFolderLinkForTesting(elsewhere, browser.Themes()), "link themes/");
    browser.Start();
    Require(Primary("harbor") == kFirst, "read through the link");
    Write(elsewhere.AppendASCII("harbor").AppendASCII("crescent.toml"), Harbor("#A03050"));
    Require(WaitUntil([] { return Primary("harbor") == kSecond; }), "an edit of a linked themes folder's target");
    // The target goes: that cannot be told from a volume that is not mounted, so the themes stay.
    Require(base::Move(elsewhere, browser.Outside().AppendASCII("away")), "the target is moved");
    Require(WaitUntil([&] { return browser.StatusOf("harbor") && browser.StatusOf("harbor")->kept; }), "a link to nowhere keeps the last good themes");
    Require(Primary("harbor") == kSecond, "as they were");
    Require(base::Move(browser.Outside().AppendASCII("away"), elsewhere), "and comes back");
    Require(WaitUntil([&] { return browser.StatusOf("harbor") && browser.StatusOf("harbor")->error.empty(); }), "read again");
    // Another folder takes the target's place, as a tool that writes a folder anew does; an edit in that one is seen too.
    const base::FilePath next = browser.Outside().AppendASCII("next");
    Write(next.AppendASCII("harbor").AppendASCII("crescent.toml"), Harbor("#5F7894"));
    Require(base::Move(elsewhere, browser.Outside().AppendASCII("before")) && base::Move(next, elsewhere), "another folder in the target's place");
    Require(WaitUntil([] { return Primary("harbor") == kFirst; }), "the folder that took the target's place is read");
    WatchersHeard();
    Settle(base::Seconds(3));  // past the looks a new watch asks for: the edit is the watch's to report
    const int events = ConfigService::ThemeWatchEventsForTesting();
    Write(elsewhere.AppendASCII("harbor").AppendASCII("crescent.toml"), Harbor("#A03050"));
    Require(WaitUntil([] { return Primary("harbor") == kSecond; }), "and watched");
    Require(ConfigService::ThemeWatchEventsForTesting() > events, "by a watcher, not by a look made for another reason");
  }
  {
    // A theme folder, and a theme's file, that are links.
    Browser browser;
    const base::FilePath folder = browser.Outside().AppendASCII("harbor");
    const base::FilePath file = browser.Outside().AppendASCII("tide.toml");
    Write(folder.AppendASCII("crescent.toml"), Harbor("#5F7894"));
    Write(file, "name = \"Tide\"\nbase = \"lumen\"\n");
    const bool may_link = crescent::SymbolicLinksAllowedForTesting("an edit of a theme's linked crescent.toml is seen");
    base::CreateDirectory(browser.Themes());
    if (may_link) base::CreateDirectory(browser.Theme("tide"));
    Require(crescent::MakeFolderLinkForTesting(folder, browser.Theme("harbor")) && (!may_link || crescent::MakeSymbolicLinkForTesting(file, browser.ThemeFile("tide"))), "links");
    browser.Start();
    Write(folder.AppendASCII("crescent.toml"), Harbor("#A03050"));
    Require(WaitUntil([] { return Primary("harbor") == kSecond; }), "an edit of a linked theme folder's target");
    if (may_link) {
      Write(file, "name = \"Ebb\"\nbase = \"lumen\"\n");
      Require(WaitUntil([] { return crescent::FindUserTheme("tide") && crescent::FindUserTheme("tide")->data.name == u"Ebb"; }), "an edit of a linked file's target");
    }
    // A link made while running is followed from then on.
    const base::FilePath later = browser.Outside().AppendASCII("later");
    Write(later.AppendASCII("crescent.toml"), "name = \"Later\"\nbase = \"lumen\"\n");
    Require(crescent::MakeFolderLinkForTesting(later, browser.Theme("later")), "a new link");
    Require(WaitUntil([] { return crescent::FindUserTheme("later") != nullptr; }), "listed");
    Settle(base::Milliseconds(1400));
    Write(later.AppendASCII("crescent.toml"), "name = \"Much Later\"\nbase = \"lumen\"\n");
    Require(WaitUntil([] { return crescent::FindUserTheme("later") && crescent::FindUserTheme("later")->data.name == u"Much Later"; }), "and its target watched");
  }
}

void NoOmarchy() {
  Browser browser;
  Write(browser.ThemeFile("harbor"), Harbor("#5F7894"));
  browser.Start();
  Require(!crescent::FindUserTheme(config::kOmarchyThemeId) && Cards().find("Omarchy") == std::string::npos, "not offered where Omarchy's folder is not");
  for (const auto& swatch : crescent::ThemeSwatches()) Require(swatch.theme.id != config::kOmarchyThemeId, "nor in the Space editor");
  Require(Read(browser.Status()).find("omarchy") == std::string::npos, "nor in config-status.json");
  Require(!base::PathExists(browser.Omarchy()), "and nothing is made there");
}

void FollowOmarchy() {
  Browser browser;
  Write(browser.ThemeFile("aardvark"), "name = \"Aardvark\"\nbase = \"lumen\"\n");
  Write(browser.ThemeFile("omarchy"), "name = \"Mine\"\nbase = \"lumen\"\n");
  browser.Swap(Colors("#7aa2f7"));
  browser.Start();
  const crescent::UserTheme* follow = crescent::FindUserTheme(config::kOmarchyThemeId);
  Require(follow && follow->rules == Theme::kPalette && follow->data.name == u"Follow Omarchy" && Accent() == PrismRGB(0x7A, 0xA2, 0xF7), "offered, in its colours");
  Require(follow && crescent::FindPreset(follow->Ref(), "red") && crescent::FindPreset(follow->Ref(), "green") &&
              crescent::DefaultThemePreset(follow->Ref()).id == "blue",
          "the hues are its shades");
  Require(Cards().find("Meridian|Follow Omarchy|Aardvark (yours)|Custom") != std::string::npos, "after the built-ins, with no tag: " + Cards());
  Require(browser.StatusOf("omarchy") && browser.StatusOf("omarchy")->followed && browser.StatusOf("omarchy")->error.empty(), "its status");
  Require(Read(browser.Status()).find("{\"id\": \"omarchy\", \"source\": \"omarchy\", \"ok\": true") != std::string::npos, "in config-status.json");
  Require(Read(browser.Status()).find("that name belongs to Follow Omarchy") != std::string::npos, "a folder of that name is skipped");

  TestingPrefServiceSimple prefs;
  Register(&prefs);
  Require(crescent::ChooseProfileTheme(&prefs, follow->Ref()), "chosen");
  // The accent's dot is "Omarchy's accent", not the hue that is it today; another dot is that hue.
  Require(crescent::ChooseProfileShade(&prefs, "red") && crescent::ReadThemeSettings(&prefs).preset == "red", "a hue of one's own");
  Require(crescent::ChooseProfileShade(&prefs, "blue") && crescent::ReadThemeSettings(&prefs).preset.empty(), "the accent's dot stores none");
  const ThemeSettings chosen = crescent::ReadThemeSettings(&prefs);
  std::string dots;
  for (const auto& dot : crescent::ProfileShadeDots(chosen)) dots += base::UTF16ToUTF8(dot.name) + "|";
  Require(dots.find("Blue (accent)|") != std::string::npos && dots.find("(accent)") == dots.rfind("(accent)"), "the accent's dot is named so: " + dots);
  const uint32_t seed = crescent::RegisterThemeSeed(chosen);
  const uint32_t frame = crescent::ResolveTheme(chosen, true).frame;

  // A switch of Omarchy's theme.
  browser.changes = 0;
  const base::TimeTicks switched = base::TimeTicks::Now();
  browser.Swap(Colors("#ff9e64", "#2d2a2e"));
  Shows(browser.service, [] { return Accent() == PrismRGB(0xFF, 0x9E, 0x64); }, "the colours follow the swap");
  const base::TimeDelta swap_took = base::TimeTicks::Now() - switched;
  Require(swap_took < base::Seconds(5), "a swap shows within a few seconds: " + std::to_string(swap_took.InMilliseconds()) + " ms");
  Quiet();
  Require(browser.changes == 1 && browser.changed == std::vector<std::string>{"omarchy"}, "told once");
  Require(crescent::ResolveTheme(crescent::ReadThemeSettings(&prefs), true).frame != frame, "the window's colours");
  const ThemeSettings followed = crescent::ReadThemeSettings(&prefs);
  Require(crescent::ThemePresetInEffect(followed.theme, followed.preset).primary == PrismRGB(0xFF, 0x9E, 0x64), "and its new accent");
  const uint32_t next_seed = crescent::RegisterThemeSeed(crescent::ReadThemeSettings(&prefs));
  Require(next_seed != seed && crescent::ThemeSettingsForSeed(next_seed).has_value(), "Chromium's own surfaces get a new seed");

  // Half way through a swap nothing is read: the old theme is gone and the new one not yet there.
  bool complained = false;
  auto watching = browser.service->Subscribe(base::BindLambdaForTesting([&] {
    const config::ThemeStatus* status = browser.StatusOf("omarchy");
    complained = complained || !status || !status->error.empty();
  }));
  Require(base::DeletePathRecursively(browser.Current().AppendASCII("theme")), "the old theme goes");
  Settle(base::Milliseconds(800));
  Require(Accent() == PrismRGB(0xFF, 0x9E, 0x64) && !complained, "the swap is waited for");
  browser.Swap(Colors("#9ece6a"));
  Require(WaitUntil([] { return Accent() == PrismRGB(0x9E, 0xCE, 0x6A); }) && !complained, "and then read");
  watching = {};

  // A colors.toml that cannot be drawn.
  browser.changes = 0;
  browser.Swap("background = \"nonsense\"\n");
  Require(WaitUntil([&] { return browser.StatusOf("omarchy") && browser.StatusOf("omarchy")->kept; }), "a broken colors.toml is reported");
  Require(Accent() == PrismRGB(0x9E, 0xCE, 0x6A) && browser.changes == 0, "the last good colours stay");
  Require(browser.KeptLine("omarchy").starts_with("Follow Omarchy couldn't be loaded: its colors.toml "), "the line: " + browser.KeptLine("omarchy"));
  Require(WaitUntil([&] { return Read(browser.Status()).find("\"id\": \"omarchy\", \"source\": \"omarchy\", \"ok\": false") != std::string::npos; }), "and in the file");
  Require(browser.service->status_line().text.find("The Follow Omarchy theme could not be read: ") != std::string::npos,
          "and on the config folder's line: " + browser.service->status_line().text);

  // A colors.toml that stays missing is an error after the wait.
  Require(base::DeletePathRecursively(browser.Current().AppendASCII("theme")), "no theme at all");
  Require(WaitUntil([&] { return browser.StatusOf("omarchy") && browser.StatusOf("omarchy")->error == "its colors.toml is missing"; }), "missing is reported");
  Require(Accent() == PrismRGB(0x9E, 0xCE, 0x6A), "the colours stay");
  browser.Swap(Colors("#bb9af7"));
  Require(WaitUntil([] { return Accent() == PrismRGB(0xBB, 0x9A, 0xF7); }) && browser.KeptLine().empty(), "fixed");

  // Save as Theme keeps the colours of that moment.
  const ThemeSettings now = crescent::ReadThemeSettings(&prefs);
  const std::string offered = crescent::SuggestedThemeName(now);
  Require(offered.starts_with("Omarchy "), "the name offered does not say it follows: " + offered);
  crescent::ConfigThemeResult saved;
  base::RunLoop loop;
  browser.service->SaveTheme(crescent::MakeSavedTheme(now, browser.service->themes(), offered), base::BindLambdaForTesting([&](crescent::ConfigThemeResult answer) {
    saved = std::move(answer);
    loop.Quit();
  }));
  loop.Run();
  Require(saved.ok && crescent::FindUserTheme(saved.id), "saved: " + saved.message);
  const uint32_t kept_accent = crescent::FindUserTheme(saved.id) ? crescent::FindUserTheme(saved.id)->data.palette->accent : 0;
  Require(kept_accent != 0, "a palette theme");
  browser.Swap(Colors("#7dcfff"));
  Require(WaitUntil([] { return Accent() == PrismRGB(0x7D, 0xCF, 0xFF); }), "Omarchy goes on");
  Require(crescent::FindUserTheme(saved.id) && crescent::FindUserTheme(saved.id)->data.palette->accent == kept_accent, "the saved copy does not");

  // The folder goes: the theme is missing and nothing stored is touched. It comes back: so does the theme.
  const std::string stored = Stored(prefs);
  Require(base::DeletePathRecursively(browser.Omarchy()), "Omarchy goes");
  Require(WaitUntil([] { return !crescent::FindUserTheme(config::kOmarchyThemeId); }), "no longer offered");
  const ThemeSettings missing = crescent::ReadThemeSettings(&prefs);
  Require(crescent::ThemeMissing(missing.theme) && crescent::ThemeName(missing.theme) == u"Follow Omarchy", "and missing under its name");
  Require(!browser.StatusOf("omarchy") && browser.KeptLine().empty(), "with no error");
  crescent::WriteThemeSettings(&prefs, missing);
  Require(Stored(prefs) == stored, "the stored choice stays byte for byte");
  Settle(base::Milliseconds(1400));
  browser.Swap(Colors("#e0af68"));
  Require(WaitUntil([] { return Accent() == PrismRGB(0xE0, 0xAF, 0x68); }), "back with the folder");
  Require(!crescent::ThemeMissing(crescent::ReadThemeSettings(&prefs).theme), "and shown again");
}

// The browser tells hooks what the front window shows after painting it again: what ChosenThemeForHooks gives (theme_apply.cc, ThemeShownForHooks), which no
// theme file changes.
void HookStaysQuiet() {
#if BUILDFLAG(IS_POSIX)
  Browser browser;
  Write(browser.ThemeFile("harbor"), Harbor("#5F7894"));
  const base::FilePath ran = browser.root.AppendASCII("ran");
  const base::FilePath hook = browser.Config().AppendASCII("hooks").AppendASCII("theme-changed");
  Write(hook, "#!/bin/sh\necho \"$1 $2\" >> '" + ran.value() + "'\n");
  base::SetPosixFilePermissions(hook.DirName(), 0755);
  base::SetPosixFilePermissions(browser.Config(), 0755);
  base::SetPosixFilePermissions(hook, 0755);
  browser.Start();
  crescent::HookEvents events;
  crescent::HookRunnerOptions options;
  options.debounce = base::Milliseconds(50);
  events.Attach(browser.service, options);

  TestingPrefServiceSimple prefs;
  Register(&prefs);
  Require(crescent::ChooseProfileTheme(&prefs, crescent::FindUserTheme("harbor")->Ref()), "chosen");
  base::ListValue spaces;
  spaces.Append(Space("own", crescent::ReadThemeSettings(&prefs)));
  base::DictValue registry;
  registry.Set("spaces", std::move(spaces));
  prefs.SetDict(crescent::kWorkspaceRegistryPref, std::move(registry));
  auto told = [&](const std::string& space) {
    std::string theme, mode;
    crescent::ChosenThemeForHooks(&prefs, space, &theme, &mode);
    return theme + " " + mode;
  };
  auto look = [&] {
    config::HookFrontState state{"p", "Person", "s", "Space", std::string(), std::string()};
    crescent::ChosenThemeForHooks(&prefs, std::string(), &state.theme, &state.colour_mode);
    events.Front(config::HookProfile::kRegular, state, false);
  };
  Require(told("") == "harbor spectrum" && told("own") == "harbor spectrum", "what the hook is told: " + told(""));
  look();
  std::string heard;
  auto themes = crescent::SubscribeUserThemes(base::BindLambdaForTesting([&] {
    if (told("") != "harbor spectrum" || told("own") != "harbor spectrum") heard = told("") + ", " + told("own");
    look();
  }));
  Write(browser.ThemeFile("harbor"), Harbor("#A03050", "grain = 5\nglow = 6\nscheme = \"light\"\ntexture = \"dots\"\n"));
  Shows(browser.service, [] { return Primary("harbor") == kSecond; }, "edited");
  base::DeletePathRecursively(browser.Theme("harbor"));
  Shows(browser.service, [] { return !crescent::FindUserTheme("harbor"); }, "removed");
  Write(browser.ThemeFile("harbor"), Harbor("#5F7894"));
  Shows(browser.service, [] { return Primary("harbor") == kFirst; }, "back");
  Settle(base::Milliseconds(1000));
  Require(heard.empty(), "a file edit changes nothing the hook is told: " + heard);
  Require(!base::PathExists(ran), "no hook ran for the files: " + Read(ran));
  crescent::ChooseProfileTheme(&prefs, ThemeRef(Theme::kLumen));
  look();
  if (!WaitUntil([&] { return Read(ran) == "lumen spectrum\n"; })) {
    browser.service->ReloadAll();
    Quiet();
    crescent::ChooseProfileTheme(&prefs, ThemeRef(Theme::kEclipse));
    look();
    const bool after = WaitUntil([&] { return Read(ran).find("eclipse") != std::string::npos; });
    Require(false, std::string("a choice runs it") + (after ? ": the watcher missed the hook (it runs after ReloadAll)" : ": it does not run after ReloadAll either"));
  }
  events.Detach(browser.service);
#else
  std::cout << "SKIPPED (no hooks on Windows): editing a theme runs no theme-changed hook\n";
#endif
}

// A theme file wins unless the person changed the value: grain, glow, light or dark and texture, for a Profile and for a Space's own look.
std::string Four(int grain, int glow, const std::string& scheme, const std::string& texture) {
  return "grain = " + std::to_string(grain) + "\nglow = " + std::to_string(glow) + "\nscheme = \"" + scheme + "\"\ntexture = \"" + texture + "\"\n";
}

void FileWins() {
  Browser browser;
  Write(browser.ThemeFile("harbor"), Harbor("#5F7894", Four(10, 15, "light", "dots")));
  browser.Start();
  const ThemeRef harbor = crescent::FindUserTheme("harbor")->Ref();

  TestingPrefServiceSimple follows, changed;
  Register(&follows);
  Register(&changed);
  Require(crescent::ChooseProfileTheme(&follows, harbor) && crescent::ChooseProfileTheme(&changed, harbor), "chosen");
  ThemeSettings own = crescent::ReadThemeSettings(&changed);
  own.SetGrain(70);
  own.SetGlow(80);
  own.SetScheme(crescent::ThemeScheme::kDark);
  own.SetTexture(crescent::SidebarTexture::kRipples);
  Require(crescent::WriteThemeSettings(&changed, own), "each of the four set");
  base::ListValue spaces;
  spaces.Append(Space("plain", crescent::ReadThemeSettings(&follows)));
  spaces.Append(Space("own", own));
  base::DictValue registry;
  registry.Set("spaces", std::move(spaces));
  follows.SetDict(crescent::kWorkspaceRegistryPref, std::move(registry));
  const std::string stored = Stored(follows) + Json(follows.GetDict(crescent::kWorkspaceRegistryPref));
  for (const char* key : {"grain", "glow", "scheme", "texture"})
    Require(stored.find(std::string("\"") + key + "\":") == stored.rfind(std::string("\"") + key + "\":"),
            std::string(key) + " is stored for the Space that set it only: " + stored);

  struct Shown {
    ThemeSettings profile, plain, kept_profile, kept_space;
  };
  auto read = [&] {
    return Shown{crescent::ReadThemeSettings(&follows), crescent::SavedSpaceThemeSettings(&follows, "plain"), crescent::ReadThemeSettings(&changed),
                 crescent::SavedSpaceThemeSettings(&follows, "own")};
  };
  auto paint = [](const ThemeSettings& look) { return crescent::ResolveTheme(look, /*system_dark=*/true); };
  auto step = [&](const std::string& what, const std::string& file, auto value, auto expected, auto kept) {
    const Shown before = read();
    const auto old_profile = paint(before.profile), old_plain = paint(before.plain), old_kept = paint(before.kept_profile), old_space = paint(before.kept_space);
    const uint32_t old_seed = crescent::RegisterThemeSeed(before.profile);
    Write(browser.ThemeFile("harbor"), Harbor("#5F7894", file));
    Shows(browser.service, [&] { return value(crescent::ReadThemeSettings(&follows)) == expected; }, what + " is read");
    Require(browser.changed == std::vector<std::string>{"harbor"}, what + ": the repaint is told which theme");
    const Shown now = read();
    Require(value(now.profile) == expected && !(paint(now.profile) == old_profile), what + " repaints a Profile that did not change it");
    Require(value(now.plain) == expected && !(paint(now.plain) == old_plain), what + " repaints a Space's look that did not change it");
    Require(value(now.kept_profile) == kept && paint(now.kept_profile) == old_kept, what + " leaves a Profile that changed it");
    Require(value(now.kept_space) == kept && paint(now.kept_space) == old_space, what + " leaves a Space's look that changed it");
    // Chromium's own surfaces are painted again for what decides their colours (grain and glow do not).
    const bool colours = what != "grain" && what != "glow";
    Require((crescent::RegisterThemeSeed(now.profile) != old_seed) == colours, what + ": the seed");
  };
  step("grain", Four(40, 15, "light", "dots"), [](const ThemeSettings& s) { return s.grain(); }, 40, 70);
  step("glow", Four(40, 45, "light", "dots"), [](const ThemeSettings& s) { return s.glow(); }, 45, 80);
  step("light or dark", Four(40, 45, "auto", "dots"), [](const ThemeSettings& s) { return s.scheme(); }, crescent::ThemeScheme::kAuto, crescent::ThemeScheme::kDark);
  step("texture", Four(40, 45, "auto", "smooth"), [](const ThemeSettings& s) { return s.texture(); }, crescent::SidebarTexture::kSmooth,
       crescent::SidebarTexture::kRipples);

  // Set back to the theme's own, a value follows the file again; what else is stored stays.
  base::DictValue options = changed.GetDict(crescent::kThemeOptionsPref).Clone();
  options.FindDict("harbor")->Set("later", 1);
  changed.SetDict(crescent::kThemeOptionsPref, std::move(options));
  ThemeSettings back = crescent::ReadThemeSettings(&changed);
  back.SetGrain(40);
  Require(crescent::WriteThemeSettings(&changed, back), "grain set to the theme's own");
  const base::DictValue* kept = changed.GetDict(crescent::kThemeOptionsPref).FindDict("harbor");
  Require(kept && !kept->Find("grain") && kept->FindInt("glow") == 80 && kept->FindInt("later") == 1, "only its key goes: " + Stored(changed));
  Write(browser.ThemeFile("harbor"), Harbor("#5F7894", Four(50, 45, "auto", "smooth")));
  Shows(browser.service, [&] { return crescent::ReadThemeSettings(&changed).grain() == 50; }, "and it follows the file again");
}

// "Theme's own" in the pickers means the theme's file: choosing it stores no texture, also where the file names one. "None" is then a choice of its own.
void ThemeOwnTexture() {
  Browser browser;
  Write(browser.ThemeFile("harbor"), Harbor("#5F7894", "texture = \"dots\"\n"));
  browser.Start();
  TestingPrefServiceSimple prefs;
  Register(&prefs);
  Require(crescent::ChooseProfileTheme(&prefs, crescent::FindUserTheme("harbor")->Ref()), "chosen");
  auto now = [&] { return crescent::ReadThemeSettings(&prefs); };
  auto stored = [&] {
    const base::DictValue* options = prefs.GetDict(crescent::kThemeOptionsPref).FindDict("harbor");
    const std::string* word = options ? options->FindString("texture") : nullptr;
    return word ? *word : std::string("-");
  };
  auto drawn = [&] { return crescent::ResolveTheme(now(), /*system_dark=*/true).texture; };
  auto items = [&] {
    std::string all;
    for (const std::u16string& item : crescent::ProfileTextureNames(now())) all += base::UTF16ToUTF8(item) + "|";
    return all;
  };
  using crescent::SidebarTexture;
  Require(items() == "Theme's own (Dots)|None|Smooth|Facets|Dots|Ripples|", "the choices: " + items());
  Require(crescent::TextureChoiceIndex(now()) == 0 && stored() == "-" && drawn() == SidebarTexture::kDots, "nothing set is Theme's own, and draws dots");

  Require(crescent::ChooseProfileTexture(&prefs, 1) && stored() == "theme" && drawn() == SidebarTexture::kTheme, "None is an override: " + stored());
  Require(crescent::TextureChoiceIndex(now()) == 1, "and is the selected one");
  Require(crescent::ChooseProfileTexture(&prefs, 0) && stored() == "-" && drawn() == SidebarTexture::kDots, "Theme's own leaves no key: " + stored());
  Require(crescent::ChooseProfileTexture(&prefs, 2) && stored() == "smooth", "another texture is an override");
  Require(crescent::ChooseProfileTexture(&prefs, 4) && stored() == "-" && crescent::TextureChoiceIndex(now()) == 0, "the file's own, picked by name, stores none");

  // A value stored equal to the file's (an older build's) is what is selected until Theme's own is chosen.
  base::DictValue options = prefs.GetDict(crescent::kThemeOptionsPref).Clone();
  options.FindDict("harbor")->Set("texture", "dots");
  prefs.SetDict(crescent::kThemeOptionsPref, std::move(options));
  Require(crescent::TextureChoiceIndex(now()) == 4, "what is stored is selected: " + std::to_string(crescent::TextureChoiceIndex(now())));
  Require(crescent::ChooseProfileTexture(&prefs, 0) && stored() == "-", "and Theme's own removes it");

  // A Space's look alike (what the editor's tiles do).
  ThemeSettings look = now();
  look.space_look = true;
  const base::DictValue none = crescent::SpaceLookDict(crescent::WithTexture(look, SidebarTexture::kTheme));
  Require(none.FindString("texture") && *none.FindString("texture") == "theme", "a Space's None is stored: " + Json(none));
  base::DictValue space;
  space.Set("look", none.Clone());
  const auto read = crescent::SpaceLookSettings(space, crescent::AppearanceMode::kSpectrum);
  Require(read && read->texture() == SidebarTexture::kTheme, "and drawn so");
  const ThemeSettings own = crescent::WithTexture(*read, std::nullopt);
  Require(!crescent::SpaceLookDict(own, &none).Find("texture") && own.texture() == SidebarTexture::kDots, "its Theme's own leaves no key");

  // Following, it goes on with the file; None stays.
  Write(browser.ThemeFile("harbor"), Harbor("#5F7894", "texture = \"ripples\"\n"));
  Shows(browser.service, [&] { return drawn() == SidebarTexture::kRipples; }, "Theme's own follows the file");
  Require(items().starts_with("Theme's own (Ripples)|None|"), "and says what that is: " + items());
  Require(read && read->texture() == SidebarTexture::kTheme, "None does not");
}

// The browser's own order for a Profile of an earlier version: the config service reads the themes, the Profile's load brings its stored looks up to date
// (patch 0008, MigrateObsoleteProfilePrefs), and the theme's file is then edited in that same run. Nothing of the older form may still stand over the file.
void MigratedThenEdited() {
  for (const int version : {1, 0}) {
    const std::string from = "from version " + std::to_string(version) + ": ";
    Browser browser;
    const std::string as_found = "grain = 20\nglow = 35\nscheme = \"dark\"\n";
    Write(browser.ThemeFile("harbor"), Harbor("#5F7894", as_found));

    TestingPrefServiceSimple prefs;
    crescent::RegisterWorkspacePrefs(prefs.registry());
    // What the earlier version stored for a theme nobody had tuned: all four (with version 0's grain 55 and glow 60), and a key of a later version.
    base::DictValue older;
    older.Set("grain", version ? 20 : 55);
    older.Set("glow", version ? 35 : 60);
    older.Set("scheme", "dark");
    older.Set("texture", "theme");
    base::DictValue look = older.Clone();
    look.Set("theme", "harbor");
    older.Set("zz_keep", 7);
    base::DictValue options;
    options.Set("harbor", std::move(older));
    prefs.SetString(crescent::kThemePref, "harbor");
    prefs.SetDict(crescent::kThemeOptionsPref, std::move(options));
    prefs.SetInteger(crescent::kThemeDefaultsVersionPref, version);
    base::DictValue space;
    const std::string work = base::Uuid::GenerateRandomV4().AsLowercaseString();
    space.Set("id", work);
    space.Set("name", "Work");
    space.Set("look", std::move(look));
    base::ListValue spaces;
    spaces.Append(std::move(space));
    base::DictValue registry;
    registry.Set("version", 1);
    registry.Set("spaces", std::move(spaces));
    prefs.SetDict(crescent::kWorkspaceRegistryPref, std::move(registry));

    browser.Start(base::BindLambdaForTesting([&] { crescent::ClearObsoleteWorkspacePrefs(&prefs); }));
    Require(Stored(prefs) == "harbor {\"harbor\":{\"zz_keep\":7}}", from + "the Profile's options are brought up: " + Stored(prefs));
    const std::string spaces_now = Json(prefs.GetDict(crescent::kWorkspaceRegistryPref));
    Require(spaces_now.find("\"look\":{\"theme\":\"harbor\"}") != std::string::npos, from + "and the Space's look: " + spaces_now);

    auto profile = [&] { return crescent::ReadThemeSettings(&prefs); };
    auto in_space = [&] { return crescent::SavedSpaceThemeSettings(&prefs, work); };
    const uint32_t dark_seed = crescent::RegisterThemeSeed(profile());
    // The live test's own steps: light or dark first, then grain, glow and texture.
    Write(browser.ThemeFile("harbor"), Harbor("#5F7894", "grain = 20\nglow = 35\nscheme = \"light\"\n"));
    Shows(browser.service, [&] { return profile().scheme() == crescent::ThemeScheme::kLight; }, from + "an edit to light is read");
    Require(browser.changed == std::vector<std::string>{"harbor"}, from + "the repaint is told which theme");
    Require(in_space().space_look && in_space().scheme() == crescent::ThemeScheme::kLight, from + "the Space's look follows it");
    Require(!crescent::ResolveTheme(profile(), /*system_dark=*/true).dark && !crescent::ResolveTheme(in_space(), /*system_dark=*/true).dark,
            from + "both are painted light");
    Require(crescent::RegisterThemeSeed(profile()) != dark_seed, from + "and Chromium's own surfaces get a new seed");
    Write(browser.ThemeFile("harbor"), Harbor("#5F7894", Four(100, 100, "light", "dots")));
    Shows(browser.service, [&] { return profile().grain() == 100; }, from + "an edit of the rest is read");
    for (const ThemeSettings& now : {profile(), in_space()}) {
      const std::string who = from + (now.space_look ? "the Space" : "the Profile");
      Require(now.grain() == 100 && now.glow() == 100 && now.texture() == crescent::SidebarTexture::kDots, who + " follows grain, glow and texture");
    }
  }
}

// A save reads the themes again after writing: where they change in between, the answer must not bring the older list back.
void SaveIsNotOvertaken() {
  Browser browser;
  Write(browser.ThemeFile("harbor"), Harbor("#5F7894"));
  crescent::ConfigServiceOptions options;
  options.config_folder = browser.Config();
  options.defaults_folder = crescent::ShippedDefaultsForTesting();
  options.before_replace_for_testing = base::BindLambdaForTesting([&](int phase) {
    if (phase == 4) Write(browser.ThemeFile("harbor"), Harbor("#A03050"));
  });
  auto service = std::make_unique<ConfigService>(std::move(options));
  service->Start();
  Require(WaitUntil([&] { return service->loaded() && Primary("harbor") == kFirst; }), "loaded");
  ThemeSettings look = crescent::DefaultThemeSettings(Theme::kAfterglow);
  look.custom1 = PrismRGB(0xC2, 0x3A, 0x6B);
  bool saved = false;
  base::RunLoop loop;
  service->SaveTheme(crescent::MakeSavedTheme(look, service->themes(), "Evening"), base::BindLambdaForTesting([&](crescent::ConfigThemeResult answer) {
    saved = answer.ok;
    loop.Quit();
  }));
  loop.Run();
  Require(saved && crescent::FindUserTheme("evening"), "saved");
  Quiet();
  Require(Primary("harbor") == kSecond, "the newer theme stays");
  service.reset();
  base::RunLoop().RunUntilIdle();
  crescent::SetUserThemes({});
}

// Omarchy's state folder holds much else: only current/ is watched. Before it has a theme, Follow Omarchy is not offered and nothing is said.
void OmarchyFolderQuiet() {
  Browser browser;
  base::CreateDirectory(browser.Omarchy());
  const int at_start = Reads();
  browser.Start();
  Require(!crescent::FindUserTheme(config::kOmarchyThemeId) && !browser.StatusOf("omarchy") && browser.KeptLine().empty() &&
              browser.service->status_line().text.find("Omarchy") == std::string::npos,
          "with no current theme it is not offered and nothing is wrong: " + browser.service->status_line().text);
  if (!WatchersHeard()) return;
  Quiet();
  Require(Reads() - at_start <= 3, "no loop waits for it: " + std::to_string(Reads() - at_start));
  const int reloads = ConfigService::ReloadsForTesting();
  Settle(base::Milliseconds(2500));
  Require(ConfigService::ReloadsForTesting() == reloads, "nothing is read again while nothing happens");
  for (int i = 0; i < 3; ++i) {
    Write(browser.Omarchy().AppendASCII("clipboard-history.json"), "[" + std::to_string(i) + "]");
    Settle(base::Milliseconds(500));
  }
  Quiet();
  Require(ConfigService::ReloadsForTesting() == reloads,
          "another file in the state folder starts no reload: " + std::to_string(ConfigService::ReloadsForTesting() - reloads));
  browser.Swap(Colors("#7aa2f7"));
  Shows(browser.service, [] { return Accent() == PrismRGB(0x7A, 0xA2, 0xF7); }, "current/ appearing is noticed");
  Settle(base::Milliseconds(1400));
  Require(base::DeletePathRecursively(browser.Current()), "current/ goes");
  Shows(browser.service, [&] { return browser.StatusOf("omarchy") && browser.StatusOf("omarchy")->kept; }, "current/ going is noticed");
  Require(Accent() == PrismRGB(0x7A, 0xA2, 0xF7), "and the colours it had stay");
  Settle(base::Milliseconds(1400));
  browser.Swap(Colors("#ff9e64"));
  Shows(browser.service, [] { return Accent() == PrismRGB(0xFF, 0x9E, 0x64); }, "and its coming back");
}

// macOS now and then holds a new watcher's events back for some 20 seconds. Until a watcher has been heard from, edits are looked for; once it has, they are not.
void HeldBackWatcher() {
#if BUILDFLAG(IS_MAC)
  // True once nothing is read for a while. The wait is long enough to outlast a watcher that is held back for real.
  auto falls_quiet = [] {
    for (int i = 0; i < 16; ++i) {
      const int before = ConfigService::ReloadsForTesting();
      Settle(base::Milliseconds(2500));
      if (ConfigService::ReloadsForTesting() == before) return true;
    }
    return false;
  };
  {
    ConfigService::HoldBackWatchersForTesting(true);
    Browser browser;
    Write(browser.ThemeFile("harbor"), Harbor("#5F7894"));
    browser.Start();
    Write(browser.ThemeFile("harbor"), Harbor("#A03050"));
    Require(WaitUntil([] { return Primary("harbor") == kSecond; }, base::Seconds(5)), "an edit shows although the watcher is not heard from");
    Require(browser.changes == 1, "and is told once: " + std::to_string(browser.changes));
    // An editor that is writing the file in place: half of it is there, and it goes on being written for longer than the looks are apart.
    bool complained = false;
    auto watching = browser.service->Subscribe(base::BindLambdaForTesting([&] {
      const config::ThemeStatus* status = browser.StatusOf("harbor");
      complained = complained || !status || !status->error.empty();
    }));
    Write(browser.ThemeFile("harbor"), "name = \"Harbor\"\n[shades.\n");
    for (int i = 0; i < 32; ++i) {
      Settle(base::Milliseconds(50));
      const base::Time now = base::Time::Now();
      base::TouchFile(browser.ThemeFile("harbor"), now, now);
    }
    Write(browser.ThemeFile("harbor"), Harbor("#5F7894"));
    Require(WaitUntil([] { return Primary("harbor") == kFirst; }, base::Seconds(5)), "the finished save shows");
    Require(!complained, "and no half of it was reported as a theme that couldn't be loaded");
    watching = {};
    Write(browser.ThemeFile("harbor"), Harbor("#A03050"));
    Require(WaitUntil([] { return Primary("harbor") == kSecond; }, base::Seconds(5)), "and the next");
    ConfigService::HoldBackWatchersForTesting(false);
    Write(browser.ThemeFile("harbor"), Harbor("#5F7894"));
    Require(WaitUntil([] { return Primary("harbor") == kFirst; }), "the next edit");
    Require(falls_quiet(), "once the watcher is heard from, nothing more is looked for");
  }
  // The same with no config folder, as for most people: its watcher calls once too.
  {
    Browser browser;
    browser.Start();
    Require(falls_quiet() && !base::PathExists(browser.Config()), "with no config folder nothing is looked for");
  }
#endif
}

void LinksToNowhere() {
  crescent::LinkRetryWaits waits;
  std::string schedule;
  for (int i = 0; i < 9; ++i) schedule += std::to_string(waits.Next().InSeconds()) + " ";
  Require(schedule == "5 10 20 40 80 160 300 300 300 ", "the waits: " + schedule);
  waits.Reset();
  Require(waits.Next() == base::Seconds(5) && waits.Next() == base::Seconds(10), "from the start again after a change");
  Browser browser;
  const base::FilePath away = browser.Outside().AppendASCII("harbor");
  base::CreateDirectory(browser.Themes());
  Require(crescent::MakeFolderLinkForTesting(away, browser.Theme("harbor")), "a theme folder that is not mounted yet");
  crescent::ConfigServiceOptions options;
  options.config_folder = browser.Config();
  options.defaults_folder = crescent::ShippedDefaultsForTesting();
  options.first_link_wait = base::Milliseconds(200);
  auto service = std::make_unique<ConfigService>(std::move(options));
  service->Start();
  Require(WaitUntil([&] { return service->loaded(); }), "loaded");
  // Past the first looks and what the new watches start with.
  WatchersHeard();
  Quiet();
  const int before = ConfigService::ReloadsForTesting();
  Settle(base::Milliseconds(3400));
  const int looked = ConfigService::ReloadsForTesting() - before;
  // The waits are 1.6 seconds and more by now; at every 0.2 there would be sixteen looks.
  Require(looked <= 5, "looked at less and less often: " + std::to_string(looked));
  Write(browser.ThemeFile("reef"), "name = \"Reef\"\nbase = \"lumen\"\n");
  Shows(service.get(), [] { return crescent::FindUserTheme("reef") != nullptr; }, "a change while a link points nowhere");
  const int changed_at = Reads();
  Settle(base::Milliseconds(1600));
  Require(Reads() - changed_at >= 2, "a change makes the waits short again: " + std::to_string(Reads() - changed_at));
  Write(away.AppendASCII("crescent.toml"), Harbor("#5F7894"));
  Require(WaitUntil([] { return Primary("harbor") == kFirst; }, base::Seconds(20)), "and found when it is there");
  service.reset();
  base::RunLoop().RunUntilIdle();
  crescent::SetUserThemes({});
}

void ListsAreBounded() {
  crescent::SetUserThemes({});
  for (int i = 0; i < 200; ++i) {
    std::vector<crescent::UserTheme> themes(1);
    themes[0].id = "edited";
    themes[0].data.name = base::UTF8ToUTF16("Edit " + std::to_string(i));
    crescent::SetUserThemes(std::move(themes));
    if (crescent::KeptUserThemeListsForTesting() > crescent::kKeptUserThemeLists) break;
  }
  Require(crescent::KeptUserThemeListsForTesting() == crescent::kKeptUserThemeLists && crescent::kKeptUserThemeLists < 8,
          "200 edits keep a few lists: " + std::to_string(crescent::KeptUserThemeListsForTesting()));
  Require(crescent::FindUserTheme("edited") && crescent::FindUserTheme("edited")->data.name == u"Edit 199", "the newest is installed");
  crescent::SetUserThemes({});
}

// A theme file that changes drops that theme's card pictures, and those of the themes based on it.
void CardPictures() {
  Browser browser;
  Write(browser.ThemeFile("harbor"), Harbor("#5F7894"));
  Write(browser.ThemeFile("tide"), "name = \"Tide\"\nbase = \"harbor\"\n");
  Write(browser.ThemeFile("reef"), "name = \"Reef\"\nbase = \"lumen\"\n");
  browser.Start();
  crescent::ThemeCardPictures<std::string> pictures;
  std::vector<std::string> drawn;
  auto draw_all = [&] {
    drawn.clear();
    for (const ThemeRef& theme : crescent::ThemesInPickerOrder()) {
      pictures.Get(theme, crescent::AppearanceMode::kSpectrum, true, [&] {
        drawn.push_back(theme.id);
        return theme.id;
      });
    }
  };
  draw_all();
  Require(drawn.size() == 8, "each card is drawn once: " + std::to_string(drawn.size()));
  draw_all();
  Require(drawn.empty(), "and kept");
  Write(browser.ThemeFile("harbor"), Harbor("#A03050"));
  Shows(browser.service, [] { return Primary("harbor") == kSecond; }, "edited");
  pictures.Drop(browser.changed);
  draw_all();
  std::ranges::sort(drawn);
  Require(drawn == std::vector<std::string>({"harbor", "tide"}), "only the theme and what is based on it are drawn again: " + std::to_string(drawn.size()));
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  TestTimeouts::Initialize();
  base::test::TaskEnvironment task_environment;
  ConfigService::SetDefaultsFolderForTesting(crescent::ShippedDefaultsForTesting());

  EditsAndFolders();
  BrokenAndFixed();
  SaveThenWatcher();
  LinkedFolders();
  NoOmarchy();
  FollowOmarchy();
  OmarchyFolderQuiet();
  HeldBackWatcher();
  HookStaysQuiet();
  FileWins();
  ThemeOwnTexture();
  MigratedThenEdited();
  SaveIsNotOvertaken();
  LinksToNowhere();
  ListsAreBounded();
  CardPictures();

  if (failures) {
    std::cerr << failures << " of " << checks << " checks failed\n";
    return 1;
  }
  std::cout << "THEME_LIVE_PASS " << checks << " checks\n";
  return 0;
}
