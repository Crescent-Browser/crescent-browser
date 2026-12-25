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

const char kSettings[] = "settings.toml", kRules[] = "rules.toml", kMenus[] = "menus.toml", kLayout[] = "layout.toml", kFocus[] = "modes/focus.toml", kDeep[] = "modes/deep.toml";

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
  void Restart() { hosts = std::make_unique<EntryHosts>(net->provider.table(), kept, EntryFileAdapters(config::PatternNormalizer())); }
  void Commands(const std::string& text) {
    commands = EntryCommands();
    commands.entries = config::ResolveCommands(config::ParseJsonc(text).value).entries;
    commands.ids = config::KeyIdsOf(commands.entries);
  }
  std::unique_ptr<EntryAdapter> AdapterOf(const std::string& file) const {
    if (file == kRules) return MakeRulesAdapter(config::PatternNormalizer());
    if (file == kLayout) return MakeLayoutAdapter(commands);
    if (file.starts_with(kEntryModesFolder)) return MakeModeAdapter(file.substr(6, file.size() - 11), config::PatternNormalizer());
    return file == kMenus ? MakeMenusAdapter(commands) : MakeSettingsAdapter();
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
      written.result = WriteEntryFile(Open(config), config, net->provider.table(), *adapter, last.file, steps, [] { return true; }, Aside(), [this](EntryNotes* next) { return SaveNotes(next); }, &written.notes);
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
        task = hosts->Written(DoWrite(now), place, *clock);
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
  EntryCommands commands;
  std::unique_ptr<EntryHosts> hosts;
  EntryLook last;
  std::function<void(const EntryTask&)> before;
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
  Check(w[1].files == Strings{kSettings, kRules, kMenus, kLayout, kEntryModesFile}, "one file after another");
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
  Check(EntryCountText(w[1].hosts->view()) == "Rules: 200 synced\nMenus: 1 synced, 200 waiting", "two hundred of each: " + EntryCountText(w[1].hosts->view()));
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
  Check(w[0].Lines() == Strings{"prs: Holds something that stays on this computer."} && EntryCountText(w[0].hosts->view()) == "Panels: 1 synced\nWidgets: 2 synced, 1 waiting", "and it is said" + Shown(w[0].Lines()) + EntryCountText(w[0].hosts->view()));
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
  };
  for (const Own& one : all) {
    for (const bool gone : {false, true}) {
      World w;
      w[0].Save(one.file, one.shared);
      w.All();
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
      Check(w[1].Text(one.file) == one.own && w[1].ReasonOf(one.key) == reason && EntriesAsked(w[1].hosts->view(), Question::kDiffers, one.kind).empty(), name + ": it stays, and nobody is asked: " + w[1].ReasonOf(one.key));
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
// 7. Chance
// ============================================================================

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
    switch (roll(11)) {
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
    bool asked = false;
    for (const auto& computer : w.computers) {
      if (EntriesAsked(computer->hosts->view(), Question::kDiffers).empty() && EntriesAsked(computer->hosts->view(), Question::kGone).empty()) continue;
      asked = true;
      for (const EntryKind kind : kinds) {
        computer->Say(Question::kDiffers, kind, false);
        computer->Say(Question::kGone, kind, false);
      }
      break;
    }
    quiet = asked || w.Work() != before ? 0 : quiet + 1;
  }
  Check(quiet == 3, name + ": they come to rest");
  // What is not the same as in the vault has its reason.
  const EntryVault vault = w.net.Vault(0);
  for (const auto& computer : w.computers) {
    const std::string who = name + ", computer " + std::to_string(computer->index) + ": ";
    for (const std::string file : {kRules, kMenus, kLayout, kFocus, kDeep}) {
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
  for (unsigned seed = 1; seed <= 16; ++seed) TestChance(seed);
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
