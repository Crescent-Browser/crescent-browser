// Copyright 2026 Crescent Authors. MIT License.
// chrome://crescent-start, the empty page a new tab and an empty Space show:
// the Space's colours and nothing else (crescent/start_page_policy.h). Page
// files live in chromium/crescent/start_page/ and are embedded at build time.
#include "crescent/start_page.h"

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/functional/bind.h"
#include "base/memory/ref_counted_memory.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/task/sequenced_task_runner.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "base/unguessable_token.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/ui/startup/startup_browser_creator.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/common/url_constants.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/omnibox/browser/omnibox_text_util.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/invalidate_type.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_user_data.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_ui.h"
#include "content/public/browser/web_ui_controller.h"
#include "content/public/browser/web_ui_data_source.h"
#include "content/public/browser/web_ui_message_handler.h"
#include "content/public/browser/webui_config.h"
#include "content/public/browser/webui_config_map.h"
#include "content/public/common/url_constants.h"
#include "crescent/appearance.h"
#include "crescent/pages_ui.h"
#include "crescent/command_bar.h"
#include "crescent/config_service.h"
#include "crescent/pages_profile.h"
#include "crescent/pages_service.h"
#include "crescent/start_pages.h"
#include "crescent/start_pages_profile.h"
#include "crescent/start_slot.h"
#include "crescent/prism_mark.h"
#include "crescent/prism_views.h"
#include "crescent/start_page_policy.h"
#include "crescent/start_page_resources.h"
#include "crescent/theme_vars_handler.h"
#if !BUILDFLAG(IS_WIN)
#include "crescent/mods_engine.h"
#endif
#include "crescent/workspace_commands.h"
#include "crescent/workspace_registry.h"
#include "third_party/blink/public/common/input/web_input_event.h"
#include "third_party/blink/public/common/input/web_keyboard_event.h"
#include "ui/base/page_transition_types.h"
#include "ui/gfx/codec/png_codec.h"

namespace crescent {
namespace {

// --- Resources ---------------------------------------------------------------

std::string_view RequestPath(std::string_view path) {
  path = path.substr(0, path.find_first_of("?#"));
  return path.empty() ? std::string_view("start.html") : path;
}

const start_page::Resource* FindResource(std::string_view path) {
  for (const auto& resource : start_page::kResources)
    if (resource.path == RequestPath(path)) return &resource;
  return nullptr;
}

// The Prism mark as a picture: the tab's favicons (the page itself shows no mark).
int MarkSize(std::string_view path) {
  path = RequestPath(path);
  if (path == "favicon.png") return 32;
  if (path == "favicon-32.png") return 64;
  return 0;
}

bool ShouldHandle(const std::string& path) {
  return IsNamedPageRequest(path) || FindResource(path) || MarkSize(path) || IsThemeVarsCssPath(path);
}

// What this data source serves at a path is the same for every Profile: it takes none (a request does not say who asks, and another trusted page can load any file
// or picture here), so nothing of a person's choices, such as the Spectrum or Mono mark, is in one.
void HandleRequest(const std::string& path, content::WebUIDataSource::GotDataCallback callback) {
  // chrome://crescent-start/?page=<name> shows a page of your own in the empty page's place (crescent/pages_ui.h); its files are the same for everyone too.
  if (IsNamedPageRequest(path)) {
    ServeNamedPageFile(path, std::move(callback));
    return;
  }
  // theme.css: the --crescent-* variables with fixed values, the same for every Profile and Space. A request for a file does not say who asks (chrome://version
  // may link this host's stylesheet), so nothing of a person's look is served here; it comes through the page's own handler (crescent/theme_vars_handler.h).
  if (IsThemeVarsCssPath(path)) {
    std::move(callback).Run(base::MakeRefCounted<base::RefCountedString>(ThemeVarsFallbackCss()));
    return;
  }
  if (const int size = MarkSize(path)) {
    // The Spectrum mark, whatever the Profile chose: an adaptive mark belongs to the browser's own chrome.
    auto png = gfx::PNGCodec::EncodeBGRASkBitmap(
        BuildPrismMarkBitmap(AppearanceMode::kSpectrum, size, SK_ColorTRANSPARENT), false);
    std::move(callback).Run(base::MakeRefCounted<base::RefCountedBytes>(
        png.value_or(std::vector<uint8_t>())));
    return;
  }
  std::move(callback).Run(
      base::MakeRefCounted<base::RefCountedStaticMemory>(FindResource(path)->data));
}

// --- What the page shows -----------------------------------------------------

base::DictValue LookDict(const StartPageLook& look) {
  base::DictValue colors;
  colors.Set("top", StartPageCss(look.top));
  colors.Set("bottom", StartPageCss(look.bottom));
  return base::DictValue().Set("colors", std::move(colors)).Set("dark", look.dark);
}

// Only the tab's Space colours: the page has nothing else to say. Which look is the tab's: ThemeTokensForContents (crescent/theme_vars_handler.h).
base::DictValue PageInfo(content::WebContents* contents) {
  const ThemeTokens tokens = ThemeTokensForContents(contents);
  return base::DictValue().Set("look", LookDict(StartPageLookFor(tokens, tokens.accent)));
}

// --- The mark of a new tab (start_slot.h) -------------------------------------

std::string OwnerOf(Profile* profile) { return profile->GetPath().AsUTF8Unsafe(); }

bool Marked(content::WebContents* contents, const content::NavigationEntry* entry) {
  return entry && HasNewTabMark(OwnerOf(Profile::FromBrowserContext(contents->GetBrowserContext())), entry->GetURL().spec(), entry->GetVirtualURL().spec());
}

void FillIfWaiting(content::WebContents* contents);

// Watches a tab for the person's use of the page. From then on it is an ordinary tab: its own address becomes the page's, which the sidebar, the Archive, sync and a
// saved session all read.
class NewTabWatch : public content::WebContentsObserver, public content::WebContentsUserData<NewTabWatch> {
 public:
  ~NewTabWatch() override = default;

  bool used() const { return used_; }

  // The key just pressed went to the command bar: that was not use of the page, so the mark it took goes back.
  void KeyWentToBar() {
    if (!taken_by_key_) return;
    taken_by_key_ = false;
    content::NavigationController& controller = web_contents()->GetController();
    content::NavigationEntry* entry = controller.GetLastCommittedEntry();
    if (!entry || entry->GetUniqueID() != taken_entry_ || controller.GetEntryCount() > 1 || controller.GetPendingEntry()) return;
    SetOwnAddress(entry, chrome::ChromeUINewTabURLAsGURL());
    used_ = false;
  }

  // content::WebContentsObserver: a key, a press, the start of a scroll or a touch in the page.
  void DidGetUserInteraction(const blink::WebInputEvent& event) override {
    bool key = false;
    if (event.GetType() == blink::WebInputEvent::Type::kRawKeyDown) {
      const auto& pressed = static_cast<const blink::WebKeyboardEvent&>(event);
      const bool command = (pressed.GetModifiers() & (blink::WebInputEvent::kMetaKey | blink::WebInputEvent::kControlKey)) != 0;
      if (!IsPageUseKey(pressed.windows_key_code, command)) return;
      key = true;
    }
    used_ = true;
    taken_by_key_ = false;
    content::NavigationEntry* entry = web_contents()->GetController().GetLastCommittedEntry();
    if (!Marked(web_contents(), entry)) return;
    taken_by_key_ = key;
    taken_entry_ = entry->GetUniqueID();
    SetOwnAddress(entry, GURL(UnmarkedAddress(entry->GetURL().spec())));
  }

  // A tab that waited for the files is filled once its empty page has loaded.
  void DidFinishNavigation(content::NavigationHandle* handle) override {
    if (!handle->IsInPrimaryMainFrame() || !handle->HasCommitted() || handle->IsSameDocument()) return;
    // Posted: nothing is loaded from inside this.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(
        [](base::WeakPtr<content::WebContents> contents) {
          if (contents) FillIfWaiting(contents.get());
        },
        web_contents()->GetWeakPtr()));
  }

 private:
  friend class content::WebContentsUserData<NewTabWatch>;
  explicit NewTabWatch(content::WebContents* contents) : content::WebContentsObserver(contents), content::WebContentsUserData<NewTabWatch>(*contents) {}

  void SetOwnAddress(content::NavigationEntry* entry, const GURL& address) {
    entry->SetVirtualURL(address);
    web_contents()->GetController().NotifyEntryChanged(entry);
    web_contents()->NotifyNavigationStateChanged(content::INVALIDATE_TYPE_URL);
  }

  bool used_ = false;
  bool taken_by_key_ = false;
  int taken_entry_ = 0;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};
WEB_CONTENTS_USER_DATA_KEY_IMPL(NewTabWatch);

// --- Handler -----------------------------------------------------------------

class StartPageHandler : public content::WebUIMessageHandler,
                         public content::WebContentsObserver {
 public:
  explicit StartPageHandler(content::WebContents* contents)
      : content::WebContentsObserver(contents) {}
  StartPageHandler(const StartPageHandler&) = delete;
  StartPageHandler& operator=(const StartPageHandler&) = delete;
  ~StartPageHandler() override = default;

  void RegisterMessages() override {
    web_ui()->RegisterMessageCallback(
        "startPageReady",
        base::BindRepeating(&StartPageHandler::Ready, base::Unretained(this)));
    web_ui()->RegisterMessageCallback(
        "openBar", base::BindRepeating(&StartPageHandler::OpenBar, base::Unretained(this)));
  }

  // content::WebContentsObserver: the theme, light/dark or Space look
  // changed, or the tab came back into view (its Space may have changed).
  void OnColorProviderChanged() override { Update(); }
  void OnVisibilityChanged(content::Visibility visibility) override {
    if (visibility == content::Visibility::VISIBLE) Update();
  }

 private:
  void Ready(const base::ListValue& args) {
    if (args.empty()) return;
    AllowJavascript();
    ResolveJavascriptCallback(args[0], PageInfo(web_ui()->GetWebContents()));
  }
  void OpenBar(const base::ListValue& args) {
    // A typed character, or pasted text: cleaned as the address bar cleans
    // a paste (a URL wrapped across lines, a "javascript:" prefix), then one
    // line of at most 2,048 units.
    const std::string* text = args.empty() ? nullptr : args[0].GetIfString();
    const bool pasted = args.size() > 1 && args[1].is_bool() && args[1].GetBool();
    std::u16string value = text ? base::UTF8ToUTF16(*text) : std::u16string();
    if (pasted) value = omnibox::SanitizeTextForPaste(value);
    if (auto* watch = NewTabWatch::FromWebContents(web_ui()->GetWebContents())) watch->KeyWentToBar();
    OpenCommandBarForStartPage(web_ui()->GetWebContents(), StartPageBarText(value), pasted);
  }
  void Update() {
    if (IsJavascriptAllowed())
      FireWebUIListener("start-page-changed", PageInfo(web_ui()->GetWebContents()));
  }
};

// --- The start page slot (v0.2 step 7, row 21) --------------------------------

const char kStartPagesKey[] = "crescent.start_pages";

StartPages* ExistingStartPages(Profile* profile) { return static_cast<StartPages*>(profile->GetUserData(kStartPagesKey)); }

// The normal tabbed windows' tabs of this Profile.
std::vector<content::WebContents*> TabsOf(Profile* profile) {
  std::vector<content::WebContents*> tabs;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&tabs, profile](BrowserWindowInterface* browser) {
    if (browser->GetProfile() == profile) {
      for (tabs::TabInterface* tab : *browser->GetTabStripModel()) tabs.push_back(tab->GetContents());
    }
    return true;
  });
  return tabs;
}

// The entry a tab is showing or about to show.
content::NavigationEntry* ShownEntry(content::NavigationController& controller) {
  content::NavigationEntry* pending = controller.GetPendingEntry();
  return pending ? pending : controller.GetLastCommittedEntry();
}

void Replace(content::NavigationController& controller, const GURL& url) {
  content::NavigationController::LoadURLParams params(url);
  params.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
  params.should_replace_current_entry = true;
  controller.LoadURLWithParams(params);
}

class BrowserStartPagesHost : public StartPagesHost {
 public:
  explicit BrowserStartPagesHost(Profile* profile) : profile_(profile), owner_(OwnerOf(profile)) {}
  // The Profile is going: its mark and its part of config-status.json go with it.
  ~BrowserStartPagesHost() override {
    ForgetNewTabMark(owner_);
    if (ConfigService* config = ConfigService::Get()) config->SetPagesScheduleStatus(owner_, std::nullopt);
  }

  void Attach(base::WeakPtr<StartPages> pages) {
    pages_ = std::move(pages);
    if (ConfigService* config = ConfigService::Get()) config_changes_ = config->SubscribeToPages(base::BindRepeating(&StartPages::Reload, pages_));
  }

  base::FilePath ConfigFolder() override {
    ConfigService* config = ConfigService::Get();
    return config ? config->config_folder() : base::FilePath();
  }
  bool SafeMode() override {
    ConfigService* config = ConfigService::Get();
    return config && config->safe_mode_on();
  }
  void WhenPagesLoaded(base::OnceClosure done) override {
    if (PagesService* service = Pages_()) service->WhenLoaded(std::move(done));
  }
  bool PagesLoaded() override {
    PagesService* service = Pages_();
    return service && service->loaded();
  }
  std::vector<SlotPage> Pages() override {
    std::vector<SlotPage> pages;
    PagesService* service = Pages_();
    if (!service) return pages;
    for (const LoadedPage& page : service->snapshot().pages) pages.push_back({page.id, page.file.title, page.problem, page.loaded});
    return pages;
  }
  ModStartAddresses Mods() override { return ModStartPagesOf(OwnerOf(profile_)); }
  std::map<std::string, std::string> ModReasons() override {
    std::map<std::string, std::string> reasons;
#if !BUILDFLAG(IS_WIN)
    if (ModsEngine* engine = ModsEngine::ForProfile(profile_->GetPath())) {
      for (const ModStatus& status : engine->Statuses()) {
        if (std::ranges::find(status.kinds, config::ModKind::kStartPage) == status.kinds.end()) {
          reasons[status.id] = "the mod " + status.id + " has no start page";
        } else if (!status.running) {
          reasons[status.id] = "the mod " + status.id + " is not running" + (status.status.empty() ? std::string() : ": " + status.status);
        }
      }
    }
#else
    // Mods are not built on Windows yet.
#endif
    return reasons;
  }
  bool ModsSettled() override {
#if BUILDFLAG(IS_WIN)
    return true;
#else
    ModsEngine* engine = ModsEngine::ForProfile(profile_->GetPath());
    return engine && engine->has_scan() && !engine->Loading();
#endif
  }
  int64_t Now() override { return static_cast<int64_t>(base::Time::Now().InSecondsFSinceUnixEpoch()); }
  void FillWaitingTabs() override {
    for (content::WebContents* contents : TabsOf(profile_)) FillIfWaiting(contents);
  }
  void Publish(config::PagesScheduleStatus status) override {
    if (ConfigService* config = ConfigService::Get()) config->SetPagesScheduleStatus(owner_, std::move(status));
  }

 private:
  // Made when the schedule first names a page: its news makes the slot look again.
  PagesService* Pages_() {
    PagesService* service = PagesServiceFor(profile_);
    if (service && !page_changes_) page_changes_ = service->Subscribe(base::BindRepeating(&StartPages::Poke, pages_));
    return service;
  }

  raw_ptr<Profile> profile_;  // the host goes with the Profile's user data
  const std::string owner_;
  base::WeakPtr<StartPages> pages_;
  base::CallbackListSubscription config_changes_;
  base::CallbackListSubscription page_changes_;
};

// Loads the answer in a tab that got the empty page before the files were read: only that very navigation, and only while nobody has done anything with the tab.
void FillIfWaiting(content::WebContents* contents) {
  Profile* const profile = Profile::FromBrowserContext(contents->GetBrowserContext());
  StartPages* const pages = profile->IsRegularProfile() ? ExistingStartPages(profile) : nullptr;
  auto* const tab = tabs::TabInterface::MaybeGetFromContents(contents);
  BrowserWindowInterface* const browser = tab ? tab->GetBrowserWindowInterface() : nullptr;
  content::NavigationController& controller = contents->GetController();
  content::NavigationEntry* const entry = controller.GetLastCommittedEntry();
  if (!pages || !browser || !entry) return;
  const auto* watch = NewTabWatch::FromWebContents(contents);
  FillFacts facts;
  facts.loaded = contents->GetPrimaryMainFrame()->GetLastCommittedURL() == entry->GetURL();
  facts.only_entry = controller.GetEntryCount() == 1;
  facts.pending = controller.GetPendingEntry() != nullptr;
  facts.new_tab = entry->GetVirtualURL() == chrome::ChromeUINewTabURLAsGURL();
  facts.used = watch && watch->used();
  facts.pinned = tab->IsPinned();
  facts.split = tab->IsSplit();
  facts.closing = contents->GetClosedByUserGesture();
  facts.bar_open = tab->IsActivated() && IsCommandBarOpen(browser);
  if (!MayFill(facts)) return;
  const std::optional<GURL> answer = pages->TakeFill(entry->GetURL());
  if (!answer || answer->is_empty()) return;
  pages->FillWith(*answer, [&controller] { Replace(controller, chrome::ChromeUINewTabURLAsGURL()); });
}

// A mod's start page left the list: a new tab that shows it shows the empty page now, and keeps no history of it. A page of the mod opened by hand says its own address and is
// left to Chromium, which closes it.
void LeaveGoneStartPages(const std::string& owner, std::vector<std::string> gone) {
  Profile* profile = nullptr;
  if (ProfileManager* manager = g_browser_process->profile_manager()) {
    for (Profile* loaded : manager->GetLoadedProfiles()) {
      if (OwnerOf(loaded) == owner) profile = loaded;
    }
  }
  if (!profile) return;
  const auto is_gone = [&gone, &owner](content::NavigationEntry* entry) {
    return entry && HasNewTabMark(owner, entry->GetURL().spec(), entry->GetVirtualURL().spec()) &&
           std::ranges::any_of(gone, [&entry](const std::string& address) { return SameDocumentAddress(entry->GetURL().spec(), address); });
  };
  for (content::WebContents* contents : TabsOf(profile)) {
    auto& controller = contents->GetController();
    const bool shown = is_gone(ShownEntry(controller));
    if (controller.CanPruneAllButLastCommitted()) {
      controller.DeleteNavigationEntries(base::BindRepeating(
          [](const std::vector<std::string>* addresses, const std::string* profile_owner, content::NavigationEntry* entry) {
            return HasNewTabMark(*profile_owner, entry->GetURL().spec(), entry->GetVirtualURL().spec()) &&
                   std::ranges::any_of(*addresses, [&entry](const std::string& address) { return SameDocumentAddress(entry->GetURL().spec(), address); });
          },
          base::Unretained(&gone), base::Unretained(&owner)));
    }
    if (shown) Replace(controller, GURL(kStartPageBlankURL));
  }
}

void OnModStartPagesChanged(const std::string& owner, const std::vector<std::string>& gone) {
  // Posted: this is inside Chromium's own news of an extension, and inside the mods engine's.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(
      [](std::string key, std::vector<std::string> addresses) {
        if (!g_browser_process || !g_browser_process->profile_manager()) return;
        for (Profile* profile : g_browser_process->profile_manager()->GetLoadedProfiles()) {
          if (OwnerOf(profile) != key) continue;
          if (StartPages* pages = ExistingStartPages(profile)) pages->Poke();
        }
        if (!addresses.empty()) LeaveGoneStartPages(key, std::move(addresses));
      },
      owner, gone));
}

GURL ProvideStartPage(Profile* profile) {
  StartPages* pages = StartPagesFor(profile);
  const GURL url = pages ? pages->UrlFor(StartupBrowserCreator::InSynchronousProfileLaunch()) : GURL();
  return url.is_empty() ? GURL(kStartPageBlankURL) : url;
}

// --- Controller and config ---------------------------------------------------

class StartPageUI : public content::WebUIController {
 public:
  explicit StartPageUI(content::WebUI* web_ui) : content::WebUIController(web_ui) {
    auto* profile = Profile::FromWebUI(web_ui);
    auto* source = content::WebUIDataSource::CreateAndAdd(profile, kStartPageHost);
    source->SetRequestFilter(base::BindRepeating(&ShouldHandle),
                             base::BindRepeating(&HandleRequest));
    // Everything is local; nothing is fetched from the network, and the page itself draws no pictures. The policy and the handler of a page of your own, for ?page=.
    SetUpNamedPage(web_ui, source);
    web_ui->AddMessageHandler(std::make_unique<StartPageHandler>(web_ui->GetWebContents()));
    AddThemeVariablesHandler(web_ui);
  }
  WEB_UI_CONTROLLER_TYPE_DECL();
};
WEB_UI_CONTROLLER_TYPE_IMPL(StartPageUI)

class StartPageUIConfig : public content::DefaultWebUIConfig<StartPageUI> {
 public:
  StartPageUIConfig() : DefaultWebUIConfig(content::kChromeUIScheme, kStartPageHost) {}
};

}  // namespace

StartPages* StartPagesFor(Profile* profile) {
  if (!profile || !profile->IsRegularProfile()) return nullptr;
  if (StartPages* pages = ExistingStartPages(profile)) return pages;
  auto host = std::make_unique<BrowserStartPagesHost>(profile);
  BrowserStartPagesHost* browser_host = host.get();
  const std::string secret = base::UnguessableToken::Create().ToString();
  SetNewTabMark(OwnerOf(profile), secret);
  auto owned = std::make_unique<StartPages>(std::move(host), secret);
  StartPages* pages = owned.get();
  profile->SetUserData(kStartPagesKey, std::move(owned));
  browser_host->Attach(pages->AsWeakPtr());
  pages->Reload();
  return pages;
}

bool IsScheduledNewTab(content::WebContents* contents, const content::NavigationEntry* entry) { return Marked(contents, entry); }

void AttachNewTabWatch(content::WebContents* contents) { NewTabWatch::CreateForWebContents(contents); }

void RegisterStartPageWebUIConfig(content::WebUIConfigMap& map) {
  SetStartPageProvider(&ProvideStartPage);
  SetModStartPagesObserver(&OnModStartPagesChanged);
  map.AddWebUIConfig(std::make_unique<StartPageUIConfig>());
}

}  // namespace crescent
