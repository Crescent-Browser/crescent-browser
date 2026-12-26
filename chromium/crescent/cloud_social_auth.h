// Copyright 2026 Crescent Authors. MIT License.
// The browser's side of a social sign-in: the one-time loopback listener and the browser that is opened on it. Each platform's own half is
// cloud_social_auth_mac.mm and cloud_social_auth_win.cc; the listener's server, the same on both, is cloud_social_auth_server.h.
#ifndef CRESCENT_CLOUD_SOCIAL_AUTH_H_
#define CRESCENT_CLOUD_SOCIAL_AUTH_H_

#include <memory>
#include <string>

#include "base/functional/callback_forward.h"
#include "crescent/cloud_account_policy.h"
#include "ui/gfx/native_ui_types.h"
#include "url/gurl.h"

class Profile;

namespace crescent::cloud {

// Owns the one-time loopback listener on the browser's IO sequence.
class SocialAuthLoopback {
 public:
  virtual ~SocialAuthLoopback() = default;

  using Ready = base::OnceCallback<void(int port)>;
  using Completion = base::OnceCallback<void(NativeAuthorizationCallback)>;
  static std::unique_ptr<SocialAuthLoopback> Listen(std::string state,
                                                    Ready ready,
                                                    Completion completion);

  using BrowserOpened = base::RepeatingCallback<void(SocialAuthBrowserLaunch)>;
  virtual void OpenBrowser(Profile* profile,
                           const GURL& authorization_url,
                           BrowserOpened opened) = 0;
  static void ReturnToWindow(gfx::NativeWindow window);
};

}  // namespace crescent::cloud

#endif  // CRESCENT_CLOUD_SOCIAL_AUTH_H_
