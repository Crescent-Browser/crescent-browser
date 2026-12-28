// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/removal_prefs.h"
#include "crescent/row_block.h"
#include "crescent/space_menu.h"
#include "base/trace_event/trace_event.h"
#include "crescent/space_card_footer_policy.h"
#include "crescent/keyboard_parity.h"
#include "crescent/sidebar_row_drop.h"
#include "crescent/space_title_row_policy.h"
#include "crescent/split_row.h"
#include "cc/paint/paint_flags.h"
#include "ui/gfx/canvas.h"
#include "ui/native_theme/native_theme.h"
#include "ui/display/screen.h"
#include "crescent/all_snoozed_policy.h"
#include "crescent/snooze_icon.h"
#include "ui/base/models/image_model.h"
#include "ui/color/color_id.h"

#include <algorithm>
#include <tuple>
#include <array>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/json/json_writer.h"
#include "base/files/file_path.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/scoped_observation.h"
#include "base/no_destructor.h"
#include "base/task/cancelable_task_tracker.h"
#include "chrome/browser/favicon/favicon_service_factory.h"
#include "chrome/browser/picture_in_picture/picture_in_picture_window_manager.h"
#include "crescent/peek.h"
#include "components/favicon/core/favicon_service.h"
#include "components/favicon_base/favicon_types.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/strcat.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/nuke_profile_directory_utils.h"
#include "chrome/browser/profiles/keep_alive/profile_keep_alive_types.h"
#include "chrome/browser/profiles/keep_alive/scoped_profile_keep_alive.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_avatar_icon_util.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profile_window.h"
#include "chrome/browser/sessions/session_service.h"
#include "chrome/browser/sessions/session_service_factory.h"
#include "chrome/browser/ui/browser_tabrestore.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "third_party/blink/public/common/input/web_input_event.h"
#include "chrome/browser/ui/browser_window/public/browser_collection_observer.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface_iterator.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/tabs/crescent_stash.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/views/frame/browser_view.h"
#include "components/constrained_window/constrained_window_views.h"
#include "components/prefs/pref_service.h"
#include "components/sessions/content/content_serialized_navigation_builder.h"
#include "components/sessions/core/serialized_navigation_entry.h"
#include "components/sessions/core/serialized_user_agent_override.h"
#include "components/tabs/public/tab_interface.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "content/public/browser/web_contents.h"
#include "content/public/common/referrer.h"
#include "base/functional/callback_helpers.h"
#include "base/timer/timer.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "chrome/browser/profiles/profile_window.h"
#include "base/uuid.h"
#include "crescent/archive_keys.h"
#include "crescent/browser_import.h"
#include "crescent/folder_registry.h"
#include "crescent/pin_state.h"
#include "crescent/profile_delete.h"
#include "crescent/residency.h"
#include "crescent/profile_delete_policy.h"
#include "base/command_line.h"
#include "base/threading/platform_thread.h"
#include "chrome/common/chrome_constants.h"
#include "crescent/keep_loaded.h"
#include "crescent/kept_pins.h"
#include "crescent/live_folders.h"
#include "crescent/prefs_on_disk.h"
#include "crescent/sidebar_outline.h"
#include "crescent/mac_sync.h"
#include "crescent/phone_sync.h"
#include "crescent/phone_sync_collector.h"
#include "crescent/profile_id_service.h"
#include "crescent/profile_restoring.h"
#include "crescent/import_materializer.h"
#include "crescent/imported_state.h"
#include "crescent/live_folders.h"
#include "crescent/page_icon.h"
#include "crescent/prism_views.h"
#include "crescent/profile_handoff.h"
#include "crescent/space_icon_policy.h"
#include "crescent/space_move_row.h"
#include "crescent/space_row.h"
#include "crescent/space_create_policy.h"
#include "crescent/space_delete_policy.h"
#include "crescent/space_operations.h"
#include "crescent/spaces_board_policy.h"
#include "crescent/prism_mark.h"
#include "crescent/space_theme_editor.h"
#include "crescent/themes.h"
#include "crescent/url_display.h"
#include "crescent/prefs_on_disk.h"
#include "crescent/window_pins.h"
#include "crescent/split_layout.h"
#include "crescent/window_pins_policy.h"
#include "chrome/browser/ui/tabs/split_tab_metrics.h"
#include "components/split_tabs/split_tab_visual_data.h"
#include "components/tabs/public/split_tab_data.h"
#include "crescent/workspace_commands.h"
#include "crescent/workspace_prefs.h"
#include "crescent/start_page.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "ui/base/clipboard/scoped_clipboard_writer.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/base_window.h"
#include "ui/base/models/dialog_model.h"
#include "ui/base/mojom/menu_source_type.mojom.h"
#include "ui/base/page_transition_types.h"
#include "ui/events/event.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/menus/simple_menu_model.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/context_menu_controller.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/button/md_text_button.h"
#include "ui/views/controls/button/radio_button.h"
#include "ui/views/controls/image_view.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/menu/menu_runner.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view.h"
#include "ui/views/view_utils.h"
#include "ui/views/widget/widget.h"
#include "ui/views/window/dialog_delegate.h"
#include "third_party/blink/public/common/page_state/page_state.h"
#include "url/gurl.h"

namespace crescent {
namespace {

using Window = base::WeakPtr<BrowserWindowInterface>;

DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kSpaceNameField);
DEFINE_LOCAL_ELEMENT_IDENTIFIER_VALUE(kProfileNameField);

Profile* LoadedProfile(const base::FilePath& path) {
  auto* manager = g_browser_process->profile_manager();
  return manager ? manager->GetProfileByPath(path) : nullptr;
}

bool CanEditSpaces(Profile* profile) {
  if (!profile || profile->IsOffTheRecord()) return false;
  auto* prefs = profile->GetPrefs();
  return HasWritableWorkspaceRegistry(prefs) && HasWritableSidebarFolders(prefs);
}

const base::DictValue* FindSpace(PrefService* prefs, std::string_view id) {
  return FindSpaceRecord(prefs->GetDict(kWorkspaceRegistryPref), id);
}

std::u16string SpaceName(PrefService* prefs, std::string_view id) {
  const auto* space = FindSpace(prefs, id);
  return space ? base::UTF8ToUTF16(*space->FindString("name")) : u"Space";
}

std::vector<BrowserWindowInterface*> ProfileWindows(Profile* profile) {
  std::vector<BrowserWindowInterface*> windows;
  for (auto* browser : GetAllBrowserWindowInterfaces())
    if (browser->GetProfile() == profile && browser->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
        CanUseSpaces(browser)) {
      windows.push_back(browser);
    }
  return windows;
}

// Tabs of a Space (pinned and Today). Favorites belong to every Space.
std::vector<tabs::TabInterface*> SpaceTabs(BrowserWindowInterface* browser, std::string_view id) {
  std::vector<tabs::TabInterface*> tabs;
  for (auto* tab : *browser->GetTabStripModel())
    if (SpaceForTab(browser, tab) == id && !IsFavorite(tab->GetContents())) tabs.push_back(tab);
  return tabs;
}

// Every window shows Spaces of every Profile in its footer.
void RefreshAll() {
  TRACE_EVENT0("views", "Crescent.RefreshAll");
  for (auto* browser : GetAllBrowserWindowInterfaces()) {
    if (browser->GetType() != BrowserWindowInterface::TYPE_NORMAL) continue;
    if (CanUseSpaces(browser)) RefreshSpaces(browser, false);
    RefreshLibrarySpaces(browser);
    RefreshSpaceSwitcher(browser);
  }
}

// Imported pins of a Space not created yet (a Space never opened since its
// import), with their folders.
// The imported pins of every Space not created yet (Favorites too), as the materializer would make them.
std::vector<ImportedPin> AllPendingPins(Profile* profile) {
  auto* prefs = profile->GetPrefs();
  const auto& library = prefs->GetDict(kImportedLibraryPref);
  if (library.empty() || !IsValidImportedLibrary(library)) return {};
  auto organization = BuildImportedOrganization(library);
  const auto index = IndexSidebarFolders(prefs->GetDict(kSidebarFoldersPref));
  std::erase_if(organization.tab_folder, [&](const auto& entry) { return !index.contains(entry.second); });
  std::set<std::string> live;
  for (auto* browser : ProfileWindows(profile))
    for (auto* tab : *browser->GetTabStripModel()) live.insert(TabArchiveIdentity(tab->GetContents()));
  return PendingImportedPins(library, organization.tab_folder, live);
}

std::vector<ImportedPin> PendingSpacePins(Profile* profile, std::string_view id) {
  auto pins = AllPendingPins(profile);
  std::erase_if(pins, [&](const ImportedPin& pin) { return pin.favorite || pin.space_id != id; });
  return pins;
}

// What a pending pin is called: its own name, else its title, else its address's host.
std::u16string PendingPinTitle(const ImportedPin& pin) {
  if (!pin.custom_name.empty()) return base::UTF8ToUTF16(pin.custom_name);
  if (!pin.title.empty()) return base::UTF8ToUTF16(pin.title);
  return base::UTF8ToUTF16(GURL(pin.url).host());
}

// Import records of a Space that left this Profile (deleted or moved) are
// retired so the imported list and the materializer forget them.
// `keep`: pages of it the Archive did not take (DeleteSpace): they stay with the import, and the import says so.
void RetireImportedSpace(Profile* profile, std::string_view id, const std::set<std::string>& keep, removals::Why why) {
  auto* prefs = profile->GetPrefs();
  auto library = prefs->GetDict(kImportedLibraryPref).Clone();
  if (RetireImportedSpaceNodes(library, id, keep)) SetImportedLibrary(prefs, std::move(library), why);
}

// `kept`: identities of pins the Profile still keeps elsewhere, which closing these tabs does not forget.
void CloseTabs(const std::vector<base::WeakPtr<content::WebContents>>& tabs, removals::Why why, const std::set<std::string>& kept = {}) {
  for (const auto& contents : tabs) {
    if (!contents) continue;
    auto* tab = tabs::TabInterface::MaybeGetFromContents(contents.get());
    if (!tab || !tab->GetBrowserWindowInterface()) continue;
    auto* model = tab->GetBrowserWindowInterface()->GetTabStripModel();
    const int index = model->GetIndexOfWebContents(contents.get());
    if (index == TabStripModel::kNoTab) continue;
    // A pin closed here is closed on purpose: the Profile stops keeping it, also while its page asks whether to leave (window_pins.h).
    if (tab->IsPinned() && !kept.contains(TabArchiveIdentity(contents.get()))) ForgetPinWhenClosed(contents.get(), why);
    model->CloseWebContentsAt(index, TabCloseTypes::CLOSE_NONE);
  }
}

// -------------------------------------------------- pins that have no tab --

// What a deletion gives to the Archive besides the tabs that are open: a pin the Profile keeps for a closed window
// (nothing holds it open), and an imported split view never opened (two pages, a layout, no tab). Each is made into an
// unloaded pin in a window first, so that it goes the way an open pin does: recorded at its saved address (an internal
// page too), with its name, a split view as one with its panes, order and layout.
struct TablessPins {
  std::vector<SpaceTabSpec> specs;
  std::vector<std::pair<std::vector<std::string>, split_tabs::SplitTabVisualData>> splits;
  std::set<std::string> imported;  // the imported pages among them
  std::set<std::string> split_nodes;  // the import's records of the pinned split views made among them (marked as made natively with the pages)
  std::vector<std::string> split_ids;  // for PendingAsPins: the record of each of `splits`, in the same order (JoinedSplitNodes)
};

std::set<std::string> OpenIdentities(Profile* profile) {
  std::set<std::string> open;
  for (auto* browser : ProfileWindows(profile))
    for (auto* tab : *browser->GetTabStripModel()) open.insert(TabArchiveIdentity(tab->GetContents()));
  return open;
}

// The pins of Space `space` (or, with it empty, of the folders `folders`) that no tab holds, and the split views
// among the `pending` imported pins of the deletion that were never opened.
TablessPins CollectTablessPins(Profile* profile, std::string_view space, const std::set<std::string>& folders,
                               const std::vector<ImportedPin>& pending) {
  TablessPins out;
  if (const std::optional<std::vector<RetainedPin>> kept = RetainedProfilePins(profile)) {
    std::vector<PinPlace> places;
    std::map<std::string, const RetainedPin*> by_identity;
    for (const RetainedPin& pin : *kept) {
      places.push_back({pin.identity, pin.space, pin.folder, pin.favorite});
      by_identity.emplace(pin.identity, &pin);
    }
    std::vector<PinCopy> copies;
    for (const std::string& identity : TablessPinsGoneWith(places, OpenIdentities(profile), space, folders)) {
      const RetainedPin& pin = *by_identity.at(identity);
      SpaceTabSpec spec;
      spec.identity = pin.identity;
      spec.url = pin.url;
      spec.title = pin.title;
      spec.folder = pin.folder;
      spec.name = pin.name;
      spec.emoji = pin.emoji;
      spec.pinned = true;
      spec.snooze_until_ms = pin.snooze_until_ms;
      spec.added_ms = pin.added_ms;
      out.specs.push_back(std::move(spec));
      copies.push_back({pin.identity, pin.space, pin.split});
    }
    for (auto& panes : SplitPanes(copies)) {
      const auto first = std::ranges::find(copies, panes.front(), &PinCopy::identity);
      if (const std::optional<split_tabs::SplitTabVisualData> layout = RetainedSplitLayout(profile, first->split))
        out.splits.emplace_back(std::move(panes), *layout);
    }
  }
  const auto& library = profile->GetPrefs()->GetDict(kImportedLibraryPref);
  if (!pending.empty() && !library.empty() && IsValidImportedLibrary(library)) {
    std::map<std::string, const ImportedPin*> by_id;
    std::set<std::string> ids;
    for (const ImportedPin& pin : pending) {
      by_id.emplace(pin.id, &pin);
      ids.insert(pin.id);
    }
    for (const ImportedSplitState& split : ImportedSplitsWithin(ImportedPinnedSplits(library), ids)) {
      for (const std::string& id : split.tabs) {
        const ImportedPin& pin = *by_id.at(id);
        out.specs.push_back({pin.id, pin.url, pin.title, pin.folder_id, base::UTF8ToUTF16(pin.custom_name),
                             base::UTF8ToUTF16(pin.emoji), true});
        out.imported.insert(id);
      }
      out.splits.emplace_back(
          split.tabs, split_tabs::SplitTabVisualData(
                          split.stacked ? split_tabs::SplitTabLayout::kStacked : split_tabs::SplitTabLayout::kSideBySide,
                          split.ratio));
    }
  }
  return out;
}

// Makes them unloaded pins of `space` in `window`, joined into their split views, and returns their tabs.
std::vector<base::WeakPtr<content::WebContents>> MakeTablessPins(BrowserWindowInterface* window,
                                                                 const TablessPins& pins, std::string_view space) {
  std::vector<base::WeakPtr<content::WebContents>> made;
  if (pins.specs.empty() && pins.splits.empty()) return made;
  if (!pins.specs.empty()) AddUnloadedSpaceTabs(window, pins.specs, space);
  TabStripModel* model = window->GetTabStripModel();
  const auto find = [&](const std::string& identity) -> tabs::TabInterface* {
    for (tabs::TabInterface* tab : *model)
      if (tab->IsPinned() && TabArchiveIdentity(tab->GetContents()) == identity) return tab;
    return nullptr;
  };
  for (const auto& [panes, layout] : pins.splits) {
    std::vector<int> indices;
    for (const std::string& identity : panes) {
      tabs::TabInterface* tab = find(identity);
      if (tab && !tab->IsSplit()) indices.push_back(model->GetIndexOfTab(tab));
    }
    if (indices.size() != panes.size() || indices.size() > static_cast<size_t>(kMaxSplitPanes)) continue;
    std::ranges::sort(indices);
    model->AddToNewSplit(indices, layout, split_tabs::SplitTabCreatedSource::kToolbarButton);
  }
  for (const SpaceTabSpec& spec : pins.specs)
    if (tabs::TabInterface* tab = find(spec.identity)) made.push_back(tab->GetContents()->GetWeakPtr());
  return made;
}

// Where the panes of a split view are now: every pinned tab of any window of the Profile that holds one of them (PaneSighting says what is read).
SplitSightings SeenPanes(Profile* profile, const std::vector<std::string>& panes) {
  SplitSightings seen;
  seen.panes = panes.size();
  std::map<split_tabs::SplitTabId, int> split_numbers;
  int window_number = 0;
  for (auto* browser : ProfileWindows(profile)) {
    ++window_number;
    for (auto* tab : *browser->GetTabStripModel()) {
      if (!tab->IsPinned()) continue;
      const std::string identity = TabArchiveIdentity(tab->GetContents());
      for (size_t i = 0; i < panes.size(); ++i) {
        if (panes[i] != identity) continue;
        PaneSighting sighting{i, window_number, -1};
        if (const std::optional<split_tabs::SplitTabId> split = tab->GetSplit(); tab->IsSplit() && split)
          sighting.split = split_numbers.emplace(*split, static_cast<int>(split_numbers.size())).first->second;
        seen.seen.push_back(sighting);
      }
    }
  }
  return seen;
}

// How many of the split views `splits` (the panes of each) a Move had to make are not one native split view in one window now (SplitsNotJoined). MakeTablessPins joins in one window, so a pair with a
// pane that only another window holds stays two pins: the Space is then kept (MayRemoveSourceSpace) with its record.
size_t SplitsNotJoinedNow(Profile* profile, const TablessPins& pins) {
  std::vector<SplitSightings> expected;
  for (const auto& [panes, layout] : pins.splits) expected.push_back(SeenPanes(profile, panes));
  return SplitsNotJoined(expected);
}

// The import's records (`split_nodes`) of the split views among `pins` whose panes ARE one split view now (a pair that is not has its record left as it was: the import still knows it).
std::set<std::string> JoinedSplitNodes(Profile* profile, const TablessPins& pins) {
  std::set<std::string> joined;
  for (size_t i = 0; i < pins.split_ids.size() && i < pins.splits.size(); ++i)
    if (PanesAreOneSplit(SeenPanes(profile, pins.splits[i].first))) joined.insert(pins.split_ids[i]);
  return joined;
}

// Where an open pin that is not in a split view is: its Space and folder.
using PinPlaceOf = std::pair<std::string, std::string>;

// The import's pinned split views of Space `space` that are not one native split view yet and whose panes are all open as plain pins (SplitRecordHeld): what a Move leaves when it moved both tabs but could not
// join them. `one_place` (by id) says whether every pane is in one Space and folder, so that the join can be tried again.
struct HeldSplit {
  std::string id;
  ImportedSplitState split;
  bool one_place = false;
};
std::vector<HeldSplit> UnjoinedSplitsOf(Profile* profile, const base::DictValue& library, std::string_view space) {
  std::vector<HeldSplit> out;
  if (space.empty() || library.empty() || !IsValidImportedLibrary(library)) return out;
  std::map<std::string, PinPlaceOf> plain;
  for (auto* browser : ProfileWindows(profile))
    for (auto* tab : *browser->GetTabStripModel())
      if (tab->IsPinned() && !tab->IsSplit())
        plain.emplace(TabArchiveIdentity(tab->GetContents()), PinPlaceOf(TabSpace(tab->GetContents()), TabFolder(tab->GetContents())));
  std::map<std::string, const base::DictValue*> nodes;
  for (const auto& value : *library.FindList("nodes")) nodes.emplace(*value.GetDict().FindString("id"), &value.GetDict());
  for (auto& [id, split] : ImportedPinnedSplits(library)) {
    const auto node = nodes.find(id);
    if (node == nodes.end()) continue;
    UnjoinedSplit facts;
    facts.record_made = node->second->FindBool("materialized").value_or(false);
    facts.in_space = *node->second->FindString("space_id") == space;
    facts.panes = split.tabs.size();
    std::set<PinPlaceOf> places;
    for (const std::string& pane : split.tabs) {
      if (const auto it = plain.find(pane); it != plain.end()) {
        ++facts.plain_open;
        places.insert(it->second);
      }
    }
    if (SplitRecordHeld(facts)) out.push_back({id, std::move(split), SplitJoinRetried(facts, places.size() == 1)});
  }
  return out;
}

// The pinned split views of the import (by id) that pins made now would join: every pane is among `pending` (imported pins about to be made) or is an open pin not in a split view yet
// (a batch of the materializer made one of the two panes and the other is still queued), and at least one is among `pending`, so that a split view already made is not made again. With `retry_space`, also
// the Space's split views a Move already made both pins of and could not join (UnjoinedSplitsOf): joined again, in the window the Move runs in.
std::vector<std::pair<std::string, ImportedSplitState>> SplitsMadeWith(Profile* profile, const base::DictValue& library, const std::set<std::string>& pending, std::string_view retry_space = {}) {
  std::vector<std::pair<std::string, ImportedSplitState>> out;
  if ((pending.empty() && retry_space.empty()) || library.empty() || !IsValidImportedLibrary(library)) return out;
  std::set<std::string> available = pending;
  for (auto* browser : ProfileWindows(profile))
    for (auto* tab : *browser->GetTabStripModel())
      if (tab->IsPinned() && !tab->IsSplit()) available.insert(TabArchiveIdentity(tab->GetContents()));
  std::set<std::string> retried;
  for (auto& held : UnjoinedSplitsOf(profile, library, retry_space)) {
    if (!held.one_place) continue;
    retried.insert(held.id);
    out.emplace_back(held.id, std::move(held.split));
  }
  for (auto& [id, split] : ImportedPinnedSplits(library)) {
    if (retried.contains(id)) continue;
    bool all = split.tabs.size() >= 2, some = false;
    for (const std::string& pane : split.tabs) {
      all = all && available.contains(pane);
      some = some || pending.contains(pane);
    }
    if (all && some) out.emplace_back(id, std::move(split));
  }
  return out;
}

split_tabs::SplitTabVisualData SplitLayoutOf(const ImportedSplitState& split) {
  return split_tabs::SplitTabVisualData(split.stacked ? split_tabs::SplitTabLayout::kStacked : split_tabs::SplitTabLayout::kSideBySide, split.ratio);
}

// `pins` (imported pins not made yet, in the import's order) as pins to make, with the pinned split views among them (and the open pin of a pair whose other pane is one of them) joined, the
// divider as the import recorded it.
TablessPins PendingAsPins(Profile* profile, const std::vector<ImportedPin>& pins, std::string_view retry_space = {}) {
  TablessPins pending;
  for (const auto& pin : pins) {
    pending.specs.push_back({pin.id, pin.url, pin.title, pin.folder_id, base::UTF8ToUTF16(pin.custom_name), base::UTF8ToUTF16(pin.emoji), true});
    pending.imported.insert(pin.id);
  }
  if (const auto& library = profile->GetPrefs()->GetDict(kImportedLibraryPref); !library.empty() && IsValidImportedLibrary(library)) {
    for (const auto& [id, split] : SplitsMadeWith(profile, library, pending.imported, retry_space)) {
      pending.splits.emplace_back(split.tabs, SplitLayoutOf(split));
      pending.split_nodes.insert(id);
      pending.split_ids.push_back(id);
    }
  }
  return pending;
}

// The imported pins of Space `id` not created yet, ready to be made pins (MakeTablessPins), with the pinned split views among them as split views. `imported` names them all.
// `retry_unjoined`: also the Space's split views whose pins an earlier Move made but could not join (a Move's second try).
TablessPins ImportedPendingAsPins(Profile* profile, std::string_view id, bool retry_unjoined = false) {
  return PendingAsPins(profile, PendingSpacePins(profile, id), retry_unjoined ? id : std::string_view());
}

// Leaves Space `id` in every window of the Profile showing it.
void LeaveSpace(Profile* profile, std::string_view id) {
  const auto& registry = profile->GetPrefs()->GetDict(kWorkspaceRegistryPref);
  if (registry.empty() || !IsValidWorkspaceRegistry(registry)) return;
  // Never a draft: a window that left a Space for one being made would show an ordinary empty Space with no Create a Space panel.
  const std::string other = MainRealSpaceExcept(registry, id);
  if (other.empty()) return;
  for (auto* browser : ProfileWindows(profile))
    if (ActiveSpace(browser) == id) SwitchSpace(browser, other);
}

// ---------------------------------------------------------------- Rename --

class RenameSpaceDelegate : public ui::DialogModelDelegate {
 public:
  RenameSpaceDelegate(BrowserWindowInterface* browser, std::string id)
      : window_(browser->GetWeakPtr()), id_(std::move(id)) {}
  bool Accept() {
    if (!window_ || !CanEditSpaces(window_->GetProfile())) return true;
    auto* prefs = window_->GetProfile()->GetPrefs();
    auto draft = prefs->GetDict(kWorkspaceRegistryPref).Clone();
    if (!RenameSpace(draft, id_, dialog_model()->GetTextfieldByUniqueId(kSpaceNameField)->text())) return false;
    prefs->SetDict(kWorkspaceRegistryPref, std::move(draft));
    RefreshAll();
    return true;
  }

 private:
  Window window_;
  const std::string id_;
};

void ShowRenameSpace(BrowserWindowInterface* browser, std::string id) {
  if (!CanEditSpaces(browser->GetProfile()) || !FindSpace(browser->GetProfile()->GetPrefs(), id)) return;
  auto delegate = std::make_unique<RenameSpaceDelegate>(browser, id);
  auto* ptr = delegate.get();
  auto model = ui::DialogModel::Builder(std::move(delegate))
                   .SetTitle(u"Rename Space")
                   .AddTextfield(kSpaceNameField, u"Name", SpaceName(browser->GetProfile()->GetPrefs(), id),
                                 ui::DialogModelTextfield::Params().SetAccessibleName(u"Space name"))
                   .AddOkButton(base::BindRepeating(&RenameSpaceDelegate::Accept, base::Unretained(ptr)),
                                ui::DialogModel::Button::Params().SetLabel(u"Save"))
                   .AddCancelButton(base::DoNothing())
                   .SetInitiallyFocusedField(kSpaceNameField)
                   .Build();
  constrained_window::ShowBrowserModal(std::move(model), browser->GetWindow()->GetNativeWindow());
}

// ----------------------------------------------------------------- Share --

std::string MarkdownText(std::string text) {
  base::ReplaceChars(text, "[]", "", &text);
  base::ReplaceChars(text, "\n\r", " ", &text);
  return text;
}

// The Space as a Markdown list: folders (nested), pinned tabs, Today tabs.
std::string SpaceMarkdown(BrowserWindowInterface* browser, std::string_view id, size_t* links) {
  *links = 0;
  Profile* profile = browser->GetProfile();
  auto* prefs = profile->GetPrefs();
  std::map<std::string, std::vector<std::pair<std::string, std::string>>> pins;  // folder -> (title, url)
  std::vector<std::pair<std::string, std::string>> today;
  for (auto* window : ProfileWindows(profile)) {
    for (auto* tab : SpaceTabs(window, id)) {
      auto* contents = tab->GetContents();
      GURL url = tab->IsPinned() && SavedURL(contents).is_valid() ? SavedURL(contents) : contents->GetVisibleURL();
      if (!url.SchemeIsHTTPOrHTTPS()) continue;
      std::u16string title = PinName(contents);
      if (title.empty()) title = contents->GetTitle();
      auto entry = std::make_pair(MarkdownText(base::UTF16ToUTF8(title)), DisplaySpec(url));
      if (tab->IsPinned()) pins[TabFolder(contents)].push_back(std::move(entry));
      else today.push_back(std::move(entry));
    }
  }
  for (const auto& pin : PendingSpacePins(profile, id))
    pins[pin.folder_id].emplace_back(MarkdownText(pin.custom_name.empty() ? pin.title : pin.custom_name), pin.url);
  std::string out = "## " + MarkdownText(base::UTF16ToUTF8(SpaceName(prefs, id))) + "\n\n";
  auto link = [&](const std::pair<std::string, std::string>& entry, size_t depth) {
    out += std::string(depth * 2, ' ') + "- [" + (entry.first.empty() ? entry.second : entry.first) + "](" +
           entry.second + ")\n";
    ++*links;
  };
  const auto children = IndexSidebarFolderChildren(prefs->GetDict(kSidebarFoldersPref), id);
  std::function<void(const std::string&, size_t)> folder = [&](const std::string& parent, size_t depth) {
    if (depth > kMaxSidebarFolderDepth) return;
    if (const auto it = children.find(parent); it != children.end()) {
      for (const auto* record : it->second) {
        out += std::string(depth * 2, ' ') + "- **" + MarkdownText(*record->FindString("name")) + "**\n";
        folder(*record->FindString("id"), depth + 1);
      }
    }
    if (const auto it = pins.find(parent); it != pins.end())
      for (const auto& entry : it->second) link(entry, depth);
  };
  folder("", 0);
  if (!today.empty()) {
    if (!out.ends_with("\n\n")) out += "\n";
    out += "### Today\n\n";
    for (const auto& entry : today) link(entry, 0);
  }
  return out;
}

void ShowShareSpace(BrowserWindowInterface* browser, std::string id) {
  if (!FindSpace(browser->GetProfile()->GetPrefs(), id)) return;
  size_t links = 0;
  std::string text = SpaceMarkdown(browser, id, &links);
  const std::u16string name = SpaceName(browser->GetProfile()->GetPrefs(), id);
  auto model =
      ui::DialogModel::Builder()
          .SetTitle(u"Share “" + name + u"”")
          .AddParagraph(ui::DialogModelLabel(
              u"Copy this Space's folders and " + base::NumberToString16(links) +
              u" links as a Markdown list to paste anywhere. Nothing is uploaded; people you share it "
              u"with open the links in their own browser."))
          .AddOkButton(base::BindOnce(
                           [](std::string text, bool off_the_record) {
                             ui::ScopedClipboardWriter writer(ui::ClipboardBuffer::kCopyPaste);
                             if (off_the_record) writer.MarkAsOffTheRecord();
                             writer.WriteText(base::UTF8ToUTF16(text));
                           },
                           std::move(text), browser->GetProfile()->IsOffTheRecord()),
                       ui::DialogModel::Button::Params().SetLabel(u"Copy Links"))
          .AddCancelButton(base::DoNothing())
          .Build();
  constrained_window::ShowBrowserModal(std::move(model), browser->GetWindow()->GetNativeWindow());
}

// ---------------------------------------------------------------- Delete --

// The Profile's Spaces that are not a draft (a Space still being made, which the person has not created yet).
size_t NonDraftSpaceCount(PrefService* prefs) { return RealSpaceCount(prefs->GetDict(kWorkspaceRegistryPref)); }

// What the Profile's Spaces are now, read at the moment a deletion is made (not when a dialog opened): every delete path checks the real
// Spaces again, so a draft made or cancelled since cannot leave a Profile with only a draft.
std::vector<MoveSpaceOption> SpaceChoices(PrefService* prefs) {
  std::vector<MoveSpaceOption> out;
  const auto& registry = prefs->GetDict(kWorkspaceRegistryPref);
  if (registry.empty() || !IsValidWorkspaceRegistry(registry)) return out;
  for (const auto& value : *registry.FindList("spaces"))
    out.push_back({*value.GetDict().FindString("id"), value.GetDict().FindBool(kSpaceDraftKey).value_or(false)});
  return out;
}

// The other Profiles' places in the footer row, in its order (one entry each; their paths in `paths`, in the same order): what Delete Space may go to when it deletes a Profile's last Space. A Profile
// being deleted is not one. A Profile that is not loaded, or has no Space ("Not used"), shows no Space of its own in the row, and is no place the pages can go (SpacesElsewhere counts only Spaces the row shows).
std::vector<OtherProfileSpaces> OtherProfilesSpaces(const base::FilePath& own, std::vector<base::FilePath>* paths = nullptr) {
  std::vector<OtherProfileSpaces> out;
  std::vector<base::FilePath> places;
  for (const SpaceRowEntry& entry : CurrentSpaceRow()) {
    if (entry.profile == own || IsProfileBeingDeleted(entry.profile) || IsProfileDirectoryMarkedForDeletion(entry.profile)) continue;
    const auto it = std::find(places.begin(), places.end(), entry.profile);
    const size_t index = static_cast<size_t>(it - places.begin());
    if (it == places.end()) {
      places.push_back(entry.profile);
      out.push_back({SpaceRowProfileName(entry.profile), std::string(), 0});
    }
    if (entry.space.empty()) continue;
    if (out[index].first_space.empty()) out[index].first_space = entry.space;
    ++out[index].spaces;
  }
  if (paths) *paths = std::move(places);
  return out;
}

// What Delete Space does for `space` of `profile` now (crescent/space_delete_policy.h).
DeleteKind DeleteKindFor(Profile* profile) {
  const auto& registry = profile->GetPrefs()->GetDict(kWorkspaceRegistryPref);
  const size_t real = NonDraftSpaceCount(profile->GetPrefs());
  const size_t all = registry.empty() || !IsValidWorkspaceRegistry(registry) ? 0 : registry.FindList("spaces")->size();
  return DeleteKindOf(real, SpacesElsewhere(OtherProfilesSpaces(profile->GetPath())), all > real ? all - real : 0);
}

void DeleteSpace(Window window, std::string id, std::string keep_in, removals::Why why, bool only_if_empty);
// `unchanged`: sync's deletion (a Space another computer deleted): looked at again right before the Space goes, after the window has moved; false keeps the Space.
void DeleteLastSpace(Window window, std::string id, removals::Why why, bool only_if_empty, base::RepeatingCallback<bool()> unchanged = base::RepeatingCallback<bool()>());

// Whether every page of the Space can go into the Archive from `window` (space_delete_policy.h: SyncMayDeleteSpace).
bool SyncMayDeleteNow(BrowserWindowInterface* window, Profile* profile, const std::string& id) {
  std::vector<base::WeakPtr<content::WebContents>> pages;
  for (auto* browser : ProfileWindows(profile))
    for (auto* tab : SpaceTabs(browser, id)) pages.push_back(tab->GetContents()->GetWeakPtr());
  return SyncMayDeleteSpace(ArchiveIsUsable(window), TabsNotArchivable(pages));
}

// What the person is told when a Space is not deleted.
void NoteSpaceKept(BrowserWindowInterface* window, const std::u16string& text) {
  if (!window || !window->GetWindow()) return;
  ShowProfileNote(window->GetWindow()->GetNativeWindow(), u"The Space was not deleted", text);
}

// Whether the Profile's registry and folders, as they are now, can lose `id` as its last Space (the registry then becomes empty): the exact change the deletion makes, tried on copies. A Space being made in another window
// keeps the registry from becoming empty.
bool LastSpaceCanGo(PrefService* prefs, const std::string& id) {
  auto registry = prefs->GetDict(kWorkspaceRegistryPref).Clone();
  auto folders = prefs->GetDict(kSidebarFoldersPref).Clone();
  return RemoveLastSpace(registry, folders, id);
}
const char16_t kLastSpaceDraftNote[] = u"A new Space is being made in another window of this Profile. Finish or cancel it first. Nothing was changed.";

// When the Space deletion that waits for a window to change Profile was started (0: none): ONE Space deletion at a time across the app (MayStartDeletion), so that two of them never take both Spaces that were left.
int64_t g_last_deletion_started_ms = 0;
uint64_t g_last_deletion_token = 0;  // the latest deletion that waits for a hand-off (OwnsDeletionGuard)
bool AnotherDeletionRunning() { return DeletionRunning(g_last_deletion_started_ms, base::Time::Now().InMillisecondsSinceUnixEpoch()); }

// Delete Space from the menu or the dialog: a Profile's last Space goes the same ordinary way every Space does, after the window is handed to a Space of another Profile (DeleteLastSpace). A second deletion while one is waiting for
// its window is refused with a note. A Space another computer deleted never comes here (sync refuses a Profile's last Space).
void DeleteSpaceChosen(Window window, std::string id) {
  if (!window) return;
  if (!MayStartDeletion(AnotherDeletionRunning())) {
    NoteSpaceKept(window.get(), kDeleteBusyNote);
    return;
  }
  if (IsLastRealSpace(SpaceChoices(window->GetProfile()->GetPrefs()), id)) DeleteLastSpace(window, std::move(id), removals::Why::kPersonDeleted, /*only_if_empty=*/false);
  else DeleteSpace(window, std::move(id), std::string(), removals::Why::kPersonDeleted, /*only_if_empty=*/false);
}

// The ordinary Delete Space, for every Space a Profile has: its pages close into the Archive of the SAME Profile, under `keep_in` or the main Space. `last`: the Profile's only Space, deleted after the window moved to another
// Profile (DeleteLastSpace): no Space of the Profile is left to hold the Archive, so the pages stay in it under the id of the Space that went (the Profile's own Archived Tabs do not list them, the Library lists them under "From
// <Profile>" while it has no Spaces, and the Archive follows the Profile's next first Space: GiveProfileItsFirstSpace), and the Profile is left with an empty registry (RemoveLastSpace) and kProfileSpacesRemovedPref, which
// sync reads. Nothing is copied between Profiles.
void DeleteSpaceOf(Window window, std::string id, std::string keep_in, bool last, removals::Why why, bool only_if_empty) {
  if (!window || !CanEditSpaces(window->GetProfile())) return;
  Profile* profile = window->GetProfile();
  auto* prefs = profile->GetPrefs();
  if (!FindSpace(prefs, id)) return;
  // (A move of it that is being settled would take the other copy away on the word of this one.)
  if (SpaceMoveUnderWay(SpaceRowProfileName(profile->GetPath()), id)) return NoteSpaceKept(window.get(), UnsettledMoveNote());
  if (last ? (!IsLastRealSpace(SpaceChoices(prefs), id) || !LastSpaceCanGo(prefs, id)) : !CanCommitDeletion(SpaceChoices(prefs), id)) return;
  // Its pages go to the Archive under the Profile's main Space, always (owner decision 2026-12-06; the person may instead choose to move them to another Space, DeleteSpaceMoving, owner 2026-12-12): never closed with nothing kept. A window that cannot use the Archive does not delete the
  // Space (sync tries another window of the Profile; with none, the Space stays and its pages with it).
  // (Sync names the Space: the main one once the pull is applied, whose new order is made after this removal.)
  const std::string into = last ? id : DeleteDestination(prefs->GetDict(kWorkspaceRegistryPref), id, keep_in);  // never a draft, whoever supplied keep_in
  if (into.empty() || !CanUseArchive(window.get())) return;
  // A marked deletion of a Space that has to be empty: looked at again here, by the enumeration the closing below uses, before anything is changed, closed or archived. A pin is never archived by it.
  if (only_if_empty && SpaceHoldsSharedContent(profile, id)) return;
  for (auto* browser : ProfileWindows(profile)) CancelSpaceIconSlide(browser);
  LeaveSpace(profile, id);
  if (!window) return;
  const base::WeakPtr<Profile> profile_weak = profile->GetWeakPtr();
  // Its closed tabs stay findable in the Archive, under the main Space, as do the pages the Archive already held of it (crescent/workspace_commands.h).
  std::vector<base::WeakPtr<content::WebContents>> closing;
  for (auto* browser : ProfileWindows(profile))
    for (auto* tab : SpaceTabs(browser, id)) closing.push_back(tab->GetContents()->GetWeakPtr());
  // Pins no window holds (a closed window's, an imported split view never opened) are made into pins and go with the others, rather than being forgotten with the Space. Their import records are
  // retired first, so that the Archive's pages of the Space never list them a second time.
  const TablessPins tabless = CollectTablessPins(profile, id, {}, PendingSpacePins(profile, id));
  if (!tabless.imported.empty()) {
    auto library = prefs->GetDict(kImportedLibraryPref).Clone();
    if (TombstoneImportedNodes(library, tabless.imported)) SetImportedLibrary(prefs, std::move(library), why);  // (each imported page not opened yet has its own marker, as each pin does)
  }
  for (auto& contents : MakeTablessPins(window.get(), tabless, id)) closing.push_back(std::move(contents));
  CloseTabs(CloseTabsIntoArchive(window.get(), closing, into, why), why);
  // (Closing the last tab of the last window may let the Profile go: nothing below touches it unless it is still there.)
  if (!profile_weak) return;
  // The import forgets a page only once the Archive holds it (as Delete Folder does): any other stays with the import.
  const std::set<std::string> unarchived = MoveArchiveOfSpace(profile, id, into);
  auto registry = prefs->GetDict(kWorkspaceRegistryPref).Clone();
  auto folders = prefs->GetDict(kSidebarFoldersPref).Clone();
  if (!(last ? RemoveLastSpace(registry, folders, id) : RemoveSpace(registry, folders, id))) return;
  if (!folders.empty() || !prefs->GetDict(kSidebarFoldersPref).empty())
    SetSidebarFolders(prefs, std::move(folders), why);
  if (last) {
    // Before the registry goes empty, so that no look of sync sees it empty without the mark.
    prefs->SetString(kProfileRemovedSpacePref, id);
    // The note that sync sends as the person's deletion of this Space: only when the person made it. A Space another computer deleted is not told again, or a later restore of it would be deleted a second time.
    if (removals::WritesMarker(why)) prefs->SetString(kProfileTrashedSpacePref, AddTrashedSpace(prefs->GetString(kProfileTrashedSpacePref), id));
    prefs->SetBoolean(kProfileSpacesRemovedPref, true);
  }
  SetSpaceRegistry(prefs, std::move(registry), why);
  RetireImportedSpace(profile, id, unarchived, why);
  ForgetRetainedPins(profile, id, {}, why);
  RefreshAll();
}
void DeleteSpace(Window window, std::string id, std::string keep_in, removals::Why why, bool only_if_empty) { DeleteSpaceOf(std::move(window), std::move(id), std::move(keep_in), /*last=*/false, why, only_if_empty); }

// What the deletion of a Profile's last Space remembers while its window moves to another Profile.
struct LastDeletion {
  base::WeakPtr<Profile> source;
  base::WeakPtr<BrowserWindowInterface> window;  // the window that left (hidden, not closed)
  base::WeakPtr<BrowserWindowInterface> shown;   // the window that took over, in another Profile
  std::string id;
  uint64_t token = 0;                            // OwnsDeletionGuard
  std::string destination_space;                 // the Space of the other Profile the window was handed to
  std::vector<MoveSpaceOption> spaces_at_start;  // the Profile's Spaces when the deletion was chosen
  base::RepeatingCallback<bool()> unchanged;     // sync's deletion: still what sync planned
  removals::Why why = removals::Why::kPersonDeleted;  // whose deletion it is: it goes along with the deferred work
  bool only_if_empty = false;                         // a marked deletion that has to find the Space empty: also with the deferred work
};

// The deletion itself, from a window of the Profile that nobody sees: the ordinary Delete Space, then the Profile's windows, which hold nothing now, are closed.
void DeleteLastSpaceFrom(BrowserWindowInterface* from, const std::string& id, BrowserWindowInterface* notice, removals::Why why, bool only_if_empty) {
  const base::WeakPtr<Profile> source = from->GetProfile()->GetWeakPtr();
  DeleteSpaceOf(from->GetWeakPtr(), id, std::string(), /*last=*/true, why, only_if_empty);
  if (!source) return;
  if (FindSpace(source->GetPrefs(), id)) {
    NoteSpaceKept(notice, u"The Space is still there: some of what it had could not be moved. Nothing more was changed.");
    return;
  }
  // The Space is gone and its pages are in the Archive: the Profile's windows hold nothing now. They are closed, not kept hidden, so that opening the Profile again makes a new window (and with it the Profile's first Space), and sync
  // does not read a Profile with a window as covered.
  std::vector<base::WeakPtr<BrowserWindowInterface>> leftovers;
  // Every normal window of the Profile: ProfileWindows lists only windows that can show Spaces, and with its registry empty this Profile's can't.
  for (auto* browser : GetAllBrowserWindowInterfaces())
    if (browser->GetProfile() == source.get() && browser->GetType() == BrowserWindowInterface::TYPE_NORMAL)
      leftovers.push_back(browser->GetWeakPtr());
  for (auto& leftover : leftovers)
    if (leftover) leftover->GetWindow()->Close();
}

// The second half, once the window has moved (the old one is hidden) or the move was dropped: everything is looked at again, and anything that changed since the Space was chosen keeps everything as it was (MayFinishLastDeletion).
// Then it is the ordinary deletion of the Space, from the old window (DeleteSpaceOf).
void FinishLastSpaceDeletion(std::shared_ptr<LastDeletion> deletion) {
  const bool latest = OwnsDeletionGuard(g_last_deletion_token, deletion->token);
  if (latest) g_last_deletion_started_ms = 0;
  Profile* source = deletion->source.get();
  BrowserWindowInterface* shown = deletion->shown.get();
  BrowserWindowInterface* notice = shown ? shown : deletion->window.get();
  if (!source) return;
  if (!latest) {  // a newer deletion has started since this one expired: it is not this one's to go on with
    NoteSpaceKept(notice, kDeleteBusyNote);
    return;
  }
  const bool left = shown && shown->GetProfile() != source;
  if (!left) {
    NoteSpaceKept(notice, u"Nothing was changed. The window could not move to another Profile.");
    return;
  }
  // The outcome, not the request: the old window must be hidden (or gone) and the other Profile's window on screen with its Space (the hand-off also ends when it was dropped).
  BrowserWindowInterface* old_window = deletion->window.get();
  if (!HandOffTookEffect(!old_window || IsHiddenByHandOff(old_window), shown->GetWindow()->IsVisible(), ActiveSpace(shown) == deletion->destination_space)) {
    NoteSpaceKept(notice, kHandOffDidNotHappenNote);
    return;
  }
  const base::DictValue* destination = FindSpace(shown->GetProfile()->GetPrefs(), deletion->destination_space);
  const bool destination_real = destination && !destination->FindBool(kSpaceDraftKey).value_or(false);
  if (!MayFinishLastDeletion(deletion->spaces_at_start, SpaceChoices(source->GetPrefs()), deletion->id, left, destination_real, SpacesElsewhere(OtherProfilesSpaces(source->GetPath())))) {
    NoteSpaceKept(notice, kLastSpaceChangedNote);
    return;
  }
  // A window of the Profile to delete it from: the one that left, or another it still has.
  BrowserWindowInterface* from = deletion->window.get();
  if (!from || from->GetProfile() != source) {
    const auto windows = ProfileWindows(source);
    from = windows.empty() ? nullptr : windows.front();
  }
  if (!from || !CanUseArchive(from)) {
    NoteSpaceKept(notice, u"Nothing was changed. The Archive isn't available in a window of this Profile. Open the Profile and try again.");
    return;
  }
  // A deletion sync asked for is looked at again, as a fresh plan would: a pin or folder made in the Space while the window moved (one the Hub has never seen) keeps it, and so does a page the Archive could not hold.
  if (deletion->unchanged && (!deletion->unchanged.Run() || !SyncMayDeleteNow(from, source, deletion->id))) {
    NoteSpaceKept(notice, kLastSpaceChangedNote);
    return;
  }
  DeleteLastSpaceFrom(from, deletion->id, notice, deletion->why, deletion->only_if_empty);
}

// Delete Space for a Profile's last Space (owner decision 2026-12-13, as Arc): the Profile is kept with no Spaces ("Not used" in Settings) and the Space's pages go to the Archive of the SAME Profile, where the Library's Archived
// Tabs lists them (under "From <Profile>") and brings them back into the Space the window shows. It needs another Profile on this computer that shows a real Space: the window goes to it first (the hand-off a click on that Space's icon
// makes), and when the old window is hidden the Space is deleted by the ordinary Delete Space. Nothing is copied from one Profile to another.
void DeleteLastSpace(Window window, std::string id, removals::Why why, bool only_if_empty, base::RepeatingCallback<bool()> unchanged) {
  if (!window || !CanEditSpaces(window->GetProfile()) || !CanUseArchive(window.get())) return;
  if (!MayStartDeletion(AnotherDeletionRunning())) {
    NoteSpaceKept(window.get(), kDeleteBusyNote);
    return;
  }
  Profile* profile = window->GetProfile();
  auto* prefs = profile->GetPrefs();
  const auto spaces = SpaceChoices(prefs);
  std::vector<base::FilePath> paths;
  const std::vector<OtherProfileSpaces> others = OtherProfilesSpaces(profile->GetPath(), &paths);
  if (!FindSpace(prefs, id)) return;
  if (SpaceMoveUnderWay(SpaceRowProfileName(profile->GetPath()), id)) return NoteSpaceKept(window.get(), UnsettledMoveNote());  // (before the window is handed away)
  switch (LastDeletionBlock(spaces, id, SpacesElsewhere(others))) {
    case LastBlock::kNone: break;
    case LastBlock::kDraftOpen: NoteSpaceKept(window.get(), kLastSpaceDraftNote); return;
    default: return;
  }
  const std::optional<size_t> to = LastSpaceDestination(others);
  if (!to || !LastSpaceCanGo(prefs, id)) return;
  // Sync, for a Profile none of whose windows is on screen (one never opened here, or one left for another Profile): there is no window to move. A hand-off would put another Profile's window in front of the person for a
  // deletion made on another computer, so the Space goes where it is.
  if (const auto windows = ProfileWindows(profile); unchanged && std::ranges::all_of(windows, &IsHiddenByHandOff)) {
    if (unchanged.Run()) DeleteLastSpaceFrom(window.get(), id, /*notice=*/nullptr, why, only_if_empty);
    return;
  }
  auto deletion = std::make_shared<LastDeletion>();
  deletion->source = profile->GetWeakPtr();
  deletion->window = window->GetWeakPtr();
  deletion->id = id;
  deletion->token = ++g_last_deletion_token;
  deletion->destination_space = others[*to].first_space;
  deletion->spaces_at_start = spaces;
  deletion->unchanged = std::move(unchanged);
  deletion->why = why;
  deletion->only_if_empty = only_if_empty;
  g_last_deletion_started_ms = base::Time::Now().InMillisecondsSinceUnixEpoch();
  HandOffToProfileSettled(window.get(), paths[*to], others[*to].first_space,
                          base::BindOnce([](std::shared_ptr<LastDeletion> held, BrowserWindowInterface* target) {
                            if (target) held->shown = target->GetWeakPtr();
                          }, deletion),
                          base::BindOnce(&FinishLastSpaceDeletion, deletion));
}

SpaceHoldings HoldingsOf(Profile* profile, std::string_view id);
bool SpaceHoldsSharedContentImpl(Profile* profile, const std::string& space_id) {
  const auto& folders = profile->GetPrefs()->GetDict(kSidebarFoldersPref);
  if (!folders.empty() && !IsValidSidebarFolders(folders, profile->GetPrefs()->GetDict(kWorkspaceRegistryPref))) return true;  // (cannot be read: not empty)
  const auto& library = profile->GetPrefs()->GetDict(kImportedLibraryPref);
  if (!library.empty() && !IsValidImportedLibrary(library)) return true;
  if (const base::ListValue* records = folders.FindList("folders"))
    for (const base::Value& value : *records)
      if (const std::string* space = value.GetDict().FindString("space_id"); space && *space == space_id) return true;  // (a folder, empty or not)
  return SpaceHasPins(HoldingsOf(profile, space_id));
}

// What the Space holds that a deletion would take besides its Today tabs: its pins (open ones, ones no tab holds, imported ones
// never opened) and the folders they are in (crescent/space_delete_policy.h).
SpaceHoldings HoldingsOf(Profile* profile, std::string_view id) {
  SpaceHoldings out;
  std::set<std::string> folders;
  for (auto* browser : ProfileWindows(profile)) {
    for (auto* tab : SpaceTabs(browser, id)) {
      if (!tab->IsPinned()) continue;
      ++out.pinned_tabs;
      if (const std::string folder = TabFolder(tab->GetContents()); !folder.empty()) folders.insert(folder);
    }
  }
  for (const SpaceTabSpec& spec : CollectTablessPins(profile, id, {}, {}).specs) {
    ++out.tabless_pins;
    if (!spec.folder.empty()) folders.insert(spec.folder);
  }
  for (const ImportedPin& pin : PendingSpacePins(profile, id)) {
    ++out.tabless_pins;
    if (!pin.folder_id.empty()) folders.insert(pin.folder_id);
  }
  // An imported split view of the Space that is not one native split view yet (a Move moved both tabs and could not join them) is still held by the Space, though no pin is: the Space is not empty, and Delete asks.
  if (const auto& library = profile->GetPrefs()->GetDict(kImportedLibraryPref); !library.empty())
    out.unjoined_splits = UnjoinedSplitsOf(profile, library, id).size();
  out.folders_with_pins = folders.size();
  return out;
}

// Delete Space with "Move its tabs and folders to <Space>" (owner decision 2026-12-12): what the Space holds goes to `target`, a Space of
// the same Profile: the folders (names, nesting, order), the pins in them, the loose pins, the Today tabs, the split views (their
// panes stay side by side, in their order), and what the Archive holds of the Space. Each tab keeps its identity and only its Space changes,
// as Move to Space does (SetTabSpace; the person's own change, so that sync records a move and not a deletion and a creation). Then the empty
// Space is removed. Where its pages sit among the target's own is where they were in the window's tab list. Imported pages never opened and
// pins no tab holds become pins first, so that they move too (as Export into Folder does); the imported pages that stay pages (a Today split
// view) follow the Space as they are (MoveImportedSpaceNodes).
//
// The folders get new ids in the target (MoveSpaceFoldersInto says why): another computer or a phone cannot move a folder to another Space under
// its id, but it can make a folder, move the pins into it and remove the old one. A pin keeps when it joined its folder (the "Oldest added first"
// and "Newest" orders of a folder), which setting a folder would otherwise reset to now.
void DeleteSpaceMoving(Window window, std::string id, std::string target) {
  if (!window || !CanEditSpaces(window->GetProfile())) return;
  if (!MayStartDeletion(AnotherDeletionRunning())) {
    NoteSpaceKept(window.get(), kDeleteBusyNote);
    return;
  }
  Profile* profile = window->GetProfile();
  auto* prefs = profile->GetPrefs();
  // Checked as the move is made, not as the dialog was shown: the target must still be a real Space of the Profile and the Space must still be
  // one that may go (a draft opened or cancelled since is not a Space that stays).
  const std::vector<MoveSpaceOption> spaces = SpaceChoices(prefs);
  if (id == target || !FindSpace(prefs, id) || !CanCommitDeletion(spaces, id)) return;
  // (Also one whose move waits for the next start: folders made in a copy that start takes away would go with it, and so would their pins' places.)
  const std::string row = SpaceRowProfileName(profile->GetPath());
  if (SpaceMovesNow(row, id) || SpaceMovesNow(row, target)) return NoteSpaceKept(window.get(), UnsettledMoveNote());
  if (const auto targets = MoveTargets(spaces, id); std::ranges::find(targets, target) == targets.end()) return;
  if (ImportedPinsBeingMade(profile)) {
    ShowProfileNote(window->GetWindow() ? window->GetWindow()->GetNativeWindow() : gfx::NativeWindow(), u"The Space was not deleted", kMoveRefusedImportRunning);
    return;
  }
  // (A Move's second try joins again the split views an earlier Move made both pins of and could not join: UnjoinedSplitsOf.)
  TablessPins pending = ImportedPendingAsPins(profile, id, /*retry_unjoined=*/true);
  const std::set<std::string> created = pending.imported;
  const TablessPins retained = CollectTablessPins(profile, id, {}, {});
  auto registry = prefs->GetDict(kWorkspaceRegistryPref).Clone();
  auto folders = prefs->GetDict(kSidebarFoldersPref).Clone();
  const std::set<std::string> source_folders = [&] {
    std::set<std::string> out;
    if (const auto* records = folders.FindList("folders"))
      for (const auto& value : *records)
        if (*value.GetDict().FindString("space_id") == id) out.insert(*value.GetDict().FindString("id"));
    return out;
  }();
  // The pins made now are native; so are the folders and the split views made with them (their records of the import follow them as retired).
  std::set<std::string> native = created;
  native.insert(pending.split_nodes.begin(), pending.split_nodes.end());
  native.insert(source_folders.begin(), source_folders.end());
  // The import's records must be able to follow the Space before anything changes: the Space is the person's only copy of where its unopened pages are, so a move that cannot be made whole
  // is not begun, and the Space stays as it is.
  {
    auto library = prefs->GetDict(kImportedLibraryPref).Clone();
    // The library is checked first: one that is stored but not valid (no node list, nodes that do not fit) is not moved through, whatever the checks after it would say.
    const bool refuse = !library.empty() && (!IsValidImportedLibrary(library) ||
                                             (MarkImportedMaterialized(library, native), MoveImportedSpaceNodes(library, id, target, prefs->GetDict(kWorkspaceRegistryPref)) == ImportedMove::kInvalid));
    if (refuse) {
      ShowProfileNote(window->GetWindow() ? window->GetWindow()->GetNativeWindow() : gfx::NativeWindow(), u"The Space was not deleted",
                      u"Its imported pages could not be moved, so nothing was changed.");
      return;
    }
  }
  const base::DictValue original_folders = folders.Clone();
  const auto renamed = MoveSpaceFoldersInto(registry, folders, id, target);
  if (!renamed) {
    ShowProfileNote(window->GetWindow() ? window->GetWindow()->GetNativeWindow() : gfx::NativeWindow(), u"The Space was not deleted",
                    u"Its folders could not be moved, so nothing was changed.");
    return;
  }
  for (auto* browser : ProfileWindows(profile)) CancelSpaceIconSlide(browser);
  MakeTablessPins(window.get(), retained, id);
  MakeTablessPins(window.get(), pending, id);
  {
    // Only the pins that really are tabs now, and the split views that really were joined, are marked as made (the others' records stay pending with the import: still listed, made by a retry, and moved on or
    // retired with the Space's other records when it goes).
    const std::set<std::string> open = OpenIdentities(profile);
    std::set<std::string> made = ImportedPinsToMarkMade(created, open);
    made.insert(source_folders.begin(), source_folders.end());
    const std::set<std::string> joined = JoinedSplitNodes(profile, pending);
    made.insert(joined.begin(), joined.end());
    auto library = prefs->GetDict(kImportedLibraryPref).Clone();
    if (MarkImportedMaterialized(library, made)) prefs->SetDict(kImportedLibraryPref, std::move(library));
  }
  // Delete Space -> Move is a sequence of the app's ordinary operations, in this order (MoveSpaceStep): the pending imported pins are made native (above); each folder is made as an ordinary new folder in the target
  // (the old one stays until the end); each pin and split view is moved into its new folder or the target's top level, as Move to Space does; Today tabs are moved the same way; then the old folders and the
  // Space are removed, and only if every move was made. What other computers and phones make of that sequence is what they make of the same operations done by hand (the PR's "Other devices").
  std::vector<MoveSpaceStep> done = {MoveSpaceStep::kMakePending};
  {
    // The new folders exist before any pin goes into one. (The old ones are still there, so the Space is whole if a move fails; a Profile too close to the folder limit for both skips this and
    // writes the folders once, at the end.)
    auto staged = FoldersWithOriginalsOf(folders, original_folders, id);
    if (IsValidSidebarFolders(staged, prefs->GetDict(kWorkspaceRegistryPref))) {
      prefs->SetDict(kSidebarFoldersPref, std::move(staged));
      done.push_back(MoveSpaceStep::kCreateFolders);
    }
  }
  size_t not_moved = 0;
  for (auto* browser : ProfileWindows(profile)) {
    for (auto* tab : SpaceTabs(browser, id)) {
      content::WebContents* contents = tab->GetContents();
      // A pin keeps the folder it was in (under the folder's new id) and when it joined it; SetTabSpace forgets both, so they are read first.
      const PinFields before = GetPinFields(contents);
      SetTabSpace(contents, target);
      if (tab->IsPinned()) {
        const auto folder = renamed->find(before.folder);
        SetTabFolder(contents, folder != renamed->end() ? folder->second : before.folder);
        PinFields now = GetPinFields(contents);
        now.added_ms = before.added_ms;
        ApplyPinFields(contents, now);
      }
      if (TabSpace(contents) != target || (tab->IsPinned() && TabFolder(contents) != (renamed->contains(before.folder) ? renamed->at(before.folder) : before.folder))) ++not_moved;
    }
  }
  done.push_back(MoveSpaceStep::kMovePins);
  done.push_back(MoveSpaceStep::kMoveToday);
  // Pins and split views made from the Profile's kept records and the import's pending pages must be tabs now, in a window; one that is not (no window took it) is a move that was not made.
  {
    const std::set<std::string> open = OpenIdentities(profile);
    for (const SpaceTabSpec& spec : retained.specs) not_moved += open.contains(spec.identity) ? 0 : 1;
    for (const SpaceTabSpec& spec : pending.specs) not_moved += open.contains(spec.identity) ? 0 : 1;
    // A split view that could not be rebuilt as one native split (a pane another window holds) is a move not made, though both of its pages are open.
    not_moved += SplitsNotJoinedNow(profile, retained) + SplitsNotJoinedNow(profile, pending);
  }
  for (auto* browser : ProfileWindows(profile)) not_moved += SpaceTabs(browser, id).size();
  if (!MayRemoveSourceSpace(not_moved)) {
    // Never delete the Space unless every move was made: it stays, with whatever did not move, and the folders made so far stay in the target (nothing is lost).
    ShowProfileNote(window->GetWindow() ? window->GetWindow()->GetNativeWindow() : gfx::NativeWindow(), u"The Space was not deleted",
                    u"Some of its tabs could not be moved, so the Space was kept with what is left in it.");
    RefreshAll();
    return;
  }
  std::vector<BrowserWindowInterface*> showing;
  for (auto* browser : ProfileWindows(profile))
    if (ActiveSpace(browser) == id) showing.push_back(browser);
  // The old folders go, then the Space (the registry is written last).
  SetSidebarFolders(prefs, std::move(folders), removals::Why::kPersonDeleted);  // (every old folder id gets a marker: the folders are made again under new ids)
  done.push_back(MoveSpaceStep::kRemoveFolders);
  SetSpaceRegistry(prefs, std::move(registry), removals::Why::kPersonDeleted);
  done.push_back(MoveSpaceStep::kRemoveSpace);
  DCHECK(MoveSpaceStepsInOrder(done));
  MoveArchiveOfSpace(profile, id, target, /*take_unopened=*/false);
  {
    auto library = prefs->GetDict(kImportedLibraryPref).Clone();
    // (Checked whole before the move began: a result that is not valid is not written, and the records stay as they were.)
    if (MoveImportedSpaceNodes(library, id, target, prefs->GetDict(kWorkspaceRegistryPref)) == ImportedMove::kMoved)
      prefs->SetDict(kImportedLibraryPref, std::move(library));
  }
  for (auto* browser : showing) SwitchSpace(browser, target);
  RefreshAll();
}

// The deletion the dialog (or, for a Space with no pins, the menu) asked for. What it asked for is checked again against the Profile as it is
// now: a target that has gone stops the deletion with a note (never the Archive in its place), and a Space that may no longer go is not deleted.
void DeleteSpaceAsked(Window window, std::string id, DeleteAsk ask) {
  if (!window) return;
  const auto spaces = SpaceChoices(window->GetProfile()->GetPrefs());
  ask = ConfirmedDeletion(ask.mode, ask.move_to, spaces, id);
  // (Said before the Space's own check: with two real Spaces, the one chosen going leaves this the last, and that is no reason to say nothing.)
  if (!ShouldTellTargetGone(ask, spaces, id) && !CanCommitDeletion(spaces, id) &&
      !CanCommitLastDeletion(spaces, id, SpacesElsewhere(OtherProfilesSpaces(window->GetProfile()->GetPath())))) {
    return;
  }
  if (ask.target_gone) {
    // The Space chosen to move to has gone since the dialog opened: nothing is archived in its place (the person chose to keep these pages in the Profile's Spaces, not to archive them).
    ShowProfileNote(window->GetWindow() ? window->GetWindow()->GetNativeWindow() : gfx::NativeWindow(), u"The Space was not deleted",
                    u"The Space you chose to move its tabs and folders to is not there any more. Nothing was changed; delete it again to choose another.");
    return;
  }
  if (ask.mode == DeleteMode::kMove) DeleteSpaceMoving(window, std::move(id), std::move(ask.move_to));
  else DeleteSpaceChosen(window, std::move(id));
}

// The dialog: Crescent's moon, the title, one line, the choice (move to a Space of the Profile, or archive: the default), Cancel and Delete.
class DeleteSpaceView : public views::View, public ui::SimpleMenuModel::Delegate {
  METADATA_HEADER(DeleteSpaceView, views::View)

 public:
  DeleteSpaceView(Window window, std::string id, std::u16string name, std::vector<MoveSpaceOption> spaces,
                  std::vector<std::u16string> labels, std::vector<std::u16string> names, bool import_running)
      : window_(std::move(window)), id_(std::move(id)), spaces_(std::move(spaces)), import_running_(import_running), menu_(this) {
    const std::vector<std::string> targets = MoveTargets(spaces_, id_);
    for (size_t i = 0; i < targets.size(); ++i) {
      target_ids_.push_back(targets[i]);
      target_labels_.push_back(labels[i]);
      target_names_.push_back(names[i]);
    }
    const auto tokens = CurrentThemeTokens(window_->GetProfile());
    // Arc's room around the text: the dialog gives its contents no margin of its own.
    auto* layout = SetLayoutManager(
        std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kVertical, gfx::Insets::TLBR(kPadding, kPadding, 8, kPadding), 10));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kStretch);
    auto* logo = AddChildView(std::make_unique<views::ImageView>());
    logo->SetImage(ui::ImageModel::FromImageSkia(gfx::ImageSkia::CreateFrom1xBitmap(
        BuildPrismMarkBitmap(ReadThemeSettings(window_->GetProfile()->GetPrefs()).prism_mode, 56, SK_ColorTRANSPARENT))));
    logo->SetImageSize(gfx::Size(56, 56));
    logo->SetHorizontalAlignment(views::ImageView::Alignment::kLeading);
    logo->GetViewAccessibility().SetIsIgnored(true);
    title_ = AddChildView(std::make_unique<views::Label>(DeleteSpaceTitle(name)));
    title_->SetFontList(title_->font_list().DeriveWithSizeDelta(3).DeriveWithWeight(gfx::Font::Weight::BOLD));
    title_->SetMultiLine(true);
    title_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    line_ = AddChildView(std::make_unique<views::Label>(DeleteSpaceLine(DeleteMode::kArchive)));
    line_->SetMultiLine(true);
    line_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    auto* row = AddChildView(std::make_unique<views::View>());
    auto* row_layout = row->SetLayoutManager(std::make_unique<views::BoxLayout>(views::BoxLayout::Orientation::kHorizontal, gfx::Insets(), 6));
    row_layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    // Two groups of one button each (they sit in different parents, so Chromium's own grouping would not unpick the other): which is chosen is
    // DeleteChoice, and Refresh sets both buttons from it.
    move_ = row->AddChildView(std::make_unique<views::RadioButton>(u"Move its tabs and folders to", kMoveGroup));
    move_->SetCallback(base::BindRepeating(&DeleteSpaceView::Pick, base::Unretained(this), DeleteMode::kMove));
    popup_ = row->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&DeleteSpaceView::ChooseTarget, base::Unretained(this)), u""));
    popup_->SetTextSubpixelRenderingEnabled(false);
    popup_->SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(3, 10)));
    popup_->GetViewAccessibility().SetName(u"Space to move to");
    archive_ = AddChildView(std::make_unique<views::RadioButton>(u"Archive them", kArchiveGroup));
    archive_->SetCallback(base::BindRepeating(&DeleteSpaceView::Pick, base::Unretained(this), DeleteMode::kArchive));
    for (auto* label : {title_.get(), line_.get()}) label->SetSubpixelRenderingEnabled(false);
    const SkColor text = SkColor(tokens.tab_text), dim = SkColor(tokens.text_dim);
    title_->SetEnabledColor(text);
    line_->SetEnabledColor(dim);
    popup_->SetEnabledTextColors(text);
    popup_->SetBackground(views::CreateRoundedRectBackground(SkColorSetA(text, 0x22), 12));
    // With no other Space to move to the choice is not offered (the last Space cannot be deleted, so this stays a guard).
    move_->SetEnabled(MoveOffered(target_ids_.size(), import_running_));
    popup_->SetEnabled(MoveOffered(target_ids_.size(), import_running_));
    Refresh();
  }

  views::View* InitiallyFocused() { return archive_; }
  gfx::Size CalculatePreferredSize(const views::SizeBounds&) const override {
    constexpr int kWidth = 420;
    return gfx::Size(kWidth, GetLayoutManager()->GetPreferredHeightForWidth(this, kWidth));
  }

  // What was chosen, at the click on Delete: read from the choice, never from a button's own checked state.
  DeleteAsk Asked() const {
    return ConfirmedDeletion(choice_.mode(), target_ids_.empty() ? "" : target_ids_[target_], spaces_, id_);
  }

  // ui::SimpleMenuModel::Delegate:
  void ExecuteCommand(int command, int) override {
    const size_t index = static_cast<size_t>(command - kTargetBase);
    if (index >= target_ids_.size()) return;
    target_ = index;
    choice_.Pick(DeleteMode::kMove);  // Choosing a Space is choosing to move.
    Refresh();
  }
  bool IsCommandIdChecked(int command) const override { return static_cast<size_t>(command - kTargetBase) == target_; }

 private:
  enum { kMoveGroup = 7, kArchiveGroup = 8, kTargetBase = 100, kPadding = 22 };

  void Pick(DeleteMode mode) {
    if (mode == DeleteMode::kMove && !MoveOffered(target_ids_.size(), import_running_)) mode = DeleteMode::kArchive;
    choice_.Pick(mode);
    Refresh();
  }
  void Refresh() {
    popup_->SetText((target_labels_.empty() ? std::u16string() : target_labels_[target_]) + u"  ▾");
    move_->SetChecked(choice_.MoveChecked());
    archive_->SetChecked(choice_.ArchiveChecked());
    line_->SetText(DeleteSpaceLine(choice_.mode(), target_names_.empty() ? std::u16string() : target_names_[target_]) + (import_running_ ? u"\n" + std::u16string(kMoveWaitsForImport) : std::u16string()));
    InvalidateLayout();
  }
  void ChooseTarget() {
    menu_.Clear();
    for (size_t i = 0; i < target_ids_.size(); ++i) menu_.AddCheckItem(kTargetBase + static_cast<int>(i), target_labels_[i]);
    runner_ = std::make_unique<views::MenuRunner>(&menu_, views::MenuRunner::HAS_MNEMONICS);
    runner_->RunMenuAt(GetWidget(), nullptr, popup_->GetBoundsInScreen(), views::MenuAnchorPosition::kTopLeft,
                       ui::mojom::MenuSourceType::kMouse);
  }

  Window window_;
  std::string id_;
  std::vector<MoveSpaceOption> spaces_;
  const bool import_running_;
  std::vector<std::string> target_ids_;
  std::vector<std::u16string> target_labels_;  // each Space's icon and name
  std::vector<std::u16string> target_names_;   // each Space's name alone, for the line
  size_t target_ = 0;
  DeleteChoice choice_;
  ui::SimpleMenuModel menu_;
  std::unique_ptr<views::MenuRunner> runner_;
  raw_ptr<views::Label> title_ = nullptr;
  raw_ptr<views::Label> line_ = nullptr;
  raw_ptr<views::RadioButton> move_ = nullptr;
  raw_ptr<views::LabelButton> popup_ = nullptr;
  raw_ptr<views::RadioButton> archive_ = nullptr;
};
BEGIN_METADATA(DeleteSpaceView)
END_METADATA

void ShowDeleteSpaceDialog(BrowserWindowInterface* browser, const std::string& id) {
  Profile* profile = browser->GetProfile();
  auto* prefs = profile->GetPrefs();
  const std::u16string name = SpaceName(prefs, id);
  const auto spaces = SpaceChoices(prefs);
  // Each target's icon and name, in the order MoveTargets lists them.
  std::vector<std::u16string> labels, names;
  for (const std::string& target : MoveTargets(spaces, id)) {
    const auto* record = FindSpace(prefs, target);
    const std::u16string icon = record ? SpaceIcon(*record) : std::u16string();
    names.push_back(SpaceName(prefs, target));
    labels.push_back((icon.empty() ? std::u16string() : icon + u"  ") + names.back());
  }
  auto dialog = std::make_unique<views::DialogDelegate>();
  dialog->SetModalType(ui::mojom::ModalType::kWindow);
  dialog->SetAccessibleTitle(DeleteSpaceTitle(name));
  dialog->SetButtons(static_cast<int>(ui::mojom::DialogButton::kOk) | static_cast<int>(ui::mojom::DialogButton::kCancel));
  // The keys the buttons answer to, as Arc shows them (Return is Delete, Escape is Cancel: the dialog's own defaults).
  dialog->SetButtonLabel(ui::mojom::DialogButton::kOk, u"Delete   ↩");
  dialog->SetButtonLabel(ui::mojom::DialogButton::kCancel, u"Cancel   esc");
  dialog->SetButtonStyle(ui::mojom::DialogButton::kOk, ui::ButtonStyle::kProminent);
  dialog->SetShowCloseButton(false);
  auto* view = dialog->SetContentsView(std::make_unique<DeleteSpaceView>(browser->GetWeakPtr(), id, name, spaces, std::move(labels), std::move(names), ImportedPinsBeingMade(profile)));
  dialog->SetInitiallyFocusedView(view->InitiallyFocused());
  dialog->SetAcceptCallback(base::BindOnce(
      [](base::WeakPtr<BrowserWindowInterface> window, std::string id, DeleteSpaceView* choice) {
        const DeleteAsk ask = choice->Asked();
        // Once the dialog has closed: the deletion switches Spaces and closes tabs.
        base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&DeleteSpaceAsked, window, id, ask));
      },
      browser->GetWeakPtr(), id, base::Unretained(view)));
  views::DialogDelegate* raw = dialog.get();
  views::Widget* widget = constrained_window::CreateBrowserModalDialogViews(std::move(dialog), browser->GetWindow()->GetNativeWindow());
  // A red button with white text for every state it can be in: the Space and its place in the sidebar go.
  if (auto* ok = views::AsViewClass<views::MdTextButton>(raw->GetOkButton())) {
    ok->SetBgColorOverride(SkColorSetRGB(0xE0, 0x2E, 0x2A));
    ok->SetEnabledTextColors(SK_ColorWHITE);
    for (const auto state : {views::Button::STATE_NORMAL, views::Button::STATE_HOVERED, views::Button::STATE_PRESSED})
      ok->SetTextColor(state, SK_ColorWHITE);
  }
  widget->Show();
}

// Delete Space from the menu: a Space with no pins goes at once (its Today tabs to the Archive, as always); one with pins asks.
void ConfirmDeleteSpace(BrowserWindowInterface* browser, std::string id) {
  Profile* profile = browser->GetProfile();
  auto* prefs = profile->GetPrefs();
  if (!CanEditSpaces(profile) || !DeleteKindAllows(DeleteKindFor(profile)) || !FindSpace(prefs, id) || !CanUseArchive(browser)) return;
  if (!AskBeforeDeleting(HoldingsOf(profile, id)).dialog) {
    DeleteSpaceChosen(browser->GetWeakPtr(), id);
    return;
  }
  ShowDeleteSpaceDialog(browser, id);
}

// ---------------------------------------------------------- Delete folder --

// The pins inside a folder and its subfolders, in every window of the
// Profile, and the imported pins there not created yet.
struct FolderContents {
  std::set<std::string> folders;
  std::vector<base::WeakPtr<content::WebContents>> tabs;
  std::set<std::string> pending;
  std::vector<ImportedPin> pending_pins;
  std::set<std::string> blank;  // of `pending`: blank pages, nothing to keep
};
std::optional<FolderContents> CollectFolder(Profile* profile, std::string_view id) {
  auto* prefs = profile->GetPrefs();
  auto draft = prefs->GetDict(kSidebarFoldersPref).Clone();
  const auto* record = FindSidebarFolder(draft, id);
  if (!record) return std::nullopt;
  const std::string space = *record->FindString("space_id");
  auto removed = DeleteSidebarFolder(draft, prefs->GetDict(kWorkspaceRegistryPref), id);
  if (!removed) return std::nullopt;
  FolderContents out;
  out.folders = std::move(*removed);
  for (auto* browser : ProfileWindows(profile))
    for (auto* tab : *browser->GetTabStripModel())
      if (tab->IsPinned() && out.folders.contains(TabFolder(tab->GetContents())))
        out.tabs.push_back(tab->GetContents()->GetWeakPtr());
  for (const auto& pin : PendingSpacePins(profile, space)) {
    if (!out.folders.contains(pin.folder_id)) continue;
    out.pending.insert(pin.id);
    out.pending_pins.push_back(pin);
    if (IsBlankImportedPage(pin.url)) out.blank.insert(pin.id);
  }
  return out;
}

bool FolderHoldsSharedContentImpl(Profile* profile, const std::string& folder_id) {
  const auto& folders = profile->GetPrefs()->GetDict(kSidebarFoldersPref);
  if (!folders.empty() && !IsValidSidebarFolders(folders, profile->GetPrefs()->GetDict(kWorkspaceRegistryPref))) return true;
  const auto& library = profile->GetPrefs()->GetDict(kImportedLibraryPref);
  if (!library.empty() && !IsValidImportedLibrary(library)) return true;
  const std::optional<FolderContents> contents = CollectFolder(profile, folder_id);
  if (!contents) return false;  // gone already
  return !contents->tabs.empty() || !contents->pending.empty() || !contents->pending_pins.empty() || contents->folders.size() > 1 ||
         !CollectTablessPins(profile, "", contents->folders, contents->pending_pins).specs.empty();
}

void DeleteFolder(Window window, std::string id) {
  if (window) DeleteFolderNow(window->GetProfile(), id, removals::Why::kPersonDeleted, /*only_if_empty=*/false);
}

}  // namespace
bool SpaceHoldsSharedContent(Profile* profile, const std::string& space_id) { return SpaceHoldsSharedContentImpl(profile, space_id); }
bool FolderHoldsSharedContent(Profile* profile, const std::string& folder_id) { return FolderHoldsSharedContentImpl(profile, folder_id); }

std::vector<PendingSpaceRow> PendingRowsOfSpace(Profile* profile, std::string_view id) {
  std::vector<PendingSpaceRow> rows;
  if (!profile || profile->IsOffTheRecord()) return rows;
  const auto pins = PendingSpacePins(profile, id);
  if (pins.empty()) return rows;
  std::set<std::string> ids;
  std::map<std::string, const ImportedPin*> by_id;
  for (const ImportedPin& pin : pins) {
    ids.insert(pin.id);
    by_id.emplace(pin.id, &pin);
  }
  // A pinned split view is one row, at the place of its first pane; its other panes are not rows of their own.
  std::map<std::string, std::vector<std::string>> split_of_first;
  std::set<std::string> second_panes;
  if (const auto& library = profile->GetPrefs()->GetDict(kImportedLibraryPref); !library.empty() && IsValidImportedLibrary(library)) {
    for (const ImportedSplitState& split : ImportedSplitsWithin(ImportedPinnedSplits(library), ids)) {
      split_of_first.emplace(split.tabs.front(), split.tabs);
      second_panes.insert(split.tabs.begin() + 1, split.tabs.end());
    }
  }
  for (const ImportedPin& pin : pins) {
    if (second_panes.contains(pin.id)) continue;
    PendingSpaceRow row;
    row.id = pin.id;
    row.folder_id = pin.folder_id;
    if (const auto split = split_of_first.find(pin.id); split != split_of_first.end()) {
      for (const std::string& pane : split->second) {
        row.titles.push_back(PendingPinTitle(*by_id.at(pane)));
        row.urls.push_back(by_id.at(pane)->url);
      }
    } else {
      row.titles.push_back(PendingPinTitle(pin));
      row.urls.push_back(pin.url);
    }
    rows.push_back(std::move(row));
  }
  return rows;
}

std::vector<PendingSplit> PendingImportedSplits(Profile* profile) {
  std::vector<PendingSplit> out;
  if (!profile || profile->IsOffTheRecord()) return out;
  const auto& library = profile->GetPrefs()->GetDict(kImportedLibraryPref);
  if (library.empty() || !IsValidImportedLibrary(library)) return out;
  const auto splits = ImportedPinnedSplits(library);
  std::map<std::string, ImportedPin> pending;
  for (ImportedPin& pin : AllPendingPins(profile)) {
    const std::string id = pin.id;
    pending.emplace(id, std::move(pin));
  }
  for (const auto& [id, split] : splits) {
    PendingSplit found;
    found.id = id;
    for (const std::string& pane : split.tabs) {
      const auto it = pending.find(pane);
      if (it == pending.end() || it->second.favorite) break;
      found.space = it->second.space_id;
      found.titles.push_back(PendingPinTitle(it->second));
      found.urls.push_back(it->second.url);
    }
    if (found.titles.size() == split.tabs.size()) out.push_back(std::move(found));
  }
  // A split view of Today pages never opened is one too (it is no pin: it opens as a split view and stays in Today).
  std::set<std::string> open;
  for (auto* browser : ProfileWindows(profile))
    for (auto* tab : *browser->GetTabStripModel()) open.insert(TabArchiveIdentity(tab->GetContents()));
  const auto& registry = profile->GetPrefs()->GetDict(kWorkspaceRegistryPref);
  std::map<std::string, const base::DictValue*> nodes;
  for (const auto& value : *library.FindList("nodes")) nodes.emplace(*value.GetDict().FindString("id"), &value.GetDict());
  // Every split view's pages, read once for the whole list (not once per Today split: this runs on every query typed in Cmd+T).
  const auto rows = ImportedSplitRows(library);
  for (const auto& value : *library.FindList("nodes")) {
    const auto& node = value.GetDict();
    if (*node.FindString("kind") != "split" || *node.FindString("category") != "today" || node.FindBool("removed").value_or(false) ||
        node.FindBool("materialized").value_or(false) || !HasSpaceID(registry, *node.FindString("space_id")))
      continue;
    const auto found_row = rows.find(*node.FindString("id"));
    if (found_row == rows.end() || std::ranges::count(found_row->second.openable, true) < 2) continue;
    const auto* row = &found_row->second;
    PendingSplit found;
    found.id = *node.FindString("id");
    found.space = *node.FindString("space_id");
    found.today = true;
    bool shown = false;
    for (size_t i = 0; i < row->tabs.size(); ++i) {
      const auto page = nodes.find(row->tabs[i]);
      if (page == nodes.end() || open.contains(row->tabs[i])) { shown = true; break; }  // a page of it is open: it is a tab already
      const auto* title = page->second->FindString("title");
      const auto* url = page->second->FindString("url");
      ImportedPin pin;
      pin.title = title ? *title : std::string();
      pin.url = url ? *url : std::string();
      found.titles.push_back(PendingPinTitle(pin));
      found.urls.push_back(pin.url);
    }
    if (!shown) out.push_back(std::move(found));
  }
  return out;
}

bool OpenPendingImportedSplit(BrowserWindowInterface* window, const std::string& split_id) {
  if (!window || !CanUseSpaces(window) || !CanEditSpaces(window->GetProfile())) return false;
  Profile* profile = window->GetProfile();
  auto* prefs = profile->GetPrefs();
  const auto& library = prefs->GetDict(kImportedLibraryPref);
  if (library.empty() || !IsValidImportedLibrary(library)) return false;
  const auto splits = ImportedPinnedSplits(library);
  const auto split = splits.find(split_id);
  if (split == splits.end()) {
    // A split view of Today pages: opened as the Imported pages list's row opens it.
    for (const PendingSplit& today : PendingImportedSplits(profile)) {
      if (!today.today || today.id != split_id) continue;
      OpenImportedSplitView(window->GetWeakPtr(), split_id);
      return true;
    }
    return false;
  }
  std::map<std::string, ImportedPin> pending;
  std::vector<ImportedPin> in_order;
  for (ImportedPin& pin : AllPendingPins(profile)) {
    const std::string id = pin.id;
    in_order.push_back(pin);
    pending.emplace(id, std::move(pin));
  }
  std::string space, folder;
  for (const std::string& pane : split->second.tabs) {
    const auto it = pending.find(pane);
    if (it == pending.end() || it->second.favorite) return false;
    space = it->second.space_id;
    folder = it->second.folder_id;
  }
  if (!HasSpaceID(prefs->GetDict(kWorkspaceRegistryPref), space)) return false;
  // Every pin that waits in that folder is made with it, in the import's order, so that the folder shows its rows in the order the source had them (the split view's panes made alone would
  // sit above the pins before them); the pins of other folders wait for theirs to open.
  std::erase_if(in_order, [&](const ImportedPin& pin) { return pin.favorite || pin.space_id != space || pin.folder_id != folder; });
  const TablessPins pins = PendingAsPins(profile, in_order);
  const auto made = MakeTablessPins(window, pins, space);
  {
    // Made natively: the import forgets them (and the split views), and the folder they sit in is open to show them.
    auto edited = library.Clone();
    std::set<std::string> done = pins.imported;
    const std::set<std::string> joined = JoinedSplitNodes(profile, pins);
    done.insert(joined.begin(), joined.end());
    // (The requested split is marked as made only when its panes really are one split view now: a pair that did not join stays with the import, as two pins and its record.)
    if (MarkImportedMaterialized(edited, done)) prefs->SetDict(kImportedLibraryPref, std::move(edited));
    if (!folder.empty()) {
      auto draft = prefs->GetDict(kSidebarFoldersPref).Clone();
      if (HasWritableSidebarFolders(prefs) && IsFolderInSpace(draft, prefs->GetDict(kWorkspaceRegistryPref), folder, space) &&
          ExpandSidebarFolderPath(draft, prefs->GetDict(kWorkspaceRegistryPref), folder))
        prefs->SetDict(kSidebarFoldersPref, std::move(draft));
    }
  }
  SwitchSpace(window, space);
  // Both panes open (a pin made unloaded loads when asked), on the one the import last focused; the others made with them stay unloaded pins.
  for (const auto& contents : made)
    if (contents && std::ranges::find(split->second.tabs, TabArchiveIdentity(contents.get())) != split->second.tabs.end()) LoadStashed(contents.get());
  auto* model = window->GetTabStripModel();
  for (const auto& contents : made) {
    if (!contents || TabArchiveIdentity(contents.get()) != split->second.focused) continue;
    if (auto* tab = tabs::TabInterface::MaybeGetFromContents(contents.get()))
      if (const int index = model->GetIndexOfTab(tab); index != TabStripModel::kNoTab) model->ActivateTabAt(index);
  }
  RefreshAll();
  return true;
}

bool DeleteFolderNow(Profile* profile, const std::string& id, removals::Why why, bool only_if_empty) {
  if (!CanEditSpaces(profile)) return false;
  if (only_if_empty && FolderHoldsSharedContent(profile, id)) return false;  // (looked at here, before anything is closed or retired)
  auto* prefs = profile->GetPrefs();
  auto contents = CollectFolder(profile, id);
  if (!contents) return false;
  const std::string space = *FindSidebarFolder(prefs->GetDict(kSidebarFoldersPref), id)->FindString("space_id");
  // Its pages stay findable in the Archive, under its Space, split views as split views, as a deleted Space's do:
  // the imported pins not created yet, then its tabs (crescent/workspace_commands.h).
  BrowserWindowInterface* window = nullptr;
  for (auto* browser : ProfileWindows(profile)) {
    if (!CanUseArchive(browser)) continue;
    window = browser;
    break;
  }
  // Pins no window holds (a closed window's, an imported split view never opened) are made into pins and go with the
  // open ones, so that each is recorded as an open pin is: its name kept, a split view as one with its layout.
  TablessPins tabless;
  if (window) tabless = CollectTablessPins(profile, "", contents->folders, contents->pending_pins);
  std::set<std::string> alone = contents->pending;
  for (const std::string& page : tabless.imported) alone.erase(page);
  // The import forgets a page only once the Archive has it (or it is blank, or it is an open pin now): any other
  // stays, as a pin outside any folder, rather than being lost from both.
  std::set<std::string> forgotten = ArchiveImportedPages(profile, alone, space);
  forgotten.insert(contents->blank.begin(), contents->blank.end());
  forgotten.insert(tabless.imported.begin(), tabless.imported.end());
  // Imported pins not created yet would otherwise land outside any folder.
  if (!forgotten.empty()) {
    auto library = prefs->GetDict(kImportedLibraryPref).Clone();
    if (TombstoneImportedNodes(library, forgotten)) SetImportedLibrary(prefs, std::move(library), why);
  }
  if (window)
    for (auto& made : MakeTablessPins(window, tabless, space)) contents->tabs.push_back(std::move(made));
  CloseTabs(window ? CloseTabsIntoArchive(window, contents->tabs, space, why) : contents->tabs, why);
  auto folders = prefs->GetDict(kSidebarFoldersPref).Clone();
  if (!DeleteSidebarFolder(folders, prefs->GetDict(kWorkspaceRegistryPref), id)) return false;
  SetSidebarFolders(prefs, std::move(folders), why);
  ForgetRetainedPins(profile, "", contents->folders, why);
  RefreshAll();
  return true;
}


// ------------------------------------------- Rows moved on the Spaces page --

namespace {
std::string NewFolderId() { return base::Uuid::GenerateRandomV4().AsLowercaseString(); }

// The open pins of a Profile with these identities, in every window: what a move closes where it leaves (the window's copy of a pin is closed with it).
std::vector<base::WeakPtr<content::WebContents>> PinCopies(Profile* profile, const std::set<std::string>& identities) {
  std::vector<base::WeakPtr<content::WebContents>> out;
  for (auto* browser : ProfileWindows(profile))
    for (auto* tab : *browser->GetTabStripModel())
      if (tab->IsPinned() && identities.contains(TabArchiveIdentity(tab->GetContents()))) out.push_back(tab->GetContents()->GetWeakPtr());
  return out;
}

// The open tabs of a Profile with these identities that are not pinned, in every window: what a take-back closes in the other Profile when a Today tab it was given has to go again.
std::vector<base::WeakPtr<content::WebContents>> TodayCopies(Profile* profile, const std::set<std::string>& identities) {
  std::vector<base::WeakPtr<content::WebContents>> out;
  for (auto* browser : ProfileWindows(profile))
    for (auto* tab : *browser->GetTabStripModel())
      if (!tab->IsPinned() && identities.contains(TabArchiveIdentity(tab->GetContents()))) out.push_back(tab->GetContents()->GetWeakPtr());
  return out;
}

// An open pin as another Profile is given it (what a move to another Profile carries: its address without a user name or password, its title, name and emoji). Nothing for a page
// that cannot be carried (an address a pin may not hold).
std::optional<SpaceTabSpec> CarriedPin(tabs::TabInterface* tab) {
  content::WebContents* contents = tab->GetContents();
  const GURL saved = SavedURL(contents);
  const GURL url = saved.is_valid() ? saved : contents->GetVisibleURL();
  if (PageInAMove(/*pinned=*/true, url.SchemeIsHTTPOrHTTPS(), IsSavablePinURL(url)) != MovePage::kCarried) return std::nullopt;
  SpaceTabSpec spec;
  spec.identity = TabArchiveIdentity(contents);
  spec.url = DisplaySpec(url);
  spec.title = PinPageTitle(contents);  // (of the pin's own page, also when the tab has gone on to another one)
  spec.pinned = true;
  spec.name = PinName(contents);
  spec.emoji = PinEmoji(contents);
  return spec;
}

// A Today tab as another Profile is given it: its address and title (a Today page has no name or emoji of its own). Nothing for a page that is no web page: a New Tab page or an internal page
// is not content, and a Space's move leaves it behind too (PageInAMove).
std::optional<SpaceTabSpec> CarriedToday(tabs::TabInterface* tab) {
  content::WebContents* contents = tab->GetContents();
  const GURL url = contents->GetVisibleURL();
  if (PageInAMove(/*pinned=*/false, url.SchemeIsHTTPOrHTTPS(), IsSavablePinURL(url)) != MovePage::kCarried) return std::nullopt;
  SpaceTabSpec spec;
  spec.identity = TabArchiveIdentity(contents);
  spec.url = DisplaySpec(url);
  spec.title = base::UTF16ToUTF8(contents->GetTitle());
  // The page's own name and emoji go with it into the other Profile, as a Space's move carries them.
  spec.name = PinName(contents);
  spec.emoji = PinEmoji(contents);
  return spec;
}
}  // namespace

bool PageCanChangeProfile(tabs::TabInterface* tab) { return (tab->IsPinned() ? CarriedPin(tab) : CarriedToday(tab)).has_value(); }

std::u16string MoveFolderToSpaceAt(BrowserWindowInterface* window, const std::string& folder, const std::string& to_space, const std::string& list,
                                   const std::string& before, bool first) {
  if (!window) return u"There is no window of this Profile to move it with.";
  Profile* profile = window->GetProfile();
  if (!CanEditSpaces(profile) || !CanUseSpaces(window)) return u"This Profile's Spaces can't be changed right now.";
  auto* prefs = profile->GetPrefs();
  const base::DictValue registry = prefs->GetDict(kWorkspaceRegistryPref).Clone();
  const base::DictValue stored = prefs->GetDict(kSidebarFoldersPref).Clone();
  const base::DictValue* record = FindSidebarFolder(stored, folder);
  if (!record || !HasRealSpaceID(registry, to_space)) return u"That folder is not there any more.";
  const std::string from_space = *record->FindString("space_id");
  if (from_space == to_space) return u"That folder is already in this Space.";
  if (const std::string row = SpaceRowProfileName(profile->GetPath()); SpaceMovesNow(row, from_space) || SpaceMovesNow(row, to_space)) return UnsettledMoveNote();
  if (!list.empty() && !IsFolderInSpace(stored, registry, list, to_space)) return u"That folder is not there any more.";
  if (!FolderSubtreeFitsUnder(stored, folder, list, stored)) return u"Folders can't nest that deep";
  if (ImportedPinsBeingMade(profile)) return u"An import is still running. Nothing was changed; try again when it has finished.";
  auto contents = CollectFolder(profile, folder);
  if (!contents) return u"That folder can't be moved.";
  const std::vector<std::string> subtree_ids = FolderSubtreeIds(stored, folder);
  const std::set<std::string> subtree(subtree_ids.begin(), subtree_ids.end());
  // The import's records must be able to follow before anything changes: the pins it has not made yet become pins here, and its folders are marked as made natively.
  if (const auto& library = prefs->GetDict(kImportedLibraryPref); !library.empty() && !IsValidImportedLibrary(library))
    return u"Its imported pages could not be moved, so nothing was changed.";
  // Imported pins not made yet, and pins no window holds, become pins of this Space first, so that they move with the others (as Delete Space's Move does).
  TablessPins pending = PendingAsPins(profile, contents->pending_pins);
  const TablessPins retained = CollectTablessPins(profile, "", contents->folders, {});
  const std::set<std::string> created = pending.imported;
  // The folders get new ids in the Space they go to (MoveSpaceFoldersInto says why); the old ones stay until every pin has moved, so the folder is whole if a move fails.
  const auto copy = CopyFolderSubtree(stored, folder, to_space, list, NewFolderId);
  if (!copy) return u"Its folders could not be moved, so nothing was changed.";
  {
    auto staged = stored.Clone();
    for (const auto& value : copy->records) staged.FindList("folders")->Append(value.Clone());
    if (!IsValidSidebarFolders(staged, registry)) return u"Its folders could not be moved, so nothing was changed.";
    prefs->SetDict(kSidebarFoldersPref, std::move(staged));
  }
  MakeTablessPins(window, retained, from_space);
  MakeTablessPins(window, pending, from_space);
  {
    // Marked as made as soon as they are pins (as Delete Space's Move does): a move that stops later must not leave the import listing them again, which would make a second copy. Its folders
    // are made natively too.
    const std::set<std::string> open = OpenIdentities(profile);
    std::set<std::string> made = ImportedPinsToMarkMade(created, open);
    made.insert(subtree.begin(), subtree.end());
    made.insert(pending.split_nodes.begin(), pending.split_nodes.end());
    const std::set<std::string> joined = JoinedSplitNodes(profile, pending);
    made.insert(joined.begin(), joined.end());
    auto library = prefs->GetDict(kImportedLibraryPref).Clone();
    if (MarkImportedMaterialized(library, made)) prefs->SetDict(kImportedLibraryPref, std::move(library));
  }
  // Each pin keeps its identity and when it joined its folder (the "Oldest added first" and "Newest" rules); SetTabSpace forgets both, so they are read first.
  size_t not_moved = 0;
  PauseSpaceRefresh(true);
  for (auto* browser : ProfileWindows(profile)) {
    std::vector<tabs::TabInterface*> moved;
    for (auto* tab : *browser->GetTabStripModel())
      if (tab->IsPinned() && subtree.contains(TabFolder(tab->GetContents()))) moved.push_back(tab);
    for (auto* tab : moved) {
      content::WebContents* page = tab->GetContents();
      const PinFields before_fields = GetPinFields(page);
      const std::string now_in = copy->renamed.at(before_fields.folder);
      SetTabSpace(page, to_space);
      SetTabFolder(page, now_in);
      PinFields now = GetPinFields(page);
      now.added_ms = before_fields.added_ms;
      ApplyPinFields(page, now);
      if (TabSpace(page) != to_space || TabFolder(page) != now_in) ++not_moved;
    }
  }
  PauseSpaceRefresh(false);
  {
    // Pins made from the Profile's kept records and the import's pending pages must be tabs now, in a window; one that is not is a move that was not made.
    const std::set<std::string> open = OpenIdentities(profile);
    for (const SpaceTabSpec& spec : retained.specs) not_moved += open.contains(spec.identity) ? 0 : 1;
    for (const SpaceTabSpec& spec : pending.specs) not_moved += open.contains(spec.identity) ? 0 : 1;
    // A split view that could not be rebuilt as one native split (a pane another window holds) is a move not made, though both of its pages are open.
    not_moved += SplitsNotJoinedNow(profile, retained) + SplitsNotJoinedNow(profile, pending);
  }
  for (auto* browser : ProfileWindows(profile))
    for (auto* tab : *browser->GetTabStripModel())
      if (tab->IsPinned() && subtree.contains(TabFolder(tab->GetContents()))) ++not_moved;
  // A window that had one of the moved pins in front shows another tab of the Space it left: the Spaces page stays open and the window stays where it was.
  for (auto* browser : ProfileWindows(profile)) {
    tabs::TabInterface* active = browser->GetTabStripModel()->GetActiveTab();
    if (active && active->IsPinned() && TabSpace(active->GetContents()) == to_space && ActiveSpace(browser) == from_space) KeepSpaceTabInFront(browser, {active});
  }
  if (!MayRemoveSourceSpace(not_moved)) {
    // The folder goes only when every pin moved: it stays, with whatever did not move; what moved is in the new folders.
    RefreshAll();
    return u"Some of its tabs could not be moved, so the folder was kept with what is left in it.";
  }
  {
    // The old folders go (the pins in them have moved).
    auto folders = prefs->GetDict(kSidebarFoldersPref).Clone();
    if (DeleteSidebarFolder(folders, registry, folder)) SetSidebarFolders(prefs, std::move(folders), removals::Why::kPersonDeleted);  // (made again under new ids: the old ones are deleted)
  }
  ForgetRetainedPins(profile, "", subtree, removals::Why::kPersonDeleted);
  PlaceSpaceRow(window, to_space, nullptr, copy->root, list, list, before, first);
  RefreshAll();
  return std::u16string();
}

namespace {

// ------------------------------------------------------------ Export into --

void ExportSpace(Window window, std::string id, std::string target) {
  if (!window || !CanEditSpaces(window->GetProfile())) return;
  Profile* profile = window->GetProfile();
  // A Space on its way to another Profile keeps its id until it is there: its tabs under another id would stay here and be in both.
  // One whose move waits for the next start takes no folders and gives none: that start takes one of the copies away, with the folders made in it since.
  const std::string row = SpaceRowProfileName(profile->GetPath());
  if (SpaceMovesNow(row, id) || SpaceMovesNow(row, target)) return NoteSpaceKept(window.get(), UnsettledMoveNote());
  auto* prefs = profile->GetPrefs();
  // Imported pins not created yet become pins first, so they move too: the pinned split views among them as split views (their panes joined, the divider as the import
  // recorded it), as Delete Folder makes the ones it archives.
  TablessPins pending = ImportedPendingAsPins(profile, id);
  const std::set<std::string> created = pending.imported;
  auto registry = prefs->GetDict(kWorkspaceRegistryPref).Clone();
  auto folders = prefs->GetDict(kSidebarFoldersPref).Clone();
  const TablessPins retained = CollectTablessPins(profile, id, {}, {});  // (pins the Profile keeps that no window holds: they are made into pins first, so that they move into their folder's new id too)
  const base::DictValue original_folders = folders.Clone();
  const auto exported = ExportSpaceIntoFolder(registry, folders, id, target);
  if (!exported) return;
  {
    // The new folders exist before any pin goes into one; the old ones stay until every page has arrived (as Delete Space with Move does), so that the Space is whole if a move fails.
    auto staged = FoldersWithOriginalsOf(folders, original_folders, id);
    if (IsValidSidebarFolders(staged, prefs->GetDict(kWorkspaceRegistryPref))) prefs->SetDict(kSidebarFoldersPref, std::move(staged));
  }
  MakeTablessPins(window.get(), retained, id);
  MakeTablessPins(window.get(), pending, id);
  if (!created.empty()) {
    // Only the pins that really are tabs now are marked as made (the others stay pending with the import).
    auto library = prefs->GetDict(kImportedLibraryPref).Clone();
    if (MarkImportedMaterialized(library, ImportedPinsToMarkMade(created, OpenIdentities(profile)))) prefs->SetDict(kImportedLibraryPref, std::move(library));
  }
  for (auto* browser : ProfileWindows(profile)) {
    for (auto* tab : SpaceTabs(browser, id)) {
      // A pin keeps the folder it was in, under the folder's new id (the Space's folders went into the new folder with it); SetTabSpace forgets it, so it is read first.
      const std::string was_in = TabFolder(tab->GetContents());
      SetTabSpace(tab->GetContents(), target);
      if (tab->IsPinned()) {
        const auto renamed = exported->renamed.find(was_in);
        SetTabFolder(tab->GetContents(), was_in.empty() ? exported->folder : renamed != exported->renamed.end() ? renamed->second : was_in);
      }
    }
  }
  // Committed only when every page has arrived, as Delete Space with Move: a page that was not made, or not moved, or a split view not joined, keeps the Space and its old folders.
  size_t not_moved = 0;
  {
    const std::set<std::string> open = OpenIdentities(profile);
    for (const SpaceTabSpec& spec : retained.specs) not_moved += open.contains(spec.identity) ? 0 : 1;
    for (const SpaceTabSpec& spec : pending.specs) not_moved += open.contains(spec.identity) ? 0 : 1;
    not_moved += SplitsNotJoinedNow(profile, retained) + SplitsNotJoinedNow(profile, pending);
    for (auto* browser : ProfileWindows(profile)) not_moved += SpaceTabs(browser, id).size();
  }
  if (!MayRemoveSourceSpace(not_moved)) {
    ShowProfileNote(window->GetWindow() ? window->GetWindow()->GetNativeWindow() : gfx::NativeWindow(), u"The Space was not exported",
                    u"Some of its tabs could not be moved, so the Space was kept with what is left in it.");
    RefreshAll();
    return;
  }
  std::vector<BrowserWindowInterface*> showing;
  for (auto* browser : ProfileWindows(profile))
    if (ActiveSpace(browser) == id) showing.push_back(browser);
  SetSidebarFolders(prefs, std::move(folders), removals::Why::kPersonDeleted);  // (Export Space: the Space and its folders are made again as a folder, under new ids: every old folder id gets a marker)
  SetSpaceRegistry(prefs, std::move(registry), removals::Why::kPersonDeleted);
  // What the Archive holds of the Space (its closed tabs, and its imported records) is the destination's now, as when a Space is deleted: with the retired Space's id an entry is
  // listed by no Space, not even All Spaces.
  MoveArchiveOfSpace(profile, id, target, /*take_unopened=*/false);
  {
    // The Space's unopened imported pages (its Today pages) join the Space it goes into; its other records are retired (RetireExportedSpaceNodes).
    auto library = prefs->GetDict(kImportedLibraryPref).Clone();
    if (RetireExportedSpaceNodes(library, id, target, prefs->GetDict(kWorkspaceRegistryPref))) SetImportedLibrary(prefs, std::move(library), removals::Why::kPersonDeleted);
  }
  for (auto* browser : showing) SwitchSpace(browser, target);
  RefreshAll();
}

// -------------------------------------------------------- Set Profile --

// Commits the Preferences and runs `then` once they are on disk: a step of a move that depends on the one before is not taken until then (profile_delete_policy.h: MoveStep). The reply is
// made whether or not the write succeeded, so a move is never left waiting for it.
void CommitThen(PrefService* prefs, base::OnceClosure then) {
  if (!prefs) {
    std::move(then).Run();
    return;
  }
  prefs->CommitPendingWrite(std::move(then));
}

MoveFile ReadMoveFile(const base::FilePath& path) {
  MoveFile file;
  std::string text;
  // (Whether it is there is asked first: a file written between the two is read, or was not there.)
  file.missing = base::File(path, base::File::FLAG_OPEN | base::File::FLAG_READ).error_details() == base::File::FILE_ERROR_NOT_FOUND;
  if (!file.missing && base::ReadFileToString(path, &text)) file.text = std::move(text);
  return file;
}
// What the disk holds of a move's three files: Local State and the two Profiles' Preferences, read back (off the UI thread). nullopt when one cannot be read (profile_delete_policy.h:
// MoveDiskFrom; a Profile made for the move has no Preferences file until Chromium first writes it).
std::optional<MoveDisk> ReadMoveDisk(base::FilePath user_data_dir, MoveJournalEntry entry) {
  const auto preferences = [&](const std::string& profile) { return user_data_dir.Append(base::FilePath::FromUTF8Unsafe(profile)).Append(FILE_PATH_LITERAL("Preferences")); };
  return MoveDiskFrom(entry, ReadMoveFile(user_data_dir.Append(FILE_PATH_LITERAL("Local State"))), ReadMoveFile(preferences(entry.target)), ReadMoveFile(preferences(entry.source)));
}
// Whether one of these Profiles has Preferences that are there and cannot be read (off the UI thread): asked before a start loads them, which would give such a Profile defaults.
bool AnyPreferencesUnreadable(std::vector<base::FilePath> profiles) {
  return std::ranges::any_of(profiles, [](const base::FilePath& profile) { return IsUnreadableFile(ReadMoveFile(profile.Append(FILE_PATH_LITERAL("Preferences")))); });
}

// Commits the Preferences and, once the reply comes, reads the files back and says (`then(held)`) whether what `step` was to put on disk is there. The reply comes whether or not the write
// worked (Chromium posts it after the pending I/O either way), so a step that depends on a commit is not taken on the reply alone.
void CommitVerified(PrefService* prefs, MoveJournalEntry entry, MoveStep step, base::OnceCallback<void(bool)> then) {
  CommitThen(prefs, base::BindOnce(
                        [](MoveJournalEntry entry, MoveStep step, base::OnceCallback<void(bool)> then) {
                          auto* manager = g_browser_process->profile_manager();
                          const base::FilePath user_data_dir = manager ? manager->user_data_dir() : base::FilePath();
                          base::ThreadPool::PostTaskAndReplyWithResult(
                              FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_BLOCKING}, base::BindOnce(&ReadMoveDisk, user_data_dir, entry),
                              base::BindOnce(
                                  [](MoveStep step, base::OnceCallback<void(bool)> then, std::optional<MoveDisk> disk) {
                                    std::move(then).Run(disk.has_value() && CommitHeld(step, *disk));
                                  },
                                  step, std::move(then)));
                        },
                        std::move(entry), step, std::move(then)));
}

// The moves under way, by the old Profile's folder and the Space: a second move of the same Space (the menu's and the delete flow's, at once) is refused, or its pins would be carried twice.
InProgress& MovesInProgress() {
  static base::NoDestructor<InProgress> moves;
  return *moves;
}
std::string MoveKey(const base::FilePath& source, const std::string& space) {
  return source.BaseName().AsUTF8Unsafe() + "/" + space;
}

std::vector<std::string> DeadSpaces(PrefService* prefs) {
  std::vector<std::string> dead;
  for (const base::Value& id : prefs->GetList(kDeadSpacesPref)) {
    if (id.is_string()) dead.push_back(id.GetString());
  }
  return dead;
}

// The ids of the Profile's Spaces, in the order of its registry.
std::vector<std::string> SpaceIdsInOrder(PrefService* prefs) {
  std::vector<std::string> ids;
  if (const base::ListValue* spaces = prefs->GetDict(kWorkspaceRegistryPref).FindList("spaces")) {
    for (const base::Value& value : *spaces) {
      const base::DictValue* space = value.GetIfDict();
      if (const std::string* id = space ? space->FindString("id") : nullptr) ids.push_back(*id);
    }
  }
  return ids;
}

std::set<std::string> SpaceIdsOf(PrefService* prefs) {
  std::set<std::string> ids;
  const base::DictValue& registry = prefs->GetDict(kWorkspaceRegistryPref);
  if (const base::ListValue* spaces = registry.FindList("spaces")) {
    for (const base::Value& value : *spaces) {
      const base::DictValue* space = value.GetIfDict();
      const std::string* id = space ? space->FindString("id") : nullptr;
      if (id) ids.insert(*id);
    }
  }
  return ids;
}

// What a start knows of one of a move's Profiles once it is loaded (null: the browser has it no more).
MoveProfileFacts FactsOf(Profile* profile) {
  MoveProfileFacts facts;
  facts.exists = profile != nullptr;
  facts.unreadable = profile && profile->GetPrefs()->GetInitializationStatus() == PrefService::INITIALIZATION_STATUS_ERROR;
  if (profile && !facts.unreadable) facts.spaces = SpaceIdsOf(profile->GetPrefs());
  return facts;
}

class DeadSpaceWatcher;
// A page of a move that is taken back (or one that carries a dead Space's id) is asked to close, and its page may ask whether to leave. Answered Stay, it is in the Profile still, under an id the
// registry does not have: the sweep is asked again, a while later (the person is asked once more, not at once).
class DeadTabClosing : public content::WebContentsObserver, public content::WebContentsUserData<DeadTabClosing> {
 public:
  ~DeadTabClosing() override = default;
  void BeforeUnloadFired(bool proceed) override {
    if (!proceed) Again();
  }
  void BeforeUnloadDialogCancelled() override { Again(); }

 private:
  friend class content::WebContentsUserData<DeadTabClosing>;
  DeadTabClosing(content::WebContents* contents, base::FilePath profile) : content::WebContentsObserver(contents), content::WebContentsUserData<DeadTabClosing>(*contents), profile_(std::move(profile)) {}
  void Again();
  base::FilePath profile_;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};
WEB_CONTENTS_USER_DATA_KEY_IMPL(DeadTabClosing);
constexpr base::TimeDelta kSweepAgainAfter = base::Seconds(30);
bool MayHaveTypedText(tabs::TabInterface* tab);
void CloseCopies(Profile* profile, const std::vector<base::WeakPtr<content::WebContents>>& tabs, const std::set<std::string>& kept = {}) {
  if (profile) {
    for (const base::WeakPtr<content::WebContents>& contents : tabs) {
      if (contents) DeadTabClosing::CreateForWebContents(contents.get(), profile->GetPath());
    }
  }
  CloseTabs(tabs, removals::Why::kMoveTakenBack, kept);
}

// Closes the tabs of a Profile that carry the id of a Space a move removed from it, taken back or finished (kDeadSpacesPref): a pin restored from the session with a Space the registry does not have would
// be shown in Home, a duplicate of the pin the other Profile has. Which tabs is the policy's (TabsOfDeadSpaces: no notion of time); it is asked whenever a window of the Profile appears or gains tabs
// (DeadSpaceWatcher), at every start for every loaded Profile, and after a rollback: a window restored a minute or a day after the rollback is swept as it is restored.
void SweepDeadSpacesIn(Profile* profile) {
  if (!profile || profile->IsOffTheRecord() || !profile->GetPrefs()) return;
  const std::vector<std::string> dead = DeadSpaces(profile->GetPrefs());
  if (dead.empty()) return;
  const std::set<std::string> registry_ids = SpaceIdsOf(profile->GetPrefs());
  for (BrowserWindowInterface* browser : ProfileWindows(profile)) {
    TabStripModel* model = browser->GetTabStripModel();
    std::vector<base::WeakPtr<content::WebContents>> contents;
    std::vector<std::string> spaces;
    for (int i = 0; i < model->count(); ++i) {
      contents.push_back(model->GetWebContentsAt(i)->GetWeakPtr());
      spaces.push_back(TabSpace(model->GetWebContentsAt(i)));
    }
    std::vector<base::WeakPtr<content::WebContents>> closing;
    bool rehomed = false;
    for (const size_t i : TabsOfDeadSpaces(dead, registry_ids, spaces)) {
      // A page or a pin the person made in a Space whose move a start took back, restored only now: it goes to Home. So does a Favorite made in the Space: no move carries one.
      if (!DeadTabStays(profile->GetPrefs()->GetDict(kDeadSpaceCopiesPref), spaces[i], TabArchiveIdentity(contents[i].get()), IsFavorite(contents[i].get()))) {
        // (a copy that somebody typed into before the browser went away stays, as a page of its own)
        auto* tab = tabs::TabInterface::MaybeGetFromContents(contents[i].get());
        const std::string home = SpaceToRehomeInto(SpaceIdsInOrder(profile->GetPrefs()), spaces[i]);
        if (tab && !home.empty() && MayHaveTypedText(tab)) {
          RenewIdentity(contents[i].get());
          SetTabSpace(contents[i].get(), home);
          SetTabFolder(contents[i].get(), std::string());
          rehomed = true;
        } else {
          closing.push_back(contents[i]);
        }
      } else if (const std::string home = SpaceToRehomeInto(SpaceIdsInOrder(profile->GetPrefs()), spaces[i]); !home.empty()) {
        SetTabSpace(contents[i].get(), home);
        SetTabFolder(contents[i].get(), std::string());
        rehomed = true;
      }
    }
    // A pin a move did not carry is kept in Home under the identity its old tab in the session still has: the tab closes, the pin stays. Every saved record is asked, the open tabs' too: that
    // old tab holds the identity.
    std::vector<std::pair<std::string, std::string>> pins;
    for (const RetainedPin& pin : SavedProfilePins(profile)) pins.emplace_back(pin.identity, pin.space);
    CloseCopies(profile, closing, PinsKeptInLivingSpaces(pins, registry_ids));
    if (rehomed) RefreshAll();
  }
}

// Watches every window of every Profile: a window that is created, and any tab that is inserted in one (a session restore adds them after the window exists), has its Profile swept once, at the end of
// the turn. Nothing is polled.
class DeadSpaceWatcher : public BrowserCollectionObserver, public TabStripModelObserver {
 public:
  static DeadSpaceWatcher* Get() {
    static DeadSpaceWatcher* watcher = new DeadSpaceWatcher();  // (lives as long as the browser)
    return watcher;
  }
  // Starts watching (once) the windows there are and the ones that come, and sweeps every loaded Profile now.
  void Start() {
    if (!started_) {
      started_ = true;
      if (GlobalBrowserCollection* browsers = GlobalBrowserCollection::GetInstance()) {
        browsers_observation_.Observe(browsers);
        browsers->ForEach([&](BrowserWindowInterface* browser) {
          Watch(browser);
          return true;
        });
      }
    }
    if (auto* manager = g_browser_process->profile_manager()) {
      for (Profile* profile : manager->GetLoadedProfiles()) ScheduleSweep(profile);
    }
  }
  void ScheduleSweepAfter(const base::FilePath& path, base::TimeDelta delay) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce([](base::WeakPtr<DeadSpaceWatcher> self, base::FilePath path) {
                     if (self) self->ScheduleSweep(LoadedProfile(path));
                   }, weak_factory_.GetWeakPtr(), path),
        delay);
  }
  void ScheduleSweep(Profile* profile) {
    if (!profile || !pending_.insert(profile->GetPath()).second) return;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(&DeadSpaceWatcher::Sweep, weak_factory_.GetWeakPtr(), profile->GetPath()));
  }

  // BrowserCollectionObserver:
  void OnBrowserCreated(BrowserWindowInterface* browser) override {
    Watch(browser);
    ScheduleSweep(browser->GetProfile());
  }
  // TabStripModelObserver:
  void OnTabStripModelChanged(TabStripModel* model, const TabStripModelChange& change, const TabStripSelectionChange&) override {
    if (change.type() == TabStripModelChange::kInserted) ScheduleSweep(model->profile());
  }
  void OnTabStripModelDestroyed(TabStripModel* model) override { observed_.erase(model); }

 private:
  DeadSpaceWatcher() = default;
  void Watch(BrowserWindowInterface* browser) {
    TabStripModel* model = browser->GetTabStripModel();
    if (model && observed_.insert(model).second) model->AddObserver(this);
  }
  void Sweep(base::FilePath path) {
    pending_.erase(path);
    Profile* profile = LoadedProfile(path);
    SweepDeadSpacesIn(profile);
  }
  bool started_ = false;
  std::set<raw_ptr<TabStripModel>> observed_;
  std::set<base::FilePath> pending_;
  base::ScopedObservation<GlobalBrowserCollection, BrowserCollectionObserver> browsers_observation_{this};
  base::WeakPtrFactory<DeadSpaceWatcher> weak_factory_{this};
};
// Every Profile has at least one Space, as in Arc. A Profile made with "Add Profile" starts with an empty registry (the sidebar made it only when something needed it), and a Profile with none has no
// Space title row, no inline Create Space form, and, to phone and Mac sync, a made-up "Home" that the Hub's other Macs cannot put anything in (a real two-Mac run, 2026-12-06: a page pinned in a
// new Profile never reached the Mac that added it, and nothing it pinned there came back). So the first window of a regular Profile gives it its first Space, named as every Profile's first Space is.
// Nothing else is touched: a registry that has Spaces, or that cannot be written or read, is left as it is; Incognito and Guest have no Spaces.
}  // namespace

std::string GiveProfileItsFirstSpace(Profile* profile, std::string_view why, std::optional<bool> stand_in) {
  if (!profile || !profile->IsRegularProfile()) return {};
  PrefService* prefs = profile->GetPrefs();
  if (!prefs || !HasWritableWorkspaceRegistry(prefs)) return {};
  if (!prefs->GetDict(kWorkspaceRegistryPref).empty()) return ResolveSpaceID(prefs->GetDict(kWorkspaceRegistryPref), "");  // it has its Spaces
  // The decision below needs the Profile's id, which the id service settles when the Profile is loaded (a file or a link may give it back): the first window waits for it, but not for long (a Profile that is
  // waiting for the links of a pairing gets its Home all the same, as a Profile with no history).
  if (!stand_in && why == "window" && prefs->GetString(kProfileSyncIdPref).empty() && (!profile->IsNewProfile() || phone_sync::ProfileHadIdFile(profile))) {
    const auto again = [](base::WeakPtr<Profile> weak, std::string_view why) { if (weak) GiveProfileItsFirstSpace(weak.get(), why); };
    phone_sync::WhenProfileHasId(profile, base::BindOnce([](base::WeakPtr<Profile> weak, bool ok) { if (ok && weak) GiveProfileItsFirstSpace(weak.get(), "after-id"); }, profile->GetWeakPtr()));
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(again, profile->GetWeakPtr(), "no-id-in-time"), base::Seconds(5));
    return {};
  }
  base::DictValue registry;
  if (!InitializeWorkspaceRegistry(registry)) return {};
  const base::ListValue* spaces = registry.FindList("spaces");
  const std::string* home = spaces && !spaces->empty() && spaces->front().is_dict() ? spaces->front().GetDict().FindString("id") : nullptr;
  const std::string home_id = home ? *home : std::string();
  // A Profile that has been read for the Hub before (it has its sync id) and has lost its Spaces (not deleted: no mark says so) gets a stand-in Home: not sent while it is untouched, and bound to the first Space
  // the Hub has for the Profile (stand_in_binding: phone_sync_collector.cc BindStandIns), so that it is not made a second Home on every computer (docs/plans/removals-without-questions.md, 7.9).
  // A caller that knows better (a Profile that is being linked) says so with `stand_in`.
  const bool has_sync_id = !prefs->GetString(kProfileSyncIdPref).empty() && (!profile->IsNewProfile() || phone_sync::ProfileHadIdFile(profile));  // (an id made for a Profile that is new now is no history; one made for an older Profile that never had a window or Spaces is taken for history here, so its first Home is a stand-in until the person touches it or it is bound: harmless, but to be told apart when the id service says whether it made the id)
  const bool removed_on_purpose = prefs->GetBoolean(kProfileSpacesRemovedPref);
  if (stand_in) {
    if (*stand_in) registry.FindList("spaces")->front().GetDict().Set(kSpaceStandInKey, true);
  } else {
    MarkStandInIfSpacesWereLost(registry, has_sync_id, removed_on_purpose);
  }
  const bool marked = IsStandInSpaceRecord(registry.FindList("spaces")->front().GetDict());
  // The pins the Profile kept from before are not the person's pins in the stand-in, wherever they are put (the session, the kept pins that come back): none of them makes it theirs.
  if (marked) {
    std::set<std::string> carried;
    for (const RetainedPin& pin : DecodeKeptPins(prefs->GetList(kKeptPinsPref))) if (!pin.favorite) carried.insert(pin.identity);
    NoteStandInInheritedPins(registry, home_id, carried);
  }
  const std::string removed = prefs->GetString(kProfileRemovedSpacePref);
  prefs->SetDict(kWorkspaceRegistryPref, std::move(registry));
  prefs->ClearPref(kProfileSpacesRemovedPref);  // it has a Space again: sync reads it as any Profile
  prefs->ClearPref(kProfileRemovedSpacePref);
  // What the Space that was deleted left in the Profile's Archive (it stayed under that Space's id, which no Space has now) is now the new Home's, so the Profile's own Archived Tabs lists it once the Profile is in use again.
  if (!removed.empty() && !home_id.empty() && removed != home_id) MoveArchiveOfSpace(profile, removed, home_id, /*take_unopened=*/false);
  const base::DictValue line = base::DictValue().Set("event", "first-space").Set("why", std::string(why)).Set("space", home_id).Set("standIn", marked).Set("hasSyncId", has_sync_id).Set("removedOnPurpose", removed_on_purpose);
  phone_sync::TraceHomeEvent(line.Clone());
  return home_id;
}

namespace {

class FirstSpaceGuard : public BrowserCollectionObserver {
 public:
  static FirstSpaceGuard* Get() {
    static FirstSpaceGuard* guard = new FirstSpaceGuard();  // (lives as long as the browser)
    return guard;
  }
  void Start() {
    if (started_) return;
    started_ = true;
    if (GlobalBrowserCollection* browsers = GlobalBrowserCollection::GetInstance()) {
      observation_.Observe(browsers);
      browsers->ForEach([&](BrowserWindowInterface* browser) {
        Give(browser);
        return true;
      });
    }
  }
  // BrowserCollectionObserver:
  void OnBrowserCreated(BrowserWindowInterface* browser) override { Give(browser); }

 private:
  FirstSpaceGuard() = default;
  static void Give(BrowserWindowInterface* browser) {
    if (browser->GetType() == BrowserWindowInterface::TYPE_NORMAL) GiveProfileItsFirstSpace(browser->GetProfile(), "window");
  }
  bool started_ = false;
  base::ScopedObservation<GlobalBrowserCollection, BrowserCollectionObserver> observation_{this};
};

void StartDeadSpaceSweep() {
  DeadSpaceWatcher::Get()->Start();
  FirstSpaceGuard::Get()->Start();
  StartOrphanDraftSweeper();  // (the drafts of a session that ended with its Create a Space panel open)
}
void DeadTabClosing::Again() { DeadSpaceWatcher::Get()->ScheduleSweepAfter(profile_, kSweepAgainAfter); }

// The pages a move made in the receiving Profile, by identity: each as it was then.
struct MadeCopy {
  int tab = 0;        // the very tab
  std::string kept;   // a pin as the Profile keeps it (PinAsKept)
  std::string shown;  // the address
  std::string rest;   // where it is and what it is called, and whether anybody has used it
};
struct MadeCopies {
  std::map<std::string, MadeCopy> pages;
  std::set<int> before;  // the tabs with one of these identities that were there already
};
std::string PinAsKept(const std::string& space, const std::string& folder, const std::string& url, const std::u16string& name, const std::u16string& emoji) {
  return base::JoinString({space, folder, GURL(url).spec(), base::UTF16ToUTF8(name), base::UTF16ToUTF8(emoji)}, "\n");
}
MadeCopy CopyAsItIs(BrowserWindowInterface* browser, tabs::TabInterface* tab);
// Whether a copy is as it was made: where it was put, on its own page (or on where that page's address leads by itself), and used by nobody. Its neighbours, and the split view it is in, say nothing of that.
bool CopyIsAsMade(BrowserWindowInterface* browser, tabs::TabInterface* tab, const MadeCopy& made) {
  const MadeCopy now = CopyAsItIs(browser, tab);
  auto* entry = tab->GetContents()->GetController().GetVisibleEntry();
  return now.rest == made.rest && (now.shown == made.shown || (entry && entry->GetOriginalRequestURL().spec() == made.shown));
}
// Every window of a Profile gives up the pages a move made in it that are as they were made (the very tabs, and the copies its other windows got of a pin), and the Profile does not keep the pins it added: a move
// that stops after its pages arrived leaves them in one Profile only. A page or a pin the person made meanwhile has another identity and is not touched here. Nor is one that somebody has used, gone on from or put
// elsewhere since, one with typed text, or one that was there before: it gets an identity of its own (its old one is that of the page the old Profile keeps) and is the person's from then on. True when somebody used one.
bool TakeBackCopies(Profile* receiving, const std::set<std::string>& moved, const MadeCopies& made) {
  if (made.pages.empty()) return false;
  FlushPinSync();  // what waits to be noted of these pins is noted before they are forgotten: noted after, it would save them again
  bool stays = false;
  std::vector<base::WeakPtr<content::WebContents>> closing;
  std::set<std::string> with_a_tab;
  for (auto* browser : ProfileWindows(receiving)) {
    for (auto* tab : *browser->GetTabStripModel()) {
      content::WebContents* contents = tab->GetContents();
      const std::string identity = TabArchiveIdentity(contents);
      if (!moved.contains(identity)) continue;
      with_a_tab.insert(identity);
      const int handle = tab->GetHandle().raw_value();
      const bool was_there = made.before.contains(handle);
      const auto as_made = made.pages.find(identity);
      if (as_made != made.pages.end() && (as_made->second.tab == handle || (tab->IsPinned() && !was_there)) && !MayHaveTypedText(tab) && CopyIsAsMade(browser, tab, as_made->second)) {
        ForgetPinWhenClosed(contents, removals::Why::kMoveTakenBack);
        closing.push_back(contents->GetWeakPtr());
        continue;
      }
      RenewIdentity(contents);
      ForgetQueuedPinReports(receiving, identity);  // (an edit made just before would bring the old one back)
      if (tab->IsPinned()) NotifyPinChanged(contents, PinChangeKind::kEdit);
      stays |= !was_there;
    }
  }
  CloseCopies(receiving, closing);
  if (const std::optional<std::vector<RetainedPin>> kept = RetainedProfilePins(receiving)) {
    for (RetainedPin pin : *kept) {
      if (!moved.contains(pin.identity)) continue;
      ForgetRetainedPin(receiving, pin.identity, removals::Why::kMoveTakenBack);
      // (one that no window has any more, and that somebody changed or put elsewhere before its window closed)
      const auto as_made = made.pages.find(pin.identity);
      if (with_a_tab.contains(pin.identity) || (as_made != made.pages.end() && as_made->second.kept == PinAsKept(pin.space, pin.folder, pin.url, pin.name, pin.emoji))) continue;
      ForgetQueuedPinReports(receiving, pin.identity);
      pin.identity = base::Uuid::GenerateRandomV4().AsLowercaseString();
      RetainPin(receiving, pin);
      stays = true;
    }
  }
  RefreshAll();
  return stays;
}

// What a move that is taken back leaves in Space `from` of the receiving Profile. What the move added (`moved`: the identities of the pages it carried) is closed and forgotten here as well (a path that
// stops without the in-process take-back, the watchdog, reaches this first: a copy of what the old Profile still has must not turn up in Home); what is left is the person's (a pin or a page made in the
// Space while the move waited) and goes to Space `to`, out of its folder, kept and not closed.
void RehomeLeftovers(Profile* profile, const std::string& from, const std::string& to, const std::set<std::string>& moved, const MadeCopies& made, bool* stays) {
  if (to.empty()) return;
  *stays |= TakeBackCopies(profile, moved, made);
  if (made.pages.empty()) {
    // A start's repair knows the pages by the entry's list only: the sweep closes them under the dead id, and what the Profile keeps of them goes here.
    FlushPinSync();
    if (const std::optional<std::vector<RetainedPin>> kept = RetainedProfilePins(profile)) {
      for (const RetainedPin& pin : *kept)
        if (pin.space == from && moved.contains(pin.identity)) ForgetRetainedPin(profile, pin.identity, removals::Why::kMoveTakenBack);
    }
  }
  // Only what the move did not add, by identity: a page of the move whose close is waiting (its page asked whether to leave, and the person said Stay) is still in the Space, and is NOT kept in Home
  // beside the original the old Profile still has. It keeps the Space's id, which is dead now, so the sweep closes it again (it asks again, as the first close did).
  for (BrowserWindowInterface* browser : ProfileWindows(profile)) {
    const std::vector<tabs::TabInterface*> in_space = SpaceTabs(browser, from);
    std::vector<std::string> identities;
    for (tabs::TabInterface* tab : in_space) identities.push_back(TabArchiveIdentity(tab->GetContents()));
    for (const size_t i : TabsLeftByAMove(identities, moved)) {
      SetTabSpace(in_space[i]->GetContents(), to);
      SetTabFolder(in_space[i]->GetContents(), std::string());  // the folders of the Space go with it
    }
  }
  RehomeRetainedPins(profile, from, to, moved);
}

// Records a Space's id as dead in a Profile and sweeps it (SweepDeadSpacesIn). `copied`: what a move that is taken back had copied into it; null for one the Profile has lost.
void MarkSpaceDead(Profile* profile, const std::string& id, const std::set<std::string>* copied = nullptr) {
  PrefService* prefs = profile->GetPrefs();
  base::DictValue copies = prefs->GetDict(kDeadSpaceCopiesPref).Clone();
  copies.Remove(id);
  if (copied) {
    base::ListValue identities;
    for (const std::string& identity : *copied) identities.Append(identity);
    copies.Set(id, std::move(identities));
  }
  prefs->SetDict(kDeadSpaceCopiesPref, std::move(copies));
  base::ListValue list;
  for (const std::string& dead : DeadSpacesAfterRollback(DeadSpaces(prefs), id)) list.Append(dead);
  prefs->SetList(kDeadSpacesPref, std::move(list));
  StartDeadSpaceSweep();
  DeadSpaceWatcher::Get()->ScheduleSweep(profile);
}

// Where what a Space being removed keeps in its Profile goes: the first other Space, or a Home made for it. "" when none can be made.
std::string HomeBesides(PrefService* prefs, const std::string& removed) {
  const std::string home = SpaceToRehomeInto(SpaceIdsInOrder(prefs), removed);
  if (!home.empty()) return home;
  auto with_home = prefs->GetDict(kWorkspaceRegistryPref).Clone();
  const std::optional<std::string> created = CreateSpace(with_home, u"Home");
  if (!created) return std::string();
  prefs->SetDict(kWorkspaceRegistryPref, std::move(with_home));
  return *created;
}

// The Space a move wrote into the receiving Profile's registry, taken out again (its folders with it) by the id it has there: a move that did not finish leaves the old Profile's Space as
// it was. True when the receiving Profile no longer has it (or never had it) in memory; false when it could not be written.
// `stays`: a page somebody used stays in the receiving Profile.
bool UndoAdoption(const base::FilePath& target, const std::string& adopted, const std::set<std::string>* moved, const MadeCopies& made, bool* stays) {
  Profile* profile = LoadedProfile(target);
  if (adopted.empty()) return true;
  if (!profile || !CanEditSpaces(profile)) return false;
  PrefService* prefs = profile->GetPrefs();
  if (!FindSpace(prefs, adopted)) return true;
  // What the move did not add to the Space (a pin or a page the person made in it while the move waited) is KEPT: it goes to the Profile's Home, and is not left with the id of a Space that is
  // about to be dead (a tab with a dead id is what the sweep closes). A Profile whose only Space is the adopted one (a new Profile) gets its Home first, so that there is somewhere to keep it, and only
  // then is the id dead. `moved` is what the move carried (in this process, or listed in its journal entry): its copies are closed and forgotten, the rest is kept, also what the Profile's session
  // restores later. An entry of an earlier build has no list (`moved` is null): nothing is kept, and the sweep closes what is restored under the dead id.
  if (moved) {
    const std::string home = HomeBesides(prefs, adopted);
    if (home.empty()) return false;
    RehomeLeftovers(profile, adopted, home, *moved, made, stays);
  }
  auto registry = prefs->GetDict(kWorkspaceRegistryPref).Clone();
  auto folders = prefs->GetDict(kSidebarFoldersPref).Clone();
  if (!RemoveSpace(registry, folders, adopted, /*allow_last=*/true)) return false;
  if (!folders.empty() || !prefs->GetDict(kSidebarFoldersPref).empty()) SetSidebarFolders(prefs, std::move(folders), removals::Why::kMoveTakenBack);
  SetSpaceRegistry(prefs, std::move(registry), removals::Why::kMoveTakenBack);
  // In the same write: the Space's id is dead. Its pins may be in the Profile's session already (its timer, or the forced write), and a tab restored with a Space the registry does not have is shown
  // in Home: the sweep closes them (SweepDeadSpaces), so a move taken back leaves no duplicates of what the old Profile still has.
  MarkSpaceDead(profile, adopted, moved);
  // The pins forgotten and rehomed above are in this write too: left to their own later one, a crash in between would bring the copies back into Home.
  FlushPinSync();
  return true;
}

// A move is written down in Local State from before the receiving Profile has the Space until the old Profile has lost it and that is on disk, so that a browser that quit or crashed in
// between can put it right at the next start (RepairInterruptedSpaceMoves). The entry names the Space under both of its ids.
void WriteMoveJournal(const MoveJournalEntry& entry) {
  auto* local = g_browser_process->local_state();
  if (!local) return;
  ScopedListPrefUpdate update(local, kPendingSpaceMovesPref);
  update->Append(MoveJournalDict(entry));
}
// The entry's final mark, set or taken off, in Local State and in `entry` (profile_delete_policy.h: the point of no return).
void MarkMoveFinal(MoveJournalEntry& entry, bool final) {
  auto* local = g_browser_process->local_state();
  if (!local) return;
  ScopedListPrefUpdate update(local, kPendingSpaceMovesPref);
  if (MarkMoveEntry(*update, entry, final)) entry.final = final;
}
// An entry as it was written (profile_delete_policy.h: ParseMoveJournalEntry: typed; one from an earlier build has no adopted id and holds the Space under the one id).
std::optional<MoveJournalEntry> ReadMoveJournalEntry(const base::Value& value) {
  return ParseMoveJournalEntry(value);
}
void ClearMoveJournal(const MoveJournalEntry& entry) {
  auto* local = g_browser_process->local_state();
  if (!local) return;
  ScopedListPrefUpdate update(local, kPendingSpaceMovesPref);
  update->EraseIf([&](const base::Value& value) {
    const std::optional<MoveJournalEntry> written = ReadMoveJournalEntry(value);
    return written && *written == entry;
  });
}

// The Hub ids of the Space, its folders and its pins go with it to the receiving Profile only when the move is final (the entry's mark is on disk) and before the old Profile loses the Space, so that
// nothing is noted as removed there while its Hub id is still bound there; a start that finishes a move moves them then. A move that is taken back must leave the old Profile's ids as they were.
void NoteMovedWithin(phone_sync::MovedSpace moved, base::OnceCallback<void(IdsTransfer)> then) {
  // The first answer counts: phone sync's, or that nothing began in time. Then nothing of it is written later either, since sync goes on with both copies there (MoveClaim); a write that has begun is waited for.
  auto once = std::make_shared<base::OnceCallback<void(IdsTransfer)>>(std::move(then));
  auto claim = std::make_shared<phone_sync::MoveClaim>();
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE,
      base::BindOnce(
          [](std::shared_ptr<base::OnceCallback<void(IdsTransfer)>> once, std::shared_ptr<phone_sync::MoveClaim> claim) {
            if (*once && claim->GiveUp()) std::move(*once).Run(IdsTransfer::kNoAnswer);
          },
          once, claim),
      kMoveIdsWait);
  phone_sync::PhoneSync::Get()->NoteMovedSpace(std::move(moved),
                                               base::BindOnce(
                                                   [](std::shared_ptr<base::OnceCallback<void(IdsTransfer)>> once, IdsTransfer result) {
                                                     if (*once) std::move(*once).Run(result);
                                                   },
                                                   once),
                                               claim);
}
// The ids of a move the old Profile keeps the Space of after all, made its own again as far as that goes. `then` hears whether there is nothing more to wait for: read back as its own, or the ids file
// cannot be read (as for the way there: AfterIdsTransfer). False: not saved, or no answer.
void GiveHubIdsBack(const MoveJournalEntry& entry, base::OnceCallback<void(bool)> then = base::DoNothing()) {
  const std::optional<phone_sync::MovedSpace> moved = phone_sync::MovedSpaceFromJson(entry.binding);
  if (!moved || moved->hubs.empty()) {
    std::move(then).Run(true);
    return;
  }
  NoteMovedWithin(phone_sync::ReversedMove(*moved), base::BindOnce(
                      [](base::OnceCallback<void(bool)> then, IdsTransfer result) { std::move(then).Run(AfterIdsTransfer(result, /*can_give_back=*/false) == AfterIds::kGoOn); }, std::move(then)));
}
void TransferHubIds(const MoveJournalEntry& entry, base::OnceCallback<void(IdsTransfer)> then) {
  if (entry.binding.empty()) {
    std::move(then).Run(IdsTransfer::kSaved);  // nothing of it was ever sent
    return;
  }
  std::optional<phone_sync::MovedSpace> moved = phone_sync::MovedSpaceFromJson(entry.binding);
  if (!moved) {
    // No start can ever read them, and an entry kept for them would hold the Space for good. The move goes on without them: the receiving Profile's are new ones on
    // the Hub, and its old copy may come back in the old Profile.
    LOG(ERROR) << "a Space move's Hub ids cannot be read; it goes on without them";
    std::move(then).Run(IdsTransfer::kUnreadable);
    return;
  }
  // Replies when the ids file has been read back and holds the move: the old Profile loses nothing before that.
  NoteMovedWithin(std::move(*moved), std::move(then));
}

// Every address a Profile's pages are shown at or kept under: the tabs of ALL its windows, of any kind (a window, a popup, an app window), by the address they show and the one they are saved
// under; the pins it keeps with no window; the pins an import has recorded and not made yet. A saved page (snapshot) whose viewer address is among them is held by the Profile.
std::vector<std::string> SnapshotAddressesOf(Profile* profile) {
  std::vector<std::string> addresses;
  if (!profile) return addresses;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
    if (browser->GetProfile() != profile) return true;
    if (TabStripModel* model = browser->GetTabStripModel()) {
      for (int i = 0; i < model->count(); ++i) {
        content::WebContents* contents = model->GetWebContentsAt(i);
        addresses.push_back(contents->GetVisibleURL().spec());
        addresses.push_back(SavedURL(contents).spec());
      }
    }
    return true;
  });
  if (const std::optional<std::vector<RetainedPin>> kept = RetainedProfilePins(profile)) {
    for (const RetainedPin& pin : *kept) addresses.push_back(pin.url);
  }
  if (PrefService* prefs = profile->GetPrefs()) {
    for (const std::string& space : SpaceIdsOf(prefs)) {
      for (const ImportedPin& pin : PendingSpacePins(profile, space)) addresses.push_back(pin.url);
    }
  }
  return addresses;
}

// How many saved pages (snapshots) a Space holds: in a tab of it (a pin or a Today tab, in any window), in a pin the Profile keeps for it, or in a pin an import recorded for it. A snapshot is a file in
// the Profile's own folder that the viewer reads from the Profile it is open in, so a Space that holds one is not moved (profile_delete_policy.h: MayMoveSpaces).
size_t SnapshotsInSpaceOf(Profile* profile, const std::string& space_id) {
  std::vector<std::string> addresses;
  for (BrowserWindowInterface* browser : ProfileWindows(profile)) {
    for (tabs::TabInterface* tab : SpaceTabs(browser, space_id)) {
      addresses.push_back(tab->GetContents()->GetVisibleURL().spec());
      addresses.push_back(SavedURL(tab->GetContents()).spec());
    }
  }
  if (const std::optional<std::vector<RetainedPin>> kept = RetainedProfilePins(profile)) {
    for (const RetainedPin& pin : *kept) {
      if (pin.space == space_id) addresses.push_back(pin.url);
    }
  }
  for (const ImportedPin& pin : PendingSpacePins(profile, space_id)) addresses.push_back(pin.url);
  return SnapshotIdsShownBy(addresses).size();
}

// The imported pages of a Profile (of one Space, or "" for all of them) that were never opened: a Today page or a pin an import recorded that is not a tab yet. They are in the Profile's list of
// imported pages only, and a move retires that list's records of the Space, so the page would be in neither Profile: a Space that has one is not moved (profile_delete_policy.h: MayMoveSpaces).
std::set<std::string> UnopenedImportedIds(Profile* profile, std::string_view space) {
  const base::DictValue& library = profile->GetPrefs()->GetDict(kImportedLibraryPref);
  if (library.empty() || !IsValidImportedLibrary(library)) return {};
  std::set<std::string> live;
  for (BrowserWindowInterface* browser : ProfileWindows(profile)) {
    for (tabs::TabInterface* tab : *browser->GetTabStripModel()) live.insert(TabArchiveIdentity(tab->GetContents()));
  }
  // The Profile's count (no Space named) is of the Spaces it has: a page left over from a deleted Space is no Space's, and no Space can open or remove it.
  std::set<std::string> spaces;
  if (const base::ListValue* list = profile->GetPrefs()->GetDict(kWorkspaceRegistryPref).FindList("spaces"))
    for (const base::Value& entry : *list)
      if (const base::DictValue* dict = entry.GetIfDict())
        if (const std::string* id = dict->FindString("id")) spaces.insert(*id);
  return UnopenedImportedPages(library, space, live, space.empty() && !spaces.empty() ? &spaces : nullptr);
}

void HoldRowMoveForQa(std::string_view step);
// The old Profile loses a Space that is another Profile's now (the move is final and its Hub ids are moved), in one task and so in one write of its Preferences: the registry and folders without it,
// its pages closed, its saved pins forgotten, and its id dead, so that a tab of it the session file still has is swept when it is restored. False when it cannot be taken out.
// The Space, its folders and pins live on under the same Hub ids in the other Profile, so none of this is a deletion, and none is noted. That also when the move went on without them: they may be bound
// later (PhoneSync::ApplyMovedSpaces), and a deletion noted now would then be one of the Space that lives on. At worst the Hub's copy comes back in this Profile, and nothing is lost.
bool LoseSpace(Profile* source, const std::string& space, const std::vector<base::WeakPtr<content::WebContents>>& closing) {
  constexpr removals::Why why = removals::Why::kSameIdElsewhere;
  PrefService* prefs = source->GetPrefs();
  if (FindSpace(prefs, space)) {
    auto registry = prefs->GetDict(kWorkspaceRegistryPref).Clone();
    auto folders = prefs->GetDict(kSidebarFoldersPref).Clone();
    if (!RemoveSpace(registry, folders, space, /*allow_last=*/true)) return false;
    std::vector<BrowserWindowInterface*> showing;
    for (auto* browser : ProfileWindows(source))
      if (ActiveSpace(browser) == space) showing.push_back(browser);
    if (!folders.empty() || !prefs->GetDict(kSidebarFoldersPref).empty())
      SetSidebarFolders(prefs, std::move(folders), why);
    // The first REAL Space (RemoveSpace guarantees one): a window never goes into a draft another window is still making.
    const std::string first = MainSpaceExcept(registry, "");
    SetSpaceRegistry(prefs, std::move(registry), why);
    // Windows that showed it open another Space before its tabs close, so
    // they keep a tab.
    for (auto* browser : showing) SwitchSpace(browser, first);
  }
  std::set<std::string> went;
  for (const auto& contents : closing)
    if (contents) went.insert(TabArchiveIdentity(contents.get()));
  CloseTabs(closing, why);
  HoldRowMoveForQa("space-closed");
  RetireImportedSpace(source, space, {}, why);
  // Pins the Profile keeps for it that no window holds now (their window closed) leave with it too.
  ForgetRetainedPins(source, space, {}, why);
  MarkSpaceDead(source, space);
  // The pins it keeps are written with the Space's loss, not a moment later: a browser that ends in between would bring them back. (An edit still queued would make one its own again.)
  for (const std::string& identity : went) ForgetQueuedPinReports(source, identity);
  FlushPinSync();
  RefreshAll();
  return true;
}

// The address a move takes a tab to be at: a pin's saved one, else the one it shows.
GURL PageAddress(tabs::TabInterface* tab) {
  content::WebContents* contents = tab->GetContents();
  return tab->IsPinned() && SavedURL(contents).is_valid() ? SavedURL(contents) : contents->GetVisibleURL();
}
// A New Tab or an internal page in Today: a copy leaves it behind, and it closes with the Space, as it always did.
bool LeftBehindByAMove(tabs::TabInterface* tab) {
  const GURL url = PageAddress(tab);
  return PageInAMove(tab->IsPinned(), url.SchemeIsHTTPOrHTTPS(), IsSavablePinURL(url)) == MovePage::kLeftBehind;
}
// The pages of a Space as a Profile has them: its windows' tabs and the pins it keeps.
std::vector<MovePageSeen> PagesOf(Profile* profile, const std::string& space) {
  std::vector<MovePageSeen> pages;
  for (auto* browser : ProfileWindows(profile)) {
    for (auto* tab : SpaceTabs(browser, space)) {
      content::WebContents* contents = tab->GetContents();
      pages.push_back({TabArchiveIdentity(contents), DisplaySpec(PageAddress(tab)), tab->IsPinned() ? PinPageTitle(contents) : base::UTF16ToUTF8(contents->GetTitle())});
    }
  }
  if (const auto kept = RetainedProfilePins(profile)) {
    for (const RetainedPin& pin : *kept)
      if (pin.space == space) pages.push_back({pin.identity, DisplaySpec(GURL(pin.url)), pin.title});
  }
  return pages;
}

// Before LoseSpace: the tabs of the Space the receiving Profile has (`moved`) are returned to be closed; any other goes to the old Profile's Home, and so do the pins kept for the Space that are not
// among `moved_pins`.
std::vector<base::WeakPtr<content::WebContents>> KeepWhatDidNotMove(Profile* source, const std::string& space, const std::set<std::string>& moved_pins,
                                                                   const std::function<bool(tabs::TabInterface*)>& moved) {
  std::vector<base::WeakPtr<content::WebContents>> closing;
  std::vector<tabs::TabInterface*> staying;
  for (auto* browser : ProfileWindows(source)) {
    for (auto* tab : SpaceTabs(browser, space)) {
      if (moved(tab)) closing.push_back(tab->GetContents()->GetWeakPtr());
      else staying.push_back(tab);
    }
  }
  PrefService* prefs = source->GetPrefs();
  std::string home = SpaceToRehomeInto(SpaceIdsInOrder(prefs), space);
  // (A pin the Profile keeps with no tab needs the Home as much as a tab does.)
  bool kept_pin = false;
  if (const auto kept = RetainedProfilePins(source))
    kept_pin = std::ranges::any_of(*kept, [&](const RetainedPin& pin) { return RehomeKeptPin(pin.identity, pin.space, space, moved_pins); });
  if (home.empty() && (!staying.empty() || kept_pin)) home = HomeBesides(prefs, space);
  if (home.empty()) return closing;
  for (tabs::TabInterface* tab : staying) {
    SetTabSpace(tab->GetContents(), home);
    SetTabFolder(tab->GetContents(), std::string());  // the folders of the Space go with it
    // (A page that moved and stays here too, for what was typed into it, is a page of its own: its old identity is the other Profile's now.)
    if (const std::string identity = TabArchiveIdentity(tab->GetContents()); moved_pins.contains(identity)) {
      RenewIdentity(tab->GetContents());
      ForgetQueuedPinReports(source, identity);
      if (tab->IsPinned()) NotifyPinChanged(tab->GetContents(), PinChangeKind::kEdit);
    }
  }
  RehomeRetainedPins(source, space, home, moved_pins);
  return closing;
}

// A start finishes a final move. A page the move did not carry (made in the Space after its Hub ids could not be saved) stays in the old Profile.
bool FinishOldProfile(Profile* source, Profile* receiving, const MoveJournalEntry& entry) {
  const std::set<std::string> went = PagesThatWent(entry.copied, PagesOf(source, entry.space), receiving ? PagesOf(receiving, entry.adopted) : std::vector<MovePageSeen>());
  const auto closing = KeepWhatDidNotMove(source, entry.space, went, [&](tabs::TabInterface* tab) { return went.contains(TabArchiveIdentity(tab->GetContents())) || LeftBehindByAMove(tab); });
  return LoseSpace(source, entry.space, closing);
}

// Everything a move needs to be ended, by value: it outlives the move (the commits it waits for are answered later) and must not name it.
struct Settlement {
  MoveJournalEntry journal;
  MoveWrites writes;
  base::FilePath source, target;
  std::string key;
  uint64_t hold = 0;
  MoveSpaceDone done;
  Window from, shown;  // the window the move started from, and the one that took over from it
  bool keep_journal = false;  // the move is final and could not be finished: nothing is undone and the entry stays for the next start
  std::optional<std::set<std::string>> moved;  // the identities of the pages the move carried: known to a move that stops in this process, not to the start's repair
  std::u16string note;  // said to the person when the move is over and was taken back, in the window it started from (it would be hidden while the move is being taken back)
  MadeCopies made;  // those pages as they were made in the receiving Profile
  bool a_copy_stays = false;  // one of them that somebody has used stays there
};
std::u16string ProfileShownName(const base::FilePath& path);

void CompleteMove(std::shared_ptr<Settlement> s, bool ok) {
  if (!s->key.empty()) MovesInProgress().End(s->key);
  if (s->hold) phone_sync::PhoneSync::Get()->EndSpaceMove(s->hold);
  // The person is told, and whoever waits, in the window the move started from: once that is the one on the screen again (a note over a window that is on its way out goes with it).
  auto tell = base::BindOnce(
      [](std::shared_ptr<Settlement> s, bool ok) {
        if (!ok && s->a_copy_stays && !s->keep_journal) {
          s->note = (s->note.empty() ? u"It could not be saved in " + ProfileShownName(s->target) + u"." : s->note) + u" A page you used there stays open in " + ProfileShownName(s->target) + u".";
        }
        // A move that stopped with no word of its own (a file that could not be written) is said all the same: the person asked for it. Not while the browser quits.
        if (!ok && s->note.empty() && !s->done && !g_browser_process->IsShuttingDown()) {
          s->note = u"Something stopped the move, so the Space stays where it is. Try again. If it happens again, make sure the disk is not full.";
        }
        // The person who asked from a menu is told why (who waits for an answer is given it, and says it).
        // A move left for the next start is not taken back: the person stays where the Space is now, and is told there.
        const Window& at = s->keep_journal && s->shown ? s->shown : s->from;
        if (!ok && !s->note.empty() && !s->done && at && at->GetWindow()) {
          ShowProfileNote(at->GetWindow()->GetNativeWindow(), s->keep_journal ? u"The move is not saved yet" : u"The Space was not moved", s->note);
        }
        if (s->done) std::move(s->done).Run(ok, s->note);
      },
      s, ok);
  if (!ok && !s->keep_journal && s->from && s->from->GetWindow() && !s->from->GetWindow()->IsVisible()) {
    // A move that was taken back leaves the person where it started: the window the hand-over hid is shown again (and the one that took over is hidden).
    if (s->shown && s->shown.get() != s->from.get()) {
      HandOffToProfileSettled(s->shown.get(), s->from->GetProfile()->GetPath(), std::string(), {}, std::move(tell));
      return;
    }
    ShowHandedOffWindow(s->from.get());
  }
  std::move(tell).Run();
}

void RunSettle(std::shared_ptr<Settlement> s, std::vector<MoveStep> steps, size_t at, bool ok);

// A start keeps the Space in the old Profile after all: the entry is cleared only once the Space's Hub ids are that Profile's again on disk, else it stays for the next start.
void ClearWhenIdsAreBack(std::shared_ptr<Settlement> s) {
  const MoveJournalEntry entry = s->journal;
  GiveHubIdsBack(entry, base::BindOnce(
                            [](std::shared_ptr<Settlement> s, bool back) {
                              if (!back) {
                                LOG(ERROR) << "a Space move's Hub ids could not be given back at the start; its entry is left for the next one";
                                CompleteMove(std::move(s), false);
                                return;
                              }
                              RunSettle(std::move(s), {MoveStep::kJournalCleared, MoveStep::kClearCommitted}, 0, false);
                            },
                            std::move(s)));
}

// Runs the steps that end a move or settle an entry (profile_delete_policy.h: SettleSteps and RepairSteps; the smoke walks the same lists): the receiving Profile's copy taken out, or a final move
// finished (the Hub ids, then the old Profile's loss), and the entry cleared, each commit read back. A step whose commit is not on disk leaves the entry for the next start, and the move is then over for whoever waits.
void RunSettle(std::shared_ptr<Settlement> s, std::vector<MoveStep> steps, size_t at, bool ok) {
  for (; at < steps.size(); ++at) {
    const MoveStep step = steps[at];
    if (step == MoveStep::kReceivingUndone) {
      s->writes.Take(step);
      if (!UndoAdoption(s->target, IdToTakeOut(s->journal), s->moved ? &*s->moved : nullptr, s->made, &s->a_copy_stays)) {
        // The receiving Profile cannot be written now: the entry stays, and the next start takes the Space out (RepairInterruptedSpaceMoves).
        CompleteMove(std::move(s), ok);
        return;
      }
    } else if (step == MoveStep::kHubIdsMoved) {
      const MoveJournalEntry entry = s->journal;
      TransferHubIds(entry, base::BindOnce(
                                [](std::shared_ptr<Settlement> s, std::vector<MoveStep> steps, size_t at, bool ok, IdsTransfer result) {
                                  if (AfterIdsTransfer(result, /*can_give_back=*/false) != AfterIds::kGoOn) {
                                    LOG(ERROR) << "a Space move's Hub ids could not be saved at the start; both copies stay and the entry is kept";
                                    CompleteMove(std::move(s), false);
                                    return;
                                  }
                                  s->writes.Take(steps[at]);
                                  RunSettle(std::move(s), std::move(steps), at + 1, ok);
                                },
                                s, steps, at, ok));
      return;
    } else if (step == MoveStep::kOldRemoved) {
      Profile* source = LoadedProfile(s->source);
      Profile* receiving = LoadedProfile(s->target);
      const bool leaving = IsProfileBeingDeleted(s->target);
      if (!source || !CanEditSpaces(source) || (!receiving && !leaving)) {
        CompleteMove(std::move(s), false);
        return;
      }
      // Asked in the task that would take the Space out: the receiving Profile may not hold it any more.
      if (!OldProfileMayLoseIt(receiving && FindSpace(receiving->GetPrefs(), s->journal.adopted), leaving) && s->writes.Take(MoveStep::kKeptInOld)) {
        ClearWhenIdsAreBack(std::move(s));
        return;
      }
      if (!s->writes.Take(step) || !FinishOldProfile(source, receiving, s->journal)) {
        CompleteMove(std::move(s), false);
        return;
      }
    } else if (step == MoveStep::kJournalCleared) {
      if (!s->writes.Take(step)) {
        CompleteMove(std::move(s), ok);
        return;
      }
      ClearMoveJournal(s->journal);
    } else if (step == MoveStep::kOldCommitted || step == MoveStep::kUndoCommitted || step == MoveStep::kClearCommitted) {
      Profile* profile = LoadedProfile(step == MoveStep::kOldCommitted ? s->source : s->target);
      PrefService* prefs = step == MoveStep::kClearCommitted ? g_browser_process->local_state() : profile ? profile->GetPrefs() : nullptr;
      MoveJournalEntry entry = s->journal;
      CommitVerified(prefs, std::move(entry), step,
                     base::BindOnce(
                         [](std::shared_ptr<Settlement> s, std::vector<MoveStep> steps, size_t at, bool ok, bool held) {
                           if (!held) {
                             // Not on disk: the entry stays and the next start settles it (nothing is left to lose: one Profile has all of it).
                             LOG(WARNING) << "a Space move could not be settled on disk; the next start puts it right";
                             CompleteMove(std::move(s), ok);
                             return;
                           }
                           s->writes.Take(steps[at]);
                           RunSettle(std::move(s), std::move(steps), at + 1, ok);
                         },
                         s, steps, at, ok));
      return;
    }
  }
  CompleteMove(std::move(s), ok);
}

void SettleMove(std::shared_ptr<Settlement> s, bool ok) {
  std::vector<MoveStep> steps = SettleSteps(s->writes, ok, s->keep_journal);
  const bool reported = s->keep_journal ? false : ok;
  RunSettle(std::move(s), std::move(steps), 0, reported);
}

// What a move copies from the old Profile, read from it as it is now: the Space's record and folders, every page of it in the windows, the pins the Profile keeps for it and an import's not yet
// made. Read again after the receiving Profile has loaded, and once more just before the old Profile loses the Space, so that what the move removes is what it copied.
struct Captured {
  base::DictValue record;
  base::ListValue folders;
  std::vector<SpaceTabSpec> tabs;
  std::vector<base::WeakPtr<content::WebContents>> closing;  // the open pages of it, those that are not carried too
  std::vector<std::pair<std::vector<std::string>, split_tabs::SplitTabVisualData>> splits;
  std::set<std::string> closed;
  std::set<std::string> live_titles;  // identities of the open pages: their titles are the page's own (ContentOf)
  bool gone = false;   // the Space is not in the old Profile any more
  bool stops = false;  // a pinned page of it cannot be carried, or it holds a saved page (snapshot) or an imported page never opened
  size_t snapshots = 0, imported = 0;  // the saved pages (snapshots) and the imported pages never opened it holds: it is not moved while it holds one
  bool uncarriable_pin = false;  // `stops` because a pinned page of it has an address that cannot be carried (an open pin, or one the Profile keeps)
};

Captured CaptureSpace(Profile* source, const std::string& space_id) {
  Captured out;
  auto* prefs = source->GetPrefs();
  const base::DictValue* record = FindSpace(prefs, space_id);
  if (!record) {
    out.gone = true;
    return out;
  }
  // A Space that holds a saved page (snapshot) is not moved: its pin cannot be separated from its file, which stays in this Profile's folder (the viewer reads it from the Profile it is open in).
  // The same for an imported page never opened: the move would retire the record of it in this Profile and the receiving Profile would never have it.
  out.snapshots = SnapshotsInSpaceOf(source, space_id);
  out.imported = UnopenedImportedIds(source, space_id).size();
  if (!MayMoveSpaces(out.snapshots, out.imported)) {
    LOG(WARNING) << "a Space is not moved: it holds " << out.snapshots << " saved pages (snapshots) and " << out.imported << " imported pages never opened";
    out.stops = true;
    return out;
  }
  out.record = record->Clone();
  out.folders = SpaceFolders(prefs->GetDict(kSidebarFoldersPref), space_id);
  // A pin several windows hold (crescent/window_pins.h) moves once, as the
  // most recently used window has it.
  std::vector<BrowserWindowInterface*> windows;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
    if (browser->GetProfile() == source && browser->GetType() == BrowserWindowInterface::TYPE_NORMAL &&
        CanUseSpaces(browser)) {
      windows.push_back(browser);
    }
    return true;
  });
  std::set<std::string> pins;
  std::vector<PinCopy> pages;  // the moved pages, with the split view each is in
  std::map<std::string, split_tabs::SplitTabVisualData> layouts;
  // Before anything is queued to close: a pinned page that cannot be carried (not an address a pin may hold) stops the move. Whatever the move carries is what its arrival check looks at, and
  // what it closes is what it carried; a Today page that is not content (a New Tab page, an internal page) is left behind and closes with the Space, as it always did.
  for (auto* browser : windows) {
    for (auto* tab : SpaceTabs(browser, space_id)) {
      auto* contents = tab->GetContents();
      const GURL url = tab->IsPinned() && SavedURL(contents).is_valid() ? SavedURL(contents) : contents->GetVisibleURL();
      if (PageInAMove(tab->IsPinned(), url.SchemeIsHTTPOrHTTPS(), IsSavablePinURL(url)) == MovePage::kStops) {
        LOG(WARNING) << "a Space is not moved: one of its pinned pages cannot be carried to another Profile";
        out.stops = true;
        out.uncarriable_pin = true;
        return out;
      }
    }
  }
  for (auto* browser : windows) {
    for (auto* tab : SpaceTabs(browser, space_id)) {
      auto* contents = tab->GetContents();
      const GURL url =
          tab->IsPinned() && SavedURL(contents).is_valid() ? SavedURL(contents) : contents->GetVisibleURL();
      const MovePage verdict = PageInAMove(tab->IsPinned(), url.SchemeIsHTTPOrHTTPS(), IsSavablePinURL(url));
      out.closing.push_back(contents->GetWeakPtr());
      if (verdict != MovePage::kCarried) continue;
      SpaceTabSpec spec;
      spec.identity = TabArchiveIdentity(contents);
      out.live_titles.insert(spec.identity);
      // What another Profile is given never has a user name or password (crescent/url_display.h).
      spec.url = DisplaySpec(url);
      spec.title = tab->IsPinned() ? PinPageTitle(contents) : base::UTF16ToUTF8(contents->GetTitle());
      spec.pinned = tab->IsPinned();
      if (spec.pinned && !pins.insert(spec.identity).second) continue;
      // The page's name and emoji go with it, pinned or in Today.
      spec.name = PinName(contents);
      spec.emoji = PinEmoji(contents);
      if (spec.pinned) {
        spec.folder = TabFolder(contents);
        spec.snooze_until_ms = SnoozeUntil(contents);
        spec.added_ms = PinAddedMs(contents);
      }
      PinCopy page{spec.identity, space_id, std::string()};
      if (const auto split = tab->GetSplit()) {
        page.split = split->ToString();
        const auto* data = browser->GetTabStripModel()->GetSplitData(*split);
        layouts.emplace(page.split, *data->visual_data());
        if (spec.pinned && std::ranges::all_of(data->ListTabs(), [](tabs::TabInterface* member) {
              return IsStashed(member->GetContents());
            }))
          out.closed.insert(spec.identity);
      }
      pages.push_back(page);
      out.tabs.push_back(std::move(spec));
    }
  }
  const std::vector<PinCopy> unique = UniquePins(pages);
  for (auto& split : SplitPanes(unique)) {
    const auto first = std::ranges::find(unique, split.front(), &PinCopy::identity);
    out.splits.emplace_back(std::move(split), layouts.at(first->split));
  }
  // The pins the Profile keeps for the Space that no open window holds go too (all its windows closed, or a window of Today tabs only): what the move did not carry is forgotten with the Space.
  if (const std::optional<std::vector<RetainedPin>> kept = RetainedProfilePins(source)) {
    std::vector<PinCopy> kept_pages;  // the retained-only pins that are carried, with the split view each is in (the Profile keeps these as it keeps the open ones)
    for (const RetainedPin& pin : *kept) {
      if (pin.space != space_id || pin.identity.empty() || pins.contains(pin.identity)) continue;
      // The same rule as for a pinned tab: a retained-only pin that cannot be carried (the Profile accepts any valid address to keep, and the Space's removal forgets what it keeps) stops the move
      // before anything is removed.
      const MovePage verdict = RetainedPinInAMove(pin.favorite, IsSavablePinURL(GURL(pin.url)));
      if (verdict == MovePage::kStops) {
        LOG(WARNING) << "a Space is not moved: a pin its Profile keeps for it cannot be carried to another Profile";
        out.stops = true;
        out.uncarriable_pin = true;
        return out;
      }
      if (verdict != MovePage::kCarried || !pins.insert(pin.identity).second) continue;
      // Every field the Profile keeps of the pin goes (its emoji, when it was pinned, the split view it is in), not the ones the Space menu shows: the destination is given the pin whole and the
      // comparison before the old Profile loses it sees all of it.
      SpaceTabSpec spec;
      spec.identity = pin.identity;
      spec.url = pin.url;
      spec.title = pin.title;
      spec.folder = pin.folder;
      spec.name = pin.name;
      spec.emoji = pin.emoji;
      spec.pinned = true;
      spec.snooze_until_ms = pin.snooze_until_ms;
      spec.added_ms = pin.added_ms;
      kept_pages.push_back({pin.identity, space_id, pin.split});
      out.tabs.push_back(std::move(spec));
    }
    for (auto& split : SplitPanes(kept_pages)) {
      const auto first = std::ranges::find(kept_pages, split.front(), &PinCopy::identity);
      if (const std::optional<split_tabs::SplitTabVisualData> layout = RetainedSplitLayout(source, first->split)) out.splits.emplace_back(std::move(split), *layout);
    }
  }
  for (const auto& pin : PendingSpacePins(source, space_id))
    if (pins.insert(pin.id).second)
      out.tabs.push_back({pin.id, pin.url, pin.title, pin.folder_id, base::UTF8ToUTF16(pin.custom_name), base::UTF8ToUTF16(pin.emoji), true});
  // Pinned tabs first, in sidebar order; Today tabs after.
  std::stable_partition(out.tabs.begin(), out.tabs.end(), [](const SpaceTabSpec& tab) { return tab.pinned; });
  return out;
}

std::string WholeRecord(const base::DictValue& dict) {
  std::string out;
  base::JSONWriter::Write(dict, &out);
  return out;
}

using SplitList = std::vector<std::pair<std::vector<std::string>, split_tabs::SplitTabVisualData>>;

// What was copied, by identity (profile_delete_policy.h: SourceChangedSinceCopy): the Space's record and each folder's whole, every field of every page (PinRecord: its address, title where the page
// is not open, name, emoji, folder, snooze, place), and which pages are in a split view together.
MoveContent ContentOf(const base::DictValue& record, const base::ListValue& folders, const std::vector<SpaceTabSpec>& tabs, const SplitList& splits, const std::set<std::string>& live_titles) {
  MoveContent content;
  content.space = WholeRecord(record);
  for (const base::Value& value : folders) {
    const base::DictValue& folder = value.GetDict();
    if (const std::string* id = folder.FindString("id")) content.folders[*id] = WholeRecord(folder);
  }
  size_t position = 0;
  for (const SpaceTabSpec& tab : tabs) {
    ++position;
    if (tab.identity.empty()) continue;
    // Every member of the spec is bound by name: a member added to SpaceTabSpec stops this compiling until the move takes it into account.
    const auto& [identity, url, title, folder, name, emoji, pinned, favorite, snooze_until_ms, added_ms, pinned_index] = tab;
    (void)pinned_index;  // (where a copy is put in a window: not part of the pin)
    const PinRecord pin{identity, url, title, folder, name, emoji, pinned, favorite, live_titles.contains(identity), snooze_until_ms, added_ms, position};
    (pinned ? content.pins : content.today)[identity] = PinFingerprint(pin);
  }
  for (const auto& [pages, layout] : splits) {
    std::string joined;
    for (const std::string& page : pages) joined += page + "|";
    content.splits.push_back(std::move(joined));
  }
  std::sort(content.splits.begin(), content.splits.end());
  return content;
}

struct SpaceMove {
  base::FilePath source;
  std::string space_id;
  base::DictValue record;
  base::ListValue folders;
  std::vector<SpaceTabSpec> tabs;
  std::vector<base::WeakPtr<content::WebContents>> closing;  // the Space's open pages when it was copied
  // The split views among the moved pages, each as its pages' identities and its layout.
  std::vector<std::pair<std::vector<std::string>, split_tabs::SplitTabVisualData>> splits;
  // Pages of pinned split views that were closed: not the one shown first, which would open them.
  std::set<std::string> closed;
  // The footer row as it showed when the move started, kept in memory only (never in the journal): when the move has succeeded the Space keeps its place in the row (FinishMoveRowOnSuccess).
  std::vector<std::string> row_saved, row_keys;
  MoveContent copied;  // what the copy holds, by identity: looked at again before the old Profile loses the Space
  TypedPages agreed;   // the pages whose typed text the person agreed to lose
  std::vector<HeldPage> held;  // each tab of `closing` as it was then, those that are not copied too (a local file)
  // What is copied is the Space as the old Profile has it when this is called (and called again after the receiving Profile has loaded, so that what a person added meanwhile is copied too).
  void TakeCapture(Captured captured) {
    record = std::move(captured.record);
    folders = std::move(captured.folders);
    tabs = std::move(captured.tabs);
    closing = std::move(captured.closing);
    splits = std::move(captured.splits);
    closed = std::move(captured.closed);
    const std::set<std::string> captured_live_titles = std::move(captured.live_titles);
    copied = ContentOf(record, folders, tabs, splits, captured_live_titles);
  }
  // Reported once, when the move has finished or has failed, what it wrote is on disk and phone sync is not held for it any longer (also when nothing answers: the last reference to the move
  // going away is a failure).
  MoveSpaceDone done;
  std::u16string note;      // what the person is told if the move is taken back (Settlement::note)
  MadeCopies made;  // the pages as they were made in the receiving Profile
  bool a_copy_stays = false;  // and that one of them that somebody has used stays there
  std::string emoji_given;  // the emoji the move gave the receiving Profile (from the Space's icon; it had none): given back when the move is taken back
  uint64_t hold = 0;  // phone sync's hold on snapshots for this move, its own token
  std::string key;    // MovesInProgress
  bool finished = false;
  bool persist_failed = false;  // the old Profile's loss of the Space could not be saved: the move stops there, nothing is undone, the entry stays
  bool transferring = false;    // the Hub ids are being moved and read back: the move waits for that
  // What a failed move takes back: the Space it wrote into the receiving Profile's registry, while the old Profile still has it. Never two registries that both hold a moved Space.
  base::FilePath target;
  MoveJournalEntry journal;
  MoveWrites writes;  // the order its writes are made in (profile_delete_policy.h)
  Window from, shown;
  base::OneShotTimer watchdog;
  base::RepeatingCallback<bool()> may_go_on;  // asked before anything is closed (the start, each capture): false stops the move (the delete dialog's: a page opened after the person confirmed)
  // The identities of the pages this move carried (a page or a pin the person made in the Space meanwhile has another one).
  std::set<std::string> MovedIdentities() const {
    std::set<std::string> identities;
    for (const SpaceTabSpec& spec : tabs) {
      if (!spec.identity.empty()) identities.insert(spec.identity);
    }
    return identities;
  }
  void Finish(bool ok) {
    if (finished) return;
    // The old Profile has lost the Space: it is in the receiving Profile only, so the move is done whatever stopped it; and while that write is on its way to disk the move waits for it.
    if (writes.OldProfileLostIt() && !persist_failed) ok = true;
    if ((writes.last() == MoveStep::kOldRemoved || transferring) && !persist_failed) return;
    finished = true;
    watchdog.Stop();
    if (GiveEmojiBackWhenMoveEnds(ok, persist_failed, writes.OldProfileLostIt(), !emoji_given.empty())) {
      // The Space is not in the receiving Profile any more, so the icon it lent the Profile goes too (unless the person has chosen another emoji since).
      if (Profile* receiving = LoadedProfile(target)) {
        PrefService* prefs = receiving->GetPrefs();
        if (EmojiToGiveBack(prefs->GetString(kProfileEmojiPref), emoji_given)) prefs->SetString(kProfileEmojiPref, std::string());
      }
      emoji_given.clear();
    }
    auto settlement = std::make_shared<Settlement>();
    settlement->note = std::move(note);
    settlement->a_copy_stays = a_copy_stays;
    settlement->made = std::move(made);
    settlement->journal = journal;
    settlement->writes = writes;
    settlement->source = source;
    settlement->target = target;
    settlement->key = key;
    settlement->hold = hold;
    settlement->done = std::move(done);
    settlement->from = from;
    settlement->shown = shown;
    settlement->keep_journal = persist_failed;
    settlement->moved = MovedIdentities();
    hold = 0;
    SettleMove(std::move(settlement), ok);
  }
  ~SpaceMove() { Finish(false); }
};

// The moved pages of each split view are one again, in the window they came to.
void JoinMovedSplits(BrowserWindowInterface* window, const SpaceMove& move, const std::string& space) {
  TabStripModel* model = window->GetTabStripModel();
  for (const auto& [pages, layout] : move.splits) {
    std::vector<int> indices;
    for (const std::string& identity : pages) {
      for (int i = 0; i < model->count(); ++i) {
        tabs::TabInterface* tab = model->GetTabAtIndex(i);
        if (!tab->IsSplit() && SpaceForTab(window, tab) == space && TabArchiveIdentity(tab->GetContents()) == identity) {
          indices.push_back(i);
          break;
        }
      }
    }
    if (indices.size() != pages.size() || indices.size() > static_cast<size_t>(kMaxSplitPanes)) continue;
    std::ranges::sort(indices);
    if (std::ranges::any_of(indices, [&](int i) {
          return model->IsTabPinned(i) != model->IsTabPinned(indices.front());
        }))
      continue;
    model->AddToNewSplit(indices, layout, split_tabs::SplitTabCreatedSource::kToolbarButton);
  }
}

// Every pinned page the move carries is in a window of the receiving Profile.
bool AllPinsArrived(BrowserWindowInterface* shown, const std::vector<SpaceTabSpec>& tabs) {
  std::set<std::string> arrived;
  for (tabs::TabInterface* tab : *shown->GetTabStripModel()) {
    if (tab->IsPinned()) arrived.insert(TabArchiveIdentity(tab->GetContents()));
  }
  return std::ranges::all_of(tabs, [&](const SpaceTabSpec& spec) { return !spec.pinned || spec.identity.empty() || arrived.contains(spec.identity); });
}

// The receiving Profile's windows give up the pages THIS move made.
void TakeBackCopies(Profile* receiving, SpaceMove& move) { move.a_copy_stays |= TakeBackCopies(receiving, move.MovedIdentities(), move.made); }
void ForEachMovedPage(Profile* receiving, const SpaceMove& move, base::FunctionRef<void(BrowserWindowInterface*, tabs::TabInterface*)> each) {
  const std::set<std::string> moved = move.MovedIdentities();
  for (auto* browser : ProfileWindows(receiving))
    for (auto* tab : *browser->GetTabStripModel())
      if (moved.contains(TabArchiveIdentity(tab->GetContents()))) each(browser, tab);
}
void NoteCopies(Profile* receiving, SpaceMove& move) {
  move.made.pages.clear();
  ForEachMovedPage(receiving, move, [&](BrowserWindowInterface* browser, tabs::TabInterface* tab) {
    if (browser == move.shown.get() && !move.made.before.contains(tab->GetHandle().raw_value())) move.made.pages.emplace(TabArchiveIdentity(tab->GetContents()), CopyAsItIs(browser, tab));
  });
}

void CommitOldProfile(std::shared_ptr<SpaceMove> move, int attempt);
std::string RowMoveQa(std::string_view what);
// A move that has succeeded in this process: the Space keeps its place in the footer's row, once. The new key takes the old key's place in the keys as they stand (a drag made meanwhile is kept), and
// the destination's bare placeholder goes. Never on a failure or a rollback; a restart in the middle of a move leaves the Space after its new Profile's last slot (the old key is then a stale key).
void FinishMoveRowOnSuccess(const SpaceMove& move) {
  if (move.row_keys.empty() || !SpaceRowOrderWritable()) return;
  Profile* destination = LoadedProfile(move.target);
  if (!destination) return;
  const auto ids = ReadSpaceIdList(destination->GetPrefs()->GetDict(kWorkspaceRegistryPref));
  if (!ids) return;
  const std::string source = SpaceRowProfileName(move.source), target = SpaceRowProfileName(move.target);
  const auto saved = SavedSpaceRowOrder();
  const auto settled = FinishMoveRow(move.row_saved, move.row_keys, saved, source + "/" + move.space_id, target + "/" + move.journal.adopted, target, *ids);
  if (settled != saved) WriteSpaceRowOrder(settled);
}
// A final move that cannot be finished now: nothing is undone, the entry stays, and the next start finishes it.
void LeaveMoveToTheNextStart(std::shared_ptr<SpaceMove> move) {
  move->transferring = false;
  move->persist_failed = true;
  move->note = UnsettledMoveNote();
  move->Finish(false);
}
void OldProfileCommitted(std::shared_ptr<SpaceMove> move, int attempt, bool held) {
  if (held) {
    move->writes.Take(MoveStep::kOldCommitted);
    HoldRowMoveForQa("space-saved");
    FinishMoveRowOnSuccess(*move);
    move->Finish(true);  // (the entry is cleared: the Hub ids went before the old Profile lost anything)
    return;
  }
  if (attempt < 3) {
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&CommitOldProfile, move, attempt + 1), base::Seconds(1));
    return;
  }
  // The old Profile's Preferences cannot be written: the Space is gone from it as the person sees it, and on disk it may still be there. The entry is final, so the next start finishes the move, and it
  // is reported as not done: whoever waits (a Profile's delete) stops.
  LOG(ERROR) << "a Space move could not be saved in the old Profile; the next start finishes it";
  LeaveMoveToTheNextStart(move);
}
void CommitOldProfile(std::shared_ptr<SpaceMove> move, int attempt) {
  if (move->finished) return;
  Profile* source = LoadedProfile(move->source);
  CommitVerified(source ? source->GetPrefs() : nullptr, move->journal, MoveStep::kOldCommitted, base::BindOnce(&OldProfileCommitted, move, attempt));
}

// The receiving Profile's session writes on a timer after a change (half a second): the moved pins are in its tab strip, and a crash before the timer would leave the Space without them once the old Profile
// has lost both. So the session is made to write now, and the old Profile loses the Space only when the backend has appended it without an error (MoveStep::kReceivingSessionWritten).
// Whether the Profile has a normal window open: where Chromium shows "Restore pages?" after a crash.
bool HasNormalWindow(Profile* profile) {
  bool found = false;
  if (!profile) return found;
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
    found = browser->GetProfile() == profile && browser->GetType() == BrowserWindowInterface::TYPE_NORMAL;
    return !found;
  });
  return found;
}

// The receiving Profile's session is not saving because the person has not answered "Restore pages?" after a crash (profile_delete_policy.h: SessionWaitsForCrashAnswer).
bool WaitsForCrashAnswer(Profile* profile) {
  SessionService* service = profile ? SessionServiceFactory::GetForProfile(profile) : nullptr;
  return SessionWaitsForCrashAnswer(profile != nullptr, service != nullptr, service && service->is_saving_enabled());
}

void FlushSession(Profile* profile, base::OnceCallback<void(bool)> done) {
  SessionService* service = SessionServiceFactory::GetForProfile(profile);
  if (!service) {
    std::move(done).Run(false);  // no session is kept for this Profile: the pins cannot be made durable
    return;
  }
  // The answer is the policy's (SessionWriteHeld): the backend wrote without an error AND nothing is waiting in memory for an encryptor that is not ready.
  service->SaveNowAndReply(base::BindOnce([](base::OnceCallback<void(bool)> done, bool clean, bool waiting_for_encryptor) { std::move(done).Run(SessionWriteHeld(clean, waiting_for_encryptor)); }, std::move(done)));
}

constexpr char16_t kSpaceChangedMeanwhile[] = u"The Space changed while it was moved, so nothing was moved.";
TypedPages TypedPagesAmong(const std::vector<base::WeakPtr<content::WebContents>>& pages);
std::vector<HeldPage> HeldPagesAmong(const std::vector<base::WeakPtr<content::WebContents>>& pages);

// The receiving Profile's copy of the Space goes: the move did not happen.
void TakeBackMove(std::shared_ptr<SpaceMove> move) {
  if (Profile* receiving = LoadedProfile(move->target)) TakeBackCopies(receiving, *move);
  move->Finish(false);
}

// The old Profile loses the Space, in one task. What is in it now and was not copied (made or taken elsewhere while the last writes were waited for) stays, in its Home.
void LoseMovedSpace(std::shared_ptr<SpaceMove> move, Profile* source) {
  // Asked in this very task: the receiving Profile may have lost the Space since it was final (sync), or be on its way out.
  Profile* receiving = LoadedProfile(move->target);
  const bool leaving = IsProfileBeingDeleted(move->target);
  if (!receiving && !leaving) return LeaveMoveToTheNextStart(move);
  if (!OldProfileMayLoseIt(receiving && FindSpace(receiving->GetPrefs(), move->journal.adopted), leaving)) {
    if (!move->writes.Take(MoveStep::kKeptInOld)) return LeaveMoveToTheNextStart(move);
    GiveHubIdsBack(move->journal);
    move->note = u"The other Profile can no longer take the Space, so it stays in this one.";
    move->Finish(false);  // (the entry is cleared; this Profile has all of it)
    return;
  }
  std::map<std::string, std::string> copied, now;
  for (const SpaceTabSpec& spec : move->tabs) copied.emplace(spec.identity, spec.url);
  for (const SpaceTabSpec& spec : CaptureSpace(source, move->space_id).tabs) now.emplace(spec.identity, spec.url);
  const std::set<std::string> same = StillAsCopied(copied, now);
  // (Nor is a page closed that somebody typed into since the last look: the person agreed to lose what was typed before.)
  const auto closing = KeepWhatDidNotMove(source, move->space_id, same, [&](tabs::TabInterface* tab) {
    return (same.contains(TabArchiveIdentity(tab->GetContents())) || LeftBehindByAMove(tab)) && TypedOnlyAsAgreed(move->agreed, TypedPagesAmong({tab->GetContents()->GetWeakPtr()}));
  });
  if (!move->writes.Take(MoveStep::kOldRemoved) || !LoseSpace(source, move->space_id, closing)) return LeaveMoveToTheNextStart(move);
  // The move is over for whoever waits for it when the old Profile's loss is on disk (read back, tried again a few times), and the entry is cleared after that.
  CommitOldProfile(move, 0);
}

// The Hub ids of a final move that could not be saved: the old Profile has not been touched, so the move is taken back, with its ids made its own again first and the mark taken off. When either cannot
// be saved the mark stays: both Profiles keep the Space, nothing is trashed, and the next start finishes the move.
void FinalMarkRemoved(std::shared_ptr<SpaceMove> move, bool held) {
  if (move->finished) return;
  if (!held) {
    MarkMoveFinal(move->journal, true);
    // Written again and waited for: a start must not find the entry without its mark once the person goes on in the receiving Profile.
    CommitVerified(g_browser_process->local_state(), move->journal, MoveStep::kFinalCommitted, base::BindOnce(
        [](std::shared_ptr<SpaceMove> move, bool) {
          if (!move->finished) LeaveMoveToTheNextStart(move);
        },
        move));
    return;
  }
  move->writes.Take(MoveStep::kFinalUnmarkCommitted);
  move->transferring = false;
  move->note = u"Crescent could not save the move. Make sure the disk is not full, then try again.";
  TakeBackMove(move);
}
void HubIdsGivenBack(std::shared_ptr<SpaceMove> move, IdsTransfer result) {
  if (move->finished) return;
  if (result != IdsTransfer::kSaved || !move->writes.Take(MoveStep::kFinalUnmarked)) return LeaveMoveToTheNextStart(move);
  MarkMoveFinal(move->journal, false);
  CommitVerified(g_browser_process->local_state(), move->journal, MoveStep::kFinalUnmarkCommitted, base::BindOnce(&FinalMarkRemoved, move));
}
void AfterHubIdsMoved(std::shared_ptr<SpaceMove> move, IdsTransfer result) {
  if (move->finished) return;
  const std::optional<phone_sync::MovedSpace> moved = phone_sync::MovedSpaceFromJson(move->journal.binding);
  const AfterIds next = AfterIdsTransfer(result, moved && !moved->hubs.empty());
  if (next != AfterIds::kGoOn) {
    LOG(ERROR) << "a Space move's Hub ids could not be saved";
    if (next == AfterIds::kLeave) return LeaveMoveToTheNextStart(move);
    NoteMovedWithin(phone_sync::ReversedMove(*moved), base::BindOnce(&HubIdsGivenBack, move));
    return;
  }
  move->transferring = false;
  Profile* source = LoadedProfile(move->source);
  if (!source || !CanEditSpaces(source) || !move->writes.Take(MoveStep::kHubIdsMoved)) return LeaveMoveToTheNextStart(move);
  LoseMovedSpace(move, source);
}
base::RepeatingCallback<void(MoveHold, base::OnceClosure)>& MoveHolds() {
  static base::NoDestructor<base::RepeatingCallback<void(MoveHold, base::OnceClosure)>> hold;  // HoldSpaceMovesForTesting
  return *hold;
}
void GoOnUnlessHeld(MoveHold at, base::OnceClosure go_on) {
  if (MoveHolds()) return MoveHolds().Run(at, std::move(go_on));
  std::move(go_on).Run();
}
void AfterFinalMark(std::shared_ptr<SpaceMove> move, bool held) {
  if (move->finished) return;
  if (!held) {
    LOG(ERROR) << "a Space move could not be marked final; it is taken back";
    // The mark may be on disk all the same (the files could not be read back): it comes off there before the receiving Profile's copy goes, or a start would finish a move whose copy is gone.
    if (!move->writes.Take(MoveStep::kFinalUnmarked)) return LeaveMoveToTheNextStart(move);
    MarkMoveFinal(move->journal, false);
    CommitVerified(g_browser_process->local_state(), move->journal, MoveStep::kFinalUnmarkCommitted, base::BindOnce(&FinalMarkRemoved, move));
    return;
  }
  move->writes.Take(MoveStep::kFinalCommitted);
  GoOnUnlessHeld(MoveHold::kMarkedFinal, base::BindOnce(&TransferHubIds, move->journal, base::BindOnce(&AfterHubIdsMoved, move)));
}
// The point of no return (profile_delete_policy.h): the receiving Profile has everything on disk. The old Profile is not touched until the mark is read back and the Hub ids are moved.
void MarkFinal(std::shared_ptr<SpaceMove> move) {
  if (move->finished) return;
  if (!move->writes.Take(MoveStep::kFinalMarked)) return TakeBackMove(move);
  move->transferring = true;  // (the watchdog waits from here, where the mark is on its way to disk: the move is finished, taken back with the mark off the disk, or left for the next start)
  MarkMoveFinal(move->journal, true);
  CommitVerified(g_browser_process->local_state(), move->journal, MoveStep::kFinalCommitted, base::BindOnce(&AfterFinalMark, move));
}

// The pins are in the receiving Profile's session on disk, and everything is looked at once more in this very task before the move is made final.
void AfterSessionWritten(std::shared_ptr<SpaceMove> move, AdoptedSpace adopted, base::WeakPtr<BrowserWindowInterface> shown, bool written) {
  if (move->finished) return;
  Profile* receiving = LoadedProfile(move->target);
  if (!receiving) {
    move->Finish(false);
    return;
  }
  const auto take_back = [&](const char* why) {
    LOG(WARNING) << "a Space move is taken back: " << why;
    TakeBackCopies(receiving, *move);
    move->Finish(false);
  };
  HoldRowMoveForQa("space-written");
  if (!RowMoveQa("space-fail").empty()) written = false;
  if (!written) {
    // A session that does not save until "Restore pages?" is answered is told to the person; any other failure is only logged.
    if (const auto note = NoteForFailedSessionWrite(written, WaitsForCrashAnswer(receiving))) move->note = *note;
    return take_back("the receiving Profile's session could not be written, so its pins are not safe yet");
  }
  // The session has the pins; the move may not have its window or Profile any more, or the Profile's deletion may have been confirmed while the session was being written.
  if (!ReceivingProfileCanTakeIt(shown != nullptr, shown && shown->GetProfile()->GetPrefs(), IsProfileBeingDeleted(receiving->GetPath()))) return take_back("the receiving Profile can no longer take it");
  if (!AllPinsArrived(shown.get(), move->tabs) || !move->writes.Take(MoveStep::kReceivingSessionWritten)) return take_back("a pin is not in the receiving Profile");
  // The Space leaves its old Profile: a Profile keeps at least one Space.
  Profile* source = LoadedProfile(move->source);
  if (!source || !CanEditSpaces(source)) {
    // The old Profile cannot be written: the Space would be in both, which a move never leaves, and the pages that were added would be in two Profiles. All of it is taken back.
    return take_back("the old Profile cannot be written");
  }
  // What the old Profile loses is what was copied: the Space is read again, by identity and every field, in this very task (nothing can change before the removal below). A folder or a pin that is
  // there now and was not when the copy was made (added from another window while the receiving Profile loaded, or while this one took the pages), or one that is not as it was copied (renamed,
  // moved, given another address, snoozed), would be lost unseen, so the move stops and is taken back.
  if (move->may_go_on && !move->may_go_on.Run()) return take_back("a page was opened in the old Profile after the person confirmed");
  {
    const Captured now = CaptureSpace(source, move->space_id);
    if (now.gone || now.stops || SourceChangedSinceCopy(move->copied, ContentOf(now.record, now.folders, now.tabs, now.splits, now.live_titles))) {
      move->note = kSpaceChangedMeanwhile;
      return take_back("the Space changed in the old Profile while it was being copied");
    }
    if (!TypedOnlyAsAgreed(move->agreed, TypedPagesAmong(now.closing))) {
      move->note = u"Something was typed into one of its pages while it was moved, so nothing was moved.";
      return take_back("something was typed into one of its pages");
    }
    // And the very tabs that close are those that were there, as they were, also the ones that are not copied (a local file): one that went to another Space or came since would close, or be left, unseen.
    std::vector<HeldPage> then;
    for (size_t i = 0; i < move->closing.size(); ++i)
      if (move->closing[i]) then.push_back(move->held[i]);
    std::vector<HeldPage> closing = HeldPagesAmong(now.closing);
    // (What a copied page shows is compared above, as far as it was copied: one that goes to another address by itself, or is still on its first load, does not stop the move.)
    const std::set<std::string> copied = move->MovedIdentities();
    for (std::vector<HeldPage>* pages : {&then, &closing}) {
      for (HeldPage& page : *pages) {
        if (!copied.contains(page.identity)) continue;
        page.shown = page.saved = std::string();
        page.entry = 0;
        page.going = false;
      }
    }
    if (closing.size() != then.size() || !HoldersAsTheyWere(then, closing)) {
      move->note = kSpaceChangedMeanwhile;
      return take_back("a tab of the Space is not where or as it was");
    }
  }
  // The Space can be taken out of the old Profile: asked while the move can still be taken back.
  {
    auto registry = source->GetPrefs()->GetDict(kWorkspaceRegistryPref).Clone();
    auto folders = source->GetPrefs()->GetDict(kSidebarFoldersPref).Clone();
    if (!RemoveSpace(registry, folders, move->space_id, /*allow_last=*/true)) {
      // The Space is not in the old Profile any more, or cannot be taken out of it: the move did not happen, whatever the receiving Profile now shows.
      return take_back("the Space cannot be taken out of the old Profile");
    }
  }
  GoOnUnlessHeld(MoveHold::kSessionWritten, base::BindOnce(&MarkFinal, move));
}

void FinishMove(std::shared_ptr<SpaceMove> move, AdoptedSpace adopted, BrowserWindowInterface* shown) {
  // A move the watchdog gave up on, or took back, is over: nothing is added or removed now.
  if (move->finished) return;
  // The receiving Profile's deletion may have been confirmed while its registry was being written or the window handed over: nothing is added to it now (it would go with it). And if no window of
  // the receiving Profile took the move, what the old Profile holds is not taken from it. Either way the receiving Profile's copy of the Space is taken back.
  if (!ReceivingProfileCanTakeIt(shown != nullptr, shown && shown->GetProfile()->GetPrefs(), shown && IsProfileBeingDeleted(shown->GetProfile()->GetPath()))) {
    LOG(WARNING) << "a Space move is taken back: the receiving Profile cannot take it (no window, or it is being deleted)";
    move->Finish(false);
    return;
  }
  move->shown = shown->GetWeakPtr();
  Profile* receiving = shown->GetProfile();
  {
    std::vector<SpaceTabSpec> tabs = move->tabs;
    for (auto& tab : tabs) {
      const auto it = adopted.folder_ids.find(tab.folder);
      tab.folder = it == adopted.folder_ids.end() ? std::string() : it->second;
    }
    ForEachMovedPage(receiving, *move, [&](BrowserWindowInterface*, tabs::TabInterface* tab) { move->made.before.insert(tab->GetHandle().raw_value()); });
    AddUnloadedSpaceTabs(shown, tabs, adopted.space_id);
    NoteCopies(receiving, *move);
    // Nothing is taken from the old Profile (and nothing it keeps is forgotten) until every pin has been seen in the receiving Profile: one that did not arrive stops the move, the Space
    // and what was added are taken back, and the old Profile is as it was.
    if (!AllPinsArrived(shown, tabs)) {
      TakeBackCopies(receiving, *move);
      move->Finish(false);
      return;
    }
    JoinMovedSplits(shown, *move, adopted.space_id);
    // Selecting the Space before its tabs existed opened an empty New Tab
    // there: show the first moved page instead and close that tab.
    const auto opens = std::ranges::find_if(tabs, [&](const SpaceTabSpec& tab) {
      return !tab.identity.empty() && !move->closed.contains(tab.identity);
    });
    if (opens != tabs.end()) {
      auto* model = shown->GetTabStripModel();
      int first = TabStripModel::kNoTab;
      for (int i = 0; i < model->count() && first == TabStripModel::kNoTab; ++i)
        if (TabArchiveIdentity(model->GetTabAtIndex(i)->GetContents()) == opens->identity) first = i;
      if (first != TabStripModel::kNoTab) {
        std::vector<base::WeakPtr<content::WebContents>> empty;
        for (auto* tab : SpaceTabs(shown, adopted.space_id)) {
          auto* contents = tab->GetContents();
          const GURL url = contents->GetVisibleURL();
          if (!tab->IsPinned() && contents->GetController().GetEntryCount() <= 1 &&
              ((url.SchemeIs("chrome") && url.host() == "newtab") || IsStartPageURL(url) ||
               url.SchemeIs("chrome-search"))) {
            empty.push_back(contents->GetWeakPtr());
          }
        }
        model->ActivateTabAt(first);
        CloseTabs(empty, removals::Why::kRepaired);  // (plain empty tabs, no pins)
      }
    }
  }
  NoteCopies(receiving, *move);  // (as they are now that each has its place)
  // The pins are in the receiving Profile's tab strip; its session is written now, and only then does the old Profile lose the Space (AfterSessionWritten).
  HoldRowMoveForQa("space-made");
  auto write = base::BindOnce(
      [](std::shared_ptr<SpaceMove> move, AdoptedSpace adopted, base::WeakPtr<BrowserWindowInterface> shown) {
        Profile* receiving = LoadedProfile(move->target);
        if (receiving && !move->finished) FlushSession(receiving, base::BindOnce(&AfterSessionWritten, move, adopted, shown));
        else move->Finish(false);
      },
      move, adopted, shown->GetWeakPtr());
  int slow = 0;
  if (base::StringToInt(RowMoveQa("space-slow"), &slow)) base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, std::move(write), base::Milliseconds(slow));
  else std::move(write).Run();
}

// After the receiving Profile's disk has the Space: the ids the Hub has for it stay, the window hands over, and the old Profile loses it (FinishMove).
void AfterReceivingCommitted(Window from, std::shared_ptr<SpaceMove> move, AdoptedSpace adopted, bool held) {
  if (move->finished) return;
  if (!held) {
    // The receiving Profile's Preferences do not have the Space on disk: the old Profile has not been touched, the receiving Profile's copy is taken out again, the entry is cleared.
    LOG(ERROR) << "a Space move could not be saved in the receiving Profile; it is taken back";
    move->Finish(false);
    return;
  }
  Profile* target = LoadedProfile(move->target);
  if (!from || !target || !move->writes.Take(MoveStep::kReceivingCommitted)) {
    move->Finish(false);
    return;
  }
  HoldRowMoveForQa("space-registry");
  PrefService* prefs = target->GetPrefs();
  // A Profile without its own emoji shows the Space's icon in the switcher.
  if (const auto* icon = move->record.FindString("icon");
      icon && prefs->GetString(kProfileEmojiPref).empty() && IsSpaceIcon(base::UTF8ToUTF16(*icon))) {
    prefs->SetString(kProfileEmojiPref, *icon);
    move->emoji_given = *icon;
  }
  // The window switches Profile (same frame) and shows the moved Space.
  HandOffToProfile(from.get(), target->GetPath(), adopted.space_id, base::BindOnce(&FinishMove, move, adopted));
}

// After the journal is on disk: the receiving Profile gets the Space, and its disk is written before anything else of the move.
void AfterJournalCommitted(Window from, std::shared_ptr<SpaceMove> move, base::WeakPtr<Profile> target, base::DictValue registry, base::DictValue folders,
                           base::DictValue registry_before, base::DictValue folders_before, AdoptedSpace adopted, bool held) {
  if (move->finished) return;  // given up while the journal was being written: Finish has cleared the entry
  if (!held) {
    // The entry is not on disk: nothing of the move has been written, and nothing is.
    LOG(ERROR) << "a Space move could not be written down; it is not made";
    move->Finish(false);
    return;
  }
  move->writes.Take(MoveStep::kJournalCommitted);
  Profile* profile = target.get();
  if (!from || !profile || !CanEditSpaces(profile) || IsProfileBeingDeleted(profile->GetPath())) {
    move->Finish(false);
    return;
  }
  PrefService* prefs = profile->GetPrefs();
  // What was worked out before the journal was written is only written over registries that are as they were: a change since (a phone's, a person's) is not overwritten.
  if (prefs->GetDict(kWorkspaceRegistryPref) != registry_before || prefs->GetDict(kSidebarFoldersPref) != folders_before || !move->writes.Take(MoveStep::kReceivingAdopted)) {
    move->Finish(false);
    return;
  }
  prefs->SetDict(kWorkspaceRegistryPref, std::move(registry));
  if (!folders.empty()) prefs->SetDict(kSidebarFoldersPref, std::move(folders));
  // A Space that keeps its id here may be one an earlier move taken back from this Profile: the id is not dead any more (the same write), or its pins would be swept as they arrive.
  if (const std::vector<std::string> dead = DeadSpaces(prefs); IsDeadSpace(dead, adopted.space_id)) {
    base::ListValue list;
    for (const std::string& id : DeadSpacesAfterAdoption(dead, adopted.space_id)) list.Append(id);
    prefs->SetList(kDeadSpacesPref, std::move(list));
  }
  CommitVerified(prefs, move->journal, MoveStep::kReceivingCommitted, base::BindOnce(&AfterReceivingCommitted, from, move, std::move(adopted)));
}

// The journal is written (and committed) before either Profile's Preferences are touched; the Hub ids it carries were resolved once, from the ids as they were (ResolveMovedHubs).
void WriteJournalAndAdopt(Window from, std::shared_ptr<SpaceMove> move, base::WeakPtr<Profile> target_weak, base::DictValue registry, base::DictValue folders, base::DictValue registry_before,
                          base::DictValue folders_before, AdoptedSpace adopted, std::optional<phone_sync::MovedSpace> moved) {
  if (move->finished) return;  // given up while the ids were read
  Profile* target = target_weak.get();
  if (!from || !target || !CanEditSpaces(target) || IsProfileBeingDeleted(target->GetPath())) {
    move->Finish(false);
    return;
  }
  // The Hub ids that go with the Space when the move is final, written in the entry so that a crash right after cannot lose them. A Profile phone sync never read has no id: nothing of it was sent.
  const std::string binding = moved ? phone_sync::MovedSpaceToJson(*moved) : std::string();
  // The entry names the Space under both ids (the receiving Profile may have had the old one already), and is on disk before either Profile is touched. From the next step the Space is in both
  // Profiles' registries until the old one has lost it: the watchdog started with the move takes it back if it never finishes, and so does the next start.
  move->target = target->GetPath();
  move->journal = {move->source.BaseName().AsUTF8Unsafe(), move->target.BaseName().AsUTF8Unsafe(), move->space_id, adopted.space_id, binding};
  const std::set<std::string> copied = move->MovedIdentities();
  move->journal.copied.emplace(copied.begin(), copied.end());  // (what a start may take from the old Profile)
  if (!IsValidMoveJournalEntry(move->journal) || !move->writes.Take(MoveStep::kJournalWritten)) {
    move->Finish(false);
    return;
  }
  WriteMoveJournal(move->journal);
  // The old Profile is on disk as it is now before the other takes anything: in the first seconds of a first start it has no Preferences file yet, and an interrupted move is taken back to that file.
  Profile* source = LoadedProfile(move->source);
  CommitThen(source ? source->GetPrefs() : nullptr,
             base::BindOnce(&CommitVerified, g_browser_process->local_state(), move->journal, MoveStep::kJournalCommitted,
                            base::BindOnce(&AfterJournalCommitted, from, move, target_weak, std::move(registry), std::move(folders), std::move(registry_before), std::move(folders_before),
                                           std::move(adopted))));
}

// The Space is worked out for the receiving Profile and the Hub ids are resolved.
void AdoptMovedSpaceAfterCapture(Window from, std::shared_ptr<SpaceMove> move, base::WeakPtr<Profile> target_weak) {
  if (move->finished) return;
  Profile* target = target_weak.get();
  Profile* old_profile = LoadedProfile(move->source);
  if (!from || !target || !old_profile || !CanEditSpaces(target) || IsProfileBeingDeleted(target->GetPath())) {
    move->Finish(false);
    return;
  }
  auto* prefs = target->GetPrefs();
  auto registry = prefs->GetDict(kWorkspaceRegistryPref).Clone();
  auto folders = prefs->GetDict(kSidebarFoldersPref).Clone();
  base::DictValue registry_before = registry.Clone();
  base::DictValue folders_before = folders.Clone();
  // The adopted Space takes the place among the receiving Profile's Spaces that the shown row has it at (adoption alone appends it), and the row as it shows is kept for the end of the move.
  std::vector<SpaceRowItem> shown;
  for (const auto& entry : CurrentSpaceRow()) shown.push_back({SpaceRowProfileName(entry.profile), entry.space});
  const auto pre_profiles = SpaceRowProfiles();
  const SpaceRowItem from_item{SpaceRowProfileName(move->source), move->space_id};
  const auto adopted = AdoptSpaceInRow(registry, folders, move->record, move->folders, shown, from_item, SpaceRowProfileName(target->GetPath()));
  {
    const auto saved = SavedSpaceRowOrder();
    if (const auto pre_row = PreMoveRow(pre_profiles, saved, from_item)) {
      move->row_saved = saved;
      move->row_keys = *pre_row;
    }
  }
  if (!adopted) {
    move->Finish(false);
    return;
  }
  const std::string from_id = old_profile->GetPrefs()->GetString(kProfileSyncIdPref);
  const std::string to_id = phone_sync::ProfileSyncIdOf(prefs);
  // (a Profile with no id yet, either side, is not known to the Hub: the Space is moved and the collector finds it where it is)
  if (!base::Uuid::ParseLowercase(from_id).is_valid() || to_id.empty()) {
    WriteJournalAndAdopt(from, move, target_weak, std::move(registry), std::move(folders), std::move(registry_before), std::move(folders_before), *adopted, std::nullopt);
    return;
  }
  phone_sync::MovedSpace moved;
  moved.from_profile = from_id;
  moved.to_profile = to_id;
  moved.space_from = move->space_id;
  moved.space_to = adopted->space_id;
  for (const auto& [was, now] : adopted->folder_ids) moved.folders.emplace_back(was, now);
  for (const SpaceTabSpec& spec : move->tabs) {
    if (spec.pinned && !spec.identity.empty()) moved.pins.push_back(spec.identity);
  }
  phone_sync::PhoneSync::Get()->ResolveMovedSpace(
      std::move(moved), base::BindOnce(
                            [](Window from, std::shared_ptr<SpaceMove> move, base::WeakPtr<Profile> target_weak, base::DictValue registry, base::DictValue folders, base::DictValue registry_before,
                               base::DictValue folders_before, AdoptedSpace adopted, phone_sync::MovedSpace resolved) {
                              // A Profile that was being linked with a Hub's while the ids were read has another id now, and what was read is under the old one: nothing was moved yet.
                              Profile* source = LoadedProfile(move->source);
                              if (!move->finished && (!source || !target_weak || source->GetPrefs()->GetString(kProfileSyncIdPref) != resolved.from_profile ||
                                                      target_weak->GetPrefs()->GetString(kProfileSyncIdPref) != resolved.to_profile)) {
                                move->note = u"Sync was being set up for one of the Profiles. Try again in a moment.";
                                move->Finish(false);
                                return;
                              }
                              WriteJournalAndAdopt(from, move, target_weak, std::move(registry), std::move(folders), std::move(registry_before), std::move(folders_before), std::move(adopted),
                                                   std::move(resolved));
                            },
                            from, move, target_weak, std::move(registry), std::move(folders), std::move(registry_before), std::move(folders_before), *adopted));
}

void AdoptMovedSpace(Window from, std::shared_ptr<SpaceMove> move, Profile* target) {
  if (move->finished) return;  // the watchdog gave up while the receiving Profile loaded
  if (!from || !target || !CanEditSpaces(target) || IsProfileBeingDeleted(target->GetPath())) {
    move->Finish(false);
    return;
  }
  // A Profile that was not loaded when the move began may be waiting for "Restore pages?" too: with a window (where the bubble is), nothing is journaled or written and the move does not start.
  if (RefuseMoveForCrashAnswer(WaitsForCrashAnswer(target), HasNormalWindow(target))) {
    move->note = RestorePagesFirstNote();
    move->Finish(false);
    return;
  }
  // The Space is copied from the old Profile as it is now, after the receiving Profile has loaded: what a person added while it loaded (a folder from another window, a pin) is copied too, and what
  // is copied is what the old Profile loses (AfterSessionWritten looks again before it does).
  Profile* old_profile = LoadedProfile(move->source);
  if (!old_profile) {
    move->Finish(false);
    return;
  }
  // A page opened in the old Profile after the person confirmed the delete is not one they saw: the move is stopped before anything is closed.
  if (move->may_go_on && !move->may_go_on.Run()) {
    move->Finish(false);
    return;
  }
  Captured captured = CaptureSpace(old_profile, move->space_id);
  if (captured.gone || captured.stops) {
    move->Finish(false);
    return;
  }
  move->TakeCapture(std::move(captured));
  move->held = HeldPagesAmong(move->closing);
  AdoptMovedSpaceAfterCapture(from, move, target->GetWeakPtr());
}

// The Space moves into the Profile that was just made. A move that did not happen is tried once more a moment later (the Profile has just been made: the first try can find it not ready, or a page changed by itself),
// unless it was stopped for another reason the person is told (something was typed), and when it does not happen again the person is told, rather than being left with a new Profile and no word.
void MoveIntoNewProfile(Window window, std::string id, base::FilePath target, TypedPages agreed, bool retried) {
  if (!window) return;
  const Window shown = window;
  MoveSpaceToProfile(window.get(), id, target, base::BindOnce(
      [](Window window, std::string id, base::FilePath target, TypedPages agreed, bool retried, bool ok, const std::u16string& why) {
        if (ok || !window) return;
        if (!retried && (why.empty() || why == kSpaceChangedMeanwhile)) {
          base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
              FROM_HERE, base::BindOnce(&MoveIntoNewProfile, window, id, target, agreed, /*retried=*/true), base::Milliseconds(1500));
          return;
        }
        if (!window->GetWindow()) return;
        if (SpaceMovesNow(SpaceRowProfileName(window->GetProfile()->GetPath()), id))
          ShowProfileNote(window->GetWindow()->GetNativeWindow(), u"The Space was not moved", UnsettledMoveNote());
        else if (FindSpace(window->GetProfile()->GetPrefs(), id))
          ShowProfileNote(window->GetWindow()->GetNativeWindow(), u"The Space was not moved",
                          (why.empty() ? u"The Space could not be moved." : why) + u" The new Profile was made; choose it in Set Profile to try again.");
      },
      shown, id, target, agreed, retried), {}, agreed);
}

void ShowNewProfileForSpace(BrowserWindowInterface* browser, std::string id) {
  if (!CanEditSpaces(browser->GetProfile()) || !FindSpace(browser->GetProfile()->GetPrefs(), id)) return;
  class Delegate : public ui::DialogModelDelegate {
   public:
    Delegate(BrowserWindowInterface* browser, std::string id) : window_(browser->GetWeakPtr()), id_(std::move(id)) {}
    bool Accept() {
      if (!window_) return true;
      const auto name = NormalizeSpaceName(dialog_model()->GetTextfieldByUniqueId(kProfileNameField)->text());
      if (!name) return false;
      MoveSpaceToNewProfile(window_.get(), id_, *name);
      return true;
    }

   private:
    Window window_;
    const std::string id_;
  };
  auto delegate = std::make_unique<Delegate>(browser, id);
  auto* ptr = delegate.get();
  auto model = ui::DialogModel::Builder(std::move(delegate))
                   .SetTitle(u"New Profile")
                   .SetSubtitle(u"“" + SpaceName(browser->GetProfile()->GetPrefs(), id) +
                                u"” moves into the new Profile with its own logins, history and extensions.")
                   .AddTextfield(kProfileNameField, u"Profile name", u"",
                                 ui::DialogModelTextfield::Params().SetAccessibleName(u"Profile name"))
                   .AddOkButton(base::BindRepeating(&Delegate::Accept, base::Unretained(ptr)),
                                ui::DialogModel::Button::Params().SetLabel(u"Create Profile"))
                   .AddCancelButton(base::DoNothing())
                   .SetInitiallyFocusedField(kProfileNameField)
                   .Build();
  constrained_window::ShowBrowserModal(std::move(model), browser->GetWindow()->GetNativeWindow());
}

// ------------------------------------------------------------------ Menu --

// Runs `action` in a window of the Profile that owns the Space: this window,
// or (for another Profile's Space, from the footer) that Profile's window,
// which takes over this one first.
void WithSpaceWindow(Window from, base::FilePath profile, std::string space,
                     base::OnceCallback<void(BrowserWindowInterface*)> action) {
  if (!from) return;
  if (from->GetProfile()->GetPath() == profile) {
    std::move(action).Run(from.get());
    return;
  }
  HandOffToProfile(from.get(), profile, space, std::move(action));
}

class SpaceMenu : public ui::SimpleMenuModel::Delegate {
 public:
  SpaceMenu(BrowserWindowInterface* window, base::FilePath profile, std::string space,
            base::RepeatingClosure on_closed)
      : window_(window->GetWeakPtr()), profile_(std::move(profile)), space_(std::move(space)),
        on_closed_(std::move(on_closed)), menu_(this), profiles_(this), live_(this), export_(this) {
    Profile* owner = LoadedProfile(profile_);
    auto* prefs = owner->GetPrefs();
    menu_.AddItem(kIcon, u"Change Space Icon…");
    menu_.AddItem(kRename, u"Rename Space…");
    menu_.AddItem(kColor, u"Edit Theme Color…");
    // Shown while the Space keeps its own look (crescent/space_theme_editor.h).
    if (SpaceKeepsOwnLook(owner, space_)) menu_.AddItem(kUseProfileTheme, u"Use Profile Theme");
    // Set Profile ▸: every Profile, the owner checked, then New Profile….
    if (auto* manager = g_browser_process->profile_manager()) {
      for (auto* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributesSortedForDisplay()) {
        if (entry->IsOmitted() || entry->IsEphemeral() || IsProfileBeingDeleted(entry->GetPath()) || IsProfileDirectoryMarkedForDeletion(entry->GetPath())) continue;
        profiles_.AddCheckItem(kProfileBase + static_cast<int>(profile_paths_.size()), entry->GetLocalProfileName());
        profile_paths_.push_back(entry->GetPath());
        if (profile_paths_.size() >= 64) break;
      }
    }
    profiles_.AddSeparator(ui::NORMAL_SEPARATOR);
    profiles_.AddItem(kNewProfile, u"New Profile…");
    menu_.AddSubMenu(kSetProfile, u"Set Profile", &profiles_);
    menu_.AddSeparator(ui::NORMAL_SEPARATOR);
    menu_.AddItem(kNewFolder, u"New Folder");
    live_.AddItem(kLiveFeed, u"Feed (RSS or Atom)…");
    menu_.AddSubMenu(kLiveFolders, u"Live Folders", &live_);
    menu_.AddSeparator(ui::NORMAL_SEPARATOR);
    menu_.AddItem(kShare, u"Share Space…");
    // Export ▸: the Profile's other Spaces.
    const auto& registry = prefs->GetDict(kWorkspaceRegistryPref);
    // Never a draft (a Space still being made): ExportDestinations, checked again when the export commits.
    for (const std::string& id : ExportDestinations(registry, space_)) {
      const base::DictValue* record = FindSpace(prefs, id);
      if (!record) continue;
      auto icon = SpaceIcon(*record);
      export_.AddItem(kExportBase + static_cast<int>(export_ids_.size()),
                      (icon.empty() ? u"" : icon + u"  ") + base::UTF8ToUTF16(*record->FindString("name")));
      export_ids_.push_back(id);
      if (export_ids_.size() >= 64) break;
    }
    menu_.AddSubMenu(kExport, u"Export “" + SpaceName(prefs, space_) + u"” into Folder", &export_);
    menu_.AddSeparator(ui::NORMAL_SEPARATOR);
    // The Library's list of every pin asleep (crescent/all_snoozed_policy.h). The Archive is a Library page here, not a Space menu item: it stands above Manage Spaces…, the item
    // that opens the Library.
    menu_.AddItemWithIcon(kAllSnoozed, AllSnoozedMenuTitle(), ui::ImageModel::FromVectorIcon(kAlarmIcon, ui::kColorMenuIcon, 16));
    menu_.AddItem(kManage, u"Manage Spaces…");
    menu_.AddSeparator(ui::NORMAL_SEPARATOR);
    menu_.AddItem(kDelete, u"Delete Space");
    // Greyed out: a short grey line under it says why.
    if (const std::u16string why = DeleteWhy(owner); !why.empty()) menu_.AddItem(kDeleteWhy, why);
  }

  // A menu that goes without saying it closed (replaced while open, never started) is closed all the same.
  ~SpaceMenu() override { Release(); }

  void Run(views::View* anchor, const gfx::Point& point, bool context_menu, SpaceMenuPlacement placement) {
    views::Widget* widget = anchor ? anchor->GetWidget() : nullptr;
    if (!widget) {
      Closed();
      return;
    }
    held_ = true;
    SidebarMenuOpened();
    runner_ = std::make_unique<views::MenuRunner>(
        &menu_, views::MenuRunner::HAS_MNEMONICS | (context_menu ? views::MenuRunner::CONTEXT_MENU : 0),
        base::BindRepeating(&SpaceMenu::Closed, weak_.GetWeakPtr()));
    gfx::Rect bounds = context_menu ? gfx::Rect(point, gfx::Size()) : anchor->GetBoundsInScreen();
    // From "⋯", the menu opens below the button, starting at its left edge; from the card footer's, above it and back from it.
    views::MenuAnchorPosition position = views::MenuAnchorPosition::kTopLeft;
    if (!context_menu && placement == SpaceMenuPlacement::kAboveBack) {
      // (kTopRight: the menu's right edge is the button's; a right-to-left window mirrors it. The menu opens below a button it has room under, so the
      // anchor reaches the display's bottom: no room there.)
      position = views::MenuAnchorPosition::kTopRight;
      bounds = SpaceMenuAboveAnchor(bounds, display::Screen::Get()->GetDisplayNearestPoint(bounds.CenterPoint()).bounds().bottom());
    }
    // (On macOS RunMenuAt can block while the native menu tracks, and this menu may be gone after it.)
    const base::WeakPtr<SpaceMenu> alive = weak_.GetWeakPtr();
    runner_->RunMenuAt(widget, nullptr, bounds, position,
                       context_menu ? ui::mojom::MenuSourceType::kMouse : ui::mojom::MenuSourceType::kMouse);
    // Chromium cancels a Views menu that is already active and may return without starting this one, and then
    // never calls the close callback: that is a close too (Release is idempotent).
    if (alive && !alive->runner_->IsRunning()) alive->Closed();
  }

  // Only the Profile list (the menu's "Set Profile ▸" submenu, with New Profile…) as a menu of its own, from the Profile chip of a Space's card on the Spaces page:
  // its top-left corner at the chip's. Its items are the Space menu's own (ExecuteCommand), so a choice moves the Space exactly as there.
  void RunProfileList(views::View* anchor) {
    views::Widget* widget = anchor ? anchor->GetWidget() : nullptr;
    if (!widget) {
      Closed();
      return;
    }
    held_ = true;
    SidebarMenuOpened();
    runner_ = std::make_unique<views::MenuRunner>(&profiles_, views::MenuRunner::HAS_MNEMONICS,
                                                  base::BindRepeating(&SpaceMenu::Closed, weak_.GetWeakPtr()));
    const base::WeakPtr<SpaceMenu> alive = weak_.GetWeakPtr();
    // The menu's top-left corner is at the chip's (an empty anchor at that point: the menu opens over the chip, as a pop-up button's does, rather than under it).
    runner_->RunMenuAt(widget, nullptr, gfx::Rect(anchor->GetBoundsInScreen().origin(), gfx::Size()), views::MenuAnchorPosition::kTopLeft,
                       ui::mojom::MenuSourceType::kMouse);
    if (alive && !alive->runner_->IsRunning()) alive->Closed();
  }

  bool IsCommandIdChecked(int command) const override {
    const int index = command - kProfileBase;
    return index >= 0 && index < static_cast<int>(profile_paths_.size()) &&
           profile_paths_[static_cast<size_t>(index)] == profile_;
  }

  bool IsCommandIdEnabled(int command) const override {
    if (!window_) return false;
    Profile* owner = LoadedProfile(profile_);
    if (!owner || !CanEditSpaces(owner) || !FindSpace(owner->GetPrefs(), space_)) return false;
    switch (command) {
      case kExport: return !export_ids_.empty();
      case kDelete: return DeleteKindAllows(DeleteKindFor(owner)) && window_ && CanUseArchive(window_.get());
      case kDeleteWhy: return false;
      case kUseProfileTheme: return SpaceKeepsOwnLook(owner, space_);
      default: return true;
    }
  }

  void ExecuteCommand(int command, int) override {
    if (!IsCommandIdEnabled(command)) return;
    base::OnceCallback<void(BrowserWindowInterface*)> action;
    const std::string id = space_;
    if (command >= kProfileBase && command < kProfileBase + static_cast<int>(profile_paths_.size())) {
      const base::FilePath target = profile_paths_[static_cast<size_t>(command - kProfileBase)];
      if (target == profile_) return;
      action = base::BindOnce([](std::string id, base::FilePath target, BrowserWindowInterface* w) {
        MoveSpaceToProfile(w, id, target);
      }, id, target);
    } else if (command >= kExportBase && command < kExportBase + static_cast<int>(export_ids_.size())) {
      action = base::BindOnce([](std::string id, std::string target, BrowserWindowInterface* w) {
        ExportSpace(w->GetWeakPtr(), id, target);
      }, id, export_ids_[static_cast<size_t>(command - kExportBase)]);
    } else {
      action = base::BindOnce([](int command, std::string id, BrowserWindowInterface* w) {
        switch (command) {
          case kIcon: ShowSpaceIconPicker(w, id); break;
          case kRename: ShowRenameSpace(w, id); break;
          case kColor: ShowSpaceThemeEditor(w, id, nullptr); break;
          case kUseProfileTheme: UseProfileThemeForSpace(w, id); break;
          case kNewProfile: ShowNewProfileForSpace(w, id); break;
          case kNewFolder: ShowCreateFolderInSpace(w, id); break;
          case kLiveFeed: ShowNewLiveFolder(w, id); break;
          case kShare: ShowShareSpace(w, id); break;
          case kManage: ShowLibraryPage(w, LibraryPage::kSpaces); break;
          case kAllSnoozed: ShowAllSnoozed(w); break;
          case kDelete: ConfirmDeleteSpace(w, id); break;
          default: break;
        }
      }, command, id);
    }
    // Menu callbacks may destroy their anchor; act after the menu unwinds.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&WithSpaceWindow, window_, profile_, id, std::move(action)));
  }

 private:
  enum {
    kIcon = 1, kRename, kColor, kSetProfile, kNewProfile, kNewFolder, kLiveFolders, kLiveFeed,
    kShare, kExport, kManage, kDelete, kUseProfileTheme, kAllSnoozed, kDeleteWhy,
    kProfileBase = 100,
    kExportBase = 300,
  };
  void Closed();
  // Counts the menu closed and tells its opener, each exactly once.
  void Release() {
    if (std::exchange(held_, false)) SidebarMenuClosed();
    if (on_closed_) std::exchange(on_closed_, base::RepeatingClosure()).Run();
  }
  // Why Delete Space is greyed out (empty when it is not), as the line under it says (crescent/space_delete_policy.h).
  std::u16string DeleteWhy(Profile* owner) const {
    if (!FindSpace(owner->GetPrefs(), space_)) return std::u16string();
    return DeleteDisabledReason(DeleteKindFor(owner), CanEditSpaces(owner), window_ && CanUseArchive(window_.get()));
  }

  Window window_;
  base::FilePath profile_;
  std::string space_;
  base::RepeatingClosure on_closed_;
  bool held_ = false;
  ui::SimpleMenuModel menu_, profiles_, live_, export_;
  std::vector<base::FilePath> profile_paths_;
  std::vector<std::string> export_ids_;
  std::unique_ptr<views::MenuRunner> runner_;
  base::WeakPtrFactory<SpaceMenu> weak_{this};
};

// One Space menu at a time; it outlives the view that opened it.
std::unique_ptr<SpaceMenu>& CurrentMenu() {
  static base::NoDestructor<std::unique_ptr<SpaceMenu>> menu;
  return *menu;
}

void SpaceMenu::Closed() {
  Release();
  // Deleting the runner from its own callback is not allowed; drop it later.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(
                     [](base::WeakPtr<SpaceMenu> menu) {
                       if (menu && CurrentMenu().get() == menu.get()) CurrentMenu().reset();
                     },
                     weak_.GetWeakPtr()));
}

// ------------------------------------------------------------- Title row --

// The row's "⋯". It tells the row when the keyboard arrives and leaves, so the row shows the button while the keyboard is
// on it (the row's own focus moves to the button on Tab), and where the pointer moves, drags and lets go over it (a
// button gets those instead of the row). Its glyph is painted only while the row is active, in every button state: the
// slot and the focus target stay.
class SpaceTitleOptions : public views::LabelButton {
  METADATA_HEADER(SpaceTitleOptions, views::LabelButton)

 public:
  // A null event: the pointer's capture was lost.
  using PointerCallback = base::RepeatingCallback<void(const ui::MouseEvent*)>;
  SpaceTitleOptions(PressedCallback callback, const std::u16string& text, base::RepeatingCallback<void(bool)> focus_changed,
                    PointerCallback pointer)
      : views::LabelButton(std::move(callback), text), focus_changed_(std::move(focus_changed)), pointer_(std::move(pointer)) {}
  void SetGlyphShown(bool shown) {
    // The label itself is hidden too: with forced (high-contrast) colours Chromium puts the label on its own layer, which
    // PaintChildren does not reach. The button keeps its fixed size, focus and accessible name.
    label()->SetVisible(shown);
    if (std::exchange(glyph_shown_, shown) != shown) SchedulePaint();
  }
  // The "⋯" is the button's child label (LabelButton::OnPaint is final; the button paints no glyph of its own): its
  // children are painted only while the row is active (the focus ring is a child as well, and the keyboard is only ever on
  // a button whose row is active).
  void PaintChildren(const views::PaintInfo& info) override {
    if (glyph_shown_) views::LabelButton::PaintChildren(info);
  }
  void OnFocus() override {
    views::LabelButton::OnFocus();
    focus_changed_.Run(true);
  }
  void OnBlur() override {
    views::LabelButton::OnBlur();
    focus_changed_.Run(false);
  }
  void OnMouseMoved(const ui::MouseEvent& event) override {
    views::LabelButton::OnMouseMoved(event);
    pointer_.Run(&event);
  }
  bool OnMouseDragged(const ui::MouseEvent& event) override {
    const bool handled = views::LabelButton::OnMouseDragged(event);
    pointer_.Run(&event);
    return handled;
  }
  void OnMouseReleased(const ui::MouseEvent& event) override {
    views::LabelButton::OnMouseReleased(event);
    pointer_.Run(&event);
  }
  void OnMouseCaptureLost() override {
    views::LabelButton::OnMouseCaptureLost();
    pointer_.Run(nullptr);
  }

 private:
  base::RepeatingCallback<void(bool)> focus_changed_;
  PointerCallback pointer_;
  bool glyph_shown_ = false;
};

BEGIN_METADATA(SpaceTitleOptions)
END_METADATA

// The Space's name at the top of the sidebar, as Arc's is: the whole row is highlighted under the pointer (and while the
// keyboard is on it or its menu is open) and shows "⋯" at its end then, which opens the Space menu; so does a right-click
// anywhere on the row, Shift+F10 and the context-menu key. Double-click renames.
class SpaceTitleRow : public views::View, public views::ContextMenuController {
  METADATA_HEADER(SpaceTitleRow, views::View)

 public:
  explicit SpaceTitleRow(BrowserWindowInterface* browser) : window_(browser->GetWeakPtr()) {
    // The pointer on the button is still on the row.
    SetNotifyEnterExitOnChild(true);
    SetFocusBehavior(views::View::FocusBehavior::ALWAYS);
    auto* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kHorizontal,
        gfx::Insets::TLBR(kSpaceTitleTop, kSpaceTitleStart, kSpaceTitleBottom, kSpaceTitleEnd), kSpaceTitleGap));
    layout->set_cross_axis_alignment(views::BoxLayout::CrossAxisAlignment::kCenter);
    icon_ = AddChildView(std::make_unique<views::Label>());
    icon_->SetFontList(icon_->font_list().DeriveWithSizeDelta(kSpaceTitleIconDelta));
    name_ = AddChildView(std::make_unique<views::Label>());
    name_->SetFontList(name_->font_list().DeriveWithSizeDelta(kSpaceTitleNameDelta).DeriveWithWeight(gfx::Font::Weight::SEMIBOLD));
    name_->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    name_->SetElideBehavior(gfx::ELIDE_TAIL);
    layout->SetFlexForView(name_, 1);
    for (auto* label : {icon_.get(), name_.get()}) {
      label->SetSubpixelRenderingEnabled(false);
      label->SetAutoColorReadabilityEnabled(false);
      label->SetCanProcessEventsWithinSubtree(false);
    }
    options_ = AddChildView(std::make_unique<SpaceTitleOptions>(
        base::BindRepeating(&SpaceTitleRow::OpenMenu, base::Unretained(this)), u"⋯",
        base::BindRepeating(&SpaceTitleRow::ButtonFocusChanged, base::Unretained(this)),
        base::BindRepeating(&SpaceTitleRow::PointerOnButton, base::Unretained(this))));
    options_->SetTextSubpixelRenderingEnabled(false);
    options_->SetPreferredSize(gfx::Size(kSpaceTitleOptionsWidth, kSpaceTitleOptionsHeight));
    options_->SetGlyphShown(false);  // idle until the row is active (the label starts visible)
    options_->SetTooltipText(u"Space options");
    options_->SetFocusBehavior(views::View::FocusBehavior::ALWAYS);
    // The same menu from the button's own right-click and context-menu key.
    options_->set_context_menu_controller(this);
    set_context_menu_controller(this);
    SetID(kSpaceTitleRowViewId);
    GetViewAccessibility().SetRole(ax::mojom::Role::kGroup);
    Update();
  }

  // The colour provider switched (light/dark, a theme): the name and the options follow the tokens as they are now.
  void OnThemeChanged() override {
    views::View::OnThemeChanged();
    Update();
  }

  void Update() {
    BrowserWindowInterface* browser = window_.get();
    const std::string space = browser && CanUseSpaces(browser) ? ActiveSpace(browser) : std::string();
    const auto* record = space.empty() ? nullptr : FindSpace(browser->GetProfile()->GetPrefs(), space);
    SetVisible(record != nullptr);
    if (!record) return;
    space_ = space;
    const std::u16string name = base::UTF8ToUTF16(*record->FindString("name"));
    const std::u16string icon = SpaceIcon(*record);
    icon_->SetText(icon);
    icon_->SetVisible(!icon.empty());
    name_->SetText(name);
    const auto tokens = CurrentThemeTokens(browser->GetProfile());
    name_->SetEnabledColor(tokens.tab_text);
    options_->SetEnabledTextColors(tokens.tab_text);
    options_->GetViewAccessibility().SetName(u"Space options: " + name);
    GetViewAccessibility().SetName(u"Space: " + name);
    UpdateOptions();
  }

  void OnMouseEntered(const ui::MouseEvent&) override {
    SetHovered(true);
  }
  void OnMouseExited(const ui::MouseEvent&) override {
    SetHovered(false);
  }
  // Views keeps the same mouse-move handler through a captured drag that leaves the row and comes back, and sends no
  // second enter: every move, drag and release over the row (or its button) says whether the pointer is on it.
  void OnMouseMoved(const ui::MouseEvent& event) override {
    views::View::OnMouseMoved(event);
    PointerAt(this, &event);
  }
  bool OnMouseDragged(const ui::MouseEvent& event) override {
    const bool handled = views::View::OnMouseDragged(event);
    PointerAt(this, &event);
    return handled;
  }
  void OnMouseReleased(const ui::MouseEvent& event) override {
    views::View::OnMouseReleased(event);
    PointerAt(this, &event);
  }
  void OnMouseCaptureLost() override {
    views::View::OnMouseCaptureLost();
    PointerAt(this, nullptr);
  }
  void OnFocus() override {
    views::View::OnFocus();
    row_focused_ = true;
    UpdateOptions();
  }
  void OnBlur() override {
    views::View::OnBlur();
    row_focused_ = false;
    UpdateOptions();
  }
  // The highlight of a row, as the pins' rows have it: the sidebar text's colour, faint, rounded.
  void OnPaintBackground(gfx::Canvas* canvas) override {
    if (!Active()) return;
    const ui::NativeTheme* theme = GetNativeTheme();
    const bool contrast = theme && theme->preferred_contrast() == ui::NativeTheme::PreferredContrast::kMore;
    cc::PaintFlags flags;
    flags.setAntiAlias(true);
    flags.setColor(SkColorSetA(name_->GetEnabledColor(), SplitRowHoverAlpha(contrast)));
    // The content sits below the top padding's middle: the highlight is centred on it.
    gfx::RectF row(GetLocalBounds());
    row.Inset(gfx::InsetsF::TLBR(kSpaceTitleHighlightTop, 0, kSpaceTitleHighlightBottom, 0));
    canvas->DrawRoundRect(row, kSpaceTitleRowRadius, flags);
  }
  // Shift+F10. (The context-menu key is handled before a view sees it, and on a Mac the right Command key reaches a view
  // as that key, so no row-level branch takes it.) Pressed on the button, it comes here as well.
  bool OnKeyPressed(const ui::KeyEvent& event) override {
    if (event.key_code() == ui::VKEY_F10 && event.IsShiftDown() && !event.IsControlDown() && !event.IsAltDown() &&
        !event.IsCommandDown()) {
      ShowContextMenu(GetKeyboardContextMenuLocation(), ui::mojom::MenuSourceType::kKeyboard);
      return true;
    }
    return views::View::OnKeyPressed(event);
  }
  bool OnMousePressed(const ui::MouseEvent& event) override {
    // Claim left presses so the second click of a double-click comes here,
    // not to the tab list behind. Double-click renames (Arc).
    if (!event.IsOnlyLeftMouseButton()) return views::View::OnMousePressed(event);
    if (event.GetClickCount() == 2 && window_ && !space_.empty()) {
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE, base::BindOnce(
                         [](Window window, std::string id) {
                           if (window) ShowRenameSpace(window.get(), id);
                         },
                         window_, space_));
      return true;
    }
    return true;
  }

  void ShowContextMenuForViewImpl(views::View*, const gfx::Point& point, ui::mojom::MenuSourceType) override {
    Open(point, true);
  }

 private:
  bool Active() const { return SpaceTitleRowActive(hovered_, row_focused_ || button_focused_, menu_open_); }
  // The button keeps its place (the name does not move when it appears) and its glyph is painted only while the row is active.
  void UpdateOptions() {
    options_->SetGlyphShown(Active());
    SchedulePaint();
  }
  void PointerOnButton(const ui::MouseEvent* event) { PointerAt(options_.get(), event); }
  // Whether the pointer is on the row: where `event` (in `source`'s coordinates) is, or, with none, where it is now.
  void PointerAt(views::View* source, const ui::MouseEvent* event) {
    if (!event) {
      SetHovered(IsMouseHovered());
      return;
    }
    gfx::Point point = event->location();
    if (source != this) views::View::ConvertPointToTarget(source, this, &point);
    SetHovered(GetLocalBounds().Contains(point));
  }
  void SetHovered(bool hovered) {
    if (hovered_ == hovered) return;
    hovered_ = hovered;
    // A pointer that leaves the row fast, straight into the page, may send it no exit: while hovered, the row looks.
    if (hovered_) {
      hover_check_.Start(FROM_HERE, base::Milliseconds(100),
                         base::BindRepeating(&SpaceTitleRow::CheckHover, base::Unretained(this)));
    } else {
      hover_check_.Stop();
    }
    UpdateOptions();
  }
  void CheckHover() {
    if (!IsMouseHovered()) SetHovered(false);
  }
  void ButtonFocusChanged(bool focused) {
    button_focused_ = focused;
    UpdateOptions();
  }
  void OpenMenu() { Open(gfx::Point(), false); }
  void Open(const gfx::Point& point, bool context) {
    if (!window_ || space_.empty()) return;
    // Each menu says when it closes (also one that never started, or that another replaced); only the latest counts.
    const uint64_t menu = ++menu_generation_;
    menu_open_ = true;
    UpdateOptions();
    const base::WeakPtr<SpaceTitleRow> alive = weak_.GetWeakPtr();
    ShowSpaceMenu(window_.get(), window_->GetProfile()->GetPath(), space_, context ? static_cast<views::View*>(this) : options_.get(), point,
                  context, base::BindRepeating(&SpaceTitleRow::MenuClosed, alive, menu));
  }
  void MenuClosed(uint64_t menu) {
    if (menu != menu_generation_) return;
    menu_open_ = false;
    // The pointer may have left while the menu was up.
    if (hovered_ && !IsMouseHovered()) SetHovered(false);
    UpdateOptions();
  }

  Window window_;
  std::string space_;
  raw_ptr<views::Label> icon_ = nullptr;
  raw_ptr<views::Label> name_ = nullptr;
  raw_ptr<SpaceTitleOptions> options_ = nullptr;
  bool hovered_ = false;
  bool row_focused_ = false;
  bool button_focused_ = false;
  bool menu_open_ = false;
  uint64_t menu_generation_ = 0;
  base::RepeatingTimer hover_check_;
  base::WeakPtrFactory<SpaceTitleRow> weak_{this};
};

BEGIN_METADATA(SpaceTitleRow)
END_METADATA

}  // namespace

void AddUnloadedSpaceTabs(BrowserWindowInterface* window, const std::vector<SpaceTabSpec>& tabs,
                          std::string_view space) {
  if (tabs.empty()) return;
  Profile* profile = window->GetProfile();
  PauseImportedStoreUpdates(true);
  PauseSpaceRefresh(true);
  // Each tab put in invalidates the tab strip's layouts, and each of them calculated its target again (a pass over every tab view there is, more with every
  // tab): the strip calculates it once, when the last tab is in (TabLayoutBatch).
  TabLayoutBatch batch;
  for (const auto& spec : tabs) {
    auto entry = content::NavigationController::CreateNavigationEntry(
        GURL(spec.url), content::Referrer(), std::nullopt, std::nullopt,
        ui::PAGE_TRANSITION_AUTO_BOOKMARK, false, std::string(), profile, nullptr);
    entry->SetTitle(base::UTF8ToUTF16(spec.title));
    auto navigation = sessions::ContentSerializedNavigationBuilder::FromNavigationEntry(0, entry.get());
    // A restored entry needs a page state; without one the page commits an
    // invalid document sequence number and its renderer is killed (as
    // chrome_serialized_navigation_driver.cc does for rewritten entries).
    // From the rewritten URL, which the page loads. browser_tabrestore.cc
    // also repairs any restored entry that lacks one.
    navigation.set_encoded_page_state(blink::PageState::CreateFromURL(entry->GetURL()).ToEncodedData());
    std::map<std::string, std::string> stash = {{kSpaceIDKey, std::string(space)},
                                                {kPinNameKey, base::UTF16ToUTF8(spec.name)},
                                                {kNamesGivenKey, "1"},
                                                {kPinEmojiKey, base::UTF16ToUTF8(spec.emoji)}};
    if (!spec.identity.empty()) stash[kArchiveTabIdentityKey] = spec.identity;
    if (spec.pinned) {
      stash[kFolderIDKey] = spec.folder;
      stash[kSavedURLKey] = spec.url;
      stash[kStashedKey] = "1";  // Unloaded until opened.
      stash[kFavoriteKey] = spec.favorite ? "1" : "0";
      stash[kSnoozeUntilKey] = base::NumberToString(spec.snooze_until_ms);
      stash[kPinAddedKey] = base::NumberToString(spec.added_ms);
    }
    auto* model = window->GetTabStripModel();
    // Restored, unselected tabs stay unloaded until they are opened.
    auto* contents = chrome::AddRestoredTab(window, base::span_from_ref(navigation),
                           spec.pinned ? (spec.pinned_index >= 0 ? std::min(spec.pinned_index, model->IndexOfFirstNonPinnedTab())
                                                                 : model->IndexOfFirstNonPinnedTab())
                                       : model->count(),
                           /*selected_navigation=*/0, std::string(), std::nullopt, /*select=*/false,
                           /*pin=*/spec.pinned, base::TimeTicks(), base::Time(), nullptr,
                           sessions::SerializedUserAgentOverride(), stash,
                           /*from_session_restore=*/true, std::nullopt);
    FetchStoredIcon(contents, GURL(spec.url));
  }
  PauseImportedStoreUpdates(false);
  PauseSpaceRefresh(false);
  RefreshSpaces(window, false);
}

void ConfirmDeleteFolder(BrowserWindowInterface* window, const std::string& folder_id) {
  if (!window || !CanEditSpaces(window->GetProfile())) return;
  auto* prefs = window->GetProfile()->GetPrefs();
  const auto* record = FindSidebarFolder(prefs->GetDict(kSidebarFoldersPref), folder_id);
  const auto contents = CollectFolder(window->GetProfile(), folder_id);
  if (!record || !contents) return;
  // The pins no window holds (a closed window's) are pins of it too: they go to the Archive with the rest (CollectTablessPins; its imported panes are in `pending` already).
  const TablessPins tabless = CollectTablessPins(window->GetProfile(), "", contents->folders, contents->pending_pins);
  const size_t pins = contents->tabs.size() + contents->pending.size() + (tabless.specs.size() - tabless.imported.size());
  const size_t subfolders = contents->folders.size() - 1;
  std::u16string body;
  if (subfolders) {
    body = subfolders == 1 ? u"The folder inside it is deleted too."
                           : u"The " + base::NumberToString16(subfolders) + u" folders inside it are deleted too.";
  }
  if (pins) {
    if (!body.empty()) body += u" ";
    body += (pins == 1 ? u"Its pinned tab closes" : u"Its " + base::NumberToString16(pins) + u" pinned tabs close") +
            std::u16string(u"; closed tabs stay findable in the Archive.");
  }
  if (body.empty()) body = u"The folder is empty.";
  if (record->FindString(kLiveFeedKey)) body += u" The feed is no longer followed.";
  auto model = ui::DialogModel::Builder()
                   .SetTitle(u"Delete “" + base::UTF8ToUTF16(*record->FindString("name")) + u"”?")
                   .AddParagraph(ui::DialogModelLabel(body))
                   .AddOkButton(base::BindOnce(&DeleteFolder, window->GetWeakPtr(), folder_id),
                                ui::DialogModel::Button::Params().SetLabel(u"Delete Folder"))
                   .AddCancelButton(base::DoNothing())
                   .Build();
  constrained_window::ShowBrowserModal(std::move(model), DialogWindowFor(window));
}

void RemoveSpaceNow(BrowserWindowInterface* window, const std::string& space_id, removals::Why why, bool only_if_empty, const std::string& into) {
  if (window) DeleteSpace(window->GetWeakPtr(), space_id, into, why, only_if_empty);
}

bool SpaceMayBeDeletedBySync(BrowserWindowInterface* window, const std::string& space_id) {
  return window && SyncMayDeleteNow(window, window->GetProfile(), space_id);
}

bool RemoveLastSpaceNow(BrowserWindowInterface* window, const std::string& space_id, removals::Why why, bool only_if_empty, base::RepeatingCallback<bool()> unchanged) {
  if (!window || !CanEditSpaces(window->GetProfile())) return false;
  PrefService* prefs = window->GetProfile()->GetPrefs();
  if (!FindSpace(prefs, space_id)) return true;  // gone already
  // A deletion is under way (the window is moving to another Profile): sync asks again, and the person is not told "busy" each time.
  if (AnotherDeletionRunning()) return false;
  if (!IsLastRealSpace(SpaceChoices(prefs), space_id)) return false;  // (it is not the last any more: the ordinary removal of the round after takes it)
  if (!SyncMayDeleteNow(window, window->GetProfile(), space_id)) return false;  // a page the Archive cannot hold, or no Archive: the Space stays, and is tried again later
  // Sync asks every round until it is gone: the same Space is tried once in a few minutes (a refusal says its note once, and nothing is worked out again meanwhile).
  static base::NoDestructor<std::map<std::string, int64_t>> last_tries;
  const int64_t now = base::Time::Now().InMillisecondsSinceUnixEpoch();
  int64_t& last = (*last_tries)[space_id];
  if (!MaySyncTryDeletion(last, now)) return false;
  last = now;
  DeleteLastSpace(window->GetWeakPtr(), space_id, why, only_if_empty, std::move(unchanged));  // as Delete Space from the menu: after the window has moved to a Space of another Profile, its pages (Today tabs too) go into the Archive
  return !FindSpace(prefs, space_id);
}

namespace {
int g_open_sidebar_menus = 0;
}  // namespace
bool SidebarMenuOpen() { return g_open_sidebar_menus > 0; }
void SidebarMenuOpened() { ++g_open_sidebar_menus; }
void SidebarMenuClosed() { if (g_open_sidebar_menus > 0) --g_open_sidebar_menus; }

void ShowSpaceMenu(BrowserWindowInterface* window, const base::FilePath& profile, const std::string& space_id,
                   views::View* anchor, const gfx::Point& point, bool context_menu,
                   base::RepeatingClosure on_closed, SpaceMenuPlacement placement) {
  Profile* owner = LoadedProfile(profile);
  if (!window || !owner || !anchor || !FindSpace(owner->GetPrefs(), space_id)) {
    if (on_closed) on_closed.Run();
    return;
  }
  auto& current = CurrentMenu();
  // The menu this replaces closes first, and tells its opener so, before the new one starts.
  current.reset();
  current = std::make_unique<SpaceMenu>(window, profile, space_id, std::move(on_closed));
  current->Run(anchor, point, context_menu, placement);
}

void ShowSpaceProfileMenu(BrowserWindowInterface* window, const base::FilePath& profile, const std::string& space_id,
                          views::View* anchor, base::RepeatingClosure on_closed) {
  Profile* owner = LoadedProfile(profile);
  if (!window || !owner || !anchor || !FindSpace(owner->GetPrefs(), space_id)) {
    if (on_closed) on_closed.Run();
    return;
  }
  auto& current = CurrentMenu();
  current.reset();
  current = std::make_unique<SpaceMenu>(window, profile, space_id, std::move(on_closed));
  current->RunProfileList(anchor);
}

std::unique_ptr<views::View> CreateSpaceTitleRow(BrowserWindowInterface* browser) {
  return std::make_unique<SpaceTitleRow>(browser);
}

void UpdateSpaceTitleRow(views::View* row) {
  TRACE_EVENT0("views", "Crescent.UpdateSpaceTitleRow");
  if (auto* title = views::AsViewClass<SpaceTitleRow>(row)) title->Update();
}

void RefreshSpaceTitle(BrowserWindowInterface* browser) {
  auto* view = browser ? BrowserView::GetBrowserViewForBrowser(browser) : nullptr;
  if (view) UpdateSpaceTitleRow(view->GetViewByID(kSpaceTitleRowViewId));
}

// The ids of the Spaces a Profile's registry holds.

// One entry of the journal, put right (profile_delete_policy.h: RepairOf): a move that was not final is taken back, a final one is finished, and the entry is cleared; each written to disk before the
// next, so that a crash in the middle is put right again, to the same end, at the next start.
void RepairEntry(const MoveJournalEntry& entry, std::shared_ptr<base::ScopedClosureRunner> release, base::WeakPtr<Profile> source, Profile* target) {
  auto settlement = std::make_shared<Settlement>();
  settlement->journal = entry;
  settlement->writes = MoveWrites::ForRepair();
  auto* manager = g_browser_process->profile_manager();
  settlement->source = manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(entry.source));
  settlement->target = manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(entry.target));
  const std::optional<MoveRepair> what = RepairAtStart(entry, FactsOf(source.get()), FactsOf(target));
  if (!what) {
    LOG(ERROR) << "a Space move's Profile cannot be read; its entry is left for the next start";
    return;
  }
  // What the move copied, when the entry says: a take-back keeps in the receiving Profile whatever else is in the Space there (UndoAdoption).
  if (entry.copied) settlement->moved.emplace(entry.copied->begin(), entry.copied->end());
  const std::string key = MoveKey(settlement->source, entry.space);
  if (MovesInProgress().Begin(key)) settlement->key = key;  // (nothing of it is deleted while it is settled; the start holds it already: RepairInterruptedSpaceMoves)
  if (what == MoveRepair::kRollBack) {
    // The old Profile keeps the Space's pins (kept_pins.h): the receiving Profile's saved copies of them go, or, their Space gone, they would be put back into its Home.
    FlushPinSync();  // (first what waits to be noted, as in TakeBackCopies)
    std::set<std::string> old_pins;
    std::vector<std::string> copies;
    if (const auto kept = RetainedProfilePins(source.get())) {
      for (const RetainedPin& pin : *kept)
        if (pin.space == entry.space) old_pins.insert(pin.identity);
    }
    if (const auto kept = RetainedProfilePins(target)) {
      for (const RetainedPin& pin : *kept)
        if (pin.space == entry.adopted) copies.push_back(pin.identity);
    }
    for (const std::string& identity : PinsToForgetOnTakeBack(copies, old_pins)) ForgetRetainedPin(target, identity, removals::Why::kMoveTakenBack);
    FlushPinSync();
  }
  // (the settlement's last holder ends the phone sync hold: the release is kept until it is dropped)
  settlement->done = base::BindOnce([](std::shared_ptr<base::ScopedClosureRunner>, bool, const std::u16string&) {}, std::move(release));
  // A final move whose receiving Profile has lost the Space: the old one keeps it, and its Hub ids may have gone already.
  if (*what == MoveRepair::kClear && entry.final && source && FindSpace(source->GetPrefs(), entry.space)) return ClearWhenIdsAreBack(std::move(settlement));
  RunSettle(std::move(settlement), RepairSteps(*what), 0, /*ok=*/what != MoveRepair::kRollBack);
}

// Loads an entry's Profiles (`target_path` empty: the receiving Profile is gone) and puts it right. A Profile that cannot be read or loaded leaves the entry for the next start.
void RepairLoaded(MoveJournalEntry entry, base::FilePath source_path, base::FilePath target_path, std::shared_ptr<base::ScopedClosureRunner> release, bool unreadable) {
  if (unreadable) {
    LOG(ERROR) << "a Space move's Profile cannot be read; its entry is left for the next start";
    return;
  }
  profiles::LoadProfileAsync(source_path, base::BindOnce(
      [](MoveJournalEntry entry, base::FilePath target_path, std::shared_ptr<base::ScopedClosureRunner> release, Profile* source) {
        if (!source) return;
        if (target_path.empty()) {
          RepairEntry(entry, release, source->GetWeakPtr(), nullptr);
          return;
        }
        profiles::LoadProfileAsync(target_path, base::BindOnce(
            [](MoveJournalEntry entry, std::shared_ptr<base::ScopedClosureRunner> release, base::WeakPtr<Profile> source, Profile* target) {
              if (source && target) RepairEntry(entry, release, source, target);
            },
            entry, release, source->GetWeakPtr()));
      },
      entry, target_path, release));
}

void RepairInterruptedSpaceMoves() {
  auto* local = g_browser_process->local_state();
  auto* manager = g_browser_process->profile_manager();
  if (!local || !manager) return;
  StartDeadSpaceSweep();  // (tabs a move that was taken back left in a Profile's session: closed as its windows restore)
  std::vector<MoveJournalEntry> entries;
  for (const base::Value& value : local->GetList(kPendingSpaceMovesPref)) {
    if (std::optional<MoveJournalEntry> entry = ReadMoveJournalEntry(value)) {
      entries.push_back(*entry);
    } else {
      // An entry that cannot be read as it is (a field of the wrong type, no Space) is left as it is: nothing is repaired from a guess.
      LOG(ERROR) << "a Space move's journal entry cannot be read; it is left alone";
    }
  }
  if (entries.empty()) return;
  // Phone sync takes no snapshot while the entries are put right: a Space may be in two registries until then.
  const uint64_t hold = phone_sync::PhoneSync::Get()->BeginSpaceMove();
  // From now on, and not only once their Profiles are loaded, these Spaces are being moved: one exported or deleted in between would be settled from half of what there was.
  std::vector<std::string> keys;
  for (const MoveJournalEntry& entry : entries) {
    const std::string key = MoveKey(base::FilePath::FromUTF8Unsafe(entry.source), entry.space);
    if (MovesInProgress().Begin(key)) keys.push_back(key);
  }
  auto release = std::make_shared<base::ScopedClosureRunner>(base::BindOnce(
      [](uint64_t hold, std::vector<std::string> keys) {
        for (const std::string& key : keys) MovesInProgress().End(key);
        phone_sync::PhoneSync::Get()->EndSpaceMove(hold);
      },
      hold, std::move(keys)));
  for (const MoveJournalEntry& entry : entries) {
    const base::FilePath source_path = manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(entry.source));
    const base::FilePath target_path = manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(entry.target));
    // Asked first whether each is still a Profile: the load below would make one that is not. One that is being deleted is looked at again once it is gone.
    if (IsProfileBeingDeleted(source_path) || IsProfileBeingDeleted(target_path)) continue;
    ProfileAttributesStorage& profiles_listed = manager->GetProfileAttributesStorage();
    const bool source_listed = profiles_listed.GetProfileAttributesWithPath(source_path) != nullptr;
    const bool target_listed = profiles_listed.GetProfileAttributesWithPath(target_path) != nullptr;
    if (!source_listed) {
      RepairEntry(entry, release, nullptr, nullptr);  // the old Profile is gone: whatever the receiving Profile holds is all there is
      continue;
    }
    std::vector<base::FilePath> paths{source_path};
    if (target_listed) paths.push_back(target_path);
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE}, base::BindOnce(&AnyPreferencesUnreadable, std::move(paths)),
        base::BindOnce(&RepairLoaded, entry, source_path, target_listed ? target_path : base::FilePath(), release));
  }
}

std::set<std::string> SnapshotIdsHeldBy(Profile* profile) {
  return SnapshotIdsShownBy(SnapshotAddressesOf(profile));
}

std::set<std::string> UnopenedImportedIdsHeldBy(Profile* profile) {
  return profile ? UnopenedImportedIds(profile, "") : std::set<std::string>();
}

size_t SnapshotsInSpace(Profile* profile, const std::string& space_id) {
  return SnapshotsInSpaceOf(profile, space_id);
}

size_t UnopenedImportedInSpace(Profile* profile, const std::string& space_id) {
  return UnopenedImportedIds(profile, space_id).size();
}

std::set<std::string> OpenPageIdentitiesHeldBy(Profile* profile, bool normal_windows_only) {
  std::vector<OpenWindowFacts> windows;
  if (!profile) return {};
  ForEachCurrentBrowserWindowInterfaceOrderedByActivation([&](BrowserWindowInterface* browser) {
    TabStripModel* model = browser->GetProfile() == profile && !browser->IsDeleteScheduled() ? browser->GetTabStripModel() : nullptr;
    if (!model) return true;
    OpenWindowFacts facts;
    switch (browser->GetType()) {
      case BrowserWindowInterface::TYPE_NORMAL: facts.kind = WindowKind::kNormal; break;
      case BrowserWindowInterface::TYPE_POPUP: facts.kind = WindowKind::kPopup; break;
      case BrowserWindowInterface::TYPE_APP:
      case BrowserWindowInterface::TYPE_APP_POPUP: facts.kind = WindowKind::kApp; break;
      default: facts.kind = WindowKind::kOther; break;
    }
    for (tabs::TabInterface* tab : *model) {
      content::WebContents* contents = tab->GetContents();
      const GURL url = contents->GetVisibleURL();
      facts.tabs.push_back({TabArchiveIdentity(contents), IsFavorite(contents), url.is_empty() || !url.is_valid() || (url.SchemeIs("chrome") && url.host() == "newtab")});
    }
    windows.push_back(std::move(facts));
    return true;
  });
  return OpenPageIdentities(windows, normal_windows_only ? WindowsCounted::kNormalOnly : WindowsCounted::kAll);
}

bool NoteIfSpaceTakesNoFolder(BrowserWindowInterface* window, const std::string& space_id) {
  if (!window || !SpaceMovesNow(SpaceRowProfileName(window->GetProfile()->GetPath()), space_id)) return false;
  // (after the dialog that asks has closed)
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(
      [](Window window) {
        if (window && window->GetWindow()) ShowProfileNote(window->GetWindow()->GetNativeWindow(), u"The folder was not made", UnsettledMoveNote());
      },
      window->GetWeakPtr()));
  return true;
}

void ExportSpaceForTesting(BrowserWindowInterface* window, const std::string& space_id, const std::string& target_id) {
  ExportSpace(window->GetWeakPtr(), space_id, target_id);
}

bool SpaceMoveUnderWay(const std::string& profile, const std::string& space) {
  PrefService* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  return local && local->FindPreference(kPendingSpaceMovesPref) && SpaceIsMoving(local->GetList(kPendingSpaceMovesPref), profile, space, [](const MoveJournalEntry& entry) {
    return MovesInProgress().Contains(MoveKey(base::FilePath::FromUTF8Unsafe(entry.source), entry.space));
  });
}

bool NoteIfSpaceCannotMove(BrowserWindowInterface* window, const std::string& space_id) {
  Profile* profile = window ? window->GetProfile() : nullptr;
  if (!profile) return false;
  if (SpaceMovesNow(SpaceRowProfileName(profile->GetPath()), space_id)) {
    ShowProfileNote(window->GetWindow() ? window->GetWindow()->GetNativeWindow() : gfx::NativeWindow(), u"The Space was not moved", UnsettledMoveNote());
    return true;
  }
  // The move's own capture is asked (the same rule, whichever way it stops): a Profile is not made for a move it would stop.
  const Captured captured = CaptureSpace(profile, space_id);
  if (captured.gone) {
    // The Space is not in the Profile any more: a Profile is not made for it either.
    ShowProfileNote(window->GetWindow() ? window->GetWindow()->GetNativeWindow() : gfx::NativeWindow(), u"The Space was not moved", u"This Space is not in the Profile any more.");
    return true;
  }
  if (!captured.stops) return false;
  ShowProfileNote(window->GetWindow() ? window->GetWindow()->GetNativeWindow() : gfx::NativeWindow(), u"The Space was not moved",
                  captured.uncarriable_pin ? UncarriablePinNote() : SpacesCannotMoveNote(captured.snapshots, captured.imported, /*deleting_a_profile=*/false));
  return true;
}

size_t SnapshotsInRow(Profile* profile, bool is_folder, const std::string& folder, tabs::TabInterface* tab) {
  std::vector<std::string> addresses;
  const auto add_page = [&](content::WebContents* contents) {
    addresses.push_back(contents->GetVisibleURL().spec());
    addresses.push_back(SavedURL(contents).spec());
  };
  if (!is_folder) {
    if (tab) add_page(tab->GetContents());
    return SnapshotIdsShownBy(addresses).size();
  }
  if (!profile) return 0;
  const auto contents = CollectFolder(profile, folder);
  if (!contents) return 0;
  for (const auto& weak : contents->tabs)
    if (weak) add_page(weak.get());
  if (const std::optional<std::vector<RetainedPin>> kept = RetainedProfilePins(profile))
    for (const RetainedPin& pin : *kept)
      if (contents->folders.contains(pin.folder)) addresses.push_back(pin.url);
  for (const ImportedPin& pin : contents->pending_pins) addresses.push_back(pin.url);
  return SnapshotIdsShownBy(addresses).size();
}

namespace {
// A pin or folder on its way to another Profile. It is made again there, under new ids, and leaves here only once the other Profile's files have it. In this order:
//   1. The pages and folders are made in the other Profile's window, in their place (StartRowMove).
//   2. Its preferences are written, in one write with the pins it keeps, its folders and their places, and its session; both are waited for, and the file is read back (LetGoOfRow). This is the moment the move counts.
//   3. Everything is looked at once more, here and there. If anybody has changed anything meanwhile, that wins and nothing is moved (TakeBackRowMove).
//   4. The pages leave this Profile: its windows, its lists with a deletion marker each that says where the thing went (what is sent to other computers waits by it: removal_markers.h), and its session; a folder
//      goes last, when it is empty (WriteOldProfile, LetGoOfFolder).
// A kill leaves a page here, there or in both, never in neither. In both, each is an ordinary page: no start and no window that is opened again takes one away because of a move; the second is the person's to close.
// The move holds its keys of both Spaces and sync's hold until it is over, and it is over in time, whatever does not answer.
struct RowMoveToProfile {
  // Every end of the move (done, taken back, or not answered in time) comes here once: the Spaces' keys and phone sync's hold are let go and `done` is told. A reply that comes later does nothing.
  void Finish(bool ok) {
    if (ended) return;
    ended = true;
    moved = ok;
    watchdog.Stop();
    for (const std::string& key : keys) MovesInProgress().End(key);
    keys.clear();
    if (hold) {
      if (auto* sync = phone_sync::PhoneSync::Get()) sync->EndSpaceMove(hold);
      hold = 0;
    }
    moved_away.reset();
    markers_to_come.RunAndReset();
    keep_alive.clear();
    // Told a moment later: whoever asked then changes windows, which must not happen inside this object's end. (At shutdown there is no task runner to tell.)
    if (done && base::SingleThreadTaskRunner::HasCurrentDefault())
    {
      std::vector<std::string> made;
      for (const SpaceTabSpec& spec : specs) made.push_back(spec.identity);
      base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(std::move(done), ok, std::move(made)));
    }
  }
  ~RowMoveToProfile() { Finish(moved); }  // only a fallback
  std::vector<std::unique_ptr<ScopedProfileKeepAlive>> keep_alive;  // both Profiles stay until the end: one whose last window is closed meanwhile could not be put right
  std::vector<HeldPage> as_made;                                     // step 1: each page there, once it has its place
  std::vector<std::pair<std::string, std::string>> folders_as_made;     // and each folder, parents first: its id, and what it is (FolderAsItIs)
  std::map<std::string, OutlinePlacement> places_before, places_given;  // of the other Profile's folders, before the row was put among them and after it
  int writes_left = 2;
  bool writes_held = true;
  bool in_time = true;  // (false: nothing has said what the other Profile's file holds)
  bool slowed = false;  // (tests: RowMoveQa)
  bool over = false;    // it is taken back, or the pages have left: what still answers of step 2 does nothing
  // Taken back: why, what went there again, the places given back, and whether something stays.
  std::u16string why_not;
  std::set<std::string> taken_pages, taken_folders;
  std::map<std::string, OutlinePlacement> places_back;
  bool a_copy_stays = false;
  base::ScopedClosureRunner markers_to_come;  // (MarkersToCome)
  // Step 4: what each thing is called now (a marker made for one says so while `moved_away` lives), the pins that must have a marker, and the folders as they were when the pages left.
  std::map<std::string, std::string> now_called;
  std::unique_ptr<ScopedMovedAway> moved_away;
  std::set<std::string> old_pins;
  std::map<std::string, std::string> folders_left;
  base::WeakPtr<BrowserWindowInterface> from, to;
  base::WeakPtr<BrowserWindowInterface> notes;  // the window the person is looking at (the Library's): where a take-back says why
  base::FilePath source, target;
  bool is_folder = false;
  bool first = false;
  bool placed = false;      // the pages have a place among the others there (a drop), not just the end of their list
  bool from_today = false;  // the page was a Today tab here (nothing of a pin is kept of it)
  bool to_today = false;    // and it is made in the other Profile's Today, before `today_before` or after `today_after` (tabs of its window)
  bool to_favorites = false;  // or among its Favorites, from `slot` on
  int slot = 0;
  base::WeakPtr<tabs::TabInterface> today_before, today_after;
  std::string folder, to_space, list, before;
  std::vector<SpaceTabSpec> specs;                            // what the other Profile was given
  std::vector<base::WeakPtr<content::WebContents>> closing;   // the open pins here that go
  std::set<std::string> forgotten, source_folders_gone;
  std::set<std::string> identities;  // of every page that leaves (set when the row is looked at again)
  std::vector<std::string> keys;
  std::vector<std::string> other_pins;  // a move of several tabs: the identities of the pins after the first (the first is `specs.front()`), whose kept records go as its does
  base::OnceCallback<void(bool, std::vector<std::string>)> done;  // runs with whether every page moved, and the identities the pages have in the other Profile, in order
  std::vector<std::string> old_identities;  // the identity each of `specs` had here: the pages are made in the other Profile under identities of their own, never the old ones
  std::vector<base::WeakPtr<tabs::TabInterface>> tabs;  // a move of tabs: the tabs
  RowContent copied;                                   // what was copied, looked at again before anything leaves here (ReadRowNow)
  std::vector<base::WeakPtr<tabs::TabInterface>> holders;  // the tabs that held the row when it was copied
  std::vector<HeldPage> held;                               // and each as it was
  bool moved = false;
  bool ended = false;
  uint64_t hold = 0;
  base::OneShotTimer watchdog;
};

// A page of the old Profile as a move looks at it: its identity and its state (RowPageState). Nothing for a page that cannot be carried now, or that may not move: the rules of the start
// (a split view, a Today tab in a tab group) hold at the end too.
std::optional<std::pair<std::string, std::string>> RowPageOf(BrowserWindowInterface* browser, tabs::TabInterface* tab) {
  const bool pinned = tab->IsPinned();
  content::WebContents* contents = tab->GetContents();
  if (tab->IsSplit() || (!pinned && tab->GetGroup())) return std::nullopt;
  const bool favorite = pinned && IsFavorite(contents);
  const auto spec = pinned ? CarriedPin(tab) : CarriedToday(tab);
  if (!spec) return std::nullopt;
  // (a Favorite is the Profile's: which Space it was made in says nothing of it)
  return std::pair(spec->identity, RowPageState(spec->url, pinned, favorite ? std::string() : SpaceForTab(browser, tab), pinned ? TabFolder(contents) : std::string(), base::UTF16ToUTF8(spec->name),
                                                base::UTF16ToUTF8(spec->emoji), pinned ? SnoozeUntil(contents) : 0, favorite));
}

// The row as the old Profile holds it right now, collected afresh (every open copy of a pin in every window, a window opened meanwhile and a tab whose page was replaced included; a Today tab by
// its TabInterface; for a folder its folders, open pins, kept pins and imported pins not made yet): what it is compared with before anything leaves, and what is then closed.
struct RowNow {
  bool ok = true;       // false: a tab is gone, cannot be carried or may not move any more
  bool differ = false;  // copies of one pin that are not the same (another address, another folder)
  RowContent content;
  std::vector<base::WeakPtr<content::WebContents>> closing;
  std::vector<base::WeakPtr<tabs::TabInterface>> held;  // the tabs that count
  std::set<std::string> identities;                     // of every page
};
RowNow ReadRowNow(Profile* source, BrowserWindowInterface* from, bool is_folder, const std::string& folder, const std::vector<base::WeakPtr<tabs::TabInterface>>& tabs) {
  RowNow now;
  if (!source) {
    now.ok = false;
    return now;
  }
  const auto count = [&](BrowserWindowInterface* browser, tabs::TabInterface* tab) {
    const auto page = RowPageOf(browser, tab);
    if (!page) {
      now.ok = false;
      return;
    }
    now.content.pages[page->first].insert(page->second);
    now.identities.insert(page->first);
    now.closing.push_back(tab->GetContents()->GetWeakPtr());
    now.held.push_back(tab->GetWeakPtr());
  };
  // Every open copy of these pins, in every window of the Profile.
  const auto count_copies = [&](const std::set<std::string>& pins) {
    for (auto* browser : ProfileWindows(source))
      for (auto* tab : *browser->GetTabStripModel())
        if (tab->IsPinned() && pins.contains(TabArchiveIdentity(tab->GetContents()))) count(browser, tab);
  };
  std::string space;
  if (!is_folder) {
    std::set<std::string> pins;
    for (const auto& weak : tabs) {
      tabs::TabInterface* tab = weak.get();
      if (!from || !tab || tab->GetBrowserWindowInterface() != from || from->GetTabStripModel()->GetIndexOfTab(tab) == TabStripModel::kNoTab) {
        now.ok = false;
        return now;
      }
      if (tab->IsPinned()) pins.insert(TabArchiveIdentity(tab->GetContents()));
      else count(from, tab);
    }
    count_copies(pins);
  } else {
    const auto contents = CollectFolder(source, folder);
    if (!contents) {
      now.ok = false;
      return now;
    }
    const base::DictValue stored = source->GetPrefs()->GetDict(kSidebarFoldersPref).Clone();
    if (const base::DictValue* record = FindSidebarFolder(stored, folder)) space = *record->FindString("space_id");
    for (const std::string& id : contents->folders) {
      const base::DictValue* record = FindSidebarFolder(stored, id);
      if (!record) continue;
      base::DictValue whole = record->Clone();
      whole.Remove("collapsed");  // (how it is shown, not what it holds)
      now.content.folders[id] = WholeRecord(whole);
    }
    std::set<std::string> pins;
    for (const auto& weak : contents->tabs)
      if (weak) pins.insert(TabArchiveIdentity(weak.get()));
    count_copies(pins);
    // The same Space for every page of the row, open or not.
    for (const SpaceTabSpec& spec : CollectTablessPins(source, "", contents->folders, {}).specs)
      now.content.pages[spec.identity].insert(RowPageState(spec.url, true, space, spec.folder, base::UTF16ToUTF8(spec.name), base::UTF16ToUTF8(spec.emoji), spec.snooze_until_ms));
    for (const ImportedPin& pin : contents->pending_pins)
      now.content.pages[pin.id].insert(RowPageState(pin.url, true, space, pin.folder_id, pin.custom_name, pin.emoji, 0));
  }
  for (const auto& [identity, states] : now.content.pages)
    if (states.size() > 1) now.differ = true;
  return now;
}

// Said over the window the person is in (the Library's), else over the window the row was in, else the receiving one: `from` may be a hidden window of its Profile.
void NoteRowNotMoved(const RowMoveToProfile& move, const std::u16string& note) {
  for (const base::WeakPtr<BrowserWindowInterface>* window : {&move.notes, &move.from, &move.to}) {
    if (*window && (*window)->GetWindow()) {
      ShowProfileNote((*window)->GetWindow()->GetNativeWindow(), u"Nothing was moved", note);
      return;
    }
  }
}

// The pages are in the other Profile and have left this one, and its files could not be written, or did not answer in time: said as it is.
void NoteOldProfileNotSaved(const RowMoveToProfile& move) {
  for (const base::WeakPtr<BrowserWindowInterface>* window : {&move.notes, &move.from, &move.to}) {
    if (*window && (*window)->GetWindow()) {
      ShowProfileNote((*window)->GetWindow()->GetNativeWindow(), u"Moved, but perhaps not all of it was saved", u"The old Profile was not saved in time on this computer. After a restart its pages may be there once more.");
      return;
    }
  }
}

// The name a person knows a Profile by.
std::u16string ProfileShownName(const base::FilePath& path) {
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  const ProfileAttributesEntry* entry = manager ? manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(path) : nullptr;
  return entry ? entry->GetLocalProfileName() : u"the other Profile";
}
base::FilePath PreferencesFile(const base::FilePath& profile) { return profile.Append(chrome::kPreferencesFilename); }

// One entry of a list of records in a Profile's file, by its "id": what is compared with what the browser has of it.
std::map<std::string, base::Value> RecordsById(const base::ListValue* list) {
  std::map<std::string, base::Value> out;
  if (list)
    for (const base::Value& record : *list)
      if (const std::string* id = record.is_dict() ? record.GetDict().FindString("id") : nullptr) out.emplace(*id, record.Clone());
  return out;
}
std::map<std::string, base::Value> FolderRecords(const base::DictValue* stored) { return RecordsById(stored ? stored->FindList("folders") : nullptr); }

// Whether the page is on its way to another one: a link somebody pressed, or Back, whose answer has not come. The tab still shows the old page and its address, so
// nothing else says so. One that is only being loaded or loaded again shows the page it is on its way to.
bool GoesOnToAnotherPage(content::WebContents* contents) {
  if (!contents->HasUncommittedNavigationInPrimaryMainFrame()) return false;
  auto& pages = contents->GetController();
  return !pages.GetPendingEntry() || pages.GetPendingEntry() != pages.GetVisibleEntry();
}

// The keys pressed in a page since it was first asked: what is typed into a page in which something was typed before is told by nothing else.
class KeysPressed : public content::WebContentsObserver, public content::WebContentsUserData<KeysPressed> {
 public:
  // The page's own number, and its keys.
  static std::pair<int, int> In(content::WebContents* contents) {
    CreateForWebContents(contents);  // (nothing when it is there already)
    const KeysPressed* pressed = FromWebContents(contents);
    return {pressed->number_, pressed->keys_};
  }
  void DidGetUserInteraction(const blink::WebInputEvent& event) override { keys_ += event.GetType() == blink::WebInputEvent::Type::kRawKeyDown; }

 private:
  friend class content::WebContentsUserData<KeysPressed>;
  explicit KeysPressed(content::WebContents* contents) : content::WebContentsObserver(contents), content::WebContentsUserData<KeysPressed>(*contents) {}
  static int NextNumber() {
    static int number = 0;
    return ++number;
  }
  const int number_ = NextNumber();
  int keys_ = 0;
  WEB_CONTENTS_USER_DATA_KEY_DECL();
};
WEB_CONTENTS_USER_DATA_KEY_IMPL(KeysPressed);

// The pages that go when a tab closes: its own, the one in its Peek, and one it keeps open in a small window above the others (a document in picture in picture).
std::vector<content::WebContents*> PagesOf(tabs::TabInterface* tab) {
  std::vector<content::WebContents*> out{tab->GetContents()};
  if (auto* peek = PeekPageOf(tab)) out.push_back(peek);
  if (auto* above = PictureInPictureWindowManager::GetInstance(); above->GetWebContents() == tab->GetContents() && above->GetChildWebContents()) out.push_back(above->GetChildWebContents());
  return out;
}

// Whether the page may have text that a person typed and that is nowhere else: typed since it was loaded, or kept with a page that is not loaded. (Sent by the page itself, as in a chat, it still counts: nothing says so.)
bool PageMayHaveTypedText(content::WebContents* page) { return EditedByPerson(page) || HoldsDraft(page); }
bool MayHaveTypedText(tabs::TabInterface* tab) { return std::ranges::any_of(PagesOf(tab), &PageMayHaveTypedText); }

TypedPages TypedPagesAmong(const std::vector<base::WeakPtr<content::WebContents>>& pages) {
  TypedPages out;
  for (const auto& contents : pages)
    if (auto* tab = contents ? tabs::TabInterface::MaybeGetFromContents(contents.get()) : nullptr)
      for (content::WebContents* page : PagesOf(tab))
        if (PageMayHaveTypedText(page)) out.insert(KeysPressed::In(page));
  return out;
}

// What a person has done in the pages of a tab, as far as it is seen.
std::string UseOf(tabs::TabInterface* tab) {
  std::string out;
  for (content::WebContents* page : PagesOf(tab)) {
    const auto [number, keys] = KeysPressed::In(page);
    if (page != tab->GetContents()) out += " with " + base::NumberToString(number);
    if (PageMayHaveTypedText(page)) out += " typed " + base::NumberToString(keys);  // (keys that type nothing, as Space in a video, change nothing that could be lost)
  }
  return out;
}

// A tab that holds a page of a move, as a person sees it (move_to_policy.h).
HeldPage HeldPageOf(BrowserWindowInterface* browser, tabs::TabInterface* tab) {
  content::WebContents* contents = tab->GetContents();
  const bool pinned = tab->IsPinned(), favorite = pinned && IsFavorite(contents);
  const std::string space = favorite ? std::string() : SpaceForTab(browser, tab), folder = pinned && !favorite ? TabFolder(contents) : std::string();
  HeldPage out;
  out.tab = tab->GetHandle().raw_value();
  out.identity = TabArchiveIdentity(contents);
  const GURL saved = SavedURL(contents);
  out.shown = contents->GetVisibleURL().spec();
  out.saved = pinned && saved.is_valid() ? saved.spec() : out.shown;
  out.state = RowPageState(pinned ? out.saved : std::string(), pinned, space, folder, base::UTF16ToUTF8(PinName(contents)), base::UTF16ToUTF8(PinEmoji(contents)), pinned ? SnoozeUntil(contents) : 0, favorite);
  // Its neighbours in its own list (the pins of one folder, the Favorites, the Today of one Space): what else the strip has between them says nothing of its place.
  auto* model = browser->GetTabStripModel();
  const auto neighbour = [&](int step) {
    for (int i = model->GetIndexOfTab(tab) + step; i >= 0 && i < model->count(); i += step) {
      tabs::TabInterface* other = model->GetTabAtIndex(i);
      if (other->IsPinned() != pinned || (pinned && IsFavorite(other->GetContents()) != favorite)) continue;
      if (favorite || (SpaceForTab(browser, other) == space && (!pinned || TabFolder(other->GetContents()) == folder))) return TabArchiveIdentity(other->GetContents());
    }
    return std::string();
  };
  out.before = neighbour(-1);
  out.after = neighbour(1);
  if (auto* entry = contents->GetController().GetVisibleEntry()) out.entry = entry->GetUniqueID();
  const auto group = tab->GetGroup();
  const auto split = tab->GetSplit();
  if (group) out.more += "group " + group->ToString();
  if (split) out.more += " split " + split->ToString();
  if (IsKeptLoaded(contents)) out.more += " kept";
  out.more += UseOf(tab);
  out.going = GoesOnToAnotherPage(contents);
  return out;
}
MadeCopy CopyAsItIs(BrowserWindowInterface* browser, tabs::TabInterface* tab) {
  const HeldPage page = HeldPageOf(browser, tab);
  content::WebContents* contents = tab->GetContents();
  return {page.tab, PinAsKept(SpaceForTab(browser, tab), TabFolder(contents), page.saved, PinName(contents), PinEmoji(contents)), page.shown, page.state + (page.going ? " going" : "") + (IsKeptLoaded(tab->GetContents()) ? " kept" : "") + UseOf(tab)};
}
// The same of tabs of which some may be closed by now, and of every tab of a Profile that holds one of these pages.
std::vector<HeldPage> HeldPagesOf(const std::vector<base::WeakPtr<tabs::TabInterface>>& tabs) {
  std::vector<HeldPage> out;
  for (const auto& tab : tabs)
    if (tab && tab->GetBrowserWindowInterface()) out.push_back(HeldPageOf(tab->GetBrowserWindowInterface(), tab.get()));
  return out;
}
std::vector<HeldPage> HeldPagesAmong(const std::vector<base::WeakPtr<content::WebContents>>& pages) {
  std::vector<HeldPage> out;
  for (const auto& page : pages)
    if (auto* tab = page ? tabs::TabInterface::MaybeGetFromContents(page.get()) : nullptr; tab && tab->GetBrowserWindowInterface()) out.push_back(HeldPageOf(tab->GetBrowserWindowInterface(), tab));
  return out;
}
std::vector<HeldPage> HeldPagesIn(Profile* profile, const std::set<std::string>& identities) {
  std::vector<HeldPage> out;
  for (auto* browser : ProfileWindows(profile))
    for (auto* tab : *browser->GetTabStripModel())
      if (identities.contains(TabArchiveIdentity(tab->GetContents()))) out.push_back(HeldPageOf(browser, tab));
  return out;
}

// What a folder is, whole, but for how it is shown (open or shut) and, for one that is on its way out, its feed.
std::string FolderAsItIs(const base::Value& record, bool without_feed = false) {
  base::DictValue whole = record.GetDict().Clone();
  whole.Remove("collapsed");
  if (without_feed) {
    whole.Remove(kLiveFeedKey);
    whole.Remove(kLiveItemsKey);
  }
  return WholeRecord(whole);
}
// The same of a pin the Profile keeps, but for its title, which the page gives itself.
std::string KeptPinAsItIs(const base::Value& record) {
  base::DictValue whole = record.GetDict().Clone();
  whole.Remove("title");
  return WholeRecord(whole);
}
bool FolderIsEmpty(Profile* profile, const std::string& id) {
  const auto contents = CollectFolder(profile, id);
  return contents && contents->tabs.empty() && contents->pending_pins.empty() && CollectTablessPins(profile, "", contents->folders, {}).specs.empty();
}

// The place of every folder of a Profile among its pins: putting a row beside them changes some, and a move that is taken back gives those back.
std::map<std::string, OutlinePlacement> FolderPlaces(Profile* profile) {
  std::map<std::string, OutlinePlacement> out;
  const base::DictValue& stored = profile->GetPrefs()->GetDict(kSidebarFoldersPref);
  if (const base::ListValue* records = stored.FindList("folders"))
    for (const base::Value& record : *records)
      if (record.is_dict() && record.GetDict().FindString("id")) out.emplace(*record.GetDict().FindString("id"), ReadOutlinePlacement(record.GetDict()));
  return out;
}

// For the kill tests, in a throwaway browser: `--crescent-row-move-qa=<step>:<file>` stands still at that step with the file written, until the file is gone, the browser is killed or a minute is over; `time:<file>` goes
// on and adds a line for each step, with the time in microseconds; `slow:<milliseconds>` goes on for that long before the pages leave the old Profile, for the tests of what may happen meanwhile. The steps: "made" (the
// pages are in the other Profile's window, nothing is written), "counted" (its files have them), "closed" (the old Profile's preferences let go of them), "saved" (and its session) and "back" (a move was taken back, and
// that is written). A whole Space's move: "space-registry" (the other Profile's file has the Space), "space-made" (its pages are there), "space-written" (and its session), "space-closed" (the old Profile let go) and
// "space-saved" (and its file); `space-slow:<milliseconds>` waits between "space-made" and the writing, and `space-fail:1` takes that write for a failed one. More than one of these can be given, with commas between. Gives what stands after `what`.
std::string RowMoveQa(std::string_view what) {
#if !defined(OFFICIAL_BUILD)
  const auto* command_line = base::CommandLine::ForCurrentProcess();
  if (!command_line->HasSwitch("use-mock-keychain")) return std::string();
  for (const std::string& part : base::SplitString(command_line->GetSwitchValueASCII("crescent-row-move-qa"), ",", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY))
    if (part.starts_with(std::string(what) + ":")) return part.substr(what.size() + 1);
#endif
  return std::string();
}
void HoldRowMoveForQa(std::string_view step) {
  if (const std::string times = RowMoveQa("time"); !times.empty()) {
    if (FILE* out = fopen(times.c_str(), "a")) {
      fprintf(out, "%s %lld\n", std::string(step).c_str(), static_cast<long long>((base::TimeTicks::Now() - base::TimeTicks()).InMicroseconds()));
      fclose(out);
    }
  }
  const std::string file = RowMoveQa(step);
  if (file.empty()) return;
  if (FILE* out = fopen(file.c_str(), "w")) fclose(out);
  for (int i = 0; i < 1200; ++i) {
    base::PlatformThread::Sleep(base::Milliseconds(50));
    FILE* still = fopen(file.c_str(), "r");
    if (!still) return;
    fclose(still);
  }
}

// `pages:<file>`: what each tab of the old Profile shows, and where it is going, when the two sides are compared, when the pages close and when the person is told.
void NotePagesForQa(const RowMoveToProfile& move, const char* when) {
  const std::string file = RowMoveQa("pages");
  FILE* out = file.empty() ? nullptr : fopen(file.c_str(), "a");
  if (!out) return;
  for (const auto& tab : move.holders) {
    auto* contents = tab ? tab->GetContents() : nullptr;
    if (!contents) continue;
    auto* going_to = contents->GetController().GetPendingEntry();
    const std::string line = base::StrCat({when, " ", base::NumberToString((base::TimeTicks::Now() - base::TimeTicks()).InMicroseconds()), " tab ", base::NumberToString(tab->GetHandle().raw_value()), " shown ",
                                           contents->GetVisibleURL().spec(), " committed ", contents->GetLastCommittedURL().spec(), " pending ", going_to ? going_to->GetURL().spec() : "-", " going ",
                                           GoesOnToAnotherPage(contents) ? "1" : "0"});
    fprintf(out, "%s\n", line.c_str());
  }
  fclose(out);
}

constexpr int kMoveWrites = 3;  // a write that fails is made again this many times in all, a moment apart
constexpr base::TimeDelta kMoveWriteAgain = base::Milliseconds(500);
constexpr base::TimeDelta kMoveEndPatience = base::Seconds(15);  // what the end of a move waits for its writes, all in all

using MoveWrite = void (*)(std::shared_ptr<RowMoveToProfile>, int);
// The write of an end was tried: once more a moment later, or, after the last time, it is said as it is (the watchdog's own words).
void WriteAgain(std::shared_ptr<RowMoveToProfile> move, MoveWrite write, int tries) {
  if (move->ended) return;
  if (tries > 1) base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(write, move, tries - 1), kMoveWriteAgain);
  else move->watchdog.FireNow();
}

// ---- Nothing was moved ----

// (The edits made in one window of a Profile reach the others only when all are open: what would be copied may not be what the person sees.)
constexpr char16_t kStillOpening[] = u"One of the Profiles is still opening its windows, so nothing was moved. Try again in a moment.";

// Told to the person, and over. `stays`: a copy is still in the other Profile, or may be there after a restart: it is said, and it is theirs to close. Nothing in this browser takes it away later.
void EndTakeBack(std::shared_ptr<RowMoveToProfile> move, bool stays) {
  if (move->ended) return;
  NotePagesForQa(*move, "told");
  std::u16string note = move->why_not;
  if (stays) note += u" A copy may have stayed in " + ProfileShownName(move->target) + u".";
  NoteRowNotMoved(*move, note);
  move->Finish(false);
}
// The other Profile's files say that what was taken away is gone, and the folders beside it have their places again: its preferences, and then its session (a Today tab is only there).
void WriteTakeBack(std::shared_ptr<RowMoveToProfile> move, int tries) {
  Profile* target = LoadedProfile(move->target);
  if (move->ended || !target) {
    EndTakeBack(move, true);
    return;
  }
  FlushPinSync();
  CommitAndLook(target->GetPrefs(), PreferencesFile(move->target), {kKeptPinsPref, kSidebarFoldersPref},
                base::BindOnce(
                    [](std::set<std::string> pages, std::set<std::string> folders, std::map<std::string, OutlinePlacement> places, const base::DictValue& preferences) {
                      const auto kept = RecordsById(preferences.FindListByDottedPath(kKeptPinsPref));
                      const auto stored = FolderRecords(preferences.FindDictByDottedPath(kSidebarFoldersPref));
                      return std::ranges::none_of(pages, [&](const std::string& id) { return kept.contains(id); }) && std::ranges::none_of(folders, [&](const std::string& id) { return stored.contains(id); }) &&
                             std::ranges::all_of(places, [&](const auto& place) { const auto is = stored.find(place.first); return is == stored.end() || ReadOutlinePlacement(is->second.GetDict()) == place.second; });
                    },
                    move->taken_pages, move->taken_folders, move->places_back),
                base::BindOnce(
                    [](std::shared_ptr<RowMoveToProfile> move, int tries, std::optional<bool> held) {
                      Profile* target = LoadedProfile(move->target);
                      if (move->ended) return;
                      if (!held.value_or(false) || !target) {
                        WriteAgain(move, &WriteTakeBack, tries);
                        return;
                      }
                      FlushSession(target, base::BindOnce(
                                               [](std::shared_ptr<RowMoveToProfile> move, int tries, bool written) {
                                                 if (move->ended) return;
                                                 if (!written) {
                                                   WriteAgain(move, &WriteTakeBack, tries);
                                                   return;
                                                 }
                                                 HoldRowMoveForQa("back");
                                                 EndTakeBack(move, move->a_copy_stays);
                                               },
                                               move, tries));
                    },
                    move, tries),
                base::Seconds(5));
}
// Nothing was moved, and `why` is said. Of what was made in the other Profile only that goes again which is in its window and exactly as it was made: a page nobody has touched, a folder with nothing else in it. Anything
// else is somebody's by now and stays, as an ordinary page of that Profile; and so does everything when its window is gone. This Profile keeps all it had.
void TakeBackRowMove(std::shared_ptr<RowMoveToProfile> move, std::u16string why) {
  if (move->over) return;
  move->over = true;
  move->why_not = std::move(why);
  Profile* target = LoadedProfile(move->target);
  if (!target || !move->to) {
    EndTakeBack(move, true);
    return;
  }
  FlushPinSync();  // (an edit made a moment ago in a window that is closed since)
  std::set<std::string> pages;
  for (const SpaceTabSpec& spec : move->specs) pages.insert(spec.identity);
  // (While its windows are being opened the edits made in one are not in the others yet: nothing says what is untouched.)
  if (!ProfileIsRestoring(target)) move->taken_pages = UntouchedCopies(move->as_made, HeldPagesIn(target, pages));
  // (Nor one that asks before it closes: it would stay if the answer is Stay.)
  std::erase_if(move->taken_pages, [&](const std::string& page) {
    return std::ranges::any_of(PinCopies(target, {page}), [](const auto& copy) { return copy && PageMayAskBeforeLeaving(copy.get()); }) ||
           std::ranges::any_of(TodayCopies(target, {page}), [](const auto& copy) { return copy && PageMayAskBeforeLeaving(copy.get()); });
  });
  move->a_copy_stays = move->taken_pages != pages;
  std::vector<base::WeakPtr<content::WebContents>> copies = PinCopies(target, move->taken_pages);
  for (auto& today : TodayCopies(target, move->taken_pages)) copies.push_back(std::move(today));
  CloseTabs(copies, removals::Why::kMoveTakenBack);  // (no marker: they have identities of their own, and nobody was told of them: sync is held while a move is made)
  for (const std::string& identity : move->taken_pages) {
    ForgetRetainedPin(target, identity, removals::Why::kMoveTakenBack);
    ForgetQueuedPinReports(target, identity);  // (a report queued just before would make the pin the Profile's again)
  }
  auto* prefs = target->GetPrefs();
  for (auto made = move->folders_as_made.rbegin(); made != move->folders_as_made.rend(); ++made) {  // (the innermost first)
    auto folders = prefs->GetDict(kSidebarFoldersPref).Clone();
    const auto records = FolderRecords(&folders);
    const auto is = records.find(made->first);
    const auto removed = is != records.end() && FolderAsItIs(is->second) == made->second && FolderIsEmpty(target, made->first) ? DeleteSidebarFolder(folders, prefs->GetDict(kWorkspaceRegistryPref), made->first) : std::nullopt;
    if (!removed || removed->size() != 1) {
      move->a_copy_stays = true;
      continue;
    }
    SetSidebarFolders(prefs, std::move(folders), removals::Why::kMoveTakenBack);
    move->taken_folders.insert(made->first);
  }
  // The folders that were given another place beside the row get theirs back, but for one that the person has moved since.
  auto folders = prefs->GetDict(kSidebarFoldersPref).Clone();
  if (base::ListValue* records = folders.FindList("folders")) {
    for (base::Value& record : *records) {
      const std::string& id = *record.GetDict().FindString("id");
      const auto was = move->places_before.find(id), given = move->places_given.find(id);
      if (was == move->places_before.end() || given == move->places_given.end() || was->second == given->second || !(ReadOutlinePlacement(record.GetDict()) == given->second)) continue;
      WriteOutlinePlacement(record.GetDict(), was->second);
      move->places_back.emplace(id, was->second);
    }
  }
  if (!move->places_back.empty()) prefs->SetDict(kSidebarFoldersPref, std::move(folders));
  RefreshAll();
  move->watchdog.Start(FROM_HERE, kMoveEndPatience, base::BindOnce(&EndTakeBack, move, true));
  WriteTakeBack(move, kMoveWrites);
}

// ---- The old Profile lets go ----

void EndRowMove(std::shared_ptr<RowMoveToProfile> move, bool written) {
  if (move->ended) return;
  if (!written) {
    LOG(WARNING) << "a row move: the old Profile was not saved in time";
    NoteOldProfileNotSaved(*move);
  }
  move->Finish(true);
}
// Whether the old Profile's file says it all: the pages are off its lists (the pins it keeps, the import's pages that waited to be made), and each has its marker, which says where it went.
struct GoneFromFile {
  std::set<std::string> pages, imported, folders;     // what must not be there
  std::map<std::string, std::string> marked;          // the things that have a marker, and the ids they have now ("" for one that is no pin or folder any more)
  bool Holds(const base::DictValue& preferences) const {
    const auto kept = RecordsById(preferences.FindListByDottedPath(kKeptPinsPref));
    const auto stored = FolderRecords(preferences.FindDictByDottedPath(kSidebarFoldersPref));
    if (std::ranges::any_of(pages, [&](const std::string& id) { return kept.contains(id); }) || std::ranges::any_of(folders, [&](const std::string& id) { return stored.contains(id); })) return false;
    if (const base::DictValue* library = preferences.FindDictByDottedPath(kImportedLibraryPref); library && !imported.empty())
      for (const ImportedPin& pin : PendingImportedPins(*library, {}, {}))
        if (imported.contains(pin.id)) return false;
    std::map<std::string, std::string> markers;
    if (const base::ListValue* list = preferences.FindListByDottedPath(kRemovalMarkersPref))
      for (const base::Value& marker : *list)
        if (marker.is_dict() && marker.GetDict().FindString("thing")) markers[*marker.GetDict().FindString("thing")] = marker.GetDict().FindString("to") ? *marker.GetDict().FindString("to") : std::string();
    return std::ranges::all_of(marked, [&](const auto& thing) { const auto is = markers.find(thing.first); return is != markers.end() && is->second == thing.second; });
  }
};
// The last step: the pages are gone from the old Profile's file and its session. A folder that was moved goes now, if it is as it was when they left and nothing has been put in it. (Before the session has let its pages go,
// a kill would bring them back with no folder to be in.)
void LetGoOfFolder(std::shared_ptr<RowMoveToProfile> move, int tries) {
  Profile* source = LoadedProfile(move->source);
  if (move->ended || !source) {
    EndRowMove(move, false);
    return;
  }
  auto* prefs = source->GetPrefs();
  auto folders = prefs->GetDict(kSidebarFoldersPref).Clone();
  const auto records = FolderRecords(&folders);
  if (records.contains(move->folder)) {
    const auto contents = CollectFolder(source, move->folder);
    const bool as_it_was = contents && contents->folders == move->source_folders_gone && FolderIsEmpty(source, move->folder) &&
                           std::ranges::all_of(move->folders_left, [&](const auto& folder) { const auto is = records.find(folder.first); return is != records.end() && FolderAsItIs(is->second) == folder.second; });
    if (!as_it_was || !DeleteSidebarFolder(folders, prefs->GetDict(kWorkspaceRegistryPref), move->folder)) {
      EndRowMove(move, true);  // (somebody has renamed it, or one in it, or put something in it: it is theirs, and stays)
      return;
    }
    SetSidebarFolders(prefs, std::move(folders), removals::Why::kPersonDeleted);
    RefreshAll();
  }
  GoneFromFile gone;
  gone.folders = move->source_folders_gone;
  if (MarkersAreWanted())
    for (const std::string& id : move->source_folders_gone) gone.marked[id] = move->now_called.at(id);
  CommitAndLook(prefs, PreferencesFile(move->source), {kSidebarFoldersPref, kRemovalMarkersPref}, base::BindOnce([](GoneFromFile gone, const base::DictValue& preferences) { return gone.Holds(preferences); }, std::move(gone)),
                base::BindOnce([](std::shared_ptr<RowMoveToProfile> move, int tries, std::optional<bool> held) { held.value_or(false) ? EndRowMove(move, true) : WriteAgain(move, &LetGoOfFolder, tries); }, move, tries), base::Seconds(5));
}
// The pages have left the old Profile's windows and lists: both files are written and looked at, the preferences and then the session. One that fails is made again, a few times.
void WriteOldProfile(std::shared_ptr<RowMoveToProfile> move, int tries) {
  Profile* source = LoadedProfile(move->source);
  if (move->ended || !source) {
    EndRowMove(move, false);
    return;
  }
  FlushPinSync();
  GoneFromFile gone;
  gone.pages = move->identities;
  gone.pages.insert(move->old_identities.begin(), move->old_identities.end());
  gone.imported = move->forgotten;
  if (MarkersAreWanted())
    for (const std::string& id : move->old_pins) gone.marked[id] = move->now_called.contains(id) ? move->now_called.at(id) : std::string();
  CommitAndLook(source->GetPrefs(), PreferencesFile(move->source), {kKeptPinsPref, kSidebarFoldersPref, kImportedLibraryPref, kRemovalMarkersPref},
                base::BindOnce([](GoneFromFile gone, const base::DictValue& preferences) { return gone.Holds(preferences); }, std::move(gone)),
                base::BindOnce(
                    [](std::shared_ptr<RowMoveToProfile> move, int tries, std::optional<bool> held) {
                      Profile* source = LoadedProfile(move->source);
                      if (move->ended) return;
                      if (!held.value_or(false) || !source) {
                        WriteAgain(move, &WriteOldProfile, tries);
                        return;
                      }
                      HoldRowMoveForQa("closed");
                      FlushSession(source, base::BindOnce(
                                               [](std::shared_ptr<RowMoveToProfile> move, int tries, bool written) {
                                                 if (move->ended) return;
                                                 if (!written) {
                                                   WriteAgain(move, &WriteOldProfile, tries);
                                                   return;
                                                 }
                                                 HoldRowMoveForQa("saved");
                                                 if (move->is_folder) LetGoOfFolder(move, kMoveWrites);
                                                 else EndRowMove(move, true);
                                               },
                                               move, tries));
                    },
                    move, tries),
                base::Seconds(5));
}

// The place of the row among the other Profile's: the pin beside its new neighbours, the tab among its Today's, or the folder in its list.
void PlaceRowCopies(RowMoveToProfile* move, const std::string& new_root) {
  BrowserWindowInterface* to = move->to.get();
  if (!move->is_folder && move->placed) {
    // One after another: each before the same neighbour, or after the one before it.
    base::WeakPtr<tabs::TabInterface> after = move->today_after;
    std::vector<tabs::TabInterface*> favorites;
    for (const size_t i : PlacementOrder(move->specs.size(), move->first && !move->to_today && !move->to_favorites)) {
      tabs::TabInterface* made = nullptr;
      for (auto* page : *to->GetTabStripModel())
        if (page->IsPinned() != move->to_today && TabArchiveIdentity(page->GetContents()) == move->specs[i].identity) made = page;
      if (!made) continue;
      if (move->to_favorites) {
        favorites.push_back(made);
      } else if (move->to_today) {
        PlaceTodayTab(to, made, move->today_before.get(), after.get());
        after = made->GetWeakPtr();
      } else {
        PlaceSpaceRow(to, move->to_space, made, std::string(), move->list, move->list, move->before, move->first);
      }
    }
    if (!favorites.empty()) PlaceFavorites(to, favorites, move->slot);
  } else if (move->is_folder) {
    PlaceSpaceRow(to, move->to_space, nullptr, new_root, move->list, move->list, move->before, move->first);
  }  // (the tabs of a Move To arrive in their order at the end of their list)
}

// The icon of a page that is not loaded is in its Profile's own store. The other Profile is given it with the page, and has it until a visit there finds the page's own.
void ShowIconBrought(base::WeakPtr<Profile> target, const GURL& page, bool) {
  if (!target) return;
  for (auto* browser : ProfileWindows(target.get()))
    for (auto* tab : *browser->GetTabStripModel())
      if (tab->GetContents()->GetVisibleURL() == page) ShowSavedLook(tab->GetContents());
}
void BringIcon(base::WeakPtr<Profile> target, const GURL& page, const favicon_base::FaviconImageResult& icon) {
  auto* store = target ? FaviconServiceFactory::GetForProfile(target.get(), ServiceAccessType::EXPLICIT_ACCESS) : nullptr;
  if (!store || icon.image.IsEmpty()) return;
  // (nothing is written where the address has an icon already)
  store->SetOnDemandFavicons(page, icon.icon_url, favicon_base::IconType::kFavicon, icon.image, base::BindOnce(&ShowIconBrought, target, page));
}
void BringIcons(Profile* source, Profile* target, const std::vector<SpaceTabSpec>& specs) {
  static base::NoDestructor<base::CancelableTaskTracker> lookups;
  auto* store = FaviconServiceFactory::GetForProfile(source, ServiceAccessType::EXPLICIT_ACCESS);
  if (!store) return;
  for (const SpaceTabSpec& spec : specs)
    if (const GURL page(spec.url); page.SchemeIsHTTPOrHTTPS()) store->GetFaviconImageForPageURL(page, base::BindOnce(&BringIcon, target->GetWeakPtr(), page), lookups.get());
}

// The other Profile's files hold the pages, in their place: the move counts. Everything is looked at once more, and then the row leaves this Profile.
void LetGoOfRow(std::shared_ptr<RowMoveToProfile> move) {
  if (move->over) return;
  // (`slow:<milliseconds>`: the browser goes on for that long before the pages leave)
  int slow = 0;
  if (!move->slowed && base::StringToInt(RowMoveQa("slow"), &slow)) {
    move->slowed = true;
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&LetGoOfRow, move), base::Milliseconds(slow));
    return;
  }
  FlushPinSync();  // (an edit made a moment ago in another window, which may be closed since: this window's copy has it from here on)
  Profile* source = LoadedProfile(move->source);
  Profile* target = LoadedProfile(move->target);
  BrowserWindowInterface* to = move->to.get();
  NotePagesForQa(*move, "compared");
  const auto stop = [&](const std::u16string& note) { TakeBackRowMove(move, note); };
  if (!source || !target || !to) {
    stop(u"A window or Profile went away while the pages were being made, so nothing was moved.");
    return;
  }
  if (IsProfileBeingDeleted(target->GetPath()) || !CanEditSpaces(source) || !CanEditSpaces(target)) {
    stop(u"The other Profile can no longer take it, so nothing was moved.");
    return;
  }
  if (ProfileIsRestoring(source) || ProfileIsRestoring(target)) {
    stop(kStillOpening);
    return;
  }
  // (Its id was there when the move began. Without it a marker could not say where a page went, and its deletion would not wait for the copy.)
  const std::string target_id = phone_sync::ProfileSyncIdOf(target->GetPrefs());
  if (MarkersAreWanted() && target_id.empty()) {
    stop(u"The other Profile is still being set up, so nothing was moved. Try again in a moment.");
    return;
  }
  {
    // What was made there is there as it was made, all of it, and nobody has used it.
    std::set<std::string> pages;
    for (const SpaceTabSpec& spec : move->specs) pages.insert(spec.identity);
    const auto folders = FolderRecords(&target->GetPrefs()->GetDict(kSidebarFoldersPref));
    if (UntouchedCopies(move->as_made, HeldPagesIn(target, pages)) != pages ||
        !std::ranges::all_of(move->folders_as_made, [&](const auto& made) { const auto is = folders.find(made.first); return is != folders.end() && FolderAsItIs(is->second) == made.second; })) {
      stop(u"What was made in the other Profile was changed while it was moved, so nothing was moved.");
      return;
    }
  }
  {
    // What leaves is what was copied: the row is collected again here, in the very task that closes it, and compared (a page navigated, renamed, pinned or unpinned, moved, put to sleep,
    // closed or added meanwhile, a window opened meanwhile, a folder changed). The fresh list is what closes, and a page that would ask before closing now stops the move too.
    const RowNow now = ReadRowNow(source, move->from.get(), move->is_folder, move->folder, move->tabs);
    // And each tab as a person sees it: the page it shows (only the pin's own address was copied, and what somebody went on to would close with it) and its place.
    std::vector<HeldPage> then;
    for (size_t i = 0; i < move->holders.size(); ++i)
      if (move->holders[i]) then.push_back(move->held[i]);
    const bool as_they_were = HoldersAsTheyWere(then, HeldPagesOf(now.held));
    if (!now.ok || !as_they_were || RowChangedSinceCopy(move->copied, now.content)) {
      stop(u"What was being moved changed while it was moved, so nothing was moved.");
      return;
    }
    for (const auto& weak : now.closing)
      if (weak && PageMayAskBeforeLeaving(weak.get())) {
        stop(u"A page asks before it closes. Close it or answer it first, then move it.");
        return;
      }
    move->closing = now.closing;
    move->identities = now.identities;
  }
  // A window that has one of the pins in front shows another tab of its Space (or a new one when they were its only tabs) before they go.
  for (auto* browser : ProfileWindows(source)) {
    std::vector<tabs::TabInterface*> leaving;
    for (const auto& weak : move->closing) {
      auto* page = weak ? tabs::TabInterface::MaybeGetFromContents(weak.get()) : nullptr;
      if (page && page->GetBrowserWindowInterface() == browser) leaving.push_back(page);
    }
    if (!leaving.empty()) KeepSpaceTabInFront(browser, leaving, /*also_in_space=*/true);
  }
  // Only now does it leave here, and without a record in the Archive: it did not close, it moved.
  // (Made again in the other Profile under that Profile's own Hub ids: the old ones are deleted, and each gets a marker, which names the new one.)
  move->over = true;
  move->moved = true;
  if (!move->to_today) {  // (a Today tab is told as this computer's open tab, or not at all: the pin it was is deleted, and waits for nothing)
    for (size_t i = 0; i < move->specs.size(); ++i) move->now_called.emplace(move->old_identities[i], move->specs[i].identity);
  }
  move->moved_away = std::make_unique<ScopedMovedAway>(source->GetPrefs(), move->now_called, target_id);
  NotePagesForQa(*move, "closed");
  BringIcons(source, target, move->specs);
  CloseTabs(move->closing, removals::Why::kPersonDeleted);
  auto* source_prefs = source->GetPrefs();
  if (move->is_folder) {
    // (The folder itself goes last: LetGoOfFolder. A live one follows its feed no more from now on: an answer that comes in between would fill it again.)
    auto folders = source_prefs->GetDict(kSidebarFoldersPref).Clone();
    bool live = false;
    for (base::Value& record : *folders.FindList("folders")) {
      const std::string& id = *record.GetDict().FindString("id");
      if (!move->source_folders_gone.contains(id)) continue;
      live = record.GetDict().Remove(kLiveFeedKey) || live;
      record.GetDict().Remove(kLiveItemsKey);
      move->folders_left.emplace(id, FolderAsItIs(record));
    }
    if (live) source_prefs->SetDict(kSidebarFoldersPref, std::move(folders));
    ForgetRetainedPins(source, "", move->source_folders_gone, removals::Why::kPersonDeleted);
    if (!move->forgotten.empty()) {
      auto library = source_prefs->GetDict(kImportedLibraryPref).Clone();
      if (TombstoneImportedNodes(library, move->forgotten)) SetImportedLibrary(source_prefs, std::move(library), removals::Why::kPersonDeleted);
    }
  } else if (!move->from_today) {
    ForgetRetainedPin(source, move->old_identities.front(), removals::Why::kPersonDeleted);
  }
  for (const std::string& identity : move->other_pins) ForgetRetainedPin(source, identity, removals::Why::kPersonDeleted);
  // A pin edit queued just before (a reminder woken, a rename) would be reported about 150 ms later from the facts it was queued with and make the pin the old Profile's again.
  for (const std::string& identity : move->identities) ForgetQueuedPinReports(source, identity);
  move->watchdog.Start(FROM_HERE, kMoveEndPatience, base::BindOnce(&EndRowMove, move, false));
  WriteOldProfile(move, kMoveWrites);
  RefreshAll();
}

}  // namespace

constexpr char16_t kAnswerRestoreFirst[] = u"One of the Profiles asks “Restore pages?”. Answer that first, then move it.";
constexpr char16_t kSpaceIsBusy[] = u"One of these Spaces is already part of a move. Try again when it has finished.";
constexpr size_t kLongestAddress = 60 * 1024;
// The deletion markers that the moves under way will still write, by the Profile they leave.
static std::map<base::FilePath, size_t>& MarkersToCome() {
  static base::NoDestructor<std::map<base::FilePath, size_t>> things;
  return *things;
}

// The Favorites of a window's Profile, in the grid's order.
static std::vector<std::string> FavoriteIds(BrowserWindowInterface* window) {
  std::vector<std::string> out;
  for (tabs::TabInterface* tab : *window->GetTabStripModel()) {
    if (!tab->IsPinned()) break;
    if (IsFavorite(tab->GetContents())) out.push_back(TabArchiveIdentity(tab->GetContents()));
  }
  return out;
}

// The one move behind MoveRowToOtherProfile (a row of the Spaces page: one tab or one folder) and MoveTabsToOtherProfile (the tabs of Move To, one move for all of them).
static std::u16string StartRowMove(BrowserWindowInterface* from, bool is_folder, const std::string& folder, const std::vector<base::WeakPtr<tabs::TabInterface>>& tabs,
                                   BrowserWindowInterface* to, const std::string& to_space, const std::string& list, const std::string& before, bool first,
                                   base::WeakPtr<BrowserWindowInterface> notes, TodayPlace into_today, bool move_to, int64_t snooze_until_ms, base::OnceCallback<void(bool, std::vector<std::string>)> done,
                                   std::optional<std::vector<HeldPage>> agreed = std::nullopt) {
  if (!from || !to || from->GetProfile() == to->GetProfile()) return u"There is no window of that Profile to move it with.";
  if (is_folder && into_today.today) return u"A folder can't go to Today.";
  if (is_folder && into_today.favorites) return u"Folders can't be Favorites.";
  Profile* source = from->GetProfile();
  Profile* target = to->GetProfile();
  if (!CanEditSpaces(source) || !CanEditSpaces(target) || !CanUseSpaces(to)) return u"The Spaces of one of the Profiles can't be changed right now.";
  // As a Space's move: not into a Profile that is being deleted, nor one waiting for "Restore pages?" after a crash (its session would not save the pages).
  if (IsProfileBeingDeleted(target->GetPath())) return u"That Profile is being deleted, so nothing was moved.";
  if (RefuseMoveForCrashAnswer(WaitsForCrashAnswer(target), HasNormalWindow(target))) return kAnswerRestoreFirst;
  // Nor from one: what leaves it would be there again after a restart.
  if (RefuseMoveForCrashAnswer(WaitsForCrashAnswer(source), HasNormalWindow(source))) return kAnswerRestoreFirst;
  // (Every Profile gets its id in the first moments after it is made or loaded. Its pages are named to other computers by it.)
  if (MarkersAreWanted() && phone_sync::ProfileSyncIdOf(target->GetPrefs()).empty()) return u"That Profile is still being set up. Try again in a moment.";
  if (ProfileIsRestoring(source) || ProfileIsRestoring(target)) return kStillOpening;
  FlushPinSync();  // (an edit made a moment ago in another window: what is copied has it)
  auto* source_prefs = source->GetPrefs();
  auto* target_prefs = target->GetPrefs();
  const base::DictValue target_registry = target_prefs->GetDict(kWorkspaceRegistryPref).Clone();
  const base::DictValue target_folders = target_prefs->GetDict(kSidebarFoldersPref).Clone();
  const base::DictValue source_folders = source_prefs->GetDict(kSidebarFoldersPref).Clone();
  if (!HasRealSpaceID(target_registry, to_space)) return u"That Space is not there any more.";
  if (!list.empty() && !IsFolderInSpace(target_folders, target_registry, list, to_space)) return u"That folder is not there any more.";
  if (ImportedPinsBeingMade(source) || ImportedPinsBeingMade(target)) return u"An import is still running. Nothing was changed; try again when it has finished.";
  std::set<std::string> from_spaces;  // (the tabs of a Move To are of one window, and may be in more than one of its Spaces)
  if (is_folder) {
    const base::DictValue* record = FindSidebarFolder(source_folders, folder);
    if (!record) return u"That folder is not there any more.";
    from_spaces.insert(*record->FindString("space_id"));
  } else {
    if (tabs.empty()) return u"That tab is not there any more.";
    for (const auto& weak : tabs) {
      tabs::TabInterface* page = weak.get();
      if (!page || page->GetBrowserWindowInterface() != from || from->GetTabStripModel()->GetIndexOfTab(page) == TabStripModel::kNoTab) return u"That tab is not there any more.";
      if (page->IsSplit()) return u"A page in a split view can't be moved to another Profile.";
      if (move_to && IsFavorite(page->GetContents())) return u"A Favorite can't be moved to another Profile.";
      // (a pin, or a Today tab: the page is made again in the other Profile, as a pin or in its Today)
      if (!page->IsPinned() && page->GetGroup()) return u"A tab in a tab group can't be moved here yet.";
      from_spaces.insert(SpaceForTab(from, page));
    }
  }
  // A Space that is being moved to another Profile is in two registries for a moment: nothing is added to or taken from it meanwhile (a Space is moved once at a time).
  std::vector<std::tuple<base::FilePath, std::string, std::string>> held_spaces;
  for (const std::string& from_space : from_spaces) held_spaces.emplace_back(source->GetPath(), from_space, MoveKey(source->GetPath(), from_space));
  held_spaces.emplace_back(target->GetPath(), to_space, MoveKey(target->GetPath(), to_space));
  for (const auto& [profile, space, key] : held_spaces)
    if (MovesInProgress().Contains(key) || SpaceMovesNow(SpaceRowProfileName(profile), space)) return kSpaceIsBusy;
  // A saved page (snapshot) is a file in its Profile's own folder, which the viewer reads from the Profile it is open in: it cannot go to another Profile (as the Space move says).
  size_t snapshots = is_folder ? SnapshotsInRow(source, true, folder, nullptr) : 0;
  if (!is_folder)
    for (const auto& weak : tabs) snapshots += SnapshotsInRow(source, false, folder, weak.get());
  if (snapshots) return SpacesCannotMoveNote(snapshots, 0, /*deleting_a_profile=*/false);
  auto move = std::make_shared<RowMoveToProfile>();
  for (Profile* profile : {source, target}) {
    move->keep_alive.push_back(ScopedProfileKeepAlive::TryAcquire(profile, ProfileKeepAliveOrigin::kProfileCreationFlow));
    if (!move->keep_alive.back()) return u"One of the Profiles is being closed or deleted, so nothing was moved.";
  }
  std::vector<SpaceTabSpec>& specs = move->specs;
  std::vector<base::WeakPtr<content::WebContents>>& closing = move->closing;
  std::set<std::string> carried;                // the identities of the pins that are made
  std::optional<FolderSubtreeCopy> copy;
  if (!is_folder) {
    std::set<std::string> pins_here;  // the identities of the tabs that were pins
    for (const auto& weak : tabs) {
      tabs::TabInterface* page = weak.get();
      const bool was_today = !page->IsPinned();
      auto spec = was_today ? CarriedToday(page) : CarriedPin(page);
      if (!spec) return u"That page can't move to another Profile.";
      // Two selected tabs of one page record (a duplicate that kept its identity) would be one page in the other Profile and both would close here: refused before anything is made.
      if (!carried.insert(spec->identity).second) return u"Two of the tabs are the same page, so nothing was moved. Move them one at a time.";
      spec->pinned = !into_today.today;
      if (into_today.favorites) {
        spec->favorite = true;
        spec->folder.clear();
      } else if (into_today.today) {
        // In Today it is a tab: no folder (what a pin keeps when it is unpinned in its own Profile: its name and emoji stay with the page, SetPinned).
        spec->folder.clear();
        spec->added_ms = 0;
      } else {
        spec->folder = list;
        spec->added_ms = list.empty() ? 0 : NowMs();
        // Move To: asleep when asked (a reminder), else as it was. A row of the Spaces page carries no reminder (a sleeping pin is woken there first).
        if (move_to) spec->snooze_until_ms = snooze_until_ms ? snooze_until_ms : SnoozeUntil(page->GetContents());
      }
      if (specs.empty()) move->from_today = was_today;
      else if (!was_today) move->other_pins.push_back(spec->identity);
      if (!was_today) {
        pins_here.insert(spec->identity);
        move->old_pins.insert(spec->identity);
      }
      specs.push_back(std::move(*spec));
      // A Today tab is open only in its window.
      if (was_today) closing.push_back(page->GetContents()->GetWeakPtr());
    }
    // A pin is open in every window of its Profile.
    if (!pins_here.empty())
      for (auto& open_copy : PinCopies(source, pins_here)) closing.push_back(std::move(open_copy));
  } else {
    if (!FolderSubtreeFitsUnder(source_folders, folder, list, target_folders)) return u"Folders can't nest that deep";
    auto contents = CollectFolder(source, folder);
    if (!contents) return u"That folder can't be moved.";
    copy = CopyFolderSubtree(source_folders, folder, to_space, list, NewFolderId);
    if (!copy) return u"Its folders could not be moved, so nothing was changed.";
    move->source_folders_gone = contents->folders;
    // The open pins, once each (every window of the Profile holds a copy), in the strip's order.
    for (const auto& weak : contents->tabs) {
      auto* page = weak ? tabs::TabInterface::MaybeGetFromContents(weak.get()) : nullptr;
      if (!page) continue;
      if (page->IsSplit()) return u"A folder with a split view can't move to another Profile yet.";
      closing.push_back(weak);
      const std::string identity = TabArchiveIdentity(weak.get());
      if (!carried.insert(identity).second) continue;
      auto spec = CarriedPin(page);
      if (!spec) return u"One of its pages can't move to another Profile.";
      spec->folder = copy->renamed.at(TabFolder(weak.get()));
      spec->added_ms = PinAddedMs(weak.get());
      spec->snooze_until_ms = SnoozeUntil(weak.get());
      specs.push_back(std::move(*spec));
    }
    // Pins no window holds (the Profile keeps them for a closed window), and imported pins not made yet: carried as they are.
    const TablessPins retained = CollectTablessPins(source, "", contents->folders, {});
    if (!retained.splits.empty() || !PendingAsPins(source, contents->pending_pins).splits.empty()) return u"A folder with a split view can't move to another Profile yet.";
    for (SpaceTabSpec spec : retained.specs) {
      if (!IsSavablePinURL(GURL(spec.url))) return u"One of its pages can't move to another Profile.";
      spec.folder = copy->renamed.at(spec.folder);
      specs.push_back(std::move(spec));
    }
    for (const ImportedPin& pin : contents->pending_pins) {
      move->forgotten.insert(pin.id);
      if (contents->blank.contains(pin.id)) continue;  // a blank page: nothing to keep
      if (!IsSavablePinURL(GURL(pin.url))) return u"One of its pages can't move to another Profile.";
      specs.push_back({pin.id, pin.url, pin.title, copy->renamed.at(pin.folder_id), base::UTF8ToUTF16(pin.custom_name), base::UTF8ToUTF16(pin.emoji), true});
    }
  }
  // Each thing that leaves needs a deletion marker of its own, and the Profile's list of those has an end, where the oldest go: part of a larger move would come back from the other computers.
  const size_t things = specs.size() + move->source_folders_gone.size();
  if (MarkersAreWanted() && things + MarkersToCome()[source->GetPath()] + ReadRemovalMarkers(source_prefs).size() > kMaxMarkers)
    return u"That is too much to move to another Profile at once. Move it in smaller parts.";
  // A page that asks "Leave site?" when it closes could be answered Stay, and the pin would then be in both Profiles: such a move is refused up front (nothing is closed that could say no).
  for (const auto& weak : closing)
    if (weak && PageMayAskBeforeLeaving(weak.get())) return u"A page asks before it closes. Close it or answer it first, then move it.";
  // What it is on its way to is not what would be copied.
  for (const auto& weak : closing)
    if (weak && GoesOnToAnotherPage(weak.get())) return u"A page is still on its way to another one. Try again in a moment.";
  // The session of a Profile keeps no address of 63 KB or more (base_session_service_commands.cc): it writes an empty one, and says nothing.
  if (std::ranges::any_of(specs, [](const SpaceTabSpec& spec) { return spec.url.size() > kLongestAddress; })) return u"The address of a page is too long to move it to another Profile.";
  // What is copied, as the old Profile holds it now: looked at again before anything leaves (LetGoOfRow).
  const RowNow now = ReadRowNow(source, from, is_folder, folder, tabs);
  if (!now.ok) return u"That can't be moved right now.";
  if (now.differ) return u"This pin is not the same in all windows yet. Try again in a moment.";
  move->copied = now.content;
  move->holders = now.held;
  move->held = HeldPagesOf(now.held);
  // What somebody typed does not go with a page, which is opened anew there: asked once for the whole move, before anything is made. Not refused: a page counts as typed into until it is loaded again.
  if (agreed) {
    if (into_today.favorites) into_today.slot = static_cast<int>(SlotOfGap(FavoriteIds(to), into_today.gap_after, into_today.gap_before));
    if (!HoldersAsTheyWere(*agreed, move->held)) return u"What was to be moved changed meanwhile, so nothing was moved.";
  } else {
    std::map<std::string, std::u16string> typed;  // the pages, by identity (a pin may be open in more than one window), and their names
    for (const auto& tab : now.held) {
      if (!tab || !MayHaveTypedText(tab.get())) continue;
      const std::u16string name = PinName(tab->GetContents());
      typed.emplace(TabArchiveIdentity(tab->GetContents()), name.empty() ? tab->GetContents()->GetTitle() : name);
    }
    if (!typed.empty()) {
      // (Favorites may come and go while the question is open: the slot is found again by its neighbours.)
      if (const auto there = FavoriteIds(to); into_today.favorites) {
        const size_t slot = static_cast<size_t>(std::clamp<int>(into_today.slot, 0, static_cast<int>(there.size())));
        into_today.gap_after = slot > 0 ? there[slot - 1] : std::string();
        into_today.gap_before = slot < there.size() ? there[slot] : std::string();
      }
      const std::u16string what = is_folder ? base::UTF8ToUTF16(*FindSidebarFolder(source_folders, folder)->FindString("name")) : tabs.size() == 1 ? typed.begin()->second : std::u16string();
      const TypedTextQuestion question = AskAboutTypedText(what, tabs.size(), specs.size(), typed.size(), ProfileShownName(target->GetPath()));
      const base::WeakPtr<BrowserWindowInterface> over = notes && notes->GetWindow() ? notes : from->GetWeakPtr();
      auto go_on = base::BindOnce(
          [](base::WeakPtr<BrowserWindowInterface> from, bool is_folder, std::string folder, std::vector<base::WeakPtr<tabs::TabInterface>> tabs, base::WeakPtr<BrowserWindowInterface> to, std::string to_space,
             std::string list, std::string before, bool first, base::WeakPtr<BrowserWindowInterface> notes, TodayPlace into_today, bool move_to, int64_t snooze_until_ms,
             base::OnceCallback<void(bool, std::vector<std::string>)> done, std::vector<HeldPage> agreed, base::WeakPtr<BrowserWindowInterface> over) {
            const std::u16string refused = StartRowMove(from.get(), is_folder, folder, tabs, to.get(), to_space, list, before, first, notes, into_today, move_to, snooze_until_ms, std::move(done), std::move(agreed));
            if (!refused.empty() && over && over->GetWindow()) ShowProfileNote(over->GetWindow()->GetNativeWindow(), u"Nothing was moved", refused);
          },
          from->GetWeakPtr(), is_folder, folder, tabs, to->GetWeakPtr(), to_space, list, before, first, notes, into_today, move_to, snooze_until_ms, std::move(done), move->held, over);
      constrained_window::ShowBrowserModal(ui::DialogModel::Builder()
                                               .SetTitle(question.title)
                                               .AddParagraph(ui::DialogModelLabel(question.text))
                                               .AddOkButton(std::move(go_on), ui::DialogModel::Button::Params().SetLabel(u"Move"))
                                               .AddCancelButton(base::DoNothing(), ui::DialogModel::Button::Params().SetLabel(u"Cancel"))
                                               .OverrideDefaultButton(ui::mojom::DialogButton::kCancel)
                                               .Build(),
                                           over->GetWindow()->GetNativeWindow());
      return std::u16string();  // (nothing is refused: the move begins when the person says so)
    }
  }
  // Every page made in the other Profile has an identity of its own: the same one would be the same node for the other computers (the page moved back there by another computer, or taken back, would delete the one
  // that moved here). The old identity stays in `old_identities` for what happens here (the comparison, the closing, the kept records).
  std::map<std::string, std::string> renamed;
  for (SpaceTabSpec& spec : specs) {
    if (is_folder) move->old_pins.insert(spec.identity);
    move->old_identities.push_back(spec.identity);
    spec.identity = base::Uuid::GenerateRandomV4().AsLowercaseString();
    renamed.emplace(move->old_identities.back(), spec.identity);
  }
  // The copied folders name some of them: the pin a folder stands before, and the pages a live folder has made.
  if (copy)
    for (base::Value& record : copy->records) RenamePinsInFolderRecord(record.GetDict(), renamed);
  // Held to the end: neither Space is moved meanwhile, and phone sync takes no snapshot while the pages are in both Profiles.
  for (const auto& [profile, space, key] : held_spaces) {
    if (!MovesInProgress().Begin(key)) return kSpaceIsBusy;
    move->keys.push_back(key);
  }
  if (auto* sync = phone_sync::PhoneSync::Get()) move->hold = sync->BeginSpaceMove();
  MarkersToCome()[source->GetPath()] += things;
  move->markers_to_come.ReplaceClosure(base::BindOnce([](base::FilePath source, size_t things) { MarkersToCome()[source] -= things; }, source->GetPath(), things));
  move->from = from->GetWeakPtr();
  move->to = to->GetWeakPtr();
  move->notes = std::move(notes);
  move->source = source->GetPath();
  move->target = target->GetPath();
  move->is_folder = is_folder;
  move->to_today = into_today.today;
  move->to_favorites = into_today.favorites;
  move->slot = into_today.slot;
  move->placed = !move_to;
  move->today_before = into_today.before;
  move->today_after = into_today.after;
  move->folder = folder;
  move->to_space = to_space;
  move->list = list;
  move->before = before;
  move->first = first;
  move->tabs = tabs;
  // Step 1. Made in the other Profile, the folders before any pin is made in one: unloaded pins, and all of it put in its place at once, so that what is written has it there. Its pages load with that Profile's sign-ins:
  // no cookie or site data moves.
  move->places_before = FolderPlaces(target);
  if (copy) {
    auto staged = target_folders.Clone();
    if (staged.empty()) {
      staged.Set("version", 1);
      staged.Set("folders", base::ListValue());
    }
    for (const auto& value : copy->records) staged.FindList("folders")->Append(value.Clone());
    if (!IsValidSidebarFolders(staged, target_registry)) return u"Its folders could not be moved, so nothing was changed.";
    target_prefs->SetDict(kSidebarFoldersPref, std::move(staged));
    move->now_called = copy->renamed;
  }
  move->done = std::move(done);  // from here on the move is told when it is over
  AddUnloadedSpaceTabs(to, specs, to_space);
  PlaceRowCopies(move.get(), copy ? copy->root : std::string());
  move->places_given = FolderPlaces(target);
  {
    std::set<std::string> pages;
    for (const SpaceTabSpec& spec : specs) pages.insert(spec.identity);
    for (tabs::TabInterface* tab : *to->GetTabStripModel())
      if (pages.contains(TabArchiveIdentity(tab->GetContents()))) move->as_made.push_back(HeldPageOf(to, tab));
    const auto records = FolderRecords(&target_prefs->GetDict(kSidebarFoldersPref));
    if (copy)
      for (const auto& value : copy->records) move->folders_as_made.emplace_back(*value.GetDict().FindString("id"), FolderAsItIs(records.at(*value.GetDict().FindString("id"))));
  }
  move->watchdog.Start(FROM_HERE, kMoveWatchdog, base::BindOnce(
      // (holds the move itself, so that the timer still answers when a write never does)
      [](std::shared_ptr<RowMoveToProfile> move) { TakeBackRowMove(move, u"The other Profile did not save the pages in time, so nothing was moved."); }, move));
  HoldRowMoveForQa("made");
  // Step 2. Its preferences and its session: the file must have each pin and each folder just as the browser has them now.
  FlushPinSync();
  std::map<std::string, std::string> pins;
  if (!move->to_today) {
    const auto kept = RecordsById(&target_prefs->GetList(kKeptPinsPref));
    for (const SpaceTabSpec& spec : specs) {
      const auto is = kept.find(spec.identity);
      pins.emplace(spec.identity, is == kept.end() ? std::string() : KeptPinAsItIs(is->second));
    }
  }
  const auto one_done = [](std::shared_ptr<RowMoveToProfile> move, bool held) {
    if (move->over) return;
    move->writes_held = move->writes_held && held;
    if (--move->writes_left > 0) return;
    if (!move->writes_held) {
      // A session that does not save until "Restore pages?" is answered is told to the person; any other failure is only logged.
      LOG(WARNING) << "a row move is taken back: the receiving Profile could not be written";
      TakeBackRowMove(move, WaitsForCrashAnswer(LoadedProfile(move->target))        ? kAnswerRestoreFirst
                            : move->in_time ? u"The other Profile could not save the pages, so nothing was moved."
                                            : u"The other Profile's saved pages could not be checked in time, so nothing was moved.");
      return;
    }
    HoldRowMoveForQa("counted");
    LetGoOfRow(move);
  };
  CommitAndLook(target_prefs, PreferencesFile(move->target), {kKeptPinsPref, kSidebarFoldersPref},
                base::BindOnce(
                    [](std::map<std::string, std::string> pins, std::vector<std::pair<std::string, std::string>> folders, const base::DictValue& preferences) {
                      const auto kept = RecordsById(preferences.FindListByDottedPath(kKeptPinsPref));
                      const auto stored = FolderRecords(preferences.FindDictByDottedPath(kSidebarFoldersPref));
                      return std::ranges::all_of(pins, [&](const auto& pin) { const auto is = kept.find(pin.first); return is != kept.end() && KeptPinAsItIs(is->second) == pin.second; }) &&
                             std::ranges::all_of(folders, [&](const auto& folder) { const auto is = stored.find(folder.first); return is != stored.end() && FolderAsItIs(is->second) == folder.second; });
                    },
                    std::move(pins), move->folders_as_made),
                base::BindOnce([](std::shared_ptr<RowMoveToProfile> move, decltype(one_done) one_done, std::optional<bool> held) {
                  move->in_time = held.has_value();
                  one_done(move, held.value_or(false));
                }, move, one_done));
  FlushSession(target, base::BindOnce(one_done, move));
  return std::u16string();
}

void HoldSpaceMovesForTesting(base::RepeatingCallback<void(MoveHold, base::OnceClosure)> hold) { MoveHolds() = std::move(hold); }

std::u16string MoveRowToOtherProfile(BrowserWindowInterface* from, bool is_folder, const std::string& folder, const std::vector<base::WeakPtr<tabs::TabInterface>>& tabs,
                                     BrowserWindowInterface* to, const std::string& to_space, const std::string& list, const std::string& before, bool first,
                                     base::WeakPtr<BrowserWindowInterface> notes, TodayPlace into_today) {
  return StartRowMove(from, is_folder, folder, tabs, to, to_space, list, before, first, std::move(notes), into_today, /*move_to=*/false, 0, {});
}

std::u16string MoveTabsToOtherProfile(BrowserWindowInterface* from, const std::vector<base::WeakPtr<tabs::TabInterface>>& tabs, BrowserWindowInterface* to,
                                      const std::string& to_space, const std::string& list, bool pin, int64_t snooze_until_ms, base::OnceCallback<void(bool, std::vector<std::string>)> done) {
  TodayPlace into_today;
  into_today.today = !pin;
  return StartRowMove(from, /*is_folder=*/false, std::string(), tabs, to, to_space, list, std::string(), /*first=*/false, from ? DialogBrowserFor(from)->GetWeakPtr() : base::WeakPtr<BrowserWindowInterface>(),
                      into_today, /*move_to=*/true, snooze_until_ms, std::move(done));
}

TypedPages TypedPagesOfSpace(Profile* profile, const std::string& space_id) { return TypedPagesAmong(CaptureSpace(profile, space_id).closing); }

// Asks whether the Space is to move when pages of it may have typed text, and runs `go_on` with those pages when the person says yes, or at once when there are none.
static void AskBeforeSpaceMoves(BrowserWindowInterface* window, const std::string& space_id, const std::u16string& to_profile, base::OnceCallback<void(TypedPages)> go_on) {
  const Captured captured = CaptureSpace(window->GetProfile(), space_id);
  const TypedPages typed = TypedPagesAmong(captured.closing);
  if (typed.empty()) {
    std::move(go_on).Run(typed);
    return;
  }
  const TypedTextQuestion question = AskAboutTypedText(SpaceName(window->GetProfile()->GetPrefs(), space_id), 0, captured.closing.size(), typed.size(), to_profile);
  constrained_window::ShowBrowserModal(ui::DialogModel::Builder()
                                           .SetTitle(question.title)
                                           .AddParagraph(ui::DialogModelLabel(question.text))
                                           .AddOkButton(base::BindOnce(std::move(go_on), typed), ui::DialogModel::Button::Params().SetLabel(u"Move"))
                                           .AddCancelButton(base::DoNothing(), ui::DialogModel::Button::Params().SetLabel(u"Cancel"))
                                           .OverrideDefaultButton(ui::mojom::DialogButton::kCancel)
                                           .Build(),
                                       window->GetWindow()->GetNativeWindow());
}

void MoveSpaceToNewProfile(BrowserWindowInterface* window, const std::string& space_id, const std::u16string& name) {
  if (!window || NoteIfSpaceCannotMove(window, space_id)) return;
  AskBeforeSpaceMoves(window, space_id, name, base::BindOnce(
      [](base::WeakPtr<BrowserWindowInterface> window, std::string space, std::u16string name, TypedPages agreed) {
        // (The question may have been open for a while: the Space may be gone, and more typed.)
        if (!window || NoteIfSpaceCannotMove(window.get(), space)) return;
        if (!TypedOnlyAsAgreed(agreed, TypedPagesOfSpace(window->GetProfile(), space))) {
          ShowProfileNote(window->GetWindow()->GetNativeWindow(), u"The Space was not moved", u"Something was typed into one of its pages meanwhile, so nothing was moved.");
          return;
        }
        ProfileManager::CreateMultiProfileAsync(name, profiles::GetPlaceholderAvatarIndex(), /*is_hidden=*/false,
                                                base::BindOnce(
                                                    [](base::WeakPtr<BrowserWindowInterface> window, std::string space, TypedPages agreed, Profile* made) {
                                                      if (window && made) MoveIntoNewProfile(window, space, made->GetPath(), agreed, /*retried=*/false);
                                                    },
                                                    window, space, agreed));
      },
      window->GetWeakPtr(), space_id, name));
}

void MoveSpaceToProfile(BrowserWindowInterface* window, const std::string& space_id, const base::FilePath& target, MoveSpaceDone done, base::RepeatingCallback<bool()> may_go_on,
                        std::optional<TypedPages> agreed) {
  if (may_go_on && !may_go_on.Run()) {
    if (done) std::move(done).Run(false, std::u16string());
    return;
  }
  if (!window || window->GetProfile()->GetPath() == target || !CanEditSpaces(window->GetProfile())) {
    if (done) std::move(done).Run(false, std::u16string());
    return;
  }
  Profile* source = window->GetProfile();
  auto* prefs = source->GetPrefs();
  const auto* record = FindSpace(prefs, space_id);
  if (!record) {
    if (done) std::move(done).Run(false, std::u16string());
    return;
  }
  // A Space that holds a saved page (snapshot) or an imported page never opened is not moved, nor one a pending move names (SpaceIsMoving), and the person who asked from a menu is told why (the delete
  // dialog, which waits for an answer, says it itself). The flows that create a Profile for it ask first (NoteIfSpaceCannotMove), so that no Profile is made for a move that is refused.
  if (SpaceMovesNow(SpaceRowProfileName(source->GetPath()), space_id) || CaptureSpace(source, space_id).stops) {
    if (done) {
      std::move(done).Run(false, std::u16string());
    } else {
      NoteIfSpaceCannotMove(window, space_id);
    }
    return;
  }
  // A receiving Profile that is waiting for "Restore pages?" after a crash does not save its session, so the move could not be made safe and would be taken back: the person is told first, and
  // nothing is journaled or written. (A Profile that is not loaded yet is asked again once it has loaded: AdoptMovedSpace.)
  if (Profile* receiving = LoadedProfile(target); RefuseMoveForCrashAnswer(WaitsForCrashAnswer(receiving), HasNormalWindow(receiving))) {
    if (done) {
      std::move(done).Run(false, std::u16string());
    } else {
      ShowProfileNote(window->GetWindow() ? window->GetWindow()->GetNativeWindow() : gfx::NativeWindow(), u"The Space was not moved", RestorePagesFirstNote());
    }
    return;
  }
  if (!agreed) {
    AskBeforeSpaceMoves(window, space_id, ProfileShownName(target), base::BindOnce(
        [](base::WeakPtr<BrowserWindowInterface> window, std::string space_id, base::FilePath target, MoveSpaceDone done, base::RepeatingCallback<bool()> may_go_on, TypedPages agreed) {
          MoveSpaceToProfile(window.get(), space_id, target, std::move(done), std::move(may_go_on), std::move(agreed));
        },
        window->GetWeakPtr(), space_id, target, std::move(done), std::move(may_go_on)));
    return;
  }
  // No Space is moved into a Profile that is being deleted (it would be deleted with it), and a Space is moved once at a time.
  const std::string key = MoveKey(source->GetPath(), space_id);
  if (IsProfileBeingDeleted(target) || !MovesInProgress().Begin(key)) {
    if (done) std::move(done).Run(false, std::u16string());
    return;
  }
  auto move = std::make_shared<SpaceMove>();
  move->done = std::move(done);
  move->may_go_on = std::move(may_go_on);
  move->agreed = std::move(*agreed);
  move->key = key;
  move->from = window->GetWeakPtr();
  move->hold = phone_sync::PhoneSync::Get()->BeginSpaceMove();  // no snapshot is taken while the Space is in two registries; released when the move is over
  // From now to the end the move is watched: one that has not finished by then is taken back, a receiving Profile that is slow to load included.
  move->watchdog.Start(FROM_HERE, kMoveWatchdog, base::BindOnce(&SpaceMove::Finish, base::Unretained(move.get()), false));
  move->source = source->GetPath();
  move->space_id = space_id;
  // What is copied is read now and again after the receiving Profile has loaded (AdoptMovedSpace): a pinned page that cannot be carried stops the move here, before anything is queued.
  Captured captured = CaptureSpace(source, space_id);
  if (captured.stops || captured.gone) {
    if (captured.stops) LOG(WARNING) << "a Space is not moved: one of its pinned pages cannot be carried to another Profile";
    move->Finish(false);
    return;
  }
  move->TakeCapture(std::move(captured));
  profiles::LoadProfileAsync(target, base::BindOnce(&AdoptMovedSpace, window->GetWeakPtr(), move));
}

}  // namespace crescent
