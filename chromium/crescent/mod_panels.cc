// Copyright 2026 Crescent Authors. MIT License.
// See mod_panels.h and mod_panel_hooks.h.
#include "crescent/mod_panels.h"

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <utility>

#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/no_destructor.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/side_panel/side_panel_entry.h"
#include "chrome/browser/ui/side_panel/side_panel_entry_key.h"
#include "chrome/browser/ui/side_panel/side_panel_enums.h"
#include "chrome/browser/ui/side_panel/side_panel_registry.h"
#include "chrome/browser/ui/side_panel/side_panel_ui.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/side_panel/side_panel.h"
#include "components/sessions/core/session_id.h"
#include "components/tabs/public/tab_interface.h"
#include "crescent/config_service.h"
#include "crescent/mod_panel_hooks.h"
#include "crescent/notices.h"
#include "crescent/superboost_tabs.h"
#include "extensions/browser/extension_registry.h"
#include "extensions/common/extension.h"
#include "extensions/common/manifest.h"
#include "ui/base/class_property.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"
#include "url/gurl.h"
#if !BUILDFLAG(IS_WIN)
#include "crescent/mods_service.h"
#endif

namespace crescent {
namespace {

// What a window's side panel view is marked with: the extension whose panel it shows, what layout.toml says of it when it is a mod's, and the mod whose it showed last.
struct ModPanelMark {
  ModPanelMark();
  ~ModPanelMark();
  std::string extension_id;  // empty: not an extension's
  std::string mod_id;        // empty: not a mod's
  std::string last_mod_id;
  config::PanelSide side = config::PanelSide::kUnset;
  int width = 0;
};

ModPanelMark::ModPanelMark() = default;
ModPanelMark::~ModPanelMark() = default;

}  // namespace
}  // namespace crescent

DEFINE_UI_CLASS_PROPERTY_TYPE(crescent::ModPanelMark*)

namespace crescent {
namespace {

DEFINE_OWNED_UI_CLASS_PROPERTY_KEY(ModPanelMark, kModPanelMark)

// The mods that are on, running and have a panel, by id. None for a Profile that loads no mods.
std::vector<PanelMod> RunningPanelMods(Profile* profile) {
  std::vector<PanelMod> mods;
#if !BUILDFLAG(IS_WIN)
  if (!profile || profile->IsOffTheRecord()) return mods;
  ModsService* service = ModsService::Get(profile);
  const ModsEngine* engine = service ? service->engine() : nullptr;
  extensions::ExtensionRegistry* registry = extensions::ExtensionRegistry::Get(profile);
  if (!engine || !registry) return mods;
  for (const ModStatus& status : engine->Statuses()) {
    if (!status.running || std::ranges::find(status.kinds, config::ModKind::kPanel) == status.kinds.end()) continue;
    const extensions::Extension* extension = registry->enabled_extensions().GetByID(status.extension_id);
    if (!extension) continue;
    const std::string* title = extension->manifest()->FindStringPath("crescent.entries.panel.title");
    mods.push_back({status.id, status.extension_id, title ? *title : status.name});
  }
#endif
  return mods;
}

// The mods that are on, running and have a page, by id, each with the first page its manifest names. None for a Profile that loads no mods.
std::vector<PageMod> RunningPageMods(Profile* profile) {
  std::vector<PageMod> mods;
#if !BUILDFLAG(IS_WIN)
  if (!profile || profile->IsOffTheRecord()) return mods;
  ModsService* service = ModsService::Get(profile);
  const ModsEngine* engine = service ? service->engine() : nullptr;
  extensions::ExtensionRegistry* registry = extensions::ExtensionRegistry::Get(profile);
  if (!engine || !registry) return mods;
  for (const ModStatus& status : engine->Statuses()) {
    if (!status.running || std::ranges::find(status.kinds, config::ModKind::kPage) == status.kinds.end()) continue;
    // What Chromium runs now says which file it is, not the folder, which may have changed since.
    const extensions::Extension* extension = registry->enabled_extensions().GetByID(status.extension_id);
    const base::Value* entry = extension ? extension->manifest()->FindPath("crescent.entries.page") : nullptr;
    const auto* pages = entry ? entry->GetIfList() : nullptr;
    const auto* page = pages && !pages->empty() ? pages->front().GetIfDict() : nullptr;
    const std::string* path = page ? page->FindString("path") : nullptr;
    const std::string* title = page ? page->FindString("title") : nullptr;
    if (path && !path->empty()) mods.push_back({status.id, title ? *title : status.name, extension->GetResourceURL(*path).spec()});
  }
#endif
  return mods;
}

SidePanelEntryKey KeyOf(const std::string& extension_id) { return SidePanelEntryKey(SidePanelEntryId::kExtension, extension_id); }

// Whether the window, or its active tab, has a panel of this extension to show (a mod may have turned its own off with sidePanel.setOptions).
bool HasPanelEntry(BrowserWindowInterface* browser, const std::string& extension_id) {
  const SidePanelEntryKey key = KeyOf(extension_id);
  SidePanelRegistry* window = SidePanelRegistry::From(browser);
  if (window && window->GetEntryForKey(key)) return true;
  tabs::TabInterface* tab = browser->GetActiveTabInterface();
  SidePanelRegistry* contextual = tab ? SidePanelRegistry::From(tab) : nullptr;
  return contextual && contextual->GetEntryForKey(key);
}

// Whether the window can take a panel beside its page now: the one check of every way that opens one.
bool HasRoom(BrowserWindowInterface* browser) {
  BrowserView* view = BrowserView::GetBrowserViewForBrowser(browser);
  if (!view || !view->GetWidget()) return false;
  view->GetWidget()->LayoutRootViewIfNecessary();  // a window of the start may not have been laid out yet
  return HasRoomForModPanel(view->contents_container()->width());
}

#if !BUILDFLAG(IS_WIN)
// An edit of layout.toml, or a change of the mods, applies to the panels that are open.
void RefreshOpenPanels() {
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([](BrowserWindowInterface* window) {
    SidePanelUI* ui = SidePanelUI::From(window);
    BrowserView* view = BrowserView::GetBrowserViewForBrowser(window);
    if (window->IsDeleteScheduled() || !ui || !view || !view->side_panel() || !ui->IsSidePanelShowing() || view->side_panel()->IsClosing()) return true;
    const ModPanelMark* mark = view->side_panel()->GetProperty(kModPanelMark);
    if (!mark || mark->extension_id.empty() || !ui->IsSidePanelEntryShowing(KeyOf(mark->extension_id))) return true;
    const std::string extension_id = mark->extension_id;
    const std::string mod_id = mark->mod_id;
    const config::PanelSide side = mark->side;
    const int width = mark->width;
    NoteSidePanelEntry(window, KeyOf(extension_id), view->side_panel());
    if (mark->mod_id == mod_id && mark->side == side && mark->width == width) return true;
    view->side_panel()->UpdateHorizontalAlignment();
    view->side_panel()->UpdateWidthOnEntryChanged();
    view->InvalidateLayout();
    return true;
  });
}

// Opens the panel layout.toml opens at start (NextModPanelAtStart says when). `registered`: as there.
void OpenAtStart(base::WeakPtr<Profile> weak_profile, const std::string& registered) {
  static base::NoDestructor<std::map<base::FilePath, PanelAtStart>> states;
  Profile* profile = weak_profile.get();
  ConfigService* config = ConfigService::Get();
  ModsService* service = profile ? ModsService::Get(profile) : nullptr;
  const std::optional<base::TimeTicks> first_scan = ModsService::FirstScanAt();
  if (!service || !service->start_noted() || !first_scan) return;
  PanelAtStart& state = (*states)[profile->GetPath()];
  std::vector<int> windows;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    if (window->GetProfile() == profile && window->GetType() == BrowserWindowInterface::Type::TYPE_NORMAL) windows.push_back(window->GetSessionID().id());
    return true;
  });
  const config::LayoutResolved* layout = config ? config->layout_resolved() : nullptr;
  const std::vector<PanelMod> running = RunningPanelMods(profile);
  if (!NextModPanelAtStart(state, layout ? &layout->panels : nullptr, service->mods_on_at_start(), running, registered,
                           static_cast<int>((base::TimeTicks::Now() - *first_scan).InSeconds()), windows)) {
    return;
  }
  const auto mod = std::ranges::find(running, *state.mod, &PanelMod::mod_id);
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* window) {
    SidePanelUI* ui = SidePanelUI::From(window);
    if (window->GetProfile() != profile || window->IsDeleteScheduled() || !ui ||
        std::ranges::find(state.windows, window->GetSessionID().id()) == state.windows.end() || !HasPanelEntry(window, mod->extension_id)) {
      return true;
    }
    state.over = true;
    // A panel the person has open already stays.
    if (!ui->IsSidePanelShowing() && HasRoom(window)) ui->Toggle(KeyOf(mod->extension_id), SidePanelOpenTrigger::kExtension);
    return false;
  });
}

void PostOpenAtStart(Profile* profile, const std::string& registered) {
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&OpenAtStart, profile->GetWeakPtr(), registered));
}

void OnPanelModsChanged(Profile* profile) {
  RefreshOpenPanels();
  PostOpenAtStart(profile, std::string());
}
#endif  // !BUILDFLAG(IS_WIN)

}  // namespace

std::vector<PanelCommand> ModPanelCommandsFor(BrowserWindowInterface* browser) {
  Profile* profile = browser->GetProfile();
  std::vector<PanelCommand> commands = ModPanelCommands(RunningPanelMods(profile), profile->IsOffTheRecord());
  for (PanelCommand& page : ModPageCommands(RunningPageMods(profile), profile->IsOffTheRecord())) commands.push_back(std::move(page));
  return commands;
}

std::string ModPageAddress(BrowserWindowInterface* browser, const std::string& id) {
  Profile* profile = browser->GetProfile();
  return ModPageToOpen(id, RunningPageMods(profile), profile->IsOffTheRecord());
}

base::CallbackListSubscription SubscribeToModPanels(BrowserWindowInterface* browser, base::RepeatingClosure changed) {
#if !BUILDFLAG(IS_WIN)
  Profile* profile = browser->GetProfile();
  if (!profile->IsOffTheRecord()) {
    if (ModsService* service = ModsService::Get(profile)) return service->SubscribeToChanges(std::move(changed));
  }
#endif
  return base::CallbackListSubscription();
}

void RunModPanelCommand(BrowserWindowInterface* browser, const std::string& id) {
  Profile* profile = browser->GetProfile();
  SidePanelUI* ui = SidePanelUI::From(browser);
  BrowserView* view = BrowserView::GetBrowserViewForBrowser(browser);
  if (profile->IsOffTheRecord() || !ui || !view || !view->side_panel()) return;
  const bool closing = view->side_panel()->IsClosing();
  const ModPanelMark* mark = view->side_panel()->GetProperty(kModPanelMark);
  std::string showing;
  if (ui->IsSidePanelShowing()) {
    // Anything that is not the mod's panel marked here is "something else", which no mod is.
    showing = mark && !mark->extension_id.empty() && ui->IsSidePanelEntryShowing(KeyOf(mark->extension_id)) ? mark->extension_id : "other";
  }
  const PanelPress press = DecideModPanelPress(id, RunningPanelMods(profile), false, showing, mark ? mark->last_mod_id : std::string(),
                                               HasRoom(browser), closing);
  std::u16string notice;
  switch (press.act) {
    case PanelAct::kNothing:
      break;
    case PanelAct::kClose:
      // Showing what shows already drops a panel that is still loading, which would open the side panel again after the close.
      if (HasPanelEntry(browser, press.extension_id)) ui->Show(KeyOf(press.extension_id));
      ui->Close();
      break;
    case PanelAct::kToggle:
      if (HasPanelEntry(browser, press.extension_id)) {
        ui->Toggle(KeyOf(press.extension_id), SidePanelOpenTrigger::kExtension);
      } else {
        notice = u"This mod has no panel to show on this page";
      }
      break;
    case PanelAct::kNoRoom:
      notice = u"Make the window wider to show the panel";
      break;
    case PanelAct::kNotOn:
      notice = base::UTF8ToUTF16(press.mod_id.empty() ? std::string("No mod's panel is on") : "The mod " + press.mod_id + " is not on with a panel");
      break;
  }
  if (!notice.empty()) ShowTextNotice(browser, notice);
}

void NoteSidePanelEntry(BrowserWindowInterface* browser, const SidePanelEntryKey& key, views::View* panel) {
  ModPanelMark* mark = panel->GetProperty(kModPanelMark);
  if (!mark) mark = panel->SetProperty(kModPanelMark, std::make_unique<ModPanelMark>());
  mark->extension_id.clear();
  mark->mod_id.clear();
  mark->side = config::PanelSide::kUnset;
  mark->width = 0;
  if (key.id() != SidePanelEntryId::kExtension || !key.extension_id()) return;
  mark->extension_id = *key.extension_id();
  const std::vector<PanelMod> mods = RunningPanelMods(browser->GetProfile());
  const auto mod = std::ranges::find(mods, *key.extension_id(), &PanelMod::extension_id);
  if (mod == mods.end()) return;
  mark->mod_id = mark->last_mod_id = mod->mod_id;
  ConfigService* config = ConfigService::Get();
  const config::LayoutResolved* layout = config ? config->layout_resolved() : nullptr;
  if (const config::PanelEntry* entry = layout ? layout->FindPanelOfMod(mod->mod_id) : nullptr) {
    mark->side = entry->side;
    mark->width = static_cast<int>(entry->width);
  }
}

std::optional<bool> ModPanelOnRight(const views::View* panel) {
  const ModPanelMark* mark = panel->GetProperty(kModPanelMark);
  if (!mark || mark->side == config::PanelSide::kUnset) return std::nullopt;
  return mark->side == config::PanelSide::kRight;
}

std::optional<int> ModPanelContentWidth(const views::View* panel) {
  const ModPanelMark* mark = panel->GetProperty(kModPanelMark);
  if (!mark || mark->width == 0) return std::nullopt;
  return mark->width;
}

std::optional<std::string> ModPanelWidthKey(const views::View* panel) {
  const ModPanelMark* mark = panel->GetProperty(kModPanelMark);
  if (!mark || mark->mod_id.empty()) return std::nullopt;
  return ModPanelWidthName(mark->mod_id);
}

int ModPanelTop(const views::View* panel, bool panel_leading, int top, int area_top, float leading_width, int leading_height, float trailing_width,
                int trailing_height) {
  const ModPanelMark* mark = panel->GetProperty(kModPanelMark);
  if (!mark || mark->mod_id.empty()) return top;
  return ModPanelTopFor(top, panel_leading, area_top, {leading_width, leading_height}, {trailing_width, trailing_height});
}

void ModPanelAvailable(BrowserWindowInterface* browser, const std::string& extension_id) {
#if !BUILDFLAG(IS_WIN)
  Profile* profile = browser->GetProfile();
  if (profile->IsOffTheRecord()) return;
  ModsService::SetPanelsChanged(&OnPanelModsChanged);
  static base::NoDestructor<base::CallbackListSubscription> layout_changes;
  ConfigService* config = ConfigService::Get();
  if (!*layout_changes && config) *layout_changes = config->Subscribe(base::BindRepeating(&RefreshOpenPanels));
  PostOpenAtStart(profile, extension_id);
#endif
}

base::RepeatingCallback<bool(const std::string&)> ModPanelKeyAbsentFor(BrowserWindowInterface* browser) {
  return base::BindRepeating(
      [](BrowserWindowInterface* window, const std::string& target) {
        if (target.starts_with("boost.")) {
          auto* active = window->GetTabStripModel()->GetActiveTab();
          return !SuperBoostHasCommand(active ? active->GetContents() : nullptr, target);
        }
        Profile* profile = window->GetProfile();
        return config::IsModCommandId(target) && ModPanelKeyAbsent(target, RunningPanelMods(profile), RunningPageMods(profile), profile->IsOffTheRecord());
      },
      base::Unretained(browser));  // run at once, by the caller that has the window
}

}  // namespace crescent
