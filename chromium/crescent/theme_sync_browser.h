// Copyright 2026 Crescent Authors. MIT License.
// The browser's one theme sync (theme_sync_host.h): where the personal Hub is on, through the Hub; on a computer that joined one, through its replica. "Sync my
// themes" is settings.toml's [sync] themes (Local State, kSyncThemesPref). UI thread only.
// Beside it, on the same Hub and under the same account link, is "Sync my customizations" (entry_sync_host.h): a switch of its own that no file has.
//
// For screenshots only, and only with --user-data-dir: --crescent-theme-sync-qa-view=<id>=<what>,... shows a made-up state with no Hub, <what> being "synced" or
// a reason of theme_sync.h (MASS_DELETE_HELD brings up the question). Its buttons clear the made-up question and change nothing. Two more entries show the account link
// (docs/plans/v0.2/sync-phase-1.md 5.5): "@link=other:<first>:<now>" (the first account's email, then the one now in use; either may be empty) and "@link=unknown".
// Their Sync button writes nothing either.
#ifndef CRESCENT_THEME_SYNC_BROWSER_H_
#define CRESCENT_THEME_SYNC_BROWSER_H_

#include <set>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "build/build_config.h"
#include "crescent/config_link_text.h"
#include "crescent/theme_sync_host.h"
#if !BUILDFLAG(IS_WIN)
#include <native/core/sync/entry_host.h>
#endif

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
// What Settings says of the account link for `view` (config_link_text.h). `profile_account_id` is the account of the Settings window's Profile while it is signed in ("" when it is not
// or the account service has not told its id yet); the emails of the two accounts are looked up here, only while a loaded Profile is signed in to them.
ConfigLinkTextInput ThemeSyncLinkText(const ThemeSyncHost::View& view, const std::string& profile_account_id);
// The question's Move (ThemeSyncHost::MoveToParty); `done` hears how it went, later (the owner is on disk first). The made-up QA view writes nothing.
void ThemeSyncMove(const sync::ConfigParty& named, base::OnceCallback<void(ThemeSyncHost::MoveResult)> done);
base::CallbackListSubscription SubscribeThemeSync(base::RepeatingClosure callback);
// The answers to the question about deleting the themes ThemeSyncState().ask_delete names. "Delete everywhere" is taken when the question is drawn: it deletes
// the themes named then, and no theme the question has come to name since.
base::RepeatingClosure ThemeSyncDeleteEverywhereAnswer();
void ThemeSyncBringBack();

#if !BUILDFLAG(IS_WIN)
// ---- "Sync my customizations" ---- (SubscribeThemeSync tells of a change of it too)
inline constexpr char16_t kEntrySyncSwitchName[] = u"Sync my customizations";
// What its card shows.
sync::EntryView EntrySyncState();
// Why it cannot be switched on here, in plain words; empty when it can.
std::u16string EntrySyncUnavailableReason();
// A button of one of its questions: the answer for the entries `asked` as they are drawn, and for no other version of them.
base::RepeatingClosure EntrySyncAnswer(std::vector<sync::EntryShown> asked, bool use_here);
#endif

}  // namespace crescent

#endif  // CRESCENT_THEME_SYNC_BROWSER_H_
