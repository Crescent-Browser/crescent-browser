// Copyright 2026 Crescent Authors. MIT License.
// Entry sync's access to the config folder (config_entries.h) through the real config service, its file sequence and a real file system:
//   * a change that arrives is written and nothing else of the file changes, the old file is in config-backups/ and "<file>.bak" is not touched, and the service has read the file again
//     by the time it answers; a first entry makes the folder and the file;
//   * a write of Settings' between the read and the write is kept, and the next pass has both;
//   * a link, a hard link, a linked folder, a run that may not change the person's files, a safe-mode start and a file that does not sync are left alone, with a reason;
//   * a write that was cut short is settled before anything is read, also when the folder is gone; of two saves neither is lost, the one that is not in place is in config-backups/saves/;
//   * the file that was replaced is in config-backups/replaced/, the very one, so an editor that has it open loses nothing;
//   * a plan is not written into another folder that has taken the path, also with the same file in it;
//   * notes that are missing or old, by the caller's checkpoint, make every difference a question, and nothing is done with them before the rows are known;
//   * the notes that count are the ones on the disk: a read that is queued before the answer to a write has them as that write left them, a plan from older ones is not written, and notes
//     that cannot be used stop everything;
//   * the nine settings that sync arrive with a mode on, in a real reload: no hook and no template runs, and appearance.mode runs both.
// What the core does with files at every stop and failure is entry_files_test.cc's. Everything lives in temporary folders, with a HOME of its own.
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
#include "base/containers/span.h"
#include "base/environment.h"
#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/raw_ptr.h"
#include "base/run_loop.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool/thread_pool_instance.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/time/time.h"
#include "base/values.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/pref_service_factory.h"
#include "components/prefs/testing_pref_store.h"
#include "crescent/config_entries.h"
#include "crescent/config_service.h"
#include "crescent/file_settings.h"
#include "crescent/hook_events.h"
#include "crescent/theme_test_support.h"
#include "crescent/themed_service.h"
#include "crescent/workspace_prefs.h"
#include <native/core/config/canonical_json.h>
#include <native/core/config/hooks.h>
#include <native/core/config/places.h>
#include <native/core/config/settings_map.h>
#include <native/core/sync/providers/openssl_crypto.h>

namespace {

using crescent::ConfigEntriesKnown;
using crescent::ConfigEntriesRead;
using crescent::ConfigEntriesWritten;
using crescent::ConfigService;
using crescent::ConfigServiceOptions;
namespace config = crescent::config;
namespace sync = crescent::sync;

int g_checks = 0;
int g_failures = 0;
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

std::string Read(const base::FilePath& path) {
  std::string text;
  base::ReadFileToString(path, &text);
  return text;
}
bool Write(const base::FilePath& path, const std::string& text) { return base::CreateDirectory(path.DirName()) && base::WriteFile(path, text); }

constexpr char kFile[] = "settings.toml";
constexpr char kSize[] = "cfg.set.appearance.tab_size";
constexpr char kOld[] = "# mine\n[appearance]\ntab_size = \"compact\"  # small\n";
constexpr char kNew[] = "# mine\n[appearance]\ntab_size = \"large\"  # small\n";

std::string Version(const std::string& value) {
  const sync::providers::OpenSslCrypto provider;
  return sync::EntryVersion(sync::Crypto(provider.table()), value);
}

struct World {
  World() { Check(dir.CreateUniqueTempDir() && base::CreateDirectory(Data()), "temp dir"); }
  base::FilePath Data() const { return dir.GetPath().AppendASCII("data"); }
  base::FilePath NotesFile() const { return Data().AppendASCII("notes.json"); }
  base::FilePath Home() const { return dir.GetPath().AppendASCII("home"); }
  base::FilePath Config() const { return Home().AppendASCII(".config").AppendASCII("crescent"); }
  base::FilePath File() const { return Config().AppendASCII(kFile); }
  ConfigServiceOptions Options() const {
    ConfigServiceOptions options;
    options.config_folder = Config();
    options.home_folder = Home();
    return options;
  }
  void Start(ConfigServiceOptions options) {
    service = std::make_unique<ConfigService>(std::move(options));
    service->Start();
    Check(WaitUntil([&] { return service->loaded(); }), "the first load arrives");
  }
  // What the browser knows beside the notes: here, always what is on the disk now, unless a test sets something else.
  ConfigEntriesKnown Known() const {
    if (known) return *known;
    ConfigEntriesKnown now;
    if (const sync::EntryNotes notes = Kept(); !notes.id.empty()) now.checkpoint = sync::EntryCheckpoint{notes.id, notes.count};
    now.rows = std::vector<std::string>{kSize};
    return now;
  }
  ConfigEntriesRead ReadFile(const std::string& file = kFile) {
    std::optional<ConfigEntriesRead> got;
    service->ReadEntries(file, NotesFile(), Known(), base::BindLambdaForTesting([&](ConfigEntriesRead read) { got = std::move(read); }));
    Check(WaitUntil([&] { return got.has_value(); }), "an answer to the read arrives");
    return got.value_or(ConfigEntriesRead());
  }
  // The notes as they are on the disk; empty when there are none.
  sync::EntryNotes Kept() const {
    sync::EntryNotes notes;
    const std::string text = Read(NotesFile());
    Check(text.empty() || sync::ReadEntryNotes(text, &notes) == sync::EntryNotesRead::kOk, "the notes can be read");
    return notes;
  }
  void Keep(sync::EntryNotes notes) const {
    if (notes.id.empty()) notes.id = std::string(32, 'a');
    ++notes.count;
    Check(Write(NotesFile(), sync::WriteEntryNotes(notes)), "the notes are written");
  }
  // The plan for what was read, with these records in the vault, of which everything is known.
  std::vector<sync::EntryStep> Plan(const ConfigEntriesRead& read, const std::string& tab_size) const { return Plan(read, std::map<std::string, std::string>{{kSize, tab_size}}); }
  std::vector<sync::EntryStep> Plan(const ConfigEntriesRead& read, const std::map<std::string, std::string>& values) const {
    const sync::providers::OpenSslCrypto provider;
    sync::EntryPlanInput input;
    input.usable = read.settled && read.file.Usable();
    input.here = read.file.listing.here;
    for (const auto& [key, value] : values) {
      sync::EntryRecord record = sync::ReadEntryRow(sync::Crypto(provider.table()), key, sync::EntryRow(value).value_or(sync::Json()), "all");
      record.seq = 1;
      record.waiting.emplace();
      record.unseen.emplace();
      input.records[key] = std::move(record);
    }
    input.notes = read.notes.entries;
    return sync::PlanEntries(provider.table(), input);
  }
  ConfigEntriesWritten WriteSteps(const ConfigEntriesRead& read, std::vector<sync::EntryStep> steps, const std::string& file = kFile) {
    std::optional<ConfigEntriesWritten> got;
    service->WriteEntries(file, NotesFile(), read, std::move(steps), base::BindLambdaForTesting([&](ConfigEntriesWritten written) { got = std::move(written); }));
    Check(WaitUntil([&] { return got.has_value(); }), "an answer to the write arrives");
    return got.value_or(ConfigEntriesWritten());
  }
  // In step with the old text.
  void Agree() const {
    sync::EntryNotes agreed;
    agreed.entries[kSize] = sync::EntryNote{Version("\"compact\"")};
    Keep(std::move(agreed));
  }
  std::string TabSize() const {
    const config::Value* merged = service->merged(kFile);
    return merged ? merged->GetString({"appearance", "tab_size"}).value_or("none") : "nothing read";
  }
  // The texts below a folder of config-backups/: the copies of settings.toml, "replaced" or "saves".
  std::vector<std::string> Copies(const std::string& place = kFile) const {
    std::vector<std::string> texts;
    base::FileEnumerator all(Config().AppendASCII(sync::kConfigBackupsFolderName).AppendASCII(place), true, base::FileEnumerator::FILES);
    for (base::FilePath path = all.Next(); !path.empty(); path = all.Next()) texts.push_back(path.BaseName().AsUTF8Unsafe() + ":" + Read(path));
    return texts;
  }

  base::ScopedTempDir dir;
  std::optional<ConfigEntriesKnown> known;
  std::unique_ptr<ConfigService> service;
};

void AChangeArrives() {
  World w;
  Write(w.File(), kOld);
  Write(w.Config().AppendASCII("settings.toml.bak"), "the person's own");
  w.Agree();
  w.Start(w.Options());
  const ConfigEntriesRead read = w.ReadFile();
  Check(read.problem.empty() && read.settled && !read.notes_lost && read.file.state == sync::EntryFileState::kReady && read.file.listing.here.count(kSize) == 1, "the file is read");
  base::File editor(w.File(), base::File::FLAG_OPEN | base::File::FLAG_APPEND);
  const ConfigEntriesWritten written = w.WriteSteps(read, w.Plan(read, "\"large\""));
  Check(editor.IsValid() && editor.WriteAtCurrentPosAndCheck(base::byte_span_from_cstring("# late\n")), "an editor that had the old file open writes into it");
  Check(w.Copies("replaced") == std::vector<std::string>{std::string("settings.toml:") + kOld + "# late\n"} && written.set_aside.empty(), "and that is kept: the very file is in config-backups/replaced/");
  Check(written.problem.empty() && written.result.outcome == sync::EntryWrite::kWritten && written.result.settled, "it is written");
  Check(Read(w.File()) == kNew, "only the value changed");
  Check(w.TabSize() == "large", "the service has read it by the time it answers: " + w.TabSize());
  Check(w.Copies() == std::vector<std::string>{std::string("settings.toml:") + kOld}, "the old file is in config-backups");
  Check(Read(w.Config().AppendASCII("settings.toml.bak")) == "the person's own", "and the backup of the last change here is still that one");
  Check(written.notes == w.Kept() && written.notes.entries.at(kSize).base == Version("\"large\"") && written.notes.intents.empty(), "the base is the new version");
}

void TheFirstEntry() {
  World w;
  w.Start(w.Options());
  w.known.emplace();  // the browser has never heard of any notes
  const ConfigEntriesRead read = w.ReadFile();
  Check(read.settled && !read.notes_lost && read.notes.id.size() == 32 && read.file.state == sync::EntryFileState::kNotThere && !base::PathExists(w.Config()), "no folder is no file, and reading makes none");
  Check(w.WriteSteps(read, w.Plan(read, "\"large\"")).result.outcome == sync::EntryWrite::kWritten, "written");
  int mode = 0;
  Check(base::GetPosixFilePermissions(w.File(), &mode) && mode == 0600 && base::GetPosixFilePermissions(w.Config(), &mode) && mode == 0700, "for the person alone");
  Check(w.TabSize() == "large" && Read(w.File()).starts_with("# settings.toml"), "with Crescent's header");
}

void SettingsWritesInBetween() {
  World w;
  Write(w.File(), kOld);
  w.Agree();
  w.Start(w.Options());
  const ConfigEntriesRead read = w.ReadFile();
  std::optional<crescent::ConfigWriteResult> set;
  w.service->WriteValue(kFile, {"sidebar", "side"}, config::Value::MakeString("right"), base::BindLambdaForTesting([&](crescent::ConfigWriteResult result) { set = std::move(result); }));
  const ConfigEntriesWritten late = w.WriteSteps(read, w.Plan(read, "\"large\""));
  Check(set.has_value() && set->ok(), "the change in Settings is made first");
  Check(late.result.outcome == sync::EntryWrite::kChanged && late.result.settled && Read(w.File()).find("compact") != std::string::npos, "and is not written over");
  const ConfigEntriesRead again = w.ReadFile();
  Check(w.WriteSteps(again, w.Plan(again, "\"large\"")).result.outcome == sync::EntryWrite::kWritten, "the next pass writes");
  Check(Read(w.File()) == std::string(kNew) + "\n[sidebar]\nside = \"right\"\n", "and the file has both: " + Read(w.File()));
}

// Nothing is read as an answer, nothing is written, and there is a reason.
void LeftAlone(World& w, const std::string& name, const std::string& file = kFile) {
  const std::string before = Read(w.File());
  const ConfigEntriesRead read = w.ReadFile(file);
  Check(!read.problem.empty() && !read.settled && !read.file.Usable(), name + ": not read");
  ConfigEntriesRead forced;
  forced.file.state = sync::EntryFileState::kReady;
  forced.file.text = kOld;
  sync::EntryStep step;
  step.key = kSize;
  step.action = sync::EntryStep::Action::kTake;
  step.value = "\"large\"";
  const ConfigEntriesWritten written = w.WriteSteps(forced, {step}, file);
  Check(!written.problem.empty() && written.result.outcome != sync::EntryWrite::kWritten && Read(w.File()) == before && w.Copies().empty(), name + ": not written");
}

void WhatIsLeftAlone() {
  {
    World w;
    Write(w.Home().AppendASCII("dotfiles").AppendASCII(kFile), kOld);
    base::CreateDirectory(w.Config());
    Check(base::CreateSymbolicLink(w.Home().AppendASCII("dotfiles").AppendASCII(kFile), w.File()), "a link");
    w.Start(w.Options());
    LeftAlone(w, "a linked file");
    Check(base::IsLink(w.File()), "still a link");
  }
  {
    World w;
    Write(w.File(), kOld);
    Check(link(w.File().value().c_str(), w.Home().AppendASCII("second").value().c_str()) == 0, "a second name");
    w.Start(w.Options());
    LeftAlone(w, "a hard link");
  }
  {
    World w;
    Write(w.Home().AppendASCII("dotfiles").AppendASCII(kFile), kOld);
    base::CreateDirectory(w.Config().DirName());
    Check(base::CreateSymbolicLink(w.Home().AppendASCII("dotfiles"), w.Config()), "a linked folder");
    w.Start(w.Options());
    LeftAlone(w, "a linked config folder");
  }
  {
    World w;
    Write(w.File(), kOld);
    ConfigServiceOptions options = w.Options();
    options.may_save_themes = false;
    w.Start(std::move(options));
    LeftAlone(w, "a run with a data directory of its own");
  }
  {
    World w;
    Write(w.File(), kOld);
    ConfigServiceOptions options = w.Options();
    options.config_folder = base::FilePath();
    options.folder_error = "safe mode";
    w.Start(std::move(options));
    LeftAlone(w, "no folder");
  }
  {
    World w;
    Write(w.File(), kOld);
    w.Start(w.Options());
    LeftAlone(w, "a file whose entries do not sync", "links.toml");
  }
}

void CutShort() {
  constexpr char kBeside[] = ".crescent-tmp-0123456789abcdef";
  constexpr char kSaved[] = "# saved at the last moment\n[appearance]\ntab_size = \"compact\"\n";
  auto cut = [&](World& w) {
    w.Agree();
    sync::EntryNotes noted = w.Kept();
    noted.intents[kFile] = sync::EntryIntent{Version(kOld), Version(kNew), kBeside, {{kSize, Version("\"large\"")}}, "", "", w.Config().value()};
    w.Keep(std::move(noted));
  };
  {
    World w;
    constexpr char kLater[] = "# saved once more\n[appearance]\ntab_size = \"compact\"\n";
    Write(w.File(), kLater);
    Write(w.Config().AppendASCII(kBeside), kSaved);
    cut(w);
    w.Start(w.Options());
    const ConfigEntriesRead read = w.ReadFile();
    Check(read.settled && Read(w.File()) == kLater && !base::PathExists(w.Config().AppendASCII(kBeside)), "of two saves the one in place stays there");
    Check(w.Copies("saves") == std::vector<std::string>{std::string("settings.toml:") + kSaved} && w.Copies().empty() && read.set_aside.find("config-backups/saves/settings.toml/") != std::string::npos,
          "and the other is kept, with a reason: " + read.set_aside);
    Check(read.notes.entries.at(kSize).base == sync::kEntryUnsure, "and what differs is asked");
  }
  {
    World w;
    Write(w.File(), kNew);
    Write(w.Config().AppendASCII(kBeside), kSaved);
    cut(w);
    w.Start(w.Options());
    const ConfigEntriesRead read = w.ReadFile();
    Check(read.settled && read.file.text == kSaved && Read(w.File()) == kSaved && !base::PathExists(w.Config().AppendASCII(kBeside)), "the person's save is put back");
    Check(w.TabSize() == "compact" && w.Kept().intents.empty() && w.Copies("replaced") == std::vector<std::string>{std::string("settings.toml:") + kNew}, "and the service has read it");
  }
  {  // The folder is on a disk that is not there for a while.
    World w;
    Write(w.File(), kNew);
    Write(w.Config().AppendASCII(kBeside), kSaved);
    cut(w);
    const base::FilePath away = w.Home().AppendASCII("away");
    Check(base::Move(w.Config(), away), "the folder goes");
    w.Start(w.Options());
    const sync::EntryNotes notes = w.Kept();
    const ConfigEntriesRead read = w.ReadFile();
    Check(!read.problem.empty() && !read.settled && !read.file.Usable() && w.Kept() == notes && notes.intents.size() == 1, "a write in a folder that is not there stays open, and that is said");
    Check(base::Move(away, w.Config()), "and it comes back");
    const ConfigEntriesRead back = w.ReadFile();
    Check(back.settled && back.file.text == kSaved && Read(w.File()) == kSaved && w.Kept().intents.empty(), "with the person's save, which is put back");
  }
  {  // Another config folder.
    World w;
    Write(w.File(), kNew);
    Write(w.Config().AppendASCII(kBeside), kSaved);
    cut(w);
    sync::EntryNotes bound = w.Kept();
    bound.config_folder = w.Config().value();
    w.Keep(std::move(bound));
    const base::FilePath other = w.Home().AppendASCII("other");
    Write(other.AppendASCII(kFile), kOld);
    const sync::EntryNotes notes = w.Kept();
    Check(!crescent::ReadConfigEntries(other, kFile, w.NotesFile(), w.Known()).settled && w.Kept() == notes, "notes of another folder are not used, and stay");
    std::vector<std::string> left_behind;
    auto bind = [&](const base::FilePath& folder) {
      return crescent::ChangeConfigEntryNotes(w.NotesFile(), w.Known().checkpoint,
                                              base::BindLambdaForTesting([&](sync::EntryNotes* now) { sync::BindEntryNotes(now, "vault", "device", folder.value(), &left_behind); }));
    };
    Check(bind(other).problem.empty() && left_behind == std::vector<std::string>{w.Config().AppendASCII(kBeside).value()}, "the person can be told where the save may be");
    const ConfigEntriesRead read = crescent::ReadConfigEntries(other, kFile, w.NotesFile(), w.Known());
    Check(read.settled && read.file.text == kOld && read.notes.entries.empty() && Read(w.File()) == kNew && base::PathExists(w.Config().AppendASCII(kBeside)), "and the other folder has its own start");
    // Notes without an intent say no more of another folder.
    Check(!crescent::ReadConfigEntries(w.Config(), kFile, w.NotesFile(), w.Known()).settled && bind(w.Config()).problem.empty() &&
              crescent::ReadConfigEntries(w.Config(), kFile, w.NotesFile(), w.Known()).settled && left_behind.size() == 1,
          "nor back again");
  }
}

void TheNotesOnTheDiskCount() {
  World w;
  Write(w.File(), kOld);
  w.Agree();
  w.Start(w.Options());
  const ConfigEntriesRead read = w.ReadFile();
  std::vector<sync::EntryStep> steps = w.Plan(read, "\"large\"");
  // The read is asked for before the write has answered, as an observer of the reload would.
  std::optional<ConfigEntriesWritten> written;
  std::optional<ConfigEntriesRead> behind;
  w.service->WriteEntries(kFile, w.NotesFile(), read, steps, base::BindLambdaForTesting([&](ConfigEntriesWritten result) { written = std::move(result); }));
  w.service->ReadEntries(kFile, w.NotesFile(), w.Known(), base::BindLambdaForTesting([&](ConfigEntriesRead result) { behind = std::move(result); }));
  Check(!written && WaitUntil([&] { return written && behind; }), "both answer");
  if (!written || !behind) return;
  Check(written->result.outcome == sync::EntryWrite::kWritten && behind->notes == written->notes && behind->notes.entries.at(kSize).base == Version("\"large\""), "the read behind has the notes of the write");

  steps.front().value = "\"compact\"";
  const ConfigEntriesWritten late = w.WriteSteps(read, steps);
  Check(late.result.outcome == sync::EntryWrite::kChanged && late.result.settled && Read(w.File()) == kNew && late.notes == written->notes, "a plan from the notes of before is not written");

  std::optional<crescent::ConfigEntryNotes> changed;
  w.service->ChangeEntryNotes(w.NotesFile(), w.Known().checkpoint, base::BindLambdaForTesting([](sync::EntryNotes* notes) { notes->vault = "another"; }),
                              base::BindLambdaForTesting([&](crescent::ConfigEntryNotes result) { changed = std::move(result); }));
  Check(w.ReadFile().notes.vault == "another" && changed && changed->problem.empty() && changed->notes.vault == "another", "a change of the notes is there for the next read");

  w.known = w.Known();
  Write(w.NotesFile(), "");
  const ConfigEntriesRead damaged = w.ReadFile();
  Check(!damaged.problem.empty() && !damaged.settled, "damaged notes are not no notes");
  Check(!w.WriteSteps(read, steps).problem.empty() && Read(w.File()) == kNew && Read(w.NotesFile()).empty(), "and nothing is written, in the file or over them");
}

// The notes are gone, or are the ones of before, and the person had taken the entry out.
void LostNotes() {
  for (const bool gone : {true, false}) {
    const std::string name = gone ? "missing notes" : "old notes";
    World w;
    Write(w.File(), kOld);
    w.Agree();
    w.Start(w.Options());
    const std::string before = Read(w.NotesFile());
    ConfigEntriesRead read = w.ReadFile();
    Check(w.WriteSteps(read, w.Plan(read, "\"large\"")).result.outcome == sync::EntryWrite::kWritten, "a write, so the notes are newer");
    w.known = w.Known();
    const std::optional<std::vector<std::string>> rows = std::exchange(w.known->rows, std::nullopt);
    Check(gone ? base::DeleteFile(w.NotesFile()) : Write(w.NotesFile(), before), name);
    Write(w.File(), "# mine\n");
    const std::string left = Read(w.NotesFile());
    read = w.ReadFile();
    Check(!read.problem.empty() && !read.settled && Read(w.NotesFile()) == left, name + ": nothing is done before the rows are known");
    Check(!crescent::ChangeConfigEntryNotes(w.NotesFile(), w.known->checkpoint, base::BindLambdaForTesting([](sync::EntryNotes* notes) { notes->vault = "x"; })).problem.empty() && Read(w.NotesFile()) == left,
          name + ": and they are not changed");
    w.known->rows = rows;
    read = w.ReadFile();
    Check(read.problem.empty() && read.settled && read.notes_lost && read.notes.id != w.known->checkpoint->id && read.notes == w.Kept(), name + ": new ones are made, and the caller is told");
    const std::vector<sync::EntryStep> steps = w.Plan(read, "\"large\"");
    Check(steps.size() == 1 && steps.front().action == sync::EntryStep::Action::kNone && steps.front().question == sync::EntryStep::Question::kGone, name + ": what was taken out is asked about, and does not come back");
  }
}

void AnotherFolder() {
  World w;
  Write(w.File(), kOld);
  w.Agree();
  w.Start(w.Options());
  const ConfigEntriesRead read = w.ReadFile();
  const std::vector<sync::EntryStep> steps = w.Plan(read, "\"large\"");
  Check(base::Move(w.Config(), w.Home().AppendASCII("before")) && Write(w.File(), kOld), "another folder, with the same file");
  const ConfigEntriesWritten written = crescent::WriteConfigEntries(w.Config(), kFile, w.NotesFile(), read, steps);
  Check(written.result.outcome == sync::EntryWrite::kChanged && written.result.settled && Read(w.File()) == kOld && w.Copies("replaced").empty(), "is not written into");
  Check(base::DeletePathRecursively(w.Config()), "gone");
  ConfigEntriesRead again = read;
  again.notes = w.Kept();
  Check(crescent::WriteConfigEntries(w.Config(), kFile, w.NotesFile(), again, steps).result.outcome == sync::EntryWrite::kChanged && !base::PathExists(w.Config()), "and a folder that went is not made again for it");
}

// The nine settings arrive in one write while a mode is on, through the real config service, the file's layer above a Profile's preferences, real hook scripts and the real service of the
// theme templates. The look is asked for at each change of a preference, as the browser does (hooks_browser.cc; ChosenThemeForHooks and SavedSpaceThemeSettings are what
// theme_apply.cc gives the two): nothing of it may run a hook or a pass of the templates. Then appearance.mode, which does not sync, runs both.
class LookHost : public crescent::ThemedHost {
 public:
  LookHost(const PrefService* prefs, crescent::HookEvents* events, config::PlaceInputs places) : prefs_(prefs), events_(events), places_(std::move(places)) {}
  ~LookHost() override = default;
  bool Looks(crescent::ThemedLook* profile, std::optional<crescent::ThemedLook>* space) override {
    std::string theme;
    std::string mode;
    crescent::ChosenThemeForHooks(prefs_, std::string(), &theme, &mode);
    *profile = crescent::ThemedLook();
    profile->look.name = theme + " " + mode;
    space->reset();
    return true;
  }
  config::PlaceInputs Places() override { return places_; }
  base::RepeatingCallback<void(config::PlaceInputs*)> SystemFolders() override { return base::DoNothing(); }
  void Written(const std::vector<std::string>& paths, base::OnceClosure done) override { events_->ThemedWritten(paths, std::move(done)); }

 private:
  const raw_ptr<const PrefService> prefs_;
  const raw_ptr<crescent::HookEvents> events_;
  const config::PlaceInputs places_;
};

// A value of the file for `spec` that is not the preference's default.
config::Value OtherThanDefault(const config::SettingSpec& spec, const base::Value& usual) {
  std::vector<config::Value> values = {config::Value::MakeBool(true), config::Value::MakeBool(false)};
  for (const char* word : spec.words) values.push_back(config::Value::MakeString(word));
  for (int number : spec.numbers) values.push_back(config::Value::MakeInteger(number));
  for (const config::Value& value : values) {
    const std::optional<config::PrefValue> pref = config::FileToPref(spec, value);
    if (!pref) continue;
    if (usual.is_bool() ? pref->boolean != usual.GetBool() : usual.is_int() && pref->integer != usual.GetInt()) return value;
  }
  Check(false, config::SettingPath(spec) + ": a value that is not the default");
  return config::Value::MakeBool(false);
}
bool Holds(const PrefService& prefs, const config::SettingSpec& spec, const config::Value& value) {
  const std::optional<config::PrefValue> pref = config::FileToPref(spec, value);
  const base::Value& now = prefs.GetValue(spec.pref);
  return pref && (now.is_bool() ? now.GetBool() == pref->boolean : now.is_int() && now.GetInt() == pref->integer);
}

void NineArriveWithAModeOn() {
  World w;
  const base::FilePath hooks = w.Config().AppendASCII("hooks");
  const base::FilePath ran = w.Data().AppendASCII("ran");
  for (const base::FilePath& folder : {w.Config(), hooks}) Check(base::CreateDirectory(folder) && base::SetPosixFilePermissions(folder, 0755), "a folder");
  for (const char* name : {"theme-changed", "themed-written"}) {
    const base::FilePath hook = hooks.AppendASCII(name);
    Check(Write(hook, "#!/bin/sh\necho \"$CRESCENT_EVENT\" >> '" + ran.value() + "'\n") && base::SetPosixFilePermissions(hook, 0755), "a hook");
  }
  Write(w.File(), "# mine\n[appearance]\nmode = \"mono\"\n");
  Write(w.Config().AppendASCII("modes").AppendASCII("focus.toml"), "title = \"Focus\"\n[settings.appearance]\ntab_size = \"large\"\n");
  Write(w.Config().AppendASCII("themed").AppendASCII("look.txt.tpl"), "{{ name }}\n");
  const base::FilePath rendered = w.Config().AppendASCII("themed").AppendASCII("out").AppendASCII("look.txt");

  // The Profile's preferences with the file's layer above them, as the browser builds them.
  crescent::FileSettings::Get().ResetForTesting();
  auto store = [] {
    auto made = base::MakeRefCounted<TestingPrefStore>();
    made->SetInitializationCompleted();
    return made;
  };
  auto registry = base::MakeRefCounted<PrefRegistrySimple>();
  crescent::RegisterWorkspacePrefs(registry.get());
  PrefServiceFactory factory;
  factory.set_user_prefs(store());
  factory.set_command_line_prefs(crescent::FileSettings::Get().WrapCommandLineStore(store()));
  const std::unique_ptr<PrefService> prefs = factory.Create(registry);

  ConfigServiceOptions options = w.Options();
  options.status_file = w.Data().AppendASCII("config-status.json");
  options.debounce = base::Milliseconds(100);
  options.save_active_mode = base::DoNothing();
  w.service = std::make_unique<ConfigService>(std::move(options));
  crescent::FileSettings::Get().Attach(w.service.get());
  crescent::HookEvents events;
  crescent::HookRunnerOptions quick;
  quick.debounce = base::Milliseconds(100);
  events.Attach(w.service.get(), quick);
  w.service->Start();
  Check(WaitUntil([&] { return w.service->loaded() && w.service->FindMode("focus") != nullptr; }), "the files are read");
  Check(w.service->SetActiveMode("focus") && prefs->GetInteger(crescent::kTabScalePref) == 2, "the mode is on");

  config::PlaceInputs places;
  places.home = w.Home().value();
  places.config_folder = w.Config().value();
  crescent::ThemedServiceOptions themed_options;
  themed_options.data_folder = w.Data();
  themed_options.app_bundle = w.dir.GetPath().AppendASCII("app");
  themed_options.collect = base::Milliseconds(100);
  auto themed = std::make_unique<crescent::ThemedService>(w.service.get(), std::make_unique<LookHost>(prefs.get(), &events, places), themed_options);

  int looks = 0;
  auto look = [&] {
    ++looks;
    config::HookFrontState state{"p", "Person", "s", "Space", std::string(), std::string()};
    crescent::ChosenThemeForHooks(prefs.get(), std::string(), &state.theme, &state.colour_mode);
    events.Front(config::HookProfile::kRegular, state, /*quiet=*/false);
    themed->NoteLookMayHaveChanged();
  };
  auto runs = [&] {
    const std::string lines = Read(ran);
    return std::ranges::count(lines, '\n');
  };
  auto quiet = [&] {
    base::RunLoop loop;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), base::Milliseconds(1500));
    loop.Run();
  };
  PrefChangeRegistrar registrar;
  registrar.Init(prefs.get());
  for (const config::SettingSpec* spec : config::SettingsOfScope(config::SettingScope::kProfile)) {
    if (prefs->FindPreference(spec->pref)) registrar.Add(spec->pref, base::BindLambdaForTesting(look));
  }
  look();
  Check(WaitUntil([&] { return themed->passes_for_testing() > 0 && runs() == 1; }), "the first pass writes, and its hook runs");
  quiet();
  const int passes = themed->passes_for_testing();
  const std::string look_text = Read(rendered);
  Check(runs() == 1 && !look_text.empty(), "and then all is quiet: " + Read(ran));
  const crescent::ThemeSettings settings = crescent::SavedSpaceThemeSettings(prefs.get(), std::string());

  // The nine.
  std::map<std::string, config::Value> arrived;
  std::map<std::string, std::string> records;
  for (const std::string& id : sync::SyncedSettings()) {
    const size_t dot = id.find('.');
    const config::SettingSpec* spec = config::FindSetting(id.substr(0, dot), id.substr(dot + 1));
    const bool known = spec && prefs->FindPreference(spec->pref);
    Check(known, id + ": a setting of a Profile's");
    if (!known) continue;
    arrived[id] = OtherThanDefault(*spec, *prefs->GetDefaultPrefValue(spec->pref));
    records["cfg.set." + id] = config::CanonicalJson(arrived[id]).value_or(std::string());
  }
  const int looks_before = looks;
  const ConfigEntriesRead read = w.ReadFile();
  const ConfigEntriesWritten written = w.WriteSteps(read, w.Plan(read, records));
  Check(arrived.size() == 9 && written.result.outcome == sync::EntryWrite::kWritten && written.result.settled && written.result.held.empty(), "all nine are written at once");
  auto shown = [&](bool mode_on) {
    return std::ranges::all_of(arrived, [&](const auto& one) {
      const size_t dot = one.first.find('.');
      const config::SettingSpec* spec = config::FindSetting(one.first.substr(0, dot), one.first.substr(dot + 1));
      return Holds(*prefs, *spec, one.second) != (mode_on && one.first == "appearance.tab_size");
    });
  };
  Check(WaitUntil([&] { return shown(/*mode_on=*/true); }) && prefs->GetInteger(crescent::kTabScalePref) == 2, "eight show, and the mode's own setting stays the mode's");
  Check(looks > looks_before, "the look was asked for at the changes");
  look();
  quiet();
  Check(runs() == 1 && themed->passes_for_testing() == passes && !themed->PassWaitingForTesting() && Read(rendered) == look_text, "no hook and no template runs: " + Read(ran));
  Check(crescent::SavedSpaceThemeSettings(prefs.get(), std::string()) == settings, "the look is the one before");
  w.service->SetActiveMode("");
  Check(shown(/*mode_on=*/false), "with the mode off the ninth shows too");
  look();
  quiet();
  Check(runs() == 1 && themed->passes_for_testing() == passes, "and nothing runs for that either: " + Read(ran));

  // What the check would have seen.
  std::string text = Read(w.File());
  const size_t at = text.find("\"mono\"");
  Check(at != std::string::npos, "the person's own setting is still there");
  if (at != std::string::npos) Write(w.File(), text.replace(at, 6, "\"spectrum\""));
  Check(WaitUntil([&] { return Read(ran).find("theme-changed") != std::string::npos && runs() == 3; }), "appearance.mode runs both hooks: " + Read(ran));
  Check(themed->passes_for_testing() > passes && Read(rendered) != look_text, "and the template");

  registrar.RemoveAll();
  themed.reset();
  events.Detach(w.service.get());
  crescent::FileSettings::Get().Detach(w.service.get());
  w.service.reset();
  base::ThreadPoolInstance::Get()->FlushForTesting();  // the last writes, before the temporary folder goes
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
  TestTimeouts::Initialize();
  crescent::LoadShippedThemesForTesting();
  base::test::TaskEnvironment task_environment;
  // Nothing here may reach the person's own folders, whatever a check does.
  base::ScopedTempDir home;
  CHECK(home.CreateUniqueTempDir());
  auto environment = base::Environment::Create();
  environment->SetVar("HOME", home.GetPath().AsUTF8Unsafe());
  environment->UnSetVar("XDG_CONFIG_HOME");
  environment->UnSetVar("XDG_STATE_HOME");
  environment->UnSetVar(crescent::kConfigDirEnvironment);
  base::CommandLine::ForCurrentProcess()->AppendSwitchPath(crescent::kOmarchyStateDirSwitch, home.GetPath().AppendASCII("omarchy"));

  AChangeArrives();
  TheFirstEntry();
  SettingsWritesInBetween();
  WhatIsLeftAlone();
  CutShort();
  TheNotesOnTheDiskCount();
  LostNotes();
  AnotherFolder();
  NineArriveWithAModeOn();
  std::cout << g_checks << " checks, " << g_failures << " failures" << std::endl;
  return g_failures == 0 ? 0 : 1;
}
