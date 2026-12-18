// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/live_folders.h"

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/scoped_observation.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_collection_observer.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/constrained_window/constrained_window_views.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/invalidate_type.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/storage_partition.h"
#include "content/public/browser/web_contents.h"
#include "crescent/browser_import.h"
#include "crescent/folder_registry.h"
#include "crescent/link_file_routes.h"
#include "crescent/live_feed.h"
#include "crescent/live_folder_engine.h"
#include "crescent/live_folder_file_entries.h"
#include "crescent/live_script_state.h"
#include "crescent/script_runner.h"
#include "crescent/space_menu.h"
#include "crescent/window_pins.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_prefs.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/data_decoder/public/cpp/data_decoder.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/fetch_api.mojom-shared.h"
#include "ui/base/base_window.h"
#include "ui/base/models/dialog_model.h"
#include "url/gurl.h"

namespace crescent {
namespace {

// The browser's side of crescent/live_folder_engine.h: its windows, its Profiles, the network and the program runner. What is done with them is in the engine.

using Window = base::WeakPtr<BrowserWindowInterface>;

DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kFeedAddressField);

constexpr size_t kMaxFeedBytes = 2 * 1024 * 1024;
constexpr size_t kMaxItems = 25;

constexpr net::NetworkTrafficAnnotationTag kTrafficAnnotation =
    net::DefineNetworkTrafficAnnotation("crescent_live_folder", R"(
      semantics {
        sender: "Crescent Live Folders"
        description:
          "Downloads a feed (RSS or Atom) that the user added as a Live "
          "Folder, to show its latest items as pinned tabs."
        trigger:
          "The user creates a Live Folder, and every 30 minutes while a "
          "window of that Profile is open."
        data: "None. Cookies and credentials are not sent."
        destination: OTHER
        destination_other: "The feed address the user entered."
      }
      policy {
        cookies_allowed: NO
        setting: "Delete the Live Folder to stop these requests."
        policy_exception_justification: "Not implemented."
      })");

std::vector<BrowserWindowInterface*> ProfileWindows(Profile* profile) {
  std::vector<BrowserWindowInterface*> windows;
  for (auto* browser : GetAllBrowserWindowInterfaces())
    if (browser->GetProfile() == profile && browser->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
        CanUseSpaces(browser)) {
      windows.push_back(browser);
    }
  return windows;
}

std::string KeyOf(Profile* profile) { return profile->GetPath().AsUTF8Unsafe(); }

bool CanRunLiveFolders(BrowserWindowInterface* window) {
  return window && window->GetType() == BrowserWindowInterface::TYPE_NORMAL && !window->GetProfile()->IsOffTheRecord();
}

class ChromeLiveWindow : public LiveFolderWindow {
 public:
  explicit ChromeLiveWindow(BrowserWindowInterface* window) : window_(window->GetWeakPtr()) {}

  std::set<std::string> TabIdentities() override {
    std::set<std::string> identities;
    if (!window_) return identities;
    for (auto* tab : *window_->GetTabStripModel()) identities.insert(TabArchiveIdentity(tab->GetContents()));
    return identities;
  }

  void AddPins(const std::vector<LivePin>& pins, const std::string& space_id) override {
    if (!window_) return;
    std::vector<SpaceTabSpec> specs;
    for (const LivePin& pin : pins) {
      SpaceTabSpec spec;
      spec.identity = pin.identity;
      spec.url = pin.url;
      spec.title = pin.title;
      spec.folder = pin.folder;
      spec.pinned = true;
      specs.push_back(std::move(spec));
    }
    AddUnloadedSpaceTabs(window_.get(), specs, space_id);
  }

  void ClosePins(const std::set<std::string>& identities) override {
    if (!window_) return;
    std::vector<base::WeakPtr<content::WebContents>> stale;
    for (auto* tab : *window_->GetTabStripModel()) {
      if (identities.contains(TabArchiveIdentity(tab->GetContents()))) stale.push_back(tab->GetContents()->GetWeakPtr());
    }
    for (const auto& contents : stale) {
      if (!contents) continue;
      auto* tab = tabs::TabInterface::MaybeGetFromContents(contents.get());
      if (!tab || !tab->GetBrowserWindowInterface()) continue;
      auto* model = tab->GetBrowserWindowInterface()->GetTabStripModel();
      const int index = model->GetIndexOfWebContents(contents.get());
      if (index == TabStripModel::kNoTab) continue;
      if (tab->IsPinned()) ForgetPinWhenClosed(contents.get());  // also while its page asks whether to leave (window_pins.h)
      model->CloseWebContentsAt(index, TabCloseTypes::CLOSE_NONE);
    }
  }

  // "Not open yet" is "unloaded" (crescent_stash.h): the pin shows the title it was made with. One the person has opened shows the page's own.
  std::set<std::string> RetitleUnopened(const std::map<std::string, std::string>& titles) override {
    std::set<std::string> done;
    if (!window_) return done;
    for (auto* tab : *window_->GetTabStripModel()) {
      content::WebContents* contents = tab->GetContents();
      const std::string identity = TabArchiveIdentity(contents);
      const auto found = titles.find(identity);
      if (found == titles.end() || !IsStashed(contents)) continue;
      if (content::NavigationEntry* entry = contents->GetController().GetVisibleEntry()) {
        entry->SetTitle(base::UTF8ToUTF16(found->second));
        contents->NotifyNavigationStateChanged(content::INVALIDATE_TYPE_TITLE);
        done.insert(identity);
      }
    }
    return done;
  }

  void Redraw() override {
    if (window_) RefreshSpaces(window_.get(), false);
  }

 private:
  Window window_;
};

// A feed's items as the folder shows them: the feed's own addresses, the title the feed gave, cut at 300 bytes, or the site's name.
std::vector<config::LiveItem> FeedItemsToShow(const std::vector<FeedItem>& items) {
  std::vector<config::LiveItem> shown;
  for (const auto& item : items) {
    config::LiveItem next;
    next.url = item.url;
    next.title = std::string(base::TruncateUTF8ToByteSize(item.title.empty() ? std::string(GURL(item.url).host()) : item.title, config::kMaxLiveItemTitleBytes));
    shown.push_back(std::move(next));
  }
  return shown;
}

using FeedDone = base::OnceCallback<void(std::optional<LiveFeedAnswer>)>;

void Fetched(std::unique_ptr<network::SimpleURLLoader> loader, FeedDone done, std::optional<std::string> body) {
  if (!body) {
    std::move(done).Run(std::nullopt);
    return;
  }
  data_decoder::DataDecoder::ParseXmlIsolated(
      *body, data_decoder::mojom::XmlParser::WhitespaceBehavior::kIgnore,
      base::BindOnce(
          [](FeedDone done, data_decoder::DataDecoder::ValueOrError result) {
            std::optional<LiveFeedAnswer> answer;
            // Some other XML reply: the folder keeps its items and tries again.
            if (result.has_value()) {
              if (auto feed = ReadFeed(*result, kMaxItems)) answer = LiveFeedAnswer{std::move(feed->title), FeedItemsToShow(feed->items)};
            }
            std::move(done).Run(std::move(answer));
          },
          std::move(done)));
}

class ChromeLiveProfile : public LiveFolderProfile {
 public:
  explicit ChromeLiveProfile(Profile* profile) : profile_(profile) {}

  std::string Key() override { return KeyOf(profile_); }
  std::string Name() override { return LinkRouteProfileName(profile_); }
  bool IsPrivate() override { return profile_->IsOffTheRecord(); }
  PrefService* Prefs() override { return profile_->GetPrefs(); }

  std::vector<std::unique_ptr<LiveFolderWindow>> Windows() override {
    std::vector<std::unique_ptr<LiveFolderWindow>> windows;
    for (auto* browser : ProfileWindows(profile_)) windows.push_back(std::make_unique<ChromeLiveWindow>(browser));
    return windows;
  }

  std::set<std::string> OwnAddresses(const std::string& folder_id, const std::set<std::string>& made) override {
    std::set<std::string> own;
    const std::optional<std::vector<RetainedPin>> kept = RetainedProfilePins(profile_);
    if (!kept) return own;
    for (const RetainedPin& pin : *kept) {
      if (pin.folder != folder_id || made.contains(pin.identity)) continue;
      const GURL url(pin.url);
      if (url.is_valid()) own.insert(url.spec());
    }
    return own;
  }

  void ForgetPin(const std::string& identity) override { ForgetRetainedPin(profile_, identity); }
  void UpdatePinTitle(const std::string& identity, const std::string& title) override { UpdateRetainedPinTitle(profile_, identity, title); }
  std::string IdentityFor(const std::string& text) override { return ImportUUID(text); }

  void FetchFeed(const GURL& address, FeedDone done) override {
    auto request = std::make_unique<network::ResourceRequest>();
    request->url = address;
    request->credentials_mode = network::mojom::CredentialsMode::kOmit;
    auto loader = network::SimpleURLLoader::Create(std::move(request), kTrafficAnnotation);
    loader->SetTimeoutDuration(base::Seconds(30));
    auto factory = profile_->GetDefaultStoragePartition()->GetURLLoaderFactoryForBrowserProcess();
    auto* raw = loader.get();
    raw->DownloadToString(factory.get(), base::BindOnce(&Fetched, std::move(loader), std::move(done)), kMaxFeedBytes);
  }

 private:
  const raw_ptr<Profile> profile_;
};

// The one engine of the browser, over the browser itself. It also watches for a Profile's last window closing: its program runs are cancelled then.
class ChromeLiveFolders : public LiveFolderHost, public BrowserCollectionObserver {
 public:
  static ChromeLiveFolders& Get() {
    static base::NoDestructor<ChromeLiveFolders> folders;  // lives as long as the browser
    return *folders;
  }

  LiveFolderEngine& engine() { return engine_; }

  // LiveFolderHost
  std::vector<std::string> ProfileKeys() override {
    std::set<std::string> keys;
    for (auto* browser : GetAllBrowserWindowInterfaces()) {
      if (CanRunLiveFolders(browser) && CanUseSpaces(browser)) keys.insert(KeyOf(browser->GetProfile()));
    }
    return std::vector<std::string>(keys.begin(), keys.end());
  }
  std::unique_ptr<LiveFolderProfile> FindProfile(const std::string& key) override {
    // A private Profile has its own Profile's path: it is never the one found.
    for (auto* browser : GetAllBrowserWindowInterfaces()) {
      if (CanRunLiveFolders(browser) && CanUseSpaces(browser) && KeyOf(browser->GetProfile()) == key) {
        return std::make_unique<ChromeLiveProfile>(browser->GetProfile());
      }
    }
    return nullptr;
  }
  uint64_t RunProgram(ScriptRequest request, base::OnceCallback<void(ScriptResult)> done) override {
    return ScriptRunner::Get().Run(std::move(request), std::move(done));
  }
  void CancelProgram(uint64_t run) override { ScriptRunner::Get().Cancel(run); }
  std::string ProgramsRefusal() override { return ScriptRunner::Get().StartRefusal(); }
  base::FilePath DeclaringFile() override { return LiveFolderFileEntries::Get().DeclaringFile(); }
  base::TimeTicks Ticks() override { return base::TimeTicks::Now(); }
  base::Time Now() override { return base::Time::Now(); }
  std::string ClockText(base::Time time) override { return LiveClockText(time); }

  // BrowserCollectionObserver
  void OnBrowserClosed(BrowserWindowInterface* closed) override {
    if (!CanRunLiveFolders(closed)) return;
    for (auto* browser : ProfileWindows(closed->GetProfile())) {
      if (browser != closed) return;
    }
    engine_.LastWindowClosed(KeyOf(closed->GetProfile()));
  }

 private:
  friend class base::NoDestructor<ChromeLiveFolders>;
  ChromeLiveFolders() { windows_.Observe(GlobalBrowserCollection::GetInstance()); }

  LiveFolderEngine engine_{this};
  base::ScopedObservation<GlobalBrowserCollection, BrowserCollectionObserver> windows_{this};
};

class NewLiveFolderDelegate : public ui::DialogModelDelegate {
 public:
  NewLiveFolderDelegate(BrowserWindowInterface* window, std::string space)
      : window_(window->GetWeakPtr()), space_(std::move(space)) {}
  bool Accept() {
    if (!window_) return true;
    std::u16string text = dialog_model()->GetTextfieldByUniqueId(kFeedAddressField)->text();
    base::TrimWhitespace(text, base::TRIM_ALL, &text);
    // An address has no spaces ("not a feed" is not one).
    if (text.empty() || text.find_first_of(u" \t\n") != std::u16string::npos) return false;
    GURL feed(text);
    if (!feed.is_valid() && !text.empty()) feed = GURL(u"https://" + text);
    if (!IsLiveFeedAddress(feed)) return false;
    auto* prefs = window_->GetProfile()->GetPrefs();
    if (!HasWritableSidebarFolders(prefs)) return true;
    const auto& registry = prefs->GetDict(kWorkspaceRegistryPref);
    auto folders = prefs->GetDict(kSidebarFoldersPref).Clone();
    const auto id = CreateSidebarFolder(folders, registry, space_, base::UTF8ToUTF16(std::string(kLiveFeedPlaceholderName)));
    if (!id) return false;
    for (auto& value : *folders.FindList("folders")) {
      auto& folder = value.GetDict();
      if (*folder.FindString("id") != *id) continue;
      folder.Set(kLiveFeedKey, feed.spec());
      folder.Set(kLiveItemsKey, base::ListValue());
    }
    prefs->SetDict(kSidebarFoldersPref, std::move(folders));
    ChromeLiveProfile profile(window_->GetProfile());
    for (const auto& window : profile.Windows()) window->Redraw();
    ChromeLiveFolders::Get().engine().RefreshNow(profile, *id);
    return true;
  }

 private:
  Window window_;
  const std::string space_;
};

}  // namespace

void ShowNewLiveFolder(BrowserWindowInterface* window, const std::string& space_id) {
  if (!window || window->GetProfile()->IsOffTheRecord() ||
      !HasWritableSidebarFolders(window->GetProfile()->GetPrefs()) ||
      !HasSpaceID(window->GetProfile()->GetPrefs()->GetDict(kWorkspaceRegistryPref), space_id)) {
    return;
  }
  auto delegate = std::make_unique<NewLiveFolderDelegate>(window, space_id);
  auto* ptr = delegate.get();
  auto model = ui::DialogModel::Builder(std::move(delegate))
                   .SetTitle(u"New Live Folder")
                   .SetSubtitle(u"A folder that follows a feed (RSS or Atom). Its latest items appear as "
                                u"pinned tabs and update every 30 minutes.")
                   .AddTextfield(kFeedAddressField, u"Feed address", u"",
                                 ui::DialogModelTextfield::Params().SetAccessibleName(u"Feed address"))
                   .AddOkButton(base::BindRepeating(&NewLiveFolderDelegate::Accept, base::Unretained(ptr)),
                                ui::DialogModel::Button::Params().SetLabel(u"Create Live Folder"))
                   .AddCancelButton(base::DoNothing())
                   .SetInitiallyFocusedField(kFeedAddressField)
                   .Build();
  constrained_window::ShowBrowserModal(std::move(model), window->GetWindow()->GetNativeWindow());
}

void RefreshLiveFolders(BrowserWindowInterface* window) {
  if (!CanRunLiveFolders(window)) return;
  ChromeLiveProfile profile(window->GetProfile());
  ChromeLiveFolders::Get().engine().Refresh(profile);
}

void TickLiveFolders(BrowserWindowInterface* window) {
  if (!CanRunLiveFolders(window)) return;
  ChromeLiveProfile profile(window->GetProfile());
  ChromeLiveFolders::Get().engine().Tick(profile);
}

void LiveProgramsSwitchChanged() { ChromeLiveFolders::Get().engine().SwitchChanged(); }

void RefreshLiveFolderNow(BrowserWindowInterface* window, const std::string& folder_id) {
  if (!CanRunLiveFolders(window)) return;
  ChromeLiveProfile profile(window->GetProfile());
  ChromeLiveFolders::Get().engine().RefreshNow(profile, folder_id);
}

void MakeLiveScriptFolder(BrowserWindowInterface* window, const std::string& entry_id) {
  if (!CanRunLiveFolders(window)) return;
  ChromeLiveProfile profile(window->GetProfile());
  ChromeLiveFolders::Get().engine().MakeScriptFolder(profile, entry_id);
}

LiveFolderNotice NoticeForLiveFolder(BrowserWindowInterface* window, const std::string& folder_id) {
  if (!window) return LiveFolderNotice();
  ChromeLiveProfile profile(window->GetProfile());
  return ChromeLiveFolders::Get().engine().Notice(profile, folder_id);
}

void FillLiveFolders(BrowserWindowInterface* window) {
  if (!CanRunLiveFolders(window) || !CanUseSpaces(window)) return;
  ChromeLiveProfile profile(window->GetProfile());
  ChromeLiveWindow filled(window);
  ChromeLiveFolders::Get().engine().Fill(profile, filled);
}

}  // namespace crescent
