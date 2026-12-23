// Copyright 2026 Crescent Authors. MIT License.
// The one enumerator of the sidebar footer's Space row (docs/plans/space-row-shuffle.md):
// the footer (space_icon_views.cc), Next/Previous Space and the swipe pager
// (profile_handoff.cc), Go to Space N (keyboard_parity.cc) and the Library's
// Spaces page (library_views.cc) all read the row here, and nothing else orders
// Spaces for display. The order is the pure merge in space_row_order_policy.h
// applied to the Profiles as they are now and the Local State list. Header-only:
// included by the views that need it.
#pragma once

#include <map>
#include <string>
#include <utility>
#include <vector>

#include "base/files/file_path.h"
#include "base/memory/weak_ptr.h"
#include "base/values.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "components/prefs/pref_service.h"
#include "crescent/space_create_policy.h"
#include "crescent/space_row_order_policy.h"
#include "crescent/workspace_prefs.h"

class BrowserWindowInterface;

namespace crescent {

// One icon of the row. An empty `space` is the icon of a Profile that is not
// loaded (or has no usable registry): a click loads it.
struct SpaceRowEntry {
  base::FilePath profile;
  std::string space;
  bool operator==(const SpaceRowEntry&) const = default;
};

inline std::string SpaceRowProfileName(const base::FilePath& path) { return path.BaseName().AsUTF8Unsafe(); }

// How many Spaces each Profile that is not loaded has, as last read from its Preferences file (the footer reads them; Settings counts the same way, settings_profile_counts.h): only
// what is known is here. A Profile with none ("Not used") has no icon in the row, and an unloaded one cannot be asked, so the row asks this.
// (Defined in library_profile_observer.cc: one copy for the whole browser.)
std::map<base::FilePath, size_t>& UnloadedSpaceCounts();

// The Profiles as the footer shows them, in today's natural order (by name), and
// where each directory name lives.
inline std::vector<SpaceRowProfile> SpaceRowProfiles(std::map<std::string, base::FilePath>* paths = nullptr) {
  std::vector<SpaceRowProfile> out;
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager) return out;
  for (auto* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributesSortedForDisplay()) {
    if (entry->IsOmitted()) continue;  // not yet published by an import, or being removed
    const base::FilePath path = entry->GetPath();
    SpaceRowProfile profile;
    profile.profile = SpaceRowProfileName(path);
    if (paths) paths->emplace(profile.profile, path);
    Profile* loaded = manager->GetProfileByPath(path);
    ProfileRowFacts facts;
    if (loaded) {
      PrefService* prefs = loaded->GetPrefs();
      // What the Profile holds now, whether or not it may be written: `{}` is the valid registry of a Profile with no Space (so none), and only damaged data (a wrong type, an unknown version) is unknown.
      const auto* preference = prefs->FindPreference(kWorkspaceRegistryPref);
      const base::Value* effective = preference ? preference->GetValue() : nullptr;
      if (prefs->FindPreference(kProfileSpacesRemovedPref)) facts.spaces_removed = prefs->GetBoolean(kProfileSpacesRemovedPref);
      if (effective && effective->is_dict() && IsValidWorkspaceRegistry(effective->GetDict())) {
        const auto& registry = effective->GetDict();
        facts.known = true;
        facts.real_spaces = RealSpaceCount(registry);
        // A Space still being made (the Create a Space panel) has no icon in the row; a Space of a registry that cannot be written does (RowSpaceIds).
        profile.spaces = RowSpaceIds(effective);
        // Kept for when the Profile is unloaded: what it held when it was closed is what it holds, whatever its file says until the file has been written.
        UnloadedSpaceCounts()[path] = facts.real_spaces;
      } else {
        UnloadedSpaceCounts().erase(path);
      }
    } else if (!loaded) {
      const auto saved = UnloadedSpaceCounts().find(path);
      if (saved != UnloadedSpaceCounts().end()) {
        facts.known = true;
        facts.real_spaces = saved->second;
      }
    }
    // A Profile with no Space has no icon at all (not a placeholder one at the end of the row).
    if (!ProfileHasRowIcon(facts)) continue;
    profile.collapsed = profile.spaces.empty();
    out.push_back(std::move(profile));
  }
  return out;
}

// The saved key list; anything that is not a string is ignored.
inline std::vector<std::string> SavedSpaceRowOrder() {
  std::vector<std::string> keys;
  PrefService* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!local || !local->FindPreference(kSpaceRowOrderPref)) return keys;
  for (const auto& value : local->GetList(kSpaceRowOrderPref))
    if (value.is_string()) keys.push_back(value.GetString());
  return keys;
}

// Whether the list can be written (Local State is not read-only; the pref is not managed).
inline bool SpaceRowOrderWritable() {
  PrefService* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  const auto* preference = local ? local->FindPreference(kSpaceRowOrderPref) : nullptr;
  return preference && !local->ReadOnly() && preference->IsUserModifiable();
}

inline void WriteSpaceRowOrder(const std::vector<std::string>& keys) {
  PrefService* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!local || !SpaceRowOrderWritable()) return;
  base::ListValue list;
  for (const auto& key : keys) list.Append(key);
  local->SetList(kSpaceRowOrderPref, std::move(list));
}

// The row, in order, every visible icon once.
inline std::vector<SpaceRowEntry> CurrentSpaceRow() {
  std::map<std::string, base::FilePath> paths;
  const auto profiles = SpaceRowProfiles(&paths);
  std::vector<SpaceRowEntry> row;
  for (const auto& item : BuildSpaceRow(profiles, SavedSpaceRowOrder())) row.push_back({paths.at(item.profile), item.space});
  return row;
}

// The drop of an icon of the row, or of a Space's card on the Spaces page (docs/plans/space-row-shuffle.md), from place `from` to place `to` of
// the row as it showed (`shown`): the saved row is written and, when the Space passed others of its own Profile, that Profile's registry gets the
// new order too. Nothing is written when the row is not the one the drag was over any more. (space_icon_views.cc; the footer's row refreshes.)
void SaveSpaceRowOrder(base::WeakPtr<BrowserWindowInterface> window, std::vector<SpaceRowEntry> shown, size_t from, size_t to);
// Whether a pending move to another Profile (a journal entry in Local State) names this Space: it is neither lifted nor moved until the move ends.
bool SpaceMovesNow(const std::string& profile, const std::string& space);
// Whether a move of this Space ("": of any Space of the Profile) is being settled by this process: neither it nor its Profile is deleted meanwhile (space_menu.cc).
bool SpaceMoveUnderWay(const std::string& profile, const std::string& space);

// A Profile was removed for good: its places in the row go.
inline void ForgetSpaceRowProfile(const base::FilePath& path) {
  if (!SpaceRowOrderWritable()) return;
  const auto saved = SavedSpaceRowOrder();
  const auto pruned = PruneSpaceRowProfile(saved, SpaceRowProfileName(path));
  if (pruned != saved) WriteSpaceRowOrder(pruned);
}

}  // namespace crescent
