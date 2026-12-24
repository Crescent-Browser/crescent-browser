// Copyright 2026 Crescent Authors. MIT License.
// Sequences of keys with real NSEvents (key_sequences_mac.h): what one runs, each way a wait ends, the keys that stay the browser's or the input method's, the
// releases taken with their presses, the clash with a key bound alone, and that a key in no sequence goes on as the very event it was. Then what a side button's
// press and release, and a swipe, run. The windows are never shown and the clock is the test's. No browser and no user data.
#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>

#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "base/at_exit.h"
#include "base/check.h"
#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/test/task_environment.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/testing_pref_service.h"
#include "crescent/key_sequences_mac.h"
#include "crescent/key_triggers.h"
#include "crescent/settings_shortcuts.h"
#include "crescent/sidebar_commands.h"

// A view that holds keys as a page under Keyboard Lock does.
@interface CrescentLockingView : NSView
@property BOOL locked;
@end
@implementation CrescentLockingView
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

// Key codes are the ANSI keyboard's (Carbon's kVK_ names).
constexpr unsigned short kA = 0, kS = 1, kE = 14, kG = 5, kL = 37, kW = 13, kX = 7, kY = 16, kEscape = 53, kVolumeUp = 72;
constexpr NSEventModifierFlags kCmd = NSEventModifierFlagCommand;
constexpr NSEventModifierFlags kCtrl = NSEventModifierFlagControl;
constexpr NSEventModifierFlags kShift = NSEventModifierFlagShift;
constexpr NSEventModifierFlags kOption = NSEventModifierFlagOption;

struct FakeBrowser final : crescent::KeySequenceMonitor::Delegate {
  bool handles = true;
  bool absent = false;  // the target of "split.add_left" is not in the window
  std::vector<int> ran;
  std::u16string notice;
  int hidden = 0;
  bool full_screen = false;
  bool input_method = false;

  bool Handles(NSWindow* window) override { return handles; }
  base::RepeatingCallback<bool(const std::string&)> AbsentIn(NSWindow* window) override {
    return base::BindRepeating([](const bool* gone, const std::string& id) { return *gone && id == "split.add_left"; }, base::Unretained(&absent));
  }
  void Run(NSWindow* window, int command) override { ran.push_back(command); }
  void ShowNotice(NSWindow* window, const std::u16string& text) override { notice = text; }
  void HideNotice(NSWindow* window) override {
    notice.clear();
    ++hidden;
  }
  bool IsFullScreen(NSWindow* window) override { return full_screen; }
  bool InputMethodIsOn() override { return input_method; }
};

NSWindow* Window() {
  NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 200, 100)
                                                 styleMask:NSWindowStyleMaskTitled
                                                   backing:NSBackingStoreBuffered
                                                     defer:NO];
  window.releasedWhenClosed = NO;
  return window;
}

NSEvent* Press(NSWindow* window, NSString* characters, unsigned short key_code, NSEventModifierFlags flags = 0, bool repeat = false) {
  NSEvent* event = [NSEvent keyEventWithType:NSEventTypeKeyDown
                                    location:NSZeroPoint
                               modifierFlags:flags
                                   timestamp:0
                                windowNumber:window.windowNumber
                                     context:nil
                                  characters:characters
                 charactersIgnoringModifiers:characters
                                   isARepeat:repeat
                                     keyCode:key_code];
  CHECK(event.window == window);
  return event;
}

NSEvent* Release(NSWindow* window, NSString* characters, unsigned short key_code, NSEventModifierFlags flags = 0) {
  return [NSEvent keyEventWithType:NSEventTypeKeyUp
                          location:NSZeroPoint
                     modifierFlags:flags
                         timestamp:0
                      windowNumber:window.windowNumber
                           context:nil
                        characters:characters
       charactersIgnoringModifiers:characters
                         isARepeat:NO
                           keyCode:key_code];
}

// A dead key, as Option+E: it types nothing by itself.
NSEvent* DeadKey(NSWindow* window, NSString* without_modifiers, unsigned short key_code, NSEventModifierFlags flags) {
  return [NSEvent keyEventWithType:NSEventTypeKeyDown
                          location:NSZeroPoint
                     modifierFlags:flags
                         timestamp:0
                      windowNumber:window.windowNumber
                           context:nil
                        characters:@""
       charactersIgnoringModifiers:without_modifiers
                         isARepeat:NO
                           keyCode:key_code];
}

NSEvent* Click(NSWindow* window, NSEventType type) {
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

crescent::FileKeymap Keymap(const char* text) {
  return crescent::BuildFileKeymap(config::ResolveKeybindings(text, config::Os::kMac, {}));
}

constexpr char kKeys[] = R"(
[all]
"Mod+G A" = "space.previous"
"Mod+G S" = "space.next"
"Mod+Y L" = "split.add_left"
)";

struct Harness {
  explicit Harness(const char* text = kKeys) : monitor(&browser) { monitor.SetKeymap(Keymap(text)); }
  // A press as AppKit hands it on: to the monitor while there is one, then to the place where the browser looks up its keys.
  NSEvent* Send(NSEvent* event) {
    NSEvent* on = monitor.installed() ? monitor.Handle(event) : event;
    return on && on.type == NSEventTypeKeyDown && monitor.Start(on) ? nil : on;
  }
  // The event goes on unchanged.
  bool Passes(NSEvent* event) { return Send(event) == event; }
  bool Takes(NSEvent* event) { return Send(event) == nil; }
  // Cmd+G, which starts the wait.
  void First() {
    Check(Takes(Press(window, @"g", kG, kCmd)) && monitor.waiting() && !browser.notice.empty(), "the first key is taken, and Crescent waits and says what can follow");
  }
  bool Over() const { return !monitor.waiting() && browser.notice.empty() && browser.ran.empty(); }
  NSTextView* TextField() {
    NSTextView* text = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 100, 20)];
    [window.contentView addSubview:text];
    Check([window makeFirstResponder:text], "the text view takes the keyboard");
    return text;
  }

  FakeBrowser browser;
  NSWindow* window = Window();
  crescent::KeySequenceMonitor monitor;
};

// The number the sequence that runs `id` runs.
int Command(const char* id) {
  const crescent::FileKeymap keymap = Keymap(kKeys);
  for (const crescent::FileTrigger& trigger : keymap.triggers) {
    if (trigger.id == id && trigger.command) return *trigger.command;
  }
  Check(false, std::string("the keymap has a sequence for ") + id);
  return 0;
}

void NothingToWaitFor() {
  Harness none("[all]\n\"Mod+K\" = \"tab.new\"\n");
  Check(!none.monitor.installed() && !none.monitor.Start(Press(none.window, @"g", kG, kCmd)), "no sequence: nothing is taken and there is no event monitor");
  Harness h;
  Check(!h.monitor.installed(), "with sequences and no wait there is none either: no key takes a new path");
  Check(h.Passes(Press(h.window, @"a", kA)) && !h.monitor.installed(), "a plain key");
  h.First();
  Check(h.monitor.installed(), "a wait puts the monitor in");
  Check(h.Takes(Press(h.window, @"a", kA)) && h.monitor.installed(), "which stays while a key it took is down");
  Check(h.Takes(Release(h.window, @"a", kA)) && h.monitor.installed(), "the first key is still down");
  Check(h.Takes(Release(h.window, @"g", kG)) && !h.monitor.installed(), "and goes with the last of them");
}

// AppKit may give no monitor: the second key would not be seen, so the first is not taken.
void NoMonitor() {
  static int refused = 0;
  Method method = class_getClassMethod([NSEvent class], @selector(addLocalMonitorForEventsMatchingMask:handler:));
  const IMP give = method_getImplementation(method);
  const IMP refuse = imp_implementationWithBlock(^id(id self, NSEventMask mask, NSEvent* (^handler)(NSEvent*)) {
    ++refused;
    return nil;
  });
  Harness h;
  method_setImplementation(method, refuse);
  Check(h.Passes(Press(h.window, @"g", kG, kCmd)) && refused == 1, "the first key of a sequence goes on");
  Check(h.Over() && h.browser.hidden == 0, "nothing waits, and no notice was shown");
  Check(!h.monitor.installed() && !h.monitor.observes(), "and nothing is observed");
  Check(h.Passes(Press(h.window, @"g", kG, kCmd, /*repeat=*/true)) && h.Passes(Release(h.window, @"g", kG, kCmd)), "so do its repeats and its release");
  Check(h.Passes(Press(h.window, @"a", kA)) && h.browser.ran.empty(), "and the next key is a letter");
  const ui::Accelerator script(ui::VKEY_G, ui::EF_COMMAND_DOWN);
  Check(!h.monitor.HandleSynthesized(h.window, script, false, false) && !h.monitor.HandleSynthesized(h.window, script, true, false), "a script's key goes on too");
  method_setImplementation(method, give);
  imp_removeBlock(refuse);
  h.First();
  Check(h.monitor.installed() && h.monitor.observes(), "the next press tries again");
  Check(h.Takes(Press(h.window, @"a", kA)) && h.browser.ran.size() == 1, "and the sequence runs");
  Check(h.Takes(Release(h.window, @"a", kA)) && h.Takes(Release(h.window, @"g", kG)) && !h.monitor.observes(), "after which nothing is observed");
}

// The numbers for modes are as many as modes can have a file. A held modifier takes none that another line needs.
void HeldModifiersLast() {
  std::string text = "[macos]\n\"hold:Alt\" = \"mode:held\"\n";
  for (int i = 0; i < crescent::kLastModeKeyId - crescent::kFirstModeKeyId; ++i) {
    text += "\"Mod+Alt+" + std::string(1, static_cast<char>('A' + i / 26)) + " " + std::string(1, static_cast<char>('A' + i % 26)) + "\" = \"mode:m" + std::to_string(i) + "\"\n";
  }
  text += "\"mouse:4\" = \"mode:back\"\n";
  const crescent::FileKeymap keymap = Keymap(text.c_str());
  const base::RepeatingCallback<bool(const std::string&)> everything_here;
  Check(crescent::BoundDevice(keymap, config::KeyTriggerKind::kMouse, "4", everything_here).has_value(), "a side button has its number, with a held modifier on a line before it");
  Check(!crescent::BoundDevice(keymap, config::KeyTriggerKind::kHold, "Alt", everything_here), "and the held modifier has none");
}

// The releases of the keys that were taken, and of no other.
void Releases() {
  Harness h;
  Check(h.Passes(Press(h.window, @"x", kX)), "a key goes down before the wait");
  h.First();
  Check(h.Takes(Press(h.window, @"a", kA)), "the second key");
  Check(h.Passes(Release(h.window, @"x", kX)), "the release of a key that was not taken goes on");
  Check(h.Takes(Release(h.window, @"g", kG, kCmd)) && h.Takes(Release(h.window, @"a", kA)), "both taken keys, with two down at once");
  Check(!h.monitor.installed(), "and no other is waited for");
  Check(h.Passes(Release(h.window, @"a", kA)), "a second release of the same key goes on");

  // A release that never came: the next press of the key shows it.
  h.First();
  h.monitor.End();
  Check(h.Passes(Press(h.window, @"g", kG)) && h.Passes(Release(h.window, @"g", kG)), "a new press of a taken key is a new key, release and all");
}

void Runs(base::test::TaskEnvironment& time) {
  Harness h;
  h.First();
  Check(h.browser.notice.find(u"Previous Space") != std::u16string::npos && h.browser.notice.find(u"Next Space") != std::u16string::npos,
        "the notice names both commands");
  Check(h.Takes(Press(h.window, @"a", kA)), "the second key is taken");
  Check(h.browser.ran == std::vector<int>{Command("space.previous")} && !h.monitor.waiting() && h.browser.notice.empty(), "and runs its command once");
  Check(h.Passes(Press(h.window, @"a", kA)), "the next A is a letter again");

  h.browser.ran.clear();
  h.First();
  time.FastForwardBy(base::Milliseconds(1400));
  Check(h.monitor.waiting(), "1.4 s is in time");
  Check(h.Takes(Press(h.window, @"s", kS)) && h.browser.ran == std::vector<int>{Command("space.next")}, "the other sequence");
}

void KeysInNoSequence() {
  Harness h;
  for (NSEvent* event in @[
         Press(h.window, @"a", kA), Press(h.window, @"x", kX), Press(h.window, @"x", kX, kCmd), Press(h.window, @"\x1b", kEscape),
         Press(h.window, @"g", kG), Press(h.window, @"x", kX, 0, true), Press(h.window, @"", kVolumeUp)
       ]) {
    Check(h.Passes(event) && h.Over() && h.browser.hidden == 0, "a key that starts no sequence goes on as it was");
  }
}

void Ends(base::test::TaskEnvironment& time) {
  {
    Harness h;
    h.First();
    time.FastForwardBy(base::Milliseconds(1600));
    Check(h.Over(), "time ends the wait and takes the notice away");
    Check(h.Passes(Press(h.window, @"a", kA)) && h.Over(), "and the late A is a letter");
  }
  {
    Harness h;
    h.First();
    Check(h.Takes(Press(h.window, @"\x1b", kEscape)) && h.Over(), "Escape ends the wait and is not passed on");
    Check(h.Passes(Press(h.window, @"\x1b", kEscape)), "the next Escape is");
  }
  {
    Harness h;
    h.browser.full_screen = true;
    h.First();
    Check(h.Passes(Press(h.window, @"\x1b", kEscape)) && h.Over(), "in full screen the Escape that ends a wait leaves full screen too");
  }
  for (NSEventModifierFlags flags : {NSEventModifierFlags(0), kShift, kOption}) {
    Harness h;
    h.First();
    Check(h.Takes(Press(h.window, @"x", kX, flags)) && h.Over(), "a plain, Shift or Option key that completes nothing ends the wait and is taken");
    Check(h.Takes(Press(h.window, @"x", kX, flags, true)), "with its repeats");
    Check(h.Takes(Release(h.window, @"x", kX, flags)), "and its release");
  }
  for (NSEventModifierFlags flags : {kCmd, kCtrl}) {
    Harness h;
    h.First();
    Check(h.Passes(Press(h.window, @"w", kW, flags)) && h.Over(), "a key with Command or Control that is no next step ends the wait and goes on");
    Check(h.Passes(Release(h.window, @"w", kW, flags)), "with its release");
    h.First();
    Check(h.Passes(Press(h.window, @"\x1b", kEscape, flags)) && h.Over(), "Escape too");
  }
  {
    Harness h;
    h.First();
    Check(h.Takes(Press(h.window, @"y", kY, kCmd)) && h.monitor.waiting() && h.browser.notice.find(u"⌘Y") != std::u16string::npos,
          "a Command key that starts another sequence starts its wait");
  }
  {
    Harness h;
    h.First();
    Check(!crescent::ChordOfKeyEvent(Press(h.window, @"", kVolumeUp)).has_value(), "the volume key has no name in the file");
    Check(h.Takes(Press(h.window, @"", kVolumeUp)) && h.Over(), "a key with no name ends it too");
  }
  for (const NSEventType type : {NSEventTypeLeftMouseDown, NSEventTypeRightMouseDown, NSEventTypeOtherMouseDown}) {
    Harness h;
    h.First();
    NSEvent* click = Click(h.window, type);
    Check(h.Passes(click) && h.Over(), "a click ends the wait and goes on");
  }
  {
    Harness h;
    h.First();
    NSWindow* other = Window();
    Check(h.Passes(Press(other, @"a", kA)) && h.Over(), "another window's key ends the wait and is that window's");
  }
  NSNotificationCenter* center = NSNotificationCenter.defaultCenter;
  for (NSNotificationName name in
       @[ NSWindowDidResignKeyNotification, NSWindowWillCloseNotification, NSWindowWillBeginSheetNotification ]) {
    Harness h;
    h.First();
    [center postNotificationName:name object:Window()];
    Check(h.monitor.waiting(), std::string("another window's ") + name.UTF8String + " says nothing");
    [center postNotificationName:name object:h.window];
    Check(h.Over(), std::string(name.UTF8String) + " of the window that waits ends the wait");
  }
  {
    Harness h;
    h.First();
    [center postNotificationName:NSWindowDidBecomeKeyNotification object:h.window];
    Check(h.monitor.waiting(), "the window that waits becoming key says nothing");
    [center postNotificationName:NSWindowDidBecomeKeyNotification object:Window()];
    Check(h.Over(), "another window, a dialog for one, taking the keyboard ends the wait");
  }
  {
    Harness h;
    h.First();
    [center postNotificationName:NSMenuDidBeginTrackingNotification object:[[NSMenu alloc] initWithTitle:@"menu"]];
    Check(h.Over(), "so does a menu that opens");
  }
  {
    Harness h;
    h.First();
    [center postNotificationName:NSApplicationDidResignActiveNotification object:NSApp];
    Check(h.Over() && !h.monitor.installed(), "and the app going to the back, after which no release is waited for");
  }
  {
    Harness h;
    h.First();
    h.browser.handles = false;
    Check(h.Passes(Press(h.window, @"a", kA)) && h.Over(), "a window where the file's keys do not run is left alone");
  }
  {
    Harness h;
    CrescentLockingView* page = [[CrescentLockingView alloc] initWithFrame:NSMakeRect(0, 0, 10, 10)];
    [h.window.contentView addSubview:page];
    [h.window makeFirstResponder:page];
    page.locked = YES;
    Check(h.Passes(Press(h.window, @"g", kG, kCmd)) && h.Over(), "a page that holds the key with Keyboard Lock gets it");
    page.locked = NO;
    h.First();
  }
  {
    Harness h;
    h.First();
    h.monitor.SetKeymap(Keymap(kKeys));
    Check(h.Over(), "the file read again ends the wait, with nothing changed in it too");
    h.First();
    h.monitor.Shutdown();
    Check(h.Over() && !h.monitor.installed(), "at shutdown no wait and no monitor stays");
  }
}

// A dead key, and whatever would start composing, is the input method's wherever the focus takes text.
void InputMethods() {
  constexpr char kOptionKeys[] = "[all]\n\"Alt+E A\" = \"space.previous\"\n\"Mod+G A\" = \"space.next\"\n\"Mod+G E\" = \"space.next\"\n";
  {
    Harness h(kOptionKeys);
    Check(h.Takes(DeadKey(h.window, @"e", kE, kOption)) && h.monitor.waiting(), "with no text field, a dead Option key starts its sequence");
  }
  {
    Harness h(kOptionKeys);
    h.TextField();
    Check(h.Passes(DeadKey(h.window, @"e", kE, kOption)) && h.Over(), "in a text field it is the input method's");
    h.First();
    Check(h.Passes(DeadKey(h.window, @"e", kE, kOption)) && h.Over(), "and feeds no wait: it ends it and goes on");
    h.First();
    Check(h.Takes(Press(h.window, @"e", kE)) && h.browser.ran.size() == 1, "a plain key that types is a step there, with no input method on");
  }
  {
    Harness h;
    h.TextField();
    h.browser.input_method = true;
    h.First();
    Check(h.Passes(Press(h.window, @"a", kA)) && h.Over(), "with an input method on, a letter in a text field would start composing: it gets it");
    h.First();
    Check(h.Takes(Press(h.window, @"\x1b", kEscape)) && h.Over(), "Escape types nothing and is taken as before");
  }
  {
    Harness h;
    NSTextView* text = h.TextField();
    h.First();
    [text setMarkedText:@"k" selectedRange:NSMakeRange(1, 0) replacementRange:NSMakeRange(NSNotFound, 0)];
    Check(text.hasMarkedText, "and composes");
    Check(h.Passes(Press(h.window, @"a", kA)) && h.Over(), "an input method composing ends the wait and keeps the key");
    Check(h.Passes(Press(h.window, @"g", kG, kCmd)) && h.Over(), "and no wait starts while it composes");
  }
}

void Held() {
  Harness h;
  Check(h.Takes(Press(h.window, @"g", kG, kCmd, true)) && h.Over(), "the repeat of a held first key is taken and starts nothing");
  Check(h.Passes(Release(h.window, @"g", kG)), "and its release, whose press was not taken, goes on");
  h.First();
  Check(h.Takes(Press(h.window, @"g", kG, kCmd, true)) && h.monitor.waiting(), "nor does it end a wait");
  Check(h.Takes(Press(h.window, @"a", kA, 0, true)) && h.monitor.waiting() && h.browser.ran.empty(), "a repeat is not a second key");
  h.monitor.End();
  Check(h.Takes(Press(h.window, @"g", kG, kCmd, true)), "a taken key still held after its wait is not pressed again");
}

void Clashes() {
  TestingPrefServiceSimple prefs;
  prefs.registry()->RegisterDictionaryPref(crescent::kShortcutOverrides);
  const auto key = crescent::AcceleratorForChord(*config::ParseKeyChord("Mod+G", config::Os::kMac).chord);
  CHECK(key);
  crescent::SetFileKeymap(Keymap("[all]\n\"Mod+G\" = \"tab.new\"\n\"Mod+G A\" = \"space.previous\"\n"));
  Check(crescent::ResolveBoundShortcut(&prefs, *key, IDC_FIND_NEXT).command != std::optional<int>(IDC_NEW_TAB), "a line for the first key alone is skipped");
  crescent::SetFileKeymap(Keymap(kKeys));
  Check(crescent::ResolveBoundShortcut(&prefs, *key, IDC_FIND_NEXT).command != std::optional<int>(IDC_FIND_NEXT),
        "and the key's default command no longer runs from it");
  crescent::SetFileKeymap(crescent::FileKeymap());
}

// A choice saved in Settings has the first key of a sequence: the sequence is not there while the choice is, and comes back with it gone. The keys go the way they
// go in the browser: the file's keymap and the saved choices through SequenceFeed to the monitor, and what the monitor leaves to the browser's own lookup.
void SavedChoices() {
  TestingPrefServiceSimple prefs;
  prefs.registry()->RegisterDictionaryPref(crescent::kShortcutOverrides);
  const auto key = crescent::AcceleratorForChord(*config::ParseKeyChord("Mod+G", config::Os::kMac).chord);
  CHECK(key);
  const auto alone = [&] { return crescent::ResolveBoundShortcut(&prefs, *key, IDC_FIND_NEXT).command; };
  crescent::SetFileKeymap(Keymap(kKeys));
  Harness h("");
  {
    crescent::SequenceFeed feed(&prefs, base::BindRepeating(&crescent::KeySequenceMonitor::SetKeymap, base::Unretained(&h.monitor)));
    h.First();
    Check(!alone(), "with no choice the first key does nothing alone");
    crescent::SetShortcutOverrideForTesting(&prefs, IDC_NEW_TAB, *key, crescent::ShortcutPriority::kBrowser);
    Check(h.Over(), "a choice saved during the wait ends it");
    Check(h.Passes(Press(h.window, @"g", kG, kCmd)) && h.Over(), "a saved choice has the first key: no sequence takes it");
    Check(alone() == std::optional<int>(IDC_NEW_TAB), "and the key runs the choice");
    Check(h.Takes(Press(h.window, @"y", kY, kCmd)) && h.monitor.waiting(), "a sequence with another first key goes on");
    h.monitor.End();
    crescent::SetFileKeymap(Keymap("[all]\n\"Mod+G A\" = \"space.previous\"\n"));
    Check(h.Passes(Press(h.window, @"g", kG, kCmd)) && h.Over(), "a file saved meanwhile does not bring it back");
    crescent::SetFileKeymap(Keymap(kKeys));
    prefs.ClearPref(crescent::kShortcutOverrides);
    h.First();
    Check(h.Takes(Press(h.window, @"a", kA)) && h.browser.ran == std::vector<int>{Command("space.previous")}, "with the choice gone the sequence runs again");
    Check(!alone(), "and the first key does nothing alone again");
  }
  crescent::SetFileKeymap(crescent::FileKeymap());
}

void AbsentTargets() {
  Harness h;
  h.browser.absent = true;
  Check(h.Passes(Press(h.window, @"y", kY, kCmd)) && h.Over(), "a first key whose sequences all point at what the window lacks is a key like any other");
  h.First();
  Check(h.browser.notice.find(u"Previous Space") != std::u16string::npos, "the others wait as before");
  h.monitor.End();
  h.browser.absent = false;
  Check(h.Takes(Press(h.window, @"y", kY, kCmd)) && h.monitor.waiting(), "and it starts one where the target is there");
  Check(h.Takes(Press(h.window, @"l", kL)) && h.browser.ran.size() == 1, "which runs");

  // The same for the menus' and Chromium's own lookup of that key.
  const ui::Accelerator first = *crescent::AcceleratorForChord(*config::ParseKeyChord("Mod+Y", config::Os::kMac).chord);
  const auto gone = base::BindRepeating([](const std::string& id) { return id == "split.add_left"; });
  const crescent::FileKeymap keymap = Keymap(kKeys);
  Check(!crescent::ResolveBoundShortcut({}, keymap, first, IDC_FIND).command.has_value(), "where the target is, the first key does nothing alone");
  Check(crescent::ResolveBoundShortcut({}, keymap, first, IDC_FIND, gone).command == std::optional<int>(IDC_FIND), "where it is not, it is as without the line");

  // Without the line the file's own word on that chord is back, and "nothing" is a word.
  const auto alone = [&](const char* line) {
    const crescent::FileKeymap with = Keymap((std::string("[all]\n\"Mod+Y L\" = \"split.add_left\"\n\"Mod+Y\" = ") + line + "\n").c_str());
    return crescent::ResolveBoundShortcut({}, with, first, IDC_FIND, gone);
  };
  const auto other = alone("\"tab.new\"");
  Check(other.customized && other.command == std::optional<int>(IDC_NEW_TAB), "a line for the chord alone runs where the sequence's target is not there");
  const auto nothing = alone("\"\"");
  Check(nothing.customized && !nothing.command, "and one that turns it off keeps it off");
}

// Keys a script sends through the DevTools protocol have no system event.
void Synthesized() {
  Harness h;
  const auto accelerator = [](std::string_view chord) {
    // The file has no key without a modifier, so the plain one is made here.
    if (chord == "A") return ui::Accelerator(ui::VKEY_A, ui::EF_NONE);
    return *crescent::AcceleratorForChord(*config::ParseKeyChord(chord, config::Os::kMac).chord);
  };
  const auto press = [&](const char* chord) { return h.monitor.HandleSynthesized(h.window, accelerator(chord), false, false); };
  const auto release = [&](const char* chord) { return h.monitor.HandleSynthesized(h.window, accelerator(chord), false, true); };
  Check(!press("A") && !release("A"), "a script's plain key is the page's");
  Check(press("Mod+G") && h.monitor.waiting(), "a script starts a sequence");
  Check(h.Passes(Press(h.window, @"a", kA)) && h.monitor.waiting() && h.browser.ran.empty(), "which the person's keys do not finish");
  Check(press("A") && h.browser.ran == std::vector<int>{Command("space.previous")}, "and the script does");
  Check(release("Mod+G") && release("A") && !release("A"), "each taken key's release is taken once");
  h.browser.ran.clear();
  Check(press("Mod+G") && !press("Mod+W") && !h.monitor.waiting() && !release("Mod+W"), "a script's Command key that is no next step goes on");
  Check(press("Mod+G") && press("Mod+Y") && h.monitor.waiting(), "or starts its own wait");
  h.monitor.End();
  h.First();
  Check(!press("A") && h.monitor.waiting() && h.browser.ran.empty(), "nor the other way round");
  Harness off("");
  Check(!off.monitor.HandleSynthesized(off.window, accelerator("Mod+G"), false, false), "with no sequence a script's keys take no new path");
}

// ---- Side buttons and swipes ----
void Devices() {
  using config::KeyTriggerKind;
  const base::RepeatingCallback<bool(const std::string&)> everything_here;
  const auto gone = base::BindRepeating([](const std::string& id) { return id == "split.add_left"; });
  const crescent::FileKeymap keymap = Keymap(
      "[all]\n\"mouse:4\" = \"tab.new\"\n\"mouse:5\" = \"\"\n\"gesture:swipe3_left\" = \"space.previous\"\n\"gesture:swipe3_up\" = \"split.add_left\"\n");
  const auto back = crescent::BoundDevice(keymap, KeyTriggerKind::kMouse, "4", everything_here);
  Check(back && back->command == std::optional<int>(IDC_NEW_TAB), "the back button runs its line");
  const auto forward = crescent::BoundDevice(keymap, KeyTriggerKind::kMouse, "5", everything_here);
  Check(forward && !forward->command, "a button turned off does nothing, and does not go forward either");
  Check(!crescent::BoundDevice(Keymap(""), KeyTriggerKind::kMouse, "4", everything_here), "with no line a button does what it did");
  const auto left = crescent::BoundDevice(keymap, KeyTriggerKind::kGesture, "swipe3_left", everything_here);
  Check(left && left->command, "a swipe runs its line");
  Check(!crescent::BoundDevice(keymap, KeyTriggerKind::kGesture, "swipe3_right", everything_here), "a swipe with no line does what it did");
  Check(crescent::BoundDevice(keymap, KeyTriggerKind::kGesture, "swipe3_up", everything_here).has_value() &&
            !crescent::BoundDevice(keymap, KeyTriggerKind::kGesture, "swipe3_up", gone),
        "a target the window lacks is as no line");

  ui::GestureEventDetails swipe(ui::EventType::kGestureSwipe);
  swipe.set_device_type(ui::GestureDeviceType::DEVICE_TOUCHPAD);
  swipe.set_touch_points(3);
  const auto name = [&swipe](bool to_left, bool to_right, bool up, bool down) {
    swipe.set_swipe_left(to_left);
    swipe.set_swipe_right(to_right);
    swipe.set_swipe_up(up);
    swipe.set_swipe_down(down);
    return crescent::SwipeDevice(swipe);
  };
  Check(name(true, false, false, false) == "swipe3_left" && name(false, true, false, false) == "swipe3_right" &&
            name(false, false, true, false) == "swipe3_up" && name(false, false, false, true) == "swipe3_down",
        "each swipe by its name in the file");
  swipe.set_touch_points(2);
  Check(!name(true, false, false, false), "two fingers are not three");
  swipe.set_touch_points(3);
  swipe.set_device_type(ui::GestureDeviceType::DEVICE_TOUCHSCREEN);
  Check(!name(true, false, false, false), "nor is a touch screen a touchpad");
  Check(!crescent::SwipeDevice(ui::GestureEventDetails(ui::EventType::kGestureTap)), "a tap is no swipe");

  crescent::SideButtons buttons;
  const std::optional<crescent::DeviceAction> new_tab = back, none, other = crescent::DeviceAction(IDC_FIND, "page.find");
  Check(!buttons.Down(4, 1, none) && !buttons.Up(4, 1, new_tab).taken, "a press with no line is Chromium's, and so is its release");
  Check(buttons.Down(4, 1, new_tab), "a bound press is taken");
  Check(!buttons.Up(5, 1, new_tab).taken, "the other button's release is not");
  const auto done = buttons.Up(4, 1, new_tab);
  Check(done.taken && done.run == std::optional<int>(IDC_NEW_TAB), "its own release runs the line");
  Check(!buttons.Up(4, 1, new_tab).taken, "once");
  Check(buttons.Down(4, 1, new_tab) && !buttons.Up(4, 2, new_tab).taken, "a release over another page is Chromium's");
  Check(buttons.Down(4, 1, new_tab), "a press");
  const auto changed = buttons.Up(4, 1, other);
  Check(changed.taken && !changed.run, "a line that changed in between runs nothing");
  // The file is read again while the button is down, and the entry of the line gets the number that another had.
  const auto entry = [&everything_here](const std::string& id) {
    const std::string text = "[all]\n\"mouse:4\" = \"" + id + "\"\n";
    return crescent::BoundDevice(crescent::BuildFileKeymap(config::ResolveKeybindings(text, config::Os::kMac, std::vector<std::string>{id})), KeyTriggerKind::kMouse, "4",
                                 everything_here);
  };
  const auto one = entry("user.one"), two = entry("user.two");
  Check(one && two && one->command && one->command == two->command, "two entries with the same number, one after the other");
  Check(buttons.Down(4, 1, one), "a press for the one");
  const auto renumbered = buttons.Up(4, 1, two);
  Check(renumbered.taken && !renumbered.run, "does not run the other");
  Check(buttons.Down(4, 1, one) && buttons.Up(4, 1, one).run == one->command, "and runs its own");
  Check(buttons.Down(4, 1, new_tab) && buttons.Down(5, 1, forward), "two buttons held");
  Check(buttons.Up(5, 1, forward).taken && buttons.Up(4, 1, new_tab).run.has_value(), "each with its own release");
}
// ---- End of side buttons and swipes ----

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  base::test::TaskEnvironment time(base::test::TaskEnvironment::TimeSource::MOCK_TIME);
  @autoreleasepool {
    [NSApplication sharedApplication];
    NothingToWaitFor();
    NoMonitor();
    HeldModifiersLast();
    Runs(time);
    Releases();
    KeysInNoSequence();
    Ends(time);
    InputMethods();
    Held();
    Clashes();
    SavedChoices();
    AbsentTargets();
    Synthesized();
    Devices();
  }
  std::cout << "key_sequences: " << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures == 0 ? 0 : 1;
}
