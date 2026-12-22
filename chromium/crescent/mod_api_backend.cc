// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/mod_api_backend.h"

#include "crescent/mod_manifest_handler.h"
#include "crescent/mod_widgets_profile.h"
#include "extensions/browser/extension_registry.h"
#include "extensions/common/extension.h"

#include <string>
#include <utility>
#include <vector>

#include "base/no_destructor.h"
#include "base/time/time.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/prefs/pref_service.h"
#include "components/sessions/content/session_tab_helper.h"
#include "components/sessions/core/session_id.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "crescent/browsing_actions.h"
#include "crescent/change_origin.h"
#include "crescent/command_bar.h"
#include "crescent/folder_registry.h"
#include "crescent/pages_profile.h"
#include "crescent/pages_service.h"
#include "crescent/prism_views.h"
#include "crescent/theme_vars_handler.h"
#include "crescent/theme_vars_policy.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_registry.h"
#include "url/gurl.h"
#include <native/core/config/mod_api_refusals.h>
#include <native/core/config/openable_address.h>

namespace crescent {

namespace {

// What was last reported for each window, for the draft rule (ActiveSpaceMemory). One for the browser: window numbers are unique across Profiles. UI thread.
ActiveSpaceMemory& Memory() {
  static base::NoDestructor<ActiveSpaceMemory> memory;
  return *memory;
}

// Milliseconds on a clock that never goes back.
int64_t Now() { return (base::TimeTicks::Now() - base::TimeTicks()).InMilliseconds(); }

ModApiWindowFacts FactsOf(BrowserWindowInterface* browser, Profile* original) {
  ModApiWindowFacts facts;
  facts.in_this_profile = browser->GetProfile()->GetOriginalProfile() == original;
  facts.off_the_record = browser->GetProfile()->IsOffTheRecord();
  facts.normal_type = browser->GetType() == BrowserWindowInterface::TYPE_NORMAL;
  facts.delete_scheduled = browser->IsDeleteScheduled();
  facts.closing_all = browser->GetTabStripModel()->closing_all();
  return facts;
}

}  // namespace

BrowserModApiBackend::BrowserModApiBackend(Profile* profile, content::WebContents* sender, std::string actor, std::string extension_id, config::ModActionLimit* limit)
    : profile_(profile->GetOriginalProfile()), sender_(sender), actor_(std::move(actor)), extension_id_(std::move(extension_id)), limit_(limit) {}

BrowserModApiBackend::~BrowserModApiBackend() = default;

// static
bool BrowserModApiBackend::IsListedWindow(BrowserWindowInterface* browser, Profile* profile) {
  return ModApiWindowListed(FactsOf(browser, profile->GetOriginalProfile()));
}

// static
base::DictValue BrowserModApiBackend::ThemeNow(Profile* profile) {
  Profile* original = profile->GetOriginalProfile();
  // The Space of the regular window of this Profile used last. Not the Space Crescent's own windows record as shown: a Private window being activated sets that
  // one to none, and a script must not be told of it.
  std::vector<BrowserWindowInterface*> windows;
  std::vector<ModApiWindowFacts> facts;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
    windows.push_back(browser);
    facts.push_back(FactsOf(browser, original));
    return true;
  });
  const int first = FirstListedWindow(facts);
  const std::string space = first < 0 ? std::string() : ActiveSpace(windows[static_cast<size_t>(first)]);
  return ThemeVariablesDict(SpaceThemeTokens(original, space));
}

// static
base::ListValue BrowserModApiBackend::SpacesNow(Profile* profile) {
  Profile* original = profile->GetOriginalProfile();
  return SpacesListValue(original->GetPrefs()->GetDict(kWorkspaceRegistryPref), original->GetPath().BaseName().AsUTF8Unsafe());
}

// static
BrowserWindowInterface* BrowserModApiBackend::WindowOf(content::WebContents* contents) {
  // As Chromium answers the page's own chrome.windows.getCurrent(): also for a side panel, which is no tab.
  if (BrowserWindowInterface* host = WindowOfExtensionPage(contents)) return host;
  // A tab, or a popup: the number Chromium keeps for the window that holds it, which is also what chrome.windows gives.
  const SessionID window_id = sessions::SessionTabHelper::IdForWindowContainingTab(contents);
  return window_id.is_valid() ? BrowserWindowInterface::FromSessionID(window_id) : nullptr;
}

// static
base::DictValue BrowserModApiBackend::ThemeFor(Profile* profile, content::WebContents* contents) {
  if (!contents) return ThemeNow(profile);
  BrowserWindowInterface* owner = WindowOf(contents);
  // A page with no window found is told what the Profile shows, not the look of a Private window's Space.
  if (!owner) return ThemeNow(profile);
  return ThemeVariablesDict(ThemeTokensForContents(contents, owner));
}

// static
std::string BrowserModApiBackend::ListedActiveSpaceOf(BrowserWindowInterface* browser) {
  if (!CanUseSpaces(browser)) {
    Memory().Forget(browser->GetSessionID().id());
    return std::string();
  }
  Profile* profile = browser->GetProfile();
  return Memory().Resolve(profile->GetPrefs()->GetDict(kWorkspaceRegistryPref), browser->GetSessionID().id(), ActiveSpace(browser));
}

// static
void BrowserModApiBackend::ForgetWindow(int window_id) { Memory().Forget(window_id); }

base::DictValue BrowserModApiBackend::ThemeGet() { return ThemeFor(profile_, sender_); }

base::ListValue BrowserModApiBackend::SpacesList() { return SpacesNow(profile_); }

// ---- pages ----

bool BrowserModApiBackend::PagesReady() {
  // Asking makes the service, which reads pages/.
  PagesService* pages = PagesServiceFor(profile_);
  return !pages || pages->loaded();
}

base::ListValue BrowserModApiBackend::PagesList() {
  PagesService* pages = PagesServiceFor(profile_);
  return pages ? pages->ModPages(actor_) : base::ListValue();
}

std::string BrowserModApiBackend::PagesSetSection(const std::string& page, const std::string& section, const base::DictValue& data) {
  PagesService* pages = PagesServiceFor(profile_);
  if (!pages) return "NOT_AVAILABLE: there are no pages here";
  return pages->SetModSection(actor_, page, section, data);
}

// ---- widgets ----

std::string BrowserModApiBackend::WidgetsSet(const std::string& widget_id, config::ModWidgetContent content) {
  ProfileWidgets* widgets = ProfileWidgets::For(profile_);
  extensions::ExtensionRegistry* registry = extensions::ExtensionRegistry::Get(profile_);
  const extensions::Extension* extension = registry ? registry->enabled_extensions().GetByID(extension_id_) : nullptr;
  const extensions::ModManifestInfo* manifest = extension ? extensions::ModManifestInfo::Get(extension) : nullptr;
  if (!widgets || !manifest) return "NOT_AVAILABLE: the sidebar has no line for this caller";
  config::ModWidgetOwner owner;
  owner.extension_id = extension_id_;
  owner.mod_id = manifest->mod_id;
  owner.mod_name = extension->name();
  owner.declared = manifest->widgets;
  return widgets->Set(owner, widget_id, std::move(content));
}

std::string BrowserModApiBackend::WidgetsRefused() {
  ProfileWidgets* widgets = ProfileWidgets::For(profile_);
  return widgets ? widgets->Count(extension_id_) : std::string();
}

ModApiBackend::ActiveSpaceAnswer BrowserModApiBackend::SpacesGetActive(int window_id) {
  ActiveSpaceAnswer answer;
  BrowserWindowInterface* found = nullptr;
  // Most recently used first: the window a missing windowId means is the first listed one.
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
    if (!IsListedWindow(browser, profile_)) return true;
    if (window_id != kModApiWindowIdCurrent && browser->GetSessionID().id() != window_id) return true;
    found = browser;
    return false;
  });
  if (!found) return answer;
  answer.window_id = found->GetSessionID().id();
  answer.draft = CanUseSpaces(found) && IsDraftSpaceId(found->GetProfile()->GetPrefs()->GetDict(kWorkspaceRegistryPref), ActiveSpace(found));
  answer.space = ListedActiveSpaceOf(found);
  answer.kind = answer.space.empty() ? ActiveSpaceAnswer::Kind::kNoSpaces : ActiveSpaceAnswer::Kind::kSpace;
  return answer;
}

std::vector<BrowserWindowInterface*> BrowserModApiBackend::ListedWindows() const {
  std::vector<BrowserWindowInterface*> windows;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
    if (IsListedWindow(browser, profile_)) windows.push_back(browser);
    return true;
  });
  return windows;
}

BrowserWindowInterface* BrowserModApiBackend::ListedWindow(int window_id) const {
  for (BrowserWindowInterface* browser : ListedWindows()) {
    if (window_id == kModApiWindowIdCurrent || browser->GetSessionID().id() == window_id) return browser;
  }
  return nullptr;
}

std::vector<ModTab> BrowserModApiBackend::Tabs() {
  // No pin sync is run first (FlushPinSync works on every Profile): a read answers from what is there now.
  std::vector<ModTab> tabs;
  for (BrowserWindowInterface* browser : ListedWindows()) {
    const bool spaces = CanUseSpaces(browser);
    TabStripModel* model = browser->GetTabStripModel();
    for (int i = 0; i < model->count(); ++i) {
      tabs::TabInterface* tab = model->GetTabAtIndex(i);
      if (!IsListedTab(tab)) continue;
      content::WebContents* contents = tab->GetContents();
      const SessionID tab_id = sessions::SessionTabHelper::IdForTab(contents);
      if (!tab_id.is_valid()) continue;
      ModTab found;
      found.tab_id = tab_id.id();
      found.window_id = browser->GetSessionID().id();
      found.pinned = tab->IsPinned();
      found.favorite = found.pinned && IsFavorite(contents);
      if (spaces && !found.favorite) found.space = SpaceForTab(browser, tab);
      if (found.pinned && !found.favorite) found.folder = TabFolder(contents);
      found.split = SplitOf(tab);
      found.id = TabArchiveIdentity(contents);
      // A page that is not loaded stands in for the address it was saved at, as the command line reads it.
      const bool stashed = IsStashed(contents) && SavedURL(contents).is_valid();
      found.url = (stashed ? SavedURL(contents) : contents->GetVisibleURL()).spec();
      if (!stashed) found.committed_url = contents->GetLastCommittedURL().spec();
      found.saved_url = AddressPinningWouldSave(contents).spec();
      found.grouped = tab->GetGroup().has_value();
      tabs.push_back(std::move(found));
    }
  }
  return tabs;
}

std::vector<ModPin> BrowserModApiBackend::Pins() {
  std::vector<std::string> spaces;
  for (const base::Value& space : SpacesNow(profile_)) {
    if (const std::string* id = space.GetDict().FindString("id")) spaces.push_back(*id);
  }
  ProfileOrganization read = ReadProfileOrganization(profile_, ListedWindows(), spaces);
  std::vector<ModPin> pins;
  for (BrowsingPin& from : read.pins) {
    ModPin pin;
    pin.id = std::move(from.id);
    pin.space = std::move(from.space);
    pin.folder = std::move(from.folder);
    // What is saved with the pin, never the page the tab shows now: that is chrome.tabs's to tell, under its own permission.
    pin.url = std::move(from.saved_url);
    pin.title = std::move(from.saved_title);
    pin.name = std::move(from.name);
    pin.favorite = from.favorite;
    pins.push_back(std::move(pin));
  }
  return pins;
}

std::vector<ModFolder> BrowserModApiBackend::Folders() {
  // From the folders' own record: the pins are not read.
  std::vector<ModFolder> folders;
  const PrefService* const prefs = profile_->GetPrefs();
  const base::DictValue& data = prefs->GetDict(kSidebarFoldersPref);
  if (data.empty() || !IsValidSidebarFolders(data, prefs->GetDict(kWorkspaceRegistryPref))) return folders;
  for (const base::Value& value : *data.FindList("folders")) {
    const base::DictValue& record = value.GetDict();
    ModFolder folder;
    folder.id = *record.FindString("id");
    folder.name = *record.FindString("name");
    folder.space = *record.FindString("space_id");
    folder.parent = *record.FindString("parent_id");
    folder.name_from_page = IsSidebarFolderNameFromFeed(record);
    folders.push_back(std::move(folder));
  }
  return folders;
}

bool BrowserModApiBackend::MayOpen(const std::string& url) {
  const GURL address(url);
  return address.is_valid() && address.SchemeIsHTTPOrHTTPS() && !address.has_username() && !address.has_password() && address.spec().size() <= config::kMaxPinAddressBytes;
}

bool BrowserModApiBackend::MayAct() { return limit_ && limit_->Allows(extension_id_, Now()); }

void BrowserModApiBackend::Acted() {
  if (limit_) limit_->Count(extension_id_, Now());
}

bool BrowserModApiBackend::Busy() {
  // Listed windows only: what a Private window is doing must not change any answer.
  for (BrowserWindowInterface* browser : ListedWindows()) {
    if (IsBlankSplitPickerShowing(browser)) return true;
  }
  return false;
}

int BrowserModApiBackend::OpenTab(const std::string& url, const std::string& space, bool active) {
  BrowserWindowInterface* browser = ListedWindow(kModApiWindowIdCurrent);
  if (!browser) return -1;
  const ScopedChangeOrigin origin(ChangeActor::kScript, actor_);
  content::WebContents* contents = OpenScriptTab(browser, GURL(url), CanUseSpaces(browser) ? space : std::string(), /*new_window=*/false, active, [] {}, nullptr);
  if (!contents) return -1;
  const SessionID tab_id = sessions::SessionTabHelper::IdForTab(contents);
  return tab_id.is_valid() ? tab_id.id() : -1;
}

std::string BrowserModApiBackend::PinTab(int tab_id, const std::string& space, const std::string& folder) {
  for (BrowserWindowInterface* browser : ListedWindows()) {
    TabStripModel* model = browser->GetTabStripModel();
    for (int i = 0; i < model->count(); ++i) {
      tabs::TabInterface* tab = model->GetTabAtIndex(i);
      if (!IsListedTab(tab) || sessions::SessionTabHelper::IdForTab(tab->GetContents()).id() != tab_id) continue;
      // What Move To is never given, asked of the tab as it is now.
      if (tab->GetSplit() || tab->GetGroup().has_value() || tab->IsPinned()) return std::string();
      const ScopedChangeOrigin origin(ChangeActor::kScript, actor_);
      // Not carried to the other windows here: that pass is every Profile's.
      const std::vector<std::string> done = MoveScriptTabs(browser, {tab}, space, folder, /*pin=*/true, /*carry_now=*/false);
      return done.empty() ? std::string() : done.front();
    }
  }
  return std::string();
}

bool BrowserModApiBackend::SwitchSpace(int window_id, const std::string& space) {
  BrowserWindowInterface* browser = ListedWindow(window_id);
  if (!browser || !CanUseSpaces(browser)) return false;
  const ScopedChangeOrigin origin(ChangeActor::kScript, actor_);
  return crescent::SwitchSpace(browser, space);
}

}  // namespace crescent
