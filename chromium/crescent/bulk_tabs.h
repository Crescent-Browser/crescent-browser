// Copyright 2026 Crescent Authors. MIT License.
// Bulk actions on several selected tabs (port plan backlog item 4; the
// Crest study's Multi-select row): which apply to a selection, their labels,
// and copied links.
// Pure; tested in sidebar_policy_smoke. The tab menu (patch 0004,
// tab_menu_model.cc) offers them when it opens on a multi-tab selection, and
// every move is all or nothing: if one tab can't go, none does.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "crescent/url_display.h"
#include "url/gurl.h"

namespace crescent {

// One selected tab as the bulk actions see it.
struct BulkTabFacts {
  bool pinned = false;
  bool split = false;
  bool favorite = false;
  bool grouped = false;  // In a Chromium tab group.
  bool in_space = true;  // Shown in the window's Space.
  bool kept = false;     // Keep Loaded is on.
  bool unloadable = false;
  bool live = false;  // A Live Folder's item drawn as a live row: no move takes it (crescent/live_row_policy.h).
};

// Several pins (not Favorites or split panes) can move into one folder.
inline bool CanBulkMoveToFolder(const std::vector<BulkTabFacts>& tabs) {
  if (tabs.size() < 2) return false;
  for (const BulkTabFacts& tab : tabs)
    if (!tab.pinned || tab.split || tab.favorite || !tab.in_space || tab.live) return false;
  return true;
}

// Several tabs can move to another Space together (a split pane takes its
// split along). Favorites belong to every Space, and a tab group's saved-
// group confirmation is a one-tab path, so neither joins a bulk move.
inline bool CanBulkMoveToSpace(const std::vector<BulkTabFacts>& tabs) {
  if (tabs.size() < 2) return false;
  for (const BulkTabFacts& tab : tabs)
    if (tab.favorite || tab.grouped || !tab.in_space || tab.live) return false;
  return true;
}

// "Keep N Tabs Loaded" is checked when every tab already is; choosing it
// turns them all on, or all off when every one was on.
inline bool AllKeptLoaded(const std::vector<BulkTabFacts>& tabs) {
  if (tabs.empty()) return false;
  for (const BulkTabFacts& tab : tabs)
    if (!tab.kept) return false;
  return true;
}

inline size_t UnloadableCount(const std::vector<BulkTabFacts>& tabs) {
  size_t count = 0;
  for (const BulkTabFacts& tab : tabs) count += tab.unloadable;
  return count;
}

// The links of the selection, one per line in sidebar order, as text without a user name or password (the page is
// copied, never its sign-in: crescent/url_display.h). A tab with no valid address has no link and is skipped, not
// copied as whatever its address text was.
inline std::string JoinTabLinks(const std::vector<GURL>& urls) {
  std::string text;
  for (const GURL& url : urls) {
    const std::string link = DisplaySpec(url);
    if (link.empty()) continue;
    if (!text.empty()) text += '\n';
    text += link;
  }
  return text;
}

// "Copy 3 Links", "Move 3 Tabs to Folder…" and so on.
inline std::u16string BulkLabel(std::u16string_view before, size_t count, std::u16string_view after) {
  return base::StrCat({before, base::NumberToString16(count), after});
}

// Copy names how many links it copies (a pin with no saved page has none).
inline std::u16string BulkCopyLabel(size_t links) {
  if (links == 0) return u"Copy Links";
  if (links == 1) return u"Copy 1 Link";
  return BulkLabel(u"Copy ", links, u" Links");
}

// Unload names how many of the selected tabs it can release (not the one in
// front, one not loaded, or one playing audio, for example).
inline std::u16string BulkUnloadLabel(size_t unloadable) {
  if (unloadable == 0) return u"Unload Tabs";
  if (unloadable == 1) return u"Unload 1 Tab";
  return BulkLabel(u"Unload ", unloadable, u" Tabs");
}


// Archive acts on the selection's Today tabs: closing one files it in the Archive (the Space it was in, "manually
// closed"). A pin, a Favorite and a split pane stay: pins and Favorites are saved on purpose, and a split closes
// as a pair through its own row.
inline bool CanBulkArchiveTab(const BulkTabFacts& tab) { return !tab.pinned && !tab.favorite && !tab.split; }
inline size_t BulkArchivableCount(const std::vector<BulkTabFacts>& tabs) {
  size_t count = 0;
  for (const BulkTabFacts& tab : tabs) count += CanBulkArchiveTab(tab);
  return count;
}
// "Archive 3 Tabs", naming how many it takes of the selection.
inline std::u16string BulkArchiveLabel(size_t archivable) {
  if (archivable == 0) return u"Archive Tabs";
  if (archivable == 1) return u"Archive 1 Tab";
  return BulkLabel(u"Archive ", archivable, u" Tabs");
}

// Selecting in the order the sidebar draws its rows. Chromium's range selection follows the
// tab strip's own order, which isn't the sidebar's once folders hold pins; the rows are read
// from what is on screen (Favorites, pins, the pins of open folders, Today tabs) and a range
// is the rows between the anchor and the clicked one, in either direction.
// Positions of `anchor` to `target` inclusive in a list of `size` rows; empty when either is
// outside the list.
inline std::vector<size_t> SidebarRange(size_t anchor, size_t target, size_t size) {
  std::vector<size_t> positions;
  if (anchor >= size || target >= size) return positions;
  const size_t first = anchor < target ? anchor : target;
  const size_t last = anchor < target ? target : anchor;
  for (size_t at = first; at <= last; ++at) positions.push_back(at);
  return positions;
}

// Selecting a folder selects the pins it holds (and those of the folders inside it). Doing it
// again, with every one of them already selected, takes them from the selection; a folder
// that holds no pin does nothing.
enum class FolderSelectAction { kNone, kSelect, kDeselect };
inline FolderSelectAction FolderSelection(const std::vector<bool>& pins_selected) {
  if (pins_selected.empty()) return FolderSelectAction::kNone;
  for (bool selected : pins_selected)
    if (!selected) return FolderSelectAction::kSelect;
  return FolderSelectAction::kDeselect;
}

}  // namespace crescent
