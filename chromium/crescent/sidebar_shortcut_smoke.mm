// Copyright 2026 Crescent Authors. MIT License.
// Verify actual native accelerator mappings; no user browser data or UI.
#include "crescent/sidebar_commands.h"
#include "crescent/clear_today.h"
#include "crescent/native_menu_shortcuts_mac.h"
#include "crescent/settings_shortcut_catalog.h"
#include <vector>
#include <set>
#include "base/at_exit.h"
#include "base/check.h"
#include "base/command_line.h"
#include "base/i18n/icu_util.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/browser/ui/cocoa/accelerators_cocoa.h"
#include <iostream>

int main(int argc, char** argv) {
  base::AtExitManager at_exit;
  base::CommandLine::Init(argc, argv);
  CHECK(base::i18n::InitializeICU());
  @autoreleasepool {
    if (argc > 1) AcceleratorsCocoa::CreateForPWA(true);
    CHECK_EQ(crescent::SidebarAcceleratorCommandForWindow(crescent::kToggleSidebarCommand, true), crescent::kToggleSidebarCommand);
    CHECK_EQ(crescent::SidebarAcceleratorCommandForWindow(crescent::kToggleSidebarCommand, false), IDC_SAVE_PAGE);
    CHECK_EQ(crescent::SidebarAcceleratorCommandForWindow(IDC_NEW_TAB, false), IDC_NEW_TAB);
    // The orchestration must recheck identity eligibility after observers run.
    std::set<int> live = {1, 2, 3, 4};
    std::set<int> pinned = {1};
    std::vector<int> closed;
    bool survivor = false;
    crescent::ClearTodayTabs(
        [] { return std::vector<int>{2, 3, 4}; },
        [&] { survivor = true; return true; },
        [&](int id) { return live.contains(id) && !pinned.contains(id); },
        [&](int id) {
          CHECK(survivor);
          closed.push_back(id);
          // Closing 4 repins 3 and destroys/moves 2 through observers.
          if (id == 4) { pinned.insert(3); live.erase(2); }
        });
    CHECK(closed == std::vector<int>({4}));
    CHECK(live.contains(1));
    int operations = 0;
    crescent::ClearTodayTabs([] { return std::vector<int>{}; },
        [&] { ++operations; return true; }, [](int) { return true; },
        [&](int) { ++operations; });
    CHECK_EQ(operations, 0);
    crescent::ClearTodayTabs([] { return std::vector<int>{1}; },
        [] { return false; }, [](int) { return true; },
        [&](int) { ++operations; });
    CHECK_EQ(operations, 0);
    std::vector<int> order;
    crescent::ClearTodayTabs([] { return std::vector<int>{1, 2, 3}; },
        [] { return true; }, [](int) { return true; },
        [&](int id) { order.push_back(id); });
    CHECK(order == std::vector<int>({3, 2, 1}));
    auto* map = AcceleratorsCocoa::GetInstance();
    CHECK(crescent::ShortcutSearchMatches(u"Command D", u"Pin / Unpin Tab", u"⌘D"));
    CHECK(crescent::ShortcutSearchMatches(u"COMMAND SHIFT C", u"Copy Clean URL", u"⇧⌘C"));
    CHECK(crescent::ShortcutSearchMatches(u"Control Shift K", u"Clear Today", u"Ctrl+Shift+K"));
    CHECK(crescent::ShortcutSearchMatches(u"Option Shift Command C", u"Copy URL as Markdown", u"⌥⇧⌘C"));
    CHECK(crescent::ShortcutSearchMatches(u"markdown", u"Copy URL as Markdown", u"⌥⇧⌘C"));
    CHECK(!crescent::ShortcutSearchMatches(u"Command D", u"Archive Tab", u"⌘W"));
    CHECK(!crescent::ShortcutSearchMatches(u"unrelated command", u"New Document", u""));
    CHECK(crescent::ShortcutSearchMatches(u"", u"New Document", u""));
    std::set<int> command_ids;
    for (const auto& command : crescent::kSettingsShortcutCommands)
      CHECK(command_ids.insert(command.id).second);
    std::cout << "SHORTCUT_SEARCH_MODIFIER_ALIASES_AND_UNIQUE_COMMANDS_PASS\n";
    // Native menu keys stay protected. Keys in the Services submenu, which
    // AppKit fills with other apps' entries, don't: they refused a saved
    // shortcut whenever AppKit had filled it.
    [NSApplication sharedApplication];
    auto add = [](NSMenu* menu, NSString* title, NSString* key, NSEventModifierFlags mask) {
      NSMenuItem* item = [menu addItemWithTitle:title action:nil keyEquivalent:key];
      item.keyEquivalentModifierMask = mask;
      return item;
    };
    auto submenu = [&add](NSMenu* menu, NSString* title) {
      NSMenu* child = [[NSMenu alloc] initWithTitle:title];
      add(menu, title, @"", 0).submenu = child;
      return child;
    };
    NSMenu* main_menu = [[NSMenu alloc] initWithTitle:@""];
    NSMenu* app_menu = submenu(main_menu, @"Crescent");
    add(app_menu, @"Hide Others", @"h", NSEventModifierFlagCommand | NSEventModifierFlagOption);
    NSMenu* services = submenu(app_menu, @"Services");
    NSApp.servicesMenu = services;
    // As AppKit lists them: an uppercase key means Shift.
    add(services, @"Make New Sticky Note", @"Y", NSEventModifierFlagCommand);
    add(submenu(services, @"Text"), @"Convert Text", @"C",
        NSEventModifierFlagCommand | NSEventModifierFlagControl | NSEventModifierFlagOption);
    NSMenu* edit_menu = submenu(main_menu, @"Edit");
    add(submenu(edit_menu, @"Find"), @"Native Nested Item", @"E", NSEventModifierFlagCommand);
    add(edit_menu, @"Show / Hide Sidebar", @"U", NSEventModifierFlagCommand).tag =
        crescent::kToggleSidebarCommand;
    std::map<ui::Accelerator, int> protected_keys;
    crescent::ProtectNativeMenu(main_menu, &protected_keys);
    CHECK(!protected_keys.contains(ui::Accelerator(
        ui::VKEY_Y, ui::EF_COMMAND_DOWN | ui::EF_SHIFT_DOWN)));
    CHECK(!protected_keys.contains(ui::Accelerator(
        ui::VKEY_C, ui::EF_COMMAND_DOWN | ui::EF_SHIFT_DOWN | ui::EF_CONTROL_DOWN | ui::EF_ALT_DOWN)));
    CHECK(protected_keys.at(ui::Accelerator(ui::VKEY_H, ui::EF_COMMAND_DOWN | ui::EF_ALT_DOWN)) == -1);
    CHECK(protected_keys.at(ui::Accelerator(ui::VKEY_E, ui::EF_COMMAND_DOWN | ui::EF_SHIFT_DOWN)) == -1);
    // A catalog command's own item protects nothing; its default does.
    CHECK_EQ(protected_keys.size(), 2u);
    std::cout << "NATIVE_MENU_PROTECTED_KEYS_SKIP_SERVICES_PASS\n";
    if (argc > 1) {
      CHECK(!map->GetAcceleratorForCommand(crescent::kToggleSidebarCommand));
      CHECK_EQ(map->GetAcceleratorForCommand(IDC_SAVE_PAGE)->modifiers(), ui::EF_COMMAND_DOWN);
      AcceleratorsCocoa::CreateForPWA(false);
    }
    auto verify = [&](int command, int modifiers) {
      const auto* key = map->GetAcceleratorForCommand(command);
      CHECK(key);
      CHECK_EQ(key->key_code(), ui::VKEY_S);
      CHECK_EQ(key->modifiers(), modifiers);
    };
    CHECK_EQ(map->GetAcceleratorForCommand(crescent::kClearTodayCommand)->key_code(), ui::VKEY_K);
    CHECK_EQ(map->GetAcceleratorForCommand(crescent::kClearTodayCommand)->modifiers(), ui::EF_COMMAND_DOWN | ui::EF_SHIFT_DOWN);
    verify(crescent::kToggleSidebarCommand, ui::EF_COMMAND_DOWN);
    verify(IDC_SAVE_PAGE, ui::EF_COMMAND_DOWN | ui::EF_SHIFT_DOWN);
    CHECK_EQ(map->GetAcceleratorForCommand(crescent::kCopyCleanURLCommand)->key_code(), ui::VKEY_C);
    CHECK_EQ(map->GetAcceleratorForCommand(IDC_DEV_TOOLS_INSPECT)->modifiers(), ui::EF_COMMAND_DOWN | ui::EF_ALT_DOWN);
    CHECK_EQ(map->GetAcceleratorForCommand(IDC_SHOW_DOWNLOADS)->modifiers(), ui::EF_COMMAND_DOWN | ui::EF_SHIFT_DOWN);
    CHECK_EQ(map->GetAcceleratorForCommand(IDC_SHOW_DOWNLOADS)->key_code(), ui::VKEY_J);
    CHECK_EQ(map->GetAcceleratorForCommand(crescent::kCopyCleanURLCommand)->modifiers(), ui::EF_COMMAND_DOWN | ui::EF_SHIFT_DOWN);
    CHECK_EQ(map->GetAcceleratorForCommand(crescent::kCopyMarkdownLinkCommand)->key_code(), ui::VKEY_C);
    CHECK_EQ(map->GetAcceleratorForCommand(crescent::kCopyMarkdownLinkCommand)->modifiers(), ui::EF_COMMAND_DOWN | ui::EF_SHIFT_DOWN | ui::EF_ALT_DOWN);
    CHECK_EQ(map->GetAcceleratorForCommand(crescent::kCopyQuoteCommand)->modifiers(), ui::EF_COMMAND_DOWN | ui::EF_SHIFT_DOWN | ui::EF_CONTROL_DOWN);
    int plain_s = 0, shifted_s = 0;
    for (auto it = map->begin(); it != map->end(); ++it) {
      if (it->second.key_code() != ui::VKEY_S) continue;
      if (it->second.modifiers() == ui::EF_COMMAND_DOWN) ++plain_s;
      if (it->second.modifiers() == (ui::EF_COMMAND_DOWN | ui::EF_SHIFT_DOWN)) ++shifted_s;
    }
    CHECK_EQ(plain_s, 1);
    CHECK_EQ(shifted_s, 1);
    CHECK_EQ(map->GetAcceleratorForCommand(IDC_WINDOW_PIN_TAB)->key_code(), ui::VKEY_D);
    // Cmd+T / Cmd+L open the command bar; IDC_NEW_TAB / IDC_FOCUS_LOCATION
    // stay available to the "+" buttons and remaps, without a default key.
    CHECK_EQ(map->GetAcceleratorForCommand(crescent::kCommandBarCommand)->key_code(), ui::VKEY_T);
    CHECK_EQ(map->GetAcceleratorForCommand(crescent::kCommandBarCommand)->modifiers(), ui::EF_COMMAND_DOWN);
    CHECK_EQ(map->GetAcceleratorForCommand(crescent::kCommandBarCurrentURLCommand)->key_code(), ui::VKEY_L);
    CHECK_EQ(map->GetAcceleratorForCommand(crescent::kCommandBarCurrentURLCommand)->modifiers(), ui::EF_COMMAND_DOWN);
    CHECK(!map->GetAcceleratorForCommand(IDC_NEW_TAB));
    CHECK(!map->GetAcceleratorForCommand(IDC_FOCUS_LOCATION));
    CHECK(crescent::IsKeyboardParityCommand(crescent::kCommandBarCommand));
    CHECK(crescent::IsKeyboardParityCommand(crescent::kCommandBarCurrentURLCommand));
    std::cout << "COMMAND_BAR_SHORTCUT_MAPPING_PASS\n";
    AcceleratorsCocoa::CreateForPWA(true);
    CHECK(!map->GetAcceleratorForCommand(crescent::kToggleSidebarCommand));
    verify(IDC_SAVE_PAGE, ui::EF_COMMAND_DOWN);
    AcceleratorsCocoa::CreateForPWA(false);
    verify(crescent::kToggleSidebarCommand, ui::EF_COMMAND_DOWN);
    verify(IDC_SAVE_PAGE, ui::EF_COMMAND_DOWN | ui::EF_SHIFT_DOWN);
    std::cout << "SIDEBAR_SHORTCUT_MAPPING_PASS\nCLEAR_TODAY_ORCHESTRATION_PASS\n";
  }
}
