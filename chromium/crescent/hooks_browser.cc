// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/hooks_browser.h"

#include <map>
#include <memory>
#include <set>
#include <string>

#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "base/scoped_observation.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/download/download_core_service.h"
#include "chrome/browser/download/download_core_service_factory.h"
#include "chrome/browser/download/download_crx_util.h"
#include "chrome/browser/lifetime/browser_shutdown.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/sessions/session_restore.h"
#include "chrome/browser/ui/browser_window/public/browser_collection_observer.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/download/content/public/all_download_item_notifier.h"
#include "components/download/public/common/download_item.h"
#include "components/prefs/pref_service.h"
#include "components/sessions/core/session_id.h"
#include "content/public/browser/browser_context.h"
#include "content/public/browser/download_manager.h"
#include "crescent/download_manager_signal.h"
#include "crescent/hook_events.h"
#include "crescent/hook_files.h"
#include "crescent/space_operations.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_prefs.h"
#include "ui/base/base_window.h"

namespace crescent {
namespace {

// Windows are still being put where the last session had them for a moment after the first one appears.
constexpr base::TimeDelta kStartupSettle = base::Seconds(3);
// A session that is still being restored after that is looked at again this much later.
constexpr base::TimeDelta kRestoreRetry = base::Milliseconds(500);

bool Quitting() { return browser_shutdown::HasShutdownStarted() || browser_shutdown::IsTryingToQuit(); }

config::HookProfile KindOf(Profile* profile) {
  if (profile->IsGuestSession()) return config::HookProfile::kGuest;
  return profile->IsRegularProfile() ? config::HookProfile::kRegular : config::HookProfile::kPrivate;
}

// The front normal window: the visible one used last that is neither private nor guest. A window a Profile hand-off put away is not visible.
BrowserWindowInterface* FrontNormalWindow() {
  BrowserWindowInterface* front = nullptr;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&front](BrowserWindowInterface* browser) {
    if (browser->GetType() != BrowserWindowInterface::TYPE_NORMAL || KindOf(browser->GetProfile()) != config::HookProfile::kRegular ||
        browser->GetTabStripModel()->closing_all() || !browser->GetWindow() || !browser->GetWindow()->IsVisible()) {
      return true;
    }
    front = browser;
    return false;
  });
  return front;
}

config::HookFrontState StateOf(BrowserWindowInterface* browser) {
  config::HookFrontState state;
  Profile* profile = browser->GetProfile();
  auto* manager = g_browser_process->profile_manager();
  state.profile_key = HookPathText(profile->GetPath());  // part of which Space this is, so it is always set
  if (auto* entry = manager ? manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(profile->GetPath()) : nullptr) {
    state.profile_name = base::UTF16ToUTF8(entry->GetName());
  }
  const std::string space = ActiveSpace(browser);
  if (CanUseSpaces(browser)) {
    const auto* record = FindSpaceRecord(profile->GetPrefs()->GetDict(kWorkspaceRegistryPref), space);
    if (const std::string* name = record ? record->FindString("name") : nullptr) {
      state.space_id = space;
      state.space_name = *name;
    }
  }
  std::string theme, mode;
  if (ThemeShownForHooks(profile, space, &theme, &mode)) {
    state.theme = theme;
    state.colour_mode = mode;
  }
  return state;
}

class HooksBrowserWatch : public BrowserCollectionObserver, public download::AllDownloadItemNotifier::Observer {
 public:
  static HooksBrowserWatch& Get() {
    static base::NoDestructor<HooksBrowserWatch> watch;  // lives as long as the browser
    return *watch;
  }

  // A Profile with a window: its downloads are watched now if it already has a download manager (it is never made for this).
  void WatchDownloads(Profile* profile) {
    if (!profile->IsRegularProfile() || !looked_.insert(profile->GetPath()).second) return;
    auto* service = DownloadCoreServiceFactory::GetForBrowserContext(profile);
    if (service && service->HasCreatedDownloadManager()) Attach(profile->GetWeakPtr());
  }

  // BrowserCollectionObserver:
  void OnBrowserActivated(BrowserWindowInterface* browser) override { LookSoon(); }

  // Looked at after what is going on has finished (a hand-off activates a window and then switches its Space).
  void LookSoon() {
    if (look_posted_) return;
    look_posted_ = true;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&HooksBrowserWatch::Look, base::Unretained(this)));
  }

 private:
  friend class base::NoDestructor<HooksBrowserWatch>;
  struct Downloads {
    std::unique_ptr<download::AllDownloadItemNotifier> notifier;
    std::set<std::string> unfinished;  // seen not complete: only these can finish
  };

  HooksBrowserWatch() {
    browsers_.Observe(GlobalBrowserCollection::GetInstance());
    made_ = WatchDownloadManagers(base::BindRepeating(&HooksBrowserWatch::ManagerMade, base::Unretained(this)));
    // Made with the first window. When the start has settled, what is in front is where things start from.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce(&HooksBrowserWatch::Look, base::Unretained(this)), kStartupSettle + base::Milliseconds(50));
  }

  void Look() {
    look_posted_ = false;
    if (Quitting()) return;
    const bool settling = base::TimeTicks::Now() - started_ < kStartupSettle;
    BrowserWindowInterface* front = FrontNormalWindow();
    const bool restoring = front && SessionRestore::IsRestoring(front->GetProfile());
    if (!settling && restoring) {
      // Not looked at half restored: what it shows in the end is compared then.
      retry_.Start(FROM_HERE, kRestoreRetry, base::BindOnce(&HooksBrowserWatch::Look, base::Unretained(this)));
      return;
    }
    const bool quiet = settling || !baseline_taken_;
    if (!settling) baseline_taken_ = true;
    if (front) HookEvents::Get().Front(KindOf(front->GetProfile()), StateOf(front), quiet);
  }

  void ManagerMade(content::BrowserContext* context) {
    Profile* profile = Profile::FromBrowserContext(context);
    if (!profile || !profile->IsRegularProfile()) return;  // a private window's downloads are not watched at all
    // The manager is still being set up.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
        base::BindOnce(&HooksBrowserWatch::Attach, base::Unretained(this), profile->GetWeakPtr()));
  }

  void Attach(base::WeakPtr<Profile> profile) {
    if (!profile) return;
    content::DownloadManager* manager = profile->GetDownloadManager();
    if (!manager || downloads_.contains(manager)) return;
    Downloads& downloads = downloads_[manager];
    downloads.notifier = std::make_unique<download::AllDownloadItemNotifier>(manager, this);
    // The notifier reports only what is made from now on.
    content::DownloadManager::DownloadVector items;
    manager->GetAllDownloads(&items);
    for (download::DownloadItem* item : items) {
      if (item->GetState() != download::DownloadItem::COMPLETE && item->GetState() != download::DownloadItem::CANCELLED) {
        downloads.unfinished.insert(item->GetGuid());
      }
    }
  }

  // download::AllDownloadItemNotifier::Observer:
  void OnDownloadCreated(content::DownloadManager* manager, download::DownloadItem* item) override { LookAtDownload(manager, item); }
  void OnDownloadUpdated(content::DownloadManager* manager, download::DownloadItem* item) override { LookAtDownload(manager, item); }
  void OnDownloadRemoved(content::DownloadManager* manager, download::DownloadItem* item) override {
    if (const auto found = downloads_.find(manager); found != downloads_.end()) found->second.unfinished.erase(item->GetGuid());
  }
  void OnManagerGoingDown(content::DownloadManager* manager) override { downloads_.erase(manager); }

  void LookAtDownload(content::DownloadManager* manager, download::DownloadItem* item) {
    const auto found = downloads_.find(manager);
    if (found == downloads_.end() || item->IsTransient()) return;
    if (item->GetState() == download::DownloadItem::CANCELLED) {
      found->second.unfinished.erase(item->GetGuid());
      return;
    }
    // One read from the history is complete from the start and never counts.
    if (item->GetState() != download::DownloadItem::COMPLETE) {
      found->second.unfinished.insert(item->GetGuid());
      return;
    }
    if (!found->second.unfinished.erase(item->GetGuid())) return;
    Profile* profile = Profile::FromBrowserContext(manager->GetBrowserContext());
    if (!profile || download_crx_util::IsTrustedExtensionDownload(profile, *item)) return;
    HookEvents::Get().DownloadFinished(KindOf(profile), item->GetTargetFilePath());
  }

  const base::TimeTicks started_ = base::TimeTicks::Now();
  bool baseline_taken_ = false;
  bool look_posted_ = false;
  base::OneShotTimer retry_;
  std::set<base::FilePath> looked_;
  std::map<content::DownloadManager*, Downloads> downloads_;
  base::CallbackListSubscription made_;
  base::ScopedObservation<GlobalBrowserCollection, BrowserCollectionObserver> browsers_{this};
};

bool g_watching = false;

}  // namespace

void EnsureHooksBrowser(BrowserWindowInterface* browser) {
  if (!browser) return;
  HooksBrowserWatch& watch = HooksBrowserWatch::Get();
  g_watching = true;
  watch.WatchDownloads(browser->GetProfile());
  watch.LookSoon();
}

void NoteFrontChangedForHooks() {
  if (g_watching) HooksBrowserWatch::Get().LookSoon();
}

}  // namespace crescent
