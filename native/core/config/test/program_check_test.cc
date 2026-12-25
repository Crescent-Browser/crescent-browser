// Copyright 2026 Crescent Authors. MIT License.
// Tests for program_check.h: whether following a menu entry or a rule can start a program. Each kind of entry and step, chains to any depth, circles, an id that does
// not exist, one that means something else after an edit, two entries with one id, that a program counts for more than "not known", the way that is told, that every
// command of the registry has been judged, overrides and groups, every action of a rule, and entries and nodes as the files' own readers give them.
#include <chrono>
#include <cstddef>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "native/core/config/command_registry.h"
#include "native/core/config/commands_map.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/menus_map.h"
#include "native/core/config/program_check.h"
#include "native/core/config/rules_map.h"
#include "native/core/config/toml.h"

using namespace crescent::config;

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::cerr << "FAIL " << what << "\n";
  }
}

using Entries = std::vector<CommandEntry>;

// A finding as one line: "no", "program: user.a > user.b runs a program", "not known: user.x is not a command or an entry of commands.jsonc".
std::string Said(const ProgramFinding& finding) {
  std::string way;
  for (const std::string& id : finding.way) way += (way.empty() ? "" : " > ") + id;
  switch (finding.answer) {
    case ProgramAnswer::kNoProgram: return way.empty() && finding.why.empty() ? "no" : "no, with a way: " + way;
    case ProgramAnswer::kProgram: return "program: " + way + " " + finding.why;
    case ProgramAnswer::kNotKnown: return "not known: " + way + " " + finding.why;
  }
  return "?";
}
void CheckSaid(const ProgramFinding& finding, const std::string& want, const std::string& what) {
  const std::string got = Said(finding);
  Check(got == want, what + ": got \"" + got + "\", want \"" + want + "\"");
}
void CheckId(std::string_view id, const Entries& entries, const std::string& want, const std::string& what) { CheckSaid(CheckCommandId(id, entries), want, what); }

const char kMissing[] = " is not a command or an entry of commands.jsonc";
const char kOpensPath[] = " opens a file or a folder of this computer";
const char kModeWhy[] = " turns a mode on or off, and what that brings is not looked at";

CommandEntry Entry(std::string id, CommandKind kind) {
  CommandEntry entry;
  entry.id = std::move(id);
  entry.kind = kind;
  return entry;
}
CommandEntry Page(std::string id, std::string url = "https://example.com/") {
  CommandEntry entry = Entry(std::move(id), CommandKind::kUrl);
  entry.url = std::move(url);
  return entry;
}
CommandEntry Program(std::string id) {
  CommandEntry entry = Entry(std::move(id), CommandKind::kRun);
  entry.argv = {"scripts/go"};
  return entry;
}
CommandStep StepOf(StepKind kind) {
  CommandStep step;
  step.kind = kind;
  return step;
}
CommandStep Names(std::string id) {
  CommandStep step = StepOf(StepKind::kCommand);
  step.command = std::move(id);
  return step;
}
CommandStep Opens(std::string url, std::string path) {
  CommandStep step = StepOf(StepKind::kOpen);
  step.open.url = std::move(url);
  step.open.path = std::move(path);
  return step;
}
// A chain, which here may name another chain: the file's reader refuses that today, and this check does not lean on it.
CommandEntry Chain(std::string id, std::vector<CommandStep> steps) {
  CommandEntry entry = Entry(std::move(id), CommandKind::kSteps);
  entry.steps = std::move(steps);
  return entry;
}

void KindsOfEntry() {
  CommandEntry open_page = Entry("user.a", CommandKind::kOpen);
  open_page.open.url = "https://example.com/{query}";
  CommandEntry open_path = Entry("user.a", CommandKind::kOpen);
  open_path.open.path = "~/Downloads";
  CommandEntry open_both = open_path;
  open_both.open.url = "https://example.com/";

  CheckId("user.a", {Page("user.a")}, "no", "a web page");
  CheckId("user.a", {Page("user.a", "http://example.com/")}, "no", "an http page");
  CheckId("user.a", {open_page}, "no", "an open with an address");
  CheckId("user.a", {open_path}, std::string("program: user.a") + kOpensPath, "an open with a path");
  CheckId("user.a", {open_both}, std::string("program: user.a") + kOpensPath, "a path counts whatever is beside it");
  CheckId("user.a", {Program("user.a")}, "program: user.a runs a program", "a run");
  CheckId("user.a", {Entry("user.a", CommandKind::kProvider)}, "program: user.a runs a program", "a provider");
  for (const char* url : {"", "file:///Applications/X.app", "mailto:a@example.com", "javascript:alert(1)", "ssh://example.com/", "crescent://settings/"}) {
    CheckId("user.a", {Page("user.a", url)}, "not known: user.a opens an address that is not a web page", std::string("the address ") + url);
  }
  CheckId("user.a", {Entry("user.a", CommandKind::kOpen)}, "not known: user.a opens an address that is not a web page", "an open with nothing");

  CommandEntry waits = Program("user.a");
  waits.inert = true;
  waits.status = "Crescent does not run it here";
  CheckId("user.a", {waits}, "program: user.a runs a program", "an entry that waits is judged by what it would do");
}

void KindsOfStep() {
  CheckId("user.a", {Chain("user.a", {})}, "no", "a chain with no step");
  CheckId("user.a", {Chain("user.a", {StepOf(StepKind::kWait), Opens("https://example.com/", ""), Names("tab.new")})}, "no", "a wait, a page and a command");
  CheckId("user.a", {Chain("user.a", {StepOf(StepKind::kWait), StepOf(StepKind::kRun)})}, "program: user.a runs a program", "a run step");
  CheckId("user.a", {Chain("user.a", {Opens("", "{downloads}/x.command")})}, std::string("program: user.a") + kOpensPath, "an open step with a path");
  CheckId("user.a", {Chain("user.a", {Opens("file:///x", "")})}, "not known: user.a opens an address that is not a web page", "an open step with another address");
  CommandStep mode = StepOf(StepKind::kMode);
  mode.mode = "focus";
  CheckId("user.a", {Chain("user.a", {mode})}, std::string("not known: user.a") + kModeWhy, "a mode step");
  mode.mode = "off";
  CheckId("user.a", {Chain("user.a", {mode})}, std::string("not known: user.a") + kModeWhy, "a step that turns the mode off");
  CommandStep optional = Names("user.b");
  optional.optional = true;
  CheckId("user.a", {Chain("user.a", {optional}), Program("user.b")}, "program: user.a > user.b runs a program", "an optional step can run too");
}

void Chains() {
  // As deep as it goes: 300 chains, and what the last one names decides.
  Entries deep;
  std::string way;
  for (int i = 0; i < 300; ++i) {
    deep.push_back(Chain("user.c" + std::to_string(i), {Names("tab.new"), Names("user.c" + std::to_string(i + 1))}));
    way += "user.c" + std::to_string(i) + " > ";
  }
  Entries harmless = deep;
  harmless.push_back(Page("user.c300"));
  CheckId("user.c0", harmless, "no", "a long chain that ends at a page");
  Entries harmful = deep;
  harmful.push_back(Program("user.c300"));
  CheckId("user.c0", harmful, "program: " + way + "user.c300 runs a program", "a long chain that ends at a program");
  CheckId("user.c0", deep, "not known: " + way + "user.c300" + kMissing, "a long chain that ends at nothing");

  // The shortest way is told, also when a longer one is written first.
  const Entries two_ways = {Chain("user.a", {Names("user.b"), Names("user.d")}), Chain("user.b", {Names("user.c")}), Chain("user.c", {Names("user.run")}),
                            Chain("user.d", {Names("user.run")}), Program("user.run")};
  CheckId("user.a", two_ways, "program: user.a > user.d > user.run runs a program", "the shortest way");
}

void Circles() {
  CheckId("user.a", {Chain("user.a", {Names("user.a")})}, "no", "a chain that names itself");
  CheckId("user.a", {Chain("user.a", {Names("user.b")}), Chain("user.b", {Names("user.a")})}, "no", "two that name each other");
  CheckId("user.a", {Chain("user.a", {Names("user.b")}), Chain("user.b", {Names("user.a"), Names("user.c")}), Program("user.c")},
          "program: user.a > user.b > user.c runs a program", "a program behind a circle");
  CheckId("user.a", {Chain("user.a", {Names("user.b")}), Chain("user.b", {Names("user.a"), Names("user.c")})}, std::string("not known: user.a > user.b > user.c") + kMissing,
          "an unknown id behind a circle");
}

void UnknownIds() {
  CheckId("user.a", {}, std::string("not known: user.a") + kMissing, "no entries at all");
  CheckId("", {Page("user.a")}, std::string("not known: ") + kMissing, "an empty id");
  CheckId("User.a", {Page("user.a")}, std::string("not known: User.a") + kMissing, "an id in other capitals is another id");
  CheckId("tab.newer", {}, std::string("not known: tab.newer") + kMissing, "a command that does not exist");
  Check(MayStartProgram(CheckCommandId("user.a", {})), "what is not known is treated as a program");
  Check(MayStartProgram(ProgramFinding()), "and so is a finding nobody filled in");

  // A program counts for more, wherever it is written.
  const Entries both = {Chain("user.a", {Names("user.gone"), Names("user.b")}), Chain("user.b", {Names("user.c")}), Program("user.c")};
  CheckId("user.a", both, "program: user.a > user.b > user.c runs a program", "a program after an unknown id");
  // Of two unknown ones the first that is reached is told.
  CheckId("user.a", {Chain("user.a", {Names("user.x"), Names("user.y")})}, std::string("not known: user.a > user.x") + kMissing, "the first of two unknown ids");
}

void ANameThatChanges() {
  // The same row, asked again after each edit of commands.jsonc.
  MenuNode row;
  row.id = "work.board";
  row.kind = MenuNodeKind::kRow;
  row.command = "user.jira";
  row.target = MenuTarget::kEntry;
  CheckSaid(CheckMenuNode(row, Entries()), std::string("not known: user.jira") + kMissing, "before the entry is there");
  CheckSaid(CheckMenuNode(row, Entries{Page("user.jira")}), "no", "the entry is a page");
  CheckSaid(CheckMenuNode(row, Entries{Program("user.jira")}), "program: user.jira runs a program", "the entry is a program now");
  CheckSaid(CheckMenuNode(row, Entries{Chain("user.jira", {Names("user.other")}), Page("user.other")}), "no", "a chain to a page");
  CheckSaid(CheckMenuNode(row, Entries{Chain("user.jira", {Names("user.other")}), Program("user.other")}), "program: user.jira > user.other runs a program",
            "an entry it does not name itself has changed");
}

void TwoWithOneId() {
  CheckId("user.a", {Page("user.a"), Program("user.a")}, "program: user.a runs a program", "the second of one id");
  CheckId("user.a", {Program("user.a"), Page("user.a")}, "program: user.a runs a program", "the first of one id");
  // The registry comes first, as it does when a step runs.
  CheckId("tab.new", {Program("tab.new")}, "no", "an entry cannot take a command's id");
}

void Registry() {
  size_t plain = 0;
  std::string others;
  for (const CommandInfo& command : Commands()) {
    const ProgramFinding finding = CheckCommandId(command.id, {});
    const std::string said = Said(finding);
    Check(said.find("nobody has looked at yet") == std::string::npos, std::string(command.id) + " has not been judged: see kStartsNothing in program_check.cc");
    if (finding.answer == ProgramAnswer::kNoProgram) {
      ++plain;
    } else {
      others += said + "\n";
    }
  }
  Check(plain + 4 == Commands().size(), "all but four commands start nothing: " + std::to_string(plain) + " of " + std::to_string(Commands().size()));
  const std::string want =
      "not known: page.go_home opens the Home page, whose address the settings or a launch flag choose and which can be a file\n"
      "program: superboost.toggle_site can turn on a SuperBoost, which may hold a script\n"
      "program: url.email opens the mail app\n"
      "not known: mode.off turns the mode off, and what that brings is not looked at\n";
  Check(others == want, "the four that are held back: " + others);
  CheckId("user.a", {Chain("user.a", {Names("url.email")})}, "program: user.a > url.email opens the mail app", "one of them behind a chain");
  Check(MayStartProgram(CheckCommandId("page.go_home", {})), "the Home page may be a file");
  // Crescent's own page code is part of the browser.
  CheckId("superboost.zap", {}, "no", "the picker of Zap");
  CheckId("snapshot.take", {}, "no", "the reader of a snapshot");
}

// The question a caller asks, where the answer must be no: it would be a check that holds back everything otherwise.
void WhatMayNotStartOne() {
  const Entries entries = {Page("user.page"), Chain("user.quiet", {Names("user.page"), StepOf(StepKind::kWait), Names("tab.new")}), Program("user.run")};
  Check(!MayStartProgram(CheckCommandId("user.page", entries)), "a page may not start a program");
  Check(!MayStartProgram(CheckCommandId("tab.new", entries)), "nor may a command");
  Check(!MayStartProgram(CheckCommandId("user.quiet", entries)), "nor a chain of plain steps");
  MenuNode group;
  group.id = "work";
  group.title = "Work";
  Check(!MayStartProgram(CheckMenuNode(group, entries)), "nor a group");
  MenuNode row;
  row.id = "work.page";
  row.kind = MenuNodeKind::kRow;
  row.command = "user.page";
  Check(!MayStartProgram(CheckMenuNode(row, entries)), "nor a row to a page");
  Check(!MayStartProgram(CheckRule(Rule())), "nor a rule");
  row.command = "user.run";
  Check(MayStartProgram(CheckMenuNode(row, entries)), "a row to a program may");
}

void ModPanels() {
  for (const char* id : {"mods.panel.someone.notes", "mods.panel.close", "mods.panel.toggle_last"}) {
    CheckId(id, {}, std::string("program: ") + id + " is a mod's panel, which runs the mod's code", id);
  }
  CheckId("mods.panel.", {}, std::string("not known: mods.panel.") + kMissing, "a panel of no mod");
  CheckId("mods.page.someone.notes", {}, "program: mods.page.someone.notes is a mod's page, which runs the mod's code", "a mod's page");
  CheckId("mods.page.notes", {}, std::string("not known: mods.page.notes") + kMissing, "a page of no mod");
}

void Nodes() {
  const Entries entries = {Page("user.page"), Program("user.run")};
  MenuNode node;
  node.id = "user.run";
  node.kind = MenuNodeKind::kOverride;
  node.command = "user.run";
  node.title = "Close Window";
  CheckSaid(CheckMenuNode(node, entries), "program: user.run runs a program", "an override of a program");
  node.id = node.command = "user.page";
  CheckSaid(CheckMenuNode(node, entries), "no", "an override of a page");
  node.id = node.command = "tab.archive";
  CheckSaid(CheckMenuNode(node, entries), "no", "an override of a command");

  MenuNode group;
  group.id = "work";
  group.title = "Work";
  CheckSaid(CheckMenuNode(group, entries), "no", "a group");
  MenuNode empty;
  empty.kind = MenuNodeKind::kRow;
  Check(MayStartProgram(CheckMenuNode(empty, entries)), "a row with no command is not known");

  // What an earlier read found is not leaned on.
  MenuNode stale;
  stale.kind = MenuNodeKind::kRow;
  stale.command = "user.run";
  stale.target = MenuTarget::kCommand;
  stale.runs = false;
  CheckSaid(CheckMenuNode(stale, entries), "program: user.run runs a program", "a node that says it is a command and does not run");
}

void AsTheFilesAreRead() {
  const ParseResult json = ParseJsonc(R"({"commands": [
    {"id": "user.page", "title": "Page", "url": "https://example.com/"},
    {"id": "user.mail", "title": "Mail", "steps": ["url.email"]},
    {"id": "user.sync", "title": "Sync", "run": ["scripts/sync"]},
    {"id": "user.folder", "title": "Folder", "open": {"path": "~/Downloads"}},
    {"id": "user.morning", "title": "Morning", "steps": ["user.page", {"wait_ms": 100}, "user.sync"]},
    {"id": "user.quiet", "title": "Quiet", "steps": ["user.page", "tab.new"]},
    {"id": "user.bad", "title": "Bad", "url": "file:///x"}]})");
  Check(json.ok, "the commands parse");
  const CommandsResolved commands = ResolveCommands(json.value);
  const CommandKeyIds ids = KeyIdsOf(commands.entries);
  const ParseResult shared = Parse(
      "[menu.work]\ntitle = \"Work\"\n[menu.work.a]\ncommand = \"user.morning\"\n[menu.work.b]\ncommand = \"user.quiet\"\n[menu.work.c]\ncommand = \"user.folder\"\n"
      "[menu.user.mail]\ntitle = \"Send\"\n[menu.tab.new]\ntitle = \"Blank\"\n");
  const ParseResult local = Parse("[menu.work.b]\ncommand = \"user.sync\"\n");
  Check(shared.ok && local.ok, "the menus parse");
  const MenusResolved menus = CombineMenuFiles(shared.value, local.value, ids.runs, ids.waits).resolved;
  const auto said = [&](const char* id) {
    const MenuNode* node = menus.Find(id);
    return node ? Said(CheckMenuNode(*node, commands.entries)) : std::string("no such node");
  };
  Check(said("work") == "no", "the group: " + said("work"));
  Check(said("work.a") == "program: user.morning > user.sync runs a program", "a row to a chain to a program: " + said("work.a"));
  Check(said("work.b") == "program: user.sync runs a program", "the row this computer replaced: " + said("work.b"));
  Check(said("work.c") == std::string("program: user.folder") + kOpensPath, "a row to a folder: " + said("work.c"));
  Check(said("user.mail") == "program: user.mail > url.email opens the mail app", "an override of a chain: " + said("user.mail"));
  Check(said("tab.new") == "no", "an override of a command: " + said("tab.new"));
  CheckId("user.quiet", commands.entries, "no", "a chain of plain steps");
  CheckId("user.bad", commands.entries, std::string("not known: user.bad") + kMissing, "an entry the reader refuses is not there");
}

void Rules() {
  const ParseResult text = Parse(
      "[rule.a]\nsite = \"example.com\"\nspace = \"Work\"\n[rule.b]\nsite = \"example.com\"\npin_to = \"Work/Reviews\"\n[rule.c]\nsite = \"example.com\"\npeek = true\n"
      "[rule.d]\nsite = \"example.com\"\narchive_after = \"12h\"\n[rule.e]\nsite = \"example.com\"\nkeep_loaded = true\n[rule.f]\nsite = \"example.com\"\ntag = [\"+x\"]\n");
  Check(text.ok, "the rules parse");
  const RulesResolved rules = ResolveRules(text.value);
  Check(rules.rules.size() == 6, "a rule for each of the six actions: " + std::to_string(rules.rules.size()));
  for (const Rule& rule : rules.rules) CheckSaid(CheckRule(rule), "no", "rule " + rule.id);
}

void ManyEntries() {
  // Far past what a file may hold: 4,000 chains of 20 steps each that name each other. Each id is looked at once, so this is quick.
  Entries many;
  for (int i = 0; i < 4000; ++i) {
    std::vector<CommandStep> steps;
    for (int s = 0; s < 20; ++s) steps.push_back(Names("user.m" + std::to_string((i * 7 + s * 131 + 1) % 4000)));
    many.push_back(Chain("user.m" + std::to_string(i), std::move(steps)));
  }
  const auto start = std::chrono::steady_clock::now();
  CheckId("user.m0", many, "no", "a tangle with no program");
  const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  Check(took < 5000, "in no time: " + std::to_string(took) + " ms");
}

}  // namespace

int main() {
  KindsOfEntry();
  KindsOfStep();
  Chains();
  Circles();
  UnknownIds();
  ANameThatChanges();
  TwoWithOneId();
  Registry();
  WhatMayNotStartOne();
  ModPanels();
  Nodes();
  AsTheFilesAreRead();
  Rules();
  ManyEntries();
  std::cout << "program check: " << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures == 0 ? 0 : 1;
}
