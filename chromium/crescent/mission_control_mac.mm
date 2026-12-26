// Copyright 2026 Crescent Authors. MIT License.
// macOS does not tell an app that Mission Control opened, and what draws it differs between versions (the Dock, WindowManager). What it does is draw the
// app's windows smaller than they are, which the window server reports without any permission. So while a Little Crescent window is behind a larger Crescent
// window, and only then, this compares how the two are drawn with how they are. No window is looked at unless "Group windows by application" is on.
#include "crescent/mission_control_mac.h"

#import <AppKit/AppKit.h>

#include <algorithm>
#include <map>
#include <set>
#include <utility>
#include <vector>

#include "crescent/mission_control_policy.h"

namespace crescent {
namespace {

// Waiting for Mission Control to open; while it is open; and while it has been open a long time with nothing moving.
constexpr NSTimeInterval kWaitInterval = 0.2;
constexpr NSTimeInterval kOpenInterval = 1.0 / 30;
constexpr NSTimeInterval kLongOpenInterval = 0.1;
// Looks without anything moving after which Mission Control is taken to have stayed open, and after which looking less often will do.
constexpr int kStillLooks = 10;
constexpr int kLongStillLooks = 300;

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

// Crescent's own windows on the Spaces in view, front to back.
std::vector<int64_t> OwnWindowsInView() {
  std::vector<int64_t> numbers;
  for (NSNumber* number in [NSWindow windowNumbersWithOptions:0]) numbers.push_back(number.longLongValue);
  return numbers;
}

bool Contains(const std::vector<int64_t>& numbers, int64_t number) {
  return std::ranges::find(numbers, number) != numbers.end();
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
  // Those put back since.
  std::set<int64_t> _returned;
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
    for (NSNotificationName name in @[
           NSWindowDidBecomeMainNotification, NSWindowDidResignMainNotification, NSWindowDidChangeOcclusionStateNotification,
           NSWindowDidChangeScreenNotification, NSWindowDidResizeNotification
         ])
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
  std::vector<crescent::PileWindow> windows;
  for (const int64_t number : crescent::OwnWindowsInView()) {
    NSWindow* window = crescent::WindowNumbered(number);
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
  // The one picked in Mission Control is in front, also when the app heard of the pick only after it had put the window back.
  if ([notification.name isEqualToString:NSWindowDidBecomeMainNotification]) {
    NSWindow* window = notification.object;
    if (_returned.erase(window.windowNumber)) [window orderWindow:NSWindowAbove relativeTo:0];
  }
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
  if (_lifted.empty() && (!_little.anyObject || !crescent::WindowsArePiled())) return [self runEvery:0];
  // Left lifted on a Space that went out of view in Mission Control, and in view again. The next look sees the new order.
  if (!_lifted.empty()) {
    const std::vector<int64_t> in_view = crescent::OwnWindowsInView();
    if (std::ranges::any_of(_lifted, [&](const auto& entry) { return crescent::Contains(in_view, entry.first); })) {
      [self putBack];
      return [self runEvery:crescent::kWaitInterval];
    }
  }
  const std::vector<crescent::PileLift> lifts = [self liftsNow];
  // A larger window that is out of sight comes into sight when Mission Control opens, which macOS does tell.
  const bool in_sight = std::ranges::any_of(lifts, [](const crescent::PileLift& lift) {
    return (crescent::WindowNumbered(lift.above).occlusionState & NSWindowOcclusionStateVisible) != 0;
  });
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
    // Where it goes back to has to be known: a list that does not have the two in this order is not up to date.
    const auto place = std::ranges::find(order, lift.window);
    if (place == order.end() || std::find(order.begin(), place, lift.above) == place) continue;
    // A window lifted before, and not put back yet, keeps the place it had first.
    _lifted.emplace(lift.window, std::vector<int64_t>(order.begin(), place));
    _returned.erase(lift.window);
    [crescent::WindowNumbered(lift.window) orderWindow:NSWindowAbove relativeTo:lift.above];
    for (const int64_t number : {lift.window, lift.above})
      if (!crescent::Contains(_open, number)) _open.push_back(number);
    _drawn.clear();
    _rest.clear();
    _still = 0;
  }
}

- (void)lookForClose {
  const std::map<int64_t, crescent::PileRect> drawn = crescent::DrawnPlaces(_open);
  const std::vector<int64_t> in_view = crescent::OwnWindowsInView();
  bool closed = true, moved = false, home = false;
  for (const auto& [number, rect] : drawn) {
    NSWindow* window = crescent::WindowNumbered(number);
    if (!window || !crescent::Contains(in_view, number)) continue;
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
  // It did not close after all (a swipe on the trackpad that went back), or a window was not in the pile yet at the first look.
  if (_still == crescent::kStillLooks) [self lift:[self liftsNow]];
  [self runEvery:_still < crescent::kLongStillLooks ? crescent::kOpenInterval : crescent::kLongOpenInterval];
}

- (void)putBack {
  const std::vector<int64_t> now = crescent::WindowsOnScreen();
  // The one picked in Mission Control stays in front; a bubble of it may be what has the keyboard.
  NSWindow* picked = NSApp.keyWindow;
  while (picked.parentWindow) picked = picked.parentWindow;
  for (const crescent::PileMove& move : crescent::PileReturns(_lifted, now, picked.windowNumber)) {
    [crescent::WindowNumbered(move.window) orderWindow:NSWindowBelow relativeTo:move.behind];
    _returned.insert(move.window);
  }
  // Those on a Space out of view go back when it is in view again.
  std::erase_if(_lifted, [&](const auto& entry) { return crescent::Contains(now, entry.first) || !crescent::WindowNumbered(entry.first); });
}

@end

namespace crescent {

void KeepInSightInMissionControl(gfx::NativeWindow window) {
  static CrescentPileLifter* lifter = [[CrescentPileLifter alloc] init];
  if (NSWindow* native = window.GetNativeNSWindow()) [lifter add:native];
}

}  // namespace crescent
