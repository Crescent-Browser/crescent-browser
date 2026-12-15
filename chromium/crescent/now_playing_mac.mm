// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/now_playing.h"

#import <AppKit/AppKit.h>
#include <CoreGraphics/CoreGraphics.h>

#include <algorithm>
#include <array>

#include "base/apple/foundation_util.h"
#include "base/apple/scoped_cftyperef.h"
#include "base/containers/span.h"
#include "ui/gfx/geometry/rect_conversions.h"
#include "ui/gfx/geometry/rect_f.h"

namespace crescent {

namespace {

// Whether `window` covers a whole display.
bool CoversADisplay(const gfx::Rect& window) {
  uint32_t count = 0;
  std::array<CGDirectDisplayID, 16> displays;
  if (CGGetActiveDisplayList(displays.size(), displays.data(), &count) != kCGErrorSuccess) return false;
  for (CGDirectDisplayID display : base::span(displays).first(std::min<size_t>(count, displays.size()))) {
    if (window.Contains(gfx::ToEnclosingRect(gfx::RectF(CGDisplayBounds(display))))) return true;
  }
  return false;
}

}  // namespace

// Ordinary windows (layer 0) of any app above `window`, visible ones only.
// Left out: the window's own child windows (its status bubble, find bar and
// bubbles sit on its page), and display-sized windows of apps that aren't
// regular apps: overlays drawn over everything, usually transparent, which
// macOS doesn't count as covering either. A regular app's window the size of
// a display (zoomed with the menu bar hidden) still counts. Only bounds,
// layer, opacity and the owner are read: no titles or contents.
std::vector<gfx::Rect> WindowsAbove(gfx::NativeWindow window) {
  std::vector<gfx::Rect> above;
  NSWindow* ns_window = window.GetNativeNSWindow();
  if (!ns_window || ns_window.windowNumber <= 0) return above;
  NSMutableSet<NSNumber*>* own = [NSMutableSet set];
  for (NSWindow* child in ns_window.childWindows) [own addObject:@(child.windowNumber)];
  base::apple::ScopedCFTypeRef<CFArrayRef> list(CGWindowListCopyWindowInfo(
      kCGWindowListOptionOnScreenAboveWindow | kCGWindowListExcludeDesktopElements,
      static_cast<CGWindowID>(ns_window.windowNumber)));
  if (!list) return above;
  for (CFIndex i = 0; i < CFArrayGetCount(list.get()); ++i) {
    CFDictionaryRef info = base::apple::CFCast<CFDictionaryRef>(CFArrayGetValueAtIndex(list.get(), i));
    if (!info) continue;
    int number = 0;
    if (CFNumberRef number_value = base::apple::GetValueFromDictionary<CFNumberRef>(info, kCGWindowNumber);
        number_value && CFNumberGetValue(number_value, kCFNumberIntType, &number) && [own containsObject:@(number)]) {
      continue;
    }
    int layer = 0;
    CFNumberRef layer_number =
        base::apple::GetValueFromDictionary<CFNumberRef>(info, kCGWindowLayer);
    if (!layer_number || !CFNumberGetValue(layer_number, kCFNumberIntType, &layer) || layer != 0) continue;
    double alpha = 1;
    if (CFNumberRef alpha_number = base::apple::GetValueFromDictionary<CFNumberRef>(info, kCGWindowAlpha))
      CFNumberGetValue(alpha_number, kCFNumberDoubleType, &alpha);
    if (alpha <= 0) continue;
    CFDictionaryRef bounds = base::apple::GetValueFromDictionary<CFDictionaryRef>(info, kCGWindowBounds);
    CGRect rect;
    if (!bounds || !CGRectMakeWithDictionaryRepresentation(bounds, &rect)) continue;
    const gfx::Rect frame = gfx::ToEnclosingRect(gfx::RectF(rect));
    if (CoversADisplay(frame)) {
      int owner = 0;
      CFNumberRef owner_value = base::apple::GetValueFromDictionary<CFNumberRef>(info, kCGWindowOwnerPID);
      NSRunningApplication* app =
          owner_value && CFNumberGetValue(owner_value, kCFNumberIntType, &owner)
              ? [NSRunningApplication runningApplicationWithProcessIdentifier:owner]
              : nil;
      if (!app || app.activationPolicy != NSApplicationActivationPolicyRegular) continue;
    }
    above.push_back(frame);
  }
  return above;
}

}  // namespace crescent
