// Copyright 2026 Crescent Authors. MIT License.
// "Copy example", "Reset file" and the migrations of a new version (issue #279, PR 7) on a real file system, the real config service and thread pool.
//
//   * Copy example makes a new 0600 file (and a 0700 folder) from the shipped example, and never replaces anything; the person's copy has its own header;
//   * Reset keeps the old file as <file>.bak.<unix seconds> (never over an older backup), puts the example in its place, says what changed, keeps no backup when
//     nothing differs, refuses a link, a hard link, a linked folder (also one that becomes a link in the middle) and a read-only file, loses nothing to an editor
//     that saves in the middle, and reloads at once;
//   * the line under Settings' rows goes once its file changes;
//   * migrations, from a temporary defaults folder: a stock file replaced, edits with a backup, a link and a hard link skipped, a broken file or a bad migration
//     holding back that file's later ones (and no other file's), markers, a new install marked without running, running twice changing nothing;
//   * the browser's start runs them before anything is read, and only for the default data directory or a config folder named on purpose;
//   * config-status.json lists what happened.
//
// Everything lives in temporary folders. HOME is pointed at one before anything looks for the default config folder, so nothing of the person's is read or written.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/environment.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/run_loop.h"
#include "base/task/single_thread_task_runner.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "crescent/config_service.h"
#include "crescent/file_settings.h"
#include "crescent/link_file_routes.h"
#include "crescent/smoke_files.h"
#include <native/core/config/migrations.h>
#include <native/core/config/reset.h>

#if BUILDFLAG(IS_POSIX)
#include <sys/stat.h>
#include <unistd.h>
#elif BUILDFLAG(IS_WIN)
#include <windows.h>
#endif

namespace {

using crescent::ConfigExampleResult;
using crescent::ConfigService;
using crescent::ConfigServiceOptions;
using Status = crescent::ConfigExampleResult::Status;
namespace config = crescent::config;
using Outcome = crescent::config::MigrationResult::Outcome;

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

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

std::string Read(const base::FilePath& path) {
  std::string text;
  base::ReadFileToString(path, &text);
  return text;
}
bool Write(const base::FilePath& path, const std::string& text) {
  base::CreateDirectory(path.DirName());
  return base::WriteFile(path, text);
}
#if BUILDFLAG(IS_POSIX)
int Mode(const base::FilePath& path) {
  int mode = 0;
  base::GetPosixFilePermissions(path, &mode);
  return mode;
}
#endif

// Read-only as the person makes a file: the mode, or on Windows the attribute in its Properties.
void SetReadOnly(const base::FilePath& path, bool read_only) {
#if BUILDFLAG(IS_WIN)
  CHECK(::SetFileAttributesW(path.value().c_str(), read_only ? FILE_ATTRIBUTE_READONLY : FILE_ATTRIBUTE_NORMAL));
#else
  CHECK(base::SetPosixFilePermissions(path, read_only ? 0400 : 0600));
#endif
}

// How many names the file has.
int LinkCount(const base::FilePath& path) {
#if BUILDFLAG(IS_WIN)
  base::File file(path, base::File::FLAG_OPEN | base::File::FLAG_READ);
  BY_HANDLE_FILE_INFORMATION info;
  return file.IsValid() && ::GetFileInformationByHandle(file.GetPlatformFile(), &info) ? static_cast<int>(info.nNumberOfLinks) : 0;
#else
  struct stat info = {};
  return stat(path.value().c_str(), &info) == 0 ? static_cast<int>(info.st_nlink) : 0;
#endif
}

// The names in a folder, sorted.
std::vector<std::string> Names(const base::FilePath& folder) {
  std::vector<std::string> names;
  int kinds = base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES;
#if BUILDFLAG(IS_POSIX)
  kinds |= base::FileEnumerator::SHOW_SYM_LINKS;
#endif
  base::FileEnumerator all(folder, false, kinds);
  for (base::FilePath p = all.Next(); !p.empty(); p = all.Next()) names.push_back(p.BaseName().AsUTF8Unsafe());
  std::sort(names.begin(), names.end());
  return names;
}
std::vector<std::string> Backups(const base::FilePath& folder, const std::string& file) {
  std::vector<std::string> found;
  for (const std::string& name : Names(folder)) {
    if (name.rfind(file + ".bak.", 0) == 0) found.push_back(name);
  }
  return found;
}

const char kSettingsExample[] = "# the shipped example\n# [sidebar]\n# side = \"left\"\n";
const char kLinksExample[] = "# links example\n";
const char kCommandsExample[] = "// commands example\n{ \"commands\": [] }\n";
const char kMineForHardLink[] = "# kept elsewhere\nold = 1\n";

struct World {
  World() {
    Check(dir.CreateUniqueTempDir(), "temp dir");
    Write(Defaults().AppendASCII("settings.toml"), kSettingsExample);
    Write(Defaults().AppendASCII("links.toml"), kLinksExample);
    Write(Defaults().AppendASCII("commands.jsonc"), kCommandsExample);
  }
  base::FilePath Root() const { return dir.GetPath(); }
  base::FilePath Home() const { return Root().AppendASCII("home"); }
  // Where the browser keeps its config folder under a home folder: ~/.config/crescent, or %APPDATA%\Crescent\config.
  static base::FilePath ConfigUnder(const base::FilePath& home) {
#if BUILDFLAG(IS_WIN)
    return home.AppendASCII("AppData").AppendASCII("Roaming").AppendASCII("Crescent").AppendASCII("config");
#else
    return home.AppendASCII(".config").AppendASCII("crescent");
#endif
  }
  base::FilePath Config() const { return ConfigUnder(Home()); }
  base::FilePath File(const char* name) const { return Config().AppendASCII(name); }
  base::FilePath Defaults() const { return Root().AppendASCII("app").AppendASCII("defaults"); }
  base::FilePath Migrations() const { return Defaults().AppendASCII("migrations"); }
  base::FilePath UserData() const { return Root().AppendASCII("user-data"); }
  base::FilePath Markers() const { return UserData().AppendASCII("config-migrations"); }
  base::FilePath StatusFile() const { return UserData().AppendASCII("config-status.json"); }
  base::FilePath Elsewhere() const { return Root().AppendASCII("dotfiles"); }

  ConfigServiceOptions Options() const {
    ConfigServiceOptions options;
    options.config_folder = Config();
    options.defaults_folder = Defaults();
    options.status_file = StatusFile();
    options.home_folder = Home();
    return options;
  }
  ConfigServiceOptions MigrationOptions() const {
    ConfigServiceOptions options = Options();
    options.migration_markers = Markers();
    return options;
  }
  void Migration(const char* name, const std::string& text) const { Write(Migrations().AppendASCII(name), text); }
  bool Marked(const char* id) const { return base::PathExists(Markers().AppendASCII(std::string(id) + ".done")); }

  base::ScopedTempDir dir;
};

// The variables the browser finds the default config folder by, pointed at `home`.
void PointEnvironmentAt(base::Environment& environment, const base::FilePath& home) {
  environment.SetVar("HOME", home.AsUTF8Unsafe());  // the default folder is then World::ConfigUnder(home)
#if BUILDFLAG(IS_WIN)
  environment.SetVar("USERPROFILE", home.AsUTF8Unsafe());
  environment.SetVar("APPDATA", World::ConfigUnder(home).DirName().DirName().AsUTF8Unsafe());
#endif
  environment.UnSetVar("XDG_CONFIG_HOME");
  environment.UnSetVar("XDG_STATE_HOME");
  environment.UnSetVar(crescent::kConfigDirEnvironment);
}

class Recorder : public crescent::ConfigObserver {
 public:
  void OnConfigFileChanged(const std::string& file, const config::Value& merged, const config::FileStatus& status) override { ++count[file]; }
  std::map<std::string, int> count;
};

void Start(ConfigService* service) {
  service->Start();
  Check(WaitUntil([&] { return service->loaded(); }), "the first load arrives");
}

ConfigExampleResult Wait(base::OnceCallback<void(crescent::ConfigExampleCallback)> ask) {
  std::optional<ConfigExampleResult> got;
  std::move(ask).Run(base::BindLambdaForTesting([&](ConfigExampleResult result) { got = std::move(result); }));
  Check(WaitUntil([&] { return got.has_value(); }), "an answer arrives");
  return got.value_or(ConfigExampleResult());
}
ConfigExampleResult Copy(ConfigService& service, const std::string& file) {
  return Wait(base::BindLambdaForTesting([&](crescent::ConfigExampleCallback done) { service.CopyExample(file, std::move(done)); }));
}
ConfigExampleResult Reset(ConfigService& service, const std::string& file) {
  return Wait(base::BindLambdaForTesting([&](crescent::ConfigExampleCallback done) { service.ResetFile(file, std::move(done)); }));
}

config::ExampleRow Row(ConfigService& service, const char* file) { return config::ExampleRowFor(*service.status(file), service.folder_linked()); }

// ---- Copy example ----

void CopyExample() {
  World w;
  ConfigService service(w.Options());
  Recorder recorder;
  service.AddObserver(&recorder);
  Start(&service);
  Check(!base::PathExists(w.Config()), "no config folder yet");
  Check(Row(service, "settings.toml") == config::ExampleRow::kNotCreated, "not created");

  ConfigExampleResult r = Copy(service, "settings.toml");
  Check(r.status == Status::kDone && r.message == "settings.toml was created from the example", "copied: " + r.message);
  Check(Read(w.File("settings.toml")) == kSettingsExample, "the example's bytes");
  Check(Names(w.Config()) == std::vector<std::string>{"settings.toml"}, "and nothing else in the folder (no temporary file, no backup)");
#if BUILDFLAG(IS_POSIX)
  Check(Mode(w.File("settings.toml")) == 0600, "the file is 0600");
  Check(Mode(w.Config()) == 0700, "the folder it made is 0700");
#endif
  Check(service.status("settings.toml")->state == config::FileState::kOk && Row(service, "settings.toml") == config::ExampleRow::kSetInFile,
        "the service has read it by the time it answers");
  Check(service.folder_exists(), "and knows the folder is there");
  for (const char* file : {"links.toml", "commands.jsonc"}) {
    Check(Copy(service, file).status == Status::kDone && Read(w.File(file)) == Read(w.Defaults().AppendASCII(file)), std::string("copied ") + file);
  }

  Write(w.File("settings.toml"), "# mine\n");
  r = Copy(service, "settings.toml");
  Check(r.status == Status::kExists && r.message == "settings.toml already exists; nothing was copied", "never replaces: " + r.message);
  Check(Read(w.File("settings.toml")) == "# mine\n", "the file is as it was");

  for (const char* file : {"keybindings.toml", "hooks", "../settings.toml"}) {
    Check(Copy(service, file).status == Status::kRefused, std::string("no example: ") + file);
  }
  base::DeleteFile(w.File("links.toml"));
  if (crescent::SymbolicLinksAllowedForTesting("Copy example does not write through a link to nowhere")) {
    Check(crescent::MakeSymbolicLinkForTesting(w.Elsewhere().AppendASCII("gone.toml"), w.File("links.toml")), "a link to nowhere");
    r = Copy(service, "links.toml");
    Check(r.status == Status::kExists && base::IsLink(w.File("links.toml")) && !base::PathExists(w.Elsewhere()), "a link to nowhere is not written through");
    base::DeleteFile(w.File("links.toml"));
  }
  base::DeleteFile(w.Defaults().AppendASCII("links.toml"));
  r = Copy(service, "links.toml");
  Check(r.status == Status::kFailed && !base::PathExists(w.File("links.toml")), "no example in the build: " + r.message);
  service.RemoveObserver(&recorder);
}

// ---- Reset ----

void ResetFile() {
  World w;
  const std::string mine = "# mine\n[sidebar]\nside = \"right\"  # because\n";
  Write(w.File("settings.toml"), mine);
#if BUILDFLAG(IS_POSIX)
  base::SetPosixFilePermissions(w.File("settings.toml"), 0644);
#elif BUILDFLAG(IS_WIN)
  CHECK(::SetFileAttributesW(w.File("settings.toml").value().c_str(), FILE_ATTRIBUTE_HIDDEN));
#endif
  ConfigService service(w.Options());
  Recorder recorder;
  service.AddObserver(&recorder);
  Start(&service);
  Check(service.merged("settings.toml")->GetString({"sidebar", "side"}) == std::optional<std::string>("right"), "the person's value");
  const int before = recorder.count["settings.toml"];
  const int64_t asked = (base::Time::Now() - base::Time::UnixEpoch()).InSeconds();

  ConfigExampleResult r = Reset(service, "settings.toml");
  Check(r.status == Status::kDone, "reset: " + r.message);
  Check(Read(w.File("settings.toml")) == kSettingsExample, "the example is in its place");
  std::vector<std::string> backups = Backups(w.Config(), "settings.toml");
  Check(backups.size() == 1 && backups[0] == r.backup, "one backup, named in the answer");
  Check(Read(w.Config().AppendASCII(r.backup)) == mine, "holding the old bytes");
  bool named_by_time = false;
  for (int64_t second = asked; second <= asked + 30; ++second) named_by_time = named_by_time || r.backup == config::BackupName("settings.toml", second, 0);
  Check(named_by_time, "<file>.bak.<unix seconds>: " + r.backup);
  Check(r.message == "settings.toml was reset; your old file is " + r.backup, "the message names it: " + r.message);
#if BUILDFLAG(IS_POSIX)
  Check(Mode(w.File("settings.toml")) == 0644, "the file keeps its permissions");
  Check(Mode(w.Config().AppendASCII(r.backup)) == 0600, "the backup is 0600");
#elif BUILDFLAG(IS_WIN)
  Check((::GetFileAttributesW(w.File("settings.toml").value().c_str()) & FILE_ATTRIBUTE_HIDDEN) != 0, "the file keeps its attributes");
  CHECK(::SetFileAttributesW(w.File("settings.toml").value().c_str(), FILE_ATTRIBUTE_NORMAL));  // or the test's own writes are refused
#endif
  Check(Has(r.diff.text, "--- " + r.backup + "\n+++ settings.toml\n") && Has(r.diff.text, "-side = \"right\"  # because\n") &&
            Has(r.diff.text, "+# the shipped example\n") && r.diff.removed == 3 && r.diff.added == 3,
        "the diff: " + r.diff.text);
  Check(!service.merged("settings.toml")->Get({"sidebar", "side"}) && recorder.count["settings.toml"] == before + 1,
        "reloaded at once: the browser follows the restored file");

  r = Reset(service, "settings.toml");
  Check(r.status == Status::kAlreadyExample && r.message == "settings.toml: already the shipped example" && r.diff.text.empty() && r.backup.empty(),
        "already the example: " + r.message);
  Check(Backups(w.Config(), "settings.toml") == backups, "and no backup is left for it");

  // Backups never replace one another: every name of the seconds to come is taken.
  const int64_t now = (base::Time::Now() - base::Time::UnixEpoch()).InSeconds();
  for (int64_t second = now; second <= now + 30; ++second) {
    const base::FilePath taken = w.Config().AppendASCII(config::BackupName("settings.toml", second, 0));
    if (!base::PathExists(taken)) Write(taken, "an older backup\n");
  }
  Write(w.File("settings.toml"), "# changed again\n");
  r = Reset(service, "settings.toml");
  Check(r.status == Status::kDone && base::EndsWith(r.backup, "-1"), "a taken name gets -1: " + r.backup);
  Check(Read(w.Config().AppendASCII(r.backup)) == "# changed again\n", "holding what was there");
  Check(Read(w.Config().AppendASCII(r.backup.substr(0, r.backup.size() - 2))) != "# changed again\n", "and the older one is untouched");

  // A broken file is exactly what a reset is for.
  Write(w.File("commands.jsonc"), "{ \"commands\": [\n");
  Check(WaitUntil([&] { return service.status("commands.jsonc")->state == config::FileState::kError; }), "broken");
  Check(Row(service, "commands.jsonc") == config::ExampleRow::kSetInFile, "a broken file can be reset");
  r = Reset(service, "commands.jsonc");
  Check(r.status == Status::kDone && service.status("commands.jsonc")->state == config::FileState::kOk, "and then reads again: " + r.message);

  Check(Reset(service, "links.toml").status == Status::kRefused && !base::PathExists(w.File("links.toml")), "no file: nothing is made");
  Check(Reset(service, "keybindings.toml").status == Status::kRefused, "a file with no example");
  base::CreateDirectory(w.File("links.toml"));
  Check(Reset(service, "links.toml").status == Status::kRefused && base::DirectoryExists(w.File("links.toml")), "a folder with the file's name");
  base::DeletePathRecursively(w.File("links.toml"));
  Write(w.File("links.toml"), "# read-only\n");
  SetReadOnly(w.File("links.toml"), true);
  r = Reset(service, "links.toml");
  Check(r.status == Status::kRefused && Read(w.File("links.toml")) == "# read-only\n" && Backups(w.Config(), "links.toml").empty(), "read-only: " + r.message);
  Check(Row(service, "links.toml") == config::ExampleRow::kReadOnly, "shown as read-only");
  SetReadOnly(w.File("links.toml"), false);
  base::DeleteFile(w.File("links.toml"));
  service.RemoveObserver(&recorder);
}

void ResetNeverTouchesLinks() {
  if (crescent::SymbolicLinksAllowedForTesting("Reset refuses a linked file")) {  // a linked file
    World w;
    Write(w.Elsewhere().AppendASCII("links.toml"), "# dotfiles\n");
    base::CreateDirectory(w.Config());
    Check(crescent::MakeSymbolicLinkForTesting(w.Elsewhere().AppendASCII("links.toml"), w.File("links.toml")), "link");
    ConfigService service(w.Options());
    Start(&service);
    Check(Row(service, "links.toml") == config::ExampleRow::kLinked, "shown as linked");
    const ConfigExampleResult r = Reset(service, "links.toml");
    Check(r.status == Status::kLinked && r.message == "links.toml is a link (managed elsewhere); Crescent doesn't change it", "refused: " + r.message);
    Check(base::IsLink(w.File("links.toml")) && Read(w.Elsewhere().AppendASCII("links.toml")) == "# dotfiles\n", "link and target unchanged");
    Check(Names(w.Config()) == std::vector<std::string>{"links.toml"} && Names(w.Elsewhere()) == std::vector<std::string>{"links.toml"}, "no backup anywhere");
  }
  // a linked config folder, and a linked ~/.config above it
  for (const bool parent : {false, true}) {
    World w;
    const base::FilePath real = w.Elsewhere().AppendASCII(parent ? "dot-config" : "crescent");
    const base::FilePath held = parent ? real.Append(w.Config().BaseName()) : real;
    Write(held.AppendASCII("settings.toml"), "# dotfiles\n");
    const base::FilePath link = parent ? w.Config().DirName() : w.Config();
    base::CreateDirectory(link.DirName());
    Check(crescent::MakeFolderLinkForTesting(real, link), "linked folder");
    ConfigService service(w.Options());
    Start(&service);
    const std::string which = parent ? "a linked ~/.config" : "a linked config folder";
    Check(service.folder_linked() && Row(service, "settings.toml") == config::ExampleRow::kLinked, which + ": shown as linked");
    Check(Row(service, "links.toml") == config::ExampleRow::kNotCreated, which + ": a missing file can still be copied");
    Check(Reset(service, "settings.toml").status == Status::kLinked && Read(held.AppendASCII("settings.toml")) == "# dotfiles\n", which + ": never reset");
    Check(Names(held) == std::vector<std::string>{"settings.toml"}, which + ": nothing added");
  }
  {  // links above the home folder are the system's (macOS /var, a Linux /home), not a dotfile manager's
    World w;
    const base::FilePath real_home = w.Root().AppendASCII("real-home");
    Write(World::ConfigUnder(real_home).AppendASCII("settings.toml"), "# mine\n");
    Check(crescent::MakeFolderLinkForTesting(real_home, w.Home()), "a linked home");
    ConfigService service(w.Options());
    Start(&service);
    Check(!service.folder_linked() && Reset(service, "settings.toml").status == Status::kDone, "a linked home folder is not a linked config folder");
  }
}

void ResetMeetsAnEditor() {
  World w;
  Write(w.File("settings.toml"), "# mine\n");
  ConfigServiceOptions options = w.Options();
  const base::FilePath file = w.File("settings.toml");
  options.before_replace_for_testing = base::BindRepeating(
      [](base::FilePath file, int phase) {
        if (phase == 3) base::WriteFile(file, "# saved by the editor meanwhile\n");
      },
      file);
  ConfigService service(std::move(options));
  Start(&service);
  const ConfigExampleResult r = Reset(service, "settings.toml");
  Check(r.status == Status::kFailed && Has(r.message, "changed while"), "the reset stops: " + r.message);
  Check(Read(file) == "# saved by the editor meanwhile\n", "the editor's bytes survive");
  Check(Names(w.Config()) == std::vector<std::string>{"settings.toml"}, "and no backup or temporary file is left");
}

// ---- The person's copy, hard links, a folder that becomes a link, and the line under the rows ----

std::string Shipped(const std::string& file, const std::string& mark, const std::string& body) {
  return mark + " Crescent's shipped defaults for " + file + ".\n" + mark + " This file belongs to Crescent Browser. Do not edit it.\n\n" + body;
}

void ThePersonsHeader() {
  World w;
  const std::string settings = Shipped("settings.toml", "#", "# [sidebar]\n# side = \"left\"\n");
  const std::string commands = Shipped("commands.jsonc", "//", "{ \"commands\": [] }\n");
  Write(w.Defaults().AppendASCII("settings.toml"), settings);
  Write(w.Defaults().AppendASCII("commands.jsonc"), commands);
  ConfigService service(w.Options());
  Start(&service);
  Check(Copy(service, "settings.toml").status == Status::kDone, "copied");
  const std::string mine = Read(w.File("settings.toml"));
  Check(mine == config::UserExample("settings.toml", settings) && mine.rfind("# Your own settings.toml for Crescent Browser.", 0) == 0 &&
            !Has(mine, "Do not edit") && Has(mine, "# side = \"left\""),
        "Copy example writes the person's copy: " + mine);
  ConfigExampleResult r = Reset(service, "settings.toml");
  Check(r.status == Status::kAlreadyExample, "which Reset knows as the example: " + r.message);
  Write(w.File("settings.toml"), "# changed\n");
  r = Reset(service, "settings.toml");
  Check(r.status == Status::kDone && Read(w.File("settings.toml")) == mine, "and puts back");
  Write(w.File("settings.toml"), settings);
  Check(Reset(service, "settings.toml").status == Status::kDone && Read(w.File("settings.toml")) == mine, "the shipped file's own bytes are not the person's copy");

  // A migration's stock versions are versions of the person's copy, and it writes the current one.
  const std::string old_mine = "// an older copy\n{ \"commands\": [] }\n";
  Write(w.File("commands.jsonc"), old_mine);
  w.Migration("20270101000000-commands.toml", "file = \"commands.jsonc\"\nstock = [\"" + config::Sha256Hex(old_mine) + "\"]\n");
  ConfigService::RunMigrations(w.MigrationOptions());
  Check(Read(w.File("commands.jsonc")) == config::UserExample("commands.jsonc", commands) && Read(w.File("commands.jsonc")).rfind("// Your own", 0) == 0,
        "a stock replacement writes the person's copy");
}

void HardLinks() {
  World w;
  const base::FilePath other = w.Elsewhere().AppendASCII("settings.toml");
  Write(other, kMineForHardLink);
  base::CreateDirectory(w.Config());
#if BUILDFLAG(IS_WIN)
  Check(base::CreateWinHardLink(w.File("settings.toml"), other), "a hard link");
#else
  Check(link(other.value().c_str(), w.File("settings.toml").value().c_str()) == 0, "a hard link");
#endif
  ConfigService service(w.Options());
  Start(&service);
  Check(service.status("settings.toml")->hard_linked && Row(service, "settings.toml") == config::ExampleRow::kLinked, "a hard link is shown as linked");
  const ConfigExampleResult r = Reset(service, "settings.toml");
  Check(r.status == Status::kLinked && Has(r.message, "managed elsewhere"), "and not reset: " + r.message);
  w.Migration("20270102000000-settings.toml", "file = \"settings.toml\"\n[[remove]]\nkey = \"old\"\n");
  const auto results = ConfigService::RunMigrations(w.MigrationOptions());
  Check(results.size() == 1 && results[0].outcome == Outcome::kSkipped && w.Marked("20270102000000-settings"), "a migration skips it");
  Check(Read(w.File("settings.toml")) == kMineForHardLink && LinkCount(other) == 2 &&
            Names(w.Config()) == std::vector<std::string>{"settings.toml"},
        "nothing written, still one file with two names");
  base::DeleteFile(other);
  Check(WaitUntil([&] {
          service.ReloadAll();
          return Row(service, "settings.toml") == config::ExampleRow::kSetInFile;
        }),
        "with one name again it can be reset");
}

void FolderBecomesALinkInTheMiddle() {
  for (const bool migration : {false, true}) {
    World w;
    Write(w.File("settings.toml"), "old = 1\n");
    const base::FilePath moved = w.Elsewhere().AppendASCII("crescent");
    base::CreateDirectory(w.Elsewhere());
    ConfigServiceOptions options = migration ? w.MigrationOptions() : w.Options();
    options.before_replace_for_testing = base::BindRepeating(
        [](base::FilePath folder, base::FilePath moved, int phase) {
          // The file's own fingerprint does not change: only a look at the folder sees this.
          if (phase == 3 && !base::IsLink(folder)) {
            CHECK(base::Move(folder, moved));
            CHECK(crescent::MakeFolderLinkForTesting(moved, folder));
          }
        },
        w.Config(), moved);
    if (migration) {
      w.Migration("20270102000000-settings.toml", "file = \"settings.toml\"\n[[remove]]\nkey = \"old\"\n");
      const auto results = ConfigService::RunMigrations(options);
      Check(results.size() == 1 && results[0].outcome == Outcome::kFailed && !w.Marked("20270102000000-settings"), "a migration stops: not recorded");
    } else {
      ConfigService service(std::move(options));
      Start(&service);
      const ConfigExampleResult r = Reset(service, "settings.toml");
      Check(r.status == Status::kFailed, "a reset stops: " + r.message);
    }
    Check(base::IsLink(w.Config()) && Read(moved.AppendASCII("settings.toml")) == "old = 1\n" && Names(moved) == std::vector<std::string>{"settings.toml"},
          std::string(migration ? "migration" : "reset") + ": nothing is written through the new link, and no backup is left");
  }
}

void TheLineUnderTheRows() {
  World w;
  ConfigService service(w.Options());
  Start(&service);
  config::ExampleNote note;
  auto set = [&](const char* file, const ConfigExampleResult& r) {
    note.Set(file, r.message, service.status(file), service.folder_linked(), service.merged(file));
  };
  auto look = [&] {
    const std::string file = note.file();
    if (!file.empty()) note.Look(service.status(file), service.folder_linked(), service.merged(file));
  };
  set("links.toml", Reset(service, "links.toml"));
  look();
  Check(note.text() == "links.toml doesn't exist", "the line stays while nothing changes: " + note.text());
  Write(w.File("links.toml"), "# now there\n");
  Check(WaitUntil([&] { return service.status("links.toml")->state == config::FileState::kOk; }), "the file appears");
  look();
  Check(note.text().empty(), "and the line goes");

  set("settings.toml", Copy(service, "settings.toml"));
  look();
  Check(note.text() == "settings.toml was created from the example", "just after the action it is there: " + note.text());
  Write(w.File("settings.toml"), "[sidebar]\nside = \"right\"\n");
  Check(WaitUntil([&] { return service.merged("settings.toml")->Get({"sidebar", "side"}) != nullptr; }), "the file is edited");
  look();
  Check(note.text().empty(), "an edit of its file takes the line away");
}

// ---- Migrations ----

const char kOldStock[] = "// an older shipped commands.jsonc\n{ \"commands\": [] }\n";
const char kMine[] = "# mine\n[appearance]\nmode = \"spectrum\"  # colours\n\n[sidebar]\nold_switch = true\nside = \"right\"\n";
const char kMigrated[] = "# mine\n[appearance]\ncolour_mode = \"prism\"  # colours\n\n[sidebar]\nside = \"right\"\n";
const char kEditSettings[] =
    "file = \"settings.toml\"\n"
    "[[rename]]\nfrom = \"appearance.mode\"\nto = \"appearance.colour_mode\"\n"
    "[[revalue]]\nkey = \"appearance.mode\"\nfrom = \"spectrum\"\nto = \"prism\"\n"
    "[[remove]]\nkey = \"sidebar.old_switch\"\n";

std::string StockCommands() { return "file = \"commands.jsonc\"\nstock = [\"" + config::Sha256Hex(kOldStock) + "\"]\n"; }

const config::MigrationResult* Find(const std::vector<config::MigrationResult>& results, const char* id) {
  for (const config::MigrationResult& result : results) {
    if (result.id == id) return &result;
  }
  return nullptr;
}
bool Is(const std::vector<config::MigrationResult>& results, const char* id, Outcome outcome) {
  const config::MigrationResult* result = Find(results, id);
  return result && result->outcome == outcome;
}

void Migrations() {
  const bool may_link = crescent::SymbolicLinksAllowedForTesting("a migration skips a linked links.toml");
  World w;
  w.Migration("README", "not a migration\n");
  w.Migration("20270101000000-commands.toml", StockCommands());
  w.Migration("20270102000000-settings.toml", kEditSettings);
  w.Migration("20270103000000-links.toml", "file = \"links.toml\"\n[[remove]]\nkey = \"old\"\n");
  w.Migration("notes.toml", "file = \"settings.toml\"\n[[remove]]\nkey = \"sidebar.side\"\n");
  Write(w.File("commands.jsonc"), kOldStock);
  Write(w.File("settings.toml"), kMine);
#if BUILDFLAG(IS_POSIX)
  base::SetPosixFilePermissions(w.File("settings.toml"), 0640);
#elif BUILDFLAG(IS_WIN)
  CHECK(::SetFileAttributesW(w.File("settings.toml").value().c_str(), FILE_ATTRIBUTE_HIDDEN));
#endif
  Write(w.Elsewhere().AppendASCII("links.toml"), "old = 1\n");
  if (may_link) Check(crescent::MakeSymbolicLinkForTesting(w.Elsewhere().AppendASCII("links.toml"), w.File("links.toml")), "link");

  std::vector<config::MigrationResult> results = ConfigService::RunMigrations(w.MigrationOptions());
  Check(results.size() == 3, "three migrations ran; a .toml with another name did not");
  Check(Is(results, "20270101000000-commands", Outcome::kDone) && Find(results, "20270101000000-commands")->backup.empty(), "stock: done, no backup");
  Check(Read(w.File("commands.jsonc")) == kCommandsExample && Backups(w.Config(), "commands.jsonc").empty(), "the stock file is now the current example");
  Check(Is(results, "20270102000000-settings", Outcome::kDone), "edited: done");
  Check(Read(w.File("settings.toml")) == kMigrated, "the edits, comments kept: " + Read(w.File("settings.toml")));
#if BUILDFLAG(IS_POSIX)
  Check(Mode(w.File("settings.toml")) == 0640, "permissions kept");
#elif BUILDFLAG(IS_WIN)
  Check((::GetFileAttributesW(w.File("settings.toml").value().c_str()) & FILE_ATTRIBUTE_HIDDEN) != 0, "attributes kept");
#endif
  const std::vector<std::string> backups = Backups(w.Config(), "settings.toml");
  Check(backups.size() == 1 && Read(w.Config().AppendASCII(backups[0])) == kMine && Find(results, "20270102000000-settings")->backup == backups[0],
        "one backup of the old bytes, named in the result");
  if (may_link) {
    Check(Is(results, "20270103000000-links", Outcome::kSkipped) && Find(results, "20270103000000-links")->detail == "links.toml is a link (managed elsewhere)",
          "linked: skipped");
    Check(base::IsLink(w.File("links.toml")) && Read(w.Elsewhere().AppendASCII("links.toml")) == "old = 1\n" && Backups(w.Config(), "links.toml").empty(),
          "and untouched");
  }
  for (const char* id : {"20270101000000-commands", "20270102000000-settings", "20270103000000-links"}) Check(w.Marked(id), std::string("recorded: ") + id);
  Check(Names(w.Markers()).size() == 3, "and nothing else is");

  Check(ConfigService::RunMigrations(w.MigrationOptions()).empty(), "a second start runs none");
  // Another data directory sharing the folder (or a lost marker folder) runs them again: the same bytes.
  base::DeletePathRecursively(w.Markers());
  results = ConfigService::RunMigrations(w.MigrationOptions());
  Check(results.size() == 3 && Read(w.File("settings.toml")) == kMigrated && Read(w.File("commands.jsonc")) == kCommandsExample &&
            Backups(w.Config(), "settings.toml") == backups,
        "run twice: the same bytes and no second backup");
}

void MigrationsStopAndRetry() {
  World w;
  w.Migration("20270101000000-bad.toml", "file = \"commands.jsonc\"\n[[remove]]\nkey = \"commands\"\n");
  w.Migration("20270102000000-settings.toml", kEditSettings);
  w.Migration("20270103000000-more.toml", "file = \"settings.toml\"\n[[remove]]\nkey = \"sidebar.side\"\n");
  w.Migration("20270104000000-commands.toml", StockCommands());
  w.Migration("20270105000000-links.toml", "file = \"links.toml\"\n[[remove]]\nkey = \"old\"\n");
  const std::string broken = "[appearance\nmode = \"spectrum\"\n";
  Write(w.File("settings.toml"), broken);
  Write(w.File("links.toml"), "old = 1\nkept = 2\n");
  Write(w.File("commands.jsonc"), kOldStock);

  std::vector<config::MigrationResult> results = ConfigService::RunMigrations(w.MigrationOptions());
  Check(results.size() == 3 && Is(results, "20270101000000-bad", Outcome::kFailed) && Has(results[0].detail, "can only be replaced"),
        "a refused migration fails and says why");
  Check(Read(w.File("commands.jsonc")) == kOldStock, "and the later one of the same file waits");
  Check(Is(results, "20270102000000-settings", Outcome::kFailed) && Has(results[1].detail, "settings.toml, line 1"), "a broken file: " + results[1].detail);
  Check(Read(w.File("settings.toml")) == broken && Backups(w.Config(), "settings.toml").empty(), "it is not edited, and no backup is made");
  Check(Is(results, "20270105000000-links", Outcome::kDone) && Read(w.File("links.toml")) == "kept = 2\n", "another file's migration still runs");
  Check(w.Marked("20270105000000-links") && Names(w.Markers()).size() == 1, "and only that one is recorded");

  Write(w.File("settings.toml"), kMine);
  results = ConfigService::RunMigrations(w.MigrationOptions());
  Check(Is(results, "20270102000000-settings", Outcome::kDone) && Is(results, "20270103000000-more", Outcome::kDone), "fixed: the next start runs them");
  Check(Read(w.File("settings.toml")) == "# mine\n[appearance]\ncolour_mode = \"prism\"  # colours\n\n[sidebar]\n", "applied: " + Read(w.File("settings.toml")));
  Check(w.Marked("20270102000000-settings") && w.Marked("20270103000000-more") && !w.Marked("20270101000000-bad") && !w.Marked("20270104000000-commands"),
        "and recorded; the bad one and what waits for it are not");

  // One over the size limit does not say which file it is for: everything after it waits.
  World big;
  big.Migration("20270101000000-large.toml", "#" + std::string(config::kMaxMigrationBytes, 'x'));
  big.Migration("20270102000000-settings.toml", kEditSettings);
  Write(big.File("settings.toml"), kMine);
  results = ConfigService::RunMigrations(big.MigrationOptions());
  Check(results.size() == 1 && results[0].outcome == Outcome::kFailed && Has(results[0].detail, "larger than 64 KiB") && Read(big.File("settings.toml")) == kMine,
        "a migration over 64 KiB is refused");
}

void MigrationsOtherCases() {
  {  // a new install: nothing recorded and no file of the person's: every one is recorded without running
    World w;
    w.Migration("20270102000000-settings.toml", kEditSettings);
    w.Migration("20270103000000-bad.toml", "nonsense");
    Write(w.Config().AppendASCII("notes.txt"), "mine\n");
    Check(ConfigService::RunMigrations(w.MigrationOptions()).empty(), "new install: nothing runs");
    Check(w.Marked("20270102000000-settings") && w.Marked("20270103000000-bad"), "every shipped migration is recorded");
    Write(w.File("settings.toml"), kMine);
    Check(ConfigService::RunMigrations(w.MigrationOptions()).empty() && Read(w.File("settings.toml")) == kMine, "so a file copied in later is left alone");
  }
  {  // this build ships no migration: the data directory is still marked as having looked
    World w;
    w.Migration("README", "none yet\n");
    Check(ConfigService::RunMigrations(w.MigrationOptions()).empty() && base::DirectoryExists(w.Markers()), "an empty list still records the first start");
    w.Migration("20270102000000-settings.toml", kEditSettings);
    Write(w.File("settings.toml"), kMine);
    Check(Is(ConfigService::RunMigrations(w.MigrationOptions()), "20270102000000-settings", Outcome::kDone), "a migration shipped later runs");
  }
  {  // no migrations folder (a broken build), and no markers folder given (the data-directory gate): nothing at all
    World w;
    Write(w.File("settings.toml"), kMine);
    Check(ConfigService::RunMigrations(w.MigrationOptions()).empty() && !base::PathExists(w.Markers()), "no shipped folder: nothing is recorded");
    w.Migration("20270102000000-settings.toml", kEditSettings);
    Check(ConfigService::RunMigrations(w.Options()).empty() && Read(w.File("settings.toml")) == kMine && !base::PathExists(w.Markers()),
          "without a place for markers nothing runs");
  }
  {  // a missing file is done
    World w;
    w.Migration("20270102000000-settings.toml", kEditSettings);
    Write(w.File("links.toml"), "# mine\n");
    const auto results = ConfigService::RunMigrations(w.MigrationOptions());
    Check(Is(results, "20270102000000-settings", Outcome::kDone) && w.Marked("20270102000000-settings") && !base::PathExists(w.File("settings.toml")),
          "no file: done, and none is made");
  }
  {  // read-only: never changed
    World w;
    w.Migration("20270102000000-settings.toml", kEditSettings);
    Write(w.File("settings.toml"), kMine);
    SetReadOnly(w.File("settings.toml"), true);
    const auto results = ConfigService::RunMigrations(w.MigrationOptions());
    Check(Is(results, "20270102000000-settings", Outcome::kSkipped) && Read(w.File("settings.toml")) == kMine, "read-only: skipped");
    SetReadOnly(w.File("settings.toml"), false);
  }
  {  // a linked config folder
    World w;
    w.Migration("20270102000000-settings.toml", kEditSettings);
    Write(w.Elsewhere().AppendASCII("crescent/settings.toml"), kMine);
    base::CreateDirectory(w.Config().DirName());
    Check(crescent::MakeFolderLinkForTesting(w.Elsewhere().AppendASCII("crescent"), w.Config()), "linked folder");
    const auto results = ConfigService::RunMigrations(w.MigrationOptions());
    Check(Is(results, "20270102000000-settings", Outcome::kSkipped) && Read(w.File("settings.toml")) == kMine &&
              Names(w.Elsewhere().AppendASCII("crescent")) == std::vector<std::string>{"settings.toml"},
          "a linked folder: skipped, nothing written");
  }
  {  // an editor saves while a migration is writing
    World w;
    w.Migration("20270102000000-settings.toml", kEditSettings);
    Write(w.File("settings.toml"), kMine);
    ConfigServiceOptions options = w.MigrationOptions();
    options.before_replace_for_testing = base::BindRepeating(
        [](base::FilePath file, int phase) {
          if (phase == 3) base::WriteFile(file, "# the editor\n");
        },
        w.File("settings.toml"));
    const auto results = ConfigService::RunMigrations(options);
    Check(Is(results, "20270102000000-settings", Outcome::kFailed) && Read(w.File("settings.toml")) == "# the editor\n" &&
              Backups(w.Config(), "settings.toml").empty() && !w.Marked("20270102000000-settings"),
          "the editor's save wins; not recorded");
  }
}

// ---- The browser's start ----

void StartAndStatus() {
  // 0: the person's real browser (no --user-data-dir). 1: a test data directory with the default folder. 2: a test data directory with a folder of its own.
  const bool may_link = crescent::SymbolicLinksAllowedForTesting("the browser's start skips a linked links.toml and says why");
  for (int run = 0; run < 3; ++run) {
    World w;
    w.Migration("20270102000000-settings.toml", kEditSettings);
    w.Migration("20270103000000-links.toml", "file = \"links.toml\"\n[[remove]]\nkey = \"old\"\n");
    Write(w.File("settings.toml"), kMine);
    Write(w.Elsewhere().AppendASCII("links.toml"), "old = 1\n");
    if (may_link) Check(crescent::MakeSymbolicLinkForTesting(w.Elsewhere().AppendASCII("links.toml"), w.File("links.toml")), "link");
    auto environment = base::Environment::Create();
    PointEnvironmentAt(*environment, w.Home());
    base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
    command_line->RemoveSwitch("user-data-dir");
    command_line->RemoveSwitch(crescent::kConfigDirSwitch);
    if (run > 0) command_line->AppendSwitchPath("user-data-dir", w.UserData());
    if (run == 2) command_line->AppendSwitchPath(crescent::kConfigDirSwitch, w.Config());
    ConfigService::SetDefaultsFolderForTesting(w.Defaults());
    crescent::FileSettings::Get().ResetForTesting();
    crescent::LinkFileRoutes::Get().ResetForTesting();

    ConfigService::StartBrowserService(w.UserData());
    ConfigService* service = ConfigService::Get();
    Check(service && service->config_folder() == w.Config(), "the browser's service runs on the temporary folder");
    const std::string which = run == 0 ? "the default data directory" : run == 1 ? "a test data directory" : "a named config folder";
    if (run == 1) {
      Check(Read(w.File("settings.toml")) == kMine && !base::PathExists(w.Markers()) && service->migrations().empty(),
            which + ": the person's files are never migrated from it");
    } else {
      // Done by the time StartBrowserService returns, before anything is read or published.
      Check(Read(w.File("settings.toml")) == kMigrated && !service->loaded(), which + ": migrated before the first load");
      Check(w.Marked("20270102000000-settings"), which + ": recorded in the data directory");
      Check(WaitUntil([&] { return service->loaded(); }), "the first load arrives");
      Check(service->merged("settings.toml")->GetString({"appearance", "colour_mode"}) == std::optional<std::string>("prism"),
            which + ": the browser sees the migrated file");
      Check(WaitUntil([&] { return Has(Read(w.StatusFile()), "\"migrations\""); }), which + ": config-status.json is written");
      const std::string status = Read(w.StatusFile());
      Check(base::JSONReader::Read(status, base::JSON_PARSE_RFC).has_value(), "it is JSON");
      Check(Has(status, "\"id\": \"20270102000000-settings\", \"file\": \"settings.toml\", \"result\": \"done\", \"backup\": \"settings.toml.bak."),
            which + ": the done one with its backup: " + status);
      if (may_link) {
        Check(Has(status, "\"result\": \"skipped\", \"detail\": \"links.toml is a link (managed elsewhere)\""), which + ": the skipped one with why");
        Check(config::MigrationStatusLine(service->migrations()) == "Update step skipped: links.toml is a link (managed elsewhere).",
              which + ": the line Settings shows");
      }
    }
    ConfigService::StopBrowserService();
    ConfigService::SetDefaultsFolderForTesting(base::FilePath());
    command_line->RemoveSwitch("user-data-dir");
    command_line->RemoveSwitch(crescent::kConfigDirSwitch);
  }
}

#if BUILDFLAG(IS_WIN)
// Windows sets no HOME: the browser's own start still sees a config folder reached through a link below the profile folder (%APPDATA%\Crescent kept elsewhere).
void LinkedAppDataAsTheBrowserStarts() {
  World w;
  const base::FilePath real = w.Elsewhere().AppendASCII("Crescent");
  Write(real.AppendASCII("config").AppendASCII("settings.toml"), "# dotfiles\n");
  base::CreateDirectory(w.Config().DirName().DirName());
  Check(crescent::MakeFolderLinkForTesting(real, w.Config().DirName()), "a linked %APPDATA%\\Crescent");
  auto environment = base::Environment::Create();
  PointEnvironmentAt(*environment, w.Home());
  environment->UnSetVar("HOME");
  ConfigService::SetDefaultsFolderForTesting(w.Defaults());
  crescent::FileSettings::Get().ResetForTesting();
  crescent::LinkFileRoutes::Get().ResetForTesting();
  ConfigService::StartBrowserService(w.UserData());
  ConfigService* service = ConfigService::Get();
  Check(service && WaitUntil([&] { return service->loaded(); }), "the first load arrives");
  Check(service->folder_linked() && Row(*service, "settings.toml") == config::ExampleRow::kLinked, "shown as linked");
  Check(Reset(*service, "settings.toml").status == Status::kLinked && Read(real.AppendASCII("config").AppendASCII("settings.toml")) == "# dotfiles\n",
        "never reset through the link");
  ConfigService::StopBrowserService();
  ConfigService::SetDefaultsFolderForTesting(base::FilePath());
}
#endif

}  // namespace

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
  base::test::TaskEnvironment task_environment;
  // Nothing here may reach the person's own folders, whatever a check does.
  base::ScopedTempDir home;
  CHECK(home.CreateUniqueTempDir());
  auto environment = base::Environment::Create();
  PointEnvironmentAt(*environment, home.GetPath());
  base::CommandLine::ForCurrentProcess()->AppendSwitchPath(crescent::kOmarchyStateDirSwitch, home.GetPath().AppendASCII("omarchy"));

  CopyExample();
  ResetFile();
  ResetNeverTouchesLinks();
  ResetMeetsAnEditor();
  ThePersonsHeader();
  HardLinks();
  FolderBecomesALinkInTheMiddle();
  TheLineUnderTheRows();
  Migrations();
  MigrationsStopAndRetry();
  MigrationsOtherCases();
  StartAndStatus();
#if BUILDFLAG(IS_WIN)
  LinkedAppDataAsTheBrowserStarts();
#endif
  printf("config reset: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
