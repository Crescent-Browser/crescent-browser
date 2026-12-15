// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/default_browser.h"

#include <algorithm>

#include "base/functional/bind.h"
#include "base/memory/scoped_refptr.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/shell_integration.h"
#include "chrome/common/pref_names.h"
#include "components/prefs/pref_service.h"

#if !BUILDFLAG(IS_CHROMEOS)
#include "chrome/browser/ui/startup/default_browser_prompt/default_browser_prompt_manager.h"
#include "chrome/browser/ui/startup/default_browser_prompt/default_browser_prompt_prefs.h"
#endif

namespace crescent {
namespace {

DefaultBrowserCheck ToCheck(shell_integration::DefaultWebClientState state) {
  switch (state) {
    case shell_integration::IS_DEFAULT:
      return DefaultBrowserCheck::kDefault;
    case shell_integration::NOT_DEFAULT:
      return DefaultBrowserCheck::kNotDefault;
    case shell_integration::OTHER_MODE_IS_DEFAULT:
      return DefaultBrowserCheck::kOtherInstall;
    default:
      return DefaultBrowserCheck::kUnknown;
  }
}

}  // namespace

DefaultBrowserStatus::DefaultBrowserStatus(Profile* profile, base::RepeatingClosure changed)
    : profile_(profile), changed_(std::move(changed)) {
  if (auto* state = g_browser_process->local_state();
      state && state->FindPreference(prefs::kDefaultBrowserSettingEnabled)) {
    policy_.Init(state);
    policy_.Add(prefs::kDefaultBrowserSettingEnabled,
                base::BindRepeating(&DefaultBrowserStatus::Check, base::Unretained(this)));
  }
  Check();
}

DefaultBrowserStatus::~DefaultBrowserStatus() = default;

// static
DefaultBrowserAccess DefaultBrowserStatus::Access() {
  const auto* state = g_browser_process->local_state();
  const auto* pref =
      state ? state->FindPreference(prefs::kDefaultBrowserSettingEnabled) : nullptr;
  if (pref && pref->IsManaged() && pref->GetValue()->is_bool() && !pref->GetValue()->GetBool())
    return DefaultBrowserAccess::kManagedOff;
  return shell_integration::CanSetAsDefaultBrowser() ? DefaultBrowserAccess::kAllowed
                                                     : DefaultBrowserAccess::kNotAllowed;
}

DefaultBrowserText DefaultBrowserStatus::Text(DefaultBrowserSurface surface) const {
  return DescribeDefaultBrowser(check_, Access(), ask_, kThisSystem, surface);
}

void DefaultBrowserStatus::Check() {
  Start(/*make_default=*/false);
}

void DefaultBrowserStatus::MakeDefault() {
  if (Access() != DefaultBrowserAccess::kAllowed) {
    changed_.Run();
    return;
  }
  ask_ = DefaultBrowserAsk::kWaiting;
  asked_ = base::TimeTicks::Now();
  back_.reset();
  poll_.Stop();
#if !BUILDFLAG(IS_CHROMEOS)
  // The person chose: Chromium's own "isn't your default browser" prompt has
  // nothing left to ask.
  if (profile_) chrome::startup::default_prompt::UpdatePrefsForDismissedPrompt(profile_);
  DefaultBrowserPromptManager::GetInstance()->CloseAllPrompts(
      DefaultBrowserPromptManager::CloseReason::kAccept);
#endif
  changed_.Run();
  Start(/*make_default=*/true);
}

void DefaultBrowserStatus::WindowActivated() {
  if (ask_ == DefaultBrowserAsk::kWaiting && !back_) back_ = base::TimeTicks::Now();
  Check();
}

void DefaultBrowserStatus::Start(bool make_default) {
  const int sequence = ++sequence_;
  if (!make_default) ++checks_in_flight_;
  auto worker = base::MakeRefCounted<shell_integration::DefaultBrowserWorker>();
  auto done = base::BindOnce(
      [](base::WeakPtr<DefaultBrowserStatus> status, int sequence, bool make_default,
         shell_integration::DefaultWebClientState state) {
        if (status) status->Finished(sequence, make_default, ToCheck(state));
      },
      weak_.GetWeakPtr(), sequence, make_default);
  if (make_default)
    worker->StartSetAsDefault(std::move(done));
  else
    worker->StartCheckIsDefault(std::move(done));
}

void DefaultBrowserStatus::Finished(int sequence, bool make_default, DefaultBrowserCheck check) {
  if (!make_default) --checks_in_flight_;
  // A check that started before a later one finished says nothing new. Make
  // Default's own result always counts: on Windows and Linux it is final.
  if (sequence < applied_ && !make_default) return;
  applied_ = std::max(applied_, sequence);
  check_ = check;
  const base::TimeTicks now = base::TimeTicks::Now();
  const bool keep_waiting = KeepWaitingForDefault(
      now - asked_, back_ ? std::optional<base::TimeDelta>(now - *back_) : std::nullopt);
  ask_ = NextDefaultBrowserAsk(ask_, check_, make_default && MakeDefaultReportsFinal(kThisSystem),
                               keep_waiting);
#if !BUILDFLAG(IS_CHROMEOS)
  // Ask again if Crescent stops being the default later, as Chromium does.
  if (check_ == DefaultBrowserCheck::kDefault && profile_)
    chrome::startup::default_prompt::ResetPromptPrefs(profile_);
#endif
  // On macOS the person may still answer the dialog after the card said the
  // default didn't change (they came back to the window first): keep looking
  // until the wait is over.
  const bool late_answer = ask_ == DefaultBrowserAsk::kUnchanged &&
                           !MakeDefaultReportsFinal(kThisSystem) &&
                           now - asked_ < kDefaultBrowserWait;
  if (ask_ == DefaultBrowserAsk::kWaiting || late_answer) {
    if (!poll_.IsRunning())
      poll_.Start(FROM_HERE, kDefaultBrowserPoll,
                  base::BindRepeating(&DefaultBrowserStatus::Poll, base::Unretained(this)));
  } else {
    poll_.Stop();
  }
  changed_.Run();
}

void DefaultBrowserStatus::Poll() {
  if (checks_in_flight_ == 0) Check();
}

}  // namespace crescent
