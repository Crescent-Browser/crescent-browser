// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <cstddef>
#include <string>
#include <string_view>
#include <set>
#include <optional>
#include <map>
#include <vector>
#include "base/values.h"
namespace crescent {
// Update an existing imported identity only. Native tabs outside the import
// transaction cannot acquire its provenance by URL/name matching.
bool UpdateImportedTab(base::DictValue& library, const std::string& id,
                       bool pinned, const std::string& saved_url,
                       const std::string& title, const std::string& emoji,
                       const std::string& space, const std::string& folder,
                       const base::DictValue& registry);
bool RemoveImportedNode(base::DictValue& library, const std::string& id);
// Remove on a row of the Imported pages list. Anything but a pinned split is RemoveImportedNode. A pinned split of three or four pages is shown as one row of its first two pages, the others as rows of
// their own: removing that row removes the split's record and those two pages only; the others stay, now under the split's parent (never removed with a row they were not shown in).
bool RemoveImportedRow(base::DictValue& library, const std::string& id);
// What the Remove dialog commits (the Imported pages view): `removed` (RemovedImportedIds of RemoveImportedRow's result) are removed from `library` AND the pages of row `id` that are not among them move under
// its parent, in one write. The dialog applies it to the Preferences as they are after the unpin observers ran, so that neither the observers' changes nor the reparenting is lost (saving only the removal
// flags left a page of a split of three pointing at the removed split).
std::set<std::string> RemovedImportedIds(const base::DictValue& library);
// The pages of the import that wait to be made pins (not made yet, not removed): what the Hub may have been told of as pins.
std::set<std::string> WaitingImportedPins(const base::DictValue& library);
// Of the pages that wait in `before`, the ones `after` has removed or no longer has, and did not make into a pin of the browser (one that was made lives on without its record here: a Space exported into another
// retires them all). These are the pages whoever wrote `after` deleted.
std::set<std::string> ImportedPinsGoneBetween(const base::DictValue& before, const base::DictValue& after);
bool ApplyRemovedRow(base::DictValue& library, const std::string& id, const std::set<std::string>& removed);
bool TombstoneImportedNodes(base::DictValue& library,const std::set<std::string>& ids);
// Of the imported pins a Move meant to make (`wanted`), the ones to mark as made: only those a tab exists for now (`open`). A pin that did not appear stays pending in the import: still listed under
// Imported pages, and made by the next attempt (marking it made hid it for good, and a retry could then delete the Space).
inline std::set<std::string> ImportedPinsToMarkMade(const std::set<std::string>& wanted,const std::set<std::string>& open) {
  std::set<std::string> out;
  for(const std::string& id:wanted) if(open.contains(id)) out.insert(id);
  return out;
}
// The records of a Space that left (deleted): every node of `space` is retired but the ones in `keep`, pages the Archive could not take (an address from an older
// build that it refuses, for one). A page kept stays in the import, as a page never opened, and one too long for the Archive is reported as the import reports it
// ("oversized-field-not-imported", whose note says it stays behind), once. An inert saved or Today page (never one the Archive takes: its import note already says it
// stays behind) is kept the same way, whatever `keep` holds. Bookmarks and folders go with the Space. True when the library changed.
bool RetireImportedSpaceNodes(base::DictValue& library,std::string_view space,const std::set<std::string>& keep);
// Export into Folder: the pages of Space `from` the import recorded that were never made tabs (a Today page, an inert page: not a bookmark, not made natively
// yet) join Space `to`, at the top of its list ("its Today tabs join that Space", docs/import-rework-plan.md). `registry` is the one that holds `to`; the library
// learns that Space as UpdateImportedTab teaches it. True when the library changed.
bool MoveImportedPagesToSpace(base::DictValue& library,std::string_view from,const std::string& to,const base::DictValue& registry);
// What the export does to the records of the Space that leaves: its unopened pages move (above), then every other record of the Space is retired.
bool RetireExportedSpaceNodes(base::DictValue& library,std::string_view from,const std::string& to,const base::DictValue& registry);
// Delete Space with "Move its tabs and folders to <Space>": the records of Space `from` follow it into `to` (a Space of `registry`). What the move made native
// (the pages made pins and the folders made native: the caller marks them materialized first) and the bookmarks are retired; every other page, with the folders and
// split views it sits in, joins `to` and keeps its place under its parent and its split view's layout; one whose parent does not move is at the top of the
// receiving Space's list. (RetireExportedSpaceNodes flattens them all to the top, which an export does.) A record of the Space already retired that hangs under a folder
// that moves moves with it. kMoved: the library changed; kNothingToMove: the Space holds no record; kInvalid: no valid library results (or `to` is no Space, or the same): `library` is
// unchanged then, and the caller must not delete the Space.
enum class ImportedMove { kNothingToMove, kMoved, kInvalid };
ImportedMove MoveImportedSpaceNodes(base::DictValue& library,std::string_view from,const std::string& to,const base::DictValue& registry);
// A page renamed here has that name as its own ("custom_name"), which opening
// it reads.
bool RenameImportedNode(base::DictValue& library, const std::string& id,
                         const std::string& title);
// `name` is what an earlier build named a Today page it opened from the import:
// the item's title as the import brought it, which nobody chose. A name the
// person gave, in the source browser or by renaming the item, is the item's own
// ("custom_name") and is not one. Only tab data written without
// crescent::kNamesGivenKey (crescent/archive_keys.h) is asked about.
bool IsImportTitleName(const base::DictValue& library, const std::string& id,
                       const std::string& name);
struct ImportedSplitState {
  std::vector<std::string> tabs;
  double ratio=0.5;
  bool stacked=false;
  std::string focused;
};
std::optional<ImportedSplitState> ResolveImportedSplit(const base::DictValue& library,const std::string& id);
// A stored split view as the Imported pages' one row shows and opens it: a saved one that stays a split view natively (ImportedPinnedSplits) has its two panes (the
// other pages of a larger one are pins, rows of their own); any other (a Today split) has all its pages (2 to 4, in the source's order) with whether each can be
// opened, and the layout when Arc's is readable (side by side at half otherwise). nullopt for anything that is not a split view of at least two pages. Where Chromium
// cannot make all of it a split view, the row opens what it can (crescent/split_row_policy.h).
struct ImportedSplitPages {
  std::vector<std::string> tabs;  // node ids
  std::vector<bool> openable;
  double ratio = 0.5;
  bool stacked = false;
  std::string focused;
};
std::optional<ImportedSplitPages> ImportedSplitPagesOf(const base::DictValue& library, const std::string& id);
// ImportedSplitPagesOf of every split view, by id, checking and reading the library once (Cmd+T asks for all of them on every typed query).
std::map<std::string, ImportedSplitPages> ImportedSplitRows(const base::DictValue& library);
// For more than one split: these check and index the library once, where
// asking split by split would read all of it again each time.
// Every split ResolveImportedSplit can open, by its id.
std::map<std::string, ImportedSplitState> ResolveImportedSplits(const base::DictValue& library);
// The pinned splits, by id. A pinned split of two openable pages stays a split
// view, at the top of its Space or inside a folder: its panes become pins (in
// the split's folder, if any) and the materializer joins them natively, once.
// A pinned split of three or four pages is a split view of its first two openable pages, and the others are ordinary pins in the same folder, right after it
// (Chromium makes only two-pane split views). A split with fewer than two openable pages is no split view: it is a folder of what opens. Every state here has
// two panes. Layout as ResolveImportedSplit's, or side by side at half when Arc's is unreadable.
std::map<std::string, ImportedSplitState> ImportedPinnedSplits(const base::DictValue& library);
// Of `splits` (ImportedPinnedSplits), those whose every pane is among `ids`, in the splits' order: the pinned split
// views a deletion takes whole, which the Archive has to keep as split views (their panes, order and layout) rather
// than as two pages.
inline std::vector<ImportedSplitState> ImportedSplitsWithin(const std::map<std::string, ImportedSplitState>& splits,
                                                            const std::set<std::string>& ids) {
  std::vector<ImportedSplitState> within;
  for (const auto& [id, split] : splits) {
    bool all = split.tabs.size() >= 2;
    for (const std::string& pane : split.tabs) all = all && ids.contains(pane);
    if (all) within.push_back(split);
  }
  return within;
}
inline constexpr size_t kImportedCatalogPageSize = 50;
struct ImportedCatalogRow {
  size_t node_index;
  size_t depth;
};
struct ImportedCatalogPage {
  std::vector<ImportedCatalogRow> rows;
  size_t total = 0;
  size_t page = 0;
};
// Page the visible tree, keeping source sibling order and collapsed subtrees:
// the saved pages that are not pins here (they cannot open, or wait to be
// made). Pages that were open in the source become tabs of the Space's Today
// section instead (PendingImportedToday); only one that must not open here (it
// was signed in inside a container) is a greyed row.
// Indices refer to this exact library snapshot; they are not persistent IDs.
ImportedCatalogPage BuildImportedCatalogPage(
    const base::DictValue& library, const std::string& space, size_t requested_page);
// Native organization for an imported library (written before its pins are
// created): Spaces with icon and colour, sidebar folders built from folder
// and split nodes (names normalized, depth <= 32, at most 2,048, collapsed),
// and the folder each tab belongs to (its nearest kept ancestor). A pinned split of two pages is not a folder (`pinned_splits`); the others stay rows of the
// Imported pages list.
struct ImportedOrganization {
  base::DictValue registry;  // crescent.workspace_registry
  base::DictValue folders;   // crescent.sidebar_folders
  std::map<std::string, std::string> tab_folder;
  std::string profile_icon;   // First Space's icon, if any.
  std::string profile_color;  // First Space's colour (#RRGGBB), if any.
  std::vector<std::string> pinned_splits;  // Splits that stay split views.
};
ImportedOrganization BuildImportedOrganization(const base::DictValue& library);
// A pin to create natively, in creation order: Favorites first, then each
// Space's pins in source order. Inert (non-openable) pages are left out.
// The folder ids an import wrote into the sidebar, kept on the stored
// library, so a re-import doesn't bring back one the person removed.
inline constexpr char kMadeFoldersKey[] = "made_folders";
// Bookmarks a re-import added to a published Profile's library whose write
// hasn't succeeded yet. They stay listed until one does, so a failed write is
// made again by the next import.
inline constexpr char kPendingBookmarksKey[] = "pending_bookmarks";
// The listed ids that are still bookmarks of `library` (not removed).
std::set<std::string> PendingImportedBookmarks(const base::DictValue& library);
// Replaces the list; an empty set removes it.
void SetPendingImportedBookmarks(base::DictValue& library, const std::set<std::string>& ids);

struct ImportedPin {
  std::string id, space_id, folder_id, url, title, custom_name;
  std::string emoji;  // the pin's emoji (a Crescent export, or set after import)
  bool favorite = false;
  bool today = false;  // a tab of Today, not a pin (PendingImportedToday)
};
std::vector<ImportedPin> PendingImportedPins(const base::DictValue& library,
                                             const std::map<std::string, std::string>& tab_folder,
                                             const std::set<std::string>& live_ids);
// The pages that were open in the source browser (Arc's Today list, another browser's open tabs) and are not tabs here yet, in source order: each becomes an unpinned, unloaded
// tab of its Space's Today section, once. A page with no address Crescent can open is left out (nothing could ever be shown for it).
std::vector<ImportedPin> PendingImportedToday(const base::DictValue& library, const std::set<std::string>& live_ids);
bool ImportedTodayWaiting(const base::DictValue& library, const std::string& space);
// The split views among them, by id, as the source laid them out.
std::map<std::string, ImportedSplitPages> ImportedTodaySplits(const base::DictValue& library);
// Whether any page of the library still waits to become a pin (the materializer's quick check).
bool ImportedPinsWaiting(const base::DictValue& library);
// The pins (and the Today tabs, PendingImportedToday) still wanted now, as the materializer checks them before each batch it makes: the id of each page that still becomes a pin or a tab (not made, not live) in
// a Space `registry` still holds, with the Space it is in now ("" for a Favorite). A queued batch holds the ids and Spaces it read when it began; one whose
// Space moved or went since, or that something else made already, is not in this list and must not be made again.
std::map<std::string, std::string> ImportedPinsStillWanted(const base::DictValue& library, const base::DictValue& registry,
                                                           const std::set<std::string>& live_ids);
// Marks nodes as materialized (they now exist as native tabs/folders).
bool MarkImportedMaterialized(base::DictValue& library, const std::set<std::string>& ids);
// Re-importing a source that changed since its import (a running browser
// changes its files all the time): `incoming` with, by identity, what the
// destination already did. Items already created natively stay materialized;
// items the user changed or removed keep the user's version; items the source
// no longer has stay. Returns an empty dict when no valid merge exists.
// `added` counts items new to the destination.
base::DictValue MergeImportedLibrary(const base::DictValue& stored,
                                     const base::DictValue& incoming, size_t* added);
}  // namespace crescent
