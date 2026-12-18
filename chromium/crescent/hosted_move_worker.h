// Copyright 2026 Crescent Authors. MIT License.
// The half of the move to and from Crescent Cloud that blocks: it owns the core's driver (HostingMove, native/core/sync/hosting_move.h) and is its host (HostingMoveHost).
// hosted_move.h is the other half, on the UI sequence.
//
// Threading and ownership. One Worker is made and used on one sequence only, the one DesktopSyncJoin keeps its replica on (MayBlock, base sync primitives). The driver, its own
// record store, every store it is given and every call into it are on that sequence. What it shares with others:
//  - a running Hub, which its listener and the settings pages use from the Hub's own thread: every use of it here is inside HubLoan::Use, which holds the Hub's lock, and the lock
//    is let go only while this sequence waits for the network or for the accounts service;
//  - a Hub this computer has stopped being: opened here (SyncHubService::OpenForMove) and used by nobody else;
//  - the replica: DesktopSyncJoin's own open one, used here on its own sequence (SyncReplicaService::Lend), or one the Worker opens on a folder DesktopSyncJoin does not hold. The
//    host has that one closed (DropOwnReplica) before anyone else opens the folder.
// The driver keeps handles of the crypto provider that holds the Hub's or the replica's keys, so it is used only while that owner is lent to it, and made again when the owner,
// the account, the installation or the service changes. Its record survives all of that.
#ifndef CRESCENT_HOSTED_MOVE_WORKER_H_
#define CRESCENT_HOSTED_MOVE_WORKER_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/task/sequenced_task_runner.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "crescent/hosted_move_policy.h"
#include "crescent/sync_hub_service.h"
#include "crescent/sync_replica_service.h"

namespace crescent::hosted_move {

// Free space for something the person wants kept on the volume of `path`, from what macOS says about it; -1 when the volume does not say. Blocks. The move asks it, and so does the check
// made before a move home is asked for (plan_end.h).
int64_t VolumeFreeBytes(const base::FilePath& path);

// The folder of the driver's own record, under the user data directory: nothing else is in it, and no step of a move touches it.
inline constexpr char kRecordFolder[] = "Crescent Hosted Move";

// One request to the accounts service as `account`, made on the UI sequence: `done(status, body)`, status 0 when nothing answered or the account is not signed in.
using AccountsCall = base::RepeatingCallback<void(const std::string& account, const std::string& method, const std::string& path, const std::string& body,
                                                  base::OnceCallback<void(int, std::string)> done)>;
// The Profile links of this computer's Hub as JSON [{"local","remote"}] (hub_move_files.h: LinksOfHub), nullopt when they cannot be read. Blocks.
using LinksReader = base::RepeatingCallback<std::optional<std::string>()>;

// What one call is given, all of it gathered on the UI sequence.
struct StepInput {
  enum class Command { kStatus, kStep, kStartUpload, kStartHome, kCancel, kRetry, kKitSaved, kClear };
  Command command = Command::kStep;
  int64_t choice_version = 0;         // of kStartHome: an automatic move home
  std::string account, installation;  // the signed-in account the driver is made for ("" when none) and this installation
  bool upload = false;                // the direction of the move
  bool role_taken = false;            // this computer has taken up its new role: the staged folders are no longer the driver's
  bool hub_move = false;              // a move of the Hub between two computers is under way here
  scoped_refptr<HubLoan> loan;        // the running Hub; null when none runs
  base::FilePath retired_hub;         // where the Hub is once this computer stopped being it; empty before that
  base::FilePath client_folder;       // the replica's folder, of a move home
  base::FilePath kept_hub;            // the Hub this computer was before an upload, empty when none
  scoped_refptr<const os_crypt_async::Encryptor> encryptor;
  scoped_refptr<HostedNetwork> network;  // the sync service; null: nothing can be sent
};

struct StepOutput {
  bool ok = false;          // false: the driver could not be asked (its record cannot be opened), and `answer` says nothing
  Answer answer;
  std::string refused;      // the driver's code when it refused the command
  bool hub_fenced = false;  // the Hub of an upload takes no writes (it is frozen, or moved)
  std::string kit_code, kit_file;
};

// What the records of a new Hub need from the replica of a move home (hub_move_files.h: HubRecords).
struct ReplicaFacts {
  bool ok = false;
  std::string links_json;  // SyncReplicaService::Links
  std::string device;      // this computer's device id
  std::string tree;        // the vault as it shows it: the device names in it are newer than a kept Hub's
};

class Worker {
 public:
  struct Config {
    base::FilePath user_data;
    scoped_refptr<base::SequencedTaskRunner> ui;
    AccountsCall accounts;
    LinksReader links;
    std::shared_ptr<std::atomic<bool>> cancelled;  // set as the browser quits: every wait gives up
  };
  explicit Worker(Config config);
  ~Worker();
  Worker(const Worker&) = delete;
  Worker& operator=(const Worker&) = delete;

  // One command, or one bounded piece of the move. `shared_replica` is DesktopSyncJoin's open replica of `input.client_folder`, or null.
  StepOutput Run(const StepInput& input, SyncReplicaService* shared_replica);
  // Read from the replica of `input.client_folder`, the shared one or this Worker's own.
  ReplicaFacts ReadReplica(const StepInput& input, SyncReplicaService* shared_replica);
  // Closes the driver and everything opened here: before the host moves a folder, and once the move is over. The next Run opens what it needs.
  void Close();
  // The replica this Worker opened on `folder`, closed: someone else is about to use the folder.
  void DropOwnReplica(const base::FilePath& folder);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace crescent::hosted_move

#endif  // CRESCENT_HOSTED_MOVE_WORKER_H_
