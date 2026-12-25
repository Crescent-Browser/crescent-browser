// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/live_folders.h"

#include <algorithm>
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
#include "base/task/single_thread_task_runner.h"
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
#include "crescent/last_tab_navigation.h"
#include "crescent/link_file_routes.h"
#include "crescent/live_feed.h"
#include "crescent/live_folder_engine.h"
#include "crescent/live_folder_file_entries.h"
#include "crescent/live_row_policy.h"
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

  std::vector<LiveTab> Tabs() override {
    std::vector<LiveTab> tabs;
    listed_.clear();
    if (!window_) return tabs;
    for (auto* tab : *window_->GetTabStripModel()) {
      content::WebContents* contents = tab->GetContents();
      // A Favorite is shown in the sidebar's grid, not in the folder it was made in.
      tabs.push_back({TabArchiveIdentity(contents), IsFavorite(contents) ? std::string() : TabFolder(contents), tab->IsPinned(), IsStashed(contents)});
      listed_.push_back(contents->GetWeakPtr());
    }
    return tabs;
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

  void ClosePin(size_t index) override {
    content::WebContents* contents = Listed(index);
    auto* tab = contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
    if (!tab || !tab->GetBrowserWindowInterface()) return;
    auto* model = tab->GetBrowserWindowInterface()->GetTabStripModel();
    const int at = model->GetIndexOfWebContents(contents);
    if (at == TabStripModel::kNoTab) return;
    ForgetPinWhenClosed(contents, removals::Why::kPersonDeleted);  // an item that left its feed is deleted here, and so everywhere; also while its page asks whether to leave (window_pins.h)
    model->CloseWebContentsAt(at, TabCloseTypes::CLOSE_NONE);
  }

  // "Not open yet" is "unloaded" (crescent_stash.h): the pin shows the title it was made with. One the person has opened shows the page's own.
  bool RetitleUnopened(size_t index, const std::string& title) override {
    content::WebContents* contents = Listed(index);
    if (!contents || !IsStashed(contents)) return false;
    content::NavigationEntry* entry = contents->GetController().GetVisibleEntry();
    if (!entry) return false;
    entry->SetTitle(base::UTF8ToUTF16(title));
    contents->NotifyNavigationStateChanged(content::INVALIDATE_TYPE_TITLE);
    return true;
  }

  std::string MakeOwnPin(size_t index) override {
    content::WebContents* contents = Listed(index);
    auto* tab = contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
    if (!tab || !tab->IsPinned() || tab->GetBrowserWindowInterface() != window_.get()) return std::string();
    RenewIdentity(contents);
    PlaceAtEndOfOwnPins(tab);
    // As a pin made where the tab is: every other window is given it.
    NotifyPinChanged(contents, PinChangeKind::kPinnedHere);
    return TabArchiveIdentity(contents);
  }

  void LetGoOfCopy(size_t index, bool keep_page) override {
    content::WebContents* contents = Listed(index);
    auto* tab = contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
    if (tab && tab->GetBrowserWindowInterface() == window_.get()) LetGoOfPinCopy(contents, keep_page);
  }

  void MakeRoomFor(const std::vector<size_t>& closing) override {
    std::vector<tabs::TabInterface*> leaving;
    for (size_t index : closing) {
      content::WebContents* contents = Listed(index);
      auto* tab = contents ? tabs::TabInterface::MaybeGetFromContents(contents) : nullptr;
      if (tab && window_ && tab->GetBrowserWindowInterface() == window_.get()) leaving.push_back(tab);
    }
    if (leaving.empty()) return;
    if (static_cast<int>(leaving.size()) >= window_->GetTabStripModel()->count()) ShowBlankAfterTabClose(window_.get());
    else EnsureSpaceSurvivor(window_.get(), leaving);
  }

  void Redraw() override {
    if (window_) RefreshSpaces(window_.get(), false);
  }

 private:
  content::WebContents* Listed(size_t index) const { return index < listed_.size() ? listed_[index].get() : nullptr; }

  Window window_;
  std::vector<base::WeakPtr<content::WebContents>> listed_;  // the pages Tabs() last gave, in its order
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

  std::vector<LiveKeptPin> KeptPins() override {
    FlushPinSync();  // a pin moved a moment ago is where it was moved to
    std::vector<LiveKeptPin> pins;
    const std::optional<std::vector<RetainedPin>> kept = RetainedProfilePins(profile_);
    if (!kept) return pins;
    for (const RetainedPin& pin : *kept) pins.push_back({pin.identity, pin.url, pin.favorite ? std::string() : pin.folder});
    return pins;
  }

  void ForgetPin(const std::string& identity) override { ForgetRetainedPin(profile_, identity, removals::Why::kPersonDeleted); }
  void DropPin(const std::string& identity) override {
    ForgetRetainedPin(profile_, identity, removals::Why::kPersonDeleted);  // (made again as the person's own under a new id: the old id is deleted)
    NotifyPinGone(profile_, identity);
  }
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
  void CancelProgramUnlessStarted(uint64_t run) override { ScriptRunner::Get().CancelUnlessStarted(run); }
  std::string ProgramsRefusal() override { return ScriptRunner::Get().StartRefusal(); }
  base::FilePath DeclaringFile(const std::string& file) override { return LiveFolderFileEntries::Get().DeclaringFile(file); }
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

// Posted: the first look comes from the first window's setup, and the engine's refresh must not run in the middle of it.
void LiveProgramsSwitchChanged() {
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce([] { ChromeLiveFolders::Get().engine().SwitchChanged(); }));
}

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

bool IsLiveRow(tabs::TabInterface* tab) {
  if (!tab || !tab->IsPinned() || tab->IsSplit()) return false;
  BrowserWindowInterface* window = tab->GetBrowserWindowInterface();
  content::WebContents* contents = tab->GetContents();
  if (!window || !contents || IsFavorite(contents)) return false;
  const std::string folder = TabFolder(contents);
  if (folder.empty()) return false;
  const std::vector<std::string> rows = LiveRowsOfFolder(window->GetProfile()->GetPrefs()->GetDict(kSidebarFoldersPref), folder);
  return std::ranges::find(rows, TabArchiveIdentity(contents)) != rows.end();
}

bool LiveRowRefuses(tabs::TabInterface* tab, PinCommand command) {
  return LiveRowCommand(command) == LiveRowResult::kNothing && IsLiveRow(tab);
}

bool KeepLiveRowAsPin(tabs::TabInterface* tab) {
  if (!IsLiveRow(tab)) return false;
  BrowserWindowInterface* browser = tab->GetBrowserWindowInterface();
  if (!CanRunLiveFolders(browser)) return false;
  const int index = browser->GetTabStripModel()->GetIndexOfTab(tab);
  if (index == TabStripModel::kNoTab) return false;
  ChromeLiveProfile profile(browser->GetProfile());
  ChromeLiveWindow window(browser);
  window.Tabs();  // the engine names the tab by its place in this list, the strip's order
  return ChromeLiveFolders::Get().engine().KeepAsPin(profile, window, static_cast<size_t>(index));
}

bool RemoveLiveRow(tabs::TabInterface* tab) {
  if (!IsLiveRow(tab)) return false;
  BrowserWindowInterface* browser = tab->GetBrowserWindowInterface();
  if (!CanRunLiveFolders(browser)) return false;
  const std::string folder = TabFolder(tab->GetContents());
  const std::string identity = TabArchiveIdentity(tab->GetContents());
  ChromeLiveProfile profile(browser->GetProfile());
  return ChromeLiveFolders::Get().engine().RemoveRow(profile, folder, identity);
}

bool KeepActiveLiveRowAsPin(BrowserWindowInterface* browser) {
  tabs::TabInterface* tab = browser ? browser->GetTabStripModel()->GetActiveTab() : nullptr;
  if (!IsLiveRow(tab)) return false;
  const bool kept = KeepLiveRowAsPin(tab);
  // A ⌘-selection may hold Today tabs beside the row: the command still pins those.
  std::vector<bool> pinned;
  for (auto* each : *browser->GetTabStripModel()) {
    if (each->IsSelected()) pinned.push_back(each->IsPinned());
  }
  const bool goes_on = PinCommandGoesOn(pinned);
  // Pinning the rest gives its own feedback (TabStripModel's).
  if (kept && !goes_on) PlayInteractionFeedback(browser->GetProfile(), false);
  return !goes_on;
}

void FillLiveFolders(BrowserWindowInterface* window) {
  if (!CanRunLiveFolders(window) || !CanUseSpaces(window)) return;
  ChromeLiveProfile profile(window->GetProfile());
  ChromeLiveWindow filled(window);
  ChromeLiveFolders::Get().engine().Fill(profile, filled);
}

}  // namespace crescent
