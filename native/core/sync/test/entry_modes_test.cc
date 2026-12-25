// Copyright 2026 Crescent Authors. MIT License.
// Entry sync of modes/ (entry_modes.h; docs/plans/v0.2/entry-sync.md, row 7), with real files in a temporary folder:
//  1. what the adapter lists, what holds a mode back, and which records it takes;
//  2. random files, read and edited, against a second reader of this file's own: the parts that differ change, and no other line;
//  3. what is in the folder: names that are no modes, a name in capital letters, a link, a file that cannot be read, too many;
//  4. writing: a new file never over another, a file that goes, and a modes/ that comes, goes or is replaced between the look and the write;
//  5. a stop after every call to the file system and around every save, and every call failing once, of a file that comes, changes and goes.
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
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "native/core/config/modes_map.h"
#include "native/core/fs/fs.h"
#include "native/core/sync/entry_files.h"
#include "native/core/sync/entry_modes.h"
#include "native/core/sync/entry_sync.h"
#include "native/core/sync/providers/openssl_crypto.h"

using namespace crescent::sync;
using crescent::sync::providers::OpenSslCrypto;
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

using Action = EntryStep::Action;
using Question = EntryStep::Question;
using Strings = std::vector<std::string>;
using Texts = std::map<std::string, std::string>;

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
std::string Shown(const Texts& texts) {
  std::string all;
  for (const auto& [name, text] : texts) all += "[" + name + ": " + text + "]";
  return all;
}

const config::PatternNormalizer& Normal() {
  static const config::PatternNormalizer* const normalizer = new config::PatternNormalizer();
  return *normalizer;
}
std::unique_ptr<EntryAdapter> Mode(const std::string& id) { return MakeModeAdapter(id, Normal()); }

const char kFocus[] = "cfg.mode.focus";
const char kSecret[] = "ghp_0123456789abcdefghijklmnopqrstuvwxyz";

// ============================================================================
// 1. The adapter
// ============================================================================

std::string Problem(const std::string& text) {
  const std::optional<EntryListing> listing = Mode("focus")->List(text);
  if (!listing) return "does not parse";
  Check(listing->here.size() == 1 && listing->here.count(kFocus) == 1, "a file is one entry");
  return listing->here.at(kFocus).problem + (listing->here.at(kFocus).value.empty() ? " (no value)" : "");
}

void TestAdapter() {
  const auto all = MakeModesAdapter(Normal()), one = Mode("focus");
  Check(all->FileName() == "modes" && one->FileName() == "modes/focus.toml" && all->Owns({EntryKind::kMode, "x"}) && one->Owns({EntryKind::kMode, "focus"}) && !one->Owns({EntryKind::kMode, "x"}) && !all->Owns({EntryKind::kRule, "x"}) &&
            !all->Owns({EntryKind::kMode, "off"}) && !all->List("") && !all->Edit("", {EntryKind::kMode, "x"}, "{}"),
        "whose keys they are");
  const auto value = [&](const std::string& text) { return one->List(text)->here.at(kFocus).value; };
  Check(value("") == "{}" && value("# nothing yet\n") == "{}" && Problem("").empty(), "an empty file is a mode that sets nothing");
  Check(value("title = \"Focus\"\n[settings.sidebar]\nside = \"right\"\n[rule.x-quiet]\nsite = \"x.com\"\nkeep_loaded = false\n[rule.gh]\ndisabled = true\n[widget.timer]\nslot = \"sidebar.top\"\nsource = \"mod:alex.pomodoro/timer\"\n[widget.prs]\nhidden = true\n") ==
            R"({"rule":{"gh":{"disabled":true},"x-quiet":{"keep_loaded":false,"site":"x.com"}},"settings":{"sidebar":{"side":"right"}},"title":"Focus","widget":{"prs":{"hidden":true},"timer":{"slot":"sidebar.top","source":"mod:alex.pomodoro/timer"}}})",
        "the whole file is its value");
  Check(Problem("title = \"Focus\"\n[settings.sidebar]\nside = \"right\"\n[widget.prs]\nhidden = true\n").empty(), "in order");
  Check(Problem("[rule.a]\nsite = \"b.c\"\npeek = true\n[rule.b]\nsite = \"b.c\"\npeek = false\n[rule.c]\ntitle = \"T\"\nspace = \"Work\"\n").empty(), "that a rule never comes first is no mistake");
  for (const auto& [text, problem] : std::vector<std::pair<std::string, std::string>>{
           {"title = ", "does not parse"},
           {"title = 4\n", kEntryHasMistake},
           {"[settings.sidebar]\nside = \"up\"\n", kEntryHasMistake},
           {"[rule.a]\nsite = \"b.c\"\n", kEntryHasMistake},
           {"[rule.a]\ndisabled = true\nsite = \"b.c\"\n", kEntryHasMistake},
           {"x = 1.5\n", std::string(kEntryHasMistake) + " (no value)"},
           // What a mode of a later version may run, start or give away: the reader of now has something to say about each, and none is sent.
           {"on_enter = [\"scripts/x\"]\n", kEntryHasMistake},
           {"[hook.a]\nevent = \"mode-changed\"\nrun = [\"scripts/x\"]\n", kEntryHasMistake},
           {"[[command]]\nid = \"user.x\"\nrun = [\"/bin/x\"]\n", kEntryHasMistake},
           {"[keys]\nx = \"user.x\"\n", kEntryHasMistake},
           {"[menu.a]\ncommand = \"user.x\"\n", kEntryHasMistake},
           // What stays on a computer.
           {"[settings.search]\nsuggestions = false\n", kEntryStaysHere},
           {"[settings.scripts]\ncontrol = true\n", kEntryStaysHere},
           {"[settings.sync]\nthemes = true\n", kEntryStaysHere},
           {"[settings.appearance]\nmode = \"dark\"\n", kEntryStaysHere},
           {"[widget.a]\nslot = \"sidebar.top\"\nexec = [\"scripts/x\"]\n", kEntryStaysHere},
           {"[widget.a]\nhidden = true\nexec = [\"scripts/x\"]\n", kEntryStaysHere},
           {"[widget.a]\nslot = \"sidebar.top\"\nsource = \"mod:a.b/c\"\non_click = \"user.x\"\n", kEntryHasMistake},
           {"title = \"" + std::string(kSecret) + "\"\n", kEntryHoldsSecret},
           {"[rule.a]\nsite = \"b.c\"\npin_to = { space = \"" + std::string(kSecret) + "\" }\n", kEntryHoldsSecret},
           {"#" + std::string(config::kMaxModeFileBytes, 'x'), std::string(kEntryTooLarge) + " (no value)"},
       }) {
    Check(Problem(text) == problem, text.substr(0, 90) + " is " + Problem(text) + " and not " + problem);
  }
  for (const char* good : {"{}", R"({"title":"Focus"})", R"({"settings":{"peek":{"dim":"strong"}}})", R"({"rule":{"a":{"disabled":true}}})", R"({"widget":{"a":{"hidden":true}}})"}) {
    Check(all->Takes({EntryKind::kMode, "focus"}, good) && one->Takes({EntryKind::kMode, "focus"}, good) && !one->Takes({EntryKind::kMode, "deep"}, good), std::string("a mode: ") + good);
  }
  for (const char* bad : {"4", "[]", "{", R"({"title":""})", R"({"later":1})", R"({"hook":{"a":{"run":["x"]}}})", R"({"settings":{"search":{"suggestions":true}}})", R"({"settings":{"peek":{"dim":"dark"}}})", R"({"rule":{"a":{"site":"b.c"}}})",
                          R"({"widget":{"a":{"exec":["x"],"hidden":true}}})", R"({"widget":{"a":{"source":"mod:a.b/c"}}})"}) {
    const bool empty_title = std::string(bad).find("\"\"") != std::string::npos;
    Check(all->Takes({EntryKind::kMode, "focus"}, bad) == (empty_title && Problem("title = \"\"\n").empty()), std::string("not a mode: ") + bad);
  }
}

// ============================================================================
// 2. Random files
// ============================================================================

// The second reader: one key a line, and headers. A value is compared as it was written, without the spaces the generator or the editor may put.
std::string Plain(std::string text) {
  std::erase(text, ' ');
  return text;
}
std::map<std::string, Texts> SecondRead(const std::string& text) {
  std::map<std::string, Texts> tables;
  std::string table;
  std::stringstream lines(text);
  for (std::string line; std::getline(lines, line);) {
    if (line.empty() || line.front() == '#') continue;
    if (const size_t note = line.find("  #"); note != std::string::npos) line.resize(note);
    if (line.front() == '[') {
      table = line.substr(1, line.find(']') - 1);
      tables[table];
    } else {
      const size_t equals = line.find('=');
      tables[table][Plain(line.substr(0, equals))] = Plain(line.substr(equals + 1));
    }
  }
  return tables;
}
std::string JsonOf(const std::map<std::string, Texts>& tables) {
  std::map<std::string, std::map<std::string, std::string>> groups;
  std::map<std::string, std::string> top;
  const auto object = [](const Texts& fields) {
    std::string all = "{";
    for (const auto& [key, written] : fields) all += (all.size() > 1 ? "," : "") + ("\"" + key + "\":") + written;
    return all + "}";
  };
  for (const auto& [name, fields] : tables) {
    const size_t dot = name.find('.');
    if (name.empty()) {
      for (const auto& [key, written] : fields) top[key] = written;
    } else {
      groups[name.substr(0, dot)][name.substr(dot + 1)] = object(fields);
    }
  }
  for (const auto& [name, tables_in] : groups) top[name] = object(tables_in);
  return object(top);
}

struct Chance {
  std::mt19937 random;
  size_t Pick(size_t n) { return static_cast<size_t>(random() % n); }
  bool Percent(unsigned percent) { return random() % 100 < percent; }
  std::string One(const Strings& of) { return of[Pick(of.size())]; }
};
// A good mode, by the names of its tables.
std::map<std::string, Texts> AnyMode(Chance* chance) {
  std::map<std::string, Texts> mode;
  if (chance->Percent(70)) mode[""]["title"] = chance->One({"\"Focus\"", "\"Tr\u00e4um\"", "\"Deep\""});
  if (chance->Percent(50)) mode["settings.sidebar"]["side"] = chance->One({"\"left\"", "\"right\""});
  if (chance->Percent(30)) mode["settings.sidebar"]["edge_reveal"] = chance->One({"true", "false"});
  if (chance->Percent(50)) mode["settings.peek"]["dim"] = chance->One({"\"light\"", "\"strong\""});
  for (const std::string id : {"a", "b-1", "c"}) {
    if (chance->Percent(50)) continue;
    Texts& rule = mode["rule." + id];
    if (chance->Percent(25)) {
      rule["disabled"] = "true";
      continue;
    }
    rule["site"] = chance->One({"\"figma.com\"", "[\"a.example\",\"b.example\"]"});
    rule["peek"] = chance->One({"true", "false"});
    if (chance->Percent(40)) rule["order"] = chance->One({"1", "20"});
  }
  for (const std::string id : {"timer", "x"}) {
    if (chance->Percent(50)) continue;
    Texts& widget = mode["widget." + id];
    if (chance->Percent(40)) {
      widget["hidden"] = "true";
      continue;
    }
    widget["slot"] = chance->One({"\"sidebar.top\"", "\"sidebar.bottom\""});
    widget["source"] = chance->One({"\"mod:alex.clock/face\"", "\"mod:alex.pomodoro/timer\""});
  }
  return mode;
}
Strings LinesOf(const std::string& text) {
  Strings lines;
  std::stringstream in(text);
  for (std::string line; std::getline(in, line);) lines.push_back(line);
  return lines;
}

void TestRandomFiles() {
  Chance chance{std::mt19937(17u)};
  const auto adapter = Mode("focus");
  const EntryKey key = {EntryKind::kMode, "focus"};
  int edits = 0, refused = 0;
  for (int run = 0; run < 3000; ++run) {
    int comments = 0;
    const auto comment = [&] { return "# note " + std::to_string(++comments) + "\n"; };
    std::map<std::string, Texts> model = AnyMode(&chance);
    std::string text = chance.Percent(50) ? comment() + "\n" : "";
    Strings names;
    for (const auto& [name, fields] : model) names.push_back(name);
    std::shuffle(names.begin(), names.end(), chance.random);
    std::stable_partition(names.begin(), names.end(), [](const std::string& name) { return name.empty(); });
    for (const std::string& name : names) {
      if (chance.Percent(30)) text += comment();
      if (!name.empty()) text += "[" + name + "]\n";
      std::vector<std::pair<std::string, std::string>> fields(model[name].begin(), model[name].end());
      std::shuffle(fields.begin(), fields.end(), chance.random);
      for (const auto& [field, written] : fields) {
        if (chance.Percent(20)) text += comment();
        text += field + (chance.Percent(50) ? " = " : "=") + written + (chance.Percent(20) ? "  # why" : "") + "\n";
      }
      if (chance.Percent(30)) text += comment();
      if (chance.Percent(60)) text += "\n";
    }
    const auto listing = adapter->List(text);
    Check(listing && listing->here.at(kFocus).problem.empty() && listing->here.at(kFocus).value == JsonOf(model) && JsonOf(SecondRead(text)) == JsonOf(model), "both readers read what was written:\n" + text);
    std::map<std::string, Texts> wanted = chance.Percent(70) ? model : AnyMode(&chance);
    if (chance.Percent(80) && !wanted.empty()) {  // mostly one part changes, as a person does it
      std::map<std::string, Texts> other = AnyMode(&chance);
      const auto part = std::next(wanted.begin(), static_cast<std::ptrdiff_t>(chance.Pick(wanted.size())));
      const std::string name = part->first;
      wanted.erase(part);
      if (other.count(name)) wanted[name] = other[name];
      for (const auto& [more, fields] : other) {
        if (chance.Percent(10)) wanted[more] = fields;
      }
    }
    const std::string value = JsonOf(wanted);
    if (!adapter->Takes(key, value)) continue;
    const std::optional<std::string> after = adapter->Edit(text, key, value);
    if (!after) {
      ++refused;
      continue;
    }
    ++edits;
    Check(JsonOf(SecondRead(*after)) == value && adapter->List(*after)->here.at(kFocus).value == value, "it has the new value: " + value + "\n" + text + "----\n" + *after);
    Check((*after == text) == (value == JsonOf(model)), "nothing changes only when nothing had to");
    // A line of a table that stays as it is stays, with the comments above it, and so does the header of one that changes.
    std::string table;
    const Strings now = LinesOf(*after);
    const std::multiset<std::string> kept(now.begin(), now.end());
    std::multiset<std::string> must;
    Strings above;  // the comments directly above a line go with it
    for (const std::string& line : LinesOf(text)) {
      if (!line.empty() && line.front() == '#') {
        above.push_back(line);
        continue;
      }
      if (!line.empty() && line.front() == '[') table = line.substr(1, line.find(']') - 1);
      const bool header = !line.empty() && line.front() == '[';
      const bool stays = line.empty() || (wanted.count(table) != 0 && (header || model[table] == wanted[table]));
      if (stays) must.insert(above.begin(), above.end());
      if (stays && !line.empty()) must.insert(line);
      above.clear();
    }
    for (const std::string& line : must) Check(kept.count(line) >= must.count(line), "no other line changes: " + line + "\n" + text + "----\n" + *after);
  }
  std::printf("modes: %d edits, %d refused\n", edits, refused);
  Check(edits > 2500 && refused < 50, "most edits can be made");
  // Empty tables of their own come and go.
  for (const auto& [text, value, wanted] : std::vector<std::tuple<std::string, std::string, std::string>>{
           {"[settings]\n", "{}", ""},
           {"[rule]\n[rule.a]\ndisabled = true\n", "{}", ""},
           {"title = \"T\"  # mine\n", "{}", "# mine\n"},
           {"# a\ntitle = \"T\"  # mine\n", R"({"title":"U"})", "# a\ntitle = \"U\"  # mine\n"},
           {"# a\n", R"({"rule":{}})", "# a\n\n[rule]\n"},
       }) {
    const std::optional<std::string> after = adapter->Edit(text, key, value);
    Check(after && *after == wanted, "from " + text + "to " + value + ": " + after.value_or("refused"));
  }
  // What the editor does not change it refuses, and so is a file that cannot be read.
  for (const char* text : {"settings.peek.dim = \"light\"\n", "settings = { peek = { dim = \"light\" } }\n", "title = \n"}) Check(!adapter->Edit(text, key, R"({"settings":{"peek":{"dim":"strong"}}})"), std::string("refused: ") + text);
  Check(!adapter->Edit("", key, std::nullopt), "a mode that goes is no edit");
  const std::string fresh = *adapter->Edit(adapter->NewText(), key, R"({"rule":{"q":{"peek":true,"site":"x.com"}},"settings":{"peek":{"dim":"strong"}},"title":"Focus","widget":{"timer":{"slot":"sidebar.top","source":"mod:a.b/c"}}})");
  Check(fresh.starts_with("# modes/focus.toml\n# This mode came from another of your computers.") &&
            fresh.ends_with("\n\ntitle = \"Focus\"\n\n[settings.peek]\ndim = \"strong\"\n\n[rule.q]\nsite = \"x.com\"\npeek = true\n\n[widget.timer]\nslot = \"sidebar.top\"\nsource = \"mod:a.b/c\"\n"),
        "a new file is written in the order of the manual:\n" + fresh);
}

// ============================================================================
// One computer, one pass after another
// ============================================================================

const char kOld[] = "# mine\ntitle = \"Focus\"  # the name\n\n[settings.peek]\ndim = \"light\"\n";
const char kNew[] = "# mine\ntitle = \"Focus\"  # the name\n\n[settings.peek]\ndim = \"strong\"\n";
const char kNewValue[] = R"({"settings":{"peek":{"dim":"strong"}},"title":"Focus"})";

struct Computer {
  std::string root, config, modes;
  std::map<std::string, EntryRecord> records;
  std::function<void()> after_look;                 // between the look and the write
  std::function<void(const std::string&)> at_save;  // "before" and "after" each save
  int saves = 0, fail_save = -1, copies = 0, moved = 0, marks = 0;
  bool unsaved = false;

  Computer() {
    std::string name = stdfs::temp_directory_path().string() + "/crescent-modes-XXXXXX";
    root = mkdtemp(name.data());
    config = root + "/config";
    modes = config + "/modes";
    stdfs::create_directory(config);
  }
  Computer(const Computer&) = delete;
  Computer& operator=(const Computer&) = delete;
  ~Computer() {
    std::error_code ignored;
    stdfs::permissions(modes, stdfs::perms::owner_all, ignored);
    stdfs::remove_all(root, ignored);
  }
  static fs::Folder Open(const std::string& path) {
    fs::OpenResult opened;
    return fs::Folder::Open(path, &opened);
  }
  std::string File(const std::string& id) const { return modes + "/" + id + ".toml"; }
  void Save(const std::string& id, const std::string& text) {
    stdfs::create_directory(modes);
    Put(File(id), text);
  }
  EntryNotes Notes() const {
    EntryNotes notes;
    Check(ReadEntryNotesFile(Open(root), "notes.json", &notes) == EntryNotesRead::kOk, "the notes are read back");
    return notes;
  }
  bool SaveNotes(EntryNotes* notes) {
    if (at_save) at_save("before");
    if (saves++ == fail_save) return false;
    const bool saved = SaveEntryNotesFile(Open(root), "notes.json", notes);
    if (at_save) at_save("after");
    unsaved |= !saved;
    return saved;
  }
  EntryModeHands Hands() {
    EntryModeHands hands;
    hands.keep_copy = [this](const std::string& file) {
      ++copies;
      Put(root + "/copy", Get(config + "/" + file));
      return true;
    };
    hands.set_aside = [this](const fs::Folder&, const std::string& file, const std::string& name, EntryAside what) {
      Check(file.starts_with("modes/") && name.find('/') == std::string::npos, "one name of the folder");
      const std::string folder = root + (what == EntryAside::kSave ? "/saves" : "/replaced");
      std::error_code failed;
      stdfs::create_directory(folder, failed);
      while (There(folder + "/" + std::to_string(moved))) ++moved;
      stdfs::rename(modes + "/" + name, folder + "/" + std::to_string(moved), failed);
      return !failed;
    };
    hands.save_notes = [this](EntryNotes* next) { return SaveNotes(next); };
    hands.mark = [this](EntryNotes*) {
      ++marks;
      return true;
    };
    return hands;
  }
  Strings Moved(const std::string& folder) const {
    Strings texts;
    std::error_code none;
    for (const auto& entry : stdfs::directory_iterator(root + "/" + folder, none)) texts.push_back(stdfs::is_symlink(entry.path()) ? "a link" : Get(entry.path().string()));
    std::sort(texts.begin(), texts.end());
    return texts;
  }
  // focus.toml becomes Focus.toml.
  void Capitals() const {
    stdfs::rename(File("focus"), modes + "/x");
    stdfs::rename(modes + "/x", File("Focus"));
  }
  void Has(const std::string& id, const std::string& value) { records[KeyOf(id)] = RecordOf(id, value); }
  static std::string KeyOf(const std::string& id) { return "cfg.mode." + id; }
  static EntryRecord RecordOf(const std::string& id, const std::string& value) {
    const Crypto crypto(Provider().table());
    EntryRecord record = ReadEntryRow(crypto, KeyOf(id), value.empty() ? *EntryDeletionRow(Hash("1")) : *EntryRow(value), "all");
    record.seq = 1;
    record.waiting.emplace();
    record.unseen.emplace();
    return record;
  }
  EntryFile Read(EntryModeFiles* files) const {
    Strings keys;
    for (const auto& [key, record] : records) keys.push_back(key);
    return ReadModeFiles(Open(config), Normal(), Notes(), keys, files);
  }
  // The file and the vault have the same.
  void Agree() {
    EntryModeFiles files;
    EntryNotes notes = Notes();
    for (const auto& [key, entry] : Read(&files).listing.here) {
      if (!entry.value.empty()) {
        notes.entries[key] = EntryNote{Hash(entry.value)};
        Has(key.substr(9), entry.value);
      }
    }
    Put(root + "/notes.json", WriteEntryNotes(notes));
  }

  struct Pass {
    bool settled = false;
    EntryFile seen;
    EntryModeFiles files;
    std::map<std::string, EntryStep> steps;
    Texts held;
    EntryModesWritten written;
  };
  Pass Run(const std::function<bool()>& still_wanted = nullptr) {
    Pass pass;
    EntryNotes notes;
    if (ReadEntryNotesFile(Open(root), "notes.json", &notes) != EntryNotesRead::kOk) return pass;
    EntryModeHands hands = Hands();
    hands.still_wanted = still_wanted;
    pass.settled = SettleModeFiles(Open(config), config, Provider().table(), Normal(), hands, &notes);
    if (!pass.settled) return pass;
    Strings keys;
    for (const auto& [key, record] : records) keys.push_back(key);
    pass.seen = ReadModeFiles(Open(config), Normal(), notes, keys, &pass.files);
    EntryPlanInput input;
    input.usable = pass.seen.Usable();
    input.here = pass.seen.listing.here;
    input.records = records;
    RefuseUnusableRecords(*MakeModesAdapter(Normal()), &input.records);
    input.notes = notes.entries;
    const std::vector<EntryStep> planned_steps = PlanEntries(Provider().table(), input);
    for (const EntryStep& step : planned_steps) pass.steps[step.key] = step;
    const std::vector<EntryStep> steps = WritableModeSteps(Provider().table(), Normal(), pass.seen, pass.files, planned_steps, &pass.held);
    EntryNotes planned = notes;
    NoteEntryPlan(steps, &planned);
    if (!(planned == notes)) {
      if (!SaveNotes(&planned)) return pass;
      notes = planned;
    }
    if (after_look) after_look();
    pass.written = WriteModeFiles(Open(config), config, Provider().table(), Normal(), pass.seen, pass.files, steps, hands, &notes);
    Check(unsaved || notes == Notes(), "the notes in memory are those on the disk");
    return pass;
  }
  Strings Names() const {
    int error = 0;
    return Open(modes).Names(&error);
  }
  std::string Reason(const Pass& pass, const std::string& id) const {
    const auto here = pass.seen.listing.here.find(KeyOf(id));
    return here == pass.seen.listing.here.end() ? "not there" : here->second.problem;
  }
};

// ============================================================================
// 3. What is in the folder
// ============================================================================

void TestReading() {
  Computer computer;
  Computer::Pass pass = computer.Run();
  Check(pass.seen.state == EntryFileState::kNotThere && !pass.seen.modes && pass.seen.folder && pass.steps.empty(), "no folder, no modes");
  computer.Save("focus", kOld);
  computer.Save("deep", "title = \n");
  computer.Save("off", kOld);
  computer.Save("No Id", kOld);
  computer.Save(".hidden", kOld);
  Put(computer.modes + "/README", "x");
  Put(computer.root + "/elsewhere", kOld);
  stdfs::create_symlink(computer.root + "/elsewhere", computer.File("linked"));
  stdfs::create_directory(computer.File("folder"));
  computer.Save("secret", "title = \"" + std::string(kSecret) + "\"\n");
  computer.Save("closed", kOld);
  stdfs::permissions(computer.File("closed"), stdfs::perms::none);
  pass = computer.Run();
  Texts reasons;
  for (const auto& [key, here] : pass.seen.listing.here) reasons[key.substr(9)] = here.problem;
  Check(reasons == Texts{{"closed", kEntryUnreadable}, {"deep", kEntryHasMistake}, {"focus", ""}, {"folder", kEntryNotAFile}, {"linked", kEntryNotAFile}, {"secret", kEntryHoldsSecret}}, "each mode has its own reason, and what is no mode has none: " + Shown(reasons));
  Check(pass.steps.at(kFocus).action == Action::kSend, "and holds no other one");
  // A link or a file in the place of the folder.
  Computer other;
  stdfs::create_directory(other.root + "/dotfiles");
  Put(other.root + "/dotfiles/focus.toml", kOld);
  stdfs::create_directory_symlink(other.root + "/dotfiles", other.modes);
  other.Has("focus", kNewValue);
  pass = other.Run();
  Check(pass.seen.state == EntryFileState::kNotPlain && Get(other.root + "/dotfiles/focus.toml") == kOld && pass.written.files.empty(), "a link is not followed");
  stdfs::remove(other.modes);
  Put(other.modes, "x");
  Check(other.Run().seen.state == EntryFileState::kNotPlain && Get(other.modes) == "x", "nor is a file replaced");
  stdfs::remove(other.modes);
  stdfs::create_directory(other.modes);
  stdfs::permissions(other.modes, stdfs::perms::none);
  Check(other.Run().seen.state == EntryFileState::kUnreadable, "a folder that cannot be looked into says nothing");
  stdfs::permissions(other.modes, stdfs::perms::owner_all);
  // Too many: the first ones are what the browser reads.
  Computer many;
  for (size_t i = 0; i < config::kMaxModes + 1; ++i) many.Save("m" + std::to_string(100 + i), "title = \"M\"\n");
  pass = many.Run();
  Check(many.Reason(pass, "m131").empty() && many.Reason(pass, "m132") == kEntryTooManyModes, "past the most modes");
  many.Agree();
  many.Has("a-new", kNewValue);
  pass = many.Run();
  Check(pass.held == Texts{{"cfg.mode.a-new", kEntryTooManyModes}} && !There(many.File("a-new")), "no mode is written that takes another one's place: " + Shown(pass.held));
  many.Has("m100", "");
  many.Has("m101", "");
  pass = many.Run();
  Check(pass.held.empty() && There(many.File("a-new")) && many.Names().size() == config::kMaxModes, "until there is room, also in the same pass");
}

// "Focus.toml" for the mode focus: on a disk that does not tell the letters apart it is found by either name.
void TestOtherName() {
  Computer computer;
  computer.Save("Focus", kOld);
  const bool same = There(computer.File("focus"));
  computer.Has("focus", kNewValue);
  Computer::Pass pass = computer.Run();
  if (same) {
    Check(computer.Reason(pass, "focus") == kEntryOtherName && computer.Names() == Strings{"Focus.toml"} && Get(computer.File("Focus")) == kOld && pass.steps.at(kFocus).action == Action::kNone, "a file of another name is not written over");
  } else {
    Check(computer.Names() == Strings{"Focus.toml", "focus.toml"} && Get(computer.File("Focus")) == kOld, "the two are two files, and only one is a mode");
  }
  stdfs::remove(computer.File("Focus"));
  Computer renamed;
  renamed.Save("focus", kOld);
  renamed.Agree();
  stdfs::rename(renamed.File("focus"), renamed.modes + "/x");
  stdfs::rename(renamed.modes + "/x", renamed.File("Focus"));
  pass = renamed.Run();
  if (same) {
    Check(pass.steps.at(kFocus).question == Question::kNone && pass.steps.at(kFocus).reason == kEntryOtherName, "a mode whose file got capital letters is not gone");
    // Nor is its deletion sent, or its file taken away, by the lookup alone.
    EntryStep gone;
    gone.key = kFocus;
    gone.action = Action::kSendDeletion;
    Check(!ModeStillAsPlanned(Computer::Open(renamed.config), Provider().table(), *Mode("focus"), pass.seen.modes, gone), "and not for the last look before a command");
  }
  renamed.Has("focus", "");
  renamed.Run();
  Check(Get(renamed.File("Focus")) == kOld, "and a deletion does not take it");
}

// ============================================================================
// 4. Writing
// ============================================================================

void TestWriting() {
  {  // The first mode of a computer: the folder is made.
    Computer computer;
    computer.Has("focus", kNewValue);
    const Computer::Pass pass = computer.Run();
    struct stat info;
    Check(pass.written.result.outcome == EntryWrite::kWritten && stat(computer.modes.c_str(), &info) == 0 && (info.st_mode & 0777) == 0700 && Get(computer.File("focus")) == Mode("focus")->Edit(Mode("focus")->NewText(), {EntryKind::kMode, "focus"}, kNewValue),
          "a new folder and a new file");
    Check(computer.Notes().entries.at(kFocus).base == Hash(kNewValue) && computer.Notes().intents.empty() && computer.marks == 1, "noted, and the folder is marked once");
    Check(computer.Run().written.files.empty() && computer.marks == 1, "and then nothing is left to do");
  }
  {  // The folder comes between the look and the write, with a file of the person's in it.
    Computer computer;
    computer.Has("focus", kNewValue);
    computer.after_look = [&] { computer.Save("focus", kOld); };
    Check(computer.Run().written.result.outcome == EntryWrite::kChanged && Get(computer.File("focus")) == kOld, "a file that came meanwhile stays");
    computer.after_look = nullptr;
    Check(computer.Run().steps.at(kFocus).question == Question::kDiffers && Get(computer.File("focus")) == kOld, "and is asked about");
  }
  {  // The file alone comes meanwhile.
    Computer computer;
    stdfs::create_directory(computer.modes);
    computer.Has("focus", kNewValue);
    computer.after_look = [&] { computer.Save("focus", kOld); };
    const Computer::Pass pass = computer.Run();
    Check(pass.written.files.at("modes/focus.toml").outcome == EntryWrite::kChanged && Get(computer.File("focus")) == kOld && computer.Names().size() == 1 && computer.Notes().intents.empty(), "a new file is never put over one that is there");
  }
  {  // Several at once: one that is read-only and one that is written in another way hold themselves alone.
    Computer computer;
    computer.Save("a", kOld);
    computer.Save("b", kOld);
    computer.Save("c", "settings.peek.dim = \"light\"\ntitle = \"Focus\"\n");
    computer.Save("d", kOld);
    computer.Agree();
    for (const char* id : {"a", "b", "c"}) computer.Has(id, kNewValue);
    computer.Has("d", "");
    computer.Has("e", kNewValue);
    stdfs::permissions(computer.File("a"), stdfs::perms::owner_read);
    const Computer::Pass pass = computer.Run();
    Check(pass.held == Texts{{"cfg.mode.c", kEntryNotEditable}} && pass.written.files.at("modes/a.toml").outcome == EntryWrite::kReadOnly && pass.written.files.count("modes/c.toml") == 0, "held or refused by itself: " + Shown(pass.held));
    Check(Get(computer.File("a")) == kOld && Get(computer.File("b")) == kNew && !There(computer.File("d")) && There(computer.File("e")) && pass.written.result.outcome == EntryWrite::kWritten, "and the others are written");
    EntryModeFiles files;
    Check(pass.written.result.text == computer.Read(&files).text, "what the quiet time is told is what the next look finds");
    Check(computer.Moved("replaced") == Strings{kOld, kOld} && computer.Moved("saves").empty(), "the file that was replaced and the one that went are kept");
  }
  {  // A deletion of a file that is read-only, and one of a file that is a link by then.
    Computer computer;
    computer.Save("focus", kOld);
    computer.Agree();
    computer.Has("focus", "");
    stdfs::permissions(computer.File("focus"), stdfs::perms::owner_read);
    Check(computer.Run().written.files.at("modes/focus.toml").outcome == EntryWrite::kReadOnly && Get(computer.File("focus")) == kOld, "a read-only file is not taken away");
    stdfs::permissions(computer.File("focus"), stdfs::perms::owner_all);
    computer.after_look = [&] {
      stdfs::rename(computer.File("focus"), computer.root + "/real");
      stdfs::create_symlink(computer.root + "/real", computer.File("focus"));
    };
    const Computer::Pass pass = computer.Run();
    Check(pass.written.files.at("modes/focus.toml").outcome != EntryWrite::kWritten && stdfs::is_symlink(computer.File("focus")) && Get(computer.root + "/real") == kOld, "nor is a link");
  }
  {  // It is edited between the look and the deletion.
    Computer computer;
    computer.Save("focus", kOld);
    computer.Agree();
    computer.Has("focus", "");
    computer.after_look = [&] { computer.Save("focus", kNew); };
    Check(computer.Run().written.files.at("modes/focus.toml").outcome == EntryWrite::kChanged && Get(computer.File("focus")) == kNew && computer.Names().size() == 1, "an edit stays");
    computer.after_look = nullptr;
    Check(computer.Run().steps.at(kFocus).question == Question::kDiffers && Get(computer.File("focus")) == kNew, "and is asked about");
  }
  for (const bool removal : {false, true}) {  // Another modes/ has the place by the time of the write, with the very same file in it.
    Computer computer;
    computer.Save("focus", kOld);
    computer.Agree();
    computer.Has("focus", removal ? "" : kNewValue);
    computer.after_look = [&] {
      stdfs::rename(computer.modes, computer.root + "/moved");
      computer.Save("focus", kOld);
    };
    const Computer::Pass pass = computer.Run();
    Check(pass.written.result.outcome == EntryWrite::kChanged && Get(computer.File("focus")) == kOld && Get(computer.root + "/moved/focus.toml") == kOld, "what was read in one folder is not written into another");
    EntryStep step = pass.steps.at(kFocus);
    Check(!ModeStillAsPlanned(Computer::Open(computer.config), Provider().table(), *Mode("focus"), pass.seen.modes, step), "nor sent for it");
  }
  for (const bool removal : {false, true}) {  // The very last moment: the folder is moved when the notes have the intent.
    Computer computer;
    computer.Save("focus", kOld);
    computer.Agree();
    computer.Has("focus", removal ? "" : kNewValue);
    bool once = false;
    computer.at_save = [&](const std::string& when) {
      if (when != "after" || computer.Notes().intents.empty() || std::exchange(once, true)) return;
      stdfs::rename(computer.modes, computer.root + "/moved");
      computer.Save("focus", kOld);
    };
    const Computer::Pass pass = computer.Run();
    computer.at_save = nullptr;
    Check(once && pass.written.files.at("modes/focus.toml").outcome == EntryWrite::kChanged && Get(computer.File("focus")) == kOld && Get(computer.root + "/moved/focus.toml") == kOld, "nothing is written into a folder that lost its place");
    computer.Run();
    Check((removal ? !There(computer.File("focus")) : Get(computer.File("focus")) == kNew) && computer.Notes().intents.empty(), "and the next pass does it where it belongs");
  }
  // The person writes its name with a capital letter after the look, or when the notes have the intent. Where the disk finds it as before, it is another file all the same.
  for (const bool removal : {false, true}) {
    for (const bool last : {false, true}) {
      Computer computer;
      computer.Save("focus", kOld);
      computer.Agree();
      computer.Has("focus", removal ? "" : kNewValue);
      int times = 0;
      const auto rename = [&] {
        if (times++ == 0) computer.Capitals();
      };
      if (last) {
        computer.at_save = [&](const std::string& when) {
          if (when == "after" && !computer.Notes().intents.empty()) rename();
        };
      } else {
        computer.after_look = rename;
      }
      const Computer::Pass pass = computer.Run();
      Check(times > 0 && pass.written.files.at("modes/focus.toml").outcome == EntryWrite::kChanged && computer.Names() == Strings{"Focus.toml"} && Get(computer.File("Focus")) == kOld && computer.Notes().intents.empty(),
            "a file that got another name by its case alone is not touched");
      const Computer::Pass next = computer.Run();
      Check(Get(computer.File("Focus")) == kOld && (!There(computer.File("focus")) || Get(computer.File("focus")) != kOld || computer.Reason(next, "focus") == kEntryOtherName), "nor by the next pass, which says why");
    }
  }
  {  // The switch goes off while the write waits.
    Computer computer;
    computer.Save("focus", kOld);
    computer.Agree();
    computer.Has("focus", "");
    computer.Has("new", kNewValue);
    const Computer::Pass pass = computer.Run([] { return false; });
    Check(pass.written.result.outcome == EntryWrite::kChanged && computer.Names() == Strings{"focus.toml"} && computer.Notes().intents.empty(), "nothing is written or taken away");
    Computer empty;
    empty.Has("new", kNewValue);
    empty.Run([] { return false; });
    Check(!There(empty.modes), "and no folder is made");
  }
  // An intent that belongs to a modes/ that is not there any more.
  for (const int what : {0, 1, 2, 3}) {
    Computer computer;
    computer.Save("focus", kOld);
    computer.Save("deep", kOld);
    computer.Agree();
    computer.Has("focus", kNewValue);
    EntryNotes notes = computer.Notes();
    EntryIntent intent;
    intent.from = Hash(kOld);
    intent.to = Hash(kNew);
    intent.temp = ".crescent-tmp-0123456789abcdef";
    intent.entries[kFocus] = Hash(kNewValue);
    intent.from_file = "1.1";
    intent.to_file = "1.2";
    intent.folder = computer.config;
    intent.folder_id = "1.1";
    notes.intents["modes/focus.toml"] = intent;
    if (what == 2) Put(computer.modes + "/" + intent.temp, "title = \"A save\"\n");
    if (what == 3) Put(computer.modes + "/" + intent.temp, kOld);
    Put(computer.root + "/notes.json", WriteEntryNotes(notes));
    if (what == 0) {
      stdfs::rename(computer.modes, computer.root + "/away");
      const std::string before = Get(computer.root + "/notes.json");
      Check(!computer.Run().settled && Get(computer.root + "/notes.json") == before, "while there is no folder it waits");
      stdfs::rename(computer.root + "/away", computer.modes);
    }
    const Computer::Pass pass = computer.Run();
    Check(pass.settled && computer.Notes().intents.empty() && pass.steps.at(kFocus).question == Question::kDiffers && Get(computer.File("focus")) == kOld && pass.steps.at("cfg.mode.deep").synced,
          "in another folder nobody knows what became of it: that mode is asked about, and no other");
    Check(computer.Moved("saves") == (what == 2 ? Strings{"title = \"A save\"\n"} : Strings{}) && computer.Moved("replaced") == (what == 3 ? Strings{kOld} : Strings{}) && computer.Names().size() == 2, "and what is beside the files is kept");
  }
  {  // One that was begun in another config folder, too.
    Computer computer;
    computer.Save("focus", kOld);
    computer.Save("deep", kOld);
    computer.Agree();
    computer.Has("focus", kNewValue);
    computer.Has("deep", kNewValue);
    EntryNotes notes = computer.Notes();
    notes.intents["modes/deep.toml"] = EntryIntent{Hash(kOld), Hash(kNew), ".crescent-tmp-0123456789abcdef", {{"cfg.mode.deep", Hash(kNewValue)}}, "1.1", "1.2", computer.root + "/elsewhere", "1.1"};
    Put(computer.root + "/notes.json", WriteEntryNotes(notes));
    const Computer::Pass pass = computer.Run();
    Check(pass.settled && computer.Reason(pass, "deep") == kEntryUnsettled && Get(computer.File("deep")) == kOld && Get(computer.File("focus")) == kNew && computer.Notes().intents.size() == 1, "one of another folder holds its own mode");
  }
  {  // An intent that cannot be settled holds its own mode.
    Computer computer;
    computer.Save("focus", kOld);
    computer.Save("deep", kOld);
    computer.Agree();
    computer.Has("focus", kNewValue);
    computer.Has("deep", kNewValue);
    EntryModeHands hands = computer.Hands();
    computer.fail_save = -1;
    int left = 1;  // the save with the intent goes, and the one after the exchange does not
    computer.at_save = [&](const std::string& when) {
      if (when == "after" && !computer.Notes().intents.empty() && left-- == 1) computer.fail_save = computer.saves;
    };
    computer.unsaved = true;
    computer.Run();
    computer.at_save = nullptr;
    computer.fail_save = -1;
    const EntryNotes notes = computer.Notes();
    Check(notes.intents.size() == 1 && notes.intents.count("modes/deep.toml") == 1 && Get(computer.File("deep")) == kNew && Get(computer.File("focus")) == kOld, "after a save that failed nothing more is written");
    computer.Save("deep", "title = \n");
    Computer::Pass pass = computer.Run();
    Check(computer.Reason(pass, "deep") == kEntryHasMistake && Get(computer.File("focus")) == kNew && computer.Notes().intents.size() == 1, "one that waits for its file holds no other");
    computer.Save("deep", kOld);
    pass = computer.Run();
    Check(computer.Notes().intents.empty() && pass.steps.at("cfg.mode.deep").question == Question::kDiffers && Get(computer.File("deep")) == kOld, "and is settled when it can be read");
  }
}

// ============================================================================
// 5. Stops and failures
// ============================================================================

struct Case {
  std::string name;
  std::string before;  // empty: no file
  std::string value;   // the vault's; empty: deleted
  std::string save;    // a save of the person's at the last moment
};
std::vector<Case> Cases() {
  return {{"a change", kOld, kNewValue, ""}, {"a new mode", "", kNewValue, ""}, {"a mode that goes", kOld, "", ""}, {"a save when it changes", kOld, kNewValue, std::string(kOld) + "# saved\n"},
          {"a save when it goes", kOld, "", std::string(kOld) + "[rule.a]\ndisabled = true\n"}};
}
void Begin(const Case& scene, Computer* computer) {
  if (!scene.before.empty()) {
    computer->Save("focus", scene.before);
    computer->Agree();
  }
  computer->Has("focus", scene.value);
}
void SaveOnce(const Case& scene, const Computer& computer, const std::string& op, const std::string& path) {
  const bool last = op == "exchange" || (op == "rename" && path.ends_with("focus.toml"));
  if (last && !scene.save.empty() && Get(computer.File("focus")) == scene.before) Put(computer.File("focus"), scene.save);
}
// As fs::ScopedFaults, with a usual flush for each file that asks for the drive's own.
class Faults {
 public:
  explicit Faults(const fs::FaultHook& hook)
      : hook_([hook](const std::string& op, const std::string& path) { return op == "fullfsync" ? ENOTSUP : hook(op, path); }), faults_(&hook_) {}

 private:
  fs::FaultHook hook_;
  fs::ScopedFaults faults_;
};
bool StopAt(const Case& scene, Computer* computer, int at) {
  std::fflush(nullptr);
  const pid_t child = fork();
  if (child == 0) {
    int calls = 0;
    auto count = [&] {
      if (calls++ == at) _exit(7);
    };
    computer->at_save = [&](const std::string&) { count(); };
    const Faults faults([&](const std::string& op, const std::string& path) {
      SaveOnce(scene, *computer, op, path);
      count();
      return 0;
    });
    computer->Run();
    _exit(0);
  }
  int status = 0;
  waitpid(child, &status, 0);
  Check(WIFEXITED(status) && (WEXITSTATUS(status) == 7 || WEXITSTATUS(status) == 0), scene.name + ": the child stopped where it should");
  return WIFEXITED(status) && WEXITSTATUS(status) == 7;
}

int g_asked = 0;
// Whatever happened: each text of the person's is somewhere, nothing is half written, and the next passes come to an end. The one thing that may be asked is what nobody can know.
void Finish(const Case& scene, Computer* computer, const std::string& name) {
  const auto saved = [&] {  // the save, wherever it is
    if (scene.save.empty()) return false;
    const Strings names = computer->Names(), aside = computer->Moved("saves"), replaced = computer->Moved("replaced");
    return std::any_of(names.begin(), names.end(), [&](const std::string& each) { return Get(computer->modes + "/" + each) == scene.save; }) || std::count(aside.begin(), aside.end(), scene.save) != 0 ||
           std::count(replaced.begin(), replaced.end(), scene.save) != 0;
  };
  const bool had_save = saved();
  Computer::Pass pass;
  for (int i = 0; i < 4; ++i) {
    pass = computer->Run();
    Check(pass.settled, name + ": settled");
    const auto step = pass.steps.find(kFocus);
    if (step == pass.steps.end() || step->second.question == Question::kNone) continue;
    ++g_asked;
    if (had_save) break;  // a save against the vault's: that is what a question is for
    EntryNotes notes = computer->Notes();
    notes.entries[kFocus].answer = EntryAnswer{step->second.here, step->second.record, 1, false};
    Put(computer->root + "/notes.json", WriteEntryNotes(notes));
  }
  Check(computer->Notes().intents.empty(), name + ": no intent is left");
  if (had_save) {
    Check(saved(), name + ": the save is kept");
    const std::string text = Get(computer->File("focus"));
    const std::string merged = scene.value.empty() ? std::string() : std::string(kNew) + "# saved\n";
    Check(text == scene.save || (!merged.empty() && text == merged), name + ": and in place, or with the change in it: " + text);
  } else {
    const std::string wanted = scene.value.empty() ? "" : scene.before.empty() ? *Mode("focus")->Edit(Mode("focus")->NewText(), {EntryKind::kMode, "focus"}, kNewValue) : std::string(kNew);
    Check(There(computer->File("focus")) == !scene.value.empty() && Get(computer->File("focus")) == wanted, name + ": the end: " + Get(computer->File("focus")));
    const std::string base = computer->Notes().entries.count(kFocus) ? computer->Notes().entries.at(kFocus).base : "";
    Check(base == (scene.value.empty() ? kEntryDeleted : Hash(scene.value)), name + ": in step");
  }
  // (A stop before the notes had the name of the new file leaves that one, and nothing else.)
  Strings names = computer->Names();
  std::erase_if(names, [&](const std::string& each) {
    const std::string text = Get(computer->modes + "/" + each);
    return each == "focus.toml" || (each.starts_with(".crescent-tmp-") && (text.empty() || (text != scene.save && text != scene.before)));
  });
  Check(names.empty(), name + ": nothing of the person's is left under a name nobody knows");
}

void TestStops() {
  int stops = 0, moved_back = 0;
  for (const Case& scene : Cases()) {
    for (int at = 0; at < 300; ++at) {
      Computer computer;
      Begin(scene, &computer);
      if (!StopAt(scene, &computer, at)) break;
      ++stops;
      Finish(scene, &computer, scene.name + ", stopped at " + std::to_string(at));
      // The same stop, and the person makes the mode anew with the old text: that is never undone without a question.
      if (!scene.save.empty() || scene.before.empty()) continue;
      Computer second;
      Begin(scene, &second);
      StopAt(scene, &second, at);
      const bool done = scene.value.empty() ? !There(second.File("focus")) : Get(second.File("focus")) == kNew;
      if (!done) continue;
      second.Save("focus", scene.before);
      const Computer::Pass pass = second.Run();
      Check(pass.settled && Get(second.File("focus")) == scene.before && pass.steps.at(kFocus).action != Action::kRemove && pass.steps.at(kFocus).action != Action::kTake, scene.name + ", stopped at " + std::to_string(at) + ": an old text put back stays");
      // Or they move the very file back, from where it was put aside. It has all the marks of one that was never taken away.
      if (!scene.value.empty()) continue;
      Computer third;
      Begin(scene, &third);
      StopAt(scene, &third, at);
      if (There(third.File("focus"))) continue;
      std::string taken;
      for (const std::string& name : third.Names()) taken = third.modes + "/" + name;
      if (taken.empty()) {
        for (const auto& entry : stdfs::directory_iterator(third.root + "/replaced")) taken = entry.path().string();
      }
      stdfs::rename(taken, third.File("focus"));
      ++moved_back;
      const Computer::Pass again = third.Run();
      Check(again.settled && Get(third.File("focus")) == scene.before && again.steps.at(kFocus).action != Action::kRemove, scene.name + ", stopped at " + std::to_string(at) + ": the very file moved back stays");
    }
  }
  Check(stops > 150 && g_asked > 0 && moved_back > 3, "the stops met every case: " + std::to_string(stops) + ", " + std::to_string(g_asked));
}

// A stop while an earlier one of a removal is settled.
void TestStopsTwice() {
  int twice = 0;
  for (const Case& scene : Cases()) {
    if (!scene.value.empty()) continue;
    for (int at = 0; at < 300; at += 8) {
      for (int then = 0; then < 300; then += 5) {
        Computer computer;
        Begin(scene, &computer);
        if (!StopAt(scene, &computer, at)) break;
        if (computer.Notes().intents.empty()) break;  // nothing to settle
        if (!StopAt(scene, &computer, then)) break;
        ++twice;
        Finish(scene, &computer, scene.name + ", stopped at " + std::to_string(at) + " and at " + std::to_string(then));
      }
    }
  }
  Check(twice > 100, "stopped twice: " + std::to_string(twice));
}

// The same stops, and the person writes the name with a capital letter before the next pass. It is no mode then, but the write is settled all the same, and what was theirs is theirs.
void TestStopsAndCapitals() {
  int renamed = 0, swapped = 0;
  for (const Case& scene : Cases()) {
    for (int at = 0; at < 300; ++at) {
      Computer computer;
      Begin(scene, &computer);
      if (!StopAt(scene, &computer, at)) break;
      if (!There(computer.File("focus"))) continue;
      const std::string name = scene.name + ", stopped at " + std::to_string(at) + ", and then a capital letter";
      const std::string before = Get(computer.File("focus"));
      bool beside = false;  // the save, when it is not in place
      for (const std::string& each : computer.Names()) beside |= !scene.save.empty() && each != "focus.toml" && Get(computer.modes + "/" + each) == scene.save;
      computer.Capitals();
      if (!There(computer.File("focus"))) return;  // a disk that tells them apart: focus.toml is gone, as in TestStops
      ++renamed;
      Computer::Pass pass;
      for (int i = 0; i < 3; ++i) pass = computer.Run();
      Check(pass.settled && computer.Notes().intents.empty() && computer.Reason(pass, "focus") == kEntryOtherName, name + ": settled, and the reason is said");
      const Strings names = computer.Names();
      Check(std::count(names.begin(), names.end(), "Focus.toml") == 1 && std::count(names.begin(), names.end(), "focus.toml") == 0, name + ": the name is the person's");
      Check(Get(computer.File("Focus")) == (beside ? scene.save : before), name + ": and so is the text: " + Get(computer.File("Focus")));
      swapped += beside;
    }
  }
  Check(renamed > 0 && swapped > 0, "the capitals met every case: " + std::to_string(renamed) + ", " + std::to_string(swapped));
}

void TestFailures() {
  int failed = 0;
  for (const Case& scene : Cases()) {
    for (const int error : {EIO, ENOSPC}) {
      for (int at = 0; at < 300; ++at) {
        Computer computer;
        Begin(scene, &computer);
        computer.unsaved = true;
        int calls = 0;
        {
          const Faults faults([&](const std::string& op, const std::string& path) {
            SaveOnce(scene, computer, op, path);
            return calls++ == at ? error : 0;
          });
          computer.Run();
        }
        if (calls <= at) break;
        ++failed;
        Finish(scene, &computer, scene.name + ", call " + std::to_string(at) + " fails");
      }
    }
    for (int at = 0; at < 6; ++at) {
      Computer computer;
      Begin(scene, &computer);
      computer.unsaved = true;
      computer.fail_save = computer.saves + at;
      {
        const Faults faults([&](const std::string& op, const std::string& path) {
          SaveOnce(scene, computer, op, path);
          return 0;
        });
        computer.Run();
      }
      computer.fail_save = -1;
      Finish(scene, &computer, scene.name + ", save " + std::to_string(at) + " fails");
    }
  }
  Check(failed > 200, "every call failed once: " + std::to_string(failed));
}

// The notes know a file that goes, and nothing else may have an intent without a new text.
void TestNotes() {
  EntryNotes notes;
  notes.id = std::string(32, 'a');
  notes.config_folder = "/c";
  EntryIntent intent;
  intent.from = Hash("x");
  intent.temp = ".crescent-tmp-0123456789abcdef";
  intent.entries[kFocus] = kEntryDeleted;
  intent.folder = "/c";
  notes.intents["modes/focus.toml"] = intent;
  EntryNotes back;
  Check(ReadEntryNotes(WriteEntryNotes(notes), &back) == EntryNotesRead::kOk && back == notes, "written and read back");
  Strings left;
  BindEntryNotes(&back, "v", "d", "/other", &left);
  Check(left == Strings{"/c/modes/.crescent-tmp-0123456789abcdef"} && back.intents.empty(), "what is left in another config folder is named by its whole path");
  EntryNotes bad = notes;
  bad.intents["modes/focus.toml"].entries[kFocus] = Hash("y");
  Check(ReadEntryNotes(WriteEntryNotes(bad), &back) == EntryNotesRead::kDamaged, "a file that goes takes its entry with it");
  bad = notes;
  bad.intents.clear();
  bad.intents["rules.toml"] = intent;
  bad.intents["rules.toml"].entries = {{"cfg.rule.a", kEntryDeleted}};
  Check(ReadEntryNotes(WriteEntryNotes(bad), &back) == EntryNotesRead::kDamaged, "and no other file goes");
}

}  // namespace

int main() {
  const fs::FaultHook flushed = [](const std::string& op, const std::string&) { return op == "fsync" ? fs::kFlushedForTesting : 0; };
  TestAdapter();
  TestRandomFiles();
  {
    const fs::ScopedFaults faults(&flushed);
    TestReading();
    TestOtherName();
    TestWriting();
    TestNotes();
  }
  TestStops();
  TestStopsTwice();
  TestStopsAndCapitals();
  TestFailures();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
