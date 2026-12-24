// Copyright 2026 Crescent Authors. MIT License.
// The history of the config folder in the browser (docs/plans/v0.2/step-8.md, sections 1 and 2): a real config service on real files and the real thread pool. What is recorded and under whose
// name; the notes of writers beside the service; an undo and a "go back to before" as Settings asks for them, and one whose history is gone by then; "Forget history"; a damaged history that is
// said once; and the runs that keep none: safe mode, a run that may not change the person's files, a data folder inside the config folder, also behind links and as the browser starts. What the store does under faults, and what a plan holds, is tested in native/core/config/test.
// Everything lives in temporary folders; nothing of the person's is read.
#include <errno.h>
#include <stdint.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <iostream>
#include <map>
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
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/ref_counted.h"
#include "base/run_loop.h"
#include "base/task/bind_post_task.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool/thread_pool_instance.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/time/time.h"
#include "crescent/config_history.h"
#include "crescent/config_service.h"
#include "crescent/file_settings.h"
#include "crescent/link_file_routes.h"
#include <native/core/config/migrations.h>
#include <native/core/fs/fs.h>

namespace {

using crescent::ConfigHistoryRows;
using crescent::ConfigService;
using crescent::ConfigServiceOptions;
using crescent::ConfigUndo;
using crescent::ConfigUndoResult;
namespace config = crescent::config;

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::cerr << "FAIL " << what << std::endl;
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

std::string Read(const base::FilePath& path) {
  std::string text;
  base::ReadFileToString(path, &text);
  return text;
}
void Write(const base::FilePath& path, const std::string& text) {
  base::CreateDirectory(path.DirName());
  Check(base::WriteFile(path, text), "written: " + path.value());
}

// Every file of a folder with its bytes, and every folder.
std::map<std::string, std::string> Tree(const base::FilePath& folder) {
  std::map<std::string, std::string> tree;
  base::FileEnumerator all(folder, /*recursive=*/true, base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES);
  for (base::FilePath path = all.Next(); !path.empty(); path = all.Next()) {
    tree[path.value().substr(folder.value().size() + 1)] = all.GetInfo().IsDirectory() ? "/" : Read(path);
  }
  return tree;
}

struct World {
  World() { Check(dir.CreateUniqueTempDir() && base::CreateDirectory(Data()) && base::CreateDirectory(Config()) && base::CreateDirectory(Defaults()), "a temporary world"); }
  base::FilePath Config() const { return dir.GetPath().Append("home").Append(".config").Append("crescent"); }
  base::FilePath Defaults() const { return dir.GetPath().Append("defaults"); }
  base::FilePath Data() const { return dir.GetPath().Append("data"); }
  base::FilePath Store() const { return Data().Append(config::kHistoryFolderName); }
  ConfigServiceOptions Options() const {
    ConfigServiceOptions options;
    options.config_folder = Config();
    options.defaults_folder = Defaults();
    options.history_data_folder = Data();
    options.debounce = base::Hours(1);  // a test says when the files are read, so that what it changes together is one change
    return options;
  }
  void Put(const std::string& name, const std::string& text) const { Write(Config().Append(name), text); }

  base::ScopedTempDir dir;
};

// Until no task of the thread pool is left. The pool answers on a thread of its own: the answer is posted back here, and what it sets lives as long as the answer does.
void WaitForFiles() {
  using Idle = base::RefCountedData<bool>;
  auto idle = base::MakeRefCounted<Idle>(false);
  base::ThreadPoolInstance::Get()->FlushAsyncForTesting(base::BindPostTaskToCurrentDefault(base::BindOnce([](scoped_refptr<Idle> idle) { idle->data = true; }, idle)));
  Check(WaitUntil([&] { return idle->data; }), "the work on files ends");
}

// One run of the browser: the service from its start to its end.
struct Run {
  explicit Run(ConfigServiceOptions options, bool recorded = true) : service(std::make_unique<ConfigService>(std::move(options))) {
    service->Start();
    ReadNow();
    Check(!service->keeps_history() || (service->history_state() != nullptr) == recorded, "the start is recorded");
  }
  ~Run() { End(); }
  void End() {
    if (!service) return;
    service.reset();
    WaitForFiles();
  }
  // What is on the disk is read and recorded, and this thread has been told.
  void ReadNow() {
    bool done = false;
    service->ReloadAllThen(base::BindLambdaForTesting([&] { done = true; }));
    Check(WaitUntil([&] { return done; }), "the files are read");
  }
  // Runs `work` on the sequence of the config files, as theme sync and an approval do.
  void OnFiles(base::OnceClosure work) {
    bool done = false;
    service->file_runner()->PostTaskAndReply(FROM_HERE, std::move(work), base::BindLambdaForTesting([&] { done = true; }));
    Check(WaitUntil([&] { return done; }), "the work on the file sequence ends");
  }
  std::unique_ptr<ConfigUndo> Plan(uint64_t n, bool back_to_before) {
    std::unique_ptr<ConfigUndo> undo;
    service->PlanUndo(n, back_to_before, base::BindLambdaForTesting([&](std::unique_ptr<ConfigUndo> planned) { undo = std::move(planned); }));
    Check(WaitUntil([&] { return !!undo; }), "an undo is planned");
    return undo;
  }
  std::string CarryOut(std::unique_ptr<ConfigUndo> undo, std::vector<std::string>* lines = nullptr) {
    std::optional<std::string> summary;
    service->CarryOutUndo(std::move(undo), base::BindLambdaForTesting([&](ConfigUndoResult result) {
                            if (lines) *lines = result.lines;
                            summary = result.summary;
                          }));
    Check(WaitUntil([&] { return summary.has_value(); }), "an undo is carried out");
    return summary.value_or("");
  }
  std::unique_ptr<ConfigService> service;
};

std::vector<config::HistoryRow> Rows(const World& world) {
  ConfigHistoryRows read = crescent::ReadConfigHistoryRows(world.Data(), 50);
  Check(read.problem.empty(), "the history reads: " + read.problem);
  return std::move(read.rows);
}
// "settings.toml by Settings; ..." of the newest `count` changes, the newest first.
std::string Newest(const World& world, size_t count) {
  std::string out;
  for (const config::HistoryRow& row : Rows(world)) {
    if (count-- == 0) break;
    out += (out.empty() ? "" : "; ") + row.files + " by " + row.source;
  }
  return out;
}
void Is(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + "\n  got:  " + got + "\n  want: " + want); }

void WriteValue(Run& run, const std::string& file, config::Path path, config::Value value, crescent::ConfigWriter writer = crescent::ConfigWriter::kSettings) {
  std::optional<bool> ok;
  run.service->WriteValue(file, std::move(path), std::move(value), base::BindLambdaForTesting([&](crescent::ConfigWriteResult result) { ok = result.ok(); }), writer);
  Check(WaitUntil([&] { return ok.has_value(); }) && ok.value_or(false), "a value is written");
}

// ---- What is recorded, and under whose name ----

void Sources() {
  World w;
  w.Put("settings.toml", "[appearance]\ncompact = true\n");
  Write(w.Defaults().Append("rules.toml"), "# Crescent's defaults\n\n# an example\n");
  {
    Run run(w.Options());
    Is(Newest(w, 9), "", "the first look is no change");
    Check(base::PathExists(w.Store().Append(config::kHistoryIndexName)), "the history is in the data folder");
    Check(Tree(w.Config()).size() == 1, "recording writes nothing in the config folder");

    w.Put("menus.toml", "# mine\n");
    run.ReadNow();
    Is(Newest(w, 9), "menus.toml by a file edit", "an edit");

    WriteValue(run, "settings.toml", {"appearance", "compact"}, config::Value::MakeBool(false));
    Is(Newest(w, 1), "settings.toml by Settings", "a switch in Settings");
    WriteValue(run, "settings.toml", {"sidebar", "side"}, config::Value::MakeString("right"), crescent::ConfigWriter::kUpdate);
    Is(Newest(w, 1), "settings.toml by update", "a step of a new version");

    std::optional<crescent::ConfigExampleResult> copied;
    run.service->CopyExample("rules.toml", base::BindLambdaForTesting([&](crescent::ConfigExampleResult result) { copied = std::move(result); }));
    Check(WaitUntil([&] { return copied.has_value(); }) && copied->status == crescent::ConfigExampleResult::Status::kDone, "an example is copied");
    Is(Newest(w, 1), "rules.toml by Settings", "Copy example");
    w.Put("rules.toml", "# other\n");
    run.ReadNow();
    std::optional<crescent::ConfigExampleResult> reset;
    run.service->ResetFile("rules.toml", base::BindLambdaForTesting([&](crescent::ConfigExampleResult result) { reset = std::move(result); }));
    Check(WaitUntil([&] { return reset.has_value(); }) && reset->status == crescent::ConfigExampleResult::Status::kDone, "a file is reset");
    Is(Newest(w, 2), "rules.toml by Settings; rules.toml by a file edit", "Reset");

    // The same file at the same time: an edit that comes after a write of Settings is an edit.
    WriteValue(run, "settings.toml", {"appearance", "compact"}, config::Value::MakeBool(true));
    w.Put("settings.toml", Read(w.Config().Append("settings.toml")) + "# by hand\n");
    run.ReadNow();
    Is(Newest(w, 2), "settings.toml by a file edit; settings.toml by Settings", "an edit after a write");
  }
  w.Put("menus.toml", "# while it was closed\n");
  {
    Run run(w.Options());
    Is(Newest(w, 1), "menus.toml by while Crescent was closed", "a change while no browser ran");
    const size_t before = Rows(w).size();
    run.ReadNow();
    Check(Rows(w).size() == before, "it is listed once");
  }
}

// A write that is refused leaves no note: the editor's save that was in its way is an edit, also when it holds what Settings wanted to write.
void ARefusedWrite() {
  World w;
  w.Put("settings.toml", "[appearance]\ncompact = true\n");
  const base::FilePath file = w.Config().Append("settings.toml");
  ConfigServiceOptions options = w.Options();
  options.before_replace_for_testing = base::BindLambdaForTesting([&](int phase) {
    if (phase == 2) Write(file, "[appearance]\ncompact = false\n");
  });
  Run run(std::move(options));
  std::optional<bool> ok;
  run.service->WriteValue("settings.toml", {"appearance", "compact"}, config::Value::MakeBool(false),
                          base::BindLambdaForTesting([&](crescent::ConfigWriteResult result) { ok = result.ok(); }));
  Check(WaitUntil([&] { return ok.has_value(); }) && !ok.value_or(true), "the write stops at the editor's save");
  run.ReadNow();
  Is(Newest(w, 9), "settings.toml by a file edit", "and what is there is the editor's");
}

void Migrations() {
  World w;
  w.Put("settings.toml", "[appearance]\ncompact = true\n");
  { Run run(w.Options()); }
  w.Put("settings.toml", "[sidebar]\nwidth = 9\n");
  ConfigServiceOptions options = w.Options();
  options.migration_markers = w.Data().Append("config-migrations");
  base::CreateDirectory(w.Defaults().Append("migrations"));
  Check(ConfigService::RunMigrations(options).empty() && Newest(w, 9).empty(), "with no migration to run, the start records nothing yet");
  Write(w.Defaults().Append("migrations").Append("20270202000000-width.toml"), "file = \"settings.toml\"\n[[rename]]\nfrom = \"sidebar.width\"\nto = \"sidebar.breadth\"\n");
  const std::map<std::string, std::string> store = Tree(w.Store());
  options.migrations = ConfigService::RunMigrations(options, &options.migrated_texts, &options.migrated_folder);
  Check(options.migrations.size() == 1 && options.migrated_texts.size() == 1 && options.migrated_texts["settings.toml"].first == "[sidebar]\nwidth = 9\n" &&
            options.migrated_texts["settings.toml"].second == Read(w.Config().Append("settings.toml")),
        "one migration ran, and hands over what it read and wrote");
  Check(Tree(w.Store()) == store, "on the thread of the start nothing is recorded, looked at or written");
  Run run(std::move(options));
  Is(Newest(w, 9), "settings.toml by update; settings.toml by while Crescent was closed", "what changed while closed, and what the migration did");
  const std::vector<config::HistoryRow> rows = Rows(w);
  run.ReadNow();
  Check(Rows(w).size() == rows.size(), "nothing is added after that");
  std::unique_ptr<ConfigUndo> undo = run.Plan(rows.front().n, false);
  Check(undo->plan.steps.size() == 1 && undo->plan.steps.front().text == "[sidebar]\nwidth = 9\n", "to undo the update brings back the text from before it, and not the one before that");
}

// The first record after a migration fails: the text from before is not lost, and is written down first when it goes again.
void AMigrationThatIsRecordedLater() {
  World w;
  w.Put("settings.toml", "[sidebar]\nwidth = 9\n");
  ConfigServiceOptions options = w.Options();
  options.migration_markers = w.Data().Append("config-migrations");
  base::CreateDirectory(options.migration_markers);
  Write(w.Defaults().Append("migrations").Append("20270202000000-width.toml"), "file = \"settings.toml\"\n[[rename]]\nfrom = \"sidebar.width\"\nto = \"sidebar.breadth\"\n");
  options.migrations = ConfigService::RunMigrations(options, &options.migrated_texts, &options.migrated_folder);
  Write(w.Store(), "a file in the place of the store");
  Run run(std::move(options));
  Check(!run.service->history_state()->recorded, "the first record fails");
  Check(base::DeleteFile(w.Store()), "and nothing is in the way any more");
  run.ReadNow();
  Is(Newest(w, 9), "settings.toml by update", "what the migration did is listed as its change");
  std::unique_ptr<ConfigUndo> undo = run.Plan(Rows(w).front().n, false);
  Check(undo->plan.steps.size() == 1 && undo->plan.steps.front().text == "[sidebar]\nwidth = 9\n", "with the text from before it");
}

// Theme sync and an approval write files themselves, on the same sequence.
void WritersBesideTheService() {
  World w;
  w.Put("themes/dusk/crescent.toml", "name = \"Dusk\"\n");
  w.Put("themes/dusk/colors.toml", "# old\n");
  Run run(w.Options());
  const base::FilePath theme = w.Config().Append("themes/dusk");
  run.OnFiles(base::BindLambdaForTesting([&] {
    const std::vector<std::string> noted =
        crescent::NoteConfigReplace("themes/dusk", {{"themes/dusk/crescent.toml", "name = \"Dawn\"\n"}}, config::HistorySource::kSync);
    Check(noted.size() == 2, "a note for the file that is written and for the one that goes");
    Write(theme.Append("crescent.toml"), "name = \"Dawn\"\n");
    base::DeleteFile(theme.Append("colors.toml"));
  }));
  run.ReadNow();
  Is(Newest(w, 9), "1 theme by sync", "what sync wrote");

  run.OnFiles(base::BindLambdaForTesting([&] {
    crescent::DropConfigNotes(crescent::NoteConfigWrite("themes/dusk/crescent.toml", std::string("name = \"Noon\"\n"), config::HistorySource::kSync));
    Check(crescent::NoteConfigWrite("themes/dusk/colors.toml", std::nullopt, config::HistorySource::kSync).empty(), "no note for a file that is not there and goes");
  }));
  Write(theme.Append("crescent.toml"), "name = \"Noon\"\n");
  run.ReadNow();
  Is(Newest(w, 1), "1 theme by a file edit", "a note that was taken back");

  run.OnFiles(base::BindLambdaForTesting([&] {
    Write(w.Config().Append("mods/one/mod.toml"), "name = \"One\"\n");
    crescent::NoteConfigMod("one", config::HistorySource::kApproval);
  }));
  run.ReadNow();
  Is(Newest(w, 1), "1 mod by approval", "an approved mod");
  Check(crescent::NoteConfigWrite("settings.toml", std::string("x"), config::HistorySource::kSync).empty(), "on another sequence nothing is noted");

  // What a link leads to is not the config folder's, and a folder with more in it than anybody has is not read to its end.
  Write(w.dir.GetPath().Append("away").Append("mine.toml"), "# mine\n");
  Check(base::CreateSymbolicLink(w.dir.GetPath().Append("away"), theme.Append("below")) && base::CreateSymbolicLink(theme, w.Config().Append("themes/linked")), "links");
  for (int i = 0; i < 4000; ++i) base::CreateDirectory(w.Config().Append("scripts/many").Append("folder" + std::to_string(i)));
  for (int i = 0; i < 4000; ++i) Write(w.Config().Append("scripts/many/folder0").Append("file" + std::to_string(i)), "");
  run.OnFiles(base::BindLambdaForTesting([&] {
    const auto going = [](const std::string& path) { return crescent::NoteConfigReplace(path, {}, config::HistorySource::kSync); };
    Check(going("themes/dusk") == std::vector<std::string>{"themes/dusk/crescent.toml"}, "a link in a theme is not followed");
    Check(going("themes/linked").empty() && going("themes/linked/crescent.toml").empty(), "nor one in the place of a theme, or above a file");
    Check(going("scripts/many").size() == crescent::kMaxNotedEntries - 4001, "every name that is listed counts");
  }));
}

// ---- Undo ----

void Undo() {
  World w;
  w.Put("rules.toml", "# one\n");
  w.Put("menus.toml", "# one\n");
  w.Put("hooks/startup", "#!/bin/sh\necho one\n");
  Run run(w.Options());
  w.Put("rules.toml", "# two\n");
  w.Put("downloads.toml", "# new\n");
  Check(base::DeleteFile(w.Config().Append("hooks/startup")), "the hook goes");
  run.ReadNow();
  const uint64_t n = Rows(w).front().n;

  const std::map<std::string, std::string> before = Tree(w.Config());
  std::unique_ptr<ConfigUndo> undo = run.Plan(n, /*back_to_before=*/false);
  Check(undo->problem.empty() && undo->view.changes == 3 && undo->view.marked == 1 && undo->view.running.size() == 1 && undo->view.running.front().heading.starts_with("hooks/startup"),
        "what an undo would do, with what can run apart: " + undo->problem);
  Check(Tree(w.Config()) == before, "to plan changes nothing");

  std::vector<std::string> lines;
  Is(run.CarryOut(std::move(undo), &lines), "2 files put back, 1 file removed.", "the undo says what it did");
  Is(Read(w.Config().Append("rules.toml")), "# one\n", "the older version is back");
  Check(!base::PathExists(w.Config().Append("downloads.toml")), "the new file is gone");
  int mode = 0;
  Check(Read(w.Config().Append("hooks/startup")) == "#!/bin/sh\necho one\n" && base::GetPosixFilePermissions(w.Config().Append("hooks/startup"), &mode) && (mode & 0111) == 0,
        "a hook that comes back has no right to run");
  size_t kept = 0;
  for (const auto& [name, text] : Tree(w.Config())) kept += name.starts_with("config-backups/replaced/") && (text == "# two\n" || text == "# new\n");
  Check(kept == 2 && std::ranges::any_of(lines, [](const std::string& line) { return line.find("config-backups/replaced/rules.toml/") != std::string::npos; }),
        "the files that were there are kept, and it says where");
  Is(Newest(w, 1), "downloads.toml, rules.toml, 1 hook by undo", "an undo is a change");

  // It can be undone itself.
  Is(run.CarryOut(run.Plan(Rows(w).front().n, false)), "2 files put back, 1 file removed.", "the undo of an undo");
  Is(Read(w.Config().Append("rules.toml")), "# two\n", "and the newer version is back");
}

// What was edited after the plan was shown is not touched: the person agreed to something else.
void AnEditAfterThePlan() {
  World w;
  w.Put("rules.toml", "# one\n");
  Run run(w.Options());
  w.Put("rules.toml", "# two\n");
  run.ReadNow();
  std::unique_ptr<ConfigUndo> undo = run.Plan(Rows(w).front().n, false);
  Check(undo->view.changes == 1, "one file would go back");
  w.Put("rules.toml", "# three\n");
  std::vector<std::string> lines;
  Is(run.CarryOut(std::move(undo), &lines), "1 file left as it is.", "it is left");
  Check(Read(w.Config().Append("rules.toml")) == "# three\n" && lines.size() == 1, "with its bytes, and with a sentence");
  Is(Newest(w, 1), "rules.toml by a file edit", "and the edit is an edit");
}

void BackToBefore() {
  World w;
  w.Put("rules.toml", "# one\n");
  w.Put("menus.toml", "# one\n");
  Run run(w.Options());
  w.Put("rules.toml", "# two\n");
  run.ReadNow();
  const uint64_t n = Rows(w).front().n;
  w.Put("menus.toml", "# two\n");
  run.ReadNow();
  w.Put("rules.toml", "# three\n");  // not read yet: the plan records it first
  std::unique_ptr<ConfigUndo> undo = run.Plan(n, /*back_to_before=*/true);
  Check(undo->view.changes == 2, "both files would go back");
  Is(run.CarryOut(std::move(undo)), "2 files put back.", "go back to before");
  Check(Read(w.Config().Append("rules.toml")) == "# one\n" && Read(w.Config().Append("menus.toml")) == "# one\n", "as it was before");
  Is(Newest(w, 2), "menus.toml, rules.toml by undo; rules.toml by a file edit", "nothing was put over an edit that was not recorded");
  Check(!run.Plan(n + 100, true)->problem.empty(), "a change that is not there says so");
}

// What was planned from a history that is not this one any more, or that takes nothing more, is not carried out.
void AHistoryThatIsGone() {
  const auto planned = [](World& w, Run& run) {
    w.Put("rules.toml", "# two\n");
    run.ReadNow();
    std::unique_ptr<ConfigUndo> undo = run.Plan(Rows(w).front().n, false);
    Check(undo->view.changes == 1, "one file would go back");
    return undo;
  };
  const auto refused = [](World& w, Run& run, std::unique_ptr<ConfigUndo> undo, const std::string& why, const std::string& what) {
    const std::map<std::string, std::string> before = Tree(w.Config());
    std::vector<std::string> lines;
    const std::string said = run.CarryOut(std::move(undo), &lines);
    Check(said.starts_with("Nothing was changed: " + why) && lines.empty(), what + ": it says so: " + said);
    Check(Tree(w.Config()) == before, what + ": nothing is written, not even a folder for copies");
  };
  {
    World w;
    w.Put("rules.toml", "# one\n");
    Run run(w.Options());
    std::unique_ptr<ConfigUndo> undo = planned(w, run);
    const int forgets = run.service->history_forgets();
    int told = 0;
    const auto subscription = run.service->SubscribeToHistory(base::BindLambdaForTesting([&] { told += run.service->history_forgets() > forgets; }));
    run.service->ForgetHistory(base::DoNothing());
    Check(told == 1, "every window hears of Forget at once, and closes what it asks");
    Check(run.service->history_forgetting(), "and shows nothing of the history until it is done");
    refused(w, run, std::move(undo), "Forget history was asked for since this undo was shown", "after Forget");
    Check(!run.service->history_forgetting(), "which it is");
  }
  {
    // Nothing could be forgotten: something is where the mark goes. The change is still there, and the plan is refused all the same.
    World w;
    w.Put("rules.toml", "# one\n");
    Run run(w.Options());
    std::unique_ptr<ConfigUndo> undo = planned(w, run);
    const base::FilePath mark = w.Store().Append(config::kHistoryForgetMark);
    Write(mark.Append("x"), "");
    std::optional<std::string> why;
    bool forgetting = true;
    run.service->ForgetHistory(base::BindLambdaForTesting([&](std::string said) {
      why = std::move(said);
      forgetting = run.service->history_forgetting();
    }));
    Check(WaitUntil([&] { return why.has_value(); }) && !why.value_or("").empty() && !forgetting, "it says why nothing is forgotten");
    Check(base::DeletePathRecursively(mark) && Rows(w).size() == 1, "the change is still there");
    refused(w, run, std::move(undo), "Forget history was asked for since this undo was shown", "after a Forget in vain");
  }
  {
    // The data folder is another one by now: the lock that this browser has is not that one's.
    World w;
    w.Put("rules.toml", "# one\n");
    Run run(w.Options());
    std::unique_ptr<ConfigUndo> undo = planned(w, run);
    const base::FilePath old = w.dir.GetPath().Append("old");
    Check(base::Move(w.Data(), old) && base::CopyDirectory(old, w.Data(), /*recursive=*/true), "another data folder");
    const std::map<std::string, std::string> store = Tree(w.Store());
    refused(w, run, std::move(undo), "changes are not being recorded: Crescent's data folder is not the one that was there", "another data folder");
    std::optional<std::string> why;
    run.service->ForgetHistory(base::BindLambdaForTesting([&](std::string said) { why = std::move(said); }));
    Check(WaitUntil([&] { return why.has_value(); }) && !why.value_or("").empty() && Tree(w.Store()) == store, "it is not touched");
    Check(!run.service->history_state()->recorded, "and Settings says so");
  }
  {
    // The undo goes, and cannot be written down: the version that comes back is not kept any more, and something is in its place.
    World w;
    w.Put("rules.toml", "# one\n");
    Run run(w.Options());
    std::unique_ptr<ConfigUndo> undo = planned(w, run);
    const base::FilePath object = w.Store().Append(config::kHistoryObjectsName).Append(config::Sha256Hex("# one\n"));
    Check(base::DeleteFile(object), "the kept version");
    Write(object.Append("x"), "");
    std::vector<std::string> lines;
    Is(run.CarryOut(std::move(undo), &lines), "1 file put back.", "an undo that is not recorded");
    Check(lines.size() == 2 && lines[0].starts_with("This undo could not be written into the history") && lines[1].find("config-backups/replaced/rules.toml/") != std::string::npos,
          "it says so, and where the file is that was there");
  }
  {
    // The same change in another store: a copy that somebody put there.
    World w;
    w.Put("rules.toml", "# one\n");
    Run run(w.Options());
    std::unique_ptr<ConfigUndo> undo = planned(w, run);
    Check(base::CopyDirectory(w.Store(), w.Data().Append("copy"), /*recursive=*/true) && base::DeletePathRecursively(w.Store()) && base::Move(w.Data().Append("copy"), w.Store()), "another store");
    refused(w, run, std::move(undo), "this change is not in the history any more", "another store");
  }
  {
    World w;
    w.Put("rules.toml", "# one\n");
    Run run(w.Options());
    std::unique_ptr<ConfigUndo> undo = planned(w, run);
    Write(w.Store().Append(config::kHistoryIndexName), "{\n{\n{\n");
    refused(w, run, std::move(undo), "this change is not in the history any more", "a damaged store");
  }
  {
    // The config folder is a link, and leads to another folder by now, with the same files in it.
    World w;
    w.Put("rules.toml", "# one\n");
    const base::FilePath first = w.dir.GetPath().Append("first"), second = w.dir.GetPath().Append("second");
    Check(base::Move(w.Config(), first) && base::CreateSymbolicLink(first, w.Config()), "a link");
    Run run(w.Options());
    const config::HistoryRead read = config::ReadHistory(w.Data().value());
    Check(read.index.folder() == base::MakeAbsoluteFilePath(first).value(), "the history knows the folder by its real path: " + read.index.folder());
    std::unique_ptr<ConfigUndo> undo = planned(w, run);
    Check(base::CopyDirectory(first, second, /*recursive=*/true) && base::DeleteFile(w.Config()) && base::CreateSymbolicLink(second, w.Config()), "a link to another folder");
    refused(w, run, std::move(undo), "the config folder is another one now", "a link that leads elsewhere");
    Check(Read(second.Append("rules.toml")) == "# two\n" && Read(first.Append("rules.toml")) == "# two\n", "neither folder is written");
    Check(Rows(w).empty(), "and the other folder has a history of its own");
  }
  {
    // The same folder by other spellings, where this disk has them: another case, and the path behind a firmlink of macOS.
    World w;
    w.Put("rules.toml", "# one\n");
    { Run run(w.Options()); }
    const std::string folder = config::ReadHistory(w.Data().value()).index.folder();
    const std::string identity = crescent::fs::FolderIdentity(w.Config().value());
    size_t changes = 0;
    for (const base::FilePath& spelling : {w.dir.GetPath().Append("HOME").Append(".Config").Append("Crescent"), base::FilePath("/System/Volumes/Data" + folder)}) {
      if (crescent::fs::FolderIdentity(spelling.value()) != identity) continue;
      w.Put("rules.toml", "# " + spelling.value() + "\n");
      ConfigServiceOptions options = w.Options();
      options.config_folder = spelling;
      Run run(std::move(options));
      Check(Rows(w).size() == ++changes && config::ReadHistory(w.Data().value()).index.folder() == folder, "another spelling of the folder goes on with its history: " + spelling.value());
    }
  }
  if (geteuid() == 0) return;  // who may write everything
  World w;
  w.Put("rules.toml", "# one\n");
  Run run(w.Options());
  std::unique_ptr<ConfigUndo> undo = planned(w, run);
  const base::FilePath index = w.Store().Append(config::kHistoryIndexName);
  Check(base::SetPosixFilePermissions(index, 0400), "the index takes nothing more");
  refused(w, run, std::move(undo), "the change could not be recorded", "a store that cannot be written");
  Check(base::SetPosixFilePermissions(index, 0600), "and now it does");
  Is(run.CarryOut(run.Plan(Rows(w).front().n, false)), "1 file put back.", "then an undo goes");
}

// Another program has the data folder, as `crescent config restore` does for a moment: nothing is recorded, undone or forgotten, no write waits, and the start is recorded once it is let go.
void ALockedDataFolder() {
  World w;
  w.Put("rules.toml", "# one\n");
  w.Put("settings.toml", "[appearance]\ncompact = true\n");
  { Run run(w.Options()); }
  const std::map<std::string, std::string> store = Tree(w.Store());
  crescent::fs::OpenResult opened = crescent::fs::OpenResult::kFailed;
  const auto lock = [&] {
    crescent::fs::Folder data = crescent::fs::Folder::Open(w.Data().value(), &opened);
    Check(data.ok() && data.TryLock() == 0, "nobody has the data folder when no browser runs");
    return data;
  };
  {
    crescent::fs::Folder other = lock();
    w.Put("rules.toml", "# two\n");
    Run run(w.Options(), /*recorded=*/false);
    WriteValue(run, "settings.toml", {"appearance", "compact"}, config::Value::MakeBool(false));
    Check(Tree(w.Store()) == store && !run.service->history_state(), "a write goes, nothing is recorded, and nothing is said yet");
    Check(run.Plan(1, false)->problem.find("another program") != std::string::npos, "an undo says why not");
    std::optional<std::string> why;
    run.service->ForgetHistory(base::BindLambdaForTesting([&](std::string said) { why = std::move(said); }));
    Check(WaitUntil([&] { return why.has_value(); }) && why.value_or("").find("another program") != std::string::npos && Tree(w.Store()) == store, "and so does Forget: " + why.value_or(""));
    other = crescent::fs::Folder();
    Check(WaitUntil([&] { return run.service->history_state() && run.service->history_state()->recorded; }), "let go, it is recorded by itself");
    Is(Newest(w, 9), "settings.toml by Settings; rules.toml by while Crescent was closed", "with who made each change");
    Check(crescent::fs::Folder::Open(w.Data().value(), &opened).TryLock() == EWOULDBLOCK, "and the browser has the lock from then on");
  }
  crescent::fs::Folder other = lock();
  Run run(w.Options(), /*recorded=*/false);
  Check(WaitUntil([&] { return run.service->history_state() != nullptr; }) && !run.service->history_state()->recorded && run.service->history_state()->why.find("another program") != std::string::npos,
        "when it stays that way, Settings can say so");
  w.Put("rules.toml", "# three\n");
  run.ReadNow();
  Check(Rows(w).size() == 2, "still nothing is recorded");
  other = crescent::fs::Folder();
  run.ReadNow();
  Check(run.service->history_state()->recorded && Rows(w).size() == 3, "the next read of the files records it");
}

// ---- Forget, and a damaged history ----

void Forget() {
  World w;
  w.Put("rules.toml", "# one\n");
  Run run(w.Options());
  w.Put("rules.toml", "# two\n");
  run.ReadNow();
  int told = 0;
  const auto subscription = run.service->SubscribeToHistory(base::BindLambdaForTesting([&] { ++told; }));
  std::optional<std::string> why;
  run.service->ForgetHistory(base::BindLambdaForTesting([&](std::string said) { why = std::move(said); }));
  Check(WaitUntil([&] { return why.has_value() && told > 0; }), "the page hears of it");
  Is(why.value_or("?"), "", "forgotten");
  Check(Rows(w).empty() && Tree(w.Store()).size() == 3, "nothing is listed, and only the version of now is kept");
  Is(Read(w.Config().Append("rules.toml")), "# two\n", "the file stays");
}

void Damaged() {
  World w;
  w.Put("rules.toml", "# one\n");
  { Run run(w.Options()); }
  Write(w.Store().Append(config::kHistoryIndexName), "{\n{\n{\n");
  {
    Run run(w.Options());
    const std::string name = run.service->TakeDamagedHistoryName();
    Check(name.starts_with(config::kHistoryDamagedPrefix) && base::PathExists(w.Data().Append(name)), "a damaged history is put aside, and named: " + name);
    run.ReadNow();
    Is(run.service->TakeDamagedHistoryName(), "", "it is said once");
    Check(run.service->history_state()->recorded, "and a new one was begun");
  }
  // Also at a start with a migration.
  Write(w.Store().Append(config::kHistoryIndexName), "{\n{\n{\n");
  ConfigServiceOptions options = w.Options();
  options.migration_markers = w.Data().Append("config-migrations");
  Write(w.Defaults().Append("migrations").Append("20270202000000-width.toml"), "file = \"settings.toml\"\n[[remove]]\nkey = \"sidebar.width\"\n");
  base::CreateDirectory(options.migration_markers);
  options.migrations = ConfigService::RunMigrations(options, &options.migrated_texts, &options.migrated_folder);
  Run run(std::move(options));
  Check(run.service->TakeDamagedHistoryName().starts_with(config::kHistoryDamagedPrefix), "and Settings hears of it");
}

// ---- The runs that keep none ----

void NoHistory() {
  const auto none = [](const std::string& what, const World& w, ConfigServiceOptions options, const base::FilePath& store) {
    Run run(std::move(options));
    w.Put("rules.toml", "# two\n");
    run.ReadNow();
    Check(!run.service->keeps_history() && !run.service->history_state(), what + ": no history is kept");
    Check(!base::PathExists(store), what + ": and nothing is written for one");
    Check(!run.Plan(1, false)->problem.empty(), what + ": an undo says so");
    run.OnFiles(base::BindLambdaForTesting(
        [&] { Check(crescent::NoteConfigWrite("rules.toml", std::string("# two\n"), config::HistorySource::kSync).empty(), what + ": a writer beside the service finds none"); }));
  };
  {
    World w;
    ConfigServiceOptions options = w.Options();
    options.may_save_themes = false;
    options.migration_markers = w.Data().Append("config-migrations");
    Write(w.Defaults().Append("migrations").Append("20270202000000-width.toml"), "file = \"settings.toml\"\n[[remove]]\nkey = \"sidebar.width\"\n");
    base::CreateDirectory(options.migration_markers);
    options.migrations = ConfigService::RunMigrations(options);
    none("a run on the person's own folder", w, std::move(options), w.Store());
  }
  {
    World w;
    ConfigServiceOptions options = w.Options();
    options.config_folder = base::FilePath();
    options.revealed_folder = w.Config();
    options.safe_mode = config::SafeModeStatus();
    options.safe_mode->on = true;
    none("safe mode", w, std::move(options), w.Store());
  }
  {
    World w;
    ConfigServiceOptions options = w.Options();
    options.history_data_folder = w.Config().Append("data");
    base::CreateDirectory(options.history_data_folder);
    const base::FilePath store = options.history_data_folder.Append(config::kHistoryFolderName);
    none("a data folder in the config folder", w, std::move(options), store);
  }
  {
    // By links: the config folder is one, to a folder with a link to the data folder's parent on the way.
    World w;
    ConfigServiceOptions options = w.Options();
    const base::FilePath outer = w.dir.GetPath().Append("outer"), alias = w.dir.GetPath().Append("alias");
    Check(base::CreateDirectory(outer.Append("deep")) && base::CreateSymbolicLink(outer.Append("deep"), alias) && base::DeletePathRecursively(w.Config()) &&
              base::CreateSymbolicLink(outer, w.Config()),
          "links");
    options.history_data_folder = alias.Append("data");  // not there yet
    const base::FilePath store = options.history_data_folder.Append(config::kHistoryFolderName);
    none("a data folder in the config folder, by links", w, std::move(options), store);
  }
  {
    // The config folder becomes such a link while the browser runs.
    World w;
    w.Put("rules.toml", "# one\n");
    Run run(w.Options());
    const std::map<std::string, std::string> store = Tree(w.Store());
    Check(run.service->keeps_history() && base::Move(w.Config(), w.dir.GetPath().Append("moved")) && base::CreateSymbolicLink(w.dir.GetPath(), w.Config()), "a link in its place");
    Write(w.dir.GetPath().Append("rules.toml"), "# two\n");
    run.ReadNow();
    Check(Tree(w.Store()) == store && !run.service->history_state()->recorded, "the store is not touched any more, and Settings can say why: " + run.service->history_state()->why);
  }
}

// ---- As the browser starts ----

// StartBrowserService with the environment and the switches of a real start. `named` is what the switch or the variable gives, `own_data` is --user-data-dir.
struct Start {
  Start(const World& w, const base::FilePath& data, const base::FilePath& by_switch, const base::FilePath& by_environment, bool own_data) : environment(base::Environment::Create()) {
    base::CommandLine* const line = base::CommandLine::ForCurrentProcess();
    environment->SetVar("HOME", w.dir.GetPath().Append("home").value());
    environment->UnSetVar("XDG_CONFIG_HOME");
    environment->UnSetVar("XDG_STATE_HOME");
    if (!by_environment.empty()) environment->SetVar(crescent::kConfigDirEnvironment, by_environment.value());
    if (!by_switch.empty()) line->AppendSwitchPath(crescent::kConfigDirSwitch, by_switch);
    if (own_data) line->AppendSwitchPath("user-data-dir", data);
    ConfigService::SetDefaultsFolderForTesting(w.Defaults());
    crescent::FileSettings::Get().ResetForTesting();
    crescent::LinkFileRoutes::Get().ResetForTesting();
    ConfigService::StartBrowserService(data);
    ConfigService* const service = ConfigService::Get();
    Check(service && WaitUntil([&] { return service->loaded() && (!service->keeps_history() || service->history_state()); }), "the browser's service starts");
    keeps = service && service->keeps_history();
  }
  ~Start() {
    ConfigService::StopBrowserService();
    WaitForFiles();
    ConfigService::SetDefaultsFolderForTesting(base::FilePath());
    environment->UnSetVar(crescent::kConfigDirEnvironment);
    base::CommandLine::ForCurrentProcess()->RemoveSwitch(crescent::kConfigDirSwitch);
    base::CommandLine::ForCurrentProcess()->RemoveSwitch("user-data-dir");
  }
  std::unique_ptr<base::Environment> environment;
  bool keeps = false;
};

void AsTheBrowserStarts() {
  const base::FilePath none;
  const auto has_store = [](const base::FilePath& data) { return base::PathExists(data.Append(config::kHistoryFolderName)); };
  {
    // The person's own browser, with a migration.
    World w;
    w.Put("settings.toml", "[sidebar]\nwidth = 9\n");
    Write(w.Defaults().Append("migrations").Append("20270202000000-width.toml"), "file = \"settings.toml\"\n[[rename]]\nfrom = \"sidebar.width\"\nto = \"sidebar.breadth\"\n");
    {
      const Start start(w, w.Data(), none, none, /*own_data=*/false);
      Check(start.keeps && has_store(w.Data()), "the person's own browser keeps a history");
    }
    Is(Newest(w, 9), "settings.toml by update", "and lists what its migration did");
  }
  for (const bool variable : {false, true}) {
    World w;
    const base::FilePath other = w.dir.GetPath().Append("other");
    Write(other.Append("rules.toml"), "# one\n");
    const Start start(w, w.Data(), variable ? none : other, variable ? other : none, /*own_data=*/true);
    Check(start.keeps && has_store(w.Data()), std::string("a run with both folders of its own keeps one, named by the ") + (variable ? "variable" : "switch"));
  }
  // A run with a data folder of its own on the person's config folder: as it is, named, behind a link, in the variable, and not there yet.
  for (const std::string how : {"by default", "by the switch", "by a link in the switch", "by the variable", "by a link in the variable", "that is still to be made"}) {
    World w;
    const base::FilePath link = w.dir.GetPath().Append("link");
    Check(base::CreateSymbolicLink(w.Config().DirName(), link), "a link");
    if (how == "that is still to be made") Check(base::DeletePathRecursively(w.Config()), "no config folder");
    const base::FilePath linked = link.Append(w.Config().BaseName());
    const base::FilePath named = how.find("link") != std::string::npos || how == "that is still to be made" ? linked : how == "by default" ? none : w.Config();
    const bool variable = how.find("variable") != std::string::npos;
    const Start start(w, w.Data(), variable ? none : named, variable ? named : none, /*own_data=*/true);
    Check(!start.keeps && !has_store(w.Data()), "a run with another data folder on the person's config folder keeps none: " + how);
  }
  {
    // The link of such a run leads to a folder of its own at first, and to the person's later.
    World w;
    w.Put("rules.toml", "# the person's\n");
    const base::FilePath other = w.dir.GetPath().Append("other"), link = w.dir.GetPath().Append("link");
    Write(other.Append("rules.toml"), "# one\n");
    Check(base::CreateSymbolicLink(other, link), "a link");
    const Start start(w, w.Data(), link, none, /*own_data=*/true);
    Check(start.keeps && has_store(w.Data()), "a run with both folders of its own, by a link");
    const std::map<std::string, std::string> store = Tree(w.Store());
    Check(base::DeleteFile(link) && base::CreateSymbolicLink(w.Config(), link), "it leads to the person's folder");
    bool done = false;
    ConfigService::Get()->ReloadAllThen(base::BindLambdaForTesting([&] { done = true; }));
    Check(WaitUntil([&] { return done; }) && Tree(w.Store()) == store && !ConfigService::Get()->history_state()->recorded, "nothing of that folder is recorded, and Settings can say why");
  }
  {
    // The config folder is a link to a folder with the data folder inside.
    World w;
    const base::FilePath outer = w.dir.GetPath().Append("outer"), link = w.dir.GetPath().Append("link");
    Check(base::CreateDirectory(outer.Append("data")) && base::CreateSymbolicLink(outer, link), "a link");
    const Start start(w, outer.Append("data"), link, none, /*own_data=*/true);
    Check(!start.keeps && !has_store(outer.Append("data")), "a config folder that is a link to a folder with the data folder inside");
  }
}

}  // namespace

int main(int argc, char** argv) {
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(300));
    std::cerr << "FAIL the smoke did not finish in 300 seconds (a hang)" << std::endl;
    _exit(3);
  }).detach();
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  // Never the person's own Omarchy folder (config_service.h).
  base::CommandLine::ForCurrentProcess()->AppendSwitchASCII(crescent::kOmarchyStateDirSwitch, "/nonexistent/omarchy");
  TestTimeouts::Initialize();
  base::test::TaskEnvironment task_environment;
  Sources();
  ARefusedWrite();
  Migrations();
  AMigrationThatIsRecordedLater();
  WritersBesideTheService();
  Undo();
  AnEditAfterThePlan();
  BackToBefore();
  AHistoryThatIsGone();
  ALockedDataFolder();
  Forget();
  Damaged();
  NoHistory();
  AsTheBrowserStarts();
  std::cout << "config history: " << g_checks << " checks, " << g_failures << " failures" << std::endl;
  return g_failures == 0 ? 0 : 1;
}
