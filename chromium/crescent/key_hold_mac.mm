// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/key_hold_mac.h"

#import <Carbon/Carbon.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/hidsystem/IOHIDParameter.h>
#include <IOKit/hidsystem/IOLLEvent.h>

#include <algorithm>
#include <array>
#include <optional>

#include "base/apple/bridging.h"
#include "base/apple/foundation_util.h"
#include "base/apple/scoped_cftyperef.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/mac/scoped_ioobject.h"
#include "base/time/time.h"
#include "crescent/key_sequences_mac.h"
#include "crescent/sidebar_commands.h"
#include "ui/events/base_event_utils.h"
#include <native/core/config/keybindings_map.h>

namespace crescent {
namespace {

// Together 2 s: letting go of ⌘Q within 1.5 s cancels the quit.
constexpr base::TimeDelta kAskForRelease = base::Milliseconds(250);
constexpr int kQuestions = 8;

// Everything a person does that is not a modifier. Dragging, scrolling (also one that rolls on by itself) and the trackpad's gestures count.
constexpr NSEventMask kOtherInput = NSEventMaskKeyDown | NSEventMaskKeyUp | NSEventMaskLeftMouseDown | NSEventMaskLeftMouseUp | NSEventMaskLeftMouseDragged |
                                    NSEventMaskRightMouseDown | NSEventMaskRightMouseUp | NSEventMaskRightMouseDragged | NSEventMaskOtherMouseDown |
                                    NSEventMaskOtherMouseUp | NSEventMaskOtherMouseDragged | NSEventMaskScrollWheel | NSEventMaskSwipe | NSEventMaskMagnify |
                                    NSEventMaskSmartMagnify | NSEventMaskRotate | NSEventMaskSystemDefined;

// Whether any key but the modifiers is down (their key codes are 54 to 63, with Caps Lock).
bool OtherKeyIsDown() {
  for (CGKeyCode code = 0; code < 128; ++code) {
    if (code >= kVK_RightCommand && code <= kVK_Function) continue;
    if (CGEventSourceKeyState(kCGEventSourceStateCombinedSessionState, code)) return true;
  }
  return false;
}

bool StickyKeysAreOn() {
  const base::mac::ScopedIOObject<io_service_t> system(IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("IOHIDSystem")));
  if (!system) return false;
  const base::apple::ScopedCFTypeRef<CFTypeRef> all(IORegistryEntryCreateCFProperty(system.get(), CFSTR(kIOHIDParametersKey), kCFAllocatorDefault, 0));
  const CFDictionaryRef parameters = base::apple::CFCast<CFDictionaryRef>(all.get());
  if (!parameters) return false;
  NSNumber* on = base::apple::ObjCCast<NSNumber>(base::apple::CFToNSPtrCast(parameters)[@kIOHIDStickyKeysOnKey]);
  return on.boolValue;
}

}  // namespace

NSEventMask HoldInputMask() { return kOtherInput; }

uint8_t HoldModifiersOf(NSEventModifierFlags flags) {
  return static_cast<uint8_t>(((flags & NSEventModifierFlagControl) ? config::kKeyCtrl : 0) | ((flags & NSEventModifierFlagOption) ? config::kKeyAlt : 0) |
                              ((flags & NSEventModifierFlagShift) ? config::kKeyShift : 0) | ((flags & NSEventModifierFlagCommand) ? config::kKeyMeta : 0) |
                              ((flags & NSEventModifierFlagFunction) ? config::kKeyFn : 0));
}

config::KeyHoldNow KeyboardNow() {
  config::KeyHoldNow now;
  now.modifiers = HoldModifiersOf(NSEvent.modifierFlags);
  now.blocked = NSEvent.pressedMouseButtons != 0 || IsSecureEventInputEnabled() || OtherKeyIsDown() || StickyKeysAreOn();
  // Counts of the login session. They only grow, so their sum changes with each. A key that the system keeps (Control with an arrow) reaches no app and is in them.
  constexpr std::array<CGEventType, 5> kCounted = {kCGEventKeyDown, kCGEventLeftMouseDown, kCGEventRightMouseDown, kCGEventOtherMouseDown, kCGEventScrollWheel};
  for (const CGEventType type : kCounted) now.input += CGEventSourceCounterForEventType(kCGEventSourceStateCombinedSessionState, type);
  return now;
}

base::TimeTicks KeyHoldMonitor::Delegate::Now() { return base::TimeTicks::Now(); }

KeyHoldMonitor::KeyHoldMonitor(Delegate* delegate) : delegate_(delegate) {}

KeyHoldMonitor::~KeyHoldMonitor() { Uninstall(); }

void KeyHoldMonitor::SetHolds(const FileKeymap& keymap) {
  holds_.clear();
  uint8_t with_line = 0;
  for (const FileTrigger& trigger : keymap.triggers) {
    const auto modifier = trigger.trigger.kind == config::KeyTriggerKind::kHold && trigger.command ? config::HoldModifierFlag(trigger.trigger.device) : std::nullopt;
    if (!modifier) continue;
    holds_.push_back(trigger);
    with_line |= *modifier;
  }
  tracker_.SetModifiers(with_line);
  if (holds_.empty()) {
    Uninstall();
    return;
  }
  Install();
  Update();
}

void KeyHoldMonitor::Shutdown() { SetHolds(FileKeymap()); }

const FileTrigger* KeyHoldMonitor::LineOf(uint8_t modifier) const {
  const auto line = std::ranges::find_if(holds_, [modifier](const FileTrigger& hold) { return config::HoldModifierFlag(hold.trigger.device) == modifier; });
  return line == holds_.end() ? nullptr : &*line;
}

const FileTrigger* KeyHoldMonitor::LineFor(uint8_t modifier, NSWindow* window) const {
  const FileTrigger* line = window ? LineOf(modifier) : nullptr;
  if (!line || !IsKeybindingTargetId(*line->command)) return line;
  const auto absent = delegate_->AbsentIn(window);
  return absent && absent.Run(line->id) ? nullptr : line;
}

config::KeyHoldNow KeyHoldMonitor::Look(NSEvent* press, NSWindow* window) const {
  config::KeyHoldNow now = delegate_->Keyboard();
  if (menu_open_ || !window || TextIsBeingComposed(window)) now.blocked = true;
  // Caps Lock going down or up is not a modifier going down, whatever else the event says. A page with Keyboard Lock on the key has it to itself.
  if (press.keyCode == kVK_CapsLock || (press.window && press.window != window) || PageHoldsKey(window, press)) now.blocked = true;
  return now;
}

void KeyHoldMonitor::Handle(NSEvent* event) {
  if (event.type == NSEventTypeFlagsChanged) {
    const uint8_t down = HoldModifiersOf(event.modifierFlags);
    // Most presses can start nothing: another modifier, or not the first. Then nothing more is asked.
    NSWindow* window = nil;
    config::KeyHoldNow now;
    now.blocked = true;
    if (LineOf(down) && !tracker_.waiting() && !tracker_.spent()) {
      window = delegate_->Window();
      now = Look(event, window);
      if (!LineFor(down, window)) now.blocked = true;
      pressed_at_ = ui::EventTimeStampFromSeconds(event.timestamp);
    }
    // The clock of the tracker starts at the press. One reading of the time, less the press, and only then in whole milliseconds: it never counts one too many.
    if (tracker_.Modifiers(down, now, 0, SincePressMs())) {
      window_ = window;
      press_ = event;
      StartTimer();
    }
  } else if (event.type != NSEventTypeSystemDefined || event.subtype == NX_SUBTYPE_AUX_CONTROL_BUTTONS) {
    // Of the events the system makes up, only a media key (volume, brightness) is something a person does.
    tracker_.Interrupt();
  }
  Update();
}

int64_t KeyHoldMonitor::SincePressMs() const { return (delegate_->Now() - pressed_at_).InMilliseconds(); }

void KeyHoldMonitor::StartTimer() {
  timer_.Start(FROM_HERE, base::Milliseconds(tracker_.remaining_ms(SincePressMs()).value_or(0)), base::BindOnce(&KeyHoldMonitor::OnTimer, base::Unretained(this)));
}

void KeyHoldMonitor::OnTimer() {
  NSWindow* window = delegate_->Window();
  config::KeyHoldNow now = Look(press_, window);
  if (window != window_) now.blocked = true;
  const auto modifier = tracker_.Expire(now, SincePressMs());
  if (tracker_.waiting()) {  // the timer came early
    StartTimer();
    return;
  }
  Update();
  if (!modifier) return;
  // Now, not in a task of its own: the file may be read again before that, and give the line's number to another entry.
  if (const FileTrigger* line = LineFor(*modifier, window)) delegate_->Run(window, *line->command);
}

void KeyHoldMonitor::Again() {
  questions_left_ = 0;  // this is the answer, and where another app or window has the keyboard there is nothing to ask
  tracker_.Reset(delegate_->Modifiers());
  Update();
}

void KeyHoldMonitor::AskForRelease() {
  --questions_left_;
  if (delegate_->Modifiers() == 0) tracker_.Reset(0);
  Update();
}

void KeyHoldMonitor::Update() {
  if (tracker_.waiting() && !input_monitor_) {
    const base::WeakPtr<KeyHoldMonitor> weak = weak_.GetWeakPtr();
    input_monitor_ = [NSEvent addLocalMonitorForEventsMatchingMask:kOtherInput
                                                           handler:^NSEvent*(NSEvent* event) {
                                                             if (weak) weak->Handle(event);
                                                             return event;
                                                           }];
    if (!input_monitor_) tracker_.Interrupt();  // what else is pressed would not be seen
  }
  // Only what follows a wait is asked about.
  if (!tracker_.spent()) questions_left_ = tracker_.waiting() ? kQuestions : 0;
  if (tracker_.spent() && modifiers_monitor_ && questions_left_ > 0) {
    if (!release_timer_.IsRunning()) release_timer_.Start(FROM_HERE, kAskForRelease, base::BindRepeating(&KeyHoldMonitor::AskForRelease, base::Unretained(this)));
  } else {
    release_timer_.Stop();
  }
  if (tracker_.waiting()) return;
  timer_.Stop();
  window_ = nil;
  press_ = nil;
  if (input_monitor_) [NSEvent removeMonitor:input_monitor_];
  input_monitor_ = nil;
}

void KeyHoldMonitor::Install() {
  if (modifiers_monitor_) return;
  const base::WeakPtr<KeyHoldMonitor> weak = weak_.GetWeakPtr();
  modifiers_monitor_ = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskFlagsChanged
                                                             handler:^NSEvent*(NSEvent* event) {
                                                               if (weak) weak->Handle(event);
                                                               return event;
                                                             }];
  if (!modifiers_monitor_) return;  // AppKit gave none: no hold runs, until the file is read again
  observers_ = [NSMutableArray array];
  workspace_observers_ = [NSMutableArray array];
  // The keyboard goes to another window or app or comes from one, a sheet or a menu opens or closes, the app is hidden, the displays or the computer sleep, or
  // another person's session is in front. Keys may have gone down and up unseen.
  void (^again)(NSNotification*) = ^(NSNotification*) {
    if (weak) weak->Again();
  };
  NSNotificationCenter* center = NSNotificationCenter.defaultCenter;
  for (NSNotificationName name in @[
         NSWindowDidBecomeKeyNotification, NSWindowDidResignKeyNotification, NSWindowWillBeginSheetNotification, NSWindowDidEndSheetNotification,
         NSApplicationDidBecomeActiveNotification, NSApplicationDidResignActiveNotification, NSApplicationDidHideNotification
       ]) {
    [observers_ addObject:[center addObserverForName:name object:nil queue:nil usingBlock:again]];
  }
  [observers_ addObject:[center addObserverForName:NSMenuDidBeginTrackingNotification
                                            object:nil
                                             queue:nil
                                        usingBlock:^(NSNotification*) {
                                          if (!weak) return;
                                          weak->menu_open_ = true;
                                          weak->Again();
                                        }]];
  [observers_ addObject:[center addObserverForName:NSMenuDidEndTrackingNotification
                                            object:nil
                                             queue:nil
                                        usingBlock:^(NSNotification*) {
                                          if (!weak) return;
                                          weak->menu_open_ = false;
                                          weak->Again();
                                        }]];
  NSNotificationCenter* workspace = NSWorkspace.sharedWorkspace.notificationCenter;
  for (NSNotificationName name in @[
         NSWorkspaceScreensDidSleepNotification, NSWorkspaceScreensDidWakeNotification, NSWorkspaceWillSleepNotification, NSWorkspaceDidWakeNotification,
         NSWorkspaceSessionDidResignActiveNotification, NSWorkspaceSessionDidBecomeActiveNotification
       ]) {
    [workspace_observers_ addObject:[workspace addObserverForName:name object:nil queue:nil usingBlock:again]];
  }
  // A modifier that is down as the watching starts was not seen going down.
  Again();
}

void KeyHoldMonitor::Uninstall() {
  tracker_.Interrupt();
  Update();
  if (!modifiers_monitor_) return;
  [NSEvent removeMonitor:modifiers_monitor_];
  for (id observer in observers_) [NSNotificationCenter.defaultCenter removeObserver:observer];
  for (id observer in workspace_observers_) [NSWorkspace.sharedWorkspace.notificationCenter removeObserver:observer];
  modifiers_monitor_ = nil;
  observers_ = nil;
  workspace_observers_ = nil;
  menu_open_ = false;
  release_timer_.Stop();
}

}  // namespace crescent
