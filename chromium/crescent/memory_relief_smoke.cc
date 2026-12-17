// Copyright 2026 Crescent Authors. MIT License.
// What is given back at which memory pressure, checked without a browser.
#include <iostream>

#include "base/check.h"
#include "crescent/memory_relief_policy.h"

namespace {
using crescent::PressureLevel;
using crescent::ReliefKind;

void Levels() {
  // base::MemoryLimit: 100 % none, 50 % moderate, 0 % critical; between them is the lighter level.
  CHECK(crescent::PressureForLimitPercent(100) == PressureLevel::kNone);
  CHECK(crescent::PressureForLimitPercent(75) == PressureLevel::kNone);
  CHECK(crescent::PressureForLimitPercent(51) == PressureLevel::kNone);
  CHECK(crescent::PressureForLimitPercent(50) == PressureLevel::kModerate);
  CHECK(crescent::PressureForLimitPercent(25) == PressureLevel::kModerate);
  CHECK(crescent::PressureForLimitPercent(1) == PressureLevel::kModerate);
  CHECK(crescent::PressureForLimitPercent(0) == PressureLevel::kCritical);
  CHECK(crescent::PressureForLimitPercent(-5) == PressureLevel::kCritical);
}

void Plans() {
  const crescent::ReliefPlan none = crescent::PlanRelief(PressureLevel::kNone);
  const crescent::ReliefPlan moderate = crescent::PlanRelief(PressureLevel::kModerate);
  const crescent::ReliefPlan critical = crescent::PlanRelief(PressureLevel::kCritical);
  for (const ReliefKind kind : {ReliefKind::kSitePreviews, ReliefKind::kSpacePictures, ReliefKind::kBackdropCaches}) {
    // Nothing is given back when there is no pressure, everything when it is critical, and all but the Space pictures (a
    // swipe needs them) when it is moderate.
    CHECK(!crescent::Releases(none, kind));
    CHECK(crescent::Releases(moderate, kind) == (kind != ReliefKind::kSpacePictures));
    CHECK(crescent::Releases(critical, kind));
  }
  // Only critical pressure reaches the place stage 2 hooks into.
  CHECK(!none.critical_hook);
  CHECK(!moderate.critical_hook);
  CHECK(critical.critical_hook);
}

void Retries() {
  using crescent::ShouldRetryBusy;
  // Asked again only while the pressure lasts and an owner was busy, and only a few times.
  CHECK(ShouldRetryBusy(PressureLevel::kModerate, true, 0));
  CHECK(ShouldRetryBusy(PressureLevel::kCritical, true, crescent::kMaxBusyRetries - 1));
  CHECK(!ShouldRetryBusy(PressureLevel::kModerate, true, crescent::kMaxBusyRetries));
  CHECK(!ShouldRetryBusy(PressureLevel::kModerate, false, 0));
  CHECK(!ShouldRetryBusy(PressureLevel::kNone, true, 0));
  CHECK(crescent::kBusyRetryDelayMs > 0);
}

void SpaceClips() {
  using crescent::SpaceClipMayBeDestroyed;
  // Only an idle clip that is not on screen goes; a visible one, or one of a window mid-gesture, is left for a later signal.
  CHECK(SpaceClipMayBeDestroyed(false, false));
  CHECK(!SpaceClipMayBeDestroyed(true, false));
  CHECK(!SpaceClipMayBeDestroyed(false, true));
  CHECK(!SpaceClipMayBeDestroyed(true, true));
}
}  // namespace

int main() {
  Levels();
  Plans();
  Retries();
  SpaceClips();
  std::cout << "MEMORY_RELIEF_POLICY_PASS\n";
  return 0;
}
