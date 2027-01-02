// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/page_recorder_input.h"

#import <AppKit/AppKit.h>
#include <unistd.h>

namespace crescent {

int SenderOfSystemEvent() {
  NSEvent* now = NSApp.currentEvent;
  if (!now.CGEvent) return 0;
  const int64_t sender = CGEventGetIntegerValueField(now.CGEvent, kCGEventSourceUnixProcessID);
  return sender > 0 && sender != getpid() ? static_cast<int>(sender) : 0;
}

}  // namespace crescent
