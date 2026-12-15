// Copyright 2026 Crescent Authors. MIT License.
// The Quick Window's global hotkey on macOS (Settings › Links): a Carbon hot key (RegisterEventHotKey), which works from
// any app and needs no Accessibility permission. One hot key for the whole app.
//   * Set by Profiles (settings.toml does not set it): the Profile that asked for it last holds the key and opens Little Crescent.
//   * Set by settings.toml (crescent/file_settings.h): it is the same for every Profile, so it is registered once, and the key opens Little Crescent in the
//     Profile of the browser window that was last active (the one the person is working in), not in whichever Profile was told about the file last.
#include "crescent/quick_window.h"

#import <Carbon/Carbon.h>

#include "base/memory/weak_ptr.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "components/prefs/pref_service.h"
#include "crescent/file_settings.h"
#include "crescent/quick_window_policy.h"
#include "url/gurl.h"

namespace crescent {
namespace {

EventHotKeyRef g_hot_key = nullptr;
EventHandlerRef g_handler = nullptr;
base::WeakPtr<Profile>* g_profile = nullptr;
QuickWindowHotkey g_registered = QuickWindowHotkey::kOff;
bool g_from_file = false;  // the registered key is the one settings.toml sets: every Profile has it

OSStatus HotKeyPressed(EventHandlerCallRef, EventRef event, void*) {
  EventHotKeyID id;
  if (GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID, nullptr, sizeof(id), nullptr, &id) != noErr ||
      id.signature != 'Crsc') {
    return eventNotHandledErr;
  }
  Profile* profile = g_profile && *g_profile ? g_profile->get() : nullptr;
  if (g_from_file) {
    // The Profile the person is working in: its last active window (a private window belongs to its original Profile).
    if (auto* front = GetLastActiveBrowserWindowInterfaceWithAnyProfile()) profile = front->GetProfile()->GetOriginalProfile();
  }
  if (profile) OpenQuickWindowFromHotkey(profile);
  return noErr;
}

UInt32 ModifiersFor(QuickWindowHotkey key) {
  switch (key) {
    case QuickWindowHotkey::kControlOptionSpace: return controlKey | optionKey;
    case QuickWindowHotkey::kControlOptionCommandSpace: return controlKey | optionKey | cmdKey;
    case QuickWindowHotkey::kOff: break;
  }
  return 0;
}

}  // namespace

void SyncQuickWindowHotkey(Profile* profile) {
  if (!profile || profile->IsOffTheRecord()) return;
  const auto* pref = profile->GetPrefs()->FindPreference(kQuickWindowHotkeyPref);
  const QuickWindowHotkey wanted =
      QuickWindowHotkeyFromInt(pref && pref->GetValue()->is_int() ? pref->GetValue()->GetInt() : 0);
  const bool from_file = FileSettings::Get().Sets(kQuickWindowHotkeyPref);
  // settings.toml's key is the same in every Profile: once it is registered, the Profiles that are told about it one after another change nothing.
  if (from_file && g_from_file && g_hot_key && g_registered == wanted) return;
  // The file's line was taken out: its registration goes, and the Profiles' own settings decide again (this one, then the next one told).
  if (g_from_file && !from_file && g_hot_key) {
    UnregisterEventHotKey(g_hot_key);
    g_hot_key = nullptr;
    g_registered = QuickWindowHotkey::kOff;
    g_from_file = false;
    delete g_profile;
    g_profile = nullptr;
  }
  // Another Profile's setting stays while this one asks for nothing and it isn't the one that holds the key.
  if (wanted == QuickWindowHotkey::kOff && !from_file && (!g_profile || g_profile->get() != profile)) return;
  if (g_hot_key) {
    UnregisterEventHotKey(g_hot_key);
    g_hot_key = nullptr;
  }
  g_registered = QuickWindowHotkey::kOff;
  g_from_file = false;
  delete g_profile;
  g_profile = nullptr;
  if (wanted == QuickWindowHotkey::kOff) return;
  if (!g_handler) {
    const EventTypeSpec spec = {kEventClassKeyboard, kEventHotKeyPressed};
    InstallApplicationEventHandler(&HotKeyPressed, 1, &spec, nullptr, &g_handler);
  }
  const EventHotKeyID id = {'Crsc', 1};
  if (RegisterEventHotKey(kVK_Space, ModifiersFor(wanted), id, GetApplicationEventTarget(), 0, &g_hot_key) == noErr) {
    g_profile = new base::WeakPtr<Profile>(profile->GetWeakPtr());
    g_registered = wanted;
    g_from_file = from_file;
  } else {
    g_hot_key = nullptr;  // taken by another app: nothing is registered, and Settings still shows the choice
  }
}

bool QuickWindowHotkeyRegistered() {
  return g_registered != QuickWindowHotkey::kOff;
}

}  // namespace crescent
