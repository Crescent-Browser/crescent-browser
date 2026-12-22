// Copyright 2026 Crescent Authors. MIT License.
// Applies a Profile's Crescent theme to Chromium: light/dark scheme and the
// seed colour that identifies the theme to AddCrescentColorMixer.
#include "crescent/hooks_browser.h"
#include "base/trace_event/trace_event.h"
#include "crescent/page_bar.h"
#include "crescent/page_frame.h"
#include "crescent/preview_look_policy.h"
#include "crescent/prism_views.h"
#include "crescent/space_menu.h"
#include "crescent/sidebar_commands.h"
#include <optional>
#include "crescent/space_operations.h"
#include "crescent/workspace_prefs.h"
#include "crescent/workspace_commands.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/strings/utf_string_conversions.h"
#include "base/functional/bind.h"
#include "base/no_destructor.h"
#include "base/scoped_observation.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/ui/browser_window/public/browser_collection_observer.h"

#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/themes/theme_service.h"
#include "chrome/browser/themes/theme_service_factory.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "crescent/theme_mixer.h"
#include "crescent/themed_engine.h"
#include "crescent/theme_vars_policy.h"
#include "crescent/themes.h"
#include "ui/color/color_provider_manager.h"
#include "ui/native_theme/native_theme.h"
#include "ui/native_theme/os_settings_provider.h"
#include "ui/views/view_utils.h"
#include "ui/views/widget/widget.h"

namespace crescent {
namespace {

ThemeService::BrowserColorScheme SchemeFor(const ThemeSettings& settings) {
  switch (settings.theme.rules) {
    case Theme::kPrism:
    case Theme::kEclipse:
      return ThemeService::BrowserColorScheme::kDark;
    case Theme::kLumen:
      return ThemeService::BrowserColorScheme::kLight;
    case Theme::kPalette:
      // A palette has one mode of its own, which "auto" means: never the computer's.
      return ThemeIsDark(settings, false) ? ThemeService::BrowserColorScheme::kDark : ThemeService::BrowserColorScheme::kLight;
    case Theme::kAfterglow:
    case Theme::kMeridian:
      break;
  }
  switch (settings.scheme()) {
    case ThemeScheme::kLight: return ThemeService::BrowserColorScheme::kLight;
    case ThemeScheme::kDark: return ThemeService::BrowserColorScheme::kDark;
    case ThemeScheme::kAuto: break;
  }
  return ThemeService::BrowserColorScheme::kSystem;
}

// Whether the computer is set to dark: what an Auto look follows. Not ThemeService's BrowserUsesDarkColors(), which says what the Profile's windows were last told
// to show: the front window's Lumen (light always) or Prism (dark always) sets that, and a Space of the same Profile that follows the computer would be painted
// by it, and would miss the computer's own change.
bool SystemUsesDarkColors() {
  return ui::OsSettingsProvider::Get().PreferredColorScheme() == ui::NativeTheme::PreferredColorScheme::kDark;
}

void RefreshProfileWindows(Profile* profile) {
  ui::ColorProviderManager::Get().ResetColorProviderCache();
  GlobalBrowserCollection::GetInstance()->ForEach([profile](BrowserWindowInterface* browser) {
    if (browser->GetProfile()->GetOriginalProfile() != profile) return true;
    if (auto* view = BrowserView::GetBrowserViewForBrowser(browser); view && view->GetWidget()) {
      view->GetWidget()->ThemeChanged();
      view->InvalidateLayout();
      view->SchedulePaint();
    }
    return true;
  });
}

}  // namespace

namespace {
// The Space whose colours Afterglow shows, per Profile. ThemeService (and so
// the colour pipeline) is per Profile, so the Space of the window the user
// last activated or switched sets them; it is recorded when that happens
// rather than looked up on every paint.
std::map<base::FilePath, std::string>& ShownSpaces() {
  static base::NoDestructor<std::map<base::FilePath, std::string>> spaces;
  return *spaces;
}

void RecordShownSpace(Profile* profile, BrowserWindowInterface* shown) {
  if (shown && shown->GetProfile()->GetOriginalProfile() == profile &&
      shown->GetType() == BrowserWindowInterface::TYPE_NORMAL) {
    ShownSpaces()[profile->GetPath()] = ActiveSpace(shown);
    return;
  }
  if (ShownSpaces().contains(profile->GetPath())) return;
  // First apply without a window (for example a pref change at startup):
  // take the most recently used window once.
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* candidate) {
    if (candidate->GetProfile() != profile ||
        candidate->GetType() != BrowserWindowInterface::TYPE_NORMAL) {
      return true;
    }
    ShownSpaces()[profile->GetPath()] = ActiveSpace(candidate);
    return false;
  });
}

// Unsaved looks shown while the theme editor is open (Profile, Space), each held for the editor that previewed it.
PreviewHolds<base::FilePath, ThemeSettings>& PreviewLooks() {
  static base::NoDestructor<PreviewHolds<base::FilePath, ThemeSettings>> looks;
  return *looks;
}

// Whether a look is being previewed in one of the Profile's windows.
bool Previewing(Profile* profile) { return PreviewLooks().HeldIn(profile->GetPath()); }

// The tokens each Profile's windows were last laid out and painted with.
std::map<base::FilePath, ThemeTokens>& ShownTokens() {
  static base::NoDestructor<std::map<base::FilePath, ThemeTokens>> tokens;
  return *tokens;
}

// Told whenever a look a Profile can show may have changed: a Space's look previewed, saved or put back, a theme chosen or edited, a Space shown (and the
// tokens the windows paint with changing, RefreshIfTokensChanged below). It says which Profile and which Space (empty: any Space of the Profile). It is not
// the same as the windows' tokens changing: a Space that is not in front changes without them (the Spaces page edits the Space of another window). The pages
// of Crescent's own that draw with the theme variables (crescent/theme_vars_handler.h) send their page the new ones when it is their Space.
base::RepeatingCallbackList<void(const base::FilePath&, const std::string&)>& ShownLookCallbacks() {
  static base::NoDestructor<base::RepeatingCallbackList<void(const base::FilePath&, const std::string&)>> callbacks;
  return *callbacks;
}

// A Space's look can change what ThemeService never sees (grain, glow,
// texture, toolbar style, content framing): repaint and relayout the
// Profile's windows whenever the effective tokens change.
void RefreshIfTokensChanged(Profile* profile, const ThemeTokens& tokens) {
  // Said first and whether or not these windows' tokens changed: a Space that is not shown has its own.
  ShownLookCallbacks().Notify(profile->GetPath(), std::string());
  auto& shown = ShownTokens()[profile->GetPath()];
  if (shown == tokens) return;
  shown = tokens;
  GlobalBrowserCollection::GetInstance()->ForEach([profile](BrowserWindowInterface* browser) {
    if (browser->GetProfile()->GetOriginalProfile() != profile) return true;
    RepaintSidebarBackdrop(browser);
    // The Space title's colours come from the tokens, not the colour provider: shown with the backdrop, not after the
    // folders are rebuilt (a pause after the last edit).
    RefreshSpaceTitle(browser);
    RefreshPageBars(browser);
    if (auto* view = BrowserView::GetBrowserViewForBrowser(browser)) {
      view->InvalidateLayout();
      view->SchedulePaint();
    }
    return true;
  });
  // The Spaces page paints every Space's card with its own look, in any window.
  RefreshAllLibrarySpaces();
}

// The Profile's theme as `space_id` shows it: an unsaved preview, else what is
// stored for it (SavedSpaceThemeSettings). A registry lookup only.
ThemeSettings SpaceThemeSettings(Profile* profile, const std::string& space_id) {
  const ThemeSettings* preview = PreviewLooks().Find(profile->GetPath(), space_id);
  if (LookInEffect(preview != nullptr,
                   FindSpaceRecord(profile->GetPrefs()->GetDict(kWorkspaceRegistryPref), space_id) != nullptr) ==
      ShownLookSource::kPreview) {
    ThemeSettings look = *preview;
    look.prism_mode = ReadAppearanceMode(profile->GetPrefs());
    look.space_look = true;
    return look;
  }
  return SavedSpaceThemeSettings(profile->GetPrefs(), space_id);
}

// The theme of the Space the Profile shows now.
ThemeSettings EffectiveThemeSettings(Profile* profile) {
  const auto shown = ShownSpaces().find(profile->GetPath());
  return SpaceThemeSettings(profile, shown == ShownSpaces().end() ? std::string() : shown->second);
}
// A theme of the person's own (or Follow Omarchy) was edited, added or removed: the Profiles that use one of those, as their theme, as a Space's look or as a
// look being previewed, are painted again. The others are left alone. What the theme is chosen as does not change, so no hook runs.
void RepaintChangedThemes() {
  const base::span<const std::string> ids = ChangedUserThemes();
  const std::vector<std::string> changed(ids.begin(), ids.end());
  std::set<base::FilePath> previewing;
  for (auto& [key, hold] : PreviewLooks().holds()) {
    if (std::ranges::find(changed, hold.look.theme.id) != changed.end()) previewing.insert(key.first);
    hold.look.theme = ThemeRefNow(hold.look);
  }
  std::set<Profile*> profiles;
  GlobalBrowserCollection::GetInstance()->ForEach([&](BrowserWindowInterface* browser) {
    Profile* profile = browser->GetProfile()->GetOriginalProfile();
    auto* prefs = profile->GetPrefs();
    if (!ThemePrefsRegistered(prefs)) return true;
    if (std::ranges::find(changed, ReadTheme(prefs).id) != changed.end() || previewing.contains(profile->GetPath()) ||
        SpaceLooksUse(prefs->GetDict(kWorkspaceRegistryPref), changed)) {
      profiles.insert(profile);
    }
    return true;
  });
  for (Profile* profile : profiles) {
    // Painted afresh: the same choice now says something else, which neither ThemeService nor the colour cache would notice.
    ShownTokens().erase(profile->GetPath());
    RefreshProfileWindows(profile);
    ApplyCrescentTheme(profile);
  }
}
}  // namespace

namespace {
// Puts the look the Profile's windows show now (a previewed one while the theme editor holds an unsaved look, else the
// saved one) into everything that paints it: the backdrop tokens, the mixer's seed (Chromium's own surfaces and text)
// and ThemeService's light/dark choice, in this one step, so no window shows a backdrop of one look and text of another.
// A save, a cancel, a window coming to the front and every step of a preview all end here. Persisting a look to its
// Space waits for Save; a look left applied by a crash is replaced by the saved one at the next start (startup applies
// through here too).
void ApplyShownLook(Profile* profile) {
  auto* prefs = profile->GetPrefs();
  if (!ThemePrefsRegistered(prefs)) return;
  auto* themes = ThemeServiceFactory::GetForProfile(profile);
  // An installed extension theme or an enterprise colour policy wins.
  if (!themes || themes->UsingExtensionTheme() || themes->UsingPolicyTheme()) return;
  const ThemeSettings settings = EffectiveThemeSettings(profile);
  const uint32_t seed = RegisterThemeSeed(settings);
  const auto variant = ResolveTheme(settings, false).seed_variant == SeedVariant::kNeutral
                           ? ui::mojom::BrowserColorVariant::kNeutral
                           : ui::mojom::BrowserColorVariant::kTonalSpot;
  const auto scheme = SchemeFor(settings);
  bool changed = false;
  if (themes->GetBrowserColorScheme() != scheme) {
    themes->SetBrowserColorScheme(scheme);
    changed = true;
  }
  if (themes->GetIsGrayscale()) {
    themes->SetIsGrayscale(false);
    changed = true;
  }
  if (themes->GetUserColor() != SkColor(seed) || themes->GetBrowserColorVariant() != variant) {
    themes->SetUserColorAndBrowserColorVariant(SkColor(seed), variant);
    changed = true;
  }
  // ThemeService notifies windows when a value changes. When nothing changed
  // (for example the seed persisted from the last run but this process had not
  // registered it yet), colour providers cached before registration still lack
  // Crescent's mixer, so rebuild them once.
  static base::NoDestructor<std::vector<uint32_t>> refreshed;
  const bool seen = std::find(refreshed->begin(), refreshed->end(), seed) != refreshed->end();
  if (!changed && !seen) RefreshProfileWindows(profile);
  if (!seen) refreshed->push_back(seed);
  RefreshIfTokensChanged(profile, ResolveThemeForDisplay(settings, SystemUsesDarkColors()));
}
}  // namespace

void ApplyCrescentTheme(Profile* profile, BrowserWindowInterface* shown) {
  TRACE_EVENT0("views", "Crescent.ApplyCrescentTheme");
  if (!profile) return;
  // From the first window on, edited themes repaint what uses them.
  static base::NoDestructor<base::CallbackListSubscription> themes_changed(SubscribeUserThemes(base::BindRepeating(&RepaintChangedThemes)));
  // Hooks (crescent/hooks_browser.h): every change of a window's Space or theme comes through here.
  NoteFrontChangedForHooks();
  profile = profile->GetOriginalProfile();
  if (!ThemePrefsRegistered(profile->GetPrefs())) return;
  // While a look is previewed it stays the Profile's shown look: another window coming to the front does not swap in
  // its Space's saved look under the unsaved one (crescent/preview_look_policy.h).
  RecordShownSpace(profile, ActivationRecordsShownSpace(Previewing(profile)) ? shown : nullptr);
  ApplyShownLook(profile);
  // Every Space's page, whatever ApplyShownLook did (it leaves early under an extension or policy theme): a save, a choice of theme and a Space shown end here.
  ShownLookCallbacks().Notify(profile->GetPath(), std::string());
}

bool ThemeShownForHooks(Profile* profile, const std::string& space_id, std::string* theme, std::string* colour_mode) {
  if (!profile) return false;
  profile = profile->GetOriginalProfile();
  if (!ThemePrefsRegistered(profile->GetPrefs())) return false;
  auto* themes = ThemeServiceFactory::GetForProfile(profile);
  if (!themes || themes->UsingExtensionTheme() || themes->UsingPolicyTheme()) return false;
  ChosenThemeForHooks(profile->GetPrefs(), space_id, theme, colour_mode);
  return true;
}

bool SavedLookForThemes(Profile* profile, const std::string& space_id, ThemedLook* look) {
  if (!profile || !look) return false;
  profile = profile->GetOriginalProfile();
  if (!ThemePrefsRegistered(profile->GetPrefs())) return false;
  auto* themes = ThemeServiceFactory::GetForProfile(profile);
  if (!themes || themes->UsingExtensionTheme() || themes->UsingPolicyTheme()) return false;
  // What is stored, never a preview: a template follows what the person saved.
  const ThemeSettings settings = SavedSpaceThemeSettings(profile->GetPrefs(), space_id);
  const ThemeTokens tokens = ResolveThemeForDisplay(settings, SystemUsesDarkColors());
  ThemedLook result;
  result.look = ThemeCssLookFor(tokens).look;
  result.look.name = base::UTF16ToUTF8(ThemeName(settings.theme));
  result.palette = ThemeData(settings.theme).palette;
  *look = std::move(result);
  return true;
}

namespace {
// A Profile's previews end with its last window: whatever closed the window, none outlives it (an editor closing later
// finds nothing of its own to end). The saved look is put back for the Profile.
class PreviewWatch : public BrowserCollectionObserver {
 public:
  static void Start() {
    static base::NoDestructor<PreviewWatch> watch;
    (void)watch;
  }
  // BrowserCollectionObserver:
  void OnBrowserClosed(BrowserWindowInterface* closed) override {
    Profile* profile = closed->GetProfile()->GetOriginalProfile();
    bool other_window = false;
    GlobalBrowserCollection::GetInstance()->ForEach([&](BrowserWindowInterface* browser) {
      if (browser != closed && browser->GetProfile()->GetOriginalProfile() == profile) other_window = true;
      return !other_window;
    });
    if (other_window || !PreviewLooks().DropProfile(profile->GetPath())) return;
    if (ThemePrefsRegistered(profile->GetPrefs())) ApplyShownLook(profile);
  }

 private:
  friend class base::NoDestructor<PreviewWatch>;
  PreviewWatch() { browsers_.Observe(GlobalBrowserCollection::GetInstance()); }
  base::ScopedObservation<GlobalBrowserCollection, BrowserCollectionObserver> browsers_{this};
};
}  // namespace

PreviewOwner NewPreviewOwner() {
  static PreviewOwner last = kAnyPreviewOwner;
  return ++last;
}

void PreviewSpaceLook(BrowserWindowInterface* window, const std::string& space_id, const ThemeSettings& look, PreviewOwner owner) {
  if (!window) return;
  Profile* profile = window->GetProfile()->GetOriginalProfile();
  PreviewWatch::Start();
  PreviewLooks().Begin(profile->GetPath(), space_id, owner, look);
  // The Space's card on the Spaces page shows the preview, whether or not a window shows that Space; so does a page of that Space in a window that is not in front.
  RefreshAllLibrarySpaces();
  ShownLookCallbacks().Notify(profile->GetPath(), space_id);
  if (!ThemePrefsRegistered(profile->GetPrefs())) return;
  // The window being edited shows this Space. The previewed look goes through the same function a save uses, at once, so
  // every window of the Profile changes backdrop and text together.
  RecordShownSpace(profile, window);
  ApplyShownLook(profile);
  // With an extension or policy theme nothing but the tokens follows.
  RefreshIfTokensChanged(profile, ResolveThemeForDisplay(EffectiveThemeSettings(profile), SystemUsesDarkColors()));
}

void EndSpaceLookPreview(const base::FilePath& profile_path, const std::string& space_id, PreviewOwner owner, bool apply) {
  // Only the editor that holds the preview ends it: an older one closing after a newer one previewed changes nothing.
  if (!PreviewLooks().End(profile_path, space_id, owner)) return;
  RefreshAllLibrarySpaces();
  ShownLookCallbacks().Notify(profile_path, space_id);
  if (!apply) return;
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  Profile* profile = manager ? manager->GetProfileByPath(profile_path) : nullptr;  // None once the Profile is gone.
  if (!profile) return;
  profile = profile->GetOriginalProfile();
  if (!ThemePrefsRegistered(profile->GetPrefs())) return;
  ApplyShownLook(profile);
  RefreshIfTokensChanged(profile, ResolveThemeForDisplay(EffectiveThemeSettings(profile), SystemUsesDarkColors()));
}

// The theme as painted: adjusted for the Mac's Reduce Transparency and
// Increase Contrast settings.
ThemeTokens ResolveThemeForDisplay(const ThemeSettings& settings, bool system_dark) {
  const auto* native = ui::NativeTheme::GetInstanceForNativeUi();
  return AdjustThemeForAccessibility(
      ResolveTheme(settings, system_dark), ui::OsSettingsProvider::Get().PrefersReducedTransparency(),
      native && native->preferred_contrast() == ui::NativeTheme::PreferredContrast::kMore);
}

ThemeTokens SpaceThemeTokens(Profile* profile, const std::string& space_id) {
  if (!profile) return ResolveThemeForDisplay(ThemeSettings(), true);
  profile = profile->GetOriginalProfile();
  return ResolveThemeForDisplay(SpaceThemeSettings(profile, space_id), SystemUsesDarkColors());
}

ThemeTokens CurrentThemeTokens(Profile* profile) {
  if (!profile) return ResolveThemeForDisplay(ThemeSettings(), true);
  profile = profile->GetOriginalProfile();
  return ResolveThemeForDisplay(EffectiveThemeSettings(profile), SystemUsesDarkColors());
}

void NotifyTabSpacesMayHaveChanged(const base::FilePath& profile_path) {
  ShownLookCallbacks().Notify(profile_path, std::string());
}

base::CallbackListSubscription SubscribeShownLookChanged(base::RepeatingCallback<void(const base::FilePath&, const std::string&)> callback) {
  return ShownLookCallbacks().Add(std::move(callback));
}

namespace {
Profile* ProfileOf(const BrowserView* view) {
  return const_cast<BrowserView*>(view)->browser()->GetProfile();
}
// Settings › Appearance › Page frame (crescent/page_frame.h).
PageFrame PageFrameOf(const BrowserView* view) {
  const auto* prefs = ProfileOf(view)->GetOriginalProfile()->GetPrefs();
  const auto* pref = prefs->FindPreference(kPageFramePref);
  return pref && pref->GetValue()->is_int() ? ParsePageFrame(pref->GetValue()->GetInt()) : PageFrame::kCard;
}
}  // namespace
// The theme frames the page in every window with page bars: the sidebar shown,
// hidden or collapsed, and tabs on top (crescent/page_bar.h).
bool ThemeFramesContent(const views::View* browser_view) {
  return UsesPageBars(browser_view);
}
int ThemeContentInset(const views::View* browser_view) {
  const auto* view = views::AsViewClass<BrowserView>(browser_view);
  return UsesPageBars(view)
             ? PageFrameInset(PageFrameOf(view), CurrentThemeTokens(ProfileOf(view)).content_inset)
             : 0;
}
int ThemeContentRadius(const views::View* browser_view) {
  const auto* view = views::AsViewClass<BrowserView>(browser_view);
  return UsesPageBars(view)
             ? PageFrameRadius(PageFrameOf(view), CurrentThemeTokens(ProfileOf(view)).content_radius)
             : 0;
}

}  // namespace crescent
