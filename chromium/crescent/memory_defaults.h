// Copyright 2026 Crescent Authors. MIT License.
// Crescent's starting values for Chromium's memory settings, applied where
// Local State prefs are registered (patch 0008). They change defaults only: a
// value the person set (Settings > Performance) or a policy still wins.
// docs/plans/memory.md, stage 2c.
#pragma once
#include "base/values.h"
#include "components/performance_manager/public/user_tuning/prefs.h"
#include "components/prefs/pref_registry_simple.h"

namespace crescent {

inline void RegisterMemoryDefaults(PrefRegistrySimple* registry) {
  namespace tuning = performance_manager::user_tuning::prefs;
  // A Today tab nobody has looked at for six hours gives its page back. The
  // tab stays in the sidebar and loads again when it is opened. Pins,
  // Favorites and pages in use are left alone (DiscardEligibilityPolicy), and
  // auto-archive is separate: it still decides when the tab itself goes.
  registry->SetDefaultPrefValue(tuning::kMemorySaverModeState,
                                base::Value(static_cast<int>(tuning::MemorySaverModeState::kEnabled)));
  registry->SetDefaultPrefValue(tuning::kMemorySaverModeAggressiveness,
                                base::Value(static_cast<int>(tuning::MemorySaverModeAggressiveness::kConservative)));
  // No dotted ring around an unloaded tab's icon: dimming is the person's own
  // choice (crescent.appearance.dim_unloaded).
  registry->SetDefaultPrefValue(tuning::kDiscardRingTreatmentEnabled, base::Value(false));
}

}  // namespace crescent
