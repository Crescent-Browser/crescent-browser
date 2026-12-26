// Copyright 2026 Crescent Authors. MIT License.
// Windows's part of the cover (plan_end_cover.h).
#include "crescent/plan_end_cover.h"

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>

#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "base/base_paths.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/path_service.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/win/shlwapi.h"
#include "chrome/browser/lifetime/application_lifetime.h"
#include "chrome/browser/ui/view_ids.h"
#include "ui/views/controls/button/button.h"
#include "ui/views/view.h"
#include "ui/views/widget/desktop_aura/desktop_window_tree_host_win.h"
#include "ui/views/widget/widget.h"
#include "ui/views/win/hwnd_util.h"
#include "ui/views/window/non_client_view.h"
#include "url/gurl.h"

namespace crescent::plan_end {
namespace {

constexpr UINT_PTR kCloseSubclass = 1;  // (the id is this procedure's own: subclasses are told apart by both)

// The window's own messages that close it: the system menu's Close, Alt+F4 as Windows sends it on, and the taskbar's.
LRESULT CALLBACK CoveredWindowProc(HWND window, UINT message, WPARAM w_param, LPARAM l_param, UINT_PTR id, DWORD_PTR) {
  // (The low four bits of a system command are Windows' own.)
  if (message == WM_CLOSE || (message == WM_SYSCOMMAND && (w_param & 0xFFF0) == SC_CLOSE)) {
    LeaveCoveredBrowser();
    return 0;
  }
  if (message == WM_NCDESTROY) ::RemoveWindowSubclass(window, &CoveredWindowProc, id);
  return ::DefSubclassProc(window, message, w_param, l_param);
}

// Whether `handler`, the program Windows opens an address with, is this one.
bool IsThisProgram(const wchar_t* handler) {
  base::FilePath own;
  return base::PathService::Get(base::FILE_EXE, &own) && base::FilePath::CompareEqualIgnoreCase(base::FilePath(handler).value(), own.value());
}

// `address` is an http or https one in its escaped form. Nothing is put together into a command line: the address alone is what is opened. Blocks.
void Open(std::wstring scheme, std::wstring address) {
  wchar_t handler[1024] = {};
  DWORD length = static_cast<DWORD>(std::size(handler));
  // Where this browser is the default one, the page would open behind the panel: it opens in Microsoft Edge, which every Windows has.
  if (SUCCEEDED(::AssocQueryStringW(ASSOCF_IS_PROTOCOL, ASSOCSTR_EXECUTABLE, scheme.c_str(), L"open", handler, &length)) && IsThisProgram(handler)) {
    address = L"microsoft-edge:" + address;
  }
  SHELLEXECUTEINFOW open = {};
  open.cbSize = sizeof(open);
  open.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
  open.lpVerb = L"open";
  open.lpFile = address.c_str();
  open.nShow = SW_SHOWNORMAL;
  ::ShellExecuteExW(&open);
}

}  // namespace

void LeaveCoveredBrowser() {
  // Posted: not from inside the click, the key or the window message that asked. Every window is kept for the next start, as after Exit.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&chrome::AttemptUserExit));
}

void SetCoveredWindowClose(gfx::NativeWindow window, bool enabled) {
  views::Widget* widget = views::Widget::GetWidgetForNativeWindow(window);
  const HWND hwnd = views::HWNDForNativeWindow(window);
  if (!widget || !hwnd) return;
  if (enabled) {
    ::RemoveWindowSubclass(hwnd, &CoveredWindowProc, kCloseSubclass);
  } else {
    ::SetWindowSubclass(hwnd, &CoveredWindowProc, kCloseSubclass, 0);
  }
  // The frame's own close button closes the window without a window message.
  if (!widget->non_client_view()) return;
  views::View* found = widget->non_client_view()->frame_view()->GetViewByID(VIEW_ID_CLOSE_BUTTON);
  if (views::Button* button = found ? views::Button::AsButton(found) : nullptr) {
    button->SetCallback(enabled ? base::BindRepeating(&views::Widget::CloseWithReason, base::Unretained(widget), views::Widget::ClosedReason::kCloseButtonClicked)
                                : base::BindRepeating(&LeaveCoveredBrowser));
  }
}

std::vector<views::Widget*> FreeWidgets() {
  std::vector<views::Widget*> widgets;
  ::EnumThreadWindows(
      ::GetCurrentThreadId(),
      [](HWND hwnd, LPARAM into) -> BOOL {
        aura::Window* window = views::DesktopWindowTreeHostWin::GetContentWindowForHWND(hwnd);
        views::Widget* widget = window ? views::Widget::GetWidgetForNativeWindow(window) : nullptr;
        if (widget && !widget->parent()) reinterpret_cast<std::vector<views::Widget*>*>(into)->push_back(widget);
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&widgets));
  return widgets;
}

void OpenOutsideThisBrowser(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS()) return;
  base::ThreadPool::CreateCOMSTATaskRunner({base::MayBlock(), base::TaskPriority::USER_BLOCKING, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN})
      ->PostTask(FROM_HERE, base::BindOnce(&Open, base::UTF8ToWide(url.scheme()), base::UTF8ToWide(url.spec())));
}

}  // namespace crescent::plan_end
