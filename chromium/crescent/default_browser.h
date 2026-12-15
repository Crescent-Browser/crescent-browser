// Copyright 2026 Crescent Authors. MIT License.
// Whether Crescent is the system's default browser, and Make Default, for
// Settings › General and the welcome page. Uses Chromium's shell integration:
// macOS asks the person to confirm in its own dialog, Windows opens its Settings
// page for default apps, and Linux sets it through xdg-settings. Wording and the
// wait after Make Default are in crescent/default_browser_policy.h.
#ifndef CRESCENT_DEFAULT_BROWSER_H_
#define CRESCENT_DEFAULT_BROWSER_H_

#include <optional>

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "components/prefs/pref_change_registrar.h"
#include "crescent/default_browser_policy.h"

class Profile;

namespace crescent {

class DefaultBrowserStatus {
 public:
  // `changed` runs whenever Text() may have changed. `profile` (which must
  // outlive this) has Chromium's own default-browser prompt closed on Make
  // Default, and reset once Crescent is the default, as its Settings page
  // does.
  DefaultBrowserStatus(Profile* profile, base::RepeatingClosure changed);
  ~DefaultBrowserStatus();
  DefaultBrowserStatus(const DefaultBrowserStatus&) = delete;
  DefaultBrowserStatus& operator=(const DefaultBrowserStatus&) = delete;

  // Checks again. The first check starts on construction.
  void Check();
  // Asks the system to make Crescent the default browser. Does nothing when a
  // policy or the system doesn't allow it.
  void MakeDefault();
  // The window showing this status became active: the person may have changed
  // the default elsewhere, or answered the system's dialog.
  void WindowActivated();

  DefaultBrowserCheck check() const { return check_; }
  DefaultBrowserAsk ask() const { return ask_; }
  static DefaultBrowserAccess Access();
  DefaultBrowserText Text(DefaultBrowserSurface surface = DefaultBrowserSurface::kSettings) const;

 private:
  void Start(bool make_default);
  void Finished(int sequence, bool make_default, DefaultBrowserCheck check);
  void Poll();

  raw_ptr<Profile> profile_;
  base::RepeatingClosure changed_;
  DefaultBrowserCheck check_ = DefaultBrowserCheck::kChecking;
  DefaultBrowserAsk ask_ = DefaultBrowserAsk::kNone;
  base::TimeTicks asked_;
  std::optional<base::TimeTicks> back_;
  int sequence_ = 0;
  int applied_ = 0;
  // Checks only: on Windows, Make Default's own answer can take minutes, and
  // a second request drops the first one's answer.
  int checks_in_flight_ = 0;
  base::RepeatingTimer poll_;
  PrefChangeRegistrar policy_;
  base::WeakPtrFactory<DefaultBrowserStatus> weak_{this};
};

}  // namespace crescent

#endif  // CRESCENT_DEFAULT_BROWSER_H_
