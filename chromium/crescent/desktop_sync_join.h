// Copyright 2026 Crescent Authors. MIT License.
#ifndef CRESCENT_DESKTOP_SYNC_JOIN_H_
#define CRESCENT_DESKTOP_SYNC_JOIN_H_

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <map>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/no_destructor.h"
#include "base/memory/weak_ptr.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "crescent/keychain_retry_policy.h"
#include "crescent/replica_slots.h"
#include "url/gurl.h"

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
#include "crescent/sync_replica_service.h"  // PostToReplica and RunBeside hand it to tasks: every file that includes this one needs the whole type
#endif

namespace network {
class SharedURLLoaderFactory;
}

namespace os_crypt_async {
class Encryptor;
}

namespace crescent {

class HostedNetwork;
class SyncReplicaService;

// The isolated, manual QA enrollment surface. Browser Profile projection
// and automatic account enrollment are gated behind later implementation.
class DesktopSyncJoin {
 public:
  struct RemoteProfile {
    std::string id;
    std::string name;
  };
  struct RemoteNode {
    std::string id;
    std::string type;
    std::string parent;
    std::string label;
  };
  struct View {
    bool busy = false;
    bool hosted = false;
    // Hosted only: this Mac made the vault; the code of its Recovery Kit is still here, not saved by the person; what the service refused the outbox with ("" when nothing was refused).
    bool hosted_founder = false;
    bool hosted_kit_waiting = false;
    std::string hosted_stopped;
    bool last_pull_succeeded = false;
    std::string phase;
    std::string error;
    std::string route_error;
    std::string check_number;
    std::string vault;
    std::string host;
    // What the Hub's Bonjour TXT says for this pairing (`vh`, `h`): the hint of the vault and the Hub's device id. Not secret. A look for the Hub on the local network (hub_rediscovery.h) takes only
    // services that carry both as candidates.
    std::string bonjour_hint;
    std::string hub_device;
    std::string hub_public_key;  // public
    std::string local_profile;
    std::string remote_profile;
    std::string captured_pin;
    std::string capture_state;
    std::vector<RemoteProfile> profiles;
    std::vector<RemoteNode> nodes;
    int64_t cursor = -1;
    int64_t applied_cursor = -1;
    bool profiles_truncated = false;
    bool nodes_truncated = false;
    bool route_verified = false;
    bool test_hub = false;  // the manual QA enrollment only: the Hub said it is a test Hub when this computer paired
    int port = 0;
    int pending = 0;
    // The optional second route (a VPN address): the one this Mac verified, and what the Hub offered in the vault (end to end encrypted).
    bool vpn_verified = false;
    std::string vpn_host;
    int vpn_port = 0;
    bool hub_vpn_present = false;
    std::string hub_vpn_provider;
    std::string hub_vpn_host;
    // Does the Hub answer NOW? What this Mac's own pulls last said (vpn_route.h: Reach): unknown until a pull has finished since this pairing was opened, then the last one decides.
    // The routine once-a-minute pull leaves it as it was while it runs, so what the route rows say never flickers. `last_reached` is when the Hub last answered (kept across restarts
    // in the account's pairing record); null for never.
    enum class Reach { kUnknown, kAnswering, kSilent };
    Reach reach = Reach::kUnknown;
    base::Time last_reached;
  };
  static DesktopSyncJoin* Get();
  static bool QaEnabled();
  // Filesystem check for the host's MayBlock sequence. A pairing of ANY account on this Mac (a client folder, crescent/replica_slots.h) has no path to hosting: a Mac is either a
  // Hub or a joining Mac.
  static bool BlocksHosting();
  // This Mac holds a Hub of its own (its Crescent Sync folder has the Hub's vault or an enabled marker). Blocking: a worker.
  static bool HasHostDataOnDisk();
  // Whether anything on disk says that this computer syncs, or did and waits to join again: a Hub, a pairing of any account, one that was set aside, or what a rejoin keeps. A folder that cannot be listed may hold one.
  static bool AnySyncOnDisk();

  View view() const { return view_; }
  base::CallbackListSubscription Subscribe(base::RepeatingClosure callback);
  void StartIfEnabled();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  // Account onboarding checks the saved relationship before opening any replica.
  const std::string& account_relationship() const { return account_relationship_; }
  // Opens THIS ACCOUNT's pairing (crescent/replica_slots.h): the one `account_id` saved earlier, or a new one under its own client folder. Each account has its own, so another
  // account's pairing stays closed on disk while this one runs; if another account's was open, it is closed first (switching accounts). A pairing saved before accounts had slots,
  // whose owner this answer shows to be `account_id`, moves into the account's slot here. False: nothing is opened (the account's saved Hub is another one, or the id names no slot).
  bool UseAccountRelationship(const std::string& relationship, const std::string& account_id,
      scoped_refptr<HostedNetwork> hosted = {});
  void HostedAction(std::string action, std::string arguments,
                    base::OnceCallback<void(std::string)> done);
  // The account is signed out: its pairing is closed (stopped, the store released) and kept on disk, untouched, for when it signs in again. Another account's open pairing stays.
  void ReleaseAccount(const std::string& account_id);
  // A sign-out of `account_id` has started (held), or it failed (not held). While held, this account's open pairing publishes nothing but this computer's own open-tab commands, and
  // MacSync's round under way is given up. ReleaseAccount holds it too.
  void HoldPublishing(const std::string& account_id, bool held);
  bool publishing_held() const { return *publish_held_; }
  // Whose pairing is open here, "" when none is.
  const std::string& account_owner() const { return account_owner_; }
  // Following a moved library (hosted_follow.h): this account's pairing is closed and nothing of it is given up (unlike a sign-out, its open tabs stay where they are sent);
  // the next UseAccountRelationship opens it again.
  void CloseForFollow(const std::string& account_id);
  // The second half of a sign-out (ReleaseAccount): the pairing of `key` closes once this computer's open tabs were taken off the Hub.
  void CloseForSignOut(const std::string& key);
  // The account service says the Hub `account_id` joined no longer exists (or a different one is registered). Stops this account's join, deletes everything it saved (the replica
  // store and its markers, in its own client folder of the user data folder) and clears its record, so the Mac can host or join anew. `done(true)` runs once nothing is left;
  // `done(false)` if a file could not be removed (the record is then kept and the next check tries again). Never touches another account's pairing, the Hub's own files
  // or anything of a Profile.
  void ForgetAccountReplica(const std::string& account_id, base::OnceCallback<void(bool)> done);
  // The Hub Mac removed this Mac (the pairing's phase is "revoked"), and this is `account_id`'s own open pairing.
  bool IsRevokedFor(const std::string& account_id) const;
  // Joining again after the Hub Mac removed this Mac (CloudAccount::CheckRemovedByHub, when the person signs in again): the revoked pairing is closed and its client folder is set aside whole, as
  // "Crescent Retired Client <stamp>" in the user data folder (never deleted; the name is not a client folder's, so it blocks nothing), and the account's slot is cleared, so that the next
  // UseAccountRelationship pairs this Mac as a new one. Nothing of any Profile is touched. What the next pairing needs from the old one is written into its own client folder first: the
  // first-join marker and the Profile links (local Profile folder -> Hub Profile id; mac_sync_policy.h: kRelinkFile), which MacSync uses to link the same Profiles again by ID, never by name.
  // `done(true)` once the folder is aside and the record gone; `done(false)` (and nothing changed) when this is not the account's revoked pairing, or the folder could not be moved.
  void RetireRevokedAccountReplica(const std::string& account_id, base::OnceCallback<void(bool)> done);
  // Becoming the Hub (issue #274; crescent/hub_move.h): this account's pairing is closed and its whole client folder is set aside as "Crescent Retired Client <stamp>" (never deleted: the name is
  // not a client folder's, so it blocks nothing) and its slot is dropped. Safe to repeat: a folder that is already gone, with the slot too, is a success. `done(false)` (and nothing changed beyond the
  // pairing being closed) when the name is taken or the folder cannot be moved.
  void RetireForPromotion(const std::string& account_id, const std::string& stamp, base::OnceCallback<void(bool)> done);
  bool forgetting() const { return forgetting_; }
  bool shut_down() const { return shut_down_; }
  // ---- For MacSync (mac_sync.h) ----
  // Runs `task` on the replica's own sequence (after whatever is running there, never at the same time) with the open service and this pairing's client folder, then `reply` with its result
  // on the UI sequence. R must be default-constructible. False (and nothing runs) when no replica is open, or this Mac is quitting or its replica is being forgotten. A task that finds the
  // pairing cancelled returns R{}.
  template <typename R>
  bool PostToReplica(base::OnceCallback<R(SyncReplicaService*, base::FilePath)> task, base::OnceCallback<void(R)> reply) {
    if (!worker_ || shut_down_ || forgetting_ || !launched_ || !cancelled_) return false;
    runner_->PostTaskAndReplyWithResult(
        FROM_HERE,
        base::BindOnce([](SyncReplicaService* service, base::FilePath dir, base::OnceCallback<R(SyncReplicaService*, base::FilePath)> task,
                          std::shared_ptr<std::atomic<bool>> cancelled) -> R {
          if (*cancelled) return R{};
          return std::move(task).Run(service, std::move(dir));
        }, worker_.get(), ClientDirectory(), std::move(task), cancelled_),
        std::move(reply));
    return true;
  }
  // ---- For the move to and from Crescent Cloud (hosted_move.h) ----
  // Runs `task` on the replica's own sequence, after whatever is running there, with the open service when it is the one of `folder` and with null otherwise; then `reply` on the UI
  // sequence with its result.
  template <typename R>
  void RunBeside(const base::FilePath& folder, base::OnceCallback<R(SyncReplicaService*)> task, base::OnceCallback<void(R)> reply) {
    SyncReplicaService* open = worker_ && !shut_down_ && !forgetting_ && !folder.empty() && ClientDirectory() == folder ? worker_.get() : nullptr;
    runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(std::move(task), base::Unretained(open)), std::move(reply));
  }
  // `before` is run on the replica's sequence before anything here opens, moves or deletes a replica folder, so that a replica someone else holds open on it is closed first.
  void SetBeforeFolderUse(base::RepeatingCallback<void(const base::FilePath&)> before) { before_folder_use_ = std::move(before); }
  // MacSync's pull of a hosted replica reached the service or did not: the same "answering / silent" a Hub's pulls give the view.
  void RecordHostedPull(bool caught_up);
  // The sync origin of the open hosted replica, empty for a Personal Hub's.
  GURL hosted_origin() const;
  // The manual QA enrollment with a test Hub: the only Hub a test may edit or write to its trace (mac_sync_policy.h: IsTestHub).
  bool QaTestHub() const;
  // The folder of this pairing's replica (replica.sqlite, and what MacSync keeps beside it: published.json, ids.json).
  base::FilePath ClientDirectory() const;
  // The Profile folders each saved pairing's replica names as linked (synced_accounts.h: SavedLinks), by client folder, with or without an account signed in. Read on the
  // replica's own sequence: the open pairing is asked, and another's store (its lock is exclusive) is opened and closed again before anything else runs there.
  void ReadSavedLinks(std::vector<std::string> folders, base::OnceCallback<void(std::map<std::string, std::optional<std::vector<std::string>>>)> done);
#endif
  void Pair(std::string code);
  void CheckApproval();
  void CancelPairing();
  // The person asks the Hub again: that it turned this Mac away is over.
  void ForgetDenial() { if (view_.error == "PAIRING_DENIED") view_.error.clear(); }
  void SyncNow();
  // The typed address (Settings > Hub address > Change): when it proves to be this account's own Hub it becomes the first route and is saved. Asked for while another action runs (a pull
  // against a Hub that does not answer holds this several seconds), it waits for that action's answer instead of being dropped.
  void VerifyRoute(std::string endpoint);
  // The Hub may have moved (hub_rediscovery.h): a candidate address from Bonjour. Checked like VerifyRoute, plus hello (it must name the Hub key this Mac pinned); kept as the first route, and saved,
  // only when it proves to be this account's own Hub, and the pull that follows is asked for at once. `done` runs with "" on success, else the sync core's code (NO_ANSWER, NOT_THIS_HUB,
  // NO_PRIVATE_ROUTE), "BUSY" when another action is under way (ask again), or "UNAVAILABLE" (no pairing that syncs). A refusal is never shown as a sync error: it is a stranger's address.
  // `interface_index` (0: any) is the network interface the address was found on: the proof and the first signed call leave by that one only (an address that two overlapping networks share is asked where it
  // was found). `guard` (called on the worker, so it must be thread safe) lets the caller withdraw while the probe runs, atomically with the save (DesktopReplica::AdoptRoute): a withdrawal before the
  // commit makes the answer CANCELLED, with nothing changed; one that comes after finds the route saved.
  void AdoptRoute(std::string host, int port, uint32_t interface_index, std::function<bool(const std::function<void()>&)> guard, base::OnceCallback<void(std::string)> done);
  // The Hub's VPN address, checked from this Mac: contacts it and keeps it as the second route only when it proves to be this account's own Hub (the same check VerifyRoute makes).
  // `done` runs with "" on success, else the sync core's code (NO_ANSWER, NOT_THIS_HUB, NO_PRIVATE_ROUTE), "BUSY" when another action is under way, or "UNAVAILABLE".
  void VerifyVpn(std::string host, int port, base::OnceCallback<void(std::string)> done);
  // Forgets the verified VPN route. Asked for while another action runs (a verification, most often), it waits for that action's answer instead of being dropped.
  void ClearVpn();
  void Resume();
  void Disconnect();
  void BindQaProfile(std::string local_profile, std::string remote_profile);
  void ConfirmQaProjection(std::string local_profile, int64_t cursor);
  void CaptureQaPin(std::string local_profile, std::string event_id);

 private:
  void ReadSavedLinksWith(std::vector<std::string> folders, base::OnceCallback<void(std::map<std::string, std::optional<std::vector<std::string>>>)> done,
                          scoped_refptr<os_crypt_async::Encryptor> encryptor);
  friend class base::NoDestructor<DesktopSyncJoin>;
  enum class Action { kOpen, kPair, kApproval, kCancelPairing, kSync, kRoute, kFind, kVpn, kVpnClear, kHosted, kBind, kConfirm, kCapture };
  struct Request {
    Action action = Action::kOpen;
    std::string code{};
    std::string local_profile{};
    std::string remote_id{};
    std::string event_id{};
    std::string hosted_action{};
    std::string hosted_arguments{};
    int64_t cursor = -1;
    std::string host{};
    int port = 0;
    std::string device_name{};  // kPair: what the Hub Mac's device list calls this Mac
    uint32_t interface_index = 0;  // kFind: the interface the address was found on
    std::function<bool(const std::function<void()>&)> guard{};  // kFind: whether the look that found the address is still the current one, and the commit made under that question (asked on the worker)
    // kAgain: a person asked for this step (a pairing code typed, an address checked, Resume), so a Keychain that refused the browser is asked again for it (keychain_retry.h). The pulls and checks
    // that repeat on timers never ask: a refusal would be asked about again and again.
    keychain_retry::Ask ask = keychain_retry::Ask::kQuietly;
  };

  DesktopSyncJoin();
  ~DesktopSyncJoin();
  void Act(Request request);
  void OnEncryptor(Request request,
                   scoped_refptr<os_crypt_async::Encryptor> encryptor);
  void OnResult(Action action, std::string result, std::string status);
  void Shutdown();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  // Stops whatever is open and forgets this run's state (nothing on disk changes). The next UseAccountRelationship opens a pairing again.
  void CloseActive();
  void WarnBeforeFolderUse(const base::FilePath& folder);
  // The second half of RetireRevokedAccountReplica, once the old pairing's links have been read (`links_answer`: the replica's answer, "" when they could not be).
  void SetAsideRevoked(base::OnceCallback<void(bool)> done, std::string account_id, std::string key, std::string folder, std::string next_folder, std::string relationship, bool legacy,
                       std::string links_answer);
  // QA only (--crescent-join-hub-qa-pair=<file>): pairs with the code in the file, checks for the approval and finishes the first pull, so that a test can join a Hub with no one at Settings.
  void QaPairStep();
  // This run's pairing as saved in Local State, if any.
  std::optional<cloud::ReplicaSlot> SavedSlot() const;
  void RecordPairing();
  void RecordReached();
  // Starts the clear ClearVpn could not start while another action ran, once none is running.
  void RunWaitingClear();
  // Starts the typed address VerifyRoute could not start while another action ran, once none is running.
  void RunWaitingRoute();
#endif

  View view_;
  base::RepeatingClosureList callbacks_;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  scoped_refptr<base::SequencedTaskRunner> runner_;
  std::unique_ptr<SyncReplicaService, base::OnTaskRunnerDeleter> worker_;
  bool worker_can_seal_ = false;  // the worker was made with an Encryptor that holds a key: a worker made without one is made again as soon as one can be had
  std::shared_ptr<std::atomic<bool>> cancelled_;
  // Shared with the open pairing's worker (SyncReplicaService): a new one for each pairing, so a closed pairing's last task keeps its own.
  std::shared_ptr<std::atomic<bool>> publish_held_ = std::make_shared<std::atomic<bool>>(false);
  base::RepeatingCallback<void(const base::FilePath&)> before_folder_use_;
  base::CallbackListSubscription on_terminating_;
  std::string account_relationship_;
  std::string account_owner_;
  scoped_refptr<HostedNetwork> hosted_;
  base::OnceCallback<void(std::string)> hosted_done_;
  // The pairing that is open: its slot key (the account's) and the client folder it lives in (under the user data folder).
  std::string slot_key_;
  std::string folder_ = cloud::kLegacyClientFolder;
  base::OnceCallback<void(std::string)> vpn_done_;
  // AdoptRoute's answer, and what the view said was wrong before it ran (a refusal of a stranger's address is no sync error: the earlier text stays).
  base::OnceCallback<void(std::string)> find_done_;
  std::string error_before_find_;
  // A typed address asked for while another action ran: it runs when that action's answer is in (RunWaitingRoute).
  bool route_waiting_ = false;
  std::string route_waiting_host_;
  int route_waiting_port_ = 0;
  // A ClearVpn asked for while another action ran: it runs when that action's answer is in (RunWaitingClear).
  bool vpn_clear_waiting_ = false;
  base::RepeatingTimer qa_pair_timer_;
  bool qa_pair_read_ = false;
  bool launched_ = false;
  bool forgetting_ = false;
  bool signing_out_ = false;  // ReleaseAccount took this computer's open tabs off the Hub and the pairing has not closed yet
  bool abandon_set_aside_ = false;  // the account signed out while its removed pairing was being set aside (SetAsideRevoked gives it up)
  bool shut_down_ = false;
  base::WeakPtrFactory<DesktopSyncJoin> weak_{this};
#endif
};

}  // namespace crescent

#endif  // CRESCENT_DESKTOP_SYNC_JOIN_H_
