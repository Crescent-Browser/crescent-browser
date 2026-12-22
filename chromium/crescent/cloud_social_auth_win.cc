// Copyright 2026 Crescent Authors. MIT License.
// Windows's half of a social sign-in (cloud_social_auth.h): the provider's page opens in the person's default browser, or, when that is this Crescent, in a Little Crescent
// window of the Profile that asked, so that it does not arrive in whichever Profile Windows would pick. The listener it comes back to is on 127.0.0.1 only
// (cloud_social_auth_server.h), so Windows Firewall asks nothing.
#include <memory>
#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/task/bind_post_task.h"
#include "base/task/single_thread_task_runner.h"
#include "base/threading/sequence_bound.h"
#include "chrome/browser/platform_util.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/shell_integration.h"
#include "chrome/browser/ui/browser_window.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "content/public/browser/browser_thread.h"
#include "crescent/cloud_social_auth.h"
#include "crescent/cloud_social_auth_server.h"
#include "crescent/quick_window.h"
#include "ui/views/widget/widget.h"

namespace crescent::cloud {
namespace {

class WinSocialAuthLoopback final : public SocialAuthLoopback {
 public:
  WinSocialAuthLoopback(std::string state, Ready ready, Completion completion)
      : server_(content::GetIOThreadTaskRunner(), std::move(state), base::BindPostTaskToCurrentDefault(std::move(completion))) {
    server_.AsyncCall(&social_server::LoopbackServer::Listen).Then(std::move(ready));
  }

  ~WinSocialAuthLoopback() override {
    if (window_) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE, base::BindOnce([](base::WeakPtr<BrowserWindowInterface> window) {
            if (window && IsQuickWindow(window.get())) window->GetWindow()->Close();
          }, window_));
    }
  }

  void OpenBrowser(Profile* profile, const GURL& authorization_url, BrowserOpened opened) override {
    if (!profile || !authorization_url.SchemeIsHTTPOrHTTPS()) {
      opened.Run(SocialAuthBrowserLaunch::kFailed);
      return;
    }
    base::MakeRefCounted<shell_integration::DefaultBrowserWorker>()->StartCheckIsDefault(base::BindOnce(
        &WinSocialAuthLoopback::OnDefaultChecked, weak_.GetWeakPtr(), profile->GetWeakPtr(), authorization_url, std::move(opened)));
  }

 private:
  void OnDefaultChecked(base::WeakPtr<Profile> profile, GURL url, BrowserOpened opened, shell_integration::DefaultWebClientState state) {
    if (state == shell_integration::IS_DEFAULT) {
      auto* window = profile ? OpenQuickWindowForSignIn(profile.get(), url) : nullptr;
      if (window) window_ = window->GetWeakPtr();
      opened.Run(window ? SocialAuthBrowserLaunch::kLittleCrescent : SocialAuthBrowserLaunch::kFailed);
      return;
    }
    platform_util::OpenExternal(url);  // Windows says nothing back: a browser that did not open is the person's Cancel
    opened.Run(SocialAuthBrowserLaunch::kDefaultBrowser);
  }

  base::SequenceBound<social_server::LoopbackServer> server_;
  base::WeakPtr<BrowserWindowInterface> window_;
  base::WeakPtrFactory<WinSocialAuthLoopback> weak_{this};
};

}  // namespace

// static
std::unique_ptr<SocialAuthLoopback> SocialAuthLoopback::Listen(std::string state, Ready ready, Completion completion) {
  return std::make_unique<WinSocialAuthLoopback>(std::move(state), std::move(ready), std::move(completion));
}

// static
void SocialAuthLoopback::ReturnToWindow(gfx::NativeWindow window) {
  // Windows may only flash the taskbar button, as it does for any program that was not the one in front.
  if (auto* widget = views::Widget::GetTopLevelWidgetForNativeView(window)) {
    if (widget->IsMinimized()) widget->Restore();
    widget->Activate();
  }
}

}  // namespace crescent::cloud
