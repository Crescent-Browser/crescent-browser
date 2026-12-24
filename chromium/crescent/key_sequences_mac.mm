// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/key_sequences_mac.h"

#import <Carbon/Carbon.h>

#include "base/functional/bind.h"
#include "base/time/time.h"
#include "crescent/mac_fn_key.h"
#import "ui/base/cocoa/command_dispatcher.h"
#include "ui/events/keycodes/keyboard_code_conversion_mac.h"

namespace crescent {
namespace {

int64_t NowMs() { return (base::TimeTicks::Now() - base::TimeTicks()).InMilliseconds(); }

int ModifiersOf(NSEvent* event) {
  const NSEventModifierFlags mask = event.modifierFlags;
  return ((mask & NSEventModifierFlagCommand) ? ui::EF_COMMAND_DOWN : 0) | ((mask & NSEventModifierFlagControl) ? ui::EF_CONTROL_DOWN : 0) |
         ((mask & NSEventModifierFlagOption) ? ui::EF_ALT_DOWN : 0) | ((mask & NSEventModifierFlagShift) ? ui::EF_SHIFT_DOWN : 0);
}

// Keys that are not the monitor's to take: one Chromium sends again after a page let it go (it passed here once), and one a page holds with Keyboard Lock.
bool IsRedispatch(NSEvent* event) {
  NSWindow* window = event.window;
  if (![window conformsToProtocol:@protocol(CommandDispatchingWindow)]) return false;
  return [[(id<CommandDispatchingWindow>)window commandDispatcher] isEventBeingRedispatched:event];
}
bool IsLocked(NSEvent* event) { return PageHoldsKey(event.window, event); }

}  // namespace

bool PageHoldsKey(NSWindow* window, NSEvent* event) {
  id responder = window.firstResponder;
  return [responder respondsToSelector:@selector(isKeyLocked:)] && [(id<CommandDispatcherTarget>)responder isKeyLocked:event];
}

bool TextIsBeingComposed(NSWindow* window) {
  id responder = window.firstResponder;
  return [responder conformsToProtocol:@protocol(NSTextInputClient)] && [(id<NSTextInputClient>)responder hasMarkedText];
}

std::optional<config::KeyChord> ChordOfKeyEvent(NSEvent* event) {
  return ChordForAccelerator(ui::Accelerator(ui::KeyboardCodeFromNSEvent(event), ModifiersOf(event)));
}

bool KeyGoesToInputMethod(NSEvent* event, bool input_method_on) {
  id responder = event.window.firstResponder;
  if (![responder conformsToProtocol:@protocol(NSTextInputClient)]) return false;
  if (TextIsBeingComposed(event.window)) return true;
  if (event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl)) return false;
  // A page or a view has an input context only while the focus is somewhere that takes text; a password field, which has none, turns secure input on.
  const bool takes_text = ([responder respondsToSelector:@selector(inputContext)] && [(NSView*)responder inputContext]) || IsSecureEventInputEnabled();
  if (!takes_text) return false;
  NSString* characters = event.characters;
  if (characters.length == 0) return true;  // a dead key
  const unichar first = [characters characterAtIndex:0];
  return input_method_on && first >= 0x20 && first != 0x7f && !(first >= 0xF700 && first <= 0xF8FF);
}

bool MacInputMethodIsOn() {
  TISInputSourceRef source = TISCopyCurrentKeyboardInputSource();
  if (!source) return false;
  const void* type = TISGetInputSourceProperty(source, kTISPropertyInputSourceType);
  const bool method = type && !CFEqual(type, kTISTypeKeyboardLayout);
  CFRelease(source);
  return method;
}

KeySequenceMonitor::KeySequenceMonitor(Delegate* delegate) : delegate_(delegate) {}

KeySequenceMonitor::~KeySequenceMonitor() { Uninstall(); }

void KeySequenceMonitor::SetKeymap(const FileKeymap& keymap) {
  if (session_.SetKeymap(keymap)) Ended();
  if (!session_.has_sequences()) {
    taken_.clear();
    synthesized_taken_.clear();
  }
  Update();
}

void KeySequenceMonitor::Shutdown() {
  SetKeymap(FileKeymap());
}

void KeySequenceMonitor::Update() {
  if (session_.waiting() || !taken_.empty()) {
    Install();
  } else {
    Uninstall();
  }
}

void KeySequenceMonitor::Install() {
  if (monitor_) return;
  const base::WeakPtr<KeySequenceMonitor> weak = weak_.GetWeakPtr();
  monitor_ = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown | NSEventMaskKeyUp | NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown |
                                                           NSEventMaskOtherMouseDown
                                                   handler:^NSEvent*(NSEvent* event) {
                                                     return weak ? weak->Handle(event) : event;
                                                   }];
  no_monitor_ = !monitor_;
  if (no_monitor_) return;
  observers_ = [NSMutableArray array];
  NSNotificationCenter* center = NSNotificationCenter.defaultCenter;
  const auto watch = [&](NSNotificationName name, void (^block)(NSNotification*)) {
    [observers_ addObject:[center addObserverForName:name object:nil queue:nil usingBlock:block]];
  };
  // The window that waits loses the keyboard, closes or gets a sheet.
  void (^of_the_window)(NSNotification*) = ^(NSNotification* note) {
    if (weak && note.object == weak->notice_window_) weak->End();
  };
  watch(NSWindowDidResignKeyNotification, of_the_window);
  watch(NSWindowWillCloseNotification, of_the_window);
  watch(NSWindowWillBeginSheetNotification, of_the_window);
  // Another window, a dialog for one, takes it.
  watch(NSWindowDidBecomeKeyNotification, ^(NSNotification* note) {
    if (weak && note.object != weak->notice_window_) weak->End();
  });
  watch(NSMenuDidBeginTrackingNotification, ^(NSNotification*) {
    if (weak) weak->End();
  });
  // The releases go to another app, so none is waited for.
  watch(NSApplicationDidResignActiveNotification, ^(NSNotification*) {
    if (!weak) return;
    weak->taken_.clear();
    weak->End();
    weak->Update();
  });
}

void KeySequenceMonitor::Uninstall() {
  if (!monitor_) return;
  [NSEvent removeMonitor:monitor_];
  for (id observer in observers_) [NSNotificationCenter.defaultCenter removeObserver:observer];
  monitor_ = nil;
  observers_ = nil;
}

SequenceStroke KeySequenceMonitor::StrokeOf(NSWindow* window, NSEvent* event) {
  SequenceStroke stroke;
  stroke.chord = ChordOfKeyEvent(event);
  if (stroke.chord && (event.modifierFlags & NSEventModifierFlagFunction) && !MacMarksKeyWithFn(ui::KeyboardCodeFromNSEvent(event))) {
    stroke.with_fn = stroke.chord;
    stroke.with_fn->modifiers |= config::kKeyFn;
  }
  stroke.key_code = event.keyCode;
  stroke.repeat = event.isARepeat;
  stroke.composing = KeyGoesToInputMethod(event, delegate_->InputMethodIsOn());
  stroke.command = event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl);
  stroke.fullscreen = delegate_->IsFullScreen(window);
  stroke.window = reinterpret_cast<uintptr_t>((__bridge void*)window);
  stroke.now_ms = NowMs();
  return stroke;
}

bool KeySequenceMonitor::Start(NSEvent* event) {
  NSWindow* window = event.window;
  if (event.type != NSEventTypeKeyDown || !window || !session_.has_sequences() || session_.waiting() || !delegate_->Handles(window) || IsLocked(event)) {
    return false;
  }
  if (no_monitor_ && event.isARepeat) return false;
  if (!Apply(window, StrokeOf(window, event))) return false;
  if (!event.isARepeat) taken_.insert(event.keyCode);
  Update();
  return true;
}

NSEvent* KeySequenceMonitor::Handle(NSEvent* event) {
  if (event.type == NSEventTypeKeyUp) {
    if (!taken_.erase(event.keyCode)) return event;
    Update();
    return nil;
  }
  if (event.type != NSEventTypeKeyDown) {
    End();  // a click
    return event;
  }
  NSWindow* window = event.window;
  if (!window || IsRedispatch(event)) return event;
  if (session_.Expire(NowMs())) Ended();
  if (!session_.waiting()) {
    // A held key that was taken is not pressed again; a new press of it means its release never came.
    if (event.isARepeat && taken_.contains(event.keyCode)) return nil;
    if (!event.isARepeat) taken_.erase(event.keyCode);
    Update();
    return event;
  }
  if (!delegate_->Handles(window) || IsLocked(event)) {
    End();
    return event;
  }
  const bool taken = Apply(window, StrokeOf(window, event));
  if (taken && !event.isARepeat) taken_.insert(event.keyCode);
  Update();
  return taken ? nil : event;
}

bool KeySequenceMonitor::HandleSynthesized(NSWindow* window, const ui::Accelerator& key, bool repeat, bool release) {
  if (release) return synthesized_taken_.erase(key.key_code()) > 0;
  if (!session_.has_sequences() || !window || !delegate_->Handles(window) || (no_monitor_ && repeat)) return false;
  SequenceStroke stroke;
  stroke.chord = ChordForAccelerator(key);
  stroke.key_code = key.key_code();
  stroke.repeat = repeat;
  stroke.synthesized = true;
  stroke.command = key.IsCmdDown() || key.IsCtrlDown();
  stroke.fullscreen = delegate_->IsFullScreen(window);
  stroke.window = reinterpret_cast<uintptr_t>((__bridge void*)window);
  stroke.now_ms = NowMs();
  const bool was_waiting = session_.waiting();
  bool taken = Apply(window, stroke);
  // A key with Command that ended a wait may be the first key of another.
  if (!taken && was_waiting && !session_.waiting()) taken = Apply(window, stroke);
  if (taken && !repeat) synthesized_taken_.insert(key.key_code());
  Update();
  return taken;
}

bool KeySequenceMonitor::Apply(NSWindow* window, const SequenceStroke& stroke) {
  const SequenceResult result = session_.Key(stroke, delegate_->AbsentIn(window));
  if (result.ended) Ended();
  switch (result.verdict) {
    case SequenceVerdict::kPass:
      return false;
    case SequenceVerdict::kSwallow:
      break;
    case SequenceVerdict::kWaiting:
      Install();
      if (no_monitor_) {  // the next key would not be seen, so this one is not taken
        session_.Cancel();
        return false;
      }
      notice_window_ = window;
      delegate_->ShowNotice(window, session_.Notice());
      timer_.Start(FROM_HERE, base::Milliseconds(*session_.remaining_ms(stroke.now_ms)), base::BindOnce(&KeySequenceMonitor::OnTimer, base::Unretained(this)));
      break;
    case SequenceVerdict::kRun:
      delegate_->Run(window, *result.command);
      break;
  }
  return true;
}

void KeySequenceMonitor::End() {
  if (!session_.Cancel()) return;
  Ended();
  Update();
}

void KeySequenceMonitor::Ended() {
  timer_.Stop();
  if (NSWindow* window = notice_window_) delegate_->HideNotice(window);
  notice_window_ = nil;
}

void KeySequenceMonitor::OnTimer() {
  const int64_t now = NowMs();
  if (session_.Expire(now)) {
    Ended();
    Update();
  } else if (const auto left = session_.remaining_ms(now)) {
    timer_.Start(FROM_HERE, base::Milliseconds(*left), base::BindOnce(&KeySequenceMonitor::OnTimer, base::Unretained(this)));
  }
}

}  // namespace crescent
