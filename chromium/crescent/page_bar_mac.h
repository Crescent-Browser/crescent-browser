// Copyright 2026 Crescent Authors. MIT License.
// macOS parts of the page bars (page_bar_mac.mm): the window buttons that
// hide with the sidebar and follow the first bar, and the system share picker.
#pragma once

#include <string>

#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/native_ui_types.h"

namespace crescent {

// Hides or shows the window's close, minimize and zoom buttons.
void SetWindowButtonsHidden(gfx::NativeWindow window, bool hidden);
// Where those buttons are (shown or not), in window coordinates from the top
// left; empty when the window has none.
gfx::Rect WindowButtonsBounds(gfx::NativeWindow window);
// Asks the system to place the buttons again, after the title bar's height
// changed without the window changing size.
void LayoutWindowButtons(gfx::NativeWindow window);
// Put Little Crescent's toolbar under the native titlebar and keep the
// original window frame. The title remains available to AppKit and AX.
void UseUnifiedQuickWindowTitlebar(gfx::NativeWindow window);
// Toolbar room for the native controls, expressed in logical Views insets.
gfx::Insets QuickWindowTitlebarInsets(gfx::NativeWindow window);
// The system's share picker for `url`, under `anchor` (screen coordinates).
void ShowSharePicker(gfx::NativeWindow window, const gfx::Rect& anchor, const std::string& url);

}  // namespace crescent
