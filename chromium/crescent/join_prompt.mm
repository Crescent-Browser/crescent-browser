// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/join_prompt.h"

#import <AppKit/AppKit.h>

#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/strings/sys_string_conversions.h"
#include "base/task/sequenced_task_runner.h"

// An NSAlert gives the system's own look (icon, type, button order and colours) on every macOS. Its window is shown on its own instead of through runModal, which would stop the browser until the
// person answers.
@interface CrescentJoinPrompt : NSObject
- (instancetype)initWithTitle:(NSString*)title text:(NSString*)text answer:(base::OnceCallback<void(bool)>)answer;
- (void)show;
- (void)close;
@end

@implementation CrescentJoinPrompt {
  NSAlert* __strong _alert;
  base::OnceCallback<void(bool)> _answer;
}

- (instancetype)initWithTitle:(NSString*)title text:(NSString*)text answer:(base::OnceCallback<void(bool)>)answer {
  if ((self = [super init])) {
    _answer = std::move(answer);
    _alert = [[NSAlert alloc] init];
    _alert.messageText = title;
    _alert.informativeText = text;
    NSButton* allow = [_alert addButtonWithTitle:@"Allow"];
    allow.target = self;
    allow.action = @selector(allow:);
    NSButton* refuse = [_alert addButtonWithTitle:@"Don’t Allow"];
    refuse.target = self;
    refuse.action = @selector(refuse:);
    refuse.keyEquivalent = @"\e";
  }
  return self;
}

- (void)show {
  [_alert layout];
  NSWindow* window = _alert.window;
  window.title = _alert.messageText;  // (the alert has no title bar; this is what VoiceOver and the window list say)
  window.level = NSFloatingWindowLevel;
  window.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
  window.hidesOnDeactivate = NO;
  window.releasedWhenClosed = NO;
  [window center];
  [window orderFrontRegardless];
  [NSApp requestUserAttention:NSInformationalRequest];
}

- (void)close {
  _answer.Reset();
  [_alert.window orderOut:nil];
  _alert = nil;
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

void ShowJoinPrompt(const std::u16string& title, const std::u16string& text, base::OnceCallback<void(bool)> answer) {
  CloseJoinPrompt();
  g_prompt = [[CrescentJoinPrompt alloc] initWithTitle:base::SysUTF16ToNSString(title)
                                                  text:base::SysUTF16ToNSString(text)
                                                answer:std::move(answer)];
  [g_prompt show];
}

void CloseJoinPrompt() {
  [g_prompt close];
  g_prompt = nil;
}

}  // namespace crescent::phone_sync
