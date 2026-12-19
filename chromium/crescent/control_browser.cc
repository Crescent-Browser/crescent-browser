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
#include "base/strings/utf_string_conversions.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "content/public/browser/browser_task_traits.h"
#include "content/public/browser/browser_thread.h"
#include "crescent/config_service.h"
#include "crescent/control_service.h"
#include "native/core/control/run_dir.h"

#if BUILDFLAG(IS_MAC)
#include "base/apple/foundation_util.h"
#endif

namespace crescent {

namespace {

class BrowserControlHost : public ControlHost {
 public:
  std::vector<control::ProfileFacts> Profiles() override {
    std::vector<control::ProfileFacts> profiles;
    ProfileManager* const manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
    if (!manager) return profiles;
    // The most recently used window first.
    std::vector<control::WindowFacts> windows;
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&windows](BrowserWindowInterface* browser) {
      Profile* const profile = browser->GetProfile();
      windows.push_back({profile->GetPath().BaseName().AsUTF8Unsafe(), browser->GetType() == BrowserWindowInterface::TYPE_NORMAL,
                         !profile->IsRegularProfile()});
      return true;
    });
    const std::string front = control::FrontProfile(windows);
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
  BrowserControlService() = std::make_unique<ControlService>(std::move(options));
  BrowserControlService()->Start();
}

void StopControlService() {
  if (!BrowserControlService()) return;
  BrowserControlService()->Stop();
  BrowserControlService().reset();
}

}  // namespace crescent
