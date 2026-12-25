// Copyright 2026 Crescent Authors. MIT License.
// Entry sync's passes (entry_host.h; docs/plans/v0.2/entry-sync.md, row 5): the Hub's computer and joined ones, each with a config folder and notes of its own in a temporary folder and
// one vault between them (entry_net.h). A computer here carries out one task at a time, as chromium/crescent/entry_sync_host.cc does with the config service.
//  1. nothing before the switch, what travels after it, and the quiet time;
//  2. the questions: an answer is for what was shown and for nothing else, and it is used once;
//  3. a row that is written again while a pass runs;
//  4. an undo travels and does not come back; what is edited or undone after it was read is not sent; a pass that is given up does nothing more;
//  5. the switch, the link, the party or the Hub goes away at every step of a pass;
//  6. the folder, the notes and the file: gone, older (what it lacks is asked), elsewhere, read-only; which notes the checkpoint vouches for;
//  7. a Hub that does not answer, and what still goes out after the switch is off;
//  8. the words;
//  9. three computers and chance.
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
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

#include "native/core/fs/fs.h"
#include "native/core/sync/entry_host.h"
#include "native/core/sync/test/entry_net.h"

using namespace crescent::sync;
using crescent::sync::entry_test::Net;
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

const char kSize[] = "cfg.set.appearance.tab_size";
const char kDim[] = "cfg.set.peek.dim";
std::string Dimmed(const std::string& dim) { return "[peek]\ndim = \"" + dim + "\"\n"; }
std::string Sized(const std::string& size) { return "# mine\n[appearance]\ntab_size = \"" + size + "\"\nmode = \"dark\"\n"; }

// ---- One computer ----
struct Computer {
  Computer(Net* net, size_t index, int64_t* clock) : net(net), index(index), clock(clock) {
    std::string name = stdfs::temp_directory_path().string() + "/crescent-host-XXXXXX";
    root = mkdtemp(name.data());
    config = root + "/config";
    stdfs::create_directory(config);
    place.available = true;
    place.owner.kind = ConfigOwnerRead::Kind::kPresent;
    place.owner.owner = ConfigOwner{"person", net->VaultId()};
    place.party = ConfigParty{"person", index == 0 ? std::string() : net->VaultId()};
    Restart();
  }
  Computer(const Computer&) = delete;
  Computer& operator=(const Computer&) = delete;
  ~Computer() {
    std::error_code ignored;
    stdfs::remove_all(root, ignored);
  }
  // A new run of the browser: what was kept, the notes and the files are there, and nothing else.
  void Restart() { host = std::make_unique<EntryHost>(net->provider.table(), kept); }

  std::string File() const { return config + "/settings.toml"; }
  void Save(const std::string& text) { Put(File(), text); }
  std::string Text() const { return Get(File()); }

  fs::Folder Open(const std::string& path) const {
    fs::OpenResult opened;
    return fs::Folder::Open(path, &opened);
  }
  EntryNotes Notes() const {
    EntryNotes notes;
    Check(ReadEntryNotesFile(Open(root), "notes.json", &notes) == EntryNotesRead::kOk, "the notes can be read");
    return notes;
  }
  bool SaveNotes(EntryNotes* notes) { return !notes_fail && SaveEntryNotesFile(Open(root), "notes.json", notes); }
  SaveEntryNotes Saver() {
    return [this](EntryNotes* next) { return SaveNotes(next); };
  }
  SetEntryAside Aside() {
    return [this](const std::string& name, EntryAside) {
      std::error_code failed;
      stdfs::rename(config + "/" + name, root + "/aside-" + std::to_string(++aside), failed);
      return !failed;
    };
  }
  std::string FreshId() {
    std::string id = std::to_string(++ids) + std::to_string(index);
    return std::string(32 - id.size(), '0') + id;
  }
  std::optional<RecordMarker> Marker() const { return ParseRecordMarker(Get(config + "/.sync-marker")); }

  void PutMarker(const RecordMarker& marker) {
    if (at_marker) at_marker();
    Put(config + "/.sync-marker", FormatRecordMarker(marker));
    if (at_marker) at_marker();
  }
  MarkEntryFolder Marks() {
    return [this](EntryNotes* next) {
      if (next->marker.empty()) return true;
      next->marker = NextEntryMarker(*next, Marker(), FreshId());
      PutMarker(next->marker);
      return true;
    };
  }

  // The three tasks of the file sequence, in the order of chromium/crescent/config_entries.cc.
  EntryLook DoRead(const EntryTask& task) {
    EntryLook look;
    look.notes = Notes();
    const EntryNotes on_disk = look.notes;
    switch (CheckEntryNotes(task.checkpoint, task.row_keys, FreshId(), &look.notes)) {
      case EntryNotesCheck::kGood:
      case EntryNotesCheck::kFirstUse:
        break;
      case EntryNotesCheck::kNotYet:
        look.problem = "not yet";
        return look;
      case EntryNotesCheck::kLost:
        look.notes_lost = true;
    }
    const EntryPreparation prepared = PrepareEntryNotes(task.vault, task.device, config, task.told, stdfs::exists(config), Marker(), FreshId(), task.row_keys, &look.notes);
    if (prepared.kind == EntryPreparation::Kind::kTell) {
      look.tell = prepared.left_behind;
      return look;
    }
    if (prepared.kind == EntryPreparation::Kind::kFolderGone) {
      look.problem = "no folder";
      return look;
    }
    look.folder_changed = prepared.folder_changed;
    look.left = task.told;
    if (prepared.marker && !prepared.folder_changed) PutMarker(*prepared.marker);
    if (!(look.notes == on_disk) && !SaveNotes(&look.notes)) {
      look.problem = "not saved";
      return look;
    }
    if (prepared.marker && prepared.folder_changed) PutMarker(*prepared.marker);
    const std::unique_ptr<EntryAdapter> adapter = MakeSettingsAdapter();
    if (!stdfs::exists(config)) {
      look.settled = true;
      look.file.state = EntryFileState::kNotThere;
      return look;
    }
    look.settled = SettleEntryFile(Open(config), config, net->provider.table(), *adapter, Aside(), Saver(), &look.notes, nullptr, Marks());
    if (look.settled) look.file = ReadEntryFile(Open(config), *adapter);
    return look;
  }
  EntryWritten DoWrite(const EntryTask& task) {
    EntryWritten written;
    written.result.outcome = EntryWrite::kChanged;
    if (!(Notes() == last.notes)) return written;  // and nothing is said of notes that nobody checked
    written.notes = last.notes;
    EntryNotes planned = written.notes;
    if (stdfs::exists(config) && EntryBasesMove(task.steps, planned)) {
      planned.marker = NextEntryMarker(planned, Marker(), FreshId());
      PutMarker(planned.marker);
    }
    NoteEntryPlan(task.steps, &planned);
    if (!(planned == written.notes)) {
      if (!SaveNotes(&planned)) {
        written.result.outcome = EntryWrite::kNotNoted;
        return written;
      }
      written.notes = planned;
    }
    if (std::none_of(task.steps.begin(), task.steps.end(), [](const EntryStep& step) { return step.action == EntryStep::Action::kTake || step.action == EntryStep::Action::kRemove; })) {
      written.result.outcome = EntryWrite::kNothing;
      return written;
    }
    if (!stdfs::exists(config)) stdfs::create_directory(config);
    written.result = WriteEntryFile(Open(config), config, net->provider.table(), *MakeSettingsAdapter(), last.file, task.steps, [] { return true; }, Aside(), Saver(), &written.notes, nullptr, Marks());
    if (written.result.outcome == EntryWrite::kWritten) ++writes;
    return written;
  }
  EntryNoted DoNote(const EntryTask& task) {
    EntryNoted noted;
    noted.notes = Notes();
    if (task.change.kind == EntryNoteChange::Kind::kSend &&
        !EntrySendHolds(net->provider.table(), *MakeSettingsAdapter(), Open(config), Marker(), task.folder, task.change.step, noted.notes)) {
      noted.changed = true;
      return noted;
    }
    ChangeEntryNote(task.change, &noted.notes);
    if (!SaveNotes(&noted.notes)) noted.problem = "not saved";
    return noted;
  }
  std::string DoAsk(const EntryTask& task) {
    asked.push_back(task.action);
    if (task.action == "entryCommand") ++commands;
    if (silent) return std::string();
    if (task.action == "entryCommand" && !refuse_once.empty()) return "{\"ok\":false,\"error\":\"" + std::exchange(refuse_once, std::string()) + "\"}";
    if (task.action == "status" && index != 0) net->Pull(index);  // as the browser does it every few seconds
    if (task.action == "flush" && index == 0) return net->Text(0, "sync");
    std::function<bool()> still_wanted;
    if (task.action == "entryCommand") {
      still_wanted = [this, &task] {
        if (last_look) last_look();
        return EntryLastLook(net->provider.table(), *MakeSettingsAdapter(), Open(config), Marker(), task.folder, task.change.step, task.marker);
      };
    }
    if (index == 0) return net->TextWhile(0, task.action, task.args, still_wanted);
    return AskReplicaForRecords([&](const std::string& action, const std::string& args) { return net->TextWhile(index, action, args, still_wanted); }, task.action, task.args);
  }

  // One look, with all that follows from it. `before` is asked before each task, `after` once it is done and before its answer is handed back.
  void Pass() {
    EntryTask task = host->Look(place, *clock);
    while (task.kind != Kind::kNone) {
      Check(++tasks < 100000, "the passes end");
      if (tasks >= 100000) return;
      if (before) before(task);
      done.push_back(task.kind);
      const EntryTask now = task;
      if (now.kind == Kind::kAsk) {
        const std::string answer = DoAsk(now);
        if (after) after(now);
        task = host->Answered(answer, place, *clock);
      } else if (now.kind == Kind::kRead) {
        last = DoRead(now);
        if (after) after(now);
        task = host->Read(last, place, *clock);
      } else if (now.kind == Kind::kWrite) {
        EntryWritten written = DoWrite(now);
        if (spoil) spoil(&written);
        if (after) after(now);
        task = host->Written(written, place, *clock);
      } else {
        EntryNoted noted = DoNote(now);
        if (spoil_note) spoil_note(&noted);
        if (after) after(now);
        task = host->Noted(noted, place, *clock);
      }
      Check(!kept.checkpoint || !host->kept().checkpoint || kept.checkpoint->id != host->kept().checkpoint->id || host->kept().checkpoint->count >= kept.checkpoint->count, "the checkpoint never goes back");
      kept = host->kept();
    }
  }
  // Passes, each when the one before said, until one has nothing more to do.
  void Run(int passes = 6) {
    for (int i = 0; i < passes; ++i) {
      Pass();
      const std::optional<int64_t> next = host->look_in();
      *clock += std::max<int64_t>(next.value_or(1000), 1000);
      if (next.value_or(kEntryLookEveryMillis) >= kEntryLookEveryMillis && !host->view().waiting && host->view().problem.empty()) return;
    }
  }
  void Switch(bool on) { place.on = on; }
  std::map<std::string, EntryShown> Shown() const {
    std::map<std::string, EntryShown> all;
    for (const EntryShown& entry : host->view().entries) all[entry.key] = entry;
    return all;
  }
  Strings AskedOf(Question question) const {
    Strings ids;
    for (const EntryShown& entry : EntriesAsked(host->view(), question)) ids.push_back(entry.id);
    return ids;
  }
  void Say(Question question, bool use_here) { host->Answer(EntriesAsked(host->view(), question), use_here); }

  Net* net;
  const size_t index;
  int64_t* const clock;
  std::string root, config;
  EntryPlace place;
  EntryKept kept;
  std::unique_ptr<EntryHost> host;
  EntryLook last;
  std::function<void(const EntryTask&)> before, after;
  std::function<void()> last_look;  // right before the vault looks at the file for a command
  std::function<void(EntryWritten*)> spoil;
  std::function<void(EntryNoted*)> spoil_note;
  std::function<void()> at_marker;  // right before and right after the folder's marker is written
  std::vector<Kind> done;
  Strings asked;
  bool notes_fail = false, silent = false;
  std::string refuse_once;  // the error that the next command gets, which is not made
  int commands = 0, writes = 0, aside = 0, ids = 0, tasks = 0;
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
  int Commands() const {
    int all = 0;
    for (const auto& computer : computers) all += computer->commands;
    return all;
  }
  Net net;
  int64_t clock = 1000000;
  std::vector<std::unique_ptr<Computer>> computers;
};

// Both computers on, with the same tab size, which the vault has too.
void InStep(World* w, const std::string& text = Sized("compact")) {
  for (const auto& computer : w->computers) {
    computer->Save(text);
    computer->Switch(true);
  }
  w->All();
  for (const auto& computer : w->computers) {
    Check(computer->Text() == text && computer->Shown().begin()->second.synced, "in step");
    computer->done.clear();
    computer->asked.clear();
    computer->commands = computer->writes = 0;
  }
}

// ============================================================================
// 1. The switch and the quiet time
// ============================================================================

void TestTheSwitch() {
  World w;
  w[0].Save(Sized("large"));
  w[1].Save("");
  w.All();
  Check(w[0].asked.empty() && w[1].asked.empty() && w[0].done.empty() && !stdfs::exists(w[0].root + "/notes.json"), "nothing is asked, read or written before the switch is on");
  Check(!w[0].host->look_in() && EntryLines(w[0].host->view()).empty() && EntryCountText(w[0].host->view()).empty(), "and nothing is said or waited for");

  w[0].Switch(true);
  w[0].Pass();
  Check(w[0].done == std::vector<Kind>{Kind::kAsk, Kind::kAsk, Kind::kRead} && w[0].host->look_in() == kRecordQuietMillis, "the file was seen just now: it waits for the quiet time");
  w.clock += kRecordQuietMillis - 1;
  w[0].Pass();
  Check(w[0].commands == 0 && w[0].host->look_in() == 1, "to its end");
  w.clock += 1;
  w[0].Pass();
  Check(w[0].commands == 1 && w[0].asked.back() == "entryCommand" && w[0].host->look_in() == kEntryLookSoonMillis, "the one setting that syncs is sent, and the rows are looked at again soon");
  Check(EntryCountText(w[0].host->view()) == "Settings: 1 synced", "and it says so");
  w[0].Run();
  Check(w[0].commands == 1 && w[0].writes == 0 && w[0].Shown()[kSize].synced && w[0].host->look_in() == kEntryLookEveryMillis, "once");
  const EntryVault vault = w.net.Vault(0);
  Check(vault.records.size() == 1 && vault.records.at(kSize).value == "\"large\"", "and nothing else of the file is in the vault");
  Check(w[1].Text().empty(), "a computer with the switch off has nothing of it");

  w[1].Switch(true);
  w[1].Run();
  Check(w[1].Text() == "[appearance]\ntab_size = \"large\"\n" && w[1].commands == 0, "it arrives: " + w[1].Text());
  w[1].Save("[appearance]\ntab_size = \"compact\"\n");
  w[1].Pass();
  Check(w[1].commands == 0, "an edit waits for the quiet time too");
  w.All();
  Check(w[0].Text() == Sized("compact") && w[1].commands == 1 && w[0].commands == 1, "and then the edit is there, and the rest of that file is as it was");
}

// ============================================================================
// 2. The questions
// ============================================================================

void TestQuestions() {
  {  // Both edited, "Use the others'".
    World w;
    InStep(&w);
    w[0].Save(Sized("large"));
    w[1].Save(Sized("default"));
    w[0].Run();
    w[1].Run();
    Check(w[1].AskedOf(Question::kDiffers) == Strings{"appearance.tab_size"} && w[1].Text() == Sized("default") && w[1].commands == 0, "both edited: asked, and nothing is written or sent");
    Check(EntryQuestionText(EntriesAsked(w[1].host->view(), Question::kDiffers)) ==
              "1 setting is different on this computer and on your others: appearance.tab_size (“default” here, “large” on your others)", "with both versions");
    Check(EntryCountText(w[1].host->view()) == "Settings: 0 synced, 1 waiting", "it waits");
    w[1].Restart();
    w[1].Run();
    Check(w[1].AskedOf(Question::kDiffers).size() == 1, "and stays asked after a restart");
    w[1].Say(Question::kDiffers, /*use_here=*/false);
    Check(w[1].AskedOf(Question::kDiffers).empty(), "answered");
    w.All();
    Check(w[1].Text() == Sized("large") && w[0].Text() == Sized("large") && w[1].commands == 0 && w[1].writes == 1, "the others' is written, and nothing is sent");
  }
  {  // "Use this computer's".
    World w;
    InStep(&w);
    w[0].Save(Sized("large"));
    w[1].Save(Sized("default"));
    w[0].Run();
    w[1].Run();
    w[1].Say(Question::kDiffers, /*use_here=*/true);
    w.All();
    Check(w[1].Text() == Sized("default") && w[0].Text() == Sized("default") && w[1].writes == 0, "this computer's is sent, and the other takes it");
    Check(w[0].AskedOf(Question::kDiffers).empty() && w.net.Vault(0).records.at(kSize).value == "\"default\"", "without a question there");
  }
  {  // The row changed between what was shown and the press.
    World w;
    InStep(&w, Dimmed("off"));
    w[0].Save(Dimmed("strong"));
    w[1].Save(Dimmed("light"));
    w[0].Run();
    w[1].Run();
    const std::vector<EntryShown> shown = EntriesAsked(w[1].host->view(), Question::kDiffers);
    w[0].Save(Dimmed("standard"));
    w[0].Run();
    w[1].host->Answer(shown, /*use_here=*/false);
    w[1].Run();
    Check(shown.size() == 1 && w[1].Text() == Dimmed("light") && w[1].writes == 0, "an answer to another version writes nothing");
    Check(EntryQuestionText(EntriesAsked(w[1].host->view(), Question::kDiffers)) ==
              "1 setting is different on this computer and on your others: peek.dim (“light” here, “standard” on your others)", "it is asked again, with what is there now");
    // The same value, written once more, is another write of the row.
    const std::vector<EntryShown> second = EntriesAsked(w[1].host->view(), Question::kDiffers);
    for (const char* dim : {"strong", "standard"}) {
      w[0].Save(Dimmed(dim));
      w[0].Run();
    }
    w[1].host->Answer(second, /*use_here=*/true);
    w[1].Run();
    Check(w[1].commands == 0 && w[1].AskedOf(Question::kDiffers).size() == 1 && w[0].Text() == Dimmed("standard"), "also when the row says the same as then");
    // And what is here changed.
    const std::vector<EntryShown> third = EntriesAsked(w[1].host->view(), Question::kDiffers);
    w[1].Save(Dimmed("strong"));
    w[1].host->Answer(third, /*use_here=*/false);
    w[1].Run();
    Check(w[1].Text() == Dimmed("strong") && w[1].AskedOf(Question::kDiffers).size() == 1, "or when the file does not");
  }
  {  // Gone from the file, and both answers.
    for (const bool remove : {false, true}) {
      World w;
      InStep(&w);
      if (remove) {
        w[1].Save("");
      } else {
        stdfs::remove(w[1].File());
      }
      w.All();
      Check(w[1].AskedOf(Question::kGone) == Strings{"appearance.tab_size"} && w.Commands() == 0 && w[0].Text() == Sized("compact"), "an emptied and a missing file remove nothing by themselves");
      Check(EntryQuestionText(EntriesAsked(w[1].host->view(), Question::kGone)) == "1 setting is gone from settings.toml here: appearance.tab_size (“compact” on your others)", "it is asked");
      w[1].Say(Question::kGone, /*use_here=*/remove);
      w.All();
      const bool there = Has(w[0].Text(), "tab_size") && Has(w[1].Text(), "tab_size = \"compact\"");
      const bool gone = !Has(w[0].Text(), "tab_size") && !Has(w[1].Text(), "tab_size") && Has(w[0].Text(), "mode = \"dark\"");
      Check(remove ? gone : there, remove ? "removed on all computers" : "put back");
    }
  }
  {  // The switch goes off under the buttons.
    World w;
    InStep(&w);
    w[0].Save(Sized("large"));
    w[1].Save(Sized("default"));
    w[0].Run();
    w[1].Run();
    const std::vector<EntryShown> shown = EntriesAsked(w[1].host->view(), Question::kDiffers);
    w[1].Switch(false);
    w[1].Pass();
    w[1].host->Answer(shown, /*use_here=*/false);
    w[1].Switch(true);
    w[1].Run();
    Check(shown.size() == 1 && w[1].Text() == Sized("default") && w[1].AskedOf(Question::kDiffers).size() == 1, "a press with the switch off is not kept for when it is on");
  }
  {  // One computer edits, the other deletes everywhere: "deleted" is a version.
    World w;
    InStep(&w);
    w[0].Save("");
    w[0].Run();
    w[1].Save(Sized("large"));
    w[0].Say(Question::kGone, /*use_here=*/true);
    w[0].Run();
    w[1].Run();
    Check(EntryQuestionText(EntriesAsked(w[1].host->view(), Question::kDiffers)) ==
              "1 setting is different on this computer and on your others: appearance.tab_size (“large” here, deleted on your others)", "an edit against a deletion is asked");
  }
}

// Each question is answered once, and by nobody who saw another one.
void TestTheQuestionsIds() {
  auto differ = [](World* w, const std::string& both, const std::string& there, const std::string& here) {
    InStep(w, both);
    (*w)[0].Save(there);
    (*w)[1].Save(here);
    (*w)[0].Run();
    (*w)[1].Run();
    return EntriesAsked((*w)[1].host->view(), Question::kDiffers);
  };
  {  // Two windows show the same question, and each has its own buttons.
    for (const bool first : {false, true}) {
      World w;
      const std::vector<EntryShown> one = differ(&w, Sized("compact"), Sized("large"), Sized("default")), other = EntriesAsked(w[1].host->view(), Question::kDiffers);
      Check(one.size() == 1 && one == other && one[0].question_id != 0, "the same question in both");
      w[1].host->Answer(one, first);
      Check(EntriesAsked(w[1].host->view(), Question::kDiffers).empty(), "answered in one");
      w[1].host->Answer(other, !first);
      w.All();
      Check(w[0].Text() == Sized(first ? "default" : "large") && w[1].Text() == w[0].Text(), "the press in the other does nothing");
      // Nor does it later, when the very same values are asked about once more.
      w[1].host->Answer(other, !first);
      w.All();
      Check(w[1].Text() == Sized(first ? "default" : "large"), "nor later");
    }
  }
  {  // The question of now is another one than what the button was drawn with.
    World w;
    const std::vector<EntryShown> old = differ(&w, Dimmed("off"), Dimmed("strong"), Dimmed("light"));
    w[1].Run();
    Check(EntriesAsked(w[1].host->view(), Question::kDiffers) == old, "a question that did not change keeps its id");
    w[0].Save(Dimmed("standard"));
    w.All();
    const std::vector<EntryShown> now = EntriesAsked(w[1].host->view(), Question::kDiffers);
    Check(now.size() == 1 && old.size() == 1 && now[0].question_id != old[0].question_id, "another one has another id");
    const std::string text = w[1].Text();
    w[1].host->Answer(old, true);
    w[1].host->Answer(old, false);
    Check(EntriesAsked(w[1].host->view(), Question::kDiffers) == now, "a press for the old one leaves the new one open");
    w.All();
    Check(w[1].Text() == text, "and does nothing");
    // One that was made up has no question at all.
    EntryShown none;
    none.key = kDim;
    none.question = Question::kDiffers;
    w[1].host->Answer({none}, true);
    Check(EntriesAsked(w[1].host->view(), Question::kDiffers) == now, "and one without an id is for none");
  }
  {  // A press between the plan and the end of its write is for the next plan, and is not lost.
    World w;
    differ(&w, Sized("compact"), Sized("large"), Sized("default"));
    w[1].before = [&](const EntryTask& task) {
      if (task.kind != Kind::kWrite) return;
      w[1].before = nullptr;
      w[1].Say(Question::kDiffers, /*use_here=*/false);
    };
    w[1].Pass();
    Check(w[1].Text() == Sized("default"), "this plan did not know of it");
    w.All();
    Check(w[1].Text() == Sized("large"), "the next one does");
  }
  {  // Pressed, and then the folder is another one: the same text, the same row, and still another question.
    World w;
    differ(&w, Sized("compact"), Sized("large"), Sized("default"));
    w[1].Say(Question::kDiffers, /*use_here=*/false);
    stdfs::remove(w[1].config + "/.sync-marker");
    w.All();
    Check(w[1].Text() == Sized("default") && w[1].AskedOf(Question::kDiffers).size() == 1, "an answer for another folder is not used for this one");
  }
  // Or an older copy of the folder is put back, which has the same marker but for its number. Also when the read that found it was not heard any more.
  for (const bool heard : {true, false}) {
    World w;
    differ(&w, Sized("compact"), Sized("large"), Sized("default"));
    const std::vector<EntryShown> drawn = EntriesAsked(w[1].host->view(), Question::kDiffers);
    w[1].Say(Question::kDiffers, /*use_here=*/false);
    RecordMarker older = *w[1].Marker();
    --older.generation;
    Put(w[1].config + "/.sync-marker", FormatRecordMarker(older));
    if (!heard) {
      EntryTask task = w[1].host->Look(w[1].place, w.clock);
      while (task.kind == Kind::kAsk) task = w[1].host->Answered(w[1].DoAsk(task), w[1].place, w.clock);
      Check(task.kind == Kind::kRead && w[1].DoRead(task).folder_changed, "the read finds it");
      w[1].host->GiveUp();
    }
    w.All();
    Check(w[1].Text() == Sized("default") && w[0].Text() == Sized("large") && w[1].AskedOf(Question::kDiffers).size() == 1, "what was answered before a folder was put back is not used");
    w[1].host->Answer(drawn, /*use_here=*/true);
    w.All();
    Check(w[0].Text() == Sized("large") && w[1].AskedOf(Question::kDiffers).size() == 1, "nor a button that was drawn before");
    w[1].Say(Question::kDiffers, /*use_here=*/true);
    w.All();
    Check(w[0].Text() == Sized("default"), "a new answer is");
  }
  {  // Or a copy of the folder gets its place, with the very marker: a synced drive, or the person's own backup of now.
    World w;
    differ(&w, Sized("compact"), Sized("large"), Sized("default"));
    const std::vector<EntryShown> drawn = EntriesAsked(w[1].host->view(), Question::kDiffers);
    w[1].Say(Question::kDiffers, /*use_here=*/false);
    stdfs::rename(w[1].config, w[1].root + "/away");
    stdfs::copy(w[1].root + "/away", w[1].config, stdfs::copy_options::recursive);
    w.All();
    Check(w[1].Text() == Sized("default") && w[1].AskedOf(Question::kDiffers).size() == 1, "an answer for a folder is not used for a copy of it");
    w[1].host->Answer(drawn, /*use_here=*/true);
    w.All();
    Check(w[0].Text() == Sized("large") && w[1].AskedOf(Question::kDiffers).size() == 1, "nor a button that was drawn for it");
    w[1].Say(Question::kDiffers, /*use_here=*/false);
    w.All();
    Check(w[1].Text() == Sized("large"), "a new answer is");
  }
  {  // The same for another vault that has the very same row.
    World w, y;
    differ(&w, Sized("compact"), Sized("large"), Sized("default"));
    differ(&y, Sized("compact"), Sized("large"), Sized("default"));
    const EntryShown old = w[1].Shown()[kSize], there = y[1].Shown()[kSize];
    Check(old.here == there.here && old.record == there.record && old.record_seq == there.record_seq && old.vault != there.vault, "the same row in two vaults");
    w[1].Say(Question::kDiffers, /*use_here=*/false);
    w[1].net = &y.net;
    w[1].place.owner.owner.vault = w[1].place.party.vault = y.net.VaultId();
    w[1].Run();
    Check(w[1].Text() == Sized("default") && w[1].AskedOf(Question::kDiffers).size() == 1, "an answer for another vault is not used for this one");
    w[1].net = &w.net;
  }
}

// ============================================================================
// 3. A row that is written again while a pass runs
// ============================================================================

void TestRowsMove() {
  World w;
  InStep(&w);
  w[0].Save(Sized("large"));
  w[0].Run();
  // The second computer's pass has its rows and reads its file. Then the row is written again, and arrives here.
  int reads = 0;
  w[1].after = [&](const EntryTask& task) {
    if (task.kind != Kind::kRead || ++reads > 1) return;
    w[1].after = nullptr;
    w[0].Save(Sized("default"));
    w[0].Run();
    w.net.Pull(1);
  };
  w.clock += kRecordQuietMillis;
  w[1].Pass();
  Check(w[1].writes == 1 && w[1].Text() == Sized("default"), "the version that is there now is written, and the older one never: " + w[1].Text());

  // An answer for the older one is dropped in the same way.
  World u;
  InStep(&u, Dimmed("off"));
  u[0].Save(Dimmed("strong"));
  u[1].Save(Dimmed("light"));
  u[0].Run();
  u[1].Run();
  u[1].Say(Question::kDiffers, /*use_here=*/false);
  u[1].after = [&](const EntryTask& task) {
    if (task.kind != Kind::kRead) return;
    u[1].after = nullptr;
    u[0].Save(Dimmed("standard"));
    u[0].Run();
    u.net.Pull(1);
  };
  u[1].Pass();
  Check(u[1].Text() == Dimmed("light") && u[1].AskedOf(Question::kDiffers).size() == 1, "and the answer to it carries nothing out");

  // The row is written between the plan and the command: refused, planned again, and asked.
  World v;
  InStep(&v);
  v[1].Save(Sized("large"));
  v[1].before = [&](const EntryTask& task) {
    if (task.action != "entryCommand") return;
    v[1].before = nullptr;
    v.net.Send(0, kSize, "\"default\"");
  };
  v[1].Run();
  Check(v.net.Vault(0).records.at(kSize).value == "\"default\"" && v[1].AskedOf(Question::kDiffers).size() == 1, "a command for a row that is another one by now is not made");
  Check(v[1].commands == 1, "and not tried again");

  // What was just written here is no edit: the next change does not wait for the quiet time.
  World x;
  InStep(&x);
  x.net.Send(0, kSize, "\"large\"");
  x[1].Pass();
  x.net.Send(0, kSize, "\"default\"");
  const std::string first = x[1].Text();
  x[1].Pass();
  Check(first == Sized("large") && x[1].Text() == Sized("default"), "two changes in a row arrive at once");

  // A value that this build does not know.
  // The core of a computer that knows the setting would not send it, so an older one does.
  Check(entry_test::Ok(x.net.OldSync()) && x.net.OldWrites({entry_test::Put(kSize, *EntryRow("\"gigantic\""))}) && entry_test::Ok(x.net.OldSync()), "a value of a later build is in the vault");
  x[1].Save(Sized("compact"));
  x[1].Run();
  Check(x[1].Text() == Sized("compact") && x[1].commands == 0 && x[1].AskedOf(Question::kDiffers).empty(),
        "a value that cannot be read here is not written, asked about or replaced: " + x[1].Text() + std::to_string(x[1].commands) + EntryCountText(x[1].host->view()));
  Check(Has(EntryLines(x[1].host->view()).front(), "This Crescent cannot use your other computer’s version."), "and it says why");
}

// ============================================================================
// 4. Undo
// ============================================================================

void TestUndo() {
  World w(2);
  InStep(&w);
  w[0].Save(Sized("large"));
  w.All();
  Check(w[1].Text() == Sized("large") && w[2].Text() == Sized("large") && w.Commands() == 1, "a change arrives");
  // Undone on a computer it arrived at: the history puts the old text back.
  w[1].Save(Sized("compact"));
  w.All();
  Check(w[0].Text() == Sized("compact") && w[2].Text() == Sized("compact") && w[1].Text() == Sized("compact"), "the undo of a change that arrived travels");
  Check(w.Commands() == 2, "in one command");
  w.All(5);
  Check(w.Commands() == 2 && w[0].writes == 1 && w[1].writes == 1 && w[2].writes == 2, "and goes round no further");
  Check(w[0].AskedOf(Question::kDiffers).empty() && w[2].AskedOf(Question::kDiffers).empty(), "with no question");
  // The undo of the undo.
  w[1].Save(Sized("large"));
  w.All(5);
  Check(w[0].Text() == Sized("large") && w[2].Text() == Sized("large") && w.Commands() == 3, "and so does the undo of that one");
}

// ============================================================================
// 4a. An edit or an undo after the read
// ============================================================================

void TestLateEdits() {
  const std::string line = Sized("compact");
  auto sends = [](const EntryTask& task) { return task.kind == Kind::kNote && task.change.kind == EntryNoteChange::Kind::kSend; };
  // Taken out, "Remove on all computers", and put back while that pass is under way: at each of its tasks after the read.
  for (int at = 0; at < 3; ++at) {
    World w;
    InStep(&w, line);
    w[1].Save("");
    w[1].Run();
    Check(w[1].AskedOf(Question::kGone).size() == 1, "asked");
    w[1].Say(Question::kGone, /*use_here=*/true);
    bool put_back = false;
    w[1].before = [&](const EntryTask& task) {
      if (put_back || !(at == 0 ? task.action == "entryRecords" && w[1].done.back() == Kind::kRead : at == 1 ? task.kind == Kind::kWrite : sends(task))) return;
      put_back = true;
      w[1].Save(line);
    };
    w[1].Pass();
    Check(put_back && w[1].commands == 0, "put back after the read (" + std::to_string(at) + "): nothing goes out");
    Check(!w[1].Notes().entries.at(kSize).sent && w[1].host->look_in() == kEntryLookSoonMillis && w[1].host->view().problem.empty(), "and nothing is noted as sent; it is planned again soon");
    w[1].before = nullptr;
    w.All();
    Check(w.Commands() == 0 && w[0].Text() == line && w[1].Text() == line && w[1].Shown()[kSize].synced && w[1].AskedOf(Question::kGone).empty(), "and every computer keeps it, without a question");
  }
  {  // An edit that is undone before it was sent, and one that is edited on.
    for (const std::string& then : {std::string("compact"), std::string("default")}) {
      World w;
      InStep(&w, line);
      w[1].Save(Sized("large"));
      w[1].before = [&](const EntryTask& task) {
        if (sends(task)) w[1].Save(Sized(then));
      };
      w[1].Pass();
      w.clock += kRecordQuietMillis;
      w[1].Pass();
      Check(w[1].commands == 0, "an edit that is gone is not published");
      w[1].before = nullptr;
      w.All();
      Check(w[0].Text() == Sized(then) && w.Commands() == (then == "compact" ? 0 : 1), "what is there in the end is");
    }
  }
  {  // Between two commands of one pass.
    World w;
    InStep(&w, line);
    w[1].Save(Sized("large") + Dimmed("strong"));
    w[1].Pass();
    w.clock += kRecordQuietMillis;
    int notes = 0;
    w[1].before = [&](const EntryTask& task) {
      if (sends(task) && ++notes == 2) w[1].Save(line);
    };
    w[1].Pass();
    w[1].before = nullptr;
    const EntryVault vault = w.net.Vault(0);
    Check(notes == 2 && w[1].commands == 1 && vault.records.count(kDim) == 0 && vault.records.at(kSize).value == "\"large\"", "the first went out, and the second is not made: " + std::to_string(w[1].commands));
    w.All();
    Check(w[0].Text() == line && w[1].Text() == line && w.net.Vault(0).records.count(kDim) == 0, "and the undo of the first travels");
  }
  // While the replica asks the Hub, before the command is made and before it is sent: at each request of it. The look before it is over by then.
  for (const std::string& way : {std::string("a value"), std::string("a deletion"), std::string("an older marker")}) {
    bool ended = false;
    int kept_back = 0;
    for (int stop = 1; !ended && stop < 20; ++stop) {
      World w;
      InStep(&w, line);
      w[1].Save(way == "a deletion" ? "" : Sized("large"));
      if (way == "a deletion") {
        w[1].Run();
        w[1].Say(Question::kGone, /*use_here=*/true);
      } else {
        w[1].Pass();
        w.clock += kRecordQuietMillis;
      }
      int requests = 0;
      bool pushed = false, edited = false;
      w[1].before = [&](const EntryTask& task) {
        w.net.computers[1].tap = nullptr;
        if (task.action != "entryCommand" || edited) return;
        w.net.computers[1].tap = [&](const HttpRequest& request) {
          if (edited || ++requests != stop) return Net::Fate::kPass;
          edited = true;
          pushed = request.method == "POST" && request.target == "/v2/ops";
          if (way == "an older marker") {
            RecordMarker older = *w[1].Marker();
            --older.generation;
            Put(w[1].config + "/.sync-marker", FormatRecordMarker(older));
          } else {
            w[1].Save(line);
          }
          return Net::Fate::kPass;
        };
      };
      w[1].Pass();
      w[1].before = nullptr;
      w.net.computers[1].tap = nullptr;
      if (!edited) {
        ended = true;
        continue;
      }
      const std::string name = way + ", at request " + std::to_string(stop);
      const EntryVault vault = w.net.Vault(0);
      if (pushed) break;  // it is on its way: from here on the edit is one after a send
      ++kept_back;
      Check(vault.records.at(kSize).value == "\"compact\"" && w[1].host->look_in() == kEntryLookSoonMillis && !w[1].host->view().waiting && !w[1].Notes().entries.at(kSize).sent,
            name + ": what was taken back is not sent, and is planned again soon");
      w.All();
      Check(w[0].Text() == line && w[1].Text() == (way == "an older marker" ? Sized("large") : line), name + ": and it is on no computer");
    }
    Check(kept_back >= 2, way + ": the pull before the command, and the one before its sending");
  }
  // On either computer: edited back right before the Hub gets the command. And the replica cannot save that it was taken back, and then the process starts again.
  for (const size_t i : {size_t{0}, size_t{1}}) {
    for (const std::string& way : {std::string("a value"), std::string("a deletion")}) {
      for (const std::string& disk : {std::string("good"), std::string("full"), std::string("full, and started again")}) {
        World w;
        InStep(&w, line);
        const std::string name = way + " of computer " + std::to_string(i) + ", disk " + disk;
        w[i].Save(way == "a deletion" ? "" : Sized("large"));
        if (way == "a deletion") {
          w[i].Run();
          w[i].Say(Question::kGone, /*use_here=*/true);
        }
        int looks = 0;
        w[i].last_look = [&] {
          if (++looks != 2) return;
          w[i].Save(line);
          if (disk != "good") w.net.computers[i].store->FailAfter(0);
        };
        for (int pass = 0; pass < 4 && looks < 2; ++pass) {
          w[i].Pass();
          w.clock += kRecordQuietMillis;
        }
        w[i].last_look = nullptr;
        Check(looks == 2 && w.net.Vault(1 - i).records.at(kSize).value == "\"compact\"", name + ": nothing of it is in the vault");
        w.net.computers[i].store->FailAfter(-1);
        const int commands = w.Commands();
        if (disk == "full, and started again") {
          EntryRows::ForgetGivenUpForTesting();
          Check(w.net.Open(i), name + ": it starts again");
        }
        w.All();
        // After a restart what was given up goes out, as something that was sent before the edit, and the edit after it.
        Check(w[0].Text() == line && w[1].Text() == line && w.net.Vault(0).records.at(kSize).value == "\"compact\"", name + ": the text of the last save is on both: " + w[1 - i].Text());
        Check(disk == "full, and started again" || w.Commands() == commands, name + ": and nothing else was ever sent");
      }
    }
  }
  {  // "Changed" alone is enough: the machine does not go by the notes that came with it.
    World w;
    InStep(&w, line);
    w[1].Save(Sized("large"));
    w[1].Pass();
    w.clock += kRecordQuietMillis;
    bool had_notes = false;
    w[1].spoil_note = [&](EntryNoted* noted) {
      had_notes = noted->notes.entries.at(kSize).sent.has_value();
      noted->changed = true;
      noted->notes.count += 90;
    };
    w[1].Pass();
    Check(w[1].kept.checkpoint->id == w[1].Notes().id && w[1].kept.checkpoint->count <= w[1].Notes().count, "and the checkpoint does not move by them");
    Check(had_notes && w[1].commands == 0 && w[1].host->look_in() == kEntryLookSoonMillis, "told that something changed, it makes no command, whatever the notes say");
    w[1].spoil_note = nullptr;
    w.All();
    Check(w[0].Text() == Sized("large"), "and the edit goes out later");
  }
  // Another folder, or another state of it, in the place of the one that was read, with the same text.
  for (const std::string& way : {std::string("a copy"), std::string("no marker"), std::string("an older marker"), std::string("no folder")}) {
    World w;
    InStep(&w, line);
    w[1].Save(Sized("large"));
    w[1].Pass();
    w.clock += kRecordQuietMillis;
    const std::string mark = w[1].config + "/.sync-marker", old_mark = Get(mark);
    w[1].before = [&](const EntryTask& task) {
      if (!sends(task)) return;
      if (way == "a copy") {
        stdfs::rename(w[1].config, w[1].root + "/away");
        stdfs::copy(w[1].root + "/away", w[1].config, stdfs::copy_options::recursive);
      } else if (way == "no marker") {
        stdfs::remove(mark);
      } else if (way == "an older marker") {
        RecordMarker older = *w[1].Marker();
        --older.generation;
        Put(mark, FormatRecordMarker(older));
      } else {
        stdfs::rename(w[1].config, w[1].root + "/away");
      }
    };
    w[1].Pass();
    Check(w[1].commands == 0 && w[1].host->look_in() == kEntryLookSoonMillis, way + ": nothing is sent from it");
  }
  // The question itself, for what a pass does not meet.
  World w;
  InStep(&w, line);
  Computer& computer = w[1];
  EntryStep step;
  step.key = kSize;
  step.here = EntryVersion(Crypto(w.net.provider.table()), "\"compact\"");
  EntryNotes notes = computer.Notes();
  auto holds = [&](const fs::Folder& folder, const std::optional<fs::Identity>& read_from) {
    return EntrySendHolds(w.net.provider.table(), *MakeSettingsAdapter(), folder, computer.Marker(), read_from, step, notes);
  };
  const fs::Folder folder = computer.Open(computer.config);
  Check(holds(folder, folder.Id()) && !holds(folder, std::nullopt) && !holds(fs::Folder(), folder.Id()), "the same folder, or none both times");
  notes.intents["settings.toml"] = EntryIntent();
  Check(!holds(folder, folder.Id()), "not with a write that is not settled");
  notes.intents.clear();
  step.here.clear();
  Check(!holds(folder, folder.Id()) && holds(fs::Folder(), std::nullopt), "without a folder it is absent");
}

// ============================================================================
// 4b. A pass that is given up
// ============================================================================

void TestGivenUp() {
  // The switch goes off and on again under every task of a pass, before its answer is there. What waits in a queue may not be done then, and neither may the rest of the pass.
  for (const bool sends : {false, true}) {
    bool ended = false;
    for (int stop = 1; !ended && stop < 20; ++stop) {
      World w;
      InStep(&w);
      if (sends) {
        w[1].Save(Sized("large"));
        w[1].Pass();
        w.clock += kRecordQuietMillis;
      } else {
        w[0].Save(Sized("large"));
        w[0].Run();
      }
      int at = 0, commands = 0;
      bool stopped = false;
      std::vector<EntryTask> later;
      w[1].before = [&](const EntryTask& task) {
        if (stopped) later.push_back(task);
        if (++at != stop) return;
        stopped = true;
        Check(!w[1].host->cancelled(), "not yet");
        w[1].Switch(false);
        Check(w[1].host->Look(w[1].place, w.clock).kind == Kind::kNone && w[1].host->cancelled(), "given up at once");
        w[1].Switch(true);
        Check(w[1].host->Look(w[1].place, w.clock).kind == Kind::kNone && w[1].host->cancelled(), "and for good");
        commands = w[1].commands + (task.action == "entryCommand");
      };
      w[1].Pass();
      ended = !stopped;
      const std::string name = std::string(sends ? "a pass that sends" : "a pass that writes") + ", given up at task " + std::to_string(stop);
      for (const EntryTask& task : later) Check(task.kind == Kind::kNote && task.change.kind == EntryNoteChange::Kind::kAnswer, name + ": only the answer to a command is noted");
      Check(ended || (w[1].commands == commands && !w[1].host->cancelled() && w[1].host->look_in() == 0), name + ": and another pass follows at once");
      w[1].before = nullptr;
      w.All();
      Check(w[0].Text() == Sized("large") && w[1].Text() == Sized("large") && w.Commands() == 1, name + ": which does it, once");
    }
    Check(ended, "every task was one to stop at");
  }
  {  // A place that is the same gives nothing up.
    World w;
    InStep(&w);
    EntryPlace held = w[1].place;
    held.held = true;
    Check(!w[1].host->BegunElsewhere(held), "no pass runs, so none was begun elsewhere");
    Check(w[1].host->Look(w[1].place, w.clock).kind == Kind::kAsk && w[1].host->BegunElsewhere(held) && !w[1].host->BegunElsewhere(w[1].place) && w[1].host->Look(w[1].place, w.clock).kind == Kind::kNone && !w[1].host->cancelled(), "it goes on");
  }
  {  // The vault says that the command was not wanted any more: none was made, and that is no failure.
    World w;
    InStep(&w);
    w[1].Save(Sized("large"));
    w[1].Pass();
    w.clock += kRecordQuietMillis;
    w[1].refuse_once = kEntryNotWanted;
    w[1].Pass();
    Check(w[1].commands == 1 && !w[1].Notes().entries.at(kSize).sent && !w[1].host->view().waiting && w[1].host->look_in() == kEntryLookSoonMillis, "it is noted as not made");
    w[1].Pass();
    Check(w[1].commands == 2 && w[1].Shown()[kSize].synced, "and is made in the next pass");
  }
}

// ============================================================================
// 5. The ground goes away
// ============================================================================

// A pass that would write the file and one that would send, stopped before the answer of every one of its tasks.
void TestStops() {
  struct Way {
    const char* name;
    std::function<void(EntryPlace*)> goes;
  };
  const std::vector<Way> ways = {
      {"the switch", [](EntryPlace* place) { place->on = false; }},
      {"the Hub", [](EntryPlace* place) { place->available = false; }},
      {"a Move", [](EntryPlace* place) { place->held = true; }},
      {"another account", [](EntryPlace* place) { place->party.account = "somebody"; }},
      {"another vault", [](EntryPlace* place) { place->party.vault = "another-vault"; }},
      {"the link", [](EntryPlace* place) { place->owner.owner.account = "somebody"; }},
      {"an unreadable link", [](EntryPlace* place) { place->owner.kind = ConfigOwnerRead::Kind::kUnreadable; }},
      {"no link", [](EntryPlace* place) { place->owner.kind = ConfigOwnerRead::Kind::kAbsent; }},
  };
  World w;
  for (const bool sends : {false, true}) {
    for (const Way& way : ways) {
      bool ended = false;
      for (int stop = 1; !ended && stop < 20; ++stop) {
        // Each run starts in step, with one change on its way.
        for (const auto& computer : w.computers) {
          computer->place.on = computer->place.available = true;
          computer->place.held = false;
          computer->place.owner.kind = ConfigOwnerRead::Kind::kPresent;
          computer->place.owner.owner.account = computer->place.party.account = "person";
          computer->place.party.vault = computer->index == 0 ? std::string() : w.net.VaultId();
          computer->before = computer->after = nullptr;
          computer->Save(Sized("compact"));
        }
        w.All(2);
        for (const auto& computer : w.computers) {
          for (const Question question : {Question::kDiffers, Question::kGone}) computer->Say(question, true);
        }
        w.All(2);
        Computer& other = w[0];
        Computer& computer = w[1];
        Check(computer.Text() == other.Text(), "in step again");
        const std::string old = computer.Text(), size = Has(old, "compact") ? "large" : "compact";
        if (sends) {
          computer.Save(Sized(size));
          computer.Pass();
          w.clock += kRecordQuietMillis;
        } else {
          other.Save(Sized(size));
          other.Run();
        }
        const int64_t head = w.net.Head();
        const int writes = computer.writes;
        const std::string text = computer.Text();
        int at = 0;
        bool stopped = false, wrote_before = false, made_before = false;
        std::vector<EntryTask> later;
        computer.before = [&](const EntryTask& task) {
          if (stopped) later.push_back(task);
        };
        computer.after = [&](const EntryTask& task) {
          if (++at != stop) return;
          stopped = true;
          wrote_before = computer.writes != writes;
          made_before = w.net.Head() != head;
          (void)task;
          way.goes(&computer.place);
        };
        computer.Pass();
        ended = !stopped;
        const std::string name = std::string(way.name) + " goes at task " + std::to_string(stop) + (sends ? " of a pass that sends" : " of a pass that writes");
        for (const EntryTask& task : later) {
          Check(task.kind != Kind::kRead && task.kind != Kind::kWrite && task.action != "entryCommand" && task.action != "flush", name + ": then nothing is read, written or sent");
          Check(task.kind != Kind::kNote || task.change.kind == EntryNoteChange::Kind::kAnswer, name + ": only what became of a command is noted");
        }
        Check(ended || ((computer.Text() == text || wrote_before) && (w.net.Head() == head || made_before)), name + ": the file and the vault are as they were");
        computer.before = computer.after = nullptr;
      }
      Check(ended, std::string(way.name) + ": every task was one to stop at");
    }
  }
}

void TestTheLink() {
  World w;
  InStep(&w);
  w[1].place.owner.owner = ConfigOwner{"somebody", "their-vault"};
  w[1].Save(Sized("large"));
  w[1].Run();
  Check(w[1].host->view().paused && w[1].host->view().entries.empty() && EntryLines(w[1].host->view()).empty(), "with another account's link it is paused, and the theme host says why");
  Check(std::count(w[1].asked.begin(), w[1].asked.end(), "status") == static_cast<std::ptrdiff_t>(w[1].asked.size()), "and asks only who is there");
  w[1].place.owner.owner = ConfigOwner{"person", w.net.VaultId()};
  w.All();
  Check(!w[1].host->view().paused && w[0].Text() == Sized("large"), "back, it goes on");

  // Another pairing opened while the vault was asked: whose answer it is cannot be said, so nothing is judged by it.
  const ConfigParty mine = w[1].place.party;
  w[1].after = [&](const EntryTask&) { w[1].place.party = ConfigParty{"somebody", "their-vault"}; };
  w[1].Pass();
  w[1].after = nullptr;
  Check(!w[1].host->view().paused && !w[1].host->view().entries.empty() && w[1].host->look_in() == kEntryLookSoonMillis, "a party that changed during the question is asked again");
  w[1].place.party = mine;
}

// ============================================================================
// 6. The folder, the notes and the file
// ============================================================================

void TestFolders() {
  {  // The folder is not there, comes back, and an older copy of it takes its place.
    World w;
    InStep(&w);
    stdfs::copy(w[1].config, w[1].root + "/older", stdfs::copy_options::recursive);
    w[0].Save(Sized("large"));
    w.All();
    Check(w[1].Text() == Sized("large"), "taken");
    stdfs::rename(w[1].config, w[1].root + "/away");
    w[1].Run();
    Check(w[1].host->view().problem == "no folder" && !stdfs::exists(w[1].config) && w[1].commands == 0, "a folder that is away is not an empty one, and none is made in its place");
    stdfs::rename(w[1].root + "/away", w[1].config);
    w[1].Run();
    Check(w[1].host->view().problem.empty() && w[1].Shown()[kSize].synced && w[1].host->view().notices.empty(), "back, all is as before");
    stdfs::remove_all(w[1].config);
    stdfs::rename(w[1].root + "/older", w[1].config);
    w.All();
    Check(w[1].Text() == Sized("compact") && w[0].Text() == Sized("large") && w[1].commands == 0, "what an older copy of the folder holds is no edit");
    Check(w[1].AskedOf(Question::kDiffers).size() == 1 && Has(EntryLines(w[1].host->view()).back(), "Your config folder is another one than before"), "it is asked, and it says why");
    w[1].Say(Question::kDiffers, /*use_here=*/false);
    w.All();
    Check(w[1].Text() == Sized("large") && EntryLines(w[1].host->view()).empty(), "answered, and nothing more is said");
  }
  // The folder of before something arrived is put back, or one that was never here. What it lacks was here once, as far as anybody can tell: it is asked, and not filled in.
  for (const std::string& way : {std::string("an older copy"), std::string("a folder without a marker"), std::string("another computer's folder")}) {
    World w;
    InStep(&w);
    stdfs::copy(w[1].config, w[1].root + "/older", stdfs::copy_options::recursive);
    if (way != "an older copy") stdfs::remove(w[1].root + "/older/.sync-marker");
    if (way == "another computer's folder") stdfs::copy(w[0].config + "/.sync-marker", w[1].root + "/older/.sync-marker");
    w[0].Save(Sized("compact") + Dimmed("strong"));
    w.All();
    Check(Has(w[1].Text(), "dim = \"strong\""), "taken");
    // And one that came to the vault while this computer did not look.
    w[0].Save(Sized("compact") + Dimmed("strong") + "size = \"large\"\n");
    w[0].Run();
    stdfs::remove_all(w[1].config);
    stdfs::rename(w[1].root + "/older", w[1].config);
    const int writes = w[1].writes, commands = w.Commands();
    w[1].Restart();
    w[1].Run();
    Check(w[1].Text() == Sized("compact") && w[1].writes == writes && w.Commands() == commands, way + ": nothing is filled in, and nothing is removed anywhere");
    Check(w[1].AskedOf(Question::kGone) == Strings({"peek.dim", "peek.size"}) && w[1].Shown()[kSize].synced, way + ": what it lacks is asked");
    Check(Has(EntryLines(w[1].host->view()).back(), "Your config folder is another one than before"), way + ": and it says why");
    w[1].Restart();
    w[1].Run();
    Check(w[1].AskedOf(Question::kGone).size() == 2 && w[1].Text() == Sized("compact"), way + ": also after a restart");
    w[1].Say(Question::kGone, /*use_here=*/false);
    w.All();
    Check(Has(w[1].Text(), "dim = \"strong\"") && Has(w[1].Text(), "size = \"large\"") && w[0].Text().size() > Sized("compact").size(), way + ": put back when the person says so");
  }
  {  // The first use: the folder has some settings, the vault more. No question.
    World w;
    w[0].Save(Sized("compact") + Dimmed("strong"));
    w[0].Switch(true);
    w[0].Run();
    w[1].Save(Sized("compact"));
    w[1].Switch(true);
    w[1].Run();
    Check(Has(w[1].Text(), "dim = \"strong\"") && w[1].AskedOf(Question::kGone).empty() && w[1].host->view().notices.empty(), "the first use fills in what is not there, and asks nothing");
  }
  {  // A folder that nothing was ever in common with is a first use too, whatever marker it has.
    EntryNotes notes;
    const RecordMarker mark{std::string(32, 'b'), 3};
    notes.vault = "v";
    notes.device = "d";
    notes.config_folder = "/config";
    notes.marker = mark;
    EntryNotes first = notes;
    Check(!PrepareEntryNotes("v", "d", "/config", {}, true, RecordMarker{mark.folder, 2}, std::string(32, 'f'), {kSize}, &first).folder_changed && first.entries.empty(), "nothing was in common");
    // The entries of a write that was not finished are known too, and a key that is none of the vault's is not kept.
    notes.entries[kDim].base = "deleted";
    notes.entries[kDim].answer = EntryAnswer{"", "x", 3, true};
    const EntryPreparation prepared = PrepareEntryNotes("v", "d", "/config", {}, true, RecordMarker{mark.folder, 2}, std::string(32, 'f'), {kSize, "cfg.", "theme.x"}, &notes);
    Check(prepared.folder_changed && notes.entries.size() == 2 && notes.entries[kDim] == EntryNote{kEntryUnsure} && notes.entries[kSize] == EntryNote{kEntryUnsure}, "all of them are unsure, and nothing said before counts");
  }
  {  // No folder at the first use.
    World w;
    w[0].Save(Sized("large"));
    w[0].Switch(true);
    w[0].Run();
    stdfs::remove_all(w[1].config);
    w[1].Switch(true);
    w[1].Run();
    w[1].Run();
    Check(Has(w[1].Text(), "tab_size = \"large\"") && w[1].Marker(), "it is made for what arrives, and marked");
    w[1].Run();
    Check(w[1].Shown()[kSize].synced && w[1].host->view().notices.empty(), "and known again");
  }
  {  // The notes are lost, or older ones.
    for (const bool older : {false, true}) {
      World w;
      InStep(&w);
      const std::string notes = w[1].root + "/notes.json";
      stdfs::copy(notes, notes + ".older");
      w[0].Save(Sized("large"));
      w.All();
      stdfs::remove(notes);
      if (older) stdfs::rename(notes + ".older", notes);
      w[1].Save(Sized("default"));
      w[1].Restart();
      w.All();
      Check(w[1].Text() == Sized("default") && w[0].Text() == Sized("large") && w[1].AskedOf(Question::kDiffers).size() == 1, "with notes that are missing or old every difference is asked");
      Check(Has(EntryLines(w[1].host->view()).back(), "missing or old"), "and it says why");
    }
  }
  {  // A write was cut short in another config folder: said before the notes forget it.
    World w;
    InStep(&w);
    EntryNotes notes = w[1].Notes();
    const std::string other = w[1].root + "/other";
    const Crypto crypto(w.net.provider.table());
    notes.intents["settings.toml"] = EntryIntent{EntryVersion(crypto, "a"), EntryVersion(crypto, "b"), ".crescent-tmp-0123456789abcdef", {}, "", "", other};
    ++notes.count;
    Put(w[1].root + "/notes.json", WriteEntryNotes(notes));
    const std::string file = other + "/.crescent-tmp-0123456789abcdef";
    bool kept_first = false;
    // (As in a run with another folder.)
    notes.config_folder = other;
    Put(w[1].root + "/notes.json", WriteEntryNotes(notes));
    w[1].before = [&](const EntryTask& task) {
      if (task.kind == Kind::kRead && !task.told.empty()) kept_first = w[1].kept.left == Strings{file} && !w[1].Notes().intents.empty();
    };
    w[1].Pass();
    Check(kept_first && w[1].Notes().intents.empty(), "what another folder may still hold is kept before the notes forget it");
    Check(w[1].kept.left == Strings{file} && Has(EntryLines(w[1].host->view()).back(), file), "and is said");
    w[1].Restart();
    Check(Has(EntryLines(w[1].host->view()).back(), file), "also after a restart");
  }
}

// What a write says of notes that this pass did not read is not taken over: the checkpoint would vouch for them.
void TestTheCheckpoint() {
  World w;
  InStep(&w);
  w[0].Save(Sized("large"));
  w[0].Run();
  const EntryCheckpoint before = *w[1].kept.checkpoint;
  w[1].spoil = [&](EntryWritten* written) {
    w[1].spoil = nullptr;
    written->result.outcome = EntryWrite::kChanged;
    written->notes.id = std::string(32, 'd');
    written->notes.count = 99;
  };
  w[1].Pass();
  Check(w[1].kept.checkpoint->id == before.id && w[1].kept.checkpoint->count < 99, "notes of another id are not vouched for");
  // Other notes come to the disk between the read and the write.
  World y;
  InStep(&y);
  y[0].Save(Sized("large"));
  y[0].Run();
  y[1].before = [&](const EntryTask& task) {
    if (task.kind != Kind::kWrite) return;
    y[1].before = nullptr;
    EntryNotes other = y[1].Notes();
    other.id = std::string(32, 'd');
    other.count = 99;
    other.entries.clear();
    Put(y[1].root + "/notes.json", WriteEntryNotes(other));
  };
  y[1].Pass();
  Check(y[1].writes == 0 && y[1].kept.checkpoint->id != std::string(32, 'd'), "nothing is written from them, and they are not vouched for");
  y.All();
  Check(y[1].Text() == Sized("compact") && y[1].AskedOf(Question::kDiffers).size() == 1 && Has(EntryLines(y[1].host->view()).back(), "missing or old"), "so the next read finds them out, and asks");
}

// The notes are gone. The rows say what was shared, so what differs and what is gone is asked, and nothing is taken for new.
void TestLostNotes() {
  World w;
  InStep(&w);
  stdfs::remove(w[1].root + "/notes.json");
  w[1].Save("");
  w[1].Run();
  Check(w[1].AskedOf(Question::kGone) == Strings{"appearance.tab_size"} && w[1].Text().empty() && w[1].commands == 0, "what was shared and is gone is asked about, not written again");
  Check(Has(EntryLines(w[1].host->view()).back(), "was missing or old"), "and it says why");
  // An older count in an answer does not take the checkpoint back.
  w[1].after = [&](const EntryTask& task) {
    if (task.kind == Kind::kRead) w[1].last.notes.count = 0;
  };
  w[1].Pass();
  w[1].after = nullptr;
}

// A backup of the config folder can be made at any moment of a pass that takes something. Put back later, it is asked about unless it is the folder as it is now: never may it have the old settings
// with the marker of now.
void TestBackupsOfAPass() {
  struct Backup {
    std::string text, marker;
    bool operator==(const Backup&) const = default;
  };
  // In step but for the row that is in the vault, and one that both have already but this computer's notes do not (both kinds of a base that moves are in one pass then).
  auto ready = [](World* w, bool both) {
    InStep(w);
    if (both) {
      (*w)[1].place.on = false;
      (*w)[1].Save(Sized("compact") + Dimmed("strong"));
    }
    (*w)[0].Save(Sized("large") + (both ? Dimmed("strong") : std::string()));
    (*w)[0].Run();
    (*w)[1].place.on = true;
  };
  for (const bool both : {false, true}) {
    std::vector<Backup> backups;
    {
      World w;
      ready(&w, both);
      Computer& computer = w[1];
      const auto keep = [&] {
        const Backup now{computer.Text(), Get(computer.config + "/.sync-marker")};
        if (std::find(backups.begin(), backups.end(), now) == backups.end()) backups.push_back(now);
      };
      computer.at_marker = keep;
      computer.before = [&](const EntryTask&) { keep(); };
      const fs::FaultHook hook = [&](const std::string& op, const std::string&) {
        if (op != "open") keep();
        return op == "fsync" ? fs::kFlushedForTesting : 0;
      };
      const fs::ScopedFaults faults(&hook);
      computer.Run();
      keep();
    }
    Check(backups.size() == (both ? 4u : 3u) && Has(backups.back().text, "large"), "the folder had so many states: " + std::to_string(backups.size()));
    for (size_t i = 0; i < backups.size(); ++i) {
      const Backup& backup = backups[i];
      const bool last = i + 1 == backups.size(), old = Has(backup.text, "compact");
      const std::string name = std::string(both ? "both kinds" : "one take") + ", backup " + std::to_string(i);
      Check(last || backup.marker != backups.back().marker, name + ": only the folder as it is now has the marker of now");
      World w;
      ready(&w, both);
      w[1].Run();
      Check(w[1].Text() == backups.back().text && Get(w[1].config + "/.sync-marker") == backups.back().marker, name + ": the pass is the same each time");
      const int commands = w.Commands();
      w[1].Save(backup.text);
      Put(w[1].config + "/.sync-marker", backup.marker);
      w[1].Restart();
      w[1].Run();
      Check(w.Commands() == commands && Has(w[0].Text(), "large"), name + ": nothing of it is sent");
      Check(w[1].Text() == backup.text && (w[1].AskedOf(Question::kDiffers).size() == 1) == old && w[1].host->view().notices.empty() != old, name + ": it is asked about");
    }
  }
  {  // It was put back, and the notes cannot say so yet: the folder keeps its old marker until they do.
    World w;
    InStep(&w);
    const std::string text = w[1].Text(), marker = Get(w[1].config + "/.sync-marker");
    w[0].Save(Sized("large"));
    w.All();
    w[1].Save(text);
    Put(w[1].config + "/.sync-marker", marker);
    w[1].notes_fail = true;
    w[1].Run();
    Check(w[1].host->view().problem == "not saved" && Get(w[1].config + "/.sync-marker") == marker, "notes that cannot be saved leave the marker as it was");
    w[1].notes_fail = false;
    w[1].Restart();
    w[1].Run();
    Check(w[1].AskedOf(Question::kDiffers).size() == 1 && w[1].Text() == text && w[1].commands == 0 && w[0].Text() == Sized("large"), "so the next look still sees an older copy");
  }
}

void TestTheMarkerHolds() {
  EntryNotes notes;
  const RecordMarker mark{std::string(32, 'b'), 3};
  Check(!EntryMarkerHolds(notes, mark), "notes without a marker hold with none");
  notes.marker = mark;
  Check(EntryMarkerHolds(notes, mark) && EntryMarkerHolds(notes, RecordMarker{mark.folder, 4}), "the same marker, or a later one of the same folder");
  Check(!EntryFolderChanged(notes, RecordMarker{mark.folder, 2}) && !EntryMarkerHolds(notes, RecordMarker{mark.folder, 2}), "an older copy, also with nothing in common");
  Check(!EntryMarkerHolds(notes, RecordMarker{std::string(32, 'c'), 3}) && !EntryMarkerHolds(notes, std::nullopt), "another folder, or no marker");
}

void TestFiles() {
  {  // Read-only: what is new here still goes out.
    World w;
    InStep(&w);
    w[0].Save(Sized("large"));
    w[0].Run();
    w[1].Save(Sized("compact") + "\n[peek]\ndim = \"strong\"\n");
    chmod(w[1].File().c_str(), 0400);
    w[1].Run(8);
    Check(w[1].Text() == Sized("compact") + "\n[peek]\ndim = \"strong\"\n" && Has(w[1].host->view().problem, "read-only"), "a read-only file is not written, and it says so");
    Check(w.net.Vault(0).records.count(kDim) == 1, "what is new in it is sent all the same");
    Check(EntryCountText(w[1].host->view()) == "Settings: 1 synced, 1 waiting", "one waits");
    chmod(w[1].File().c_str(), 0600);
    w.All(6);
    Check(w[1].Text() == Sized("large") + "\n[peek]\ndim = \"strong\"\n" && w[1].host->view().problem.empty(), "until it can be written");
  }
  {  // An earlier write that is still to be put right.
    World w;
    InStep(&w);
    w[0].Save(Sized("large"));
    w[0].Run();
    w[1].after = [&](const EntryTask& task) {
      if (task.kind == Kind::kRead) w[1].last.settled = false;
    };
    w[1].Run();
    Check(w[1].Text() == Sized("compact") && w[1].writes == 0 && Has(w[1].host->view().problem, "could not be finished yet"), "until it is settled nothing is planned");
    w[1].after = nullptr;
    w.All();
    Check(w[1].Text() == Sized("large") && w[1].host->view().problem.empty(), "and then all goes on");
  }
  {  // Saved in the moment before the write: not a failure, so the next pass does not hold back.
    World w;
    InStep(&w);
    w[0].Save(Sized("large"));
    w[0].Run();
    w[1].before = [&](const EntryTask& task) {
      if (task.kind != Kind::kWrite) return;
      w[1].before = nullptr;
      w[1].Save(Sized("compact") + "# more\n");
    };
    w[1].Pass();
    Check(w[1].writes == 0 && w[1].host->look_in() == kEntryLookSoonMillis && w[1].host->view().problem.empty(), "a file that changed is not written over");
    w[1].Save(Sized("compact"));
    w.clock += kEntryLookSoonMillis;
    w[1].Pass();
    Check(w[1].writes == 1 && w[1].Text() == Sized("large"), "it is planned again at once");
  }
  {  // It cannot be read as settings.
    World w;
    InStep(&w);
    w[1].Save("[appearance\n");
    w[0].Save(Sized("large"));
    w.All();
    Check(w[1].Text() == "[appearance\n" && w[1].commands == 0 && Has(w[1].host->view().problem, "has a mistake"), "a file that does not parse is left alone");
    Check(w[1].AskedOf(Question::kGone).empty(), "and nothing in it is gone");
    stdfs::remove(w[1].File());
    symlink("nowhere", w[1].File().c_str());
    w[1].Run();
    Check(stdfs::is_symlink(w[1].File()) && Has(w[1].host->view().problem, "is a link") && w[1].AskedOf(Question::kGone).empty(), "a link to nowhere is not a missing file");
  }
  {  // The notes cannot be saved: nothing is sent and nothing is written.
    World w;
    InStep(&w);
    w[0].Save(Sized("large"));
    w[0].Run();
    w[1].Save(Sized("compact") + "\n[peek]\ndim = \"strong\"\n");
    w[1].notes_fail = true;
    w[1].Run();
    Check(w[1].Text() == Sized("compact") + "\n[peek]\ndim = \"strong\"\n" && w[1].commands == 0 && !w[1].host->view().problem.empty(), "without notes nothing is done");
    w[1].notes_fail = false;
    w.All();
    Check(w[1].Text() == Sized("large") + "\n[peek]\ndim = \"strong\"\n" && w.net.Vault(0).records.count(kDim) == 1, "and with them all is");
  }
  {  // A value that has no form Crescent changes, beside one that has.
    World w;
    InStep(&w);
    w[1].Save("appearance = {tab_size = \"compact\", mode = \"dark\"}\n");
    w[0].Save(Sized("large"));
    w.All();
    Check(w[1].Shown()[kSize].reason == kEntryNotEditable && EntryLines(w[1].host->view()) == Strings{"appearance.tab_size: Written in a way Crescent does not change."}, "it is held, with the reason");
  }
}

// ============================================================================
// 7. The Hub does not answer
// ============================================================================

void TestTheHub() {
  World w;
  InStep(&w);
  // The command is lost on its way, and waits.
  w[1].Save(Sized("large"));
  w[1].before = [&](const EntryTask& task) {
    if (task.action != "entryCommand") return;
    w.net.computers[1].tap = [](const HttpRequest& sent) { return sent.method == "POST" && Has(sent.target, "/ops") ? Net::Fate::kLostBefore : Net::Fate::kPass; };
  };
  w[1].Run();
  w[1].before = nullptr;
  Check(w[1].commands == 1 && w[0].Text() == Sized("compact"), "a command that waits is made once: " + std::to_string(w[1].commands));
  Check(w[1].Shown()[kSize].reason == kEntryOnItsWay && Has(EntryLines(w[1].host->view()).back(), "appearance.tab_size is still on its way to your other computers."), "and is said to be on its way, as the rows have it");
  // Off now: nothing more is sent by a pass, and what waits is said.
  w[1].Switch(false);
  w[1].asked.clear();
  w[1].Run();
  Check(EntryLines(w[1].host->view()) == Strings{"appearance.tab_size is still on its way to your other computers."} && !w[1].host->view().on, "switched off, it still says so");
  Check(std::count(w[1].asked.begin(), w[1].asked.end(), "flush") == 0 && w[1].commands == 1, "and does not send it");
  w[1].Restart();
  w[1].Run();
  Check(!EntryLines(w[1].host->view()).empty(), "also after a restart");
  w.net.computers[1].tap = nullptr;
  w.net.Sync(1);  // the browser's own sync, of pins and tabs
  w[1].Run();
  Check(EntryLines(w[1].host->view()).empty() && !w[1].host->look_in(), "until it is gone, and then nothing is looked at any more");
  w[0].Run();
  Check(w[0].Text() == Sized("large"), "it arrived");

  // Of two edits only the first is made while it waits: the other would only be refused behind it.
  World y;
  InStep(&y);
  y[1].Save(Sized("large") + Dimmed("strong"));
  y.net.computers[1].tap = [](const HttpRequest& sent) { return sent.method == "POST" && Has(sent.target, "/ops") ? Net::Fate::kLostBefore : Net::Fate::kPass; };
  y[1].Pass();
  y.clock += kRecordQuietMillis;
  y[1].Pass();
  Check(y[1].commands == 1 && y[1].host->view().waiting, "one command waits, and no other is tried behind it");
  y.net.computers[1].tap = nullptr;
  y.All();
  Check(Has(y[0].Text(), "tab_size = \"large\"") && Has(y[0].Text(), "dim = \"strong\"") && y[1].Shown()[kDim].synced, "then both arrive: " + y[0].Text());

  // One that has no room in the library does not hold up the others.
  World z;
  InStep(&z);
  z[1].Save(Sized("large") + Dimmed("strong"));
  z[1].Pass();
  z.clock += kRecordQuietMillis;
  z[1].refuse_once = "VAULT_FULL";
  z[1].Pass();
  Check(z[1].commands == 2 && EntryCountText(z[1].host->view()) == "Settings: 1 synced, 1 not synced", "a full library: the next one is tried: " + EntryCountText(z[1].host->view()));

  // Something else waits: it goes first.
  World v;
  InStep(&v);
  v.net.computers[1].up = false;
  v[1].Save(Sized("large"));
  v.net.Call(1, "command", entry_test::Obj({{"command", entry_test::CommandOf({entry_test::PinOp("a")})}}));
  v[1].Run();
  Check(v[1].commands <= 6 && v[0].Text() == Sized("compact") && v[1].host->view().waiting, "with no Hub it waits: " + std::to_string(v[1].commands));
  Check(Has(EntryLines(v[1].host->view()).front(), "Waits until your Hub can be reached."), "and says so");
  v.net.computers[1].up = true;
  v[1].asked.clear();
  v.All();
  Check(std::count(v[1].asked.begin(), v[1].asked.end(), "flush") == 1 && v[0].Text() == Sized("large") && !v[1].host->view().waiting, "what waited is sent first, and then the entry");

  // No answer to anything.
  World u;
  InStep(&u);
  u[1].silent = true;
  u[1].Save(Sized("large"));
  u[1].Run();
  Check(u[1].host->view().waiting && u[1].commands == 0 && u[1].Shown()[kSize].synced, "without an answer what was found last stays");
  u[1].silent = false;
  u[1].before = [&](const EntryTask& task) { u[1].silent = task.action == "entryCommand"; };
  while (u[1].commands == 0 && u[1].tasks < 1000) {
    u[1].Pass();
    if (u[1].commands == 0) u.clock += kEntryLookSoonMillis;
  }
  u[1].Pass();
  Check(u[1].commands == 1, "a command that failed is not made again at once");
  u[1].Run(2);
  const EntryNotes notes = u[1].Notes();
  Check(u[1].commands >= 1 && notes.entries.at(kSize).sent && !notes.entries.at(kSize).sent->queued, "a command with no answer stays noted as one that may have been made");
  u[1].before = nullptr;
  u[1].silent = false;
  u.All();
  Check(u[0].Text() == Sized("large") && u[1].Shown()[kSize].synced, "and the rows say that it was not");

  // Given up in the middle.
  World x;
  InStep(&x);
  EntryTask task = x[1].host->Look(x[1].place, x.clock);
  Check(task.action == "status" && x[1].host->busy(), "it runs");
  Check(x[1].host->Look(x[1].place, x.clock).kind == Kind::kNone, "one pass at a time");
  x[1].host->GiveUp();
  Check(!x[1].host->busy() && x[1].host->look_in() == 0, "given up, it looks again");
}

// ============================================================================
// 8. The words
// ============================================================================

// A replica whose only link is the single binding of an early build has no floor: every command is refused until that link is made again.
void TestTheEarlyBinding() {
  struct Replica {
    std::string status = R"({"ok":true,"localProfile":"Default","remoteProfile":"pa","links":[{"local":"Default","remote":"pa"}]})";
    std::string refusal = R"({"ok":false,"error":"NOT_LINKED"})";
    bool linked = false, links = true;
    Strings calls;
    std::string Ask(const std::string& action) {
      return AskReplicaForEntries(
          [this](const std::string& what, const std::string& with) {
            calls.push_back(what + with);
            if (what == "status") return status;
            return linked ? std::string(R"({"ok":true})") : refusal;
          },
          [this](const std::string& local, const std::string& remote) {
            calls.push_back("link " + local + " " + remote);
            linked = links;
            return std::string(links ? R"({"ok":true})" : R"({"ok":false,"error":"NOT_READY"})");
          },
          action, "{}");
    }
  };
  Replica early;
  Check(early.Ask("entryCommand") == R"({"ok":true})" && early.calls == Strings{"entryCommand{}", "status{}", "link Default pa", "entryCommand{}"}, "the link is made again, and the command is asked once more");
  Replica refused;
  refused.links = false;
  Check(refused.Ask("entryCommand") == refused.refusal && refused.calls.size() == 3, "a link that is not made changes nothing");
  Replica rows;
  Check(rows.Ask("entryRecords") == rows.refusal && rows.calls.size() == 1, "a question never links");
  Replica other;
  other.refusal = R"({"ok":false,"error":"QUEUE_BUSY"})";
  Check(other.Ask("entryCommand") == other.refusal && other.calls.size() == 1, "nor does another refusal");
  for (const char* status : {R"({"ok":true,"localProfile":"","remoteProfile":"","links":[{"local":"Default","remote":"pa"}]})", R"({"ok":true,"localProfile":"Default","remoteProfile":"pa","links":[]})",
                             R"({"ok":true,"localProfile":"Default","remoteProfile":"pa","links":[{"local":"Default","remote":"pa"},{"local":"Profile 1","remote":"pb"}]})",
                             R"({"ok":true,"localProfile":"Default","remoteProfile":"pa","links":[{"local":"Default","remote":"pb"}]})"}) {
    Replica unlike;
    unlike.status = status;
    Check(unlike.Ask("entryCommand") == unlike.refusal && unlike.calls.size() == 2, std::string("no link is made for ") + status);
  }
}

void TestWords() {
  Check(EntryReasonText(kEntryTooLarge, "a.b") == "a.b: Too large to sync.", "too large");
  Check(EntryReasonText(kEntryVaultFull, "a.b") == "a.b: You have reached the limit for synced customizations.", "the cap");
  Check(EntryReasonText(kEntryLibraryFull, "a.b") == "a.b: Your library is full, so this was not synced.", "the library");
  Check(EntryReasonText(kEntryNamesProgram, "a.b") == "a.b: Names a program on this computer.", "a program");
  Check(EntryReasonText(kEntryHoldsSecret, "a.b") == "a.b: Looks like it holds a secret. Take it out, and this syncs.", "a secret");
  Check(EntryReasonText(kEntryStaysHere, "a.b") == "a.b: Holds something that stays on this computer.", "a widget or a mode that does not travel");
  Check(EntryReasonText(kEntryHasMistake, "a.b") == "a.b: Has a mistake, so it is not sent.", "a mistake");
  Check(EntryReasonText(kEntryRefusedRecord, "a.b") == "a.b: This Crescent cannot use your other computer’s version.", "a value of now that is not read");
  Check(EntryReasonText(kEntryNewerRecord, "a.b") == "a.b: Your other computer’s version needs a newer Crescent.", "a newer one");
  Check(EntryReasonText("", "a.b").empty() && EntryReasonText("NO_SUCH", "a.b").empty(), "nothing to say");
  EntryView view;
  view.on = true;
  EntryShown differs;
  differs.id = "peek.dim";
  differs.question = Question::kDiffers;
  differs.value = "true";
  differs.record_value = "3";
  view.entries = {differs, differs};
  Check(EntryQuestionText(EntriesAsked(view, Question::kDiffers)) == "2 settings are different on this computer and on your others: peek.dim (true here, 3 on your others), peek.dim (true here, 3 on your others)", "two of them");
  Check(EntriesAsked(view, Question::kGone).empty() && EntriesAsked(view, Question::kNone).empty() && EntryQuestionText({}).empty(), "none");
  EntryShown other = differs;
  other.id = "appearance.tab_size";
  Check(EntryAnswerDescription({differs, other}) == "For peek.dim, appearance.tab_size" && EntryAnswerDescription({}).empty(), "what a button is for");
  view.saves = {"config-backups/saves/settings.toml/x"};
  Check(EntryLines(view) == Strings{"Saves of yours that are not in place, kept in your config folder: config-backups/saves/settings.toml/x"}, "the saves");

  // A setting with a value no reader takes is held, and what it had stays in the vault.
  World w;
  InStep(&w);
  w[1].Save(Sized("huge"));
  w.All();
  Check(EntryLines(w[1].host->view()) == Strings{"appearance.tab_size: Has a mistake, so it is not sent."} && w[0].Text() == Sized("compact"), "a mistake is not sent");
}

// ============================================================================
// 9. Three computers and chance
// ============================================================================

void TestChance(unsigned seed) {
  std::mt19937 chance(seed);
  auto roll = [&chance](int sides) { return static_cast<int>(chance() % static_cast<unsigned>(sides)); };
  World w(2);
  const Strings sizes = {"compact", "large", "default"}, dims = {"light", "strong"};
  for (const auto& computer : w.computers) computer->Switch(true);
  for (int step = 0; step < 60; ++step) {
    Computer& computer = w[static_cast<size_t>(roll(3))];
    switch (roll(8)) {
      case 0:
      case 1:
      case 2: {
        std::string text;
        if (roll(6)) text += "[appearance]\ntab_size = \"" + sizes[static_cast<size_t>(roll(3))] + "\"\n";
        if (roll(3)) text += "[peek]\ndim = \"" + dims[static_cast<size_t>(roll(2))] + "\"\n";
        computer.Save(text);
        break;
      }
      case 3:
        computer.Restart();
        break;
      case 4:
        if (computer.index) w.net.computers[computer.index].up = roll(2);
        break;
      case 5:
        computer.Switch(roll(3));
        break;
      default:
        computer.Run(1 + roll(3));
        for (const Question question : {Question::kDiffers, Question::kGone}) {
          if (roll(2)) computer.Say(question, roll(2));
        }
        break;
    }
  }
  for (Net::Computer& computer : w.net.computers) computer.up = true;
  for (const auto& computer : w.computers) computer->Switch(true);
  // From here on nobody edits anything. Each question is answered at the first computer that has one, and then every computer has the same.
  for (int round = 0; round < 12; ++round) {
    w.All(2);
    for (const auto& computer : w.computers) {
      if (computer->AskedOf(Question::kDiffers).empty() && computer->AskedOf(Question::kGone).empty()) continue;
      computer->Say(Question::kDiffers, false);
      computer->Say(Question::kGone, false);
      break;
    }
  }
  const auto values = [&](size_t i) {
    std::map<std::string, std::string> all;
    const std::optional<EntryListing> listing = MakeSettingsAdapter()->List(w[i].Text());
    for (const auto& [key, here] : listing->here) all[key] = here.value;
    return all;
  };
  std::map<std::string, std::string> vault;
  for (const auto& [key, record] : w.net.Vault(0).records) {
    if (record.kind == EntryRecord::Kind::kLive) vault[key] = record.value;
  }
  const std::string name = "seed " + std::to_string(seed);
  for (size_t i = 0; i < 3; ++i) Check(values(i) == vault, name + ": every computer has what the vault has: " + std::to_string(i) + "\n" + w[i].Text());
  const int commands = w.Commands();
  w.All(4);
  Check(w.Commands() == commands, name + ": and nothing more is sent");
}

}  // namespace

int main() {
  // No flush waits for the drive here: what a stop at any moment leaves is entry_files_test.cc's.
  const fs::FaultHook flushed = [](const std::string& op, const std::string&) { return op == "fsync" ? fs::kFlushedForTesting : 0; };
  const fs::ScopedFaults faults(&flushed);
  TestTheSwitch();
  TestQuestions();
  TestTheQuestionsIds();
  TestLateEdits();
  TestGivenUp();
  TestTheCheckpoint();
  TestRowsMove();
  TestUndo();
  TestStops();
  TestTheLink();
  TestFolders();
  TestLostNotes();
  TestTheMarkerHolds();
  TestBackupsOfAPass();
  TestFiles();
  TestTheHub();
  TestTheEarlyBinding();
  TestWords();
  for (unsigned seed = 1; seed <= 8; ++seed) TestChance(seed);
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
