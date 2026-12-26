// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/cloud_social_auth_mac.h"

#import <Cocoa/Cocoa.h>
#import <CoreServices/CoreServices.h>

#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/sys_string_conversions.h"
#include "base/task/bind_post_task.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/threading/sequence_bound.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "content/public/browser/browser_thread.h"
#include "crescent/cloud_social_auth_server.h"
#include "crescent/quick_window.h"

namespace crescent::cloud {
namespace {

class MacSocialAuthLoopback final : public SocialAuthLoopback {
 public:
  MacSocialAuthLoopback(std::string state, Ready ready, Completion completion)
      : server_(content::GetIOThreadTaskRunner(), std::move(state),
                base::BindPostTaskToCurrentDefault(std::move(completion))) {
    server_.AsyncCall(&social_server::LoopbackServer::Listen).Then(std::move(ready));
  }

  ~MacSocialAuthLoopback() override {
    if (window_) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE, base::BindOnce([](base::WeakPtr<BrowserWindowInterface> window) {
            if (window && IsQuickWindow(window.get())) window->GetWindow()->Close();
          }, window_));
    }
  }

  void OpenBrowser(Profile* profile, const GURL& authorization_url, BrowserOpened opened) override;

 private:
  static OSStatus SendLittleArcEvent(base::WeakPtr<MacSocialAuthLoopback> attempt,
                                    pid_t pid, NSString* url);
  void OnArcApplicationOpened(NSURL* url, NSURL* app, BrowserOpened opened,
                              NSRunningApplication* application);
  void OnLittleArcOpened(NSURL* url, NSURL* app, NSRunningApplication* application,
                         BrowserOpened opened, OSStatus result);

  base::SequenceBound<social_server::LoopbackServer> server_;
  base::WeakPtr<BrowserWindowInterface> window_;
  base::WeakPtrFactory<MacSocialAuthLoopback> weak_{this};
};

void OpenDefaultBrowser(NSURL* url, NSURL* app, SocialAuthBrowserLaunch launch,
                        SocialAuthLoopback::BrowserOpened opened) {
  const auto complete = base::BindPostTaskToCurrentDefault(std::move(opened));
  NSWorkspaceOpenConfiguration* config = [NSWorkspaceOpenConfiguration configuration];
  config.allowsRunningApplicationSubstitution = NO;
  [NSWorkspace.sharedWorkspace openURLs:@[url]
      withApplicationAtURL:app
             configuration:config
         completionHandler:^(NSRunningApplication* application, NSError* error) {
           complete.Run(application && !error ? launch : SocialAuthBrowserLaunch::kFailed);
         }];
}

OSStatus MacSocialAuthLoopback::SendLittleArcEvent(base::WeakPtr<MacSocialAuthLoopback> attempt,
                                                   pid_t pid, NSString* url) {
  if (!attempt.MaybeValid()) return userCanceledErr;
  NSAppleEventDescriptor* target = [NSAppleEventDescriptor descriptorWithProcessIdentifier:pid];
  // Arc.sdef describes an application-level `make new tab` as opening
  // Little Arc. The OS asks for Automation permission when needed.
  const OSStatus permitted = AEDeterminePermissionToAutomateTarget(
      target.aeDesc, kAECoreSuite, kAECreateElement, /*askUserIfNeeded=*/true);
  if (permitted != noErr) return permitted;

  NSAppleEventDescriptor* event = [NSAppleEventDescriptor
      appleEventWithEventClass:kAECoreSuite
                       eventID:kAECreateElement
              targetDescriptor:target
                      returnID:kAutoGenerateReturnID
                 transactionID:kAnyTransactionID];
  [event setParamDescriptor:[NSAppleEventDescriptor descriptorWithTypeCode:'tAbB']
                 forKeyword:keyAEObjectClass];
  NSAppleEventDescriptor* properties = [NSAppleEventDescriptor recordDescriptor];
  [properties setDescriptor:[NSAppleEventDescriptor descriptorWithString:url] forKeyword:'URL '];
  [event setParamDescriptor:properties forKeyword:keyAEPropData];

  if (!attempt.MaybeValid()) return userCanceledErr;
  NSError* error = nil;
  NSAppleEventDescriptor* reply = [event sendEventWithOptions:NSAppleEventSendWaitForReply |
                                                              NSAppleEventSendNeverInteract |
                                                              NSAppleEventSendDontRecord
                                                     timeout:10
                                                       error:&error];
  if (!reply) return error ? static_cast<OSStatus>(error.code) : errAEEventFailed;
  return [reply paramDescriptorForKeyword:keyErrorNumber].int32Value;
}

void MacSocialAuthLoopback::OnArcApplicationOpened(NSURL* url, NSURL* app,
                                                   BrowserOpened opened,
                                                   NSRunningApplication* application) {
  if (!application || application.terminated) {
    OpenDefaultBrowser(url, app, SocialAuthBrowserLaunch::kArcDefault, std::move(opened));
    return;
  }
  base::ThreadPool::PostTaskAndReplyWithResult(
      // macOS can wait indefinitely for the user to answer Automation consent.
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
                  base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
      base::BindOnce(&SendLittleArcEvent, weak_.GetWeakPtr(), application.processIdentifier,
                     url.absoluteString),
      base::BindOnce(&MacSocialAuthLoopback::OnLittleArcOpened, weak_.GetWeakPtr(),
                     url, app, application, std::move(opened)));
}

void MacSocialAuthLoopback::OnLittleArcOpened(NSURL* url, NSURL* app,
                                              NSRunningApplication* application,
                                              BrowserOpened opened, OSStatus result) {
  if (result == noErr) {
    [application activateWithOptions:0];
    opened.Run(SocialAuthBrowserLaunch::kLittleArc);
    return;
  }
  // A timeout can mean the event was delivered and its window is already
  // open. Let a callback finish the attempt without using the ticket twice.
  if (result == errAETimeout) {
    opened.Run(SocialAuthBrowserLaunch::kArcUnconfirmed);
    return;
  }
  OpenDefaultBrowser(url, app, SocialAuthBrowserLaunch::kArcDefault, std::move(opened));
}

void MacSocialAuthLoopback::OpenBrowser(Profile* profile, const GURL& authorization_url,
                                        BrowserOpened opened) {
  NSURL* url = [NSURL URLWithString:base::SysUTF8ToNSString(authorization_url.spec())];
  NSWorkspace* workspace = NSWorkspace.sharedWorkspace;
  NSURL* app = url ? [workspace URLForApplicationToOpenURL:url] : nil;
  if (!app) {
    opened.Run(SocialAuthBrowserLaunch::kFailed);
    return;
  }

  NSString* identifier = [NSBundle bundleWithURL:app].bundleIdentifier;
  // This app itself is Crescent whatever its identifier (a variant the list in cloud_account_policy.h does not name).
  const SocialAuthBrowserTarget target = [identifier isEqualToString:NSBundle.mainBundle.bundleIdentifier]
                                             ? SocialAuthBrowserTarget::kCrescent
                                             : SocialAuthBrowserForBundle(base::SysNSStringToUTF8(identifier));
  switch (target) {
    case SocialAuthBrowserTarget::kCrescent: {
      auto* window = OpenQuickWindowForSignIn(profile, authorization_url);
      if (window) window_ = window->GetWeakPtr();
      opened.Run(window ? SocialAuthBrowserLaunch::kLittleCrescent : SocialAuthBrowserLaunch::kFailed);
      return;
    }
    case SocialAuthBrowserTarget::kSystem:
      OpenDefaultBrowser(url, app, SocialAuthBrowserLaunch::kDefaultBrowser, std::move(opened));
      return;
    case SocialAuthBrowserTarget::kArc:
      break;
  }

  for (NSRunningApplication* application in
       [NSRunningApplication runningApplicationsWithBundleIdentifier:identifier]) {
    if ([application.bundleURL.URLByResolvingSymlinksInPath isEqual:app.URLByResolvingSymlinksInPath]) {
      OnArcApplicationOpened(url, app, std::move(opened), application);
      return;
    }
  }

  // Start only the chosen app. The authorization URL is sent after launch,
  // through the weak callback for this still-current attempt.
  const auto ready = base::BindPostTaskToCurrentDefault(base::BindRepeating(
      &MacSocialAuthLoopback::OnArcApplicationOpened, weak_.GetWeakPtr(), url, app, std::move(opened)));
  NSWorkspaceOpenConfiguration* config = [NSWorkspaceOpenConfiguration configuration];
  config.activates = NO;
  config.allowsRunningApplicationSubstitution = NO;
  [workspace openApplicationAtURL:app configuration:config
         completionHandler:^(NSRunningApplication* application, NSError* error) {
           ready.Run(error ? nil : application);
         }];
}

}  // namespace

// static
std::unique_ptr<SocialAuthLoopback> SocialAuthLoopback::Listen(
    std::string state, Ready ready, Completion completion) {
  return std::make_unique<MacSocialAuthLoopback>(std::move(state), std::move(ready),
                                                 std::move(completion));
}

// static
void SocialAuthLoopback::ReturnToWindow(gfx::NativeWindow window) {
  NSWindow* native = window.GetNativeNSWindow();
  if (!native) return;
  if (@available(macOS 14.0, *)) {
    [NSApp activate];
  } else {
    [NSApp activateIgnoringOtherApps:YES];
  }
  [native makeKeyAndOrderFront:nil];
}

}  // namespace crescent::cloud
