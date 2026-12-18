// Copyright 2026 Crescent Authors. MIT License.
// The default-browser trial's record in Local State (default_browser_trial_policy.h has the keys and the rules). One record for the computer. Header-only, so
// the Local State registration (content_blocking_prefs.h's RegisterBlockingLocalStatePrefs, which already runs at startup) can call it without a new patch.
#ifndef CRESCENT_DEFAULT_BROWSER_TRIAL_PREFS_H_
#define CRESCENT_DEFAULT_BROWSER_TRIAL_PREFS_H_

#include <cstdint>
#include <optional>
#include <string>

#include "base/values.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "crescent/default_browser_trial_policy.h"

namespace crescent {

inline void RegisterDefaultBrowserTrialLocalStatePrefs(PrefRegistrySimple* registry) {
  registry->RegisterDictionaryPref(kDefaultBrowserTrialPref);
}

// The stored record, or nothing when there is none or it cannot be right (TrialRecordUsable).
inline std::optional<DefaultBrowserTrial> ReadDefaultBrowserTrial(const PrefService* local_state, int64_t now) {
  if (!local_state || !local_state->FindPreference(kDefaultBrowserTrialPref)) return std::nullopt;
  const base::DictValue& dict = local_state->GetDict(kDefaultBrowserTrialPref);
  const std::optional<double> started = dict.FindDouble(kTrialStartedKey);
  const std::optional<double> ends = dict.FindDouble(kTrialEndsKey);
  if (!started || !ends) return std::nullopt;
  DefaultBrowserTrial trial;
  trial.started = static_cast<int64_t>(*started);
  trial.ends = static_cast<int64_t>(*ends);
  if (const std::string* previous = dict.FindString(kTrialPreviousKey)) trial.previous = *previous;
  if (!TrialRecordUsable(trial, now)) return std::nullopt;
  return trial;
}

inline void WriteDefaultBrowserTrial(PrefService* local_state, const DefaultBrowserTrial& trial) {
  if (!local_state || !local_state->FindPreference(kDefaultBrowserTrialPref)) return;
  local_state->SetDict(kDefaultBrowserTrialPref, base::DictValue()
                                                      .Set(kTrialPreviousKey, trial.previous)
                                                      .Set(kTrialStartedKey, static_cast<double>(trial.started))
                                                      .Set(kTrialEndsKey, static_cast<double>(trial.ends)));
}

inline void ClearDefaultBrowserTrial(PrefService* local_state) {
  if (local_state && local_state->FindPreference(kDefaultBrowserTrialPref)) local_state->ClearPref(kDefaultBrowserTrialPref);
}

}  // namespace crescent

#endif  // CRESCENT_DEFAULT_BROWSER_TRIAL_PREFS_H_
