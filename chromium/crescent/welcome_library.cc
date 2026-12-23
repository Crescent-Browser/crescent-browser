// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/onboarding.h"

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/uuid.h"
#include "base/values.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/prefs/pref_service.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/web_contents.h"
#include "crescent/folder_registry.h"
#include "crescent/imported_state.h"
#include "crescent/import_default_policy.h"
#include "crescent/space_menu.h"
#include "crescent/window_pins.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_prefs.h"
#include "url/gurl.h"

namespace crescent {
namespace {

constexpr char kPendingPins[] = "pending_pins";
constexpr char kOpenGuide[] = "open_guide";
constexpr char kGuideSeeded[] = "guide_seeded";
constexpr char kFavoritesSeeded[] = "favorites_seeded";
constexpr char kWelcomeSpace[] = "welcome_space";            // the Space the Welcome folder was put in: selected before the guide opens
constexpr char kImportFavorites[] = "import_favorites";      // an import during setup brought the source's Favorites

bool CanStage(Profile* profile) {
  return profile && profile->IsRegularProfile() &&
         HasWritableWorkspaceRegistry(profile->GetPrefs());
}

std::string EnsureHomeSpace(PrefService* prefs) {
  auto registry = prefs->GetDict(kWorkspaceRegistryPref).Clone();
  if (!InitializeWorkspaceRegistry(registry)) {
    return {};
  }
  const std::string home = ResolveSpaceID(registry, "");
  if (prefs->GetDict(kWorkspaceRegistryPref).empty()) {
    MarkStandInIfSpacesWereLost(registry, !prefs->GetString(kProfileSyncIdPref).empty(), prefs->GetBoolean(kProfileSpacesRemovedPref));
    prefs->SetDict(kWorkspaceRegistryPref, std::move(registry));
  }
  return home;
}

void AppendPin(base::ListValue& pending,
               const std::string& space,
               const std::string& folder,
               const std::string& url,
               std::string_view title) {
  pending.Append(base::DictValue()
                     .Set("id", base::Uuid::GenerateRandomV4().AsLowercaseString())
                     .Set("space", space)
                     .Set("folder", folder)
                     .Set("url", url)
                     .Set("title", title));
}

void ScheduleMaterialization(Profile* profile, BrowserWindowInterface* browser) {
  if (!browser || browser->GetProfile() != profile) {
    return;
  }
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce([](base::WeakPtr<BrowserWindowInterface> window) {
        if (window) {
          MaterializeCrescentWelcomeLibrary(window.get());
        }
      }, browser->GetWeakPtr()));
}

std::string FavoriteSite(const GURL& url) {
  if (!url.is_valid() || !url.SchemeIsHTTPOrHTTPS() ||
      url.has_username() || url.has_password()) {
    return {};
  }
  std::string host(url.host());
  if (host.starts_with("www.")) {
    host.erase(0, 4);
  }
  return host;
}

// Pending imported Favorites may materialize after the welcome pins. Include
// them here, alongside pins kept by the Profile or live in any of its windows.
void ReadExistingPins(Profile* profile,
                      std::set<std::string>& identities,
                      std::set<std::string>& favorite_sites) {
  auto add = [&](const std::string& identity, bool favorite, const GURL& url) {
    identities.insert(identity);
    if (favorite) {
      favorite_sites.insert(FavoriteSite(url));
    }
  };
  if (const auto retained = RetainedProfilePins(profile)) {
    for (const auto& pin : *retained) {
      add(pin.identity, pin.favorite, GURL(pin.url));
    }
  }
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation(
      [&](BrowserWindowInterface* window) {
        if (window->GetProfile() != profile ||
            window->GetType() != BrowserWindowInterface::TYPE_NORMAL) {
          return true;
        }
        for (auto* tab : *window->GetTabStripModel()) {
          if (!tab->IsPinned() || IsPinClosing(tab->GetContents())) {
            continue;
          }
          auto* contents = tab->GetContents();
          GURL url = SavedURL(contents);
          add(TabArchiveIdentity(contents), IsFavorite(contents),
              url.is_valid() ? url : contents->GetLastCommittedURL());
        }
        return true;
      });
  const auto& imported = profile->GetPrefs()->GetDict(kImportedLibraryPref);
  if (!imported.empty() && IsValidImportedLibrary(imported)) {
    for (const auto& pin : PendingImportedPins(imported, {}, identities)) {
      add(pin.id, pin.favorite, GURL(pin.url));
    }
  }
}

}  // namespace

void SeedCrescentWelcomeLibrary(Profile* profile, BrowserWindowInterface* browser) {
  if (!CanStage(profile)) {
    return;
  }
  auto* prefs = profile->GetPrefs();
  auto state = prefs->GetDict(kWelcomeLibraryPref).Clone();
  if (state.FindBool(kGuideSeeded).value_or(false) ||
      !HasWritableSidebarFolders(prefs)) {
    return;
  }

  // The first Space of the registry: Default's Home, or, after an import into Default, the first imported Space (import keeps the source's order).
  const std::string home = EnsureHomeSpace(prefs);
  auto folders = prefs->GetDict(kSidebarFoldersPref).Clone();
  const auto folder = CreateSidebarFolder(
      folders, prefs->GetDict(kWorkspaceRegistryPref), home,
      u"Welcome to Crescent Browser", /*local_welcome=*/true);
  if (!folder) {
    return;
  }
  // Folder creation appends: the Welcome folder goes to the top of the list, above the imported ones (import_default_policy.h: WelcomeFolderFirst).
  if (auto* list = folders.FindList("folders")) {
    std::vector<import_default::FolderRef> refs;
    for (const auto& value : *list) {
      const auto* record = value.GetIfDict();
      const auto* id = record ? record->FindString("id") : nullptr;
      const auto* space = record ? record->FindString("space_id") : nullptr;
      refs.push_back({id ? *id : std::string(), space ? *space : std::string()});
    }
    const auto order = import_default::WelcomeFolderFirst(refs, *folder);
    base::ListValue reordered;
    for (const auto& ref : order) {
      for (auto& value : *list) {
        const auto* id = value.is_dict() ? value.GetDict().FindString("id") : nullptr;
        if (id && *id == ref.id) {
          reordered.Append(std::move(value));
          break;
        }
      }
    }
    if (reordered.size() == list->size()) *list = std::move(reordered);
  }
  state.Set(kWelcomeSpace, home);

  auto& pending = *state.EnsureList(kPendingPins);
  const std::string guide = kGuideURL;
  AppendPin(pending, home, *folder, guide, "Start here");
  AppendPin(pending, home, *folder, guide + "#film", "Watch the tour");
  AppendPin(pending, home, *folder, guide + "#keys", "Keyboard shortcuts");
  AppendPin(pending, home, *folder, guide + "#sync", "Your sync Hub");
  state.Set(kGuideSeeded, true);
  prefs->SetDict(kSidebarFoldersPref, std::move(folders));
  prefs->SetDict(kWelcomeLibraryPref, std::move(state));
  ScheduleMaterialization(profile, browser);
}

void StageWelcomeFavorites(Profile* profile,
                           const std::vector<WelcomePin>& favorites,
                           BrowserWindowInterface* browser) {
  if (!CanStage(profile)) {
    return;
  }
  auto* prefs = profile->GetPrefs();
  auto state = prefs->GetDict(kWelcomeLibraryPref).Clone();
  if (state.FindBool(kFavoritesSeeded).value_or(false)) {
    return;
  }
  if (!favorites.empty()) {
    const std::string home = EnsureHomeSpace(prefs);
    if (home.empty()) {
      return;
    }
    auto& pending = *state.EnsureList(kPendingPins);
    std::set<std::string> requested;
    for (const auto& pin : favorites) {
      const GURL url(pin.url);
      auto site = FavoriteSite(url);
      if (url.SchemeIs("https") && !site.empty() && requested.insert(std::move(site)).second) {
        AppendPin(pending, home, "", url.spec(), pin.title);
      }
    }
  }
  state.Set(kFavoritesSeeded, true);
  prefs->SetDict(kWelcomeLibraryPref, std::move(state));
  ScheduleMaterialization(profile, browser);
}

void NoteImportBroughtFavorites(Profile* profile) {
  if (!profile || !profile->IsRegularProfile()) {
    return;
  }
  auto* prefs = profile->GetPrefs();
  auto state = prefs->GetDict(kWelcomeLibraryPref).Clone();
  state.Set(kImportFavorites, true);
  prefs->SetDict(kWelcomeLibraryPref, std::move(state));
}

bool ImportBroughtFavorites(Profile* profile) {
  return profile && profile->GetPrefs()->GetDict(kWelcomeLibraryPref).FindBool(kImportFavorites).value_or(false);
}

void OpenCrescentGuideAfterWelcome(Profile* profile) {
  if (!profile || !profile->IsRegularProfile()) {
    return;
  }
  auto* prefs = profile->GetPrefs();
  auto state = prefs->GetDict(kWelcomeLibraryPref).Clone();
  state.Set(kOpenGuide, true);
  prefs->SetDict(kWelcomeLibraryPref, std::move(state));
}

void MaterializeCrescentWelcomeLibrary(BrowserWindowInterface* browser) {
  if (!browser || browser->IsDeleteScheduled() ||
      browser->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      !browser->GetProfile()->IsRegularProfile()) {
    return;
  }
  auto* model = browser->GetTabStripModel();
  if (!model || model->closing_all()) {
    return;
  }
  auto* profile = browser->GetProfile();
  auto* prefs = profile->GetPrefs();
  auto state = prefs->GetDict(kWelcomeLibraryPref).Clone();
  const auto* pending = state.FindList(kPendingPins);
  const bool open_guide = state.FindBool(kOpenGuide).value_or(false);
  if (!pending && !open_guide) {
    return;
  }

  // Prepare and then consume the one-time queue before updating any tab
  // observers. Stable identities also detect pins recovered by session restore.
  std::map<std::string, std::vector<SpaceTabSpec>> by_space;
  if (pending && CanUseSpaces(browser)) {
    std::set<std::string> identities;
    std::set<std::string> favorite_sites;
    ReadExistingPins(profile, identities, favorite_sites);
    const auto& spaces = prefs->GetDict(kWorkspaceRegistryPref);
    const auto& folders = prefs->GetDict(kSidebarFoldersPref);
    for (const auto& item : *pending) {
      const auto* pin = item.GetIfDict();
      const auto* identity = pin ? pin->FindString("id") : nullptr;
      const auto* space = pin ? pin->FindString("space") : nullptr;
      const auto* folder = pin ? pin->FindString("folder") : nullptr;
      const auto* url = pin ? pin->FindString("url") : nullptr;
      const auto* title = pin ? pin->FindString("title") : nullptr;
      if (!identity || !space || !folder || !url || !title ||
          !base::Uuid::ParseLowercase(*identity).is_valid() ||
          identities.contains(*identity) || !HasSpaceID(spaces, *space)) {
        continue;
      }
      // A folder deleted before the normal window opened must stay deleted.
      if (!folder->empty() && !IsFolderInSpace(folders, spaces, *folder, *space)) {
        continue;
      }
      const GURL address(*url);
      if (folder->empty()) {
        const auto site = FavoriteSite(address);
        if (!address.SchemeIs("https") || site.empty() || !favorite_sites.insert(site).second) {
          continue;
        }
      } else if (!address.is_valid() ||
                 address.GetWithoutRef() != GURL(kGuideURL)) {
        continue;
      }

      SpaceTabSpec spec;
      spec.identity = *identity;
      spec.url = *url;
      spec.title = *title;
      spec.folder = *folder;
      if (!folder->empty()) {
        spec.name = base::UTF8ToUTF16(*title);
      }
      spec.pinned = true;
      spec.favorite = folder->empty();
      by_space[*space].push_back(std::move(spec));
    }
  }

  state.Remove(kPendingPins);
  state.Remove(kOpenGuide);
  prefs->SetDict(kWelcomeLibraryPref, std::move(state));
  for (const auto& [space, pins] : by_space) {
    AddUnloadedSpaceTabs(browser, pins, space);
  }
  if (open_guide) {
    // The Space the Welcome folder is in is selected before the guide opens (after an import it is the first imported Space, not whichever the window opened in).
    const auto* welcome_space = state.FindString(kWelcomeSpace);
    if (welcome_space && !welcome_space->empty() && CanUseSpaces(browser) &&
        HasSpaceID(prefs->GetDict(kWorkspaceRegistryPref), *welcome_space)) {
      SwitchSpace(browser, *welcome_space);
    }
    ShowCrescentGuide(browser);
  }
}

}  // namespace crescent
