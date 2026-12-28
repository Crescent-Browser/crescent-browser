// Copyright 2026 Crescent Authors. MIT License.
// Phone sync for the whole browser (issues #66-#68): the owner of the Hub service (crescent/sync_hub_service.h) and the state Settings shows. One Hub per browser, in
// <user data directory>/Crescent Sync, off until the person turns it on in Settings > Account; once on, it starts with the browser and stays until turned off. Nothing runs, listens
// or advertises before that.
//
// All of this is on the UI thread; the service's blocking work (opening files, a bind, waiting for its thread) is on a task runner of its own, and what its thread reports (a
// phone asking to join) is posted back here.
#ifndef CRESCENT_PHONE_SYNC_H_
#define CRESCENT_PHONE_SYNC_H_

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <deque>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/power_monitor/power_observer.h"
#include "base/task/sequenced_task_runner.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "build/build_config.h"
#include "chrome/browser/profiles/nuke_profile_directory_utils.h"
#include "net/base/network_change_notifier.h"
#include "crescent/held_folders.h"
#include "crescent/hub_claim.h"
#include "crescent/hub_link_policy.h"
#include "crescent/keychain_retry_policy.h"
#include "crescent/mass_removal_policy.h"
#include "crescent/other_computers_rules.h"
#include "crescent/own_copy.h"
#include "crescent/unplaced_policy.h"
#if BUILDFLAG(IS_WIN)
#include "crescent/windows_firewall_policy.h"
#endif
#include "crescent/phone_sync_collect.h"
#include "crescent/phone_sync_model.h"
#include "crescent/phone_sync_gate.h"
#include "crescent/profile_delete_policy.h"

namespace os_crypt_async {
class Encryptor;
}

namespace crescent {
class HubLoan;
class OtherComputersFeed;
}

namespace crescent::phone_sync {

// Whether this computer shares its open tabs and what it is called (docs/device-open-tabs.md): ONE choice for the whole browser, whichever of a Hub computer and a joined one it is (a move of the
// Hub changes that, never the choice). It is kept in <user data>/Crescent Share/share.json (phone_sync_collect.h: kShareFolder), outside the folder a move of the Hub swaps. The file is read once;
// the person's choices after that are held in memory (ShareState) and written, in order, on one sequence, so that a read that is late never undoes a choice and a write that fails can be told.
// Settings turns its controls off until the file has been read. On by default (no file).
class ShareStore {
 public:
  enum class Change { kLoaded, kChosen, kSaved };
  static ShareStore* Get();
  // Starts reading the file, once.
  void EnsureLoaded();
  bool loaded() const { return state_.loaded(); }
  // (with the name the system has for this computer, as it was when the browser started)
  ShareSettings settings() const {
    ShareSettings out = state_.settings();
    out.system_name = system_name_;
    return out;
  }
  // The last write failed: the choice holds until the browser quits, and Settings says it was not kept.
  bool write_failed() const { return state_.write_failed(); }
  void SetOpenTabs(bool share);
  void SetName(const std::string& name);
  base::CallbackListSubscription Subscribe(base::RepeatingCallback<void(Change)> callback) { return callbacks_.Add(std::move(callback)); }

 private:
  friend class base::NoDestructor<ShareStore>;
  ShareStore();
  ~ShareStore();
  void Write(const std::string& text);
  void OnRead(std::optional<std::string> text);
  void OnWritten(uint64_t write, bool ok);
  ShareState state_;
  std::string system_name_;
  bool loading_ = false;
  uint64_t writes_ = 0;
  scoped_refptr<base::SequencedTaskRunner> runner_;  // every read and write of the file, in the order they were asked
  base::RepeatingCallbackList<void(Change)> callbacks_;
  base::WeakPtrFactory<ShareStore> weak_{this};
};

// What a deleted Profile's purge is waiting for, as PurgeNow says it (publisher.h: PurgeWait), kept whole: the reason (NOT_TRASHED, TOO_SOON, DEVICE, SETTLING, IN_USE, COMPACTING, FILES, CHANGED,
// UNATTRIBUTED), the devices (ids) that hold it up (a phone that has not read past the trash, or that still has an open tab, SPEC 6.10, under a Space of the Profile) and the nodes (ids) that
// do. Settings can name the computer or phone from it (the devices' labels are in the tree's `devices` collection); nothing shows it yet.
struct PurgeHold {
  std::string profile, reason;
  std::vector<std::string> devices, nodes;
  bool operator==(const PurgeHold&) const = default;
};

struct View {
  enum class Kind { kOff, kStarting, kOn, kError };
  Kind kind = Kind::kOff;
  std::string error;                 // the service's code, when kError
  int port = 0;                      // what the Hub listens on, when kOn
  bool advertising = false;          // visible over Bonjour (the Hub asked for it and the responder accepted)
  int bonjour_error = 0;             // the responder's code when it refused (BonjourNote says what to tell the person)
  std::string pairing_url;           // while a pairing code is showing
  std::u16string firewall;           // (Windows) that Windows Firewall keeps other devices from the Hub, one line; "" when it does not, or nobody can tell
  std::optional<Request> request;    // a phone that asked to join, waiting for the person
  std::string kit;                   // the Recovery Kit to show until the person confirms they saved it
  bool recovery_kit_saved = false;
  std::vector<Device> phones;        // the paired phones
  std::u16string message;            // the outcome of the last thing the person did, one line
  std::u16string notice;             // something the person must be told that stays until they dismiss it (a delete went on with phone sync behind)
  std::vector<mass_removal::Held> held;  // removals that wait for the person's answer (mass_removal_policy.h): what a phone or another Mac removed, or what this Mac would send
  std::vector<std::string> unplaced;     // lines for Profiles that are syncing but not getting everything a phone or another Mac made (unplaced_policy.h)
  std::vector<PurgeHold> purge_holds;    // what each deleted Profile's purge waits for, as of the last look that finished without an error (stored only: no UI reads it yet)
};

// Whether this computer can be the Hub: a Mac, or a Windows PC (where the person may still have to let it through Windows Firewall, windows_firewall.h, and where the Hub
// runs only while the browser does). Whether a computer may join one is another question (sync_client_available.h: MayJoin).
bool PhoneSyncAvailable();

class PhoneSync : private ProfileDeletionObserver, private net::NetworkChangeNotifier::NetworkChangeObserver, private base::PowerSuspendObserver {
 public:
  static PhoneSync* Get();
  // A line for the QA trace (the browser's own parts that are not in this class: a first Space made, a stand-in bound). Nothing unless the QA switch is set.
  void Trace(base::DictValue event) { Qa(std::move(event)); }
  // The Profile folders a Hub computer must not read for publishing (held pairs, a damaged list, a Hub link under way): the site icon pass leaves them out as the
  // publish does (mac_sync_policy.h, "Held folders"). Empty on a computer that is not the Hub.
  std::set<std::string> FoldersNotToRead() const { return ExcludedFolders(); }
  // The Profile in `folder` holds another account's library, so this computer's Hub leaves it alone (synced_accounts.h: FoldersKeptFromHub).
  bool KeptFromHub(const std::string& folder) const { return FoldersOfAnotherAccount().contains(folder); }
  // The last window of a Profile was closed: what was changed in it is sent now (settings_services.cc: the close watch).
  void WindowClosed() {
    if (!publish_check_.IsRunning()) return;
    publish_gate_.Urge();
    next_look_ = base::TimeTicks();  // (whatever the last look cost)
    PublishTick();
  }
  // What the sends of this run proved, for what Settings says of each Profile: those one has spoken for, those with a change that waits for a window, and whether something is not sent yet.
  const std::set<std::string>& SentProfiles() const { return sent_profiles_; }
  const std::set<std::string>& HeldProfiles() const { return held_profiles_; }
  const std::set<std::string>& UnsentProfiles() const { return unsent_profiles_; }  // (the Hub's ids) whose library is not sent yet, as the last look or send found it
  // The Hub's ids of the browser's nodes, as the last round left them.
  const NodeIds& node_ids() const { return node_ids_; }
  // The same, or null while they are not known: before the first round of a run has looked at them, or when they are lost.
  const NodeIds* known_node_ids() const { return ids_checked_ && !node_ids_.lost() ? &node_ids_ : nullptr; }

  View view() const { return view_; }
  base::CallbackListSubscription Subscribe(base::RepeatingClosure callback) { return callbacks_.Add(std::move(callback)); }

  // At launch, when phone sync was turned on: starts the Hub. A no-op otherwise.
  void StartIfEnabled();
  // Settings: turns phone sync on (founding the vault the first time) or off (the vault and its keys are kept; only the listening stops).
  // TurnOff does nothing while Local State names an account as the owner of the Hub on this Mac: the Hub of an account is never turned off by the person (owner decision 2026-12-06,
  // mac_sync_policy.h: OffersTurnOff). StartIfEnabled starts such a Hub even when an earlier build's Turn Off had removed the mark (mac_sync_policy.h: StartsHubAtLaunch).
  // TurnOn is the person's choice (Settings: Turn On and Try Again; Welcome: Use this Mac as my Hub and its Try again): when the Keychain refused the browser, macOS is asked again now, once, so
  // its prompt shows again (keychain_retry_policy.h). TurnOnQuietly is for a start nobody asked for (the next launch, a step of a move): it never asks the Keychain anything of its own.
  void TurnOn();
  void TurnOnQuietly();
  // What the card says now (the old Hub was retired, and where its files are) is still said after the next start.
  void CarryNoteToNextStart() { carried_note_ = view_.message; }
  void TurnOff();
  // A start that never finishes: lets it go and puts the Hub back to Off (its directory is left as it is), so a new start or ParkUnfinishedHost can follow. The start's late answers are
  // ignored, and a service it may still open is stopped on the Hub's sequence. False when no start is under way (or the Hub is being stopped or the browser is quitting).
  bool CancelStart();
  // Stop an unconfirmed vault and move it aside intact before releasing its claim.
  void ParkUnfinishedHost(std::string relationship, base::OnceCallback<void(bool)> done);
  // The person chose to give this Mac's own Hub up so that it can join the Hub of another Mac (Welcome: "Retire the old Hub"): stops it and moves its whole folder aside
  // as "Crescent Retired Hub <stamp>" next to it, vault, keys, paired phones and Recovery Kit state intact. Unlike ParkUnfinishedHost this also takes a FINISHED Hub, because
  // the person decided; nothing is deleted. `done(true)` once the folder is moved (or there was nothing to move). Refused (false) while a start, a stop or the kit
  // confirmation is under way, or when the archive name already exists.
  // `record` (synced_accounts.h: HubSetAsideRecord) is written into the folder before it is moved, and travels with it; a record that cannot be written leaves the Hub where it is.
  // A Hub that was on and could not be moved is started again.
  void RetireHub(base::OnceCallback<void(bool)> done, std::string record = std::string());
  // Settings opened or came back: reads what may have changed while it was closed (phones, the responder).
  void Refresh();
  void NewPairingCode();
  void CancelPairing();
  // The code showing goes to the clipboard, and is taken off it again when it ends (used, expired, cancelled, the Hub stopped, quit) if it is still there (own_copy.h).
  void CopyPairingCode();
  void Approve();
  void Deny();
  void ConfirmKit();
  void ConfirmKitWithReply(base::OnceCallback<void(bool)> done);
  void Revoke(const std::string& device);
  // (Whether this computer shares its open tabs, and its name, are ShareStore's: the same for a Hub computer and a joined one.)
  // Linking a device through the person's Crescent account (crescent/cloud_account_policy.h). A one-time pairing code made for a device signed
  // in to the same account as a Profile here. The device that uses it is let in by the person, in the small window that opens here by itself (join_prompt.h; owner decision 2026-12-19, before
  // that it was let in without asking) or in Settings. The code ends after kLinkCodeLife when nothing used it. `done` gets the attempt's id and the code, or nullopt when none can be made now (phone sync off, a code the person is
  // showing or asked for, a link code already out, the Recovery Kit not saved yet).
  void MintLinkCode(const std::string& phone_name, base::OnceCallback<void(uint64_t attempt, std::optional<std::string>)> done);
  // Ends that attempt's code if it is still the one out and no phone has used it (the request ended, the Profile signed out). A later attempt,
  // or the person's own code, is never touched.
  void EndLinkCode(uint64_t attempt);
  // The person turned such a device away and it may not ask again yet (phone_sync_model.h: TurnedAwayFor); the names of those, for Settings; and the person's "let them ask again".
  bool TurnedAway(const std::string& device) const;
  bool AnyTurnedAway() const;
  void LetTurnedAwayAsk();
  // The optional VPN route (crescent/hub_routes.h): writes this Hub's address on a VPN into the vault's `settings` collection (key "hub.vpn"), or removes it. It is sealed with the vault key like
  // everything the vault holds, so only a paired Mac or phone reads it and the account service never sees it. `done` runs with whether the Hub took the change (false: phone sync is not on).
  void PublishVpnRoute(const std::string& provider, const std::string& host, base::OnceCallback<void(bool)> done);
  // The Hub says which Profile hosts it and what this Mac is called (the `settings` record "hub.mac", mac_sync_policy.h), so that a joined Mac links the Profile signed in to the account to that
  // Profile. Written again whenever it differs from what was last written; a no-op while no Profile can be named (none or several signed in) or while it has not changed.
  void PublishHubMac();
  void WriteHubMac(uint64_t hub_generation, std::string name, std::string profile);
  void RetractVpnRoute(base::OnceCallback<void(bool)> done);
  // ---- Deleting a Profile (crescent/profile_delete_view.cc; docs/plans/profile-delete-and-snooze-integration.md) ----
  struct Deletion {
    base::FilePath path;
    std::string id;      // the Profile's crescent.profile_id: its node id for the core
    std::string folder;  // its folder's name in the user data directory
  };
  // Step 0: sends the browser's state and waits for it to go through (as many passes as the publisher has ops, at most three, and kSendTries tries), then runs `done` with what to do:
  // kGoOn (it went through, or phone sync is off, or the record cannot be read and the delete replaces it) or kGoOnBehind (it keeps failing: the delete goes on, and the person is told) and the error.
  using SendDone = base::OnceCallback<void(BeforeDelete, const std::string& error)>;
  // `deleted`: the Profile that goes. Its pins have to be read for the send to count.
  void SendBeforeDeletion(base::FilePath deleted, SendDone done);
  // Just before webui::DeleteProfileAtPath: the Profile is about to be deleted by the person. `outcome` runs once, true when the deletion became certain (it was handed to the core:
  // ForgetDeletedProfile, once the list of deleted Profiles has the id) and false when it was called off (a page answered "Leave site?" with Stay; a send follows).
  void ExpectDeletion(Deletion deletion, base::OnceCallback<void(bool deleted)> outcome);
  // Before the delete is started: the Profile goes on the host's list of deleted ones, on disk, and `then` runs with whether it is there, so that Chromium's record of the deletion can never be on
  // disk without the host's. When it could not be written (`then(false)`) the delete is not started. The entry comes off again if the deletion is called off.
  void NoteDeletionBeforeIt(Deletion deletion, base::OnceCallback<void(bool listed)> then);
  // Whether the folder holds a Hub Profile's id and is neither linked nor Hub-owned (a pending or rejoin pair, a guarded kept-apart folder, or, while the lists cannot be read, a folder the Hub does not
  // know: mac_sync_policy.h, the invariant): its deletion sends no id to the Hub's list of deleted Profiles. Only asked once the lists are loaded (WhenFoldersLoaded): until then nothing is judged.
  bool IsHeldFolder(const std::string& folder) const;
  // The delete was not started after all (something arrived since the person confirmed): the entry made for it comes off the list.
  void AbandonDeletion(const Deletion& deletion);
  // Whether another folder holds the Profile id (copy of a folder): one function for the press, the moment a deletion is certain and the recovery at start (other_computers_rules.h: HeldByAnotherFolder).
  crescent::other_computers::IdHeld IdHeldElsewhere(const std::string& id, const std::string& folder);
  static constexpr int kClaimTries = 30;               // looks (2 s apart) a deletion waits for the other folders to be read
  std::map<base::FilePath, int> claim_tries_;
  // A Space is being moved to another Profile (it is in both Profiles' registries for a moment): nothing is sent, applied, forgotten or purged until it has finished or failed. Each move has its
  // own token (Begin returns it, End gives it back), so that one that gives up does not release another; a token no one gives back is let go after a minute.
  uint64_t BeginSpaceMove();
  void EndSpaceMove(uint64_t token);
  // Whether a Space or row move holds sync still now (both roles ask: the joined computer sends and applies nothing meanwhile, as the Hub's own role). `on_ended` runs when the last hold is let go (given back, or
  // after the minute): the joined computer then looks again at once.
  bool SpaceMoveUnderWay() const { return !space_moves_.empty(); }
  uint64_t SpaceMovesBegun() const { return last_move_token_; }  // (one that began and ended while something was waited for)
  void SetSpaceMovesEnded(base::RepeatingClosure on_ended) { space_moves_ended_ = std::move(on_ended); }
  // The move is final: the Space's Hub ids go with it to the receiving Profile, in the ids of the role this computer has (a joined computer's: MacSync::NoteMovedSpace). `done` (when given) runs with how that ended: kSaved when the ids file, read back, holds them; kUnreadable when the file
  // cannot be read. It does not run while the file is still being read (phone sync starting), so the caller bounds its wait.
  // `claim` (when given) is taken as the ids are written: a caller that gave the move up meanwhile has none written later, while sync goes on.
  void NoteMovedSpace(MovedSpace moved, base::OnceCallback<void(IdsTransfer)> done = base::OnceCallback<void(IdsTransfer)>(), std::shared_ptr<MoveClaim> claim = nullptr);
  // Before a move is written down: the Hub id each of the Space's nodes has in the old Profile now (ResolveMovedHubs), read from the ids in memory or, when they are not loaded (phone sync is
  // off or starting), from their file. `then` gets the move with them; one whose ids cannot be read comes back without (its transfer then looks at the ids as they are, when it is made).
  void ResolveMovedSpace(MovedSpace moved, base::OnceCallback<void(MovedSpace)> then);

  // One line in Settings' phone sync card, for what the person has to be told (a deletion that replaced the record, a delete that went on with phone sync behind).
  void Tell(const std::u16string& message);
  // A notice that stays on Settings' phone sync card until it is dismissed, whatever else the card says meanwhile.
  void SetNotice(const std::u16string& notice);
  void DismissNotice();
  // The person's answer to a held mass removal (Settings): `remove` goes on with it, otherwise it is undone (the pages stay here and go back to the Hub, or come back here from the Hub). The
  // answer is used by the next round and then forgotten.
  void AnswerHeld(mass_removal::Held shown, bool remove);  // `shown`: the question the person answered

  // ---- Moving the Hub to another computer (issue #274; crescent/hub_move.h) ----
  // While held, nothing this Hub does of its own runs: no send of the browser's state, no round that brings a device's changes in, no purge, no link code. Set by HubMove from the moment the Hub
  // is frozen (also at a start, from Local State, before the Hub says so itself) until the move ends either way. The Hub's store refuses writes on its own while frozen; this keeps the rounds quiet.
  void SetMoveHold(bool hold);
  bool move_hold() const { return move_hold_; }
  // ---- Giving the Hub here to an account (hub_claim.h; cloud_account.cc: GiveHubHere) ----
  // Until what is returned is let go the Hub rests: nothing of the browser's is sent to it, no device's changes are brought in, no code is made and nobody is enrolled from here, and
  // what was collected before is never sent.
  base::ScopedClosureRunner RestForClaim();
  // `look` runs on the Hub's sequence, behind every write already queued there.
  void JudgeOnHubSequence(base::OnceCallback<mac_sync::HubClaim()> look, base::OnceCallback<void(mac_sync::HubClaim)> done);
  // No send, apply round or operation on the record is running: the browser's state and the Hub's are level, and a checkpoint made now holds all of it.
  bool IdleForMove() const;
  // One of DesktopHub::Call's actions on the running Hub, for HubMove (the answer is the Hub's JSON text; NOT_RUNNING when it is off).
  void CallHub(const std::string& action, const std::string& args_json, base::OnceCallback<void(std::string)> reply) { Call(action, args_json, std::move(reply)); }
  // The Hub is stopped for good for this run and its folder is left as it is (the files are the next step's): the old Hub of a move, once the account says another computer is the Hub.
  // `done(true)` once the Hub's files are closed (or it was not running).
  void StopForMove(base::OnceCallback<void(bool)> done);
  // For the move to Crescent Cloud (hosted_move.h): the running Hub's loan (SyncHubService::Loan), null when no Hub runs.
  void LendHub(base::OnceCallback<void(scoped_refptr<HubLoan>)> reply);
  // The devices the running Hub has heard from, for the Hub indicator (hub_presence.h): the answer of the core's "devices" action as JSON text ({"ok":true,"head","self","devices":[{"device",
  // "role","acked","seen"}]}, "seen" the Hub's clock in milliseconds at the device's last call that counted), or {"ok":false,"error":"NOT_RUNNING"} while no Hub runs. Read only; `reply` runs here.
  void AskDevices(base::OnceCallback<void(std::string)> reply) { Call("devices", "{}", std::move(reply)); }

  // At exit (the browser calls it as the app terminates, once phone sync has started): stops the Hub, with the browser's
  // shutdown waiting for it, so the vault is closed as a Turn Off closes it rather than left to the OS. Nothing starts again.
  void Shutdown();

 private:
  friend class base::NoDestructor<PhoneSync>;
  struct Holder;
  struct StartResult;
  struct BonjourState;
  struct PublishOutcome;
  struct ApplyRead;
  struct RecordOutcome;
  struct Pending {
    Deletion deletion;
    base::OnceCallback<void(bool)> outcome;
    bool let_go = false;  // nobody asked for this deletion (a policy, a failed sign-in, Chromium itself): the record lets go of the Profile and the Hub keeps it (7.5)
  };

  PhoneSync();
  ~PhoneSync() override;

  void StopHost(base::FilePath archive, base::OnceCallback<void(bool)> done,
                scoped_refptr<os_crypt_async::Encryptor> encryptor = nullptr, bool retire = false,
                std::string record = std::string());
  void TurnOnAs(keychain_retry::Ask ask);
  void Begin(bool turned_on_by_person, keychain_retry::Ask ask);
  void OnEncryptor(bool turned_on_by_person, uint64_t start, scoped_refptr<os_crypt_async::Encryptor> encryptor);
  void OnStarted(uint64_t start, StartResult result);
  void Call(const std::string& action, const std::string& args_json, base::OnceCallback<void(std::string)> reply);
  void RefreshStatus();
  void RefreshBonjour();
  // While the Hub runs: a change of network, a wake from sleep and a slow timer ask again for an advertisement that failed.
  void WatchNetwork(bool watch);
  void RetryBonjour();
  void OnNetworkChanged(net::NetworkChangeNotifier::ConnectionType type) override;
  void OnResume() override;
  // (Windows) Reads what Windows Firewall says of other devices reaching the Hub (windows_firewall.h) into the view. A no-op elsewhere, in a test run and while off.
  void CheckFirewall();
  void ForgetFirewall();  // what was read says nothing any more (the Hub restarted or stopped, the network changed)
  void PublishTick();
  void SaveProfileFolders();
  void OnPublished(PublishOutcome outcome);
  // The ids of what a phone made (ids.json): read at the start, and again at the next look while the file cannot be read.
  void LoadNodeIds();
  void OnNodeIdsRead(std::optional<std::string> text, std::string record);
  // After an apply round: what is still under a container the Hub has in the Trash with a mark is moved to its live place (publisher.h: RescueOrphans), and the round comes again within a minute while there are some.
  void RescueRound();
  // Whether the record of what was sent, and the ids with it, can be read: while they can't, nothing is sent or brought in and the person is told why.
  void NoteRecordReadable(bool readable);
  // A phone's changes, brought into the browser (native/core/sync/apply.h): on the Hub's "changed" event, once at the start and when a Profile can be read again (ApplyCoverage),
  // never while a send is under way (nor a send while this runs).
  void ApplyRound();
  // removals.json is read for this Hub's vault before anything is sent or applied (docs/plans/removals-without-questions.md, 7.2); false while it is being read.
  bool EnsureRemovalLedger();
  void OnApplyRead(ApplyRead read);
  void SaveNodeIds();
  // The sharing choice (ShareStore): publishing and applying wait for it to be read; a change of it is sent at the next look.
  void OnShareChanged(ShareStore::Change change);
  // The Hub's journal is compacted after 500 entries, or daily when anything changed (native/core/sync/publisher.h: CompactionDue). Asked every minute or so.
  void CheckCompaction();
  void CheckFileSweep();
  // A look with no Profile covered: this computer's own open tabs still owed to the Hub (phone_sync_collect.h: OwnTabsWithoutCoverage).
  void CleanOwnTabs(const crescent::sync::PublishSnapshot& snapshot);
  void OwnTabsOp(OwnTabsAction action, std::set<std::string> profiles);
  bool CloseTabsLeftOut();
  void OnOwnTabs(OwnTabsAction action, std::set<std::string> profiles, bool ok, std::string error);
  void OnCompactionRead(std::optional<std::string> text);
  void AskCompaction();
  void WriteCompactionCheckpoint(int64_t checkpoint_s);  // compaction.json: the age the schedule starts from after a restart
  void CommitProfilePrefs(base::OnceCallback<void(std::set<std::string>)> then);
  void CheckPairingExpiry();
  void AutoApprove(Request request, uint64_t attempt, int tries);
  // Forgets the link attempt: what is still on its way for it (an approval, its retries) then changes nothing.
  void ClearLink();
  // No code of the person's is showing, waiting for a decision or on its way: a Hub call to end a link code cannot hit theirs.
  bool PersonCodeIdle() const { return view_.pairing_url.empty() && !view_.request && !person_code_requested_; }
  void OnEvent(const std::string& kind, const std::string& json);
  void Notify() {
    RemoveEndedCode();
    UpdateJoinPrompt();
    callbacks_.Notify();
  }
  void RemoveEndedCode();  // a copied code that is no longer the one showing comes off the clipboard
  // The window that asks about the device waiting on a link code: on screen exactly while one waits.
  void UpdateJoinPrompt();
  void AnswerJoinPrompt(std::string id, bool allow);
  // The request on a link code ends with no decision here (nobody answered, the account signed out, another code took its place).
  void WithdrawLinkRequest();
  // ---- The record's operations: one at a time, none while a send, an apply round or a Space move is under way (a stale write brings deleted text back) ----
  // True while anything but the link step is reading or writing the record. The link step's own record write (the seed) asks this, and does not start while it is true.
  bool RecordWorkBesidesLink() const;
  // RecordBusy also holds while a link step is under way: no apply round and no record operation starts between the step's look and its write.
  bool RecordBusy() const;
  void RunRecordOp(base::OnceClosure op);
  void DrainRecordOps();
  void FinishRecordOp();
  // The snapshot every send takes: what the browser has, with the Profiles that were deleted covered (nothing in them).
  // `read_any`, when given, is whether the browser read any Profile (before the Profiles that are gone or deleted are covered with nothing in them).
  crescent::sync::PublishSnapshot BuildSnapshot(std::map<std::string, std::string>* seen, const NodeIds* ids = nullptr, bool* read_any = nullptr, bool windowless = false);
  void AddGoneAndDeleted(crescent::sync::PublishSnapshot* snapshot, const std::map<std::string, std::string>& seen);
  void PostSend(crescent::sync::PublishSnapshot snapshot, base::OnceCallback<void(PublishOutcome)> done);
  void SendCommitted(uint64_t hub_generation, uint64_t moves_begun, crescent::sync::PublishSnapshot snapshot, base::OnceCallback<void(PublishOutcome)> done, std::set<std::string> unwritten_profiles);  // PostSend, its Profiles written
  std::u16string carried_note_;     // CarryNoteToNextStart
  std::string hub_mac_written_;     // "<profile id>\n<name>" as last written to the vault
  bool hub_mac_publishing_ = false;
  int hub_mac_looks_ = 0;
  void AfterSend(const PublishOutcome& outcome);
  // What each approved device called itself (phone_sync_model.h: DeviceLabels), kept in devices.json beside the Hub's own files.
  void NoteApproved(const Request& request);
  void LoadDeviceLabels(base::OnceClosure then);
  void SaveDeviceLabels();
  void SendOp(int tries, int pass, base::FilePath deleted, SendDone done);
  void SyncStepBeforeDelete(base::FilePath deleted, SendDone done, int waits);
  void OnTurnedOn(base::FilePath deleted, SendDone done, int waits, bool turned_on);
  void ForgetWithIds(std::string id, std::optional<std::string> ids_text);
  void RetryReconcile();
  void OnSendOp(int tries, int pass, base::FilePath deleted, SendDone done, PublishOutcome outcome);
  // The list of deleted Profiles (deleted-profiles.json), loaded when first needed.
  void WithDeletedList(base::OnceClosure then);
  void SaveDeletedList();
  void ForgetOp(std::string id);
  // The record lets go of the Profile `id` with nothing marked deleted and nothing purged: the Hub keeps it (docs/plans/removals-without-questions.md, 7.5). Once for each id at this start.
  void LetGo(const std::string& id);
  void GoneAtStart(const DeletedProfile& profile);
  bool AskedFor(const std::string& id) const;
  std::string VerifiedIdOf(const base::FilePath& path) const;   // the id the Profile in that folder is read to have (profile_delete_policy.h: VerifiedProfileId); "" when nothing names it for certain
  bool HeldOrUnknown(const std::string& folder) const;           // this host keeps the folder out of the shared library, or cannot say yet
  void KeepAskedFolders();                 // writes asked-deletions.json (before anything is scheduled), or removes it when nothing is asked
  void ForgetAsked(const AskedDeletion& entry);
  base::OnceCallback<void(bool)> ForgetAskedWhenWritten(AskedDeletion entry);  // for NoteDeleted: the intent is dropped once the list of deleted Profiles is on disk with the Profile
  void RunQaDeletions();
  void RunQaEdits();  // QA only (--crescent-host-qa-edits): deletes what a test file names, by the browser's own executor, as the person's deletion
  void ReleaseOp(std::string id);
  void OnForgot(std::string id, RecordOutcome outcome);
  void UnmarkOp(DeletedProfile profile);
  void OnUnmarked(DeletedProfile profile, RecordOutcome outcome);
  void PurgeOp();
  void OnPurged(RecordOutcome outcome);
  void ReconcileDeletedProfiles();
  void ReconcileTick();
  void QueueSendOwed(bool something_to_send_from);
  void RefreshWindowless();
  // An imported Profile nobody has opened yet is read through a window that is never shown, so that the Hub has its Spaces too (mac_sync_policy.h: "The whole library on every Mac"). One at a time.
  void PrepareLibraryWindow(const std::set<std::string>& excluded);
  void RegenerateProfileIds(const std::set<std::string>& profile_ids);
  void ApplyMovedSpaces(bool ids_unreadable = false);
  void OnDeletionCertain(Pending pending);
  void ExpireMoveHolds();
  // ProfileDeletionObserver (chrome/browser/profiles/nuke_profile_directory_utils.h)
  void OnProfileDeletionAsked(const base::FilePath& path, bool by_person) override;
  void OnProfileDeletionScheduled(const base::FilePath& path) override;
  void OnProfileDeletionCertain(const base::FilePath& path) override;
  void OnProfileDeletionCalledOff(const base::FilePath& path) override;
  // The QA switches (crescent/phone_sync_qa.h): an event for the trace, and a secret for the test that plays the phone.
  void Qa(base::DictValue event);
  void QaSecret(base::DictValue secret);
  base::FilePath Directory() const;

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  // The Hub of a test with two browsers (phone_sync_qa.h): changes from a file the test writes, and what the browser has, for the test to read.
  void StartQaHub();
  void QaHubStep();
  void OnQaHubEdits(std::string text);
  bool MakeQaHubEdit(const base::DictValue& edit);
  void WriteQaHubState();
  base::RepeatingTimer qa_hub_timer_;
  base::ListValue qa_hub_edits_;  // read and not made yet
  std::string qa_hub_state_;      // as last written
  bool qa_hub_reading_ = false;
#endif

  View view_;
  base::RepeatingClosureList callbacks_;
  scoped_refptr<base::SequencedTaskRunner> runner_;
  std::unique_ptr<Holder, base::OnTaskRunnerDeleter> holder_;
  base::RepeatingTimer pairing_expiry_;  // looks at the code's wall-clock deadline every five seconds until the code ends
  base::RepeatingTimer bonjour_check_;  // the responder's state, read again every ten seconds while on
  base::RepeatingTimer bonjour_retry_;
  bool watching_network_ = false;
  crescent::OwnCopy code_copy_;  // the pairing code on the clipboard
  std::string copied_code_;      // and which it was; empty for none
#if BUILDFLAG(IS_WIN)
  crescent::firewall::CheckGate firewall_gate_;  // which reading of the firewall counts
#endif
  bool window_step_ = false;                     // PrepareLibraryWindow: one is being made,
  std::map<std::string, base::TimeTicks> window_after_;  // folder -> not before: one seen for the first time, or whose window could not be made
  std::set<std::string> window_settled_;         // the folders that have, had or were given a window
  base::RepeatingTimer publish_check_;  // what the browser has, looked at every five seconds while on, and sent to the Hub once it has held still
  std::set<std::string> sent_profiles_, held_profiles_;
  std::set<std::string> unsent_profiles_;                  // the ones whose library the last look found changed since it was sent (also while it is still changing)
  std::map<std::string, uint64_t> library_keys_, sent_library_keys_;  // each Profile's library as the last look found it, and as it was last sent (LibraryKeys)
  void NoteUnsent();                                       // works `unsent_profiles_` out, and tells Settings when it changed
  base::TimeTicks next_look_;                              // the look at the whole browser takes at most 1% of the UI thread (mac_sync_policy.h: LookGapMs)
  crescent::phone_sync::PublishGate publish_gate_;  // when what the browser has is sent (phone_sync_gate.h)
  std::map<std::string, int> unplaced_rounds_;  // per Profile: apply rounds in a row that skipped something the browser has no place for (unplaced_policy.h)
  crescent::phone_sync::ApplyCoverage apply_coverage_;  // the Profiles that have had a phone's changes brought in since they could be read
  // Every Profile read for the Hub: its id -> its folder, kept in profiles.json, so that one deleted (it never has a window again) is moved to the Trash (phone_sync_collect.h).
  std::map<std::string, std::string> profile_folders_;
  // The Profiles this build has SEEN PRESENT (profiles.json, "present"): the only ones an absence scan may take, so that a Profile deleted before this build shipped is left alone whatever the
  // record says of it (profile_delete_policy.h: KnownProfiles).
  std::set<std::string> profiles_present_;
  void NoteProfilesSeen(const std::map<std::string, std::string>& seen);
  std::set<std::string> FoldersOfAnotherAccount() const;
  bool OwnershipKnown();  // a Hub with an account reads no Profile before it is known whose library each one holds (synced_accounts.h)
  bool profile_folders_loaded_ = false;  // publishing waits for the file to be read (and for the lists of held folders, next)
  // The folders this Hub keeps out of what it collects, applies, sends deletions of and links at demotion (held_folders.h, mac_sync_policy.h: the invariant): the pending and rejoin pairs its client
  // folder had, read with profiles.json so that `profile_folders_loaded_` means they are known. `kept_folders_` (kept-apart.json) are collected like any Profile, except the ones that hold the id of a
  // held pair (`held_remotes_`): ExcludedFolders() has those too. `held_unreadable_`: a list is there and could not be read, or is damaged: until it can be read (tried again every half minute) every
  // folder this Hub does not know (profiles.json) is held, and the ones it knows are published as before.
  std::set<std::string> held_folders_;
  std::vector<std::string> kept_folders_;
  std::set<std::string> held_remotes_;
  crescent::mac_sync::HeldFolders held_lists_;  // the lists themselves, so a link can take its pair out and recompute who is held
  bool held_unreadable_ = false;
  // A held folder the Hub is linking to a live Hub Profile, or an empty minted copy it is repairing (hub_link_policy.h). Loaded with the held lists. A job that has not reached its link step
  // keeps its folder out (HeldByState). `link_unreadable_`: the state file is damaged, so unknown folders are held the same way an unreadable held list holds them.
  crescent::hub_link::State hub_link_state_;
  std::vector<crescent::mac_sync::LinkPair> pending_pairs_;
  bool link_unreadable_ = false;
  bool link_running_ = false;
  bool link_due_ = true;  // at the start, and again once an hour (the purge timer)
  base::TimeTicks link_retry_at_;
  // Which run of the Hub a link step belongs to: raised at every start, stop and shutdown, and when a step is given up on (the watchdog). An answer that arrives under another number does nothing,
  // so a late step cannot touch the files of a Hub that was stopped or moved, or free the flag of a step that is not its own.
  uint64_t link_generation_ = 0;
  base::TimeTicks link_started_;            // since when `link_running_` has been set
  std::set<std::string> link_skipped_;      // jobs left aside at this start because their folder is neither the plan's nor empty (kMixed): they do not hold up the others
  // The step may go on: false when the Hub is not the run it began under (nothing is touched) or is stopping (the flag is freed and the job stays held to be tried again).
  bool StepMayAct(uint64_t generation);
  // Looks at the minted id's tree again on the Hub's own sequence and, in that same task, records that it is to be deleted (kMintedGone) or kept; only then is it put on the deleted list.
  void DecideMinted(crescent::hub_link::Job job);
  // The minted id goes on the deleted list and is forgotten in the record (the ordinary gone path). Called only for a job whose kMintedGone is on disk.
  void StartMintedForget(const crescent::hub_link::Job& job);
  void BeginHubLink();
  void OnHubLinkLook(bool tree_ok, std::map<std::string, crescent::sync::HubNode> hub, std::string record, bool record_ok,
                     std::vector<crescent::mac_sync::LinkPair> retired, std::map<std::string, std::string> preferences, std::set<std::string> sessions);
  // The end of a link step: the next look is due, and waits 30 seconds when the step asked to (`always_wait`) or the files were not written.
  void LinkStepDone(bool always_wait, bool ok);
  // Writes the new state (and, when given, ids.json and the held lists) and only then keeps it. `then` is told whether the files were written.
  void PersistLinkJob(crescent::hub_link::State state, std::string ids_text, std::optional<crescent::mac_sync::HeldFolders> lists, base::OnceCallback<void(bool)> then);
  base::TimeTicks next_held_retry_;
  uint64_t profile_folders_generation_ = 0;  // which load of the folders is the current one: the reply of an older one is dropped
  // The folders this Hub keeps out of what it collects and applies right now (see above). UI thread.
  std::set<std::string> ExcludedFolders() const;
  // Runs `then` now when the folders are loaded, else when they are (and starts the load): nothing that needs to know which folders are held is judged before.
  void WhenFoldersLoaded(base::OnceClosure then);
  std::vector<base::OnceClosure> after_folders_loaded_;
  // Paths of deletions the person confirmed that NoteDeletionBeforeIt decided are held folders: remembered, so that the same decision is made at ExpectDeletion, JudgeDeletionCertain and AbandonDeletion
  // whatever was loaded in between. The only copy of the decision: it goes when the deletion is judged, abandoned or called off.
  std::set<base::FilePath> held_deletions_;
  void JudgeDeletionCertain(const base::FilePath& path);
  // The Hub's ids of what a phone made (phone_sync_collect.h), kept in ids.json; publishing and applying wait for it to be read.
  NodeIds node_ids_;
  base::CallbackListSubscription share_subscription_;
  int compaction_looks_ = 0;
  CompactionClock compaction_;       // when the Hub is next asked to compact (phone_sync_collect.h)
  bool compaction_restoring_ = false;  // its baselines are being read
  CompactionFile compaction_file_ = CompactionFile::kMissing;  // what compaction.json was when this run read it (an unreadable one is never written to)
  FileSweepClock file_sweep_;          // when the Hub is next asked to sweep the files no node names (phone_sync_collect.h)
  bool own_tabs_queued_ = false;       // a cleanup of this computer's own open tabs is waiting or running
  std::set<std::string> left_out_closed_;  // the Profiles left out of sync whose open tabs were taken off the Hub (CloseTabsLeftOut)
  bool left_out_closing_ = false;
  bool own_forget_done_ = false;       // the Hub holds nothing of this computer's open tabs since sharing was last turned off
  std::map<std::string, crescent::sync::OpenTabSaved> open_tab_saved_;  // what the record and the Hub had saved for this computer's rows (a blank title's, the saved page) at the last read: what a look counts in a row's size (OpenTabSavedRows)
  std::set<std::string> own_close_done_;  // the Profiles whose rows were closed on the Hub since their last window closed
  // The other devices' open tabs the Hub's tree last showed, and what the sidebar shows of them ("On your other computers", crescent/other_computers.h): kept between rounds, projected through
  // node_ids_ after a round has adopted the Hub's Spaces, and aged by a timer.
  std::unique_ptr<crescent::OtherComputersFeed> other_feed_;
  // (ids.json could not be read, or is not there, while the record has things: node_ids_.lost(). Nothing is sent until RecoverLostIds has matched them with what the Hub has, docs/plans/removals-without-questions.md, 7.8.)
  crescent::sync::RescueState rescue_state_;  // when each orphan was first seen as one (in memory only: a restart waits a minute again)
  bool rescue_running_ = false;
  base::TimeTicks rescue_next_;
  std::map<std::string, std::string> qa_places_;  // QA only: where each live node of the Hub was at the last look (the trace says how many have moved since)
  // Its generation is bumped each time a Hub service is opened (OnEncryptor: an apply read belongs to the one it was asked of) and by a rest (RestForClaim).
  hub_claim::Gate claim_gate_;
  bool Resting() const { return move_hold_ || claim_gate_.resting(); }  // the Hub's own rounds wait
  void WakeAfterClaim();
  bool node_ids_loaded_ = false;
  bool ledger_reading_ = false;  // removals.json is being read
  bool node_ids_loading_ = false;
  bool ids_file_missing_ = false;  // there is no ids.json: the next apply round writes one, also with nothing in it, so that one that is not there was lost
  bool record_unreadable_ = false;  // the person has been told that the record, or the ids, cannot be read
  bool applying_ = false;     // an apply round is under way
  uint64_t commit_generation_ = 0;       // which commit the 20 s watchdog belongs to
  bool prefs_unverified_ = false;  // a commit of the Profiles' files did not reach the disk: no record is written before one does
  bool record_commit_pending_ = false;  // an apply round changed the browser: the Profiles' files are being committed, and the record is written when they are (nothing touches it before)
  bool apply_again_ = false;  // the Hub changed while one was, or while a send was: another round follows
  bool last_space_retry_scheduled_ = false;  // a later round is waiting for a Profile's last Space another computer deleted (see ApplyStep)
  base::Time pairing_expires_;
  // The code made for a device of the same account (MintLinkCode): one at a time, as the Hub has one code at a time. kWaiting: handed out. kAsking: a device used it and the person is asked
  // (view_.request). kApproving: they allowed it. Everything about it is keyed by its attempt id.
  enum class LinkState { kNone, kMinting, kWaiting, kAsking, kApproving };
  LinkState link_state_ = LinkState::kNone;
  uint64_t link_attempt_ = 0;       // the attempt in hand, 0 for none
  uint64_t last_link_attempt_ = 0;
  base::Time link_expires_;
  base::Time link_asks_until_;      // the Hub's own deadline for the request on it
  std::string link_device_;  // the device that asks on the link's code
  std::string prompt_shown_;        // the request the window on screen asks about
  struct AwayDevice {
    int times = 0;
    base::TimeTicks until;
  };
  std::map<std::string, AwayDevice> turned_away_;  // by device id
  bool person_code_requested_ = false;  // the person asked for a code and it has not arrived yet: no link code meanwhile
  uint64_t person_code_generation_ = 0;
  bool replaced_link_ = false;  // a person's request replaced a link code that may still be the Hub's, until a code of theirs arrives  // which of the person's code requests is the latest: only its answer is shown, or ends a code
  bool confirming_kit_ = false;
  // Callers that asked to confirm the Recovery Kit while a confirmation was already running: told its outcome.
  std::vector<base::OnceCallback<void(bool)>> kit_waiters_;
  bool stopping_ = false;               // a Turn Off is being carried out: a start waits for it
  uint64_t start_ = 0;                  // which start is the current one: the answers of one that CancelStart() let go are ignored
  bool checked_at_launch_ = false;
  bool shut_down_ = false;              // the browser is quitting: Shutdown() ran, and nothing starts again
  // Deleting a Profile.
  std::map<base::FilePath, Pending> pending_deletions_;  // handed to the delete, not yet certain or called off
  std::vector<std::string> chromium_deleted_at_start_;      // the folders Chromium's own list of deleted Profiles named when this started (Chromium finishes those at the start and forgets them)
  bool nuked_covered_ = false;
  int truncate_failures_ = 0;  // a store refused to truncate its log after a purge: the next try waits 30 s, 60 s, ... up to about 32 minutes
  base::TimeTicks next_truncate_try_;
  // Puts the Profile on the host's list of deleted ones, on disk, and runs `then` when it is there (NoteDeleted); the person's own deletion is started only after (NoteDeletionBeforeIt).
  void NoteDeleted(const DeletedProfile& profile, base::OnceCallback<void(bool written)> then);
  // At the start, once the folders the host has read are loaded (they are read whether phone sync is on or not): the Profiles Chromium's own list names, and the ones the record knows whose
  // folder is gone from the disk and from the browser's list (a deletion nobody told the host of, a temporary Profile Chromium's own cleanup removed), are put on the list and forgotten.
  void CoverLostProfiles();
  // `held_only`: only the lists of held folders are read again (a retry of an unreadable one), and profiles.json is left as it is in memory.
  void LoadProfileFolders(bool held_only = false);
  bool profile_folders_loading_ = false;
  bool truncated_since_start_ = false;  // the stores' logs have been truncated once since this start, whatever the list says
  DeletedList deleted_;                                  // the host's list of the Profiles the person deleted, until PurgeNow reports them purged
  bool deleted_loaded_ = false, deleted_loading_ = false, deleted_unreadable_ = false;
  uint64_t deleted_generation_ = 0;  // which read of the list is the current one: a reply of an older one (a Hub move began another) is dropped
  std::vector<base::OnceClosure> after_deleted_loaded_;
  std::deque<base::OnceClosure> record_ops_;  // run one at a time when nothing else reads or writes the record
  bool record_op_running_ = false, draining_ = false;
  base::RepeatingClosure space_moves_ended_;  // the joined role's: look again
  std::map<uint64_t, base::TimeTicks> space_moves_;  // Space moves under way, by token, and since when
  uint64_t last_move_token_ = 0;
  base::RepeatingTimer space_move_expiry_;  // a token that no one gives back is not held for ever
  DeviceLabels device_labels_;
  // The same names as JSON text, for the Hub's own thread (the list of devices that cannot follow a move names them): a copy under a lock, rebuilt whenever device_labels_ changes.
  struct LabelBox;
  std::shared_ptr<LabelBox> label_box_;
  void PublishLabels();
  bool move_hold_ = false;
  bool device_labels_loaded_ = false, device_labels_loading_ = false;
  struct Approved {
    std::set<std::string> before;  // the devices there were when it was approved
    DeviceLabel label;
    int looks = 0;
  };
  std::vector<Approved> labelling_;  // approvals whose new device has not shown up in the member list yet
  std::vector<base::OnceClosure> after_device_labels_;
  mass_removal::Answers answers_;  // what the person said about held mass removals, until a round has used it
  bool send_owed_ = false;      // the record changed in a way the publisher answers (ApplyPlan::publish_owed, a deletion called off): send now, whatever the gate says
  bool send_op_queued_ = false;
  bool purge_due_ = false;       // PurgeNow is due at the next look (a start; the hour)
  bool refreshing_windowless_ = false;
  void NoteClaims(bool scan_finished);
  // The first read of every unloaded Profile's Preferences has completed: until then the host shows no "On your other computers" (other_computers_rules.h: HostLinksOnceScanned).
  bool claims_scanned_ = false;
  bool ids_checked_ = false;  // ids.json was looked at with every Profile that can be read (RecoverIdsByProfile): until then nothing is sent
  // Every folder's claim on a Hub Profile id was known when the rows were last projected (other_computers_rules.h: ClaimsKnown): the first scan has finished and no Profile's Preferences is unread or
  // unreadable. While one is, the section stays hidden (an unreadable folder may be a second claimant of the id), and the next scan reads it again.
  bool claims_known_ = false;
  crescent::other_computers::IdClaims last_claims_;  // who claimed each Hub Profile id when the rows were last projected
  bool reconciled_ = false;     // the list was walked at this start
  int reconcile_ticks_ = 0;
  int reconcile_wait_ = 1, reconcile_countdown_ = 0;  // a walk that could not decide everything is tried again after a growing wait (looks of 2 s, at most half an hour)
  bool reconcile_logged_ = false;
  std::map<base::FilePath, AskedDeletion> asked_deletions_;  // the Profiles whose deletion the person pressed (the picker, the settings page), with their ids: noted when Chromium has scheduled it
  // The deletions the person asked for (the Profile's id and its folder) that are not on the list of deleted Profiles yet, kept in asked-deletions.json from the moment Chromium has scheduled the deletion until the list is on disk with it (or the
  // deletion is called off): a crash or a kill between the press and the end of the deletion leaves a Profile gone that the start still knows the person asked to delete. `asked_at_start_` is what the file held then.
  std::vector<AskedDeletion> asked_, asked_at_start_;
  DeletedList acknowledged_;  // the host's list as it is ON DISK (read from the file, or acknowledged by a write): an intent ends only for a certain entry here, never for one that is only in memory
  base::RepeatingTimer qa_deletion_timer_;  // QA only (--crescent-profile-deletion-qa): presses the deletions a test file asks for
  std::set<std::string> released_;           // Profiles the record let go of at this start (LetGo)
  std::set<std::string> forgotten_;  // Profiles passed to ForgetDeletedProfile at this start: not again until a result asks for it
  base::RepeatingTimer reconcile_timer_;  // waits until the browser can be read, then walks the list once
  base::RepeatingTimer purge_timer_;      // PurgeNow once an hour while the Hub runs
  struct PendingMove {
    MovedSpace moved;
    base::OnceCallback<void(IdsTransfer)> done;
    std::shared_ptr<MoveClaim> claim;
  };
  uint64_t ids_writes_ = 0;  // how often the ids file was asked to be written, other than by a move
  bool writing_moves_ = false;  // ApplyMovedSpaces: moves are being written into the ids of a running Hub; those that come meanwhile wait for it
  std::vector<std::shared_ptr<MoveClaim>> move_claims_;  // of the moves whose ids were asked for and not answered: while one is being written its hold does not run out (ExpireMoveHolds)
  std::vector<PendingMove> pending_moves_;  // Spaces moved while the ids were not loaded
  // Runs `joined` when this computer is one that joined a Hub (its ids are MacSync's, in the pairing's folder), else `hub`.
  void InTheRoleOfTheIds(base::OnceClosure hub, base::OnceClosure joined);
  void ResolveInHubIds(MovedSpace moved, base::OnceCallback<void(MovedSpace)> then);
  base::CallbackListSubscription on_terminating_;  // Shutdown() as the app terminates (from the first start)
  base::WeakPtrFactory<PhoneSync> weak_factory_{this};
};

}  // namespace crescent::phone_sync

#endif  // CRESCENT_PHONE_SYNC_H_
