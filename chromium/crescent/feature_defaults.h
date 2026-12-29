// Copyright 2026 Crescent Authors. MIT License.
// Crescent's product defaults for Chromium features, in one place, called
// from ChromeBrowserFieldTrials::RegisterFeatureOverrides(). These replace a
// feature's built-in default only: an explicit --enable-features /
// --disable-features (or an earlier explicit override) keeps precedence.
// Features Crescent must never run (built-in AI) are not listed here; they
// stay hard-disabled where they are gated, so a command-line switch cannot
// turn them on.
#pragma once
#include "chrome/browser/browser_features.h"
#include "chrome/browser/ui/ui_features.h"
#include "chrome/common/chrome_features.h"
#include "components/autofill/core/common/autofill_debug_features.h"
#include "components/feature_engagement/public/feature_constants.h"
#include "components/network_time/network_time_tracker.h"
#include "components/optimization_guide/core/delivery/prediction_model_component_configs.h"
#include "components/variations/feature_overrides.h"

namespace crescent {

inline void RegisterFeatureDefaults(variations::FeatureOverrides& overrides) {
  // Certificate Transparency: Chromium enforces it only in Google Chrome
  // builds. Crescent enforces it too and keeps the CT log list (PKI metadata
  // component) and CRLSet updating; enforcement relaxes if the log list is
  // more than 70 days old, so releases must keep that component current.
  overrides.EnableFeature(features::kCertificateTransparencyAskBeforeEnabling);

  // SCT auditing "hashdance": with Standard Safe Browsing, Chromium asks
  // Google whether certificates it saw were logged. Off even when a Safe
  // Browsing key is supplied, so it never runs without a separate decision.
  overrides.DisableFeature(features::kSCTAuditingHashdance);

  // Network time: no periodic request to Google's time server. Clock-error
  // pages fall back to the system clock and the build date, so a badly wrong
  // clock is detected less precisely.
  overrides.DisableFeature(network_time::kNetworkTimeServiceQuerying);

  // Autofill crowdsourcing: no form signatures sent to Google's autofill
  // server, and no field-type predictions back. Autofill keeps its local
  // heuristics, so most address and card forms still fill; unusual forms may
  // be recognised less well.
  overrides.DisableFeature(autofill::features::debug::kAutofillServerCommunication);

  // Google's prediction models as components: none is fetched. 160.0.8195 made the model that judges notification requests one
  // (docs/privacy.md, "Components").
  overrides.DisableFeature(optimization_guide::kPredictionModelComponentDelivery);

  // Page pictures: Chromium keeps a small picture of each tab's page in memory (never on disk, never sent anywhere) for
  // its hover cards, and only where this feature is on; it is off by default on macOS. The ⌃Tab switcher shows the same
  // pictures (crescent/tab_switcher.h), and tab hover cards show them too.
  overrides.EnableFeature(features::kTabHoverCardImages);

  // Chromium's tutorial tips (split view after switching between two tabs a few times, vertical tabs with many tabs open,
  // saving a video frame): they teach Chrome's own window, whose buttons Crescent's does not have. These are the tips that
  // offer a tutorial and are on by default in Chromium.
  overrides.DisableFeature(feature_engagement::kIPHSideBySideTabSwitchFeature);
  overrides.DisableFeature(feature_engagement::kIPHVerticalTabstripTutorialFeature);
  overrides.DisableFeature(feature_engagement::kIPHGMCSaveVideoFrameFeature);
}

}  // namespace crescent
