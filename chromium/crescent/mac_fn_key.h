// Copyright 2026 Crescent Authors. MIT License.
// The Fn (Globe) key on macOS, for keybindings.toml (issue #282). Chromium's web key events leave it out (web_input_event_builders_mac.mm), so it is read from
// the system's own event. A header so that file_keybindings_menu_smoke checks the same code the browser runs.
#pragma once
#import <Cocoa/Cocoa.h>
#include "crescent/settings_shortcuts.h"
#include "ui/events/keycodes/keyboard_codes.h"

namespace crescent {

// macOS sets the Fn flag itself on the function and navigation keys, held or not, so there it says nothing.
inline bool MacMarksKeyWithFn(ui::KeyboardCode code) {
  return (code >= ui::VKEY_F1 && code <= ui::VKEY_F24) || (code >= ui::VKEY_PRIOR && code <= ui::VKEY_DOWN) || code == ui::VKEY_BACK ||
         code == ui::VKEY_INSERT || code == ui::VKEY_DELETE;
}

// `pressed` (what Chromium made of `event`), with Fn where it is held and the file binds the key with it. Otherwise `pressed` itself: Fn changes nothing about
// any other key, as in Chromium's own tables.
inline ui::Accelerator AcceleratorWithHeldFn(const ui::Accelerator& pressed, NSEvent* event, const FileKeymap& keymap) {
  if (!event || event.type != NSEventTypeKeyDown || !(event.modifierFlags & NSEventModifierFlagFunction) || MacMarksKeyWithFn(pressed.key_code())) {
    return pressed;
  }
  const ui::Accelerator held(pressed.key_code(), pressed.modifiers() | ui::EF_FUNCTION_DOWN, pressed.key_state(), pressed.time_stamp());
  return FindFileKey(keymap, held) ? held : pressed;
}

}  // namespace crescent
