// Copyright 2026 Crescent Authors. MIT License.
// menus.toml in the command bar and in Settings > Shortcuts (v0.2 step 3, PR 3.7): the plain functions. What the bar shows and does for the person's own menus is
// decided here, with no browser in sight, so command_bar_smoke, menus_file_smoke and settings_actions_smoke can test it. The service that follows the file is in
// menu_file_entries.h; the reading and the checks of each node are in native/core/config/menus_map.h. The few special members that Chromium's style check wants out of
// line (the structs and the class that hold a vector or a raw_ptr) are in menu_bar.cc.
#ifndef CRESCENT_MENU_BAR_H_
#define CRESCENT_MENU_BAR_H_

#include <algorithm>
#include <initializer_list>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/functional/function_ref.h"
#include "base/memory/raw_ptr.h"
#include "base/strings/utf_string_conversions.h"
#include "crescent/command_bar_rank.h"
#include "crescent/command_bar_scope.h"
#include <native/core/config/commands_map.h>
#include <native/core/config/menus_map.h>

namespace crescent {

// What Settings > Shortcuts says about a command that menus.toml takes out of the command bar.
inline constexpr char16_t kMenuHiddenMark[] = u"Hidden from the command bar";

// The empty group's one line, and what a row of a search entry says it waits for ("Search Docs: type what to search").
inline constexpr char16_t kMenuEmptyNote[] = u"Nothing in this menu yet";
inline constexpr char16_t kUserCommandNeedsText[] = u"type what to search";

// What a row says that came from another computer and names what can start a program here: Return on it does nothing.
inline constexpr char16_t kMenuRowHeldText[] = u"came from another computer, so it may not start a program";

// ---- What came from another computer (docs/plans/v0.2/entry-sync.md 5.2) ----

// Whether `node` may do nothing here: it came from another computer (its id is in `arrived`, ConfigService::arrived_menu_nodes) and its command can start a program, or nothing can be said of it,
// with the entries of commands.jsonc as they are now. That file is this computer's own and can change at any time, so this is asked when a row is listed and again when it is run.
bool MenuNodeHeldBack(const config::MenuNode& node, const std::set<std::string>& arrived, std::span<const config::CommandEntry> entries);
// The menus in use: without the overrides that are held back. One that arrived must not give a program another name, another alias, or take it out of sight.
config::MenusResolved MenusInUse(const config::MenusResolved& menus, const std::set<std::string>& arrived, std::span<const config::CommandEntry> entries);
// What another computer renamed or hid here, as a sentence for Settings, 10 commands at most. Empty when there is nothing. `menus`: the ones in use.
std::string ArrivedOverridesText(const config::MenusResolved& menus, const std::set<std::string>& arrived);

// ---- Names ----

// The override of the command `id` (a registry id, an action id or an entry id), or null.
inline const config::MenuNode* MenuOverride(const config::MenusResolved* menus, std::string_view id) { return menus ? menus->OverrideOf(id) : nullptr; }

// Whether the override takes the command out of the command bar.
inline bool MenuHides(const config::MenuNode* node) { return node && node->hidden; }

// What a command is called in the bar: the override's title, else its own name.
inline std::u16string MenuShownName(const config::MenuNode* node, std::u16string_view own_name) {
  return node && !node->title.empty() ? base::UTF8ToUTF16(node->title) : std::u16string(own_name);
}

// What Settings > Shortcuts calls a command: "Done · Archive Tab" when it has a new title, so the person still sees what the command is. A new title that is the
// command's own name says it once.
inline std::u16string MenuSettingsLabel(const config::MenuNode* node, std::u16string_view own_label) {
  if (!node || node->title.empty()) return std::u16string(own_label);
  const std::u16string title = base::UTF8ToUTF16(node->title);
  if (title == own_label) return title;
  return title + u" · " + std::u16string(own_label);
}

// One row of Settings > Shortcuts (settings_view.cc draws exactly this): the name at the start, and at the end the keys the command has, "Unassigned" when it has none,
// after the mark when menus.toml takes the command out of the command bar. `keys` is the keys as the page writes them (empty: none).
struct MenuShortcutRowText {
  std::u16string label;
  std::u16string trailing;
};
inline MenuShortcutRowText MenuShortcutRow(const config::MenuNode* node, std::u16string_view own_label, std::u16string_view keys) {
  MenuShortcutRowText row;
  row.label = MenuSettingsLabel(node, own_label);
  row.trailing = keys.empty() ? u"Unassigned" : std::u16string(keys);
  if (MenuHides(node)) row.trailing = std::u16string(kMenuHiddenMark) + u" \u00b7 " + row.trailing;
  return row;
}

// How well `query` (the field's text, folded) finds a command: by its own name and aliases and, when menus.toml names it, by the new title and the new aliases. Typing
// a name Crescent gave a renamed command still finds it: `other_names` are the others it has (the name the registry and the Shortcuts page give it, besides the one the
// bar's list shows). 0: no match, or nothing typed.
inline int MenuNodeScore(std::u16string_view query, const config::MenuNode* node, std::u16string_view own_name, std::initializer_list<std::u16string_view> own_aliases,
                         std::initializer_list<std::u16string_view> other_names = {}) {
  int score = CommandBarActionScore(query, own_name, own_aliases);
  for (const std::u16string_view name : other_names) score = std::max(score, CommandBarActionScore(query, name, {}));
  if (!node) return score;
  if (!node->title.empty()) score = std::max(score, CommandBarActionScore(query, base::UTF8ToUTF16(node->title), {}));
  for (const std::string& alias : node->aliases) score = std::max(score, CommandBarActionScore(query, std::u16string_view(), {std::u16string_view(base::UTF8ToUTF16(alias))}));
  return score;
}

// ---- The rows of a group ----

// What only the bar can say about the command a row names.
struct MenuRowFacts {
  MenuRowFacts();
  MenuRowFacts(const MenuRowFacts&);
  MenuRowFacts(MenuRowFacts&&) noexcept;
  MenuRowFacts& operator=(const MenuRowFacts&);
  MenuRowFacts& operator=(MenuRowFacts&&) noexcept;
  ~MenuRowFacts();

  bool available = false;   // it can run here and now (the ordinary lists of this bar would offer it)
  std::u16string own_name;  // the command's own name, which a row without a title of its own shows
  std::vector<std::u16string> other_names;  // the names the command had before menus.toml renamed it: typing one still finds the row
  bool needs_text = false;  // an entry whose address has {query}: its row says what to type, whatever its title
};
using MenuRowFactsFn = base::FunctionRef<MenuRowFacts(const config::MenuNode&)>;

// One line of a group's list.
struct MenuListedRow {
  MenuListedRow();
  MenuListedRow(const MenuListedRow&);
  MenuListedRow(MenuListedRow&&) noexcept;
  MenuListedRow& operator=(const MenuListedRow&);
  MenuListedRow& operator=(MenuListedRow&&) noexcept;
  ~MenuListedRow();

  raw_ptr<const config::MenuNode> node;    // the group, or the row (a node of the menus the rows were listed from; the rows are used before the menus change)
  std::u16string title;                    // a group's title; a row's own title, else its command's name (a search entry says what to type)
  int score = 0;                           // 0 when nothing is typed
};

// What is in the group `parent` (empty: the top level) for the text typed (folded; empty lists everything), in the order of the menu (`order`, then the file's): typing
// filters and never re-orders. Left out: hidden nodes, rows whose command an override hides (hidden wins in every place the command is listed), rows whose command is not
// offered here and now, and rows for an entry the browser does not run. A group is listed whatever is in it. `groups_first` puts the groups before the rows that sit
// beside them (the top of @actions).
inline std::vector<MenuListedRow> MenuGroupRows(const config::MenusResolved& menus, std::string_view parent, std::u16string_view query, MenuRowFactsFn facts,
                                                bool groups_first = false) {
  std::vector<MenuListedRow> rows;
  for (const config::MenuNode* node : menus.Children(parent)) {
    if (node->hidden) continue;
    MenuListedRow row;
    row.node = node;
    if (node->kind == config::MenuNodeKind::kGroup) {
      row.title = base::UTF8ToUTF16(node->title);
      row.score = MenuNodeScore(query, node, row.title, {});
    } else {
      if (!node->runs || MenuHides(menus.OverrideOf(node->command))) continue;
      const MenuRowFacts known = facts(*node);
      if (!known.available) continue;
      row.title = MenuShownName(node, known.own_name);
      if (known.needs_text) row.title += u": " + std::u16string(kUserCommandNeedsText);
      row.score = MenuNodeScore(query, node, known.own_name, {});
      for (const std::u16string& name : known.other_names) row.score = std::max(row.score, CommandBarActionScore(query, name, {}));
    }
    if (!query.empty() && row.score == 0) continue;
    rows.push_back(std::move(row));
  }
  if (groups_first) {
    std::stable_partition(rows.begin(), rows.end(), [](const MenuListedRow& row) { return row.node->kind == config::MenuNodeKind::kGroup; });
  }
  return rows;
}

// Whether the ordinary lists of the bar (command_bar.cc ActionRows) offer a command of the shortcut catalog that is not one of the bar's own actions: only in the bar of a
// new tab or of the current address (a split pane's bar lists none), never the bar's own commands or a Space's, and only when the browser enables it here. A row of a
// group asks the same, so a row is never offered where its command is not.
inline bool CatalogCommandOffered(bool bar_lists_catalog, bool is_bar_command, bool is_go_to_space, bool enabled_here) {
  return bar_lists_catalog && !is_bar_command && !is_go_to_space && enabled_here;
}

// The group a typed word enters: the top-level group that has `word` (as typed, any case) as an alias. An alias of a group wins over a search engine's keyword with the
// same text, as an alias of an entry in commands.jsonc does. Null when there is none.
inline const config::MenuNode* MenuGroupForAlias(const config::MenusResolved& menus, std::u16string_view word) {
  const std::u16string folded = CommandBarFold(word);
  if (folded.empty()) return nullptr;
  for (const config::MenuNode* node : menus.Children("")) {
    if (node->kind != config::MenuNodeKind::kGroup || node->hidden) continue;
    for (const std::string& alias : node->aliases) {
      if (CommandBarFold(base::UTF8ToUTF16(alias)) == folded) return node;
    }
  }
  return nullptr;
}

// The pill of a group: its title.
inline std::u16string MenuGroupLabel(const config::MenusResolved& menus, std::string_view group) {
  const config::MenuNode* node = menus.Find(group);
  return node ? base::UTF8ToUTF16(node->title) : std::u16string();
}

// What the bar was in before the first group was entered: leaving the menu gives it back.
struct MenuOrigin {
  BarScope scope = BarScope::kNone;
  std::u16string keyword;
};

// Where the bar is in the menu: the groups entered, deepest last. Return or Tab on a group enters it (from the top level or from another scope), Backspace in an empty
// field goes up one level, and Escape leaves the menu at once. command_bar.cc holds one and asks it for everything it does with a group.
class MenuGroupPath {
 public:
  MenuGroupPath();
  MenuGroupPath(const MenuGroupPath&);
  MenuGroupPath(MenuGroupPath&&) noexcept;
  MenuGroupPath& operator=(const MenuGroupPath&);
  MenuGroupPath& operator=(MenuGroupPath&&) noexcept;
  ~MenuGroupPath();

  bool empty() const { return path_.empty(); }
  size_t depth() const { return path_.size(); }
  // The group the bar lists now; empty at the top level.
  std::string_view current() const { return path_.empty() ? std::string_view() : std::string_view(path_.back()); }
  // Enters `group`. `from` is what the bar is in now: it is kept for the first group only.
  void Enter(std::string group, BarScope from_scope = BarScope::kNone, std::u16string_view from_keyword = std::u16string_view()) {
    if (path_.empty()) {
      origin_.scope = from_scope;
      origin_.keyword = std::u16string(from_keyword);
    }
    path_.push_back(std::move(group));
  }
  // One level up. True while the bar is still in a group.
  bool Up() {
    if (!path_.empty()) path_.pop_back();
    return !path_.empty();
  }
  // Out of the menu altogether: what the bar was in before. The path is empty after.
  MenuOrigin Leave() {
    MenuOrigin origin = std::move(origin_);
    origin_ = MenuOrigin();
    path_.clear();
    return origin;
  }
  // The pill: the titles of the groups entered, "Work › CI".
  std::u16string Label(const config::MenusResolved& menus) const {
    std::u16string label;
    for (const std::string& group : path_) {
      if (!label.empty()) label += u" \u203a ";
      label += MenuGroupLabel(menus, group);
    }
    return label;
  }
  // The groups that are no longer in the file (it changed while the bar was open): the path ends at the deepest group that is still there. True when it changed.
  bool Trim(const config::MenusResolved& menus) {
    size_t keep = 0;
    while (keep < path_.size()) {
      const config::MenuNode* node = menus.Find(path_[keep]);
      if (!node || node->kind != config::MenuNodeKind::kGroup || node->hidden) break;
      ++keep;
    }
    if (keep == path_.size()) return false;
    path_.resize(keep);
    return true;
  }

 private:
  std::vector<std::string> path_;
  MenuOrigin origin_;
};

}  // namespace crescent

#endif  // CRESCENT_MENU_BAR_H_
