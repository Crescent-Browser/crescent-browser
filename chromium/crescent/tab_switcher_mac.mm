// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/tab_switcher.h"

#import <AppKit/AppKit.h>

namespace crescent {

bool IsControlKeyHeld() {
  return (NSEvent.modifierFlags & NSEventModifierFlagControl) != 0;
}

bool IsCommandKeyHeld() {
  return (NSEvent.modifierFlags & NSEventModifierFlagCommand) != 0;
}

bool IsPointerHeld() {
  return NSEvent.pressedMouseButtons != 0;
}

}  // namespace crescent
