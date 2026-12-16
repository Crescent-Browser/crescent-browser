// Copyright 2026 Crescent Authors. MIT License.
// macOS side of default_browser_trial.h: who the default web browser is (LaunchServices through NSWorkspace), asking macOS to change it, the System Settings
// links, and the Local Network check (Network.framework).
#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#import <Network/Network.h>
#include <dispatch/dispatch.h>

#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/memory/scoped_refptr.h"
#include "base/strings/sys_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "crescent/default_browser_trial.h"

namespace crescent {
namespace {

// Where a person changes the default web browser (macOS 13 and later), and the Local Network list (macOS 13 and later, still the anchor on macOS 15).
constexpr char kDesktopAndDockSettingsURL[] = "x-apple.systempreferences:com.apple.Desktop-Settings.extension";
constexpr char kLocalNetworkSettingsURL[] = "x-apple.systempreferences:com.apple.preference.security?Privacy_LocalNetwork";
// A Bonjour type Crescent already browses for (sync_bonjour.cc) and lists in the app's NSBonjourServices, so the system attributes the probe to a service the
// app declared.
constexpr char kProbeServiceType[] = "_crescent-hub._tcp";

bool OpenSettingsURL(const char* url) {
  NSURL* ns_url = [NSURL URLWithString:base::SysUTF8ToNSString(url)];
  return ns_url && [[NSWorkspace sharedWorkspace] openURL:ns_url];
}

BrowserHandler DescribeApplication(NSURL* application_url) {
  BrowserHandler handler;
  if (!application_url) return handler;
  NSBundle* bundle = [NSBundle bundleWithURL:application_url];
  NSString* identifier = bundle.bundleIdentifier;
  if (!identifier) return handler;
  handler.bundle_id = base::SysNSStringToUTF8(identifier);
  NSString* name = [bundle objectForInfoDictionaryKey:@"CFBundleDisplayName"];
  if (![name isKindOfClass:[NSString class]] || name.length == 0) name = [bundle objectForInfoDictionaryKey:@"CFBundleName"];
  if (![name isKindOfClass:[NSString class]] || name.length == 0) {
    name = [[NSFileManager defaultManager] displayNameAtPath:application_url.path];
    if ([name hasSuffix:@".app"]) name = [name substringToIndex:name.length - 4];
  }
  handler.name = base::SysNSStringToUTF16(name);
  handler.installed = true;
  return handler;
}

}  // namespace

BrowserHandler CurrentDefaultHttpHandler() {
  NSURL* probe = [NSURL URLWithString:@"https://example.com/"];
  return DescribeApplication([[NSWorkspace sharedWorkspace] URLForApplicationToOpenURL:probe]);
}

BrowserHandler DescribeBrowser(const std::string& bundle_id) {
  NSURL* application = [[NSWorkspace sharedWorkspace] URLForApplicationWithBundleIdentifier:base::SysUTF8ToNSString(bundle_id)];
  BrowserHandler handler = DescribeApplication(application);
  if (handler.bundle_id.empty()) handler.bundle_id = bundle_id;  // known by id, no longer installed
  return handler;
}

void SetDefaultHttpHandler(const std::string& bundle_id, base::OnceCallback<void(bool)> done) {
  NSURL* application = bundle_id.empty() ? nil : [[NSWorkspace sharedWorkspace] URLForApplicationWithBundleIdentifier:base::SysUTF8ToNSString(bundle_id)];
  auto runner = base::SequencedTaskRunner::GetCurrentDefault();
  if (!application) {
    runner->PostTask(FROM_HERE, base::BindOnce(std::move(done), false));
    return;
  }
  // The completion handlers run on an arbitrary queue; both schemes report into one shared result.
  struct Shared {
    base::OnceCallback<void(bool)> done;
    scoped_refptr<base::SequencedTaskRunner> runner;
    int pending = 2;
    bool accepted = true;
    dispatch_queue_t queue = nullptr;
  };
  auto shared = std::make_shared<Shared>();
  shared->done = std::move(done);
  shared->runner = runner;
  shared->queue = dispatch_queue_create("crescent.default-browser-trial", DISPATCH_QUEUE_SERIAL);
  for (NSString* scheme in @[ @"http", @"https" ]) {
    [[NSWorkspace sharedWorkspace] setDefaultApplicationAtURL:application
                                         toOpenURLsWithScheme:scheme
                                            completionHandler:^(NSError* error) {
                                              dispatch_async(shared->queue, ^{
                                                if (error) shared->accepted = false;
                                                if (--shared->pending > 0) return;
                                                shared->runner->PostTask(FROM_HERE, base::BindOnce(std::move(shared->done), shared->accepted));
                                              });
                                            }];
  }
}

bool OpenDesktopAndDockSettings() { return OpenSettingsURL(kDesktopAndDockSettingsURL); }

bool OpenLocalNetworkSettings() { return OpenSettingsURL(kLocalNetworkSettingsURL); }

void ProbeLocalNetwork(base::OnceCallback<void(LocalNetworkState)> done) {
  // macOS has no call that reports the Local Network choice. Browsing for a Bonjour service is subject to it: with the choice "off" the browser reports the DNS
  // service error PolicyDenied; with "on" it becomes ready. The first browse asks the person (that is why the page only probes after its own Allow access
  // button). The queue is serial, so `finished` needs no lock.
  struct Shared {
    base::OnceCallback<void(LocalNetworkState)> done;
    scoped_refptr<base::SequencedTaskRunner> runner;
    nw_browser_t browser = nil;
    bool finished = false;
    LocalNetworkProbeDecision decision;
  };
  auto shared = std::make_shared<Shared>();
  shared->done = std::move(done);
  shared->runner = base::SequencedTaskRunner::GetCurrentDefault();
  dispatch_queue_t queue = dispatch_queue_create("crescent.local-network-probe", DISPATCH_QUEUE_SERIAL);

  auto finish = [shared](LocalNetworkState state) {
    if (shared->finished) return;
    shared->finished = true;
    if (shared->browser) nw_browser_cancel(shared->browser);
    shared->browser = nil;  // the browser's handler holds `shared`; letting go of the browser ends the cycle
    shared->runner->PostTask(FROM_HERE, base::BindOnce(std::move(shared->done), state));
  };

  nw_browse_descriptor_t descriptor = nw_browse_descriptor_create_bonjour_service(kProbeServiceType, "local");
  nw_parameters_t parameters = nw_parameters_create();
  nw_browser_t browser = nw_browser_create(descriptor, parameters);
  if (!browser) {
    finish(LocalNetworkState::kUnknown);
    return;
  }
  shared->browser = browser;
  nw_browser_set_queue(browser, queue);
  // `ready` is only tentative (a denial can follow it); LocalNetworkProbeDecision decides. Everything runs on `queue`.
  auto step = [shared, finish](LocalNetworkEvent event) {
    if (shared->finished) return;
    if (std::optional<LocalNetworkState> answer = shared->decision.Step(event)) finish(*answer);
  };
  nw_browser_set_state_changed_handler(browser, ^(nw_browser_state_t state, nw_error_t error) {
    if (error && nw_error_get_error_domain(error) == nw_error_domain_dns && IsLocalNetworkDeniedCode(nw_error_get_error_code(error))) {
      step(LocalNetworkEvent::kDenied);
    } else if (state == nw_browser_state_ready) {
      step(LocalNetworkEvent::kReady);
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(kLocalNetworkReadyGraceMilliseconds) * NSEC_PER_MSEC), queue, ^{
        step(LocalNetworkEvent::kGraceElapsed);
      });
    } else if (state == nw_browser_state_failed) {
      step(LocalNetworkEvent::kFailed);
    } else {
      step(LocalNetworkEvent::kNotReady);
    }
  });
  nw_browser_set_browse_results_changed_handler(browser, ^(nw_browse_result_t, nw_browse_result_t, bool) {
    step(LocalNetworkEvent::kBrowseResult);
  });
  nw_browser_start(browser);
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(kLocalNetworkProbeMilliseconds) * NSEC_PER_MSEC), queue, ^{
    step(LocalNetworkEvent::kTimeout);
  });
}

}  // namespace crescent
