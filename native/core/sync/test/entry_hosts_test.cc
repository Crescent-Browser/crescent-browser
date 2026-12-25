// Copyright 2026 Crescent Authors. MIT License.
// Entry sync of all the files together, and of the modes (entry_hosts.h; docs/plans/v0.2/entry-sync.md, rows 6 and 7): two and three computers with real files, each with its own
// commands.jsonc, over a real Hub, driven one task at a time as the browser does it (chromium/crescent/config_entries.cc). What one file's passes do is entry_host_test.cc's.
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/loader.h"
#include "native/core/config/toml.h"
#include "native/core/fs/fs.h"
#include "native/core/sync/entry_files.h"
#include "native/core/sync/entry_hosts.h"
#include "native/core/sync/entry_modes.h"
#include "native/core/sync/entry_tables.h"
#include "native/core/sync/test/entry_net.h"

using namespace crescent::sync;
using crescent::sync::entry_test::Net;
namespace config = crescent::config;
namespace fs = crescent::fs;
namespace stdfs = std::filesystem;

namespace {

int g_failures = 0, g_checks = 0;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  if (g_failures <= 40) std::fprintf(stderr, "FAIL %s\n", what.c_str());
}

using Kind = EntryTask::Kind;
using Question = EntryStep::Question;
using Strings = std::vector<std::string>;

const char kSettings[] = "settings.toml", kRules[] = "rules.toml", kMenus[] = "menus.toml", kLayout[] = "layout.toml", kCommands[] = "commands.jsonc", kLocalCommands[] = "local/commands.jsonc", kFocus[] = "modes/focus.toml", kDeep[] = "modes/deep.toml";

void Put(const std::string& path, const std::string& text) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << text;
}
std::string Get(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  std::stringstream all;
  all << in.rdbuf();
  return all.str();
}
bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
std::string Shown(const Strings& lines) {
  std::string all;
  for (const std::string& line : lines) all += "\n  " + line;
  return all;
}

const char kPage[] = R"({"commands": [{"id": "user.docs", "title": "Docs", "url": "https://docs.example/"}]})";
const char kProgram[] = R"({"commands": [{"id": "user.docs", "title": "Docs", "run": ["/usr/bin/true"]}]})";

struct Computer {
  Computer(Net* net, size_t index, int64_t* clock) : net(net), index(index), clock(clock) {
    std::string name = stdfs::temp_directory_path().string() + "/crescent-hosts-XXXXXX";
    root = mkdtemp(name.data());
    config = root + "/config";
    stdfs::create_directories(config + "/local");
    place.available = place.on = true;
    place.owner.kind = ConfigOwnerRead::Kind::kPresent;
    place.owner.owner = ConfigOwner{"person", net->VaultId()};
    place.party = ConfigParty{"person", index == 0 ? std::string() : net->VaultId()};
    Commands(kPage);
    Restart();
  }
  Computer(const Computer&) = delete;
  Computer& operator=(const Computer&) = delete;
  ~Computer() {
    std::error_code ignored;
    stdfs::remove_all(root, ignored);
  }
  void Restart() { hosts = std::make_unique<EntryHosts>(net->provider.table(), kept, EntryFileAdapters(config::PatternNormalizer(), config::SiteNormalizer())); }
  void Commands(const std::string& text) { commands = text; }
  // Those of commands.jsonc once there is one, with local/commands.jsonc over it, as the browser reads them again for every look.
  EntryCommands CommandsNow() const {
    EntryCommands now;
    now.known = commands_known;
    if (!commands_known) return now;
    const auto read = [](const char* name, const std::string& text) {
      config::LayerInput input;
      input.name = name;
      input.user.kind = config::UserRead::Kind::kContent;
      input.user.text = text;
      return config::LoadLayer(input);
    };
    const config::LayerOutput shared = read(kCommands, There(kCommands) ? Text(kCommands) : commands), local = read(kLocalCommands, There(kLocalCommands) ? Text(kLocalCommands) : "{}");
    now.entries = config::CombineCommandFiles(shared.merged, shared.command_origins, local.merged, local.command_origins, config::SiteNormalizer(), nullptr).resolved.entries;
    now.ids = config::KeyIdsOf(now.entries);
    return now;
  }
  std::unique_ptr<EntryAdapter> AdapterOf(const std::string& file) const {
    if (file == kRules) return MakeRulesAdapter(config::PatternNormalizer());
    if (file == kLayout) return MakeLayoutAdapter(CommandsNow());
    if (file == kCommands) return MakeCommandsAdapter(config::SiteNormalizer(), homes, config::ParseJsonc(There(kLocalCommands) ? Text(kLocalCommands) : "").value);
    if (file.starts_with(kEntryModesFolder)) return MakeModeAdapter(file.substr(6, file.size() - 11), config::PatternNormalizer());
    return file == kMenus ? MakeMenusAdapter(CommandsNow()) : MakeSettingsAdapter();
  }

  void Save(const std::string& file, const std::string& text) {
    if (file.starts_with(kEntryModesFolder)) stdfs::create_directory(config + "/modes");
    Put(config + "/" + file, text);
  }
  bool There(const std::string& file) const { return stdfs::exists(stdfs::symlink_status(config + "/" + file)); }
  void Remove(const std::string& file) { stdfs::remove(config + "/" + file); }
  std::string Text(const std::string& file) const { return Get(config + "/" + file); }
  static fs::Folder Open(const std::string& path) {
    fs::OpenResult opened;
    return fs::Folder::Open(path, &opened);
  }
  EntryNotes Notes() const {
    EntryNotes notes;
    Check(ReadEntryNotesFile(Open(root), "notes.json", &notes) == EntryNotesRead::kOk, "the notes can be read");
    return notes;
  }
  bool SaveNotes(EntryNotes* notes) const { return SaveEntryNotesFile(Open(root), "notes.json", notes); }
  SetEntryAside Aside() {
    return [this](const std::string& name, EntryAside) {
      std::error_code failed;
      stdfs::rename(config + "/" + name, root + "/aside-" + std::to_string(++aside), failed);
      return !failed;
    };
  }
  EntryModeHands ModeHands() {
    EntryModeHands hands;
    hands.keep_copy = [](const std::string&) { return true; };
    hands.set_aside = [this](const fs::Folder&, const std::string&, const std::string& name, EntryAside) { return Aside()("modes/" + name, EntryAside::kReplaced); };
    hands.save_notes = [this](EntryNotes* next) { return SaveNotes(next); };
    hands.still_wanted = still_wanted;
    return hands;
  }
  std::string FreshId() {
    const std::string id = std::to_string(++ids) + std::to_string(index);
    return std::string(32 - id.size(), '0') + id;
  }
  std::optional<RecordMarker> Marker() const { return ParseRecordMarker(Get(config + "/.sync-marker")); }

  EntryLook DoRead(const EntryTask& task) {
    EntryLook look;
    look.notes = Notes();
    const EntryNotes on_disk = look.notes;
    look.notes_lost = CheckEntryNotes(task.checkpoint, task.row_keys, FreshId(), &look.notes) == EntryNotesCheck::kLost;
    const EntryPreparation prepared = PrepareEntryNotes(task.vault, task.device, config, task.told, true, Marker(), FreshId(), task.row_keys, &look.notes);
    look.folder_changed = prepared.folder_changed;
    if (prepared.marker) Put(config + "/.sync-marker", FormatRecordMarker(*prepared.marker)), ++markers;
    if (!(look.notes == on_disk)) SaveNotes(&look.notes);
    if (task.file == kEntryModesFile) {
      look.settled = SettleModeFiles(Open(config), config, net->provider.table(), config::PatternNormalizer(), ModeHands(), &look.notes);
      look.file = ReadModeFiles(Open(config), config::PatternNormalizer(), look.notes, task.row_keys, &look.modes);
      return look;
    }
    const auto adapter = AdapterOf(task.file);
    look.settled = SettleEntryFile(Open(config), config, net->provider.table(), *adapter, Aside(), [this](EntryNotes* next) { return SaveNotes(next); }, &look.notes);
    if (look.settled) look.file = ReadEntryFile(Open(config), *adapter);
    return look;
  }
  EntryWritten DoWrite(const EntryTask& task) {
    EntryWritten written;
    written.problem = write_problem;
    if (!written.problem.empty()) return written;
    written.result.outcome = EntryWrite::kChanged;
    if (!(Notes() == last.notes)) return written;
    written.notes = last.notes;
    const bool modes = task.file == kEntryModesFile;
    const auto adapter = AdapterOf(task.file);
    std::map<std::string, std::string> held;
    const std::vector<EntryStep> steps = modes ? WritableModeSteps(net->provider.table(), config::PatternNormalizer(), last.file, last.modes, task.steps, &held)
                                               : WritableEntrySteps(net->provider.table(), *adapter, last.file, task.steps, &held);
    EntryNotes planned = written.notes;
    if (EntryBasesMove(steps, planned)) {
      planned.marker = NextEntryMarker(planned, Marker(), FreshId());
      Put(config + "/.sync-marker", FormatRecordMarker(planned.marker));
      ++markers;
    }
    NoteEntryPlan(steps, &planned);
    if (!(planned == written.notes)) {
      SaveNotes(&planned);
      written.notes = planned;
    }
    if (before_write) before_write();
    if (modes) {
      EntryModesWritten all = WriteModeFiles(Open(config), config, net->provider.table(), config::PatternNormalizer(), last.file, last.modes, steps, ModeHands(), &written.notes);
      written.result = std::move(all.result);
      written.files = std::move(all.files);
    } else {
      written.result = WriteEntryFile(Open(config), config, net->provider.table(), *adapter, last.file, steps, [this] { return copies; }, Aside(), [this](EntryNotes* next) { return SaveNotes(next); }, &written.notes);
    }
    written.result.held.insert(held.begin(), held.end());
    if (written.result.outcome == EntryWrite::kWritten) writes.push_back(task.file);
    return written;
  }
  EntryNoted DoNote(const EntryTask& task) {
    EntryNoted noted;
    noted.notes = Notes();
    if (task.change.kind == EntryNoteChange::Kind::kSend && !EntrySendHolds(net->provider.table(), *AdapterOf(task.file), Open(config), Marker(), task.folder, task.change.step, noted.notes, task.modes)) {
      noted.changed = true;
      return noted;
    }
    ChangeEntryNote(task.change, &noted.notes);
    SaveNotes(&noted.notes);
    return noted;
  }
  std::string DoAsk(const EntryTask& task) {
    if (task.action == "entryCommand") {
      Check(EntryLastLook(net->provider.table(), *AdapterOf(task.file), Open(config), Marker(), task.folder, task.change.step, task.marker, task.modes), "the last look finds what the step was made from: " + task.change.step.key);
      sent.push_back(task.args);
    }
    if (task.action == "status" && index != 0) net->Pull(index);
    if (task.action == "flush" && index == 0) return net->Text(0, "sync");
    if (task.action == "entryRecords" && full) {  // the library has no room
      Json rows = ParseJson(net->Text(index, task.action, task.args), Net::Loose());
      rows.Set("stateBudget", int64_t{1});
      return CanonicalJson(rows);
    }
    if (index == 0) return net->Text(0, task.action, task.args);
    return AskReplicaForRecords([this](const std::string& action, const std::string& args) { return net->Text(index, action, args); }, task.action, task.args);
  }
  void Pass() {
    EntryTask task = hosts->Look(place, *clock);
    while (task.kind != Kind::kNone) {
      Check(++tasks < 1000000 && hosts->busy(), "the rounds end");
      if (tasks >= 1000000) return;
      const EntryTask now = task;
      if (before) before(now);
      if (hosts->cancelled()) {  // the browser's token is set: nothing of it is done any more
        ++cancelled;
        hosts->GiveUp();
        break;
      }
      if (now.kind == Kind::kAsk) {
        task = hosts->Answered(DoAsk(now), place, *clock);
      } else if (now.kind == Kind::kRead) {
        files.push_back(now.file);
        last = DoRead(now);
        task = hosts->Read(last, place, *clock);
      } else if (now.kind == Kind::kWrite) {
        const bool silent = no_answer && now.file == kCommands;
        EntryWritten written = silent && !lands ? EntryWritten() : DoWrite(now);
        if (silent) {  // the browser does not wait for ever
          hosts->GiveUp();
          kept = hosts->kept();
          break;
        }
        task = hosts->Written(std::move(written), place, *clock);
      } else {
        task = hosts->Noted(DoNote(now), place, *clock);
      }
      kept = hosts->kept();
    }
    Check(!hosts->busy(), "a round has an end");
  }
  void Run(int passes = 8) {
    for (int i = 0; i < passes; ++i) {
      Pass();
      const std::optional<int64_t> next = hosts->look_in();
      *clock += std::max<int64_t>(next.value_or(1000), 1000);
      if (next.value_or(kEntryLookEveryMillis) >= kEntryLookEveryMillis && !hosts->view().waiting) return;
    }
  }
  std::map<std::string, EntryShown> Entries() const {
    std::map<std::string, EntryShown> all;
    for (const EntryShown& entry : hosts->view().entries) all[entry.key] = entry;
    return all;
  }
  std::string ReasonOf(const std::string& key) const {
    const auto all = Entries();
    const auto found = all.find(key);
    return found == all.end() ? "no such entry" : found->second.reason;
  }
  bool Synced(const std::string& key) const {
    const auto all = Entries();
    const auto found = all.find(key);
    return found != all.end() && found->second.synced;
  }
  Strings AskedOf(Question question, EntryKind kind) const {
    Strings all;
    for (const EntryShown& entry : EntriesAsked(hosts->view(), question, kind)) all.push_back(entry.id);
    return all;
  }
  void Say(Question question, EntryKind kind, bool use_here) { hosts->Answer(EntriesAsked(hosts->view(), question, kind), use_here); }
  std::set<std::string> Arrived() const {
    const EntryNotes notes = Notes();
    return ArrivedMenuNodes(Crypto(net->provider.table()), &notes, config::Parse(Text(kMenus)).value, config::Parse(Text("local/menus.toml")).value);
  }
  Strings Lines() const { return EntryLines(hosts->view()); }

  Net* net;
  const size_t index;
  int64_t* const clock;
  std::string root, config;
  EntryPlace place;
  EntryKept kept;
  std::string commands;  // while there is no commands.jsonc
  Strings homes = {"/Users/me"};
  std::unique_ptr<EntryHosts> hosts;
  EntryLook last;
  std::function<void(const EntryTask&)> before;
  std::string write_problem;
  bool full = false;
  bool commands_known = true;  // false: local/ leads nowhere
  bool copies = true;                     // of the file, before it is replaced
  bool no_answer = false, lands = false;  // to a write of commands.jsonc, and whether it was made all the same
  std::function<void()> before_write;  // between the last look at the notes and the write
  std::function<bool()> still_wanted;
  Strings sent, writes, files;
  int aside = 0, ids = 0, tasks = 0, markers = 0, cancelled = 0;
};

struct World {
  explicit World(int joined = 1) : net(joined) {
    for (size_t i = 0; i <= static_cast<size_t>(joined); ++i) computers.push_back(std::make_unique<Computer>(&net, i, &clock));
  }
  ~World() { Check(net.broken.empty(), "the net: " + net.broken); }
  Computer& operator[](size_t i) { return *computers[i]; }
  void All(int rounds = 3) {
    for (int i = 0; i < rounds; ++i) {
      for (const auto& computer : computers) computer->Run();
    }
  }
  size_t Work() const {
    size_t all = 0;
    for (const auto& computer : computers) all += computer->sent.size() + computer->writes.size() + static_cast<size_t>(computer->markers);
    return all;
  }
  // Nobody edits anything: nothing is sent, written or noted any more.
  void Rests(const std::string& what) {
    const size_t before = Work();
    const EntryNotes first = computers[0]->Notes(), second = computers[1]->Notes();
    All(3);
    Check(Work() == before && computers[0]->Notes() == first && computers[1]->Notes() == second, what + ": and then nothing goes back and forth");
  }
  bool SentAnything(const std::string& part) const {
    return std::any_of(computers.begin(), computers.end(), [&](const auto& computer) { return std::any_of(computer->sent.begin(), computer->sent.end(), [&](const std::string& args) { return Has(args, part); }); });
  }
  Net net;
  int64_t clock = 1000000;
  std::vector<std::unique_ptr<Computer>> computers;
};

const char kRule[] = "# my rules\n[rule.figma]\nsite = \"figma.com\"  # the design tool\nspace = \"Design\"\n";
const char kMenu[] = "# my menu\n[menu.work]\ntitle = \"Work\"\n\n[menu.work.docs]\ncommand = \"user.docs\"\n";

// ============================================================================
// 1. Three files, one switch
// ============================================================================

void TestThreeFiles() {
  World w;
  w[0].Save(kSettings, "[peek]\ndim = \"strong\"\n");
  w[0].Save(kRules, kRule);
  w[0].Save(kMenus, kMenu);
  w[0].Save("local/menus.toml", "[menu.mine]\ntitle = \"Only here\"\n");
  w[0].Save("local/rules.toml", "[rule.mine]\nsite = \"only.here\"\npeek = true\n");
  w.All();
  Check(w[1].Text(kSettings).ends_with("[peek]\ndim = \"strong\"\n") && w[1].Text(kRules).ends_with("[rule.figma]\nsite = \"figma.com\"\nspace = \"Design\"\n") &&
            w[1].Text(kMenus).ends_with("[menu.work]\ntitle = \"Work\"\n\n[menu.work.docs]\ncommand = \"user.docs\"\n"),
        "all three arrive: " + w[1].Text(kRules) + w[1].Text(kMenus));
  Check(w[0].Text(kRules) == kRule && w[0].Text(kMenus) == kMenu, "and the files they came from stay as they are");
  for (const char* part : {"my rules", "design tool", "my menu", "only.here", "Only here", "mine"}) Check(!w.SentAnything(part), std::string("nothing of a comment or of local/ leaves: ") + part);
  Check(EntryCountText(w[1].hosts->view()) == "Settings: 1 synced\nRules: 1 synced\nMenus: 2 synced", "a line for each file: " + EntryCountText(w[1].hosts->view()));
  Check(w[1].hosts->view().on && w[1].hosts->view().problem.empty() && w[1].Lines().empty(), "and nothing else to say");
  w.Rests("three files");

  // An edit, with everything else of the other file as it was.
  w[1].Save(kRules, "# theirs\n" + w[1].Text(kRules) + "# the end\n");
  w[0].Save(kRules, "# my rules\n[rule.figma]\nsite = \"figma.com\"  # the design tool\nspace = \"Work\"\n");
  w.All();
  Check(Has(w[1].Text(kRules), "# theirs\n") && w[1].Text(kRules).ends_with("space = \"Work\"\n# the end\n"), "one field changes, and no other byte: " + w[1].Text(kRules));

  // One file that cannot be read holds its own entries only.
  w[0].Save(kRules, "[rule.\n");
  w[0].Save(kSettings, "[peek]\ndim = \"light\"\n");
  w[0].Save(kMenus, "# my menu\n[menu.work]\ntitle = \"Office\"\n\n[menu.work.docs]\ncommand = \"user.docs\"\n");
  w.All();
  Check(w[0].Lines() == Strings{"rules.toml has a mistake that stops Crescent from reading it. Nothing in it syncs until it is fixed."}, "the broken file is named" + Shown(w[0].Lines()));
  Check(Has(w[1].Text(kSettings), "light") && Has(w[1].Text(kMenus), "Office") && Has(w[1].Text(kRules), "Work"), "the other two go on");
  w[0].Save(kMenus, "menu = 3\n");
  w[0].Save(kRules, w[1].Text(kRules));
  stdfs::permissions(w[1].config + "/" + kRules, stdfs::perms::owner_read);
  w[1].Save(kSettings, "[peek]\ndim = \"strong\"\n");
  w.All();
  Check(Has(w[0].Text(kSettings), "strong") && w[0].AskedOf(Question::kGone, EntryKind::kMenu).empty() && Has(w[1].Text(kMenus), "Office"), "a file in which nothing can be found has lost nothing");
  // One that cannot be written, too.
  w[0].Save(kRules, "[rule.figma]\nsite = \"figma.com\"\nspace = \"Home\"\n");
  w[1].Save(kSettings, "[peek]\ndim = \"light\"\n");
  w.All();
  Check(Has(w[0].Text(kSettings), "light") && Has(w[1].Text(kRules), "\"Work\"") && Has(w[1].Lines().front(), "rules.toml is read-only"), "a file that is read-only holds its own" + Shown(w[1].Lines()));
  stdfs::permissions(w[1].config + "/" + kRules, stdfs::perms::owner_all);
  w.clock += 10 * 60 * 1000;
  w.All();
  Check(Has(w[1].Text(kRules), "\"Home\""), "until it can");
}

// A round is one pass to the browser: it stops where it is when the ground goes, and the next one begins anew.
void TestRounds() {
  World w;
  w[0].Save(kRules, kRule);
  w[0].Save(kMenus, kMenu);
  w[1].Save(kSettings, "[peek]\ndim = \"light\"\n");
  w.All();
  w[1].files.clear();
  w[1].Pass();
  Check(w[1].files == Strings{kSettings, kRules, kCommands, kMenus, kLayout, kEntryModesFile}, "one file after another");
  Check(w[1].hosts->look_in() == kEntryLookEveryMillis, "with nothing to do it looks again after a while");
  // Something changed while a round was under way, perhaps in a file that it was done with.
  int looks = 0;
  w[1].before = [&](const EntryTask& task) {
    EntryPlace elsewhere = w[1].place;
    elsewhere.on = false;
    Check(!w[1].hosts->BegunElsewhere(w[1].place) && w[1].hosts->BegunElsewhere(elsewhere), "each pass of a round knows where it was begun");
    if (task.kind == Kind::kRead && task.file == kSettings && ++looks == 1) w[1].hosts->Look(w[1].place, w.clock);
  };
  w[1].Pass();
  Check(!w[1].hosts->BegunElsewhere(EntryPlace()), "and none runs now");
  Check(looks == 1 && w[1].cancelled == 0 && w[1].hosts->look_in() == 0, "a look that is asked for meanwhile comes right after the round");
  w[1].before = nullptr;
  w[1].Pass();
  Check(w[1].hosts->look_in() == kEntryLookEveryMillis, "once");
  w[0].Save(kRules, "[rule.figma]\nsite = \"figma.com\"\nspace = \"Home\"\n");
  w[0].Run();
  int seen = 0;
  w[1].before = [&](const EntryTask& task) {
    if (task.kind != Kind::kWrite || task.file != kRules || ++seen != 1) return;
    w[1].place.on = false;  // the person turns it off right before the file is written
    w[1].hosts->Look(w[1].place, w.clock);
  };
  w[1].files.clear();
  w[1].Run();
  Check(w[1].cancelled == 1 && w[1].files.back() == kRules && Has(w[1].Text(kRules), "Design"), "nothing is written after the switch went off, and no other file is looked at");
  Check(w[1].hosts->view().entries.empty() && !w[1].hosts->view().on, "and the card is empty");
  w[1].before = nullptr;
  w[1].place.on = true;
  w[1].Run();
  Check(Has(w[1].Text(kRules), "Home"), "turned on again it goes on");
  // The notes are lost once, and every file asks for itself.
  w[1].Save(kRules, "[rule.figma]\nsite = \"figma.com\"\nspace = \"Mine\"\n");
  w[1].Save(kMenus, "[menu.work]\ntitle = \"Mine\"\n\n[menu.work.docs]\ncommand = \"user.docs\"\n");
  stdfs::remove(w[1].root + "/notes.json");
  w[1].Run();
  Check(w[1].AskedOf(Question::kDiffers, EntryKind::kRule) == Strings{"figma"} && w[1].AskedOf(Question::kDiffers, EntryKind::kMenu) == Strings{"work"}, "both files ask");
  const Strings lines = w[1].Lines();
  Check(std::count_if(lines.begin(), lines.end(), [](const std::string& line) { return Has(line, "was missing or old"); }) == 1, "and it is said once why" + Shown(lines));
  w[1].Say(Question::kDiffers, EntryKind::kRule, true);
  w[1].Say(Question::kDiffers, EntryKind::kMenu, false);
  w.All();
  Check(Has(w[0].Text(kRules), "Mine") && Has(w[1].Text(kMenus), "\"Work\""), "each answer is for its own file");
}

// ============================================================================
// 2. What stays
// ============================================================================

void TestHeld() {
  World w;
  w[0].Commands(R"({"commands": [{"id": "user.docs", "title": "Docs", "url": "https://docs.example/"}, {"id": "user.build", "title": "Build", "run": ["/usr/bin/true"]}, {"id": "user.only", "title": "Only", "url": "https://only.example/"}]})");
  w[0].Save(kMenus, "[menu.a]\ncommand = \"user.docs\"\n[menu.b]\ncommand = \"user.build\"\ntitle = \"Build it\"\n[menu.c]\ncommand = \"user.only\"\n[menu.d]\ntitle = \"ghp_0123456789abcdefghijklmnopqrstuvwxyz\"\n[menu.e]\norder = 4\n");
  w.All();
  Check(w[1].Text(kMenus).ends_with("[menu.a]\ncommand = \"user.docs\"\n") && !w.SentAnything("user.build") && !w.SentAnything("ghp_"), "only what may travel does: " + w[1].Text(kMenus));
  Check(w[0].Lines() == Strings{"“Build it” (b): Names a program on this computer.", "d: Looks like it holds a secret. Take it out, and this syncs.", "e: Has a mistake, so it is not sent."},
        "each is held with its reason, and no secret is said" + Shown(w[0].Lines()));
  Check(w[1].ReasonOf("cfg.menu.c") == kEntryUnknownCommand && w[1].Lines() == Strings{"c: Names a command that is not on this computer."}, "a command that the other computer lacks holds the row there" + Shown(w[1].Lines()));
  w.Rests("what is held");
  bool said = true;
  w[1].before = [&](const EntryTask&) { said = said && w[1].ReasonOf("cfg.menu.c") == kEntryUnknownCommand; };
  w[1].Pass();
  w[1].before = nullptr;
  Check(said, "and the reason does not come and go");
  // The command comes: as a page it is written, as a program it is not.
  w[1].Commands(R"({"commands": [{"id": "user.docs", "title": "Docs", "url": "https://docs.example/"}, {"id": "user.only", "title": "Only", "run": ["/usr/bin/true"]}]})");
  w.All();
  Check(w[1].ReasonOf("cfg.menu.c") == kEntryNamesProgram && !Has(w[1].Text(kMenus), "user.only"), "what is a program here is not written");
  w[1].Commands(R"({"commands": [{"id": "user.docs", "title": "Docs", "url": "https://docs.example/"}, {"id": "user.only", "title": "Only", "url": "https://only.example/"}]})");
  w.All();
  Check(w[1].Synced("cfg.menu.c") && Has(w[1].Text(kMenus), "user.only"), "and is once it is a page");
  // The id of an entry can be a secret, too. It is not sent, and not shown.
  w[0].Save(kRules, "[rule.ghp_0123456789abcdefghijklmnopqrstuvwxyz]\nsite = \"a.b\"\npeek = true\n");
  w.All();
  Check(!w.SentAnything("ghp_") && w[0].Lines().front() == "ghp_…: Looks like it holds a secret. Take it out, and this syncs." && EntryStatusId(w[0].hosts->view().entries.front()) == "rule.ghp_…", "an id that looks like a secret" + Shown(w[0].Lines()));
  // An entry written in a way Crescent does not change holds itself alone.
  w[1].Save(kRules, "rule.x.site = \"a.b\"\nrule.x.peek = true\n");
  w.All();
  w[0].Save(kRules, "[rule.x]\nsite = \"a.b\"\npeek = false\n\n[rule.y]\nsite = \"a.b\"\nkeep_loaded = true\n");
  w.All();
  Check(w[1].ReasonOf("cfg.rule.x") == kEntryNotEditable && w[1].Synced("cfg.rule.y") && Has(w[1].Text(kRules), "[rule.y]"), "one that cannot be written holds no other: " + w[1].Text(kRules));
  w.Rests("one that cannot be written");
}

// ============================================================================
// 3. Groups and rows
// ============================================================================

void TestParents() {
  const std::string group = "[menu.work]\ntitle = \"Work\"\n", docs = "[menu.work.docs]\ncommand = \"user.docs\"\n";
  {  // A row whose group is held at home arrives first, and waits for it.
    World w;
    w[0].Save(kMenus, "[menu.work]\ntitle = \"ghp_0123456789abcdefghijklmnopqrstuvwxyz\"\n" + docs);
    w.All();
    Check(w[1].ReasonOf("cfg.menu.work.docs") == kEntryNoGroup && !Has(w[1].Text(kMenus), "menu.work"), "a row without its group is not written" + Shown(w[1].Lines()));
    w.Rests("a row before its group");
    w[0].Save(kMenus, group + docs);
    w.All();
    Check(w[1].Text(kMenus).ends_with(group + "\n" + docs) && w[1].Synced("cfg.menu.work.docs"), "and comes with it: " + w[1].Text(kMenus));
    w.Rests("a row and its group");
  }
  const auto in_step = [&](World* w) {
    for (const auto& computer : w->computers) computer->Save(kMenus, group + docs);
    w->All();
    Check((*w)[0].Synced("cfg.menu.work") && (*w)[1].Synced("cfg.menu.work.docs"), "in step");
  };
  {  // A group goes with its row: one question at home, none at the other.
    World w;
    in_step(&w);
    w[0].Save(kMenus, "# empty\n");
    w[0].Run();
    Check(w[0].AskedOf(Question::kGone, EntryKind::kMenu) == Strings{"work", "work.docs"} && Has(w[1].Text(kMenus), "work"), "gone from the file: it is asked first");
    w[0].Say(Question::kGone, EntryKind::kMenu, true);
    int asked = 0;
    w[1].before = [&](const EntryTask&) { asked += !w[1].AskedOf(Question::kDiffers, EntryKind::kMenu).empty(); };
    for (int i = 0; i < 12; ++i) {  // a look at the other one between any two of its passes
      w[0].Pass();
      w.clock += 1000;
      w[1].Pass();
      w.clock += 1000;
    }
    w[1].before = nullptr;
    w.All();
    Check(!Has(w[1].Text(kMenus), "work") && asked == 0, "removed on all computers, and the other one asks nothing on the way: " + w[1].Text(kMenus));
    w.Rests("a group that is removed");
  }
  for (const bool use_here : {true, false}) {  // It is removed there, while a row in it was edited here.
    World w;
    in_step(&w);
    w[1].place.available = false;
    w[1].Run();
    w[1].Save(kMenus, group + "[menu.work.docs]\ncommand = \"user.docs\"\ntitle = \"Read\"\n");
    w[0].Save(kMenus, "# empty\n");
    w[0].Run();
    w[0].Say(Question::kGone, EntryKind::kMenu, true);
    w[0].Run();
    w[1].place.available = true;
    w[1].Run();
    Check(w[1].AskedOf(Question::kDiffers, EntryKind::kMenu) == Strings{"work", "work.docs"} && Has(w[1].Text(kMenus), "Read"), "the group and its row are asked about together" + Shown(w[1].AskedOf(Question::kDiffers, EntryKind::kMenu)));
    w[1].Say(Question::kDiffers, EntryKind::kMenu, use_here);
    w.All();
    Check(use_here ? Has(w[0].Text(kMenus), "Read") && Has(w[0].Text(kMenus), "[menu.work]") : !Has(w[1].Text(kMenus), "[menu"), "and go one way together: " + w[0].Text(kMenus) + "----\n" + w[1].Text(kMenus));
    w.Rests("a group and a row that was edited");
  }
  {  // A new row here, in a group that goes there.
    World w;
    in_step(&w);
    w[1].place.available = false;
    w[1].Run();
    w[1].Save(kMenus, group + docs + "[menu.work.more]\ncommand = \"tab.archive\"\n");
    w[0].Save(kMenus, "");
    w[0].Run();
    w[0].Say(Question::kGone, EntryKind::kMenu, true);
    w[0].Run();
    w[1].place.available = true;
    w[1].Run();
    Check(w[1].AskedOf(Question::kDiffers, EntryKind::kMenu) == Strings{"work"} && Has(w[1].Text(kMenus), "[menu.work]"), "the group is asked about for the row in it");
    w[1].Say(Question::kDiffers, EntryKind::kMenu, false);
    w.All();
    Check(w[1].ReasonOf("cfg.menu.work") == kEntryHoldsRows && Has(w[1].Text(kMenus), "[menu.work]"), "the others' cannot be done while the row is here" + Shown(w[1].Lines()));
    Check(w[0].ReasonOf("cfg.menu.work.more") == kEntryNoGroup, "and the row waits there");
    w.Rests("a group that holds a row");
    w[1].Save(kMenus, group);
    w.All();
    w[1].Say(Question::kGone, EntryKind::kMenu, true);
    w.All();
    Check(!Has(w[1].Text(kMenus), "[menu") && !Has(w[0].Text(kMenus), "[menu"), "until the row goes: " + w[1].Text(kMenus));
    w.Rests("a group that held a row");
  }
  {  // A new row here, in a group that is a row of its own there: Settings says what to do, and doing it is enough.
    World w;
    in_step(&w);
    w[1].place.available = false;
    w[1].Run();
    w[1].Save(kMenus, group + "[menu.work.more]\ncommand = \"tab.archive\"\n");
    w[0].Save(kMenus, "[menu.work]\ncommand = \"tab.duplicate\"\n");
    w[0].Run();
    w[0].Say(Question::kGone, EntryKind::kMenu, true);
    w[0].Run();
    w[1].place.available = true;
    w.All();
    Check(w[1].ReasonOf("cfg.menu.work") == kEntryHoldsRows && w[1].Lines().front() == "“Work” (work): No group any more on your other computers, but entries in it are still here. Take those out of it in menus.toml, and this follows.",
          "it is held, and says what to do" + Shown(w[1].Lines()));
    w.Rests("a group that is a row elsewhere");
    w[1].Save(kMenus, group + "[menu.more]\ncommand = \"tab.archive\"\n");
    w.All();
    Check(Has(w[1].Text(kMenus), "[menu.work]\ncommand = \"tab.duplicate\"\n") && Has(w[0].Text(kMenus), "[menu.more]"), "and follows once the row is elsewhere: " + w[1].Text(kMenus));
  }
  {  // The last override under an empty table goes, and nothing is left that syncs.
    World w;
    const std::string override = "[menu.tab.archive]\ntitle = \"Done\"\n";
    w[0].Save(kMenus, override);
    w[1].Save(kMenus, "[menu.tab]\n" + override);
    w.All();
    w[0].Save(kMenus, "# empty\n");
    w[0].Run();
    w[0].Say(Question::kGone, EntryKind::kMenu, true);
    w.All();
    Check(!Has(w[1].Text(kMenus), "archive") && Has(w[1].Text(kMenus), "[menu.tab]") && w[1].hosts->view().entries.empty() && w[1].Lines().empty(), "it goes: " + w[1].Text(kMenus) + Shown(w[1].Lines()));
    w.Rests("an empty table");
  }
  {  // A node that both files of a computer have.
    World w;
    w[1].Save("local/menus.toml", "[menu.work]\ntitle = \"Mine\"\n");
    in_step(&w);
    w[0].Save(kMenus, "[menu.work]\ntitle = \"Office\"\n" + docs);
    w.All();
    Check(Has(w[1].Text(kMenus), "Office") && w[1].Text("local/menus.toml") == "[menu.work]\ntitle = \"Mine\"\n" && !w.SentAnything("Mine"), "the shared one changes below the local one, which stays");
    w[0].Save(kMenus, "");
    w[0].Run();
    w[0].Say(Question::kGone, EntryKind::kMenu, true);
    w.All();
    Check(!Has(w[1].Text(kMenus), "[menu") && Has(w[1].Text("local/menus.toml"), "Mine"), "and goes alone");
    w.Rests("a node in both files");
  }
}

// ============================================================================
// 4. Where a row came from
// ============================================================================

void TestArrived() {
  World w;
  w[0].Save(kMenus, kMenu);
  w.All();
  const std::set<std::string> both = {"work", "work.docs"};
  Check(w[0].Arrived().empty() && w[1].Arrived() == both, "what arrived is known, and what a person wrote is theirs");
  // The command becomes a program on the computer it arrived at. Nothing is sent or taken for that; the bar asks again (menu_file_entries.h).
  w[1].Commands(kProgram);
  w.All();
  Check(w[1].Arrived() == both && w[1].Synced("cfg.menu.work.docs") && Has(w[1].Text(kMenus), "user.docs"), "the row stays, and is still one that arrived");
  w.Rests("a command that became a program");
  w[0].Save(kMenus, "[menu.work]\ntitle = \"Work\"\n\n[menu.work.docs]\ncommand = \"user.docs\"\ntitle = \"Read\"\n");
  w.All();
  Check(w[1].ReasonOf("cfg.menu.work.docs") == kEntryNamesProgram && !Has(w[1].Text(kMenus), "Read"), "a change of it is not written any more");
  w[1].Commands(kPage);
  w.All();
  Check(Has(w[1].Text(kMenus), "Read") && w[1].Arrived() == both, "until it is a page again");
  // Taken out there while it starts a program here, it stays.
  w[1].Commands(kProgram);
  const std::string whole = w[0].Text(kMenus), arrived = w[1].Text(kMenus);
  w[0].Save(kMenus, "[menu.work]\ntitle = \"Work\"\n");
  w[0].Run();
  w[0].Say(Question::kGone, EntryKind::kMenu, true);
  w.All();
  Check(w[1].ReasonOf("cfg.menu.work.docs") == kEntryProgramStays && w[1].Text(kMenus) == arrived && w[1].Lines() == Strings{"“Read” (work.docs): Taken out on your other computers. It names a program on this computer, so it stays here."},
        "what names a program here is not removed from elsewhere" + Shown(w[1].Lines()));
  w.Rests("a removal that is held");
  w[1].Commands(kPage);
  w.All();
  Check(!Has(w[1].Text(kMenus), "docs"), "and goes once it is a page");
  w[0].Save(kMenus, whole);
  w.All();
  Check(Has(w[1].Text(kMenus), "Read") && w[1].Arrived() == both, "and comes back");
  // Edited here, it is this computer's own; and at the other one it arrives.
  w[1].Save(kMenus, "[menu.work]\ntitle = \"Work\"\n\n[menu.work.docs]\ncommand = \"user.docs\"\ntitle = \"Mine\"\n");
  Check(w[1].Arrived() == std::set<std::string>{"work"}, "from the moment it is edited");
  w.All();
  Check(w[1].Arrived() == std::set<std::string>{"work"} && w[0].Arrived() == std::set<std::string>{"work.docs"}, "and after it was sent");
  w[1].Save("local/menus.toml", "[menu.work]\ntitle = \"Here\"\n");
  Check(w[1].Arrived().empty(), "a node of local/menus.toml is this computer's own");
  // Lost notes: every row counts as arrived.
  stdfs::remove(w[0].root + "/notes.json");
  w[0].Run();
  Check(w[0].Arrived() == both, "without the notes every row counts as arrived");
  w.All();
  Check(w[0].Arrived() == both, "and still does when all is in step");
}

// Another computer takes a row out. After this one looked at the menu, and before it writes, local/commands.jsonc makes the command of the row a program here.
void TestAProgramBeforeTheWrite() {
  World w;
  w[0].Save(kMenus, kMenu);
  w.All();
  const std::string arrived = w[1].Text(kMenus);
  w[0].Save(kMenus, "[menu.work]\ntitle = \"Work\"\n");
  w[0].Run();
  w[0].Say(Question::kGone, EntryKind::kMenu, true);
  w[0].Run();
  int times = 0;
  w[1].before = [&](const EntryTask& task) {
    if (task.kind == Kind::kWrite && task.file == kMenus && times++ == 0) w[1].Save(kLocalCommands, R"({"commands": [{"id": "user.docs", "title": "Docs", "run": ["/usr/bin/true"]}]})");
  };
  w.All();
  Check(times > 0 && w[1].Text(kMenus) == arrived && w[1].ReasonOf("cfg.menu.work.docs") == kEntryProgramStays, "the row stays, and it is said why: " + w[1].ReasonOf("cfg.menu.work.docs"));
  w[1].before = nullptr;
  w.Rests("a removal that is held at the write");
  w[1].Remove(kLocalCommands);
  w.All();
  Check(!Has(w[1].Text(kMenus), "docs"), "and goes once it is a page again");
}

// The same while local/ leads nowhere.
void TestARemovalWaitsForTheCommands() {
  World w;
  w[0].Save(kMenus, kMenu);
  w.All();
  const std::string arrived = w[1].Text(kMenus);
  w[1].commands_known = false;
  w[0].Save(kMenus, "[menu.work]\ntitle = \"Work\"\n");
  w[0].Run();
  w[0].Say(Question::kGone, EntryKind::kMenu, true);
  w.All();
  Check(w[1].Text(kMenus) == arrived && w[1].ReasonOf("cfg.menu.work.docs") == kEntryUnknownCommand, "the row stays: " + w[1].ReasonOf("cfg.menu.work.docs"));
  w.Rests("a removal that waits for the commands");
  w[1].commands_known = true;
  w.All();
  Check(!Has(w[1].Text(kMenus), "docs"), "and goes when they are known");
}

// ============================================================================
// 5. Many entries, and words
// ============================================================================

void TestMany() {
  World w;
  std::string rules, menus = "[menu.g]\ntitle = \"G\"\n";
  for (int i = 100; i < 300; ++i) rules += "[rule.r" + std::to_string(i) + "]\nsite = \"b.c\"\nspace = \"S" + std::to_string(i) + "\"\n";
  for (int i = 100; i < 300; ++i) menus += "[menu.g.r" + std::to_string(i) + "]\ncommand = \"user.gone\"\n";
  w[0].Save(kRules, rules);
  w[0].Commands(R"({"commands": [{"id": "user.gone", "title": "Gone", "url": "https://gone.example/"}]})");
  w[0].Save(kMenus, menus);
  for (int i = 0; i < 6; ++i) w.All(2);
  Check(EntryCountText(w[1].hosts->view()) == "Rules: 200 synced\nMenus: 1 synced, 200 not synced", "two hundred of each: " + EntryCountText(w[1].hosts->view()));
  const Strings lines = w[1].Lines();
  Check(lines.size() == 1 && lines.front() == "200 menu entries: Names a command that is not on this computer. g.r100, g.r101, g.r102, g.r103, g.r104, g.r105, g.r106, g.r107, g.r108, g.r109 and 190 more", "one line for them all" + Shown(lines));
  w[1].Save(kRules, "# none\n");
  w[1].Run();
  const std::vector<EntryShown> gone = EntriesAsked(w[1].hosts->view(), Question::kGone, EntryKind::kRule);
  const std::string text = EntryQuestionText(gone);
  Check(gone.size() == 200 && text.starts_with("200 rules are gone from rules.toml here: r100 (site “b.c”, space “S100” on your others), r101 (") && text.ends_with(", r149 and 150 more") && text.size() < 1500, "a question a card can hold: " + text);
  Check(EntryAnswerDescription(gone).ends_with("r109 and 190 more"), "and so is what is read aloud");
  w[1].Say(Question::kGone, EntryKind::kRule, false);
  for (int i = 0; i < 3; ++i) w.All(1);
  Check(EntriesAsked(w[1].hosts->view(), Question::kGone).empty() && Has(w[1].Text(kRules), "[rule.r299]"), "one answer is for all of them");
  w.Rests("two hundred");
}

void TestWords() {
  EntryView view;
  view.on = true;
  EntryShown rule;
  rule.key = "cfg.rule.figma";
  rule.id = rule.name = "figma";
  rule.question = Question::kDiffers;
  rule.value = R"({"order":3,"site":"figma.com","space":"Design"})";
  rule.record_value = R"({"site":"figma.com","space":"Work"})";
  EntryShown node;
  node.key = "cfg.menu.work.ci";
  node.id = "work.ci";
  node.name = "“CI” (work.ci)";
  node.question = Question::kDiffers;
  node.value = R"({"title":"CI"})";
  view.entries = {rule, node};
  Check(EntryQuestionText(EntriesAsked(view, Question::kDiffers, EntryKind::kRule)) == "1 rule is different on this computer and on your others: figma (order 3, space “Design” here, space “Work”, no order on your others)",
        "what differs, and no more: " + EntryQuestionText(EntriesAsked(view, Question::kDiffers, EntryKind::kRule)));
  Check(EntryQuestionText(EntriesAsked(view, Question::kDiffers, EntryKind::kMenu)) == "1 menu entry is different on this computer and on your others: “CI” (work.ci) (title “CI” here, deleted on your others)", "against a deletion");
  Check(EntriesAsked(view, Question::kDiffers).size() == 2 && EntriesAsked(view, Question::kGone, EntryKind::kRule).empty() && EntriesAsked(view, Question::kDiffers, EntryKind::kSetting).empty(), "by file");
  rule.value = "{\"title\":\"" + std::string(58, 'x') + "ü" + std::string(100, 'y') + "\"}";
  Check(Has(EntryQuestionText({rule}), std::string(58, 'x') + "ü…”"), "a long text is cut between two characters");
  for (const auto& [reason, text] : std::map<std::string, std::string>{{kEntryUnknownCommand, "Names a command that is not on this computer."}, {kEntryNoGroup, "The group it is in is missing, or is held back itself."},
                                                                       {kEntryTooMany, "Past the most entries that Crescent reads from this file."}, {kEntryHoldsRows, "No group any more on your other computers, but entries in it are still here. Take those out of it in menus.toml, and this follows."}}) {
    Check(EntryReasonText(reason, "a") == "a: " + text, reason);
  }
}

// ============================================================================
// 6. The layout, and the modes
// ============================================================================

const char kLine[] = "slot = \"sidebar.top\"\nsource = \"mod:alex.pomodoro/timer\"\n";

void TestLayout() {
  World w;
  w[0].Save(kLayout, std::string("# mine\n[panel.notes]\nmod = \"alex.notes\"\nopen_at_start = true  # always\nwidth = 420\n\n[widget.timer]\n") + kLine + "[widget.prs]\nslot = \"sidebar.top\"\nexec = [\"scripts/open-prs\"]\n[widget.old]\nhidden = true\n");
  w.All();
  Check(w[1].Text(kLayout).ends_with("[panel.notes]\nmod = \"alex.notes\"\nwidth = 420\n\n[widget.old]\nhidden = true\n\n[widget.timer]\n" + std::string(kLine)), "a panel comes without what stays, and a program does not come: " + w[1].Text(kLayout));
  Check(!w.SentAnything("open_at_start") && !w.SentAnything("exec") && !w.SentAnything("open-prs"), "neither is sent");
  Check(w[0].Lines() == Strings{"prs: Holds something that stays on this computer."} && EntryCountText(w[0].hosts->view()) == "Panels: 1 synced\nWidgets: 2 synced, 1 not synced", "and it is said" + Shown(w[0].Lines()) + EntryCountText(w[0].hosts->view()));
  w.Rests("a layout");
  // Each computer opens its own at start. That is no edit, and no edit of another computer changes it.
  w[1].Save(kLayout, "[panel.notes]\nopen_at_start = false\nmod = \"alex.notes\"\nwidth = 420\n[widget.old]\nhidden = true\n[widget.timer]\n" + std::string(kLine));
  const size_t before = w[1].sent.size();
  w.All();
  Check(w[1].sent.size() == before && w[1].Synced("cfg.panel.notes"), "what stays on a computer is no edit");
  w[0].Save(kLayout, "[panel.notes]\nmod = \"alex.notes\"\nopen_at_start = true  # always\nside = \"left\"\n");
  w.All();
  Check(Has(w[1].Text(kLayout), "[panel.notes]\nopen_at_start = false\nmod = \"alex.notes\"\nside = \"left\"\n"), "an edit there leaves it here: " + w[1].Text(kLayout));
  Check(w[0].AskedOf(Question::kGone, EntryKind::kWidget) == Strings{"old", "timer"} && EntryQuestionText(EntriesAsked(w[0].hosts->view(), Question::kGone, EntryKind::kWidget)).starts_with("2 widgets are gone from layout.toml here: "), "widgets that are gone are asked about");
  w[0].Say(Question::kGone, EntryKind::kWidget, true);
  // The panel gets another name: the mod has one panel, so the new one waits for the old one to go.
  w[0].Save(kLayout, "[panel.mine]\nmod = \"alex.notes\"\nside = \"left\"\n");
  w.All();
  Check(w[1].ReasonOf("cfg.panel.mine") == kEntrySameMod && !Has(w[1].Text(kLayout), "panel.mine") && w[1].Lines() == Strings{"mine: Another panel in layout.toml is for the same mod."}, "a second panel for one mod" + Shown(w[1].Lines()));
  w.Rests("a panel that waits");
  w[0].Say(Question::kGone, EntryKind::kPanel, true);
  w.All();
  Check(Has(w[1].Text(kLayout), "[panel.mine]") && !Has(w[1].Text(kLayout), "notes]") && !Has(w[1].Text(kLayout), "widget"), "comes when that one goes: " + w[1].Text(kLayout));
  w.Rests("a panel with a new name");
}

// A widget that ran here with a mod's line, and that the person made one with a program: neither an edit nor a removal of another computer takes the program away.
void TestProgramInTheLayout() {
  const std::string program = "[widget.timer]\nslot = \"sidebar.top\"\nexec = [\"scripts/x\"]\n";
  for (const bool gone : {false, true}) {
    World w;
    w[0].Save(kLayout, "[widget.timer]\n" + std::string(kLine) + "[widget.old]\nhidden = true\n");
    w.All();
    Check(w[1].Synced("cfg.widget.timer"), "a mod's line came");
    w[1].Save(kLayout, program + "[widget.old]\nhidden = true\n");
    w.All();
    Check(w[1].ReasonOf("cfg.widget.timer") == kEntryStaysHere && Has(w[0].Text(kLayout), "mod:"), "a program is not sent over it");
    w[0].Save(kLayout, gone ? "[widget.old]\nhidden = true\n" : "[widget.timer]\n" + std::string(kLine) + "title = \"T\"\n[widget.old]\nhidden = true\n");
    w.All();
    if (gone) w[0].Say(Question::kGone, EntryKind::kWidget, true);
    w.All();
    Check(Has(w[1].Text(kLayout), "scripts/x") && !w.SentAnything("scripts/x"), std::string("and it stays, whatever the others do") + (gone ? ": gone" : ": edited") + w[1].Text(kLayout));
    Check(w[1].ReasonOf("cfg.widget.timer") == kEntryStaysHere && EntriesAsked(w[1].hosts->view(), Question::kDiffers, EntryKind::kWidget).empty(), "without a question");
    w.Rests("a program in the layout");
  }
}

const char kFocusText[] = "# my mode\ntitle = \"Focus\"  # short\n\n[settings.sidebar]\nside = \"right\"\n\n[rule.quiet]\nsite = \"x.com\"\nkeep_loaded = false\n";

// What was just removed does not count, on either computer, from the very pass that did it.
void TestCountAfterRemoval() {
  World w;
  w[0].Save(kFocus, "title = \"A\"\n");
  w[0].Save(kDeep, "title = \"B\"\n");
  w.All();
  Check(EntryCountText(w[1].hosts->view()) == "Modes: 2 synced", "two modes");
  w[0].Remove(kDeep);
  w[0].Run();
  w[0].Say(Question::kGone, EntryKind::kMode, true);
  const size_t sent = w[0].sent.size();
  for (int i = 0; i < 8 && w[0].sent.size() == sent; ++i, w.clock += 3000) w[0].Pass();
  Check(w[0].sent.size() == sent + 1 && EntryCountText(w[0].hosts->view()) == "Modes: 1 synced", "where it was removed: " + EntryCountText(w[0].hosts->view()));
  for (int i = 0; i < 8 && w[1].There(kDeep); ++i, w.clock += 3000) w[1].Pass();
  Check(!w[1].There(kDeep) && EntryCountText(w[1].hosts->view()) == "Modes: 1 synced", "and where it went: " + EntryCountText(w[1].hosts->view()));
}

// A section that is no table holds its own kind.
void TestWrongSection() {
  World w;
  const std::string panel = "[panel.notes]\nmod = \"alex.notes\"\n", widget = "[widget.timer]\n" + std::string(kLine);
  w[0].Save(kLayout, panel + widget);
  w.All();
  w[1].Save(kLayout, "widget = 1\n" + panel + "side = \"left\"\n");
  w.All();
  Check(Has(w[0].Text(kLayout), "left") && Has(w[0].Text(kLayout), "widget.timer") && w[1].hosts->view().problem.empty(), "the panels go on");
  Check(w[1].ReasonOf("cfg.widget.timer") == kEntryHasMistake && EntriesAsked(w[1].hosts->view(), Question::kGone, EntryKind::kWidget).empty(), "and no widget is taken for gone" + Shown(w[1].Lines()));
  w[0].Save(kLayout, panel + "side = \"right\"\n" + widget + "title = \"T\"\n");
  w.All();
  Check(Has(w[1].Text(kLayout), "right") && Has(w[1].Text(kLayout), "widget = 1\n") && !Has(w[1].Text(kLayout), "\"T\""), "what comes for the panels is written, and nothing for the widgets: " + w[1].Text(kLayout));
  w.Rests("a wrong section");
  // Wrong only by the time a deletion is to be sent: it is not.
  w[1].Save(kLayout, panel + "side = \"right\"\n");
  w.All();
  w[1].Say(Question::kGone, EntryKind::kWidget, true);
  int times = 0;
  w[1].before = [&](const EntryTask& task) {
    if (task.kind == Kind::kNote && task.change.kind == EntryNoteChange::Kind::kSend && times++ == 0) w[1].Save(kLayout, "widget = 1\n" + panel + "side = \"right\"\n");
  };
  const size_t before = w[1].sent.size();
  for (int i = 0; i < 5 && times == 0; ++i, w.clock += 3000) w[1].Pass();
  Check(times == 1 && w[1].sent.size() == before, "nor is a widget removed elsewhere for it");
  // Nor does it say what became of a write that was cut short: a widget that was to go would else be taken for gone, and be sent again once the section is mended.
  w[1].before = nullptr;
  EntryNotes notes = w[1].Notes();
  EntryIntent intent;
  intent.from = std::string(64, '1');
  intent.to = std::string(64, '2');
  intent.temp = ".crescent-tmp-0123456789abcdef";
  intent.entries["cfg.widget.timer"] = kEntryDeleted;
  intent.folder = w[1].config;
  intent.folder_id = EntryFolderId(Computer::Open(w[1].config));
  notes.intents[kLayout] = intent;
  w[1].SaveNotes(&notes);
  w[1].Run();
  Check(w[1].Notes().intents.size() == 1 && !w[1].hosts->view().problem.empty(), "and a write that was cut short waits");
  w[1].Save(kLayout, panel + "side = \"right\"\n" + widget);
  w[1].Run();
  Check(w[1].Notes().intents.empty() && w[1].Notes().entries.at("cfg.widget.timer").base != kEntryDeleted, "until the section is mended");
}

// What was the same on both and then became this computer's alone, by an edit or by its command. The other one changes it, or takes it out: it is held, and never asked about.
void TestOwnIsNotAsked() {
  struct Own {
    const char *file, *key, *shared, *own, *other;
    EntryKind kind;
    const char* reason;
  };
  const Own all[] = {
      {kFocus, "cfg.mode.focus", "title = \"T\"\n", "title = \"T\"\n[settings.peek]\nnew_tabs = true\n", "title = \"Other\"\n", EntryKind::kMode, kEntryStaysHere},
      {kFocus, "cfg.mode.focus", "title = \"T\"\n", "title = \"ghp_0123456789abcdefghijklmnopqrstuvwxyz\"\nlater = 1\n", "title = \"Other\"\n", EntryKind::kMode, kEntryHoldsSecret},
      {kRules, "cfg.rule.a", "[rule.a]\nsite = \"b.c\"\npeek = true\n", "[rule.a]\nsite = \"b.c\"\npeek = true\ntitle = \"ghp_0123456789abcdefghijklmnopqrstuvwxyz\"\n", "[rule.a]\nsite = \"b.d\"\npeek = true\n",
       EntryKind::kRule, kEntryHoldsSecret},
      {kMenus, "cfg.menu.a", "[menu.a]\ncommand = \"tab.archive\"\n", "[menu.a]\ncommand = \"user.docs\"\n", "[menu.a]\ncommand = \"tab.duplicate\"\n", EntryKind::kMenu, kEntryNamesProgram},
      {kCommands, "cfg.cmd.user.a", R"({"commands": [{"id": "user.a", "title": "A", "url": "https://a.example/"}]})", R"({"commands": [{"id": "user.a", "title": "A", "run": ["/usr/bin/true"]}]})",
       R"({"commands": [{"id": "user.a", "title": "A", "url": "https://b.example/"}]})", EntryKind::kCommand, kEntryNamesProgram},
      {kCommands, "cfg.cmd.user.a", R"({"commands": [{"id": "user.a", "title": "A", "url": "https://a.example/"}]})", R"({"commands": [{"id": "user.a", "title": "A", "steps": ["user.b"]}]})",
       R"({"commands": [{"id": "user.a", "title": "A", "url": "https://b.example/"}]})", EntryKind::kCommand, kEntryRunsOwn},
      {kCommands, "cfg.cmd.user.a", R"({"commands": [{"id": "user.a", "title": "A", "url": "https://a.example/"}]})",
       R"({"commands": [{"id": "user.a", "title": "ghp_0123456789abcdefghijklmnopqrstuvwxyz", "url": "https://a.example/", "later": 1}]})", R"({"commands": [{"id": "user.a", "title": "A", "url": "https://b.example/"}]})", EntryKind::kCommand,
       kEntryHoldsSecret},
  };
  for (const Own& one : all) {
    for (const bool gone : {false, true}) {
      World w;
      w[0].Save(one.file, one.shared);
      w.All();
      if (one.kind == EntryKind::kCommand) {
        w[1].Say(Question::kArrived, one.kind, false);
        w.All();
      }
      const std::string name = std::string(one.key) + ", " + one.reason + (gone ? ", gone" : ", edited");
      Check(w[1].Synced(one.key), name + ": it came");
      w[1].Commands(kProgram);
      w[1].Save(one.file, one.own);
      if (gone) w[0].Remove(one.file);
      if (!gone) w[0].Save(one.file, one.other);
      if (gone && one.kind == EntryKind::kMode) w[0].Save("modes/x.toml", "title = \"X\"\n");
      w[0].Run();
      w[0].Say(Question::kGone, one.kind, true);
      w.All();
      const std::string reason = gone && one.reason == std::string(kEntryNamesProgram) ? kEntryProgramStays : one.reason;
      Check(w[1].Text(one.file) == one.own && w[1].ReasonOf(one.key) == reason && EntriesAsked(w[1].hosts->view(), Question::kDiffers, one.kind).empty() && EntryCommandsAsked(w[1].hosts->view()).empty(), name + ": it stays, and nobody is asked: " + w[1].ReasonOf(one.key));
      w[1].Say(Question::kDiffers, one.kind, false);
      w.Rests(name);
      Check(w[1].Text(one.file) == one.own, name + ": nor later");
    }
  }
}

void TestModes() {
  World w(2);
  Check(!w[1].There("modes"), "no folder yet");
  w[0].Save(kFocus, kFocusText);
  w[0].Save("modes/README", "mine");
  w.All();
  for (const size_t i : {size_t{1}, size_t{2}}) {
    Check(w[i].Text(kFocus).ends_with("\n\ntitle = \"Focus\"\n\n[settings.sidebar]\nside = \"right\"\n\n[rule.quiet]\nsite = \"x.com\"\nkeep_loaded = false\n") && !w[i].There("modes/README"), "a mode comes, as a file of its own: " + w[i].Text(kFocus));
  }
  Check(w[0].Text(kFocus) == kFocusText && !w.SentAnything("my mode") && EntryCountText(w[1].hosts->view()) == "Modes: 1 synced", "and the one it came from stays as it is");
  Check(w[1].hosts->view().entries.front().name == "“Focus” (focus)", "it is known by its title");
  w.Rests("a mode");
  // An edit changes its own lines alone, in the file that is there.
  w[1].Save(kFocus, "title = \"Focus\"\n# theirs\n[settings.sidebar]\nside = \"left\"  # here\n[rule.quiet]\nsite = \"x.com\"\nkeep_loaded = false\n");
  w.All();
  Check(w[0].Text(kFocus) == "# my mode\ntitle = \"Focus\"  # short\n\n[settings.sidebar]\nside = \"left\"\n\n[rule.quiet]\nsite = \"x.com\"\nkeep_loaded = false\n", "one value changes: " + w[0].Text(kFocus));
  // One file that cannot be read says nothing about it, and nothing about the others.
  w[0].Save(kDeep, "title = \"Deep\"\n");
  w.All();
  w[1].Save(kDeep, "title = \n");
  w[0].Save(kDeep, "title = \"Deeper\"\n");
  w[0].Save("modes/night.toml", "[settings.peek]\ndim = \"strong\"\n");
  w.All();
  Check(w[1].Text(kDeep) == "title = \n" && w[1].ReasonOf("cfg.mode.deep") == kEntryHasMistake && w[1].hosts->view().problem.empty() && w[1].Synced("cfg.mode.night") && w[2].Synced("cfg.mode.deep") && Has(w[2].Text(kDeep), "Deeper"),
        "a mode with a mistake holds itself alone" + Shown(w[1].Lines()));
  w.Rests("a mode with a mistake");
  w[1].Save(kDeep, "title = \"Deep\"\n");
  w.All();
  Check(Has(w[1].Text(kDeep), "Deeper"), "until it can be read");
  // Read-only: this one waits, is said, and the others go on.
  stdfs::permissions(w[1].config + "/" + kDeep, stdfs::perms::owner_read);
  w[0].Save(kDeep, "title = \"Deepest\"\n");
  w[0].Save("modes/night.toml", "[settings.peek]\ndim = \"light\"\n");
  w[1].Save(kFocus, "title = \"Focused\"\n");
  w.All();
  Check(Has(w[1].Text("modes/night.toml"), "light") && Has(w[1].Text(kDeep), "Deeper") && Has(w[0].Text(kFocus), "Focused") && w[1].Lines() == Strings{"modes/deep.toml is read-only, so a change from your other computers is not written."},
        "one file that cannot be written holds itself alone" + Shown(w[1].Lines()));
  // It was just tried again and is left alone for a while. What comes for another mode meanwhile does not wait with it.
  w.clock += 10 * 60 * 1000;
  w[1].Pass();
  w[0].Save("modes/night.toml", "[settings.peek]\ndim = \"strong\"\n");
  w[0].Run();
  w[1].Pass();
  Check(Has(w[1].Text("modes/night.toml"), "strong") && Has(w[1].Text(kDeep), "Deeper"), "nor later, while it waits for its next try");
  stdfs::permissions(w[1].config + "/" + kDeep, stdfs::perms::owner_all);
  w.clock += 10 * 60 * 1000;
  w.All();
  Check(Has(w[1].Text(kDeep), "Deepest") && w[1].Lines().empty(), "until it can");
  // It goes: asked here, and taken away there, where the file is kept.
  w[0].Remove(kDeep);
  w.All();
  Check(w[0].AskedOf(Question::kGone, EntryKind::kMode) == Strings{"deep"} && w[1].There(kDeep), "a mode that is gone is asked about");
  Check(EntryQuestionText(EntriesAsked(w[0].hosts->view(), Question::kGone, EntryKind::kMode)) == "1 mode is gone from modes/ here: “Deepest” (deep) (title “Deepest” on your others)", "in words: " + EntryQuestionText(EntriesAsked(w[0].hosts->view(), Question::kGone, EntryKind::kMode)));
  const int aside = w[1].aside;
  w[0].Say(Question::kGone, EntryKind::kMode, true);
  w.All();
  Check(!w[1].There(kDeep) && !w[2].There(kDeep) && w[1].aside == aside + 1 && w[1].Text(kFocus) == "title = \"Focused\"\n", "removed on all of them, and no other mode with it");
  w.Rests("a mode that goes");
  // The other answer brings it back.
  w[2].Remove(kFocus);
  w[2].Run();
  w[2].Say(Question::kGone, EntryKind::kMode, false);
  w.All();
  Check(Has(w[2].Text(kFocus), "Focused"), "or it comes back: " + w[2].Text(kFocus));
  // A new name is one that goes and one that comes.
  stdfs::rename(w[0].config + "/modes/night.toml", w[0].config + "/modes/late.toml");
  w.All();
  Check(w[1].Synced("cfg.mode.late") && w[1].There("modes/night.toml") && w[0].AskedOf(Question::kGone, EntryKind::kMode) == Strings{"night"}, "a mode with a new name");
  w[0].Say(Question::kGone, EntryKind::kMode, true);
  w.All();
  Check(!w[1].There("modes/night.toml") && Has(w[1].Text("modes/late.toml"), "strong"), "and the old one goes");
  w.Rests("a mode with a new name");
}

void TestModesFolder() {
  World w;
  w[0].Save(kFocus, kFocusText);
  w[0].Save(kDeep, "title = \"Deep\"\n");
  w.All();
  // The folder is away for a moment. No mode was removed.
  stdfs::rename(w[1].config + "/modes", w[1].root + "/away");
  w[0].Save(kDeep, "title = \"Deeper\"\n");
  w[0].Save("modes/night.toml", "title = \"Night\"\n");
  w[1].Save(kSettings, "[peek]\ndim = \"light\"\n");
  w.All();
  Check(!w[1].There("modes") && w[1].AskedOf(Question::kGone, EntryKind::kMode).empty() && w[1].Lines().size() == 1 && Has(w[1].Lines().front(), "There is no modes folder") && Has(w[0].Text(kSettings), "light"),
        "without the folder nothing is known of any mode, and no new one is made" + Shown(w[1].Lines()));
  stdfs::rename(w[1].root + "/away", w[1].config + "/modes");
  w.All();
  Check(Has(w[1].Text(kDeep), "Deeper") && w[1].There("modes/night.toml") && w[1].Lines().empty(), "back in its place, all goes on");
  // An empty one in its place says that they are gone, and that is asked.
  stdfs::remove_all(w[1].config + "/modes");
  stdfs::create_directory(w[1].config + "/modes");
  w.All();
  Check(w[1].AskedOf(Question::kGone, EntryKind::kMode) == Strings{"deep", "focus", "night"} && w[0].There(kFocus), "an empty folder is asked about");
  w[1].Say(Question::kGone, EntryKind::kMode, false);
  w.All();
  Check(Has(w[1].Text(kFocus), "Focus") && w[1].There(kDeep), "and the modes come back");
  // A link in its place, and a file.
  stdfs::rename(w[1].config + "/modes", w[1].root + "/dotfiles");
  stdfs::create_directory_symlink(w[1].root + "/dotfiles", w[1].config + "/modes");
  w[0].Save(kDeep, "title = \"Link\"\n");
  w.All();
  Check(w[1].Lines() == Strings{"modes is a link, or not a folder, so no mode syncs."} && !Has(w[1].Text(kDeep), "Link"), "a link is not followed" + Shown(w[1].Lines()));
  stdfs::remove(w[1].config + "/modes");
  stdfs::rename(w[1].root + "/dotfiles", w[1].config + "/modes");
  w.All();
  Check(Has(w[1].Text(kDeep), "Link"), "until it is a folder again");
  // All deleted, and then the folder too: there is nothing to miss.
  for (const char* file : {kFocus, kDeep, "modes/night.toml"}) w[0].Remove(file);
  w[0].Run();
  w[0].Say(Question::kGone, EntryKind::kMode, true);
  w.All();
  for (const auto& computer : w.computers) stdfs::remove_all(computer->config + "/modes");
  w[0].Save(kDeep, "title = \"New\"\n");
  w.All();
  Check(Has(w[1].Text(kDeep), "New") && w[1].Lines().empty(), "a computer without modes gets a folder with the first one" + Shown(w[1].Lines()));
  w.Rests("the folder of the modes");
}

void TestModeNames() {
  World w;
  w[1].Save("modes/Focus.toml", "title = \"Mine\"\n");
  const bool same = stdfs::exists(w[1].config + "/modes/focus.toml");
  w[0].Save(kFocus, kFocusText);
  w[0].Save("modes/off.toml", "title = \"Off\"\n");
  w[0].Save("modes/a b.toml", "title = \"No\"\n");
  w.All();
  Check(w[1].Text("modes/Focus.toml") == "title = \"Mine\"\n" && !w[1].There("modes/off.toml") && !w[1].There("modes/a b.toml") && !w.SentAnything("Mine"), "a file of another name is not written over, and is not sent");
  if (same) {
    Check(w[1].Lines() == Strings{"“Focus” (focus): The name of its file has capital letters. Write it in small letters, and this syncs."}, "and it is said" + Shown(w[1].Lines()));
    w.Rests("two names that the disk takes for one");
    // Renamed to small letters it is a mode, and both computers have one.
    stdfs::rename(w[1].config + "/modes/Focus.toml", w[1].config + "/modes/x");
    stdfs::rename(w[1].config + "/modes/x", w[1].config + "/" + kFocus);
    w.All();
    Check(w[1].AskedOf(Question::kDiffers, EntryKind::kMode) == Strings{"focus"} && w[1].Text(kFocus) == "title = \"Mine\"\n", "then the two are compared");
    w[1].Say(Question::kDiffers, EntryKind::kMode, true);
    w.All();
    Check(Has(w[0].Text(kFocus), "Mine"), "and the person says which");
    // The other way round: what gets capital letters is not gone.
    stdfs::rename(w[0].config + "/" + kFocus, w[0].config + "/modes/x");
    stdfs::rename(w[0].config + "/modes/x", w[0].config + "/modes/FOCUS.toml");
    w.All();
    Check(w[0].AskedOf(Question::kGone, EntryKind::kMode).empty() && w[1].There(kFocus) && w[0].ReasonOf("cfg.mode.focus") == kEntryOtherName, "capital letters delete nothing");
  }
}

// What a mode may not bring along, at both ends.
void TestModesThatStay() {
  World w;
  w[0].Save("modes/a.toml", "title = \"Runs\"\n[widget.x]\nslot = \"sidebar.top\"\nexec = [\"scripts/x\"]\n");
  w[0].Save("modes/b.toml", "[settings.scripts]\ncontrol = true\n");
  w[0].Save("modes/c.toml", "[hook.x]\nevent = \"startup\"\nrun = [\"scripts/x\"]\n");
  w[0].Save("modes/d.toml", "title = \"ghp_0123456789abcdefghijklmnopqrstuvwxyz\"\n");
  w[0].Save("modes/e.toml", "[widget.x]\n" + std::string(kLine));
  w.All();
  Check(!w[1].There("modes/a.toml") && !w[1].There("modes/b.toml") && !w[1].There("modes/c.toml") && !w[1].There("modes/d.toml") && w[1].There("modes/e.toml") && !w.SentAnything("scripts") && !w.SentAnything("ghp_"), "only what may travel does");
  Check(w[0].Lines() == Strings{"“Runs” (a): Holds something that stays on this computer.", "b: Holds something that stays on this computer.", "c: Has a mistake, so it is not sent.", "d: Looks like it holds a secret. Take it out, and this syncs."},
        "each with its reason" + Shown(w[0].Lines()));
  w.Rests("modes that stay");
}

// The id of a mode is the name of its file. One that looks like a secret is not sent, and is not said either.
void TestSecretModeName() {
  World w;
  const std::string id = "xoxb-0123456789-abcdefghijk";
  w[0].Save("modes/" + id + ".toml", "title = \"T\"\n");
  w.All();
  Check(w[0].ReasonOf("cfg.mode." + id) == kEntryHoldsSecret && !w[1].There("modes") && !w.SentAnything(id), "a name that is a secret stays");
  Check(w[0].Lines() == Strings{"“T” (xoxb…): Looks like it holds a secret. Take it out, and this syncs."} && EntryStatusId(w[0].hosts->view().entries.front()) == "mode.xoxb…", "and is not said whole" + Shown(w[0].Lines()));
  Check(EntryFileShown("modes/" + id + ".toml") == "modes/xoxb….toml" && EntryFileShown(kFocus) == kFocus && EntryFileShown(kRules) == kRules, "nor with its file");
}

// An edit, an undo, or another folder, between the look and what is done.
void TestModesBetween() {
  for (const int what : {0, 1, 2, 3}) {
    World w;
    w[0].Save(kFocus, kFocusText);
    w.All();
    const std::string arrived = w[1].Text(kFocus);
    if (what < 2) {  // 0: it changes there. 1: it goes there. And here it is edited right before the write.
      if (what == 0) w[0].Save(kFocus, "title = \"Other\"\n");
      if (what == 1) w[0].Remove(kFocus);
      w[0].Run();
      w[0].Say(Question::kGone, EntryKind::kMode, true);
      w[0].Run();
      int times = 0;
      w[1].before_write = [&] {
        if (Has(w[1].Text(kFocus), "Edited") || times > 0) return;
        const EntryNotes notes = w[1].Notes();
        if (!notes.entries.count("cfg.mode.focus") || w[1].hosts->view().entries.empty()) return;
        ++times;
        w[1].Save(kFocus, "title = \"Edited\"\n");
      };
      w[1].Run();
      Check(times == 1 && w[1].Text(kFocus) == "title = \"Edited\"\n" && w[1].AskedOf(Question::kDiffers, EntryKind::kMode) == Strings{"focus"}, "an edit at the last moment stays, and is asked about");
    } else {  // 2: an edit that is undone before it is sent. 3: a removal, with another folder in the place of modes/ before the deletion is sent.
      if (what == 2) w[1].Save(kFocus, "title = \"Edited\"\n");
      if (what == 3) {
        w[1].Remove(kFocus);
        w[1].Run();
        w[1].Say(Question::kGone, EntryKind::kMode, true);
      }
      int times = 0;
      w[1].before = [&](const EntryTask& task) {
        if (task.kind != Kind::kNote || task.change.kind != EntryNoteChange::Kind::kSend || times++ > 0) return;
        if (what == 2) {
          w[1].Save(kFocus, arrived);
        } else {
          stdfs::remove_all(w[1].config + "/modes");
          w[1].Save(kDeep, "title = \"Deep\"\n");
        }
      };
      const size_t before = w[1].sent.size();
      for (int i = 0; i < 5 && times == 0; ++i, w.clock += 3000) w[1].Pass();  // (a file that just changed is left alone for a moment)
      Check(times == 1 && w[1].sent.size() == before, "what is not so any more is not sent");
      w[1].before = nullptr;
      w.All();
      Check(what == 3 || (w[1].sent.size() == before && w[0].Text(kFocus) == kFocusText), "nor later");
    }
  }
  // The switch goes off right before the files are written: none is, and none is taken away.
  World w;
  w[0].Save(kFocus, kFocusText);
  w[0].Save(kDeep, "title = \"Deep\"\n");
  w.All();
  w[0].Remove(kDeep);
  w[0].Save("modes/night.toml", "title = \"Night\"\n");
  w[0].Run();
  w[0].Say(Question::kGone, EntryKind::kMode, true);
  w[0].Run();
  for (const int looks : {0, 1}) {  // asked right before each file changes: what goes is first, and then what comes
    int asked = 0;
    w[1].still_wanted = [&] { return asked++ < looks; };
    for (int i = 0; i < 5 && asked <= looks; ++i, w.clock += 10 * 60 * 1000) w[1].Pass();
    Check(asked > looks && w[1].There(kDeep) == (looks == 0) && !w[1].There("modes/night.toml"), "nothing more is written for a pass that was given up: " + std::to_string(looks));
  }
  w[1].still_wanted = nullptr;
  w.All();
  Check(!w[1].There(kDeep) && w[1].There("modes/night.toml"), "and the next pass does it");
}

// ============================================================================
// 7. The commands, which wait for a person
// ============================================================================

const char kDocs[] = "cfg.cmd.user.docs", kWiki[] = "cfg.cmd.user.wiki";
// {"commands": [ ... ]}, one entry a line.
std::string FileOf(const Strings& entries) {
  std::string text = "{\n  // mine\n  \"commands\": [\n";
  for (const std::string& entry : entries) text += "    " + entry + ",\n";
  return text + "  ],\n}\n";
}
std::string DocsAt(const std::string& site) { return R"({"id": "user.docs", "title": "Docs", "url": "https://)" + site + R"(/"})"; }
const char kWikiEntry[] = R"({"id": "user.wiki", "title": "Look it up", "aliases": ["w"], "url": "https://wiki.example/?q={query}"})";
const char kBuildEntry[] = R"({"id": "user.build", "title": "Build", "run": ["/usr/bin/make"]})";
const char kDocsProgram[] = R"({"id": "user.docs", "title": "Docs", "run": ["/usr/bin/true"]})";

// "docs=kArrived": each command with a question.
Strings Waiting(const Computer& computer) {
  Strings all;
  for (const EntryShown& entry : EntryCommandsAsked(computer.hosts->view())) {
    all.push_back(entry.id.substr(5) + (entry.question == Question::kArrived ? " arrived" : entry.question == Question::kGone ? " gone" : " differs"));
  }
  return all;
}
std::vector<EntryShown> CardFor(const Computer& computer, const std::string& key) {
  std::vector<EntryShown> cards = EntryCommandsAsked(computer.hosts->view());
  std::erase_if(cards, [&](const EntryShown& entry) { return entry.key != key; });
  return cards;
}
void Press(Computer& computer, const std::string& key, bool use_here) {
  const std::vector<EntryShown> cards = CardFor(computer, key);
  Check(cards.size() == 1, "there is a card for " + key);
  computer.hosts->Answer(cards, use_here);
}
Strings CardLines(const Computer& computer, const std::string& key, const config::CommandWord& word = {}, bool key_here = false) {
  const std::vector<EntryShown> cards = CardFor(computer, key);
  return cards.empty() ? Strings() : CardOfEntryCommand(cards.front(), word, key_here, config::LocalCommand::kNone, config::SiteNormalizer()).lines;
}
// Both have the command, and a person said so on the second one.
void BothHave(World* w, const Strings& entries) {
  (*w)[0].Save(kCommands, FileOf(entries));
  w->All();
  (*w)[1].hosts->Answer(EntryCommandsAsked((*w)[1].hosts->view()), false);
  w->All();
  Check((*w)[1].Synced(kDocs) && Waiting((*w)[1]).empty(), "both have it");
  (*w)[1].writes.clear();
}

void TestCommands() {
  World w;
  w[0].Save(kCommands, FileOf({DocsAt("docs.example"), kWikiEntry, kBuildEntry}));
  w[0].Save("local/commands.jsonc", R"({"commands": [{"id": "user.mine", "title": "Only here", "url": "https://only.example/"}]})");
  w.All();
  Check(Waiting(w[1]) == Strings{"docs arrived", "wiki arrived"} && !w[1].There(kCommands) && w[1].sent.empty(), "what arrives waits, and nothing is written" + Shown(Waiting(w[1])));
  Check(!w.SentAnything("build") && !w.SentAnything("make") && !w.SentAnything("Only here") && !w.SentAnything("mine"), "a program stays, and so does local/");
  Check(w[0].Lines() == Strings{"“Build” (user.build): Names a program on this computer."}, "and it is said why" + Shown(w[0].Lines()));
  Check(EntryCountText(w[1].hosts->view()) == "Commands: 0 synced, 2 waiting" && w[1].Lines().empty(), "the count: " + EntryCountText(w[1].hosts->view()));
  Check(CardLines(w[1], kWiki) == Strings{"“Look it up” (user.wiki) is a command on your other computers. It is not on this one until you add it:", "Called Look it up", "Opens https://wiki.example/?q={query} where a typed page opens", "What you type goes where {query} is", "Answers to w"},
        "the card says all that it does" + Shown(CardLines(w[1], kWiki)));
  w.Rests("commands that wait");
  w[1].Restart();
  w.All();
  Check(Waiting(w[1]).size() == 2, "a restart asks the same");
  Press(w[1], kWiki, false);
  Check(Waiting(w[1]) == Strings{"docs arrived"}, "a question is answered once");
  w.All();
  Check(w[1].Text(kCommands) == "{\n  \"commands\": [\n    { \"id\": \"user.wiki\", \"title\": \"Look it up\", \"url\": \"https://wiki.example/?q={query}\", \"aliases\": [\"w\"] }\n  ]\n}\n" && w[1].Synced(kWiki),
        "Add writes that one and no other: " + w[1].Text(kCommands));
  Press(w[1], kDocs, true);
  w.All();
  Check(Waiting(w[1]).empty() && w[1].ReasonOf(kDocs) == kEntryLeftOut && !Has(w[1].Text(kCommands), "docs"), "Leave it out");
  Check(EntryCountText(w[1].hosts->view()) == "Commands: 1 synced, 1 not synced", "and it does not wait: " + EntryCountText(w[1].hosts->view()));
  Check(w[1].Lines() == Strings{"“Docs” (user.docs): Left out on this computer. Crescent asks again when it changes on your others."}, "is said" + Shown(w[1].Lines()));
  w[1].Restart();
  w.All();
  Check(Waiting(w[1]).empty() && w[0].Synced(kDocs) && Has(w[0].Text(kCommands), "docs.example") && w[1].sent.empty(), "and kept, and the other computer has it still");
  w.Rests("one that was left out");
  w[0].Save(kCommands, FileOf({DocsAt("new.example"), kWikiEntry, kBuildEntry}));
  w.All();
  Check(Waiting(w[1]) == Strings{"docs arrived"} && Has(Shown(CardLines(w[1], kDocs)), "Opens https://new.example/"), "it is asked again when it changes");
  Press(w[1], kDocs, false);
  w.All();
  Check(w[1].Synced(kDocs) && Has(w[1].Text(kCommands), "new.example") && w[1].Lines().empty(), "and can be added then");

  // One that changes.
  w[1].writes.clear();
  w[0].Save(kCommands, FileOf({DocsAt("third.example"), kWikiEntry, kBuildEntry}));
  w.All();
  const Strings lines = CardLines(w[1], kDocs);
  Check(Waiting(w[1]) == Strings{"docs arrived"} && Has(w[1].Text(kCommands), "new.example") && w[1].writes.empty(), "a changed one waits too, and the one here stays");
  Check(lines == Strings{"“Docs” (user.docs) was changed on your other computers. It would be:", "Called Docs", "Opens https://third.example/ where a typed page opens", "Here it is still:", "Called Docs", "Opens https://new.example/ where a typed page opens"}, "with both" + Shown(lines));
  Press(w[1], kDocs, true);
  w.All();
  Check(w[1].ReasonOf(kDocs) == kEntryLeftOut && Has(w[1].Text(kCommands), "new.example") && Has(w[0].Text(kCommands), "third.example"), "left as it is, each has its own");
  w.Rests("one left as it is");
  w[1].Save(kCommands, FileOf({DocsAt("mine.example"), kWikiEntry}));
  w.All();
  Check(Waiting(w[1]) == Strings{"docs differs"} && Has(w[0].Text(kCommands), "third.example"), "an edit here on top of that is asked, and not sent");
  Press(w[1], kDocs, true);
  w.All();
  Check(Waiting(w[0]) == Strings{"docs arrived"} && Has(w[0].Text(kCommands), "third.example"), "this computer's is sent, and the first one is asked in its turn");
  Press(w[0], kDocs, false);
  w.All();
  Check(w[0].Text(kCommands) == FileOf({R"({ "id": "user.docs", "title": "Docs", "url": "https://mine.example/" })", kWikiEntry, kBuildEntry}), "one text changes, and no other byte: " + w[0].Text(kCommands));

  // A removal follows, when it was not changed here.
  w[0].Save(kCommands, FileOf({kWikiEntry, kBuildEntry}));
  w.All();
  if (!Waiting(w[0]).empty()) Press(w[0], kDocs, true);
  w.All();
  Check(!Has(w[1].Text(kCommands), "user.docs") && Has(w[1].Text(kCommands), "user.wiki") && Waiting(w[1]).empty(), "what was deleted goes without a question: " + w[1].Text(kCommands));
  w.Rests("a removal");
  // The same command on both is nobody's question.
  w[0].Save(kCommands, FileOf({DocsAt("same.example")}));
  w[1].Save(kCommands, "{\"commands\": [{\"url\": \"https://same.example/\", \"title\": \"Docs\", \"id\": \"user.docs\"}]}");
  w.All();
  Check(w[1].Synced(kDocs) && Has(w[1].Text(kCommands), "\"title\": \"Docs\", \"id\""), "equal on both is in step");
}

// What a person pressed is for what they saw.
void TestCommandPresses() {
  {  // The row changes between the card and the press, and between the press and the write.
    World w;
    w[0].Save(kCommands, FileOf({DocsAt("docs.example")}));
    w.All();
    const std::vector<EntryShown> old = CardFor(w[1], kDocs);
    w[0].Save(kCommands, FileOf({DocsAt("bad.example")}));
    w.All();
    w[1].hosts->Answer(old, false);
    w.All();
    Check(!w[1].There(kCommands) && Waiting(w[1]) == Strings{"docs arrived"} && Has(Shown(CardLines(w[1], kDocs)), "bad.example"), "an old card does nothing");
    Press(w[1], kDocs, false);
    w[0].Save(kCommands, FileOf({DocsAt("worse.example")}));
    w[0].Run();
    w.All();
    Check(!w[1].There(kCommands) && Has(Shown(CardLines(w[1], kDocs)), "worse.example"), "nor does a press for what was changed since");
    // The same words again, written once more: another write of the row.
    const std::vector<EntryShown> worse = CardFor(w[1], kDocs);
    w[0].Save(kCommands, FileOf({DocsAt("bad.example")}));
    w.All();
    w[0].Save(kCommands, FileOf({DocsAt("worse.example")}));
    w.All();
    w[1].hosts->Answer(worse, false);
    w.All();
    Check(!w[1].There(kCommands) && Waiting(w[1]) == Strings{"docs arrived"}, "nor for the same that was written again");
    w[0].Save(kCommands, FileOf({}));
    w.All();
    if (!Waiting(w[0]).empty()) Press(w[0], kDocs, true);
    w[0].Run();
    Press(w[1], kDocs, false);
    w.All();
    Check(!Has(w[1].Text(kCommands), "worse") && Waiting(w[1]).empty(), "nor for what is gone since");
  }
  for (const int what : {0, 1, 2, 3, 4, 5, 6}) {  // Something happens between the press and the write.
    World w;
    w[0].Save(kCommands, FileOf({DocsAt("docs.example")}));
    w[1].Save(kCommands, FileOf({}));
    w.All();
    const std::vector<EntryShown> drawn = CardFor(w[1], kDocs);
    Press(w[1], kDocs, false);
    int times = 0;
    const auto happens = [&] {
      if (times++ > 0) return;
      if (what == 0) w[1].Save(kCommands, FileOf({kDocsProgram}));
      if (what == 1) w[1].Save(kCommands, FileOf({DocsAt("own.example")}));
      if (what == 2) {
        stdfs::rename(w[1].config, w[1].root + "/away");
        stdfs::copy(w[1].root + "/away", w[1].config, stdfs::copy_options::recursive);
      }
    };
    if (what <= 1) w[1].before_write = happens;
    if (what == 2) happens();
    if (what >= 3) {
      w[1].before = [&](const EntryTask& task) {
        if (task.kind != Kind::kWrite || times++ > 0) return;
        if (what == 3) w[1].place.on = false;
        if (what == 4) w[1].place.owner.owner.account = "somebody";
        w[1].hosts->Look(w[1].place, w.clock);
      };
    }
    if (what == 5) {  // off and on again, while the round is at another file
      w[1].before = [&](const EntryTask& task) {
        if (task.kind != Kind::kRead || task.file != kSettings || times++ > 0) return;
        w[1].place.on = false;
        w[1].hosts->Look(w[1].place, w.clock);
        w[1].place.on = true;
      };
    }
    if (what == 6) {  // no round runs, and one that finds another account's link comes before the next
      ++times;
      w[1].place.owner.owner.account = "somebody";
    }
    w[1].Run();
    Check(times >= 1 && !Has(w[1].Text(kCommands), "docs.example"), "nothing is written: " + std::to_string(what) + w[1].Text(kCommands));
    w[1].before = nullptr;
    w[1].before_write = nullptr;
    w[1].place.on = true;
    w[1].place.owner.owner.account = "person";
    w.All();
    Check(!Has(w[1].Text(kCommands), "docs.example"), "nor later: " + std::to_string(what));
    if (what == 0) {
      Check(w[1].Text(kCommands) == FileOf({kDocsProgram}) && Waiting(w[1]).empty() && w[1].ReasonOf(kDocs) == kEntryNamesProgram && w[1].sent.empty() && !w.SentAnything("usr"), "a program of that name came first: it stays, and nothing is asked");
      continue;
    }
    Check(Waiting(w[1]) == Strings{what == 1 ? "docs differs" : "docs arrived"}, "it is asked again: " + std::to_string(what) + Shown(Waiting(w[1])));
    w[1].hosts->Answer(drawn, false);
    w.All();
    Check(!Has(w[1].Text(kCommands), "docs.example"), "and the card of before does nothing: " + std::to_string(what));
    Press(w[1], kDocs, false);
    w.All();
    Check(Has(w[1].Text(kCommands), "docs.example"), "a new press does it: " + std::to_string(what));
  }
  {  // It cannot be written. That is said once, and is not tried again by itself.
    World w;
    w[0].Save(kCommands, FileOf({DocsAt("docs.example")}));
    const std::string full = [] {
      Strings entries;
      for (size_t i = 0; i < config::kMaxCommandEntries; ++i) entries.push_back(R"({"id": "user.run)" + std::to_string(i) + R"(", "title": "R", "run": ["/usr/bin/true"]})");
      return FileOf(entries);
    }();
    w[1].Save(kCommands, full);
    w.All();
    Press(w[1], kDocs, false);
    w.All();
    Check(w[1].Text(kCommands) == full && w[1].writes.empty() && Waiting(w[1]) == Strings{"docs arrived"}, "no room for it");
    Check(CardFor(w[1], kDocs).front().reason == kEntryTooMany && Has(CardLines(w[1], kDocs).back(), "It could not be written here."), "the card says why " + CardFor(w[1], kDocs).front().reason + Shown(CardLines(w[1], kDocs)));
    w.Rests("one that cannot be written");
    w[1].Save(kCommands, FileOf({}));
    w.All();
    Check(!Has(w[1].Text(kCommands), "docs"), "the old press is not carried out when there is room");
    Press(w[1], kDocs, false);
    w.All();
    Check(Has(w[1].Text(kCommands), "docs.example"), "a new one is");
  }
  {  // The room is that of commands.jsonc and local/commands.jsonc together.
    World w;
    w[0].Save(kCommands, FileOf({DocsAt("docs.example")}));
    Strings entries;
    for (size_t i = 0; i < config::kMaxCommandEntries; ++i) entries.push_back(R"({"id": "user.run)" + std::to_string(i) + R"(", "title": "R", "run": ["/usr/bin/true"]})");
    w[1].Save(kCommands, FileOf({}));
    w[1].Save(kLocalCommands, FileOf(entries));
    w.All();
    Press(w[1], kDocs, false);
    w.All();
    Check(w[1].Text(kCommands) == FileOf({}) && w[1].writes.empty() && CardFor(w[1], kDocs).front().reason == kEntryTooMany && Has(CardLines(w[1], kDocs).back(), "It could not be written here."),
          "the local commands have all the room" + Shown(CardLines(w[1], kDocs)));
    entries.pop_back();
    w[1].Save(kLocalCommands, FileOf(entries));
    w.All();
    Press(w[1], kDocs, false);
    w.All();
    Check(Has(w[1].Text(kCommands), "docs.example"), "and with one less it is added");
  }
  {  // Left out, and the notes are lost: it is asked, and never taken.
    World w;
    w[0].Save(kCommands, FileOf({DocsAt("docs.example")}));
    w.All();
    Press(w[1], kDocs, true);
    w.All();
    stdfs::remove(w[1].root + "/notes.json");
    w.All();
    Check(!w[1].There(kCommands) && Waiting(w[1]).size() == 1, "without the notes it is asked again" + Shown(Waiting(w[1])));
    Check(CardOfEntryCommand(CardFor(w[1], kDocs).front(), {}, false, config::LocalCommand::kNone, {}).take == "Add", "and it is not said that it was here");
  }
}

// A press is for the plan that it was given for, however that ends.
void TestCommandPressesThatFail() {
  for (const std::string what : {"read-only", "changed", "no notes", "no copy", "no answer", "not read", "another vault"}) {
    World w;
    w[0].Save(kCommands, FileOf({DocsAt("docs.example")}));
    w[1].Save(kCommands, FileOf({kBuildEntry}));
    w.All();
    Press(w[1], kDocs, false);
    const std::string path = w[1].config + "/" + kCommands;
    int times = 0;
    if (what == "read-only") stdfs::permissions(path, stdfs::perms::owner_read);
    if (what == "changed") {
      w[1].before = [&](const EntryTask& task) {
        if (task.kind == Kind::kWrite && task.file == kCommands && times++ == 0) w[1].Save(kCommands, FileOf({kBuildEntry, kWikiEntry}));
      };
    }
    if (what == "no notes") w[1].write_problem = "The notes could not be saved.";
    if (what == "no copy") w[1].copies = false;
    if (what == "no answer") w[1].no_answer = true;
    if (what == "not read") w[1].Save(kCommands, "{");
    if (what == "another vault") w[1].place.party.vault = "none";
    w[1].Pass();
    if (what == "not read" || what == "another vault") {
      w.clock += kEntryLookEveryMillis;
      w[1].Pass();
    }
    w[1].write_problem.clear();
    w[1].copies = true;
    w[1].no_answer = false;
    const std::string reason = what == "read-only" ? kEntryReadOnly : what == "changed" ? kEntryFileChanged : what == "no copy" ? kEntryNoCopy : what == "no notes" || what == "no answer" ? kEntryNotWritten : "";
    w[1].Run();
    if (!reason.empty()) {
      Check(Waiting(w[1]) == Strings{"docs arrived"} && CardFor(w[1], kDocs).front().reason == reason && Has(CardLines(w[1], kDocs).back(), "It could not be written here."), what + ": it is asked again, and says why" + Shown(CardLines(w[1], kDocs)));
    }
    if (what == "read-only") stdfs::permissions(path, stdfs::perms::owner_all);
    if (what == "not read") w[1].Save(kCommands, FileOf({kBuildEntry}));
    w[1].place.party.vault = w.net.VaultId();
    for (int i = 0; i < 4; ++i) {
      w.All();
      w.clock += int64_t{60} * 60 * 1000;
    }
    Check(w[1].writes.empty() && !Has(w[1].Text(kCommands), "docs.example") && Waiting(w[1]) == Strings{"docs arrived"}, what + ": and nothing is written by itself later: " + w[1].Text(kCommands));
    Press(w[1], kDocs, false);
    w.All();
    Check(Has(w[1].Text(kCommands), "docs.example") && w[1].Synced(kDocs), what + ": a new press does it");
  }
  {  // Pressed again right after it failed: it is tried again, and does not wait for the time after which Crescent tries by itself.
    World w;
    w[0].Save(kCommands, FileOf({DocsAt("docs.example")}));
    w[1].Save(kCommands, FileOf({kBuildEntry}));
    w.All();
    w[1].copies = false;
    for (int i = 0; i < 6; ++i) {
      Press(w[1], kDocs, false);
      w[1].Pass();
      w[1].Pass();
      Check(Waiting(w[1]) == Strings{"docs arrived"} && CardFor(w[1], kDocs).front().reason == kEntryNoCopy, "refused, and said each time");
    }
    w[1].copies = true;
    Press(w[1], kDocs, false);
    w[1].Pass();
    Check(Has(w[1].Text(kCommands), "docs.example"), "tried at once");
  }
  {  // No answer came, and it was written after all.
    World w;
    w[0].Save(kCommands, FileOf({DocsAt("docs.example")}));
    w[1].Save(kCommands, FileOf({kBuildEntry}));
    w.All();
    Press(w[1], kDocs, false);
    w[1].no_answer = w[1].lands = true;
    w[1].Pass();
    w[1].no_answer = false;
    w.All();
    Check(w[1].Synced(kDocs) && Waiting(w[1]).empty() && w[1].ReasonOf(kDocs).empty(), "in step, and nothing is said of it: " + w[1].ReasonOf(kDocs));
  }
  {  // Why it was refused is forgotten with its question: the person writes the command, and takes it out again. The two versions, the row and the file are then what they were.
    World w;
    w[0].Save(kCommands, FileOf({DocsAt("docs.example")}));
    w[1].Save(kCommands, FileOf({kBuildEntry}));
    w.All();
    w[1].copies = false;
    Press(w[1], kDocs, false);
    w.All();
    Check(CardFor(w[1], kDocs).front().reason == kEntryNoCopy, "it was refused");
    w[1].Save(kCommands, FileOf({kBuildEntry, DocsAt("docs.example")}));
    w.All();
    Check(w[1].Synced(kDocs), "written by hand");
    w[1].Save(kCommands, FileOf({kBuildEntry}));
    w.All();
    Check(Waiting(w[1]) == Strings{"docs gone"} && CardFor(w[1], kDocs).front().reason.empty(), "another question, and nothing is said of the first one" + Shown(Waiting(w[1])));
  }
  // Why it was refused is said of that write of the row and that text of the file.
  for (const std::string what : {"nothing", "row", "file"}) {
    World w;
    w[0].Save(kCommands, FileOf({DocsAt("docs.example")}));
    w[1].Save(kCommands, FileOf({kBuildEntry}));
    w.All();
    stdfs::permissions(w[1].config + "/" + kCommands, stdfs::perms::owner_read);
    Press(w[1], kDocs, false);
    w.All();
    Check(CardFor(w[1], kDocs).front().reason == kEntryReadOnly, "it was refused");
    if (what == "row") {
      for (const char* site : {"other.example", "docs.example"}) {
        w[0].Save(kCommands, FileOf({DocsAt(site)}));
        w[0].Run();
      }
    }
    if (what == "file") {
      w[1].Remove(kCommands);
      w[1].Save(kCommands, FileOf({kBuildEntry, kWikiEntry}));
    }
    w.All();
    Check(Waiting(w[1]) == Strings{"docs arrived"} && CardFor(w[1], kDocs).front().reason == (what == "nothing" ? kEntryReadOnly : ""), what + " is another one: the reason is of before: " + CardFor(w[1], kDocs).front().reason);
  }
}

// "Use this computer's", and it cannot be sent.
void TestCommandsThatCannotGo() {
  {  // Never: it holds the path of the home folder.
    World w;
    BothHave(&w, {DocsAt("docs.example")});
    w[0].Save(kCommands, FileOf({DocsAt("next.example")}));
    w[1].Save(kCommands, FileOf({R"({"id": "user.docs", "title": "Docs", "url": "https://docs.example/?at=/Users/me/x"})"}));
    w.All();
    Check(Waiting(w[1]) == Strings{"docs arrived"} && CardOfEntryCommand(CardFor(w[1], kDocs).front(), {}, false, config::LocalCommand::kNone, {}).leave == "Leave it as it is", "it can be left, and not offered to the others");
    Check(Has(Shown(CardLines(w[1], kDocs)), "Holds the path of your home folder") && !Has(Shown(CardLines(w[1], kDocs)), "could not be written"), "and says why" + Shown(CardLines(w[1], kDocs)));
    const size_t sent = w[1].sent.size();
    Press(w[1], kDocs, true);
    w.All();
    Check(w[1].ReasonOf(kDocs) == kEntryLeftOut && w[1].sent.size() == sent && Has(w[1].Text(kCommands), "/Users/me/x"), "left as it is");
    w[0].Save(kCommands, FileOf({DocsAt("third.example")}));
    w.All();
    Check(Waiting(w[1]) == Strings{"docs arrived"}, "and asked when the others' changes");
  }
  for (const bool leave : {false, true}) {  // Never, and the others removed it.
    World w;
    BothHave(&w, {DocsAt("docs.example"), kWikiEntry});
    w[1].Save(kCommands, FileOf({kWikiEntry, R"({"id": "user.docs", "title": "Docs", "url": "https://docs.example/?at=/Users/me/x"})"}));
    w[0].Save(kCommands, FileOf({kWikiEntry}));
    w[0].Run();
    w[0].Say(Question::kGone, EntryKind::kCommand, true);
    w.All();
    Check(Waiting(w[1]) == Strings{"docs arrived"}, "it is asked" + Shown(Waiting(w[1])));
    const EntryCommandCard card = CardOfEntryCommand(CardFor(w[1], kDocs).front(), {}, false, config::LocalCommand::kNone, {});
    Check(card.take == "Remove" && card.leave == "Leave it as it is" && Has(card.lines.front(), "was removed on your other computers") && Has(Shown(card.lines), "Holds the path of your home folder"), "it can be removed or left" + Shown(card.lines));
    const size_t sent = w[1].sent.size();
    Press(w[1], kDocs, leave);
    w.All();
    Check(Waiting(w[1]).empty() && w[1].sent.size() == sent && Has(w[1].Text(kCommands), "/Users/me/x") == leave && Has(w[1].Text(kCommands), "user.wiki"), leave ? "left" : "removed");
    if (leave) {
      Check(w[1].ReasonOf(kDocs) == kEntryLeftOut, "and it says so");
      w[1].Restart();
      w.All();
      Check(Waiting(w[1]).empty() && w[1].ReasonOf(kDocs) == kEntryLeftOut, "also after a restart");
      w[1].Save(kCommands, FileOf({kWikiEntry, DocsAt("mine.example")}));
      w.All();
      Check(Waiting(w[1]) == Strings{"docs differs"}, "and it is asked when it is changed here" + Shown(Waiting(w[1])));
    }
  }
  {  // The row was written again as it was after the card was drawn: to leave it is of what the person read, to add it is of that write.
    World w;
    w[0].Save(kCommands, FileOf({DocsAt("docs.example")}));
    w.All();
    const std::vector<EntryShown> drawn = CardFor(w[1], kDocs);
    for (const char* site : {"other.example", "docs.example"}) {
      w[0].Save(kCommands, FileOf({DocsAt(site)}));
      w.All();
    }
    w[1].hosts->Answer(drawn, false);
    w.All();
    Check(Waiting(w[1]) == Strings{"docs arrived"} && !w[1].There(kCommands), "Add on the old card does nothing");
    w[1].hosts->Answer(drawn, true);
    w.All();
    Check(Waiting(w[1]).empty() && w[1].ReasonOf(kDocs) == kEntryLeftOut, "Leave it out does");
  }
  for (const std::string what : {"room", "switch", "restart", "account"}) {  // Not now: the library is full. What was said holds while nothing else happens.
    World w;
    BothHave(&w, {DocsAt("docs.example")});
    w[0].Save(kCommands, FileOf({DocsAt("next.example")}));
    w[0].Run();
    w[1].Save(kCommands, FileOf({DocsAt("a.longer.name.of.mine.example")}));
    w.All();
    Check(Waiting(w[1]) == Strings{"docs differs"}, "both changed");
    w[1].full = true;
    Press(w[1], kDocs, true);
    w.All();
    Check(!w.SentAnything("mine.example") && w[1].ReasonOf(kDocs) == kEntryVaultFull, "there is no room: " + w[1].ReasonOf(kDocs));
    if (what == "switch") w[1].place.on = false;
    if (what == "account") w[1].place.owner.owner.account = "somebody";
    if (what == "restart") w[1].Restart();
    w[1].Run();
    w[1].place.on = true;
    w[1].place.owner.owner.account = "person";
    w[1].full = false;
    w.All();
    Check(w.SentAnything("mine.example") == (what == "room") && Waiting(w[1]) == (what == "room" ? Strings() : Strings{"docs differs"}), what + ": what was said before is" + (what == "room" ? "" : " not") + " sent when there is room" + Shown(Waiting(w[1])));
  }
}

// What is here, while something for its name is on the way.
void TestCommandsThatChangeKind() {
  {  // An edit becomes a program between the look and the send.
    World w;
    BothHave(&w, {DocsAt("docs.example")});
    int times = 0;
    w[0].Save(kCommands, FileOf({DocsAt("next.example")}));
    w[0].before = [&](const EntryTask& task) {
      if (task.kind == Kind::kNote && task.change.kind == EntryNoteChange::Kind::kSend && times++ == 0) w[0].Save(kCommands, FileOf({kDocsProgram}));
    };
    const size_t before = w[0].sent.size();
    w.All();
    Check(times == 1 && w[0].sent.size() == before && w[0].ReasonOf(kDocs) == kEntryNamesProgram && !w.SentAnything("usr") && !w.SentAnything("next.example"), "neither is sent");
    Check(Has(w[1].Text(kCommands), "docs.example") && Waiting(w[1]).empty(), "the other keeps its own");
    // It goes on the other one: the program here is not touched.
    w[1].Save(kCommands, FileOf({}));
    w.All();
    if (!Waiting(w[1]).empty()) Press(w[1], kDocs, true);
    w.All();
    Check(w[0].Text(kCommands) == FileOf({kDocsProgram}) && Waiting(w[0]).empty(), "a removal does not reach a program");
    w.Rests("a program where a page was");
  }
  {  // An edit is undone between the look and the send.
    World w;
    BothHave(&w, {DocsAt("docs.example")});
    int times = 0;
    w[0].Save(kCommands, FileOf({DocsAt("next.example")}));
    w[0].before = [&](const EntryTask& task) {
      if (task.kind == Kind::kNote && task.change.kind == EntryNoteChange::Kind::kSend && times++ == 0) w[0].Save(kCommands, FileOf({DocsAt("docs.example")}));
    };
    const size_t before = w[0].sent.size();
    w.All();
    Check(times == 1 && w[0].sent.size() == before && Waiting(w[1]).empty(), "an edit that was undone is not sent");
  }
  {  // The command goes while it waits for the Hub, and becomes a program.
    World w;
    BothHave(&w, {DocsAt("docs.example")});
    w.net.computers[1].up = false;
    w[1].Save(kCommands, FileOf({DocsAt("next.example")}));
    w[1].Run();
    w[1].Save(kCommands, FileOf({kDocsProgram}));
    w[1].Run();
    w.net.computers[1].up = true;
    w.clock += 10 * 60 * 1000;
    w.All();
    Check(w[1].Text(kCommands) == FileOf({kDocsProgram}) && !w.SentAnything("usr"), "the program stays as it is, and stays here");
    Check(!Has(w[0].Text(kCommands), "next.example"), "and the other computer has nothing new without a press");
  }
  {  // The path of the home folder, a secret, a long name, a site in other letters.
    World w;
    const std::string secret = "ghp_0123456789abcdefghijklmnopqrstuvwxyz";
    w[0].Save(kCommands, FileOf({R"({"id": "user.home", "title": "Home", "url": "https://a.example/?at=/Users/me/x"})", R"({"id": "user.key", "title": ")" + secret + R"(", "url": "https://a.example/"})",
                                 R"({"id": "user.)" + secret + R"(", "title": "K", "url": "https://a.example/"})", R"({"id": "user.)" + std::string(55, 'x') + R"(", "title": "Long", "url": "https://a.example/"})",
                                 R"({"id": "user.both", "title": "Both", "steps": ["user.home"]})", R"({"id": "user.focus", "title": "Focus", "steps": [{"mode": "focus"}]})",
                                 R"({"id": "user.runs", "title": ")" + secret + R"(", "run": ["/usr/bin/true"]})"}));
    w.All();
    Check(w.SentAnything("cfg.") == false && Waiting(w[1]).empty(), "none of these is sent" + Shown(w[0].Lines()));
    Check(!Has(Shown(w[0].Lines()), secret) && w[0].Lines().size() == 7, "each has its reason, and no secret is said" + Shown(w[0].Lines()));
    for (const EntryShown& entry : w[0].hosts->view().entries) Check(!Has(EntryStatusId(entry) + entry.name + entry.id, secret), "nor in the status");
    w[0].homes.clear();
    w[0].Save(kCommands, FileOf({DocsAt("docs.example")}));
    w.All();
    Check(w[0].ReasonOf(kDocs) == kEntryHomeNotKnown && w[0].sent.empty(), "while the home folder is not known nothing is sent");
    // That is a rule for what leaves. What arrives can be added, and also what holds this very path.
    w[0].homes = {"/Users/other"};
    w[0].Save(kCommands, FileOf({DocsAt("docs.example"), R"({"id": "user.wiki", "title": "W", "url": "https://a.example/?at=/Users/me/x"})"}));
    w[1].homes.clear();
    w.All();
    Press(w[1], kDocs, false);
    w.All();
    Check(w[1].Synced(kDocs) && Has(w[1].Text(kCommands), "docs.example"), "added where the home folder is not known" + (CardFor(w[1], kDocs).empty() ? std::string() : CardFor(w[1], kDocs).front().reason));
    w[1].homes = {"/Users/me"};
    Press(w[1], kWiki, false);
    w.All();
    Check(w[1].Synced(kWiki) && Has(w[1].Text(kCommands), "/Users/me/x"), "and one with the path that is the home folder here");
  }
  {  // An older build, or a program with its rights, writes what this one never sends.
    World w;
    const std::string secret = "ghp_0123456789abcdefghijklmnopqrstuvwxyz";
    const auto put = [&](const std::string& key, const std::string& value) { Check(entry_test::Ok(w.net.OldSync()) && w.net.OldWrites({entry_test::Put(key, *EntryRow(value))}) && entry_test::Ok(w.net.OldSync()), "the row is written: " + key); };
    put("cfg.cmd.user.run", R"({"run":["/usr/bin/true"],"title":"R"})");
    put("cfg.cmd.user.steps", R"({"steps":["user.run"],"title":"S"})");
    put("cfg.cmd.user.quit", R"({"steps":["no.such"],"title":"Q"})");
    put("cfg.cmd.user.dot", R"({"aliases":["bank.example"],"title":"D","url":"https://a.example/"})");
    put("cfg.cmd.user.key", R"({"title":")" + secret + R"(","url":"https://a.example/"})");
    w.All();
    Check(Waiting(w[1]).empty() && Waiting(w[0]).empty() && !w[1].There(kCommands), "nothing of it is asked" + Shown(Waiting(w[1])));
    for (const char* id : {"run", "steps", "quit", "dot"}) Check(w[1].ReasonOf(std::string("cfg.cmd.user.") + id) == kEntryRefusedRecord, std::string("not a command that travels: ") + id + w[1].ReasonOf(std::string("cfg.cmd.user.") + id));
    Check(w[1].ReasonOf("cfg.cmd.user.key") == kEntryHoldsSecret && !Has(Shown(w[1].Lines()), secret), "and a secret is not shown" + Shown(w[1].Lines()));
  }
}

// What the card says beside each question, and why a command cannot be added now.
void TestCommandCards() {
  using Taken = config::CommandWord::Taken;
  EntryShown entry;
  entry.key = kDocs;
  entry.id = "user.docs";
  entry.name = "“Docs” (user.docs)";
  entry.question = Question::kArrived;
  entry.record_value = R"({"aliases":["d"],"title":"Docs","url":"https://docs.example/"})";
  const config::SiteNormalizer sites = [](std::string_view text) { return std::optional<std::string>(text.starts_with("www.") ? text.substr(4) : text); };
  const auto card = [&](Taken taken = Taken::kNo, bool key = false, config::LocalCommand local = config::LocalCommand::kNone) { return CardOfEntryCommand(entry, {taken, taken == Taken::kNo ? "" : "d"}, key, local, sites); };
  constexpr config::LocalCommand kUsed = config::LocalCommand::kUsed;
  const std::string local_line = "local/commands.jsonc here has a command with this id. This computer uses that one, whatever is in commands.jsonc.";
  Check(card().take == "Add" && card().leave == "Leave it out" && card().lines.size() == 4, "a new one");
  Check(card(Taken::kNo, true).lines.back() == "keybindings.toml here has a key for it.", "a key here for its name");
  Check(!Has(Shown(card().lines), "local/") && card(Taken::kNo, true, kUsed).lines.back() == local_line && card(Taken::kNo, false, kUsed).take == "Add", "a command of local/commands.jsonc with its id, which is used");
  Check(card(Taken::kNo, false, config::LocalCommand::kNotUsed).lines.back() == "local/commands.jsonc here has a command with this id that is not used. While it is there, the one in commands.jsonc is not used either.", "and one that is not");
  Check(card(Taken::kSearch).lines.back() == "It answers to d, which is the word of a search engine here, so it cannot be written here.", "a word of a search engine");
  Check(card(Taken::kOther).lines.back() == "It answers to d, and so does something else here, so it cannot be written here.", "another word");
  Check(Has(card(Taken::kNotKnown).lines.back(), "Crescent does not know yet"), "words that are not known");
  for (const Taken taken : {Taken::kSearch, Taken::kOther, Taken::kNotKnown}) Check(card(taken).take.empty() && card(taken).take_row.empty() && card(taken).leave == "Leave it out", "no way to add it then, and one to leave it");
  Check(EntryCommandOf(entry, sites)->aliases == Strings{"d"}, "the command that it would write");
  entry.value = R"({"title":"Docs","url":"https://old.example/"})";
  Check(card().take == "Change" && card().leave == "Leave it as it is" && card(Taken::kNo, true).lines.size() == 7, "a changed one; its key was there before" + Shown(card(Taken::kNo, true).lines));
  Check(!Has(Shown(card().lines), "Both read the same"), "and it reads otherwise");
  entry.value = R"({"aliases":["D"],"title":" Docs","url":"https://docs.example/"})";
  Check(card().lines.back() == "Both read the same. They are only written in another way.", "two that differ in what does nothing" + Shown(card().lines));
  entry.value = R"({"title":"Docs","sites":["www.a.example"],"url":"https://old.example/"})";
  Check(card().lines.back() == "Only offered on a.example", "a site as the browser reads it" + Shown(card().lines));
  entry.value = R"({"title":"Docs","url":"https://old.example/"})";
  entry.question = Question::kDiffers;
  Check(card().take == "Use the others’" && card().leave == "Use this computer’s" && Has(card().leave_row, "Each asks") && card().lines == Strings{"“Docs” (user.docs) is different on this computer and on your others. Here:", "Called Docs", "Opens https://old.example/ where a typed page opens", "On your other computers:", "Called Docs", "Opens https://docs.example/ where a typed page opens", "Answers to d"}, "both changed");
  entry.record_value.clear();
  Check(!EntryCommandOf(entry, sites) && card(Taken::kSearch).take == "Use the others’" && Has(card().lines.front(), "is deleted on your other computers, and was changed here"), "deleted there: no word stands in the way");
  Check(card(Taken::kNo, false, kUsed).lines.back() == local_line, "and it is said of a command that is deleted there: what is used here does not change");
  entry.record_value = R"({"title":"Docs","url":"https://docs.example/"})";
  entry.question = Question::kGone;
  entry.value.clear();
  Check(card().take == "Put it back" && card().leave == "Remove on all computers" && Has(card().lines.front(), " is gone from commands.jsonc here"), "gone here");
  entry.was_here = false;
  Check(card().take == "Add" && !Has(card().take_row, "again") && Has(card().lines.front(), " is not in commands.jsonc here"), "not here, and it is not known that it was");
  // Nothing that cannot be seen, or reads another way than it is, goes unsaid; and no secret is shown.
  entry.question = Question::kArrived;
  entry.record_value = "{\"title\":\"Docs\",\"url\":\"https://docs.example/?a=\u202egpj\u200b\"}";
  Check(!Has(Shown(card().lines), "\u202e") && !Has(Shown(card().lines), "\u200b"), "signs that cannot be seen are written out" + Shown(card().lines));
  entry.value = R"({"title":"Docs","url":"https://docs.example/?token=ghp_0123456789abcdefghijklmnopqrstuvwxyz"})";
  Check(!Has(Shown(card().lines), "ghp_") && Has(Shown(card().lines), "looks like it holds a secret"), "a secret here is not shown" + Shown(card().lines));
  for (const char* reason : {kEntryLeftOut, kEntryNameTooLong, kEntryRunsOwn, kEntryForeignSite, kEntryAddressWord, kEntryNamesHome, kEntryHomeNotKnown, kEntryReadOnly, kEntryFileChanged, kEntryNotWritten, kEntryRefusedRecord}) Check(EntryReasonText(reason, "user.a").size() > 20, std::string("each reason has words: ") + reason);
}

// Menu entries that name a command which has not been added yet, and three computers.
void TestCommandsAndMenus() {
  World w(2);
  w[1].Commands("{}");
  w[2].Commands("{}");
  w[0].Save(kCommands, FileOf({DocsAt("docs.example")}));
  w[0].Save(kMenus, "[menu.docs]\ncommand = \"user.docs\"\n");
  w.All();
  Check(w[1].ReasonOf("cfg.menu.docs") == kEntryUnknownCommand && !Has(w[1].Text(kMenus), "user.docs") && Waiting(w[1]) == Strings{"docs arrived"}, "the menu entry waits for its command");
  w.Rests("a menu entry that waits");
  Press(w[1], kDocs, false);
  w[1].writes.clear();
  w[1].Run();
  Check(w[1].writes == Strings{kCommands, kMenus} && w[1].Synced("cfg.menu.docs"), "and comes with it, in the same round" + Shown(w[1].writes));
  Press(w[2], kDocs, true);
  w.All();
  Check(w[2].ReasonOf("cfg.menu.docs") == kEntryUnknownCommand && !w[2].There(kCommands) && w[0].Synced(kDocs) && w[1].Synced(kDocs), "what one left out the others have");
  w[1].Save(kCommands, FileOf({DocsAt("next.example")}));
  w.All();
  Check(Waiting(w[0]) == Strings{"docs arrived"} && Waiting(w[2]) == Strings{"docs arrived"}, "an edit of the second one asks both others");
  Press(w[0], kDocs, false);
  w.All();
  Check(w[0].Synced(kDocs) && Waiting(w[2]).size() == 1 && Has(w[0].Text(kCommands), "next.example"), "each for itself");
  // The command here becomes a program: the menu entry for it stays where it is, and an edit of it that arrives is not written over.
  w[1].Save(kCommands, FileOf({kDocsProgram}));
  w[0].Save(kMenus, "[menu.docs]\ncommand = \"user.docs\"\ntitle = \"The docs\"\n");
  w.All();
  Check(w[1].ReasonOf("cfg.menu.docs") == kEntryNamesProgram && !Has(w[1].Text(kMenus), "The docs") && !w.SentAnything("usr"), "nothing that arrives names a program here");
  w.Rests("a program behind a menu entry");
}

// local/commands.jsonc: it never leaves, and what it says is what an id does here.
void TestLocalCommands() {
  const std::string here = R"({"commands": [{"id": "user.here", "title": "Here", "url": "https://only-here.example/"}]})";
  World w(3);
  w[0].Save(kLocalCommands, here);
  w[1].Save(kLocalCommands, here);
  w[0].Save(kMenus, "[menu.here]\ncommand = \"user.here\"\n");
  w.All();
  Check(w[0].Synced("cfg.menu.here") && w[1].Synced("cfg.menu.here") && Has(w[1].Text(kMenus), "user.here"), "an entry that names a command of local/ is sent, and arrives where local/ has one too");
  Check(w[2].ReasonOf("cfg.menu.here") == kEntryUnknownCommand && !Has(w[2].Text(kMenus), "user.here"), "and waits where there is none");
  Check(!w.SentAnything("only-here") && Waiting(w[1]).empty() && Waiting(w[2]).empty(), "the command itself is not sent, and nobody is asked about it");
  w.Rests("commands of local/");
  w[2].Save(kLocalCommands, here);
  w.All();
  Check(w[2].Synced("cfg.menu.here"), "until there is one");

  // A page in commands.jsonc that local/ makes a program: what names it is not sent, though everybody could read it.
  w[0].Save(kLocalCommands, FileOf({kDocsProgram}));
  w[0].Save(kMenus, w[0].Text(kMenus) + "\n[menu.docs]\ncommand = \"user.docs\"\n");
  w.All();
  Check(w[0].ReasonOf("cfg.menu.docs") == kEntryNamesProgram && !w.SentAnything("usr") && !Has(w[1].Text(kMenus), "user.docs"), "a page that is a program here");
  // And one that is sent by somebody else is not written here: it would start it.
  w[1].Save(kMenus, w[1].Text(kMenus) + "\n[menu.theirs]\ncommand = \"user.docs\"\n");
  w.All();
  Check(w[0].ReasonOf("cfg.menu.theirs") == kEntryNamesProgram && !Has(w[0].Text(kMenus), "theirs") && w[2].Synced("cfg.menu.theirs"), "nor is one that comes from a computer where it is a page");
  w.Rests("a program of local/");
  // Without the file the page is back.
  w[0].Remove(kLocalCommands);
  w.All();
  Check(w[0].Synced("cfg.menu.docs") && w[0].Synced("cfg.menu.theirs") && Has(w[1].Text(kMenus), "menu.docs"), "the shared page is what counts again");
}

// ============================================================================
// 8. Chance
// ============================================================================

int g_added = 0;  // commands that were taken at the end of the runs

void TestChance(unsigned seed) {
  std::mt19937 chance(seed);
  auto roll = [&chance](int sides) { return static_cast<int>(chance() % static_cast<unsigned>(sides)); };
  World w(seed % 2 ? 1 : 2);
  const int size = static_cast<int>(w.computers.size());
  // Two of them have other commands: what one may write the other may not.
  w[1].Commands(R"({"commands": [{"id": "user.docs", "title": "Docs", "url": "https://docs.example/"}, {"id": "user.odd", "title": "Odd", "run": ["/usr/bin/true"]}]})");
  w[0].Commands(R"({"commands": [{"id": "user.docs", "title": "Docs", "url": "https://docs.example/"}, {"id": "user.odd", "title": "Odd", "url": "https://odd.example/"}]})");
  const auto file_of_menus = [&] {
    std::string text;
    const Strings titles = {"One", "Two", "Three"}, commands = {"user.docs", "tab.archive", "user.odd"};
    const auto any = [&](const Strings& of) { return of[static_cast<size_t>(roll(static_cast<int>(of.size())))]; };
    for (const std::string id : {"a", "b"}) {
      const int what = roll(5);
      if (what == 0) continue;
      const bool row = what == 1;
      text += "[menu." + id + "]\n" + (row ? "command = \"" + any(commands) + "\"\n" : "title = \"" + any(titles) + "\"\n");
      if (row && roll(4)) continue;
      for (const std::string below : {"x", "y"}) {
        if (roll(2)) text += "[menu." + id + "." + below + "]\ncommand = \"" + any(commands) + "\"\n";
      }
    }
    if (roll(3) == 0) text += "[menu.tab.archive]\ntitle = \"" + any(titles) + "\"\n";
    return text;
  };
  const auto file_of_rules = [&] {
    std::string text;
    for (const std::string id : {"p", "q"}) {
      if (roll(3)) text += "[rule." + id + "]\nsite = \"b.c\"\npeek = " + (roll(2) ? "true" : "false") + "\n";
    }
    return text;
  };
  const auto file_of_layout = [&] {
    std::string text;
    for (const std::string id : {"p", "q"}) {  // both may be for one mod
      if (roll(3)) text += "[panel." + id + "]\nmod = \"x." + (roll(4) ? id : "p") + "\"\n" + (roll(2) ? "open_at_start = true\n" : "") + (roll(2) ? "side = \"left\"\n" : "");
    }
    for (const std::string id : {"v", "w"}) {
      if (roll(3)) text += "[widget." + id + "]\n" + (roll(3) == 0 ? "slot = \"sidebar.top\"\nexec = [\"scripts/x\"]\n" : roll(2) ? "hidden = true\n" : kLine);
    }
    return text;
  };
  const auto file_of_commands = [&](const Computer& computer) {
    Strings entries = {R"({"id": "user.docs", "title": "Docs", "url": "https://docs.example/"})"};
    entries.push_back(computer.index == 1 ? R"({"id": "user.odd", "title": "Odd", "run": ["/usr/bin/true"]})" : R"({"id": "user.odd", "title": "Odd", "url": "https://odd.example/"})");
    for (const std::string id : {"p", "q"}) {
      if (roll(3)) entries.push_back(R"({"id": "user.)" + id + R"(", "title": "T", )" + (roll(4) ? R"("url": "https://)" + std::to_string(roll(3)) + R"(.example/"})" : R"("run": ["/usr/bin/true"]})"));
    }
    return FileOf(entries);
  };
  // What a person wrote into commands.jsonc of each computer, or said yes to there. Nothing else may ever be in it.
  std::map<size_t, std::set<std::pair<std::string, std::string>>> agreed;
  const auto commands_in = [&](const Computer& computer) {
    std::set<std::pair<std::string, std::string>> all;
    if (!computer.There(kCommands)) return all;
    const EntryListing listing = *computer.AdapterOf(kCommands)->List(computer.Text(kCommands));
    for (const auto& [key, here] : listing.here) {
      if (!here.value.empty()) all.emplace(key, here.value);
    }
    return all;
  };
  const auto only_agreed = [&](const Computer& computer) {
    for (const auto& one : commands_in(computer)) Check(agreed[computer.index].count(one) == 1, "seed " + std::to_string(seed) + ": nobody agreed to " + one.first + " " + one.second);
  };
  const auto say_commands = [&](Computer& computer, bool always) {
    for (const EntryShown& entry : EntryCommandsAsked(computer.hosts->view())) {
      if (!always && roll(2)) continue;
      const bool use_here = !always && roll(2);
      if (!use_here) agreed[computer.index].emplace(entry.key, entry.record_value);
      computer.hosts->Answer({entry}, use_here);
    }
  };
  int added = 0;
  const auto change_modes = [&](Computer& computer) {
    const std::string file = roll(2) ? kFocus : kDeep;
    switch (roll(6)) {
      case 0:
        computer.Remove(file);
        break;
      case 1:
        if (roll(3) == 0) stdfs::remove_all(computer.config + "/modes");
        break;
      case 2:
        computer.Save(file, roll(2) ? "title = \n" : "[settings.scripts]\ncontrol = true\n");
        break;
      default:
        computer.Save(file, "title = \"T" + std::to_string(roll(3)) + "\"\n" + (roll(2) ? "[rule.a]\ndisabled = true\n" : ""));
        break;
    }
  };
  const std::vector<EntryKind> kinds = {EntryKind::kRule, EntryKind::kMenu, EntryKind::kPanel, EntryKind::kWidget, EntryKind::kMode};
  for (int step = 0; step < 60; ++step) {
    Computer& computer = w[static_cast<size_t>(roll(size))];
    switch (roll(12)) {
      case 11:
        computer.Save(kCommands, file_of_commands(computer));
        agreed[computer.index].merge(commands_in(computer));
        break;
      case 8:
        computer.Save(kLayout, file_of_layout());
        break;
      case 9:
      case 10:
        change_modes(computer);
        break;
      case 0:
      case 1:
        computer.Save(kMenus, file_of_menus());
        break;
      case 2:
        computer.Save(kRules, file_of_rules());
        break;
      case 3:
        computer.Restart();
        break;
      case 4:
        if (roll(4) == 0) stdfs::remove(computer.root + "/notes.json");
        break;
      default:
        computer.Run(1 + roll(4));
        only_agreed(computer);
        say_commands(computer, false);
        for (const EntryKind kind : kinds) {
          for (const Question question : {Question::kDiffers, Question::kGone}) {
            if (roll(2)) computer.Say(question, kind, roll(2));
          }
        }
        break;
    }
  }
  const std::string name = "seed " + std::to_string(seed);
  for (const auto& computer : w.computers) stdfs::create_directories(computer->config + "/modes");  // (one that is missing would hold the modes for good)
  // Nobody edits any more. Each question is answered where it is asked, until there is none.
  int quiet = 0;
  for (int round = 0; round < 40 && quiet < 3; ++round) {
    const size_t before = w.Work();
    w.All(1);
    for (const auto& computer : w.computers) only_agreed(*computer);
    bool asked = false;
    for (const auto& computer : w.computers) {
      if (EntriesAsked(computer->hosts->view(), Question::kDiffers).empty() && EntriesAsked(computer->hosts->view(), Question::kGone).empty() && EntryCommandsAsked(computer->hosts->view()).empty()) continue;
      asked = true;
      added += static_cast<int>(EntryCommandsAsked(computer->hosts->view()).size());
      say_commands(*computer, true);
      for (const EntryKind kind : kinds) {
        computer->Say(Question::kDiffers, kind, false);
        computer->Say(Question::kGone, kind, false);
      }
      break;
    }
    quiet = asked || w.Work() != before ? 0 : quiet + 1;
  }
  Check(quiet == 3, name + ": they come to rest");
  for (const auto& computer : w.computers) Check(Waiting(*computer).empty(), name + ": and every command was answered");
  g_added += added;
  // What is not the same as in the vault has its reason.
  const EntryVault vault = w.net.Vault(0);
  for (const auto& computer : w.computers) {
    const std::string who = name + ", computer " + std::to_string(computer->index) + ": ";
    for (const std::string file : {kRules, kCommands, kMenus, kLayout, kFocus, kDeep}) {
      const bool mode = file.starts_with("modes/");
      if (mode && !computer->There(file)) {
        const auto record = vault.records.find("cfg.mode." + file.substr(6, file.size() - 11));
        Check(record == vault.records.end() || record->second.value.empty() || !computer->ReasonOf(record->first).empty(), who + file + " is gone everywhere, or it is said why not");
        continue;
      }
      if (mode && !computer->AdapterOf(file)->List(computer->Text(file))) continue;  // the mistake of the last edit
      const std::optional<EntryListing> listing = computer->AdapterOf(file)->List(computer->Text(file));
      Check(listing.has_value(), who + "the file is whole");
      if (!listing) continue;
      for (const auto& [key, record] : vault.records) {
        const std::optional<EntryKey> entry = ParseEntryKey(key);
        if (!entry || EntryFileName(*entry) != file) continue;
        const auto here = listing->here.find(key);
        const std::string value = here == listing->here.end() ? std::string() : here->second.value;
        const std::string reason = computer->ReasonOf(key);
        Check(value == record.value || (!reason.empty() && reason != "no such entry"), who + key + " is in step, or it is said why not: " + value + " and " + record.value + " " + reason);
      }
    }
  }
}

}  // namespace

int main(int argc, char** argv) {
  const fs::FaultHook flushed = [](const std::string& op, const std::string&) { return op == "fsync" ? fs::kFlushedForTesting : 0; };
  const fs::ScopedFaults faults(&flushed);
  if (argc > 1) {
    TestChance(static_cast<unsigned>(std::atoi(argv[1])));
    return g_failures ? 1 : 0;
  }
  TestThreeFiles();
  TestRounds();
  TestHeld();
  TestParents();
  TestArrived();
  TestAProgramBeforeTheWrite();
  TestARemovalWaitsForTheCommands();
  TestMany();
  TestWords();
  TestLayout();
  TestProgramInTheLayout();
  TestOwnIsNotAsked();
  TestWrongSection();
  TestCountAfterRemoval();
  TestModes();
  TestModesFolder();
  TestModeNames();
  TestModesThatStay();
  TestSecretModeName();
  TestModesBetween();
  TestCommands();
  TestCommandPresses();
  TestCommandPressesThatFail();
  TestCommandsThatCannotGo();
  TestCommandsThatChangeKind();
  TestCommandCards();
  TestCommandsAndMenus();
  TestLocalCommands();
  for (unsigned seed = 1; seed <= 16; ++seed) TestChance(seed);
  Check(g_added > 5, "chance has commands that wait: " + std::to_string(g_added));
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
