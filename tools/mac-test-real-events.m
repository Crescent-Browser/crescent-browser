// Copyright 2026 Crescent Authors. MIT License.
// Real key and mouse events for a QA run of the macOS browser, loaded with DYLD_INSERT_LIBRARIES into an ad-hoc signed test copy. It builds NSEvents
// with characters, key codes and click counts and posts them to the browser's own window ([NSApp postEvent:atStart:]), so they take the whole way a
// person's take: the key window, AppKit's text input, the window's hit test, the views. Events of a driver from outside and text put in through
// accessibility do not: a test with those passed while no letter could be typed into a tab's name (docs/implementation-status.md).
// It listens on the unix socket named by CRESCENT_TEST_EVENTS (a line of JSON in, a line of JSON out) and does nothing without that variable.
// Used by tools/chromium-rename-real-keys-qa.mjs, which says what the commands are for.
// Build: xcrun clang -dynamiclib -fobjc-arc -framework AppKit -o test-events.dylib tools/mac-test-real-events.m
#import <AppKit/AppKit.h>
#import <dlfcn.h>
#import <objc/runtime.h>
#import <sys/socket.h>
#import <sys/un.h>

static int gZooms, gFills, gMinimizes;  // times a window was asked for each, the three things a double click on a title bar can do
static int gViewPresses, gBarPresses;  // left presses that came to a view, and to what the window takes for its title bar
static NSMutableSet<NSNumber*>* gPosted;  // the numbers of the presses posted here
static NSMutableArray* gForeign;   // where presses landed that were not (somebody uses the computer's mouse, or another program does)
static NSUInteger gHeld;           // the mouse buttons held down by posted events, as +[NSEvent pressedMouseButtons] has them
static BOOL gHoldsButton;          // the last "play" asked that they count as held
static NSMutableArray* gLanded;    // where each left press of the last "play" landed in the sidebar's lists (Landed)
static int gPageTook;              // times a page's view was given the keyboard
static int gLost;                  // times another app came to the front without "away"
static NSString* gTitleBarAction;  // stands for AppleActionOnDoubleClick, when set
static NSMenu* gMenu;              // the menu that is open
static BOOL gInputMethod;          // the stand-in for an input method is on (InputMethodKey)
static NSMutableString* gSpelling; // what it has marked

static void Count(Class cls, SEL selector, int* times) {
  Method method = class_getInstanceMethod(cls, selector);
  if (!method) return;
  IMP before = method_getImplementation(method);
  method_setImplementation(method, imp_implementationWithBlock(^(id me, id sender) {
    ++*times;
    ((void (*)(id, SEL, id))before)(me, selector, sender);
  }));
}

static void Collect(id element, NSWindow* window, int depth, NSMutableArray* out);

// The tab's row under a point of the window (by its accessible frame; none: no name), and how tall the last list of tabs is just now.
static NSDictionary* Landed(NSWindow* window, NSPoint at) {
  __block NSString* name = @"";
  __block double list = 0;
  __block void (^look)(id, int);
  void (^walk)(id, int) = ^(id element, int depth) {
    if (depth > 40 || ![element respondsToSelector:@selector(accessibilityChildren)]) return;
    for (id child in [element accessibilityChildren]) {
      if (![child respondsToSelector:@selector(accessibilityRole)] || [[child accessibilityRole] isEqualToString:@"AXWebArea"]) continue;
      if ([[child accessibilityRole] isEqualToString:NSAccessibilityRadioButtonRole]) {
        list = NSHeight([element accessibilityFrame]);
        if (NSPointInRect(at, [window convertRectFromScreen:[child accessibilityFrame]])) name = [child accessibilityLabel] ?: [child accessibilityTitle] ?: @"";
      }
      look(child, depth + 1);
    }
  };
  look = walk;
  walk(window.contentView, 0);
  look = nil;
  return @{@"name" : name, @"list" : @(list)};
}

// Where each left press lands, as the window itself asks, and when a page's view gets the keyboard.
static void WatchWindows(void) {
  Class window = NSClassFromString(@"NativeWidgetMacNSWindow") ?: NSWindow.class;
  SEL send = @selector(sendEvent:), make = @selector(makeFirstResponder:);
  Method sending = class_getInstanceMethod(window, send), making = class_getInstanceMethod(NSWindow.class, make);
  IMP sent = method_getImplementation(sending), made = method_getImplementation(making);
  method_setImplementation(sending, imp_implementationWithBlock(^(NSWindow* me, NSEvent* event) {
    if ((event.type == NSEventTypeLeftMouseDown || event.type == NSEventTypeRightMouseDown) && ![gPosted containsObject:@(event.eventNumber)])
      [gForeign addObject:NSStringFromPoint(NSMakePoint(event.locationInWindow.x, NSHeight(me.contentView.frame) - event.locationInWindow.y))];
    if (event.type == NSEventTypeLeftMouseDown) {
      ++*([me.contentView hitTest:event.locationInWindow] ? &gViewPresses : &gBarPresses);
      if (gLanded) [gLanded addObject:Landed(me, event.locationInWindow)];
    }
    ((void (*)(id, SEL, id))sent)(me, send, event);
  }));
  method_setImplementation(making, imp_implementationWithBlock(^BOOL(NSWindow* me, NSResponder* to) {
    if ([NSStringFromClass(to.class) isEqualToString:@"RenderWidgetHostViewCocoa"]) ++gPageTook;
    return ((BOOL (*)(id, SEL, id))made)(me, make, to);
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
  return NSApp.mainWindow ?: NSApp.windows.firstObject;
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
                                   isARepeat:[e[@"repeat"] boolValue]
                                     keyCode:[e[@"code"] unsignedShortValue]]
           atStart:NO];
}

static void PostMouse(NSDictionary* e, NSEventType type) {
  static NSInteger number = 1000;  // (each event its own: nothing may count on a press and its release having one number)
  const BOOL down = type == NSEventTypeLeftMouseDown || type == NSEventTypeRightMouseDown || type == NSEventTypeOtherMouseDown;
  const NSUInteger button = type == NSEventTypeLeftMouseDown || type == NSEventTypeLeftMouseUp ? 1 : type == NSEventTypeOtherMouseDown || type == NSEventTypeOtherMouseUp ? 4 : 2;
  if (type != NSEventTypeMouseMoved && (gHoldsButton || !down)) gHeld = down ? gHeld | button : gHeld & ~button;
  if (down) [gPosted addObject:@(number + 1)];
  NSWindow* window = Window(e);
  const NSPoint at = NSMakePoint([e[@"x"] doubleValue], NSHeight(window.contentView.frame) - [e[@"y"] doubleValue]);
  [NSApp postEvent:[NSEvent mouseEventWithType:type
                                      location:at
                                 modifierFlags:[e[@"modifiers"] unsignedIntegerValue]
                                     timestamp:NSProcessInfo.processInfo.systemUptime
                                  windowNumber:window.windowNumber
                                       context:nil
                                   eventNumber:++number
                                    clickCount:[e[@"clicks"] integerValue]
                                      pressure:down ? 1 : 0]
           atStart:NO];
}

static void Post(NSDictionary* e) {
  NSDictionary* keys = @{@"keydown" : @(NSEventTypeKeyDown), @"keyup" : @(NSEventTypeKeyUp)};
  NSDictionary* mouse = @{@"down" : @(NSEventTypeLeftMouseDown), @"up" : @(NSEventTypeLeftMouseUp), @"rightdown" : @(NSEventTypeRightMouseDown),
                          @"rightup" : @(NSEventTypeRightMouseUp), @"move" : @(NSEventTypeMouseMoved),
                          @"middledown" : @(NSEventTypeOtherMouseDown), @"middleup" : @(NSEventTypeOtherMouseUp)};
  NSString* type = e[@"type"];
  if (keys[type]) PostKey(e, [keys[type] unsignedIntegerValue]);
  if (mouse[type]) PostMouse(e, [mouse[type] unsignedIntegerValue]);
  if ([type isEqualToString:@"activate"]) [Window(e) makeKeyAndOrderFront:nil];  // (another window of the browser, at once)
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
    // Dialogs and bubbles: what else the browser shows a window for (a tab's preview and a menu too), frontmost first.
    NSMutableArray* others = [NSMutableArray array];
    for (NSWindow* each in NSApp.orderedWindows)
      if (each.visible && each.alphaValue > 0 && ![NSStringFromClass(each.class) isEqualToString:@"BrowserNativeWidgetWindow"] && NSWidth(each.frame) > 150 && NSHeight(each.frame) > 60)
        [others addObject:@{@"window" : @(each.windowNumber), @"title" : each.title ?: @"", @"class" : NSStringFromClass(each.class), @"frame" : NSStringFromRect(each.frame)}];
    NSMutableDictionary* state = [@{@"active" : @(NSApp.active), @"key" : @(window.keyWindow), @"window" : @(window.windowNumber), @"windows" : windows, @"others" : others,
                                    @"frame" : NSStringFromRect(window.frame), @"zooms" : @(gZooms), @"fills" : @(gFills), @"minimizes" : @(gMinimizes),
                                    @"viewPresses" : @(gViewPresses), @"barPresses" : @(gBarPresses), @"pageTook" : @(gPageTook), @"foreign" : [gForeign copy],
                                    @"fullscreen" : @((window.styleMask & NSWindowStyleMaskFullScreen) != 0), @"lost" : @(gLost), @"height" : @(NSHeight(content.frame)),
                                    @"width" : @(NSWidth(content.frame)), @"responder" : NSStringFromClass(window.firstResponder.class) ?: @""} mutableCopy];
    // The text in whatever has the keyboard (the command bar has a window of its own).
    id<NSTextInputClient> typing = (id)NSApp.keyWindow.firstResponder;
    if ([typing isKindOfClass:NSClassFromString(@"BridgedContentView")]) {
      NSString* text = [typing attributedSubstringForProposedRange:NSMakeRange(0, 400) actualRange:nil].string ?: @"";
      const NSRange chosen = typing.selectedRange;
      state[@"keyText"] = text;
      // (without the end a command bar proposes, which is selected)
      state[@"keyTyped"] = chosen.location != NSNotFound && chosen.length && NSMaxRange(chosen) == text.length ? [text substringToIndex:chosen.location] : text;
    }
    if (gLanded) state[@"landed"] = [gLanded copy];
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
    gHoldsButton = [command[@"holds"] boolValue];
    gLanded = [command[@"watch"] boolValue] ? [NSMutableArray array] : nil;
    for (NSDictionary* event in command[@"events"]) {
      at += [event[@"after"] doubleValue];
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(at * NSEC_PER_MSEC)), dispatch_get_main_queue(), ^{ Post(event); });
    }
    return @{@"ms" : @(at)};
  }
  if ([op isEqualToString:@"landed"])
    return Landed(window, NSMakePoint([command[@"x"] doubleValue], NSHeight(content.frame) - [command[@"y"] doubleValue]));
  // Picks an item of the menu that is open, by its title, or by the titles on the way to it.
  if ([op isEqualToString:@"menu"]) {
    NSMenu* menu = gMenu;
    NSMenuItem* item = nil;
    for (NSString* title in command[@"path"]) {
      menu = item ? item.submenu : menu;
      if ([menu.delegate respondsToSelector:@selector(menuNeedsUpdate:)]) [menu.delegate menuNeedsUpdate:menu];
      item = [menu itemWithTitle:title];
    }
    if (!item) return @{@"titles" : [menu.itemArray valueForKey:@"title"] ?: @[], @"enabled" : [menu.itemArray valueForKey:@"enabled"] ?: @[]};
    [gMenu cancelTrackingWithoutAnimation];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 150 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ [menu performActionForItemAtIndex:[menu indexOfItem:item]]; });
    return @{@"picked" : @YES};
  }
  if ([op isEqualToString:@"activate"]) {
    [NSApp activateIgnoringOtherApps:YES];
    [window makeKeyAndOrderFront:nil];
  } else if ([op isEqualToString:@"away"]) {  // another app comes to the front, as with Cmd+Tab
    --gLost;
    [[NSRunningApplication runningApplicationsWithBundleIdentifier:@"com.apple.finder"].firstObject activateWithOptions:0];
  } else if ([op isEqualToString:@"frame"]) {
    [window setFrame:NSRectFromString(command[@"rect"]) display:YES];
  } else if ([op isEqualToString:@"fullscreen"]) {
    [window toggleFullScreen:nil];
  } else if ([op isEqualToString:@"unminimize"]) {
    for (NSWindow* each in NSApp.windows) if (each.miniaturized) [each deminiaturize:nil];
  } else if ([op isEqualToString:@"titlebar"]) {
    // What the setting for a double click on a title bar says, for this process only: the computer's own setting is not touched.
    gTitleBarAction = command[@"action"];
  } else if ([op isEqualToString:@"wheel"]) {
    // A turn of the wheel over a point of the window (a CGEvent: NSEvent makes none).
    const NSPoint screen = [window convertPointToScreen:NSMakePoint([command[@"x"] doubleValue], NSHeight(content.frame) - [command[@"y"] doubleValue])];
    CGEventRef turn = CGEventCreateScrollWheelEvent(NULL, kCGScrollEventUnitPixel, 1, [command[@"by"] intValue]);
    CGEventSetLocation(turn, CGPointMake(screen.x, NSMaxY(NSScreen.screens.firstObject.frame) - screen.y));
    CGEventSetIntegerValueField(turn, 51, window.windowNumber);  // (the window it is for)
    // (where in that window: not in the public headers)
    void (*locate)(CGEventRef, CGPoint) = dlsym(RTLD_DEFAULT, "CGEventSetWindowLocation");
    if (locate) locate(turn, CGPointMake([command[@"x"] doubleValue], NSHeight(window.frame) - NSHeight(content.frame) + [command[@"y"] doubleValue]));
    NSEvent* event = [NSEvent eventWithCGEvent:turn];
    CFRelease(turn);
    [NSApp postEvent:event atStart:NO];
    return @{@"window" : @(event.windowNumber), @"at" : NSStringFromPoint(event.locationInWindow)};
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
    gPosted = [NSMutableSet set];
    gForeign = [NSMutableArray array];
    Count(NSWindow.class, @selector(performZoom:), &gZooms);
    Count(NSWindow.class, NSSelectorFromString(@"_zoomFill:"), &gFills);
    Count(NSWindow.class, @selector(performMiniaturize:), &gMinimizes);
    WatchWindows();
    // A button held down by posted events is held for whoever asks, when "play" says so (a long press). Not always: the computer's own pointer is
    // somewhere else, and the browser would take that for a long drag and tear the pressed tab off into a window of its own.
    Method held = class_getClassMethod(NSEvent.class, @selector(pressedMouseButtons));
    IMP asked = method_getImplementation(held);
    method_setImplementation(held, imp_implementationWithBlock(^NSUInteger(id me) { return gHeld | ((NSUInteger (*)(id, SEL))asked)(me, @selector(pressedMouseButtons)); }));
    SEL read = @selector(stringForKey:);
    Method reading = class_getInstanceMethod(NSUserDefaults.class, read);
    IMP stored = method_getImplementation(reading);
    method_setImplementation(reading, imp_implementationWithBlock(^NSString*(NSUserDefaults* me, NSString* name) {
      if (gTitleBarAction && [name isEqualToString:@"AppleActionOnDoubleClick"]) return gTitleBarAction;
      return ((NSString* (*)(id, SEL, id))stored)(me, read, name);
    }));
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
