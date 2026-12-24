// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/quick_window.h"
#include "content/public/browser/page_navigator.h"
#include "crescent/boost_engine.h"
#include "crescent/profile_delete.h"
#include "crescent/subtle_scroll.h"
#include "crescent/url_display.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "build/build_config.h"
#include "base/containers/flat_set.h"
#include "base/functional/bind.h"
#include "base/i18n/rtl.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/scoped_observation.h"
#include "base/strings/strcat.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "chrome/app/chrome_command_ids.h"
#include "base/uuid.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/nuke_profile_directory_utils.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/sessions/session_restore.h"
#include "chrome/browser/sessions/session_service.h"
#include "chrome/browser/sessions/session_service_factory.h"
#include "chrome/browser/ui/browser_window/public/browser_collection.h"
#include "chrome/browser/ui/browser_window/public/browser_collection_observer.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/navigator/browser_navigator.h"
#include "chrome/browser/ui/navigator/browser_navigator_params.h"
#include "chrome/browser/ui/browser_window/public/profile_browser_collection.h"
#include "chrome/browser/ui/color/chrome_color_id.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "chrome/browser/ui/views/location_bar/location_bar_view.h"
#include "chrome/browser/ui/views/omnibox/omnibox_view_views.h"
#include "chrome/common/pref_names.h"
#include "components/omnibox/browser/location_bar_model.h"
#include "components/prefs/pref_change_registrar.h"
#include "components/prefs/pref_service.h"
#include "components/sessions/core/session_id.h"
#include "components/url_formatter/elide_url.h"
#include "components/vector_icons/vector_icons.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/web_contents.h"
#include "crescent/config_service.h"
#include "crescent/crescent_export.h"
#include "crescent/link_file_routes.h"
#include "crescent/link_routing.h"
#include "crescent/library_profile_observer.h"
#include "crescent/prism_views.h"
#include "crescent/profile_handoff.h"
#include "crescent/quick_window_policy.h"
#include "crescent/rules_file.h"
#include "crescent/settings_features.h"
#include "crescent/shortcut_tooltip.h"
#include "crescent/space_icon_policy.h"
#include "crescent/themes.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_prefs.h"
#include "crescent/workspace_registry.h"
#include "net/base/registry_controlled_domains/registry_controlled_domain.h"
#include "ui/base/base_window.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/image_model.h"
#include "ui/base/page_transition_types.h"
#include "ui/color/color_id.h"
#include "ui/color/color_provider_key.h"
#include "ui/display/display.h"
#include "ui/display/screen.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/color_utils.h"
#include "ui/gfx/text_elider.h"
#include "ui/gfx/text_constants.h"
#include "ui/events/event.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/controls/button/button_controller.h"
#include "ui/views/controls/button/image_button.h"
#include "ui/views/controls/button/image_button_factory.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/gfx/range/range.h"
#include "ui/views/style/typography.h"
#include "ui/views/controls/focus_ring.h"
#include "ui/views/controls/highlight_path_generator.h"
#include "ui/views/controls/image_view.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/scroll_view.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/flex_layout.h"
#include "ui/views/metrics.h"
#include "ui/views/view.h"
#include "ui/views/view_class_properties.h"
#include "ui/views/view_utils.h"
#include "ui/views/widget/widget.h"
#include "url/gurl.h"
#include "url/origin.h"

#if BUILDFLAG(IS_MAC)
#include "crescent/page_bar_mac.h"
#include "crescent/plan_end_gate.h"
#endif

namespace crescent {
namespace {

// Quick Windows by session id: popups created by OpenQuickWindow. An id
// is never reused within a run, so closed windows need no clean-up.
base::flat_set<SessionID>& QuickWindowIds() {
  static base::NoDestructor<base::flat_set<SessionID>> ids;
  return *ids;
}

// The window pages move into: the Profile's most recently used normal window
// that isn't closing, one on screen before one a Profile switch hid (that one
// still holds the Profile's pages). Null when the Profile has none.
BrowserWindowInterface* MainWindow(Profile* profile) {
  BrowserWindowInterface* shown = nullptr;
  BrowserWindowInterface* hidden = nullptr;
  ProfileBrowserCollection::GetForProfile(profile)->ForEach(
      [&](BrowserWindowInterface* browser) {
        if (browser->GetType() != BrowserWindowInterface::TYPE_NORMAL || browser->GetTabStripModel()->closing_all())
          return true;
        if (!IsHiddenByHandOff(browser)) {
          shown = browser;
          return false;
        }
        if (!hidden) hidden = browser;
        return true;
      },
      BrowserCollection::Order::kActivation);
  return shown ? shown : hidden;
}

// The most recently used normal window on screen of any regular Profile: the
// one a Profile switch hands over from (private windows take no part).
BrowserWindowInterface* FrontNormalWindow() {
  BrowserWindowInterface* found = nullptr;
  GlobalBrowserCollection::GetInstance()->ForEach(
      [&found](BrowserWindowInterface* browser) {
        if (browser->GetType() != BrowserWindowInterface::TYPE_NORMAL || browser->GetProfile()->IsOffTheRecord() ||
            IsHiddenByHandOff(browser) || !browser->GetWindow()->IsVisible()) {
          return true;
        }
        found = browser;
        return false;
      },
      BrowserCollection::Order::kActivation);
  return found;
}

struct SpaceChoice {
  std::string id;
  std::u16string name;
  std::u16string icon;
  std::optional<PrismColor> color;
  base::FilePath profile;          // the Profile the Space belongs to
  std::u16string profile_name;     // as Profiles shows it
};

std::optional<PrismColor> SavedSwatch(const base::DictValue& record) {
  if (const auto* value = record.FindString("color")) {
    if (const auto color = themecolor::FromHex(*value)) return color;
  }
  const auto settings = SpaceLookSettings(record, AppearanceMode::kSpectrum);
  if (!settings) return std::nullopt;
  if (settings->custom1) return settings->custom1;
  if (const auto* preset = FindPreset(settings->theme, settings->preset)) return preset->primary;
  // A theme that is not on this computer shows as its rules' theme in that one's default shade.
  if (ThemeMissing(settings->theme) && !ThemePresets(settings->theme).empty()) return DefaultThemePreset(settings->theme).primary;
  return std::nullopt;
}

// The Profile's Spaces, with the main window's current one first. A new main
// window starts in the first Space in the registry.
std::vector<SpaceChoice> SpaceChoices(Profile* profile, BrowserWindowInterface* main) {
  std::vector<SpaceChoice> choices;
  if (profile->IsOffTheRecord() || !HasWritableWorkspaceRegistry(profile->GetPrefs())) return choices;
  const std::string active = main ? ActiveSpace(main) : std::string();
  const base::ListValue* spaces = profile->GetPrefs()->GetDict(kWorkspaceRegistryPref).FindList("spaces");
  if (!spaces) return choices;
  for (const auto& value : *spaces) {
    const auto& record = value.GetDict();
    SpaceChoice choice{*record.FindString("id"), base::UTF8ToUTF16(*record.FindString("name")),
                       SpaceIcon(record), SavedSwatch(record), profile->GetPath(), LocalProfileDisplayName(profile)};
    if (choice.id == active) {
      choices.insert(choices.begin(), std::move(choice));
    } else {
      choices.push_back(std::move(choice));
    }
  }
  return choices;
}

bool CanOpenWindowFor(Profile* profile);

// What the Space menu offers: the Quick Window's own Profile's Spaces first (its main window's current one first), then
// those of every other Profile open in this browser, a Profile at a time by name. A Private or Guest window offers only its
// own (none): its page is never handed to another Profile.
std::vector<SpaceChoice> AllSpaceChoices(Profile* profile, BrowserWindowInterface* main) {
  std::vector<SpaceChoice> choices = SpaceChoices(profile, main);
  if (profile->IsOffTheRecord() || profile->IsGuestSession()) return choices;
  ProfileManager* manager = g_browser_process->profile_manager();
  if (!manager) return choices;
  std::vector<std::pair<std::u16string, Profile*>> others;
  for (Profile* other : manager->GetLoadedProfiles()) {
    if (other == profile || other->IsOffTheRecord() || other->IsGuestSession() || other->IsSystemProfile() ||
        !other->IsRegularProfile() || IsProfileBeingDeleted(other->GetPath()) || !CanOpenWindowFor(other) ||
        !HasWritableWorkspaceRegistry(other->GetPrefs())) {
      continue;
    }
    others.emplace_back(LocalProfileDisplayName(other), other);
  }
  std::stable_sort(others.begin(), others.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  for (const auto& [name, other] : others) {
    std::vector<SpaceChoice> spaces = SpaceChoices(other, MainWindow(other));
    std::move(spaces.begin(), spaces.end(), std::back_inserter(choices));
  }
  return choices;
}

// Loads, without opening a window, each Profile in the Profile list that isn't loaded yet, so the Space menu can offer its
// Spaces too: only the Profiles with a window come up at launch, and a Profile imported from Arc often has one Space and no
// window. `loaded` runs as each one arrives. Not from a Private or Guest window, whose menu offers no other Profile.
void LoadListedProfiles(Profile* own, base::RepeatingClosure loaded) {
  if (own->IsOffTheRecord() || own->IsGuestSession()) return;
  ProfileManager* manager = g_browser_process->profile_manager();
  if (!manager) return;
  int started = 0;
  for (const ProfileAttributesEntry* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributes()) {
    const base::FilePath path = entry->GetPath();
    if (entry->IsOmitted() || entry->IsEphemeral() || manager->GetProfileByPath(path) || IsProfileBeingDeleted(path) ||
        IsProfileDirectoryMarkedForDeletion(path)) {
      continue;
    }
    if (++started > 16) break;
    manager->LoadProfileByPath(path, /*incognito=*/false, base::BindOnce([](base::RepeatingClosure loaded, Profile* profile) {
      if (profile) loaded.Run();
    }, loaded));
  }
}

// The site the memory files a page under: its registrable domain (mail and
// docs of one company share it), or its host when it has none. Empty for what
// isn't a web page (the Start Page, a data: page).
std::string SiteOf(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() || !url.has_host()) return std::string();
  const std::string domain = net::registry_controlled_domains::GetDomainAndRegistry(
      url, net::registry_controlled_domains::INCLUDE_PRIVATE_REGISTRIES);
  return QuickWindowSiteKey(domain.empty() ? url.host() : domain);
}

// The page a Quick Window shows.
GURL ShownPage(BrowserWindowInterface* quick) {
  TabStripModel* model = quick->GetTabStripModel();
  content::WebContents* contents = model && model->active_index() != TabStripModel::kNoTab
                                       ? model->GetWebContentsAt(model->active_index())
                                       : nullptr;
  return contents ? contents->GetVisibleURL() : GURL();
}

bool RememberOn(Profile* profile) {
  return profile->GetPrefs()->GetBoolean(kQuickWindowRememberSitePref);
}

std::vector<SiteSpace> SiteSpaces(Profile* profile) {
  return ReadSiteSpaces(profile->GetPrefs()->GetList(kQuickWindowSiteSpacesPref));
}

void SetSiteSpaces(Profile* profile, const std::vector<SiteSpace>& entries) {
  profile->GetPrefs()->SetList(kQuickWindowSiteSpacesPref, WriteSiteSpaces(entries));
}

std::set<std::string> SpaceIds(const std::vector<SpaceChoice>& choices) {
  std::set<std::string> ids;
  for (const SpaceChoice& choice : choices) ids.insert(choice.id);
  return ids;
}

int OpenQuickWindows(Profile* profile) {
  int open = 0;
  ProfileBrowserCollection::GetForProfile(profile)->ForEach([&open](BrowserWindowInterface* browser) {
    open += IsQuickWindow(browser);
    return true;
  });
  return open;
}

// A window of this Profile can be made now: CreateBrowserWindow CHECKs this,
// and it changes while the browser runs (policy turning Private browsing off,
// a Profile being deleted, shutdown).
bool CanOpenWindowFor(Profile* profile) {
  return profile && GetBrowserWindowCreationStatusForProfile(*profile) == BrowserWindowInterface::CreationStatus::kOk;
}

// The Profile's main window, ready for a page: one a Profile switch hid is
// switched back to, as the Profile switcher does (never a second window), and
// with none at all a new one is made.
BrowserWindowInterface* RevealMainWindow(Profile* profile) {
  BrowserWindowInterface* main = MainWindow(profile);
  if (main && IsHiddenByHandOff(main)) {
    BrowserWindowInterface* front = FrontNormalWindow();
    if (front && front != main) HandOffToWindow(front, main);
    // Without a window to hand over from, show it alone, marked as shown.
    if (IsHiddenByHandOff(main)) ShowHandedOffWindow(main);
  }
  // CreateBrowserWindow CHECKs that the Profile still allows windows (Private
  // browsing can be turned off by policy while a Private window is open).
  if (!main && CanOpenWindowFor(profile))
    main = CreateBrowserWindow(BrowserWindowCreateParams(*profile, /*from_user_gesture=*/true));
  return main;
}

// The Space a link routing rule sends `url` to (link_routing.h), if any: the rules of links.toml that apply to this Profile first (their Space names are looked up
// in the Profile's Spaces now, so a renamed Space is followed at once), then the Profile's own rules (link_file_routes.h).
std::optional<std::string> RoutedSpace(Profile* profile, const GURL& url) {
  PrefService* prefs = profile->GetPrefs();
  return RouteLinkForProfile(LinkRouteProfileName(profile), prefs->GetDict(kWorkspaceRegistryPref), prefs->GetList(kLinkRoutesPref), url);
}

// A routed link: a new tab at the top of Today in `space`, in front.
void OpenTabInSpace(BrowserWindowInterface* main, const GURL& url, const std::string& space) {
  auto contents = content::WebContents::Create(content::WebContents::CreateParams(main->GetProfile()));
  content::WebContents* page = contents.get();
  if (CanUseSpaces(main)) SetTabSpace(page, space);
  TabStripModel* model = main->GetTabStripModel();
  model->InsertWebContentsAt(model->IndexOfFirstNonPinnedTab(), std::move(contents), AddTabTypes::ADD_ACTIVE);
  content::NavigationController::LoadURLParams load(url);
  load.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
  page->GetController().LoadURLWithParams(load);
  RefreshSpaces(main);
  main->GetWindow()->Show();
  main->GetWindow()->Activate();
}

// How the Space a Quick Window's page goes to was decided. Only a Space the
// person picks from the menu is remembered for the site.
enum class SpacePick {
  kCurrent,  // the primary button, ⌘O, or an automatic move
  kChosen,   // an explicit menu choice, remembered for the site
  kRouted,   // an automatic move to a link routing rule's Space
};

// Move the live tab to the top of Today. Detaching the last tab closes the
// popup, so finish all destination checks before detaching it.
void OpenInMainWindow(base::WeakPtr<BrowserWindowInterface> quick, std::optional<std::string> space, SpacePick pick) {
  if (!quick || !IsQuickWindow(quick.get())) return;
  TabStripModel* source = quick->GetTabStripModel();
  if (source->closing_all() || source->empty() || source->active_index() == TabStripModel::kNoTab) return;
  Profile* profile = quick->GetProfile();
  const auto& registry = profile->GetPrefs()->GetDict(kWorkspaceRegistryPref);
  if (pick == SpacePick::kChosen &&
      (!space || profile->IsOffTheRecord() || !HasWritableWorkspaceRegistry(profile->GetPrefs()) ||
       !HasSpaceID(registry, *space))) {
    return;
  }
  BrowserWindowInterface* main = RevealMainWindow(profile);
  if (!main) return;
  TabStripModel* model = main->GetTabStripModel();
  if (model->closing_all() || source->closing_all() || source->active_index() == TabStripModel::kNoTab) return;
  std::string destination;
  std::string remembered_site;
  std::set<std::string> available_spaces;
  if (CanUseSpaces(main)) {
    destination = ActiveSpace(main);
    if (space && HasSpaceID(profile->GetPrefs()->GetDict(kWorkspaceRegistryPref), *space)) {
      destination = *space;
      if (pick == SpacePick::kChosen && RememberOn(profile)) {
        remembered_site = SiteOf(ShownPage(quick.get()));
        if (!remembered_site.empty()) available_spaces = SpaceIds(SpaceChoices(profile, main));
      }
    }
  }
  if (pick == SpacePick::kChosen && destination != *space) return;
  model->ExitFocusMode(TabGroupFocusExitReason::kActiveTabGroupOperation);
  std::unique_ptr<tabs::TabModel> tab = source->DetachTabAtForInsertion(source->active_index());
  content::WebContents* contents = tab->GetContents();
  if (!destination.empty()) SetTabSpace(contents, destination);
  const int index =
      model->InsertDetachedTabAt(model->IndexOfFirstNonPinnedTab(), std::move(tab), AddTabTypes::ADD_ACTIVE);
  // The Quick Window isn't saved with the session, so the page's history so
  // far was never written; insertion records only the tab. Write it now, as a
  // restored tab's is, or the next launch drops the tab.
  if (SessionService* service = SessionServiceFactory::GetForProfile(profile))
    service->TabRestored(contents, model->IsTabPinned(index));
  if (!remembered_site.empty()) {
    SetSiteSpaces(profile, RememberSiteSpace(PruneSiteSpaces(SiteSpaces(profile), available_spaces),
                                           remembered_site, destination));
  }
  RefreshSpaces(main);
  main->GetWindow()->Show();
  main->GetWindow()->Activate();
}

// A Space of another Profile, chosen from the menu: a page can't move between Profiles (each has its own sign-ins and
// storage), so the address opens there as a new tab at the top of the Space's Today, the way a routed link does, and the
// Quick Window closes. Nothing is remembered for the site: the memory is the Profile's own.
void OpenInOtherProfile(base::WeakPtr<BrowserWindowInterface> quick, base::FilePath path, std::string space) {
  if (!quick || !IsQuickWindow(quick.get()) || quick->GetProfile()->IsOffTheRecord()) return;
  ProfileManager* manager = g_browser_process->profile_manager();
  Profile* other = manager ? manager->GetProfileByPath(path) : nullptr;
  if (!other || other == quick->GetProfile() || other->IsOffTheRecord() || !HasWritableWorkspaceRegistry(other->GetPrefs()) ||
      !HasSpaceID(other->GetPrefs()->GetDict(kWorkspaceRegistryPref), space)) {
    return;
  }
  const GURL url = ShownPage(quick.get());
  BrowserWindowInterface* main = RevealMainWindow(other);
  if (!main || main->GetTabStripModel()->closing_all()) return;
  if (url.is_valid() && !url.is_empty() && !url.SchemeIs("about")) {
    OpenTabInSpace(main, url, space);
  } else if (CanUseSpaces(main)) {
    // The Start Page: nothing to carry over; the Profile's window shows the Space.
    SwitchSpace(main, space);
    main->GetWindow()->Show();
    main->GetWindow()->Activate();
  }
  quick->GetWindow()->Close();
}

void OpenInMainWindowSoon(BrowserWindowInterface* quick, std::optional<std::string> space, SpacePick pick) {
  // Posted: the move closes the Quick Window, whose button or menu is still
  // on the stack.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&OpenInMainWindow, quick->GetWeakPtr(), std::move(space), pick));
}

constexpr int kPickerWidth = 248;
constexpr int kPickerRowHeight = 30;
constexpr int kPickerMaxRows = 8;

// Little Crescent's bar drawn in the toolbar's own colours, so the badge, the Open in Space button and the Space menu follow
// the Space's theme as the toolbar does: its text, quieter, on washes of it.
struct BarColors {
  SkColor toolbar = SK_ColorTRANSPARENT;
  SkColor text = SK_ColorTRANSPARENT;
  SkColor ink = SK_ColorTRANSPARENT;    // the badge's text
  SkColor dim = SK_ColorTRANSPARENT;    // shortcuts, breadcrumbs, marks
  SkColor fill = SK_ColorTRANSPARENT;   // the Open in Space button
  SkColor wash = SK_ColorTRANSPARENT;   // the badge, a shortcut's key cap, the current Space's row
  SkColor hover = SK_ColorTRANSPARENT;
  SkColor line = SK_ColorTRANSPARENT;
  bool dark = true;
  bool operator==(const BarColors&) const = default;
};

BarColors BarColorsFrom(const ui::ColorProvider& provider) {
  BarColors colors;
  colors.toolbar = provider.GetColor(kColorToolbar);
  colors.text = provider.GetColor(kColorToolbarText);
  const auto mix = [&](float amount) { return color_utils::AlphaBlend(colors.text, colors.toolbar, amount); };
  colors.ink = mix(0.78f);
  colors.dim = mix(0.58f);
  colors.fill = mix(0.06f);
  colors.wash = mix(0.10f);
  colors.hover = mix(0.14f);
  colors.line = mix(0.18f);
  colors.dark = color_utils::IsDark(colors.toolbar);
  return colors;
}

std::unique_ptr<views::Label> PickerLabel(std::u16string_view text, SkColor color) {
  auto label = std::make_unique<views::Label>(text);
  label->SetAutoColorReadabilityEnabled(false);
  label->SetSubpixelRenderingEnabled(false);
  label->SetEnabledColor(color);
  label->SetHorizontalAlignment(gfx::ALIGN_LEFT);
  label->SetElideBehavior(gfx::ELIDE_TAIL);
  return label;
}

class OpenSpaceButton : public views::Button {
  METADATA_HEADER(OpenSpaceButton, views::Button)
 public:
  explicit OpenSpaceButton(PressedCallback callback) : Button(std::move(callback)) {
    SetFocusBehavior(FocusBehavior::ALWAYS);
    SetInstallFocusRingOnFocus(true);
    views::InstallRoundRectHighlightPathGenerator(this, gfx::Insets(1), 7);
    SetRequestFocusOnPress(false);
    SetLayoutManager(std::make_unique<views::FlexLayout>())
        ->SetCrossAxisAlignment(views::LayoutAlignment::kCenter)
        .SetInteriorMargin(gfx::Insets::VH(0, 9));
    title_ = AddChildView(PickerLabel(u"", SK_ColorWHITE));
    title_->SetMaximumWidthSingleLine(132);
    title_->SetProperty(views::kFlexBehaviorKey, views::FlexSpecification(
        views::LayoutOrientation::kHorizontal, views::MinimumFlexSizeRule::kScaleToMinimum));
    shortcut_ = AddChildView(PickerLabel(u"", SK_ColorWHITE));
    shortcut_->SetFontList(shortcut_->font_list().DeriveWithSizeDelta(-1));
    shortcut_->SetHorizontalAlignment(gfx::ALIGN_CENTER);
    shortcut_->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(2, 5)));
    shortcut_->SetProperty(views::kMarginsKey, gfx::Insets::TLBR(0, 6, 0, 0));
    shortcut_->SetProperty(views::kFlexBehaviorKey, views::FlexSpecification(
        views::LayoutOrientation::kHorizontal, views::MinimumFlexSizeRule::kPreferredSnapToZero).WithOrder(2));
    for (auto* label : {title_.get(), shortcut_.get()}) {
      label->SetCanProcessEventsWithinSubtree(false);
      label->GetViewAccessibility().SetIsIgnored(true);
    }
  }

  void Update(const std::u16string& title, const std::u16string& shortcut, const BarColors& colors) {
    if (title_->GetText() != title) {
      title_->SetText(title);
      constexpr std::u16string_view prefix = u"Open in ";
      if (title.starts_with(prefix)) {
        title_->SetTextStyleRange(views::style::STYLE_EMPHASIZED, gfx::Range(prefix.size(), title.size()));
      }
      GetViewAccessibility().SetName(title);
    }
    shortcut_->SetText(shortcut);
    shortcut_->SetVisible(!shortcut.empty());
    if (colors_ == colors) return;
    colors_ = colors;
    title_->SetEnabledColor(colors.text);
    shortcut_->SetEnabledColor(colors.dim);
    shortcut_->SetBackground(views::CreateRoundedRectBackground(colors.wash, 4));
    UpdateHover();
  }

  std::u16string GetText() const { return std::u16string(title_->GetText()); }

 private:
  void StateChanged(ButtonState old_state) override {
    Button::StateChanged(old_state);
    UpdateHover();
  }

  void UpdateHover() {
    SetBackground(GetState() == STATE_HOVERED || GetState() == STATE_PRESSED
                      ? views::CreateRoundedRectBackground(colors_.hover, 7)
                      : nullptr);
  }

  raw_ptr<views::Label> title_;
  raw_ptr<views::Label> shortcut_;
  BarColors colors_;
};

BEGIN_METADATA(OpenSpaceButton)
END_METADATA

// A row of the Space menu: the Space's icon, then, when the menu holds more than one Profile's Spaces, its Profile as a
// breadcrumb ("Fun › Weekend"), then its name.
class SpacePickerRow : public views::Button {
  METADATA_HEADER(SpacePickerRow, views::Button)
 public:
  SpacePickerRow(PressedCallback callback, base::RepeatingClosure hovered, const SpaceChoice& choice, const BarColors& bar,
                 const ThemeTokens& accent, bool current, bool remembered, bool breadcrumb, bool other_profile)
      : Button(std::move(callback)), hovered_(std::move(hovered)), bar_(bar), accent_(accent), current_(current) {
    SetPreferredSize(gfx::Size(1, kPickerRowHeight));
    SetFocusBehavior(FocusBehavior::ACCESSIBLE_ONLY);
    SetRequestFocusOnPress(false);
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal, gfx::Insets::VH(0, 5), 6));
    layout->set_cross_axis_alignment(views::LayoutAlignment::kCenter);
    const PrismColor swatch = choice.color.value_or(accent.accent);
    auto* icon = AddChildView(PickerLabel(choice.icon.empty() ? u"●" : choice.icon, themecolor::InkOn(swatch)));
    icon->SetHorizontalAlignment(gfx::ALIGN_CENTER);
    icon->SetPreferredSize(gfx::Size(22, 22));
    icon->SetBackground(views::CreateRoundedRectBackground(swatch, 6));
    icon->SetProperty(views::kMarginsKey, gfx::Insets::TLBR(0, 0, 0, 2));
    if (breadcrumb) {
      profile_ = AddChildView(PickerLabel(choice.profile_name, bar.dim));
      profile_->SetMaximumWidthSingleLine(84);
      separator_ = AddChildView(PickerLabel(u"›", bar.dim));
    }
    name_ = AddChildView(PickerLabel(choice.name, bar.text));
    layout->SetFlexForView(name_, 1);
    if (remembered) {
      auto* marker = AddChildView(PickerLabel(u"●", bar.dim));
      marker->SetTooltipText(u"Remembered for this site");
    }
    if (current) check_ = AddChildView(PickerLabel(u"✓", bar.dim));
    for (views::View* child : children()) {
      child->SetCanProcessEventsWithinSubtree(false);
      child->GetViewAccessibility().SetIsIgnored(true);
    }
    GetViewAccessibility().SetRole(ax::mojom::Role::kListBoxOption);
    GetViewAccessibility().SetName(breadcrumb ? base::StrCat({choice.name, u", ", choice.profile_name}) : choice.name);
    if (other_profile) {
      GetViewAccessibility().SetDescription(base::StrCat({u"Opens the page in the Profile ", choice.profile_name}));
    } else if (current || remembered) {
      GetViewAccessibility().SetDescription(
          current && remembered ? u"Current Space, remembered for this site"
                                : current ? u"Current Space" : u"Remembered for this site");
    }
    UpdateStyle();
  }

  void Select(bool selected) {
    selected_ = selected;
    GetViewAccessibility().SetIsSelected(selected);
    UpdateStyle();
  }

 private:
  void StateChanged(ButtonState old_state) override {
    Button::StateChanged(old_state);
    // The pointer takes the selection, so one row is lit at a time.
    if (GetState() == STATE_HOVERED && !selected_) hovered_.Run();
    UpdateStyle();
  }

  void UpdateStyle() {
    const bool highlighted = selected_ || GetState() == STATE_PRESSED;
    // Highlighted in the Space's accent, as the sidebar's selected tab is; the rest in the toolbar's colours.
    const SkColor text = highlighted ? SkColor(accent_.panel_selected_text) : bar_.text;
    const SkColor quiet = highlighted ? color_utils::AlphaBlend(text, SkColor(accent_.panel_selected), 0.7f) : bar_.dim;
    name_->SetEnabledColor(text);
    for (views::Label* label : {profile_.get(), separator_.get(), check_.get()}) {
      if (label) label->SetEnabledColor(quiet);
    }
    SetBackground(highlighted || current_
                      ? views::CreateRoundedRectBackground(highlighted ? SkColor(accent_.panel_selected) : bar_.wash, 6)
                      : nullptr);
  }

  const base::RepeatingClosure hovered_;
  const BarColors bar_;
  const ThemeTokens accent_;
  const bool current_;
  raw_ptr<views::Label> profile_ = nullptr;
  raw_ptr<views::Label> separator_ = nullptr;
  raw_ptr<views::Label> name_ = nullptr;
  raw_ptr<views::Label> check_ = nullptr;
  bool selected_ = false;
};

BEGIN_METADATA(SpacePickerRow)
END_METADATA

// The Space menu: a short list, so no search. The keyboard moves through it (Up, Down, Return; Escape closes it).
class SpacePicker : public views::View {
  METADATA_HEADER(SpacePicker, views::View)
 public:
  using ChooseSpace = base::RepeatingCallback<void(const std::string& space, const base::FilePath& profile)>;

  SpacePicker(Profile* profile, std::vector<SpaceChoice> choices, const std::string& remembered, const BarColors& bar,
              ChooseSpace choose, base::RepeatingClosure forget, base::RepeatingClosure dismiss)
      : choices_(std::move(choices)), choose_(std::move(choose)), dismiss_(std::move(dismiss)) {
    const ThemeTokens accent = CurrentThemeTokens(profile);
    SetFocusBehavior(FocusBehavior::ALWAYS);
    SetBackground(views::CreateRoundedRectBackground(bar.toolbar, 10));
    SetBorder(views::CreateRoundedRectBorder(1, 10, bar.line));
    SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets(4)));
    GetViewAccessibility().SetRole(ax::mojom::Role::kListBox);
    GetViewAccessibility().SetName(u"Spaces");

    auto* scroll = AddChildView(std::make_unique<views::ScrollView>());
    UseSubtleScrollBars(scroll, bar.text);
    scroll->SetHorizontalScrollBarMode(views::ScrollView::ScrollBarMode::kDisabled);
    scroll->SetVerticalScrollBarMode(views::ScrollView::ScrollBarMode::kHiddenButEnabled);
    scroll->SetBackgroundColor(std::nullopt);
    scroll->SetDrawOverflowIndicator(false);
    scroll->ClipHeightTo(0, kPickerRowHeight * kPickerMaxRows);
    auto* list = scroll->SetContents(std::make_unique<views::View>());
    list->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical));
    const base::FilePath own = profile->GetPath();
    // The Profile shows as a breadcrumb in every row once the menu holds another Profile's Spaces.
    const bool breadcrumbs = std::ranges::any_of(choices_, [&](const SpaceChoice& c) { return c.profile != own; });
    for (size_t i = 0; i < choices_.size(); ++i) {
      const SpaceChoice& choice = choices_[i];
      const bool own_space = choice.profile == own;
      rows_.push_back(list->AddChildView(std::make_unique<SpacePickerRow>(
          base::BindRepeating(choose_, choice.id, choice.profile),
          base::BindRepeating(&SpacePicker::UpdateSelection, base::Unretained(this), i, false), choice, bar, accent, i == 0,
          own_space && choice.id == remembered, breadcrumbs, !own_space)));
    }
    int height = std::min(static_cast<int>(rows_.size()), kPickerMaxRows) * kPickerRowHeight + 8;
    if (!remembered.empty()) {
      auto* forget_button = AddChildView(std::make_unique<views::LabelButton>(std::move(forget), u"Forget for this site"));
      forget_button->SetEnabledTextColors(bar.dim);
      forget_button->SetFocusBehavior(FocusBehavior::ALWAYS);
      forget_button->SetPreferredSize(gfx::Size(1, 25));
      height += 25;
    }
    SetPreferredSize(gfx::Size(kPickerWidth, height));
    if (!rows_.empty()) UpdateSelection(0, false);
  }

 private:
  bool OnKeyPressed(const ui::KeyEvent& event) override {
    switch (event.key_code()) {
      case ui::VKEY_ESCAPE:
        dismiss_.Run();
        return true;
      case ui::VKEY_RETURN:
      case ui::VKEY_SPACE:
        if (!rows_.empty()) choose_.Run(choices_[selected_].id, choices_[selected_].profile);
        return true;
      case ui::VKEY_DOWN:
      case ui::VKEY_UP:
        if (!rows_.empty()) {
          const size_t delta = event.key_code() == ui::VKEY_DOWN ? 1 : rows_.size() - 1;
          UpdateSelection((selected_ + delta) % rows_.size(), true);
        }
        return true;
      default:
        return false;
    }
  }

  void UpdateSelection(size_t index, bool scroll) {
    rows_[selected_]->Select(false);
    selected_ = index;
    rows_[selected_]->Select(true);
    GetViewAccessibility().SetActiveDescendant(*rows_[selected_]);
    if (scroll) rows_[selected_]->ScrollViewToVisible();
  }

  const std::vector<SpaceChoice> choices_;
  const ChooseSpace choose_;
  const base::RepeatingClosure dismiss_;
  std::vector<raw_ptr<SpacePickerRow>> rows_;  // one for each of `choices_`, in its order
  size_t selected_ = 0;
};

BEGIN_METADATA(SpacePicker)
END_METADATA

class SpacePickerBubble : public views::BubbleDialogDelegate {
 public:
  explicit SpacePickerBubble(views::View* anchor)
      : BubbleDialogDelegate(anchor, views::BubbleBorder::FLOAT, views::BubbleBorder::NO_SHADOW,
                             /*autosize=*/true) {
    SetTitle(u"Choose a Space");
    SetAccessibleTitle(u"Choose a Space");
    SetButtons(static_cast<int>(ui::mojom::DialogButton::kNone));
    SetShowTitle(false);
    SetShowCloseButton(false);
    SetBackgroundColor(SK_ColorTRANSPARENT);
    set_border_style({.draw_border_stroke = false});
    set_corner_radius(0);
    set_margins(gfx::Insets());
    set_adjust_if_offscreen(false);
    set_highlight_button_when_shown(false);
    set_focus_traversable_from_anchor_view(false);
  }

  gfx::Rect GetBubbleBounds() override {
    gfx::Rect bounds = BubbleDialogDelegate::GetBubbleBounds();
    const gfx::Rect anchor = GetAnchorRect();
    if (anchor.IsEmpty()) return bounds;
    // Just under the Open in Space button, lined up with its far edge (the chevron's).
    const int x = base::i18n::IsRTL() ? anchor.x() : anchor.right() - bounds.width();
    bounds.set_origin(gfx::Point(x, anchor.bottom() + 4));
    bounds.AdjustToFit(display::Screen::Get()->GetDisplayMatching(anchor).work_area());
    return bounds;
  }
};

class QuickWindowProfileBadge : public views::Label {
  METADATA_HEADER(QuickWindowProfileBadge, views::Label)

 public:
  explicit QuickWindowProfileBadge(BrowserWindowInterface* browser) : browser_(browser) {
    SetFontList(font_list().DeriveWithSizeDelta(-2).DeriveWithWeight(gfx::Font::Weight::SEMIBOLD));
    SetMaximumWidthSingleLine(96);
    SetHorizontalAlignment(gfx::ALIGN_CENTER);
    SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(2, 5)));
    SetProperty(views::kMarginsKey, gfx::Insets::VH(0, 5));
    SetAutoColorReadabilityEnabled(false);
    SetSubpixelRenderingEnabled(false);
    SetVisible(false);
  }

  void Refresh() {
    const bool quick = IsQuickWindow(browser_);
    SetVisible(quick);
    if (!quick) return;
    Profile* profile = browser_->GetProfile();
    if (!prefs_.IsObserved(prefs::kProfileName)) {
      prefs_.Init(profile->GetPrefs());
      prefs_.Add(prefs::kProfileName, base::BindRepeating(&QuickWindowProfileBadge::ScheduleRefresh,
                                                        base::Unretained(this)));
    }
    std::u16string name;
    if (profile->IsGuestSession()) name = u"Guest";
    else if (profile->IsOffTheRecord()) name = u"Private";
    else name = LocalProfileDisplayName(profile);
    if (name.empty()) name = u"Profile";
    if (GetText() != name) {
      SetText(name);
      SetTooltipText(name);
      GetViewAccessibility().SetName(base::StrCat({u"Profile: ", name}));
    }
    // The toolbar's own colours (they follow the main window's Space, as the toolbar does): its text, quieter, on a light wash of it.
    if (const ui::ColorProvider* provider = GetColorProvider()) {
      const BarColors colors = BarColorsFrom(*provider);
      if (colors != colors_) {
        colors_ = colors;
        SetEnabledColor(colors.ink);
        SetBackground(views::CreateRoundedRectBackground(colors.wash, 5));
      }
    }
  }

 private:
  void ScheduleRefresh() {
    // The Profile attributes cache also listens for the preference change.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&QuickWindowProfileBadge::Refresh, weak_factory_.GetWeakPtr()));
  }

  void OnThemeChanged() override {
    views::Label::OnThemeChanged();
    if (GetVisible()) ScheduleRefresh();
  }

  const raw_ptr<BrowserWindowInterface> browser_;
  BarColors colors_;
  PrefChangeRegistrar prefs_;
  base::WeakPtrFactory<QuickWindowProfileBadge> weak_factory_{this};
};

BEGIN_METADATA(QuickWindowProfileBadge)
END_METADATA

class QuickWindowNavigation : public views::View {
  METADATA_HEADER(QuickWindowNavigation, views::View)

 public:
  explicit QuickWindowNavigation(BrowserWindowInterface* browser) : browser_(browser) {
    SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal, gfx::Insets::VH(0, 2), 2))
        ->set_cross_axis_alignment(views::LayoutAlignment::kCenter);
    back_ = AddButton(IDC_BACK, vector_icons::kBackArrowOldIcon, u"Back");
    forward_ = AddButton(IDC_FORWARD, vector_icons::kForwardArrowOldIcon, u"Forward");
    SetVisible(false);
  }

  void Refresh() {
    const bool quick = IsQuickWindow(browser_);
    SetVisible(quick);
    if (!quick) return;
    auto* page = browser_->GetTabStripModel()->GetActiveWebContents();
    back_->SetEnabled(page && chrome::CanGoBack(page));
    forward_->SetEnabled(page && chrome::CanGoForward(page));
  }

 private:
  views::ImageButton* AddButton(int command, const gfx::VectorIcon& icon, const std::u16string& name) {
    auto* button = AddChildView(views::CreateVectorImageButtonWithNativeTheme(
        base::BindRepeating(&QuickWindowNavigation::Go, base::Unretained(this), command), icon, 16));
    button->SetFocusBehavior(FocusBehavior::ALWAYS);
    button->SetTooltipText(name);
    button->GetViewAccessibility().SetName(name);
    SetShortcutTooltip(button, browser_, name, command);
    return button;
  }

  void Go(int command) {
    // Navigation can update the toolbar while its button callback is on the stack.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(
            [](base::WeakPtr<BrowserWindowInterface> window, int command) {
              if (window && window->GetTabStripModel()->GetActiveWebContents() &&
                  chrome::IsCommandEnabled(window.get(), command)) {
                chrome::ExecuteCommand(window.get(), command);
              }
            },
            browser_->GetWeakPtr(), command));
  }

  const raw_ptr<BrowserWindowInterface> browser_;
  raw_ptr<views::ImageButton> back_;
  raw_ptr<views::ImageButton> forward_;
};

BEGIN_METADATA(QuickWindowNavigation)
END_METADATA

class QuickWindowBar : public views::View,
                       public BrowserCollectionObserver,
                       public TabStripModelObserver {
  METADATA_HEADER(QuickWindowBar, views::View)

 public:
  explicit QuickWindowBar(BrowserWindowInterface* browser) : browser_(browser) {
    SetProperty(views::kFlexBehaviorKey,
                views::FlexSpecification(views::LayoutOrientation::kHorizontal,
                                         views::MinimumFlexSizeRule::kScaleToMinimum));
    SetLayoutManager(std::make_unique<views::FlexLayout>())
        ->SetCrossAxisAlignment(views::LayoutAlignment::kCenter)
        .SetInteriorMargin(gfx::Insets::VH(0, 6))
        .SetDefault(views::kMarginsKey, gfx::Insets::VH(0, 1));
    group_ = AddChildView(std::make_unique<views::View>());
    group_->SetProperty(views::kFlexBehaviorKey,
                        views::FlexSpecification(views::LayoutOrientation::kHorizontal,
                                                 views::MinimumFlexSizeRule::kScaleToMinimum));
    group_->GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
    group_->GetViewAccessibility().SetName(u"Open in Space");
    group_->SetLayoutManager(std::make_unique<views::FlexLayout>())
        ->SetCrossAxisAlignment(views::LayoutAlignment::kCenter);
    open_ = group_->AddChildView(std::make_unique<OpenSpaceButton>(
        base::BindRepeating(&QuickWindowBar::OpenInCurrentSpace, base::Unretained(this))));
    open_->SetProperty(views::kFlexBehaviorKey,
                       views::FlexSpecification(views::LayoutOrientation::kHorizontal,
                                                views::MinimumFlexSizeRule::kScaleToMinimum));
    SetShortcutTooltip(open_, base::BindRepeating(
        [](OpenSpaceButton* button, base::WeakPtr<BrowserWindowInterface> window) -> std::optional<ShortcutTip> {
          if (!window) return std::nullopt;
          return ShortcutTip{.name = button->GetText(), .shortcut = CurrentShortcut(window.get(), IDC_OPEN_FILE)};
        },
        base::Unretained(open_), browser_->GetWeakPtr()));
    divider_ = group_->AddChildView(std::make_unique<views::View>());
    divider_->SetPreferredSize(gfx::Size(1, 16));
    spaces_ = group_->AddChildView(views::CreateVectorImageButtonWithNativeTheme(
        base::BindRepeating(&QuickWindowBar::ShowSpaces, base::Unretained(this)),
        vector_icons::kKeyboardArrowDownIcon, 16));
    // AppKit dismisses a bubble on the outside mouse-down. Toggle on that
    // same press so releasing over the chevron cannot reopen the picker.
    spaces_->button_controller()->set_notify_action(views::ButtonController::NotifyAction::kOnPress);
    spaces_->SetPreferredSize(gfx::Size(26, 26));
    spaces_->SetImageHorizontalAlignment(views::ImageButton::ALIGN_CENTER);
    spaces_->SetImageVerticalAlignment(views::ImageButton::ALIGN_MIDDLE);
    spaces_->SetFocusBehavior(FocusBehavior::ALWAYS);
    spaces_->SetTooltipText(u"Choose a Space");
    spaces_->GetViewAccessibility().SetName(u"Choose a Space");
    spaces_->GetViewAccessibility().SetHasPopup(ax::mojom::HasPopup::kDialog);
    spaces_->GetViewAccessibility().SetIsCollapsed();
    SetVisible(false);
  }

  void Refresh() {
    const bool quick = IsQuickWindow(browser_);
    if (GetVisible() != quick) SetVisible(quick);
    if (!quick) return;
    Profile* profile = browser_->GetProfile();
    if (!windows_.IsObserving()) {
      windows_.Observe(ProfileBrowserCollection::GetForProfile(profile));
      prefs_.Init(profile->GetPrefs());
      prefs_.Add(kWorkspaceRegistryPref, base::BindRepeating(&QuickWindowBar::Refresh, base::Unretained(this)));
      LoadListedProfiles(profile, base::BindRepeating(&QuickWindowBar::ScheduleRefresh, weak_factory_.GetWeakPtr()));
    }
    BrowserWindowInterface* main = MainWindow(profile);
    TabStripModel* main_tabs = main ? main->GetTabStripModel() : nullptr;
    if (main_tabs != main_tabs_) {
      if (main_tabs_) main_tabs_->RemoveObserver(this);
      main_tabs_ = main_tabs;
      if (main_tabs_) main_tabs_->AddObserver(this);
    }
    const auto choices = SpaceChoices(profile, main);
    // In the toolbar's colours, as the Profile badge is, so the button follows the Space's theme.
    if (const ui::ColorProvider* provider = GetColorProvider()) {
      const BarColors colors = BarColorsFrom(*provider);
      if (colors != bar_colors_) {
        bar_colors_ = colors;
        group_->SetBackground(views::CreateRoundedRectBackground(colors.fill, 7));
        group_->SetBorder(views::CreateRoundedRectBorder(1, 7, colors.line));
        divider_->SetBackground(views::CreateSolidBackground(colors.line));
        UpdateChevron();
      }
    }
    open_->Update(QuickWindowOpenLabel(choices.empty() ? std::u16string() : choices.front().name),
                  CurrentShortcutText(browser_, IDC_OPEN_FILE), bar_colors_);
    spaces_->SetEnabled(!choices.empty() || !AllSpaceChoices(profile, main).empty());
  }

  // BrowserCollectionObserver and TabStripModelObserver:
  void OnBrowserCreated(BrowserWindowInterface*) override { ScheduleRefresh(); }
  void OnBrowserClosed(BrowserWindowInterface*) override { ScheduleRefresh(); }
  void OnBrowserActivated(BrowserWindowInterface*) override { ScheduleRefresh(); }
  void OnTabStripModelChanged(TabStripModel*, const TabStripModelChange&,
                              const TabStripSelectionChange& selection) override {
    if (selection.active_tab_changed()) ScheduleRefresh();
  }
  void OnTabStripModelDestroyed(TabStripModel*) override {
    main_tabs_ = nullptr;
    ScheduleRefresh();
  }

  void OnThemeChanged() override {
    views::View::OnThemeChanged();
    if (GetVisible()) ScheduleRefresh();
  }

 private:
  void OpenInCurrentSpace() {
    OpenInMainWindowSoon(browser_, std::nullopt, SpacePick::kCurrent);
  }

  void ScheduleRefresh() {
    // Let native window selection and the main window's Space selection
    // settle before recomputing the destination label.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&QuickWindowBar::Refresh, weak_factory_.GetWeakPtr()));
  }

  void ShowSpaces(const ui::Event& event) {
    if (!GetWidget()) return;
    if (picker_widget_) {
      DismissPicker();
      return;
    }
    // The native bubble can deactivate and finish closing before the same
    // mouse-down reaches its anchor. Treat it as the dismissing click.
    if (event.IsMouseEvent() && !picker_deactivated_.is_null() &&
        event.time_stamp() - picker_deactivated_ < views::GetDoubleClickInterval()) {
      return;
    }
    Profile* profile = browser_->GetProfile();
    auto choices = AllSpaceChoices(profile, MainWindow(profile));
    if (choices.empty()) return;
    const std::string site = SiteOf(ShownPage(browser_));
    std::set<std::string> own_ids;
    for (const SpaceChoice& choice : choices) if (choice.profile == profile->GetPath()) own_ids.insert(choice.id);
    const std::string remembered = RememberedQuickWindowSpace(RememberOn(profile), SiteSpaces(profile),
                                                              site, own_ids);
    picker_delegate_ = std::make_unique<SpacePickerBubble>(group_);
    auto* view = picker_delegate_->SetContentsView(std::make_unique<SpacePicker>(
        profile, std::move(choices), remembered, bar_colors_,
        base::BindRepeating(&QuickWindowBar::ChooseSpace, weak_factory_.GetWeakPtr()),
        base::BindRepeating(&QuickWindowBar::ForgetSpace, weak_factory_.GetWeakPtr(), site),
        base::BindRepeating(&QuickWindowBar::DismissPicker, weak_factory_.GetWeakPtr())));
    picker_delegate_->SetInitiallyFocusedView(view);
    picker_widget_ = views::BubbleDialogDelegate::CreateBubble(
        picker_delegate_.get(), base::BindOnce(&QuickWindowBar::OnPickerClosed, weak_factory_.GetWeakPtr()));
    if (!picker_widget_) {
      picker_delegate_.reset();
      return;
    }
    picker_widget_->SetColorModeOverride(bar_colors_.dark ? ui::ColorProviderKey::ColorMode::kDark
                                                          : ui::ColorProviderKey::ColorMode::kLight);
    spaces_->GetViewAccessibility().SetIsExpanded();
    UpdateChevron();
    picker_widget_->Show();
    view->RequestFocus();
  }

  void ChooseSpace(const std::string& id, const base::FilePath& profile) {
    DismissPicker();
    if (profile == browser_->GetProfile()->GetPath()) {
      OpenInMainWindowSoon(browser_, id, SpacePick::kChosen);
      return;
    }
    // Posted, as a move is: the window closes, and its menu is still on the stack.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&OpenInOtherProfile, browser_->GetWeakPtr(), profile, id));
  }

  void ForgetSpace(const std::string& site) {
    Profile* profile = browser_->GetProfile();
    SetSiteSpaces(profile, ForgetSiteSpace(SiteSpaces(profile), site));
    DismissPicker();
  }

  void DismissPicker() {
    if (picker_widget_ && !picker_widget_->IsClosed())
      picker_widget_->CloseWithReason(views::Widget::ClosedReason::kEscKeyPressed);
  }

  void OnPickerClosed(views::Widget::ClosedReason reason) {
    if (reason == views::Widget::ClosedReason::kLostFocus)
      picker_deactivated_ = base::TimeTicks::Now();
    // Widget close callbacks can run inside a button or key event.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&QuickWindowBar::FinishPicker, weak_factory_.GetWeakPtr(),
                                 reason == views::Widget::ClosedReason::kEscKeyPressed));
  }

  void FinishPicker(bool restore_focus) {
    picker_widget_.reset();
    picker_delegate_.reset();
    spaces_->GetViewAccessibility().SetIsCollapsed();
    UpdateChevron();
    if (restore_focus && spaces_->GetEnabled()) spaces_->RequestFocus();
  }

  void UpdateChevron() {
    spaces_->SetImageModel(views::Button::STATE_NORMAL, ui::ImageModel::FromVectorIcon(
        picker_widget_ ? vector_icons::kKeyboardArrowUpIcon : vector_icons::kKeyboardArrowDownIcon,
        bar_colors_.text, 16));
  }

  const raw_ptr<BrowserWindowInterface> browser_;
  raw_ptr<views::View> group_ = nullptr;
  raw_ptr<views::View> divider_ = nullptr;
  raw_ptr<OpenSpaceButton> open_ = nullptr;
  raw_ptr<views::ImageButton> spaces_ = nullptr;
  raw_ptr<TabStripModel> main_tabs_ = nullptr;
  BarColors bar_colors_;
  std::unique_ptr<SpacePickerBubble> picker_delegate_;
  std::unique_ptr<views::Widget> picker_widget_;
  base::TimeTicks picker_deactivated_;
  PrefChangeRegistrar prefs_;
  base::ScopedObservation<ProfileBrowserCollection, BrowserCollectionObserver> windows_{this};
  base::WeakPtrFactory<QuickWindowBar> weak_factory_{this};
};

BEGIN_METADATA(QuickWindowBar)
END_METADATA

// A Quick Window left alone (not the active window) for as long as Settings says closes, and its page goes to the Archive
// in the main window's current Space, as a record the Archive panel shows and restores (crescent/archive_export.h): the
// page is not lost. A window with nothing to keep (not a web page, no Space to file it under) stays.
class IdleWatch {
 public:
  explicit IdleWatch(BrowserWindowInterface* window) : window_(window->GetWeakPtr()), id_(window->GetSessionID()) {
    timer_.Start(FROM_HERE, kIdleCheck, base::BindRepeating(&IdleWatch::Check, base::Unretained(this)));
  }
  static constexpr base::TimeDelta kIdleCheck = base::Seconds(30);

 private:
  void Check();
  base::WeakPtr<BrowserWindowInterface> window_;
  const SessionID id_;
  base::TimeTicks inactive_since_;
  base::RepeatingTimer timer_;
};

std::map<SessionID, std::unique_ptr<IdleWatch>>& IdleWatches() {
  static base::NoDestructor<std::map<SessionID, std::unique_ptr<IdleWatch>>> watches;
  return *watches;
}

// Files the window's page under the main window's Space; whether it was filed.
bool ArchiveQuickWindowPage(BrowserWindowInterface* quick) {
  Profile* profile = quick->GetProfile();
  BrowserWindowInterface* main = MainWindow(profile);
  TabStripModel* model = quick->GetTabStripModel();
  if (!main || !CanUseSpaces(main) || !model || model->active_index() == TabStripModel::kNoTab) return false;
  content::WebContents* page = model->GetActiveWebContents();
  const GURL url = page ? page->GetLastCommittedURL() : GURL();
  if (!url.is_valid() || (!url.SchemeIsHTTPOrHTTPS() && !url.SchemeIsFile())) return false;
  ArchiveRecord record;
  record.id = base::Uuid::GenerateRandomV4().AsLowercaseString();
  record.url = DisplaySpec(url);
  record.title = base::UTF16ToUTF8(page->GetTitle());
  record.space = ActiveSpace(main);
  record.reason = "auto";
  record.closed_ms = base::Time::Now().InMillisecondsSinceUnixEpoch();
  record.quick_window = true;  // the Archive's filter ("Where was the tab?") tells these pages by it
  base::ListValue list;
  list.Append(ArchiveRecordToDict(record));
  return ImportArchive(profile->GetPrefs(), list) > 0;
}

void IdleWatch::Check() {
  if (!window_ || !IsQuickWindow(window_.get())) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce([](SessionID id) { IdleWatches().erase(id); }, id_));
    return;
  }
  if (window_->GetWindow()->IsActive()) {
    inactive_since_ = base::TimeTicks();
    return;
  }
  const base::TimeTicks now = base::TimeTicks::Now();
  if (inactive_since_.is_null()) inactive_since_ = now;
  PrefService* prefs = window_->GetProfile()->GetPrefs();
  const auto* pref = prefs->FindPreference(kQuickWindowIdlePref);
  const int minutes = pref && pref->GetValue()->is_int() ? pref->GetValue()->GetInt() : 0;
  if (!QuickWindowIdleExpired(minutes, now - inactive_since_)) return;
#if !BUILDFLAG(IS_MAC)
  // The only window on screen, with other Profiles' behind it: closing it would quit the browser, which nobody asked for.
  if (OnlyHiddenWindowsWouldBeLeft(window_.get())) {
    inactive_since_ = now;
    return;
  }
#endif
  if (!ArchiveQuickWindowPage(window_.get())) {
    inactive_since_ = now;  // nothing to keep: stay, and look again a whole interval from now
    return;
  }
  window_->GetWindow()->Close();
}

BrowserWindowInterface* OpenQuickWindow(Profile* profile,
                                        const content::NavigationController::LoadURLParams& load,
                                        bool watch_idle = true) {
  // Nothing opens, and Crescent keeps running, when the Profile no longer allows windows.
  if (!CanOpenWindowFor(profile)) return nullptr;
  display::Screen* screen = display::Screen::Get();
  const gfx::Rect work_area = screen->GetDisplayNearestPoint(screen->GetCursorScreenPoint()).work_area();
  BrowserWindowCreateParams params(BrowserWindowInterface::TYPE_POPUP, *profile, /*from_user_gesture=*/true);
  params.initial_bounds = QuickWindowBounds(work_area, OpenQuickWindows(profile));
  params.omit_from_session_restore = true;
  params.should_trigger_session_restore = false;
  BrowserWindowInterface* window = CreateBrowserWindow(std::move(params));
  if (!window) return nullptr;
  QuickWindowIds().insert(window->GetSessionID());
#if BUILDFLAG(IS_MAC)
  ResumeLibraryMoves(profile);  // this may be the only window of a start
#endif
  if (auto* view = BrowserView::GetBrowserViewForBrowser(window)) {
    if (auto* location = view->GetLocationBarView()) {
      // Chromium's ordinary popup fields are read-only. Little Crescent
      // exposes the full native editor and its standard keyboard handling.
      location->omnibox_view()->SetReadOnly(false);
      location->omnibox_view()->GetViewAccessibility().SetIsEditable(true);
    }
  }
#if BUILDFLAG(IS_MAC)
  UseUnifiedQuickWindowTitlebar(window->GetWindow()->GetNativeWindow());
#endif
  if (watch_idle)
    IdleWatches()[window->GetSessionID()] = std::make_unique<IdleWatch>(window);
  auto contents = content::WebContents::Create(content::WebContents::CreateParams(profile));
  content::WebContents* page = contents.get();
  AttachBoosts(page);  // a Quick Window's page gets its site's Boosts like a tab's (crescent/boost_engine.h)
  window->GetTabStripModel()->AppendWebContents(std::move(contents), /*foreground=*/true);
  page->GetController().LoadURLWithParams(load);
  // Show alone can leave it behind the main window when the other app's hand-
  // off activates Crescent and raises its key window.
  window->GetWindow()->Show();
  window->GetWindow()->Activate();
  return window;
}

BrowserWindowInterface* OpenQuickWindow(Profile* profile, const GURL& url,
                                        bool watch_idle = true) {
  content::NavigationController::LoadURLParams load(url);
  load.transition_type = ui::PAGE_TRANSITION_AUTO_TOPLEVEL;
  return OpenQuickWindow(profile, load, watch_idle);
}

// A queued link once no session restores, decided again then (the rules or
// the setting may have changed): a routed link opens as a tab in its Space,
// another in a Quick Window. With no window of its Profile open, it opens as
// a tab the way it did before Quick Windows: the new window restores the
// session when the startup settings say so.
BrowserWindowInterface* OpenLink(Profile* profile, const GURL& url) {
  if (MainWindow(profile)) {
    if (const auto space = RoutedSpace(profile, url)) {
      if (BrowserWindowInterface* main = RevealMainWindow(profile)) {
        OpenTabInSpace(main, url, *space);
        return nullptr;
      }
    }
    if (profile->GetPrefs()->GetBoolean(kQuickWindowPref)) return OpenQuickWindow(profile, url);
  }
  NavigateParams params(profile, url, ui::PAGE_TRANSITION_AUTO_TOPLEVEL);
  params.disposition = WindowOpenDisposition::kNewForegroundTab;
  params.window_action = NavigateParams::WindowAction::kShowWindow;
  Navigate(&params);
  return nullptr;
}

// At launch, a link from another app can arrive while the session is still
// being restored, and the restored windows would then open over the Quick
// Window. Such links wait until no session is restoring. After kRestoreWait
// they open anyway, and are brought forward again when the restore ends.
constexpr base::TimeDelta kRestoreWait = base::Seconds(10);
struct PendingLinks {
  std::vector<std::pair<base::WeakPtr<Profile>, GURL>> links;
  // Quick Windows opened at the deadline, with their links.
  std::vector<std::pair<base::WeakPtr<BrowserWindowInterface>, GURL>> opened_early;
  base::CallbackListSubscription restored;
  base::OneShotTimer deadline;
};
PendingLinks& Pending() {
  static base::NoDestructor<PendingLinks> pending;
  return *pending;
}
void OpenPendingLinks(bool deadline) {
  PendingLinks& pending = Pending();
  const bool restoring = SessionRestore::IsAnySessionCurrentlyRestoring();
  if (restoring && !deadline) return;  // The next restore finishing retries.
  auto links = std::move(pending.links);
  pending.links.clear();
  for (const auto& [profile, url] : links) {
    if (!profile) continue;
    if (!restoring) {
      OpenLink(profile.get(), url);
      continue;
    }
    // Past the deadline with the restore still running: a new tab window
    // now would not get the session (one is being restored), so the link
    // opens in a Quick Window even before the restored windows exist.
    if (BrowserWindowInterface* window = OpenQuickWindow(profile.get(), url))
      pending.opened_early.emplace_back(window->GetWeakPtr(), url);
  }
  if (restoring) return;  // Past the deadline: keep listening for the end.
  // Now that the session is here, finish what the deadline couldn't: a
  // routed link moves into its Space, and with Quick Windows off the page
  // becomes a tab as before. Others are brought forward again.
  for (const auto& [window, url] : pending.opened_early) {
    if (!window || !IsQuickWindow(window.get())) continue;
    Profile* profile = window->GetProfile();
    if (MainWindow(profile)) {
      if (const auto space = RoutedSpace(profile, url)) {
        OpenInMainWindow(window, *space, SpacePick::kRouted);
        continue;
      }
      if (!profile->GetPrefs()->GetBoolean(kQuickWindowPref)) {
        OpenInMainWindow(window, std::nullopt, SpacePick::kCurrent);
        continue;
      }
    }
    window->GetWindow()->Activate();
  }
  pending.opened_early.clear();
  pending.restored = {};
  pending.deadline.Stop();
}
void OpenAfterRestore(Profile* profile, const GURL& url) {
  PendingLinks& pending = Pending();
  pending.links.emplace_back(profile->GetWeakPtr(), url);
  if (!pending.restored) {
    // Posted: the restore is still marked as running while it notifies.
    pending.restored = SessionRestore::RegisterOnSessionRestoredCallback(base::BindRepeating([](Profile*, int) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE,
                                                                  base::BindOnce(&OpenPendingLinks, false));
    }));
  }
  if (!pending.deadline.IsRunning())
    pending.deadline.Start(FROM_HERE, kRestoreWait, base::BindOnce(&OpenPendingLinks, true));
}

// The Space a rule of rules.toml sends a link to, if one does.
std::optional<std::string> SpaceByRule(Profile* profile, const GURL& url) {
  return RuleSpaceForLink(LinkRouteProfileName(profile), profile->GetPrefs()->GetDict(kWorkspaceRegistryPref), url);
}

// No window of the Profile is open and a rule names a Space: the window is made here and the link goes into it. Making it may start a session restore (the startup
// settings), which the link then waits for. False when no rule names a Space or no window can be made.
bool OpenByRuleInNewWindow(Profile* profile, const GURL& url) {
  const std::optional<std::string> space = SpaceByRule(profile, url);
  if (!space) return false;
  BrowserWindowInterface* main = RevealMainWindow(profile);
  if (!main) return false;
  if (SessionRestore::IsAnySessionCurrentlyRestoring()) {
    OpenAfterRestore(profile, url);
  } else {
    OpenTabInSpace(main, url, *space);
  }
  return true;
}

// rules.toml is read off the UI thread, so a link from another app that arrives before the config service's first load waits for it, at most this long; after that
// it opens as it would with no rule.
constexpr base::TimeDelta kRulesWait = base::Milliseconds(1500);
struct LinksAwaitingRules {
  std::vector<std::pair<base::WeakPtr<Profile>, GURL>> links;
  base::CallbackListSubscription loaded;
  base::OneShotTimer deadline;
};
LinksAwaitingRules& AwaitingRules() {
  static base::NoDestructor<LinksAwaitingRules> waiting;
  return *waiting;
}
void OpenLinksAwaitingRules(bool deadline) {
  LinksAwaitingRules& waiting = AwaitingRules();
  const ConfigService* service = ConfigService::Get();
  if (!deadline && service && !service->loaded()) return;
  auto links = std::move(waiting.links);
  waiting.links.clear();
  waiting.loaded = {};
  waiting.deadline.Stop();
  for (const auto& [profile, url] : links) {
    if (!profile) continue;
    if (SessionRestore::IsAnySessionCurrentlyRestoring()) {
      OpenAfterRestore(profile.get(), url);
    } else if (MainWindow(profile.get()) || !OpenByRuleInNewWindow(profile.get(), url)) {
      OpenLink(profile.get(), url);
    }
  }
}
void OpenAfterRulesRead(ConfigService* service, Profile* profile, const GURL& url) {
  LinksAwaitingRules& waiting = AwaitingRules();
  waiting.links.emplace_back(profile->GetWeakPtr(), url);
  if (waiting.deadline.IsRunning()) return;
  // Posted: windows are not opened from inside the service's own notice.
  waiting.loaded = service->Subscribe(base::BindRepeating([] {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&OpenLinksAwaitingRules, false));
  }));
  waiting.deadline.Start(FROM_HERE, kRulesWait, base::BindOnce(&OpenLinksAwaitingRules, true));
}

}  // namespace

#if BUILDFLAG(IS_MAC)
BrowserWindowInterface* OpenQuickWindowForSignIn(Profile* profile, const GURL& url) {
  if (!profile || !profile->IsRegularProfile() || !url.SchemeIsHTTPOrHTTPS()) return nullptr;
  return OpenQuickWindow(profile, url, /*watch_idle=*/false);
}
#endif

bool CanOpenLinkInLittleCrescent(const GURL& link, const url::Origin& source) {
  return LinkOpensInLittleCrescent(link.is_valid(), link.scheme(), source.scheme());
}

bool CanOpenQuickWindow(Profile* profile) {
  return CanOpenWindowFor(profile);
}

void OpenLinkInLittleCrescent(Profile* profile, const content::OpenURLParams& params) {
  if (!CanOpenWindowFor(profile)) return;
  if (!params.initiator_origin || !CanOpenLinkInLittleCrescent(params.url, *params.initiator_origin)) return;
  OpenQuickWindow(profile, content::NavigationController::LoadURLParams(params));
}

void OpenQuickWindowFromHotkey(Profile* profile) {
  if (!profile || profile->IsOffTheRecord() || !MainWindow(profile)) return;
  // The Start Page: typing on it opens the command bar for this window.
  OpenQuickWindow(profile, GURL("chrome://newtab/"));
}

#if !BUILDFLAG(IS_MAC) && !BUILDFLAG(IS_WIN)
void SyncQuickWindowHotkey(Profile*) {}
bool QuickWindowHotkeyRegistered() { return false; }
#endif

void PublishProfileNamesForLinkRoutes() {
  auto* manager = g_browser_process->profile_manager();
  if (!manager) return;
  std::vector<std::string> names;
  for (auto* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributesSortedForDisplay()) {
    if (entry->IsOmitted()) continue;
    const std::string name = LinkRouteProfileName(entry->GetLocalProfileName());
    if (!name.empty()) names.push_back(name);
  }
  LinkFileRoutes::Get().SetProfileNames(std::move(names));
}

#if BUILDFLAG(IS_WIN)
bool TakesCommandLineLink(Profile* profile, const GURL& url, bool untrusted_launch) {
  if (!profile || !CanOpenWindowFor(profile)) return false;
  const ExternalLinkFacts link{.setting_on = profile->GetPrefs()->GetBoolean(kQuickWindowPref),
                               .off_the_record = profile->IsOffTheRecord(),
                               .untrusted_launch = untrusted_launch,
                               .web = url.SchemeIsHTTPOrHTTPS(),
                               .window_open = true};  // the start ends with one
  const bool routed = !link.off_the_record && RoutedSpace(profile, url).has_value();
  return ExternalLinkDestinationFor(link, routed) != ExternalLinkDestination::kAsBefore;
}

void OpenCommandLineLink(Profile* profile, const GURL& url) {
  OpenAfterRestore(profile, url);
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&OpenPendingLinks, false));
}

bool HasMainWindow(Profile* profile) {
  return profile && MainWindow(profile);
}
#endif

bool MaybeOpenExternalLink(Profile* profile, const GURL& url, bool untrusted_launch) {
  if (!profile) return false;
#if BUILDFLAG(IS_MAC)
  // While a plan that ended covers the browser, a link from another app waits behind the panel as a tab, not in a window of its own over it.
  if (plan_end::Blocked()) return false;
#endif
  if (ConfigService* service = ConfigService::Get();
      service && !service->loaded() && !profile->IsOffTheRecord() && !untrusted_launch && url.SchemeIsHTTPOrHTTPS()) {
    OpenAfterRulesRead(service, profile, url);
    return true;
  }
  const bool restoring = SessionRestore::IsAnySessionCurrentlyRestoring();
  const ExternalLinkFacts link{.setting_on = profile->GetPrefs()->GetBoolean(kQuickWindowPref),
                               .off_the_record = profile->IsOffTheRecord(),
                               .untrusted_launch = untrusted_launch,
                               .web = url.SchemeIsHTTPOrHTTPS(),
                               .window_open = restoring || MainWindow(profile) != nullptr};
  const std::optional<std::string> space =
      link.off_the_record ? std::nullopt : RoutedSpace(profile, url);
  // With no window open only a rule of rules.toml takes a link to its Space; a route of links.toml leaves it as before.
  const bool by_rule = space && SpaceByRule(profile, url).has_value();
  const ExternalLinkDestination destination = ExternalLinkDestinationFor(link, space.has_value(), by_rule);
  if (destination == ExternalLinkDestination::kAsBefore) return false;
  if (restoring) {
    OpenAfterRestore(profile, url);
  } else if (!link.window_open) {
    return OpenByRuleInNewWindow(profile, url);
  } else if (destination == ExternalLinkDestination::kRoutedSpace) {
    BrowserWindowInterface* main = RevealMainWindow(profile);
    if (!main) return false;
    OpenTabInSpace(main, url, *space);
  } else {
    OpenQuickWindow(profile, url);
  }
  return true;
}

bool IsQuickWindow(BrowserWindowInterface* browser) {
  return browser && browser->GetType() == BrowserWindowInterface::TYPE_POPUP &&
         QuickWindowIds().contains(browser->GetSessionID());
}

std::unique_ptr<views::View> CreateQuickWindowBar(BrowserWindowInterface* browser) {
  return std::make_unique<QuickWindowBar>(browser);
}

void UpdateQuickWindowBar(views::View* bar) {
  if (auto* quick = views::AsViewClass<QuickWindowBar>(bar)) quick->Refresh();
}

std::unique_ptr<views::View> CreateQuickWindowProfileBadge(BrowserWindowInterface* browser) {
  return std::make_unique<QuickWindowProfileBadge>(browser);
}

void UpdateQuickWindowProfileBadge(views::View* badge) {
  if (auto* profile = views::AsViewClass<QuickWindowProfileBadge>(badge)) profile->Refresh();
}

std::unique_ptr<views::View> CreateQuickWindowNavigation(BrowserWindowInterface* browser) {
  return std::make_unique<QuickWindowNavigation>(browser);
}

void UpdateQuickWindowNavigation(views::View* navigation) {
  if (auto* controls = views::AsViewClass<QuickWindowNavigation>(navigation)) controls->Refresh();
}

void PaintQuickWindowAddress(gfx::Canvas* canvas, OmniboxViewViews* field, const LocationBarModel& model) {
  const GURL url = model.ShouldDisplayURL() ? WithoutUserInfo(model.GetURL()) : GURL();
  std::u16string text;
  if (!url.is_valid() || url.SchemeIs("about") || url == GURL("chrome://newtab/")) {
    text = u"Search or enter URL";
  } else if (url.SchemeIsHTTPOrHTTPS()) {
    text = url_formatter::FormatOriginForSecurityDisplayOmitTrivialSubdomains(
        url::Origin::Create(url), url_formatter::SchemeDisplay::OMIT_HTTP_AND_HTTPS);
  } else if (url.SchemeIsFile()) {
    text = u"Local file";
  } else if (url.SchemeIs("view-source")) {
    text = u"Page source";
  } else if (url.has_host()) {
    text = url_formatter::FormatUrlForSecurityDisplay(url);
  } else {
    // Opaque addresses can contain arbitrary document data.
    text = base::StrCat({base::UTF8ToUTF16(url.scheme()), u":"});
  }
  const auto& font = field->GetFontList();
  const int center_x = field->GetWidget()->GetWindowBoundsInScreen().CenterPoint().x() -
                       field->GetBoundsInScreen().x();
  const gfx::Rect bounds = QuickWindowAddressPreviewBounds(field->GetContentsBounds(), center_x,
                                                          gfx::Canvas::GetStringWidth(text, font));
  text = gfx::ElideText(text, font, bounds.width(), gfx::ELIDE_HEAD);
  canvas->DrawStringRectWithFlags(text, font, field->GetTextColor(), bounds,
                                  gfx::Canvas::TEXT_ALIGN_CENTER | gfx::Canvas::NO_ELLIPSIS);
}

namespace {
// The one press held for Little Crescent's address (there is one mouse).
struct HeldAddressPress {
  raw_ptr<views::View> field = nullptr;
  std::optional<ui::MouseEvent> press;
  bool replaying = false;  // the press TakeQuickWindowAddressPress gave back is being handled: not held again
};
HeldAddressPress& HeldPress() {
  static base::NoDestructor<HeldAddressPress> held;
  return *held;
}
}  // namespace

bool HoldQuickWindowAddressPress(views::View* field, BrowserWindowInterface* browser, const ui::MouseEvent& event) {
  HeldAddressPress& held = HeldPress();
  if (held.replaying) {
    held.replaying = false;
    return false;
  }
#if BUILDFLAG(IS_MAC)
  if (!field || field->HasFocus() || !field->GetWidget() || !IsQuickWindow(browser) || !event.IsOnlyLeftMouseButton() ||
      event.GetClickCount() != 1) {
    return false;
  }
  held.field = field;
  held.press.emplace(event);
  return true;
#else
  return false;
#endif
}

bool QuickWindowAddressDragged(views::View* field, const ui::MouseEvent& event) {
  HeldAddressPress& held = HeldPress();
  if (held.field != field || !held.press) return false;
#if BUILDFLAG(IS_MAC)
  const gfx::Vector2d moved = event.root_location() - held.press->root_location();
  if (views::View::ExceededDragThreshold(moved)) {
    held = HeldAddressPress();
    // Runs until the button is let go; the release is the window's, so the address is not edited.
    if (views::Widget* widget = field->GetWidget()) DragWindowWithCurrentEvent(widget->GetNativeWindow(), moved);
  }
#endif
  return true;
}

std::optional<ui::MouseEvent> TakeQuickWindowAddressPress(views::View* field) {
  HeldAddressPress& held = HeldPress();
  if (held.field != field || !held.press) return std::nullopt;
  std::optional<ui::MouseEvent> press = std::move(held.press);
  held = HeldAddressPress();
  held.replaying = true;
  return press;
}

void DropQuickWindowAddressPress(views::View* field) {
  if (HeldPress().field == field) HeldPress() = HeldAddressPress();
}

bool QuickWindowReservesCommand(BrowserWindowInterface* browser, int command_id) {
  return command_id == IDC_OPEN_FILE && IsQuickWindow(browser);
}

bool QuickWindowHandlesCommand(BrowserWindowInterface* browser, int command_id) {
  if (!QuickWindowReservesCommand(browser, command_id)) return false;
  OpenInMainWindowSoon(browser, std::nullopt, SpacePick::kCurrent);
  return true;
}

}  // namespace crescent
