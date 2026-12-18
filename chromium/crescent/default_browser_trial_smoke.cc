// Copyright 2026 Crescent Authors. MIT License.
// Smoke for the default-browser trial's pure rules (default_browser_trial_policy.h): days, the test switch, the bar, the state names, the Local Network codes.
// Standard library only.
#include <cstdio>
#include <cstdlib>
#include <optional>

#include "default_browser_trial_policy.h"

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
  if (!ok) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++failures;
  }
}
}  // namespace

int main() {
  using namespace crescent;
  constexpr int64_t kStart = 1'800'000'000;
  const DefaultBrowserTrial week{"company.thebrowser.Browser", kStart, kStart + 7 * kSecondsPerDay};

  // Modes: no argument is "always"; unknown words are refused (the caller treats them as always).
  Check(ParseDefaultBrowserMode("always") == DefaultBrowserMode::kAlways, "mode always");
  Check(ParseDefaultBrowserMode("trial") == DefaultBrowserMode::kTrial, "mode trial");
  Check(!ParseDefaultBrowserMode("forever"), "unknown mode refused");
  Check(!ParseDefaultBrowserMode(""), "empty mode refused");

  // Days: 1..30 honored, anything else is 7.
  Check(TrialDays(7) == 7 && TrialDays(1) == 1 && TrialDays(30) == 30, "days in range");
  Check(TrialDays(0) == 7 && TrialDays(-3) == 7 && TrialDays(31) == 7 && TrialDays(36500) == 7, "days out of range");

  // Test switch: honored only off the release identity, only 1..86400 seconds.
  Check(IsReleaseIdentity("com.crescentbrowser.macos"), "release identity");
  Check(IsReleaseIdentity(""), "no bundle id counts as release");
  Check(!IsReleaseIdentity("com.crescentbrowser.macos.dev"), "dev identity");
  Check(!IsReleaseIdentity("com.crescentbrowser.macos.qa.run1"), "qa identity");
  Check(TrialLengthSeconds(7, 5, false) == 5, "dev identity honors the switch");
  Check(TrialLengthSeconds(7, 5, true) == 7 * kSecondsPerDay, "release identity ignores the switch");
  Check(TrialLengthSeconds(7, std::nullopt, false) == 7 * kSecondsPerDay, "no switch: days");
  Check(TrialLengthSeconds(3, std::nullopt, true) == 3 * kSecondsPerDay, "days are used when asked for");
  Check(TrialLengthSeconds(7, 0, false) == 7 * kSecondsPerDay, "zero seconds ignored");
  Check(TrialLengthSeconds(7, kMaxTestTrialSeconds + 1, false) == 7 * kSecondsPerDay, "too many test seconds ignored");
  Check(ParseTestTrialSeconds("30") == 30, "parse 30");
  Check(!ParseTestTrialSeconds("") && !ParseTestTrialSeconds("-5") && !ParseTestTrialSeconds("3s") && !ParseTestTrialSeconds("1234567890"), "parse refuses junk");

  // Phase and days left: rounded up, 0 at the end.
  Check(TrialPhaseAt(std::nullopt, kStart) == TrialPhase::kNone, "no record, no phase");
  Check(TrialPhaseAt(week, kStart) == TrialPhase::kRunning, "running at the start");
  Check(TrialDaysLeft(week, kStart) == 7, "7 days left at the start");
  Check(TrialDaysLeft(week, kStart + 1) == 7, "7 days left a second in");
  Check(TrialDaysLeft(week, kStart + kSecondsPerDay) == 6, "6 days left after a day");
  Check(TrialDaysLeft(week, week.ends - 1) == 1, "1 day left at the last second");
  Check(TrialPhaseAt(week, week.ends) == TrialPhase::kEnded, "ended at the end");
  Check(TrialDaysLeft(week, week.ends) == 0 && TrialDaysLeft(std::nullopt, kStart) == 0, "0 days left when over or absent");

  // Records that cannot be right are dropped.
  Check(TrialRecordUsable(week, kStart), "week usable");
  Check(!TrialRecordUsable({"", kStart, kStart}, kStart), "empty span unusable");
  Check(!TrialRecordUsable({"", kStart, kStart + 40 * kSecondsPerDay}, kStart), "too long unusable");
  Check(!TrialRecordUsable({"", kStart + 3 * kSecondsPerDay, kStart + 4 * kSecondsPerDay}, kStart), "started in the future unusable");
  Check(TrialRecordUsable({"", kStart, kStart + 5}, kStart + 2), "a short test record is usable");

  // State names the page reads.
  Check(DefaultBrowserStateName("default", TrialPhase::kNone) == "default", "default without a trial");
  Check(DefaultBrowserStateName("default", TrialPhase::kRunning) == "trial", "default during a trial");
  Check(DefaultBrowserStateName("default", TrialPhase::kEnded) == "default", "default after the trial ended");
  Check(DefaultBrowserStateName("not-default", TrialPhase::kRunning) == "not-default", "not default stays not-default");
  Check(DefaultBrowserStateName("checking", TrialPhase::kNone) == "checking", "checking passes through");

  // The bar: ended, still default, not yet shown this launch.
  Check(ShowsTrialEndedBar(week, week.ends, true, false), "bar after the trial");
  Check(!ShowsTrialEndedBar(week, week.ends - 1, true, false), "no bar during the trial");
  Check(!ShowsTrialEndedBar(week, week.ends, false, false), "no bar when not default");
  Check(!ShowsTrialEndedBar(week, week.ends, true, true), "no second bar in a launch");
  Check(!ShowsTrialEndedBar(std::nullopt, week.ends, true, false), "no bar without a record");
  Check(TrialIsMoot(week, false), "a record while not default is moot");
  Check(!TrialIsMoot(week, true) && !TrialIsMoot(std::nullopt, false), "not moot otherwise");
  Check(TrialSwitchBackFor(true, true) == TrialSwitchBack::kSwitchBack, "switch back offered");
  Check(TrialSwitchBackFor(true, false) == TrialSwitchBack::kOpenSettings, "previous browser gone: settings only");
  Check(TrialSwitchBackFor(false, true) == TrialSwitchBack::kOpenSettings, "previous browser unknown: settings only");
  Check(TrialBarSwitchBackLabel(u"Arc") == u"Switch back to Arc", "switch back label");

  // Local Network.
  Check(IsLocalNetworkDeniedCode(-65570) && IsLocalNetworkDeniedCode(-65555), "denied codes");
  Check(!IsLocalNetworkDeniedCode(0) && !IsLocalNetworkDeniedCode(-65537), "other codes are not denial");
  Check(LocalNetworkStateName(LocalNetworkState::kAllowed) == "allowed" && LocalNetworkStateName(LocalNetworkState::kDenied) == "denied" &&
            LocalNetworkStateName(LocalNetworkState::kUnknown) == "unknown",
        "local network names");

  // The probe's decision: ready is tentative, a denial in the grace period wins, a browse result settles it.
  {
    LocalNetworkProbeDecision d;
    Check(!d.Step(LocalNetworkEvent::kReady), "ready alone gives no answer");
    Check(d.Step(LocalNetworkEvent::kGraceElapsed) == LocalNetworkState::kAllowed, "ready and a quiet grace period: allowed");
    Check(!d.Step(LocalNetworkEvent::kDenied) && !d.Step(LocalNetworkEvent::kTimeout), "nothing after the answer");
  }
  {
    LocalNetworkProbeDecision d;
    d.Step(LocalNetworkEvent::kReady);
    Check(d.Step(LocalNetworkEvent::kDenied) == LocalNetworkState::kDenied, "denial after ready wins");
    Check(!d.Step(LocalNetworkEvent::kGraceElapsed), "the late grace timer says nothing");
  }
  {
    LocalNetworkProbeDecision d;
    d.Step(LocalNetworkEvent::kReady);
    Check(d.Step(LocalNetworkEvent::kBrowseResult) == LocalNetworkState::kAllowed, "a browse result is allowed at once");
  }
  {
    LocalNetworkProbeDecision d;
    d.Step(LocalNetworkEvent::kReady);
    d.Step(LocalNetworkEvent::kNotReady);
    Check(!d.Step(LocalNetworkEvent::kGraceElapsed), "left ready: the grace timer gives no answer");
    Check(d.Step(LocalNetworkEvent::kTimeout) == LocalNetworkState::kUnknown, "never ready: timeout is unknown");
  }
  {
    LocalNetworkProbeDecision d;
    Check(!d.Step(LocalNetworkEvent::kGraceElapsed), "grace without ready gives no answer");
    Check(d.Step(LocalNetworkEvent::kFailed) == LocalNetworkState::kUnknown, "failure is unknown");
  }
  {
    LocalNetworkProbeDecision d;
    d.Step(LocalNetworkEvent::kReady);
    Check(d.Step(LocalNetworkEvent::kTimeout) == LocalNetworkState::kAllowed, "ready at the timeout: allowed");
  }
  {
    LocalNetworkProbeDecision d;
    Check(d.Step(LocalNetworkEvent::kDenied) == LocalNetworkState::kDenied, "denial before ready");
  }

  if (failures) return EXIT_FAILURE;
  std::puts("default browser trial smoke passed");
  return EXIT_SUCCESS;
}
