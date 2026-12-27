// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include "crescent/split_widths.h"
#include "crescent/workspace_registry.h"
#include "crescent/space_icon_policy.h"
#include "crescent/browser_import.h"
#include "crescent/folder_registry.h"
#include "crescent/settings_policy.h"
#include "crescent/settings_icon_policy.h"
#include "crescent/appearance.h"
#include "crescent/themes.h"
#include "crescent/settings_features.h"
#include "crescent/page_frame.h"
#include "crescent/peek_policy.h"
#include "crescent/start_page.h"
#include "crescent/tab_appearance.h"
#include "crescent/command_bar_scope.h"
#include "crescent/crash_recovery.h"
#include "crescent/crescent_export.h"
#include "crescent/move_to_policy.h"
#include "crescent/archive_expiry_policy.h"
#include "crescent/snapshot_cleanup_policy.h"
#include "crescent/snapshot_policy.h"
#include "crescent/boost_store.h"
#include "build/build_config.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
namespace crescent {
// The page-top drag setting that page bars replaced: registered only so a
// value a Profile still stores can be cleared.
inline constexpr char kObsoleteWebpageTopDragPref[] = "crescent.webpage_top_drag";
// A Space moved to another Profile that the browser has not finished moving (Local State; crescent/space_menu.cc: RepairInterruptedSpaceMoves).
inline constexpr char kHubInstallationPref[] = "crescent.hub_installation";
inline constexpr char kPendingHubReleasePref[] = "crescent.pending_hub_release";  // Profile-scoped reservation UUID.
// Profile-scoped: the account (the service's id) this Profile chose Crescent Cloud for. A setup state of its own: it keeps a Cloud setup going across restarts.
inline constexpr char kCloudHostedPref[] = "crescent.cloud_hosted";
// Profile-scoped: the Hub relationship whose person turned this Mac away. Nothing is asked of that Hub again, also after a restart, until the person here says so.
inline constexpr char kHubDeniedPref[] = "crescent.hub_denied";
inline constexpr char kAccountReplicaPref[] = "crescent.account_replica";
// Local State: the account (the service's id for it, never the email address) that owns the saved client replica above. Empty for a replica saved before owners were recorded; a
// later answer for the account whose Hub it is adopts it (cloud_account_policy.h: ReplicaOwner). Switching to another account never deletes the first account's replica.
inline constexpr char kAccountReplicaOwnerPref[] = "crescent.account_replica_owner";
// Local State: the relationship (above) whose first full pull from the Hub has completed on this Mac: this Mac has joined that Hub and holds its library. Written once, when the
// replica first leaves its first bootstrap; cleared with the replica. A restart or a reloaded Welcome page still knows it (cloud_account_policy.h: ReplicaJoined).
inline constexpr char kAccountReplicaJoinedPref[] = "crescent.account_replica_joined";
// Local State: the pairings of the accounts that signed in here, one per account id (crescent/replica_slots.h). The three prefs above are only the pairing saved before
// accounts had slots (the "legacy" pairing): it moves into its owner's slot when that account's own answer shows it is theirs, and the three are cleared.
inline constexpr char kAccountReplicasPref[] = "crescent.account_replicas";
// Local State: the account (the service's id, never the email) whose Hub this Mac hosts; written when the account service says this Mac is that account's host. Empty for a Hub
// made before owners were recorded, and when no Hub is here. Another account is never offered to retire it, join beside it or link its phones to it.
inline constexpr char kHubOwnerPref[] = "crescent.hub_owner";
// Local State: the VPN route this Hub chose to be reached on away from home, {"provider": "tailscale", "host": "100.101.12.4"} (crescent/hub_routes.h). Empty when none. The same
// address is in the vault's `settings` collection for the joining Mac to read; this copy is what Settings shows, and what lets a later Check tell the route is still this Mac's own.
inline constexpr char kHubVpnPref[] = "crescent.hub_vpn";
// Local State, a joined Mac: the vault (DesktopSyncJoin::View::vault) of the Hub whose VPN route the person turned off here. While it names the Hub this Mac is joined to, the Welcome page
// and Settings do not check that route by themselves (crescent/hub_routes.h). Set by Turn off; cleared by Check connection or by turning the switch on again. Empty when none; a value
// naming another Hub (after a move of the Hub, or joining another one) means nothing.
inline constexpr char kHubVpnDeclinedPref[] = "crescent.hub_vpn_declined";
// Local State: the move of the Hub under way on this computer (issue #274; crescent/hub_move.h), as {"role":"from"|"to","moveId","relationship","account","state","seq","peer":{...},"deadline","stamp",...}.
// Ids, names, routes and public records only: never a key, a scalar or a token. Empty when none. While it is not empty the account code stands aside: no answer of the account service is judged
// by the rules that host, join or forget a Hub (cloud_account.cc), because they would act on a computer that is half way between the two.
inline constexpr char kHubMovePref[] = "crescent.hub_move";
// Local State: the move of the Hub to or from Crescent Cloud that is kept on this computer (crescent/hosted_move.h), as {"direction":"upload"|"home","account","stamp","moveId","relationship",
// "role", "state", ...}. Written before the move starts and removed once nothing of it is left to do here. While it is not empty the other ways this computer changes what it is stand aside.
// Ids and states only: never a key, a token or a Recovery Kit.
inline constexpr char kHostedMovePref[] = "crescent.hosted_move";
// Local State: what is kept about a Crescent Cloud plan that ends, for each account signed in here (crescent/plan_end_engine.h): the account service's last answer as it came, the library's id on
// Crescent Cloud, and what the move by itself waits for. Computer names and ids, codes and numbers; never a key or a token.
inline constexpr char kPlanEndPref[] = "crescent.plan_end";
// Local State: the Hub this computer was before it moved its library to Crescent Cloud, {"folder","account"}: a move back home starts from it. The folder is never deleted.
inline constexpr char kHostedKeptHubPref[] = "crescent.hosted_kept_hub";
// Local State: the account (the service's id, never the email) whose Hub Mac removed this Mac and signed it out (mac_sync_policy.h: StepForRemovedMac). While it names the account that signs in
// again, that sign-in joins the Hub again as a new Mac; it is cleared when that join has begun, or when another account signs in. Empty otherwise.
inline constexpr char kRemovedByHubPref[] = "crescent.removed_by_hub";
// Local State: the Profiles (their folders) in which a person has signed in to that account since. Only one of these may put this computer back in the library, and only their sessions of the account are used: one that
// was saved before the removal is ended wherever it is found (CloudAccount::OnLoaded), whatever restarted or loaded the Profile.
inline constexpr char kSignedInAfterRemovalPref[] = "crescent.signed_in_after_removal";
// Local State: {Profile folder name: Crescent account id} for the Profiles signed in to an account (the service's id, never the email, never a token). It is read without loading or decrypting a
// session, so a Profile that is closed (unloaded) is still known to be signed in to the same account (cloud_account_policy.h: CountSameAccountSessions). Written when a Profile signs in
// or its session is checked, removed when it signs out.
inline constexpr char kProfileAccountsPref[] = "crescent.profile_accounts";
// Local State: {Profile folder name: [Crescent account ids]}: every account the Profile has been signed in to since it was last put in a library here, and kept when it signs out. A Profile that was signed in
// to another account than the library's is no longer that library's (cloud_account_policy.h: FoldersSignedInElsewhere). Emptied when the person adds the Profile to a library.
inline constexpr char kProfileAccountsSincePref[] = "crescent.profile_accounts_since_link";
// On the Hub's own computer: the folders whose notice about that was dismissed (mac_sync.h: HostNotices). A joined computer keeps its notices with the sync data.
inline constexpr char kSignedInElsewhereSeenPref[] = "crescent.signed_in_elsewhere_seen";
// Local State: the first pull of a Mac that joined a Hub in Welcome (first_pull_policy.h: Serialize), as text. The snapshot's journal cursor, the Hub's own Profile id, the ids of the other Hub Profiles this
// Mac makes Profiles for, the Profile each was made as, the first-join marker, and how far each target was durably applied. Ids, folder names and numbers only. Empty when no pull was begun. While it says
// "pending" the first-run window is held on the pull screen and no browser window shows; a restart brings the screen back.
inline constexpr char kFirstPullPref[] = "crescent.first_pull";
// Pages that named a Profile with no prepared window when the first pull revealed its window, and every queued page kept because no window could be shown (profile ""): they open in the Profile Welcome ran in (MacSync::DeliverWaiting). Kept so that quitting before they open does not lose them. A JSON list of {url, untrusted, profile}.
inline constexpr char kFirstPullWaitingPref[] = "crescent.first_pull_waiting";
// Local State: per library (the vault's id), {"local": [folders this Mac keeps to itself], "gone": [Profiles of the library the person deleted here]} (mac_sync_policy.h: LibraryMemory).
inline constexpr char kLibraryProfilesPref[] = "crescent.library_profiles";
// Local State: {Profile folder name: Crescent account id} of the account whose library the Profile has synced (mac_sync.cc). What one account synced here is never merged into another's
// (mac_sync_policy.h: HoldsAnotherAccountsLibrary), so this stays after that account signs out.
inline constexpr char kSyncedAccountsPref[] = "crescent.synced_accounts";
// Profile-scoped, the default Profile of a first setup that imported into it (import_default_policy.h): {"phase":"reserved"|"committed","token":<source token>}, and what Undo needs
// ({"token","name_before","name_imported","icon_before","icon_imported","spaces_added":[..],"folders_added":[..],"bookmarks_added":[..],"stores_added":[..]}).
inline constexpr char kImportInPlacePref[] = "crescent.import_in_place";
inline constexpr char kImportInPlaceUndoPref[] = "crescent.import_in_place_undo";
// Profile-scoped, LEGACY: an earlier build set this when the person chose "Use without multi-device sync" while the account's Hub is on another Mac, or "Stop syncing this Mac". Neither choice exists
// now (2026-12-06: every Crescent signed in to an account that has a Hub is on that Hub), so nothing sets it; a signed-in Mac that still has it clears it on the next start and connects
// (mac_sync_policy.h: TreatLegacyStop). It stays registered only so that the old value can be read and cleared.
inline constexpr char kJoinPausedPref[] = "crescent.sync_join_paused";
// Profile-scoped: this Profile was signed out because the Hub Mac removed this Mac (CloudAccount::CheckRemovedByHub). Its Settings and Welcome say so until it signs in again; another
// Profile never does. Set only once the sign-out has worked.
inline constexpr char kSignedOutByHubPref[] = "crescent.signed_out_by_hub";
inline constexpr char kPendingSpaceMovesPref[] = "crescent.pending_space_moves";
inline constexpr char kWelcomeLibraryPref[] = "crescent.onboarding.library";
// Profile pref: the last change of the themes' defaults that this Profile's stored looks were brought up to (MigrateThemeDefaults).
inline constexpr char kThemeDefaultsVersionPref[] = "crescent.theme.defaults_version";
// The ids of Spaces a move taken back removed from this Profile (its Preferences; profile_delete_policy.h: DeadSpacesAfterRollback): a tab restored with one of them is closed (space_menu.cc).
inline constexpr char kDeadSpacesPref[] = "crescent.dead_spaces";
// By a dead id whose move was taken back: the identities of the pages that move had copied there (profile_delete_policy.h: DeadTabStays).
inline constexpr char kDeadSpaceCopiesPref[] = "crescent.dead_space_copies";
// Local State: "Sync my themes" (issue #281), a choice of this computer. Its home is settings.toml ([sync] themes; native/core/config/settings_map.cc).
inline constexpr char kSyncThemesPref[] = "crescent.sync.themes";
// Local State: per library, what this computer and the vault last agreed each look is (look_sync.h: LookMemory), key -> [this computer's fingerprint, the record's].
inline constexpr char kLookSyncPref[] = "crescent.look_sync";
// Local State: per library, what this computer handled and asked for of the archive requests between computers (archive_request.h: ArchiveMemory, as text).
inline constexpr char kArchiveRequestsPref[] = "crescent.archive_requests";
// Local State: this computer told the others that it archives a tab when asked. A build that does not do it takes that back once (archive_elsewhere.cc).
inline constexpr char kArchiveCanSaidPref[] = "crescent.archive_can_said";
// Local State: when each tab was last used, by its own id, for at most 8 days, and since when that is known (tab_use.h).
inline constexpr char kTabUsePref[] = "crescent.tab_use";
inline void RegisterSetupAndMovePrefs(PrefRegistrySimple* registry) {
  registry->RegisterBooleanPref(kSyncThemesPref, false);
  registry->RegisterDictionaryPref(kLookSyncPref);
  registry->RegisterDictionaryPref(kArchiveRequestsPref);
  registry->RegisterBooleanPref(kArchiveCanSaidPref, false);
  registry->RegisterDictionaryPref(kTabUsePref);
  registry->RegisterListPref(kPendingSpaceMovesPref);
  registry->RegisterStringPref(kHubInstallationPref, "");
  registry->RegisterStringPref(kPlanEndPref, "");
  registry->RegisterStringPref(kAccountReplicaPref, "");
  registry->RegisterStringPref(kAccountReplicaOwnerPref, "");
  registry->RegisterStringPref(kAccountReplicaJoinedPref, "");
  registry->RegisterDictionaryPref(kAccountReplicasPref);
  registry->RegisterStringPref(kHubOwnerPref, "");
  registry->RegisterStringPref(kRemovedByHubPref, "");
  registry->RegisterDictionaryPref(kSignedInAfterRemovalPref);
  registry->RegisterDictionaryPref(kProfileAccountsPref);
  registry->RegisterDictionaryPref(kProfileAccountsSincePref);
  registry->RegisterDictionaryPref(kSignedInElsewhereSeenPref);
  registry->RegisterStringPref(kFirstPullPref, "");
  registry->RegisterStringPref(kFirstPullWaitingPref, "");
  registry->RegisterDictionaryPref(kLibraryProfilesPref);
  registry->RegisterDictionaryPref(kSyncedAccountsPref);
  registry->RegisterDictionaryPref(kHubVpnPref);
  registry->RegisterStringPref(kHubVpnDeclinedPref, "");
  registry->RegisterDictionaryPref(kHubMovePref);
  registry->RegisterDictionaryPref(kHostedMovePref);
  registry->RegisterDictionaryPref(kHostedKeptHubPref);
}
inline void RegisterWorkspacePrefs(PrefRegistrySimple* registry) {
  registry->RegisterStringPref(kPendingHubReleasePref, "");
  registry->RegisterStringPref(kCloudHostedPref, "");
  registry->RegisterStringPref(kHubDeniedPref, "");
  registry->RegisterBooleanPref(kJoinPausedPref, false);
  registry->RegisterBooleanPref(kSignedOutByHubPref, false);
  registry->RegisterBooleanPref(kObsoleteWebpageTopDragPref, false);
  registry->RegisterDictionaryPref(kImportedLibraryPref);
  registry->RegisterDictionaryPref("crescent.import_jobs");
  registry->RegisterDictionaryPref(kImportInPlacePref);
  registry->RegisterDictionaryPref(kImportInPlaceUndoPref);
  registry->RegisterDictionaryPref(kWorkspaceRegistryPref);
  registry->RegisterListPref(kDeadSpacesPref);
  registry->RegisterDictionaryPref(kDeadSpaceCopiesPref);
  // Boosts (boost_policy.h): per-site looks of this Profile; never synced, never exported.
  boost::RegisterBoostPrefs(registry);
  registry->RegisterStringPref(kProfileEmojiPref, "");
  registry->RegisterStringPref(kProfileSyncIdPref, "");
  registry->RegisterBooleanPref(kProfileSpacesRemovedPref, false);
  registry->RegisterStringPref(kProfileRemovedSpacePref, "");
  registry->RegisterStringPref(kProfileTrashedSpacePref, "");
  registry->RegisterDictionaryPref(kSidebarFoldersPref);
  registry->RegisterListPref(kKeptPinsPref);
  registry->RegisterDictionaryPref(kSyncMarksPref);
  registry->RegisterListPref(kRemovedPinsPref);
  registry->RegisterListPref(kRemovalMarkersPref);
  registry->RegisterDictionaryPref(kSplitWidthsPref);
  registry->RegisterListPref(kMoveRecentPref);
  registry->RegisterIntegerPref(kQuickStopsPref, 0);
  registry->RegisterIntegerPref(kAutoArchiveHours, 12);
  registry->RegisterIntegerPref(kNewDocumentProvider, 0);
  registry->RegisterStringPref(kConfluenceCreateURL, "");
  registry->RegisterBooleanPref(kAutomaticPiP, true);
  registry->RegisterBooleanPref(kSharedQuotes, true);
  registry->RegisterBooleanPref(kFolderPreviews, true);
  registry->RegisterBooleanPref(kFavoritesHintDismissedPref, false);
  registry->RegisterBooleanPref(kSoundEffects, true);
  registry->RegisterBooleanPref(kReorderHaptics, true);
  registry->RegisterBooleanPref(kSidebarEdgeReveal, true);
  registry->RegisterIntegerPref(kPageFramePref, static_cast<int>(PageFrame::kCard));
  registry->RegisterIntegerPref(kFavoriteColumnsPref, kDefaultFavoriteColumns);
  registry->RegisterBooleanPref(kDimUnloadedPref, false);
  registry->RegisterIntegerPref(kTabScalePref, kDefaultTabScale);
  registry->RegisterIntegerPref(kTabSpacingPref, kDefaultTabSpacing);
  registry->RegisterIntegerPref(kSidebarSidePref, kDefaultSidebarSide);
  // Settings › Advanced › Snapshots (crescent/snapshot_policy.h).
  registry->RegisterIntegerPref(kSnapshotLimitPref, kDefaultSnapshotLimitGb);
  registry->RegisterStringPref(kSnapshotModePref, "page");
  registry->RegisterDictionaryPref(kSnapshotCleanupNotePref);
  // The Archive's own clock for its 60 days (crescent/archive_expiry_policy.h).
  registry->RegisterDictionaryPref(kArchiveClockPref);
  registry->RegisterStringPref(kExportIdPref, std::string());
  registry->RegisterBooleanPref(kHideAiOverviewsPref, false);
  registry->RegisterBooleanPref(kHideAiOtherEnginesPref, false);
  registry->RegisterBooleanPref(kSafeSearchPref, false);
  registry->RegisterStringPref(kPrivateEnginePref, std::string());
  registry->RegisterBooleanPref(kPeekShiftClickPref, true);
  registry->RegisterBooleanPref(kPeekLeavingPinsPref, true);
  registry->RegisterBooleanPref(kPeekNewTabsPref, true);
  registry->RegisterIntegerPref(kPeekSizePref, kDefaultPeekSize);
  registry->RegisterIntegerPref(kPeekDimPref, kDefaultPeekDim);
  registry->RegisterBooleanPref(kTabSwitcherPref, true);
  registry->RegisterBooleanPref(kQuickWindowPref, true);
  registry->RegisterIntegerPref(kQuickWindowIdlePref, 0);
  registry->RegisterIntegerPref(kQuickWindowHotkeyPref, 0);
  registry->RegisterBooleanPref(kQuickWindowRememberSitePref, true);
  registry->RegisterListPref(kQuickWindowSiteSpacesPref);
  registry->RegisterListPref(kLinkRoutesPref);
  registry->RegisterListPref(kImportedArchivePref);
  registry->RegisterStringPref(kAppearanceModePref, kAppearanceSpectrum);
  registry->RegisterStringPref(kThemePref, ThemeId(Theme::kPrism));
  registry->RegisterDictionaryPref(kThemeOptionsPref);
  registry->RegisterIntegerPref(kThemeDefaultsVersionPref, 0);
  registry->RegisterBooleanPref(kOnboardingCompletedPref, false);
  registry->RegisterDictionaryPref(kWelcomeLibraryPref);
  registry->RegisterBooleanPref(kOnboardingNotificationsPref, false);
}
inline bool HasWritableWorkspaceRegistry(PrefService* prefs) {
  const auto* preference = prefs->FindPreference(kWorkspaceRegistryPref);
  if (!preference || !preference->IsUserModifiable()) return false;
  const auto* effective = preference->GetValue();
  // HasUserSetting is untyped. GetDict falls back on wrong-type stored data;
  // GetUserPrefValue diagnoses that mismatch. Check the resolved value's layer
  // instead, without invoking the invalid typed accessor or overwriting data.
  if (preference->HasUserSetting() &&
      (effective == prefs->GetDefaultPrefValue(kWorkspaceRegistryPref) ||
       effective == preference->GetRecommendedValue())) return false;
  return effective->is_dict() && IsValidWorkspaceRegistry(effective->GetDict());
}
// Once for each Profile and each step: the looks it has stored, its options for every theme and each Space's own look, are brought up (MigrateStoredLook).
// Only the Profile's own stored values are changed; a registry that cannot be written is left as it is. The themes must be loaded.
inline void MigrateThemeDefaults(PrefService* prefs) {
  if (!ThemePrefsRegistered(prefs) || !prefs->FindPreference(kThemeDefaultsVersionPref) ||
      prefs->GetInteger(kThemeDefaultsVersionPref) >= kThemeDefaultsVersion) {
    return;
  }
  const int version = prefs->GetInteger(kThemeDefaultsVersionPref);
  if (const base::Value* own = prefs->GetUserPrefValue(kThemeOptionsPref); own && own->is_dict()) {
    base::DictValue options = own->GetDict().Clone();
    bool changed = false;
    for (auto [id, stored] : options) {
      if (stored.is_dict()) changed |= MigrateStoredLook(version, id, stored.GetDict());
    }
    if (changed) prefs->SetDict(kThemeOptionsPref, std::move(options));
  }
  if (prefs->FindPreference(kWorkspaceRegistryPref) && HasWritableWorkspaceRegistry(prefs)) {
    base::DictValue registry = prefs->GetDict(kWorkspaceRegistryPref).Clone();
    bool changed = false;
    if (base::ListValue* spaces = registry.FindList("spaces")) {
      for (base::Value& space : *spaces) {
        base::DictValue* look = space.GetDict().FindDict("look");
        const std::string* id = look ? look->FindString("theme") : nullptr;
        if (id) changed |= MigrateStoredLook(version, std::string(*id), *look);
      }
    }
    if (changed) prefs->SetDict(kWorkspaceRegistryPref, std::move(registry));
  }
  prefs->SetInteger(kThemeDefaultsVersionPref, kThemeDefaultsVersion);
}
// The Profile's theme as the Space `space_id` has it stored (empty: the Profile's own): the Space's own look, else the Profile's theme, in the Space's colours
// for Afterglow (imported Spaces may carry their own). What is painted, previews aside, and what the theme-changed hook is told (theme_apply.cc).
inline ThemeSettings SavedSpaceThemeSettings(const PrefService* prefs, const std::string& space_id) {
  ThemeSettings settings = ReadThemeSettings(prefs);
  if (space_id.empty()) return settings;
  const auto* spaces = prefs->GetDict(kWorkspaceRegistryPref).FindList("spaces");
  if (!spaces) return settings;
  for (const auto& value : *spaces) {
    const auto* space = value.GetIfDict();
    const auto* id = space ? space->FindString("id") : nullptr;
    if (!id || *id != space_id) continue;
    if (auto look = SpaceLookSettings(*space, settings.prism_mode)) return *look;
    if (settings.theme.rules != Theme::kAfterglow) return settings;
    auto color = [&](const char* key) -> std::optional<PrismColor> {
      const auto* text = space->FindString(key);
      return text ? themecolor::FromHex(*text) : std::nullopt;
    };
    if (auto first = color("color")) {
      settings.custom1 = *first;
      settings.custom3.reset();  // the Profile's third colour goes with the Profile's first
      if (auto second = color("color2")) settings.custom2 = *second;
    }
    break;
  }
  return settings;
}
// The theme and Prism colour mode the theme-changed hook is told for that Space: what was chosen, which no theme file says.
inline void ChosenThemeForHooks(const PrefService* prefs, const std::string& space_id, std::string* theme, std::string* colour_mode) {
  const ThemeSettings settings = SavedSpaceThemeSettings(prefs, space_id);
  *theme = settings.theme.id;  // one of the five, or the folder name of a theme of the person's own
  *colour_mode = AppearanceModeName(settings.prism_mode);
}
// What a Profile's stored preferences need at each start, before anything reads them (patch 0008, MigrateObsoleteProfilePrefs).
inline void ClearObsoleteWorkspacePrefs(PrefService* prefs) {
  prefs->ClearPref(kObsoleteWebpageTopDragPref);
  MigrateThemeDefaults(prefs);
}
}  // namespace crescent
