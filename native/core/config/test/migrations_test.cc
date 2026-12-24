// Copyright 2026 Crescent Authors. MIT License.
// Tests for Copy example, Reset and migrations (reset.h, migrations.h): the file table, backup names, the line diff, reading a migration, the order and the
// new-install rule, what a migration does to a file, each kind of edit with comments kept, and that running twice gives the same bytes. No file is written; the
// browser's config_reset_smoke does that. The arguments are the shipped migrations folder and chromium/crescent/BUILD.gn, which must list what the folder holds.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "native/core/config/jsonc.h"
#include "native/core/config/loader.h"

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

void CheckText(const std::string& got, const std::string& want, const std::string& what) {
  Check(got == want, what);
  if (got != want) std::fprintf(stderr, "    got:  %s\n    want: %s\n", got.c_str(), want.c_str());
}

bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

void TestTable() {
  g_section = "table";
  Check(kExampleFileCount == 8, "eight files have an example");
  for (const char* name : {"settings.toml", "links.toml", "commands.jsonc", "menus.toml", "live-folders.toml", "rules.toml", "downloads.toml", "layout.toml"}) {
    Check(HasExample(name), std::string(name) + " is one of the files with an example");
  }
  for (const char* name : kExampleFiles) {
    Check(HasExample(name), std::string(name) + " has an example");
    Check(IsKnownFile(name), std::string(name) + " is a file Crescent reads");
  }
  for (const char* name : {"keybindings.toml", "hooks", "hooks/README", "settings.toml.bak", "../settings.toml", ""}) {
    Check(!HasExample(name), std::string("no example: ") + name);
  }
}

void TestBackupNames() {
  g_section = "backup";
  CheckText(BackupName("settings.toml", 1733000000, 0), "settings.toml.bak.1733000000", "the first name");
  CheckText(BackupName("settings.toml", 1733000000, 1), "settings.toml.bak.1733000000-1", "a collision");
  CheckText(BackupName("links.toml", 5, 12), "links.toml.bak.5-12", "a later one");
  for (int attempt : {0, 1, kMaxBackupAttempts - 1}) {
    Check(IsBackupName("links.toml", BackupName("links.toml", 1733000000, attempt)), "its own name " + std::to_string(attempt));
  }
  for (const char* other : {"links.toml.bak.---", "links.toml.bak.-", "links.toml.bak.", "links.toml.bak", "links.toml.bak.5-", "links.toml.bak.5-0",
                            "links.toml.bak.05", "links.toml.bak.5-01", "links.toml.bak.-5", "links.toml.bak.+5", "links.toml.bak.5-1000", "links.toml.bak.5-1-2",
                            "links.toml.bak.5.1", "links.toml.bak.99999999999999999999", "settings.toml.bak.5"}) {
    Check(!IsBackupName("links.toml", other), std::string("not a name a backup gets: ") + other);
  }
  std::vector<std::string> taken = {"a.toml.bak.9", "a.toml.bak.9-1"};
  std::vector<std::string> tried;
  auto create = [&](const std::string& name) {
    tried.push_back(name);
    for (const std::string& t : taken) {
      if (t == name) return CreateOutcome::kExists;
    }
    taken.push_back(name);
    return CreateOutcome::kCreated;
  };
  std::optional<std::string> name = CreateBackup("a.toml", 9, create);
  Check(name == std::optional<std::string>("a.toml.bak.9-2") && tried.size() == 3, "the first free name, trying each taken one once");
  name = CreateBackup("a.toml", 9, create);
  Check(name == std::optional<std::string>("a.toml.bak.9-3"), "a second backup in the same second gets the next number");
  int failures = 0;
  Check(!CreateBackup("a.toml", 9, [&](const std::string&) { ++failures; return CreateOutcome::kFailed; }) && failures == 1,
        "a real failure stops at once");
  int all = 0;
  Check(!CreateBackup("a.toml", 9, [&](const std::string&) { ++all; return CreateOutcome::kExists; }) && all == kMaxBackupAttempts,
        "every name taken: none, after a bounded number of tries");
}

void TestDiff() {
  g_section = "diff";
  LineDiff d = DiffLines("", "", "a", "b");
  Check(d.text.empty() && d.added == 0 && d.removed == 0, "two empty files");
  d = DiffLines("x = 1\n", "x = 1\n", "a", "b");
  Check(d.text.empty() && d.added == 0 && d.removed == 0, "identical");
  d = DiffLines("", "one\ntwo\n", "old", "new");
  CheckText(d.text, "--- old\n+++ new\n@@ -0,0 +1,2 @@\n+one\n+two\n", "insertions into an empty file");
  Check(d.added == 2 && d.removed == 0, "two added");
  d = DiffLines("one\ntwo\n", "", "old", "new");
  CheckText(d.text, "--- old\n+++ new\n@@ -1,2 +0,0 @@\n-one\n-two\n", "deletions to an empty file");
  d = DiffLines("a\nb\nc\nd\ne\nf\ng\nh\ni\n", "a\nb\nc\nd\nX\nf\ng\nh\ni\n", "old", "new");
  CheckText(d.text, "--- old\n+++ new\n@@ -2,7 +2,7 @@\n b\n c\n d\n-e\n+X\n f\n g\n h\n", "one line changed, three lines of context");
  Check(d.added == 1 && d.removed == 1, "counts");
  CheckText(DiffSummary(d), "1 line removed, 1 line added", "the summary");
  d = DiffLines("a\nb\n", "a\nnew\nb\n", "o", "n");
  CheckText(d.text, "--- o\n+++ n\n@@ -1,2 +1,3 @@\n a\n+new\n b\n", "an insertion in the middle");
  d = DiffLines("a\ngone\nb\n", "a\nb\n", "o", "n");
  CheckText(d.text, "--- o\n+++ n\n@@ -1,3 +1,2 @@\n a\n-gone\n b\n", "a deletion in the middle");
  CheckText(DiffSummary(d), "1 line removed, 0 lines added", "plural");
  // two changes far apart are two hunks; close together, one
  std::string before, after;
  for (int i = 1; i <= 30; ++i) before += std::to_string(i) + "\n";
  for (int i = 1; i <= 30; ++i) after += (i == 3 || i == 20 ? "x" : std::to_string(i)) + "\n";
  d = DiffLines(before, after, "o", "n");
  Check(Has(d.text, "@@ -1,6 +1,6 @@") && Has(d.text, "@@ -17,7 +17,7 @@"), "two hunks with their positions");
  d = DiffLines("a\nb\nc\nd\ne\nf\ng\nh\ni\n", "a\nb\nc\nd\nX\nf\ng\nh\ni\n", "old", "new", kMaxDiffLines, /*whole=*/true);
  Check(d.text == "--- old\n+++ new\n@@ -1,9 +1,9 @@\n a\n b\n c\n d\n-e\n+X\n f\n g\n h\n i\n", "a whole diff has every line");
  d = DiffLines("a\r\nb\r\n", "a\nb\n", "o", "n");
  Check(Has(d.text, "only the line endings") && d.added == 0 && d.removed == 0, "line endings alone are said, not shown as every line");
  d = DiffLines("a", "a\n", "o", "n");
  Check(Has(d.text, "only the line endings"), "the final newline alone");
  // the cap
  std::string big;
  for (int i = 0; i < 1000; ++i) big += "line " + std::to_string(i) + "\n";
  d = DiffLines("", big, "o", "n");
  size_t lines = 0;
  for (char c : d.text) lines += c == '\n';
  Check(lines == kMaxDiffLines + 1 && d.added == 1000, "400 lines and the note; the counts are of everything");
  Check(d.hidden_lines == 1000 + 3 - kMaxDiffLines && Has(d.text, "\xE2\x80\xA6 603 more lines\n"), "the note says how many are not shown");
  // far too large for the table: still correct, shown as all removed and all added
  std::string left, right;
  for (int i = 0; i < 5000; ++i) {
    left += "l" + std::to_string(i) + "\n";
    right += "r" + std::to_string(i) + "\n";
  }
  d = DiffLines("same\n" + left, "same\n" + right, "o", "n");
  Check(d.added == 5000 && d.removed == 5000, "a very large change is counted");
}

void TestUserExample() {
  g_section = "user example";
  const std::string shipped = "# Copyright\n#\n# Crescent's shipped defaults for links.toml.\n# Do not edit it.\n\n# docs\n# a = 1\n";
  const std::string head =
      "# Your own links.toml for Crescent Browser. Edit it freely: Crescent reads it on top of its own defaults, and updates keep your changes.\n"
      "# Settings > Advanced > Reset links.toml\xE2\x80\xA6 puts Crescent's example back, keeping this file as a backup first.\n";
  CheckText(UserExample("links.toml", shipped), head + "\n# docs\n# a = 1\n", "the header is replaced, from its first blank line on as shipped");
  CheckText(UserExample("links.toml", UserExample("links.toml", shipped)), UserExample("links.toml", shipped), "the person's copy has no shipped header");
  CheckText(UserExample("commands.jsonc", "// Crescent's shipped defaults for commands.jsonc.\r\n\r\n{}\r\n"),
            "// Your own commands.jsonc for Crescent Browser. Edit it freely: Crescent reads it on top of its own defaults, and updates keep your changes.\r\n"
            "// Settings > Advanced > Reset commands.jsonc\xE2\x80\xA6 puts Crescent's example back, keeping this file as a backup first.\r\n\r\n{}\r\n",
            "JSONC comments, CRLF kept");
  for (const char* other : {"", "# a note\n\nx = 1\n", "# Crescent's shipped defaults for links.toml.\nx = 1\n\n", "# Crescent's shipped defaults for links.toml.\n",
                            "x = 1\n# Crescent's shipped defaults for links.toml.\n\n", "# Crescent's shipped defaults for settings.toml.\n\n"}) {
    CheckText(UserExample("links.toml", other), other, "no recognisable header: as it is");
  }
}

void TestSha() {
  g_section = "sha256";
  CheckText(Sha256Hex(""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "empty");
  CheckText(Sha256Hex("abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "abc");
  CheckText(Sha256Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"), "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
            "two blocks");
  CheckText(Sha256Hex(std::string(1000000, 'a')), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0", "a million");
}

const char kFull[] =
    "file = \"settings.toml\"\n"
    "[[rename]]\n"
    "from = \"appearance.mode\"\n"
    "to = \"appearance.colour_mode\"\n"
    "[[remove]]\n"
    "key = \"sidebar.old_switch\"\n"
    "[[revalue]]\n"
    "key = \"appearance.mode\"\n"
    "from = \"spectrum\"\n"
    "to = \"prism\"\n";

void TestFileNames() {
  g_section = "file names";
  std::string id;
  Check(ParseMigrationFileName("20270102030405-new-mode.toml", &id) && id == "20270102030405-new-mode", "a good name");
  Check(ParseMigrationFileName("20280229235959-leap_day.toml", &id), "a leap day");
  for (const char* bad : {"2027010203040-x.toml", "20271302030405-x.toml", "20270230000000-x.toml", "20270101240000-x.toml", "20270101006000-x.toml",
                          "20270101000060-x.toml", "2027010100000a-x.toml", "20270101000000.toml", "20270101000000-.toml", "20270101000000-X.toml",
                          "20270101000000-a b.toml", "20270101000000-x.txt", "README", "19690101000000-x.toml", "x-20270101000000.toml"}) {
    Check(!ParseMigrationFileName(bad, &id), std::string("refused: ") + bad);
  }
}

void TestParser() {
  g_section = "parser";
  ParsedMigration m = ParseMigration("20270101000000-a", kFull);
  Check(m.ok && m.error.empty() && m.migration.file == "settings.toml" && m.migration.edits.size() == 3, "every part reads");
  Check(m.migration.edits[0].kind == MigrationEdit::Kind::kRename && m.migration.edits[1].kind == MigrationEdit::Kind::kRevalue &&
            m.migration.edits[2].kind == MigrationEdit::Kind::kRemove,
        "renames, then revalues, then removes");
  const std::string hash(64, 'a');
  m = ParseMigration("20270101000000-a", "file = \"commands.jsonc\"\nstock = [\"" + hash + "\"]\n");
  Check(m.ok && m.migration.stock == std::vector<std::string>{hash} && m.migration.edits.empty(), "a stock-only migration of commands.jsonc");
  auto refused = [](const std::string& text, const std::string& why, const std::string& what) {
    const ParsedMigration p = ParseMigration("20270101000000-a", text);
    Check(!p.ok && Has(p.error, why), what + " (" + p.error + ")");
  };
  refused("file = \"settings.toml\n", "line 1", "not TOML");
  refused("stock = []\n", "no file", "no file");
  refused("file = \"keybindings.toml\"\nstock = [\"" + hash + "\"]\n", "not a file", "a file with no example");
  refused("file = \"../x\"\nstock = [\"" + hash + "\"]\n", "not a file", "a path");
  refused("file = \"settings.toml\"\nrun = \"rm\"\n", "not file, stock", "an unknown key");
  refused("file = \"settings.toml\"\n[[rename]]\nfrom = \"a\"\nto = \"b\"\nwhen = 1\n", "[[rename]]", "an unknown key in an entry");
  refused("file = \"settings.toml\"\n[[rename]]\nfrom = \"a\"\n", "[[rename]]", "a rename without to");
  refused("file = \"settings.toml\"\n[[remove]]\nkey = \"a..b\"\n", "[[remove]]", "an empty part");
  refused("file = \"settings.toml\"\n[[remove]]\nkey = \"a b\"\n", "[[remove]]", "a key with a space");
  refused("file = \"settings.toml\"\n[[revalue]]\nkey = \"a\"\nfrom = [1]\nto = 2\n", "[[revalue]]", "a list is not a value to rename");
  refused("file = \"settings.toml\"\nremove = 3\n", "[[remove]]", "remove is not a list");
  refused("file = \"settings.toml\"\nstock = [\"ABC\"]\n", "SHA-256", "a bad hash");
  refused("file = \"settings.toml\"\nstock = \"" + hash + "\"\n", "not a list", "stock is not a list");
  refused("file = \"settings.toml\"\n", "changes nothing", "nothing to do");
  refused("file = \"commands.jsonc\"\n[[remove]]\nkey = \"commands\"\n", "can only be replaced", "an edit of commands.jsonc");
  refused("file = \"commands.jsonc\"\nstock = [\"" + hash + "\"]\n[[rename]]\nfrom = \"a\"\nto = \"b\"\n", "can only be replaced", "even beside stock");
  refused("file = \"links.toml\"\n[[remove]]\nkey = \"route.profile\"\n", "[[route]]", "the entries of links.toml cannot be edited");
  for (const char* edit : {"[[revalue]]\nkey = \"rule.demo.peek\"\nfrom = true\nto = false\n", "[[remove]]\nkey = \"rule.demo\"\n",
                           "[[rename]]\nfrom = \"rule.demo\"\nto = \"rule.other\"\n"}) {
    refused(std::string("file = \"rules.toml\"\n") + edit, "cannot edit its rules", std::string("an edit of rules.toml: ") + edit);
  }
  refused("file = \"settings.toml\"\n[[rename]]\nfrom = \"b\"\nto = \"c\"\n[[rename]]\nfrom = \"a\"\nto = \"b\"\n", "old name", "a chain of renames");
  refused("file = \"settings.toml\"\n[[rename]]\nfrom = \"a\"\nto = \"a\"\n", "old name", "a rename to itself");
  refused("file = \"settings.toml\"\n[[rename]]\nfrom = \"a\"\nto = \"c\"\n[[rename]]\nfrom = \"b\"\nto = \"c\"\n", "same name", "two renames into one");
  refused("file = \"settings.toml\"\n[[revalue]]\nkey = \"a\"\nfrom = \"y\"\nto = \"z\"\n[[revalue]]\nkey = \"a\"\nfrom = \"x\"\nto = \"y\"\n", "old value",
          "a chain of values");
  refused("file = \"settings.toml\"\n[[revalue]]\nkey = \"a\"\nfrom = 1\nto = 1\n", "old value", "a value to itself");
  const std::string rename = "file = \"settings.toml\"\n[[rename]]\nfrom = \"a.b\"\nto = \"c.d\"\n";
  for (const char* key : {"a.b", "c.d", "a", "c", "a.b.x", "c.d.x"}) {
    refused(rename + "[[remove]]\nkey = \"" + key + "\"\n", "[[rename]] moves", std::string("a rename and a remove of ") + key);
  }
  Check(ParseMigration("20270101000000-a", rename + "[[remove]]\nkey = \"a.other\"\n").ok, "a remove beside a renamed key is fine");
  std::string many = "file = \"settings.toml\"\n";
  for (size_t i = 0; i < kMaxMigrationEdits; ++i) many += "[[remove]]\nkey = \"k" + std::to_string(i) + "\"\n";
  Check(ParseMigration("20270101000000-a", many).ok, "256 edits");
  refused(many + "[[remove]]\nkey = \"one_more\"\n", "more than 256 edits", "257 edits");
  std::string large = "file = \"settings.toml\"\n[[remove]]\nkey = \"a\"\n#";
  large += std::string(kMaxMigrationBytes - large.size(), 'x');
  Check(ParseMigration("20270101000000-a", large).ok, "64 KiB");
  refused(large + "x", "larger than 64 KiB", "one byte more");
}

void TestOrderAndMarking() {
  g_section = "order";
  const std::vector<std::string> names = {"20290101000000-c.toml", "README", "20270101000000-b.toml", ".keep", "notes.toml", "20270101000000-a.toml"};
  MigrationSchedule s = ScheduleMigrations(names, {}, false);
  Check(s.run == std::vector<std::string>({"20270101000000-a", "20270101000000-b", "20290101000000-c"}), "in the order of the timestamps, then names");
  Check(s.mark_only.empty() && s.bad_names == std::vector<std::string>{"notes.toml"}, "a .toml with another name is not a migration; other files are ignored");
  s = ScheduleMigrations(names, {"20270101000000-b", "20200101000000-gone"}, false);
  Check(s.run == std::vector<std::string>({"20270101000000-a", "20290101000000-c"}), "a recorded one does not run again");
  s = ScheduleMigrations(names, {}, true);
  Check(s.run.empty() && s.mark_only.size() == 3, "a new install records every one without running it");
}

Migration Read(const char* text) {
  const ParsedMigration m = ParseMigration("20270101000000-a", text);
  Check(m.ok, "the test migration reads: " + m.error);
  return m.migration;
}

MigrationFile Content(const std::string& text) {
  MigrationFile file;
  file.kind = MigrationFile::Kind::kContent;
  file.text = text;
  return file;
}

using Action = MigrationPlan::Action;

void TestDecisions() {
  g_section = "decisions";
  const Migration edit = Read(kFull);
  const std::optional<std::string> example = "# shipped\n";
  auto of = [&](MigrationFile::Kind kind) {
    MigrationFile file;
    file.kind = kind;
    return PlanMigration(edit, file, example);
  };
  MigrationPlan p = of(MigrationFile::Kind::kMissing);
  Check(p.action == Action::kNothing && Has(p.detail, "no settings.toml"), "missing: done");
  p = of(MigrationFile::Kind::kLinked);
  Check(p.action == Action::kSkip && p.detail == "settings.toml is a link (managed elsewhere)", "linked: skipped, done");
  Check(of(MigrationFile::Kind::kReadOnly).action == Action::kSkip, "read-only: skipped");
  Check(of(MigrationFile::Kind::kUnreadable).action == Action::kStop, "unreadable: stop");
  Check(of(MigrationFile::Kind::kTooLarge).action == Action::kStop, "too large: stop");

  p = PlanMigration(edit, Content("[appearance\nmode = \"spectrum\"\n"), example);
  Check(p.action == Action::kStop && p.text.empty() && Has(p.detail, "settings.toml, line 1:"), "a file that does not parse: stop, nothing to write");

  const std::string stock_text = "# an old shipped version\n";
  Migration stock = edit;
  stock.stock = {std::string(64, '0'), Sha256Hex(stock_text)};
  p = PlanMigration(stock, Content(stock_text), example);
  Check(p.action == Action::kReplace && p.text == *example, "a stock file is replaced with the current example");
  Check(PlanMigration(stock, Content(stock_text), std::nullopt).action == Action::kStop, "no example to put there: stop");
  Check(PlanMigration(stock, Content(stock_text), stock_text).action == Action::kNothing, "already the current example: nothing");
  p = PlanMigration(stock, Content(stock_text + "# mine\n[appearance]\nmode = \"spectrum\"\n"), example);
  Check(p.action == Action::kEdit, "a changed file is edited, not replaced");

  const Migration only_stock = Read(("file = \"commands.jsonc\"\nstock = [\"" + Sha256Hex("{}\n") + "\"]\n").c_str());
  Check(PlanMigration(only_stock, Content("{}\n"), "{ \"commands\": [] }\n").action == Action::kReplace, "commands.jsonc: a stock version is replaced");
  Check(PlanMigration(only_stock, Content("// mine\n{ \"commands\": [] }\n"), "{}\n").action == Action::kNothing, "the person's own commands.jsonc stays");
  Check(PlanMigration(only_stock, Content("{ \"commands\": [\n"), "{}\n").action == Action::kStop, "a broken commands.jsonc: stop");

  p = PlanMigration(edit, Content("[peek]\ndim = \"light\"\n"), example);
  Check(p.action == Action::kNothing, "none of the keys is there: nothing");
}

// Applies a migration to `before`, checks the result, and checks that applying it to the result changes nothing more.
void Edits(const char* migration, const std::string& before, const std::string& after, const std::string& what) {
  const Migration m = Read(migration);
  const MigrationPlan p = PlanMigration(m, Content(before), std::nullopt);
  const std::string got = p.action == Action::kEdit ? p.text : before;
  CheckText(got, after, what);
  Check(p.action != Action::kStop, what + ": not stopped (" + p.detail + ")");
  const MigrationPlan again = PlanMigration(m, Content(got), std::nullopt);
  Check(again.action == Action::kNothing, what + ": running it twice gives the same bytes");
}

void TestEdits() {
  g_section = "edits";
  const char* rename = "file = \"settings.toml\"\n[[rename]]\nfrom = \"appearance.mode\"\nto = \"appearance.colour_mode\"\n";
  Edits(rename, "# mine\n\n[appearance]\n# why\n  mode   = \"mono\"  # keep me\ntab_size = \"large\"\n",
        "# mine\n\n[appearance]\n# why\n  colour_mode   = \"mono\"  # keep me\ntab_size = \"large\"\n", "a rename changes only the key's bytes");
  Edits(rename, "appearance.mode = \"mono\" # c\r\n", "appearance.colour_mode = \"mono\" # c\r\n", "a dotted key, CRLF kept");
  Edits(rename, "appearance = { mode = \"mono\", tab_size = \"large\" } # t\n", "appearance = { tab_size = \"large\", colour_mode = \"mono\" } # t\n",
        "inside an inline table");
  Edits("file = \"settings.toml\"\n[[rename]]\nfrom = \"appearance.side\"\nto = \"sidebar.side\"\n",
        "[appearance]\nside = \"right\"  # my side\nmode = \"mono\"\n[sidebar]\nedge_reveal = true\n",
        "[appearance]\nmode = \"mono\"\n[sidebar]\nedge_reveal = true\nside = \"right\"  # my side\n", "a move to another section takes the comment");
  Edits("file = \"settings.toml\"\n[[remove]]\nkey = \"sidebar.old_switch\"\n", "# top\n[sidebar]\n# about it\nold_switch = true # gone\nside = \"left\" # stays\n",
        "# top\n[sidebar]\n# about it\nside = \"left\" # stays\n", "a remove takes only its line");
  const char* revalue = "file = \"settings.toml\"\n[[revalue]]\nkey = \"appearance.mode\"\nfrom = \"spectrum\"\nto = \"prism\"\n";
  Edits(revalue, "[appearance]\nmode = \"spectrum\"  # colours\n", "[appearance]\nmode = \"prism\"  # colours\n", "a value renamed, its comment kept");
  Edits(revalue, "[appearance]\nmode = 'mono'\n", "[appearance]\nmode = 'mono'\n", "another value is left alone");
  Edits(kFull, "[appearance]\nmode = \"spectrum\" # c\n[sidebar]\nold_switch = false\nside = \"left\"\n",
        "[appearance]\ncolour_mode = \"prism\" # c\n[sidebar]\nside = \"left\"\n", "all three: a revalue that names the old key follows the rename");

  const MigrationPlan taken = PlanMigration(Read(rename), Content("[appearance]\nmode = \"mono\"\ncolour_mode = \"spectrum\"\n"), std::nullopt);
  Check(taken.action == Action::kNothing && Has(taken.detail, "already set"), "a new name the person already uses is never overwritten");
  // A rename and a remove of other keys: the renamed value survives both runs.
  Edits("file = \"settings.toml\"\n[[rename]]\nfrom = \"a\"\nto = \"b\"\n[[remove]]\nkey = \"c\"\n", "a = 1\nc = 2\n", "b = 1\n", "a rename beside a remove");
}

// What the editor cannot or should not change is left as it is, said in the detail, and the migration is done; the other edits still apply.
void LeftAlone(const std::string& edit, const std::string& before, const std::string& why, const std::string& what) {
  const std::string text = "file = \"settings.toml\"\n" + edit + "[[remove]]\nkey = \"other\"\n";
  const Migration m = Read(text.c_str());
  const MigrationPlan p = PlanMigration(m, Content("other = 1\n" + before), std::nullopt);
  Check(p.action == Action::kEdit && p.text == before && Has(p.detail, "was left") && Has(p.detail, why), what + " (" + p.detail + ")");
  const MigrationPlan again = PlanMigration(m, Content(before), std::nullopt);
  Check(again.action == Action::kNothing && Has(again.detail, why), what + ": the second run changes nothing");
}

void TestLeftAlone() {
  g_section = "left alone";
  const std::string rename = "[[rename]]\nfrom = \"a\"\nto = \"b\"\n";
  const std::string revalue = "[[revalue]]\nkey = \"a\"\nfrom = \"x\"\nto = \"y\"\n";
  const std::string remove = "[[remove]]\nkey = \"a\"\n";
  const std::string section = "[a]\nk = 1\n";
  const std::string tables = "[[a]]\nk = 1\n";
  LeftAlone(rename, section, "not a key and value", "rename: a section");
  LeftAlone(rename, tables, "not a key and value", "rename: an array of tables");
  LeftAlone(revalue, section, "not a single value", "revalue: a section");
  LeftAlone(revalue, tables, "not a single value", "revalue: an array of tables");
  LeftAlone(revalue, "a = [\"x\"]\n", "not a single value", "revalue: a list");
  LeftAlone(remove, section, "not a key and value", "remove: a section");
  LeftAlone(remove, tables, "not a key and value", "remove: an array of tables");
  for (const std::string& edit : {std::string("[[rename]]\nfrom = \"a.k\"\nto = \"b\"\n"), std::string("[[revalue]]\nkey = \"a.k\"\nfrom = 1\nto = 2\n"),
                                  std::string("[[remove]]\nkey = \"a.k\"\n")}) {
    LeftAlone(edit, tables, "inside a list", "a key of an array of tables");
  }
  LeftAlone(rename, "a = 1\nb = 2\n", "b is already set", "rename: the new name is used");
  LeftAlone("[[rename]]\nfrom = \"a\"\nto = \"t.b\"\n", "a = 1\nt = 3\n", "t is not a table", "rename: under a single value");
  LeftAlone("[[rename]]\nfrom = \"a\"\nto = \"t.b\"\n", "a = 1\n[[t]]\nk = 1\n", "t is not a table", "rename: under an array of tables");
  const MigrationPlan two = PlanMigration(Read("file = \"settings.toml\"\n[[remove]]\nkey = \"a\"\n[[remove]]\nkey = \"b\"\n"), Content("[a]\nk = 1\n[b]\nk = 2\n"),
                                          std::nullopt);
  Check(two.action == Action::kNothing && Has(two.detail, "a was left") && Has(two.detail, "; b was left"), "every one is named: " + two.detail);
}

void TestRenameValue() {
  g_section = "rename value";
  // The new key would define the table that a later [section] defines, so the line moves into that section instead.
  EditResult r = RenameValue("a = 1 # why\n[t]\nk = 2\n", {"a"}, {"t", "b"});
  Check(r.status == EditStatus::kOk && r.changed, "the fallback: " + r.message);
  CheckText(r.text, "[t]\nk = 2\nb = 1 # why\n", "moved into the section with its comment");
  r = RenameValue("a = 1  # why\nt = { k = 2 }\n", {"a"}, {"t", "b"});
  CheckText(r.text, "t = { k = 2, b = 1 }  # why\n", "into an inline table: the comment follows it");
  r = RenameValue("a = 1  # why\nt = { k = 2 }  # the table\n", {"a"}, {"t", "b"});
  CheckText(r.text, "t = { k = 2, b = 1 }  # why  # the table\n", "beside the table's own comment");
  r = RenameValue("a = 1\nt = 3\n", {"a"}, {"t", "b"});
  Check(r.status == EditStatus::kUnsupported && r.text.empty() && Has(r.message, "not a table"), "under a single value: " + r.message);
  r = RenameValue("a = 1\nb = 2\n", {"a"}, {"b"});
  Check(r.status == EditStatus::kUnsupported && r.text.empty() && Has(r.message, "already used"), "a used name: " + r.message);
  r = RenameValue("b = 2\n", {"a"}, {"c"});
  Check(r.status == EditStatus::kOk && !r.changed && r.text == "b = 2\n", "absent: unchanged");
}

// The run: what a failure holds back.
void TestRun() {
  g_section = "run";
  std::vector<std::pair<std::string, std::string>> shipped = {
      {"20270101000000-a", "file = \"settings.toml\"\nnonsense = 1\n"},               // refused
      {"20270102000000-b", "file = \"settings.toml\"\n[[remove]]\nkey = \"x\"\n"},    // depends on it
      {"20270103000000-c", "file = \"links.toml\"\n[[remove]]\nkey = \"x\"\n"},       // another file
      {"20270104000000-d", ""},                                                       // links.toml's apply fails
      {"20270105000000-e", "file = \"commands.jsonc\"\nstock = [\"" + std::string(64, 'a') + "\"]\n"},
      {"20270106000000-f", "file = \"links.toml\"\n[[remove]]\nkey = \"x\"\n"},
  };
  shipped[3].second = shipped[2].second;
  std::vector<std::string> ids, applied, recorded;
  for (const auto& [id, text] : shipped) ids.push_back(id);
  auto read = [&](const std::string& id, std::string* why) -> std::optional<std::string> {
    for (const auto& [name, text] : shipped) {
      if (name == id && !text.empty()) return text;
    }
    *why = "it cannot be read";
    return std::nullopt;
  };
  auto apply = [&](const Migration& m) {
    applied.push_back(m.id);
    const bool fails = m.id == "20270104000000-d";
    return MigrationResult{m.id, m.file, fails ? MigrationResult::Outcome::kFailed : MigrationResult::Outcome::kDone, "", ""};
  };
  auto record = [&](const std::string& id) { recorded.push_back(id); };
  std::vector<MigrationResult> results = RunScheduledMigrations(ids, read, apply, record);
  Check(applied == std::vector<std::string>({"20270103000000-c", "20270104000000-d", "20270105000000-e"}),
        "a refused one holds back its file's later ones, a failed one likewise; other files run");
  Check(recorded == std::vector<std::string>({"20270103000000-c", "20270105000000-e"}), "neither a failure nor what waits is recorded");
  Check(results.size() == 4 && results[0].outcome == MigrationResult::Outcome::kFailed && Has(results[0].detail, "was not used: it has a key"),
        "the refused one is reported as failed, with why");
  // One that does not say which file it is for: nothing after it runs.
  for (const char* unknown : {"", "file = \"settings.toml\n", "file = \"keybindings.toml\"\nstock = []\n"}) {
    shipped[0].second = unknown;
    applied.clear();
    recorded.clear();
    results = RunScheduledMigrations(ids, read, apply, record);
    Check(results.size() == 1 && results[0].outcome == MigrationResult::Outcome::kFailed && applied.empty() && recorded.empty(),
          std::string("no known file: everything waits: ") + unknown);
  }
}

void TestNote() {
  g_section = "note";
  FileStatus status;
  status.name = "links.toml";
  Value merged = Value::MakeTable();
  ExampleNote note;
  note.Set("links.toml", "links.toml doesn't exist", &status, false, &merged);
  note.Look(&status, false, &merged);
  Check(note.text() == "links.toml doesn't exist" && note.file() == "links.toml", "stays while the file is as it was");
  FileStatus there = status;
  there.state = FileState::kOk;
  note.Look(&there, false, &merged);
  Check(note.text().empty() && note.file().empty(), "goes when the file appears");
  note.Set("links.toml", "x", &there, false, &merged);
  Value changed = Value::MakeTable();
  changed.Set("k", Value::MakeTable());
  note.Look(&there, false, &changed);
  Check(note.text().empty(), "goes when what it holds changes");
  note.Set("links.toml", "x", &there, false, &merged);
  note.Look(&there, true, &merged);
  Check(note.text().empty(), "goes when the folder becomes a link");
  note.Set("links.toml", "x", &there, false, &merged);
  note.Clear();
  Check(note.text().empty(), "goes when cleared");
}

void TestReport() {
  g_section = "report";
  std::vector<MigrationResult> results;
  Check(MigrationStatusLine(results).empty(), "nothing ran: no line");
  results.push_back({"20270101000000-a", "settings.toml", MigrationResult::Outcome::kDone, "", "settings.toml.bak.5"});
  Check(MigrationStatusLine(results).empty(), "all done: no line");
  results.push_back({"20270101000000-b", "links.toml", MigrationResult::Outcome::kSkipped, "links.toml is a link (managed elsewhere)", ""});
  CheckText(MigrationStatusLine(results), "Update step skipped: links.toml is a link (managed elsewhere).", "a skip");
  results.push_back({"20270101000000-c", "settings.toml", MigrationResult::Outcome::kFailed, "settings.toml, line 3: expected a value", ""});
  CheckText(MigrationStatusLine(results), "Update step failed: settings.toml, line 3: expected a value. It runs again at the next start. (and 1 more)",
            "a failure comes first");
  StatusDocument document;
  document.migrations = results;
  const std::string json = BuildStatusJson(document);
  Check(ParseJsonc(json).ok, "config-status.json still parses");
  Check(Has(json, "\"migrations\": [") && Has(json, "\"result\": \"done\", \"backup\": \"settings.toml.bak.5\"") && Has(json, "\"result\": \"skipped\"") &&
            Has(json, "\"result\": \"failed\", \"detail\": \"settings.toml, line 3"),
        "every result is listed");
  Check(!Has(BuildStatusJson(StatusDocument()), "migrations"), "not listed when none ran");
}

void TestRows() {
  g_section = "rows";
  FileStatus status;
  status.state = FileState::kMissing;
  Check(ExampleRowFor(status, false) == ExampleRow::kNotCreated && ExampleRowFor(status, true) == ExampleRow::kNotCreated, "missing: copy the example");
  status.state = FileState::kOk;
  Check(ExampleRowFor(status, false) == ExampleRow::kSetInFile, "present: reset");
  Check(ExampleRowFor(status, true) == ExampleRow::kLinked, "in a linked folder");
  status.state = FileState::kError;
  Check(ExampleRowFor(status, false) == ExampleRow::kSetInFile, "a broken file can be reset");
  status.read_only = true;
  Check(ExampleRowFor(status, false) == ExampleRow::kReadOnly, "read-only");
  status.read_only = false;
  status.hard_linked = true;
  Check(ExampleRowFor(status, false) == ExampleRow::kLinked, "a hard link");
  FileStatus plain = status;
  plain.hard_linked = false;
  Check(plain != status, "observers hear of a hard link");
  status.hard_linked = false;
  status.state = FileState::kUnreadable;
  Check(ExampleRowFor(status, false) == ExampleRow::kCannotRead, "unreadable");
  status.symlink = true;
  Check(ExampleRowFor(status, false) == ExampleRow::kLinked, "a link, even one to nowhere");
  CheckText(ExampleRowText(ExampleRow::kLinked), "Linked (managed elsewhere)", "the words");
}

std::string ReadAll(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// Every migration the repository ships reads, has a good name and is listed in BUILD.gn.
void TestShipped(const char* folder, const char* build_file) {
  g_section = "shipped";
  const std::string build = ReadAll(build_file);
  Check(Has(build, "defaults/migrations/README"), "BUILD.gn ships the migrations folder");
  std::error_code error;
  std::filesystem::directory_iterator it(folder, error);
  Check(!error, "the shipped migrations folder is there");
  for (; !error && it != std::filesystem::directory_iterator(); it.increment(error)) {
    const std::string name = it->path().filename().string();
    if (name == "README") continue;
    std::string id;
    Check(ParseMigrationFileName(name, &id), "a migration's name: " + name);
    const ParsedMigration m = ParseMigration(id, ReadAll(it->path()));
    Check(m.ok, name + " reads: " + m.error);
    Check(Has(build, "defaults/migrations/" + name), name + " is listed in BUILD.gn");
  }
}

// The person's copy of every file with an example, from the shipped one: it must find the header, so that a change of a shipped header cannot go unnoticed.
void TestShippedExamples(const std::filesystem::path& defaults) {
  g_section = "shipped examples";
  for (const char* name : kExampleFiles) {
    const std::string shipped = ReadAll(defaults / name);
    const std::string mine = UserExample(name, shipped);
    const std::string mark = Has(name, ".jsonc") ? "//" : "#";
    Check(!shipped.empty() && mine != shipped, std::string(name) + ": the shipped header is found");
    Check(mine.rfind(mark + " Your own " + name + " for Crescent Browser.", 0) == 0, std::string(name) + ": it begins with the person's header");
    for (const char* wrong : {"belongs to Crescent Browser", "Do not edit it", "shipped defaults for", "Copyright", "never changes your files", "This file sets"}) {
      Check(!Has(mine, wrong), std::string(name) + ": the person's copy does not say \"" + wrong + "\"");
    }
    // Only the header goes: what explains the file stays.
    Check(mine.size() + 700 > shipped.size() && Has(mine, "config-status.json"), std::string(name) + ": the explanation stays");
    const ParseResult parsed = ParseFile(name, mine);
    Check(parsed.ok, std::string(name) + ": the person's copy reads");
  }
}

}  // namespace

int main(int argc, char** argv) {
  TestTable();
  TestBackupNames();
  TestDiff();
  TestUserExample();
  TestSha();
  TestFileNames();
  TestParser();
  TestOrderAndMarking();
  TestDecisions();
  TestEdits();
  TestLeftAlone();
  TestRenameValue();
  TestRun();
  TestNote();
  TestReport();
  TestRows();
  if (argc > 2) {
    TestShipped(argv[1], argv[2]);
    TestShippedExamples(std::filesystem::path(argv[1]).parent_path());
  }
  std::printf("config migrations: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
