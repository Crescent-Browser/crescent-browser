// Copyright 2026 Crescent Authors. MIT License.
#import <AppKit/AppKit.h>

#include <algorithm>

#include "base/i18n/rtl.h"
#include "base/strings/sys_string_conversions.h"
#include "crescent/page_bar_mac.h"
#include "ui/gfx/mac/coordinate_conversion.h"

namespace crescent {
namespace {
constexpr NSWindowButton kWindowButtons[] = {NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton};
}  // namespace

void SetWindowButtonsHidden(gfx::NativeWindow window, bool hidden) {
  NSWindow* native = window.GetNativeNSWindow();
  for (NSWindowButton kind : kWindowButtons) {
    NSButton* button = [native standardWindowButton:kind];
    if (button.hidden != hidden) button.hidden = hidden;
  }
}

gfx::Rect WindowButtonsBounds(gfx::NativeWindow window) {
  NSWindow* native = window.GetNativeNSWindow();
  NSRect all = NSZeroRect;
  for (NSWindowButton kind : kWindowButtons) {
    NSButton* button = [native standardWindowButton:kind];
    if (!button || !button.superview) continue;
    const NSRect in_window = [button.superview convertRect:button.frame toView:nil];
    all = NSIsEmptyRect(all) ? in_window : NSUnionRect(all, in_window);
  }
  if (NSIsEmptyRect(all)) return gfx::Rect();
  // AppKit counts from the bottom; views from the top.
  const CGFloat height = NSHeight(native.frame);
  return gfx::Rect(static_cast<int>(NSMinX(all)), static_cast<int>(height - NSMaxY(all)),
                   static_cast<int>(NSWidth(all)), static_cast<int>(NSHeight(all)));
}

void LayoutWindowButtons(gfx::NativeWindow window) {
  // The window's frame view asks for the title bar's height when it lays out.
  NSView* frame = window.GetNativeNSWindow().contentView.superview;
  frame.needsLayout = YES;
}

void UseUnifiedQuickWindowTitlebar(gfx::NativeWindow window) {
  NSWindow* native = window.GetNativeNSWindow();
  if (!native) return;
  const NSRect frame = native.frame;
  native.styleMask |= NSWindowStyleMaskFullSizeContentView;
  native.titlebarAppearsTransparent = YES;
  native.titlebarSeparatorStyle = NSTitlebarSeparatorStyleNone;
  native.titleVisibility = NSWindowTitleHidden;
  [native setFrame:frame display:NO];
  [native.contentView.superview layoutSubtreeIfNeeded];
}

gfx::Insets QuickWindowTitlebarInsets(gfx::NativeWindow window) {
  NSWindow* native = window.GetNativeNSWindow();
  if (!native || (native.styleMask & NSWindowStyleMaskFullScreen)) return {};
  const gfx::Rect buttons = WindowButtonsBounds(window);
  if (buttons.IsEmpty()) return {};
  const int window_width = static_cast<int>(NSWidth(native.frame));
  const bool on_left = buttons.CenterPoint().x() < window_width / 2;
  const int button_edge = on_left ? buttons.right() : window_width - buttons.x();
  // Give the controls room and leave an empty patch of toolbar for dragging.
  constexpr int kDragMargin = 14;
  const int reserved = std::max(0, button_edge) + kDragMargin;
  const bool leading = on_left != base::i18n::IsRTL();
  return gfx::Insets::TLBR(0, leading ? reserved : 0, 0, leading ? 0 : reserved);
}

void DragWindowWithCurrentEvent(gfx::NativeWindow window, const gfx::Vector2d& moved) {
  NSWindow* native = window.GetNativeNSWindow();
  NSEvent* event = NSApp.currentEvent;
  if (!native || !event || (event.type != NSEventTypeLeftMouseDown && event.type != NSEventTypeLeftMouseDragged)) return;
  // The window catches up with the mouse first (screen points rise upwards), so the spot that was pressed stays under it.
  if (!moved.IsZero()) {
    NSPoint origin = native.frame.origin;
    [native setFrameOrigin:NSMakePoint(origin.x + moved.x(), origin.y - moved.y())];
  }
  [native performWindowDragWithEvent:event];
}

void ShowSharePicker(gfx::NativeWindow window, const gfx::Rect& anchor, const std::string& url) {
  NSWindow* native = window.GetNativeNSWindow();
  NSURL* link = [NSURL URLWithString:base::SysUTF8ToNSString(url)];
  NSView* view = native.contentView;
  if (!link || !view) return;
  const NSRect in_window = [native convertRectFromScreen:gfx::ScreenRectToNSRect(anchor)];
  NSSharingServicePicker* picker = [[NSSharingServicePicker alloc] initWithItems:@[ link ]];
  [picker showRelativeToRect:[view convertRect:in_window fromView:nil] ofView:view preferredEdge:NSRectEdgeMinY];
}

}  // namespace crescent
