// Copyright 2026 Crescent Authors. MIT License.
// "On your other computers": a collapsed section under Today in each Space's sidebar, with the open tabs of the other computers and phones as grey, read-only rows, each with an icon at its end
// that says which device has it (owner decision 2026-12-23), in the order of the devices
// (owner decision 2026-12-09; docs/desktop-open-tabs-handoff.md section 4). A click opens that page here as a new Today tab. The row's menu has Open, Copy Link and Pin (a new pin); no
// close, move or rename: another device's tab is never changed from here. The "×" of a row asks that computer to archive the tab (crescent/archive_elsewhere.h). The rules are crescent/other_computers_policy.h (with a smoke); this file is the views, compiled with the
// browser view, and the store the apply round fills.
//
// The sidebar adds the section in patch 0006 (vertical_tab_strip_region_view.cc, through crescent::CreateOtherComputersSection in workspace_commands.h).
#pragma once

#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/functional/callback.h"
#include "base/timer/wall_clock_timer.h"
#include "crescent/other_computers_policy.h"

namespace crescent {

// The section's view id in the browser view (it is looked up to refresh it when a window's Space changes).
inline constexpr int kOtherComputersViewId = 2210;

// The two ways a computer is part of a Hub: it hosts the Hub (PhoneSync) or it joined another computer's (MacSync). Each fills its own rows; the sections show both (a computer is one or the
// other, but the one must never clear what the other showed).
enum class OtherComputersSource { kHub, kJoined };

// Tells every window's section what each local Space shows now. On the UI thread. The sections change only when they differ from what they showed, so a read that found nothing new redraws
// nothing. Use OtherComputersFeed rather than this: it keeps the rows the Hub last verified and projects them.
void SetOtherComputerTabs(OtherComputersSource source, other_computers::Sections sections);

// How a feed maps the Hub's ids to this computer's, asked each time it projects (never cached: a Space adopted a moment ago is in it).
struct OtherComputersMapping {
  phone_sync::NodeIds ids;
  // The Hub's Profiles and the local folders each is bound to: a joined computer's are the links it made; the computer that hosts the Hub binds each Hub Profile to the one folder it is read in,
  // and to none when two folders claim it (other_computers_policy.h: HostLinks). The sections are for those folders only: a Profile in another folder with the same id, prefs and Spaces (a
  // restore, a copy) shows nothing and opens nothing. nullopt = every Profile that has a mapping, in any folder (no feed uses it now; the rule stays for a caller that has no folders).
  std::optional<other_computers::LinkedFolders> links;
  // false: the mapping is not known yet, so NOTHING is shown (the computer that hosts the Hub is still reading which Profile folders claim which Hub Profile: until it has, a folder that is not
  // read yet could be a second claimant, and rows must not be shown through the one that is). `links` nullopt is then not "every Profile".
  bool ready = true;
};

// The last verified read of the Hub's tree and members, and what it shows. A computer reads the Hub (a read that is level with it), hands the rows in, and projects them through its id
// mapping AFTER it has adopted the Hub's Spaces; the rows are kept, so a change in who the members are, a rename, a Space adopted later, a Profile unlinked or the passing of a day
// (a device turns "last updated" after 14 days and is hidden after 90) changes what is shown with no new read. A timer on the wall clock (it runs through sleep: a computer that wakes late
// runs it at once) wakes the feed at the next such day. Nothing here changes a tab on any device. One per source; on the UI sequence.
class OtherComputersFeed {
 public:
  using MappingFn = base::RepeatingCallback<OtherComputersMapping()>;
  OtherComputersFeed(OtherComputersSource source, MappingFn mapping);
  ~OtherComputersFeed();
  OtherComputersFeed(const OtherComputersFeed&) = delete;
  OtherComputersFeed& operator=(const OtherComputersFeed&) = delete;

  // A verified read replaces everything kept (it does not project: the caller does, once its mapping is final).
  void Read(std::vector<crescent::sync::OtherSpaceTabs> tabs, std::optional<std::set<std::string>> members);
  // Only who the members are changed (a device was removed, or one joined): projects when it differs.
  void SetMembers(std::optional<std::set<std::string>> members);
  // Shows the kept rows through the mapping as it is now, and schedules the next change by age.
  void Project();
  // Forgets the rows and shows nothing (the link ended, this computer was removed, the vault changed, the computer stopped syncing).
  void Clear();
  bool HasRows() const { return !tabs_.empty(); }

 private:
  const OtherComputersSource source_;
  const MappingFn mapping_;
  std::vector<crescent::sync::OtherSpaceTabs> tabs_;
  std::optional<std::set<std::string>> members_;
  base::WallClockTimer timer_;
};

}  // namespace crescent
