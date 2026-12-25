// Copyright 2026 Crescent Authors. MIT License.
// Whether following an entry of a config file can start a program on this computer (v0.2, entry sync; docs/plans/v0.2/entry-sync.md 5.2). A menu row or a rule that came
// from another computer may name only what runs nothing here, and commands.jsonc, which says what a name does, is this computer's own and can change at any time.
//
// Three answers:
//   kNoProgram  every way from the entry was followed to its end, and none starts anything.
//   kProgram    one way starts a program. `way` is that way.
//   kNotKnown   no program was found, and one way ends where nothing can be said: an id that is no command and no entry (yet, or any more: an entry with a mistake is
//               not in the list either), an address that is not http or https, page.go_home, or a mode. A caller treats it as kProgram; MayStartProgram does.
//
// A program is the person's: a command line, a script of the config folder, a hook, an app, a mod's or a SuperBoost's own code. Crescent's own page code is part of the
// browser and does not count: the picker of superboost.zap, the reader of snapshot.take.
//
// What counts is what the entry itself does:
//   * a `run`, as an entry or as a step, and a `provider`: any program, a script of scripts/ or a hook of hooks/ named by its path included
//   * an `open` with a path: a file or a folder goes to the app the system has for it, and the file may be a program or an app
//   * a mod's panel or page (mods.panel.*, mods.page.*): a mod's code
//   * superboost.toggle_site: a SuperBoost may hold a script. url.email: the page's address goes to the mail app
// A chain is followed through every entry it names, to any depth, whatever ResolveCommands would refuse today (a chain cannot name a chain there). It ends on a circle:
// each id is looked at once. A circle with nothing else in it starts nothing.
//
// A web address (http or https) is no program. KNOWN LIMIT: a site can redirect to an address of an app, which starts the app if the person has allowed that site to
// open it always. Any link on any page can do the same, and this check does not look at what a site answers.
//
// page.go_home is not known: the Home page's address is a setting or a launch flag, and it can be a file.
//
// A mode, as a step or as mode.off, is not known: what turning it on or off brings is in another file, which is not looked at.
//
// What this computer does by itself at an event is NOT counted: the person's own hooks (space-switched, theme-changed, download-finished ...), a SuperBoost that is on for
// a page that opens, a widget or the start page. Almost every command can set one of them off, the person set them up here, and an arrived entry neither names nor
// changes them.
//
// An answer is for the entries it was given, and for that moment. A name can mean something else after the next edit of commands.jsonc, so ask again at each use, with the
// entries as they are then. MenuNode::target and MenuNode::runs were found with the entries of an earlier read and are not looked at. An entry that waits on this
// computer (`inert`) is judged by what it would do.
//
// CommandRunsProgram (commands_map.h) is another question, "does the permission to run my programs matter here", and does not count an `open` with a path.
//
// Entry sync asks it of menus and rules in three places: when an entry is sent and when it arrives (native/core/sync/entry_tables.cc), and when a row that arrived is listed or run
// (chromium/crescent/menu_file_entries.h). Shared files (bundle.h) ask it too.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/menus_map.h"
#include "native/core/config/rules_map.h"

namespace crescent::config {

enum class ProgramAnswer { kNoProgram, kProgram, kNotKnown };

struct ProgramFinding {
  ProgramFinding();
  ProgramFinding(ProgramAnswer answer, std::vector<std::string> way, std::string why);
  ProgramFinding(const ProgramFinding&);
  ProgramFinding(ProgramFinding&&) noexcept;
  ProgramFinding& operator=(const ProgramFinding&);
  ProgramFinding& operator=(ProgramFinding&&) noexcept;
  ~ProgramFinding();

  ProgramAnswer answer = ProgramAnswer::kNotKnown;
  // The ids that were followed, from the one that was asked about to the one that starts the program (or that nothing is known of): one of the shortest ways. Empty for
  // kNoProgram.
  std::vector<std::string> way;
  // What the last id of `way` does, to be read after its name: "runs a program". Empty for kNoProgram.
  std::string why;
  bool operator==(const ProgramFinding&) const = default;
};

// The one question a caller should ask: anything but a clear no counts as a program.
inline bool MayStartProgram(const ProgramFinding& finding) { return finding.answer != ProgramAnswer::kNoProgram; }

// What running `id` can lead to: a command or an action of the registry, a mod's panel, or an entry of commands.jsonc. The registry comes first, as it does when a step
// runs. `entries` are the ones the browser has now (CommandsResolved::entries). If two of them hold one id, both are looked at.
ProgramFinding CheckCommandId(std::string_view id, std::span<const CommandEntry> entries);

// A row, by the command it names. An override, by the command it renames or hides: an override that arrived must not give a program another name. A group starts nothing;
// its rows are nodes of their own, to be asked about one by one.
ProgramFinding CheckMenuNode(const MenuNode& node, std::span<const CommandEntry> entries);

// A rule: none of the six actions a rule can have starts anything.
ProgramFinding CheckRule(const Rule& rule);

}  // namespace crescent::config
