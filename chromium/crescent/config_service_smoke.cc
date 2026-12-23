// Copyright 2026 Crescent Authors. MIT License.
// The config service on a real file system, a real FilePathWatcher and the real thread pool (issue #279): files that are missing, fine, broken, symlinked,
// oversized and unreadable; fail-soft reloads whose error is recorded once; live reload after an edit; a folder made after the service started; the write path
// (comments kept, one rolling backup, every refusal); and the update test, which runs the loader over a user folder of edited, symlinked and broken files and
// unrelated files, through many reloads and a swapped shipped-defaults folder, and compares every byte, symlink target and modification time afterwards.
// It also covers what a real disk does that a tidy test does not: pipes where files should be (never opened, so never a hang), a config folder that is
// unreadable or a link to nowhere (the last good values stay), overrides that are empty or point at the root or home, an editor that saves in the middle of
// a write (the write stops, the editor's bytes survive), a failing watcher on a link's target, and the count of notifications one write makes.
// Everything lives in temporary folders; nothing of the person's is read.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <algorithm>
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
#include "base/command_line.h"
#include "base/environment.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/run_loop.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool/thread_pool_instance.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_file_util.h"
#include "base/test/test_timeouts.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "crescent/config_service.h"
#include "crescent/file_settings.h"
#include "crescent/smoke_files.h"

#if BUILDFLAG(IS_POSIX)
#include <sys/stat.h>
#include <unistd.h>
#elif BUILDFLAG(IS_WIN)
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
    Check(files && files->size() == 4, "status: four files (commands.jsonc is the fourth)");
    if (files && files->size() == 4) {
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
  Settle(base::Milliseconds(900));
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
  Settle(base::Milliseconds(900));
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

void SymlinkTargetEdited() {
  if (!crescent::SymbolicLinksAllowedForTesting("an edit of a linked settings.toml's target is seen")) return;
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
  Check(WaitUntil([&] { return Int(service.merged("links.toml"), {"b", "y"}) == 2; }, base::Seconds(3)), "the folder's watcher is still alive after a target watcher's error");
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
    Settle(base::Milliseconds(400));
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
    Settle(base::Milliseconds(500));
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
      Settle(base::Milliseconds(400));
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
      Settle(base::Milliseconds(400));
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

}  // namespace

int main(int argc, char** argv) {
  // A service that waits on a pipe would hang this process for ever, and so would the test environment's own teardown. This ends it, loudly.
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(300));
    fprintf(stderr, "FAIL the smoke did not finish in 300 seconds (a hang)\n");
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
  FolderCreatedAfterStart();
  SymlinkTargetEdited();
  WriteRoundTrip();
  WriteRefusals();
  PipesAreNeverOpened();
  UnreadableAndVanishedFolders();
  WriteMeetsAnEditor();
  TargetWatcherErrorKeepsTheFolderWatcher();
  OneWriteOneNotification();
  TeardownIsClean();
  BadOverridesAreRefused();
  UpdateNeverTouchesUserFiles();
  UpdateNeverTouchesOddFiles();
  UpdateWithMigrations();
  printf("config service: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
