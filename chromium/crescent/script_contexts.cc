// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/script_contexts.h"

#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <utility>

#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/logging.h"
#include "base/rand_util.h"
#include "base/strings/string_number_conversions.h"
#include "base/supports_user_data.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "chrome/browser/defaults.h"
#include "chrome/browser/download/download_core_service.h"
#include "chrome/browser/download/download_prefs.h"
#include "chrome/browser/lifetime/application_lifetime_desktop.h"
#include "chrome/browser/profiles/profile_destroyer.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/unload_controller.h"
#include "chrome/common/pref_names.h"
#include "components/download/public/common/download_item.h"
#include "components/download/public/common/simple_download_manager.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/download_manager.h"
#include "crescent/script_marks.h"
#include "native/core/control/server_files.h"
#include "ui/base/base_window.h"

namespace crescent {

namespace {

// How long the pages' processes may take to go before the context is destroyed without waiting for them.
constexpr base::TimeDelta kProcessesWait = base::Seconds(60);

bool HasWindow(Profile* profile) {
  bool found = false;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&found, profile](BrowserWindowInterface* browser) {
    found = browser->GetProfile() == profile;
    return !found;
  });
  return found;
}

void Destroy(base::WeakPtr<Profile> profile) {
  if (profile && !HasWindow(profile.get())) ProfileDestroyer::DestroyOTRProfileWhenAppropriateWithTimeout(profile.get(), kProcessesWait);
}

// How often it is looked whether the downloads a window waits for are over.
constexpr base::TimeDelta kDownloadsLook = base::Seconds(2);

// Whether closing this context's windows would end downloads of the person's. Never on macOS. Elsewhere the last window to close cancels every download and quits the
// browser (Browser::~Browser), and closing without a question skips the one Chromium asks then. Windows that are on their way out do not count, as in Chromium's
// own test (UnloadController::OkToCloseWithInProgressDownloads), and nor do those of other sessions that have ended, which go too. What this context downloaded
// was cancelled as its session ended (Release).
bool WouldEndDownloads(Profile* profile) {
  if (browser_defaults::kBrowserAliveWithNoWindows) return false;
  bool others = false;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&others, profile](BrowserWindowInterface* browser) {
    Profile* const of = browser->GetProfile();
    const bool ended = IsScriptContext(of) && ScriptContextPlace(of).empty();
    others = of != profile && !ended && !UnloadController::From(browser)->is_attempting_to_close_browser();
    return !others;
  });
  return !others && DownloadCoreService::BlockingShutdownCountAllProfiles() > 0;
}

// Its windows, or, with none left, the context itself: with windows, the last to close does that (OnBrowserClosed).
void Close(base::WeakPtr<Profile> profile) {
  if (!profile) return;
  if (HasWindow(profile.get())) {
    if (WouldEndDownloads(profile.get())) {
      // The window stays until they are over, or another is open. No script reaches it, and the person can close it, which asks about them.
      base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&Close, profile), kDownloadsLook);
      return;
    }
    // Asks nothing about downloads, on any system: it marks that question as answered (UnloadController::RunBeforeUnloadForShutdown).
    chrome::CloseAllBrowsersWithIncognitoProfile(profile.get());
  } else {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&Destroy, profile));
  }
}

// Its session is over: no place, no new download, and none that goes on.
void Release(Profile* profile) {
  SetScriptContext(profile, std::string());
  download::SimpleDownloadManager::DownloadVector downloads;
  profile->GetDownloadManager()->GetAllDownloads(&downloads);
  for (download::DownloadItem* item : downloads) {
    if (item->GetState() == download::DownloadItem::IN_PROGRESS) item->Cancel(/*user_cancel=*/false);
  }
}

// On a context: runs its closure when the context is destroyed, after its download manager.
struct WhenGone : public base::SupportsUserData::Data {
  explicit WhenGone(base::OnceClosure closure) : gone(std::move(closure)) {}
  ~WhenGone() override = default;
  base::ScopedClosureRunner gone;
};
constexpr int kWhenGoneKey = 0;

// Empty when it could not be made.
std::string MakeFolder(const std::string& control_folder, const std::string& id) {
  std::string downloads;
  std::string why;
  if (control::MakeSessionDownloads(control_folder, geteuid(), id, &downloads, &why)) return downloads;
  LOG(ERROR) << "Crescent control: a throwaway session has no folder for downloads: " << why;
  return std::string();
}

}  // namespace

ScriptContexts::ScriptContexts(std::string control_folder)
    : control_folder_(std::move(control_folder)),
      files_(base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN})) {
  if (GlobalBrowserCollection* const browsers = GlobalBrowserCollection::GetInstance()) browsers_.Observe(browsers);
}

ScriptContexts::~ScriptContexts() {
  // The browser is quitting: its windows are closed, and the person's Profile destroys what it still has.
  for (const Context& context : contexts_) {
    Release(context.profile);
    RemoveFolder(context.folder);
  }
}

Profile* ScriptContexts::Make(Profile* owner, const std::string& place) {
  if (!owner->IsRegularProfile()) return nullptr;
  for (const Context& context : contexts_) {
    if (ScriptContextPlace(context.profile) == place) return nullptr;
  }
  Profile* const profile = owner->GetOffTheRecordProfile(Profile::OTRProfileID::CreateUniqueForDevTools(), /*create_if_needed=*/true);
  SetScriptContext(profile, place);
  std::array<uint8_t, 16> bytes;
  base::RandBytes(bytes);
  contexts_.push_back({profile, base::HexEncodeLower(bytes)});
  profiles_.AddObservation(profile);
  if (GetBrowserWindowCreationStatusForProfile(*profile) != BrowserWindowInterface::CreationStatus::kOk) {
    End(profile);
    return nullptr;
  }
  profile->SetUserData(&kWhenGoneKey, std::make_unique<WhenGone>(base::BindOnce(&ScriptContexts::RemoveFolder, weak_.GetWeakPtr(), contexts_.back().folder)));
  // A throwaway context has the Profile's preferences, and keeps in memory what is set here. The first line makes the context's download manager, which turns the
  // question of where to save on, as for a private window: it is turned off after that. A policy that asks still wins (FolderMade).
  DownloadPrefs::FromBrowserContext(profile)->ResetAutoOpenByUser();
  profile->GetPrefs()->SetBoolean(prefs::kPromptForDownload, false);
  files_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&MakeFolder, control_folder_, contexts_.back().folder),
                                     base::BindOnce(&ScriptContexts::FolderMade, weak_.GetWeakPtr(), profile->GetWeakPtr()));
  return profile;
}

void ScriptContexts::FolderMade(base::WeakPtr<Profile> profile, std::string downloads) {
  if (!profile || downloads.empty() || ScriptContextPlace(profile.get()).empty()) return;
  DownloadPrefs* const prefs = DownloadPrefs::FromBrowserContext(profile.get());
  // Where an organization says where every download goes, or that the person is asked each time, one of a throwaway session would be left there: there are none.
  if (prefs->IsDownloadPathManaged() || prefs->PromptForDownload()) return;
  prefs->SetDownloadPath(base::FilePath(downloads));
  AllowScriptDownloads(profile.get());
}

void ScriptContexts::Keep(const std::vector<std::string>& places) {
  std::vector<raw_ptr<Profile>> ending;
  for (const Context& context : contexts_) {
    const std::string place = ScriptContextPlace(context.profile);
    if (!place.empty() && !std::ranges::contains(places, place)) ending.push_back(context.profile);
  }
  for (Profile* profile : ending) End(profile);
}

void ScriptContexts::End(const std::string& place) {
  for (const Context& context : contexts_) {
    if (place.empty() || ScriptContextPlace(context.profile) != place) continue;
    return End(context.profile.get());
  }
}

void ScriptContexts::End(Profile* profile) {
  Release(profile);
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&Close, profile->GetWeakPtr()));
}

void ScriptContexts::OnBrowserClosed(BrowserWindowInterface* browser) {
  Profile* const profile = browser->GetProfile();
  // One whose session goes on waits for what the control channel says of it (Keep).
  if (!IsScriptContext(profile) || !ScriptContextPlace(profile).empty() || HasWindow(profile)) return;
  // The window is still on its way out.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&Destroy, profile->GetWeakPtr()));
}

void ScriptContexts::OnProfileWillBeDestroyed(Profile* profile) {
  // With windows only when the person's Profile goes, and takes this with it.
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([profile](BrowserWindowInterface* browser) {
    if (browser->GetProfile() == profile) browser->GetWindow()->Close();
    return true;
  });
  profiles_.RemoveObservation(profile);
  const auto found = std::ranges::find_if(contexts_, [profile](const Context& context) { return context.profile == profile; });
  if (found == contexts_.end()) return;
  const std::string folder = found->folder;
  contexts_.erase(found);
  // This comes before the context is destroyed, and by up to a minute (kProcessesWait) when its pages' processes are slow to go. The folder is removed now, and
  // again when the context is gone (WhenGone), in case something was still written. What is left then is removed by the record at the next start.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&ScriptContexts::RemoveFolder, weak_.GetWeakPtr(), folder));
}

void ScriptContexts::RemoveFolder(const std::string& folder) {
  files_->PostTask(FROM_HERE, base::BindOnce(base::IgnoreResult(&control::RemoveSessionFolder), control_folder_, static_cast<unsigned long>(geteuid()), folder));
}

}  // namespace crescent
