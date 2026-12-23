// Copyright 2026 Crescent Authors. MIT License.
// The Quick Window's global hotkey on Windows (Settings › Links): RegisterHotKey on Chromium's own message window, which works from any app. The rules are
// quick_window_hotkey_mac.mm's: one hotkey for the whole app, held by the Profile that asked for it last, or, when settings.toml sets it, by every Profile, opening
// Little Crescent in the Profile of the window that was last active.
#include "crescent/quick_window.h"

#include <windows.h>

#include <memory>

#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "base/scoped_observation.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_observer.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "components/prefs/pref_service.h"
#include "crescent/file_settings.h"
#include "crescent/quick_window_policy.h"
#include "ui/gfx/win/singleton_hwnd_hot_key_observer.h"
#include "url/gurl.h"

namespace crescent {
namespace {

struct RegisteredHotkey : ProfileObserver {
  std::unique_ptr<gfx::SingletonHwndHotKeyObserver> observer;  // registered while it lives
  base::ScopedObservation<Profile, ProfileObserver> profile{this};
  QuickWindowHotkey key = QuickWindowHotkey::kOff;
  bool from_file = false;  // the registered key is the one settings.toml sets: every Profile has it

  void Clear() {
    observer.reset();
    profile.Reset();
    key = QuickWindowHotkey::kOff;
    from_file = false;
  }
  // The keys go back to the system with the Profile that asked for them; the file's belong to the Profiles that are left.
  void OnProfileWillBeDestroyed(Profile*) override {
    if (from_file) profile.Reset();
    else Clear();
  }
};
RegisteredHotkey& Registered() {
  static base::NoDestructor<RegisteredHotkey> registered;
  return *registered;
}

void HotkeyPressed(HWND, UINT, WPARAM, LPARAM) {
  Profile* profile = Registered().profile.GetSource();
  if (Registered().from_file) {
    // The Profile the person is working in: its last active window (a private window belongs to its original Profile).
    if (auto* front = GetLastActiveBrowserWindowInterfaceWithAnyProfile()) profile = front->GetProfile()->GetOriginalProfile();
  }
  if (profile) OpenQuickWindowFromHotkey(profile);
}

// The keys QuickWindowHotkeyLabel names.
int ModifiersFor(QuickWindowHotkey key) {
  switch (key) {
    case QuickWindowHotkey::kControlOptionSpace: return MOD_CONTROL | MOD_ALT;
    case QuickWindowHotkey::kControlOptionCommandSpace: return MOD_CONTROL | MOD_ALT | MOD_SHIFT;
    case QuickWindowHotkey::kOff: break;
  }
  return 0;
}

}  // namespace

void SyncQuickWindowHotkey(Profile* profile) {
  if (!profile || profile->IsOffTheRecord()) return;
  const auto* pref = profile->GetPrefs()->FindPreference(kQuickWindowHotkeyPref);
  const QuickWindowHotkey wanted = QuickWindowHotkeyFromInt(pref && pref->GetValue()->is_int() ? pref->GetValue()->GetInt() : 0);
  const bool from_file = FileSettings::Get().Sets(kQuickWindowHotkeyPref);
  RegisteredHotkey& registered = Registered();
  // settings.toml's key is the same in every Profile: once it is registered, the Profiles that are told about it one after another change nothing.
  if (from_file && registered.from_file && registered.observer && registered.key == wanted) return;
  // The file's line was taken out: its registration goes, and the Profiles' own settings decide again (this one, then the next one told).
  if (registered.from_file && !from_file) registered.Clear();
  // Another Profile's setting stays while this one asks for nothing and it isn't the one that holds the key.
  if (wanted == QuickWindowHotkey::kOff && !from_file && !registered.profile.IsObservingSource(profile)) return;
  registered.Clear();
  if (wanted == QuickWindowHotkey::kOff) return;
  // MOD_NOREPEAT: holding the keys opens one window, as on macOS.
  registered.observer =
      gfx::SingletonHwndHotKeyObserver::Create(base::BindRepeating(&HotkeyPressed), VK_SPACE, ModifiersFor(wanted) | MOD_NOREPEAT);
  if (!registered.observer) return;  // taken by another app: nothing is registered, and Settings still shows the choice
  registered.profile.Observe(profile);
  registered.key = wanted;
  registered.from_file = from_file;
}

bool QuickWindowHotkeyRegistered() { return Registered().key != QuickWindowHotkey::kOff; }

}  // namespace crescent
