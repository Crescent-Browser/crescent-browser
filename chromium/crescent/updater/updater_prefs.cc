// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/updater/updater_prefs.h"

#include "components/prefs/pref_registry_simple.h"

namespace crescent::updater {

void RegisterUpdaterLocalStatePrefs(PrefRegistrySimple* registry) {
  registry->RegisterStringPref(kSaltPref, std::string());
  registry->RegisterStringPref(kDismissedVersionPref, std::string());
  registry->RegisterInt64Pref(kInstalledBuildPref, 0);
  registry->RegisterStringPref(kInstalledBuildVersionPref, std::string());
}

}  // namespace crescent::updater
