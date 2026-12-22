// Copyright 2026 Crescent Authors. MIT License.
// The command registry against the browser (issue #282): numbers and string ids go both ways, Settings' catalog takes its names from the registry, every
// default key reads with the shortcut parser (and Settings takes the macOS ones, but for the system's own), priorities are the ones the browser uses today, and
// the shipped keybindings.reference.toml is current. The accelerator tables take their keys from the registry (crescent/default_keys.h): this links the
// browser's own GetAcceleratorList(), AcceleratorsCocoa, main menu builder (main_menu_builder.mm) and shortcut lookup (global_keyboard_shortcuts_mac.mm), checks
// the menus it builds for a browser window and a web app's, presses keys, gives a menu item a key as System Settings does, and moves a key in a menu by the file
// and by Settings. Nothing is shown on screen; no user browser data.
//
// Two things those files ask the rest of the browser for are answered here (below). app_controller_mac.mm cannot be linked (it needs most of the browser): what
// it asks about a key with no window is checked here, and tests/command_registry_defaults_test.py checks that it asks.
#import <Carbon/Carbon.h>
#import <Cocoa/Cocoa.h>

#include <algorithm>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "base/at_exit.h"
#include "base/base_paths.h"
#include "base/check.h"
#include "base/containers/span.h"
#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/i18n/icu_util.h"
#include "base/logging.h"
#include "base/path_service.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "chrome/app/chrome_command_ids.h"
#include "chrome/browser/global_keyboard_shortcuts_mac.h"
#include "chrome/browser/ui/accelerator_table.h"
#include "chrome/browser/ui/cocoa/accelerators_cocoa.h"
#include "chrome/browser/ui/cocoa/main_menu_builder.h"
#include "chrome/grit/branded_strings.h"
#include "chrome/grit/generated_resources.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/testing_pref_service.h"
#include "crescent/command_registry.h"
#include "crescent/default_keys.h"
#include "crescent/settings_shortcut_catalog.h"
#include "crescent/settings_shortcuts.h"
#include "crescent/shortcut_menus_mac.h"
#include "crescent/sidebar_commands.h"
#include "ui/base/accelerators/platform_accelerator_cocoa.h"
#include "ui/base/resource/resource_bundle.h"
#include "ui/base/resource/resource_scale_factor.h"
#include "ui/events/keycodes/keyboard_code_conversion_mac.h"
#include <native/core/config/command_registry.h>

// The menu builder asks ui_features.cc, which would bring in most of the browser, for the name of the bookmark manager's item.
namespace features {
bool IsMenuSimplificationEnabled() {
  return false;
}
}  // namespace features

// The shortcut lookup asks settings_platform_mac.mm for a custom key. This is its answer without a browser window: none.
namespace crescent {
ShortcutResolution ResolveMacShortcut(NSEvent* event, int default_command) {
  return {false, default_command == NO_COMMAND ? std::nullopt : std::make_optional(default_command)};
}
}  // namespace crescent

namespace {

namespace config = crescent::config;

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::cerr << "FAIL " << what << "\n";
  }
}

// A registry chord as the shortcut parser spells it.
std::u16string ParserText(std::string_view chord, bool mac) {
  std::string text(chord);
  base::ReplaceSubstringsAfterOffset(&text, 0, "Mod", mac ? "Cmd" : "Ctrl");
  base::ReplaceSubstringsAfterOffset(&text, 0, "BracketLeft", "LeftBracket");
  base::ReplaceSubstringsAfterOffset(&text, 0, "BracketRight", "RightBracket");
  return base::UTF8ToUTF16(text);
}

// The macOS defaults a person cannot assign in Settings today: the system's own keys. Which keys Settings takes is compiled for one system, and this smoke is
// built on a Mac, so it cannot ask about the Linux and Windows keys.
bool RecorderRefuses(std::string_view chord) {
  return chord == "Mod+Q" || chord == "Mod+M" || chord == "Fn+F";
}

void Numbers() {
  Check(std::size(crescent::kRegisteredCommands) == config::Commands().size(), "both sides read every line of the table");
  std::set<int> numbers;
  std::set<std::string_view> ids;
  for (size_t i = 0; i < std::size(crescent::kRegisteredCommands) && i < config::Commands().size(); ++i) {
    const auto& command = base::span(crescent::kRegisteredCommands)[i];
    const config::CommandInfo& info = config::Commands()[i];
    const std::string name(command.id);
    Check(command.id == info.id && command.label == base::UTF8ToUTF16(info.description), name + ": same id and label on both sides");
    Check(ids.insert(command.id).second, name + ": the id is used once");
    Check(info.is_action == (command.number == 0), name + ": only an action has no number");
    if (info.is_action) {
      Check(!crescent::CommandNumber(command.id), name + ": an action has no number to look up");
      continue;
    }
    Check(numbers.insert(command.number).second, name + ": no other command has its number");
    Check(crescent::CommandStringId(command.number) == command.id, name + ": number to id");
    Check(crescent::CommandNumber(command.id) == command.number, name + ": id to number");
  }
  for (const auto& alias : crescent::kCommandAliases) {
    Check(!numbers.contains(alias.number), "an alias is not also a registered number");
    Check(crescent::CommandStringId(alias.number) == alias.id && crescent::CommandNumber(alias.id), "an alias names a registered command");
  }
  Check(!crescent::CommandStringId(0) && !crescent::CommandStringId(-1) && !crescent::CommandStringId(IDC_COPY), "no id for what is not registered");
  Check(!crescent::CommandNumber("tab.nothing") && !crescent::CommandNumber("") && !crescent::CommandNumber("split.add_left"), "no number for what has none");
  // Saved overrides are keyed by these numbers (crescent.shortcut_overrides): a few pinned pairs, so an id cannot move to another command unnoticed.
  Check(crescent::CommandNumber("command_bar.open") == crescent::kCommandBarCommand, "command_bar.open");
  Check(crescent::CommandNumber("tab.archive") == IDC_CLOSE_TAB, "tab.archive");
  Check(crescent::CommandNumber("tab.toggle_pin") == IDC_WINDOW_PIN_TAB, "tab.toggle_pin");
  Check(crescent::CommandNumber("space.next") == crescent::kNextSpaceCommand, "space.next");
  Check(crescent::CommandNumber("split.close_pane") == crescent::kCloseSplitPaneCommand, "split.close_pane");
  Check(crescent::CommandNumber("url.copy_markdown") == crescent::kCopyMarkdownLinkCommand, "url.copy_markdown");
}

void Catalog() {
  std::set<int> numbers;
  for (const auto& entry : crescent::kSettingsShortcutCommands) {
    const std::string name(entry.name);
    Check(!name.empty() && numbers.insert(entry.id).second, name + ": listed once");
    Check(crescent::CommandStringId(entry.id) == entry.name && crescent::CommandNumber(entry.name) == entry.id, name + ": the catalog entry's id");
    const config::CommandInfo* info = config::FindCommand(entry.name);
    Check(info && entry.label == base::UTF8ToUTF16(info->description), name + ": the label is the registry's");
  }
  Check(std::size(crescent::kSettingsShortcutCommands) == 75, "Settings lists the 73 commands of before, and SuperBoost's two");
}

void Keys() {
  for (const config::CommandInfo& info : config::Commands()) {
    const std::pair<std::string_view, bool> systems[] = {{info.macos, true}, {info.linux_keys, false}, {info.windows, false}};
    for (const auto& [chords, mac] : systems) {
      for (std::string_view chord : config::SplitChords(chords)) {
        const std::string name = std::string(info.id) + " " + std::string(chord);
        const auto keys = crescent::ParseShortcutKeys(ParserText(chord, mac));
        Check(keys.has_value(), name + ": the parser reads it");
        if (mac) Check(crescent::ParseShortcut(ParserText(chord, mac)).has_value() != RecorderRefuses(chord), name + ": assignable in Settings as expected");
      }
    }
  }
}

ui::Accelerator Key(const char* chord) {
  const auto parsed = config::ParseKeyChord(chord, config::Os::kMac);
  CHECK(parsed.chord) << chord;
  return *crescent::AcceleratorForChord(*parsed.chord);
}

// A menu item with a key, as Chromium's menu builder and its hidden shortcuts write one.
NSMenuItem* ItemWithKey(int command, const ui::Accelerator* key) {
  KeyEquivalentAndModifierMask* native = key ? ui::GetKeyEquivalentAndModifierMaskFromAccelerator(*key) : nil;
  // AppKit takes Fn only on an item with a system action, which the Full Screen item has.
  NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:@"item" action:command == IDC_FULLSCREEN ? @selector(toggleFullScreen:) : nil
                                         keyEquivalent:native ? native.keyEquivalent : @""];
  item.keyEquivalentModifierMask = native ? native.modifierMask : 0;
  item.tag = command;
  return item;
}

void MenuKeys() {
  // Not commands of their own: text editing, Hide, the web app window's Settings item and a command only Google's build has.
  const std::set<int> left_out = {IDC_COPY,
                                  IDC_CUT,
                                  IDC_PASTE,
                                  IDC_CONTENT_CONTEXT_UNDO,
                                  IDC_CONTENT_CONTEXT_REDO,
                                  IDC_CONTENT_CONTEXT_CUT,
                                  IDC_CONTENT_CONTEXT_COPY,
                                  IDC_CONTENT_CONTEXT_PASTE,
                                  IDC_CONTENT_CONTEXT_PASTE_AND_MATCH_STYLE,
                                  IDC_CONTENT_CONTEXT_SELECTALL,
                                  IDC_HIDE_APP,
                                  IDC_WEB_APP_SETTINGS,
                                  IDC_FEEDBACK};
  auto* map = AcceleratorsCocoa::GetInstance();
  int compared = 0;
  for (auto it = map->begin(); it != map->end(); ++it) {
    const auto id = crescent::CommandStringId(it->first);
    if (!id) {
      Check(left_out.contains(it->first), "command " + std::to_string(it->first) + " has a menu key and no id");
      continue;
    }
    const config::CommandInfo* info = config::FindCommand(*id);
    const auto chords = info ? config::SplitChords(info->macos) : std::vector<std::string_view>();
    const auto first = chords.empty() ? std::nullopt : crescent::ParseShortcutKeys(ParserText(chords.front(), true));
    Check(first && *first == it->second,
          std::string(*id) + ": the menu key is the first macOS key (menu: " + base::UTF16ToUTF8(crescent::FormatShortcut(it->second)) + ")");
    ++compared;
  }
  Check(compared >= 40, "the menu map was compared");

  // Exactly the commands default_keys.h names have a menu key.
  std::set<std::string_view> shown;
  for (auto it = map->begin(); it != map->end(); ++it)
    if (const auto id = crescent::CommandStringId(it->first)) shown.insert(*id);
  Check(shown == std::set<std::string_view>(std::begin(crescent::kMacMenuKeyCommands), std::end(crescent::kMacMenuKeyCommands)),
        "the menu map has the listed commands and no other");

  // A web app's menus have no sidebar.
  const auto key_of = [&](int command) -> std::optional<ui::Accelerator> {
    const ui::Accelerator* key = map->GetAcceleratorForCommand(command);
    return key ? std::optional<ui::Accelerator>(*key) : std::nullopt;
  };
  AcceleratorsCocoa::CreateForPWA(true);
  Check(key_of(IDC_CLOSE_WINDOW) == Key("Mod+W") && key_of(IDC_SAVE_PAGE) == Key("Mod+S") && !key_of(crescent::kToggleSidebarCommand), "a web app's menus");
  AcceleratorsCocoa::CreateForPWA(false);
  Check(key_of(IDC_CLOSE_WINDOW) == Key("Mod+Shift+W") && key_of(IDC_SAVE_PAGE) == Key("Mod+Shift+S") &&
            key_of(crescent::kToggleSidebarCommand) == Key("Mod+S"),
        "and back");
}

// A key as (command, key code, modifiers), to compare sets of them.
using Bound = std::set<std::tuple<std::string_view, int, int>>;

void Add(Bound& keys, int command, const ui::Accelerator& key) {
  if (const auto id = crescent::CommandStringId(command)) keys.emplace(*id, key.key_code(), key.modifiers());
}

// The registry's keys of one system, read by the file's parser.
Bound Listed(config::Os os) {
  Bound keys;
  for (const config::CommandInfo& info : config::Commands()) {
    const std::string_view chords = os == config::Os::kMac ? info.macos : os == config::Os::kLinux ? info.linux_keys : info.windows;
    for (std::string_view chord : config::SplitChords(chords)) {
      const auto parsed = config::ParseKeyChord(chord, os);
      const auto key = parsed.chord ? crescent::AcceleratorForChord(*parsed.chord) : std::nullopt;
      Check(key.has_value(), std::string(info.id) + " " + std::string(chord) + ": a key the browser has");
      if (key) keys.emplace(info.id, key->key_code(), key->modifiers());
    }
  }
  return keys;
}

// Every name a chord can have is the key the shortcut parser means by it.
void KeyNames() {
  for (const std::string& name : config::KeyNames()) {
    const std::string chord = "Mod+Shift+" + name;
    const auto parsed = config::ParseKeyChord(chord, config::Os::kMac);
    const auto ours = parsed.chord ? crescent::AcceleratorForChord(*parsed.chord) : std::nullopt;
    const auto theirs = crescent::ParseShortcutKeys(ParserText(chord, true));
    // macOS has no key past F20: keybindings.toml refuses F21 to F24 there, while Settings' parser, which reads saved text on every system, knows them.
    if (name.size() == 3 && name[0] == 'F' && name > "F20") {
      Check(!parsed.chord && theirs.has_value(), chord + ": refused by the file on macOS, read by Settings");
      continue;
    }
    Check(ours.has_value() && ours == theirs, chord + ": one key for both readers");
  }
}

// A key press, as AppKit makes one.
NSEvent* Press(NSString* characters, unsigned short code, NSEventModifierFlags mask) {
  return [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:mask timestamp:0 windowNumber:0 context:nil
                        characters:characters charactersIgnoringModifiers:characters isARepeat:NO keyCode:code];
}

// macOS's tables together, as the browser makes them, are the registry's macOS keys.
void MacTables() {
  Bound found;
  for (const AcceleratorMapping& row : GetAcceleratorList()) {
    Add(found, row.command_id, ui::Accelerator(row.keycode, row.modifiers));
    Check(row.modifiers == 0, "GetAcceleratorList() holds macOS's keys with no modifier only");
  }
  auto* map = AcceleratorsCocoa::GetInstance();
  for (auto it = map->begin(); it != map->end(); ++it) Add(found, it->first, it->second);

  const std::vector<KeyboardShortcutData>& hidden = GetShortcutsNotPresentInMainMenu();
  const std::set<int> number_pad = {kVK_ANSI_Keypad1, kVK_ANSI_Keypad2, kVK_ANSI_Keypad3, kVK_ANSI_Keypad4, kVK_ANSI_Keypad5,
                                    kVK_ANSI_Keypad6, kVK_ANSI_Keypad7, kVK_ANSI_Keypad8, kVK_ANSI_Keypad9};
  size_t kept = 0;
  for (const KeyboardShortcutData& row : hidden) {
    const int modifiers = (row.command_key ? ui::EF_COMMAND_DOWN : 0) | (row.shift_key ? ui::EF_SHIFT_DOWN : 0) |
                          (row.cntrl_key ? ui::EF_CONTROL_DOWN : 0) | (row.opt_key ? ui::EF_ALT_DOWN : 0);
    if (number_pad.contains(row.vkey_code)) {
      ++kept;
      continue;
    }
    Add(found, row.chrome_command, ui::Accelerator(ui::KeyboardCodeFromKeyCode(row.vkey_code), modifiers));
    Check(!(row.command_key && !row.shift_key && !row.cntrl_key && !row.opt_key && (row.vkey_code == kVK_LeftArrow || row.vkey_code == kVK_RightArrow)),
          "Cmd+Left and Cmd+Right wait for the page");
  }
  Check(kept == number_pad.size(), "the number pad's rows, which the registry says nothing about, stay");
  const auto space_next = std::ranges::find_if(hidden, [](const KeyboardShortcutData& row) {
    return row.command_key && row.opt_key && !row.shift_key && !row.cntrl_key && row.vkey_code == kVK_RightArrow;
  });
  Check(space_next != hidden.end() && space_next->chrome_command == crescent::kNextSpaceCommand, "Option+Command+Right is Next Space");

  // The keys a page gets first.
  const NSEventModifierFlags arrow = NSEventModifierFlagCommand | NSEventModifierFlagNumericPad | NSEventModifierFlagFunction;
  const std::pair<unsigned short, unichar> delayed[] = {{kVK_LeftArrow, NSLeftArrowFunctionKey}, {kVK_RightArrow, NSRightArrowFunctionKey}};
  for (const auto& [code, character] : delayed) {
    const int command = DelayedWebContentsCommandForKeyEvent(Press([NSString stringWithCharacters:&character length:1], code, arrow));
    Add(found, command, ui::Accelerator(ui::KeyboardCodeFromKeyCode(code), ui::EF_COMMAND_DOWN));
  }
  for (const crescent::MenuAnswersKey& menu : crescent::kMacKeysTheMenuAnswers) {
    const auto number = crescent::CommandNumber(menu.id);
    const auto parsed = config::ParseKeyChord(menu.chord, config::Os::kMac);
    CHECK(number && parsed.chord);
    Add(found, *number, *crescent::AcceleratorForChord(*parsed.chord));
  }
  Bound listed = Listed(config::Os::kMac);
  // The hidden table also has the fallback keys, which are not default keys of their commands.
  for (const config::MacFallbackKey& fallback : config::MacFallbackKeys()) {
    const auto number = crescent::CommandNumber(fallback.id);
    CHECK(number);
    Add(listed, *number, Key(std::string(fallback.chord).c_str()));
  }
  for (const auto& [id, code, modifiers] : listed)
    Check(found.contains({id, code, modifiers}), std::string(id) + ": a macOS key no table has");
  for (const auto& [id, code, modifiers] : found)
    Check(listed.contains({id, code, modifiers}), std::string(id) + ": a table has a key the registry does not");

  Check(crescent::DefaultKeysFor(crescent::kCommandBarCommand).front() == Key("Mod+T"), "the Command Bar shows Cmd+T");
  Check(crescent::DefaultKeysFor(crescent::kSplitRightCommandBarCommand).front() == Key("Mod+Shift+E"), "Split Right shows Shift+Cmd+E");
}

// The other systems' table, from rows like Chromium's.
void OtherTables() {
  for (const config::Os os : {config::Os::kLinux, config::Os::kWindows}) {
    std::vector<AcceleratorMapping> table = {{ui::VKEY_T, ui::EF_CONTROL_DOWN, IDC_NEW_TAB},
                                             {ui::VKEY_NUMPAD9, ui::EF_CONTROL_DOWN, IDC_SELECT_LAST_TAB},
                                             {ui::VKEY_ESCAPE, ui::EF_NONE, IDC_CLOSE_FIND_OR_STOP}};
    crescent::UseRegistryAccelerators(table, os);
    Bound found;
    int new_tab = 0, kept = 0;
    for (const AcceleratorMapping& row : table) {
      if (row.keycode == ui::VKEY_NUMPAD9 || row.command_id == IDC_CLOSE_FIND_OR_STOP) {
        ++kept;
        continue;
      }
      new_tab += row.command_id == IDC_NEW_TAB;
      Add(found, row.command_id, ui::Accelerator(row.keycode, row.modifiers));
      Check(os != config::Os::kWindows || (row.modifiers & (ui::EF_CONTROL_DOWN | ui::EF_ALT_DOWN)) != (ui::EF_CONTROL_DOWN | ui::EF_ALT_DOWN),
            "no Ctrl+Alt on Windows");
    }
    Check(found == Listed(os) && new_tab == 0 && kept == 2, "the table holds the registry's keys and the rows it says nothing about");
    const auto last = std::ranges::find(table, IDC_SELECT_LAST_TAB, &AcceleratorMapping::command_id);
    Check(last != table.end() && last->keycode == ui::VKEY_9, "a command's own key comes before the number pad's");
  }
}

// A key moved by keybindings.toml or by Settings: the menu item follows, as before the registry filled the menus.
void MovedKeys() {
  TestingPrefServiceSimple prefs;
  prefs.registry()->RegisterDictionaryPref(crescent::kShortcutOverrides);
  auto* map = AcceleratorsCocoa::GetInstance();
  NSMenu* menu = [[NSMenu alloc] initWithTitle:@"main"];
  // Native key equivalents, as the browser's menus start: SetMenuItemShortcut would remember an empty key as the one to put back.
  const auto item = [&](int command) {
    const ui::Accelerator* key = map->GetAcceleratorForCommand(command);
    CHECK(key);
    NSMenuItem* entry = ItemWithKey(command, key);
    [menu addItem:entry];
    return entry;
  };
  NSMenuItem* open = item(crescent::kCommandBarCommand);
  NSMenuItem* sidebar = item(crescent::kToggleSidebarCommand);
  const auto shows = [](NSMenuItem* entry, const char* chord) { return crescent::MenuItemAccelerator(entry) == Key(chord); };
  const auto apply = [&] {
    crescent::RestoreShortcutMenu(menu);
    crescent::ApplyShortcutMenu(menu, crescent::ReadShortcutOverrides(&prefs).value_or(std::vector<crescent::ShortcutOverride>()),
                                crescent::ActiveFileKeymap());
  };
  Check(shows(open, "Mod+T") && shows(sidebar, "Mod+S"), "the menus start with the registry's keys");

  const config::KeybindingsResolved resolved =
      config::ResolveKeybindings("[all]\n\"Mod+Shift+F\" = \"command_bar.open\"\n\"Mod+T\" = \"\"\n", config::Os::kMac, {});
  Check(resolved.warnings.empty(), "the smoke's own file reads cleanly");
  crescent::SetFileKeymap(crescent::BuildFileKeymap(resolved));
  apply();
  Check(shows(open, "Mod+Shift+F") && shows(sidebar, "Mod+S"), "the menu shows the file's key");
  const auto off = crescent::ResolveBoundShortcut(&prefs, Key("Mod+T"), crescent::kCommandBarCommand);
  Check(off.customized && !off.command, "the key the file turned off runs nothing");
  Check(crescent::ResolveBoundShortcut(&prefs, Key("Mod+Shift+F"), std::nullopt).command == crescent::kCommandBarCommand, "and the new one runs it");

  crescent::SetShortcutOverrideForTesting(&prefs, crescent::kToggleSidebarCommand, Key("Mod+Shift+U"), crescent::ShortcutPriority::kBrowser);
  apply();
  Check(shows(sidebar, "Mod+Shift+U") && shows(open, "Mod+Shift+F"), "the menu follows Settings");
  Check(crescent::ResolveBoundShortcut(&prefs, Key("Mod+Shift+U"), std::nullopt).command == crescent::kToggleSidebarCommand, "and the key runs");

  prefs.ClearPref(crescent::kShortcutOverrides);
  crescent::SetFileKeymap(crescent::BuildFileKeymap(config::ResolveKeybindings("", config::Os::kMac, {})));
  apply();
  Check(shows(open, "Mod+T") && shows(sidebar, "Mod+S"), "and the registry's keys come back");
}

// The main menu as the browser builds it, for a browser window or for a web app's.
NSMenu* MainMenu(bool web_app) {
  return chrome::BuildMainMenu(NSApp, nil, u"Crescent", web_app, /*is_rtl=*/false);
}

// Every item of a menu and its submenus, in the menus' order, without the separators.
void ItemsOf(NSMenu* menu, std::vector<NSMenuItem*>& items) {
  for (NSMenuItem* item in menu.itemArray) {
    if (item.separatorItem) continue;
    if (item.submenu) {
      ItemsOf(item.submenu, items);
    } else {
      items.push_back(item);
    }
  }
}

NSMenuItem* ItemOf(NSMenu* menu, int command) {
  std::vector<NSMenuItem*> items;
  ItemsOf(menu, items);
  for (NSMenuItem* item : items)
    if (item.tag == command) return item;
  return nil;
}

// Each item with a command of the registry shows that command's first key, or none, and the items that should be there are.
void RealMenus() {
  // The commands with a menu key that a web app's menus have: it has no tabs, sidebar, bookmarks or Help menu.
  const std::set<std::string_view> in_a_web_app = {
      "app.quit", "window.new", "window.close", "window.minimize", "window.toggle_fullscreen", "window.toggle_fullscreen_toolbar",
      "page.save_as", "capture.select_area", "page.print", "url.copy_clean", "url.copy_markdown", "url.copy_quote", "address_bar.search",
      "page.find", "page.find_next", "page.find_previous", "sidebar.toggle_collapse", "page.stop", "page.reload", "page.reload_bypassing_cache",
      "zoom.in", "zoom.out", "zoom.reset", "page.view_source", "devtools.open", "devtools.open_console", "devtools.inspect",
      "page.back", "page.forward"};
  // A browser window's have them all. Email Page Address's item is the Share menu's, which asks for the key as it opens.
  std::set<std::string_view> in_a_browser(std::begin(crescent::kMacMenuKeyCommands), std::end(crescent::kMacMenuKeyCommands));
  in_a_browser.erase("url.email");

  // The browser window last: its menu keys are what the checks after this one read.
  for (const bool web_app : {true, false}) {
    const std::string where = web_app ? " in a web app's menus" : " in the menus";
    std::vector<NSMenuItem*> items;
    ItemsOf(MainMenu(web_app), items);
    std::set<std::string_view> found;
    for (NSMenuItem* item : items) {
      const auto id = crescent::CommandStringId(static_cast<int>(item.tag));
      if (!id) continue;
      // A web app's menus have no sidebar: Close Window takes Close Tab's key and Save Page As the sidebar's.
      std::string_view keys_of = *id;
      if (web_app && *id == "window.close") keys_of = "tab.archive";
      if (web_app && *id == "page.save_as") keys_of = "sidebar.toggle";
      const config::CommandInfo* info = config::FindCommand(keys_of);
      CHECK(info);
      const auto chords = config::SplitChords(info->macos);
      if (chords.empty()) {
        Check(item.keyEquivalent.length == 0, std::string(*id) + ": its item has no key" + where);
        continue;
      }
      Check(crescent::MenuItemAccelerator(item) == Key(std::string(chords.front()).c_str()),
            std::string(*id) + ": shows " + std::string(chords.front()) + where);
      if (std::ranges::find(crescent::kMacMenuKeyCommands, *id) != std::end(crescent::kMacMenuKeyCommands)) found.insert(*id);
    }
    const std::set<std::string_view>& expected = web_app ? in_a_web_app : in_a_browser;
    for (std::string_view id : expected) Check(found.contains(id), std::string(id) + ": has an item" + where);
    for (std::string_view id : found) Check(expected.contains(id), std::string(id) + ": an item nothing expects" + where);
  }
  NSMenuItem* area = ItemOf(NSApp.mainMenu, IDC_SHARING_HUB_SCREENSHOT);
  Check([area.keyEquivalent isEqualToString:@"2"] && area.keyEquivalentModifierMask == (NSEventModifierFlagCommand | NSEventModifierFlagShift),
        "Capture Area is written Shift+Cmd+2");
}

// The number of a command's menu item: Help's has its own.
int MenuNumber(std::string_view id) {
  for (const auto& alias : crescent::kCommandAliases)
    if (alias.id == id) return alias.number;
  const auto number = crescent::CommandNumber(id);
  CHECK(number) << id;
  return *number;
}

// The key any other place shows (the toolbar's app menu, tooltips) is the menu bar's.
void ShownKeys() {
  ui::Accelerator shown;
  for (std::string_view id : crescent::kMacMenuKeyCommands) {
    const config::CommandInfo* info = config::FindCommand(id);
    Check(info && GetDefaultMacAcceleratorForCommandId(MenuNumber(id), &shown) &&
              shown == Key(std::string(config::SplitChords(info->macos).front()).c_str()),
          std::string(id) + ": one shown key");
  }
  Check(GetDefaultMacAcceleratorForCommandId(IDC_SHOW_DOWNLOADS, &shown) && shown == Key("Mod+Shift+J"),
        "Downloads shows Shift+Cmd+J, not its second key");
  Check(GetDefaultMacAcceleratorForCommandId(crescent::kNextSpaceCommand, &shown) && shown == Key("Mod+Alt+Right"),
        "a command without a menu key shows its hidden one");
}

// What the browser's shortcut lookup makes of a key press: the command, and whether the menu is to run it.
bool Runs(NSEvent* event, int command, bool by_the_menu) {
  const CommandForKeyEventResult result = CommandForKeyEvent(event);
  if (result.chrome_command == command && result.from_main_menu == by_the_menu) return true;
  std::cerr << "  the key runs " << result.chrome_command << (result.from_main_menu ? " by the menu" : "") << "\n";
  return false;
}

void PressedKeys() {
  const NSEventModifierFlags cmd = NSEventModifierFlagCommand;
  const NSEventModifierFlags cmd_shift = cmd | NSEventModifierFlagShift;
  NSEvent* const copy_key = Press(@"C", kVK_ANSI_C, cmd_shift);
  NSEvent* const area_key = Press(@"@", kVK_ANSI_2, cmd_shift);
  NSEvent* const extensions_key = Press(@"e", kVK_ANSI_E, cmd);

  NSMenu* menu = MainMenu(false);
  Check(Runs(copy_key, crescent::kCopyCleanURLCommand, true), "Shift+Cmd+C copies the clean URL");
  NSMenuItem* copy = ItemOf(menu, crescent::kCopyCleanURLCommand);
  copy.menu.autoenablesItems = NO;
  copy.enabled = NO;
  Check(Runs(copy_key, IDC_DEV_TOOLS_INSPECT, false), "Shift+Cmd+C inspects while Copy Clean URL is greyed");
  copy.enabled = YES;
  Check(Runs(extensions_key, IDC_MANAGE_EXTENSIONS, false), "Cmd+E opens Extensions");
  Check(Runs(area_key, IDC_SHARING_HUB_SCREENSHOT, false), "Shift+Cmd+2 captures an area");
  Check(Runs(Press(@"J", kVK_ANSI_J, cmd_shift), IDC_SHOW_DOWNLOADS, true), "Shift+Cmd+J opens Downloads");
  Check(Runs(Press(@"l", kVK_ANSI_L, cmd | NSEventModifierFlagOption), IDC_SHOW_DOWNLOADS, false), "and so does Option+Command+L");
  Check(Runs(Press(@"1", kVK_ANSI_1, cmd), IDC_SELECT_TAB_0, false), "Cmd+1 selects the first tab");

  // A web app's menus have no Extensions item; both keys work there as well.
  MainMenu(true);
  Check(Runs(extensions_key, IDC_MANAGE_EXTENSIONS, false), "Cmd+E opens Extensions from a web app");
  Check(Runs(area_key, IDC_SHARING_HUB_SCREENSHOT, false), "Shift+Cmd+2 captures an area in a web app");

  // With no browser window AppKit fires the item at AppController, which refuses the shown key and takes anything else.
  menu = MainMenu(false);
  NSMenuItem* extensions = ItemOf(menu, IDC_MANAGE_EXTENSIONS);
  Check(crescent::IsShownOnlyKeyPress(extensions, extensions_key), "Cmd+E reaches Extensions' item only to show");
  Check(!crescent::IsShownOnlyKeyPress(extensions, Press(@"\r", kVK_Return, 0)), "Return on the highlighted item opens Extensions");
  Check(!crescent::IsShownOnlyKeyPress(extensions, nil), "and so does a click");
  Check(!crescent::IsShownOnlyKeyPress(ItemOf(menu, IDC_SHOW_HISTORY), Press(@"y", kVK_ANSI_Y, cmd)), "another command's menu key runs it");
}

// Keys given in System Settings > Keyboard > App Shortcuts. AppKit reads them from NSUserKeyEquivalents, by an item's title, once: so they are set before there
// is any item, in memory only and in place of this computer's, for titles that only SystemSettingsKeys() gives an item.
NSString* const kGivenCmd1 = @"smoke: given Cmd+1";
NSString* const kGivenCmd9 = @"smoke: given Cmd+9";
NSString* const kGivenCmdE = @"smoke: given Cmd+E";

void SetSystemSettingsKeys() {
  [NSUserDefaults.standardUserDefaults setVolatileDomain:@{@"NSUserKeyEquivalents" : @{kGivenCmd1 : @"@1", kGivenCmd9 : @"@9", kGivenCmdE : @"@e"}}
                                                 forName:NSArgumentDomain];
}

// A key the person gave an item runs that item, whether or not the item only shows its default key.
void SystemSettingsKeys() {
  const NSEventModifierFlags cmd = NSEventModifierFlagCommand;
  NSEvent* const one = Press(@"1", kVK_ANSI_1, cmd);
  NSEvent* const extensions_key = Press(@"e", kVK_ANSI_E, cmd);

  NSMenu* menu = MainMenu(false);
  NSMenuItem* extensions = ItemOf(menu, IDC_MANAGE_EXTENSIONS);
  NSMenuItem* area = ItemOf(menu, IDC_SHARING_HUB_SCREENSHOT);
  extensions.title = kGivenCmd1;
  area.title = kGivenCmd9;
  // As for an item that has its key when the browser writes the shifted digits.
  crescent::ShowDigitsInMenu(menu);
  Check([extensions.keyEquivalent isEqualToString:@"1"] && [area.keyEquivalent isEqualToString:@"9"] && area.keyEquivalentModifierMask == cmd,
        "AppKit puts the given keys on the items, and Capture Area keeps its own");
  // With a window.
  Check(Runs(one, IDC_MANAGE_EXTENSIONS, true), "Cmd+1 given to Extensions opens Extensions, not the first tab");
  Check(Runs(Press(@"9", kVK_ANSI_9, cmd), IDC_SHARING_HUB_SCREENSHOT, true), "Cmd+9 given to Capture Area captures, not the last tab");
  Check(Runs(extensions_key, IDC_MANAGE_EXTENSIONS, false), "Cmd+E still opens Extensions");
  // With none.
  Check(!crescent::IsShownOnlyKeyPress(extensions, one), "Cmd+1 given to Extensions opens it with no window");

  // The very key the item showed, given by the person.
  extensions.title = kGivenCmdE;
  Check([extensions.userKeyEquivalent isEqualToString:@"e"] && !crescent::IsShownOnlyKeyPress(extensions, extensions_key),
        "Cmd+E given to Extensions opens it with no window");
  Check(Runs(extensions_key, IDC_MANAGE_EXTENSIONS, true), "and through its menu item with a window");

  MainMenu(false);
  Check(Runs(one, IDC_SELECT_TAB_0, false), "with no key given, Cmd+1 selects the first tab");
}

// Shift+Cmd+C in a browser window, with Copy Clean URL enabled or greyed: the browser's own lookup over the menus the file leaves, then what the file and
// Settings make of its answer (the real ResolveMacShortcut needs a window, so that step is asked here).
void FallbackKey() {
  TestingPrefServiceSimple prefs;
  prefs.registry()->RegisterDictionaryPref(crescent::kShortcutOverrides);
  NSEvent* const copy_key = Press(@"C", kVK_ANSI_C, NSEventModifierFlagCommand | NSEventModifierFlagShift);
  const auto runs = [&](const char* file, bool greyed) -> std::optional<int> {
    const config::KeybindingsResolved resolved = config::ResolveKeybindings(file, config::Os::kMac, {});
    Check(resolved.warnings.empty(), std::string("the file reads cleanly: ") + file);
    crescent::SetFileKeymap(crescent::BuildFileKeymap(resolved));
    NSMenu* menu = MainMenu(false);
    crescent::ApplyShortcutMenu(menu, std::vector<crescent::ShortcutOverride>(), crescent::ActiveFileKeymap());
    NSMenuItem* copy = ItemOf(menu, crescent::kCopyCleanURLCommand);
    CHECK(copy);
    copy.menu.autoenablesItems = NO;
    copy.enabled = !greyed;
    const int found = CommandForKeyEvent(copy_key).chrome_command;
    return crescent::ResolveBoundShortcut(&prefs, Key("Mod+Shift+C"), found == NO_COMMAND ? std::nullopt : std::make_optional(found)).command;
  };
  const std::optional<int> copies = crescent::kCopyCleanURLCommand, inspects = IDC_DEV_TOOLS_INSPECT, history = IDC_SHOW_HISTORY;

  Check(runs("", false) == copies && runs("", true) == inspects, "Inspect Element has its key: Shift+Cmd+C copies, and inspects while greyed");
  const char* const cleared = "[all]\n\"Mod+Alt+C\" = \"\"\n";
  Check(runs(cleared, false) == copies, "Inspect Element cleared: Shift+Cmd+C still copies");
  Check(!runs(cleared, true), "Inspect Element cleared: Shift+Cmd+C does nothing while Copy Clean URL is greyed");
  Check(!runs("[all]\n\"Mod+Alt+C\" = \"history.open\"\n", true), "and nothing when Inspect Element's one key went to another command");
  Check(runs("[all]\n\"Mod+Alt+C\" = \"\"\n\"Mod+Alt+G\" = \"devtools.inspect\"\n", true) == inspects, "a key of the file's own keeps the fallback");
  const char* const given = "[all]\n\"Mod+Shift+C\" = \"history.open\"\n";
  Check(runs(given, false) == history && runs(given, true) == history, "the file gave Shift+Cmd+C to another command: no fallback");

  crescent::SetFileKeymap(crescent::BuildFileKeymap(config::ResolveKeybindings("", config::Os::kMac, {})));
  MainMenu(false);
}

void Priorities() {
  for (const auto& command : crescent::kRegisteredCommands) {
    const config::CommandInfo* info = config::FindCommand(command.id);
    if (!info) continue;
    const std::string name(command.id);
    Check((info->priority == config::CommandPriority::kBoth) == crescent::DefaultsToUseBoth(command.number), name + ": Use Both as the browser has it");
    if (crescent::DefaultsToBrowserFirst(command.number)) Check(info->priority == config::CommandPriority::kBrowser, name + ": browser first as the browser has it");
    if (command.number == 0 || (crescent::IsCrescentWindowCommand(command.number) && !crescent::DefaultsToUseBoth(command.number))) {
      Check(info->priority == config::CommandPriority::kBrowser, name + ": Crescent's commands reserve their keys");
    }
  }
}

void ReferenceFile() {
  base::FilePath root;
  CHECK(base::PathService::Get(base::DIR_SRC_TEST_DATA_ROOT, &root));
  std::string shipped;
  Check(base::ReadFileToString(root.AppendASCII("crescent").AppendASCII("defaults").AppendASCII("keybindings.reference.toml"), &shipped),
        "the staged reference file can be read");
  Check(shipped == config::KeybindingsReference(), "keybindings.reference.toml is out of date: run python3 tools/keybindings_reference.py");
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager at_exit;
  base::CommandLine::Init(argc, argv);
  CHECK(base::i18n::InitializeICU());
  @autoreleasepool {
    [NSApplication sharedApplication];
    SetSystemSettingsKeys();
    // The menus' titles are not what is checked: no string pack is loaded, so no warning for each. A few have the browser's name put in them.
    logging::SetMinLogLevel(logging::LOGGING_FATAL);
    ui::ResourceBundle::InitSharedInstanceWithBuffer({}, ui::k100Percent);
    for (const int title : {IDS_ABOUT_MAC, IDS_HIDE_APP_MAC, IDS_EXIT_MAC, IDS_HELP_MAC})
      ui::ResourceBundle::GetSharedInstance().OverrideLocaleStringResource(title, u"$1");
    Numbers();
    Catalog();
    Keys();
    KeyNames();
    MenuKeys();
    MacTables();
    RealMenus();
    ShownKeys();
    PressedKeys();
    SystemSettingsKeys();
    OtherTables();
    MovedKeys();
    FallbackKey();
    Priorities();
    ReferenceFile();
  }
  std::cout << "COMMAND_REGISTRY " << g_checks << " checks, " << g_failures << " failures\n";
  if (g_failures) return 1;
  std::cout << "COMMAND_REGISTRY_PASS\n";
  return 0;
}
