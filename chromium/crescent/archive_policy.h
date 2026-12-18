// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include "base/functional/function_ref.h"
#include "base/i18n/case_conversion.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "crescent/archive_keys.h"
#include "crescent/url_display.h"
#include "components/sessions/core/tab_restore_types.h"
namespace crescent {
inline std::vector<const sessions::tab_restore::Tab*> ArchiveEntryTabs(const sessions::tab_restore::Entry& entry) {
  using namespace sessions::tab_restore;
  std::vector<const Tab*> tabs;
  if (entry.type == TAB) tabs.push_back(&static_cast<const Tab&>(entry));
  else if (entry.type == SPLIT) for (const auto& tab : static_cast<const Split&>(entry).tabs) tabs.push_back(tab.get());
  else if (entry.type == GROUP) for (const auto& tab : static_cast<const Group&>(entry).tabs) tabs.push_back(tab.get());
  // Whole-window history includes normal quit/session recovery; do not present
  // those entries as cleared Today tabs or flatten their window structure.
  return tabs;
}
// The address of a pin of an internal page (a browser page such as chrome://settings/downloads, an extension's
// page), which a pin may keep (crescent/pin_state.h IsSavablePinURL) though it is no web page or file. A New Tab or
// Start Page has nothing behind it, and a sign-in in an address is never kept.
inline bool IsInternalPinAddress(const GURL& url) {
  if (!url.is_valid() || url.has_username() || url.has_password()) return false;
  if (url.SchemeIs("chrome-extension")) return true;
  return url.SchemeIs("chrome") && url.host() != "newtab" && url.host() != "new-tab-page" &&
         url.host() != "crescent-start";
}
// Whether the Archive lists the closed page `tab` at `url`: a web page or a file, or an internal page that was a pin
// when it was given to the Archive and is recorded at its saved address (kArchiveAtKey names that address), as
// Delete Space and Delete Folder do with a pin. Any other internal page was never listed: Chromium keeps it in
// Recently Closed, and an export or an imported file can never ask the browser to open one.
inline bool ArchivableAddress(const sessions::tab_restore::Tab& tab, const GURL& url) {
  if (!url.is_valid()) return false;
  if (url.SchemeIsHTTPOrHTTPS() || url.SchemeIsFile()) return true;
  const auto at = tab.extra_data.find(kArchiveAtKey);
  return at != tab.extra_data.end() && IsInternalPinAddress(url) && at->second == url.spec();
}
// Missing reason metadata is intentionally Unknown, not retroactively inferred.
enum class ArchiveReason { kUnknown, kAutomatic, kManual };
inline ArchiveReason EntryArchiveReason(const sessions::tab_restore::Entry& entry) {
  const auto tabs = ArchiveEntryTabs(entry);
  if (tabs.empty()) return ArchiveReason::kUnknown;
  std::string reason;
  for (const auto* tab : tabs) {
    if (!tab) return ArchiveReason::kUnknown;
    const auto it = tab->extra_data.find(kArchiveReasonKey);
    if (it == tab->extra_data.end() || (!reason.empty() && reason != it->second))
      return ArchiveReason::kUnknown;
    reason = it->second;
  }
  if (reason == "auto") return ArchiveReason::kAutomatic;
  if (reason == "manual") return ArchiveReason::kManual;
  return ArchiveReason::kUnknown;
}
// What the Archived Tabs filter panel has switched on (Library, Archived Tabs). Each section is a set of toggle chips:
// within a section the chips are alternatives (any one of them matches), between sections both must match, and a
// section with no chip on filters nothing.
struct ArchiveFilter {
  bool auto_closed = false;      // "How was the tab closed?": Auto-Closed
  bool manually_closed = false;  //                            Manually Closed
  std::set<std::string> spaces;  // "Where was the tab?": the ids of the Spaces on
  bool quick_window = false;     //                      Quick Window
  bool reason_on() const { return auto_closed || manually_closed; }
  bool place_on() const { return !spaces.empty() || quick_window; }
  // How many chips are on: what the Filter button shows while the panel is folded.
  size_t count() const { return (auto_closed ? 1u : 0u) + (manually_closed ? 1u : 0u) + spaces.size() + (quick_window ? 1u : 0u); }
  bool operator==(const ArchiveFilter&) const = default;
};
// Whether a page closed as `reason`, in Space `space`, `from_quick_window` when a Quick Window closed it, stays in the
// list. A record with no reason ("Earlier record") is kept only while no reason chip is on. A page a Quick Window closed
// is filed under the Space the main window showed, so it also matches that Space's chip.
inline bool ArchiveFilterKeeps(const ArchiveFilter& filter, ArchiveReason reason, std::string_view space,
                               bool from_quick_window) {
  if (filter.reason_on() && !((filter.auto_closed && reason == ArchiveReason::kAutomatic) ||
                              (filter.manually_closed && reason == ArchiveReason::kManual)))
    return false;
  if (filter.place_on() && !((filter.quick_window && from_quick_window) || filter.spaces.contains(std::string(space))))
    return false;
  return true;
}
// The Filter button's text: its name, and how many chips are on once there are any.
inline std::u16string ArchiveFilterButtonText(size_t chips_on) {
  return chips_on == 0 ? u"Filter" : u"Filter · " + base::NumberToString16(chips_on);
}
// Spaces left in the filter that the Profile no longer has go (no chip shows them, so nothing could switch them off).
inline void PruneArchiveFilterSpaces(ArchiveFilter& filter, base::FunctionRef<bool(const std::string&)> has_space) {
  std::erase_if(filter.spaces, [&](const std::string& id) { return !has_space(id); });
}
// Whether the name a closed tab's data carries is only the title an import
// brought a Today page as (crescent/imported_state.h IsImportTitleName).
using ImportTitleCheck = base::FunctionRef<bool(const std::string& id, const std::string& name)>;
// The name the person gave a closed page, empty for none: what its row had.
inline std::u16string ArchivedPageName(const sessions::tab_restore::Tab& tab, ImportTitleCheck is_import_title) {
  const auto name = tab.extra_data.find(kPinNameKey);
  if (name == tab.extra_data.end() || name->second.empty()) return std::u16string();
  const auto identity = tab.extra_data.find(kArchiveTabIdentityKey);
  if (!tab.extra_data.contains(kNamesGivenKey) && identity != tab.extra_data.end() &&
      is_import_title(identity->second, name->second))
    return std::u16string();
  return base::UTF8ToUTF16(name->second);
}
// A closed page as the Archive names it: its own name, else its title, else its site.
inline std::u16string ArchivedPageTitle(const sessions::tab_restore::Tab& tab, ImportTitleCheck is_import_title) {
  if (auto name = ArchivedPageName(tab, is_import_title); !name.empty()) return name;
  if (tab.navigations.empty()) return std::u16string();
  const auto& nav = tab.navigations[tab.normalized_navigation_index()];
  return nav.title().empty() ? base::UTF8ToUTF16(nav.virtual_url().host()) : nav.title();
}
// An entry's row: a split view names each of its pages, as its sidebar row
// does; any other entry of several tabs its first. The count follows.
inline std::u16string ArchivedEntryTitle(const sessions::tab_restore::Entry& entry, ImportTitleCheck is_import_title) {
  const auto tabs = ArchiveEntryTabs(entry);
  std::u16string title;
  for (const auto* tab : tabs) {
    if (!tab) continue;
    const auto one = ArchivedPageTitle(*tab, is_import_title);
    title += (title.empty() ? u"" : u" | ") + one;
    if (entry.type != sessions::tab_restore::SPLIT) break;
  }
  if (tabs.size() > 1) title += u" (" + base::NumberToString16(tabs.size()) + u" tabs)";
  return title;
}
// Searched on the address as the row shows it (url_display.h): typing the secret of a page's user:password@ finds nothing.
inline bool ArchiveMatchesSearch(const sessions::tab_restore::Entry& entry,
                                 std::u16string_view query, ImportTitleCheck is_import_title) {
  const auto needle = base::i18n::ToLower(query);
  if (needle.empty()) return true;
  const auto matches = [&](std::u16string_view text) {
    return base::i18n::ToLower(text).find(needle) != std::u16string::npos;
  };
  for (const auto* tab : ArchiveEntryTabs(entry)) {
    if (!tab || tab->navigations.empty()) continue;
    const auto& nav = tab->navigations[tab->normalized_navigation_index()];
    if (matches(ArchivedPageName(*tab, is_import_title)) || matches(nav.title()) ||
        matches(base::UTF8ToUTF16(DisplaySpec(nav.virtual_url()))))
      return true;
  }
  return false;
}
// Whether a closed tab is back with its saved tab group (kBackWithGroupKey).
inline bool IsBackWithGroup(const sessions::tab_restore::Tab& tab) {
  return tab.extra_data.contains(kBackWithGroupKey);
}
// A saved tab group as it is: its tabs' addresses, and their ids there.
struct ArchiveSavedGroupState { bool open = false; std::vector<GURL> urls; std::vector<std::string> ids; };
using ArchiveSavedGroups = std::map<base::Uuid, ArchiveSavedGroupState>;
inline bool ArchiveSavedGroupMatches(const sessions::tab_restore::Entry& entry, const ArchiveSavedGroups& backing) {
  using namespace sessions::tab_restore;
  const auto tabs = ArchiveEntryTabs(entry);
  const Group* group = entry.type == GROUP ? &static_cast<const Group&>(entry) : nullptr;
  if (group && group->saved_group_id) {
    if (const auto it = backing.find(*group->saved_group_id); it != backing.end()) {
      if (it->second.open || it->second.urls.size() != tabs.size()) return false;
      for (size_t i = 0; i < tabs.size(); ++i) {
        if (!tabs[i] || tabs[i]->navigations.empty() ||
            tabs[i]->navigations[tabs[i]->normalized_navigation_index()].virtual_url() != it->second.urls[i]) return false;
      }
    }
  }
  for (const auto* tab : tabs) if (tab && tab->saved_group_id && backing.contains(*tab->saved_group_id)) {
    // Native restoration reopens the backing group as a whole. Only forward
    // matching whole-group snapshots; a fragment could reopen unrelated tabs.
    if (!group || group->saved_group_id != tab->saved_group_id) return false;
  }
  return true;
}
// The closed pages that are back now that the saved tab group `group` has opened,
// at `opened`, holding the tabs `held` (its addresses and ids). A page is back
// when the group holds the tab it names (kSavedTabKey): a tab closed out of the
// open group left it, so its record stays. A page recorded by an earlier build
// names none: each tab the group holds that no record names answers for one such
// page at its address, the page closed last first; the pages of a closed window
// answer for theirs but are not among those returned, since the Archive lists no
// window. What closed after the group opened is left alone. `entries` are the
// history's, newest first.
//
// A page returned is offered by its record no longer; whatever closes it next
// records it anew. One the group does not hold (removed from it elsewhere) stays.
template <typename Entries>
std::set<SessionID> PagesBackWithGroup(const Entries& entries, const base::Uuid& group,
                                       const ArchiveSavedGroupState& held, base::Time opened) {
  using namespace sessions::tab_restore;
  std::set<SessionID> back;
  std::vector<bool> answered(held.urls.size());
  // The group's pages the history holds, newest first, each with whether the Archive lists its record.
  std::vector<std::pair<const Tab*, bool>> pages;
  for (const auto& entry : entries) {
    if (entry->timestamp > opened) continue;
    const auto add = [&](const Tab& tab, const std::optional<base::Uuid>& saved, bool listed) {
      if (saved == group && !tab.navigations.empty()) pages.emplace_back(&tab, listed);
    };
    if (entry->type == WINDOW) {
      const auto& window = static_cast<const Window&>(*entry);
      for (const auto& tab : window.tabs) {
        std::optional<base::Uuid> saved = tab->saved_group_id;
        if (!saved && tab->group) {
          if (const auto it = window.tab_groups.find(*tab->group); it != window.tab_groups.end())
            saved = it->second->saved_group_id;
        }
        add(*tab, saved, false);
      }
      continue;
    }
    for (const Tab* tab : ArchiveEntryTabs(*entry)) {
      std::optional<base::Uuid> saved = tab->saved_group_id;
      if (!saved && entry->type == GROUP) saved = static_cast<const Group&>(*entry).saved_group_id;
      add(*tab, saved, true);
    }
  }
  for (const auto& [tab, listed] : pages) {
    const auto named = tab->extra_data.find(kSavedTabKey);
    if (named == tab->extra_data.end()) continue;
    const auto at = std::ranges::find(held.ids, named->second);
    if (at == held.ids.end()) continue;
    if (const size_t index = at - held.ids.begin(); index < answered.size()) answered[index] = true;
    if (listed && !IsBackWithGroup(*tab)) back.insert(tab->id);
  }
  for (const auto& [tab, listed] : pages) {
    if (tab->extra_data.contains(kSavedTabKey) || IsBackWithGroup(*tab)) continue;
    const GURL& url = tab->navigations[tab->normalized_navigation_index()].virtual_url();
    for (size_t i = 0; i < held.urls.size(); ++i) {
      if (answered[i] || held.urls[i] != url) continue;
      answered[i] = true;
      if (listed) back.insert(tab->id);
      break;
    }
  }
  return back;
}

// `being_back_counts`: a page back with its saved group (IsBackWithGroup) is not
// offered again.
inline bool IsRestorableArchiveEntry(const sessions::tab_restore::Entry& entry,
    std::string_view space_key, std::string_view space, const std::set<std::string>& open_tabs,
    const std::set<base::Uuid>& open_groups = {}, const ArchiveSavedGroups& backing = {},
    bool being_back_counts = true) {
  const auto tabs = ArchiveEntryTabs(entry);
  if (tabs.empty() || space.empty() || !ArchiveSavedGroupMatches(entry, backing)) return false;
  if (entry.type == sessions::tab_restore::GROUP) {
    const auto& group = static_cast<const sessions::tab_restore::Group&>(entry);
    if (group.saved_group_id && open_groups.contains(*group.saved_group_id)) return false;
  }
  std::set<std::string> identities;
  for (const auto* tab : tabs) {
    if (!tab || tab->pinned || tab->navigations.empty() || (being_back_counts && IsBackWithGroup(*tab)) ||
        (tab->saved_group_id && open_groups.contains(*tab->saved_group_id))) return false;
    const auto member_space = tab->extra_data.find(std::string(space_key));
    const auto identity = tab->extra_data.find(kArchiveTabIdentityKey);
    if (member_space == tab->extra_data.end() || member_space->second != space ||
        identity == tab->extra_data.end() || !base::Uuid::ParseLowercase(identity->second).is_valid() ||
        open_tabs.contains(identity->second) || !identities.insert(identity->second).second) return false;
    const auto& url = tab->navigations[tab->normalized_navigation_index()].virtual_url();
    if (!ArchivableAddress(*tab, url)) return false;
  }
  return true;
}

// Whether the saved tab group `group` holds the closed page `tab`: the tab the
// page names (kSavedTabKey), or, for a page recorded by an earlier build, which
// names none, a tab at its address.
inline bool SavedGroupKeeps(const ArchiveSavedGroupState& group, const sessions::tab_restore::Tab& tab) {
  if (tab.navigations.empty()) return false;
  if (const auto named = tab.extra_data.find(kSavedTabKey); named != tab.extra_data.end())
    return std::ranges::find(group.ids, named->second) != group.ids.end();
  return std::ranges::find(group.urls, tab.navigations[tab.normalized_navigation_index()].virtual_url()) !=
         group.urls.end();
}
// ... and whether the one `tab` was in does, as `backing` read it.
inline bool SavedGroupHolds(const sessions::tab_restore::Tab& tab, const ArchiveSavedGroups& backing) {
  if (!tab.saved_group_id) return false;
  const auto group = backing.find(*tab.saved_group_id);
  return group != backing.end() && SavedGroupKeeps(group->second, tab);
}
// Whether `tab`, of a closed tab group's record, is open in that group now: the
// saved group is open and holds it. (A page closed out of an open group on its
// own is not: the group let it go.)
inline bool OpenInItsGroup(const sessions::tab_restore::Entry& entry, const sessions::tab_restore::Tab& tab,
                           const std::set<base::Uuid>& open_groups, const ArchiveSavedGroups& backing) {
  if (entry.type != sessions::tab_restore::GROUP) return false;
  const auto saved = tab.saved_group_id ? tab.saved_group_id
                                        : static_cast<const sessions::tab_restore::Group&>(entry).saved_group_id;
  if (!saved) return false;
  const auto state = backing.find(*saved);
  if (!open_groups.contains(*saved) && (state == backing.end() || !state->second.open)) return false;
  return state == backing.end() || SavedGroupKeeps(state->second, tab);
}
// Whether `tab`, restored with a closed tab group's record, is added to the saved
// group `group`: one the group let go since (a close that stopped, or a tab
// removed from it elsewhere). Every other comes back with the group as it is.
inline bool ComesBackIntoSavedGroup(const sessions::tab_restore::Tab& tab, const ArchiveSavedGroupState& group) {
  return !IsBackWithGroup(tab) && tab.extra_data.contains(kSavedTabKey) && !SavedGroupKeeps(group, tab);
}

// The pages of `entry` the Archive lists one at a time: every closed page, in a
// tab group or not. A split view lists each of its pages this way beside its
// own row; any other entry it can't offer whole lists the ones it can. Not
// listed: a page open already, one back with its saved tab group, and one of a
// closed tab group whose saved group, open now, holds it.
inline std::vector<const sessions::tab_restore::Tab*> ListedArchivePages(
    const sessions::tab_restore::Entry& entry, std::string_view space_key, std::string_view space,
    const std::set<std::string>& open_tabs, const std::set<base::Uuid>& open_groups = {},
    const ArchiveSavedGroups& backing = {}) {
  std::vector<const sessions::tab_restore::Tab*> pages;
  if (space.empty()) return pages;
  std::set<std::string> identities;
  for (const auto* tab : ArchiveEntryTabs(entry)) {
    if (!tab || tab->pinned || tab->navigations.empty() || IsBackWithGroup(*tab) ||
        OpenInItsGroup(entry, *tab, open_groups, backing))
      continue;
    const auto member_space = tab->extra_data.find(std::string(space_key));
    const auto identity = tab->extra_data.find(kArchiveTabIdentityKey);
    if (member_space == tab->extra_data.end() || member_space->second != space ||
        identity == tab->extra_data.end() || !base::Uuid::ParseLowercase(identity->second).is_valid() ||
        open_tabs.contains(identity->second) || !identities.insert(identity->second).second)
      continue;
    const auto& url = tab->navigations[tab->normalized_navigation_index()].virtual_url();
    if (ArchivableAddress(*tab, url)) pages.push_back(tab);
  }
  return pages;
}

// The pages of `entry` the Archive offers to bring back, which the panel and an
// export list: all of them where it can be restored whole, else those it lists
// one at a time.
inline std::vector<const sessions::tab_restore::Tab*> ArchiveOfferedPages(
    const sessions::tab_restore::Entry& entry, std::string_view space_key, std::string_view space,
    const std::set<std::string>& open_tabs, const std::set<base::Uuid>& open_groups = {},
    const ArchiveSavedGroups& backing = {}) {
  if (IsRestorableArchiveEntry(entry, space_key, space, open_tabs, open_groups, backing))
    return ArchiveEntryTabs(entry);
  return ListedArchivePages(entry, space_key, space, open_tabs, open_groups, backing);
}

// Whether the panel lists the pages of an entry beside its own row when the entry comes back whole: those of a
// split view (it does so for every split view) and, of a closed tab group, the pages that were in a split view: a
// split view that filled a saved tab group closes as that group (crescent/split_row.h SplitArchiveRoute), and each
// of its pages still has to be there to restore, named as part of its split view.
inline bool ArchiveListsPageOf(const sessions::tab_restore::Entry& entry, const sessions::tab_restore::Tab& tab) {
  if (entry.type == sessions::tab_restore::SPLIT) return true;
  return entry.type == sessions::tab_restore::GROUP && tab.split_id.has_value();
}

// How many of the panel's rows are drawn, newest first, and how many count
// toward its cap in all. `under_split` marks a page's row under the row of its
// whole split view: it goes with that row and takes none of the cap.
struct ArchivePanelRows {
  size_t shown = 0;
  size_t counted = 0;
};
inline ArchivePanelRows ArchivePanelCut(const std::vector<bool>& under_split, size_t cap) {
  ArchivePanelRows rows;
  for (const bool under : under_split) {
    rows.counted += !under;
    if (rows.counted <= cap) ++rows.shown;
  }
  return rows;
}

// ------------------------------------------------------- Reopen Closed Tab --
// In a window with an Archive, Reopen Closed Tab (Shift+Cmd+T) brings back the
// newest item archived from the Space the window shows, into that Space: a tab
// as a tab, a split view as a split view. Another Space's items stay in the
// Archive. What the Archive does not hold (closed windows, pins, pages it cannot
// list) comes back as Chromium brings it back, in time order with those, but for
// a closed window that is back already.

// The Space an entry was archived from, as the Archive lists it; empty when the
// Archive does not hold it. Neither being open right now (one of its pages, or
// its saved tab group), nor being back with its saved group, nor having closed
// out of a tab group takes an entry out of the Archive.
inline std::string ArchiveSpaceOfEntry(const sessions::tab_restore::Entry& entry, std::string_view space_key,
                                       base::FunctionRef<bool(const std::string&)> has_space) {
  const auto tabs = ArchiveEntryTabs(entry);
  if (tabs.empty() || !tabs.front()) return std::string();
  const auto space = tabs.front()->extra_data.find(std::string(space_key));
  if (space == tabs.front()->extra_data.end() || !has_space(space->second)) return std::string();
  return IsRestorableArchiveEntry(entry, space_key, space->second, {}, {}, {}, /*being_back_counts=*/false)
             ? space->second
             : std::string();
}
// Whether a page of an entry is open already: by its own identity, back with its
// saved tab group, or, of a closed tab group's, held by that group, open now.
inline bool ArchivePageIsOpen(const sessions::tab_restore::Entry& entry, const sessions::tab_restore::Tab& tab,
                              const std::set<std::string>& open_tabs, const std::set<base::Uuid>& open_groups = {},
                              const ArchiveSavedGroups& backing = {}) {
  const auto identity = tab.extra_data.find(kArchiveTabIdentityKey);
  return IsBackWithGroup(tab) || (identity != tab.extra_data.end() && open_tabs.contains(identity->second)) ||
         OpenInItsGroup(entry, tab, open_groups, backing);
}
// How many of an entry's pages are.
inline size_t OpenArchivePages(const sessions::tab_restore::Entry& entry, const std::set<std::string>& open_tabs,
                               const std::set<base::Uuid>& open_groups = {}, const ArchiveSavedGroups& backing = {}) {
  return std::ranges::count_if(ArchiveEntryTabs(entry), [&](const sessions::tab_restore::Tab* tab) {
    return tab && ArchivePageIsOpen(entry, *tab, open_tabs, open_groups, backing);
  });
}
// A New Tab page with nothing behind it: Chromium records none that closes on
// its own, and bringing one back brings nothing back.
inline bool IsBlankNewTabPage(const sessions::tab_restore::Tab& tab) {
  if (tab.navigations.size() != 1) return false;
  const GURL& url = tab.navigations.front().virtual_url();
  return url.SchemeIs("chrome") &&
         (url.host() == "newtab" || url.host() == "new-tab-page" || url.host() == "crescent-start");
}
// Whether session restore has brought a closed window back before now: its tabs
// say so (kWindowCameBackKey), whatever has become of its pages since.
inline bool WindowCameBack(const sessions::tab_restore::Entry& entry) {
  if (entry.type != sessions::tab_restore::WINDOW) return false;
  return std::ranges::any_of(static_cast<const sessions::tab_restore::Window&>(entry).tabs, [](const auto& tab) {
    return tab && tab->extra_data.contains(kWindowCameBackKey);
  });
}
// Whether a closed window is back already: one session restore brought back, or
// one whose pages are open: one of its Today pages, or, for a window of pins
// (and New Tab pages at most), all its pins. A New Tab page counts for nothing
// by itself. That is what a quit leaves once the session is restored, also after
// some of it was closed, archived or removed since, and bringing the window back
// would open pages twice. It stays in the History menu.
//
// Session restore, once it has opened its windows, marks the closed windows
// that are back by the same rule, with the pages open in the Profile then
// (archive_views.cc NoteRestoredWindows).
inline bool ClosedWindowIsBack(const sessions::tab_restore::Entry& entry, const std::set<std::string>& open_tabs) {
  if (entry.type != sessions::tab_restore::WINDOW) return false;
  if (WindowCameBack(entry)) return true;
  bool pins = false, all_pins_open = true, today = false;
  for (const auto& tab : static_cast<const sessions::tab_restore::Window&>(entry).tabs) {
    if (!tab) return false;
    if (!tab->pinned && IsBlankNewTabPage(*tab)) continue;
    const auto identity = tab->extra_data.find(kArchiveTabIdentityKey);
    const bool open = identity != tab->extra_data.end() && open_tabs.contains(identity->second);
    if (tab->pinned) {
      pins = true;
      all_pins_open &= open;
    } else if (open) {
      return true;
    } else {
      today = true;
    }
  }
  return pins && all_pins_open && !today;
}
// What one press makes of the newest entry it has not passed over.
enum class ReopenChoice {
  kPass,        // Not for this press: another Space's, or every page of it is open already.
  kHere,        // Back into the Space shown, as it was.
  kRestHere,    // Some of its pages are open already: the others, into the Space shown.
  kAsChromium,  // The Archive does not hold it.
};
inline ReopenChoice ReopenChoiceFor(std::string_view entry_space, std::string_view shown_space, size_t pages,
                                    size_t open_pages) {
  if (entry_space.empty()) return ReopenChoice::kAsChromium;
  if (entry_space != shown_space) return ReopenChoice::kPass;
  if (!open_pages) return ReopenChoice::kHere;
  return open_pages >= pages ? ReopenChoice::kPass : ReopenChoice::kRestHere;
}
// Whether a page an import brought to the Archive comes back before an entry: it
// was archived later. Times are milliseconds since the Unix epoch, 0 for none,
// so a page with no time comes after everything that has one. A window read back
// after a crash has no time either, and is newer than anything an import brought.
inline bool ImportedReopensFirst(int64_t imported_ms, int64_t entry_ms, bool entry_is_window) {
  if (entry_is_window && !entry_ms) return false;
  return imported_ms > entry_ms;
}
}
