// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/live_folders.h"

#include <algorithm>
#include <map>
#include <optional>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/constrained_window/constrained_window_views.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/storage_partition.h"
#include "content/public/browser/web_contents.h"
#include "crescent/browser_import.h"
#include "crescent/folder_registry.h"
#include "crescent/live_feed.h"
#include "crescent/space_menu.h"
#include "crescent/space_row.h"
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

using Window = base::WeakPtr<BrowserWindowInterface>;

DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kFeedAddressField);

constexpr char kPlaceholderName[] = "Live Folder";
constexpr size_t kMaxFeedBytes = 2 * 1024 * 1024;
constexpr size_t kMaxItems = 25;
constexpr base::TimeDelta kRefreshInterval = base::Minutes(30);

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

// Per-folder refresh bookkeeping, shared by every window of a Profile.
struct FeedState {
  base::TimeTicks last;
  bool running = false;
  int failures = 0;
};
// A feed that could not be read (offline, slow, not a feed) is tried again
// sooner than the regular interval: 5, 10, then 20 minutes, then every 30.
constexpr base::TimeDelta kRetryDelay = base::Minutes(5);
std::map<std::string, FeedState>& Feeds() {
  static base::NoDestructor<std::map<std::string, FeedState>> feeds;
  return *feeds;
}

std::vector<BrowserWindowInterface*> ProfileWindows(Profile* profile) {
  std::vector<BrowserWindowInterface*> windows;
  for (auto* browser : GetAllBrowserWindowInterfaces())
    if (browser->GetProfile() == profile && browser->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
        CanUseSpaces(browser)) {
      windows.push_back(browser);
    }
  return windows;
}

void Finish(const std::string& folder, bool ok = true) {
  auto& state = Feeds()[folder];
  state.running = false;
  if (ok) {
    state.failures = 0;
    return;
  }
  const base::TimeDelta wait = std::min(kRetryDelay * (1 << std::min(state.failures, 3)), kRefreshInterval);
  ++state.failures;
  state.last = base::TimeTicks::Now() - kRefreshInterval + wait;
}

// The feed items a Live Folder stored: identity, address and title. (Early
// builds stored identities only; those items come back with the next fetch.)
std::vector<SpaceTabSpec> StoredItems(const base::DictValue& folder) {
  std::vector<SpaceTabSpec> items;
  const auto* list = folder.FindList(kLiveItemsKey);
  const auto* id = folder.FindString("id");
  if (!list || !id) return items;
  for (const auto& value : *list) {
    SpaceTabSpec spec;
    if (value.is_string()) {
      spec.identity = value.GetString();
    } else if (const auto* item = value.GetIfDict()) {
      const auto* identity = item->FindString("id");
      const auto* url = item->FindString("url");
      const auto* title = item->FindString("title");
      if (!identity || !url) continue;
      spec.identity = *identity;
      spec.url = *url;
      if (title) spec.title = *title;
    } else {
      continue;
    }
    spec.folder = *id;
    spec.pinned = true;
    items.push_back(std::move(spec));
  }
  return items;
}

// Gives `window` the folder's items it does not have yet. Every window of a
// Profile keeps its own unloaded copy of each Live Folder (the items come
// from the feed, not from the user), so a second window shows them too.
void FillWindow(BrowserWindowInterface* window, const std::string& space,
                const std::vector<SpaceTabSpec>& items) {
  std::set<std::string> present;
  for (auto* tab : *window->GetTabStripModel()) present.insert(TabArchiveIdentity(tab->GetContents()));
  std::vector<SpaceTabSpec> missing;
  for (const auto& item : items) {
    const GURL url(item.url);
    if (item.identity.empty() || present.contains(item.identity) || !url.is_valid() ||
        !url.SchemeIsHTTPOrHTTPS()) {
      continue;
    }
    missing.push_back(item);
  }
  AddUnloadedSpaceTabs(window, missing, space);
}

// Brings the folder's pins in line with the feed in every window of the
// Profile: new items become unloaded pins, items that left the feed close.
// The user's own pins stay.
void ApplyFeed(Window window, std::string folder_id, std::string feed_title, std::vector<FeedItem> items) {
  Finish(folder_id);
  if (!window) return;
  Profile* profile = window->GetProfile();
  auto* prefs = profile->GetPrefs();
  if (!HasWritableSidebarFolders(prefs)) return;
  auto folders = prefs->GetDict(kSidebarFoldersPref).Clone();
  const auto& registry = prefs->GetDict(kWorkspaceRegistryPref);
  const auto* record = FindSidebarFolder(folders, folder_id);
  if (!record || !record->FindString(kLiveFeedKey)) return;
  const std::string space = *record->FindString("space_id");
  std::set<std::string> previous;
  // An item already stored keeps its identity whatever the folder's id is now: Delete Space with Move gives a Live Folder a new id in the receiving Space, and an identity derived from the new id
  // would close every pin and make them again (and bring back an item the person closed).
  std::map<std::string, std::string> stored_identity;
  for (const auto& item : StoredItems(*record)) {
    previous.insert(item.identity);
    if (!item.url.empty()) stored_identity.emplace(item.url, item.identity);
  }

  std::vector<SpaceTabSpec> current;
  base::ListValue stored;
  std::set<std::string> current_ids;
  for (const auto& item : items) {
    const auto known = stored_identity.find(item.url);
    const std::string identity = known != stored_identity.end() ? known->second : ImportUUID("live-folder/" + folder_id + "/" + item.url);
    if (!current_ids.insert(identity).second) continue;
    SpaceTabSpec spec;
    spec.identity = identity;
    spec.url = item.url;
    spec.title = std::string(base::TruncateUTF8ToByteSize(item.title.empty() ? std::string(GURL(item.url).host()) : item.title, 300));
    spec.folder = folder_id;
    spec.pinned = true;
    stored.Append(base::DictValue().Set("id", spec.identity).Set("url", spec.url).Set("title", spec.title));
    current.push_back(std::move(spec));
  }
  // Items that left the feed close in every window. The Profile stops keeping their pins whether or not a window holds one (window_pins.h): a window may hold only some of the folder's items.
  for (const std::string& identity : previous)
    if (!current_ids.contains(identity)) ForgetRetainedPin(profile, identity, removals::Why::kPersonDeleted);  // (an item that left its feed: its page is deleted here, and so everywhere)
  std::vector<base::WeakPtr<content::WebContents>> stale;
  for (auto* browser : ProfileWindows(profile))
    for (auto* tab : *browser->GetTabStripModel()) {
      const auto identity = TabArchiveIdentity(tab->GetContents());
      if (previous.contains(identity) && !current_ids.contains(identity))
        stale.push_back(tab->GetContents()->GetWeakPtr());
    }
  for (const auto& contents : stale) {
    if (!contents) continue;
    auto* tab = tabs::TabInterface::MaybeGetFromContents(contents.get());
    if (!tab || !tab->GetBrowserWindowInterface()) continue;
    auto* model = tab->GetBrowserWindowInterface()->GetTabStripModel();
    const int index = model->GetIndexOfWebContents(contents.get());
    if (index == TabStripModel::kNoTab) continue;
    if (tab->IsPinned()) ForgetPinWhenClosed(contents.get(), removals::Why::kPersonDeleted);  // also while its page asks whether to leave (window_pins.h)
    model->CloseWebContentsAt(index, TabCloseTypes::CLOSE_NONE);
  }
  for (auto& value : *folders.FindList("folders")) {
    auto& folder = value.GetDict();
    if (*folder.FindString("id") != folder_id) continue;
    folder.Set(kLiveItemsKey, std::move(stored));
    break;
  }
  // A new Live Folder takes the feed's name.
  if (*record->FindString("name") == kPlaceholderName) {
    if (const auto name = NormalizeSpaceName(base::UTF8ToUTF16(std::string(base::TruncateUTF8ToByteSize(feed_title, 200))))) {
      auto renamed = folders.Clone();
      if (RenameSidebarFolder(renamed, registry, folder_id, *name)) folders = std::move(renamed);
    }
  }
  if (!IsValidSidebarFolders(folders, registry)) return;
  prefs->SetDict(kSidebarFoldersPref, std::move(folders));
  // Only items new to the feed are added: one the user closed stays closed.
  std::erase_if(current, [&](const SpaceTabSpec& spec) { return previous.contains(spec.identity); });
  for (auto* browser : ProfileWindows(profile)) FillWindow(browser, space, current);
}

void Fetched(Window window, std::string folder, std::unique_ptr<network::SimpleURLLoader> loader,
             std::optional<std::string> body) {
  if (!body || !window) {
    Finish(folder, /*ok=*/false);
    return;
  }
  data_decoder::DataDecoder::ParseXmlIsolated(
      *body, data_decoder::mojom::XmlParser::WhitespaceBehavior::kIgnore,
      base::BindOnce(
          [](Window window, std::string folder, data_decoder::DataDecoder::ValueOrError result) {
            if (!result.has_value()) {
              Finish(folder, /*ok=*/false);
              return;
            }
            auto feed = ReadFeed(*result, kMaxItems);
            if (!feed) {  // Some other XML reply: the folder keeps its items and tries again.
              Finish(folder, /*ok=*/false);
              return;
            }
            ApplyFeed(window, folder, std::move(feed->title), std::move(feed->items));
          },
          window, folder));
}

void RefreshFolder(BrowserWindowInterface* window, const std::string& folder, const GURL& feed, bool force) {
  auto& state = Feeds()[folder];
  if (state.running || (!force && !state.last.is_null() && base::TimeTicks::Now() - state.last < kRefreshInterval))
    return;
  state.running = true;
  state.last = base::TimeTicks::Now();
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = feed;
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  auto loader = network::SimpleURLLoader::Create(std::move(request), kTrafficAnnotation);
  loader->SetTimeoutDuration(base::Seconds(30));
  auto factory = window->GetProfile()->GetDefaultStoragePartition()->GetURLLoaderFactoryForBrowserProcess();
  auto* raw = loader.get();
  raw->DownloadToString(factory.get(),
                        base::BindOnce(&Fetched, window->GetWeakPtr(), folder, std::move(loader)),
                        kMaxFeedBytes);
}

bool IsFeedAddress(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || url.has_username() || url.has_password()) return false;
  // A real host: a domain name with a dot, an IP address, or localhost.
  const std::string host(url.host());
  return url.HostIsIPAddress() || host == "localhost" ||
         (host.find('.') != std::string::npos && host.find('%') == std::string::npos);
}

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
    if (!IsFeedAddress(feed)) return false;
    if (SpaceMoveUnderWay(SpaceRowProfileName(window_->GetProfile()->GetPath()), space_)) return false;  // (as a plain folder: CreateFolderDelegate)
    auto* prefs = window_->GetProfile()->GetPrefs();
    if (!HasWritableSidebarFolders(prefs)) return true;
    const auto& registry = prefs->GetDict(kWorkspaceRegistryPref);
    auto folders = prefs->GetDict(kSidebarFoldersPref).Clone();
    const auto id = CreateSidebarFolder(folders, registry, space_, base::UTF8ToUTF16(std::string(kPlaceholderName)));
    if (!id) return false;
    for (auto& value : *folders.FindList("folders")) {
      auto& folder = value.GetDict();
      if (*folder.FindString("id") != *id) continue;
      folder.Set(kLiveFeedKey, feed.spec());
      folder.Set(kLiveItemsKey, base::ListValue());
    }
    prefs->SetDict(kSidebarFoldersPref, std::move(folders));
    RefreshSpaces(window_.get(), false);
    RefreshFolder(window_.get(), *id, feed, /*force=*/true);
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
  if (!window || window->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      window->GetProfile()->IsOffTheRecord()) {
    return;
  }
  auto* prefs = window->GetProfile()->GetPrefs();
  const auto& folders = prefs->GetDict(kSidebarFoldersPref);
  const auto* list = folders.FindList("folders");
  if (!list) return;
  for (const auto& value : *list) {
    const auto* folder = SidebarFolderRecord(value);
    const auto* feed = folder ? folder->FindString(kLiveFeedKey) : nullptr;
    if (feed && IsFeedAddress(GURL(*feed))) RefreshFolder(window, *folder->FindString("id"), GURL(*feed), /*force=*/false);
  }
}

void FillLiveFolders(BrowserWindowInterface* window) {
  if (!window || window->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      window->GetProfile()->IsOffTheRecord() || !CanUseSpaces(window)) {
    return;
  }
  const auto& registry = window->GetProfile()->GetPrefs()->GetDict(kWorkspaceRegistryPref);
  const auto* list = window->GetProfile()->GetPrefs()->GetDict(kSidebarFoldersPref).FindList("folders");
  if (!list) return;
  for (const auto& value : *list) {
    const auto* folder = SidebarFolderRecord(value);
    if (!folder || !folder->FindString(kLiveFeedKey)) continue;
    const std::string& space = *folder->FindString("space_id");
    if (!HasSpaceID(registry, space)) continue;
    // A window restored with some of the items keeps the user's closures.
    const auto items = StoredItems(*folder);
    std::set<std::string> ids;
    for (const auto& item : items) ids.insert(item.identity);
    bool has_any = false;
    for (auto* tab : *window->GetTabStripModel())
      if (ids.contains(TabArchiveIdentity(tab->GetContents()))) { has_any = true; break; }
    if (!has_any) FillWindow(window, space, items);
  }
}

}  // namespace crescent
