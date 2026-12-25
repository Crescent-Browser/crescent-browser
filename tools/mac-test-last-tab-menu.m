// Copyright 2026 Crescent Authors. MIT License.
// Run named menu actions inside the packaged test browser. No system events.
#import <AppKit/AppKit.h>

__attribute__((constructor)) static void InstallMenuProbe(void) {
  const char* request = getenv("CRESCENT_TEST_LAST_TAB_MENU");
  if (!request || strcmp(getprogname(), "Crescent Browser") != 0) return;
  @autoreleasepool {
    NSString* path = [NSString stringWithUTF8String:request];
    static dispatch_source_t timer;
    timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
    dispatch_source_set_timer(timer, DISPATCH_TIME_NOW, NSEC_PER_SEC / 10, NSEC_PER_SEC / 100);
    dispatch_source_set_event_handler(timer, ^{
      NSString* action = [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:NULL];
      if (!action) return;
      [[NSFileManager defaultManager] removeItemAtPath:path error:NULL];
      NSDictionary* menus = @{@"popup": @"File", @"window": @"File", @"home": @"History", @"favorite": @"Tab", @"bookmark": @"Bookmarks"};
      NSString* menuTitle = menus[action];
      if (!menuTitle) return;
      NSMenu* menu = [NSApp.mainMenu itemWithTitle:menuTitle].submenu;
      if ([menu.delegate respondsToSelector:@selector(menuNeedsUpdate:)])
        [menu.delegate menuNeedsUpdate:menu];
      [menu update];
      NSDictionary* commands = @{@"popup": @34012, @"window": @34000, @"home": @33003, @"favorite": @2177};
      NSNumber* command = commands[action];
      NSMenuItem* item = command ? [menu itemWithTag:command.integerValue] : [menu itemWithTitle:@"Last Tab Smoke Bookmark"];
      BOOL close = [action isEqualToString:@"popup"];
      NSString* outcome = @"menu item unavailable";
      if (item.enabled && !item.hidden &&
          (!close || ([item.keyEquivalent isEqualToString:@"w"] &&
                      item.keyEquivalentModifierMask == NSEventModifierFlagCommand))) {
        [menu performActionForItemAtIndex:[menu indexOfItem:item]];
        outcome = @"invoked";
      } else {
        outcome = [NSString stringWithFormat:@"menu=%@ item=%@ key=%@ modifiers=%lu enabled=%d hidden=%d",
            menu.title, item.title, item.keyEquivalent, (unsigned long)item.keyEquivalentModifierMask,
            item.enabled, item.hidden];
      }
      [outcome writeToFile:[path stringByAppendingString:@".result"] atomically:YES
                  encoding:NSUTF8StringEncoding error:NULL];
    });
    dispatch_resume(timer);
  }
}
