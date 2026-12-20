// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/control_browser.h"

#include <limits.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/environment.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_group_model.h"
#include "chrome/browser/ui/tabs/tab_muted_utils.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "components/prefs/pref_service.h"
#include "components/sessions/core/session_id.h"
#include "components/split_tabs/split_tab_id.h"
#include "components/tab_groups/tab_group_id.h"
#include "components/tabs/public/tab_group.h"
#include "components/tabs/public/tab_interface.h"
#include "components/web_modal/web_contents_modal_dialog_manager.h"
#include "content/public/browser/browser_task_traits.h"
#include "content/public/browser/browser_thread.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/web_contents.h"
#include "crescent/browser_import.h"
#include "crescent/command_bar.h"
#include "crescent/config_service.h"
#include "crescent/control_prompt.h"
#include "crescent/control_service.h"
#include "crescent/folder_registry.h"
#include "crescent/imported_state.h"
#include "crescent/keep_loaded.h"
#include "crescent/pin_state.h"
#include "crescent/space_menu.h"
#include "crescent/split_close.h"
#include "crescent/url_display.h"
#include "crescent/window_pins.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_prefs.h"
#include "crescent/workspace_registry.h"
#include "native/core/control/run_dir.h"
#include "ui/base/base_window.h"
#include "ui/base/mojom/ui_base_types.mojom-shared.h"
#include "ui/base/page_transition_types.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_delegate.h"
#include "url/gurl.h"

#if BUILDFLAG(IS_MAC)
#include "base/apple/foundation_util.h"
#include "crescent/control_grants_keychain.h"
#include "crescent/control_window_mac.h"
#endif

namespace crescent {

namespace {

// A window a script may name or be asked in: a normal one that is not closing.
bool IsOpenNormalWindow(BrowserWindowInterface* browser) {
  return browser->GetType() == BrowserWindowInterface::TYPE_NORMAL && !browser->IsDeleteScheduled() && !browser->GetTabStripModel()->closing_all();
}

std::string DirOf(Profile* profile) { return profile->GetPath().BaseName().AsUTF8Unsafe(); }

std::string NumberOf(BrowserWindowInterface* browser) { return base::NumberToString(browser->GetSessionID().id()); }

// Whether the window has a dialog or a sheet of its own open: the prompt would wait behind it, unseen, and take its place when it goes, under a pointer
// that was about to click.
bool HasDialog(BrowserWindowInterface* browser) {
  if (content::WebContents* const contents = browser->GetTabStripModel()->GetActiveWebContents()) {
    const auto* const dialogs = web_modal::WebContentsModalDialogManager::FromWebContents(contents);
    if (dialogs && dialogs->IsDialogActive()) return true;
  }
  auto* const view = BrowserView::GetBrowserViewForBrowser(browser);
  views::Widget* const widget = view ? view->GetWidget() : nullptr;
  if (!widget) return false;
  for (views::Widget* owned : views::Widget::GetAllOwnedWidgets(widget->GetNativeView())) {
    if (!owned->IsClosed() && owned->widget_delegate() && owned->widget_delegate()->GetModalType() == ui::mojom::ModalType::kWindow) return true;
  }
#if BUILDFLAG(IS_MAC)
  // The system's own sheets, such as a file picker, are no widgets.
  if (HasAttachedSheet(widget->GetNativeWindow())) return true;
#endif
  return false;
}

// ---- What the read verbs list ----

// The rules of what is shown and to whom are native/core/control/listing.h's: this only says what the Profile holds. Every address goes through DisplaySpec, so
// that no user name or password leaves the browser.

bool IsLoadedTab(tabs::TabInterface* tab) {
  content::WebContents* const contents = tab->GetContents();
  return !IsStashed(contents) && !IsPinUnloaded(tab) && !contents->GetController().NeedsReload() && !contents->WasDiscarded();
}

std::string SplitOf(tabs::TabInterface* tab) {
  const auto split = tab->GetSplit();
  return split ? split->ToString() : std::string();
}

// Whether the tab has a row of its own: not a Space's empty state, and not a pin that is being removed.
bool IsListedTab(tabs::TabInterface* tab) { return !IsSpaceFiller(tab) && !IsPinClosing(tab->GetContents()); }

std::vector<control::SpaceFacts> SpacesOf(const base::DictValue& registry) {
  std::vector<control::SpaceFacts> spaces;
  if (registry.empty() || !IsValidWorkspaceRegistry(registry)) return spaces;
  for (const base::Value& value : *registry.FindList("spaces")) {
    const base::DictValue& record = value.GetDict();
    if (IsDraftSpaceRecord(record)) continue;
    const auto text = [&record](const char* key) {
      const std::string* found = record.FindString(key);
      return found ? *found : std::string();
    };
    spaces.push_back({text("id"), text("name"), text("icon"), text("color"), text("color2")});
  }
  return spaces;
}

control::WindowTabs WindowTabsOf(BrowserWindowInterface* window) {
  control::WindowTabs out;
  out.id = NumberOf(window);
  out.profile_dir = DirOf(window->GetProfile());
  out.normal = IsOpenNormalWindow(window);
  out.private_or_guest = !window->GetProfile()->IsRegularProfile();
  out.active_space = ActiveSpace(window);
  TabStripModel* const strip = window->GetTabStripModel();
  tabs::TabInterface* const active = strip->GetActiveTab();
  for (tabs::TabInterface* tab : *strip) {
    if (!IsListedTab(tab)) continue;
    content::WebContents* const contents = tab->GetContents();
    control::TabFacts facts;
    facts.id = TabArchiveIdentity(contents);
    facts.pinned = tab->IsPinned();
    facts.favorite = facts.pinned && IsFavorite(contents);
    if (!facts.favorite) facts.space = SpaceForTab(window, tab);
    if (facts.pinned && !facts.favorite) facts.folder = TabFolder(contents);
    facts.live_row = IsLiveRow(tab);
    facts.split = SplitOf(tab);
    // A group goes with its last tab, a saved or shared one from everywhere: the core refuses to take that tab.
    if (const std::optional<tab_groups::TabGroupId> group = tab->GetGroup()) {
      facts.group = group->ToString();
      facts.group_tabs = static_cast<size_t>(strip->group_model()->GetTabGroup(*group)->tab_count());
    }
    // A page that is not loaded stands in for the address it was saved at.
    const GURL saved = SavedURL(contents);
    facts.url = DisplaySpec(IsStashed(contents) && saved.is_valid() ? saved : contents->GetVisibleURL());
    facts.title = base::UTF16ToUTF8(contents->GetTitle());
    facts.name = base::UTF16ToUTF8(PinName(contents));
    facts.loaded = IsLoadedTab(tab);
    facts.muted = contents->IsAudioMuted();
    facts.on_screen = tab == active || (active && tab->GetSplit() && tab->GetSplit() == active->GetSplit());
    facts.active = tab == active;
    facts.viewed_ms = TabViewedMs(contents);
    out.tabs.push_back(std::move(facts));
  }
  return out;
}

// The pins found so far, each once: a pin is in every window of its Profile, loaded in some.
struct FoundPins {
  FoundPins();
  FoundPins(const FoundPins&) = delete;
  FoundPins& operator=(const FoundPins&) = delete;
  ~FoundPins();

  void Add(control::PinFacts pin) {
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
    for (const control::PinFacts& pane : all) {
      if (pane.split == split && placed.insert(pane.id).second) ordered.push_back(pane);
    }
  }

  std::vector<control::PinFacts> all;
  std::map<std::string, size_t> index;
  std::vector<control::PinFacts> ordered;
  std::set<std::string> placed;
};

FoundPins::FoundPins() = default;
FoundPins::~FoundPins() = default;

// The pins of the Profile and its folders, in the sidebar's order. `windows` are its normal windows, the most recently used first.
void ReadPinsAndFolders(Profile* profile, const std::vector<BrowserWindowInterface*>& windows, control::BrowsingFacts* facts) {
  const PrefService* const prefs = profile->GetPrefs();
  const base::DictValue& registry = prefs->GetDict(kWorkspaceRegistryPref);
  const std::vector<RetainedPin> kept = RetainedProfilePins(profile).value_or(std::vector<RetainedPin>());
  std::map<std::string, std::string> kept_titles;
  for (const RetainedPin& pin : kept) kept_titles.emplace(pin.identity, pin.title);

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
      control::PinFacts pin;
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
      pin.loaded = IsLoadedTab(tab);
      found.Add(std::move(pin));
    }
  }
  // A pin the Profile keeps that no window holds.
  for (const RetainedPin& retained : kept) {
    control::PinFacts pin;
    pin.id = retained.identity;
    pin.favorite = retained.favorite;
    if (!pin.favorite) {
      pin.space = ResolveSpaceID(registry, retained.space);
      pin.folder = retained.folder;
    }
    pin.split = retained.split;
    pin.url = DisplaySpec(GURL(retained.url));
    pin.title = retained.title;
    pin.name = base::UTF16ToUTF8(retained.name);
    found.Add(std::move(pin));
  }
  // A pin an import brought that no window has made yet (space_menu.cc, AllPendingPins).
  const base::DictValue& library = prefs->GetDict(kImportedLibraryPref);
  if (!library.empty() && IsValidImportedLibrary(library)) {
    auto organization = BuildImportedOrganization(library);
    const SidebarFolderIndex index = IndexSidebarFolders(prefs->GetDict(kSidebarFoldersPref));
    std::erase_if(organization.tab_folder, [&index](const auto& entry) { return !index.contains(entry.second); });
    for (const ImportedPin& imported : PendingImportedPins(library, organization.tab_folder, live)) {
      control::PinFacts pin;
      pin.id = imported.id;
      pin.favorite = imported.favorite;
      if (!pin.favorite) {
        pin.space = imported.space_id;
        pin.folder = imported.folder_id;
      }
      pin.url = DisplaySpec(GURL(imported.url));
      pin.title = imported.title;
      pin.name = imported.custom_name;
      found.Add(std::move(pin));
    }
  }

  const base::DictValue& folders = prefs->GetDict(kSidebarFoldersPref);
  for (const control::SpaceFacts& space : facts->spaces) {
    for (const SpaceOutlineRow& row : SpaceOutline(profile, reference, space.id)) {
      if (row.kind == SpaceOutlineRow::Kind::kFolder) {
        const base::DictValue* const record = FindSidebarFolder(folders, row.id);
        facts->folders.push_back({row.id, base::UTF16ToUTF8(row.title), space.id, row.list, record && IsSidebarFolderNameFromFeed(*record)});
      } else {
        found.Place(row.id);
      }
    }
  }
  // What the sidebar's pinned rows leave out: the Favorites, sleeping pins and what no window holds.
  for (const control::PinFacts& pin : found.all) found.Place(pin.id);
  facts->pins = std::move(found.ordered);
}

// The loaded Profile kept in this directory: never a private or Guest one, which have no directory of their own.
Profile* LoadedProfile(const std::string& profile_dir) {
  ProfileManager* const manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager) return nullptr;
  for (Profile* loaded : manager->GetLoadedProfiles()) {
    if (loaded->IsRegularProfile() && DirOf(loaded) == profile_dir) return loaded;
  }
  return nullptr;
}

control::BrowsingFacts BrowsingOf(const std::string& profile_dir, bool settle_pins) {
  control::BrowsingFacts facts;
  Profile* const profile = LoadedProfile(profile_dir);
  if (!profile) return facts;
  // Carrying a pin's change to the other windows adds and closes tabs, so it comes before the first of them is read.
  if (settle_pins) FlushPinSync();
  std::vector<BrowserWindowInterface*> windows;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&windows, profile](BrowserWindowInterface* browser) {
    if (browser->GetProfile() == profile && IsOpenNormalWindow(browser)) windows.push_back(browser);
    return true;
  });
  facts.spaces = SpacesOf(profile->GetPrefs()->GetDict(kWorkspaceRegistryPref));
  for (BrowserWindowInterface* window : windows) facts.windows.push_back(WindowTabsOf(window));
  ReadPinsAndFolders(profile, windows, &facts);
  return facts;
}

// ---- What the action verbs do ----

BrowserWindowInterface* FindWindow(const std::string& number) {
  BrowserWindowInterface* found = nullptr;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
    if (NumberOf(browser) != number) return true;
    found = browser;
    return false;
  });
  return found;
}

// The window numbered `number` that a script may change: never a private or Guest one.
BrowserWindowInterface* WindowForScript(const std::string& number) {
  BrowserWindowInterface* const found = FindWindow(number);
  return found && IsOpenNormalWindow(found) && found->GetProfile()->IsRegularProfile() ? found : nullptr;
}

tabs::TabInterface* ListedTabOf(BrowserWindowInterface* window, const std::string& id) {
  for (tabs::TabInterface* tab : *window->GetTabStripModel()) {
    if (IsListedTab(tab) && TabArchiveIdentity(tab->GetContents()) == id) return tab;
  }
  return nullptr;
}

// A new window of the Profile, not shown yet, and not yet asking for the Profile's pins (RequestWindowPinsFor).
BrowserWindowInterface* NewWindow(const std::string& profile_dir) {
  Profile* const profile = LoadedProfile(profile_dir);
  // CreateBrowserWindow checks that the Profile still allows one.
  if (!profile || GetBrowserWindowCreationStatusForProfile(*profile) != BrowserWindowInterface::CreationStatus::kOk) return nullptr;
  return CreateBrowserWindow(BrowserWindowCreateParams(*profile, /*from_user_gesture=*/true));
}

// Every window of the Profile shows its Spaces and folders as they are now.
void RefreshSidebars(Profile* profile) {
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([profile](BrowserWindowInterface* browser) {
    if (browser->GetProfile() == profile && IsOpenNormalWindow(browser) && CanUseSpaces(browser)) RefreshSpaces(browser, false);
    return true;
  });
}

// The loaded Profile, when its Spaces and folders can be written.
Profile* WritableProfile(const std::string& profile_dir) {
  Profile* const profile = LoadedProfile(profile_dir);
  PrefService* const prefs = profile ? profile->GetPrefs() : nullptr;
  return prefs && HasWritableWorkspaceRegistry(prefs) && HasWritableSidebarFolders(prefs) ? profile : nullptr;
}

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

  PromptShown ShowPrompt(const std::string& profile_dir,
                         const std::string& window,
                         control::PromptText text,
                         std::vector<control::PromptChoice> choices,
                         base::OnceCallback<void(control::PromptChoice)> answered) override {
    prompt_.reset();
    std::vector<control::WindowFacts> windows = Windows();
    for (control::WindowFacts& facts : windows) {
      BrowserWindowInterface* const browser = FindWindow(facts.id);
      if (!browser || !facts.normal || facts.private_or_guest) continue;
      facts.minimized = browser->GetWindow()->IsMinimized();
      facts.busy = HasDialog(browser);
    }
    const control::WindowFacts* const chosen = control::ChoosePromptWindow(window, profile_dir, windows);
    BrowserWindowInterface* const found = chosen ? FindWindow(chosen->id) : nullptr;
    if (!found) return PromptShown::kNoWindow;
    if (chosen->busy) return PromptShown::kBusy;
    prompt_ = ControlPrompt::Show(found, text, choices, std::move(answered));
    found->GetWindow()->FlashFrame(true);  // asks for attention without taking the focus from where the script was run
    return PromptShown::kShown;
  }

  void ClosePrompt() override { prompt_.reset(); }

  control::RunOutcome RunCommand(const std::string& window, const std::string& id) override {
    BrowserWindowInterface* const found = WindowForScript(window);
    if (!found) return control::RunOutcome::kNoWindow;
    const CommandByIdResult result = RunCommandById(found, id);
    switch (result) {
      case CommandByIdResult::kRan:
        return control::RunOutcome::kRan;
      case CommandByIdResult::kNotRunnable:
        return control::RunOutcome::kNotRunnable;
      case CommandByIdResult::kDisabled:
        return control::RunOutcome::kDisabled;
    }
    return control::RunOutcome::kNotRunnable;
  }

  control::OpenedTab OpenTab(const std::string& profile_dir,
                             const std::string& window,
                             const std::string& space,
                             const std::string& url,
                             bool background) override {
    const auto failed = [](control::OpenResult result) { return control::OpenedTab{result, std::string(), std::string(), std::string()}; };
    const GURL address(url);  // the dispatcher has refused what is not one to open
    if (!address.is_valid() || !address.SchemeIsHTTPOrHTTPS()) return failed(control::OpenResult::kNotLoaded);
    const bool made = window.empty();
    BrowserWindowInterface* const browser = made ? NewWindow(profile_dir) : WindowForScript(window);
    if (!browser || DirOf(browser->GetProfile()) != profile_dir) return failed(control::OpenResult::kNoWindow);
    std::unique_ptr<content::WebContents> contents = content::WebContents::Create(content::WebContents::CreateParams(browser->GetProfile()));
    content::WebContents* const page = contents.get();
    if (CanUseSpaces(browser)) {
      const std::string in = space.empty() ? ActiveSpace(browser) : space;
      if (!in.empty()) SetTabSpace(page, in);
    }
    TabStripModel* const strip = browser->GetTabStripModel();
    // At the top of Today, and selected only once its load has started, so that a failure leaves what is selected. A new window has no other tab.
    strip->InsertWebContentsAt(strip->IndexOfFirstNonPinnedTab(), std::move(contents), made ? AddTabTypes::ADD_ACTIVE : AddTabTypes::ADD_NONE);
    content::NavigationController::LoadURLParams load(address);
    load.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
    if (!page->GetController().LoadURLWithParamsForResult(load).has_value()) {
      strip->CloseWebContents(page, TabCloseTypes::CLOSE_NONE);
      if (made) browser->GetWindow()->Close();  // it was never shown
      return failed(control::OpenResult::kNotLoaded);
    }
    // Its pins, as for any other new window, and only now that it stays: a request left by a window that went would give the next one the pins. The fill is a
    // posted task, so asking here is in time for it.
    if (made) RequestWindowPinsFor(browser);
    if (!made && !background) strip->ActivateTabAt(strip->GetIndexOfWebContents(page));
    if (CanUseSpaces(browser)) RefreshSpaces(browser, made || !background);
    if (made) {
      if (background) {
        browser->GetWindow()->ShowInactive();
      } else {
        browser->GetWindow()->Show();
      }
    }
    return control::OpenedTab{control::OpenResult::kOpened, TabArchiveIdentity(page), NumberOf(browser), DisplaySpec(address)};
  }

  control::CloseOutcome CloseTab(const std::string& window, const std::string& id) override {
    BrowserWindowInterface* const browser = WindowForScript(window);
    tabs::TabInterface* const tab = browser ? ListedTabOf(browser, id) : nullptr;
    if (!tab) return control::CloseOutcome::kGone;
    TabStripModel* const strip = browser->GetTabStripModel();
    content::WebContents* const contents = tab->GetContents();
    const PageClose how = PageCloseFor(tab->IsPinned(), tab->IsSplit(), !SavedURL(contents).is_empty());
    // A pinned split view is closed in posted tasks, so nothing has happened on return: what the close does is asked of it now.
    std::optional<SplitCloseReport> split;
    if (how == PageClose::kUnloadSplit) split = PinnedSplitCloseReport(tab);
    const base::WeakPtr<tabs::TabInterface> left = tab->GetWeakPtr();
    // As ⌘W: a page that asks before it is left still asks, and a pin unloads.
    strip->CloseWebContents(contents, TabCloseTypes::CLOSE_USER_GESTURE | TabCloseTypes::CLOSE_CREATE_HISTORICAL_TAB);
    if (!left || strip->GetIndexOfTab(left.get()) == TabStripModel::kNoTab) return control::CloseOutcome::kClosed;
    if (how == PageClose::kClose) return control::CloseOutcome::kWaiting;
    if (split == SplitCloseReport::kAsking) return control::CloseOutcome::kWaiting;
    if (!IsLoadedTab(left.get())) return control::CloseOutcome::kUnloaded;
    if (split) return *split == SplitCloseReport::kUnloaded ? control::CloseOutcome::kUnloaded : control::CloseOutcome::kKeptLoaded;
    return IsKeptLoaded(left->GetContents()) ? control::CloseOutcome::kKeptLoaded : control::CloseOutcome::kWaiting;
  }

  bool MuteTab(const std::string& window, const std::string& id, bool muted) override {
    BrowserWindowInterface* const browser = WindowForScript(window);
    tabs::TabInterface* const tab = browser ? ListedTabOf(browser, id) : nullptr;
    if (!tab) return false;
    SetTabAudioMuted(tab->GetContents(), muted, TabMutedReason::kAudioIndicator, std::string());
    return true;
  }

  control::SpaceMade CreateSpace(const std::string& profile_dir, const std::string& name) override {
    Profile* const profile = LoadedProfile(profile_dir);
    PrefService* const prefs = profile ? profile->GetPrefs() : nullptr;
    if (!prefs || !HasWritableWorkspaceRegistry(prefs) || !HasWritableSidebarFolders(prefs)) return {control::SpaceResult::kNotWritable, std::string()};
    const std::u16string wanted = base::UTF8ToUTF16(name);
    if (!NormalizeSpaceName(wanted)) return {control::SpaceResult::kBadName, std::string()};
    // A Profile whose last Space was deleted gets its first one as it would with its next window, with what that Space left in the Archive, and the new Space after it.
    GiveFirstSpaceBeforeAnother(profile);
    base::DictValue registry = prefs->GetDict(kWorkspaceRegistryPref).Clone();
    const std::optional<std::string> id = crescent::CreateSpace(registry, wanted);
    if (!id) {
      const base::ListValue* const spaces = registry.FindList("spaces");
      const bool full = spaces && spaces->size() >= kMaxSpaces;
      return {full ? control::SpaceResult::kLimit : control::SpaceResult::kNotWritable, std::string()};
    }
    prefs->SetDict(kWorkspaceRegistryPref, std::move(registry));
    // As after the dialog: every window shows the Spaces of every Profile in its footer.
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([](BrowserWindowInterface* browser) {
      if (browser->GetType() != BrowserWindowInterface::TYPE_NORMAL) return true;
      if (CanUseSpaces(browser)) RefreshSpaces(browser, false);
      RefreshLibrarySpaces(browser);
      RefreshSpaceSwitcher(browser);
      return true;
    });
    return {control::SpaceResult::kMade, *id};
  }

  bool SwitchSpace(const std::string& window, const std::string& space) override {
    BrowserWindowInterface* const browser = WindowForScript(window);
    return browser && CanUseSpaces(browser) && crescent::SwitchSpace(browser, space);
  }

  std::vector<std::string> MoveTabs(const std::string& window,
                                    const std::vector<std::string>& ids,
                                    const std::string& space,
                                    const std::string& folder,
                                    bool pin) override {
    std::vector<std::string> done;
    BrowserWindowInterface* const browser = WindowForScript(window);
    if (!browser || !CanUseSpaces(browser)) return done;
    // The strip is read once, however many ids there are.
    std::map<std::string, tabs::TabInterface*> listed;
    for (tabs::TabInterface* tab : *browser->GetTabStripModel()) {
      if (IsListedTab(tab)) listed.emplace(TabArchiveIdentity(tab->GetContents()), tab);
    }
    std::vector<tabs::TabInterface*> shown;  // in the Space the window shows
    std::vector<std::string> elsewhere;
    std::map<std::string, base::WeakPtr<tabs::TabInterface>> moving;
    std::set<std::string> pinned_after;
    bool only_pins = true;  // of those shown
    for (const std::string& id : ids) {
      const auto found = listed.find(id);
      if (found == listed.end()) continue;
      tabs::TabInterface* const tab = found->second;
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
    // Carried to the other windows now, while the change is still the script's (copies of new pins past the first 25 follow a frame at a time, as its own too).
    FlushPinSync();
    // A window with one of these in front, in a Space it has now left, shows another tab of the Space it shows, as after the person moves a pin by hand
    // (MovePinToSpaceAt). Asked here, once the other windows' copies are where the tabs went.
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&moving, browser](BrowserWindowInterface* other) {
      if (other->GetProfile() != browser->GetProfile() || !IsOpenNormalWindow(other) || !CanUseSpaces(other)) return true;
      std::vector<tabs::TabInterface*> left;
      for (tabs::TabInterface* tab : *other->GetTabStripModel()) {
        if (moving.contains(TabArchiveIdentity(tab->GetContents())) && !IsTabInActiveSpace(other, tab)) left.push_back(tab);
      }
      if (!left.empty()) KeepSpaceTabInFront(other, left);
      return true;
    });
    for (const auto& [id, weak] : moving) {
      tabs::TabInterface* const tab = weak.get();
      const bool pinned = pinned_after.contains(id);
      if (tab && tab->IsPinned() == pinned && SpaceForTab(browser, tab) == space && (!pinned || TabFolder(tab->GetContents()) == folder)) done.push_back(id);
    }
    // Move To's "Recent", also for tabs that the panel would not have held.
    if (!done.empty()) RememberMoveFolder(browser, folder);
    return done;
  }

  control::PinMade AddPin(const std::string& profile_dir, const control::NewPin& pin) override {
    const auto failed = [](control::PinResult result) { return control::PinMade{result, std::string(), std::string()}; };
    Profile* const profile = WritableProfile(profile_dir);
    // Without a user name and password: a pin is kept, and synced.
    const GURL url = InboundPinAddress(pin.url);
    if (!profile || !url.is_valid()) return failed(control::PinResult::kNotWritable);
    std::u16string name;
    if (!pin.name.empty()) {
      const std::optional<std::u16string> normalized = NormalizeSpaceName(base::UTF8ToUTF16(pin.name));
      if (!normalized) return failed(control::PinResult::kBadName);
      name = *normalized;
    }
    BrowserWindowInterface* holder = nullptr;  // a window that will show it
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&holder, profile](BrowserWindowInterface* browser) {
      if (browser->GetProfile() != profile || !IsOpenNormalWindow(browser) || !CanUseSpaces(browser)) return true;
      holder = browser;
      return false;
    });
    if (!holder) return failed(control::PinResult::kNoWindow);
    const base::DictValue& registry = profile->GetPrefs()->GetDict(kWorkspaceRegistryPref);
    if (!HasRealSpaceID(registry, pin.space) ||
        (!pin.folder.empty() && !IsFolderInSpace(profile->GetPrefs()->GetDict(kSidebarFoldersPref), registry, pin.folder, pin.space))) {
      return failed(control::PinResult::kNotWritable);
    }
    SpaceTabSpec spec;
    spec.identity = base::Uuid::GenerateRandomV4().AsLowercaseString();
    spec.url = url.spec();
    spec.folder = pin.folder;
    spec.name = name;
    spec.pinned = true;
    spec.favorite = pin.favorite;
    spec.added_ms = pin.folder.empty() ? 0 : base::Time::Now().InMillisecondsSinceUnixEpoch();
    // Every window of the Profile gets it at once, by the path a copy of a pin takes: a blank window the person has not touched stays that.
    AddPinToWindows(profile, pin.space, spec);
    FlushPinSync();
    if (!ListedTabOf(holder, spec.identity)) return failed(control::PinResult::kNotWritable);
    return control::PinMade{control::PinResult::kMade, spec.identity, DisplaySpec(url)};
  }

  control::FolderMade CreateFolder(const std::string& profile_dir, const std::string& space, const std::string& parent, const std::string& name) override {
    const auto failed = [](control::FolderResult result) { return control::FolderMade{result, std::string()}; };
    Profile* const profile = WritableProfile(profile_dir);
    if (!profile) return failed(control::FolderResult::kNotWritable);
    const std::u16string wanted = base::UTF8ToUTF16(name);
    if (!NormalizeSpaceName(wanted)) return failed(control::FolderResult::kBadName);
    PrefService* const prefs = profile->GetPrefs();
    const base::DictValue& registry = prefs->GetDict(kWorkspaceRegistryPref);
    base::DictValue folders = prefs->GetDict(kSidebarFoldersPref).Clone();
    const base::ListValue* const list = folders.FindList("folders");
    if (list && list->size() >= kMaxSidebarFolders) return failed(control::FolderResult::kLimit);
    const std::optional<std::string> id = CreateSidebarFolder(folders, registry, space, wanted);
    if (!id || (!parent.empty() && !MoveSidebarFolder(folders, registry, *id, parent))) return failed(control::FolderResult::kNotWritable);
    CommitSidebarFolders(prefs, std::move(folders));
    RefreshSidebars(profile);
    return control::FolderMade{control::FolderResult::kMade, *id};
  }

  bool MoveFolder(const std::string& profile_dir, const std::string& folder, const std::string& parent) override {
    Profile* const profile = WritableProfile(profile_dir);
    if (!profile) return false;
    PrefService* const prefs = profile->GetPrefs();
    base::DictValue folders = prefs->GetDict(kSidebarFoldersPref).Clone();
    if (!MoveSidebarFolder(folders, prefs->GetDict(kWorkspaceRegistryPref), folder, parent)) return false;
    CommitSidebarFolders(prefs, std::move(folders));
    RefreshSidebars(profile);
    return true;
  }

  control::BrowsingFacts Browsing(const std::string& profile_dir, bool settle_pins) override { return BrowsingOf(profile_dir, settle_pins); }

 private:
  std::unique_ptr<ControlPrompt> prompt_;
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
#if BUILDFLAG(IS_MAC)
  // On Linux there is no store that keeps a secret from another program of the person, so the file is plain there.
  options.grants_keys = KeychainGrantsKeys(user_data_dir.StripTrailingSeparators().value());
#endif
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
