// Copyright 2026 Crescent Authors. MIT License.
// menus.toml in the browser (v0.2 step 3, PR 3.7), with local/menus.toml laid over it: the person's own menus and the names they give Crescent's commands.
//
// The reading, the checks of each node, the limits and the order are in native/core/config/menus_map.h; this file adds what the browser needs: the service's live
// reload, the name a command is shown by (command bar and Settings > Shortcuts), how typed text finds a renamed command, and the rows of a group. The macOS menu bar
// keeps Crescent's own titles: a title here changes the command bar and Settings > Shortcuts only.
//
// In the command bar a command that has an override is shown by the override's title and found by it, by its aliases and still by the names it had; with `hidden = true`
// it is out of search, of @actions and of every list, and a row of a menu that names it is not shown either (its keys still work, a `steps` entry in commands.jsonc may
// name it, and a hidden entry is still selected by its alias and a space). A group is one row ("Work ›"); Return or Tab on it, or Tab after one of its aliases, enters
// it, and the bar then lists its rows and groups, found by the text typed, in the order of the menu. Backspace in an empty field goes up one level and Escape leaves the
// menu. A row names a command or an entry of commands.jsonc and is listed only when the ordinary lists of that bar would offer it here and now.
//
// With entry sync a node can come from another computer. It may name only what starts no program here, and commands.jsonc says what a name does: so a row of one that starts a program is listed
// with the reason and does nothing, and an override of one is as if it were not there (MayRun, MenusInUse).
//
// Everything that decides what the bar shows or does is plain functions in crescent/menu_bar.h (tested in menus_file_smoke, command_bar_smoke and
// settings_actions_smoke); everything else runs on the UI thread. The nodes are checked once, on the config service's file sequence (ConfigService::menus_resolved); nothing here checks them again.
#ifndef CRESCENT_MENU_FILE_ENTRIES_H_
#define CRESCENT_MENU_FILE_ENTRIES_H_

#include <set>
#include <span>
#include <string>
#include <string_view>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/no_destructor.h"
#include "base/sequence_checker.h"
#include "crescent/config_service.h"
#include "crescent/menu_bar.h"
#include <native/core/config/menus_map.h>

namespace crescent {

// menus.toml as the browser's one config service last read it.
class MenuFileEntries : public ConfigObserver {
 public:
  static MenuFileEntries& Get();
  MenuFileEntries(const MenuFileEntries&) = delete;
  MenuFileEntries& operator=(const MenuFileEntries&) = delete;

  // Follows `service`'s menus.toml from now on (its current value is taken at once when it has been loaded).
  void Attach(ConfigService* service);
  // Stops following `service` (a different one stays attached). The menus stay until the next attach.
  void Detach(ConfigService* service);
  // Tests only: no service, no menus.
  void ResetForTesting();

  // The nodes that read cleanly, and what is wrong with the rest of the file. Empty with no config folder (safe mode, or none chosen): only the shipped default is
  // read, and it has no menus. Without the overrides that came from another computer and are about something that can start a program here (MenusInUse).
  const config::MenusResolved& resolved() const { return resolved_; }
  const config::MenuNode* OverrideOf(std::string_view id) const { return MenuOverride(&resolved_, id); }

  // Whether the row `id` may be run now: it is there, and does not come from another computer with a command that can start a program (MenuNodeHeldBack). Asked when the row is listed and
  // again when it is run, each time of commands.jsonc as it is then. With no service nothing is known of the commands, so none that names an entry may.
  bool MayRun(std::string_view id) const;
  // ArrivedOverridesText of the menus in use, for Settings.
  std::string ArrivedOverrides() const { return ArrivedOverridesText(resolved_, arrived_); }

  // `callback` runs after the nodes, their warnings or what is known of where they came from changed.
  base::CallbackListSubscription Subscribe(base::RepeatingClosure callback);

  // ConfigObserver
  void OnConfigFileChanged(const std::string& file, const config::Value& merged, const config::FileStatus& status) override;

 private:
  friend class base::NoDestructor<MenuFileEntries>;
  MenuFileEntries();
  ~MenuFileEntries() override;

  // Takes the menus of `service_`, and tells whoever listens when they are different from before.
  void Apply();
  // The entries of commands.jsonc as they are now; none with no service.
  std::span<const config::CommandEntry> Commands() const;

  raw_ptr<ConfigService> service_ = nullptr;
  config::MenusResolved resolved_;
  std::set<std::string> arrived_;  // ConfigService::arrived_menu_nodes
  base::RepeatingClosureList subscribers_;
  SEQUENCE_CHECKER(sequence_checker_);
};

}  // namespace crescent

#endif  // CRESCENT_MENU_FILE_ENTRIES_H_
