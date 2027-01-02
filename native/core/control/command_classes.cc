// Copyright 2026 Crescent Authors. MIT License.
// safe: moves the view, opens something, or changes what is shown; nothing is lost and nothing is handed to the caller.
// ask:  closes, moves or reorganizes (nothing undoes these yet), writes the clipboard or a file, or hands an address to another program.
// Each row also says whether the command closes tabs (kCloses) or works on split views (kSplits): a script may not run one, whatever its class. A closing one
// is told to use tab close or tabs close. Unpinning is one that closes: a copy of the pin that is a pane in another window goes with it.
// never: reveals data, acts on accounts, sync or Profiles, weakens protection, or reaches files or the developer tools. Each says why.
#include "native/core/control/command_classes.h"

#include <array>

namespace crescent::control {

namespace {

constexpr CommandClass kSafe = CommandClass::kSafe;
constexpr CommandClass kAsk = CommandClass::kAsk;
constexpr CommandClass kNever = CommandClass::kNever;
constexpr TabEffect kKeeps = TabEffect::kKeeps;
constexpr TabEffect kCloses = TabEffect::kCloses;
constexpr TabEffect kSplits = TabEffect::kSplits;

constexpr auto kClasses = std::to_array<CommandClassEntry>({
    // Command bar
    {"command_bar.open", kSafe, kKeeps},
    {"command_bar.open_current_url", kSafe, kKeeps},
    // Tabs
    {"tab.new", kSafe, kKeeps},
    {"tab.archive", kAsk, kCloses},
    {"tab.reopen_closed", kAsk, kKeeps},  // brings back a page the person closed
    {"tab.toggle_pin", kAsk, kCloses},
    {"tab.toggle_favorite", kAsk, kKeeps},
    {"tab.duplicate", kSafe, kKeeps},
    {"today.clear", kAsk, kCloses},
    {"document.new", kSafe, kKeeps},
    {"tab.next", kSafe, kKeeps},
    {"tab.previous", kSafe, kKeeps},
    {"tab.cycle_next", kSafe, kKeeps},
    {"tab.cycle_previous", kSafe, kKeeps},
    {"tab.move_next", kAsk, kKeeps},
    {"tab.move_previous", kAsk, kKeeps},
    {"tab.select_1", kSafe, kKeeps},
    {"tab.select_2", kSafe, kKeeps},
    {"tab.select_3", kSafe, kKeeps},
    {"tab.select_4", kSafe, kKeeps},
    {"tab.select_5", kSafe, kKeeps},
    {"tab.select_6", kSafe, kKeeps},
    {"tab.select_7", kSafe, kKeeps},
    {"tab.select_8", kSafe, kKeeps},
    {"tab.select_last", kSafe, kKeeps},
    {"tab.search", kSafe, kKeeps},
    // Tab groups
    {"tab_group.create", kAsk, kKeeps},
    {"tab_group.new_tab", kSafe, kKeeps},
    {"tab_group.close", kAsk, kCloses},
    {"tab_group.next", kSafe, kKeeps},
    {"tab_group.previous", kSafe, kKeeps},
    // Spaces (create and rename only open a dialog the person fills in)
    {"space.create", kSafe, kKeeps},
    {"space.rename", kSafe, kKeeps},
    {"space.next", kSafe, kKeeps},
    {"space.previous", kSafe, kKeeps},
    {"space.select_1", kSafe, kKeeps},
    {"space.select_2", kSafe, kKeeps},
    {"space.select_3", kSafe, kKeeps},
    {"space.select_4", kSafe, kKeeps},
    {"space.select_5", kSafe, kKeeps},
    {"space.select_6", kSafe, kKeeps},
    {"space.select_7", kSafe, kKeeps},
    {"space.select_8", kSafe, kKeeps},
    {"space.select_9", kSafe, kKeeps},
    // Split View
    {"split.create", kSafe, kSplits},
    {"split.add_right", kSafe, kSplits},
    {"split.add_left", kSafe, kSplits},
    {"split.close_pane", kAsk, kCloses},
    {"split.next_pane", kSafe, kSplits},
    {"split.previous_pane", kSafe, kSplits},
    {"split.focus_pane_1", kSafe, kSplits},
    {"split.focus_pane_2", kSafe, kSplits},
    {"split.focus_pane_3", kSafe, kSplits},
    {"split.focus_pane_4", kSafe, kSplits},
    {"split.separate", kAsk, kSplits},
    // Sidebar
    {"sidebar.toggle", kSafe, kKeeps},
    {"sidebar.toggle_collapse", kSafe, kKeeps},
    {"folder.collapse_all", kSafe, kKeeps},
    {"folder.expand_all", kSafe, kKeeps},
    // Windows
    {"window.new", kSafe, kKeeps},
    {"window.new_little", kSafe, kKeeps},
    {"window.new_private", kNever, kKeeps},  // a private window is never a script's
    {"window.new_blank", kSafe, kKeeps},
    {"window.close", kAsk, kCloses},
    {"window.minimize", kSafe, kKeeps},
    {"window.toggle_fullscreen", kSafe, kKeeps},
    {"window.toggle_fullscreen_toolbar", kSafe, kKeeps},
    // Navigation
    {"page.back", kSafe, kKeeps},
    {"page.forward", kSafe, kKeeps},
    {"page.reload", kSafe, kKeeps},
    {"page.reload_bypassing_cache", kSafe, kKeeps},
    {"page.stop", kSafe, kKeeps},
    {"page.go_home", kSafe, kKeeps},
    {"address_bar.focus", kSafe, kKeeps},
    {"address_bar.search", kSafe, kKeeps},
    {"file.open", kNever, kKeeps},  // reaches the person's files with the browser's own permissions
    // Page
    {"page.find", kSafe, kKeeps},
    {"page.find_next", kSafe, kKeeps},
    {"page.find_previous", kSafe, kKeeps},
    {"page.print", kNever, kKeeps},                // writes the page to a printer or a file
    {"page.print_system_dialog", kNever, kKeeps},  // the same, through the system's dialog
    {"page.save_as", kNever, kKeeps},              // writes the page's content to a file
    {"zoom.in", kSafe, kKeeps},
    {"zoom.out", kSafe, kKeeps},
    {"zoom.reset", kSafe, kKeeps},
    {"reading_mode.show", kSafe, kKeeps},
    {"caret_browsing.toggle", kSafe, kKeeps},
    {"site.toggle_blocking", kNever, kKeeps},  // turns content blocking off for a site, which only the person changes
    {"superboost.toggle_site", kAsk, kKeeps},  // writes a file in the config folder
    {"superboost.zap", kNever, kKeeps},        // the person's next click is taken to hide something: only the person arms that
    // Links
    {"url.copy_clean", kAsk, kKeeps},
    {"url.copy_markdown", kAsk, kKeeps},
    {"url.copy_quote", kAsk, kKeeps},
    {"url.email", kAsk, kKeeps},
    // Capture (each keeps a picture or a copy of the page somewhere)
    {"capture.select_area", kAsk, kKeeps},
    {"capture.copy_full_page", kAsk, kKeeps},
    {"capture.save_portrait", kAsk, kKeeps},
    {"capture.record_page", kNever, kKeeps},  // the person's own, with their microphone; scripts have the record verbs, which ask
    {"snapshot.take", kAsk, kKeeps},
    {"snapshot.open_live_page", kSafe, kKeeps},
    // Library
    {"archive.show", kSafe, kKeeps},
    {"snoozed.show", kSafe, kKeeps},
    {"downloads.open", kAsk, kKeeps},  // shows file names and the addresses they came from, while history.open is never
    {"history.open", kNever, kKeeps},  // shows the browsing history, which is never a script's
    {"bookmarks.open_manager", kSafe, kKeeps},
    {"bookmarks_bar.toggle", kSafe, kKeeps},
    {"bookmarks.add_all_tabs", kAsk, kKeeps},
    {"bookmarks.add_tab", kAsk, kKeeps},
    // Developer (each shows or runs what the page holds, cookies and storage included)
    {"devtools.open", kNever, kKeeps},
    {"devtools.toggle", kNever, kKeeps},
    {"devtools.open_console", kNever, kKeeps},
    {"devtools.inspect", kNever, kKeeps},
    {"page.view_source", kNever, kKeeps},
    // Keyboard focus
    {"window.focus_next_region", kSafe, kKeeps},
    {"window.focus_previous_region", kSafe, kKeeps},
    {"page.focus", kSafe, kKeeps},
    {"toolbar.focus", kSafe, kKeeps},
    {"bookmarks_bar.focus", kSafe, kKeeps},
    {"menu_bar.focus", kSafe, kKeeps},
    {"popup.focus", kAsk, kKeeps},  // puts the keyboard on an open pop-up, such as a permission question
    // App
    {"app.show_menu", kNever, kKeeps},        // the menu holds history, Profile and account items
    {"app.quit", kNever, kCloses},             // ends the person's browser
    {"browsing_data.clear", kNever, kKeeps},  // destroys history, cookies and site data
    {"settings.open", kSafe, kKeeps},
    {"extensions.open", kSafe, kKeeps},
    {"profile.show_menu", kNever, kKeeps},  // acts on Profiles and accounts
    {"help.open", kSafe, kKeeps},
    {"task_manager.open", kSafe, kKeeps},
    {"welcome.open", kNever, kKeeps},  // the welcome page signs in to an account and imports another browser's data
    {"guide.open", kSafe, kKeeps},
    {"mode.off", kSafe, kKeeps},
    {"mode.show", kSafe, kKeeps},
});

}  // namespace

std::span<const CommandClassEntry> CommandClasses() { return kClasses; }

std::optional<CommandClass> ClassOf(std::string_view id) {
  for (const CommandClassEntry& entry : kClasses) {
    if (entry.id == id) return entry.command_class;
  }
  return std::nullopt;
}

bool ClosesTabs(std::string_view id) {
  for (const CommandClassEntry& entry : kClasses) {
    if (entry.id == id) return entry.tabs == kCloses;
  }
  return false;
}

bool ChangesSplits(std::string_view id) {
  for (const CommandClassEntry& entry : kClasses) {
    if (entry.id == id) return entry.tabs == kSplits;
  }
  return false;
}

std::optional<std::string_view> CapabilityForCommand(std::string_view id) {
  const std::optional<CommandClass> found = ClassOf(id);
  if (!found || *found == kNever) return std::nullopt;
  return *found == kSafe ? std::string_view("commands.safe") : std::string_view("commands.all");
}

}  // namespace crescent::control
