// Copyright 2026 Crescent Authors. MIT License.
// safe: moves the view, opens something, or changes what is shown; nothing is lost and nothing is handed to the caller.
// ask:  closes, moves or reorganizes (nothing undoes these yet), writes the clipboard or a file, or hands an address to another program.
// never: reveals data, acts on accounts, sync or Profiles, weakens protection, or reaches files or the developer tools. Each says why.
#include "native/core/control/command_classes.h"

#include <array>

namespace crescent::control {

namespace {

constexpr CommandClass kSafe = CommandClass::kSafe;
constexpr CommandClass kAsk = CommandClass::kAsk;
constexpr CommandClass kNever = CommandClass::kNever;

constexpr auto kClasses = std::to_array<CommandClassEntry>({
    // Command bar
    {"command_bar.open", kSafe},
    {"command_bar.open_current_url", kSafe},
    // Tabs
    {"tab.new", kSafe},
    {"tab.archive", kAsk},
    {"tab.reopen_closed", kAsk},  // brings back a page the person closed
    {"tab.toggle_pin", kAsk},
    {"tab.toggle_favorite", kAsk},
    {"tab.duplicate", kSafe},
    {"today.clear", kAsk},
    {"document.new", kSafe},
    {"tab.next", kSafe},
    {"tab.previous", kSafe},
    {"tab.cycle_next", kSafe},
    {"tab.cycle_previous", kSafe},
    {"tab.move_next", kAsk},
    {"tab.move_previous", kAsk},
    {"tab.select_1", kSafe},
    {"tab.select_2", kSafe},
    {"tab.select_3", kSafe},
    {"tab.select_4", kSafe},
    {"tab.select_5", kSafe},
    {"tab.select_6", kSafe},
    {"tab.select_7", kSafe},
    {"tab.select_8", kSafe},
    {"tab.select_last", kSafe},
    {"tab.search", kSafe},
    // Tab groups
    {"tab_group.create", kAsk},
    {"tab_group.new_tab", kSafe},
    {"tab_group.close", kAsk},
    {"tab_group.next", kSafe},
    {"tab_group.previous", kSafe},
    // Spaces (create and rename only open a dialog the person fills in)
    {"space.create", kSafe},
    {"space.rename", kSafe},
    {"space.next", kSafe},
    {"space.previous", kSafe},
    {"space.select_1", kSafe},
    {"space.select_2", kSafe},
    {"space.select_3", kSafe},
    {"space.select_4", kSafe},
    {"space.select_5", kSafe},
    {"space.select_6", kSafe},
    {"space.select_7", kSafe},
    {"space.select_8", kSafe},
    {"space.select_9", kSafe},
    // Split View
    {"split.create", kSafe},
    {"split.add_right", kSafe},
    {"split.add_left", kSafe},
    {"split.close_pane", kAsk},
    {"split.next_pane", kSafe},
    {"split.previous_pane", kSafe},
    {"split.focus_pane_1", kSafe},
    {"split.focus_pane_2", kSafe},
    {"split.focus_pane_3", kSafe},
    {"split.focus_pane_4", kSafe},
    {"split.separate", kAsk},
    // Sidebar
    {"sidebar.toggle", kSafe},
    {"sidebar.toggle_collapse", kSafe},
    {"folder.collapse_all", kSafe},
    {"folder.expand_all", kSafe},
    // Windows
    {"window.new", kSafe},
    {"window.new_private", kNever},  // a private window is never a script's
    {"window.new_blank", kSafe},
    {"window.close", kAsk},
    {"window.minimize", kSafe},
    {"window.toggle_fullscreen", kSafe},
    {"window.toggle_fullscreen_toolbar", kSafe},
    // Navigation
    {"page.back", kSafe},
    {"page.forward", kSafe},
    {"page.reload", kSafe},
    {"page.reload_bypassing_cache", kSafe},
    {"page.stop", kSafe},
    {"page.go_home", kSafe},
    {"address_bar.focus", kSafe},
    {"address_bar.search", kSafe},
    {"file.open", kNever},  // reaches the person's files with the browser's own permissions
    // Page
    {"page.find", kSafe},
    {"page.find_next", kSafe},
    {"page.find_previous", kSafe},
    {"page.print", kNever},                // writes the page to a printer or a file
    {"page.print_system_dialog", kNever},  // the same, through the system's dialog
    {"page.save_as", kNever},              // writes the page's content to a file
    {"zoom.in", kSafe},
    {"zoom.out", kSafe},
    {"zoom.reset", kSafe},
    {"reading_mode.show", kSafe},
    {"caret_browsing.toggle", kSafe},
    {"site.toggle_blocking", kNever},  // turns content blocking off for a site, which only the person changes
    // Links
    {"url.copy_clean", kAsk},
    {"url.copy_markdown", kAsk},
    {"url.copy_quote", kAsk},
    {"url.email", kAsk},
    // Capture (each keeps a picture or a copy of the page somewhere)
    {"capture.select_area", kAsk},
    {"capture.copy_full_page", kAsk},
    {"capture.save_portrait", kAsk},
    {"snapshot.take", kAsk},
    {"snapshot.open_live_page", kSafe},
    // Library
    {"archive.show", kSafe},
    {"snoozed.show", kSafe},
    {"downloads.open", kAsk},  // shows file names and the addresses they came from, while history.open is never
    {"history.open", kNever},  // shows the browsing history, which is never a script's
    {"bookmarks.open_manager", kSafe},
    {"bookmarks_bar.toggle", kSafe},
    {"bookmarks.add_all_tabs", kAsk},
    {"bookmarks.add_tab", kAsk},
    // Developer (each shows or runs what the page holds, cookies and storage included)
    {"devtools.open", kNever},
    {"devtools.toggle", kNever},
    {"devtools.open_console", kNever},
    {"devtools.inspect", kNever},
    {"page.view_source", kNever},
    // Keyboard focus
    {"window.focus_next_region", kSafe},
    {"window.focus_previous_region", kSafe},
    {"page.focus", kSafe},
    {"toolbar.focus", kSafe},
    {"bookmarks_bar.focus", kSafe},
    {"menu_bar.focus", kSafe},
    {"popup.focus", kAsk},  // puts the keyboard on an open pop-up, such as a permission question
    // App
    {"app.show_menu", kNever},        // the menu holds history, Profile and account items
    {"app.quit", kNever},             // ends the person's browser
    {"browsing_data.clear", kNever},  // destroys history, cookies and site data
    {"settings.open", kSafe},
    {"extensions.open", kSafe},
    {"profile.show_menu", kNever},  // acts on Profiles and accounts
    {"help.open", kSafe},
    {"task_manager.open", kSafe},
    {"welcome.open", kNever},  // the welcome page signs in to an account and imports another browser's data
    {"guide.open", kSafe},
});

}  // namespace

std::span<const CommandClassEntry> CommandClasses() { return kClasses; }

std::optional<CommandClass> ClassOf(std::string_view id) {
  for (const CommandClassEntry& entry : kClasses) {
    if (entry.id == id) return entry.command_class;
  }
  return std::nullopt;
}

std::optional<std::string_view> CapabilityForCommand(std::string_view id) {
  const std::optional<CommandClass> found = ClassOf(id);
  if (!found || *found == kNever) return std::nullopt;
  return *found == kSafe ? std::string_view("commands.safe") : std::string_view("commands.all");
}

}  // namespace crescent::control
