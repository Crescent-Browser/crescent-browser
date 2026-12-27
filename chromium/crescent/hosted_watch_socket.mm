// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/hosted_watch_socket.h"

#import <Foundation/Foundation.h>

#include <memory>
#include <string>
#include <utility>

#include "base/functional/callback.h"
#include "base/strings/sys_string_conversions.h"
#include "base/task/bind_post_task.h"
#include "crescent/cloud_endpoints.h"
#include "native/core/sync/hub_client.h"
#include "native/core/sync/providers/openssl_crypto.h"

using WatchEvent = crescent::HostedWatchSocket::Event;

@interface CrescentHostedWatchDelegate : NSObject <NSURLSessionWebSocketDelegate> {
 @public
  crescent::sync::HostedWatchRequest proof_;
  base::RepeatingCallback<void(WatchEvent)> event_;
}
@end

@implementation CrescentHostedWatchDelegate

- (void)URLSession:(NSURLSession*)session
                 task:(NSURLSessionTask*)task
    willPerformHTTPRedirection:(NSHTTPURLResponse*)response
                     newRequest:(NSURLRequest*)request
              completionHandler:(void (^)(NSURLRequest*))completion {
  completion(nil);  // A device proof may only be sent to the configured origin.
}

- (void)URLSession:(NSURLSession*)session
                 task:(NSURLSessionTask*)task
    didReceiveChallenge:(NSURLAuthenticationChallenge*)challenge
      completionHandler:(void (^)(NSURLSessionAuthChallengeDisposition,
                                   NSURLCredential*))completion {
  const bool server_trust = [challenge.protectionSpace.authenticationMethod
      isEqualToString:NSURLAuthenticationMethodServerTrust];
  completion(server_trust ? NSURLSessionAuthChallengePerformDefaultHandling
                         : NSURLSessionAuthChallengeCancelAuthenticationChallenge,
             nil);
}

- (void)URLSession:(NSURLSession*)session
    webSocketTask:(NSURLSessionWebSocketTask*)task
    didOpenWithProtocol:(NSString*)protocol {
  NSURLResponse* upgrade = task.response;
  NSHTTPURLResponse* response = [upgrade isKindOfClass:NSHTTPURLResponse.class]
      ? (NSHTTPURLResponse*)upgrade : nil;
  NSString* signature = [response valueForHTTPHeaderField:@"Crescent-Hub-Signature"];
  crescent::sync::providers::OpenSslCrypto provider;
  const crescent::sync::Crypto crypto(provider.table());
  if (!proof_.VerifyUpgrade(crypto, response.statusCode,
                            base::SysNSStringToUTF8(signature))) {
    event_.Run(WatchEvent::kClosed);
    [task cancel];
    return;
  }

  event_.Run(WatchEvent::kOpened);
  [self receive:task];
}

- (void)receive:(NSURLSessionWebSocketTask*)task {
  __weak CrescentHostedWatchDelegate* weakSelf = self;
  [task receiveMessageWithCompletionHandler:^(NSURLSessionWebSocketMessage* message,
                                               NSError* error) {
    CrescentHostedWatchDelegate* delegate = weakSelf;
    if (!delegate) return;
    if (error) {
      delegate->event_.Run(WatchEvent::kClosed);
      return;
    }
    if (message.type == NSURLSessionWebSocketMessageTypeString &&
        [message.string isEqualToString:@"changed"]) {
      delegate->event_.Run(WatchEvent::kChanged);
    } else if (message.type == NSURLSessionWebSocketMessageTypeString &&
               [message.string isEqualToString:@"joining"]) {
      delegate->event_.Run(WatchEvent::kJoining);
    } else if (message.type == NSURLSessionWebSocketMessageTypeString &&
               [message.string isEqualToString:@"revoked"]) {
      delegate->event_.Run(WatchEvent::kRevoked);
    } else {
      delegate->event_.Run(WatchEvent::kClosed);
      [task cancel];
      return;
    }
    [delegate receive:task];
  }];
}

- (void)URLSession:(NSURLSession*)session
    webSocketTask:(NSURLSessionWebSocketTask*)task
    didCloseWithCode:(NSURLSessionWebSocketCloseCode)code
             reason:(NSData*)reason {
  event_.Run(WatchEvent::kClosed);
}

- (void)URLSession:(NSURLSession*)session
              task:(NSURLSessionTask*)task
    didCompleteWithError:(NSError*)error {
  event_.Run(WatchEvent::kClosed);
}

@end

namespace crescent {

struct HostedWatchSocket::State {
  NSURLSession* session;
  NSURLSessionWebSocketTask* task;
};

HostedWatchSocket::HostedWatchSocket(
    const GURL& origin,
    sync::HostedWatchRequest request,
    base::RepeatingCallback<void(Event)> event)
    : state_(std::make_unique<State>()) {
  auto post = base::BindPostTaskToCurrentDefault(std::move(event));
  GURL::Replacements secure_socket;
  secure_socket.SetSchemeStr("wss");
  const GURL url = origin.ReplaceComponents(secure_socket).Resolve(request.request.target);
  if (!url.SchemeIs("wss") || !cloud::IsHostedSyncEndpoint(url)) {
    post.Run(Event::kClosed);
    return;
  }
  auto* delegate = [[CrescentHostedWatchDelegate alloc] init];
  delegate->event_ = std::move(post);
  delegate->proof_ = std::move(request);

  // No cookies or credentials from a browsing Profile are used for the upgrade.
  auto* call = [NSMutableURLRequest
      requestWithURL:[NSURL URLWithString:base::SysUTF8ToNSString(url.spec())]];
  call.HTTPShouldHandleCookies = NO;
  for (const auto& [name, value] : delegate->proof_.request.headers)
    [call setValue:base::SysUTF8ToNSString(value)
        forHTTPHeaderField:base::SysUTF8ToNSString(name)];

  auto* config = NSURLSessionConfiguration.ephemeralSessionConfiguration;
  config.HTTPShouldSetCookies = NO;
  config.HTTPCookieStorage = nil;
  config.URLCredentialStorage = nil;
  config.URLCache = nil;
  // MacSync sets an opening deadline and checks liveness with protocol pings.
  config.timeoutIntervalForRequest = 60 * 60;
  state_->session = [NSURLSession sessionWithConfiguration:config
                                                 delegate:delegate
                                            delegateQueue:nil];
  state_->task = [state_->session webSocketTaskWithRequest:call];
  state_->task.maximumMessageSize = 16;
  [state_->task resume];
}

HostedWatchSocket::~HostedWatchSocket() {
  [state_->session invalidateAndCancel];  // (nil when nothing was opened)
}

void HostedWatchSocket::Ping(base::OnceCallback<void(bool)> done) {
  // NSURLSession's WebSocket ping is a protocol control frame. Cloudflare
  // answers it at the edge without waking the hibernating vault.
  if (!state_->task) {
    std::move(done).Run(false);
    return;
  }
  auto completion =
      std::make_shared<base::OnceCallback<void(bool)>>(
          base::BindPostTaskToCurrentDefault(std::move(done)));
  [state_->task sendPingWithPongReceiveHandler:^(NSError* error) {
    // NSURLSession can call this twice for one ping: with the answer (or an
    // error), and again with an error when the connection drops at that moment.
    // Running a used OnceCallback ends the browser, so the first answer counts.
    // Both calls come on the session's serial delegate queue.
    if (!*completion) return;
    std::move(*completion).Run(error == nil);
  }];
}

}  // namespace crescent
