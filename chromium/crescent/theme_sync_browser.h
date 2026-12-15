// Copyright 2026 Crescent Authors. MIT License.
// The browser's one theme sync (theme_sync_host.h): where the personal Hub is on, through the Hub; on a computer that joined one, through its replica. "Sync my
// themes" is settings.toml's [sync] themes (Local State, kSyncThemesPref). UI thread only.
//
// For screenshots only, and only with --user-data-dir: --crescent-theme-sync-qa-view=<id>=<what>,... shows a made-up state with no Hub, <what> being "synced" or
// a reason of theme_sync.h (MASS_DELETE_HELD brings up the question). Its buttons clear the made-up question and change nothing.
#ifndef CRESCENT_THEME_SYNC_BROWSER_H_
#define CRESCENT_THEME_SYNC_BROWSER_H_

#include <set>
#include <string>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "crescent/theme_sync_host.h"

namespace crescent {

inline constexpr char kThemeSyncQaViewSwitch[] = "crescent-theme-sync-qa-view";
// What the sync card says of a switch that can be used.
inline constexpr char16_t kThemeSyncSwitchName[] = u"Sync my themes";

// At the first window; once.
void StartThemeSync();
// What Settings and the theme cards show; empty before StartThemeSync.
ThemeSyncHost::View ThemeSyncState();
std::set<std::string> SyncedThemeIds();
// Why theme sync cannot be switched on here, in plain words; empty when it can.
std::u16string ThemeSyncUnavailableReason();
base::CallbackListSubscription SubscribeThemeSync(base::RepeatingClosure callback);
// The answers to the question about deleting the themes ThemeSyncState().ask_delete names. "Delete everywhere" is taken when the question is drawn: it deletes
// the themes named then, and no theme the question has come to name since.
base::RepeatingClosure ThemeSyncDeleteEverywhereAnswer();
void ThemeSyncBringBack();

}  // namespace crescent

#endif  // CRESCENT_THEME_SYNC_BROWSER_H_
