// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/hooks_browser.h"

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/base_paths.h"
#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "base/path_service.h"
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
#include "chrome/common/chrome_constants.h"
#include "chrome/common/chrome_paths.h"
#include "chrome/common/chrome_paths_internal.h"
#include "components/download/content/public/all_download_item_notifier.h"
#include "components/download/public/common/download_item.h"
#include "components/prefs/pref_service.h"
#include "components/sessions/core/session_id.h"
#include "content/public/browser/browser_context.h"
#include "content/public/browser/download_manager.h"
#include "crescent/download_manager_signal.h"
#include "crescent/download_rules.h"
#include "build/build_config.h"
#include "crescent/config_service.h"
#include "crescent/hook_events.h"
#include "crescent/hook_files.h"
#include "crescent/prism_views.h"
#include "crescent/script_runner.h"
#include "crescent/space_operations.h"
#include "crescent/themed_service.h"
#include "crescent/themes.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_prefs.h"
#include "ui/base/base_window.h"
#include <native/core/config/places.h>
#if BUILDFLAG(IS_MAC)
#include "base/apple/bundle_locations.h"
#endif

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
    DownloadRulesFinished(profile, item);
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

constexpr config::Os ThisOsForThemes() {
#if BUILDFLAG(IS_MAC)
  return config::Os::kMac;
#elif BUILDFLAG(IS_WIN)
  return config::Os::kWindows;
#else
  return config::Os::kLinux;
#endif
}

// The folders that may cost a call to the system, on a sequence that may block. chrome::GetUserDocumentsDirectory does not make the folder (PathService's
// DIR_USER_DOCUMENTS does); Desktop and Downloads are not made either. A folder that cannot be found stays empty, and a target in it is judged "no such place".
void FillSystemFolders(config::PlaceInputs* places) {
  const auto folder_text = [](int key) {
    base::FilePath folder;
    return base::PathService::Get(key, &folder) ? folder.AsUTF8Unsafe() : std::string();
  };
  base::FilePath documents;
  if (chrome::GetUserDocumentsDirectory(&documents)) places->documents = documents.AsUTF8Unsafe();
  places->desktop = folder_text(base::DIR_USER_DESKTOP);
  places->downloads = folder_text(chrome::DIR_DEFAULT_DOWNLOADS);
}

// What the theme templates (crescent/themed_service.h) need of the browser: the look of the default Profile, and of the Space in front, as saved; this computer's places;
// and the hook.
class ThemesHost : public ThemedHost {
 public:
  ThemesHost() = default;
  ThemesHost(const ThemesHost&) = delete;
  ThemesHost& operator=(const ThemesHost&) = delete;
  ~ThemesHost() override = default;

  bool Looks(ThemedLook* profile, std::optional<ThemedLook>* space) override {
    auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
    if (!manager) return false;
    BrowserWindowInterface* front = FrontNormalWindow();
    // The default Profile's theme is the one followed. Without that Profile loaded (a start with another one), the Profile in front is.
    Profile* main = manager->GetProfileByPath(manager->user_data_dir().AppendASCII(chrome::kInitialProfile));
    if (!main && front) main = front->GetProfile();
    if (!main) main = manager->GetLastUsedProfileIfLoaded();
    if (!main || !SavedLookForThemes(main, std::string(), profile)) return false;
    space->reset();
    if (front && CanUseSpaces(front)) {
      ThemedLook look;
      if (SavedLookForThemes(front->GetProfile(), ActiveSpace(front), &look)) *space = std::move(look);
    }
    return true;
  }

  // The folders that cost no call to the system. Documents, Desktop and Downloads wait for SystemFolders, on the engine's sequence: looking up Documents can touch the
  // disk, and (PathService's) can make the folder, which a render must never do.
  config::PlaceInputs Places() override {
    config::PlaceInputs places;
    places.os = ThisOsForThemes();
    places.home = CommandHomeFolder();
    if (ConfigService* service = ConfigService::Get()) {
      places.config_folder = service->config_folder().AsUTF8Unsafe();
      if (const config::Value* merged = service->merged(config::kPathsFileName)) places.paths = config::ResolvePaths(*merged, ThisOsForThemes()).paths;
    }
    return places;
  }

  base::RepeatingCallback<void(config::PlaceInputs*)> SystemFolders() override { return base::BindRepeating(&FillSystemFolders); }

  void Written(const std::vector<std::string>& paths, base::OnceClosure done) override { HookEvents::Get().ThemedWritten(paths, std::move(done)); }
};

// The browser's one theme-template service, made with the first window, and the signals that ask it to look at the followed look again.
void StartThemedService() {
  static bool started = false;
  if (started) return;
  started = true;
  ThemedServiceOptions options;
  if (auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr) options.data_folder = manager->user_data_dir();
#if BUILDFLAG(IS_MAC)
  options.app_bundle = base::apple::OuterBundlePath();
#else
  base::PathService::Get(base::DIR_EXE, &options.app_bundle);
#endif
  ThemedService::StartBrowserService(std::make_unique<ThemesHost>(), std::move(options));
  // A theme saved on a Spaces page, one of the person's own edited on disk: neither always goes through ApplyCrescentTheme with a window of the Profile.
  static base::NoDestructor<std::vector<base::CallbackListSubscription>> subscriptions;
  const auto note = [] {
    if (ThemedService* service = ThemedService::Get()) service->NoteLookMayHaveChanged();
  };
  subscriptions->push_back(SubscribeShownLookChanged(base::BindRepeating([](const base::FilePath&, const std::string&) {
    if (ThemedService* service = ThemedService::Get()) service->NoteLookMayHaveChanged();
  })));
  subscriptions->push_back(SubscribeUserThemes(base::BindRepeating(note)));
}

bool g_watching = false;

}  // namespace

void EnsureHooksBrowser(BrowserWindowInterface* browser) {
  if (!browser) return;
  HooksBrowserWatch& watch = HooksBrowserWatch::Get();
  g_watching = true;
  EnsureDownloadRules(browser->GetProfile());
  StartThemedService();
  watch.WatchDownloads(browser->GetProfile());
  watch.LookSoon();
}

void NoteFrontChangedForHooks() {
  if (g_watching) HooksBrowserWatch::Get().LookSoon();
  if (ThemedService* service = ThemedService::Get()) service->NoteLookMayHaveChanged();
}

}  // namespace crescent
