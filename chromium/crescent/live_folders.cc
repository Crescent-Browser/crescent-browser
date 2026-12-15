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
#include "base/i18n/time_formatting.h"
#include "base/json/values_util.h"
#include "base/logging.h"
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
#include "content/public/browser/invalidate_type.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/storage_partition.h"
#include "content/public/browser/web_contents.h"
#include "crescent/browser_import.h"
#include "crescent/folder_registry.h"
#include "crescent/link_file_routes.h"
#include "crescent/live_feed.h"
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

// The refresh bookkeeping of each folder, shared by every window of a Profile, is live_script_state.h (LiveRunState): when it is due, how many tries failed in a row, and the
// words of the last failure. A feed that could not be read (offline, slow, not a feed) is tried again sooner than the regular interval: 5, 10, then 20 minutes, then every
// 30 (config::LiveRetrySeconds, which never waits longer than the folder's own interval).

std::vector<BrowserWindowInterface*> ProfileWindows(Profile* profile) {
  std::vector<BrowserWindowInterface*> windows;
  for (auto* browser : GetAllBrowserWindowInterfaces())
    if (browser->GetProfile() == profile && browser->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
        CanUseSpaces(browser)) {
      windows.push_back(browser);
    }
  return windows;
}

void Finish(const std::string& folder, base::TimeDelta every, bool ok = true, const std::string& failure = std::string()) {
  EndLiveRun(folder, ok, base::TimeTicks::Now(), every, base::Time::Now(), failure);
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

// The pins of the Profile that sit in the folder and are the person's own: pins the folder did not make (not one of its stored items). The addresses an item of the program
// is not added for: the person has the page there already.
std::set<std::string> OwnAddressesIn(Profile* profile, const std::string& folder_id, const std::vector<config::LiveStoredItem>& stored) {
  std::set<std::string> own;
  std::set<std::string> made;
  for (const config::LiveStoredItem& item : stored) made.insert(item.identity);
  const std::optional<std::vector<RetainedPin>> kept = RetainedProfilePins(profile);
  if (!kept) return own;
  for (const RetainedPin& pin : *kept) {
    if (pin.folder != folder_id || made.contains(pin.identity)) continue;
    const GURL url(pin.url);
    if (url.is_valid()) own.insert(url.spec());
  }
  return own;
}

// An item that is not open yet follows the program's latest title; one the person has opened shows the page's own. "Not open yet" is "unloaded" (crescent_stash.h): the
// pin shows the title it was made with.
void RetitleUnopened(Profile* profile, const std::vector<config::LiveStoredItem>& retitled) {
  std::map<std::string, const config::LiveStoredItem*> by_identity;
  for (const config::LiveStoredItem& item : retitled) by_identity.emplace(item.identity, &item);
  std::set<std::string> done;
  for (auto* browser : ProfileWindows(profile)) {
    for (auto* tab : *browser->GetTabStripModel()) {
      content::WebContents* contents = tab->GetContents();
      const std::string identity = TabArchiveIdentity(contents);
      const auto found = by_identity.find(identity);
      if (found == by_identity.end() || !IsStashed(contents)) continue;
      if (content::NavigationEntry* entry = contents->GetController().GetVisibleEntry()) {
        entry->SetTitle(base::UTF8ToUTF16(found->second->title));
        contents->NotifyNavigationStateChanged(content::INVALIDATE_TYPE_TITLE);
        done.insert(identity);
      }
    }
  }
  for (const std::string& identity : done) UpdateRetainedPinTitle(profile, identity, by_identity.at(identity)->title);
}

// Brings the folder's pins in line with the answer in every window of the Profile: new items become unloaded pins, items that left the list close. The user's own pins stay.
// An answer is a feed's items (their addresses as the feed wrote them) or a program's (LiveItemsToShow). For a script folder an item whose address is one of the person's own
// pins in the folder is not added, and an item that is not open yet follows the program's latest title; a feed folder does neither.
void ApplyAnswer(Window window, std::string folder_id, std::string feed_title, std::vector<config::LiveItem> items) {
  if (!window) return;
  Profile* profile = window->GetProfile();
  auto* prefs = profile->GetPrefs();
  if (!HasWritableSidebarFolders(prefs)) return;
  auto folders = prefs->GetDict(kSidebarFoldersPref).Clone();
  const auto& registry = prefs->GetDict(kWorkspaceRegistryPref);
  const auto* record = FindSidebarFolder(folders, folder_id);
  if (!record || (!record->FindString(kLiveFeedKey) && !record->FindString(kLiveScriptKey))) return;
  const bool script = record->FindString(kLiveScriptKey) != nullptr;
  const std::string folder_name = *record->FindString("name");
  const std::vector<config::LiveStoredItem> stored = LiveStoredItemsOf(*record);
  std::set<std::string> previous;
  for (const config::LiveStoredItem& item : stored) previous.insert(item.identity);
  // An item already stored keeps its identity whatever the folder's id is now: Delete Space with Move gives a Live Folder a new id in the receiving Space, and an identity derived from the new id
  // would close every pin and make them again (and bring back an item the person closed). A new item's identity is made from the folder and the address.
  const std::set<std::string> own = script ? OwnAddressesIn(profile, folder_id, stored) : std::set<std::string>();
  const auto identity_for = [&folder_id](const std::string& url) { return ImportUUID("live-folder/" + folder_id + "/" + url); };
  const std::optional<LiveApplied> applied = ApplyLiveItems(folders, folder_id, items, own, base::Time::Now(), identity_for);
  if (!applied) return;
  const config::LivePlan& plan = applied->plan;
  // Items that left the list close in every window. The Profile stops keeping their pins whether or not a window holds one (window_pins.h): a window may hold only some of the folder's items.
  std::set<std::string> current_ids;
  for (const config::LiveStoredItem& item : plan.items) current_ids.insert(item.identity);
  for (const std::string& identity : plan.removed) ForgetRetainedPin(profile, identity);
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
    if (tab->IsPinned()) ForgetPinWhenClosed(contents.get());  // also while its page asks whether to leave (window_pins.h)
    model->CloseWebContentsAt(index, TabCloseTypes::CLOSE_NONE);
  }
  // A new Live Folder takes the feed's name.
  if (folder_name == kPlaceholderName && !script) {
    if (const auto name = NormalizeSpaceName(base::UTF8ToUTF16(std::string(base::TruncateUTF8ToByteSize(feed_title, 200))))) {
      auto renamed = folders.Clone();
      if (RenameSidebarFolder(renamed, registry, folder_id, *name)) folders = std::move(renamed);
    }
  }
  if (!IsValidSidebarFolders(folders, registry)) return;
  prefs->SetDict(kSidebarFoldersPref, std::move(folders));
  if (script) RetitleUnopened(profile, plan.retitled);
  // Only items new to the list are added: one the user closed stays closed.
  std::vector<SpaceTabSpec> added;
  for (const config::LiveStoredItem& item : plan.added) {
    SpaceTabSpec spec;
    spec.identity = item.identity;
    spec.url = item.url;
    spec.title = item.title;
    spec.folder = folder_id;
    spec.pinned = true;
    added.push_back(std::move(spec));
  }
  for (auto* browser : ProfileWindows(profile)) FillWindow(browser, applied->space_id, added);
}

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

void Fetched(Window window, std::string folder, std::unique_ptr<network::SimpleURLLoader> loader,
             std::optional<std::string> body) {
  if (!body || !window) {
    Finish(folder, kRefreshInterval, /*ok=*/false);
    return;
  }
  data_decoder::DataDecoder::ParseXmlIsolated(
      *body, data_decoder::mojom::XmlParser::WhitespaceBehavior::kIgnore,
      base::BindOnce(
          [](Window window, std::string folder, data_decoder::DataDecoder::ValueOrError result) {
            if (!result.has_value()) {
              Finish(folder, kRefreshInterval, /*ok=*/false);
              return;
            }
            auto feed = ReadFeed(*result, kMaxItems);
            if (!feed) {  // Some other XML reply: the folder keeps its items and tries again.
              Finish(folder, kRefreshInterval, /*ok=*/false);
              return;
            }
            Finish(folder, kRefreshInterval);
            ApplyAnswer(window, folder, std::move(feed->title), FeedItemsToShow(feed->items));
          },
          window, folder));
}

void RefreshFolder(BrowserWindowInterface* window, const std::string& folder, const GURL& feed, bool force) {
  if (!BeginLiveRun(folder, force, base::TimeTicks::Now(), kRefreshInterval)) return;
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

// ---- Folders that a program fills (live-folders.toml) ----

// The folder's name as the person sees it, and when it last took an answer (null: never).
struct FolderFacts {
  std::string name;
  base::Time updated;
};
FolderFacts FactsOf(Profile* profile, const std::string& folder_id) {
  FolderFacts facts;
  if (const base::DictValue* record = FindSidebarFolder(profile->GetPrefs()->GetDict(kSidebarFoldersPref), folder_id)) {
    if (const std::string* name = record->FindString("name")) facts.name = *name;
    if (const base::Value* updated = record->Find(kLiveUpdatedKey)) facts.updated = base::ValueToTime(*updated).value_or(base::Time());
  }
  return facts;
}

std::string ProfileNameOf(Profile* profile) { return LinkRouteProfileName(profile); }

// What config-status.json says of this Profile's script folders, and of the entries that have no folder and say why: one item for each entry that is for the Profile.
std::vector<config::LiveFolderStatus> StatusesOf(Profile* profile) {
  std::vector<config::LiveFolderStatus> out;
  auto* prefs = profile->GetPrefs();
  const config::LiveFoldersResolved& resolved = LiveFolderFileEntries::Get().resolved();
  const std::string profile_name = ProfileNameOf(profile);
  base::DictValue probe = prefs->GetDict(kSidebarFoldersPref).Clone();
  const LiveFoldersEnsured missing = EnsureLiveScriptFolders(resolved.entries, profile_name, prefs->GetList(kLiveScriptDismissedPref), prefs->GetDict(kWorkspaceRegistryPref), probe, nullptr);
  const auto iso = [](base::Time time) { return time.is_null() ? std::string() : base::TimeFormatAsIso8601(time); };
  const auto fill = [&](const std::string& id, const std::string& folder_id, const base::DictValue* record) {
    config::LiveFolderStatus status;
    status.id = id;
    status.profile = profile_name;
    if (record) {
      const LiveRunState* state = FindLiveRunState(folder_id);
      if (state) {
        status.last_run = iso(state->ran);
        status.last_ok = iso(state->ok);
        status.skipped = state->skipped;
      }
      if (const base::Value* updated = record->Find(kLiveUpdatedKey); updated && status.last_ok.empty()) status.last_ok = iso(base::ValueToTime(*updated).value_or(base::Time()));
      status.items = static_cast<int>(LiveStoredItemsOf(*record).size());
      status.problem = LiveNotUpdatingText(*record, resolved.Find(id), profile_name);
      if (const std::string prefix = "Not updating: "; status.problem.starts_with(prefix)) status.problem.erase(0, prefix.size());
    }
    return status;
  };
  const base::DictValue& folders = prefs->GetDict(kSidebarFoldersPref);
  std::set<std::string> listed;
  if (const base::ListValue* list = folders.FindList("folders")) {
    for (const base::Value& value : *list) {
      const base::DictValue* record = value.GetIfDict();
      const std::string* script = record ? LiveScriptIdOf(*record) : nullptr;
      const std::string* folder = record ? record->FindString("id") : nullptr;
      if (!script || !folder || !listed.insert(*script).second) continue;
      out.push_back(fill(*script, *folder, record));
    }
  }
  for (const auto& [id, problem] : missing.problems) {
    if (listed.contains(id)) continue;
    config::LiveFolderStatus status = fill(id, std::string(), nullptr);
    status.problem = problem.starts_with("live." + id + ": ") ? problem.substr(("live." + id + ": ").size()) : problem;
    out.push_back(std::move(status));
  }
  return out;
}

void PublishStatuses(Profile* profile) {
  LiveFolderFileEntries::Get().ReportFolders(profile->GetPath().AsUTF8Unsafe(), StatusesOf(profile));
}

// Makes the folders of the file's entries that this Profile lacks. True when one was made.
bool MakeMissingFolders(BrowserWindowInterface* window) {
  Profile* profile = window->GetProfile();
  auto* prefs = profile->GetPrefs();
  if (!HasWritableSidebarFolders(prefs)) return false;
  const auto& registry = prefs->GetDict(kWorkspaceRegistryPref);
  if (registry.empty()) return false;
  auto folders = prefs->GetDict(kSidebarFoldersPref).Clone();
  bool changed = false;
  const LiveFoldersEnsured ensured = EnsureLiveScriptFolders(LiveFolderFileEntries::Get().resolved().entries, ProfileNameOf(profile), prefs->GetList(kLiveScriptDismissedPref),
                                                             registry, folders, &changed);
  for (const auto& problem : ensured.problems) LOG(WARNING) << "Crescent live folders: " << problem.second;
  if (!changed || !IsValidSidebarFolders(folders, registry)) return false;
  prefs->SetDict(kSidebarFoldersPref, std::move(folders));
  RefreshSpaces(window, false);
  return true;
}

void ScriptRan(Window window, std::string folder_id, std::string entry_id, std::string program, base::TimeDelta every, size_t max_items, ScriptResult result) {
  LiveFolderFileEntries::Get().NoteProgramPath(entry_id, result.resolved);
  if (!window) {  // Nobody to give the answer to: the next window that is there asks again.
    AbandonLiveRun(folder_id);
    return;
  }
  Profile* profile = window->GetProfile();
  const LiveFolderNotice before = NoticeForLiveFolder(window.get(), folder_id);
  const FolderFacts facts = FactsOf(profile, folder_id);
  const LiveTaken taken = TakeLiveRun(folder_id, facts.name, facts.updated, program, max_items, every, base::TimeTicks::Now(), base::Time::Now(), result, &LiveClockText);
  if (taken.ok) {
    ApplyAnswer(window, folder_id, std::string(), taken.shown);
  } else {
    LOG(WARNING) << "Crescent live folders: " << taken.words;
  }
  PublishStatuses(profile);
  // The header says what the last run came to (the mark and its words): drawn again when that is not what it said before.
  const LiveFolderNotice after = NoticeForLiveFolder(window.get(), folder_id);
  if (before.mark != after.mark || before.tooltip != after.tooltip) RefreshSpaces(window.get(), false);
}

// Starts the program of `entry` for the folder, when the folder is due (or `force`). One run serves every window of the Profile (BeginLiveRun is shared).
void RunScriptFolder(BrowserWindowInterface* window, const std::string& folder_id, const config::LiveFolderEntry& entry, bool force) {
  if (entry.inert || entry.argv.empty()) return;
  const base::FilePath declared_in = LiveFolderFileEntries::Get().DeclaringFile();
  if (declared_in.empty()) return;
  const base::TimeDelta every = base::Seconds(entry.every_seconds);
  if (!BeginLiveRun(folder_id, force, base::TimeTicks::Now(), every)) return;
  ScriptRequest request;
  request.kind = ScriptKind::kLiveFolder;
  request.id = entry.id;
  request.declared_in = declared_in;
  request.argv = entry.argv;
  ScriptRunner::Get().Run(std::move(request), base::BindOnce(&ScriptRan, window->GetWeakPtr(), folder_id, entry.id, entry.argv.front(), every, entry.max_items));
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

namespace {

bool CanRunLiveFolders(BrowserWindowInterface* window) {
  return window && window->GetType() == BrowserWindowInterface::TYPE_NORMAL && !window->GetProfile()->IsOffTheRecord();
}

}  // namespace

void RefreshLiveFolders(BrowserWindowInterface* window) {
  if (!CanRunLiveFolders(window)) return;
  Profile* profile = window->GetProfile();
  MakeMissingFolders(window);
  struct Due {
    std::string folder;
    std::optional<GURL> feed;
    std::optional<config::LiveFolderEntry> entry;
  };
  std::vector<Due> due;
  const std::string profile_name = ProfileNameOf(profile);
  if (const auto* list = profile->GetPrefs()->GetDict(kSidebarFoldersPref).FindList("folders")) {
    for (const auto& value : *list) {
      const auto& folder = value.GetDict();
      const auto* id = folder.FindString("id");
      if (!id) continue;
      Due next;
      next.folder = *id;
      if (const auto* feed = folder.FindString(kLiveFeedKey)) {
        if (!IsFeedAddress(GURL(*feed))) continue;
        next.feed = GURL(*feed);
      } else if (const std::string* script = LiveScriptIdOf(folder)) {
        const config::LiveFolderEntry* entry = LiveFolderFileEntries::Get().Find(*script);
        if (!entry || !LiveEntryIsForProfile(*entry, profile_name)) continue;  // not updating: the folder's tooltip says why
        next.entry = *entry;
      } else {
        continue;
      }
      due.push_back(std::move(next));
    }
  }
  // Nothing below changes the folders before every one has been looked at: a run's answer comes later.
  for (const Due& next : due) {
    if (next.feed) {
      RefreshFolder(window, next.folder, *next.feed, /*force=*/false);
    } else {
      RunScriptFolder(window, next.folder, *next.entry, /*force=*/false);
    }
  }
  PublishStatuses(profile);
  LiveFolderFileEntries::Get().DeclarePrograms();
}

void RefreshLiveFolderNow(BrowserWindowInterface* window, const std::string& folder_id) {
  if (!CanRunLiveFolders(window)) return;
  Profile* profile = window->GetProfile();
  const base::DictValue* record = FindSidebarFolder(profile->GetPrefs()->GetDict(kSidebarFoldersPref), folder_id);
  if (!record) return;
  if (const std::string* feed = record->FindString(kLiveFeedKey)) {
    if (IsFeedAddress(GURL(*feed))) RefreshFolder(window, folder_id, GURL(*feed), /*force=*/true);
    return;
  }
  const std::string* script = LiveScriptIdOf(*record);
  if (!script) return;
  const config::LiveFolderEntry* entry = LiveFolderFileEntries::Get().Find(*script);
  if (entry && LiveEntryIsForProfile(*entry, ProfileNameOf(profile))) RunScriptFolder(window, folder_id, *entry, /*force=*/true);
}

void MakeLiveScriptFolder(BrowserWindowInterface* window, const std::string& entry_id) {
  if (!CanRunLiveFolders(window)) return;
  auto* prefs = window->GetProfile()->GetPrefs();
  base::ListValue dismissed = prefs->GetList(kLiveScriptDismissedPref).Clone();
  if (UndismissLiveScript(dismissed, entry_id)) prefs->SetList(kLiveScriptDismissedPref, std::move(dismissed));
  if (MakeMissingFolders(window)) RefreshLiveFolders(window);  // the new folder is due at once
}

LiveFolderNotice NoticeForLiveFolder(BrowserWindowInterface* window, const std::string& folder_id) {
  LiveFolderNotice out;
  if (!window) return out;
  Profile* profile = window->GetProfile();
  const base::DictValue* record = FindSidebarFolder(profile->GetPrefs()->GetDict(kSidebarFoldersPref), folder_id);
  const std::string* script = record ? LiveScriptIdOf(*record) : nullptr;
  if (!script) return out;
  const LiveNotice notice = NoticeOfLiveFolder(*record, LiveFolderFileEntries::Get().Find(*script), ProfileNameOf(profile), FindLiveRunState(folder_id));
  out.mark = notice.mark;
  out.tooltip = base::UTF8ToUTF16(notice.tooltip);
  return out;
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
    const auto& folder = value.GetDict();
    const auto* space = folder.FindString("space_id");
    if ((!folder.FindString(kLiveFeedKey) && !folder.FindString(kLiveScriptKey)) || !space || !HasSpaceID(registry, *space)) continue;
    // A window restored with some of the items keeps the user's closures.
    const auto items = StoredItems(folder);
    std::set<std::string> ids;
    for (const auto& item : items) ids.insert(item.identity);
    bool has_any = false;
    for (auto* tab : *window->GetTabStripModel())
      if (ids.contains(TabArchiveIdentity(tab->GetContents()))) { has_any = true; break; }
    if (!has_any) FillWindow(window, *space, items);
  }
}

}  // namespace crescent
