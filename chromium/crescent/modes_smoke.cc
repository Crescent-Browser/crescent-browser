// Copyright 2026 Crescent Authors. MIT License.
// Modes (modes/<id>.toml) with the real config service on a real folder and a fake Profile and Local State: a mode on and off, a restart and a crash between the
// two, edits of the mode and of the person's own file while it is on, a mode file that breaks or goes, two modes, a setting changed by hand in between, and safe
// mode; a link to nowhere, the limits at the start, and an answer to an earlier switch. Turning a mode off must give back exactly what was there. Every folder is
// temporary.
#include <stdio.h>
#include <stdlib.h>

#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/raw_ref.h"
#include "base/run_loop.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/threading/platform_thread.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/pref_service_factory.h"
#include "components/prefs/testing_pref_store.h"
#include "crescent/config_service.h"
#include "crescent/file_settings.h"
#include "crescent/mode_pref.h"
#include "crescent/workspace_prefs.h"

namespace {

#if !BUILDFLAG(IS_WIN)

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

constexpr char kSide[] = "crescent.appearance.sidebar_side";
constexpr char kReveal[] = "crescent.sidebar_edge_reveal";

constexpr char kSettingsText[] = "# mine\n[sidebar]\nside = \"left\"\n";
constexpr char kLayoutText[] = "[widget.clock]\nslot = \"sidebar.top\"\nsource = \"mod:alex.clock/line\"\n";
constexpr char kRulesText[] = "[rule.gh]\nsite = \"github.com\"\nkeep_loaded = true\n";
constexpr char kFocusText[] =
    "title = \"Focus\"\n[settings.appearance]\ntab_size = \"compact\"\n[settings.sidebar]\nside = \"right\"\n"
    "[rule.gh]\ndisabled = true\n[rule.x]\nsite = \"x.com\"\nkeep_loaded = false\n"
    "[widget.clock]\nhidden = true\n[widget.timer]\nslot = \"sidebar.bottom\"\nsource = \"mod:alex.timer/line\"\n";
constexpr char kWritingText[] = "title = \"Writing\"\n[settings.sidebar]\nedge_reveal = false\n";

// The browser's Profile and Local State: what each saved, with the file's layer above it, as the browser builds them.
struct Prefs {
  Prefs() : user(base::MakeRefCounted<TestingPrefStore>()), local(base::MakeRefCounted<TestingPrefStore>()) {
    user->SetInitializationCompleted();
    local->SetInitializationCompleted();
  }
  // A new start over the same saved values.
  void Open() {
    profile.reset();
    local_state.reset();
    FileSettings::Get().ResetForTesting();
    auto empty = [] {
      auto store = base::MakeRefCounted<TestingPrefStore>();
      store->SetInitializationCompleted();
      return store;
    };
    auto local_registry = base::MakeRefCounted<PrefRegistrySimple>();
    crescent::RegisterSetupAndMovePrefs(local_registry.get());
    PrefServiceFactory local_factory;
    local_factory.set_user_prefs(local);
    local_factory.set_command_line_prefs(empty());
    local_state = local_factory.Create(local_registry);
    local_state->UpdateCommandLinePrefStore(FileSettings::Get().WrapLocalStateCommandLineStore(empty(), local_state.get()));
    auto registry = base::MakeRefCounted<PrefRegistrySimple>();
    crescent::RegisterWorkspacePrefs(registry.get());
    PrefServiceFactory factory;
    factory.set_user_prefs(user);
    factory.set_command_line_prefs(FileSettings::Get().WrapCommandLineStore(empty()));
    profile = factory.Create(registry);
  }
  int TabSize() const { return profile->GetInteger(crescent::kTabScalePref); }
  int Side() const { return profile->GetInteger(kSide); }
  bool Reveal() const { return profile->GetBoolean(kReveal); }
  std::string SavedMode() const { return local_state->GetString(crescent::kActiveModePref); }
  // What the Profile itself saved for a key; "none" for nothing.
  std::string Saved(const char* key) const {
    const base::Value* value = nullptr;
    if (!user->GetValue(key, &value)) return "none";
    return value->DebugString();
  }
  scoped_refptr<TestingPrefStore> user;
  scoped_refptr<TestingPrefStore> local;
  std::unique_ptr<PrefService> profile;
  std::unique_ptr<PrefService> local_state;
};

struct Files {
  base::ScopedTempDir dir;
  Files() { Check(dir.CreateUniqueTempDir(), "a temporary folder"); }
  base::FilePath Config() const { return dir.GetPath().AppendASCII("config"); }
  base::FilePath Settings() const { return Config().AppendASCII("settings.toml"); }
  base::FilePath ModesDir() const { return Config().AppendASCII("modes"); }
  base::FilePath Mode(const std::string& id) const { return ModesDir().AppendASCII(id + ".toml"); }
  base::FilePath Status() const { return dir.GetPath().AppendASCII("config-status.json"); }
};

// One run of the browser.
struct Run {
  Run(const Files& files, Prefs& prefs, bool safe_mode = false) : prefs(prefs) {
    prefs.Open();
    ConfigServiceOptions options;
    if (!safe_mode) options.config_folder = files.Config();
    options.status_file = files.Status();
    options.debounce = base::Milliseconds(50);
    if (!safe_mode) options.active_mode = prefs.SavedMode();
    options.save_active_mode = base::BindRepeating(
        [](Prefs* saved, const std::string& id) { crescent::SaveActiveModePref(saved->local_state.get(), id); }, base::Unretained(&prefs));
    if (!options.active_mode.empty()) FileSettings::Get().PreloadMode(ConfigService::ReadModeOnce(options, options.active_mode));
    service = std::make_unique<ConfigService>(std::move(options));
    FileSettings::Get().Attach(service.get());
    service->Start();
    Check(WaitUntil([&] { return service->loaded(); }), "the first load arrives");
  }
  // Ends the run with nothing turned off first, as a crash or a quit does.
  ~Run() {
    FileSettings::Get().Detach(service.get());
    service.reset();
    Settle(base::Milliseconds(50));
  }
  bool Has(const std::string& id) const { return service->FindMode(id) != nullptr; }
  std::string Widgets() const {
    std::string out;
    if (const config::LayoutResolved* layout = service->layout_resolved()) {
      for (const config::WidgetEntry& widget : layout->widgets) out += (out.empty() ? "" : " ") + widget.id + (widget.hidden ? "(hidden)" : "");
    }
    return out;
  }
  std::string Rules() const {
    const config::Value* merged = service->merged("rules.toml");
    std::string out;
    if (!merged) return out;
    for (const config::Rule& rule : service->RulesWithMode(config::ResolveRules(*merged)).rules) out += (out.empty() ? "" : " ") + rule.id;
    return out;
  }
  std::u16string Change(const char* key, config::PrefValue value) {
    std::optional<std::u16string> result;
    FileSettings::Get().Change(prefs->profile.get(), key, std::move(value), base::BindLambdaForTesting([&](std::u16string error) { result = std::move(error); }));
    Check(WaitUntil([&] { return result.has_value(); }), "the change answers");
    return result.value_or(u"(no answer)");
  }
  const raw_ref<Prefs> prefs;
  std::unique_ptr<ConfigService> service;
};

// What is in effect, in one line, for "exactly what was there before".
std::string Shown(const Run& run) {
  return std::to_string(run.prefs->TabSize()) + " " + std::to_string(run.prefs->Side()) + " " + (run.prefs->Reveal() ? "reveal" : "no-reveal") + " | " + run.Widgets() + " | " +
         run.Rules();
}

std::string Status(const Files& files) { return Read(files.Status()); }

void NoModesFolder() {
  Files files;
  Prefs prefs;
  Write(files.Settings(), kSettingsText);
  Run run(files, prefs);
  Check(run.service->modes().empty() && run.service->active_mode_id().empty(), "no modes/, no modes");
  Check(!run.service->SetActiveMode("focus") && prefs.SavedMode().empty(), "a mode that is not there is not turned on");
  Check(Status(files).find("\"mode\"") == std::string::npos && Status(files).find("modes/") == std::string::npos, "nothing of modes in the status");
}

void OnAndOff() {
  Files files;
  Prefs prefs;
  Write(files.Settings(), kSettingsText);
  Write(files.Config().AppendASCII("layout.toml"), kLayoutText);
  Write(files.Config().AppendASCII("rules.toml"), kRulesText);
  Write(files.Mode("focus"), kFocusText);
  Write(files.Mode("writing"), kWritingText);
  Write(files.ModesDir().AppendASCII("README"), "not a mode");
  Run run(files, prefs);
  Check(WaitUntil([&] { return run.Has("focus") && run.Has("writing"); }), "both modes are read");
  const std::string before = Shown(run);
  CheckEq(before, "1 0 reveal | clock | gh", "before");

  Check(run.service->SetActiveMode("focus"), "focus goes on");
  CheckEq(Shown(run), "0 1 reveal | clock(hidden) timer | x", "focus");
  CheckEq(prefs.SavedMode(), "focus", "which mode is on is in Local State");
  Check(prefs.local->committed(), "and is written at once, not at the next periodic save");
  const FileSettings::RowState row = FileSettings::Get().Row(kSide);
  Check(row.file_controlled && !row.writable && row.note == u"Set by the mode Focus", "the setting says the mode sets it");
  Check(run.Change(kSide, config::PrefValue::Integer(0)) == u"Set by the mode Focus", "a change in Settings is refused");
  Check(run.Change(crescent::kTabScalePref, config::PrefValue::Integer(1)) == u"Set by the mode Focus", "and of the tab size");
  CheckEq(prefs.Saved(crescent::kTabScalePref), "none", "nothing of the mode is in the Profile");
  CheckEq(prefs.Saved(kSide), "none", "nor its side");
  CheckEq(Read(files.Settings()), kSettingsText, "settings.toml is as it was");
  Check(WaitUntil([&] { return Status(files).find("\"mode\": {\"selected\": \"focus\", \"on\": true, \"title\": \"Focus\"}") != std::string::npos; }),
        "the status says which mode is on: " + Status(files));
  Check(Status(files).find("modes/focus.toml") != std::string::npos, "and lists its file");

  Check(run.service->SetActiveMode("writing"), "writing takes its place");
  CheckEq(Shown(run), "1 0 no-reveal | clock | gh", "one mode at a time");
  Check(run.service->SetActiveMode(""), "off");
  CheckEq(Shown(run), before, "off gives back what was there");
  CheckEq(prefs.SavedMode(), "", "and Local State says none");
  Check(prefs.local->committed(), "off is written at once too");

  // A setting the person changes by hand while a mode is on, that the mode does not set, is theirs and stays.
  run.service->SetActiveMode("focus");
  Check(run.Change(kReveal, config::PrefValue::Bool(false)).empty(), "a key the mode leaves alone changes");
  // And a value of theirs that changes under the mode (another window, sync) is what off shows.
  prefs.profile->SetInteger(crescent::kTabScalePref, 2);
  Check(prefs.TabSize() == 0, "the mode still shows its own");
  run.service->SetActiveMode("");
  CheckEq(Shown(run), "2 0 no-reveal | clock | gh", "both are the person's");
}

void EditsWhileOn() {
  Files files;
  Prefs prefs;
  Write(files.Settings(), kSettingsText);
  Write(files.Mode("focus"), kFocusText);
  Run run(files, prefs);
  Check(WaitUntil([&] { return run.Has("focus"); }), "read");
  run.service->SetActiveMode("focus");

  Write(files.Mode("focus"), "title = \"Focus\"\n[settings.sidebar]\nedge_reveal = false\n");
  Check(WaitUntil([&] { return !prefs.Reveal(); }), "an edit of the mode applies while it is on");
  Check(prefs.TabSize() == 1, "a key the mode no longer sets is back");
  Check(prefs.Side() == 0, "and the side");

  Write(files.Settings(), "[sidebar]\nside = \"right\"\nedge_reveal = true\n");
  Check(WaitUntil([&] { return prefs.Side() == 1; }), "the person's file is read while the mode is on");
  Check(!prefs.Reveal(), "the mode still wins over it");

  Write(files.Mode("focus"), "title = \n");
  Check(WaitUntil([&] { return Status(files).find("modes/focus.toml\", \"state\": \"error\"") != std::string::npos; }), "a mode that stops reading is said: " + Status(files));
  Check(!prefs.Reveal() && run.service->active_mode_id() == "focus", "and its last good version stays on");
  run.service->SetActiveMode("");
  Check(prefs.Reveal() && prefs.Side() == 1, "off gives the file's values as they are now");
  run.service->SetActiveMode("focus");
  Check(!prefs.Reveal(), "it can be turned on again from its last good version");

  base::DeleteFile(files.Mode("focus"));
  Check(WaitUntil([&] { return run.service->active_mode_id().empty(); }), "a mode whose file is gone turns off");
  Check(prefs.Reveal() && prefs.SavedMode().empty(), "with everything back, and no mode kept for the next start");
  Check(WaitUntil([&] { return Status(files).find("the mode focus is off: modes/focus.toml is gone") != std::string::npos; }), "the status says why: " + Status(files));
  Check(run.service->status_line().text.find("modes/focus.toml: the mode is off") != std::string::npos, "and the status line: " + run.service->status_line().text);
}

// The watcher waits a second for a file that an editor is replacing. A reload the person asked for does not: its answer is what is there now.
void AReloadDoesNotWaitForADeletedMode() {
  Files files;
  Prefs prefs;
  Write(files.Settings(), kSettingsText);
  Write(files.Mode("focus"), kFocusText);
  Run run(files, prefs);
  Check(WaitUntil([&] { return run.Has("focus"); }), "read");
  base::DeleteFile(files.Mode("focus"));
  bool answered = false, there = true;
  run.service->ReloadAllThen(base::BindLambdaForTesting([&] {
    answered = true;
    there = run.Has("focus");
  }));
  Check(WaitUntil([&] { return answered; }), "the reload answers");
  Check(!there, "and the deleted mode is not in its answer");
}

void Restarts() {
  Files files;
  Prefs prefs;
  Write(files.Settings(), kSettingsText);
  Write(files.Mode("focus"), kFocusText);
  {
    Run run(files, prefs);
    Check(WaitUntil([&] { return run.Has("focus"); }), "read");
    run.service->SetActiveMode("focus");
  }  // the browser ends with the mode on
  {
    Run run(files, prefs);
    Check(prefs.TabSize() == 0 && prefs.Side() == 1, "the mode is on again at the next start");
    Check(WaitUntil([&] { return run.service->active_mode() != nullptr; }), "and read");
    CheckEq(prefs.Saved(kSide), "none", "a crash left nothing of it in the Profile");
    CheckEq(Read(files.Settings()), kSettingsText, "nor in settings.toml");
    run.service->SetActiveMode("");
    Check(prefs.TabSize() == 1 && prefs.Side() == 0, "off after a restart gives back what was there");
    run.service->SetActiveMode("focus");
  }
  // Safe mode has no mode, and leaves what is kept.
  {
    Run run(files, prefs, /*safe_mode=*/true);
    Check(prefs.TabSize() == 1 && run.service->modes().empty() && run.service->active_mode_id().empty(), "safe mode has no mode");
    Check(!run.service->SetActiveMode("focus"), "and turns none on");
    CheckEq(prefs.SavedMode(), "focus", "the mode is still the one for the next start");
  }
  // A file that does not read at the start: selected, not applied.
  Write(files.Mode("focus"), "title = \n");
  {
    Run run(files, prefs);
    Check(WaitUntil([&] { return Status(files).find("modes/focus.toml has not been read") != std::string::npos; }), "the status says so: " + Status(files));
    Check(run.service->active_mode_id() == "focus" && !run.service->active_mode() && prefs.TabSize() == 1, "selected and not applied");
    Check(!run.service->SetActiveMode("focus"), "asking for the saved mode that does not read fails");
    Write(files.Mode("focus"), kFocusText);
    Check(WaitUntil([&] { return prefs.TabSize() == 0; }), "it applies once it reads");
  }
  // Gone while the browser was not running.
  base::DeleteFile(files.Mode("focus"));
  {
    Run run(files, prefs);
    Check(WaitUntil([&] { return prefs.SavedMode().empty(); }), "a mode deleted between runs turns off");
    Check(run.service->active_mode_id().empty() && prefs.TabSize() == 1 && prefs.Side() == 0, "with everything as before");
  }
}

// A link to nowhere in place of the file is a file that does not read, not one that is gone.
void LinkToNowhere() {
  Files files;
  Prefs prefs;
  Write(files.Settings(), kSettingsText);
  Run run(files, prefs);
  Write(files.Mode("focus"), kFocusText);  // modes/ appears while the browser runs
  Check(WaitUntil([&] { return run.Has("focus"); }), "the config folder's watcher finds a new modes/");
  run.service->SetActiveMode("focus");
  base::DeleteFile(files.Mode("focus"));
  Check(base::CreateSymbolicLink(files.dir.GetPath().AppendASCII("nowhere.toml"), files.Mode("focus")), "a link to nowhere");
  Check(WaitUntil([&] { return Status(files).find("modes/focus.toml\", \"state\": \"unreadable\"") != std::string::npos; }), "it is said to not read: " + Status(files));
  Settle(base::Seconds(3));  // longer than a missing file is waited for
  Check(run.service->active_mode_id() == "focus" && prefs.TabSize() == 0, "and the last good version stays on");
}

// The start chooses among the files as every later look does.
void LimitsAtTheStart() {
  Files files;
  for (int i = 0; i < 33; ++i) Write(files.Mode("m" + std::to_string(100 + i)), kWritingText);
  ConfigServiceOptions options;
  options.config_folder = files.Config();
  Check(ConfigService::ReadModeOnce(options, "m131").has_value(), "the 32nd file is read at the start");
  Check(!ConfigService::ReadModeOnce(options, "m132").has_value(), "the 33rd is not");
  Write(files.Mode("m100"), std::string(kWritingText) + "#" + std::string(64 * 1024, 'x') + "\n");
  Check(!ConfigService::ReadModeOnce(options, "m100").has_value(), "nor one over 64 KiB");
}

// What the file sequence found before a switch does not undo the switch.
void AnswerToAnEarlierSwitch() {
  Files files;
  Prefs prefs;
  Write(files.Settings(), kSettingsText);
  Write(files.Mode("focus"), kFocusText);
  Run run(files, prefs);
  Check(WaitUntil([&] { return run.Has("focus"); }), "read");
  run.service->SetActiveMode("focus");
  Settle(base::Seconds(1));
  // The file goes and comes back while this thread takes no answers: the answer "focus is off" waits here.
  base::DeleteFile(files.Mode("focus"));
  base::PlatformThread::Sleep(base::Seconds(4));
  Write(files.Mode("focus"), kFocusText);
  base::PlatformThread::Sleep(base::Seconds(4));
  run.service->SetActiveMode("");
  Check(run.service->SetActiveMode("focus"), "on again, chosen after that answer was made");
  Settle(base::Seconds(3));
  Check(run.service->active_mode_id() == "focus" && prefs.SavedMode() == "focus" && prefs.TabSize() == 0, "the older answer is dropped");
}

void TitlesThatReadAlike() {
  Files files;
  Prefs prefs;
  Write(files.Mode("a"), "title = \"Deep\"\n");
  Write(files.Mode("b"), "title = \"Deep\"\n");
  Run run(files, prefs);
  Check(WaitUntil([&] { return run.Has("a") && run.Has("b"); }), "read");
  CheckEq(run.service->FindMode("a")->title + "|" + run.service->FindMode("b")->title, "Deep (a.toml)|Deep (b.toml)", "told apart by the file's name");
}

int RunAll() {
  NoModesFolder();
  OnAndOff();
  EditsWhileOn();
  AReloadDoesNotWaitForADeletedMode();
  Restarts();
  LinkToNowhere();
  LimitsAtTheStart();
  AnswerToAnEarlierSwitch();
  TitlesThatReadAlike();
  FileSettings::Get().ResetForTesting();
  fprintf(stderr, "%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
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
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(300));
    fprintf(stderr, "FAIL the smoke did not finish in 300 seconds (a hang)\n");
    fflush(stderr);
    _exit(3);
  }).detach();
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  TestTimeouts::Initialize();
  base::test::TaskEnvironment environment;
  return RunAll();
#endif
}
