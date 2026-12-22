// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/mod_api_events.h"

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/strings/string_number_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/prefs/pref_service.h"
#include "base/check.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "crescent/mod_api_backend.h"
#include "crescent/mod_api_caller.h"
#include "crescent/mod_api_methods.h"
#include "crescent/mod_api_permissions.h"
#include "crescent/mod_manifest_handler.h"
#include "crescent/mod_widgets_profile.h"
#include "crescent/pages_profile.h"
#include "crescent/pages_service.h"
#include "crescent/prism_views.h"
#include "crescent/workspace_registry.h"
#include "extensions/browser/event_router.h"
#include "extensions/browser/extension_event_histogram_value.h"
#include "extensions/browser/extension_registry.h"
#include "extensions/browser/process_manager.h"
#include "extensions/common/event_args.h"
#include "extensions/common/extension.h"
#include "extensions/common/manifest_handlers/background_info.h"
#include "ui/native_theme/os_settings_provider.h"

namespace crescent {

namespace {

// What names a context of an extension in what it was last given: a page by its main frame (which stays when the page is loaded again), the service worker by a word.
constexpr char kWorkerKey[] = "worker";
std::string PageKey(content::WebContents* contents) { return base::NumberToString(contents->GetPrimaryMainFrame()->GetFrameTreeNodeId().value()); }

}  // namespace

namespace {

// The histogram value of an event (Chromium's router refuses UNKNOWN): the lines added to extension_event_histogram_value.h by patch 0008.
extensions::events::HistogramValue HistogramValueOf(const std::string& event) {
  if (event == kModApiThemeChangedEvent) return extensions::events::CRESCENT_THEME_ON_CHANGED;
  if (event == kModApiSpacesChangedEvent) return extensions::events::CRESCENT_SPACES_ON_CHANGED;
  if (event == kModApiPagesShownEvent) return extensions::events::CRESCENT_PAGES_ON_SHOWN;
  if (event == kModApiWidgetClickedEvent) return extensions::events::CRESCENT_WIDGETS_ON_CLICKED;
  DCHECK(event == kModApiSpacesActiveChangedEvent);
  return extensions::events::CRESCENT_SPACES_ON_ACTIVE_CHANGED;
}

}  // namespace

ModApiEvents::ModApiEvents(Profile* profile, const ModsEngine* engine)
    : profile_(profile),
      engine_(engine),
      look_changed_(SubscribeShownLookChanged(base::BindRepeating(&ModApiEvents::LookChanged, base::Unretained(this)))),
      // The computer's own appearance changing: an Auto look follows it.
      system_changed_(ui::OsSettingsProvider::RegisterOsSettingsChangedCallback(base::BindRepeating(&ModApiEvents::SystemChanged, base::Unretained(this)))) {
  registry_.Init(profile_->GetPrefs());
  registry_.Add(kWorkspaceRegistryPref, base::BindRepeating(&ModApiEvents::ScheduleCheck, base::Unretained(this)));
  // The windows there are, and the ones that come: each one's tab strip is watched.
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([this](BrowserWindowInterface* browser) {
    browser->GetTabStripModel()->AddObserver(this);
    return true;
  });
  browsers_.Observe(GlobalBrowserCollection::GetInstance());
  // ---- widgets ----
  if (ProfileWidgets* widgets = ProfileWidgets::For(profile_)) widget_clicked_ = widgets->OnClicked(base::BindRepeating(&ModApiEvents::WidgetClicked, base::Unretained(this)));
  // A mod that is already on when this starts: what is there now is what changes are told against, taken before anything can change it.
  OnModsChanged();
}

ModApiEvents::~ModApiEvents() {
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([this](BrowserWindowInterface* browser) {
    browser->GetTabStripModel()->RemoveObserver(this);
    return true;
  });
}

void ModApiEvents::OnBrowserCreated(BrowserWindowInterface* browser) {
  browser->GetTabStripModel()->AddObserver(this);
  ScheduleCheck();
}

void ModApiEvents::OnBrowserClosed(BrowserWindowInterface* browser) {
  // Does nothing for a window that is not watched (ObserverList::RemoveObserver).
  browser->GetTabStripModel()->RemoveObserver(this);
  BrowserModApiBackend::ForgetWindow(browser->GetSessionID().id());
  ScheduleCheck();
}

void ModApiEvents::OnTabStripModelChanged(TabStripModel*, const TabStripModelChange&, const TabStripSelectionChange&) { ScheduleCheck(); }

void ModApiEvents::LookChanged(const base::FilePath& profile_path, const std::string&) {
  if (profile_->GetPath() == profile_path) ScheduleCheck();
}

void ModApiEvents::SystemChanged(bool) { ScheduleCheck(); }

void ModApiEvents::ScheduleCheck() {
  if (check_scheduled_) return;
  check_scheduled_ = true;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&ModApiEvents::Check, weak_factory_.GetWeakPtr()));
}

void ModApiEvents::OnModsChanged() {
  // Synchronously, so that a change that lands before the posted check is a change, not the state it is told against.
  if (!has_state_ && HasPossibleRecipients()) {
    Look(/*tell=*/false);
    has_state_ = true;
  }
  UpdatePages();
  ScheduleCheck();
}

bool ModApiEvents::HasPossibleRecipients() const {
  extensions::ExtensionRegistry* registry = extensions::ExtensionRegistry::Get(profile_);
  if (!registry) return false;
  for (const auto& extension : registry->enabled_extensions()) {
    const config::ModCallerKind kind = ClassifyExtension(profile_, extension.get(), engine_).kind;
    if (kind == config::ModCallerKind::kMod || kind == config::ModCallerKind::kSuperBoost) return true;
  }
  return false;
}

// ---- pages ----

void ModApiEvents::OnModGone(const extensions::Extension& extension) {
  PagesService* pages = PagesServiceIfExists(profile_);
  const extensions::ModManifestInfo* manifest = extensions::ModManifestInfo::Get(&extension);
  if (pages && manifest) pages->ForgetMod(manifest->mod_id);
  // ---- widgets ---- its lines leave every sidebar in this call.
  if (ProfileWidgets* widgets = ProfileWidgets::IfExists(profile_)) widgets->Forget(extension.id());
}

// ---- widgets ----

void ModApiEvents::WidgetClicked(const std::string& extension_id, const std::string& widget_id) {
  extensions::ExtensionRegistry* registry = extensions::ExtensionRegistry::Get(profile_);
  extensions::EventRouter* router = extensions::EventRouter::Get(profile_);
  const extensions::Extension* extension = registry ? registry->enabled_extensions().GetByID(extension_id) : nullptr;
  if (!extension || !router) return;
  // That mod and no other, and only while the gate lets it hear it. A sleeping worker that listens is woken.
  const std::vector<std::pair<std::string, config::ModApiCaller>> caller = {{extension_id, ClassifyExtension(profile_, extension, engine_)}};
  if (EventRecipients(kModApiWidgetClickedEvent, caller).empty() || !router->ExtensionHasEventListener(extension_id, kModApiWidgetClickedEvent)) return;
  DispatchTo(extension_id, kModApiWidgetClickedEvent, base::ListValue().Append(base::DictValue().Set("id", widget_id)));
}

void ModApiEvents::UpdatePages() {
  extensions::ExtensionRegistry* registry = extensions::ExtensionRegistry::Get(profile_);
  if (!registry) return;
  std::set<std::string> on;
  for (const auto& extension : registry->enabled_extensions()) {
    const config::ModApiCaller caller = ClassifyExtension(profile_, extension.get(), engine_);
    if (caller.kind != config::ModCallerKind::kMod || !caller.mod_is_on || !caller.manifest_ok) continue;
    if (const extensions::ModManifestInfo* manifest = extensions::ModManifestInfo::Get(extension.get())) on.insert(manifest->mod_id);
  }
  // A Profile with no mod that is on reads no page for the mods' sake.
  PagesService* pages = on.empty() ? PagesServiceIfExists(profile_) : PagesServiceFor(profile_);
  if (!pages) return;
  if (!pages_shown_) pages_shown_ = pages->OnPageShown(base::BindRepeating(&ModApiEvents::PageShown, weak_factory_.GetWeakPtr()));
  pages->SetModsOn(std::move(on));
}

void ModApiEvents::PageShown(const std::string& page, const std::set<std::string>& mods) {
  extensions::ExtensionRegistry* registry = extensions::ExtensionRegistry::Get(profile_);
  extensions::EventRouter* router = extensions::EventRouter::Get(profile_);
  if (!registry || !router) return;
  // Those the gate lets hear it, and of them only the mods the page has a section of.
  std::vector<std::pair<std::string, config::ModApiCaller>> callers;
  for (const auto& extension : registry->enabled_extensions()) {
    const extensions::ModManifestInfo* manifest = extensions::ModManifestInfo::Get(extension.get());
    if (manifest && mods.contains(manifest->mod_id)) callers.emplace_back(extension->id(), ClassifyExtension(profile_, extension.get(), engine_));
  }
  for (const std::string& id : EventRecipients(kModApiPagesShownEvent, callers)) {
    if (router->ExtensionHasEventListener(id, kModApiPagesShownEvent)) DispatchTo(id, kModApiPagesShownEvent, base::ListValue().Append(base::DictValue().Set("page", page)));
  }
}

void ModApiEvents::ResetState() {
  has_state_ = false;
  last_theme_.clear();
  last_spaces_.reset();
  last_active_.reset();
}

void ModApiEvents::Check() {
  check_scheduled_ = false;
  UpdatePages();
  // With no mod to tell, nothing is read, and what was remembered is forgotten: the next mod's state is taken the moment it appears (OnModsChanged).
  if (!HasPossibleRecipients()) {
    ResetState();
    return;
  }
  const bool tell = has_state_;
  Look(tell);
  has_state_ = true;
}

void ModApiEvents::Look(bool tell) {
  extensions::ExtensionRegistry* registry = extensions::ExtensionRegistry::Get(profile_);
  if (!registry) return;
  // Each extension is judged as a call from it would be, by the same function (mod_api_caller.h), and the recipients are those the gate lets use the method of that name.
  std::vector<std::pair<std::string, config::ModApiCaller>> callers;
  for (const auto& extension : registry->enabled_extensions()) callers.emplace_back(extension->id(), ClassifyExtension(profile_, extension.get(), engine_));
  CheckTheme(callers, tell);
  CheckSpaces(tell);
  CheckActiveSpaces(tell);
}

void ModApiEvents::NoteTheme(const std::string& id, content::WebContents* sender, const base::DictValue& look) {
  last_theme_[id].insert_or_assign(sender ? PageKey(sender) : std::string(kWorkerKey), look.Clone());
}

std::vector<ThemeContext> ModApiEvents::ThemeContextsOf(const std::string& id) const {
  std::vector<ThemeContext> contexts;
  extensions::ProcessManager* manager = extensions::ProcessManager::Get(profile_);
  if (manager) {
    for (content::RenderFrameHost* frame : manager->GetRenderFrameHostsForExtension(id)) {
      // A page, not one of its frames: the look is the page's.
      if (!frame || frame->GetParent()) continue;
      content::WebContents* contents = content::WebContents::FromRenderFrameHost(frame);
      if (!contents) continue;
      ThemeContext context;
      context.key = PageKey(contents);
      context.look = BrowserModApiBackend::ThemeFor(profile_, contents);
      contexts.push_back(std::move(context));
    }
  }
  // The service worker has no page: its look is the Profile's, and it is followed whether or not the worker is running (it is woken by the event).
  extensions::ExtensionRegistry* registry = extensions::ExtensionRegistry::Get(profile_);
  const extensions::Extension* extension = registry ? registry->enabled_extensions().GetByID(id) : nullptr;
  if (extension && extensions::BackgroundInfo::IsServiceWorkerBased(extension)) {
    ThemeContext context;
    context.key = kWorkerKey;
    context.look = BrowserModApiBackend::ThemeNow(profile_);
    contexts.push_back(std::move(context));
  }
  return contexts;
}

void ModApiEvents::CheckTheme(const std::vector<std::pair<std::string, config::ModApiCaller>>& callers, bool tell) {
  const std::vector<std::string> recipients = EventRecipients(kModApiThemeChangedEvent, callers);
  // An extension that cannot be told any more has no state.
  std::erase_if(last_theme_, [&recipients](const auto& entry) { return std::ranges::find(recipients, entry.first) == recipients.end(); });
  extensions::EventRouter* router = extensions::EventRouter::Get(profile_);
  for (const std::string& id : recipients) {
    // The first sight of an extension takes the looks of its contexts and tells nothing.
    const bool first = !last_theme_.contains(id);
    const bool changed = ThemeChangedFor(last_theme_[id], ThemeContextsOf(id), /*baseline=*/!tell || first);
    // One event, with no argument, however many contexts changed: a page asks theme.get() for the look of its own.
    if (changed && router && router->ExtensionHasEventListener(id, kModApiThemeChangedEvent)) DispatchTo(id, kModApiThemeChangedEvent, base::ListValue());
  }
}

void ModApiEvents::CheckSpaces(bool tell) {
  base::ListValue now = BrowserModApiBackend::SpacesNow(profile_);
  const bool changed = tell && last_spaces_.has_value() && *last_spaces_ != now;
  last_spaces_ = now.Clone();
  if (!changed) return;
  base::ListValue args;
  args.Append(std::move(now));
  Dispatch(kModApiSpacesChangedEvent, std::move(args));
}

void ModApiEvents::CheckActiveSpaces(bool tell) {
  std::map<int, std::string> now;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
    // A Private or Guest window is never listed: focusing one is no change.
    if (!BrowserModApiBackend::IsListedWindow(browser, profile_)) return true;
    // The Space the window is reported in: a draft (Create a Space) is the Space it replaced, so a Space that spaces.list does not have is never named. "" is none.
    now[browser->GetSessionID().id()] = BrowserModApiBackend::ListedActiveSpaceOf(browser);
    return true;
  });
  if (tell && last_active_) {
    for (const auto& [window_id, space] : now) {
      // A window that is new, or whose Space is another one now (or none now), is told; a window that went is not.
      const auto before = last_active_->find(window_id);
      if (!ActiveSpaceTold(before == last_active_->end() ? nullptr : &before->second, space)) continue;
      Dispatch(kModApiSpacesActiveChangedEvent, base::ListValue().Append(SpacesActiveChangedValue(window_id, space)));
    }
  }
  last_active_ = std::move(now);
}

void ModApiEvents::Dispatch(const std::string& event, base::ListValue args) {
  extensions::ExtensionRegistry* registry = extensions::ExtensionRegistry::Get(profile_);
  if (!registry) return;
  std::vector<std::pair<std::string, config::ModApiCaller>> callers;
  for (const auto& extension : registry->enabled_extensions()) callers.emplace_back(extension->id(), ClassifyExtension(profile_, extension.get(), engine_));
  extensions::EventRouter* router = extensions::EventRouter::Get(profile_);
  if (!router) return;
  for (const std::string& id : EventRecipients(event, callers)) {
    if (router->ExtensionHasEventListener(id, event)) DispatchTo(id, event, args.Clone());
  }
}

void ModApiEvents::DispatchTo(const std::string& id, const std::string& event, base::ListValue args) {
  extensions::EventRouter* router = extensions::EventRouter::Get(profile_);
  if (!router) return;
  router->DispatchEventToExtension(id, std::make_unique<extensions::Event>(HistogramValueOf(event), event, base::MakeRefCounted<extensions::EventArgs>(std::move(args)), profile_.get()));
}

}  // namespace crescent
