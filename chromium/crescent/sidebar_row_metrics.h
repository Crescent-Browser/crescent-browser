// Copyright 2026 Crescent Authors. MIT License.
// Where things are in the sidebar's rows, in points from the list's start edge. The sidebar's folders (folder_views.cc) and the cards of the
// Library's Spaces page (sidebar_row_list.cc) both read them here, so that a card's rows are the sidebar's. Heights, gaps and corners of loose
// rows are the layout constants' and tab_appearance.h's. Pure; unit-tested in sidebar_outline_smoke.
#pragma once
#include <algorithm>
#include <cstddef>

namespace crescent {

inline constexpr int kSidebarListInset = 8;        // the folders' side margin in the list; a loose row's icon starts here too
inline constexpr int kSidebarIconSize = 16;
inline constexpr int kSidebarIconGap = 8;          // the icon to the title
inline constexpr int kFolderTitleGap = 7;          // a folder's icon to its name, which then starts where the titles around it seem to
inline constexpr int kLooseRowButtonEnd = 4;       // from the end of a tab's own row to its button, and
inline constexpr int kFolderRowButtonEnd = 6;      // of a pin's row in a folder
inline constexpr int kFolderIndent = 12;           // one level of folders
inline constexpr int kFolderPinLead = 12;          // a pin's icon from the start of its row, in a folder
inline constexpr int kFolderRowsEndInset = 4;      // the first level's rows end this much earlier
inline constexpr int kFolderIndentLevels = 8;      // deeper rows are not indented further
inline constexpr int kFolderRowRadius = 6;         // the corners of a folder's row, and of a pin's row in a folder

// A row of the pinned section, `depth` folders deep (0: at the top level of the Space). Its highlight goes from `start` to `end_inset` before the
// list's end; `icon` is where its icon starts.
struct SidebarRowShape {
  int start = 0;
  int icon = kSidebarListInset;
  int end_inset = 0;
  bool loose = true;  // a tab's own row (its corners are the layout constant's), not one of the folders' rows
};
inline constexpr SidebarRowShape SidebarRowShapeFor(bool folder, size_t depth) {
  const int level = static_cast<int>(std::min<size_t>(depth, kFolderIndentLevels));
  const int end = kSidebarListInset + (depth > 0 ? kFolderRowsEndInset : 0);
  if (folder) {
    // The highlight starts the list's margin before the folder's icon.
    const int icon = kSidebarListInset + kFolderIndent * level;
    return {icon - kSidebarListInset, icon, end, false};
  }
  if (depth == 0) return {};
  const int start = kSidebarListInset + kFolderIndent * level;
  return {start, start + kFolderPinLead, end, false};
}

}  // namespace crescent
