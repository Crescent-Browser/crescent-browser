// Copyright 2026 Crescent Authors. MIT License.
// Tests for menus.toml's portable half (menus_map.h): the three kinds of node (an override of a command, a row, a group), each node checked on its own while the
// others apply, the reserved first parts, the quoted-key and field-written-as-table refusals, the limits (500 nodes, 4 levels, 20 warnings), the order, entries the
// no menu row runs (a provider), that titles and aliases follow the rules of commands.jsonc, local/menus.toml laid over the shared file, and that the shipped default parses
// and sets nothing.
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#include "native/core/config/command_registry.h"
#include "native/core/config/commands_map.h"
#include "native/core/config/entry_id.h"
#include "native/core/config/jsonc.h"
#include "native/core/config/loader.h"
#include "native/core/config/menus_map.h"
#include "native/core/config/reset.h"

#if defined(__APPLE__) || defined(__linux__)
#include <sys/resource.h>
#endif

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

using Names = std::vector<std::string>;

// The entries of commands.jsonc that the browser runs, for the tests that name one.
const Names kRuns = {"user.standup", "user.jira"};

MenusResolved Resolve(const std::string& text, const Names& runs = kRuns, const Names& waits = {}) { return ResolveMenus(ParseOrDie(text), runs, waits); }

std::string Joined(const std::vector<std::string>& lines) {
  std::string out;
  for (const std::string& line : lines) out += (out.empty() ? "" : " | ") + line;
  return out;
}

std::string Ids(const MenusResolved& r) {
  std::string out;
  for (const MenuNode& node : r.nodes) out += (out.empty() ? "" : " ") + node.id;
  return out;
}

// One table, which must be refused with exactly this one warning and leave no node.
void Refused(const std::string& text, const std::string& warning, const std::string& what, const Names& runs = kRuns) {
  const MenusResolved r = Resolve(text, runs);
  Check(r.nodes.empty(), what + ": no node is kept (" + Ids(r) + ")");
  Check(r.warnings.size() == 1 && r.warnings[0] == warning, what + ": warning is \"" + Joined(r.warnings) + "\", want \"" + warning + "\"");
}

// ---- Mods' panels ----

void ModPanels() {
  g_section = "mod panels";
  const std::string row = "[menu.work]\ntitle = \"Work\"\n[menu.work.timer]\ncommand = \"mods.panel.alex.timer\"\n";
  const MenusResolved unknown = Resolve(row);
  Check(unknown.warnings.empty() && unknown.nodes.size() == 2 && unknown.Find("work.timer")->target == MenuTarget::kEntry, "nothing known of mods: " + Joined(unknown.warnings));
  const MenusResolved off = Resolve(row, {"mods.panel:known"});
  Check(off.Find("work.timer") == nullptr, "a panel that is not on");
  CheckEq(Joined(off.warnings), "menu.work.timer: the mod alex.timer is not on with a panel, so this row cannot name \"mods.panel.alex.timer\"", "");
  Check(Resolve(row, {"mods.panel:known", "mods.panel.alex.timer"}).Find("work.timer") != nullptr, "one that is on");
  Check(Resolve("[menu.x]\ncommand = \"mods.panel:known\"\n", {"mods.panel:known"}).nodes.empty(), "the marker is no id");
  const std::string page = "[menu.work]\ntitle = \"Work\"\n[menu.work.stats]\ncommand = \"mods.page.alex.timer\"\n";
  Check(Resolve(page).Find("work.stats") != nullptr, "a mod's page, nothing known of mods");
  CheckEq(Joined(Resolve(page, {"mods.panel:known", "mods.panel.alex.timer"}).warnings), "menu.work.stats: the mod alex.timer is not on with a page, so this row cannot name \"mods.page.alex.timer\"", "");
  Check(Resolve(page, {"mods.panel:known", "mods.page.alex.timer"}).Find("work.stats") != nullptr, "a page that is on");
}

// ---- The three kinds ----

void Kinds() {
  g_section = "kinds";
  const MenusResolved r = Resolve(R"(
[menu.tab.archive]
title = "  Done "

[menu.site.toggle_blocking]
hidden = true

[menu.split.add_left]
title = "Split to the Left"
aliases = ["Left", " SIDE "]

[menu.user.jira]
title = "Board"

[menu.work]
title = "Work"
aliases = ["W"]

[menu.work.standup]
command = "user.standup"
order = 10

[menu.work.ci]
title = "CI"

[menu.work.ci.rerun]
command = "tab.archive"
title = "Run CI Again"
hidden = true
)");
  Check(r.warnings.empty() && r.more_warnings == 0 && r.diagnostics.empty(), "a good file has no warnings: " + Joined(r.warnings));
  Check(r.nodes.size() == 8, "eight nodes: " + Ids(r));
  CheckEq(Ids(r), "work work.ci work.ci.rerun work.standup tab.archive site.toggle_blocking split.add_left user.jira", "the tree first, depth first, in order (standup has order 10), then the overrides");

  const MenuNode* done = r.Find("tab.archive");
  Check(done != nullptr && done->kind == MenuNodeKind::kOverride && done->title == "Done" && !done->hidden && done->command == "tab.archive" && done->target == MenuTarget::kCommand &&
            done->parent.empty() && done->runs,
        "an override of a command: title is trimmed, the command is its own id");
  const MenuNode* blocking = r.Find("site.toggle_blocking");
  Check(blocking != nullptr && blocking->kind == MenuNodeKind::kOverride && blocking->hidden && blocking->title.empty(), "hidden = true and no new name");
  const MenuNode* left = r.Find("split.add_left");
  Check(left != nullptr && left->target == MenuTarget::kAction && left->aliases == Names({"left", "side"}), "an action is an override too, and its aliases are folded");
  const MenuNode* jira = r.Find("user.jira");
  Check(jira != nullptr && jira->kind == MenuNodeKind::kOverride && jira->target == MenuTarget::kEntry && jira->title == "Board", "an entry of commands.jsonc can be renamed");

  const MenuNode* work = r.Find("work");
  Check(work != nullptr && work->kind == MenuNodeKind::kGroup && work->title == "Work" && work->aliases == Names({"w"}) && work->parent.empty() && work->command.empty() &&
            work->target == MenuTarget::kNone,
        "a group of your own");
  const MenuNode* standup = r.Find("work.standup");
  Check(standup != nullptr && standup->kind == MenuNodeKind::kRow && standup->command == "user.standup" && standup->target == MenuTarget::kEntry && standup->title.empty() &&
            standup->order == 10 && standup->parent == "work",
        "a row names an entry and has no title of its own");
  const MenuNode* ci = r.Find("work.ci");
  Check(ci != nullptr && ci->kind == MenuNodeKind::kGroup && ci->parent == "work", "a group inside the group");
  const MenuNode* rerun = r.Find("work.ci.rerun");
  Check(rerun != nullptr && rerun->kind == MenuNodeKind::kRow && rerun->parent == "work.ci" && rerun->title == "Run CI Again" && rerun->hidden && rerun->target == MenuTarget::kCommand,
        "a row names a command and may be hidden");

  Check(r.Children("").size() == 1 && r.Children("")[0]->id == "work", "the top level holds the group only (overrides have no place in a menu)");
  Check(r.Children("work").size() == 2 && r.Children("work")[0]->id == "work.ci" && r.Children("work")[1]->id == "work.standup", "a group's children, in order");
  Check(r.Children("work.ci").size() == 1 && r.Children("nothing").empty(), "the children of a group and of nothing");
  Check(r.OverrideOf("tab.archive") == &r.nodes[4] && r.OverrideOf("user.jira") != nullptr && r.OverrideOf("tab.new") == nullptr && r.OverrideOf("work") == nullptr,
        "the override of a command; a group is no override");
  Check(r.Find("nothing") == nullptr, "no such node");

  // A row at the top level, with no group.
  const MenusResolved top = Resolve("[menu.standup]\ncommand = \"user.standup\"\n");
  Check(top.warnings.empty() && top.nodes.size() == 1 && top.nodes[0].kind == MenuNodeKind::kRow && top.nodes[0].parent.empty() && top.Children("").size() == 1, "a row may sit at the top");
  // An empty file, a file of comments, no [menu] at all.
  Check(Resolve("").nodes.empty() && Resolve("# nothing here\n").warnings.empty() && ResolveMenus(Value(), {}, {}).nodes.empty(), "an empty file sets nothing");
  CheckEq(MenuNodeKindName(MenuNodeKind::kOverride), "override", "kind name");
  CheckEq(MenuNodeKindName(MenuNodeKind::kRow), "row", "kind name");
  CheckEq(MenuNodeKindName(MenuNodeKind::kGroup), "group", "kind name");
}

// ---- Which table is which ----

void Fields() {
  g_section = "fields";
  Refused("[menu.work]\n", "menu.work: needs a title", "a group with no title");
  Refused("[menu.work]\ntitle = \"  \"\n", "menu.work: title is empty", "a blank title");
  Refused("[menu.work]\ntitle = 3\n", "menu.work: title must be text in quotes", "a title that is a number");
  Refused("[menu.work]\ntitle = \"a\\nb\"\n", "menu.work: title has a line break or another control character", "a line break in a title");
  Refused("[menu.work]\ntitle = \"" + std::string(201, 'x') + "\"\n", "menu.work: title is longer than 200 bytes", "a 201-byte title");
  Check(Resolve("[menu.work]\ntitle = \"" + std::string(200, 'x') + "\"\n").nodes.size() == 1, "a 200-byte title is fine");
  Refused("[menu.work]\ntitle = \"W\"\nhidden = \"yes\"\n", "menu.work: hidden must be true or false", "hidden as text");
  Refused("[menu.work]\ntitle = \"W\"\norder = \"first\"\n", "menu.work: order must be a whole number", "order as text");
  Refused("[menu.work]\ntitle = \"W\"\norder = 1.5\n", "menu.work: order must be a whole number", "order as a float");
  Refused("[menu.work]\ntitle = \"W\"\ncolor = \"red\"\n", "menu.work: unknown key \"color\"; a group has title, hidden, aliases and order", "an unknown key on a group");
  Refused("[menu.work]\ncommand = \"tab.archive\"\ncolor = 1\n", "menu.work: unknown key \"color\"; a row has command, title, hidden, aliases and order", "an unknown key on a row");
  Refused("[menu.tab.archive]\norder = 3\n", "menu.tab.archive: unknown key \"order\"; an override has title, hidden and aliases", "order on an override");
  Refused("[menu.tab.archive]\ncommand = \"tab.new\"\n", "menu.tab.archive: unknown key \"command\"; an override has title, hidden and aliases", "command on an override");
  Refused("[menu.work]\ncommand = 4\n", "menu.work: command must be text in quotes", "a command that is a number");
  Refused("[menu.work]\ncommand = \" \"\n", "menu.work: command is empty", "a blank command");
  Refused("[menu.work]\ncommand = \"user.nothing\"\n", "menu.work: command \"user.nothing\" is not a command or an entry of commands.jsonc", "a command that does not exist");
  Refused("[menu.work]\ncommand = \"user.standup\"\n", "menu.work: command \"user.standup\" is not a command or an entry of commands.jsonc", "an entry the file does not have", Names());
  // The first problem of a table is the one said.
  Refused("[menu.work]\ncolor = 1\ntitle = 4\n", "menu.work: unknown key \"color\"; a group has title, hidden, aliases and order", "two problems, one warning");

  // Aliases follow the rules of commands.jsonc.
  Refused("[menu.work]\ntitle = \"W\"\naliases = \"w\"\n", "menu.work: aliases must be a list of words in quotes, such as [\"w\"]", "aliases as text");
  Refused("[menu.work]\ntitle = \"W\"\naliases = [\"a\", \"b\", \"c\", \"d\"]\n", "menu.work: has 4 aliases; at most 3 are allowed", "four aliases");
  Refused("[menu.work]\ntitle = \"W\"\naliases = [3]\n", "menu.work: aliases must be words in quotes", "an alias that is a number");
  Refused("[menu.work]\ntitle = \"W\"\naliases = [\"\"]\n", "menu.work: an alias is empty", "an empty alias");
  Refused("[menu.work]\ntitle = \"W\"\naliases = [\"two words\"]\n", "menu.work: alias \"two words\" must be one word, with no spaces", "an alias with a space");
  Refused("[menu.work]\ntitle = \"W\"\naliases = [\"" + std::string(41, 'x') + "\"]\n", "menu.work: an alias is longer than 40 bytes", "a 41-byte alias");
  for (const char* scope : {"@actions", "@spaces", "@x", "@"}) {
    const MenusResolved r = Resolve(std::string("[menu.work]\ntitle = \"W\"\naliases = [\"") + scope + "\"]\n");
    Check(r.nodes.empty() && r.warnings.size() == 1 && r.warnings[0].rfind(std::string("menu.work: alias \"") + scope + "\" can't start with @", 0) == 0, std::string("alias ") + scope + " is refused");
  }
  const MenusResolved folded = Resolve("[menu.work]\ntitle = \"W\"\naliases = [\"Big\", \"big\", \"\xC3\x89t\xC3\xA9\"]\n");
  Check(folded.nodes.size() == 1 && folded.nodes[0].aliases == Names({"big", "\xC3\xA9t\xC3\xA9"}), "aliases are folded and a repeat is kept once");

  // A group is not a row, and a row is not a group.
  const MenusResolved row = Resolve("[menu.work]\ncommand = \"tab.archive\"\n[menu.work.inner]\ntitle = \"Inner\"\n");
  Check(row.nodes.size() == 1 && row.nodes[0].kind == MenuNodeKind::kRow && row.warnings.size() == 1 &&
            row.warnings[0] == "menu.work: a row holds nothing under it; the 1 table under it is left out",
        "a row has no children: " + Joined(row.warnings));
  const MenusResolved over = Resolve("[menu.tab.archive]\ntitle = \"Done\"\n[menu.tab.archive.more]\ntitle = \"More\"\n[menu.tab.archive.more.deep]\ntitle = \"Deep\"\n");
  Check(over.nodes.size() == 1 && over.nodes[0].title == "Done" && over.warnings.size() == 2 &&
            over.warnings[0] == "menu.tab.archive.more: tab.archive.more is not a command; a group of your own cannot be called tab" &&
            over.warnings[1] == "menu.tab.archive.more.deep: tab.archive.more.deep is not a command; a group of your own cannot be called tab",
        "an override keeps its own fields, and a table under it that is no command is refused on its own: " + Joined(over.warnings));

  // A bad node leaves out its children, and says how many.
  const MenusResolved parent = Resolve("[menu.work]\n[menu.work.a]\ntitle = \"A\"\n[menu.work.b]\ntitle = \"B\"\n[menu.other]\ntitle = \"Other\"\n");
  Check(Ids(parent) == "other" && parent.warnings.size() == 1 && parent.warnings[0] == "menu.work: needs a title; the 2 tables under it are left out too", "a group with no title takes its children with it: " + Joined(parent.warnings));
  const MenusResolved single = Resolve("[menu.work]\n[menu.work.a]\ntitle = \"A\"\n");
  Check(single.warnings.size() == 1 && single.warnings[0] == "menu.work: needs a title; the 1 table under it is left out too", "one child");
  // The others still apply: one bad node in the middle.
  const MenusResolved middle = Resolve("[menu.a]\ntitle = \"A\"\n[menu.b]\n[menu.c]\ntitle = \"C\"\n");
  Check(Ids(middle) == "a c" && middle.warnings.size() == 1, "the other nodes still apply");
}

void Shapes() {
  g_section = "shapes";
  // A key straight under [menu] is no node's field.
  const MenusResolved plain = Resolve("[menu]\ntitle = \"x\"\n[menu.work]\ntitle = \"W\"\n");
  Check(plain.nodes.size() == 1 && plain.warnings.size() == 1 && plain.warnings[0] == "menu: unknown key \"title\"; write [menu.<id>] tables, such as [menu.work]", "a plain key under [menu]: " + Joined(plain.warnings));
  const MenusResolved other = Resolve("title = \"x\"\n[menu.work]\ntitle = \"W\"\n");
  Check(other.nodes.size() == 1 && other.warnings.size() == 1 && other.warnings[0] == "unknown key \"title\"; menus.toml has [menu...] tables only", "a key outside [menu]: " + Joined(other.warnings));
  const MenusResolved text = Resolve("menu = 3\n");
  Check(text.nodes.empty() && text.warnings.size() == 1 && text.warnings[0] == "menu must be a table", "[menu] that is not a table: " + Joined(text.warnings));
  const MenusResolved lists = Resolve("[[menu.work]]\ntitle = \"W\"\n");
  Check(lists.nodes.empty(), "a list of tables is no node");

  // What a key is depends on its type alone: a plain key is a field and a table is a child, whatever its name. A group whose only "title" is a table has no title.
  Refused("[menu.work]\n[menu.work.title]\nx = 1\n", "menu.work: needs a title; the 1 table under it is left out too", "[menu.work.title] is a child, not the title");
  Refused("[menu.work]\ntitle = { text = \"W\" }\n", "menu.work: needs a title; the 1 table under it is left out too", "an inline table is a child as well");
  Refused("[menu.work]\n[menu.work.order]\n", "menu.work: needs a title; the 1 table under it is left out too", "[menu.work.order] is a child");
  const MenusResolved named = Resolve("[menu.work]\ntitle = \"W\"\n[menu.work.a]\ntitle = \"A\"\n[menu.work.a.hidden]\ntitle = \"Hidden\"\n");
  Check(Ids(named) == "work work.a work.a.hidden" && named.warnings.empty(), "a child may be called like a field when the parent has no such field: " + Ids(named) + " " + Joined(named.warnings));

  // A key with a dot in quotes.
  Refused("[menu.\"work.standup\"]\ntitle = \"W\"\n", "menu.\"work.standup\": write [menu.work.standup] without quotes", "a quoted key with a dot");
  const MenusResolved below = Resolve("[menu.work]\ntitle = \"W\"\n[menu.work.\"a.b\"]\ntitle = \"A\"\n");
  Check(below.nodes.size() == 1 && below.warnings.size() == 1 && below.warnings[0] == "menu.work.\"a.b\": write [menu.work.a.b] without quotes", "a quoted key with a dot, below a group: " + Joined(below.warnings));
  // A name that is not an id.
  Refused("[menu.Work]\ntitle = \"W\"\n", "menu.Work: \"Work\" is not an id; use lowercase letters, digits and _ (a-z, 0-9, _), as in [menu.work]", "a capital letter");
  Refused("[menu.\"my group\"]\ntitle = \"W\"\n", "menu.\"my group\": \"my group\" is not an id; use lowercase letters, digits and _ (a-z, 0-9, _), as in [menu.work]", "a space");
  Refused("[menu.work-1]\ntitle = \"W\"\n", "menu.work-1: \"work-1\" is not an id; use lowercase letters, digits and _ (a-z, 0-9, _), as in [menu.work]", "a hyphen");
  Refused("[menu.\"\"]\ntitle = \"W\"\n", "menu.\"\": \"\" is not an id; use lowercase letters, digits and _ (a-z, 0-9, _), as in [menu.work]", "an empty name");
  Check(Resolve("[menu.work_2]\ntitle = \"W\"\n[menu.\"9\"]\ntitle = \"N\"\n").nodes.size() == 2, "digits and _ are fine");
}

// ---- Reserved first parts ----

void Reserved() {
  g_section = "reserved";
  Check(IsReservedMenuName("tab") && IsReservedMenuName("space") && IsReservedMenuName("split") && IsReservedMenuName("site") && IsReservedMenuName("user") && IsReservedMenuName("crescent"),
        "the subjects of the registry, user and crescent are reserved");
  Check(!IsReservedMenuName("work") && !IsReservedMenuName("") && !IsReservedMenuName("tabs") && !IsReservedMenuName("Tab"), "other names are not");
  // Every first part of every command id is reserved.
  for (const CommandInfo& command : Commands()) {
    const std::string first(command.id.substr(0, command.id.find('.')));
    Check(IsReservedMenuName(first), "the first part of " + std::string(command.id) + " is reserved");
  }

  Refused("[menu.tab.done]\ntitle = \"Done\"\n", "menu.tab.done: tab.done is not a command; a group of your own cannot be called tab", "a group called tab.done");
  Refused("[menu.tab.done]\ncommand = \"tab.archive\"\n", "menu.tab.done: tab.done is not a command; a row of your own cannot be called tab", "a row called tab.done");
  Refused("[menu.tab]\ntitle = \"Tabs\"\n", "menu.tab: tab is not a command; a group of your own cannot be called tab", "a group called tab");
  Refused("[menu.user.mine]\ntitle = \"Mine\"\n", "menu.user.mine: user.mine is not a command; a group of your own cannot be called user", "a group under user.");
  Refused("[menu.crescent]\ntitle = \"C\"\n", "menu.crescent: crescent is not a command; a group of your own cannot be called crescent", "a group called crescent");
  // A table that is no command is refused on its own: the tables under it are read by their own whole paths, so one bad table never takes a command or a sibling with it.
  const MenusResolved apart = Resolve("[menu.tab.done]\ntitle = \"Done\"\n[menu.tab.done.x]\ntitle = \"X\"\n[menu.tab.archive]\ntitle = \"A\"\n");
  Check(Ids(apart) == "tab.archive" && apart.warnings.size() == 2 && apart.warnings[0] == "menu.tab.done: tab.done is not a command; a group of your own cannot be called tab" &&
            apart.warnings[1] == "menu.tab.done.x: tab.done.x is not a command; a group of your own cannot be called tab",
        "each table says its own: " + Joined(apart.warnings));
  const MenusResolved over_path = Resolve("[menu.tab]\ntitle = \"Tabs\"\n[menu.tab.archive]\ntitle = \"Done\"\n[menu.tab.new]\nhidden = true\n");
  Check(Ids(over_path) == "tab.archive tab.new" && over_path.warnings.size() == 1 && over_path.warnings[0] == "menu.tab: tab is not a command; a group of your own cannot be called tab",
        "a reserved first part with fields of its own does not lose the overrides under it: " + Joined(over_path.warnings));
  Check(Resolve("[menu.tab.archive]\n").nodes.empty() && Resolve("[menu.tab.archive]\n").warnings.empty(), "an override with no field changes nothing and says nothing");
  // The path to an override is no node, and says nothing: it is how [menu.tab.archive] is reached.
  const MenusResolved path = Resolve("[menu.tab.archive]\ntitle = \"Done\"\n");
  Check(path.nodes.size() == 1 && path.warnings.empty(), "[menu.tab.archive] alone is fine");
  const MenusResolved explicit_path = Resolve("[menu.tab]\n[menu.tab.archive]\ntitle = \"Done\"\n");
  Check(explicit_path.nodes.size() == 1 && explicit_path.warnings.empty(), "and so is [menu.tab] written first, with nothing in it");
  // A reserved group name is only reserved as the first part.
  Check(Resolve("[menu.work]\ntitle = \"W\"\n[menu.work.tab]\ntitle = \"T\"\n").warnings.empty(), "tab is fine below a group of your own");
  Check(Resolve("[menu.tabs]\ntitle = \"T\"\n").warnings.empty(), "tabs is not tab");
  // An id that would be a command is an override, not a group, so it can have no `command`.
  Refused("[menu.tab.archive]\ncommand = \"tab.new\"\n", "menu.tab.archive: unknown key \"command\"; an override has title, hidden and aliases", "a command id with a command");
}

// ---- Entries of commands.jsonc ----

void Entries() {
  g_section = "entries";
  const Names runs = {"user.standup"};
  const Names waits = {"user.script"};
  const MenusResolved r = Resolve("[menu.work]\ntitle = \"W\"\n[menu.work.a]\ncommand = \"user.standup\"\n[menu.work.b]\ncommand = \"user.script\"\n[menu.work.c]\ncommand = \"user.other\"\n"
                                  "[menu.user.script]\ntitle = \"Script\"\n[menu.user.standup]\nhidden = true\n[menu.user.other]\ntitle = \"Other\"\n",
                                  runs, waits);
  Check(Ids(r) == "work work.a work.b user.script user.standup", "kept: " + Ids(r));
  const MenuNode* a = r.Find("work.a");
  Check(a != nullptr && a->target == MenuTarget::kEntry && a->runs, "an entry that runs");
  const MenuNode* b = r.Find("work.b");
  Check(b != nullptr && b->target == MenuTarget::kEntry && !b->runs, "a row for a provider is kept, and the bar leaves it out");
  const MenuNode* script = r.Find("user.script");
  Check(script != nullptr && script->kind == MenuNodeKind::kOverride && !script->runs && script->title == "Script", "so is its override");
  Check(r.warnings.size() == 4, "four warnings: " + Joined(r.warnings));
  if (r.warnings.size() == 4) {
    CheckEq(r.warnings[0], "menu.work.b: user.script is a provider, which runs only after its alias in the command bar, so this row is left out", "a waiting row says why");
    CheckEq(r.warnings[1], "menu.work.c: command \"user.other\" is not a command or an entry of commands.jsonc", "an entry the file does not have");
    CheckEq(r.warnings[2], "menu.user.other: user.other is not a command; a group of your own cannot be called user", "a name under user. that is no entry is no override");
    CheckEq(r.warnings[3], "menu.work.a: names user.standup, which is hidden; the row is not shown", "a row for a command an override hides says so");
  }
  // A row for a command that cannot run in the browser is a command of the registry: CommandRunsInBrowser is about entries only.
  const MenusResolved action = Resolve("[menu.work]\ntitle = \"W\"\n[menu.work.a]\ncommand = \"split.add_left\"\n[menu.work.b]\ncommand = \"welcome.open\"\n");
  Check(action.warnings.empty() && action.Find("work.a") != nullptr && action.Find("work.a")->target == MenuTarget::kAction && action.Find("work.b")->target == MenuTarget::kAction, "an action is a row's command");
}

// ---- Entry ids that share a prefix, and a command that a row names while it is hidden ----

void Prefixes() {
  g_section = "prefixes";
  const Names runs = {"user.jira", "user.jira.board", "user.title", "user.standup"};
  // user.jira and user.jira.board are two entries: the override of the second is the second's, and the first gets none.
  const MenusResolved board = Resolve("[menu.user.jira.board]\nhidden = true\n", runs);
  Check(Ids(board) == "user.jira.board" && board.warnings.empty() && board.OverrideOf("user.jira.board") != nullptr && board.OverrideOf("user.jira.board")->hidden &&
            board.OverrideOf("user.jira") == nullptr,
        "an override of user.jira.board is not an empty override of user.jira: " + Ids(board) + " " + Joined(board.warnings));
  const MenusResolved both = Resolve("[menu.user.jira]\ntitle = \"Jira\"\n[menu.user.jira.board]\nhidden = true\n", runs);
  Check(Ids(both) == "user.jira user.jira.board" && both.warnings.empty() && both.OverrideOf("user.jira")->title == "Jira" && !both.OverrideOf("user.jira")->hidden &&
            both.OverrideOf("user.jira.board")->hidden,
        "and both can be written: " + Ids(both) + " " + Joined(both.warnings));
  // An entry called user.title: the first part is a path to overrides, not a group that has a title.
  const MenusResolved title = Resolve("[menu.user.title]\nhidden = true\n[menu.user.standup]\ntitle = \"S\"\n", runs);
  Check(Ids(title) == "user.title user.standup" && title.warnings.empty(), "an entry called user.title, and its sibling, are both overrides: " + Ids(title) + " " + Joined(title.warnings));
  // A table under an override that is not an id is refused on its own; the override and its siblings stay.
  const MenusResolved nope = Resolve("[menu.user.jira]\ntitle = \"Jira\"\n[menu.user.jira.nope]\ntitle = \"x\"\n[menu.user.standup]\ntitle = \"S\"\n", runs);
  Check(Ids(nope) == "user.jira user.standup" && nope.warnings.size() == 1 && nope.warnings[0] == "menu.user.jira.nope: user.jira.nope is not a command; a group of your own cannot be called user",
        "a table under an override that is no command: " + Ids(nope) + " " + Joined(nope.warnings));
  // An override that has a bad field is refused, and what is under it is still read.
  const MenusResolved bad = Resolve("[menu.user.jira]\ncolour = 1\n[menu.user.jira.board]\nhidden = true\n", runs);
  Check(Ids(bad) == "user.jira.board" && bad.warnings.size() == 1 && bad.warnings[0].rfind("menu.user.jira: unknown key \"colour\"", 0) == 0, "a bad override does not take the override under it: " + Joined(bad.warnings));
  // An action or a command with a sub-table that is a command of its own is the same rule.
  Check(Resolve("[menu.tab.archive]\ntitle = \"Done\"\n[menu.tab.archive.x]\nhidden = true\n").warnings.size() == 1, "under a built-in command the same");
  // A table is a child whatever its name, even one called like a field: a group with a table called `command` is a group (not a row), and so is a group with a table called
  // `order` or `hidden`; the plain key of that name is the field.
  const MenusResolved named = Resolve("[menu.work]\ntitle = \"W\"\n[menu.work.command]\ncommand = \"tab.archive\"\n[menu.work.order]\ntitle = \"O\"\n[menu.work.hidden]\ncommand = \"tab.new\"\n");
  Check(Ids(named) == "work work.command work.order work.hidden" && named.warnings.empty() && named.Find("work")->kind == MenuNodeKind::kGroup && named.Find("work.command")->kind == MenuNodeKind::kRow &&
            named.Find("work.order")->kind == MenuNodeKind::kGroup && named.Find("work.hidden")->kind == MenuNodeKind::kRow && !named.Find("work")->hidden,
        "children called command, order and hidden are children: " + Ids(named) + " " + Joined(named.warnings));
}

void HiddenRows() {
  g_section = "hidden rows";
  const MenusResolved r = Resolve(
      "[menu.tab.archive]\nhidden = true\n[menu.work]\ntitle = \"W\"\n[menu.work.finish]\ncommand = \"tab.archive\"\n[menu.work.fine]\ncommand = \"tab.new\"\n"
      "[menu.work.quiet]\ncommand = \"tab.archive\"\nhidden = true\n[menu.user.standup]\nhidden = true\n[menu.top]\ncommand = \"user.standup\"\n");
  Check(r.warnings.size() == 2 && r.warnings[0] == "menu.work.finish: names tab.archive, which is hidden; the row is not shown" &&
            r.warnings[1] == "menu.top: names user.standup, which is hidden; the row is not shown",
        "a row for a hidden command or entry says it is not shown; a row that is hidden itself, or one for a command in view, does not: " + Joined(r.warnings));
  Check(r.Find("work.finish") != nullptr && r.Find("top") != nullptr, "the rows are kept: the bar leaves them out");
  size_t hidden_notes = 0;
  for (const MenuDiagnostic& diagnostic : r.diagnostics) hidden_notes += diagnostic.kind == MenuDiagnosticKind::kHidden && !diagnostic.key.has_value() ? 1 : 0;
  Check(hidden_notes == 2 && r.diagnostics[0].path == Names({"work", "finish"}), "they are problems of their own kind, at the row's place");
  Check(Resolve("[menu.tab.archive]\nhidden = false\n[menu.work]\ntitle = \"W\"\n[menu.work.finish]\ncommand = \"tab.archive\"\n").warnings.empty(), "hidden = false hides nothing");
}

// ---- Order ----

void Order() {
  g_section = "order";
  const MenusResolved r = Resolve(R"(
[menu.c]
title = "C"
[menu.a]
title = "A"
order = -5
[menu.b]
title = "B"
order = 10
[menu.d]
title = "D"
[menu.a.second]
command = "tab.archive"
order = 2
[menu.a.first]
command = "tab.archive"
order = 1
[menu.a.third]
command = "tab.archive"
order = 2
[menu.b.only]
command = "tab.archive"
)");
  Check(r.warnings.empty(), "no warnings: " + Joined(r.warnings));
  CheckEq(Ids(r), "a a.first a.second a.third c d b b.only", "lower first, then the file's order; a group before what it holds; the children come under their group");
  Check(r.Children("")[0]->id == "a" && r.Children("")[1]->id == "c" && r.Children("")[2]->id == "d" && r.Children("")[3]->id == "b", "the top level, in order");
  CheckEq(Ids(Resolve("[menu.z]\ntitle = \"Z\"\n[menu.y]\ntitle = \"Y\"\n[menu.x]\ntitle = \"X\"\n")), "z y x", "the file's order is kept when nothing says otherwise");
  // 64-bit orders sort without overflow.
  CheckEq(Ids(Resolve("[menu.a]\ntitle = \"A\"\norder = 9223372036854775807\n[menu.b]\ntitle = \"B\"\norder = -9223372036854775807\n")), "b a", "extreme orders");
  // Overrides do not move with `order`: they come after the tree, in the file's order.
  CheckEq(Ids(Resolve("[menu.tab.archive]\ntitle = \"D\"\n[menu.a]\ntitle = \"A\"\n[menu.site.toggle_blocking]\nhidden = true\n")), "a tab.archive site.toggle_blocking", "overrides last");
}

// ---- Limits ----

void Limits() {
  g_section = "limits";
  // Levels: [menu.a.b.c.d] is four, the most.
  const std::string groups = "[menu.a]\ntitle = \"A\"\n[menu.a.b]\ntitle = \"B\"\n[menu.a.b.c]\ntitle = \"C\"\n[menu.a.b.c.d]\ntitle = \"D\"\n";
  const MenusResolved four = Resolve(groups + "[menu.a.b.c.d.e]\ntitle = \"E\"\n");
  Check(four.nodes.size() == 4 && four.warnings.size() == 1 && four.warnings[0] == "menu.a.b.c.d.e: is more than 4 levels deep", "five levels: " + Joined(four.warnings));
  const MenusResolved four_rows = Resolve(groups + "[menu.a.b.c.d.row]\ncommand = \"tab.archive\"\n");
  Check(four_rows.nodes.size() == 4 && four_rows.warnings.size() == 1 && four_rows.warnings[0] == "menu.a.b.c.d.row: is more than 4 levels deep", "a row on the fifth level too");
  Check(Resolve(groups).warnings.empty() && Resolve(groups).nodes.size() == 4, "four levels are fine");
  Check(Resolve("[menu.a]\ntitle = \"A\"\n[menu.a.b]\ntitle = \"B\"\n[menu.a.b.c]\ntitle = \"C\"\n[menu.a.b.c.d]\ntitle = \"D\"\n[menu.a.b.c.d.e]\n[menu.a.b.c.d.e.f]\n").warnings.size() == 1,
        "a table too deep is one warning, and so is what is under it");
  // The id's length.
  const std::string long_id = std::string(48, 'x');
  Check(Resolve("[menu." + long_id + "]\ntitle = \"L\"\n").nodes.size() == 1, "a 48-byte id");
  const MenusResolved too_long = Resolve("[menu." + long_id + "x]\ntitle = \"L\"\n");
  Check(too_long.nodes.empty() && too_long.warnings.size() == 1 && too_long.warnings[0].find(": id is longer than 48 bytes") != std::string::npos, "a 49-byte id: " + Joined(too_long.warnings));

  // Nodes: 500, counted across the levels. The 501st stops the reading.
  std::string many;
  for (int n = 0; n < 501; ++n) many += "[menu.g" + std::to_string(n) + "]\ntitle = \"G\"\n";
  const MenusResolved cap = Resolve(many + "[menu.after]\ntitle = \"After\"\n");
  Check(cap.nodes.size() == 500 && cap.nodes.back().id == "g499", "500 nodes: " + std::to_string(cap.nodes.size()));
  Check(cap.warnings.size() == 1 && cap.warnings[0] == "menu.g500: is past the limit of 500 nodes; this and the rest of the file are not read", "and one warning: " + Joined(cap.warnings));
  Check(cap.Find("after") == nullptr, "what comes after is not read");
  std::string deep;
  for (int n = 0; n < 250; ++n) deep += "[menu.p" + std::to_string(n) + "]\ntitle = \"P\"\n[menu.p" + std::to_string(n) + ".row]\ncommand = \"tab.archive\"\n";
  Check(Resolve(deep).nodes.size() == 500 && Resolve(deep).warnings.empty(), "exactly 500 nodes are fine, rows and groups together");
  Check(Resolve(deep + "[menu.extra]\ntitle = \"E\"\n").nodes.size() == 500, "one more is not kept");
  const MenusResolved over_cap = Resolve(deep + "[menu.tab.archive]\ntitle = \"Done\"\n");
  Check(over_cap.nodes.size() == 500 && over_cap.Find("tab.archive") == nullptr && over_cap.warnings.size() == 1, "an override counts too");

  // Warnings: 20 are listed, the rest counted. Every one is still a diagnostic.
  std::string bad;
  for (int n = 0; n < 26; ++n) bad += "[menu.b" + std::to_string(n) + "]\n";
  const MenusResolved warned = Resolve(bad + "[menu.ok]\ntitle = \"Ok\"\n");
  Check(warned.nodes.size() == 1 && warned.warnings.size() == 20 && warned.more_warnings == 6 && warned.diagnostics.size() == 26, "20 warnings and 6 more: " + std::to_string(warned.warnings.size()) + " " + std::to_string(warned.more_warnings));
  CheckEq(warned.warnings[0], "menu.b0: needs a title", "the first warning is the first problem");
  CheckEq(warned.warnings[19], "menu.b19: needs a title", "the twentieth");
  Check(warned.diagnostics[25].path == Names({"b25"}) && warned.diagnostics[25].text == "menu.b25: needs a title", "a diagnostic keeps the keys it is about");
  Check(Resolve(bad.substr(0, bad.find("[menu.b20]"))).more_warnings == 0, "20 problems are all listed");
  CheckEq(std::to_string(kMaxMenuNodes) + " " + std::to_string(kMaxMenuLevels) + " " + std::to_string(kMaxMenusWarnings), "500 4 20", "the limits");
}

// ---- The same rules as commands.jsonc ----

// Whether commands.jsonc takes this title and these aliases for an entry.
bool CommandsTake(const std::string& json_title, const std::string& json_aliases, std::string* warning) {
  const std::string text = "{\"commands\": [{\"id\": \"user.a\", \"title\": " + json_title + ", \"url\": \"https://e.com\", \"aliases\": " + json_aliases + "}]}";
  ParseResult parsed = ParseJsonc(text);
  if (!parsed.ok) {
    ++g_failures;
    std::fprintf(stderr, "test document does not parse: %s\n", text.c_str());
    return false;
  }
  const CommandsResolved r = ResolveCommands(parsed.value);
  if (!r.warnings.empty()) *warning = r.warnings[0].substr(r.warnings[0].find(": ") + 2);
  return r.entries.size() == 1;
}

bool MenusTake(const std::string& toml_title, const std::string& toml_aliases, std::string* warning) {
  const MenusResolved r = Resolve("[menu.work]\ntitle = " + toml_title + "\naliases = " + toml_aliases + "\n");
  if (!r.warnings.empty()) *warning = r.warnings[0].substr(r.warnings[0].find(": ") + 2);
  return r.nodes.size() == 1;
}

void SameRules() {
  g_section = "same rules";
  // Each case is (title, aliases) written the same in JSON and TOML (both read \u escapes in a string).
  const std::string long_title = "\"" + std::string(200, 'x') + "\"";
  const std::string too_long = "\"" + std::string(201, 'x') + "\"";
  std::string wide = "\"";
  for (int i = 0; i < 67; ++i) wide += "\xE6\x97\xA5";
  wide += "\"";
  const std::string long_alias = "[\"" + std::string(40, 'x') + "\"]";
  const std::string too_long_alias = "[\"" + std::string(41, 'x') + "\"]";
  std::vector<std::pair<std::string, std::string>> cases = {
      {"\"Jira\"", "[\"j\"]"},
      {"\"  Jira Board \"", "[\"Board\", \" jira \"]"},
      {"\"\"", "[]"},
      {"\"  \"", "[]"},
      {"\"a\\nb\"", "[]"},
      {"\"a\\u0085b\"", "[]"},
      {"\"a\\u2028b\"", "[]"},
      {"\"a\\u202eb\"", "[]"},
      {"\"a\\u200eb\"", "[]"},
      {"\"a\\u0001b\"", "[]"},
      {"\"a\\u007fb\"", "[]"},
      {"\"\\u00a0\\u3000\"", "[]"},
      {"\"\\u00a0\\u3000Jira\\u2003 \"", "[]"},
      {"\"a\\u00a0b\"", "[]"},
      {long_title, "[]"},
      {too_long, "[]"},
      {wide, "[]"},
      {"\"\xE6\x97\xA5\xE6\x9C\xAC \xF0\x9F\x98\x80\"", "[]"},
      {"\"T\"", "[\"a\", \"b\", \"c\"]"},
      {"\"T\"", "[\"a\", \"b\", \"c\", \"d\"]"},
      {"\"T\"", "[\"\"]"},
      {"\"T\"", "[\"  \"]"},
      {"\"T\"", "[\"two words\"]"},
      {"\"T\"", "[\"a\\tb\"]"},
      {"\"T\"", "[\"a\\u3000b\"]"},
      {"\"T\"", "[\"a\\u200eb\"]"},
      {"\"T\"", long_alias},
      {"\"T\"", too_long_alias},
      {"\"T\"", "[\"@actions\"]"},
      {"\"T\"", "[\"@\"]"},
      {"\"T\"", "[\"a@b\"]"},
      {"\"T\"", "[\"\xC3\x89t\xC3\xA9\", \"\xD0\x94\xD0\xBE\xD0\xBC\"]"},
      {"\"T\"", "\"gh\""},
      {"\"T\"", "[3]"},
  };
  size_t taken = 0, refused = 0;
  for (const auto& [title, aliases] : cases) {
    std::string commands_warning, menus_warning;
    const bool in_commands = CommandsTake(title, aliases, &commands_warning);
    const bool in_menus = MenusTake(title, aliases, &menus_warning);
    Check(in_commands == in_menus, "title " + title + " and aliases " + aliases + ": commands.jsonc " + (in_commands ? "takes" : "refuses") + " it, menus.toml " + (in_menus ? "takes" : "refuses") + " it");
    // Each file's example in "such as [...]" is its own; every other word is shared.
    if (commands_warning.find("such as") == std::string::npos) CheckEq(menus_warning, commands_warning, "title " + title + " and aliases " + aliases + ": the same words");
    (in_commands ? taken : refused)++;
  }
  Check(taken > 8 && refused > 15, "the cases cover both answers");
  // The values are the same as well.
  const MenusResolved r = Resolve("[menu.work]\ntitle = \"\\u00a0\\u3000Jira\\u2003 \"\naliases = [\"Board\"]\n");
  Check(r.nodes.size() == 1 && r.nodes[0].title == "Jira" && r.nodes[0].aliases == Names({"board"}), "a trimmed title and a folded alias");
  CheckEq(std::string(TrimTitleText("\xC2\xA0 x \xE3\x80\x80")), "x", "the shared trim");
  Check(IsOneWord("word") && !IsOneWord("two words") && !IsOneWord("a\tb") && HasControlCharacter("a\nb") && !HasControlCharacter("ab"), "the shared word and control checks");
}

// ---- local/menus.toml ----

CombinedMenus Combine(const std::string& shared, const std::string& local, const Names& runs = kRuns, const Names& waits = {}) {
  return CombineMenuFiles(ParseOrDie(shared), ParseOrDie(local), runs, waits);
}

const char kSharedWork[] = "[menu.work]\ntitle = \"Work\"\n[menu.work.standup]\ncommand = \"user.standup\"\n[menu.tab.archive]\ntitle = \"Done\"\n";

void Combined() {
  g_section = "combined";
  // No local file: the shared file's own warnings.
  CombinedMenus none = Combine(kSharedWork, "");
  Check(none.resolved == Resolve(kSharedWork) && none.shared.warnings.empty() && none.local.warnings.empty(), "no local file: the shared menus as they are");
  CombinedMenus broken = Combine("[menu.work]\n[menu.fine]\ntitle = \"F\"\n", "");
  Check(broken.shared.warnings.size() == 1 && broken.shared.warnings[0] == "menu.work: needs a title" && broken.local.warnings.empty() && broken.resolved.nodes.size() == 1, "a problem of the shared file is the shared file's");

  // A local row in a group of the shared file: nothing is wrong, in either file.
  CombinedMenus add = Combine(kSharedWork, "[menu.work.jira]\ncommand = \"user.jira\"\n");
  Check(add.shared.warnings.empty() && add.local.warnings.empty(), "a row added to the shared group says nothing: " + Joined(add.local.warnings));
  CheckEq(Ids(add.resolved), "work work.standup work.jira tab.archive", "the group holds both rows");
  // The local file sets its own group's rows under a group that only the shared file titles.
  CombinedMenus cut = Combine("[menu.work]\n[menu.fine]\ntitle = \"F\"\n", "[menu.work.jira]\ncommand = \"user.jira\"\n");
  Check(cut.local.warnings.empty() && cut.shared.warnings.size() == 1, "the shared group's missing title is not told to the local file");

  // A local node replaces the shared node with the same id; the shared children stay.
  CombinedMenus replace = Combine(kSharedWork, "[menu.work]\ntitle = \"Job\"\n[menu.tab.archive]\ntitle = \"Finished\"\n");
  Check(replace.shared.warnings.empty() && replace.local.warnings.empty(), "replacing is not a problem");
  Check(replace.resolved.Find("work") != nullptr && replace.resolved.Find("work")->title == "Job" && replace.resolved.Find("work.standup") != nullptr && replace.resolved.Find("tab.archive")->title == "Finished",
        "the local node wins and the shared children stay");
  // A local node that is wrong is the local file's, and the shared node it replaces is lost with it.
  CombinedMenus bad_local = Combine(kSharedWork, "[menu.work]\nhidden = true\n");
  Check(bad_local.shared.warnings.empty() && bad_local.local.warnings.size() == 1 && bad_local.local.warnings[0].rfind("menu.work: needs a title", 0) == 0, "a local group with no title: " + Joined(bad_local.local.warnings));
  CombinedMenus bad_row = Combine(kSharedWork, "[menu.work.nope]\ncommand = \"user.nothing\"\n");
  Check(bad_row.shared.warnings.empty() && bad_row.local.warnings.size() == 1 && bad_row.local.warnings[0] == "menu.work.nope: command \"user.nothing\" is not a command or an entry of commands.jsonc" &&
            bad_row.resolved.Find("work.standup") != nullptr,
        "a local row that is wrong is the local file's: " + Joined(bad_row.local.warnings));
  CombinedMenus bad_name = Combine(kSharedWork, "[menu.tab.done]\ntitle = \"D\"\n[menu.Mine]\ntitle = \"M\"\n");
  Check(bad_name.local.warnings.size() == 2 && bad_name.shared.warnings.empty(), "two local nodes, two local warnings: " + Joined(bad_name.local.warnings));
  // A local file that is no table at [menu] says so; the shared menu stays.
  CombinedMenus not_table = Combine(kSharedWork, "menu = 3\n");
  Check(not_table.local.warnings.size() == 1 && not_table.shared.warnings.empty() && not_table.resolved.Find("work") != nullptr, "a local [menu] that is no table: " + Joined(not_table.local.warnings));
  // A problem of the file as a whole (a plain key under [menu]).
  CombinedMenus plain = Combine(kSharedWork, "[menu]\ncolor = 1\n");
  Check(plain.local.warnings.size() == 1 && plain.local.warnings[0].rfind("menu: unknown key \"color\"", 0) == 0 && plain.shared.warnings.empty(), "a plain key under the local [menu] is the local file's: " + Joined(plain.local.warnings));
  // A problem the shared file has, while the local file also has one.
  CombinedMenus both = Combine("[menu.s]\n", "[menu.l]\n");
  Check(both.shared.warnings == std::vector<std::string>({"menu.s: needs a title"}) && both.local.warnings == std::vector<std::string>({"menu.l: needs a title"}), "each file says its own: " + Joined(both.shared.warnings) + " / " + Joined(both.local.warnings));
  // More than 20.
  std::string many;
  for (int n = 0; n < 23; ++n) many += "[menu.l" + std::to_string(n) + "]\n";
  CombinedMenus capped = Combine("", many);
  Check(capped.local.warnings.size() == 20 && capped.local.more_warnings == 3 && capped.shared.warnings.empty() && capped.resolved.warnings.size() == 20, "the local file's warnings are capped as well");
  // Entries come from the caller: a waiting entry is a warning of whichever file has the row.
  CombinedMenus waiting = Combine(kSharedWork, "[menu.work.script]\ncommand = \"user.script\"\n", kRuns, {"user.script"});
  Check(waiting.local.warnings.size() == 1 && waiting.local.warnings[0].find("runs only after its alias") != std::string::npos && waiting.resolved.Find("work.script") != nullptr && !waiting.resolved.Find("work.script")->runs,
        "a local row for an entry that waits: " + Joined(waiting.local.warnings));
}

// A file that holds a problem more than once, by key: the sentence cuts a long key, the place and the key keep the two apart.
void CombinedByPlace() {
  g_section = "combined by place";
  const std::string long_a = std::string(120, 'k') + "a", long_b = std::string(120, 'k') + "b";
  const CombinedMenus keys = Combine("[menu]\n" + long_a + " = 1\n" + long_b + " = 2\n", "");
  Check(keys.shared.warnings.size() == 2 && keys.shared.warnings[0] == keys.shared.warnings[1], "two keys that read alike are two problems: " + std::to_string(keys.shared.warnings.size()));
  CombinedMenus both_keys = Combine("", "[menu]\n" + long_a + " = 1\n" + long_b + " = 2\n");
  Check(both_keys.local.warnings.size() == 2, "in the local file as well");

  // The shared field and the local table with its name.
  CombinedMenus field = Combine("[menu.work]\ntitle = \"Work\"\n", "[menu.work.title]\ntitle = \"T\"\n");
  Check(field.shared.warnings.empty() && field.local.warnings.size() == 1 && field.local.warnings[0].rfind("menu.work.title: the shared menus.toml has a field of this name here", 0) == 0,
        "a local table named like a field of the shared node is said by the local file: " + Joined(field.local.warnings));
  Check(field.resolved.Find("work") != nullptr && field.resolved.Find("work")->title == "Work" && field.resolved.warnings.empty(), "and the shared field stays: " + Joined(field.resolved.warnings));
  // The same table, wrong on its own as well: both are said, the clash is not taken for the other problem.
  CombinedMenus field_bad = Combine("[menu.work]\ntitle = \"Work\"\n", "[menu.work.title]\nx = 1\n");
  Check(field_bad.shared.warnings.empty() && field_bad.local.warnings.size() == 2 && field_bad.local.warnings[0].rfind("menu.work.title: the shared menus.toml has a field of this name here", 0) == 0 &&
            field_bad.local.warnings[1].rfind("menu.work.title: unknown key \"x\"", 0) == 0,
        "a clash and the table's own problem are two lines: " + Joined(field_bad.local.warnings));
  CombinedMenus table = Combine("[menu.a]\ntitle = \"A\"\n[menu.a.order]\ntitle = \"O\"\n", "[menu.a]\ntitle = \"B\"\norder = 5\n");
  Check(table.shared.warnings.empty() && table.local.warnings.size() == 1 && table.local.warnings[0].rfind("menu.a.order: the shared menus.toml has a table of this name here", 0) == 0 &&
            table.resolved.Find("a.order") != nullptr && table.resolved.Find("a") != nullptr && table.resolved.Find("a")->title == "B",
        "a local field named like a table of the shared node: " + Joined(table.local.warnings));

  // A local typo of the key: the overlay never sees it, the local file read alone does.
  CombinedMenus typo = Combine(kSharedWork, "[mneu.work]\ntitle = \"x\"\n");
  Check(typo.shared.warnings.empty() && typo.local.warnings.size() == 1 && typo.local.warnings[0] == "unknown key \"mneu\"; menus.toml has [menu...] tables only" && typo.resolved == Resolve(kSharedWork),
        "a local key that is not menu: " + Joined(typo.local.warnings));

  // A table a local file puts under a row of the shared file.
  CombinedMenus under = Combine(kSharedWork, "[menu.work.standup.sub]\ntitle = \"Sub\"\n");
  Check(under.shared.warnings.empty() && under.local.warnings.size() == 1 && under.local.warnings[0] == "menu.work.standup: a row holds nothing under it; the 1 table under it is left out" &&
            under.resolved.Find("work.standup") != nullptr,
        "a local child under a shared row: " + Joined(under.local.warnings));
  // The same problem in the shared file is the shared file's, and the local file that adds another table is not told it again.
  CombinedMenus both_under = Combine("[menu.work]\ntitle = \"W\"\n[menu.work.standup]\ncommand = \"user.standup\"\n[menu.work.standup.a]\ntitle = \"A\"\n", "[menu.work.standup.b]\ntitle = \"B\"\n");
  Check(both_under.shared.warnings.size() == 1 && both_under.local.warnings.empty(), "a problem the shared file has stays its own: " + Joined(both_under.local.warnings));

  // The same bad row written by both files: the local file replaces the node and says it too, and the shared file still says it of its own.
  CombinedMenus twice = Combine("[menu.work]\ntitle = \"W\"\n[menu.work.x]\ncommand = \"user.nope\"\n", "[menu.work.x]\ncommand = \"user.nope\"\n");
  Check(twice.shared.warnings.size() == 1 && twice.local.warnings == twice.shared.warnings, "a problem both files write is told by both: " + Joined(twice.shared.warnings) + " // " + Joined(twice.local.warnings));

  // A local addition that goes past 500 nodes.
  std::string full;
  for (int n = 0; n < 499; ++n) full += "[menu.g" + std::to_string(n) + "]\ntitle = \"G\"\n";
  CombinedMenus past = Combine(full, "[menu.x1]\ntitle = \"a\"\n[menu.x2]\ntitle = \"b\"\n[menu.x3]\ntitle = \"c\"\n");
  Check(past.shared.warnings.empty() && past.local.warnings.size() == 1 && past.local.warnings[0] == "menu.x2: is past the limit of 500 nodes; this and the rest of the file are not read" &&
            past.resolved.nodes.size() == 500,
        "a local addition past the limit is the local file's: " + Joined(past.local.warnings));

  // A row that names a command the other file hides.
  // The warning depends on two nodes, so it is judged on the effective menu and said by the file that holds the row, whichever file hides the command.
  CombinedMenus hides = Combine(kSharedWork + std::string("[menu.work.finish]\ncommand = \"tab.new\"\n"), "[menu.tab.new]\nhidden = true\n");
  Check(hides.local.warnings.empty() && hides.shared.warnings == std::vector<std::string>({"menu.work.finish: names tab.new, which is hidden; the row is not shown"}),
        "a local override that hides a shared row's command is said by the file that has the row: " + Joined(hides.shared.warnings) + " // " + Joined(hides.local.warnings));
  CombinedMenus shows = Combine("[menu.tab.new]\nhidden = true\n", "[menu.work]\ntitle = \"W\"\n[menu.work.finish]\ncommand = \"tab.new\"\n");
  Check(shows.shared.warnings.empty() && shows.local.warnings == std::vector<std::string>({"menu.work.finish: names tab.new, which is hidden; the row is not shown"}), "a local row for a command the shared file hides: " + Joined(shows.local.warnings));

  // Each file's cap is applied last: the shared file's problems never hide the local file's.
  std::string loud;
  for (int n = 0; n < 25; ++n) loud += "[menu.s" + std::to_string(n) + "]\n";
  CombinedMenus caps = Combine(loud, "[menu.l1]\n[menu.l2]\n[menu.l3]\n");
  Check(caps.shared.warnings.size() == 20 && caps.shared.more_warnings == 5 && caps.local.warnings.size() == 3 && caps.local.more_warnings == 0, "the shared file's 25 problems and the local file's 3: " + std::to_string(caps.shared.more_warnings));
}

// Which file holds each node, and whose problem a problem of the effective menu is.
void CombinedByHolder() {
  g_section = "combined by holder";
  const std::string hidden_row = "menu.work.finish: names tab.new, which is hidden; the row is not shown";

  // A problem of the effective menu at a node only the shared file writes is the shared file's, even though the shared file read alone never got to it (the group above it
  // is refused there) and the local file is what makes the group readable.
  CombinedMenus titled = Combine("[menu.work.bad]\ncommand = 3\n", "[menu.work]\ntitle = \"Work\"\n");
  Check(titled.local.warnings.empty(), "the local file only titles the group and says nothing: " + Joined(titled.local.warnings));
  Check(titled.shared.warnings == Names({"menu.work: needs a title; the 1 table under it is left out too", "menu.work.bad: command must be text in quotes"}),
        "the row's problem is the shared file's, after what the shared file says read alone: " + Joined(titled.shared.warnings));
  Check(titled.resolved.Find("work") != nullptr && titled.resolved.Find("work.bad") == nullptr, "and the group is there, the bad row is not");
  // The same row written by the local file under a group the shared file titles is the local file's.
  CombinedMenus written = Combine("[menu.work]\ntitle = \"Work\"\n", "[menu.work.bad]\ncommand = 3\n");
  Check(written.shared.warnings.empty() && written.local.warnings == Names({"menu.work.bad: command must be text in quotes"}), "a bad row the local file writes is the local file's: " + Joined(written.local.warnings));

  // A row that names a command a file hides: the file that holds the row says it, and only while the command is hidden in the effective menu.
  const std::string shared_hides = "[menu.work]\ntitle = \"W\"\n[menu.work.finish]\ncommand = \"tab.new\"\n[menu.tab.new]\nhidden = true\n";
  CombinedMenus alone = Combine(shared_hides, "");
  Check(alone.shared.warnings == Names({hidden_row}) && alone.local.warnings.empty(), "the shared file hides it and has the row: " + Joined(alone.shared.warnings));
  CombinedMenus unhidden = Combine(shared_hides, "[menu.tab.new]\nhidden = false\n");
  Check(unhidden.shared.warnings.empty() && unhidden.local.warnings.empty() && unhidden.resolved.warnings.empty(), "the local file shows it again: nothing is hidden, so nothing is said: " + Joined(unhidden.shared.warnings));
  CombinedMenus replaced = Combine(shared_hides, "[menu.work.finish]\ncommand = \"tab.new\"\ntitle = \"Done\"\n");
  Check(replaced.shared.warnings.empty() && replaced.local.warnings == Names({hidden_row}), "the local file's own row for the hidden command is the local file's: " + Joined(replaced.local.warnings));

  // The same for a row with tables under it: the shared file wrote both, and only its group is titled by the local file.
  CombinedMenus row_tables = Combine("[menu.work.r]\ncommand = \"tab.archive\"\n[menu.work.r.t]\ntitle = \"T\"\n", "[menu.work]\ntitle = \"W\"\n");
  Check(row_tables.local.warnings.empty() && row_tables.shared.warnings.size() == 2 && row_tables.shared.warnings[1] == "menu.work.r: a row holds nothing under it; the 1 table under it is left out",
        "the shared file's row and its tables are the shared file's: " + Joined(row_tables.shared.warnings) + " // " + Joined(row_tables.local.warnings));
  // A shared override that is wrong stays the shared file's when the local file has an empty table there.
  CombinedMenus bad_override = Combine("[menu.tab.archive]\ntitle = 3\n", "[menu.tab.archive]\n");
  Check(bad_override.local.warnings.empty() && bad_override.shared.warnings.size() == 1 && bad_override.shared.warnings[0] == "menu.tab.archive: title must be text in quotes",
        "an empty local override is not the node: " + Joined(bad_override.shared.warnings) + " // " + Joined(bad_override.local.warnings));

  // A node the local file only names the way to holds nothing: it is the shared file's, and so is what is wrong with it.
  CombinedMenus way = Combine("[menu.work]\ntitle = \"W\"\n[menu.work.x]\ncommand = \"user.nope\"\n", "[menu.work.y]\ntitle = \"Y\"\n");
  Check(way.shared.warnings.size() == 1 && way.local.warnings.empty(), "a local table that only names the way under a shared node says nothing of the shared node's problem: " + Joined(way.local.warnings));
}

// A node the local file writes is checked on its own, whatever is above it.
void CombinedLocalNodes() {
  g_section = "combined local nodes";
  // Under a row of the shared file: the effective menu stops at the row, and the local table is still checked.
  CombinedMenus under_row = Combine("[menu.work]\ncommand = \"tab.archive\"\n", "[menu.work.bad]\ncommand = 3\n");
  Check(under_row.shared.warnings.empty() && under_row.local.warnings == Names({"menu.work: a row holds nothing under it; the 1 table under it is left out", "menu.work.bad: command must be text in quotes"}),
        "a table under a shared row is not used, and what is wrong with it is said: " + Joined(under_row.local.warnings));
  CombinedMenus fine_row = Combine("[menu.work]\ncommand = \"tab.archive\"\n", "[menu.work.fine]\ntitle = \"F\"\n");
  Check(fine_row.shared.warnings.empty() && fine_row.local.warnings == Names({"menu.work: a row holds nothing under it; the 1 table under it is left out"}), "a good table under a row is not used either: " + Joined(fine_row.local.warnings));
  // Under a group that nobody titles in the local file (the shared file does not have it either).
  CombinedMenus untitled = Combine(kSharedWork, "[menu.work.ci.rerun]\ncommand = 3\n");
  Check(untitled.shared.warnings.empty() && untitled.local.warnings == Names({"menu.work.ci: needs a title; the 1 table under it is left out too", "menu.work.ci.rerun: command must be text in quotes"}),
        "a table under an untitled group is checked as well: " + Joined(untitled.local.warnings));
  // Deep, under a shared row, and said once however many ways find it.
  CombinedMenus deep = Combine("[menu.work]\ncommand = \"tab.archive\"\n", "[menu.work.a]\ntitle = \"A\"\n[menu.work.a.b]\ncommand = \"user.nope\"\n");
  Check(deep.local.warnings.size() == 2 && deep.local.warnings[1] == "menu.work.a.b: command \"user.nope\" is not a command or an entry of commands.jsonc", "a table below a table under a row: " + Joined(deep.local.warnings));
  // A row of the local file with tables under it, below a shared row: the effective menu stops at the shared row, and the local row says its own.
  CombinedMenus row_in_row = Combine("[menu.x]\ncommand = \"tab.archive\"\n", "[menu.x.r]\ncommand = \"tab.archive\"\n[menu.x.r.t]\ntitle = \"T\"\n");
  Check(row_in_row.local.warnings == Names({"menu.x: a row holds nothing under it; the 2 tables under it are left out", "menu.x.r: a row holds nothing under it; the 1 table under it is left out"}),
        "a local row with a table under it, under a shared row: " + Joined(row_in_row.local.warnings));
  // Four levels is the most, whatever is above: the reader is told how far down the table is.
  CombinedMenus deep_down = Combine("", "[menu.a.b.c.d.e]\ntitle = \"E\"\n");
  Check(deep_down.local.warnings.size() == 2 && deep_down.local.warnings[1] == "menu.a.b.c.d.e: is more than 4 levels deep", "a table five levels down is refused on its own: " + Joined(deep_down.local.warnings));
  // An id is at most 48 bytes, counting the groups above it.
  const std::string long_a(30, 'a'), long_b(30, 'b');
  CombinedMenus long_id = Combine("[menu." + long_a + "]\ncommand = \"tab.archive\"\n", "[menu." + long_a + "." + long_b + "]\ntitle = \"B\"\n");
  Check(long_id.local.warnings.size() == 2 && long_id.local.warnings[1] == "menu." + long_a + "." + long_b + ": id is longer than 48 bytes", "an id counts the groups above it: " + Joined(long_id.local.warnings));
  // …and at the edge: 48 bytes is fine, 49 is not (the dot between the groups counts).
  const std::string edge_a(23, 'a'), edge_b(24, 'b');
  CombinedMenus edge = Combine("", "[menu." + edge_a + "]\ntitle = \"A\"\n[menu." + edge_a + "." + edge_b + "]\ncommand = \"user.standup\"\n");
  Check(edge.shared.warnings.empty() && edge.local.warnings.empty(), "an id of 48 bytes is fine: " + Joined(edge.local.warnings));
  CombinedMenus over_edge = Combine("", "[menu." + edge_a + "]\ntitle = \"A\"\n[menu." + edge_a + "." + edge_b + "b]\ncommand = \"user.standup\"\n");
  Check(over_edge.local.warnings == Names({"menu." + edge_a + "." + edge_b + "b: id is longer than 48 bytes"}), "an id of 49 bytes is not: " + Joined(over_edge.local.warnings));
  // The id of an entry can be longer than any command's (an id of an entry is up to 64 bytes): its empty table in the local file is still an override, and changes nothing,
  // so what is wrong with the shared table is the shared file's.
  const std::string entry_id = "user." + std::string(35, 'e');
  CombinedMenus long_entry = Combine("[menu." + entry_id + "]\nhidden = \"yes\"\n", "[menu." + entry_id + "]\n", {entry_id});
  Check(long_entry.shared.warnings == Names({"menu." + entry_id + ": hidden must be true or false"}) && long_entry.local.warnings.empty(),
        "an empty local table at an entry with a long id changes nothing: " + Joined(long_entry.shared.warnings) + " / " + Joined(long_entry.local.warnings));
  // Each table is looked at afresh: past the 500th table of the file the effective menu stops reading, and a local row with a table under it is still said.
  std::string crowd;
  for (int n = 0; n < 505; ++n) crowd += "[menu.g" + std::to_string(n) + "]\ntitle = \"G\"\n";
  CombinedMenus past = Combine("", crowd + "[menu.r]\ncommand = \"tab.archive\"\n[menu.r.t]\ntitle = \"T\"\n");
  bool says_row = false;
  for (const std::string& line : past.local.warnings) says_row = says_row || line == "menu.r: a row holds nothing under it; the 1 table under it is left out";
  Check(past.resolved.nodes.size() == 500 && says_row, "a table past the limit is still checked on its own: " + Joined(past.local.warnings));
  // The cap is applied last.
  std::string many = "";
  for (int n = 0; n < 24; ++n) many += "[menu.work.t" + std::to_string(n) + "]\ncommand = 3\n";
  CombinedMenus capped = Combine("[menu.work]\ncommand = \"tab.archive\"\n", many);
  Check(capped.local.warnings.size() == 20 && capped.local.more_warnings == 5 && capped.shared.warnings.empty(), "24 bad tables and the row's line: 20 listed, 5 counted: " + std::to_string(capped.local.more_warnings));
}

// An empty local table at an override changes nothing; at anything else it is the node, which holds no field.
void CombinedEmptyOverride() {
  g_section = "combined empty override";
  CombinedMenus hide = Combine("[menu.tab.archive]\nhidden = true\n", "[menu.tab.archive]\n");
  const MenuNode* archive = hide.resolved.OverrideOf("tab.archive");
  Check(archive != nullptr && archive->hidden && hide.shared.warnings.empty() && hide.local.warnings.empty(), "an empty local override leaves the shared hide: " + Joined(hide.local.warnings));
  CombinedMenus entry = Combine("[menu.user.standup]\ntitle = \"Stand\"\naliases = [\"s\"]\n", "[menu.user.standup]\n");
  const MenuNode* standup = entry.resolved.OverrideOf("user.standup");
  Check(standup != nullptr && standup->title == "Stand" && standup->aliases == Names({"s"}) && entry.local.warnings.empty(), "an empty local override of an entry leaves the shared title and aliases");
  CombinedMenus action = Combine("[menu.site.toggle_blocking]\nhidden = true\n", "[menu.site.toggle_blocking]\n[menu.tab.archive]\n");
  Check(action.resolved.OverrideOf("site.toggle_blocking") != nullptr && action.resolved.OverrideOf("site.toggle_blocking")->hidden && action.resolved.OverrideOf("tab.archive") == nullptr && action.local.warnings.empty(),
        "an empty local override of an action leaves the hide, and one the shared file does not have is nothing");
  // A field of the local file still replaces; the shared fields are not merged into it.
  CombinedMenus replace = Combine("[menu.tab.archive]\nhidden = true\ntitle = \"Old\"\n", "[menu.tab.archive]\ntitle = \"New\"\n");
  const MenuNode* replaced = replace.resolved.OverrideOf("tab.archive");
  Check(replaced != nullptr && replaced->title == "New" && !replaced->hidden, "a local override with a field replaces the shared one");
  // An empty table that is not an override is the node: an empty local group takes the shared group's title away, and the local file says so.
  CombinedMenus group = Combine("[menu.work]\ntitle = \"Work\"\n", "[menu.work]\n");
  Check(group.shared.warnings.empty() && group.local.warnings.size() == 1 && group.local.warnings[0].rfind("menu.work: needs a title", 0) == 0, "an empty local group is the node and holds no title: " + Joined(group.local.warnings));
  // The overlay alone, given the ids.
  const Value shared = ParseOrDie("[menu.tab.archive]\nhidden = true\n");
  const Value local = ParseOrDie("[menu.tab.archive]\n");
  const Names ids = {"tab.archive"};
  Check(IsMenuNodeDefined(*local.Find("menu")->Find("tab")->Find("archive")) && !IsMenuNodeDefined(*local.Find("menu")->Find("tab")->Find("archive"), true), "an empty table is a node unless its id is an override");
  Check(OverlayEntries(shared, local, "menu", ids).merged.Find("menu")->Find("tab")->Find("archive")->Find("hidden") != nullptr, "the overlay keeps the shared fields when it is told the id is an override");
  Check(OverlayEntries(shared, local, "menu").merged.Find("menu")->Find("tab")->Find("archive")->Find("hidden") == nullptr, "and without the ids an empty table is a node, as before");
}

// A problem of the file as a whole is told apart by the table its key is in.
void CombinedFileProblems() {
  g_section = "combined file problems";
  const std::string text = "bad = 1\n[menu]\nbad = 2\n";
  const MenusResolved r = Resolve(text);
  Check(r.diagnostics.size() == 2 && r.diagnostics[0].table.empty() && r.diagnostics[1].table == "menu", "two keys of one name in two tables are two problems");
  Check(r.warnings.size() == 2 && r.warnings[0] == "unknown key \"bad\"; menus.toml has [menu...] tables only" && r.warnings[1].rfind("menu: unknown key \"bad\"", 0) == 0, "and say which table: " + Joined(r.warnings));
  CombinedMenus in_local = Combine("", text);
  Check(in_local.local.warnings.size() == 2 && in_local.shared.warnings.empty(), "the local file says both: " + Joined(in_local.local.warnings));
  CombinedMenus in_shared = Combine(text, "");
  Check(in_shared.shared.warnings.size() == 2 && in_shared.local.warnings.empty(), "and so does the shared file: " + Joined(in_shared.shared.warnings));
  CombinedMenus in_both = Combine(text, text);
  Check(in_both.shared.warnings.size() == 2 && in_both.local.warnings.size() == 2, "each file keeps its two");
}

// The most memory the process has used so far, in bytes; -1 where it cannot be asked.
long long PeakBytes() {
#if defined(__APPLE__)
  rusage usage{};
  return getrusage(RUSAGE_SELF, &usage) == 0 ? static_cast<long long>(usage.ru_maxrss) : -1;
#elif defined(__linux__)
  rusage usage{};
  return getrusage(RUSAGE_SELF, &usage) == 0 ? static_cast<long long>(usage.ru_maxrss) * 1024 : -1;
#else
  return -1;
#endif
}

// How much the peak may grow while ten thousand tables under a 60 KB key are read. Under AddressSanitizer freed blocks wait in a quarantine of 256 MiB, which counts in the
// peak, so the bound is wider there; the old code grew the peak by 685 MiB without it and by 1370 MiB with it, the code now by 14 MiB and 357 MiB.
#if defined(__SANITIZE_ADDRESS__)
constexpr long long kPeakGrowthBound = 700ll << 20;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
constexpr long long kPeakGrowthBound = 700ll << 20;
#else
constexpr long long kPeakGrowthBound = 150ll << 20;
#endif
#else
constexpr long long kPeakGrowthBound = 150ll << 20;
#endif

// A key of 60 KB that is refused (an id is at most 48 bytes), with ten thousand small tables under it. Each of them is judged on its own, and each is wrong for the same
// reason, so nothing in this may hold the long key once for each table: the keys above a table are kept once for the whole walk, and the problems past the twenty lines are
// counted, not built. Written the way a file can be 1 MiB: the tables are inline, so the key is written once. It ran to gigabytes, and to minutes under a sanitizer.
// Run first, so the peak it leaves is its own.
void CombinedLongKey() {
  g_section = "combined long key";
  constexpr int kTables = 10000;
  const std::string parent(60000, 'a');
  std::string children;
  for (int i = 0; i < kTables; ++i) children += "c" + std::to_string(i) + " = { x = 1 }\n";
  const std::string local = "[menu." + parent + "]\n" + children;
  Check(local.size() < (1u << 20), "the file is under the size limit: " + std::to_string(local.size()));

  const long long before = PeakBytes();
  const auto started = std::chrono::steady_clock::now();
  const CombinedMenus r = Combine("", local);
  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
  const long long grown = PeakBytes() - before;
  // The key itself is a problem (the effective menu says it, and the local file wrote it), then one line for each of the first tables, and the rest are counted.
  Check(r.shared.warnings.empty() && r.shared.more_warnings == 0, "the shared file says nothing");
  Check(r.local.warnings.size() == kMaxMenusWarnings && r.local.more_warnings == static_cast<size_t>(kTables) + 1 - kMaxMenusWarnings,
        "the local file says twenty lines and counts the rest: " + std::to_string(r.local.warnings.size()) + " and " + std::to_string(r.local.more_warnings));
  Check(!r.local.warnings.empty() && r.local.warnings[0].find("id is longer than 48 bytes") != std::string::npos && r.local.warnings[0].size() < 300, "a line holds a cut key, not the key: " + std::to_string(r.local.warnings.empty() ? 0 : r.local.warnings[0].size()));
  for (const std::string& line : r.local.warnings) Check(line.size() < 400, "every line is short: " + std::to_string(line.size()));
  Check(seconds < 3.0, "ten thousand tables under a 60 KB key finish in a moment: " + std::to_string(seconds) + " s");
  if (before >= 0) Check(grown < kPeakGrowthBound, "…and in bounded memory: the peak grew by " + std::to_string(grown >> 20) + " MiB");

  // The same key in both files, with a field in the shared one and a table in the local one for each name: ten thousand clashes, each at the same long key.
  std::string shared_children;
  for (int i = 0; i < kTables; ++i) shared_children += "c" + std::to_string(i) + " = 1\n";
  const std::string shared = "[menu." + parent + "]\n" + shared_children;
  const long long before_clashes = PeakBytes();
  const auto started_clashes = std::chrono::steady_clock::now();
  const CombinedMenus c = Combine(shared, local);
  const double clash_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started_clashes).count();
  const long long clash_grown = PeakBytes() - before_clashes;
  Check(c.local.warnings.size() == kMaxMenusWarnings && c.local.more_warnings == 2 * static_cast<size_t>(kTables) - kMaxMenusWarnings, "ten thousand clashes and a refused table for each: twenty lines and a count: " + std::to_string(c.local.warnings.size()) + " and " + std::to_string(c.local.more_warnings));
  Check(!c.local.warnings.empty() && c.local.warnings[0].find("cannot share a name") != std::string::npos && c.local.warnings[0].size() < 400, "each is a short line");
  Check(clash_seconds < 3.0, "…in a moment: " + std::to_string(clash_seconds) + " s");
  if (before_clashes >= 0) Check(clash_grown < kPeakGrowthBound, "…and in bounded memory: the peak grew by " + std::to_string(clash_grown >> 20) + " MiB");
}

// ---- Safe mode and the loader ----

void Loader() {
  g_section = "loader";
  bool listed = false;
  for (const char* known : kKnownFiles) listed = listed || std::string(known) == kMenusFileName;
  Check(listed && std::string(kMenusFileName) == "menus.toml" && IsKnownFile("menus.toml") && !IsKnownFile("menus.toml.bak") && !IsKnownFile("menu.toml"), "kKnownFiles lists menus.toml");
  Check(FormatOfFile("menus.toml") == FileFormat::kToml && IsWritableFormat("menus.toml") && HasLocalOverlay("menus.toml") && OverlayKindKey("menus.toml") == "menu" && HasExample("menus.toml"),
        "it is TOML, has an overlay called menu and a shipped example");
  const Value tables = ParseOrDie("[a]\ntitle = \"a\"\n[b]\n[c.d]\ne = 1\n");
  Check(tables.Find("a") && IsMenuNodeDefined(*tables.Find("a")) && tables.Find("b") && IsMenuNodeDefined(*tables.Find("b")) && tables.Find("c") && !IsMenuNodeDefined(*tables.Find("c")),
        "a table with a field, or an empty table, is a node; the path to one is not");

  // The file as the loader reads it: the shipped default and the person's file merged.
  LayerInput in;
  in.name = kMenusFileName;
  in.defaults_text = "# shipped\n";
  UserRead user;
  user.kind = UserRead::Kind::kContent;
  user.text = "[menu.work]\ntitle = \"Work\"\n[menu.tab.archive]\ntitle = \"Done\"\n";
  in.user = user;
  LayerOutput out = LoadLayer(in);
  Check(out.status.state == FileState::kOk, "a good file loads");
  Check(ResolveMenus(out.merged, kRuns, {}).nodes.size() == 2, "and reads to two nodes");
  CheckEq(SummarizeStatus({out.status}).text, "All config files loaded", "the status line of a good file");
  // A broken file keeps the last good menus.
  const Value last_good = *out.user_layer;
  in.user.text = "[menu.work\ntitle = \"Work\"\n";
  in.last_good_user = &last_good;
  out = LoadLayer(in);
  Check(out.status.state == FileState::kError && out.status.error.line == 1 && ResolveMenus(out.merged, kRuns, {}).nodes.size() == 2, "a broken file keeps the last menus that read cleanly");
  CheckEq(SummarizeStatus({out.status}).text.substr(0, 15), "menus.toml, lin", "and the status line names the file");
  // Safe mode: the config folder is not read, so the only layer is the shipped default, which sets nothing.
  in.last_good_user = nullptr;
  in.user = UserRead();
  out = LoadLayer(in);
  Check(out.status.state == FileState::kMissing && ResolveMenus(out.merged, kRuns, {}).nodes.empty(), "without the person's file (safe mode reads none) there are no menus");
}

// ---- The shipped default ----

void ShippedDefault(const std::string& path) {
  g_section = "shipped default";
  if (path.empty()) {
    Check(false, "no path to the shipped default was given");
    return;
  }
  std::ifstream in(path, std::ios::binary);
  Check(static_cast<bool>(in), "the shipped default can be read: " + path);
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  ParseResult parsed = Parse(text);
  Check(parsed.ok, "the shipped default parses");
  if (!parsed.ok) return;
  const MenusResolved r = ResolveMenus(parsed.value, kRuns, {});
  Check(r.nodes.empty() && r.warnings.empty(), "the shipped default sets nothing and has no warnings");
  Check(parsed.value.size() == 0, "and holds no key at all (every line is a comment)");
  Check(text.find("[menu.") != std::string::npos && text.find("Crescent's shipped defaults for menus.toml.") != std::string::npos, "it shows the [menu.<id>] form and is the shipped file");
  // Uncommented, the example the file shows is a good menu: the lines of the form "# [menu.x]" and "# key = value" are the example.
  std::string example;
  std::istringstream lines(text);
  for (std::string line; std::getline(lines, line);) {
    if (line.starts_with("# [menu.") || line.starts_with("# title = ") || line.starts_with("# hidden = ") || line.starts_with("# aliases = ") || line.starts_with("# command = ") ||
        line.starts_with("# order = ")) {
      example += line.substr(2) + "\n";
    }
  }
  const MenusResolved shown = Resolve(example);
  Check(shown.warnings.empty(), "the example reads without a warning: " + Joined(shown.warnings));
  CheckEq(Ids(shown), "work work.ci work.ci.rerun work.standup tab.archive site.toggle_blocking", "and gives the menus it describes");
  Check(shown.Find("tab.archive") != nullptr && shown.Find("tab.archive")->title == "Done" && shown.Find("site.toggle_blocking") != nullptr && shown.Find("site.toggle_blocking")->hidden, "an override and a hidden command");
  // The numbers the file states are the numbers the code has.
  Check(text.find("at most 500 tables") != std::string::npos && text.find("up to 4 levels") != std::string::npos && text.find("Up to 3 more words") != std::string::npos, "the limits it states are the code's");
  // The person's copy, with the header the Copy example button writes, reads as well.
  const std::string mine = UserExample("menus.toml", text);
  Check(mine != text && mine.rfind("# Your own menus.toml for Crescent Browser.", 0) == 0 && ParseOrDie(mine).size() == 0, "the person's copy reads and sets nothing");
}

}  // namespace

int main(int argc, char** argv) {
  CombinedLongKey();
  ModPanels();
  Kinds();
  Fields();
  Shapes();
  Reserved();
  Entries();
  Prefixes();
  HiddenRows();
  Order();
  Limits();
  SameRules();
  Combined();
  CombinedByPlace();
  CombinedByHolder();
  CombinedLocalNodes();
  CombinedEmptyOverride();
  CombinedFileProblems();
  Loader();
  if (argc > 1) ShippedDefault(argv[1]);
  std::printf("menus map: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
