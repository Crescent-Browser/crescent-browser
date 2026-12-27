// Copyright 2026 Crescent Authors. MIT License.
// Real key and mouse events for a QA run of the macOS browser, loaded with DYLD_INSERT_LIBRARIES into an ad-hoc signed test copy. It builds NSEvents
// with characters, key codes and click counts and posts them to the browser's own window ([NSApp postEvent:atStart:]), so they take the whole way a
// person's take: the key window, AppKit's text input, the window's hit test, the views. Events of a driver from outside and text put in through
// accessibility do not: a test with those passed while no letter could be typed into a tab's name (docs/implementation-status.md).
// It listens on the unix socket named by CRESCENT_TEST_EVENTS (a line of JSON in, a line of JSON out) and does nothing without that variable.
// Used by tools/chromium-rename-real-keys-qa.mjs, which says what the commands are for.
// Build: xcrun clang -dynamiclib -fobjc-arc -framework AppKit -o test-events.dylib tools/mac-test-real-events.m
#import <AppKit/AppKit.h>
#import <objc/runtime.h>
#import <sys/socket.h>
#import <sys/un.h>

static int gZooms;                 // times a window was zoomed by its title bar
static int gLost;                  // times another app came to the front without "away"
static NSMenu* gMenu;              // the menu that is open
static BOOL gInputMethod;          // the stand-in for an input method is on (InputMethodKey)
static NSMutableString* gSpelling; // what it has marked

static void CountZoom(Class cls, SEL selector) {
  Method method = class_getInstanceMethod(cls, selector);
  if (!method) return;
  IMP before = method_getImplementation(method);
  method_setImplementation(method, imp_implementationWithBlock(^(id me, id sender) {
    ++gZooms;
    ((void (*)(id, SEL, id))before)(me, selector, sender);
  }));
}

// What a Pinyin input method does with a key, as the text view sees it: letters are marked, Space and 1 choose the word, Return puts in the letters as
// they are, Escape drops them. (A real one would have to be turned on in the computer's own settings.) And what a dead key does (Option+E marks the
// accent, the letter after it takes it): AppKit composes nothing from posted events, not in a page either.
static BOOL InputMethodKey(NSView<NSTextInputClient>* view, NSEvent* event) {
  NSString* key = event.characters;
  const NSRange none = NSMakeRange(NSNotFound, 0);
  if (event.keyCode == 14 && (event.modifierFlags & NSEventModifierFlagOption)) {
    [gSpelling setString:@"´"];
    [view setMarkedText:gSpelling selectedRange:NSMakeRange(1, 0) replacementRange:none];
    return YES;
  }
  if ([gSpelling isEqualToString:@"´"]) {
    [gSpelling setString:@""];
    [view insertText:[key isEqualToString:@"e"] ? @"é" : [@"´" stringByAppendingString:key] replacementRange:none];
    return YES;
  }
  if (key.length != 1 || (event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl | NSEventModifierFlagOption))) return NO;
  const unichar c = [key characterAtIndex:0];
  if (c >= 'a' && c <= 'z') {
    [gSpelling appendString:key];
    [view setMarkedText:gSpelling selectedRange:NSMakeRange(gSpelling.length, 0) replacementRange:none];
    return YES;
  }
  if (!gSpelling.length) return NO;
  NSString* text = c == ' ' || c == '1' ? @"你好" : c == '\r' ? [gSpelling copy] : c == 27 ? @"" : nil;
  if (!text) return NO;
  [gSpelling setString:@""];
  if (text.length) [view insertText:text replacementRange:none];
  else [view setMarkedText:@"" selectedRange:NSMakeRange(0, 0) replacementRange:none];
  return YES;
}

static NSWindow* Window(NSDictionary* command) {
  const NSInteger number = [command[@"window"] integerValue];
  if (number) return [NSApp windowWithWindowNumber:number];
  for (NSWindow* window in NSApp.orderedWindows)
    if (window.visible && [NSStringFromClass(window.class) isEqualToString:@"BrowserNativeWidgetWindow"]) return window;
  return NSApp.mainWindow;
}

// Every accessible thing of the window's own views with a name: what it is, its name, its value and where (x, y, w, h from the content's top left).
static void Collect(id element, NSWindow* window, int depth, NSMutableArray* out) {
  if (depth > 40 || out.count > 2000 || ![element respondsToSelector:@selector(accessibilityRole)]) return;
  NSString* role = [element accessibilityRole];
  if ([role isEqualToString:@"AXWebArea"]) return;
  id name = [element respondsToSelector:@selector(accessibilityLabel)] ? [element accessibilityLabel] : nil;
  if (![name isKindOfClass:NSString.class] || ![name length]) name = [element respondsToSelector:@selector(accessibilityTitle)] ? [element accessibilityTitle] : nil;
  if ([name isKindOfClass:NSString.class] && [name length]) {
    id value = [element respondsToSelector:@selector(accessibilityValue)] ? [element accessibilityValue] : nil;
    const NSRect at = [window convertRectFromScreen:[element accessibilityFrame]];
    [out addObject:@{@"role" : role ?: @"", @"name" : name, @"value" : [value isKindOfClass:NSString.class] ? value : @"", @"x" : @(at.origin.x),
                     @"y" : @(NSHeight(window.contentView.frame) - NSMaxY(at)), @"w" : @(at.size.width), @"h" : @(at.size.height)}];
  }
  if ([element respondsToSelector:@selector(accessibilityChildren)])
    for (id child in [element accessibilityChildren]) Collect(child, window, depth + 1, out);
}

static void PostKey(NSDictionary* e, NSEventType type) {
  NSWindow* window = NSApp.keyWindow ?: Window(e);
  NSString* characters = e[@"characters"] ?: @"";
  [NSApp postEvent:[NSEvent keyEventWithType:type
                                    location:NSZeroPoint
                               modifierFlags:[e[@"modifiers"] unsignedIntegerValue]
                                   timestamp:NSProcessInfo.processInfo.systemUptime
                                windowNumber:window.windowNumber
                                     context:nil
                                  characters:characters
                 charactersIgnoringModifiers:e[@"plain"] ?: characters
                                   isARepeat:NO
                                     keyCode:[e[@"code"] unsignedShortValue]]
           atStart:NO];
}

static void PostMouse(NSDictionary* e, NSEventType type) {
  static NSInteger number = 1000;
  const BOOL down = type == NSEventTypeLeftMouseDown || type == NSEventTypeRightMouseDown;
  if (down) ++number;
  NSWindow* window = Window(e);
  const NSPoint at = NSMakePoint([e[@"x"] doubleValue], NSHeight(window.contentView.frame) - [e[@"y"] doubleValue]);
  [NSApp postEvent:[NSEvent mouseEventWithType:type
                                      location:at
                                 modifierFlags:[e[@"modifiers"] unsignedIntegerValue]
                                     timestamp:NSProcessInfo.processInfo.systemUptime
                                  windowNumber:window.windowNumber
                                       context:nil
                                   eventNumber:number
                                    clickCount:[e[@"clicks"] integerValue]
                                      pressure:down ? 1 : 0]
           atStart:NO];
}

static void Post(NSDictionary* e) {
  NSDictionary* keys = @{@"keydown" : @(NSEventTypeKeyDown), @"keyup" : @(NSEventTypeKeyUp)};
  NSDictionary* mouse = @{@"down" : @(NSEventTypeLeftMouseDown), @"up" : @(NSEventTypeLeftMouseUp), @"rightdown" : @(NSEventTypeRightMouseDown),
                          @"rightup" : @(NSEventTypeRightMouseUp), @"move" : @(NSEventTypeMouseMoved)};
  NSString* type = e[@"type"];
  if (keys[type]) PostKey(e, [keys[type] unsignedIntegerValue]);
  if (mouse[type]) PostMouse(e, [mouse[type] unsignedIntegerValue]);
  // The character viewer (emoji) and dictation put text in outside of any key.
  NSView<NSTextInputClient>* view = (id)NSApp.keyWindow.firstResponder;
  if ([type isEqualToString:@"text"] && [view conformsToProtocol:@protocol(NSTextInputClient)])
    [view insertText:e[@"characters"] replacementRange:NSMakeRange(NSNotFound, 0)];
}

static NSDictionary* Do(NSDictionary* command) {
  NSString* op = command[@"op"];
  NSWindow* window = Window(command);
  NSView* content = window.contentView;
  if ([op isEqualToString:@"state"]) {
    NSMutableArray* windows = [NSMutableArray array];
    for (NSWindow* each in NSApp.orderedWindows)
      if (each.visible && [NSStringFromClass(each.class) isEqualToString:@"BrowserNativeWidgetWindow"]) [windows addObject:@(each.windowNumber)];
    NSMutableDictionary* state = [@{@"active" : @(NSApp.active), @"key" : @(window.keyWindow), @"window" : @(window.windowNumber), @"windows" : windows,
                                    @"frame" : NSStringFromRect(window.frame), @"zooms" : @(gZooms), @"lost" : @(gLost), @"height" : @(NSHeight(content.frame)),
                                    @"width" : @(NSWidth(content.frame)), @"responder" : NSStringFromClass(window.firstResponder.class)} mutableCopy];
    if (window.firstResponder == content && [content conformsToProtocol:@protocol(NSTextInputClient)]) {
      id<NSTextInputClient> client = (id)content;
      const NSRange selected = client.selectedRange;
      if (selected.location != NSNotFound) {
        state[@"text"] = [client attributedSubstringForProposedRange:NSMakeRange(0, 400) actualRange:nil].string ?: @"";
        state[@"selected"] = @[ @(selected.location), @(selected.length) ];
        state[@"marked"] = @(client.hasMarkedText);
      }
    }
    return state;
  }
  if ([op isEqualToString:@"things"]) {
    NSMutableArray* out = [NSMutableArray array];
    Collect(content, window, 0, out);
    return @{@"things" : out};
  }
  // Down a column of the window: "#" where a press is one on the title bar, "." on a view, "w" on a page.
  if ([op isEqualToString:@"column"]) {
    NSMutableString* map = [NSMutableString string];
    for (int y = [command[@"from"] intValue]; y < [command[@"to"] intValue]; y += [command[@"step"] intValue]) {
      NSView* hit = [content hitTest:NSMakePoint([command[@"x"] doubleValue], NSHeight(content.frame) - y)];
      [map appendString:!hit ? @"#" : hit == content ? @"." : @"w"];
    }
    return @{@"map" : map};
  }
  if ([op isEqualToString:@"play"]) {
    double at = 0;
    for (NSDictionary* event in command[@"events"]) {
      at += [event[@"after"] doubleValue];
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(at * NSEC_PER_MSEC)), dispatch_get_main_queue(), ^{ Post(event); });
    }
    return @{@"ms" : @(at)};
  }
  // Picks an item of the menu that is open, by its title.
  if ([op isEqualToString:@"menu"]) {
    for (NSMenuItem* item in gMenu.itemArray) {
      if (![item.title isEqualToString:command[@"title"]] || !item.enabled) continue;
      NSMenu* menu = gMenu;
      [menu cancelTrackingWithoutAnimation];
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 150 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ [menu performActionForItemAtIndex:[menu indexOfItem:item]]; });
      return @{@"picked" : @YES};
    }
    return @{@"titles" : [gMenu.itemArray valueForKey:@"title"] ?: @[]};
  }
  if ([op isEqualToString:@"activate"]) {
    [NSApp activateIgnoringOtherApps:YES];
    [window makeKeyAndOrderFront:nil];
  } else if ([op isEqualToString:@"away"]) {  // another app comes to the front, as with Cmd+Tab
    --gLost;
    [[NSRunningApplication runningApplicationsWithBundleIdentifier:@"com.apple.finder"].firstObject activateWithOptions:0];
  } else if ([op isEqualToString:@"frame"]) {
    [window setFrame:NSRectFromString(command[@"rect"]) display:YES];
  } else if ([op isEqualToString:@"inputmethod"]) {
    gInputMethod = [command[@"on"] boolValue];
    [gSpelling setString:@""];
  } else {
    return @{@"error" : @"unknown op"};
  }
  return @{};
}

static void Serve(NSString* path) {
  struct sockaddr_un address = {.sun_family = AF_UNIX};
  strlcpy(address.sun_path, path.fileSystemRepresentation, sizeof address.sun_path);
  unlink(address.sun_path);
  const int server = socket(AF_UNIX, SOCK_STREAM, 0);
  if (bind(server, (struct sockaddr*)&address, sizeof address) || listen(server, 4)) return;
  for (;;) {
    const int client = accept(server, NULL, NULL);
    FILE* in = client < 0 ? NULL : fdopen(client, "r");
    if (!in) continue;
    char* line = NULL;
    size_t capacity = 0;
    while (getline(&line, &capacity, in) > 0) {
      @autoreleasepool {
        NSDictionary* command = [NSJSONSerialization JSONObjectWithData:[NSData dataWithBytes:line length:strlen(line)] options:0 error:nil];
        __block NSDictionary* answer = nil;
        dispatch_sync(dispatch_get_main_queue(), ^{ answer = Do(command); });
        NSMutableData* out = [[NSJSONSerialization dataWithJSONObject:answer options:0 error:nil] mutableCopy];
        [out appendBytes:"\n" length:1];
        write(client, out.bytes, out.length);
      }
    }
    free(line);
    fclose(in);
  }
}

__attribute__((constructor)) static void Install(void) {
  @autoreleasepool {
    const char* path = getenv("CRESCENT_TEST_EVENTS");
    if (!path) return;
    unsetenv("DYLD_INSERT_LIBRARIES");  // (the helpers are sandboxed and need none of this)
    gSpelling = [NSMutableString string];
    CountZoom(NSWindow.class, @selector(performZoom:));
    CountZoom(NSWindow.class, NSSelectorFromString(@"_zoomFill:"));
    CountZoom(NSWindow.class, @selector(performMiniaturize:));
    [NSNotificationCenter.defaultCenter addObserverForName:NSMenuDidBeginTrackingNotification object:nil queue:nil usingBlock:^(NSNotification* note) { gMenu = note.object; }];
    [NSNotificationCenter.defaultCenter addObserverForName:NSApplicationDidResignActiveNotification object:nil queue:nil usingBlock:^(NSNotification* note) { ++gLost; }];
    SEL interpret = @selector(interpretKeyEvents:);
    Method method = class_getInstanceMethod(NSView.class, interpret);
    IMP before = method_getImplementation(method);
    method_setImplementation(method, imp_implementationWithBlock(^(NSResponder* me, NSArray<NSEvent*>* events) {
      if (gInputMethod && [me conformsToProtocol:@protocol(NSTextInputClient)] && InputMethodKey((id)me, events.firstObject)) return;
      ((void (*)(id, SEL, id))before)(me, interpret, events);
    }));
    NSString* socket = @(path);
    [NSThread detachNewThreadWithBlock:^{ Serve(socket); }];
  }
}
