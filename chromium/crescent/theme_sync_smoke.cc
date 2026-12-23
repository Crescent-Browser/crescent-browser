// Copyright 2026 Crescent Authors. MIT License.
// Theme sync in the browser (theme_sync_host.h, theme_sync_files.h): two computers' config folders, each with its own host: one the Hub's, one that joined it (its
// own device and replica, paired, behind the replica's guard, sending what it queued as the browser does), with real files in a temporary directory and mock time.
// The switch, sending and downloading, edits both ways and at once, deleting with a copy kept, the question before every synced theme is deleted (both answers),
// the marker in the themes folder, a move of the Hub, a restart, what is left alone, and what happens when a write fails, is cut short or the switch is flicked
// while a pass runs. Synthetic data only; no network, browser or Profile.
#include <stdio.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <map>
#include <memory>
#include <optional>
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
#include "build/build_config.h"
#include "base/memory/raw_ptr.h"
#include "base/task/sequenced_task_runner.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "crescent/smoke_files.h"
#include "crescent/theme_sync_files.h"
#include "crescent/theme_sync_host.h"
#include "crescent/theme_test_support.h"
#include <native/core/sync/desktop.h>
#include <native/core/sync/desktop_replica.h>
#include <native/core/sync/providers/openssl_crypto.h>
#include <native/core/sync/store.h>

#if BUILDFLAG(IS_POSIX)
#include <sys/stat.h>
#endif

namespace {

namespace sync = crescent::sync;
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
    if (action == "command") Check(Hub::Ok(sync::ParseJson(answer)), "the replica's guard takes a theme command: " + answer);
    return answer;
  }

  raw_ptr<Hub> hub;
  sync::MemoryStore store;
  sync::DesktopReplica::Config config;
  std::unique_ptr<sync::DesktopReplica> replica;
  bool up = true;  // the Hub answers
};

struct Computer {
  Computer(Hub* hub, const base::FilePath& root) : hub(hub), config(root.AppendASCII("config")), memory(root.AppendASCII("memory.json")) {
    CHECK(base::CreateDirectory(config));
    place.available = true;
  }

  void Join() { joined = std::make_unique<Joined>(hub); }
  void Start() {
    ThemeSyncHost::Options options;
    options.place = base::BindRepeating(
        [](Computer* computer) {
          ++computer->looks;
          return computer->place;
        },
        base::Unretained(this));
    options.call = base::BindRepeating(&Computer::Ask, base::Unretained(this));
    options.file_runner = base::SequencedTaskRunner::GetCurrentDefault();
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
  }
  // The vault, as this computer reaches it. A move of the Hub can be made to start while an answer is on its way.
  void Ask(const std::string& action, const std::string& args, base::OnceCallback<void(std::string)> done) {
    const bool command = action == "command";
    if (command) {
      ++hub->commands;
      if (on_command) std::move(on_command).Run();
    }
    std::string answer;
    if (command && hub->refuse) {
      answer = "{\"ok\":false}";
    } else if (command && hub->swallow) {
      answer = "{\"ok\":true}";
    } else {
      answer = joined ? joined->Ask(action, args) : hub->hub->CallText(action, args);
    }
    if ((command && move_at_command) || (!move_at_records.empty() && action == "themeRecords" && answer.find(move_at_records) != std::string::npos)) {
      place.held = true;
    }
    base::OnceClosure reply = base::BindOnce(std::move(done), std::move(answer));
    if (command && hold_commands) {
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
  void Restart() {
    host.reset();
    held_answers.clear();
    if (joined) joined->Restart();
    Start();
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
  ThemeSyncHost::Place place;
  bool move_at_command = false;  // a move starts as the next command is asked
  std::string move_at_records;   // or as the records first hold this
  bool hold_commands = false;    // their answers wait for Answer()
  base::OnceClosure on_command;  // runs once, as the next command is asked
  std::vector<base::OnceClosure> held_answers;
  int wrote = 0;
  int looks = 0;
  std::unique_ptr<ThemeSyncHost> host;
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
  Check(hub.Deleted("three") && !b.Has("three"), "a theme removed while Crescent was closed is deleted everywhere");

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

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  TestTimeouts::Initialize();
  base::test::TaskEnvironment tasks(base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  Run(tasks);
  base::ScopedTempDir temp;
  CHECK(temp.CreateUniqueTempDir());
  const base::FilePath root = base::MakeAbsoluteFilePath(temp.GetPath());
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
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
