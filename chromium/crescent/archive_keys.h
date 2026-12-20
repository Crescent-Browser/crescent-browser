// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <string>
namespace crescent {
// Local logical tab identity survives discard/session restore. It is not a
// browsing credential and is never sent to a Hub or Cloud by this feature.
inline constexpr char kArchiveReasonKey[] = "crescent.archive_reason.v1";
inline constexpr char kArchiveTabIdentityKey[] = "crescent.tab_identity.v1";
// Who closed the tab, when a script or an agent did ("script:cli", "agent:<name>"). No record of the person's own
// close has it.
inline constexpr char kArchiveActorKey[] = "crescent.archive_actor.v1";
// The script or agent whose close is under way, for kArchiveActorKey: empty for the person's own. A close of a tab and a close of its whole window are under way
// separately, since one can be called off while the other still waits for its page.
struct ArchiveClosers {
  std::string tab;     // of this tab
  std::string window;  // of its window
  const std::string& Recorded() const { return tab.empty() ? window : tab; }
};
// The address a pin given to the Archive is recorded at: its saved one (read by
// components/sessions, tab_restore_service_helper.cc, which spells it out).
inline constexpr char kArchiveAtKey[] = "crescent.archive_at.v1";
// A page's own name in its tab's session data.
inline constexpr char kPinNameKey[] = "crescent.pin_name.v1";
// "1" in the data of each tab of a closed window Recently Closed holds, once
// session restore has brought that window back (crescent/archive_policy.h
// WindowCameBack).
inline constexpr char kWindowCameBackKey[] = "crescent.window_came_back.v1";
// The id, in its saved tab group, of the tab a closed page was (a saved tab
// group's own record of its tabs), in the page's data.
inline constexpr char kSavedTabKey[] = "crescent.saved_tab.v1";
// "1" in the data of a closed tab that is back with its saved tab group: the group
// has opened since the tab closed, holding it (crescent/archive_policy.h
// PagesBackWithGroup). The Archive no longer offers that record of the page.
inline constexpr char kBackWithGroupKey[] = "crescent.back_with_group.v1";
// "1" in a tab's session data when its name, if it has one, is one the person
// gave it (or a pin's). Earlier builds, which did not write this, also named a
// Today page after the title an import brought (crescent/imported_state.h
// IsImportTitleName).
inline constexpr char kNamesGivenKey[] = "crescent.names_given.v1";
// The pages of the split view a closed page was in, in its order
// (crescent/split_rejoin.h), in the data of each page recorded from a split view.
inline constexpr char kSplitPagesKey[] = "crescent.split_pages.v1";
// The layout of the split view a closed page was in (its orientation and the share of its first page), in the data of
// each page recorded from a split view (crescent/split_rejoin.h). Chromium's own record of the layout goes when a page
// of a split view of two is brought back alone, which leaves the other a plain tab; this stays with each page.
inline constexpr char kSplitLayoutKey[] = "crescent.split_layout.v1";
}
