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
#include <vector>

#include "base/functional/callback.h"
#include "base/functional/function_ref.h"
#include "base/values.h"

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
// `windowless`: for a send and the look that decides one. A Profile with no window whose Spaces, folders and pins can be read from its preferences (its kept pins, a loaded Profile's or the file of one
// that is not loaded: RefreshWindowlessProfiles) is covered too, and named in `windowless`, so that what was changed there before its last window closed is sent without a window. An apply round never asks
// for it: nothing is brought into a Profile that cannot show it.
crescent::sync::PublishSnapshot CollectPublishSnapshot(std::map<std::string, std::string>* folders, const NodeIds* ids, const std::set<std::string>* only_folders,
                                                       const std::set<std::string>* excluded_folders, bool windowless = false);

// The same for a look that decides something (what the gate keys on, a check before a deletion): it binds no marker and flushes nothing, so that only a send makes a binding.
crescent::sync::PublishSnapshot LookPublishSnapshot(std::map<std::string, std::string>* folders, const NodeIds* ids, const std::set<std::string>* only_folders,
                                                    const std::set<std::string>* excluded_folders, bool windowless = false);

// `told` runs each time a Profile that was unloaded in this run has been read again from what it last wrote: what was changed in it before its last window closed can be sent now.
void WhenClosedProfileIsRead(base::RepeatingClosure told);

// Whether a send speaks for the Profile of this folder with no window: it is loaded and its pins are kept, or its Preferences file was read and has the kept list (windowless in a snapshot).
bool WindowlessReadable(const std::string& folder, Profile* loaded);

// A line for each QA trace that is switched on (the joined computer's, the Hub's); nothing, and no object made, when neither is.
void TraceHomeEvent(base::DictValue line);

// Whether the record has `id` as a node this computer still has (not one it dropped, which the Hub has in the Trash or has since brought back).
bool HasLiveEntry(const crescent::sync::Published& published, const std::string& id);
// The first Space, by position, of the Hub's Profile `remote` ("" for none): the one a stand-in or a starter Space stands for. `held`: one another Profile here still has (moved on the Hub, not here yet) is never
// taken, one Hub id being one node.
std::string FirstHubSpace(const std::string& remote, const std::map<std::string, crescent::sync::HubNode>& hub, base::FunctionRef<bool(const std::string&)> held);

// A Profile of this browser (its folder in the user data directory) and the Hub Profile it is.
struct StandInProfile {
  std::string folder, remote;
};
// A Profile that lost its Spaces has a stand-in Home (workspace_registry.h: kSpaceStandInKey), never sent while it is untouched. Once the Hub's Profile has a Space, the stand-in becomes that one (the first the Hub
// has that the Profile does not have): ids and `record` are changed so that nothing of it is sent as a new Space (docs/plans/removals-without-questions.md, 7.9). The same on a joined computer (its linked Profiles)
// and on the computer that hosts the Hub (all its Profiles). True when `ids` or `record` changed: the caller saves the ids, then the record, and ends the round with nothing changed in the browser and nothing sent.
// `trace` gets the QA lines: each binding, and why a stand-in was not bound (once for each reason a folder gives).
bool BindStandIns(const std::vector<StandInProfile>& profiles, NodeIds& ids, const std::map<std::string, crescent::sync::HubNode>& hub, std::string& record, base::FunctionRef<void(base::DictValue)> trace);

// After a round: the orphans of the Profiles `profiles` (what is still under a Space, folder or split that is in the Trash with a mark: docs/plans/removals-without-questions.md, 7.4 point 4) are moved to
// their live place by the commands of RescueOrphans, which are made here through `call` (the Hub's "command" and "sync"), from the Hub's "tree" and "confirmedTree" and the record. `state` is what the
// caller keeps between calls (in memory only) and gets back. `waiting` is the number of orphans seen now: the caller looks again within a minute while there are some. Blocks: not on the UI thread.
struct RescueRun {
  size_t waiting = 0;
  size_t commands = 0;
  std::string error;
  crescent::sync::RescueState state;
};
RescueRun RescueOrphansNow(const crescent::sync::HubCall& call, const std::string& record_text, const std::set<std::string>& profiles, crescent::sync::RescueState state);

// How many pins the Profile has (what the snapshot would list of it: the pins its windows hold, the ones it keeps and an import's not made yet) and how many of them are Favorites, for the
// dialog that deletes it; nullopt for a Profile with no window open that the browser keeps no pins for (never opened since it started): not known, not 0.
std::optional<PinCounts> CountProfilePins(Profile* profile);

// The Profile's id for the Hub (its crescent.profile_id pref) as it is: "" until the Profile's id is settled (profile_id_service.h: the one place that makes or restores it, after looking at the file in the
// Profile's folder). A caller with "" waits or skips and asks again: it never goes on with an empty id.
std::string ProfileSyncIdOf(PrefService* prefs);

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
// Whether a Profile's saved tabs are still to come back by themselves after a crash: a window it has meanwhile does not show its open tabs.
bool SavedTabsStillToCome(Profile* profile);

}  // namespace crescent::phone_sync

#endif  // CRESCENT_PHONE_SYNC_COLLECTOR_H_
