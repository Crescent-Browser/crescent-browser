// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/first_run_flow.h"

#include <memory>
#include <utility>

#include "base/functional/bind.h"
#include "base/task/single_thread_task_runner.h"
#include "build/build_config.h"
#include "chrome/browser/lifetime/application_lifetime.h"
#include "chrome/browser/ui/views/profiles/profile_management_flow_controller.h"
#include "chrome/browser/ui/views/profiles/profile_management_step_controller.h"
#include "chrome/browser/ui/views/profiles/profile_picker_web_contents_host.h"
#include "crescent/appearance.h"
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
#include "crescent/first_pull_gate.h"
#endif
#include "crescent/onboarding.h"
#if !BUILDFLAG(IS_MAC)
#include "components/web_modal/web_contents_modal_dialog_host.h"
#include "ui/views/widget/widget.h"
#endif
#include "url/gurl.h"

namespace crescent {
namespace {

// The picker provides its own native window, profile keep-alive and shutdown
// handling. No tab strip or BrowserWindowInterface exists during this flow.
class WelcomeStep final : public ProfileManagementStepController {
 public:
  using ProfileManagementStepController::ProfileManagementStepController;
  void Show(StepSwitchFinishedCallback shown, bool reset_state) override {
    host().ShowScreenInPickerContents(GURL(kOnboardingURL),
                                      base::BindOnce(std::move(shown.value()), true));
  }
};

class FirstRunFlow final : public ProfileManagementFlowController {
 public:
  FirstRunFlow(ProfilePickerWebContentsHost* host, ClearHostClosure close,
               ProfilePicker::FirstRunExitedCallback exited)
      : ProfileManagementFlowController(host, std::move(close), "FirstRun"),
        exited_(std::move(exited)) {}

  void Init() override {
#if !BUILDFLAG(IS_MAC)
    // Welcome is dark whatever the system's mode is, and so is the title bar the system draws over it (as in Settings).
    if (auto* window = views::Widget::GetWidgetForNativeView(host()->GetWebContentsModalDialogHost()->GetHostView()))
      window->SetColorModeOverride(ui::ColorProviderKey::ColorMode::kDark);
#endif
    AttachWelcomeCompletion(host()->GetPickerContents(),
                            base::BindOnce(&FirstRunFlow::Finish, weak_.GetWeakPtr()));
    RegisterStep(Step::kWelcome, std::make_unique<WelcomeStep>(host()));
    SwitchToStep(Step::kWelcome, true);
  }

  void OnWindowClosing() override {
    // Closing the window during a Mac's first pull is quitting (first_pull_policy.h): the flow is not finished, nothing is lost, and the next start goes straight back to the pull screen. Finishing
    // the flow here would end setup with a half-pulled library and open the browser on it.
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    if (FirstPullHoldsClose()) {
      exited_.Reset();
      chrome::AttemptUserExit();
      return;
    }
#endif
    if (exited_) std::move(exited_).Run(ProfilePicker::FirstRunExitStatus::kAbortTask,
                                        ProfilePicker::FirstRunFinishReason::kFinishedFlow);
  }
  std::u16string GetFallbackAccessibleWindowTitle() const override { return u"Welcome to Crescent Browser"; }
  void CancelSigninFlow() override {}
  void PickProfile(const base::FilePath&, ProfilePicker::ProfilePickingArgs,
                   base::OnceCallback<void(bool)> done) override {
    if (done) std::move(done).Run(false);
  }

 private:
  void Finish() {
    if (HasFlowExited() || !exited_) return;
    auto exited = std::move(exited_);
    ExitFlow();
    // A Mac that joined a Hub ends setup with the first pull: the windows of its Profiles were made hidden while the pull ran, so the flow ends WITHOUT its own continuation (which would make another
    // window) and the prepared window of the Hub's own Profile is revealed instead (MacSync::PullReveal). That is Chromium's "abandoned flow" (FirstRunService::OnFirstRunHasExited): first run is marked
    // finished and Crescent's pending flag (`crescent.first_run_pending`) is cleared, but the resume task is told not to proceed (its original startup request is kept for the reveal: first_pull_gate.h).
    // An abort would run no continuation either, but would leave first run unfinished and the flag set, so that Welcome could come back at the next start. Every other setup ends as it always did.
    // This is reached only when a window can be shown for the reveal: while none can (a policy forbids browser windows), the pull screen holds Finish (MacSync::PullHoldsFinish) and setup stays open on it, with
    // the queued pages kept in Local State; if the window goes away between that check and here, TakeRevealOwed answers no and Chromium's own continuation runs below, with the pages kept for it.
    bool reveal = false;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    reveal = FirstPullTakeRevealOwed();
#endif
    std::move(exited).Run(reveal ? ProfilePicker::FirstRunExitStatus::kAbandonedFlow : ProfilePicker::FirstRunExitStatus::kCompleted,
                          ProfilePicker::FirstRunFinishReason::kFinishedFlow);
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    if (reveal) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce([] { FirstPullReveal(); }));
    }
#endif
  }

  ProfilePicker::FirstRunExitedCallback exited_;
  base::WeakPtrFactory<FirstRunFlow> weak_{this};
};

}  // namespace

std::unique_ptr<ProfileManagementFlowController> CreateFirstRunFlow(
    ProfilePickerWebContentsHost* host, ClearHostClosure close,
    ProfilePicker::FirstRunExitedCallback exited) {
  return std::make_unique<FirstRunFlow>(host, std::move(close), std::move(exited));
}

}  // namespace crescent
