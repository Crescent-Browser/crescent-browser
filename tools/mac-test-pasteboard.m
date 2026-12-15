// Copyright 2026 Crescent Authors. MIT License.
// A private pasteboard for a QA run of the macOS browser, loaded with DYLD_INSERT_LIBRARIES into an ad-hoc signed test
// copy. Every use of the general pasteboard goes to a named pasteboard instead, so the Mac's own clipboard is never read
// or written, and what the browser asks of it (this Mac only, an expiry, the text) is logged. It does nothing unless
// both variables are set:
//   CRESCENT_TEST_PASTEBOARD   the private pasteboard's name
//   CRESCENT_TEST_PASTEBOARD_LOG  the log file
// CRESCENT_TEST_ACTIVATE (optional): a file; each time it is written, the test app comes to the front.
// Build: xcrun clang -dynamiclib -fobjc-arc -framework AppKit -o test-pasteboard.dylib tools/mac-test-pasteboard.m
#import <AppKit/AppKit.h>
#import <objc/runtime.h>

static NSPasteboard* gTest;
static IMP gNamed, gGeneral, gPrepare, gExpire, gString;

static void Log(NSString* line) {
  const char* path = getenv("CRESCENT_TEST_PASTEBOARD_LOG");
  FILE* file = path ? fopen(path, "a") : NULL;
  if (!file) return;
  fprintf(file, "%d %s\n", getpid(), line.UTF8String);
  fclose(file);
}

// Replaces `cls`'s own implementation (adding one when it only inherits it) and remembers the one before.
static BOOL Replace(Class cls, SEL selector, id block, IMP* before) {
  Method method = class_getInstanceMethod(cls, selector);
  if (!method) return NO;
  *before = method_getImplementation(method);
  IMP replacement = imp_implementationWithBlock(block);
  if (!class_addMethod(cls, selector, replacement, method_getTypeEncoding(method)))
    method_setImplementation(class_getInstanceMethod(cls, selector), replacement);
  return YES;
}

__attribute__((constructor)) static void Install(void) {
  @autoreleasepool {
    const char* name = getenv("CRESCENT_TEST_PASTEBOARD");
    if (!name || !getenv("CRESCENT_TEST_PASTEBOARD_LOG")) return;
    Class cls = [NSPasteboard class];
    Class meta = object_getClass(cls);
    SEL named = @selector(pasteboardWithName:);
    gNamed = method_getImplementation(class_getClassMethod(cls, named));
    gTest = ((id (*)(id, SEL, id))gNamed)(cls, named, [NSString stringWithUTF8String:name]);
    BOOL all = Replace(meta, named, ^id(id me, NSString* wanted) {
      return [wanted isEqualToString:NSPasteboardNameGeneral] ? gTest : ((id (*)(id, SEL, id))gNamed)(me, named, wanted);
    }, &gNamed);
    all = all && Replace(meta, @selector(generalPasteboard), ^id(id me) { return gTest; }, &gGeneral);
    Class real = object_getClass(gTest);
    SEL prepare = @selector(prepareForNewContentsWithOptions:);
    all = all && Replace(real, prepare, ^NSInteger(NSPasteboard* me, NSUInteger options) {
      if (me == gTest) Log([NSString stringWithFormat:@"prepare currentHostOnly=%d", (int)((options & NSPasteboardContentsCurrentHostOnly) != 0)]);
      return ((NSInteger (*)(id, SEL, NSUInteger))gPrepare)(me, prepare, options);
    }, &gPrepare);
    SEL expire = NSSelectorFromString(@"_setExpirationDate:");
    all = all && Replace(real, expire, ^(NSPasteboard* me, NSDate* date) {
      if (me == gTest) Log([NSString stringWithFormat:@"expires in %.0f s", date.timeIntervalSinceNow]);
      ((void (*)(id, SEL, id))gExpire)(me, expire, date);
    }, &gExpire);
    SEL string = @selector(setString:forType:);
    all = all && Replace(real, string, ^BOOL(NSPasteboard* me, NSString* value, NSString* type) {
      if (me == gTest) Log([NSString stringWithFormat:@"string %@ %@", type, [value stringByReplacingOccurrencesOfString:@"\n" withString:@"\\n"]]);
      return ((BOOL (*)(id, SEL, id, id))gString)(me, string, value, type);
    }, &gString);
    // Only a complete redirect counts: the QA script runs nothing until it reads this line.
    if (!all) return;
    Log(@"installed");
    const char* activate = getenv("CRESCENT_TEST_ACTIVATE");
    if (!activate || strstr(getprogname(), "Helper")) return;
    NSString* file = [NSString stringWithUTF8String:activate];
    static dispatch_source_t timer;
    static NSString* seen;
    timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
    dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), NSEC_PER_SEC / 10, NSEC_PER_SEC / 100);
    dispatch_source_set_event_handler(timer, ^{
      NSString* asked = [NSString stringWithContentsOfFile:file encoding:NSUTF8StringEncoding error:nil];
      if (!asked || [asked isEqualToString:seen]) return;
      seen = asked;
      [NSApp activateIgnoringOtherApps:YES];
      // The topmost titled window: a toast or bubble above it can't take focus.
      for (NSWindow* window in NSApp.orderedWindows) {
        if (!window.canBecomeMainWindow || !window.visible) continue;
        [window makeKeyAndOrderFront:nil];
        break;
      }
      Log([NSString stringWithFormat:@"activate active=%d key=%@", NSApp.active, NSApp.keyWindow.title]);
    });
    dispatch_resume(timer);
  }
}
