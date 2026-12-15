// Copyright 2026 Crescent Authors. MIT License.
// Research only: an in-process driver for the measurement's own test browser, loaded with DYLD_INSERT_LIBRARIES into the
// ad-hoc signed test build. It lists and presses that process's own accessibility elements (install prompts, error
// dialogs), and drops a file onto its own web page the way a drag from Finder would. It sends no system input, never touches
// the general pasteboard, and keeps the test app from coming to the front or showing its windows.
//
//   xcrun clang -dynamiclib -fobjc-arc -framework AppKit -o drive.dylib drive.m
//
// CRSC_DNR_DRIVE=<dir>: every 50 ms it reads <dir>/cmd ("<seq>\t<verb>\t<args...>"); a new seq runs once and writes
// <dir>/out.<seq>.
//   windows                         every window of this process (also ones not shown): number, class, title, visible
//   tree [text]                     their accessibility elements, only rows containing text if given
//   press <label> [nth]             AXPress on the nth element whose title or label is exactly <label>
//   dropfile <path> [window part]   a file drag entering, moving over and dropping on a web page of this process
// CRSC_DNR_QUIET=1: never activate, and keep every window transparent (a headful run that shows nothing).
#import <AppKit/AppKit.h>
#import <objc/runtime.h>

static NSString* Text(id value) {
  if (!value) return @"";
  NSString* s = [value isKindOfClass:NSString.class] ? value : ([value isKindOfClass:NSAttributedString.class] ? [value string] : [value description]);
  return [s stringByReplacingOccurrencesOfString:@"\n" withString:@"\\n"];
}

static NSString* Label(id e) {
  NSString* t = @"";
  if ([e respondsToSelector:@selector(accessibilityTitle)]) t = Text([e accessibilityTitle]);
  if (!t.length && [e respondsToSelector:@selector(accessibilityLabel)]) t = Text([e accessibilityLabel]);
  return t;
}

static void Walk(id e, int depth, NSMutableArray* out, NSMutableString* dump, NSString* filter) {
  if (!e || depth > 60 || out.count > 6000) return;
  [out addObject:e];
  NSString* role = [e respondsToSelector:@selector(accessibilityRole)] ? Text([e accessibilityRole]) : @"?";
  NSString* value = [e respondsToSelector:@selector(accessibilityValue)] ? Text([e accessibilityValue]) : @"";
  NSString* row = [NSString stringWithFormat:@"%*s%@ \"%@\"%@\n", depth * 2, "", role, Label(e),
                   value.length ? [NSString stringWithFormat:@" value=\"%@\"", value] : @""];
  if (!filter.length || [row rangeOfString:filter options:NSCaseInsensitiveSearch].location != NSNotFound) [dump appendString:row];
  NSArray* children = [e respondsToSelector:@selector(accessibilityChildren)] ? [e accessibilityChildren] : nil;
  for (id c in children) Walk(c, depth + 1, out, dump, filter);
}

static NSArray* Everything(NSMutableString* dump, NSString* filter) {
  NSMutableArray* all = [NSMutableArray array];
  for (NSWindow* w in NSApp.windows) {
    [dump appendFormat:@"WINDOW %ld %@ \"%@\" visible=%d\n", (long)w.windowNumber, NSStringFromClass(w.class), Text(w.title), w.visible];
    Walk(w, 1, all, dump, filter);
  }
  return all;
}

static NSString* Press(NSString* label, NSInteger nth) {
  NSMutableString* ignored = [NSMutableString string];
  NSInteger seen = 0;
  for (id e in Everything(ignored, nil)) {
    if (![Label(e) isEqualToString:label]) continue;
    NSString* role = [e respondsToSelector:@selector(accessibilityRole)] ? Text([e accessibilityRole]) : @"";
    if (![role containsString:@"Button"]) continue;
    if (seen++ != nth) continue;
    BOOL ok = [e respondsToSelector:@selector(accessibilityPerformPress)] && [e accessibilityPerformPress];
    return [NSString stringWithFormat:@"pressed \"%@\" #%ld: %d (%@)", label, (long)nth, ok, role];
  }
  return [NSString stringWithFormat:@"not found: button \"%@\" #%ld (%ld)", label, (long)nth, (long)seen];
}

// A drag as AppKit would describe it, from a private pasteboard holding one file.
@interface CRSCDrag : NSObject <NSDraggingInfo>
@property(nonatomic, strong) NSPasteboard* pasteboard;
@property(nonatomic, weak) NSWindow* window;
@property(nonatomic) NSPoint point;
@end
@implementation CRSCDrag
@synthesize draggingFormation, animatesToDestination, numberOfValidItemsForDrop;
- (NSWindow*)draggingDestinationWindow { return self.window; }
- (NSDragOperation)draggingSourceOperationMask { return NSDragOperationEvery; }
- (NSPoint)draggingLocation { return self.point; }
- (NSPoint)draggedImageLocation { return self.point; }
- (NSImage*)draggedImage { return nil; }
- (NSPasteboard*)draggingPasteboard { return self.pasteboard; }
- (id)draggingSource { return nil; }
- (NSInteger)draggingSequenceNumber { return 7; }
- (void)slideDraggedImageTo:(NSPoint)screenPoint {}
- (NSArray*)namesOfPromisedFilesDroppedAtDestination:(NSURL*)destination { return @[]; }
- (void)enumerateDraggingItemsWithOptions:(NSDraggingItemEnumerationOptions)options forView:(NSView*)view classes:(NSArray<Class>*)classes
    searchOptions:(NSDictionary*)searchOptions usingBlock:(void (^)(NSDraggingItem*, NSInteger, BOOL*))block {}
- (NSSpringLoadingHighlight)springLoadingHighlight { return NSSpringLoadingHighlightNone; }
- (void)resetSpringLoading {}
@end

static void FindViews(NSView* view, NSMutableArray* found) {
  if ([NSStringFromClass(view.class) isEqualToString:@"WebContentsViewCocoa"]) [found addObject:view];
  for (NSView* child in view.subviews) FindViews(child, found);
}

static CRSCDrag* gDrag;

static NSString* DropFile(NSString* path, NSString* windowPart, NSString* outFile) {
  NSView* target = nil;
  NSMutableArray* described = [NSMutableArray array];
  for (NSWindow* w in NSApp.windows) {
    NSMutableArray* found = [NSMutableArray array];
    if (w.contentView.superview) FindViews(w.contentView.superview, found);
    for (NSView* v in found) {
      [described addObject:[NSString stringWithFormat:@"%ld \"%@\" hidden=%d %.0fx%.0f", (long)w.windowNumber, w.title, v.hiddenOrHasHiddenAncestor,
                            v.frame.size.width, v.frame.size.height]];
      if (!v.hiddenOrHasHiddenAncestor && v.frame.size.width > 300 && (!windowPart.length || [w.title containsString:windowPart])) target = v;
    }
  }
  if (!target) return [NSString stringWithFormat:@"no web view: %@", [described componentsJoinedByString:@"; "]];
  NSPasteboard* pb = [NSPasteboard pasteboardWithName:@"dnr-measurement-drag"];
  [pb clearContents];
  [pb writeObjects:@[ [NSURL fileURLWithPath:path] ]];
  gDrag = [CRSCDrag new];
  gDrag.pasteboard = pb;
  gDrag.window = target.window;
  NSPoint middle = NSMakePoint(NSMidX(target.bounds), NSMidY(target.bounds));
  gDrag.point = [target convertPoint:middle toView:nil];
  NSDragOperation entered = [(id<NSDraggingDestination>)target draggingEntered:gDrag];
  __block int step = 0;
  __block NSMutableString* log = [NSMutableString stringWithFormat:@"entered=%lu", (unsigned long)entered];
  // The page answers each step on its own turns of the run loop: move a few times, then drop.
  NSTimer* timer = [NSTimer timerWithTimeInterval:0.3 repeats:YES block:^(NSTimer* t) {
    if (++step <= 5) {
      NSDragOperation op = [(id<NSDraggingDestination>)target draggingUpdated:gDrag];
      [log appendFormat:@" updated=%lu", (unsigned long)op];
    } else {
      BOOL ok = [(id<NSDraggingDestination>)target performDragOperation:gDrag];
      [log appendFormat:@" dropped=%d", ok];
      [t invalidate];
      [log writeToFile:outFile atomically:YES encoding:NSUTF8StringEncoding error:nil];
    }
  }];
  [NSRunLoop.mainRunLoop addTimer:timer forMode:NSRunLoopCommonModes];
  return nil;  // written when the drop is done
}

static void Tick(NSString* dir) {
  static NSString* done;
  NSString* line = [NSString stringWithContentsOfFile:[dir stringByAppendingPathComponent:@"cmd"] encoding:NSUTF8StringEncoding error:nil];
  if (!line.length || [line isEqualToString:done]) return;
  done = line;
  NSArray<NSString*>* a = [[line stringByTrimmingCharactersInSet:NSCharacterSet.newlineCharacterSet] componentsSeparatedByString:@"\t"];
  if (a.count < 2) return;
  NSString* out = [dir stringByAppendingPathComponent:[@"out." stringByAppendingString:a[0]]];
  NSString* verb = a[1];
  NSString* result = @"unknown verb";
  @try {
    if ([verb isEqualToString:@"windows"]) {
      NSMutableString* s = [NSMutableString string];
      for (NSWindow* w in NSApp.windows)
        [s appendFormat:@"%ld %@ \"%@\" visible=%d alpha=%.1f key=%d\n", (long)w.windowNumber, NSStringFromClass(w.class), Text(w.title), w.visible, w.alphaValue, w.isKeyWindow];
      [s appendFormat:@"active=%d\n", NSApp.isActive];
      result = s;
    } else if ([verb isEqualToString:@"tree"]) {
      NSMutableString* dump = [NSMutableString string];
      Everything(dump, a.count > 2 ? a[2] : nil);
      result = dump;
    } else if ([verb isEqualToString:@"press"] && a.count > 2) {
      result = Press(a[2], a.count > 3 ? a[3].integerValue : 0);
    } else if ([verb isEqualToString:@"dropfile"] && a.count > 2) {
      result = DropFile(a[2], a.count > 3 ? a[3] : @"", out);
    }
  } @catch (NSException* e) {
    result = [NSString stringWithFormat:@"exception: %@", e.reason];
  }
  if (result) [result writeToFile:out atomically:YES encoding:NSUTF8StringEncoding error:nil];
}

static void Nothing(id self, SEL _cmd, ...) {}
static BOOL No(id self, SEL _cmd, ...) { return NO; }

__attribute__((constructor)) static void Install(void) {
  @autoreleasepool {
    const char* dir = getenv("CRSC_DNR_DRIVE");
    if (!dir || strstr(getprogname(), "Helper")) return;
    NSString* folder = [NSString stringWithUTF8String:dir];
    BOOL quiet = getenv("CRSC_DNR_QUIET") != NULL;
    if (quiet) {
      // The test app never takes the owner's focus.
      class_replaceMethod(NSApplication.class, @selector(activateIgnoringOtherApps:), (IMP)Nothing, "v@:c");
      class_replaceMethod(NSApplication.class, NSSelectorFromString(@"activate"), (IMP)Nothing, "v@:");
      class_replaceMethod(NSRunningApplication.class, @selector(activateWithOptions:), (IMP)No, "c@:Q");
    }
    dispatch_async(dispatch_get_main_queue(), ^{
      NSTimer* timer = [NSTimer timerWithTimeInterval:0.05 repeats:YES block:^(NSTimer* t) { Tick(folder); }];
      [NSRunLoop.mainRunLoop addTimer:timer forMode:NSRunLoopCommonModes];
      if (quiet) {
        NSTimer* hide = [NSTimer timerWithTimeInterval:0.01 repeats:YES block:^(NSTimer* t) {
          if (NSApp.activationPolicy == NSApplicationActivationPolicyRegular) [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
          for (NSWindow* w in NSApp.windows) {
            if (w.alphaValue != 0) w.alphaValue = 0;
            if (!w.ignoresMouseEvents) w.ignoresMouseEvents = YES;
          }
        }];
        [NSRunLoop.mainRunLoop addTimer:hide forMode:NSRunLoopCommonModes];
      }
    });
    // Windows that appear between two ticks are made transparent as they are ordered in.
    if (quiet) {
      Method m = class_getInstanceMethod(NSWindow.class, @selector(orderWindow:relativeTo:));
      IMP before = method_getImplementation(m);
      method_setImplementation(m, imp_implementationWithBlock(^(NSWindow* w, NSWindowOrderingMode mode, NSInteger other) {
        w.alphaValue = 0;
        ((void (*)(id, SEL, NSWindowOrderingMode, NSInteger))before)(w, @selector(orderWindow:relativeTo:), mode, other);
      }));
    }
  }
}
