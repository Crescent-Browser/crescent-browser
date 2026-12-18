// Copyright 2026 Crescent Authors. MIT License.
// What the welcome page's default-browser trial and Local Network check need from the system (rules and names: default_browser_trial_policy.h), and the bar that
// asks "Keep Crescent as your default browser?" once the trial is over. The system calls are macOS only; elsewhere they answer "unknown" or "not available".
#ifndef CRESCENT_DEFAULT_BROWSER_TRIAL_H_
#define CRESCENT_DEFAULT_BROWSER_TRIAL_H_

#include <cstdint>
#include <optional>
#include <string>

#include "base/functional/callback.h"
#include "crescent/default_browser_trial_policy.h"

class BrowserWindowInterface;
class PrefService;

namespace content {
class WebContents;
}

namespace crescent {

// A browser as the system knows it.
struct BrowserHandler {
  std::string bundle_id;  // empty when the system names no handler
  std::u16string name;    // what the person sees ("Arc"); empty when not installed
  bool installed = false;
};

// The seconds since the Unix epoch the trial's clock uses.
int64_t TrialNowSeconds();
// The trial's length in seconds for `days`; honors the test switch for dev and QA identities only.
int64_t TrialSecondsFor(int days);
// The bundle id Crescent runs under ("" where there is none).
std::string OwnBundleId();

// The system's calls below block (LaunchServices): run them on a thread that may block, never on the UI thread. macOS only; elsewhere they answer "none".
BrowserHandler CurrentDefaultHttpHandler();
BrowserHandler DescribeBrowser(const std::string& bundle_id);

// Asks the system to make `bundle_id` the handler of http and https. `done` runs on the calling sequence with whether both requests were accepted. (The system may
// ask the person to confirm first.)
void SetDefaultHttpHandler(const std::string& bundle_id, base::OnceCallback<void(bool)> done);
// Opens System Settings at Desktop & Dock, where the default web browser is chosen. True when it was asked to open.
bool OpenDesktopAndDockSettings();

// The Local Network check: whether the system lets Crescent find devices on the local network. The first call can make macOS ask the person. `done` runs on the
// calling sequence; it answers "unknown" when the system says nothing within kLocalNetworkProbeMilliseconds.
void ProbeLocalNetwork(base::OnceCallback<void(LocalNetworkState)> done);
// Opens System Settings at Privacy & Security > Local Network. True when it was asked to open.
bool OpenLocalNetworkSettings();

// Called once per launch from the startup infobars (chrome/browser/ui/startup/infobar_utils.cc): drops a trial record that no longer applies, and when the trial
// is over and Crescent is still the default, adds the "Keep Crescent as your default browser?" bar to `web_contents`. Nothing for incognito or Guest windows.
void MaybeShowDefaultBrowserTrialBar(BrowserWindowInterface* browser, content::WebContents* web_contents);

}  // namespace crescent

#endif  // CRESCENT_DEFAULT_BROWSER_TRIAL_H_
