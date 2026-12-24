// Copyright 2026 Crescent Authors. MIT License.
// The browser's half of shared files (shared_files.h), against Chromium's real preferences, JSON, SQLite and base::FilePath, in temporary folders:
//   * what a Profile asks for: its theme, the themes of its Spaces, light and dark, and the keys of its extensions of this system, the same from a loaded Profile and from the
//     Preferences file of one that is not loaded; a file that is not there says nothing, and one that cannot be read makes themes and keys "not known";
//   * the home folder by HOME and by the account, each once;
//   * the choices saved in Settings, and "not known" when they cannot be read;
//   * what comes out is what LookForBundle asks for, with nothing left unset that can be known;
//   * the hands of a write: a copy in config-backups/ by KeepConfigCopy, and code in the quarantine by CodeTrust, with the shared file's name and nothing in the config folder;
//     without the browser's key, and with files that are not the ones that were looked at, nothing is put aside;
//   * a file made on one computer and opened on another: each item where it belongs.
// Each write, each refusal and a stop after each step are the core's test (native/core/config/test/bundle_disk_test.cc), which runs without Chromium. The dialogs are in
// tools/chromium-bundle-live-smoke.mjs.
#include <pwd.h>
#include <unistd.h>

#include <algorithm>
#include <iostream>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/check.h"
#include "base/command_line.h"
#include "base/environment.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/json/json_reader.h"
#include "base/memory/scoped_refptr.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/app/chrome_command_ids.h"
#include "components/os_crypt/async/browser/test_utils.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/testing_pref_service.h"
#include "crescent/settings_shortcuts.h"
#include "crescent/shared_files.h"
#include "crescent/theme_test_support.h"
#include "crescent/themes.h"
#include "crescent/workspace_registry.h"
#include "native/core/config/bundle.h"
#include "native/core/config/bundle_disk.h"
#include "native/core/config/code_quarantine.h"
#include "native/core/config/mod_manifest.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/base/accelerators/command.h"
#include "ui/events/event_constants.h"
#include "ui/events/keycodes/keyboard_codes.h"

namespace {

namespace config = crescent::config;

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  std::cerr << "FAIL " << what << "\n";
}

void Put(const base::FilePath& path, const std::string& text) {
  CHECK(base::CreateDirectory(path.DirName()));
  CHECK(base::WriteFile(path, text));
}
std::string Read(const base::FilePath& path) {
  std::string text;
  return base::ReadFileToString(path, &text) ? text : std::string();
}

base::FilePath Defaults() { return crescent::ShippedDefaultsForTesting(); }

constexpr char kProfile[] = R"({
  "crescent": {
    "theme": {"id": "harbor"},
    "workspace_registry": {"spaces": [{"id": "a", "look": {"theme": "dock"}}, {"id": "b", "look": {"light_theme": "day", "dark": {"theme": "night"}}}, {"id": "c", "name": "theme"}]}
  },
  "extensions": {"commands": {"PLATFORM:Ctrl+Shift+Y": {"extension": "x", "command_name": "go"}, "other:Ctrl+Shift+U": {"extension": "x"}, "PLATFORM:nonsense": {"extension": "x"}}}
})";
std::string ProfileText() {
  std::string text = kProfile;
  for (size_t at = text.find("PLATFORM"); at != std::string::npos; at = text.find("PLATFORM")) text.replace(at, 8, ui::Command::CommandPlatform());
  return text;
}
std::set<std::string> Set(const std::vector<std::string>& list) { return std::set<std::string>(list.begin(), list.end()); }

void CheckAsks(const crescent::SharedFileFacts& facts, const std::string& what) {
  Check(Set(facts.themes) == std::set<std::string>{"harbor", "dock", "day", "night"}, what + ": the theme of the Profile and of each Space, light and dark");
  Check(facts.keys.size() == 1 && facts.keys.front().key == "Y", what + ": the keys of extensions on this system");
}

void WhatProfilesAskFor() {
  base::ScopedTempDir temp;
  CHECK(temp.CreateUniqueTempDir());
  const base::FilePath file = temp.GetPath().AppendASCII("Preferences");
  crescent::SharedFileFacts none;
  Check(crescent::AddProfileFile(file, none) && none.themes.empty() && none.keys.empty(), "a Profile without a file asks for nothing");
  Put(file, ProfileText());
  crescent::SharedFileFacts closed;
  Check(crescent::AddProfileFile(file, closed), "the file of a Profile that is not loaded is read");
  CheckAsks(closed, "not loaded");

  TestingPrefServiceSimple prefs;
  prefs.registry()->RegisterStringPref(crescent::kThemePref, "prism");
  prefs.registry()->RegisterDictionaryPref(crescent::kWorkspaceRegistryPref);
  prefs.registry()->RegisterDictionaryPref(crescent::kExtensionKeysPref);
  const std::optional<base::DictValue> dict = base::JSONReader::ReadDict(ProfileText(), base::JSON_PARSE_RFC);
  CHECK(dict);
  prefs.SetString(crescent::kThemePref, "harbor");
  prefs.SetDict(crescent::kWorkspaceRegistryPref, dict->FindDictByDottedPath(crescent::kWorkspaceRegistryPref)->Clone());
  prefs.SetDict(crescent::kExtensionKeysPref, dict->FindDictByDottedPath(crescent::kExtensionKeysPref)->Clone());
  crescent::SharedFileFacts open;
  crescent::AddProfile(&prefs, open);
  CheckAsks(open, "loaded");

  // One that cannot be read.
  const base::FilePath broken = temp.GetPath().AppendASCII("Broken");
  Put(broken, "{\"crescent\": ");
  const base::FilePath lost = temp.GetPath().AppendASCII("Lost");
  CHECK(base::CreateSymbolicLink(temp.GetPath().AppendASCII("gone"), lost));
  for (const base::FilePath& bad : {broken, lost, temp.GetPath()}) {
    crescent::SharedFileFacts facts;
    Check(!crescent::AddProfileFile(bad, facts), "a file that cannot be read is not one that is not there");
    facts.profiles_known = true;
    facts.saved_keys.emplace();
    facts.search_keywords.emplace();
    facts.profile_files = {file, bad};
    const config::BundleFacts out = crescent::FactsForSharedFiles(facts, Defaults());
    Check(!out.themes_in_use && !out.keys_in_use, "and then the themes and the keys are not known");
    Check(out.saved_keys && out.search_keywords && out.command_context, "and the rest is");
  }
}

void WhatIsSaved() {
  TestingPrefServiceSimple state;
  state.registry()->RegisterDictionaryPref(crescent::kShortcutOverrides);
  crescent::SharedFileFacts facts;
  crescent::AddLocalState(&state, facts);
  Check(facts.saved_keys && facts.saved_keys->empty(), "nothing saved is known, and empty");
  crescent::SetShortcutOverrideForTesting(&state, IDC_FIND, ui::Accelerator(ui::VKEY_G, ui::EF_CONTROL_DOWN | ui::EF_SHIFT_DOWN), crescent::ShortcutPriority::kBrowser);
  crescent::AddLocalState(&state, facts);
  Check(facts.saved_keys && facts.saved_keys->size() == 1 && facts.saved_keys->front().chord && facts.saved_keys->front().chord->key == "G", "a saved choice is there");
  base::DictValue later;
  later.Set("version", 1000);
  state.SetDict(crescent::kShortcutOverrides, std::move(later));
  crescent::AddLocalState(&state, facts);
  Check(!facts.saved_keys, "choices of a later version are not known, and not none");
  facts.profiles_known = true;
  Check(!crescent::FactsForSharedFiles(facts, Defaults()).keys_in_use, "and then the keys are not known either");
  crescent::AddLocalState(nullptr, facts);
  Check(!facts.saved_keys, "nor without a Local State");
  Check(!crescent::FactsForSharedFiles(crescent::SharedFileFacts(), Defaults()).themes_in_use, "a default says nothing is known");
}

// The home folder by the environment and by the system's list of users: the two differ when a test, or a person, sets HOME.
void WhereHomeIs() {
  const std::unique_ptr<base::Environment> environment = base::Environment::Create();
  const std::optional<std::string> was = environment->GetVar("HOME");
  const auto has = [](const std::vector<std::string>& homes, const std::string& path) { return std::count(homes.begin(), homes.end(), path); };
  environment->SetVar("HOME", "/elsewhere/me");
  const std::vector<std::string> given = crescent::HomeFolders(base::FilePath("/elsewhere/config-home"));
  Check(has(given, "/elsewhere/me") == 1 && has(given, "/elsewhere/config-home") == 1, "HOME, and the one that the config folder goes by");
  environment->SetVar("HOME", "/elsewhere/config-home");
  Check(has(crescent::HomeFolders(base::FilePath("/elsewhere/config-home")), "/elsewhere/config-home") == 1, "each once");
  environment->UnSetVar("HOME");
#if !BUILDFLAG(IS_MAC)
  Check(crescent::HomeFolders(base::FilePath()).empty(), "without HOME the folder for temporary files is not taken for it");
#endif
  const std::optional<std::string> own = crescent::AccountHome(geteuid());
  const passwd* const account = getpwuid(geteuid());
  const std::string home = account && account->pw_dir ? account->pw_dir : "";
  Check(home.starts_with('/') && home != "/" ? own == home : !own, "the account's home needs no HOME: " + home);
  Check(!crescent::AccountHome(0x7ffffffe), "a user that the system does not know has no home that is known");
  crescent::SharedFileFacts facts;
  facts.homes = {"/elsewhere/me"};
  Check(!crescent::FactsForSharedFiles(facts, Defaults()).homes, "HOME alone does not say where the home folder is");
  facts.account_home = "/elsewhere/me";
  Check(crescent::FactsForSharedFiles(facts, Defaults()).homes == std::vector<std::string>{"/elsewhere/me"}, "with the account's it is known, each once");
  facts.account_home = "/elsewhere/account";
  Check(crescent::FactsForSharedFiles(facts, Defaults()).homes == std::vector<std::string>{"/elsewhere/me", "/elsewhere/account"}, "and both when they differ");
  if (was) environment->SetVar("HOME", *was);
}

// One computer.
struct Computer {
  Computer() {
    CHECK(temp.CreateUniqueTempDir());
    root = base::MakeAbsoluteFilePath(temp.GetPath());
    home = root.AppendASCII("home");
    config_folder = home.AppendASCII(".config").AppendASCII("crescent");
    data = root.AppendASCII("data");
    CHECK(base::CreateDirectory(home));
    CHECK(base::CreateDirectory(data));
  }
  config::BundlePlaces Places() const {
    config::BundlePlaces places;
    places.config_folder = config_folder.AsUTF8Unsafe();
    places.home_folder = home.AsUTF8Unsafe();
    places.defaults_folder = Defaults().AsUTF8Unsafe();
    places.data_folder = data.AsUTF8Unsafe();
    places.may_write = true;
    return places;
  }
  config::BundleFacts Facts(bool account_known = true) const {
    crescent::SharedFileFacts facts;
    facts.profiles_known = true;
    facts.saved_keys.emplace();
    facts.search_keywords.emplace();
    facts.homes = {home.AsUTF8Unsafe()};
    if (account_known) facts.account_home = home.AsUTF8Unsafe();
    return crescent::FactsForSharedFiles(std::move(facts), Defaults());
  }

  base::ScopedTempDir temp;
  base::FilePath root, home, config_folder, data;
};

void FromOneToAnother() {
  Computer mine, theirs;
  Put(mine.config_folder.AppendASCII("themes/harbor/crescent.toml"), "name = \"Harbor\"\nbase = \"prism\"\n");
  Put(mine.config_folder.AppendASCII("superboosts/mail.example.com/boost.toml"), "name = \"Wide\"\nenabled = true\nsites = [\"mail.example.com\"]\n");
  Put(mine.config_folder.AppendASCII("superboosts/mail.example.com/style.css"), "body { color: red }\n");
  Put(mine.config_folder.AppendASCII("commands.jsonc"), "{\"commands\": [{\"id\": \"user.standup\", \"title\": \"Standup\", \"url\": \"https://example.com/standup\"}]}\n");
  Put(mine.config_folder.AppendASCII("keybindings.toml"), "[all]\n\"Mod+Shift+U\" = \"user.standup\"\n");
  for (const config::ModSkeletonFile& file : config::ModSkeleton("example.tidy", config::ModKind::kPanel)) {
    Put(mine.config_folder.AppendASCII("mods/example.tidy").AppendASCII(file.path), file.text);
  }
  const config::BundleHere here = config::LookForBundle(mine.Places(), mine.Facts(), std::nullopt);
  Check(here.command_context && here.themes_in_use && here.search_keywords && here.keys_in_use && here.saved_keys && here.boost_sites && here.site_normalizer && !here.homes.empty() &&
            here.shipped_themes.size() == 5,
        "with a browser that knows everything nothing is left unset");
  const config::BundleShareList none = config::ListShareable(config::LookForBundle(mine.Places(), mine.Facts(/*account_known=*/false), std::nullopt));
  Check(!none.rows.empty() && std::ranges::all_of(none.rows, [](const config::BundleShareRow& row) { return !row.left_out.empty(); }), "without the account's home nothing can be shared");
  std::vector<config::BundleName> all;
  for (const config::BundleShareRow& row : config::ListShareable(here).rows) all.push_back(row.name);
  const config::MadeBundle made = config::MakeBundle(here, all);
  Check(made.ok && made.items.size() == 5 && made.left_out.empty(), "a file with everything is made");
  const base::FilePath shared = theirs.root.AppendASCII("work.crescent-bundle");
  Put(shared, made.text);

  Put(theirs.config_folder.AppendASCII("commands.jsonc"), "{\n  // theirs\n}\n");
  config::BundleRead read = config::ReadBundleFile(shared.AsUTF8Unsafe());
  CHECK(read.bundle);
  const std::vector<config::BundleName> look_for = read.bundle->FoldersToRead();
  const config::BundlePlan plan = config::PlanBundle(*std::move(read.bundle), config::LookForBundle(theirs.Places(), theirs.Facts(), look_for));
  std::set<size_t> ticked;
  for (size_t i = 0; i < plan.items().size(); ++i) ticked.insert(i);
  const config::BundleWrites writes = plan.Choose(ticked, config::LookForBundle(theirs.Places(), theirs.Facts(), look_for));
  Check(writes.not_written.empty() && config::BundleWriteCount(writes) == 5 && writes.review.size() == 1, "all of it is to be written");
  const auto write = [&](size_t number, const config::BundleWrites& from, scoped_refptr<const os_crypt_async::Encryptor> key) {
    return config::WriteOfBundle(theirs.Places(), theirs.Facts(), look_for, from, number, crescent::SharedFileHands(theirs.config_folder, theirs.data, "work.crescent-bundle", std::move(key)))
        .problem;
  };
  const scoped_refptr<const os_crypt_async::Encryptor> key = os_crypt_async::GetTestEncryptorForTesting();
  for (size_t i = 0; i < 4; ++i) {
    const std::string problem = write(i, writes, nullptr);
    Check(problem.empty(), "data needs no key of the browser: " + problem);
  }
  Check(Read(theirs.config_folder.AppendASCII("themes/harbor/crescent.toml")) == "name = \"Harbor\"\nbase = \"prism\"\n", "the theme");
  Check(Read(theirs.config_folder.AppendASCII("superboosts/mail.example.com/boost.toml")).find("enabled = false") != std::string::npos, "the SuperBoost, off");
  const std::string commands = Read(theirs.config_folder.AppendASCII("commands.jsonc"));
  Check(commands.find("// theirs") != std::string::npos && commands.find("user.standup") != std::string::npos, "the command beside what was there");
  Check(Read(theirs.config_folder.AppendASCII("keybindings.toml")).find("user.standup") != std::string::npos, "the key");
  base::FileEnumerator copies(theirs.config_folder.AppendASCII("config-backups"), true, base::FileEnumerator::FILES);
  bool kept = false;
  for (base::FilePath copy = copies.Next(); !copy.empty(); copy = copies.Next()) kept = kept || Read(copy) == "{\n  // theirs\n}\n";
  Check(kept, "and a copy of the file as it was is in config-backups/");

  Check(!write(4, writes, nullptr).empty() && config::ListQuarantine(theirs.data.AsUTF8Unsafe()).versions.empty(), "without the browser's key no code is put aside");
  config::BundleWrites others = writes;
  others.review.front().hash = std::string(64, 'a');
  Check(!write(4, others, key).empty() && config::ListQuarantine(theirs.data.AsUTF8Unsafe()).versions.empty(), "nor files that are not the ones that were looked at");
  Check(write(4, writes, key).empty(), "with it the mod is put aside");
  const config::QuarantineListing waiting = config::ListQuarantine(theirs.data.AsUTF8Unsafe());
  Check(waiting.versions.size() == 1 && waiting.versions.front().item == "mod.example.tidy" && waiting.versions.front().origin && waiting.versions.front().origin->from == config::OriginFrom::kBundle &&
            waiting.versions.front().origin->file == "work.crescent-bundle",
        "and says which file it came in");
  Check(!base::PathExists(theirs.config_folder.AppendASCII("mods")), "nothing of it is in the config folder");
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  TestTimeouts::Initialize();
  base::test::TaskEnvironment task_environment;
  WhatProfilesAskFor();
  WhatIsSaved();
  WhereHomeIs();
  FromOneToAnother();
  std::cout << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures == 0 ? 0 : 1;
}
