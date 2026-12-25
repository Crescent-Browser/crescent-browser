// Copyright 2026 Crescent Authors. MIT License.
// keybindings.toml applied (issue #282, PR 2), with the real config service, watcher and thread pool: a line of the file reaches the lookup the window and the
// macOS key handler use; a saved file takes effect while running; the actions and commands.jsonc entries without a command number dispatch; choices saved by
// an earlier Settings win until they move and are reported; a broken file keeps the last good keys; every key name has an accelerator. And Settings >
// Shortcuts as a view of the file (PR 4): record, reset, the clash check, a file that can't be saved, and the one-time move of the saved choices (the text
// of each edit is native/core/config/test/keybindings_edit_test.cc). Temporary folders only; no window, no user browser data. The same on every system: the macOS menus and Fn are file_keybindings_menu_smoke.mm, the file's own rules (sections,
// reserved keys, warnings) native/core/config/test/keybindings_map_test.cc.
#include <algorithm>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/check.h"
#include "base/command_line.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/i18n/icu_util.h"
#include "base/notreached.h"
#include "base/path_service.h"
#include "base/run_loop.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/time/time.h"
#include "base/values.h"
#include "build/build_config.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/testing_pref_service.h"
#include "crescent/command_actions.h"
#include "crescent/command_file_entries.h"
#include "crescent/config_service.h"
#include "crescent/settings_shortcuts.h"
#include "crescent/sidebar_commands.h"
#include <native/core/config/commands_map.h>
#include <native/core/config/jsonc.h>
#include "ui/base/resource/resource_bundle.h"

#if BUILDFLAG(IS_POSIX)
#include <sys/stat.h>
#include <unistd.h>
#endif

#if BUILDFLAG(IS_MAC)
#include <sys/acl.h>
#include <sys/xattr.h>
#endif

namespace {

namespace config = crescent::config;

#if BUILDFLAG(IS_MAC)
constexpr config::Os kOs = config::Os::kMac;
#elif BUILDFLAG(IS_WIN)
constexpr config::Os kOs = config::Os::kWindows;
#else
constexpr config::Os kOs = config::Os::kLinux;
#endif

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::cerr << "FAIL " << what << "\n";
  }
}

template <typename Condition>
bool WaitUntil(Condition condition) {
  const base::TimeTicks deadline = base::TimeTicks::Now() + base::Seconds(20);
  while (!condition()) {
    if (base::TimeTicks::Now() > deadline) return false;
    base::RunLoop loop;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), base::Milliseconds(20));
    loop.Run();
  }
  return true;
}

ui::Accelerator Key(const char* chord) {
  const auto parsed = config::ParseKeyChord(chord, kOs);
  CHECK(parsed.chord) << chord;
  const auto accelerator = crescent::AcceleratorForChord(*parsed.chord);
  CHECK(accelerator) << chord;
  return *accelerator;
}

constexpr char kKeys[] = R"(
[all]
"Mod+K" = "tab.new"
"Mod+Shift+F" = "command_bar.open"
"Mod+Alt+9" = { command = "page.find", priority = "website" }
"Mod+Shift+J" = ""
"Mod+Alt+Shift+1" = "split.add_left"
"Mod+Alt+Shift+2" = "welcome.open"
"Mod+Alt+Shift+3" = "guide.open"
"Mod+Alt+Shift+4" = "user.board"
"Mod+F6" = "history.open"
)";
constexpr char kCommands[] = R"({"commands": [{"id": "user.board", "title": "Board", "url": "https://example.com/board"}]})";

struct World {
  World() {
    CHECK(dir.CreateUniqueTempDir());
    CHECK(base::CreateDirectory(Config()));
  }
  base::FilePath Config() const { return dir.GetPath().AppendASCII("config"); }
  base::FilePath StatusFile() const { return dir.GetPath().AppendASCII("config-status.json"); }
  base::FilePath MoveRecord() const { return dir.GetPath().AppendASCII(crescent::kShortcutsMoveFileName); }
  void Write(const char* name, const std::string& text) const { CHECK(base::WriteFile(Config().AppendASCII(name), text)); }
  std::string Status() const {
    std::string text;
    base::ReadFileToString(StatusFile(), &text);
    return text;
  }
  crescent::ConfigServiceOptions Options() const {
    crescent::ConfigServiceOptions options;
    options.config_folder = Config();
    options.status_file = StatusFile();
    options.shortcuts_move_file = MoveRecord();
    options.debounce = base::Milliseconds(50);
    return options;
  }
  base::ScopedTempDir dir;
};

// Every key a file can name has an accelerator, and reads back as the same key.
void KeyNames() {
  for (const std::string& name : config::KeyNames()) {
    const config::KeyChord chord{config::kKeyCtrl | config::kKeyAlt | config::kKeyShift | config::kKeyMeta | config::kKeyFn, name};
    const auto accelerator = crescent::AcceleratorForChord(chord);
    Check(accelerator && crescent::ChordForAccelerator(*accelerator) == std::make_optional(chord), name + ": to an accelerator and back");
  }
}

// Settings takes every key Windows ships with, and a choice saved with one is read back. Alt+F4 is the system's own.
void ShippedKeys() {
  const ui::Accelerator close(ui::VKEY_F4, ui::EF_ALT_DOWN);
  const auto windows = crescent::RegistryKeys(config::Os::kWindows);
  Check(windows.size() > 50, "the registry has Windows keys");
  for (const crescent::RegistryKey& entry : windows) {
    const std::string name = base::UTF16ToUTF8(crescent::FormatShortcut(entry.key));
    Check(crescent::IsSafeShortcut(entry.key, config::Os::kWindows) == (entry.key != close), name + ": Settings takes a shipped Windows key");
    Check(crescent::ParseShortcutKeys(crescent::FormatShortcut(entry.key)) == std::make_optional(entry.key), name + ": reads back");
  }
  const auto safe = [](int modifiers, ui::KeyboardCode key, config::Os os) {
    return crescent::IsSafeShortcut(ui::Accelerator(key, modifiers), os);
  };
  constexpr int kAlt = ui::EF_ALT_DOWN, kShift = ui::EF_SHIFT_DOWN, kCtrl = ui::EF_CONTROL_DOWN;
  for (const config::Os os : {config::Os::kWindows, config::Os::kLinux}) {
    Check(safe(kAlt, ui::VKEY_2, os) && safe(kAlt | kShift, ui::VKEY_M, os) && safe(kShift, ui::VKEY_ESCAPE, os), "Alt, Alt+Shift and Shift+Esc");
    Check(!safe(kAlt, ui::VKEY_TAB, os) && !safe(kAlt | kShift, ui::VKEY_TAB, os) && !safe(kAlt, ui::VKEY_ESCAPE, os) &&
              !safe(kAlt, ui::VKEY_SPACE, os) && !safe(kAlt, ui::VKEY_F4, os),
          "the system's Alt keys");
    Check(!safe(kShift, ui::VKEY_A, os) && !safe(0, ui::VKEY_A, os) && !safe(kAlt, ui::VKEY_MENU, os), "keys that type, and Alt alone");
  }
  Check(!safe(kCtrl | kAlt, ui::VKEY_K, config::Os::kWindows) && !safe(kCtrl | kAlt | kShift, ui::VKEY_K, config::Os::kWindows),
        "AltGr types on Windows");
  Check(safe(kCtrl | kAlt, ui::VKEY_K, config::Os::kLinux) && safe(kCtrl | kAlt, ui::VKEY_K, config::Os::kMac), "and is a key elsewhere");
  Check(!safe(kAlt, ui::VKEY_2, config::Os::kMac) && !safe(kShift, ui::VKEY_ESCAPE, config::Os::kMac), "macOS asks for Command or Control");

  TestingPrefServiceSimple prefs;
  prefs.registry()->RegisterDictionaryPref(crescent::kShortcutOverrides);
  crescent::SetShortcutOverrideForTesting(&prefs, IDC_NEW_TAB, ui::Accelerator(ui::VKEY_2, kAlt), crescent::ShortcutPriority::kBrowser);
  const auto saved = crescent::ReadShortcutOverrides(&prefs);
  Check(saved && saved->size() == (kOs == config::Os::kMac ? 0u : 1u), "a saved choice is read with the same rule");
}

void Run() {
  using crescent::ResolveBoundShortcut;
  World world;
  TestingPrefServiceSimple prefs;
  prefs.registry()->RegisterDictionaryPref(crescent::kShortcutOverrides);
  int changes = 0;
  const auto subscription = crescent::SubscribeFileKeymap(base::BindLambdaForTesting([&] { ++changes; }));

  auto service = std::make_unique<crescent::ConfigService>(world.Options());
  service->Start();
  crescent::FollowFileKeybindings(service.get());
  // As each window does when the saved choices change.
  PrefChangeRegistrar registrar;
  registrar.Init(&prefs);
  registrar.Add(crescent::kShortcutOverrides, base::BindLambdaForTesting([&] { crescent::ReportShortcutOverrides(service.get(), &prefs); }));
  Check(WaitUntil([&] { return service->loaded(); }), "the first load arrives");

  // ---- No file: nothing changes ----
  Check(crescent::ActiveFileKeymap() == crescent::FileKeymap() && changes == 0, "no file, no keymap");
  const auto plain = ResolveBoundShortcut(&prefs, Key("Mod+T"), crescent::kCommandBarCommand);
  Check(!plain.customized && plain.command == crescent::kCommandBarCommand, "no file: Mod+T is what the tables say");
  Check(!crescent::ChosenShortcut(&prefs, crescent::kCommandBarCommand), "no file: labels come from the platform");

  // ---- A saved file takes effect while running ----
  world.Write("commands.jsonc", kCommands);
  world.Write("keybindings.toml", kKeys);
  Check(WaitUntil([&] { return crescent::ActiveFileKeymap().targets.size() == 4; }), "the file is read and applied");
  Check(changes > 0, "windows are told");
  const auto runs = [&](const char* chord, std::optional<int> shipped = std::nullopt) {
    return ResolveBoundShortcut(&prefs, Key(chord), shipped);
  };
  Check(runs("Mod+K").command == IDC_NEW_TAB, "Mod+K opens a tab");
  Check(runs("Mod+Shift+F").command == crescent::kCommandBarCommand, "a second key for the command bar");
  Check(!runs("Mod+T", crescent::kCommandBarCommand).customized, "its shipped key stays with the tables");
  Check(runs("Mod+T").command == crescent::kCommandBarCommand, "and still works once its menu shows another key");
  Check(runs("Mod+Alt+9").command == IDC_FIND, "the table form");
  const auto off = runs("Mod+Shift+J", IDC_SHOW_DOWNLOADS);
  Check(off.customized && !off.command, "a key turned off runs nothing");
  Check(runs("Mod+J", IDC_SHOW_DOWNLOADS).command == IDC_SHOW_DOWNLOADS, "a key the file says nothing about is as before");
  const ui::Accelerator function(ui::VKEY_F6, Key("Mod+F6").modifiers() | ui::EF_FUNCTION_DOWN);
  Check(ResolveBoundShortcut(&prefs, function, std::nullopt).command == IDC_SHOW_HISTORY, "a function key the system marks with Fn");

  Check(crescent::BoundShortcutPriority(&prefs, IDC_FIND, Key("Mod+Alt+9")) == crescent::ShortcutPriority::kWebsite, "the line's priority");
  Check(crescent::BoundShortcutPriority(&prefs, crescent::kCommandBarCommand, Key("Mod+Shift+F")) == crescent::ShortcutPriority::kBrowser,
        "a plain line takes the command's");
  Check(!crescent::BoundShortcutPriority(&prefs, IDC_FIND, Key("Mod+F")), "a shipped key keeps the browser's own rule");
  Check(!crescent::BoundShortcutPriority(&prefs, IDC_FIND, std::nullopt), "and so does a question without a key");

  Check(crescent::ChosenShortcut(&prefs, crescent::kCommandBarCommand) == std::make_optional(std::make_optional(Key("Mod+Shift+F"))), "labels too");

  // ---- What has no command number ----
  const struct {
    const char* chord;
    const char* runs;
  } targets[] = {{"Mod+Alt+Shift+1", "left"}, {"Mod+Alt+Shift+2", "welcome"}, {"Mod+Alt+Shift+3", "guide"}, {"Mod+Alt+Shift+4", "entry user.board"}};
  // A target that is not there in a window (a mod's panel that is not on in its Profile) takes its key with it: the key is as if the file did not bind it.
  const auto absent = base::BindRepeating([](const std::string& id) { return id == "user.board"; });
  const auto unbound = ResolveBoundShortcut(&prefs, Key("Mod+Alt+Shift+4"), std::nullopt, absent);
  Check(!unbound.customized && !unbound.command, "a target that is not there takes no key");
  Check(ResolveBoundShortcut(&prefs, Key("Mod+Alt+Shift+4"), IDC_FIND, absent).command == IDC_FIND, "and leaves the key what it did");
  std::string ran;
  const crescent::KeybindingTargetActions actions = {
      .add_left_split = base::BindLambdaForTesting([&] { ran += "left"; }),
      .welcome = base::BindLambdaForTesting([&] { ran += "welcome"; }),
      .getting_started = base::BindLambdaForTesting([&] { ran += "guide"; }),
      .entry = base::BindLambdaForTesting([&](const std::string& id) { ran += "entry " + id; }),
  };
  for (const auto& target : targets) {
    const auto resolved = runs(target.chord);
    Check(resolved.command && crescent::IsKeyboardParityCommand(*resolved.command) && crescent::IsCrescentWindowCommand(*resolved.command),
          std::string(target.chord) + " goes down the command path");
    ran.clear();
    Check(resolved.command && crescent::DispatchKeybindingTarget(*resolved.command, actions) && ran == target.runs,
          std::string(target.chord) + " runs " + target.runs + ", ran " + ran);
  }
  Check(!crescent::DispatchKeybindingTarget(crescent::kLastEntryKeyId, actions), "a number that stands for nothing");
  Check(!crescent::DispatchKeybindingTarget(IDC_FIND, actions), "a command is not a target");
  // Keys for modes: a number of their own for each mode, and one each for mode.off and mode.show.
  const crescent::FileKeymap moded = crescent::BuildFileKeymap(config::ResolveKeybindings(
      "[all]\n\"Mod+Alt+1\" = \"mode:focus\"\n\"Mod+Alt+2\" = \"mode:work\"\n\"Mod+Alt+3\" = \"mode:focus\"\n\"Mod+Alt+4\" = \"mode.off\"\n\"Mod+Alt+5\" = \"mode.show\"\n", kOs, {}));
  Check(moded.keys.size() == 5 && moded.targets.size() == 4 && moded.targets.contains(crescent::kFirstModeKeyId) && moded.targets.at(crescent::kFirstModeKeyId) == "mode:focus" &&
            moded.targets.contains(crescent::kFirstModeKeyId + 1) && moded.targets.contains(crescent::kModeOffKeyId) && moded.targets.contains(crescent::kModeShowKeyId),
        "mode keys are bound, two keys of one mode to one number");
  // Keys for modes that are not there crowd out none that is: 33 of them before the one that has a file.
  std::string crowded = "[all]\n";
  const std::string_view letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456";
  for (size_t i = 0; i < letters.size(); ++i) crowded += base::StrCat({"\"Ctrl+Alt+Shift+", letters.substr(i, 1), "\" = \"mode:absent", base::NumberToString(i), "\"\n"});
  crowded += "\"Ctrl+Alt+Shift+9\" = \"mode:zed\"\n";
  const crescent::FileKeymap kept = crescent::BuildFileKeymap(config::ResolveKeybindings(crowded, kOs, {}), {"zed"});
  Check(kept.targets.size() == 32 && std::ranges::any_of(kept.targets, [](const auto& target) { return target.second == "mode:zed"; }), "the mode that has a file has its key");

  // ---- A choice an earlier Settings saved wins until it moves into the file ----
  crescent::SetShortcutOverrideForTesting(&prefs, crescent::kCommandBarCommand, Key("Mod+Shift+U"), crescent::ShortcutPriority::kBoth);
  Check(runs("Mod+Shift+U").command == crescent::kCommandBarCommand, "Settings' key works");
  const auto moved = runs("Mod+Shift+F");
  Check(moved.customized && !moved.command, "and the file's key for that command does not");
  Check(!runs("Mod+T", crescent::kCommandBarCommand).command, "nor the shipped one");
  Check(runs("Mod+K").command == IDC_NEW_TAB, "the file's other commands still apply");
  Check(crescent::ChosenShortcut(&prefs, crescent::kCommandBarCommand) == std::make_optional(std::make_optional(Key("Mod+Shift+U"))), "labels follow Settings");
  Check(crescent::BoundShortcutPriority(&prefs, crescent::kCommandBarCommand, Key("Mod+Shift+U")) == crescent::ShortcutPriority::kBoth, "and its priority");
  Check(WaitUntil([&] { return world.Status().find("command_bar.open has its own key in Settings") != std::string::npos; }),
        "config-status.json reports the clash");
  crescent::SetShortcutOverrideForTesting(&prefs, IDC_FIND, Key("Mod+K"), crescent::ShortcutPriority::kBrowser);
  Check(runs("Mod+K").command == IDC_FIND, "Settings' key wins over the file's");
  Check(WaitUntil([&] { return world.Status().find("is page.find in Settings") != std::string::npos; }), "that clash is reported too");
  prefs.ClearPref(crescent::kShortcutOverrides);
  Check(runs("Mod+K").command == IDC_NEW_TAB && runs("Mod+Shift+F").command == crescent::kCommandBarCommand, "the file is back");
  Check(WaitUntil([&] { return world.Status().find("in Settings > Shortcuts") == std::string::npos; }), "and the clashes are gone");

  // ---- A broken file keeps the last good keys ----
  const crescent::FileKeymap good = crescent::ActiveFileKeymap();
  world.Write("keybindings.toml", "[all]\n\"Mod+K\" = \n");
  Check(WaitUntil([&] { return service->status("keybindings.toml")->state == config::FileState::kError; }), "the mistake is seen");
  Check(crescent::ActiveFileKeymap() == good, "the keys stay");

  // ---- An entry that goes takes its key's meaning with it ----
  world.Write("keybindings.toml", kKeys);
  Check(WaitUntil([&] { return service->status("keybindings.toml")->state == config::FileState::kOk; }), "fixed");
  world.Write("commands.jsonc", R"({"commands": []})");
  Check(WaitUntil([&] { return crescent::ActiveFileKeymap().targets.size() == 3; }), "commands.jsonc changed: its key is no longer bound");
  Check(world.Status().find("commands.jsonc has no entry") != std::string::npos, "and the line is reported");

  world.Write("keybindings.toml", "[all]\n\"Mod+K\" = \"history.open\"\n");
  Check(WaitUntil([&] { return runs("Mod+K").command == IDC_SHOW_HISTORY; }), "a new version of the file replaces the old keys");
  Check(!runs("Mod+Shift+F").customized, "and nothing of the old one stays");
  CHECK(base::DeleteFile(world.Config().AppendASCII("keybindings.toml")));
  Check(WaitUntil([&] { return crescent::ActiveFileKeymap() == crescent::FileKeymap(); }), "no file again: the shipped keys");

  // ---- Another service ----
  // A service tells nobody that it is going, so the keys stay until another one is followed (a browser has one for its whole run).
  world.Write("keybindings.toml", kKeys);
  Check(WaitUntil([&] { return !crescent::ActiveFileKeymap().keys.empty(); }), "keys again");
  service.reset();
  World empty;
  service = std::make_unique<crescent::ConfigService>(empty.Options());
  service->Start();
  crescent::FollowFileKeybindings(service.get());
  Check(crescent::ActiveFileKeymap() == crescent::FileKeymap(), "nothing of the earlier service stays");
  empty.Write("keybindings.toml", "[all]\n\"Mod+K\" = \"history.open\"\n");
  Check(WaitUntil([&] { return runs("Mod+K").command == IDC_SHOW_HISTORY; }), "the new service is followed");
  service.reset();
}

// A key can name any entry of commands.jsonc: a page, an open, a chain or a program. Each key is bound and goes down the command path, and running it hands the entry's id to
// the browser, which runs it (command_actions.h: RunCommandFileEntry).
void EveryKindOfEntryIsBound() {
  World world;
  TestingPrefServiceSimple prefs;
  prefs.registry()->RegisterDictionaryPref(crescent::kShortcutOverrides);
  auto service = std::make_unique<crescent::ConfigService>(world.Options());
  service->Start();
  crescent::FollowFileKeybindings(service.get());
  Check(WaitUntil([&] { return service->loaded(); }), "the first load arrives");

  world.Write("commands.jsonc", R"({"commands": [
    {"id": "user.board", "title": "Board", "url": "https://example.com/board"},
    {"id": "user.note", "title": "Note", "run": ["scripts/add-note"]},
    {"id": "user.chain", "title": "Chain", "steps": ["user.board", {"wait_ms": 100}]},
    {"id": "user.opener", "title": "Opener", "open": {"url": "https://example.com/open", "in": "split"}}]})");
  world.Write("keybindings.toml", R"([all]
"Mod+Alt+Shift+4" = "user.board"
"Mod+Alt+Shift+5" = "user.note"
"Mod+Alt+Shift+6" = "user.chain"
"Mod+Alt+Shift+7" = "user.opener"
)");
  // All four entries are good, the chain with its two steps among them: a chain that was refused would leave this test with nothing to say about it.
  Check(WaitUntil([&] { return service->commands_resolved() && service->commands_resolved()->entries.size() == 4; }), "the four entries are kept");
  const config::CommandsResolved* resolved = service->commands_resolved();
  if (resolved == nullptr || resolved->entries.size() != 4) {
    Check(false, "nothing below can be read from a shorter list of entries");
    service.reset();
    return;
  }
  Check(resolved->warnings.empty(), "…and nothing is said against any of them");
  Check(resolved->entries[2].id == "user.chain" && resolved->entries[2].kind == config::CommandKind::kSteps && resolved->entries[2].steps.size() == 2 &&
            resolved->entries[2].steps[1].kind == config::StepKind::kWait && resolved->entries[2].steps[1].wait_ms == 100 && config::CommandRunsFromKey(resolved->entries[2]),
        "…the chain was accepted whole, and the browser runs it");
  Check(WaitUntil([&] { return crescent::ActiveFileKeymap().targets.size() == 4; }), "the file is read and applied: all four keys are bound");
  const crescent::FileKeymap keymap = crescent::ActiveFileKeymap();
  Check(keymap.targets.size() == 4 && keymap.keys.size() == 4, "every key that names an entry is bound");
  std::vector<std::string> ran;
  crescent::KeybindingTargetActions actions;
  actions.entry = base::BindLambdaForTesting([&](const std::string& id) { ran.push_back(id); });
  struct BoundKey {
    const char* chord;
    const char* id;
  };
  const std::vector<BoundKey> bound_keys = {{"Mod+Alt+Shift+4", "user.board"}, {"Mod+Alt+Shift+5", "user.note"}, {"Mod+Alt+Shift+6", "user.chain"}, {"Mod+Alt+Shift+7", "user.opener"}};
  for (const BoundKey& key : bound_keys) {
    const auto bound = crescent::ResolveBoundShortcut(&prefs, Key(key.chord), std::nullopt);
    Check(bound.command && crescent::IsKeybindingTargetId(*bound.command), std::string(key.chord) + ": the key goes down the command path");
    ran.clear();
    Check(bound.command && crescent::DispatchKeybindingTarget(*bound.command, actions) && ran == std::vector<std::string>{key.id}, std::string(key.chord) + ": and runs the entry " + key.id);
  }
  // The keys were resolved against these entries, so the file has nothing to say about them: no "is not a url entry", and no "runs only after its alias" (only a provider waits).
  Check(world.Status().find("is not a url entry") == std::string::npos && world.Status().find("runs only after its alias") == std::string::npos && world.Status().find("has no entry") == std::string::npos,
        "config-status.json does not say that an entry is not run by a key, or that it does not exist");
  service.reset();
}

// ---- What a key bound to an entry then does ----

// A window that records what an entry asks of it (command_actions.h).
class RecordingWindow final : public crescent::CommandActionsHost {
 public:
  std::vector<config::CommandEntry> entries;
  crescent::CommandWindowFacts facts;
  std::vector<std::string> log;
  std::vector<std::string> notices;

  uint64_t WindowId() const override { return 1; }
  crescent::CommandWindowFacts Facts() const override { return facts; }
  const std::vector<config::CommandEntry>& Entries() const override { return entries; }
  config::CommandContext Places() const override {
    config::CommandContext places;
    places.config_folder = "/srv/config";  // scripts/<name> resolves here
    return places;
  }
  base::FilePath DeclaredIn(const std::string&) const override { return base::FilePath(); }
  std::string ProgramsRefusal() const override { return std::string(); }
  std::string SwitchMode(const std::string& id) override {
    log.push_back("mode " + id);
    return id == "gone" ? "there is no mode gone" : std::string();
  }
  std::string RunCommand(const std::string& id) override {
    log.push_back("command " + id);
    return std::string();
  }
  void Open(const crescent::CommandOpenRequest& request, base::OnceCallback<void(std::string)> done) override {
    log.push_back("open " + (request.path.empty() ? request.url.spec() : request.path));
    std::move(done).Run(std::string());
  }
  // No path of these entries is there.
  void LookAtPaths(std::vector<crescent::CommandPathAsked> paths, base::OnceCallback<void(std::vector<crescent::CommandPathFacts>)> done) override {
    std::move(done).Run(std::vector<crescent::CommandPathFacts>(paths.size()));
  }
  uint64_t RunProgram(crescent::ScriptRequest request, base::OnceCallback<void(crescent::ScriptResult)> done) override {
    std::string line = "run";
    for (const std::string& argument : request.argv) line += " " + argument;
    log.push_back(line);
    crescent::ScriptResult result;
    result.started = true;
    result.run.outcome = config::HookRun::Outcome::kExited;
    std::move(done).Run(std::move(result));
    return 1;
  }
  void CancelProgram(uint64_t) override {}
  void ShowNotice(const std::u16string& text) override { notices.push_back(base::UTF16ToUTF8(text)); }
};

// What RunCommandFileEntry (command_bar.cc) does with the id a key hands it, as far as it goes without a browser window: the plan of the press and, for the runner, the run
// itself. Returns what the press came to.
std::string Press(crescent::CommandActions& runs, const std::shared_ptr<RecordingWindow>& window, const std::string& id) {
  window->log.clear();
  window->notices.clear();
  const config::CommandEntry* entry = nullptr;
  for (const config::CommandEntry& candidate : window->entries) {
    if (candidate.id == id) entry = &candidate;
  }
  if (!entry) return "no entry " + id;
  crescent::CommandPlanFacts facts;
  facts.title = base::UTF8ToUTF16(window->facts.title);
  facts.off_the_record = window->facts.private_window;
  facts.entries = &window->entries;
  const crescent::CommandKeyPress press = crescent::PlanCommandKeyPress(*entry, nullptr, crescent::CommandPageURL(window->facts.page), facts);
  switch (press.kind) {
    case crescent::CommandKeyPress::Kind::kNotOffered:
      return crescent::CommandNotOfferedText(entry->title);
    case crescent::CommandKeyPress::Kind::kWaitInBar:
      return "bar " + base::UTF16ToUTF8(press.bar.prefill);
    case crescent::CommandKeyPress::Kind::kOpen:
      return "open " + press.url.spec();
    case crescent::CommandKeyPress::Kind::kRunner: {
      crescent::CommandRunRequest request;
      request.entry = *entry;
      const std::string refused = runs.Run(window, std::move(request));
      Check(WaitUntil([&] { return runs.running_for_testing() == 0; }), id + ": the run ends");
      return refused.empty() ? "runs" : refused;
    }
    case crescent::CommandKeyPress::Kind::kNothing:
      return "nothing: " + press.problem;
  }
  NOTREACHED();
}

void AKeyRunsItsEntry() {
  const config::ParseResult parsed = config::ParseJsonc(R"({"commands": [
    {"id": "user.board", "title": "Board", "url": "https://example.com/board"},
    {"id": "user.search", "title": "Search", "url": "https://example.com/?q={query}", "aliases": ["se"]},
    {"id": "user.note", "title": "Note", "run": ["scripts/add-note", "{url}"]},
    {"id": "user.chain", "title": "Chain", "steps": ["user.board", {"wait_ms": 100}, {"open": "https://example.com/{title}"}]},
    {"id": "user.chain_note", "title": "Chain Note", "steps": [{"open": "https://example.com/first"}, "user.note"]},
    {"id": "user.opener", "title": "Opener", "open": {"url": "https://example.com/open/{title}", "in": "split"}},
    {"id": "user.elsewhere", "title": "Elsewhere", "sites": ["github.com"], "run": ["scripts/add-note"]}]})");
  Check(parsed.ok, "the entries parse");
  const config::CommandsResolved resolved = config::ResolveCommands(parsed.value);
  Check(resolved.entries.size() == 7 && resolved.warnings.empty(), "…and are all kept");
  auto window = std::make_shared<RecordingWindow>();
  window->entries = resolved.entries;
  window->facts.page = GURL("https://example.com/");
  window->facts.title = "Hello";
  crescent::CommandActions runs;
  const auto log = [&] {
    std::string out;
    for (const std::string& line : window->log) out += (out.empty() ? "" : " | ") + line;
    return out;
  };

  Check(Press(runs, window, "user.board") == "open https://example.com/board", "a key opens a url entry's page");
  Check(Press(runs, window, "user.search") == "bar se ", "…opens the bar with the alias typed for a search");
  Check(Press(runs, window, "user.note") == "runs" && log() == "run scripts/add-note https://example.com/", "…runs a program with the page's address: " + log());
  Check(Press(runs, window, "user.chain") == "runs" && log() == "open https://example.com/board | open https://example.com/Hello", "…runs a chain's steps: " + log());
  Check(Press(runs, window, "user.chain_note") == "runs" && log() == "open https://example.com/first | run scripts/add-note https://example.com/", "…and a chain with a program: " + log());
  Check(Press(runs, window, "user.opener") == "runs" && log() == "open https://example.com/open/Hello", "…and a page with a place of its own: " + log());
  const std::string elsewhere = Press(runs, window, "user.elsewhere");
  Check(elsewhere == "Elsewhere: it is only offered on its own sites, and this page is not one of them" && window->notices == std::vector<std::string>{elsewhere} && window->log.empty(),
        "a program kept to other sites does not run from a key, and a notice says so: " + elsewhere);

  // A private or guest window (0.7).
  window->facts.private_window = true;
  Check(Press(runs, window, "user.note") == "Note is not offered in a private window" && window->log.empty(), "a key does not hand a private page to a program");
  Check(Press(runs, window, "user.chain_note") == "Chain Note is not offered in a private window" && window->log.empty(), "…not through a chain either, before any of it runs: " + log());
  Check(Press(runs, window, "user.board") == "open https://example.com/board", "…while a url entry works as anywhere");
  Check(Press(runs, window, "user.opener") == "runs" && log() == "open https://example.com/open/Hello", "…and so does an open that uses {title}: " + log());
  Check(Press(runs, window, "user.chain") == "runs" && log() == "open https://example.com/board | open https://example.com/Hello", "…and a chain of opens that do: " + log());
}

// ---- Settings > Shortcuts (issue #282, PR 4) ----

const char* const kOwnSection = kOs == config::Os::kMac ? "[macos]" : kOs == config::Os::kWindows ? "[windows]" : "[linux]";

void RegisterShortcutPrefs(TestingPrefServiceSimple& prefs) {
  prefs.registry()->RegisterDictionaryPref(crescent::kShortcutOverrides);
  prefs.registry()->RegisterDictionaryPref(crescent::kShortcutOverridesBackup);
  prefs.registry()->RegisterBooleanPref(crescent::kShortcutOverridesMoved, false);
}

std::string Read(const base::FilePath& file) {
  std::string text;
  base::ReadFileToString(file, &text);
  return text;
}

bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

config::KeybindingsChange Change(config::KeybindingsChange::Kind kind, const char* id, const char* chord = nullptr) {
  config::KeybindingsChange change;
  change.kind = kind;
  change.id = id;
  if (chord) change.chord = config::ParseKeyChord(chord, kOs).chord;
  return change;
}

// Waits for the answer.
config::KeybindingsSaved Save(crescent::ConfigService* service, PrefService* prefs, config::KeybindingsChange change) {
  std::optional<config::KeybindingsSaved> answer;
  crescent::SaveKeybindings(service, prefs, std::move(change), {},
                            base::BindLambdaForTesting([&](config::KeybindingsSaved result) { answer = std::move(result); }));
  Check(WaitUntil([&] { return answer.has_value(); }), "the write answers");
  return answer.value_or(config::KeybindingsSaved());
}

void SettingsPage() {
  using crescent::ShortcutKeyInEffect;
  using crescent::ShortcutKeySource;
  using crescent::ShortcutKeysOf;
  using Kind = config::KeybindingsChange::Kind;
  World world;
  TestingPrefServiceSimple prefs;
  RegisterShortcutPrefs(prefs);
  const base::FilePath file = world.Config().AppendASCII("keybindings.toml");
  auto service = std::make_unique<crescent::ConfigService>(world.Options());
  service->Start();
  crescent::FollowFileKeybindings(service.get());
  Check(WaitUntil([&] { return service->loaded(); }), "loaded");
  const auto keys = [&] { return ShortcutKeysOf(service.get(), &prefs, crescent::kCommandBarCommand); };
  const std::vector<ShortcutKeyInEffect> shipped = {{Key("Mod+T"), ShortcutKeySource::kDefault}};
  const std::vector<ShortcutKeyInEffect> recorded = {{Key("Mod+Shift+9"), ShortcutKeySource::kFile}};
  Check(keys() == shipped && crescent::KeybindingsCannotSave(service.get()).empty(), "no file: the shipped key, and it can be saved");

  // ---- Record: the file, then the keys in effect ----
  Check(Save(service.get(), &prefs, Change(Kind::kRecord, "command_bar.open", "Mod+Shift+9")).ok, "record");
  Check(Has(Read(file), std::string(kOwnSection) + "\n\"Mod+Shift+9\" = \"command_bar.open\"\n\"Mod+T\" = \"\"\n"), "the file says so: " + Read(file));
  Check(WaitUntil([&] { return keys() == recorded; }), "the reload gives the new key, from the file");
  Check(crescent::ResolveBoundShortcut(&prefs, Key("Mod+Shift+9"), std::nullopt).command == crescent::kCommandBarCommand, "and it runs");
  const auto old = crescent::ResolveBoundShortcut(&prefs, Key("Mod+T"), crescent::kCommandBarCommand);
  Check(old.customized && !old.command, "the replaced key runs nothing");

  // ---- A key of the file is taken ----
  std::string before = Read(file);
  const auto clash = Save(service.get(), &prefs, Change(Kind::kRecord, "page.find", "Mod+Shift+9"));
  Check(!clash.ok && clash.taken && clash.taken->id == "command_bar.open" && Read(file) == before, "refused, and nothing written");
  Check(crescent::DescribeKeybindingsResult(clash).find(u"is already used by Open Command Bar.") != std::u16string::npos, "in words");

  // ---- Reset ----
  const auto reset = Save(service.get(), &prefs, Change(Kind::kReset, "command_bar.open"));
  Check(reset.ok && reset.still_taken.empty() && crescent::DescribeKeybindingsResult(reset).empty(), "reset");
  Check(!Has(Read(file), "command_bar.open") && !Has(Read(file), "Mod+T"), "its lines are gone");
  Check(WaitUntil([&] { return keys() == shipped; }), "the shipped key is back");

#if BUILDFLAG(IS_MAC)
  // ---- The lines that are not one key, as a command's row names them ----
  world.Write("keybindings.toml",
              "[macos]\n\"Mod+G A\" = \"page.find\"\n\"hold:Alt\" = \"page.find\"\n\"hold:Ctrl\" = \"page.find\"\n\"hold:Cmd\" = \"page.find\"\n\"hold:Shift\" = \"page.find\"\n"
              "\"hold:Fn\" = \"tab.new\"\n\"mouse:4\" = \"page.find\"\n");
  const std::vector<std::u16string> named = {u"\u2318G A", u"Hold Option", u"Hold Control", u"Hold Command", u"Hold Shift", u"mouse:4"};
  Check(WaitUntil([&] { return crescent::ShortcutTriggersOf(service.get(), IDC_FIND) == named; }), "a command's sequences, held modifiers and buttons");
  Check(crescent::ShortcutTriggersOf(service.get(), IDC_NEW_TAB) == std::vector<std::u16string>{u"Hold Fn"}, "each command has its own");
#endif

  // ---- A file with a mistake is not touched ----
  before = "# mine\n[all]\n\"Mod+K\" = \n";
  world.Write("keybindings.toml", before);
  Check(WaitUntil([&] { return service->status("keybindings.toml")->state == config::FileState::kError; }), "the mistake is seen");
  Check(crescent::KeybindingsCannotSave(service.get()) == "Can't save: keybindings.toml has a mistake on line 3.", "the line Settings shows");
  Check(keys() == shipped, "the rows keep the last good keys");
  Check(!Save(service.get(), &prefs, Change(Kind::kRecord, "command_bar.open", "Mod+Shift+9")).ok && Read(file) == before, "no write");
  // Reset All that can't save leaves the choices that have not moved, and says nothing happened.
  crescent::SetShortcutOverrideForTesting(&prefs, IDC_FIND, Key("Mod+Shift+6"), crescent::ShortcutPriority::kBrowser);
  const base::DictValue waiting = prefs.GetDict(crescent::kShortcutOverrides).Clone();
  Check(!Save(service.get(), &prefs, Change(Kind::kResetAll, "")).ok && Read(file) == before, "nor by Reset All");
  Check(prefs.GetDict(crescent::kShortcutOverrides) == waiting && !prefs.GetBoolean(crescent::kShortcutOverridesMoved) &&
            prefs.GetDict(crescent::kShortcutOverridesBackup).empty(),
        "and the saved choices are as they were");
  prefs.ClearPref(crescent::kShortcutOverrides);

#if BUILDFLAG(IS_POSIX)
  // ---- Nor one that is read-only or a link ----
  before = "# mine\n";
  world.Write("keybindings.toml", before);
  Check(WaitUntil([&] { return service->status("keybindings.toml")->state == config::FileState::kOk; }), "fixed");
  CHECK(base::SetPosixFilePermissions(file, base::FILE_PERMISSION_READ_BY_USER));
  Check(!Save(service.get(), &prefs, Change(Kind::kRecord, "command_bar.open", "Mod+Shift+9")).ok && Read(file) == before, "read-only");
  CHECK(base::DeleteFile(file));
  const base::FilePath elsewhere = world.dir.GetPath().AppendASCII("elsewhere.toml");
  CHECK(base::WriteFile(elsewhere, before));
  CHECK(base::CreateSymbolicLink(elsewhere, file));
  Check(!Save(service.get(), &prefs, Change(Kind::kRecord, "command_bar.open", "Mod+Shift+9")).ok && Read(elsewhere) == before && base::IsLink(file), "a link");
#endif

  // ---- A run that may not write the person's files ----
  service.reset();
  World guarded;
  TestingPrefServiceSimple untouched;
  RegisterShortcutPrefs(untouched);
  auto options = guarded.Options();
  options.may_save_themes = false;
  service = std::make_unique<crescent::ConfigService>(std::move(options));
  service->Start();
  Check(WaitUntil([&] { return service->loaded(); }), "loaded");
  Check(Has(crescent::KeybindingsCannotSave(service.get()), "its own data folder"), "it says why");
  crescent::SetShortcutOverrideForTesting(&untouched, IDC_FIND, Key("Mod+Shift+9"), crescent::ShortcutPriority::kBrowser);
  crescent::MoveSavedShortcuts(service.get(), &untouched);
  Check(!Save(service.get(), &untouched, Change(Kind::kRecord, "command_bar.open", "Mod+Shift+6")).ok, "no write");
  Check(!base::PathExists(guarded.Config().AppendASCII("keybindings.toml")) && !untouched.GetBoolean(crescent::kShortcutOverridesMoved) &&
            !untouched.GetDict(crescent::kShortcutOverrides).empty(),
        "no file, and the saved choices stay");
  service.reset();
}

// A service for `world`, once it has loaded.
std::unique_ptr<crescent::ConfigService> Loaded(const World& world, std::optional<crescent::ConfigServiceOptions> options = std::nullopt) {
  auto service = std::make_unique<crescent::ConfigService>(options ? std::move(*options) : world.Options());
  service->Start();
  Check(WaitUntil([&] { return service->loaded(); }), "loaded");
  return service;
}

// Past what KeybindingsCannotSave looks at: the write itself.
config::KeybindingsSaved Write(crescent::ConfigService* service, config::KeybindingsChange change) {
  std::optional<config::KeybindingsSaved> answer;
  service->ChangeKeybindings(std::move(change), base::BindLambdaForTesting([&](config::KeybindingsSaved result) { answer = std::move(result); }));
  Check(WaitUntil([&] { return answer.has_value(); }), "the write answers");
  return answer.value_or(config::KeybindingsSaved());
}

// The saved choices move before the first change made in Settings, as a write of their own, once.
void MoveBeforeAChange() {
  using Kind = config::KeybindingsChange::Kind;
  World world;
  TestingPrefServiceSimple prefs;
  RegisterShortcutPrefs(prefs);
  const base::FilePath file = world.Config().AppendASCII("keybindings.toml");
  crescent::SetShortcutOverrideForTesting(&prefs, crescent::kCommandBarCommand, Key("Mod+Shift+9"), crescent::ShortcutPriority::kBrowser);
  const base::DictValue saved = prefs.GetDict(crescent::kShortcutOverrides).Clone();
  auto service = Loaded(world);
  const auto first = Save(service.get(), &prefs, Change(Kind::kRecord, "command_bar.open", "Mod+Shift+7"));
  Check(first.ok, "record while a choice waits: " + first.message);
  const std::string recorded = Read(file);
  Check(Has(recorded, "# Moved from Settings") && Has(recorded, "\"Mod+Shift+7\"") && !Has(recorded, "\"Mod+Shift+9\""), "moved, then replaced: " + recorded);
  Check(prefs.GetDict(crescent::kShortcutOverrides).empty() && prefs.GetBoolean(crescent::kShortcutOverridesMoved) &&
            prefs.GetDict(crescent::kShortcutOverridesBackup) == saved,
        "cleared, with the copy kept");
  service.reset();

  // A move that fails stops every change, Reset All included, and keeps the choices.
  World stuck;
  TestingPrefServiceSimple waiting;
  RegisterShortcutPrefs(waiting);
  const std::string inline_table = std::string(kOs == config::Os::kMac ? "macos" : kOs == config::Os::kWindows ? "windows" : "linux") +
                                   " = { \"Mod+Alt+9\" = \"history.open\" }\n";
  stuck.Write("keybindings.toml", inline_table);
  crescent::SetShortcutOverrideForTesting(&waiting, IDC_FIND, Key("Mod+Shift+9"), crescent::ShortcutPriority::kBrowser);
  service = Loaded(stuck);
  const auto refused = Save(service.get(), &waiting, Change(Kind::kRecord, "command_bar.open", "Mod+Shift+7"));
  Check(!refused.ok && Has(refused.message, "inline table") && Read(stuck.Config().AppendASCII("keybindings.toml")) == inline_table &&
            !waiting.GetDict(crescent::kShortcutOverrides).empty(),
        "no change on top of choices that did not move: " + refused.message);
  const auto all = Save(service.get(), &waiting, Change(Kind::kResetAll, ""));
  Check(!all.ok && !waiting.GetDict(crescent::kShortcutOverrides).empty() && !waiting.GetBoolean(crescent::kShortcutOverridesMoved) &&
            !base::PathExists(stuck.MoveRecord()),
        "nor Reset All, which would lose them: " + all.message);
  service.reset();

  // The same where Reset All alone would find nothing to change, and say it worked.
  World empty;
  const std::string empty_table = std::string(kOs == config::Os::kMac ? "macos" : kOs == config::Os::kWindows ? "windows" : "linux") + " = {}\n";
  empty.Write("keybindings.toml", empty_table);
  service = Loaded(empty);
  const auto nothing = Save(service.get(), &waiting, Change(Kind::kResetAll, ""));
  Check(!nothing.ok && !waiting.GetDict(crescent::kShortcutOverrides).empty() && !waiting.GetBoolean(crescent::kShortcutOverridesMoved) &&
            Read(empty.Config().AppendASCII("keybindings.toml")) == empty_table,
        "Reset All with nothing of its own to write still waits for the move: " + nothing.message);
  service.reset();
}

// Choices are read one by one: one for a command that is gone leaves the others working and moving.
void RetiredCommand() {
  World world;
  TestingPrefServiceSimple prefs;
  RegisterShortcutPrefs(prefs);
  crescent::SetShortcutOverrideForTesting(&prefs, IDC_FIND, Key("Mod+Shift+9"), crescent::ShortcutPriority::kBrowser);
  base::DictValue dict = prefs.GetDict(crescent::kShortcutOverrides).Clone();
  base::DictValue gone;
  gone.Set("key", 0);
  gone.Set("modifiers", 0);
  gone.Set("priority", "browser");
  dict.FindDict("bindings")->Set("999999", std::move(gone));
  prefs.SetDict(crescent::kShortcutOverrides, dict.Clone());
  Check(crescent::ResolveBoundShortcut(&prefs, Key("Mod+Shift+9"), std::nullopt).command == IDC_FIND, "the readable choice applies");
  auto service = Loaded(world);
  std::optional<config::KeybindingsSaved> answer;
  crescent::MoveSavedShortcuts(service.get(), &prefs, base::BindLambdaForTesting([&](config::KeybindingsSaved result) { answer = std::move(result); }));
  Check(WaitUntil([&] { return answer.has_value(); }) && answer->ok && answer->skipped.size() == 1, "the readable choice moves");
  Check(Has(Read(world.Config().AppendASCII("keybindings.toml")), "\"Mod+Shift+9\""), "into the file");
  Check(WaitUntil([&] { return Has(world.Status(), "command number 999999 was not moved"); }), "the other is listed: " + world.Status());
  Check(prefs.GetDict(crescent::kShortcutOverridesBackup) == dict, "and the whole of it is copied");
  service.reset();
}

// Only the person's own plain file in a plain folder is written, by every path.
void LinkedElsewhere() {
#if BUILDFLAG(IS_POSIX)
  using Kind = config::KeybindingsChange::Kind;
  {
    World world;
    TestingPrefServiceSimple prefs;
    RegisterShortcutPrefs(prefs);
    const base::FilePath dotfiles = world.dir.GetPath().AppendASCII("dotfiles");
    CHECK(base::CreateDirectory(dotfiles));
    CHECK(base::DeleteFile(world.Config()));
    CHECK(base::CreateSymbolicLink(dotfiles, world.Config()));
    const std::string mine = "# mine\n";
    world.Write("keybindings.toml", mine);
    auto service = Loaded(world);
    Check(crescent::KeybindingsCannotSave(service.get()) == "Can't save: your config folder is a link (managed elsewhere).", "the line Settings shows");
    for (Kind kind : {Kind::kRecord, Kind::kReset, Kind::kResetAll}) {
      Check(!Save(service.get(), &prefs, Change(kind, "command_bar.open", "Mod+Shift+9")).ok, "no save into a linked folder");
      const auto written = Write(service.get(), Change(kind, "command_bar.open", "Mod+Shift+9"));
      Check(Read(world.Config().AppendASCII("keybindings.toml")) == mine && (kind != Kind::kRecord || Has(written.message, "is a link")),
            "nor by the write itself: " + written.message);
    }
    service.reset();
  }
  World world;
  const std::string mine = "# mine\n";
  world.Write("keybindings.toml", mine);
  CHECK_EQ(link(world.Config().AppendASCII("keybindings.toml").value().c_str(), world.dir.GetPath().AppendASCII("second").value().c_str()), 0);
  auto service = Loaded(world);
  const auto written = Write(service.get(), Change(Kind::kRecord, "command_bar.open", "Mod+Shift+9"));
  Check(!written.ok && Has(written.message, "is a link") && Read(world.Config().AppendASCII("keybindings.toml")) == mine, "a second name: " + written.message);
  service.reset();
#endif
}

// Whether anything in the config folder has the name of a file not yet in place.
bool HasTemporary(const World& world) {
  base::FileEnumerator files(world.Config(), /*recursive=*/false, base::FileEnumerator::FILES);
  for (base::FilePath path = files.Next(); !path.empty(); path = files.Next()) {
    if (Has(path.BaseName().MaybeAsASCII(), ".crescent-tmp-")) return true;
  }
  return false;
}

// The file has its name through the whole write, the backup is a copy made first, and a save made before the last look is kept.
void SaveMeetsAnEditor() {
  using Kind = config::KeybindingsChange::Kind;
  const std::string original = "# mine\n";
  const std::string theirs = "# saved by hand\n";
  {
    World world;
    const base::FilePath file = world.Config().AppendASCII("keybindings.toml");
    const base::FilePath backup = world.Config().AppendASCII("keybindings.toml.bak");
    world.Write("keybindings.toml", original);
    world.Write("keybindings.toml.bak", "# an older one\n");
    std::vector<int> phases;
    auto options = world.Options();
    options.before_replace_for_testing = base::BindLambdaForTesting([&](int phase) {
      phases.push_back(phase);
      Check(Read(file) == original && Read(backup) == original, "at step " + std::to_string(phase) + " the file is in place and the backup is its copy");
    });
    auto service = Loaded(world, std::move(options));
    Check(Write(service.get(), Change(Kind::kRecord, "command_bar.open", "Mod+Shift+9")).replaced, "written");
    Check(phases == std::vector<int>{1, 2, 5} && Has(Read(file), "Mod+Shift+9") && Read(backup) == original && !HasTemporary(world), "and nothing is left over");
    service.reset();
  }
  struct Case {
    const char* name;
    int phase;
    bool file_there;
    bool atomic;  // a new file renamed over the old one, as many editors save
  };
  for (const Case& each : {Case{"in place, after the backup", 1, true, false}, Case{"in place, before the last look", 2, true, false},
                           Case{"a rename, before the last look", 2, true, true}, Case{"a file that appears", 2, false, false},
                           Case{"a file that appears after the last look", 5, false, false}}) {
    World world;
    const base::FilePath file = world.Config().AppendASCII("keybindings.toml");
    if (each.file_there) world.Write("keybindings.toml", original);
    auto options = world.Options();
    options.before_replace_for_testing = base::BindLambdaForTesting([&](int phase) {
      if (phase != each.phase) return;
      if (each.atomic) {
        const base::FilePath temp = world.Config().AppendASCII("editor.swp");
        CHECK(base::WriteFile(temp, theirs));
        CHECK(base::ReplaceFile(temp, file, nullptr));
      } else {
        CHECK(base::WriteFile(file, theirs));
      }
    });
    auto service = Loaded(world, std::move(options));
    const auto written = Write(service.get(), Change(Kind::kRecord, "command_bar.open", "Mod+Shift+9"));
    Check(!written.ok && !written.replaced && written.message == "keybindings.toml changed while saving; try again",
          std::string(each.name) + ": " + written.message);
    Check(Read(file) == theirs && !HasTemporary(world), std::string(each.name) + ": their text is the file: " + Read(file));
    service.reset();
  }
}

// What a crash left of a write is removed at the next start, before Settings decides whether it can save; nothing that only looks like it is.
void Leftovers() {
  using Kind = config::KeybindingsChange::Kind;
  World world;
  TestingPrefServiceSimple prefs;
  RegisterShortcutPrefs(prefs);
  const base::FilePath file = world.Config().AppendASCII("keybindings.toml");
  world.Write("keybindings.toml", "# mine\n");
  const auto in_config = [&](const char* name) { return world.Config().AppendASCII(name); };
  const std::vector<const char*> ours = {".keybindings.toml.crescent-tmp-0123456789ABCDEF", ".settings.toml.bak.crescent-tmp-0123456789ABCDEF",
                                         ".links.toml.bak.1700000000-1.crescent-tmp-0123456789ABCDEF", ".commands.jsonc.crescent-tmp-0123456789ABCDEF",
                                         ".commands.jsonc.bak.1700000000.crescent-tmp-0123456789ABCDEF"};
  const std::vector<const char*> theirs = {".keybindings.toml.crescent-tmp-mine", ".notes.txt.crescent-tmp-0123456789ABCDEF",
                                           ".keybindings.toml.old.crescent-tmp-0123456789ABCDEF", ".keybindings.toml.bak.mine.crescent-tmp-0123456789ABCDEF",
                                           ".links.toml.bak.---.crescent-tmp-0123456789ABCDEF", ".links.toml.bak.1700000000-0.crescent-tmp-0123456789ABCDEF",
                                           // Never made: no rolling backup of a .jsonc file, and no numbered backup of a file Reset and the migrations leave alone.
                                           ".commands.jsonc.bak.crescent-tmp-0123456789ABCDEF",
                                           ".keybindings.toml.bak.1700000000.crescent-tmp-0123456789ABCDEF"};
  for (const char* name : ours) CHECK(base::WriteFile(in_config(name), "half"));
  for (const char* name : theirs) CHECK(base::WriteFile(in_config(name), "mine"));
#if BUILDFLAG(IS_POSIX)
  // An earlier build could stop between naming a new file and dropping its temporary name, which leaves a second name for the file.
  const base::FilePath second = in_config(".keybindings.toml.crescent-tmp-FEDCBA9876543210");
  CHECK_EQ(link(file.value().c_str(), second.value().c_str()), 0);
#endif
  auto service = Loaded(world);
  Check(crescent::KeybindingsCannotSave(service.get()).empty(), "Settings can save: " + crescent::KeybindingsCannotSave(service.get()));
  for (const char* name : ours) Check(!base::PathExists(in_config(name)), std::string("removed at the start: ") + name);
  for (const char* name : theirs) Check(base::PathExists(in_config(name)), std::string("not ours, so kept: ") + name);
  const auto written = Save(service.get(), &prefs, Change(Kind::kRecord, "command_bar.open", "Mod+Shift+9"));
  Check(written.ok, "written: " + written.message);
  service.reset();

  // A write that is under way keeps its temporary file, whatever else cleans up meanwhile.
  auto options = world.Options();
  options.before_replace_for_testing = base::BindLambdaForTesting([&](int phase) {
    if (phase == 2) crescent::ConfigService::RemoveLeftoversForTesting(world.Config());
  });
  service = Loaded(world, std::move(options));
  const auto busy = Write(service.get(), Change(Kind::kRecord, "command_bar.open", "Mod+Shift+7"));
  Check(busy.ok && Has(Read(file), "Mod+Shift+7"), "the write in progress goes through: " + busy.message);
  service.reset();

  // A run that may not write the person's folder removes nothing from it; nor does any run from a linked folder.
  CHECK(base::WriteFile(in_config(ours.front()), "half"));
  options = world.Options();
  options.may_save_themes = false;
  service = Loaded(world, std::move(options));
  Check(base::PathExists(in_config(ours.front())), "not by a run that does not write there");
  service.reset();
#if BUILDFLAG(IS_POSIX)
  World linked;
  const base::FilePath dotfiles = linked.dir.GetPath().AppendASCII("dotfiles");
  CHECK(base::CreateDirectory(dotfiles));
  CHECK(base::DeleteFile(linked.Config()));
  CHECK(base::CreateSymbolicLink(dotfiles, linked.Config()));
  CHECK(base::WriteFile(linked.Config().AppendASCII(ours.front()), "half"));
  service = Loaded(linked);
  Check(base::PathExists(dotfiles.AppendASCII(ours.front())), "not from a linked folder");
  service.reset();
#endif
}

// A missing file is made by one rename that replaces nothing: a stop leaves either no file or the whole of it, and a disk that cannot do that gets no file.
void FirstCreate() {
  using Kind = config::KeybindingsChange::Kind;
  World world;
  TestingPrefServiceSimple prefs;
  RegisterShortcutPrefs(prefs);
  const base::FilePath file = world.Config().AppendASCII("keybindings.toml");
  auto options = world.Options();
  options.cannot_create_for_testing = true;
  auto service = Loaded(world, std::move(options));
  const auto refused = Write(service.get(), Change(Kind::kRecord, "command_bar.open", "Mod+Shift+9"));
  Check(!refused.ok && refused.message == "Crescent can't safely create keybindings.toml on this disk; create it yourself", "refused: " + refused.message);
  Check(!base::PathExists(file) && !HasTemporary(world), "and nothing is made");
  service.reset();
#if BUILDFLAG(IS_POSIX)
  // The file that is made has one name from the first moment: it is never two names for one file, which would read as a link.
  options = world.Options();
  options.before_replace_for_testing = base::BindLambdaForTesting([&](int phase) {
    if (phase == 5) Check(!base::PathExists(file) && HasTemporary(world), "before the rename there is only the temporary file");
  });
  service = Loaded(world, std::move(options));
  Check(Write(service.get(), Change(Kind::kRecord, "command_bar.open", "Mod+Shift+9")).ok && !HasTemporary(world), "after it only the file");
  base::stat_wrapper_t info;
  Check(base::File::Stat(file, &info) == 0 && info.st_nlink == 1 && (info.st_mode & 07777) == 0600, "one name, this user's alone");
  service.reset();
#endif
}

// The new file has the old one's mode, group, access list and attributes; where one can't be kept, nothing is written.
void Metadata() {
#if BUILDFLAG(IS_MAC)
  using Kind = config::KeybindingsChange::Kind;
  const auto access = [](const base::FilePath& path) {
    std::string text;
    if (acl_t list = acl_get_file(path.value().c_str(), ACL_TYPE_EXTENDED)) {
      if (char* written = acl_to_text(list, nullptr)) {
        text = written;
        acl_free(written);
      }
      acl_free(list);
    }
    return text;
  };
  const auto attribute = [](const base::FilePath& path) {
    std::string value(16, '\0');
    const ssize_t size = getxattr(path.value().c_str(), "user.crescent.test", value.data(), value.size(), 0, 0);
    return size < 0 ? std::string() : value.substr(0, static_cast<size_t>(size));
  };
  {
    World world;
    const base::FilePath file = world.Config().AppendASCII("keybindings.toml");
    world.Write("keybindings.toml", "# mine\n");
    CHECK_EQ(chmod(file.value().c_str(), 0640), 0);
    CHECK_EQ(setxattr(file.value().c_str(), "user.crescent.test", "kept", 4, 0, 0), 0);
    acl_t everyone = acl_from_text("!#acl 1\ngroup:ABCDEFAB-CDEF-ABCD-EFAB-CDEF0000000C:everyone:12:allow:readattr\n");
    CHECK(everyone);
    CHECK_EQ(acl_set_file(file.value().c_str(), ACL_TYPE_EXTENDED, everyone), 0);
    acl_free(everyone);
    const std::string list = access(file);
    auto service = Loaded(world);
    const auto written = Write(service.get(), Change(Kind::kRecord, "command_bar.open", "Mod+Shift+9"));
    Check(written.ok, "written: " + written.message);
    int mode = 0;
    Check(base::GetPosixFilePermissions(file, &mode) && mode == 0640, "the mode");
    Check(attribute(file) == "kept", "the attribute");
    Check(!list.empty() && access(file) == list, "the access list");
    service.reset();
  }
  // A group this user is not in (a file brought from /private/tmp has wheel's) cannot be given to a new file.
  World world;
  const base::FilePath file = world.Config().AppendASCII("keybindings.toml");
  CHECK_EQ(chown(world.Config().value().c_str(), static_cast<uid_t>(-1), getgid()), 0);
  base::ScopedTempDir wheel;
  CHECK(wheel.CreateUniqueTempDirUnderPath(base::FilePath("/private/tmp")));
  const base::FilePath made = wheel.GetPath().AppendASCII("keybindings.toml");
  CHECK(base::WriteFile(made, "# mine\n"));
  CHECK_EQ(rename(made.value().c_str(), file.value().c_str()), 0);
  base::stat_wrapper_t info;
  CHECK_EQ(base::File::Stat(file, &info), 0);
  if (info.st_gid != 0 || getgid() == 0 || geteuid() == 0) {
    std::cout << "file_keybindings: no group to lose here; that check is skipped\n";
    return;
  }
  auto service = Loaded(world);
  const auto written = Write(service.get(), Change(Kind::kRecord, "command_bar.open", "Mod+Shift+9"));
  Check(!written.ok && written.message == "keybindings.toml has permissions Crescent can't keep; edit the file", "refused: " + written.message);
  CHECK_EQ(base::File::Stat(file, &info), 0);
  Check(Read(file) == "# mine\n" && info.st_gid == 0 && !HasTemporary(world), "and nothing changed");
  service.reset();
#endif
}

// A config folder that takes no new file: nothing is moved, nothing is cleared, and Settings says why.
void ReadOnlyFolder() {
#if BUILDFLAG(IS_POSIX)
  using Kind = config::KeybindingsChange::Kind;
  if (geteuid() == 0) return;
  World world;
  TestingPrefServiceSimple prefs;
  RegisterShortcutPrefs(prefs);
  crescent::SetShortcutOverrideForTesting(&prefs, IDC_FIND, Key("Mod+Shift+9"), crescent::ShortcutPriority::kBrowser);
  const base::DictValue saved = prefs.GetDict(crescent::kShortcutOverrides).Clone();
  CHECK_EQ(chmod(world.Config().value().c_str(), 0500), 0);
  auto service = Loaded(world);
  Check(crescent::KeybindingsCannotSave(service.get()) == "Can't save: your config folder is read-only.",
        "the line Settings shows: " + crescent::KeybindingsCannotSave(service.get()));
  std::optional<config::KeybindingsSaved> answer;
  crescent::MoveSavedShortcuts(service.get(), &prefs, base::BindLambdaForTesting([&](config::KeybindingsSaved result) { answer = std::move(result); }));
  Check(WaitUntil([&] { return answer.has_value(); }) && !answer->ok, "the move fails");
  const auto kept = [&] {
    return prefs.GetDict(crescent::kShortcutOverrides) == saved && !prefs.GetBoolean(crescent::kShortcutOverridesMoved) &&
           Has(Read(world.MoveRecord()), "\"done\":false");
  };
  Check(kept(), "the choices stay, and the record says the move is not done");
  Check(!Save(service.get(), &prefs, Change(Kind::kResetAll, "")).ok && kept(), "Reset All is off and clears nothing");
  CHECK_EQ(chmod(world.Config().value().c_str(), 0700), 0);
  service->ReloadAll();
  Check(WaitUntil([&] { return crescent::KeybindingsCannotSave(service.get()).empty(); }), "writable again");
  service.reset();
#endif
}

// The move's record is a file of its own: written before keybindings.toml, marked done after it, and the truth whatever Local State still holds.
void CrashDuringTheMove() {
  using Kind = config::KeybindingsChange::Kind;
  using crescent::ShortcutKeyInEffect;
  using crescent::ShortcutKeySource;
  World world;
  TestingPrefServiceSimple prefs;
  RegisterShortcutPrefs(prefs);
  const base::FilePath file = world.Config().AppendASCII("keybindings.toml");
  crescent::SetShortcutOverrideForTesting(&prefs, IDC_FIND, Key("Mod+Shift+9"), crescent::ShortcutPriority::kBrowser);
  const base::DictValue saved = prefs.GetDict(crescent::kShortcutOverrides).Clone();
  std::string unfinished;  // the record as it is when the file is about to be written
  std::string moved_text;  // what the move wrote, before the change that waited for it
  bool written_first = true;
  auto options = world.Options();
  options.before_replace_for_testing = base::BindLambdaForTesting([&](int phase) {
    if (phase == 5 && unfinished.empty()) {
      unfinished = Read(world.MoveRecord());
      written_first = base::PathExists(file);
    } else if (phase == 1 && !unfinished.empty() && moved_text.empty()) {
      moved_text = Read(file);  // the next write, which has not touched the file yet
    }
  });
  auto service = Loaded(world, std::move(options));
  Check(Save(service.get(), &prefs, Change(Kind::kRecord, "page.find", "Mod+Shift+Y")).ok, "record while a choice waits");
  Check(Has(unfinished, "\"from\":\"" + crescent::KeybindingsHash(std::nullopt) + "\"") && Has(unfinished, "\"done\":false") && !written_first,
        "the record is on disk before the file is written: " + unfinished);
  Check(Has(Read(world.MoveRecord()), "\"done\":true"), "and says done after it");
  const std::string recorded = Read(file);
  service.reset();

  // The next start finds Local State as it was before the move: it was never saved.
  const auto restart = [&](const std::string& record) {
    CHECK(base::WriteFile(world.MoveRecord(), record));
    prefs.ClearPref(crescent::kShortcutOverridesMoved);
    prefs.SetDict(crescent::kShortcutOverrides, saved.Clone());
    service = Loaded(world);
    std::optional<config::KeybindingsSaved> answer;
    crescent::MoveSavedShortcuts(service.get(), &prefs, base::BindLambdaForTesting([&](config::KeybindingsSaved result) { answer = std::move(result); }));
    Check(WaitUntil([&] { return answer.has_value(); }) && answer->ok, "the start's answer");
    Check(prefs.GetBoolean(crescent::kShortcutOverridesMoved) && prefs.GetDict(crescent::kShortcutOverrides).empty() &&
              Has(Read(world.MoveRecord()), "\"done\":true"),
          "noted as done");
  };
  const std::vector<ShortcutKeyInEffect> one = {{Key("Mod+Shift+Y"), ShortcutKeySource::kFile}};
  restart(Read(world.MoveRecord()));
  Check(Read(file) == recorded && crescent::ShortcutKeysOf(service.get(), &prefs, IDC_FIND) == one, "Find has the recorded key alone: " + Read(file));
  service.reset();

  const std::string kept_theirs =
      "Your shortcuts from Settings were not moved because keybindings.toml changed first; Crescent kept the file as you wrote it";

  // Stopped after the write and before the record said done. (The record `unfinished` holds is the first move's: its `to` is the text that move wrote, which the
  // change recorded after it has replaced, so the file here is put back to that.)
  world.Write("keybindings.toml", moved_text);
  restart(unfinished);
  Check(Read(file) == moved_text, "the write landed: nothing more: " + Read(file));
  Check(!Has(world.Status(), kept_theirs), "and there is nothing to say about it: " + world.Status());
  service.reset();

  // The file was edited by hand since: nothing is written.
  world.Write("keybindings.toml", "# edited since\n");
  restart(unfinished);
  Check(Read(file) == "# edited since\n", "left as edited: " + Read(file));
  Check(WaitUntil([&] { return Has(world.Status(), kept_theirs); }), "config-status.json says the choices were not moved: " + world.Status());
  service.reset();

  // Stopped before the write: the file is as it was, so the move is made now.
  CHECK(base::DeleteFile(file));
  restart(unfinished);
  Check(Has(Read(file), "\"Mod+Shift+9\""), "moved now: " + Read(file));
  service.reset();

  // A hand save after that later try read the file, and while it is writing (0: before the write reads it again): their text stays, and the move counts as done.
  for (int at : {0, 1, 2}) {
    World hand;
    TestingPrefServiceSimple waiting;
    RegisterShortcutPrefs(waiting);
    const std::string was = "# mine\n";
    hand.Write("keybindings.toml", was);
    CHECK(base::WriteFile(hand.MoveRecord(), "{\"done\":false,\"from\":\"" + crescent::KeybindingsHash(was) + "\",\"to\":\"" +
                                                  crescent::KeybindingsHash(std::string("planned")) + "\"}"));
    crescent::SetShortcutOverrideForTesting(&waiting, IDC_FIND, Key("Mod+Shift+9"), crescent::ShortcutPriority::kBrowser);
    auto saving = hand.Options();
    saving.before_replace_for_testing = base::BindLambdaForTesting([&](int phase) {
      if (phase == at) hand.Write("keybindings.toml", "# saved by hand\n");
    });
    saving.before_move_write_for_testing = base::BindLambdaForTesting([&] {
      if (at == 0) hand.Write("keybindings.toml", "# saved by hand\n");
    });
    service = Loaded(hand, std::move(saving));
    std::optional<config::KeybindingsSaved> answer;
    crescent::MoveSavedShortcuts(service.get(), &waiting, base::BindLambdaForTesting([&](config::KeybindingsSaved result) { answer = std::move(result); }));
    Check(WaitUntil([&] { return answer.has_value(); }) && answer->ok && waiting.GetBoolean(crescent::kShortcutOverridesMoved), "done");
    Check(Read(hand.Config().AppendASCII("keybindings.toml")) == "# saved by hand\n" && Has(Read(hand.MoveRecord()), "\"done\":true"),
          "and nothing is written over their save, at step " + std::to_string(at));
    Check(WaitUntil([&] { return Has(hand.Status(), "Crescent kept the file as you wrote it"); }), "and config-status.json says so: " + hand.Status());
    service.reset();
  }

  // A change of the file's time alone while that try writes is no edit: the choices stay, and the next try moves them.
  World touched;
  TestingPrefServiceSimple waiting;
  RegisterShortcutPrefs(waiting);
  const base::FilePath keys = touched.Config().AppendASCII("keybindings.toml");
  const std::string was = "# mine\n";
  touched.Write("keybindings.toml", was);
  CHECK(base::WriteFile(touched.MoveRecord(), "{\"done\":false,\"from\":\"" + crescent::KeybindingsHash(was) + "\",\"to\":\"" +
                                                   crescent::KeybindingsHash(std::string("planned")) + "\"}"));
  crescent::SetShortcutOverrideForTesting(&waiting, IDC_FIND, Key("Mod+Shift+9"), crescent::ShortcutPriority::kBrowser);
  bool touch = true;
  auto touching = touched.Options();
  touching.before_replace_for_testing = base::BindLambdaForTesting([&](int phase) {
    const base::Time earlier = base::Time::Now() - base::Hours(1);
    if (phase == 2 && touch) CHECK(base::TouchFile(keys, earlier, earlier));
  });
  service = Loaded(touched, std::move(touching));
  std::optional<config::KeybindingsSaved> answer;
  const auto done = [&] { return base::BindLambdaForTesting([&](config::KeybindingsSaved result) { answer = std::move(result); }); };
  crescent::MoveSavedShortcuts(service.get(), &waiting, done());
  Check(WaitUntil([&] { return answer.has_value(); }) && !answer->ok && answer->file_changed, "the write is refused");
  Check(Read(keys) == was && Has(Read(touched.MoveRecord()), "\"done\":false") && !waiting.GetBoolean(crescent::kShortcutOverridesMoved) &&
            !waiting.GetDict(crescent::kShortcutOverrides).empty() && !Has(touched.Status(), kept_theirs),
        "and nothing is taken for an edit: " + touched.Status());
  touch = false;
  answer.reset();
  crescent::MoveSavedShortcuts(service.get(), &waiting, done());
  Check(WaitUntil([&] { return answer.has_value(); }) && answer->ok && Has(Read(keys), "\"Mod+Shift+9\""), "the next try makes the move: " + Read(keys));
  service.reset();
}

// What came of the move is listed even where the file's own warnings fill the list.
void MoveNoteBeyondTheCap() {
  World world;
  TestingPrefServiceSimple prefs;
  RegisterShortcutPrefs(prefs);
  std::string full = "[all]\n";
  for (int i = 0; i < 60; ++i) full += "\"nokey" + base::NumberToString(i) + "\" = \"\"\n";
  world.Write("keybindings.toml", full);
  CHECK(base::WriteFile(world.MoveRecord(), "{\"done\":false,\"from\":\"" + crescent::KeybindingsHash(std::string("was")) + "\",\"to\":\"" +
                                                crescent::KeybindingsHash(std::string("planned")) + "\"}"));
  crescent::SetShortcutOverrideForTesting(&prefs, IDC_FIND, Key("Mod+Shift+9"), crescent::ShortcutPriority::kBrowser);
  auto service = Loaded(world);
  Check(Has(world.Status(), "\"moreWarnings\": 10"), "the file alone fills the list: " + world.Status());
  std::optional<config::KeybindingsSaved> answer;
  crescent::MoveSavedShortcuts(service.get(), &prefs, base::BindLambdaForTesting([&](config::KeybindingsSaved result) { answer = std::move(result); }));
  Check(WaitUntil([&] { return answer.has_value(); }) && answer->ok, "the move is over");
  Check(WaitUntil([&] { return Has(world.Status(), "Crescent kept the file as you wrote it"); }) && Has(world.Status(), "\"moreWarnings\": 11"),
        "the move's line is listed, and one of the file's is counted instead: " + world.Status());
  service.reset();
}

// A move with nothing to write is recorded like any other: a later start does not bring the old key back beside a new one.
void NothingToWrite() {
  using Kind = config::KeybindingsChange::Kind;
  World world;
  TestingPrefServiceSimple prefs;
  RegisterShortcutPrefs(prefs);
  const base::FilePath file = world.Config().AppendASCII("keybindings.toml");
  world.Write("keybindings.toml", std::string(kOwnSection) + "\n\"Mod+Shift+9\" = \"page.find\"\n\"Mod+F\" = \"\"\n");
  crescent::SetShortcutOverrideForTesting(&prefs, IDC_FIND, Key("Mod+Shift+9"), crescent::ShortcutPriority::kBrowser);
  const base::DictValue saved = prefs.GetDict(crescent::kShortcutOverrides).Clone();
  auto service = Loaded(world);
  Check(Save(service.get(), &prefs, Change(Kind::kRecord, "page.find", "Mod+Shift+Y")).ok, "record Mod+Shift+Y");
  const std::string recorded = Read(file);
  service.reset();
  prefs.ClearPref(crescent::kShortcutOverridesMoved);
  prefs.SetDict(crescent::kShortcutOverrides, saved.Clone());
  service = Loaded(world);
  std::optional<config::KeybindingsSaved> answer;
  crescent::MoveSavedShortcuts(service.get(), &prefs, base::BindLambdaForTesting([&](config::KeybindingsSaved result) { answer = std::move(result); }));
  Check(WaitUntil([&] { return answer.has_value(); }) && answer->ok && Read(file) == recorded, "nothing is written: " + Read(file));
  const std::vector<crescent::ShortcutKeyInEffect> one = {{Key("Mod+Shift+Y"), crescent::ShortcutKeySource::kFile}};
  Check(crescent::ShortcutKeysOf(service.get(), &prefs, IDC_FIND) == one, "Find has one key");
  service.reset();
}

// Where the record cannot be written nothing is converted, and where it cannot be marked done nothing else is changed.
void RecordFails() {
  using Kind = config::KeybindingsChange::Kind;
  const std::string said = std::string(kOwnSection) + "\n\"Mod+Shift+9\" = \"page.find\"\n\"Mod+F\" = \"\"\n";
  for (const std::string& start : {std::string("# mine\n"), said}) {
    World world;
    TestingPrefServiceSimple prefs;
    RegisterShortcutPrefs(prefs);
    world.Write("keybindings.toml", start);
    crescent::SetShortcutOverrideForTesting(&prefs, IDC_FIND, Key("Mod+Shift+9"), crescent::ShortcutPriority::kBrowser);
    const base::DictValue saved = prefs.GetDict(crescent::kShortcutOverrides).Clone();
    const base::FilePath not_a_folder = world.dir.GetPath().AppendASCII("not-a-folder");
    CHECK(base::WriteFile(not_a_folder, ""));
    auto options = world.Options();
    options.shortcuts_move_file = not_a_folder.AppendASCII(crescent::kShortcutsMoveFileName);
    auto service = Loaded(world, std::move(options));
    const auto answer = Save(service.get(), &prefs, Change(Kind::kRecord, "command_bar.open", "Mod+Shift+7"));
    Check(!answer.ok && Has(answer.message, "can't write Shortcuts Move.json"), "it says why: " + answer.message);
    Check(Read(world.Config().AppendASCII("keybindings.toml")) == start && prefs.GetDict(crescent::kShortcutOverrides) == saved &&
              !prefs.GetBoolean(crescent::kShortcutOverridesMoved),
          "nothing converted, and the choices stay");
    Check(WaitUntil([&] { return Has(world.Status(), "were not moved into keybindings.toml: Crescent can't write Shortcuts Move.json"); }),
          "config-status.json says why: " + world.Status());
    service.reset();
  }
  World world;
  TestingPrefServiceSimple prefs;
  RegisterShortcutPrefs(prefs);
  crescent::SetShortcutOverrideForTesting(&prefs, IDC_FIND, Key("Mod+Shift+9"), crescent::ShortcutPriority::kBrowser);
  // With a choice that cannot be read (a command that is gone).
  base::DictValue with_gone = prefs.GetDict(crescent::kShortcutOverrides).Clone();
  base::DictValue gone;
  gone.Set("key", 0);
  gone.Set("modifiers", 0);
  gone.Set("priority", "browser");
  with_gone.FindDict("bindings")->Set("999999", std::move(gone));
  prefs.SetDict(crescent::kShortcutOverrides, std::move(with_gone));
  // And one that cannot be moved: the file gives its key to another command.
  world.Write("keybindings.toml", "[all]\n\"Mod+Y\" = \"history.open\"\n");
  crescent::SetShortcutOverrideForTesting(&prefs, IDC_PRINT, Key("Mod+Y"), crescent::ShortcutPriority::kBrowser);
  const char* const print_left = "saved in Settings for page.print";
  auto options = world.Options();
  std::string unfinished;
  // From the file's write on, the record's name is taken by a folder, so it cannot be marked done.
  options.before_replace_for_testing = base::BindLambdaForTesting([&](int phase) {
    if (phase != 5 || base::DirectoryExists(world.MoveRecord())) return;
    unfinished = Read(world.MoveRecord());
    CHECK(base::DeleteFile(world.MoveRecord()));
    CHECK(base::CreateDirectory(world.MoveRecord()));
    CHECK(base::WriteFile(world.MoveRecord().AppendASCII("in the way"), ""));
  });
  auto service = Loaded(world, std::move(options));
  const auto answer = Save(service.get(), &prefs, Change(Kind::kRecord, "command_bar.open", "Mod+Shift+7"));
  const std::string text = Read(world.Config().AppendASCII("keybindings.toml"));
  Check(!answer.ok && Has(text, "\"Mod+Shift+9\"") && !Has(text, "Mod+Shift+7"), "the change that waited is not made: " + text);
  Check(answer.message == "Your shortcuts were written, but Crescent couldn't record that the move finished", "and says what happened: " + answer.message);
  Check(!prefs.GetDict(crescent::kShortcutOverrides).empty() && !prefs.GetBoolean(crescent::kShortcutOverridesMoved), "and the choices stay");
  const char* unrecorded = "couldn't record that the move finished";
  Check(WaitUntil([&] { return Has(world.Status(), unrecorded); }) && Has(world.Status(), print_left),
        "config-status.json says so, and what was left out: " + world.Status());
  // The record can be written again: the next try of the same session records the move as done, and the line of the failed one goes.
  CHECK(base::DeletePathRecursively(world.MoveRecord()));
  CHECK(base::WriteFile(world.MoveRecord(), unfinished));
  std::optional<config::KeybindingsSaved> again;
  crescent::MoveSavedShortcuts(service.get(), &prefs, base::BindLambdaForTesting([&](config::KeybindingsSaved result) { again = std::move(result); }));
  Check(WaitUntil([&] { return again.has_value(); }) && again->ok && Has(Read(world.MoveRecord()), "\"done\":true"), "recorded");
  Check(WaitUntil([&] { return !Has(world.Status(), unrecorded); }) && Has(world.Status(), "command number 999999 was not moved") &&
            Has(world.Status(), print_left),
        "the failure is no longer listed, and what was left out still is: " + world.Status());
  service.reset();
}

// A record that is not as Crescent writes it says nothing about the file: the choices stay, nothing is changed, and the record is left as it is.
void DamagedRecord() {
  using Kind = config::KeybindingsChange::Kind;
  const std::string mine = "# mine\n";
  const std::string hash = crescent::KeybindingsHash(mine);
  const auto record = [](const std::string& from, const std::string& to) {
    return "{\"done\":false,\"from\":\"" + from + "\",\"to\":\"" + to + "\"}";
  };
  std::string upper = hash;
  for (char& c : upper) c = c >= 'a' && c <= 'f' ? static_cast<char>(c - 'a' + 'A') : c;
  const std::vector<std::string> damaged = {record("", ""),         record("", hash),          record(hash, ""),
                                            record("x", hash),      record(hash, "whatever"),  record(hash.substr(1), hash),
                                            record(hash + "0", hash), record(upper, hash),     record("None", hash),
                                            record(hash, hash) + std::string(200000, ' ')};
  // How the record's name is taken: by one of the texts above, then by what is not a plain file of its own.
  size_t others = 0;
#if BUILDFLAG(IS_POSIX)
  others = 3;  // a pipe, a symbolic link and a second name, each holding or leading to a record that is otherwise right
#endif
  for (size_t i = 0; i < damaged.size() + others; ++i) {
    World world;
    TestingPrefServiceSimple prefs;
    RegisterShortcutPrefs(prefs);
    world.Write("keybindings.toml", mine);
    crescent::SetShortcutOverrideForTesting(&prefs, IDC_FIND, Key("Mod+Shift+9"), crescent::ShortcutPriority::kBrowser);
    const base::DictValue saved = prefs.GetDict(crescent::kShortcutOverrides).Clone();
    const base::FilePath elsewhere = world.dir.GetPath().AppendASCII("elsewhere");
    if (i < damaged.size()) {
      CHECK(base::WriteFile(world.MoveRecord(), damaged[i]));
    } else {
#if BUILDFLAG(IS_POSIX)
      CHECK(base::WriteFile(elsewhere, record(hash, hash)));
      if (i == damaged.size()) CHECK_EQ(mkfifo(world.MoveRecord().value().c_str(), 0600), 0);
      if (i == damaged.size() + 1) CHECK(base::CreateSymbolicLink(elsewhere, world.MoveRecord()));
      if (i == damaged.size() + 2) CHECK_EQ(link(elsewhere.value().c_str(), world.MoveRecord().value().c_str()), 0);
#endif
    }
    auto service = Loaded(world);
    const auto answer = Save(service.get(), &prefs, Change(Kind::kRecord, "command_bar.open", "Mod+Shift+7"));
    const std::string what = "damaged record " + std::to_string(i) + ": " + answer.message;
    Check(!answer.ok && Has(answer.message, "can't read Shortcuts Move.json"), what);
    Check(Read(world.Config().AppendASCII("keybindings.toml")) == mine && prefs.GetDict(crescent::kShortcutOverrides) == saved &&
              !prefs.GetBoolean(crescent::kShortcutOverridesMoved),
          "nothing changed and the choices stay, " + what);
    if (i < damaged.size()) Check(Read(world.MoveRecord()) == damaged[i], "the record is left as it is, " + what);
    service.reset();
  }
}

// A change made while the move is still under way waits for it; a move with nothing to write is done all the same.
void MoveAtOnce() {
  using Kind = config::KeybindingsChange::Kind;
  {
    World world;
    TestingPrefServiceSimple prefs;
    RegisterShortcutPrefs(prefs);
    const base::FilePath file = world.Config().AppendASCII("keybindings.toml");
    crescent::SetShortcutOverrideForTesting(&prefs, IDC_FIND, Key("Mod+Shift+9"), crescent::ShortcutPriority::kBrowser);
    auto service = Loaded(world);
    std::optional<config::KeybindingsSaved> move;
    crescent::MoveSavedShortcuts(service.get(), &prefs, base::BindLambdaForTesting([&](config::KeybindingsSaved result) { move = std::move(result); }));
    const auto change = Save(service.get(), &prefs, Change(Kind::kRecord, "command_bar.open", "Mod+Shift+7"));
    Check(change.ok && move && move->ok, "both answer: " + change.message);
    const std::string text = Read(file);
    Check(Has(text, "\"Mod+Shift+9\"") && Has(text, "\"Mod+Shift+7\"") && text.find("# Moved from") == text.rfind("# Moved from"), "moved once: " + text);
    service.reset();
  }
  World world;
  TestingPrefServiceSimple prefs;
  RegisterShortcutPrefs(prefs);
  const std::string said = std::string(kOwnSection) + "\n\"Mod+Shift+9\" = \"page.find\"\n\"Mod+F\" = \"\"\n";
  world.Write("keybindings.toml", said);
  crescent::SetShortcutOverrideForTesting(&prefs, IDC_FIND, Key("Mod+Shift+9"), crescent::ShortcutPriority::kBrowser);
  auto service = Loaded(world);
  std::optional<config::KeybindingsSaved> answer;
  crescent::MoveSavedShortcuts(service.get(), &prefs, base::BindLambdaForTesting([&](config::KeybindingsSaved result) { answer = std::move(result); }));
  Check(WaitUntil([&] { return answer.has_value(); }) && answer->ok && prefs.GetBoolean(crescent::kShortcutOverridesMoved) &&
            Has(Read(world.MoveRecord()), "\"done\":true") && Read(world.Config().AppendASCII("keybindings.toml")) == said &&
            !base::PathExists(world.Config().AppendASCII("keybindings.toml.bak")),
        "the file says it already: done without a write");
  service.reset();
}

// Recording the key that is shown, and what the reader skipped, on the Shortcuts page. (Not a Ctrl+Alt key: Windows says a word about those.)
void EditorAndWarning() {
  using Kind = config::KeybindingsChange::Kind;
  World world;
  TestingPrefServiceSimple prefs;
  RegisterShortcutPrefs(prefs);
  world.Write("keybindings.toml", "[all]\n\"Mod+Shift+Y\" = \"command_bar.open\"\n");
  auto service = Loaded(world);
  Check(crescent::ShortcutFileWarning(service.get()).empty(), "nothing to warn about");
  const auto keys = [&] { return crescent::ShortcutKeysOf(service.get(), &prefs, crescent::kCommandBarCommand); };
  Check(keys().size() == 2, "the file's key and the shipped one");
  crescent::ShortcutDraft draft;
  draft.text = draft.initial_text = crescent::FormatShortcut(Key("Mod+Shift+Y"));
  draft.initial_binding = Key("Mod+Shift+Y");
  bool invalid = false;
  Check(!crescent::ShortcutDraftChange("command_bar.open", draft, &invalid) && !invalid, "an untouched editor saves nothing");
  draft.recorded = true;
  const auto change = crescent::ShortcutDraftChange("command_bar.open", draft, &invalid);
  Check(change && change->kind == Kind::kRecord && !invalid, "a recorded key is saved, even the one shown");
  if (change) Check(Save(service.get(), &prefs, *change).ok, "saved");
  Check(WaitUntil([&] { return keys().size() == 1 && keys().front().key == Key("Mod+Shift+Y"); }), "it is the command's only key");

  const char* const reserved = kOs == config::Os::kMac ? "Mod+Space" : "Alt+Tab";
  world.Write("keybindings.toml", std::string("[all]\n\"") + reserved + "\" = \"history.open\"\n");
  Check(WaitUntil([&] { return !crescent::ShortcutFileWarning(service.get()).empty(); }), "a key the system keeps is said");
  const std::u16string warning = crescent::ShortcutFileWarning(service.get());
  Check(warning.starts_with(u"keybindings.toml, line 2: ") && warning.find(u"so Crescent can't use it") != std::u16string::npos, "with its line");

  // A mistake under another system's header names that system, since the page shows no header.
  const bool mac = kOs == config::Os::kMac;
  world.Write("keybindings.toml", std::string(mac ? "[linux]" : "[macos]") + "\n\"nope\" = \"tab.new\"\n");
  Check(WaitUntil([&] { return crescent::ShortcutFileWarning(service.get()).starts_with(mac ? u"keybindings.toml, line 2: on Linux: " : u"keybindings.toml, line 2: on macOS: "); }),
        "and another system's by its name");
  service.reset();
}

// The priority the editor starts from is the configured one. In full screen the browser gives a key to the website first; recording another key there writes
// what is configured all the same.
void EditorPriority() {
  World world;
  TestingPrefServiceSimple prefs;
  RegisterShortcutPrefs(prefs);
  world.Write("keybindings.toml", "[all]\n\"Mod+Shift+9\" = { command = \"page.print\", priority = \"browser\" }\n");
  auto service = Loaded(world);
  crescent::FollowFileKeybindings(service.get());
  using crescent::ShortcutPriority;
  Check(crescent::PriorityWithLine(ShortcutPriority::kWebsite, ShortcutPriority::kBrowser, /*ordinary_window=*/true, /*fullscreen=*/true,
                                   /*claimed=*/false) == ShortcutPriority::kWebsite,
        "full screen gives the website the key as it is pressed");
  Check(crescent::ShortcutEditorPriority(&prefs, IDC_FIND, Key("Mod+F")) == config::CommandPriority::kBoth, "Find's own priority");
  Check(crescent::ShortcutEditorPriority(&prefs, IDC_FIND, std::nullopt) == config::CommandPriority::kBoth, "also without a key");
  Check(crescent::ShortcutEditorPriority(&prefs, IDC_PRINT, Key("Mod+Shift+9")) == config::CommandPriority::kBrowser, "the file's line for the key shown");
  crescent::ShortcutDraft draft;
  draft.initial_binding = Key("Mod+F");
  draft.priority = draft.initial_priority = crescent::ShortcutEditorPriority(&prefs, IDC_FIND, draft.initial_binding);
  draft.recorded = true;
  draft.initial_text = crescent::FormatShortcut(Key("Mod+F"));
  draft.text = crescent::FormatShortcut(Key("Mod+Shift+7"));
  bool invalid = false;
  const auto change = crescent::ShortcutDraftChange("page.find", draft, &invalid);
  Check(change && !change->priority && !invalid, "a recorded key writes no priority of its own accord");
  crescent::SetShortcutOverrideForTesting(&prefs, IDC_FIND, Key("Mod+Shift+8"), crescent::ShortcutPriority::kWebsite);
  Check(crescent::ShortcutEditorPriority(&prefs, IDC_FIND, Key("Mod+Shift+8")) == config::CommandPriority::kWebsite, "a choice still saved in Settings");
  service.reset();
}

// The one-time move of the choices an earlier Settings saved, as a start of the browser makes it.
void Move() {
  World world;
  TestingPrefServiceSimple prefs;
  RegisterShortcutPrefs(prefs);
  const base::FilePath file = world.Config().AppendASCII("keybindings.toml");
  crescent::SetShortcutOverrideForTesting(&prefs, crescent::kCommandBarCommand, Key("Mod+Shift+9"), crescent::ShortcutPriority::kBoth);
  crescent::SetShortcutOverrideForTesting(&prefs, IDC_FIND, std::nullopt, crescent::ShortcutPriority::kBrowser);
  crescent::SetShortcutOverrideForTesting(&prefs, IDC_NEW_TAB, Key("Mod+K"), crescent::ShortcutPriority::kBrowser);
  const base::DictValue saved = prefs.GetDict(crescent::kShortcutOverrides).Clone();

  // ---- A write that fails leaves them for the next start ----
  const std::string broken = "[all]\n\"Mod+K\" = \n";
  world.Write("keybindings.toml", broken);
  auto service = std::make_unique<crescent::ConfigService>(world.Options());
  service->Start();
  std::optional<config::KeybindingsSaved> answer;
  const auto done = [&] { return base::BindLambdaForTesting([&](config::KeybindingsSaved result) { answer = std::move(result); }); };
  crescent::MoveSavedShortcuts(service.get(), &prefs, done());
  Check(WaitUntil([&] { return answer.has_value(); }) && !answer->ok, "the move is refused");
  Check(Read(file) == broken && prefs.GetDict(crescent::kShortcutOverrides) == saved && !prefs.GetBoolean(crescent::kShortcutOverridesMoved),
        "the file and the saved choices are as they were");
  Check(prefs.GetDict(crescent::kShortcutOverridesBackup) == saved, "with a copy already made");
  Check(WaitUntil([&] { return Has(world.Status(), "The shortcuts saved in Settings were not moved into keybindings.toml: "); }),
        "config-status.json says why: " + world.Status());
  service.reset();

  // ---- The next start ----
  const std::string mine = "# my keys\n" + std::string(kOwnSection) + "\n\"Mod+K\" = \"history.open\" # mine\n";
  world.Write("keybindings.toml", mine);
  service = std::make_unique<crescent::ConfigService>(world.Options());
  service->Start();
  crescent::FollowFileKeybindings(service.get());
  answer.reset();
  crescent::MoveSavedShortcuts(service.get(), &prefs, done());
  Check(WaitUntil([&] { return answer.has_value(); }) && answer->ok, "moved");
  const std::string moved = Read(file);
  Check(moved.starts_with(mine), "the person's lines and comments are byte for byte: " + moved);
  Check(Has(moved, "\"Mod+Shift+9\" = { command = \"command_bar.open\", priority = \"both\" }\n") && Has(moved, "\"Mod+T\" = \"\"\n") &&
            Has(moved, "\"Mod+F\" = \"\"\n") && !Has(moved, "tab.new"),
        "the saved choices as lines: " + moved);
  Check(answer->skipped.size() == 1, "the one the file already answers is left out");
  Check(WaitUntil([&] { return Has(world.Status(), "the key saved in Settings for tab.new, with priority "); }), "and config-status.json lists it");
  Check(prefs.GetDict(crescent::kShortcutOverrides).empty() && prefs.GetBoolean(crescent::kShortcutOverridesMoved) &&
            prefs.GetDict(crescent::kShortcutOverridesBackup) == saved,
        "cleared, with the copy kept");
  Check(WaitUntil([&] { return crescent::ResolveBoundShortcut(&prefs, Key("Mod+Shift+9"), std::nullopt).command == crescent::kCommandBarCommand; }),
        "the moved key runs from the file");
  Check(crescent::ResolveBoundShortcut(&prefs, Key("Mod+K"), std::nullopt).command == IDC_SHOW_HISTORY, "the file's own line won");

  // ---- Once only ----
  crescent::SetShortcutOverrideForTesting(&prefs, IDC_FIND, Key("Mod+Shift+6"), crescent::ShortcutPriority::kBrowser);
  bool again = false;
  crescent::MoveSavedShortcuts(service.get(), &prefs, base::BindLambdaForTesting([&](config::KeybindingsSaved) { again = true; }));
  base::RunLoop().RunUntilIdle();
  Check(!again && Read(file) == moved && crescent::ReadShortcutOverrides(&prefs)->empty(), "nothing is moved or read a second time");
  service.reset();
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  CHECK(base::i18n::InitializeICU());  // GURL's IDNA tables
  TestTimeouts::Initialize();
#if !BUILDFLAG(IS_MAC)
  // Key names in messages are words there ("Ctrl"), not symbols.
  base::FilePath generated;
  CHECK(base::PathService::Get(base::DIR_GEN_TEST_DATA_ROOT, &generated));
  ui::ResourceBundle::InitSharedInstanceWithPakPath(generated.AppendASCII("ui/strings/ui_strings_en-US.pak"));
#endif
  base::test::TaskEnvironment task_environment;
  KeyNames();
  ShippedKeys();
  Run();
  EveryKindOfEntryIsBound();
  AKeyRunsItsEntry();
  SettingsPage();
  Move();
  MoveBeforeAChange();
  RetiredCommand();
  LinkedElsewhere();
  SaveMeetsAnEditor();
  Leftovers();
  FirstCreate();
  Metadata();
  ReadOnlyFolder();
  CrashDuringTheMove();
  NothingToWrite();
  RecordFails();
  MoveNoteBeyondTheCap();
  DamagedRecord();
  MoveAtOnce();
  EditorAndWarning();
  EditorPriority();
  std::cout << "file_keybindings: " << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures == 0 ? 0 : 1;
}
