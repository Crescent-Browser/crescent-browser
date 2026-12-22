// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/import_materializer.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/memory/weak_ptr.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_tabrestore.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/split_tab_metrics.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/prefs/pref_service.h"
#include "components/sessions/content/content_serialized_navigation_builder.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "components/sessions/core/serialized_navigation_entry.h"
#include "components/sessions/core/serialized_user_agent_override.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/common/referrer.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "crescent/archive_keys.h"
#include "crescent/browser_import.h"
#include "crescent/change_origin.h"
#include "crescent/folder_registry.h"
#include "crescent/imported_state.h"
#include "crescent/profile_handoff.h"
#include "crescent/split_row_policy.h"
#include "crescent/page_icon.h"
#include "crescent/workspace_commands.h"
#include "ui/base/page_transition_types.h"
#include "third_party/blink/public/common/page_state/page_state.h"
#include "url/gurl.h"

namespace crescent {
namespace {

using Window = base::WeakPtr<BrowserWindowInterface>;
// Small batches keep the window responsive (a batch of 100 blocked it for up
// to 1.3 s on a real library) and move the sidebar's progress row often; each
// sidebar refresh costs about 20 ms.
constexpr size_t kBatchSize = 25;
// Runs smaller than this finish in about a second: no progress row.
constexpr size_t kShowProgressFrom = 100;

// Profiles with a run in progress, with how many of its pins exist so far
// (shown in the sidebar). Pending pins and the "already live" check are
// Profile-wide, so a second window of the same Profile must not start a run
// that would create the same pins again. When a run finishes it rewrites the
// import record, which makes every window of the Profile check again (see
// CrescentAutoArchive::QueueImportedPins).
std::map<base::FilePath, ImportedPinProgress>& Running() {
  static base::NoDestructor<std::map<base::FilePath, ImportedPinProgress>> running;
  return *running;
}

// The single navigation of an unloaded pin: its URL and title. Stashed pins
// are restored from this without loading (see browser_tabrestore.cc).
sessions::SerializedNavigationEntry PinNavigation(Profile* profile, const ImportedPin& pin) {
  auto entry = content::NavigationController::CreateNavigationEntry(
      GURL(pin.url), content::Referrer(), std::nullopt, std::nullopt,
      ui::PAGE_TRANSITION_AUTO_BOOKMARK, false, std::string(), profile, nullptr);
  entry->SetTitle(base::UTF8ToUTF16(pin.title));
  auto navigation = sessions::ContentSerializedNavigationBuilder::FromNavigationEntry(0, entry.get());
  // A restored entry needs a page state, from the rewritten URL (see
  // space_menu.cc).
  navigation.set_encoded_page_state(blink::PageState::CreateFromURL(entry->GetURL()).ToEncodedData());
  return navigation;
}

std::set<std::string> LiveIdentities(Profile* profile) {
  std::set<std::string> live;
  for (auto* browser : GetAllBrowserWindowInterfaces()) {
    if (browser->GetProfile() != profile) continue;
    for (auto* tab : *browser->GetTabStripModel())
      live.insert(TabArchiveIdentity(tab->GetContents()));
  }
  return live;
}

// Arc's pinned split views of two pages (ImportedPinnedSplits), once both
// panes are pins here in the same folder (or none): joined natively, once.
// Returns the splits made.
std::set<std::string> JoinPinnedSplits(BrowserWindowInterface* window, const base::DictValue& library) {
  std::set<std::string> joined;
  const auto splits = ImportedPinnedSplits(library);
  if (splits.empty()) return joined;
  auto* model = window->GetTabStripModel();
  for (const auto& value : *library.FindList("nodes")) {
    const auto& node = value.GetDict();
    if (node.FindBool("materialized").value_or(false)) continue;
    const auto split = splits.find(*node.FindString("id"));
    if (split == splits.end()) continue;
    std::vector<int> indices;
    std::set<std::string> folders;
    for (const auto& pane : split->second.tabs)
      for (auto* tab : *model)
        if (tab->IsPinned() && !tab->IsSplit() && TabArchiveIdentity(tab->GetContents()) == pane) {
          indices.push_back(model->GetIndexOfTab(tab));
          folders.insert(TabFolder(tab->GetContents()));
          break;
        }
    if (indices.size() != 2 || folders.size() != 1) continue;
    model->AddToNewSplit(indices,
                         split_tabs::SplitTabVisualData(split->second.stacked ? split_tabs::SplitTabLayout::kStacked
                                                                              : split_tabs::SplitTabLayout::kSideBySide,
                                                        split->second.ratio),
                         split_tabs::SplitTabCreatedSource::kToolbarButton);
    joined.insert(*node.FindString("id"));
  }
  return joined;
}

// The source's Today split views: the first two pages that open, once both are tabs here that are in no split view, joined natively with the source's layout (Chromium makes only
// two-pane split views; the other pages of a larger one stay tabs beside it, crescent/split_row_policy.h). Returns the splits made.
std::set<std::string> JoinTodaySplits(BrowserWindowInterface* window, const base::DictValue& library, const std::set<std::string>& created) {
  std::set<std::string> joined;
  auto* model = window->GetTabStripModel();
  for (const auto& [id, pages] : ImportedTodaySplits(library)) {
    const SplitOpenPlan plan = PlanSplitOpen(pages.openable, /*max_panes=*/2);
    if (plan.split.size() != 2) continue;
    std::vector<int> indices;
    for (const size_t page : plan.split) {
      if (!created.contains(pages.tabs[page])) continue;  // (only with the tabs made now: a page the person has had a while is where they left it)
      for (auto* tab : *model)
        if (!tab->IsPinned() && !tab->IsSplit() && TabArchiveIdentity(tab->GetContents()) == pages.tabs[page]) {
          indices.push_back(model->GetIndexOfTab(tab));
          break;
        }
    }
    if (indices.size() != 2) continue;
    model->AddToNewSplit(indices,
                         split_tabs::SplitTabVisualData(pages.stacked ? split_tabs::SplitTabLayout::kStacked : split_tabs::SplitTabLayout::kSideBySide, pages.ratio),
                         split_tabs::SplitTabCreatedSource::kToolbarButton);
    joined.insert(id);
  }
  return joined;
}

void Finish(Window window, base::FilePath session, std::set<std::string> created) {
  Running().erase(session);
  if (!window) return;
  auto* prefs = window->GetProfile()->GetPrefs();
  auto library = prefs->GetDict(kImportedLibraryPref).Clone();
  created.merge(JoinPinnedSplits(window.get(), library));
  created.merge(JoinTodaySplits(window.get(), library, created));
  const bool marked = MarkImportedMaterialized(library, created);
  if (marked) prefs->SetDict(kImportedLibraryPref, std::move(library));
  RefreshSpaces(window.get(), false);
}

void CreateBatch(Window window, base::FilePath session, std::vector<ImportedPin> pins, size_t start,
                 std::set<std::string> created, ChangeOrigin asked) {
  // The batches are the change of whoever asked for the first one (a script's or a mod's switch of Space), not the person's.
  const ScopedChangeOrigin origin(asked.actor, asked.name);
  if (!window) {
    Running().erase(session);
    return;
  }
  Profile* profile = window->GetProfile();
  const size_t end = std::min(pins.size(), start + kBatchSize);
  const base::TimeTicks batch_start = base::TimeTicks::Now();
  // These pins match their import record; skip the per-pin record rewrite,
  // and refresh the sidebar once per batch rather than once per pin.
  PauseImportedStoreUpdates(true);
  PauseSpaceRefresh(true);
  // The tab strip calculates its layouts' target once for the batch, not for each pin put in (TabLayoutBatch).
  TabLayoutBatch layout_batch;
  // A batch is queued with the pins read when the run began. Between batches the person may have deleted a Space (its pins archived), or
  // deleted it with Move (its pending pins made now and its records moved on), or made some of these pins another way: each pin is checked
  // against the library and the Spaces as they are now, and one that is not wanted any more is not made (it would be made twice, or in a
  // Space that is gone).
  auto* prefs = profile->GetPrefs();
  const auto wanted = ImportedPinsStillWanted(prefs->GetDict(kImportedLibraryPref), prefs->GetDict(kWorkspaceRegistryPref), LiveIdentities(profile));
  for (size_t i = start; i < end; ++i) {
    const ImportedPin& pin = pins[i];
    if (const auto it = wanted.find(pin.id); it == wanted.end() || it->second != (pin.favorite ? std::string() : pin.space_id)) continue;
    const std::map<std::string, std::string> stash = {
        {kArchiveTabIdentityKey, pin.id},
        {kSpaceIDKey, pin.space_id},
        {kFolderIDKey, pin.folder_id},
        {kSavedURLKey, pin.url},
        {kPinNameKey, pin.custom_name},
        {kPinEmojiKey, pin.emoji},
        {kStashedKey, "1"},
        {kFavoriteKey, pin.favorite ? "1" : "0"}};
    // A tab of Today has no saved page to go back to, no folder and no emoji; like every restored tab it stays unloaded until it is opened.
    const std::map<std::string, std::string> today_stash = {{kArchiveTabIdentityKey, pin.id}, {kSpaceIDKey, pin.space_id}, {kPinNameKey, pin.custom_name}};
    const sessions::SerializedNavigationEntry navigation = PinNavigation(profile, pin);
    auto* contents = chrome::AddRestoredTab(window.get(), base::span_from_ref(navigation),
                           pin.today ? window->GetTabStripModel()->count() : window->GetTabStripModel()->IndexOfFirstNonPinnedTab(),
                           /*selected_navigation=*/0, std::string(), std::nullopt,
                           /*select=*/false, /*pin=*/!pin.today, base::TimeTicks(), base::Time(),
                           nullptr, sessions::SerializedUserAgentOverride(), pin.today ? today_stash : stash,
                           /*from_session_restore=*/true, std::nullopt);
    // The page's icon (imported from the source browser) without loading it.
    FetchStoredIcon(contents, GURL(pin.url));
    if (!window) {
      PauseImportedStoreUpdates(false);
      PauseSpaceRefresh(false);
      Running().erase(session);
      return;
    }
    created.insert(pin.id);
  }
  PauseImportedStoreUpdates(false);
  PauseSpaceRefresh(false);
  if (end < pins.size()) Running()[session] = {end, pins.size()};
  const base::TimeTicks created_at = base::TimeTicks::Now();
  RefreshSpaces(window.get(), false);
  if (const int64_t batch_ms = (base::TimeTicks::Now() - batch_start).InMilliseconds(); batch_ms >= 100)
    LOG(INFO) << "CrescentSpaceSwitch pins-batch " << batch_ms << "ms, pins " << start << ".." << end;
  DVLOG(1) << "Imported pins " << end << "/" << pins.size() << ": created in "
           << (created_at - batch_start).InMilliseconds() << " ms, sidebar refreshed in "
           << (base::TimeTicks::Now() - created_at).InMilliseconds() << " ms";
  if (end < pins.size()) {
    // Yield a frame between batches so the window stays responsive and the
    // sidebar's progress row repaints.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE,
        base::BindOnce(&CreateBatch, window, session, std::move(pins), end, std::move(created), std::move(asked)),
        base::Milliseconds(16));
    return;
  }
  Finish(window, session, std::move(created));
}

}  // namespace

bool ImportedPinsBeingMade(Profile* profile) {
  return profile && Running().contains(profile->GetPath());
}

std::optional<ImportedPinProgress> ImportedPinsInProgress(BrowserWindowInterface* browser) {
  if (!browser) return std::nullopt;
  const auto it = Running().find(browser->GetProfile()->GetPath());
  // A small run finishes at once; showing it would only flash.
  if (it == Running().end() || it->second.total < kShowProgressFrom) return std::nullopt;
  return it->second;
}

void MaterializeImportedPins(BrowserWindowInterface* browser) {
  if (!browser || browser->GetType() != BrowserWindowInterface::TYPE_NORMAL ||
      !browser->GetProfile()->IsRegularProfile() || !CanUseSpaces(browser)) {
    return;
  }
  const base::FilePath session = browser->GetProfile()->GetPath();
  if (Running().contains(session)) return;
  auto* prefs = browser->GetProfile()->GetPrefs();
  const auto& library = prefs->GetDict(kImportedLibraryPref);
  if (library.empty()) return;
  // A switch that is showing this window has not presented yet: everything below (validating the whole library, the live pins'
  // identities, the first batch of tabs) is work for after its first frame, not in front of it, so this gate is ahead of all of
  // it. The switch posts this again then.
  if (RunAfterSwitchPresented(browser, base::BindOnce(
                                           [](base::WeakPtr<BrowserWindowInterface> window, const ChangeOrigin& asked) {
                                             if (window) RunAsAsked(asked, [&] { MaterializeImportedPins(window.get()); });
                                           },
                                           browser->GetWeakPtr(), CurrentChangeOrigin()))) {
    return;
  }
  const base::TimeTicks setup_start = base::TimeTicks::Now();
  // Most pref notifications arrive after every pin exists; return before building anything then. (It validates the library
  // itself, so the library is validated once here.)
  const std::string active = ActiveSpace(browser);
  const bool today_waits = !active.empty() && ImportedTodayWaiting(library, active);
  if (!today_waits && !ImportedPinsWaiting(library)) return;

  auto organization = BuildImportedOrganization(library);
  // Only reference folders that exist in this Profile's sidebar.
  const auto& folders = prefs->GetDict(kSidebarFoldersPref);
  const auto index = IndexSidebarFolders(folders);
  std::erase_if(organization.tab_folder,
                [&](const auto& entry) { return !index.contains(entry.second); });
  const auto live = LiveIdentities(browser->GetProfile());
  auto pins = PendingImportedPins(library, organization.tab_folder, live);
  // Create Favorites and the pins of the Space on screen; another Space's
  // pins are created the first time it is opened (SwitchSpace calls this
  // again). Keeps a large library quick to open.
  if (!active.empty())
    std::erase_if(pins, [&](const ImportedPin& pin) { return !pin.favorite && pin.space_id != active; });
  // Pins inside a collapsed folder (imported folders start collapsed) are
  // created when the folder is first expanded.
  auto hidden_by_folder = [&](std::string folder) {
    for (size_t depth = 0; !folder.empty() && depth <= kMaxSidebarFolderDepth; ++depth) {
      auto it = index.find(folder);
      if (it == index.end()) return false;
      if (IsSidebarFolderCollapsed(*it->second)) return true;
      const auto* parent = it->second->FindString("parent_id");
      folder = parent ? *parent : std::string();
    }
    return false;
  };
  std::erase_if(pins, [&](const ImportedPin& pin) { return hidden_by_folder(pin.folder_id); });
  // The Space's Today tabs, after its pins: what was open in the source browser goes on where it was.
  if (today_waits)
    for (ImportedPin& tab : PendingImportedToday(library, live))
      if (tab.space_id == active) pins.push_back(std::move(tab));

  // Imported folders that exist natively, and pins that are already live,
  // count as materialized too, so the imported list does not repeat them.
  std::set<std::string> done;
  for (const auto& value : *library.FindList("nodes")) {
    const auto& node = value.GetDict();
    const auto* id = node.FindString("id");
    const auto* category = node.FindString("category");
    if (!id || !category || *category == "bookmark" ||
        node.FindBool("materialized").value_or(false)) {
      continue;
    }
    if (live.contains(*id) || index.contains(*id)) done.insert(*id);
  }
  if (pins.empty()) {
    done.merge(JoinPinnedSplits(browser, library));
    if (!done.empty()) {
      auto updated = library.Clone();
      if (MarkImportedMaterialized(updated, done)) prefs->SetDict(kImportedLibraryPref, std::move(updated));
    }
    return;
  }
  // Counts and times only (a live run reads where a first visit's time went: this setup, then each batch below).
  if (const int64_t setup_ms = (base::TimeTicks::Now() - setup_start).InMilliseconds(); setup_ms >= 100)
    LOG(INFO) << "CrescentSpaceSwitch pins-setup " << setup_ms << "ms, pins=" << pins.size();
  Running()[session] = {0, pins.size()};
  // Show the sidebar's progress row before the first batch starts.
  RefreshFoldersPanel(browser);
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&CreateBatch, browser->GetWeakPtr(), session, std::move(pins),
                                size_t{0}, std::move(done), CurrentChangeOrigin()));
}

}  // namespace crescent
