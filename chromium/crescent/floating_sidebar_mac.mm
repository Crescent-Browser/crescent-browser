// Copyright 2026 Crescent Authors. MIT License.
#import <AppKit/AppKit.h>

namespace crescent::internal {

// AppKit runs native menus and live window resizes in the event-tracking run
// loop mode; tasks posted meanwhile (the card's retreat timer) see that mode.
bool IsTrackingEvents() {
  return [NSRunLoop.currentRunLoop.currentMode isEqualToString:NSEventTrackingRunLoopMode];
}

}  // namespace crescent::internal
