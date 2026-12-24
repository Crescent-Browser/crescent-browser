// Copyright 2026 Crescent Authors. MIT License.
// menus.toml (v0.2 step 3, PR 3.7): the person's own menus, and the names they give Crescent's commands. The portable half: reading the tables, checking each node
// on its own, the limits and the order. The browser half (chromium/crescent/menu_file_entries.*, command_bar.cc, settings_view.cc) draws them in the command bar and
// in Settings > Shortcuts. Design: docs/plans/v0.2/files-and-rules.md, (c) Menus.
//
//   [menu.tab.archive]              # one of Crescent's commands, by its id: an override
//   title = "Done"
//
//   [menu.site.toggle_blocking]
//   hidden = true
//
//   [menu.work]                     # a group of your own
//   title = "Work"
//   aliases = ["w"]
//
//   [menu.work.standup]             # a row in the group
//   command = "user.standup"        # an entry of commands.jsonc, or a command id
//   order = 10
//
//   [menu.work.ci]                  # a group inside the group
//   title = "CI"
//
//   [menu.work.ci.rerun]
//   command = "user.rerun_ci"
//   title = "Run CI Again"
//
// The id of a node is the table's path under `menu`, written without quotes ("work.ci.rerun"). What a key is depends on its TOML type alone: a plain key is a field and a
// table is a child, whatever its name (an entry of commands.jsonc may be called user.title). Three kinds of node:
//
//   override  its id is a command id, an action id or an id of an entry of commands.jsonc.  title, hidden, aliases
//   row       it has `command`.                                                              command, title, hidden, aliases, order
//   group     it has no `command` and is not an override.                                    title (required), hidden, aliases, order
//
// An override renames the command in the command bar and in Settings > Shortcuts (typing the old name still finds it), or takes it out of the bar with
// `hidden = true`: it is out of title search, of @actions and of every list, rows that name it included, and a warning says so for each such row. Its keys still work,
// and so does its alias followed by a space (a key bound to a hidden search entry types that), and `steps` may name it. A row is one more place for a command; the
// command still shows at the top unless an override hides it. A group is one row in the bar ("Work ›"); Return or Tab enters it and the bar then lists its rows. A row
// whose command is a provider (CommandRunsFromKey says no) is kept and is left out of the bar, as a row whose command cannot run here is: a provider runs only after its alias.
//
// The first part of every command id (tab, space, split, ...) and `user` and `crescent` are reserved: under them only overrides are allowed, so
// [menu.tab.done] says "tab.done is not a command; a group of your own cannot be called tab". Under a reserved first part every table whose whole path is a command id,
// an action id or an entry id is an override, and so is a table under an override whose whole path is an id (user.jira and user.jira.board); a table under an override
// that is not an id is refused on its own, and never takes its siblings with it. An override with no field changes nothing and says nothing. A key with a dot in it ([menu."work.standup"]) is refused with "write
// [menu.work.standup] without quotes". A group needs a title; a row's title is the command's own name when it has none; a title is 1 to 200 bytes with the checks
// command titles have; aliases are up to 3 words, the rule of commands.jsonc. `order` is an integer (default 0, lower first); nodes with the same order keep the file's
// order. At most kMaxMenuNodes nodes, kMaxMenuLevels levels and kMaxMenusWarnings warnings.
//
// A node that is wrong in any way (a key that does not exist, a value of the wrong type, a title that is empty, a command that does not exist, a name that is not an id)
// is ignored on its own, with one warning ("menu.work.ci: needs a title"; the status line and Settings put "menus.toml: " in front), and so are its children. Every
// other node still applies. The file as a whole never fails.
//
// local/menus.toml is laid over the shared file by node (OverlayEntries, "menu": a local node replaces the shared node with the same id, and its children stay).
// CombineMenuFiles is the one rule for which file a problem belongs to. The browser and `crescent config check` both read the two files with it. A mode has no menus.
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "native/core/config/commands_map.h"
#include "native/core/config/entry_id.h"
#include "native/core/config/toml.h"

namespace crescent::config {

// The file this reads (loader.h's kKnownFiles has it too).
inline constexpr char kMenusFileName[] = "menus.toml";
inline constexpr char kLocalMenusFileName[] = "local/menus.toml";

inline constexpr size_t kMaxMenuNodes = 500;
inline constexpr size_t kMaxMenuLevels = kMaxMenuIdParts;  // the parts of an id: [menu.a.b.c.d] is four levels
inline constexpr size_t kMaxMenusWarnings = 20;
inline constexpr size_t kMaxMenuTitleBytes = kMaxCommandTitleBytes;
inline constexpr size_t kMaxMenuAliases = kMaxCommandAliases;

enum class MenuNodeKind { kOverride, kRow, kGroup };
const char* MenuNodeKindName(MenuNodeKind kind);  // "override", "row", "group"

// What a row or an override is about.
enum class MenuTarget {
  kNone,     // a group
  kCommand,  // a command of the registry
  kAction,   // an action of the registry, which has no command number
  kEntry,    // an entry of commands.jsonc
};

struct MenuNode {
  std::string id;      // the table's path under menu, "work.ci.rerun"
  MenuNodeKind kind = MenuNodeKind::kGroup;
  std::string title;   // trimmed; empty for an override or a row that has none (its command's own name), never empty for a group
  std::string command; // a row's command; an override's own id; empty for a group
  MenuTarget target = MenuTarget::kNone;
  bool hidden = false;
  std::vector<std::string> aliases;  // folded (FoldName), each one word, no repeats
  int64_t order = 0;
  std::string parent;  // the group this node is in; empty at the top, and for every override
  // false: the command is a provider (CommandKeyIds::waits). The node is kept; a row of it is left out of the bar. An override's title, aliases and `hidden` still apply to
  // the provider where its alias shows it.
  bool runs = true;
  bool operator==(const MenuNode&) const = default;
};

// What a problem is about. Callers that put the problems on the right file (CombineMenuFiles) read this and the place, never the sentence.
enum class MenuDiagnosticKind {
  kFile,    // the file as a whole: a key that is not "menu", a "menu" that is not a table, a plain key straight under [menu]
  kNode,    // one table judged on its own: its name, its fields, its title, its command, a first part that is reserved
  kUnder,   // tables under a row, which holds nothing
  kLimit,   // past the limit of nodes
  kNote,    // the node is kept and something about it is worth saying: a row for an entry the browser does not run
  kHidden,  // a row names a command that an override hides, so the row is not shown
  kClash,   // a field of one file and a table of the other have the same name in the same node (CombineMenuFiles)
};

// One problem, before any cap. `path` is the keys that lead to the table as they were written (empty: the file as a whole), so a caller can tell which file wrote it.
// `key` is the key a problem of the file is about, as it was written (the other problems have none), and `table` is the table that key is in: "" for the top of the file,
// "menu" for a key straight under [menu] (so `bad = 1` above [menu] and `bad = 2` under it are two problems). With the kind, the place, the table and the key, two
// problems are the same problem or not, whatever their sentences say.
struct MenuDiagnostic {
  MenuDiagnosticKind kind = MenuDiagnosticKind::kNode;
  std::vector<std::string> path;
  std::optional<std::string> key;
  std::string text;   // the whole warning, "menu.work.ci: needs a title"
  std::string table;  // kFile only: the table the key is in, "" or "menu"
  bool operator==(const MenuDiagnostic&) const = default;
};

struct MenusResolved {
  // Every node that reads cleanly, at most kMaxMenuNodes, depth first: a group comes before its children, and the children of one group (and the top level) come in
  // their order (`order`, then the file's).
  std::vector<MenuNode> nodes;
  std::vector<std::string> warnings;  // at most kMaxMenusWarnings, in the order the file is read
  size_t more_warnings = 0;           // how many more problems there were than are listed
  std::vector<MenuDiagnostic> diagnostics;  // every problem before the cap, in the same order
  const MenuNode* Find(std::string_view id) const;
  // The nodes whose parent is `parent` (empty: the top level), in order. Overrides have no parent, so they are never listed here.
  std::vector<const MenuNode*> Children(std::string_view parent) const;
  // The override of the command `command` (a registry id, an action id or an entry id), or null.
  const MenuNode* OverrideOf(std::string_view command) const;
  bool operator==(const MenusResolved&) const = default;
};

// Reads the merged menus.toml (the shipped default overlaid by the person's file; local/menus.toml already laid over it where the caller reads it).
// `entry_ids` are the ids of the entries of commands.jsonc that the browser runs; `inert_entry_ids` are entries that read cleanly and that it does not run
// (CommandKeyIds::waits): a row that names one is kept, with `runs` false and a warning that says why the bar leaves it out. Never fails: whatever is wrong
// becomes a warning, and the rest still applies. Warnings read: `menu.work: needs a title`, `menu.tab.done: tab.done is not a command; a group of your own cannot be
// called tab` and `menu."work.standup": write [menu.work.standup] without quotes`.
MenusResolved ResolveMenus(const Value& merged, std::span<const std::string> entry_ids, std::span<const std::string> inert_entry_ids = {});

// Whether `name` is a first part that only overrides may use: a subject of the command registry (tab, space, split, ...), `user` or `crescent`.
bool IsReservedMenuName(std::string_view name);

// What one file says about itself: the first kMaxMenusWarnings lines, in the order the file is read, and how many more there were.
struct MenuFileWarnings {
  std::vector<std::string> warnings;
  size_t more_warnings = 0;
};

// menus.toml and local/menus.toml read together. `resolved` is the effective menu (the shared nodes with the local ones laid over them). The warnings follow the rule
// CombineCommandFiles has, with the file that holds each node found first: a node is held by the local file when the local file writes it (a field in its table, or an
// empty table that is not an override, or a table the shared file does not have), and by the shared file otherwise (a table the local file only names to reach the nodes
// below it holds nothing). Then:
//   * a problem of the file as a whole (a key that is not "menu"; a stray key under [menu]; a local "menu" that is not a table) is said by the file that has it;
//   * what is wrong with one node judged on its own is said by the file that holds the node, as that file alone would say it: the shared file's problems read alone (a shared
//     node the local file replaces still says its own, another computer reads it) and, for the local file, every node it writes, judged on its own whatever is above it, so a
//     node under a row, or under a group its own file does not title, is still checked;
//   * a problem that depends on the other nodes (a row that names a command an override hides) is judged on the effective menu and said by the file that holds the node it is
//     reported at, never by the file read alone, so a hide that the other file undoes is not said, and a row the local file adds for a command the shared file hides is the
//     local file's;
//   * the problem of the effective menu at a node the shared file holds, which the shared file read alone could not reach (it refuses the group above), is the shared file's:
//     the local file titling the group does not make it the local file's;
//   * tables under a row are the local file's problem when the local file has a table at the row and the shared file, read alone, does not say it already;
//   * a field of the shared file and a table of the local file with the same name in the same node cannot both be: the shared file's stays and the local file says so;
//   * both are collected before any cap, and two problems are the same problem by kind, place, table and key, never by their sentence.
// `shared` and `local` are the merged values of the two files (the local one has no shipped default). `entry_ids` and `inert_entry_ids` are as for ResolveMenus; with the
// commands of the registry they are the ids of the overrides, and an empty local table at one of them changes nothing, the shared override stays as it is.
struct CombinedMenus {
  MenusResolved resolved;
  MenuFileWarnings shared;
  MenuFileWarnings local;
};
CombinedMenus CombineMenuFiles(const Value& shared, const Value& local, std::span<const std::string> entry_ids, std::span<const std::string> inert_entry_ids = {});

}  // namespace crescent::config
