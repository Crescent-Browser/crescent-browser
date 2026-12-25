// Copyright 2026 Crescent Authors. MIT License.
// menus.toml in the command bar and in Settings > Shortcuts (v0.2 step 3, PR 3.7), on the real config service, a real file system and a real watcher, and the pure
// functions the bar uses (crescent/menu_bar.h). Everything lives in temporary folders; nothing of the person's is read.
//
//   * an override renames a command (the bar and Settings > Shortcuts show "Done · Archive Tab"), the old name and the new aliases still find it, and `hidden` takes
//     it out of the bar while its override stays known (so its keys can keep working); a row of a menu that names a hidden command is not shown either;
//   * a hidden entry of commands.jsonc is out of title search and lists, and its alias and a space (and a key bound to it) still select it;
//   * a group lists its rows and groups in their order (`order`, then the file's), without hidden ones, rows that cannot run here and rows of a provider;
//     typed text finds a row by its title, by the command's own name and by the names it had before; typing filters and keeps the order, and the top of @actions lists
//     the groups first; a group is found by its alias; an empty group is still listed; a row is offered by the rule of the ordinary lists (CatalogCommandOffered);
//   * the path of groups the bar is in goes up one level, leaves, names itself ("Work › CI") and is cut where the file no longer has the group;
//   * the service follows the file live: an edit changes the menus, an edit that changes nothing tells nobody, a file that stops parsing keeps its last good menus,
//     and a change of commands.jsonc changes the rows that name its entries;
//   * local/menus.toml is laid over the file, reaches the bar when it alone changes, and says its own mistakes;
//   * a bad table is refused on its own with one warning (status line, config-status.json, the service's status);
//   * entries of commands.jsonc take the override's title, aliases and `hidden` in the rows the bar finds;
//   * with no config folder (safe mode) there are no menus, whatever the unread folder holds;
//   * the shipped default (--shipped-defaults=<path>) sets nothing and its examples are good menus;
//   * a row and an override that came from another computer do nothing when their command can start a program here, also when commands.jsonc says so only later, and with notes that cannot be
//     believed every row counts as one that came;
//   * the browser's own start (ConfigService::StartBrowserService) attaches the menus.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <limits>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/check_op.h"
#include "base/command_line.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/functional/bind.h"
#include "base/i18n/icu_util.h"
#include "base/no_destructor.h"
#include "base/run_loop.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/test/bind.h"
#include "base/test/task_environment.h"
#include "base/test/test_timeouts.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "crescent/command_bar_rank.h"
#include "crescent/command_file_entries.h"
#include "crescent/config_service.h"
#include "crescent/file_settings.h"
#include "crescent/link_file_routes.h"
#include "crescent/menu_bar.h"
#include "crescent/menu_file_entries.h"
#include "crescent/settings_shortcut_catalog.h"
#include "url/gurl.h"
#include <native/core/config/jsonc.h>

#if !BUILDFLAG(IS_WIN)
#include <native/core/sync/entry_sync.h>
#include <native/core/sync/providers/openssl_crypto.h>
#endif

namespace {

using crescent::CommandFileEntries;
using crescent::ConfigService;
using crescent::ConfigServiceOptions;
using crescent::MenuFileEntries;
namespace config = crescent::config;

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

std::u16string W(const std::string& text) { return base::UTF8ToUTF16(text); }

// The ids of the listed rows, in order.
std::string RowIds(const std::vector<crescent::MenuListedRow>& rows) {
  std::string out;
  for (const crescent::MenuListedRow& row : rows) out += (out.empty() ? "" : " ") + row.node->id;
  return out;
}
// The ids of the nodes, in order.
std::string NodeIds(const config::MenusResolved& menus) {
  std::string out;
  for (const config::MenuNode& node : menus.nodes) out += (out.empty() ? "" : " ") + node.id;
  return out;
}
bool Has(const std::vector<std::string>& lines, const std::string& line) {
  for (const std::string& l : lines)
    if (l == line) return true;
  return false;
}

// ---- The pure functions, on menus read from text ----
// BEGIN PURE

config::MenusResolved Resolve(const std::string& text, const std::vector<std::string>& runs = {"user.standup", "user.jira"}, const std::vector<std::string>& waits = {}) {
  config::ParseResult parsed = config::Parse(text);
  Check(parsed.ok, "the test menu parses");
  return config::ResolveMenus(parsed.value, runs, waits);
}

const char kMenus[] = R"(
[menu.tab.archive]
title = "Done"
aliases = ["fin"]

[menu.site.toggle_blocking]
hidden = true

[menu.work]
title = "Work"
aliases = ["w"]

[menu.work.standup]
command = "user.standup"
order = 10

[menu.work.jira]
command = "user.jira"
title = "Board"

[menu.work.later]
command = "user.later"

[menu.work.ci]
title = "CI"
order = -1

[menu.work.ci.rerun]
command = "user.jira"
title = "Run CI Again"

[menu.play]
title = "Play"

[menu.secret]
title = "Secret"
aliases = ["sec"]
hidden = true
)";

// What the bar knows about a row's command in these tests: its own name, and whether it can run here and now.
struct RowWorld {
  std::vector<std::string> unavailable;
  crescent::MenuRowFacts operator()(const config::MenuNode& node) const {
    crescent::MenuRowFacts known;
    known.own_name = node.command == "user.jira" ? W("Jira Board") : node.command == "user.standup" ? W("Standup") : W("Archive Tab");
    known.available = std::find(unavailable.begin(), unavailable.end(), node.command) == unavailable.end();
    return known;
  }
};

void OverridesRenameHideAndFind() {
  const config::MenusResolved menus = Resolve(kMenus, {"user.standup", "user.jira"}, {"user.later"});
  Check(menus.warnings.size() == 1 && menus.warnings[0].find("menu.work.later: user.later is a provider, which runs only after its alias") == 0, "the only warning is the waiting row");
  const config::MenuNode* done = menus.OverrideOf("tab.archive");
  const config::MenuNode* blocking = menus.OverrideOf("site.toggle_blocking");
  Check(done != nullptr && done->title == "Done" && blocking != nullptr && blocking->hidden && menus.OverrideOf("tab.close") == nullptr, "an override is found by the command's id");
  Check(menus.OverrideOf("work") == nullptr && menus.OverrideOf("user.standup") == nullptr, "a group and a row are not overrides");

  Check(crescent::MenuShownName(done, u"Archive Tab") == u"Done" && crescent::MenuShownName(nullptr, u"Archive Tab") == u"Archive Tab" &&
            crescent::MenuShownName(blocking, u"Site Blocking") == u"Site Blocking",
        "the bar shows the new title, else the command's own name (a hidden override without a title changes no name)");
  Check(crescent::MenuSettingsLabel(done, u"Archive Tab") == u"Done · Archive Tab", "Settings > Shortcuts says \"Done · Archive Tab\" so the command is still known");
  Check(crescent::MenuSettingsLabel(nullptr, u"Archive Tab") == u"Archive Tab" && crescent::MenuSettingsLabel(blocking, u"Site Blocking") == u"Site Blocking",
        "…and the command's own name when there is no new title");
  Check(crescent::MenuHides(blocking) && !crescent::MenuHides(done) && !crescent::MenuHides(nullptr), "hidden takes a command out of the bar");
  Check(std::u16string(crescent::kMenuHiddenMark) == u"Hidden from the command bar", "Settings marks it so");
  Check(std::u16string(crescent::kMenuEmptyNote) == u"Nothing in this menu yet" && std::u16string(crescent::kUserCommandNeedsText) == u"type what to search", "the bar's two sentences for an empty group and a search row");

  Check(crescent::MenuNodeScore(u"done", done, u"Archive Tab", {}) == crescent::kCommandBarNameStartScore, "the new title finds the command");
  Check(crescent::MenuNodeScore(u"archive tab", done, u"Archive Tab", {}) == crescent::kCommandBarNameStartScore, "typing the name Crescent gave it still finds it");
  Check(crescent::MenuNodeScore(u"arch", done, u"Archive Tab", {}) > 0, "…by the start of that name");
  Check(crescent::MenuNodeScore(u"fin", done, u"Archive Tab", {}) == crescent::kCommandBarAliasScore, "a new alias finds it");
  Check(crescent::MenuNodeScore(u"zzz", done, u"Archive Tab", {}) == 0 && crescent::MenuNodeScore(u"", done, u"Archive Tab", {}) == 0, "nothing else does, and nothing typed finds nothing");
  Check(crescent::MenuNodeScore(u"archive tab", nullptr, u"Archive Tab", {}) == crescent::kCommandBarNameStartScore && crescent::MenuNodeScore(u"done", nullptr, u"Archive Tab", {}) == 0,
        "without an override only the command's own name finds it");
  Check(crescent::MenuNodeScore(u"close", nullptr, u"Close Tab", {u"cl"}) > 0 && crescent::MenuNodeScore(u"cl", nullptr, u"Close Tab", {u"cl"}) >= crescent::kCommandBarAliasScore,
        "the command's own aliases still find it");
}

void GroupsListTheirRowsInOrder() {
  const config::MenusResolved menus = Resolve(kMenus, {"user.standup", "user.jira"}, {"user.later"});
  RowWorld world;
  const std::string top = RowIds(crescent::MenuGroupRows(menus, "", u"", world));
  Check(top == "work play", "the top level lists the groups in the file's order, not the hidden one or the overrides: " + top);
  const std::vector<crescent::MenuListedRow> work = crescent::MenuGroupRows(menus, "work", u"", world);
  Check(RowIds(work) == "work.ci work.jira work.standup", "a group lists its rows by order, then the file's, and leaves out the row of a provider: " + RowIds(work));
  Check(work.size() == 3 && work[0].title == u"CI" && work[1].title == u"Board" && work[2].title == u"Standup",
        "a row shows its own title, else its command's own name; a group its title");
  Check(RowIds(crescent::MenuGroupRows(menus, "work.ci", u"", world)) == "work.ci.rerun" && crescent::MenuGroupRows(menus, "work.ci", u"", world)[0].title == u"Run CI Again",
        "a group inside a group lists its own rows");
  Check(crescent::MenuGroupRows(menus, "play", u"", world).empty(), "an empty group lists nothing (the bar says it is empty) ...");
  Check(RowIds(crescent::MenuGroupRows(menus, "", u"pla", world)) == "play", "...and is still found at the top level");
  Check(crescent::MenuGroupRows(menus, "nothing", u"", world).empty(), "a group that does not exist lists nothing");

  Check(RowIds(crescent::MenuGroupRows(menus, "work", u"board", world)) == "work.jira" && crescent::MenuGroupRows(menus, "work", u"board", world)[0].score == crescent::kCommandBarNameStartScore,
        "typed text finds a row by its title");
  Check(RowIds(crescent::MenuGroupRows(menus, "work", u"jira", world)) == "work.jira", "…and by the command's own name, which the new title does not hide");
  Check(RowIds(crescent::MenuGroupRows(menus, "work", u"stand", world)) == "work.standup", "…and a row with no title by its command's name");
  Check(RowIds(crescent::MenuGroupRows(menus, "work", u"c", world)) == "work.ci", "…and a group by its title");
  Check(crescent::MenuGroupRows(menus, "work", u"zzz", world).empty(), "text that finds nothing lists nothing");
  Check(RowIds(crescent::MenuGroupRows(menus, "", u"w", world)) == "work" && crescent::MenuGroupRows(menus, "", u"w", world)[0].score >= crescent::kCommandBarAliasScore,
        "a group is found by its alias too");

  RowWorld jira_off;
  jira_off.unavailable = {"user.jira"};
  Check(RowIds(crescent::MenuGroupRows(menus, "work", u"", jira_off)) == "work.ci work.standup", "a row whose command cannot run here and now is not listed");
  Check(crescent::MenuGroupRows(menus, "work.ci", u"", jira_off).empty(), "…in any group");

  // A group whose own `hidden` is set takes its rows with it; a hidden row alone goes.
  const config::MenusResolved hidden = Resolve("[menu.a]\ntitle = \"A\"\nhidden = true\n[menu.a.x]\ncommand = \"user.jira\"\n[menu.b]\ntitle = \"B\"\n[menu.b.x]\ncommand = \"user.jira\"\nhidden = true\n"
                                               "[menu.b.y]\ncommand = \"user.standup\"\n");
  Check(RowIds(crescent::MenuGroupRows(hidden, "", u"", world)) == "b" && RowIds(crescent::MenuGroupRows(hidden, "b", u"", world)) == "b.y", "hidden leaves a group or a row out");
}

void GroupAliasesAndThePath() {
  const config::MenusResolved menus = Resolve(kMenus, {"user.standup", "user.jira"}, {"user.later"});
  const config::MenuNode* found = crescent::MenuGroupForAlias(menus, u"w");
  Check(found != nullptr && found->id == "work" && crescent::MenuGroupForAlias(menus, u"W") == found && crescent::MenuGroupForAlias(menus, u" w ") == found, "a group's alias, in any case");
  Check(crescent::MenuGroupForAlias(menus, u"sec") == nullptr, "a hidden group has no alias");
  Check(crescent::MenuGroupForAlias(menus, u"x") == nullptr && crescent::MenuGroupForAlias(menus, u"") == nullptr && crescent::MenuGroupForAlias(menus, u"work") == nullptr,
        "a word that is no alias finds no group (the title is not an alias)");
  Check(crescent::MenuGroupLabel(menus, "work.ci") == u"CI" && crescent::MenuGroupLabel(menus, "nothing").empty(), "a group's pill is its title");

  crescent::MenuGroupPath path;
  Check(path.empty() && path.depth() == 0 && path.current().empty() && path.Label(menus).empty(), "the bar starts outside the menu");
  path.Enter("work");
  path.Enter("work.ci");
  Check(!path.empty() && path.depth() == 2 && path.current() == "work.ci" && path.Label(menus) == u"Work › CI", "two groups deep: the pill reads \"Work › CI\"");
  Check(path.Up() && path.current() == "work" && path.Label(menus) == u"Work", "Backspace goes up one level and the bar is still in the menu");
  Check(!path.Up() && path.empty(), "…and the next one leaves it");
  Check(!path.Up() && path.empty(), "going up from outside the menu stays outside");
  path.Enter("work");
  path.Enter("work.ci");
  const crescent::MenuOrigin none = path.Leave();
  Check(path.empty() && none.scope == crescent::BarScope::kNone && none.keyword.empty(), "Escape leaves the menu at once, from the top level");

  // What the bar was in before the first group comes back with Leave (the keyword scope @actions, here), and only the first group's origin is kept.
  path.Enter("work", crescent::BarScope::kActions, u"@actions");
  path.Enter("work.ci", crescent::BarScope::kNone, u"");
  crescent::MenuOrigin back = path.Leave();
  Check(path.empty() && back.scope == crescent::BarScope::kActions && back.keyword == u"@actions", "…and gives back the scope the bar was in before the first group");
  back = path.Leave();
  Check(back.scope == crescent::BarScope::kNone && back.keyword.empty(), "…once: a second Leave has nothing to give back");
  path.Enter("work", crescent::BarScope::kActions, u"@actions");
  Check(!path.Up() && path.empty(), "Backspace out of the first group leaves the menu...");
  Check(path.Leave().scope == crescent::BarScope::kActions, "...and the origin is still there to give back");

  // The file changed while the bar was open.
  path.Enter("work");
  path.Enter("work.ci");
  Check(!path.Trim(menus) && path.depth() == 2, "a path whose groups are all still there is kept");
  const config::MenusResolved smaller = Resolve("[menu.work]\ntitle = \"Work\"\n");
  Check(path.Trim(smaller) && path.depth() == 1 && path.current() == "work", "a path is cut where the file no longer has the group");
  Check(path.Trim(Resolve("")) && path.empty(), "…all the way when the menu is gone");
  path.Enter("secret");
  Check(path.Trim(menus) && path.empty(), "a group that became hidden is left");
  path.Enter("tab.archive");
  Check(path.Trim(menus) && path.empty(), "an override is not a group");
  path.Enter("work");
  path.Enter("work.jira");
  Check(path.Trim(menus) && path.depth() == 1, "a row is not a group");
}

// `hidden` wins in every place the command is listed: a row of a menu that names it is not shown either (core warns of it when the file is checked).
void HiddenWinsOverTheRowsThatNameTheCommand() {
  const config::MenusResolved menus = Resolve(
      "[menu.tab.archive]\nhidden = true\n[menu.user.jira]\nhidden = true\n"
      "[menu.finish]\ncommand = \"tab.archive\"\n[menu.board]\ncommand = \"user.jira\"\n[menu.standup]\ncommand = \"user.standup\"\n"
      "[menu.work]\ntitle = \"Work\"\n[menu.work.finish]\ncommand = \"tab.archive\"\n[menu.work.board]\ncommand = \"user.jira\"\n[menu.work.standup]\ncommand = \"user.standup\"\n"
      "[menu.work.deep]\ntitle = \"Deep\"\n[menu.work.deep.finish]\ncommand = \"tab.archive\"\n");
  RowWorld world;
  Check(RowIds(crescent::MenuGroupRows(menus, "", u"", world)) == "standup work", "at the top level a row that names a hidden command (a registry command or an entry) is not shown: " + RowIds(crescent::MenuGroupRows(menus, "", u"", world)));
  Check(RowIds(crescent::MenuGroupRows(menus, "work", u"", world)) == "work.standup work.deep", "…nor in a group: " + RowIds(crescent::MenuGroupRows(menus, "work", u"", world)));
  Check(crescent::MenuGroupRows(menus, "work.deep", u"", world).empty(), "…nor in a group inside a group");
  Check(RowIds(crescent::MenuGroupRows(menus, "work", u"finish", world)).empty() && RowIds(crescent::MenuGroupRows(menus, "", u"archive", world)).empty(), "…and typing its names finds nothing either");
  Check(menus.warnings.size() == 5 && Has(menus.warnings, "menu.work.finish: names tab.archive, which is hidden; the row is not shown") &&
            Has(menus.warnings, "menu.work.board: names user.jira, which is hidden; the row is not shown"),
        "core says so in the warnings, with the row's place");
}

// Typing filters a group and never re-orders it; the top of @actions lists the groups before the rows beside them, whatever the rows' `order`.
void GroupsComeFirstAndTypingKeepsTheOrder() {
  const config::MenusResolved menus =
      Resolve("[menu.solo]\ncommand = \"user.standup\"\norder = -5\n[menu.g]\ntitle = \"G\"\n[menu.g.a]\ncommand = \"user.standup\"\ntitle = \"My Zed\"\n"
              "[menu.g.b]\ncommand = \"user.jira\"\ntitle = \"Zebra\"\n[menu.g.c]\ncommand = \"user.jira\"\ntitle = \"Zero\"\norder = -1\n");
  RowWorld world;
  Check(RowIds(crescent::MenuGroupRows(menus, "", u"", world)) == "solo g", "by default the row with the lower `order` is first: " + RowIds(crescent::MenuGroupRows(menus, "", u"", world)));
  Check(RowIds(crescent::MenuGroupRows(menus, "", u"", world, /*groups_first=*/true)) == "g solo", "with groups first the groups lead, whatever the order of the rows beside them");
  const std::vector<crescent::MenuListedRow> typed = crescent::MenuGroupRows(menus, "g", u"ze", world);
  Check(RowIds(typed) == "g.c g.a g.b", "typing keeps `order`, then the file's, and does not sort by how well the text matched: " + RowIds(typed));
  Check(typed.size() == 3 && typed[1].score < typed[2].score, "…though the later row matches better (so a sort by score would have moved it)");
  Check(RowIds(crescent::MenuGroupRows(menus, "g", u"zeb", world)) == "g.b", "…and text that only one row matches lists that one");
}

// A command that menus.toml renamed is still found by the names it had; a template says what to type whatever it is called now.
struct RenamedWorld {
  crescent::MenuRowFacts operator()(const config::MenuNode& node) const {
    crescent::MenuRowFacts known;
    known.available = true;
    if (node.command == "url.copy_clean") {
      known.own_name = u"Share";  // the registry's name after menus.toml's own override
      known.other_names = {u"Copy Clean URL"};
    } else {
      known.own_name = u"Find";
      known.other_names = {u"Search Docs"};
      known.needs_text = true;
    }
    return known;
  }
};
void OldNamesStillFindTheCommand() {
  const config::MenusResolved menus = Resolve(
      "[menu.url.copy_clean]\ntitle = \"Share\"\n[menu.user.docs]\ntitle = \"Find\"\n[menu.work]\ntitle = \"Work\"\n[menu.work.share]\ncommand = \"url.copy_clean\"\n"
      "[menu.work.docs]\ncommand = \"user.docs\"\n[menu.work.own]\ncommand = \"user.docs\"\ntitle = \"Look Up\"\n",
      {"user.docs"});
  RenamedWorld world;
  Check(RowIds(crescent::MenuGroupRows(menus, "work", u"share", world)) == "work.share", "the new name finds a row");
  Check(RowIds(crescent::MenuGroupRows(menus, "work", u"copy clean", world)) == "work.share", "…and so does the name the command had");
  Check(crescent::MenuGroupRows(menus, "work", u"copy clean", world)[0].title == u"Share", "…which still shows the new one");
  // A template is "name: type what to search" in a row, whether the row has a title of its own or not.
  const std::vector<crescent::MenuListedRow> all = crescent::MenuGroupRows(menus, "work", u"", world);
  Check(all.size() == 3 && all[1].title == u"Find: type what to search" && all[2].title == u"Look Up: type what to search", "a template row says what to type, with a title of its own or without");
  Check(all[0].title == u"Share", "…and any other row does not");
  Check(RowIds(crescent::MenuGroupRows(menus, "work", u"search docs", world)) == "work.docs work.own", "a template is found by the name it had too");

  // The top level (ActionRows) scores a command by its own name, by the registry's and by the override's: the three names all find it.
  const config::MenuNode* share = menus.OverrideOf("url.copy_clean");
  Check(crescent::MenuNodeScore(u"copy clean", share, u"Copy Clean URL", {}) > 0 && crescent::MenuNodeScore(u"share", share, u"Copy Clean URL", {}) > 0,
        "renaming the command to Share keeps Copy Clean URL findable at the top level");
  Check(crescent::MenuNodeScore(u"copy clean", share, u"Share Link", {}, {u"Copy Clean URL"}) > 0, "the registry's own name finds the command the bar's table calls something else");
  Check(crescent::MenuNodeScore(u"zzz", share, u"Copy Clean URL", {}, {u"Other"}) == 0, "…and nothing else does");
}

// What a row of Settings > Shortcuts says (settings_view.cc RenderShortcutRows draws exactly this).
void ShortcutRowsSayWhatTheyAre() {
  const config::MenusResolved menus = Resolve(
      "[menu.tab.archive]\ntitle = \"Done\"\n[menu.url.copy_clean]\nhidden = true\n[menu.url.copy_quote]\ntitle = \"Quote\"\nhidden = true\n[menu.tab.toggle_pin]\ntitle = \"Pin Tab\"\n");
  crescent::MenuShortcutRowText row = crescent::MenuShortcutRow(menus.OverrideOf("tab.archive"), u"Archive Tab", u"⌘E · Default");
  Check(row.label == u"Done · Archive Tab" && row.trailing == u"⌘E · Default", "a renamed command shows both names, and its keys");
  row = crescent::MenuShortcutRow(nullptr, u"Archive Tab", u"");
  Check(row.label == u"Archive Tab" && row.trailing == u"Unassigned", "a command with no override and no keys is Unassigned");
  row = crescent::MenuShortcutRow(menus.OverrideOf("url.copy_clean"), u"Copy Clean URL", u"⇧⌘C · Default");
  Check(row.label == u"Copy Clean URL" && row.trailing == u"Hidden from the command bar · ⇧⌘C · Default", "a hidden command says so before its keys");
  row = crescent::MenuShortcutRow(menus.OverrideOf("url.copy_clean"), u"Copy Clean URL", u"");
  Check(row.trailing == u"Hidden from the command bar · Unassigned", "…and when it has no keys");
  row = crescent::MenuShortcutRow(menus.OverrideOf("url.copy_quote"), u"Copy Quote", u"⌥⌘C · You");
  Check(row.label == u"Quote · Copy Quote" && row.trailing.starts_with(crescent::kMenuHiddenMark), "renamed and hidden: both");
  row = crescent::MenuShortcutRow(menus.OverrideOf("tab.toggle_pin"), u"Pin Tab", u"⌘D · Default");
  Check(row.label == u"Pin Tab", "a title equal to the command's own name is not said twice: " + base::UTF16ToUTF8(row.label));
  Check(crescent::MenuSettingsLabel(menus.OverrideOf("tab.toggle_pin"), u"Pin Tab") == u"Pin Tab", "…in the label the search looks at either");
}

// The ordinary lists offer a command of the shortcut catalog only in a bar of a new tab or of the current address (not a split pane's), and only when it can run: a
// row of a group is offered by the same rule.
void ACatalogCommandIsOfferedWhereTheOrdinaryListsOfferIt() {
  Check(crescent::CatalogCommandOffered(/*bar_lists_catalog=*/true, /*is_bar_command=*/false, /*is_go_to_space=*/false, /*enabled_here=*/true), "in a new tab's bar, enabled: offered");
  Check(!crescent::CatalogCommandOffered(false, false, false, true), "in a split pane's bar: not offered (it would act on the new pane's blank page)");
  Check(!crescent::CatalogCommandOffered(true, true, false, true), "the bar's own commands are not listed as commands");
  Check(!crescent::CatalogCommandOffered(true, false, true, true), "a Space is found by its name");
  Check(!crescent::CatalogCommandOffered(true, false, false, false), "a command the browser does not enable here is not offered");
}

std::vector<config::CommandEntry> EntriesOf(const std::string& jsonc) {
  const config::ParseResult parsed = config::ParseJsonc(jsonc);
  Check(parsed.ok, "the test commands parse");
  return config::ResolveCommands(parsed.value).entries;
}
std::string MatchIds(const std::vector<config::CommandEntry>& entries, const config::MenusResolved& menus, const std::string& typed, bool list_all = false) {
  std::string out;
  for (const crescent::CommandEntryMatch& match : crescent::MatchCommandEntries(entries, W(typed), GURL(), list_all, &menus)) out += (out.empty() ? "" : ",") + match.id;
  return out;
}

// `hidden` takes an entry out of title search, @actions and lists. Its word (an alias, its own or menus.toml's) and a space still select it, and so does a key bound to it.
void AHiddenEntryKeepsItsWordAndItsKey() {
  const std::vector<config::CommandEntry> entries = EntriesOf(R"({"commands": [
    {"id": "user.docs", "title": "Search Docs", "url": "https://docs.example.com/search?q={query}", "aliases": ["doc"]},
    {"id": "user.home", "title": "Docs Home", "url": "https://docs.example.com/"},
    {"id": "user.wiki", "title": "Wiki", "url": "https://wiki.example.com/?q={query}", "aliases": ["w"]},
    {"id": "user.notes", "title": "Find Notes", "url": "https://notes.example.com/?q={query}", "aliases": ["nt"]},
    {"id": "user.open", "title": "Status Page", "url": "https://status.example.com/"}]})");
  const config::MenusResolved menus = Resolve(
      "[menu.user.docs]\nhidden = true\n[menu.user.home]\nhidden = true\n[menu.user.wiki]\nhidden = true\naliases = [\"wk\"]\n[menu.user.notes]\nhidden = true\n",
      {"user.docs", "user.home", "user.wiki", "user.notes", "user.open"});
  Check(entries.size() == 5 && menus.warnings.empty(), "the test entries and menus are good");
  Check(MatchIds(entries, menus, "docs").empty() && MatchIds(entries, menus, "search docs").empty() && MatchIds(entries, menus, "wiki").empty(), "a hidden entry is not found by its title");
  Check(MatchIds(entries, menus, "doc").empty() && MatchIds(entries, menus, "wk").empty(), "…nor by its word alone, without the space: " + MatchIds(entries, menus, "doc"));
  Check(MatchIds(entries, menus, "", /*list_all=*/true) == "user.open", "…nor listed in @actions: " + MatchIds(entries, menus, "", true));

  // The word and a space select it: "doc ", and "doc what is a monad" leads with the text.
  Check(MatchIds(entries, menus, "doc ") == "user.docs", "its alias and a space select it: " + MatchIds(entries, menus, "doc "));
  const std::vector<crescent::CommandEntryMatch> waiting = crescent::MatchCommandEntries(entries, u"doc ", GURL(), false, &menus);
  Check(waiting.size() == 1 && !waiting[0].runnable && waiting[0].is_template && waiting[0].title == u"Search Docs: type what to search", "…and it waits for text");
  const std::vector<crescent::CommandEntryMatch> typed = crescent::MatchCommandEntries(entries, u"DOC what is a monad", GURL(), false, &menus);
  Check(typed.size() == 1 && typed[0].id == "user.docs" && typed[0].runnable && typed[0].text == u"what is a monad" && typed[0].title == u"Search Docs: what is a monad", "…with text it runs: " + (typed.empty() ? std::string("nothing") : base::UTF16ToUTF8(typed[0].title)));
  Check(MatchIds(entries, menus, "wk ") == "user.wiki" && MatchIds(entries, menus, "wk x") == "user.wiki" && MatchIds(entries, menus, "w x") == "user.wiki",
        "an alias menus.toml gave a hidden entry selects it too, and its own still does");
  // No title fallback: an entry with no alias has no word, so nothing typed selects it (its key runs it, below).
  Check(MatchIds(entries, menus, "docs home ").empty() && MatchIds(entries, menus, "docs home anything").empty() && MatchIds(entries, menus, "docs home").empty() && MatchIds(entries, menus, "home ").empty(),
        "a hidden entry with no alias is not selected by its title and a space: " + MatchIds(entries, menus, "docs home "));
  Check(crescent::CommandEntriesHaveAlias(entries, u"doc", &menus) && crescent::CommandEntriesHaveAlias(entries, u"wk", &menus), "the word still means the entry (it wins over a search engine's keyword)");

  // The key: it opens the bar with the word and a space typed, and that finds the entry.
  for (const config::CommandEntry& entry : entries) {
    const config::MenuNode* over = menus.OverrideOf(entry.id);
    const crescent::CommandEntryKeyPlan plan = crescent::PlanCommandEntryKey(entry, over, GURL());
    if (!entry.uses_query) {
      Check(!plan.bar_waits_for_text, "a key bound to an entry that is no template just runs it: " + entry.id);
      continue;
    }
    Check(plan.bar_waits_for_text && !plan.prefill.empty() && plan.prefill.back() == u' ', "a key bound to a search entry opens the bar and waits for the text: " + entry.id);
    Check(MatchIds(entries, menus, base::UTF16ToUTF8(plan.prefill)) == entry.id, "…and what it types finds the entry, hidden or not: " + entry.id + " typed \"" + base::UTF16ToUTF8(plan.prefill) + "\"");
  }
  Check(crescent::PlanCommandEntryKey(entries[0], menus.OverrideOf("user.docs"), GURL()).prefill == u"doc ", "the word is the entry's first alias");
  Check(crescent::PlanCommandEntryKey(entries[2], menus.OverrideOf("user.wiki"), GURL()).prefill == u"w ", "…its own, before the one menus.toml gave it");
  config::CommandEntry bare;
  bare.title = "Find Notes";
  config::MenuNode given;
  given.aliases = {"zz"};
  Check(crescent::CommandEntryKeyWord(bare, &given) == u"zz" && crescent::CommandEntryKeyWord(bare, nullptr).empty(), "an entry with no alias of its own is typed by menus.toml's alias; with none there is no word, and never its title");
  Check(crescent::CommandEntrySelectors(bare, nullptr).empty() && crescent::CommandEntrySelectors(bare, &given) == std::vector<std::u16string>({u"zz"}), "the words that select a hidden entry are its aliases only");
  Check(MatchIds(entries, menus, "nt ") == "user.notes", "a hidden template is selected by its word");
}
// The ids of the rows the bar would list for what is typed, best first (the bar's own merge: higher score first, the order of the file breaks a tie), and where Return on the
// first row goes.
struct EntryRanking {
  std::string ids;
  std::string first_host;
};
EntryRanking Ranked(const std::vector<config::CommandEntry>& entries, const config::MenusResolved& menus, const std::string& typed, const std::string& bound) {
  EntryRanking out;
  const std::vector<crescent::CommandEntryMatch> rows = crescent::CommandBarEntryRows(entries, crescent::CommandBarEntryContext(), W(typed), GURL(), &menus, bound);
  std::vector<int> scores;
  for (const crescent::CommandEntryMatch& row : rows) scores.push_back(row.score);
  bool first = true;
  for (const size_t index : crescent::CommandBarMergeOrder(scores, scores.size())) {
    out.ids += (out.ids.empty() ? "" : ",") + rows[index].id;
    if (!first) continue;
    first = false;
    const auto entry = std::find_if(entries.begin(), entries.end(), [&](const config::CommandEntry& item) { return item.id == rows[index].id; });
    if (entry == entries.end()) continue;
    const crescent::CommandEntryRun run = crescent::PlanCommandEntryRun(&*entry, rows[index].runnable, rows[index].text, GURL());
    out.first_host = run.kind == crescent::CommandEntryRun::Kind::kOpen ? run.url.host() : std::string();
  }
  return out;
}

// Two search entries share an alias and the first is hidden. The word alone does not say which one a key meant, so the bar remembers the entry the key was bound to while the
// first word typed is still the word the key typed, and that entry leads.
void AKeyReachesTheEntryItWasBoundTo() {
  const std::vector<config::CommandEntry> entries = EntriesOf(R"({"commands": [
    {"id": "user.docs_a", "title": "Docs A", "url": "https://a.example.com/?q={query}", "aliases": ["doc"]},
    {"id": "user.docs_b", "title": "Docs B", "url": "https://b.example.com/?q={query}", "aliases": ["doc"]}]})");
  const config::MenusResolved menus = Resolve("[menu.user.docs_a]\nhidden = true\n", {"user.docs_a", "user.docs_b"});
  Check(entries.size() == 2 && menus.warnings.empty(), "the two entries sharing an alias and the menus are good");
  // Without the key the tie goes to the first entry, which is the hidden one.
  Check(Ranked(entries, menus, "doc monad", "").ids == "user.docs_a,user.docs_b" && Ranked(entries, menus, "doc monad", "").first_host == "a.example.com",
        "no key: the tie goes to the first entry (the problem): " + Ranked(entries, menus, "doc monad", "").ids);
  // The key bound to the second one.
  const crescent::CommandEntryKeyPlan plan = crescent::PlanCommandEntryKey(entries[1], menus.OverrideOf("user.docs_b"), GURL());
  Check(plan.bar_waits_for_text && plan.prefill == u"doc " && plan.bound_id == "user.docs_b" && plan.bound_word == u"doc", "the key's plan names the entry and the word");
  const std::string kept = crescent::CommandEntryBoundTo(plan.bound_id, plan.bound_word, u"doc monad");
  Check(kept == "user.docs_b", "while the first word is still the word, the entry stays bound");
  const EntryRanking second = Ranked(entries, menus, "doc monad", kept);
  Check(second.ids == "user.docs_b,user.docs_a" && second.first_host == "b.example.com", "typing after the key's word reaches the second entry's destination: " + second.ids + " " + second.first_host);
  Check(Ranked(entries, menus, "doc ", crescent::CommandEntryBoundTo(plan.bound_id, plan.bound_word, u"doc ")).ids == "user.docs_b,user.docs_a", "and with nothing typed after the word the second leads too");
  // Bound to the first, hidden one: it still leads, as it did.
  const crescent::CommandEntryKeyPlan first_plan = crescent::PlanCommandEntryKey(entries[0], menus.OverrideOf("user.docs_a"), GURL());
  Check(Ranked(entries, menus, "doc monad", crescent::CommandEntryBoundTo(first_plan.bound_id, first_plan.bound_word, u"doc monad")).first_host == "a.example.com", "a key bound to the hidden entry reaches it");
  // The hidden entry second: the first is an ordinary entry that the same word finds, and the key bound to the hidden one still reaches it.
  const std::vector<config::CommandEntry> reversed = EntriesOf(R"({"commands": [
    {"id": "user.docs_b", "title": "Docs B", "url": "https://b.example.com/?q={query}", "aliases": ["doc"]},
    {"id": "user.docs_a", "title": "Docs A", "url": "https://a.example.com/?q={query}", "aliases": ["doc"]}]})");
  Check(Ranked(reversed, menus, "doc monad", "").first_host == "b.example.com" && Ranked(reversed, menus, "doc monad", "user.docs_a").first_host == "a.example.com",
        "a key bound to a hidden entry that comes second reaches it: " + Ranked(reversed, menus, "doc monad", "user.docs_a").ids);
  // The same when neither is hidden.
  const config::MenusResolved plain = Resolve("");
  Check(Ranked(entries, plain, "doc monad", "user.docs_b").first_host == "b.example.com" && Ranked(entries, plain, "doc monad", "").first_host == "a.example.com", "hidden or not, the bound entry leads");
  // Editing the word drops it: another word, the word with no space after it, text before it.
  Check(crescent::CommandEntryBoundTo("user.docs_b", u"doc", u"dox monad").empty() && crescent::CommandEntryBoundTo("user.docs_b", u"doc", u"doc").empty() &&
            crescent::CommandEntryBoundTo("user.docs_b", u"doc", u"x doc monad").empty() && crescent::CommandEntryBoundTo("user.docs_b", u"doc", u"").empty(),
        "an edited word no longer binds");
  Check(crescent::CommandEntryBoundTo("user.docs_b", u"doc", u"DOC monad") == "user.docs_b" && crescent::CommandEntryBoundTo("user.docs_b", u"doc", u"  doc　monad") == "user.docs_b" &&
            crescent::CommandEntryBoundTo("", u"doc", u"doc monad").empty() && crescent::CommandEntryBoundTo("user.docs_b", u"", u"doc monad").empty(),
        "case, the ideographic space and leading spaces do not matter; nothing bound, nothing kept");
  Check(Ranked(entries, menus, "dox monad", crescent::CommandEntryBoundTo(plan.bound_id, plan.bound_word, u"dox monad")).ids.empty(), "and the edited word finds neither");
}

// A row of the bar that is not an entry: an autocomplete match or an action, with the score the bar gives it.
struct OtherRow {
  std::string name;
  int score;
};
// The list the bar makes for what is typed, as AppendTypedRows makes it: the autocomplete matches, then the best three rows of ActionRows (the other actions and the rows of the
// entries, cut by score as BestRows cuts them), the best of them kept (reserved), and the merge by score (CommandBarMergeOrderKeeping) into at most `max_rows` rows. The names
// of the rows, best first.
std::string BarList(const std::vector<config::CommandEntry>& entries, const config::MenusResolved& menus, const std::string& typed, const std::string& bound,
                    const std::vector<OtherRow>& autocomplete, const std::vector<OtherRow>& actions, size_t max_rows = 8) {
  std::vector<std::string> names;
  std::vector<int> scores;
  for (const OtherRow& row : autocomplete) {
    names.push_back(row.name);
    scores.push_back(row.score);
  }
  std::vector<std::string> action_names;
  std::vector<int> action_scores;
  for (const OtherRow& row : actions) {
    action_names.push_back(row.name);
    action_scores.push_back(row.score);
  }
  for (const crescent::CommandEntryMatch& row : crescent::CommandBarEntryRows(entries, crescent::CommandBarEntryContext(), W(typed), GURL(), &menus, bound)) {
    action_names.push_back(row.id);
    action_scores.push_back(row.score);
  }
  std::vector<size_t> reserved;
  const std::vector<size_t> best = crescent::CommandBarMergeOrder(action_scores, 3);
  if (!best.empty()) reserved.push_back(names.size());
  for (const size_t index : best) {
    names.push_back(action_names[index]);
    scores.push_back(action_scores[index]);
  }
  std::string out;
  for (const size_t index : crescent::CommandBarMergeOrderKeeping(scores, max_rows, reserved)) out += (out.empty() ? "" : ",") + names[index];
  return out;
}
// The list without the one entry (the others, in the order they have when nothing is bound).
std::string Without(const std::string& list, const std::string& name) {
  std::string out;
  size_t from = 0;
  while (from <= list.size()) {
    size_t to = list.find(',', from);
    if (to == std::string::npos) to = list.size();
    const std::string part = list.substr(from, to - from);
    if (part != name && !part.empty()) out += (out.empty() ? "" : ",") + part;
    from = to + 1;
  }
  return out;
}

// What a key bound to a search entry opens is that entry first and selected, not only first among the entries that share its word: an action with the exact name of the word,
// or a page of the history with many hits, must not take Return away from it. The rest of the list stays as it was, below it.
void ABoundEntryLeadsTheWholeList() {
  const std::vector<config::CommandEntry> entries = EntriesOf(R"({"commands": [
    {"id": "user.settings", "title": "Search Settings", "url": "https://settings.example.com/?q={query}", "aliases": ["settings"]},
    {"id": "user.other", "title": "Other", "url": "https://other.example.com/?q={query}", "aliases": ["settings"]}]})");
  const config::MenusResolved plain = Resolve("", {"user.settings", "user.other"});
  const std::vector<OtherRow> history = {{"history", 1414}, {"history_hits", 1502}};
  const std::vector<OtherRow> settings_action = {{"action.settings", 1400}};
  const crescent::CommandEntryKeyPlan plan = crescent::PlanCommandEntryKey(entries[0], plain.OverrideOf("user.settings"), GURL());
  Check(plan.bound_id == "user.settings" && plan.bound_word == u"settings", "the key is bound to the entry");
  const auto bound_to = [&](const std::string& typed) { return crescent::CommandEntryBoundTo(plan.bound_id, plan.bound_word, W(typed)); };

  // The word typed and nothing after it: the template waits for text, "Settings" is an exact name (1400), the template alone scores 1150.
  const std::string waiting_free = BarList(entries, plain, "settings ", "", history, settings_action);
  Check(waiting_free.find("user.settings") != std::string::npos && waiting_free.substr(0, 7) != "user.se", "with no key the entry is below the exact action and the history (the problem): " + waiting_free);
  const std::string waiting = BarList(entries, plain, "settings ", bound_to("settings "), history, settings_action);
  Check(waiting.substr(0, std::string("user.settings,").size()) == "user.settings,", "bound: the entry is first, before the exact action name and the history: " + waiting);
  Check(Without(waiting, "user.settings") == Without(waiting_free, "user.settings"), "…and the rows below it keep their order: " + waiting + " / " + waiting_free);
  // Text after the word: the entry is runnable (1500). A page of the history with 88 hits (1502) beat it; so did anything above that.
  for (const int score : {1501, 1502, 1514, 2000, 100000, std::numeric_limits<int>::max() - 1}) {
    const std::vector<OtherRow> autocomplete = {{"history_hits", score}, {"history", 1414}};
    const std::string loose = BarList(entries, plain, "settings monad", "", autocomplete, settings_action);
    const std::string leading = BarList(entries, plain, "settings monad", bound_to("settings monad"), autocomplete, settings_action);
    Check(loose.substr(0, 12) == "history_hits", "no key: an autocomplete match of " + std::to_string(score) + " is first: " + loose);
    Check(leading.substr(0, std::string("user.settings,").size()) == "user.settings," && Without(leading, "user.settings") == Without(loose, "user.settings"),
          "bound: the entry is first over a match of " + std::to_string(score) + ", the rest in its order: " + leading);
  }
  // The entry that shares the word, not bound, is a row like another (it ties with the bound one before the key was bound to it).
  Check(Without(BarList(entries, plain, "settings monad", bound_to("settings monad"), history, settings_action), "user.settings").find("user.other") != std::string::npos, "the other entry of the word is still listed");
  // The cut of the action list to its best three: five other actions score above the entry's template (1150); it is not cut, and it still leads.
  const std::vector<OtherRow> crowd = {{"a1", 1400}, {"a2", 1300}, {"a3", 1290}, {"a4", 1280}, {"a5", 1240}, {"a6", 1200}};
  const std::string cut_free = BarList(entries, plain, "settings ", "", {}, crowd);
  Check(cut_free.find("user.settings") == std::string::npos, "no key: the template is cut with the actions below the best three: " + cut_free);
  const std::string cut = BarList(entries, plain, "settings ", bound_to("settings "), {}, crowd);
  Check(cut.substr(0, std::string("user.settings,").size()) == "user.settings,", "bound: the cut keeps it and it leads: " + cut);
  // It leads when it is the only row and when there are few rows to keep.
  Check(BarList(entries, plain, "settings ", bound_to("settings "), {}, {}, 1) == "user.settings", "one row of room: the bound entry");
  // A hidden entry leads as well.
  const config::MenusResolved hidden = Resolve("[menu.user.settings]\nhidden = true\n", {"user.settings", "user.other"});
  const std::string hidden_list = BarList(entries, hidden, "settings monad", bound_to("settings monad"), history, settings_action);
  Check(hidden_list.substr(0, std::string("user.settings,").size()) == "user.settings,", "a hidden entry the key was bound to leads too: " + hidden_list);
  // Editing the word: nothing is bound any more and the list is the ordinary one.
  Check(bound_to("settin monad").empty() && bound_to("settings").empty() && bound_to("x settings monad").empty(), "an edited word does not bind");
  Check(BarList(entries, plain, "settings monad", bound_to("settingsx monad"), history, settings_action) == BarList(entries, plain, "settings monad", "", history, settings_action),
        "…and then the list is the one nobody asked to lead");
  // An entry that is not offered here has no row, so nothing leads and nothing is missing from the others.
  const std::vector<config::CommandEntry> guarded = EntriesOf(R"({"commands": [
    {"id": "user.settings", "title": "Search Settings", "url": "https://settings.example.com/?q={query}", "aliases": ["settings"], "sites": ["example.com"]}]})");
  const std::string absent = BarList(guarded, plain, "settings monad", "user.settings", history, settings_action);
  Check(absent == BarList(guarded, plain, "settings monad", "", history, settings_action) && absent.find("user.settings") == std::string::npos, "an entry not offered on this page has no row to lead: " + absent);
}

// A hidden entry is selected by the first word typed, if a space follows it. The same answers as trying every space of the text (what it did before), with the text split
// once.
void HiddenEntriesAreSelectedByTheFirstWordOnly() {
  const std::vector<config::CommandEntry> entries = EntriesOf(R"({"commands": [
    {"id": "user.docs", "title": "Docs", "url": "https://docs.example.com/?q={query}", "aliases": ["doc", "Dokument"]},
    {"id": "user.home", "title": "Home", "url": "https://home.example.com/", "aliases": ["hm"]}]})");
  const config::MenusResolved menus = Resolve("[menu.user.docs]\nhidden = true\n[menu.user.home]\nhidden = true\n", {"user.docs", "user.home"});
  const std::vector<std::u16string> selectors = crescent::CommandEntrySelectors(entries[0], menus.OverrideOf("user.docs"));
  Check(selectors == std::vector<std::u16string>({u"doc", u"dokument"}), "the selectors are the folded aliases");
  const std::vector<std::u16string> texts = {u"doc ",           u"doc",          u" doc x",         u"DOC x y z",     u"doc　x",   u"doc  x",         u"docs x",        u"xx doc ",
                                             u"doc x doc y",    u"",             u" ",              u"　doc x",   u"do c",         u"Dokument  a b",  u"dokument",      u"doc\tx",
                                             u"hm ",            u"hm x",         u"hm　",       u"a hm ",         u"doc hm ",      u"  hm  ",         u"DOKUMENT x",    u"d oc "};
  for (const std::u16string& typed : texts) {
    // What it did before: every space of the text, the text before it folded and compared with each selector.
    std::string want;
    for (const config::CommandEntry& entry : entries) {
      std::u16string lead;
      base::TrimWhitespace(typed, base::TRIM_LEADING, &lead);
      const std::vector<std::u16string> words = crescent::CommandEntrySelectors(entry, menus.OverrideOf(entry.id));
      for (size_t i = 1; i < lead.size(); ++i) {
        if (!crescent::IsKeywordSpace(lead[i])) continue;
        if (std::find(words.begin(), words.end(), crescent::CommandBarFold(std::u16string_view(lead).substr(0, i))) == words.end()) continue;
        want += (want.empty() ? "" : ",") + entry.id;
        break;
      }
    }
    // Typed text that no trim leaves empty is what MatchCommandEntries looks at ("" and spaces find nothing at all).
    std::string got;
    for (const crescent::CommandEntryMatch& match : crescent::MatchCommandEntries(entries, typed, GURL(), false, &menus)) got += (got.empty() ? "" : ",") + match.id;
    std::u16string trimmed;
    base::TrimWhitespace(typed, base::TRIM_ALL, &trimmed);
    if (trimmed.empty()) want.clear();
    Check(got == want, "hidden entries selected by \"" + base::UTF16ToUTF8(typed) + "\": " + got + " (was " + want + ")");
  }
  // The text after the word is what a template is searched with, trimmed.
  const std::vector<crescent::CommandEntryMatch> searched = crescent::MatchCommandEntries(entries, u"  Doc   what is a monad  ", GURL(), false, &menus);
  Check(searched.size() == 1 && searched[0].text == u"what is a monad" && searched[0].runnable, "the text after the word is trimmed: " + (searched.empty() ? std::string("nothing") : base::UTF16ToUTF8(searched[0].text)));
  // A long text is split once, however many entries are hidden and however many spaces it has.
  std::string many = "{\"commands\": [";
  std::string hidden;
  std::vector<std::string> ids;
  for (int n = 0; n < 150; ++n) {
    many += std::string(n ? "," : "") + "{\"id\": \"user.e" + std::to_string(n) + "\", \"title\": \"E" + std::to_string(n) + "\", \"url\": \"https://e.example.com/?q={query}\", \"aliases\": [\"e" + std::to_string(n) + "\"]}";
    hidden += "[menu.user.e" + std::to_string(n) + "]\nhidden = true\n";
    ids.push_back("user.e" + std::to_string(n));
  }
  const std::vector<config::CommandEntry> crowd = EntriesOf(many + "]}");
  const config::MenusResolved crowd_menus = Resolve(hidden, ids);
  std::string long_text = "e7 ";
  for (int n = 0; n < 40000; ++n) long_text += "ab ";
  const auto started = std::chrono::steady_clock::now();
  const std::vector<crescent::CommandEntryMatch> found = crescent::MatchCommandEntries(crowd, W(long_text), GURL(), false, &crowd_menus);
  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
  Check(crowd.size() == 150 && crowd_menus.warnings.empty() && found.size() == 1 && found[0].id == "user.e7", "150 hidden entries and a very long text: the one whose word it starts with");
  Check(seconds < 2.0, "…found in a moment (" + std::to_string(seconds) + " s)");
}
// END PURE

// ---- The service ----

template <typename Condition>
bool WaitUntil(Condition condition, base::TimeDelta timeout = base::Seconds(20)) {
  const base::TimeTicks deadline = base::TimeTicks::Now() + timeout;
  while (!condition()) {
    if (base::TimeTicks::Now() > deadline) return false;
    base::RunLoop loop;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), base::Milliseconds(20));
    loop.Run();
  }
  return true;
}
void Settle(base::TimeDelta how_long) {
  base::RunLoop loop;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), how_long);
  loop.Run();
}

std::string Read(const base::FilePath& path) {
  std::string text;
  base::ReadFileToString(path, &text);
  return text;
}
bool Write(const base::FilePath& path, const std::string& text) {
  base::CreateDirectory(path.DirName());
  return base::WriteFile(path, text);
}

base::FilePath& ShippedDefault() {  // --shipped-defaults=<path to defaults/menus.toml>
  static base::NoDestructor<base::FilePath> path;
  return *path;
}

struct World {
  World() { Check(dir.CreateUniqueTempDir(), "temp dir"); }
  base::FilePath Config() const { return dir.GetPath().AppendASCII("home/.config/crescent"); }
  base::FilePath Defaults() const { return dir.GetPath().AppendASCII("app/defaults"); }
  base::FilePath UserData() const { return dir.GetPath().AppendASCII("user-data"); }
  base::FilePath Menus() const { return Config().AppendASCII("menus.toml"); }
  base::FilePath LocalMenus() const { return Config().AppendASCII("local/menus.toml"); }
  base::FilePath Commands() const { return Config().AppendASCII("commands.jsonc"); }
  base::FilePath Status() const { return UserData().AppendASCII("config-status.json"); }
  ConfigServiceOptions Options() const {
    ConfigServiceOptions options;
    options.config_folder = Config();
    options.defaults_folder = Defaults();
    options.status_file = Status();
    options.debounce = base::Milliseconds(40);
    return options;
  }
  base::ScopedTempDir dir;
};

// A service attached to the entries and to the menus, loaded.
struct Attached {
  explicit Attached(ConfigServiceOptions options) : service(std::move(options)) {
    CommandFileEntries::Get().ResetForTesting();
    MenuFileEntries::Get().ResetForTesting();
    CommandFileEntries::Get().Attach(&service);
    MenuFileEntries::Get().Attach(&service);
    service.Start();
    Check(WaitUntil([&] { return service.loaded(); }), "the first load arrives");
  }
  ~Attached() {
    MenuFileEntries::Get().Detach(&service);
    CommandFileEntries::Get().Detach(&service);
    MenuFileEntries::Get().ResetForTesting();
    CommandFileEntries::Get().ResetForTesting();
  }
  const config::FileStatus* Status() const { return service.status("menus.toml"); }
  // The service has read what is on disk now, and this thread has been told: EnsureFolderExists reads every changed file and answers after what it found is
  // delivered. For a check that an edit changed nothing, which must not pass only because the edit had not been read yet.
  void ReadNow() {
    bool done = false;
    service.EnsureFolderExists(base::BindLambdaForTesting([&](bool) { done = true; }));
    Check(WaitUntil([&] { return done; }), "the service reads what is on disk");
  }
  ConfigService service;
};

const config::MenusResolved& Menus() { return MenuFileEntries::Get().resolved(); }

const char kCommands[] = R"({"commands": [
  {"id": "user.jira", "title": "Jira Board", "url": "https://jira.example.com/board", "aliases": ["board"]},
  {"id": "user.standup", "title": "Standup", "steps": ["user.jira", {"wait_ms": 100}]}]})";

// What the bar knows about the rows of a group: a command that is an entry of commands.jsonc is there when the entry is offered for the page (no page here).
struct EntryWorld {
  crescent::MenuRowFacts operator()(const config::MenuNode& node) const {
    crescent::MenuRowFacts known;
    known.own_name = W(node.command);
    for (const config::CommandEntry& entry : CommandFileEntries::Get().entries()) {
      if (entry.id != node.command) continue;
      known.own_name = W(entry.title);
      known.available = crescent::CommandEntryListRow(entry, GURL()).has_value();
    }
    return known;
  }
};

void TheServiceFollowsTheFile() {
  World w;
  Write(w.Commands(), kCommands);
  Write(w.Menus(), kMenus);
  Attached attached(w.Options());
  Check(attached.Status() && attached.Status()->state == config::FileState::kOk, "menus.toml is read");
  Check(WaitUntil([&] { return !Menus().nodes.empty(); }), "the menus arrive");
  // The service resolves the file once, on its own sequence, with the entries of commands.jsonc: user.later is no entry here, so that row is refused. The browser runs every
  // kind of entry, so the steps entry's row runs too.
  const config::MenusResolved expected = Resolve(kMenus, {"user.jira", "user.standup"}, {});
  Check(Menus() == expected, "the menus are what the core resolves from the file and the entries");
  Check(NodeIds(Menus()) == "work work.ci work.ci.rerun work.jira work.standup play secret tab.archive site.toggle_blocking", "the nodes, depth first, in their order, then the overrides: " + NodeIds(Menus()));
  const config::MenuNode* standup = Menus().Find("work.standup");
  Check(standup != nullptr && standup->runs, "a steps entry is kept and the browser runs it");
  EntryWorld entry_world;
  Check(RowIds(crescent::MenuGroupRows(Menus(), "work", u"", entry_world)) == "work.ci work.jira work.standup", "the bar lists the row of a url entry and the steps entry's, not the row that is no entry: " + RowIds(crescent::MenuGroupRows(Menus(), "work", u"", entry_world)));
  Check(MenuFileEntries::Get().OverrideOf("tab.archive") != nullptr && MenuFileEntries::Get().OverrideOf("tab.archive")->title == "Done", "OverrideOf answers from the same menus");
  // One warning: user.later is no command or entry.
  Check(Has(Menus().warnings, "menu.work.later: command \"user.later\" is not a command or an entry of commands.jsonc"), "the row that names nothing is refused: " + (Menus().warnings.empty() ? std::string() : Menus().warnings[0]));
  Check(attached.Status()->warnings == Menus().warnings, "the service's status has the same warnings");
}

void AnEditChangesTheMenusAndOnlyARealEditNotifies() {
  World w;
  const std::string first = "[menu.tab.archive]\ntitle = \"Done\"\n";
  Write(w.Menus(), first);
  Attached attached(w.Options());
  Check(WaitUntil([&] { return Menus().nodes.size() == 1; }), "one node");
  int notified = 0;
  base::CallbackListSubscription subscription = MenuFileEntries::Get().Subscribe(base::BindRepeating([](int* count) { ++*count; }, &notified));

  Write(w.Menus(), first + "# a comment, which changes nothing\n");
  attached.ReadNow();
  Check(notified == 0 && Menus().nodes.size() == 1, "an edit that changes nothing tells nobody");

  Write(w.Menus(), first + "[menu.site.toggle_blocking]\nhidden = true\n");
  Check(WaitUntil([&] { return Menus().nodes.size() == 2; }), "a new node arrives");
  Check(notified == 1 && NodeIds(Menus()) == "tab.archive site.toggle_blocking", "…and tells subscribers once");

  Write(w.Menus(), "[menu.tab.archive]\ntitle = \"Finished\"\n");
  Check(WaitUntil([&] { return Menus().OverrideOf("tab.archive") && Menus().OverrideOf("tab.archive")->title == "Finished"; }), "a changed title arrives");
  Check(Menus().nodes.size() == 1 && notified == 2, "…and a node that left is gone");

  base::DeleteFile(w.Menus());
  Check(WaitUntil([&] { return Menus().nodes.empty(); }), "a deleted file leaves no menus");
  Check(attached.Status() && attached.Status()->state == config::FileState::kMissing, "…and the service calls the file missing");
  Check(notified == 3, "…and that was told once");
  Write(w.Menus(), first);
  Check(WaitUntil([&] { return Menus().nodes.size() == 1; }), "a file that comes back is read again");
}

void ABrokenFileKeepsTheLastGoodMenus() {
  World w;
  Write(w.Menus(), "[menu.work]\ntitle = \"Work\"\n[menu.play]\ntitle = \"Play\"\n");
  Attached attached(w.Options());
  Check(WaitUntil([&] { return Menus().nodes.size() == 2; }), "two groups");
  // A half-saved edit: the bracket on line 3 is not closed.
  Write(w.Menus(), "[menu.work]\ntitle = \"Work\"\n[menu.play\ntitle = \"Play\"\n");
  Check(WaitUntil([&] { return attached.Status() && attached.Status()->state == config::FileState::kError; }), "the service sees the file as broken");
  Check(attached.Status()->error.line == 3, "…at its line: " + std::to_string(attached.Status()->error.line));
  Settle(base::Milliseconds(200));
  Check(NodeIds(Menus()) == "work play", "the last good menus stay");
  const config::StatusLine line = attached.service.status_line();
  Check(line.kind == config::StatusLine::Kind::kProblem && line.text.find("menus.toml, line 3:") == 0, "the status line names the file and the line: " + line.text);
  Write(w.Menus(), "[menu.work]\ntitle = \"Work\"\n");
  Check(WaitUntil([&] { return attached.Status() && attached.Status()->state == config::FileState::kOk && Menus().nodes.size() == 1; }), "the fix applies");
}

void ACommandsChangeMovesTheRows() {
  World w;
  Write(w.Menus(), "[menu.work]\ntitle = \"Work\"\n[menu.work.board]\ncommand = \"user.jira\"\n");
  Attached attached(w.Options());
  Check(WaitUntil([&] { return attached.Status() && attached.Status()->state == config::FileState::kOk; }), "menus.toml is read");
  Check(NodeIds(Menus()) == "work" && Has(Menus().warnings, "menu.work.board: command \"user.jira\" is not a command or an entry of commands.jsonc"), "no entry yet: the row is refused with its reason");
  Check(attached.Status()->warnings == Menus().warnings, "…and the service says so");

  // commands.jsonc gets the entry; menus.toml is not touched.
  Write(w.Commands(), kCommands);
  Check(WaitUntil([&] { return Menus().nodes.size() == 2; }), "an entry that arrives brings its row");
  Check(NodeIds(Menus()) == "work work.board" && Menus().Find("work.board") && Menus().Find("work.board")->runs && Menus().warnings.empty(), "…with no warning left");
  Check(WaitUntil([&] { return attached.Status()->warnings.empty(); }), "the service's status has none either");

  // The same entry as a steps entry: kept and run like any other, so its row runs and nothing is said against it.
  Write(w.Commands(), R"({"commands": [
    {"id": "user.base", "title": "Base", "url": "https://base.example/"},
    {"id": "user.jira", "title": "Jira Board", "steps": ["user.base", {"wait_ms": 100}]}]})");
  Check(WaitUntil([&] {
          const config::CommandEntry* entry = CommandFileEntries::Get().Find("user.jira");
          return entry && entry->kind == config::CommandKind::kSteps;
        }),
        "the entry is a steps entry now");
  Check(Menus().Find("work.board") && Menus().Find("work.board")->runs && Menus().warnings.empty(), "…and its row still runs, with no warning");
  EntryWorld entry_world;
  Check(RowIds(crescent::MenuGroupRows(Menus(), "work", u"", entry_world)) == "work.board", "…and the bar lists it");

  base::DeleteFile(w.Commands());
  Check(WaitUntil([&] { return Menus().nodes.size() == 1; }), "an entry that goes takes its row with it");
}

void TheStatusHasTheWarnings() {
  World w;
  Write(w.Menus(), "[menu.work]\naliases = [\"w\"]\n[menu.tab.done]\ntitle = \"Done\"\n[menu.ok]\ntitle = \"Fine\"\n[menu.ok.x]\ncommand = \"tab.archive\"\ncolour = \"red\"\n");
  Attached attached(w.Options());
  Check(WaitUntil([&] { return attached.Status() && !attached.Status()->warnings.empty(); }), "the service has warnings");
  const std::vector<std::string>& warnings = attached.Status()->warnings;
  Check(NodeIds(Menus()) == "ok" && Menus().warnings == warnings, "only the good table applies, and the warnings are the menus'");
  Check(attached.Status()->state == config::FileState::kOk, "the file itself is fine");
  Check(Has(warnings, "menu.work: needs a title") && Has(warnings, "menu.tab.done: tab.done is not a command; a group of your own cannot be called tab"), "each warning reads as designed");
  const config::StatusLine line = attached.service.status_line();
  Check(line.kind == config::StatusLine::Kind::kWarning && line.text.find("menus.toml: menu.") == 0, "the status line (Settings > Advanced) shows the first with the file's name: " + line.text);
  Check(WaitUntil([&] { return Read(w.Status()).find("menu.work: needs a title") != std::string::npos; }), "config-status.json has them");
  Check(Read(w.Status()).find("\"name\": \"menus.toml\"") != std::string::npos, "…under menus.toml");
}

void EntriesTakeTheOverrideInTheBar() {
  World w;
  Write(w.Commands(), R"({"commands": [
    {"id": "user.jira", "title": "Jira Board", "url": "https://jira.example.com/board", "aliases": ["board"]},
    {"id": "user.search", "title": "Search GitHub", "url": "https://github.com/search?q={query}", "aliases": ["gh"]},
    {"id": "user.docs", "title": "Docs Home", "url": "https://docs.example.com/"}]})");
  Write(w.Menus(), "[menu.user.jira]\ntitle = \"Boards\"\naliases = [\"bd\"]\n[menu.user.search]\naliases = [\"hub\"]\n[menu.user.docs]\nhidden = true\n");
  Attached attached(w.Options());
  Check(WaitUntil([&] { return Menus().nodes.size() == 3; }), "three overrides of entries");
  Check(Menus().warnings.empty(), "…and no warning");
  const std::vector<config::CommandEntry>& entries = CommandFileEntries::Get().entries();
  const config::MenusResolved* menus = &Menus();
  auto ids = [&](const std::string& typed, bool list_all = false) {
    std::string out;
    for (const crescent::CommandEntryMatch& match : crescent::MatchCommandEntries(entries, W(typed), GURL(), list_all, menus)) out += (out.empty() ? "" : ",") + match.id;
    return out;
  };
  Check(ids("boards") == "user.jira" && ids("Boards") == "user.jira", "the new title finds the entry");
  Check(ids("jira board") == "user.jira" && ids("jira") == "user.jira", "typing its own title still finds it");
  Check(ids("bd") == "user.jira" && ids("board") == "user.jira", "a new alias finds it, and so does its own");
  Check(ids("hub crescent") == "user.search" && ids("gh crescent") == "user.search", "a new alias of a template leads with the text after it, as its own does");
  Check(ids("docs").empty() && ids("docs home").empty(), "a hidden entry is not offered by title");
  Check(ids("", true) == "user.jira,user.search", "…nor listed in @actions");
  Check(crescent::MatchCommandEntries(entries, u"bd", GURL(), false, menus)[0].title == u"Boards", "the row shows the new title");
  Check(crescent::MatchCommandEntries(entries, u"bd", GURL(), false, nullptr).empty(), "without the menus nothing changes: the new alias finds nothing");
  Check(crescent::CommandEntriesHaveAlias(entries, u"bd", menus) && crescent::CommandEntriesHaveAlias(entries, u"hub", menus) && !crescent::CommandEntriesHaveAlias(entries, u"bd", nullptr),
        "a new alias is known to the bar's keyword check (it wins over a search engine's keyword)");
  Check(crescent::MenuHides(MenuFileEntries::Get().OverrideOf("user.docs")) && !crescent::MenuHides(MenuFileEntries::Get().OverrideOf("user.jira")), "the override that hides is known by id");
  crescent::CommandBarEntryContext context;
  context.actions_scope = true;
  Check(crescent::CommandBarEntryRows(entries, context, u"", GURL(), menus).size() == 2, "the bar's own rows follow: two entries, one hidden");
}

// local/menus.toml alone changes: the bar has the new menus, and a mistake in it is not said as one of menus.toml.
void ThisComputersMenusReachTheBar() {
  World w;
  Write(w.Menus(), "[menu.work]\ntitle = \"Work\"\n[menu.work.done]\ncommand = \"tab.archive\"\n[menu.tab.duplicate]\nhidden = true\n");
  Attached attached(w.Options());
  Check(WaitUntil([&] { return Menus().nodes.size() == 3; }), "the shared menus");
  Check(crescent::MenuHides(MenuFileEntries::Get().OverrideOf("tab.duplicate")), "the shared file hides a command");
  int notified = 0;
  base::CallbackListSubscription subscription = MenuFileEntries::Get().Subscribe(base::BindRepeating([](int* count) { ++*count; }, &notified));

  Write(w.LocalMenus(), "[menu.work]\ntitle = \"Office\"\n[menu.work.new]\ncommand = \"tab.new\"\n[menu.tab.duplicate]\nhidden = false\n");
  Check(WaitUntil([&] { return Menus().Find("work.new") != nullptr; }), "a row of this computer arrives");
  Check(notified == 1, "…and subscribers are told once: " + std::to_string(notified));
  Check(Menus().Find("work") && Menus().Find("work")->title == "Office", "the group has the title this computer gives it");
  Check(!crescent::MenuHides(MenuFileEntries::Get().OverrideOf("tab.duplicate")), "and the command is shown here");
  const auto world = [](const config::MenuNode& node) {
    crescent::MenuRowFacts known;
    known.own_name = W(node.command);
    known.available = true;
    return known;
  };
  const std::string rows = RowIds(crescent::MenuGroupRows(Menus(), "work", u"", world));
  Check(rows == "work.done work.new", "the bar lists the shared row, then this computer's: " + rows);

  Write(w.LocalMenus(), "[menu.work.new]\ncommand = \"tab.nothing\"\n");
  Check(WaitUntil([&] { return Menus().Find("work.new") == nullptr; }), "a row that names nothing goes");
  Check(attached.Status() && attached.Status()->warnings.empty(), "menus.toml has no warning for it");
  const config::FileStatus* local = attached.service.status("local/menus.toml");
  Check(local && Has(local->warnings, "menu.work.new: command \"tab.nothing\" is not a command or an entry of commands.jsonc"), "local/menus.toml has");

  base::DeleteFile(w.LocalMenus());
  Check(WaitUntil([&] { return Menus().Find("work") && Menus().Find("work")->title == "Work" && Menus().nodes.size() == 3; }), "a deleted file leaves the shared menus");
}

void NoFolderMeansNoMenus() {
  World w;
  Write(w.Menus(), "[menu.work]\ntitle = \"Work\"\n");
  Write(w.LocalMenus(), "[menu.home]\ntitle = \"Home\"\n");
  ConfigServiceOptions options = w.Options();
  options.config_folder = base::FilePath();  // safe mode: the folder is not read
  options.revealed_folder = w.Config();
  options.safe_mode = config::SafeModeStatus{true, config::SafeModeReason::kSwitch, {}};
  Attached attached(std::move(options));
  Settle(base::Milliseconds(200));
  Check(attached.service.safe_mode_on(), "safe mode");
  Check(attached.service.menus_resolved() != nullptr && attached.service.menus_resolved()->nodes.empty(), "the service has no menu");
  Check(Menus().nodes.empty() && Menus().warnings.empty(), "…so the bar has none, though the unread folder holds two files of them");
  Check(Read(w.Menus()) == "[menu.work]\ntitle = \"Work\"\n", "…and the file is as it was");
}

void ShippedDefaultSetsNothing() {
  if (ShippedDefault().empty()) {
    Check(false, "no --shipped-defaults=<path> given");
    return;
  }
  World w;
  const std::string shipped = Read(ShippedDefault());
  Check(!shipped.empty(), "the shipped default can be read");
  Write(w.Defaults().AppendASCII("menus.toml"), shipped);
  Attached attached(w.Options());
  const config::FileStatus* status = attached.Status();
  Check(status && status->state == config::FileState::kMissing && status->defaults_error.empty() && status->warnings.empty(), "the shipped default is read and has no warning");
  Check(Menus().nodes.empty() && Menus().warnings.empty(), "…and sets no menu");
  Check(attached.service.status_line().kind == config::StatusLine::Kind::kNoFiles, "the status line says there are no config files yet");

  // The lines of its comments, uncommented, are good menus. Two of them name entries of commands.jsonc.
  Write(w.Commands(), kCommands);
  std::string examples;
  size_t pos = 0;
  while (pos < shipped.size()) {
    size_t end = shipped.find('\n', pos);
    if (end == std::string::npos) end = shipped.size();
    const std::string line = shipped.substr(pos, end - pos);
    pos = end + 1;
    if (line.starts_with("# [menu.") || line.starts_with("# title = ") || line.starts_with("# hidden = ") || line.starts_with("# aliases = ") || line.starts_with("# command = ") ||
        line.starts_with("# order = "))
      examples += line.substr(2) + "\n";
  }
  Write(w.Menus(), examples);
  Check(WaitUntil([&] { return Menus().nodes.size() == 6; }), "the examples in the shipped default's comments are six good nodes");
  // Groups and rows first, depth first, in the file's order; the overrides of commands after them (the order the core resolves them in).
  Check(NodeIds(Menus()) == "work work.ci work.ci.rerun work.standup tab.archive site.toggle_blocking", "…the ones it describes: " + NodeIds(Menus()));
  Check(attached.Status()->warnings.empty(), "…and nothing is said against them: the steps entry is run like the page entry");
  // The comment tells what the file says it does: the words in it are the words of the checks.
  for (const char* phrase : {"at most 500 tables", "up to 4 levels", "Up to 3 more words", "hidden", "title", "aliases", "order", "steps", "[menu.tab.archive]", "menu bar"})
    Check(shipped.find(phrase) != std::string::npos, std::string("the shipped default's comment mentions ") + phrase);
}

// The tests above name commands of the real Settings > Shortcuts catalog (not an action that page does not list), so what they check is what a person sees there.
void TheTestsNameCommandsOfTheRealCatalog() {
  auto in_catalog = [](std::string_view name) {
    return std::ranges::any_of(crescent::kSettingsShortcutCommands, [name](const crescent::SettingsShortcutCommand& item) { return item.name == name; });
  };
  for (const char* name : {"tab.archive", "url.copy_clean", "url.copy_quote", "tab.toggle_pin", "site.toggle_blocking"}) Check(in_catalog(name), std::string(name) + " is in the shortcut catalog");
  Check(!in_catalog("split.add_left"), "split.add_left is not (an action the Shortcuts page does not list is no test of it)");
  const auto copy = std::ranges::find_if(crescent::kSettingsShortcutCommands, [](const crescent::SettingsShortcutCommand& item) { return item.name == "url.copy_clean"; });
  Check(copy != std::end(crescent::kSettingsShortcutCommands) && copy->label == u"Copy Clean URL", "…and its label is the one the tests expect");
}

// What came from another computer (menu_bar.h): a row or an override of a command that can start a program here does nothing, whoever wrote commands.jsonc and whenever.
void WhatArrivedStartsNoProgram() {
  const auto commands = [](const std::string& docs) {
    return config::ResolveCommands(config::ParseJsonc("{\"commands\": [{\"id\": \"user.docs\", \"title\": \"Docs\", " + docs + "}, {\"id\": \"user.build\", \"title\": \"Build\", \"run\": [\"/usr/bin/true\"]}]}").value,
                                   crescent::CommandSiteNormalizer())
        .entries;
  };
  const std::vector<config::CommandEntry> page = commands("\"url\": \"https://docs.example.com/\""), program = commands("\"run\": [\"/usr/bin/true\"]");
  Check(page.size() == 2 && program.size() == 2, "the entries read");
  const config::MenusResolved menus = Resolve("[menu.docs]\ncommand = \"user.docs\"\n[menu.build]\ncommand = \"user.build\"\n[menu.plain]\ncommand = \"tab.duplicate\"\n[menu.home]\ncommand = \"page.go_home\"\n"
                                              "[menu.user.build]\ntitle = \"Documents\"\n[menu.user.docs]\nhidden = true\n[menu.tab.archive]\ntitle = \"Done\"\n[menu.tab.duplicate]\naliases = [\"dd\"]\n",
                                              {"user.docs", "user.build"}, {});
  Check(menus.nodes.size() == 8, "the menus read: " + NodeIds(menus));
  const std::set<std::string> all = {"docs", "build", "plain", "home", "user.build", "user.docs", "tab.archive", "tab.duplicate"};
  const auto held = [&](const std::set<std::string>& arrived, const std::vector<config::CommandEntry>& entries) {
    std::string ids;
    for (const config::MenuNode& node : menus.nodes) {
      if (crescent::MenuNodeHeldBack(node, arrived, entries)) ids += (ids.empty() ? "" : " ") + node.id;
    }
    return ids;
  };
  Check(held({}, program).empty(), "the person's own menus are never held back");
  Check(held(all, page) == "build home user.build", "of what arrived, what starts a program or may: " + held(all, page));
  Check(held(all, program) == "docs build home user.build user.docs", "and one whose command starts a program from now on: " + held(all, program));
  Check(held(all, {}) == "docs build home user.build user.docs", "one that names an entry that is not there says nothing of what it does");
  const config::MenusResolved in_use = crescent::MenusInUse(menus, all, page);
  Check(!in_use.OverrideOf("user.build") && in_use.OverrideOf("user.docs") && in_use.OverrideOf("tab.archive") && in_use.Find("build"), "another computer cannot give a program another name; its rows stay, and say why they do nothing");
  Check(!crescent::MenusInUse(menus, all, program).OverrideOf("user.docs"), "nor take it out of sight");
  Check(crescent::MenusInUse(menus, {}, program) == menus, "the person's own overrides stay");
  Check(crescent::ArrivedOverridesText(in_use, all) ==
            "From your other computers: user.docs is hidden from the command bar; tab.archive is called \u201cDone\u201d; tab.duplicate has other aliases. Change this in menus.toml.",
        "Settings says what another computer renamed or hid: " + crescent::ArrivedOverridesText(in_use, all));
  Check(crescent::ArrivedOverridesText(menus, {}).empty() && crescent::ArrivedOverridesText(menus, {"docs", "plain"}).empty(), "and nothing of the person's own, nor of rows");
}

#if !BUILDFLAG(IS_WIN)
// The same through the service: it knows by the notes of entry sync what arrived, and follows commands.jsonc.
void TheNotesSayWhatArrived() {
  World w;
  const std::string docs_page = "{\"commands\": [{\"id\": \"user.docs\", \"title\": \"Docs\", \"url\": \"https://docs.example.com/\"}]}";
  Write(w.Commands(), docs_page);
  Write(w.Menus(), "[menu.docs]\ncommand = \"user.docs\"\n[menu.mine]\ncommand = \"user.docs\"\ntitle = \"Mine\"\n[menu.user.docs]\ntitle = \"Papers\"\n");
  const crescent::sync::providers::OpenSslCrypto provider;
  crescent::sync::EntryNotes notes;
  notes.id = std::string(32, 'a');
  notes.count = 7;
  notes.arrived["cfg.menu.docs"] = crescent::sync::EntryVersion(crescent::sync::Crypto(provider.table()), "{\"command\":\"user.docs\"}");
  notes.arrived["cfg.menu.user.docs"] = crescent::sync::EntryVersion(crescent::sync::Crypto(provider.table()), "{\"title\":\"Papers\"}");
  ConfigServiceOptions options = w.Options();
  options.entry_notes_file = w.UserData().AppendASCII("notes.json");
  options.entry_notes_id = notes.id;
  options.entry_notes_count = notes.count;
  Write(options.entry_notes_file, crescent::sync::WriteEntryNotes(notes));
  {
    Attached attached(options);
    MenuFileEntries& menus = MenuFileEntries::Get();
    Check(attached.service.arrived_menu_nodes() == std::set<std::string>{"docs", "user.docs"}, "two came from another computer");
    Check(menus.MayRun("docs") && menus.MayRun("mine") && menus.OverrideOf("user.docs") && !menus.ArrivedOverrides().empty(), "a page is no program");
    int notified = 0;
    base::CallbackListSubscription subscription = menus.Subscribe(base::BindRepeating([](int* count) { ++*count; }, &notified));
    Write(w.Commands(), "{\"commands\": [{\"id\": \"user.docs\", \"title\": \"Docs\", \"run\": [\"/usr/bin/true\"]}]}");
    Check(WaitUntil([&] { return !menus.MayRun("docs"); }), "its command starts a program now: the row that arrived does nothing");
    Check(menus.MayRun("mine") && !menus.OverrideOf("user.docs") && menus.ArrivedOverrides().empty() && notified > 0, "the person's own row runs it, by its own name, and whoever lists them hears of it");
    // Edited here, it is the person's own.
    Write(w.Menus(), "[menu.docs]\ncommand = \"user.docs\"\ntitle = \"Edited\"\n[menu.mine]\ncommand = \"user.docs\"\ntitle = \"Mine\"\n");
    Check(WaitUntil([&] { return menus.MayRun("docs"); }), "a row that was edited here runs");
  }
  // Notes that are not the last ones, that are damaged, or that are gone: every row counts as one that arrived.
  Write(options.entry_notes_file, crescent::sync::WriteEntryNotes(notes));
  const auto all = [&](const std::string& why, const ConfigServiceOptions& with) {
    Attached attached(with);
    Check(attached.service.arrived_menu_nodes() == std::set<std::string>{"docs", "mine"} && !MenuFileEntries::Get().MayRun("mine"), why);
  };
  ConfigServiceOptions later = options;
  later.entry_notes_count = 8;
  all("older notes than there were", later);
  Write(options.entry_notes_file, "{");
  all("damaged notes", options);
  Check(base::DeleteFile(options.entry_notes_file), "the notes go");
  all("notes that are gone", options);
  ConfigServiceOptions never = options;
  never.entry_notes_id.clear();
  Attached attached(never);
  Check(attached.service.arrived_menu_nodes().empty() && MenuFileEntries::Get().MayRun("mine"), "where nothing was ever synced, nothing arrived");
}
#endif

void StartBrowserServiceAttachesTheMenus() {
  World w;
  base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  Check(ConfigService::Get() == nullptr, "no browser service yet");
  command_line->AppendSwitchPath(crescent::kConfigDirSwitch, w.Config());
  Write(w.Menus(), "[menu.tab.archive]\ntitle = \"Done\"\n");
  crescent::FileSettings::Get().ResetForTesting();
  crescent::LinkFileRoutes::Get().ResetForTesting();
  CommandFileEntries::Get().ResetForTesting();
  MenuFileEntries::Get().ResetForTesting();
  ConfigService::StartBrowserService(w.UserData());
  Check(ConfigService::Get() != nullptr && ConfigService::Get()->config_folder() == w.Config(), "the browser's service runs on the switch's folder");
  Check(WaitUntil([&] { return ConfigService::Get()->loaded(); }), "the first load arrives");
  Check(Menus().nodes.size() == 1 && MenuFileEntries::Get().OverrideOf("tab.archive") != nullptr, "the menus are the file's");
  Write(w.Menus(), "[menu.tab.archive]\ntitle = \"Done\"\n[menu.work]\ntitle = \"Work\"\n");
  Check(WaitUntil([&] { return Menus().nodes.size() == 2; }), "and a live edit of the file applies");
  ConfigService::StopBrowserService();
  Settle(base::Milliseconds(100));
  Check(ConfigService::Get() == nullptr, "stopped");
  command_line->RemoveSwitch(crescent::kConfigDirSwitch);
  crescent::FileSettings::Get().ResetForTesting();
  crescent::LinkFileRoutes::Get().ResetForTesting();
  CommandFileEntries::Get().ResetForTesting();
  MenuFileEntries::Get().ResetForTesting();
}

}  // namespace

int main(int argc, char** argv) {
  std::thread([] {
    std::this_thread::sleep_for(std::chrono::seconds(300));
    fprintf(stderr, "FAIL the smoke did not finish in 300 seconds (a hang)\n");
    fflush(stderr);
    _exit(3);
  }).detach();
  base::AtExitManager exit_manager;
  CHECK(base::i18n::InitializeICU());  // case folding, and GURL's IDNA tables
  base::CommandLine::Init(argc, argv);
  // Never the person's own Omarchy folder (config_service.h).
  base::CommandLine::ForCurrentProcess()->AppendSwitchASCII(crescent::kOmarchyStateDirSwitch, "/nonexistent/omarchy");
  TestTimeouts::Initialize();
  ShippedDefault() = base::CommandLine::ForCurrentProcess()->GetSwitchValuePath("shipped-defaults");
  base::test::TaskEnvironment task_environment;
  OverridesRenameHideAndFind();
  GroupsListTheirRowsInOrder();
  GroupAliasesAndThePath();
  HiddenWinsOverTheRowsThatNameTheCommand();
  GroupsComeFirstAndTypingKeepsTheOrder();
  OldNamesStillFindTheCommand();
  ShortcutRowsSayWhatTheyAre();
  ACatalogCommandIsOfferedWhereTheOrdinaryListsOfferIt();
  AHiddenEntryKeepsItsWordAndItsKey();
  AKeyReachesTheEntryItWasBoundTo();
  ABoundEntryLeadsTheWholeList();
  HiddenEntriesAreSelectedByTheFirstWordOnly();
  TheTestsNameCommandsOfTheRealCatalog();
  TheServiceFollowsTheFile();
  AnEditChangesTheMenusAndOnlyARealEditNotifies();
  ABrokenFileKeepsTheLastGoodMenus();
  ACommandsChangeMovesTheRows();
  TheStatusHasTheWarnings();
  EntriesTakeTheOverrideInTheBar();
  ThisComputersMenusReachTheBar();
  NoFolderMeansNoMenus();
  ShippedDefaultSetsNothing();
  WhatArrivedStartsNoProgram();
#if !BUILDFLAG(IS_WIN)
  TheNotesSayWhatArrived();
#endif
  StartBrowserServiceAttachesTheMenus();
  printf("menus file: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
