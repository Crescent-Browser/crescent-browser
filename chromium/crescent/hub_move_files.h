// Copyright 2026 Crescent Authors. MIT License.
// The disk work of changing which side of sync this computer is on, shared by the move of the Hub between two computers (hub_move.cc) and the move to and from Crescent Cloud
// (hosted_move.cc): what each step of the demote and of the swap reads and writes (hub_move_policy.h). Every step is safe to repeat. The functions that take a path block: a worker
// sequence only. The ones that take Local State run on the UI sequence.
#ifndef CRESCENT_HUB_MOVE_FILES_H_
#define CRESCENT_HUB_MOVE_FILES_H_

#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "crescent/hub_move_policy.h"

class PrefService;

namespace crescent::hub_move {

inline constexpr char kHubFolder[] = "Crescent Sync";
inline constexpr char kRecordsDone[] = "records.done";  // written last after the records are copied into the staged client folder

bool WriteWhole(const base::FilePath& path, const std::string& text);
// The client folder of an account's pairing (replica_slots.h).
std::string ClientFolderOf(const std::string& account);
// The folders under `user_data` that hold, or may hold, a Hub store this computer has had: `Crescent Sync/` and every retired Hub. Read for the vault's hosted history.
std::vector<base::FilePath> HubStoreFolders(const base::FilePath& user_data);

// The Hub Profiles of this computer's Hub as links of a joined computer, JSON [{"local","remote"}]: the Profile folders the Hub's host knew that still exist, minus the ones the person
// deleted or kept out. nullopt when the lists cannot be read (or are damaged): no link is made on a guess.
std::optional<std::string> LinksOfHub(const base::FilePath& user_data);

// The local folders of the links a replica answers ({"ok":true,"links":[{"local","remote"}]}); empty for anything else.
std::vector<std::string> LinkedFolders(const std::string& links_json);

// What a new Hub keeps beside its stores.
struct HubRecords {
  base::FilePath client_dir;   // this computer's joined folder: published.json and ids.json are carried from it
  std::string links_json;      // the pairing's links, as the replica answers them: {"ok":true,"links":[{"local","remote"}]}
  // Linked folders that are no Profile of this browser any more (deleted here, not let go of yet): left out, and out of the record, as letting go of them would have done.
  std::set<std::string> gone_folders;
  // The vault as the replica shows it (its "tree" answer), "" to keep `devices` as it is: the names under `devices` there are newer than an earlier Hub's list.
  std::string vault_tree;
  std::string devices;         // the earlier Hub's devices.json text, "" when there is none
  std::string deleted;         // its deleted-profiles.json text, "" when there is none
  std::string own_device;      // this computer's device id: left out of the labels, since it is the Hub
  std::string previous_hub;    // the device that was the Hub, "" when no computer was
  std::string previous_name;   // what it is called
  std::string previous_platform;  // "windows" when it said so, "" for a Mac
  int port = 0;                // the port the Hub tries first, 0 when none was reserved
};
// Writes them into the staged Hub folder, the mark that the folder is whole last. False when one could not be written or the links could not be read.
bool WriteStagedHubRecords(const base::FilePath& staged, const HubRecords& records);

// ---- The demote ----
// The markers of a joined computer's pairing in `partial` (which holds its replica.sqlite), the Hub's held lists carried back into it, and then its name `staging`: a staging folder that
// exists is a whole one. A failure leaves `partial` where it is.
bool FinishStagedClient(const base::FilePath& hub, const base::FilePath& partial, const base::FilePath& staging, const base::FilePath& user_data, const std::string& relationship);
// What the Hub last told its browser and the ids it knows, beside the staged replica, so that the joined computer's first round sends nothing it should not.
bool CopyHubRecords(const base::FilePath& hub, const base::FilePath& staging);
bool PlaceStagedClient(const base::FilePath& staging, const base::FilePath& client);  // never written over
bool SetHubAside(const base::FilePath& hub, const base::FilePath& retired);        // moved whole, never deleted; true when there is nothing to move
DemoteDisk ReadDemoteFiles(const base::FilePath& user_data, const std::string& move_id, const std::string& stamp, const std::string& account);
void ReadDemotePrefs(PrefService* local_state, const std::string& account, const std::string& relationship, DemoteDisk* disk);
// kWriteSlot, kClearOwner and kClearVpn.
bool DemotePrefStep(PrefService* local_state, DemoteStep step, const std::string& account, const std::string& relationship);

// Whatever holds the name the new Hub takes is set aside whole, never deleted: as `aside`, or with a number after it when that is taken. True when nothing holds it any more.
bool SetAsideFolder(const base::FilePath& hub, const base::FilePath& aside);
// Whether `hub` holds a Hub's stores, not only record files.
bool HoldsHubStores(const base::FilePath& hub);
// ---- The swap ----
SwapDisk ReadSwapFiles(const base::FilePath& user_data, const std::string& account, const std::string& staged, const std::string& stamp);
void ReadSwapPrefs(PrefService* local_state, const std::string& account, SwapDisk* disk);
// The Profiles this computer made for Hub Profiles and had not linked, the pairs a rejoin kept and the ones kept on it only are in the client folder that was set aside: their lists go into
// the staged Hub folder first, so that they are in `Crescent Sync/` from the moment it exists; then the folder takes the name. False while `Crescent Sync/` still exists.
bool PlaceStagedHub(const base::FilePath& staged, const base::FilePath& hub, const base::FilePath& retired_client);
bool WriteEnabledMark(const base::FilePath& hub);
// kSetOwner and kClearVpn.
bool SwapPrefStep(PrefService* local_state, SwapStep step, const std::string& account);

}  // namespace crescent::hub_move

#endif  // CRESCENT_HUB_MOVE_FILES_H_
