// Copyright 2026 Crescent Authors. MIT License.
// Settings › General and the welcome page: what the default-browser row says
// and offers. It depends on what the system reports, whether a policy manages
// the choice, where a Make Default request stands, and the system Crescent runs
// on. Pure, so sidebar-free smokes can test every case.
#ifndef CRESCENT_DEFAULT_BROWSER_POLICY_H_
#define CRESCENT_DEFAULT_BROWSER_POLICY_H_

#include <optional>
#include <string>

#include "base/time/time.h"
#include "build/build_config.h"

namespace crescent {

// What the last check reported.
enum class DefaultBrowserCheck {
  kChecking,
  kDefault,
  kNotDefault,
  // Windows: another installation of Crescent is the default.
  kOtherInstall,
  kUnknown,
};

// Whether Crescent can ask to become the default browser.
enum class DefaultBrowserAccess {
  kAllowed,
  // A policy (DefaultBrowserSettingEnabled = false) keeps the choice as it is.
  kManagedOff,
  // This build or system can't change it, but the person can in system settings.
  kNotAllowed,
};

// Where a Make Default request stands.
enum class DefaultBrowserAsk {
  kNone,
  // The system may still be asking: macOS shows a dialog, Windows its Settings.
  kWaiting,
  // The request ended and Crescent still isn't the default.
  kUnchanged,
};

enum class DefaultBrowserSystem { kMac, kWindows, kLinux, kOther };

inline constexpr DefaultBrowserSystem kThisSystem =
#if BUILDFLAG(IS_MAC)
    DefaultBrowserSystem::kMac;
#elif BUILDFLAG(IS_WIN)
    DefaultBrowserSystem::kWindows;
#elif BUILDFLAG(IS_LINUX)
    DefaultBrowserSystem::kLinux;
#else
    DefaultBrowserSystem::kOther;
#endif

inline constexpr char16_t kMakeDefaultLabel[] = u"Make Default";

// After Make Default, checks repeat every kDefaultBrowserPoll while the system
// may still be asking (on Windows, once Make Default's first answer is in).
// The request counts as unchanged kDefaultBrowserWait after it was made, or
// kDefaultBrowserSettle after the person comes back to the window (they
// answered the system's dialog). On macOS the checks go on until
// kDefaultBrowserWait, so a late answer still shows; they stop as soon as
// Crescent is the default.
inline constexpr base::TimeDelta kDefaultBrowserPoll = base::Seconds(1);
inline constexpr base::TimeDelta kDefaultBrowserWait = base::Minutes(2);
inline constexpr base::TimeDelta kDefaultBrowserSettle = base::Seconds(3);

struct DefaultBrowserText {
  std::u16string title;
  std::u16string detail;
  // Show Make Default.
  bool offer = false;
};

// Whether Make Default's own result is final. Linux sets the default directly.
// Windows reports once the person's choice changes in Settings, or after
// Chromium stops waiting for it (two minutes); closing Settings doesn't count.
// macOS returns before the person answers its dialog.
inline bool MakeDefaultReportsFinal(DefaultBrowserSystem system) {
  return system != DefaultBrowserSystem::kMac;
}

inline bool KeepWaitingForDefault(base::TimeDelta since_asked,
                                  std::optional<base::TimeDelta> since_back) {
  if (since_asked >= kDefaultBrowserWait) return false;
  return !since_back || *since_back < kDefaultBrowserSettle;
}

// Folds a check result into the request's state. `final_result` is true for the
// result of Make Default itself on systems where it is final.
inline DefaultBrowserAsk NextDefaultBrowserAsk(DefaultBrowserAsk ask,
                                               DefaultBrowserCheck check,
                                               bool final_result,
                                               bool keep_waiting) {
  if (check == DefaultBrowserCheck::kDefault) return DefaultBrowserAsk::kNone;
  if (ask != DefaultBrowserAsk::kWaiting) return ask;
  if (check == DefaultBrowserCheck::kChecking) return ask;
  return final_result || !keep_waiting ? DefaultBrowserAsk::kUnchanged
                                       : DefaultBrowserAsk::kWaiting;
}

// Where the request is shown: Settings has a Make Default button, the welcome
// page a switch.
enum class DefaultBrowserSurface { kSettings, kWelcome };

inline std::u16string DefaultBrowserHowItAsks(
    DefaultBrowserSystem system,
    DefaultBrowserSurface surface = DefaultBrowserSurface::kSettings) {
  switch (system) {
    case DefaultBrowserSystem::kMac:
      return u"macOS asks you to confirm.";
    case DefaultBrowserSystem::kWindows:
      return u"Windows Settings opens so you can choose Crescent.";
    case DefaultBrowserSystem::kLinux:
    case DefaultBrowserSystem::kOther:
      return surface == DefaultBrowserSurface::kSettings ? u"Make Default sets it right away."
                                                         : u"Takes effect right away.";
  }
}

inline std::u16string DefaultBrowserWhereToChoose(DefaultBrowserSystem system) {
  switch (system) {
    case DefaultBrowserSystem::kMac:
      return u"Choose Crescent in System Settings › Desktop & Dock › Default web browser.";
    case DefaultBrowserSystem::kWindows:
      return u"Choose Crescent in Windows Settings › Apps › Default apps.";
    case DefaultBrowserSystem::kLinux:
      return u"Choose Crescent in your desktop’s default applications settings.";
    case DefaultBrowserSystem::kOther:
      return u"Choose Crescent in your system settings.";
  }
}

inline std::u16string DefaultBrowserWaitingText(DefaultBrowserSystem system,
                                                DefaultBrowserSurface surface) {
  switch (system) {
    case DefaultBrowserSystem::kMac:
      return surface == DefaultBrowserSurface::kSettings
                 ? u"Choose Crescent in the macOS dialog to finish. If it isn’t showing, "
                   u"press Make Default again."
                 : u"Choose Crescent in the macOS dialog to finish. If it isn’t showing, "
                   u"turn this on again.";
    case DefaultBrowserSystem::kWindows:
      return u"Choose Crescent in Windows Settings to finish.";
    case DefaultBrowserSystem::kLinux:
    case DefaultBrowserSystem::kOther:
      return u"Waiting for your system…";
  }
}

inline DefaultBrowserText DescribeDefaultBrowser(
    DefaultBrowserCheck check,
    DefaultBrowserAccess access,
    DefaultBrowserAsk ask,
    DefaultBrowserSystem system,
    DefaultBrowserSurface surface = DefaultBrowserSurface::kSettings) {
  if (check == DefaultBrowserCheck::kChecking)
    return {u"Default browser", u"Checking…", false};
  if (check == DefaultBrowserCheck::kDefault)
    return {u"Crescent is your default browser",
            u"Links you open in other apps open in Crescent.", false};
  std::u16string title =
      check == DefaultBrowserCheck::kOtherInstall
          ? u"Another Crescent installation is your default browser"
      : check == DefaultBrowserCheck::kUnknown
          ? u"Crescent couldn’t check your default browser"
          : u"Crescent isn’t your default browser";
  switch (access) {
    case DefaultBrowserAccess::kManagedOff:
      return {std::move(title), u"Your organization manages the default browser.", false};
    case DefaultBrowserAccess::kNotAllowed:
      return {std::move(title), DefaultBrowserWhereToChoose(system), false};
    case DefaultBrowserAccess::kAllowed:
      break;
  }
  switch (ask) {
    case DefaultBrowserAsk::kWaiting:
      return {std::move(title), DefaultBrowserWaitingText(system, surface), true};
    case DefaultBrowserAsk::kUnchanged:
      return {std::move(title), u"Your default browser didn’t change.", true};
    case DefaultBrowserAsk::kNone:
      return {std::move(title), DefaultBrowserHowItAsks(system, surface), true};
  }
}

// The welcome page's line under its switch, whose label already says "Make
// Crescent your default browser". `text` is described for kWelcome.
inline std::u16string DefaultBrowserWelcomeDetail(DefaultBrowserCheck check,
                                                  const DefaultBrowserText& text) {
  switch (check) {
    case DefaultBrowserCheck::kDefault:
      return text.title + u".";
    case DefaultBrowserCheck::kOtherInstall:
    case DefaultBrowserCheck::kUnknown:
      return text.title + u". " + text.detail;
    case DefaultBrowserCheck::kChecking:
    case DefaultBrowserCheck::kNotDefault:
      return text.detail;
  }
}

// The welcome page's switch reads these.
inline const char* DefaultBrowserCheckName(DefaultBrowserCheck check) {
  switch (check) {
    case DefaultBrowserCheck::kChecking: return "checking";
    case DefaultBrowserCheck::kDefault: return "default";
    case DefaultBrowserCheck::kNotDefault:
    case DefaultBrowserCheck::kOtherInstall: return "not-default";
    case DefaultBrowserCheck::kUnknown: return "unknown";
  }
}

}  // namespace crescent

#endif  // CRESCENT_DEFAULT_BROWSER_POLICY_H_
