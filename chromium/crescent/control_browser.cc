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
#include "components/os_crypt/async/common/encryptor.h"
#include "components/sessions/core/session_id.h"
#include "content/public/browser/browser_task_traits.h"
#include "content/public/browser/browser_thread.h"
#include "crescent/command_bar.h"
#include "crescent/config_service.h"
#include "crescent/control_prompt.h"
#include "crescent/control_service.h"
#include "crescent/keychain_retry.h"
#include "native/core/control/run_dir.h"
#include "ui/base/base_window.h"

#if BUILDFLAG(IS_MAC)
#include "base/apple/foundation_util.h"
#endif

namespace crescent {

namespace {

// A window a script may name or be asked in: a normal one that is not closing.
bool IsOpenNormalWindow(BrowserWindowInterface* browser) {
  return browser->GetType() == BrowserWindowInterface::TYPE_NORMAL && !browser->IsDeleteScheduled() && !browser->GetTabStripModel()->closing_all();
}

std::string DirOf(Profile* profile) { return profile->GetPath().BaseName().AsUTF8Unsafe(); }

std::string NumberOf(BrowserWindowInterface* browser) { return base::NumberToString(browser->GetSessionID().id()); }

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

  bool ShowPrompt(const std::string& profile_dir,
                  control::PromptText text,
                  std::vector<control::PromptChoice> choices,
                  base::OnceCallback<void(control::PromptChoice)> answered) override {
    prompt_.reset();
    // A window of the Profile the request is for, when one is on screen; else any, a minimized one last.
    BrowserWindowInterface* best = nullptr;
    int best_rank = 0;
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
      if (!IsOpenNormalWindow(browser) || !browser->GetProfile()->IsRegularProfile()) return true;
      const int rank = (browser->GetWindow()->IsMinimized() ? 1 : 3) + (DirOf(browser->GetProfile()) == profile_dir ? 1 : 0);
      if (rank > best_rank) {
        best = browser;
        best_rank = rank;
      }
      return true;
    });
    if (!best) return false;
    prompt_ = ControlPrompt::Show(best, text, choices, std::move(answered));
    best->GetWindow()->FlashFrame(true);  // asks for attention without taking the focus from where the script was run
    return true;
  }

  void ClosePrompt() override { prompt_.reset(); }

  control::RunOutcome RunCommand(const std::string& window, const std::string& id) override {
    BrowserWindowInterface* found = nullptr;
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
      if (NumberOf(browser) != window) return true;
      found = browser;
      return false;
    });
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
  std::unique_ptr<ControlPrompt> prompt_;
};

// The key of the grants file, as every secret of Crescent's gets it (keychain_retry.h).
void GetGrantsEncryptor(bool person_waiting, base::OnceCallback<void(scoped_refptr<os_crypt_async::Encryptor>)> done) {
  keychain_retry::GetEncryptor(g_browser_process->os_crypt_async(), person_waiting ? keychain_retry::Ask::kAgain : keychain_retry::Ask::kQuietly,
                               std::move(done));
}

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
  options.get_encryptor = base::BindRepeating(&GetGrantsEncryptor);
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
