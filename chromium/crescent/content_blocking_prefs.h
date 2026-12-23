// Copyright 2026 Crescent Authors. MIT License.
// The preferences of blocking ads, trackers and cookie banners (content_blocking_policy.h has the names and the rules): the two switches are local state, one
// setting for every Profile on this computer, on by default; the list of sites with blocking off is a Profile preference that is never synced (nothing syncs in
// 1.0, docs/plans/content-blocking-desktop.md D2) and goes with the Profile's folder when the Profile is deleted.
#pragma once

#include <string>
#include <vector>

#include "base/values.h"
#include "components/pref_registry/pref_registry_syncable.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "crescent/content_blocking_policy.h"
#include "crescent/default_browser_trial_prefs.h"

namespace crescent {

inline void RegisterBlockingLocalStatePrefs(PrefRegistrySimple* registry) {
  registry->RegisterBooleanPref(kBlockAdsAndTrackersPref, true);
  registry->RegisterBooleanPref(kBlockCookieBannersPref, true);
  registry->RegisterInt64Pref(kBlockingPackSequencePref, 0);
  // The default-browser trial's record is Local State too, and this is the Local State registration that is already wired into startup.
  RegisterDefaultBrowserTrialLocalStatePrefs(registry);
}

inline void RegisterBlockingProfilePrefs(user_prefs::PrefRegistrySyncable* registry) {
  registry->RegisterBooleanPref(kBlockingPackBlocksPref, false);
  registry->RegisterListPref(kBlockingSitesOffPref);
}

inline bool AdsAndTrackersBlocked(const PrefService* local_state) { return !local_state || local_state->GetBoolean(kBlockAdsAndTrackersPref); }
inline bool CookieBannersBlocked(const PrefService* local_state) { return !local_state || local_state->GetBoolean(kBlockCookieBannersPref); }

// The Profile's list as the preference holds it, read back through the same rules as everything else: usable keys, sorted, once each, at most the cap.
inline std::vector<std::string> BlockingSitesOff(const PrefService* profile_prefs) {
  std::vector<std::string> stored;
  if (profile_prefs) {
    for (const base::Value& entry : profile_prefs->GetList(kBlockingSitesOffPref)) {
      if (entry.is_string()) stored.push_back(entry.GetString());
    }
  }
  return NormalizeSitesOff(stored);
}

// The one place the list is changed. `actor` is who asks: only the user may (content_blocking_policy.h).
inline SiteChange SetBlockingSiteOff(PrefService* profile_prefs, const std::string& key, bool off, BlockingActor actor) {
  std::vector<std::string> sites = BlockingSitesOff(profile_prefs);
  const SiteChange change = SetSiteOffBy(sites, key, off, actor);
  if (change != SiteChange::kChanged) return change;
  base::ListValue list;
  for (const std::string& site : sites) list.Append(site);
  profile_prefs->SetList(kBlockingSitesOffPref, std::move(list));
  return change;
}

// The list after the data of a host or a site group was cleared (content_blocking_policy.h: SitesOffAfterClear). Only the hosts the clear covers leave it; `group_of` is how Site
// Settings groups hosts.
inline void ForgetBlockingSites(PrefService* profile_prefs, DataClear kind, const std::string& name, const SiteGroupOf& group_of) {
  if (!profile_prefs) return;
  const std::vector<std::string> before = BlockingSitesOff(profile_prefs);
  const std::vector<std::string> after = SitesOffAfterClear(before, kind, name, group_of);
  if (after.size() == before.size()) return;
  base::ListValue list;
  for (const std::string& site : after) list.Append(site);
  profile_prefs->SetList(kBlockingSitesOffPref, std::move(list));
}

inline void ClearBlockingSitesOff(PrefService* profile_prefs) {
  if (profile_prefs) profile_prefs->ClearPref(kBlockingSitesOffPref);
}

}  // namespace crescent
