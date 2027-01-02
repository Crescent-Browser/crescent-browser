// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/join_prompt.h"

#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/strings/sys_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"

// A window of its own, as large as Welcome (until 0.1.6 it was an NSAlert, 260 points wide, which is easily overlooked on a large screen). It is not modal: the browser goes on, and the person
// answers when they like. It never takes the keyboard by itself. A click in it, or moving it aside, gives it the keys:
// Esc is then Don’t Allow, and Return does nothing, so that a Return meant for something else does not hand the library over.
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
  button.bezelStyle = NSBezelStyleFlexiblePush;  // (the usual push button keeps its own height, whatever the constraint says)
  button.font = [NSFont systemFontOfSize:17 weight:NSFontWeightMedium];
  button.keyEquivalent = key;
  button.translatesAutoresizingMaskIntoConstraints = NO;
  [button.widthAnchor constraintGreaterThanOrEqualToConstant:200].active = YES;
  [button.heightAnchor constraintGreaterThanOrEqualToConstant:44].active = YES;
  return button;
}

}  // namespace

// "Allow" in the accent colour. AppKit colours a button only in the window that has the keys, and this one does not take them: both buttons would be grey, so this one paints itself.
@interface CrescentAllowButton : NSButton
@end

@implementation CrescentAllowButton

- (NSBezierPath*)shape {
  const CGFloat radius = NSHeight(self.bounds) / 2;
  return [NSBezierPath bezierPathWithRoundedRect:self.bounds xRadius:radius yRadius:radius];
}

- (void)drawRect:(NSRect)dirty {
  NSColor* fill = NSColor.controlAccentColor;
  if (self.highlighted) fill = [fill shadowWithLevel:0.2] ?: fill;
  [fill setFill];
  [[self shape] fill];
  NSAttributedString* title = self.attributedTitle;
  const NSSize size = title.size;
  [title drawAtPoint:NSMakePoint(NSMidX(self.bounds) - size.width / 2, NSMidY(self.bounds) - size.height / 2)];
}

- (NSRect)focusRingMaskBounds {
  return self.bounds;
}

- (void)drawFocusRingMask {
  [[self shape] fill];
}

@end

// The rounded box behind the number, in the person's accent colour; its colours follow light and dark.
@interface CrescentNumberBox : NSView
- (instancetype)initWithNumber:(NSString*)number compact:(BOOL)compact;
@end

@implementation CrescentNumberBox

- (instancetype)initWithNumber:(NSString*)number compact:(BOOL)compact {
  if ((self = [super initWithFrame:NSZeroRect])) {
    self.wantsLayer = YES;
    self.translatesAutoresizingMaskIntoConstraints = NO;
    NSTextField* label = [NSTextField labelWithString:number];
    label.font = [NSFont monospacedDigitSystemFontOfSize:compact ? 40 : 64 weight:NSFontWeightSemibold];
    label.textColor = NSColor.labelColor;
    label.translatesAutoresizingMaskIntoConstraints = NO;
    [self addSubview:label];
    [NSLayoutConstraint activateConstraints:@[
      [label.topAnchor constraintEqualToAnchor:self.topAnchor constant:compact ? 6 : 12],
      [label.bottomAnchor constraintEqualToAnchor:self.bottomAnchor constant:compact ? -6 : -12],
      [label.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:44],
      [label.trailingAnchor constraintEqualToAnchor:self.trailingAnchor constant:-44],
    ]];
  }
  return self;
}

- (BOOL)wantsUpdateLayer {
  return YES;
}

- (void)updateLayer {
  self.layer.cornerRadius = 20;
  self.layer.cornerCurve = kCACornerCurveContinuous;
  self.layer.backgroundColor = [NSColor.controlAccentColor colorWithAlphaComponent:0.16].CGColor;
  self.layer.borderColor = [NSColor.controlAccentColor colorWithAlphaComponent:0.35].CGColor;
  self.layer.borderWidth = 1;
}

@end

@implementation CrescentJoinPrompt {
  NSPanel* __strong _panel;
  NSRect _free;  // the free area of the screen it is for: the one the person works on
  base::TimeTicks _shown;
  base::OnceCallback<void(bool)> _answer;
}

- (instancetype)initWithText:(const crescent::phone_sync::JoinPromptText&)text answer:(base::OnceCallback<void(bool)>)answer {
  if ((self = [super init])) {
    _answer = std::move(answer);
    NSScreen* const screen = NSScreen.mainScreen ?: NSScreen.screens.firstObject;
    _free = screen ? screen.visibleFrame : NSMakeRect(0, 0, 1280, 800);
    const CGFloat width = MIN(crescent::phone_sync::kJoinPromptWidth, _free.size.width * crescent::phone_sync::kJoinPromptShareOfScreen);
    const CGFloat height = MIN(crescent::phone_sync::kJoinPromptHeight, _free.size.height * crescent::phone_sync::kJoinPromptShareOfScreen);
    _panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, width, height)
                                        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskFullSizeContentView
                                          backing:NSBackingStoreBuffered
                                            defer:NO];
    _panel.titlebarAppearsTransparent = YES;
    _panel.titleVisibility = NSWindowTitleHidden;
    _panel.movableByWindowBackground = YES;
    NSView* content = _panel.contentView;
    const CGFloat column = MIN(640, width - 96), wide = MIN(880, width - 96);
    const BOOL compact = height < crescent::phone_sync::kJoinPromptCompactBelow;

    NSImageView* icon = [NSImageView imageViewWithImage:NSApp.applicationIconImage];
    icon.imageScaling = NSImageScaleProportionallyUpOrDown;
    icon.translatesAutoresizingMaskIntoConstraints = NO;
    [icon.widthAnchor constraintEqualToConstant:compact ? 64 : 112].active = YES;
    [icon.heightAnchor constraintEqualToConstant:compact ? 64 : 112].active = YES;
    icon.cell.accessibilityElement = NO;  // (the cell is what accessibility sees of an image view)
    NSTextField* title = Label(base::SysUTF16ToNSString(text.title), [NSFont systemFontOfSize:compact ? 26 : 42 weight:NSFontWeightBold], NSColor.labelColor, wide);
    NSTextField* body = Label(base::SysUTF16ToNSString(text.text), [NSFont systemFontOfSize:compact ? 14 : 17], NSColor.secondaryLabelColor, column);
    NSMutableArray<NSView*>* rows = [NSMutableArray arrayWithArray:@[ icon, title, body ]];
    if (!text.number.empty()) {
      [rows addObject:Label(base::SysUTF16ToNSString(text.caption), [NSFont systemFontOfSize:15 weight:NSFontWeightMedium], NSColor.secondaryLabelColor, column)];
      [rows addObject:[[CrescentNumberBox alloc] initWithNumber:base::SysUTF16ToNSString(text.number) compact:compact]];
    }
    NSStackView* words = [NSStackView stackViewWithViews:rows];
    words.orientation = NSUserInterfaceLayoutOrientationVertical;
    words.alignment = NSLayoutAttributeCenterX;
    words.spacing = compact ? 10 : 20;
    if (rows.count > 3) {
      [words setCustomSpacing:compact ? 16 : 36 afterView:body];
      [words setCustomSpacing:compact ? 8 : 14 afterView:rows[3]];
    }
    words.translatesAutoresizingMaskIntoConstraints = NO;

    NSButton* refuse = Button(@"Don’t Allow", self, @selector(refuse:), @"\e");
    NSButton* allow = [CrescentAllowButton buttonWithTitle:@"Allow" target:self action:@selector(allow:)];
    allow.bordered = NO;
    allow.font = refuse.font;
    allow.attributedTitle = [[NSAttributedString alloc] initWithString:allow.title
                                                            attributes:@{NSForegroundColorAttributeName : NSColor.alternateSelectedControlTextColor, NSFontAttributeName : allow.font}];
    allow.translatesAutoresizingMaskIntoConstraints = NO;
    NSStackView* buttons = [NSStackView stackViewWithViews:@[ refuse, allow ]];
    buttons.spacing = 16;
    buttons.translatesAutoresizingMaskIntoConstraints = NO;

    [content addSubview:words];
    [content addSubview:buttons];
    NSLayoutConstraint* middle = [words.centerYAnchor constraintEqualToAnchor:content.centerYAnchor constant:compact ? -28 : -36];
    middle.priority = NSLayoutPriorityDefaultHigh;
    [NSLayoutConstraint activateConstraints:@[
      [words.centerXAnchor constraintEqualToAnchor:content.centerXAnchor], middle,
      [words.topAnchor constraintGreaterThanOrEqualToAnchor:content.topAnchor constant:compact ? 16 : 28],
      [buttons.topAnchor constraintGreaterThanOrEqualToAnchor:words.bottomAnchor constant:compact ? 14 : 24],
      [allow.widthAnchor constraintEqualToAnchor:refuse.widthAnchor], [allow.heightAnchor constraintEqualToAnchor:refuse.heightAnchor],
      [buttons.centerXAnchor constraintEqualToAnchor:content.centerXAnchor],
      [buttons.bottomAnchor constraintEqualToAnchor:content.bottomAnchor constant:compact ? -20 : -40],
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
  // (not -center, which takes the screen the window happens to be on)
  const NSSize size = _panel.frame.size;
  [_panel setFrameOrigin:NSMakePoint(round(NSMidX(_free) - size.width / 2), round(NSMidY(_free) - size.height / 2))];
  [_panel orderFrontRegardless];
  _shown = base::TimeTicks::Now();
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

// It comes by itself, over whatever is in front: a click that was already on its way to something else is no answer.
- (BOOL)justShown {
  return base::TimeTicks::Now() - _shown < base::Seconds(1);
}

- (void)allow:(id)sender {
  if ([self justShown]) return;
  [self finish:true];
}

- (void)refuse:(id)sender {
  if ([self justShown]) return;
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
