// Copyright 2026 Crescent Authors. MIT License.
// When the sidebar's folders are made again and when a row only takes the change. Every tab change, click and refresh used to
// make the folders' rows again; a row now brings itself up to date, and the folders are looked at again only where a change
// can move or show rows. Pure; tested in sidebar_policy_smoke (SIDEBAR_REFRESH_POLICY_PASS).
#pragma once

#include <cstddef>

namespace crescent {

// A tab's title, address, icon or load state changed. Whether the folders are looked at again (a pass of CrescentFolderPanel's
// Rebuild, which makes a folder's rows again only if what they stand for changed): never for a tab that has no row in a folder
// (Today, a Favorite, a loose pin: the strip's own rows), and for a pin in a folder only when its folder, or one above it, is
// shut (what a shut folder keeps in view follows the pages' state) or sorted by a rule (the order follows what the rows say).
// The pin's own row takes the change in place either way.
inline bool TabChangeLooksAtFolders(bool pinned, bool favorite, bool in_folder, bool folder_shut_or_ruled) {
  return pinned && !favorite && in_folder && folder_shut_or_ruled;
}

// The selection or the tab in front changed. Each row takes it for itself; the folders are looked at again only when a pin that is in a
// shut folder (or below one) came to the front or left it: a shut folder keeps the tabs in front in view. In open folders nothing but the
// rows' own marks changes.
inline bool SelectionLooksAtFolders(bool left_pin_in_shut_folder, bool came_pin_in_shut_folder) {
  return left_pin_in_shut_folder || came_pin_in_shut_folder;
}

// Whether a top-level folder's key holds what its pins' rows say (title, address, when they were opened): a split view's row is
// drawn whole behind its pages and is made again with what they show; under a sort rule the order follows the text. A single pin
// in a folder in manual order is not: its row is told of its changes.
inline bool BlockKeyHoldsRowText(bool split_view, bool under_sort_rule) { return split_view || under_sort_rule; }

// Whether the Space bar's row of icons is made again: when an icon, a name or the Space shown changed, or a drag left the icons
// out of place. Every refresh of the sidebar asks for it.
inline bool SpaceRowRebuilds(bool forced, bool built, bool same_as_shown) { return forced || !built || !same_as_shown; }

// A refresh of the Spaces (the walk over the tabs and the views after it) waits while the Profile's session is being restored:
// one refresh follows the restore, not one for each of its tabs. `restored_recently`: the restore just ended, so the refresh
// that follows it must not wait again.
inline bool SpaceRefreshWaits(bool restoring, bool restored_recently) { return restoring && !restored_recently; }

// ---- What a change asks of an outline (docs/sidebar-rows-design.md 3.1) ----

// What a change makes of a Space's outline, from weakest to strongest; changes gathered before a refresh merge into the strongest:
// - kRowState: a row's own facts (title, icon, page in front, due or snooze time): the row is painted again, nothing is built or walked;
// - kStructure: which rows there are, in what order and under which folder (a pin, a folder, a pending import): the Space's rows are
//   built again and compared with what shows (sidebar_outline_model.h DiffOutline);
// - kSpaceShown: the window shows another Space: the list swaps to that Space's rows.
enum class DirtyKind { kNone = 0, kRowState = 1, kStructure = 2, kSpaceShown = 3 };

inline DirtyKind MergeDirty(DirtyKind a, DirtyKind b) { return static_cast<int>(a) >= static_cast<int>(b) ? a : b; }

// Whether a refresh of this kind builds a Space's rows again (a walk over the window's tabs); the others work from the rows in hand.
inline bool DirtyBuildsRows(DirtyKind kind) { return static_cast<int>(kind) >= static_cast<int>(DirtyKind::kStructure); }

enum class OutlineEvent {
  kTabInserted,
  kTabRemoved,
  kTabMoved,
  kTabPinnedChanged,
  kTabSpaceChanged,
  kTabFolderChanged,
  kTabTitle,
  kTabIcon,
  kTabLoading,
  kSelection,        // the page in front changed
  kFoldersPref,      // crescent.sidebar_folders: names, places, open or shut, sort rules
  kRegistryPref,     // crescent.workspace_registry: Spaces added, removed, renamed
  kImportedPref,     // the imported library: pages waiting to be made
  kFolderPreviews,   // the previews a folder shows
  kSnoozeTick,       // the 20 second tick of the snooze timers
  kSpaceShown,
};

inline DirtyKind DirtyKindOf(OutlineEvent event) {
  switch (event) {
    case OutlineEvent::kTabInserted:
    case OutlineEvent::kTabRemoved:
    case OutlineEvent::kTabMoved:
    case OutlineEvent::kTabPinnedChanged:
    case OutlineEvent::kTabSpaceChanged:
    case OutlineEvent::kTabFolderChanged:
    case OutlineEvent::kFoldersPref:
    case OutlineEvent::kRegistryPref:
    case OutlineEvent::kImportedPref:
      return DirtyKind::kStructure;
    case OutlineEvent::kTabTitle:
    case OutlineEvent::kTabIcon:
    case OutlineEvent::kTabLoading:
    case OutlineEvent::kSelection:
    case OutlineEvent::kFolderPreviews:
    case OutlineEvent::kSnoozeTick:
      return DirtyKind::kRowState;
    case OutlineEvent::kSpaceShown:
      return DirtyKind::kSpaceShown;
  }
  return DirtyKind::kStructure;
}

}  // namespace crescent
