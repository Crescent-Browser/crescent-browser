// Copyright 2026 Crescent Authors. MIT License.
// The Windows half of the small questions the shared code asks the system: which modifier keys are down, whether a menu or a window drag is running, and which
// windows are above ours (tab_switcher_mac.mm, floating_sidebar_mac.mm and now_playing_mac.mm on macOS).
#include <windows.h>

#include <dwmapi.h>

#include <iterator>
#include <string_view>
#include <utility>
#include <vector>

#include "crescent/now_playing.h"
#include "crescent/profile_handoff.h"
#include "crescent/tab_switcher.h"
#include "ui/aura/window.h"
#include "ui/aura/window_tree_host.h"
#include "ui/display/win/screen_win.h"
#include "ui/gfx/geometry/rect.h"

namespace crescent {
namespace {

// The key's state now, not as of the last message this thread took: the release that ends a ⌃Tab may still be in the queue.
bool IsKeyDown(int key) { return (::GetAsyncKeyState(key) & 0x8000) != 0; }

// Whether `bounds` covers the whole monitor it is on.
bool CoversItsMonitor(HWND window, const RECT& bounds) {
  MONITORINFO monitor = {.cbSize = sizeof(monitor)};
  if (!::GetMonitorInfo(::MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) return false;
  return bounds.left <= monitor.rcMonitor.left && bounds.top <= monitor.rcMonitor.top && bounds.right >= monitor.rcMonitor.right &&
         bounds.bottom >= monitor.rcMonitor.bottom;
}

struct AboveSearch {
  HWND own;
  std::vector<gfx::Rect> above;
};

// One window of the walk, frontmost first; stops at our own. EnumWindows walks a list taken once, so windows that change places meanwhile cannot make it go on for ever.
BOOL CALLBACK AddWindowAbove(HWND other, LPARAM data) {
  auto& search = *reinterpret_cast<AboveSearch*>(data);
  if (other == search.own) return FALSE;
  if (!::IsWindowVisible(other) || ::IsIconic(other) || ::GetAncestor(other, GA_ROOTOWNER) == search.own) return TRUE;
  const LONG_PTR style = ::GetWindowLongPtr(other, GWL_EXSTYLE);
  if (style & WS_EX_TRANSPARENT) return TRUE;
  BYTE alpha = 255;
  DWORD flags = 0;
  if ((style & WS_EX_LAYERED) && ::GetLayeredWindowAttributes(other, nullptr, &alpha, &flags) && (flags & LWA_ALPHA) && alpha == 0) return TRUE;
  DWORD cloaked = 0;
  if (SUCCEEDED(::DwmGetWindowAttribute(other, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return TRUE;
  // The frame a person sees: GetWindowRect adds the invisible resize borders.
  RECT bounds = {};
  if (FAILED(::DwmGetWindowAttribute(other, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds))) && !::GetWindowRect(other, &bounds)) return TRUE;
  if (::IsRectEmpty(&bounds)) return TRUE;
  // Only a layered window, or one with no surface of its own, can let the page show through.
  if ((style & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) && (style & (WS_EX_LAYERED | WS_EX_NOREDIRECTIONBITMAP)) && CoversItsMonitor(other, bounds)) return TRUE;
  search.above.push_back(display::win::GetScreenWin()->ScreenToDIPRect(search.own, gfx::Rect(bounds)));
  return TRUE;
}

HWND HandleOf(gfx::NativeWindow window) { return window && window->GetHost() ? window->GetHost()->GetAcceleratedWidget() : nullptr; }

}  // namespace

bool IsMinimizedFromMaximized(gfx::NativeWindow window) {
  WINDOWPLACEMENT placement = {.length = sizeof(placement)};
  HWND handle = HandleOf(window);
  return handle && ::IsIconic(handle) && ::GetWindowPlacement(handle, &placement) && (placement.flags & WPF_RESTORETOMAXIMIZED);
}

void SetWindowCloaked(gfx::NativeWindow window, bool cloaked) {
  const BOOL value = cloaked ? TRUE : FALSE;
  if (HWND handle = HandleOf(window)) ::DwmSetWindowAttribute(handle, DWMWA_CLOAK, &value, sizeof(value));
}

void StackWindowBehind(gfx::NativeWindow window, gfx::NativeWindow other) {
  const HWND own = HandleOf(window);
  if (!own) return;
  // Behind the desktop nobody would see it, and behind a window that stays on top it would stay on top too: with no other to go behind it
  // goes above the rest, which is below those.
  HWND above = HWND_TOP;
  for (HWND candidate : {HandleOf(other), ::GetForegroundWindow()}) {
    if (!candidate || candidate == own || (::GetWindowLongPtr(candidate, GWL_EXSTYLE) & WS_EX_TOPMOST)) continue;
    wchar_t name[16] = {};
    ::GetClassNameW(candidate, name, std::size(name));
    const std::wstring_view kind(name);
    if (kind == L"Progman" || kind == L"WorkerW") continue;
    above = candidate;
    break;
  }
  ::SetWindowPos(own, above, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

bool IsForegroundApp() {
  DWORD process = 0;
  ::GetWindowThreadProcessId(::GetForegroundWindow(), &process);
  return process == ::GetCurrentProcessId();
}

bool IsControlKeyHeld() { return IsKeyDown(VK_CONTROL); }

// Asked where macOS has the Command key change what a click does; Windows has Ctrl there, as Chromium's own link clicks do.
bool IsCommandKeyHeld() { return IsKeyDown(VK_CONTROL); }

namespace internal {
// Windows runs native menus and window moves and resizes in a message loop of its own, which the thread's state names.
bool IsTrackingEvents() {
  GUITHREADINFO info = {.cbSize = sizeof(info)};
  return ::GetGUIThreadInfo(::GetCurrentThreadId(), &info) && (info.flags & (GUI_INMENUMODE | GUI_INMOVESIZE | GUI_POPUPMENUMODE)) != 0;
}
}  // namespace internal

// Visible windows of any app above `window`, in DIPs. Left out, as on macOS: the window's own bubbles (windows it owns), windows other desktops or the system
// cloak, click-through ones, and display-sized see-through tool windows, which are overlays rather than something that covers the page (a full-screen player kept on top does cover it). Only bounds, styles and
// owners are read: no titles or contents.
std::vector<gfx::Rect> WindowsAbove(gfx::NativeWindow window) {
  AboveSearch search = {.own = HandleOf(window)};
  if (search.own) ::EnumWindows(&AddWindowAbove, reinterpret_cast<LPARAM>(&search));
  return std::move(search.above);
}

}  // namespace crescent
