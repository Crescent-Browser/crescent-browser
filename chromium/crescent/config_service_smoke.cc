// Copyright 2026 Crescent Authors. MIT License.
// The config service on a real file system, a real FilePathWatcher and the real thread pool (issue #279): files that are missing, fine, broken, symlinked,
// oversized and unreadable; fail-soft reloads whose error is recorded once; live reload after an edit; a folder made after the service started; the write path
// (comments kept, one rolling backup, every refusal); and the update test, which runs the loader over a user folder of edited, symlinked and broken files and
// unrelated files, through many reloads and a swapped shipped-defaults folder, and compares every byte, symlink target and modification time afterwards.
// It also covers what a real disk does that a tidy test does not: pipes where files should be (never opened, so never a hang), a config folder that is
// unreadable or a link to nowhere (the last good values stay), overrides that are empty or point at the root or home, an editor that saves in the middle of
// a write (the write stops, the editor's bytes survive), a failing watcher on a link's target, the count of notifications one write makes, and on macOS the
// edits that are seen with every folder event dropped. And menus.toml with local/menus.toml laid over it, and commands.jsonc, live-folders.toml and downloads.toml with theirs; and layout.toml's widgets: resolved with local/layout.toml and local/paths.toml, read again when a file they
// name changes, and listed under `programs`.
// Everything lives in temporary folders; nothing of the person's is read.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <thread>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/callback_list.h"
#include "base/command_line.h"
#include "base/environment.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_path_watcher.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "base/run_loop.h"
#include "base/strings/string_number_conversions.h"
#include "base/synchronization/lock.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/task/thread_pool/thread_pool_instance.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_file_util.h"
#include "base/test/test_timeouts.h"
#include "base/thread_annotations.h"
#include "base/threading/sequence_bound.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "crescent/config_service.h"
#include "crescent/file_settings.h"
#include "crescent/mods_folder_stamp.h"
#include "crescent/smoke_files.h"

#if BUILDFLAG(IS_POSIX)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#elif BUILDFLAG(IS_WIN)
#include <windows.h>
#endif
#if BUILDFLAG(IS_WIN)
#include <windows.h>
#endif

namespace {

using crescent::ConfigService;
using crescent::ConfigServiceOptions;
using crescent::ConfigWriteResult;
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

// Pipes can stand in a folder only on POSIX; Windows keeps its own outside the file system.
constexpr bool kPipes = BUILDFLAG(IS_POSIX);

// Every name in a folder, the links themselves (base has the flag for that only on POSIX; Windows lists links as they are).
#if BUILDFLAG(IS_POSIX)
constexpr int kEveryEntry = base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES | base::FileEnumerator::SHOW_SYM_LINKS;
#else
constexpr int kEveryEntry = base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES;
#endif

// A pipe: opening it for reading waits for a writer, so a loader that opened it would hang for ever.
bool MakeFifo(const base::FilePath& path) {
#if BUILDFLAG(IS_POSIX)
  base::CreateDirectory(path.DirName());
  return mkfifo(path.value().c_str(), 0600) == 0;
#else
  return false;
#endif
}
bool IsFifo(const base::FilePath& path) {
#if BUILDFLAG(IS_POSIX)
  struct stat st;
  return lstat(path.value().c_str(), &st) == 0 && S_ISFIFO(st.st_mode);
#else
  return false;
#endif
}

// Every task the thread pool has queued (a destroyed service's worker among them) is done. A worker stuck on a pipe never finishes, so this says so in seconds.
bool PoolIdleSoon(base::TimeDelta timeout = base::Seconds(10)) {
  bool idle = false;
  base::ThreadPoolInstance::Get()->FlushAsyncForTesting(base::BindLambdaForTesting([&] { idle = true; }));
  return WaitUntil([&] { return idle; }, timeout);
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

std::string Dump(const config::Value& value) {
  std::string out;
  config::SerializeDocument(value, &out);
  return out;
}

struct Event {
  std::string file;
  config::FileState state;
  std::string merged;
};

class Recorder : public crescent::ConfigObserver {
 public:
  void OnConfigFileChanged(const std::string& file, const config::Value& merged, const config::FileStatus& status) override {
    events.push_back({file, status.state, Dump(merged)});
  }
  int Count(const std::string& file) const {
    int n = 0;
    for (const Event& e : events) n += e.file == file;
    return n;
  }
  const Event* Last(const std::string& file) const {
    for (size_t i = events.size(); i > 0; --i) {
      if (events[i - 1].file == file) return &events[i - 1];
    }
    return nullptr;
  }
  std::vector<Event> events;
};

void SetEnv(const std::string& name, const std::string& value) { CHECK(base::Environment::Create()->SetVar(name, value)); }
void UnsetEnv(const std::string& name) { base::Environment::Create()->UnSetVar(name); }

// The default config folder of a person whose home is `home` (on Windows, with %APPDATA% where it is by default).
base::FilePath DefaultFolderUnder(const base::FilePath& home) {
#if BUILDFLAG(IS_WIN)
  return home.AppendASCII("AppData").AppendASCII("Roaming").AppendASCII("Crescent").AppendASCII("config");
#else
  return home.AppendASCII(".config").AppendASCII("crescent");
#endif
}

// One temporary world: a config folder, a shipped defaults folder, a user data directory.
struct World {
  World() { Check(dir.CreateUniqueTempDir(), "temp dir"); }
  base::FilePath Root() const { return dir.GetPath(); }
  base::FilePath Config() const { return Root().AppendASCII("home").AppendASCII(".config").AppendASCII("crescent"); }
  base::FilePath Defaults() const { return Root().AppendASCII("app").AppendASCII("defaults"); }
  base::FilePath UserData() const { return Root().AppendASCII("user-data"); }
  base::FilePath StatusFile() const { return UserData().AppendASCII("config-status.json"); }
  base::FilePath Elsewhere() const { return Root().AppendASCII("dotfiles"); }

  ConfigServiceOptions Options() const {
    ConfigServiceOptions options;
    options.config_folder = Config();
    options.defaults_folder = Defaults();
    options.status_file = StatusFile();
    return options;
  }

  base::ScopedTempDir dir;
};

const char kDefaultsSettings[] =
    "# shipped\n"
    "[appearance]\n"
    "compact = false\n"
    "scale = 1\n"
    "[sidebar]\n"
    "width = 240\n";

void Start(ConfigService* service, Recorder* recorder) {
  service->AddObserver(recorder);
  service->Start();
  Check(WaitUntil([&] { return service->loaded(); }), "the first load arrives");
}

const config::FileStatus* StatusOf(ConfigService& s, const char* file) { return s.status(file); }

// The service has read what is on disk now, and this thread has been told: EnsureFolderExists (which also makes the folder if it is missing) reads every changed
// file on the file sequence and answers after what that read found is delivered. For a check that something did not change, which must not pass only because no watcher had spoken yet.
void ReadNow(ConfigService& service) {
  bool done = false;
  service.EnsureFolderExists(base::BindLambdaForTesting([&](bool) { done = true; }));
  Check(WaitUntil([&] { return done; }), "the service reads what is on disk");
}

// A test of a watcher: the looks macOS makes beside it would see the same edit.
struct NoLooks {
  NoLooks() { ConfigService::HoldBackLooksForTesting(true); }
  ~NoLooks() { ConfigService::HoldBackLooksForTesting(false); }
};
// A test of a look: no watcher of a folder is heard from.
struct NoWatchers {
  NoWatchers() { ConfigService::HoldBackWatchersForTesting(true); }
  ~NoWatchers() { ConfigService::HoldBackWatchersForTesting(false); }
};
// A test of a linked local/ folder's watcher: the look at that folder would see the same edit.
struct NoLocalLook {
  NoLocalLook() { ConfigService::HoldBackLocalLookForTesting(true); }
  ~NoLocalLook() { ConfigService::HoldBackLocalLookForTesting(false); }
};

// A test of what a look sees where nothing in a fingerprint tells an edit made in place: its change time is not looked at either.
struct NoChangeTimes {
  NoChangeTimes() { ConfigService::HideChangeTimesForTesting(true); }
  ~NoChangeTimes() { ConfigService::HideChangeTimesForTesting(false); }
};

// Every folder's watcher heard from, and past the second look that follows a new one. False, with a note, when one said nothing in 30 seconds (a slow fseventsd).
bool WatchersSettled(const std::string& test) {
  if (!WaitUntil([] { return ConfigService::AllWatchersHeardForTesting(); }, base::Seconds(30))) {
    printf("note: a folder's watcher was not heard from in 30 seconds; %s skipped\n", test.c_str());
    return false;
  }
  Settle(base::Milliseconds(1500));
  return true;
}

// A link to a folder: a symbolic link, or on Windows a junction, which takes no right to make. The target need not be there.
bool LinkFolder(const base::FilePath& target, const base::FilePath& link) {
#if BUILDFLAG(IS_WIN)
  base::CommandLine command{base::FilePath(FILE_PATH_LITERAL("cmd.exe"))};
  command.AppendArg("/c");
  command.AppendArg("mklink");
  command.AppendArg("/J");
  command.AppendArgPath(link);
  command.AppendArgPath(target);
  int code = -1;
  const base::Process process = base::LaunchProcess(command, base::LaunchOptions());
  return process.IsValid() && process.WaitForExit(&code) && code == 0;
#else
  return base::CreateSymbolicLink(target, link);
#endif
}

// A link to a file. On Windows making one takes Developer Mode or an administrator; without that it is "no privilege", which is the one failure a test skips for.
enum class LinkResult { kMade, kNoPrivilege, kFailed };
LinkResult LinkFile(const base::FilePath& target, const base::FilePath& link) {
#if BUILDFLAG(IS_WIN)
  if (::CreateSymbolicLinkW(link.value().c_str(), target.value().c_str(), SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) return LinkResult::kMade;
  return ::GetLastError() == ERROR_PRIVILEGE_NOT_HELD ? LinkResult::kNoPrivilege : LinkResult::kFailed;
#else
  return base::CreateSymbolicLink(target, link) ? LinkResult::kMade : LinkResult::kFailed;
#endif
}

// `text` as a TOML string, whatever it holds (a temporary folder's path may hold a quote).
std::string TomlString(const std::string& text) {
  std::string out;
  Check(config::Serialize(config::Value::MakeString(text), &out), "a TOML string: " + text);
  return out;
}

int64_t Int(const config::Value* v, const config::Path& path) {
  if (!v) return -1;
  return v->GetInteger(path).value_or(-1);
}

// ---- States ----

void LoadStates() {
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), kDefaultsSettings);
  Write(w.Config().AppendASCII("settings.toml"), "# mine\n[appearance]\ncompact = true  # why not\n");
  Write(w.Config().AppendASCII("keybindings.toml"), "[bindings\nx = 1\n");
  const bool may_link = crescent::SymbolicLinksAllowedForTesting("a symlinked links.toml is read and marked symlink");
  if (may_link) {
    Write(w.Elsewhere().AppendASCII("links.toml"), "[[rule]]\nname = \"a\"\n");
    Check(crescent::MakeSymbolicLinkForTesting(w.Elsewhere().AppendASCII("links.toml"), w.Config().AppendASCII("links.toml")), "make the symlink");
  }
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);

  const config::FileStatus* settings = StatusOf(service, "settings.toml");
  Check(settings && settings->state == config::FileState::kOk, "settings.toml: ok");
  Check(Int(service.merged("settings.toml"), {"sidebar", "width"}) == 240, "a shipped default shows through");
  Check(service.merged("settings.toml") && service.merged("settings.toml")->GetBool({"appearance", "compact"}) == std::optional<bool>(true), "the user's value wins");
  const config::FileStatus* keys = StatusOf(service, "keybindings.toml");
  Check(keys && keys->state == config::FileState::kError && keys->error.line == 1, "keybindings.toml: error at line 1");
  Check(service.merged("keybindings.toml") && service.merged("keybindings.toml")->size() == 0, "a broken file with nothing good before it is an empty layer");
  if (may_link) {
    const config::FileStatus* links = StatusOf(service, "links.toml");
    Check(links && links->state == config::FileState::kSymlink && links->symlink, "links.toml: a symlinked file is read and marked symlink");
    Check(service.merged("links.toml") && service.merged("links.toml")->Get({"rule"}) != nullptr, "the symlinked file's content is used");
  }
  Check(service.folder_exists(), "the folder exists");
  Check(recorder.Count("settings.toml") == 1 && recorder.Count("keybindings.toml") == 1 && recorder.Count("links.toml") == 1, "each file reports its first state once");
  Check(service.status_line().kind == config::StatusLine::Kind::kProblem && service.status_line().text.rfind("keybindings.toml, line 1:", 0) == 0,
        "the status line names the first error");

  // config-status.json
  const std::string json = Read(w.StatusFile());
  std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(json, 0);
  Check(parsed.has_value(), "config-status.json is valid JSON");
  if (parsed) {
    Check(parsed->FindInt("version") == 1, "status: version 1");
    const base::ListValue* files = parsed->FindList("files");
    Check(files && files->size() == config::kKnownFileCount, "status: one entry per known file");
    if (files && files->size() == config::kKnownFileCount) {
      Check(*(*files)[0].GetDict().FindString("state") == "ok", "status: settings ok");
      Check(*(*files)[1].GetDict().FindString("state") == "error" && (*files)[1].GetDict().FindDict("error") != nullptr, "status: keybindings error with details");
    }
  }
  Check(!base::PathExists(w.Config().AppendASCII("config-status.json")), "the status file is not in the config folder");
}

void MissingAndNoFolder() {
  World w;  // nothing exists
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  Check(!service.folder_exists(), "no folder yet");
  for (const char* f : {"settings.toml", "keybindings.toml", "links.toml"})
    Check(StatusOf(service, f) && StatusOf(service, f)->state == config::FileState::kMissing, std::string(f) + ": missing");
  Check(service.status_line().text == "No config files yet", "status line: no config files yet");
  Check(!base::PathExists(w.Config()), "starting and loading made nothing in the user's area");
  Check(!base::PathExists(w.Config().DirName()), "nor its parent folders");
  std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(Read(w.StatusFile()), 0);
  Check(parsed && parsed->FindBool("folderExists") == false, "status says the folder does not exist");

  // No folder could be chosen at all: only the defaults, and the reason.
  World v;
  Write(v.Defaults().AppendASCII("settings.toml"), kDefaultsSettings);
  ConfigServiceOptions options = v.Options();
  options.config_folder.clear();
  options.folder_error = "$HOME is not set to an absolute path";
  ConfigService none(options);
  Recorder none_recorder;
  Start(&none, &none_recorder);
  Check(Int(none.merged("settings.toml"), {"sidebar", "width"}) == 240, "with no folder the shipped defaults still apply");
  Check(base::PathExists(v.StatusFile()) && Read(v.StatusFile()).find("folderError") != std::string::npos, "the status file says why there is no folder");
  bool created = true;
  none.EnsureFolderExists(base::BindLambdaForTesting([&](bool exists) { created = exists; }));
  Settle(base::Milliseconds(200));
  Check(!created, "no folder to create when none was chosen");
}

void TooLargeAndUnreadable() {
  World w;
  Write(w.Config().AppendASCII("settings.toml"), std::string(config::kMaxUserFileBytes + 1, '#'));
  Write(w.Config().AppendASCII("links.toml"), std::string(config::kMaxUserFileBytes, '#'));
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  Check(StatusOf(service, "settings.toml")->state == config::FileState::kTooLarge, "1 MiB + 1 byte: too_large");
  Check(StatusOf(service, "links.toml")->state == config::FileState::kOk, "exactly 1 MiB: read");
#if BUILDFLAG(IS_POSIX)
  if (geteuid() != 0) {
    Write(w.Config().AppendASCII("keybindings.toml"), "a = 1\n");
    chmod(w.Config().AppendASCII("keybindings.toml").value().c_str(), 0);
    service.ReloadAll();
    Check(WaitUntil([&] { return StatusOf(service, "keybindings.toml")->state == config::FileState::kUnreadable; }), "an unreadable file: unreadable");
    chmod(w.Config().AppendASCII("keybindings.toml").value().c_str(), 0600);
  }
#elif BUILDFLAG(IS_WIN)
  {
    const base::FilePath keys = w.Config().AppendASCII("keybindings.toml");
    Write(keys, "a = 1\n");
    base::FilePermissionRestorer restore(keys);
    CHECK(base::MakeFileUnreadable(keys));
    service.ReloadAll();
    Check(WaitUntil([&] { return StatusOf(service, "keybindings.toml")->state == config::FileState::kUnreadable; }), "an unreadable file: unreadable");
  }
#endif
}

// ---- Fail soft, recorded once, live reload ----

void FailSoftAndLiveReload() {
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), kDefaultsSettings);
  const base::FilePath settings = w.Config().AppendASCII("settings.toml");
  Write(settings, "[appearance]\ncompact = true\n");
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  Check(recorder.Count("settings.toml") == 1, "one first event");

  // an edit in place is seen
  Write(settings, "[appearance]\ncompact = true\nscale = 3\n");
  Check(WaitUntil([&] { return Int(service.merged("settings.toml"), {"appearance", "scale"}) == 3; }), "live reload after an edit in place");
  Check(recorder.Count("settings.toml") == 2, "one event for the edit");

  // a burst of edits is debounced into (at most) a couple of reads, and ends on the last one
  const int before = recorder.Count("settings.toml");
  for (int i = 4; i <= 8; ++i) Write(settings, "[appearance]\nscale = " + std::to_string(i) + "\n");
  Check(WaitUntil([&] { return Int(service.merged("settings.toml"), {"appearance", "scale"}) == 8; }), "the last edit of a burst wins");
  Settle(base::Milliseconds(700));
  Check(recorder.Count("settings.toml") - before <= 2, "a burst of five edits is not five reloads");

  // broken: the last good values stay, the error is recorded once
  Write(settings, "[appearance]\nscale = 9\nbroken = \n");
  Check(WaitUntil([&] { return StatusOf(service, "settings.toml")->state == config::FileState::kError; }), "a broken edit is an error");
  Check(Int(service.merged("settings.toml"), {"appearance", "scale"}) == 8, "the last good values stay");
  Check(Int(service.merged("settings.toml"), {"sidebar", "width"}) == 240, "the defaults keep working");
  const int errors = recorder.Count("settings.toml");
  Write(settings, "[appearance]\nscale = 10\nbroken = \n");  // a different file, the same error at the same place
  ReadNow(service);
  Check(recorder.Count("settings.toml") == errors, "the same error again is not reported again");
  Write(settings, "[appearance]\nscale = 10\nwrong\n");  // another error, another line
  Check(WaitUntil([&] { return recorder.Count("settings.toml") == errors + 1; }), "a different error is reported");
  std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(Read(w.StatusFile()), 0);
  const base::ListValue* files = parsed ? parsed->FindList("files") : nullptr;
  Check(files && *(*files)[0].GetDict().FindString("state") == "error", "the status file follows");

  // fixed
  Write(settings, "[appearance]\nscale = 11\n");
  Check(WaitUntil([&] { return Int(service.merged("settings.toml"), {"appearance", "scale"}) == 11; }), "a fixed file loads");
  Check(StatusOf(service, "settings.toml")->state == config::FileState::kOk, "and is ok again");

  // deleted: back to the defaults
  base::DeleteFile(settings);
  Check(WaitUntil([&] { return StatusOf(service, "settings.toml")->state == config::FileState::kMissing; }), "a deleted file is missing");
  Check(Int(service.merged("settings.toml"), {"appearance", "scale"}) == 1, "and the default is back");

  // a file the service does not know changes: nothing happens
  const int events = static_cast<int>(recorder.events.size());
  Write(w.Config().AppendASCII("notes.txt"), "hello");
  Settle(base::Milliseconds(900));  // for the watcher's event, if it comes
  ReadNow(service);
  Check(static_cast<int>(recorder.events.size()) == events, "an unrelated file is not news");
}

void FolderCreatedAfterStart() {
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), kDefaultsSettings);
  // neither the folder nor its parents exist
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  Check(!service.folder_exists() && !base::PathExists(w.Config().DirName()), "nothing there at the start");
  bool subscribed_called = false;
  base::CallbackListSubscription subscription = service.Subscribe(base::BindLambdaForTesting([&] { subscribed_called = true; }));
  Settle(base::Milliseconds(300));
  Write(w.Config().AppendASCII("settings.toml"), "[sidebar]\nwidth = 333\n");
  Check(WaitUntil([&] { return Int(service.merged("settings.toml"), {"sidebar", "width"}) == 333; }), "a folder made after the start is picked up without a restart");
  Check(service.folder_exists(), "and it now exists");
  Check(subscribed_called, "subscribers are told");
  // The fixture's keys are placeholders, not settings Crescent knows: since PR 3 settings.toml reports them as a warning (the file itself loaded fine).
  Check(service.status_line().text == "settings.toml: appearance.compact isn't a Crescent setting (and 2 more)", "status line follows: " + service.status_line().text);
  Check(service.status("settings.toml")->state == config::FileState::kOk, "and the file itself loaded");
  Check(Read(w.StatusFile()).find("\"folderExists\": true") != std::string::npos, "the status file follows");

  // a second service starts with the folder created but empty (Open config folder), then a file arrives
  World v;
  ConfigService second(v.Options());
  Recorder second_recorder;
  Start(&second, &second_recorder);
  bool exists = false;
  second.EnsureFolderExists(base::BindLambdaForTesting([&](bool e) { exists = e; }));
  Check(WaitUntil([&] { return exists; }), "EnsureFolderExists creates the folder");
  Check(base::DirectoryExists(v.Config()) && base::IsDirectoryEmpty(v.Config()), "and puts nothing in it");
  Check(WaitUntil([&] { return second.folder_exists(); }), "the service learns that it exists");
  Write(v.Config().AppendASCII("links.toml"), "x = 1\n");
  Check(WaitUntil([&] { return StatusOf(second, "links.toml")->state == config::FileState::kOk; }), "a file in the new folder is picked up");
}

// What the mods service is told (v0.2 step 7, PR 13): a file edited, added or removed under mods/ is news for SubscribeToMods; a first look, a file elsewhere and a change
// that is not under mods/ are not.
void ModsFolderSignal() {
#if BUILDFLAG(IS_POSIX)
  // Windows has no mods, and its stamp of mods/ is always empty: nothing there is ever news, so there is nothing to see.
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), kDefaultsSettings);
  Write(w.Config().AppendASCII("mods").AppendASCII("alex.hello").AppendASCII("panel.html"), "<html>one</html>");
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  int told = 0;
  base::CallbackListSubscription subscription = service.SubscribeToMods(base::BindLambdaForTesting([&] { ++told; }));
  Settle(base::Milliseconds(300));
  Check(told == 0, "the first look at mods/ is not news");
  Write(w.Config().AppendASCII("mods").AppendASCII("alex.hello").AppendASCII("panel.html"), "<html>two, a longer file</html>");
  Check(WaitUntil([&] { return told > 0; }), "a file edited under mods/ tells the mods subscribers");
  const int after_edit = told;
  Write(w.Config().AppendASCII("mods").AppendASCII("alex.new").AppendASCII("manifest.json"), "{}");
  Check(WaitUntil([&] { return told > after_edit; }), "a folder added under mods/ does too");
  const int after_add = told;
  base::DeletePathRecursively(w.Config().AppendASCII("mods").AppendASCII("alex.new"));
  Check(WaitUntil([&] { return told > after_add; }), "and a folder removed");
  // Something that is not under mods/ is not news for them.
  Settle(base::Milliseconds(300));
  const int before_other = told;
  Write(w.Config().AppendASCII("settings.toml"), "[sidebar]\nwidth = 321\n");
  Check(WaitUntil([&] { return Int(service.merged("settings.toml"), {"sidebar", "width"}) == 321; }), "a settings edit is read");
  Settle(base::Milliseconds(300));
  Check(told == before_other, "and tells the mods subscribers nothing");
#endif
}

// What the SuperBoost service is told (v0.2 step 6, PR 5): a file edited, added or removed under superboosts/ is news for SubscribeToSuperBoosts; a first look, a file
// elsewhere, a change under mods/ and one that is not under superboosts/ are not.
void SuperBoostFolderSignal() {
#if BUILDFLAG(IS_POSIX)
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), kDefaultsSettings);
  Write(w.Config().AppendASCII("superboosts").AppendASCII("wiki").AppendASCII("style.css"), "body { color: red }");
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  int told = 0;
  base::CallbackListSubscription subscription = service.SubscribeToSuperBoosts(base::BindLambdaForTesting([&] { ++told; }));
  Settle(base::Milliseconds(300));
  Check(told == 0, "the first look at superboosts/ is not news");
  Write(w.Config().AppendASCII("superboosts").AppendASCII("wiki").AppendASCII("style.css"), "body { color: blue; margin: 0 }");
  Check(WaitUntil([&] { return told > 0; }), "a file edited under superboosts/ tells the SuperBoost subscribers");
  const int after_edit = told;
  Write(w.Config().AppendASCII("superboosts").AppendASCII("docs").AppendASCII("boost.toml"), "sites = [\"docs.example\"]\n");
  Check(WaitUntil([&] { return told > after_edit; }), "a folder added under superboosts/ does too");
  const int after_add = told;
  base::DeletePathRecursively(w.Config().AppendASCII("superboosts").AppendASCII("docs"));
  Check(WaitUntil([&] { return told > after_add; }), "and a folder removed");
  // Something that is not under superboosts/ is not news for them, and a change under mods/ is news for the mods subscribers only.
  Settle(base::Milliseconds(300));
  int mods_told = 0;
  base::CallbackListSubscription mods = service.SubscribeToMods(base::BindLambdaForTesting([&] { ++mods_told; }));
  const int before_other = told;
  Write(w.Config().AppendASCII("settings.toml"), "[sidebar]\nwidth = 322\n");
  Check(WaitUntil([&] { return Int(service.merged("settings.toml"), {"sidebar", "width"}) == 322; }), "a settings edit is read");
  Write(w.Config().AppendASCII("mods").AppendASCII("alex.hello").AppendASCII("panel.html"), "<html>one</html>");
  Check(WaitUntil([&] { return mods_told > 0; }), "a mod's file is news for the mods subscribers");
  Settle(base::Milliseconds(300));
  Check(told == before_other, "and tells the SuperBoost subscribers nothing");
#endif
}

// A mods/ that the stamp could not look at whole (deeper than its walk goes) cannot say that nothing changed: an edit below the cut leaves its stamp as it was. So the mods
// subscribers are told at every look, and the mods service reads the mods it tracks again by name.
void ModsFolderPartialSignal() {
#if BUILDFLAG(IS_POSIX)
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), kDefaultsSettings);
  base::FilePath deep = w.Config().AppendASCII("mods").AppendASCII("alex.hello");
  for (int i = 0; i < 45; ++i) deep = deep.AppendASCII("d");
  Write(deep.AppendASCII("file.txt"), "one");
  Check(crescent::ModsFolderStampIsPartial(crescent::ModsFolderStamp(w.Config().AppendASCII("mods"))), "the stamp of a mods/ deeper than its walk is partial");
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  int told = 0;
  base::CallbackListSubscription subscription = service.SubscribeToMods(base::BindLambdaForTesting([&] { ++told; }));
  Settle(base::Milliseconds(300));
  const int before_edit = told;
  Write(deep.AppendASCII("file.txt"), "two, an edit the stamp cannot see");
  Check(WaitUntil([&] { return told > before_edit; }), "an edit below the cut still tells the mods subscribers: a partial stamp is a difference at every look");
#endif
}

void SymlinkTargetEdited() {
  if (!crescent::SymbolicLinksAllowedForTesting("an edit of a linked settings.toml's target is seen")) return;
  NoLooks no_looks;
  World w;
  const base::FilePath target = w.Elsewhere().AppendASCII("settings.toml");
  Write(target, "[a]\nx = 1\n");
  base::CreateDirectory(w.Config());
  Check(crescent::MakeSymbolicLinkForTesting(target, w.Config().AppendASCII("settings.toml")), "link");
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  Check(Int(service.merged("settings.toml"), {"a", "x"}) == 1, "linked file read");
  Write(target, "[a]\nx = 2\n");  // in the dotfiles repository, which the folder's watcher does not see
  Check(WaitUntil([&] { return Int(service.merged("settings.toml"), {"a", "x"}) == 2; }), "an edit of the link's target is seen");
  Check(base::IsLink(w.Config().AppendASCII("settings.toml")), "and the link is still a link");
}

// ---- The write path ----

struct WriteOutcome {
  bool done = false;
  ConfigWriteResult result;
};
ConfigWriteResult DoWrite(ConfigService* s, const std::string& file, config::Path path, std::optional<config::Value> value) {
  WriteOutcome outcome;
  auto callback = base::BindLambdaForTesting([&](ConfigWriteResult r) {
    outcome.result = std::move(r);
    outcome.done = true;
  });
  if (value.has_value()) {
    s->WriteValue(file, std::move(path), std::move(*value), std::move(callback));
  } else {
    s->RemoveValue(file, std::move(path), std::move(callback));
  }
  WaitUntil([&] { return outcome.done; });
  return outcome.result;
}

void WriteRoundTrip() {
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), kDefaultsSettings);
  const base::FilePath settings = w.Config().AppendASCII("settings.toml");
  const std::string original = "# my settings\n\n[appearance]\ncompact   = false   # I like it small\nscale = 2\n\n# end\n";
  Write(settings, original);
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);

  ConfigWriteResult r = DoWrite(&service, "settings.toml", {"appearance", "compact"}, config::Value::MakeBool(true));
  Check(r.status == config::WriteStatus::kOk, "write ok: " + r.message);
  Check(Read(settings) == "# my settings\n\n[appearance]\ncompact   = true   # I like it small\nscale = 2\n\n# end\n", "only the value's bytes changed; comments and layout kept");
  Check(Read(w.Config().AppendASCII("settings.toml.bak")) == original, ".bak holds the file as it was");
  Check(WaitUntil([&] { return service.merged("settings.toml")->GetBool({"appearance", "compact"}) == std::optional<bool>(true); }), "observers see the change");
  Check(service.status("settings.toml")->state == config::FileState::kOk, "state stays ok");

  const std::string after_first = Read(settings);
  r = DoWrite(&service, "settings.toml", {"sidebar", "width"}, config::Value::MakeInteger(300));
  Check(r.status == config::WriteStatus::kOk, "second write ok");
  Check(Read(w.Config().AppendASCII("settings.toml.bak")) == after_first, "one rolling backup: the second write's backup is the first write's result");
  Check(Read(settings).find("[sidebar]\nwidth = 300\n") != std::string::npos, "a new section is added");

  r = DoWrite(&service, "settings.toml", {"appearance", "scale"}, config::Value::MakeInteger(2));
  Check(r.status == config::WriteStatus::kUnchanged && r.ok(), "the same value is unchanged");

  r = DoWrite(&service, "settings.toml", {"appearance", "scale"}, std::nullopt);
  Check(r.status == config::WriteStatus::kOk, "remove ok");
  Check(Read(settings).find("scale") == std::string::npos && Read(settings).find("# end") != std::string::npos, "remove deletes only that key");
  Check(WaitUntil([&] { return Int(service.merged("settings.toml"), {"appearance", "scale"}) == 1; }), "the default is back after a remove");

  r = DoWrite(&service, "settings.toml", {"nothing", "here"}, std::nullopt);
  Check(r.status == config::WriteStatus::kUnchanged, "removing an absent key is unchanged");

#if BUILDFLAG(IS_POSIX)
  chmod(settings.value().c_str(), 0640);
  r = DoWrite(&service, "settings.toml", {"sidebar", "width"}, config::Value::MakeInteger(301));
  int mode = 0;
  base::GetPosixFilePermissions(settings, &mode);
  Check(r.status == config::WriteStatus::kOk && mode == 0640, "the file keeps its permissions");
#elif BUILDFLAG(IS_WIN)
  CHECK(::SetFileAttributesW(settings.value().c_str(), FILE_ATTRIBUTE_HIDDEN));
  r = DoWrite(&service, "settings.toml", {"sidebar", "width"}, config::Value::MakeInteger(301));
  Check(r.status == config::WriteStatus::kOk && (::GetFileAttributesW(settings.value().c_str()) & FILE_ATTRIBUTE_HIDDEN) != 0, "the file keeps its attributes: " + r.message);
  CHECK(::SetFileAttributesW(settings.value().c_str(), FILE_ATTRIBUTE_NORMAL));
#endif

  // a file that does not exist yet: the folder and the file are created, with a header
  World v;
  ConfigService fresh(v.Options());
  Recorder fresh_recorder;
  Start(&fresh, &fresh_recorder);
  r = DoWrite(&fresh, "keybindings.toml", {"bindings", "open"}, config::Value::MakeString("ctrl+o"));
  Check(r.status == config::WriteStatus::kOk, "creating a file ok: " + r.message);
  const std::string created = Read(v.Config().AppendASCII("keybindings.toml"));
  Check(created.rfind("# keybindings.toml\n", 0) == 0 && created.find("[bindings]\nopen = \"ctrl+o\"\n") != std::string::npos, "a new file starts with a comment header");
  Check(!base::PathExists(v.Config().AppendASCII("keybindings.toml.bak")), "a new file has no backup");
  Check(WaitUntil([&] { return fresh.status("keybindings.toml")->state == config::FileState::kOk && fresh.folder_exists(); }), "the new file is loaded");
  r = DoWrite(&fresh, "links.toml", {"x"}, std::nullopt);
  Check(r.status == config::WriteStatus::kUnchanged && !base::PathExists(v.Config().AppendASCII("links.toml")), "removing from a missing file creates nothing");
  r = DoWrite(&fresh, "other.toml", {"x"}, config::Value::MakeInteger(1));
  Check(!r.ok() && !base::PathExists(v.Config().AppendASCII("other.toml")), "an unknown file is refused");
  r = DoWrite(&fresh, "../settings.toml", {"x"}, config::Value::MakeInteger(1));
  Check(!r.ok() && !base::PathExists(v.Config().DirName().AppendASCII("settings.toml")), "a path outside the folder is refused");
}

void WriteRefusals() {
  World w;
  const base::FilePath config_dir = w.Config();
  ConfigServiceOptions options = w.Options();
  ConfigService service(options);
  Recorder recorder;

  // a symlinked file (a dotfile manager's)
  const bool may_link = crescent::SymbolicLinksAllowedForTesting("a write to a symlinked settings.toml is refused");
  const base::FilePath target = w.Elsewhere().AppendASCII("settings.toml");
  const std::string target_text = "[a]\nx = 1  # mine\n";
  Write(target, target_text);
  base::CreateDirectory(config_dir);
  if (may_link) crescent::MakeSymbolicLinkForTesting(target, config_dir.AppendASCII("settings.toml"));
  // a broken file
  const std::string broken = "[bindings\nx =\n";
  Write(config_dir.AppendASCII("keybindings.toml"), broken);
  // too large
  const std::string big(config::kMaxUserFileBytes + 1, '#');
  Write(config_dir.AppendASCII("links.toml"), big);
  Start(&service, &recorder);

  if (may_link) {
    ConfigWriteResult r = DoWrite(&service, "settings.toml", {"a", "x"}, config::Value::MakeInteger(2));
    Check(r.status == config::WriteStatus::kRefusedSymlink && r.message.find("symbolic link") != std::string::npos, "a symlinked file is refused, with the reason");
    Check(Read(target) == target_text, "the link's target is untouched");
    Check(base::IsLink(config_dir.AppendASCII("settings.toml")), "the link is still a link");
    Check(!base::PathExists(config_dir.AppendASCII("settings.toml.bak")), "no backup for a refused write");
    r = DoWrite(&service, "settings.toml", {"a", "x"}, std::nullopt);
    Check(r.status == config::WriteStatus::kRefusedSymlink, "remove is refused for a symlink too");
  }
  ConfigWriteResult b = DoWrite(&service, "keybindings.toml", {"bindings", "x"}, config::Value::MakeInteger(2));
  Check(b.status == config::WriteStatus::kRefusedParseError && b.message.rfind("keybindings.toml, line 1:", 0) == 0, "a broken file is refused, with its line");
  Check(Read(config_dir.AppendASCII("keybindings.toml")) == broken && !base::PathExists(config_dir.AppendASCII("keybindings.toml.bak")), "a broken file is left exactly as it was");
  ConfigWriteResult l = DoWrite(&service, "links.toml", {"x"}, config::Value::MakeInteger(2));
  Check(l.status == config::WriteStatus::kRefusedTooLarge, "an oversized file is refused");
  Check(Read(config_dir.AppendASCII("links.toml")) == big, "and untouched");

#if BUILDFLAG(IS_POSIX)
  // read-only
  Write(config_dir.AppendASCII("links.toml"), "x = 1\n");
  chmod(config_dir.AppendASCII("links.toml").value().c_str(), 0444);
  if (!base::PathIsWritable(config_dir.AppendASCII("links.toml"))) {
    ConfigWriteResult ro = DoWrite(&service, "links.toml", {"x"}, config::Value::MakeInteger(2));
    Check(ro.status == config::WriteStatus::kRefusedReadOnly && ro.message.find("read-only") != std::string::npos, "a read-only file is refused");
    Check(Read(config_dir.AppendASCII("links.toml")) == "x = 1\n", "and untouched");
  }
  chmod(config_dir.AppendASCII("links.toml").value().c_str(), 0600);
#elif BUILDFLAG(IS_WIN)
  // read-only, as a file's Properties say it
  Write(config_dir.AppendASCII("links.toml"), "x = 1\n");
  CHECK(::SetFileAttributesW(config_dir.AppendASCII("links.toml").value().c_str(), FILE_ATTRIBUTE_READONLY));
  ConfigWriteResult ro = DoWrite(&service, "links.toml", {"x"}, config::Value::MakeInteger(2));
  Check(ro.status == config::WriteStatus::kRefusedReadOnly && ro.message.find("read-only") != std::string::npos, "a read-only file is refused: " + ro.message);
  Check(Read(config_dir.AppendASCII("links.toml")) == "x = 1\n", "and untouched");
  CHECK(::SetFileAttributesW(config_dir.AppendASCII("links.toml").value().c_str(), FILE_ATTRIBUTE_NORMAL));
#endif
}

// ---- Teardown and the browser's own service ----

void TeardownIsClean() {
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), kDefaultsSettings);
  Write(w.Config().AppendASCII("settings.toml"), "[a]\nx = 1\n");
  for (int round = 0; round < 3; ++round) {
    auto service = std::make_unique<ConfigService>(w.Options());
    Recorder recorder;
    service->AddObserver(&recorder);
    service->Start();
    Check(WaitUntil([&] { return service->loaded(); }), "round starts");
    Write(w.Config().AppendASCII("settings.toml"), "[a]\nx = " + std::to_string(round + 2) + "\n");
    // torn down with an edit possibly still in the debounce window and the watcher running
    service->RemoveObserver(&recorder);
    service.reset();
    Settle(base::Milliseconds(100));
  }
  // an edit after the teardown reaches nobody and breaks nothing
  Write(w.Config().AppendASCII("settings.toml"), "[a]\nx = 99\n");
  Settle(base::Milliseconds(600));
  // a write asked for just before teardown still happens, whole (the callback never runs): the sequence blocks shutdown for it
  {
    ConfigService service(w.Options());
    Recorder recorder;
    Start(&service, &recorder);
    service.WriteValue("settings.toml", {"a", "y"}, config::Value::MakeInteger(7), base::DoNothing());
  }
  Settle(base::Milliseconds(500));
  const std::string text = Read(w.Config().AppendASCII("settings.toml"));
  Check(text == "[a]\nx = 99\ny = 7\n", "a write queued before teardown is carried out, whole");

  // the browser's own service, from the process's command line
  World v;
  base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  Check(ConfigService::Get() == nullptr, "no browser service before it starts");
  command_line->AppendSwitchPath(crescent::kConfigDirSwitch, v.Config());
  config::FolderResult folder = ConfigService::ResolveFolderFromProcess();
  Check(folder.ok && folder.path == v.Config().AsUTF8Unsafe() && folder.source == config::FolderSource::kSwitch, "the switch picks the folder");
  // settings.toml is read at once, in StartBrowserService itself, before any Profile exists: the layer already holds the file's values when it returns, long before
  // the service's own first load (which then finds the same values and tells nobody).
  Write(v.Config().AppendASCII("settings.toml"), "[sidebar]\nside = \"right\"\n[appearance]\ntab_size = \"large\"\n");
  crescent::FileSettings::Get().ResetForTesting();
  ConfigService::StartBrowserService(v.UserData());
  {
    const auto& values = crescent::FileSettings::Get().values();
    Check(values.size() == 2 && values.find("crescent.appearance.sidebar_side") != values.end() && values.find("crescent.appearance.tab_scale") != values.end(),
          "the file's values are in the layer when StartBrowserService returns");
    Check(!ConfigService::Get()->loaded(), "…before the service's own first load");
  }
  Check(WaitUntil([&] { return ConfigService::Get()->loaded(); }), "the first load arrives");
  Check(crescent::FileSettings::Get().values().size() == 2, "…and finds the same values");
  ConfigService::StopBrowserService();
  Settle(base::Milliseconds(100));
  // A file the loader refuses (over 1 MiB, or a mistake) sets nothing at startup either, as in every later load.
  Write(v.Config().AppendASCII("settings.toml"), "[sidebar\nside = \"right\"\n");
  crescent::FileSettings::Get().ResetForTesting();
  ConfigService::StartBrowserService(v.UserData());
  Check(crescent::FileSettings::Get().values().empty(), "a file with a mistake sets nothing at startup");
  ConfigService::StopBrowserService();
  Settle(base::Milliseconds(100));
  Write(v.Config().AppendASCII("settings.toml"), "[sidebar]\nside = \"right\"\n" + std::string(1100 * 1024, '#') + "\n");
  crescent::FileSettings::Get().ResetForTesting();
  ConfigService::StartBrowserService(v.UserData());
  Check(crescent::FileSettings::Get().values().empty(), "a file over 1 MiB sets nothing at startup");
  ConfigService::StopBrowserService();
  Settle(base::Milliseconds(100));
  base::DeleteFile(v.Config().AppendASCII("settings.toml"));
  crescent::FileSettings::Get().ResetForTesting();
  ConfigService::StartBrowserService(v.UserData());
  Check(ConfigService::Get() != nullptr, "the browser service exists after StartBrowserService");
  ConfigService* browser_service = ConfigService::Get();
  Check(WaitUntil([&] { return browser_service->loaded(); }), "it loads");
  Check(browser_service->config_folder() == v.Config(), "on the switch's folder");
  Check(base::PathExists(v.StatusFile()), "and writes config-status.json in the user data directory");
  ConfigService::StartBrowserService(v.UserData());
  Check(ConfigService::Get() == browser_service, "a second start does nothing");
  ConfigService::StopBrowserService();
  Check(ConfigService::Get() == nullptr, "stopped");
  Settle(base::Milliseconds(200));
  // relative: refused, never the real folder
  command_line->RemoveSwitch(crescent::kConfigDirSwitch);
  command_line->AppendSwitchASCII(crescent::kConfigDirSwitch, "relative/dir");
  Check(!ConfigService::ResolveFolderFromProcess().ok, "a relative switch is refused");
  World x;
  ConfigService::StartBrowserService(x.UserData());
  Check(WaitUntil([&] { return ConfigService::Get() && ConfigService::Get()->loaded(); }), "the service still runs without a folder");
  Check(ConfigService::Get()->config_folder().empty() && !ConfigService::Get()->folder_error().empty(), "with no folder and the reason");
  ConfigService::StopBrowserService();
  command_line->RemoveSwitch(crescent::kConfigDirSwitch);
  // the environment variable
  World e;
  SetEnv(crescent::kConfigDirEnvironment, e.Config().AsUTF8Unsafe());
  config::FolderResult from_env = ConfigService::ResolveFolderFromProcess();
  Check(from_env.ok && from_env.path == e.Config().AsUTF8Unsafe() && from_env.source == config::FolderSource::kEnvironment, "CRESCENT_CONFIG_DIR picks the folder");
  command_line->AppendSwitchPath(crescent::kConfigDirSwitch, v.Config());
  Check(ConfigService::ResolveFolderFromProcess().path == v.Config().AsUTF8Unsafe(), "the switch beats the environment");
  command_line->RemoveSwitch(crescent::kConfigDirSwitch);
  UnsetEnv(crescent::kConfigDirEnvironment);
}


// ---- A real disk: pipes, unreadable and vanished folders, bad overrides ----

void PipesAreNeverOpened() {
#if BUILDFLAG(IS_POSIX)
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), kDefaultsSettings);
  const base::FilePath config_dir = w.Config();
  Check(MakeFifo(config_dir.AppendASCII("settings.toml")), "a pipe named settings.toml");
  Check(MakeFifo(w.Elsewhere().AppendASCII("keybindings.pipe")), "a pipe elsewhere");
  Check(base::CreateSymbolicLink(w.Elsewhere().AppendASCII("keybindings.pipe"), config_dir.AppendASCII("keybindings.toml")), "a link to that pipe");
  Write(config_dir.AppendASCII("links.toml"), "[a]\nx = 1\n");
  {
    auto service = std::make_unique<ConfigService>(w.Options());
    Recorder recorder;
    Start(service.get(), &recorder);  // the first load arrives: it did not wait on a pipe
    const config::FileStatus* settings = StatusOf(*service, "settings.toml");
    Check(settings && settings->state == config::FileState::kUnreadable, "a pipe: unreadable");
    const config::FileStatus* keys = StatusOf(*service, "keybindings.toml");
    Check(keys && keys->state == config::FileState::kUnreadable && keys->symlink, "a link to a pipe: unreadable");
    Check(Int(service->merged("settings.toml"), {"sidebar", "width"}) == 240, "the shipped defaults still apply under a pipe");
    Check(service->status_line().kind == config::StatusLine::Kind::kProblem && service->status_line().text.find("cannot be read") != std::string::npos,
          "the status line says it cannot be read");

    // the service goes on responding: an edit of another file is seen
    Write(config_dir.AppendASCII("links.toml"), "[a]\nx = 2\n");
    Check(WaitUntil([&] { return Int(service->merged("links.toml"), {"a", "x"}) == 2; }, base::Seconds(5)), "a later edit of another file still reloads");
    service->ReloadAll();
    bool responded = false;
    service->EnsureFolderExists(base::BindLambdaForTesting([&](bool) { responded = true; }));
    Check(WaitUntil([&] { return responded; }, base::Seconds(5)), "and the service answers a request");

    // writes are refused, and nothing is opened
    ConfigWriteResult r = DoWrite(service.get(), "settings.toml", {"a", "x"}, config::Value::MakeInteger(1));
    Check(!r.ok() && r.message.find("not a regular file") != std::string::npos, "a write to a pipe is refused, with the reason");
    r = DoWrite(service.get(), "keybindings.toml", {"a", "x"}, config::Value::MakeInteger(1));
    Check(r.status == config::WriteStatus::kRefusedSymlink, "a write to a link to a pipe is refused as a symlink");
    Check(IsFifo(config_dir.AppendASCII("settings.toml")) && base::IsLink(config_dir.AppendASCII("keybindings.toml")), "the pipe and the link are still there");
    Check(!base::PathExists(config_dir.AppendASCII("settings.toml.bak")) && !base::PathExists(config_dir.AppendASCII("keybindings.toml.bak")), "no backup was made");
    service.reset();  // teardown with pipes in the folder
  }
  Check(PoolIdleSoon(), "teardown completes promptly with pipes in the folder");

  // A file that becomes a pipe while the service runs keeps its last good values.
  World v;
  Write(v.Defaults().AppendASCII("settings.toml"), kDefaultsSettings);
  const base::FilePath settings = v.Config().AppendASCII("settings.toml");
  Write(settings, "[appearance]\nscale = 3\n");
  {
    auto service = std::make_unique<ConfigService>(v.Options());
    Recorder recorder;
    Start(service.get(), &recorder);
    Check(Int(service->merged("settings.toml"), {"appearance", "scale"}) == 3, "a good file first");
    base::DeleteFile(settings);
    Check(MakeFifo(settings), "swapped for a pipe");
    Check(WaitUntil([&] { return StatusOf(*service, "settings.toml")->state == config::FileState::kUnreadable; }, base::Seconds(5)), "it becomes unreadable");
    Check(Int(service->merged("settings.toml"), {"appearance", "scale"}) == 3, "and the last good values stay");
    base::DeleteFile(settings);
    Write(settings, "[appearance]\nscale = 4\n");
    Check(WaitUntil([&] { return Int(service->merged("settings.toml"), {"appearance", "scale"}) == 4; }, base::Seconds(5)), "a real file again is read again");
    service.reset();
  }
  Check(PoolIdleSoon(), "and teardown is prompt");

  // The shipped default is a pipe (a bad build): no defaults, and the status line does not say all is well.
  World d;
  Check(MakeFifo(d.Defaults().AppendASCII("settings.toml")), "a pipe as the shipped default");
  Write(d.Config().AppendASCII("settings.toml"), "[appearance]\nscale = 5\n");
  {
    auto service = std::make_unique<ConfigService>(d.Options());
    Recorder recorder;
    Start(service.get(), &recorder);
    const config::FileStatus* status = StatusOf(*service, "settings.toml");
    Check(status && status->state == config::FileState::kOk && !status->defaults_error.empty(), "the user's file loads and the broken default is recorded");
    Check(Int(service->merged("settings.toml"), {"appearance", "scale"}) == 5, "the user's value applies without defaults");
    Check(service->status_line().kind == config::StatusLine::Kind::kProblem && service->status_line().text.find("Crescent's own defaults could not be read") == 0,
          "the status line does not read 'All config files loaded'");
    Check(Read(d.StatusFile()).find("\"defaultsError\"") != std::string::npos, "the status file records it");
    service.reset();
  }
  Check(PoolIdleSoon(), "teardown is prompt with a pipe as the default");
#endif
}

struct Env {
  // Restores an environment variable at the end of the scope.
  explicit Env(const std::string& name) : name_(name), old_(base::Environment::Create()->GetVar(name_)) {}
  ~Env() {
    if (old_) {
      SetEnv(name_, *old_);
    } else {
      UnsetEnv(name_);
    }
  }
  std::string name_;
  std::optional<std::string> old_;
};

// Starts the browser's service the way the browser does and checks that no folder was chosen, nothing was made, and nothing can be written.
void ExpectRefused(const std::string& what, const base::FilePath& home) {
  config::FolderResult folder = ConfigService::ResolveFolderFromProcess();
  Check(!folder.ok && folder.path.empty() && !folder.error.empty(), what + ": no folder is chosen");
  World x;
  ConfigService::StartBrowserService(x.UserData());
  Check(WaitUntil([&] { return ConfigService::Get() && ConfigService::Get()->loaded(); }), what + ": the service still runs");
  ConfigService* service = ConfigService::Get();
  Check(service && service->config_folder().empty() && !service->folder_error().empty(), what + ": no folder, and the reason");
  if (service) {
    ConfigWriteResult r = DoWrite(service, "settings.toml", {"a", "x"}, config::Value::MakeInteger(1));
    Check(!r.ok(), what + ": a write is refused");
    bool created = true;
    service->EnsureFolderExists(base::BindLambdaForTesting([&](bool exists) { created = exists; }));
    Settle(base::Milliseconds(200));
    Check(!created, what + ": nothing is created");
  }
  Check(!base::PathExists(home.AppendASCII(".config")) && !base::PathExists(home.AppendASCII("AppData")), what + ": nothing was made under $HOME");
  ConfigService::StopBrowserService();
  Settle(base::Milliseconds(100));
}

void BadOverridesAreRefused() {
  World w;
  const base::FilePath home = w.Root().AppendASCII("fake-home");
  base::CreateDirectory(home);
  Env home_env("HOME");
  Env xdg_env("XDG_CONFIG_HOME");
  Env override_env(crescent::kConfigDirEnvironment);
  SetEnv("HOME", home.AsUTF8Unsafe());
#if BUILDFLAG(IS_WIN)
  Env appdata_env("APPDATA");
  SetEnv("APPDATA", DefaultFolderUnder(home).DirName().DirName().AsUTF8Unsafe());
  const char* const root = "C:\\";
#else
  const char* const root = "/";
#endif
  UnsetEnv("XDG_CONFIG_HOME");
  UnsetEnv(crescent::kConfigDirEnvironment);
  base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  command_line->RemoveSwitch(crescent::kConfigDirSwitch);

  // the default, for contrast, and an empty XDG_CONFIG_HOME (the specification: not set)
  Check(ConfigService::ResolveFolderFromProcess().path == DefaultFolderUnder(home).AsUTF8Unsafe(), "no override: $HOME/.config/crescent");
  SetEnv("XDG_CONFIG_HOME", "");
  Check(ConfigService::ResolveFolderFromProcess().ok && ConfigService::ResolveFolderFromProcess().path == DefaultFolderUnder(home).AsUTF8Unsafe(),
        "an empty XDG_CONFIG_HOME is not set");
  UnsetEnv("XDG_CONFIG_HOME");

  command_line->AppendSwitchASCII(crescent::kConfigDirSwitch, "");
  ExpectRefused("an empty --crescent-config-dir", home);
  command_line->RemoveSwitch(crescent::kConfigDirSwitch);

  SetEnv(crescent::kConfigDirEnvironment, "");
  ExpectRefused("an empty CRESCENT_CONFIG_DIR", home);
  UnsetEnv(crescent::kConfigDirEnvironment);

  command_line->AppendSwitchASCII(crescent::kConfigDirSwitch, root);
  ExpectRefused("the root as --crescent-config-dir", home);
  command_line->RemoveSwitch(crescent::kConfigDirSwitch);

#if BUILDFLAG(IS_POSIX)
  SetEnv(crescent::kConfigDirEnvironment, home.value());
  ExpectRefused("$HOME as CRESCENT_CONFIG_DIR", home);
  SetEnv(crescent::kConfigDirEnvironment, home.value() + "/");
  ExpectRefused("$HOME with a trailing slash as CRESCENT_CONFIG_DIR", home);
  UnsetEnv(crescent::kConfigDirEnvironment);

  command_line->AppendSwitchPath(crescent::kConfigDirSwitch, home);
  ExpectRefused("$HOME as --crescent-config-dir", home);
  command_line->RemoveSwitch(crescent::kConfigDirSwitch);
#else
  // ResolveConfigFolder refuses a home folder named as the override only where $HOME says which it is (native/core/config/folder.cc).
  printf("SKIPPED (not refused on Windows): the home folder as the config folder override\n");
#endif
  Check(!base::PathExists(home.AppendASCII(".config")) && !base::PathExists(home.AppendASCII("AppData")), "nothing was ever made under the fake $HOME");
}

void UnreadableAndVanishedFolders() {
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), kDefaultsSettings);
  const base::FilePath config_dir = w.Config();
  Write(config_dir.AppendASCII("settings.toml"), "[appearance]\nscale = 3\n");
  Write(config_dir.AppendASCII("links.toml"), "[a]\nx = 1\n");
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  Check(Int(service.merged("settings.toml"), {"appearance", "scale"}) == 3, "good values first");

  // a folder nobody may look into
#if BUILDFLAG(IS_WIN)
  {
    // Windows opens a file by its full path whatever the folder around it allows, so the files themselves are denied.
    printf("NOTE (Windows): two unreadable files stand in for the unreadable folder of the next checks\n");
    base::FilePermissionRestorer restore_settings(config_dir.AppendASCII("settings.toml"));
    base::FilePermissionRestorer restore_links(config_dir.AppendASCII("links.toml"));
    CHECK(base::MakeFileUnreadable(config_dir.AppendASCII("settings.toml")) && base::MakeFileUnreadable(config_dir.AppendASCII("links.toml")));
#else
  if (geteuid() != 0) {
    chmod(config_dir.value().c_str(), 0);
#endif
    service.ReloadAll();
    Check(WaitUntil([&] { return StatusOf(service, "settings.toml")->state == config::FileState::kUnreadable; }), "an unreadable folder: its files are unreadable, not deleted");
    Check(StatusOf(service, "links.toml")->state == config::FileState::kUnreadable, "all of them");
    Check(Int(service.merged("settings.toml"), {"appearance", "scale"}) == 3, "the last good values are kept");
    Check(Int(service.merged("links.toml"), {"a", "x"}) == 1, "for every file");
#if BUILDFLAG(IS_POSIX)
    chmod(config_dir.value().c_str(), 0700);
#endif
  }
  service.ReloadAll();
  Check(WaitUntil([&] { return StatusOf(service, "settings.toml")->state == config::FileState::kOk; }), "readable again: ok");

  // the folder is a link to nowhere (the volume behind it is not mounted)
  const base::FilePath moved = config_dir.DirName().AppendASCII("crescent-moved");
  Check(base::Move(config_dir, moved), "the folder goes away");
  Check(crescent::MakeFolderLinkForTesting(w.Root().AppendASCII("not-mounted"), config_dir), "and a link to nowhere takes its place");
  service.ReloadAll();
  Check(WaitUntil([&] { return StatusOf(service, "settings.toml")->state == config::FileState::kUnreadable; }), "a dangling folder link: unreadable, not missing");
  Check(StatusOf(service, "links.toml")->state == config::FileState::kUnreadable, "for every file");
  Check(Int(service.merged("settings.toml"), {"appearance", "scale"}) == 3, "the last good values are kept");
  Check(service.status_line().text.find("cannot be read") != std::string::npos, "the status line says so");
  ConfigWriteResult r = DoWrite(&service, "settings.toml", {"a", "x"}, config::Value::MakeInteger(1));
  Check(!r.ok() && !base::PathExists(moved.AppendASCII("settings.toml.bak")), "and a write is refused");

  // the link goes: a folder that is simply not there is the person's deletion, and the defaults are back
  base::DeleteFile(config_dir);
  service.ReloadAll();
  Check(WaitUntil([&] { return StatusOf(service, "settings.toml")->state == config::FileState::kMissing; }), "no folder at all: missing");
  Check(Int(service.merged("settings.toml"), {"appearance", "scale"}) == 1, "and the defaults are back");

  // and the folder comes back
  Check(base::Move(moved, config_dir), "the folder returns");
  service.ReloadAll();
  Check(WaitUntil([&] { return Int(service.merged("settings.toml"), {"appearance", "scale"}) == 3; }), "its files are read again");
  Check(StatusOf(service, "settings.toml")->state == config::FileState::kOk, "ok");

  // an outer folder that is a link to nowhere is the same story (a dotfile manager's ~/.config)
  World v;
  base::CreateDirectory(v.Root().AppendASCII("home"));
  Check(crescent::MakeFolderLinkForTesting(v.Root().AppendASCII("not-mounted"), v.Config().DirName()), "a dangling ~/.config");
  ConfigService outer(v.Options());
  Recorder outer_recorder;
  Start(&outer, &outer_recorder);
  Check(StatusOf(outer, "settings.toml")->state == config::FileState::kUnreadable, "a dangling parent folder: unreadable");
}

// An editor that saves in the middle of a write.
struct Race {
  std::atomic<int> phase{0};  // the phase of the write to act in (1 or 2), 0 for none
  std::atomic<int> scenario{0};
  base::FilePath file;
  base::FilePath link_target;
  std::string editor_text;
  std::atomic<int> calls{0};
};

void WriteMeetsAnEditor() {
  const bool may_link = crescent::SymbolicLinksAllowedForTesting("a file swapped for a link stops the write");
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), kDefaultsSettings);
  const base::FilePath config_dir = w.Config();
  const base::FilePath settings = config_dir.AppendASCII("settings.toml");
  const base::FilePath backup = config_dir.AppendASCII("settings.toml.bak");
  const std::string original = "[appearance]\nscale = 2\n";
  Write(settings, original);
  Race race;
  race.file = settings;
  race.link_target = w.Elsewhere().AppendASCII("settings.toml");
  Write(race.link_target, "[appearance]\nscale = 77  # in the dotfiles\n");
  ConfigServiceOptions options = w.Options();
  options.before_replace_for_testing = base::BindLambdaForTesting([&race](int phase) {
    if (phase != race.phase.load()) return;
    ++race.calls;
    switch (race.scenario.load()) {
      case 1:  // an editor saves in place
        base::WriteFile(race.file, race.editor_text);
        break;
      case 2:  // the file is swapped for a symbolic link
        base::DeleteFile(race.file);
        crescent::MakeSymbolicLinkForTesting(race.link_target, race.file);
        break;
      case 3: {  // an editor's atomic save: a new file with the same bytes and the same modification time
        base::File::Info info;
        base::GetFileInfo(race.file, &info);
        std::string text;
        base::ReadFileToString(race.file, &text);
        const base::FilePath temp = race.file.DirName().AppendASCII("editor.swp");
        base::WriteFile(temp, text);
        base::TouchFile(temp, info.last_accessed, info.last_modified);
        base::ReplaceFile(temp, race.file, nullptr);
        break;
      }
    }
  });
  ConfigService service(options);
  Recorder recorder;
  Start(&service, &recorder);

  auto folder_names = [&] {
    std::set<std::string> names;
    base::FileEnumerator e(config_dir, false, kEveryEntry);
    for (base::FilePath p = e.Next(); !p.empty(); p = e.Next()) names.insert(p.BaseName().AsUTF8Unsafe());
    return names;
  };

  // an ordinary write first, so that there is a backup to protect
  ConfigWriteResult r = DoWrite(&service, "settings.toml", {"appearance", "scale"}, config::Value::MakeInteger(3));
  Check(r.status == config::WriteStatus::kOk, "a first write: ok");
  Check(Read(backup) == original, "it made a backup");
  const std::set<std::string> names_before = folder_names();

  for (int phase : {1, 2}) {
    const std::string at = phase == 1 ? " (after the backup, before the new text)" : " (before the last look)";
    // scenario 1: an editor saves in place
    const std::string made_from = Read(settings);  // the backup is a copy of this
    race.phase = phase;
    race.scenario = 1;
    race.editor_text = "# edited by hand\n[appearance]\nscale = 42\n";
    r = DoWrite(&service, "settings.toml", {"appearance", "scale"}, config::Value::MakeInteger(9));
    Check(r.status == config::WriteStatus::kFileChanged && !r.ok() && r.message.find("try again") != std::string::npos, "an editor's save in the window stops the write" + at + ": " + r.message);
    Check(Read(settings) == race.editor_text, "the editor's bytes survive" + at);
    Check(Read(backup) == made_from, "the backup is the text the write was made from" + at);
    Check(folder_names() == names_before, "no temporary file is left behind" + at);
    Check(WaitUntil([&] { return Int(service.merged("settings.toml"), {"appearance", "scale"}) == 42; }, base::Seconds(5)), "the service reads the editor's file" + at);
    // retry once the editor is done: the change is applied on top of the editor's file
    race.scenario = 0;
    r = DoWrite(&service, "settings.toml", {"appearance", "scale"}, config::Value::MakeInteger(9));
    Check(r.status == config::WriteStatus::kOk, "trying again works" + at);
    Check(Read(settings) == "# edited by hand\n[appearance]\nscale = 9\n", "on top of the editor's text, comments kept" + at);
    Check(Read(backup) == race.editor_text, "and the backup is the editor's version" + at);
    const std::string current = Read(settings);

    if (may_link) {
      // scenario 2: the file is replaced by a symbolic link
      race.scenario = 2;
      r = DoWrite(&service, "settings.toml", {"appearance", "scale"}, config::Value::MakeInteger(10));
      Check(r.status == config::WriteStatus::kFileChanged, "a file swapped for a link stops the write" + at);
      Check(base::IsLink(settings), "the link survives" + at);
      Check(Read(race.link_target) == "[appearance]\nscale = 77  # in the dotfiles\n", "the link's target is untouched" + at);
      Check(Read(backup) == current, "the backup is the file that was swapped" + at);
      // back to a regular file for the next round
      base::DeleteFile(settings);
      Write(settings, "[appearance]\nscale = 2\n");
      race.scenario = 0;
      Check(DoWrite(&service, "settings.toml", {"appearance", "scale"}, config::Value::MakeInteger(3)).status == config::WriteStatus::kOk, "a regular file again is written");
    }

    // scenario 3: a new file with the same bytes and modification time (only the inode and change time differ)
    race.scenario = 3;
    const std::string before_swap = Read(settings);
    r = DoWrite(&service, "settings.toml", {"appearance", "scale"}, config::Value::MakeInteger(11));
    Check(r.status == config::WriteStatus::kFileChanged, "a file replaced by an identical-looking one is noticed" + at);
    Check(Read(settings) == before_swap && Read(backup) == before_swap, "nothing was changed" + at);
    race.scenario = 0;
    Check(DoWrite(&service, "settings.toml", {"appearance", "scale"}, config::Value::MakeInteger(2)).status == config::WriteStatus::kOk, "and a retry works" + at);
  }

  // A file that did not exist yet and appears in the window: it is not overwritten, and no backup appears.
  World v;
  Race fresh;
  fresh.file = v.Config().AppendASCII("links.toml");
  fresh.phase = 1;
  fresh.scenario = 1;
  fresh.editor_text = "# arrived just now\nx = 1\n";
  ConfigServiceOptions fresh_options = v.Options();
  fresh_options.before_replace_for_testing = base::BindLambdaForTesting([&fresh](int phase) {
    if (phase == fresh.phase.load() && fresh.scenario.load() == 1) base::WriteFile(fresh.file, fresh.editor_text);
  });
  ConfigService fresh_service(fresh_options);
  Recorder fresh_recorder;
  Start(&fresh_service, &fresh_recorder);
  r = DoWrite(&fresh_service, "links.toml", {"x"}, config::Value::MakeInteger(5));
  Check(r.status == config::WriteStatus::kFileChanged, "a file that appeared while a new one was being made stops the write");
  Check(Read(fresh.file) == fresh.editor_text && !base::PathExists(v.Config().AppendASCII("links.toml.bak")), "the file that appeared is untouched");
}

void TargetWatcherErrorKeepsTheFolderWatcher() {
  if (!crescent::SymbolicLinksAllowedForTesting("a failing watcher on a link's target is made again")) return;
  NoLooks no_looks;
  World w;
  const base::FilePath target = w.Elsewhere().AppendASCII("settings.toml");
  Write(target, "[a]\nx = 1\n");
  base::CreateDirectory(w.Config());
  Check(crescent::MakeSymbolicLinkForTesting(target, w.Config().AppendASCII("settings.toml")), "link");
  Write(w.Config().AppendASCII("links.toml"), "[b]\ny = 1\n");
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  Check(Int(service.merged("settings.toml"), {"a", "x"}) == 1, "linked file read");

  // The platform says the watcher on the link's target will not call again (simulated: the system's error cannot be forced).
  service.SimulateTargetWatcherErrorForTesting("settings.toml");
  Settle(base::Milliseconds(900));  // the reload that follows makes a new watcher; the 5-second retry has not come yet
  Write(w.Config().AppendASCII("links.toml"), "[b]\ny = 2\n");
  // The folder's watcher is FSEvents, which can be seconds late here: the default wait. The target's watcher (kqueue) is not, so its checks keep 3 seconds.
  Check(WaitUntil([&] { return Int(service.merged("links.toml"), {"b", "y"}) == 2; }), "the folder's watcher is still alive after a target watcher's error");
  Write(target, "[a]\nx = 2\n");
  Check(WaitUntil([&] { return Int(service.merged("settings.toml"), {"a", "x"}) == 2; }, base::Seconds(3)), "and the target is watched again: its next edit is seen");
  Check(base::IsLink(w.Config().AppendASCII("settings.toml")), "the link is still a link");
  // twice in a row
  service.SimulateTargetWatcherErrorForTesting("settings.toml");
  Settle(base::Milliseconds(900));
  Write(target, "[a]\nx = 3\n");
  Check(WaitUntil([&] { return Int(service.merged("settings.toml"), {"a", "x"}) == 3; }, base::Seconds(3)), "again after a second error");
}

// What one write tells the world: one notification, and no reload loop from the backup and temporary files it makes.
void OneWriteOneNotification() {
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), kDefaultsSettings);
  Write(w.Config().AppendASCII("settings.toml"), "[appearance]\nscale = 2\n");
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  int subscriber_calls = 0;
  base::CallbackListSubscription subscription = service.Subscribe(base::BindLambdaForTesting([&] { ++subscriber_calls; }));
  const size_t events_before = recorder.events.size();
  const int settings_before = recorder.Count("settings.toml");
  ConfigWriteResult r = DoWrite(&service, "settings.toml", {"appearance", "scale"}, config::Value::MakeInteger(5));
  Check(r.status == config::WriteStatus::kOk, "the write is ok");
  Settle(base::Milliseconds(1500));  // well past the debounce and the longest wait: any loop would show
  Check(recorder.Count("settings.toml") - settings_before == 1, "one write, one notification for the file");
  Check(recorder.events.size() - events_before == 1, "and none for any other file");
  Check(subscriber_calls == 1, "subscribers are told once");
  // a write that changes nothing says nothing
  r = DoWrite(&service, "settings.toml", {"appearance", "scale"}, config::Value::MakeInteger(5));
  Settle(base::Milliseconds(700));
  Check(r.status == config::WriteStatus::kUnchanged && recorder.events.size() - events_before == 1, "an unchanged write is silent");
  // a second real write: again exactly one
  r = DoWrite(&service, "settings.toml", {"appearance", "scale"}, config::Value::MakeInteger(6));
  Settle(base::Milliseconds(1500));
  Check(recorder.events.size() - events_before == 2, "the second write adds exactly one more");
}

// macOS's folder events can come seconds or minutes after an edit, or never (a slow fseventsd). Here every one is dropped once the watcher has been heard from: what
// is done to a config file is still seen, by the looks (config_service.cc, kLook).
void LateOrLostFolderEvents() {
#if BUILDFLAG(IS_MAC)
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), kDefaultsSettings);
  const base::FilePath settings = w.Config().AppendASCII("settings.toml");
  Write(settings, "[appearance]\nscale = 2\n");
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  // The looks are checked only once the watcher has been heard from (so that it is the looks, not the start's first read, that see each edit). A folder's
  // watcher that says nothing in 30 seconds is the slow fseventsd this case is about: say so and skip it rather than fail.
  if (!WaitUntil([] { return ConfigService::AllWatchersHeardForTesting(); }, base::Seconds(30))) {
    printf("note: the folder's watcher was not heard from in 30 seconds; LateOrLostFolderEvents skipped\n");
    return;
  }
  Settle(base::Milliseconds(1500));  // past the start's second look (kStartupRecheck), which would see the first edit in the looks' place
  ConfigService::HoldBackWatchersForTesting(true);
  const int unheard = ConfigService::UnheardReloadsForTesting();
  const base::TimeDelta soon = base::Seconds(5);
  auto scale = [&] { return Int(service.merged("settings.toml"), {"appearance", "scale"}); };

  Write(settings, "[appearance]\nscale = 3\n");
  Check(WaitUntil([&] { return scale() == 3; }, soon), "with no folder event, an edit is seen");
  Write(settings, "[appearance]\nscale = 4\n");
  Write(settings, "[appearance]\nscale = 5\n");
  Check(WaitUntil([&] { return scale() == 5; }, soon), "two writes of one size back to back end on the second");
  const base::FilePath saved = w.Config().AppendASCII("settings.toml.swp");
  Write(saved, "[appearance]\nscale = 6\n");
  Check(base::ReplaceFile(saved, settings, nullptr) && WaitUntil([&] { return scale() == 6; }, soon), "a rename over the file is seen");
  base::DeleteFile(settings);
  Check(WaitUntil([&] { return StatusOf(service, "settings.toml")->state == config::FileState::kMissing; }, soon), "a delete is seen");
  Write(w.Config().AppendASCII("local/paths.toml"), "[paths]\nfinance = \"/tmp\"\n");
  Check(WaitUntil([&] { return StatusOf(service, "local/paths.toml")->state == config::FileState::kOk; }, soon), "a new file is seen, under local/ too");
  Write(w.Config().AppendASCII("local/layout.toml"), "[widget.mine]\nslot = \"sidebar.top\"\nexec = [\"scripts/mine\"]\n");
  Check(WaitUntil([&] { return StatusOf(service, "local/layout.toml") != nullptr; }, soon), "local/layout.toml is looked at too");
  Write(w.Config().AppendASCII("local/menus.toml"), "[menu.home]\ntitle = \"Home\"\n");
  Check(WaitUntil([&] { return StatusOf(service, "local/menus.toml") != nullptr; }, soon), "and local/menus.toml");

  // An editor that is writing a file in place: half of it is there, and it goes on being written for longer than the looks are apart.
  Write(settings, "[appearance]\nscale = 7\n");
  Check(WaitUntil([&] { return scale() == 7; }, soon), "the file comes back");
  const int told = recorder.Count("settings.toml");
  Write(settings, "[appearance]\nscale = \n");
  for (int i = 0; i < 40; ++i) {
    Settle(base::Milliseconds(50));
    const base::Time now = base::Time::Now();
    base::TouchFile(settings, now, now);
  }
  Write(settings, "[appearance]\nscale = 8\n");
  Check(WaitUntil([&] { return scale() == 8; }, soon), "the finished save is seen");
  Check(recorder.Count("settings.toml") == told + 1, "and no half of it was read: " + std::to_string(recorder.Count("settings.toml") - told));

  const int quiet = ConfigService::ReloadsForTesting();
  Settle(base::Milliseconds(2500));
  Check(ConfigService::ReloadsForTesting() == quiet, "with nothing changing, nothing is read");

  // What the service writes it reads at once, so the looks find nothing: no second read, let alone a loop of them.
  const size_t events = recorder.events.size();
  const ConfigWriteResult r = DoWrite(&service, "settings.toml", {"appearance", "scale"}, config::Value::MakeInteger(9));
  const int written = ConfigService::ReloadsForTesting();
  Settle(base::Milliseconds(2500));
  Check(r.status == config::WriteStatus::kOk && scale() == 9 && recorder.events.size() == events + 1, "a write of the service's own is told once");
  Check(ConfigService::ReloadsForTesting() == written, "and is not read again");

  Check(ConfigService::UnheardReloadsForTesting() == unheard, "none of this by the looks made for a watcher that is not heard from");
  ConfigService::HoldBackWatchersForTesting(false);
#endif
}

// ---- The update test ----

struct Item {
  std::string kind;   // file, link, dir
  std::string bytes;  // file content, or the link's target
  int mode = 0;
  int64_t mtime_sec = 0;
  int64_t mtime_nsec = 0;
  bool operator==(const Item&) const = default;
};

void Collect(const base::FilePath& root, const base::FilePath& dir, std::map<std::string, Item>* out) {
  base::FileEnumerator enumerator(dir, false, kEveryEntry);
  for (base::FilePath path = enumerator.Next(); !path.empty(); path = enumerator.Next()) {
#if BUILDFLAG(IS_WIN)
    base::File::Info info;
    if (!base::GetFileInfo(path, &info)) continue;
    Item item;
    item.mode = static_cast<int>(::GetFileAttributesW(path.value().c_str()));
    item.mtime_sec = info.last_modified.ToDeltaSinceWindowsEpoch().InMicroseconds();
    const std::string name = base::FilePath(path.value().substr(root.value().size() + 1)).AsUTF8Unsafe();
    if (base::IsLink(path)) {
      item.kind = "link";
      item.bytes = crescent::LinkTargetForTesting(path);
    } else if (info.is_directory) {
      item.kind = "dir";
      (*out)[name] = item;
      Collect(root, path, out);
      continue;
    } else {
      item.kind = "file";
      item.bytes = Read(path);
    }
#else
    struct stat st;
    if (lstat(path.value().c_str(), &st) != 0) continue;
    Item item;
    item.mode = st.st_mode & 07777;
#if BUILDFLAG(IS_MAC)
    item.mtime_sec = st.st_mtimespec.tv_sec;
    item.mtime_nsec = st.st_mtimespec.tv_nsec;
#else
    item.mtime_sec = st.st_mtim.tv_sec;
    item.mtime_nsec = st.st_mtim.tv_nsec;
#endif
    std::string name = path.value().substr(root.value().size() + 1);
    if (S_ISLNK(st.st_mode)) {
      item.kind = "link";
      base::FilePath target;
      base::ReadSymbolicLink(path, &target);
      item.bytes = target.value();
    } else if (S_ISDIR(st.st_mode)) {
      item.kind = "dir";
      (*out)[name] = item;
      Collect(root, path, out);
      continue;
    } else if (S_ISREG(st.st_mode)) {
      item.kind = "file";
      item.bytes = Read(path);
    } else {
      item.kind = "other";  // a pipe: never opened
    }
#endif
    (*out)[name] = item;
  }
}

std::map<std::string, Item> Snapshot(const base::FilePath& root) {
  std::map<std::string, Item> items;
  Collect(root, root, &items);
  Item self;
  self.kind = "dir";
#if BUILDFLAG(IS_WIN)
  base::File::Info info;
  if (base::GetFileInfo(root, &info)) self.mtime_sec = info.last_modified.ToDeltaSinceWindowsEpoch().InMicroseconds();
#else
  struct stat st;
  if (lstat(root.value().c_str(), &st) == 0) {
#if BUILDFLAG(IS_MAC)
    self.mtime_sec = st.st_mtimespec.tv_sec;
    self.mtime_nsec = st.st_mtimespec.tv_nsec;
#else
    self.mtime_sec = st.st_mtim.tv_sec;
    self.mtime_nsec = st.st_mtim.tv_nsec;
#endif
  }
#endif
  items["."] = self;  // the folder's own modification time moves if anything is created or removed inside it
  return items;
}

void Age(const base::FilePath& path, int days_ago) {
  const base::Time then = base::Time::Now() - base::Days(days_ago);
  base::TouchFile(path, then, then);
}

void UpdateNeverTouchesUserFiles() {
  const bool may_link = crescent::SymbolicLinksAllowedForTesting("an update never touches a linked links.toml");
  World w;
  // The user's folder: an edited file (odd layout, comments), a symlink into a dotfiles repository, a broken file, and files Crescent has never heard of.
  const base::FilePath config_dir = w.Config();
  Write(config_dir.AppendASCII("settings.toml"), "# mine\n\n[appearance]\n  compact   =  true # yes\n\n[sidebar]\nwidth=999\n");
  Write(w.Elsewhere().AppendASCII("links.toml"), "[[rule]]\nname = \"dotfile\"\n");
  if (may_link) Check(crescent::MakeSymbolicLinkForTesting(w.Elsewhere().AppendASCII("links.toml"), config_dir.AppendASCII("links.toml")), "link for the update test");
  Write(config_dir.AppendASCII("keybindings.toml"), "[bindings\nthis is not toml\n");
  Write(config_dir.AppendASCII("notes.txt"), "keep me\n");
  Write(config_dir.AppendASCII("settings.toml.bak"), "# an old backup\n");
  Write(config_dir.AppendASCII("themes/mine/colors.toml"), "bg = \"#000000\"\n");
  Write(config_dir.AppendASCII("hooks/space-switched.d/10-log.sh"), "#!/bin/sh\necho hi\n");
#if BUILDFLAG(IS_POSIX)
  chmod(config_dir.AppendASCII("hooks/space-switched.d/10-log.sh").value().c_str(), 0755);
#endif
  Write(config_dir.AppendASCII("extensions/.keep"), "");
  Check(crescent::MakeFolderLinkForTesting(w.Elsewhere(), config_dir.AppendASCII("shared")), "a link to a folder");
  // old modification times, so that any write would show
  std::vector<base::FilePath> to_age;
  base::FileEnumerator all(config_dir, true, base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES);
  for (base::FilePath p = all.Next(); !p.empty(); p = all.Next()) to_age.push_back(p);
  for (const base::FilePath& p : to_age) Age(p, 40);
  Age(w.Elsewhere().AppendASCII("links.toml"), 40);
  Age(config_dir, 40);

  Write(w.Defaults().AppendASCII("settings.toml"), kDefaultsSettings);
  Age(w.Defaults().AppendASCII("settings.toml"), 40);
  const std::map<std::string, Item> before = Snapshot(config_dir);
  const std::map<std::string, Item> dotfiles_before = Snapshot(w.Elsewhere());
  Check(before.size() >= 10, "the fixture has its files");

  {
    ConfigService service(w.Options());
    Recorder recorder;
    Start(&service, &recorder);
    Check(service.status("settings.toml")->state == config::FileState::kOk, "update test: settings ok");
    Check(service.status("keybindings.toml")->state == config::FileState::kError, "update test: keybindings broken");
    if (may_link) Check(service.status("links.toml")->state == config::FileState::kSymlink, "update test: links symlinked");
    Check(Int(service.merged("settings.toml"), {"sidebar", "width"}) == 999, "update test: the user's value wins");
    Check(Snapshot(config_dir) == before, "load: every byte, link target and mtime unchanged");

    // many reloads
    for (int i = 0; i < 25; ++i) {
      service.ReloadAll();
      Settle(base::Milliseconds(10));
    }
    ReadNow(service);
    Check(Snapshot(config_dir) == before, "many reloads: unchanged");

    // an update installs new shipped defaults: the whole defaults folder is replaced
    base::DeletePathRecursively(w.Defaults());
    Write(w.Defaults().AppendASCII("settings.toml"),
          "# shipped, version 2\n[appearance]\ncompact = false\nscale = 2\nnew_option = true\n[sidebar]\nwidth = 260\n");
    Write(w.Defaults().AppendASCII("keybindings.toml"), "[bindings]\nnew = \"x\"\n");
    service.ReloadAll();
    Check(WaitUntil([&] { return Int(service.merged("settings.toml"), {"appearance", "scale"}) == 2; }), "update test: new shipped defaults reach the browser");
    Check(service.merged("settings.toml")->GetBool({"appearance", "new_option"}) == std::optional<bool>(true), "update test: a new default arrives with no edit");
    Check(Int(service.merged("settings.toml"), {"sidebar", "width"}) == 999, "update test: the user's edit still wins over the new default");
    Check(service.merged("keybindings.toml")->Get({"bindings", "new"}) != nullptr, "update test: a default for a broken user file still applies");
    Check(Snapshot(config_dir) == before, "a swapped defaults folder: unchanged");
    Check(Snapshot(w.Elsewhere()) == dotfiles_before, "the dotfiles behind a link: unchanged");
    if (may_link) Check(base::IsLink(config_dir.AppendASCII("links.toml")), "the link is still a link");
  }
  // a restart on the new defaults
  {
    ConfigService service(w.Options());
    Recorder recorder;
    Start(&service, &recorder);
    service.ReloadAll();
    ReadNow(service);
    Check(Int(service.merged("settings.toml"), {"sidebar", "width"}) == 999, "after a restart the user's value still wins");
  }
  Check(Snapshot(config_dir) == before, "after teardown and a restart: unchanged");
  Check(Snapshot(w.Elsewhere()) == dotfiles_before, "dotfiles unchanged at the end");
}

// The same promise over the odd things a real folder holds: a link to nowhere, a folder named like a file, a pipe, and a config folder that is itself a link.
void UpdateNeverTouchesOddFiles() {
  const bool may_link = crescent::SymbolicLinksAllowedForTesting("a link to nowhere named settings.toml is never touched");
  {
    World w;
    const base::FilePath config_dir = w.Config();
    base::CreateDirectory(config_dir);
    if (may_link) Check(crescent::MakeSymbolicLinkForTesting(w.Elsewhere().AppendASCII("gone.toml"), config_dir.AppendASCII("settings.toml")), "a link to nowhere named settings.toml");
    Write(config_dir.AppendASCII("keybindings.toml/inside.txt"), "a folder named like a config file\n");
    if (kPipes) {
      Check(MakeFifo(config_dir.AppendASCII("links.toml")), "a pipe named links.toml");
    } else {
      printf("SKIPPED (no pipes in a folder on Windows): a pipe named links.toml is never touched\n");
    }
    Write(config_dir.AppendASCII("notes.txt"), "keep me\n");
    Write(config_dir.AppendASCII("settings.toml.bak"), "# an old backup\n");
    for (const char* name : {"keybindings.toml/inside.txt", "notes.txt", "settings.toml.bak"}) Age(config_dir.AppendASCII(name), 40);
    Age(config_dir.AppendASCII("keybindings.toml"), 40);
    Age(config_dir, 40);
    Write(w.Defaults().AppendASCII("settings.toml"), kDefaultsSettings);
    const std::map<std::string, Item> before = Snapshot(config_dir);
    Check(before.size() >= 4u + may_link + kPipes, "the odd fixture has its files");
    {
      auto service = std::make_unique<ConfigService>(w.Options());
      Recorder recorder;
      Start(service.get(), &recorder);
      if (may_link) Check(StatusOf(*service, "settings.toml")->state == config::FileState::kUnreadable, "a link to nowhere is unreadable, not missing");
      Check(StatusOf(*service, "keybindings.toml")->state == config::FileState::kUnreadable, "a folder named like a file is unreadable");
      if (kPipes) Check(StatusOf(*service, "links.toml")->state == config::FileState::kUnreadable, "a pipe is unreadable");
      Check(Int(service->merged("settings.toml"), {"sidebar", "width"}) == 240, "the shipped defaults still work");
      for (int i = 0; i < 25; ++i) {
        service->ReloadAll();
        Settle(base::Milliseconds(10));
      }
      ReadNow(*service);
      base::DeletePathRecursively(w.Defaults());
      Write(w.Defaults().AppendASCII("settings.toml"), "# version 2\n[sidebar]\nwidth = 260\n");
      service->ReloadAll();
      Check(WaitUntil([&] { return Int(service->merged("settings.toml"), {"sidebar", "width"}) == 260; }), "new defaults arrive");
      std::vector<const char*> odd = {"keybindings.toml"};
      if (may_link) odd.push_back("settings.toml");
      if (kPipes) odd.push_back("links.toml");
      for (const char* name : odd) {
        ConfigWriteResult r = DoWrite(service.get(), name, {"a", "x"}, config::Value::MakeInteger(1));
        Check(!r.ok(), std::string("a write to the odd ") + name + " is refused");
      }
      Check(Snapshot(config_dir) == before, "odd files: every byte, link target, kind and mtime unchanged");
      service.reset();
    }
    Check(PoolIdleSoon(), "teardown with odd files is prompt");
    Check(Snapshot(config_dir) == before, "and unchanged after teardown");
    if (may_link) Check(base::IsLink(config_dir.AppendASCII("settings.toml")), "the link is still what it was");
    if (kPipes) Check(IsFifo(config_dir.AppendASCII("links.toml")), "the pipe is still what it was");
  }
  {
    // the config folder is a symbolic link (a dotfiles repository): what it points to is never changed, and the link stays
    World w;
    const base::FilePath real = w.Root().AppendASCII("dotfiles/crescent");
    Write(real.AppendASCII("settings.toml"), "# mine\n[appearance]\ncompact = true\n");
    Write(real.AppendASCII("notes.txt"), "keep me\n");
    Age(real.AppendASCII("settings.toml"), 40);
    Age(real.AppendASCII("notes.txt"), 40);
    Age(real, 40);
    base::CreateDirectory(w.Config().DirName());
    Check(crescent::MakeFolderLinkForTesting(real, w.Config()), "a symlinked config folder");
    Write(w.Defaults().AppendASCII("settings.toml"), kDefaultsSettings);
    const std::map<std::string, Item> before = Snapshot(real);
    {
      ConfigService service(w.Options());
      Recorder recorder;
      Start(&service, &recorder);
      Check(StatusOf(service, "settings.toml")->state == config::FileState::kOk, "a symlinked folder is read");
      Check(service.merged("settings.toml")->GetBool({"appearance", "compact"}) == std::optional<bool>(true), "with the user's value");
      for (int i = 0; i < 10; ++i) {
        service.ReloadAll();
        Settle(base::Milliseconds(10));
      }
      ReadNow(service);
      Check(Snapshot(real) == before, "a symlinked config folder: every byte and mtime unchanged by loading");
    }
    Check(Snapshot(real) == before && base::IsLink(w.Config()), "and after teardown, with the folder still a link");
  }
}

// An update that ships migrations (issue #279, PR 7), over the same kind of folder: with none that applies every byte stays; with some, only the expected file
// changes, only as expected; never a linked one, never a broken one.
void UpdateWithMigrations() {
  const bool may_link = crescent::SymbolicLinksAllowedForTesting("a migration never touches a linked links.toml");
  World w;
  const base::FilePath config_dir = w.Config();
  const std::string settings = "# mine\n\n[appearance]\n  compact   =  true # yes\n\n[sidebar]\nwidth=999\n";
  Write(config_dir.AppendASCII("settings.toml"), settings);
  Write(w.Elsewhere().AppendASCII("links.toml"), "[old]\nname = \"dotfile\"\n");
  if (may_link) Check(crescent::MakeSymbolicLinkForTesting(w.Elsewhere().AppendASCII("links.toml"), config_dir.AppendASCII("links.toml")), "link for the migration update test");
  Write(config_dir.AppendASCII("commands.jsonc"), "{ \"commands\": [\n");
  Write(config_dir.AppendASCII("keybindings.toml"), "[bindings\nthis is not toml\n");
  Write(config_dir.AppendASCII("notes.txt"), "keep me\n");
  for (const char* name : {"settings.toml", "commands.jsonc", "keybindings.toml", "notes.txt"}) Age(config_dir.AppendASCII(name), 40);
  Age(w.Elsewhere().AppendASCII("links.toml"), 40);
  Age(config_dir, 40);
  Write(w.Defaults().AppendASCII("settings.toml"), kDefaultsSettings);
  Write(w.Defaults().AppendASCII("migrations/README"), "none apply\n");
  const std::map<std::string, Item> before = Snapshot(config_dir);
  const std::map<std::string, Item> dotfiles_before = Snapshot(w.Elsewhere());
  ConfigServiceOptions options = w.Options();
  options.migration_markers = w.UserData().AppendASCII("config-migrations");

  // an update with no migration, and one whose migrations find nothing to do
  Check(ConfigService::RunMigrations(options).empty(), "no migration shipped");
  Write(w.Defaults().AppendASCII("migrations/20270101000000-nothing.toml"), "file = \"settings.toml\"\n[[remove]]\nkey = \"sidebar.not_there\"\n");
  Check(ConfigService::RunMigrations(options).size() == 1, "one that applies to nothing");
  Check(Snapshot(config_dir) == before && Snapshot(w.Elsewhere()) == dotfiles_before, "no migration applies: every byte, link target and mtime unchanged");

  Write(w.Defaults().AppendASCII("migrations/20270201000000-linked.toml"), "file = \"links.toml\"\n[[rename]]\nfrom = \"old.name\"\nto = \"old.title\"\n");
  Write(w.Defaults().AppendASCII("migrations/20270202000000-width.toml"),
        "file = \"settings.toml\"\n[[rename]]\nfrom = \"sidebar.width\"\nto = \"sidebar.breadth\"\n");
  Write(w.Defaults().AppendASCII("migrations/20270203000000-broken.toml"),
        "file = \"commands.jsonc\"\nstock = [\"" + std::string(64, '0') + "\"]\n");
  Write(w.Defaults().AppendASCII("migrations/20270204000000-after.toml"), "file = \"settings.toml\"\n[[remove]]\nkey = \"appearance.compact\"\n");
  Write(w.Defaults().AppendASCII("migrations/20270205000000-waits.toml"),
        "file = \"commands.jsonc\"\nstock = [\"" + std::string(64, '1') + "\"]\n");
  options.migrations = ConfigService::RunMigrations(options);
  // The broken file holds back only its own later migration; the other file's still runs.
  Check(options.migrations.size() == 4 && options.migrations.back().id == "20270204000000-after",
        "linked, width, the broken one and the other file's; not the broken file's next one");
  Check(!base::PathExists(options.migration_markers.AppendASCII("20270203000000-broken.done")) &&
            !base::PathExists(options.migration_markers.AppendASCII("20270205000000-waits.done")),
        "the failed migration and the one behind it are not recorded");

  std::map<std::string, Item> after = Snapshot(config_dir);
  std::vector<std::string> backups;
  for (const auto& [name, item] : after) {
    if (name.rfind("settings.toml.bak.", 0) == 0) backups.push_back(name);
  }
  Check(backups.size() == 2 && std::any_of(backups.begin(), backups.end(), [&](const std::string& name) { return after[name].bytes == settings; }),
        "each change has its backup, the first one with the original bytes");
  Check(after["settings.toml"].bytes == "# mine\n\n[appearance]\n\n[sidebar]\nbreadth=999\n",
        "only the two keys' lines changed: " + after["settings.toml"].bytes);
  for (const std::string& name : backups) after.erase(name);
  std::map<std::string, Item> expected = before;
  // The changed file and the folder (it gained the backups) are the only differences.
  expected["settings.toml"] = after["settings.toml"];
  expected["."] = after["."];
  Check(after == expected, "every other file, the broken ones included: unchanged");
  Check(Snapshot(w.Elsewhere()) == dotfiles_before && (!may_link || base::IsLink(config_dir.AppendASCII("links.toml"))), "the linked file is never touched");

  // and the browser started on the result says what happened
  ConfigService service(options);
  Recorder recorder;
  Start(&service, &recorder);
  Check(Int(service.merged("settings.toml"), {"sidebar", "breadth"}) == 999, "the migrated value is read");
  Check(service.status("commands.jsonc")->state == config::FileState::kError, "the broken file is still reported");
  Check(Read(w.StatusFile()).find("\"result\": \"failed\"") != std::string::npos, "config-status.json lists the failure");
}

// local/paths.toml is a known file. A name the CLI would warn about is a warning here too, including the count of the ones that did not fit.
void PlaceNamesAreWarnings() {
  World w;
  // A setting Crescent knows, so the status line can only be the paths warning. kDefaultsSettings names three keys that are not settings.
  Write(w.Defaults().AppendASCII("settings.toml"), "[appearance]\nmode = \"spectrum\"\n");
  std::string text = "[paths]\nFinance = \"/tmp\"\n";
  for (int i = 0; i < 20; ++i) text += "Bad" + std::to_string(i) + " = \"/tmp\"\n";
  Write(w.Config().AppendASCII("local/paths.toml"), text);
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  const config::FileStatus* status = StatusOf(service, "local/paths.toml");
  const std::string finance = "paths.Finance: \"Finance\" is not a name; use lowercase letters, digits, - and _, starting with a letter or digit, at most 32 bytes";
  Check(status && status->state == config::FileState::kOk, "a bad place name still loads");
  Check(status && status->warnings.size() == 20 && status->more_warnings == 1, "both warning fields are copied");
  Check(status && !status->warnings.empty() && status->warnings.front() == finance, "Finance is not a name: " + (status && !status->warnings.empty() ? status->warnings.front() : std::string()));
  Check(service.status_line().kind == config::StatusLine::Kind::kWarning, "the browser does not say every file loaded");
  Check(service.status_line().text == "local/paths.toml: " + finance + " (and 20 more)", "the status line names the file: " + service.status_line().text);
}

// A rule of downloads.toml names an app through local/paths.toml: what is wrong with the place is a warning of downloads.toml, and a change of the place is news for it.
void DownloadRulePlacesAreWarnings() {
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), "[appearance]\nmode = \"spectrum\"\n");
  Write(w.Config().AppendASCII("downloads.toml"), "[download.papers]\ntype = \"pdf\"\nopen_with = \"{path:viewer}\"\n");
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  const auto warns = [&](const std::string& text) {
    const config::FileStatus* status = StatusOf(service, "downloads.toml");
    if (!status) return false;
    if (text.empty()) return std::ranges::none_of(status->warnings, [](const std::string& line) { return line.starts_with("download.papers"); });
    return std::ranges::count(status->warnings, "download.papers: " + text) == 1;
  };
  Check(warns("choose a folder for `viewer` on this computer"), "a place this computer does not have");
#if BUILDFLAG(IS_MAC)
  Write(w.Config().AppendASCII("local/paths.toml"), "[paths]\nviewer = \"/opt/viewer\"\n");
  service.ReloadAll();
  Check(WaitUntil([&] { return warns("open_with opens files with an app; for a program, use a download-finished hook"); }), "a place that is not an app");
#endif
  // A full path of this system: one that is not is a warning of its own.
#if BUILDFLAG(IS_WIN)
  Write(w.Config().AppendASCII("local/paths.toml"), "[paths]\nviewer = \"C:/Viewer/viewer.exe\"\n");
#else
  Write(w.Config().AppendASCII("local/paths.toml"), "[paths]\nviewer = \"/Applications/Viewer.app\"\n");
#endif
  service.ReloadAll();
  Check(WaitUntil([&] { return warns(""); }), "an app: nothing to say");
#if !BUILDFLAG(IS_MAC)
  const config::FileStatus* status = StatusOf(service, "downloads.toml");
  Check(status && std::ranges::count(status->warnings, "open_with: downloads are not opened on this system yet") == 1, "but that nothing is opened here");
#endif
}

// local/ is a link to a folder. Renaming that folder away must not look like the person deleted the file.
void LocalFolderComesAndGoes() {
#if BUILDFLAG(IS_POSIX)
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), kDefaultsSettings);
  const base::FilePath volume = w.Root().AppendASCII("volume");
  Write(volume.AppendASCII("paths.toml"), "[paths]\nfinance = \"/Volumes/Work/Finance\"\n");
  base::CreateDirectory(w.Config());
  Check(base::CreateSymbolicLink(volume, w.Config().AppendASCII("local")), "local/ points at the volume");
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  const config::FileStatus* loaded = StatusOf(service, "local/paths.toml");
  Check(loaded && loaded->state == config::FileState::kOk, "local/paths.toml loaded through the link");
  const config::Value* merged = service.merged("local/paths.toml");
  Check(merged && merged->GetString({"paths", "finance"}) == std::optional<std::string>("/Volumes/Work/Finance"), "the place is read");

  const base::FilePath away = w.Root().AppendASCII("volume-away");
  Check(base::Move(volume, away), "the volume is renamed away");
  service.ReloadAll();
  Check(WaitUntil([&] { return StatusOf(service, "local/paths.toml")->state == config::FileState::kUnreadable; }), "an unavailable local/ is unreadable, not missing");
  const config::Value* kept = service.merged("local/paths.toml");
  Check(kept && kept->GetString({"paths", "finance"}) == std::optional<std::string>("/Volumes/Work/Finance"), "the last good layer stays");

  Check(base::Move(away, volume), "the volume comes back");
  service.ReloadAll();
  Check(WaitUntil([&] { return StatusOf(service, "local/paths.toml")->state == config::FileState::kOk; }), "local/paths.toml is read again");
  const config::Value* back = service.merged("local/paths.toml");
  Check(back && back->GetString({"paths", "finance"}) == std::optional<std::string>("/Volumes/Work/Finance"), "the place is back");
#endif
}

// What config-status.json lists under `programs`, one "kind id file program: skipped" for each, in the document's order.
std::string ListedPrograms(const World& w) {
  std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(Read(w.StatusFile()), 0);
  const base::ListValue* programs = parsed ? parsed->FindList("programs") : nullptr;
  std::string out;
  if (!programs) return out;
  for (const base::Value& item : *programs) {
    const base::DictValue& program = item.GetDict();
    auto text = [&program](const char* key) {
      const std::string* value = program.FindString(key);
      return value ? *value : std::string();
    };
    out += text("kind") + " " + text("id") + " " + text("file") + " " + text("program") + ": " + text("skipped") + "\n";
  }
  return out;
}

std::string WidgetIds(const ConfigService& service) {
  std::string out;
  if (const config::LayoutResolved* layout = service.layout_resolved()) {
    for (const config::WidgetEntry& widget : layout->widgets) out += widget.id + " ";
  }
  return out;
}

// Lists the widgets with programs under `programs`, now and at each change, as ScriptWidgets does for the browser's service.
base::CallbackListSubscription DeclareWidgets(ConfigService* service) {
  auto declare = [](ConfigService* of) {
    if (of->layout_resolved()) of->SetDeclaredProgramsOfKind("widget", config::LayoutProgramEntries(*of->layout_resolved()));
  };
  declare(service);
  return service->Subscribe(base::BindRepeating(declare, base::Unretained(service)));
}

// layout.toml (v0.2 step 5): read and checked, and its widgets listed under `programs`. (script_widgets_smoke runs them.)
void WidgetsAreDeclared() {
  World w;
  // A setting Crescent knows, so the status line can only be a widget's warning (kDefaultsSettings names keys that are not settings).
  Write(w.Defaults().AppendASCII("settings.toml"), "[appearance]\nmode = \"spectrum\"\n");
  Write(w.Defaults().AppendASCII("layout.toml"), "# no widgets\n");
  Write(w.Defaults().AppendASCII("commands.jsonc"), "{\"commands\": []}\n");
  const std::string commands = "{\"commands\": [{\"id\": \"user.board\", \"title\": \"Board\", \"url\": \"https://a.com/\"}]}\n";
  const std::string prs = "[widget.prs]\nslot = \"sidebar.top\"\nexec = [\"scripts/open-prs\"]\non_click = \"user.board\"\n";
  const std::string disk = "[widget.disk]\nslot = \"sidebar.bottom\"\nexec = [\"scripts/disk\"]\norder = -1\n";
  const std::string bad = "[widget.bad]\nslot = \"top\"\n";
  Write(w.Config().AppendASCII("commands.jsonc"), commands);
  Write(w.Config().AppendASCII("layout.toml"), prs + disk + bad);
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);

  const base::CallbackListSubscription declared = DeclareWidgets(&service);
  const std::string disk_listed = "widget disk layout.toml scripts/disk: \n";
  const std::string prs_listed = "widget prs layout.toml scripts/open-prs: \n";
  const std::string slot_warning = "widget.bad: slot must be \"sidebar.top\" or \"sidebar.bottom\"";
  const config::FileStatus* status = StatusOf(service, "layout.toml");
  Check(status && status->state == config::FileState::kOk, "layout.toml: ok");
  Check(status && status->warnings == std::vector<std::string>{slot_warning} && status->more_warnings == 0,
        "layout.toml: the bad widget's warning: " + (status && !status->warnings.empty() ? status->warnings.front() : std::string()));
  Check(service.status_line().text == "layout.toml: " + slot_warning, "the status line says it: " + service.status_line().text);
  Check(recorder.Count("layout.toml") == 1, "layout.toml reports its first state once");
  Check(WidgetIds(service) == "disk prs ", "the widgets, by their order: " + WidgetIds(service));
  const config::WidgetEntry* widget = service.layout_resolved() ? service.layout_resolved()->Find("prs") : nullptr;
  Check(widget && widget->click == config::WidgetClick::kCommand && widget->on_click == "user.board", "a click may name an entry of commands.jsonc");
  Check(WaitUntil([&] { return ListedPrograms(w) == disk_listed + prs_listed; }), "programs lists each widget:\n" + ListedPrograms(w));

  // The programs another file declares are listed beside them.
  config::ProgramEntry command;
  command.kind = "command";
  command.id = "user.note";
  command.file = "commands.jsonc";
  command.program = "scripts/note";
  service.SetDeclaredProgramsOfKind("command", {command});
  const std::string command_listed = "command user.note commands.jsonc scripts/note: \n";
  Check(WaitUntil([&] { return ListedPrograms(w) == command_listed + disk_listed + prs_listed; }), "beside a command's:\n" + ListedPrograms(w));

  // Another program and nothing else: the file's status does not change, and the list still does.
  Write(w.Config().AppendASCII("layout.toml"), prs + "[widget.disk]\nslot = \"sidebar.bottom\"\nexec = [\"scripts/disk-free\"]\norder = -1\n" + bad);
  ReadNow(service);
  const std::string free_listed = "widget disk layout.toml scripts/disk-free: \n";
  Check(WaitUntil([&] { return ListedPrograms(w) == command_listed + free_listed + prs_listed; }), "a changed program is listed:\n" + ListedPrograms(w));

  // commands.jsonc alone changes: the widgets are read again.
  Write(w.Config().AppendASCII("commands.jsonc"), "{\"commands\": []}\n");
  ReadNow(service);
  const std::string click_warning = "widget.prs: on_click names \"user.board\", which is not a command or an entry of commands.jsonc";
  Check(WaitUntil([&] { return WidgetIds(service) == "disk "; }), "the widget whose entry is gone is left out: " + WidgetIds(service));
  Check(StatusOf(service, "layout.toml")->warnings == std::vector<std::string>({click_warning, slot_warning}), "and says why");
  Check(WaitUntil([&] { return ListedPrograms(w) == command_listed + free_listed; }), "and is listed no more:\n" + ListedPrograms(w));

  // The same when Settings changes commands.jsonc (Reset), where the watcher has nothing left to find.
  Write(w.Config().AppendASCII("commands.jsonc"), commands);
  ReadNow(service);
  Check(WaitUntil([&] { return WidgetIds(service) == "disk prs "; }), "the entry is back: " + WidgetIds(service));
  auto reset = [&service](const std::string& file) {
    bool done = false;
    bool ok = false;
    service.ResetFile(file, base::BindLambdaForTesting([&](crescent::ConfigExampleResult result) {
                        ok = result.status == crescent::ConfigExampleResult::Status::kDone;
                        done = true;
                      }));
    Check(WaitUntil([&] { return done; }) && ok, "Reset " + file);
  };
  reset("commands.jsonc");
  Check(WidgetIds(service) == "disk ", "a reset commands.jsonc is seen by the widgets: " + WidgetIds(service));
  Check(WaitUntil([&] { return ListedPrograms(w) == command_listed + free_listed; }), "and by the list:\n" + ListedPrograms(w));

  // Reset of layout.toml, from a file with no warning to one with none: only the list tells the difference.
  Write(w.Config().AppendASCII("layout.toml"), disk);
  ReadNow(service);
  Check(WaitUntil([&] { return ListedPrograms(w) == command_listed + disk_listed; }), "one widget and no warning:\n" + ListedPrograms(w));
  reset("layout.toml");
  Check(WidgetIds(service).empty(), "the example declares no widgets");
  Check(WaitUntil([&] { return ListedPrograms(w) == command_listed; }), "and none is listed:\n" + ListedPrograms(w));
}

// The names of config-status.json's `files`, in the document's order.
std::string ListedFiles(const World& w) {
  std::optional<base::DictValue> parsed = base::JSONReader::ReadDict(Read(w.StatusFile()), 0);
  const base::ListValue* files = parsed ? parsed->FindList("files") : nullptr;
  std::string out;
  if (!files) return out;
  for (const base::Value& item : *files) {
    const std::string* name = item.GetDict().FindString("name");
    out += (name ? *name : std::string()) + " ";
  }
  return out;
}

// The menus in force, as "id=title" in their order. A row or a rename with no title of its own is "id=", and a hidden one ends in "!".
std::string MenuLines(const ConfigService& service) {
  std::string out;
  if (const config::MenusResolved* menus = service.menus_resolved()) {
    for (const config::MenuNode& node : menus->nodes) out += node.id + "=" + node.title + (node.hidden ? "! " : " ");
  }
  return out;
}

// What this computer adds to the menus: local/menus.toml is laid over menus.toml, with a status and last good values of its own.
void MenusOfThisComputer() {
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), "[appearance]\nmode = \"spectrum\"\n");
  Write(w.Defaults().AppendASCII("menus.toml"), "# no menus\n");
  const std::string shared = "[menu.work]\ntitle = \"Work\"\n[menu.work.done]\ncommand = \"tab.archive\"\n[menu.tab.duplicate]\nhidden = true\n";
  // The menus with the shared file's three tables in force and `own` after its group. What is renamed or hidden comes last.
  const auto with = [](const std::string& own) { return "work=Work work.done= " + own + "tab.duplicate=! "; };
  const std::string shared_lines = with("");
  const base::FilePath shared_file = w.Config().AppendASCII("menus.toml");
  const base::FilePath local_file = w.Config().AppendASCII("local/menus.toml");
  Write(shared_file, shared);
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  Check(MenuLines(service) == shared_lines, "the shared menus: " + MenuLines(service));
  Check(!StatusOf(service, "local/menus.toml") && recorder.Count("local/menus.toml") == 0, "without local/menus.toml nothing is said of it");
  Check(ListedFiles(w).find("local/menus.toml") == std::string::npos, "nor in config-status.json: " + ListedFiles(w));

  // It appears: a shared group gets another title, a shared hide is undone, and a group of this computer's own comes after the shared ones.
  const std::string over = "[menu.work]\ntitle = \"Office\"\n[menu.tab.duplicate]\nhidden = false\n";
  const std::string own = "[menu.home]\ntitle = \"Home\"\n";
  const std::string both_lines = "work=Office work.done= home=Home tab.duplicate= ";
  const int shared_told = recorder.Count("menus.toml");
  Write(local_file, over + own);
  ReadNow(service);
  Check(WaitUntil([&] { return MenuLines(service) == both_lines; }), "local/menus.toml is laid over the shared file: " + MenuLines(service));
  const config::FileStatus* local = StatusOf(service, "local/menus.toml");
  Check(local && local->state == config::FileState::kOk && local->warnings.empty() && recorder.Count("local/menus.toml") == 1, "local/menus.toml has its own status");
  Check(recorder.Count("menus.toml") == shared_told + 1, "and who follows menus.toml is told once: the menus are read from that file's news");
  Check(ListedFiles(w).find(" menus.toml local/menus.toml ") != std::string::npos, "listed after its shared file: " + ListedFiles(w));
  std::string told;
  for (const config::FileStatus& status : service.statuses()) told += status.name + " ";
  Check(told.find(" menus.toml local/menus.toml ") != std::string::npos, "and after it in statuses(): " + told);

  // What is wrong with it is said as its own, in the status document too, although nothing of the shared file changed.
  const std::string warning = "menu.bad: needs a title";
  Write(local_file, over + own + "[menu.bad]\naliases = [\"b\"]\n");
  ReadNow(service);
  Check(WaitUntil([&] { return service.status_line().text == "local/menus.toml: " + warning; }), "its warning is its own: " + service.status_line().text);
  Check(StatusOf(service, "menus.toml") && StatusOf(service, "menus.toml")->warnings.empty(), "and not the shared file's");
  Check(WaitUntil([&] { return Read(w.StatusFile()).find(warning) != std::string::npos; }), "and config-status.json has it");
  Check(MenuLines(service) == both_lines, "the other tables still apply: " + MenuLines(service));

  // Two groups of one `order` come in the file's order, so swapping them is a change of that file.
  const std::string alpha = "[menu.alpha]\ntitle = \"A\"\n";
  const std::string beta = "[menu.beta]\ntitle = \"B\"\n";
  Write(local_file, alpha + beta);
  ReadNow(service);
  Check(WaitUntil([&] { return MenuLines(service) == with("alpha=A beta=B "); }), "two groups of this computer: " + MenuLines(service));
  Write(local_file, beta + alpha);
  ReadNow(service);
  Check(WaitUntil([&] { return MenuLines(service) == with("beta=B alpha=A "); }), "swapped: " + MenuLines(service));

  // A row for an entry of commands.jsonc that is not there yet, and then is: both files are read again for it, and the warning goes.
  Write(local_file, own + "[menu.home.board]\ncommand = \"user.board\"\n");
  ReadNow(service);
  auto local_warnings = [&service] {
    const config::FileStatus* status = StatusOf(service, "local/menus.toml");
    return status ? status->warnings.size() : size_t{99};
  };
  Check(WaitUntil([&] { return local_warnings() == 1; }), "a row for an entry that is not there is refused, by the local file");
  Write(w.Config().AppendASCII("commands.jsonc"), "{\"commands\": [{\"id\": \"user.board\", \"title\": \"Board\", \"url\": \"https://example.com/\"}]}");
  ReadNow(service);
  Check(WaitUntil([&] { return MenuLines(service) == with("home=Home home.board= "); }), "the entry brings the local row: " + MenuLines(service));
  Check(WaitUntil([&] { return local_warnings() == 0; }), "and the local file has no warning left");
  Check(WaitUntil([&] { return Read(w.StatusFile()).find("menu.home.board") == std::string::npos; }), "nor has config-status.json");

  // A file that does not parse keeps its own last good menus and leaves the other in force, both ways round.
  const std::string last_good = with("home=Home home.board= ");
  Write(local_file, "[menu.home\n");
  ReadNow(service);
  auto state = [&service](const char* name) {
    const config::FileStatus* status = StatusOf(service, name);
    return status ? status->state : config::FileState::kMissing;
  };
  Check(WaitUntil([&] { return state("local/menus.toml") == config::FileState::kError; }), "a broken local/menus.toml is an error");
  Check(state("menus.toml") == config::FileState::kOk && MenuLines(service) == last_good, "its last good menus stay, and the shared ones: " + MenuLines(service));
  Write(shared_file, "[menu.work]\ntitle = \"Work\"\n");
  ReadNow(service);
  Check(WaitUntil([&] { return MenuLines(service) == "work=Work home=Home home.board= "; }), "the shared file still changes: " + MenuLines(service));
  Write(shared_file, "[menu.work\n");
  Write(local_file, own);
  ReadNow(service);
  Check(WaitUntil([&] { return state("menus.toml") == config::FileState::kError && state("local/menus.toml") == config::FileState::kOk; }), "now the shared file is broken");
  Check(MenuLines(service) == "work=Work home=Home ", "its last good menus stay, and the local file still changes: " + MenuLines(service));

  // Gone: the menus are as the shared file says, and nothing is said of the local one.
  Write(shared_file, shared);
  Check(base::DeleteFile(local_file), "delete local/menus.toml");
  ReadNow(service);
  Check(WaitUntil([&] { return MenuLines(service) == shared_lines; }), "the shared menus are back: " + MenuLines(service));
  Check(!StatusOf(service, "local/menus.toml"), "and local/menus.toml has no status");
  Check(ListedFiles(w).find("local/menus.toml") == std::string::npos, "nor a line in config-status.json: " + ListedFiles(w));
}

// Three more files with a local/ overlay: commands.jsonc, live-folders.toml and downloads.toml. What each has in force, as "id=<title, name or folder>@<the file that declares it>", and how
// one entry of it is written.
struct OverlaidFile {
  std::string shared;
  std::string local;
  std::string (*lines)(const ConfigService& service);
  std::string (*text)(const std::vector<std::pair<std::string, std::string>>& entries);  // a file with these entries, as {id, word}
  std::string empty;   // the shipped file
  std::string broken;  // a file that does not parse
};
std::vector<OverlaidFile> OverlaidFiles() {
  const auto commands = [](const ConfigService& service) {
    std::string out;
    if (const config::CommandsResolved* resolved = service.commands_resolved()) {
      for (const config::CommandEntry& entry : resolved->entries) out += entry.id + "=" + entry.title + "@" + config::CommandFileOf(entry) + " ";
    }
    return out;
  };
  const auto commands_text = [](const std::vector<std::pair<std::string, std::string>>& entries) {
    std::string out;
    for (const auto& [id, word] : entries) {
      if (!out.empty()) out += ", ";
      out += "{\"id\": \"user." + id + "\", \"title\": \"" + word + "\"" + (word.empty() ? "" : ", \"url\": \"https://example.com/\"") + "}";
    }
    return "{\"commands\": [" + out + "]}\n";
  };
  const auto live = [](const ConfigService& service) {
    std::string out;
    if (const config::LiveFoldersResolved* resolved = service.live_folders_resolved()) {
      for (const config::LiveFolderEntry& entry : resolved->entries) out += "user." + entry.id + "=" + entry.name + "@" + entry.file + " ";
    }
    return out;
  };
  const auto live_text = [](const std::vector<std::pair<std::string, std::string>>& entries) {
    std::string out = "# live folders\n";
    for (const auto& [id, word] : entries) out += "[live." + id + "]\nname = \"" + word + "\"\nspace = \"Work\"\nrun = [\"scripts/a\"]\n";
    return out;
  };
  const auto downloads = [](const ConfigService& service) {
    std::string out;
    if (const config::DownloadsResolved* resolved = service.downloads_resolved()) {
      for (const config::DownloadRule& rule : resolved->rules) out += "user." + rule.id + "=" + rule.name + "@" + rule.file + " ";
    }
    return out;
  };
  const auto downloads_text = [](const std::vector<std::pair<std::string, std::string>>& entries) {
    std::string out = "# rules\n";
    for (const auto& [id, word] : entries) out += "[download." + id + "]\ntype = \"pdf\"\n" + (word.empty() ? std::string() : "name = \"" + word + "\"\n");
    return out;
  };
  return {{config::kCommandsFileName, config::kLocalCommandsFileName, commands, commands_text, "{\"commands\": []}\n", "{\"commands\": ["},
          {config::kLiveFoldersFileName, config::kLocalLiveFoldersFileName, live, live_text, "# none\n", "[live.one\n"},
          {config::kDownloadsFileName, config::kLocalDownloadsFileName, downloads, downloads_text, "# none\n", "[download.one\n"}};
}

// local/commands.jsonc, local/live-folders.toml and local/downloads.toml are laid over their shared files by id, as local/menus.toml is: each has its own status and its own
// last good entries, an edit applies while the browser runs, and without the file the shared entries are back.
void OverlaysOfThisComputer() {
  for (const OverlaidFile& file : OverlaidFiles()) {
    const std::string at = " [" + file.local + "]";
    World w;
    Write(w.Defaults().AppendASCII("settings.toml"), "[appearance]\nmode = \"spectrum\"\n");
    Write(w.Defaults().AppendASCII(file.shared), file.empty);
    const base::FilePath shared_file = w.Config().AppendASCII(file.shared);
    const base::FilePath local_file = w.Config().AppendASCII(file.local);
    const auto from = [](const std::string& id, const std::string& word, const std::string& name) { return "user." + id + "=" + word + "@" + name + " "; };
    Write(shared_file, file.text({{"one", "One"}, {"two", "Two"}}));
    const std::string shared_lines = from("one", "One", file.shared) + from("two", "Two", file.shared);
    ConfigService service(w.Options());
    Recorder recorder;
    Start(&service, &recorder);
    const auto state = [&service](const std::string& name) {
      const config::FileStatus* status = service.status(name);
      return status ? status->state : config::FileState::kMissing;
    };
    Check(file.lines(service) == shared_lines, "the shared entries" + at + ": " + file.lines(service));
    Check(!service.status(file.local) && recorder.Count(file.local) == 0 && ListedFiles(w).find(file.local) == std::string::npos, "without it nothing is said of it" + at);

    // It appears, while the browser runs: a shared entry is replaced as a whole, another is added, and who follows the shared file is told once.
    const int shared_told = recorder.Count(file.shared);
    Write(local_file, file.text({{"one", "Here"}, {"three", "Three"}}));
    ReadNow(service);
    const std::string both = from("two", "Two", file.shared) + from("one", "Here", file.local) + from("three", "Three", file.local);
    Check(WaitUntil([&] { return file.lines(service) == both; }), "it is laid over the shared file" + at + ": " + file.lines(service));
    Check(state(file.local) == config::FileState::kOk && recorder.Count(file.local) == 1, "with a status of its own" + at);
    Check(recorder.Count(file.shared) == shared_told + 1, "and who follows the shared file is told once" + at);
    Check(WaitUntil([&] { return ListedFiles(w).find(" " + file.shared + " " + file.local + " ") != std::string::npos; }), "listed after its shared file" + at + ": " + ListedFiles(w));

    // What is wrong with an entry of it is said as its own. The entry is not used, and the others are.
    Write(local_file, file.text({{"one", "Here"}, {"three", ""}}));
    ReadNow(service);
    const std::string without_three = from("two", "Two", file.shared) + from("one", "Here", file.local);
    Check(WaitUntil([&] { return file.lines(service) == without_three; }), "an entry with a mistake is left out" + at + ": " + file.lines(service));
    Check(service.status(file.local) && service.status(file.local)->warnings.size() == 1 && service.status(file.shared) && service.status(file.shared)->warnings.empty(),
          "and is a warning of the file that holds it alone" + at);
    Check(service.status_line().text.starts_with(file.local + ": "), "which the status line names" + at + ": " + service.status_line().text);

    // One that does not parse keeps its last good entries, and the shared file still changes.
    Write(local_file, file.broken);
    ReadNow(service);
    Check(WaitUntil([&] { return state(file.local) == config::FileState::kError; }), "a broken one is an error" + at);
    Check(state(file.shared) == config::FileState::kOk && file.lines(service) == without_three, "its last good entries stay" + at + ": " + file.lines(service));
    Write(shared_file, file.text({{"one", "One"}, {"two", "Second"}}));
    ReadNow(service);
    Check(WaitUntil([&] { return file.lines(service) == from("two", "Second", file.shared) + from("one", "Here", file.local); }), "and the shared file still changes" + at + ": " + file.lines(service));

    // Gone: the shared entries are back, the replaced one too, and nothing is said of it.
    Write(shared_file, file.text({{"one", "One"}, {"two", "Two"}}));
    Check(base::DeleteFile(local_file), "delete it" + at);
    ReadNow(service);
    Check(WaitUntil([&] { return file.lines(service) == shared_lines; }), "the shared entries are back" + at + ": " + file.lines(service));
    Check(!service.status(file.local) && WaitUntil([&] { return ListedFiles(w).find(file.local) == std::string::npos; }), "and nothing is said of it" + at);
  }
}

// The three behind a local/ that is a link: a first folder that is not there, an edit that only the look at local/ sees, and a folder that goes away.
void OverlaysBehindALink() {
  NoLooks no_looks;
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), "[appearance]\nmode = \"spectrum\"\n");
  const std::vector<OverlaidFile> files = OverlaidFiles();
  const base::FilePath volume = w.Root().AppendASCII("volume");
  const auto behind = [&volume](const OverlaidFile& file) { return volume.AppendASCII(file.local.substr(config::kLocalFolderPrefix.size())); };
  for (const OverlaidFile& file : files) {
    Write(w.Defaults().AppendASCII(file.shared), file.empty);
    Write(w.Config().AppendASCII(file.shared), file.text({{"one", "One"}}));
  }
  Check(LinkFolder(volume, w.Config().AppendASCII("local")), "local/ points at a volume that is not there");
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  for (const OverlaidFile& file : files) {
    Check(!service.status(file.local) && file.lines(service) == "user.one=One@" + file.shared + " ", "never seen: nothing is said of it, and the shared entry is used [" + file.local + "]");
  }
  WaitUntil([] { return ConfigService::AllWatchersHeardForTesting(); }, base::Seconds(30));
  Settle(base::Milliseconds(1500));
  for (const OverlaidFile& file : files) Write(behind(file), file.text({{"one", "Here"}}));
  for (const OverlaidFile& file : files) {
    Check(WaitUntil([&] { return file.lines(service) == "user.one=Here@" + file.local + " "; }), "the volume that appears is read [" + file.local + "]: " + file.lines(service));
  }
  if (WatchersSettled("OverlaysBehindALink")) {
    NoWatchers no_watchers;
    for (const OverlaidFile& file : files) {
      Write(behind(file), file.text({{"one", "Again"}}));
      Check(WaitUntil([&] { return file.lines(service) == "user.one=Again@" + file.local + " "; }, base::Seconds(10)), "an edit there is seen by the look [" + file.local + "]: " + file.lines(service));
    }
  }
  std::vector<std::string> last;
  for (const OverlaidFile& file : files) last.push_back(file.lines(service));
  Check(base::Move(volume, w.Root().AppendASCII("volume-away")), "the volume is renamed away");
  ReadNow(service);
  auto kept = last.begin();
  for (const OverlaidFile& file : files) {
    Check(WaitUntil([&] {
            const config::FileStatus* status = service.status(file.local);
            return status && status->state == config::FileState::kUnreadable;
          }),
          "one that was seen is unreadable, not missing [" + file.local + "]");
    Check(file.lines(service) == *kept, "and its entries stay [" + file.local + "]: " + file.lines(service));
    ++kept;
  }
}

// What names an id sees both files: a key and a menu row for an entry that only local/commands.jsonc has, and a chain of one file that names an entry of the other.
void KeysAndMenusNameALocalCommand() {
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), "[appearance]\nmode = \"spectrum\"\n");
  Write(w.Defaults().AppendASCII("commands.jsonc"), "{\"commands\": [{\"id\": \"crescent.sample\", \"title\": \"Sample\", \"url\": \"https://example.com/\"}]}\n");
  Write(w.Config().AppendASCII("commands.jsonc"), "{\"commands\": [{\"id\": \"user.chain\", \"title\": \"Chain\", \"steps\": [\"user.here\"]}]}\n");
  Write(w.Config().AppendASCII("keybindings.toml"), "[all]\n\"Mod+F9\" = \"user.here\"\n");
  Write(w.Config().AppendASCII("menus.toml"), "[menu.work]\ntitle = \"Work\"\n[menu.work.here]\ncommand = \"user.here\"\n");
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  const auto warnings = [&service](const char* name) {
    const config::FileStatus* status = service.status(name);
    return status ? status->warnings.size() : size_t{99};
  };
  Check(warnings("keybindings.toml") == 1 && warnings("menus.toml") == 1 && warnings("commands.jsonc") == 1, "nothing here has that id: the key, the row and the chain say so");
  Write(w.Config().AppendASCII("local/commands.jsonc"),
        "{\"commands\": [{\"id\": \"user.here\", \"title\": \"Here\", \"url\": \"https://example.com/\"}, {\"id\": \"crescent.sample\", \"title\": \"Mine\", \"url\": \"https://example.com/\"}]}\n");
  ReadNow(service);
  Check(WaitUntil([&] { return warnings("keybindings.toml") == 0 && warnings("menus.toml") == 0 && warnings("commands.jsonc") == 0; }), "an entry of local/commands.jsonc is an entry for all three");
  Check(warnings("local/commands.jsonc") == 0, "and it may replace an entry that Crescent ships");
  Check(base::DeleteFile(w.Config().AppendASCII("local/commands.jsonc")), "delete it");
  ReadNow(service);
  Check(WaitUntil([&] { return warnings("keybindings.toml") == 1 && warnings("menus.toml") == 1 && warnings("commands.jsonc") == 1; }), "without the file they name nothing again");
}

// local/rules.toml has a status of its own too: a warning in it alone reaches config-status.json.
void ALocalRuleWarningIsWritten() {
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), "[appearance]\nmode = \"spectrum\"\n");
  Write(w.Defaults().AppendASCII("rules.toml"), "# no rules\n");
  Write(w.Config().AppendASCII("local/rules.toml"), "[rule.mine]\nsite = \"example.com\"\npeek = true\n");
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  Write(w.Config().AppendASCII("local/rules.toml"), "[rule.mine]\nsite = \"example.com\"\npeek = true\n[rule.other]\nsite = \"example.com\"\n");
  ReadNow(service);
  const auto status = [&service] { return StatusOf(service, "local/rules.toml"); };
  Check(WaitUntil([&] { return status() && status()->warnings.size() == 1; }), "a rule with no action is a warning of local/rules.toml");
  Check(WaitUntil([&] { return Read(w.StatusFile()).find("rule other") != std::string::npos; }), "and config-status.json has it");
}

// local/menus.toml behind a local/ that leads nowhere, and behind one that a look alone sees change.
void LocalMenusBehindALink() {
  NoLooks no_looks;
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), "[appearance]\nmode = \"spectrum\"\n");
  Write(w.Defaults().AppendASCII("menus.toml"), "# no menus\n");
  const base::FilePath volume = w.Root().AppendASCII("volume");
  const base::FilePath away = w.Root().AppendASCII("volume-away");
  base::CreateDirectory(w.Config());
  Check(LinkFolder(volume, w.Config().AppendASCII("local")), "local/ points at a volume that is not there");
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  Check(!StatusOf(service, "local/menus.toml") && recorder.Count("local/menus.toml") == 0, "local/menus.toml, never seen, does not say so");
  WaitUntil([] { return ConfigService::AllWatchersHeardForTesting(); }, base::Seconds(30));
  Settle(base::Milliseconds(1500));
  Write(volume.AppendASCII("menus.toml"), "[menu.home]\ntitle = \"Home\"\n");
  Check(WaitUntil([&] { return MenuLines(service) == "home=Home "; }), "the volume that appears is read: " + MenuLines(service));
  {
    // Nobody but the look at local/ says so.
    if (!WatchersSettled("LocalMenusBehindALink")) return;
    NoWatchers no_watchers;
    Write(volume.AppendASCII("menus.toml"), "[menu.home]\ntitle = \"House\"\n");
    Check(WaitUntil([&] { return MenuLines(service) == "home=House "; }, base::Seconds(10)), "an edit there is seen by the look: " + MenuLines(service));
  }
  Check(base::Move(volume, away), "the volume is renamed away");
  ReadNow(service);
  Check(WaitUntil([&] {
          const config::FileStatus* local = StatusOf(service, "local/menus.toml");
          return local && local->state == config::FileState::kUnreadable;
        }),
        "a local/menus.toml that was seen is unreadable, not missing");
  Check(MenuLines(service) == "home=House ", "and its menus stay: " + MenuLines(service));
}

// What this computer adds to the widgets: local/paths.toml names the place of a program, and local/layout.toml hides a shared widget and declares its own.
void WidgetsOfThisComputer() {
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), "[appearance]\nmode = \"spectrum\"\n");
  Write(w.Defaults().AppendASCII("layout.toml"), "# no widgets\n");
  const std::string prs = "[widget.prs]\nslot = \"sidebar.top\"\nexec = [\"scripts/open-prs\"]\n";
  const std::string disk = "[widget.disk]\nslot = \"sidebar.bottom\"\nexec = [\"{path:tools}/status\"]\n";
  Write(w.Config().AppendASCII("layout.toml"), prs + disk);
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  auto widget = [&service](const char* id) -> const config::WidgetEntry* {
    return service.layout_resolved() ? service.layout_resolved()->Find(id) : nullptr;
  };

  const base::CallbackListSubscription declared = DeclareWidgets(&service);
  const std::string prs_listed = "widget prs layout.toml scripts/open-prs: \n";
  const std::string disk_listed = "widget disk layout.toml {path:tools}/status: choose a folder for `tools` on this computer\n";
  Check(!StatusOf(service, "local/layout.toml") && recorder.Count("local/layout.toml") == 0, "without local/layout.toml nothing is said of it");
  Check(ListedFiles(w).find("local/layout.toml") == std::string::npos, "nor in config-status.json: " + ListedFiles(w));
  Check(widget("disk") && widget("disk")->inert, "a place this computer does not have: the widget waits");

  // local/paths.toml alone changes: the widgets are read again, both ways. A folder of this computer's kind.
  const std::string tools = TomlString(w.Root().AppendASCII("tools").AsUTF8Unsafe()) + "\n";
  Write(w.Config().AppendASCII("local/paths.toml"), "[paths]\ntools = " + tools);
  ReadNow(service);
  Check(WaitUntil([&] { return widget("disk") && !widget("disk")->inert; }), "a place of local/paths.toml is known to the widgets");
  Write(w.Config().AppendASCII("local/paths.toml"), "[paths]\n");
  ReadNow(service);
  Check(WaitUntil([&] { return widget("disk") && widget("disk")->inert; }), "and is gone with it");

  // Past the cap, the order of local/paths.toml says which names are in force. Moving one into the first 100 changes no value and no warning.
  std::string others;
  for (int i = 0; i < 100; ++i) others += "p" + std::to_string(i) + " = " + tools;  // config::kMaxPlaces of them
  Write(w.Config().AppendASCII("local/paths.toml"), "[paths]\n" + others + "tools = " + tools);
  ReadNow(service);
  Check(widget("disk") && widget("disk")->inert, "the 101st place is not in force");
  Write(w.Config().AppendASCII("local/paths.toml"), "[paths]\ntools = " + tools + others);
  ReadNow(service);
  Check(WaitUntil([&] { return widget("disk") && !widget("disk")->inert; }), "a place moved within the cap is known to the widgets");
  Write(w.Config().AppendASCII("local/paths.toml"), "[paths]\n" + others + "tools = " + tools);
  ReadNow(service);
  Check(WaitUntil([&] { return widget("disk") && widget("disk")->inert; }), "and one moved past it is not");

  // local/layout.toml appears: a hide of a shared widget, and a widget of this computer's own.
  const std::string hide = "[widget.prs]\nhidden = true\n";
  const std::string mine = "[widget.mine]\nslot = \"sidebar.top\"\nexec = [\"scripts/mine\"]\n";
  const std::string mine_listed = "widget mine local/layout.toml scripts/mine: \n";
  Write(w.Config().AppendASCII("local/layout.toml"), hide + mine);
  ReadNow(service);
  Check(WaitUntil([&] { return WidgetIds(service) == "disk mine "; }), "local/layout.toml is laid over the shared file: " + WidgetIds(service));
  Check(widget("disk") && widget("disk")->file == "layout.toml" && widget("mine") && widget("mine")->file == "local/layout.toml", "each widget says which file declared it");
  Check(WaitUntil([&] { return ListedPrograms(w) == disk_listed + mine_listed; }), "a hidden one is listed no more:\n" + ListedPrograms(w));
  const config::FileStatus* local = StatusOf(service, "local/layout.toml");
  Check(local && local->state == config::FileState::kOk && local->warnings.empty() && recorder.Count("local/layout.toml") == 1, "local/layout.toml has its own status");
  Check(ListedFiles(w).find("layout.toml local/layout.toml ") != std::string::npos, "listed after its shared file: " + ListedFiles(w));
  std::string told;
  for (const config::FileStatus& status : service.statuses()) told += status.name + " ";
  Check(told.find("layout.toml local/layout.toml ") != std::string::npos, "and after it in statuses(): " + told);

  // What is wrong with it is said as its own, and another program in it is listed although no status changes.
  const std::string bad = "[widget.bad]\nslot = \"top\"\n";
  const std::string warning = "widget.bad: slot must be \"sidebar.top\" or \"sidebar.bottom\"";
  Write(w.Config().AppendASCII("local/layout.toml"), hide + mine + bad);
  ReadNow(service);
  Check(WaitUntil([&] { return service.status_line().text == "local/layout.toml: " + warning; }), "its warning is its own: " + service.status_line().text);
  Check(StatusOf(service, "layout.toml") && StatusOf(service, "layout.toml")->warnings.empty(), "and not the shared file's");
  Write(w.Config().AppendASCII("local/layout.toml"), hide + "[widget.mine]\nslot = \"sidebar.top\"\nexec = [\"scripts/other\"]\n" + bad);
  ReadNow(service);
  const std::string other_listed = "widget mine local/layout.toml scripts/other: \n";
  Check(WaitUntil([&] { return ListedPrograms(w) == disk_listed + other_listed; }), "a changed local program is listed:\n" + ListedPrograms(w));

  // Two widgets of one `order` come in the file's order, so swapping them in local/layout.toml is a change of that file too.
  const auto own = [](const std::string& id) { return "[widget." + id + "]\nslot = \"sidebar.top\"\nexec = [\"scripts/a\"]\n"; };
  auto beta_first = [&service] {
    const config::Value* merged = service.merged("local/layout.toml");
    const std::string text = merged ? Dump(*merged) : std::string();
    return text.find("beta") < text.find("alpha");
  };
  Write(w.Config().AppendASCII("local/layout.toml"), own("alpha") + own("beta"));
  ReadNow(service);
  Check(WaitUntil([&] { return WidgetIds(service) == "prs disk alpha beta "; }), "two widgets of this computer: " + WidgetIds(service));
  Check(!beta_first(), "in the file's order");
  const int told_before = recorder.Count("local/layout.toml");
  Write(w.Config().AppendASCII("local/layout.toml"), own("beta") + own("alpha"));
  ReadNow(service);
  Check(WaitUntil([&] { return WidgetIds(service) == "prs disk beta alpha "; }), "swapped: " + WidgetIds(service));
  Check(beta_first() && recorder.Count("local/layout.toml") == told_before + 1, "and the observers are told of local/layout.toml in its new order");
  Write(w.Config().AppendASCII("local/layout.toml"), hide + mine + bad);
  ReadNow(service);
  Check(WaitUntil([&] { return WidgetIds(service) == "disk mine "; }), "back to the hide and the widget: " + WidgetIds(service));

  // A broken local file keeps its own last good values.
  Write(w.Config().AppendASCII("local/layout.toml"), "[widget.mine\n");
  ReadNow(service);
  Check(WaitUntil([&] { return StatusOf(service, "local/layout.toml") && StatusOf(service, "local/layout.toml")->state == config::FileState::kError; }),
        "a broken local/layout.toml is an error");
  Check(WidgetIds(service) == "disk mine ", "and its last good widgets and hide stay: " + WidgetIds(service));

  // Gone: the shared widgets are as the shared file says, and nothing is said of the local one.
  Check(base::DeleteFile(w.Config().AppendASCII("local/layout.toml")), "delete local/layout.toml");
  ReadNow(service);
  Check(WaitUntil([&] { return WidgetIds(service) == "prs disk "; }), "the shared file's widgets are back: " + WidgetIds(service));
  Check(!StatusOf(service, "local/layout.toml"), "and local/layout.toml has no status");
  Check(ListedFiles(w).find("local/layout.toml") == std::string::npos, "nor a line in config-status.json: " + ListedFiles(w));
  Check(WaitUntil([&] { return ListedPrograms(w) == prs_listed + disk_listed; }), "and the list is the shared file's:\n" + ListedPrograms(w));
}

// A local/ that leads nowhere from the start (a volume not mounted) is said once, by local/paths.toml. local/layout.toml keeps a status and its last good widgets
// only once it has been seen.
void LocalLayoutBehindAMissingFolder() {
  NoLooks no_looks;  // the volume that appears is found by the look at local/, not by macOS's looks
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), "[appearance]\nmode = \"spectrum\"\n");
  Write(w.Defaults().AppendASCII("layout.toml"), "# no widgets\n");
  const base::FilePath volume = w.Root().AppendASCII("volume");
  const base::FilePath away = w.Root().AppendASCII("volume-away");
  base::CreateDirectory(w.Config());
  Check(LinkFolder(volume, w.Config().AppendASCII("local")), "local/ points at a volume that is not there");
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  const config::FileStatus* paths = StatusOf(service, "local/paths.toml");
  Check(paths && paths->state == config::FileState::kUnreadable, "local/paths.toml says the folder cannot be read");
  Check(!StatusOf(service, "local/layout.toml") && recorder.Count("local/layout.toml") == 0, "and local/layout.toml, never seen, does not say it again");
  Check(ListedFiles(w).find("local/layout.toml") == std::string::npos, "nor in config-status.json: " + ListedFiles(w));

  // The volume comes with a layout of its own, and goes: what was seen keeps its status and its widgets. Nothing under the config folder changes when it comes,
  // so no watcher says so. The other watchers are heard from first, and the look that follows their start is past.
  WaitUntil([] { return ConfigService::AllWatchersHeardForTesting(); }, base::Seconds(30));
  Settle(base::Milliseconds(1500));
  Write(volume.AppendASCII("layout.toml"), "[widget.mine]\nslot = \"sidebar.top\"\nexec = [\"scripts/mine\"]\n");
  Check(WaitUntil([&] { return WidgetIds(service) == "mine "; }), "the volume that appears is read: " + WidgetIds(service));
  Check(base::Move(volume, away), "the volume is renamed away");
  ReadNow(service);
  auto unreadable = [&service] {
    const config::FileStatus* local = StatusOf(service, "local/layout.toml");
    return local && local->state == config::FileState::kUnreadable;
  };
  Check(WaitUntil(unreadable), "a local/layout.toml that was seen is unreadable, not missing");
  Check(WidgetIds(service) == "mine ", "and its widgets stay: " + WidgetIds(service));
  Check(service.status_line().text == "local/layout.toml: the folder it is in cannot be reached", "and says the folder cannot be reached: " + service.status_line().text);
}

// A local/ that links to itself leads nowhere too, and the lookup of a file in it fails in another way than for one that leads to nothing.
void LoopingLocalFolder() {
#if BUILDFLAG(IS_POSIX)
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), "[appearance]\nmode = \"spectrum\"\n");
  Write(w.Defaults().AppendASCII("layout.toml"), "# no widgets\n");
  base::CreateDirectory(w.Config());
  const base::FilePath local = w.Config().AppendASCII("local");
  Check(base::CreateSymbolicLink(local, local), "local/ links to itself");
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  const config::FileStatus* paths = StatusOf(service, "local/paths.toml");
  Check(paths && paths->state == config::FileState::kUnreadable, "local/paths.toml says the looping folder cannot be read");
  Check(!StatusOf(service, "local/layout.toml") && recorder.Count("local/layout.toml") == 0, "a local/ that loops is said by local/paths.toml alone");
  Check(!StatusOf(service, "local/menus.toml") && recorder.Count("local/menus.toml") == 0, "local/menus.toml does not say it again");
#endif
}

// A local/ that is a link: the folder it leads to is watched. Nothing here asks for a read, and local/ is not looked at: only a watcher can see an edit.
void LinkedLocalFolderIsWatched() {
#if !BUILDFLAG(IS_WIN)  // there is no such watch on Windows
  NoLooks no_looks;
  NoLocalLook no_local_look;
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), "[appearance]\nmode = \"spectrum\"\n");
  Write(w.Defaults().AppendASCII("layout.toml"), "# no widgets\n");
  const auto widget = [](const std::string& id) { return "[widget." + id + "]\nslot = \"sidebar.top\"\nexec = [\"scripts/a\"]\n"; };
  // As most editors save: a new file renamed over the old one, which the watch of the folder alone sees on every system.
  const auto save = [](const base::FilePath& file, const std::string& text) {
    const base::FilePath next = file.AddExtensionASCII("new");
    return Write(next, text) && base::ReplaceFile(next, file, nullptr);
  };
  const base::FilePath first = w.Root().AppendASCII("first");
  const base::FilePath second = w.Root().AppendASCII("second");
  Write(first.AppendASCII("layout.toml"), widget("one"));
  Write(second.AppendASCII("layout.toml"), widget("three"));
  base::CreateDirectory(w.Config());
  const base::FilePath local = w.Config().AppendASCII("local");
  Check(LinkFolder(first, local), "local/ is a link");
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  Check(WidgetIds(service) == "one ", "read through the link: " + WidgetIds(service));
  if (!WatchersSettled("LinkedLocalFolderIsWatched")) return;
  Check(save(first.AppendASCII("layout.toml"), widget("two")), "save");
  Check(WaitUntil([&] { return WidgetIds(service) == "two "; }), "an edit saved behind a linked local/ is seen by a watcher: " + WidgetIds(service));

  // The link is pointed somewhere else: the config folder's own watcher sees that, and the new folder is watched in the old one's place.
  Check(base::DeleteFile(local) && LinkFolder(second, local), "local/ points somewhere else");
  Check(WaitUntil([&] { return WidgetIds(service) == "three "; }), "the new folder is read: " + WidgetIds(service));
  if (!WatchersSettled("LinkedLocalFolderIsWatched")) return;
  Check(save(second.AppendASCII("layout.toml"), widget("four")), "save");
  Check(WaitUntil([&] { return WidgetIds(service) == "four "; }), "and it is watched: " + WidgetIds(service));
#endif
}

// A local/ that is a link is looked at every few seconds, so a change of where it leads is seen with no event from any watcher.
void LinkedLocalFolderIsLookedAt() {
  NoLooks no_looks;  // macOS's looks would see the same changes
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), "[appearance]\nmode = \"spectrum\"\n");
  Write(w.Defaults().AppendASCII("layout.toml"), "# no widgets\n");
  const auto widget = [](const std::string& id) { return "[widget." + id + "]\nslot = \"sidebar.top\"\nexec = [\"scripts/a\"]\n"; };
  const base::FilePath first = w.Root().AppendASCII("release-a");
  const base::FilePath second = w.Root().AppendASCII("release-b");
  const base::FilePath third = w.Root().AppendASCII("release-c");
  const base::FilePath empty = w.Root().AppendASCII("empty");
  const base::FilePath other_empty = w.Root().AppendASCII("other-empty");
  Write(first.AppendASCII("layout.toml"), widget("one"));
  Write(second.AppendASCII("layout.toml"), widget("two"));
  Write(third.AppendASCII("layout.toml"), widget("three"));
  base::CreateDirectory(empty);
  base::CreateDirectory(other_empty);
  base::CreateDirectory(w.Config());
  const base::FilePath current = w.Root().AppendASCII("current");
  const base::FilePath local = w.Config().AppendASCII("local");
  Check(LinkFolder(first, current) && LinkFolder(current, local), "local/ leads to a release through a second link");
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  Check(WidgetIds(service) == "one ", "read through both links: " + WidgetIds(service));
  // Heard from before they are held back: a watcher that never was is looked for in another way (macOS), which would see the changes too.
  if (!WatchersSettled("LinkedLocalFolderIsLookedAt")) return;
  NoWatchers no_watchers;
  const base::TimeDelta soon = base::Seconds(10);

  Check(base::DeleteFile(current) && LinkFolder(second, current), "the second link is pointed elsewhere");
  Check(WaitUntil([&] { return WidgetIds(service) == "two "; }, soon), "a link further along pointed elsewhere is seen: " + WidgetIds(service));
  Settle(base::Milliseconds(1500));  // past the second look that follows the new watch
  Write(second.AppendASCII("layout.toml"), widget("again"));
  Check(WaitUntil([&] { return WidgetIds(service) == "again "; }, soon), "and an edit of layout.toml there: " + WidgetIds(service));
  Write(second.AppendASCII("paths.toml"), "[paths]\ntools = " + TomlString(w.Root().AppendASCII("tools").AsUTF8Unsafe()) + "\n");
  auto placed = [&service] {
    const config::Value* paths = service.merged("local/paths.toml");
    return paths && paths->GetString({"paths", "tools"}).has_value();
  };
  Check(WaitUntil(placed, soon), "and an edit of paths.toml there");

  Check(base::DeleteFile(local) && LinkFolder(third, local), "local/ is replaced by another link");
  Check(WaitUntil([&] { return WidgetIds(service) == "three "; }, soon), "a replaced link is seen: " + WidgetIds(service));

  // Nothing to read on either side: the watch still moves to where local/ leads.
  Check(base::DeleteFile(local) && LinkFolder(empty, local), "local/ leads to an empty folder");
  Check(WaitUntil([&] { return WidgetIds(service).empty(); }, soon), "the widgets go: " + WidgetIds(service));
  Settle(base::Milliseconds(1500));
  const int watches = ConfigService::LocalWatchesForTesting();
  Check(base::DeleteFile(local) && LinkFolder(other_empty, local), "local/ leads to another empty folder");
#if BUILDFLAG(IS_WIN)
  Settle(base::Seconds(4));
  Check(ConfigService::LocalWatchesForTesting() == 0 && watches == 0, "a linked local/ is not watched on Windows");
#else
  Check(WaitUntil([&] { return ConfigService::LocalWatchesForTesting() > watches; }, soon), "one empty folder for another is watched in its place");
#endif

  // A plain folder where the link was: the looking stops.
  Check(base::DeleteFile(local) && base::CreateDirectory(local), "local/ becomes a plain folder");
  Settle(base::Seconds(4));  // past a look, its read and the second look that may follow
  const int reloads = ConfigService::ReloadsForTesting();
  Settle(base::Seconds(5));
  Check(ConfigService::ReloadsForTesting() == reloads, "a local/ that is a plain folder is not looked at");
}

// The watch of a linked local/ is of the folder it leads to and nothing under it (it may lead anywhere).
void LinkedLocalFolderWatchIsNarrow() {
#if !BUILDFLAG(IS_WIN)
  NoLooks no_looks;
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), "[appearance]\nmode = \"spectrum\"\n");
  const base::FilePath above = w.Config().DirName();
  const base::FilePath deep = above.AppendASCII("other-app").AppendASCII("cache");
  Write(deep.AppendASCII("first"), "x");
  base::CreateDirectory(w.Config());
  Check(LinkFolder(above, w.Config().AppendASCII("local")), "local/ leads to the folder above the config folder");
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  if (!WatchersSettled("LinkedLocalFolderWatchIsNarrow")) return;
  const int events = ConfigService::LocalWatchEventsForTesting();
  const int reloads = ConfigService::ReloadsForTesting();
  for (int i = 0; i < 20; ++i) {
    Write(deep.AppendASCII("busy"), std::string(i + 1, 'x'));
    Write(deep.AppendASCII("new-" + base::NumberToString(i)), "x");
    Settle(base::Milliseconds(100));
  }
  Settle(base::Seconds(3));
  Check(ConfigService::LocalWatchEventsForTesting() == events, "what is deep under that folder does not wake its watcher");
  Check(ConfigService::ReloadsForTesting() == reloads, "and a busy folder under it sets off no read");
  Write(above.AppendASCII("a-file"), "x");
  Check(WaitUntil([&] { return ConfigService::LocalWatchEventsForTesting() > events; }), "what is directly in it does");

  Settle(base::Milliseconds(1500));
  const int watches = ConfigService::LocalWatchesForTesting();
  service.SimulateLocalWatcherErrorForTesting();
  Settle(base::Seconds(3));
  Check(ConfigService::LocalWatchesForTesting() == watches, "a watch that failed is not made again before the retry");
  Check(WaitUntil([&] { return ConfigService::LocalWatchesForTesting() > watches; }), "and is made again then");
#endif
}

// A watch of a linked local/ that cannot be set up is tried again 5 seconds later, whatever is read in between, and the retry reads nothing.
void LinkedLocalFolderWatchRetried() {
#if !BUILDFLAG(IS_WIN)
  NoLooks no_looks;
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), "[appearance]\nmode = \"spectrum\"\n");
  const base::FilePath first = w.Root().AppendASCII("first");
  const base::FilePath second = w.Root().AppendASCII("second");
  base::CreateDirectory(first);
  base::CreateDirectory(second);
  base::CreateDirectory(w.Config());
  const base::FilePath local = w.Config().AppendASCII("local");
  Check(LinkFolder(first, local), "local/ is a link");
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  if (!WatchersSettled("LinkedLocalFolderWatchRetried")) return;
  // Only the look at local/ sees it pointed elsewhere, and only the retry's timer can ask for the watch again without a read.
  NoWatchers no_watchers;
  ConfigService::FailLocalWatchForTesting(true);
  const int tries = ConfigService::LocalWatchTriesForTesting();
  const int armed = ConfigService::LocalWatchRetriesForTesting();
  const int watches = ConfigService::LocalWatchesForTesting();
  Check(base::DeleteFile(local) && LinkFolder(second, local), "local/ points somewhere else");
  // The worker says the retry is armed, so that the switch is not turned off before it has been read.
  Check(WaitUntil([&] { return ConfigService::LocalWatchRetriesForTesting() > armed; }), "the new folder's watch could not be set up, and a retry is armed");
  const base::TimeTicks failed = base::TimeTicks::Now();
  ConfigService::FailLocalWatchForTesting(false);
  ReadNow(service);
  Check(ConfigService::LocalWatchTriesForTesting() == tries + 1, "a watch that could not be set up is not asked for again by the next read");
  const int reloads = ConfigService::ReloadsForTesting();
  Check(WaitUntil([&] { return ConfigService::LocalWatchesForTesting() > watches; }), "and is set up by the retry");
  Check(base::TimeTicks::Now() - failed >= base::Seconds(4), "5 seconds after it failed");
  Check(ConfigService::ReloadsForTesting() == reloads, "and the retry reads nothing");
  // The second after a new watch is where the look at everything used to come (kStartupRecheck): there is none for this one.
  Settle(base::Milliseconds(1500));
  Check(ConfigService::ReloadsForTesting() == reloads, "and nothing is read in the second after it either");
#endif
}

// One look at a linked local/, as the timer makes it, now; false when it did not run.
bool LookNow(ConfigService& service) {
  bool done = false;
  const int looks = ConfigService::LocalLooksForTesting();
  service.LookAtLocalForTesting(base::BindLambdaForTesting([&] { done = true; }));
  return WaitUntil([&] { return done; }) && ConfigService::LocalLooksForTesting() == looks + 1;
}

std::string LayoutText(const std::string& id) { return "[widget." + id + "]\nslot = \"sidebar.top\"\nexec = [\"scripts/a\"]\n"; }

// A file saved in place with the same size, and its write time put back: nothing a file system keeps of it is different. Where the system gives times to the
// nanosecond they are put back to the nanosecond (base::Time stops at the microsecond, which would leave a difference a fingerprint can see).
bool SaveInPlace(const base::FilePath& file, const std::string& text) {
#if BUILDFLAG(IS_POSIX)
  struct stat before;
  if (::stat(file.value().c_str(), &before) != 0) return false;
  if (!Write(file, text)) return false;
#if BUILDFLAG(IS_MAC)
  const std::array<struct timespec, 2> times = {before.st_atimespec, before.st_mtimespec};
#else
  const std::array<struct timespec, 2> times = {before.st_atim, before.st_mtim};
#endif
  return ::utimensat(AT_FDCWD, file.value().c_str(), times.data(), 0) == 0;
#else
  base::File::Info before;
  if (!base::GetFileInfo(file, &before)) return false;
  return Write(file, text) && base::TouchFile(file, before.last_accessed, before.last_modified);
#endif
}

// A file in a linked local/ that is itself a link: the look follows both to the file that is read, and compares what is read. No watcher is heard from and the
// look's timer is held back, so only the look the test makes can see an edit.
void LinkedFileInALinkedLocalFolder() {
  NoChangeTimes no_change_times;
  NoLooks no_looks;
  World w;
  Write(w.Defaults().AppendASCII("settings.toml"), "[appearance]\nmode = \"spectrum\"\n");
  Write(w.Defaults().AppendASCII("layout.toml"), "# no widgets\n");
  const base::FilePath release = w.Root().AppendASCII("release");
  const base::FilePath kept = w.Root().AppendASCII("dotfiles").AppendASCII("layout.toml");
  Write(kept, LayoutText("one"));
  base::CreateDirectory(release);
  base::CreateDirectory(w.Config());
  const LinkResult linked = LinkFile(kept, release.AppendASCII("layout.toml"));
  if (linked == LinkResult::kNoPrivilege) {
    printf("note: no right to make a link to a file here; LinkedFileInALinkedLocalFolder skipped\n");
    return;
  }
  Check(linked == LinkResult::kMade, "a link to a file is made");
  Check(LinkFolder(release, w.Config().AppendASCII("local")), "local/ is a link, and so is the layout.toml in it");
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  Check(WidgetIds(service) == "one ", "a linked file behind a linked local/ is read: " + WidgetIds(service));
  if (!WatchersSettled("LinkedFileInALinkedLocalFolder")) return;
  NoWatchers no_watchers;
  NoLocalLook no_local_look;
  const int looks = ConfigService::LocalLookReloadsForTesting();
  Check(SaveInPlace(kept, LayoutText("two")), "the file it leads to is saved in place");
  Check(LookNow(service), "a look is made");
  Check(WaitUntil([&] { return WidgetIds(service) == "two "; }, base::Seconds(10)), "an edit of the file it leads to is seen by the look: " + WidgetIds(service));
  Check(ConfigService::LocalLookReloadsForTesting() > looks, "and it was the look at local/ that asked for the read, not a retry");
}

// A linked local/ with a layout.toml and a paths.toml in it, read. Nothing but the looks a test makes can see what follows: no watcher is heard from (they are heard
// first, so that no look is made for one that never was), macOS's looks and the timer of the look at local/ are held back.
struct LinkedLocal {
  NoChangeTimes no_change_times;
  NoLooks no_looks;
  World w;
  base::FilePath release;
  base::FilePath layout;
  base::FilePath paths;
  std::unique_ptr<ConfigService> service;
  Recorder recorder;
  std::optional<NoWatchers> no_watchers;
  std::optional<NoLocalLook> no_local_look;
  bool ready = false;

  std::string Paths(const std::string& name) { return "[paths]\ntools = " + TomlString(w.Root().AppendASCII(name).AsUTF8Unsafe()) + "\n"; }

  LinkedLocal(const char* test, base::TimeDelta debounce) {
    Write(w.Defaults().AppendASCII("settings.toml"), "[appearance]\nmode = \"spectrum\"\n");
    Write(w.Defaults().AppendASCII("layout.toml"), "# no widgets\n");
    Write(w.Defaults().AppendASCII("menus.toml"), "# no menus\n");
    release = w.Root().AppendASCII("release");
    layout = release.AppendASCII("layout.toml");
    paths = release.AppendASCII("paths.toml");
    Write(layout, LayoutText("one"));
    Write(paths, Paths("tools-a"));
    base::CreateDirectory(w.Config());
    Check(LinkFolder(release, w.Config().AppendASCII("local")), "local/ is a link");
    ConfigServiceOptions options = w.Options();
    options.debounce = debounce;
    service = std::make_unique<ConfigService>(options);
    Start(service.get(), &recorder);
    Check(WidgetIds(*service) == "one ", "read: " + WidgetIds(*service));
    ready = WatchersSettled(test);
    no_watchers.emplace();
    no_local_look.emplace();
  }
  explicit LinkedLocal(const char* test) : LinkedLocal(test, base::Milliseconds(300)) {}
  std::string Tools() const {
    const config::Value* value = service->merged("local/paths.toml");
    return value ? value->GetString({"paths", "tools"}).value_or("") : std::string();
  }
  std::string ToolsOf(const std::string& name) const { return w.Root().AppendASCII(name).AsUTF8Unsafe(); }
  // Whether local/layout.toml's status is in this state, as the service has told this thread.
  bool LayoutIs(config::FileState state) const {
    const config::FileStatus* status = service->status("local/layout.toml");
    return status && status->state == state;
  }
  // Looks, one after the other, that ask for no read: waits for a quiet service first (the reload the last change asked for has been made).
  bool QuietLooks(int count) {
    const int asked = ConfigService::LocalLookReloadsForTesting();
    bool all = true;
    for (int i = 0; i < count; ++i) all = LookNow(*service) && all;
    return all && ConfigService::LocalLookReloadsForTesting() == asked;
  }
};

// A file saved in place with the same size and write time is seen by the next look, which reads and compares: the layout and the paths.
void LookSeesASameSizeEdit() {
  LinkedLocal c("LookSeesASameSizeEdit");
  if (!c.ready) return;
  Check(SaveInPlace(c.layout, LayoutText("two")), "the layout is saved in place, same size and write time");
  Check(LookNow(*c.service), "a look is made");
  Check(WaitUntil([&] { return WidgetIds(*c.service) == "two "; }), "an edit that left the size and write time as they were is seen: " + WidgetIds(*c.service));
  Check(SaveInPlace(c.paths, c.Paths("tools-b")), "then the paths alone are saved in place");
  Check(LookNow(*c.service), "a look is made");
  Check(WaitUntil([&] { return c.Tools() == c.w.Root().AppendASCII("tools-b").AsUTF8Unsafe(); }), "and so is the other file: " + c.Tools());
}

// A read that fails changes nothing and asks for nothing; the next look that can read sees the edit.
void LookWithAFailedRead() {
  LinkedLocal c("LookWithAFailedRead");
  if (!c.ready) return;
  Check(SaveInPlace(c.layout, LayoutText("two")), "the layout is saved in place");
  ConfigService::FailLocalReadsForTesting(true);
  const int asked = ConfigService::LocalLookReloadsForTesting();
  const int reloads = ConfigService::ReloadsForTesting();
  Check(LookNow(*c.service) && LookNow(*c.service), "two looks are made");
  Check(ConfigService::LocalLookReloadsForTesting() == asked && ConfigService::ReloadsForTesting() == reloads && WidgetIds(*c.service) == "one ",
        "a look that cannot read changes nothing and asks for no read");
  ConfigService::FailLocalReadsForTesting(false);
  Check(LookNow(*c.service), "a look is made once the file can be read");
  Check(WaitUntil([&] { return WidgetIds(*c.service) == "two "; }), "the next look that can read sees the edit: " + WidgetIds(*c.service));
  ConfigService::FailLocalReadsForTesting(false);
}

// A reload that comes while the file cannot be read (another file changed) keeps what it had, and the edit is still seen once the file can be read.
void ReloadWhileAReadFails() {
  LinkedLocal c("ReloadWhileAReadFails");
  if (!c.ready) return;
  ConfigService::FailLocalReadsForTesting(true);
  Check(SaveInPlace(c.layout, LayoutText("two")), "the layout is saved in place");
  Write(c.w.Config().AppendASCII("commands.jsonc"), "{ \"commands\": [] }");
  ReadNow(*c.service);  // commands.jsonc is new: the widgets are read again, and the layout cannot be read
  Check(WidgetIds(*c.service) == "one ", "a reload that cannot read the file keeps its widgets: " + WidgetIds(*c.service));
  ConfigService::FailLocalReadsForTesting(false);
  Check(LookNow(*c.service), "a look is made once the file can be read");
  Check(WaitUntil([&] { return WidgetIds(*c.service) == "two "; }), "the edit is seen after a reload that could not read it: " + WidgetIds(*c.service));
  ConfigService::FailLocalReadsForTesting(false);
}

// Looks at files that hold what was read ask for nothing, however many are made.
void LooksWithNothingNew() {
  LinkedLocal c("LooksWithNothingNew");
  if (!c.ready) return;
  const int asked = ConfigService::LocalLookReloadsForTesting();
  const int reloads = ConfigService::ReloadsForTesting();
  bool all = true;
  for (int i = 0; i < 6; ++i) all = LookNow(*c.service) && all;
  Check(all, "six looks are made");
  Check(ConfigService::LocalLookReloadsForTesting() == asked && ConfigService::ReloadsForTesting() == reloads, "and none of them asks for a read");
}

// A file that is gone behind the link is a change.
void LookSeesAFileGone() {
  LinkedLocal c("LookSeesAFileGone");
  if (!c.ready) return;
  Check(base::DeleteFile(c.layout), "the layout is deleted behind the link");
  Check(LookNow(*c.service), "a look is made");
  Check(WaitUntil([&] { return WidgetIds(*c.service).empty(); }), "a file that is gone takes its widgets with it: " + WidgetIds(*c.service));
}

// Looks that come while a read is already waiting in the debounce are not skipped: the file that changed since the last look is seen, and the read that follows
// reads it.
void LooksWhileAReadWaits() {
  LinkedLocal c("LooksWhileAReadWaits", base::Milliseconds(1500));
  if (!c.ready) return;
  Check(SaveInPlace(c.layout, LayoutText("two")), "the layout is saved in place");
  Check(LookNow(*c.service), "a look is made, and asks for a read that waits");
  Check(SaveInPlace(c.paths, c.Paths("tools-b")), "then the paths are saved in place");
  Check(LookNow(*c.service), "a look is made while that read waits");
  Check(SaveInPlace(c.layout, LayoutText("tri")), "then the layout is saved in place again");
  Check(LookNow(*c.service), "and one more look");
  Check(WaitUntil([&] { return c.Tools() == c.ToolsOf("tools-b"); }), "an edit made while a read waited is seen by the read that follows: " + c.Tools());
  Check(WaitUntil([&] { return WidgetIds(*c.service) == "tri "; }), "and so is the last text of the other file: " + WidgetIds(*c.service));
  Check(c.QuietLooks(3), "looks after that ask for nothing");
}

// A look keeps no text: a file the look found different, and then cannot be read for now, is not published as the look saw it. The load that follows keeps the last good
// widgets, and the next look that can read finds the difference again and asks for the read.
void ALockAfterTheLook() {
  LinkedLocal c("ALockAfterTheLook", base::Milliseconds(1500));
  if (!c.ready) return;
  Check(SaveInPlace(c.layout, LayoutText("two")), "the layout is saved in place");
  Check(LookNow(*c.service), "a look is made, and reads the new text");
  ConfigService::FailLocalReadsForTesting(true);  // from here the file cannot be read by anything
  Check(SaveInPlace(c.layout, LayoutText("tri")), "the layout is saved in place again");
  const int reloads = ConfigService::ReloadsForTesting();
  Check(LookNow(*c.service), "a look is made that cannot read it");
  Check(WaitUntil([&] { return ConfigService::ReloadsForTesting() > reloads; }), "the read the first look asked for is made");
  ReadNow(*c.service);
  Check(WidgetIds(*c.service) == "one ", "what the first look read is not published, and the last good widgets stay: " + WidgetIds(*c.service));
  ConfigService::FailLocalReadsForTesting(false);
  Check(LookNow(*c.service), "a look is made once the file can be read");
  Check(WaitUntil([&] { return WidgetIds(*c.service) == "tri "; }), "and finds the difference again: " + WidgetIds(*c.service));
  Check(c.QuietLooks(3), "and the looks that follow ask for nothing");
}

// A file a look flagged stays flagged while no read has answered: a load that comes later, when the file can be read again, reads it whatever its fingerprint says.
void AFlagStaysUntilAReadAnswers() {
  LinkedLocal c("AFlagStaysUntilAReadAnswers", base::Milliseconds(300));
  if (!c.ready) return;
  Check(SaveInPlace(c.layout, LayoutText("two")), "the layout is saved in place");
  ConfigService::FailLocalReadsForTesting(true);
  const int reloads = ConfigService::ReloadsForTesting();
  Check(LookNow(*c.service), "a look is made while the file cannot be read, so it finds nothing");
  Check(ConfigService::ReloadsForTesting() == reloads, "and asks for no read");
  ConfigService::FailLocalReadsForTesting(false);
  Check(LookNow(*c.service), "a look is made once it can be read");
  ConfigService::FailLocalReadsForTesting(true);
  Check(WaitUntil([&] { return ConfigService::ReloadsForTesting() > reloads; }), "the read it asked for is made, and the file cannot be read for it");
  ReadNow(*c.service);
  Check(WidgetIds(*c.service) == "one ", "the last good widgets stay: " + WidgetIds(*c.service));
  ConfigService::FailLocalReadsForTesting(false);
  ReadNow(*c.service);  // the file's fingerprint is what it was when the failed read was made
  Check(WidgetIds(*c.service) == "two ", "a flag stays until a read answers it: " + WidgetIds(*c.service));
}

// A load that is asked for while a read waits, for a reason of its own, reads the files as they are then, not as a look saw them.
void AReloadAfterALookReadsAnew() {
  LinkedLocal c("AReloadAfterALookReadsAnew", base::Milliseconds(1500));
  if (!c.ready) return;
  Check(SaveInPlace(c.layout, LayoutText("two")), "the layout is saved in place");
  Check(LookNow(*c.service), "a look is made, and reads the new text");
  const base::FilePath local = c.w.Config().AppendASCII("local");
  Check(base::DeleteFile(local) && base::CreateDirectory(local), "local/ is replaced by a folder");
  Check(Write(local.AppendASCII("layout.toml"), LayoutText("tri")), "with another layout in it");
  ReadNow(*c.service);  // a read that has nothing to do with the look asks for
  Check(WidgetIds(*c.service) == "tri ", "the files are read as they are: " + WidgetIds(*c.service));
}

// A lookup of local/ itself that fails says nothing either: the folder it led to is not forgotten, and the next look that can look finds nothing different.
void AFolderLookupThatFails() {
  LinkedLocal c("AFolderLookupThatFails");
  if (!c.ready) return;
  ConfigService::FailLocalLookupsForTesting(true);
  ReadNow(*c.service);  // a read while local/ cannot be looked at
  ConfigService::FailLocalLookupsForTesting(false);
  Check(c.QuietLooks(3), "local/ is the folder it was, and looks that can look again ask for nothing");
}

// A lookup that fails says nothing of the file: no read is asked for, and the next look that can look sees the edit.
void ALookupThatFails() {
  LinkedLocal c("ALookupThatFails");
  if (!c.ready) return;
  Check(SaveInPlace(c.layout, LayoutText("two")), "the layout is saved in place");
  ConfigService::FailLocalLookupsForTesting(true);
  const int asked = ConfigService::LocalLookReloadsForTesting();
  const int reloads = ConfigService::ReloadsForTesting();
  Check(LookNow(*c.service) && LookNow(*c.service), "two looks are made");
  Check(ConfigService::LocalLookReloadsForTesting() == asked && ConfigService::ReloadsForTesting() == reloads && WidgetIds(*c.service) == "one ",
        "a look whose lookup fails changes nothing and asks for no read");
  ConfigService::FailLocalLookupsForTesting(false);
  Check(LookNow(*c.service), "a look is made once the lookup works");
  Check(WaitUntil([&] { return WidgetIds(*c.service) == "two "; }), "the next look that can look sees the edit: " + WidgetIds(*c.service));
  ConfigService::FailLocalLookupsForTesting(false);
}

// A look made while a read is already waiting flags what changed for that read: the read alone, with no look after it, publishes the edit. A file's fingerprint
// shows nothing of a same-size edit made in place, so only the look can make the read take the file.
void ALookWhileAReadWaits() {
  LinkedLocal c("ALookWhileAReadWaits", base::Milliseconds(1500));
  if (!c.ready) return;
  Check(SaveInPlace(c.paths, c.Paths("tools-b")), "the paths are saved in place");
  Check(LookNow(*c.service), "a look is made, and asks for a read that waits");
  Check(SaveInPlace(c.layout, LayoutText("two")), "then the layout is saved in place");
  Check(LookNow(*c.service), "and a look is made while that read waits");
  Check(WaitUntil([&] { return c.Tools() == c.ToolsOf("tools-b") && WidgetIds(*c.service) == "two "; }),
        "a look made while a read waits flags the edit for that read: " + c.Tools() + " " + WidgetIds(*c.service));
}

// A file that changes at every look cannot hide the change of the other file, which comes once.
void ABusyFileHidesNothing() {
  LinkedLocal c("ABusyFileHidesNothing", base::Milliseconds(1500));
  if (!c.ready) return;
  const std::vector<std::string> names = {"tools-b", "tools-c", "tools-b", "tools-c", "tools-b"};
  bool made = true;
  for (size_t i = 0; i < names.size(); ++i) {
    made = SaveInPlace(c.paths, c.Paths(names[i])) && made;
    if (i == 1) made = SaveInPlace(c.layout, LayoutText("two")) && made;  // once, between two edits of the other file
    made = LookNow(*c.service) && made;
  }
  Check(made, "the paths are saved in place and looked at five times, the layout once between");
  Check(WaitUntil([&] { return WidgetIds(*c.service) == "two "; }), "the layout, saved once, is seen: " + WidgetIds(*c.service));
  Check(WaitUntil([&] { return c.Tools() == c.ToolsOf("tools-b"); }), "and the paths are the last that were saved: " + c.Tools());
  Check(c.QuietLooks(3), "looks after that ask for nothing");
}

// A file replaced by a folder is a difference, whatever can be read of it: the widgets stay, the status says what is wrong.
void LookSeesAFolderInPlaceOfAFile() {
  LinkedLocal c("LookSeesAFolderInPlaceOfAFile");
  if (!c.ready) return;
  Check(base::DeleteFile(c.layout) && base::CreateDirectory(c.layout), "the layout is replaced by a folder");
  const int asked = ConfigService::LocalLookReloadsForTesting();
  Check(LookNow(*c.service), "a look is made");
  Check(ConfigService::LocalLookReloadsForTesting() > asked, "a file that cannot be read because it is a folder is a difference");
  Check(WaitUntil([&] { return c.LayoutIs(config::FileState::kUnreadable); }), "and the status says it cannot be read");
  Check(WidgetIds(*c.service) == "one ", "while the last good widgets stay: " + WidgetIds(*c.service));
  Check(c.QuietLooks(3), "a folder that stays one is looked at again and again, and asks for nothing");
}

// A file replaced by a link to a file with the same text is a difference: where it is read from is part of what was read.
void LookSeesALinkToTheSameText() {
  LinkedLocal c("LookSeesALinkToTheSameText");
  if (!c.ready) return;
  const base::FilePath kept = c.w.Elsewhere().AppendASCII("layout.toml");
  Check(Write(kept, LayoutText("one")), "a file with the same text is made elsewhere");
  Check(base::DeleteFile(c.layout), "the layout is deleted");
  const LinkResult linked = LinkFile(kept, c.layout);
  if (linked == LinkResult::kNoPrivilege) {
    printf("note: no right to make a link to a file here; LookSeesALinkToTheSameText skipped\n");
    return;
  }
  Check(linked == LinkResult::kMade, "and a link to it takes its place");
  const int asked = ConfigService::LocalLookReloadsForTesting();
  Check(LookNow(*c.service), "a look is made");
  Check(ConfigService::LocalLookReloadsForTesting() > asked, "a file that became a link to the same text is a difference");
  Check(WaitUntil([&] {
          const config::FileStatus* status = c.service->status("local/layout.toml");
          return status && status->symlink;
        }),
        "and the status says it is a link now");
  Check(c.QuietLooks(3), "looks after that ask for nothing");
}

// A folder that a linked local/ leads to is moved away right after the files are read: the next look sees it, whatever the tidying that followed the reads noted.
void LookSeesAFolderGoneAfterTheReads() {
  LinkedLocal c("LookSeesAFolderGoneAfterTheReads");
  if (!c.ready) return;
  const base::FilePath away = c.w.Root().AppendASCII("release-away");
  const base::FilePath release = c.release;
  ConfigService::AfterNextReadsForTesting(base::BindLambdaForTesting([release, away] { static_cast<void>(base::Move(release, away)); }));
  Write(c.w.Config().AppendASCII("commands.jsonc"), "{ \"commands\": [] }");
  ReadNow(*c.service);  // commands.jsonc is new: the widgets are read again, and the folder goes when they have been
  Check(!base::DirectoryExists(release), "the folder local/ leads to was moved away after the reads");
  Check(c.LayoutIs(config::FileState::kOk), "the read had found the layout: " + WidgetIds(*c.service));
  const int asked = ConfigService::LocalLookReloadsForTesting();
  Check(LookNow(*c.service), "a look is made");
  Check(ConfigService::LocalLookReloadsForTesting() > asked, "a folder that is gone after the reads is a difference");
  Check(WaitUntil([&] { return c.LayoutIs(config::FileState::kUnreadable); }), "and the status says the layout cannot be read");
  Check(WidgetIds(*c.service) == "one ", "while the last good widgets stay: " + WidgetIds(*c.service));
  Check(c.QuietLooks(3), "a folder that stays gone asks for nothing at every look");
}

// local/ itself is a link no more right after the files were read through it. No look comes after that, and here no watcher speaks: the service must ask for one more
// read by itself. No test makes a look here.
void ALinkGoneAfterTheReads(bool plain_folder) {
  LinkedLocal c("ALinkGoneAfterTheReads");
  if (!c.ready) return;
  Write(c.release.AppendASCII("menus.toml"), "[menu.home]\ntitle = \"Home\"\n");
  Check(LookNow(*c.service), "a look is made");
  Check(WaitUntil([&] { return MenuLines(*c.service) == "home=Home "; }), "the menus behind the link are read: " + MenuLines(*c.service));
  const base::FilePath local = c.w.Config().AppendASCII("local");
  ConfigService::AfterNextReadsForTesting(base::BindLambdaForTesting([local, plain_folder] {
    static_cast<void>(base::DeleteFile(local));
    if (plain_folder) static_cast<void>(Write(local.AppendASCII("menus.toml"), "[menu.home]\ntitle = \"House\"\n"));
  }));
  Write(c.w.Config().AppendASCII("commands.jsonc"), "{ \"commands\": [] }");
  ReadNow(*c.service);
  Check(!base::IsLink(local) && base::PathExists(c.release), "the link went after the reads, and what it led to is still there");
  const std::string want = plain_folder ? "home=House " : "";
  Check(WaitUntil([&] { return MenuLines(*c.service) == want; }),
        std::string(plain_folder ? "a plain folder in the link's place" : "a local/ that is gone") + " is read with no event and no look: " + MenuLines(*c.service));
  Check(WaitUntil([&] { return WidgetIds(*c.service).empty(); }), "and the widgets behind the link have gone: " + WidgetIds(*c.service));
  Settle(base::Seconds(1));
  const int reloads = ConfigService::ReloadsForTesting();
  Settle(base::Seconds(2));
  Check(ConfigService::ReloadsForTesting() == reloads, "and that is one more read, not one after the other");
}

// ---- keybindings.toml as Settings shows it ----

#if BUILDFLAG(IS_MAC)
constexpr config::Os kThisOs = config::Os::kMac;
#elif BUILDFLAG(IS_WIN)
constexpr config::Os kThisOs = config::Os::kWindows;
#else
constexpr config::Os kThisOs = config::Os::kLinux;
#endif

// Every thread's log lines while KeepLog is the handler.
struct Logged {
  base::Lock lock;
  std::string text GUARDED_BY(lock);
};
Logged& LoggedNow() {
  static base::NoDestructor<Logged> logged;
  return *logged;
}
bool KeepLog(int, const char*, int, size_t, const std::string& text) {
  Logged& logged = LoggedNow();
  base::AutoLock hold(logged.lock);
  logged.text += text;
  return false;
}
bool WasLogged(const std::string& text) {
  Logged& logged = LoggedNow();
  base::AutoLock hold(logged.lock);
  return logged.text.find(text) != std::string::npos;
}

const config::KeyLineNote* NoteAt(const ConfigService& service, size_t line) {
  for (const config::KeyLineNote& note : service.keybindings_lines()) {
    if (note.line == line) return &note;
  }
  return nullptr;
}
std::string NoteText(const ConfigService& service, size_t line) {
  const config::KeyLineNote* note = NoteAt(service, line);
  return note ? note->note : std::string();
}

// The text and the notes follow the file, a comment's edit included, whatever state the file is in. Only who subscribed to them hears of a change that is only theirs.
void KeybindingsTextAndLines() {
  World w;
  const base::FilePath keys = w.Config().AppendASCII("keybindings.toml");
  ConfigService service(w.Options());
  Recorder recorder;
  logging::SetLogMessageHandler(&KeepLog);
  Start(&service, &recorder);
  int told = 0, others = 0;
  base::CallbackListSubscription subscription = service.SubscribeToKeybindingsText(base::BindLambdaForTesting([&] { ++told; }));
  base::CallbackListSubscription general = service.Subscribe(base::BindLambdaForTesting([&] { ++others; }));
  Check(WaitUntil([&] { return !service.keybindings_read_time().is_null(); }) && told == 1, "the first answer");
  Check(service.keybindings_text().lines.empty() && service.keybindings_lines().empty() && !service.keybindings_older_in_use(), "no file, no text");

  Write(keys, "[all]\n\"Mod+F9\" = \"page.find\"\n");
  ReadNow(service);
  Check(service.keybindings_text().lines == std::vector<std::string>({"[all]", "\"Mod+F9\" = \"page.find\""}), "the text of the file");
  Check(NoteText(service, 2) == "adds a key for Find in Page" && service.keybindings_lines().size() == 1, "and its note: " + NoteText(service, 2));
  Check(!service.keybindings_read_time().is_null() && told > 1 && others > 0, "with the time, and everyone is told");

  // A comment changes no key, though it moves the lines below it: the tab is told, and nobody else.
  int before = told;
  const int others_before = others;
  const int events = recorder.Count("keybindings.toml");
  Write(keys, "# quiet-comment\n[all]\n\"Mod+F9\" = \"page.find\"\n");
  ReadNow(service);
  Check(service.keybindings_text().lines.size() == 3 && NoteText(service, 3) == "adds a key for Find in Page", "a comment is seen");
  Check(told > before, "the tab is told of it");
  Check(others == others_before, "no other page of Settings is");
  Check(recorder.Count("keybindings.toml") == events, "and no observer");
  // Nothing new: nobody is told.
  before = told;
  ReadNow(service);
  Check(told == before, "a look that finds nothing new is silent");

  // Another file changes what a line does: the text is as it was read, and the note is another one.
  Write(keys, "# quiet-comment\n[all]\n\"Mod+F9\" = \"user.board\"\n");
  ReadNow(service);
  Check(NoteAt(service, 3) && NoteAt(service, 3)->warning, "an entry that is not there");
  const base::Time read = service.keybindings_read_time();
  Write(w.Config().AppendASCII("commands.jsonc"), "{ \"commands\": [ { \"id\": \"user.board\", \"title\": \"Board\", \"url\": \"https://example.com/\" } ] }\n");
  ReadNow(service);
  Check(NoteText(service, 3) == "adds a key for user.board", "and one that came: " + NoteText(service, 3));
  Check(service.keybindings_read_time() == read, "the text was not read later for that");

  // A choice that Settings saved wins over a line, and says so without a new read.
  before = told;
  service.SetShortcutOverrides({{"page.find", config::ParseKeyChord("Mod+F9", kThisOs).chord}});
  Check(WaitUntil([&] { return told > before; }), "a saved choice is news");
  Check(NoteAt(service, 3) && NoteAt(service, 3)->kind == config::KeyLineKind::kOverridden, "and the line says that it wins: " + NoteText(service, 3));
  // config-status.json names the line, and follows it when a comment moves it.
  const auto clash_on = [&](int line) { return Read(w.StatusFile()).find("line " + base::NumberToString(line) + ": \\\"") != std::string::npos; };
  Check(clash_on(3), "config-status.json says so too");
  Write(keys, "# quiet-comment\n# and one more\n[all]\n\"Mod+F9\" = \"user.board\"\n");
  ReadNow(service);
  Check(clash_on(4) && !clash_on(3), "and follows the line that a comment moved");
  Write(keys, "# quiet-comment\n[all]\n\"Mod+F9\" = \"user.board\"\n");
  ReadNow(service);
  before = told;
  service.SetShortcutOverrides({});
  Check(WaitUntil([&] { return told > before; }) && NoteText(service, 3) == "adds a key for user.board", "and back");

  // A file that does not parse is shown as it is, and the keys stay.
  const config::KeybindingsResolved good = *service.keybindings_resolved();
  Write(keys, "[all]\n\"Mod+F9\" = \n");
  ReadNow(service);
  Check(StatusOf(service, "keybindings.toml")->state == config::FileState::kError, "a mistake");
  Check(service.keybindings_text().lines.size() == 2 && NoteAt(service, 2) && NoteAt(service, 2)->kind == config::KeyLineKind::kError, "is shown at its line");
  Check(service.keybindings_older_in_use() && *service.keybindings_resolved() == good, "over the keys of the version before");
  // An editor that puts a new file in its place.
  const base::FilePath fresh = w.Config().AppendASCII("keybindings.toml.new");
  Write(fresh, "[all]\n\"Mod+F8\" = \"page.find\"\n");
  Check(base::ReplaceFile(fresh, keys, nullptr), "the file is replaced");
  ReadNow(service);
  Check(NoteText(service, 2) == "adds a key for Find in Page" && !service.keybindings_older_in_use(), "the new file is shown");

  // The bounds: 2,000 lines, and a long line cut. Characters that turn the text round do not come through.
  std::string many = "[all]\n# " + std::string(100000, 'x') + "\n# a\xE2\x80\xAE" "b\x01" "c\n";
  for (int i = 3; i < 2340; ++i) many += "#\n";
  Write(keys, many);
  ReadNow(service);
  Check(service.keybindings_text().lines.size() == config::kMaxShownFileLines && service.keybindings_text().more == 340, "2,000 lines, and how many more");
  Check(service.keybindings_text().lines.size() > 2 && service.keybindings_text().lines[1].size() < config::kMaxShownLineBytes + 8 &&
            service.keybindings_text().lines[2] == "# a b c",
        "a long line is cut, and controls are spaces");
  Write(keys, std::string((1u << 20) + 1, '#'));
  ReadNow(service);
  Check(StatusOf(service, "keybindings.toml")->state == config::FileState::kTooLarge && service.keybindings_text().lines.empty(), "a file that is too large is not shown");

#if BUILDFLAG(IS_POSIX)
  Write(w.Elsewhere().AppendASCII("keys.toml"), "[all]\n\"Mod+F7\" = \"page.find\"\n");
  base::DeleteFile(keys);
  Check(base::CreateSymbolicLink(w.Elsewhere().AppendASCII("keys.toml"), keys), "a link");
  ReadNow(service);
  Check(service.keybindings_text().lines.size() == 2 && NoteText(service, 2) == "adds a key for Find in Page", "a linked file is shown");
#endif
  base::DeleteFile(keys);
  ReadNow(service);
  Check(service.keybindings_text().lines.empty() && service.keybindings_lines().empty(), "a file that is gone is shown no more");
  // What the service logs of every file, the first warning and the parser's words, may hold a command's id. The text itself, as the tab has it, is not logged.
  Check(WasLogged("Crescent config") && !WasLogged("quiet-comment"), "the tab and its text add nothing to the log");
  logging::SetLogMessageHandler(nullptr);
}

// The notes are made while somebody watches, from what was last read, and one answer goes to who asks during a load.
void KeybindingsTextOnlyWhileWatched() {
  NoLooks no_looks;
  World w;
  const base::FilePath keys = w.Config().AppendASCII("keybindings.toml");
  Write(keys, "[all]\n\"Mod+F9\" = \"page.find\"\n");
  {
    ConfigService service(w.Options());
    Recorder recorder;
    const int looks = ConfigService::KeybindingsTextLooksForTesting();
    Start(&service, &recorder);
    Write(keys, "[all]\n\"Mod+F8\" = \"page.find\"\n");
    ReadNow(service);
    service.SetShortcutOverrides({{"tab.new", config::ParseKeyChord("Mod+F7", kThisOs).chord}});
    ReadNow(service);
    Check(ConfigService::KeybindingsTextLooksForTesting() == looks && service.keybindings_read_time().is_null(), "with no tab open nothing is made");

    int first = 0, second = 0;
    base::CallbackListSubscription one = service.SubscribeToKeybindingsText(base::BindLambdaForTesting([&] { ++first; }));
    base::CallbackListSubscription two = service.SubscribeToKeybindingsText(base::BindLambdaForTesting([&] { ++second; }));
    Check(WaitUntil([&] { return first > 0; }) && NoteText(service, 2) == "adds a key for Find in Page", "a tab that opens gets what was last read");
    Check(first == 1 && second == 1 && ConfigService::KeybindingsTextLooksForTesting() == looks + 1, "made once, for two tabs");
    one = {};
    Write(keys, "[all]\n\"Mod+F9\" = \"page.find\"\n# one\n");
    ReadNow(service);
    Check(second == 2 && first == 1 && service.keybindings_text().lines.size() == 3, "the other tab goes on");
    two = {};
    Check(service.keybindings_text().lines.empty() && service.keybindings_read_time().is_null(), "with the last tab the text goes");
    const int closed = ConfigService::KeybindingsTextLooksForTesting();
    Write(keys, "[all]\n# two\n");
    ReadNow(service);
    Check(ConfigService::KeybindingsTextLooksForTesting() == closed && second == 2, "and nothing is made again");

    // A tab that closes while its answer is on the way, and one that opens then: the second gets its own.
    one = service.SubscribeToKeybindingsText(base::BindLambdaForTesting([&] { ++first; }));
    one = {};
    two = service.SubscribeToKeybindingsText(base::BindLambdaForTesting([&] { ++second; }));
    ReadNow(service);
    Check(first == 1 && second == 3 && service.keybindings_text().lines.size() == 2, "an answer goes to who asked for it");
  }
  {
    // Before the first load, and during it.
    ConfigService service(w.Options());
    int told = 0;
    bool fits = true;
    auto look = [&] {
      ++told;
      const config::FileStatus* status = service.status("keybindings.toml");
      fits = fits && status && status->state == config::FileState::kOk && service.keybindings_text().lines.size() == 2;
    };
    base::CallbackListSubscription early = service.SubscribeToKeybindingsText(base::BindLambdaForTesting(look));
    service.Start();
    ReadNow(service);
    Check(told == 1 && fits, "a tab that was there before the first load gets one answer");
    ConfigService other(w.Options());
    int late = 0;
    other.Start();
    base::CallbackListSubscription during = other.SubscribeToKeybindingsText(base::BindLambdaForTesting([&] { ++late; }));
    ReadNow(other);
    Check(late == 1 && other.keybindings_text().lines.size() == 2 && other.loaded(), "and so does one that opens during it");
  }
}

// A watcher of the test's own on the service's folder. What it hears, the system does tell, so the service must have heard it too.
std::atomic<int> g_own_events{0};
class OwnWatcher {
 public:
  explicit OwnWatcher(const base::FilePath& folder) {
    watcher_.Watch(folder, base::FilePathWatcher::Type::kRecursive, base::BindRepeating([](const base::FilePath&, bool error) {
                     if (!error) ++g_own_events;
                   }));
  }

 private:
  base::FilePathWatcher watcher_;
};

// The tab's news comes from the watcher of the folder alone: nothing here asks for a read, macOS's looks beside the watcher are held back, and every read is counted
// by who asked for it. Where the system itself tells of no change in time, the rest is skipped, with a note.
void KeybindingsTextLive() {
  NoLooks no_looks;
  Check(PoolIdleSoon(), "no earlier service is still at work");
  constexpr base::TimeDelta kLimit = base::Seconds(60);
  World w;
  const base::FilePath keys = w.Config().AppendASCII("keybindings.toml");
  Write(keys, "[all]\n");
  // The reads that no watcher asked for, without those made while macOS's watcher is not heard from yet. (Both counts are read in the order that can only give one too few.)
  auto timed = [] {
    const int unwatched = ConfigService::UnwatchedReloadsForTesting();
    return unwatched - ConfigService::UnheardReloadsForTesting();
  };
  auto by_watcher = [] {
    const int all = ConfigService::ReloadsForTesting();
    return all - ConfigService::UnwatchedReloadsForTesting();
  };
  const int timed_before = timed();
  ConfigService service(w.Options());
  Recorder recorder;
  Start(&service, &recorder);
  int told = 0, others = 0;
  base::CallbackListSubscription subscription = service.SubscribeToKeybindingsText(base::BindLambdaForTesting([&] { ++told; }));
  base::CallbackListSubscription general = service.Subscribe(base::BindLambdaForTesting([&] { ++others; }));
  Check(WaitUntil([&] { return service.keybindings_text().lines.size() == 1; }), "the file as it is");
  // The service reads once more a moment after its start, whatever its watcher says.
  Check(WaitUntil([&] { return timed() > timed_before; }), "the second look after the start");
  // Another file of the folder is written until it is heard of: first by the test's own watcher (on macOS its first call says only that it is on), then by the service.
  base::SequenceBound<OwnWatcher> own(base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock()}), w.Config());
  int notes = 0;
  auto written_until = [&](auto heard) {
    const base::TimeTicks deadline = base::TimeTicks::Now() + kLimit;
    while (base::TimeTicks::Now() < deadline) {
      Write(w.Config().AppendASCII("notes.txt"), base::NumberToString(++notes));
      if (WaitUntil(heard, base::Seconds(1))) return true;
    }
    return false;
  };
  int own_before = g_own_events;
  bool on = written_until([&] { return g_own_events > own_before; });
  own_before = g_own_events;
  if (!on || !written_until([&] { return g_own_events > own_before; })) {
    printf("note: the system told a watcher of the test's own nothing in 60 seconds; KeybindingsTextLive skipped\n");
    return;
  }
  on = written_until([] { return ConfigService::AllWatchersHeardForTesting(); });
  const int heard_before = by_watcher();
  if (!on || !written_until([&] { return by_watcher() > heard_before; })) {
    Check(false, "the folder's watcher is heard from");
    return;
  }
  const int unwatched = ConfigService::UnwatchedReloadsForTesting();
  auto news = [&](const std::string& what, auto seen) {
    const int events_before = g_own_events;
    if (WaitUntil(seen, kLimit)) {
      Check(true, what);
      return true;
    }
    if (g_own_events == events_before) {
      printf("note: the system told of no change in 60 seconds (%s); the rest of KeybindingsTextLive skipped\n", what.c_str());
    } else {
      Check(false, "the watcher's own news: " + what);
    }
    return false;
  };
  int before = told;
  Write(keys, "[all]\n\"Mod+F9\" = \"page.find\"\n");
  if (!news("a file that is saved", [&] { return told > before && NoteText(service, 2) == "adds a key for Find in Page"; })) return;
  // A comment above the others is the tab's news alone.
  before = told;
  const int others_before = others;
  const int events = recorder.Count("keybindings.toml");
  Check(others_before > 0 && events > 1, "a changed key was everyone's news");
  Write(keys, "# a comment\n[all]\n\"Mod+F9\" = \"page.find\"\n");
  if (!news("a comment", [&] { return told > before && NoteText(service, 3) == "adds a key for Find in Page"; })) return;
  Check(others == others_before, "no other page of Settings is told of a comment");
  Check(recorder.Count("keybindings.toml") == events, "and no observer");
  // An editor that writes a new file and moves it over the old one.
  const base::FilePath fresh = w.Config().AppendASCII("keybindings.toml.new");
  before = told;
  Write(fresh, "[all]\n\"Mod+F8\" = \"tab.new\"\n");
  Check(base::ReplaceFile(fresh, keys, nullptr), "the file is replaced");
  if (!news("a file that is replaced", [&] { return told > before && service.keybindings_text().lines.size() == 2; })) return;
  before = told;
  Check(base::DeleteFile(keys), "the file is removed");
  if (!news("a file that is removed", [&] {
        return told > before && service.keybindings_text().lines.empty() && StatusOf(service, "keybindings.toml")->state == config::FileState::kMissing;
      })) {
    return;
  }
  before = told;
  Write(keys, "[all]\n\"Mod+F7\" = \"page.find\"\n");
  if (!news("a file that is made again", [&] { return told > before && NoteText(service, 2) == "adds a key for Find in Page"; })) return;
  Check(ConfigService::UnwatchedReloadsForTesting() == unwatched, "every read was one that the folder's watcher asked for");
}

}  // namespace

int main(int argc, char** argv) {
  // A service that waits on a pipe would hang this process for ever, and so would the test environment's own teardown. This ends it, loudly.
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(600));
    fprintf(stderr, "FAIL the smoke did not finish in 600 seconds (a hang)\n");
    fflush(stderr);
    _exit(3);
  }).detach();
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  // Never the person's own Omarchy folder (config_service.h).
  base::CommandLine::ForCurrentProcess()->AppendSwitchASCII(crescent::kOmarchyStateDirSwitch, "/nonexistent/omarchy");
  TestTimeouts::Initialize();
  base::test::TaskEnvironment task_environment;
  LoadStates();
  MissingAndNoFolder();
  TooLargeAndUnreadable();
  FailSoftAndLiveReload();
  KeybindingsTextAndLines();
  KeybindingsTextOnlyWhileWatched();
  KeybindingsTextLive();
  FolderCreatedAfterStart();
  ModsFolderSignal();
  ModsFolderPartialSignal();
  SuperBoostFolderSignal();
  SymlinkTargetEdited();
  WriteRoundTrip();
  WriteRefusals();
  PipesAreNeverOpened();
  UnreadableAndVanishedFolders();
  WriteMeetsAnEditor();
  TargetWatcherErrorKeepsTheFolderWatcher();
  OneWriteOneNotification();
  LateOrLostFolderEvents();
  TeardownIsClean();
  BadOverridesAreRefused();
  UpdateNeverTouchesUserFiles();
  UpdateNeverTouchesOddFiles();
  UpdateWithMigrations();
  PlaceNamesAreWarnings();
  DownloadRulePlacesAreWarnings();
  LocalFolderComesAndGoes();
  WidgetsAreDeclared();
  MenusOfThisComputer();
  OverlaysOfThisComputer();
  OverlaysBehindALink();
  KeysAndMenusNameALocalCommand();
  ALocalRuleWarningIsWritten();
  LocalMenusBehindALink();
  WidgetsOfThisComputer();
  LocalLayoutBehindAMissingFolder();
  LoopingLocalFolder();
  LinkedLocalFolderIsWatched();
  LinkedLocalFolderIsLookedAt();
  LinkedLocalFolderWatchIsNarrow();
  LinkedLocalFolderWatchRetried();
  LinkedFileInALinkedLocalFolder();
  LookSeesASameSizeEdit();
  LookWithAFailedRead();
  ReloadWhileAReadFails();
  LooksWithNothingNew();
  LookSeesAFileGone();
  LooksWhileAReadWaits();
  ALookWhileAReadWaits();
  ALockAfterTheLook();
  AFlagStaysUntilAReadAnswers();
  AReloadAfterALookReadsAnew();
  ALookupThatFails();
  AFolderLookupThatFails();
  ABusyFileHidesNothing();
  LookSeesAFolderInPlaceOfAFile();
  LookSeesALinkToTheSameText();
  LookSeesAFolderGoneAfterTheReads();
  ALinkGoneAfterTheReads(/*plain_folder=*/true);
  ALinkGoneAfterTheReads(/*plain_folder=*/false);
  printf("config service: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
