// Copyright 2026 Crescent Authors. MIT License.
// macOS does not tell an app that Mission Control opened, and what draws it differs between versions (the Dock, WindowManager). What every version does is draw the
// app's windows somewhere else than they are, which the window server reports without any permission. So while a Little Crescent window is behind a larger Crescent
// window, and only then, this compares where the two are drawn with where they are. Nothing runs unless "Group windows by application" is on.
#include "crescent/mission_control_mac.h"

#import <AppKit/AppKit.h>

#include <algorithm>
#include <map>
#include <utility>
#include <vector>

#include "crescent/mission_control_policy.h"

namespace crescent {
namespace {

// Waiting for Mission Control to open, and to close.
constexpr NSTimeInterval kWaitInterval = 0.2;
constexpr NSTimeInterval kOpenInterval = 1.0 / 30;
// Looks without anything moving after which Mission Control is taken to have stayed open.
constexpr int kStillLooks = 10;

bool PreferenceIsOn(CFStringRef key, CFStringRef app) {
  Boolean valid = false;
  return CFPreferencesGetAppBooleanValue(key, app, &valid) && valid;
}

// Mission Control makes one pile of an app's windows. Stage Manager draws windows away from their place all the time and has piles of its own.
bool WindowsArePiled() {
  return PreferenceIsOn(CFSTR("expose-group-apps"), CFSTR("com.apple.dock")) &&
         !PreferenceIsOn(CFSTR("GloballyEnabled"), CFSTR("com.apple.WindowManager"));
}

PileRect ToRect(CGRect rect) {
  return {.x = CGRectGetMinX(rect), .y = CGRectGetMinY(rect), .width = CGRectGetWidth(rect), .height = CGRectGetHeight(rect)};
}

// Where the window is, counted from the top as the window server does.
PileRect Place(NSWindow* window) {
  NSRect frame = window.frame;
  frame.origin.y = NSMaxY(NSScreen.screens.firstObject.frame) - NSMaxY(frame);
  return ToRect(NSRectToCGRect(frame));
}

// Where these windows are drawn now, by number.
std::map<int64_t, PileRect> DrawnPlaces(const std::vector<int64_t>& numbers) {
  std::vector<const void*> ids;
  for (const int64_t number : numbers) ids.push_back(reinterpret_cast<const void*>(static_cast<uintptr_t>(number)));
  std::map<int64_t, PileRect> places;
  CFArrayRef list = CFArrayCreate(nullptr, ids.data(), static_cast<CFIndex>(ids.size()), nullptr);
  NSArray* windows = CFBridgingRelease(CGWindowListCreateDescriptionFromArray(list));
  CFRelease(list);
  for (NSDictionary* window in windows) {
    CGRect bounds;
    if (CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)window[(__bridge NSString*)kCGWindowBounds], &bounds))
      places[[window[(__bridge NSString*)kCGWindowNumber] longLongValue]] = ToRect(bounds);
  }
  return places;
}

// The apps' windows on the Spaces in view, front to back. The system's own (the Dock's, WindowManager's) come and go with Mission Control.
std::vector<int64_t> WindowsOnScreen() {
  std::vector<int64_t> numbers;
  std::map<pid_t, bool> is_app;
  NSArray* windows = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID));
  for (NSDictionary* window in windows) {
    if ([window[(__bridge NSString*)kCGWindowLayer] intValue] != kCGNormalWindowLevel) continue;
    const pid_t owner = [window[(__bridge NSString*)kCGWindowOwnerPID] intValue];
    auto it = is_app.find(owner);
    if (it == is_app.end()) {
      NSRunningApplication* app = [NSRunningApplication runningApplicationWithProcessIdentifier:owner];
      it = is_app.emplace(owner, app.activationPolicy == NSApplicationActivationPolicyRegular).first;
    }
    if (it->second) numbers.push_back([window[(__bridge NSString*)kCGWindowNumber] longLongValue]);
  }
  return numbers;
}

NSWindow* WindowNumbered(int64_t number) {
  return [NSApp windowWithWindowNumber:static_cast<NSInteger>(number)];
}

}  // namespace
}  // namespace crescent

@interface CrescentPileLifter : NSObject
- (void)add:(NSWindow*)window;
@end

@implementation CrescentPileLifter {
  NSHashTable<NSWindow*>* _little;
  // The lifted windows, each with the windows that were in front of it.
  std::map<int64_t, std::vector<int64_t>> _lifted;
  // While Mission Control is open: the windows that show when it closes, where each was drawn at the last look, and where when it last stood still.
  std::vector<int64_t> _open;
  std::map<int64_t, crescent::PileRect> _drawn;
  std::map<int64_t, crescent::PileRect> _rest;
  int _still;  // looks since anything moved
  NSTimer* _timer;
}

- (instancetype)init {
  if ((self = [super init])) {
    _little = [NSHashTable weakObjectsHashTable];
    // What can put a Little Crescent window behind a larger window, or bring that one into sight.
    for (NSNotificationName name in @[ NSWindowDidBecomeMainNotification, NSWindowDidResignMainNotification, NSWindowDidChangeOcclusionStateNotification ])
      [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(windowsChanged:) name:name object:nil];
    [NSWorkspace.sharedWorkspace.notificationCenter addObserver:self
                                                       selector:@selector(windowsChanged:)
                                                           name:NSWorkspaceActiveSpaceDidChangeNotification
                                                         object:nil];
  }
  return self;
}

- (void)add:(NSWindow*)window {
  [_little addObject:window];
}

- (std::vector<crescent::PileLift>)liftsNow {
  if (!_little.anyObject) return {};
  std::vector<crescent::PileWindow> windows;
  for (NSNumber* number in [NSWindow windowNumbersWithOptions:0]) {
    NSWindow* window = crescent::WindowNumbered(number.longLongValue);
    // Sheets, bubbles and panels go with the window they belong to.
    if (!window || window.parentWindow || window.level != NSNormalWindowLevel || !window.canBecomeMainWindow) continue;
    NSNumber* screen = window.screen.deviceDescription[@"NSScreenNumber"];
    windows.push_back({.number = window.windowNumber,
                       .screen = screen.longLongValue,
                       .area = static_cast<int64_t>(NSWidth(window.frame) * NSHeight(window.frame)),
                       .little = static_cast<bool>([_little containsObject:window])});
  }
  return crescent::PileLifts(windows);
}

- (void)windowsChanged:(NSNotification*)notification {
  if (_open.empty()) [self look];
}

- (void)runEvery:(NSTimeInterval)interval {
  if (_timer.valid && _timer.timeInterval == interval) return;
  [_timer invalidate];
  _timer = nil;
  if (interval <= 0) return;
  _timer = [NSTimer timerWithTimeInterval:interval target:self selector:@selector(tick:) userInfo:nil repeats:YES];
  _timer.tolerance = interval / 4;
  [NSRunLoop.mainRunLoop addTimer:_timer forMode:NSRunLoopCommonModes];
}

- (void)tick:(NSTimer*)timer {
  if (_open.empty())
    [self look];
  else
    [self lookForClose];
}

// Whether a Little Crescent window is hidden in a pile now. Looks again soon while one could be.
- (void)look {
  if (!_lifted.empty()) [self putBack];
  const std::vector<crescent::PileLift> lifts = [self liftsNow];
  bool in_sight = false;
  for (const crescent::PileLift& lift : lifts)
    in_sight = in_sight || (crescent::WindowNumbered(lift.above).occlusionState & NSWindowOcclusionStateVisible);
  // A larger window that is out of sight comes into sight when Mission Control opens, which macOS does tell.
  if (!in_sight || !crescent::WindowsArePiled()) return [self runEvery:0];
  [self lift:lifts];
  [self runEvery:_open.empty() ? crescent::kWaitInterval : crescent::kOpenInterval];
}

- (void)lift:(const std::vector<crescent::PileLift>&)lifts {
  std::vector<int64_t> numbers;
  for (const crescent::PileLift& lift : lifts) {
    numbers.push_back(lift.window);
    numbers.push_back(lift.above);
  }
  const std::map<int64_t, crescent::PileRect> drawn = crescent::DrawnPlaces(numbers);
  const auto shown = [&](int64_t number) { return crescent::ShownWindow{crescent::Place(crescent::WindowNumbered(number)), drawn.at(number)}; };
  std::vector<int64_t> order;
  for (const crescent::PileLift& lift : lifts) {
    if (!drawn.contains(lift.window) || !drawn.contains(lift.above) || !crescent::DrawnInPile(shown(lift.window), shown(lift.above))) continue;
    if (order.empty()) order = crescent::WindowsOnScreen();
    // A window lifted before, and not put back yet, keeps the place it had first.
    _lifted.emplace(lift.window, std::vector<int64_t>(order.begin(), std::ranges::find(order, lift.window)));
    [crescent::WindowNumbered(lift.window) orderWindow:NSWindowAbove relativeTo:lift.above];
    for (const int64_t number : {lift.window, lift.above})
      if (std::ranges::find(_open, number) == _open.end()) _open.push_back(number);
    _drawn.clear();
    _rest.clear();
    _still = 0;
  }
}

- (void)lookForClose {
  const std::map<int64_t, crescent::PileRect> drawn = crescent::DrawnPlaces(_open);
  bool closed = true, moved = false, home = false;
  for (const auto& [number, rect] : drawn) {
    NSWindow* window = crescent::WindowNumbered(number);
    if (!window || !window.onActiveSpace) continue;
    const crescent::PileRect place = crescent::Place(window);
    closed = closed && crescent::SamePlace(rect, place);
    const auto before = _drawn.find(number);
    moved = moved || before == _drawn.end() || !crescent::SamePlace(before->second, rect);
    const auto rest = _rest.find(number);
    home = home || (rest != _rest.end() && crescent::HeadingHome(rest->second, rect, place));
  }
  if (closed) {
    _open.clear();
    return [self look];
  }
  // Behind the larger window already as they fly back, not at a stroke once they are there.
  if (home && !_lifted.empty()) [self putBack];
  _drawn = drawn;
  _still = moved ? 0 : _still + 1;
  if (!moved && !home) _rest = drawn;
  // It did not close after all (a swipe on the trackpad that went back).
  if (_still >= crescent::kStillLooks && _lifted.empty()) [self lift:[self liftsNow]];
}

- (void)putBack {
  const std::vector<int64_t> now = crescent::WindowsOnScreen();
  // The one picked in Mission Control stays in front; a bubble of it may be what has the keyboard.
  NSWindow* picked = NSApp.keyWindow;
  while (picked.parentWindow) picked = picked.parentWindow;
  for (const crescent::PileMove& move : crescent::PileReturns(_lifted, now, picked.windowNumber))
    [crescent::WindowNumbered(move.window) orderWindow:NSWindowBelow relativeTo:move.behind];
  // Those on a Space out of view go back when it is in view again.
  std::erase_if(_lifted, [&](const auto& entry) { return std::ranges::find(now, entry.first) != now.end() || !crescent::WindowNumbered(entry.first); });
}

@end

namespace crescent {

void KeepInSightInMissionControl(gfx::NativeWindow window) {
  static CrescentPileLifter* lifter = [[CrescentPileLifter alloc] init];
  if (NSWindow* native = window.GetNativeNSWindow()) [lifter add:native];
}

}  // namespace crescent
