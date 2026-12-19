// Copyright 2026 Crescent Authors. MIT License.
// What only AppKit can tell about a window the prompt may be asked in (control_browser.cc).
#ifndef CRESCENT_CONTROL_WINDOW_MAC_H_
#define CRESCENT_CONTROL_WINDOW_MAC_H_

#include "ui/gfx/native_ui_types.h"

namespace crescent {

// Whether a sheet is down over the window: a second one waits behind it, unseen, and takes its place when it goes.
bool HasAttachedSheet(gfx::NativeWindow window);

}  // namespace crescent

#endif  // CRESCENT_CONTROL_WINDOW_MAC_H_
