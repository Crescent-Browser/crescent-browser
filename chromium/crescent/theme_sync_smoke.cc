// Copyright 2026 Crescent Authors. MIT License.
// Theme sync in the browser (theme_sync_host.h, theme_sync_files.h): two computers' config folders, each with its own host: one the Hub's, one that joined it (its
// own device and replica, paired, behind the replica's guard, sending what it queued as the browser does), with real files in a temporary directory and mock time.
// The switch, sending and downloading, edits both ways and at once, deleting with a copy kept, the question before every synced theme is deleted (both answers),
// the marker in the themes folder, a move of the Hub, a restart, what is left alone, and what happens when a write fails, is cut short or the switch is flicked
// while a pass runs. Synthetic data only; no network, browser or Profile.
#include <stdio.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/check.h"
#include "base/command_line.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/functional/function_ref.h"
#include "build/build_config.h"
#include "base/memory/raw_ptr.h"
#include "base/task/sequenced_task_runner.h"
#include "base/test/task_environment.h"
#include "base/test/test_simple_task_runner.h"
#include "base/test/test_timeouts.h"
#include "crescent/config_sync_link.h"
#include "crescent/smoke_files.h"
#include "crescent/theme_sync_files.h"
#include "crescent/theme_sync_host.h"
#include "crescent/theme_test_support.h"
#include <native/core/sync/desktop.h>
#include <native/core/sync/dev_record.h>
#include <native/core/sync/desktop_replica.h>
#include <native/core/sync/providers/openssl_crypto.h>
#include <native/core/sync/store.h>

#if BUILDFLAG(IS_POSIX)
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>

#include "base/functional/callback_helpers.h"
#include "crescent/config_history.h"
#include <native/core/fs/fs.h>
#endif

namespace {

namespace sync = crescent::sync;
using crescent::ConfigSyncLink;
using crescent::ThemeSyncHost;
using crescent::ThemeWrite;

int g_checks = 0;
int g_failures = 0;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

std::string Toml(const std::string& name) { return "name = \"" + name + "\"\nbase = \"meridian\"\n"; }

int64_t WallMillis() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

struct Hub {
  sync::providers::OpenSslCrypto provider;
  sync::MemoryStore device;
  sync::MemoryStore journal;
  std::unique_ptr<sync::DesktopHub> hub;
  sync::Json prompt;  // the last request to join
  int commands = 0;
  bool refuse = false;   // commands are not taken
  bool swallow = false;  // commands are answered as taken and change nothing: a send that did not take
  Hub() {
    sync::DesktopHub::Config config;
    config.crypto = provider.table();
    config.device_store = device.table();
    config.hub_store = journal.table();
    config.now = &WallMillis;
    config.events = sync::DesktopHub::TextEvents([this](const std::string& kind, const std::string& json) { if (kind == "pairing") prompt = sync::ParseJson(json); },
                                                 nullptr);
    hub = std::make_unique<sync::DesktopHub>(std::move(config));
    Check(Ok(hub->Open(sync::Bytes(32, 0x42))), "the Hub opens");
    Check(Ok(hub->Call("confirmKit", sync::Json::MakeObject())), "its Recovery Kit is saved");
    Check(Ok(sync::ParseJson(hub->CallText("command", "{\"command\":{\"actor\":{\"type\":\"user\"},\"ops\":[{\"op\":\"node.create\",\"id\":\"pa\",\"type\":"
                                                      "\"profile\",\"parent\":\"root\",\"pos\":\"i\",\"meta\":{\"name\":\"Work\"}}]}}"))),
          "it has a Profile");
  }
  static bool Ok(const sync::Json& answer) {
    const sync::Json* ok = answer.Get("ok");
    return ok && ok->is_bool() && ok->as_bool();
  }
  static std::string Text(const sync::Json& object, const char* key) {
    const sync::Json* value = object.Get(key);
    return value && value->is_string() ? value->as_string() : std::string();
  }
  sync::ThemeRecord Record(const std::string& id) {
    sync::ThemeSyncInput input;
    Check(sync::ReadThemeRecords(provider.table(), hub->CallText("themeRecords", "{}"), &input), "the records are read");
    return input.records[id];
  }
  bool Live(const std::string& id, const std::string& name) {
    const sync::ThemeRecord record = Record(id);
    return record.kind == sync::ThemeRecord::Kind::kLive && record.content.toml == Toml(name);
  }
  bool Deleted(const std::string& id) { return Record(id).kind == sync::ThemeRecord::Kind::kDeleted; }
  bool Has(const std::string& id) { return Record(id).kind != sync::ThemeRecord::Kind::kNone; }
  std::string Vault() { return Text(hub->Call("status", sync::Json::MakeObject()), "vault"); }
};

// A computer that joined the Hub: a DesktopReplica with its own device and store, over the Hub's request handler (no sockets).
struct Joined {
  explicit Joined(Hub* hub) : hub(hub) {
    config = sync::DesktopReplica::Config{
        .crypto = hub->provider.table(),
        .store = store.table(),
        .transport =
            [this](const sync::DesktopHubRoute&, const sync::HttpRequest& request) {
              if (!up) return sync::HttpResponse{.status = 0, .headers = {}, .body = {}};
              // As a listener and a client see headers: their names in lower case.
              auto lower = [](const std::map<std::string, std::string>& headers) {
                std::map<std::string, std::string> out;
                for (const auto& [name, value] : headers) {
                  std::string key = name;
                  for (char& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                  out[key] = value;
                }
                return out;
              };
              sync::HttpRequest wire = request;
              wire.headers = lower(request.headers);
              sync::HttpResponse answer = this->hub->hub->Handle(wire, false);
              answer.headers = lower(answer.headers);
              return answer;
            },
        .now = &WallMillis,
        .allow_loopback = true};
    replica = std::make_unique<sync::DesktopReplica>(config);
    Check(Hub::Ok(replica->Open()), "the joined computer opens");
    const sync::Json code = hub->hub->Call("pairingCode", sync::ParseJson("{\"routes\":[{\"k\":\"ip\",\"host\":\"127.0.0.1\",\"port\":4242}]}"));
    Check(Hub::Ok(code), "a pairing code");
    Check(Hub::Text(replica->PairStart(Hub::Text(code, "url"), "Joined computer"), "state") == "pending", "pairing waits");
    sync::Json approve = sync::Json::MakeObject();
    approve.Set("pairingId", Hub::Text(hub->prompt, "pairingId"));
    Check(Hub::Ok(hub->hub->Call("approve", approve)), "the Hub approves");
    Check(Hub::Text(replica->PairPoll(), "state") == "approved", "the joined computer is a member");
    Check(Hub::Ok(replica->Sync()), "its first pull");
    Check(Hub::Ok(replica->LinkProfile("Default", "pa")), "a Profile is linked");
  }
  void Restart() {
    replica = std::make_unique<sync::DesktopReplica>(config);
    Check(Hub::Ok(replica->Open()), "the joined computer reopens");
  }
  // As theme_sync_browser.cc asks it, after the pull MacSync makes every few seconds.
  std::string Ask(const std::string& action, const std::string& args) {
    if (action == "status") replica->SyncPull();
    std::string answer = sync::AskReplicaForThemes(
        [this](const std::string& what, const std::string& with) { return replica->CallText(what, with); }, action, args);
    if (action == "command" && !wrong_vault_expected) Check(Hub::Ok(sync::ParseJson(answer)), "the replica's guard takes a theme command: " + answer);
    return answer;
  }

  raw_ptr<Hub> hub;
  sync::MemoryStore store;
  sync::DesktopReplica::Config config;
  std::unique_ptr<sync::DesktopReplica> replica;
  bool up = true;  // the Hub answers
  bool wrong_vault_expected = false;  // a command planned for another vault is refused here
};

struct Computer {
  Computer(Hub* hub, const base::FilePath& root) : hub(hub), config(root.AppendASCII("config")), memory(root.AppendASCII("memory.json")) {
    CHECK(base::CreateDirectory(config));
    place.available = true;
  }

  void Join() {
    was_joined = true;
    joined = std::make_unique<Joined>(hub);
  }
  void Start() {
    ThemeSyncHost::Options options;
    options.place = base::BindRepeating(
        [](Computer* computer) {
          ++computer->looks;
          if (computer->place_hook) std::move(computer->place_hook).Run();
          ThemeSyncHost::Place place = computer->place;
          place.joined = computer->joined != nullptr;
          place.pull_started = computer->pull_started;
          return place;
        },
        base::Unretained(this));
    options.call = base::BindRepeating(&Computer::Ask, base::Unretained(this));
    // The link is Local State's crescent.config_sync (config_link_prefs.h), here a value that outlives the host; the party's account is the one of the vault this computer reaches.
    options.link.read = base::BindRepeating(
        [](Computer* computer) {
          const sync::ConfigOwnerRead stored = computer->link;
          if (computer->on_link_read) std::move(computer->on_link_read).Run();
          return stored;
        },
        base::Unretained(this));
    options.link.write = base::BindRepeating(
        [](Computer* computer, const sync::ConfigOwner& owner) {
          if (computer->link_write_fails) return false;
          computer->link.kind = sync::ConfigOwnerRead::Kind::kPresent;
          computer->link.owner = owner;
          ++computer->link_writes;
          if (!computer->link_disk_lost) computer->disk_link = computer->link;  // what a restart reads
          if (computer->keeper) computer->keeper->Look();                       // the pref observer
          return true;
        },
        base::Unretained(this));
    // The Move's write, as the browser does it: the value is set in memory at once (and the pref observer looks), the disk's word comes on a later task. A disk that loses the
    // write (`link_disk_lost`) says false, and NOTHING is put back: the value in memory stays the new owner (the real hazard of a commit that failed, or a file that read back
    // wrong), or is whatever `link_after_unconfirmed` says the store left (nothing, a value that cannot be read, the old owner). `hold_commit` holds the word until Commit().
    options.link.write_durable = base::BindRepeating(
        [](Computer* computer, const sync::ConfigOwner& owner, base::OnceCallback<void(bool)> done) {
          ++computer->durable_writes;
          if (computer->link_write_fails) {
            base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(std::move(done), false));
            return;
          }
          computer->link.kind = sync::ConfigOwnerRead::Kind::kPresent;
          computer->link.owner = owner;
          computer->link.newer = false;
          ++computer->link_writes;
          if (computer->host) computer->host->Look();  // the pref observer
          if (computer->keeper) computer->keeper->Look();
          base::OnceClosure word = base::BindOnce(
              [](Computer* computer, base::OnceCallback<void(bool)> done) {
                if (computer->link_disk_lost) {
                  if (computer->link_after_unconfirmed) computer->link = *computer->link_after_unconfirmed;
                  std::move(done).Run(false);
                  return;
                }
                computer->disk_link = computer->link;
                std::move(done).Run(true);
              },
              base::Unretained(computer), std::move(done));
          if (computer->hold_commit) {
            computer->held_commit = std::move(word);
          } else {
            base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, std::move(word));
          }
        },
        base::Unretained(this));
    // The party open now, as the browser tells it: the account, and the vault where this computer can tell it at once (a joined one; not the Hub's own computer).
    options.link.party = base::BindRepeating(
        [](Computer* computer) {
          if (computer->party_blind) return *computer->party_blind;
          return sync::ConfigParty{computer->account, computer->joined ? computer->hub->Vault() : std::string()};
        },
        base::Unretained(this));
    // The file sequence: this thread, or (`manual`) a runner that runs a task only when the test says so, to hold one back while something else happens.
    options.file_runner = manual ? scoped_refptr<base::SequencedTaskRunner>(manual) : base::SequencedTaskRunner::GetCurrentDefault();
    options.config_folder = config;
    options.defaults_folder = crescent::ShippedDefaultsForTesting();
    options.memory_file = memory;
    options.wrote_themes = base::BindRepeating([](int* wrote) { ++*wrote; }, base::Unretained(&wrote));
    host = std::make_unique<ThemeSyncHost>(std::move(options));
    host->Start();
  }
  // The switch, with the pref observer's call.
  void Switch(bool on) {
    place.on = on;
    if (host) host->Look();
    if (keeper) keeper->Look();
  }
  // The computer record's keeper (config_sync_link.h), made as the browser makes it, over this computer's place, link, party and vault: the switch is the themes switch.
  void StartKeeper(const std::string& shown_name) {
    ConfigSyncLink::Options options;
    options.call = base::BindRepeating(&Computer::Ask, base::Unretained(this));
    options.place = base::BindRepeating(
        [](Computer* computer) {
          ThemeSyncHost::Place here = computer->place;
          here.joined = computer->joined != nullptr;
          here.pull_started = computer->pull_started;
          if (computer->host && computer->host->HoldsForFreshPull(here)) here.held = true;
          return here;
        },
        base::Unretained(this));
    options.read_link = base::BindRepeating([](Computer* computer) { return computer->link; }, base::Unretained(this));
    options.party = base::BindRepeating(
        [](Computer* computer) { return sync::ConfigParty{computer->account, computer->joined ? computer->hub->Vault() : std::string()}; }, base::Unretained(this));
    options.switches = base::BindRepeating(
        [](Computer* computer) { return computer->place.on ? std::set<std::string>{"themes"} : std::set<std::string>(); }, base::Unretained(this));
    options.identity = base::BindRepeating([](std::string name) { return sync::DevIdentity{"macos", ConfigSyncLink::RecordName(name)}; }, shown_name);
    options.move_blocked = base::BindRepeating([](Computer* computer) { return computer->host && computer->host->MoveBlocks(); }, base::Unretained(this));
    keeper = std::make_unique<ConfigSyncLink>(std::move(options));
    keeper->Start();
  }
  // The vault, as this computer reaches it. A move of the Hub can be made to start while an answer is on its way.
  void Ask(const std::string& action, const std::string& args, base::OnceCallback<void(std::string)> done) {
    ++asked[action];
    const bool command = action == "command";
    if (command) {
      ++hub->commands;
      if (args.find("\"key\":\"dev.") != std::string::npos) ++dev_commands;
      if (on_command) std::move(on_command).Run();
    }
    if (action == "themeRecords" && on_records) std::move(on_records).Run();
    std::string answer;
    if (command && hub->refuse) {
      answer = "{\"ok\":false}";
    } else if (command && hub->swallow) {
      answer = "{\"ok\":true}";
    } else if (action == "flush" && !joined) {
      answer = "{\"ok\":true}";  // the Hub's own computer has no queue
    } else {
      answer = joined ? joined->Ask(action, args) : hub->hub->CallText(action, args);
    }
    if (action == "configRecords" && !answer.empty() && (report_full || state_over > 0)) {
      sync::Json reported = sync::ParseJson(answer);
      const sync::Json* budget = reported.Get("stateBudget");
      if (budget && budget->is_int()) {
        reported.Set("stateBytes", state_over > 0 ? budget->as_int() + state_over : budget->as_int());
        answer = sync::CanonicalJson(reported);
      }
    }
    if ((command && move_at_command) || (!move_at_records.empty() && action == "themeRecords" && answer.find(move_at_records) != std::string::npos)) {
      place.held = true;
    }
    if (command) command_answers.push_back(answer);
    if (action == "themeRecords") {
      records_answers.push_back(answer);
      if (after_records) place_hook = std::move(after_records);
    }
    if (action == "status" && on_status) std::move(on_status).Run();
    base::OnceClosure reply = base::BindOnce(std::move(done), std::move(answer));
    if ((command && hold_commands) || (action == "themeRecords" && hold_records) || (action == "status" && hold_status) ||
        (action == "configRecords" && hold_config_records)) {
      held_answers.push_back(std::move(reply));
    } else {
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, std::move(reply));
    }
  }
  // Lets the oldest held answer arrive.
  void Answer() {
    CHECK(!held_answers.empty());
    base::OnceClosure reply = std::move(held_answers.front());
    held_answers.erase(held_answers.begin());
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, std::move(reply));
  }
  // This computer now reaches another Hub (its pairing with the first stays, as a signed-out account's does): `account` says whose it is.
  void Repoint(Hub* other) {
    if (joined) parked[hub.get()] = std::move(joined);
    hub = other;
    if (auto found = parked.find(other); found != parked.end()) {
      joined = std::move(found->second);
      parked.erase(found);
    } else if (was_joined) {
      Join();
    }
  }
  void Restart() {
    host.reset();
    held_answers.clear();
    if (joined) joined->Restart();
    Start();
  }
  // A restart after which Local State holds only what reached the disk.
  void Reboot() {
    host.reset();
    held_answers.clear();
    held_commit.Reset();
    link = disk_link;
    if (joined) joined->Restart();
    Start();
  }
  // The disk's word for the Move's write, held back by `hold_commit`.
  void Commit() {
    CHECK(!held_commit.is_null());
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, std::move(held_commit));
  }

  base::FilePath Themes() const { return config.AppendASCII("themes"); }
  base::FilePath Folder(const std::string& id) const { return Themes().AppendASCII(id); }
  base::FilePath BackupFolder(const std::string& id) const { return config.AppendASCII("theme-backups").AppendASCII(id); }
  void Save(const std::string& id, const std::string& name) {
    CHECK(base::CreateDirectory(Folder(id)));
    CHECK(base::WriteFile(Folder(id).AppendASCII("crescent.toml"), Toml(name)));
  }
  void Remove(const std::string& id) { CHECK(base::DeletePathRecursively(Folder(id))); }
  bool Has(const std::string& id) const { return base::DirectoryExists(Folder(id)); }
  bool Is(const std::string& id, const std::string& name) const {
    std::string text;
    return base::ReadFileToString(Folder(id).AppendASCII("crescent.toml"), &text) && text == Toml(name);
  }
  // The names of the folders among a theme's copies.
  std::vector<std::string> BackupNames(const std::string& id) const {
    std::vector<std::string> names;
    base::FileEnumerator entries(BackupFolder(id), false, base::FileEnumerator::DIRECTORIES);
    for (base::FilePath path = entries.Next(); !path.empty(); path = entries.Next()) names.push_back(path.BaseName().AsUTF8Unsafe());
    std::sort(names.begin(), names.end());
    return names;
  }
  // The crescent.toml of every copy kept of the theme.
  std::vector<std::string> Backups(const std::string& id) const {
    std::vector<std::string> texts;
    for (const std::string& name : BackupNames(id)) {
      std::string text;
      base::ReadFileToString(BackupFolder(id).AppendASCII(name).AppendASCII("crescent.toml"), &text);
      texts.push_back(text);
    }
    return texts;
  }
  bool Kept(const std::string& id, const std::string& name) const {
    const std::vector<std::string> copies = Backups(id);
    return std::find(copies.begin(), copies.end(), Toml(name)) != copies.end();
  }
  std::optional<sync::ThemeMarker> Marker() const {
    std::string text;
    if (!base::ReadFileToString(Themes().AppendASCII(sync::kThemeMarkerName), &text)) return std::nullopt;
    return sync::ParseThemeMarker(text);
  }
  sync::ThemeMemory Memory() const {
    std::string text;
    sync::ThemeMemory read;
    if (base::ReadFileToString(memory, &text)) sync::ReadThemeMemory(text, &read);
    return read;
  }
  bool Synced(const std::string& id) const {
    const auto found = host->view().standings.find(id);
    return found != host->view().standings.end() && found->second.synced;
  }
  std::string Reason(const std::string& id) const {
    const auto found = host->view().standings.find(id);
    return found == host->view().standings.end() ? std::string() : found->second.reason;
  }
  std::vector<std::string> Asked() const { return host->view().ask_delete; }

  raw_ptr<Hub> hub;
  base::FilePath config;
  base::FilePath memory;
  std::unique_ptr<Joined> joined;  // none: this is the Hub's computer
  bool was_joined = false;
  std::map<Hub*, std::unique_ptr<Joined>> parked;  // the pairings with Hubs this computer does not reach now
  sync::ConfigOwnerRead link;                      // Local State's crescent.config_sync
  std::string account;                             // the account behind the vault reached now
  sync::ConfigOwnerRead disk_link;                 // what Local State's file holds: what a restart reads (Reboot)
  bool link_write_fails = false;
  bool link_disk_lost = false;  // a write is set in memory and never reaches the disk
  std::optional<sync::ConfigOwnerRead> link_after_unconfirmed;  // what the store holds in memory after a Move the disk did not confirm; none: the new owner stays
  base::Time pull_started = base::Time::Max();  // when the last pull of a joined computer was ASKED of the Hub: Max is "after anything"; a test sets an earlier time to say it has not asked since
  bool hold_commit = false;     // the disk's word on the Move's write waits for Commit()
  base::OnceClosure held_commit;
  int durable_writes = 0;
  bool hold_status = false;  // the answer to `status` waits for Answer()
  bool hold_config_records = false;  // so does the answer to configRecords
  bool report_full = false;         // configRecords reports a state that is already at its budget
  int state_over = 0;               // added to the budget: the reported state is over it by this many bytes
  int dev_commands = 0;              // command calls whose op writes a dev. row
  int link_writes = 0;
  scoped_refptr<base::TestSimpleTaskRunner> manual;  // set before Start: the file sequence runs only in Pump
  std::map<std::string, int> asked;  // calls to the vault by action (status, themeRecords, command)
  ThemeSyncHost::Place place;
  bool move_at_command = false;  // a move starts as the next command is asked
  std::string move_at_records;   // or as the records first hold this
  bool hold_commands = false;    // their answers wait for Answer()
  bool hold_records = false;     // so do the answers to the records question
  base::OnceClosure on_status;   // runs once, after the next `status` was answered and before the answer is heard
  base::OnceClosure on_records;  // runs once, as the next records question is asked
  base::OnceClosure after_records;  // armed when the next records answer is made; runs at the next look at the place, which the host takes after the answer arrived
  base::OnceClosure place_hook;
  base::OnceClosure on_link_read;  // runs once, right after the stored link was read
  std::optional<sync::ConfigParty> party_blind;  // the party as the host sees it, whatever is really open (a party that cannot be told at once)
  std::vector<std::string> command_answers, records_answers;  // what the vault answered, in order
  base::OnceClosure on_command;  // runs once, as the next command is asked
  std::vector<base::OnceClosure> held_answers;
  int wrote = 0;
  int looks = 0;
  std::unique_ptr<ThemeSyncHost> host;
  std::unique_ptr<ConfigSyncLink> keeper;  // none unless a test starts it (StartKeeper)
};

// The Hub's computer and a joined one, both switched on, with nothing in them yet.
struct Pair {
  explicit Pair(const base::FilePath& root) : a(&hub, root.AppendASCII("a")), b(&hub, root.AppendASCII("b")) {
    b.Join();
    a.place.on = true;
    b.place.on = true;
    a.Start();
    b.Start();
  }
  Hub hub;
  Computer a;
  Computer b;
};

// Long enough for a poll, the quiet time, the send, and the other computer's poll and writes.
void Settle(base::test::TaskEnvironment& tasks) { tasks.FastForwardBy(base::Seconds(100)); }

// Presses `Sync` in the question's dialog: the Move, and what it says once the owner is on disk (some tasks of the sequence, no mock time).
ThemeSyncHost::MoveResult Move(base::test::TaskEnvironment& tasks, Computer& c, const sync::ConfigParty& named) {
  std::optional<ThemeSyncHost::MoveResult> result;
  // The same order as the browser: retire a computer-record pass before the in-memory owner changes, and look again once the Move no longer blocks (confirmed, refused or failed).
  if (c.keeper) c.keeper->Cancel();
  c.host->MoveToParty(named, base::BindOnce([](std::optional<ThemeSyncHost::MoveResult>* out, ThemeSyncHost::MoveResult answered) { *out = answered; }, &result));
  tasks.RunUntilIdle();
  CHECK(result.has_value());
  if (c.keeper && c.host && !c.host->MoveBlocks()) c.keeper->Look();
  return *result;
}

// Mock time passes in steps of 50 ms; between them the held-back file tasks of `c` (see Computer::manual) run.
void Pump(base::test::TaskEnvironment& tasks, Computer& c, base::TimeDelta length) {
  for (base::TimeDelta done; done < length; done += base::Milliseconds(50)) {
    tasks.FastForwardBy(base::Milliseconds(50));
    if (c.manual) c.manual->RunPendingTasks();
  }
}

void SetMode(const base::FilePath& path, int mode) { CHECK(crescent::SetModeForTesting(path, mode)); }
#if BUILDFLAG(IS_POSIX)
int Mode(const base::FilePath& path) {
  int mode = 0;
  return base::GetPosixFilePermissions(path, &mode) ? mode : -1;
}
#endif

sync::ThemeContent Content(const std::string& name, bool light = false) {
  sync::ThemeContent content;
  content.toml = Toml(name);
  content.light = light;
  return content;
}
bool Recorded(const std::string&) { return true; }

void Run(base::test::TaskEnvironment& tasks) {
  auto settle = [&tasks] { Settle(tasks); };

  base::ScopedTempDir temp;
  CHECK(temp.CreateUniqueTempDir());
  const base::FilePath root = base::MakeAbsoluteFilePath(temp.GetPath());
  Hub hub;
  Computer a(&hub, root.AppendASCII("a"));
  Computer b(&hub, root.AppendASCII("b"));
  b.Join();

  // Off: nothing is read for sending, sent, written or remembered.
  a.Save("harbor", "Harbor 1");
  a.Start();
  b.Start();
  settle();
  Check(hub.commands == 0 && !a.Marker() && !base::PathExists(a.memory) && !a.host->view().on, "off: nothing happens");
  const int looks_off = a.looks;
  settle();
  Check(a.looks == looks_off, "off: nothing runs by itself");

  // On: the theme is sent, and the other computer gets it.
  a.Switch(true);
  settle();
  Check(hub.Live("harbor", "Harbor 1") && a.Synced("harbor"), "on: the theme is sent");
  Check(a.Marker().has_value() && base::PathExists(a.memory), "with a marker in the themes folder and a memory beside it");
  b.Switch(true);
  settle();
  Check(b.Is("harbor", "Harbor 1") && b.Synced("harbor") && b.wrote > 0 && b.Marker().has_value(), "the other computer downloads it");
  Check(b.Marker()->folder != a.Marker()->folder, "each themes folder has its own marker");

  // Nothing changes: nothing is written or sent.
  const sync::ThemeMarker quiet = *a.Marker();
  const int sent = hub.commands;
  const int looks_on = a.looks;
  tasks.FastForwardBy(base::Minutes(5));
  Check(a.Marker() == std::optional<sync::ThemeMarker>(quiet) && hub.commands == sent, "a quiet pass leaves the marker and sends nothing");
  Check(a.looks - looks_on >= 10 && a.looks - looks_on < 40, "on, with nothing happening, it polls every 30 seconds");

  // The config folder's watcher asks for a look: the theme is sent as soon as its quiet time is over, not at the next poll.
  a.Save("watched", "Watched");
  a.host->Look();
  tasks.FastForwardBy(base::Seconds(9));
  Check(hub.Record("watched").kind == sync::ThemeRecord::Kind::kNone, "not within the quiet time");
  tasks.FastForwardBy(base::Seconds(3));
  Check(hub.Live("watched", "Watched"), "sent when the quiet time ends");
  a.Remove("watched");
  settle();
  Check(hub.Deleted("watched"), "and removed again");

  // Edits both ways, each with a copy of what was replaced.
  a.Save("harbor", "Harbor 2");
  settle();
  Check(a.Marker()->folder == quiet.folder && a.Marker()->generation > quiet.generation, "a pass that changed what is remembered renews the marker");
  Check(b.Is("harbor", "Harbor 2") && b.Kept("harbor", "Harbor 1"), "an edit reaches the other computer, which keeps what it had");
  b.Save("harbor", "Harbor 3");
  settle();
  Check(a.Is("harbor", "Harbor 3") && a.Kept("harbor", "Harbor 2"), "and back");

  // Both edit: the last version to reach the Hub wins, and the other is kept.
  a.Save("paper", "Paper 1");
  settle();
  Check(b.Is("paper", "Paper 1"), "a second theme");
  a.place.held = true;
  a.Save("harbor", "From A");
  b.Save("harbor", "From B");
  settle();
  Check(hub.Live("harbor", "From B") && a.Is("harbor", "From A"), "while one computer is held, the other's edit reaches the Hub");
  a.place.held = false;
  settle();
  Check(hub.Live("harbor", "From A") && b.Is("harbor", "From A") && b.Kept("harbor", "From B"), "the last to arrive wins; the loser is in the backups");

  // The joined computer cannot reach the Hub: its change waits in its queue and goes when the Hub answers again.
  b.joined->up = false;
  b.Save("paper", "Paper offline");
  settle();
  Check(hub.Live("paper", "Paper 1") && a.Is("paper", "Paper 1"), "offline: nothing arrives");
  b.joined->up = true;
  settle();
  Check(hub.Live("paper", "Paper offline") && a.Is("paper", "Paper offline"), "and then it does");
  a.Save("paper", "Paper 1");
  settle();
  Check(b.Is("paper", "Paper 1"), "back");

  // A move of the Hub: nothing is read, written or sent.
  a.place.held = true;
  b.place.held = true;
  const int before_move = hub.commands;
  a.Save("paper", "Paper 2");
  settle();
  Check(hub.commands == before_move && b.Is("paper", "Paper 1"), "held: nothing moves");
  a.place.held = false;
  b.place.held = false;
  settle();
  Check(b.Is("paper", "Paper 2"), "and after it, it does");

  // A move that starts in the middle of a pass stops it there.
  b.move_at_records = "theme.moved-a";
  a.move_at_command = true;
  const int before_pass = hub.commands;
  a.Save("moved-a", "Moved A");
  a.Save("moved-b", "Moved B");
  settle();
  Check(hub.commands == before_pass + 1, "nothing more is sent once a move has started");
  Check(!b.Has("moved-a"), "and nothing is written from an answer that arrives during one");
  a.move_at_command = false;
  b.move_at_records.clear();
  a.place.held = false;
  b.place.held = false;
  settle();
  Check(b.Is("moved-a", "Moved A") && b.Is("moved-b", "Moved B"), "after it, both arrive");
  a.Remove("moved-a");
  a.Remove("moved-b");
  settle();
  Check(hub.Deleted("moved-a") && hub.Deleted("moved-b") && !b.Has("moved-a"), "and can be deleted again");

  // Deleting one theme deletes it everywhere, with a copy.
  a.Remove("paper");
  settle();
  Check(a.Asked().empty() && hub.Deleted("paper") && !b.Has("paper") && b.Kept("paper", "Paper 2"), "a deletion travels, and the folder is kept in the backups");

  // A linked theme folder is never sent.
  const base::FilePath elsewhere = root.AppendASCII("elsewhere");
  CHECK(base::CreateDirectory(elsewhere));
  CHECK(base::WriteFile(elsewhere.AppendASCII("crescent.toml"), Toml("Linked")));
  CHECK(crescent::MakeFolderLinkForTesting(elsewhere, a.Folder("linked")));
  settle();
  Check(hub.Record("linked").kind == sync::ThemeRecord::Kind::kNone && !b.Has("linked") && !a.Synced("linked"), "a linked theme stays here");
  CHECK(base::DeleteFile(a.Folder("linked")));

  // Two computers' own themes of one name both stay.
  b.place.held = true;
  b.Save("reef", "Reef of B");
  a.Save("reef", "Reef of A");
  settle();
  b.place.held = false;
  settle();
  Check(a.Is("reef", "Reef of A") && b.Is("reef", "Reef of B") && b.Reason("reef") == "DIFFERENT_THEME" && !b.Synced("reef"), "a different theme of the same name is left alone");
  b.Remove("reef");
  settle();
  Check(b.Is("reef", "Reef of A") && b.Synced("reef") && hub.Live("reef", "Reef of A"), "removing the unsynced one brings the other, and deletes nothing");

  // Every synced theme gone at once: the person is asked, and nothing is deleted meanwhile.
  a.Remove("harbor");
  a.Remove("reef");
  settle();
  const std::vector<std::string> both = {"harbor", "reef"};
  Check(a.Asked() == both && hub.Live("harbor", "From A") && b.Has("harbor") && b.Has("reef"), "all gone: asked, nothing deleted");
  a.Restart();
  settle();
  Check(a.Asked() == both, "the question is still there after a restart");
  a.host->DeleteEverywhere(a.Asked());
  settle();
  Check(a.Asked().empty() && hub.Deleted("harbor") && hub.Deleted("reef") && !b.Has("harbor") && !b.Has("reef"), "Delete everywhere");
  Check(b.Kept("harbor", "From A") && b.Kept("reef", "Reef of A"), "with copies kept");

  // "Bring them back".
  a.Save("one", "One");
  a.Save("two", "Two");
  settle();
  Check(b.Is("one", "One") && b.Is("two", "Two"), "two new themes");
  a.Remove("one");
  a.Remove("two");
  settle();
  Check(a.Asked().size() == 2, "asked again");
  a.host->BringBack();
  settle();
  Check(a.Asked().empty() && a.Is("one", "One") && a.Is("two", "Two") && b.Has("one") && hub.Live("one", "One") && hub.Live("two", "Two"), "Bring them back");

  // The memory survives a restart: nothing is sent again, and a deletion is still one.
  const int before_restart = hub.commands;
  a.Restart();
  b.Restart();
  settle();
  Check(hub.commands == before_restart && a.Synced("one") && b.Synced("two"), "a restart sends nothing");
  a.Save("three", "Three");
  settle();
  a.host.reset();
  a.Remove("three");
  a.Start();
  settle();
  // A restart disarms deletions (docs/plans/v0.2/sync-phase-1.md 4.3): what went missing while Crescent was closed comes back, and a removal once it runs travels.
  Check(a.Is("three", "Three") && hub.Live("three", "Three") && b.Has("three"), "a theme removed while Crescent was closed comes back");
  a.Remove("three");
  settle();
  Check(hub.Deleted("three") && !b.Has("three"), "removed again once Crescent runs, it is deleted everywhere");

  // A command the Hub does not take is not remembered as sent: it is made again.
  hub.refuse = true;
  a.Save("two", "Two refused");
  settle();
  Check(hub.Live("two", "Two") && b.Is("two", "Two") && !a.Synced("two"), "a refused command: not synced");
  hub.refuse = false;
  settle();
  Check(b.Is("two", "Two refused") && a.Synced("two"), "and made again");

  // The marker: missing, another folder's, or older than remembered, and nothing is deleted.
  auto marker_case = [&](const std::string& what, base::OnceClosure damage) {
    std::move(damage).Run();
    a.Remove("one");
    const int commands = hub.commands;
    settle();
    Check(a.Is("one", "One") && hub.Live("one", "One") && b.Is("one", "One") && hub.commands == commands, what);
  };
  marker_case("no marker", base::BindOnce([](base::FilePath themes) { CHECK(base::DeleteFile(themes.AppendASCII(sync::kThemeMarkerName))); }, a.Themes()));
  marker_case("another folder's marker", base::BindOnce(
                                             [](base::FilePath themes) {
                                               CHECK(base::WriteFile(themes.AppendASCII(sync::kThemeMarkerName), "ffffffffffffffffffffffffffffffff 99\n"));
                                             },
                                             a.Themes()));
  const sync::ThemeMarker now = *a.Marker();
  marker_case("an older marker", base::BindOnce(
                                     [](base::FilePath themes, std::string id) {
                                       CHECK(base::WriteFile(themes.AppendASCII(sync::kThemeMarkerName), id + " 0\n"));
                                     },
                                     a.Themes(), now.folder));

  // Switched off, a removed theme is not deleted when sync is switched on again.
  a.Switch(false);
  settle();
  a.Remove("one");
  settle();
  Check(hub.Live("one", "One") && !a.Has("one") && a.host->view().standings.empty(), "off: nothing is said or done");
  a.Switch(true);
  settle();
  Check(a.Is("one", "One") && hub.Live("one", "One"), "on again: it comes back");

  // Only the newest ten copies are kept.
  for (int i = 0; i < 12; ++i) {
    a.Save("two", "Two " + std::to_string(i));
    settle();
  }
  Check(b.Is("two", "Two 11") && b.Backups("two").size() == crescent::kThemeBackupsKept && b.Kept("two", "Two 10") && !b.Kept("two", "Two"), "ten copies are kept");

  // With no Hub there is nothing to say.
  a.place.available = false;
  settle();
  Check(a.host->view().on && !a.host->view().available && a.host->view().standings.empty(), "no Hub: nothing is synced");
  a.place.available = true;

  // A themes folder that is a link is left alone.
  Computer c(&hub, root.AppendASCII("c"));
  const base::FilePath linked_themes = root.AppendASCII("dotfiles");
  CHECK(base::CreateDirectory(linked_themes));
  CHECK(crescent::MakeFolderLinkForTesting(linked_themes, c.Themes()));
  c.place.on = true;
  const int before_c = hub.commands;
  c.Start();
  settle();
  Check(base::IsDirectoryEmpty(linked_themes) && hub.commands == before_c && !c.host->view().problem.empty(), "a linked themes folder is not written");

  // The files themselves: nothing is written over what appeared or changed meanwhile.
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  sync::ThemeContent content;
  content.toml = Toml("New");
  Check(crescent::DownloadTheme(a.config, "two", content) == ThemeWrite::kChanged && a.Is("two", "Two 11"), "a download never replaces a folder");
  Check(crescent::TakeTheme(a.config, crypto, "two", "not-this-version", content, base::Time::Now(), &Recorded) == ThemeWrite::kChanged && a.Is("two", "Two 11"),
        "a take checks the version first");
  Check(crescent::RemoveTheme(a.config, crypto, "two", "not-this-version", base::Time::Now()) == ThemeWrite::kChanged && a.Has("two"), "and so does a removal");
}

// The copies in theme-backups: none for nothing, none dropped for a take that failed, the newest always the newest, and only this code's own folders touched.
void BackupsAreCareful(const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Hub hub;
  Computer a(&hub, root);
  a.Save("x", "Start");
  auto take = [&](const std::string& name, base::Time now) {
    std::string toml;
    CHECK(base::ReadFileToString(a.Folder("x").AppendASCII("crescent.toml"), &toml));
    sync::ThemeContent before;
    before.toml = toml;
    return crescent::TakeTheme(a.config, crypto, "x", sync::ThemeHash(crypto, before), Content(name), now, &Recorded);
  };
  // Folders of the person's own beside the copies, with names near a copy's: they sort before every copy and are never dropped.
  const std::vector<std::string> own = {"19000101-000000-000-mine", "19000101-000000-000-1", "19000101-000000-000-02", "19000101-000000-000 copy"};
  for (const std::string& name : own) CHECK(base::CreateDirectory(a.BackupFolder("x").AppendASCII(name)));
  auto copies = [&] { return a.BackupNames("x").size() - own.size(); };
  // All at one moment: the names count up past "-9".
  const base::Time moment = base::Time::Now();
  for (int i = 0; i < 12; ++i) Check(take("V" + std::to_string(i), moment) == ThemeWrite::kDone, "a take");
  Check(copies() == crescent::kThemeBackupsKept && a.Kept("x", "V1") && a.Kept("x", "V10") && !a.Kept("x", "V0") && !a.Kept("x", "Start"),
        "the newest ten copies are kept");
  for (const std::string& name : own) Check(base::DirectoryExists(a.BackupFolder("x").AppendASCII(name)), "a folder of the person's own stays: " + name);

  // The clock goes back a year: the copy made now is still the newest, and is not the one dropped.
  Check(take("Later", moment + base::Seconds(1)) == ThemeWrite::kDone, "a take");
  const std::string newest = a.BackupNames("x").back();
  Check(take("Back in time", moment - base::Days(365)) == ThemeWrite::kDone, "a take with an earlier clock");
  Check(a.Kept("x", "Later") && a.BackupNames("x").back() == newest + "-2", "its copy is the newest");
  Check(take("And again", moment - base::Days(365)) == ThemeWrite::kDone && a.Kept("x", "Back in time") && a.Kept("x", "Later"), "and the next one's");

  // What the newest copy already holds is not copied again.
  a.Save("x", "Back in time");
  const std::vector<std::string> before_same = a.BackupNames("x");
  Check(take("Next", base::Time::Now()) == ThemeWrite::kDone && a.BackupNames("x") == before_same, "no second copy of the same");

  // The take is told of before any file is replaced, and not made when it cannot be saved.
  bool seen = false;
  const std::vector<std::string> before_record = a.BackupNames("x");
  sync::ThemeContent next_content = Content("Next");
  Check(crescent::TakeTheme(a.config, crypto, "x", sync::ThemeHash(crypto, next_content), Content("Refused", true), base::Time::Now(),
                            [&](const std::string& backup) {
                              seen = a.Is("x", "Next") && base::PathExists(a.Folder("x").AppendASCII("crescent.toml.sync-new")) &&
                                     base::DirectoryExists(a.BackupFolder("x").AppendASCII(backup));
                              return false;
                            }) == ThemeWrite::kFailed,
        "a take that cannot be saved is not made");
  Check(seen, "it is recorded with the new files written, the old ones in place and the copy made");
  Check(a.Is("x", "Next") && !base::PathExists(a.Folder("x").AppendASCII("crescent.toml.sync-new")) && !base::PathExists(a.Folder("x").AppendASCII("light.mode")) &&
            a.BackupNames("x") == before_record,
        "and leaves nothing behind");

  // A file that cannot be replaced after another was: the old one is put back.
  const base::FilePath colors = a.Folder("x").AppendASCII("colors.toml");
  CHECK(base::WriteFile(colors, "old colors"));
  sync::ThemeContent both = Content("Next");
  both.colors = "old colors";
  sync::ThemeContent new_both = Content("Newer");
  new_both.colors = "new colors";
  const std::vector<std::string> before_half = a.BackupNames("x");
  std::string text;
  Check(crescent::TakeTheme(a.config, crypto, "x", sync::ThemeHash(crypto, both), new_both, base::Time::Now(),
                            [&](const std::string&) { return base::DeleteFile(a.Folder("x").AppendASCII("crescent.toml.sync-new")); }) == ThemeWrite::kFailed,
        "a take that fails half way");
  Check(a.Is("x", "Next") && base::ReadFileToString(colors, &text) && text == "old colors" && a.BackupNames("x") == before_half, "leaves the theme as it was");
  // And where it cannot be put back either, the take stays recorded and its copy stays.
  const base::FilePath toml = a.Folder("x").AppendASCII("crescent.toml");
  Check(crescent::TakeTheme(a.config, crypto, "x", sync::ThemeHash(crypto, both), new_both, base::Time::Now(),
                            [&](const std::string&) { return base::DeleteFile(toml) && base::CreateDirectory(toml.AppendASCII("in the way")); }) ==
            ThemeWrite::kUnfinished,
        "a take that cannot be undone says so");
  Check(a.BackupNames("x").size() == before_half.size() + 1 && base::PathExists(a.Folder("x").AppendASCII("crescent.toml.sync-new")), "with its copy and its mark");
  CHECK(base::DeletePathRecursively(toml));
  CHECK(base::DeleteFile(a.Folder("x").AppendASCII("crescent.toml.sync-new")));

  // A theme folder that cannot be written: however often it is tried, no copy is added and none is dropped.
  a.Save("x", "Locked");
  CHECK(base::DeleteFile(colors));
  const std::vector<std::string> before_locked = a.BackupNames("x");
  SetMode(a.Folder("x"), 0500);
  for (int i = 0; i < 15; ++i) Check(take("Locked " + std::to_string(i), base::Time::Now()) == ThemeWrite::kFailed, "a take into a locked folder fails");
  SetMode(a.Folder("x"), 0700);
  Check(a.BackupNames("x") == before_locked && a.Is("x", "Locked"), "failed takes leave the copies as they were");

  // A removal that has to copy (the themes folder cannot be written) and stops part way leaves no half a copy.
  a.Save("y", "Y");
  const base::FilePath extra = a.Folder("y").AppendASCII("notes");
  CHECK(base::WriteFile(extra, "mine"));
  SetMode(extra, 0);
  SetMode(a.Themes(), 0500);
  Check(crescent::RemoveTheme(a.config, crypto, "y", sync::ThemeHash(crypto, Content("Y")), base::Time::Now()) == ThemeWrite::kFailed, "a removal that fails");
  SetMode(a.Themes(), 0700);
  SetMode(extra, 0600);
  Check(a.Is("y", "Y") && a.BackupNames("y").empty(), "leaves the theme, and no part of a copy");

  // Copied whole, and nothing of it can be removed: no copy is left behind to pile up.
  SetMode(a.Folder("y"), 0500);
  SetMode(a.Themes(), 0500);
  for (int i = 0; i < 3; ++i) {
    Check(crescent::RemoveTheme(a.config, crypto, "y", sync::ThemeHash(crypto, Content("Y")), base::Time::Now()) == ThemeWrite::kFailed, "a removal that cannot be made");
  }
  SetMode(a.Themes(), 0700);
  SetMode(a.Folder("y"), 0700);
  Check(a.Is("y", "Y") && a.BackupNames("y").empty(), "leaves no copies behind");

  // A theme removed twice as it was is one copy; with another file in it, two.
  Check(crescent::RemoveTheme(a.config, crypto, "y", sync::ThemeHash(crypto, Content("Y")), base::Time::Now()) == ThemeWrite::kDone, "removed");
  const size_t first = a.BackupNames("y").size();
  a.Save("y", "Y");
  CHECK(base::WriteFile(a.Folder("y").AppendASCII("notes"), "mine"));
  Check(crescent::RemoveTheme(a.config, crypto, "y", sync::ThemeHash(crypto, Content("Y")), base::Time::Now()) == ThemeWrite::kDone && a.BackupNames("y").size() == first,
        "the same folder again adds no copy");
  a.Save("y", "Y");
  Check(crescent::RemoveTheme(a.config, crypto, "y", sync::ThemeHash(crypto, Content("Y")), base::Time::Now()) == ThemeWrite::kDone &&
            a.BackupNames("y").size() == first + 1,
        "a folder with a file less is another copy");
}

// A take that was cut short: nothing of the half-replaced folder is sent, and it is made whole before it is read.
void InterruptedTakes(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Pair pair(root);
  Computer& a = pair.a;
  a.Save("x", "Old");
  a.Save("keep", "Keep");
  Settle(tasks);
  Check(pair.b.Is("x", "Old"), "in step");
  const base::FilePath light_new = a.Folder("x").AppendASCII("light.mode.sync-new");
  // As a crash between the two renames of a take of {New, light.mode} leaves it: the new toml in place, the new light.mode still waiting.
  auto cut_short = [&] {
    const std::string backup = "20990101-000000-000";
    CHECK(base::CreateDirectory(a.BackupFolder("x").AppendASCII(backup)));
    CHECK(base::WriteFile(a.BackupFolder("x").AppendASCII(backup).AppendASCII("crescent.toml"), Toml("Old")));
    sync::ThemeMemory memory = a.Memory();
    memory.taking["x"] = sync::ThemeTaking{sync::ThemeHash(crypto, Content("Old")), sync::ThemeHash(crypto, Content("New", true)), backup};
    CHECK(base::WriteFile(a.memory, sync::WriteThemeMemory(memory)));
    a.Save("x", "New");
    CHECK(base::WriteFile(light_new, ""));
  };

  a.host.reset();
  cut_short();
  int commands = pair.hub.commands;
  a.Start();
  Settle(tasks);
  Check(pair.hub.commands == commands && pair.hub.Live("x", "Old") && pair.b.Is("x", "Old"), "a half-replaced theme is not sent");
  Check(a.Is("x", "Old") && !base::PathExists(light_new) && a.Memory().taking.empty() && a.Synced("x"), "the copy is put back");
  Check(a.Kept("x", "New"), "and what was there is kept");

  // While it cannot be put back, the folder is left out of sync and said to be.
  a.host.reset();
  cut_short();
  SetMode(a.Folder("x"), 0500);
  commands = pair.hub.commands;
  a.Start();
  Settle(tasks);
  Check(pair.hub.commands == commands && a.Reason("x") == "CANNOT_WRITE" && !a.Synced("x") && a.Memory().taking.count("x"), "unfinished: not sent, and said");
  SetMode(a.Folder("x"), 0700);
  tasks.FastForwardBy(base::Minutes(6));
  Check(a.Is("x", "Old") && a.Synced("x") && pair.hub.commands == commands && a.Memory().taking.empty(), "finished once it can be");

  // Cut short while sync is then switched off: the theme is made whole all the same.
  a.host.reset();
  cut_short();
  a.place.on = false;
  a.Start();
  Settle(tasks);
  Check(a.Is("x", "Old") && !base::PathExists(light_new) && a.Memory().taking.empty(), "also with sync switched off");
  a.Switch(true);
  Settle(tasks);

  // The take is saved before any file is replaced: where it cannot be saved, nothing is.
  const base::FilePath b_data = pair.b.memory.DirName();
  SetMode(b_data, 0500);
  a.Save("x", "While b cannot save");
  Settle(tasks);
  Check(pair.hub.Live("x", "While b cannot save") && pair.b.Is("x", "Old") && pair.b.Reason("x") == "CANNOT_WRITE", "a take that cannot be remembered is not made");
  SetMode(b_data, 0700);
  tasks.FastForwardBy(base::Minutes(6));
  Check(pair.b.Is("x", "While b cannot save") && pair.b.Memory().taking.empty(), "and is made once it can be");

  // New files of a take that was never recorded replaced nothing: they go, and the theme syncs.
  CHECK(base::WriteFile(light_new, ""));
  a.Save("x", "Edited");
  Settle(tasks);
  Check(!base::PathExists(light_new) && pair.b.Is("x", "Edited"), "an unrecorded leftover is removed");

  // Folders a download was being made in, from an earlier run.
  auto folder = [&](const std::string& name, const char* file, base::Time when) {
    const base::FilePath path = a.Themes().AppendASCII(name);
    CHECK(base::CreateDirectory(path));
    CHECK(base::WriteFile(path.AppendASCII(file), "x"));
    CHECK(base::TouchFile(path, when, when));
    return path;
  };
  const base::Time old = base::Time::Now() - base::Days(2);
  const base::FilePath left = folder(".sync-Ab12cD", "crescent.toml", old);
  const base::FilePath newer = folder(".sync-Ab12cE", "crescent.toml", base::Time::Now() + base::Days(2));
  const base::FilePath other_file = folder(".sync-Ab12cF", "notes", old);
  const base::FilePath other_name = folder(".sync-notes", "crescent.toml", old);
  a.host->Look();
  Settle(tasks);
  Check(!base::PathExists(left), "an old staging folder is removed");
  Check(base::PathExists(newer) && base::PathExists(other_file) && base::PathExists(other_name), "a newer one, and folders that are not this code's, stay");
}

// A themes folder put in the old one's place while a pass runs does not get the old one's marker.
void ReplacedDuringAPass(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Pair pair(root);
  Computer& a = pair.a;
  a.Save("x", "X");
  a.Save("y", "Y");
  Settle(tasks);
  a.on_command = base::BindOnce(
      [](Computer* a) {
        CHECK(base::DeletePathRecursively(a->Themes()));
        a->Save("x", "X edited");
        CHECK(base::WriteFile(a->Themes().AppendASCII(sync::kThemeMarkerName), "ffffffffffffffffffffffffffffffff 3\n"));
      },
      &a);
  a.Save("x", "X edited");
  Settle(tasks);
  Check(pair.hub.Live("y", "Y") && pair.b.Is("y", "Y") && a.Is("y", "Y"), "a folder replaced during a pass deletes nothing");
}

// Switched off and on again while one pass waits for its answer: what was removed meanwhile is not deleted.
void FlickedDuringAPass(base::test::TaskEnvironment& tasks, const base::FilePath& root, bool quit_after) {
  Pair pair(root);
  Computer& a = pair.a;
  a.Save("x", "X");
  a.Save("y", "Y");
  Settle(tasks);
  a.hold_commands = true;
  a.Save("x", "X edited");
  tasks.FastForwardBy(base::Seconds(45));
  Check(a.held_answers.size() == 1 && a.host->busy(), "a pass waits");
  a.Switch(false);
  a.Remove("y");
  a.Switch(true);
  a.hold_commands = false;
  if (quit_after) a.place.held = true;
  a.Answer();
  tasks.FastForwardBy(base::Seconds(1));
  if (quit_after) {
    Check(!a.Memory().on, "the switch's off is saved with the pass");
    a.host.reset();
    a.place.held = false;
    a.Start();
  }
  Settle(tasks);
  Check(pair.hub.Live("y", "Y") && pair.b.Is("y", "Y") && a.Is("y", "Y"), quit_after ? "off and on, then a quit: nothing is deleted" : "off and on during a pass deletes nothing");
}

// A theme that cannot be written is said so, and tried again after longer and longer.
void CannotWrite(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Pair pair(root);
  Computer& a = pair.a;
  Computer& b = pair.b;
  a.Save("x", "X");
  Settle(tasks);
  SetMode(b.Folder("x"), 0500);
  a.Save("x", "X 2");
  // Every try makes a copy and takes it away again, which the folder of copies shows.
  int tries = 0;
  base::Time last;
  auto watch = [&](int seconds) {
    for (int i = 0; i < seconds; ++i) {
      tasks.FastForwardBy(base::Seconds(1));
      base::File::Info info;
      if (base::GetFileInfo(b.BackupFolder("x"), &info) && info.last_modified != last) {
        last = info.last_modified;
        ++tries;
      }
    }
  };
  for (int i = 0; i < 120 && !tries; ++i) watch(1);
  watch(8);
  Check(tries == 2, "tried again after 5 seconds: " + std::to_string(tries));
  watch(292);
  Check(tries >= 5 && tries <= 7, "then after longer and longer: " + std::to_string(tries) + " in five minutes");
  Check(b.Reason("x") == "CANNOT_WRITE" && !b.Synced("x") && !sync::ThemeReasonText(b.Reason("x"), "x").empty() && b.BackupNames("x").empty(), "and it is said");
  tries = 0;
  a.Save("x", "X 3");
  watch(70);
  Check(tries >= 1, "a new version is tried at once");
  SetMode(b.Folder("x"), 0700);
  tasks.FastForwardBy(base::Minutes(6));
  Check(b.Is("x", "X 3") && b.Synced("x") && b.Reason("x").empty(), "and taken once it can be");

  // A download too.
  SetMode(b.Themes(), 0500);
  a.Save("z", "Z");
  Settle(tasks);
  Check(!b.Has("z") && b.Reason("z") == "CANNOT_WRITE", "a download that cannot be written is said");
  SetMode(b.Themes(), 0700);
  tasks.FastForwardBy(base::Minutes(6));
  Check(b.Is("z", "Z") && b.Synced("z"), "and made later");
}

// A send that did not take is remembered; the vault growing afterwards rewrites neither the memory nor the marker.
void Bookkeeping(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Pair pair(root);
  Computer& a = pair.a;
  a.Save("x", "X");
  Settle(tasks);
  pair.hub.swallow = true;
  a.Save("x", "X 2");
  Settle(tasks);
  Check(a.Reason("x") == "VAULT_FULL", "a send that did not take");
  pair.hub.swallow = false;
  std::string memory, marker, memory_after, marker_after;
  base::File::Info info, info_after;
  CHECK(base::ReadFileToString(a.memory, &memory) && base::GetFileInfo(a.memory, &info));
  CHECK(base::ReadFileToString(a.Themes().AppendASCII(sync::kThemeMarkerName), &marker));
  pair.b.Save("other", "Other, which grows the synced state");
  Settle(tasks);
  CHECK(a.Is("other", "Other, which grows the synced state"));
  CHECK(base::ReadFileToString(a.memory, &memory));  // the download is remembered
  CHECK(base::ReadFileToString(a.Themes().AppendASCII(sync::kThemeMarkerName), &marker) && base::GetFileInfo(a.memory, &info));
  // Now only the state's size differs from pass to pass: another record, of which this computer keeps nothing.
  Check(Hub::Ok(sync::ParseJson(pair.hub.hub->CallText("command", "{\"command\":{\"actor\":{\"type\":\"user\"},\"ops\":[{\"op\":\"collection.put\","
                                                                   "\"collection\":\"settings\",\"key\":\"hub.note\",\"scope\":\"all\",\"value\":\""
                                                                   "growgrowgrowgrowgrowgrowgrowgrow\"}]}}"))),
        "the synced state grows");
  Settle(tasks);
  CHECK(base::ReadFileToString(a.memory, &memory_after) && base::GetFileInfo(a.memory, &info_after));
  CHECK(base::ReadFileToString(a.Themes().AppendASCII(sync::kThemeMarkerName), &marker_after));
  Check(memory_after == memory && info_after.last_modified == info.last_modified && marker_after == marker, "bookkeeping writes neither the memory nor the marker");
}

// A pass whose answers keep coming is not given up, however long it takes.
void SlowPass(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Pair pair(root);
  Computer& a = pair.a;
  tasks.FastForwardBy(base::Seconds(1));
  a.hold_commands = true;
  a.Save("x", "X");
  a.Save("y", "Y");
  a.Save("z", "Z");
  const int before = pair.hub.commands;
  tasks.FastForwardBy(base::Seconds(45));
  for (int i = 0; i < 3; ++i) {
    tasks.FastForwardBy(base::Seconds(90));
    Check(a.held_answers.size() == 1, "one command waits: " + std::to_string(a.held_answers.size()));
    a.Answer();
    tasks.FastForwardBy(base::Seconds(1));
  }
  a.hold_commands = false;
  Settle(tasks);
  Check(pair.hub.commands == before + 3 && a.Synced("x") && a.Synced("y") && a.Synced("z"), "a slow pass that gets answers is finished once");

  // One that gets none is given up, and the next one does the work.
  a.hold_commands = true;
  a.Save("x", "X 2");
  tasks.FastForwardBy(base::Seconds(45));
  a.hold_commands = false;
  tasks.FastForwardBy(base::Minutes(3));
  Check(!a.host->busy() && a.Synced("x") && pair.hub.Live("x", "X 2"), "a pass with no answer is given up");
}

// "Delete everywhere" is for the themes the question named when it was drawn.
void AskedAsDrawn(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Pair pair(root);
  Computer& a = pair.a;
  a.Save("p", "P");
  a.Save("q", "Q");
  Settle(tasks);
  a.Remove("p");
  a.Remove("q");
  Settle(tasks);
  Check(a.Asked() == (std::vector<std::string>{"p", "q"}), "asked of two");
  base::RepeatingClosure drawn = a.host->DeleteEverywhereAnswer();
  pair.b.Save("r", "R");
  Settle(tasks);
  a.Remove("r");
  Settle(tasks);
  Check(a.Asked() == (std::vector<std::string>{"p", "q", "r"}), "a third joins the question");
  drawn.Run();
  Settle(tasks);
  Check(pair.hub.Deleted("p") && pair.hub.Deleted("q") && pair.hub.Live("r", "R") && a.Asked() == std::vector<std::string>{"r"}, "only what was seen is deleted");
}

// What sync writes has the permissions a theme made by hand has.
void Permissions(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
#if BUILDFLAG(IS_POSIX)
  for (const int mask : {022, 077}) {
    const mode_t before = umask(static_cast<mode_t>(mask));
    sync::providers::OpenSslCrypto provider;
    const sync::Crypto crypto(provider.table());
    Hub hub;
    Computer a(&hub, root.AppendASCII(std::to_string(mask)));
    const sync::ThemeContent content = Content("X", true);
    Check(crescent::DownloadTheme(a.config, "x", content) == ThemeWrite::kDone, "downloaded");
    const std::string what = " with umask " + std::to_string(mask);
    Check(Mode(a.Themes()) == (0755 & ~mask) && Mode(a.Folder("x")) == (0755 & ~mask), "folders" + what);
    Check(Mode(a.Folder("x").AppendASCII("crescent.toml")) == (0644 & ~mask) && Mode(a.Folder("x").AppendASCII("light.mode")) == (0644 & ~mask), "files" + what);
    Check(crescent::TakeTheme(a.config, crypto, "x", sync::ThemeHash(crypto, content), Content("Y", true), base::Time::Now(), &Recorded) == ThemeWrite::kDone, "taken");
    Check(Mode(a.Folder("x").AppendASCII("crescent.toml")) == (0644 & ~mask) && Mode(a.Folder("x").AppendASCII("light.mode")) == (0644 & ~mask), "taken files" + what);
    umask(before);
  }
#else
  printf("SKIPPED (Windows has no file modes or umask): what sync writes has the permissions of a theme made by hand\n");
#endif
}


// ---- The account link (native/core/sync/config_link.h; docs/plans/v0.2/sync-phase-1.md section 4) ----

// Every file and folder below `dir`, with its bytes: two of these are equal when nothing was written, changed or removed.
std::string Snapshot(const base::FilePath& dir) {
  std::map<std::string, std::string> files;
  base::FileEnumerator entries(dir, true, base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES);
  for (base::FilePath path = entries.Next(); !path.empty(); path = entries.Next()) {
    std::string text = "<folder>";
    if (!base::DirectoryExists(path)) CHECK(base::ReadFileToString(path, &text));
    files[path.AsUTF8Unsafe().substr(dir.AsUTF8Unsafe().size())] = text;
  }
  std::string all;
  for (const auto& [name, text] : files) all += name + "\n" + text + "\n--\n";
  return all;
}

bool HasProblem(const Computer& c, const std::string& part) { return c.host->view().problem.find(part) != std::string::npos; }

// The gap: account A's themes are not sent to B's vault and B's are not written into A's folder, and what the pause leaves alone comes back whole.
void AnotherAccount(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h2;
  Computer other(&h2, root.AppendASCII("other"));  // B's own Hub computer, with a theme of its own
  other.account = "acct-b";
  other.place.on = true;
  other.Save("reef", "Reef of B");
  other.Start();
  Computer j(&h1, root.AppendASCII("j"));  // joined to A's Hub
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("harbor", "Harbor");
  j.Save("paper", "Paper");
  j.Start();
  Settle(tasks);
  Check(h1.Live("harbor", "Harbor") && h1.Live("paper", "Paper") && j.Synced("harbor") && h2.Live("reef", "Reef of B"), "one account: as before");
  Check(j.asked["status"] > 0 && j.asked["flush"] == 0 && other.asked["flush"] == 0, "nothing waits in a queue: no pass flushes, on either kind of computer");
  Check(j.link.kind == sync::ConfigOwnerRead::Kind::kPresent && j.link.owner.account == "acct-a" && j.link.owner.vault == h1.Vault() && j.link_writes == 1,
        "the first pass stored the link");
  Check(j.host->view().link == sync::ConfigLinkState::kSame && j.host->view().owner_account == "acct-a" && j.host->view().party_account == "acct-a", "and it is the same");

  // A signs out and B signs in: this computer's pairing is now with B's Hub.
  const std::string before = Snapshot(j.config);
  j.account = "acct-b";
  j.Repoint(&h2);
  j.asked.clear();
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kOther && j.host->view().owner_account == "acct-a" && j.host->view().party_account == "acct-b", "another account's Hub: paused");
  Check(!h2.Has("harbor") && !h2.Has("paper") && h2.Live("reef", "Reef of B"), "nothing of A's reaches B's vault");
  Check(!j.Has("reef") && Snapshot(j.config) == before, "nothing of B's is written here, and the folder is byte for byte as it was");
  Check(j.asked["themeRecords"] == 0 && j.asked["command"] == 0 && j.asked["flush"] == 0 && j.asked["status"] > 0, "while paused, no records are asked for, nothing is sent and the queue is not flushed");
  Check(j.host->view().standings.empty() && j.host->view().ask_delete.empty() && !j.Synced("harbor"), "and no theme says it is synced");
  Check(!j.Memory().on && j.Memory().vault == h1.Vault() && j.Memory().base.count("harbor"), "the pause is saved as sync off, the memory kept");
  Check(j.link.owner.account == "acct-a" && j.link.owner.vault == h1.Vault() && j.link_writes == 1, "the pause does not change the link");

  // Things happen here meanwhile; nothing travels. A restart changes nothing.
  j.Remove("paper");
  j.Save("tide", "Tide");
  j.Restart();
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kOther && !h2.Has("tide") && !h2.Has("harbor") && j.asked["themeRecords"] == 0 && j.asked["command"] == 0,
        "after a restart it is paused the same way");
  Check(!j.Has("paper") && j.Is("tide", "Tide") && !j.Has("reef"), "and the folder is as the person left it");
  Check(!h1.Has("tide") && h1.Live("paper", "Paper"), "A's vault is untouched");

  // Turning the switch off and on again does not skip the question.
  j.Switch(false);
  Settle(tasks);
  j.Switch(true);
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kOther && j.link.owner.vault == h1.Vault() && !h2.Has("tide"), "off and on: still paused, the link kept");

  // A's vault again: sync resumes; what was removed meanwhile comes back and nothing is deleted.
  j.account = "acct-a";
  j.Repoint(&h1);
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kSame && j.Memory().on, "A's Hub again: it runs");
  Check(j.link.owner.vault == h1.Vault() && j.link.owner.account == "acct-a", "under the same link");
  Check(j.Is("paper", "Paper") && h1.Live("paper", "Paper") && !h1.Deleted("paper") && h1.Live("harbor", "Harbor"), "a theme removed during the pause comes back, and nothing is deleted");
  j.Remove("paper");
  Settle(tasks);
  Check(h1.Deleted("paper"), "and once that pass has completed, a deletion travels again");
  Check(h1.Live("tide", "Tide") && j.Synced("tide"), "and what was made meanwhile is sent");
  Check(!h2.Has("tide") && !h2.Has("harbor"), "B's vault never saw any of it");
}

bool Mentions(const std::vector<std::string>& answers, const std::string& what) {
  for (const std::string& answer : answers) {
    if (answer.find(what) != std::string::npos) return true;
  }
  return false;
}

std::string Notes(const Computer& c) {
  std::string text;
  base::ReadFileToString(c.memory, &text);
  return text;
}

// The notes as they are once a Move has made them forget the common ground (finding 2 and 3 of the third review): the same notes with no base and no confirmed deletion. Notes that
// are not there, or do not read, are as they are.
std::string ForgottenNotes(const std::string& notes) {
  sync::ThemeMemory memory;
  if (!sync::ReadThemeMemory(notes, &memory)) return notes;
  memory.base.clear();
  memory.confirmed.clear();
  return sync::WriteThemeMemory(memory);
}

// A pairing that changes in the middle of a pass. `blind`: the host cannot see it (the party it asks for still says the first one, as a party whose vault cannot be told at
// once does), so only the vault's own refusal (WRONG_VAULT) protects, and it must be heard: the pass ends and the next look comes in about a second, not at the next poll.
// `at_records`: it happens as the records are asked rather than as a command is sent.
void PairingChangesMidPass(base::test::TaskEnvironment& tasks, const base::FilePath& root, bool blind, bool at_records) {
  Hub h1, h2;
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("harbor", "Harbor");
  j.Start();
  Settle(tasks);
  Check(h1.Live("harbor", "Harbor"), "in step");
  j.Save("tide", "Tide");
  j.Restart();  // its poll now falls well after the checks below
  const std::string a_vault = h1.Vault();
  base::OnceClosure switch_pairing = base::BindOnce(
      [](Computer* c, Hub* other, bool blind, std::string vault) {
        if (blind) c->party_blind = sync::ConfigParty{"acct-a", vault};
        c->account = "acct-b";
        c->Repoint(other);
        c->joined->wrong_vault_expected = true;
      },
      &j, &h2, blind, a_vault);
  (at_records ? j.on_records : j.on_command) = std::move(switch_pairing);
  tasks.FastForwardBy(base::Milliseconds(10500));  // the quiet time of the new theme is over
  const std::string refused = "WRONG_VAULT";
  if (blind) {
    // Only the vault says so, and what it says is exactly this.
    Check(Mentions(at_records ? j.records_answers : j.command_answers, refused), "the vault answers WRONG_VAULT to what was planned for the other one");
  }
  const sync::Json status = j.joined->replica->Status();
  const sync::Json* pending = status.Get("pending");
  Check(pending && pending->is_int() && pending->as_int() == 0, "the other pairing's replica queued nothing");
  Check(!h2.Has("tide") && !h1.Has("tide") && !j.Synced("tide") && !h2.Has("harbor"), "a command planned for one vault is sent to neither of the others");
  j.party_blind.reset();
  tasks.FastForwardBy(base::Seconds(2));  // not a poll: the pass looked again by itself
  Check(j.host->view().link == sync::ConfigLinkState::kOther, "and the next pass, soon after, judges again: paused");
  Check(!h2.Has("tide") && !h1.Has("tide"), "and sends nothing");
}

// The pairing changes while the theme memory is read for an adoption: the account and the vault are never taken from two moments.
void AdoptionRace(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h2;
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("harbor", "Harbor");
  j.Start();
  Settle(tasks);
  Check(h1.Live("harbor", "Harbor") && j.link.kind == sync::ConfigOwnerRead::Kind::kPresent, "synced before");
  j.host.reset();
  j.link = sync::ConfigOwnerRead();  // as before the link existed: the memory names A's vault
  j.link_writes = 0;
  j.asked.clear();
  const std::string notes = Notes(j);
  j.on_link_read = base::BindOnce(
      [](Computer* c, Hub* other) {
        // A's pairing answered `status`; B's opens while the memory is being read.
        c->account = "acct-b";
        c->Repoint(other);
      },
      &j, &h2);
  j.Start();
  tasks.FastForwardBy(base::Milliseconds(500));
  Check(j.link.kind == sync::ConfigOwnerRead::Kind::kAbsent && j.link_writes == 0, "nothing is adopted by the pass that was bound to the other pairing");
  Check(j.asked["themeRecords"] == 0 && j.asked["command"] == 0 && !h2.Has("harbor") && Notes(j) == notes, "nothing is asked, sent or written");
  Settle(tasks);
  // The next pass judges B's pairing from the start: the memory names A's vault, so the owner is that vault with no account, and B's vault is another party.
  Check(j.link.kind == sync::ConfigOwnerRead::Kind::kPresent && j.link.owner.vault == h1.Vault() && j.link.owner.account.empty(), "the owner is what the memory says, never B's account with A's vault");
  Check(j.host->view().link == sync::ConfigLinkState::kOther && j.asked["themeRecords"] == 0 && j.asked["command"] == 0 && !h2.Has("harbor") && !h2.Has("tide"),
        "and B's vault gets nothing, on this pass or the next");

  // The pairing changes between `status` being asked and answered: no party, nothing runs.
  Computer k(&h1, root.AppendASCII("k"));
  k.Join();
  k.account = "acct-a";
  k.place.on = true;
  k.Save("reef", "Reef");
  k.Start();
  Settle(tasks);
  Check(h1.Live("reef", "Reef"), "another computer in step");
  k.asked.clear();
  k.Save("kelp", "Kelp");
  k.on_status = base::BindOnce(
      [](Computer* c, Hub* other) {
        c->account = "acct-b";
        c->Repoint(other);
      },
      &k, &h2);
  k.host->Look();
  tasks.FastForwardBy(base::Milliseconds(500));
  Check(k.asked["themeRecords"] == 0 && k.asked["command"] == 0 && !h2.Has("kelp") && !h2.Has("reef"), "an answer of one pairing under the account of another is not a party");
  Settle(tasks);
  Check(k.host->view().link == sync::ConfigLinkState::kOther && !h2.Has("kelp"), "the next pass judges the pairing that is open");
}

// An answer to the records question that arrives after the pairing changed is not looked at.
void LateRecords(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h2;
  Computer a(&h1, root.AppendASCII("a"));
  a.account = "acct-a";
  a.place.on = true;
  a.Start();
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("harbor", "Harbor");
  j.Start();
  Settle(tasks);
  Check(h1.Live("harbor", "Harbor") && a.Is("harbor", "Harbor"), "in step");
  a.Save("novel", "Novel");
  a.host->Look();
  tasks.FastForwardBy(base::Seconds(12));
  Check(h1.Live("novel", "Novel") && !j.Has("novel"), "a theme the Hub has and this computer does not yet");
  j.hold_records = true;
  j.host->Look();
  tasks.FastForwardBy(base::Milliseconds(500));
  Check(j.held_answers.size() == 1 && !j.Has("novel"), "its records are on the way");
  const std::string before = Snapshot(j.config);
  const std::string notes = Notes(j);
  j.asked.clear();
  j.account = "acct-b";
  j.Repoint(&h2);
  j.Answer();
  tasks.FastForwardBy(base::Milliseconds(500));  // heard, and before the look that follows
  Check(!j.Has("novel") && Snapshot(j.config) == before && Notes(j) == notes, "the late answer changes no file and no note");
  Check(j.asked["command"] == 0 && !h2.Has("novel") && !h2.Has("harbor"), "and nothing is sent");
  j.hold_records = false;
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kOther && !j.Has("novel"), "the next pass finds the other pairing: paused");
}

// B's real replica has a theme command queued when B's pairing opens under A's link: the pass is paused, so the theme host asks for no flush and sends nothing. (The
// browser's own replica sync is not the theme host's: a command an earlier build queued there can still go by it, the known limit of docs/plans/v0.2/sync-phase-1.md 10.)
void PausedQueueStaysQueued(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h2;
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("harbor", "Harbor");
  j.Start();
  Settle(tasks);
  Check(h1.Live("harbor", "Harbor") && j.link.owner.account == "acct-a", "A's link is in force");
  j.account = "acct-b";
  j.Repoint(&h2);
  const sync::Crypto crypto(h2.provider.table());
  sync::Json args = sync::Json::MakeObject();
  args.Set("command", sync::ThemePutCommand(crypto, "stray", Content("Stray"), {}));
  const sync::Json queued = sync::ParseJson(j.joined->replica->CallText("command", sync::CanonicalJson(args)));
  Check(Hub::Ok(queued), "a theme command waits in B's replica");
  auto pending = [&] {
    const sync::Json status = j.joined->replica->Status();
    const sync::Json* count = status.Get("pending");
    return count && count->is_int() ? count->as_int() : -1;
  };
  Check(pending() == 1, "one change waits");
  j.asked.clear();
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kOther, "B's pairing under A's link: paused");
  Check(j.asked["flush"] == 0 && j.asked["command"] == 0 && j.asked["themeRecords"] == 0, "the pass asks for no flush, no records and sends nothing");
  Check(pending() == 1 && !h2.Has("stray"), "nothing reached B's Hub");
}

// The pairing changes after the records were answered and the file task was posted, before it ran: the task writes nothing, and nothing of it is saved.
void FileTaskAfterTheSwitch(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h2;
  Computer a(&h1, root.AppendASCII("a"));
  a.account = "acct-a";
  a.place.on = true;
  a.Start();
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("harbor", "Harbor");
  j.Start();
  Settle(tasks);
  Check(h1.Live("harbor", "Harbor") && a.Is("harbor", "Harbor"), "in step");
  a.Save("novel", "Novel");
  a.host->Look();
  tasks.FastForwardBy(base::Seconds(12));
  Check(h1.Live("novel", "Novel") && !j.Has("novel"), "a theme the Hub has and this computer does not yet");
  const std::string before = Snapshot(j.config);
  const std::string notes = Notes(j);
  // The place is asked right after the records answer is heard, just before the file task is posted: B's pairing opens there, and the browser tells the host.
  j.after_records = base::BindOnce(
      [](Computer* c, Hub* other) {
        c->account = "acct-b";
        c->Repoint(other);
        c->host->PartyMayHaveChanged();
      },
      &j, &h2);
  j.host->Look();
  tasks.FastForwardBy(base::Milliseconds(500));
  Check(!j.Has("novel") && Snapshot(j.config) == before, "the task wrote nothing in the config folder");
  Check(Notes(j) == notes, "and nothing in the notes");
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kOther && !j.Has("novel") && !h2.Has("novel"), "and the next pass finds B's pairing: paused");
}

// A short visit by another party: B is open when a look begins, A is open again before B's `status` answer is heard. B was seen, so A's next pass deletes nothing, whatever
// happened to the notes. `restart_first`: the host had just been started (it has not completed a pass), as after a quit.
void ShortVisitDisarms(base::test::TaskEnvironment& tasks, const base::FilePath& root, bool restart_first) {
  Hub h1, h2;
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("p", "P");
  j.Start();
  Settle(tasks);
  Check(h1.Live("p", "P") && j.Synced("p"), "synced under A");
  if (restart_first) j.Restart();
  j.account = "acct-b";
  j.Repoint(&h2);
  j.Remove("p");
  j.on_status = base::BindOnce(
      [](Computer* c, Hub* back) {
        c->account = "acct-a";
        c->Repoint(back);
      },
      &j, &h1);
  j.host->Look();
  tasks.FastForwardBy(base::Milliseconds(500));
  Check(h1.Live("p", "P") && !h1.Deleted("p"), "B was seen, its answer dropped: nothing is deleted");
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kSame, "A is open again");
  Check(j.Is("p", "P") && h1.Live("p", "P") && !h1.Deleted("p") && j.Asked().empty(), "the removed theme comes back; nothing is deleted and nothing is asked");
  j.Remove("p");
  Settle(tasks);
  Check(h1.Deleted("p"), "and once that pass has completed, a deletion travels again");
}

// B's pairing opens while B's Hub is offline: no vault answers and this computer is not "joined" yet, but the open pairing is another account's. That is a party, and it
// disarms deletions; A returning deletes nothing.
// `silent`: the Hub of that pairing does not answer, so this computer has no Hub at all (otherwise the pairing is open and answers, as another account's vault).
void PairingOpenedWhileOffline(base::test::TaskEnvironment& tasks, const base::FilePath& root, bool silent) {
  Hub h1;
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("p", "P");
  j.Save("q", "Q");
  j.Start();
  Settle(tasks);
  Check(h1.Live("p", "P") && j.Synced("p"), "synced under A");
  // B's pairing opens, its Hub does not answer: nothing is available, and the party is B's account with no vault.
  j.party_blind = sync::ConfigParty{"acct-b", ""};
  if (silent) j.place.available = false;
  j.host->PartyMayHaveChanged();
  j.host->Look();
  tasks.FastForwardBy(base::Seconds(40));
  j.Remove("p");
  tasks.FastForwardBy(base::Seconds(40));
  Check(h1.Live("p", "P") && !h1.Deleted("p"), "while B's pairing is open, nothing of A's is deleted");
  // A is open again.
  j.party_blind.reset();
  j.place.available = true;
  j.host->PartyMayHaveChanged();
  Settle(tasks);
  Check(j.Is("p", "P") && h1.Live("p", "P") && !h1.Deleted("p"), "A returns: the removed theme comes back, nothing is deleted");
  j.Remove("q");
  Settle(tasks);
  Check(h1.Deleted("q") && h1.Live("p", "P"), "and after that pass a deletion travels again");
}

// Signing out, no Hub: the run is broken, and what is removed meanwhile is not deleted when the same account returns.
void SignOutDisarms(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1;
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("p", "P");
  j.Save("q", "Q");
  j.Start();
  Settle(tasks);
  Check(h1.Live("p", "P") && j.Synced("p"), "synced");
  j.place.available = false;
  j.host->Look();
  tasks.FastForwardBy(base::Seconds(5));
  j.Remove("p");
  Settle(tasks);
  j.place.available = true;
  j.host->Look();
  Settle(tasks);
  Check(j.Is("p", "P") && h1.Live("p", "P") && !h1.Deleted("p"), "signed out, a theme removed, signed in again: it comes back");
  j.Remove("q");
  Settle(tasks);
  Check(h1.Deleted("q") && h1.Live("p", "P"), "and then a deletion travels");
}

// A restart disarms: what is removed before the first pass has completed comes back, and explicit answers still work at once.
void RestartDisarms(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub hub;
  Computer a(&hub, root.AppendASCII("a"));
  a.place.on = true;
  a.Save("p", "P");
  a.Save("q", "Q");
  a.Save("r", "R");
  a.Start();
  Settle(tasks);
  Check(hub.Live("p", "P") && hub.Live("q", "Q") && hub.Live("r", "R"), "synced");
  a.Remove("p");
  Settle(tasks);
  Check(hub.Deleted("p"), "in a run of passes a deletion travels at once");
  a.host.reset();
  a.Remove("q");
  a.Start();
  Settle(tasks);
  Check(a.Is("q", "Q") && hub.Live("q", "Q") && !hub.Deleted("q"), "removed while Crescent was closed: it comes back");
  a.Remove("q");
  Settle(tasks);
  Check(hub.Deleted("q"), "and once the first pass has completed, a deletion travels");
}

// The switch goes off while the notes cannot be read: the off is not marked applied, and it is applied once they can be read. Nothing is deleted after the return either.
void OffWithUnreadableNotes(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub hub;
  Computer a(&hub, root.AppendASCII("a"));
  a.place.on = true;
  a.Save("p", "P");
  a.Save("q", "Q");
  a.Start();
  Settle(tasks);
  Check(hub.Live("p", "P") && a.Memory().on, "synced, and the notes say on");
  const base::FilePath moved = a.memory.AddExtensionASCII("kept");
  CHECK(base::Move(a.memory, moved));
  CHECK(base::CreateDirectory(a.memory));  // where the notes are: not a file, so not readable as one
  a.Switch(false);
  Settle(tasks);
  Check(!a.host->view().on, "off");
  CHECK(base::DeletePathRecursively(a.memory));
  CHECK(base::Move(moved, a.memory));
  Check(a.Memory().on, "the notes still say on: the off was not saved");
  a.Remove("p");
  a.host->Look();  // the switch is still off: the off that was not applied is tried again
  Settle(tasks);
  Check(!a.Memory().on, "the off is applied once the notes can be read");
  a.Switch(true);
  Settle(tasks);
  Check(a.Is("p", "P") && hub.Live("p", "P") && !hub.Deleted("p"), "on again: the removed theme comes back and nothing is deleted");
}

// A pass that was given up for time: its flag is set, so its file task, when it runs at last, writes nothing. The task is held back by hand.
void TimedOutFileTask(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h2;
  Computer a(&h1, root.AppendASCII("a"));
  a.account = "acct-a";
  a.place.on = true;
  a.Start();
  Computer j(&h1, root.AppendASCII("j"));
  j.manual = base::MakeRefCounted<base::TestSimpleTaskRunner>();
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("harbor", "Harbor");
  j.Start();
  Pump(tasks, j, base::Seconds(100));
  Check(h1.Live("harbor", "Harbor") && a.Is("harbor", "Harbor"), "in step");
  a.Save("novel", "Novel");
  a.host->Look();
  Pump(tasks, j, base::Seconds(12));
  Check(h1.Live("novel", "Novel") && !j.Has("novel"), "a theme the Hub has and this computer does not yet");
  const std::string before = Snapshot(j.config);
  const std::string notes = Notes(j);
  // The pass reaches its file task, which does not run.
  j.host->Look();
  tasks.FastForwardBy(base::Seconds(1));
  Check(j.manual->HasPendingTask() && j.host->busy(), "the pass waits for its file task");
  // It is given up for time (the next look finds it too old); the host sets its flag and starts another pass.
  tasks.FastForwardBy(crescent::ThemeSyncHost::kPassTimeout + base::Seconds(5));
  j.host->Look();
  // By then another account's pairing is open, and the file sequence gets to the task at last, before anything else happens.
  j.account = "acct-b";
  j.Repoint(&h2);
  j.host->PartyMayHaveChanged();
  j.manual->RunPendingTasks();
  Check(!j.Has("novel") && Snapshot(j.config) == before, "the task that was given up wrote nothing in the config folder");
  Check(Notes(j) == notes, "and nothing in the notes");
}

// Writes that were made are recorded, also when the pass is found stale: the file task saves the notes right after its writes. A newer version made elsewhere meanwhile is
// then taken, not overwritten with what this computer wrote from the older one.
void WritesAreRecorded(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h2;
  Computer a(&h1, root.AppendASCII("a"));
  a.account = "acct-a";
  a.place.on = true;
  a.Save("x", "X1");
  a.Start();
  Computer j(&h1, root.AppendASCII("j"));
  j.manual = base::MakeRefCounted<base::TestSimpleTaskRunner>();
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Start();
  Pump(tasks, j, base::Seconds(100));
  Check(h1.Live("x", "X1") && j.Is("x", "X1") && j.Synced("x"), "in step on both");
  a.Save("x", "X3");
  a.host->Look();
  Pump(tasks, j, base::Seconds(12));
  Check(h1.Live("x", "X3") && j.Is("x", "X1"), "a version this computer has not taken yet");
  // The pass reaches its file task; the task runs; and before its answer is heard the pairing changes.
  j.host->Look();
  for (int i = 0; i < 40 && !j.manual->HasPendingTask(); ++i) tasks.FastForwardBy(base::Milliseconds(50));
  Check(j.manual->HasPendingTask(), "the file task is waiting");
  j.manual->RunPendingTasks();
  j.account = "acct-b";
  j.Repoint(&h2);
  j.host->PartyMayHaveChanged();
  tasks.FastForwardBy(base::Milliseconds(500));  // its answer is heard: the pass is not the party's, and is abandoned
  Check(j.Is("x", "X3"), "the task wrote the theme");
  Check(j.Memory().base.count("x") && j.Memory().base.at("x").hash == sync::ThemeHash(sync::Crypto(h1.provider.table()), Content("X3")), "and the notes record it, though the pass was abandoned");
  // Meanwhile another computer edits it again.
  a.Save("x", "X4");
  a.host->Look();
  Pump(tasks, j, base::Seconds(12));
  Check(h1.Live("x", "X4"), "a newer version in the Hub");
  j.account = "acct-a";
  j.Repoint(&h1);
  j.host->PartyMayHaveChanged();
  Pump(tasks, j, base::Seconds(100));
  Check(h1.Live("x", "X4") && j.Is("x", "X4"), "A returns: the newer version arrives and is not overwritten with the older one");
}

// The Hub becomes unavailable while a pass waits for its records, and is back before the answer: the look that saw it must disarm, though it returned at once because a pass
// was busy. What was removed meanwhile is not deleted.
void UnavailableDuringAPass(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1;
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("p", "P");
  j.Save("q", "Q");
  j.Start();
  Settle(tasks);
  Check(h1.Live("p", "P") && j.Synced("p"), "synced");
  j.hold_records = true;
  j.host->Look();
  tasks.FastForwardBy(base::Milliseconds(500));
  Check(j.held_answers.size() == 1 && j.host->busy(), "a pass waits for its records");
  j.place.available = false;
  j.host->Look();  // returns at once: a pass is busy
  j.Remove("p");
  j.place.available = true;
  j.hold_records = false;
  j.Answer();
  tasks.FastForwardBy(base::Seconds(1));
  Settle(tasks);
  Check(j.Is("p", "P") && h1.Live("p", "P") && !h1.Deleted("p"), "unavailable and back during a pass: the removed theme comes back, nothing is deleted");
  j.Remove("p");
  Settle(tasks);
  Check(h1.Deleted("p"), "and then a deletion travels");
}

// The vault acknowledged a command and the pass is abandoned before the next one: what was acknowledged is saved, so that a newer version made elsewhere is taken, not
// overwritten with the acknowledged one.
void AcknowledgedCommandsAreRecorded(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Pair pair(root);
  Computer& a = pair.a;
  a.Save("x", "X1");
  a.Save("y", "Y1");
  Settle(tasks);
  Check(pair.hub.Live("x", "X1") && pair.hub.Live("y", "Y1") && pair.b.Is("x", "X1"), "in step");
  a.hold_commands = true;
  a.Save("x", "X2");
  a.Save("y", "Y2");
  tasks.FastForwardBy(base::Seconds(45));
  Check(a.held_answers.size() == 1 && a.host->busy(), "the pass waits for the answer to its first command");
  a.Switch(false);
  a.hold_commands = false;
  a.Answer();
  tasks.FastForwardBy(base::Milliseconds(500));
  const sync::Crypto crypto(pair.hub.provider.table());
  Check(pair.hub.Live("x", "X2") && !pair.hub.Live("y", "Y2"), "the first command was taken, the pass stopped before the second");
  Check(a.Memory().base.count("x") && a.Memory().base.at("x").hash == sync::ThemeHash(crypto, Content("X2")), "and the notes record what was acknowledged");
  // Another computer edits it again while this one is off.
  pair.b.Save("x", "X3");
  Settle(tasks);
  Check(pair.hub.Live("x", "X3"), "a newer version in the Hub");
  a.Switch(true);
  Settle(tasks);
  Check(pair.hub.Live("x", "X3") && a.Is("x", "X3") && a.Kept("x", "X2"), "on again: the newer version is taken, and the older one is kept in the backups");
}

// An initial download that is abandoned right after it was recorded still has its marker: the next pass does not forget what is remembered.
void MarkerWithTheRecordedWrites(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h2;
  Computer a(&h1, root.AppendASCII("a"));
  a.account = "acct-a";
  a.place.on = true;
  a.Save("x", "X1");
  a.Start();
  Settle(tasks);
  Check(h1.Live("x", "X1"), "the Hub has a theme");
  Computer j(&h1, root.AppendASCII("j"));
  j.manual = base::MakeRefCounted<base::TestSimpleTaskRunner>();
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.link.kind = sync::ConfigOwnerRead::Kind::kPresent;  // the link is there: the first file task is the plan's
  j.link.owner = sync::ConfigOwner{"acct-a", h1.Vault()};
  j.Start();
  for (int i = 0; i < 100 && !j.manual->HasPendingTask(); ++i) tasks.FastForwardBy(base::Milliseconds(50));
  Check(j.manual->HasPendingTask() && !j.Has("x") && !j.Marker(), "the first pass is waiting for its file task, in an empty folder");
  j.manual->RunPendingTasks();
  j.account = "acct-b";
  j.Repoint(&h2);
  j.host->PartyMayHaveChanged();
  tasks.FastForwardBy(base::Milliseconds(500));  // its answer is heard: the pass is abandoned
  Check(j.Is("x", "X1") && j.Memory().base.count("x"), "the task downloaded the theme and recorded it");
  Check(j.Marker().has_value(), "and wrote the marker that goes with the notes");
  a.Save("x", "X2");
  a.host->Look();
  Pump(tasks, j, base::Seconds(12));
  Check(h1.Live("x", "X2"), "a newer version in the Hub");
  j.account = "acct-a";
  j.Repoint(&h1);
  j.host->PartyMayHaveChanged();
  Pump(tasks, j, base::Seconds(100));
  Check(j.Is("x", "X2") && j.Synced("x") && h1.Live("x", "X2"), "A returns: the newer version arrives normally");
}

// A pass given up for time: its SaveOnFiles, when it runs at last, saves what the vault acknowledged. The base it saves is not the one the disk had when the pass began, so the
// marker is renewed first (SaveMemory): a copy of the folder from before it must not read as current beside the new base.
void TimedOutSaveRenewsTheMarkerForTheBase(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h2;
  Computer j(&h1, root.AppendASCII("j"));
  j.manual = base::MakeRefCounted<base::TestSimpleTaskRunner>();
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("y", "Y1");
  j.Start();
  Pump(tasks, j, base::Seconds(100));
  Check(h1.Live("y", "Y1") && j.Marker().has_value(), "in step");
  const sync::ThemeMarker before = *j.Marker();
  j.Save("y", "Y2");
  for (int i = 0; i < 4000 && !h1.Live("y", "Y2"); ++i) {
    tasks.FastForwardBy(base::Milliseconds(50));
    if (!h1.Live("y", "Y2")) j.manual->RunPendingTasks();
  }
  Check(h1.Live("y", "Y2"), "the command was taken");
  tasks.FastForwardBy(base::Milliseconds(100));  // its answer is heard: the pass saves
  Check(j.manual->HasPendingTask() && j.host->busy(), "the pass waits for its last file task");
  tasks.FastForwardBy(crescent::ThemeSyncHost::kPassTimeout + base::Seconds(5));
  j.host->Look();  // given up: its flag is set
  j.account = "acct-b";
  j.Repoint(&h2);
  j.host->PartyMayHaveChanged();
  j.manual->RunPendingTasks();
  const std::optional<sync::ThemeMarker> renewed = j.Marker();
  Check(renewed && renewed->folder == before.folder && renewed->generation > before.generation, "the marker was renewed for the base the task that was given up saves");
  const sync::Crypto crypto(h1.provider.table());
  Check(j.Memory().base.count("y") && j.Memory().base.at("y").hash == sync::ThemeHash(crypto, Content("Y2")) && renewed && j.Memory().marker == *renewed,
        "and the acknowledged command is in the notes, with that marker");
}

// The Hub becomes unavailable while a pass waits for its records, and no look sees it: only the answer finds it gone. That breaks the run as a look would, so what is
// removed once the Hub is back is not deleted.
void UnavailableSeenByAnAnswer(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1;
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("p", "P");
  j.Save("q", "Q");
  j.Start();
  Settle(tasks);
  Check(h1.Live("p", "P") && j.Synced("p"), "synced");
  j.hold_records = true;
  j.host->Look();
  tasks.FastForwardBy(base::Milliseconds(500));
  Check(j.held_answers.size() == 1 && j.host->busy(), "a pass waits for its records");
  j.place.available = false;  // no look comes: only the answer sees it
  j.hold_records = false;
  j.Answer();
  tasks.FastForwardBy(base::Milliseconds(100));
  Check(!j.host->busy(), "the answer found the Hub gone, and the pass ended");
  j.place.available = true;
  j.Remove("p");
  Settle(tasks);
  Check(j.Is("p", "P") && h1.Live("p", "P") && !h1.Deleted("p"), "removed once it is back: the theme comes back, nothing is deleted");
  j.Remove("p");
  Settle(tasks);
  Check(h1.Deleted("p"), "and then a deletion travels");
}

// A pass that plans with every theme held is cancelled while its first command is on its way (another party, then the owner's again): when the answer comes, it sends
// nothing more, though the party is the same as when it began. The next pass sends the rest.
void CancelledPassSendsNoMore(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h2;
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("x", "X1");
  j.Save("y", "Y1");
  j.Start();
  Settle(tasks);
  Check(h1.Live("x", "X1") && h1.Live("y", "Y1"), "in step");
  auto flap = [&] {
    j.account = "acct-b";
    j.Repoint(&h2);
    j.host->PartyMayHaveChanged();
    j.account = "acct-a";
    j.Repoint(&h1);
    j.host->PartyMayHaveChanged();
  };
  j.Save("x", "X2");
  j.Save("y", "Y2");
  const int before = j.asked["command"];
  j.host->Look();
  tasks.FastForwardBy(base::Seconds(1));
  Check(j.asked["command"] == before && !j.host->busy(), "a pass sees both edits inside their quiet time and sends nothing yet");
  flap();  // disarmed: the pass that sends them holds every theme
  j.hold_commands = true;
  for (int i = 0; i < 2400 && j.held_answers.empty(); ++i) tasks.FastForwardBy(base::Milliseconds(50));
  Check(j.held_answers.size() == 1 && j.host->busy(), "the held pass waits for the answer to its first command");
  const int sent = j.asked["command"];
  flap();
  j.Answer();
  tasks.FastForwardBy(base::Milliseconds(100));
  Check(j.asked["command"] == sent && j.held_answers.empty(), "the cancelled pass sent nothing more");
  j.hold_commands = false;
  Settle(tasks);
  Check(h1.Live("x", "X2") && h1.Live("y", "Y2"), "the next passes send the rest");
}

// Another account's pairing is open for a moment between two looks, with no pass under way: only the browser's notice says so. That is enough to break the run: a theme
// removed afterwards comes back once.
void GlimpseBetweenLooksDisarms(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h2;
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("p", "P");
  j.Save("q", "Q");
  j.Start();
  Settle(tasks);
  Check(h1.Live("p", "P") && j.Synced("p") && !j.host->busy(), "synced, nothing under way");
  j.account = "acct-b";
  j.Repoint(&h2);
  j.host->PartyMayHaveChanged();
  j.account = "acct-a";
  j.Repoint(&h1);
  j.host->PartyMayHaveChanged();
  Check(!j.host->busy(), "no look came");
  j.Remove("p");
  Settle(tasks);
  Check(j.Is("p", "P") && h1.Live("p", "P") && !h1.Deleted("p"), "another account glimpsed between looks: the removed theme comes back");
  j.Remove("p");
  Settle(tasks);
  Check(h1.Deleted("p"), "and then a deletion travels");
}

#if BUILDFLAG(IS_POSIX)
// A pass that ends with a problem (the themes folder cannot be read) breaks the run, also when the host was armed: once the folder is back, a theme removed meanwhile
// comes back.
void ProblemPassDisarms(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1;
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("p", "P");
  j.Save("q", "Q");
  j.Start();
  Settle(tasks);
  Check(h1.Live("p", "P") && j.Synced("p"), "synced");
  SetMode(j.Themes(), 0);
  j.host->Look();
  tasks.FastForwardBy(base::Seconds(1));
  Check(!j.host->view().problem.empty(), "the themes folder cannot be read: said so");
  SetMode(j.Themes(), 0755);
  j.Remove("p");
  Settle(tasks);
  Check(j.Is("p", "P") && h1.Live("p", "P") && !h1.Deleted("p"), "after a pass with a problem, the removed theme comes back");
  j.Remove("p");
  Settle(tasks);
  Check(h1.Deleted("p"), "and then a deletion travels");
}
#endif

// The first pass after a break in the run (another account glimpsed between looks) has read the folder, with the theme there and in step, when the theme is removed and
// the watcher's look comes. That pass does not arm: the next one holds again, and the theme comes back. (Not after a restart: there every folder is new to the quiet time,
// so the first pass holds it anyway.)
void RemovedDuringTheHeldPass(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h2;
  Computer j(&h1, root.AppendASCII("j"));
  j.manual = base::MakeRefCounted<base::TestSimpleTaskRunner>();
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("p", "P");
  j.Save("q", "Q");
  j.Start();
  Pump(tasks, j, base::Seconds(100));
  Check(h1.Live("p", "P") && j.Synced("p") && !j.host->busy() && !j.manual->HasPendingTask(), "synced, nothing under way");
  j.account = "acct-b";
  j.Repoint(&h2);
  j.host->PartyMayHaveChanged();
  j.account = "acct-a";
  j.Repoint(&h1);
  j.host->PartyMayHaveChanged();  // disarmed: the next pass holds every theme
  j.host->Look();
  for (int i = 0; i < 100 && !j.manual->HasPendingTask(); ++i) tasks.FastForwardBy(base::Milliseconds(50));
  Check(j.manual->HasPendingTask() && j.host->busy(), "the held pass waits for its plan");
  j.manual->RunPendingTasks();  // the plan reads the folder: p is there, in step
  j.Remove("p");
  j.host->Look();  // the watcher's look, while the pass runs
  Pump(tasks, j, base::Seconds(100));
  Check(j.Is("p", "P") && h1.Live("p", "P") && !h1.Deleted("p"), "removed while the held pass ran: it comes back");
}

// The Hub is held while it moves and a look sees it (it returns at once); a theme is removed meanwhile, and the hold ends before the next look. That broke the run: the
// removed theme comes back.
void HeldLookDisarms(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1;
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("p", "P");
  j.Save("q", "Q");
  j.Start();
  Settle(tasks);
  Check(h1.Live("p", "P") && j.Synced("p"), "synced");
  j.place.held = true;
  j.host->Look();
  tasks.FastForwardBy(base::Milliseconds(500));
  Check(!j.host->busy(), "held: the look did nothing");
  j.Remove("p");
  j.place.held = false;
  Settle(tasks);
  Check(j.Is("p", "P") && h1.Live("p", "P") && !h1.Deleted("p"), "held and back: the removed theme comes back, nothing is deleted");
  j.Remove("p");
  Settle(tasks);
  Check(h1.Deleted("p"), "and then a deletion travels");
}

// An armed pass plans a removal here (the theme was deleted elsewhere), and sync is switched off before its file task runs. The switch sets the pass's flag: the task
// removes nothing.
void OffBeforeThePlanRuns(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1;
  Computer a(&h1, root.AppendASCII("a"));
  a.account = "acct-a";
  a.place.on = true;
  a.Save("p", "P");
  a.Save("q", "Q");
  a.Start();
  Computer j(&h1, root.AppendASCII("j"));
  j.manual = base::MakeRefCounted<base::TestSimpleTaskRunner>();
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Start();
  // Just past one of this computer's 30-second looks (from its start), so that none comes in the next 12 seconds.
  Pump(tasks, j, base::Seconds(215));
  Check(j.Is("p", "P") && j.Synced("p") && !j.host->busy() && !j.manual->HasPendingTask(), "in step, and nothing under way");
  a.Remove("p");
  a.host->Look();
  tasks.FastForwardBy(base::Seconds(12));
  Check(h1.Deleted("p"), "deleted elsewhere");
  Check(j.Has("p") && !j.host->busy(), "this computer has not looked yet");
  j.host->Look();
  for (int i = 0; i < 100 && !j.manual->HasPendingTask(); ++i) tasks.FastForwardBy(base::Milliseconds(50));
  Check(j.manual->HasPendingTask() && j.host->busy(), "its plan waits for the file sequence");
  j.Switch(false);
  j.manual->RunPendingTasks();
  Check(j.Has("p"), "switched off before the plan ran: the theme is not removed here");
  Pump(tasks, j, base::Seconds(2));
}

// The vault acknowledged one command, and the pass is then given up for time while the answer to the next never comes. What was acknowledged is in the notes already, so
// a newer version made elsewhere meanwhile is taken, not overwritten with the acknowledged one.
void GivenUpPassKeepsWhatWasAcknowledged(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Pair pair(root);
  Computer& a = pair.a;
  a.Save("x", "X1");
  a.Save("y", "Y1");
  Settle(tasks);
  Check(pair.hub.Live("x", "X1") && pair.hub.Live("y", "Y1") && pair.b.Is("x", "X1"), "in step");
  a.hold_commands = true;
  a.Save("x", "X2");
  a.Save("y", "Y2");
  for (int i = 0; i < 2400 && a.held_answers.empty(); ++i) tasks.FastForwardBy(base::Milliseconds(50));
  Check(a.held_answers.size() == 1, "the first command waits for its answer");
  a.Answer();
  for (int i = 0; i < 100 && a.held_answers.empty(); ++i) tasks.FastForwardBy(base::Milliseconds(50));
  Check(a.held_answers.size() == 1 && a.host->busy(), "the first was acknowledged; the answer to the second never comes");
  const std::string first = pair.hub.Live("x", "X2") ? "x" : "y";
  const std::string second = first == "x" ? "y" : "x";
  // Another computer edits the theme whose command was acknowledged.
  pair.b.Save(first, first == "x" ? "X3" : "Y3");
  pair.b.host->Look();
  tasks.FastForwardBy(base::Seconds(12));
  Check(pair.hub.Live(first, first == "x" ? "X3" : "Y3"), "a newer version in the Hub");
  a.hold_commands = false;
  tasks.FastForwardBy(crescent::ThemeSyncHost::kPassTimeout + base::Seconds(5));  // the pass is given up
  Settle(tasks);
  Check(pair.hub.Live(first, first == "x" ? "X3" : "Y3") && a.Is(first, first == "x" ? "X3" : "Y3") && a.Kept(first, first == "x" ? "X2" : "Y2"),
        "the newer version is taken, and the acknowledged one is kept in the backups");
  Check(pair.hub.Live(second, second == "x" ? "X2" : "Y2"), "the second theme is in step too");
}

// What waits in the replica's queue while the Hub is down is flushed by the pass that sees it (and by no other); a quiet pass makes no flush call.
void QueueIsFlushed(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub hub;
  Computer j(&hub, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("harbor", "Harbor");
  j.Start();
  Settle(tasks);
  Check(hub.Live("harbor", "Harbor") && j.asked["status"] > 1 && j.asked["flush"] == 0, "quiet passes make no flush call");
  j.joined->up = false;
  j.Save("paper", "Paper offline");
  Settle(tasks);
  Check(!hub.Has("paper"), "while the Hub is down the change waits in the queue");
  j.joined->up = true;
  Settle(tasks);
  Check(hub.Live("paper", "Paper offline") && j.asked["flush"] >= 1, "once it answers, the pass that sees the queue flushes it");
  const int flushes = j.asked["flush"];
  Settle(tasks);
  Check(j.asked["flush"] == flushes, "and the next ones do not");
}

#if BUILDFLAG(IS_POSIX)
// The pause cannot save the notes: nothing is deleted when the first account comes back, whatever happens to them.
//   kStays:    the process lives on; the first account is back while the notes still cannot be saved (that pass does not complete), then they can.
//   kRestarts: the process ends in the middle of the pause (the notes on disk still say "on") and starts again with the first account open: a restart disarms.
//   kHeals:    the notes can be saved again while B is still open: a paused pass writes them off by itself, from what the disk has.
enum class Fault { kStays, kRestarts, kHeals };
void HoldAfterAFailedPause(base::test::TaskEnvironment& tasks, const base::FilePath& root, Fault fault) {
  Hub h1, h2;
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("p", "P");
  j.Start();
  Settle(tasks);
  Check(h1.Live("p", "P") && j.Synced("p") && j.Memory().on, "synced");
  const base::FilePath data = j.memory.DirName();
  SetMode(data, 0500);  // the notes can be read but not written
  j.account = "acct-b";
  j.Repoint(&h2);
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kOther, "paused");
  Check(j.Memory().on, "the pause could not save the notes off");
  j.Remove("p");
  Settle(tasks);
  Check(h1.Live("p", "P") && !h1.Deleted("p") && !h2.Has("p"), "nothing is deleted or sent meanwhile");
  if (fault == Fault::kHeals) {
    SetMode(data, 0700);
    tasks.FastForwardBy(base::Seconds(65));  // two polls
    Check(!j.Memory().on, "a later paused pass wrote the notes off, from what the disk had");
    j.host.reset();
    j.account = "acct-a";
    j.Repoint(&h1);
    j.Restart();
    Settle(tasks);
  } else if (fault == Fault::kRestarts) {
    j.host.reset();  // the process ends here, with the notes still on
    SetMode(data, 0700);
    j.account = "acct-a";
    j.Repoint(&h1);
    j.Restart();
    Settle(tasks);
  } else {
    // The first account comes back, but the notes still cannot be saved: that pass does not complete.
    j.account = "acct-a";
    j.Repoint(&h1);
    Settle(tasks);
    Check(j.host->view().link == sync::ConfigLinkState::kSame && h1.Live("p", "P") && !h1.Deleted("p") && !j.Has("p"), "back under A with no way to save: nothing is deleted");
    SetMode(data, 0700);
    Settle(tasks);
  }
  Check(j.Is("p", "P") && h1.Live("p", "P") && !h1.Deleted("p") && j.Asked().empty(), "the removed theme comes back; nothing is deleted and nothing is asked");
}
#endif

// What the pause does with a question that is waiting.
void PauseDropsTheQuestion(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h2;
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("p", "P");
  j.Save("q", "Q");
  j.Start();
  Settle(tasks);
  j.Remove("p");
  j.Remove("q");
  Settle(tasks);
  Check(j.Asked() == (std::vector<std::string>{"p", "q"}), "asked of two");
  j.account = "acct-b";
  j.Repoint(&h2);
  Settle(tasks);
  Check(j.Asked().empty() && j.host->view().standings.empty() && h1.Live("p", "P") && h1.Live("q", "Q"), "paused: the question is dropped, nothing is deleted");
  j.account = "acct-a";
  j.Repoint(&h1);
  Settle(tasks);
  Check(j.Is("p", "P") && j.Is("q", "Q") && h1.Live("p", "P") && h1.Live("q", "Q") && j.Asked().empty(), "and after it the themes are back, not deleted");
}

// The same account on a vault made anew: everything here is added, nothing is deleted.
void NewVaultOfTheSameAccount(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h3;
  Computer a(&h1, root.AppendASCII("a"));
  a.account = "acct-a";
  a.place.on = true;
  a.Save("harbor", "Harbor");
  a.Save("paper", "Paper");
  a.Start();
  Settle(tasks);
  Check(h1.Live("harbor", "Harbor") && a.link.owner.vault == h1.Vault(), "one Hub");
  const int writes = a.link_writes;
  a.Repoint(&h3);
  Settle(tasks);
  Check(h3.Live("harbor", "Harbor") && h3.Live("paper", "Paper") && !h3.Deleted("harbor") && !h3.Deleted("paper"), "a new Hub of the same account: everything here is added to it");
  Check(a.Is("harbor", "Harbor") && a.Is("paper", "Paper"), "nothing is lost here");
  Check(a.link_writes == writes + 1 && a.link.owner.vault == h3.Vault() && a.link.owner.account == "acct-a", "the link names the new vault, once");
  Check(a.host->view().link == sync::ConfigLinkState::kSame && a.Synced("harbor"), "and from then on it is the same");

  // The same vault, another account's Hub there (both accounts known): asked, not guessed.
  a.account = "acct-c";
  a.host->Look();
  a.asked.clear();
  Settle(tasks);
  Check(a.host->view().link == sync::ConfigLinkState::kOther && a.asked["command"] == 0 && a.asked["themeRecords"] == 0, "the same vault, a different account: paused");
  // An account that claims a Hub that had none (the stored account was empty) takes it over.
  Computer n(&h1, root.AppendASCII("n"));
  n.place.on = true;
  n.Save("solo", "Solo");
  n.Start();
  Settle(tasks);
  Check(n.link.kind == sync::ConfigOwnerRead::Kind::kPresent && n.link.owner.account.empty() && h1.Live("solo", "Solo"), "a Hub with no account behind it is known by its vault");
  n.account = "acct-n";
  n.host->Look();
  Settle(tasks);
  Check(n.link.owner.account == "acct-n" && n.link.owner.vault == h1.Vault() && n.host->view().link == sync::ConfigLinkState::kSame, "an account that claims it is recorded");
}

// A computer that already had themes synced, with no link stored yet (the upgrade), and one whose notes name another vault.
void UpgradeAdoption(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h2;
  Computer a(&h1, root.AppendASCII("a"));
  a.account = "acct-a";
  a.place.on = true;
  a.Save("harbor", "Harbor");
  a.Start();
  Settle(tasks);
  Check(h1.Live("harbor", "Harbor"), "synced before");
  a.host.reset();
  a.link = sync::ConfigOwnerRead();  // as before the link existed
  a.link_writes = 0;
  const int sent = h1.commands;
  a.Start();
  Settle(tasks);
  Check(a.link.kind == sync::ConfigOwnerRead::Kind::kPresent && a.link.owner.vault == h1.Vault() && a.link.owner.account == "acct-a" && a.link_writes == 1,
        "a memory of this vault: the party's account becomes the owner");
  Check(h1.commands == sent && a.host->view().link == sync::ConfigLinkState::kSame && a.Synced("harbor"), "and nothing is sent again");

  // The notes name another vault than the one in use, and no link is stored: asked, nothing sent.
  a.host.reset();
  a.link = sync::ConfigOwnerRead();
  a.link_writes = 0;
  a.account = "acct-b";
  a.Repoint(&h2);
  a.asked.clear();
  a.Start();
  Settle(tasks);
  Check(a.link.kind == sync::ConfigOwnerRead::Kind::kPresent && a.link.owner.account.empty() && a.link.owner.vault == h1.Vault(), "a memory of another vault: the owner is that vault, with no account");
  Check(a.host->view().link == sync::ConfigLinkState::kOther && a.asked["themeRecords"] == 0 && a.asked["command"] == 0 && !h2.Has("harbor"), "and the pass is paused");
}

// The write of the link never reached the disk (a crash): after the restart the link is absent, the memory still names the vault it was made for, and another account's vault
// is another party. Nothing is sent to it.
void LinkLostWithTheDisk(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h2;
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("harbor", "Harbor");
  j.Start();
  Settle(tasks);
  Check(j.link.kind == sync::ConfigOwnerRead::Kind::kPresent && j.link_writes == 1 && h1.Live("harbor", "Harbor"), "the first pass wrote the link and sent");
  j.host.reset();
  j.link = sync::ConfigOwnerRead();  // the write never arrived on disk
  Check(j.Memory().vault == h1.Vault(), "the memory kept the vault");
  j.account = "acct-b";
  j.Repoint(&h2);
  j.asked.clear();
  j.link_writes = 0;
  j.Start();
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kOther, "another account's vault is another party");
  Check(j.asked["themeRecords"] == 0 && j.asked["command"] == 0 && !h2.Has("harbor"), "and nothing is sent to it");
  Check(j.link.kind == sync::ConfigOwnerRead::Kind::kPresent && j.link.owner.vault == h1.Vault() && j.link.owner.account.empty(), "the owner is the vault the memory names");
}

// A memory that does not parse in every field is unreadable as a whole: the vault it names is not evidence.
void MemoryFieldsMustAllParse(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h2;
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("harbor", "Harbor");
  j.Start();
  Settle(tasks);
  Check(h1.Live("harbor", "Harbor") && j.Memory().vault == h1.Vault(), "synced, and the memory names A's vault");
  j.host.reset();
  std::string notes = Notes(j);
  const std::string whole = "\"taking\":{}";
  const size_t at = notes.find(whole);
  CHECK(at != std::string::npos);
  notes.replace(at, whole.size(), "\"taking\":5");
  CHECK(base::WriteFile(j.memory, notes));
  j.link = sync::ConfigOwnerRead();
  j.link_writes = 0;
  j.account = "acct-b";
  j.Repoint(&h2);
  j.asked.clear();
  j.Start();
  Settle(tasks);
  Check(j.link.kind == sync::ConfigOwnerRead::Kind::kAbsent && j.link_writes == 0, "nothing is adopted over a memory that does not parse");
  Check(j.asked["themeRecords"] == 0 && j.asked["command"] == 0 && !h2.Has("harbor"), "and B's vault gets nothing");
  Check(HasProblem(j, "can't read its sync notes") && Notes(j) == notes, "it is said, and the notes are left as they are");
}

// Faults: the notes cannot be read, the link cannot be stored, the link cannot be read.
void LinkFaults(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub hub;
  {
    // The memory read fails at adoption: nothing is adopted and nothing is sent, and what is there is not replaced.
    Computer a(&hub, root.AppendASCII("memory"));
    a.account = "acct-a";
    a.place.on = true;
    a.Save("x", "X");
    CHECK(base::CreateDirectory(a.memory));  // where the notes should be: not a file, so not readable as one
    const std::string before = Snapshot(a.config);
    a.Start();
    Settle(tasks);
    Check(a.link.kind == sync::ConfigOwnerRead::Kind::kAbsent && a.link_writes == 0, "unreadable notes: nothing adopted");
    Check(a.asked["themeRecords"] == 0 && a.asked["command"] == 0 && !hub.Has("x") && Snapshot(a.config) == before && !a.Marker(), "nothing is asked, sent or written");
    Check(base::DirectoryExists(a.memory) && HasProblem(a, "can't read its sync notes"), "the notes are left as they are, and it is said");
    CHECK(base::DeletePathRecursively(a.memory));
    a.host->Look();
    Settle(tasks);
    Check(a.link.kind == sync::ConfigOwnerRead::Kind::kPresent && hub.Live("x", "X"), "readable again: it goes on");
  }
  {
    // The link cannot be stored: no pass runs as though it were.
    Computer b(&hub, root.AppendASCII("write"));
    b.account = "acct-a";
    b.place.on = true;
    b.link_write_fails = true;
    b.Save("y", "Y");
    b.Start();
    Settle(tasks);
    Check(b.link.kind == sync::ConfigOwnerRead::Kind::kAbsent && b.link_writes == 0, "the link did not take");
    Check(b.asked["themeRecords"] == 0 && b.asked["command"] == 0 && !hub.Has("y") && !b.Marker() && !base::PathExists(b.memory), "no pass runs: nothing asked, sent or written");
    Check(HasProblem(b, "can't save which account"), "and it is said");
    b.link_write_fails = false;
    b.host->Look();
    Settle(tasks);
    Check(b.link.kind == sync::ConfigOwnerRead::Kind::kPresent && hub.Live("y", "Y"), "it takes later, and the pass runs");
    // A refresh that does not take (an account that claims a Hub that had none) stops the pass as well.
    b.link.owner.account.clear();
    b.link_write_fails = true;
    b.account = "acct-z";
    b.Save("y", "Y 2");
    b.host->Look();
    b.asked.clear();
    Settle(tasks);
    Check(b.link.owner.account.empty() && b.asked["command"] == 0 && b.asked["themeRecords"] == 0 && !hub.Live("y", "Y 2"), "a refresh that does not take sends nothing");
  }
  {
    // A link that cannot be read pauses, whatever it is, and is never written over.
    Computer c(&hub, root.AppendASCII("unreadable"));
    c.account = "acct-a";
    c.place.on = true;
    c.link.kind = sync::ConfigOwnerRead::Kind::kUnreadable;
    c.link.newer = true;
    c.Save("z", "Z");
    c.Start();
    Settle(tasks);
    Check(c.host->view().link == sync::ConfigLinkState::kUnknown && c.host->view().link_newer && c.link_writes == 0, "an unreadable link: paused, not replaced");
    Check(c.asked["themeRecords"] == 0 && c.asked["command"] == 0 && !hub.Has("z") && !c.Marker(), "nothing is asked, sent or written");
  }
#if BUILDFLAG(IS_POSIX)
  if (geteuid() != 0) {
    // A pause does not write over notes it could not read.
    Hub other;
    Computer d(&hub, root.AppendASCII("pause-unreadable"));
    d.account = "acct-a";
    d.place.on = true;
    d.Save("w", "W");
    d.Start();
    Settle(tasks);
    Check(hub.Live("w", "W"), "in step");
    d.host.reset();
    std::string notes;
    CHECK(base::ReadFileToString(d.memory, &notes));
    SetMode(d.memory, 0);
    d.account = "acct-b";
    d.Repoint(&other);
    d.Start();
    Settle(tasks);
    SetMode(d.memory, 0600);
    std::string after;
    CHECK(base::ReadFileToString(d.memory, &after));
    Check(d.host->view().link == sync::ConfigLinkState::kOther && after == notes, "a pause leaves notes it could not read as they are");
  }
#endif
}

#if BUILDFLAG(IS_POSIX)
// A file the file system cannot answer about is never read as "not there" (docs/plans/v0.2/sync-phase-1.md PR 3, rules 1, 3 and 6). The file layer's fault hook
// (fs::ScopedFaults, native/core/fs) makes one call of one path fail with an errno while the passes run. Whatever fails, nothing is sent, the notes, the marker and every
// theme folder are as they were, and when the call works again sync goes on with nothing forgotten.
enum class Fails {
  kMarker,        // themes/.sync-marker: it read as "no marker", which forgot every remembered theme
  kNotes,         // the notes (the memory file)
  kBackups,       // a listing of theme-backups/<id>
  kThemesFolder,  // a look at themes/ itself: it read as "no themes folder"
  kThemeEntry,    // a look at one theme's folder: it read as a folder that was removed
};

// A call of the file layer made to fail: the `first`-th call of `op` on `path` (or on a path that ends with `path`, when `ends_with`) and every one after it fail with `code`.
// `calls` counts the calls that reached it, `fired` those that failed: a test that expects a fault to be met says so with `fired`, and one that expects a read to be made
// once says so with `calls`.
struct FaultOn {
  std::string op;
  std::string path;
  int code = EIO;
  int first = 1;  // the call that fails first; every later call fails too, unless `once`
  bool ends_with = false;
  bool once = false;  // only the call `first` fails
  int calls = 0;
  int fired = 0;
  int operator()(const std::string& what, const std::string& at) {
    if (what != op) return 0;
    if (ends_with ? !(at.size() >= path.size() && at.compare(at.size() - path.size(), path.size(), path) == 0) : at != path) return 0;
    if (++calls < first) return 0;
    if (once && calls > first) return 0;
    ++fired;
    return code;
  }
};

std::map<std::string, std::string> BaseHashes(const Computer& c) {
  std::map<std::string, std::string> hashes;
  for (const auto& [id, entry] : c.Memory().base) hashes[id] = entry.hash;
  return hashes;
}

void FileAnswers(base::test::TaskEnvironment& tasks, const base::FilePath& root, Fails fails, int code) {
  const std::string label = "file answers " + std::to_string(static_cast<int>(fails)) + "/" + std::to_string(code) + ": ";
  Hub hub;
  Computer a(&hub, root.AppendASCII("a"));  // the Hub's computer, where the file fails
  Computer b(&hub, root.AppendASCII("b"));  // a joined one
  b.Join();
  a.account = "acct-a";
  b.account = "acct-a";
  a.place.on = true;
  b.place.on = true;
  a.Save("harbor", "Harbor 1");
  a.Save("paper", "Paper 1");
  a.Start();
  b.Start();
  Settle(tasks);
  Settle(tasks);
  Check(hub.Live("harbor", "Harbor 1") && hub.Live("paper", "Paper 1") && b.Is("harbor", "Harbor 1") && b.Is("paper", "Paper 1"), label + "in step");
  const std::optional<sync::ThemeMarker> marker_before = a.Marker();
  CHECK(marker_before.has_value());

  // What fails: the file system call and the errno. EACCES stops the open (or the look); anything else (EIO) comes part-way, on a read of the file or of the folder.
  std::string op, path;
  const bool stops = code == EACCES;
  switch (fails) {
    case Fails::kMarker:
      path = a.Themes().AppendASCII(sync::kThemeMarkerName).value();
      op = stops ? "open" : "read";
      break;
    case Fails::kNotes:
      path = a.memory.value();
      op = stops ? "open" : "read";
      break;
    case Fails::kBackups:
      path = a.BackupFolder("harbor").value();
      op = stops ? "opendir" : "readdir";
      break;
    case Fails::kThemesFolder:
      path = a.Themes().value();
      op = "lstat";
      break;
    case Fails::kThemeEntry:
      path = a.Folder("paper").value();
      op = "stat";
      break;
  }

  // Something that would be sent (an edit here), or taken (an edit made on the other computer, which needs a copy kept in theme-backups/harbor).
  const bool takes = fails == Fails::kBackups;
  // Copies are there already, so that a listing of them can fail part-way (after the first name), not only at its start.
  std::vector<std::string> copies_before;
  if (fails == Fails::kBackups) {
    for (const char* name : {"20260101-000000-000", "20260102-000000-000"}) {
      CHECK(base::CreateDirectory(a.BackupFolder("harbor").AppendASCII(name)));
      CHECK(base::WriteFile(a.BackupFolder("harbor").AppendASCII(name).AppendASCII("crescent.toml"), Toml("Harbor 0")));
    }
    copies_before = a.BackupNames("harbor");
    CHECK(copies_before.size() == 2);
  }
  if (takes) {
    b.Save("harbor", "Harbor 2");
  } else {
    a.Save("harbor", "Harbor 2");
  }
  const std::string themes_before = Snapshot(a.Themes());
  const std::string notes_before = Notes(a);
  const std::map<std::string, std::string> hashes_before = BaseHashes(a);
  const int sent_before = hub.commands;
  const int a_sent_before = a.asked["command"];
  CHECK(!notes_before.empty() && hashes_before.size() == 2);
  // The call that fails: the one that reads the file or lists the folder. A listing fails when it is opened (EACCES), or (EIO) on the call that follows every entry the folder
  // has: its readdir returns `.` and `..` as well as the copies, in whatever order, so the call after all of them has seen every real name there is (the hook runs before
  // each readdir, the dots included, which is why "the second call" saw none).
  const int listing_fails_at = static_cast<int>(copies_before.size()) + 3;
  FaultOn fault{op, path, code, fails == Fails::kBackups && !stops ? listing_fails_at : 1};
  // Where the fault fired FIRST, counted in the listing it fired in (a listing starts at the opendir of the folder): the calls the fault counts run on across the passes of a
  // Settle, so a count of them says nothing of one listing (a listing that stops early, retried, reaches the same total).
  int in_listing = 0;
  int first_failure_at = 0;
  {
    const crescent::fs::FaultHook hook = [&](const std::string& what, const std::string& at) {
      if (fails == Fails::kBackups && at == path) {
        if (what == "opendir") in_listing = 0;
        if (what == "readdir") ++in_listing;
      }
      const int answer = fault(what, at);
      if (answer != 0 && what == "readdir" && first_failure_at == 0) first_failure_at = in_listing;
      return answer;
    };
    const crescent::fs::ScopedFaults faults(&hook);
    if (fails == Fails::kNotes) {
      // The notes are read once and kept: a pass reads them again only after a restart (or after a pass was given up). Read under the fault, the first pass of a started host.
      a.Restart();
    } else {
      a.host->Look();
    }
    b.host->Look();
    Settle(tasks);
  }
  Check(fault.fired > 0, label + "the fault was met: the file was asked about while it failed");
  if (fails == Fails::kBackups && !stops) {
    Check(first_failure_at == listing_fails_at, label + "the listing failed after every name in it was read (the first failure was its call " + std::to_string(first_failure_at) + ")");
  }
  Check(a.asked["command"] == a_sent_before, label + "nothing is sent from the computer that cannot tell");
  Check(a.Marker() == marker_before && Snapshot(a.Themes()) == themes_before, label + "the marker and every theme folder are as they were");
  Check(a.Has("paper") && a.Is("paper", "Paper 1") && a.BackupNames("harbor") == copies_before && a.BackupNames("paper").empty(), label + "nothing is removed, replaced or copied");
  if (takes) {
    Check(hub.Live("harbor", "Harbor 2") && a.Is("harbor", "Harbor 1"), label + "the other computer's edit waits, untaken");
  } else {
    Check(hub.commands == sent_before && hub.Live("harbor", "Harbor 1") && hub.Live("paper", "Paper 1") && b.Is("paper", "Paper 1"), label + "and neither vault nor the other computer changed");
  }
  if (fails == Fails::kMarker || fails == Fails::kNotes || fails == Fails::kBackups) {
    Check(Notes(a) == notes_before, label + "the notes are the same bytes");
  } else {
    // The first pass that could not tell ended the run, so the passes after it hold every remembered theme (a mark in the notes that only forbids deleting): what is
    // remembered of each theme is the same.
    Check(BaseHashes(a) == hashes_before, label + "what is remembered of each theme is the same");
  }
  if (fails == Fails::kNotes) {
    Check(HasProblem(a, "can't read its sync notes"), label + "it says the notes cannot be read");
  } else if (fails != Fails::kBackups) {
    Check(HasProblem(a, "the themes folder is a link, or can't be read"), label + "it says the themes folder cannot be read");
  }

  // The call works again: sync goes on, and nothing was forgotten (the folder keeps its marker; the theme that could not be looked at is still there and still synced).
  a.host->Look();
  Settle(tasks);
  Settle(tasks);
  Check(hub.Live("harbor", "Harbor 2") && a.Is("harbor", "Harbor 2") && b.Is("harbor", "Harbor 2"), label + "it goes on with the edit");
  Check(a.Marker().has_value() && a.Marker()->folder == marker_before->folder, label + "the folder is still the one the notes were made with");
  Check(hub.Live("paper", "Paper 1") && a.Has("paper") && b.Has("paper") && !hub.Deleted("paper"), label + "no theme was deleted");
  Check(Notes(a).find("\"paper\"") != std::string::npos, label + "and the notes still remember it");
}

// ---- What the review of the file answers found (docs/plans/v0.2/sync-phase-1.md PR 3, "the second review") ----

// A hook for `fault` (alone or with another), for a ScopedFaults.
crescent::fs::FaultHook HookOf(FaultOn* fault, FaultOn* other = nullptr) {
  return [fault, other](const std::string& what, const std::string& at) {
    if (const int code = (*fault)(what, at)) return code;
    return other ? (*other)(what, at) : 0;
  };
}

// A take reads the theme once: that read is the version compared with the plan's, the copy kept and what is put back. (A second read could fail where the first did not, and a
// copy of what it did not see replaced the original with less: a put-back then removed a file whose content was recorded as absent.) A theme that cannot be read whole is
// not taken, and nothing is copied.
void TakeNeedsTheWholeTheme(const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Hub hub;
  Computer a(&hub, root);
  const base::FilePath colors = a.Folder("x").AppendASCII("colors.toml");
  const base::FilePath toml = a.Folder("x").AppendASCII("crescent.toml");
  const base::FilePath waiting = a.Folder("x").AppendASCII("crescent.toml.sync-new");
  auto start = [&] {
    a.Save("x", "Start");
    CHECK(base::WriteFile(colors, "old colors"));
  };
  sync::ThemeContent now = Content("Start");
  now.colors = "old colors";
  const std::string expected = sync::ThemeHash(crypto, now);
  sync::ThemeContent next = Content("Next");
  next.colors = "new colors";
  auto take = [&](base::FunctionRef<bool(const std::string&)> record) { return crescent::TakeTheme(a.config, crypto, "x", expected, next, base::Time::Now(), record); };
  std::string text;

  // The theme cannot be read at all: nothing is copied or replaced.
  start();
  {
    FaultOn fault{"read", toml.value(), EIO};
    const crescent::fs::FaultHook hook = HookOf(&fault);
    const crescent::fs::ScopedFaults faults(&hook);
    const std::string before = Snapshot(a.config);
    Check(take(&Recorded) == ThemeWrite::kChanged && fault.fired > 0, "take: a theme that cannot be read is not taken");
    Check(Snapshot(a.config) == before && a.BackupNames("x").empty(), "take: nothing was copied, written or replaced");
  }

  // Read once, and whole: the copy has every file, though every later read of the theme's file would fail. (A read of a file is its open, then reads of it that end at the
  // end of the file, so it is the opens that are counted: the second open of the toml fails, and every one after it.)
  {
    FaultOn fault{"open", toml.value(), EIO, 2};
    const crescent::fs::FaultHook hook = HookOf(&fault);
    const crescent::fs::ScopedFaults faults(&hook);
    Check(take(&Recorded) == ThemeWrite::kDone && fault.calls == 1 && fault.fired == 0, "take: the theme is read once (" + std::to_string(fault.calls) + " opens of its toml)");
  }
  Check(a.Is("x", "Next") && a.Kept("x", "Start") && base::ReadFileToString(colors, &text) && text == "new colors", "take: the copy kept is the whole theme that was replaced");
  const std::vector<std::string> copies = a.BackupNames("x");
  Check(!copies.empty() && base::ReadFileToString(a.BackupFolder("x").AppendASCII(copies.back()).AppendASCII("colors.toml"), &text) && text == "old colors", "take: with its colors");

  // A take that fails half way, while the theme's file cannot be read again: what was there is put back, whole. (The new file of the toml is taken away after the copy was
  // made, so that its replacement fails whatever the file layer does.)
  start();
  {
    FaultOn fault{"open", toml.value(), EIO, 2};
    const crescent::fs::FaultHook hook = HookOf(&fault);
    const crescent::fs::ScopedFaults faults(&hook);
    bool recorded = false;
    Check(take([&](const std::string&) {
            recorded = true;
            return base::DeleteFile(waiting);
          }) == ThemeWrite::kFailed,
          "take: a take that fails half way");
    Check(recorded && fault.fired > 0, "take: it got as far as the record, and the toml could not be read again after that (" + std::to_string(fault.calls) + " opens)");
  }
  Check(a.Is("x", "Start") && base::ReadFileToString(colors, &text) && text == "old colors" && !base::PathExists(waiting), "take: the theme is back as it was, the toml included");
  Check(a.BackupNames("x") == copies, "take: and the copies are as they were");
}

// A move is a rename and nothing else: where rename fails (another file system), nothing is copied and nothing is lost, and the write has failed.
void MovesAreRenames(const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Hub hub;
  Computer a(&hub, root);
  a.Save("y", "Y");
  CHECK(base::WriteFile(a.Folder("y").AppendASCII("notes"), "mine"));
  const std::string folder_before = Snapshot(a.Folder("y"));
  {
    FaultOn fault{"rename", a.Folder("y").value(), EXDEV};
    const crescent::fs::FaultHook hook = HookOf(&fault);
    const crescent::fs::ScopedFaults faults(&hook);
    Check(crescent::RemoveTheme(a.config, crypto, "y", sync::ThemeHash(crypto, Content("Y")), base::Time::Now()) == ThemeWrite::kFailed && fault.fired == 1,
          "remove: a folder that cannot be renamed is not removed");
  }
  Check(Snapshot(a.Folder("y")) == folder_before && a.BackupNames("y").empty(), "remove: it is whole where it was, and nothing was copied");
  Check(crescent::RemoveTheme(a.config, crypto, "y", sync::ThemeHash(crypto, Content("Y")), base::Time::Now()) == ThemeWrite::kDone && !a.Has("y") && a.Kept("y", "Y"),
        "remove: and removed once it can be");

  // A download is made in a folder of its own and renamed to the theme's name: where it cannot be, nothing is left.
  const std::string themes_before = Snapshot(a.Themes());
  {
    FaultOn fault{"rename", "", EXDEV, 1, /*ends_with=*/true};
    const crescent::fs::FaultHook hook = HookOf(&fault);
    const crescent::fs::ScopedFaults faults(&hook);
    Check(crescent::DownloadTheme(a.config, "d", Content("D")) == ThemeWrite::kFailed && fault.fired == 1, "download: a folder that cannot be renamed is not made");
  }
  Check(!a.Has("d") && Snapshot(a.Themes()) == themes_before, "download: and nothing is left");
}

// A new file of a take that cannot be looked at for is not "there": it is not "not there" either. The take stays recorded and the theme is held; the old copy is not put
// over what the person made since.
void UnknownLeftoverIsNotRolledBack(const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Hub hub;
  Computer a(&hub, root);
  const std::string backup = "20990101-000000-000";
  CHECK(base::CreateDirectory(a.BackupFolder("x").AppendASCII(backup)));
  CHECK(base::WriteFile(a.BackupFolder("x").AppendASCII(backup).AppendASCII("crescent.toml"), Toml("Old")));
  a.Save("x", "Edited");  // the person's own edit, made after the take was finished: neither version of the take
  const sync::ThemeTaking taking{sync::ThemeHash(crypto, Content("Old")), sync::ThemeHash(crypto, Content("New")), backup};
  const std::string before = Snapshot(a.config);
  {
    FaultOn fault{"lstat", a.Folder("x").AppendASCII("crescent.toml.sync-new").value(), EACCES};
    const crescent::fs::FaultHook hook = HookOf(&fault);
    const crescent::fs::ScopedFaults faults(&hook);
    Check(!crescent::FinishInterruptedTake(a.config, crypto, "x", taking, base::Time::Now()) && fault.fired > 0, "finish: a take is not finished or undone on a look that failed");
  }
  Check(Snapshot(a.config) == before && a.Is("x", "Edited"), "finish: the edit is still there, and nothing was copied");
  Check(crescent::FinishInterruptedTake(a.config, crypto, "x", taking, base::Time::Now()) && a.Is("x", "Edited"), "finish: and once it can be told, the take is over and the edit stays");
  Check(Snapshot(a.config) == before, "finish: with nothing changed");
}

// Two copies of a theme that are the same are one: the older goes. Where a file cannot be read to its end they are not known to be the same, and both stay.
void SameCopiesNeedEveryByte(const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Hub hub;
  Computer a(&hub, root);
  auto remove_as_it_was = [&](base::Time at) {
    a.Save("y", "Y");
    CHECK(base::WriteFile(a.Folder("y").AppendASCII("notes"), std::string(20000, 'm')));
    return crescent::RemoveTheme(a.config, crypto, "y", sync::ThemeHash(crypto, Content("Y")), at);
  };
  Check(remove_as_it_was(base::Time::Now()) == ThemeWrite::kDone && a.BackupNames("y").size() == 1, "same: a first copy");
  {
    FaultOn fault{"read", "/notes", EIO, 1, /*ends_with=*/true};
    const crescent::fs::FaultHook hook = HookOf(&fault);
    const crescent::fs::ScopedFaults faults(&hook);
    Check(remove_as_it_was(base::Time::Now() + base::Seconds(1)) == ThemeWrite::kDone && fault.fired > 0, "same: a second, as it was, while a file cannot be read");
  }
  const std::vector<std::string> two = a.BackupNames("y");
  Check(two.size() == 2, "same: both copies stay, as the first is not known to be the same");
  const std::vector<std::string> then = (remove_as_it_was(base::Time::Now() + base::Seconds(2)) == ThemeWrite::kDone) ? a.BackupNames("y") : std::vector<std::string>();
  Check(then.size() == 2 && then[0] == two[0] && then[1] != two[1], "same: and with every byte read, the older of two that are the same goes");
}

// A themes folder with more entries than are looked at is no list of the themes: nothing is planned from it.
void CutShortListIsUnusable(const base::FilePath& root) {
  Hub hub;
  Computer a(&hub, root);
  a.Save("harbor", "Harbor");
  for (size_t i = 0; i < crescent::config::kMaxThemeFolderEntries + 100; ++i) CHECK(base::WriteFile(a.Themes().AppendASCII("note-" + std::to_string(i)), "x"));
  const crescent::ThemeSnapshot cut = crescent::ReadThemeSnapshot(a.config, crescent::ShippedThemeFiles(), {"harbor"});
  Check(cut.themes == sync::ThemesDir::kUnusable && cut.folders.empty(), "snapshot: a themes folder that is cut short has no snapshot");
  for (size_t i = 0; i < 200; ++i) CHECK(base::DeleteFile(a.Themes().AppendASCII("note-" + std::to_string(i))));
  const crescent::ThemeSnapshot whole = crescent::ReadThemeSnapshot(a.config, crescent::ShippedThemeFiles(), {"harbor"});
  Check(whole.themes == sync::ThemesDir::kReady && whole.folders.count("harbor") == 1, "snapshot: and one that is not is read");
}

// One remembered theme cannot be looked at, and another was removed: the removal is not sent (the count that decides whether to ask is not known), and once both can be looked
// at, both being gone, the person is asked.
void UnlookedThemeHoldsRemovalsBack(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Pair pair(root);
  Computer& a = pair.a;
  a.Save("harbor", "Harbor 1");
  a.Save("paper", "Paper 1");
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 1") && pair.hub.Live("paper", "Paper 1") && pair.b.Is("paper", "Paper 1"), "unlooked: in step");
  a.Remove("harbor");
  a.Remove("paper");
  const int sent = a.asked["command"];
  FaultOn fault{"lstat", a.Folder("paper").value(), EACCES};
  {
    const crescent::fs::FaultHook hook = HookOf(&fault);
    const crescent::fs::ScopedFaults faults(&hook);
    a.host->Look();
    Settle(tasks);
  }
  Check(fault.fired > 0, "unlooked: the look at one of them failed");
  Check(a.asked["command"] == sent && !pair.hub.Deleted("harbor") && !pair.hub.Deleted("paper") && pair.b.Has("harbor") && pair.b.Has("paper"), "unlooked: no deletion is sent");
  a.host->Look();
  Settle(tasks);
  Settle(tasks);
  const std::vector<std::string> both = {"harbor", "paper"};
  Check(a.Asked() == both && !pair.hub.Deleted("harbor") && !pair.hub.Deleted("paper"), "unlooked: both gone and seen: the person is asked, and nothing is deleted");
}

// The marker is asked for again when the takes are finished; where that fails, the pass ends there with the problem: nothing is swept, planned, sent or forgotten.
void MarkerFailingWhileFinishingEndsThePass(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Pair pair(root);
  Computer& a = pair.a;
  a.Save("harbor", "Harbor 1");
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 1") && a.Marker().has_value(), "marker: in step");
  // A folder a download was being made in, which a pass sweeps once it is old.
  const base::FilePath leftover = a.Themes().AppendASCII(".sync-Ab12cD");
  CHECK(base::CreateDirectory(leftover));
  CHECK(base::WriteFile(leftover.AppendASCII("crescent.toml"), "x"));
  const base::Time old = base::Time::Now() - base::Days(2);
  CHECK(base::TouchFile(leftover, old, old));
  a.Save("harbor", "Harbor 2");
  const int sent = a.asked["command"];
  // The second time the pass opens the marker fails, and so does every open after it (so no later pass of the Settle finds it readable and hides what the first one did): the
  // first read (of PlanOnFiles) is whole, the one of FinishTakes fails. A read of a file is an open and then reads that end at the end of the file, so it is the opens that are
  // counted, not the reads.
  FaultOn fault{"open", a.Themes().AppendASCII(sync::kThemeMarkerName).value(), EIO, 2};
  const std::string notes_before = Notes(a);
  {
    const crescent::fs::FaultHook hook = HookOf(&fault);
    const crescent::fs::ScopedFaults faults(&hook);
    a.host->Look();
    Settle(tasks);
  }
  Check(fault.calls >= 2 && fault.fired >= 1, "marker: the pass got past its first read, and the second one failed (" + std::to_string(fault.calls) + " opens)");
  Check(Notes(a) == notes_before, "marker: and the notes are the same bytes");
  Check(base::DirectoryExists(leftover), "marker: nothing was swept");
  Check(a.asked["command"] == sent && pair.hub.Live("harbor", "Harbor 1") && HasProblem(a, "the themes folder is a link, or can't be read"), "marker: nothing was sent, and the problem is said");
  a.host->Look();
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 2") && !base::DirectoryExists(leftover), "marker: and once it can be read the pass goes on, and sweeps");
}

// A pass that could not read the notes holds only the host's older copy of them. It never saves it: not when it is abandoned (the switch went off before its answer was
// heard), whatever the host did before (a pass given up for time makes the host forget that it had read the notes, and keep the copy).
void AbandonedPassNeverSavesNotesItCouldNotRead(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Hub hub;
  Computer a(&hub, root.AppendASCII("a"));
  a.account = "acct-a";
  a.place.on = true;
  a.Save("p", "P");
  a.Start();
  Computer j(&hub, root.AppendASCII("j"));
  j.manual = base::MakeRefCounted<base::TestSimpleTaskRunner>();
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Start();
  Pump(tasks, j, base::Seconds(215));
  Check(j.Is("p", "P") && j.Synced("p") && !j.host->busy() && !j.manual->HasPendingTask(), "abandoned: in step, and nothing under way");
  // A pass waits for the file sequence and is given up for time: the host forgets that it had read the notes, and starts another pass, whose plan waits too.
  j.host->Look();
  tasks.FastForwardBy(base::Seconds(1));
  Check(j.manual->HasPendingTask() && j.host->busy(), "abandoned: a pass waits for its file task");
  tasks.FastForwardBy(crescent::ThemeSyncHost::kPassTimeout + base::Seconds(5));
  j.host->Look();
  for (int i = 0; i < 100 && j.manual->NumPendingTasks() < 2; ++i) tasks.FastForwardBy(base::Milliseconds(50));
  Check(j.manual->NumPendingTasks() >= 2, "abandoned: the new pass waits too");
  // The notes on the disk are newer than the host's copy.
  sync::ThemeMemory newer = j.Memory();
  newer.base["zz"] = sync::ThemeBaseEntry{sync::ThemeHash(crypto, Content("Zed")), false};
  const std::string newer_text = sync::WriteThemeMemory(newer);
  CHECK(base::WriteFile(j.memory, newer_text));
  // The switch goes off before the new pass's answer is heard, and the notes cannot be read.
  j.Switch(false);
  FaultOn fault{"read", j.memory.value(), EIO};
  {
    const crescent::fs::FaultHook hook = HookOf(&fault);
    const crescent::fs::ScopedFaults faults(&hook);
    j.manual->RunPendingTasks();
    Pump(tasks, j, base::Seconds(10));
  }
  Check(fault.fired > 0, "abandoned: the notes were read under the fault");
  Check(Notes(j) == newer_text, "abandoned: the newer notes are not written over with the older copy");
}

// ---- What the second review of the file answers found (docs/plans/v0.2/sync-phase-1.md PR 3, "the third round") ----

// A theme's folder is looked at once, and `held` and `unlooked` are told from that one look: two looks could answer differently, and a theme that is "unlooked" without being
// "held" would be taken, sent or removed.
void ThemeFolderIsLookedAtOnce(const base::FilePath& root) {
  Hub hub;
  Computer a(&hub, root);
  a.Save("paper", "Paper 1");
  const base::FilePath folder = a.Folder("paper");
  const std::set<std::string> known = {"paper"};
  auto read = [&] { return crescent::ReadThemeSnapshot(a.config, crescent::ShippedThemeFiles(), known); };
  {  // The one look fails (and a second one would not): the theme is held, and not known to be there.
    FaultOn fault{"lstat", folder.value(), EACCES, 1, /*ends_with=*/false, /*once=*/true};
    const crescent::fs::FaultHook hook = HookOf(&fault);
    const crescent::fs::ScopedFaults faults(&hook);
    const crescent::ThemeSnapshot snapshot = read();
    const auto found = snapshot.folders.find("paper");
    Check(fault.fired == 1 && found != snapshot.folders.end() && found->second.unlooked && found->second.held, "look: a folder that could not be looked at is unlooked and held, both");
  }
  {  // However many times the folder is asked about, it is once.
    FaultOn count{"lstat", folder.value(), EACCES, 1000};
    const crescent::fs::FaultHook hook = HookOf(&count);
    const crescent::fs::ScopedFaults faults(&hook);
    const crescent::ThemeSnapshot snapshot = read();
    const auto found = snapshot.folders.find("paper");
    Check(count.calls == 1 && found != snapshot.folders.end() && !found->second.unlooked && !found->second.held, "look: the folder is looked at once (" + std::to_string(count.calls) + " looks)");
  }
}

// The marker is read once for the pass (PlanOnFiles), again to finish the takes (FinishTakes) and again by the snapshot. Where the first read works and a later one fails, the pass
// ends with the problem and saves nothing: not what it did to the notes in memory before it knew (the vault bound, the marks that forbid deleting), on any path. `failing_open`
// is the open of the marker that fails, and every one after it.
void FolderUnknownSavesNothing(base::test::TaskEnvironment& tasks, const base::FilePath& root, int failing_open) {
  const std::string label = "folder unknown " + std::to_string(failing_open) + ": ";
  Pair pair(root);
  Computer& a = pair.a;
  a.Save("harbor", "Harbor 1");
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 1") && pair.b.Is("harbor", "Harbor 1") && a.Marker().has_value(), label + "in step");
  const std::optional<sync::ThemeMarker> marker_before = a.Marker();
  const std::string notes_before = Notes(a);
  const std::string themes_before = Snapshot(a.Themes());
  Check(!notes_before.empty() && notes_before.find("\"noDelete\":true") == std::string::npos, label + "the notes say no theme is held from deleting");
  FaultOn fault{"open", a.Themes().AppendASCII(sync::kThemeMarkerName).value(), EIO, failing_open};
  {
    const crescent::fs::FaultHook hook = HookOf(&fault);
    const crescent::fs::ScopedFaults faults(&hook);
    // The person's answer "bring them back" marks every remembered theme in memory as one that may not delete, in the first pass of the Settle, ahead of the read that fails.
    a.host->BringBack();
    Settle(tasks);
  }
  Check(fault.calls >= failing_open && fault.fired >= 1, label + "the pass got past the reads before it, and the one it failed on was met (" + std::to_string(fault.calls) + " opens)");
  Check(HasProblem(a, "the themes folder is a link, or can't be read"), label + "the problem is said");
  Check(Notes(a) == notes_before, label + "the notes are the same bytes: nothing the pass changed in memory was written");
  Check(a.Marker() == marker_before && Snapshot(a.Themes()) == themes_before, label + "the marker and the themes folder are as they were");
  // It can be told again: the pass goes on, and what is remembered is still there.
  a.Save("harbor", "Harbor 2");
  a.host->Look();
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 2") && pair.b.Is("harbor", "Harbor 2"), label + "and sync goes on with the edit");
  Check(a.Marker().has_value() && a.Marker()->folder == marker_before->folder && Notes(a).find("\"harbor\"") != std::string::npos, label + "in the same folder, with the theme remembered");
}

// A first download into a folder that has no marker: the notes are saved with a base only together with the marker that goes with it. Where the marker cannot be checked (a read
// that fails) the pass says so and saves no base, so a later edit on the other computer is taken and is not a "different theme".
void NotesNeedTheirMarker(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Pair pair(root);
  Computer& a = pair.a;
  Computer& b = pair.b;
  const std::string marker_path = b.Themes().AppendASCII(sync::kThemeMarkerName).value();
  int failed = 0;
  // The reads of b's marker fail once b has the theme: the passes before it (which read it three times, and then download) are whole, the check after the download is not.
  const crescent::fs::FaultHook hook = [&](const std::string& op, const std::string& at) {
    if (op != "open" || at != marker_path || !base::DirectoryExists(b.Folder("harbor"))) return 0;
    ++failed;
    return EIO;
  };
  {
    const crescent::fs::ScopedFaults faults(&hook);
    a.Save("harbor", "Harbor 1");
    Settle(tasks);
    Settle(tasks);
    Check(failed > 0 && pair.hub.Live("harbor", "Harbor 1") && b.Is("harbor", "Harbor 1"), "needs marker: the theme came down, and the marker could not be checked after it");
    Check(!b.Marker().has_value() && Notes(b).find("\"harbor\"") == std::string::npos, "needs marker: no marker was made, and the notes do not remember a base that needs one");
    Check(HasProblem(b, "the themes folder is a link, or can't be read"), "needs marker: the problem is said");
  }
  // Readable again: the theme is in step with the vault, the marker is made and the base is saved with it.
  b.host->Look();
  Settle(tasks);
  Check(b.Marker().has_value() && Notes(b).find("\"harbor\"") != std::string::npos && !HasProblem(b, "the themes folder"), "needs marker: once it can be read, the marker and the base are made together");
  a.Save("harbor", "Harbor 2");
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 2") && b.Is("harbor", "Harbor 2"), "needs marker: and the next edit is taken (the base was not forgotten)");
}

// Ten copies are kept, the newest the same as the theme. Where that newest copy cannot be read, nothing says it is the same: the take makes its copy, and drops none of the ten
// (it is not "ten distinct ones and one more").
void UncomparedCopyDropsNoBackup(const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Hub hub;
  auto make_ten = [](const Computer& c, const std::string& id, const std::string& newest_is) {
    std::vector<std::string> names;
    for (int day = 1; day <= static_cast<int>(crescent::kThemeBackupsKept); ++day) {
      std::string number = std::to_string(day);
      if (number.size() < 2) number = "0" + number;
      names.push_back("202601" + number + "-000000-000");
      const base::FilePath copy = c.BackupFolder(id).AppendASCII(names.back());
      CHECK(base::CreateDirectory(copy));
      CHECK(base::WriteFile(copy.AppendASCII("crescent.toml"), Toml(day == static_cast<int>(crescent::kThemeBackupsKept) ? newest_is : "Old " + number)));
    }
    return names;
  };
  auto has = [](const std::vector<std::string>& all, const std::string& name) { return std::find(all.begin(), all.end(), name) != all.end(); };

  // A take.
  Computer taking(&hub, root.AppendASCII("take"));
  taking.Save("x", "Start");
  const std::vector<std::string> ten = make_ten(taking, "x", "Start");
  {
    FaultOn fault{"open", taking.BackupFolder("x").AppendASCII(ten.back()).AppendASCII("crescent.toml").value(), EIO};
    const crescent::fs::FaultHook hook = HookOf(&fault);
    const crescent::fs::ScopedFaults faults(&hook);
    Check(crescent::TakeTheme(taking.config, crypto, "x", sync::ThemeHash(crypto, Content("Start")), Content("Next"), base::Time::Now(), &Recorded) == ThemeWrite::kDone && fault.fired > 0,
          "uncompared: the take is made while the newest copy cannot be read");
  }
  const std::vector<std::string> after_take = taking.BackupNames("x");
  Check(taking.Is("x", "Next") && taking.Kept("x", "Start") && after_take.size() == ten.size() + 1 && has(after_take, ten.front()), "uncompared: its copy is made, and the oldest of the ten stays");

  // A removal: the folder and the newest copy are the same, and the comparison cannot be finished.
  Computer removing(&hub, root.AppendASCII("remove"));
  removing.Save("y", "Y");
  const std::vector<std::string> ten_again = make_ten(removing, "y", "Y");
  {
    FaultOn fault{"read", removing.BackupFolder("y").AppendASCII(ten_again.back()).AppendASCII("crescent.toml").value(), EIO};
    const crescent::fs::FaultHook hook = HookOf(&fault);
    const crescent::fs::ScopedFaults faults(&hook);
    Check(crescent::RemoveTheme(removing.config, crypto, "y", sync::ThemeHash(crypto, Content("Y")), base::Time::Now()) == ThemeWrite::kDone && fault.fired > 0,
          "uncompared: the removal is made while the newest copy cannot be compared");
  }
  const std::vector<std::string> after_removal = removing.BackupNames("y");
  Check(!removing.Has("y") && after_removal.size() == ten_again.size() + 1 && has(after_removal, ten_again.front()) && has(after_removal, ten_again.back()),
        "uncompared: the folder is kept as a new copy, the newest copy is kept, and the oldest of the ten stays");
}

// Switching sync off finishes a take that was cut short before it saves the notes as off. Where the marker cannot be read the take is not finished (which folder this is cannot be
// told): the notes are not saved as off, with the take still recorded, and the folder problem is said; once it can be read the switch is applied.
void OffNeedsTheMarkerToFinishATake(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Pair pair(root);
  Computer& a = pair.a;
  a.Save("x", "Old");
  Settle(tasks);
  Check(pair.b.Is("x", "Old") && a.Memory().on, "off: in step");
  const base::FilePath light_new = a.Folder("x").AppendASCII("light.mode.sync-new");
  const std::string backup = "20990101-000000-000";
  a.host.reset();
  CHECK(base::CreateDirectory(a.BackupFolder("x").AppendASCII(backup)));
  CHECK(base::WriteFile(a.BackupFolder("x").AppendASCII(backup).AppendASCII("crescent.toml"), Toml("Old")));
  sync::ThemeMemory memory = a.Memory();
  memory.taking["x"] = sync::ThemeTaking{sync::ThemeHash(crypto, Content("Old")), sync::ThemeHash(crypto, Content("New", true)), backup};
  CHECK(base::WriteFile(a.memory, sync::WriteThemeMemory(memory)));
  a.Save("x", "New");  // as a crash between the two renames of a take of {New, light.mode} leaves it
  CHECK(base::WriteFile(light_new, ""));
  a.place.on = false;
  FaultOn fault{"open", a.Themes().AppendASCII(sync::kThemeMarkerName).value(), EIO};
  {
    const crescent::fs::FaultHook hook = HookOf(&fault);
    const crescent::fs::ScopedFaults faults(&hook);
    a.Start();
    Settle(tasks);
  }
  Check(fault.fired > 0, "off: the marker was asked for to finish the take, and could not be read");
  Check(a.Memory().on && a.Memory().taking.count("x") == 1, "off: the notes were not saved as off, and the take is still recorded");
  Check(a.Is("x", "New") && base::PathExists(light_new), "off: the folder was not touched on a guess");
  Check(HasProblem(a, "the themes folder is a link, or can't be read"), "off: the problem is said");
  a.host->Look();  // the marker can be read: the take is finished, and the switch applied
  Settle(tasks);
  Check(a.Is("x", "Old") && !base::PathExists(light_new) && a.Memory().taking.empty() && !a.Memory().on, "off: a later look finishes the take and saves the notes as off");
}

// ---- What the third review found (docs/plans/v0.2/sync-phase-1.md PR 3, "the fourth round") ----

// A take that went through whole, but whose marker could not be renewed after it: the notes on the disk still say the old base, with the take recorded. After a restart another
// computer has published a newer version. The take is finished, and what it took is recorded as the base (as a take that was recorded would have): the folder is then the base,
// and the newer version is taken. Left with the old base, the folder read as an edit, and was sent over the newer version after the quiet time.
void FinishedTakeMovesTheBase(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Pair pair(root);
  Computer& a = pair.a;
  Computer& b = pair.b;
  a.Save("harbor", "Harbor 1");
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 1") && b.Is("harbor", "Harbor 1") && a.Marker().has_value(), "finished take: in step");
  // b edits; a takes the edit. The marker was renewed, and the notes saved with the take's record, before the first file was replaced; a crash after the take, before the
  // notes were saved with the base it moved, leaves the notes as they were when the take was recorded: the base before the take, the take recorded, the marker already renewed.
  b.Save("harbor", "Harbor 2");
  Settle(tasks);
  Settle(tasks);
  Check(a.Is("harbor", "Harbor 2") && pair.hub.Live("harbor", "Harbor 2"), "finished take: the take went through");
  a.host.reset();
  const std::vector<std::string> copies = a.BackupNames("harbor");
  CHECK(!copies.empty());
  sync::ThemeMemory crashed = a.Memory();
  CHECK(crashed.base.count("harbor") == 1);
  crashed.base["harbor"].hash = sync::ThemeHash(crypto, Content("Harbor 1"));
  crashed.taking["harbor"] = sync::ThemeTaking{sync::ThemeHash(crypto, Content("Harbor 1")), sync::ThemeHash(crypto, Content("Harbor 2")), copies.back()};
  CHECK(base::WriteFile(a.memory, sync::WriteThemeMemory(crashed)));
  const sync::ThemeMemory notes = a.Memory();
  const auto base_entry = notes.base.find("harbor");
  Check(notes.taking.count("harbor") == 1 && base_entry != notes.base.end() && base_entry->second.hash == sync::ThemeHash(crypto, Content("Harbor 1")),
        "finished take: the notes on the disk still have the old base, with the take recorded");
  // Quit; another computer publishes a newer version meanwhile.
  a.host.reset();
  b.Save("harbor", "Harbor 3");
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 3"), "finished take: the newer version is published");
  a.Start();
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 3") && a.Is("harbor", "Harbor 3") && b.Is("harbor", "Harbor 3"), "finished take: the newer version is taken, and the folder's version is not sent over it");
  const sync::ThemeMemory after = a.Memory();
  const auto after_entry = after.base.find("harbor");
  Check(after.taking.empty() && after_entry != after.base.end() && after_entry->second.hash == sync::ThemeHash(crypto, Content("Harbor 3")), "finished take: and the base is the newer version");
}

// ---- What the review of the fourth round found (docs/plans/v0.2/sync-phase-1.md PR 3, "the fifth round") ----

// The state a crash leaves after a take that went through whole (as in FinishedTakeMovesTheBase): the folder holds b's edit "Harbor 2", the notes on the disk still say the old base
// "Harbor 1" with the take recorded, and the marker is the one the take was recorded with (renewed before the take). `a`'s host is stopped. Returns that marker. A second theme,
// "dock", keeps a deletion of "harbor" from being every synced theme gone at once.
std::optional<sync::ThemeMarker> CrashAfterAWholeTake(base::test::TaskEnvironment& tasks, Pair& pair) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Computer& a = pair.a;
  Computer& b = pair.b;
  a.Save("harbor", "Harbor 1");
  a.Save("dock", "Dock");
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 1") && b.Is("harbor", "Harbor 1") && b.Is("dock", "Dock") && a.Marker().has_value(), "whole take: in step");
  // The marker was renewed, and the notes saved with the take's record, before the take; a crash after the take, before the notes were saved with the base it moved, leaves the
  // notes as they were when the take was recorded (the base before the take, the take recorded, the marker already renewed).
  b.Save("harbor", "Harbor 2");
  Settle(tasks);
  Settle(tasks);
  a.host.reset();
  const std::vector<std::string> copies = a.BackupNames("harbor");
  CHECK(!copies.empty());
  sync::ThemeMemory crashed = a.Memory();
  CHECK(crashed.base.count("harbor") == 1);
  crashed.base["harbor"].hash = sync::ThemeHash(crypto, Content("Harbor 1"));
  crashed.taking["harbor"] = sync::ThemeTaking{sync::ThemeHash(crypto, Content("Harbor 1")), sync::ThemeHash(crypto, Content("Harbor 2")), copies.back()};
  CHECK(base::WriteFile(a.memory, sync::WriteThemeMemory(crashed)));
  Check(a.Is("harbor", "Harbor 2") && pair.hub.Live("harbor", "Harbor 2") && a.Memory().taking.count("harbor") == 1, "whole take: the folder holds the edit, and the take is still recorded");
  return a.Marker();
}

// A base that a finished take moved is a base change like any other for the marker: it is renewed in that pass. Left at the old generation, the notes would say "Harbor 2" at a
// marker that an older copy of the folder (a backup restored, "Harbor 1" with that marker) also has, and that copy would be taken for this folder and sent over "Harbor 2".
void FinishedTakeRenewsTheMarker(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Pair pair(root);
  Computer& a = pair.a;
  const std::optional<sync::ThemeMarker> old_marker = CrashAfterAWholeTake(tasks, pair);
  CHECK(old_marker.has_value());
  a.Start();
  Settle(tasks);
  Settle(tasks);
  const sync::ThemeMemory after = a.Memory();
  const auto entry = after.base.find("harbor");
  Check(after.taking.empty() && entry != after.base.end() && entry->second.hash == sync::ThemeHash(crypto, Content("Harbor 2")), "renewed marker: the take is finished, and the base is its version");
  const std::optional<sync::ThemeMarker> renewed = a.Marker();
  Check(renewed && old_marker && renewed->folder == old_marker->folder && renewed->generation > old_marker->generation && after.marker == *renewed,
        "renewed marker: the marker is a newer generation, and the notes have it");
  // The older copy of the folder comes back, with the marker it had then.
  a.host.reset();
  a.Save("harbor", "Harbor 1");
  CHECK(base::WriteFile(a.Themes().AppendASCII(sync::kThemeMarkerName), sync::FormatThemeMarker(*old_marker)));
  a.Start();
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 2") && !pair.hub.Live("harbor", "Harbor 1") && a.Is("harbor", "Harbor 1") && !a.Synced("harbor"),
        "renewed marker: the older copy is taken for another folder, and is not sent over the newer version");
}

// A take found finished moves only the version of the entry: a theme held from deleting (what sync does with every remembered theme when it starts) stays held. Another computer
// has deleted it meanwhile; this one keeps its copy until the person answers.
void FinishedTakeKeepsNoDelete(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Pair pair(root);
  Computer& a = pair.a;
  CrashAfterAWholeTake(tasks, pair);
  pair.b.Remove("harbor");
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Deleted("harbor") && pair.b.Has("dock"), "no delete: another computer deleted it");
  a.Start();
  Settle(tasks);
  Settle(tasks);
  const sync::ThemeMemory after = a.Memory();
  const auto entry = after.base.find("harbor");
  Check(a.Is("harbor", "Harbor 2"), "no delete: the theme is not removed here");
  Check(after.taking.empty() && entry != after.base.end() && entry->second.hash == sync::ThemeHash(crypto, Content("Harbor 2")) && entry->second.no_delete,
        "no delete: the base is the finished version, and still held from deleting");
}

// In a themes folder that has no marker, the notes' base is not moved by a take found finished there: such a folder says nothing of that base. The newer version another computer
// has published is not taken into it either (the folder is read as one that was replaced, and a theme of the same name with other content is left alone).
void FinishedTakeNeedsTheMarker(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Pair pair(root);
  Computer& a = pair.a;
  CrashAfterAWholeTake(tasks, pair);
  pair.b.Save("harbor", "Harbor 3");
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 3"), "no marker: the newer version is published");
  CHECK(base::DeleteFile(a.Themes().AppendASCII(sync::kThemeMarkerName)));
  a.Start();
  Settle(tasks);
  Settle(tasks);
  Check(a.Is("harbor", "Harbor 2") && pair.hub.Live("harbor", "Harbor 3") && !a.Synced("harbor"), "no marker: the base was not moved onto a folder that has none, and nothing is taken or sent");
}

enum class OtherFolder { kConfig, kNoMarker, kOtherMarker };

// Switching sync off finishes a take only in the folder it was made in. Config folder B (holding the version the take was making, with A's marker copied in), or A with no marker, or
// with another folder's marker: the take stays recorded and the base stays, and the notes are saved as off. Back in A, the next pass finishes the take.
void OffLeavesATakeOfAnotherFolder(base::test::TaskEnvironment& tasks, const base::FilePath& root, OtherFolder kind) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Pair pair(root);
  Computer& a = pair.a;
  a.Save("x", "Old");
  Settle(tasks);
  Check(pair.b.Is("x", "Old") && a.Memory().on && a.Marker().has_value(), "other folder: in step");
  a.host.reset();
  pair.b.Save("x", "New");
  Settle(tasks);
  Check(pair.hub.Live("x", "New"), "other folder: the version the take was making is published");
  const sync::ThemeMarker own = *a.Marker();
  const base::FilePath folder_a = a.config;
  const std::string old_hash = sync::ThemeHash(crypto, Content("Old"));
  const std::string new_hash = sync::ThemeHash(crypto, Content("New"));
  sync::ThemeMemory memory = a.Memory();
  memory.taking["x"] = sync::ThemeTaking{old_hash, new_hash, "20990101-000000-000"};  // as a crash after the last rename of the take, before it was recorded as done, leaves it
  CHECK(base::WriteFile(a.memory, sync::WriteThemeMemory(memory)));
  a.Save("x", "New");
  const std::string marker_name = sync::kThemeMarkerName;
  switch (kind) {
    case OtherFolder::kConfig:
      a.config = root.AppendASCII("a-other-config");
      CHECK(base::CreateDirectory(a.Folder("x")));
      CHECK(base::WriteFile(a.Folder("x").AppendASCII("crescent.toml"), Toml("New")));
      CHECK(base::WriteFile(a.Themes().AppendASCII(marker_name), sync::FormatThemeMarker(own)));
      break;
    case OtherFolder::kNoMarker:
      CHECK(base::DeleteFile(a.Themes().AppendASCII(marker_name)));
      break;
    case OtherFolder::kOtherMarker:
      CHECK(base::WriteFile(a.Themes().AppendASCII(marker_name), sync::FormatThemeMarker(sync::ThemeMarker{"0123456789abcdef0123456789abcdef", 7})));
      break;
  }
  a.place.on = false;
  a.Start();
  Settle(tasks);
  const sync::ThemeMemory off = a.Memory();
  const auto entry = off.base.find("x");
  Check(!off.on, "other folder: the notes were saved as off");
  Check(off.taking.count("x") == 1 && entry != off.base.end() && entry->second.hash == old_hash, "other folder: the take is not dropped, and the base is not moved");
  // Back in A, with its own marker.
  a.host.reset();
  a.config = folder_a;
  CHECK(base::WriteFile(a.Themes().AppendASCII(marker_name), sync::FormatThemeMarker(own)));
  a.place.on = true;
  a.Start();
  Settle(tasks);
  Settle(tasks);
  const sync::ThemeMemory back = a.Memory();
  const auto back_entry = back.base.find("x");
  Check(back.on && back.taking.empty() && back_entry != back.base.end() && back_entry->second.hash == new_hash && a.Is("x", "New") && pair.hub.Live("x", "New"),
        "other folder: back in the folder the take was made in, it is finished and the base is its version");
}

// Sync is switched off while a pass's plan waits for the file sequence, with a take whose copy cannot be read. The cancelled pass returns before the takes are finished, and what
// abandons it records the switch-off: not with the take still recorded. The notes stay on until a look finishes the take.
void OffWhilePlanWaitsWithAnUnfinishedTake(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Hub hub;
  Computer a(&hub, root.AppendASCII("a"));
  a.account = "acct-a";
  a.place.on = true;
  a.Save("x", "Old");
  a.Start();
  Computer j(&hub, root.AppendASCII("j"));
  j.manual = base::MakeRefCounted<base::TestSimpleTaskRunner>();
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Start();
  Pump(tasks, j, base::Seconds(215));
  Check(j.Is("x", "Old") && j.Memory().on && j.Marker().has_value() && !j.host->busy() && !j.manual->HasPendingTask(), "off, plan waits: in step, and nothing under way");
  j.host.reset();
  const base::FilePath light_new = j.Folder("x").AppendASCII("light.mode.sync-new");
  const std::string backup = "20990101-000000-000";
  CHECK(base::CreateDirectory(j.BackupFolder("x").AppendASCII(backup)));
  CHECK(base::WriteFile(j.BackupFolder("x").AppendASCII(backup).AppendASCII("crescent.toml"), Toml("Old")));
  sync::ThemeMemory memory = j.Memory();
  memory.taking["x"] = sync::ThemeTaking{sync::ThemeHash(crypto, Content("Old")), sync::ThemeHash(crypto, Content("New", true)), backup};
  CHECK(base::WriteFile(j.memory, sync::WriteThemeMemory(memory)));
  j.Save("x", "New");  // as a crash between the two renames of a take of {New, light.mode} leaves it
  CHECK(base::WriteFile(light_new, ""));
  FaultOn fault{"open", j.BackupFolder("x").AppendASCII(backup).AppendASCII("crescent.toml").value(), EIO};
  {
    const crescent::fs::FaultHook hook = HookOf(&fault);
    const crescent::fs::ScopedFaults faults(&hook);
    j.Start();
    for (int i = 0; i < 400 && !(j.host->busy() && j.manual->HasPendingTask()); ++i) tasks.FastForwardBy(base::Milliseconds(50));
    Check(j.host->busy() && j.manual->HasPendingTask(), "off, plan waits: the plan waits for the file sequence");
    j.Switch(false);
    Pump(tasks, j, base::Seconds(5));
  }
  Check(fault.fired > 0, "off, plan waits: the copy of the interrupted take was asked for, and could not be read");
  Check(j.Memory().on && j.Memory().taking.count("x") == 1, "off, plan waits: the notes were not saved as off, and the take is still recorded");
  Check(j.Is("x", "New") && base::PathExists(light_new), "off, plan waits: the folder was not touched on a guess");
  j.host->Look();  // the copy can be read: the take is finished, and the switch applied
  Pump(tasks, j, base::Seconds(5));
  Check(j.Is("x", "Old") && !base::PathExists(light_new) && j.Memory().taking.empty() && !j.Memory().on, "off, plan waits: a later look finishes the take and saves the notes as off");
}

// The memory of a pass that could not tell its themes folder (the marker could not be read) is not the host's loaded copy: it was made on that guess (a base cleared for another
// vault, marks that forbid deleting). Switching sync off before the marker can be read again reads the notes from the disk, and does not write that memory over them.
void FolderUnknownIsNotTheLoadedNotes(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Pair pair(root);
  Computer& a = pair.a;
  a.Save("harbor", "Harbor 1");
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 1") && pair.b.Is("harbor", "Harbor 1") && a.Memory().on, "unknown then off: in step");
  const std::string notes_before = Notes(a);
  Check(!notes_before.empty() && notes_before.find("\"noDelete\":true") == std::string::npos, "unknown then off: no theme is held from deleting");
  FaultOn fault{"open", a.Themes().AppendASCII(sync::kThemeMarkerName).value(), EIO, 3};
  {
    const crescent::fs::FaultHook hook = HookOf(&fault);
    const crescent::fs::ScopedFaults faults(&hook);
    // "Bring them back" marks every remembered theme in memory as one that may not delete, in the pass whose snapshot cannot read the marker.
    a.host->BringBack();
    Settle(tasks);
  }
  Check(fault.calls >= 3 && fault.fired >= 1 && HasProblem(a, "the themes folder is a link, or can't be read"), "unknown then off: the pass could not tell its folder");
  Check(Notes(a) == notes_before, "unknown then off: the notes are the same bytes");
  a.Switch(false);  // before the marker could be read again
  Settle(tasks);
  const sync::ThemeMemory notes = a.Memory();
  Check(!notes.on && notes.base.count("harbor") == 1, "unknown then off: the notes are saved as off, with the theme remembered");
  Check(Notes(a).find("\"noDelete\":true") == std::string::npos, "unknown then off: and the marks of the pass that could not tell its folder were not saved over them");
}

// Switching sync off finishes the takes that were cut short. One that cannot be finished although the marker is read (its copy cannot be read) is not dropped, and the notes are
// not saved as off with the half-replaced theme left behind and nothing said: the problem is shown, and the next look tries again.
void OffWithAnUnfinishedTake(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Pair pair(root);
  Computer& a = pair.a;
  a.Save("x", "Old");
  Settle(tasks);
  Check(pair.b.Is("x", "Old") && a.Memory().on, "off, unfinished: in step");
  const base::FilePath light_new = a.Folder("x").AppendASCII("light.mode.sync-new");
  const std::string backup = "20990101-000000-000";
  a.host.reset();
  CHECK(base::CreateDirectory(a.BackupFolder("x").AppendASCII(backup)));
  CHECK(base::WriteFile(a.BackupFolder("x").AppendASCII(backup).AppendASCII("crescent.toml"), Toml("Old")));
  sync::ThemeMemory memory = a.Memory();
  memory.taking["x"] = sync::ThemeTaking{sync::ThemeHash(crypto, Content("Old")), sync::ThemeHash(crypto, Content("New", true)), backup};
  CHECK(base::WriteFile(a.memory, sync::WriteThemeMemory(memory)));
  a.Save("x", "New");  // as a crash between the two renames of a take of {New, light.mode} leaves it
  CHECK(base::WriteFile(light_new, ""));
  a.place.on = false;
  FaultOn fault{"open", a.BackupFolder("x").AppendASCII(backup).AppendASCII("crescent.toml").value(), EIO};
  {
    const crescent::fs::FaultHook hook = HookOf(&fault);
    const crescent::fs::ScopedFaults faults(&hook);
    a.Start();
    Settle(tasks);
  }
  Check(fault.fired > 0, "off, unfinished: the copy of the interrupted take was asked for, and could not be read");
  Check(a.Memory().on && a.Memory().taking.count("x") == 1, "off, unfinished: the notes were not saved as off, and the take is still recorded");
  Check(a.Is("x", "New") && base::PathExists(light_new), "off, unfinished: the folder was not touched on a guess");
  Check(HasProblem(a, "could not be put back in order"), "off, unfinished: the problem is said");
  a.host->Look();  // the copy can be read: the take is finished, and the switch applied
  Settle(tasks);
  Check(a.Is("x", "Old") && !base::PathExists(light_new) && a.Memory().taking.empty() && !a.Memory().on, "off, unfinished: a later look finishes the take and saves the notes as off");
  Check(!HasProblem(a, "could not be put back in order"), "off, unfinished: and the problem is gone");
}

// A removal that keeps the folder as a new copy, and finds the newest copy the same, deletes the older of the two. If that deletion fails both stay, and no older copy is dropped
// to make room for the repeat (retention would see eleven folders, and drop the oldest distinct copy).
void UndeletableRepeatDropsNoBackup(const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Hub hub;
  Computer c(&hub, root);
  c.Save("y", "Y");
  std::vector<std::string> ten;
  for (int day = 1; day <= static_cast<int>(crescent::kThemeBackupsKept); ++day) {
    std::string number = std::to_string(day);
    if (number.size() < 2) number = "0" + number;
    ten.push_back("202601" + number + "-000000-000");
    const base::FilePath copy = c.BackupFolder("y").AppendASCII(ten.back());
    CHECK(base::CreateDirectory(copy));
    CHECK(base::WriteFile(copy.AppendASCII("crescent.toml"), Toml(day == static_cast<int>(crescent::kThemeBackupsKept) ? "Y" : "Old " + number)));
  }
  // The newest copy cannot be unlinked: nothing in its folder can be removed.
  const base::FilePath newest = c.BackupFolder("y").AppendASCII(ten.back());
  SetMode(newest, 0500);
  const ThemeWrite outcome = crescent::RemoveTheme(c.config, crypto, "y", sync::ThemeHash(crypto, Content("Y")), base::Time::Now());
  const bool kept_newest = base::PathExists(newest.AppendASCII("crescent.toml"));
  SetMode(newest, 0700);
  const std::vector<std::string> after = c.BackupNames("y");
  auto has = [&](const std::string& name) { return std::find(after.begin(), after.end(), name) != after.end(); };
  Check(outcome == ThemeWrite::kDone && !c.Has("y"), "repeat: the folder is removed");
  Check(kept_newest, "repeat: the newest copy could not be deleted");
  Check(after.size() == ten.size() + 1 && has(ten.front()) && has(ten.back()), "repeat: both stay, and the oldest of the ten is not dropped");
}

// ---- What the review of the fifth round found (docs/plans/v0.2/sync-phase-1.md PR 3, "the sixth round") ----

// The marker is renewed, and the notes saved with it, before the pass's first change to a file in the themes folder. A pass that takes two themes saves the first theme's advanced
// base when it records the second take: that save carries the new marker, so a copy of the folder from before the pass (the generation before) is a changed folder, though nothing
// could read the marker after the takes (where the renewal used to be).
void TwoTakesRenewTheMarkerFirst(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Pair pair(root);
  Computer& a = pair.a;
  Computer& b = pair.b;
  a.Save("harbor", "Harbor 1");
  a.Save("dock", "Dock 1");
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 1") && pair.hub.Live("dock", "Dock 1") && b.Is("harbor", "Harbor 1") && b.Is("dock", "Dock 1") && a.Marker().has_value(), "two takes: in step");
  const sync::ThemeMarker before = *a.Marker();
  const std::string marker_path = a.Themes().AppendASCII(sync::kThemeMarkerName).value();
  {
    // Once both themes are taken the marker cannot be read: where the renewal after the writes was.
    const crescent::fs::FaultHook hook = [&](const std::string& op, const std::string& at) {
      return op == "open" && at == marker_path && a.Is("harbor", "Harbor 2") && a.Is("dock", "Dock 2") ? EIO : 0;
    };
    const crescent::fs::ScopedFaults faults(&hook);
    b.Save("harbor", "Harbor 2");
    b.Save("dock", "Dock 2");
    Settle(tasks);
    Settle(tasks);
  }
  Check(a.Is("harbor", "Harbor 2") && a.Is("dock", "Dock 2") && pair.hub.Live("harbor", "Harbor 2") && pair.hub.Live("dock", "Dock 2"), "two takes: both were taken");
  const sync::ThemeMemory notes = a.Memory();
  const std::optional<sync::ThemeMarker> renewed = a.Marker();
  Check(renewed && renewed->folder == before.folder && renewed->generation > before.generation && notes.marker == *renewed, "two takes: the marker is a newer generation, and the notes have it");
  Check(notes.taking.empty() && notes.base.count("harbor") == 1 && notes.base.count("dock") == 1 && notes.base.at("harbor").hash == sync::ThemeHash(crypto, Content("Harbor 2")) &&
            notes.base.at("dock").hash == sync::ThemeHash(crypto, Content("Dock 2")),
        "two takes: and they say the versions taken");
  // The copy of the folder from before the pass comes back, with its marker; another computer has published a newer version meanwhile.
  a.host.reset();
  a.Save("harbor", "Harbor 1");
  a.Save("dock", "Dock 1");
  CHECK(base::WriteFile(a.Themes().AppendASCII(sync::kThemeMarkerName), sync::FormatThemeMarker(before)));
  b.Save("harbor", "Harbor 3");
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 3"), "two takes: a newer version is published");
  a.Start();
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 3") && pair.hub.Live("dock", "Dock 2") && a.Is("harbor", "Harbor 1") && a.Is("dock", "Dock 1") && !a.Synced("harbor"),
        "two takes: the older copy is a changed folder, and is not sent over the newer versions");
}

// A theme that was in step and is missing here, with a newer version in the vault, is downloaded. The download is recorded as a take is (from the base to the new version, with no
// copy) before any file is written, and the marker is renewed first: the record is on the disk when the download fails after it.
void DownloadOverABaseIsRecorded(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Pair pair(root);
  Computer& a = pair.a;
  Computer& b = pair.b;
  a.Save("harbor", "Harbor 1");
  a.Save("dock", "Dock");
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 1") && b.Is("harbor", "Harbor 1") && a.Marker().has_value(), "recorded download: in step");
  const sync::ThemeMarker before = *a.Marker();
  a.host.reset();
  a.Remove("harbor");
  b.Save("harbor", "Harbor 2");
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 2"), "recorded download: a newer version is published while it is missing here");
  const std::string themes_prefix = a.Themes().value() + "/.sync-";
  int refused = 0;
  sync::ThemeMemory at_rename;                       // the notes on the disk when the download is about to be given its name
  std::optional<sync::ThemeMarker> marker_at_rename;  // and the marker
  {
    // The download is staged whole; giving it its name fails.
    const crescent::fs::FaultHook hook = [&](const std::string& op, const std::string& at) {
      if (op != "rename" || at.compare(0, themes_prefix.size(), themes_prefix) != 0) return 0;
      if (++refused == 1) {
        at_rename = a.Memory();
        marker_at_rename = a.Marker();
      }
      return EIO;
    };
    const crescent::fs::ScopedFaults faults(&hook);
    a.Start();
    Settle(tasks);
  }
  const auto take = at_rename.taking.find("harbor");
  Check(refused > 0 && !a.Has("harbor"), "recorded download: the folder was not given its name");
  Check(take != at_rename.taking.end() && take->second.from == sync::ThemeHash(crypto, Content("Harbor 1")) && take->second.to == sync::ThemeHash(crypto, Content("Harbor 2")) &&
            take->second.backup.empty(),
        "recorded download: the notes on the disk held its record before the name was given, from the base to the new version, with no copy");
  Check(at_rename.base.count("harbor") == 1 && at_rename.base.at("harbor").hash == sync::ThemeHash(crypto, Content("Harbor 1")), "recorded download: with the base as it was");
  Check(marker_at_rename && marker_at_rename->folder == before.folder && marker_at_rename->generation > before.generation && at_rename.marker == *marker_at_rename,
        "recorded download: the marker had been renewed, and the notes had it");
  const sync::ThemeMemory failed = a.Memory();
  Check(failed.base.count("harbor") == 1 && failed.base.at("harbor").hash == sync::ThemeHash(crypto, Content("Harbor 1")) && failed.marker == *a.Marker(),
        "recorded download: and once it failed the base is the old one, at the renewed marker");
  // Tried again, it goes through and the record is gone.
  a.host->Look();
  Settle(tasks);
  Settle(tasks);
  const sync::ThemeMemory done = a.Memory();
  Check(a.Is("harbor", "Harbor 2") && done.taking.empty() && done.base.count("harbor") == 1 && done.base.at("harbor").hash == sync::ThemeHash(crypto, Content("Harbor 2")),
        "recorded download: once it can be written it is, and the base is the new version");
}

// Finding 2 of the review: a download over a base, and the marker can no longer be read once the folder has the theme again (where the renewal after the writes was). The notes
// say the version downloaded. Another computer then publishes a newer one, which is taken: the downloaded version is not sent over it.
void DownloadOverABaseThenARemoteEdit(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Pair pair(root);
  Computer& a = pair.a;
  Computer& b = pair.b;
  a.Save("harbor", "Harbor 1");
  a.Save("dock", "Dock");
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 1") && b.Is("harbor", "Harbor 1") && a.Marker().has_value(), "download then edit: in step");
  a.host.reset();
  a.Remove("harbor");
  b.Save("harbor", "Harbor 2");
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 2"), "download then edit: a newer version is published while it is missing here");
  const std::string marker_path = a.Themes().AppendASCII(sync::kThemeMarkerName).value();
  {
    const crescent::fs::FaultHook hook = [&](const std::string& op, const std::string& at) { return op == "open" && at == marker_path && a.Has("harbor") ? EIO : 0; };
    const crescent::fs::ScopedFaults faults(&hook);
    a.Start();
    Settle(tasks);
    Settle(tasks);
  }
  const sync::ThemeMemory notes = a.Memory();
  Check(a.Is("harbor", "Harbor 2") && notes.taking.empty() && notes.base.count("harbor") == 1 && notes.base.at("harbor").hash == sync::ThemeHash(crypto, Content("Harbor 2")),
        "download then edit: the version was downloaded, and the notes say so");
  a.host.reset();
  b.Save("harbor", "Harbor 3");
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 3"), "download then edit: a newer version is published");
  a.Start();
  Settle(tasks);
  Settle(tasks);
  Check(a.Is("harbor", "Harbor 3") && pair.hub.Live("harbor", "Harbor 3") && b.Is("harbor", "Harbor 3"), "download then edit: the newer version is taken, and the downloaded one is not sent over it");
}

// A recorded download that went through and was never recorded as done (the notes still say the old base): the next pass finds the folder holding the version the record names,
// and moves the base to it, as for a take. Left with the old base, the folder read as an edit, and was sent over whatever another computer has published since.
void RecordedDownloadIsFinished(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Pair pair(root);
  Computer& a = pair.a;
  Computer& b = pair.b;
  a.Save("harbor", "Harbor 1");
  a.Save("dock", "Dock");
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 1") && b.Is("harbor", "Harbor 1") && a.Marker().has_value(), "finished download: in step");
  a.host.reset();
  sync::ThemeMemory memory = a.Memory();
  memory.taking["harbor"] = sync::ThemeTaking{sync::ThemeHash(crypto, Content("Harbor 1")), sync::ThemeHash(crypto, Content("Harbor 2")), std::string()};
  CHECK(base::WriteFile(a.memory, sync::WriteThemeMemory(memory)));
  a.Save("harbor", "Harbor 2");  // as a crash after the download, before it was recorded as done, leaves it
  b.Save("harbor", "Harbor 3");
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 3"), "finished download: a newer version is published");
  a.Start();
  Settle(tasks);
  Settle(tasks);
  Check(a.Is("harbor", "Harbor 3") && pair.hub.Live("harbor", "Harbor 3") && b.Is("harbor", "Harbor 3"), "finished download: the newer version is taken, and the downloaded one is not sent over it");
  const sync::ThemeMemory after = a.Memory();
  Check(after.taking.empty() && after.base.count("harbor") == 1 && after.base.at("harbor").hash == sync::ThemeHash(crypto, Content("Harbor 3")), "finished download: and the base is the newer version");
}

// Switching sync off finishes a take only in the folder it was made in, and an older copy of that folder (the same id, a lower generation) is not that folder: its marker is not
// the notes'. The take stays recorded, and the base stays; back in the folder itself, after another computer has published a newer version, the take is finished and the
// newer version is taken, not the folder's own sent over it.
void OffLeavesATakeOfAnOlderCopy(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Pair pair(root);
  Computer& a = pair.a;
  Computer& b = pair.b;
  a.Save("x", "Old");
  Settle(tasks);
  Check(b.Is("x", "Old") && a.Memory().on && a.Marker().has_value(), "older copy: in step");
  a.host.reset();
  b.Save("x", "New");
  Settle(tasks);
  Check(pair.hub.Live("x", "New"), "older copy: the version the take was making is published");
  const sync::ThemeMarker own = *a.Marker();
  CHECK(own.generation >= 1);
  const std::string old_hash = sync::ThemeHash(crypto, Content("Old"));
  const std::string new_hash = sync::ThemeHash(crypto, Content("New"));
  sync::ThemeMemory memory = a.Memory();
  memory.taking["x"] = sync::ThemeTaking{old_hash, new_hash, "20990101-000000-000"};  // as a crash after the last rename of the take, before it was recorded as done, leaves it
  CHECK(base::WriteFile(a.memory, sync::WriteThemeMemory(memory)));
  a.Save("x", "New");
  CHECK(base::WriteFile(a.Themes().AppendASCII(sync::kThemeMarkerName), sync::FormatThemeMarker(sync::ThemeMarker{own.folder, own.generation - 1})));  // a backup of the folder
  a.place.on = false;
  a.Start();
  Settle(tasks);
  const sync::ThemeMemory off = a.Memory();
  const auto entry = off.base.find("x");
  Check(!off.on, "older copy: the notes were saved as off");
  Check(off.taking.count("x") == 1 && entry != off.base.end() && entry->second.hash == old_hash, "older copy: the take is not dropped, and the base is not moved");
  // Another computer publishes a newer version; the folder itself comes back, with its own marker.
  a.host.reset();
  b.Save("x", "Newer");
  Settle(tasks);
  Check(pair.hub.Live("x", "Newer"), "older copy: a newer version is published");
  CHECK(base::WriteFile(a.Themes().AppendASCII(sync::kThemeMarkerName), sync::FormatThemeMarker(own)));
  a.place.on = true;
  a.Start();
  Settle(tasks);
  Settle(tasks);
  const sync::ThemeMemory back = a.Memory();
  const auto back_entry = back.base.find("x");
  Check(back.on && back.taking.empty() && back_entry != back.base.end() && back_entry->second.hash == sync::ThemeHash(crypto, Content("Newer")) && a.Is("x", "Newer") && pair.hub.Live("x", "Newer"),
        "older copy: back in the folder itself the take is finished and the newer version is taken");
}

// A take kept at a switch-off because another folder is at the path. Switched on there with a marker that reads and a themes folder that cannot be listed, the pass could drop the
// take as one of another folder and save that; back in the folder it was made in the version it took would be sent over a newer one. A pass whose snapshot is unusable saves nothing.
void UnusableSnapshotSavesNoErasedTake(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Pair pair(root);
  Computer& a = pair.a;
  Computer& b = pair.b;
  a.Save("x", "Old");
  Settle(tasks);
  Check(b.Is("x", "Old") && a.Memory().on && a.Marker().has_value(), "unusable: in step");
  a.host.reset();
  b.Save("x", "New");
  Settle(tasks);
  Check(pair.hub.Live("x", "New"), "unusable: the version the take was making is published");
  const sync::ThemeMarker own = *a.Marker();
  const std::string old_hash = sync::ThemeHash(crypto, Content("Old"));
  sync::ThemeMemory memory = a.Memory();
  memory.taking["x"] = sync::ThemeTaking{old_hash, sync::ThemeHash(crypto, Content("New")), "20990101-000000-000"};
  CHECK(base::WriteFile(a.memory, sync::WriteThemeMemory(memory)));
  a.Save("x", "New");
  CHECK(base::WriteFile(a.Themes().AppendASCII(sync::kThemeMarkerName), sync::FormatThemeMarker(sync::ThemeMarker{"0123456789abcdef0123456789abcdef", 7})));  // another folder's
  a.place.on = false;
  a.Start();
  Settle(tasks);
  Check(!a.Memory().on && a.Memory().taking.count("x") == 1, "unusable: switched off in another folder, the take is kept");
  a.host.reset();
  b.Save("x", "Newer");
  Settle(tasks);
  Check(pair.hub.Live("x", "Newer"), "unusable: a newer version is published");
  // Switched on there again: the marker reads, and the themes folder cannot be listed.
  a.place.on = true;
  FaultOn fault{"opendir", a.Themes().value(), EACCES};
  {
    const crescent::fs::FaultHook hook = HookOf(&fault);
    const crescent::fs::ScopedFaults faults(&hook);
    a.Start();
    Settle(tasks);
  }
  Check(fault.fired > 0 && HasProblem(a, "the themes folder is a link, or can't be read"), "unusable: the listing failed, and the problem is said");
  const sync::ThemeMemory kept = a.Memory();
  const auto entry = kept.base.find("x");
  Check(kept.taking.count("x") == 1 && entry != kept.base.end() && entry->second.hash == old_hash, "unusable: the take is not erased from the notes, and the base is not moved");
  // Back in the folder the take was made in.
  a.host.reset();
  CHECK(base::WriteFile(a.Themes().AppendASCII(sync::kThemeMarkerName), sync::FormatThemeMarker(own)));
  a.Start();
  Settle(tasks);
  Settle(tasks);
  const sync::ThemeMemory back = a.Memory();
  const auto back_entry = back.base.find("x");
  Check(a.Is("x", "Newer") && pair.hub.Live("x", "Newer") && back.taking.empty() && back_entry != back.base.end() && back_entry->second.hash == sync::ThemeHash(crypto, Content("Newer")),
        "unusable: back in its own folder the take is finished and the newer version is taken, not the folder's version sent over it");
}

// A pass that changes nothing renews no marker: quiet passes (a poll, a look the watcher asked for) leave the marker, and the themes folder, as they were.
void QuietPassKeepsTheMarker(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Pair pair(root);
  Computer& a = pair.a;
  Computer& b = pair.b;
  a.Save("harbor", "Harbor 1");
  a.Save("dock", "Dock");
  Settle(tasks);
  Settle(tasks);
  Check(pair.hub.Live("harbor", "Harbor 1") && b.Is("harbor", "Harbor 1") && b.Is("dock", "Dock") && a.Marker().has_value() && b.Marker().has_value(), "quiet: in step");
  const std::optional<sync::ThemeMarker> a_marker = a.Marker();
  const std::optional<sync::ThemeMarker> b_marker = b.Marker();
  const std::string a_themes = Snapshot(a.Themes());
  const std::string b_themes = Snapshot(b.Themes());
  const int looks = a.looks;
  for (int i = 0; i < 3; ++i) {
    a.host->Look();
    b.host->Look();
    Settle(tasks);
  }
  Check(a.looks > looks, "quiet: passes were made");
  Check(a.Marker() == a_marker && b.Marker() == b_marker && Snapshot(a.Themes()) == a_themes && Snapshot(b.Themes()) == b_themes, "quiet: the markers and the themes folders are as they were");
  Check(a.Memory().marker == *a_marker && b.Memory().marker == *b_marker, "quiet: and so are the notes' markers");
}

// ---- What the review of the sixth round found (docs/plans/v0.2/sync-phase-1.md PR 3, "the seventh round") ----

// Finding 1: a take recorded for the notes' folder is not finished in an older copy of that folder (the same id, a lower generation) on the plan either, as it is not on a
// switch-off: the copy is another folder, and it has not been renewed. The half-replaced theme in it is not put back (the plan reads it as a folder that was replaced).
void OlderCopyIsNotPutBackOnThePlan(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Pair pair(root);
  Computer& a = pair.a;
  a.Save("x", "Old");
  Settle(tasks);
  Check(pair.b.Is("x", "Old") && a.Memory().on && a.Marker().has_value(), "older copy, plan: in step");
  const sync::ThemeMarker own = *a.Marker();
  const base::FilePath light_new = a.Folder("x").AppendASCII("light.mode.sync-new");
  const std::string backup = "20990101-000000-000";
  a.host.reset();
  CHECK(base::CreateDirectory(a.BackupFolder("x").AppendASCII(backup)));
  CHECK(base::WriteFile(a.BackupFolder("x").AppendASCII(backup).AppendASCII("crescent.toml"), Toml("Old")));
  sync::ThemeMemory memory = a.Memory();
  memory.taking["x"] = sync::ThemeTaking{sync::ThemeHash(crypto, Content("Old")), sync::ThemeHash(crypto, Content("New", true)), backup};
  CHECK(base::WriteFile(a.memory, sync::WriteThemeMemory(memory)));
  a.Save("x", "New");  // as a crash between the two renames of a take of {New, light.mode} leaves it
  CHECK(base::WriteFile(light_new, ""));
  CHECK(base::WriteFile(a.Themes().AppendASCII(sync::kThemeMarkerName), sync::FormatThemeMarker(sync::ThemeMarker{own.folder, own.generation - 1})));  // a copy of the folder
  a.Start();
  Settle(tasks);
  Settle(tasks);
  Check(a.Is("x", "New"), "older copy, plan: the copy is not put back by a take that was recorded for the folder it is a copy of");
}

// Finding 2: the base moves with no file written and no command acknowledged (both computers hold the same version, which the plan's step "none" records), and the pass is
// cancelled while its final save waits. The notes are saved with the base, and the marker is renewed for it first: left at the old marker, a copy of the folder from before the
// pass would read as current beside the new base.
void BaseMovedWithNothingWrittenRenewsTheMarker(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Hub hub;
  Computer a(&hub, root.AppendASCII("a"));
  a.account = "acct-a";
  a.place.on = true;
  a.Save("x", "V1");
  a.Start();
  Computer j(&hub, root.AppendASCII("j"));
  j.manual = base::MakeRefCounted<base::TestSimpleTaskRunner>();
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Start();
  Pump(tasks, j, base::Seconds(215));
  Check(j.Is("x", "V1") && j.Memory().on && j.Marker().has_value() && !j.host->busy() && !j.manual->HasPendingTask(), "base moved: in step, and nothing under way");
  const sync::ThemeMarker before = *j.Marker();
  j.host.reset();
  a.Save("x", "V2");
  a.host->Look();
  Settle(tasks);
  Check(hub.Live("x", "V2"), "base moved: the other computer published a newer version");
  j.Save("x", "V2");  // the same version, here: the notes still say V1
  CHECK(j.Memory().base.count("x") == 1 && j.Memory().base.at("x").hash == sync::ThemeHash(crypto, Content("V1")));
  j.Start();
  // Every pass is cancelled once its plan has run, while its final save waits for the file sequence: the pass that has the step "none" for x saves the base at V2.
  bool moved = false;
  int cancelled = 0;
  for (int cycle = 0; cycle < 12 && !moved; ++cycle) {
    for (int i = 0; i < 1200 && !(j.host->busy() && j.manual->HasPendingTask()); ++i) tasks.FastForwardBy(base::Milliseconds(50));
    if (!(j.host->busy() && j.manual->HasPendingTask())) break;
    j.manual->RunPendingTasks();                    // the plan
    tasks.FastForwardBy(base::Milliseconds(100));  // its answer is heard: the pass waits for its final save
    if (j.host->busy() && j.manual->HasPendingTask()) {
      j.account = "acct-b";
      j.host->PartyMayHaveChanged();  // the pass is cancelled
      j.account = "acct-a";
      ++cancelled;
    }
    j.manual->RunPendingTasks();  // the final save
    tasks.FastForwardBy(base::Milliseconds(100));
    const sync::ThemeMemory notes = j.Memory();
    moved = notes.base.count("x") == 1 && notes.base.at("x").hash == sync::ThemeHash(crypto, Content("V2"));
  }
  Check(cancelled > 0 && moved, "base moved: a cancelled pass saved the base at the version both computers hold");
  const std::optional<sync::ThemeMarker> after = j.Marker();
  Check(after && after->folder == before.folder && after->generation > before.generation && j.Memory().marker == *after,
        "base moved: and the marker was renewed for it, in the folder and in the notes");
  Check(j.Is("x", "V2"), "base moved: no file of the theme was written");
}

// Finding 3: a themes folder that is a link says nothing of what is in it, as one that cannot be looked at says nothing: the record of an interrupted take or download stays, and no
// version is told (the base does not move).
void LinkedThemesFolderKeepsTheTakeRecord(const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Hub hub;
  Computer a(&hub, root);
  const base::FilePath real = root.AppendASCII("real-themes");
  CHECK(base::CreateDirectory(real.AppendASCII("x")));
  CHECK(base::WriteFile(real.AppendASCII("x").AppendASCII("crescent.toml"), Toml("New")));
  CHECK(base::CreateSymbolicLink(real, a.Themes()));
  const std::string old_hash = sync::ThemeHash(crypto, Content("Old"));
  const std::string new_hash = sync::ThemeHash(crypto, Content("New"));
  std::string version = "unset";
  Check(!crescent::FinishInterruptedTake(a.config, crypto, "x", sync::ThemeTaking{old_hash, new_hash, "20990101-000000-000"}, base::Time::Now(), &version) && version.empty(),
        "linked: a take is not finished, and no version is told");
  version = "unset";
  Check(!crescent::FinishInterruptedTake(a.config, crypto, "x", sync::ThemeTaking{old_hash, new_hash, std::string()}, base::Time::Now(), &version) && version.empty(),
        "linked: a download's record is not finished either");
  Check(a.Is("x", "New"), "linked: and nothing was changed");
}

// Finding 5: the removal looks at its cancel flag again right before the folder is moved: before_change reads the marker and writes two files, and a cancel that comes while it
// does still keeps the folder where it was.
void CancelDuringTheNotesStopsARemoval(const base::FilePath& root) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  Hub hub;
  Computer a(&hub, root);
  a.Save("y", "Y");
  const std::string expected = sync::ThemeHash(crypto, Content("Y"));
  std::atomic<bool> cancel(false);
  int asked = 0;
  Check(crescent::RemoveTheme(a.config, crypto, "y", expected, base::Time::Now(), &cancel,
                              [&]() {
                                ++asked;
                                cancel.store(true);
                                return true;
                              }) == ThemeWrite::kFailed,
        "remove: a cancel that came while the record was written stops the removal");
  Check(asked == 1 && a.Is("y", "Y") && a.BackupNames("y").empty(), "remove: the record was asked for, and the folder is where it was, with nothing copied");
  std::atomic<bool> quiet(false);
  Check(crescent::RemoveTheme(a.config, crypto, "y", expected, base::Time::Now(), &quiet) == ThemeWrite::kDone && !a.Has("y") && a.Kept("y", "Y"), "remove: and without a cancel it is removed");
}

// Finding 6: the marker is renewed (the folder is known) and the notes cannot be saved with it: the problem shown is the notes', not the folder's, whether the pass is a look or a
// switch-off.
void NotesProblemStaysAfterTheMarkerWasRenewed(base::test::TaskEnvironment& tasks, const base::FilePath& root, bool off) {
  sync::providers::OpenSslCrypto provider;
  const sync::Crypto crypto(provider.table());
  const std::string label = off ? "notes problem, off: " : "notes problem, on: ";
  Pair pair(root);
  Computer& a = pair.a;
  a.Save("x", "Old");
  Settle(tasks);
  Check(pair.b.Is("x", "Old") && a.Memory().on && a.Marker().has_value(), label + "in step");
  const base::FilePath notes_folder = a.config.DirName();
  a.host.reset();
  sync::ThemeMemory memory = a.Memory();
  memory.taking["x"] = sync::ThemeTaking{sync::ThemeHash(crypto, Content("Old")), sync::ThemeHash(crypto, Content("New")), "20990101-000000-000"};
  CHECK(base::WriteFile(a.memory, sync::WriteThemeMemory(memory)));
  a.place.on = !off;
  SetMode(notes_folder, 0500);  // the notes cannot be written; the themes folder (inside the config folder) can
  a.Start();
  Settle(tasks);
  SetMode(notes_folder, 0700);
  Check(HasProblem(a, "can't save its sync notes"), label + "the problem is that the notes cannot be saved");
  Check(!HasProblem(a, "the themes folder is a link"), label + "and it is not said to be the themes folder's");
}
#endif

// The Move (docs/plans/v0.2/sync-phase-1.md 4.2 and 5.1): this computer's themes sync with another account's Hub after the question. Both sides end with the union; a theme that
// has the same name and different content on the two sides is left alone on both; nothing is deleted in either vault, nothing is replaced here, no backup is made.
void MoveTheThemes(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h2;
  Computer other(&h2, root.AppendASCII("other"));  // B's own Hub computer
  other.account = "acct-b";
  other.place.on = true;
  other.Save("reef", "Reef of B");
  other.Save("tide", "Tide of B");
  other.Save("same", "Same");
  other.Start();
  Computer j(&h1, root.AppendASCII("j"));  // joined to A's Hub
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("harbor", "Harbor");
  j.Save("paper", "Paper");
  j.Save("tide", "Tide of A");
  j.Save("same", "Same");
  j.Start();
  Settle(tasks);
  Check(h1.Live("harbor", "Harbor") && h1.Live("paper", "Paper") && h1.Live("tide", "Tide of A") && h1.Live("same", "Same"), "A's computer has synced with A's Hub");
  Check(h2.Live("reef", "Reef of B") && h2.Live("tide", "Tide of B") && h2.Live("same", "Same"), "B's computer has synced with B's Hub");

  // B signs in: this computer's pairing is with B's Hub, and it is paused.
  j.account = "acct-b";
  j.Repoint(&h2);
  j.asked.clear();
  Settle(tasks);
  const sync::ConfigOwner first_owner{"acct-a", h1.Vault()};
  Check(j.host->view().link == sync::ConfigLinkState::kOther && j.link.owner == first_owner, "paused: the themes sync with A");
  Check(j.host->view().party_account == "acct-b" && j.host->view().party_vault == h2.Vault(), "and the view names the party in use: B's account and Hub");
  Check(!j.Has("reef") && !h2.Has("harbor") && j.asked["themeRecords"] == 0 && j.asked["command"] == 0, "nothing has moved");

  const std::string h1_before = h1.hub->CallText("themeRecords", "{}");
  const std::string tide_here = Snapshot(j.Folder("tide"));
  const int writes = j.link_writes;
  j.asked.clear();
  // Pressing `Sync` for the party the dialog named.
  const sync::ConfigParty named{"acct-b", h2.Vault()};
  Check(Move(tasks, j, named) == ThemeSyncHost::MoveResult::kMoved, "the Move takes");
  Check(j.link_writes == writes + 1 && j.link.owner == sync::ConfigOwner{"acct-b", h2.Vault()}, "the owner is now B's account and Hub, written once");
  Check(j.link.owner.account.find('@') == std::string::npos, "an account id, never an email");
  Check(j.disk_link.kind == sync::ConfigOwnerRead::Kind::kPresent && j.disk_link.owner == j.link.owner, "and it is on the disk, not in memory only");
  // The Move asked for a pass at once, as part of its own completion: no mock time has passed, so no poll or timer can be what asked.
  Check(j.asked["status"] > 0, "a pass was asked for at once");
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kSame && j.Memory().on && j.Memory().vault == h2.Vault(), "it runs, with a memory of B's Hub");
  Check(j.asked["themeRecords"] > 0 && j.asked["command"] > 0, "and it asked for a pass, and sent");

  // The union.
  Check(h2.Live("harbor", "Harbor") && h2.Live("paper", "Paper") && h2.Live("reef", "Reef of B"), "B's Hub holds this computer's themes and its own");
  Check(j.Is("reef", "Reef of B") && j.Synced("reef") && j.Is("harbor", "Harbor") && j.Synced("harbor") && j.Is("paper", "Paper"), "this computer holds B's theme and its own");
  Check(other.Is("harbor", "Harbor") && other.Is("paper", "Paper") && other.Is("reef", "Reef of B"), "and B's own computer received this computer's themes");
  Check(j.Synced("same") && j.Reason("same").empty(), "a theme the same on both sides is in step");
  // The same name, a different theme: left alone on both sides.
  Check(j.Is("tide", "Tide of A") && h2.Live("tide", "Tide of B") && other.Is("tide", "Tide of B") && Snapshot(j.Folder("tide")) == tide_here, "a theme with the same name and other content is left alone on both");
  Check(j.Reason("tide") == "DIFFERENT_THEME" && !j.Synced("tide"), "and says so");
  // Nothing is deleted anywhere, nothing is replaced, no copy is made.
  for (const std::string id : {"harbor", "paper", "tide", "same", "reef"}) {
    Check(!h1.Deleted(id) && !h2.Deleted(id), "no theme is deleted in either vault: " + id);
  }
  Check(h1.hub->CallText("themeRecords", "{}") == h1_before, "A's Hub is untouched");
  Check(!base::PathExists(j.config.AppendASCII("theme-backups")) && !base::PathExists(other.config.AppendASCII("theme-backups")), "no backup is made on either computer");

  // Nothing is deleted by the passes that follow either, and a deletion made now travels as usual.
  Settle(tasks);
  Check(j.Is("harbor", "Harbor") && h2.Live("harbor", "Harbor") && !h2.Deleted("harbor") && !h2.Deleted("reef"), "later passes delete nothing");
  j.Remove("paper");
  Settle(tasks);
  Check(h2.Deleted("paper") && !h1.Deleted("paper"), "a theme removed after the first passes is deleted in the vault in use, not in the one left");

  // The first Hub again: the question the other way, with nothing moved.
  j.account = "acct-a";
  j.Repoint(&h1);
  j.asked.clear();
  const std::string folder_before = Snapshot(j.config);
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kOther && j.link.owner == sync::ConfigOwner{"acct-b", h2.Vault()}, "back on A's Hub: paused, the themes sync with B");
  Check(j.host->view().owner_account == "acct-b" && j.host->view().party_account == "acct-a" && j.host->view().party_vault == h1.Vault(), "the question is the other way round");
  Check(j.asked["themeRecords"] == 0 && j.asked["command"] == 0 && !h1.Has("reef") && Snapshot(j.config) == folder_before, "and nothing is sent or changed");
  const int moved_back = j.link_writes;
  Check(Move(tasks, j, sync::ConfigParty{"acct-a", h1.Vault()}) == ThemeSyncHost::MoveResult::kMoved && j.link_writes == moved_back + 1, "moving back works the same way");
  Settle(tasks);
  Check(h1.Live("reef", "Reef of B") && h1.Live("harbor", "Harbor") && !h1.Deleted("harbor") && !h1.Deleted("reef"), "A's Hub gets B's theme too, and loses nothing");
  Check(!base::PathExists(j.config.AppendASCII("theme-backups")), "still no backup");
}

// "Sync my customizations" alone (Place::link_on, docs/plans/v0.2/entry-sync.md): this host keeps the account link for it, and touches no theme. The link is adopted, refreshed, paused and
// moved as with the themes switch; no theme is asked for, sent, written, or remembered as in step.
void OnlyTheLink(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h2;
  Computer other(&h1, root.AppendASCII("other"));
  other.account = "acct-a";
  other.place.on = true;
  other.Save("reef", "Reef");
  other.Start();
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.Save("harbor", "Harbor");
  j.Start();
  Settle(tasks);
  Check(j.link.kind == sync::ConfigOwnerRead::Kind::kAbsent && j.asked.empty() && !j.host->view().link_on, "both switches off: no link is made and nothing is asked");

  auto no_themes = [&](const std::string& when) {
    Check(j.asked["themeRecords"] == 0 && j.asked["command"] == 0 && j.asked["flush"] == 0 && !j.Has("reef") && !h1.Has("harbor") && !h2.Has("harbor") && !j.Marker() && j.host->view().standings.empty() &&
              !j.host->view().on,
          when + ": no theme is asked for, sent, written or shown");
  };
  j.place.link_on = true;
  j.host->Look();
  Settle(tasks);
  Check(j.link.owner == sync::ConfigOwner{"acct-a", h1.Vault()} && j.link_writes == 1, "customizations on: the link is adopted");
  Check(j.host->view().link_on && j.host->view().available && j.host->view().link == sync::ConfigLinkState::kSame && j.host->view().problem.empty(), "and judged");
  no_themes("adopted");
  int changes = 0;
  const base::CallbackListSubscription heard = j.host->Subscribe(base::BindRepeating([](int* count) { ++*count; }, &changes));
  j.asked.clear();
  Settle(tasks);
  Check(j.asked["status"] >= 3 && changes == 0, "it is judged again every half minute, and Settings is not drawn anew for that: " + std::to_string(changes));

  // Another account's Hub: paused, with the question, and the Move.
  j.account = "acct-b";
  j.Repoint(&h2);
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kOther && j.host->view().link_on && j.host->view().owner_account == "acct-a" && j.host->view().party_vault == h2.Vault(), "on another account's Hub it is paused");
  no_themes("paused");
  Check(Move(tasks, j, sync::ConfigParty{"acct-b", h2.Vault()}) == ThemeSyncHost::MoveResult::kMoved, "the Move takes with this switch alone");
  Settle(tasks);
  Check(j.disk_link.owner == sync::ConfigOwner{"acct-b", h2.Vault()} && j.host->view().link == sync::ConfigLinkState::kSame, "and the new link is in force");
  no_themes("moved");

  // The themes switch goes off while a pass of the themes is at work, and nobody has looked since: the other switch does not carry that pass on.
  Computer second(&h2, root.AppendASCII("second"));
  second.account = "acct-b";
  second.place.on = true;
  second.Save("reef", "Reef");
  second.Start();
  Settle(tasks);
  j.on_records = base::BindOnce([](Computer* computer) { computer->place.on = false; }, base::Unretained(&j));
  j.Switch(true);
  base::RunLoop().RunUntilIdle();
  Check(h2.Has("reef") && !j.on_records && !j.Has("reef"), "a pass of the themes ends with their switch");

  // The themes switch comes on beside it, and goes off again.
  j.Switch(true);
  Settle(tasks);
  Check(j.host->view().on && h2.Live("harbor", "Harbor") && j.Synced("harbor"), "with the themes switch on the themes sync");
  j.Switch(false);
  j.host->Look();
  j.asked.clear();
  Settle(tasks);
  Check(!j.host->view().on && j.host->view().link_on && j.host->view().link == sync::ConfigLinkState::kSame && j.host->view().standings.empty() && !j.Memory().on, "off: the themes stop, and their notes say so");
  j.Save("harbor", "Harbor 2");
  Settle(tasks);
  Check(j.asked["status"] > 0 && j.asked["themeRecords"] == 0 && j.asked["command"] == 0 && h2.Live("harbor", "Harbor"), "the link is still judged, and no theme leaves");
  j.place.link_on = false;
  j.host->Look();
  Settle(tasks);
  j.asked.clear();
  Settle(tasks);
  Check(j.asked.empty() && !j.host->view().link_on, "both off: nothing is asked any more");
}

// Looks that come while the link is being adopted (a file of the config folder was saved, an answer of the Hub) do not end that pass.
void OnlyTheLinkWhileLookedAt(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub hub;
  Computer j(&hub, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.link_on = true;
  j.manual = base::MakeRefCounted<base::TestSimpleTaskRunner>();
  j.Start();
  for (int i = 0; i < 10 && j.link.kind == sync::ConfigOwnerRead::Kind::kAbsent; ++i) {
    for (int step = 0; step < 100 && !j.manual->HasPendingTask(); ++step) tasks.FastForwardBy(base::Milliseconds(50));
    Check(j.manual->HasPendingTask(), "the pass waits for its file task");
    j.host->Look();
    j.manual->RunPendingTasks();
    base::RunLoop().RunUntilIdle();
  }
  Check(j.link.owner == sync::ConfigOwner{"acct-a", hub.Vault()} && j.asked["status"] <= 3, "the link is adopted all the same: " + std::to_string(j.asked["status"]));
}

// A Move that the disk does not confirm pauses this switch too.
void OnlyTheLinkUnconfirmed(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h2;
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.link_on = true;
  j.Start();
  Settle(tasks);
  j.account = "acct-b";
  j.Repoint(&h2);
  Settle(tasks);
  j.link_disk_lost = true;
  Check(Move(tasks, j, sync::ConfigParty{"acct-b", h2.Vault()}) == ThemeSyncHost::MoveResult::kNotStored, "the disk does not hold the new owner");
  Settle(tasks);
  Check(j.host->view().move_unconfirmed && j.host->MoveBlocks() && j.host->view().link != sync::ConfigLinkState::kSame, "and that is said, and holds what looks at the link");
}

// The party changes under the dialog: nothing is written, and the card is drawn again (the caller's part).
void MoveForAChangedParty(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h2, h3;
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("harbor", "Harbor");
  j.Start();
  Settle(tasks);
  j.account = "acct-b";
  j.Repoint(&h2);
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kOther, "paused on B's Hub");
  const sync::ConfigParty named{"acct-b", h2.Vault()};
  const sync::ConfigOwner owner = j.link.owner;
  const int writes = j.link_writes;
  const std::string folder = Snapshot(j.config);

  // The pairing is A's again before `Sync` is pressed, and no pass has seen it yet (the view still says B).
  j.account = "acct-a";
  j.Repoint(&h1);
  j.asked.clear();
  Check(Move(tasks, j, named) == ThemeSyncHost::MoveResult::kPartyChanged, "A's pairing is open again: not the party the dialog named");
  Check(j.link_writes == writes && j.link.owner == owner && j.asked["themeRecords"] == 0 && j.asked["command"] == 0 && Snapshot(j.config) == folder, "nothing is written or sent");
  // Another account's Hub, another vault (a third party).
  j.account = "acct-c";
  j.Repoint(&h3);
  Check(Move(tasks, j, named) == ThemeSyncHost::MoveResult::kPartyChanged && j.link_writes == writes && j.link.owner == owner, "a third account's Hub: nothing is written");
  // The same account on another vault than the one named.
  j.account = "acct-b";
  Check(Move(tasks, j, named) == ThemeSyncHost::MoveResult::kPartyChanged && j.link_writes == writes && j.link.owner == owner, "the right account, another vault: nothing is written");
  // A dialog that named a party the host never judged.
  j.account = "acct-b";
  j.Repoint(&h2);
  Check(Move(tasks, j, sync::ConfigParty{"acct-b", "not-a-vault"}) == ThemeSyncHost::MoveResult::kPartyChanged && j.link_writes == writes, "a vault the host never saw: nothing is written");
  // A link that cannot be stored: nothing changes, and it is reported. Theme sync stays paused for the rest of this run: no question again, no second try.
  j.link_write_fails = true;
  j.asked.clear();
  Check(Move(tasks, j, named) == ThemeSyncHost::MoveResult::kNotStored && j.link_writes == writes && j.link.owner == owner, "an owner that does not take is not a Move");
  j.link_write_fails = false;
  Settle(tasks);
  Check(j.host->view().move_unconfirmed && j.host->view().link == sync::ConfigLinkState::kUnknown && !h2.Has("harbor") && j.asked["themeRecords"] == 0 && j.asked["command"] == 0,
        "and it stays paused for the run, with nothing to press");
  Check(Move(tasks, j, named) == ThemeSyncHost::MoveResult::kPartyChanged && j.link_writes == writes && j.durable_writes == 1, "a second try writes nothing");
  // The next start judges the owner the disk has.
  j.Reboot();
  // A card that is not paused has nothing to move.
  j.account = "acct-a";
  j.Repoint(&h1);
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kSame, "A again: it runs");
  Check(Move(tasks, j, named) == ThemeSyncHost::MoveResult::kPartyChanged && j.link_writes == writes, "when the pause has gone, an old dialog moves nothing");
  Check(Move(tasks, j, sync::ConfigParty{"acct-a", h1.Vault()}) == ThemeSyncHost::MoveResult::kPartyChanged && j.link_writes == writes,
        "not even for the party in use: there is no question");
}

// A theme removed during the pause is not deleted by the Move: the same Hub, another account that claims it (both accounts known, so it is asked, not guessed). The memory here
// is of this very vault, so nothing resets it; what holds the deletion is the pause's own hold on every remembered theme.
void MoveWithAThemeRemovedMeanwhile(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1;
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("harbor", "Harbor");
  j.Save("paper", "Paper");
  j.Start();
  Settle(tasks);
  Check(h1.Live("harbor", "Harbor") && h1.Live("paper", "Paper") && j.Memory().vault == h1.Vault() && j.Memory().base.count("paper"), "synced, and the memory knows the paper theme");
  j.account = "acct-b";
  j.host->Look();
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kOther && j.host->view().party_vault == h1.Vault(), "the same Hub under another account: asked");
  j.Remove("paper");  // while paused
  Settle(tasks);
  Check(!j.Has("paper") && h1.Live("paper", "Paper"), "paused: nothing is sent, the vault still has it");
  Check(Move(tasks, j, sync::ConfigParty{"acct-b", h1.Vault()}) == ThemeSyncHost::MoveResult::kMoved, "the Move takes");
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kSame && j.link.owner == sync::ConfigOwner{"acct-b", h1.Vault()}, "it runs under the new owner");
  Check(j.Is("paper", "Paper") && h1.Live("paper", "Paper") && !h1.Deleted("paper") && !h1.Deleted("harbor"), "the theme removed meanwhile comes back, and nothing is deleted");
  Check(!base::PathExists(j.config.AppendASCII("theme-backups")), "and no backup is made");
  j.Remove("paper");
  Settle(tasks);
  Check(h1.Deleted("paper"), "a removal after the first pass travels as usual");
}

// Finding 1 of the review: an owner that never reached the disk must not send the new party's themes to the old vault. The Move takes nothing in and sends nothing until the
// disk holds the new owner; a disk that does not say so leaves the old owner, the folder, the notes and both vaults as they were, and the question stays.
void MoveLostWithTheDisk(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h2;
  Computer other(&h2, root.AppendASCII("other"));  // B's own Hub computer
  other.account = "acct-b";
  other.place.on = true;
  other.Save("reef", "Reef of B");
  other.Start();
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("harbor", "Harbor");
  j.Start();
  Settle(tasks);
  Check(h1.Live("harbor", "Harbor") && h2.Live("reef", "Reef of B") && j.disk_link.owner == sync::ConfigOwner{"acct-a", h1.Vault()}, "A's computer is in step, and its link is on the disk");
  j.account = "acct-b";
  j.Repoint(&h2);
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kOther, "paused on B's Hub");
  j.StartKeeper("Harbor Mac");
  Settle(tasks);
  const sync::ConfigOwner first_owner = j.link.owner;
  const std::string folder = Snapshot(j.config);
  const std::string notes = Notes(j);

  // 1. The write never reaches the disk (a crash, a full disk): not a Move. The value in memory STAYS the new owner (nothing is put back), the disk has the old one, and the
  // host runs nothing on either for the rest of this run.
  j.link_disk_lost = true;
  j.asked.clear();
  const int dev_before = j.dev_commands;
  const sync::ConfigParty named{"acct-b", h2.Vault()};
  const int writes_before = j.link_writes;
  Check(Move(tasks, j, named) == ThemeSyncHost::MoveResult::kNotStored, "an owner the disk does not hold is not a Move");
  Settle(tasks);
  Check(j.durable_writes == 1 && j.link.owner == sync::ConfigOwner{"acct-b", h2.Vault()} && j.disk_link.owner == first_owner, "in memory the new owner, on the disk the old one");
  Check(j.host->view().move_unconfirmed && j.host->view().link == sync::ConfigLinkState::kUnknown, "and the host is paused for the run, whatever the link reads");
  Check(j.asked["themeRecords"] == 0 && j.asked["command"] == 0 && !j.Has("reef") && Snapshot(j.config) == folder && Notes(j) == ForgottenNotes(notes) && j.Memory().vault == h1.Vault() && j.Memory().base.empty(),
        "nothing of B's was taken in, nothing was sent, and the notes still name A's vault, with no common ground in them");
  // Minutes pass, looks come, the switch is turned off and on again: still nothing.
  for (int i = 0; i < 5; ++i) {
    j.host->Look();
    Settle(tasks);
  }
  j.Switch(false);
  Settle(tasks);
  j.Switch(true);
  Settle(tasks);
  Check(j.host->view().move_unconfirmed && j.asked["themeRecords"] == 0 && j.asked["command"] == 0 && j.dev_commands == dev_before && j.link_writes == writes_before + 1 && !j.Has("reef") &&
            Snapshot(j.config) == folder,
        "the run stays paused: nothing asked, taken, sent or adopted, and no computer record is published");
  Check(!h2.Has("harbor") && !h1.Deleted("harbor") && !h1.Has("reef"), "and neither vault holds anything of the other's");
  // 2. The restart that follows, with A open again: whatever the lost write was, B's theme is not sent to A.
  j.Reboot();
  j.account = "acct-a";
  j.Repoint(&h1);
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kSame && j.link.owner == first_owner && !j.host->view().move_unconfirmed, "A open again after a restart: it runs under the owner the disk had");
  Check(!h1.Has("reef") && !j.Has("reef"), "and B's theme is nowhere near A's vault");

  // 3. While the disk's word is awaited, nothing starts: not the pref observer's look, not a poll, not a pass that began before the Move.
  Hub h3, h4;
  Computer other2(&h4, root.AppendASCII("other2"));
  other2.account = "acct-d";
  other2.place.on = true;
  other2.Save("coral", "Coral of D");
  other2.Start();
  Computer k(&h3, root.AppendASCII("k"));
  k.Join();
  k.account = "acct-c";
  k.place.on = true;
  k.Save("pier", "Pier");
  k.Start();
  Settle(tasks);
  k.account = "acct-d";
  k.Repoint(&h4);
  Settle(tasks);
  Check(k.host->view().link == sync::ConfigLinkState::kOther, "a second computer, paused on D's Hub");
  const std::string pier_folder = Snapshot(k.config);
  k.hold_status = true;
  k.host->Look();  // a pass begins: its status answer is on its way
  tasks.RunUntilIdle();
  k.hold_status = false;
  k.hold_commit = true;
  k.asked.clear();
  std::optional<ThemeSyncHost::MoveResult> result;
  const sync::ConfigParty named_d{"acct-d", h4.Vault()};
  k.host->MoveToParty(named_d, base::BindOnce([](std::optional<ThemeSyncHost::MoveResult>* out, ThemeSyncHost::MoveResult answered) { *out = answered; }, &result));
  tasks.RunUntilIdle();
  Check(!result && k.link.owner == sync::ConfigOwner{"acct-d", h4.Vault()}, "in memory the new owner is set, and the Move waits for the disk");
  k.Answer();  // the status answer of the pass that began before the Move arrives: it is bound, and reads the owner in memory at the gate
  tasks.RunUntilIdle();
  k.host->Look();
  Settle(tasks);  // minutes pass
  Check(!result && k.asked["status"] == 0 && k.asked["themeRecords"] == 0 && k.asked["command"] == 0 && Snapshot(k.config) == pier_folder && !k.Has("coral") && !h4.Has("pier"),
        "no pass starts, and nothing is asked for, taken or sent, while the disk has not answered");
  k.Commit();
  tasks.RunUntilIdle();
  Check(result == ThemeSyncHost::MoveResult::kMoved && k.disk_link.owner == sync::ConfigOwner{"acct-d", h4.Vault()}, "the disk answered: the Move is made");
  Settle(tasks);
  Check(k.Is("coral", "Coral of D") && h4.Live("pier", "Pier") && !h3.Has("coral"), "and then the union forms, on D's Hub only");
}

sync::ConfigOwnerRead ConfigOwnerReadOf(const sync::ConfigOwner& owner) {
  sync::ConfigOwnerRead read;
  read.kind = sync::ConfigOwnerRead::Kind::kPresent;
  read.owner = owner;
  return read;
}

// Findings 1 to 3 of the second review: whatever the in-memory link reads after a Move the disk did not confirm, nothing runs on it for the rest of the run. `outcome` is what the store
// holds in memory afterwards: 0 the new owner (the commit failed, or the file read back wrong), 1 the old owner, 2 nothing (a link that had nothing to restore), 3 a value that cannot
// be read (a store that did not start). `malformed_no_notes`: the link was a malformed one and this computer has no notes (finding 1); otherwise it was another account's owner.
// `landed`: the file held the new owner after all (a lost answer, not a lost write), so the next start finds the Move made.
void MoveUnconfirmedRunsNothing(base::test::TaskEnvironment& tasks, const base::FilePath& root, bool malformed_no_notes, int outcome, bool landed) {
  Hub h1, h2;
  Computer other(&h2, root.AppendASCII("other"));  // B's own Hub computer
  other.account = "acct-b";
  other.place.on = true;
  other.Save("reef", "Reef of B");
  other.Start();
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("harbor", "Harbor");
  if (malformed_no_notes) {
    j.link.kind = sync::ConfigOwnerRead::Kind::kUnreadable;
    j.disk_link = j.link;
    j.account = "acct-b";
    j.Repoint(&h2);
  }
  j.Start();
  Settle(tasks);
  if (!malformed_no_notes) {
    Check(h1.Live("harbor", "Harbor"), "A's computer is in step");
    j.account = "acct-b";
    j.Repoint(&h2);
    Settle(tasks);
  }
  Check(j.host->view().link == (malformed_no_notes ? sync::ConfigLinkState::kUnknown : sync::ConfigLinkState::kOther), "paused before the Move");
  j.StartKeeper("Harbor Mac");
  Settle(tasks);
  Check(!h2.Has("harbor") && !j.Has("reef"), "nothing moved yet");
  const sync::ConfigOwnerRead before = j.link;
  const std::string folder = Snapshot(j.config);
  const std::string notes = Notes(j);
  const std::string h1_records = h1.hub->CallText("themeRecords", "{}");
  const std::string h2_records = h2.hub->CallText("themeRecords", "{}");
  const sync::ConfigOwner moved{"acct-b", h2.Vault()};
  j.link_disk_lost = true;
  if (outcome == 1) j.link_after_unconfirmed = before;
  if (outcome == 2) j.link_after_unconfirmed = sync::ConfigOwnerRead();
  if (outcome == 3) {
    sync::ConfigOwnerRead unreadable;
    unreadable.kind = sync::ConfigOwnerRead::Kind::kUnreadable;
    j.link_after_unconfirmed = unreadable;
  }
  const std::string what = std::string(malformed_no_notes ? "malformed, no notes" : "another account's owner") + ", store holds " + std::to_string(outcome) + (landed ? ", landed" : "");
  j.asked.clear();
  const int dev_before = j.dev_commands;
  const int writes = j.link_writes;
  Check(Move(tasks, j, sync::ConfigParty{"acct-b", h2.Vault()}) == ThemeSyncHost::MoveResult::kNotStored, "the disk did not confirm: not a Move (" + what + ")");
  for (int i = 0; i < 5; ++i) {
    j.host->Look();
    Settle(tasks);
  }
  Check(Notes(j) == ForgottenNotes(notes) && j.Memory().base.empty(), "the notes are as they were, with no common ground in them (" + what + ")");
  j.Switch(false);
  Settle(tasks);
  j.Switch(true);
  Settle(tasks);
  Check(j.link_writes == writes + 1, "no owner was adopted or refreshed over it: the Move's write is the only one (" + what + ")");
  Check(j.asked["themeRecords"] == 0 && j.asked["command"] == 0 && j.dev_commands == dev_before, "no record was asked for and nothing was sent, no computer record either (" + what + ")");
  Check(!j.Has("reef") && Snapshot(j.config) == folder, "nothing of B's was taken in, and the folder is as it was (" + what + ")");
  Check(!h2.Has("harbor") && h2.hub->CallText("themeRecords", "{}") == h2_records && h1.hub->CallText("themeRecords", "{}") == h1_records, "neither vault changed (" + what + ")");
  Check(j.host->view().move_unconfirmed && j.host->view().link == sync::ConfigLinkState::kUnknown && j.host->view().ask_delete.empty(), "the view says so, with no question left (" + what + ")");
  Check(j.disk_link == before, "the disk still has what it had (" + what + ")");

  // The next start judges the owner the disk has.
  if (landed) j.disk_link = ConfigOwnerReadOf(moved);
  j.asked.clear();
  j.Reboot();
  Settle(tasks);
  if (landed) {
    Check(j.host->view().link == sync::ConfigLinkState::kSame && !j.host->view().move_unconfirmed, "after a restart the owner on the disk is B's: the Move took effect (" + what + ")");
    Check(h2.Live("harbor", "Harbor") && j.Is("reef", "Reef of B") && !h1.Deleted("harbor") && !h2.Deleted("reef") && !h2.Deleted("harbor"), "and both sides end with the union, nothing deleted (" + what + ")");
    Check(!base::PathExists(j.config.AppendASCII("theme-backups")), "and no backup was made (" + what + ")");
  } else {
    Check(j.host->view().link == (malformed_no_notes ? sync::ConfigLinkState::kUnknown : sync::ConfigLinkState::kOther) && !j.host->view().move_unconfirmed,
          "after a restart the disk's owner is the old one: paused as before, with the question (" + what + ")");
    Check(j.asked["themeRecords"] == 0 && j.asked["command"] == 0 && !j.Has("reef") && !h2.Has("harbor"), "and nothing moved (" + what + ")");
  }
}

// Finding 4 of the second review: a joined computer last pulled the new party's theme, lost its connection, the party changed the theme (`deleted`: removed it; otherwise edited it)
// and the person confirmed the Move. Nothing is planned from the old pull; after a pull that finished after the owner was stored, the theme here is not removed and not replaced.
void MoveWaitsForAFreshPull(base::test::TaskEnvironment& tasks, const base::FilePath& root, bool deleted) {
  Hub h1, h2;
  Computer other(&h2, root.AppendASCII("other"));  // B's own Hub computer
  other.account = "acct-b";
  other.place.on = true;
  other.Save("reef", "Reef of B");
  other.Save("x", "X of B");
  other.Start();
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("harbor", "Harbor");
  j.Start();
  Settle(tasks);
  j.account = "acct-b";
  j.Repoint(&h2);
  j.Save("x", "X of B");  // the same as B's, as a copy brought here by hand or by an earlier pairing
  Settle(tasks);          // the paused passes ask `status`, which pulls: the replica now holds B's records, X among them
  sync::ThemeSyncInput cached;
  Check(sync::ReadThemeRecords(h2.provider.table(), j.joined->Ask("themeRecords", "{}"), &cached) && cached.records["x"].kind == sync::ThemeRecord::Kind::kLive,
        "the replica has pulled B's theme");
  Check(j.host->view().link == sync::ConfigLinkState::kOther && h2.Live("x", "X of B"), "paused on B's Hub");
  // The connection is lost; B changes the theme; the pull is old (the browser still calls it recent, within its sixty seconds).
  j.joined->up = false;
  j.pull_started = base::Time::FromSecondsSinceUnixEpoch(1);
  if (deleted) {
    other.Remove("x");
  } else {
    other.Save("x", "X of B, edited");
  }
  Settle(tasks);
  Check(deleted ? h2.Deleted("x") : h2.Live("x", "X of B, edited"), "B's Hub holds the change");
  const std::string folder = Snapshot(j.config);
  j.asked.clear();
  Check(Move(tasks, j, sync::ConfigParty{"acct-b", h2.Vault()}) == ThemeSyncHost::MoveResult::kMoved, "the Move is confirmed");
  Settle(tasks);
  Check(j.link.owner == sync::ConfigOwner{"acct-b", h2.Vault()}, "the owner is B's");
  Check(j.asked["status"] == 0 && j.asked["themeRecords"] == 0 && j.asked["command"] == 0 && Snapshot(j.config) == folder && !j.host->busy(),
        "nothing is planned, asked, taken in or sent from the old pull: the first pass waits for a pull that finished after the owner was stored");
  Check(j.host->view().link != sync::ConfigLinkState::kOther && j.host->view().link != sync::ConfigLinkState::kUnknown, "and the card does not ask the question again meanwhile");
  // The pull finishes after the Move.
  j.joined->up = true;
  j.pull_started = base::Time::Max();
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kSame, "the pass runs");
  Check(j.Is("x", "X of B") && !base::PathExists(j.config.AppendASCII("theme-backups")), "X here is neither removed nor replaced, and no backup is made");
  if (deleted) {
    Check(h2.Deleted("x") && j.Reason("x") == "DELETED_ELSEWHERE" && !j.Synced("x"), "B's deletion is B's: it stays here, and says it was deleted on another computer");
  } else {
    Check(h2.Live("x", "X of B, edited") && j.Reason("x") == "DIFFERENT_THEME" && !j.Synced("x"), "B's edit is not taken over this copy: each keeps its own");
  }
  Check(j.Is("harbor", "Harbor") && h2.Live("harbor", "Harbor") && h2.Live("reef", "Reef of B") && j.Is("reef", "Reef of B") && !h2.Deleted("reef") && !h2.Deleted("harbor"),
        "the union forms, nothing else is deleted");
}

// Finding 6 of the second review: the link is rewritten by a later Crescent while the dialog is open (the card was drawn from a malformed link, which has the button). The
// fresh read keeps "newer", and the Move writes nothing; a malformed link is still moved.
void MoveDoesNotWriteOverANewerLink(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1;
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("harbor", "Harbor");
  j.link.kind = sync::ConfigOwnerRead::Kind::kUnreadable;  // malformed
  j.disk_link = j.link;
  j.Start();
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kUnknown && !j.host->view().link_newer, "paused on a malformed link, with the button");
  const sync::ConfigParty named{"acct-a", h1.Vault()};
  j.link.newer = true;  // another window's newer Crescent has written `v: 2` since: no look has seen it yet
  j.disk_link = j.link;
  Check(Move(tasks, j, named) == ThemeSyncHost::MoveResult::kPartyChanged, "the dialog's Sync does not write over a link of a newer Crescent");
  Check(j.link_writes == 0 && j.durable_writes == 0 && j.link.kind == sync::ConfigOwnerRead::Kind::kUnreadable && j.link.newer && j.disk_link.newer, "nothing was written, the newer link is as it was");
  j.host->Look();
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kUnknown && j.host->view().link_newer && !j.host->view().move_unconfirmed, "and the card is drawn again as 'written by a newer Crescent'");
  j.link.newer = false;  // a malformed one, as before
  j.disk_link = j.link;
  Check(Move(tasks, j, named) == ThemeSyncHost::MoveResult::kMoved && j.durable_writes == 1, "a malformed link is moved, as before");
}

// Finding 2 of the review: a dialog that outlived the switch, or a Hub that stopped, moves nothing.
void MoveChecksThePlaceNow(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  {
    // The switch is turned off while a pass is busy: the view still says "paused" (Look returns before it clears it), and the dialog is still open.
    Hub h1, h2;
    Computer j(&h1, root.AppendASCII("j"));
    j.Join();
    j.account = "acct-a";
    j.place.on = true;
    j.Save("harbor", "Harbor");
    j.Start();
    Settle(tasks);
    j.account = "acct-b";
    j.Repoint(&h2);
    Settle(tasks);
    Check(j.host->view().link == sync::ConfigLinkState::kOther, "paused on B's Hub");
    const sync::ConfigOwner owner = j.link.owner;
    const int writes = j.link_writes;
    j.hold_status = true;
    j.host->Look();  // a pass begins and is busy
    tasks.RunUntilIdle();
    j.Switch(false);  // the switch goes off while it is busy
    Check(j.host->busy() && j.host->view().link == sync::ConfigLinkState::kOther, "the pass is busy and the view still says paused");
    Check(Move(tasks, j, sync::ConfigParty{"acct-b", h2.Vault()}) == ThemeSyncHost::MoveResult::kPartyChanged, "with the switch off, an old dialog moves nothing");
    Check(j.link_writes == writes && j.durable_writes == 0 && j.link.owner == owner && j.disk_link.owner == owner, "nothing was written");
  }
  {
    // The stored link changed since the card was drawn (another window, a pass that adopted): the judgement is made again, not read from the view.
    Hub h1, h2;
    Computer j(&h1, root.AppendASCII("j"));
    j.Join();
    j.account = "acct-a";
    j.place.on = true;
    j.Save("harbor", "Harbor");
    j.Start();
    Settle(tasks);
    j.account = "acct-b";
    j.Repoint(&h2);
    Settle(tasks);
    Check(j.host->view().link == sync::ConfigLinkState::kOther, "paused on B's Hub");
    j.link.owner = sync::ConfigOwner{"acct-b", h2.Vault()};  // the link now names B's Hub: nothing is left to ask
    j.disk_link = j.link;
    Check(Move(tasks, j, sync::ConfigParty{"acct-b", h2.Vault()}) == ThemeSyncHost::MoveResult::kPartyChanged && j.durable_writes == 0 && j.link_writes == 1,
          "a dialog for a question that is no longer asked moves nothing, though the view still says paused");
  }
  {
    // The Hub of a computer with no account stopped: its empty vault must not match the party the dialog named.
    Hub h1;
    Computer a(&h1, root.AppendASCII("a"));  // the Hub's own computer: no pairing, no account
    a.place.on = true;
    a.link.kind = sync::ConfigOwnerRead::Kind::kPresent;
    a.link.owner = sync::ConfigOwner{"", "an-older-vault"};
    a.disk_link = a.link;
    a.Save("harbor", "Harbor");
    a.Start();
    Settle(tasks);
    Check(a.host->view().link == sync::ConfigLinkState::kOther && a.host->view().party_vault == h1.Vault(), "paused: this Hub is not the one the themes sync with");
    const sync::ConfigOwner owner = a.link.owner;
    const sync::ConfigParty named{"", h1.Vault()};
    a.place.available = false;  // the Hub stopped; no look has seen it yet
    Check(Move(tasks, a, named) == ThemeSyncHost::MoveResult::kPartyChanged && a.link_writes == 0 && a.durable_writes == 0 && a.link.owner == owner,
          "a stopped Hub is not a party: nothing is written");
    a.place.available = true;
    a.place.held = true;  // being moved
    Check(Move(tasks, a, named) == ThemeSyncHost::MoveResult::kPartyChanged && a.durable_writes == 0, "nor is one that is being moved");
    a.place.held = false;
    // Finding 5 of the second review: the Hub's stop is under way (it is still on, its switch is cleared when the stop ends): it is not available, and pressing Sync makes
    // nobody its owner. The place is the browser's own function of the Hub's state.
    Check(!ThemeSyncHost::HubPlace(true, /*running=*/true, /*stopping=*/true, false).available && ThemeSyncHost::HubPlace(true, true, false, false).available &&
              !ThemeSyncHost::HubPlace(true, /*running=*/false, false, false).available && ThemeSyncHost::HubPlace(true, true, false, true).held,
          "a Hub that is stopping is not available; one that runs is; one that is being moved is held");
    a.place = ThemeSyncHost::HubPlace(true, /*running=*/true, /*stopping=*/true, false);
    Check(Move(tasks, a, named) == ThemeSyncHost::MoveResult::kPartyChanged && a.link_writes == 0 && a.durable_writes == 0 && a.link.owner == owner,
          "a Hub that is stopping is not a party: nothing is written");
    a.place = ThemeSyncHost::HubPlace(true, /*running=*/true, /*stopping=*/false, false);
    // A Move needs a known vault.
    Check(Move(tasks, a, sync::ConfigParty{"", ""}) == ThemeSyncHost::MoveResult::kPartyChanged && a.durable_writes == 0, "no vault named: nothing is written");
    Check(Move(tasks, a, named) == ThemeSyncHost::MoveResult::kMoved && a.link.owner == sync::ConfigOwner{"", h1.Vault()}, "and with the Hub running it moves");
  }
}

// Finding 3 of the review: after a Move, a theme on both sides with different content is left alone on both, whatever the common base says: nothing is replaced (no backup) and
// nothing in the vault is overwritten. `edit_vault`: the vault's copy was edited while paused; otherwise this computer's copy was. `same_account`: the link was unreadable and the
// Move writes the same account and vault again.
void MoveKeepsBothCopies(base::test::TaskEnvironment& tasks, const base::FilePath& root, bool edit_vault, bool same_account) {
  Hub h1;
  Computer a(&h1, root.AppendASCII("a"));  // the Hub's own computer, which edits the vault's copy
  a.place.on = true;
  a.Save("tide", "Tide");
  a.Save("harbor", "Harbor");
  a.Start();
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Start();
  Settle(tasks);
  Check(j.Is("tide", "Tide") && j.Synced("tide") && j.Is("harbor", "Harbor"), "synced on the vault before");
  if (same_account) {
    j.link = sync::ConfigOwnerRead();
    j.link.kind = sync::ConfigOwnerRead::Kind::kUnreadable;  // a link that cannot be read: paused, though nothing else changed
    j.disk_link = j.link;
  } else {
    j.account = "acct-b";  // another account on the same Hub
  }
  j.host->Look();
  Settle(tasks);
  Check(j.host->view().link == (same_account ? sync::ConfigLinkState::kUnknown : sync::ConfigLinkState::kOther), "paused");
  if (edit_vault) {
    a.Save("tide", "Tide, edited on the Hub");
  } else {
    j.Save("tide", "Tide, edited here");
  }
  Settle(tasks);
  const std::string here = edit_vault ? "Tide" : "Tide, edited here";
  const std::string there = edit_vault ? "Tide, edited on the Hub" : "Tide";
  Check(j.Is("tide", here) && (edit_vault ? h1.Live("tide", there) : h1.Live("tide", "Tide")), "while paused each side keeps its own");
  const sync::ConfigParty named{same_account ? "acct-a" : "acct-b", h1.Vault()};
  Check(Move(tasks, j, named) == ThemeSyncHost::MoveResult::kMoved, "the Move takes");
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kSame, "it runs");
  Check(j.Is("tide", here) && h1.Live("tide", there) && a.Is("tide", there), "each computer keeps its own: nothing is replaced here, nothing is overwritten in the vault");
  Check(j.Reason("tide") == "DIFFERENT_THEME" && !j.Synced("tide"), "and it says so");
  Check(!base::PathExists(j.config.AppendASCII("theme-backups")), "no backup is made");
  Check(!h1.Deleted("tide") && !h1.Deleted("harbor") && j.Is("harbor", "Harbor") && j.Synced("harbor"), "a theme that is the same on both sides is in step, and nothing is deleted");
  // Later passes do not take or send either: only the person's own action (a rename, or removing one copy) ends it.
  Settle(tasks);
  Check(j.Is("tide", here) && h1.Live("tide", there) && j.Reason("tide") == "DIFFERENT_THEME", "later passes leave them alone too");
}

// Finding 1 of the third review: a pull is as old as the question that fetched it. A joined computer asked the Hub (and fetched theme X), the Hub's owner deleted X, the Move was
// confirmed, and only then the pull's callback ran: the browser's `last_synced` is fresh, but the copy is older than the Move. The first pass waits for a pull that was ASKED after
// the Move; the cached X must not become a common ground that removes X here with a backup. (The browser's own record of when each pull was asked is MacSync::View::pull_started.)
void MoveJudgesAPullByWhenItWasAsked(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1, h2;
  Computer other(&h2, root.AppendASCII("other"));  // B's own Hub computer
  other.account = "acct-b";
  other.place.on = true;
  other.Save("reef", "Reef of B");
  other.Save("x", "X of B");
  other.Start();
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("harbor", "Harbor");
  j.Start();
  Settle(tasks);
  j.account = "acct-b";
  j.Repoint(&h2);
  j.Save("x", "X of B");
  Settle(tasks);  // the paused passes pull: the replica now holds B's records, X among them
  Check(j.host->view().link == sync::ConfigLinkState::kOther && h2.Live("x", "X of B"), "paused on B's Hub, with X pulled");
  // The pull is asked now (it fetched X); the connection is lost, B deletes X, a long time passes.
  j.pull_started = base::Time::Now();
  j.joined->up = false;
  other.Remove("x");
  Settle(tasks);
  Check(h2.Deleted("x"), "B's Hub holds the deletion");
  const std::string folder = Snapshot(j.config);
  j.asked.clear();
  Check(Move(tasks, j, sync::ConfigParty{"acct-b", h2.Vault()}) == ThemeSyncHost::MoveResult::kMoved, "the Move is confirmed");
  const base::Time moved = base::Time::Now();
  // The old pull's callback runs now (the browser calls the copy fresh), and nothing says when it was asked but the time it was asked: before the Move.
  j.pull_started = moved - base::Seconds(1);
  Settle(tasks);
  Check(j.asked["status"] == 0 && j.asked["themeRecords"] == 0 && j.asked["command"] == 0 && Snapshot(j.config) == folder && !j.host->busy(),
        "still held: nothing is planned from a pull that was asked before the Move, whenever it finished");
  Check(j.Is("x", "X of B") && !base::PathExists(j.config.AppendASCII("theme-backups")), "X is neither removed nor replaced, and no backup is made");
  // A pull asked after the Move, and finished: the pass is planned from it.
  j.joined->up = true;
  j.pull_started = base::Time::Now() + base::Seconds(1);
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kSame && j.asked["themeRecords"] > 0, "a pull asked after the Move releases the pass");
  Check(j.Is("x", "X of B") && j.Reason("x") == "DELETED_ELSEWHERE" && !j.Synced("x") && !base::PathExists(j.config.AppendASCII("theme-backups")),
        "and B's deletion is B's: X stays here, and nothing is removed");
  Check(j.Is("harbor", "Harbor") && h2.Live("harbor", "Harbor") && h2.Live("reef", "Reef of B") && j.Is("reef", "Reef of B") && !h2.Deleted("harbor") && !h2.Deleted("reef"),
        "the union forms, nothing else is deleted");
}

// Finding 2 of the third review: both sides had X0; during a pause under another account on the same vault this computer edits X1 and the vault gets X2. The Move's owner write lands
// on the disk and its confirmation never comes; after the restart the owner is the new one. The notes forgot the common ground BEFORE the owner was written, so X0 is not a base: X1
// is not sent over X2, X2 is not taken over X1, nothing is deleted and no backup is made.
void MoveForgetsTheBaseOnDisk(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1;
  Computer a(&h1, root.AppendASCII("a"));  // the Hub's own computer, which edits the vault's copy
  a.place.on = true;
  a.Save("x", "X0");
  a.Start();
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Start();
  Settle(tasks);
  Check(j.Is("x", "X0") && j.Synced("x") && h1.Live("x", "X0") && j.Memory().base.count("x") == 1, "synced on the vault, and the notes remember X0 as the common version");
  j.account = "acct-b";  // another account on the same Hub: paused
  j.host->Look();
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kOther, "paused");
  j.Save("x", "X1");
  a.Save("x", "X2");
  Settle(tasks);
  Check(j.Is("x", "X1") && h1.Live("x", "X2") && a.Is("x", "X2") && j.Memory().base.count("x") == 1, "while paused each side keeps its own, and the notes still say X0 was in step");
  // The owner reaches the disk; the confirmation never comes.
  j.link_disk_lost = true;
  const sync::ConfigOwner moved{"acct-b", h1.Vault()};
  Check(Move(tasks, j, sync::ConfigParty{"acct-b", h1.Vault()}) == ThemeSyncHost::MoveResult::kNotStored && j.durable_writes == 1, "the Move is not confirmed");
  Check(j.Memory().base.empty() && j.Memory().confirmed.empty() && j.Memory().vault == h1.Vault(), "the notes forgot the common ground before the owner was written");
  j.disk_link = ConfigOwnerReadOf(moved);  // the write landed after all
  j.link_disk_lost = false;
  j.Reboot();
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kSame && j.link.owner == moved && !j.host->view().move_unconfirmed, "after the restart the owner on the disk is the new one");
  Check(j.Is("x", "X1") && h1.Live("x", "X2") && a.Is("x", "X2"), "X1 is not sent over X2, and X2 is not taken over X1");
  Check(j.Reason("x") == "DIFFERENT_THEME" && !j.Synced("x") && !h1.Deleted("x") && !base::PathExists(j.config.AppendASCII("theme-backups")), "each keeps its own: nothing is deleted, and no backup is made");
  Settle(tasks);
  Check(j.Is("x", "X1") && h1.Live("x", "X2") && j.Reason("x") == "DIFFERENT_THEME", "later passes leave them alone too");
}

#if BUILDFLAG(IS_POSIX)
// Finding 3 of the third review: every synced theme was removed here (the question about deleting is unanswered, so each entry of the notes is held), a folder came back during a
// same-vault pause, the pause could not save the notes as off (they still say on, with the held entries), and the Move's owner reached the disk before a restart. The notes forgot the
// held entries with the rest of the common ground, so the restored folder is not removed by the next pass and nothing is deleted. And with notes that cannot be saved the Move is
// not made at all: nothing else is written.
void MoveForgetsAHeldMassDeletion(base::test::TaskEnvironment& tasks, const base::FilePath& root, bool notes_fail) {
  Hub h1;
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Save("p", "P");
  j.Save("q", "Q");
  j.Start();
  Settle(tasks);
  Check(h1.Live("p", "P") && h1.Live("q", "Q") && j.Synced("p") && j.Synced("q"), "synced");
  j.Remove("p");
  j.Remove("q");
  Settle(tasks);
  Check(j.Asked() == (std::vector<std::string>{"p", "q"}), "every synced theme is gone: the question about deleting is asked, and unanswered");
  const base::FilePath data = j.memory.DirName();
  SetMode(data, 0500);  // the notes can be read but not written
  j.account = "acct-b";  // the same Hub under another account: paused
  j.host->Look();
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kOther && j.Memory().on, "paused, and the pause could not save the notes off");
  j.Save("p", "P");  // restored during the pause
  Settle(tasks);
  Check(j.Is("p", "P") && h1.Live("p", "P") && !h1.Deleted("p") && !h1.Deleted("q"), "nothing is deleted meanwhile");
  const sync::ConfigOwner first_owner = j.link.owner;
  const sync::ConfigOwner moved{"acct-b", h1.Vault()};
  const int writes = j.link_writes;
  if (notes_fail) {
    // The notes still cannot be saved: the Move is not made, and the owner is not even tried.
    const std::string notes = Notes(j);
    j.asked.clear();
    Check(Move(tasks, j, sync::ConfigParty{"acct-b", h1.Vault()}) == ThemeSyncHost::MoveResult::kNotStored, "the notes cannot be saved: no Move");
    Check(j.durable_writes == 0 && j.link_writes == writes && j.link.owner == first_owner && j.disk_link.owner == first_owner && Notes(j) == notes, "nothing else was written: not the owner, not the notes");
    Settle(tasks);
    Check(j.host->view().move_unconfirmed && j.asked["themeRecords"] == 0 && j.asked["command"] == 0 && !h1.Deleted("p") && !h1.Deleted("q") && j.Is("p", "P"),
          "theme sync stays paused for the run, and nothing moved");
    SetMode(data, 0700);
    return;
  }
  SetMode(data, 0700);  // the disk is whole again
  j.link_disk_lost = true;
  Check(Move(tasks, j, sync::ConfigParty{"acct-b", h1.Vault()}) == ThemeSyncHost::MoveResult::kNotStored, "the owner's confirmation never comes");
  Check(j.Memory().base.empty() && j.Memory().confirmed.empty(), "but the notes forgot the held entries first");
  j.disk_link = ConfigOwnerReadOf(moved);  // the owner reached the disk before the restart
  j.link_disk_lost = false;
  j.Reboot();
  Settle(tasks);
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kSame && j.link.owner == moved, "after the restart the owner is the new one");
  Check(j.Is("p", "P") && j.Is("q", "Q") && h1.Live("p", "P") && h1.Live("q", "Q") && !h1.Deleted("p") && !h1.Deleted("q"), "the restored folder stays, the other comes back, nothing is deleted");
  Check(j.Asked().empty() && !base::PathExists(j.config.AppendASCII("theme-backups")), "nothing is asked, and no backup is made");
}
#endif

// Finding 4 of the third review: the dialog named B/V1; that Hub is retired and B/V2 starts before another judgement. The party's account is still B and its vault cannot be told at once,
// which used to match. The vault open now is read (asked of the Hub, or of the replica) and must be the one named: otherwise nothing is written.
void MoveNamesTheVaultOpenNow(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  {
    // The Hub's own computer.
    Hub h1, h2;
    Computer a(&h1, root.AppendASCII("a"));
    a.account = "acct-b";
    a.place.on = true;
    a.link.kind = sync::ConfigOwnerRead::Kind::kPresent;
    a.link.owner = sync::ConfigOwner{"acct-a", "an-older-vault"};
    a.disk_link = a.link;
    a.Save("harbor", "Harbor");
    a.Start();
    Settle(tasks);
    Check(a.host->view().link == sync::ConfigLinkState::kOther && a.host->view().party_vault == h1.Vault(), "paused on B/V1");
    const sync::ConfigOwner owner = a.link.owner;
    const std::string notes = Notes(a);
    a.Repoint(&h2);  // V1 is retired and V2 starts under the same account: no look has seen it yet
    a.asked.clear();
    Check(Move(tasks, a, sync::ConfigParty{"acct-b", h1.Vault()}) == ThemeSyncHost::MoveResult::kPartyChanged, "B/V1 was named, B/V2 is open: nothing is moved");
    Check(a.asked["status"] >= 1 && a.durable_writes == 0 && a.link_writes == 0 && a.link.owner == owner && Notes(a) == notes && !h2.Has("harbor"), "the vault was asked for, and nothing was written");
    Check(!a.host->view().move_unconfirmed, "and the run is not paused for good");
    Settle(tasks);
    Check(a.host->view().link == sync::ConfigLinkState::kOther && a.host->view().party_vault == h2.Vault(), "the next judgement is of V2: the question again");
    Check(Move(tasks, a, sync::ConfigParty{"acct-b", h2.Vault()}) == ThemeSyncHost::MoveResult::kMoved && a.link.owner == sync::ConfigOwner{"acct-b", h2.Vault()}, "and V2 can be named");
  }
  {
    // A joined computer whose pairing says only the account: the replica is asked for the vault.
    Hub h1, h2, h3;
    Computer j(&h1, root.AppendASCII("j"));
    j.Join();
    j.account = "acct-a";
    j.place.on = true;
    j.Save("harbor", "Harbor");
    j.Start();
    Settle(tasks);
    j.account = "acct-b";
    j.Repoint(&h2);
    j.party_blind = sync::ConfigParty{"acct-b", ""};
    Settle(tasks);
    Check(j.host->view().link == sync::ConfigLinkState::kOther && j.host->view().party_vault == h2.Vault(), "paused on B's Hub, whose vault the browser cannot tell at once");
    const sync::ConfigOwner owner = j.link.owner;
    const int writes = j.link_writes;
    j.Repoint(&h3);  // another Hub of the same account is open now
    j.asked.clear();
    Check(Move(tasks, j, sync::ConfigParty{"acct-b", h2.Vault()}) == ThemeSyncHost::MoveResult::kPartyChanged && j.asked["status"] >= 1, "the replica says another vault: nothing is moved");
    Check(j.durable_writes == 0 && j.link_writes == writes && j.link.owner == owner && !h3.Has("harbor") && !h2.Has("harbor"), "nothing was written, in either vault or in Local State");
    j.Repoint(&h2);
    j.host->Look();  // the refusal looked again: the card is drawn for the Hub that is open now
    Settle(tasks);
    Check(j.host->view().link == sync::ConfigLinkState::kOther && j.host->view().party_vault == h2.Vault(), "paused on B's Hub again");
    Check(Move(tasks, j, sync::ConfigParty{"acct-b", h2.Vault()}) == ThemeSyncHost::MoveResult::kMoved && j.link.owner == sync::ConfigOwner{"acct-b", h2.Vault()},
          "the vault named is the vault open: the Move is made");
  }
}

// Finding 1 of the fourth review: after a Move the notes on disk hold no base, but the host still held the old one (X0) in memory, and a pass copies it. A notes read that fails then
// must bring nothing back: the pass plans nothing, sends nothing and takes nothing, says so, and the next read that works finds no common ground (DIFFERENT_THEME). Here the vault
// still holds X0 and this computer has X1: with the old base X1 would be sent over X0 after the quiet time.
void MoveThenAFailedNotesRead(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1;
  Computer a(&h1, root.AppendASCII("a"));  // the Hub's own computer
  a.place.on = true;
  a.Save("x", "X0");
  a.Start();
  Computer j(&h1, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-a";
  j.place.on = true;
  j.Start();
  Settle(tasks);
  Check(j.Is("x", "X0") && j.Synced("x") && h1.Live("x", "X0") && j.Memory().base.count("x") == 1, "synced on the vault, and the notes remember X0 as the common version");
  j.account = "acct-b";  // another account on the same Hub: paused
  j.host->Look();
  Settle(tasks);
  Check(j.host->view().link == sync::ConfigLinkState::kOther, "paused");
  j.Save("x", "X1");
  Settle(tasks);
  Check(j.Is("x", "X1") && h1.Live("x", "X0") && j.Memory().base.count("x") == 1, "while paused this computer edits X1, the vault keeps X0, and the notes still say X0 was in step");
  // The Move: the notes forget the common ground, and the disk's word for the owner waits; the notes cannot be read when it comes.
  j.hold_commit = true;
  std::optional<ThemeSyncHost::MoveResult> result;
  j.host->MoveToParty(sync::ConfigParty{"acct-b", h1.Vault()},
                      base::BindOnce([](std::optional<ThemeSyncHost::MoveResult>* out, ThemeSyncHost::MoveResult answered) { *out = answered; }, &result));
  tasks.RunUntilIdle();
  Check(!result && j.Memory().base.empty() && j.Memory().confirmed.empty(), "the notes forgot the common ground, and the Move waits for the disk");
  const base::FilePath kept = j.memory.AddExtensionASCII("kept");
  CHECK(base::Move(j.memory, kept));
  CHECK(base::CreateDirectory(j.memory));  // where the notes are: not a file, so not readable as one
  const std::string folder = Snapshot(j.config);
  j.asked.clear();
  j.Commit();
  tasks.RunUntilIdle();
  Check(result == ThemeSyncHost::MoveResult::kMoved, "the Move is made");
  Settle(tasks);
  Settle(tasks);
  Check(j.asked["themeRecords"] > 0, "a pass was asked for, and read the vault");
  Check(HasProblem(j, "can't read its sync notes") && base::DirectoryExists(j.memory), "the notes that cannot be read are said so, and are left as they are");
  Check(j.Is("x", "X1") && h1.Live("x", "X0") && !h1.Deleted("x") && j.asked["command"] == 0 && Snapshot(j.config) == folder,
        "with the old base X1 would be sent over X0 after the quiet time: nothing is sent, taken or written");
  CHECK(base::DeletePathRecursively(j.memory));
  CHECK(base::Move(kept, j.memory));
  Settle(tasks);
  Check(j.Reason("x") == "DIFFERENT_THEME" && !j.Synced("x"), "the notes can be read again: no common ground, so the two copies are left alone");
  Check(j.Is("x", "X1") && h1.Live("x", "X0") && !h1.Deleted("x") && !base::PathExists(j.config.AppendASCII("theme-backups")), "nothing was overwritten or deleted, and no backup was made");
  Check(!HasProblem(j, "can't read its sync notes"), "and the problem is gone");
}

// Finding 3 of the fourth review: a Move waits for the vault open now (the Hub's own computer cannot tell it at once). If the answer never comes it gives up after the time a pass
// waits: nothing is written, the card asks again, and the answer that comes late is not heard.
void MoveGivesUpWaitingForTheVault(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub h1;
  Computer a(&h1, root.AppendASCII("a"));
  a.account = "acct-b";
  a.place.on = true;
  a.link.kind = sync::ConfigOwnerRead::Kind::kPresent;
  a.link.owner = sync::ConfigOwner{"acct-a", "an-older-vault"};
  a.disk_link = a.link;
  a.Save("harbor", "Harbor");
  a.Start();
  Settle(tasks);
  Check(a.host->view().link == sync::ConfigLinkState::kOther, "paused on B/V1");
  const sync::ConfigOwner owner = a.link.owner;
  const std::string notes = Notes(a);
  const std::string folder = Snapshot(a.config);
  a.hold_status = true;  // the answer never comes (until the test lets it)
  std::optional<ThemeSyncHost::MoveResult> result;
  int answers = 0;
  a.host->MoveToParty(sync::ConfigParty{"acct-b", h1.Vault()},
                      base::BindOnce([](std::optional<ThemeSyncHost::MoveResult>* out, int* count, ThemeSyncHost::MoveResult answered) {
                                       *out = answered;
                                       ++*count;
                                     },
                                     &result, &answers));
  tasks.RunUntilIdle();
  Settle(tasks);
  Check(!result && !a.held_answers.empty(), "the vault is asked for, and the answer has not come");
  Settle(tasks);
  Check(result == ThemeSyncHost::MoveResult::kPartyChanged && answers == 1, "after the time a pass waits, the Move ends as a party that changed: the card asks again");
  Check(a.durable_writes == 0 && a.link_writes == 0 && a.link.owner == owner && Notes(a) == notes && Snapshot(a.config) == folder, "nothing was written");
  Check(!a.host->view().move_unconfirmed, "and the run is not paused for good");
  // The late answer (and whatever a later look asked meanwhile) arrives.
  a.hold_status = false;
  while (!a.held_answers.empty()) a.Answer();
  Settle(tasks);
  Check(answers == 1 && result == ThemeSyncHost::MoveResult::kPartyChanged && a.durable_writes == 0 && a.link_writes == 0 && a.link.owner == owner, "the late answer is not heard: no second answer, no Move");
  Check(a.host->view().link == sync::ConfigLinkState::kOther && !a.host->busy(), "theme sync looks again as before");
  Check(Move(tasks, a, sync::ConfigParty{"acct-b", h1.Vault()}) == ThemeSyncHost::MoveResult::kMoved && a.link.owner == sync::ConfigOwner{"acct-b", h1.Vault()}, "and the Move can be made");
}

}  // namespace

// ---- Computer records (SPEC 6.14, docs/plans/v0.2/sync-phase-1.md 3.4, PR 6) ----

// The device id in an answer of `status`.
std::string DeviceIn(const std::string& status) { return Hub::Text(sync::ParseJson(status), "device"); }

// What the Hub holds under `dev.<device>`: none when there is no row.
std::optional<sync::DevRead> RowOf(Hub& hub, const std::string& device) {
  sync::DevRecords records;
  Check(sync::ReadDevRecords(hub.hub->CallText("configRecords", "{}"), &records), "the Hub answers configRecords");
  const auto found = records.by_device.find(device);
  if (found == records.by_device.end()) return std::nullopt;
  return found->second;
}

bool RowIs(Hub& hub, const std::string& device, const std::string& name, const std::vector<std::string>& on) {
  const std::optional<sync::DevRead> row = RowOf(hub, device);
  return row && row->kind == sync::DevRead::Kind::kLive && row->record == sync::DevRecord{"macos", name, 1, on};
}

void ComputerRecords(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  auto settle = [&tasks] { Settle(tasks); };
  Hub hub;
  Computer a(&hub, root.AppendASCII("a"));
  Computer b(&hub, root.AppendASCII("b"));
  b.Join();
  a.account = "acct-1";
  b.account = "acct-1";
  a.Start();
  b.Start();
  a.StartKeeper("Mac mini");
  b.StartKeeper("MacBook Pro");
  const std::string a_id = DeviceIn(hub.hub->CallText("status", "{}"));
  const std::string b_id = DeviceIn(b.joined->replica->CallText("status", "{}"));
  Check(a_id.size() == 22 && b_id.size() == 22 && a_id != b_id, "two computers, two device ids");

  // Nothing on and no link: nothing is asked and nothing is written (a computer that never opted in writes nothing).
  settle();
  Check(hub.commands == 0 && a.asked["configRecords"] == 0 && b.asked["configRecords"] == 0 && !RowOf(hub, a_id) && !RowOf(hub, b_id), "never opted in: nothing is written");

  // The switch goes on: the link is adopted by the theme host, and the record appears.
  a.Switch(true);
  settle();
  Check(RowIs(hub, a_id, "Mac mini", {"themes"}), "the record appears after the switch goes on");
  Check(hub.commands == 1, "with one command");
  Check(a.keeper->devices().size() == 1 && a.keeper->devices().count(a_id) == 1, "and this computer is in its own list");

  // Not written twice: a look at the same state, and the periodic looks, send nothing.
  const int sent = hub.commands;
  a.keeper->Look();
  settle();
  tasks.FastForwardBy(base::Minutes(11));
  Check(hub.commands == sent, "the same record is not written twice");

  // The switch goes off: the record is corrected, once, to "on":[].
  a.Switch(false);
  settle();
  Check(RowIs(hub, a_id, "Mac mini", {}), "the record is corrected to \"on\":[] after the switch goes off");
  Check(hub.commands == sent + 1, "with one command");
  a.keeper->Look();
  settle();
  Check(hub.commands == sent + 1, "and the corrected record is not written twice");

  // Paused under another account: nothing is written and no list is shown, whatever the switch says. Back under the first one, the record is right again.
  a.Switch(true);
  settle();
  Check(RowIs(hub, a_id, "Mac mini", {"themes"}), "the switch on again writes it");
  const int before_pause = hub.commands;
  a.account = "acct-2";
  a.Switch(false);
  settle();
  Check(hub.commands == before_pause && RowIs(hub, a_id, "Mac mini", {"themes"}), "paused: the record is not written");
  Check(a.keeper->devices().empty(), "paused: no computers are listed");
  a.account = "acct-1";
  a.keeper->Look();
  settle();
  Check(RowIs(hub, a_id, "Mac mini", {}) && hub.commands == before_pause + 1, "the link in force again: the record is corrected");

  // A joined computer sends its own record through its replica's guard, and the other computer lists both.
  b.Switch(true);
  settle();
  Check(RowIs(hub, b_id, "MacBook Pro", {"themes"}), "a joined computer writes its own record");
  a.keeper->Look();
  settle();
  Check(a.keeper->devices().size() == 2 && a.keeper->devices().count(b_id) == 1, "the Hub's computer lists both computers");
  if (a.keeper->devices().count(b_id)) Check(a.keeper->devices().at(b_id).on == std::vector<std::string>{"themes"} && a.keeper->devices().at(b_id).name == "MacBook Pro", "with what each says");
  Check(a.keeper->devices().count(a_id) == 1 && a.keeper->devices().at(a_id).on.empty(), "this computer's own record is listed as it is");

  // The Hub does not answer: the command waits in the queue. Changing the switch again must not stack a second write behind it.
  b.joined->up = false;
  b.Switch(false);
  settle();
  const int while_down = b.dev_commands;
  b.Switch(true);
  settle();
  b.Switch(false);
  settle();
  sync::DevRecords waiting;
  Check(sync::ReadDevRecords(b.joined->replica->CallText("configRecords", "{}"), &waiting), "the replica answers while the Hub is down");
  Check(b.dev_commands == while_down && waiting.queued.count(b_id) == 1, "a command of its own for the key waits: the switch changed again and no second write was queued");
  b.joined->up = true;
  // The last switch change started the wait again (30 s, doubling while the Hub stays down through the settle above). Four minutes covers that wait. No manual sync.
  tasks.FastForwardBy(base::Minutes(4));
  Check(RowIs(hub, b_id, "MacBook Pro", {}), "after the Hub answers, the queued correction is delivered with no manual sync");
  Check(b.dev_commands == while_down, "with no command beyond the one that waited");
}

// An address whose "@" sits past the 64 bytes a name may hold is "Computer", not the text in front of the "@".
void LongAddressesAreNotPublished() {
  const std::string long_address = std::string(80, 'a') + "@example.com";
  Check(long_address.size() > 64 && long_address.find('@') > 64, "the address is longer than a name, and the @ sits past byte 64");
  Check(ConfigSyncLink::RecordName(long_address) == "Computer", "an address longer than 64 bytes is Computer, not the text before the @");
  Check(ConfigSyncLink::RecordName("ada@example.com") == "Computer", "a short address is Computer");
  Check(ConfigSyncLink::RecordName("Mac mini") == "Mac mini", "a name with no @ is kept");
}

// A Move that is refused cancels the keeper. Once it no longer blocks, the keeper runs again, and a later change is written without anyone calling Look.
void RefusedMoveLeavesTheKeeperRunning(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub hub;
  Computer j(&hub, root.AppendASCII("j"));
  j.Join();
  j.account = "acct-1";
  j.place.on = true;
  j.Start();
  j.StartKeeper("MacBook Pro");
  Settle(tasks);
  const std::string id = DeviceIn(j.joined->replica->CallText("status", "{}"));
  Check(RowIs(hub, id, "MacBook Pro", {"themes"}), "the record is there before the Move");
  Check(Move(tasks, j, sync::ConfigParty{"acct-2", "not-the-open-vault"}) == ThemeSyncHost::MoveResult::kPartyChanged, "the Move is refused");
  Check(!j.host->MoveBlocks(), "a refused Move does not keep blocking");
  Settle(tasks);
  const int sent = j.dev_commands;
  j.place.on = false;  // not Switch(): the keeper is not told. Its own look, restarted when the Move ended, has to see it.
  tasks.FastForwardBy(ConfigSyncLink::kLookEvery + base::Seconds(1));
  Check(RowIs(hub, id, "MacBook Pro", {}) && j.dev_commands == sent + 1, "after a refused Move, a later change is still written");
}

// The state is already over its budget, within the slack SPEC 6.8 allows. Turning the switch off still writes the smaller row.
void ShrinkingCorrectionWhenOverBudget(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub hub;
  Computer a(&hub, root.AppendASCII("a"));
  a.account = "acct-1";
  a.place.on = true;
  a.Start();
  a.StartKeeper("Mac mini");
  Settle(tasks);
  const std::string id = DeviceIn(hub.hub->CallText("status", "{}"));
  Check(RowIs(hub, id, "Mac mini", {"themes"}), "the record is there");
  const int sent = a.dev_commands;
  a.state_over = 4096;
  a.Switch(false);
  Settle(tasks);
  Check(RowIs(hub, id, "Mac mini", {}) && a.dev_commands == sent + 1, "a shrinking \"on\":[] correction is written when the state is over its budget");
}

// The account changes while `status` is in flight: the answer's vault is not paired with the new account, and nothing is written.
void PartyChangesDuringStatus(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub hub;
  Computer a(&hub, root.AppendASCII("a"));
  a.account = "acct-1";
  a.place.on = true;
  a.Start();
  a.StartKeeper("Mac mini");
  Settle(tasks);
  const std::string id = DeviceIn(hub.hub->CallText("status", "{}"));
  Check(RowIs(hub, id, "Mac mini", {"themes"}), "the record is there");
  const int sent = a.dev_commands;
  a.hold_status = true;
  a.keeper->Look();
  tasks.RunUntilIdle();
  Check(!a.held_answers.empty(), "status is held");
  a.account = "acct-2";
  a.hold_status = false;
  while (!a.held_answers.empty()) a.Answer();
  tasks.RunUntilIdle();
  tasks.FastForwardBy(base::Seconds(5));
  Check(a.dev_commands == sent && RowIs(hub, id, "Mac mini", {"themes"}), "a party that changed before status answered sends no command");
}

// A hold that begins while the records are being read sends no command, even though the switch changed.
void HoldDuringTheRecords(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub hub;
  Computer a(&hub, root.AppendASCII("a"));
  a.account = "acct-1";
  a.place.on = true;
  a.Start();
  a.StartKeeper("Mac mini");
  Settle(tasks);
  const std::string id = DeviceIn(hub.hub->CallText("status", "{}"));
  Check(RowIs(hub, id, "Mac mini", {"themes"}), "the record is there before the hold");
  const int sent = a.dev_commands;
  a.hold_config_records = true;
  a.Switch(false);
  tasks.RunUntilIdle();
  Check(!a.held_answers.empty(), "the records answer is held");
  a.place.held = true;
  a.hold_config_records = false;
  a.Answer();
  tasks.RunUntilIdle();
  tasks.FastForwardBy(base::Seconds(45));
  Check(a.dev_commands == sent && RowIs(hub, id, "Mac mini", {"themes"}), "a hold that starts during the records request sends no command");
}

// An answer that never comes does not leave the pass running, and the late answer writes nothing.
void RetiredWhenTheAnswerNeverComes(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub hub;
  Computer a(&hub, root.AppendASCII("a"));
  a.account = "acct-1";
  a.place.on = true;
  a.Start();
  Settle(tasks);
  a.hold_config_records = true;
  a.StartKeeper("Mac mini");
  tasks.RunUntilIdle();
  Check(a.keeper->busy() && !a.held_answers.empty(), "a pass is waiting on the records");
  tasks.FastForwardBy(base::Minutes(2));
  Check(!a.keeper->busy(), "a pass whose answer never comes is retired");
  const int sent = a.dev_commands;
  a.hold_config_records = false;
  while (!a.held_answers.empty()) a.Answer();
  tasks.RunUntilIdle();
  Check(a.dev_commands == sent, "the late answer is not heard");
}

// A full state is not written. An acknowledged write that does not appear is not sent again a second later.
void FullStateAndASwallowedWrite(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  Hub hub;
  Computer a(&hub, root.AppendASCII("a"));
  a.account = "acct-1";
  a.place.on = true;
  a.Start();
  a.report_full = true;
  a.StartKeeper("Mac mini");
  tasks.RunUntilIdle();
  tasks.FastForwardBy(base::Seconds(5));
  Check(a.dev_commands == 0, "a state that is already at its budget is not written");
  a.report_full = false;
  a.keeper->Look();
  Settle(tasks);
  const std::string id = DeviceIn(hub.hub->CallText("status", "{}"));
  Check(RowIs(hub, id, "Mac mini", {"themes"}), "with room again, the record is written");

  const int sent = a.dev_commands;
  hub.swallow = true;
  a.Switch(false);
  tasks.RunUntilIdle();
  tasks.FastForwardBy(base::Seconds(5));
  Check(a.dev_commands == sent + 1 && RowIs(hub, id, "Mac mini", {"themes"}), "the Hub says the correction was taken, and the row is unchanged");
  tasks.FastForwardBy(base::Seconds(20));
  Check(a.dev_commands == sent + 1, "it is not sent again a second later");
  tasks.FastForwardBy(base::Seconds(20));
  Check(a.dev_commands == sent + 2, "it is tried again after the backoff");
  hub.swallow = false;
}

#if BUILDFLAG(IS_POSIX)
// The history of the config folder (config_history.h) lists what a pass writes as sync's, from the writer itself: a download, and a take that replaces a version.
void InTheHistory(base::test::TaskEnvironment& tasks, const base::FilePath& root) {
  const base::FilePath data = root.AppendASCII("data");
  CHECK(base::CreateDirectory(data));
  Pair p(root);
  crescent::ConfigHistory history(data, p.b.config, base::FilePath(), base::DoNothing());
  history.ServeThisSequence();  // where this computer's file tasks run
  history.Start({}, std::string());
  const auto newest = [&] {
    history.Record();
    const crescent::ConfigHistoryRows read = crescent::ReadConfigHistoryRows(data, 50);
    return std::to_string(read.rows.size()) + ": " + (read.rows.empty() ? read.problem : read.rows.front().files + " by " + read.rows.front().source);
  };
  p.a.Save("harbor", "Harbor 1");
  Settle(tasks);
  Check(p.b.Is("harbor", "Harbor 1") && newest() == "1: 1 theme by sync", "a download is listed as sync's: " + newest());
  p.a.Save("harbor", "Harbor 2");
  Settle(tasks);
  Check(p.b.Is("harbor", "Harbor 2") && newest() == "2: 1 theme by sync", "and so is a take: " + newest());
  p.b.Save("harbor", "Harbor 3");
  Check(newest() == "3: 1 theme by a file edit", "what the person saves is an edit: " + newest());
}
#endif

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  TestTimeouts::Initialize();
  base::test::TaskEnvironment tasks(base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  Run(tasks);
  base::ScopedTempDir temp;
  CHECK(temp.CreateUniqueTempDir());
  const base::FilePath root = base::MakeAbsoluteFilePath(temp.GetPath());
#if BUILDFLAG(IS_POSIX)
  InTheHistory(tasks, root.AppendASCII("history"));
#endif
  BackupsAreCareful(root.AppendASCII("backups"));
  InterruptedTakes(tasks, root.AppendASCII("interrupted"));
  ReplacedDuringAPass(tasks, root.AppendASCII("replaced"));
  FlickedDuringAPass(tasks, root.AppendASCII("flicked"), /*quit_after=*/false);
  FlickedDuringAPass(tasks, root.AppendASCII("flicked-quit"), /*quit_after=*/true);
  CannotWrite(tasks, root.AppendASCII("cannot-write"));
  Bookkeeping(tasks, root.AppendASCII("bookkeeping"));
  SlowPass(tasks, root.AppendASCII("slow"));
  AskedAsDrawn(tasks, root.AppendASCII("asked"));
  Permissions(tasks, root.AppendASCII("permissions"));
  AnotherAccount(tasks, root.AppendASCII("another-account"));
  PairingChangesMidPass(tasks, root.AppendASCII("mid-pass"), /*blind=*/false, /*at_records=*/false);
  PairingChangesMidPass(tasks, root.AppendASCII("mid-pass-blind"), /*blind=*/true, /*at_records=*/false);
  PairingChangesMidPass(tasks, root.AppendASCII("mid-records-blind"), /*blind=*/true, /*at_records=*/true);
  AdoptionRace(tasks, root.AppendASCII("adoption-race"));
  LateRecords(tasks, root.AppendASCII("late-records"));
  QueueIsFlushed(tasks, root.AppendASCII("queue"));
  ComputerRecords(tasks, root.AppendASCII("computer-records"));
  LongAddressesAreNotPublished();
  RefusedMoveLeavesTheKeeperRunning(tasks, root.AppendASCII("refused-move"));
  ShrinkingCorrectionWhenOverBudget(tasks, root.AppendASCII("over-budget"));
  HoldDuringTheRecords(tasks, root.AppendASCII("hold-during-records"));
  PartyChangesDuringStatus(tasks, root.AppendASCII("party-during-status"));
  RetiredWhenTheAnswerNeverComes(tasks, root.AppendASCII("retired-pass"));
  FullStateAndASwallowedWrite(tasks, root.AppendASCII("full-and-swallowed"));
  UnavailableDuringAPass(tasks, root.AppendASCII("unavailable-busy"));
  AcknowledgedCommandsAreRecorded(tasks, root.AppendASCII("acknowledged"));
  MarkerWithTheRecordedWrites(tasks, root.AppendASCII("marker-recorded"));
  TimedOutSaveRenewsTheMarkerForTheBase(tasks, root.AppendASCII("timed-out-save"));
  UnavailableSeenByAnAnswer(tasks, root.AppendASCII("unavailable-answer"));
  CancelledPassSendsNoMore(tasks, root.AppendASCII("cancelled-sends-no-more"));
  HeldLookDisarms(tasks, root.AppendASCII("held-look"));
  GlimpseBetweenLooksDisarms(tasks, root.AppendASCII("glimpse"));
#if BUILDFLAG(IS_POSIX)
  if (geteuid() != 0) ProblemPassDisarms(tasks, root.AppendASCII("problem-pass"));
#endif
  RemovedDuringTheHeldPass(tasks, root.AppendASCII("removed-held-pass"));
  OffBeforeThePlanRuns(tasks, root.AppendASCII("off-before-plan"));
  GivenUpPassKeepsWhatWasAcknowledged(tasks, root.AppendASCII("given-up-acknowledged"));
  PausedQueueStaysQueued(tasks, root.AppendASCII("paused-queue"));
  FileTaskAfterTheSwitch(tasks, root.AppendASCII("file-task"));
  ShortVisitDisarms(tasks, root.AppendASCII("short-visit"), /*restart_first=*/false);
  ShortVisitDisarms(tasks, root.AppendASCII("short-visit-restart"), /*restart_first=*/true);
  PairingOpenedWhileOffline(tasks, root.AppendASCII("pairing-offline"), /*silent=*/true);
  PairingOpenedWhileOffline(tasks, root.AppendASCII("pairing-open"), /*silent=*/false);
  SignOutDisarms(tasks, root.AppendASCII("sign-out"));
  RestartDisarms(tasks, root.AppendASCII("restart"));
  OffWithUnreadableNotes(tasks, root.AppendASCII("off-unreadable"));
  TimedOutFileTask(tasks, root.AppendASCII("timed-out"));
  WritesAreRecorded(tasks, root.AppendASCII("writes-recorded"));
#if BUILDFLAG(IS_POSIX)
  if (geteuid() != 0) {
    HoldAfterAFailedPause(tasks, root.AppendASCII("hold"), Fault::kStays);
    HoldAfterAFailedPause(tasks, root.AppendASCII("hold-restart"), Fault::kRestarts);
    HoldAfterAFailedPause(tasks, root.AppendASCII("hold-heals"), Fault::kHeals);
  }
#endif
  PauseDropsTheQuestion(tasks, root.AppendASCII("question"));
  NewVaultOfTheSameAccount(tasks, root.AppendASCII("new-vault"));
  UpgradeAdoption(tasks, root.AppendASCII("upgrade"));
  LinkFaults(tasks, root.AppendASCII("faults"));
#if BUILDFLAG(IS_POSIX)
  // Each file the sync engine asks about, failing with EACCES (the call is refused) and with EIO (a read fails part-way).
  for (const int code : {EACCES, EIO}) {
    FileAnswers(tasks, root.AppendASCII("answers-marker-" + std::to_string(code)), Fails::kMarker, code);
    FileAnswers(tasks, root.AppendASCII("answers-notes-" + std::to_string(code)), Fails::kNotes, code);
    FileAnswers(tasks, root.AppendASCII("answers-backups-" + std::to_string(code)), Fails::kBackups, code);
    FileAnswers(tasks, root.AppendASCII("answers-themes-" + std::to_string(code)), Fails::kThemesFolder, code);
    FileAnswers(tasks, root.AppendASCII("answers-entry-" + std::to_string(code)), Fails::kThemeEntry, code);
  }
  TakeNeedsTheWholeTheme(root.AppendASCII("answers-take"));
  MovesAreRenames(root.AppendASCII("answers-rename"));
  UnknownLeftoverIsNotRolledBack(root.AppendASCII("answers-leftover"));
  SameCopiesNeedEveryByte(root.AppendASCII("answers-same"));
  CutShortListIsUnusable(root.AppendASCII("answers-cut"));
  UnlookedThemeHoldsRemovalsBack(tasks, root.AppendASCII("answers-unlooked"));
  MarkerFailingWhileFinishingEndsThePass(tasks, root.AppendASCII("answers-finishing"));
  AbandonedPassNeverSavesNotesItCouldNotRead(tasks, root.AppendASCII("answers-abandoned"));
  ThemeFolderIsLookedAtOnce(root.AppendASCII("answers-once"));
  FolderUnknownSavesNothing(tasks, root.AppendASCII("answers-unknown-finishing"), /*failing_open=*/2);
  FolderUnknownSavesNothing(tasks, root.AppendASCII("answers-unknown-snapshot"), /*failing_open=*/3);
  NotesNeedTheirMarker(tasks, root.AppendASCII("answers-needs-marker"));
  UncomparedCopyDropsNoBackup(root.AppendASCII("answers-uncompared"));
  OffNeedsTheMarkerToFinishATake(tasks, root.AppendASCII("answers-off"));
  FinishedTakeMovesTheBase(tasks, root.AppendASCII("answers-finished-take"));
  FinishedTakeRenewsTheMarker(tasks, root.AppendASCII("answers5-renewed-marker"));
  FinishedTakeKeepsNoDelete(tasks, root.AppendASCII("answers5-no-delete"));
  FinishedTakeNeedsTheMarker(tasks, root.AppendASCII("answers5-no-marker"));
  OffLeavesATakeOfAnotherFolder(tasks, root.AppendASCII("answers5-other-config"), OtherFolder::kConfig);
  OffLeavesATakeOfAnotherFolder(tasks, root.AppendASCII("answers5-other-no-marker"), OtherFolder::kNoMarker);
  OffLeavesATakeOfAnotherFolder(tasks, root.AppendASCII("answers5-other-marker"), OtherFolder::kOtherMarker);
  OffWhilePlanWaitsWithAnUnfinishedTake(tasks, root.AppendASCII("answers5-plan-waits"));
  FolderUnknownIsNotTheLoadedNotes(tasks, root.AppendASCII("answers-unknown-then-off"));
  OffWithAnUnfinishedTake(tasks, root.AppendASCII("answers-off-unfinished"));
  if (geteuid() != 0) UndeletableRepeatDropsNoBackup(root.AppendASCII("answers-repeat"));
  TwoTakesRenewTheMarkerFirst(tasks, root.AppendASCII("answers6-two-takes"));
  DownloadOverABaseIsRecorded(tasks, root.AppendASCII("answers6-recorded-download"));
  DownloadOverABaseThenARemoteEdit(tasks, root.AppendASCII("answers6-download-then-edit"));
  RecordedDownloadIsFinished(tasks, root.AppendASCII("answers6-finished-download"));
  OffLeavesATakeOfAnOlderCopy(tasks, root.AppendASCII("answers6-older-copy"));
  UnusableSnapshotSavesNoErasedTake(tasks, root.AppendASCII("answers6-unusable"));
  QuietPassKeepsTheMarker(tasks, root.AppendASCII("answers6-quiet"));
  OlderCopyIsNotPutBackOnThePlan(tasks, root.AppendASCII("answers7-older-copy-plan"));
  BaseMovedWithNothingWrittenRenewsTheMarker(tasks, root.AppendASCII("answers7-base-moved"));
  LinkedThemesFolderKeepsTheTakeRecord(root.AppendASCII("answers7-linked"));
  CancelDuringTheNotesStopsARemoval(root.AppendASCII("answers7-cancel-remove"));
  if (geteuid() != 0) {
    NotesProblemStaysAfterTheMarkerWasRenewed(tasks, root.AppendASCII("answers7-notes-on"), /*off=*/false);
    NotesProblemStaysAfterTheMarkerWasRenewed(tasks, root.AppendASCII("answers7-notes-off"), /*off=*/true);
  }
#endif
  MoveTheThemes(tasks, root.AppendASCII("move"));
  MoveForAChangedParty(tasks, root.AppendASCII("move-changed"));
  MoveWithAThemeRemovedMeanwhile(tasks, root.AppendASCII("move-removed"));
  MoveLostWithTheDisk(tasks, root.AppendASCII("move-lost"));
  OnlyTheLink(tasks, root.AppendASCII("only-the-link"));
  OnlyTheLinkWhileLookedAt(tasks, root.AppendASCII("only-the-link-while-looked-at"));
  OnlyTheLinkUnconfirmed(tasks, root.AppendASCII("only-the-link-unconfirmed"));
  for (const int outcome : {0, 1, 2, 3}) {
    MoveUnconfirmedRunsNothing(tasks, root.AppendASCII("move-unconfirmed-" + std::to_string(outcome)), /*malformed_no_notes=*/false, outcome, /*landed=*/false);
  }
  MoveUnconfirmedRunsNothing(tasks, root.AppendASCII("move-unconfirmed-landed"), /*malformed_no_notes=*/false, /*outcome=*/0, /*landed=*/true);
  MoveUnconfirmedRunsNothing(tasks, root.AppendASCII("move-unconfirmed-malformed-absent"), /*malformed_no_notes=*/true, /*outcome=*/2, /*landed=*/false);
  MoveUnconfirmedRunsNothing(tasks, root.AppendASCII("move-unconfirmed-malformed-new"), /*malformed_no_notes=*/true, /*outcome=*/0, /*landed=*/false);
  MoveWaitsForAFreshPull(tasks, root.AppendASCII("move-fresh-pull-deleted"), /*deleted=*/true);
  MoveWaitsForAFreshPull(tasks, root.AppendASCII("move-fresh-pull-edited"), /*deleted=*/false);
  MoveDoesNotWriteOverANewerLink(tasks, root.AppendASCII("move-newer"));
  MoveChecksThePlaceNow(tasks, root.AppendASCII("move-place"));
  MoveKeepsBothCopies(tasks, root.AppendASCII("move-copies-vault"), /*edit_vault=*/true, /*same_account=*/false);
  MoveKeepsBothCopies(tasks, root.AppendASCII("move-copies-here"), /*edit_vault=*/false, /*same_account=*/false);
  MoveKeepsBothCopies(tasks, root.AppendASCII("move-copies-same-vault"), /*edit_vault=*/true, /*same_account=*/true);
  MoveJudgesAPullByWhenItWasAsked(tasks, root.AppendASCII("move-pull-asked"));
  MoveForgetsTheBaseOnDisk(tasks, root.AppendASCII("move-forgets-base"));
#if BUILDFLAG(IS_POSIX)
  if (geteuid() != 0) {
    MoveForgetsAHeldMassDeletion(tasks, root.AppendASCII("move-forgets-held"), /*notes_fail=*/false);
    MoveForgetsAHeldMassDeletion(tasks, root.AppendASCII("move-notes-fail"), /*notes_fail=*/true);
  }
#endif
  MoveNamesTheVaultOpenNow(tasks, root.AppendASCII("move-vault-now"));
  MoveThenAFailedNotesRead(tasks, root.AppendASCII("move-notes-read"));
  MoveGivesUpWaitingForTheVault(tasks, root.AppendASCII("move-gives-up"));
  LinkLostWithTheDisk(tasks, root.AppendASCII("link-lost"));
  MemoryFieldsMustAllParse(tasks, root.AppendASCII("notes-parse"));
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
