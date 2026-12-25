// Copyright 2026 Crescent Authors. MIT License.
// Tests for live-folders.toml and a Live Folder's answer (live_folders_map.h): the entry's keys and limits (each table is checked on its own while the others apply), the two
// shapes a program may print and every kind of bad item, an empty list against a failure, the retry and failure-mark rules, the sentence a failure shows, what an answer does
// to a folder (the plan), local/live-folders.toml laid over the shared file, the liveFolders part of config-status.json, and that the shipped default parses and declares nothing.
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/entry_id.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/live_folders_map.h"
#include "native/core/config/program_queue.h"
#include "native/core/config/program_rules.h"
#include "native/core/config/loader.h"
#include "native/core/config/places.h"
#include "native/core/config/reset.h"
#include "native/core/config/templates.h"
#include "native/core/config/toml.h"

using namespace crescent::config;

namespace {

int g_checks = 0, g_failures = 0;
const char* g_section = "";

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] %s\n", g_section, what.c_str());
  }
}
void CheckEq(const std::string& got, const std::string& want, const std::string& what) { Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\""); }

Value ParseOrDie(const std::string& text) {
  ParseResult result = Parse(text);
  if (!result.ok) {
    std::fprintf(stderr, "test document does not parse: %s\n", result.error.message.c_str());
    ++g_failures;
  }
  return result.value;
}

LiveFoldersResolved Resolve(const std::string& text, const CommandContext* context = nullptr) { return ResolveLiveFolders(ParseOrDie(text), context); }

std::string Joined(const std::vector<std::string>& lines) {
  std::string out;
  for (const std::string& line : lines) out += (out.empty() ? "" : " | ") + line;
  return out;
}

std::string Ids(const LiveFoldersResolved& r) {
  std::string out;
  for (const LiveFolderEntry& entry : r.entries) out += (out.empty() ? "" : " ") + entry.id;
  return out;
}

// The entry that follows `[live.x]` with these lines.
std::string Table(const std::string& lines) { return "[live.x]\n" + lines; }
const std::string kGood = "name = \"Review\"\nspace = \"Work\"\nrun = [\"scripts/prs\"]\n";

// One table, which must be refused with exactly this one warning and leave no entry.
void Refused(const std::string& lines, const std::string& warning, const std::string& what) {
  const LiveFoldersResolved r = Resolve(Table(lines));
  Check(r.entries.empty(), what + ": no entry is kept (" + Ids(r) + ")");
  Check(r.warnings.size() == 1 && r.warnings[0] == "live.x: " + warning, what + ": warning is \"" + Joined(r.warnings) + "\", want \"live.x: " + warning + "\"");
}

// A table that reads cleanly with no warning.
const LiveFolderEntry* Clean(const LiveFoldersResolved& r, const std::string& what) {
  Check(r.warnings.empty(), what + ": no warning, got \"" + Joined(r.warnings) + "\"");
  Check(r.entries.size() == 1, what + ": one entry, got " + std::to_string(r.entries.size()));
  return r.entries.empty() ? nullptr : &r.entries[0];
}

// ---- The entry ----

void Entry() {
  g_section = "entry";
  const LiveFoldersResolved r = Resolve("[live.review]\nname = \"Review\"\nspace = \"Work\"\nrun = [\"scripts/prs-to-review\"]\n");
  const LiveFolderEntry* e = Clean(r, "the smallest table");
  if (e == nullptr) return;
  CheckEq(e->id, "review", "the id");
  CheckEq(e->name, "Review", "the name");
  CheckEq(e->space, "Work", "the space");
  CheckEq(e->profile, "", "no profile: every Profile");
  Check(e->argv == std::vector<std::string>({"scripts/prs-to-review"}), "the program");
  Check(e->every_seconds == 30 * 60 && e->every_seconds == kDefaultLiveEverySeconds, "every is 30 minutes unless said");
  Check(e->max_items == 25 && e->max_items == kDefaultLiveItems, "25 items unless said");
  Check(!e->local_only && !e->inert, "scripts/ is not local to this computer and not waiting");

  const LiveFoldersResolved full = Resolve("[live.review]\nname = \"  Review  \"\nspace = \" Work \"\nprofile = \"Personal\"\nrun = [\"scripts/prs\", \"--mine\", \"two words\"]\nevery = \"10m\"\nmax_items = 8\n");
  const LiveFolderEntry* f = Clean(full, "every key");
  if (f == nullptr) return;
  CheckEq(f->name, "Review", "a name is trimmed");
  CheckEq(f->space, "Work", "a space is trimmed");
  CheckEq(f->profile, "Personal", "the profile");
  Check(f->argv == std::vector<std::string>({"scripts/prs", "--mine", "two words"}), "arguments are kept as written");
  Check(f->every_seconds == 600, "every = 10m");
  Check(f->max_items == 8, "max_items = 8");

  // The file's order, and a table that is wrong beside tables that are not.
  const LiveFoldersResolved many = Resolve("[live.b]\nname = \"B\"\nspace = \"Work\"\nrun = [\"scripts/b\"]\n[live.bad]\nname = \"\"\n[live.a]\nname = \"A\"\nspace = \"Work\"\nrun = [\"scripts/a\"]\n");
  CheckEq(Ids(many), "b a", "the others still apply, in the file's order");
  Check(many.warnings.size() == 1, "one warning for the bad one: " + Joined(many.warnings));
  Check(many.Find("a") != nullptr && many.Find("a")->name == "A" && many.Find("bad") == nullptr && many.Find("") == nullptr, "Find");

  // An empty file, and a file with no live table.
  Check(Resolve("").entries.empty() && Resolve("").warnings.empty(), "an empty file declares nothing");
  Check(ResolveLiveFolders(Value()).warnings.empty(), "a value that is not a table declares nothing");
}

void IdRules() {
  g_section = "ids";
  for (const char* id : {"a", "0", "review", "my-prs", "my_prs", "a1-b2_c3"}) {
    Check(Resolve(std::string("[live.") + id + "]\n" + kGood).entries.size() == 1, std::string(id) + " is an id");
  }
  const std::string long_id = std::string(48, 'a');
  Check(Resolve("[live." + long_id + "]\n" + kGood).entries.size() == 1, "48 bytes is the longest id");
  const LiveFoldersResolved too_long = Resolve("[live." + long_id + "a]\n" + kGood);
  Check(too_long.entries.empty() && too_long.warnings.size() == 1, "49 bytes is too long: " + Joined(too_long.warnings));
  CheckEq(Joined(Resolve("[live.\"My PRs\"]\n" + kGood).warnings),
          "live.My PRs: an id has a-z, 0-9, _ and - only, starts with a letter or a digit, and is at most 48 bytes", "an id with capitals and a space");
  Check(Resolve("[live.\"-a\"]\n" + kGood).entries.empty(), "an id cannot start with -");
  Check(Resolve("[live.\"\"]\n" + kGood).entries.empty(), "an id is not empty");
  Check(Resolve("[live.\"a.b\"]\n" + kGood).entries.empty(), "an id has no dot");
  CheckEq(Joined(Resolve("live = 3\n").warnings), "live must be a table of folders, such as [live.review]", "live is not a table");
  CheckEq(Joined(Resolve("[live]\nreview = 3\n").warnings), "live.review: must be a table, such as [live.review]", "an entry is not a table");
  CheckEq(Joined(Resolve("[other]\nx = 1\n" + Table(kGood)).warnings), "unknown key \"other\"; live-folders.toml has [live.<id>] tables only", "another top-level table");
  Check(Resolve("[other]\nx = 1\n" + Table(kGood)).entries.size() == 1, "...and the folders beside it still apply");
}

void Keys() {
  g_section = "keys";
  Refused(kGood + "colour = \"red\"\n", "unknown key \"colour\"; use name, space, profile, run, every, max_items and secrets", "an unknown key");
  Refused(kGood + "evry = \"10m\"\n", "unknown key \"evry\"; use name, space, profile, run, every, max_items and secrets", "a misspelled key loses nothing quietly");
  Refused(kGood + "secrets = [\"a\"]\n", "secrets: item 1 is not a secret's name (A-Z, 0-9 and _, at most 64, not starting with a digit); write the name here and the value in Settings > Advanced > Secrets", "a name in lower case");
  const LiveFoldersResolved secret = Resolve(Table(kGood + "secrets = [\"A\"]\n"));
  Check(Clean(secret, "secrets") != nullptr && secret.entries[0].secrets == std::vector<std::string>({"A"}), "the names its program gets");
  Refused("space = \"Work\"\nrun = [\"scripts/prs\"]\n", "needs a name, the folder's name: name = \"Review\"", "no name");
  Refused("name = 3\nspace = \"Work\"\nrun = [\"scripts/prs\"]\n", "name must be text in quotes", "a name that is not text");
  Refused("name = \"  \"\nspace = \"Work\"\nrun = [\"scripts/prs\"]\n", "name is empty", "a blank name");
  Refused("name = \"a\\nb\"\nspace = \"Work\"\nrun = [\"scripts/prs\"]\n", "name has a line break or another control character", "a name with a line break");
  Refused("name = \"Review\"\nrun = [\"scripts/prs\"]\n", "needs a space, the name of a Space: space = \"Work\"", "no space");
  Refused("name = \"Review\"\nspace = [\"Work\"]\nrun = [\"scripts/prs\"]\n", "space must be text in quotes", "a space that is not text");
  Refused("name = \"Review\"\nspace = \"\"\nrun = [\"scripts/prs\"]\n", "space is empty", "an empty space");
  Refused("name = \"Review\"\nspace = \"Work\"\nprofile = \"\"\nrun = [\"scripts/prs\"]\n", "profile is empty", "an empty profile (leave it out)");
  Refused("name = \"Review\"\nspace = \"Work\"\nprofile = 1\nrun = [\"scripts/prs\"]\n", "profile must be text in quotes", "a profile that is not text");
  Refused("name = \"Review\"\nspace = \"Work\"\n", "needs run, the program to run: run = [\"scripts/prs-to-review\"]", "no run");
}

void Names() {
  g_section = "names";
  const std::string name200(200, 'n');
  const std::string name201(201, 'n');
  const LiveFoldersResolved ok = Resolve("[live.x]\nname = \"" + name200 + "\"\nspace = \"Work\"\nrun = [\"scripts/prs\"]\n");
  Check(ok.entries.size() == 1 && ok.entries[0].name == name200, "a name of 200 bytes");
  Refused("name = \"" + name201 + "\"\nspace = \"Work\"\nrun = [\"scripts/prs\"]\n", "name is longer than 200 bytes", "201 bytes");
  // Two bytes each: 100 characters fill the 200 bytes.
  std::string accents;
  for (int i = 0; i < 100; ++i) accents += "\xC3\xA9";
  Check(Resolve("[live.x]\nname = \"" + accents + "\"\nspace = \"Work\"\nrun = [\"scripts/prs\"]\n").entries.size() == 1, "100 two-byte characters are 200 bytes");
  Refused("name = \"" + accents + "\xC3\xA9\"\nspace = \"Work\"\nrun = [\"scripts/prs\"]\n", "name is longer than 200 bytes", "101 two-byte characters");
  const std::string space768(768, 's');
  Check(Resolve("[live.x]\nname = \"N\"\nspace = \"" + space768 + "\"\nrun = [\"scripts/prs\"]\n").entries.size() == 1, "a space of 768 bytes");
  Refused("name = \"N\"\nspace = \"" + space768 + "s\"\nrun = [\"scripts/prs\"]\n", "space is longer than 768 bytes", "769 bytes");
}

void Every() {
  g_section = "every";
  const auto every = [](const std::string& text) { return Resolve(Table(kGood + "every = " + text + "\n")); };
  const auto seconds = [&](const std::string& text) {
    const LiveFoldersResolved r = every(text);
    return r.entries.size() == 1 && r.warnings.empty() ? r.entries[0].every_seconds : int64_t{-1};
  };
  Check(seconds("\"5m\"") == 300, "5m is the shortest");
  Check(seconds("\"300s\"") == 300, "300s is 5m");
  Check(seconds("\"24h\"") == 86400, "24h is the longest");
  Check(seconds("\"1d\"") == 86400, "1d is 24h");
  Check(seconds("\"1440m\"") == 86400, "1440m is 24h");
  Check(seconds("\"90m\"") == 5400, "90m");
  Check(seconds("\"2h\"") == 7200, "2h");
  const std::string range = "every must be from 5m to 24h";
  for (const char* text : {"\"4m\"", "\"299s\"", "\"0s\"", "\"25h\"", "\"1441m\"", "\"2d\"", "\"1w\""}) {
    const LiveFoldersResolved r = every(text);
    Check(r.entries.empty() && r.warnings.size() == 1 && r.warnings[0] == "live.x: " + range, std::string(text) + " is out of range: " + Joined(r.warnings));
  }
  const std::string words = "every must be a length of time in quotes, such as \"10m\" or \"2h\" (s, m, h, d or w after a whole number)";
  for (const char* text : {"\"soon\"", "\"10\"", "\"1.5h\"", "\"1h30m\"", "\"-5m\"", "\"10 min\"", "\"\""}) {
    const LiveFoldersResolved r = every(text);
    Check(r.entries.empty() && r.warnings.size() == 1 && r.warnings[0] == "live.x: " + words, std::string(text) + " is not a length of time: " + Joined(r.warnings));
  }
  Refused(kGood + "every = 10\n", "every must be a length of time in quotes, such as \"10m\" or \"2h\"", "a number in place of text");
  Refused(kGood + "every = true\n", "every must be a length of time in quotes, such as \"10m\" or \"2h\"", "a flag in place of text");
}

void MaxItems() {
  g_section = "max_items";
  const auto count = [](const std::string& text) {
    const LiveFoldersResolved r = Resolve(Table(kGood + "max_items = " + text + "\n"));
    return r.entries.size() == 1 && r.warnings.empty() ? static_cast<int>(r.entries[0].max_items) : -1;
  };
  Check(count("1") == 1, "1 is the least");
  Check(count("50") == 50, "50 is the most");
  Check(count("25") == 25, "25");
  const std::string range = "max_items must be a whole number from 1 to 50";
  for (const char* text : {"0", "51", "-1", "100", "2.5", "\"5\"", "true", "[5]"}) {
    const LiveFoldersResolved r = Resolve(Table(kGood + "max_items = " + text + "\n"));
    Check(r.entries.empty() && r.warnings.size() == 1 && r.warnings[0] == "live.x: " + range, std::string(text) + " is refused: " + Joined(r.warnings));
  }
}

void Run() {
  g_section = "run";
  const auto run = [](const std::string& list, const CommandContext* context = nullptr) {
    return Resolve("[live.x]\nname = \"N\"\nspace = \"Work\"\nrun = " + list + "\n", context);
  };
  Check(run("[\"scripts/prs\"]").entries.size() == 1, "scripts/<name>");
  Check(run("[\"~/bin/prs\"]").entries.size() == 1, "~/...");
  const LiveFoldersResolved absolute = run("[\"/usr/local/bin/prs\", \"-v\"]");
  Check(absolute.entries.size() == 1 && absolute.warnings.empty() && absolute.entries[0].local_only, "a full path works on this computer only");
  const LiveFoldersResolved waiting = run("[\"{path:finance}/prs\"]");
  Check(waiting.entries.size() == 1 && waiting.warnings.empty() && waiting.entries[0].inert && waiting.entries[0].inert_code == kInertNoPath, "a place this computer lacks waits, with no warning");
  CommandContext checking;
  checking.check_places = true;
  const LiveFoldersResolved warned = run("[\"{path:finance}/prs\"]", &checking);
  Check(warned.entries.size() == 1 && warned.entries[0].inert && warned.warnings.size() == 1 && warned.warnings[0].starts_with("live.x: "), "when places are checked it is a warning too: " + Joined(warned.warnings));
  CommandContext placed;
  placed.paths = {{"finance", "/srv/finance"}};
  const LiveFoldersResolved found = run("[\"{path:finance}/prs\"]", &placed);
  Check(found.entries.size() == 1 && !found.entries[0].inert && found.warnings.empty(), "a place this computer has is not waiting");
  if (found.entries.size() == 1) {
    const LiveFolderEntry& entry = found.entries[0];
    Check(entry.argv == std::vector<std::string>{"{path:finance}/prs"} && entry.place == "/srv/finance/prs", "the program stays as written, with its place beside it: " + entry.place);
    Check(LiveRunArguments(entry) == std::vector<std::string>{"/srv/finance/prs"}, "the place is what is started");
  }
  placed.home = "/home/ada";
  placed.paths = {{"finance", "~/Books/prs"}};
  const LiveFoldersResolved alone = run("[\"{path:finance}\", \"{\", \"-v\"]", &placed);
  const LiveFoldersResolved whole = run("[\"{path:finance}\", \"-v\"]", &placed);
  Check(alone.entries.empty(), "a placeholder is for the program alone");
  Check(whole.entries.size() == 1 && LiveRunArguments(whole.entries[0]) == std::vector<std::string>({"/home/ada/Books/prs", "-v"}), "a place in the home folder, that is the program itself");
  Check(waiting.entries.size() == 1 && waiting.entries[0].place.empty() && LiveRunArguments(waiting.entries[0]) == waiting.entries[0].argv, "a place this computer lacks has no path");
  const LiveFoldersResolved plain = run("[\"scripts/prs\", \"-v\"]", &placed);
  Check(plain.entries.size() == 1 && plain.entries[0].place.empty() && LiveRunArguments(plain.entries[0]) == plain.entries[0].argv, "another program is started as it is written");
  placed.paths = {{"finance", "relative/prs"}};
  Check(run("[\"{path:finance}\"]", &placed).entries.empty(), "a place that is no full path is not used");

  Refused("name = \"N\"\nspace = \"Work\"\nrun = \"scripts/prs\"\n", "run must be a list of arguments in quotes, such as [\"scripts/prs-to-review\"]", "run is text");
  Refused("name = \"N\"\nspace = \"Work\"\nrun = []\n", "run needs a program", "run is empty");
  Refused("name = \"N\"\nspace = \"Work\"\nrun = [\"scripts/prs\", 3]\n", "run must be a list of arguments in quotes", "an argument that is not text");
  Refused("name = \"N\"\nspace = \"Work\"\nrun = [\"prs\"]\n", kBareProgramMessage, "a bare program name");
  Refused("name = \"N\"\nspace = \"Work\"\nrun = [\"scripts/prs\", \"{query}\"]\n", "{query} is not a placeholder here; the arguments of run are plain text", "a placeholder in an argument");
  Refused("name = \"N\"\nspace = \"Work\"\nrun = [\"scripts/prs\", \"{home}\"]\n", "{home} is not a placeholder here; the arguments of run are plain text", "a folder word in an argument");
  Refused("name = \"N\"\nspace = \"Work\"\nrun = [\"scripts/prs\", \"{nope}\"]\n", "{nope} is not a placeholder", "a word that is no placeholder");
  Refused("name = \"N\"\nspace = \"Work\"\nrun = [\"scripts/../prs\"]\n", "a path cannot contain ..", "a program with ..");
  Refused("name = \"N\"\nspace = \"Work\"\nrun = [\"scripts/p\\nrs\"]\n", "the path has a control character", "a program with a line break inside");
  // The program is trimmed once and the trimmed program is what is read.
  const LiveFoldersResolved padded = run("[\"  scripts/prs  \"]");
  Check(padded.entries.size() == 1 && padded.entries[0].argv[0] == "scripts/prs", "a program with spaces around it is trimmed");
}

void Limits() {
  g_section = "limits";
  std::string text;
  for (size_t i = 0; i < kMaxLiveFolders + 5; ++i) text += "[live.f" + std::to_string(i) + "]\n" + kGood;
  const LiveFoldersResolved r = Resolve(text);
  Check(r.entries.size() == kMaxLiveFolders, "at most 50 folders are read: " + std::to_string(r.entries.size()));
  Check(r.warnings.size() == 5, "one warning for each that is left out: " + std::to_string(r.warnings.size()));
  CheckEq(r.warnings.empty() ? "" : r.warnings[0], "live.f50: more than 50 live folders are read; this one is ignored", "the warning");
  CheckEq(r.entries.empty() ? "" : r.entries.back().id, "f49", "the first 50 are the ones kept");

  std::string bad;
  for (size_t i = 0; i < kMaxLiveFoldersWarnings + 7; ++i) bad += "[live.b" + std::to_string(i) + "]\nname = \"\"\n";
  const LiveFoldersResolved many = Resolve(bad);
  Check(many.entries.empty() && many.warnings.size() == kMaxLiveFoldersWarnings && many.more_warnings == 7, "20 warnings are listed and the rest counted");
}

// ---- local/live-folders.toml ----

void Overlay() {
  g_section = "overlay";
  Check(HasLocalOverlay("live-folders.toml") && OverlayKindKey("live-folders.toml") == "live", "the file has a local twin laid over by [live.<id>]");
  Check(IsKnownFile("live-folders.toml") && IsKnownFile("local/live-folders.toml") == false, "it is a known file and its twin is read through it");
  Check(HasExample("live-folders.toml"), "it has a shipped example");
  const Value shared = ParseOrDie("[live.a]\nname = \"A\"\nspace = \"Work\"\nrun = [\"scripts/a\"]\n[live.b]\nname = \"B\"\nspace = \"Work\"\nrun = [\"scripts/b\"]\n");
  const Value local = ParseOrDie("[live.b]\nname = \"B here\"\nspace = \"Home\"\nrun = [\"/opt/b\"]\n[live.c]\nname = \"C\"\nspace = \"Work\"\nrun = [\"scripts/c\"]\n");
  const OverlayResult merged = OverlayEntries(shared, local, OverlayKindKey("live-folders.toml"));
  const LiveFoldersResolved r = ResolveLiveFolders(merged.merged);
  CheckEq(Ids(r), "a b c", "the shared ids that remain, then the local ones");
  Check(r.Find("b") != nullptr && r.Find("b")->name == "B here" && r.Find("b")->space == "Home" && r.Find("b")->local_only, "a local table replaces the shared one with the same id as a whole");

  // The two read together: the list the browser fills folders from and what `crescent config check` says are one result.
  g_section = "the two files together";
  const CombinedLiveFolders both = CombineLiveFolderFiles(shared, local);
  CheckEq(Ids(both.resolved), "a b c", "the same list");
  Check(both.shared.warnings.empty() && both.local.warnings.empty() && both.resolved.warnings.empty(), "nothing to say");
  const auto file_of = [](const CombinedLiveFolders& combined, std::string_view id) {
    const LiveFolderEntry* entry = combined.resolved.Find(id);
    return entry ? entry->file : std::string("none");
  };
  CheckEq(file_of(both, "a") + " " + file_of(both, "b") + " " + file_of(both, "c"), "live-folders.toml local/live-folders.toml local/live-folders.toml", "each entry says which file declares it");
  const std::vector<ProgramEntry> programs = LiveProgramEntries(both.resolved, std::string(), {});
  Check(programs.size() == 3 && programs[0].file == "live-folders.toml" && programs[1].file == "local/live-folders.toml" && programs[1].program == "/opt/b", "and so does the list of programs");
  const CombinedLiveFolders none = CombineLiveFolderFiles(shared, Value());
  Check(none.resolved == ResolveLiveFolders(shared) && none.local.warnings.empty(), "with no local file it is the shared file alone");

  // Each file says what is wrong with its own tables, also a shared one that is replaced. A local table that is wrong still takes the shared one's place.
  const CombinedLiveFolders wrong = CombineLiveFolderFiles(ParseOrDie("x = 1\n[live.a]\nname = \"\"\n[live.b]\nname = \"B\"\nspace = \"Work\"\nrun = [\"scripts/b\"]\n"),
                                                           ParseOrDie("[lvie.q]\n[live.a]\nname = \"A\"\nspace = \"Work\"\nrun = [\"scripts/a\"]\n[live.b]\nrun = 1\n"));
  CheckEq(Ids(wrong.resolved), "a", "the good local table, and not the shared one that a bad local table replaces");
  Check(wrong.shared.warnings.size() == 2 && wrong.shared.warnings[0].starts_with("unknown key \"x\"") && wrong.shared.warnings[1].starts_with("live.a: "), "the shared file's: " + Joined(wrong.shared.warnings));
  Check(wrong.local.warnings.size() == 2 && wrong.local.warnings[0].starts_with("unknown key \"lvie\"") && wrong.local.warnings[1].starts_with("live.b: "), "the local file's: " + Joined(wrong.local.warnings));

  // The limit is of the two together, and is said by the file that holds the table past it.
  const auto many = [](const std::string& prefix, size_t count) {
    std::string text;
    for (size_t i = 0; i < count; ++i) text += "[live." + prefix + std::to_string(i) + "]\n" + kGood;
    return ParseOrDie(text);
  };
  // A file read alone says what it says without local/, in the order of its tables, also when more is wrong than is shown.
  std::string crowded;
  for (size_t i = 0; i <= kMaxLiveFolders; ++i) crowded += "[live.s" + std::to_string(i) + "]\n" + kGood;
  for (size_t i = 0; i < kMaxLiveFoldersWarnings; ++i) crowded += "[live.bad" + std::to_string(i) + "]\nname = 1\n";
  const LiveFoldersResolved read_alone = ResolveLiveFolders(ParseOrDie(crowded));
  Check(read_alone.warnings.front().starts_with("live.s50: more than 50") && read_alone.more_warnings == 1, "the table past the limit is first: " + Joined(read_alone.warnings));
  const CombinedLiveFolders as_shared = CombineLiveFolderFiles(ParseOrDie(crowded), Value()), as_local = CombineLiveFolderFiles(Value(), ParseOrDie(crowded));
  Check(as_shared.shared.warnings == read_alone.warnings && as_shared.shared.more_warnings == read_alone.more_warnings, "the shared file alone: " + Joined(as_shared.shared.warnings));
  Check(as_local.local.warnings == read_alone.warnings && as_local.local.more_warnings == read_alone.more_warnings, "the local file alone: " + Joined(as_local.local.warnings));
  // The table past the limit keeps its place behind a mistake that comes before it.
  std::string late = "[live.s0]\n" + std::string(kGood) + "[live.bad]\nname = 1\n";
  for (size_t i = 1; i <= kMaxLiveFolders; ++i) late += "[live.s" + std::to_string(i) + "]\n" + kGood;
  const std::vector<std::string> in_order = CombineLiveFolderFiles(ParseOrDie(late), Value()).shared.warnings, in_local = CombineLiveFolderFiles(Value(), ParseOrDie(late)).local.warnings;
  Check(in_order.size() == 2 && in_order.front().starts_with("live.bad") && in_order.back().starts_with("live.s50: ") && in_local == in_order, "in the order of the file: " + Joined(in_order));
  const CombinedLiveFolders over = CombineLiveFolderFiles(many("s", kMaxLiveFolders - 1), many("l", 3));
  Check(over.resolved.entries.size() == kMaxLiveFolders && over.shared.warnings.empty(), "50 in all, and the shared file is told nothing: " + Joined(over.shared.warnings));
  CheckEq(Joined(over.local.warnings), "live.l1: more than 50 live folders are read; this one is ignored | live.l2: more than 50 live folders are read; this one is ignored", "the local file is told of its two");
  const CombinedLiveFolders room = CombineLiveFolderFiles(many("s", kMaxLiveFolders + 1), many("s", 1));
  Check(room.shared.warnings.empty() && Joined(room.local.warnings).starts_with("live.s0: more than 50"), "a replacement comes last, so it is the one with no room: " + Joined(room.local.warnings));
}

// ---- What a program prints ----

std::string Show(const std::vector<LiveItem>& items) {
  std::string out;
  for (const LiveItem& item : items) out += (out.empty() ? "" : " ") + item.url + (item.title.empty() ? "" : " (" + item.title + ")");
  return out;
}

LiveOutput Read(const std::string& text, size_t max_items = 25) { return ReadLiveOutput(text, max_items); }

void Shapes() {
  g_section = "shapes";
  const LiveOutput list = Read("[{\"title\": \"Fix the login page\", \"url\": \"https://github.com/acme/app/pull/812\"}, {\"url\": \"http://example.com/a\"}]");
  Check(list.ok && list.skipped == 0, "a list is an answer: " + list.problem);
  CheckEq(Show(list.items), "https://github.com/acme/app/pull/812 (Fix the login page) http://example.com/a", "a list's items, the title optional");
  const LiveOutput object = Read("{\"items\": [{\"title\": \"T\", \"url\": \"https://example.com/b\"}]}");
  Check(object.ok, "an object with items is an answer: " + object.problem);
  CheckEq(Show(object.items), "https://example.com/b (T)", "the object's items");
  const LiveOutput other_keys = Read("{\"version\": 2, \"items\": [{\"url\": \"https://example.com/b\", \"state\": \"open\", \"n\": 3}], \"note\": \"x\"}");
  Check(other_keys.ok && other_keys.items.size() == 1 && other_keys.skipped == 0, "other keys are ignored, in the object and in an item");
  const LiveOutput comments = Read("// the open ones\n[\n  {\"url\": \"https://example.com/c\"}, // one\n  {\"url\": \"https://example.com/d\",},\n]\n");
  Check(comments.ok && comments.items.size() == 2, "a comment or a trailing comma does no harm: " + comments.problem);
  const LiveOutput bom = Read("\xEF\xBB\xBF[{\"url\": \"https://example.com/e\"}]");
  Check(bom.ok && bom.items.size() == 1, "a byte order mark does no harm: " + bom.problem);
}

void EmptyAndFailure() {
  g_section = "empty and failure";
  for (const char* text : {"[]", "{\"items\": []}", "  [ ]  \n"}) {
    const LiveOutput r = Read(text);
    Check(r.ok && r.items.empty() && r.skipped == 0 && r.problem.empty(), std::string("an empty list is an answer, the folder empties: ") + text + ": " + r.problem);
  }
  // Everything below is a failure: the folder keeps what it has.
  for (const char* text : {"", "   \n", "\n\n"}) {
    const LiveOutput r = Read(text);
    // Nothing printed parses as an empty table, which has no items: not an answer.
    Check(!r.ok && r.items.empty(), std::string("nothing printed is a failure: \"") + text + "\"");
  }
  const std::string not_items = "printed JSON that is not a list of items";
  for (const char* text : {"{}", "{\"items\": 3}", "{\"items\": {\"url\": \"https://a.example\"}}", "{\"item\": []}", "{\"urls\": [\"https://a.example\"]}"}) {
    const LiveOutput r = Read(text);
    Check(!r.ok && r.problem == not_items, std::string(text) + " is not a list of items: " + r.problem);
  }
  for (const char* text : {"null", "42", "\"https://a.example\"", "true"}) {
    const LiveOutput r = Read(text);
    Check(!r.ok && !r.problem.empty(), std::string(text) + " is not an answer: " + r.problem);
  }
  const LiveOutput text = Read("Fetching pull requests...\n[]");
  Check(!text.ok && text.problem.starts_with("printed text that is not JSON (line 1, column "), "text before the list is not JSON: " + text.problem);
  const LiveOutput cut = Read("[{\"url\": \"https://example.com/a\"},");
  Check(!cut.ok && cut.problem.starts_with("printed text that is not JSON (line "), "a list that stops short is not JSON: " + cut.problem);
  const LiveOutput twice = Read("[] []");
  Check(!twice.ok && twice.problem.starts_with("printed text that is not JSON"), "two lists are not one answer: " + twice.problem);
  const LiveOutput bad_utf8 = Read("[{\"url\": \"https://example.com/\xFF\"}]");
  Check(!bad_utf8.ok, "bytes that are not UTF-8 are not an answer");
}

void BadItems() {
  g_section = "bad items";
  const auto one = [](const std::string& item) { return Read("[" + item + "]"); };
  const auto dropped = [&](const std::string& item, const std::string& what) {
    const LiveOutput r = one(item);
    Check(r.ok && r.items.empty() && r.skipped == 1, what + ": dropped and counted (items " + std::to_string(r.items.size()) + ", skipped " + std::to_string(r.skipped) + ", " + r.problem + ")");
  };
  dropped("3", "a number");
  dropped("\"https://example.com/a\"", "an address as text");
  dropped("null", "null");
  dropped("[\"https://example.com/a\"]", "a list");
  dropped("{}", "an item with nothing");
  dropped("{\"title\": \"T\"}", "no url");
  dropped("{\"url\": 3}", "a url that is a number");
  dropped("{\"url\": null}", "a url that is null");
  dropped("{\"url\": [\"https://example.com/\"]}", "a url that is a list");
  dropped("{\"url\": \"\"}", "an empty url");
  dropped("{\"url\": \"   \"}", "a blank url");
  dropped("{\"url\": \"example.com/a\"}", "an address with no scheme");
  dropped("{\"url\": \"//example.com/a\"}", "an address with no scheme but slashes");
  dropped("{\"url\": \"ftp://example.com/a\"}", "ftp");
  dropped("{\"url\": \"file:///etc/hosts\"}", "file");
  dropped("{\"url\": \"javascript:alert(1)\"}", "javascript");
  dropped("{\"url\": \"data:text/html,hi\"}", "data");
  dropped("{\"url\": \"chrome://settings\"}", "chrome");
  dropped("{\"url\": \"crescent://newtab\"}", "crescent");
  dropped("{\"url\": \"https://\"}", "no host");
  dropped("{\"url\": \"https:///path\"}", "no host before a path");
  dropped("{\"url\": \"https://?q=1\"}", "no host before a query");
  dropped("{\"url\": \"https://user@example.com/a\"}", "a user name");
  dropped("{\"url\": \"https://user:secret@example.com/a\"}", "a user name and a password");
  dropped("{\"url\": \"https://:secret@example.com/a\"}", "a password only");
  dropped("{\"url\": \"https://example.com/a b\"}", "a space inside");
  dropped("{\"url\": \"https://example.com/a\\tb\"}", "a tab inside");
  dropped("{\"url\": \"https://example.com/a\\nb\"}", "a line break inside");
  dropped("{\"url\": \"https://example.com/a\\u007fb\"}", "a delete character inside");
  // Only the item is dropped: its neighbours are read.
  const LiveOutput mixed = Read("[{\"url\": \"https://example.com/1\"}, 3, {\"title\": \"no url\"}, {\"url\": \"https://example.com/2\"}, {\"url\": \"ftp://x\"}]");
  Check(mixed.ok && mixed.items.size() == 2 && mixed.skipped == 3, "three bad items among two good: " + std::to_string(mixed.items.size()) + " kept, " + std::to_string(mixed.skipped) + " skipped");
  CheckEq(Show(mixed.items), "https://example.com/1 https://example.com/2", "the good ones in the program's order");
  // Not bad, so not counted: the text around an address, a scheme in capitals, the at sign after the host, an address that came before.
  const LiveOutput fine = Read("[{\"url\": \"  https://example.com/a  \"}, {\"url\": \"HTTPS://Example.com/B\"}, {\"url\": \"https://example.com/a?mail=a@b.c\"}, {\"url\": \"https://example.com/p#at@x\"}]");
  Check(fine.ok && fine.items.size() == 4 && fine.skipped == 0, "four good addresses: " + std::to_string(fine.items.size()) + " kept, " + std::to_string(fine.skipped) + " skipped");
  CheckEq(fine.items.empty() ? "" : fine.items[0].url, "https://example.com/a", "an address is trimmed");
  CheckEq(fine.items.size() > 1 ? fine.items[1].url : "", "HTTPS://Example.com/B", "the rest of the address is kept as it was written");
}

void AddressLimit() {
  g_section = "address limit";
  const std::string prefix = "https://example.com/";
  const std::string at_limit = prefix + std::string(kMaxLiveItemUrlBytes - prefix.size(), 'a');
  const std::string over = at_limit + "a";
  Check(at_limit.size() == 2048, "the test's address is 2,048 bytes");
  const LiveOutput ok = Read("[{\"url\": \"" + at_limit + "\"}]");
  Check(ok.ok && ok.items.size() == 1 && ok.skipped == 0, "2,048 bytes is allowed");
  const LiveOutput no = Read("[{\"url\": \"" + over + "\"}]");
  Check(no.ok && no.items.empty() && no.skipped == 1, "2,049 bytes is dropped and counted");
  Check(IsLiveItemUrl(at_limit) && !IsLiveItemUrl(over), "IsLiveItemUrl says the same");
  std::string kept;
  Check(IsLiveItemUrl("  http://a.example/x\n", &kept) && kept == "http://a.example/x", "the kept address is the trimmed one");
  Check(!IsLiveItemUrl("  "), "blank");
  // The padding around an address is not counted: the address is.
  const LiveOutput padded = Read("[{\"url\": \"   " + at_limit + "   \"}]");
  Check(padded.ok && padded.items.size() == 1, "white space around a 2,048-byte address is not counted");
}

void Titles() {
  g_section = "titles";
  const auto title = [](const std::string& json_text) {
    const LiveOutput r = Read("[{\"title\": " + json_text + ", \"url\": \"https://example.com/a\"}]");
    return r.ok && r.items.size() == 1 && r.skipped == 0 ? r.items[0].title : std::string("<failed>");
  };
  CheckEq(title("\"Fix the login page\""), "Fix the login page", "a title");
  CheckEq(title("\"  spaced   out  \""), "spaced out", "white space runs are one space, the ends are trimmed");
  CheckEq(title("\"two\\nlines\\tand\\rmore\""), "two lines and more", "line breaks and tabs become spaces");
  CheckEq(title("\"\""), "", "an empty title is none");
  CheckEq(title("\"   \""), "", "a blank title is none");
  CheckEq(title("3"), "", "a title that is a number is ignored, the item stays");
  CheckEq(title("null"), "", "a title that is null is ignored, the item stays");
  CheckEq(title("[\"x\"]"), "", "a title that is a list is ignored, the item stays");
  CheckEq(title("\"caf\xC3\xA9 \xE2\x9C\x93\""), "caf\xC3\xA9 \xE2\x9C\x93", "other languages and symbols are kept");
  CheckEq(title("\"a\\u0085b\""), "", "a title with a C1 control is none");
  CheckEq(title("\"a\\u2028b\""), "", "a title with a line separator is none");
  CheckEq(title("\"a\\u202eb\""), "", "a title with a bidirectional control is none");
  const std::string at_limit(kMaxLiveItemTitleBytes, 't');
  CheckEq(title("\"" + at_limit + "\""), at_limit, "300 bytes are kept");
  CheckEq(title("\"" + at_limit + "t\""), at_limit, "301 bytes are cut to 300");
  CheckEq(title("\"" + std::string(5000, 't') + "\""), at_limit, "a long title is cut to 300");
  // A cut never splits a character: 299 bytes and then a two-byte character leaves 299.
  const std::string short_cut = std::string(299, 't') + "\xC3\xA9";
  CheckEq(title("\"" + short_cut + "\""), std::string(299, 't'), "a character that would pass 300 bytes is left out whole");
  const std::string exact = std::string(298, 't') + "\xC3\xA9";
  CheckEq(title("\"" + exact + "\""), exact, "a character that ends at 300 bytes stays");
  // A cut that ends on a space: the space goes.
  CheckEq(title("\"" + std::string(299, 't') + " tail\""), std::string(299, 't'), "a cut that ends on a space is trimmed");
}

void Counting() {
  g_section = "counting";
  const auto items = [](size_t max_items, const std::string& text) { return Read(text, max_items); };
  std::string many = "[";
  for (int i = 0; i < 60; ++i) many += std::string(i > 0 ? "," : "") + "{\"url\": \"https://example.com/" + std::to_string(i) + "\"}";
  many += "]";
  const LiveOutput capped = items(25, many);
  Check(capped.ok && capped.items.size() == 25 && capped.items[0].url == "https://example.com/0" && capped.items[24].url == "https://example.com/24", "the first 25 in the program's order");
  Check(items(1, many).items.size() == 1 && items(50, many).items.size() == 50 && items(100, many).items.size() == 60, "the cap is the entry's max_items");
  // A repeated address: the first one wins, and it is not a bad item.
  const LiveOutput twice = items(25, "[{\"title\": \"first\", \"url\": \"https://example.com/a\"}, {\"title\": \"second\", \"url\": \"https://example.com/a\"}, {\"url\": \"https://example.com/b\"}]");
  Check(twice.ok && twice.items.size() == 2 && twice.skipped == 0, "a repeated address is one item and is not counted");
  CheckEq(Show(twice.items), "https://example.com/a (first) https://example.com/b", "the first one wins");
  // A repeat does not take a place of the cap.
  const LiveOutput cap_with_repeat = items(2, "[{\"url\": \"https://example.com/a\"}, {\"url\": \"https://example.com/a\"}, {\"url\": \"https://example.com/b\"}, {\"url\": \"https://example.com/c\"}]");
  CheckEq(Show(cap_with_repeat.items), "https://example.com/a https://example.com/b", "a repeated address does not use a place");
  // Bad items do not use a place either.
  const LiveOutput cap_with_bad = items(2, "[3, {\"url\": \"ftp://x\"}, {\"url\": \"https://example.com/a\"}, {\"url\": \"https://example.com/b\"}, {\"url\": \"https://example.com/c\"}]");
  CheckEq(Show(cap_with_bad.items), "https://example.com/a https://example.com/b", "a bad item does not use a place");
  Check(cap_with_bad.skipped == 2, "and it is counted");
  // The answer's size: 256 KiB is the most; one byte more is not read (the runner stops there, and this is the same limit for a caller that read more).
  std::string big = "[{\"url\": \"https://example.com/a\"}";
  while (big.size() < kMaxLiveOutputBytes - 1) big += " ";
  big.resize(kMaxLiveOutputBytes - 1);
  big += "]";
  Check(big.size() == kMaxLiveOutputBytes && Read(big).ok, "exactly 256 KiB is read");
  big.insert(big.size() - 1, " ");
  Check(big.size() == kMaxLiveOutputBytes + 1 && !Read(big).ok, "one byte more is not");
  Check(Read(big).problem.starts_with("printed text that is not JSON"), "and it says so: " + Read(big).problem);
}

// ---- The words ----

void Retry() {
  g_section = "retry";
  const int64_t m = 60;
  Check(LiveRetrySeconds(0, 30 * m) == 5 * m, "the first failure: 5 minutes");
  Check(LiveRetrySeconds(1, 30 * m) == 10 * m, "the second: 10 minutes");
  Check(LiveRetrySeconds(2, 30 * m) == 20 * m, "the third: 20 minutes");
  Check(LiveRetrySeconds(3, 30 * m) == 30 * m, "the fourth: every");
  Check(LiveRetrySeconds(50, 30 * m) == 30 * m, "and after: every");
  Check(LiveRetrySeconds(0, 5 * m) == 5 * m && LiveRetrySeconds(1, 5 * m) == 5 * m && LiveRetrySeconds(2, 5 * m) == 5 * m, "never longer than every (5m)");
  Check(LiveRetrySeconds(1, 8 * m) == 8 * m && LiveRetrySeconds(0, 8 * m) == 5 * m, "never longer than every (8m)");
  Check(LiveRetrySeconds(2, 15 * m) == 15 * m, "never longer than every (15m)");
  Check(LiveRetrySeconds(2, 24 * 60 * m) == 20 * m && LiveRetrySeconds(3, 24 * 60 * m) == 24 * 60 * m, "a day: the same three, then a day");
  Check(LiveRetrySeconds(-1, 30 * m) == 30 * m, "a count below zero is every");
}

void Mark() {
  g_section = "mark";
  Check(!ShowsLiveFailureMark(true, 0) && !ShowsLiveFailureMark(false, 0), "no failure, no mark");
  Check(ShowsLiveFailureMark(false, 1), "the first failure of a folder that never loaded");
  Check(!ShowsLiveFailureMark(true, 1), "the first failure of a folder that has loaded: no mark");
  Check(!ShowsLiveFailureMark(true, 2), "the second: still none");
  Check(ShowsLiveFailureMark(true, 3), "the third in a row");
  Check(ShowsLiveFailureMark(true, 9) && ShowsLiveFailureMark(false, 9), "and every one after");
  Check(!ShowsLiveFailureMark(false, -1), "a count below zero is no failure");
}

void FailureText() {
  g_section = "failure text";
  LiveFailure f;
  f.folder = "Review";
  f.program = "scripts/prs-to-review";
  f.what = "exited with 1";
  f.at = "10:42";
  f.updated = "09:10";
  CheckEq(LiveFailureText(f), "Review: scripts/prs-to-review exited with 1 at 10:42. Last updated 09:10.", "the sentence of the design");
  f.updated.clear();
  CheckEq(LiveFailureText(f), "Review: scripts/prs-to-review exited with 1 at 10:42.", "a folder that never loaded has no second sentence");
  f.what = "timed out";
  f.updated = "yesterday 18:00";
  CheckEq(LiveFailureText(f), "Review: scripts/prs-to-review timed out at 10:42. Last updated yesterday 18:00.", "a timeout");
  f.what = "printed text that is not JSON (line 1, column 1: unexpected F)";
  CheckEq(LiveFailureText(f), "Review: scripts/prs-to-review printed text that is not JSON (line 1, column 1: unexpected F) at 10:42. Last updated yesterday 18:00.", "an answer that is not JSON");
  f.started = false;
  f.what = "Run my programs is off (Settings > Advanced)";
  CheckEq(LiveFailureText(f), "Review: Run my programs is off (Settings > Advanced). Last updated yesterday 18:00.", "a program that never started says why and not when");
  f.program.clear();
  f.updated.clear();
  f.what = "no Space named Work in this Profile";
  CheckEq(LiveFailureText(f), "Review: no Space named Work in this Profile.", "no program and no update");
}

// ---- What an answer does to a folder ----

std::string Ident(const std::string& url) { return "id:" + url; }

LiveItem Item(const std::string& url, const std::string& title = "") {
  LiveItem item;
  item.url = url;
  item.title = title;
  return item;
}

LiveStoredItem Stored(const std::string& url, const std::string& title = "", const std::string& identity = "") {
  LiveStoredItem item;
  item.url = url;
  item.title = title;
  item.identity = identity.empty() ? Ident(url) : identity;
  return item;
}

std::string Urls(const std::vector<LiveStoredItem>& items) {
  std::string out;
  for (const LiveStoredItem& item : items) out += (out.empty() ? "" : " ") + item.url;
  return out;
}

std::string JoinedIds(const std::vector<std::string>& ids) {
  std::string out;
  for (const std::string& id : ids) out += (out.empty() ? "" : " ") + id;
  return out;
}

void Plan() {
  g_section = "plan";
  const std::set<std::string> none;
  // A first answer: everything is new.
  LivePlan p = PlanLiveAnswer({}, {Item("https://a", "A"), Item("https://b", "B")}, none, Ident);
  CheckEq(Urls(p.items), "https://a https://b", "the first answer fills the folder");
  CheckEq(Urls(p.added), "https://a https://b", "all of it is new");
  Check(p.removed.empty() && p.retitled.empty() && p.own == 0, "nothing removed, retitled or left out");
  CheckEq(p.items[0].identity, "id:https://a", "a new item takes the identity the caller gives");

  // An item added and one removed.
  p = PlanLiveAnswer({Stored("https://a", "A"), Stored("https://b", "B")}, {Item("https://b", "B"), Item("https://c", "C")}, none, Ident);
  CheckEq(Urls(p.items), "https://b https://c", "the folder holds the answer, in the program's order");
  CheckEq(Urls(p.added), "https://c", "c is new");
  CheckEq(JoinedIds(p.removed), "id:https://a", "a goes");
  Check(p.retitled.empty(), "b's title is the same");

  // The same answer again changes nothing.
  p = PlanLiveAnswer({Stored("https://a", "A"), Stored("https://b", "B")}, {Item("https://a", "A"), Item("https://b", "B")}, none, Ident);
  Check(p.added.empty() && p.removed.empty() && p.retitled.empty() && p.items.size() == 2, "the same answer is no change");

  // An empty answer empties the folder.
  p = PlanLiveAnswer({Stored("https://a"), Stored("https://b")}, {}, none, Ident);
  Check(p.items.empty() && p.added.empty() && p.removed.size() == 2, "an empty list removes every item");

  // The order is the program's.
  p = PlanLiveAnswer({Stored("https://a"), Stored("https://b"), Stored("https://c")}, {Item("https://c"), Item("https://a"), Item("https://b")}, none, Ident);
  CheckEq(Urls(p.items), "https://c https://a https://b", "a new order is kept");
  Check(p.added.empty() && p.removed.empty(), "and is no add or remove");

  // A stored item keeps its identity, whatever the identity function says now.
  p = PlanLiveAnswer({Stored("https://a", "A", "old-identity")}, {Item("https://a", "A")}, none, [](const std::string&) { return std::string("new-identity"); });
  CheckEq(p.items.empty() ? "" : p.items[0].identity, "old-identity", "a stored item keeps its identity");
  Check(p.added.empty() && p.removed.empty(), "so it is no add or remove");

  // A title change: the item is retitled, not added.
  p = PlanLiveAnswer({Stored("https://a", "Old")}, {Item("https://a", "New")}, none, Ident);
  Check(p.added.empty() && p.removed.empty() && p.retitled.size() == 1 && p.retitled[0].title == "New" && p.retitled[0].identity == "id:https://a", "a new title is a retitle");
  CheckEq(p.items.empty() ? "" : p.items[0].title, "New", "and the folder holds the new title");
  p = PlanLiveAnswer({Stored("https://a", "Old")}, {Item("https://a", "")}, none, Ident);
  Check(p.retitled.size() == 1 && p.retitled[0].title.empty(), "a title the program stops giving is a retitle to none");

  // The person's own pins: a new item with an address they hold is left out, and counted.
  p = PlanLiveAnswer({}, {Item("https://own"), Item("https://new")}, {"https://own"}, Ident);
  CheckEq(Urls(p.items), "https://new", "an address the person's own pin holds is not added");
  Check(p.own == 1 && p.added.size() == 1, "and it is counted");
  // ...but a stored item is never taken away because of one.
  p = PlanLiveAnswer({Stored("https://own")}, {Item("https://own")}, {"https://own"}, Ident);
  Check(p.items.size() == 1 && p.removed.empty() && p.added.empty() && p.own == 0, "an item already stored stays");

  // A tab or pin of the person's elsewhere holds the identity: the address is theirs, new or stored.
  p = PlanLiveAnswer({}, {Item("https://held"), Item("https://new")}, none, Ident, {"id:https://held"});
  CheckEq(Urls(p.items), "https://new", "an address the person holds elsewhere is not added");
  CheckEq(Urls(p.added), "https://new", "and is not new");
  Check(p.own == 1 && JoinedIds(p.held) == "id:https://held", "it is counted and told");
  p = PlanLiveAnswer({Stored("https://held", "Old"), Stored("https://other")}, {Item("https://held", "New"), Item("https://other")}, none, Ident, {"id:https://held"});
  CheckEq(Urls(p.items), "https://held https://other", "a stored item the person holds elsewhere stays stored");
  Check(p.added.empty() && p.retitled.empty() && JoinedIds(p.held) == "id:https://held", "and is not added or retitled");
  Check(p.removed.empty(), "and nothing is removed for it");
  // The stored identity is the one that counts, not the one the address would make now.
  // Two answers and a third, as they go with a folder that has a new id: `Ident` would now give the address another identity than the stored one.
  const std::vector<LiveStoredItem> moved = {Stored("https://a", "A", "old-identity")};
  p = PlanLiveAnswer(moved, {Item("https://a", "A")}, none, Ident, {"old-identity"});
  Check(p.added.empty() && p.items == moved && JoinedIds(p.held) == "old-identity", "a stored item is held by its stored identity");
  std::vector<std::string> closed = LiveClosedAfter({}, p);
  CheckEq(JoinedIds(closed), "old-identity", "and is closed from then on");
  p = PlanLiveAnswer(p.items, {Item("https://a", "A")}, none, Ident, {"old-identity"});
  Check(p.added.empty() && p.items == moved, "the second answer adds nothing");
  closed = LiveClosedAfter(closed, p);
  CheckEq(JoinedIds(closed), "old-identity", "and it is closed once");
  // The person removes their copy: the address is still not added, and no window is given it.
  p = PlanLiveAnswer(p.items, {Item("https://a", "A")}, none, Ident);
  Check(p.added.empty() && p.removed.empty() && p.items == moved, "nor does the third, after the person removed their copy");
  closed = LiveClosedAfter(closed, p);
  Check(JoinedIds(closed) == "old-identity" && LiveItemsNotClosed(p.items, closed).empty(), "which no window is given");

  // The same for an unpin (closed at once) and the tab then closed, so that nothing is held at the answers.
  closed = {"old-identity"};
  p = PlanLiveAnswer(moved, {Item("https://a", "A")}, none, Ident, {"old-identity"});
  closed = LiveClosedAfter(closed, p);
  for (const char* run : {"first", "second"}) {
    p = PlanLiveAnswer(p.items, {Item("https://a", "A")}, none, Ident);
    closed = LiveClosedAfter(closed, p);
    Check(p.added.empty() && p.items == moved && JoinedIds(closed) == "old-identity", std::string("unpinned and its tab closed: the ") + run + " answer after adds nothing");
  }

  // What the program no longer lists is forgotten, held or not, and only a stored item is ever closed.
  p = PlanLiveAnswer(moved, {}, none, Ident, {"old-identity"});
  Check(p.items.empty() && LiveClosedAfter({"old-identity"}, p).empty(), "a held item that left the list is pruned");
  p = PlanLiveAnswer({}, {Item("https://held")}, none, Ident, {"id:https://held"});
  Check(p.items.empty() && LiveClosedAfter({}, p).empty(), "an address the folder never held is not stored or closed");

  // A repeat inside an answer: the first wins.
  p = PlanLiveAnswer({}, {Item("https://a", "first"), Item("https://a", "second")}, none, Ident);
  Check(p.items.size() == 1 && p.items[0].title == "first" && p.added.size() == 1, "the first item with an address wins");
  // Two addresses that take one identity: the first wins.
  p = PlanLiveAnswer({}, {Item("https://a"), Item("https://b")}, none, [](const std::string&) { return std::string("same"); });
  Check(p.items.size() == 1 && p.added.size() == 1 && p.items[0].url == "https://a", "the first item with an identity wins");

  // A stored item with no address (a record from before) is never matched, and goes.
  p = PlanLiveAnswer({Stored("", "x", "legacy")}, {Item("https://a")}, none, Ident);
  Check(p.removed.size() == 1 && p.removed[0] == "legacy" && p.added.size() == 1, "a stored item with no address is removed");

  // An item the person closed is still stored, so the same answer never brings it back.
  p = PlanLiveAnswer({Stored("https://closed", "Closed")}, {Item("https://closed", "Closed"), Item("https://x")}, none, Ident);
  CheckEq(Urls(p.added), "https://x", "a closed item is not added again");
}

// ---- config-status.json ----

void Status() {
  g_section = "status";
  StatusDocument document;
  document.folder = "/cfg/crescent";
  document.folder_exists = true;
  Check(BuildStatusJson(document).find("liveFolders") == std::string::npos, "no live folders: the key is left out");
  LiveFolderStatus a;
  a.id = "review";
  a.last_run = "2026-12-15T10:42:00Z";
  a.last_ok = "2026-12-15T09:10:00Z";
  a.items = 12;
  a.skipped = 2;
  LiveFolderStatus b;
  b.id = "mine";
  b.profile = "Personal \"p\"";
  b.problem = "no Space named Work in this Profile";
  document.live_folders = {a, b};
  const std::string json = BuildStatusJson(document);
  Check(json.find(",\n  \"liveFolders\": [\n    {\"id\": \"review\", \"lastRun\": \"2026-12-15T10:42:00Z\", \"lastOk\": \"2026-12-15T09:10:00Z\", \"items\": 12, \"skipped\": 2},\n") !=
            std::string::npos,
        "one item for each folder: " + json);
  Check(json.find("{\"id\": \"mine\", \"profile\": \"Personal \\\"p\\\"\", \"items\": 0, \"skipped\": 0, \"problem\": \"no Space named Work in this Profile\"}\n  ]") != std::string::npos,
        "a folder that never ran leaves out lastRun and lastOk, and a problem and a profile are escaped: " + json);
  Check(json.ends_with("}\n  ]\n}\n"), "the array closes inside the document");
  ProgramEntry program;
  program.kind = "live_folder";
  program.id = "review";
  program.file = "live-folders.toml";
  program.program = "scripts/prs-to-review";
  document.programs = {program};
  const std::string both = BuildStatusJson(document);
  Check(both.find("\"programs\"") < both.find("\"liveFolders\"") && both.find("\"kind\": \"live_folder\"") != std::string::npos, "programs come first and carry the kind live_folder");
  Check(BuildLiveFoldersJson({}) == "[]", "no folders is an empty array");
}

// ---- When a folder runs ----

constexpr int64_t kMinute = 60 * 1000;

void Schedule() {
  g_section = "schedule";
  const int64_t every = 30 * kMinute;
  const int64_t t0 = 1'000'000;
  LiveSchedule s;
  Check(BeginLiveSchedule(s, false, t0, every), "a folder that never ran is due");
  Check(!BeginLiveSchedule(s, false, t0 + every, every) && !BeginLiveSchedule(s, true, t0 + every, every), "one run at a time, also when forced");
  // The run takes 30 seconds: the next one is counted from when it started.
  EndLiveSchedule(s, true, t0 + 30 * 1000, every);
  Check(!BeginLiveSchedule(s, false, t0 + every - 1, every), "not due before `every` after the start");
  Check(BeginLiveSchedule(s, false, t0 + every, every), "due `every` after the start, however long the run took");
  // Retries: 5, 10 and 20 minutes after the start of the run that failed, then `every`.
  int64_t start = t0 + every;
  for (const int64_t wait : {5 * kMinute, 10 * kMinute, 20 * kMinute, 30 * kMinute, 30 * kMinute}) {
    EndLiveSchedule(s, false, start + 30 * 1000, every);
    Check(!BeginLiveSchedule(s, false, start + wait - 1, every), "a retry is not early: " + std::to_string(wait / kMinute));
    Check(BeginLiveSchedule(s, false, start + wait, every), "a retry is counted from the start: " + std::to_string(wait / kMinute));
    start += wait;
  }
  Check(s.failures == 5, "the failures in a row are counted");
  EndLiveSchedule(s, true, start, every);
  Check(s.failures == 0, "a success forgets them");
  // A folder of five minutes is never made to wait longer than that.
  LiveSchedule quick;
  BeginLiveSchedule(quick, false, t0, 5 * kMinute);
  EndLiveSchedule(quick, false, t0, 5 * kMinute);
  Check(BeginLiveSchedule(quick, false, t0 + 5 * kMinute, 5 * kMinute), "a first retry of five minutes");
  EndLiveSchedule(quick, false, t0 + 5 * kMinute, 5 * kMinute);
  Check(BeginLiveSchedule(quick, false, t0 + 10 * kMinute, 5 * kMinute), "and no longer than `every` after that");
  // An abandoned run leaves no trace: the folder is due as it was.
  LiveSchedule dropped;
  BeginLiveSchedule(dropped, false, t0, every);
  AbandonLiveSchedule(dropped);
  Check(BeginLiveSchedule(dropped, false, t0 + 1, every), "a first run that was abandoned is due again at once");
  EndLiveSchedule(dropped, true, t0 + 2, every);
  Check(BeginLiveSchedule(dropped, true, t0 + 3, every), "forced");
  AbandonLiveSchedule(dropped);
  Check(!BeginLiveSchedule(dropped, false, t0 + 4, every) && BeginLiveSchedule(dropped, false, t0 + 1 + every, every), "an abandoned forced run keeps the earlier times");
  EndLiveSchedule(dropped, true, t0 + 1 + every, every);
  AbandonLiveSchedule(dropped);
  Check(!BeginLiveSchedule(dropped, false, t0 + 2 + every, every), "abandoning a folder that is not running changes nothing");
  // A change of `every` while a retry waits does not move the retry; a shorter `every` than the wait ends it sooner.
  LiveSchedule waiting;
  BeginLiveSchedule(waiting, false, t0, every);
  EndLiveSchedule(waiting, false, t0, every);
  Check(!BeginLiveSchedule(waiting, false, t0 + 5 * kMinute - 1, 2 * every) && BeginLiveSchedule(waiting, false, t0 + 5 * kMinute, 2 * every), "a longer `every` leaves the retry");
  EndLiveSchedule(waiting, false, t0 + 5 * kMinute, every);
  Check(BeginLiveSchedule(waiting, false, t0 + 10 * kMinute, 5 * kMinute), "a shorter `every` than the wait ends it sooner");
  EndLiveSchedule(waiting, true, t0 + 10 * kMinute, every);
  Check(!BeginLiveSchedule(waiting, false, t0 + 10 * kMinute + every - 1, every), "a success goes back to `every`");
  // Due at once, also over a run that is abandoned afterwards.
  MakeLiveScheduleDue(dropped);
  Check(BeginLiveSchedule(dropped, false, t0 + 3 + every, every), "made due");
  EndLiveSchedule(dropped, true, t0 + 4 + every, every);
  Check(BeginLiveSchedule(dropped, true, t0 + 5 + every, every), "forced again");
  MakeLiveScheduleDue(dropped);
  AbandonLiveSchedule(dropped);
  Check(BeginLiveSchedule(dropped, false, t0 + 6 + every, every), "made due while running, then abandoned: still due");
}

void RunInput() {
  g_section = "run input";
  LiveFolderEntry entry;
  entry.id = "a";
  entry.name = "A";
  entry.space = "Work";
  entry.argv = {"scripts/a", "--all"};
  const std::string first = LiveRunInput(entry);
  LiveSchedule s;
  Check(!SetLiveScheduleInput(s, first), "the first input is not a change");
  BeginLiveSchedule(s, false, 1000, 60'000);
  EndLiveSchedule(s, false, 1000, 60'000);
  Check(!SetLiveScheduleInput(s, first) && s.failures == 1 && !BeginLiveSchedule(s, false, 1001, 60'000), "the same input changes nothing");
  LiveFolderEntry renamed = entry;
  renamed.name = "B";
  renamed.every_seconds = 600;
  Check(LiveRunInput(renamed) == first, "the name and `every` do not change what is run");
  std::vector<LiveFolderEntry> changes(8, entry);
  changes[0].argv = {"scripts/a --all"};
  changes[1].space = "Home";
  changes[2].profile = "Personal";
  changes[3].max_items = 3;
  changes[4].inert = true;
  changes[5].secrets = {"A"};
  changes[6].file = kLocalLiveFoldersFileName;
  changes[7].place = "/srv/finance/a";
  std::set<std::string> inputs{first};
  for (const LiveFolderEntry& change : changes) inputs.insert(LiveRunInput(change));
  Check(inputs.size() == 9, "the program, its arguments, the Space, the Profile, the count, a missing place, where the place is, the secrets and the file that declares it do");
  Check(SetLiveScheduleInput(s, LiveRunInput(changes[0])) && s.failures == 0 && BeginLiveSchedule(s, false, 1002, 60'000), "a changed input is due at once, with no failures");
}

void NotMade() {
  g_section = "not made";
  Check(LiveRunWasNotMade(kProgramsSwitchMessage, false), "a refusal because the switch is off is not a run");
  Check(LiveRunWasNotMade(kProgramsPlatformMessage, false), "nor one because of the system");
  Check(LiveRunWasNotMade("cancelled", false) && LiveRunWasNotMade("", true), "nor a cancelled one");
  Check(LiveRunWasNotMade("the browser is quitting", false), "nor one the quit dropped");
  Check(LiveRunWasNotMade(kTooManyRefreshesMessage, false), "nor one the full queue refused");
  Check(!LiveRunWasNotMade("", false) && !LiveRunWasNotMade("it is writable by others", false), "a run, and a program that is refused, are");
}

void Closed() {
  g_section = "closed";
  const std::vector<LiveStoredItem> stored = {{"1", "https://a.example/", "A"}, {"2", "https://b.example/", "B"}, {"3", "https://c.example/", "C"}};
  const std::vector<LiveStoredItem> open = LiveItemsNotClosed(stored, {"2", "9"});
  Check(open.size() == 2 && open[0].identity == "1" && open[1].identity == "3", "a window is not given what the person closed");
  Check(LiveItemsNotClosed(stored, {}).size() == 3, "with nothing closed, all of them");
  Check(Joined(KeepListedClosed({"9", "3", "2"}, stored)) == Joined({"3", "2"}), "what the answer no longer lists is forgotten");
  Check(KeepListedClosed({"1"}, {}).empty(), "an empty answer forgets everything");
}

void Programs() {
  g_section = "programs";
  LiveFoldersResolved file = Resolve("[live.a]\nname = \"A\"\nspace = \"Work\"\nrun = [\"scripts/a\"]\n[live.b]\nname = \"B\"\nspace = \"Work\"\nrun = [\"scripts/b\"]\n");
  Check(file.entries.size() == 2, "two entries");
  if (file.entries.size() != 2) return;
  file.entries[1].inert = true;
  file.entries[1].status = "choose a folder for `x` on this computer";
  const std::vector<ProgramEntry> on = LiveProgramEntries(file, ProgramStartRefusal(Os::kMac, true), {{"a", "/tmp/config/scripts/a"}});
  Check(on.size() == 2 && on[0].kind == "live_folder" && on[0].id == "a" && on[0].file == "live-folders.toml" && on[0].program == "scripts/a", "the entry as `programs` lists it");
  Check(on.size() == 2 && on[0].skipped.empty() && on[0].resolved == "/tmp/config/scripts/a" && on[1].resolved.empty(), "it runs, and its path is told where known");
  Check(on.size() == 2 && on[1].skipped == file.entries[1].status, "an entry that waits says why");
  const std::vector<ProgramEntry> off = LiveProgramEntries(file, ProgramStartRefusal(Os::kMac, false), {});
  Check(off.size() == 2 && off[0].skipped == kProgramsSwitchMessage, "the switch is off");
  const std::vector<ProgramEntry> windows = LiveProgramEntries(file, ProgramStartRefusal(Os::kWindows, true), {});
  Check(windows.size() == 2 && windows[0].skipped == kProgramsPlatformMessage, "on Windows programs do not run, whatever the switch says");
}

// ---- The shipped default ----

std::string ReadAll(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void Shipped(const std::string& path) {
  g_section = "shipped";
  const std::string text = ReadAll(path);
  Check(!text.empty(), "the shipped default is there");
  const ParseResult parsed = Parse(text);
  Check(parsed.ok, "the shipped default parses: " + parsed.error.message);
  const LiveFoldersResolved r = ResolveLiveFolders(parsed.value);
  Check(r.entries.empty() && r.warnings.empty(), "it declares nothing and has nothing to say: " + Joined(r.warnings));
  Check(text.find("Copyright 2026 Crescent Authors. MIT License.") != std::string::npos, "it has the licence line");
  Check(text.find("gh search prs") != std::string::npos && text.find("--json title,url") != std::string::npos, "it shows the gh example");
  // Every line of it is a comment or empty: nothing is active.
  std::istringstream lines(text);
  std::string line;
  bool all_comments = true;
  while (std::getline(lines, line)) all_comments = all_comments && (line.empty() || line[0] == '#');
  Check(all_comments, "every line is a comment or empty");
  // The commented example, uncommented, is a good table.
  const LiveFoldersResolved example = Resolve("[live.review]\nname = \"Review\"\nspace = \"Work\"\nrun = [\"scripts/prs-to-review\"]\nevery = \"10m\"\n");
  Check(example.entries.size() == 1 && example.warnings.empty(), "the example in the file is a good table");
  // The person's copy reads too, and explains the file.
  const std::string mine = UserExample("live-folders.toml", text);
  Check(ParseFile("live-folders.toml", mine).ok, "the person's copy parses");
}

}  // namespace

int main(int argc, char** argv) {
  Entry();
  IdRules();
  Keys();
  Names();
  Every();
  MaxItems();
  Run();
  Limits();
  Overlay();
  Shapes();
  EmptyAndFailure();
  BadItems();
  AddressLimit();
  Titles();
  Counting();
  Retry();
  Mark();
  FailureText();
  Plan();
  Status();
  Schedule();
  RunInput();
  NotMade();
  Closed();
  Programs();
  if (argc > 1) Shipped(argv[1]);
  std::printf("config live folders: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
