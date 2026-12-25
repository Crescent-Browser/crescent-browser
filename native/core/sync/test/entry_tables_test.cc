// Copyright 2026 Crescent Authors. MIT License.
// Entry sync of rules.toml, menus.toml, layout.toml and commands.jsonc (entry_tables.h; docs/plans/v0.2/entry-sync.md, sections 4 and 5.2):
//  1. what the adapters list, and what holds an entry back, with the commands of this computer;
//  2. which records they take, whatever commands there are;
//  3. random files, read and edited, against a second reader of this file's own: the one entry changes, and no other line;
//  4. the trial of a whole plan (WritableEntrySteps): a group and its rows, and one entry that cannot be written among others;
//  5. which nodes came from another computer, and what a person reads.
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/layout_map.h"
#include "native/core/config/menus_map.h"
#include "native/core/config/rules_map.h"
#include "native/core/config/toml.h"
#include "native/core/sync/entry_files.h"
#include "native/core/sync/entry_sync.h"
#include "native/core/sync/entry_tables.h"
#include "native/core/sync/providers/openssl_crypto.h"

using namespace crescent::sync;
using crescent::sync::providers::OpenSslCrypto;
namespace config = crescent::config;

namespace {

int g_failures = 0, g_checks = 0;
void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  if (g_failures <= 40) std::fprintf(stderr, "FAIL %s\n", what.c_str());
}

using Strings = std::vector<std::string>;
using Texts = std::map<std::string, std::string>;
using Action = EntryStep::Action;

const OpenSslCrypto& Provider() {
  static const OpenSslCrypto* const provider = new OpenSslCrypto();
  return *provider;
}
std::string Hash(const std::string& value) { return EntryVersion(Crypto(Provider().table()), value); }

// What a computer has in commands.jsonc.
EntryCommands CommandsOf(const std::string& text) {
  const config::Value value = config::ParseJsonc(text).value;
  EntryCommands commands;
  commands.entries = config::ResolveCommands(value).entries;
  commands.ids = config::KeyIdsOf(commands.entries);
  return commands;
}
constexpr char kCommands[] = R"({"commands": [
  {"id": "user.docs", "title": "Docs", "url": "https://docs.example/"},
  {"id": "user.build", "title": "Build", "run": ["/usr/bin/make"]},
  {"id": "user.both", "title": "Both", "steps": ["user.docs", {"run": ["/usr/bin/make"]}]},
  {"id": "user.find", "title": "Find", "provider": {"run": ["/usr/bin/find-it", "{query}"]}, "aliases": ["f"]}
]})";
std::unique_ptr<EntryAdapter> Menus() {
  static const EntryCommands* const commands = new EntryCommands(CommandsOf(kCommands));
  return MakeMenusAdapter(*commands);
}
std::unique_ptr<EntryAdapter> Rules() { return MakeRulesAdapter(config::PatternNormalizer()); }
std::unique_ptr<EntryAdapter> Commands(const Strings& homes = {"/Users/me"}) { return MakeCommandsAdapter(config::SiteNormalizer(), homes); }
std::unique_ptr<EntryAdapter> Layout() { return MakeLayoutAdapter(CommandsOf(kCommands)); }

// "work=NO_GROUP" for every entry that is held back, "work" for the others.
Strings Said(const EntryAdapter& adapter, const std::string& text) {
  Strings said;
  const std::optional<EntryListing> listing = adapter.List(text);
  if (!listing) return {"does not parse"};
  for (const auto& [key, here] : listing->here) said.push_back(EntryIdOf(key) + (here.problem.empty() ? "" : "=" + here.problem) + (here.value.empty() ? " (no value)" : ""));
  return said;
}
std::string Shown(const Strings& strings) {
  std::string all;
  for (const std::string& one : strings) all += "[" + one + "]";
  return all;
}
void Lists(const EntryAdapter& adapter, const std::string& text, const Strings& expected, const std::string& what) {
  const Strings said = Said(adapter, text);
  Check(said == expected, what + ": " + Shown(said));
}

// ============================================================================
// 1. What there is, and what holds it back
// ============================================================================

void TestRules() {
  const auto rules = Rules();
  Check(rules->FileName() == "rules.toml" && rules->Owns({EntryKind::kRule, "a-b"}) && !rules->Owns({EntryKind::kRule, "A"}) && !rules->Owns({EntryKind::kMenu, "a"}), "its file and its entries");
  Lists(*rules, "", {}, "an empty file");
  Lists(*rules, "[rule.", {"does not parse"}, "a file that does not parse");
  Lists(*rules, "rule = 5\n", {"does not parse"}, "nothing can be said of the entries: they are not gone");
  Lists(*rules, "[rule.figma]\nsite = \"figma.com\"\nspace = \"Design\"\n", {"figma"}, "a rule");
  Check(rules->List("[rule.figma]\nspace = \"Design\"\nsite = \"figma.com\"\n")->here.at("cfg.rule.figma").value == R"({"site":"figma.com","space":"Design"})", "its value is what is written");
  Check(rules->List("[rule.a]\nsite = [\"b.c\"]\npin_to = { space = \"Work\", folder = [\"In\"] }\norder = 3\n")->here.at("cfg.rule.a").value == R"({"order":3,"pin_to":{"folder":["In"],"space":"Work"},"site":["b.c"]})",
        "a table in a rule is a field of it");
  Lists(*rules, "[rule.a]\nsite = \"b.c\"\npeek = true\n[rule.b]\nsite = \"b.c\"\n[rule.c]\nsite = 4\npeek = true\n[rule.d]\n[rule]\ne = 1\n[rule.f]\nsite = \"b.c\"\npeek = true\nother = 1\n",
        {"a", "b=HAS_MISTAKE", "c=HAS_MISTAKE", "d=HAS_MISTAKE", "e=HAS_MISTAKE (no value)", "f=HAS_MISTAKE"}, "mistakes are there, and held");
  Lists(*rules, "[rule.a]\nsite = \"b.c\"\npeek = true\n[rule.b]\nsite = \"b.c\"\npeek = false\n", {"a", "b"}, "two rules for one page are both in order");
  Lists(*rules, "[rule.\"Not An Id\"]\nsite = \"b.c\"\npeek = true\n", {}, "a name that is no id is no entry");
  Lists(*rules, "[rule.a]\nsite = \"b.c\"\norder = 1.5\npeek = true\n", {"a=HAS_MISTAKE (no value)"}, "what no record can hold");
  Lists(*rules, "[rule.a]\ntitle = \"ghp_0123456789abcdefghijklmnopqrstuvwxyz\"\npeek = true\n[rule.b]\ncontains = \"x.y/?page=2\"\npeek = true\n", {"a=HOLDS_SECRET", "b"}, "a text that looks like a secret");
  Lists(*rules, "[rule.a]\nsite = \"b.c\"\npin_to = { space = \"ghp_0123456789abcdefghijklmnopqrstuvwxyz\" }\n", {"a=HOLDS_SECRET"}, "also deeper");
  std::string many;
  for (size_t i = 0; i < config::kMaxRules + 2; ++i) many += "[rule.r" + std::to_string(1000 + i) + "]\nsite = \"b.c\"\npeek = true\norder = " + std::to_string(i) + "\n";
  const Strings said = Said(*rules, many);
  Check(said.size() == config::kMaxRules + 2 && said[config::kMaxRules - 1] == "r1199" && said[config::kMaxRules] == "r1200=TOO_MANY" && said.back() == "r1201=TOO_MANY", "past the limit of the reader");
  Check(rules->List("[rule.a]\nsite = 4\n")->warnings == 1 && rules->List("other = 1\n[rule.a]\nsite = \"b.c\"\npeek = true\n")->warnings == 1, "what the reader leaves out is counted");
}

void TestMenus() {
  const auto menus = Menus();
  Check(menus->FileName() == "menus.toml" && menus->Owns({EntryKind::kMenu, "a.b"}) && !menus->Owns({EntryKind::kMenu, "a-b"}) && !menus->Owns({EntryKind::kRule, "a"}), "its file and its entries");
  Lists(*menus, "", {}, "an empty file");
  Lists(*menus, "[menu.a.b]\ncommand = \"user.build\"\n[menu.a.c]\ncommand = \"tab.archive\"\n", {"a.b=NAMES_PROGRAM", "a.c=NO_GROUP"}, "a program is one without its group too");
  Lists(*menus, "menu = 1\n", {"does not parse"}, "nothing can be said of the entries: they are not gone");
  Lists(*menus, "[menu.work]\ntitle = \"Work\"\n[menu.work.ci]\ntitle = \"CI\"\n[menu.work.ci.run]\ncommand = \"user.docs\"\n[menu.tab.archive]\nhidden = true\n", {"tab.archive", "work", "work.ci", "work.ci.run"}, "each node is an entry");
  const EntryListing listing = *menus->List("[menu.work]\ntitle = \"Work\"\norder = 2\n[menu.work.ci]\ncommand = \"tab.archive\"\n");
  Check(listing.here.at("cfg.menu.work").value == R"({"order":2,"title":"Work"})" && listing.here.at("cfg.menu.work.ci").value == R"({"command":"tab.archive"})", "a table in it is an entry of its own");
  Lists(*menus, "[menu.work.ci]\ncommand = \"tab.archive\"\n", {"work.ci=NO_GROUP"}, "a row without its group; the group is not there");
  Lists(*menus, "[menu.work]\norder = 1\n[menu.work.ci]\ncommand = \"tab.archive\"\n", {"work=HAS_MISTAKE", "work.ci=NO_GROUP"}, "a group without a title takes its rows with it");
  Lists(*menus, "[menu.work]\ncommand = \"tab.archive\"\n[menu.work.ci]\ncommand = \"tab.archive\"\n", {"work", "work.ci=NO_GROUP"}, "a row holds nothing");
  Lists(*menus, "[menu.a]\ncommand = \"user.nobody\"\n[menu.user.nobody]\ntitle = \"N\"\n[menu.tab.done]\ntitle = \"Done\"\n[menu.b]\ncommand = 4\n",
        {"a=UNKNOWN_COMMAND", "b=HAS_MISTAKE", "tab.done=HAS_MISTAKE", "user.nobody=UNKNOWN_COMMAND"}, "a command that is not here, and a mistake");
  Lists(*menus, "[menu.a]\ncommand = \"user.docs\"\n[menu.b]\ncommand = \"user.build\"\n[menu.c]\ncommand = \"user.both\"\n[menu.d]\ncommand = \"user.find\"\n[menu.e]\ncommand = \"url.email\"\n[menu.user.build]\ntitle = \"Make\"\n[menu.user.docs]\ntitle = \"D\"\n",
        {"a", "b=NAMES_PROGRAM", "c=NAMES_PROGRAM", "d=NAMES_PROGRAM", "e=NAMES_PROGRAM", "user.build=NAMES_PROGRAM", "user.docs"}, "what can start a program, by the row or by its new name");
  Lists(*menus, "[menu.a]\ncommand = \"mods.panel.me.notes\"\n[menu.mods.panel.me.notes]\ntitle = \"N\"\n", {"a=NAMES_PROGRAM", "mods.panel.me.notes=NAMES_PROGRAM"}, "a mod's panel, whether or not it is on");
  Lists(*menus, "[menu.a]\ncommand = \"mods.page.me.notes\"\n[menu.mods.page.me.notes]\ntitle = \"N\"\n", {"a=NAMES_PROGRAM", "mods.page.me.notes=NAMES_PROGRAM"}, "a mod's page");
  Lists(*menus, "[menu.a]\ntitle = \"key ghp_0123456789abcdefghijklmnopqrstuvwxyz\"\n", {"a=HOLDS_SECRET"}, "a text that looks like a secret");
  Lists(*menus, "[menu.tab.archive]\n[menu.a]\n[menu.tab]\n[menu.b.c]\n", {}, "a table with nothing in it is no entry");
  Check(menus->List("[menu.tab.archive]\n[menu.a]\n[menu.tab]\n[menu.b.c]\n")->warnings == 0, "and says nothing that counts");
  Lists(*menus, "[menu]\nx = 1\n[menu.work]\ntitle = \"W\"\nci = 5\n[[menu.list]]\ntitle = \"L\"\n", {"list=HAS_MISTAKE (no value)", "work=HAS_MISTAKE", "work.ci=HAS_MISTAKE (no value)", "x=HAS_MISTAKE (no value)"},
        "a value in the place of a node is there: the node is not gone");
  Lists(*menus, "[menu.\"a.b\"]\ntitle = \"T\"\n[menu.A]\ntitle = \"T\"\n[menu.a.b.c.d.e]\ntitle = \"T\"\n", {}, "names that are no ids are no entries");
  Lists(*menus, "[menu.a]\ncommand = \"tab.archive\"\n[menu.tab.archive]\nhidden = true\n", {"a", "tab.archive"}, "a row whose command is hidden is in order");
  std::string many = "[menu.g]\ntitle = \"G\"\n";
  for (size_t i = 0; i < config::kMaxMenuNodes; ++i) many += "[menu.g.r" + std::to_string(1000 + i) + "]\ncommand = \"tab.archive\"\n";
  const Strings said = Said(*menus, many);
  Check(said.size() == config::kMaxMenuNodes + 1 && said[config::kMaxMenuNodes - 1] == "g.r1498" && said.back() == "g.r1499=TOO_MANY", "past the limit of the reader");
}

void TestLayout() {
  const auto layout = Layout();
  Check(layout->FileName() == "layout.toml" && layout->Owns({EntryKind::kPanel, "a-b"}) && layout->Owns({EntryKind::kWidget, "a_b"}) && !layout->Owns({EntryKind::kWidget, "A"}) && !layout->Owns({EntryKind::kRule, "a"}), "its file and its entries");
  Lists(*layout, "", {}, "an empty file");
  Lists(*layout, "[panel.", {"does not parse"}, "a file that does not parse");
  Lists(*layout, "panel = 1\n[widget.a]\nhidden = true\n", {"a"}, "the widgets are there");
  Lists(*layout, "widget = 1\n[panel.a]\nmod = \"x.a\"\n", {"a"}, "and the panels");
  const auto unread = [&](const std::string& text) { return layout->List(text)->unread; };
  Check(unread("panel = 1\n[widget.a]\nhidden = true\n") == std::set<EntryKind>{EntryKind::kPanel} && unread("widget = 1\n") == std::set<EntryKind>{EntryKind::kWidget} &&
            unread("widget = 1\npanel = []\n").size() == 2 && unread("[panel]\n").empty(),
        "nothing can be said of the others: they are not gone");
  // `open_at_start` is no part of what is compared or sent.
  const auto value = [&](const std::string& text, const char* key) { return layout->List(text)->here.at(key).value; };
  Check(value("[panel.notes]\nmod = \"alex.notes\"\nwidth = 420\n", "cfg.panel.notes") == R"({"mod":"alex.notes","width":420})", "a panel's value is its fields");
  for (const char* own : {"open_at_start = true\n", "open_at_start = false\n"}) Check(value(std::string("[panel.notes]\nmod = \"alex.notes\"\n") + own + "width = 420\n", "cfg.panel.notes") == R"({"mod":"alex.notes","width":420})", "without the one that stays here");
  Lists(*layout, "[panel.a]\nmod = \"x.a\"\nopen_at_start = \"yes\"\n[panel.b]\nmod = \"x.b\"\nwidth = 5\n[panel.c]\nside = \"left\"\n[panel.d]\nmod = \"x.d\"\nkey = \"cmd+k\"\n[panel]\ne = 1\n[panel.f]\nmod = \"x.d\"\n",
        {"a=HAS_MISTAKE", "b=HAS_MISTAKE", "c=HAS_MISTAKE", "d=HAS_MISTAKE", "e=HAS_MISTAKE (no value)", "f=SAME_MOD"}, "mistakes, and a field that does nothing, and a second panel for one mod");
  Lists(*layout, "[panel.\"Not An Id\"]\nmod = \"x.a\"\n[widget.\"No\"]\nhidden = true\n", {}, "a name that is no id is no entry");
  const std::string line = "slot = \"sidebar.top\"\nsource = \"mod:alex.pomodoro/timer\"\n";
  Lists(*layout, "[widget.a]\n" + line + "[widget.b]\nhidden = true\n[widget.c]\nhidden = true\n" + line, {"a", "b", "c"}, "a mod's line, one that only hides, and one that is hidden");
  // A program is this computer's own, whatever else is there, and also when the rest has a mistake.
  Lists(*layout, "[widget.a]\nslot = \"sidebar.top\"\nexec = [\"scripts/x\"]\n[widget.b]\nhidden = true\nslot = \"sidebar.top\"\nexec = [\"scripts/x\"]\n[widget.c]\nexec = 4\n[widget.d]\nexec = [\"scripts/x\"]\n" + line,
        {"a=STAYS_HERE", "b=STAYS_HERE", "c=STAYS_HERE", "d=STAYS_HERE"}, "what names a program stays");
  Lists(*layout, "[widget.a]\nhidden = false\n[widget.b]\nslot = \"sidebar.top\"\n[widget.c]\nsource = \"mod:alex.pomodoro/timer\"\n[widget.d]\nlater = 1\n" + line + "[widget.e]\ninterval = \"5m\"\n" + line + "[widget.f]\nslot = \"sidebar.top\"\nsource = \"clock\"\n[widget.g]\non_click = \"user.build\"\n" + line,
        {"a=HAS_MISTAKE", "b=HAS_MISTAKE", "c=HAS_MISTAKE", "d=HAS_MISTAKE", "e=HAS_MISTAKE", "f=HAS_MISTAKE", "g=HAS_MISTAKE"}, "mistakes: a mod's line has no program, no interval and no click of its own");
  Lists(*layout, "[widget.a]\ntitle = \"ghp_0123456789abcdefghijklmnopqrstuvwxyz\"\n" + line, {"a=HOLDS_SECRET"}, "a text that looks like a secret");
  Lists(*layout, "[panel.a]\nmod = \"xoxb-1234567890abc.notes\"\n", {"a=HOLDS_SECRET"}, "also in a panel");
  std::string full;
  for (size_t i = 0; i < config::kMaxWidgetsPerSlot; ++i) full += "[widget.w" + std::to_string(i) + "]\n" + line;
  Lists(*layout, full + "[widget.x]\n" + line + "[widget.y]\nslot = \"sidebar.bottom\"\nsource = \"mod:a.b/c\"\n", {"w0", "w1", "w2", "w3", "w4", "w5", "x=TOO_MANY", "y"}, "past the most of one slot");
  std::string programs;
  for (size_t i = 0; i < config::kMaxWidgetsPerSlot; ++i) programs += "[widget.w" + std::to_string(i) + "]\nslot = \"sidebar.top\"\nexec = [\"scripts/x\"]\non_click = \"user.docs\"\n";
  Lists(*layout, programs + "[widget.x]\n" + line, {"w0=STAYS_HERE", "w1=STAYS_HERE", "w2=STAYS_HERE", "w3=STAYS_HERE", "w4=STAYS_HERE", "w5=STAYS_HERE", "x=TOO_MANY"}, "programs take room too, with the commands they click");
  std::string panels;
  for (size_t i = 0; i <= config::kMaxPanels; ++i) panels += "[panel.p" + std::to_string(100 + i) + "]\nmod = \"x.p" + std::to_string(i) + "\"\n";
  const Strings said = Said(*layout, panels);
  Check(said.size() == config::kMaxPanels + 1 && said[config::kMaxPanels - 1] == "p111" && said.back() == "p112=TOO_MANY", "past the most panels: " + Shown(said));
  Check(layout->List("[hook.a]\nrun = \"x\"\n[panel.a]\nside = 4\n")->warnings == 2, "what the reader leaves out is counted");
}

std::string FileOf(const std::string& entries) { return "{\"commands\": [" + entries + "]}"; }
std::string EntryOf(const std::string& id, const std::string& fields) { return "{\"id\": \"" + id + "\", " + fields + "}"; }

void TestCommands() {
  const auto commands = Commands();
  Check(commands->FileName() == "commands.jsonc" && commands->Owns({EntryKind::kCommand, "user.a.b"}) && !commands->Owns({EntryKind::kCommand, "crescent.a"}) &&
            !commands->Owns({EntryKind::kCommand, "user." + std::string(55, 'x')}) && !commands->Owns({EntryKind::kMenu, "user.a"}),
        "its file and its entries");
  for (const char* empty : {"{}", "{\"commands\": []}", "{\"commands\": null}", "// mine\n{ /* none */ }\n"}) Lists(*commands, empty, {}, std::string("no commands: ") + empty);
  for (const char* broken : {"{", "[]", "5", "{\"commands\": 5}", "{\"commands\": {\"id\": \"user.a\"}}"}) Lists(*commands, broken, {"does not parse"}, std::string("nothing can be said of the entries: they are not gone: ") + broken);
  const std::string page = R"("title": "T", "url": "https://a.example/")";
  Check(commands->List(FileOf(R"({"url": "https://a.example/?q={query}", "id": "user.a", "aliases": ["w"], "title": "T", "sites": null})"))->here.at("cfg.cmd.user.a").value == R"({"aliases":["w"],"title":"T","url":"https://a.example/?q={query}"})",
        "its value is what is written, without the id and what is null");
  Lists(*commands,
        FileOf(EntryOf("user.open", R"("title": "T", "open": {"url": "https://a.example/", "in": "split"})") + "," +
               EntryOf("user.steps", R"("title": "T", "steps": ["tab.duplicate", {"wait_ms": 50}, {"open": {"url": "https://a.example/"}}, {"command": "tab.archive", "optional": true}])")),
        {"user.open", "user.steps"}, "the other two sorts");
  const std::string own = EntryOf("user.a", page) + ",";
  const auto lists = [&](const std::string& fields, const std::string& said, const std::string& what) { Lists(*commands, FileOf(own + EntryOf("user.z", fields)), {"user.a", "user.z" + said}, what); };
  lists(R"("title": "T", "run": ["/usr/bin/true"])", "=NAMES_PROGRAM", "a program");
  lists(R"("title": "T", "provider": {"run": ["/usr/bin/true", "{query}"]})", "=NAMES_PROGRAM", "a provider");
  lists(page + R"(, "secrets": ["A"])", "=NAMES_PROGRAM", "secrets");
  lists(page + R"(, "timeout": 5)", "=NAMES_PROGRAM", "a time limit");
  lists(R"("title": "T", "open": {"path": "~/x"})", "=NAMES_PROGRAM", "a file");
  lists(R"("title": "T", "steps": ["tab.archive", {"open": {"path": "~/x"}}])", "=NAMES_PROGRAM", "a file in a step");
  lists(R"("title": "T", "steps": ["tab.archive", {"run": ["/usr/bin/true"]}])", "=NAMES_PROGRAM", "a program in a step");
  lists(R"("title": "T", "steps": [{"mode": "focus"}])", "=STAYS_HERE", "a mode");
  lists(R"("title": "T", "steps": ["user.a"])", "=RUNS_OWN", "a command of the person's own");
  lists(R"("title": "T", "steps": [{"command": " crescent.x ", "optional": true}])", "=RUNS_OWN", "or one that Crescent ships");
  lists(R"("title": "T", "steps": ["no.such"])", "=UNKNOWN_COMMAND", "no command");
  lists("\"title\": \"T\", \"url\": \"https://b\u00e4nk.example/\"", "=FOREIGN_SITE", "a site in other letters");
  lists("\"title\": \"T\", \"steps\": [{\"open\": {\"url\": \"https://b\u00e4nk.example/\"}}]", "=FOREIGN_SITE", "also in a step");
  lists(page + R"(, "aliases": ["a.example"])", "=ADDRESS_WORD", "a word that can pass for an address");
  lists(R"("title": 4, "url": "https://a.example/")", "=HAS_MISTAKE", "a mistake");
  lists(R"("title": "T")", "=HAS_MISTAKE", "nothing that it does");
  lists(R"("title": "T", "url": "javascript:0")", "=HAS_MISTAKE", "no web address");
  lists(R"("title": "ghp_0123456789abcdefghijklmnopqrstuvwxyz", "url": "https://a.example/")", "=HOLDS_SECRET", "a text that looks like a secret");
  lists(R"("title": "T", "url": "https://a.example/?token=ghp_0123456789abcdefghijklmnopqrstuvwxyz")", "=HOLDS_SECRET", "also in an address");
  lists(R"("title": "T", "url": "https://a.example/?at=/Users/me/x")", "=NAMES_HOME", "the home folder");
  lists(R"("title": "T", "url": "https://a.example/?at=%2FUsers%2Fme%2Fx")", "=NAMES_HOME", "in the escapes of an address");
  lists(R"("title": "T", "url": "https://a.example/?at=/Users/meadow")", "", "and not somebody else's");
  Lists(*Commands({}), FileOf(EntryOf("user.a", page)), {"user.a=HOME_NOT_KNOWN"}, "nothing is sent while the home folder is not known");
  Lists(*commands, FileOf(own + EntryOf("user.a", page)), {"user.a=HAS_MISTAKE (no value)"}, "twice: which of the two is meant cannot be told");
  Lists(*commands, FileOf(EntryOf("user.", page) + "," + EntryOf("user.A", page) + "," + EntryOf("crescent.x", page) + "," + EntryOf("other", page) + R"(, 5, {"title": "T"})"), {}, "names that are no id of the person's");
  const std::string longest = "user." + std::string(51, 'x');
  Lists(*commands, FileOf(EntryOf(longest, page) + "," + EntryOf(longest + "yyyyyyyy", page)), {longest, longest + "yyyyyyyy=NAME_TOO_LONG (no value)"}, "the longest name that syncs, and the longest one that is read");
  std::string many;
  for (size_t i = 0; i <= config::kMaxCommandEntries; ++i) many += EntryOf("user.r" + std::to_string(1000 + i), page) + ",";
  const Strings said = Said(*commands, FileOf(many));
  Check(said.size() == config::kMaxCommandEntries + 1 && said[config::kMaxCommandEntries - 1] == "user.r1199" && said.back() == "user.r1200=TOO_MANY", "past the limit of the reader");
}

// ============================================================================
// 2. Which records are taken
// ============================================================================

void TestTakes() {
  const auto menus = Menus(), bare = MakeMenusAdapter(EntryCommands()), rules = Rules();
  const auto takes = [](const EntryAdapter& adapter, EntryKind kind, const std::string& id, const std::string& value) { return adapter.Takes({kind, id}, value); };
  const EntryKind menu = EntryKind::kMenu, rule = EntryKind::kRule;
  for (const EntryAdapter* const adapter : {menus.get(), bare.get()}) {  // it does not depend on commands.jsonc: what is missing can be mended
    Check(takes(*adapter, menu, "work", R"({"title":"Work"})") && takes(*adapter, menu, "work.a.b.c", R"({"command":"tab.archive"})"), "a group, and a row below others");
    Check(takes(*adapter, menu, "work.x", R"({"command":"user.nobody"})") && takes(*adapter, menu, "work.x", R"({"command":"user.build"})") && takes(*adapter, menu, "user.nobody", R"({"hidden":true})"), "any command");
    Check(takes(*adapter, menu, "tab.archive", R"({"aliases":["done"],"hidden":false,"title":"Done"})"), "an override");
    for (const char* bad : {R"({"title":""})", R"({"order":1})", R"({"title":"T","later":1})", R"({"title":"T","child":{"title":"T"}})", R"({"title":4})", "4", "\"x\"", "{", "[]"}) Check(!takes(*adapter, menu, "work", bad), std::string("not a group: ") + bad);
    Check(!takes(*adapter, menu, "tab.archive", R"({"order":1})") && !takes(*adapter, menu, "tab.no_such", R"({"title":"T"})") && !takes(*adapter, menu, "A", R"({"title":"T"})") && !takes(*adapter, rule, "a", R"({"title":"T"})"), "not an override, not an id, another file's");
  }
  Check(takes(*rules, rule, "a", R"({"peek":true,"site":"b.c"})") && !takes(*rules, rule, "a", R"({"peek":true})") && !takes(*rules, rule, "a", R"({"later":1,"peek":true,"site":"b.c"})") && !takes(*rules, menu, "a", R"({"peek":true,"site":"b.c"})") &&
            !takes(*rules, rule, "a", "true"),
        "rules");
  const auto layout = Layout();
  const EntryKind panel = EntryKind::kPanel, widget = EntryKind::kWidget;
  Check(takes(*layout, panel, "a", R"({"mod":"alex.notes","side":"left","width":420})") && takes(*layout, widget, "a", R"({"hidden":true})") && takes(*layout, widget, "a", R"({"slot":"sidebar.top","source":"mod:alex.notes/x","title":"T"})"), "a panel, and the two sorts of widgets");
  for (const char* bad : {R"({"mod":"alex.notes","open_at_start":true})", R"({"mod":"alex.notes","open_at_start":false})", R"({"side":"left"})", R"({"mod":"alex.notes","width":5})", R"({"mod":"alex.notes","later":1})", R"({"key":"cmd+k","mod":"alex.notes"})", "4"}) {
    Check(!takes(*layout, panel, "a", bad), std::string("not a panel: ") + bad);
  }
  for (const char* bad : {R"({"exec":["scripts/x"],"slot":"sidebar.top"})", R"({"exec":["scripts/x"],"hidden":true})", R"({"exec":["scripts/x"],"slot":"sidebar.top","source":"mod:alex.notes/x"})", R"({"hidden":false})", R"({"slot":"sidebar.top"})",
                          R"({"slot":"sidebar.top","source":"clock"})", R"({"on_click":"user.build","slot":"sidebar.top","source":"mod:alex.notes/x"})", R"({"secrets":["A"],"slot":"sidebar.top","source":"mod:alex.notes/x"})"}) {
    Check(!takes(*layout, widget, "a", bad), std::string("not a widget that travels: ") + bad);
  }
  const auto commands = Commands();
  const EntryKind command = EntryKind::kCommand;
  Check(takes(*commands, command, "user.a", R"({"title":"T","url":"https://a.example/"})") && takes(*Commands({}), command, "user.a", R"({"title":"T","url":"https://a.example/?at=/Users/me"})"), "a page, wherever the home folder is");
  Check(!takes(*commands, command, "crescent.a", R"({"title":"T","url":"https://a.example/"})") && !takes(*commands, menu, "user.a", R"({"title":"T","url":"https://a.example/"})"), "not an id of the person's, another file's");
  for (const char* bad : {R"({"run":["/usr/bin/true"],"title":"T"})", R"({"run":["/usr/bin/true"],"title":"T","url":"https://a.example/"})", R"({"provider":{"run":["/usr/bin/true","{query}"]},"title":"T"})", R"({"open":{"path":"/x"},"title":"T"})",
                          R"({"steps":["user.b"],"title":"T"})", R"({"steps":["crescent.b"],"title":"T"})", R"({"steps":[{"mode":"focus"}],"title":"T"})", R"({"steps":["no.such"],"title":"T"})", R"({"secrets":["A"],"title":"T","url":"https://a.example/"})",
                          R"({"aliases":["a.b"],"title":"T","url":"https://a.example/"})", R"({"title":"T","url":"file:///x"})", R"({"title":"T"})", R"({"later":1,"title":"T","url":"https://a.example/"})", R"({"id":"user.b","title":"T","url":"https://a.example/"})", "4", "{"}) {
    Check(!takes(*commands, command, "user.a", bad), std::string("not a command that travels: ") + bad);
  }
  // A step that turns a mod on starts what is in it, whatever the shape of the row says.
  Check(!takes(*commands, command, "user.a", R"({"steps":["mods.panel.me.notes"],"title":"T"})"), "a mod's panel");
}

// ============================================================================
// 3. Random files
// ============================================================================

// The widget that every random layout.toml has: a program, which stays.
constexpr char kProgram[] = "widget.program";

// The second reader. It knows what the generator and the editor write, one key a line, and nothing else of TOML. A value becomes canonical JSON.
struct Second {
  std::string_view left;
  void Space() {
    while (!left.empty() && left.front() == ' ') left.remove_prefix(1);
  }
  bool Eat(char c) {
    Space();
    if (left.empty() || left.front() != c) return false;
    left.remove_prefix(1);
    return true;
  }
  std::string Word() {
    Space();
    size_t end = 0;
    while (end < left.size() && (std::isalnum(static_cast<unsigned char>(left[end])) || left[end] == '_' || left[end] == '-')) ++end;
    std::string word(left.substr(0, end));
    left.remove_prefix(end);
    return word;
  }
  std::string Value() {
    Space();
    if (Eat('"')) {
      const size_t end = left.find('"');
      std::string text = "\"" + std::string(left.substr(0, end)) + "\"";
      left.remove_prefix(end + 1);
      return text;
    }
    if (Eat('[')) {
      std::string all = "[";
      while (!Eat(']')) {
        all += (all.size() > 1 ? "," : "") + Value();
        Eat(',');
      }
      return all + "]";
    }
    if (Eat('{')) {
      Texts fields;
      while (!Eat('}')) {
        const std::string key = Word();
        Eat('=');
        fields[key] = Value();
        Eat(',');
      }
      return Table(fields);
    }
    return Word();
  }
  static std::string Table(const Texts& fields) {
    std::string all = "{";
    for (const auto& [key, value] : fields) all += (all.size() > 1 ? "," : "") + ("\"" + key + "\":") + value;
    return all + "}";
  }
};
Strings LinesOf(const std::string& text) {
  Strings lines;
  size_t from = 0;
  while (from < text.size()) {
    const size_t end = std::min(text.find('\n', from), text.size());
    lines.push_back(text.substr(from, end - from));
    from = end + 1;
  }
  return lines;
}
std::string HeaderOf(const std::string& line) { return line.starts_with("[") ? line.substr(1, line.find(']') - 1) : std::string(); }
// `own` gets each `open_at_start` of a panel: it is no part of the entry.
std::map<std::string, std::string> SecondRead(const std::string& text, Texts* own = nullptr) {
  std::map<std::string, Texts> tables;
  std::string table;
  for (const std::string& line : LinesOf(text)) {
    if (const std::string header = HeaderOf(line); !header.empty()) {
      table = header;
      tables[table];
    } else if (!line.empty() && line.front() != '#') {
      Second second{line};
      const std::string key = second.Word();
      second.Eat('=');
      tables[table][key] = second.Value();
    }
  }
  Texts entries;
  for (auto& [name, fields] : tables) {
    if (name == kProgram) continue;
    if (name.starts_with("panel.") && fields.count("open_at_start")) {
      if (own) (*own)[name] = fields["open_at_start"];
      fields.erase("open_at_start");
    }
    entries["cfg." + name] = Second::Table(fields);
  }
  return entries;
}
// The lines outside of the entry: it is its header, all up to the next one, and the comment directly above it. `own` gets the comments in it, and `stay` the ones among them that no edit may
// lose: all of them, but for a removal only the ones after the last key.
Strings Outside(const std::string& text, const std::string& name, bool removed, std::set<std::string>* own_comments, std::set<std::string>* stay) {
  const Strings lines = LinesOf(text);
  std::vector<bool> own(lines.size());
  for (size_t i = 0; i < lines.size(); ++i) {
    if (HeaderOf(lines[i]) != name) continue;
    size_t last = i, end = i + 1;
    for (; end < lines.size() && HeaderOf(lines[end]).empty(); ++end) {
      if (!lines[end].empty() && lines[end].front() != '#') last = end;
    }
    size_t start = i;
    while (start > 0 && lines[start - 1].starts_with("#")) --start;
    for (size_t j = start; j < end; ++j) {
      own[j] = true;
      if (!lines[j].starts_with("#")) continue;
      own_comments->insert(lines[j]);
      if (!removed || j > last) stay->insert(lines[j]);
    }
  }
  Strings left;
  for (size_t i = 0; i < lines.size(); ++i) {
    if (!own[i] && !lines[i].empty()) left.push_back(lines[i]);
  }
  return left;
}

enum class Which { kRules, kMenus, kLayout };

// Values of a field, as they may be written.
struct Field {
  const char* key;
  Strings values;
};
const std::vector<Field>& Fields(Which which, const std::string& id) {
  static const std::vector<Field>* const rule = new std::vector<Field>{{"title", {"\"Review\"", "\"Tr\u00e4um\""}}, {"tagged", {"\"later\""}}, {"space", {"\"Work\"", "\"Home\""}}, {"peek", {"true", "false"}}, {"keep_loaded", {"true"}},
                                                                       {"pin_to", {"{ space = \"Work\" }", "{space=\"Work\",folder=[\"In\",\"Out\"]}", "\"Work/In\""}}, {"tag", {"[\"+later\"]", "[\"+a\", \"-b\"]"}}, {"order", {"1", "20", "-3"}}};
  static const std::vector<Field>* const group = new std::vector<Field>{{"hidden", {"true", "false"}}, {"aliases", {"[\"w\"]", "[ \"a\" , \"b\" ]", "[]"}}, {"order", {"1", "20", "-3"}}};
  static const std::vector<Field>* const panel = new std::vector<Field>{{"side", {"\"left\"", "\"right\""}}, {"width", {"360", "420", "1200"}}};
  static const std::vector<Field>* const widget = new std::vector<Field>{{"title", {"\"Timer\"", "\"Tr\u00e4um\""}}, {"order", {"1", "20", "-3"}}, {"hidden", {"true", "false"}}};
  if (which == Which::kLayout) return id.starts_with("panel.") ? *panel : *widget;
  return which == Which::kMenus ? *group : *rule;
}

struct Chance {
  std::mt19937 random;
  size_t Pick(size_t n) { return static_cast<size_t>(random() % n); }
  bool Percent(unsigned percent) { return random() % 100 < percent; }
  std::string One(const Strings& of) { return of[Pick(of.size())]; }
};
// The fields of a good entry, in any order.
std::vector<std::pair<std::string, std::string>> GoodFields(Chance* chance, Which which, const std::string& id) {
  std::vector<std::pair<std::string, std::string>> fields;
  const bool menus = which == Which::kMenus;
  const bool row = menus && id.find("row") != std::string::npos;
  if (which == Which::kLayout) {
    if (id.starts_with("panel.")) {
      std::string mod = id.substr(6);
      std::erase_if(mod, [](char c) { return c == '_' || c == '-'; });
      fields.emplace_back("mod", "\"alex." + mod + "\"");
    } else if (chance->Percent(20)) {
      return {{"hidden", "true"}};
    } else {
      fields.emplace_back("slot", chance->One({"\"sidebar.top\"", "\"sidebar.bottom\""}));
      fields.emplace_back("source", chance->One({"\"mod:alex.pomodoro/timer\"", "\"mod:alex.clock/face\""}));
    }
  } else if (menus) {
    if (row) fields.emplace_back("command", chance->One({"\"tab.archive\"", "\"user.docs\"", "\"tab.duplicate\""}));
    if (!row || chance->Percent(50)) fields.emplace_back("title", chance->One({"\"Work\"", "\"Stand-up\"", "\"Fr\u00fchst\u00fcck\""}));
  } else {
    fields.emplace_back("site", chance->One({"\"figma.com\"", "[\"a.example\", \"b.example\"]"}));
    fields.emplace_back("archive_after", chance->One({"\"24h\"", "\"never\""}));
  }
  for (const Field& field : Fields(which, id)) {
    if (chance->Percent(30)) fields.emplace_back(field.key, chance->One(field.values));
  }
  std::shuffle(fields.begin(), fields.end(), chance->random);
  return fields;
}

void TestRandomFiles(Which which) {
  const bool menus = which == Which::kMenus, layout = which == Which::kLayout;
  const std::unique_ptr<EntryAdapter> adapter = menus ? Menus() : layout ? Layout() : Rules();
  const std::string prefix = menus ? "menu." : layout ? "" : "rule.";
  const Strings ids = menus ? Strings{"a", "a.row1", "a.b", "a.b.row1", "a.b.row2", "c", "c.row1", "row9"} : layout ? Strings{"panel.notes", "panel.x_y", "panel.z-1", "widget.timer", "widget.notes", "widget.z"} : Strings{"figma", "jira-1", "news", "x_y", "z"};
  Chance chance{std::mt19937(menus ? 7u : layout ? 11u : 5u)};
  int edits = 0, refused = 0, same = 0;
  for (int run = 0; run < 1500; ++run) {
    int comments = 0;
    const auto comment = [&] { return "# note " + std::to_string(++comments) + " = \"kept\"\n"; };
    std::string text = chance.Percent(50) ? comment() + "\n" : "";
    std::map<std::string, std::string> model;
    Strings order;
    Texts opens;  // the panels' `open_at_start`
    if (layout) text += "[" + std::string(kProgram) + "]\nslot = \"sidebar.top\"  # mine\nexec = [\"scripts/x\"]\n" + comment();
    for (const std::string& id : ids) {
      // A row or a group only where its group is, so that every entry of the file is in order.
      const size_t dot = id.rfind('.');
      if (chance.Percent(35) || (menus && dot != std::string::npos && std::find(order.begin(), order.end(), id.substr(0, dot)) == order.end())) continue;
      order.push_back(id);
      if (chance.Percent(30)) text += comment();
      if (chance.Percent(20)) text += "\n";
      text += "[" + prefix + id + "]\n";
      Texts fields;
      std::vector<std::pair<std::string, std::string>> written = GoodFields(&chance, which, id);
      if (id.starts_with("panel.") && chance.Percent(50)) {
        opens[id] = chance.One({"true", "false"});
        written.insert(written.begin() + static_cast<std::ptrdiff_t>(chance.Pick(written.size() + 1)), {"open_at_start", opens[id]});
      }
      for (const auto& [key, value] : written) {
        if (chance.Percent(15)) text += comment();
        text += key + (chance.Percent(50) ? " = " : "=") + value + (chance.Percent(20) ? "  # why" : "") + "\n";
        Second second{value};
        if (key != "open_at_start") fields[key] = second.Value();
      }
      model["cfg." + prefix + id] = Second::Table(fields);
      if (chance.Percent(30)) text += comment();
      if (chance.Percent(60)) text += "\n";
    }
    const auto read = [&](const std::string& of) {
      std::map<std::string, std::string> values;
      const std::optional<EntryListing> listing = adapter->List(of);
      if (!listing) return std::map<std::string, std::string>{{"does not parse", of}};
      for (const auto& [key, here] : listing->here) {
        if (key != "cfg." + std::string(kProgram) || here.problem != kEntryStaysHere) values[key] = here.value + here.problem;
      }
      return values;
    };
    Check(read(text) == model && SecondRead(text) == model && adapter->List(text)->warnings == 0, "both readers read what was written:\n" + text);
    const std::string id = chance.One(ids);
    const std::string key = "cfg." + prefix + id;
    std::optional<std::string> value;
    std::map<std::string, std::string> expected = model;
    if (chance.Percent(70)) {
      Texts fields;
      for (const auto& [name, written] : GoodFields(&chance, which, id)) {
        Second second{written};
        fields[name] = second.Value();
      }
      value = Second::Table(fields);
      Check(adapter->Takes(*ParseEntryKey(key), *value), "a good value: " + *value);
      expected[key] = *value;
    } else {
      expected.erase(key);
    }
    const std::optional<std::string> after = adapter->Edit(text, *ParseEntryKey(key), value);
    if (!after) {
      ++refused;
      continue;
    }
    ++edits;
    same += *after == text;
    Texts opens_now;
    if (!value) opens.erase(id);
    Check(SecondRead(*after, &opens_now) == expected, "the entry has the new value, and no other changes: " + key + " " + value.value_or("out") + "\n" + text + "----\n" + *after);
    Check(opens_now == opens, "and what stays on this computer is as it was: " + key + "\n" + text + "----\n" + *after);
    std::set<std::string> own, stay, unused;
    const Strings before = Outside(text, prefix + id, !value, &own, &stay);
    Strings now = Outside(*after, prefix + id, !value, &unused, &unused);
    std::erase_if(now, [&](const std::string& line) { return own.count(line) != 0; });  // after a removal they are another entry's neighbours
    Check(now == before, "every other line stays: " + key + "\n" + text + "----\n" + *after);
    Check(std::all_of(stay.begin(), stay.end(), [&](const std::string& line) { return after->find(line) != std::string::npos; }), "and every comment: " + key + "\n" + text + "----\n" + *after);
    Check((*after == text) == (expected == model), "nothing changes only when nothing had to");
  }
  std::printf("%s: %d edits, %d refused, %d with nothing to do\n", menus ? "menus" : layout ? "layout" : "rules", edits, refused, same);
  Check(edits > 1200 && refused < 200, "most edits can be made");
  if (layout) {
    const std::string panel = *Layout()->Edit("# mine\n", {EntryKind::kPanel, "notes"}, R"({"mod":"alex.notes","side":"left","width":420})");
    const std::string both = *Layout()->Edit(panel, {EntryKind::kWidget, "timer"}, R"({"order":2,"slot":"sidebar.top","source":"mod:alex.pomodoro/timer","title":"Timer"})");
    Check(both == "# mine\n\n[panel.notes]\nmod = \"alex.notes\"\nside = \"left\"\nwidth = 420\n\n[widget.timer]\nslot = \"sidebar.top\"\ntitle = \"Timer\"\nsource = \"mod:alex.pomodoro/timer\"\norder = 2\n",
          "new entries are written in the order of the manual:\n" + both);
    return;
  }
  // What the editor does not change it refuses.
  for (const char* written : {"rule.a.site = \"b.c\"\nrule.a.peek = true\n", "[rule]\na = { site = \"b.c\", peek = true }\n"}) {
    Check(Rules()->List(written)->here.at("cfg.rule.a").problem.empty() && !Rules()->Edit(written, {EntryKind::kRule, "a"}, R"({"peek":false,"site":"b.c"})") && !Rules()->Edit(written, {EntryKind::kRule, "a"}, std::nullopt),
          "written in a way Crescent does not change");
  }
  const std::string fresh = *Rules()->Edit("# mine\n", {EntryKind::kRule, "a"}, R"({"order":2,"pin_to":{"folder":["In"],"space":"Work"},"site":"b.c"})");
  Check(fresh == "# mine\n\n[rule.a]\nsite = \"b.c\"\npin_to = { space = \"Work\", folder = [\"In\"] }\norder = 2\n", "a new entry is written in the order of the manual:\n" + fresh);
}

// commands.jsonc is JSON with comments. The second reader takes the comments and the last commas out and gives the rest to the protocol's own parser.
Texts SecondCommands(const std::string& text) {
  std::string plain;
  bool in_text = false;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '"') in_text = !in_text;
    if (!in_text && text.compare(i, 2, "//") == 0) {
      while (i < text.size() && text[i] != '\n') ++i;
      continue;
    }
    if (!in_text && (text[i] == ']' || text[i] == '}')) {
      while (!plain.empty() && std::isspace(static_cast<unsigned char>(plain.back()))) plain.pop_back();
      if (!plain.empty() && plain.back() == ',') plain.pop_back();
    }
    plain += text[i];
  }
  ParseOptions options;
  options.strict_keys = false;
  Texts entries;
  const Json file = ParseJson(plain, options);
  const Json* const list = file.Get("commands");
  if (!list) return entries;
  for (Json entry : list->items()) {
    const std::string id = entry.Get("id")->as_string();
    entry.Erase("id");
    entries["cfg.cmd." + id] = CanonicalJson(entry);
  }
  return entries;
}

void TestRandomCommands() {
  const std::unique_ptr<EntryAdapter> adapter = Commands();
  const Strings ids = {"user.a", "user.a.b", "user.b_2", "user.docs", "user.z"};
  Chance chance{std::mt19937(13u)};
  const auto fields_of = [&] {
    Strings fields = {"\"title\": " + chance.One({"\"Docs\"", "\"Tr\u00e4um, {wirklich}\"", "\"a // b\""})};
    fields.push_back(chance.One({R"("url": "https://a.example/?q={query}")", R"("url":"https://b.example/")", R"("open": {"url": "https://a.example/", "in": "split"})", R"("steps": ["tab.duplicate", {"wait_ms": 50}, {"command": "tab.archive", "optional": true}])",
                                 R"("steps": [{"open": {"url": "https://a.example/"}}])"}));
    if (fields.back().find("{query}") != std::string::npos) {
      fields.push_back(R"("aliases": ["q"])");
    } else if (chance.Percent(30)) {
      fields.push_back(R"("aliases": ["d", "docs"])");
    }
    if (chance.Percent(30)) fields.push_back(R"("sites": ["a.example"])");
    if (fields[1].find("steps") != std::string::npos && chance.Percent(40)) fields.push_back(chance.One({R"("notify": "never")", R"("notify":"always")"}));
    std::shuffle(fields.begin(), fields.end(), chance.random);
    return fields;
  };
  int edits = 0, refused = 0, same = 0;
  for (int run = 0; run < 1500; ++run) {
    int comments = 0;
    const auto comment = [&] { return "// note " + std::to_string(++comments) + ", \"kept\"\n"; };
    std::string text = chance.Percent(50) ? comment() : "";
    text += "{\n";
    if (chance.Percent(30)) text += "  " + comment();
    Texts model;
    std::vector<std::pair<std::string, std::string>> written;  // each entry, as it stands in the file
    Strings order = ids;
    std::shuffle(order.begin(), order.end(), chance.random);
    order.resize(chance.Pick(order.size() + 1));
    const std::string program = R"({"id": "user.program", "title": "P", "run": ["/usr/bin/true"]})";
    text += "\"commands\": [";
    const bool first = chance.Percent(50);
    if (first) text += program + (order.empty() ? "" : ",") + "\n";
    std::set<std::string> outside;  // the comments that belong to no entry's inside
    for (size_t i = 0; i < order.size(); ++i) {
      Strings fields = fields_of();
      fields.insert(fields.begin() + static_cast<std::ptrdiff_t>(chance.Pick(fields.size() + 1)), "\"id\": \"" + order[i] + "\"");
      std::string entry = "{";
      std::string plain = "{";
      for (size_t j = 0; j < fields.size(); ++j) {
        if (chance.Percent(20)) entry += "\n    ";
        if (chance.Percent(10)) entry += comment() + "    ";
        entry += fields[j] + (j + 1 < fields.size() ? ", " : "");
        plain += fields[j] + (j + 1 < fields.size() ? ", " : "");
      }
      entry += chance.Percent(20) ? ",}" : "}";
      plain += "}";
      if (chance.Percent(30)) {
        text += "\n  " + comment();
        outside.insert(std::to_string(comments));
      }
      text += "  " + entry + (i + 1 < order.size() || chance.Percent(30) ? "," : "") + "\n";
      written.emplace_back(order[i], entry);
      model.merge(SecondCommands("{\"commands\": [" + plain + "]}"));
    }
    text += "]" + std::string(chance.Percent(30) ? "," : "") + "\n}" + (chance.Percent(80) ? "\n" : "");
    if (chance.Percent(30)) text += comment();
    const auto read = [&](const std::string& of) {
      Texts values;
      const std::optional<EntryListing> listing = adapter->List(of);
      if (!listing) return Texts{{"does not parse", of}};
      for (const auto& [key, here] : listing->here) {
        if (key != "cfg.cmd.user.program" || here.problem != kEntryNamesProgram) values[key] = here.value + here.problem;
      }
      return values;
    };
    const auto second = [&](const std::string& of) {
      Texts values = SecondCommands(of);
      values.erase("cfg.cmd.user.program");
      return values;
    };
    Check(read(text) == model && second(text) == model, "both readers read what was written:\n" + text);
    const std::string id = chance.One(ids);
    const EntryKey key{EntryKind::kCommand, id};
    Texts expected = model;
    std::optional<std::string> value;
    if (chance.Percent(70)) {
      std::string all;
      for (const std::string& field : fields_of()) all += (all.empty() ? "" : ", ") + field;
      value = SecondCommands("{\"commands\": [{\"id\": \"user.x\", " + all + "}]}").at("cfg.cmd.user.x");
      Check(adapter->Takes(key, *value), "a good value: " + *value);
      expected["cfg.cmd." + id] = *value;
    } else {
      expected.erase("cfg.cmd." + id);
    }
    const std::optional<std::string> after = adapter->Edit(text, key, value);
    if (!after) {
      ++refused;
      continue;
    }
    ++edits;
    same += *after == text;
    const std::string both = id + " " + value.value_or("out") + "\n" + text + "----\n" + *after;
    Check(second(*after) == expected && read(*after) == expected, "the entry has the new value, and no other changes: " + both);
    Check((*after == text) == (expected == model), "nothing changes only when nothing had to: " + both);
    // Every other entry is where it was, with every byte of it, and so is every comment that is not in this entry, or above one that went.
    size_t at = 0;
    if (first) at = after->find(program);
    Check(at != std::string::npos, "the program stays as it is: " + both);
    for (const auto& [other, bytes] : written) {
      if (other == id) continue;
      const size_t found = after->find(bytes, at);
      Check(found != std::string::npos, "every other entry stays: " + both);
      if (found != std::string::npos) at = found;
    }
    const auto mine = std::find_if(written.begin(), written.end(), [&](const auto& one) { return one.first == id; });
    std::string left = text;
    if (mine != written.end()) {
      const size_t start = left.find(mine->second);
      const size_t line = left.rfind('\n', start) + 1;
      const size_t above = line == 0 ? 0 : left.rfind('\n', line - 2) + 1;
      const bool noted = !value && left.compare(above, 5, "  // ") == 0;
      left.erase(start, mine->second.size());
      if (noted) left.erase(above, line - above);
    }
    for (int i = 1; i <= comments; ++i) {
      const std::string note = "// note " + std::to_string(i) + ", \"kept\"\n";
      Check(left.find(note) == std::string::npos || after->find(note) != std::string::npos, "every other comment stays: " + note + both);
    }
  }
  std::printf("commands: %d edits, %d refused, %d with nothing to do\n", edits, refused, same);
  Check(edits > 1400 && refused < 100, "most edits can be made");
  const std::string fresh = *adapter->Edit("", {EntryKind::kCommand, "user.a"}, R"({"aliases":["d"],"title":"Docs","url":"https://a.example/"})");
  Check(fresh == "{\n  \"commands\": [\n    { \"id\": \"user.a\", \"title\": \"Docs\", \"url\": \"https://a.example/\", \"aliases\": [\"d\"] }\n  ]\n}\n", "a new entry is written in the order of the manual:\n" + fresh);
}

// ============================================================================
// 4. The trial of a plan
// ============================================================================

EntryStep Take(const std::string& key, const std::string& value) {
  EntryStep step;
  step.key = key;
  step.action = value.empty() ? Action::kRemove : Action::kTake;
  step.value = value;
  return step;
}
// `seen_by`: the reader at the time of the plan, when it was another one.
Texts Held(const EntryAdapter& adapter, const std::string& text, const std::vector<EntryStep>& steps, const EntryAdapter* seen_by = nullptr) {
  EntryFile file;
  file.state = EntryFileState::kReady;
  file.text = text;
  file.listing = *(seen_by ? *seen_by : adapter).List(text);
  Texts held;
  const std::vector<EntryStep> left = WritableEntrySteps(Provider().table(), adapter, file, steps, &held);
  for (size_t i = 0; i < steps.size(); ++i) Check((left[i].action == Action::kNone) == (held.count(steps[i].key) != 0) && left[i].key == steps[i].key, "what is held does nothing, and the rest is as it was");
  return held;
}

// Between the look and the write a command became a program: its row is not taken out for another computer. The other steps are made.
void TestACommandChangesBeforeTheWrite() {
  const std::string page = R"({"id": "user.docs", "title": "Docs", "url": "https://docs.example/"})", program = R"({"id": "user.docs", "title": "Docs", "run": ["/usr/bin/true"]})";
  const auto then = MakeMenusAdapter(CommandsOf("{\"commands\": [" + page + "]}")), now = MakeMenusAdapter(CommandsOf("{\"commands\": [" + program + "]}"));
  const std::string text = "[menu.docs]\ncommand = \"user.docs\"\n[menu.tab]\ncommand = \"tab.duplicate\"\ntitle = \"T\"\n";
  const EntryStep docs = Take("cfg.menu.docs", ""), tab = Take("cfg.menu.tab", "");
  Check(Held(*then, text, {docs, tab}).empty(), "both can go while it is a page");
  Check(Held(*now, text, {docs, tab}, then.get()) == Texts{{"cfg.menu.docs", kEntryProgramStays}}, "the row that starts a program by now stays, and the other goes");
  Check(Held(*now, text, {tab}, then.get()).empty(), "and holds no step of another row");
  Check(Held(*then, text, {docs, tab}, now.get()).empty(), "and the other way round");
  const std::string grouped = "[menu.g]\ntitle = \"G\"\n[menu.g.docs]\ncommand = \"user.docs\"\n";
  const Texts both = Held(*now, grouped, {Take("cfg.menu.g", ""), Take("cfg.menu.g.docs", "")}, then.get());
  Check(both.size() == 2 && both.at("cfg.menu.g.docs") == kEntryProgramStays, "and its group stays with it");
}

// What the commands of the person's do is not known: a row that names one is not taken out until it is.
void TestCommandsThatCannotBeRead() {
  const std::string text = "[menu.docs]\ncommand = \"user.docs\"\n[menu.tab]\ncommand = \"tab.duplicate\"\ntitle = \"T\"\n";
  const std::vector<EntryStep> gone = {Take("cfg.menu.docs", ""), Take("cfg.menu.tab", "")};
  EntryCommands commands;
  Check(Held(*MakeMenusAdapter(commands), text, gone).empty(), "a command that is on no list goes with its row");
  commands.known = false;
  Check(Held(*MakeMenusAdapter(commands), text, gone) == Texts{{"cfg.menu.docs", kEntryUnknownCommand}}, "one that cannot be looked up keeps it, and only it");
}

// commands.jsonc and local/commands.jsonc have one limit.
void TestRoomForLocalCommands() {
  const auto many = [](const std::string& start, size_t count) {
    std::string entries;
    for (size_t i = 0; i < count; ++i) entries += (i ? "," : "") + EntryOf("user." + start + std::to_string(i), R"("title": "T", "url": "https://a.example/")");
    return FileOf(entries);
  };
  const auto with = [](const std::string& local) { return MakeCommandsAdapter(config::SiteNormalizer(), {"/Users/me"}, config::ParseJsonc(local).value); };
  const std::string value = R"({"title":"New","url":"https://new.example/"})";
  const EntryStep add = Take("cfg.cmd.user.new", value), other = Take("cfg.cmd.user.other", value), replace = Take("cfg.cmd.user.s0", value);
  const size_t most = config::kMaxCommandEntries;
  const Texts too_many = {{"cfg.cmd.user.new", kEntryTooMany}};
  const auto full = with(many("l", most));
  Check(Held(*full, "{}", {add}) == too_many, "local/commands.jsonc has all the room");
  Check(Held(*with(many("l", most - 1)), "{}", {add}).empty(), "room for one");
  Check(Held(*with(many("l", most - 1)), "{}", {add, other}) == Texts{{"cfg.cmd.user.other", kEntryTooMany}}, "and not for two");
  Check(Held(*with(many("l", most - 2)), many("s", 2), {add}) == too_many, "the entries of both files count");
  Check(Held(*with(many("s", most - 1)), many("s", 2), {add}).empty(), "one that is in both counts once");
  Check(Held(*with(many("new", 1).replace(many("new", 1).find("user.new0"), 9, "user.new")), many("s", most - 1), {add}).empty(), "also the one that is added");
  Check(Held(*full, many("s", 1), {replace}).empty(), "an entry that is there can be replaced, past the limit too");
  Check(Held(*full, many("s", 1), {add}) == too_many, "and none added");
  Check(Held(*full, many("s", 1), {Take("cfg.cmd.user.s0", "")}).empty(), "and one taken out");
  std::string chained = many("l", most - 1);
  chained.insert(chained.rfind(']'), "," + EntryOf("user.chain", R"("title": "C", "steps": ["user.gone"])"));
  Check(Held(*with(chained), "{}", {add}) == too_many, "an entry with a step that is gone keeps its place");
  chained.insert(chained.rfind(']'), "," + EntryOf("user.more", R"("title": "M", "url": "https://a.example/")"));
  Check(Held(*with(chained), "{}", {add}) == too_many, "also with one more behind it that is past the limit already");
  Lists(*full, many("s", 1), {"user.s0"}, "what is there is held for nothing");
}

void TestTrials() {
  const auto menus = Menus();
  const std::string group = "[menu.work]\ntitle = \"Work\"\n", row = "[menu.work.ci]\ncommand = \"tab.archive\"\n";
  const EntryStep new_group = Take("cfg.menu.work", R"({"title":"Work"})"), new_row = Take("cfg.menu.work.ci", R"({"command":"tab.duplicate"})");
  const EntryStep no_group = Take("cfg.menu.work", ""), no_row = Take("cfg.menu.work.ci", "");
  const EntryStep other = Take("cfg.menu.tab.archive", R"({"title":"Done"})");
  Check(Held(*menus, "", {new_row, new_group}).empty(), "a row and its group, in whatever order they are named");
  Check(Held(*menus, "", {new_row, other}) == Texts{{"cfg.menu.work.ci", kEntryNoGroup}}, "a row before its group waits, and nothing else does");
  Check(Held(*menus, group + row, {no_group, no_row}).empty(), "a group goes with its row");
  Check(Held(*menus, group + row, {no_group, no_row, Take("cfg.menu.b", R"({"command":"user.nobody"})")}) == Texts{{"cfg.menu.b", kEntryUnknownCommand}}, "also when another entry cannot be written");
  // The table above stays when the last one in it goes: what is left has nothing in it.
  for (const std::string above : {"[menu.tab]\n", "[menu.tab]  # mine\n\n", "# mine\n[menu]\n[menu.tab]\n"}) {
    const EntryStep gone = Take("cfg.menu.tab.archive", "");
    const std::string text = above + "[menu.tab.archive]\ntitle = \"Done\"\n";
    Check(Held(*menus, text, {gone}).empty(), "the last override under a table of its own goes: " + text);
    const std::optional<std::string> left = menus->Edit(text, {EntryKind::kMenu, "tab.archive"}, std::nullopt);
    Check(left && left->find(above.substr(0, above.size() - 1)) == 0 && menus->List(*left)->here.empty(), "and what is above it stays");
    Check(left && Held(*menus, *left, {other}).empty(), "one can come back into it");
  }
  Check(Held(*menus, "[menu.user.docs]\n[menu.user.docs.more]\ntitle = \"T\"\n", {other}).empty(), "a table of an entry of commands.jsonc with nothing in it");
  Check(Held(*menus, group + row, {no_group, other}) == Texts{{"cfg.menu.work", kEntryHoldsRows}}, "a group with a row that stays does not go");
  Check(Held(*menus, group + row, {Take("cfg.menu.work", R"({"command":"tab.duplicate"})")}) == Texts{{"cfg.menu.work", kEntryHoldsRows}}, "and does not become a row");
  Check(Held(*menus, group + row, {Take("cfg.menu.work", R"({"command":"tab.duplicate"})"), no_row}).empty(), "but it does when its row goes too");
  Check(Held(*menus, "", {Take("cfg.menu.a", R"({"command":"user.build"})"), Take("cfg.menu.b", R"({"command":"user.nobody"})"), Take("cfg.menu.c", R"({"command":"user.docs"})"), Take("cfg.menu.user.build", R"({"title":"Docs"})")}) ==
            Texts{{"cfg.menu.a", kEntryNamesProgram}, {"cfg.menu.b", kEntryUnknownCommand}, {"cfg.menu.user.build", kEntryNamesProgram}},
        "what names a program here is not written, and neither is what names nothing");
  Check(Held(*menus, "menu.work.title = \"Work\"\n", {Take("cfg.menu.work", R"({"title":"W"})"), other}) == Texts{{"cfg.menu.work", kEntryNotEditable}}, "one that cannot be edited holds no other");
  Check(Held(*Rules(), "", {Take("cfg.rule.a", R"({"peek":true,"site":"b.c"})"), Take("cfg.menu.a", R"({"title":"T"})")}).empty(), "another file's step is not looked at");
  std::string full;
  for (size_t i = 0; i < config::kMaxRules; ++i) full += "[rule.r" + std::to_string(i) + "]\nsite = \"b.c\"\npeek = true\n";
  Check(Held(*Rules(), full, {Take("cfg.rule.a", R"({"peek":true,"site":"b.c"})"), Take("cfg.rule.r1", R"({"peek":false,"site":"b.c"})")}) == Texts{{"cfg.rule.a", kEntryTooMany}}, "one rule too many");
  Check(Held(*Rules(), full, {Take("cfg.rule.a", R"({"peek":true,"site":"b.c"})"), Take("cfg.rule.r1", "")}).empty(), "and one for one");
  const auto layout = Layout();
  const std::string line = R"({"slot":"sidebar.top","source":"mod:alex.pomodoro/timer"})";
  const std::string notes = "[panel.notes]\nmod = \"alex.notes\"\nopen_at_start = true\n";
  const EntryStep renamed = Take("cfg.panel.mine", R"({"mod":"alex.notes"})");
  Check(Held(*layout, notes, {renamed}) == Texts{{"cfg.panel.mine", kEntrySameMod}}, "a second panel for one mod waits");
  Check(Held(*layout, notes, {renamed, Take("cfg.panel.notes", "")}).empty(), "until the first one goes");
  Check(Held(*layout, notes + "[panel.b]\nmod = \"alex.b\"\n", {Take("cfg.panel.notes", R"({"mod":"alex.b"})")}) == Texts{{"cfg.panel.notes", kEntrySameMod}}, "and one that would take another's mod changes nothing");
  // Two that change their mods work only together, also beside one that cannot be edited, whatever its name.
  const std::string two = "[panel.a]\nmod = \"x.a\"\n[panel.b]\nmod = \"x.b\"\n";
  const EntryStep a_to_b = Take("cfg.panel.a", R"({"mod":"x.b"})"), b_to_a = Take("cfg.panel.b", R"({"mod":"x.a"})");
  Check(Held(*layout, two, {a_to_b, b_to_a}).empty(), "two panels change their mods");
  Check(Held(*layout, "widget.w = { hidden = true }\n" + two, {a_to_b, b_to_a, Take("cfg.widget.w", line)}) == Texts{{"cfg.widget.w", kEntryNotEditable}}, "one that cannot be edited holds neither of them");
  Check(Held(*layout, "widget.w = { hidden = true }\n" + two, {a_to_b, Take("cfg.widget.w", line)}) == Texts{{"cfg.panel.a", kEntrySameMod}, {"cfg.widget.w", kEntryNotEditable}}, "and one alone still waits");
  Check(Held(*layout, "[widget.a]\nslot = \"sidebar.top\"\nexec = [\"scripts/x\"]\n", {Take("cfg.widget.b", R"({"hidden":true})")}).empty(), "a widget that stays holds no other");
  const std::string page = R"({"title":"T","url":"https://a.example/"})";
  const std::string program = FileOf(R"({"id": "user.p", "title": "P", "run": ["/usr/bin/true"]})");
  Check(Held(*Commands(), program, {Take("cfg.cmd.user.a", page), Take("cfg.cmd.user.b", R"({"steps":["tab.archive"],"title":"T"})")}).empty(), "a program that stays holds no command");
  Check(Held(*Commands(), program, {Take("cfg.cmd.user.a", page), Take("cfg.cmd.user.b", R"({"title":"ghp_0123456789abcdefghijklmnopqrstuvwxyz","url":"https://a.example/"})")}) == Texts{{"cfg.cmd.user.b", kEntryHoldsSecret}}, "one that looks like a secret is not written, and holds no other");
  Check(Held(*Commands(), FileOf(EntryOf("user.a", R"("title": "T", "url": "https://a.example/")") + "," + EntryOf("user.a", R"("title": "T", "url": "https://b.example/")")), {Take("cfg.cmd.user.a", page), Take("cfg.cmd.user.c", page)}).count("cfg.cmd.user.a") == 1, "one that is there twice is not changed");
}

// ============================================================================
// 5. Where a node came from, and its name
// ============================================================================

void TestArrived() {
  const Crypto crypto(Provider().table());
  const auto parsed = [](const std::string& text) { return config::Parse(text).value; };
  const std::string text = "[menu.a]\ncommand = \"user.docs\"\n[menu.b]\ntitle = \"B\"\n[menu.b.c]\ncommand = \"user.docs\"\n";
  EntryNotes notes;
  notes.arrived = {{"cfg.menu.a", Hash(R"({"command":"user.docs"})")}, {"cfg.menu.b", Hash("another")}, {"cfg.menu.b.c", kEntryUnsure}, {"cfg.menu.gone", kEntryUnsure}};
  const std::set<std::string> both = {"a", "b.c"};
  Check(ArrivedMenuNodes(crypto, &notes, parsed(text), parsed("")) == both, "as it came, or not known; not one that was edited, and not one that is gone");
  Check(ArrivedMenuNodes(crypto, &notes, parsed(text), parsed("[menu.a]\ncommand = \"user.build\"\n[menu.b]\norder = 2\n")) == std::set<std::string>{"b.c"}, "what local/menus.toml writes is this computer's own, and not what is below it");
  Check(ArrivedMenuNodes(crypto, &notes, parsed(text), parsed("[menu.a]\n[menu.b.c]\n")) == both, "a table with nothing in it writes nothing");
  const EntryNotes none;
  Check(ArrivedMenuNodes(crypto, nullptr, parsed(text), parsed("[menu.a]\ncommand = \"user.build\"\n")) == std::set<std::string>{"b", "b.c"}, "notes that cannot be read: every node counts, but not what local/menus.toml writes");
  Check(ArrivedMenuNodes(crypto, &none, parsed(text), parsed("")).empty() && ArrivedMenuNodes(crypto, &notes, parsed("menu = 1\n"), parsed("")).empty(), "nothing arrived, and no nodes");
  Check(EntryName("cfg.menu.work.ci", R"({"title":"CI"})") == "“CI” (work.ci)" && EntryName("cfg.menu.work.ci", R"({"command":"tab.archive"})") == "work.ci" && EntryName("cfg.menu.a", "") == "a" &&
            EntryName("cfg.rule.figma", R"({"title":"x"})") == "figma" && EntryName("cfg.widget.timer", R"({"title":"Timer"})") == "“Timer” (timer)" && EntryName("cfg.widget.timer", R"({"hidden":true})") == "timer" &&
            EntryName("cfg.mode.focus", R"({"title":"Focus"})") == "“Focus” (focus)" && EntryName("cfg.panel.notes", R"({"mod":"alex.notes"})") == "notes" && EntryName("cfg.set.peek.dim", "1") == "peek.dim",
        "what a person knows it by");
  Check(EntryName("cfg.cmd.user.docs", R"({"title":"Docs","url":"https://a.example/"})") == "“Docs” (user.docs)" && EntryName("cfg.cmd.user.docs", "") == "user.docs" && EntryName("cfg.cmd.user." + std::string(55, 'x'), "") == "user." + std::string(55, 'x') &&
            EntryName("cfg.cmd.user.docs", "{\"title\":\"Do\u202ecs\"}").find("\u202e") == std::string::npos,
        "and a command, with every sign that cannot be seen written out");
}

}  // namespace

int main() {
  TestRules();
  TestMenus();
  TestLayout();
  TestCommands();
  TestTakes();
  TestRandomFiles(Which::kRules);
  TestRandomFiles(Which::kMenus);
  TestRandomFiles(Which::kLayout);
  TestRandomCommands();
  TestTrials();
  TestACommandChangesBeforeTheWrite();
  TestCommandsThatCannotBeRead();
  TestRoomForLocalCommands();
  TestArrived();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
