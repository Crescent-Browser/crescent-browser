// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/control_window_mac.h"

#import <AppKit/AppKit.h>

namespace crescent {

bool HasAttachedSheet(gfx::NativeWindow window) {
  return window.GetNativeNSWindow().attachedSheet != nil;
}

}  // namespace crescent
