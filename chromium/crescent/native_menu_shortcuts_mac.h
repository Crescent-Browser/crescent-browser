// Copyright 2026 Crescent Authors. MIT License.
// Which macOS menu key equivalents a custom shortcut may not take. A header so
// that sidebar_shortcut_smoke checks the same code the browser runs.
#pragma once
#import <Cocoa/Cocoa.h>
#include <algorithm>
#include <map>
#include "crescent/settings_shortcut_catalog.h"
#include "ui/base/accelerators/accelerator.h"
#include "ui/events/keycodes/keyboard_code_conversion_mac.h"
namespace crescent {
// Adds to |keys|, as command -1, the keys of the native items under |menu| that
// are not catalog commands (editing, Hide, window items).
inline void ProtectNativeMenu(NSMenu* menu, std::map<ui::Accelerator, int>* keys) {
  for (NSMenuItem* item in menu.itemArray) {
    // The Services submenu lists what other apps offer, not browser commands.
    // AppKit fills it when it likes, according to the selection (Stickies adds
    // Shift+Cmd+Y), so counting it refused a shortcut only some of the time.
    // Chromium's menu key search skips it too (ui/base/cocoa/nsmenu_additions.mm).
    if (item.submenu && item.submenu != NSApp.servicesMenu) ProtectNativeMenu(item.submenu, keys);
    if (item.hidden || item.submenu || item.keyEquivalent.length != 1) continue;
    const bool known = std::ranges::any_of(kSettingsShortcutCommands,
        [&](const auto& value) { return value.id == item.tag; });
    // Known commands use the browser defaults, not the native Settings-window
    // Cmd+W context or this feature's temporary menu assignments.
    if (known) continue;
    const unichar character = [item.keyEquivalent characterAtIndex:0];
    auto code = ui::KeyboardCodeFromCharCode(character);
    if (code == ui::VKEY_UNKNOWN) continue;
    const NSEventModifierFlags mask = item.keyEquivalentModifierMask;
    int flags = ((mask & NSEventModifierFlagCommand) ? ui::EF_COMMAND_DOWN : 0) |
        ((mask & NSEventModifierFlagControl) ? ui::EF_CONTROL_DOWN : 0) |
        ((mask & NSEventModifierFlagOption) ? ui::EF_ALT_DOWN : 0) |
        ((mask & NSEventModifierFlagShift) ? ui::EF_SHIFT_DOWN : 0) |
        ((mask & NSEventModifierFlagFunction) ? ui::EF_FUNCTION_DOWN : 0);
    if ((character >= 'A' && character <= 'Z') ||
        [@"~!@#$%^&*()_+{}|:\"<>?" rangeOfString:[NSString stringWithFormat:@"%C", character]].location != NSNotFound)
      flags |= ui::EF_SHIFT_DOWN;
    keys->try_emplace(ui::Accelerator(code, flags), -1);
  }
}
}  // namespace crescent
