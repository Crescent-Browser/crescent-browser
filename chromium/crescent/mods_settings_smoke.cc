// Copyright 2026 Crescent Authors. MIT License.
// Settings > Mods and `crescent mods add` in the browser (v0.2 step 7, PR 14), against real files, a real git, the real engine and the real quarantine, in temporary folders:
//   * the rows of the page, from the engine: off, on, changed, held, and what each row's buttons may do;
//   * the turn-on prompt is bound to the content it shows: a folder that changed under it is refused and nothing is turned on; a later version marks only what is new;
//   * "Show files" gives every file whole;
//   * the engine's mods, with the last refusals, are written into config-status.json's `mods`;
//   * `mods add` of a folder and of a git repository, and `mods update`, put a version in quarantine and do nothing else: nothing appears in mods/, nothing is approved or
//     turned on; no .git folder is taken; another protocol, another mod's id and a clone over its limits are refused and leave nothing behind.
// What a smoke cannot reach (the Settings page, the prompt's button, the control channel's grant) is in the live checks (docs/implementation-status.md). The git repository is
// made here and cloned with the "file" protocol, which the browser never allows. Nothing of the person's is read.
#include <stdio.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/check.h"
#include "base/command_line.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "base/run_loop.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/values.h"
#include "components/os_crypt/async/browser/test_utils.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "components/prefs/testing_pref_service.h"
#include "crescent/code_trust.h"
#include "crescent/config_service.h"
#include "crescent/mods_add.h"
#include "crescent/mods_engine.h"
#include <native/core/config/mod_api_refusals.h>
#include <native/core/config/mod_manifest.h>
#include <native/core/config/mods_page.h>

namespace {

namespace config = crescent::config;
using crescent::ModAddRequest;
using crescent::ModAddResult;
using crescent::ModsEngine;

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
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), base::Milliseconds(10));
    loop.Run();
  }
  return true;
}

bool Write(const base::FilePath& path, const std::string& text) { return base::CreateDirectory(path.DirName()) && base::WriteFile(path, text); }
std::string ReadText(const base::FilePath& path) {
  std::string text;
  base::ReadFileToString(path, &text);
  return text;
}

// A stand-in for Chromium's extension system: it loads nothing, which is all the page and the prompt need.
class NoHost : public crescent::ModsHost {
 public:
  NoHost();
  ~NoHost() override;
  Installed Find(const std::string&) override { return Installed(); }
  void Load(const base::FilePath&, LoadDone done) override { std::move(done).Run(std::string(), "not in this smoke"); }
  void Enable(const std::string&) override {}
  void Disable(const std::string&) override {}
  void Uninstall(const std::string&) override {}
  std::vector<std::string> StoredGrants(const std::string&) override { return grants; }
  std::vector<std::string> grants;  // what Chromium would give again
};

struct World {
  World();
  ~World();
  void WriteMod(const base::FilePath& folder, const std::string& id) {
    for (const config::ModSkeletonFile& file : config::ModSkeleton(id, config::ModKind::kPanel)) CHECK(Write(folder.AppendASCII(file.path), file.text));
  }
  // Adds a permission to the manifest of `folder`.
  void AddPermission(const base::FilePath& folder, const std::string& permission) {
    std::optional<base::DictValue> manifest = base::JSONReader::ReadDict(ReadText(folder.AppendASCII("manifest.json")), base::JSON_PARSE_RFC);
    CHECK(manifest.has_value());
    manifest->EnsureList("permissions")->Append(permission);
    std::string text;
    CHECK(base::JSONWriter::Write(*manifest, &text));
    CHECK(Write(folder.AppendASCII("manifest.json"), text));
  }
  base::FilePath Mod(const std::string& id) const { return config_folder.AppendASCII("mods").AppendASCII(id); }

  base::ScopedTempDir temp;
  base::FilePath root, data, config_folder, profile;
};

NoHost::NoHost() = default;
NoHost::~NoHost() = default;

World::World() {
  CHECK(temp.CreateUniqueTempDir());
  root = base::MakeAbsoluteFilePath(temp.GetPath());
  data = root.AppendASCII("data");
  config_folder = root.AppendASCII("config");
  profile = root.AppendASCII("profile");
  CHECK(base::CreateDirectory(data));
  CHECK(base::CreateDirectory(config_folder));
  CHECK(base::CreateDirectory(profile));
}

// The engine's staged copies are read-only: made writable so the temporary folder can go.
World::~World() {
  base::FileEnumerator folders(profile, true, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath folder = folders.Next(); !folder.empty(); folder = folders.Next()) base::SetPosixFilePermissions(folder, 0700);
}

std::optional<config::ModPageRow> RowOf(const ModsEngine& engine, const std::string& id) {
  for (const config::ModPageFacts& facts : engine.PageFacts()) {
    if (facts.id == id) return config::BuildModPageRow(facts);
  }
  return std::nullopt;
}

void Rescan(ModsEngine& engine) {
  bool done = false;
  engine.RescanThen(base::BindLambdaForTesting([&] { done = true; }));
  CHECK(WaitUntil([&] { return done; }));
  CHECK(WaitUntil([&] { return !engine.Busy(); }));
}

// The press on a prompt that showed `shown` as stored.
bool TurnOn(ModsEngine& engine, const std::string& id, const std::string& hash, const std::vector<std::string>& shown = {}) {
  std::optional<bool> answer;
  engine.TurnOn(id, hash, shown, base::BindLambdaForTesting([&](bool ok, const std::string&) { answer = ok; }));
  CHECK(WaitUntil([&] { return answer.has_value(); }));
  CHECK(WaitUntil([&] { return !engine.Busy(); }));
  return *answer;
}

void PageAndPrompt() {
  World w;
  const std::string id = "alex.pomodoro";
  w.WriteMod(w.Mod(id), id);
  TestingPrefServiceSimple prefs;
  crescent::RegisterModsPrefs(prefs.registry());
  NoHost host;
  crescent::ModsEngineOptions options;
  options.config_folder = w.config_folder;
  options.profile_path = w.profile;
  options.staging_root = w.profile.AppendASCII("Crescent Mods");
  ModsEngine engine(options, &prefs, &host, base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock()}));
  int changes = 0;
  const base::CallbackListSubscription subscription = engine.AddChangedCallback(base::BindLambdaForTesting([&] { ++changes; }));
  Rescan(engine);
  Check(changes > 0, "a listener hears of the scan");
  Check(ModsEngine::ForProfile(w.profile) == &engine && ModsEngine::ForProfile(w.root) == nullptr, "the engine is found by its Profile's folder");

  std::optional<config::ModPageRow> row = RowOf(engine, id);
  Check(row && !row->switch_on && row->switch_enabled && !row->review, "a new mod is off and can be asked to turn on");

  const config::ModTurnOnView first = crescent::ReadTurnOnView(w.config_folder, id, engine.RecordOf(id), engine.StoredGrantsOf(id));
  Check(first.ok && !first.hash.empty() && first.replaces_line.empty(), "the prompt reads it, and replaces nothing");
  const crescent::ModFilesView files = crescent::ReadModFiles(w.config_folder, id);
  Check(files.ok && !files.files.empty() && std::ranges::any_of(files.files, [](const config::ApprovalFileText& file) { return file.path == "manifest.json" && !file.text.empty(); }),
        "Show files gives the files whole");

  CHECK(Write(w.Mod(id).AppendASCII("extra.js"), "// later\n"));
  Check(!TurnOn(engine, id, first.hash), "a folder that changed under the prompt is not turned on");
  Check(!engine.RecordOf(id) || !engine.RecordOf(id)->on, "and nothing is recorded as on");

  const config::ModTurnOnView second = crescent::ReadTurnOnView(w.config_folder, id, engine.RecordOf(id), engine.StoredGrantsOf(id));
  Check(second.ok && second.hash != first.hash && TurnOn(engine, id, second.hash), "the content that is shown is turned on");
  Check(engine.RecordOf(id) && engine.RecordOf(id)->on && engine.RecordOf(id)->approved == second.hash && !engine.RecordOf(id)->asked.empty(),
        "and the record keeps the content and what it asked for");
  row = RowOf(engine, id);
  Check(row && row->switch_on && row->switch_enabled, "its row is on");

  w.AddPermission(w.Mod(id), "tabs");
  Rescan(engine);
  row = RowOf(engine, id);
  Check(row && !row->switch_on && row->review && !row->switch_enabled, "a mod that changed is off and offers Review");
  const config::ModTurnOnView third = crescent::ReadTurnOnView(w.config_folder, id, engine.RecordOf(id), engine.StoredGrantsOf(id));
  size_t marked = 0;
  for (const std::vector<std::string>* list : {&third.can, &third.later}) {
    marked += static_cast<size_t>(std::ranges::count_if(*list, [](const std::string& line) { return line.starts_with("New: "); }));
  }
  Check(third.ok && !third.replaces_line.empty() && marked == 1, "its prompt says what it replaces and marks the one new permission");

  // What Chromium has stored for the id is shown, and more than was shown refuses the press.
  host.grants = {"storage"};
  const config::ModTurnOnView fourth = crescent::ReadTurnOnView(w.config_folder, id, engine.RecordOf(id), engine.StoredGrantsOf(id));
  Check(fourth.ok && fourth.stored == host.grants, "the prompt carries what was stored when it was read");
  host.grants.push_back("https://example.com/*");
  Check(!TurnOn(engine, id, fourth.hash, fourth.stored) && !engine.RecordOf(id)->on, "more stored than was shown refuses the press");
  host.grants.pop_back();
  Check(TurnOn(engine, id, fourth.hash, fourth.stored), "what was shown, or less, is turned on");
  host.grants.clear();

  ModsEngine::HoldOff(id);
  CHECK(WaitUntil([&] { return !engine.Busy(); }));
  row = RowOf(engine, id);
  Check(row && !row->switch_enabled && !row->review, "while a copy is being approved neither the switch nor Review works");
  ModsEngine::ReleaseHold(id, /*record_left=*/false);

  // config-status.json.
  config::ModRefusalLog refusals;
  std::vector<config::ModStatusEntry> entries = engine.StatusEntries("Default", &refusals);
  CHECK(entries.size() == 1);
  const std::string extension_id = engine.Statuses().front().extension_id;
  refusals.RecordFailure(extension_id, "spaces.list", "PERMISSION(spaces.read): no", 0);
  entries = engine.StatusEntries("Default", &refusals);
  Check(entries.front().id == id && entries.front().profile == "Default" && !entries.front().on && entries.front().refused.size() == 1 &&
            entries.front().refused.front().permission == "spaces.read" && entries.front().refused.front().method == "spaces.list" &&
            entries.front().refused.front().code == "PERMISSION",
        "a status entry has the mod, its state and the last refusal");
  crescent::ConfigServiceOptions service_options;
  service_options.config_folder = w.config_folder;
  service_options.status_file = w.root.AppendASCII("config-status.json");
  crescent::ConfigService service(service_options);
  service.SetModStatuses("Default", entries);
  service.Start();
  Check(WaitUntil([&] { return ReadText(service_options.status_file).find("spaces.read") != std::string::npos; }), "and config-status.json has it under mods");
}

// ---- mods add and mods update ----

base::FilePath Git() {
  for (const char* path : {"/Library/Developer/CommandLineTools/usr/bin/git", "/Applications/Xcode.app/Contents/Developer/usr/bin/git", "/usr/bin/git"}) {
    if (base::PathExists(base::FilePath(path))) return base::FilePath(path);
  }
  return base::FilePath();
}

void RunGit(const base::FilePath& repository, const std::vector<std::string>& arguments) {
  std::vector<std::string> argv = {Git().value(), "-c", "user.name=smoke", "-c", "user.email=smoke@example.invalid", "-c", "commit.gpgsign=false", "-C", repository.value()};
  argv.insert(argv.end(), arguments.begin(), arguments.end());
  base::LaunchOptions options;
  options.clear_environment = true;
  options.environment["HOME"] = repository.value();
  options.environment["GIT_CONFIG_NOSYSTEM"] = "1";
  options.wait = true;
  CHECK(base::LaunchProcess(argv, options).IsValid());
}

void Adding() {
  World w;
  const auto encryptor = os_crypt_async::GetTestEncryptorForTesting();
  const auto add = [&](const std::string& source, const std::string& update_id, const crescent::ModFetchOptions& options = crescent::ModFetchOptions()) {
    ModAddRequest request;
    request.source = source;
    request.update_id = update_id;
    request.data_folder = w.data;
    request.config_folder = w.config_folder;
    return crescent::AddModToQuarantine(request, encryptor, options);
  };
  const auto waiting = [&] { return crescent::CodeTrust(w.data, w.config_folder, encryptor).Waiting().versions.size(); };
  const base::FilePath fetch = w.data.AppendASCII("Crescent Sync").AppendASCII("fetch");

  const base::FilePath folder = w.root.AppendASCII("from-folder");
  w.WriteMod(folder, "alex.folder");
  const ModAddResult from_folder = add(folder.value(), std::string());
  Check(from_folder.ok && from_folder.id == "alex.folder" && !from_folder.already_waiting, "a folder is put in quarantine: " + from_folder.error);
  Check(waiting() == 1 && !base::PathExists(w.config_folder.AppendASCII("mods")), "it waits, and nothing is in mods/");
  Check(add(folder.value(), std::string()).already_waiting, "the same content again is said to wait already");
  Check(!add("relative/folder", std::string()).ok, "a folder that is not named whole is refused");
  Check(!add(folder.value(), "alex.other").ok, "update of a mod that nothing is known of is refused");

  CHECK(!Git().empty());
  const base::FilePath repository = w.root.AppendASCII("repository");
  w.WriteMod(repository, "alex.cloned");
  RunGit(repository, {"init", "-q"});
  RunGit(repository, {"add", "."});
  RunGit(repository, {"commit", "-q", "-m", "one"});
  const std::string url = "file://" + repository.value();
  Check(!add(url, std::string()).ok && waiting() == 1, "only https is cloned by the browser");
  crescent::ModFetchOptions file;
  file.allowed_protocol = "file";
  crescent::ModFetchOptions small = file;
  small.max_bytes = 100;
  const ModAddResult too_big = add(url, std::string(), small);
  Check(!too_big.ok && too_big.error.find("too large") != std::string::npos && base::IsDirectoryEmpty(fetch) && waiting() == 1, "a clone over its size is refused and removed");
  const ModAddResult cloned = add(url, std::string(), file);
  Check(cloned.ok && cloned.id == "alex.cloned", "a repository is cloned into quarantine: " + cloned.error);
  const base::FilePath version = w.data.AppendASCII("Crescent Sync").AppendASCII("incoming").AppendASCII("mod.alex.cloned").AppendASCII(cloned.hash.empty() ? "x" : cloned.hash);
  Check(base::PathExists(version.AppendASCII("manifest.json")) && !base::PathExists(version.AppendASCII(".git")) && base::IsDirectoryEmpty(fetch),
        "without its .git folder, and the temporary folder is gone");
  Check(!base::PathExists(w.config_folder.AppendASCII("mods")), "and nothing is installed");

  CHECK(Write(repository.AppendASCII("more.js"), "// two\n"));
  RunGit(repository, {"add", "."});
  RunGit(repository, {"commit", "-q", "-m", "two"});
  const ModAddResult updated = add(std::string(), "alex.cloned", file);
  Check(updated.ok && updated.hash != cloned.hash && updated.from == url && waiting() == 3, "update fetches from where it came from: " + updated.error);
  w.WriteMod(repository, "alex.renamed");
  RunGit(repository, {"add", "."});
  RunGit(repository, {"commit", "-q", "-m", "three"});
  Check(!add(std::string(), "alex.cloned", file).ok && waiting() == 3, "an update that is another mod takes nothing");

  // A stand-in for git: what it is given, what it says and how much it writes are the test's.
  const base::FilePath script = w.root.AppendASCII("fake-git");
  const base::FilePath arguments = w.root.AppendASCII("arguments");
  crescent::ModFetchOptions fake;
  fake.git = script;
  fake.max_bytes = 100000;
  CHECK(Write(script, "#!/bin/sh\necho \"$@\" > '" + arguments.value() + "'\necho \"fatal: unable to access: The requested URL returned error: 301\" >&2\nexit 128\n"));
  CHECK(base::SetPosixFilePermissions(script, 0700));
  const ModAddResult moved = add("https://example.invalid/a.git", std::string(), fake);
  Check(!moved.ok && moved.error.find("redirects") != std::string::npos, "a redirected address says to use the new one: " + moved.error);
  Check(ReadText(arguments).find("http.followRedirects=false") != std::string::npos, "and git is told not to follow");
  CHECK(Write(script, "#!/bin/sh\ni=0\nwhile [ $i -lt 20000 ]; do echo 0123456789012345678901234567890123456789 >&2; i=$((i+1)); done\n/bin/sleep 5\n"));
  const ModAddResult noisy = add("https://example.invalid/a.git", std::string(), fake);
  Check(!noisy.ok && noisy.error.find("too large") != std::string::npos, "what git says counts against the limit: " + noisy.error);
}

// The scratch folder is never made, or emptied, through a link.
void LinkedScratch() {
  World w;
  const auto encryptor = os_crypt_async::GetTestEncryptorForTesting();
  const base::FilePath elsewhere = w.root.AppendASCII("elsewhere");
  CHECK(Write(elsewhere.AppendASCII("fetch").AppendASCII("keep.txt"), "mine\n"));
  CHECK(base::CreateSymbolicLink(elsewhere, w.data.AppendASCII("Crescent Sync")));
  ModAddRequest request;
  request.source = "file://" + w.root.AppendASCII("nothing").value();
  request.data_folder = w.data;
  request.config_folder = w.config_folder;
  crescent::ModFetchOptions file;
  file.allowed_protocol = "file";
  const ModAddResult refused = crescent::AddModToQuarantine(request, encryptor, file);
  Check(!refused.ok && refused.error.find("link") != std::string::npos, "a linked Crescent Sync refuses mods add with a sentence: " + refused.error);
  Check(ReadText(elsewhere.AppendASCII("fetch").AppendASCII("keep.txt")) == "mine\n" && !base::PathExists(elsewhere.AppendASCII("fetch").AppendASCII("home")),
        "and what the link leads to is as it was");
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  TestTimeouts::Initialize();
  base::test::TaskEnvironment task_environment;
  PageAndPrompt();
  Adding();
  LinkedScratch();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
