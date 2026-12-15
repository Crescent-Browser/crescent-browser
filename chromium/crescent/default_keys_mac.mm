// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/default_keys.h"

#import <Cocoa/Cocoa.h>

#include <vector>

#include "ui/base/accelerators/accelerator.h"
#include "ui/base/accelerators/platform_accelerator_cocoa.h"
#import "ui/base/cocoa/nsmenuitem_additions.h"
#include "ui/events/keycodes/keyboard_code_conversion_mac.h"
#include "ui/events/keycodes/keyboard_codes.h"

namespace crescent {

int MacKeyCode(ui::KeyboardCode key) {
  unichar shifted = 0, character = 0;
  return ui::MacKeyCodeForWindowsKeyCode(key, 0, &shifted, &character);
}

ui::KeyboardCode KeyCodeOfMacKey(int mac_key_code) {
  return ui::KeyboardCodeFromKeyCode(static_cast<unsigned short>(mac_key_code));
}

void ShowDigitsInMenu(NSMenu* menu) {
  for (NSMenuItem* item in menu.itemArray) {
    if (item.submenu) ShowDigitsInMenu(item.submenu);
    const int command = static_cast<int>(item.tag);
    if (!item.keyEquivalent.length || !MacMenuOnlyShowsKey(command)) continue;
    const std::vector<ui::Accelerator> keys = DefaultKeysFor(command);
    if (keys.empty() || !keys.front().IsShiftDown()) continue;
    const ui::KeyboardCode key = keys.front().key_code();
    if (key < ui::VKEY_0 || key > ui::VKEY_9) continue;
    item.keyEquivalent = [NSString stringWithFormat:@"%d", key - ui::VKEY_0];
    item.keyEquivalentModifierMask = item.keyEquivalentModifierMask | NSEventModifierFlagShift;
  }
}

bool IsShownOnlyKey(int command, NSEvent* event) {
  if (!MacMenuOnlyShowsKey(command)) return false;
  const std::vector<ui::Accelerator> keys = DefaultKeysFor(command);
  if (keys.empty()) return false;
  // Matched as the hidden table matches it, so that whatever is passed by here is a key that table runs.
  KeyEquivalentAndModifierMask* shown = ui::GetKeyEquivalentAndModifierMaskFromAccelerator(keys.front());
  NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:@"" action:nil keyEquivalent:shown.keyEquivalent];
  item.keyEquivalentModifierMask = shown.modifierMask;
  return [item cr_firesForKeyEquivalentEvent:event];
}

bool IsShownOnlyKeyPress(id sender, NSEvent* event) {
  if (event.type != NSEventTypeKeyDown || ![sender isKindOfClass:[NSMenuItem class]]) return false;
  NSMenuItem* item = sender;
  // A key given in System Settings is the person's, even where it is the one the item showed.
  return !item.userKeyEquivalent.length && IsShownOnlyKey(static_cast<int>(item.tag), event);
}

}  // namespace crescent
