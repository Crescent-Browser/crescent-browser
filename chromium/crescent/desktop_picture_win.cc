// Copyright 2026 Crescent Authors. MIT License.
// Nothing uses this yet: recordings are made on macOS only so far (docs/plans/v0.2/page-recording.md).
#include "crescent/desktop_picture.h"

#include <windows.h>

#include <objbase.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include "base/files/file_util.h"
#include "ui/aura/window.h"
#include "ui/aura/window_tree_host.h"

namespace crescent {

DesktopPictureAsk AskForDesktopPicture(gfx::NativeWindow window) {
  DesktopPictureAsk ask;
  Microsoft::WRL::ComPtr<IDesktopWallpaper> desktop;
  if (FAILED(::CoCreateInstance(__uuidof(DesktopWallpaper), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&desktop)))) return ask;
  HWND const handle = window ? window->GetHost()->GetAcceleratedWidget() : nullptr;
  const HMONITOR screen = ::MonitorFromWindow(handle, MONITOR_DEFAULTTOPRIMARY);
  MONITORINFO about = {};
  about.cbSize = sizeof(about);
  UINT count = 0;
  if (!::GetMonitorInfoW(screen, &about) || FAILED(desktop->GetMonitorDevicePathCount(&count))) return ask;
  for (UINT i = 0; i < count; ++i) {
    LPWSTR name = nullptr, file = nullptr;
    RECT place = {};
    if (FAILED(desktop->GetMonitorDevicePathAt(i, &name))) continue;
    // One that is not connected has no place.
    if (desktop->GetMonitorRECT(name, &place) == S_OK && ::EqualRect(&place, &about.rcMonitor) && SUCCEEDED(desktop->GetWallpaper(name, &file)) && file) ask.file = base::FilePath(file);
    ::CoTaskMemFree(file);
    ::CoTaskMemFree(name);
  }
  return ask;
}

base::FilePath FindDesktopPicture(const DesktopPictureAsk& ask, const base::FilePath& support) {
  // Windows names no file for a plain colour. Its own copy may then be an old one.
  if (ask.file.empty()) return base::FilePath();
  if (base::PathExists(ask.file)) return ask.file;
  // The person moved or deleted the picture: Windows shows the copy it made.
  const base::FilePath copy = support.Append(L"Microsoft").Append(L"Windows").Append(L"Themes").Append(L"TranscodedWallpaper");
  return base::PathExists(copy) ? copy : base::FilePath();
}

base::FilePath DesktopPictureFolder() {
  PWSTR folder = nullptr;
  const bool known = SUCCEEDED(::SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &folder));
  const base::FilePath found = known ? base::FilePath(folder) : base::FilePath();
  ::CoTaskMemFree(folder);
  return found;
}

}  // namespace crescent
