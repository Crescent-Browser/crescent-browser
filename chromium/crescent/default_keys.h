// Copyright 2026 Crescent Authors. MIT License.
// Crescent's default keys in the browser's accelerator tables, from the command registry (issue #282, PR 3). The registry
// (native/core/config/command_registry_table.h) says which keys each command has on each system, and nothing else does. Chromium keeps keys in three tables:
//
//   GetAcceleratorList()                chrome/browser/ui/accelerator_table.cc          every key on Linux and Windows; on macOS the keys with no modifier
//   AcceleratorsCocoa                   chrome/browser/ui/cocoa/accelerators_cocoa.mm   the key a macOS menu item shows
//   GetShortcutsNotPresentInMainMenu()  chrome/browser/global_keyboard_shortcuts_mac.mm the other macOS keys
//
// Each calls one function below once Chromium has filled it. The function takes out Chromium's rows for the registry's commands and puts the registry's in, a
// command's first key first. Chromium's rows for keys the registry does not list (the number pad, media and browser keys, a modifier alone, AltGr) and for
// commands without an id (text editing, Escape, Hide) stay. So do the keys a page gets first (Cmd+Left and Cmd+Right) and the keys the menus write themselves.
// A macOS menu item shows its command's first key, and so does every other place that asks for a command's key; further keys are hidden shortcuts.
// Android's table is not filled from here: its rows stay in the patch to accelerator_table.cc.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "build/build_config.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/events/event_constants.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include <native/core/config/keybindings_map.h>

#ifdef __OBJC__
@class NSEvent;
@class NSMenu;
#endif

namespace crescent {

// The keys that are not letters, digits or function keys, by the names Settings shows.
struct NamedKey { std::u16string_view name; ui::KeyboardCode key; };
inline constexpr NamedKey kNamedKeys[] = {
    {u"Comma", ui::VKEY_OEM_COMMA}, {u"Period", ui::VKEY_OEM_PERIOD},
    {u"Slash", ui::VKEY_OEM_2}, {u"Backslash", ui::VKEY_OEM_5},
    {u"Semicolon", ui::VKEY_OEM_1}, {u"Quote", ui::VKEY_OEM_7},
    {u"Backquote", ui::VKEY_OEM_3}, {u"LeftBracket", ui::VKEY_OEM_4},
    {u"RightBracket", ui::VKEY_OEM_6}, {u"Minus", ui::VKEY_OEM_MINUS},
    {u"Equal", ui::VKEY_OEM_PLUS}, {u"Space", ui::VKEY_SPACE},
    {u"Tab", ui::VKEY_TAB}, {u"Enter", ui::VKEY_RETURN},
    {u"Escape", ui::VKEY_ESCAPE}, {u"Backspace", ui::VKEY_BACK},
    {u"Delete", ui::VKEY_DELETE}, {u"Home", ui::VKEY_HOME},
    {u"End", ui::VKEY_END}, {u"PageUp", ui::VKEY_PRIOR},
    {u"PageDown", ui::VKEY_NEXT}, {u"Left", ui::VKEY_LEFT},
    {u"Right", ui::VKEY_RIGHT}, {u"Up", ui::VKEY_UP}, {u"Down", ui::VKEY_DOWN}};
// The names keybindings.toml and the registry (W3C codes) spell the other way round.
inline constexpr std::pair<std::string_view, std::u16string_view> kRenamedKeys[] = {{"BracketLeft", u"LeftBracket"}, {"BracketRight", u"RightBracket"}};
// A chord's modifiers and the event flags they are.
inline constexpr std::pair<uint8_t, int> kChordModifiers[] = {{config::kKeyCtrl, ui::EF_CONTROL_DOWN}, {config::kKeyAlt, ui::EF_ALT_DOWN},
    {config::kKeyShift, ui::EF_SHIFT_DOWN}, {config::kKeyMeta, ui::EF_COMMAND_DOWN}, {config::kKeyFn, ui::EF_FUNCTION_DOWN}};

// The accelerator of a chord of the file or of the registry; none for a key this system has no code for.
std::optional<ui::Accelerator> AcceleratorForChord(const config::KeyChord& chord);

#if BUILDFLAG(IS_MAC)
inline constexpr config::Os kKeySystem = config::Os::kMac;
#elif BUILDFLAG(IS_WIN)
inline constexpr config::Os kKeySystem = config::Os::kWindows;
#else
inline constexpr config::Os kKeySystem = config::Os::kLinux;
#endif

struct RegistryKey {
  int command;
  ui::Accelerator key;
};
// Every default key of one system, in the registry's order, each command's first key first.
std::vector<RegistryKey> RegistryKeys(config::Os os);
// One command's default keys on this system, the one to show first; empty for none.
std::vector<ui::Accelerator> DefaultKeysFor(int command);
// Whether a row of a Chromium table is the registry's to say: a command with an id, on a key the registry lists.
bool RegistrySpeaksFor(int command, ui::KeyboardCode key, int modifiers);

// ---- GetAcceleratorList() ----

// The registry's keys that belong in it: all of them, but on macOS only those held with nothing (the rest are the menus' and the hidden table's).
std::vector<RegistryKey> SharedTableKeys(config::Os os);

// `Mapping` is Chromium's AcceleratorMapping. The registry's rows go first, so that GetAcceleratorForCommandId answers with a command's first key.
template <typename Mapping>
void UseRegistryAccelerators(std::vector<Mapping>& table, config::Os os = kKeySystem) {
#if !BUILDFLAG(IS_ANDROID) && !BUILDFLAG(IS_CHROMEOS)
  std::erase_if(table, [](const Mapping& row) { return RegistrySpeaksFor(row.command_id, row.keycode, row.modifiers); });
  std::vector<Mapping> ours;
  for (const RegistryKey& entry : SharedTableKeys(os)) ours.push_back({entry.key.key_code(), entry.key.modifiers(), entry.command});
  table.insert(table.begin(), ours.begin(), ours.end());
#endif
}

// ---- macOS ----

// The commands whose first macOS key a menu item shows (AcceleratorsCocoa). Every other macOS key of the registry is a hidden shortcut. A command with a
// macOS key and a menu item with its number goes here (tests/command_registry_defaults_test.py and command_registry_smoke check each item).
inline constexpr std::string_view kMacMenuKeyCommands[] = {
    "command_bar.open", "command_bar.open_current_url",
    "tab.archive", "tab.reopen_closed", "tab.toggle_pin", "tab.cycle_next", "tab.cycle_previous", "tab.search", "today.clear",
    "sidebar.toggle", "sidebar.toggle_collapse",
    "window.new", "window.new_private", "window.new_blank", "window.new_little", "window.close", "window.minimize", "window.toggle_fullscreen", "window.toggle_fullscreen_toolbar",
    "page.back", "page.forward", "page.reload", "page.reload_bypassing_cache", "page.stop", "page.go_home", "address_bar.search", "file.open",
    "page.find", "page.find_next", "page.find_previous", "page.print", "page.print_system_dialog", "page.save_as", "zoom.in", "zoom.out", "zoom.reset",
    "url.copy_clean", "url.copy_markdown", "url.copy_quote", "url.email",
    "capture.select_area", "snapshot.take", "downloads.open", "history.open", "bookmarks.open_manager", "bookmarks_bar.toggle",
    "devtools.open", "devtools.open_console", "devtools.inspect", "page.view_source",
    "app.quit", "browsing_data.clear", "settings.open", "extensions.open", "help.open",
};

// Those of them whose menu item only shows the key: the hidden table goes on running it, as it did while the items showed none (AppKit does not match a
// shifted digit as a menu key, and a web app's menus have no Extensions item). That is so for the shown key alone: a key the person gave the item (System
// Settings > Keyboard > App Shortcuts) runs the item, as in Chromium (IsShownOnlyKey below).
inline constexpr std::string_view kMacMenuOnlyShows[] = {"capture.select_area", "extensions.open"};
bool MacMenuOnlyShowsKey(int command);

// What GetDefaultMacAcceleratorForCommandId asks before the hidden table, so that the toolbar's app menu and tooltips show the same key as the menu bar. `Menu` is
// AcceleratorsCocoa.
template <typename Menu>
bool ShownMenuKey(Menu* menu, int command, ui::Accelerator* accelerator) {
  const ui::Accelerator* key = menu->GetAcceleratorForCommand(command);
  if (key) *accelerator = *key;
  return key != nullptr;
}

// Further macOS keys that a menu answers by itself, so they are not hidden shortcuts: main_menu_builder.mm's second Full Screen item, and AppKit firing the
// Zoom In item ("+") on Cmd+=.
struct MenuAnswersKey {
  std::string_view id;
  std::string_view chord;
};
inline constexpr MenuAnswersKey kMacKeysTheMenuAnswers[] = {{"window.toggle_fullscreen", "Mod+Ctrl+F"}, {"zoom.in", "Mod+Equal"}};

// Their menu key is in the hidden table as well: a menu item takes no key while it is greyed or while the pressed letter is not the one it shows, and Copy URL's
// keys copy all the same (the command itself says when a page has no link).
inline constexpr std::string_view kMacMenuKeysAlsoHidden[] = {"url.copy_clean", "url.copy_markdown"};

// AcceleratorsCocoa's map: each command of the registry gets its menu key from there, or none. `web_app`: the keys of a web app's menus.
void UseRegistryMenuKeys(std::map<int, ui::Accelerator>& menu, bool web_app);
// The three that differ in a web app's menus, which have no sidebar: Close Window takes Close Tab's key and Save Page As the sidebar's.
void UseRegistryWebAppMenuKeys(std::map<int, ui::Accelerator>& menu, bool web_app);

// The registry's macOS keys that no menu answers and that are held with something, and those of kMacMenuKeysAlsoHidden.
std::vector<RegistryKey> MacHiddenKeys();

#if BUILDFLAG(IS_MAC)
#ifdef __OBJC__
// Writes a shifted digit of the built main menu as macOS shows it, Shift+Cmd+2: Chromium's menus would write the shifted character, Cmd+@.
void ShowDigitsInMenu(NSMenu* menu);
// Whether the key press `event` is the key `command`'s menu item only shows: its first default key. The shortcut lookup then passes the item by.
bool IsShownOnlyKey(int command, NSEvent* event);
// Whether `sender` is a menu item that only shows its key, and `event` is that key. AppKit fires such an item when no browser window took the key (with none
// open, say), where the key did nothing before the item showed it; AppController then still does nothing. Not for a key the person gave the item. The
// shortcut lookup asks it too, with the item the key matched, so that a person's key equal to the shown one still runs the item from the menu.
bool IsShownOnlyKeyPress(id sender, NSEvent* event);
#endif

// Chromium's hidden table is written in Carbon's key codes (kVK_*).
int MacKeyCode(ui::KeyboardCode key);
ui::KeyboardCode KeyCodeOfMacKey(int mac_key_code);

// `Shortcut` is Chromium's KeyboardShortcutData. `delayed` are the keys a page gets first, which stay in their own table.
template <typename Shortcut>
void UseRegistryHiddenShortcuts(std::vector<Shortcut>& hidden, const std::vector<Shortcut>& delayed) {
  std::erase_if(hidden, [](const Shortcut& row) { return RegistrySpeaksFor(row.chrome_command, KeyCodeOfMacKey(row.vkey_code), 0); });
  std::vector<Shortcut> ours;
  for (const RegistryKey& entry : MacHiddenKeys()) {
    const Shortcut row{entry.key.IsCmdDown(), entry.key.IsShiftDown(), entry.key.IsCtrlDown(), entry.key.IsAltDown(), MacKeyCode(entry.key.key_code()),
                       entry.command};
    bool waits = false;
    for (const Shortcut& later : delayed) {
      waits |= later.command_key == row.command_key && later.shift_key == row.shift_key && later.cntrl_key == row.cntrl_key &&
               later.opt_key == row.opt_key && later.vkey_code == row.vkey_code;
    }
    if (!waits) ours.push_back(row);
  }
  hidden.insert(hidden.begin(), ours.begin(), ours.end());
}
#endif

}  // namespace crescent
