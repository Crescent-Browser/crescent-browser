// Copyright 2026 Crescent Authors. MIT License.
// Entry sync's access to the config folder (config_entries.h) through the real config service, its file sequence and a real file system:
//   * a change that arrives is written and nothing else of the file changes, the old file is in config-backups/ and "<file>.bak" is not touched, and the service has read the file again
//     by the time it answers; a first entry makes the folder and the file;
//   * a write of Settings' between the read and the write is kept, and the next pass has both;
//   * a link, a hard link, a linked folder, a run that may not change the person's files, a safe-mode start and a file that does not sync are left alone, with a reason;
//   * menus.toml is read with commands.jsonc as it is on the disk at that moment, and an entry that cannot be written changes neither the file nor the notes;
//   * a command of commands.jsonc is written only with the person's answer, and is in use by the time the write is answered; one that names the home folder is held;
//   * a write that was cut short is settled before anything is read, but only in the very folder it was begun in: not while that is gone, nor in another one at its path; of two saves neither is lost, the one that is not in place is in config-backups/saves/;
//   * the file that was replaced is in config-backups/replaced/, the very one, so an editor that has it open loses nothing;
//   * a plan is not written into another folder that has taken the path, also with the same file in it;
//   * right before a send the file, its folder and the marker are looked at once more: what was edited, undone or put back since the read is not noted, and so not sent;
//   * notes that are missing or old, by the caller's checkpoint, make every difference a question, and nothing is done with them before the rows are known;
//   * the notes that count are the ones on the disk: a read that is queued before the answer to a write has them as that write left them, a plan from older ones is not written, and notes
//     that cannot be used stop everything;
//   * bound to a vault, a computer and a folder, the notes and the folder's marker (.sync-marker) say together which folder this is: a base moves only with a new marker, and an older copy
//     of the folder is known as one, so what it lacks is asked; a file that may have been left in another folder is told before the notes forget it;
//   * another folder that gets the place at any call of a look or a write keeps its marker and its file, and the next look knows it for another one;
//   * the saves that are listed are the newest twenty, and their folder is read again only when it changed;
//   * what was written is in the history as sync's change; a read or a write that was given up is not made; a step that only sends makes no folder;
//   * all modes are read and written together, each file by itself: one that comes makes modes/, the one that is on changes in place, and one that goes is kept and turned off;
//   * the nine settings that sync arrive with a mode on, in a real reload: no hook and no template runs, and appearance.mode runs both.
// What the core does with files at every stop and failure is entry_files_test.cc's. Everything lives in temporary folders, with a HOME of its own.
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <functional>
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
#include "crescent/account_home.h"
#include "crescent/command_file_entries.h"
#include "crescent/config_entries.h"
#include "crescent/config_history.h"
#include "crescent/config_service.h"
#include "crescent/config_sync_files.h"
#include "crescent/file_settings.h"
#include "crescent/hook_events.h"
#include "crescent/theme_test_support.h"
#include "crescent/themed_service.h"
#include "crescent/workspace_prefs.h"
#include <native/core/config/canonical_json.h>
#include <native/core/config/hooks.h>
#include <native/core/config/places.h>
#include <native/core/config/settings_map.h>
#include <native/core/fs/fs.h>
#include <native/core/sync/entry_host.h>
#include <native/core/sync/entry_tables.h>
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
  ConfigEntriesRead ReadFile(const std::string& file = kFile, scoped_refptr<crescent::ConfigEntriesCancel> cancel = nullptr) {
    std::optional<ConfigEntriesRead> got;
    service->ReadEntries(file, NotesFile(), Known(), std::move(cancel), base::BindLambdaForTesting([&](ConfigEntriesRead read) { got = std::move(read); }));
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
  ConfigEntriesWritten WriteSteps(const ConfigEntriesRead& read, std::vector<sync::EntryStep> steps, const std::string& file = kFile,
                                  scoped_refptr<crescent::ConfigEntriesCancel> cancel = nullptr) {
    std::optional<ConfigEntriesWritten> got;
    service->WriteEntries(file, NotesFile(), read, std::move(steps), std::move(cancel), base::BindLambdaForTesting([&](ConfigEntriesWritten written) { got = std::move(written); }));
    Check(WaitUntil([&] { return got.has_value(); }), "an answer to the write arrives");
    return got.value_or(ConfigEntriesWritten());
  }
  // What is asked right before the command for `step`, planned from `read`.
  crescent::ConfigEntryNotes NoteSend(const ConfigEntriesRead& read, const sync::EntryStep& step, const std::string& file = kFile, scoped_refptr<crescent::ConfigEntriesCancel> cancel = nullptr) {
    sync::EntryNoteChange change;
    change.kind = sync::EntryNoteChange::Kind::kSend;
    change.step = step;
    std::optional<crescent::ConfigEntryNotes> got;
    service->NoteEntrySend(file, NotesFile(), Known().checkpoint, read.file.folder, read.file.modes, std::move(change), std::move(cancel), base::BindLambdaForTesting([&](crescent::ConfigEntryNotes noted) { got = std::move(noted); }));
    Check(WaitUntil([&] { return got.has_value(); }), "an answer to the look before a send arrives");
    return got.value_or(crescent::ConfigEntryNotes());
  }
  // The config folder's identity, as an intent keeps it.
  std::string FolderId() const {
    crescent::fs::OpenResult opened = crescent::fs::OpenResult::kFailed;
    return sync::EntryFolderId(crescent::fs::Folder::Open(Config().value(), &opened));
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
  step.action = sync::EntryStep::Action::kSend;
  step.here = Version("\"compact\"");
  const crescent::ConfigEntryNotes sent = w.NoteSend(forced, step, file);
  Check(!sent.problem.empty() && sent.notes == sync::EntryNotes(), name + ": not sent");
}

// menus.toml is read with the commands that are on the disk now, not with those of the last load: what a name does can have changed a moment ago.
void TheCommandsAreReadFirst() {
  World w;
  constexpr char kMenus[] = "menus.toml";
  constexpr char kDocs[] = "cfg.menu.docs";
  Write(w.Config().AppendASCII("commands.jsonc"), "{\"commands\": [{\"id\": \"user.docs\", \"title\": \"Docs\", \"url\": \"https://docs.example.com/\"}]}");
  Write(w.Config().AppendASCII(kMenus), "[menu.docs]\ncommand = \"user.docs\"\n");
  ConfigServiceOptions options = w.Options();
  options.debounce = base::Hours(1);  // no edit is read by itself
  w.Start(std::move(options));
  const ConfigEntriesRead read = w.ReadFile(kMenus);
  Check(read.problem.empty() && read.settled && read.file.listing.here.contains(kDocs) && read.file.listing.here.at(kDocs).problem.empty(), "the entry may be sent");
  if (!read.file.listing.here.contains(kDocs)) return;
  sync::EntryStep step;
  step.key = kDocs;
  step.action = sync::EntryStep::Action::kSend;
  step.value = read.file.listing.here.at(kDocs).value;
  step.here = Version(step.value);
  const crescent::ConfigEntryNotes noted = w.NoteSend(read, step, kMenus);
  Check(!noted.changed, "it may go");
  // The vault pulls, and asks once more right before the command is made.
  const std::function<bool()> last = crescent::ConfigEntryStillSends(w.Config(), kMenus, read.file.folder, read.notes.marker, step, base::MakeRefCounted<crescent::ConfigEntriesCancel>(std::in_place, false), noted.commands);
  Check(last(), "nothing changed during the pull");
  Write(w.Config().AppendASCII("commands.jsonc"), "{\"commands\": [{\"id\": \"user.docs\", \"title\": \"Docs\", \"run\": [\"/usr/bin/true\"]}]}");
  Check(!last(), "its command became one that starts a program during the pull: it is not sent");
  const crescent::ConfigEntryNotes sent = w.NoteSend(read, step, kMenus);
  Check(sent.problem.empty() && sent.changed, "its command starts a program now: it is not sent");
  const ConfigEntriesRead again = w.ReadFile(kMenus);
  Check(again.file.listing.here.contains(kDocs) && again.file.listing.here.at(kDocs).problem == sync::kEntryNamesProgram, "and it is held back, with the reason");
}

// What a name does HERE is what counts: with local/commands.jsonc laid over, as it is on the disk now. A page that the local file makes a program is not sent, and while
// that file has a mistake and nothing of it is known, neither is anything that names a command of the person's.
void TheLocalCommandsCount() {
  constexpr char kMenus[] = "menus.toml";
  constexpr char kDocs[] = "cfg.menu.docs";
  constexpr char kShared[] = "{\"commands\": [{\"id\": \"user.docs\", \"title\": \"Docs\", \"url\": \"https://docs.example.com/\"}]}";
  constexpr char kProgram[] = "{\"commands\": [{\"id\": \"user.docs\", \"title\": \"Docs\", \"run\": [\"/usr/bin/true\"]}]}";
  const auto local = [](const World& w) { return w.Config().AppendASCII("local").AppendASCII("commands.jsonc"); };
  const auto problem = [&](World& w) {
    const ConfigEntriesRead read = w.ReadFile(kMenus);
    return read.file.listing.here.contains(kDocs) ? read.file.listing.here.at(kDocs).problem : std::string("not listed");
  };
  const auto start = [&](World& w) {
    Write(w.Config().AppendASCII("commands.jsonc"), kShared);
    Write(w.Config().AppendASCII(kMenus), "[menu.docs]\ncommand = \"user.docs\"\n");
    ConfigServiceOptions options = w.Options();
    options.debounce = base::Hours(1);  // no edit is read by itself
    w.Start(std::move(options));
  };
  {
    World w;
    start(w);
    const ConfigEntriesRead read = w.ReadFile(kMenus);
    Check(read.file.listing.here.contains(kDocs) && read.file.listing.here.at(kDocs).problem.empty(), "a page: the entry may be sent");
    if (!read.file.listing.here.contains(kDocs)) return;
    sync::EntryStep step;
    step.key = kDocs;
    step.action = sync::EntryStep::Action::kSend;
    step.value = read.file.listing.here.at(kDocs).value;
    step.here = Version(step.value);
    const crescent::ConfigEntryNotes noted = w.NoteSend(read, step, kMenus);
    const std::function<bool()> last = crescent::ConfigEntryStillSends(w.Config(), kMenus, read.file.folder, read.notes.marker, step, base::MakeRefCounted<crescent::ConfigEntriesCancel>(std::in_place, false), noted.commands);
    Check(!noted.changed && last(), "nothing changed during the pull");
    Write(local(w), kProgram);
    Check(!last(), "local/commands.jsonc made it a program during the pull: it is not sent");
    Check(w.NoteSend(read, step, kMenus).changed, "nor after it");
    Check(problem(w) == sync::kEntryNamesProgram, "and it is held back, with the reason: " + problem(w));
    Write(local(w), "{\"commands\": [");
    Check(problem(w) == sync::kEntryNamesProgram, "a mistake in the file leaves its last good entries, so it still is: " + problem(w));
    Check(base::DeleteFile(local(w)) && problem(w).empty(), "without the file it is a page again: " + problem(w));
    // An id that only the local file has is a command that is here.
    Write(w.Config().AppendASCII("commands.jsonc"), "{\"commands\": []}");
    Check(problem(w) == sync::kEntryUnknownCommand, "with no command it names nothing: " + problem(w));
    Write(local(w), kShared);
    Check(problem(w).empty(), "with one in local/commands.jsonc alone it does: " + problem(w));
  }
#if BUILDFLAG(IS_POSIX)
  {
    // A linked local/ with no commands.jsonc in it, whose folder goes away during the pull: what the id does here is not known any more.
    World w;
    const base::FilePath volume = w.Home().AppendASCII("volume");
    Check(base::CreateDirectory(volume) && base::CreateDirectory(w.Config()) && base::CreateSymbolicLink(volume, w.Config().AppendASCII("local")), "a linked local/");
    start(w);
    const ConfigEntriesRead read = w.ReadFile(kMenus);
    const auto found = read.file.listing.here.find(kDocs);
    Check(found != read.file.listing.here.end() && found->second.problem.empty(), "it may be sent");
    if (found == read.file.listing.here.end()) return;
    sync::EntryStep step;
    step.key = kDocs;
    step.action = sync::EntryStep::Action::kSend;
    step.value = found->second.value;
    step.here = Version(step.value);
    const crescent::ConfigEntryNotes noted = w.NoteSend(read, step, kMenus);
    const std::function<bool()> last = crescent::ConfigEntryStillSends(w.Config(), kMenus, read.file.folder, read.notes.marker, step, base::MakeRefCounted<crescent::ConfigEntriesCancel>(std::in_place, false), noted.commands);
    Check(!noted.changed && last(), "as long as its folder is there");
    Check(base::DeleteFile(volume) && !last(), "and not when it leads nowhere");
    Check(problem(w) == sync::kEntryUnknownCommand, "nor at the next pull: " + problem(w));
  }
  {
    // The same after the local file was read: its last good entries are still in use, and say nothing of what the file is now. No row is sent, and none is taken out.
    World w;
    const base::FilePath volume = w.Home().AppendASCII("volume"), away = w.Home().AppendASCII("away");
    Check(Write(volume.AppendASCII("commands.jsonc"), "{\"commands\": []}") && base::CreateDirectory(w.Config()) && base::CreateSymbolicLink(volume, w.Config().AppendASCII("local")), "a linked local/ with commands");
    start(w);
    Check(problem(w).empty(), "a page: " + problem(w));
    Check(base::Move(volume, away) && problem(w) == sync::kEntryUnknownCommand, "its folder is away: " + problem(w));
    const ConfigEntriesRead read = w.ReadFile(kMenus);
    const std::string menu = Read(w.Config().AppendASCII(kMenus));
    sync::EntryStep gone;
    gone.key = kDocs;
    gone.action = sync::EntryStep::Action::kRemove;
    const ConfigEntriesWritten kept = w.WriteSteps(read, {gone}, kMenus);
    Check(Read(w.Config().AppendASCII(kMenus)) == menu && kept.result.held.contains(kDocs), "a row that the others took out waits");
    Check(base::Move(away, volume) && problem(w).empty(), "and it is back: " + problem(w));
  }
#endif
  {
    World w;
    Write(local(w), "{\"commands\": [");
    start(w);
    Check(problem(w) == sync::kEntryUnknownCommand, "a local file with a mistake that was never read: what the id does here is not known: " + problem(w));
    Write(local(w), "{\"commands\": []}");
    Check(problem(w).empty(), "until it is: " + problem(w));
  }
}

// What local/commands.jsonc says at the write, not at the read, decides about a row that the others took out, and about the room for a command.
void TheLocalCommandsAtTheWrite() {
  constexpr char kMenus[] = "menus.toml";
  constexpr char kCommands[] = "commands.jsonc";
  constexpr char kDocs[] = "cfg.menu.docs";
  constexpr char kAdded[] = "cfg.cmd.user.new";
  World w;
  const base::FilePath local = w.Config().AppendASCII("local").AppendASCII(kCommands);
  const std::string menu = "[menu.docs]\ncommand = \"user.docs\"\n", commands = "{\"commands\": [{\"id\": \"user.docs\", \"title\": \"Docs\", \"url\": \"https://docs.example.com/\"}]}";
  Write(w.Config().AppendASCII(kMenus), menu);
  Write(w.Config().AppendASCII(kCommands), commands);
  ConfigServiceOptions options = w.Options();
  options.debounce = base::Hours(1);  // no edit is read by itself
  w.Start(std::move(options));

  const ConfigEntriesRead read = w.ReadFile(kMenus);
  const auto found = read.file.listing.here.find(kDocs);
  Check(found != read.file.listing.here.end() && found->second.problem.empty(), "a page");
  if (found == read.file.listing.here.end()) return;
  sync::EntryStep gone;
  gone.key = kDocs;
  gone.action = sync::EntryStep::Action::kRemove;
  gone.here = Version(found->second.value);
  Write(local, "{\"commands\": [{\"id\": \"user.docs\", \"title\": \"Docs\", \"run\": [\"/usr/bin/true\"]}]}");
  const ConfigEntriesWritten kept = w.WriteSteps(read, {gone}, kMenus);
  Check(Read(w.Config().AppendASCII(kMenus)) == menu && kept.result.held.contains(kDocs) && kept.result.held.at(kDocs) == sync::kEntryProgramStays, "a program by the time of the write: the row stays");

  // The commands that the steps were looked at with are not those of the disk any more when the copy has been made.
  Check(base::DeleteFile(local), "the local file goes");
  const ConfigEntriesRead again = w.ReadFile(kMenus);
  sync::EntryCommands then;
  then.files = "of a moment ago";
  const auto write = [&] { return crescent::WriteConfigEntries(w.Config(), kMenus, w.NotesFile(), again, {gone}, /*cancel=*/nullptr, then); };
  Check(write().result.outcome == sync::EntryWrite::kChanged && Read(w.Config().AppendASCII(kMenus)) == menu, "nothing is written by what they were");

  const ConfigEntriesRead before = w.ReadFile(kCommands);
  sync::EntryStep add;
  add.key = kAdded;
  add.action = sync::EntryStep::Action::kTake;
  add.value = R"({"title":"New","url":"https://new.example.com/"})";
  std::string many;
  for (size_t i = 0; i < config::kMaxCommandEntries; ++i) many += (i ? ", " : "") + ("{\"id\": \"user.l" + std::to_string(i)) + "\", \"title\": \"L\", \"url\": \"https://l.example.com/\"}";
  Write(local, "{\"commands\": [" + many + "]}");
  const ConfigEntriesWritten full = w.WriteSteps(before, {add}, kCommands);
  Check(Read(w.Config().AppendASCII(kCommands)) == commands && full.result.held.contains(kAdded) && full.result.held.at(kAdded) == sync::kEntryTooMany, "the local commands have all the room by the time of the write");
}

// commands.jsonc: one that arrives is a question until the plan has the person's answer.
void ACommandArrives() {
  World w;
  constexpr char kCommands[] = "commands.jsonc";
  constexpr char kWiki[] = "cfg.cmd.user.wiki";
  const std::string value = R"({"aliases":["w"],"title":"Wiki","url":"https://wiki.example.com/?q={query}"})";
  const std::string home = base::Environment::Create()->GetVar("HOME").value_or(std::string());
  const std::string old = "{\n  // mine\n  \"commands\": [\n    {\"id\": \"user.docs\", \"title\": \"Docs\", \"url\": \"https://docs.example.com/\", \"sites\": [\"https://www.example.com/docs\"]}, // the docs\n"
                          "    {\"id\": \"user.home\", \"title\": \"Home\", \"url\": \"https://docs.example.com/?at=" + home + "/x\"}\n  ]\n}\n";
  Write(w.Config().AppendASCII(kCommands), old);
  w.Start(w.Options());
  const ConfigEntriesRead read = w.ReadFile(kCommands);
  const auto& here = read.file.listing.here;
  Check(read.problem.empty() && read.settled && here.size() == 2 && here.contains("cfg.cmd.user.docs") && here.at("cfg.cmd.user.docs").problem.empty(), "the browser's rule for a site takes it");
  const std::vector<std::string> said = sync::EntryCommandLines("user.docs", here.at("cfg.cmd.user.docs").value, crescent::CommandSiteNormalizer());
  Check(!said.empty() && said.back() == "Only offered on example.com", "and makes a site of an address, which the card says: " + (said.empty() ? std::string() : said.back()));
  const config::CommandsResolved* const used = w.service->commands_resolved();
  Check(used && !used->entries.empty() && used->entries.front().sites == std::vector<std::string>{"example.com"}, "as it is used");
  Check(!home.empty() && here.contains("cfg.cmd.user.home") && here.at("cfg.cmd.user.home").problem == sync::kEntryNamesHome, "the home folder of this run is known, and its path stays");
  const auto planned = [&](const ConfigEntriesRead& from) {
    for (const sync::EntryStep& step : w.Plan(from, std::map<std::string, std::string>{{kWiki, value}})) {
      if (step.key == kWiki) return step;
    }
    return sync::EntryStep();
  };
  const sync::EntryStep asked = planned(read);
  Check(asked.action == sync::EntryStep::Action::kNone && asked.question == sync::EntryStep::Question::kArrived, "it is asked");
  Check(w.WriteSteps(read, {asked}, kCommands).result.outcome != sync::EntryWrite::kWritten && Read(w.Config().AppendASCII(kCommands)) == old, "and not written");
  const ConfigEntriesRead again = w.ReadFile(kCommands);
  ConfigEntriesRead answered = again;
  answered.notes.entries[kWiki].answer = sync::EntryAnswer{asked.here, asked.record, asked.record_seq, false, false};
  const sync::EntryStep take = planned(answered);
  Check(take.action == sync::EntryStep::Action::kTake, "with the person's answer it is taken");
  const ConfigEntriesWritten written = w.WriteSteps(again, {take}, kCommands);
  const std::string text = Read(w.Config().AppendASCII(kCommands));
  Check(written.result.outcome == sync::EntryWrite::kWritten && text.starts_with(old.substr(0, old.find("/x\"}"))) && text.find("// the docs") != std::string::npos && text.find("user.wiki") != std::string::npos, "written behind the others, and nothing else changes: " + text);
  Check(w.service->commands_resolved() && w.service->commands_resolved()->entries.size() == 3 && w.service->commands_resolved()->entries.back().id == "user.wiki", "and in use");
}

// HOME can be reached through a link: a command that holds the path as it is stays too.
void TheHomeFolderBehindALink() {
  base::ScopedTempDir dir;
  Check(dir.CreateUniqueTempDir(), "a folder");
  const base::FilePath real = base::MakeAbsoluteFilePath(dir.GetPath()).AppendASCII("real"), link = dir.GetPath().AppendASCII("link");
  Check(base::CreateDirectory(real) && base::CreateSymbolicLink(real, link), "a link to it");
  const std::unique_ptr<base::Environment> environment = base::Environment::Create();
  const std::string before = environment->GetVar("HOME").value_or(std::string());
  environment->SetVar("HOME", link.value());
  for (const base::FilePath& path : {real, link}) {
    const std::optional<sync::EntryListing> listing = crescent::ConfigEntryAdapter("commands.jsonc")->List("{\"commands\": [{\"id\": \"user.a\", \"title\": \"A\", \"url\": \"https://a.example.com/?at=" + path.value() + "/x\"}]}");
    Check(listing && listing->here.contains("cfg.cmd.user.a") && listing->here.at("cfg.cmd.user.a").problem == sync::kEntryNamesHome, "the path of the home folder stays: " + path.value());
  }
  // Here HOME is not the account's own folder, which the system's list of users has. A user without one has nothing to look for.
  if (const std::optional<std::string> own = crescent::AccountHome(geteuid())) {
    const std::optional<sync::EntryListing> listing = crescent::ConfigEntryAdapter("commands.jsonc")->List("{\"commands\": [{\"id\": \"user.a\", \"title\": \"A\", \"url\": \"https://a.example.com/?at=" + *own + "/x\"}]}");
    Check(listing && listing->here.contains("cfg.cmd.user.a") && listing->here.at("cfg.cmd.user.a").problem == sync::kEntryNamesHome, "and so does the path of the account's own");
  }
  environment->SetVar("HOME", before);
}

// What cannot be written says why, and leaves the notes and the folder's marker as they are: it would be tried again at every pass.
void WhatIsHeldChangesNothing() {
  World w;
  constexpr char kMenus[] = "menus.toml";
  Write(w.Config().AppendASCII(kMenus), "# mine\n");
  w.Start(w.Options());
  const ConfigEntriesRead read = w.ReadFile(kMenus);
  const std::string notes = Read(w.NotesFile());
  sync::EntryStep step;
  step.key = "cfg.menu.docs";
  step.action = sync::EntryStep::Action::kTake;
  step.value = "{\"command\":\"user.docs\"}";
  step.record = Version(step.value);
  const ConfigEntriesWritten written = w.WriteSteps(read, {step}, kMenus);
  Check(written.problem.empty() && written.result.outcome == sync::EntryWrite::kNothing && written.result.held == std::map<std::string, std::string>{{"cfg.menu.docs", sync::kEntryUnknownCommand}},
        "an entry of a command that is not here is held");
  Check(Read(w.Config().AppendASCII(kMenus)) == "# mine\n" && Read(w.NotesFile()) == notes, "and nothing is changed for it");

  // Beside one that can be written it is said all the same.
  sync::EntryStep good;
  good.key = "cfg.menu.past";
  good.action = sync::EntryStep::Action::kTake;
  good.value = "{\"command\":\"history.open\"}";
  good.record = Version(good.value);
  const ConfigEntriesWritten both = w.WriteSteps(w.ReadFile(kMenus), {step, good}, kMenus);
  Check(both.problem.empty() && both.result.outcome == sync::EntryWrite::kWritten && Read(w.Config().AppendASCII(kMenus)).contains("[menu.past]"), "the one beside it is written");
  Check(both.result.held == std::map<std::string, std::string>{{"cfg.menu.docs", sync::kEntryUnknownCommand}}, "and the held one is said with it");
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
    ConfigServiceOptions options = w.Options();
    options.persons_folder_elsewhere = true;
    w.Start(std::move(options));
    LeftAlone(w, "the config folder of another run");
  }
  for (const char* const file : {"links.toml", "modes/focus.toml"}) {  // (a mode is read with the others, as "modes")
    World w;
    Write(w.File(), kOld);
    w.Start(w.Options());
    const ConfigEntriesRead read = w.ReadFile(file);
    Check(!read.problem.empty() && !read.settled, std::string("a file whose entries do not sync by themselves: ") + file);
  }
}

void CutShort() {
  constexpr char kBeside[] = ".crescent-tmp-0123456789abcdef";
  constexpr char kSaved[] = "# saved at the last moment\n[appearance]\ntab_size = \"compact\"\n";
  auto cut = [&](World& w) {
    w.Agree();
    sync::EntryNotes noted = w.Kept();
    noted.intents[kFile] = sync::EntryIntent{Version(kOld), Version(kNew), kBeside, {{kSize, Version("\"large\"")}}, "", "", w.Config().value(), w.FolderId()};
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
  {  // The switch went off, or a move began, while the read was under way.
    World w;
    Write(w.File(), kNew);
    Write(w.Config().AppendASCII(kBeside), kSaved);
    cut(w);
    const sync::EntryNotes notes = w.Kept();
    crescent::ConfigSaves saves;
    const auto cancel = base::MakeRefCounted<crescent::ConfigEntriesCancel>(std::in_place, true);
    const ConfigEntriesRead given_up = crescent::ReadConfigEntries(w.Config(), kFile, w.NotesFile(), w.Known(), &saves, cancel.get());
    Check(!given_up.settled && !given_up.file.Usable() && Read(w.File()) == kNew && Read(w.Config().AppendASCII(kBeside)) == kSaved && w.Kept() == notes && notes.intents.size() == 1,
          "given up right before the save is put back: nothing is moved, and the record of the write stays");
    cancel->data.store(false);
    Check(crescent::ReadConfigEntries(w.Config(), kFile, w.NotesFile(), w.Known(), &saves, cancel.get()).settled && Read(w.File()) == kSaved && w.Kept().intents.empty(), "the next look puts it back");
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
  {  // Another folder is at the same path, even with the same text, and with the marker or without: the write was not begun in that one.
    for (const bool marked : {false, true}) {
      const std::string name = marked ? "a copy with the marker" : "another folder";
      World w;
      Write(w.File(), kNew);
      Write(w.Config().AppendASCII(kBeside), kSaved);
      cut(w);
      sync::EntryNotes bound = w.Kept();
      bound.vault = "vault";
      bound.device = "device";
      bound.config_folder = w.Config().value();
      bound.marker = sync::RecordMarker{std::string(32, 'c'), 4};
      const std::string marker = sync::FormatRecordMarker(bound.marker);
      w.Keep(std::move(bound));
      const base::FilePath away = w.Home().AppendASCII("away");
      Check(base::Move(w.Config(), away) && Write(w.File(), kNew) && Write(w.Config().AppendASCII(kBeside), kSaved), name);
      if (marked) Write(w.Config().AppendASCII(sync::kConfigMarkerName), marker);
      w.Start(w.Options());
      const sync::EntryNotes notes = w.Kept();
      ConfigEntriesKnown known = w.Known();
      known.place.emplace();
      known.place->vault = "vault";
      known.place->device = "device";
      w.known = known;
      const ConfigEntriesRead read = w.ReadFile();
      Check(read.problem.find("put it back") != std::string::npos && !read.settled && read.tell.empty() && w.Kept() == notes && notes.intents.size() == 1, name + ": the record of the write stays, and it is said: " + read.problem);
      Check(Read(w.File()) == kNew && Read(w.Config().AppendASCII(kBeside)) == kSaved && w.Copies("saves").empty() &&
                Read(w.Config().AppendASCII(sync::kConfigMarkerName)) == (marked ? marker : std::string()),
            name + ": nothing in it is touched");
      Check(base::DeletePathRecursively(w.Config()) && base::Move(away, w.Config()), "the first one is back");
      Write(w.Config().AppendASCII(sync::kConfigMarkerName), marker);
      const ConfigEntriesRead back = w.ReadFile();
      Check(back.settled && Read(w.File()) == kSaved && w.Kept().intents.empty(), name + ": with the first one it is settled");
    }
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
    crescent::ConfigSaves saves;
    Check(!crescent::ReadConfigEntries(other, kFile, w.NotesFile(), w.Known(), &saves).settled && w.Kept() == notes, "notes of another folder are not used, and stay");
    std::vector<std::string> left_behind;
    auto bind = [&](const base::FilePath& folder) {
      return crescent::ChangeConfigEntryNotes(w.NotesFile(), w.Known().checkpoint,
                                              base::BindLambdaForTesting([&](sync::EntryNotes* now) { sync::BindEntryNotes(now, "vault", "device", folder.value(), &left_behind); }));
    };
    Check(bind(other).problem.empty() && left_behind == std::vector<std::string>{w.Config().AppendASCII(kBeside).value()}, "the person can be told where the save may be");
    const ConfigEntriesRead read = crescent::ReadConfigEntries(other, kFile, w.NotesFile(), w.Known(), &saves);
    Check(read.settled && read.file.text == kOld && read.notes.entries.empty() && Read(w.File()) == kNew && base::PathExists(w.Config().AppendASCII(kBeside)), "and the other folder has its own start");
    // Notes without an intent say no more of another folder.
    Check(!crescent::ReadConfigEntries(w.Config(), kFile, w.NotesFile(), w.Known(), &saves).settled && bind(w.Config()).problem.empty() &&
              crescent::ReadConfigEntries(w.Config(), kFile, w.NotesFile(), w.Known(), &saves).settled && left_behind.size() == 1,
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
  w.service->WriteEntries(kFile, w.NotesFile(), read, steps, nullptr, base::BindLambdaForTesting([&](ConfigEntriesWritten result) { written = std::move(result); }));
  w.service->ReadEntries(kFile, w.NotesFile(), w.Known(), nullptr, base::BindLambdaForTesting([&](ConfigEntriesRead result) { behind = std::move(result); }));
  Check(!written && WaitUntil([&] { return written && behind; }), "both answer");
  if (!written || !behind) return;
  Check(written->result.outcome == sync::EntryWrite::kWritten && behind->notes == written->notes && behind->notes.entries.at(kSize).base == Version("\"large\""), "the read behind has the notes of the write");

  steps.front().value = "\"compact\"";
  const ConfigEntriesWritten late = w.WriteSteps(read, steps);
  Check(late.result.outcome == sync::EntryWrite::kChanged && late.result.settled && Read(w.File()) == kNew, "a plan from the notes of before is not written");
  Check(late.notes == sync::EntryNotes(), "and its answer has no notes: nobody checked the ones that are there");

  std::optional<crescent::ConfigEntryNotes> changed;
  w.service->ChangeEntryNotes(w.NotesFile(), w.Known().checkpoint, base::BindLambdaForTesting([](sync::EntryNotes* notes) { notes->vault = "another"; }),
                              base::BindLambdaForTesting([&](crescent::ConfigEntryNotes result) { changed = std::move(result); }));
  Check(w.ReadFile().notes.vault == "another" && changed && changed->problem.empty() && changed->notes.vault == "another", "a change of the notes is there for the next read");

  w.known = w.Known();
  Write(w.NotesFile(), "");
  const ConfigEntriesRead damaged = w.ReadFile();
  Check(!damaged.problem.empty() && !damaged.settled, "damaged notes are not no notes");
  Check(w.WriteSteps(read, steps).notes == sync::EntryNotes() && !w.WriteSteps(read, steps).problem.empty() && Read(w.File()) == kNew && Read(w.NotesFile()).empty(), "and nothing is written, in the file or over them");
}

ConfigEntriesKnown At(ConfigEntriesKnown known, const std::string& vault, std::vector<std::string> told = {}) {
  known.place.emplace();
  known.place->vault = vault;
  known.place->device = "device";
  known.place->told = std::move(told);
  return known;
}

// Every mode in one look and one write.
void TheModesArriveAndGo() {
  constexpr char kModes[] = "modes";
  constexpr char kFocusKey[] = "cfg.mode.focus";
  constexpr char kDeepKey[] = "cfg.mode.deep";
  const auto value = [](const std::string& title) { return "{\"settings\":{\"appearance\":{\"tab_size\":\"large\"}},\"title\":\"" + title + "\"}"; };
  World w;
  const base::FilePath modes = w.Config().AppendASCII(kModes), focus = modes.AppendASCII("focus.toml"), deep = modes.AppendASCII("deep.toml");
  w.Start(w.Options());
  const ConfigEntriesRead none = w.ReadFile(kModes);
  Check(none.problem.empty() && none.settled && none.file.state == sync::EntryFileState::kNotThere && !base::PathExists(w.Config()), "no folder, no modes, and none is made");
  const ConfigEntriesWritten first = w.WriteSteps(none, w.Plan(none, {{kFocusKey, value("Focus")}}), kModes);
  Check(first.problem.empty() && first.result.outcome == sync::EntryWrite::kWritten && first.result.settled && first.files.size() == 1 && first.files.contains("modes/focus.toml"), "a mode comes");
  Check(Read(focus).starts_with("# modes/focus.toml\n# This mode came from another") && Read(focus).ends_with("\n\ntitle = \"Focus\"\n\n[settings.appearance]\ntab_size = \"large\"\n"), "with its own file: " + Read(focus));
  int mode = 0;
  Check(base::GetPosixFilePermissions(focus, &mode) && mode == 0600 && base::GetPosixFilePermissions(modes, &mode) && mode == 0700, "for the person alone");
  Check(w.service->modes().size() == 1 && w.service->active_mode_id().empty(), "the service has it by the time it answers, and does not turn it on");

  // It is on, the person has written into its file, and there is another one that cannot be read.
  Check(w.service->SetActiveMode("focus"), "it can be turned on");
  Write(focus, "# mine\n" + Read(focus));
  Write(deep, "title = \n");
  w.service->ReloadAll();
  const ConfigEntriesRead read = w.ReadFile(kModes);
  Check(read.settled && read.file.Usable() && read.modes.size() == 2 && read.file.listing.here.contains(kDeepKey) && read.file.listing.here.at(kDeepKey).problem == sync::kEntryHasMistake &&
            read.file.listing.here.contains(kFocusKey) && read.file.listing.here.at(kFocusKey).problem.empty(),
        "a mistake in one holds that one alone");
  sync::EntryStep step;
  step.key = kFocusKey;
  step.action = sync::EntryStep::Action::kTake;
  step.value = value("Focused");
  step.here = Version(value("Focus"));
  step.record = Version(step.value);
  step.note.base = step.record;
  const ConfigEntriesWritten changed = w.WriteSteps(read, {step}, kModes);
  Check(changed.result.outcome == sync::EntryWrite::kWritten && Read(focus).starts_with("# mine\n") && Read(focus).find("title = \"Focused\"") != std::string::npos && Read(deep) == "title = \n", "one value changes, and no other file: " + Read(focus));
  Check(w.service->active_mode_id() == "focus" && w.service->active_mode() && w.service->active_mode()->title == "Focused", "the mode that is on stays on, and is the new one");
  Check(w.Copies("replaced/modes").size() == 1 && w.Copies("modes").size() == 1 && !w.Copies("modes").empty() && w.Copies("modes").front().starts_with("focus.toml:# mine\n"), "the old one is kept");

  // Right before a send: the file, and the modes/ it is in.
  const ConfigEntriesRead again = w.ReadFile(kModes);
  step.action = sync::EntryStep::Action::kSend;
  step.here = Version(value("Focused"));
  Check(!w.NoteSend(again, step, "modes/focus.toml").changed, "what was read may go");
  const std::string text = Read(focus);
  Check(base::Move(modes, w.Home().AppendASCII("away")) && Write(focus, text), "another modes/ with the same file");
  const crescent::ConfigEntryNotes late = w.NoteSend(again, step, "modes/focus.toml");
  Check(late.problem.empty() && late.changed, "and not from another modes/");
  Check(base::DeletePathRecursively(modes) && base::Move(w.Home().AppendASCII("away"), modes), "back in its place");

  // It goes: kept, and off after the moment that an editor gets. A write of the other mode was cut short, and cannot be settled while its file cannot be read. That holds the other one alone.
  crescent::fs::OpenResult opened = crescent::fs::OpenResult::kFailed;
  sync::EntryNotes cut = w.Kept();
  cut.intents["modes/deep.toml"] = sync::EntryIntent{Version("old"), Version("new"), ".crescent-tmp-0123456789abcdef", {{kDeepKey, Version(value("Deep"))}}, "", "", w.Config().value(),
                                                     sync::EntryFolderId(crescent::fs::Folder::Open(modes.value(), &opened))};
  w.Keep(std::move(cut));
  const ConfigEntriesRead last = w.ReadFile(kModes);
  Check(last.problem.empty() && last.settled && last.notes.intents.size() == 1, "one mode that is not settled is no problem of the look");
  step.action = sync::EntryStep::Action::kRemove;
  step.value.clear();
  step.record = sync::kEntryDeleted;
  step.note = sync::EntryNote{sync::kEntryDeleted};
  const ConfigEntriesWritten removed = w.WriteSteps(last, {step}, kModes);
  Check(removed.result.outcome == sync::EntryWrite::kWritten && removed.files.contains("modes/focus.toml") && removed.files.at("modes/focus.toml").removed && !base::PathExists(focus) && base::PathExists(deep), "a mode goes");
  Check(w.Copies("replaced/modes").size() == 2, "and its file is kept");
  Check(w.Kept().intents.size() == 1 && w.Kept().intents.contains("modes/deep.toml") && Read(deep) == "title = \n", "with the other one still open");
  Check(WaitUntil([&] { return w.service->active_mode_id().empty(); }), "a mode that is gone is off, as when the person deletes the file");

  // modes/ that is a link is left alone. (With a write that is still open it would be said that this one waits.)
  sync::EntryNotes done = w.Kept();
  done.intents.clear();
  w.Keep(std::move(done));
  Check(base::Move(modes, w.Home().AppendASCII("away")) && base::CreateSymbolicLink(w.Home().AppendASCII("away"), modes), "a linked modes/");
  const ConfigEntriesRead linked = w.ReadFile(kModes);
  Check(linked.problem.empty() && linked.file.state == sync::EntryFileState::kNotPlain && !linked.file.Usable(), "is not read");
}

// The marker and the notes, which belong together.
void TheFolderIsKnown() {
  World w;
  Write(w.File(), kOld);
  w.Start(w.Options());
  w.known = At(ConfigEntriesKnown(), "vault");
  w.known->rows.emplace();
  const ConfigEntriesRead first = w.ReadFile();
  crescent::FolderMarkerRead marker = crescent::ReadFolderMarker(w.Config());
  Check(first.settled && first.problem.empty() && !first.folder_changed && !first.notes_lost && first.notes.vault == "vault" && first.notes.config_folder == w.Config().value(), "the notes are of this place");
  Check(marker.kind == crescent::FolderMarkerRead::Kind::kPresent && marker.marker == first.notes.marker && w.Kept() == first.notes, "the folder has a marker, and the notes on the disk have the same");
  auto known = [&](const std::string& vault) {
    ConfigEntriesKnown now;
    now.checkpoint = sync::EntryCheckpoint{w.Kept().id, w.Kept().count};
    now.rows = std::vector<std::string>{kSize};
    return At(std::move(now), vault);
  };
  w.known = known("vault");
  const std::string old_marker = Read(w.Config().AppendASCII(sync::kConfigMarkerName));
  Check(w.ReadFile().notes == first.notes && Read(w.Config().AppendASCII(sync::kConfigMarkerName)) == old_marker, "a read that finds all as it was writes nothing");

  // The first plan: the same on both sides, so the file stays and the base moves.
  ConfigEntriesRead read = w.ReadFile();
  const ConfigEntriesWritten agreed = w.WriteSteps(read, w.Plan(read, "\"compact\""));
  marker = crescent::ReadFolderMarker(w.Config());
  Check(agreed.result.outcome == sync::EntryWrite::kNothing && agreed.notes.entries.at(kSize).base == Version("\"compact\"") && Read(w.File()) == kOld, "the same on both sides is noted");
  Check(marker.marker == agreed.notes.marker && marker.marker != first.notes.marker && w.Kept() == agreed.notes, "with a new marker");
  w.known = known("vault");
  read = w.ReadFile();
  const ConfigEntriesWritten taken = w.WriteSteps(read, w.Plan(read, "\"large\""));
  Check(taken.result.outcome == sync::EntryWrite::kWritten && Read(w.File()) == kNew && crescent::ReadFolderMarker(w.Config()).marker == taken.notes.marker, "a take renews it too");

  // An older copy of the folder is put back.
  Write(w.Config().AppendASCII(sync::kConfigMarkerName), old_marker);
  Write(w.File(), kOld);
  w.known = known("vault");
  const ConfigEntriesRead older = w.ReadFile();
  Check(older.settled && older.folder_changed && older.notes.entries.size() == 1 && older.notes.entries.at(kSize).base == sync::kEntryUnsure && crescent::ReadFolderMarker(w.Config()).marker == older.notes.marker,
        "an older copy of the folder is known as one: what was in common is unsure");
  const std::vector<sync::EntryStep> asked = w.Plan(older, "\"large\"");
  Check(asked.size() == 1 && asked.front().question == sync::EntryStep::Question::kDiffers, "so what differs is asked");

  // And one that is so old that it lacks the setting: asked, and not filled in as at the first use.
  Write(w.Config().AppendASCII(sync::kConfigMarkerName), old_marker);
  Write(w.File(), "# mine\n");
  w.known = known("vault");
  const ConfigEntriesRead lacks = w.ReadFile();
  const std::vector<sync::EntryStep> gone = w.Plan(lacks, "\"large\"");
  Check(lacks.folder_changed && gone.size() == 1 && gone.front().question == sync::EntryStep::Question::kGone && gone.front().action == sync::EntryStep::Action::kNone, "what an older copy lacks is asked");
  // Rows that came to the vault since are asked as well, and without the rows nothing is said of them.
  Write(w.Config().AppendASCII(sync::kConfigMarkerName), old_marker);
  w.known = known("vault");
  w.known->rows = std::vector<std::string>{kSize, "cfg.set.peek.dim"};
  Check(w.ReadFile().notes.entries.size() == 2, "of every row the vault has");
  w.known = known("vault");
  w.known->rows.reset();
  const sync::EntryNotes no_rows = w.Kept();
  Check(!w.ReadFile().problem.empty() && w.Kept() == no_rows, "and with no word of the rows nothing is done");
  Write(w.File(), kOld);

  // The folder is exchanged between the read and the write.
  w.known = known("vault");
  read = w.ReadFile();
  const sync::EntryNotes before = w.Kept();
  Write(w.Config().AppendASCII(sync::kConfigMarkerName), old_marker);
  const ConfigEntriesWritten late = w.WriteSteps(read, w.Plan(read, "\"compact\""));
  Check(late.result.outcome == sync::EntryWrite::kChanged && w.Kept() == before && Read(w.File()) == kOld, "with another marker by now nothing is noted or written");

  // So it is with a copy that has the very marker: what is noted would be of the file that was read, and that one is not there.
  w.known = known("vault");
  read = w.ReadFile();
  const sync::EntryNotes unmoved = w.Kept();
  const std::string its_marker = Read(w.Config().AppendASCII(sync::kConfigMarkerName));
  Check(base::Move(w.Config(), w.Home().AppendASCII("aside")) && Write(w.File(), kNew) && Write(w.Config().AppendASCII(sync::kConfigMarkerName), its_marker), "a copy, with another setting");
  Check(w.WriteSteps(read, w.Plan(read, "\"compact\"")).result.outcome == sync::EntryWrite::kChanged && w.Kept() == unmoved, "another folder with the same marker is another one");
  Check(base::DeletePathRecursively(w.Config()) && base::Move(w.Home().AppendASCII("aside"), w.Config()), "the first one is back");

  // Another vault.
  w.known = known("another");
  const ConfigEntriesRead another = w.ReadFile();
  Check(another.settled && another.notes.vault == "another" && another.notes.entries.empty(), "another vault has nothing in common with this folder yet");

  // A marker that cannot be read is no answer.
  const base::FilePath name = w.Config().AppendASCII(sync::kConfigMarkerName);
  Check(base::DeleteFile(name) && base::CreateDirectory(name), "something else has the marker's name");
  const sync::EntryNotes unmarked = w.Kept();
  w.known = known("another");
  const ConfigEntriesRead unread = w.ReadFile();
  Check(unread.problem.find("could not be read") != std::string::npos && !unread.settled && w.Kept() == unmarked, "then nothing is done: " + unread.problem);
  Check(base::DeleteFile(name), "it goes");

  // No folder, with something in common.
  w.known = known("another");
  read = w.ReadFile();
  Check(w.WriteSteps(read, w.Plan(read, "\"compact\"")).notes.entries.size() == 1, "the same on both sides again");
  const sync::EntryNotes kept = w.Kept();
  Check(base::Move(w.Config(), w.Home().AppendASCII("away")), "the folder goes");
  w.known = known("another");
  const ConfigEntriesRead away = w.ReadFile();
  Check(!away.problem.empty() && !away.settled && w.Kept() == kept && !base::PathExists(w.Config()), "a folder that is not there is not one without settings: " + away.problem);
}

void WhatWasLeftIsTold() {
  constexpr char kBeside[] = ".crescent-tmp-0123456789abcdef";
  World w;
  Write(w.File(), kOld);
  w.Start(w.Options());
  const base::FilePath old_folder = w.Home().AppendASCII("old");
  const std::string left = old_folder.AppendASCII(kBeside).value();
  Write(old_folder.AppendASCII(kBeside), "a save");
  w.Agree();
  sync::EntryNotes noted = w.Kept();
  noted.vault = "vault";
  noted.device = "device";
  noted.config_folder = old_folder.value();
  noted.intents[kFile] = sync::EntryIntent{Version(kOld), Version(kNew), kBeside, {{kSize, Version("\"large\"")}}, "", "", old_folder.value(), "1.2"};
  w.Keep(std::move(noted));
  const sync::EntryNotes before = w.Kept();
  const ConfigEntriesKnown here = w.Known();
  w.known = At(here, "vault");
  const ConfigEntriesRead tells = w.ReadFile();
  Check(tells.tell == std::vector<std::string>{left} && !tells.settled && w.Kept() == before && crescent::ReadFolderMarker(w.Config()).kind == crescent::FolderMarkerRead::Kind::kAbsent,
        "it is told first, and nothing else is done");
  w.known = At(here, "vault", {left});
  const ConfigEntriesRead told = w.ReadFile();
  Check(told.settled && told.tell.empty() && told.left == std::vector<std::string>{left} && w.Kept().intents.empty(), "once it was told the notes are taken to this folder, and it is still there");
  w.known = At(w.Kept().id.empty() ? here : ConfigEntriesKnown(), "vault", {left});
  w.known->checkpoint = sync::EntryCheckpoint{w.Kept().id, w.Kept().count};
  w.known->rows.emplace();
  Check(base::Move(old_folder, w.Home().AppendASCII("unplugged")) && w.ReadFile().left == std::vector<std::string>{left}, "also while its folder is not there: it may come back");
  Check(base::Move(w.Home().AppendASCII("unplugged"), old_folder) && base::DeleteFile(old_folder.AppendASCII(kBeside)) && w.ReadFile().left.empty(), "until the file is gone from there");
}

void TheSavesAreListed() {
  World w;
  Write(w.File(), kOld);
  w.Start(w.Options());
  w.known = At(ConfigEntriesKnown(), "vault");
  w.known->rows.emplace();
  Check(w.ReadFile().saves.empty(), "no save is out of place");
  crescent::ConfigSaves list;
  Check(list.List(w.Config(), kFile).empty() && list.reads() == 0, "and no folder is read for it");
  const base::Time noon = base::Time::Now();
  std::vector<std::string> made;  // the newest first
  auto set_aside = [&](int number) {
    const std::string name = "save" + std::to_string(number);
    Write(w.Config().AppendASCII(name), name);
    made.insert(made.begin(), crescent::MoveToConfigBackups(w.Config(), name, kFile, crescent::ConfigMoved::kSave, noon + base::Seconds(number / 2)));  // two of each time
  };
  const auto newest = [&](size_t count) { return std::vector<std::string>(made.begin(), made.begin() + static_cast<std::ptrdiff_t>(std::min(count, made.size()))); };
  for (int number = 0; number < 2; ++number) set_aside(number);
  Write(w.Config().AppendASCII("three"), "three");
  Check(!crescent::MoveToConfigBackups(w.Config(), "three", kFile, crescent::ConfigMoved::kReplaced, noon).empty(), "a replaced file is kept too");
  Check(list.List(w.Config(), kFile) == made && Read(w.Config().AppendASCII(made.front())) == "save1", "the saves are listed by where they are, the newest first, and no replaced file");
  for (int number = 2; number < 25; ++number) set_aside(number);
  const std::vector<std::string> twenty = list.List(w.Config(), kFile);
  Check(twenty.size() == 20 && twenty == newest(20) && Read(w.Config().AppendASCII(twenty.front())) == "save24", "of more than twenty the newest are");

  // The folder is read again only when something in it changed.
  const int reads = list.reads();
  Check(list.List(w.Config(), kFile) == twenty && list.List(w.Config(), kFile) == twenty && list.reads() == reads, "nothing changed: it is not read again");
  Check(base::DeleteFile(w.Config().AppendASCII(made.front())), "the person takes the newest");
  made.erase(made.begin());
  Check(list.List(w.Config(), kFile) == newest(20) && list.reads() == reads + 1, "one that the person took is not listed, and the next one is");
  Check(base::DeletePathRecursively(w.Config().AppendASCII(made.back()).DirName()), "and the oldest, with its folder");
  Check(list.List(w.Config(), kFile) == newest(20) && list.reads() == reads + 2, "a change of the folder itself is seen");
  set_aside(60);
  Check(list.List(w.Config(), kFile) == newest(20) && list.reads() == reads + 3 && w.ReadFile().saves == newest(20), "and a new one is there");
  Check(crescent::ConfigSaves().List(w.Config(), "links.toml").empty() && list.List(w.Config(), "links.toml").empty() && list.List(w.Config(), kFile) == newest(20), "another file has its own");
  const base::FilePath saves = w.Config().AppendASCII(sync::kConfigBackupsFolderName).AppendASCII("saves");
  Check(base::Move(saves, w.Home().AppendASCII("elsewhere")) && base::CreateSymbolicLink(w.Home().AppendASCII("elsewhere"), saves) && list.List(w.Config(), kFile).empty(), "and no link is followed");
}

// What has a date for its name and holds no save is looked at once, and no more of them than a fixed number.
void TheListOfTheSavesIsBounded() {
  World w;
  const base::FilePath saves = w.Config().AppendASCII(sync::kConfigBackupsFolderName).AppendASCII("saves").AppendASCII(kFile);
  // The later the greater the number: 2027-01-01, at so many hours and minutes.
  const auto name = [](int number) {
    const auto two = [](int value) { return std::string(value < 10 ? "0" : "") + std::to_string(value); };
    return "20270101-" + two(number / 60) + two(number % 60) + "00-000";
  };
  const auto path = [&](int number) { return "config-backups/saves/settings.toml/" + name(number) + "/settings.toml"; };
  const auto save = [&](int number) { Write(w.Config().AppendASCII(path(number)), "a save"); };
  for (const int number : {1, 2, 3}) save(number);
  // A plain file, a link, an empty folder, and one with something else in it.
  Write(saves.AppendASCII(name(10)), "a file");
  Check(base::CreateSymbolicLink(saves.AppendASCII(name(1)), saves.AppendASCII(name(11))) && base::CreateDirectory(saves.AppendASCII(name(12))), "names that hold nothing");
  Write(saves.AppendASCII(name(13)).AppendASCII("notes.txt"), "the person's own");
  crescent::ConfigSaves list;
  int asked = 0;
  const crescent::fs::FaultHook hook = [&](const std::string& op, const std::string&) {
    asked += op != "readdir";
    return 0;
  };
  const crescent::fs::ScopedFaults faults(&hook);
  const auto listed = [&] {
    asked = 0;
    return list.List(w.Config(), kFile);
  };
  const std::vector<std::string> three = {path(3), path(2), path(1)};
  Check(listed() == three && list.reads() == 1, "the saves are listed, and nothing else");
  Check(listed() == three && listed() == three && list.reads() == 1, "and what holds none is not looked into again");
  Check(base::DeleteFile(saves.AppendASCII(name(10))) && listed() == three && list.reads() == 2, "a name that goes is a change");
  save(12);
  Check(listed() == std::vector<std::string>({path(12), path(3), path(2), path(1)}) && list.reads() == 3, "so is a save that comes into an empty folder");
  // Many of them: fifty more, and the saves are still among the newest sixty.
  for (int number = 100; number < 150; ++number) Check(base::CreateDirectory(saves.AppendASCII(name(number))), "an empty folder");
  Check(listed().size() == 4 && list.reads() == 4, "behind fifty that are empty they are still found");
  for (int number = 150; number < 1100; ++number) {
    if (!base::CreateDirectory(saves.AppendASCII(name(number)))) Check(false, "an empty folder");
  }
  Check(listed().empty() && list.reads() == 5, "of a thousand only the newest are looked at");
  Check(!crescent::fs::FaultsAvailable() || (asked > 60 && asked < 400), "each once: " + std::to_string(asked));
  Check(listed().empty() && list.reads() == 5 && (!crescent::fs::FaultsAvailable() || (asked > 60 && asked < 80)), "and as long as nothing changes a round costs one question for each of those: " + std::to_string(asked));
  save(2000 - 600);
  Check(listed() == std::vector<std::string>{path(1400)} && list.reads() == 6, "a new save is seen all the same");
}

// Right before each command the file is looked at once more.
void TheSendIsLookedAt() {
  constexpr char kNone[] = "# mine\n";
  auto in_step = [](World& w) {
    Write(w.File(), kOld);
    w.Start(w.Options());
    w.known = At(ConfigEntriesKnown(), "vault");
    w.known->rows.emplace();
    ConfigEntriesRead read = w.ReadFile();
    w.WriteSteps(read, w.Plan(read, "\"compact\""));  // the same on both sides
    w.known = At(ConfigEntriesKnown(), "vault");
    w.known->checkpoint = sync::EntryCheckpoint{w.Kept().id, w.Kept().count};
    w.known->rows = std::vector<std::string>{kSize};
  };
  auto step_of = [](const char* here, sync::EntryStep::Action action) {
    sync::EntryStep step;
    step.key = kSize;
    step.action = action;
    step.here = *here ? Version(here) : std::string();
    step.record = Version("\"compact\"");
    step.record_seq = 1;
    return step;
  };
  const sync::EntryStep value = step_of("\"large\"", sync::EntryStep::Action::kSend), removal = step_of("", sync::EntryStep::Action::kSendDeletion);
  struct Late {
    const char* name;
    const char* read;  // the file at the read
    const char* then;  // and at the send
    raw_ptr<const sync::EntryStep> step;
    bool goes;
  };
  const std::vector<Late> all = {{"a value that is still there", kNew, kNew, &value, true},
                                 {"with another line edited", kNew, "# mine\n[appearance]\ntab_size = \"large\"\n[peek]\ndim = \"strong\"\n", &value, true},
                                 {"a value that was undone", kNew, kOld, &value, false},
                                 {"a value that was taken out", kNew, kNone, &value, false},
                                 {"a removal that still is one", kNone, kNone, &removal, true},
                                 {"a removal that was undone", kNone, kOld, &removal, false},
                                 {"a file with a mistake", kNone, "[appearance\n", &removal, false}};
  for (const Late& late : all) {
    World w;
    in_step(w);
    Write(w.File(), late.read);
    const ConfigEntriesRead read = w.ReadFile();
    Write(w.File(), late.then);
    const sync::EntryNotes before = w.Kept();
    const std::string name = late.name;
    auto token = base::MakeRefCounted<crescent::ConfigEntriesCancel>(std::in_place, false);
    const std::function<bool()> last = crescent::ConfigEntryStillSends(w.Config(), kFile, read.file.folder, read.notes.marker, *late.step, token);
    Check(last() == late.goes, name + ": the last look, after the pull, says the same");
    const crescent::ConfigEntryNotes noted = w.NoteSend(read, *late.step);
    Check(last() == late.goes, name + ": also once it is noted");
    token->data.store(true);
    Check(!last(), name + ": and nothing is sent for a pass that was given up");
    if (late.goes) {
      Check(noted.problem.empty() && !noted.changed && noted.notes == w.Kept() && noted.notes.entries.at(kSize).sent && noted.notes.count > before.count, name + ": it is noted, and may be sent");
    } else {
      Check(noted.problem.empty() && noted.changed && noted.notes == sync::EntryNotes() && w.Kept() == before, name + ": nothing is noted, so nothing is sent");
    }
  }
  World w;
  in_step(w);
  Write(w.File(), kNew);
  const ConfigEntriesRead read = w.ReadFile();
  const sync::EntryNotes before = w.Kept();
  const std::function<bool()> last = crescent::ConfigEntryStillSends(w.Config(), kFile, read.file.folder, read.notes.marker, value, base::MakeRefCounted<crescent::ConfigEntriesCancel>(std::in_place, false));
  Check(last(), "all is as it was read");
  auto left_out = [&](const std::string& name) {
    const crescent::ConfigEntryNotes noted = w.NoteSend(read, value);
    Check(noted.problem.empty() && noted.changed && w.Kept() == before, name + ": nothing is sent from it");
    Check(!last(), name + ": nor after the pull");
  };
  auto given_up = base::MakeRefCounted<crescent::ConfigEntriesCancel>(std::in_place, true);
  Check(w.NoteSend(read, value, kFile, given_up).changed && w.Kept() == before, "nor for a pass that was given up");
  const base::FilePath mark = w.Config().AppendASCII(sync::kConfigMarkerName), aside = w.Home().AppendASCII("aside");
  const std::string marker = Read(mark);
  Check(base::Move(w.Config(), aside) && Write(w.File(), kNew) && Write(mark, marker), "a copy of the folder");
  left_out("a copy in the folder's place");
  Check(base::DeletePathRecursively(w.Config()), "none");
  left_out("no folder");
  Check(base::Move(aside, w.Config()) && base::DeleteFile(mark), "the same folder without its marker");
  left_out("a folder without the marker");
  Check(base::CreateDirectory(mark), "something else has the marker's name");
  const crescent::ConfigEntryNotes unread = w.NoteSend(read, value);
  Check(!unread.problem.empty() && unread.notes == sync::EntryNotes() && w.Kept() == before, "a marker that cannot be read is a problem");
  Check(!last(), "and nothing is sent then");
  Check(base::DeleteFile(mark) && Write(mark, marker) && !w.NoteSend(read, value).changed && w.Kept() != before, "with all as it was it goes");
  // Notes that the caller cannot vouch for.
  w.known->checkpoint = sync::EntryCheckpoint{std::string(32, 'f'), 1};
  const crescent::ConfigEntryNotes foreign = w.NoteSend(read, value);
  Check(!foreign.problem.empty() && foreign.notes == sync::EntryNotes(), "other notes are not changed, and not handed back");
}

// A look that is reached only after its pass was given up changes nothing.
void AReadGivenUp() {
  World w;
  Write(w.File(), kOld);
  w.Start(w.Options());
  w.known = At(ConfigEntriesKnown(), "vault");
  w.known->rows.emplace();
  auto cancel = base::MakeRefCounted<crescent::ConfigEntriesCancel>(std::in_place, true);
  const ConfigEntriesRead refused = w.ReadFile(kFile, cancel);
  Check(!refused.problem.empty() && !refused.settled && !base::PathExists(w.NotesFile()) && !base::PathExists(w.Config().AppendASCII(sync::kConfigMarkerName)), "no notes and no marker are made");
  cancel->data.store(false);
  Check(w.ReadFile(kFile, cancel).settled && base::PathExists(w.NotesFile()), "one that was not is");
}

void OneWrite() {
  World w;
  Write(w.File(), kOld);
  w.Agree();
  ConfigServiceOptions options = w.Options();
  options.history_data_folder = w.Data();
  w.Start(std::move(options));
  const ConfigEntriesRead read = w.ReadFile();
  auto cancel = base::MakeRefCounted<crescent::ConfigEntriesCancel>(std::in_place, true);
  const sync::EntryNotes before = w.Kept();
  const ConfigEntriesWritten refused = w.WriteSteps(read, w.Plan(read, "\"large\""), kFile, cancel);
  Check(refused.problem.empty() && refused.result.outcome == sync::EntryWrite::kChanged && Read(w.File()) == kOld && w.Kept() == before, "a write that was given up is not made, and not noted");
  cancel->data.store(false);
  Check(w.WriteSteps(read, w.Plan(read, "\"large\""), kFile, cancel).result.outcome == sync::EntryWrite::kWritten && Read(w.File()) == kNew, "one that was not is");
  std::string newest;
  Check(WaitUntil([&] {
          const crescent::ConfigHistoryRows rows = crescent::ReadConfigHistoryRows(w.Data(), 1);
          newest = rows.rows.empty() ? "nothing" : rows.rows.front().files + " by " + rows.rows.front().source;
          return !rows.rows.empty();
        }) && newest == "settings.toml by sync",
        "and the history has it as sync's: " + newest);
}

void SendingMakesNoFolder() {
  World w;
  w.Start(w.Options());
  w.known = At(ConfigEntriesKnown(), "vault");
  w.known->rows.emplace();
  const ConfigEntriesRead read = w.ReadFile();
  Check(read.settled && read.file.state == sync::EntryFileState::kNotThere && read.notes.marker.empty(), "no folder, and so no marker");
  sync::EntryStep step;
  step.key = kSize;
  step.action = sync::EntryStep::Action::kSendDeletion;
  const ConfigEntriesWritten written = w.WriteSteps(read, {step});
  Check(written.result.outcome == sync::EntryWrite::kNothing && !base::PathExists(w.Config()), "a step that only sends makes no folder");
}

// The marker is renewed when the file has its new text, and not before: no moment has the old settings with the marker of now, which a backup of it would pass by.
void TheMarkerIsLast() {
  if (!crescent::fs::FaultsAvailable()) return;  // an official build
  World w;
  Write(w.File(), kOld);
  w.Start(w.Options());
  w.known = At(ConfigEntriesKnown(), "vault");
  w.known->rows.emplace();
  auto know = [&] {
    w.known = At(ConfigEntriesKnown(), "vault");
    w.known->checkpoint = sync::EntryCheckpoint{w.Kept().id, w.Kept().count};
    w.known->rows = std::vector<std::string>{kSize};
  };
  ConfigEntriesRead read = w.ReadFile();
  Check(w.WriteSteps(read, w.Plan(read, "\"compact\"")).result.outcome == sync::EntryWrite::kNothing, "in step");
  know();
  read = w.ReadFile();
  const base::FilePath name = w.Config().AppendASCII(sync::kConfigMarkerName);
  const std::string old_marker = Read(name);

  // Every state of the folder, as the file system is asked for each thing. The marker's rename fails at first.
  std::vector<std::pair<std::string, std::string>> states;
  bool fails = true;
  const crescent::fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
    const std::pair<std::string, std::string> now{Read(w.File()), Read(name)};
    if (states.empty() || states.back() != now) states.push_back(now);
    return fails && op == "rename" && path.find(sync::kConfigMarkerTempPrefix) != std::string::npos ? EIO : 0;
  };
  crescent::ConfigSaves saves;
  auto settle = [&] {
    know();
    const crescent::fs::ScopedFaults faults(&hook);
    return crescent::ReadConfigEntries(w.Config(), kFile, w.NotesFile(), w.Known(), &saves);
  };
  ConfigEntriesWritten written;
  {
    const crescent::fs::ScopedFaults faults(&hook);
    written = crescent::WriteConfigEntries(w.Config(), kFile, w.NotesFile(), read, w.Plan(read, "\"large\""), /*cancel=*/nullptr);
  }
  Check(written.result.outcome == sync::EntryWrite::kWritten && !written.result.settled && Read(w.File()) == kNew && Read(name) == old_marker, "the file is written, and the marker could not be");
  Check(w.Kept().intents.size() == 1 && w.Kept().entries.at(kSize).base == Version("\"compact\"") && written.notes == w.Kept(), "so the notes still have the write as under way");
  const ConfigEntriesRead unmarked = settle();
  Check(!unmarked.settled && unmarked.problem.find("could not be written") != std::string::npos && w.Kept().intents.size() == 1, "nothing is planned as long as it cannot, and that is said: " + unmarked.problem);
  fails = false;
  const ConfigEntriesRead settled = settle();
  Check(settled.settled && settled.problem.empty() && !settled.folder_changed && settled.notes == w.Kept() && settled.notes.intents.empty() && settled.notes.entries.at(kSize).base == Version("\"large\""),
        "the next look finishes it");
  Check(crescent::ReadFolderMarker(w.Config()).marker == settled.notes.marker && Read(name) != old_marker, "with a new marker");

  // The same without a failure, back to the old value.
  const std::string before = Read(name);
  states.clear();
  {
    const crescent::fs::ScopedFaults faults(&hook);
    written = crescent::WriteConfigEntries(w.Config(), kFile, w.NotesFile(), settled, w.Plan(settled, "\"compact\""), /*cancel=*/nullptr);
  }
  Check(written.result.outcome == sync::EntryWrite::kWritten && written.result.settled && crescent::ReadFolderMarker(w.Config()).marker == written.notes.marker, "a write renews it");
  Check(states == std::vector<std::pair<std::string, std::string>>{{kNew, before}, {kOld, before}, {kOld, Read(name)}}, "the file first, and then the marker: " + std::to_string(states.size()));

  // A copy of the folder, with the very marker, gets the place after the file was written: the marker of that one stays.
  know();
  read = w.ReadFile();
  const std::string third = Read(name);
  const base::FilePath copy = w.Home().AppendASCII("copy"), away = w.Home().AppendASCII("away");
  Write(copy.AppendASCII(kFile), kOld);
  Write(copy.AppendASCII(sync::kConfigMarkerName), third);
  {
    bool exchanged = false, swapped = false;
    const crescent::fs::FaultHook hook_copy = [&](const std::string& op, const std::string& path) {
      exchanged = exchanged || op == "exchange";
      // (The flush of the config folder after the old file is in config-backups/ is the last thing before the marker.)
      if (exchanged && !swapped && op == "fsync" && path == w.Config().value()) swapped = base::Move(w.Config(), away) && base::Move(copy, w.Config());
      return 0;
    };
    const crescent::fs::ScopedFaults faults(&hook_copy);
    written = crescent::WriteConfigEntries(w.Config(), kFile, w.NotesFile(), read, w.Plan(read, "\"large\""), /*cancel=*/nullptr);
    Check(swapped, "a copy has the place");
  }
  Check(written.result.outcome == sync::EntryWrite::kWritten && !written.result.settled && Read(name) == third && Read(w.File()) == kOld && w.Kept().intents.size() == 1, "the marker of another folder is not renewed");
  Check(base::DeletePathRecursively(w.Config()) && base::Move(away, w.Config()), "the first one is back");
  Check(settle().settled && Read(w.File()) == kNew && Read(name) != third, "and is marked then");
  know();
  read = w.ReadFile();
  Check(w.WriteSteps(read, w.Plan(read, "\"compact\"")).result.settled, "and back to the old value");

  // An older copy was put back, and the notes cannot be saved: the old marker stays until they say that the folder is another.
  know();
  Write(w.File(), kNew);
  Write(name, before);
  const sync::EntryNotes noted = w.Kept();
  {
    const crescent::fs::FaultHook no_notes = [&](const std::string& op, const std::string& path) { return op == "rename" && path.find("notes.json") != std::string::npos ? EIO : 0; };
    const crescent::fs::ScopedFaults faults(&no_notes);
    const ConfigEntriesRead unsaved = crescent::ReadConfigEntries(w.Config(), kFile, w.NotesFile(), w.Known(), &saves);
    Check(!unsaved.problem.empty() && !unsaved.settled && Read(name) == before && w.Kept() == noted, "notes that could not be saved leave the marker as it was: " + unsaved.problem);
  }
  const ConfigEntriesRead changed = settle();
  Check(changed.settled && changed.folder_changed && changed.notes.entries.at(kSize).base == sync::kEntryUnsure && crescent::ReadFolderMarker(w.Config()).marker == changed.notes.marker, "so the next look still sees it");
  fails = true;
  Write(name, before);
  const ConfigEntriesRead twice = settle();
  Check(twice.folder_changed && !twice.settled && !twice.problem.empty() && w.Kept().marker == twice.notes.marker && Read(name) == before, "notes that were saved without the marker");
  fails = false;
  Check(settle().folder_changed, "see it again too");
}

// Another folder gets the place of the config folder while a write is made: nothing of it is copied or moved, and what the write left is settled when the first one is back.
void AnotherFolderDuringAWrite() {
  if (!crescent::fs::FaultsAvailable()) return;  // an official build
  for (const std::string& at : {std::string("fsync"), std::string("exchange")}) {
    World w;
    Write(w.File(), kOld);
    w.Agree();
    w.Start(w.Options());
    const ConfigEntriesRead read = w.ReadFile();
    const base::FilePath other = w.Home().AppendASCII("other"), away = w.Home().AppendASCII("away");
    Write(other.AppendASCII(kFile), kNew);
    std::string beside;
    const crescent::fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
      if (op != at || !beside.empty()) return 0;
      // (Its own file with the very name, so that a move by the path would take it.)
      beside = op == "exchange" ? base::FilePath(path).BaseName().value() : "none";
      Write(other.AppendASCII(beside), "of another");
      Check(base::Move(w.Config(), away) && base::Move(other, w.Config()), at + ": another folder has the place");
      return 0;
    };
    ConfigEntriesWritten written;
    {
      const crescent::fs::ScopedFaults faults(&hook);
      written = crescent::WriteConfigEntries(w.Config(), kFile, w.NotesFile(), read, w.Plan(read, "\"large\""), /*cancel=*/nullptr);
    }
    Check(Read(w.File()) == kNew && Read(w.Config().AppendASCII(beside)) == "of another" && !base::PathExists(w.Config().AppendASCII(sync::kConfigBackupsFolderName)), at + ": nothing in it is touched");
    Check(base::Move(w.Config(), other) && base::Move(away, w.Config()), at + ": the first one is back");
    if (at == "fsync") {
      Check(written.result.outcome == sync::EntryWrite::kNoCopy && Read(w.File()) == kOld && w.Kept().intents.empty(), "without a copy of the very file nothing is written");
    } else {
      Check(written.result.outcome == sync::EntryWrite::kWritten && !written.result.settled && w.Kept().intents.size() == 1, "what was replaced could not be moved, and the notes know it");
      const ConfigEntriesRead back = w.ReadFile();
      Check(back.settled && Read(w.File()) == kNew && w.Copies("replaced") == std::vector<std::string>{std::string("settings.toml:") + kOld}, "it is moved when the folder is back");
    }
  }
}

// An older copy of the folder gets its place at each call of the file system after the folder's marker was looked at. The copy keeps its own marker and gets no other file, the notes are not
// saved for it while the marker is written, and what is read or written is never a mix of the two. The next look knows it for what it is.
void AFolderInThePlaceGetsNoMarker() {
  if (!crescent::fs::FaultsAvailable()) return;  // an official build
  for (const std::string& way : {std::string("a first look"), std::string("a look"), std::string("a look at a changed folder"), std::string("a plan with nothing to write"), std::string("a take")}) {
    int during_the_marker = 0;
    bool ended = false;
    for (int at = 1; !ended; ++at) {
      const std::string name = way + ", call " + std::to_string(at);
      World w;
      Write(w.File(), kOld);
      const base::FilePath marker = w.Config().AppendASCII(sync::kConfigMarkerName), other = w.Home().AppendASCII("other");
      crescent::ConfigSaves saves;
      auto look = [&] {
        ConfigEntriesKnown known = At(ConfigEntriesKnown(), "vault");
        if (const sync::EntryNotes kept = w.Kept(); !kept.id.empty()) known.checkpoint = sync::EntryCheckpoint{kept.id, kept.count};
        known.rows = way == "a first look" ? std::vector<std::string>() : std::vector<std::string>{kSize};
        return crescent::ReadConfigEntries(w.Config(), kFile, w.NotesFile(), known, &saves);
      };
      auto write = [&](const ConfigEntriesRead& read, const std::string& value) { return crescent::WriteConfigEntries(w.Config(), kFile, w.NotesFile(), read, w.Plan(read, value), /*cancel=*/nullptr); };
      ConfigEntriesRead read;
      std::string older;
      if (way != "a first look") {
        read = look();
        older = Read(marker);
        if (way != "a plan with nothing to write") {
          write(read, "\"compact\"");
          read = look();
          Check(Read(marker) != older, name + ": the copy is an older one");
        } else {
          older.replace(0, 1, older[0] == 'a' ? "b" : "a");  // (there is no older one yet: another folder's)
        }
        Write(other.AppendASCII(sync::kConfigMarkerName), older);
      }
      if (way == "a look at a changed folder") Write(marker, std::string(32, 'c') + " 1\n");
      Write(other.AppendASCII(kFile), kNew);
      const sync::EntryNotes before = w.Kept();
      int calls = 0;
      bool seen = false, swapped = false, in_the_marker = false;
      const crescent::fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
        if (seen && !swapped && ++calls == at) {
          swapped = base::Move(w.Config(), w.Home().AppendASCII("away")) && base::Move(other, w.Config());
          in_the_marker = op == "rename" && path.find(sync::kConfigMarkerTempPrefix) != std::string::npos;
        }
        seen = seen || path == marker.value();
        return 0;
      };
      ConfigEntriesRead got;
      ConfigEntriesWritten written;
      const bool writes = way == "a plan with nothing to write" || way == "a take";
      {
        const crescent::fs::ScopedFaults faults(&hook);
        if (writes) written = write(read, way == "a take" ? "\"large\"" : "\"compact\"");
        else got = look();
      }
      ended = !swapped;
      if (ended) {
        Check(at > 5, name + ": there were calls");
        continue;
      }
      Check(Read(marker) == older && base::PathExists(marker) == !older.empty() && Read(w.File()) == kNew, name + ": the folder that is there now is as it was");
      base::FileEnumerator all(w.Config(), true, base::FileEnumerator::FILES);
      int files = 0;
      for (base::FilePath path = all.Next(); !path.empty(); path = all.Next()) ++files;
      // (A copy that is kept of the old text can land in it: it is no file of the person's.)
      Check(files == (older.empty() ? 1 : 2) || way == "a take", name + ": with no other file: " + std::to_string(files));
      if (!writes) Check(!got.settled || got.file.text == kOld, name + ": the notes of one folder do not go with the file of the other");
      if (in_the_marker) {
        ++during_the_marker;
        const std::string& problem = writes ? written.problem : got.problem;
        if (way == "a take") {
          Check(!written.result.settled && w.Kept().intents.size() == 1 && w.Kept().marker == before.marker, name + ": the write stays under way in the notes");
        } else {
          Check(problem.find("in the place of this one") != std::string::npos, name + ": and that is said: " + problem);
          if (way != "a look at a changed folder") Check(w.Kept() == before, name + ": the notes are as they were");
        }
      }
      if (w.Kept().entries.empty()) continue;  // nothing was in common yet
      const ConfigEntriesRead next = look();
      Check(next.folder_changed || !next.settled, name + ": the next look does not take it for the first one");
    }
    Check(during_the_marker == (way == "a look" ? 0 : 1), way + ": also while the marker is written: " + std::to_string(during_the_marker));
  }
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
  const ConfigEntriesWritten written = crescent::WriteConfigEntries(w.Config(), kFile, w.NotesFile(), read, steps, /*cancel=*/nullptr);
  Check(written.result.outcome == sync::EntryWrite::kChanged && written.result.settled && Read(w.File()) == kOld && w.Copies("replaced").empty(), "is not written into");
  Check(base::DeletePathRecursively(w.Config()), "gone");
  ConfigEntriesRead again = read;
  again.notes = w.Kept();
  Check(crescent::WriteConfigEntries(w.Config(), kFile, w.NotesFile(), again, steps, /*cancel=*/nullptr).result.outcome == sync::EntryWrite::kChanged && !base::PathExists(w.Config()), "and a folder that went is not made again for it");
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
  TheCommandsAreReadFirst();
  TheLocalCommandsCount();
  TheLocalCommandsAtTheWrite();
  ACommandArrives();
  TheHomeFolderBehindALink();
  WhatIsHeldChangesNothing();
  TheModesArriveAndGo();
  WhatIsLeftAlone();
  CutShort();
  TheNotesOnTheDiskCount();
  TheFolderIsKnown();
  WhatWasLeftIsTold();
  TheSavesAreListed();
  TheListOfTheSavesIsBounded();
  TheSendIsLookedAt();
  AReadGivenUp();
  OneWrite();
  SendingMakesNoFolder();
  TheMarkerIsLast();
  AnotherFolderDuringAWrite();
  AFolderInThePlaceGetsNoMarker();
  LostNotes();
  AnotherFolder();
  NineArriveWithAModeOn();
  std::cout << g_checks << " checks, " << g_failures << " failures" << std::endl;
  return g_failures == 0 ? 0 : 1;
}
