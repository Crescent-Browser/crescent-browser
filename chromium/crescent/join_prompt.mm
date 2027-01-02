// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/join_prompt.h"

#import <AppKit/AppKit.h>

#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/strings/sys_string_conversions.h"
#include "base/task/sequenced_task_runner.h"

// A window of its own, as large as Welcome (until 0.1.6 it was an NSAlert, 260 points wide, which is easily overlooked on a large screen). It is not modal: the browser goes on, and the person
// answers when they like. It never takes the keyboard by itself; a click in it gives it the keys, and then Return is Allow and Esc is Don’t Allow.
@interface CrescentJoinPrompt : NSObject
- (instancetype)initWithText:(const crescent::phone_sync::JoinPromptText&)text answer:(base::OnceCallback<void(bool)>)answer;
- (void)show;
- (void)close;
@end

namespace {

NSTextField* Label(NSString* text, NSFont* font, NSColor* color, CGFloat width) {
  NSTextField* label = [NSTextField wrappingLabelWithString:text];
  label.font = font;
  label.textColor = color;
  label.alignment = NSTextAlignmentCenter;
  label.selectable = NO;
  label.translatesAutoresizingMaskIntoConstraints = NO;
  [label.widthAnchor constraintLessThanOrEqualToConstant:width].active = YES;
  label.preferredMaxLayoutWidth = width;
  return label;
}

NSButton* Button(NSString* title, id target, SEL action, NSString* key) {
  NSButton* button = [NSButton buttonWithTitle:title target:target action:action];
  button.controlSize = NSControlSizeLarge;
  button.font = [NSFont systemFontOfSize:17 weight:NSFontWeightMedium];
  button.keyEquivalent = key;
  button.translatesAutoresizingMaskIntoConstraints = NO;
  [button.widthAnchor constraintGreaterThanOrEqualToConstant:200].active = YES;
  [button.heightAnchor constraintGreaterThanOrEqualToConstant:44].active = YES;
  return button;
}

}  // namespace

@implementation CrescentJoinPrompt {
  NSPanel* __strong _panel;
  base::OnceCallback<void(bool)> _answer;
}

- (instancetype)initWithText:(const crescent::phone_sync::JoinPromptText&)text answer:(base::OnceCallback<void(bool)>)answer {
  if ((self = [super init])) {
    _answer = std::move(answer);
    const NSRect free = NSScreen.mainScreen ? NSScreen.mainScreen.visibleFrame : NSMakeRect(0, 0, 1280, 800);
    const CGFloat width = MIN(crescent::phone_sync::kJoinPromptWidth, free.size.width * crescent::phone_sync::kJoinPromptShareOfScreen);
    const CGFloat height = MIN(crescent::phone_sync::kJoinPromptHeight, free.size.height * crescent::phone_sync::kJoinPromptShareOfScreen);
    _panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, width, height)
                                        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskFullSizeContentView
                                          backing:NSBackingStoreBuffered
                                            defer:NO];
    _panel.titlebarAppearsTransparent = YES;
    _panel.titleVisibility = NSWindowTitleHidden;
    _panel.movableByWindowBackground = YES;
    NSView* content = _panel.contentView;
    const CGFloat column = MIN(640, width - 96);

    NSImageView* icon = [NSImageView imageViewWithImage:NSApp.applicationIconImage];
    icon.imageScaling = NSImageScaleProportionallyUpOrDown;
    icon.translatesAutoresizingMaskIntoConstraints = NO;
    [icon.widthAnchor constraintEqualToConstant:112].active = YES;
    [icon.heightAnchor constraintEqualToConstant:112].active = YES;
    icon.accessibilityElement = NO;
    NSTextField* title = Label(base::SysUTF16ToNSString(text.title), [NSFont systemFontOfSize:32 weight:NSFontWeightBold], NSColor.labelColor, column);
    NSTextField* body = Label(base::SysUTF16ToNSString(text.text), [NSFont systemFontOfSize:17], NSColor.secondaryLabelColor, column);
    NSMutableArray<NSView*>* rows = [NSMutableArray arrayWithArray:@[ icon, title, body ]];
    if (!text.number.empty()) {
      [rows addObject:Label(base::SysUTF16ToNSString(text.caption), [NSFont systemFontOfSize:15 weight:NSFontWeightMedium], NSColor.secondaryLabelColor, column)];
      [rows addObject:Label(base::SysUTF16ToNSString(text.number), [NSFont monospacedDigitSystemFontOfSize:60 weight:NSFontWeightSemibold], NSColor.labelColor, column)];
    }
    NSStackView* words = [NSStackView stackViewWithViews:rows];
    words.orientation = NSUserInterfaceLayoutOrientationVertical;
    words.alignment = NSLayoutAttributeCenterX;
    words.spacing = 20;
    if (rows.count > 3) {
      [words setCustomSpacing:36 afterView:body];
      [words setCustomSpacing:4 afterView:rows[3]];
    }
    words.translatesAutoresizingMaskIntoConstraints = NO;

    NSButton* refuse = Button(@"Don’t Allow", self, @selector(refuse:), @"\e");
    NSButton* allow = Button(@"Allow", self, @selector(allow:), @"\r");
    NSStackView* buttons = [NSStackView stackViewWithViews:@[ refuse, allow ]];
    buttons.spacing = 16;
    buttons.translatesAutoresizingMaskIntoConstraints = NO;

    [content addSubview:words];
    [content addSubview:buttons];
    NSLayoutConstraint* middle = [words.centerYAnchor constraintEqualToAnchor:content.centerYAnchor constant:-36];
    middle.priority = NSLayoutPriorityDefaultHigh;
    [NSLayoutConstraint activateConstraints:@[
      [words.centerXAnchor constraintEqualToAnchor:content.centerXAnchor], middle,
      [words.topAnchor constraintGreaterThanOrEqualToAnchor:content.topAnchor constant:28],
      [buttons.topAnchor constraintGreaterThanOrEqualToAnchor:words.bottomAnchor constant:24],
      [buttons.centerXAnchor constraintEqualToAnchor:content.centerXAnchor],
      [buttons.bottomAnchor constraintEqualToAnchor:content.bottomAnchor constant:-40],
    ]];
    _panel.title = base::SysUTF16ToNSString(text.title);  // (not drawn; this is what VoiceOver and the window list say)
  }
  return self;
}

- (void)show {
  _panel.floatingPanel = YES;
  _panel.becomesKeyOnlyIfNeeded = NO;
  _panel.level = NSFloatingWindowLevel;
  _panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
  _panel.hidesOnDeactivate = NO;
  _panel.releasedWhenClosed = NO;
  [_panel layoutIfNeeded];
  [_panel center];
  [_panel orderFrontRegardless];
  [NSApp requestUserAttention:NSInformationalRequest];
}

- (void)close {
  _answer.Reset();
  [_panel orderOut:nil];
  _panel = nil;
}

- (void)finish:(bool)allow {
  base::OnceCallback<void(bool)> answer = std::move(_answer);
  [self close];
  if (answer) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(std::move(answer), allow));
  }
}

- (void)allow:(id)sender {
  [self finish:true];
}

- (void)refuse:(id)sender {
  [self finish:false];
}

@end

namespace crescent::phone_sync {
namespace {
CrescentJoinPrompt* __strong g_prompt = nil;
}  // namespace

void ShowJoinPrompt(const JoinPromptText& text, base::OnceCallback<void(bool)> answer) {
  CloseJoinPrompt();
  g_prompt = [[CrescentJoinPrompt alloc] initWithText:text answer:std::move(answer)];
  [g_prompt show];
}

void CloseJoinPrompt() {
  [g_prompt close];
  g_prompt = nil;
}

}  // namespace crescent::phone_sync
