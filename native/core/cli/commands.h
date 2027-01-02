// Copyright 2026 Crescent Authors. MIT License.
// The commands of the tool, one function each. Not API: cli.cc puts them in the table, and the tests call them through Run.
#pragma once

#include <optional>

#include "native/core/cli/cli.h"
#include "native/core/control/protocol.h"

namespace crescent::cli {

// `crescent commands [--json]`.
int RunCommands(const Invocation& invocation, Context& context);

// `crescent config check [--json] [--dir <folder>]` (config_check.cc).
int RunConfigCheck(const Invocation& invocation, Context& context);

// The config folder as `config check` finds it, opened once. A link at its end is followed (a dotfile manager's, and the person's own choice of folder), once:
// everything that is asked of the folder after this is asked of the descriptor that was opened here, so a folder put in its place afterwards is never the one read
// or written. What is below it (mods/ and each mod) is never reached through a link. An empty (not ok) folder with `why`
// and exit 3 when it cannot be opened.
// *folder is where it is, also when it cannot be opened, and empty when none could be chosen.
fs::Folder OpenConfigFolder(const Invocation& invocation, const Environment& env, std::string* folder, std::string* why);

// `crescent config history [--days <n>]`, `config diff <n>` and `config restore <file> --before <n>`, each with [--json] [--user-data-dir <path>] (history.cc).
int RunConfigHistory(const Invocation& invocation, Context& context);
int RunConfigDiff(const Invocation& invocation, Context& context);
int RunConfigRestore(const Invocation& invocation, Context& context);

// `crescent mods validate <folder> [--json]`, `mods list [--json] [--dir <folder>]` and `mods new <id> [--kind <kind>] [--json] [--dir <folder>]` (mods.cc).
int RunModsValidate(const Invocation& invocation, Context& context);
int RunModsList(const Invocation& invocation, Context& context);
int RunModsNew(const Invocation& invocation, Context& context);
// `crescent mods remove <id> --yes [--json] [--dir <folder>]` (mods.cc): moves the folder to config-backups/. Without --yes it moves nothing and says what would go.
int RunModsRemove(const Invocation& invocation, Context& context);

// `crescent mods add <folder | https address>` and `mods update <id>` (verbs_browser.cc): the running browser puts the mod where a person reviews it.
int RunModsAdd(const Invocation& invocation, Context& context);
int RunModsUpdate(const Invocation& invocation, Context& context);
// Which mods are on in the Profile, from the running browser, for `mods list`: nothing when no browser answers (that is not an error of the list).
std::optional<control::Json> AskModStates(const Invocation& invocation, Context& context);

// `crescent theme render [--check] [<template>] [--json] [--user-data-dir <path>] [--profile <name>]` (verbs_browser.cc): the running browser renders the theme templates.
int RunThemeRender(const Invocation& invocation, Context& context);
// `crescent theme look <id> [--out <folder>] [--json] [--user-data-dir <path>] [--profile <name>]` (verbs_browser.cc): the running browser draws a theme that need not be
// in use, and this writes the pictures.
int RunThemeLook(const Invocation& invocation, Context& context);

// `crescent skills install|status|remove` (skills.cc).
int RunSkillsInstall(const Invocation& invocation, Context& context);
int RunSkillsStatus(const Invocation& invocation, Context& context);
int RunSkillsRemove(const Invocation& invocation, Context& context);

// `crescent commands run <id> [--window <number>] [--json] [--user-data-dir <path>] [--profile <name>]` (verbs_browser.cc).
int RunCommandsRun(const Invocation& invocation, Context& context);
// `crescent commands list`, `config reload`, `mode list`, `mode set <id>` and `mode off` (verbs_browser.cc).
int RunCommandsList(const Invocation& invocation, Context& context);
int RunConfigReload(const Invocation& invocation, Context& context);
int RunModeList(const Invocation& invocation, Context& context);
int RunModeSet(const Invocation& invocation, Context& context);
int RunModeOff(const Invocation& invocation, Context& context);

// `crescent status [--json] [--user-data-dir <path>] [--profile <name>]` and `crescent instances [--json]` (verbs_browser.cc).
int RunStatus(const Invocation& invocation, Context& context);
int RunInstances(const Invocation& invocation, Context& context);

// `crescent tabs list`, `spaces list`, `pins list`, `folders list` and `log` (verbs_browser.cc).
int RunTabsList(const Invocation& invocation, Context& context);
int RunSpacesList(const Invocation& invocation, Context& context);
int RunPinsList(const Invocation& invocation, Context& context);
int RunFoldersList(const Invocation& invocation, Context& context);
int RunLog(const Invocation& invocation, Context& context);

// `crescent tabs open`, `close`, `archive` and `mute`, `spaces new` and `switch` (verbs_browser.cc).
int RunTabsOpen(const Invocation& invocation, Context& context);
int RunTabsClose(const Invocation& invocation, Context& context);
int RunTabsArchive(const Invocation& invocation, Context& context);
int RunTabsMute(const Invocation& invocation, Context& context);
int RunSpacesNew(const Invocation& invocation, Context& context);
int RunSpacesSwitch(const Invocation& invocation, Context& context);

// `crescent tabs move`, `pins add` and `move`, `pin`, `folders new` and `move` (verbs_browser.cc).
int RunTabsMove(const Invocation& invocation, Context& context);
int RunPinsAdd(const Invocation& invocation, Context& context);
int RunPinsMove(const Invocation& invocation, Context& context);
int RunPin(const Invocation& invocation, Context& context);
int RunFoldersNew(const Invocation& invocation, Context& context);
int RunFoldersMove(const Invocation& invocation, Context& context);

// The page session verbs: `crescent open <url>`, `back`, `forward`, `reload`, `close`, `tab`, `tab new`, `tab close` and `tab adopt` (verbs_browser.cc).
int RunOpen(const Invocation& invocation, Context& context);
int RunBack(const Invocation& invocation, Context& context);
int RunForward(const Invocation& invocation, Context& context);
int RunReload(const Invocation& invocation, Context& context);
int RunClose(const Invocation& invocation, Context& context);
int RunTab(const Invocation& invocation, Context& context);
int RunTabNew(const Invocation& invocation, Context& context);
int RunTabClose(const Invocation& invocation, Context& context);
int RunTabAdopt(const Invocation& invocation, Context& context);

// The verbs that read a page: `crescent snapshot`, `get …`, `is …` and `wait` (verbs_browser.cc).
int RunSnapshot(const Invocation& invocation, Context& context);
int RunGetText(const Invocation& invocation, Context& context);
int RunGetHtml(const Invocation& invocation, Context& context);
int RunGetValue(const Invocation& invocation, Context& context);
int RunGetAttr(const Invocation& invocation, Context& context);
int RunGetTitle(const Invocation& invocation, Context& context);
int RunGetUrl(const Invocation& invocation, Context& context);
int RunGetCount(const Invocation& invocation, Context& context);
int RunGetBox(const Invocation& invocation, Context& context);
int RunIsVisible(const Invocation& invocation, Context& context);
int RunIsEnabled(const Invocation& invocation, Context& context);
int RunIsChecked(const Invocation& invocation, Context& context);
int RunWait(const Invocation& invocation, Context& context);

// Acting on a page.
int RunClick(const Invocation& invocation, Context& context);
int RunDblclick(const Invocation& invocation, Context& context);
int RunFill(const Invocation& invocation, Context& context);
int RunType(const Invocation& invocation, Context& context);
int RunPress(const Invocation& invocation, Context& context);
int RunHover(const Invocation& invocation, Context& context);
int RunFocus(const Invocation& invocation, Context& context);
int RunSelect(const Invocation& invocation, Context& context);
int RunCheck(const Invocation& invocation, Context& context);
int RunUncheck(const Invocation& invocation, Context& context);
int RunScroll(const Invocation& invocation, Context& context);
int RunScrollIntoView(const Invocation& invocation, Context& context);
int RunFindRole(const Invocation& invocation, Context& context);
int RunFindText(const Invocation& invocation, Context& context);
int RunFindLabel(const Invocation& invocation, Context& context);
int RunFindPlaceholder(const Invocation& invocation, Context& context);
int RunFindTestid(const Invocation& invocation, Context& context);
int RunEval(const Invocation& invocation, Context& context);
int RunScreenshot(const Invocation& invocation, Context& context);
// `record …`: films pages and gives the video.
int RunRecordStart(const Invocation& invocation, Context& context);
int RunRecordPause(const Invocation& invocation, Context& context);
int RunRecordResume(const Invocation& invocation, Context& context);
int RunRecordMark(const Invocation& invocation, Context& context);
int RunRecordStop(const Invocation& invocation, Context& context);
int RunRecordCancel(const Invocation& invocation, Context& context);
int RunRecordRestart(const Invocation& invocation, Context& context);
int RunRecordStatus(const Invocation& invocation, Context& context);
int RunRecordList(const Invocation& invocation, Context& context);
int RunRecordFinish(const Invocation& invocation, Context& context);

// A link that looks like one of Crescent's but is not this app's: a retired skill, an older or moved app. Only ever reported.
struct OldLink {
  std::string name;
  std::string path;
  std::string target;
  bool not_utf8 = false;         // the name or the path is not valid UTF-8: shown escaped, and no remove line is given (it could name another file)
  bool target_not_utf8 = false;  // the target is not: shown escaped
  bool has_control = false;      // the name or the path holds a terminal control character: shown escaped, and no remove line is given
};
OldLink MakeOldLink(const std::string& name, const std::string& skills_folder, const std::string& target);
// How an old link is reported: a JSON object, and the lines of the text output. A remove line (`rm '<path>'`) only for a path that is valid UTF-8.
std::string OldLinkJson(const OldLink& link);
std::string OldLinkText(const OldLink& link);

// The arguments the three skills commands share.
std::vector<Arg> SkillsArgs(bool dry_run, bool makes_folders);

}  // namespace crescent::cli
