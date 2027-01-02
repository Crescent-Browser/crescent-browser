// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/control_browser.h"

#include <limits.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/auto_reset.h"
#include "base/base64.h"
#include "base/environment.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/process/kill.h"
#include "base/rand_util.h"
#include "base/scoped_observation.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/uuid.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/ui/browser_tab_strip_tracker.h"
#include "chrome/browser/ui/browser_window/public/browser_collection_observer.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_group_model.h"
#include "chrome/browser/ui/tabs/tab_muted_utils.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_delegate.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "chrome/browser/ui/unload_controller.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/window_metadata/window_metadata_controller.h"
#include "components/download/public/common/download_item.h"
#include "components/javascript_dialogs/tab_modal_dialog_manager.h"
#include "components/prefs/pref_service.h"
#include "components/sessions/core/session_id.h"
#include "components/split_tabs/split_tab_id.h"
#include "components/tab_groups/tab_group_id.h"
#include "components/tabs/public/tab_group.h"
#include "components/tabs/public/tab_interface.h"
#include "components/web_modal/web_contents_modal_dialog_manager.h"
#include "content/public/browser/browser_context.h"
#include "content/public/browser/browser_task_traits.h"
#include "content/public/browser/browser_thread.h"
#include "content/public/browser/download_item_utils.h"
#include "content/public/browser/download_manager.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/reload_type.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "crescent/browser_import.h"
#include "crescent/browsing_actions.h"
#include "crescent/code_trust_prompt.h"
#include "crescent/command_bar.h"
#include "crescent/config_service.h"
#include "crescent/control_prompt.h"
#include "crescent/control_service.h"
#include "crescent/folder_registry.h"
#include "crescent/imported_state.h"
#include "crescent/keep_loaded.h"
#include "crescent/mods_add.h"
#include "crescent/mods_engine.h"
#include "crescent/page_capture.h"
#include "crescent/page_devtools_client.h"
#include "crescent/pin_state.h"
#include "crescent/prism_views.h"
#include "crescent/script_contexts.h"
#include "crescent/script_marks.h"
#include "crescent/space_menu.h"
#include "crescent/theme_checks.h"
#include "crescent/theme_files.h"
#include "crescent/themed_service.h"
#include "crescent/themes.h"
#include "crescent/superboost_service.h"
#include "crescent/url_display.h"
#include "crescent/window_pins.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_prefs.h"
#include "crescent/workspace_registry.h"
#include "native/core/control/capabilities.h"
#include "native/core/control/page_reader.h"
#include "native/core/control/page_session.h"
#include "native/core/control/page_verbs.h"
#include "native/core/control/record.h"
#include "native/core/control/run_dir.h"
#include "native/core/control/server_files.h"
#include "net/base/filename_util.h"
#include "net/base/net_errors.h"
#include "net/base/schemeful_site.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "ui/base/base_window.h"
#include "ui/base/mojom/ui_base_types.mojom-shared.h"
#include "ui/base/page_transition_types.h"
#include "ui/gfx/codec/png_codec.h"
#include "ui/gfx/geometry/size.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_delegate.h"
#include "url/gurl.h"

#if BUILDFLAG(IS_MAC)
#include "base/apple/foundation_util.h"
#include "crescent/control_grants_keychain.h"
#include "crescent/control_window_mac.h"
#include "crescent/page_recording_service.h"
#endif

namespace crescent {

namespace {

std::string DirOf(Profile* profile) { return profile->GetPath().BaseName().AsUTF8Unsafe(); }

// What the control channel calls the tabs and windows of this Profile by: its directory for one of the person's, the session's place for the context of a
// throwaway session that goes on (native/core/control/page_session.h), and nothing for any other: a private or Guest window is never found by a place, though its
// Profile has a directory's path.
std::string PlaceOf(Profile* profile) { return profile->IsRegularProfile() ? DirOf(profile) : ScriptContextPlace(profile); }

// Whether a script may reach a tab of this window. Pop-ups count in a throwaway session, whose pages opened them.
bool IsScriptWindow(BrowserWindowInterface* browser) {
  if (IsOpenNormalWindow(browser)) return !PlaceOf(browser->GetProfile()).empty();
  return browser->GetType() == BrowserWindowInterface::TYPE_POPUP && !browser->IsDeleteScheduled() && !browser->GetTabStripModel()->closing_all() &&
         control::IsIsolatedPlace(PlaceOf(browser->GetProfile()));
}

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

// TabFacts::live: the tab's handle. It is the tab's while the tab exists, through a move to another window and through an unload or a discard, which
// replace the page inside it, and no later tab gets it.
std::string LiveOf(tabs::TabInterface* tab) { return base::NumberToString(tab->GetHandle().raw_value()); }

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
  // Nothing asks for the tabs of a window that no script may reach (BrowsingOf).
  out.profile_dir = PlaceOf(window->GetProfile());
  out.normal = IsScriptWindow(window);
  out.private_or_guest = out.profile_dir.empty();
  out.active_space = ActiveSpace(window);
  TabStripModel* const strip = window->GetTabStripModel();
  tabs::TabInterface* const active = strip->GetActiveTab();
  for (tabs::TabInterface* tab : *strip) {
    if (!IsListedTab(tab)) continue;
    content::WebContents* const contents = tab->GetContents();
    control::TabFacts facts;
    facts.id = TabArchiveIdentity(contents);
    facts.live = LiveOf(tab);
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

// The pins of the Profile and its folders, in the sidebar's order. `windows` are its normal windows, the most recently used first. The walk is shared with chrome.crescent
// (browsing_actions.h).
void ReadPinsAndFolders(Profile* profile, const std::vector<BrowserWindowInterface*>& windows, control::BrowsingFacts* facts) {
  std::vector<std::string> spaces;
  for (const control::SpaceFacts& space : facts->spaces) spaces.push_back(space.id);
  ProfileOrganization organization = ReadProfileOrganization(profile, windows, spaces);
  for (BrowsingFolder& folder : organization.folders) {
    facts->folders.push_back({std::move(folder.id), std::move(folder.name), std::move(folder.space), std::move(folder.parent), folder.name_from_page});
  }
  for (BrowsingPin& found : organization.pins) {
    control::PinFacts pin;
    pin.id = std::move(found.id);
    pin.space = std::move(found.space);
    pin.folder = std::move(found.folder);
    pin.split = std::move(found.split);
    pin.url = std::move(found.url);
    pin.title = std::move(found.title);
    pin.name = std::move(found.name);
    pin.favorite = found.favorite;
    pin.loaded = found.loaded;
    facts->pins.push_back(std::move(pin));
  }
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
  if (control::IsIsolatedPlace(profile_dir)) {
    // A throwaway session has windows and tabs, and nothing else.
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&facts, &profile_dir](BrowserWindowInterface* browser) {
      if (IsScriptWindow(browser) && PlaceOf(browser->GetProfile()) == profile_dir) facts.windows.push_back(WindowTabsOf(browser));
      return true;
    });
    return facts;
  }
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

// The normal window used last of the throwaway session in this place.
BrowserWindowInterface* ThrowawayWindow(const std::string& place) {
  BrowserWindowInterface* found = nullptr;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&found, &place](BrowserWindowInterface* browser) {
    if (IsOpenNormalWindow(browser) && ScriptContextPlace(browser->GetProfile()) == place) found = browser;
    return !found;
  });
  return found;
}

// A window of a throwaway session says what it is, whatever its page is called.
void TitleThrowaway(const std::string& number) {
  BrowserWindowInterface* const window = FindWindow(number);
  if (window && IsScriptContext(window->GetProfile())) WindowMetadataController::From(window)->SetWindowUserTitle("Script session");
}

// The tab a page session holds, in the window it is in now; nothing when it closed, or is where no script may reach it.
struct ReachedTab {
  raw_ptr<BrowserWindowInterface> window = nullptr;
  raw_ptr<tabs::TabInterface> tab = nullptr;
};
// The tab with this handle, in a window or on its way between two.
tabs::TabInterface* TabOfLive(const std::string& live) {
  int value = 0;
  return base::StringToInt(live, &value) ? tabs::TabHandle(value).Get() : nullptr;
}

ReachedTab FindLive(const std::string& live) {
  tabs::TabInterface* const tab = TabOfLive(live);
  if (!tab || !IsListedTab(tab)) return {};
  BrowserWindowInterface* const window = tab->GetBrowserWindowInterface();
  if (!window || !IsScriptWindow(window)) return {};
  return {window, tab};
}

// The same, only when it is the Profile's in this directory, or the throwaway session's in this place: what is looked at later is never taken from another.
ReachedTab FindLiveIn(const std::string& profile_dir, const std::string& live) {
  const ReachedTab held = FindLive(live);
  return held.window && PlaceOf(held.window->GetProfile()) == profile_dir ? held : ReachedTab();
}

// The tab an action names: the live tab itself when the call was about one, else the window's tab with that archive id.
tabs::TabInterface* NamedTabOf(BrowserWindowInterface* window, const control::TabRef& ref) {
  if (ref.live.empty()) return ListedTabOf(window, ref.id);
  const ReachedTab held = FindLive(ref.live);
  return held.window == window && TabArchiveIdentity(held.tab->GetContents()) == ref.id ? held.tab.get() : nullptr;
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

// ---- What the page session verbs do ----

// How long a page verb waits for its page: the reply then says that it is still loading.
constexpr base::TimeDelta kPageLoadWait = base::Seconds(25);

std::string PageAddressOf(content::WebContents* page) {
  // A page that is not loaded stands in for the address it was saved at; a new tab's first load has committed nothing yet.
  const GURL saved = SavedURL(page);
  if (IsStashed(page) && saved.is_valid()) return DisplaySpec(saved);
  const GURL& committed = page->GetLastCommittedURL();
  return DisplaySpec(committed.is_empty() ? page->GetVisibleURL() : committed);
}

// Scheme and registrable domain, the site a grant names; empty for what is not a web page.
std::string PageSiteOf(content::WebContents* page) {
  const GURL url(PageAddressOf(page));
  if (!url.SchemeIsHTTPOrHTTPS()) return std::string();
  return control::NormalizeSite(net::SchemefulSite(url).Serialize()).value_or(std::string());
}

void PostNavigationResult(base::OnceCallback<void(control::NavigationResult)> done,
                          control::NavigationOutcome outcome,
                          std::string error,
                          std::optional<control::PageTabFacts> page = std::nullopt) {
  control::NavigationResult result;
  result.outcome = outcome;
  result.error = std::move(error);
  result.page = std::move(page);
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(std::move(done), std::move(result)));
}

// One load a page verb waits for. Which events are its load's is control::LoadWatch's to say. `done` runs once, from a posted task, so never while the load
// is being started.
class PageLoad : public content::WebContentsObserver {
 public:
  PageLoad(content::WebContents* page, std::string live, base::OnceCallback<void(control::NavigationResult)> done);
  PageLoad(const PageLoad&) = delete;
  PageLoad& operator=(const PageLoad&) = delete;
  ~PageLoad() override;

  bool finished() const { return !done_; }
  void Finish(control::NavigationOutcome outcome);
  // The page is not going to load, for a reason the browser has no error for.
  void Fail(std::string why);
  // The navigation asked for (control::LoadWatch::Expect and ExpectReload), or a page that is there already (Loaded).
  void Expect(int64_t id, bool started);
  void Loaded() { watch_.Loaded(); }
  void ExpectReload() { watch_.ExpectReload(); }
  // A step in history (control::LoadWatch::ExpectHistory).
  void ExpectHistory() { watch_.ExpectHistory(); }
  // Nothing of a page is told after this (control::LoadWatch::ExpectFrame), so what was kept of the one that is leaving goes.
  void ExpectFrame() {
    shown_.reset();
    watch_.ExpectFrame();
  }

  // content::WebContentsObserver:
  void DidStartNavigation(content::NavigationHandle* navigation) override;
  void DidFinishNavigation(content::NavigationHandle* navigation) override;
  void DidStopLoading() override;
  void DidFinishLoad(content::RenderFrameHost* frame, const GURL& url) override;
  void TitleWasSet(content::NavigationEntry* entry) override;
  void BeforeFormRepostWarningShow() override;
  void BeforeUnloadDialogCancelled() override;
  void PrimaryMainFrameRenderProcessGone(base::TerminationStatus status) override;
  void AboutToBeDiscarded(content::WebContents* new_contents) override;
  void WebContentsDestroyed() override;

 private:
  void End(std::optional<control::NavigationOutcome> outcome);
  // Keeps what the tab shows, while that is the page asked for: the reply tells of it, and not of what comes after.
  void Remember();

  control::LoadWatch watch_;
  const std::string live_;  // the tab whose page this is
  std::string error_;  // of the navigation that failed last
  std::optional<control::PageTabFacts> shown_;
  base::OnceCallback<void(control::NavigationResult)> done_;
  base::OneShotTimer wait_;
};

PageLoad::PageLoad(content::WebContents* page, std::string live, base::OnceCallback<void(control::NavigationResult)> done)
    : content::WebContentsObserver(page), live_(std::move(live)), done_(std::move(done)) {
  wait_.Start(FROM_HERE, kPageLoadWait, base::BindOnce(&PageLoad::Finish, base::Unretained(this), control::NavigationOutcome::kStillLoading));
}

PageLoad::~PageLoad() = default;

void PageLoad::Finish(control::NavigationOutcome outcome) {
  if (!done_) return;
  // What loaded is told of only while the tab still has that page.
  if (outcome == control::NavigationOutcome::kLoaded || outcome == control::NavigationOutcome::kStillLoading) {
    tabs::TabInterface* const tab = TabOfLive(live_);
    if (!tab) {
      outcome = control::NavigationOutcome::kGone;
    } else if (tab->GetContents() != web_contents()) {
      outcome = control::NavigationOutcome::kFailed;
      error_ = "The page was replaced";
    }
  }
  Remember();
  wait_.Stop();
  Observe(nullptr);
  PostNavigationResult(std::move(done_), outcome, outcome == control::NavigationOutcome::kFailed ? error_ : std::string(), std::move(shown_));
}

void PageLoad::Fail(std::string why) {
  error_ = std::move(why);
  Finish(control::NavigationOutcome::kFailed);
}

void PageLoad::End(std::optional<control::NavigationOutcome> outcome) {
  if (outcome) Finish(*outcome);
}

void PageLoad::Expect(int64_t id, bool started) {
  End(watch_.Expect(id, started));
}

void PageLoad::Remember() {
  content::WebContents* const page = web_contents();
  if (!page || !watch_.Shows()) return;
  control::PageTabFacts facts;
  facts.url = PageAddressOf(page);
  facts.title = base::UTF16ToUTF8(page->GetTitle());
  facts.site = PageSiteOf(page);
  shown_ = std::move(facts);
}

void PageLoad::DidStartNavigation(content::NavigationHandle* navigation) {
  if (!navigation->IsInPrimaryMainFrame()) return;
  // The page that is here may be on its way out.
  Remember();
  End(watch_.Started(navigation->GetNavigationId(), navigation->IsRendererInitiated(), navigation->GetReloadType() != content::ReloadType::NONE));
}

void PageLoad::DidFinishNavigation(content::NavigationHandle* navigation) {
  if (!navigation->IsInPrimaryMainFrame()) return;
  const net::Error code = navigation->GetNetErrorCode();
  const bool ok = navigation->HasCommitted() && !navigation->IsErrorPage();
  if (!ok) error_ = net::ErrorToShortString(code);
  // Neither of these has to start and stop loading.
  const bool at_once = ok && (navigation->IsSameDocument() || navigation->IsServedFromBackForwardCache());
  const std::optional<control::NavigationOutcome> outcome =
      watch_.Finished(navigation->GetNavigationId(), ok, at_once, watch_.GivenUp(navigation->HasCommitted(), code == net::ERR_ABORTED),
                      navigation->HasCommitted() && !navigation->IsSameDocument());
  Remember();
  End(outcome);
}

void PageLoad::DidFinishLoad(content::RenderFrameHost* frame, const GURL& url) {
  if (frame->IsInPrimaryMainFrame()) End(watch_.DocumentLoaded());
}

void PageLoad::TitleWasSet(content::NavigationEntry* entry) {
  Remember();
}

void PageLoad::DidStopLoading() {
  End(watch_.Stopped());
}

void PageLoad::BeforeFormRepostWarningShow() {
  End(watch_.AsksFirst());
}

void PageLoad::BeforeUnloadDialogCancelled() {
  End(watch_.Stayed());
}

void PageLoad::PrimaryMainFrameRenderProcessGone(base::TerminationStatus status) {
  Fail("The page crashed");
}

void PageLoad::AboutToBeDiscarded(content::WebContents* new_contents) {
  Fail("The page was discarded");
}

void PageLoad::WebContentsDestroyed() {
  // A tab that is still there had its page replaced.
  tabs::TabInterface* const tab = TabOfLive(live_);
  if (tab && tab->GetContents() != web_contents()) return Fail("The page was replaced");
  Finish(control::NavigationOutcome::kGone);
}

void RunTask(std::function<void()> task) {
  task();
}

#if BUILDFLAG(IS_MAC)
// ---- The `record` verbs ----

using RecordReply = base::OnceCallback<void(std::optional<control::Error>, control::Json)>;

// Why the recorder did not do it, when it did not.
std::optional<control::Error> RecordFailed(const base::DictValue& answer) {
  const std::string* const error = answer.FindString("error");
  if (!error) return std::nullopt;
  const std::string* const problem = answer.FindString("problem");
  return control::RecordError(*error, problem ? *problem : std::string());
}

// The recorder counts in fractions, which a reply has none of.
void PutWhole(const base::DictValue& from, const char* key, control::Json* to) {
  if (const std::optional<double> number = from.FindDouble(key)) to->Set(key, static_cast<int64_t>(std::llround(*number)));
}
void PutText(const base::DictValue& from, const char* key, control::Json* to) {
  if (const std::string* const text = from.FindString(key)) to->Set(key, *text);
}

control::Json RecordStateJson(const base::DictValue& answer) {
  control::Json data = control::Json::MakeObject();
  for (const char* key : {"state", "id", "follows", "startedAt"}) PutText(answer, key, &data);
  for (const char* key : {"durationMs", "pausedMs", "longestMs", "width", "height", "actions", "marks"}) PutWhole(answer, key, &data);
  return data;
}

// start, pause, resume, mark, cancel, restart and status.
void AnswerRecord(RecordReply done, base::DictValue answer) {
  if (std::optional<control::Error> failed = RecordFailed(answer)) {
    const base::DictValue* const before = answer.FindDict("stopped");
    const std::string* const id = before ? before->FindString("id") : nullptr;
    if (id) failed->message += " What was filmed before is kept: " + *id + ".";
    return std::move(done).Run(std::move(failed), control::Json());
  }
  control::Json data = RecordStateJson(answer);
  // A restart ended one: it is in the list, and this is its id.
  if (const base::DictValue* const stopped = answer.FindDict("stopped")) {
    control::Json first = control::Json::MakeObject();
    PutText(*stopped, "id", &first);
    data.Set("stopped", std::move(first));
  }
  std::move(done).Run(std::nullopt, std::move(data));
}

// stop and finish: what there is of the recording, and where the video is.
void AnswerVideo(RecordReply done, bool raw, base::DictValue answer) {
  if (std::optional<control::Error> failed = RecordFailed(answer)) return std::move(done).Run(std::move(failed), control::Json());
  // The film is kept, so a video can be asked for again. The error says which.
  const std::string* const id = answer.FindString("id");
  const std::string kept = id ? " `crescent record finish " + *id + "` tries again: what was filmed is kept." : std::string();
  const std::string* const state = answer.FindString("state");
  if (state && *state == "cancelled") return std::move(done).Run(control::RecordError("cancelled", {}), control::Json());
  if (state && *state == "failed") {
    const std::string* const problem = answer.FindString("problem");
    return std::move(done).Run(control::RecordError("film_failed", problem ? *problem : std::string()), control::Json());
  }
  if (const std::string* const why = answer.FindString("videoError")) {
    const std::string* const problem = answer.FindString("problem");
    control::Error error = control::RecordError(*why, problem ? *problem : std::string());
    error.message += kept;
    return std::move(done).Run(std::move(error), control::Json());
  }
  control::Json data = control::Json::MakeObject();
  for (const char* key : {"id", "reason", "startedAt"}) PutText(answer, key, &data);
  const base::DictValue* const made = answer.FindDict("finished");
  const base::DictValue& video = made && !raw ? *made : answer;
  if (const std::string* const file = video.FindString(made && !raw ? "file" : "film")) data.Set("file", *file);
  PutText(video, "background", &data);
  for (const char* key : {"durationMs", "bytes", "width", "height", "zooms", "presses", "captions"}) PutWhole(video, key, &data);
  // The plain film is silent: what was heard is in a file of its own.
  data.Set("sound", made && !raw && video.FindBool("sound").value_or(false));
  std::move(done).Run(std::nullopt, std::move(data));
}

void AnswerRecordings(RecordReply done, base::DictValue answer) {
  constexpr size_t kMost = 200;  // the newest
  control::Json list = control::Json::MakeArray();
  if (const base::ListValue* const all = answer.FindList("recordings")) {
    for (const base::Value& value : *all) {
      if (list.items().size() == kMost) break;
      const base::DictValue& one = value.GetDict();
      control::Json item = control::Json::MakeObject();
      for (const char* key : {"id", "state", "startedAt"}) PutText(one, key, &item);
      if (const base::DictValue* const receipt = one.FindDict("receipt")) {
        const base::DictValue* const made = receipt->FindDict("finished");
        PutWhole(made ? *made : *receipt, "durationMs", &item);
        if (const std::string* const file = made ? made->FindString("file") : receipt->FindString("film")) item.Set("file", *file);
      }
      list.Push(std::move(item));
    }
  }
  control::Json data = control::Json::MakeObject();
  data.Set("recordings", std::move(list));
  std::move(done).Run(std::nullopt, std::move(data));
}

PageRecordingService::Video VideoOf(const control::RecordAsk& ask) {
  PageRecordingService::Video video;
  video.edit.zoom = ask.zoom;
  video.edit.captions = ask.captions;
  video.look.background = RecordingBackgroundFrom(ask.background).value_or(RecordingBackground::kNone);
  video.look.margin = RecordingMarginFrom(ask.margin).value_or(RecordingMargin::kMedium);
  video.look.bar = ask.bar;
  video.look.title = ask.title;
  return video;
}
#endif

// A held tab has another document: what a session knows of its last snapshot ends.
void TellNewDocument(std::string live) {
  if (ControlService* const service = ControlService::OfBrowser()) service->NewDocument(live);
}

// Whether a session's own page may be at this address: what `tab new` opens, and a page that is given its address or its text by the one that opened it.
bool IsAddressOfATab(const GURL& address) {
  return address.is_empty() || address.IsAboutBlank() || address.SchemeIsHTTPOrHTTPS();
}

// ---- `theme look` ----
// None of this touches the host, a window or a Profile: a theme is read, drawn and thrown away.

using LookReply = base::OnceCallback<void(std::optional<control::Error>, control::ThemeLook)>;
using LookStop = scoped_refptr<ControlHost::LookStop>;

struct LookWork {
  control::ThemeLook look;           // a picture for each of `modes`, without its bytes and with no checks until the end
  std::vector<ThemeTokens> modes;
  std::vector<SkBitmap> drawings;    // of the first modes, in order
  LookStop stop;
  LookReply done;
};

void NoLook(control::ErrorCode code, std::string why, LookReply done) {
  std::move(done).Run(control::MakeError(code, std::move(why)), control::ThemeLook());
}

// For a look that nobody waits for any more: the dispatcher counts the answer and throws it away.
void GiveUp(LookReply done) { NoLook(control::ErrorCode::kInternal, "Nobody waits for this look any more.", std::move(done)); }

// The drawings as the files they are sent as, and the contrast rules. On the thread pool.
control::ThemeLook EncodeLook(control::ThemeLook look, std::vector<ThemeTokens> modes, std::vector<SkBitmap> drawings, LookStop stop) {
  for (size_t at = 0; at < drawings.size() && at < look.pictures.size() && at < modes.size(); ++at) {
    if (stop->data.IsSet()) return control::ThemeLook();
    control::ThemeLookPicture& picture = look.pictures[at];
    if (const std::optional<std::vector<uint8_t>> png = gfx::PNGCodec::EncodeBGRASkBitmap(drawings[at], /*discard_transparency=*/true)) {
      picture.bytes = png->size();
      // One that is too large is not sent (control::LookRefused).
      if (picture.bytes <= control::kMaxThemeLookPictureBytes) picture.png = base::Base64Encode(*png);
    }
    for (const ThemeCheck& check : ThemeChecks(modes[at])) look.checks.push_back({picture.mode, std::string(check.name), check.ratio, check.needed});
  }
  return look;
}

// One drawing in each task, so that what the person does comes in between.
void DrawNextLook(std::unique_ptr<LookWork> work) {
  if (work->stop->data.IsSet()) return GiveUp(std::move(work->done));
  if (work->drawings.size() < work->modes.size()) {
    work->drawings.push_back(BuildThemeLook(work->modes[work->drawings.size()]));
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&DrawNextLook, std::move(work)));
    return;
  }
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
      base::BindOnce(&EncodeLook, std::move(work->look), std::move(work->modes), std::move(work->drawings), work->stop),
      base::BindOnce([](LookReply done, control::ThemeLook look) { std::move(done).Run(std::nullopt, std::move(look)); }, std::move(work->done)));
}

void DrawLook(const UserTheme& theme, const config::ThemeStatus& status, LookStop stop, LookReply done) {
  auto work = std::make_unique<LookWork>();
  work->look.id = theme.id;
  work->look.name = base::UTF16ToUTF8(theme.data.name);
  work->look.warnings = status.warnings;
  work->look.more_warnings = status.more_warnings;
  work->modes = ThemeLookModes(theme);
  for (const ThemeTokens& tokens : work->modes) {
    control::ThemeLookPicture picture;
    picture.mode = tokens.dark ? "dark" : "light";
    picture.width = kThemeLookWidth;
    picture.height = kThemeLookHeight;
    work->look.pictures.push_back(std::move(picture));
  }
  work->stop = std::move(stop);
  work->done = std::move(done);
  DrawNextLook(std::move(work));
}

void ThemeWasRead(LookStop stop, LookReply done, OneTheme read) {
  if (stop->data.IsSet()) return GiveUp(std::move(done));
  if (read.theme) return DrawLook(*read.theme, read.status, std::move(stop), std::move(done));
  if (read.status.id.empty()) {
    return NoLook(control::ErrorCode::kNotFound, "There is no theme of that name: no folder in themes/ of the config folder, and none that comes with Crescent.",
                  std::move(done));
  }
  NoLook(control::ErrorCode::kMalformedValue, "The theme does not load: " + read.status.error + ".", std::move(done));
}

class BrowserControlHost : public ControlHost, public TabStripModelObserver, public BrowserCollectionObserver {
 public:
  explicit BrowserControlHost(std::string control_folder);
  BrowserControlHost(const BrowserControlHost&) = delete;
  BrowserControlHost& operator=(const BrowserControlHost&) = delete;
  ~BrowserControlHost() override;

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
      control::WindowFacts facts{DirOf(profile), IsOpenNormalWindow(browser), !profile->IsRegularProfile(), NumberOf(browser)};
      // A private or Guest window counts while it is on screen.
      facts.minimized = browser->GetWindow() && browser->GetWindow()->IsMinimized();
      facts.throwaway = IsScriptContext(profile);
      windows.push_back(std::move(facts));
      return true;
    });
    return windows;
  }

  PromptShown ShowPrompt(const std::string& profile_dir,
                         const std::string& window,
                         control::PromptText text,
                         std::vector<control::PromptChoice> choices,
                         base::OnceCallback<void(control::PromptChoice, control::SiteAccess)> answered) override {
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

  bool SplitPickerShowing() override {
    bool showing = false;
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&showing](BrowserWindowInterface* browser) {
      showing = IsBlankSplitPickerShowing(browser);
      return !showing;
    });
    return showing;
  }

  control::RunOutcome RunCommand(const std::string& window, const std::string& id) override {
    BrowserWindowInterface* const found = WindowForScript(window);
    if (!found) return control::RunOutcome::kNoWindow;
    // Looked at again as the command runs, in every window: a command made for one window (a new window, a switch) can take another window's focus, and a
    // picker that loses it discards its blank pane.
    if (SplitPickerShowing()) return control::RunOutcome::kBusy;
    const CommandByIdResult result = RunCommandById(found, id);
    switch (result) {
      case CommandByIdResult::kRan:
        return control::RunOutcome::kRan;
      case CommandByIdResult::kNotRunnable:
        return control::RunOutcome::kNotRunnable;
      case CommandByIdResult::kDisabled:
        return control::RunOutcome::kDisabled;
      case CommandByIdResult::kBusy:
        return control::RunOutcome::kBusy;
    }
    return control::RunOutcome::kNotRunnable;
  }

  std::optional<control::Error> RunRefusal(const std::string& window, const std::string& id) override {
    // A split picker is answered by RunCommand: busy.
    if (id != "superboost.toggle_site" || SplitPickerShowing()) return std::nullopt;
    BrowserWindowInterface* const found = WindowForScript(window);
    if (!found) return std::nullopt;
    tabs::TabInterface* const tab = found->GetTabStripModel()->GetActiveTab();
    const std::vector<SuperBoostRow> rows = SuperBoostRowsForPage(found->GetProfile(), tab ? tab->GetContents() : nullptr);
    if (rows.size() == 1 && !rows.front().block.empty()) return control::RunBlocked(id, rows.front().block);
    if (rows.size() < 2) return std::nullopt;
    std::vector<control::RunChoice> choices;
    for (const SuperBoostRow& row : rows) choices.push_back({row.id, row.name});
    return control::RunAmbiguous(id, choices);
  }

  control::OpenedTab OpenTab(const std::string& profile_dir,
                             const std::string& window,
                             const std::string& space,
                             const std::string& url,
                             bool background) override {
    const auto failed = [](control::OpenResult result) { return control::OpenedTab{result, std::string(), std::string(), std::string(), std::string()}; };
    // Looked at again as the tab opens: a new window, or a tab brought to the front, takes a window's focus, and a picker that loses it discards its pane.
    if (SplitPickerShowing()) return failed(control::OpenResult::kBusy);
    const GURL address(url);  // the dispatcher has refused what is not one to open; a page session's empty tab is about:blank
    if (!address.is_valid() || !(address.SchemeIsHTTPOrHTTPS() || address.IsAboutBlank())) return failed(control::OpenResult::kNotLoaded);
    const bool made = window.empty();
    const bool throwaway = control::IsIsolatedPlace(profile_dir);
    // In a throwaway session never the window that was named, which may be a pop-up: the last one that takes tabs.
    BrowserWindowInterface* const browser = throwaway ? (made ? NewThrowaway(profile_dir) : ThrowawayWindow(profile_dir))
                                                      : (made ? NewWindow(profile_dir) : WindowForScript(window));
    if (!browser || PlaceOf(browser->GetProfile()) != profile_dir) return failed(control::OpenResult::kNoWindow);
    base::WeakPtr<content::NavigationHandle> navigation;
    // Its pins, as for any other new window, and only once it is known to stay: a request left by a window that went would give the next one the pins. The fill is a
    // posted task, so asking here is in time for it.
    content::WebContents* const page = OpenScriptTab(browser, address, space, made, !background, [&] { if (made && !throwaway) RequestWindowPinsFor(browser); }, &navigation);
    if (!page) {
      if (made) browser->GetWindow()->Close();  // it was never shown
      if (made && throwaway) contexts_.End(profile_dir);
      return failed(control::OpenResult::kNotLoaded);
    }
    if (made) {
      if (background) {
        browser->GetWindow()->ShowInactive();
      } else {
        browser->GetWindow()->Show();
      }
    }
    tabs::TabInterface* const tab = tabs::TabInterface::MaybeGetFromContents(page);
    const std::string live = tab ? LiveOf(tab) : std::string();
    // For the wait that follows at once (Navigate).
    opened_live_ = live;
    opened_navigation_ = navigation ? navigation->GetNavigationId() : 0;
    return control::OpenedTab{control::OpenResult::kOpened, TabArchiveIdentity(page), NumberOf(browser), DisplaySpec(address), live};
  }

  control::CloseOutcome CloseTab(const std::string& window, const control::TabRef& ref) override {
    BrowserWindowInterface* const browser = WindowForScript(window);
    tabs::TabInterface* const tab = browser ? NamedTabOf(browser, ref) : nullptr;
    return tab ? CloseAsCommandW(browser, tab) : control::CloseOutcome::kGone;
  }

  control::CloseOutcome ClosePageTab(const std::string& live) override {
    BrowserWindowInterface* window = nullptr;
    tabs::TabInterface* tab = nullptr;
    // Not held through the close, which may destroy the tab.
    {
      const ReachedTab held = FindLive(live);
      window = held.window;
      tab = held.tab;
    }
    return tab ? CloseAsCommandW(window, tab) : control::CloseOutcome::kGone;
  }

  bool MuteTab(const std::string& window, const control::TabRef& ref, bool muted) override {
    BrowserWindowInterface* const browser = WindowForScript(window);
    tabs::TabInterface* const tab = browser ? NamedTabOf(browser, ref) : nullptr;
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
                                    const std::vector<control::TabRef>& refs,
                                    const std::string& space,
                                    const std::string& folder,
                                    bool pin) override {
    BrowserWindowInterface* const browser = WindowForScript(window);
    if (!browser || !CanUseSpaces(browser)) return std::vector<std::string>();
    // The strip is read once, however many ids there are.
    std::map<std::string, tabs::TabInterface*> listed;
    for (tabs::TabInterface* tab : *browser->GetTabStripModel()) {
      if (IsListedTab(tab)) listed.emplace(TabArchiveIdentity(tab->GetContents()), tab);
    }
    std::vector<tabs::TabInterface*> moving;
    for (const control::TabRef& ref : refs) {
      const auto found = listed.find(ref.id);
      if (found == listed.end()) continue;
      tabs::TabInterface* const tab = ref.live.empty() ? found->second : NamedTabOf(browser, ref);
      if (tab) moving.push_back(tab);
    }
    return MoveScriptTabs(browser, moving, space, folder, pin, /*carry_now=*/true);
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

  std::optional<control::PageTabFacts> PageTab(const std::string& profile_dir, const std::string& live) override {
    const ReachedTab held = FindLiveIn(profile_dir, live);
    if (!held.tab) return std::nullopt;
    content::WebContents* const page = held.tab->GetContents();
    control::PageTabFacts facts;
    facts.url = PageAddressOf(page);
    facts.title = base::UTF16ToUTF8(page->GetTitle());
    facts.site = PageSiteOf(page);
    facts.attachable = MayScriptPage(GURL(facts.url), page->GetWebUI() != nullptr);
    facts.loaded = IsLoadedTab(held.tab);
    // The id the DevTools protocol gives the primary main frame, which is what `Page.createIsolatedWorld` names.
    if (content::RenderFrameHost* const frame = page->GetPrimaryMainFrame()) facts.frame = frame->GetDevToolsFrameToken().ToString();
    facts.may_capture = CanCaptureContents(page);
    if (content::RenderWidgetHostView* const view = page->GetRenderWidgetHostView()) facts.device_scale = view->GetDeviceScaleFactor();
    return facts;
  }

  bool TabAway(const std::string& profile_dir, const std::string& live) override {
    tabs::TabInterface* const tab = TabOfLive(live);
    if (!tab || profile_dir.empty() || PlaceOf(tab->GetProfile()) != profile_dir) return false;
    bool in_a_window = false;
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
      in_a_window = browser->GetTabStripModel()->GetIndexOfTab(tab) != TabStripModel::kNoTab;
      return !in_a_window;
    });
    return !in_a_window;
  }

  std::string NewSessionKey() override {
    std::array<uint8_t, 32> bytes;
    base::RandBytes(bytes);
    return base::HexEncode(bytes);
  }

  void ShowTab(const std::string& live) override {
    const ReachedTab held = FindLive(live);
    if (!held.tab) return;
    TabStripModel* const strip = held.window->GetTabStripModel();
    strip->ActivateTabAt(strip->GetIndexOfTab(held.tab));
    if (CanUseSpaces(held.window)) RefreshSpaces(held.window, true);
    held.window->GetWindow()->Show();
  }

  void Navigate(control::PageNavigation navigation, base::OnceCallback<void(control::NavigationResult)> done) override {
    std::erase_if(loads_, [](const std::unique_ptr<PageLoad>& load) { return load->finished(); });
    const ReachedTab held = FindLiveIn(navigation.profile_dir, navigation.live);
    if (!held.tab) return PostNavigationResult(std::move(done), control::NavigationOutcome::kGone, std::string());
    content::WebContents* const page = held.tab->GetContents();
    content::NavigationController& controller = page->GetController();
    using Kind = control::PageNavigation::Kind;
    const Kind kind = navigation.kind;
    if (kind != Kind::kWait && (IsStashed(page) || IsPinUnloaded(held.tab))) {
      return PostNavigationResult(std::move(done), control::NavigationOutcome::kFailed, "The tab is not loaded");
    }
    if ((kind == Kind::kBack && !controller.CanGoBack()) || (kind == Kind::kForward && !controller.CanGoForward())) {
      return PostNavigationResult(std::move(done), control::NavigationOutcome::kNoHistory, std::string());
    }
    loads_.push_back(std::make_unique<PageLoad>(page, navigation.live, std::move(done)));
    PageLoad* const load = loads_.back().get();
    // A step in history: the main frame's navigation among those it started, or none when only a frame moves.
    const auto main_frame = [](const content::NavigationController::WeakNavigationHandleVector& handles) -> int64_t {
      for (const base::WeakPtr<content::NavigationHandle>& handle : handles) {
        if (handle && handle->IsInPrimaryMainFrame()) return handle->GetNavigationId();
      }
      return 0;
    };
    switch (kind) {
      case Kind::kLoad: {
        content::NavigationController::LoadURLParams params{GURL(navigation.url)};
        params.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
        const auto started = controller.LoadURLWithParamsForResult(params);
        if (!started.has_value()) {
          load->Finish(control::NavigationOutcome::kFailed);
        } else {
          load->Expect(started.value() ? started.value()->GetNavigationId() : 0, /*started=*/false);
        }
        break;
      }
      // Known limit: `back`, `forward` and `reload` on a page with unsaved changes can bring Chromium's own "Leave site?" dialog up later, after this call
      // and after the busy checks. If the person has opened a split picker by then, the dialog takes the window's focus, and the picker still drops its blank pane.
      case Kind::kBack:
      case Kind::kForward: {
        load->ExpectHistory();
        const int64_t id = main_frame(kind == Kind::kBack ? controller.GoBack() : controller.GoForward());
        if (id) {
          load->Expect(id, /*started=*/false);
        } else {
          load->ExpectFrame();
        }
        break;
      }
      case Kind::kReload:
        load->ExpectReload();
        controller.Reload(content::ReloadType::NORMAL, /*check_for_repost=*/true);
        break;
      case Kind::kWait:
        // A new tab: its load was started when it was made. Its page may be there already.
        if (!page->IsLoading() && !page->GetLastCommittedURL().is_empty()) {
          load->Loaded();
          load->Finish(control::NavigationOutcome::kLoaded);
        } else {
          load->Expect(opened_live_ == navigation.live ? opened_navigation_ : 0, /*started=*/true);
        }
        break;
    }
  }

  // control::CdpPort: what the read verbs ask of a page. Only a tab a session holds, in a Profile's window, whose page is attached to. A read is bound to the
  // tab's committed document when it opens, and the tab's client sends for it only while that is still the document.
  uint64_t Open(const std::string& profile_dir, const std::string& live) override {
    const ReachedTab held = FindLiveIn(profile_dir, live);
    PageDevToolsClient* const client = held.tab && IsHeld(held.tab) ? ClientOf(held.tab->GetContents()) : nullptr;
    if (!client) return 0;
    const uint64_t opened = client->Open();
    if (opened == 0) return 0;
    reads_.emplace(++last_read_, std::make_pair(client->web_contents()->GetWeakPtr(), opened));
    return last_read_;
  }

  void Send(uint64_t read, const std::string& method, control::Json params, std::function<void(control::CdpReply)> done) override {
    const auto found = reads_.find(read);
    PageDevToolsClient* const client = found == reads_.end() ? nullptr : ClientOf(found->second.first.get());
    if (!client) {
      control::CdpReply gone;
      gone.gone = true;
      gone.error = "The tab is gone.";
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&HandBackIfOpen, weak_.GetWeakPtr(), read, std::move(done), std::move(gone)));
      return;
    }
    client->Send(found->second.second, method, params, base::BindOnce(&HandBackIfOpen, weak_.GetWeakPtr(), read, std::move(done)));
  }

  // The answer goes to the reader only while its read is open here: a read that was closed hears nothing, whatever was on its way.
  static void HandBackIfOpen(base::WeakPtr<BrowserControlHost> host, uint64_t read, std::function<void(control::CdpReply)> to, control::CdpReply reply) {
    if (host && host->reads_.contains(read)) to(std::move(reply));
  }

  void Close(uint64_t read) override {
    const auto found = reads_.find(read);
    if (found == reads_.end()) return;
    // The page may be gone, and its client with it.
    if (PageDevToolsClient* const client = ClientOf(found->second.first.get())) client->Close(found->second.second);
    reads_.erase(found);
    // A tab that was acted on goes on drawing for a while, so that what the act began (a menu closing, a box ticking) is painted before the next look.
    if (auto act = acts_.find(read); act != acts_.end()) {
      base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
          FROM_HERE, base::BindOnce([](base::ScopedClosureRunner) {}, std::move(act->second.drawing)), kDrawnAfterAct);
      acts_.erase(act);
    }
  }

  bool FocusInMainFrame(uint64_t read) override {
    const auto found = reads_.find(read);
    content::WebContents* const page = found == reads_.end() ? nullptr : found->second.first.get();
    if (!page) return false;
    // With no frame focused, a key goes to the main frame's widget.
    content::RenderFrameHost* const focused = page->GetFocusedFrame();
    return !focused || focused == page->GetPrimaryMainFrame();
  }

  void LetGo(uint64_t read, const std::string& method, control::Json params) override {
    const auto found = reads_.find(read);
    if (found == reads_.end()) return;
    if (PageDevToolsClient* const client = ClientOf(found->second.first.get())) client->LetGo(found->second.second, method, params);
  }

  void BeginAct(uint64_t read) override {
    const auto found = reads_.find(read);
    content::WebContents* const page = found == reads_.end() ? nullptr : found->second.first.get();
    PageDevToolsClient* const client = page ? ClientOf(page) : nullptr;
    if (!client) return;
    ActWatch watch;
    // Input reaches a page that draws. This makes a tab that is behind draw and think it is seen, without showing it.
    watch.drawing = page->IncrementCapturerCount(gfx::Size(), /*stay_hidden=*/false, /*stay_awake=*/false, /*is_activity=*/false);
    watch.opened = client->opened();
    for (const download::DownloadItem* item : DownloadsOf(page)) watch.downloads.insert(item->GetGuid());
    acts_.insert_or_assign(read, std::move(watch));
  }

  control::ActEffects Effects(uint64_t read) override {
    control::ActEffects effects;
    const auto found = reads_.find(read);
    const auto act = acts_.find(read);
    content::WebContents* const page = found == reads_.end() ? nullptr : found->second.first.get();
    if (act == acts_.end()) return effects;
    if (!page || !ClientOf(page)) {
      effects.gone = true;
      return effects;
    }
    if (PageDevToolsClient* const client = ClientOf(page)) {
      effects.navigating = client->navigating();
      effects.new_tab = client->opened() != act->second.opened;
    }
    const auto* const scripts = javascript_dialogs::TabModalDialogManager::FromWebContents(page);
    const auto* const dialogs = web_modal::WebContentsModalDialogManager::FromWebContents(page);
    tabs::TabInterface* const tab = tabs::TabInterface::MaybeGetFromContents(page);
    BrowserWindowInterface* const window = tab ? tab->GetBrowserWindowInterface() : nullptr;
    effects.dialog = (scripts && scripts->HasDialogOrPendingDialog()) || (dialogs && dialogs->IsDialogActive()) || (window && HasDialog(window));
    for (const download::DownloadItem* item : DownloadsOf(page)) {
      if (act->second.downloads.contains(item->GetGuid())) continue;
      // Its file has no name yet at first: the name is then made as Chromium will make it, from what the server says, the page and the address.
      const base::FilePath target = item->GetTargetFilePath();
      const base::FilePath file = target.empty() ? net::GenerateFileName(item->GetURL(), item->GetContentDisposition(), /*referrer_charset=*/std::string(),
                                                                         item->GetSuggestedFilename(), item->GetMimeType(), "download")
                                                 : target.BaseName();
      effects.download = file.AsUTF8Unsafe();
      break;
    }
    return effects;
  }

  // The downloads of the page's Profile that this page began.
  static std::vector<download::DownloadItem*> DownloadsOf(content::WebContents* page) {
    download::SimpleDownloadManager::DownloadVector all;
    page->GetBrowserContext()->GetDownloadManager()->GetAllDownloads(&all);
    std::vector<download::DownloadItem*> mine;
    for (download::DownloadItem* item : all) {
      if (content::DownloadItemUtils::GetWebContents(item) == page) mine.push_back(item);
    }
    return mine;
  }

  void After(int64_t ms, std::function<void()> task) override {
    base::OnceClosure run = base::BindOnce(&RunTask, std::move(task));
    if (ms <= 0) {
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, std::move(run));
    } else {
      base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, std::move(run), base::Milliseconds(ms));
    }
  }

  int64_t NowMs() override { return (base::TimeTicks::Now() - base::TimeTicks()).InMilliseconds(); }

  void RenderThemes(bool check, const std::string& only, base::OnceCallback<void(std::optional<config::ThemedStatus>)> done) override {
    ThemedService* service = ThemedService::Get();
    if (!service) {
      std::move(done).Run(std::nullopt);
      return;
    }
    // A check, or a pass of every template or of one: never a Replace or a Leave, which are the person's, from Settings.
    ThemedRunOptions options;
    options.check = check;
    options.only = only;
    service->RunNow(std::move(options), base::BindOnce([](base::OnceCallback<void(std::optional<config::ThemedStatus>)> reply, config::ThemedStatus status) {
                      std::move(reply).Run(std::move(status));
                    }, std::move(done)));
  }

  void LookAtTheme(const std::string& id, scoped_refptr<ControlHost::LookStop> stop, LookReply done) override {
    if (const std::optional<Theme> built_in = ParseTheme(id)) {
      // Read once, at startup: the app's own files do not change.
      if (!ThemeData(*built_in).loaded) {
        return NoLook(control::ErrorCode::kMalformedValue, "The theme does not load: its file, which comes with Crescent, is missing or damaged.", std::move(done));
      }
      UserTheme theme;
      theme.id = id;
      theme.rules = *built_in;
      theme.data = ThemeData(*built_in);
      return DrawLook(theme, config::ThemeStatus(), std::move(stop), std::move(done));
    }
    ConfigService* const config = ConfigService::Get();
    if (!config) return NoLook(control::ErrorCode::kInternal, "This Crescent has no config service to read the theme with.", std::move(done));
    if (config->safe_mode_on()) return NoLook(control::ErrorCode::kNotFound, "Crescent is in safe mode, where no theme of your own is read.", std::move(done));
    config->ReadThemeNow(id, stop, base::BindOnce(&ThemeWasRead, stop, std::move(done)));
  }

  void AddMod(const std::string& source, const std::string& update_id, base::OnceCallback<void(std::string, control::ModAdded)> done) override {
    ModAddRequest request;
    request.source = source;
    request.update_id = update_id;
    AddModFromElsewhere(std::move(request), base::BindOnce(
                                                [](base::OnceCallback<void(std::string, control::ModAdded)> reply, ModAddResult result) {
                                                  control::ModAdded added;
                                                  added.id = result.id;
                                                  added.name = result.name;
                                                  added.hash = result.hash;
                                                  added.from = result.from;
                                                  added.already_waiting = result.already_waiting;
                                                  std::move(reply).Run(result.ok ? std::string() : result.error, std::move(added));
                                                },
                                                std::move(done)));
  }

  std::optional<std::vector<control::ModFacts>> ModStates(const std::string& profile_dir, std::string* folder) override {
    Profile* const profile = LoadedProfile(profile_dir);
    const ModsEngine* const engine = profile ? ModsEngine::ForProfile(profile->GetPath()) : nullptr;
    ConfigService* const config = ConfigService::Get();
    if (!engine || !engine->has_scan() || !config) return std::nullopt;
    *folder = config->config_folder().AsUTF8Unsafe();
    std::vector<control::ModFacts> mods;
    for (const ModStatus& status : engine->Statuses()) mods.push_back({status.id, std::string(config::ModStateName(status.state)), status.on, status.running});
    return mods;
  }

#if BUILDFLAG(IS_MAC)
  void Record(control::RecordAsk ask, RecordReply done) override {
    PageRecordingService* const service = PageRecordingService::Get();
    if (!service) return std::move(done).Run(control::RecordError("unsupported", {}), control::Json());
    constexpr auto kScript = PageRecordingService::Owner::kScript;
    switch (ask.what) {
      case control::RecordAsk::What::kStart: {
        RecordingOptions options;
        options.follow_tool = !ask.window;
        options.longest = base::Seconds(ask.longest_s);
        options.sound = options.pages_sound = ask.sound;
        if (!ask.live.empty()) {
          if (const ReachedTab held = FindLiveIn(ask.profile_dir, ask.live); held.tab) {
            options.page = held.tab->GetContents()->GetWeakPtr();
            options.window = held.window->GetWeakPtr();
          }
        } else if (!control::IsIsolatedPlace(ask.profile_dir)) {
          // What the person sees: the front one of the Profile's windows.
          ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
            if (!IsOpenNormalWindow(browser) || !browser->GetProfile()->IsRegularProfile() || DirOf(browser->GetProfile()) != ask.profile_dir) return true;
            options.window = browser->GetWeakPtr();
            return false;
          });
        }
        // Without one the recorder would look for a window by itself, in any Profile.
        if (!options.window) return std::move(done).Run(control::RecordError("no_window", {}), control::Json());
        return service->Start(kScript, std::move(options), base::BindOnce(&AnswerRecord, std::move(done)));
      }
      case control::RecordAsk::What::kPause:
        return AnswerRecord(std::move(done), service->Pause(kScript));
      case control::RecordAsk::What::kResume:
        return AnswerRecord(std::move(done), service->Resume(kScript));
      case control::RecordAsk::What::kMark:
        return AnswerRecord(std::move(done), service->Mark(kScript, ask.name));
      case control::RecordAsk::What::kStatus:
        return AnswerRecord(std::move(done), service->Status(kScript));
      case control::RecordAsk::What::kCancel:
        return service->Cancel(kScript, base::BindOnce(&AnswerRecord, std::move(done)));
      case control::RecordAsk::What::kRestart:
        return service->Restart(kScript, base::BindOnce(&AnswerRecord, std::move(done)));
      case control::RecordAsk::What::kStop:
        return service->Stop(kScript, ask.raw ? std::nullopt : std::optional(VideoOf(ask)), base::BindOnce(&AnswerVideo, std::move(done), ask.raw));
      case control::RecordAsk::What::kFinish:
        return service->Finish(kScript, ask.id, VideoOf(ask), base::BindOnce(&AnswerVideo, std::move(done), false));
      case control::RecordAsk::What::kList:
        return service->List(kScript, base::BindOnce(&AnswerRecordings, std::move(done)));
    }
  }
  bool StopScriptFilm() override {
    if (!ScriptFilms()) return false;
    PageRecordingService::Get()->Stop(PageRecordingService::Owner::kScript, std::nullopt, base::DoNothing());
    return true;
  }
  bool ScriptFilms() override {
    const PageRecordingService* const service = PageRecordingService::Get();
    const std::optional<PageRecordingService::Running> running = service ? service->running() : std::nullopt;
    return running && running->owner == PageRecordingService::Owner::kScript;
  }
#endif

  void ShowSessions(const std::vector<control::HeldTab>& tabs, size_t sessions, const std::vector<std::string>& places) override {
    held_.clear();
    for (const control::HeldTab& tab : tabs) held_.emplace(tab.profile_dir, tab.live);
    // From the first session on, a held tab that is moved, or given another page, keeps its mark at once.
    if (!held_.empty() && !tracker_) {
      tracker_ = std::make_unique<BrowserTabStripTracker>(this, nullptr);
      tracker_->Init();
    }
    contexts_.Keep(places);
    // While a page is being opened nothing is attached: a task of its own does that (OnTabStripModelChanged).
    if (!taking_) Mark();
    SetScriptSessionCount(sessions);
  }

  // TakePageForScript (script_marks.h).
  bool TakePage(content::WebContents* opener, std::unique_ptr<content::WebContents>& page, const GURL& address) {
    tabs::TabInterface* const from = tabs::TabInterface::MaybeGetFromContents(opener);
    PageDevToolsClient* const client = from && IsHeld(from) ? ClientOf(opener) : nullptr;
    // Asked first, whatever comes after: the activation is spent by any opening.
    if (!client || !client->OpensForScript()) return false;
    BrowserWindowInterface* const browser = from->GetBrowserWindowInterface();
    ControlService* const service = ControlService::OfBrowser();
    const std::string live = LiveOf(from);
    if (!service || !browser || !IsOpenNormalWindow(browser) || !browser->GetProfile()->IsRegularProfile() || page->GetBrowserContext() != browser->GetProfile()) return false;
    if (!IsAddressOfATab(address) || !service->MayTakeOpened(live)) return false;
    // As OpenScriptTab adds one: in the Space the window shows, the first of the Today tabs, behind the one in front. Marked before it is in the window, so nothing
    // the person saved is offered in it from its first load.
    content::WebContents* const added = page.get();
    if (CanUseSpaces(browser)) {
      if (const std::string space = ActiveSpace(browser); !space.empty()) SetTabSpace(added, space);
    }
    SetScriptPage(added, true);
    added->WasHidden();  // it was made to be shown
    TabStripModel* const strip = browser->GetTabStripModel();
    const base::AutoReset<bool> taking(&taking_, true);
    strip->InsertWebContentsAt(strip->IndexOfFirstNonPinnedTab(), std::move(page), AddTabTypes::ADD_NONE);
    tabs::TabInterface* const tab = tabs::TabInterface::MaybeGetFromContents(added);
    if (!tab || !service->TakeOpened(live, LiveOf(tab), TabArchiveIdentity(added))) {
      // No tab of the session after all: the person's, so in front.
      SetScriptPage(added, false);
      if (tab) strip->ActivateTabAt(strip->GetIndexOfTab(tab));
    }
    if (CanUseSpaces(browser)) RefreshSpaces(browser, false);
    return true;
  }

  // BrowserCollectionObserver: a private or Guest browser added while a question about handing over a tab is up takes the question away. A window that is
  // restored from the Dock later is not looked at.
  void OnBrowserCreated(BrowserWindowInterface* browser) override {
    if (browser->GetProfile()->IsRegularProfile()) return;
    if (IsScriptContext(browser->GetProfile())) {
      // A script's own, not a private window of the person's. The window is still being made.
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&TitleThrowaway, NumberOf(browser)));
      return;
    }
    if (ControlService* const service = ControlService::OfBrowser()) service->PrivateWindowAdded();
  }

  // TabStripModelObserver:
  void OnTabStripModelChanged(TabStripModel* strip, const TabStripModelChange& change, const TabStripSelectionChange& selection) override {
    // With no session only a tab coming in is looked at: one that was between two windows when the last session ended still shows its mark.
    if (held_.empty() && change.type() != TabStripModelChange::kInserted) return;
    if (const std::string place = ScriptContextPlace(strip->profile()); !place.empty() && change.type() != TabStripModelChange::kSelectionOnly) {
      // Once this change is over: a tab that came is the session's, and with the last window the session ends.
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&BrowserControlHost::TellThrowaway, weak_.GetWeakPtr(), place));
    }
    if (change.type() == TabStripModelChange::kReplaced) {
      // A discard or a swap puts another page in the tab: the mark goes with the tab, and what waited for the old page is over.
      const TabStripModelChange::Replace* const replace = change.GetReplace();
      if (!replace->tab || !IsHeld(replace->tab)) return;
      for (const std::unique_ptr<PageLoad>& load : loads_) {
        if (!load->finished() && load->web_contents() == replace->old_contents) load->Fail("The page was replaced");
      }
      SetScriptPage(replace->old_contents, false);
      SetScriptPage(replace->new_contents, true);
      // Another page in the tab: what a snapshot of the old one held no longer stands for anything.
      TellNewDocument(LiveOf(replace->tab));
    } else if (change.type() == TabStripModelChange::kInserted) {
      for (const TabStripModelChange::ContentsWithIndex& inserted : change.GetInsert()->contents) {
        if (inserted.tab) SetScriptPage(inserted.contents, IsHeld(inserted.tab) || (taking_ && IsScriptPage(inserted.contents)));
      }
    } else if (change.type() != TabStripModelChange::kRemoved) {
      return;
    }
    // What is attached to the pages is brought up to date from a task of its own.
    if (std::exchange(refresh_posted_, true)) return;
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&BrowserControlHost::Refresh, weak_.GetWeakPtr()));
  }

 private:
  // The window of a throwaway session that starts, with its context, not shown yet.
  BrowserWindowInterface* NewThrowaway(const std::string& place) {
    Profile* const owner = LoadedProfile(control::OwnerOf(place));
    Profile* const profile = owner ? contexts_.Make(owner, place) : nullptr;
    if (!profile) return nullptr;
    BrowserWindowInterface* const window = CreateBrowserWindow(BrowserWindowCreateParams(*profile, /*from_user_gesture=*/true));
    if (window) {
      TitleThrowaway(NumberOf(window));
    } else {
      contexts_.End(place);
    }
    return window;
  }

  void TellThrowaway(const std::string& place) {
    // A tab the person drags is in no window for a while.
    const bool away = std::ranges::any_of(held_, [this, &place](const auto& held) { return held.first == place && TabAway(place, held.second); });
    if (ControlService* const service = ControlService::OfBrowser()) service->ThrowawayChanged(place, away || ThrowawayWindow(place));
  }

  // Closes a tab of `browser` as ⌘W would, and says what became of it, all within this call: a script's close never waits. The tab is looked at again here, as
  // the close is about to run, whoever holds it and however the caller named it, and nothing is done to a pane of a split view, to a pin (the open copy of one,
  // or the copy that waits unloaded), to a tab whose page asks before it is left or has an unload handler to run, or to a tab of a window that is itself
  // closing and waits on one of its pages. Such a close would end later, after the page or the person had changed the tab.
  control::CloseOutcome CloseAsCommandW(BrowserWindowInterface* browser, tabs::TabInterface* tab) {
    TabStripModel* const strip = browser->GetTabStripModel();
    content::WebContents* const contents = tab->GetContents();
    if (tab->IsSplit()) return control::CloseOutcome::kInSplit;
    if (tab->IsPinned()) return control::CloseOutcome::kPinned;
    // The window is on its way out (UnloadController::is_attempting_to_close_browser): a tab taken from it now would not be in what is saved for restore.
    if (UnloadController::From(browser)->is_attempting_to_close_browser()) return control::CloseOutcome::kWouldAsk;
    // The strip's own test for a close that goes on later (TabStripModel::ShouldRunUnloadListenerBeforeClosing).
    if (contents->NeedToFireBeforeUnloadOrUnloadEvents() || strip->delegate()->ShouldRunUnloadListenerBeforeClosing(contents)) return control::CloseOutcome::kWouldAsk;
    const base::WeakPtr<tabs::TabInterface> left = tab->GetWeakPtr();
    // As ⌘W: the tab leaves the strip in this task.
    strip->CloseWebContents(contents, TabCloseTypes::CLOSE_USER_GESTURE | TabCloseTypes::CLOSE_CREATE_HISTORICAL_TAB);
    if (!left || strip->GetIndexOfTab(left.get()) == TabStripModel::kNoTab) return control::CloseOutcome::kClosed;
    // Still there: the browser did not close it, and none is left under way for a script to follow.
    return control::CloseOutcome::kWouldAsk;
  }

  // Never one of a private or Guest window, whose Profile has the path of a directory and no place.
  bool IsHeld(tabs::TabInterface* tab) const {
    const std::string place = PlaceOf(tab->GetProfile());
    return !place.empty() && held_.contains({place, LiveOf(tab)});
  }

  void Refresh() {
    refresh_posted_ = false;
    Mark();
  }

  // Marks the pages of the held tabs, and attaches to the loaded ones.
  void Mark() {
    std::vector<std::unique_ptr<PageDevToolsClient>> attached;
    std::set<std::pair<std::string, std::string>> seen;
    const auto attach = [this, &attached](content::WebContents* page, const std::string& live) {
      const auto kept = std::ranges::find_if(clients_, [page](const std::unique_ptr<PageDevToolsClient>& client) {
        return client && client->web_contents() == page;
      });
      attached.push_back(kept == clients_.end() ? std::make_unique<PageDevToolsClient>(page, base::BindRepeating(&TellNewDocument, live)) : std::move(*kept));
    };
    ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
      const std::string dir = PlaceOf(browser->GetProfile());
      if (dir.empty()) return true;
      for (tabs::TabInterface* tab : *browser->GetTabStripModel()) {
        content::WebContents* const page = tab->GetContents();
        // The one tab the session holds, of its own Profile: never another copy of a pin.
        const bool is_held = IsHeld(tab);
        SetScriptPage(page, is_held);
        if (!is_held) continue;
        seen.emplace(dir, LiveOf(tab));
        if (IsLoadedTab(tab)) attach(page, LiveOf(tab));
      }
      return true;
    });
    // A tab the person is dragging is in no window, and still held: its page keeps what it has.
    for (const auto& [dir, live] : held_) {
      if (seen.contains({dir, live}) || !TabAway(dir, live)) continue;
      content::WebContents* const page = TabOfLive(live)->GetContents();
      SetScriptPage(page, true);
      attach(page, live);
    }
    // What is no longer held is let go of here.
    clients_ = std::move(attached);
    // A read of a page that is let go of has no page now: it is answered "gone" until the reader closes it.
    for (auto& open : reads_) {
      content::WebContents* const page = open.second.first.get();
      if (std::ranges::none_of(clients_, [page](const std::unique_ptr<PageDevToolsClient>& client) { return client && client->web_contents() == page; })) open.second.first = nullptr;
    }
  }

  // The attached client of this page, when a session holds its tab.
  PageDevToolsClient* ClientOf(content::WebContents* page) const {
    if (!page) return nullptr;
    for (const std::unique_ptr<PageDevToolsClient>& client : clients_) {
      if (client && client->web_contents() == page) return client.get();
    }
    return nullptr;
  }

  std::unique_ptr<ControlPrompt> prompt_;
  ScriptContexts contexts_;
  std::set<std::pair<std::string, std::string>> held_;  // Profile directory or place, and tab, of the sessions
  std::unique_ptr<BrowserTabStripTracker> tracker_;
  bool refresh_posted_ = false;
  bool taking_ = false;  // TakePage is adding a page, which has its mark and is not held yet
  std::vector<std::unique_ptr<PageLoad>> loads_;
  std::vector<std::unique_ptr<PageDevToolsClient>> clients_;  // of the tabs the sessions hold that are loaded
  // The reads that are open: the page, and the client's own number for the read.
  std::map<uint64_t, std::pair<base::WeakPtr<content::WebContents>, uint64_t>> reads_;  // weak: a tab may close in the middle of an act
  // The reads that act: what keeps the page drawing, and what there was before the act.
  struct ActWatch {
    ActWatch();
    ActWatch(ActWatch&&);
    ActWatch& operator=(ActWatch&&);
    ~ActWatch();
    base::ScopedClosureRunner drawing;
    uint64_t opened = 0;
    std::set<std::string> downloads;
  };
  static constexpr base::TimeDelta kDrawnAfterAct = base::Seconds(3);
  std::map<uint64_t, ActWatch> acts_;
  uint64_t last_read_ = 0;
  std::string opened_live_;        // the tab OpenTab made last, and its load's navigation
  int64_t opened_navigation_ = 0;
  base::ScopedObservation<GlobalBrowserCollection, BrowserCollectionObserver> browsers_{this};
  base::WeakPtrFactory<BrowserControlHost> weak_{this};
};

BrowserControlHost::ActWatch::ActWatch() = default;
BrowserControlHost::ActWatch::ActWatch(ActWatch&&) = default;
BrowserControlHost::ActWatch& BrowserControlHost::ActWatch::operator=(ActWatch&&) = default;
BrowserControlHost::ActWatch::~ActWatch() = default;

BrowserControlHost::BrowserControlHost(std::string control_folder) : contexts_(std::move(control_folder)) {
  if (GlobalBrowserCollection* const browsers = GlobalBrowserCollection::GetInstance()) browsers_.Observe(browsers);
}
BrowserControlHost::~BrowserControlHost() = default;

// The person's Stop on a page, and Stop all scripts (script_marks.h).
void StopScriptsOnPage(content::WebContents* page) {
  tabs::TabInterface* const tab = tabs::TabInterface::MaybeGetFromContents(page);
  if (ControlService* const service = ControlService::OfBrowser(); service && tab) service->StopTab(LiveOf(tab), PageSiteOf(page));
}

void StopEveryScript() {
  if (ControlService* const service = ControlService::OfBrowser()) service->StopAllScripts();
}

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
  control::ControlPaths paths;
  paths.user_data_dir = user_data_dir.value();
  auto host = std::make_unique<BrowserControlHost>(paths.ControlFolder());
  // The host goes with the service, and StopControlService takes this back before that.
  SetScriptPageTaker(base::BindRepeating(&BrowserControlHost::TakePage, base::Unretained(host.get())));
  options.host = std::move(host);
  if (ConfigService* const config_service = ConfigService::Get()) options.config = config_service->AsWeakPtr();
  options.read_version = base::BindRepeating(&ConfigService::AppVersion);
#if BUILDFLAG(IS_MAC)
  // On Linux there is no store that keeps a secret from another program of the person, so the file is plain there.
  options.grants_keys = KeychainGrantsKeys(user_data_dir.StripTrailingSeparators().value());
#endif
  BrowserControlService() = std::make_unique<ControlService>(std::move(options));
  ControlService::SetOfBrowser(BrowserControlService().get());
  ScriptStops stops;
  stops.page = base::BindRepeating(&StopScriptsOnPage);
  stops.all = base::BindRepeating(&StopEveryScript);
  SetScriptStops(std::move(stops));
  BrowserControlService()->Start();
}

void StopControlService() {
  if (!BrowserControlService()) return;
  SetScriptStops(ScriptStops());
  SetScriptPageTaker(ScriptPageTaker());
  ControlService::SetOfBrowser(nullptr);
  BrowserControlService()->Stop();
  BrowserControlService().reset();
}

}  // namespace crescent
