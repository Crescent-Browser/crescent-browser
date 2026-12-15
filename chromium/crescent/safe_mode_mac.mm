// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/safe_mode.h"

#import <AppKit/AppKit.h>

namespace crescent {

bool PlatformOptionKeyHeld() {
  // A test executable links this code and has no application object. The browser's NSApp exists before the config service starts.
  if (NSApp == nil) return false;
  const NSEventModifierFlags flags = NSEvent.modifierFlags;
  return (flags & NSEventModifierFlagOption) != 0;
}

}  // namespace crescent
