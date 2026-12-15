// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/notices.h"

#include <utility>

#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/toasts/api/toast_id.h"
#include "chrome/browser/ui/toasts/toast_controller.h"
#include "components/zoom/zoom_controller.h"
#include "content/public/browser/web_contents.h"
#include "crescent/notice_policy.h"
#include "crescent/page_bar.h"

namespace crescent {

bool ShowZoomNotice(BrowserWindowInterface* browser, content::WebContents* contents) {
  // With page bars the toolbar that would show Chromium's zoom bubble is
  // hidden.
  if (!browser || !contents || !UsesPageBars(browser)) return false;
  auto* zoom = zoom::ZoomController::FromWebContents(contents);
  auto* toasts = ToastController::From(browser);
  if (!zoom || !toasts) return true;
  const std::u16string text = ZoomNoticeText(zoom->GetZoomPercent());
  // Repeated Cmd+= presses update the showing notice in place.
  if (toasts->UpdateCrescentToast(ToastId::kCrescentZoom, text)) return true;
  ToastParams params(ToastId::kCrescentZoom);
  params.body_string_override = text;
  toasts->MaybeShowToast(std::move(params));
  return true;
}

void ShowCaptureNotice(BrowserWindowInterface* browser, const std::u16string& text) {
  auto* toasts = browser ? ToastController::From(browser) : nullptr;
  if (!toasts) return;
  if (toasts->UpdateCrescentToast(ToastId::kCrescentCapture, text)) return;
  ToastParams params(ToastId::kCrescentCapture);
  params.body_string_override = text;
  toasts->MaybeShowToast(std::move(params));
}

}  // namespace crescent
