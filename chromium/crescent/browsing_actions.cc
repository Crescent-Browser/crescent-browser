// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/browsing_actions.h"

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <utility>

#include "base/memory/weak_ptr.h"
#include "base/strings/utf_string_conversions.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/prefs/pref_service.h"
#include "components/split_tabs/split_tab_id.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/web_contents.h"
#include "crescent/browser_import.h"
#include "crescent/command_bar.h"
#include "crescent/folder_registry.h"
#include "crescent/imported_state.h"
#include "crescent/pin_state.h"
#include "crescent/url_display.h"
#include "crescent/window_pins.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_registry.h"
#include "ui/base/page_transition_types.h"
#include "url/gurl.h"

namespace crescent {

bool IsOpenNormalWindow(BrowserWindowInterface* browser) {
  return browser->GetType() == BrowserWindowInterface::TYPE_NORMAL && !browser->IsDeleteScheduled() && !browser->GetTabStripModel()->closing_all();
}

bool IsListedTab(tabs::TabInterface* tab) { return !IsSpaceFiller(tab) && !IsPinClosing(tab->GetContents()); }

bool IsLoadedTab(tabs::TabInterface* tab) {
  content::WebContents* const contents = tab->GetContents();
  return !IsStashed(contents) && !IsPinUnloaded(tab) && !contents->GetController().NeedsReload() && !contents->WasDiscarded();
}

std::string SplitOf(tabs::TabInterface* tab) {
  const auto split = tab->GetSplit();
  return split ? split->ToString() : std::string();
}

BrowsingPin::BrowsingPin() = default;
BrowsingPin::BrowsingPin(const BrowsingPin&) = default;
BrowsingPin& BrowsingPin::operator=(const BrowsingPin&) = default;
BrowsingPin::BrowsingPin(BrowsingPin&&) = default;
BrowsingPin& BrowsingPin::operator=(BrowsingPin&&) = default;
BrowsingPin::~BrowsingPin() = default;

BrowsingFolder::BrowsingFolder() = default;
BrowsingFolder::BrowsingFolder(const BrowsingFolder&) = default;
BrowsingFolder& BrowsingFolder::operator=(const BrowsingFolder&) = default;
BrowsingFolder::BrowsingFolder(BrowsingFolder&&) = default;
BrowsingFolder& BrowsingFolder::operator=(BrowsingFolder&&) = default;
BrowsingFolder::~BrowsingFolder() = default;

ProfileOrganization::ProfileOrganization() = default;
ProfileOrganization::ProfileOrganization(const ProfileOrganization&) = default;
ProfileOrganization& ProfileOrganization::operator=(const ProfileOrganization&) = default;
ProfileOrganization::ProfileOrganization(ProfileOrganization&&) = default;
ProfileOrganization& ProfileOrganization::operator=(ProfileOrganization&&) = default;
ProfileOrganization::~ProfileOrganization() = default;

namespace {

// The pins found, each once, and then in the order the sidebar places them.
struct FoundPins {
  FoundPins();
  FoundPins(const FoundPins&) = delete;
  FoundPins& operator=(const FoundPins&) = delete;
  ~FoundPins();

  void Add(BrowsingPin pin) {
    if (pin.id.empty()) return;
    const auto [at, added] = index.try_emplace(pin.id, all.size());
    if (added) {
      all.push_back(std::move(pin));
    } else if (pin.loaded) {
      all[at->second].loaded = true;
    }
  }
  // Puts the pin with this id, and the other panes of its split view, next in `ordered`.
  void Place(const std::string& id) {
    const auto at = index.find(id);
    if (at == index.end() || !placed.insert(id).second) return;
    ordered.push_back(all[at->second]);
    const std::string split = all[at->second].split;
    if (split.empty()) return;
    for (const BrowsingPin& pane : all) {
      if (pane.split == split && placed.insert(pane.id).second) ordered.push_back(pane);
    }
  }

  std::vector<BrowsingPin> all;
  std::map<std::string, size_t> index;
  std::set<std::string> placed;
  std::vector<BrowsingPin> ordered;
};
FoundPins::FoundPins() = default;
FoundPins::~FoundPins() = default;

}  // namespace

ProfileOrganization ReadProfileOrganization(Profile* profile, const std::vector<BrowserWindowInterface*>& windows, const std::vector<std::string>& spaces) {
  ProfileOrganization organization;
  const PrefService* const prefs = profile->GetPrefs();
  const base::DictValue& registry = prefs->GetDict(kWorkspaceRegistryPref);
  const std::vector<RetainedPin> kept = RetainedProfilePins(profile).value_or(std::vector<RetainedPin>());
  std::map<std::string, std::string> kept_titles;
  std::map<std::string, std::string> kept_urls;
  for (const RetainedPin& pin : kept) {
    kept_titles.emplace(pin.identity, pin.title);
    kept_urls.emplace(pin.identity, pin.url);
  }

  // The window with the most pins says their order.
  BrowserWindowInterface* reference = nullptr;
  int most = -1;
  for (BrowserWindowInterface* window : windows) {
    TabStripModel* const strip = window->GetTabStripModel();
    const int pinned = strip->IndexOfFirstNonPinnedTab();
    if (pinned > most) {
      most = pinned;
      reference = window;
    }
  }
  std::vector<BrowserWindowInterface*> ordered_windows = windows;
  std::ranges::stable_partition(ordered_windows, [reference](BrowserWindowInterface* window) { return window == reference; });

  FoundPins found;
  std::set<std::string> live;
  for (BrowserWindowInterface* window : ordered_windows) {
    for (tabs::TabInterface* tab : *window->GetTabStripModel()) {
      content::WebContents* const contents = tab->GetContents();
      const std::string identity = TabArchiveIdentity(contents);
      live.insert(identity);
      if (!tab->IsPinned() || !IsListedTab(tab)) continue;
      BrowsingPin pin;
      pin.id = identity;
      pin.favorite = IsFavorite(contents);
      if (!pin.favorite) {
        pin.space = SpaceForTab(window, tab);
        pin.folder = TabFolder(contents);
      }
      pin.split = SplitOf(tab);
      const GURL saved = SavedURL(contents);
      pin.url = DisplaySpec(saved.is_valid() ? saved : contents->GetVisibleURL());
      // A pin that has gone elsewhere shows another page's title: its own is the one the Profile keeps.
      if (saved.is_valid() && !IsStashed(contents) && contents->GetLastCommittedURL() != saved) {
        const auto title = kept_titles.find(identity);
        if (title != kept_titles.end()) pin.title = title->second;
      } else {
        pin.title = base::UTF16ToUTF8(contents->GetTitle());
      }
      pin.name = base::UTF16ToUTF8(PinName(contents));
      if (saved.is_valid()) {
        pin.saved_url = DisplaySpec(saved);
        const auto at = kept_urls.find(identity);
        if (at != kept_urls.end() && at->second == saved.spec()) pin.saved_title = kept_titles[identity];
      }
      pin.loaded = IsLoadedTab(tab);
      found.Add(std::move(pin));
    }
  }
  // A pin the Profile keeps that no window holds.
  for (const RetainedPin& retained : kept) {
    BrowsingPin pin;
    pin.id = retained.identity;
    pin.favorite = retained.favorite;
    if (!pin.favorite) {
      pin.space = ResolveSpaceID(registry, retained.space);
      pin.folder = retained.folder;
    }
    pin.split = retained.split;
    pin.url = DisplaySpec(GURL(retained.url));
    pin.title = retained.title;
    pin.saved_url = pin.url;
    pin.saved_title = retained.title;
    pin.name = base::UTF16ToUTF8(retained.name);
    found.Add(std::move(pin));
  }
  // A pin an import brought that no window has made yet (space_menu.cc, AllPendingPins).
  const base::DictValue& library = prefs->GetDict(kImportedLibraryPref);
  if (!library.empty() && IsValidImportedLibrary(library)) {
    auto imported_organization = BuildImportedOrganization(library);
    const SidebarFolderIndex index = IndexSidebarFolders(prefs->GetDict(kSidebarFoldersPref));
    std::erase_if(imported_organization.tab_folder, [&index](const auto& entry) { return !index.contains(entry.second); });
    for (const ImportedPin& imported : PendingImportedPins(library, imported_organization.tab_folder, live)) {
      BrowsingPin pin;
      pin.id = imported.id;
      pin.favorite = imported.favorite;
      if (!pin.favorite) {
        pin.space = imported.space_id;
        pin.folder = imported.folder_id;
      }
      pin.url = DisplaySpec(GURL(imported.url));
      pin.title = imported.title;
      pin.saved_url = pin.url;
      pin.saved_title = imported.title;
      pin.name = imported.custom_name;
      found.Add(std::move(pin));
    }
  }

  const base::DictValue& folders = prefs->GetDict(kSidebarFoldersPref);
  for (const std::string& space : spaces) {
    for (const SpaceOutlineRow& row : SpaceOutline(profile, reference, space)) {
      if (row.kind == SpaceOutlineRow::Kind::kFolder) {
        const base::DictValue* const record = FindSidebarFolder(folders, row.id);
        BrowsingFolder folder;
        folder.id = row.id;
        folder.name = base::UTF16ToUTF8(row.title);
        folder.space = space;
        folder.parent = row.list;
        folder.name_from_page = record && IsSidebarFolderNameFromFeed(*record);
        organization.folders.push_back(std::move(folder));
      } else {
        found.Place(row.id);
      }
    }
  }
  // What the sidebar's pinned rows leave out: the Favorites, sleeping pins and what no window holds.
  for (const BrowsingPin& pin : found.all) found.Place(pin.id);
  organization.pins = std::move(found.ordered);
  return organization;
}

content::WebContents* OpenScriptTab(BrowserWindowInterface* browser, const GURL& address, const std::string& space, bool new_window,
                                    bool activate,
                                    base::FunctionRef<void()> stays,
                                    base::WeakPtr<content::NavigationHandle>* navigation) {
  if (!address.is_valid() || !(address.SchemeIsHTTPOrHTTPS() || address.IsAboutBlank())) return nullptr;
  std::unique_ptr<content::WebContents> contents = content::WebContents::Create(content::WebContents::CreateParams(browser->GetProfile()));
  content::WebContents* const page = contents.get();
  if (CanUseSpaces(browser)) {
    const std::string in = space.empty() ? ActiveSpace(browser) : space;
    if (!in.empty()) SetTabSpace(page, in);
  }
  TabStripModel* const strip = browser->GetTabStripModel();
  strip->InsertWebContentsAt(strip->IndexOfFirstNonPinnedTab(), std::move(contents), new_window ? AddTabTypes::ADD_ACTIVE : AddTabTypes::ADD_NONE);
  content::NavigationController::LoadURLParams load(address);
  load.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
  const auto started = page->GetController().LoadURLWithParamsForResult(load);
  if (!started.has_value()) {
    strip->CloseWebContents(page, TabCloseTypes::CLOSE_NONE);
    return nullptr;
  }
  stays();
  if (!new_window && activate) strip->ActivateTabAt(strip->GetIndexOfWebContents(page));
  if (CanUseSpaces(browser)) RefreshSpaces(browser, new_window || activate);
  if (navigation) *navigation = started.value();
  return page;
}

std::vector<std::string> MoveScriptTabs(BrowserWindowInterface* browser,
                                        const std::vector<tabs::TabInterface*>& tabs,
                                        const std::string& space,
                                        const std::string& folder,
                                        bool pin,
                                        bool carry_now) {
  std::vector<std::string> done;
  std::vector<tabs::TabInterface*> shown;  // in the Space the window shows
  std::vector<std::string> elsewhere;
  std::map<std::string, base::WeakPtr<tabs::TabInterface>> moving;
  std::set<std::string> pinned_after;
  bool only_pins = true;  // of those shown
  for (tabs::TabInterface* tab : tabs) {
    const std::string id = TabArchiveIdentity(tab->GetContents());
    moving.emplace(id, tab->GetWeakPtr());
    if (pin || tab->IsPinned()) pinned_after.insert(id);
    if (CanMoveTabToSpace(tab)) {
      shown.push_back(tab);
      only_pins = only_pins && tab->IsPinned();
    } else {
      elsewhere.push_back(id);
    }
  }
  // Those in the Space the window shows move as one selection of the Move To panel: in the strip's order, and the window goes where they go, on the tab in
  // front when it is one of them, else on the first that is awake.
  if (!shown.empty()) {
    MoveTarget target;
    target.space = space;
    target.folder = folder;
    // Pins alone are "Pin at top level" or a folder; Today tabs without `pin` are "Keep in Today", with any pins beside them staying pins.
    target.pin = pin || only_pins;
    target.pins_too = !target.pin;
    MoveTabsTo(shown, target);
  }
  // The rest are in a Space the window does not show: moved as the Library's Spaces page moves a row, which leaves the window where it is.
  for (const std::string& id : elsewhere) {
    tabs::TabInterface* const tab = moving[id].get();
    if (!tab) continue;  // an earlier move closed it
    if (tab->IsPinned()) {
      if (SpaceForTab(browser, tab) != space) {
        MovePinToSpaceAt(browser, tab, space, folder, std::string(), false);
      } else {
        PlaceSpaceRow(browser, space, tab, std::string(), TabFolder(tab->GetContents()), folder, std::string(), false);
      }
    } else if (pin) {
      PinTodayTabAt(browser, tab, space, folder, std::string(), false);
    } else {
      MoveTabToTodayAt(browser, tab, space, nullptr, nullptr);
    }
  }
  // Carried to the other windows now, while the change is still the script's (copies of new pins past the first 25 follow a frame at a time, as its
  // own too). Where that moves a copy a window had in front, the pin sync shows another tab there.
  if (carry_now) FlushPinSync();
  for (const auto& [id, weak] : moving) {
    tabs::TabInterface* const tab = weak.get();
    const bool pinned = pinned_after.contains(id);
    if (tab && tab->IsPinned() == pinned && SpaceForTab(browser, tab) == space && (!pinned || TabFolder(tab->GetContents()) == folder)) done.push_back(id);
  }
  // Move To's "Recent", also for tabs that the panel would not have held.
  if (!done.empty()) RememberMoveFolder(browser, folder);
  return done;
}

}  // namespace crescent
