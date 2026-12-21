// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/use_both.h"

#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/devtools/devtools_window.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/toasts/api/toast_id.h"
#include "chrome/browser/ui/toasts/toast_controller.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/web_contents.h"
#include "crescent/peek.h"
#include "crescent/settings_shortcuts.h"
#include "crescent/notice_policy.h"
#include "crescent/settings_shortcut_catalog.h"
#include "ui/base/base_window.h"

namespace crescent {
namespace {
std::u16string CommandLabel(int command) {
  for (const auto& item : kSettingsShortcutCommands) {
    if (item.id == command) return std::u16string(item.label);
  }
  return {};
}
}  // namespace

ShortcutPriority KeyShortcutPriority(BrowserWindowInterface* browser, int command, const std::optional<ui::Accelerator>& pressed) {
  const ShortcutPriority usual = EffectiveShortcutPriority(browser, command);
  if (!pressed) return usual;
  const auto line = FileShortcutPriority(g_browser_process->local_state(), command, *pressed);
  if (!line) return usual;
  return PriorityWithLine(usual, line, browser->GetType() == BrowserWindowInterface::TYPE_NORMAL, browser->GetWindow()->IsFullscreen(),
                          PeekReservesCommand(browser, command));
}

UseBothController::UseBothController(BrowserView* view) : view_(view) {}
UseBothController::~UseBothController() = default;

bool DevToolsFrontEndHasFocus(BrowserWindowInterface* browser) {
  BrowserView* view = browser ? BrowserView::GetBrowserViewForBrowser(browser) : nullptr;
  content::WebContents* contents = view ? view->GetActiveWebContents() : nullptr;
  if (!contents) return false;
  DevToolsWindow* devtools = DevToolsWindow::GetInstanceForInspectedWebContents(contents);
  if (!devtools || !devtools->IsDocked()) return false;
  content::RenderWidgetHostView* page = contents->GetRenderWidgetHostView();
  return !page || !page->HasFocus();
}

UseBothContext UseBothController::CurrentContext() const {
  content::WebContents* contents = view_->GetActiveWebContents();
  if (!contents) return {};
  content::RenderWidgetHostView* page = contents->GetRenderWidgetHostView();
  if (!page || !page->HasFocus()) return {};
  content::NavigationEntry* entry = contents->GetController().GetLastCommittedEntry();
  return {reinterpret_cast<uintptr_t>(contents), entry ? entry->GetUniqueID() : 0,
          reinterpret_cast<uintptr_t>(contents->GetFocusedFrame())};
}

bool UseBothController::BeforePage(int command, const ui::Accelerator& accelerator,
                                   base::TimeTicks event_time, bool repeat) {
  const ui::Accelerator pressed = WithHeldFn(accelerator, nullptr);
  if (KeyShortcutPriority(view_->browser(), command, pressed) != ShortcutPriority::kBoth) {
    return false;
  }
  const UseBothContext context = CurrentContext();
  if (!context.page) return false;
  const auto route = tracker_.BeforePage(
      {command, event_time, base::TimeTicks::Now(), repeat, context});
  if (route == UseBothTracker::Route::kRunNow) {
    hint_timer_.Stop();
    CloseHint();
    return true;
  }
  if (!repeat) {
    accelerator_ = pressed;
    hint_timer_.Start(FROM_HERE, UseBothTracker::kHintDelay,
                      base::BindOnce(&UseBothController::ShowHint, base::Unretained(this)));
  }
  return false;
}

bool UseBothController::ReturnedUnhandled(base::TimeTicks event_time) {
  const bool drop = tracker_.ReturnedUnhandled(event_time);
  if (!tracker_.armed()) {
    // The page let the first press go, so the command runs as it always has.
    hint_timer_.Stop();
    CloseHint();
  }
  return drop;
}

void UseBothController::ShowHint() {
  const base::TimeTicks now = base::TimeTicks::Now();
  const auto command = tracker_.HintDue(now, CurrentContext());
  auto* toasts = ToastController::From(view_->browser());
  if (!command || !toasts) return;
  ToastParams params(ToastId::kCrescentPressAgain);
  params.body_string_override =
      PressAgainNoticeText(accelerator_.GetShortcutText(), CommandLabel(*command));
  params.crescent_timeout = tracker_.HintRemaining(now);
  toasts->MaybeShowToast(std::move(params));
}

void UseBothController::CloseHint() {
  if (auto* toasts = ToastController::From(view_->browser())) {
    toasts->CloseCrescentToast(ToastId::kCrescentPressAgain);
  }
}

}  // namespace crescent
