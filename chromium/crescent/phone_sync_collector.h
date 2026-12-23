// Copyright 2026 Crescent Authors. MIT License.
// What the browser has, read for phone sync: for each normal Profile with a window open (and not being restored), its name, Spaces and folders from its prefs and the pins of its window
// with the most pins, as a snapshot for the publisher (native/core/sync/publisher.h). A Profile with no window open is left out and not covered: its pins cannot be read, which is
// not the person having closed them. The choices about where each node goes are crescent/phone_sync_collect.h. UI thread only.
#ifndef CRESCENT_PHONE_SYNC_COLLECTOR_H_
#define CRESCENT_PHONE_SYNC_COLLECTOR_H_

#include <map>
#include <optional>
#include <set>
#include <string>

#include "base/files/file_path.h"
#include "base/functional/callback.h"

#include <native/core/sync/publisher.h>

#include "crescent/other_computers_rules.h"
#include "crescent/phone_sync_collect.h"

class PrefService;
class Profile;

namespace crescent::phone_sync {

// `folders`, when given, is filled with the Profiles read (Profile id -> the name of its folder in the user data directory), for telling a deleted Profile (phone_sync_collect.h). `ids`: the
// Hub's ids of what a phone made (phone_sync_collect.h), so that those are published under them.
// `only_folders`, when given, limits what is read to the Profiles whose folder (its name in the user data directory) is in it: any other Profile is neither read nor listed, and nothing of it
// is touched (not even its sync id is made). A joined Mac reads only the Profiles it has linked to its Hub (mac_sync.h).
// `excluded_folders` is passed by every caller, nullptr for none: the folders that hold a Hub Profile's id and are neither linked nor Hub-owned (mac_sync_policy.h: the invariant). Such a folder is
// not read and not listed, also when `only_folders` is null (the Hub's own reading), so that no id is made for it and no Home is made up for it. A joined Mac names its folders in `only_folders`
// and passes nullptr here.
crescent::sync::PublishSnapshot CollectPublishSnapshot(std::map<std::string, std::string>* folders, const NodeIds* ids, const std::set<std::string>* only_folders,
                                                       const std::set<std::string>* excluded_folders);

// How many pins the Profile has (what the snapshot would list of it: the pins its windows hold, the ones it keeps and an import's not made yet) and how many of them are Favorites, for the
// dialog that deletes it; nullopt for a Profile with no window open that the browser keeps no pins for (never opened since it started): not known, not 0.
std::optional<PinCounts> CountProfilePins(Profile* profile);

// The Profile's id for the Hub (its crescent.profile_id pref), made now when it has none.
std::string ProfileSyncIdOf(PrefService* prefs);
// The same id as it is: "" when the Profile has none. Nothing is made, so that a reading of a Profile that is not the browser's to give an id yet (one made for a Hub Profile and not linked) cannot make
// up another one.
std::string ProfileSyncIdIfAny(PrefService* prefs);

// The Profile's name and emoji exactly as the collector reports them for its node (ReadProfile and AppendProfile): the same name source (the Profile's attributes first, else its name pref), "Profile"
// for a blank name (phone_sync_collect.h: ProfileNodeName), and the same emoji pref. The Hub link's seed takes the form it keeps from this and from nothing else (hub_link_policy.h: SeedBrowserText),
// so what the first send reports for the Profile is the form the record already has. UI thread.
struct ProfileForm {
  std::string name, icon;
};
ProfileForm CollectedProfileForm(Profile* profile);

// Who claims each Hub Profile id now: `ids` is Profile id -> the folders (names in the user data directory) of the browser's regular Profiles that carry it in their crescent.profile_id (loaded
// ones as their prefs say, the others as last read from disk). A restored copy of a Profile carries its id, so an id with two folders is claimed twice. `unknown` is the folders whose claim is NOT
// known: an unloaded Profile whose Preferences have not been read yet, or exist and could not be read or parsed (other_computers_rules.h: ClaimRead). A folder with no Preferences file is known to
// claim nothing. Reads only: no id is made. UI thread.
struct ProfileClaims {
  crescent::other_computers::IdClaims ids;
  std::set<std::string> unknown;
};
ProfileClaims ProfileIdClaims();

// Reads, off the UI thread, the Preferences files of the Profiles that are not loaded (the ones the snapshot lists from disk, with their Spaces and not read), the ones that changed
// since the last read, and runs `done` on the UI thread when the answers are kept. The snapshot uses the last answers; until a Profile has been read it is not listed.
void RefreshWindowlessProfiles(base::OnceClosure done);
// The browser is quitting (or its quit has begun), and some loaded regular Profile is still restoring its session: the two states in which no window is not the same as no open tabs, and nothing of
// this computer's open tabs is sent or taken away from the Hub on the strength of it (phone_sync_collect.h: OwnTabsWithoutCoverage). UI thread only.
bool BrowserIsQuitting();
bool AnyProfileRestoring();
// The loaded Profile in `path` is one a snapshot leaves out for now: still restoring, or with a restored pin the put-back pass may rename. UI thread only.
bool ProfilePinsUnread(const base::FilePath& path);

}  // namespace crescent::phone_sync

#endif  // CRESCENT_PHONE_SYNC_COLLECTOR_H_
