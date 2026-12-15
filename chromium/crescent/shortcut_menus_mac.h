// Copyright 2026 Crescent Authors. MIT License.
// The keys macOS menus show for the choices of Settings > Shortcuts and keybindings.toml (crescent/settings_shortcuts.h). A header so that
// file_keybindings_smoke checks the same code the browser runs.
#pragma once
#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>
#include <algorithm>
#include <optional>
#include <vector>
#include "crescent/command_registry.h"
#include "crescent/settings_shortcuts.h"
#include "crescent/sidebar_commands.h"
#include "ui/base/accelerators/platform_accelerator_cocoa.h"
#include "ui/events/keycodes/keyboard_code_conversion_mac.h"

namespace crescent {

// The keys a menu item answers to, as an accelerator.
inline std::optional<ui::Accelerator> MenuItemAccelerator(NSMenuItem* item) {
  if (item.keyEquivalent.length != 1) return std::nullopt;
  const unichar character = [item.keyEquivalent characterAtIndex:0];
  ui::KeyboardCode code = ui::VKEY_UNKNOWN;
  if (character >= NSF1FunctionKey && character <= NSF24FunctionKey) {
    code = static_cast<ui::KeyboardCode>(ui::VKEY_F1 + (character - NSF1FunctionKey));
  } else {
    switch (character) {
      case NSUpArrowFunctionKey: code = ui::VKEY_UP; break;
      case NSDownArrowFunctionKey: code = ui::VKEY_DOWN; break;
      case NSLeftArrowFunctionKey: code = ui::VKEY_LEFT; break;
      case NSRightArrowFunctionKey: code = ui::VKEY_RIGHT; break;
      case NSHomeFunctionKey: code = ui::VKEY_HOME; break;
      case NSEndFunctionKey: code = ui::VKEY_END; break;
      case NSPageUpFunctionKey: code = ui::VKEY_PRIOR; break;
      case NSPageDownFunctionKey: code = ui::VKEY_NEXT; break;
      case NSDeleteFunctionKey: code = ui::VKEY_DELETE; break;
      case '\b': case 0x7f: code = ui::VKEY_BACK; break;
      case '\r': code = ui::VKEY_RETURN; break;
      case '\t': code = ui::VKEY_TAB; break;
      case 0x1b: code = ui::VKEY_ESCAPE; break;
      case ' ': code = ui::VKEY_SPACE; break;
      default: code = ui::KeyboardCodeFromCharCode(character); break;
    }
  }
  if (code == ui::VKEY_UNKNOWN) return std::nullopt;
  const NSEventModifierFlags mask = item.keyEquivalentModifierMask;
  int flags = ((mask & NSEventModifierFlagCommand) ? ui::EF_COMMAND_DOWN : 0) |
      ((mask & NSEventModifierFlagControl) ? ui::EF_CONTROL_DOWN : 0) |
      ((mask & NSEventModifierFlagOption) ? ui::EF_ALT_DOWN : 0) |
      ((mask & NSEventModifierFlagShift) ? ui::EF_SHIFT_DOWN : 0) |
      ((mask & NSEventModifierFlagFunction) ? ui::EF_FUNCTION_DOWN : 0);
  // A shifted character means Shift even when the mask leaves it out.
  if ((character >= 'A' && character <= 'Z') ||
      [@"~!@#$%^&*()_+{}|:\"<>?" rangeOfString:[NSString stringWithFormat:@"%C", character]].location != NSNotFound)
    flags |= ui::EF_SHIFT_DOWN;
  return ui::Accelerator(code, flags);
}

inline char kOriginalShortcutKey;

// Puts back the keys ApplyShortcutMenu replaced.
inline void RestoreShortcutMenu(NSMenu* menu) {
  for (NSMenuItem* item in menu.itemArray) {
    NSArray* saved = objc_getAssociatedObject(item, &kOriginalShortcutKey);
    if (saved) {
      // Respect a later external/native key change rather than overwriting it.
      if ([item.keyEquivalent isEqualToString:saved[2]] &&
          item.keyEquivalentModifierMask == [saved[3] unsignedLongLongValue]) {
        item.keyEquivalent = saved[0];
        item.keyEquivalentModifierMask = [saved[1] unsignedLongLongValue];
      }
      objc_setAssociatedObject(item, &kOriginalShortcutKey, nil, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    if (item.submenu) RestoreShortcutMenu(item.submenu);
  }
}

inline void SetMenuItemShortcut(NSMenuItem* item, const std::optional<ui::Accelerator>& key) {
  NSString* equivalent = @"";
  NSUInteger mask = 0;
  // A key macOS has no name for (F21 to F24) cannot be in a menu: the item then shows none.
  unichar shifted = 0, character = 0;
  if (key && ui::MacKeyCodeForWindowsKeyCode(key->key_code(), 0, &shifted, &character) != -1) {
    auto* value = ui::GetKeyEquivalentAndModifierMaskFromAccelerator(*key);
    equivalent = value.keyEquivalent;
    mask = value.modifierMask;
  }
  objc_setAssociatedObject(item, &kOriginalShortcutKey,
      @[item.keyEquivalent ?: @"", @(item.keyEquivalentModifierMask), equivalent, @(mask)],
      OBJC_ASSOCIATION_RETAIN_NONATOMIC);
  item.keyEquivalent = equivalent;
  item.keyEquivalentModifierMask = mask;
}

// A saved choice names its menu item. Else the file does: the command's new key, or none once the item's key means something else.
inline void ApplyShortcutMenu(NSMenu* menu, const std::vector<ShortcutOverride>& overrides, const FileKeymap& keymap) {
  for (NSMenuItem* item in menu.itemArray) {
    if (item.submenu) {
      ApplyShortcutMenu(item.submenu, overrides, keymap);
      continue;
    }
    if (item.hidden) continue;
    const auto saved = std::ranges::find_if(overrides, [&](const auto& value) { return value.command == item.tag; });
    if (saved != overrides.end()) {
      SetMenuItemShortcut(item, saved->accelerator);
      continue;
    }
    if (keymap.keys.empty()) continue;
    // A command with a second number (Help in the menu) is looked up by its registered one.
    int command = static_cast<int>(item.tag);
    if (const auto id = CommandStringId(command)) command = CommandNumber(*id).value_or(command);
    const auto shown = keymap.shown.find(command);
    std::optional<ui::Accelerator> key = shown == keymap.shown.end() ? std::nullopt : shown->second;
    if (key && std::ranges::any_of(overrides, [&](const auto& value) { return value.accelerator == key; })) key.reset();
    const auto current = MenuItemAccelerator(item);
    const FileKey* taken = current ? FindFileKey(keymap, *current) : nullptr;
    // File > New Tab is the command bar's item. A key that now means New Tab (Mod+T with the "chrome" preset) stays on it: the item has that name, and in an
    // ordinary window both open the bar. Not where Settings took the key, or moved New Tab.
    if (command == kCommandBarCommand && taken && taken->command == IDC_NEW_TAB &&
        std::ranges::none_of(overrides, [&](const auto& value) { return value.command == IDC_NEW_TAB || value.accelerator == current; })) {
      continue;
    }
    if (taken && taken->command != command) {
      SetMenuItemShortcut(item, key);
    } else if (shown != keymap.shown.end() && !item.alternate && current != key) {
      SetMenuItemShortcut(item, key);
    }
  }
}

}  // namespace crescent
