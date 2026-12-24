// Copyright 2026 Crescent Authors. MIT License.
// A modifier held alone with real NSEvents (key_hold_mac.h): what runs its line, each way a wait ends in the application, that every event goes on, and that nothing
// is watched without a line and nothing but the modifiers without a wait. The rule itself, with every order of events, is native/core/config/test/key_hold_test.cc.
// The windows are never shown, the clock and the keyboard are the test's. No browser and no user data. The last part only asks the real keyboard what is down.
#import <Carbon/Carbon.h>
#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>

#include <array>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "base/at_exit.h"
#include "base/check.h"
#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/memory/raw_ref.h"
#include "base/test/task_environment.h"
#include "base/time/time.h"
#include "crescent/key_hold_mac.h"
#include "crescent/key_triggers.h"
#include "crescent/settings_shortcuts.h"
#include "crescent/sidebar_commands.h"
#include <native/core/config/keybindings_map.h>

// A view that holds keys as a page under Keyboard Lock does.
@interface CrescentHoldLockingView : NSView
@property BOOL locked;
@end
@implementation CrescentHoldLockingView
@synthesize locked = _locked;
- (BOOL)acceptsFirstResponder {
  return YES;
}
- (BOOL)isKeyLocked:(NSEvent*)event {
  return self.locked;
}
@end

namespace {

namespace config = crescent::config;

int g_checks = 0, g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::cerr << "FAIL " << what << "\n";
  }
}

constexpr NSEventModifierFlags kOption = NSEventModifierFlagOption, kShift = NSEventModifierFlagShift, kCapsLock = NSEventModifierFlagCapsLock;

struct FakeBrowser final : crescent::KeyHoldMonitor::Delegate {
  NSWindow* __strong window = nil;  // the one that has the keyboard
  bool absent = false;              // the target of "split.add_left" is not in the window
  config::KeyHoldNow keyboard;
  std::vector<int> ran;
  std::vector<std::string> ran_ids;  // the id behind each number at that moment, as the browser looks it up

  int windows = 0, keyboards = 0, questions = 0;  // how often each was asked
  base::TimeDelta ahead;                          // of the real clock, by time that was lost
  base::TimeDelta lost_after_reading;             // is lost once, right after the next reading of the clock

  NSWindow* Window() override {
    ++windows;
    return window;
  }
  base::RepeatingCallback<bool(const std::string&)> AbsentIn(NSWindow* in) override {
    return base::BindRepeating([](const bool* gone, const std::string& id) { return *gone && id == "split.add_left"; }, base::Unretained(&absent));
  }
  void Run(NSWindow* in, int command) override {
    Check(in == window, "a line runs in the window that has the keyboard");
    ran.push_back(command);
    ran_ids.push_back(crescent::KeybindingTargetId(command));
  }
  config::KeyHoldNow Keyboard() override {
    ++keyboards;
    return keyboard;
  }
  uint8_t Modifiers() override {
    ++questions;
    return keyboard.modifiers;
  }
  base::TimeTicks Now() override {
    const base::TimeTicks now = base::TimeTicks::Now() + ahead;
    ahead += std::exchange(lost_after_reading, base::TimeDelta());
    return now;
  }
};

NSWindow* Window() {
  NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 200, 100)
                                                 styleMask:NSWindowStyleMaskTitled
                                                   backing:NSBackingStoreBuffered
                                                     defer:NO];
  window.releasedWhenClosed = NO;
  return window;
}

// The clock of the events, which is that of the monitor's timer.
NSTimeInterval Now() { return (base::TimeTicks::Now() - base::TimeTicks()).InSecondsF(); }

NSEvent* KeyEvent(NSWindow* window, NSEventType type, unsigned short key_code, NSEventModifierFlags flags, double seconds_ago = 0) {
  NSString* characters = type == NSEventTypeFlagsChanged ? @"" : @"x";
  return [NSEvent keyEventWithType:type
                          location:NSZeroPoint
                     modifierFlags:flags
                         timestamp:Now() - seconds_ago
                      windowNumber:window.windowNumber
                           context:nil
                        characters:characters
       charactersIgnoringModifiers:characters
                         isARepeat:NO
                           keyCode:key_code];
}

NSEvent* MouseEvent(NSWindow* window, NSEventType type) {
  return [NSEvent mouseEventWithType:type
                            location:NSMakePoint(10, 10)
                       modifierFlags:0
                           timestamp:0
                        windowNumber:window.windowNumber
                             context:nil
                         eventNumber:0
                          clickCount:1
                            pressure:1];
}

NSEvent* SystemEvent(short subtype) {
  return [NSEvent otherEventWithType:NSEventTypeSystemDefined location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:0 context:nil subtype:subtype data1:0 data2:0];
}

crescent::FileKeymap Keymap(const std::string& text, const std::vector<std::string>& entries = {}) {
  return crescent::BuildFileKeymap(config::ResolveKeybindings(text, config::Os::kMac, entries));
}

constexpr char kKeys[] = R"(
[macos]
"hold:Alt" = "sidebar.toggle"
"hold:Fn" = "split.add_left"
"hold:Shift" = ""
"Mod+Alt+G A" = "space.next"
)";

struct Harness {
  explicit Harness(base::test::TaskEnvironment& clock, const char* text = kKeys) : time(clock), monitor(&browser) {
    browser.window = Window();
    monitor.SetHolds(Keymap(text));
  }
  // A modifier goes down or up, and the system says the same.
  void Flags(NSEventModifierFlags flags, unsigned short key_code = kVK_Option, double seconds_ago = 0) {
    browser.keyboard.modifiers = crescent::HoldModifiersOf(flags);
    monitor.Handle(KeyEvent(browser.window, NSEventTypeFlagsChanged, key_code, flags, seconds_ago));
  }
  void Wait(int milliseconds) { time->FastForwardBy(base::Milliseconds(milliseconds)); }
  // Option goes down, and a wait starts.
  void Start() {
    Flags(kOption);
    Check(monitor.waiting() && monitor.watches_input(), "Option down starts a wait, and what else is pressed is watched");
  }
  // The wait is over and ran nothing, also when the time is up.
  bool Ended() {
    const bool over = !monitor.waiting() && !monitor.watches_input();
    Wait(1000);
    return over && browser.ran.empty();
  }
  size_t Runs() { return std::exchange(browser.ran, {}).size(); }

  const raw_ref<base::test::TaskEnvironment> time;
  FakeBrowser browser;
  crescent::KeyHoldMonitor monitor;
};

void Watching(base::test::TaskEnvironment& time) {
  for (const char* text : {"", "[all]\n\"Mod+K\" = \"tab.new\"\n\"Mod+G A\" = \"space.next\"\n", "[macos]\n\"hold:Alt\" = \"\"\n", "[linux]\n\"hold:Alt\" = \"tab.new\"\n"}) {
    Harness none(time, text);
    Check(!none.monitor.installed(), "with no hold line in use nothing is watched");
    none.Flags(kOption);
    Check(none.Ended(), "and nothing runs");
  }
  Harness h(time);
  Check(h.monitor.installed() && !h.monitor.watches_input(), "with one, only the modifiers are");
  h.Start();
  h.Flags(0);
  Check(!h.monitor.watches_input(), "and no more after the wait");
  h.Start();
  h.monitor.SetHolds(Keymap(kKeys));
  Check(h.monitor.installed() && h.Ended(), "the file read again ends a wait, with nothing changed in it too");
  h.Flags(0);
  h.Start();
  h.monitor.SetHolds(Keymap(""));
  Check(!h.monitor.installed() && h.Ended(), "the line gone, so is the watching");
  h.monitor.SetHolds(Keymap(kKeys));
  Check(h.monitor.installed(), "and is there again with it");
  h.Flags(0);
  h.Start();
  h.monitor.Shutdown();
  Check(!h.monitor.installed() && h.Ended(), "at shutdown nothing stays");
}

void Runs(base::test::TaskEnvironment& time) {
  Harness h(time);
  h.Start();
  h.Wait(399);
  Check(h.browser.ran.empty() && h.monitor.waiting(), "not yet");
  h.Wait(1);
  int toggle = 0;
  for (const crescent::FileTrigger& trigger : Keymap(kKeys).triggers) {
    if (trigger.id == "sidebar.toggle" && trigger.command) toggle = *trigger.command;
  }
  Check(h.browser.ran == std::vector<int>{toggle} && !h.monitor.watches_input(), "after 0.4 s the line runs");
  h.Wait(5000);
  Check(h.Runs() == 1, "once, however long it is held");
  h.Flags(0);
  h.Start();
  h.Wait(400);
  Check(h.Runs() == 1, "and again with the next hold");
  h.Flags(0);
  h.Flags(kOption | kCapsLock);
  h.Wait(400);
  Check(h.Runs() == 1, "Caps Lock being on changes nothing");
  h.Flags(0);
  h.Flags(kOption | kCapsLock, kVK_CapsLock);
  Check(h.Ended(), "Caps Lock pressed starts nothing, with a modifier whose press was not seen too");
  h.Flags(0);
  h.Flags(NSEventModifierFlagFunction, kVK_Function);
  h.Wait(400);
  Check(h.Runs() == 1, "Fn has its own line");
  h.Flags(0, kVK_Function);
  h.Flags(kShift, kVK_Shift);
  Check(h.Ended(), "a line turned off runs nothing");
  h.Flags(0, kVK_Shift);
  h.browser.absent = true;
  h.Flags(NSEventModifierFlagFunction, kVK_Function);
  Check(h.Ended(), "nor one whose target the window lacks");
  h.Flags(0, kVK_Function);
  h.browser.absent = false;
  h.Flags(NSEventModifierFlagFunction, kVK_Function);
  h.browser.absent = true;
  h.Wait(400);
  Check(h.Runs() == 0, "also when it went during the wait");
}

void OtherInput(base::test::TaskEnvironment& time) {
  const auto ends = [&time](const std::string& what, NSEvent* (^event)(NSWindow*)) {
    Harness h(time);
    h.Start();
    h.Wait(200);
    h.monitor.Handle(event(h.browser.window));
    Check(h.Ended(), what + " ends the wait");
    h.Flags(kOption | kShift, kVK_Shift);
    h.Flags(kOption, kVK_Shift);
    Check(h.Ended(), "and nothing starts again while the modifier is down: " + what);
    h.Flags(0);
    h.Start();
  };
  ends("a key", ^(NSWindow* window) {
    return KeyEvent(window, NSEventTypeKeyDown, kVK_ANSI_X, kOption);
  });
  ends("the release of a key", ^(NSWindow* window) {
    return KeyEvent(window, NSEventTypeKeyUp, kVK_ANSI_X, kOption);
  });
  for (const NSEventType type : {NSEventTypeLeftMouseDown, NSEventTypeLeftMouseUp, NSEventTypeLeftMouseDragged, NSEventTypeRightMouseDown, NSEventTypeOtherMouseDown}) {
    ends("the mouse, event " + std::to_string(static_cast<int>(type)), ^(NSWindow* window) {
      return MouseEvent(window, type);
    });
  }
  ends("a scroll", ^(NSWindow*) {
    CGEventRef scroll = CGEventCreateScrollWheelEvent2(nullptr, kCGScrollEventUnitPixel, 1, 10, 0, 0);
    NSEvent* event = [NSEvent eventWithCGEvent:scroll];
    CFRelease(scroll);
    return event;
  });
  ends("a media key", ^(NSWindow*) {
    return SystemEvent(8);
  });
  ends("a second modifier", ^(NSWindow* window) {
    return KeyEvent(window, NSEventTypeFlagsChanged, kVK_Shift, kOption | kShift);
  });
  ends("the other Option key", ^(NSWindow* window) {
    return KeyEvent(window, NSEventTypeFlagsChanged, kVK_RightOption, kOption);
  });
  ends("Caps Lock", ^(NSWindow* window) {
    return KeyEvent(window, NSEventTypeFlagsChanged, kVK_CapsLock, kOption | kCapsLock);
  });

  // Every kind of event is asked for, also the trackpad's, which cannot be made here.
  for (const NSEventType type :
       {NSEventTypeKeyDown, NSEventTypeKeyUp, NSEventTypeLeftMouseDown, NSEventTypeLeftMouseUp, NSEventTypeLeftMouseDragged, NSEventTypeRightMouseDown, NSEventTypeRightMouseUp,
        NSEventTypeRightMouseDragged, NSEventTypeOtherMouseDown, NSEventTypeOtherMouseUp, NSEventTypeOtherMouseDragged, NSEventTypeScrollWheel, NSEventTypeSwipe,
        NSEventTypeMagnify, NSEventTypeSmartMagnify, NSEventTypeRotate, NSEventTypeSystemDefined}) {
    Check((crescent::HoldInputMask() & NSEventMaskFromType(type)) != 0, "watched during a wait: event " + std::to_string(static_cast<int>(type)));
  }
  Check((crescent::HoldInputMask() & NSEventMaskMouseMoved) == 0, "the pointer may move");

  Harness h(time);
  h.Start();
  h.monitor.Handle(SystemEvent(7));
  Check(h.monitor.waiting(), "an event the system makes up says nothing");
}

// The moments and windows that are none for a hold.
void NoHold(base::test::TaskEnvironment& time) {
  {
    Harness h(time);
    NSWindow* window = std::exchange(h.browser.window, nil);
    h.Flags(kOption);
    Check(h.Ended(), "no window that takes one: a dialog, a sheet, a menu, a recorder or a sequence has the keys");
    h.browser.window = window;
    Check(h.Ended(), "nor when it has them again with the modifier still down");
    h.Flags(0);
    h.Start();
    h.browser.window = nil;
    h.Wait(400);
    Check(h.browser.ran.empty(), "nor when it lost them during the wait");
    h.browser.window = window;
    h.Flags(0);
    h.Start();
    h.browser.window = Window();
    h.Wait(400);
    Check(h.browser.ran.empty(), "nor in another window than the wait's");
    h.Flags(0);
    h.browser.keyboard.modifiers = config::kKeyAlt;
    h.monitor.Handle(KeyEvent(nil, NSEventTypeFlagsChanged, kVK_Option, kOption));
    Check(h.monitor.waiting(), "a press that names no window is for the one with the keyboard");
    h.browser.window = Window();
    h.Wait(400);
    Check(h.browser.ran.empty(), "and for no other");
  }
  {
    Harness h(time);
    NSWindow* other = Window();
    h.browser.keyboard.modifiers = config::kKeyAlt;
    h.monitor.Handle(KeyEvent(other, NSEventTypeFlagsChanged, kVK_Option, kOption));
    Check(h.Ended(), "a modifier of another window");
  }
  {
    Harness h(time);
    h.browser.keyboard.blocked = true;
    h.Flags(kOption);
    Check(h.Ended(), "with another key or a button down");
    h.browser.keyboard.blocked = false;
    h.Flags(0);
    h.Start();
    ++h.browser.keyboard.input;
    h.Wait(400);
    Check(h.browser.ran.empty(), "a key that went to the system and not to the browser");
  }
  {
    Harness h(time);
    h.Start();
    h.browser.keyboard.modifiers = 0;
    h.Wait(400);
    Check(h.browser.ran.empty() && !h.monitor.waiting(), "a release that was never seen: the system says it is up");
    h.Start();
    h.Wait(400);
    Check(h.Runs() == 1, "and the next press is a new one");
  }
  {
    Harness h(time);
    NSTextView* text = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 100, 20)];
    [h.browser.window.contentView addSubview:text];
    Check([h.browser.window makeFirstResponder:text], "the text view takes the keyboard");
    [text setMarkedText:@"k" selectedRange:NSMakeRange(1, 0) replacementRange:NSMakeRange(NSNotFound, 0)];
    Check(text.hasMarkedText, "and composes");
    h.Flags(kOption);
    Check(h.Ended(), "while text is composed");
    [text unmarkText];
    h.Flags(0);
    h.Start();
    [text setMarkedText:@"k" selectedRange:NSMakeRange(1, 0) replacementRange:NSMakeRange(NSNotFound, 0)];
    h.Wait(400);
    Check(h.browser.ran.empty(), "or composing began in the wait");
    [text unmarkText];
    h.Flags(0);
    h.Start();
    h.Wait(400);
    Check(h.Runs() == 1, "in a text field with nothing composed it runs");
  }
  {
    Harness h(time);
    CrescentHoldLockingView* page = [[CrescentHoldLockingView alloc] initWithFrame:NSMakeRect(0, 0, 10, 10)];
    [h.browser.window.contentView addSubview:page];
    [h.browser.window makeFirstResponder:page];
    page.locked = YES;
    h.Flags(kOption);
    Check(h.Ended(), "a page that holds the key with Keyboard Lock has it to itself");
    page.locked = NO;
    h.Flags(0);
    h.Start();
    page.locked = YES;
    h.Wait(400);
    Check(h.browser.ran.empty(), "also when it took the key during the wait");
    page.locked = NO;
    h.Flags(0);
    h.Start();
    h.Wait(400);
    Check(h.Runs() == 1, "and not any more");
  }
}

// The event of the press waited in the queue of a busy browser.
void LateEvents(base::test::TaskEnvironment& time) {
  Harness h(time);
  h.Flags(kOption, kVK_Option, 0.3);
  Check(h.monitor.waiting(), "a press that waited 0.3 s starts a wait");
  h.Wait(99);
  Check(h.browser.ran.empty(), "for the rest of the time");
  h.Wait(1);
  Check(h.Runs() == 1, "which counts from the press");
  h.Flags(0);
  h.Flags(kOption, kVK_Option, 0.4);
  Check(h.Ended(), "one that waited as long as the key is held starts nothing");
  h.Flags(0);
  h.Flags(kOption, kVK_Option, 3600);
  Check(h.Ended(), "nor does a much older one");
  h.Flags(0);
  h.Flags(kOption, kVK_Option, -1);
  Check(h.Ended(), "nor one from the future");
  h.Flags(0);
  h.Start();
  h.Flags(0);
  // The browser loses 50 ms between one reading of the clock and the next: the key is held 0.4 s all the same, with those 50 ms.
  h.browser.lost_after_reading = base::Milliseconds(50);
  h.Start();
  h.Wait(349);
  Check(h.browser.ran.empty(), "a line never runs early");
  h.Wait(1);
  Check(h.Runs() == 1, "nor late");
}

// A loop of the browser's own ("Hold ⌘Q to Quit") may throw the release away, and with it the word that all is up.
void SwallowedRelease(base::test::TaskEnvironment& time) {
  Harness h(time);
  h.Start();
  h.monitor.Handle(KeyEvent(h.browser.window, NSEventTypeKeyDown, kVK_ANSI_Q, kOption));
  Check(!h.monitor.waiting(), "a key ends the wait");
  h.Wait(1000);
  h.browser.keyboard.modifiers = 0;  // and no event says so
  h.Wait(300);
  h.Start();
  h.Wait(400);
  Check(h.Runs() == 1, "the next hold after a release that was swallowed runs");
  h.Flags(kOption, kVK_RightOption);
  Check(h.Ended(), "while the modifier is down nothing starts, however often the system is asked");
  // After a line ran too.
  h.browser.keyboard.modifiers = 0;
  h.Wait(300);
  h.Start();
  // Up and down again before the system was asked: that hold is lost, not guessed at.
  h.monitor.Handle(KeyEvent(h.browser.window, NSEventTypeKeyDown, kVK_ANSI_Q, kOption));
  h.browser.keyboard.modifiers = 0;
  h.Wait(10);
  h.Flags(kOption);
  Check(h.Ended(), "a release and a press between two questions start nothing");
  h.monitor.Shutdown();
  Check(!h.monitor.installed() && !h.monitor.asks_for_release(), "nothing is asked after the shutdown");
}

// How often the system is asked, and for how much.
void Questions(base::test::TaskEnvironment& time) {
  Harness h(time);
  FakeBrowser& browser = h.browser;
  const auto none = [&browser] { browser.windows = browser.keyboards = browser.questions = 0; };
  h.Start();
  h.monitor.Handle(KeyEvent(browser.window, NSEventTypeKeyDown, kVK_ANSI_Q, kOption));
  none();
  h.Wait(60000);
  Check(browser.questions == 8 && !h.monitor.asks_for_release(), "a modifier that stays down after a wait: a few questions, and no more");
  Check(browser.keyboards == 0 && browser.windows == 0, "about the modifiers only");
  // Its release was swallowed after the last of them. The next press runs nothing, and its release puts it right.
  h.Flags(kOption);
  Check(h.Ended(), "a press while the last is not known to be over");
  h.Flags(0);
  h.Start();
  // Another app comes to the front with the modifier down.
  h.monitor.Handle(KeyEvent(browser.window, NSEventTypeKeyDown, kVK_ANSI_Q, kOption));
  Check(h.monitor.asks_for_release(), "a wait that ended is followed by questions");
  [NSNotificationCenter.defaultCenter postNotificationName:NSApplicationDidResignActiveNotification object:nil];
  none();
  h.Wait(60000);
  Check(browser.questions == 0 && !h.monitor.asks_for_release(), "but not where the browser is not the active app");
  browser.keyboard.modifiers = 0;
  [NSNotificationCenter.defaultCenter postNotificationName:NSApplicationDidBecomeActiveNotification object:nil];
  h.Start();
  h.Flags(0);

  // A press that starts no wait is followed by none, and one that cannot start any asks nothing at all.
  browser.keyboard.blocked = true;  // as with Sticky Keys on
  h.Flags(kOption);
  none();
  h.Wait(60000);
  Check(browser.questions == 0, "no question after a press that started no wait");
  browser.keyboard.blocked = false;
  h.Flags(kOption | kShift, kVK_Shift);
  h.Flags(kOption, kVK_Shift);
  h.Flags(0);
  h.Flags(kShift, kVK_Shift);
  h.Flags(NSEventModifierFlagCommand, kVK_Command);
  h.Flags(0, kVK_Command);
  Check(browser.windows == 0 && browser.keyboards == 0 && browser.questions == 0, "a modifier with no line, a second one and a release ask nothing of the window or the system");
  h.Start();
  Check(browser.windows == 1 && browser.keyboards == 1, "the press that starts a wait asks once");
}

// AppKit may give no monitor. Then nothing is left behind, and no wait goes on that cannot see what else is pressed.
void NoMonitor(base::test::TaskEnvironment& time) {
  static int given = 0;  // how many more monitors AppKit gives
  Method method = class_getClassMethod([NSEvent class], @selector(addLocalMonitorForEventsMatchingMask:handler:));
  using Add = id (*)(id, SEL, NSEventMask, NSEvent* (^)(NSEvent*));
  const Add add = reinterpret_cast<Add>(method_getImplementation(method));
  const IMP refuse = imp_implementationWithBlock(^id(id self, NSEventMask mask, NSEvent* (^handler)(NSEvent*)) {
    if (given == 0) return nil;
    --given;
    return add(self, @selector(addLocalMonitorForEventsMatchingMask:handler:), mask, handler);
  });
  method_setImplementation(method, refuse);
  {
    Harness h(time);
    Check(!h.monitor.installed() && !h.monitor.observes(), "with no monitor nothing is observed");
    h.monitor.SetHolds(Keymap(kKeys));
    Check(!h.monitor.installed() && !h.monitor.observes(), "nor after the file was read again");
    given = 1;
    h.monitor.SetHolds(Keymap(kKeys));
    Check(h.monitor.installed() && h.monitor.observes(), "the next reading tries again");
    h.Flags(kOption);
    Check(h.Ended(), "a wait that cannot see what else is pressed does not go on");
  }
  method_setImplementation(method, reinterpret_cast<IMP>(add));
  imp_removeBlock(refuse);
  Harness h(time);
  h.Start();
}

// As in the browser: the file's keymap through SequenceFeed to the monitor, and the number that runs looked up in the keymap of that moment.
void FromTheFile(base::test::TaskEnvironment& time) {
  const std::vector<std::string> entries = {"user.one", "user.two"};
  Harness h(time, "");
  {
    crescent::SequenceFeed feed(nullptr, base::BindRepeating(&crescent::KeyHoldMonitor::SetHolds, base::Unretained(&h.monitor)));
    Check(!h.monitor.installed(), "no line in the file");
    crescent::SetFileKeymap(Keymap("[macos]\n\"hold:Alt\" = \"user.one\"\n", entries));
    Check(h.monitor.installed(), "the file is read, and has one");
    h.Start();
    h.Wait(400);
    Check(h.Runs() == 1 && h.browser.ran_ids == std::vector<std::string>{"user.one"}, "it runs its entry");
    h.Flags(0);
    const int number = crescent::ActiveFileKeymap().triggers.front().command.value_or(0);
    Check(crescent::KeybindingTargetId(number) == "user.one", "whose number has its id");
    h.Start();
    crescent::SetFileKeymap(Keymap("[macos]\n\"hold:Alt\" = \"user.two\"\n", entries));
    Check(h.Ended(), "the file read again ends a wait");
    Check(crescent::KeybindingTargetId(number) == "user.two", "and gave the number to another entry, so who kept it must ask for the id again");
    h.browser.ran_ids.clear();
    h.Flags(0);
    h.Start();
    h.Wait(400);
    Check(h.Runs() == 1 && h.browser.ran_ids == std::vector<std::string>{"user.two"}, "the next hold runs what the file says now");
    h.Flags(0);
  }
  Check(crescent::KeybindingTargetId(0).empty(), "no id for a number that nothing has");
  crescent::SetFileKeymap(crescent::FileKeymap());
}

void Notifications(base::test::TaskEnvironment& time) {
  const auto ends = [&time](NSNotificationCenter* center, NSNotificationName name) {
    const std::string text = name.UTF8String;
    Harness h(time);
    h.Start();
    [center postNotificationName:name object:nil];
    Check(h.Ended(), text + " ends a wait");
    // The release went elsewhere, and the modifier is up when this is told again.
    h.browser.keyboard.modifiers = 0;
    [center postNotificationName:name object:nil];
    if (![name isEqualToString:NSMenuDidBeginTrackingNotification]) {
      h.Start();
      h.Wait(400);
      Check(h.Runs() == 1, "a modifier that went up unseen may be held again after " + text);
    }
    // It is down as this is told: it came with it.
    h.browser.keyboard.modifiers = config::kKeyAlt;
    [center postNotificationName:name object:nil];
    h.Flags(kOption, kVK_RightOption);
    Check(h.Ended(), "a modifier that was down before starts nothing after " + text);
  };
  for (NSNotificationName name in @[
         NSWindowDidBecomeKeyNotification, NSWindowDidResignKeyNotification, NSWindowWillBeginSheetNotification, NSWindowDidEndSheetNotification,
         NSApplicationDidBecomeActiveNotification, NSApplicationDidResignActiveNotification, NSApplicationDidHideNotification, NSMenuDidBeginTrackingNotification,
         NSMenuDidEndTrackingNotification
       ]) {
    ends(NSNotificationCenter.defaultCenter, name);
  }
  for (NSNotificationName name in @[
         NSWorkspaceScreensDidSleepNotification, NSWorkspaceScreensDidWakeNotification, NSWorkspaceWillSleepNotification, NSWorkspaceDidWakeNotification,
         NSWorkspaceSessionDidResignActiveNotification, NSWorkspaceSessionDidBecomeActiveNotification
       ]) {
    ends(NSWorkspace.sharedWorkspace.notificationCenter, name);
  }

  Harness h(time);
  NSMenu* menu = [[NSMenu alloc] initWithTitle:@"menu"];
  [NSNotificationCenter.defaultCenter postNotificationName:NSMenuDidBeginTrackingNotification object:menu];
  h.Flags(kOption);
  Check(h.Ended(), "nothing starts while a menu is open");
  h.Flags(0);
  [NSNotificationCenter.defaultCenter postNotificationName:NSMenuDidEndTrackingNotification object:menu];
  h.Start();
  h.Wait(400);
  Check(h.Runs() == 1, "and does once it closed");

  Harness late(time, "");
  late.browser.keyboard.modifiers = config::kKeyAlt;
  late.monitor.SetHolds(Keymap(kKeys));
  late.Flags(kOption, kVK_RightOption);
  Check(late.Ended(), "a modifier that was down as the line was written was not seen going down");
}

// Through the application's own queue: the monitors see the events, and hand on the very same ones.
void ThroughTheApplication(base::test::TaskEnvironment& time) {
  Harness h(time);
  const auto send = [](NSEvent* event) {
    [NSApp postEvent:event atStart:NO];
    NSEvent* next = [NSApp nextEventMatchingMask:NSEventMaskFromType(event.type) untilDate:NSDate.distantPast inMode:NSDefaultRunLoopMode dequeue:YES];
    [NSApp sendEvent:next];
    return next;
  };
  h.browser.keyboard.modifiers = config::kKeyAlt;
  NSEvent* down = send(KeyEvent(h.browser.window, NSEventTypeFlagsChanged, kVK_Option, kOption));
  Check(down.type == NSEventTypeFlagsChanged && down.keyCode == kVK_Option, "the modifier goes on");
  Check(h.monitor.waiting() && h.monitor.watches_input(), "and starts a wait");
  NSEvent* key = send(KeyEvent(h.browser.window, NSEventTypeKeyDown, kVK_ANSI_X, kOption));
  Check(key.type == NSEventTypeKeyDown && key.keyCode == kVK_ANSI_X && [key.characters isEqualToString:@"x"], "so does a key");
  Check(!h.monitor.waiting() && !h.monitor.watches_input(), "which ended the wait");
}

// What is asked of the system can be asked here. Nobody may be at the keyboard, so nothing is said of the answer but that two in a row agree or show a change.
void TheRealKeyboard() {
  const config::KeyHoldNow one = crescent::KeyboardNow(), two = crescent::KeyboardNow();
  Check(two.input >= one.input, "the counts only grow");
  Check(crescent::HoldModifiersOf(NSEventModifierFlagCapsLock | NSEventModifierFlagNumericPad | NSEventModifierFlagHelp) == 0, "none of these is a modifier");
  constexpr std::array<std::pair<NSEventModifierFlags, uint8_t>, 5> kFlags = {{{NSEventModifierFlagControl, config::kKeyCtrl},
                                                                              {NSEventModifierFlagOption, config::kKeyAlt},
                                                                              {NSEventModifierFlagShift, config::kKeyShift},
                                                                              {NSEventModifierFlagCommand, config::kKeyMeta},
                                                                              {NSEventModifierFlagFunction, config::kKeyFn}}};
  for (const auto& [flag, modifier] : kFlags) Check(crescent::HoldModifiersOf(flag | kCapsLock) == modifier, "a modifier by its flag");
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  base::test::TaskEnvironment time(base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  @autoreleasepool {
    [NSApplication sharedApplication];
    Watching(time);
    Runs(time);
    OtherInput(time);
    NoHold(time);
    LateEvents(time);
    SwallowedRelease(time);
    Questions(time);
    NoMonitor(time);
    FromTheFile(time);
    Notifications(time);
    ThroughTheApplication(time);
    TheRealKeyboard();
  }
  std::cout << "key_hold: " << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures == 0 ? 0 : 1;
}
