// Copyright 2026 Crescent Authors. MIT License.
// settings.toml as a layer above every Profile's own preferences, on real PrefServices (the same registration the browser uses), the real
// config service, a real file system and a real watcher. Everything lives in temporary folders; nothing of the person's is read.
//
//   * each key, in words, gives the right preference value in two Profiles at once, even though they hold different values of their own, and a Profile made
//     afterwards gets them too;
//   * taking a key out of the file gives each Profile its own value back, and the Profiles' own stores are never written;
//   * an edit of the file reaches the pref observers of every open Profile by itself;
//   * a change made in Settings to a key the file sets writes exactly that key (comments, other keys and layout kept); to a key it does not set it writes the
//     Profile's own value and creates no file;
//   * a link, a read-only file, a file with a mistake, a missing config folder: the row is set, and Crescent says it can't change it, and doesn't;
//   * a wrong word, a wrong type or an unknown key is ignored on its own, the Profile keeps its value, and it is a warning in the status, the status line and
//     config-status.json;
//   * the shipped default file (passed with --shipped-defaults=<path>) parses and sets nothing;
//   * the same for Peek, Little Crescent and the search options, in words, in two Profiles; the two content-blocking switches are browser-wide: a layer in
//     Local State's command-line slot, and the one-time upgrade that writes the ones the person had changed into settings.toml (backup, marker, comments kept, and a
//     link, a read-only file or a broken one left alone).
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <atomic>
#include <algorithm>
#include <chrono>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "crescent/theme_test_support.h"
#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/no_destructor.h"
#include "base/run_loop.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool/thread_pool_instance.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/pref_service_factory.h"
#include "components/prefs/testing_pref_service.h"
#include "components/prefs/testing_pref_store.h"
#include "base/functional/callback_helpers.h"
#include "crescent/config_link_prefs.h"
#include "crescent/config_service.h"
#include "crescent/content_blocking_prefs.h"
#include "crescent/file_settings.h"
#include "crescent/workspace_prefs.h"

#if BUILDFLAG(IS_POSIX)
#include <sys/stat.h>
#include <unistd.h>

#include "crescent/config_history.h"
#endif

namespace {

using crescent::ConfigService;
using crescent::ConfigServiceOptions;
using crescent::FileSettings;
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

base::FilePath& ShippedDefaults() {  // --shipped-defaults=<path>
  static base::NoDestructor<base::FilePath> path;
  return *path;
}

// The preferences the file covers, with the names the browser stores them under.
constexpr char kMode[] = "crescent.appearance.mode";
constexpr char kFrame[] = "crescent.appearance.page_frame";
constexpr char kColumns[] = "crescent.appearance.favorite_columns";
constexpr char kDim[] = "crescent.appearance.dim_unloaded";
constexpr char kScale[] = "crescent.appearance.tab_scale";
constexpr char kSpacing[] = "crescent.appearance.tab_spacing";
constexpr char kSide[] = "crescent.appearance.sidebar_side";
constexpr char kReveal[] = "crescent.sidebar_edge_reveal";
// A preference of the command-line store, to show that the layer keeps what that store holds.
constexpr char kCommandLine[] = "test.command_line_value";
// Every other Profile setting the file covers, by the browser's own constants.
constexpr char kPeekShift[] = "crescent.peek.shift_click";
constexpr char kPeekPins[] = "crescent.peek.leaving_pins";
constexpr char kPeekNewTabs[] = "crescent.peek.new_tabs";
constexpr char kPeekSize[] = "crescent.peek.size";
constexpr char kPeekDim[] = "crescent.peek.dim";
constexpr char kLittle[] = "crescent.quick_window";
constexpr char kIdle[] = "crescent.quick_window_idle_minutes";
constexpr char kHotkey[] = "crescent.quick_window_hotkey";
constexpr char kRemember[] = "crescent.quick_window_remember_site";
constexpr char kSuggest[] = "search.suggest_enabled";
constexpr char kAiOverviews[] = "crescent.search.hide_ai_overviews";
constexpr char kAiOthers[] = "crescent.search.hide_ai_other_engines";
constexpr char kSafe[] = "crescent.search.safe_search";
constexpr char kPrivate[] = "crescent.search.private_engine";
constexpr const char* kProfileKeys[] = {kMode, kFrame, kColumns, kDim, kScale, kSpacing, kSide, kReveal,
                                        kPeekShift, kPeekPins, kPeekNewTabs, kPeekSize, kPeekDim, kLittle, kIdle, kHotkey, kRemember,
                                        kSuggest, kAiOverviews, kAiOthers, kSafe, kPrivate};
// The two browser-wide ones (Local State).
constexpr char kBlockAds[] = "crescent.content_blocking.ads_and_trackers";
constexpr char kBlockBanners[] = "crescent.content_blocking.cookie_banners";

// One Profile: its own preferences store (what it saved), the command-line store, and the pref service with the file's layer around the latter, built the way
// the browser builds it (chrome_pref_service_factory.cc).
struct Profile {
  Profile() : user(base::MakeRefCounted<TestingPrefStore>()), command_line(base::MakeRefCounted<TestingPrefStore>()) {
    user->SetInitializationCompleted();
    command_line->SetInitializationCompleted();
  }
  void Open() {
    auto registry = base::MakeRefCounted<PrefRegistrySimple>();
    crescent::RegisterWorkspacePrefs(registry.get());
    registry->RegisterStringPref(kCommandLine, "default");
    registry->RegisterBooleanPref(kSuggest, true);  // Chromium's own preference (chrome/browser/prefs/browser_prefs.cc registers it in the browser)
    PrefServiceFactory factory;
    factory.set_user_prefs(user);
    if (managed) factory.set_managed_prefs(managed);
    if (extension) factory.set_extension_prefs(extension);
    if (custodian) factory.set_supervised_user_prefs(custodian);
    layer = FileSettings::Get().WrapCommandLineStore(command_line);
    factory.set_command_line_prefs(layer);
    prefs = factory.Create(registry);
    registrar.Init(prefs.get());
    for (const char* key : kProfileKeys) {
      registrar.Add(key, base::BindRepeating([](Profile* self, std::string key) { self->notified[key]++; }, base::Unretained(this), std::string(key)));
    }
    registrar.Add(kCommandLine, base::BindRepeating([](Profile* self, std::string key) { self->notified[key]++; }, base::Unretained(this), std::string(kCommandLine)));
  }
  // The private window of this Profile: a pref service with a store of its own (empty) that keeps the original's command-line layer, the very object, as
  // PrefService::CreateIncognitoPrefService does (CloneAndSpecialize with no command-line store keeps the original's).
  void OpenIncognitoOf(const Profile& original) {
    auto registry = base::MakeRefCounted<PrefRegistrySimple>();
    crescent::RegisterWorkspacePrefs(registry.get());
    registry->RegisterStringPref(kCommandLine, "default");
    registry->RegisterBooleanPref(kSuggest, true);
    PrefServiceFactory factory;
    factory.set_user_prefs(user);
    factory.set_command_line_prefs(original.layer);
    prefs = factory.Create(registry);
    registrar.Init(prefs.get());
    for (const char* key : kProfileKeys) {
      registrar.Add(key, base::BindRepeating([](Profile* self, std::string key) { self->notified[key]++; }, base::Unretained(this), std::string(key)));
    }
  }
  int Int(const char* key) const { return prefs->GetInteger(key); }
  bool Bool(const char* key) const { return prefs->GetBoolean(key); }
  std::string String(const char* key) const { return prefs->GetString(key); }
  bool Modifiable(const char* key) const { return prefs->FindPreference(key)->IsUserModifiable(); }
  // What the Profile itself saved (None when it never set the key).
  std::string Saved(const char* key) const {
    const base::Value* value = nullptr;
    if (!user->GetValue(key, &value)) return "(none)";
    if (value->is_int()) return std::to_string(value->GetInt());
    if (value->is_bool()) return value->GetBool() ? "true" : "false";
    return value->is_string() ? value->GetString() : "?";
  }
  int Notified(const char* key) const {
    auto it = notified.find(key);
    return it == notified.end() ? 0 : it->second;
  }

  scoped_refptr<TestingPrefStore> user;
  scoped_refptr<TestingPrefStore> command_line;
  // Set before Open() to have policy, an extension or a custodian control a preference.
  scoped_refptr<TestingPrefStore> managed;
  scoped_refptr<TestingPrefStore> extension;
  scoped_refptr<TestingPrefStore> custodian;
  scoped_refptr<PrefStore> layer;
  std::unique_ptr<PrefService> prefs;
  PrefChangeRegistrar registrar;
  std::map<std::string, int> notified;
};

struct World {
  World() { Check(dir.CreateUniqueTempDir(), "temp dir"); }
  base::FilePath Config() const { return dir.GetPath().AppendASCII("home/.config/crescent"); }
  base::FilePath Defaults() const { return dir.GetPath().AppendASCII("app/defaults"); }
  base::FilePath UserData() const { return dir.GetPath().AppendASCII("user-data"); }
  base::FilePath Settings() const { return Config().AppendASCII("settings.toml"); }
  base::FilePath Elsewhere() const { return dir.GetPath().AppendASCII("dotfiles"); }
  ConfigServiceOptions Options(base::TimeDelta debounce = base::Milliseconds(40)) const {
    ConfigServiceOptions options;
    options.config_folder = Config();
    options.defaults_folder = Defaults();
    options.status_file = UserData().AppendASCII("config-status.json");
    options.debounce = debounce;
    return options;
  }
  base::ScopedTempDir dir;
};

// A service attached to the layer, loaded.
struct Attached {
  explicit Attached(ConfigServiceOptions options) : service(std::move(options)) {
    FileSettings::Get().ResetForTesting();
    FileSettings::Get().Attach(&service);
    service.Start();
    Check(WaitUntil([&] { return service.loaded(); }), "the first load arrives");
  }
  ~Attached() { FileSettings::Get().Detach(&service); }
  // The file's values are what the service has loaded (the observer runs with the same batch that makes `loaded`).
  size_t Values() const { return FileSettings::Get().values().size(); }
  // The service has read what is on disk now, and this thread has been told: EnsureFolderExists reads every changed file and answers after what it found is
  // delivered. For a check that nothing changed, which must not pass only because the file had not been read yet.
  void ReadNow() {
    bool done = false;
    service.EnsureFolderExists(base::BindLambdaForTesting([&](bool) { done = true; }));
    Check(WaitUntil([&] { return done; }), "the service reads what is on disk");
  }
  ConfigService service;
};

// What a change in Settings reports: "" when it worked.
std::u16string Change(Attached& a, Profile& profile, const char* key, config::PrefValue value) {
  std::optional<std::u16string> result;
  FileSettings::Get().Change(profile.prefs.get(), key, std::move(value), base::BindLambdaForTesting([&](std::u16string error) { result = std::move(error); }));
  Check(WaitUntil([&] { return result.has_value(); }), "the change answers");
  return result.value_or(u"(no answer)");
}

const char kAllKeys[] =
    "# my settings\n"
    "[appearance]\n"
    "mode = \"mono\"          # dark and plain\n"
    "page_frame = \"edge\"\n"
    "favorite_columns = 6\n"
    "dim_unloaded = true\n"
    "tab_size = \"compact\"\n"
    "tab_spacing = \"roomy\"\n"
    "\n"
    "[sidebar]\n"
    "side = \"right\"\n"
    "edge_reveal = false\n";

// ---- Each key in words, in two Profiles at once ----

void WordsReachEveryProfile() {
  World w;
  Profile a, b;
  // Each Profile has its own, different values (what Settings saved before there was a file).
  a.user->SetValue(kScale, base::Value(0), 0);
  a.user->SetValue(kSide, base::Value(1), 0);
  a.user->SetValue(kMode, base::Value("mono"), 0);
  b.user->SetValue(kScale, base::Value(2), 0);
  b.user->SetValue(kDim, base::Value(true), 0);
  a.command_line->SetValue(kCommandLine, base::Value("from the command line"), 0);
  Attached attached(w.Options());
  a.Open();
  b.Open();
  // Nothing is in the file yet: every Profile is itself.
  Check(a.Int(kScale) == 0 && b.Int(kScale) == 2, "before the file: each Profile's own tab size");
  Check(a.Int(kSide) == 1 && b.Int(kSide) == 0, "before the file: each Profile's own side");
  Check(a.String(kMode) == "mono" && b.String(kMode) == "spectrum", "before the file: each Profile's own mode");
  Check(a.Modifiable(kScale) && b.Modifiable(kScale), "before the file: the rows are the Profile's to change");
  Check(a.String(kCommandLine) == "from the command line" && b.String(kCommandLine) == "default", "the command-line store's values come through the layer");
  Check(!FileSettings::Get().Row(kScale).in_file, "before the file: no row is set in the file");

  Write(w.Settings(), kAllKeys);
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return attached.Values() == 8; }), "all eight keys are read");
  for (Profile* p : {&a, &b}) {
    Check(p->String(kMode) == "mono", "mode = mono in both Profiles");
    Check(p->Int(kFrame) == 2, "page_frame = edge");
    Check(p->Int(kColumns) == 6, "favorite_columns = 6");
    Check(p->Bool(kDim), "dim_unloaded = true");
    Check(p->Int(kScale) == 0, "tab_size = compact is 0");
    Check(p->Int(kSpacing) == 2, "tab_spacing = roomy is 2");
    Check(p->Int(kSide) == 1, "side = right is 1");
    Check(!p->Bool(kReveal), "edge_reveal = false");
    for (const char* key : {kMode, kFrame, kColumns, kDim, kScale, kSpacing, kSide, kReveal}) {
      Check(!p->Modifiable(key), std::string("the file holds ") + key + ": the Profile's own value is not the one in use");
      Check(!p->prefs->FindPreference(key)->IsManaged(), std::string(key) + " is not 'managed' (no policy notice)");
      Check(p->Notified(key) >= 1, std::string(key) + ": the Profile's observers were told");
    }
  }
  // The Profiles' own stores are untouched, and still say what each saved.
  Check(a.Saved(kScale) == "0" && b.Saved(kScale) == "2", "each Profile still has its own tab size saved");
  Check(a.Saved(kSide) == "1" && b.Saved(kSide) == "(none)", "the file wrote nothing into a Profile");
  Check(a.Saved(kFrame) == "(none)" && b.Saved(kFrame) == "(none)", "a key a Profile never set stays unset");
  Check(a.String(kCommandLine) == "from the command line", "the command line's value is still there");
  // The note under a row says whose value it is.
  const FileSettings::RowState row = FileSettings::Get().Row(kScale);
  Check(row.in_file && row.writable && row.note == u"Set in settings.toml for every Profile", "the row says: set in settings.toml for every Profile");

  // A Profile opened after the file was read has the file's values from its first moment.
  Profile later;
  later.user->SetValue(kScale, base::Value(1), 0);
  later.Open();
  Check(later.Int(kScale) == 0 && later.Int(kSide) == 1 && later.String(kMode) == "mono", "a Profile opened later has the file's values at once");
  Check(later.Saved(kScale) == "1", "and its own value is kept");

  // The other words of every choice.
  struct Case { const char* key; const char* section; const char* name; const char* toml; int number; };
  const Case cases[] = {
      {kFrame, "appearance", "page_frame", "\"rounded\"", 0}, {kFrame, "appearance", "page_frame", "\"square\"", 1},
      {kScale, "appearance", "tab_size", "\"default\"", 1},    {kScale, "appearance", "tab_size", "\"large\"", 2},
      {kSpacing, "appearance", "tab_spacing", "\"tight\"", 0}, {kSpacing, "appearance", "tab_spacing", "\"default\"", 1},
      {kSide, "sidebar", "side", "\"left\"", 0},               {kColumns, "appearance", "favorite_columns", "3", 3},
      {kColumns, "appearance", "favorite_columns", "4", 4},    {kColumns, "appearance", "favorite_columns", "5", 5},
  };
  for (const Case& c : cases) {
    Write(w.Settings(), std::string("[") + c.section + "]\n" + c.name + " = " + c.toml + "\n");
    attached.service.ReloadAll();
    Check(WaitUntil([&] { return a.Int(c.key) == c.number && b.Int(c.key) == c.number; }), std::string(c.name) + " = " + c.toml + " reaches both Profiles");
  }
  Write(w.Settings(), "[appearance]\nmode = \"spectrum\"\ndim_unloaded = false\n[sidebar]\nedge_reveal = true\n");
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return a.String(kMode) == "spectrum" && !a.Bool(kDim) && a.Bool(kReveal); }), "spectrum, false, true");
  Check(b.String(kMode) == "spectrum" && !b.Bool(kDim) && b.Bool(kReveal), "…in the other Profile too");
}

// ---- Taking the key out gives each Profile its own value back ----

void RemovingAKeyRestoresEachProfile() {
  World w;
  Profile a, b;
  a.user->SetValue(kScale, base::Value(0), 0);
  b.user->SetValue(kScale, base::Value(2), 0);
  a.user->SetValue(kMode, base::Value("mono"), 0);
  Attached attached(w.Options());
  a.Open();
  b.Open();
  Write(w.Settings(), "[appearance]\ntab_size = \"default\"\nmode = \"spectrum\"\n[sidebar]\nside = \"right\"\n");
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return attached.Values() == 3; }), "three keys");
  Check(a.Int(kScale) == 1 && b.Int(kScale) == 1 && a.String(kMode) == "spectrum", "the file wins in both Profiles");
  const int a_scale_notes = a.Notified(kScale), b_scale_notes = b.Notified(kScale);
  // Remove tab_size: each Profile has its own tab size again, and its observers hear about it.
  Write(w.Settings(), "[appearance]\nmode = \"spectrum\"\n[sidebar]\nside = \"right\"\n");
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return a.Int(kScale) == 0 && b.Int(kScale) == 2; }), "removing the key brings each Profile's own value back (0 and 2)");
  Check(a.Notified(kScale) > a_scale_notes && b.Notified(kScale) > b_scale_notes, "…and the observers of both were told");
  Check(a.Modifiable(kScale) && b.Modifiable(kScale), "…and the row is the Profile's again");
  Check(a.String(kMode) == "spectrum" && a.Int(kSide) == 1, "the other keys still hold");
  // Remove the file altogether.
  base::DeleteFile(w.Settings());
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return attached.Values() == 0; }), "no file, no values");
  Check(a.String(kMode) == "mono" && b.String(kMode) == "spectrum" && a.Int(kSide) == 0 && b.Int(kSide) == 0, "each Profile is itself");
  Check(a.Saved(kScale) == "0" && b.Saved(kScale) == "2" && a.Saved(kMode) == "mono", "no write ever reached a Profile's own store");
  Check(!FileSettings::Get().Row(kSide).in_file, "no row is set in the file");
}

// ---- An edit of the file reaches open windows by itself ----

void EditsAreLive() {
  World w;
  Profile a, b;
  Attached attached(w.Options(base::Milliseconds(30)));
  a.Open();
  b.Open();
  Write(w.Settings(), "[appearance]\ntab_size = \"large\"\n");  // no ReloadAll: the watcher finds it
  Check(WaitUntil([&] { return a.Int(kScale) == 2 && b.Int(kScale) == 2; }), "a new file is seen by the watcher");
  const int notes = a.Notified(kScale);
  Write(w.Settings(), "[appearance]\ntab_size = \"compact\"\n");
  Check(WaitUntil([&] { return a.Int(kScale) == 0 && b.Int(kScale) == 0; }), "an edited value reaches both open Profiles");
  Check(a.Notified(kScale) > notes, "the pref observers of an open window were called");
  // A mistake keeps the last good values; the fix takes effect again.
  Write(w.Settings(), "[appearance\ntab_size = \"large\"\n");
  Check(WaitUntil([&] { return attached.service.status("settings.toml") && attached.service.status("settings.toml")->state == config::FileState::kError; }),
        "a mistake is noticed");
  Check(a.Int(kScale) == 0 && b.Int(kScale) == 0, "…and the last good values stay");
  Write(w.Settings(), "[appearance]\ntab_size = \"large\"\n");
  Check(WaitUntil([&] { return a.Int(kScale) == 2; }), "the fix takes effect");
}

// ---- A change in Settings ----

void SettingsWritesExactlyOneKey() {
  World w;
  Profile a, b;
  a.user->SetValue(kSide, base::Value(0), 0);
  Attached attached(w.Options());
  a.Open();
  b.Open();
  const std::string original =
      "# my own file: keep this comment\n"
      "[appearance]\n"
      "tab_size = \"large\"   # I like them big\n"
      "tab_spacing = \"tight\"\n"
      "\n"
      "# the sidebar\n"
      "[sidebar]\n"
      "edge_reveal = false\n";
  Write(w.Settings(), original);
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return attached.Values() == 3; }), "three keys");

  // A key the file sets: Settings writes that line of the file, in words, and nothing else.
  Check(Change(attached, a, kScale, config::PrefValue::Integer(0)).empty(), "changing a file-set key works");
  Check(Read(w.Settings()) ==
            "# my own file: keep this comment\n"
            "[appearance]\n"
            "tab_size = \"compact\"   # I like them big\n"
            "tab_spacing = \"tight\"\n"
            "\n"
            "# the sidebar\n"
            "[sidebar]\n"
            "edge_reveal = false\n",
        "exactly that one value changed; comments, order and every other byte kept: " + Read(w.Settings()));
  Check(Read(w.Settings().AddExtension(FILE_PATH_LITERAL(".bak"))) == original, "the old file is kept as settings.toml.bak");
  Check(WaitUntil([&] { return a.Int(kScale) == 0 && b.Int(kScale) == 0; }), "the new value reaches both Profiles from the reload (not from the call)");
  Check(a.Saved(kScale) == "(none)" && b.Saved(kScale) == "(none)", "…and the Profiles' own stores were not written");
  // The same for a bool and for another key already in the file.
  Check(Change(attached, b, kReveal, config::PrefValue::Bool(true)).empty(), "a bool");
  Check(WaitUntil([&] { return a.Bool(kReveal) && b.Bool(kReveal); }), "reaches both");
  Check(Read(w.Settings()).find("edge_reveal = true\n") != std::string::npos && Read(w.Settings()).find("tab_spacing = \"tight\"\n") != std::string::npos, "only that key changed");
  // A value that is already there is not a write.
  const std::string before = Read(w.Settings());
  Check(Change(attached, a, kScale, config::PrefValue::Integer(0)).empty() && Read(w.Settings()) == before, "the same value: nothing is written");

  // A key the file does not set: the Profile's own preference, and the file is not touched.
  const std::string file_before = Read(w.Settings());
  Check(Change(attached, a, kSide, config::PrefValue::Integer(1)).empty(), "a key that is not in the file");
  Check(a.Saved(kSide) == "1" && a.Int(kSide) == 1, "…is the Profile's own value");
  Check(b.Int(kSide) == 0 && b.Saved(kSide) == "(none)", "…and only that Profile's");
  Settle(base::Milliseconds(300));
  Check(Read(w.Settings()) == file_before, "…and the file is not changed");
  Check(Change(attached, b, kDim, config::PrefValue::Bool(true)).empty() && b.Bool(kDim) && !a.Bool(kDim), "a bool of one Profile");
  Check(Change(attached, a, kMode, config::PrefValue::String("mono")).empty() && a.String(kMode) == "mono" && b.String(kMode) == "spectrum", "a word of one Profile");
  Check(Read(w.Settings()) == file_before, "…the file still has not changed");
}

void NoFileIsMadeForAProfileSetting() {
  World w;
  Profile a;
  Attached attached(w.Options());
  a.Open();
  Check(Change(attached, a, kScale, config::PrefValue::Integer(2)).empty() && a.Int(kScale) == 2 && a.Saved(kScale) == "2", "Profile's own value written");
  Check(Change(attached, a, kReveal, config::PrefValue::Bool(false)).empty() && !a.Bool(kReveal), "…and a bool");
  Settle(base::Milliseconds(400));
  Check(!base::PathExists(w.Settings()), "no settings.toml was created");
  Check(!base::PathExists(w.Config()) || base::IsDirectoryEmpty(w.Config()), "nothing at all was put in the config folder");
  Check(attached.service.status("settings.toml")->state == config::FileState::kMissing, "the file is still missing");
}

// ---- A file that can't be changed ----

void FilesThatCannotBeChanged() {
  // A key set by the shipped default alone, and no config folder at all.
  {
    World w;
    Write(w.Defaults().AppendASCII("settings.toml"), "[appearance]\ntab_size = \"compact\"\n");
    ConfigServiceOptions options = w.Options();
    options.config_folder = base::FilePath();
    options.folder_error = "no HOME";
    Profile a;
    Attached attached(std::move(options));
    a.Open();
    Check(a.Int(kScale) == 0, "a shipped default that sets a key applies to a Profile");
    const FileSettings::RowState row = FileSettings::Get().Row(kScale);
    Check(row.in_file && !row.writable, "no folder: the row is set and not writable");
    Check(row.note == u"Set in settings.toml, which Crescent can't change: there is no config folder on this computer", "no folder: the note says why");
    Check(!Change(attached, a, kScale, config::PrefValue::Integer(2)).empty() && a.Int(kScale) == 0, "no folder: nothing changes");
  }
#if BUILDFLAG(IS_POSIX)
  {  // a link to a file in a dotfiles folder
    World w;
    Profile a;
    Write(w.Elsewhere().AppendASCII("settings.toml"), "[appearance]\ntab_size = \"large\"\n");
    base::CreateDirectory(w.Config());
    Check(base::CreateSymbolicLink(w.Elsewhere().AppendASCII("settings.toml"), w.Settings()), "make the link");
    Attached attached(w.Options());
    a.Open();
    Check(a.Int(kScale) == 2, "a symlinked file is read");
    const FileSettings::RowState row = FileSettings::Get().Row(kScale);
    Check(row.in_file && !row.writable, "a link: set, and not writable");
    Check(row.note == u"Set in settings.toml, which Crescent can't change: it's a link to another file", "a link: the note says why: " + base::UTF16ToUTF8(row.note));
    const std::string target_before = Read(w.Elsewhere().AppendASCII("settings.toml"));
    const std::u16string error = Change(attached, a, kScale, config::PrefValue::Integer(0));
    Check(!error.empty(), "a link: the change is refused");
    Check(Read(w.Elsewhere().AppendASCII("settings.toml")) == target_before, "a link: its target is untouched");
    Check(base::IsLink(w.Settings()) || base::PathExists(w.Settings()), "a link: the link is still there");
    Check(a.Int(kScale) == 2, "a link: the value in use is the file's");
  }
  {  // a read-only file
    World w;
    Profile a;
    Write(w.Settings(), "[sidebar]\nside = \"right\"\n");
    chmod(w.Settings().value().c_str(), 0444);
    Attached attached(w.Options());
    a.Open();
    const FileSettings::RowState row = FileSettings::Get().Row(kSide);
    Check(row.in_file && !row.writable, "read-only: set, and not writable");
    Check(row.note == u"Set in settings.toml, which Crescent can't change: it's read-only", "read-only: the note says why: " + base::UTF16ToUTF8(row.note));
    const config::FileStatus* status = attached.service.status("settings.toml");
    Check(status && status->read_only, "read-only: it is in the status");
    Check(!Change(attached, a, kSide, config::PrefValue::Integer(0)).empty() && Read(w.Settings()) == "[sidebar]\nside = \"right\"\n", "read-only: nothing is written");
    // and writable again once the permission is back
    chmod(w.Settings().value().c_str(), 0644);
    attached.service.ReloadAll();
    Check(WaitUntil([&] { return FileSettings::Get().Row(kSide).writable; }), "the row is writable again when the file is");
  }
#endif
  {  // a file with a mistake in it now (the last good values stay in use)
    World w;
    Profile a;
    Write(w.Settings(), "[appearance]\ntab_size = \"large\"\n");
    Attached attached(w.Options());
    a.Open();
    Write(w.Settings(), "[appearance]\ntab_size = \n");
    attached.service.ReloadAll();
    Check(WaitUntil([&] { return attached.service.status("settings.toml")->state == config::FileState::kError; }), "a mistake");
    const FileSettings::RowState row = FileSettings::Get().Row(kScale);
    Check(a.Int(kScale) == 2 && row.in_file && !row.writable, "a mistake: the last good value is in use and the row is not writable");
    Check(row.note == u"Set in settings.toml, which Crescent can't change: it has a mistake on line 2", "a mistake: the note says where: " + base::UTF16ToUTF8(row.note));
    Check(!Change(attached, a, kScale, config::PrefValue::Integer(0)).empty() && Read(w.Settings()) == "[appearance]\ntab_size = \n", "a mistake: nothing is written");
  }
}

// ---- Bad values are ignored one by one and reported ----

void BadValuesAreWarnings() {
  World w;
  Profile a, b;
  a.user->SetValue(kScale, base::Value(0), 0);
  b.user->SetValue(kScale, base::Value(2), 0);
  Attached attached(w.Options());
  a.Open();
  b.Open();
  Write(w.Settings(),
        "[appearance]\n"
        "mode = \"mono\"\n"
        "tab_size = \"huge\"\n"
        "favorite_columns = 7\n"
        "dim_unloaded = \"yes\"\n"
        "colour = \"red\"\n"
        "[sidebar]\n"
        "side = \"right\"\n"
        "[elsewhere]\n"
        "x = 1\n");
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return attached.Values() == 2; }), "the two good keys apply");
  Check(a.String(kMode) == "mono" && b.String(kMode) == "mono" && a.Int(kSide) == 1, "mode and side apply");
  Check(a.Int(kScale) == 0 && b.Int(kScale) == 2, "the Profiles keep their own tab size: the word was wrong");
  Check(a.Int(kColumns) == 4 && !a.Bool(kDim), "…and the other wrong ones are the Profile's default");
  Check(a.Modifiable(kScale) && !FileSettings::Get().Row(kScale).in_file, "a rejected key leaves its row the Profile's own");
  const std::vector<std::string> want = {
      "appearance.tab_size can't be \"huge\"; use compact, default or large",
      "appearance.favorite_columns can't be 7; use 3, 4, 5 or 6",
      "appearance.dim_unloaded can't be \"yes\"; use true or false",
      "appearance.colour isn't a Crescent setting",
      "elsewhere isn't a Crescent setting",
  };
  const config::FileStatus* status = attached.service.status("settings.toml");
  Check(status && status->warnings == want, "the status lists each warning");
  Check(status && status->state == config::FileState::kOk, "…and the file itself is fine");
  Check(FileSettings::Get().warnings() == want, "FileSettings has them too");
  const config::StatusLine line = attached.service.status_line();
  Check(line.kind == config::StatusLine::Kind::kWarning &&
            line.text == "settings.toml: appearance.tab_size can't be \"huge\"; use compact, default or large (and 4 more)",
        "the Settings status line shows the first one: " + line.text);
  // config-status.json
  Check(WaitUntil([&] { return Read(w.UserData().AppendASCII("config-status.json")).find("\"warnings\": [\"appearance.tab_size") != std::string::npos; }),
        "config-status.json has the warnings");
  std::optional<base::Value> json = base::JSONReader::Read(Read(w.UserData().AppendASCII("config-status.json")), base::JSON_PARSE_RFC);
  Check(json && json->is_dict(), "config-status.json is JSON");
  if (json && json->is_dict()) {
    const base::ListValue* files = json->GetDict().FindList("files");
    // By name: where a file stands in the list changes as files are added.
    const auto named = [files](const std::string& wanted) -> const base::DictValue* {
      if (!files || files->size() != config::kKnownFileCount) return nullptr;
      for (const base::Value& item : *files) {
        const base::DictValue* file = item.GetIfDict();
        const std::string* name = file ? file->FindString("name") : nullptr;
        if (name && *name == wanted) return file;
      }
      return nullptr;
    };
    const base::DictValue* settings = named("settings.toml");
    const base::ListValue* warnings = settings ? settings->FindList("warnings") : nullptr;
    Check(warnings && warnings->size() == 5 && (*warnings)[0].is_string() && (*warnings)[0].GetString() == want[0], "the file's warnings list, in the document");
    const base::DictValue* links = named("links.toml");
    const base::ListValue* none = links ? links->FindList("warnings") : nullptr;
    Check(none && none->empty(), "a file with no warnings has an empty list");
  }
  // Fixing the file clears them.
  Write(w.Settings(), "[appearance]\ntab_size = \"large\"\n");
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return attached.service.status("settings.toml")->warnings.empty(); }), "a fixed file has no warnings");
  Check(attached.service.status_line().kind == config::StatusLine::Kind::kAllLoaded, "…and the status line is back to loaded");
}

// ---- The shipped default file ----

void ShippedDefaultSetsNothing() {
  if (ShippedDefaults().empty()) {
    fprintf(stderr, "(skipped: no --shipped-defaults=<path>)\n");
    return;
  }
  World w;
  Check(base::CreateDirectory(w.Defaults()) && base::CopyFile(ShippedDefaults(), w.Defaults().AppendASCII("settings.toml")), "copy the shipped default");
  Profile a, b;
  b.user->SetValue(kScale, base::Value(2), 0);
  Attached attached(w.Options());
  a.Open();
  b.Open();
  const config::FileStatus* status = attached.service.status("settings.toml");
  Check(status && status->state == config::FileState::kMissing && status->defaults_error.empty() && status->warnings.empty(), "the shipped default parses and has no warnings");
  Check(attached.Values() == 0, "it sets nothing");
  Check(a.Int(kScale) == 1 && b.Int(kScale) == 2 && a.Int(kColumns) == 4 && a.String(kMode) == "spectrum", "every Profile is exactly as without a file");
  Check(attached.service.status_line().text == "No config files yet", "and Settings still says there are no config files yet");
  // A user file that sets one key on top of it.
  Write(w.Settings(), "[appearance]\ntab_size = \"compact\"\n");
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return a.Int(kScale) == 0 && b.Int(kScale) == 0; }), "the user's file on top of it applies");
  Check(attached.Values() == 1, "one key");
}

// ---- Layer details ----

void LayerDetails() {
  World w;
  Profile a;
  Attached attached(w.Options());
  a.Open();
  // The command-line store's own changes still reach the observers through the layer.
  const int notes = a.Notified(kCommandLine);
  a.command_line->SetValue(kCommandLine, base::Value("changed"), 0);
  Check(a.String(kCommandLine) == "changed" && a.Notified(kCommandLine) > notes, "a command-line change passes through");
  // Closing a Profile takes its layer out of the list.
  Profile b;
  b.Open();
  Write(w.Settings(), "[sidebar]\nside = \"right\"\n");
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return a.Int(kSide) == 1 && b.Int(kSide) == 1; }), "two open Profiles");
  b.registrar.RemoveAll();
  b.prefs.reset();
  Write(w.Settings(), "[sidebar]\nside = \"left\"\n");
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return a.Int(kSide) == 0; }), "a closed Profile does not stop the others from following");
  // The browser's shutdown: the layer lets go of the service, and the Profiles keep what they show.
  FileSettings::Get().Detach(&attached.service);
  Write(w.Settings(), "[sidebar]\nside = \"right\"\n");
  attached.service.ReloadAll();
  attached.ReadNow();
  Check(a.Int(kSide) == 0, "after Detach the layer no longer follows the file");
  Check(!FileSettings::Get().Row(kSide).writable, "…and a write is not offered");
}


// ---- The map is tied to the browser's own constants (renumbering one fails here) ----

int NumberOf(const char* section, const char* key, const char* word) {
  const config::SettingSpec* spec = config::FindSetting(section, key);
  if (!spec) return -1000;
  const auto value = config::FileToPref(*spec, config::Value::MakeString(word));
  return value && value->kind == config::PrefValue::Kind::kInteger ? static_cast<int>(value->integer) : -1000;
}

void MapMatchesBrowserConstants() {
  FileSettings::Get().ResetForTesting();
  // The names.
  struct Name { const char* section; const char* key; const char* pref; bool local_state; };
  const Name names[] = {
      {"appearance", "mode", crescent::kAppearanceModePref, false},          {"appearance", "page_frame", crescent::kPageFramePref, false},
      {"appearance", "favorite_columns", crescent::kFavoriteColumnsPref, false}, {"appearance", "dim_unloaded", crescent::kDimUnloadedPref, false},
      {"appearance", "tab_size", crescent::kTabScalePref, false},            {"appearance", "tab_spacing", crescent::kTabSpacingPref, false},
      {"sidebar", "side", crescent::kSidebarSidePref, false},                {"sidebar", "edge_reveal", crescent::kSidebarEdgeReveal, false},
      {"peek", "shift_click", crescent::kPeekShiftClickPref, false},         {"peek", "leaving_pins", crescent::kPeekLeavingPinsPref, false},
      {"peek", "new_tabs", crescent::kPeekNewTabsPref, false},
      {"peek", "size", crescent::kPeekSizePref, false},                      {"peek", "dim", crescent::kPeekDimPref, false},
      {"little_crescent", "open_links", crescent::kQuickWindowPref, false},  {"little_crescent", "idle_minutes", crescent::kQuickWindowIdlePref, false},
      {"little_crescent", "hotkey", crescent::kQuickWindowHotkeyPref, false}, {"little_crescent", "remember_site_space", crescent::kQuickWindowRememberSitePref, false},
      {"search", "suggestions", crescent::kSearchSuggestPref, false},        {"search", "hide_ai_overviews", crescent::kHideAiOverviewsPref, false},
      {"search", "hide_ai_other_engines", crescent::kHideAiOtherEnginesPref, false}, {"search", "safe_search", crescent::kSafeSearchPref, false},
      {"search", "private_engine", crescent::kPrivateEnginePref, false},
      {"content_blocking", "ads_and_trackers", crescent::kBlockAdsAndTrackersPref, true}, {"content_blocking", "cookie_banners", crescent::kBlockCookieBannersPref, true},
      {"sync", "themes", crescent::kSyncThemesPref, true},
      {"scripts", "control", crescent::kControlEnabledPref, true},
  };
  Check(config::AllSettings().size() == std::size(names), "the map covers exactly the 25 settings the browser names");
  size_t profile_keys = 0;
  for (const Name& n : names) {
    const config::SettingSpec* spec = config::FindSetting(n.section, n.key);
    Check(spec && std::string(spec->pref) == n.pref, std::string(n.key) + " is the browser's " + n.pref);
    Check(spec && (spec->scope == config::SettingScope::kLocalState) == n.local_state, std::string(n.key) + " is kept where the browser keeps it");
    // The export/import list: every Profile setting is in it, no browser-wide one is.
    Check(crescent::IsFileCoveredSetting(n.pref) == !n.local_state, std::string(n.pref) + (n.local_state ? " (browser-wide) is not" : " is") + " in the export/import list");
    if (!n.local_state) ++profile_keys;
  }
  size_t covered = 0;
  for (const char* key : crescent::kFileCoveredSettingKeys) {
    ++covered;
    const config::SettingSpec* spec = config::FindSettingByPref(key);
    Check(spec != nullptr && spec->scope == config::SettingScope::kProfile, std::string(key) + " (export/import list) is a Profile setting in the map");
  }
  Check(covered == profile_keys && covered == config::SettingsOfScope(config::SettingScope::kProfile).size(), "the export/import list and the map's Profile settings are the same size");
  // Everything a Profile exports that the map covers is in the list (so its own value is exported, not the file's), and the one covered setting that no export
  // carries is Chromium's search suggestions.
  size_t not_exported = 0;
  for (const config::SettingSpec* spec : config::SettingsOfScope(config::SettingScope::kProfile)) {
    const bool portable = std::ranges::any_of(crescent::kPortableSettingKeys, [&](const char* key) { return std::string(key) == spec->pref; });
    if (!portable) {
      ++not_exported;
      Check(std::string(spec->pref) == crescent::kSearchSuggestPref, std::string(spec->pref) + " is exported");
    }
  }
  Check(not_exported == 1, "exactly one covered Profile setting is in no export (search suggestions, Chromium's own)");
  for (const char* key : crescent::kPortableSettingKeys) {
    if (config::FindSettingByPref(key)) Check(crescent::IsFileCoveredSetting(key), std::string(key) + " is exported with the Profile's own value");
  }
  // The words and the numbers they store.
  Check(std::string(crescent::kAppearanceSpectrum) == "spectrum" && std::string(crescent::kAppearanceMono) == "mono", "mode words");
  Check(NumberOf("appearance", "page_frame", "rounded") == static_cast<int>(crescent::PageFrame::kCard), "rounded is PageFrame::kCard");
  Check(NumberOf("appearance", "page_frame", "square") == static_cast<int>(crescent::PageFrame::kSquare), "square is PageFrame::kSquare");
  Check(NumberOf("appearance", "page_frame", "edge") == static_cast<int>(crescent::PageFrame::kEdge), "edge is PageFrame::kEdge");
  const int compact = NumberOf("appearance", "tab_size", "compact"), normal = NumberOf("appearance", "tab_size", "default"), large = NumberOf("appearance", "tab_size", "large");
  Check(crescent::TabRowHeightFor(compact) == 30 && crescent::TabRowHeightFor(normal) == 34 && crescent::TabRowHeightFor(large) == 40, "tab_size words are the 30, 34 and 40 pt rows");
  Check(normal == crescent::kDefaultTabScale && compact < normal && normal < large, "…and 'default' is the browser's default tab size");
  const int tight = NumberOf("appearance", "tab_spacing", "tight"), roomy = NumberOf("appearance", "tab_spacing", "roomy"), plain = NumberOf("appearance", "tab_spacing", "default");
  Check(crescent::TabRowGapFor(tight) == 0 && crescent::TabRowGapFor(plain) == 2 && crescent::TabRowGapFor(roomy) == 6, "tab_spacing words are the 0, 2 and 6 pt gaps");
  Check(plain == crescent::kDefaultTabSpacing, "…and 'default' is the browser's default spacing");
  Check(!crescent::SidebarOnRight(NumberOf("sidebar", "side", "left")) && crescent::SidebarOnRight(NumberOf("sidebar", "side", "right")), "left and right");
  Check(NumberOf("sidebar", "side", "left") == crescent::kDefaultSidebarSide, "…and left is the default side");
  const config::SettingSpec* columns = config::FindSetting("appearance", "favorite_columns");
  // The file allows the choices, and 5 and 6 from before the cap, which the browser reads as 4: a file that has one still applies.
  Check(columns && std::ranges::all_of(crescent::kFavoriteColumnChoices, [&](int choice) { return std::ranges::find(columns->numbers, choice) != columns->numbers.end(); }),
        "favorite_columns allows the browser's choices");
  Check(columns && std::ranges::all_of(columns->numbers, [](int number) { return number <= 6 && number >= 3; }) &&
            crescent::ParseFavoriteColumns(5) == 4 && crescent::ParseFavoriteColumns(6) == 4,
        "…and the old 5 and 6, which read as 4");
  // Peek, Little Crescent, search: the words are the browser's own enums and choices.
  Check(NumberOf("peek", "size", "compact") == static_cast<int>(crescent::PeekSize::kCompact) && NumberOf("peek", "size", "standard") == static_cast<int>(crescent::PeekSize::kStandard) &&
            NumberOf("peek", "size", "large") == static_cast<int>(crescent::PeekSize::kLarge), "peek size words are PeekSize");
  Check(NumberOf("peek", "dim", "off") == static_cast<int>(crescent::PeekDim::kNone) && NumberOf("peek", "dim", "light") == static_cast<int>(crescent::PeekDim::kLight) &&
            NumberOf("peek", "dim", "standard") == static_cast<int>(crescent::PeekDim::kStandard) && NumberOf("peek", "dim", "strong") == static_cast<int>(crescent::PeekDim::kStrong),
        "peek dim words are PeekDim");
  Check(NumberOf("peek", "size", "standard") == crescent::kDefaultPeekSize && NumberOf("peek", "dim", "standard") == crescent::kDefaultPeekDim, "…and 'standard' is the default of both");
  Check(NumberOf("little_crescent", "hotkey", "off") == static_cast<int>(crescent::QuickWindowHotkey::kOff) &&
            NumberOf("little_crescent", "hotkey", "control_option_space") == static_cast<int>(crescent::QuickWindowHotkey::kControlOptionSpace) &&
            NumberOf("little_crescent", "hotkey", "control_option_command_space") == static_cast<int>(crescent::QuickWindowHotkey::kControlOptionCommandSpace),
        "hotkey words are QuickWindowHotkey");
  const config::SettingSpec* idle = config::FindSetting("little_crescent", "idle_minutes");
  Check(idle && idle->numbers.size() == std::size(crescent::kQuickWindowIdleChoices) &&
            std::equal(idle->numbers.begin(), idle->numbers.end(), std::begin(crescent::kQuickWindowIdleChoices)), "idle_minutes allows exactly the browser's choices");
  const config::SettingSpec* engine = config::FindSetting("search", "private_engine");
  Check(engine && engine->kind == config::SettingKind::kText && config::kMaxSettingsTextBytes == 64, "private_engine is text of at most 64 bytes, as import allows");
  // The registered defaults are the ones the words call 'default'.
  Profile p;
  p.Open();
  Check(p.Int(kScale) == crescent::kDefaultTabScale && p.Int(kSpacing) == crescent::kDefaultTabSpacing && p.Int(kSide) == crescent::kDefaultSidebarSide &&
            p.Int(kColumns) == crescent::kDefaultFavoriteColumns && p.Int(kFrame) == static_cast<int>(crescent::PageFrame::kCard),
        "the registered defaults");
  Check(p.Int(kPeekSize) == NumberOf("peek", "size", "standard") && p.Int(kPeekDim) == NumberOf("peek", "dim", "standard") && p.Int(kHotkey) == NumberOf("little_crescent", "hotkey", "off") &&
            p.Int(kIdle) == 0 && p.Bool(kPeekShift) && p.Bool(kPeekPins) && p.Bool(kPeekNewTabs) && p.Bool(kLittle) && p.Bool(kRemember) && p.Bool(kSuggest) && !p.Bool(kAiOverviews) && !p.Bool(kAiOthers) &&
            !p.Bool(kSafe) && p.String(kPrivate).empty(),
        "the registered defaults of the new settings are the ones the shipped file documents");
  Check(std::string(kBlockAds) == crescent::kBlockAdsAndTrackersPref && std::string(kBlockBanners) == crescent::kBlockCookieBannersPref, "the smoke's names for the switches are the browser's");
}

// ---- A private window follows the file ----

void IncognitoFollowsTheFile() {
  World w;
  Profile a, incognito;
  a.user->SetValue(kScale, base::Value(0), 0);
  Attached attached(w.Options());
  a.Open();
  incognito.OpenIncognitoOf(a);
  Check(incognito.Int(kScale) == 1 && a.Int(kScale) == 0, "before the file: the private window has its own (empty) store");
  Write(w.Settings(), "[appearance]\ntab_size = \"large\"\nmode = \"mono\"\n[sidebar]\nside = \"right\"\n");
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return incognito.Int(kScale) == 2 && a.Int(kScale) == 2; }), "the file's value reaches the private window with the Profile");
  Check(incognito.String(kMode) == "mono" && incognito.Int(kSide) == 1 && incognito.Notified(kScale) >= 1, "…with its observers told");
  Write(w.Settings(), "[sidebar]\nside = \"right\"\n");
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return incognito.Int(kScale) == 1 && a.Int(kScale) == 0; }), "taking the key out gives each its own value back");
}

// ---- The sidebar's shared metrics follow the Profile in front ----

void SharedMetricsFollowTheFrontProfile() {
  World w;
  Profile a, b;
  a.user->SetValue(kScale, base::Value(0), 0);   // compact
  b.user->SetValue(kScale, base::Value(2), 0);   // large
  Attached attached(w.Options());
  a.Open();
  b.Open();
  // The shared metrics as the windows write them: each window of each Profile is told, a first, b second, whatever is in front.
  crescent::SidebarMetrics shared;
  const auto tell_windows = [&](bool a_in_front) {
    for (Profile* p : {&a, &b}) {
      const bool is_front = (p == &a) == a_in_front;
      if (crescent::MaySetSharedSidebarMetrics(/*now_in_front=*/false, /*front_exists=*/true, /*same_profile_as_front=*/is_front))
        shared = crescent::ReadSidebarMetrics(p->prefs.get());
    }
  };
  tell_windows(/*a_in_front=*/true);
  Check(shared.row_height == 30, "a in front: compact rows, although b was told last");
  tell_windows(/*a_in_front=*/false);
  Check(shared.row_height == 40, "b in front: large rows");
  // The same, with the file setting the size for both.
  Write(w.Settings(), "[appearance]\ntab_size = \"default\"\n[sidebar]\nside = \"right\"\n");
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return a.Int(kScale) == 1 && b.Int(kScale) == 1; }), "the file sets the size for both");
  tell_windows(true);
  Check(shared.row_height == 34 && shared.on_right, "a in front: the file's size and side");
  tell_windows(false);
  Check(shared.row_height == 34 && shared.on_right, "b in front: the same");
  // A window that has just come to the front sets them, whoever was in front; with no window in front, any window does.
  Check(crescent::MaySetSharedSidebarMetrics(true, true, false) && crescent::MaySetSharedSidebarMetrics(false, false, false) &&
            !crescent::MaySetSharedSidebarMetrics(false, true, false) && crescent::MaySetSharedSidebarMetrics(false, true, true),
        "who may set the shared metrics");
}

// ---- A change that finds the file edited under it ----

void ChangeRetryIsRoutedAgain() {
  for (const bool key_stays : {true, false}) {
    World w;
    Profile a, b;
    a.user->SetValue(kScale, base::Value(0), 0);
    b.user->SetValue(kScale, base::Value(2), 0);
    auto edited = std::make_shared<std::atomic<bool>>(false);
    const base::FilePath settings = w.Settings();
    ConfigServiceOptions options = w.Options();
    // An editor saves the file in the window between the new text being prepared and the file being replaced (the first try only).
    options.before_replace_for_testing = base::BindLambdaForTesting([edited, settings, key_stays](int phase) {
      if (phase != 1 || edited->exchange(true)) return;
      base::WriteFile(settings, key_stays ? "# edited by hand\n[appearance]\ntab_size = \"large\"\n[sidebar]\nside = \"right\"\n"
                                           : "# edited by hand: the size line is gone\n[sidebar]\nside = \"right\"\n");
    });
    Attached attached(std::move(options));
    a.Open();
    b.Open();
    Write(w.Settings(), "[appearance]\ntab_size = \"large\"\n[sidebar]\nside = \"right\"\n");
    attached.service.ReloadAll();
    Check(WaitUntil([&] { return a.Int(kScale) == 2 && b.Int(kScale) == 2; }), "the file sets the size");
    // Settings changes the size to compact in a's window.
    const std::u16string answer = Change(attached, a, kScale, config::PrefValue::Integer(0));
    Check(answer.empty(), std::string("the change succeeds after the retry (") + (key_stays ? "key stays" : "key removed") + ")");
    Check(edited->load(), "the editor's save really happened in the window");
    if (key_stays) {
      Check(Read(w.Settings()).find("tab_size = \"compact\"") != std::string::npos, "the key is still in the file: the retry changes that line");
      Check(Read(w.Settings()).find("# edited by hand") != std::string::npos, "…and the editor's save is kept");
      Check(WaitUntil([&] { return a.Int(kScale) == 0 && b.Int(kScale) == 0; }), "…for every Profile");
      Check(a.Saved(kScale) == "0" && b.Saved(kScale) == "2", "…and no Profile's own value changed (a's was 0, b's 2)");
    } else {
      Check(Read(w.Settings()).find("tab_size") == std::string::npos, "the editor took the key out: the retry does not write it back");
      Check(Read(w.Settings()).find("# edited by hand: the size line is gone") != std::string::npos, "…and the editor's save is kept");
      Check(WaitUntil([&] { return !FileSettings::Get().Row(kScale).in_file; }), "the file no longer sets the size");
      Check(a.Saved(kScale) == "0" && a.Int(kScale) == 0, "…the change went to a's own value (compact)");
      Check(b.Saved(kScale) == "2" && b.Int(kScale) == 2, "…and b keeps its own, large");
    }
  }
}

// ---- Export and import carry the Profile's own value ----

void ExportAndImportUseTheProfilesOwnValue() {
  World w;
  Profile a, empty, b;
  a.user->SetValue(kScale, base::Value(0), 0);
  a.user->SetValue(kMode, base::Value("mono"), 0);
  a.user->SetValue(kDim, base::Value(true), 0);
  Attached attached(w.Options());
  a.Open();
  empty.Open();
  b.Open();
  Write(w.Settings(), "[appearance]\ntab_size = \"large\"\nmode = \"spectrum\"\ndim_unloaded = false\n[sidebar]\nside = \"right\"\n");
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return a.Int(kScale) == 2 && empty.Int(kScale) == 2 && b.Int(kScale) == 2; }), "the file sets four keys for three Profiles");
  // Export: a's own values, not the file's.
  const base::DictValue exported = crescent::ExportOrganizationSettings(a.prefs.get());
  Check(exported.FindInt(kScale) == std::optional<int>(0), "export carries a's own tab size (compact), not the file's");
  Check(exported.FindString(kMode) && *exported.FindString(kMode) == "mono", "…and a's own mode");
  Check(exported.FindBool(kDim) == std::optional<bool>(true), "…and a's own dim setting");
  Check(!exported.Find(kSide), "a never set a side: nothing is exported for it (the file's is not a's to carry)");
  const base::DictValue exported_empty = crescent::ExportOrganizationSettings(empty.prefs.get());
  Check(!exported_empty.Find(kScale) && !exported_empty.Find(kMode), "a Profile with no own value exports none");
  const base::DictValue appearance = crescent::ExportAppearance(a.prefs.get());
  Check(appearance.FindString("mode") && *appearance.FindString("mode") == "mono", "the exported appearance has a's own mode");
  Check(!crescent::ExportAppearance(empty.prefs.get()).Find("mode"), "…and none for a Profile with no own mode");
  // Import into b while the file sets the keys: b's own values are set; the value in effect stays the file's.
  base::DictValue wanted;
  wanted.Set(kScale, 0);
  wanted.Set(kSide, 1);
  wanted.Set(kMode, "mono");
  wanted.Set(kDim, true);
  wanted.Set(kFrame, 2);
  Check(crescent::ImportOrganizationSettings(b.prefs.get(), wanted) == 5u, "an import sets every key, also the ones the file sets");
  Check(b.Saved(kScale) == "0" && b.Saved(kSide) == "1" && b.Saved(kMode) == "mono" && b.Saved(kDim) == "true" && b.Saved(kFrame) == "2", "b's own values are the imported ones");
  Check(b.Int(kScale) == 2 && b.Int(kSide) == 1 && b.String(kMode) == "spectrum" && !b.Bool(kDim), "…and the file's values are still the ones in use");
  // Take the file's keys out: b is what it imported.
  Write(w.Settings(), "# nothing\n");
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return b.Int(kScale) == 0; }), "without the file, b is what it imported");
  Check(b.String(kMode) == "mono" && b.Bool(kDim) && b.Int(kFrame) == 2, "…all of it");
  // The imported appearance's mode is set as b's own mode too, also while the file sets it.
  Write(w.Settings(), "[appearance]\nmode = \"spectrum\"\n");
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return attached.Values() == 1; }), "the file sets the mode again");
  Check(crescent::ImportAppearance(empty.prefs.get(), appearance), "the appearance of a's export is imported");
  Check(empty.Saved(kMode) == "mono" && empty.String(kMode) == "spectrum", "…its own mode is mono, the file's still in use (saved " + empty.Saved(kMode) + ", in use " + empty.String(kMode) + ")");
}

// ======================= Peek, Little Crescent, search options, content blocking =======================

const char kEveryNewKey[] =
    "[peek]\n"
    "shift_click = false\n"
    "leaving_pins = false\n"
    "size = \"large\"\n"
    "dim = \"strong\"\n"
    "[little_crescent]\n"
    "open_links = false\n"
    "idle_minutes = 60\n"
    "hotkey = \"control_option_command_space\"\n"
    "remember_site_space = false\n"
    "[search]\n"
    "suggestions = false\n"
    "hide_ai_overviews = true\n"
    "hide_ai_other_engines = true\n"
    "safe_search = true\n"
    "private_engine = \"duckduckgo.com\"\n";

void NewKeysReachEveryProfile() {
  World w;
  Profile a, b;
  // Each Profile has its own, different values (what Settings saved before there was a file).
  a.user->SetValue(kPeekSize, base::Value(0), 0);
  a.user->SetValue(kPeekDim, base::Value(0), 0);
  a.user->SetValue(kHotkey, base::Value(1), 0);
  a.user->SetValue(kIdle, base::Value(10), 0);
  a.user->SetValue(kPrivate, base::Value("search.brave.com"), 0);
  b.user->SetValue(kPeekSize, base::Value(2), 0);
  b.user->SetValue(kLittle, base::Value(false), 0);
  b.user->SetValue(kSafe, base::Value(true), 0);
  Attached attached(w.Options());
  a.Open();
  b.Open();
  Check(a.Int(kPeekSize) == 0 && b.Int(kPeekSize) == 2 && a.String(kPrivate) == "search.brave.com" && b.String(kPrivate).empty(), "before the file: each Profile's own Peek size and engine");
  Check(a.Modifiable(kPeekSize) && b.Modifiable(kHotkey), "before the file: the rows are the Profile's to change");
  Write(w.Settings(), kEveryNewKey);
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return attached.Values() == 13; }), "all thirteen new keys are read");
  for (Profile* p : {&a, &b}) {
    Check(!p->Bool(kPeekShift) && !p->Bool(kPeekPins), "peek bools in words");
    Check(p->Int(kPeekSize) == 2 && p->Int(kPeekDim) == 3, "peek size = large is 2, dim = strong is 3");
    Check(!p->Bool(kLittle) && !p->Bool(kRemember), "little_crescent bools");
    Check(p->Int(kIdle) == 60 && p->Int(kHotkey) == 2, "idle_minutes = 60, hotkey = control_option_command_space is 2");
    Check(!p->Bool(kSuggest), "search.suggestions = false");
    Check(p->Bool(kAiOverviews) && p->Bool(kAiOthers) && p->Bool(kSafe), "the three search bools");
    Check(p->String(kPrivate) == "duckduckgo.com", "private_engine = duckduckgo.com");
    for (const char* key : {kPeekShift, kPeekPins, kPeekSize, kPeekDim, kLittle, kIdle, kHotkey, kRemember, kSuggest, kAiOverviews, kAiOthers, kSafe, kPrivate}) {
      Check(!p->Modifiable(key), std::string("the file holds ") + key);
      Check(!p->prefs->FindPreference(key)->IsManaged(), std::string(key) + " is not 'managed' (no policy notice)");
      Check(p->Notified(key) >= 1, std::string(key) + ": the Profile's observers were told");
    }
  }
  // The Profiles' own stores are untouched.
  Check(a.Saved(kPeekSize) == "0" && b.Saved(kPeekSize) == "2" && a.Saved(kPrivate) == "search.brave.com" && b.Saved(kLittle) == "false", "each Profile still has its own value saved");
  Check(a.Saved(kPeekShift) == "(none)" && b.Saved(kIdle) == "(none)", "the file wrote nothing into a Profile");
  // The other words.
  struct Case { const char* key; const char* section; const char* name; const char* toml; int number; };
  const Case cases[] = {
      {kPeekSize, "peek", "size", "\"compact\"", 0},   {kPeekSize, "peek", "size", "\"standard\"", 1},
      {kPeekDim, "peek", "dim", "\"off\"", 0},         {kPeekDim, "peek", "dim", "\"light\"", 1},     {kPeekDim, "peek", "dim", "\"standard\"", 2},
      {kIdle, "little_crescent", "idle_minutes", "0", 0}, {kIdle, "little_crescent", "idle_minutes", "10", 10}, {kIdle, "little_crescent", "idle_minutes", "720", 720},
      {kHotkey, "little_crescent", "hotkey", "\"off\"", 0}, {kHotkey, "little_crescent", "hotkey", "\"control_option_space\"", 1},
  };
  for (const Case& c : cases) {
    Write(w.Settings(), std::string("[") + c.section + "]\n" + c.name + " = " + c.toml + "\n");
    attached.service.ReloadAll();
    Check(WaitUntil([&] { return a.Int(c.key) == c.number && b.Int(c.key) == c.number; }), std::string(c.name) + " = " + c.toml + " reaches both Profiles");
  }
  Write(w.Settings(), "[search]\nprivate_engine = \"\"\n");
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return a.String(kPrivate).empty() && b.String(kPrivate).empty() && FileSettings::Get().Row(kPrivate).in_file; }),
        "an empty private_engine is a value of its own: the default engine, for every Profile (a's own was brave)");
  // A Profile opened afterwards has them from its first moment.
  Profile later;
  later.user->SetValue(kPrivate, base::Value("other"), 0);
  later.Open();
  Check(later.String(kPrivate).empty() && later.Saved(kPrivate) == "other", "a Profile opened later has the file's values at once, and keeps its own");
}

void NewKeysRemovalAndLiveEdits() {
  World w;
  Profile a, b;
  a.user->SetValue(kPeekSize, base::Value(0), 0);
  b.user->SetValue(kPeekSize, base::Value(2), 0);
  a.user->SetValue(kPrivate, base::Value("search.brave.com"), 0);
  a.user->SetValue(kIdle, base::Value(10), 0);
  Attached attached(w.Options(base::Milliseconds(30)));
  a.Open();
  b.Open();
  Write(w.Settings(), "[peek]\nsize = \"standard\"\n[search]\nprivate_engine = \"duckduckgo.com\"\n[little_crescent]\nidle_minutes = 60\n");  // the watcher finds it, no ReloadAll
  Check(WaitUntil([&] { return a.Int(kPeekSize) == 1 && b.Int(kPeekSize) == 1 && a.String(kPrivate) == "duckduckgo.com" && b.Int(kIdle) == 60; }), "a new file is seen by the watcher");
  const int notes = a.Notified(kPeekSize);
  Write(w.Settings(), "[peek]\nsize = \"compact\"\n[search]\nprivate_engine = \"duckduckgo.com\"\n[little_crescent]\nidle_minutes = 60\n");
  Check(WaitUntil([&] { return a.Int(kPeekSize) == 0 && b.Int(kPeekSize) == 0; }), "an edited value reaches both open Profiles");
  Check(a.Notified(kPeekSize) > notes, "the pref observers of an open window were called");
  // Take two keys out: each Profile has its own value back for them.
  Write(w.Settings(), "[peek]\nsize = \"compact\"\n");
  Check(WaitUntil([&] { return a.String(kPrivate) == "search.brave.com" && a.Int(kIdle) == 10 && b.String(kPrivate).empty() && b.Int(kIdle) == 0; }),
        "removing keys brings each Profile's own value back (brave and 10 for a, the defaults for b)");
  Check(a.Modifiable(kPrivate) && b.Modifiable(kIdle) && !a.Modifiable(kPeekSize), "…the rows are the Profile's again, the other is still the file's");
  Check(a.Saved(kPrivate) == "search.brave.com" && a.Saved(kIdle) == "10" && b.Saved(kIdle) == "(none)", "no write ever reached a Profile's own store");
  // A mistake keeps the last good values.
  Write(w.Settings(), "[peek\nsize = \"large\"\n");
  Check(WaitUntil([&] { return attached.service.status("settings.toml") && attached.service.status("settings.toml")->state == config::FileState::kError; }), "a mistake is noticed");
  Check(a.Int(kPeekSize) == 0, "…and the last good value stays");
  // Delete the file: every Profile is itself.
  base::DeleteFile(w.Settings());
  Check(WaitUntil([&] { return a.Int(kPeekSize) == 0 && b.Int(kPeekSize) == 2 && a.Modifiable(kPeekSize); }), "no file: each Profile is itself");
}

void NewKeysSettingsWriteBack() {
  World w;
  Profile a, b;
  a.user->SetValue(kPeekDim, base::Value(0), 0);
  Attached attached(w.Options());
  a.Open();
  b.Open();
  const std::string original =
      "# my file\n"
      "[peek]\n"
      "size = \"compact\"   # small\n"
      "[little_crescent]\n"
      "idle_minutes = 10\n"
      "hotkey = \"off\"\n"
      "[search]\n"
      "private_engine = \"duckduckgo.com\"   # my engine\n"
      "safe_search = false\n";
  Write(w.Settings(), original);
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return attached.Values() == 5; }), "five keys");
  // Keys the file sets: Settings writes that line of the file, in words.
  Check(Change(attached, a, kPeekSize, config::PrefValue::Integer(2)).empty(), "peek size");
  Check(Change(attached, a, kIdle, config::PrefValue::Integer(720)).empty(), "idle minutes");
  Check(Change(attached, b, kHotkey, config::PrefValue::Integer(2)).empty(), "hotkey");
  Check(Change(attached, a, kPrivate, config::PrefValue::String("search.brave.com")).empty(), "a text value");
  Check(Change(attached, b, kSafe, config::PrefValue::Bool(true)).empty(), "a bool");
  Check(Read(w.Settings()) ==
            "# my file\n"
            "[peek]\n"
            "size = \"large\"   # small\n"
            "[little_crescent]\n"
            "idle_minutes = 720\n"
            "hotkey = \"control_option_command_space\"\n"
            "[search]\n"
            "private_engine = \"search.brave.com\"   # my engine\n"
            "safe_search = true\n",
        "exactly those five values changed; comments, order and every other byte kept: " + Read(w.Settings()));
  Check(WaitUntil([&] { return a.Int(kPeekSize) == 2 && b.Int(kPeekSize) == 2 && b.String(kPrivate) == "search.brave.com" && a.Bool(kSafe); }), "the new values reach both Profiles from the reload");
  Check(a.Saved(kPeekSize) == "(none)" && b.Saved(kHotkey) == "(none)" && a.Saved(kPrivate) == "(none)", "…and the Profiles' own stores were not written");
  // A text the file can't hold is refused, and nothing changes.
  const std::string before = Read(w.Settings());
  Check(!Change(attached, a, kPrivate, config::PrefValue::String("two words")).empty() && Read(w.Settings()) == before, "a keyword with a space is refused");
  Check(!Change(attached, a, kIdle, config::PrefValue::Integer(5)).empty() && Read(w.Settings()) == before, "a number that is not a choice is refused");
  // A key the file does not set: only the Profile's own value, and the file is not touched.
  Check(Change(attached, a, kPeekDim, config::PrefValue::Integer(3)).empty() && a.Saved(kPeekDim) == "3" && a.Int(kPeekDim) == 3 && b.Int(kPeekDim) == 2, "peek dim is a's own");
  Check(Change(attached, b, kSuggest, config::PrefValue::Bool(false)).empty() && !b.Bool(kSuggest) && a.Bool(kSuggest) && b.Saved(kSuggest) == "false", "search suggestions are b's own");
  Check(Change(attached, a, kAiOverviews, config::PrefValue::Bool(true)).empty() && a.Bool(kAiOverviews) && !b.Bool(kAiOverviews), "a bool of one Profile");
  Settle(base::Milliseconds(300));
  Check(Read(w.Settings()) == before, "…and the file is not changed");
}

void NewKeysBadValuesAreWarnings() {
  World w;
  Profile a, b;
  a.user->SetValue(kPeekSize, base::Value(0), 0);
  b.user->SetValue(kPeekSize, base::Value(2), 0);
  Attached attached(w.Options());
  a.Open();
  b.Open();
  Write(w.Settings(),
        "[peek]\n"
        "size = \"huge\"\n"
        "shift_click = \"yes\"\n"
        "[little_crescent]\n"
        "idle_minutes = 5\n"
        "hotkey = 1\n"
        "[search]\n"
        "private_engine = \"two words\"\n"
        "suggestions = false\n"
        "[content_blocking]\n"
        "ads_and_trackers = \"off\"\n");
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return attached.Values() == 1; }), "only the good key applies");
  Check(!a.Bool(kSuggest) && !b.Bool(kSuggest), "search.suggestions applies to both Profiles");
  Check(a.Int(kPeekSize) == 0 && b.Int(kPeekSize) == 2, "the Profiles keep their own Peek size: the word was wrong");
  Check(a.Int(kIdle) == 0 && a.Int(kHotkey) == 0 && a.String(kPrivate).empty() && a.Bool(kPeekShift), "…and the other wrong ones are the Profile's own");
  Check(a.Modifiable(kPeekSize) && !FileSettings::Get().Row(kPeekSize).in_file, "a rejected key leaves its row the Profile's own");
  const std::vector<std::string> want = {
      "peek.size can't be \"huge\"; use compact, standard or large",
      "peek.shift_click can't be \"yes\"; use true or false",
      "little_crescent.idle_minutes can't be 5; use 0, 10, 60 or 720",
      "little_crescent.hotkey can't be 1; use off, control_option_space or control_option_command_space",
      "search.private_engine can't be \"two words\"; use a search engine's keyword in quotes (\"\" for the default engine)",
      "content_blocking.ads_and_trackers can't be \"off\"; use true or false",
  };
  const config::FileStatus* status = attached.service.status("settings.toml");
  Check(status && status->warnings == want, "the status lists each warning");
  Check(FileSettings::Get().warnings() == want, "FileSettings has them too");
  Check(WaitUntil([&] { return Read(w.UserData().AppendASCII("config-status.json")).find("peek.size can't be") != std::string::npos; }), "config-status.json has them");
  Check(attached.service.status_line().text == "settings.toml: peek.size can't be \"huge\"; use compact, standard or large (and 5 more)", "the status line shows the first: " + attached.service.status_line().text);
}

// ---- Browser-wide settings: a layer in Local State's command-line slot ----

// Local State as the browser builds it: the pref service is made with the command-line store, then ChromeFeatureListCreator swaps in a new one (a distinct
// object) once the switches are final, and that is the one the file's layer wraps.
struct LocalState {
  LocalState() : user(base::MakeRefCounted<TestingPrefStore>()) { user->SetInitializationCompleted(); }
  void Open() {
    auto registry = base::MakeRefCounted<PrefRegistrySimple>();
    crescent::RegisterBlockingLocalStatePrefs(registry.get());
    registry->RegisterBooleanPref(crescent::kSyncThemesPref, false);  // as RegisterSetupAndMovePrefs does in the browser
    registry->RegisterBooleanPref(crescent::kControlEnabledPref, false);
    registry->RegisterStringPref(kCommandLine, "default");
    auto first = base::MakeRefCounted<TestingPrefStore>();
    first->SetInitializationCompleted();
    PrefServiceFactory factory;
    factory.set_user_prefs(user);
    factory.set_command_line_prefs(first);
    prefs = factory.Create(registry);
    command_line = base::MakeRefCounted<TestingPrefStore>();
    command_line->SetInitializationCompleted();
    layer = FileSettings::Get().WrapLocalStateCommandLineStore(command_line, prefs.get());
    prefs->UpdateCommandLinePrefStore(layer);
    registrar.Init(prefs.get());
    for (const char* key : {kBlockAds, kBlockBanners}) {
      registrar.Add(key, base::BindRepeating([](LocalState* self, std::string key) { self->notified[key]++; }, base::Unretained(this), std::string(key)));
    }
  }
  bool Bool(const char* key) const { return prefs->GetBoolean(key); }
  bool Modifiable(const char* key) const { return prefs->FindPreference(key)->IsUserModifiable(); }
  std::string Saved(const char* key) const {
    const base::Value* value = nullptr;
    if (!user->GetValue(key, &value)) return "(none)";
    return value->is_bool() ? (value->GetBool() ? "true" : "false") : "?";
  }
  int Notified(const char* key) const {
    auto it = notified.find(key);
    return it == notified.end() ? 0 : it->second;
  }
  scoped_refptr<TestingPrefStore> user;
  scoped_refptr<TestingPrefStore> command_line;
  scoped_refptr<PrefStore> layer;
  std::unique_ptr<PrefService> prefs;
  PrefChangeRegistrar registrar;
  std::map<std::string, int> notified;
};

std::u16string ChangeLocal(Attached&, LocalState& local, const char* key, config::PrefValue value) {
  std::optional<std::u16string> result;
  FileSettings::Get().Change(local.prefs.get(), key, std::move(value), base::BindLambdaForTesting([&](std::u16string error) { result = std::move(error); }));
  Check(WaitUntil([&] { return result.has_value(); }), "the change answers");
  return result.value_or(u"(no answer)");
}

void LocalStateDefaults() {
  FileSettings::Get().ResetForTesting();
  LocalState local;
  local.Open();
  Check(local.Bool(kBlockAds) && local.Bool(kBlockBanners), "both content-blocking switches are on by default");
}

void LocalStateLayer() {
  World w;
  Profile a;
  LocalState local;
  local.user->SetValue(kBlockAds, base::Value(false), 0);  // the person turned it off
  Attached attached(w.Options());
  a.Open();
  local.Open();
  Check(!local.Bool(kBlockAds) && local.Bool(kBlockBanners) && local.Modifiable(kBlockAds), "before the file: Local State's own values");
  Write(w.Settings(), "[content_blocking]\nads_and_trackers = true\ncookie_banners = false\n[peek]\nsize = \"large\"\n");
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return attached.Values() == 3; }), "three keys");
  Check(local.Bool(kBlockAds) && !local.Bool(kBlockBanners), "the file wins in Local State");
  Check(!local.Modifiable(kBlockAds) && !local.Modifiable(kBlockBanners), "…and Local State's own value is not the one in use");
  Check(!local.prefs->FindPreference(kBlockAds)->IsManaged(), "…it is not 'managed' (no policy notice)");
  Check(local.Notified(kBlockAds) >= 1 && local.Notified(kBlockBanners) >= 1, "…and its observers were told");
  Check(local.Saved(kBlockAds) == "false" && local.Saved(kBlockBanners) == "(none)", "Local State's own store is untouched");
  // Each layer holds only its own scope's keys.
  const base::Value* value = nullptr;
  Check(!local.layer->GetValue(kPeekSize, &value) && !a.layer->GetValue(kBlockAds, &value) && !a.layer->GetValue(kBlockBanners, &value), "a Profile's layer has no Local State key, and Local State's no Profile key");
  Check(local.layer->GetValue(kBlockAds, &value) && value->is_bool() && value->GetBool() && a.layer->GetValue(kPeekSize, &value) && value->GetInt() == 2, "…each has its own");
  Check(a.Int(kPeekSize) == 2, "the Profile's Peek size from the same file");
  // The row.
  const FileSettings::RowState row = FileSettings::Get().Row(kBlockAds, local.prefs.get());
  Check(row.in_file && row.file_controlled && row.writable && row.note == u"Set in settings.toml for the whole browser", "the blocking row says: set in settings.toml for the whole browser");
  // The layer, on its own: a key taken out of the file leaves what Local State itself holds (after the upgrade it holds nothing: see the upgrade tests).
  Write(w.Settings(), "[content_blocking]\ncookie_banners = false\n");
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return !local.Bool(kBlockAds) && local.Modifiable(kBlockAds) && !local.Bool(kBlockBanners); }), "removing the key brings Local State's own value back (false)");
  // A change in Settings: a key the file sets is written into the file (words); another is Local State's own.
  const std::string text = "# mine\n[content_blocking]\ncookie_banners = false   # they break pages\n";
  Write(w.Settings(), text);
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return FileSettings::Get().Row(kBlockBanners, local.prefs.get()).in_file && attached.Values() == 1; }), "one key");
  {  // A Local State layer made now holds the file's value from its first moment.
    LocalState later;
    later.Open();
    Check(!later.Bool(kBlockBanners) && !later.Modifiable(kBlockBanners), "a Local State layer made later has the file's values at once");
  }
  Check(ChangeLocal(attached, local, kBlockBanners, config::PrefValue::Bool(true)).empty(), "a file-set blocking key is written");
  Check(Read(w.Settings()) == "# mine\n[content_blocking]\ncookie_banners = true   # they break pages\n", "…one value, the comment kept: " + Read(w.Settings()));
  Check(WaitUntil([&] { return local.Bool(kBlockBanners); }), "…and it reaches Local State from the reload");
  Check(local.Saved(kBlockBanners) == "(none)", "…Local State's own store was not written");
  // A browser-wide key the file does not set goes to the file too: one new line, every other byte kept, and Local State's own store is not written.
  Check(ChangeLocal(attached, local, kBlockAds, config::PrefValue::Bool(true)).empty(), "a browser-wide key the file does not set is written to the file as well");
  Check(Read(w.Settings()) == "# mine\n[content_blocking]\ncookie_banners = true   # they break pages\nads_and_trackers = true\n", "…one new line, the rest kept: " + Read(w.Settings()));
  Check(local.Saved(kBlockAds) == "false", "…Local State's own store was not written");
  Check(WaitUntil([&] { return local.Bool(kBlockAds); }), "…and the value in use follows the file");
}

// A change of a browser-wide setting creates settings.toml (and its folder) on the first change; removing the line gives Crescent's default; a file that cannot be
// changed disables the control with the reason.
void BrowserWideChangeCreatesTheFile() {
  World w;
  LocalState local;  // never changed: no value of its own
  Attached attached(w.Options());
  local.Open();
  FileSettings::RowState row = FileSettings::Get().Row(kBlockAds, local.prefs.get());
  Check(!row.in_file && row.file_controlled && row.writable && row.note.empty(), "no file: the row is not set, and is written to the file");
  Check(!base::PathExists(w.Settings()) && !base::PathExists(w.Config()), "…and nothing is made until the first change");
  Check(ChangeLocal(attached, local, kBlockAds, config::PrefValue::Bool(false)).empty(), "the first change");
  const std::string text = Read(w.Settings());
  Check(text.find("[content_blocking]\nads_and_trackers = false\n") != std::string::npos && text.find("cookie_banners") == std::string::npos, "the file is made with that one key: " + text);
  Check(WaitUntil([&] { return !local.Bool(kBlockAds); }), "the value in use is the file's");
  Check(local.Saved(kBlockAds) == "(none)", "…and Local State's own store was never written");
  // Removing the line gives the default: there is no hidden value under it.
  Write(w.Settings(), "# nothing here\n");
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return local.Bool(kBlockAds); }), "removing the line gives Crescent's default (on)");
  // A file that cannot be changed: the control is disabled, with the reason, and nothing is written.
#if BUILDFLAG(IS_POSIX)
  Write(w.Elsewhere().AppendASCII("settings.toml"), "# my dotfile\n");
  base::DeleteFile(w.Settings());
  Check(base::CreateSymbolicLink(w.Elsewhere().AppendASCII("settings.toml"), w.Settings()), "make the link");
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return !FileSettings::Get().Row(kBlockAds, local.prefs.get()).writable; }), "a link: the row is not writable");
  row = FileSettings::Get().Row(kBlockAds, local.prefs.get());
  Check(row.file_controlled && !row.in_file && row.note.find(u"settings.toml, which Crescent can't change: it's a link to another file") != std::u16string::npos,
        "…and says why");
  Check(!ChangeLocal(attached, local, kBlockAds, config::PrefValue::Bool(false)).empty() && Read(w.Elsewhere().AppendASCII("settings.toml")) == "# my dotfile\n", "…a change is refused and the target untouched");
#endif
}

// A setting that policy, a custodian or an extension controls keeps its lock: the file's line does not make its control writable, and a change is refused.
void ControlledSettingsStayLocked() {
  for (int who = 0; who < 3; ++who) {
    World w;
    Write(w.Settings(), "[search]\nsuggestions = false\n");
    Attached attached(w.Options());
    Profile a;
    auto store = base::MakeRefCounted<TestingPrefStore>();
    store->SetInitializationCompleted();
    store->SetValue(kSuggest, base::Value(true), 0);
    (who == 0 ? a.managed : who == 1 ? a.extension : a.custodian) = store;
    a.Open();
    const std::string label = who == 0 ? "policy" : who == 1 ? "an extension" : "a custodian";
    Check(WaitUntil([&] { return FileSettings::Get().Sets(kSuggest); }), label + ": the file sets the key");
    const FileSettings::RowState row = FileSettings::Get().Row(kSuggest, a.prefs.get());
    Check(!row.file_controlled && !row.writable && row.note.empty(), label + ": the row is not the file's (the control stays locked)");
    Check(a.Bool(kSuggest) && !a.Modifiable(kSuggest), label + ": its value wins, and the preference is not user-modifiable");
    const std::string before = Read(w.Settings());
    Check(!Change(attached, a, kSuggest, config::PrefValue::Bool(false)).empty(), label + ": a change is refused");
    Settle(base::Milliseconds(200));
    Check(Read(w.Settings()) == before, label + ": …and the file is not written");
    // Without a preference service the row is the file's, as before.
    Check(FileSettings::Get().Row(kSuggest).file_controlled, label + ": a row asked without preferences follows the file");
  }
}

// The sentence for a private-window engine settings.toml names that the Profile does not have.
void UnknownPrivateEngineNote() {
  bool logged = false;
  const std::u16string note = FileSettings::UnknownPrivateEngineNote("ddg", &logged);
  Check(note == u"settings.toml names \"ddg\", which isn't a search engine in this Profile", "the note names the keyword");
  Check(logged, "…and the first call logs it");
  FileSettings::UnknownPrivateEngineNote("ddg", &logged);
  Check(!logged, "…only once");
  FileSettings::UnknownPrivateEngineNote("duckduckgo.com", &logged);
  Check(logged, "…a different keyword is logged again");
}

// The upgrade's result, waited for.
FileSettings::UpgradeResult Upgrade(const base::FilePath& user_data_dir) {
  std::optional<FileSettings::UpgradeResult> result;
  FileSettings::Get().StartLocalStateUpgrade(user_data_dir, base::BindLambdaForTesting([&](FileSettings::UpgradeResult r) { result = std::move(r); }));
  Check(WaitUntil([&] { return result.has_value(); }), "the upgrade answers");
  return result.value_or(FileSettings::UpgradeResult());
}
using Outcome = FileSettings::UpgradeResult::Outcome;

const char kLocalStateText[] = "{\"crescent\":{\"content_blocking\":{\"ads_and_trackers\":false}}}";
constexpr char kMarker[] = "settings-toml-upgrade.done";
constexpr char kMoved[] = "settings-toml-upgrade-moved.json";
constexpr char kBefore[] = "settings.toml.before-upgrade";

void PrepareUserData(World& w) {
  Check(base::CreateDirectory(w.UserData()), "user data dir");
  Write(w.UserData().AppendASCII("Local State"), kLocalStateText);
}

void UpgradeMovesOnlyChangedPrefs() {
  World w;
  PrepareUserData(w);
  Profile a;
  a.user->SetValue(kScale, base::Value(0), 0);  // a Profile's own: never copied
  a.user->SetValue(kPeekSize, base::Value(2), 0);
  LocalState local;
  local.user->SetValue(kBlockAds, base::Value(false), 0);        // changed from its default
  local.user->SetValue(kBlockBanners, base::Value(true), 0);     // set, but to the default
  auto marker_existed_at_write = std::make_shared<std::atomic<int>>(-1);
  const base::FilePath marker = w.UserData().AppendASCII(kMarker);
  ConfigServiceOptions options = w.Options();
  options.before_replace_for_testing = base::BindLambdaForTesting([marker_existed_at_write, marker](int phase) {
    if (phase == 1 && marker_existed_at_write->load() < 0) marker_existed_at_write->store(base::PathExists(marker) ? 1 : 0);
  });
  Attached attached(std::move(options));
  a.Open();
  local.Open();
  Check(!base::PathExists(w.Settings()), "no settings.toml yet");
  const FileSettings::UpgradeResult result = Upgrade(w.UserData());
  Check(result.outcome == Outcome::kWritten && result.written == std::vector<std::string>{"content_blocking.ads_and_trackers"}, "only the changed key was written: " + result.message);
  const std::string text = Read(w.Settings());
  Check(text.find("ads_and_trackers = false") != std::string::npos && text.find("[content_blocking]") != std::string::npos, "the file has the changed key: " + text);
  Check(text.find("cookie_banners") == std::string::npos, "a value equal to the default is not written");
  Check(text.find("tab_size") == std::string::npos && text.find("[appearance]") == std::string::npos, "no Profile value is written");
  Check(text.find("[peek]") == std::string::npos && text.find("[sidebar]") == std::string::npos, "…no Profile section at all");
  // The backups: a small JSON of the moved keys and their old values; Local State itself is not copied; there was no settings.toml to copy.
  const std::string moved = Read(w.UserData().AppendASCII(kMoved));
  Check(moved.find("crescent.content_blocking.ads_and_trackers") != std::string::npos && moved.find("false") != std::string::npos && moved.find("cookie_banners") == std::string::npos,
        "the moved key and its old value are saved: " + moved);
  Check(!base::PathExists(w.UserData().AppendASCII("Local State.before-settings-toml")), "Local State is not copied whole");
  Check(!base::PathExists(w.Config().AppendASCII(kBefore)), "no settings.toml existed: nothing to copy");
  Check(Read(w.UserData().AppendASCII("Local State")) == kLocalStateText, "the file Local State on disk is not written by the upgrade itself");
  // The marker comes last, in the user data folder and in the config folder.
  Check(base::PathExists(marker) && result.marker_written, "the marker is there");
  Check(marker_existed_at_write->load() == 0, "…and it was made after the file was written, not before");
  Check(base::PathExists(w.Config().AppendASCII(kMarker)), "…also in the config folder, so another data folder that shares it adds nothing");
  // MOVED: the file holds it, and Local State no longer does.
  Check(WaitUntil([&] { return FileSettings::Get().Row(kBlockAds, local.prefs.get()).in_file; }), "the file now sets the key");
  Check(WaitUntil([&] { return local.Saved(kBlockAds) == "(none)" && local.Saved(kBlockBanners) == "true"; }), "Local State's own value for the moved key is cleared (the one at its default stays)");
  Check(!local.Bool(kBlockAds), "the value in use is still the person's (off), now the file's");
  Check(a.Int(kScale) == 0 && a.Saved(kScale) == "0" && a.Int(kPeekSize) == 2, "the Profile is unchanged");
  // Taking the line out gives Crescent's default: no hidden value is left to come back.
  Write(w.Settings(), "# the line is gone\n");
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return local.Bool(kBlockAds); }), "removing the line gives the default (on), not the value from before the move");
  // Once only.
  base::DeleteFile(w.Settings());
  attached.service.ReloadAll();
  Check(WaitUntil([&] { return !FileSettings::Get().Row(kBlockAds, local.prefs.get()).in_file; }), "the person removed the file");
  const FileSettings::UpgradeResult again = Upgrade(w.UserData());
  Check(again.outcome == Outcome::kAlreadyDone && again.written.empty(), "a second run does nothing");
  Settle(base::Milliseconds(300));
  Check(!base::PathExists(w.Settings()), "…and the file stays gone");
}

// The way the browser starts it: asked for before the service has read anything, then started by the service's first look at the file (OnConfigFileChanged).
void UpgradeStartsFromTheFirstLoad() {
  World w;
  PrepareUserData(w);
  LocalState local;
  local.user->SetValue(kBlockAds, base::Value(false), 0);
  FileSettings::Get().ResetForTesting();
  ConfigService service(w.Options());
  FileSettings::Get().Attach(&service);
  local.Open();
  std::optional<FileSettings::UpgradeResult> result;
  FileSettings::Get().StartLocalStateUpgrade(w.UserData(), base::BindLambdaForTesting([&](FileSettings::UpgradeResult r) { result = std::move(r); }));
  Settle(base::Milliseconds(150));
  Check(!result.has_value() && !base::PathExists(w.UserData().AppendASCII(kMarker)), "before the first load it waits (it does not know yet whether the file can be changed)");
  service.Start();
  Check(WaitUntil([&] { return result.has_value(); }), "the first load starts it");
  Check(result && result->outcome == Outcome::kWritten && result->marker_written, "…and it moved the key: " + (result ? result->message : std::string()));
  Check(WaitUntil([&] { return local.Saved(kBlockAds) == "(none)" && !local.Bool(kBlockAds); }), "…cleared from Local State, still off");
  FileSettings::Get().Detach(&service);
}

void UpgradeKeepsAnExistingFile() {
  World w;
  PrepareUserData(w);
  LocalState local;
  local.user->SetValue(kBlockAds, base::Value(false), 0);
  local.user->SetValue(kBlockBanners, base::Value(false), 0);
  const std::string mine =
      "# my own file\n"
      "[appearance]\n"
      "tab_size = \"large\"   # I like them big\n"
      "\n"
      "[content_blocking]\n"
      "cookie_banners = true   # I set this one by hand\n";
  Write(w.Settings(), mine);
  Attached attached(w.Options());
  local.Open();
  const FileSettings::UpgradeResult result = Upgrade(w.UserData());
  Check(result.outcome == Outcome::kWritten && result.written == std::vector<std::string>{"content_blocking.ads_and_trackers"}, "only the key the file does not set is written");
  Check(Read(w.Settings()) ==
            "# my own file\n"
            "[appearance]\n"
            "tab_size = \"large\"   # I like them big\n"
            "\n"
            "[content_blocking]\n"
            "cookie_banners = true   # I set this one by hand\n"
            "ads_and_trackers = false\n",
        "comments and every other byte kept, the person's own cookie_banners not overwritten: " + Read(w.Settings()));
  Check(Read(w.Config().AppendASCII(kBefore)) == mine, "the person's file is copied to settings.toml.before-upgrade before the first write");
  Check(Read(w.Settings().AddExtension(FILE_PATH_LITERAL(".bak"))) == mine, "…and the rolling settings.toml.bak has it too");
  Check(WaitUntil([&] { return !local.Bool(kBlockAds) && local.Bool(kBlockBanners); }), "the file's value for cookie_banners (true) wins over Local State's own (false)");
  Check(WaitUntil([&] { return local.Saved(kBlockAds) == "(none)"; }) && local.Saved(kBlockBanners) == "false", "the moved key is cleared; the one the file already set is left as it was");
}

#if BUILDFLAG(IS_POSIX)
// The history of the config folder lists the upgrade's write as an update, also when an editor's save makes it a second try, and what Settings writes as Settings.
void UpgradeIsAnUpdateInTheHistory() {
  for (const bool twice : {false, true}) {
    World w;
    PrepareUserData(w);
    LocalState local;
    local.user->SetValue(kBlockAds, base::Value(false), 0);
    Write(w.Settings(), "# mine\n");
    const base::FilePath settings = w.Settings();
    auto edits = std::make_shared<std::atomic<int>>(twice ? 1 : 0);
    ConfigServiceOptions options = w.Options();
    options.history_data_folder = w.UserData();
    options.before_replace_for_testing = base::BindLambdaForTesting([edits, settings](int phase) {
      if (phase == 1 && edits->fetch_sub(1) > 0) base::WriteFile(settings, "# mine, saved again\n");
    });
    Attached attached(std::move(options));
    local.Open();
    Check(Upgrade(w.UserData()).outcome == Outcome::kWritten, "the key is moved");
    const crescent::ConfigHistoryRows read = crescent::ReadConfigHistoryRows(w.UserData(), 9);
    std::string sources;
    for (const config::HistoryRow& row : read.rows) sources += row.source + ", ";
    Check(sources == (twice ? "update, a file edit, " : "update, "), std::string("the history says ") + (twice ? "at the second try: " : "at the first try: ") + sources + read.problem);
  }
}
#endif

void UpgradeOfANewInstallWritesNothing() {
  {
  World w;
  PrepareUserData(w);
  LocalState local;  // no user values at all
  Attached attached(w.Options());
  local.Open();
  const FileSettings::UpgradeResult result = Upgrade(w.UserData());
  Check(result.outcome == Outcome::kNothingToWrite && result.written.empty(), "a new install: nothing to write");
  Check(base::PathExists(w.UserData().AppendASCII(kMarker)) && result.marker_written, "…but the marker is set");
  Check(!base::PathExists(w.Settings()) && !base::PathExists(w.Config()), "…no file and no folder is made (not for a marker either)");
  Check(!base::PathExists(w.UserData().AppendASCII(kMoved)), "…and no backup");
  // Later the person changes a switch: the upgrade never looks again.
  local.user->SetValue(kBlockAds, base::Value(false), 0);
  const FileSettings::UpgradeResult again = Upgrade(w.UserData());
  Check(again.outcome == Outcome::kAlreadyDone && !base::PathExists(w.Settings()), "the marker keeps it from running again");
  }
  // A user data directory with no Local State yet: a new install too.
  World v;
  Check(base::CreateDirectory(v.UserData()), "user data dir");
  Attached attached2(v.Options());
  LocalState local2;
  local2.Open();
  Check(Upgrade(v.UserData()).outcome == Outcome::kNothingToWrite, "no Local State file, no values: nothing to write");
}

void UpgradeNeverWritesAFileThatCannotBeChanged() {
  // permanent: the refusal stays, so the marker is set. Not permanent: the next launch tries again.
  struct Scenario { const char* name; int kind; bool permanent; };
  const Scenario scenarios[] = {
#if BUILDFLAG(IS_POSIX)
      {"a symbolic link", 0, true}, {"a read-only file", 1, true}, {"a linked config folder", 4, true},
#endif
      {"a broken file", 2, false}, {"no config folder", 3, false}};
  for (const Scenario& scenario : scenarios) {
    World w;
    PrepareUserData(w);
    LocalState local;
    local.user->SetValue(kBlockAds, base::Value(false), 0);
    ConfigServiceOptions options = w.Options();
    std::string expected;
    base::FilePath untouched;
    if (scenario.kind == 0) {
      expected = "# my dotfile\n[sidebar]\nside = \"right\"\n";
      untouched = w.Elsewhere().AppendASCII("settings.toml");
      Write(untouched, expected);
      base::CreateDirectory(w.Config());
#if BUILDFLAG(IS_POSIX)
      Check(base::CreateSymbolicLink(untouched, w.Settings()), "make the link");
#endif
    } else if (scenario.kind == 1) {
      expected = "# read only\n";
      untouched = w.Settings();
      Write(untouched, expected);
#if BUILDFLAG(IS_POSIX)
      chmod(untouched.value().c_str(), 0444);
#endif
    } else if (scenario.kind == 2) {
      expected = "[appearance\ntab_size = \n";
      untouched = w.Settings();
      Write(untouched, expected);
    } else if (scenario.kind == 3) {
      options.config_folder = base::FilePath();
      options.folder_error = "no HOME";
    } else {
      // The folder itself is a link into the person's dotfiles (a folded GNU Stow folder): nothing is written into it, not even a marker.
      expected = "# my stowed file\n";
      untouched = w.Elsewhere().AppendASCII("settings.toml");
      Write(untouched, expected);
      base::CreateDirectory(w.Config().DirName());
#if BUILDFLAG(IS_POSIX)
      Check(base::CreateSymbolicLink(w.Elsewhere(), w.Config()), "link the folder");
#endif
    }
    Attached attached(std::move(options));
    local.Open();
    const FileSettings::UpgradeResult result = Upgrade(w.UserData());
    const std::string label = scenario.name;
    Check(result.outcome == Outcome::kSkipped && result.written.empty() && !result.message.empty(), label + ": nothing written, and it says why: " + result.message);
    if (!untouched.empty()) Check(Read(untouched) == expected, label + ": the file is byte for byte as it was");
    if (scenario.kind != 3 && scenario.kind != 4) Check(!base::PathExists(w.Settings().AddExtension(FILE_PATH_LITERAL(".bak"))), label + ": no backup of it was made either");
    Check(!base::PathExists(w.UserData().AppendASCII(kMoved)) && !base::PathExists(w.Config().AppendASCII(kBefore)), label + ": nothing was moved, so nothing was saved");
    Check(base::PathExists(w.UserData().AppendASCII(kMarker)) == scenario.permanent && result.marker_written == scenario.permanent,
          label + (scenario.permanent ? ": the marker is set, so it is not tried again" : ": no marker, so the next launch tries again"));
    if (scenario.kind == 4) Check(!base::PathExists(w.Elsewhere().AppendASCII(kMarker)), label + ": no marker was written through the link");
    Check(!local.Bool(kBlockAds) && local.Saved(kBlockAds) == "false", label + ": the person's setting still applies from Local State, which still holds it");
#if BUILDFLAG(IS_POSIX)
    if (scenario.kind == 1) chmod(untouched.value().c_str(), 0644);
#endif
    if (scenario.kind == 0) {
      // The link is replaced by a plain file later: the upgrade does not come back for it.
      base::DeleteFile(w.Settings());
      attached.service.ReloadAll();
      attached.ReadNow();
      Check(Upgrade(w.UserData()).outcome == Outcome::kAlreadyDone && !base::PathExists(w.Settings()), label + ": a second run does nothing");
    }
    if (scenario.kind == 2) {
      // The person fixes the file: the next launch (here, the next start of the upgrade) moves the key.
      Write(w.Settings(), "# fixed\n");
      attached.service.ReloadAll();
      Check(WaitUntil([&] { const auto* st = attached.service.status(config::kSettingsFileName); return st && st->state == config::FileState::kOk; }), "the file reads again");
      const FileSettings::UpgradeResult retry = Upgrade(w.UserData());
      Check(retry.outcome == Outcome::kWritten && retry.marker_written && Read(w.Settings()).find("ads_and_trackers = false") != std::string::npos, label + ": the retry moves the key: " + retry.message);
      Check(WaitUntil([&] { return local.Saved(kBlockAds) == "(none)"; }), label + ": …and clears it from Local State");
    }
  }
}

void UpgradeStopsWhenItCannotRecordItself() {
  {  // the old values cannot be saved (no user data folder): nothing is written, no marker
    World w;
    LocalState local;
    local.user->SetValue(kBlockAds, base::Value(false), 0);
    Attached attached(w.Options());
    local.Open();
    const FileSettings::UpgradeResult result = Upgrade(w.UserData().AppendASCII("not/there"));
    Check(result.outcome == Outcome::kSkipped && !result.message.empty() && !result.marker_written, "no backup, no upgrade: " + result.message);
    Check(!base::PathExists(w.Settings()), "…and nothing was written");
    Check(local.Saved(kBlockAds) == "false", "…and Local State still has the value");
  }
  {  // a marker from an earlier run
    World w;
    PrepareUserData(w);
    Write(w.UserData().AppendASCII(kMarker), "left by an earlier run\n");
    LocalState local;
    local.user->SetValue(kBlockAds, base::Value(false), 0);
    Attached attached(w.Options());
    local.Open();
    Check(Upgrade(w.UserData()).outcome == Outcome::kAlreadyDone && !base::PathExists(w.Settings()), "a marker from an earlier run: nothing is written");
  }
  {  // an older copy of the person's settings.toml is kept
    World w;
    PrepareUserData(w);
    Write(w.Config().AppendASCII(kBefore), "the older copy\n");
    Write(w.Settings(), "# now\n");
    LocalState local;
    local.user->SetValue(kBlockAds, base::Value(false), 0);
    Attached attached(w.Options());
    local.Open();
    Check(Upgrade(w.UserData()).outcome == Outcome::kWritten, "written");
    Check(Read(w.Config().AppendASCII(kBefore)) == "the older copy\n", "a copy that was already there is kept");
  }
  {  // a quit in the middle: the file holds the value but Local State was not cleared, and no marker was made. The retry clears it, and writes nothing again.
    World w;
    PrepareUserData(w);
    Write(w.Settings(), "[content_blocking]\nads_and_trackers = false\n");
    LocalState local;
    local.user->SetValue(kBlockAds, base::Value(false), 0);
    Attached attached(w.Options());
    local.Open();
    const std::string before = Read(w.Settings());
    const FileSettings::UpgradeResult result = Upgrade(w.UserData());
    Check(result.outcome == Outcome::kNothingToWrite && result.marker_written, "the retry finds nothing left to write");
    Check(local.Saved(kBlockAds) == "(none)" && !local.Bool(kBlockAds) && Read(w.Settings()) == before, "…clears the duplicate from Local State, and leaves the file as it is");
  }
  {  // without a Local State given to the layer, there is nothing to look at
    World w;
    PrepareUserData(w);
    Attached attached(w.Options());
    Check(Upgrade(w.UserData()).outcome == Outcome::kSkipped, "no Local State: skipped");
    Check(!base::PathExists(w.UserData().AppendASCII(kMarker)), "…and no marker (the upgrade did not run)");
  }
  {  // Detach lets go of Local State even when no service was attached
    World w;
    PrepareUserData(w);
    LocalState local;
    local.user->SetValue(kBlockAds, base::Value(false), 0);
    FileSettings::Get().ResetForTesting();
    local.Open();  // Local State is given to the layer; no service is attached
    FileSettings::Get().Detach(nullptr);
    Check(Upgrade(w.UserData()).outcome == Outcome::kSkipped, "after Detach there is no Local State to look at, whether or not a service was attached");
  }
}

// A second data directory that shares the config folder adds no key: the first one's marker is in the folder.
void SecondDataDirectoryAddsNothing() {
  World w;
  PrepareUserData(w);
  {
    LocalState local;
    local.user->SetValue(kBlockAds, base::Value(false), 0);
    Attached attached(w.Options());
    local.Open();
    Check(Upgrade(w.UserData()).outcome == Outcome::kWritten, "the first data directory moves its key");
  }
  const std::string after_first = Read(w.Settings());
  const base::FilePath second = w.dir.GetPath().AppendASCII("second-user-data");
  Check(base::CreateDirectory(second), "second data dir");
  LocalState other;
  other.user->SetValue(kBlockBanners, base::Value(false), 0);
  Attached attached(w.Options());
  other.Open();
  const FileSettings::UpgradeResult result = Upgrade(second);
  Check(result.outcome == Outcome::kAlreadyDone && Read(w.Settings()) == after_first, "the second one finds the folder's marker and adds no key");
  Check(other.Saved(kBlockBanners) == "false" && !base::PathExists(second.AppendASCII(kMarker)), "…its own Local State is left as it was");
}

// Which runs may upgrade: the person's real browser only.
void UpgradeIsForTheRealBrowser() {
  Check(crescent::LocalStateUpgradeAllowed(false, false), "no --user-data-dir: the default data directory, the default folder");
  Check(crescent::LocalStateUpgradeAllowed(true, true), "a folder named on purpose, with its own data directory (a test)");
  Check(crescent::LocalStateUpgradeAllowed(true, false), "a folder named on purpose, default data directory");
  Check(!crescent::LocalStateUpgradeAllowed(false, true), "--user-data-dir with the default config folder: never writes that folder");
  // And the log check for a lost hunk of the patch: a browser-wide key in the file with no Local State layer is only reported.
  World w;
  Write(w.Settings(), "[content_blocking]\nads_and_trackers = false\n");
  Attached attached(w.Options());
  FileSettings::Get().CheckLocalStateLayer();
  Check(FileSettings::Get().Sets(kBlockAds), "a browser-wide key is set, with no Local State layer: reported in the log, nothing breaks");
}

}  // namespace

// ---- crescent.config_sync (config_link_prefs.h): the link of the config folder, with three answers ----
void ConfigLinkPrefHasThreeAnswers() {
  using Kind = crescent::sync::ConfigOwnerRead::Kind;
  using crescent::sync::ConfigOwner;
  TestingPrefServiceSimple local;
  // A pref that is not registered cannot be read: that is not "absent", which would let a link be adopted over it.
  Check(crescent::ReadConfigLink(&local).kind == Kind::kUnreadable && !crescent::WriteConfigLink(&local, ConfigOwner{"acct", "vault"}), "not registered: unreadable, and nothing is written");
  local.registry()->RegisterDictionaryPref(crescent::kConfigSyncPref);
  Check(std::string_view(crescent::kConfigSyncPref) == "crescent.config_sync", "the pref's name");

  // Absent: nothing stored.
  Check(crescent::ReadConfigLink(&local).kind == Kind::kAbsent, "absent");
  // What is stored is read as it is: no value at all is absent, and anything that is not this shape is not (a value of another type reads as unreadable, never as the default).
  Check(crescent::ReadConfigLinkValue(nullptr).kind == Kind::kAbsent, "no stored value is absent");
  for (const base::Value& other : {base::Value("text"), base::Value(1), base::Value(true), base::Value(base::ListValue()), base::Value(base::DictValue())}) {
    Check(crescent::ReadConfigLinkValue(&other).kind == Kind::kUnreadable, "a stored value that is not a dictionary (or is an empty one) is unreadable, not absent");
  }

  // Present: exactly this shape, written whole.
  Check(crescent::WriteConfigLink(&local, ConfigOwner{"acct-1", "vault-1"}), "written");
  crescent::sync::ConfigOwnerRead read = crescent::ReadConfigLink(&local);
  Check(read.kind == Kind::kPresent && read.owner == (ConfigOwner{"acct-1", "vault-1"}) && !read.newer, "present, and read back");
  const base::DictValue& stored = local.GetDict(crescent::kConfigSyncPref);
  Check(stored.size() == 2 && stored.FindInt("v") == 1 && stored.FindDict("owner") && stored.FindDict("owner")->size() == 2, "as {v, owner{account, vault}} and nothing else");
  Check(crescent::WriteConfigLink(&local, ConfigOwner{"", "vault-1"}) && crescent::ReadConfigLink(&local).owner == (ConfigOwner{"", "vault-1"}), "an empty account is written and read");
  Check(!crescent::WriteConfigLink(&local, ConfigOwner{"acct-1", ""}) && crescent::ReadConfigLink(&local).owner == (ConfigOwner{"", "vault-1"}), "an owner with no vault is never written");


  // Unreadable: anything else. Never absent.
  const base::DictValue good = base::DictValue().Set("account", "a").Set("vault", "v");
  struct Case {
    const char* what;
    base::DictValue dict;
    bool newer;
  };
  std::vector<Case> cases;
  cases.push_back({"a later format", base::DictValue().Set("v", 2).Set("owner", good.Clone()), true});
  cases.push_back({"a much later format with another shape", base::DictValue().Set("v", 9).Set("x", true), true});
  cases.push_back({"version 0", base::DictValue().Set("v", 0).Set("owner", good.Clone()), false});
  cases.push_back({"a version that is text", base::DictValue().Set("v", "1").Set("owner", good.Clone()), false});
  cases.push_back({"no version", base::DictValue().Set("owner", good.Clone()), false});
  cases.push_back({"no owner", base::DictValue().Set("v", 1), false});
  cases.push_back({"an owner that is text", base::DictValue().Set("v", 1).Set("owner", "a"), false});
  cases.push_back({"no vault", base::DictValue().Set("v", 1).Set("owner", base::DictValue().Set("account", "a")), false});
  cases.push_back({"an empty vault", base::DictValue().Set("v", 1).Set("owner", base::DictValue().Set("account", "a").Set("vault", "")), false});
  cases.push_back({"no account", base::DictValue().Set("v", 1).Set("owner", base::DictValue().Set("vault", "v")), false});
  cases.push_back({"an account that is a number", base::DictValue().Set("v", 1).Set("owner", base::DictValue().Set("account", 1).Set("vault", "v")), false});
  cases.push_back({"a vault that is a number", base::DictValue().Set("v", 1).Set("owner", base::DictValue().Set("account", "a").Set("vault", 1)), false});
  cases.push_back({"an extra member in the owner", base::DictValue().Set("v", 1).Set("owner", base::DictValue().Set("account", "a").Set("vault", "v").Set("email", "x")), false});
  cases.push_back({"an extra member beside it", base::DictValue().Set("v", 1).Set("owner", good.Clone()).Set("x", 1), false});
  cases.push_back({"something else entirely", base::DictValue().Set("x", 1), false});
  cases.push_back({"a hold member that is true (no build writes one: a return resumes with no deletion without it)", base::DictValue().Set("v", 1).Set("owner", good.Clone()).Set("hold", true), false});
  cases.push_back({"a hold member that is false (no build writes one)", base::DictValue().Set("v", 1).Set("owner", good.Clone()).Set("hold", false), false});
  cases.push_back({"a hold member that is text", base::DictValue().Set("v", 1).Set("owner", good.Clone()).Set("hold", "true"), false});
  cases.push_back({"a hold member (no build writes one) and something else", base::DictValue().Set("v", 1).Set("owner", good.Clone()).Set("hold", true).Set("x", 1), false});
  for (const Case& c : cases) {
    local.SetDict(crescent::kConfigSyncPref, c.dict.Clone());
    read = crescent::ReadConfigLink(&local);
    Check(read.kind == Kind::kUnreadable && read.newer == c.newer, std::string("unreadable, not absent: ") + c.what);
  }
  // The same through the production reader, with the value stored raw in the user store the way a hand-edited Local State holds it: whatever its type, it is unreadable,
  // never the registered default (which would be "absent" and let a link be adopted over it).
  {
    std::vector<std::pair<const char*, base::Value>> raw;
    raw.emplace_back("text", base::Value("text"));
    raw.emplace_back("an integer", base::Value(7));
    raw.emplace_back("a boolean", base::Value(true));
    raw.emplace_back("a number", base::Value(1.5));
    raw.emplace_back("a list", base::Value(base::ListValue()));
    raw.emplace_back("nothing (null)", base::Value());
    for (auto& [what, value] : raw) {
      local.SetUserPref(crescent::kConfigSyncPref, value.Clone());
      read = crescent::ReadConfigLink(&local);
      Check(read.kind == Kind::kUnreadable && !read.newer, std::string("stored raw, ReadConfigLink: unreadable, not absent: ") + what);
    }
    local.SetUserPref(crescent::kConfigSyncPref, base::DictValue());
    Check(crescent::ReadConfigLink(&local).kind == Kind::kUnreadable, "stored raw, an empty dictionary: unreadable");
    local.RemoveUserPref(crescent::kConfigSyncPref);
    Check(crescent::ReadConfigLink(&local).kind == Kind::kAbsent, "and with nothing stored: absent");
  }

  // Local State that was not read is not "no link": waiting, a read error and a read-only store are unreadable; a store that was just created (a fresh install) is read as it is.
  {
    Check(crescent::ConfigLinkStoreUsable(PrefService::INITIALIZATION_STATUS_SUCCESS, false), "a store that was read");
    Check(crescent::ConfigLinkStoreUsable(PrefService::INITIALIZATION_STATUS_CREATED_NEW_PREF_STORE, false), "a store that was created: a fresh install adopts as before");
    Check(!crescent::ConfigLinkStoreUsable(PrefService::INITIALIZATION_STATUS_WAITING, false), "a store still being read");
    Check(!crescent::ConfigLinkStoreUsable(PrefService::INITIALIZATION_STATUS_ERROR, false), "a store that failed to read");
    Check(!crescent::ConfigLinkStoreUsable(PrefService::INITIALIZATION_STATUS_SUCCESS, true), "a read-only store");
    Check(!crescent::ConfigLinkStoreUsable(PrefService::INITIALIZATION_STATUS_CREATED_NEW_PREF_STORE, true), "a read-only store that was created");
    // And through the production reader on a real pref service: a store that is read-only reads as unreadable, and the same store is readable again when it is not.
    Check(crescent::WriteConfigLink(&local, ConfigOwner{"acct-r", "vault-r"}), "a link is written");
    local.user_prefs_store()->set_read_only(true);
    Check(crescent::ReadConfigLink(&local).kind == Kind::kUnreadable, "read-only Local State: unreadable, though a link is in it");
    local.user_prefs_store()->set_read_only(false);
    Check(crescent::ReadConfigLink(&local).kind == Kind::kPresent, "and readable when it is not");
    // Finding 5 of the third review: the Move's write is tried only into a store that was read and can be written. A writable store that reports an initialization failure reads
    // as unreadable, so a Move written into it would report success and the next gate would offer the question again.
    const ConfigOwner owner{"acct-m", "vault-m"};
    Check(crescent::ConfigLinkMayBeWritten(&local, owner), "a store that was read: the Move may write");
    Check(!crescent::ConfigLinkMayBeWritten(nullptr, owner), "no Local State: nothing to write");
    Check(!crescent::ConfigLinkMayBeWritten(&local, ConfigOwner{"acct-m", ""}), "an owner with no vault is never written");
    local.user_prefs_store()->set_read_only(true);
    Check(!crescent::ConfigLinkMayBeWritten(&local, owner), "a read-only store");
    local.user_prefs_store()->set_read_only(false);
    local.user_prefs_store()->set_read_error(PersistentPrefStore::PREF_READ_ERROR_JSON_PARSE);
    Check(local.GetInitializationStatus() == PrefService::INITIALIZATION_STATUS_ERROR && !local.ReadOnly(), "a writable store that failed to read reports an initialization failure");
    Check(crescent::ReadConfigLink(&local).kind == Kind::kUnreadable, "which reads as unreadable");
    Check(!crescent::ConfigLinkMayBeWritten(&local, owner), "and the Move writes nothing into it");
    local.user_prefs_store()->set_read_error(PersistentPrefStore::PREF_READ_ERROR_NO_FILE);
    Check(crescent::ConfigLinkMayBeWritten(&local, owner), "a store that was created (a fresh install) may be written");
    local.user_prefs_store()->set_read_error(PersistentPrefStore::PREF_READ_ERROR_NONE);
  }
  // Only the person's own choice writes over it, and it takes the whole dictionary.
  local.SetDict(crescent::kConfigSyncPref, base::DictValue().Set("v", 9).Set("x", true));
  Check(crescent::WriteConfigLink(&local, ConfigOwner{"acct-2", "vault-2"}) && crescent::ReadConfigLink(&local).owner == (ConfigOwner{"acct-2", "vault-2"}) &&
            local.GetDict(crescent::kConfigSyncPref).size() == 2,
        "a write replaces the whole dictionary");
  // No email and no token is ever in it.
  Check(base::WriteJson(local.GetDict(crescent::kConfigSyncPref)).value_or("").find("@") == std::string::npos, "no email address");
}

int main(int argc, char** argv) {
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(300));
    fprintf(stderr, "FAIL the smoke did not finish in 300 seconds (a hang)\n");
    fflush(stderr);
    _exit(3);
  }).detach();
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  TestTimeouts::Initialize();
  crescent::LoadShippedThemesForTesting();  // the names, shades and defaults the browser reads at startup
  ShippedDefaults() = base::CommandLine::ForCurrentProcess()->GetSwitchValuePath("shipped-defaults");
  base::test::TaskEnvironment task_environment;
  WordsReachEveryProfile();
  RemovingAKeyRestoresEachProfile();
  EditsAreLive();
  SettingsWritesExactlyOneKey();
  NoFileIsMadeForAProfileSetting();
  FilesThatCannotBeChanged();
  BadValuesAreWarnings();
  ShippedDefaultSetsNothing();
  LayerDetails();
  MapMatchesBrowserConstants();
  IncognitoFollowsTheFile();
  SharedMetricsFollowTheFrontProfile();
  ChangeRetryIsRoutedAgain();
  ExportAndImportUseTheProfilesOwnValue();
  NewKeysReachEveryProfile();
  NewKeysRemovalAndLiveEdits();
  NewKeysSettingsWriteBack();
  NewKeysBadValuesAreWarnings();
  LocalStateDefaults();
  LocalStateLayer();
  BrowserWideChangeCreatesTheFile();
  ControlledSettingsStayLocked();
  UnknownPrivateEngineNote();
  UpgradeMovesOnlyChangedPrefs();
  UpgradeStartsFromTheFirstLoad();
  UpgradeKeepsAnExistingFile();
#if BUILDFLAG(IS_POSIX)
  UpgradeIsAnUpdateInTheHistory();
#endif
  UpgradeOfANewInstallWritesNothing();
  UpgradeNeverWritesAFileThatCannotBeChanged();
  UpgradeStopsWhenItCannotRecordItself();
  SecondDataDirectoryAddsNothing();
  UpgradeIsForTheRealBrowser();
  ConfigLinkPrefHasThreeAnswers();
  FileSettings::Get().ResetForTesting();
  printf("file settings: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
