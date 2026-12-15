// Copyright 2026 Crescent Authors. MIT License.
// Crescent's starting values for privacy preferences, applied at the end of
// RegisterProfilePrefs(). They change defaults only: a value the user set, or
// a policy, still wins, and the settings that expose them keep working.
// docs/privacy.md lists what each one costs.
#pragma once
#include "base/values.h"
#include "chrome/common/pref_names.h"
#include "components/embedder_support/pref_names.h"
#include "components/payments/core/payment_prefs.h"
#include "components/pref_registry/pref_registry_syncable.h"
#include "components/privacy_sandbox/privacy_sandbox_prefs.h"

namespace crescent {

inline void RegisterPrivacyDefaults(user_prefs::PrefRegistrySyncable* registry) {
  // <a ping>: no click-tracking request to a URL the page names.
  registry->SetDefaultPrefValue(prefs::kEnableHyperlinkAuditing, base::Value(false));
  // Network error pages don't ask Google for suggestions about the failed URL.
  registry->SetDefaultPrefValue(embedder_support::kAlternateErrorPagesEnabled, base::Value(false));
  // Related Website Sets don't widen third-party cookie access between sites
  // a list calls "related" (matters only when third-party cookies are blocked).
  registry->SetDefaultPrefValue(prefs::kPrivacySandboxRelatedWebsiteSetsEnabled, base::Value(false));
  // canMakePayment() answers false: sites can't probe for saved payment
  // methods. Payment Request itself still works.
  registry->SetDefaultPrefValue(payments::kCanMakePaymentEnabled, base::Value(false));
}

}  // namespace crescent
