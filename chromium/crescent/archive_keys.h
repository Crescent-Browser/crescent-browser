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
// Who the Archive names for a closed tab (kArchiveActorKey): a script or an agent, or empty for the person and everything else. The mark is written when an
// attempt to close begins with none under way, over what an earlier one wrote: an attempt called off, refused or ignored has nothing to clear, and one that
// joins a close already under way changes nothing.
struct ArchiveClosers {
  std::string tab;     // a close of this tab
  std::string window;  // a close of its window
  // Whether a close of this tab is noted. A noted one counts over the window's even when it names nobody, as the person's own does. A flag beside the name, not
  // an optional one, which would make this a class the style check wants a constructor written for.
  bool tab_noted = false;
  // A close of this tab is asked for. `joins`: a close already waits for the page, and that one goes on.
  void TabCloses(const std::string& actor, bool joins) {
    if (joins) return;
    tab = actor;
    tab_noted = true;
  }
  // A close of the window begins. `tab_waits`: a close of the tab itself still waits for its page. It may be the one that closes it, so its mark stays and
  // counts over the window's.
  void WindowCloses(const std::string& actor, bool tab_waits) {
    window = actor;
    if (!tab_waits) TabCloseOver();
  }
  // The tab came into a window, where nobody is closing it, unless that window's own close is under way: `closing_by` is whose, else empty.
  void EntersWindow(const std::string& closing_by, bool tab_waits) { WindowCloses(closing_by, tab_waits); }
  // Another close took the answer the tab's own close waited for.
  void TabCloseOver() { tab_noted = false; }
  const std::string& Recorded() const { return tab_noted ? tab : window; }
};
// A window's close: who asked for the one under way, for its tabs' marks and for a tab that comes into the window meanwhile.
struct ArchiveWindowClose {
  std::string actor;
  // A close of the window is asked for. False when one is under way already: that one goes on, and nothing changes.
  bool Begins(const std::string& asked_by, bool under_way) {
    if (under_way) return false;
    actor = asked_by;
    return true;
  }
  // Whose close a tab that comes into the window is part of.
  std::string Closing(bool under_way) const { return under_way ? actor : std::string(); }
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
