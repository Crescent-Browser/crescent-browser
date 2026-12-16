// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/default_browser_trial.h"

#include <memory>
#include <string>
#include <utility>

#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/ptr_util.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/string_util.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/infobars/confirm_infobar_creator.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "components/infobars/content/content_infobar_manager.h"
#include "components/infobars/core/confirm_infobar_delegate.h"
#include "components/infobars/core/infobar.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/web_contents.h"
#include "crescent/default_browser_trial_prefs.h"

#if BUILDFLAG(IS_APPLE)
#include "base/apple/foundation_util.h"
#endif

namespace crescent {

int64_t TrialNowSeconds() {
  return static_cast<int64_t>(base::Time::Now().InSecondsFSinceUnixEpoch());
}

std::string OwnBundleId() {
#if BUILDFLAG(IS_APPLE)
  return std::string(base::apple::BaseBundleID());
#else
  return std::string();
#endif
}

int64_t TrialSecondsFor(int days) {
  std::optional<int64_t> test_seconds;
  if (auto* command_line = base::CommandLine::ForCurrentProcess(); command_line && command_line->HasSwitch(kTrialSecondsSwitch)) {
    test_seconds = ParseTestTrialSeconds(command_line->GetSwitchValueASCII(kTrialSecondsSwitch));
  }
  return TrialLengthSeconds(days, test_seconds, IsReleaseIdentity(OwnBundleId()));
}

#if !BUILDFLAG(IS_MAC)
BrowserHandler CurrentDefaultHttpHandler() { return {}; }
BrowserHandler DescribeBrowser(const std::string&) { return {}; }
void SetDefaultHttpHandler(const std::string&, base::OnceCallback<void(bool)> done) {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(std::move(done), false));
}
bool OpenDesktopAndDockSettings() { return false; }
void ProbeLocalNetwork(base::OnceCallback<void(LocalNetworkState)> done) {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(std::move(done), LocalNetworkState::kUnknown));
}
bool OpenLocalNetworkSettings() { return false; }
#endif

}  // namespace crescent

#if BUILDFLAG(IS_MAC)
namespace {

struct TrialLookup {
  crescent::BrowserHandler current;
  crescent::BrowserHandler previous;
};

// On a thread that may block (LaunchServices).
TrialLookup LookUpTrialBrowsers(std::string previous_bundle_id) {
  TrialLookup lookup;
  lookup.current = crescent::CurrentDefaultHttpHandler();
  if (!previous_bundle_id.empty()) lookup.previous = crescent::DescribeBrowser(previous_bundle_id);
  return lookup;
}

bool SameBundle(const std::string& a, const std::string& b) {
  return !a.empty() && base::EqualsCaseInsensitiveASCII(a, b);
}

// On a thread that may block: SetDefaultHttpHandler looks the application up through LaunchServices. If macOS refuses, System Settings opens on the UI thread.
void SwitchBackOffMainThread(std::string previous_bundle_id, scoped_refptr<base::SequencedTaskRunner> ui_runner) {
  crescent::SetDefaultHttpHandler(previous_bundle_id, base::BindOnce(
                                                          [](scoped_refptr<base::SequencedTaskRunner> ui_runner, bool accepted) {
                                                            if (!accepted) ui_runner->PostTask(FROM_HERE, base::BindOnce(base::IgnoreResult(&crescent::OpenDesktopAndDockSettings)));
                                                          },
                                                          std::move(ui_runner)));
}

}  // namespace

// The bar. It is in the global namespace because the desktop infobar gate (confirm_infobar_creation_allowlist.h) names its friends that way
// (chromium/patches/0012-onboarding-native.patch adds this one).
class CrescentDefaultBrowserTrialInfoBarDelegate : public ConfirmInfoBarDelegate {
 public:
  static void Create(infobars::ContentInfoBarManager* manager, crescent::BrowserHandler previous) {
    manager->AddInfoBar(CreateConfirmInfoBar(ConfirmInfoBarCreationAllowlist::GetPassKeyForMigration(),
                                             base::WrapUnique<ConfirmInfoBarDelegate>(
                                                 new CrescentDefaultBrowserTrialInfoBarDelegate(std::move(previous)))));
  }

  // infobars::InfoBarDelegate:
  // A real identifier: the infobar container DCHECKs against INVALID. The value is added by chromium/patches/0012-onboarding-native.patch.
  InfoBarIdentifier GetIdentifier() const override { return CRESCENT_DEFAULT_BROWSER_TRIAL_INFOBAR_DELEGATE; }
  // The question stays until the person answers or closes it; closing leaves the trial for the next launch to ask again.
  bool ShouldExpire(const NavigationDetails&) const override { return false; }

  // ConfirmInfoBarDelegate:
  std::u16string GetMessageText() const override { return crescent::kTrialBarMessage; }
  int GetButtons() const override { return BUTTON_OK | BUTTON_CANCEL; }
  std::u16string GetButtonLabel(InfoBarButton button) const override {
    if (button == BUTTON_OK) return crescent::kTrialBarKeep;
    return switch_back_ == crescent::TrialSwitchBack::kSwitchBack ? crescent::TrialBarSwitchBackLabel(previous_.name)
                                                                  : std::u16string(crescent::kTrialBarOpenSettings);
  }
  // Keep: the trial is over and Crescent stays the default.
  bool Accept() override {
    crescent::ClearDefaultBrowserTrial(g_browser_process->local_state());
    return true;
  }
  // Switch back (or, with no previous browser to go back to, Open Desktop & Dock settings). Either way the trial is over; if macOS refuses the switch back,
  // System Settings opens where the person can choose.
  bool Cancel() override {
    crescent::ClearDefaultBrowserTrial(g_browser_process->local_state());
    if (switch_back_ == crescent::TrialSwitchBack::kSwitchBack) {
      // Off the UI thread: the lookup of the previous browser blocks in LaunchServices.
      base::ThreadPool::PostTask(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
                                 base::BindOnce(&SwitchBackOffMainThread, previous_.bundle_id, base::SequencedTaskRunner::GetCurrentDefault()));
    } else {
      crescent::OpenDesktopAndDockSettings();
    }
    return true;
  }

 private:
  explicit CrescentDefaultBrowserTrialInfoBarDelegate(crescent::BrowserHandler previous)
      : previous_(std::move(previous)),
        switch_back_(crescent::TrialSwitchBackFor(!previous_.bundle_id.empty(), previous_.installed)) {}

  const crescent::BrowserHandler previous_;
  const crescent::TrialSwitchBack switch_back_;
};

namespace crescent {
namespace {

void AskAfterLookup(base::WeakPtr<content::WebContents> contents, DefaultBrowserTrial trial, TrialLookup lookup) {
  PrefService* local_state = g_browser_process ? g_browser_process->local_state() : nullptr;
  // The system gave no answer: leave the record for the next launch.
  if (!local_state || lookup.current.bundle_id.empty()) return;
  const bool is_default = SameBundle(lookup.current.bundle_id, OwnBundleId());
  if (TrialIsMoot(trial, is_default)) {
    ClearDefaultBrowserTrial(local_state);
    return;
  }
  if (!ShowsTrialEndedBar(trial, TrialNowSeconds(), is_default, /*shown_this_launch=*/false) || !contents) return;
  auto* manager = infobars::ContentInfoBarManager::FromWebContents(contents.get());
  if (!manager) return;
  // A previous browser that is Crescent itself is nothing to go back to.
  if (SameBundle(lookup.previous.bundle_id, OwnBundleId())) lookup.previous = {};
  CrescentDefaultBrowserTrialInfoBarDelegate::Create(manager, std::move(lookup.previous));
}

}  // namespace

void MaybeShowDefaultBrowserTrialBar(BrowserWindowInterface* browser, content::WebContents* web_contents) {
  static bool started = false;
  if (started || !browser || !web_contents || !g_browser_process) return;
  Profile* profile = browser->GetProfile();
  if (!profile || !profile->IsRegularProfile()) return;
  PrefService* local_state = g_browser_process->local_state();
  if (!local_state) return;
  const int64_t now = TrialNowSeconds();
  const std::optional<DefaultBrowserTrial> trial = ReadDefaultBrowserTrial(local_state, now);
  if (!trial) {
    // A record the clock or a hand edit made impossible goes away.
    if (local_state->HasPrefPath(kDefaultBrowserTrialPref)) ClearDefaultBrowserTrial(local_state);
    return;
  }
  started = true;
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::BEST_EFFORT, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      base::BindOnce(&LookUpTrialBrowsers, trial->previous),
      base::BindOnce(&AskAfterLookup, web_contents->GetWeakPtr(), *trial));
}

}  // namespace crescent
#else
namespace crescent {
void MaybeShowDefaultBrowserTrialBar(BrowserWindowInterface*, content::WebContents*) {}
}  // namespace crescent
#endif
