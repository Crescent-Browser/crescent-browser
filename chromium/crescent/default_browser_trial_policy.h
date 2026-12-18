// Copyright 2026 Crescent Authors. MIT License.
// The 7-day default-browser trial (welcome page "Try it for 7 days"): the record kept before Crescent asks the system to become the default, how many days are
// left, when the "Keep Crescent as your default browser?" bar appears, and the test switch that shortens the days to seconds. Pure (standard library only), so
// the smoke can test every case without a browser.
#ifndef CRESCENT_DEFAULT_BROWSER_TRIAL_POLICY_H_
#define CRESCENT_DEFAULT_BROWSER_TRIAL_POLICY_H_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace crescent {

// Local State (one record per computer, since the default browser is one setting per computer): a dictionary with the keys below.
inline constexpr char kDefaultBrowserTrialPref[] = "crescent.default_browser_trial";
inline constexpr char kTrialPreviousKey[] = "previous";  // bundle id of the previous default http handler; may be empty
inline constexpr char kTrialStartedKey[] = "started";    // seconds since the Unix epoch
inline constexpr char kTrialEndsKey[] = "ends";          // seconds since the Unix epoch

// Test switch: the trial lasts this many seconds. Honored only by dev and QA identities, never by the release app.
inline constexpr char kTrialSecondsSwitch[] = "crescent-default-browser-trial-seconds";

inline constexpr int kDefaultTrialDays = 7;
inline constexpr int kMaxTrialDays = 30;
inline constexpr int64_t kSecondsPerDay = 24 * 60 * 60;
// The test switch accepts at most a day, so a stray value can never turn into a long trial.
inline constexpr int64_t kMaxTestTrialSeconds = kSecondsPerDay;

// The mode the page sends with setDefaultBrowser; no argument is "always".
enum class DefaultBrowserMode { kAlways, kTrial };

inline std::optional<DefaultBrowserMode> ParseDefaultBrowserMode(std::string_view mode) {
  if (mode == "always") return DefaultBrowserMode::kAlways;
  if (mode == "trial") return DefaultBrowserMode::kTrial;
  return std::nullopt;
}

// The page asks for `requested` days; anything that is not a whole number of days from 1 to kMaxTrialDays gets the standard 7.
inline int TrialDays(int requested) {
  return (requested >= 1 && requested <= kMaxTrialDays) ? requested : kDefaultTrialDays;
}

// Only the release app (bundle id exactly com.crescentbrowser.macos) is a release identity. An empty id (no bundle: other systems, test binaries) is not
// trusted either way: it counts as release, so the test switch stays off unless a dev or QA identity is positively known.
inline bool IsReleaseIdentity(std::string_view bundle_id) {
  if (bundle_id.empty()) return true;
  return bundle_id == "com.crescentbrowser.macos";
}

// The length of the trial in seconds: the days asked for, or the test switch's seconds when `test_seconds` is set (1 to kMaxTestTrialSeconds) and the identity
// is not a release one.
inline int64_t TrialLengthSeconds(int requested_days, std::optional<int64_t> test_seconds, bool release_identity) {
  if (!release_identity && test_seconds && *test_seconds >= 1 && *test_seconds <= kMaxTestTrialSeconds) return *test_seconds;
  return static_cast<int64_t>(TrialDays(requested_days)) * kSecondsPerDay;
}

// Parses the switch's value: digits only, no sign.
inline std::optional<int64_t> ParseTestTrialSeconds(std::string_view value) {
  if (value.empty() || value.size() > 9) return std::nullopt;
  int64_t seconds = 0;
  for (char c : value) {
    if (c < '0' || c > '9') return std::nullopt;
    seconds = seconds * 10 + (c - '0');
  }
  return seconds;
}

struct DefaultBrowserTrial {
  std::string previous;  // bundle id of the previous default http handler; empty when there was none or it is not known
  int64_t started = 0;
  int64_t ends = 0;
};

enum class TrialPhase { kNone, kRunning, kEnded };

inline TrialPhase TrialPhaseAt(const std::optional<DefaultBrowserTrial>& trial, int64_t now) {
  if (!trial) return TrialPhase::kNone;
  return now < trial->ends ? TrialPhase::kRunning : TrialPhase::kEnded;
}

// Whole days left, rounded up, so the last day reads "1 day left" until the very end; 0 once the trial has ended or when there is none.
inline int TrialDaysLeft(const std::optional<DefaultBrowserTrial>& trial, int64_t now) {
  if (!trial || now >= trial->ends) return 0;
  const int64_t left = trial->ends - now;
  return static_cast<int>((left + kSecondsPerDay - 1) / kSecondsPerDay);
}

// A record whose times cannot be right (a clock set back a long way after the write, or a hand-edited file) is dropped instead of showing a trial that lasts
// for years.
inline bool TrialRecordUsable(const DefaultBrowserTrial& trial, int64_t now) {
  if (trial.ends <= trial.started) return false;
  if (trial.ends - trial.started > kMaxTrialDays * kSecondsPerDay) return false;
  // Started in the future by more than a day: the clock moved back.
  if (trial.started > now + kSecondsPerDay) return false;
  return true;
}

// The state the page reads: "default" (Crescent is the default and there is no trial), "trial" (a trial is running and Crescent is the default), or "not-default"
// (the existing welcome page's name for everything else). `check` is the system's answer: "default", "checking", "unknown" or "not-default".
inline std::string_view DefaultBrowserStateName(std::string_view check, TrialPhase phase) {
  if (check == "default") {
    // An ended trial still shows as default until the bar's Keep or Switch back; the bar is what asks, not the welcome page.
    return phase == TrialPhase::kRunning ? "trial" : "default";
  }
  return check;
}

// The bar: Crescent is still the default after the trial ended, the bar has not been shown during this launch, and the record has not been resolved.
inline bool ShowsTrialEndedBar(const std::optional<DefaultBrowserTrial>& trial, int64_t now, bool crescent_is_default, bool shown_this_launch) {
  return TrialPhaseAt(trial, now) == TrialPhase::kEnded && crescent_is_default && !shown_this_launch;
}

// Whether the record can be dropped without asking: at launch, Crescent is no longer the default (the person changed it themselves), whether or not the
// trial had ended. Only called with an answer from the system, never while it is still being asked.
inline bool TrialIsMoot(const std::optional<DefaultBrowserTrial>& trial, bool crescent_is_default) {
  return trial.has_value() && !crescent_is_default;
}

// What the bar's second button offers, from what is known about the previous default browser.
enum class TrialSwitchBack {
  kSwitchBack,    // "Switch back to <name>"
  kOpenSettings,  // the previous browser is gone or was never known: only "Open Desktop & Dock settings"
};

inline TrialSwitchBack TrialSwitchBackFor(bool previous_known, bool previous_installed) {
  return (previous_known && previous_installed) ? TrialSwitchBack::kSwitchBack : TrialSwitchBack::kOpenSettings;
}

inline constexpr char16_t kTrialBarMessage[] = u"Keep Crescent as your default browser?";
inline constexpr char16_t kTrialBarKeep[] = u"Keep";
inline constexpr char16_t kTrialBarOpenSettings[] = u"Open Desktop & Dock settings";

inline std::u16string TrialBarSwitchBackLabel(std::u16string_view previous_name) {
  std::u16string label = u"Switch back to ";
  label.append(previous_name);
  return label;
}

// The Local Network probe: what the page's status is called.
enum class LocalNetworkState { kAllowed, kDenied, kUnknown };

inline std::string_view LocalNetworkStateName(LocalNetworkState state) {
  switch (state) {
    case LocalNetworkState::kAllowed: return "allowed";
    case LocalNetworkState::kDenied: return "denied";
    case LocalNetworkState::kUnknown: return "unknown";
  }
  return "unknown";
}

// Bonjour's kDNSServiceErr_PolicyDenied, which Local Network privacy returns when the person has not allowed the app (also -65555 NoAuth in some releases).
inline constexpr int kDnsServicePolicyDenied = -65570;
inline constexpr int kDnsServiceNoAuth = -65555;

inline bool IsLocalNetworkDeniedCode(int dns_service_error) {
  return dns_service_error == kDnsServicePolicyDenied || dns_service_error == kDnsServiceNoAuth;
}

// How long the probe may wait for an answer before the page is told "unknown".
inline constexpr int kLocalNetworkProbeMilliseconds = 3000;

// A browser can reach "ready" and then move to "waiting" with the policy-denied error, so ready alone is only tentative: it counts as allowed after this long
// without a denial, or at once when a browse result arrives (results only come when the system lets the app browse).
inline constexpr int kLocalNetworkReadyGraceMilliseconds = 1000;

// What the browser reports to the probe.
enum class LocalNetworkEvent {
  kReady,         // the browser reached "ready"
  kNotReady,      // it left "ready" (back to waiting or starting) without a denial
  kDenied,        // an error with a denied code (IsLocalNetworkDeniedCode)
  kBrowseResult,  // a browse result arrived
  kFailed,        // the browser failed for another reason
  kGraceElapsed,  // kLocalNetworkReadyGraceMilliseconds after the browser became ready
  kTimeout,       // kLocalNetworkProbeMilliseconds without an answer
};

// The probe's decision, one event at a time. Step returns the answer once there is one; after that every event returns nothing. A denial always wins until
// the answer is given.
class LocalNetworkProbeDecision {
 public:
  std::optional<LocalNetworkState> Step(LocalNetworkEvent event) {
    if (answered_) return std::nullopt;
    switch (event) {
      case LocalNetworkEvent::kReady: ready_ = true; return std::nullopt;
      case LocalNetworkEvent::kNotReady: ready_ = false; return std::nullopt;
      case LocalNetworkEvent::kDenied: return Answer(LocalNetworkState::kDenied);
      case LocalNetworkEvent::kBrowseResult: return Answer(LocalNetworkState::kAllowed);
      case LocalNetworkEvent::kFailed: return Answer(LocalNetworkState::kUnknown);
      case LocalNetworkEvent::kGraceElapsed:
        if (!ready_) return std::nullopt;
        return Answer(LocalNetworkState::kAllowed);
      case LocalNetworkEvent::kTimeout: return Answer(ready_ ? LocalNetworkState::kAllowed : LocalNetworkState::kUnknown);
    }
    return std::nullopt;
  }

 private:
  LocalNetworkState Answer(LocalNetworkState state) {
    answered_ = true;
    return state;
  }
  bool ready_ = false;
  bool answered_ = false;
};

}  // namespace crescent

#endif  // CRESCENT_DEFAULT_BROWSER_TRIAL_POLICY_H_
