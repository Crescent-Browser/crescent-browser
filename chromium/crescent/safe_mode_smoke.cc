// Copyright 2026 Crescent Authors. MIT License.
// Safe mode on a real file system (crescent/safe_mode.h): the marker's life, the count, --user-data-dir, the switch, and a folder that is not read.
// Every folder is temporary. Nothing here touches a home directory or a real profile.
#include <stdio.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/environment.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/json/json_reader.h"
#include "base/metrics/histogram_functions.h"
#include "base/no_destructor.h"
#include "base/run_loop.h"
#include "base/task/single_thread_task_runner.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/threading/platform_thread.h"
#include "base/time/time.h"
#include "base/values.h"
#include "build/build_config.h"
#include "components/prefs/in_memory_pref_store.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/pref_service_factory.h"
#include "components/prefs/testing_pref_store.h"
#include "crescent/config_service.h"
#include "crescent/content_blocking_prefs.h"
#include "crescent/file_settings.h"
#include "crescent/hook_events.h"
#include "crescent/link_file_routes.h"
#include "crescent/safe_mode.h"
#include "crescent/theme_test_support.h"
#include "crescent/themes.h"
#include "crescent/workspace_prefs.h"

#if !BUILDFLAG(IS_WIN)
#include <sys/stat.h>
#include <unistd.h>

#include "base/task/thread_pool/thread_pool_instance.h"
#endif

namespace {

#if !BUILDFLAG(IS_WIN)

using crescent::ConfigService;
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

void CheckEq(const std::string& got, const std::string& want, const std::string& what) {
  Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\"");
}

void Settle(base::TimeDelta how_long) {
  base::RunLoop loop;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), how_long);
  loop.Run();
}

template <typename Condition>
bool WaitUntil(Condition condition, base::TimeDelta timeout = base::Seconds(20)) {
  const base::TimeTicks deadline = base::TimeTicks::Now() + timeout;
  while (!condition()) {
    if (base::TimeTicks::Now() > deadline) return false;
    Settle(base::Milliseconds(20));
  }
  return true;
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

struct World {
  base::ScopedTempDir dir;
  World() { Check(dir.CreateUniqueTempDir(), "a temporary folder"); }
  base::FilePath Root() const { return dir.GetPath(); }
  base::FilePath Config() const { return Root().AppendASCII("config"); }
  base::FilePath UserData() const { return Root().AppendASCII("user-data"); }
  base::FilePath Marker() const { return crescent::StartStateFile(UserData()); }
  base::FilePath Status() const { return UserData().AppendASCII("config-status.json"); }
  base::FilePath Stamp() const { return Root().AppendASCII("hook-ran"); }
};

struct Flags {
  bool user_data_dir = true;
  bool safe_switch = false;
  bool option = false;
  std::string environment;            // empty: unset. Otherwise CRESCENT_SAFE_MODE is set to this.
  std::string environment_lowercase;  // the same for crescent_safe_mode, which Chromium's environment reader takes as the same variable
  std::optional<int> forced;
  bool normal_restart = false;        // --crescent-normal-restart, as Restart Normally passes it
  bool keep_command_line = false;     // the command line and environment as the last run left them: what a restart carries over
  bool make_config = true;            // make the config folder first
  bool reset_file_settings = true;    // false: a Local State layer made before this start stays (the browser makes Local State's first)
  base::TimeDelta reset_delay = base::Hours(1);
  base::FilePath config;              // the config folder named on the command line; empty: world.Config()
  std::string home;                   // HOME for this run; empty: as the test process has it
};

// HOME as the test process had it, put back by Stop.
std::optional<std::string>& SavedHome() {
  static base::NoDestructor<std::optional<std::string>> saved;
  return *saved;
}

void Start(const World& world, const Flags& flags) {
  crescent::SetSafeModeResetDelayForTesting(flags.reset_delay);
  crescent::SetOptionKeyHeldForTesting(flags.option);
  base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  command_line->RemoveSwitch("user-data-dir");
  command_line->RemoveSwitch(crescent::kConfigDirSwitch);
  auto environment = base::Environment::Create();
  environment->UnSetVar(crescent::kConfigDirEnvironment);
  if (!flags.home.empty()) {
    if (!SavedHome().has_value()) SavedHome() = environment->GetVar("HOME").value_or(std::string());
    environment->SetVar("HOME", flags.home);
  }
  if (!flags.keep_command_line) {
    command_line->RemoveSwitch(crescent::kSafeModeSwitch);
    command_line->RemoveSwitch(crescent::kSafeModeEarlyExitsSwitch);
    command_line->RemoveSwitch(crescent::kNormalRestartSwitch);
    // Both spellings, by name here: the helper under test is not what cleans up after itself.
    environment->UnSetVar(crescent::kSafeModeEnvironment);
    environment->UnSetVar(crescent::kSafeModeEnvironmentLowercase);
  }
  if (!flags.environment.empty()) environment->SetVar(crescent::kSafeModeEnvironment, flags.environment);
  if (!flags.environment_lowercase.empty()) environment->SetVar(crescent::kSafeModeEnvironmentLowercase, flags.environment_lowercase);
  if (flags.user_data_dir) command_line->AppendSwitchPath("user-data-dir", world.UserData());
  if (flags.safe_switch) command_line->AppendSwitch(crescent::kSafeModeSwitch);
  if (flags.normal_restart) command_line->AppendSwitch(crescent::kNormalRestartSwitch);
  if (flags.forced.has_value()) command_line->AppendSwitchASCII(crescent::kSafeModeEarlyExitsSwitch, std::to_string(*flags.forced));
  const base::FilePath config = flags.config.empty() ? world.Config() : flags.config;
  command_line->AppendSwitchPath(crescent::kConfigDirSwitch, config);
  if (flags.make_config) base::CreateDirectory(config);
  base::CreateDirectory(world.UserData());
  if (flags.reset_file_settings) crescent::FileSettings::Get().ResetForTesting();
  crescent::LinkFileRoutes::Get().ResetForTesting();
  ConfigService::StartBrowserService(world.UserData());
}

void Stop() {
  if (ConfigService::Get()) ConfigService::StopBrowserService();
  crescent::SetOptionKeyHeldForTesting(false);
  auto environment = base::Environment::Create();
  environment->UnSetVar(crescent::kSafeModeEnvironment);
  environment->UnSetVar(crescent::kSafeModeEnvironmentLowercase);
  if (SavedHome().has_value()) {
    if (SavedHome()->empty()) {
      environment->UnSetVar("HOME");
    } else {
      environment->SetVar("HOME", *SavedHome());
    }
    SavedHome().reset();
  }
  base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  command_line->RemoveSwitch(crescent::kSafeModeSwitch);
  command_line->RemoveSwitch(crescent::kSafeModeEarlyExitsSwitch);
  command_line->RemoveSwitch(crescent::kNormalRestartSwitch);
  command_line->RemoveSwitch("user-data-dir");
  Settle(base::Milliseconds(50));
}

// Chromium's restart-last-session preference as the browser has it in Local State: chrome::AttemptRestart sets it, and a cancelled restart clears it
// (browser_shutdown::SetTryingToQuit(false)). The tests play both parts.
constexpr char kRestartPref[] = "browser.restart_last_session_on_shutdown";

struct RestartPrefs {
  RestartPrefs() {
    auto registry = base::MakeRefCounted<PrefRegistrySimple>();
    registry->RegisterBooleanPref(kRestartPref, false);
    PrefServiceFactory factory;
    factory.set_user_prefs(base::MakeRefCounted<InMemoryPrefStore>());
    prefs = factory.Create(registry);
  }
  void AttemptRestart() { prefs->SetBoolean(kRestartPref, true); }
  void CancelRestart() { prefs->ClearPref(kRestartPref); }
  std::unique_ptr<PrefService> prefs;
};

const char kSettings[] = "[appearance]\ntab_size = \"large\"\n";

bool SettingApplied() {
  const auto& values = crescent::FileSettings::Get().values();
  return values.find("crescent.appearance.tab_scale") != values.end();
}

void MarkerLife() {
  World world;
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  Flags flags;
  flags.user_data_dir = false;  // the person's own browser: --user-data-dir would leave the marker alone
  Start(world, flags);
  CheckEq(Read(world.Marker()), "{\"earlyExits\": 1}\n", "a first start writes 1 and flushes it");
  Check(!crescent::SafeModeNow().on && SettingApplied(), "one early exit still reads the folder");
  Check(crescent::SafeModeNow().early_exits == 0, "the crash note's count: no early stop before a first start");
  Stop();
  CheckEq(Read(world.Marker()), "{\"earlyExits\": 0}\n", "a clean quit resets the count");

  Check(Write(world.Marker(), "{\"earlyExits\": 1}\n"), "the marker is put back to 1");
  Start(world, flags);
  CheckEq(Read(world.Marker()), "{\"earlyExits\": 2}\n", "the next start writes 2");
  Check(!crescent::SafeModeNow().on, "a count of 1 did not start safe mode");
  Check(crescent::SafeModeNow().early_exits == 1, "the crash note's count is what was read, and not what was written");
  Stop();
  CheckEq(Read(world.Marker()), "{\"earlyExits\": 0}\n", "that quit resets it too");
}

// What Chromium counted about its record of the last run, for the crash note: read at the start, and kept.
void LastRunRecord() {
  World world;
  Start(world, Flags());
  Check(!crescent::SafeModeNow().last_run_on_record, "no count: the last run is not on record");
  Stop();
  base::UmaHistogramExactLinear(crescent::kLastRunRecordHistogram, crescent::kLastRunRecordRead + 1, 5);
  Start(world, Flags());
  Check(!crescent::SafeModeNow().last_run_on_record, "a record that could not be read is none");
  base::UmaHistogramExactLinear(crescent::kLastRunRecordHistogram, crescent::kLastRunRecordRead, 5);
  Check(!crescent::SafeModeNow().last_run_on_record, "the answer of the start is kept");
  Stop();
  Start(world, Flags());
  Check(crescent::SafeModeNow().last_run_on_record, "a record that was read");
  Stop();
}

// A copy of the browser started with --user-data-dir neither reads nor writes the marker: its starts are not counted against the folder, and a count that folder
// already holds is not spent by the copy either.
void UserDataDirNeverTouchesTheMarker() {
  World world;
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  Check(Write(world.Marker(), "{\"earlyExits\": 2}\n"), "the marker already reads 2");
  Flags copy;
  copy.user_data_dir = true;
  Start(world, copy);
  Check(!crescent::SafeModeNow().on && ConfigService::Get()->config_folder() == world.Config(), "--user-data-dir alone does not start safe mode");
  Check(SettingApplied(), "the folder is still read");
  Check(!crescent::SafeModeNow().early_exits, "a copy's early stops are not counted, so the crash note does not know them");
  CheckEq(Read(world.Marker()), "{\"earlyExits\": 2}\n", "the copy did not read the count and did not write one");
  CheckEq(Read(world.Config().AppendASCII("settings.toml")), kSettings, "the file is unchanged");
  Stop();
  CheckEq(Read(world.Marker()), "{\"earlyExits\": 2}\n", "the copy's quit did not reset it either");

  // The same data folder, opened later without the switch, is the person's own browser: it reads the 2 the copy left alone.
  Flags own;
  own.user_data_dir = false;
  Start(world, own);
  Check(crescent::SafeModeNow().on && crescent::SafeModeNow().reason == config::SafeModeReason::kEarlyExits, "without --user-data-dir the folder's own count applies");
  Stop();

  // No marker at all: the copy does not make one, however many times it starts.
  World fresh;
  Write(fresh.Config().AppendASCII("settings.toml"), kSettings);
  for (int i = 0; i < 3; ++i) {
    Start(fresh, copy);
    Check(!base::PathExists(fresh.Marker()), "a copy's start does not make a marker");
    Stop();
  }
  Check(!base::PathExists(fresh.Marker()), "nor does its quit");
  // Three starts of the copy are not three early exits of the folder.
  Start(fresh, own);
  Check(!crescent::SafeModeNow().on && SettingApplied(), "the folder's next start without the switch is an ordinary one");
  CheckEq(Read(fresh.Marker()), "{\"earlyExits\": 1}\n", "and counts as the first");
  Stop();
}

void TwoEarlyExits() {
  World world;
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  Check(Write(world.Marker(), "{\"earlyExits\": 2}\n"), "two early exits are on disk");
  Flags flags;
  flags.user_data_dir = false;
  Start(world, flags);
  Check(crescent::SafeModeNow().on && crescent::SafeModeNow().reason == config::SafeModeReason::kEarlyExits, "reading 2 without --user-data-dir starts safe mode");
  Check(crescent::SafeModeNow().early_exits == 2, "the crash note's count in safe mode");
  Check(ConfigService::Get()->config_folder().empty(), "the folder is not used");
  CheckEq(ConfigService::Get()->folder_error(), std::string(config::kSafeModeFolderError), "the folder error");
  Check(!SettingApplied(), "the file's setting is not applied");
  CheckEq(Read(world.Config().AppendASCII("settings.toml")), kSettings, "the file is unchanged");
  CheckEq(Read(world.Marker()), "{\"earlyExits\": 0}\n", "the safe-mode start resets the count");
  Stop();
}

void ForcedCount() {
  World world;
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  Flags flags;
  flags.user_data_dir = true;
  flags.forced = 2;
  Start(world, flags);
  Check(crescent::SafeModeNow().on && crescent::SafeModeNow().reason == config::SafeModeReason::kEarlyExits,
        "--crescent-safe-mode-early-exits-for-testing=2 starts safe mode with --user-data-dir");
  Check(!SettingApplied() && ConfigService::Get()->config_folder().empty(), "the forced count skips the folder");
  CheckEq(Read(world.Marker()), "{\"earlyExits\": 0}\n", "the forced count of 2 resets the marker");
  Stop();
}

void MakeCountedFolder(const World& world) {
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  Write(world.Config().AppendASCII("keybindings.toml"), "# keys\n");
  Write(world.Config().AppendASCII("commands.jsonc"), "{}\n");
  Write(world.Config().AppendASCII("rules.toml"), "# rules\n");
  Write(world.Config().AppendASCII("notes.txt"), "THIS_IS_NOT_PARSED\n");
  Write(world.Config().AppendASCII(".hidden"), "secret\n");
  Write(world.Config().AppendASCII("local/paths.toml"), "[paths]\n");
  // One of the three is a theme that an ordinary start loads (the next start below proves it), so that "not read" has something to show.
  Write(world.Config().AppendASCII("themes/a/crescent.toml"), "name = \"Mine\"\nbase = \"afterglow\"\n");
  base::CreateDirectory(world.Config().AppendASCII("themes/b"));
  base::CreateDirectory(world.Config().AppendASCII("themes/c"));
  base::CreateDirectory(world.Config().AppendASCII("scripts"));
  Write(world.Config().AppendASCII("scripts/one"), "one\n");
  Write(world.Config().AppendASCII("scripts/two"), "two\n");
  Write(world.Config().AppendASCII("modes/focus"), "focus\n");
  const base::FilePath hook = world.Config().AppendASCII("hooks/download-finished");
  Write(hook, "#!/bin/sh\nprintf x > '" + world.Stamp().value() + "'\n");
  base::SetPosixFilePermissions(world.Root(), 0755);
  base::SetPosixFilePermissions(world.Config(), 0755);
  base::SetPosixFilePermissions(world.Config().AppendASCII("hooks"), 0755);
  base::SetPosixFilePermissions(hook, 0755);
}

void SwitchSkipsTheFolder() {
  World world;
  MakeCountedFolder(world);
  const std::string before = Read(world.Config().AppendASCII("settings.toml"));
  Flags flags;
  flags.safe_switch = true;
  Start(world, flags);
  Check(crescent::SafeModeNow().on && crescent::SafeModeNow().reason == config::SafeModeReason::kSwitch, "the switch starts safe mode");
  Check(ConfigService::Get()->config_folder().empty() && ConfigService::Get()->revealed_folder() == world.Config(), "the folder is remembered but not read");
  CheckEq(ConfigService::Get()->folder_error(), std::string(config::kSafeModeFolderError), "folderError is the safe-mode sentence");
  Check(!SettingApplied(), "settings.toml is not applied");
  CheckEq(Read(world.Config().AppendASCII("settings.toml")), before, "settings.toml is unchanged");
  Check(WaitUntil([&] { return ConfigService::Get() && ConfigService::Get()->loaded(); }), "the service still loads the shipped defaults");
  // The shipped defaults are really there (this smoke names the folder they are in), so "defaults only" is a thing that can be told from "nothing".
  int shipped = 0;
  bool afterglow = false;
  bool shipped_error = false;
  for (const config::ThemeStatus& theme : ConfigService::Get()->themes()) {
    if (theme.user) continue;
    ++shipped;
    afterglow = afterglow || theme.id == "afterglow";
    shipped_error = shipped_error || !theme.error.empty();
  }
  Check(shipped >= 5 && afterglow && !shipped_error, "the shipped themes load without an error: " + std::to_string(shipped));
  // Nothing of the person's own was read. Their theme (themes/a) and their setting (tab_size) are each something an ordinary start below does pick up; here the
  // catalog has no theme of theirs, and the merged settings hold no value of theirs.
  Check(crescent::UserThemes().empty(), "no theme of the person's own is loaded");
  const config::Value* merged = ConfigService::Get()->merged(config::kSettingsFileName);
  Check(!merged || !merged->GetString({"appearance", "tab_size"}).has_value(), "the merged settings hold no tab_size from the file");
  Check(crescent::FileSettings::Get().values().find("crescent.appearance.tab_scale") == crescent::FileSettings::Get().values().end(), "and the setting it would change is at its default");
  const std::string status = Read(world.Status());
  std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(status, base::JSON_PARSE_RFC);
  Check(parsed.has_value(), "config-status.json parses");
  if (parsed) {
    Check(status.find("\"folder\": null") != std::string::npos, "folder is null");
    CheckEq(parsed->FindString("folderError") ? *parsed->FindString("folderError") : std::string(), std::string(config::kSafeModeFolderError), "folderError");
    const base::DictValue* safe = parsed->FindDict("safeMode");
    Check(safe && safe->FindBool("on") == true, "safeMode.on");
    Check(safe && safe->FindString("reason") && *safe->FindString("reason") == "switch", "safeMode.reason");
    std::vector<std::string> skipped;
    if (safe && safe->FindList("skipped")) {
      for (const base::Value& item : *safe->FindList("skipped")) {
        if (const std::string* text = item.GetIfString()) skipped.push_back(*text);
      }
    }
    const std::vector<std::string> want = {"commands.jsonc", "keybindings.toml", "local", "notes.txt", "rules.toml", "settings.toml", "3 themes", "1 hook", "2 scripts", "1 mode"};
    std::string listed;
    for (const std::string& item : skipped) {
      if (!listed.empty()) listed += ", ";
      listed += item;
    }
    Check(skipped == want, "skipped names and counts: " + listed);
  }
  crescent::HookEvents::Get().DownloadFinished(config::HookProfile::kRegular, world.Stamp());
  Settle(base::Seconds(1));
  Check(!base::PathExists(world.Stamp()), "no hook ran");
  Stop();
  base::ThreadPoolInstance::Get()->FlushForTesting();

  base::DeleteFile(world.Stamp());
  Flags again;
  Start(world, again);
  Check(!crescent::SafeModeNow().on && SettingApplied(), "the next start reads the folder");
  Check(WaitUntil([&] { return ConfigService::Get() && ConfigService::Get()->loaded(); }), "the ordinary start loads");
  Check(crescent::UserThemes().size() == 1 && crescent::UserThemes()[0].id == "a", "and loads the person's theme, so the safe-mode start above had something to leave out");
  const config::Value* ordinary = ConfigService::Get()->merged(config::kSettingsFileName);
  Check(ordinary && ordinary->GetString({"appearance", "tab_size"}) == std::optional<std::string>("large"), "and the file's tab_size is in the merged settings");
  bool listed = false;
  if (ConfigService* service = ConfigService::Get()) {
    for (const config::HookEventStatus& event : service->hooks_status().events) {
      for (const config::HookEntry& hook : event.hooks) {
        if (hook.path.find("download-finished") == std::string::npos) continue;
        listed = true;
        Check(hook.skipped.empty(), "the hook may run: " + hook.skipped);
      }
    }
  }
  Check(listed, "the hook is listed");
  crescent::HookEvents::Get().DownloadFinished(config::HookProfile::kRegular, world.Stamp());
  Check(WaitUntil([&] { return base::PathExists(world.Stamp()); }), "the same hook runs when safe mode is off");
  Stop();
  base::ThreadPoolInstance::Get()->FlushForTesting();
}

void EnvironmentAndOption() {
  World world;
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  Flags off;
  off.environment = "0";
  Start(world, off);
  Check(!crescent::SafeModeNow().on && SettingApplied(), "CRESCENT_SAFE_MODE=0 does not start safe mode");
  Stop();
  Flags word;
  word.environment = "true";
  Start(world, word);
  Check(!crescent::SafeModeNow().on, "CRESCENT_SAFE_MODE=true does not start safe mode");
  Stop();
  Flags on;
  on.environment = "1";
  Start(world, on);
  Check(crescent::SafeModeNow().on && crescent::SafeModeNow().reason == config::SafeModeReason::kSwitch, "CRESCENT_SAFE_MODE=1 starts safe mode");
  Check(!SettingApplied(), "the environment switch skips the folder");
  Stop();

  Flags option;
  option.option = true;
  Start(world, option);
  Check(crescent::SafeModeNow().on && crescent::SafeModeNow().reason == config::SafeModeReason::kOption, "the Option key starts safe mode");
  CheckEq(crescent::SafeModeNow().sentence,
          "You held the Option key while Crescent started, so it did not read your config folder this time. Your files are unchanged.",
          "the dialog names the Option key");
  Stop();
}

void TimerResets() {
  World world;
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  Flags flags;
  flags.user_data_dir = false;
  flags.reset_delay = base::Milliseconds(200);
  Start(world, flags);
  CheckEq(Read(world.Marker()), "{\"earlyExits\": 1}\n", "the timer has not fired yet");
  Check(WaitUntil([&] { return Read(world.Marker()) == "{\"earlyExits\": 0}\n"; }), "sixty seconds, shortened here, resets the count");
  // The write is flushed to disk, so it is not made on the thread the timer fired on (the UI thread in the browser).
  const base::PlatformThreadId writer = crescent::SafeModeTimerResetThreadForTesting();
  Check(writer != base::kInvalidThreadId, "the reset says which thread wrote it");
  Check(writer != base::PlatformThread::CurrentId(), "the timer's reset is not written on the thread that fired the timer");
  Stop();
  crescent::SetSafeModeResetDelayForTesting(base::Hours(1));
}

// A reset still queued when the browser quits cleanly runs after the quit's 0, and perhaps after the next browser has written its own count: it writes nothing.
void QueuedResetAfterAQuit() {
  World world;
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  Flags flags;
  flags.user_data_dir = false;
  Start(world, flags);
  const int run = crescent::SafeModeMarkerRunForTesting();
  crescent::SafeModeResetForTesting(world.Marker(), run);
  CheckEq(Read(world.Marker()), "{\"earlyExits\": 0}\n", "a reset for the run that is going writes 0");
  Write(world.Marker(), "{\"earlyExits\": 1}\n");
  Stop();
  CheckEq(Read(world.Marker()), "{\"earlyExits\": 0}\n", "the clean quit writes 0");
  Write(world.Marker(), "{\"earlyExits\": 1}\n");  // the next browser's start
  crescent::SafeModeResetForTesting(world.Marker(), run);
  CheckEq(Read(world.Marker()), "{\"earlyExits\": 1}\n", "a reset queued before the quit writes nothing: the next browser's count stands");
}

// ---- A marker that is not a plain file, and a restart that is not safe mode ----

void MarkerThatIsAPipe() {
  World world;
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  base::CreateDirectory(world.UserData());
  // A blocking open of a pipe waits for a writer for ever: the start would hang before the first window. The watchdog in main ends the process if it does.
  Check(::mkfifo(world.Marker().value().c_str(), 0600) == 0, "a pipe where the marker belongs");
  Flags flags;
  flags.user_data_dir = false;
  Start(world, flags);
  Check(!crescent::SafeModeNow().on && SettingApplied(), "a pipe is not a count, and the start did not wait for it");
  Check(!crescent::SafeModeNow().early_exits, "a marker that cannot be read is not a count of 0 for the crash note");
  CheckEq(Read(world.Marker()), "{\"earlyExits\": 1}\n", "the pipe is replaced by a real marker");
  Stop();
}

void MarkerThatIsALink() {
  World world;
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  base::CreateDirectory(world.UserData());
  // Another file holds a valid count of 2. Reading it through a link would start safe mode for a reason that is not this computer's.
  const base::FilePath other = world.Root().AppendASCII("other-marker");
  Check(Write(other, "{\"earlyExits\": 2}\n"), "another file holds a count of 2");
  Check(base::CreateSymbolicLink(other, world.Marker()), "the marker's name is a link to it");
  Flags flags;
  flags.user_data_dir = false;
  Start(world, flags);
  Check(!crescent::SafeModeNow().on && SettingApplied(), "a link is not followed to read a count");
  CheckEq(Read(other), "{\"earlyExits\": 2}\n", "the file it led to is not written either");
  CheckEq(Read(world.Marker()), "{\"earlyExits\": 1}\n", "the link is replaced by a real marker");
  Check(!base::IsLink(world.Marker()), "the marker is a plain file again");
  Stop();
}

void LowercaseEnvironment() {
  World world;
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  // Chromium's reader takes crescent_safe_mode as CRESCENT_SAFE_MODE, so it starts safe mode...
  Flags flags;
  flags.environment_lowercase = "1";
  Start(world, flags);
  Check(crescent::SafeModeNow().on && crescent::SafeModeNow().reason == config::SafeModeReason::kSwitch, "crescent_safe_mode=1 starts safe mode");
  auto environment = base::Environment::Create();
  Check(crescent::SafeModeEnvironmentRequested(environment.get()), "the helper reads the lowercase spelling");
  environment->UnSetVar(crescent::kSafeModeEnvironmentLowercase);
  Check(!crescent::SafeModeEnvironmentRequested(environment.get()), "and neither spelling is a request once it is gone");
  environment->SetVar(crescent::kSafeModeEnvironment, "1");
  Check(crescent::SafeModeEnvironmentRequested(environment.get()), "the helper reads the uppercase spelling");
  environment->SetVar(crescent::kSafeModeEnvironment, "yes");
  Check(!crescent::SafeModeEnvironmentRequested(environment.get()), "a value other than 1 is not a request");
  // ...and Restart Normally leaves it alone: a multithreaded process does not change its own environment. The switch is what makes the restart ordinary.
  environment->SetVar(crescent::kSafeModeEnvironmentLowercase, "1");
  RestartPrefs restart;
  crescent::RequestNormalRestart(restart.prefs.get(), kRestartPref);
  restart.AttemptRestart();
  ConfigService::StopBrowserService();  // the shutdown happens
  Check(base::CommandLine::ForCurrentProcess()->HasSwitch(crescent::kNormalRestartSwitch), "the restart carries the one-shot switch");
  Check(environment->HasVar(crescent::kSafeModeEnvironmentLowercase) && environment->HasVar(crescent::kSafeModeEnvironment),
        "the restart did not remove either spelling from this process");
  Stop();
}

void NormalRestartWins() {
  World world;
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  Check(Write(world.Marker(), "{\"earlyExits\": 2}\n"), "the marker already reads 2");
  // Everything that can start safe mode is asked at once: the count (no --user-data-dir), the switch, the variable, the Option key and a forced count.
  Flags flags;
  flags.user_data_dir = false;
  flags.safe_switch = true;
  flags.option = true;
  flags.environment = "1";
  flags.forced = 2;
  flags.normal_restart = true;
  Start(world, flags);
  Check(!crescent::SafeModeNow().on && SettingApplied(), "a normal restart is an ordinary start whatever else is asked");
  Check(ConfigService::Get()->config_folder() == world.Config(), "the config folder is read");
  // This process still has CRESCENT_SAFE_MODE=1 and cannot remove it, so it keeps the switch: its own restart (an update's) would inherit the variable.
  Check(base::CommandLine::ForCurrentProcess()->HasSwitch(crescent::kNormalRestartSwitch), "while the variable is still set the switch stays on the command line");
  Stop();

  // Without it the same Option key is safe mode again: it was the switch that decided the start above.
  Flags held;
  held.option = true;
  Start(world, held);
  Check(crescent::SafeModeNow().on && crescent::SafeModeNow().reason == config::SafeModeReason::kOption, "Option held, with no restart switch, is safe mode");
  Stop();
}

// The switch is for one start: where the new process does not see the variable (macOS), it takes the switch off its own command line, so a restart of its own (an
// update's) does not carry it on.
void NormalRestartIsOneShot() {
  World world;
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  Flags flags;
  flags.safe_switch = true;
  flags.option = true;
  flags.normal_restart = true;
  Start(world, flags);
  Check(!crescent::SafeModeNow().on && SettingApplied(), "a normal restart is an ordinary start");
  Check(!base::CommandLine::ForCurrentProcess()->HasSwitch(crescent::kNormalRestartSwitch), "the one-shot switch is taken off the command line after it is read");
  Stop();
}

// What the dialog's Restart Normally does and what follows, in the order Chromium does it: the preference is set by chrome::AttemptRestart, the shutdown happens,
// and the new process is started from this process's command line.
void RestartNormallyFromTheDialog() {
  World world;
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  Flags first;
  first.user_data_dir = false;
  first.option = true;
  first.safe_switch = true;
  first.forced = 1;  // a count of 1 makes the marker 2: something for the restart to reset
  Start(world, first);
  Check(crescent::SafeModeNow().on, "the first start is safe mode");
  CheckEq(Read(world.Marker()), "{\"earlyExits\": 2}\n", "the marker holds the count");
  base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  RestartPrefs restart;
  crescent::RequestNormalRestart(restart.prefs.get(), kRestartPref);
  restart.AttemptRestart();
  // Asked for, not done: Chromium may still cancel it, so this process is as it was.
  Check(crescent::NormalRestartRequested(), "the request is recorded");
  Check(command_line->HasSwitch(crescent::kSafeModeSwitch) && command_line->HasSwitch(crescent::kSafeModeEarlyExitsSwitch), "the safe-mode switches are still there");
  Check(!command_line->HasSwitch(crescent::kNormalRestartSwitch), "and the one-shot switch is not on the command line yet");
  CheckEq(Read(world.Marker()), "{\"earlyExits\": 2}\n", "the count is not reset yet either");
  // The old process quits.
  ConfigService::StopBrowserService();
  Check(!command_line->HasSwitch(crescent::kSafeModeSwitch) && !command_line->HasSwitch(crescent::kSafeModeEarlyExitsSwitch), "the shutdown took the safe-mode switches off");
  Check(command_line->HasSwitch(crescent::kNormalRestartSwitch), "the restart carries the one-shot switch");
  CheckEq(Read(world.Marker()), "{\"earlyExits\": 0}\n", "the count is 0");
  Check(!crescent::NormalRestartRequested(), "the request is spent");
  // The new process is given the command line as it was left, with the person still holding Option.
  Flags next;
  next.user_data_dir = false;
  next.option = true;
  next.keep_command_line = true;
  Start(world, next);
  Check(!crescent::SafeModeNow().on && SettingApplied(), "Restart Normally is not safe mode again, though Option is still held");
  Check(!command_line->HasSwitch(crescent::kNormalRestartSwitch), "a later restart does not carry the switch on");
  Stop();
  // The next time the person holds Option, it counts again.
  Flags again;
  again.user_data_dir = false;
  again.option = true;
  Start(world, again);
  Check(crescent::SafeModeNow().on && crescent::SafeModeNow().reason == config::SafeModeReason::kOption, "the next start with Option held is safe mode again");
  Stop();
}

// Where the variable still reaches the new process (Linux and Windows hand the environment on), the answer is the same for it and for the restart after it.
void RestartNormallyWithTheVariableStillSet() {
  World world;
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  Flags first;
  first.user_data_dir = false;
  first.environment = "1";
  Start(world, first);
  Check(crescent::SafeModeNow().on && crescent::SafeModeNow().reason == config::SafeModeReason::kSwitch, "CRESCENT_SAFE_MODE=1 starts safe mode");
  RestartPrefs restart;
  crescent::RequestNormalRestart(restart.prefs.get(), kRestartPref);
  restart.AttemptRestart();
  ConfigService::StopBrowserService();
  auto environment = base::Environment::Create();
  Check(environment->HasVar(crescent::kSafeModeEnvironment), "the restart did not remove the variable from this process");
  base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  Check(command_line->HasSwitch(crescent::kNormalRestartSwitch), "the restart carries the one-shot switch");
  Flags next;
  next.user_data_dir = false;
  next.keep_command_line = true;
  Start(world, next);
  Check(!crescent::SafeModeNow().on && SettingApplied(), "the new process still has the variable, and the switch makes it ordinary");
  Check(command_line->HasSwitch(crescent::kNormalRestartSwitch), "it keeps the switch, so that its own restart (an update's) is ordinary too");
  // That restart: the command line as it stands, the variable still set, and safe mode is not asked for again. Only the service stops here: Stop() would take
  // the switch off the command line and the variable out of the environment, which a real restart carries on.
  ConfigService::StopBrowserService();
  Check(command_line->HasSwitch(crescent::kNormalRestartSwitch) && environment->HasVar(crescent::kSafeModeEnvironment), "the update restart starts with the switch and the variable");
  Flags update;
  update.user_data_dir = false;
  update.keep_command_line = true;
  update.environment = "1";  // the variable is still set in the process that restarts: without the switch it would ask for safe mode
  Start(world, update);
  Check(!crescent::SafeModeNow().on, "the restart that follows is ordinary as well");
  Stop();
  // A start that is not a restart of this one has neither the switch nor the variable's exemption.
  Flags fresh;
  fresh.user_data_dir = false;
  fresh.environment = "1";
  Start(world, fresh);
  Check(crescent::SafeModeNow().on, "a new start with the variable is safe mode again");
  Stop();
}

// A restart can be cancelled after Restart Normally asked for it. Nothing was changed, so nothing has to be put back.
void CancelledRestartLeavesNothingBehind() {
  World world;
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  Flags flags;
  flags.user_data_dir = false;
  flags.safe_switch = true;
  Start(world, flags);
  Check(crescent::SafeModeNow().on, "the start is safe mode");
  CheckEq(Read(world.Marker()), "{\"earlyExits\": 1}\n", "the marker holds this start's count");
  base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  RestartPrefs restart;
  crescent::RequestNormalRestart(restart.prefs.get(), kRestartPref);
  restart.AttemptRestart();
  Check(crescent::NormalRestartRequested(), "Restart Normally was asked for");
  // A page's beforeunload prompt is answered "Stay": Chromium clears its restart preference.
  restart.CancelRestart();
  Check(!crescent::NormalRestartRequested(), "the cancel is noticed");
  Check(command_line->HasSwitch(crescent::kSafeModeSwitch) && !command_line->HasSwitch(crescent::kNormalRestartSwitch), "the command line is as it was");
  CheckEq(Read(world.Marker()), "{\"earlyExits\": 1}\n", "the count is as it was");
  // The process quits some other way.
  ConfigService::StopBrowserService();
  Check(command_line->HasSwitch(crescent::kSafeModeSwitch) && !command_line->HasSwitch(crescent::kNormalRestartSwitch), "a quit after the cancel leaves the command line alone");
  CheckEq(Read(world.Marker()), "{\"earlyExits\": 0}\n", "and a clean quit still resets the count");
  Stop();
}

void CancelledRestartDoesNotMakeALaterRestartNormal() {
  World world;
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  Flags flags;
  flags.user_data_dir = false;
  flags.safe_switch = true;
  Start(world, flags);
  base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  RestartPrefs restart;
  crescent::RequestNormalRestart(restart.prefs.get(), kRestartPref);
  restart.AttemptRestart();
  restart.CancelRestart();
  restart.AttemptRestart();  // an update's restart, later
  ConfigService::StopBrowserService();
  Check(command_line->HasSwitch(crescent::kSafeModeSwitch), "the command line still asks for safe mode");
  Check(!command_line->HasSwitch(crescent::kNormalRestartSwitch), "and the later restart does not carry the switch that a cancelled one would have");
  Stop();
}

void RequestWithoutARestartIsNotOne() {
  World world;
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  Flags flags;
  flags.user_data_dir = false;
  flags.safe_switch = true;
  Start(world, flags);
  base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  RestartPrefs restart;
  crescent::RequestNormalRestart(restart.prefs.get(), kRestartPref);
  // The preference was never set (the restart did not get as far as that), and the process quits for some other reason.
  ConfigService::StopBrowserService();
  Check(command_line->HasSwitch(crescent::kSafeModeSwitch) && !command_line->HasSwitch(crescent::kNormalRestartSwitch), "no restart, no change to the command line");
  CheckEq(Read(world.Marker()), "{\"earlyExits\": 0}\n", "the clean quit still resets the count");
  Stop();
}

// Asking again after a cancel works like the first time.
void RestartNormallyAfterACancel() {
  World world;
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  Flags flags;
  flags.user_data_dir = false;
  flags.safe_switch = true;
  Start(world, flags);
  base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  RestartPrefs restart;
  crescent::RequestNormalRestart(restart.prefs.get(), kRestartPref);
  restart.AttemptRestart();
  restart.CancelRestart();
  Check(!crescent::NormalRestartRequested(), "cancelled");
  crescent::RequestNormalRestart(restart.prefs.get(), kRestartPref);
  restart.AttemptRestart();
  Check(crescent::NormalRestartRequested(), "asked for again");
  ConfigService::StopBrowserService();
  Check(!command_line->HasSwitch(crescent::kSafeModeSwitch) && command_line->HasSwitch(crescent::kNormalRestartSwitch), "the second ask is carried out");
  Stop();
}

// ---- What "Open Config Folder" does, and what the listing says ----

void RevealWritesNothing() {
  World world;
  const base::FilePath missing = world.Config();
  const crescent::ConfigFolderReveal gone = crescent::CheckConfigFolderToReveal(missing);
  Check(!gone.exists && !gone.notice.empty(), "a folder that is not there is not revealed, and the notice says so");
  Check(!base::PathExists(missing), "and it is not made");
  const crescent::ConfigFolderReveal unchosen = crescent::CheckConfigFolderToReveal(base::FilePath());
  Check(!unchosen.exists && !unchosen.notice.empty(), "no folder chosen: a notice");
  Check(Write(world.Config().AppendASCII("settings.toml"), kSettings), "the folder now exists");
  const crescent::ConfigFolderReveal there = crescent::CheckConfigFolderToReveal(world.Config());
  Check(there.exists && there.notice.empty(), "a folder that is there is revealed");
  Check(!crescent::CheckConfigFolderToReveal(world.Config().AppendASCII("settings.toml")).exists, "a file is not a folder");
  CheckEq(Read(world.Config().AppendASCII("settings.toml")), kSettings, "nothing in it was changed");
}

void MissingFolderIsNotMade() {
  World world;
  Flags flags;
  flags.safe_switch = true;
  flags.make_config = false;
  Start(world, flags);
  Check(crescent::SafeModeNow().on && crescent::SafeModeNow().revealed_folder == world.Config(), "safe mode remembers the folder it did not find");
  CheckEq(crescent::SafeModeNow().listing, "Not loaded:\n  The config folder is not there.", "the dialog says it is not there");
  Settle(base::Milliseconds(500));  // long enough for the service's first load, which is where a folder could be made
  Check(!base::PathExists(world.Config()), "nothing made the folder");
  Stop();
}

bool Has(const std::vector<std::string>& list, const std::string& item) { return std::find(list.begin(), list.end(), item) != list.end(); }

void ListingNeverFollowsLinks() {
  World world;
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  for (int i = 0; i < 20; ++i) Write(world.Config().AppendASCII("file-" + std::to_string(100 + i)), "x\n");
  // A folder elsewhere with three entries, and a link to it named like a counted folder.
  const base::FilePath outside = world.Root().AppendASCII("outside");
  for (const char* name : {"one", "two", "three"}) Check(Write(outside.AppendASCII(name), "x\n"), "an entry outside the config folder");
  Check(base::CreateSymbolicLink(outside, world.Config().AppendASCII("scripts")), "scripts is a link to that folder");
  Flags flags;
  flags.safe_switch = true;
  Start(world, flags);
  const std::vector<std::string>& skipped = crescent::SafeModeNow().skipped;
  Check(Has(skipped, "scripts"), "a link named scripts is listed as a name");
  Check(!Has(skipped, "3 scripts") && !Has(skipped, "1 script"), "and what it leads to is not counted");
  Check(Has(skipped, "settings.toml"), "settings.toml is listed");
  Stop();
}

// How far into the folder, in the file system's own order, each of the named files comes.
std::vector<size_t> EnumerationPositions(const base::FilePath& folder, const std::vector<std::string>& names) {
  std::vector<std::string> order;
  base::FileEnumerator entries(folder, /*recursive=*/false, base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES);
  for (base::FilePath path = entries.Next(); !path.empty(); path = entries.Next()) order.push_back(path.BaseName().AsUTF8Unsafe());
  std::vector<size_t> positions;
  for (const std::string& name : names) positions.push_back(static_cast<size_t>(std::find(order.begin(), order.end(), name) - order.begin()));
  return positions;
}

// A folder with far more names than the list keeps, on both sides of settings.toml in name order, and the files the folder is read for somewhere in the file
// system's own order. The list is built while the folder is enumerated, and it stops keeping names at a limit: the files must be kept anyway.
void ListingKeepsSettingsInALongFolder() {
  World world;
  const size_t each_side = 5100;  // more than the limit on either side
  const std::vector<std::string> known = {"settings.toml", "keybindings.toml", "links.toml", "commands.jsonc", "rules.toml"};
  bool made = base::CreateDirectory(world.Config());
  for (size_t i = 0; i < each_side; ++i) {
    made = base::WriteFile(world.Config().AppendASCII("a-" + std::to_string(10000 + i)), "x\n") && made;
    made = base::WriteFile(world.Config().AppendASCII("z-" + std::to_string(10000 + i)), "x\n") && made;
  }
  for (const std::string& name : known) made = base::WriteFile(world.Config().AppendASCII(name), "# x\n") && made;
  Check(made, "the long folder was made");
  // The fixture only proves anything if a file the folder is read for really comes late in this file system's order: at least two of the five come after the
  // limit of names the enumeration keeps. (The order is the file system's; this is checked, not assumed.)
  size_t late = 0;
  for (const size_t position : EnumerationPositions(world.Config(), known)) late += position >= 5000 ? 1 : 0;
  // A file system that lists them early still runs the checks below; they then do not show the reservation, so say so instead of failing.
  if (late < 2) printf("note: only %zu of the files the folder is read for come past the limit in this file system's order\n", late);
  Flags flags;
  flags.safe_switch = true;
  Start(world, flags);
  const std::vector<std::string>& skipped = crescent::SafeModeNow().skipped;
  for (const std::string& name : known) Check(Has(skipped, name), name + " is listed whatever the cap and wherever it comes in the folder");
  const size_t others = 2 * each_side;
  const size_t room = config::kSafeModeNameLimit - known.size();
  const std::string tail = "and " + std::to_string(others - room) + " more";
  Check(!skipped.empty() && skipped.back() == tail, "the rest are counted: " + (skipped.empty() ? std::string("(nothing)") : skipped.back()) + ", want " + tail);
  Check(skipped.size() == config::kSafeModeNameLimit + 1, "the list holds the limit and the tail: " + std::to_string(skipped.size()));
  Stop();
}

// ---- A config folder that is a link ----

void ConfigFolderThatIsALink() {
  World world;
  const base::FilePath real = world.Root().AppendASCII("dotfiles/crescent");
  Write(real.AppendASCII("settings.toml"), kSettings);
  Write(real.AppendASCII("notes.txt"), "x\n");
  Write(real.AppendASCII("themes/one/crescent.toml"), "name = \"One\"\n");
  Check(base::CreateSymbolicLink(real, world.Config()), "the config folder is a link to the dotfiles");
  Flags flags;
  flags.safe_switch = true;
  flags.make_config = false;
  Start(world, flags);
  Check(crescent::SafeModeNow().on, "safe mode");
  CheckEq(crescent::SafeModeNow().listing, "Not loaded:\n  The config folder is a link, so its contents were not listed.", "the dialog says it is a link and lists nothing");
  Check(crescent::SafeModeNow().skipped.empty(), "no name from the other side is listed or counted");
  Check(crescent::SafeModeNow().revealed_folder == world.Config(), "Open Config Folder still has the folder to show");
  CheckEq(Read(real.AppendASCII("settings.toml")), kSettings, "and nothing in it was changed");
  Stop();
}

// A link between the home folder and the config folder counts, as the config service counts it (it refuses to write there for the same reason); a link above
// the home folder does not.
void LinkBelowHomeCountsAndAboveHomeDoesNot() {
  World world;
  const base::FilePath home = world.Root().AppendASCII("home");
  const base::FilePath dotfiles = world.Root().AppendASCII("dotfiles/config");
  Write(dotfiles.AppendASCII("crescent/settings.toml"), kSettings);
  base::CreateDirectory(home);
  Check(base::CreateSymbolicLink(dotfiles, home.AppendASCII(".config")), ".config is a link, as a dotfile manager makes it");
  Flags below;
  below.safe_switch = true;
  below.make_config = false;
  below.home = home.value();
  below.config = home.AppendASCII(".config/crescent");
  Start(world, below);
  CheckEq(crescent::SafeModeNow().listing, "Not loaded:\n  The config folder is a link, so its contents were not listed.", "a link between home and the folder is a link");
  Check(crescent::SafeModeNow().skipped.empty(), "nothing of it is listed");
  Stop();

  // The same folder with a home that is not above the link: a link above the home folder (macOS's /var) does not count.
  Flags above;
  above.safe_switch = true;
  above.make_config = false;
  above.home = world.Root().AppendASCII("elsewhere").value();
  above.config = home.AppendASCII(".config/crescent");
  Start(world, above);
  Check(crescent::SafeModeNow().listing.find("settings.toml") != std::string::npos, "a link above the home folder is not one: the folder is listed");
  Stop();
}

// A counted folder that is a link is a name in the list, and what it leads to is not counted. (A symbolic link already shows as itself; a junction on Windows is
// asked about by name.)
void LinkedCountedFolderIsNotCounted() {
  World world;
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  const base::FilePath outside = world.Root().AppendASCII("outside-themes");
  for (const char* name : {"a", "b", "c", "d"}) base::CreateDirectory(outside.AppendASCII(name));
  Check(base::CreateSymbolicLink(outside, world.Config().AppendASCII("themes")), "themes is a link to a folder of four");
  Flags flags;
  flags.safe_switch = true;
  Start(world, flags);
  const std::vector<std::string>& skipped = crescent::SafeModeNow().skipped;
  Check(Has(skipped, "themes") && !Has(skipped, "4 themes"), "the link is listed by its name and not counted");
  Stop();
}

// ---- Settings that live in Local State, and a migration that waits ----

constexpr char kBlockAds[] = "crescent.content_blocking.ads_and_trackers";
constexpr char kBlockBanners[] = "crescent.content_blocking.cookie_banners";

// Local State as the browser makes it: a pref service, and settings.toml's layer swapped into its command-line slot (patch 0008). The user store is the person's own
// stored values.
struct LocalState {
  LocalState() : user(base::MakeRefCounted<TestingPrefStore>()) { user->SetInitializationCompleted(); }
  void Open() {
    auto registry = base::MakeRefCounted<PrefRegistrySimple>();
    crescent::RegisterBlockingLocalStatePrefs(registry.get());
    registry->RegisterBooleanPref(crescent::kSyncThemesPref, false);  // as the browser's setup does
    registry->RegisterBooleanPref(crescent::kControlEnabledPref, false);
    auto first = base::MakeRefCounted<TestingPrefStore>();
    first->SetInitializationCompleted();
    PrefServiceFactory factory;
    factory.set_user_prefs(user);
    factory.set_command_line_prefs(first);
    prefs = factory.Create(registry);
    auto command_line = base::MakeRefCounted<TestingPrefStore>();
    command_line->SetInitializationCompleted();
    layer = crescent::FileSettings::Get().WrapLocalStateCommandLineStore(command_line, prefs.get());
    prefs->UpdateCommandLinePrefStore(layer);
  }
  bool Bool(const char* key) const { return prefs->GetBoolean(key); }
  std::string Saved(const char* key) const {
    const base::Value* value = nullptr;
    if (!user->GetValue(key, &value)) return "(none)";
    return value->is_bool() ? (value->GetBool() ? "true" : "false") : "?";
  }
  scoped_refptr<TestingPrefStore> user;
  scoped_refptr<PrefStore> layer;
  std::unique_ptr<PrefService> prefs;
};

void ContentBlockingDefaultsInSafeMode() {
  World world;
  const base::FilePath settings = world.Config().AppendASCII("settings.toml");
  Write(settings, kSettings);
  // Before settings.toml could hold them, the person turned both blocking switches off: Local State still has them, and the registered defaults are on.
  LocalState first;
  first.user->SetValue(kBlockAds, base::Value(false), 0);
  first.user->SetValue(kBlockBanners, base::Value(false), 0);
  crescent::FileSettings::Get().ResetForTesting();
  first.Open();  // the browser makes Local State before the config service starts
  Check(!first.Bool(kBlockAds) && !first.Bool(kBlockBanners), "before the service starts: the stored values apply");
  Flags safe;
  safe.safe_switch = true;
  safe.reset_file_settings = false;
  Start(world, safe);
  Check(first.Bool(kBlockAds) && first.Bool(kBlockBanners), "safe mode: both switches are at their defaults, though Local State holds them off");
  CheckEq(first.Saved(kBlockAds), "false", "what Local State stored for ads and trackers is untouched");
  CheckEq(first.Saved(kBlockBanners), "false", "what Local State stored for cookie banners is untouched");
  Check(WaitUntil([&] { return ConfigService::Get() && ConfigService::Get()->loaded(); }), "the service loads the shipped defaults");
  Settle(base::Milliseconds(300));
  CheckEq(Read(settings), kSettings, "settings.toml is unchanged");
  Check(!base::PathExists(world.UserData().AppendASCII(crescent::kSettingsUpgradeMarkerName)), "the settings.toml upgrade did not run");
  Check(first.Bool(kBlockAds) && first.Bool(kBlockBanners), "still defaults once the service has loaded");
  Stop();
  base::ThreadPoolInstance::Get()->FlushForTesting();
  CheckEq(first.Saved(kBlockAds), "false", "still stored after safe mode ends");

  // The next start is an ordinary one, in a new process: Local State is made again from the same stored values.
  LocalState second;
  second.user = first.user;
  crescent::FileSettings::Get().ResetForTesting();
  second.Open();
  Check(!second.Bool(kBlockAds) && !second.Bool(kBlockBanners), "a new Local State over the same values: the person's own (off)");
  Flags normal;
  normal.reset_file_settings = false;
  Start(world, normal);
  Check(!crescent::SafeModeNow().on, "the next start is ordinary");
  Check(!second.Bool(kBlockAds) && !second.Bool(kBlockBanners), "an ordinary start sees the person's values again");
  // The upgrade that safe mode left alone runs now, and moves them into the file: the values do not change.
  Check(WaitUntil([&] { return base::PathExists(world.UserData().AppendASCII(crescent::kSettingsUpgradeMarkerName)); }), "the upgrade runs at the ordinary start");
  Check(Read(settings).find("ads_and_trackers = false") != std::string::npos, "the stored value is now in settings.toml");
  Check(!second.Bool(kBlockAds) && !second.Bool(kBlockBanners), "the values are the person's after the move too");
  Stop();
  base::ThreadPoolInstance::Get()->FlushForTesting();
}

void ContentBlockingDefaultsWhenLocalStateComesLater() {
  World world;
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  Flags safe;
  safe.safe_switch = true;
  Start(world, safe);
  LocalState late;
  late.user->SetValue(kBlockAds, base::Value(false), 0);
  late.Open();  // a layer made after the start is made with the defaults
  Check(late.Bool(kBlockAds) && late.Bool(kBlockBanners), "a layer made after a safe-mode start holds the defaults too");
  CheckEq(late.Saved(kBlockAds), "false", "and the stored value is untouched");
  Stop();
  base::ThreadPoolInstance::Get()->FlushForTesting();
}

void ThemeMigrationWaitsForAnOrdinaryStart() {
  crescent::LoadShippedThemesForTesting();
  auto registry = base::MakeRefCounted<PrefRegistrySimple>();
  crescent::RegisterWorkspacePrefs(registry.get());
  auto store = base::MakeRefCounted<InMemoryPrefStore>();
  PrefServiceFactory factory;
  factory.set_user_prefs(store);
  auto profile = factory.Create(registry);
  auto read = [](std::string_view json) { return *base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC); };
  // A Profile from before the grain and glow change: what every old build wrote out, picked or not.
  profile->SetDict(crescent::kThemeOptionsPref, read(R"({"prism": {"grain": 55, "glow": 60}})"));
  Check(profile->GetInteger(crescent::kThemeDefaultsVersionPref) == 0, "a Profile that has not been migrated");
  crescent::SetUserThemesSkipped(true);  // what a safe-mode start does: the person's own themes are not read
  crescent::ClearObsoleteWorkspacePrefs(profile.get());
  Check(profile->GetDict(crescent::kThemeOptionsPref) == read(R"({"prism": {"grain": 55, "glow": 60}})"), "safe mode leaves the stored look as it was");
  Check(profile->GetInteger(crescent::kThemeDefaultsVersionPref) == 0, "and does not record the migration as done");
  crescent::SetUserThemesSkipped(false);
  crescent::ClearObsoleteWorkspacePrefs(profile.get());
  Check(profile->GetInteger(crescent::kThemeDefaultsVersionPref) == crescent::kThemeDefaultsVersion, "the next ordinary start migrates and records it");
  const base::DictValue* prism = profile->GetDict(crescent::kThemeOptionsPref).FindDict("prism");
  Check(prism && !prism->Find("grain") && !prism->Find("glow"), "...the old grain and glow are gone");

  // The start itself says so: StartBrowserService marks the themes as not read in safe mode, and clears it for an ordinary start.
  World world;
  Write(world.Config().AppendASCII("settings.toml"), kSettings);
  Flags safe_start;
  safe_start.safe_switch = true;
  Start(world, safe_start);
  Check(crescent::UserThemesSkipped(), "a safe-mode start marks the person's themes as not read");
  Stop();
  Flags ordinary;
  Start(world, ordinary);
  Check(!crescent::UserThemesSkipped(), "an ordinary start does not");
  Stop();
  base::ThreadPoolInstance::Get()->FlushForTesting();
}

#endif  // !BUILDFLAG(IS_WIN)

}  // namespace

int main(int argc, char** argv) {
#if BUILDFLAG(IS_WIN)
  (void)argc;
  (void)argv;
  printf("0 checks, 0 failures\n");
  return 0;
#else
  // A start that waits on a pipe would hang this process for ever, and so would the test environment's own teardown. This ends it, loudly.
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(240));
    fprintf(stderr, "FAIL the smoke did not finish in 240 seconds (a hang)\n");
    fflush(stderr);
    _exit(3);
  }).detach();
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  base::CommandLine::ForCurrentProcess()->AppendSwitchASCII(crescent::kOmarchyStateDirSwitch, "/nonexistent/omarchy-safe-mode-smoke");
  TestTimeouts::Initialize();
  base::test::TaskEnvironment environment;
  crescent::SetSafeModeResetDelayForTesting(base::Hours(1));
  crescent::SetOptionKeyHeldForTesting(false);
  // The shipped defaults the app carries (themes above all): a start reads them from here, as it reads its own app folder in the browser.
  ConfigService::SetDefaultsFolderForTesting(crescent::ShippedDefaultsForTesting());
  MarkerLife();
  LastRunRecord();
  UserDataDirNeverTouchesTheMarker();
  TwoEarlyExits();
  ForcedCount();
  SwitchSkipsTheFolder();
  EnvironmentAndOption();
  TimerResets();
  QueuedResetAfterAQuit();
  MarkerThatIsAPipe();
  MarkerThatIsALink();
  LowercaseEnvironment();
  NormalRestartWins();
  NormalRestartIsOneShot();
  RestartNormallyFromTheDialog();
  RestartNormallyWithTheVariableStillSet();
  CancelledRestartLeavesNothingBehind();
  CancelledRestartDoesNotMakeALaterRestartNormal();
  RequestWithoutARestartIsNotOne();
  RestartNormallyAfterACancel();
  RevealWritesNothing();
  MissingFolderIsNotMade();
  ListingNeverFollowsLinks();
  ListingKeepsSettingsInALongFolder();
  ConfigFolderThatIsALink();
  LinkBelowHomeCountsAndAboveHomeDoesNot();
  LinkedCountedFolderIsNotCounted();
  ContentBlockingDefaultsInSafeMode();
  ContentBlockingDefaultsWhenLocalStateComesLater();
  ThemeMigrationWaitsForAnOrdinaryStart();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
#endif
}
