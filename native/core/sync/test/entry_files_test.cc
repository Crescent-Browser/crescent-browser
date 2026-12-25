// Copyright 2026 Crescent Authors. MIT License.
// Entry sync's files (entry_files.h, entry_adapter.h; docs/plans/v0.2/entry-sync.md, sections 3 and 4), with real files in a temporary folder:
//  1. the settings adapter: the nine keys and no others, what is there and what is a mistake, and edits that touch no other byte;
//  2. reading: a missing, an emptied, an unreadable, a linked and an unparsable file are different answers;
//  3. writing: every refusal leaves every byte, and a save made at any moment stays;
//  4. a stop after every call to the file system and around every save, and every call failing once: nothing is lost, taken twice or sent back.
// The computer of these tests goes through the caller's order (entry_files.h) with its notes in a file. The fault hook of the file layer stops or fails the calls.
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "native/core/config/settings_map.h"
#include "native/core/fs/fs.h"
#include "native/core/sync/entry_adapter.h"
#include "native/core/sync/entry_files.h"
#include "native/core/sync/entry_sync.h"
#include "native/core/sync/providers/openssl_crypto.h"

using namespace crescent::sync;
using crescent::sync::providers::OpenSslCrypto;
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

using Action = EntryStep::Action;
using Question = EntryStep::Question;

const OpenSslCrypto& Provider() {
  static const OpenSslCrypto* const provider = new OpenSslCrypto();
  return *provider;
}
std::string Hash(const std::string& value) { return EntryVersion(Crypto(Provider().table()), value); }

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
bool There(const std::string& path) {
  struct stat info;
  return lstat(path.c_str(), &info) == 0;
}

const char kSize[] = "cfg.set.appearance.tab_size";
const char kSide[] = "cfg.set.sidebar.side";
const char kDim[] = "cfg.set.peek.dim";
const char kOld[] = "# mine\n[appearance]\ntab_size = \"compact\"  # small\nmode = \"dark\"\n\n[sidebar]\n  side = \"left\"\n";
const char kNew[] = "# mine\n[appearance]\ntab_size = \"large\"  # small\nmode = \"dark\"\n\n[sidebar]\n  side = \"left\"\n";

EntryRecord RecordOf(const std::string& key, const std::string& value) {
  const Crypto crypto(Provider().table());
  EntryRecord record = ReadEntryRow(crypto, key, value.empty() ? *EntryDeletionRow(Hash("1")) : *EntryRow(value), "all");
  record.seq = 1;
  record.waiting.emplace();
  record.unseen.emplace();
  return record;
}

// fs::ScopedFaults, without the slow flush past the drive's own cache (publish_test.cc makes that one): the files that asked for it are listed, and get a usual flush.
std::vector<std::string> g_to_drive;
class Faults {
 public:
  explicit Faults(const fs::FaultHook* hook)
      : hook_([hook](const std::string& op, const std::string& path) {
          if (op != "fullfsync") return hook ? (*hook)(op, path) : 0;
          g_to_drive.push_back(path);
          return ENOTSUP;
        }),
        faults_(&hook_) {}

 private:
  fs::FaultHook hook_;
  fs::ScopedFaults faults_;
};

// One computer: its config folder, its notes on the disk, and one pass over settings.toml.
struct Computer {
  std::string root, config, file, notes_path;
  std::unique_ptr<EntryAdapter> adapter = MakeSettingsAdapter();
  std::map<std::string, EntryRecord> records;
  std::function<void()> after_look;                 // between the look and the write
  std::function<void(const std::string&)> at_save;  // "before" and "after" each save of the notes and each copy
  int fail_save = -1;                               // the save with this number, from 0, fails
  int saves = 0, copies = 0;
  bool fail_aside = false;
  int moved = 0;
  bool unsaved = false;  // the disk may hold other notes than the ones in memory

  Computer() {
    std::string name = stdfs::temp_directory_path().string() + "/crescent-entry-XXXXXX";
    root = mkdtemp(name.data());
    config = root + "/config";
    stdfs::create_directory(config);
    file = config + "/settings.toml";
    notes_path = root + "/notes.json";
  }
  Computer(const Computer&) = delete;
  Computer& operator=(const Computer&) = delete;
  ~Computer() {
    std::error_code ignored;
    stdfs::permissions(config, stdfs::perms::owner_all, ignored);
    stdfs::remove_all(root, ignored);
  }

  fs::Folder Root() const {
    fs::OpenResult opened;
    return fs::Folder::Open(root, &opened);
  }
  fs::Folder Open() const {
    fs::OpenResult opened;
    return fs::Folder::Open(config, &opened);
  }
  EntryNotes Notes() const {
    EntryNotes notes;
    Check(ReadEntryNotesFile(Root(), "notes.json", &notes) == EntryNotesRead::kOk, "the notes are read back");
    return notes;
  }
  bool Save(EntryNotes* notes) {
    if (at_save) at_save("before");
    if (saves++ == fail_save) return false;
    const bool saved = SaveEntryNotesFile(Root(), "notes.json", notes);
    if (at_save) at_save("after");
    unsaved |= !saved;
    return saved;
  }
  // As the browser does it: a rename into a folder of the copies, one for what was replaced and one for saves.
  bool SetAside(const std::string& name, EntryAside what) {
    if (fail_aside) return false;
    const std::string folder = root + (what == EntryAside::kSave ? "/saves" : "/replaced");
    std::error_code failed;
    stdfs::create_directory(folder, failed);
    while (There(folder + "/" + std::to_string(moved))) ++moved;
    stdfs::rename(config + "/" + name, folder + "/" + std::to_string(moved), failed);
    return !failed;
  }
  SetEntryAside Aside() {
    return [this](const std::string& name, EntryAside what) { return SetAside(name, what); };
  }
  SaveEntryNotes Saver() {
    return [this](EntryNotes* next) { return Save(next); };
  }
  std::vector<std::string> Moved(const std::string& folder) const {
    std::vector<std::string> texts;
    std::error_code none;
    for (const auto& entry : stdfs::directory_iterator(root + "/" + folder, none)) texts.push_back(stdfs::is_symlink(entry.path()) ? "a link" : Get(entry.path().string()));
    std::sort(texts.begin(), texts.end());
    return texts;
  }
  bool Settle(EntryNotes* notes) { return SettleEntryFile(Open(), config, Provider().table(), *adapter, Aside(), Saver(), notes); }
  bool Copy() {
    ++copies;
    Put(root + "/copy", Get(file));
    return true;
  }
  // A base that is in step with the file as it is now.
  void Agree() {
    EntryNotes notes = Notes();
    for (const auto& [key, entry] : ReadEntryFile(Open(), *adapter).listing.here) notes.entries[key] = EntryNote{Hash(entry.value)};
    Put(notes_path, WriteEntryNotes(notes));
  }

  struct Pass {
    bool settled = false;
    EntryFile seen;
    std::map<std::string, EntryStep> steps;
    std::optional<EntryWriteResult> write;
  };
  Pass Run() {
    Pass pass;
    const fs::Folder folder = Open();
    EntryNotes notes;
    if (ReadEntryNotesFile(Root(), "notes.json", &notes) != EntryNotesRead::kOk) return pass;
    pass.settled = Settle(&notes);
    if (!pass.settled) return pass;
    pass.seen = ReadEntryFile(folder, *adapter);
    EntryPlanInput input;
    input.usable = pass.seen.Usable();
    input.here = pass.seen.listing.here;
    input.records = records;
    RefuseUnusableRecords(*adapter, &input.records);
    input.notes = notes.entries;
    const std::vector<EntryStep> steps = PlanEntries(Provider().table(), input);
    for (const EntryStep& step : steps) pass.steps[step.key] = step;
    EntryNotes planned = notes;
    NoteEntryPlan(steps, &planned);
    if (!(planned == notes)) {
      if (!Save(&planned)) return pass;
      notes = planned;
    }
    if (after_look) after_look();
    pass.write = WriteEntryFile(folder, config, Provider().table(), *adapter, pass.seen, steps, [this] { return Copy(); }, Aside(), Saver(), &notes);
    Check(unsaved || notes == Notes(), "the notes in memory are those on the disk");
    return pass;
  }
  std::vector<std::string> Names() const {
    int error = 0;
    return Open().Names(&error);
  }
  // Only the config file, or nothing: no file beside it is left.
  bool Clean() const { return Names() == std::vector<std::string>{"settings.toml"} || Names().empty(); }
};

// A computer in step with the old text, and a vault that has another tab size.
void StartWith(Computer* computer, const std::string& text) {
  Put(computer->file, text);
  computer->Agree();
  for (const auto& [key, entry] : ReadEntryFile(computer->Open(), *computer->adapter).listing.here) {
    if (!entry.value.empty()) computer->records[key] = RecordOf(key, entry.value);
  }
}
void ReadyToTake(Computer* computer) {
  StartWith(computer, kOld);
  computer->records[kSize] = RecordOf(kSize, "\"large\"");
}

// ============================================================================
// 1. The adapter
// ============================================================================

// The list of docs 5.1, written out a second time.
const std::vector<std::string>& NineSettings() {
  static const std::vector<std::string>* const all =
      new std::vector<std::string>{"appearance.page_frame", "appearance.favorite_columns", "appearance.dim_unloaded", "appearance.tab_size", "appearance.tab_spacing",
                                   "sidebar.side",          "sidebar.edge_reveal",         "peek.size",               "peek.dim"};
  return *all;
}
// Two good values of a setting, from the map itself.
std::pair<std::string, std::string> TwoValues(const crescent::config::SettingSpec& spec) {
  using Kind = crescent::config::SettingKind;
  if (spec.kind == Kind::kBool) return {"true", "false"};
  if (spec.kind == Kind::kInteger) return {std::to_string(spec.numbers.front()), std::to_string(spec.numbers.back())};
  return {"\"" + std::string(spec.words.front()) + "\"", "\"" + std::string(spec.words.back()) + "\""};
}

void TestAdapter() {
  const std::unique_ptr<EntryAdapter> adapter = MakeSettingsAdapter();
  Check(adapter->FileName() == "settings.toml", "its file");
  Check(SyncedSettings() == NineSettings(), "nine settings, and which");

  for (const std::string& id : NineSettings()) {
    const size_t dot = id.find('.');
    const std::string section = id.substr(0, dot), name = id.substr(dot + 1);
    const EntryKey key{EntryKind::kSetting, id};
    const crescent::config::SettingSpec* spec = crescent::config::FindSetting(section, name);
    Check(spec && adapter->Owns(key), id + ": one of them");
    if (!spec) continue;
    const auto [first, second] = TwoValues(*spec);
    Check(first != second && adapter->Takes(key, first) && adapter->Takes(key, second), id + ": its values are taken");
    Check(!adapter->Takes(key, "\"no such\"") && !adapter->Takes(key, "null") && !adapter->Takes(key, "{}") && !adapter->Takes(key, "x"), id + ": others are not");
    // The bytes around the value stay, whatever they are.
    for (const std::string& eol : {std::string("\n"), std::string("\r\n")}) {
      const std::string start = "\xEF\xBB\xBF# top" + eol + eol + "[ " + section + " ]  # head" + eol + "\t" + name + "   =\t";
      const std::string rest = "   # why" + eol + "# other = 1" + eol + "[scripts]" + eol + "control=false";
      const std::string text = start + first + rest;
      Check(adapter->Edit(text, key, second) == start + second + rest, id + ": only the value changes");
      const std::optional<std::string> without = adapter->Edit(text, key, std::nullopt);
      Check(without == "\xEF\xBB\xBF# top" + eol + eol + "[ " + section + " ]  # head" + eol + "\t# why" + eol + "# other = 1" + eol + "[scripts]" + eol + "control=false",
            id + ": taken out, and its comment stays");
      const std::optional<EntryListing> listing = adapter->List(text);
      Check(listing && listing->here.size() == 1 && listing->here.begin()->first == "cfg.set." + id && listing->here.begin()->second.value == first && listing->here.begin()->second.problem.empty(),
            id + ": listed as it is written");
    }
  }
  // Every other setting of the map stays on its computer, whatever it holds.
  for (const crescent::config::SettingSpec& spec : crescent::config::AllSettings()) {
    const std::string id = crescent::config::SettingPath(spec);
    if (std::find(NineSettings().begin(), NineSettings().end(), id) != NineSettings().end()) continue;
    const EntryKey key{EntryKind::kSetting, id};
    const std::string text = "[" + std::string(spec.section) + "]\n" + spec.key + " = \"x\"\n";
    Check(!adapter->Owns(key) && !adapter->Takes(key, "true") && !adapter->Edit(text, key, "true") && adapter->List(text)->here.empty(), id + ": not one of them");
  }
  Check(!adapter->Owns({EntryKind::kRule, "figma"}) && !adapter->Owns({EntryKind::kSetting, "peek"}), "other kinds and names");

  // What is there and is wrong is there.
  auto entry = [&](const std::string& text, const std::string& key) {
    const std::optional<EntryListing> listing = adapter->List(text);
    const auto found = listing ? listing->here.find(key) : std::map<std::string, EntryHere>::const_iterator();
    return !listing ? "does not parse" : found == listing->here.end() ? "gone" : found->second.value + "|" + found->second.problem;
  };
  Check(entry("[appearance]\ntab_size = \"huge\"\n", kSize) == "\"huge\"|HAS_MISTAKE", "a word that is not one of them");
  Check(entry("[appearance]\ntab_size = 1.5\n", kSize) == "|HAS_MISTAKE", "a value no record can hold");
  Check(entry("[appearance.tab_size]\nx = 1\n", kSize) == "|HAS_MISTAKE", "a table where a value should be");
  Check(entry("appearance = 5\n", kSize) == "|HAS_MISTAKE", "a section that is not one hides its settings, and does not remove them");
  Check(entry("[[appearance]]\ntab_size = \"compact\"\n", kSize) == "|HAS_MISTAKE", "nor does a list of them");
  Check(entry("[appearance]\n", kSize) == "gone" && entry("", kSize) == "gone" && entry("[appearance\n", kSize) == "does not parse", "gone, and not to be read");
  Check(entry("appearance.tab_size = 'large'\n", kSize) == "\"large\"|", "written another way");
  std::string many;
  for (int i = 0; i < 25; ++i) many += "x" + std::to_string(i) + " = 1\n";
  Check(adapter->List(many)->warnings == 25, "every warning counts, also those that are not listed");

  // Forms the editor would write again whole.
  const EntryKey size{EntryKind::kSetting, "appearance.tab_size"};
  Check(!adapter->Edit("appearance = {tab_size=\"compact\",mode=\"dark\"}\n", size, "\"large\""), "in an inline table");
  Check(!adapter->Edit("appearance = {mode=\"dark\"}\n", size, "\"large\"") && !adapter->Edit("appearance = {tab_size=\"compact\"}\n", size, std::nullopt), "and a new one, and one taken out of it");
  Check(!adapter->Edit("[appearance.tab_size]\nx = 1\n", size, "\"large\""), "over a table");
  Check(adapter->Edit("appearance.tab_size = 'compact'\n", size, "\"large\"") == "appearance.tab_size = \"large\"\n", "a dotted key");
  Check(adapter->Edit("", size, "\"large\"") == "[appearance]\ntab_size = \"large\"\n", "into an emptied file");

  std::map<std::string, EntryRecord> records = {{kSize, RecordOf(kSize, "\"huge\"")}, {kSide, RecordOf(kSide, "\"left\"")}, {kDim, RecordOf(kDim, "")}, {"cfg.rule.a", RecordOf("cfg.rule.a", "{}")}};
  RefuseUnusableRecords(*adapter, &records);
  Check(records[kSize].kind == EntryRecord::Kind::kUnsupported && records[kSize].version.empty() && records[kSize].value.empty(), "a value of a later build is not used");
  Check(records[kSide].kind == EntryRecord::Kind::kLive && records[kDim].kind == EntryRecord::Kind::kDeleted, "a good one is, and a deletion");
  Check(records["cfg.rule.a"].kind == EntryRecord::Kind::kUnsupported, "nor what belongs to another file");
}

// ============================================================================
// 2. Reading
// ============================================================================

void TestReading() {
  auto state = [](const Computer& computer) { return ReadEntryFile(computer.Open(), *computer.adapter).state; };
  {
    Computer computer;
    Check(state(computer) == EntryFileState::kNotThere, "a file that is not there");
    Put(computer.file, "");
    Check(state(computer) == EntryFileState::kReady, "an emptied one is there");
    Put(computer.file, "[appearance\n");
    Check(state(computer) == EntryFileState::kDoesNotParse, "one that does not parse");
    Put(computer.file, "# " + std::string(1024 * 1024, 'x') + "\n");
    Check(state(computer) == EntryFileState::kTooLarge, "one that is too large");
    Put(computer.file, kOld);
    const fs::FaultHook broken = [&](const std::string& op, const std::string& path) { return op == "lstat" && path == computer.file ? EIO : 0; };
    {
      const fs::ScopedFaults faults(&broken);
      Check(state(computer) == EntryFileState::kUnreadable, "a failing disk says nothing about the file");
    }
    if (geteuid() != 0) {
      chmod(computer.file.c_str(), 0);
      Check(state(computer) == EntryFileState::kUnreadable, "nor does a file without the right to read it");
      chmod(computer.file.c_str(), 0600);
    }
    link(computer.file.c_str(), (computer.root + "/second").c_str());
    Check(state(computer) == EntryFileState::kNotPlain, "a file with a second name");
  }
  {
    Computer computer;
    Put(computer.root + "/elsewhere.toml", kOld);
    symlink("../elsewhere.toml", computer.file.c_str());
    Check(state(computer) == EntryFileState::kNotPlain, "a link");
    stdfs::remove(computer.root + "/elsewhere.toml");
    Check(state(computer) == EntryFileState::kNotPlain, "a link that leads nowhere is not a missing file");
  }
  // None of them is a removal, and nothing is written.
  for (const std::string& kind : {std::string("damaged"), std::string("link"), std::string("dangling"), std::string("disk")}) {
    Computer computer;
    ReadyToTake(&computer);
    const std::string notes = Get(computer.notes_path);
    if (kind == "damaged") Put(computer.file, "[appearance\n");
    if (kind == "link" || kind == "dangling") {
      stdfs::remove(computer.file);
      symlink(kind == "link" ? "../elsewhere.toml" : "../nowhere.toml", computer.file.c_str());
      if (kind == "link") Put(computer.root + "/elsewhere.toml", kOld);
    }
    const fs::FaultHook broken = [&](const std::string& op, const std::string& path) { return kind == "disk" && op == "lstat" && path == computer.file ? EIO : 0; };
    const fs::ScopedFaults faults(&broken);
    const std::string before = Get(computer.file);
    const Computer::Pass pass = computer.Run();
    Check(pass.settled && pass.steps.empty() && pass.write->outcome == EntryWrite::kNothing, kind + ": no plan");
    Check(Get(computer.file) == before && Get(computer.notes_path) == notes && computer.copies == 0, kind + ": nothing is written or forgotten");
  }
  // A missing file and an emptied one are asked about, entry by entry.
  for (const bool emptied : {false, true}) {
    Computer computer;
    ReadyToTake(&computer);
    if (emptied) {
      Put(computer.file, "");
    } else {
      stdfs::remove(computer.file);
    }
    const Computer::Pass pass = computer.Run();
    Check(pass.steps.size() == 2 && pass.steps.at(kSize).question == Question::kGone && pass.steps.at(kSide).question == Question::kGone, "both entries are asked about");
    Check(pass.write->outcome == EntryWrite::kNothing && There(computer.file) == emptied && Get(computer.file).empty(), "and the file stays as it is");
    // "Put them back."
    EntryNotes notes = computer.Notes();
    for (const auto& [key, step] : pass.steps) notes.entries[key].answer = EntryAnswer{step.here, step.record, step.record_seq, false};
    Put(computer.notes_path, WriteEntryNotes(notes));
    Check(computer.Run().write->outcome == EntryWrite::kWritten, "put back");
    const std::string text = Get(computer.file);
    Check(text.find("tab_size = \"large\"") != std::string::npos && text.find("side = \"left\"") != std::string::npos && (text.front() == '#') == !emptied, "both are there again");
    struct stat info;
    Check(stat(computer.file.c_str(), &info) == 0 && (emptied || (info.st_mode & 0777) == 0600), "a new file is the person's alone");
    Check(computer.Run().steps.at(kSize).synced && computer.Clean(), "and in step");
  }
}

// ============================================================================
// 3. Writing
// ============================================================================

void TestWriting() {
  {
    Computer computer;
    ReadyToTake(&computer);
    chmod(computer.file.c_str(), 0640);
    const Computer::Pass pass = computer.Run();
    struct stat info;
    Check(pass.write->outcome == EntryWrite::kWritten && pass.write->settled && pass.write->held.empty() && Get(computer.file) == kNew, "a changed value is written, and no other byte");
    Check(pass.write->text == kNew, "and the answer has the very text");
    Check(stat(computer.file.c_str(), &info) == 0 && (info.st_mode & 0777) == 0640 && Get(computer.root + "/copy") == kOld && computer.copies == 1, "its bits stay, and the old text is kept");
    Check(computer.Notes().entries.at(kSize) == EntryNote{Hash("\"large\"")} && computer.Notes().intents.empty() && computer.Clean(), "the base is the new version");
    const int saves = computer.saves;
    const Computer::Pass again = computer.Run();
    Check(again.write->outcome == EntryWrite::kNothing && again.steps.at(kSize).synced && computer.saves == saves && computer.copies == 1, "and then there is nothing to do or to save");
  }
  {  // A deletion, a new entry, and one that is not there yet.
    Computer computer;
    ReadyToTake(&computer);
    computer.records[kSize] = RecordOf(kSize, "");
    computer.records[kDim] = RecordOf(kDim, "\"strong\"");
    const Computer::Pass pass = computer.Run();
    Check(pass.write->outcome == EntryWrite::kWritten, "two changes in one write");
    Check(Get(computer.file) == "# mine\n[appearance]\n# small\nmode = \"dark\"\n\n[sidebar]\n  side = \"left\"\n\n[peek]\ndim = \"strong\"\n", "taken out, added, and the rest as it was: " + Get(computer.file));
    Check(computer.Notes().entries.at(kSize).base == kEntryDeleted, "the base is the deletion");
  }
  {  // BOM and CRLF, and no line end at the end.
    Computer computer;
    const std::string text = "\xEF\xBB\xBF[appearance]\r\ntab_size = \"compact\"\r\n# end";
    StartWith(&computer, text);
    computer.records[kSize] = RecordOf(kSize, "\"large\"");
    Check(computer.Run().write->outcome == EntryWrite::kWritten && Get(computer.file) == "\xEF\xBB\xBF[appearance]\r\ntab_size = \"large\"\r\n# end", "a BOM and CRLF stay");
  }
  // Refusals: every byte and every base stays, and nothing is left beside the file.
  auto refused = [](Computer& computer, EntryWrite outcome, const std::string& text, const std::string& name) {
    const Computer::Pass pass = computer.Run();
    Check(pass.write && pass.write->text.empty(), name + ": no text is said to be written");
    Check(pass.write && pass.write->outcome == outcome, name + ": the answer is " + std::to_string(pass.write ? static_cast<int>(pass.write->outcome) : -1));
    Check(Get(computer.file) == text, name + ": the file is as it was");
    Check(computer.Notes().intents.empty() && computer.Notes().entries.at(kSize).base == Hash("\"compact\"") && pass.write->settled, name + ": the base stays");
    for (const std::string& entry : computer.Names()) Check(entry.find(".crescent-tmp-") == std::string::npos, name + ": nothing is left");
    return pass;
  };
  {
    Computer computer;
    ReadyToTake(&computer);
    const std::string edited = std::string(kOld) + "# more\n";
    computer.after_look = [&] { Put(computer.file, edited); };
    refused(computer, EntryWrite::kChanged, edited, "a save between the look and the write");
    computer.after_look = nullptr;
    Check(computer.Run().write->outcome == EntryWrite::kWritten && Get(computer.file) == std::string(kNew) + "# more\n", "the next pass has both");
  }
  {
    Computer computer;
    ReadyToTake(&computer);
    const std::string edited = std::string(kOld) + "# at the last moment\n";
    const fs::FaultHook hook = [&](const std::string& op, const std::string&) {
      if (op == "exchange" && Get(computer.file) == kOld) Put(computer.file, edited);
      return 0;
    };
    const Faults faults(&hook);
    refused(computer, EntryWrite::kChanged, edited, "a save after the last look");
  }
  {
    Computer computer;
    ReadyToTake(&computer);
    stdfs::remove(computer.file);
    computer.after_look = [&] { Put(computer.file, "mine = 1\n"); };
    computer.records.clear();
    computer.records[kDim] = RecordOf(kDim, "\"strong\"");
    refused(computer, EntryWrite::kChanged, "mine = 1\n", "a file that appeared");
  }
  for (const bool late : {false, true}) {
    Computer computer;
    ReadyToTake(&computer);
    Put(computer.root + "/elsewhere.toml", kOld);
    bool once = false;
    auto swap = [&] {
      if (std::exchange(once, true)) return;
      stdfs::remove(computer.file);
      symlink("../elsewhere.toml", computer.file.c_str());
    };
    if (!late) computer.after_look = swap;
    const fs::FaultHook hook = [&](const std::string& op, const std::string&) {
      if (late && op == "exchange") swap();
      return 0;
    };
    const Faults faults(&hook);
    refused(computer, late ? EntryWrite::kChanged : EntryWrite::kNotPlain, kOld, late ? "a link at the last moment" : "a link");
    Check(stdfs::is_symlink(computer.file) && Get(computer.root + "/elsewhere.toml") == kOld, "what the link leads to is not touched, and it is still a link");
  }
  if (geteuid() != 0) {
    Computer computer;
    ReadyToTake(&computer);
    chmod(computer.file.c_str(), 0400);
    refused(computer, EntryWrite::kReadOnly, kOld, "a read-only file");
    Check(computer.copies == 0, "not even a copy");
    chmod(computer.file.c_str(), 0600);
    chmod(computer.config.c_str(), 0500);
    refused(computer, EntryWrite::kFailed, kOld, "a read-only folder");
  }
  {
    Computer computer;
    ReadyToTake(&computer);
    const fs::FaultHook hook = [](const std::string& op, const std::string&) { return op == "exchange" ? ENOTSUP : 0; };
    const Faults faults(&hook);
    refused(computer, EntryWrite::kNoExchange, kOld, "a volume that cannot swap two files");
  }
  {
    Computer computer;
    ReadyToTake(&computer);
    const fs::Folder folder = computer.Open();
    const EntryFile seen = ReadEntryFile(folder, *computer.adapter);
    EntryStep step;
    step.key = kSize;
    step.action = Action::kTake;
    step.value = "\"large\"";
    EntryNotes notes = computer.Notes();
    const SaveEntryNotes save = computer.Saver();
    const SetEntryAside aside = computer.Aside();
    const EntryWriteResult kept = WriteEntryFile(folder, computer.config, Provider().table(), *computer.adapter, seen, {step}, [] { return false; }, aside, save, &notes);
    Check(kept.outcome == EntryWrite::kNoCopy && Get(computer.file) == kOld && computer.saves == 0, "no copy, no write");
    computer.fail_save = 0;
    const EntryWriteResult noted = WriteEntryFile(folder, computer.config, Provider().table(), *computer.adapter, seen, {step}, [] { return true; }, aside, save, &notes);
    Check(noted.outcome == EntryWrite::kNotNoted && !noted.settled && Get(computer.file) == kOld && notes.intents.empty() && computer.Clean(), "no intent, no write");
    // The last save fails: the write is made, and the next pass finds that out.
    computer.fail_save = 2;
    const EntryWriteResult half = WriteEntryFile(folder, computer.config, Provider().table(), *computer.adapter, seen, {step}, [] { return true; }, aside, save, &notes);
    Check(half.outcome == EntryWrite::kWritten && !half.settled && notes.intents.size() == 1 && notes == computer.Notes(), "written, and not settled");
    Check(WriteEntryFile(folder, computer.config, Provider().table(), *computer.adapter, seen, {step}, [] { return true; }, aside, save, &notes).outcome == EntryWrite::kUnsettled, "no second write over that");
    Check(computer.Run().steps.at(kSize).synced && computer.Notes().intents.empty(), "the next pass settles it");
  }
  {  // An entry that cannot be changed in place is held, and the others are written.
    Computer computer;
    const std::string text = "sidebar = {side=\"left\"}\n[appearance]\ntab_size = \"compact\"\n";
    StartWith(&computer, text);
    computer.records[kSize] = RecordOf(kSize, "\"large\"");
    computer.records[kSide] = RecordOf(kSide, "\"right\"");
    const Computer::Pass pass = computer.Run();
    Check(pass.write->outcome == EntryWrite::kWritten && pass.write->held == std::map<std::string, std::string>{{kSide, kEntryNotEditable}}, "one is held");
    Check(Get(computer.file) == "sidebar = {side=\"left\"}\n[appearance]\ntab_size = \"large\"\n" && computer.Notes().entries.at(kSide).base == Hash("\"left\""), "and keeps its bytes and its base");
    Check(computer.Run().write->outcome == EntryWrite::kNothing && computer.copies == 1, "held again, without a write or a copy");
  }
  {  // The person's own mistakes elsewhere in the file do not stop a write, and stay.
    Computer computer;
    const std::string text = "nonsense = 1\n[appearance]\ntab_size = \"compact\"\ntab_spacing = \"wide?\"\n";
    StartWith(&computer, text);
    computer.records[kSize] = RecordOf(kSize, "\"large\"");
    Check(computer.Run().write->outcome == EntryWrite::kWritten && Get(computer.file) == "nonsense = 1\n[appearance]\ntab_size = \"large\"\ntab_spacing = \"wide?\"\n", "a file with mistakes");
  }
  {  // A value the reader refuses is not written, also when the number of warnings stays the same.
    Computer computer;
    const std::string text = "[appearance]\ntab_spacing = \"wide?\"\n";
    StartWith(&computer, text);
    const fs::Folder folder = computer.Open();
    EntryStep spacing, size;
    spacing.key = "cfg.set.appearance.tab_spacing";
    size.key = kSize;
    spacing.action = size.action = Action::kTake;
    spacing.value = TwoValues(*crescent::config::FindSetting("appearance", "tab_spacing")).first;
    size.value = "\"huge\"";
    EntryNotes notes = computer.Notes();
    Check(computer.adapter->Takes(*ParseEntryKey(spacing.key), spacing.value), "one good value");
    const EntryWriteResult result = WriteEntryFile(folder, computer.config, Provider().table(), *computer.adapter, ReadEntryFile(folder, *computer.adapter), {size, spacing}, [] { return true; },
                                                   computer.Aside(), computer.Saver(), &notes);
    Check(result.held == std::map<std::string, std::string>{{size.key, kEntryNotEditable}} && Get(computer.file).find("huge") == std::string::npos, "a value that is a mistake is never written");
    Check(result.outcome == EntryWrite::kWritten && ReadEntryFile(folder, *computer.adapter).listing.here[spacing.key].value == spacing.value, "and does not hold the good one");
  }
  {  // The folder is on the disk before the notes say that the write is done.
    Computer computer;
    ReadyToTake(&computer);
    std::string order;
    const fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
      if (op == "exchange") order += "exchange ";
      if (op == "fsync" && path == computer.config) order += "flush ";
      return 0;
    };
    computer.at_save = [&](const std::string& when) { order += when == "before" ? "save " : ""; };
    const Faults faults(&hook);
    computer.Run();
    Check(order == "flush save exchange flush save ", "the order: " + order);
  }
  {  // A write that was not made is off the disk before the notes forget it, too; and when that is not known they do not.
    for (const bool fails : {false, true}) {
      Computer computer;
      ReadyToTake(&computer);
      std::string order;
      int flushes = 0;
      const fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
        if (op == "exchange") return EACCES;
        if (op != "fsync" || path != computer.config) return 0;
        order += "flush ";
        return ++flushes > 1 && fails ? EIO : 0;
      };
      computer.at_save = [&](const std::string& when) { order += when == "before" ? "save " : ""; };
      const Faults faults(&hook);
      const Computer::Pass pass = computer.Run();
      Check(pass.write->outcome == EntryWrite::kFailed && pass.write->settled == !fails && Get(computer.file) == kOld && computer.Notes().intents.size() == (fails ? 1u : 0u), "a write that was not made");
      Check(order == (fails ? "flush save flush " : "flush save flush save "), "its order: " + order);
      if (!fails) g_to_drive.clear();
      computer.Run();
#if defined(__APPLE__)
      const auto temp = std::count_if(g_to_drive.begin(), g_to_drive.end(), [](const std::string& path) { return path.find(".crescent-tmp-") != std::string::npos; });
      const auto notes = std::count(g_to_drive.begin(), g_to_drive.end(), computer.notes_path + ".new");
      const auto folders = std::count(g_to_drive.begin(), g_to_drive.end(), computer.config) + std::count(g_to_drive.begin(), g_to_drive.end(), computer.root);
      Check(fails || (temp == 1 && notes == 2 && folders == 4), "what the order depends on is flushed past the drive's own cache");
#endif
    }
  }
  {  // A volume that cannot flush a folder: nothing is written there, and an intent that is found there does not stay for ever.
    Computer computer;
    ReadyToTake(&computer);
    const fs::FaultHook hook = [&](const std::string& op, const std::string& path) { return op == "fsync" && path == computer.config ? ENOTSUP : 0; };
    const Faults faults(&hook);
    const Computer::Pass pass = refused(computer, EntryWrite::kNoFlush, kOld, "a volume that cannot flush a folder");
    Check(computer.copies == 0 && computer.Clean(), "not even a copy, or a file beside");
    EntryNotes notes = computer.Notes();
    notes.intents["settings.toml"] = EntryIntent{Hash(kOld), Hash(kNew), ".crescent-tmp-0123456789abcdef", {{kSize, Hash("\"large\"")}}, "", "", computer.config, EntryFolderId(computer.Open())};
    Put(computer.file, kNew);
    Check(computer.Settle(&notes) && notes.intents.empty() && notes.entries.at(kSize).base == kEntryUnsure && notes.entries.at(kSide).base == kEntryUnsure, "it is settled, and everything is asked");
  }
  {  // Another folder at the same path, with the very same text: the plan is not for that one.
    Computer computer;
    ReadyToTake(&computer);
    computer.after_look = [&] {
      stdfs::rename(computer.config, computer.root + "/before");
      stdfs::create_directory(computer.config);
      Put(computer.file, kOld);
    };
    EntryNotes notes = computer.Notes();
    const EntryFile seen = ReadEntryFile(computer.Open(), *computer.adapter);
    EntryStep step;
    step.key = kSize;
    step.action = Action::kTake;
    step.value = "\"large\"";
    computer.after_look();
    const EntryWriteResult result = WriteEntryFile(computer.Open(), computer.config, Provider().table(), *computer.adapter, seen, {step}, [] { return true; }, computer.Aside(), computer.Saver(), &notes);
    Check(result.outcome == EntryWrite::kChanged && result.settled && Get(computer.file) == kOld && computer.saves == 0, "another folder at the same path");
  }
  // The new text is read back before it is written: an adapter that makes something else of the file is stopped.
  class Wrong : public EntryAdapter {
   public:
    explicit Wrong(std::string damage) : damage_(std::move(damage)) {}
    std::string FileName() const override { return real_->FileName(); }
    bool Owns(const EntryKey& key) const override { return real_->Owns(key); }
    std::optional<EntryListing> List(const std::string& text) const override { return real_->List(text); }
    bool Takes(const EntryKey& key, const std::string& value) const override { return real_->Takes(key, value); }
    std::optional<std::string> Edit(const std::string& text, const EntryKey& key, const std::optional<std::string>& value) const override {
      if (damage_ == "other value") return real_->Edit(text, key, "\"default\"");
      std::optional<std::string> edited = real_->Edit(text, key, value);
      if (damage_ == "neighbour") return real_->Edit(*edited, {EntryKind::kSetting, "sidebar.side"}, "\"right\"");
      if (damage_ == "neighbour gone") return real_->Edit(*edited, {EntryKind::kSetting, "sidebar.side"}, std::nullopt);
      if (damage_ == "warning") return "nonsense = 1\n" + *edited;
      if (damage_ == "broken") return *edited + "[";
      if (damage_ == "too large") return *edited + "# " + std::string(1024 * 1024, 'x') + "\n";
      return text;
    }

   private:
    std::string damage_;
    std::unique_ptr<EntryAdapter> real_ = MakeSettingsAdapter();
  };
  for (const char* damage : {"other value", "neighbour", "neighbour gone", "warning", "broken", "too large", "nothing"}) {
    Computer computer;
    ReadyToTake(&computer);
    computer.adapter = std::make_unique<Wrong>(damage);
    const Computer::Pass pass = refused(computer, EntryWrite::kNothing, kOld, std::string("a wrong edit, ") + damage);
    Check(pass.write->held.count(kSize) == 1 && computer.copies == 0, std::string(damage) + ": held");
  }
}

// ============================================================================
// 4. Stops and failures
// ============================================================================

int g_asked = 0;

struct Case {
  std::string name;
  std::string before, after;  // the file; `after` is what it holds in the end
  bool absent = false;        // there is no file before
  std::string save;           // a save of the person's at the last moment, before the exchange: it is never lost
  std::map<std::string, std::string> vault;
};

void Begin(const Case& scene, Computer* computer) {
  if (!scene.absent) StartWith(computer, scene.before);
  for (const auto& [key, value] : scene.vault) computer->records[key] = RecordOf(key, value);
}

std::vector<Case> Cases() {
  const std::string header = [] {
    Computer computer;
    computer.records[kSize] = RecordOf(kSize, "\"large\"");
    computer.Run();
    return Get(computer.file);
  }();
  return {
      {"a change", kOld, kNew, false, "", {{kSize, "\"large\""}}},
      {"a removal", kOld, "# mine\n[appearance]\n# small\nmode = \"dark\"\n\n[sidebar]\n  side = \"left\"\n", false, "", {{kSize, ""}}},
      {"a new file", "", header, true, "", {{kSize, "\"large\""}}},
      {"a save at the last moment", kOld, std::string(kNew) + "# saved\n", false, std::string(kOld) + "# saved\n", {{kSize, "\"large\""}}},
  };
}

// The person's save, once, right before the two files are exchanged.
void SaveOnce(const Case& scene, const Computer& computer, const std::string& op) {
  if (op == "exchange" && !scene.save.empty() && Get(computer.file) == scene.before) Put(computer.file, scene.save);
}

// Runs one pass in a child process that stops for good before its call number `at` (a call to the file system, a save or a copy). False when the pass ended before that.
bool StopAt(const Case& scene, Computer* computer, int at) {
  std::fflush(nullptr);
  const pid_t child = fork();
  if (child == 0) {
    int calls = 0;
    auto count = [&] {
      if (calls++ == at) _exit(7);
    };
    computer->at_save = [&](const std::string&) { count(); };
    const fs::FaultHook hook = [&](const std::string& op, const std::string&) {
      SaveOnce(scene, *computer, op);
      count();
      return 0;
    };
    const Faults faults(&hook);
    computer->Run();
    _exit(0);
  }
  int status = 0;
  waitpid(child, &status, 0);
  Check(WIFEXITED(status) && (WEXITSTATUS(status) == 7 || WEXITSTATUS(status) == 0), scene.name + ": the child stopped where it should");
  return WIFEXITED(status) && WEXITSTATUS(status) == 7;
}

// After a stop or a failure: whatever happened, the file holds one whole text, and the next passes bring everything to its end.
void Finish(const Case& scene, Computer* computer, const std::string& name, bool stopped) {
  const std::string text = Get(computer->file);
  // With a save, the new text can be there without it: the save is then beside the file.
  Check(text == scene.before || text == scene.after || (!scene.save.empty() && (text == kNew || text == scene.save)), name + ": the file is one whole text");
  const bool noted = There(computer->notes_path) && !computer->Notes().intents.empty();
  const std::vector<std::string> left = computer->Names();
  // A stop before the exchange is one before the person's save too: then there is none to keep.
  const bool saved = std::any_of(left.begin(), left.end(), [&](const std::string& entry) { return !scene.save.empty() && Get(computer->config + "/" + entry) == scene.save; });
  const std::string in_the_end = scene.save.empty() || saved ? scene.after : std::string(kNew);
  const long beside = std::count_if(left.begin(), left.end(), [](const std::string& entry) { return entry.find(".crescent-tmp-") == 0; });

  Computer::Pass pass = computer->Run();
  Check(pass.settled, name + ": settled");
  // The write was given up and the file beside is gone, but the notes still have the intent: that looks like a finished write that the person undid. So it is asked, and nothing is lost.
  if (noted && text != scene.after && text != kNew && beside == 0) {
    ++g_asked;
    Check(pass.steps.at(kSize).question != Question::kNone && Get(computer->file) == text, name + ": asked");
    EntryNotes notes = computer->Notes();
    notes.entries[kSize].answer = EntryAnswer{pass.steps.at(kSize).here, pass.steps.at(kSize).record, 1, false};
    Put(computer->notes_path, WriteEntryNotes(notes));
  }
  for (int more = 0; more < 2; ++more) pass = computer->Run();
  Check(Get(computer->file) == in_the_end, name + ": the end: " + Get(computer->file));
  Check(computer->Notes().intents.empty(), name + ": no intent is left");
  for (const auto& [key, value] : scene.vault) {
    const EntryStep& step = pass.steps.at(key);
    Check(step.action == Action::kNone && step.question == Question::kNone && computer->Notes().entries.at(key).base == (value.empty() ? kEntryDeleted : Hash(value)), name + ": in step");
  }
  // The one file that may stay is one a stop left before the notes named it.
  Check(computer->Clean() || (stopped && !noted && beside == 1 && computer->Names().size() == 2), name + ": no file is left beside it");
  // The vault goes back to the old value: it is taken, and what was taken before is not sent as an edit.
  if (scene.absent) return;
  computer->records[kSize] = RecordOf(kSize, "\"compact\"");
  pass = computer->Run();
  Check(pass.steps.at(kSize).action == Action::kTake && Get(computer->file).find("tab_size = \"compact\"") != std::string::npos, name + ": the way back");
}

void TestStops() {
  int stops = 0, put_backs = 0, reverted = 0;
  for (const Case& scene : Cases()) {
    for (int at = 0; at < 200; ++at) {
      const std::string name = scene.name + ", stopped at " + std::to_string(at);
      Computer computer;
      Begin(scene, &computer);
      if (!StopAt(scene, &computer, at)) break;
      ++stops;
      const std::string text = Get(computer.file);
      if (!scene.save.empty() && text == kNew) {  // the save is beside the file: it comes back first
        ++put_backs;
        EntryNotes notes = computer.Notes();
        Check(computer.Settle(&notes) && Get(computer.file) == scene.save,
              name + ": the save is put back");
      }
      Finish(scene, &computer, name, true);

      // The same stop, and then the person puts the old text back by hand. What they did is asked about or sent, and never undone.
      if (scene.absent || !scene.save.empty()) continue;
      Computer second;
      Begin(scene, &second);
      StopAt(scene, &second, at);
      if (Get(second.file) != scene.after) continue;
      ++reverted;
      Put(second.file, scene.before);
      const Computer::Pass pass = second.Run();
      Check(pass.settled && pass.steps.at(kSize).action != Action::kTake && pass.steps.at(kSize).action != Action::kRemove && Get(second.file) == scene.before, name + ": an old text put back stays");
    }
  }
  Check(stops > 120 && put_backs > 3 && reverted > 5 && g_asked > 0 && g_asked < 12, "the stops met every case: " + std::to_string(stops) + ", " + std::to_string(put_backs) + ", " + std::to_string(reverted) + ", " + std::to_string(g_asked));
}

void TestFailures() {
  int failed = 0;
  for (const Case& scene : Cases()) {
    for (const int error : {EIO, ENOSPC}) {
      for (int at = 0; at < 200; ++at) {
        const std::string name = scene.name + ", call " + std::to_string(at) + " fails";
        Computer computer;
        Begin(scene, &computer);
        computer.unsaved = true;  // the look at the notes can be the call that fails
        int calls = 0;
        {
          const fs::FaultHook hook = [&](const std::string& op, const std::string&) {
            SaveOnce(scene, computer, op);
            return calls++ == at ? error : 0;
          };
          const Faults faults(&hook);
          computer.Run();
        }
        if (calls <= at) break;
        ++failed;
        // A save that was taken out and could not be put back is still in the folder, and is put back by the next pass.
        Finish(scene, &computer, name, false);
      }
    }
    for (int at = 0; at < 6; ++at) {
      Computer computer;
      Begin(scene, &computer);
      computer.fail_save = computer.saves + at;
      {
        const fs::FaultHook hook = [&](const std::string& op, const std::string&) {
          SaveOnce(scene, computer, op);
          return 0;
        };
        const Faults faults(&hook);
        computer.Run();
      }
      computer.fail_save = -1;
      Finish(scene, &computer, scene.name + ", save " + std::to_string(at) + " fails", false);
    }
  }
  Check(failed > 200, "every call failed once: " + std::to_string(failed));
}

// One save right before the exchange, and another right before it is taken back. Whatever stops or fails, each save that was made is in the folder or was set aside.
void TestTwoSaves() {
  const std::string first = std::string(kOld) + "# first\n", second = std::string(kOld) + "# second\n";
  int met = 0;
  for (const bool stop : {true, false}) {
    for (int at = -1; at < 200; ++at) {
      const std::string name = std::string("two saves, ") + (stop ? "stopped at " : "failed at ") + std::to_string(at);
      Computer computer;
      ReadyToTake(&computer);
      int calls = 0, exchanges = 0;
      auto call = [&](const std::string& op) {
        if (op == "exchange" && ++exchanges < 3) {
          Put(computer.file, exchanges == 1 ? first : second);
          Put(computer.root + (exchanges == 1 ? "/made1" : "/made2"), "");
        }
        if (calls++ != at) return 0;
        if (stop) _exit(7);
        return EIO;
      };
      const fs::FaultHook hook = [&](const std::string& op, const std::string&) { return call(op); };
      bool hit = false;
      std::optional<Computer::Pass> pass;
      if (stop) {
        std::fflush(nullptr);
        const pid_t child = fork();
        if (child == 0) {
          const Faults faults(&hook);
          computer.Run();
          _exit(0);
        }
        int status = 0;
        waitpid(child, &status, 0);
        hit = WIFEXITED(status) && WEXITSTATUS(status) == 7;
      } else {
        computer.unsaved = at >= 0;
        const Faults faults(&hook);
        pass = computer.Run();
        hit = calls > at;
      }
      if (at < 0 && pass) {
        Check(pass->write->outcome == EntryWrite::kChanged && pass->write->settled && !pass->write->detail.empty() && Get(computer.file) == second, "two saves: the later one has the name");
        Check(computer.Moved("saves") == std::vector<std::string>{first} && computer.Clean(), "and the first is set aside at once");
      }
      if (at >= 0 && !hit) break;
      // The next passes, with nothing in the way.
      for (int more = 0; more < 3; ++more) computer.Run();
      Check(computer.Notes().intents.empty(), name + ": settled");
      for (const auto& [mark, text] : {std::pair(std::string("/made1"), std::string("# first\n")), std::pair(std::string("/made2"), std::string("# second\n"))}) {
        if (!There(computer.root + mark)) continue;
        ++met;
        const std::vector<std::string> aside = computer.Moved("saves");
        bool kept = std::any_of(aside.begin(), aside.end(), [&text](const std::string& one) { return one.find(text) != std::string::npos; });
        for (const std::string& entry : computer.Names()) kept |= Get(computer.config + "/" + entry).find(text) != std::string::npos;
        // The second save goes over whatever has the name. When the first exchange failed that is the first save, and the person's own program replaced it.
        Check(kept || (mark == "/made1" && There(computer.root + "/made2") && exchanges < 3 && !stop), name + ": the save is still there, " + text);
      }
    }
  }
  Check(met > 40, "two saves met every case: " + std::to_string(met));
}

// Rights that go after the read, and a volume that can only link.
void TestLateChanges() {
  if (geteuid() != 0) {
    for (const bool late : {false, true}) {
      Computer computer;
      ReadyToTake(&computer);
      if (!late) computer.after_look = [&] { chmod(computer.file.c_str(), 0400); };
      const fs::FaultHook hook = [&](const std::string& op, const std::string&) {
        if (late && op == "exchange") chmod(computer.config.c_str(), 0700), chmod(computer.file.c_str(), 0400);
        return 0;
      };
      const Faults faults(&hook);
      const Computer::Pass pass = computer.Run();
      struct stat info;
      Check(pass.write->outcome == (late ? EntryWrite::kChanged : EntryWrite::kReadOnly) && pass.write->settled && Get(computer.file) == kOld && computer.Clean(),
            late ? "read-only at the last moment: put back" : "read-only since the look: not replaced");
      Check(stat(computer.file.c_str(), &info) == 0 && (late || (info.st_mode & 0777) == 0400), "and it still is");
      if (!late) Check(computer.Run().write->outcome == EntryWrite::kReadOnly, "the next pass says the same");
    }
  }
  {  // A new file gets its name in one step, or not at all: with a link in between, a stop could not tell a file the person removed from one that never was.
    Computer computer;
    computer.records[kSize] = RecordOf(kSize, "\"large\"");
    bool linked = false;
    const fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
      linked |= op == "link";
      return op == "rename" && path.find(".crescent-tmp-") != std::string::npos ? ENOTSUP : 0;
    };
    const Faults faults(&hook);
    const Computer::Pass pass = computer.Run();
    Check(pass.write->outcome == EntryWrite::kNoExchange && pass.write->settled && !linked && computer.Names().empty() && computer.Notes().intents.empty(), "a volume that has no such rename");
  }
}

// Which of two saves is the later is not known after a stop, and an editor writes into the file it opened.
void TestNothingIsRemoved() {
  const std::string first = "# mine\n[appearance]\ntab_size = \"compact\"  # small\nmode = \"dark\"\n\n[sidebar]\n  side = \"right\"\n", second = std::string(kOld) + "# second\n";
  {  // The stop comes right after the exchange was taken back.
    Computer computer;
    ReadyToTake(&computer);
    std::fflush(nullptr);
    const pid_t child = fork();
    if (child == 0) {
      int exchanges = 0;
      const fs::FaultHook hook = [&](const std::string& op, const std::string&) {
        if (exchanges == 2) _exit(7);
        if (op == "exchange") Put(computer.file, ++exchanges == 1 ? first : second);
        return 0;
      };
      const Faults faults(&hook);
      computer.Run();
      _exit(0);
    }
    int status = 0;
    waitpid(child, &status, 0);
    Check(WIFEXITED(status) && WEXITSTATUS(status) == 7 && Get(computer.file) == first && computer.Names().size() == 2, "stopped with the first save in place and the second beside it");
    // The second was the later: `side` is no edit of the person's. It is asked, although the write did not touch it.
    const Computer::Pass pass = computer.Run();
    Check(pass.settled && Get(computer.file) == first && computer.Moved("saves") == std::vector<std::string>{second} && computer.Clean(), "both are kept, and the person is told");
    Check(pass.steps.at(kSide).question == Question::kDiffers && pass.steps.at(kSide).action == Action::kNone && pass.steps.at(kSize).question == Question::kDiffers, "and every entry that differs is asked");
  }
  // A stop after the save was moved, and before the notes say that it is settled. Also where the text in place has what the write was to bring: that is no sign that it was made.
  for (const std::string& size : {std::string("compact"), std::string("large")}) {
    const std::string in_place = "# mine\n[appearance]\ntab_size = \"" + size + "\"\n\n[sidebar]\n  side = \"right\"\n";
    Computer computer;
    ReadyToTake(&computer);
    EntryNotes notes = computer.Notes();
    const std::string beside = ".crescent-tmp-0123456789abcdef";
    notes.intents["settings.toml"] = EntryIntent{Hash(kOld), Hash(kNew), beside, {{kSize, Hash("\"large\"")}}, "", "", computer.config, EntryFolderId(computer.Open())};
    Put(computer.notes_path, WriteEntryNotes(notes));
    Put(computer.file, in_place);
    Put(computer.config + "/" + beside, second);
    computer.fail_save = 1;
    Check(!computer.Settle(&notes) && computer.Clean(), "moved, and not settled");
    EntryNotes later = computer.Notes();
    Check(computer.Settle(&later) && later.entries.at(kSide).base == kEntryUnsure && later.entries.at(kSize).base == kEntryUnsure, size + ": it is still known that all is unsure");
    Check(computer.Run().steps.at(kSide).question == Question::kDiffers, size + ": and it is asked");
  }
  for (const bool put_back : {false, true}) {  // An editor that opened a file while it had the name writes into it afterwards.
    Computer computer;
    ReadyToTake(&computer);
    int editor = put_back ? -1 : open(computer.file.c_str(), O_WRONLY | O_APPEND);
    int exchanges = 0;
    const fs::FaultHook hook = [&](const std::string& op, const std::string&) {
      if (op != "exchange") return 0;
      ++exchanges;
      if (put_back && exchanges == 1) Put(computer.file, second);
      if (put_back && exchanges == 2) editor = open(computer.file.c_str(), O_WRONLY | O_APPEND);
      return 0;
    };
    const Faults faults(&hook);
    const Computer::Pass pass = computer.Run();
    Check(pass.write->outcome == (put_back ? EntryWrite::kChanged : EntryWrite::kWritten) && pass.write->settled && computer.Clean() && computer.Moved("saves").empty(), "a write");
    const std::string late = "# written late\n";
    Check(editor >= 0 && write(editor, late.data(), late.size()) == static_cast<ssize_t>(late.size()), "the editor writes");
    close(editor);
    Check(computer.Moved("replaced") == std::vector<std::string>{(put_back ? kNew : kOld) + late}, put_back ? "into the new file that was taken back: it is kept" : "into the old file: it is kept");
  }
  {  // It cannot be moved: it stays, and so does the intent.
    Computer computer;
    ReadyToTake(&computer);
    computer.fail_aside = true;
    const Computer::Pass pass = computer.Run();
    Check(pass.write->outcome == EntryWrite::kWritten && !pass.write->settled && Get(computer.file) == kNew && computer.Names().size() == 2 && computer.Notes().intents.size() == 1, "the old file stays beside");
    Check(!computer.Run().settled && computer.Names().size() == 2, "and nothing goes on");
    computer.fail_aside = false;
    Check(computer.Run().steps.at(kSize).synced && computer.Clean() && computer.Moved("replaced") == std::vector<std::string>{kOld}, "until it can be moved");
  }
}

void TestNotesFile() {
  const std::string name = "notes.json";
  EntryNotes old, next;
  old.entries[kSize].base = Hash("1");
  next.entries[kSize].base = Hash("2");
  auto read = [&](const Computer& computer, EntryNotes* notes) { return ReadEntryNotesFile(computer.Root(), name, notes); };
  EntryNotes back;
  {
    Computer computer;
    Check(read(computer, &back) == EntryNotesRead::kOk && back == EntryNotes(), "no file: empty notes");
    Put(computer.notes_path + ".new", "what a stop left");
    Check(SaveEntryNotesFile(computer.Root(), name, &old) && old.count == 1 && read(computer, &back) == EntryNotesRead::kOk && back == old && !There(computer.notes_path + ".new"), "saved, counted, and nothing beside it");
    struct stat info;
    Check(stat(computer.notes_path.c_str(), &info) == 0 && (info.st_mode & 0777) == 0600, "for the person alone");
    EntryNotes bad = old;
    bad.entries[kSize].base = "x";
    Check(!SaveEntryNotesFile(computer.Root(), name, &bad) && bad.count == 1 && read(computer, &back) == EntryNotesRead::kOk && back == old, "what cannot be written leaves the file");
    Check(!SaveEntryNotesFile(fs::Folder(), name, &old) && ReadEntryNotesFile(fs::Folder(), name, &back) == EntryNotesRead::kUnreadable, "no folder");
    Put(computer.notes_path, "");
    Check(read(computer, &back) == EntryNotesRead::kDamaged, "an empty file is damaged");
    Put(computer.notes_path, std::string(kMaxEntryNotesBytes + 1, ' '));
    Check(read(computer, &back) == EntryNotesRead::kDamaged, "a file that is too large is not read");
    stdfs::remove(computer.notes_path);
    symlink("elsewhere", computer.notes_path.c_str());
    Check(read(computer, &back) == EntryNotesRead::kUnreadable && back == EntryNotes(), "a link, also to nowhere, is not a missing file");
  }
  // Every call fails once: the file is whole, with the old notes or the new ones, and only a save that says so is one.
  int failures = 0, flushes = 0;
  for (int at = 0; at < 40; ++at) {
    Computer computer;
    SaveEntryNotesFile(computer.Root(), name, &old);
    next.count = old.count;
    const fs::Folder folder = computer.Root();
    int calls = 0;
    bool saved = false;
    std::string failed;
    {
      const fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
        if (calls++ != at) return 0;
        failed = op;
        flushes += op == "fsync" && path == computer.root;
        return EIO;
      };
      const Faults faults(&hook);
      saved = SaveEntryNotesFile(folder, name, &next);
    }
    Check(read(computer, &back) == EntryNotesRead::kOk && (saved ? back == next : back == old || back.entries == next.entries), "whole after a failed " + failed);
    if (failed.empty()) {
      Check(saved, "with no failure it is saved");
      break;
    }
    ++failures;
    Check(!saved, "a failed " + failed + " is not a save");
    Check(SaveEntryNotesFile(folder, name, &next) && read(computer, &back) == EntryNotesRead::kOk && back == next, "and the next save is one, after a failed " + failed);
  }
  Check(failures >= 6 && flushes == 1, "every call of a save failed once, the flush of the folder too: " + std::to_string(failures));
}

void TestSettling() {
  const std::string beside_name = ".crescent-tmp-0123456789abcdef";
  // A computer whose notes have an intent from `from` to `to`, with these two files on the disk.
  auto cut_short = [&](Computer* computer, const std::string& file, const std::optional<std::string>& beside, const std::string& temp) {
    StartWith(computer, kOld);
    computer->records[kSize] = RecordOf(kSize, "\"large\"");
    EntryNotes notes = computer->Notes();
    notes.intents["settings.toml"] = EntryIntent{Hash(kOld), Hash(kNew), temp, {{kSize, Hash("\"large\"")}}, "", "", computer->config, EntryFolderId(computer->Open())};
    Put(computer->notes_path, WriteEntryNotes(notes));
    Put(computer->file, file);
    if (beside) Put(computer->config + "/" + temp, *beside);
  };
  auto settle = [](Computer* computer) {
    EntryNotes notes = computer->Notes();
    return computer->Settle(&notes);
  };
  {
    Computer computer;
    cut_short(&computer, "[appearance]\ntab_size = \"large\"\n", "[peek]\ndim = \"strong\"\n", beside_name);
    Check(settle(&computer) && computer.Clean() && computer.Moved("saves") == std::vector<std::string>{"[peek]\ndim = \"strong\"\n"}, "what came there by an exchange is a person's, and is set aside");
    const EntryNotes notes = computer.Notes();
    Check(notes.entries.at(kSize).base == kEntryUnsure && notes.entries.at(kSide).base == kEntryUnsure && notes.entries.at(kDim).base == kEntryUnsure, "every entry of either text is unsure, and every one of before");
  }
  {  // The save is put back, and what is beside it then cannot be read. The new text does not get the name again.
    Computer computer;
    cut_short(&computer, kNew, "# a save\n", beside_name);
    {
      bool exchanged = false;
      const fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
        exchanged |= op == "exchange";
        return exchanged && op == "open" && path == computer.config + "/" + beside_name ? EIO : 0;
      };
      const Faults faults(&hook);
      Check(!settle(&computer) && exchanged && Get(computer.file) == "# a save\n" && computer.Notes().intents.size() == 1, "what is beside the save cannot be read: the save keeps the name");
    }
    Check(settle(&computer) && Get(computer.file) == "# a save\n" && computer.Clean() && computer.Notes().intents.empty(), "and the next look settles it");
  }
  {  // The new text has the name, and it is not the new file: the person saved it. That is the second of two saves, and what no notes knew is unsure too.
    Computer computer;
    cut_short(&computer, kNew, "# a save\n", beside_name);
    EntryNotes notes = computer.Notes();
    notes.intents.begin()->second.to_file = "1.1";
    notes.entries.erase(kSide);
    Check(computer.Settle(&notes) && Get(computer.file) == kNew && computer.Moved("saves") == std::vector<std::string>{"# a save\n"}, "the later save keeps the name");
    Check(notes.entries.at(kSize).base == kEntryUnsure && notes.entries[kSide].base == kEntryUnsure, "and every entry of it is unsure");
  }
  {
    Computer computer;
    cut_short(&computer, kOld, "a save\n", beside_name);
    computer.fail_aside = true;
    Check(!settle(&computer) && Get(computer.config + "/" + beside_name) == "a save\n" && computer.Notes().intents.size() == 1, "what cannot be set aside stays, and nothing is settled");
  }
  for (const std::string& temp : {std::string("settings.toml.bak"), std::string("../elsewhere"), std::string(".crescent-tmp-0123456789ABCDEF"), std::string("settings.toml")}) {
    Computer computer;
    StartWith(&computer, kNew);
    if (temp != "settings.toml") Put(computer.config + "/" + temp, kOld);
    EntryNotes notes;
    notes.intents["settings.toml"] = EntryIntent{Hash(kOld), Hash(kNew), temp, {{kSize, Hash("\"large\"")}}, "", "", computer.config, EntryFolderId(computer.Open())};
    Check(WriteEntryNotes(notes).empty(), temp + ": a name that Crescent never gives is not kept");
    Check(computer.Settle(&notes) && Get(computer.config + "/" + temp) == (temp == "settings.toml" ? kNew : kOld), temp + ": and not touched");
  }
  {
    Computer computer;
    cut_short(&computer, "[appearance\n", std::nullopt, beside_name);
    Check(!settle(&computer) && computer.Notes().intents.size() == 1, "a file that cannot be read says nothing yet");
    Put(computer.file, kOld);
    Check(settle(&computer) && computer.Notes().intents.empty() && computer.Notes().entries.at(kSize).base == kEntryUnsure, "and later it does");
  }
  {
    Computer computer;
    cut_short(&computer, "[appearance\n", kNew, beside_name);
    Check(settle(&computer) && computer.Notes().entries.at(kSize).base == Hash("\"compact\"") && computer.Clean(), "a write that was not made needs no look at the file");
  }
  for (const std::string& unreadable : {std::string("settings.toml"), beside_name}) {
    Computer computer;
    cut_short(&computer, kNew, "a save\n", beside_name);
    const std::string notes = Get(computer.notes_path);
    int moves = 0;
    const fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
      moves += op == "exchange" || op == "unlink" || op == "rename";
      return op.find("open") == 0 && path == computer.config + "/" + unreadable ? EIO : 0;
    };
    {
      const Faults faults(&hook);
      Check(!settle(&computer) && moves == 0, unreadable + ": a file that cannot be read now");
    }
    Check(Get(computer.file) == kNew && Get(computer.config + "/" + beside_name) == "a save\n" && Get(computer.notes_path) == notes, unreadable + ": nothing is moved or forgotten");
    Check(settle(&computer) && Get(computer.file) == "a save\n" && computer.Clean(), unreadable + ": and later the save is put back");
  }
  {  // The notes cannot be saved: the settling is done again.
    Computer computer;
    cut_short(&computer, kNew, kOld, beside_name);
    computer.fail_save = 0;
    std::string order;
    const fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
      if (op == "unlink" && path == computer.config + "/" + beside_name) order += "unlink ";
      if (op == "fsync" && path == computer.config) order += std::string(There(computer.config + "/" + beside_name) ? "" : "moved ") + "flush ";
      return 0;
    };
    computer.at_save = [&](const std::string& when) { order += when == "before" ? "save " : ""; };
    const Faults faults(&hook);
    EntryNotes notes = computer.Notes();
    const EntryNotes before = notes;
    Check(!computer.Settle(&notes) && notes == before, "not saved is not settled");
    Check(computer.Settle(&notes) && notes.entries.at(kSize).base == Hash("\"large\"") && computer.Clean(), "and the next try is");
    Check(order == "moved flush save moved flush save ", "the folder is on the disk first here too: " + order);
  }
  {  // A link that was put in the file's place at the last moment, taken out by the exchange, and then the stop.
    Computer computer;
    cut_short(&computer, kNew, std::nullopt, beside_name);
    Put(computer.root + "/elsewhere.toml", kOld);
    symlink("../elsewhere.toml", (computer.config + "/" + beside_name).c_str());
    Check(settle(&computer) && stdfs::is_symlink(computer.file) && Get(computer.root + "/elsewhere.toml") == kOld && computer.Clean(), "the link is put back");
  }
  {  // A save that was taken out, and one more while it is put back: neither is lost, and the newer one has the name.
    Computer computer;
    cut_short(&computer, kNew, "first = 1\n", beside_name);
    bool once = false;
    const fs::FaultHook hook = [&](const std::string& op, const std::string&) {
      if (op == "exchange" && !std::exchange(once, true)) Put(computer.file, "second = 1\n");
      return 0;
    };
    const Faults faults(&hook);
    Check(!settle(&computer) && Get(computer.file) == "second = 1\n" && computer.Moved("saves").empty() && Get(computer.config + "/" + beside_name) == "first = 1\n", "swapped back");
    Check(settle(&computer) && Get(computer.file) == "second = 1\n" && computer.Moved("saves") == std::vector<std::string>{"first = 1\n"} && computer.Clean(), "and the first is set aside");
  }
}

// A disk that is not there now, or another folder, says nothing of what became of a write.
void TestAnotherFolder() {
  const std::string save = "[sidebar]\nside = \"right\"\n", beside = ".crescent-tmp-0123456789abcdef";
  Computer computer;
  StartWith(&computer, kOld);
  EntryNotes notes = computer.Notes();
  notes.intents["settings.toml"] = EntryIntent{Hash(kOld), Hash(kNew), beside, {{kSize, Hash("\"large\"")}}, "", "", computer.config, EntryFolderId(computer.Open())};
  Put(computer.notes_path, WriteEntryNotes(notes));
  Put(computer.file, kNew);
  Put(computer.config + "/" + beside, save);

  stdfs::rename(computer.config, computer.root + "/away");
  const EntryNotes before = notes;
  Check(!computer.Settle(&notes) && notes == before && computer.Notes() == before, "the folder is not there: the intent stays");
  Check(!computer.Run().settled && computer.Notes() == before, "and nothing is planned");
  const std::string other = computer.root + "/other";
  stdfs::create_directory(other);
  Put(other + "/settings.toml", kOld);
  fs::OpenResult opened;
  Check(!SettleEntryFile(fs::Folder::Open(other, &opened), other, Provider().table(), *computer.adapter, computer.Aside(), computer.Saver(), &notes) && notes == before && computer.Notes() == before,
        "another folder: the intent stays");
  // Another folder that has the very path of the old one: its file is not the write's, and what lies beside it is not either.
  stdfs::create_directory(computer.config);
  Put(computer.file, kOld);
  Put(computer.config + "/" + beside, "of another\n");
  Check(!computer.Settle(&notes) && notes == before && computer.Notes() == before && Get(computer.file) == kOld && Get(computer.config + "/" + beside) == "of another\n",
        "another folder at the same path: the intent stays, and nothing there is touched");
  Check(!computer.Run().settled && computer.Notes() == before && Get(computer.file) == kOld, "and nothing is planned there");
  stdfs::remove_all(computer.config);
  stdfs::rename(computer.root + "/away", computer.config);
  Check(computer.Settle(&notes) && Get(computer.file) == save && computer.Clean() && computer.Notes().intents.empty(), "the folder is back: so is the save");
}

// What the intent says of its folder, and how it is known again.
void TestTheFolderOfAnIntent() {
  const std::string beside = ".crescent-tmp-0123456789abcdef";
  Computer computer;
  StartWith(&computer, kOld);
  Put(computer.config + "/" + beside, kNew);
  const fs::Folder folder = computer.Open();
  const std::string id = EntryFolderId(folder), inode = id.substr(id.find('.') + 1), restarted = std::to_string(folder.Id()->device + 1) + "." + inode;
  auto file_id = [&](const std::string& name) {
    fs::EntryStat info;
    Check(folder.StatOfEntry(name, &info) == fs::PathKind::kFile, name);
    return std::to_string(info.inode) + "." + std::to_string(info.modified_ns);
  };
  const EntryIntent intent{Hash(kOld), Hash(kNew), beside, {}, file_id("settings.toml"), file_id(beside), computer.config, id};
  auto with = [&](const std::string& folder_id) {
    EntryIntent changed = intent;
    changed.folder_id = folder_id;
    return changed;
  };
  Check(EntryIntentIsHere(folder, "settings.toml", intent), "the very folder");
  Check(!EntryIntentIsHere(folder, "settings.toml", with("")), "an intent that does not say it is of no folder");
  Check(!EntryIntentIsHere(folder, "settings.toml", with(std::to_string(folder.Id()->device) + ".1")), "another folder of the same disk");
  Check(EntryIntentIsHere(folder, "settings.toml", with(restarted)), "the disk has another number since the restart: the write's own files are there");
  Put(computer.config + "/x", kNew);
  stdfs::rename(computer.config + "/x", computer.config + "/" + beside);
  Check(EntryIntentIsHere(folder, "settings.toml", with(restarted)), "one of them does");
  Put(computer.config + "/x", kOld);
  stdfs::rename(computer.config + "/x", computer.file);
  Check(!EntryIntentIsHere(folder, "settings.toml", with(restarted)), "with neither it is not known to be this folder");
  Check(EntryIntentIsHere(folder, "settings.toml", intent), "and the very folder needs none of them");
  EntryIntent none = with(restarted);
  none.from_file.clear();
  none.to_file.clear();
  Check(!EntryIntentIsHere(folder, "settings.toml", none), "a write that knew neither file");
  Check(!EntryIntentIsHere(fs::Folder(), "settings.toml", intent), "no folder");

  // A write says it, and a write that was cut short is settled by it.
  Computer writes;
  ReadyToTake(&writes);
  std::string said;
  writes.at_save = [&](const std::string& when) {
    if (when == "after" && !writes.Notes().intents.empty()) said = writes.Notes().intents.begin()->second.folder_id;
  };
  Check(writes.Run().write->outcome == EntryWrite::kWritten && said == EntryFolderId(writes.Open()) && !said.empty(), "the write says its folder");
}

// The switch can go off, or the pass be given up, until the moment of the exchange.
void TestGivenUp() {
  for (const bool there : {true, false}) {
    Computer computer;
    ReadyToTake(&computer);
    if (!there) {
      stdfs::remove(computer.file);
      computer.Agree();
      EntryNotes empty = computer.Notes();
      empty.entries.clear();
      Put(computer.notes_path, WriteEntryNotes(empty));
    }
    const std::string name = there ? "a file that is there" : "a new file";
    const EntryFile seen = ReadEntryFile(computer.Open(), *computer.adapter);
    EntryPlanInput input;
    input.usable = true;
    input.here = seen.listing.here;
    input.records = computer.records;
    input.notes = computer.Notes().entries;
    const std::vector<EntryStep> steps = PlanEntries(Provider().table(), input);
    EntryNotes notes = computer.Notes();
    const EntryNotes before = notes;
    int asked = 0;
    bool noted_first = false;
    auto write = [&](bool wanted) {
      return WriteEntryFile(computer.Open(), computer.config, Provider().table(), *computer.adapter, seen, steps, [&] { return computer.Copy(); }, computer.Aside(), computer.Saver(), &notes, [&, wanted] {
        ++asked;
        noted_first = computer.Notes().intents.size() == 1;
        return wanted;
      });
    };
    const EntryWriteResult given_up = write(false);
    Check(given_up.outcome == EntryWrite::kChanged && given_up.settled && asked == 1 && noted_first, name + ": asked once, right before the exchange");
    Check((there ? Get(computer.file) == kOld : !There(computer.file)) && computer.Clean(), name + ": nothing is written, and nothing is left beside it");
    Check(notes.intents.empty() && notes.entries == before.entries && computer.Notes() == notes, name + ": the notes say that nothing was written");
    Check(write(true).outcome == EntryWrite::kWritten && asked == 2 && Get(computer.file).find("large") != std::string::npos, name + ": while it is wanted, it is written");
  }
}

// Settling exchanges the files too, and asks right before it.
void TestSettlingGivenUp() {
  const std::string beside = ".crescent-tmp-0123456789abcdef", save = "[sidebar]\nside = \"right\"\n";
  Computer computer;
  StartWith(&computer, kOld);
  EntryNotes notes = computer.Notes();
  notes.intents["settings.toml"] = EntryIntent{Hash(kOld), Hash(kNew), beside, {{kSize, Hash("\"large\"")}}, "", "", computer.config, EntryFolderId(computer.Open())};
  Put(computer.notes_path, WriteEntryNotes(notes));
  Put(computer.file, kNew);
  Put(computer.config + "/" + beside, save);
  const EntryNotes before = notes;
  int asked = 0, exchanged = 0;
  const fs::FaultHook hook = [&](const std::string& op, const std::string&) {
    exchanged += op == "exchange";
    return 0;
  };
  const Faults faults(&hook);
  auto settle = [&](bool wanted) {
    return SettleEntryFile(computer.Open(), computer.config, Provider().table(), *computer.adapter, computer.Aside(), computer.Saver(), &notes, [&, wanted] {
      ++asked;
      Check(exchanged == 0, "asked before the exchange");
      return wanted;
    });
  };
  Check(!settle(false) && asked == 1 && exchanged == 0, "given up right before the exchange");
  Check(Get(computer.file) == kNew && Get(computer.config + "/" + beside) == save && computer.Moved("saves").empty() && computer.Moved("replaced").empty(), "nothing is moved");
  Check(notes == before && computer.Notes() == before, "and the intent stays");
  Check(settle(true) && asked == 2 && exchanged == 1 && Get(computer.file) == save && computer.Clean() && computer.Notes().intents.empty(), "the next time the save is put back");
}

// But a write that has to put a save back itself does not ask: the save would stay out of its place until a next pass, and there may be none.
void TestASaveIsPutBackAllTheSame() {
  const std::string first = std::string(kOld) + "# first\n", second = std::string(kOld) + "# second\n";
  {  // The write is made, a save came right before it, the first try to put it back fails, and by then the pass is given up.
    Computer computer;
    ReadyToTake(&computer);
    const EntryFile seen = ReadEntryFile(computer.Open(), *computer.adapter);
    EntryPlanInput input;
    input.usable = true;
    input.here = seen.listing.here;
    input.records = computer.records;
    input.notes = computer.Notes().entries;
    EntryNotes notes = computer.Notes();
    int exchanges = 0;
    const fs::FaultHook hook = [&](const std::string& op, const std::string&) {
      if (op != "exchange") return 0;
      if (++exchanges == 1) Put(computer.file, first);
      return exchanges == 2 ? EIO : 0;
    };
    const Faults faults(&hook);
    const EntryWriteResult result = WriteEntryFile(computer.Open(), computer.config, Provider().table(), *computer.adapter, seen, PlanEntries(Provider().table(), input), [&] { return computer.Copy(); }, computer.Aside(),
                                                   computer.Saver(), &notes, [&] { return exchanges == 0; });
    Check(exchanges == 3 && Get(computer.file) == first && computer.Clean(), "the save is in its place, with the pass given up: " + Get(computer.file));
    Check(result.outcome == EntryWrite::kChanged || result.outcome == EntryWrite::kFailed, "and nothing says that it was written");
    Check(result.settled && notes.intents.empty() && computer.Notes() == notes, "nothing is left to do");
  }
  {  // Settling: a later save comes right before the exchange, which is then taken back.
    const std::string beside = ".crescent-tmp-0123456789abcdef";
    Computer computer;
    StartWith(&computer, kOld);
    EntryNotes notes = computer.Notes();
    notes.intents["settings.toml"] = EntryIntent{Hash(kOld), Hash(kNew), beside, {{kSize, Hash("\"large\"")}}, "", "", computer.config, EntryFolderId(computer.Open())};
    Put(computer.notes_path, WriteEntryNotes(notes));
    Put(computer.file, kNew);
    Put(computer.config + "/" + beside, first);
    int exchanges = 0;
    const fs::FaultHook hook = [&](const std::string& op, const std::string&) {
      if (op == "exchange" && ++exchanges == 1) Put(computer.file, second);
      return 0;
    };
    const Faults faults(&hook);
    Check(!SettleEntryFile(computer.Open(), computer.config, Provider().table(), *computer.adapter, computer.Aside(), computer.Saver(), &notes, [&] { return exchanges == 0; }), "two saves: the next look decides");
    Check(exchanges == 2 && Get(computer.file) == second && Get(computer.config + "/" + beside) == first, "and until then the later one has the name, with the pass given up");
  }
}

// The folder's marker is the last to change: after the file and a flush, before the notes, and when it cannot be renewed the intent stays for the next time.
void TestTheMarkerIsLast() {
  for (const bool settles : {false, true}) {
    const std::string name = settles ? "a write that was cut short" : "a write";
    Computer computer;
    ReadyToTake(&computer);
    const std::vector<EntryStep> steps = [&] {
      EntryPlanInput input;
      input.usable = true;
      input.here = ReadEntryFile(computer.Open(), *computer.adapter).listing.here;
      input.records = computer.records;
      input.notes = computer.Notes().entries;
      return PlanEntries(Provider().table(), input);
    }();
    const EntryFile seen = ReadEntryFile(computer.Open(), *computer.adapter);
    EntryNotes notes = computer.Notes();
    const RecordMarker marker{std::string(32, 'c'), 7};
    std::string order;
    bool can = false;
    const MarkEntryFolder mark = [&](EntryNotes* next) {
      order += "mark ";
      Check(Get(computer.file) == kNew && next->intents.empty() && next->entries.at(kSize).base == Hash("\"large\""), name + ": the file has its new text by then, and the notes are the next ones");
      if (can) next->marker = marker;
      return can;
    };
    if (settles) {
      notes.intents["settings.toml"] = EntryIntent{Hash(kOld), Hash(kNew), ".crescent-tmp-0123456789abcdef", {{kSize, Hash("\"large\"")}}, "", "", computer.config, EntryFolderId(computer.Open())};
      Put(computer.notes_path, WriteEntryNotes(notes));
      Put(computer.file, kNew);
    }
    computer.at_save = [&](const std::string& when) { order += when == "before" ? "save " : ""; };
    const fs::FaultHook hook = [&](const std::string& op, const std::string& path) {
      if (op == "exchange") order += "exchange ";
      if (op == "fsync" && path == computer.config) order += "flush ";
      return 0;
    };
    const Faults faults(&hook);
    auto settle = [&] { return SettleEntryFile(computer.Open(), computer.config, Provider().table(), *computer.adapter, computer.Aside(), computer.Saver(), &notes, nullptr, mark); };
    if (settles) {
      Check(!settle() && order == "flush mark ", name + ": without a marker it is not settled: " + order);
    } else {
      const EntryWriteResult written = WriteEntryFile(computer.Open(), computer.config, Provider().table(), *computer.adapter, seen, steps, [&] { return computer.Copy(); }, computer.Aside(), computer.Saver(), &notes,
                                                      nullptr, mark);
      Check(written.outcome == EntryWrite::kWritten && !written.settled && order.ends_with("exchange flush mark "), name + ": without a marker it is not settled: " + order);
    }
    Check(notes.intents.size() == 1 && notes.entries.at(kSize).base == Hash("\"compact\"") && notes == computer.Notes(), name + ": the notes still say that it is under way");
    order.clear();
    can = true;
    Check(settle() && order == "flush mark flush save ", name + ": and the next look finishes it: " + order);
    Check(notes.intents.empty() && notes.entries.at(kSize).base == Hash("\"large\"") && notes.marker == marker && notes == computer.Notes(), name + ": with the new marker in the notes");
  }
  {  // Nothing was written, so no base moves, and the marker stays.
    Computer computer;
    ReadyToTake(&computer);
    EntryNotes notes = computer.Notes();
    notes.intents["settings.toml"] = EntryIntent{Hash(kOld), Hash(kNew), ".crescent-tmp-0123456789abcdef", {{kSize, Hash("\"large\"")}}, "", "", computer.config, EntryFolderId(computer.Open())};
    Put(computer.config + "/.crescent-tmp-0123456789abcdef", kNew);
    int marks = 0;
    Check(SettleEntryFile(computer.Open(), computer.config, Provider().table(), *computer.adapter, computer.Aside(), computer.Saver(), &notes, nullptr, [&](EntryNotes*) { return ++marks == 0; }) && marks == 0,
          "a write that was not made leaves the marker");
  }
}

// A command is made from what the file says at that moment.
// What the commands are is compared by the files' bytes: the last look before a menu entry is sent.
void TestCommandFiles() {
  Computer computer;
  const std::string commands = computer.config + "/commands.jsonc", local = computer.config + "/local/commands.jsonc";
  const auto now = [&] { return EntryCommandFiles(Provider().table(), computer.config); };
  std::set<std::string> seen = {now()};
  const auto another = [&](const std::string& what) { Check(seen.insert(now()).second && now() == now(), what + " is told apart: " + now()); };
  Put(commands, R"({"commands": [{"id": "user.docs", "title": "Docs", "url": "https://docs.example/"}]})");
  another("a file that came");
  Put(commands, R"({"commands": [{"id": "user.docs", "title": "Docs", "run": ["/usr/bin/true"]}]})");
  another("a page that became a program");
  stdfs::create_directory(computer.config + "/local");
  Put(local, "{}");
  another("the local file");
  stdfs::rename(commands, computer.config + "/elsewhere");
  another("one that went");
  stdfs::create_symlink("elsewhere", commands);
  Check(!seen.insert(now()).second, "a link is what it leads to");
  Put(computer.config + "/elsewhere", "{}");
  another("another text behind the link");
  // A linked local/ with no commands in it, and then the folder it leads to is gone: nothing is known of the file then, which is not that it is absent.
  stdfs::remove_all(computer.config + "/local");
  another("no local/");
  const std::string none = now();
  stdfs::create_directory(computer.config + "/volume");
  stdfs::create_directory_symlink("volume", computer.config + "/local");
  Check(now() == none, "a linked local/ with no such file is a local/ without it");
  stdfs::remove_all(computer.config + "/volume");
  another("a linked local/ that leads nowhere");
}

void TestStillAsPlanned() {
  Computer computer;
  StartWith(&computer, kOld);
  auto now = [&] { return ReadEntryFile(computer.Open(), *computer.adapter); };
  EntryStep value, absent;
  value.key = absent.key = kSize;
  value.here = Hash("\"compact\"");
  auto as_planned = [&](const EntryStep& step) { return EntryStillAsPlanned(Provider().table(), now(), step); };
  Check(as_planned(value) && !as_planned(absent), "the value is there");
  Put(computer.file, "# more\n" + std::string(kOld) + "\n[peek]\ndim = false\n");
  Check(as_planned(value), "what else is in the file does not matter");
  Put(computer.file, kNew);
  Check(!as_planned(value) && !as_planned(absent), "another value");
  Put(computer.file, "[appearance]\ntab_size = 7\n");
  Check(!as_planned(value) && !as_planned(absent), "a value with a mistake is neither the old one nor absent");
  Put(computer.file, "[sidebar]\nside = \"right\"\n");
  Check(!as_planned(value) && as_planned(absent), "it was taken out");
  stdfs::remove(computer.file);
  Check(!as_planned(value) && as_planned(absent), "without a file it is absent");
  Put(computer.file, "[appearance\n");
  Check(!as_planned(value) && !as_planned(absent), "a file that cannot be read says nothing");
}

// Two saves, and the later one has the old text again, or the very text that was written. It is a save all the same: with the first one in place nobody knows which of the two is wanted.
void TestTheSameTextAgain() {
  const std::string first = "# mine\n[appearance]\ntab_size = \"compact\"  # small\nmode = \"dark\"\n\n[sidebar]\n  side = \"right\"\n";
  int beside = 0, in_place = 0;
  for (const std::string& second : {std::string(kOld), std::string(kNew)}) {
    for (const bool renamed : {false, true}) {
      for (int at = 0; at < 200; ++at) {
        const std::string name = std::string(second == kOld ? "the old" : "the new") + " text again, " + (renamed ? "renamed over" : "written into the file") + ", stopped at " + std::to_string(at);
        Computer computer;
        ReadyToTake(&computer);
        auto put = [&](const std::string& text) {
          if (!renamed) return Put(computer.file, text);
          Put(computer.config + "/editor", text);
          stdfs::rename(computer.config + "/editor", computer.file);
        };
        std::fflush(nullptr);
        const pid_t child = fork();
        if (child == 0) {
          int calls = 0, exchanges = 0;
          const fs::FaultHook hook = [&](const std::string& op, const std::string&) {
            if (calls++ == at) _exit(7);
            if (op == "exchange" && ++exchanges < 3) {
              put(exchanges == 1 ? first : second);
              Put(computer.root + (exchanges == 1 ? "/made1" : "/made2"), "");
            }
            return 0;
          };
          const Faults faults(&hook);
          computer.Run();
          _exit(0);
        }
        int status = 0;
        waitpid(child, &status, 0);
        if (WIFEXITED(status) && WEXITSTATUS(status) == 0) break;
        if (!There(computer.root + "/made1")) continue;
        EntryNotes notes = computer.Notes();
        Check(computer.Settle(&notes) && computer.Clean(), name + ": settled");
        const std::vector<std::string> saves = computer.Moved("saves");
        auto kept = [&](const std::string& text) { return Get(computer.file) == text || std::count(saves.begin(), saves.end(), text) == 1; };
        Check(kept(first), name + ": the first save is there");
        if (!There(computer.root + "/made2")) continue;
        Check(kept(second), name + ": the second is there");
        ++(Get(computer.file) == first ? beside : in_place);
        Check(notes.entries.at(kSide).base == kEntryUnsure || Get(computer.file) != first, name + ": the first is in place, and is not sent");
      }
    }
  }
  Check(beside > 7 && in_place > 7, "either save was in place after a stop: " + std::to_string(beside) + ", " + std::to_string(in_place));
}

}  // namespace

int main() {
  if (!fs::FaultsAvailable()) {
    std::printf("entry files: this build has no fault hook, so nothing was tested\n");
    return 0;
  }
  const Faults usual(nullptr);
  TestAdapter();
  TestReading();
  TestWriting();
  TestStops();
  TestFailures();
  TestTwoSaves();
  TestLateChanges();
  TestNothingIsRemoved();
  TestTheFolderOfAnIntent();
  TestGivenUp();
  TestSettlingGivenUp();
  TestASaveIsPutBackAllTheSame();
  TestTheMarkerIsLast();
  TestStillAsPlanned();
  TestCommandFiles();
  TestNotesFile();
  TestSettling();
  TestAnotherFolder();
  TestTheSameTextAgain();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
