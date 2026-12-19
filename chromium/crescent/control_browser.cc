// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/control_browser.h"

#include <limits.h>
#include <unistd.h>

#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/environment.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "components/sessions/core/session_id.h"
#include "components/web_modal/web_contents_modal_dialog_manager.h"
#include "content/public/browser/browser_task_traits.h"
#include "content/public/browser/browser_thread.h"
#include "content/public/browser/web_contents.h"
#include "crescent/command_bar.h"
#include "crescent/config_service.h"
#include "crescent/control_prompt.h"
#include "crescent/control_service.h"
#include "native/core/control/run_dir.h"
#include "ui/base/base_window.h"
#include "ui/base/mojom/ui_base_types.mojom-shared.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_delegate.h"

#if BUILDFLAG(IS_MAC)
#include "base/apple/foundation_util.h"
#include "crescent/control_grants_keychain.h"
#include "crescent/control_window_mac.h"
#endif

namespace crescent {

namespace {

// A window a script may name or be asked in: a normal one that is not closing.
bool IsOpenNormalWindow(BrowserWindowInterface* browser) {
  return browser->GetType() == BrowserWindowInterface::TYPE_NORMAL && !browser->IsDeleteScheduled() && !browser->GetTabStripModel()->closing_all();
}

std::string DirOf(Profile* profile) { return profile->GetPath().BaseName().AsUTF8Unsafe(); }

std::string NumberOf(BrowserWindowInterface* browser) { return base::NumberToString(browser->GetSessionID().id()); }

// Whether the window has a dialog or a sheet of its own open: the prompt would wait behind it, unseen, and take its place when it goes, under a pointer
// that was about to click.
bool HasDialog(BrowserWindowInterface* browser) {
  if (content::WebContents* const contents = browser->GetTabStripModel()->GetActiveWebContents()) {
    const auto* const dialogs = web_modal::WebContentsModalDialogManager::FromWebContents(contents);
    if (dialogs && dialogs->IsDialogActive()) return true;
  }
  auto* const view = BrowserView::GetBrowserViewForBrowser(browser);
  views::Widget* const widget = view ? view->GetWidget() : nullptr;
  if (!widget) return false;
  for (views::Widget* owned : views::Widget::GetAllOwnedWidgets(widget->GetNativeView())) {
    if (!owned->IsClosed() && owned->widget_delegate() && owned->widget_delegate()->GetModalType() == ui::mojom::ModalType::kWindow) return true;
  }
#if BUILDFLAG(IS_MAC)
  // The system's own sheets, such as a file picker, are no widgets.
  if (HasAttachedSheet(widget->GetNativeWindow())) return true;
#endif
  return false;
}

class BrowserControlHost : public ControlHost {
 public:
  std::vector<control::ProfileFacts> Profiles() override {
    std::vector<control::ProfileFacts> profiles;
    ProfileManager* const manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
    if (!manager) return profiles;
    const std::string front = control::FrontProfile(Windows());
    for (const ProfileAttributesEntry* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributesSortedForDisplay()) {
      const base::FilePath path = entry->GetPath();
      control::ProfileFacts facts;
      facts.dir = path.BaseName().AsUTF8Unsafe();
      facts.name = base::UTF16ToUTF8(entry->GetName());
      facts.loaded = manager->GetProfileByPath(path) != nullptr;
      facts.active = facts.dir == front;
      profiles.push_back(std::move(facts));
    }
    return profiles;
  }

  std::vector<control::WindowFacts> Windows() override {
    // The most recently used window first.
    std::vector<control::WindowFacts> windows;
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&windows](BrowserWindowInterface* browser) {
      Profile* const profile = browser->GetProfile();
      windows.push_back({DirOf(profile), IsOpenNormalWindow(browser), !profile->IsRegularProfile(), NumberOf(browser)});
      return true;
    });
    return windows;
  }

  PromptShown ShowPrompt(const std::string& profile_dir,
                         const std::string& window,
                         control::PromptText text,
                         std::vector<control::PromptChoice> choices,
                         base::OnceCallback<void(control::PromptChoice)> answered) override {
    prompt_.reset();
    std::vector<control::WindowFacts> windows = Windows();
    for (control::WindowFacts& facts : windows) {
      BrowserWindowInterface* const browser = FindWindow(facts.id);
      if (!browser || !facts.normal || facts.private_or_guest) continue;
      facts.minimized = browser->GetWindow()->IsMinimized();
      facts.busy = HasDialog(browser);
    }
    const control::WindowFacts* const chosen = control::ChoosePromptWindow(window, profile_dir, windows);
    BrowserWindowInterface* const found = chosen ? FindWindow(chosen->id) : nullptr;
    if (!found) return PromptShown::kNoWindow;
    if (chosen->busy) return PromptShown::kBusy;
    prompt_ = ControlPrompt::Show(found, text, choices, std::move(answered));
    found->GetWindow()->FlashFrame(true);  // asks for attention without taking the focus from where the script was run
    return PromptShown::kShown;
  }

  void ClosePrompt() override { prompt_.reset(); }

  control::RunOutcome RunCommand(const std::string& window, const std::string& id) override {
    BrowserWindowInterface* const found = FindWindow(window);
    if (!found || !IsOpenNormalWindow(found) || !found->GetProfile()->IsRegularProfile()) return control::RunOutcome::kNoWindow;
    switch (RunCommandById(found, id)) {
      case CommandByIdResult::kRan:
        return control::RunOutcome::kRan;
      case CommandByIdResult::kNotRunnable:
        return control::RunOutcome::kNotRunnable;
      case CommandByIdResult::kDisabled:
        return control::RunOutcome::kDisabled;
    }
    return control::RunOutcome::kNotRunnable;
  }

 private:
  static BrowserWindowInterface* FindWindow(const std::string& number) {
    BrowserWindowInterface* found = nullptr;
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
      if (NumberOf(browser) != number) return true;
      found = browser;
      return false;
    });
    return found;
  }

  std::unique_ptr<ControlPrompt> prompt_;
};

// The run folder of this login session, from what the tool itself asks (native/core/cli/main.cc), so that `crescent instances` looks where this browser is.
base::FilePath RunFolder() {
  control::RunDirInputs inputs;
  inputs.uid = static_cast<unsigned long>(geteuid());
#if BUILDFLAG(IS_MAC)
  inputs.mac = true;
  std::array<char, PATH_MAX> temporary{};
  const size_t length = confstr(_CS_DARWIN_USER_TEMP_DIR, temporary.data(), temporary.size());
  if (length > 1 && length <= temporary.size()) inputs.darwin_temp_dir = temporary.data();
#else
  inputs.xdg_runtime_dir = base::Environment::Create()->GetVar("XDG_RUNTIME_DIR").value_or(std::string());
#endif
  return base::FilePath(control::RunDirPath(inputs));
}

std::unique_ptr<ControlService>& BrowserControlService() {
  static base::NoDestructor<std::unique_ptr<ControlService>> service;
  return *service;
}

}  // namespace

void StartControlService(const base::FilePath& user_data_dir) {
  DCHECK_CURRENTLY_ON(content::BrowserThread::UI);
  if (BrowserControlService() || user_data_dir.empty() || !g_browser_process || !g_browser_process->local_state()) return;
  ControlOptions options;
  options.user_data_dir = user_data_dir;
  options.run_dir = RunFolder();
#if BUILDFLAG(IS_MAC)
  options.bundle_id = std::string(base::apple::BaseBundleID());
#endif
  options.io_runner = content::GetIOThreadTaskRunner({});
  options.local_state = g_browser_process->local_state();
  options.host = std::make_unique<BrowserControlHost>();
  if (ConfigService* const config_service = ConfigService::Get()) options.config = config_service->AsWeakPtr();
  options.read_version = base::BindRepeating(&ConfigService::AppVersion);
#if BUILDFLAG(IS_MAC)
  // On Linux there is no store that keeps a secret from another program of the person, so the file is plain there.
  options.grants_keys = KeychainGrantsKeys(user_data_dir.StripTrailingSeparators().value(), options.bundle_id);
#endif
  BrowserControlService() = std::make_unique<ControlService>(std::move(options));
  ControlService::SetOfBrowser(BrowserControlService().get());
  BrowserControlService()->Start();
}

void StopControlService() {
  if (!BrowserControlService()) return;
  ControlService::SetOfBrowser(nullptr);
  BrowserControlService()->Stop();
  BrowserControlService().reset();
}

}  // namespace crescent
