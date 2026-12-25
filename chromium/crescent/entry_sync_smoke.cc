// Copyright 2026 Crescent Authors. MIT License.
// "Sync my customizations" as the browser carries it out (entry_sync_host.h): two computers, each with a real config service on real files, a history and Local State of its own, and a real
// Hub between them (no sockets). What is decided, and when, is native/core/sync/test/entry_host_test.cc's; here is what only the browser's half can get wrong:
//   * off, nothing is asked, read or kept; on, an edit of one computer is in the other's file, and that is in its history as sync's change;
//   * of two edits one is asked, the answer is what is written, and a button that was drawn for other versions writes nothing;
//   * an undo of what arrived is an edit: it reaches the other computer, and nothing goes back and forth afterwards;
//   * a question is answered once, by the first press in any window; what is undone after it was read is not sent, also while the replica
//     pulls before it makes or sends the command;
//   * off again, nothing more leaves or arrives; a write that is still queued when the switch, the Hub or the account goes is not made, and neither is a command that waits on the vault's
//     sequence, also when the browser ends;
//   * an answer that never comes is given up after a while, and a late one is not heard;
//   * a rule and a menu entry arrive as a setting does, one that names a program stays, and the service knows which entries came from another computer, also right after a start;
//   * a panel arrives without open_at_start, a widget with a program stays, and a mode arrives and is not on; the one that is on changes in place, and one that goes is off;
//   * a command arrives and is in no file and runs nothing until the person adds it, for the version they read; one with a program stays;
//   * what is kept in Local State is there after a restart, and a file that may have been left in another config folder is there before the notes forget it.
// Everything lives in temporary folders, with a HOME of its own.
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/environment.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/location.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/run_loop.h"
#include "base/task/sequenced_task_runner.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/time/time.h"
#include "base/values.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/pref_service_factory.h"
#include "components/prefs/testing_pref_store.h"
#include "crescent/config_history.h"
#include "crescent/config_service.h"
#include "crescent/entry_sync_host.h"
#include "crescent/theme_test_support.h"
#include "crescent/workspace_prefs.h"
#include <native/core/sync/entry_host.h>
#include <native/core/sync/test/entry_net.h>

namespace {

using crescent::ConfigService;
using crescent::ConfigServiceOptions;
using crescent::EntrySyncHost;
using Question = crescent::sync::EntryStep::Question;
using Net = crescent::sync::entry_test::Net;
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

constexpr char kFile[] = "settings.toml";
constexpr char kColumns[] = "appearance.favorite_columns";
constexpr char kAccount[] = "account";

std::string Sized(const std::string& size) { return "# mine\n[appearance]\ntab_size = \"" + size + "\"  # the tabs\n"; }

std::string Columns(int count) { return "[appearance]\nfavorite_columns = " + std::to_string(count) + "\n"; }

std::string Read(const base::FilePath& path) {
  std::string text;
  base::ReadFileToString(path, &text);
  return text;
}

// The files are read and written on the pool, which runs only when a test lets time pass (QUEUED).
struct Computer {
  Computer(Net* net, size_t index, base::test::TaskEnvironment* tasks) : net(net), index(index), tasks(tasks) {
    Check(dir.CreateUniqueTempDir() && base::CreateDirectory(Data()) && base::CreateDirectory(Config()), "folders");
    store = base::MakeRefCounted<TestingPrefStore>();
    store->SetInitializationCompleted();
    place.available = true;
    place.owner.kind = sync::ConfigOwnerRead::Kind::kPresent;
    place.owner.owner = sync::ConfigOwner{kAccount, net->VaultId()};
    place.party = sync::ConfigParty{kAccount, net->VaultId()};
  }
  base::FilePath Data() const { return dir.GetPath().AppendASCII("data"); }
  base::FilePath Config() const { return dir.GetPath().AppendASCII("home").AppendASCII("config"); }
  base::FilePath Notes() const { return Data().AppendASCII("Crescent Entry Sync.json"); }
  std::string Text() const { return Read(Config().AppendASCII(kFile)); }

  void Start() {
    auto registry = base::MakeRefCounted<PrefRegistrySimple>();
    crescent::RegisterSetupAndMovePrefs(registry.get());
    PrefServiceFactory factory;
    factory.set_user_prefs(store);
    local = factory.Create(registry);
    ConfigServiceOptions options;
    options.config_folder = Config();
    options.home_folder = dir.GetPath().AppendASCII("home");
    options.history_data_folder = Data();
    options.debounce = base::Milliseconds(100);
    options.entry_notes_file = Notes();
    if (const std::optional<sync::EntryCheckpoint> kept = crescent::ReadEntryCheckpoint(local.get())) {
      options.entry_notes_id = kept->id;
      options.entry_notes_count = kept->count;
    }
    service = std::make_unique<ConfigService>(std::move(options));
    service->Start();
    tasks->RunUntilIdle();
    Check(service->loaded(), "the files are read");
    EntrySyncHost::Options entries;
    entries.place = base::BindLambdaForTesting([this] { return place; });
    entries.call = base::BindRepeating(&Computer::Ask, base::Unretained(this));
    entries.config = base::BindLambdaForTesting([this] { return service.get(); });
    entries.local_state = local.get();
    entries.notes_file = Notes();
    host = std::make_unique<EntrySyncHost>(std::move(entries));
    changes = host->Subscribe(base::BindLambdaForTesting([this] { ++told; }));
    config_changes = service->Subscribe(base::BindRepeating(&EntrySyncHost::Look, base::Unretained(host.get())));
    host->Look();
  }
  void Stop() {
    config_changes = {};
    changes = {};
    host.reset();
    service.reset();
    local.reset();
    held.Reset();
    posted.Reset();
    tasks->RunUntilIdle();
  }
  // Through the replica or the Hub, as config_sync_glue.cc asks.
  void Ask(std::function<bool()> wanted, const std::string& action, const std::string& args, base::OnceCallback<void(std::string)> done) {
    asked.push_back(action);
    if (silent) {
      late = std::move(done);
      return;
    }
    if (action == "entryCommand" && hold_command) {
      hold_command = false;
      posted = base::BindOnce(&Computer::Reach, base::Unretained(this), std::move(wanted), action, args, std::move(done));
      return;
    }
    Reach(std::move(wanted), action, args, std::move(done));
  }
  // On the vault's own sequence.
  void Reach(std::function<bool()> wanted, const std::string& action, const std::string& args, base::OnceCallback<void(std::string)> done) {
    if (action == "status" && index != 0) net->Pull(index);
    std::string answer;
    if (index == 0) {
      answer = net->TextWhile(0, action == "flush" ? "sync" : action, args, wanted);
    } else {
      answer = sync::AskReplicaForEntries([&](const std::string& what, const std::string& with) { return net->TextWhile(index, what, with, wanted); },
                                          [](const std::string&, const std::string&) { return std::string(); }, action, args);
    }
    base::OnceClosure reply = base::BindOnce(std::move(done), std::move(answer));
    if (action == "entryRecords" && hold_rows > 0 && --hold_rows == 0) {
      held = std::move(reply);
      return;
    }
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, std::move(reply));
  }
  int Asked(const std::string& action) const {
    int count = 0;
    for (const std::string& one : asked) count += one == action;
    return count;
  }
  void Switch(bool on) {
    place.on = on;
    host->Look();
  }
  // An edit in an editor.
  void Save(const std::string& text) {
    Check(base::WriteFile(Config().AppendASCII(kFile), text), "the person saves");
    service->ReloadAll();
  }
  std::vector<sync::EntryShown> Questions(Question question) const { return sync::EntriesAsked(host->view(), question); }
  std::string Newest() const {
    const crescent::ConfigHistoryRows read = crescent::ReadConfigHistoryRows(Data(), 1);
    return read.rows.empty() ? std::string("none") : read.rows.front().files + " by " + read.rows.front().source;
  }
  // Undoes the newest change, as Settings > Advanced > Changes does.
  void UndoNewest() {
    const crescent::ConfigHistoryRows read = crescent::ReadConfigHistoryRows(Data(), 1);
    Check(!read.rows.empty(), "there is a change to undo");
    if (read.rows.empty()) return;
    std::unique_ptr<crescent::ConfigUndo> undo;
    service->PlanUndo(read.rows.front().n, /*back_to_before=*/false, base::BindLambdaForTesting([&](std::unique_ptr<crescent::ConfigUndo> planned) { undo = std::move(planned); }));
    tasks->RunUntilIdle();
    Check(undo && undo->problem.empty(), "an undo is planned");
    if (!undo) return;
    bool done = false;
    service->CarryOutUndo(std::move(undo), base::BindLambdaForTesting([&](crescent::ConfigUndoResult) { done = true; }));
    tasks->RunUntilIdle();
    Check(done, "and carried out");
  }

  const raw_ptr<Net> net;
  const size_t index;
  const raw_ptr<base::test::TaskEnvironment> tasks;
  base::ScopedTempDir dir;
  scoped_refptr<TestingPrefStore> store;  // Local State's, which outlives a restart
  std::unique_ptr<PrefService> local;
  std::unique_ptr<ConfigService> service;
  std::unique_ptr<EntrySyncHost> host;
  base::CallbackListSubscription changes, config_changes;
  sync::EntryPlace place;
  std::vector<std::string> asked;
  int told = 0;
  bool silent = false;  // no answer comes; the last one that would have is `late`
  base::OnceCallback<void(std::string)> late;
  int hold_rows = 0;  // the answer to so many-th `entryRecords` waits in `held`
  base::OnceClosure held;
  bool hold_command = false;  // the next command waits in `posted`, before it reaches the vault
  base::OnceClosure posted;
};

// The line of the settings, whatever other files have.
bool SettingIsSynced(const Computer& computer) {
  const std::string count = sync::EntryCountText(computer.host->view());
  return count == "Settings: 1 synced" || count.starts_with("Settings: 1 synced\n");
}

struct World {
  explicit World(base::test::TaskEnvironment* tasks) : tasks(tasks), net(1), a(&net, 0, tasks), b(&net, 1, tasks) {
    Check(net.broken.empty(), "the vault: " + net.broken);
  }
  ~World() {
    a.Stop();
    b.Stop();
  }
  // Long enough for a poll, the quiet time, the send, and the other computer's poll and write.
  void Settle() { tasks->FastForwardBy(base::Seconds(100)); }
  void InStep(const std::string& text = Sized("compact")) {
    for (Computer* computer : {&a, &b}) {
      Check(base::WriteFile(computer->Config().AppendASCII(kFile), text), "a settings file");
      computer->Start();
      computer->Switch(true);
    }
    Settle();
    Check(SettingIsSynced(a) && SettingIsSynced(b), "both are in step");
    for (Computer* computer : {&a, &b}) computer->asked.clear();
  }

  const raw_ptr<base::test::TaskEnvironment> tasks;
  Net net;
  Computer a, b;  // the Hub's own computer, and one that joined
};

void TheSwitch(base::test::TaskEnvironment* tasks) {
  World w(tasks);
  Check(base::WriteFile(w.a.Config().AppendASCII(kFile), Sized("large")), "a settings file");
  w.a.Start();
  w.b.Start();
  w.a.Save(Sized("default"));
  w.Settle();
  Check(w.a.asked.empty() && w.b.asked.empty() && !base::PathExists(w.a.Notes()) && w.a.local->GetDict(crescent::kEntrySyncPref).empty() && w.b.Text().empty(), "off: nothing is asked, read, kept or written");
  Check(!base::PathExists(w.a.Config().AppendASCII(".sync-marker")), "and the config folder has no marker");
  w.a.Switch(true);
  w.b.Switch(true);
  w.Settle();
  Check(w.b.Text().find("tab_size = \"default\"") != std::string::npos, "on: what one has is in the other's file: " + w.b.Text());
  Check(w.b.told > 0 && w.b.host->view().on && w.b.host->view().problem.empty(), "and Settings hears of it: " + w.b.host->view().problem);
  Check(w.b.Newest() == "settings.toml by sync", "the history has it as sync's: " + w.b.Newest());
  w.a.Save(Sized("large"));
  w.Settle();
  Check(w.b.Text().find("tab_size = \"large\"") != std::string::npos && w.a.Text() == Sized("large"), "an edit arrives");

  w.b.Switch(false);
  w.Settle();
  w.b.asked.clear();
  w.a.Save(Sized("compact"));
  w.b.Save(Sized("default"));
  w.Settle();
  Check(w.b.Asked("entryCommand") == 0 && w.b.Text() == Sized("default") && w.a.Text() == Sized("compact") && !w.b.host->view().on, "off again: nothing leaves and nothing arrives");
}

void AQuestion(base::test::TaskEnvironment* tasks) {
  World w(tasks);
  w.InStep(Columns(6));
  w.b.place.available = false;  // away, so that both edit
  w.b.host->Look();
  w.a.Save(Columns(3));
  w.b.Save(Columns(4));
  w.Settle();
  w.b.place.available = true;
  w.b.host->Look();
  w.Settle();
  const std::vector<sync::EntryShown> asked = w.b.Questions(Question::kDiffers);
  Check(asked.size() == 1 && asked.front().id == kColumns && asked.front().value == "4" && asked.front().record_value == "3", "both edited: it is asked, with both versions");
  Check(w.b.Text() == Columns(4) && w.a.Text() == Columns(3) && w.b.Asked("entryCommand") == 0, "and nothing is written or sent");
  // The other computer changes its mind before the button is pressed: the button is for the version that was shown.
  base::RepeatingClosure drawn = w.b.host->AnswerTo(asked, /*use_here=*/false);
  w.a.Save(Columns(5));
  w.Settle();
  drawn.Run();
  w.Settle();
  Check(w.b.Text() == Columns(4) && w.b.Asked("entryCommand") == 0, "an answer to another version writes nothing: " + w.b.Text());
  const std::vector<sync::EntryShown> again = w.b.Questions(Question::kDiffers);
  Check(again.size() == 1 && again.front().record_value == "5", "and it is asked anew");
  w.b.host->AnswerTo(again, /*use_here=*/false).Run();
  Check(w.b.Questions(Question::kDiffers).empty(), "answered");
  w.Settle();
  Check(w.b.Text() == Columns(5) && w.b.Asked("entryCommand") == 0 && w.b.Newest() == "settings.toml by sync", "the version that was shown is written: " + w.b.Text());
  drawn.Run();
  w.Settle();
  Check(w.b.Text() == Columns(5) && w.a.Text() == Columns(5), "an old button does nothing");
}

// Two windows draw the same question. The first press counts, and the other window's buttons do nothing any more, whatever they say.
void TwoWindows(base::test::TaskEnvironment* tasks) {
  for (const bool here : {false, true}) {
    World w(tasks);
    w.InStep(Columns(6));
    w.b.place.available = false;
    w.b.host->Look();
    w.a.Save(Columns(3));
    w.b.Save(Columns(4));
    w.Settle();
    w.b.place.available = true;
    w.b.host->Look();
    w.Settle();
    const std::vector<sync::EntryShown> asked = w.b.Questions(Question::kDiffers);
    Check(asked.size() == 1, "it is asked");
    const base::RepeatingClosure one = w.b.host->AnswerTo(asked, here), other = w.b.host->AnswerTo(asked, !here);
    one.Run();
    other.Run();
    one.Run();
    w.Settle();
    const std::string wanted = Columns(here ? 4 : 3);
    Check(w.b.Text() == wanted && w.a.Text() == wanted, "the first press counts: " + w.b.Text() + w.a.Text());
    other.Run();
    w.Settle();
    Check(w.b.Text() == wanted && w.a.Text() == wanted, "and one that comes later still does nothing");
  }
}

// Taken out, "Remove on all computers", and put back after Crescent has read the file: the line stays, here and everywhere.
void PutBackAfterTheRead(base::test::TaskEnvironment* tasks) {
  World w(tasks);
  w.InStep();
  w.b.Save("# mine\n");
  w.Settle();
  const std::vector<sync::EntryShown> asked = w.b.Questions(Question::kGone);
  Check(asked.size() == 1, "a setting that was taken out is asked about");
  w.b.hold_rows = 2;
  w.b.host->AnswerTo(asked, /*use_here=*/true).Run();
  tasks->RunUntilIdle();
  Check(!w.b.held.is_null(), "the file was read, and the rows are on their way");
  if (w.b.held.is_null()) return;
  w.b.Save(Sized("compact"));
  std::move(w.b.held).Run();
  w.Settle();
  Check(w.b.Asked("entryCommand") == 0 && w.a.Text() == Sized("compact") && w.b.Text() == Sized("compact"), "nothing goes out: " + w.a.Text());
  Check(w.b.Questions(Question::kGone).empty() && SettingIsSynced(w.b), "and it is in step again");
  // With the line still out, the same press removes it.
  w.b.Save("# mine\n");
  w.Settle();
  w.b.host->AnswerTo(w.b.Questions(Question::kGone), /*use_here=*/true).Run();
  w.Settle();
  Check(w.a.Text().find("tab_size") == std::string::npos && w.b.Asked("entryCommand") == 1, "one that stays out is removed everywhere");
}

// The person saves while the replica pulls, at each request before the command is sent. Nothing on this computer's other sequences runs in between.
void AnEditDuringThePull(base::test::TaskEnvironment* tasks) {
  for (const bool deletion : {false, true}) {
    for (const int stop : {1, 2}) {
      const std::string name = std::string(deletion ? "a deletion" : "a value") + ", at pull " + std::to_string(stop);
      World w(tasks);
      w.InStep();
      w.b.hold_command = true;
      w.b.Save(deletion ? "# mine\n" : Sized("large"));
      w.Settle();
      if (deletion) {
        w.b.host->AnswerTo(w.b.Questions(Question::kGone), /*use_here=*/true).Run();
        w.Settle();
      }
      Check(!w.b.posted.is_null(), name + ": the command is on its way to the replica");
      if (w.b.posted.is_null()) continue;
      int pulls = 0;
      w.net.computers[1].tap = [&](const sync::HttpRequest& request) {
        if (request.target.find("/v2/ops?") == 0 && ++pulls == stop) Check(base::WriteFile(w.b.Config().AppendASCII(kFile), Sized("compact")), "the person saves");
        return Net::Fate::kPass;
      };
      std::move(w.b.posted).Run();
      w.net.computers[1].tap = nullptr;
      Check(pulls >= stop && w.net.Vault(0).records.at("cfg.set.appearance.tab_size").value == "\"compact\"", name + ": nothing of it is in the vault");
      w.b.service->ReloadAll();
      w.Settle();
      Check(w.a.Text() == Sized("compact") && w.b.Text() == Sized("compact") && w.b.Questions(Question::kGone).empty() && !w.b.host->view().waiting, name + ": and the line stays everywhere: " + w.a.Text());
    }
  }
}

void AnUndo(base::test::TaskEnvironment* tasks) {
  World w(tasks);
  w.InStep();
  w.a.Save(Sized("large"));
  w.Settle();
  Check(w.b.Text() == Sized("large") && w.b.Newest() == "settings.toml by sync", "a change arrived");
  w.b.UndoNewest();
  Check(w.b.Text() == Sized("compact"), "it is undone here");
  w.Settle();
  Check(w.a.Text() == Sized("compact") && w.b.Text() == Sized("compact"), "and on the other computer, as an edit is");
  const int sent = w.a.Asked("entryCommand") + w.b.Asked("entryCommand");
  Check(sent == 2, "one change and one undo were sent: " + std::to_string(sent));
  w.Settle();
  w.Settle();
  Check(w.a.Asked("entryCommand") + w.b.Asked("entryCommand") == sent && w.a.Questions(Question::kDiffers).empty() && w.b.Questions(Question::kDiffers).empty(), "and nothing goes back and forth");
}

// The write is queued on the config folder's sequence when the ground goes.
void AQueuedWrite(base::test::TaskEnvironment* tasks) {
  const std::vector<std::pair<std::string, base::RepeatingCallback<void(sync::EntryPlace*)>>> ways = {
      {"the switch", base::BindRepeating([](sync::EntryPlace* place) { place->on = false; })},
      {"the Hub", base::BindRepeating([](sync::EntryPlace* place) { place->available = false; })},
      {"a move", base::BindRepeating([](sync::EntryPlace* place) { place->held = true; })},
      {"another account", base::BindRepeating([](sync::EntryPlace* place) { place->party.account = "another"; })},
      {"another link", base::BindRepeating([](sync::EntryPlace* place) { place->owner.owner.account = "another"; })},
      {"nothing", base::BindRepeating([](sync::EntryPlace*) {})}};
  for (const auto& [name, go] : ways) {
    World w(tasks);
    w.InStep();
    const int64_t before_edit = w.net.Head();
    w.a.Save(Sized("large"));
    for (int second = 0; second < 60 && w.net.Head() == before_edit; ++second) tasks->FastForwardBy(base::Seconds(1));
    Check(w.net.Head() != before_edit && !w.b.host->busy() && w.b.Text() == Sized("compact"), name + ": the edit is in the vault, and not here yet");
    w.b.hold_rows = 2;  // the first ones are for the notes, the second ones for the plan
    w.b.host->Look();
    tasks->RunUntilIdle();
    Check(!w.b.held.is_null() && w.b.Text() == Sized("compact"), name + ": the rows are on their way");
    if (w.b.held.is_null()) continue;
    std::move(w.b.held).Run();
    base::RunLoop().RunUntilIdle();  // the plan is made and the write is asked for; the pool does not run
    Check(w.b.Text() == Sized("compact"), name + ": the write waits");
    const sync::EntryPlace before = w.b.place;
    go.Run(&w.b.place);
    w.b.host->Look();
    w.b.place = before;  // back before the write is reached: what was planned is not made all the same
    w.b.hold_rows = 1;   // and the pass that follows, which may make it, waits for its rows
    tasks->RunUntilIdle();
    Check(w.b.Text() == Sized(name == "nothing" ? "large" : "compact"), name + ": " + w.b.Text());
    w.b.hold_rows = 0;
    if (!w.b.held.is_null()) std::move(w.b.held).Run();
    w.Settle();
    Check(w.b.Text() == Sized("large"), name + ": the next pass makes it");
  }
}

// The command waits on the vault's own sequence when the ground goes.
void APostedCommand(base::test::TaskEnvironment* tasks) {
  const std::vector<std::pair<std::string, base::RepeatingCallback<void(Computer*)>>> ways = {
      {"the switch", base::BindRepeating([](Computer* computer) { computer->place.on = false; })},
      {"the link", base::BindRepeating([](Computer* computer) { computer->place.owner.owner.account = "another"; })},
      {"another account", base::BindRepeating([](Computer* computer) { computer->place.party.account = "another"; })},
      {"no answer", base::BindRepeating([](Computer* computer) { computer->tasks->FastForwardBy(EntrySyncHost::kTaskTimeout); })},
      {"the end of the browser", base::BindRepeating([](Computer* computer) {
         computer->config_changes = {};
         computer->changes = {};
         computer->host.reset();
       })},
      {"nothing", base::BindRepeating([](Computer*) {})}};
  for (const auto& [name, go] : ways) {
    World w(tasks);
    w.InStep();
    w.b.hold_command = true;
    w.b.Save(Sized("large"));
    tasks->FastForwardBy(base::Seconds(40));
    Check(!w.b.posted.is_null(), name + ": the command waits");
    if (w.b.posted.is_null()) continue;
    const sync::EntryPlace before = w.b.place;
    base::OnceClosure posted = std::move(w.b.posted);
    w.b.hold_command = true;  // and so does one of the pass that follows
    go.Run(&w.b);
    if (w.b.host) w.b.host->Look();
    w.b.place = before;  // back before it is reached
    const int64_t head = w.net.Head();
    std::move(posted).Run();
    Check((w.net.Head() != head) == (name == "nothing"), name + ": no command is made after that");
    if (!w.b.host) continue;
    w.b.hold_command = false;
    if (!w.b.posted.is_null()) std::move(w.b.posted).Run();
    w.Settle();
    w.Settle();
    Check(w.a.Text() == Sized("large"), name + ": back, the edit is sent: " + w.a.Text());
  }
}

// A move holds the place, and says so with a notice that also comes for many other reasons, before it queues its freeze.
void APauseForAMove(base::test::TaskEnvironment* tasks) {
  for (const bool pauses : {true, false}) {
    const std::string name = pauses ? "a pause" : "a notice of something else";
    World w(tasks);
    w.InStep();
    w.b.host->PlaceMayHaveChanged();
    Check(!w.b.host->busy(), name + ": without a pass it begins none");
    w.b.hold_command = true;
    w.b.Save(Sized("large"));
    tasks->FastForwardBy(base::Seconds(40));
    Check(!w.b.posted.is_null() && w.b.host->busy(), name + ": the command waits");
    if (w.b.posted.is_null()) continue;
    base::OnceClosure posted = std::move(w.b.posted);
    w.b.place.held = pauses;
    w.b.host->PlaceMayHaveChanged();
    w.b.place.held = false;  // it can be over before the command is reached: that pass is given up all the same
    w.b.host->PlaceMayHaveChanged();
    const int64_t head = w.net.Head();
    w.b.hold_command = true;
    std::move(posted).Run();
    Check((w.net.Head() == head) == pauses, name + (pauses ? ": no command is made" : ": the command is made"));
    base::RunLoop().RunUntilIdle();
    w.b.hold_command = false;
    if (!w.b.posted.is_null()) std::move(w.b.posted).Run();
    w.Settle();
    w.Settle();
    Check(w.a.Text() == Sized("large"), name + ": then the edit is sent: " + w.a.Text());
  }
  // A pass with nothing to send makes none after it, so one more would be the notice's.
  World w(tasks);
  w.InStep();
  w.b.host->Look();
  tasks->FastForwardBy(base::Seconds(1));
  Check(!w.b.host->busy(), "a pass alone is over soon");
  const int before = w.b.Asked("status");  // of one pass: each file asks for itself
  w.b.asked.clear();
  w.b.silent = true;
  w.b.host->Look();
  Check(w.b.host->busy() && !w.b.late.is_null(), "a pass waits for its first answer");
  if (w.b.late.is_null()) return;
  w.b.silent = false;
  w.b.host->PlaceMayHaveChanged();
  w.b.Reach([] { return true; }, "status", "{}", std::move(w.b.late));
  tasks->FastForwardBy(base::Seconds(1));
  Check(!w.b.host->busy() && w.b.Asked("status") == before, "a notice that changes nothing makes no pass more: " + base::NumberToString(w.b.Asked("status")) + " for " + base::NumberToString(before));
}

void NoAnswer(base::test::TaskEnvironment* tasks) {
  World w(tasks);
  w.InStep();
  w.b.silent = true;
  w.b.host->Look();
  tasks->FastForwardBy(EntrySyncHost::kTaskTimeout - base::Seconds(1));
  Check(w.b.host->busy() && w.b.asked.size() == 1, "it waits for the answer");
  w.b.silent = false;
  base::OnceCallback<void(std::string)> late = std::move(w.b.late);
  w.a.Save(Sized("large"));
  w.Settle();
  Check(w.b.Text() == Sized("large"), "and then gives it up and looks again: " + w.b.Text());
  // Also not in the middle of the next pass, which waits for an answer of its own.
  w.b.silent = true;
  w.b.host->Look();
  const size_t asked = w.b.asked.size();
  std::move(late).Run("{\"ok\":true,\"vault\":\"another\",\"device\":\"another\"}");
  base::RunLoop().RunUntilIdle();
  Check(w.b.asked.size() == asked && w.b.host->busy() && w.b.host->view().problem.empty(), "the late answer is not heard");
}

void ARestart(base::test::TaskEnvironment* tasks) {
  World w(tasks);
  w.InStep();
  const base::DictValue kept = w.b.local->GetDict(crescent::kEntrySyncPref).Clone();
  sync::EntryNotes notes;
  Check(sync::ReadEntryNotes(Read(w.b.Notes()), &notes) == sync::EntryNotesRead::kOk && kept.FindString("id") && *kept.FindString("id") == notes.id && kept.FindString("count") &&
            *kept.FindString("count") == std::to_string(notes.count) && kept.FindString("vault") && *kept.FindString("vault") == w.net.VaultId(),
        "Local State says which notes there are");
  w.b.Stop();
  Check(base::DeleteFile(w.b.Notes()), "the notes go");
  w.a.Save(Sized("large"));
  w.Settle();  // it is sent before the other computer looks
  w.b.Start();
  w.Settle();
  Check(w.b.Questions(Question::kDiffers).size() == 1 && w.b.Text() == Sized("compact"), "notes that went while Crescent was closed are missed: what differs is asked");
  bool said = false;
  for (const std::string& line : sync::EntryLines(w.b.host->view())) said |= line.find("missing or old") != std::string::npos;
  Check(said, "and it is said why");
}

// The folder was another one, and a write in it was cut short.
void AnotherFolder(base::test::TaskEnvironment* tasks) {
  World w(tasks);
  w.InStep();
  w.b.Stop();
  sync::EntryNotes notes;
  Check(sync::ReadEntryNotes(Read(w.b.Notes()), &notes) == sync::EntryNotesRead::kOk, "the notes");
  const base::FilePath old_folder = w.b.dir.GetPath().AppendASCII("old");
  constexpr char kBeside[] = ".crescent-tmp-0123456789abcdef";
  Check(base::CreateDirectory(old_folder) && base::WriteFile(old_folder.AppendASCII(kBeside), "a save"), "an old folder");
  notes.config_folder = old_folder.value();
  notes.intents[kFile] = sync::EntryIntent{sync::EntryVersion(w.net.crypto(), "\"old\""), sync::EntryVersion(w.net.crypto(), "\"new\""), kBeside, {}, "", "", old_folder.value(), "1.2"};
  ++notes.count;
  Check(base::WriteFile(w.b.Notes(), sync::WriteEntryNotes(notes)), "notes with an open write there");
  w.b.Start();
  w.Settle();
  const std::string file = old_folder.AppendASCII(kBeside).value();
  const base::ListValue* left = w.b.local->GetDict(crescent::kEntrySyncPref).FindList("left");
  Check(left && left->size() == 1 && (*left)[0].is_string() && (*left)[0].GetString() == file, "the file is kept in Local State");
  sync::EntryNotes after;
  Check(sync::ReadEntryNotes(Read(w.b.Notes()), &after) == sync::EntryNotesRead::kOk && after.intents.empty() && after.config_folder == w.b.Config().value(), "and the notes are of this folder now");
  Check(w.b.host->view().left == std::vector<std::string>{file}, "and Settings says where it is");
  Check(base::DeleteFile(old_folder.AppendASCII(kBeside)), "the person takes it");
  w.Settle();
  Check(w.b.host->view().left.empty() && w.b.local->GetDict(crescent::kEntrySyncPref).FindList("left")->empty(), "then nothing more is said");
}

// The two other files, under the same switch.
void RulesAndMenus(base::test::TaskEnvironment* tasks) {
  World w(tasks);
  const auto file = [](const Computer& computer, const char* name) { return computer.Config().AppendASCII(name); };
  const auto commands = [](const std::string& docs) {
    return "{\"commands\": [{\"id\": \"user.docs\", \"title\": \"Docs\", " + docs + "}, {\"id\": \"user.build\", \"title\": \"Build\", \"run\": [\"/usr/bin/true\"]}]}";
  };
  constexpr char kMine[] = "# mine\n[menu.docs]\ncommand = \"user.docs\"  # the docs\n\n[menu.plain]\ncommand = \"tab.duplicate\"\n\n[menu.build]\ncommand = \"user.build\"\n";
  for (Computer* computer : {&w.a, &w.b}) Check(base::WriteFile(file(*computer, "commands.jsonc"), commands("\"url\": \"https://docs.example.com/\"")), "the commands");
  Check(base::WriteFile(file(w.b, "menus.toml"), "# theirs\n") && base::CreateDirectory(w.a.Config().AppendASCII("local")) &&
            base::WriteFile(w.a.Config().AppendASCII("local").AppendASCII("menus.toml"), "[menu.here]\ncommand = \"tab.duplicate\"\n"),
        "files of their own");
  w.InStep();
  Check(base::WriteFile(file(w.a, "rules.toml"), "# mine\n[rule.quiet]\ncontains = \"/nopeek\"  # here\npeek = false\n") && base::WriteFile(file(w.a, "menus.toml"), kMine), "the person saves");
  w.a.service->ReloadAll();
  w.Settle();
  w.Settle();
  const std::string rules = Read(file(w.b, "rules.toml")), menus = Read(file(w.b, "menus.toml"));
  Check(rules.find("[rule.quiet]") != std::string::npos && rules.find("mine") == std::string::npos && rules.find("# here") == std::string::npos, "the rule arrives, and no comment: " + rules);
  Check(w.b.service->rules_resolved() && w.b.service->rules_resolved()->rules.size() == 1, "and is in use");
  Check(menus.starts_with("# theirs\n") && menus.find("[menu.docs]") != std::string::npos && menus.find("[menu.plain]") != std::string::npos && menus.find("build") == std::string::npos &&
            menus.find("here") == std::string::npos,
        "of the menus, what names no program and is not in local/: " + menus);
  Check(Read(file(w.a, "menus.toml")) == kMine, "the file they came from is as it was");
  Check(w.b.Newest() == "menus.toml by sync" || w.b.Newest() == "rules.toml by sync", "the history has them as sync's: " + w.b.Newest());
  Check(sync::EntryCountText(w.a.host->view()) == "Settings: 1 synced\nRules: 1 synced\nCommands: 1 synced, 1 not synced\nMenus: 2 synced, 1 not synced", "each file is counted: " + sync::EntryCountText(w.a.host->view()));
  bool said = false;
  for (const std::string& line : sync::EntryLines(w.a.host->view())) said |= line.find("build: Names a program") != std::string::npos;
  Check(said, "and what stays says why");
  const std::set<std::string> arrived = {"docs", "plain"};
  Check(w.b.service->arrived_menu_nodes() == arrived && w.a.service->arrived_menu_nodes().empty(), "the computer they arrived at knows which came from another");

  // Its command starts a program there from now on. The row stays as it is, and nothing is sent for that.
  w.b.asked.clear();
  Check(base::WriteFile(file(w.b, "commands.jsonc"), commands("\"run\": [\"/usr/bin/true\"]")), "another command");
  w.b.service->ReloadAll();
  w.Settle();
  Check(w.b.Asked("entryCommand") == 0 && Read(file(w.b, "menus.toml")) == menus && Read(file(w.a, "menus.toml")) == kMine, "a command that changes is no change of the menus");
  Check(w.b.service->arrived_menu_nodes() == arrived, "and the row still came from another computer");
  w.b.Stop();
  w.b.Start();
  Check(w.b.service->arrived_menu_nodes() == arrived, "which is known at the start, before any look");

  // Taken out, it is asked about, and goes everywhere.
  w.b.place.on = true;
  w.b.host->Look();
  Check(base::WriteFile(file(w.a, "rules.toml"), "# mine\n"), "the rule is taken out");
  w.a.service->ReloadAll();
  w.Settle();
  const std::vector<sync::EntryShown> gone = w.a.Questions(Question::kGone);
  Check(gone.size() == 1 && gone.front().key == "cfg.rule.quiet" && Read(file(w.b, "rules.toml")) == rules, "a rule that is gone is asked about");
  w.a.host->AnswerTo(gone, /*use_here=*/true).Run();
  w.Settle();
  w.Settle();
  Check(Read(file(w.b, "rules.toml")).find("quiet") == std::string::npos && w.b.service->rules_resolved()->rules.empty(), "and removed on the other computer");
}

// local/commands.jsonc never leaves its computer, and what it says of an id is what that id does there.
void TheLocalCommands(base::test::TaskEnvironment* tasks) {
  World w(tasks);
  const auto file = [](const Computer& computer, const char* name) { return computer.Config().AppendASCII(name); };
  const auto local = [](const Computer& computer) { return computer.Config().AppendASCII("local").AppendASCII("commands.jsonc"); };
  constexpr char kShared[] = "{\"commands\": [{\"id\": \"user.docs\", \"title\": \"Docs\", \"url\": \"https://docs.example.com/\"}]}";
  const std::string here = R"({"id": "user.here", "title": "Here", "url": "https://here.example.com/"})";
  for (Computer* computer : {&w.a, &w.b}) {
    Check(base::WriteFile(file(*computer, "commands.jsonc"), kShared) && base::CreateDirectory(local(*computer).DirName()), "the commands");
    Check(base::WriteFile(local(*computer), "{\"commands\": [" + here + "]}"), "and one of each computer's own, with one id");
  }
  w.InStep();
  Check(base::WriteFile(local(w.a), "{\"commands\": [" + here + ", {\"id\": \"user.docs\", \"title\": \"Docs\", \"run\": [\"/usr/bin/true\"]}]}"), "here the shared page is a program");
  Check(base::WriteFile(file(w.a, "menus.toml"), "[menu.here]\ncommand = \"user.here\"\n\n[menu.docs]\ncommand = \"user.docs\"\n"), "the person saves");
  w.a.service->ReloadAll();
  w.Settle();
  w.Settle();
  std::string menus = Read(file(w.b, "menus.toml"));
  Check(menus.find("[menu.here]") != std::string::npos, "a row for a command of local/ arrives where local/ has one: " + menus);
  Check(menus.find("menu.docs") == std::string::npos, "and a row for what is a program here stays: " + menus);
  bool said = false;
  for (const std::string& line : sync::EntryLines(w.a.host->view())) said |= line.find("docs: Names a program") != std::string::npos;
  Check(said, "and says why");
  Check(Read(file(w.b, "commands.jsonc")) == kShared && Read(local(w.b)).find("run") == std::string::npos && sync::EntryCommandsAsked(w.b.host->view()).empty(), "nothing of local/commands.jsonc goes anywhere, and nobody is asked");
  Check(base::DeleteFile(local(w.a)), "the local file goes");
  w.a.service->ReloadAll();
  w.Settle();
  w.Settle();
  menus = Read(file(w.b, "menus.toml"));
  Check(menus.find("[menu.docs]") != std::string::npos && menus.find("[menu.here]") != std::string::npos, "the page is a page again, and its row arrives: " + menus);
}

// commands.jsonc: nothing that arrives is installed without the person's click, here through the closures that the buttons have.
void ACommandWaits(base::test::TaskEnvironment* tasks) {
  World w(tasks);
  w.InStep();
  const auto file = [](const Computer& computer) { return computer.Config().AppendASCII("commands.jsonc"); };
  const auto save = [&](const std::string& site, const std::string& more = std::string()) {
    Check(base::WriteFile(file(w.a), "{\n  // mine\n  \"commands\": [\n    {\"id\": \"user.docs\", \"title\": \"Docs\", \"url\": \"https://" + site + "/?q={query}\", \"aliases\": [\"d\"]},\n" + more + "  ]\n}\n"), "the person saves");
    w.a.service->ReloadAll();
    w.Settle();
    w.Settle();
  };
  const auto in_use = [&] {
    const crescent::config::CommandsResolved* const commands = w.b.service->commands_resolved();
    std::string all;
    if (commands) {
      for (const crescent::config::CommandEntry& entry : commands->entries) all += entry.id + "=" + entry.url + " ";
    }
    return all;
  };
  const auto asked = [&] { return sync::EntryCommandsAsked(w.b.host->view()); };
  constexpr char kBuild[] = "    {\"id\": \"user.build\", \"title\": \"Build\", \"run\": [\"/usr/bin/true\"]},\n";
  save("one.example", kBuild);
  Check(asked().size() == 1 && asked().front().id == "user.docs" && !base::PathExists(file(w.b)) && in_use().empty(), "it waits, is in no file and in no use, and a program does not arrive: " + in_use());
  Check(w.a.Asked("entryCommand") == 1 && w.b.Asked("entryCommand") == 0, "one row is written, and none for the wait");
  const base::RepeatingClosure old = w.b.host->AnswerTo(asked(), /*use_here=*/false);
  save("two.example", kBuild);
  old.Run();
  w.Settle();
  Check(asked().size() == 1 && !base::PathExists(file(w.b)), "a button that was drawn for another version writes nothing");
  // Off and on again between the press and the write.
  w.b.host->AnswerTo(asked(), /*use_here=*/false).Run();
  w.b.Switch(false);
  w.b.Switch(true);
  w.Settle();
  Check(asked().size() == 1 && !base::PathExists(file(w.b)), "a press is for the ground that it was made on");
  w.b.host->AnswerTo(asked(), /*use_here=*/false).Run();
  w.Settle();
  Check(asked().empty() && in_use() == "user.docs=https://two.example/?q={query} " && Read(file(w.b)).find("mine") == std::string::npos, "added, it is in use: " + in_use());
  Check(w.b.Newest() == "commands.jsonc by sync", "and in the history as sync's: " + w.b.Newest());
  const std::string text = Read(file(w.b));
  // A changed one, which is left.
  save("three.example", kBuild);
  Check(asked().size() == 1 && Read(file(w.b)) == text, "a changed one waits, and the one here goes on");
  w.b.host->AnswerTo(asked(), /*use_here=*/true).Run();
  w.Settle();
  w.b.Stop();
  w.b.Start();
  w.b.Switch(true);
  w.Settle();
  Check(asked().empty() && Read(file(w.b)) == text && w.b.Asked("entryCommand") == 0 && Read(file(w.a)).find("three.example") != std::string::npos, "left as it is, also after a restart, and nothing is sent for it");
  save("four.example");
  Check(asked().size() == 1 && Read(file(w.b)) == text, "and is asked when it changes again");
  w.b.host->AnswerTo(asked(), /*use_here=*/false).Run();
  w.Settle();
  Check(in_use() == "user.docs=https://four.example/?q={query} ", "changed: " + in_use());
  // Undone in Changes, it is an edit of the person's, and reaches the other one as a question.
  w.b.UndoNewest();
  w.Settle();
  w.Settle();
  const std::vector<sync::EntryShown> there = sync::EntryCommandsAsked(w.a.host->view());
  Check(in_use() == "user.docs=https://two.example/?q={query} " && there.size() == 1 && Read(file(w.a)).find("four.example") != std::string::npos, "an undo here is asked about there: " + in_use());
}

// layout.toml and modes/, under the same switch.
void TheLayoutAndTheModes(base::test::TaskEnvironment* tasks) {
  World w(tasks);
  w.InStep();
  const auto file = [](const Computer& computer, const char* name) { return computer.Config().AppendASCII(name); };
  const auto focus = [&file](const Computer& computer) { return file(computer, "modes").AppendASCII("focus.toml"); };
  constexpr char kLayout[] = "# mine\n[panel.notes]\nmod = \"alex.notes\"\nopen_at_start = true  # here\nside = \"left\"\n\n[widget.timer]\nslot = \"sidebar.top\"\nsource = \"mod:alex.pomodoro/timer\"\n\n[widget.prs]\nslot = \"sidebar.top\"\nexec = [\"/usr/bin/true\"]\n";
  const auto mode = [](const std::string& title) { return "# mine\ntitle = \"" + title + "\"\n\n[settings.appearance]\ntab_size = \"large\"\n"; };
  Check(base::WriteFile(file(w.a, "layout.toml"), kLayout) && base::CreateDirectory(file(w.a, "modes")) && base::WriteFile(focus(w.a), mode("Focus")), "the person saves");
  w.a.service->ReloadAll();
  w.Settle();
  w.Settle();
  const std::string layout = Read(file(w.b, "layout.toml"));
  Check(layout.find("[panel.notes]\nmod = \"alex.notes\"\nside = \"left\"\n") != std::string::npos && layout.find("[widget.timer]") != std::string::npos && layout.find("open_at_start") == std::string::npos &&
            layout.find("prs") == std::string::npos && layout.find("mine") == std::string::npos,
        "a panel without open_at_start, a mod's line, and no program: " + layout);
  const crescent::config::LayoutResolved* const resolved = w.b.service->layout_resolved();
  Check(resolved && resolved->panels.size() == 1 && !resolved->panels.front().open_at_start && resolved->widgets.size() == 1, "and they are in use");
  Check(Read(focus(w.b)).ends_with("title = \"Focus\"\n\n[settings.appearance]\ntab_size = \"large\"\n"), "a mode arrives: " + Read(focus(w.b)));
  Check(w.b.service->modes().size() == 1 && w.b.service->active_mode_id().empty(), "and is not on");
  Check(sync::EntryCountText(w.a.host->view()) == "Settings: 1 synced\nPanels: 1 synced\nWidgets: 1 synced, 1 not synced\nModes: 1 synced", "each kind is counted: " + sync::EntryCountText(w.a.host->view()));
  Check(Read(file(w.a, "layout.toml")) == kLayout && Read(focus(w.a)) == mode("Focus"), "the files they came from are as they were");

  // On there, it changes as an edit of its file does.
  Check(w.b.service->SetActiveMode("focus"), "it can be turned on");
  Check(base::WriteFile(focus(w.a), mode("Focused")), "an edit");
  w.a.service->ReloadAll();
  w.Settle();
  Check(w.b.service->active_mode_id() == "focus" && w.b.service->active_mode() && w.b.service->active_mode()->title == "Focused" && w.a.service->active_mode_id().empty(), "which mode is on stays on each computer");
  Check(w.b.Newest().ends_with(" by sync"), "the history has it as sync's: " + w.b.Newest());

  // Deleted, it is asked about, and goes there with the answer. An undo there is an edit, and brings it back to both.
  Check(base::DeleteFile(focus(w.a)), "the person deletes it");
  w.a.service->ReloadAll();
  w.Settle();
  const std::vector<sync::EntryShown> gone = w.a.Questions(Question::kGone);
  Check(gone.size() == 1 && gone.front().key == "cfg.mode.focus" && base::PathExists(focus(w.b)), "a mode that is gone is asked about");
  w.a.host->AnswerTo(gone, /*use_here=*/true).Run();
  w.Settle();
  w.Settle();
  Check(!base::PathExists(focus(w.b)) && w.b.service->modes().empty() && w.b.service->active_mode_id().empty(), "and removed on the other computer, where it was on");
  w.b.UndoNewest();
  w.Settle();
  w.Settle();
  Check(Read(focus(w.b)).find("Focused") != std::string::npos && Read(focus(w.a)).find("Focused") != std::string::npos, "undone there, it is back on both");
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  TestTimeouts::Initialize();
  crescent::LoadShippedThemesForTesting();
  base::test::TaskEnvironment tasks(base::test::TaskEnvironment::TimeSource::MOCK_TIME, base::test::TaskEnvironment::ThreadPoolExecutionMode::QUEUED);
  base::ScopedTempDir home;
  CHECK(home.CreateUniqueTempDir());
  auto environment = base::Environment::Create();
  environment->SetVar("HOME", home.GetPath().AsUTF8Unsafe());
  environment->UnSetVar("XDG_CONFIG_HOME");
  environment->UnSetVar("XDG_STATE_HOME");

  TheSwitch(&tasks);
  AQuestion(&tasks);
  TwoWindows(&tasks);
  PutBackAfterTheRead(&tasks);
  AnEditDuringThePull(&tasks);
  AnUndo(&tasks);
  AQueuedWrite(&tasks);
  APostedCommand(&tasks);
  APauseForAMove(&tasks);
  NoAnswer(&tasks);
  ARestart(&tasks);
  AnotherFolder(&tasks);
  RulesAndMenus(&tasks);
  TheLocalCommands(&tasks);
  ACommandWaits(&tasks);
  TheLayoutAndTheModes(&tasks);
  std::cout << g_checks << " checks, " << g_failures << " failures" << std::endl;
  return g_failures == 0 ? 0 : 1;
}
