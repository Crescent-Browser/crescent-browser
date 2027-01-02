// Copyright 2026 Crescent Authors. MIT License.
// Mac to Mac sync (docs/design/mac-to-mac-sync.md): the loop that keeps a joined Mac's linked Profiles the same as the Hub's. The Hub Mac already applies any member's changes into its browser
// and publishes its own (crescent/phone_sync.cc), so a joined Mac looks to it like a phone. This is the other half: the same collector, the same planners (native/core/sync/apply.h and
// publisher.h) and the same `Published` record, with the replica (native/core/sync/desktop_replica.h) as the Hub's tree and as the way to send.
//
// One round, never two at once: pull the Hub's journal (nothing is pushed); apply what the Hub has into the linked Profiles (at most 150 actions; the ids, then the Profiles' prefs, then
// the record are written, in that order); send what is the browser's, only right after a pull that reached the Hub (nothing is queued while the Hub is off). Only Profiles that are LINKED
// to a Hub Profile are ever read or written (phone_sync_collector.h: only_folders); a Profile is linked by taking the Hub Profile's id as its `crescent.profile_id`, never by name.
// Cookies and site data are never touched; appearance and Mac settings stay per Mac. UI thread only; the replica's own work is on its sequence (DesktopSyncJoin::PostToReplica).
//
// QA switches (never set in normal use; a Mac build that is not released, with --use-mock-keychain):
//   --crescent-mac-sync-qa=<file>        one JSON line per round, and a `state` line with what the collector reads of the linked Profiles (no secrets, no page titles of private windows)
//   --crescent-mac-sync-qa-edits=<file>  a JSON list of changes made in the linked Profile as if by the person (creates, renames, removals), read and deleted when seen
#ifndef CRESCENT_MAC_SYNC_H_
#define CRESCENT_MAC_SYNC_H_

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/time/time.h"
#include "base/power_monitor/power_observer.h"
#include "base/timer/timer.h"
#include "net/base/network_change_notifier.h"
#include "base/values.h"
#include "crescent/first_pull_policy.h"
#include "crescent/hosted_watch_socket.h"
#include "crescent/mac_sync_policy.h"
#include "crescent/synced_accounts.h"
#include "crescent/mass_removal_policy.h"
#include "crescent/unplaced_policy.h"
#include "crescent/phone_sync.h"
#include "crescent/phone_sync_collect.h"
#include "crescent/phone_sync_gate.h"
#include "native/core/sync/apply.h"
#include "native/core/sync/publisher.h"

class BrowserWindowInterface;
class GURL;
class Profile;
namespace base {
class CommandLine;
}  // namespace base

namespace crescent {
class OtherComputersFeed;
}

namespace crescent::mac_sync {

struct View {
  enum class Phase {
    kOff,         // nothing to do: this Mac has not joined a Hub, or sync is paused
    kWaiting,     // joined; waiting for the Hub's first answer
    kUpdateHub,   // the Hub Mac's Crescent Browser does not know about joined Macs
    kChoose,      // a Profile with its own library needs the one choice (Welcome step 11)
    kLinking,
    kSyncing,     // bringing the Hub's library in, or sending this Mac's
    kUpToDate,
    kHubSilent,   // the Hub does not answer; changes on this Mac sync when it does
    kNeedsWindow, // a linked Profile has no window open yet
    kError,
  };
  Phase phase = Phase::kOff;
  std::string hub_name;      // the Hub Mac's name ("Mac mini"), "" until it says
  std::string error;         // a code, for Settings to put in words
  std::string profile_name;  // the Profile that is linked (or to be linked)
  int hub_nodes = 0;         // the Hub's Spaces, folders and pins of the linked Profile
  int made_here = 0;         // of them, how many this Mac has
  int own_spaces = 0, own_pins = 0;  // what the Profile has of its own, for the choice's words
  int unsent = 0;            // commands waiting to be sent
  bool linked = false;
  base::Time last_synced;
  // Hub Profiles that no Profile here is linked to (and none is about to be): each one is an "Add" row in Settings > Account.
  struct HubProfile {
    std::string id, name;
  };
  std::vector<HubProfile> addable;
  // Removals that wait for the person (mass_removal_policy.h), and notices that stay until dismissed (mac_sync_policy.h: Notice).
  std::vector<mass_removal::Held> held;
  std::vector<Notice> notices;
  // Names of Profiles made for the Hub's library that have no window yet ("Opens with your Hub's library").
  std::vector<std::string> waiting_profiles;
  std::vector<std::string> waiting_folders;  // the same Profiles' folders, in the same order (a move of the Hub opens a window for each: hub_move.cc)
  // Names of Profiles whose last send the Hub (or this Mac's guard) refused: they rest for a few minutes (mac_sync_policy.h: kRefusedRetryMs) and the other Profiles sync as usual.
  std::vector<std::string> refused;
  // Profiles that have things from the Hub this Mac could not put in them (what the plan skipped as NO_PARENT or NOT_REPRESENTED, round after round): the sync is running, but those pages are
  // not here, and "Up to date" would not be true. Name and count; Settings says so and offers Sync now.
  struct Unplaced {
    std::string profile, name;
    int count = 0;
  };
  std::vector<Unplaced> unplaced;
  // This Mac is looking for its Hub on the local network (hub_rediscovery.h): Settings says so in one short line while the Hub is not answering.
  bool finding_hub = false;
  // The system refuses this app the local network (macOS: System Settings > Privacy & Security > Local Network): this Mac cannot look for its Hub, and Settings says where to allow it.
  bool local_network_denied = false;
};

// Runs `then` once it is known whether this computer syncs (removal_prefs.h), and looks at the disk for that if nobody has yet. Asked with the first window: a computer that never had an account has to find out too.
void WhenSyncIsKnown(base::OnceClosure then);

// The Profiles that this computer syncs, to know what becomes of a Space that goes to another one.
struct Library {
  bool syncs = false;  // this computer syncs, or will when somebody signs in: it holds the Hub, or a pairing (one that was set aside is none)
  bool hub = false;    // it holds the Hub, running or not
  // Whether the Profile in this folder is in the library, or comes into it by itself ("": a Profile that is about to be made). Nothing while that cannot be told. As it is now.
  std::optional<bool> Has(const std::string& folder) const;
  // What it is called in a sentence: "your Hub", "Crescent Cloud", or "" while this computer is signed out and cannot tell.
  std::u16string Name() const;
};
void WhenLibraryIsKnown(base::OnceCallback<void(Library)> then);

class MacSync : private net::NetworkChangeNotifier::NetworkChangeObserver, private base::PowerSuspendObserver {
 public:
  static MacSync* Get();

  View view() const { return view_; }
  // Every Profile of this computer and what is true of it (mac_sync_policy.h: ProfileSyncLineOf). `host`: this computer is the Hub, which reads every Profile it does not hold back.
  struct ProfileLine {
    std::string folder, name;
    ProfileSyncLine line;
    bool may_add = false;  // its link ended, and the person can put it in the library again (AddProfileBack)
    std::string id;        // the Hub Profile it holds the id of, "" when none
  };
  std::vector<ProfileLine> ProfileLines(bool host) const;
  // The Hub's own computer: the notice of each Profile that was signed in to another account and no longer syncs, until it is dismissed or the Profile is added again.
  std::vector<Notice> HostNotices() const;
  void DismissHostNotice(const std::string& id);
  // For the QA traces: what Settings says of each Profile, told when it changes ({"event":"profiles"}); null when it is as it was.
  std::optional<base::DictValue> QaProfileLines(bool host);
  // Why nothing syncs when Profiles here are signed in to different accounts (mac_sync_policy.h: AccountsDifferText), "" when they are not.
  std::string AccountsDiffer() const;
  // The person puts a Profile whose link had ended in the library again (ProfileLine::may_add): what is in it and what the library has of it come together, as at a first link.
  void AddProfileBack(const std::string& folder, bool host, base::WeakPtr<BrowserWindowInterface> window);
  base::CallbackListSubscription Subscribe(base::RepeatingClosure callback) { return callbacks_.Add(std::move(callback)); }

  // Called when the joining Mac's replica is launched (desktop_sync_join.cc: StartIfEnabled); idempotent. The loop itself rests until this Mac has joined its Hub.
  void Start();
  // Which account's library each Profile here has synced is filled from what sync left on this computer (synced_accounts.h): once a start, also with sync off, before a Hub's
  // owner is forgotten or anything is linked. Idempotent. Until it has answered (a file it could not read is looked at twice more, a few seconds apart) no round runs.
  void LearnSyncedAccounts();
  bool SyncedAccountsKnown() const { return synced_accounts_known_; }
  // The account whose library the Profile in `folder` has synced, kUnknownAccount for one that cannot be named, "" for none.
  std::string SyncedAccountOf(const std::string& folder) const;
  // The Profile folders this computer's Hub leaves alone, for another account's library in them (synced_accounts.h: FoldersKeptFromHub). `published`: the Hub's own folders.
  std::set<std::string> FoldersKeptFromHub(const std::set<std::string>& published) const;
  // The Hub has read these folders for its account: whose library they hold is written down, as a joined computer writes it when it links one.
  void NoteHubRead(const std::map<std::string, std::string>& id_folders);
  // What this run's looks hold (SyncedScan::unsettled).
  const std::map<std::string, std::string>& UnsettledAccounts() const { return unsettled_accounts_; }
  // The one writer of names into kSyncedAccountsPref: each is judged against that hold (synced_accounts.h: FillSyncedAccounts). True when something was written.
  bool WriteSyncedAccounts(const std::map<std::string, std::string>& found, bool linked);
  // "Sync now": a round at once, whatever the back-off.
  void SyncNow();
  // Whether what was last pulled is recent enough to plan themes and site icons from (theme_sync_browser.cc, site_icon_sync.cc).
  bool RecordsCurrent() const;
  // The person pressed Sync now (Settings): the same, and a Hub that does not answer is looked for on the local network again at once (hub_rediscovery.h).
  void SyncNowAsked();
  // Rediscovery (hub_rediscovery.h): the look began or ended (the line in Settings); the Hub answered at another address, which is saved: a round at once, whatever the back-off; and a trace line for QA.
  void SetFindingHub(bool finding);
  void SetLocalNetworkDenied(bool denied);
  void HubFoundAgain();
  void TraceHub(base::DictValue event) { Qa(std::move(event)); }
  // Welcome step 11 (and Settings): the one choice for a Profile that has its own library. `window` is the window that asked (the Keep choice opens the Hub's library in a new Profile in it).
  void Choose(Choice choice, base::WeakPtr<BrowserWindowInterface> window);
  // "Add" in Settings > Account: a Hub Profile this Mac has no Profile for becomes a new local Profile of that name, linked to it; the window shows it (it needs one to be read).
  // `own_window`: the new Profile opens a window of its own (a move of the Hub adds them with no window to hand over, and a Profile with no window is never read, so it
  // would wait for ever; issue #274, found on two real Macs 2026-12-08).
  void AddHubProfile(const std::string& remote, base::WeakPtr<BrowserWindowInterface> window, bool own_window = false);
  // The answer to a held mass removal (mass_removal_policy.h); the next round uses it.
  void AnswerHeld(mass_removal::Held shown, bool remove);  // `shown`: the question the person answered
  void DismissNotice(const std::string& id);
  // Moving the Hub to this Mac (issue #274; crescent/hub_move.h): while paused no new round starts (the one under way finishes), so that the replica holds still while it is turned into a Hub's
  // stores. Not saved: a restart is not paused, and HubMove pauses again when it resumes a move.
  void PauseForMove(bool pause);
  // Whether `folder` is no Profile of this browser any more: deleted, or marked for deletion.
  bool ProfileDeleted(const std::string& folder) const;
  bool move_paused() const { return move_paused_; }
  bool RoundUnderWay() const { return round_ != nullptr; }
  // QA enrollment only: its own Stop (no account stands behind it). A signed-in Mac has no Stop (2026-12-06): signing out of the account is the only way out, and it closes the pairing (PairingRetired).
  void QaStop();
  // The pairing was closed (the account signed out) or set aside (the Hub removed this Mac and the person signed in again, DesktopSyncJoin::RetireRevokedAccountReplica): everything this loop remembered
  // of it (the links, the answers, the choice, what it was about to send) goes, so that a Profile is not taken for linked to a Hub it no longer has. The Profiles themselves are not touched.
  void PairingRetired();
  // Signing out: this computer's open tabs are taken off the Hub first (publisher.h: ForgetThisDevice), then `done` runs, whether or not that worked (a Hub that cannot be reached must not keep the person
  // signed in). Without a Hub to ask (nothing open) `done` runs at once. A sign-out the Hub never heard of leaves the tabs on the other devices' lists until this computer signs in again,
  // and so does one with library edits still unsent: they are not published by a sign-out, and the Hub takes this computer's commands in order (desktop_replica.h: publish_held).
  void ForgetBeforeSignOut(base::OnceClosure done);
  // A sign-out started (DesktopSyncJoin::HoldPublishing): the round under way is given up and none starts while the hold stands. ForgetBeforeSignOut does not go through a round.
  void StopForSignOut();
  // The active pairing was closed by any path (DesktopSyncJoin::CloseActive: sign-out, a pairing the account service called stale and forgot, a switch of account, a move of the Hub, a rejoin): the
  // other computers' tabs it had are cleared, a round under way ends, and a reply it was still waiting for (the generation it was asked under is no longer current) is refused. Idempotent.
  void PairingClosed();
  // The service that settles the Profiles' ids is told what is linked (a Profile that lost its id and its file gets the id of its link).
  void NoteLinksToIdService();
  // QA enrollment only (no account stands behind it): connects again after its Stop.
  void QaConnect();
  // Whether `profile` is one of the Profiles this Mac keeps in step with its Hub (a Profile that syncs through this Mac's Hub link, whichever account is signed in where), and the Profile the
  // account is signed in on (nullptr when none or several): Settings of a linked Profile says so, and its sync controls act on the account's Profile.
  bool IsLinkedProfile(Profile* profile) const;
  Profile* AccountProfile() const { return SignedInProfile(); }
  // The folders (names in the user data directory) of the Profiles this Mac keeps in step with its Hub: the only ones it reads and sends (site icon sync asks, on every pass).
  std::set<std::string> LinkedFolders() const;
  // A joined computer: whether the Profile in this folder is in the library, or comes into it by itself (see Library).
  std::optional<bool> InLibrary(const std::string& folder) const;
  // Runs `then` once that can be told, as far as it can: until the Hub has answered in this run, from the lists that the replica keeps.
  void WhenListsAreKnown(base::OnceClosure then);
  // A joined computer: whether the Hub answered when it was asked last, and takes what this computer has to say.
  bool HubAnswers() const;
  // Nobody is signed in who could sync this computer.
  bool SignedOut() const { return !SignedInProfile(); }
  std::set<std::string> SourceFolders() const;
  // The same with the Hub's id of each Profile (the order of the Space row names Profiles that are not loaded too: look_sync_browser.cc).
  std::map<std::string, std::string> SourceProfiles() const;
  // The Hub's ids of the browser's nodes, as the last round left them.
  const phone_sync::NodeIds& node_ids() const { return ids_cache_; }
  // The same, or null while they are not known: before the first round of a run has read them, or when they are lost.
  const phone_sync::NodeIds* known_node_ids() const { return ids_read_ && !ids_cache_.lost() ? &ids_cache_ : nullptr; }
  // Whether `profile` (not signed in itself) belongs to the account signed in on another Profile of this Mac (mac_sync_policy.h: ProfileAccountLine). Settings > Account and Welcome never offer such a
  // Profile a sign-in of its own.
  ProfileAccountLine AccountLineFor(Profile* profile) const;
  // (Whether this computer shares its open tabs and what it is called are phone_sync::ShareStore's, the same choice for a Hub computer and a joined one. Only the Profiles linked to the Hub are ever
  // read, so only their tabs are shared. Turned off, they leave the other devices' lists once, also when no Profile is linked: ForgetOwed.)
  // What Welcome step 11 shows: {state, hubName, have, total, ownSpaces, ownPins, profile, linked, error}.
  base::DictValue WelcomeFacts() const;

  // ---- The first pull (first_pull_policy.h; docs/plans/onboarding-first-pull.md) ----
  // A Mac that joins a Hub in Welcome ends setup with the one-time pull of the Hub's Profiles: the last screen of the first-run window shows each Hub Profile and its progress, the first-run flow is
  // not finished until it is done, and no browser window shows meanwhile (one hidden window per target Profile is made, never shown). The record lives in Local State (`crescent.first_pull`), so a
  // quit and a restart bring the screen back. After 2 minutes without progress the screen offers Open the browser now: the pull then goes on in the background.
  bool PullPending();
  // What the pull screen shows: {state, phase, hubName, hubProfile, rows:[{name,state,have,total,listed}], have, total, block, way, tryAgain, diagnostics, openNow, done, listed:[..], details:{..}}.
  base::DictValue PullFacts();
  // Whether Welcome's Finish must wait for the pull: the first-run window of a Mac that joined a Hub, whose pull is not done and not left. `profile` is the Profile Welcome runs in.
  bool PullHoldsFinish(Profile* profile);
  // Try again: a round at once, whatever the back-off.
  void PullTryAgain();
  // Open the browser now: the pull goes on in the background. False when there is nothing to leave.
  bool PullOpenNow();
  // Whether the first-run flow must end without its own continuation because the pull's prepared windows are to be revealed instead (and clears it). The flow then ends as an abandoned one
  // (Chromium marks first run finished, clears Crescent's pending flag and runs no continuation), so that no second window is made.
  bool TakeRevealOwed();
  // After the flow ended: the Hub-hosting Profile's prepared window is shown, the others stay hidden and are marked handed off, and everything queued while the windows were held (Chromium's
  // original startup request, links and files, the Dock, the menu, a notification's settings) is delivered once, in order, into it.
  void PullReveal();
  // Whether closing the first-run window is quitting: the pull is pending, or this Mac has joined a Hub in Welcome and its pull has not begun (closing then must not end setup).
  bool PullHoldsClose();
  // The held-back browser (first_pull_gate.h): no window shows while the pull is pending or its window is not revealed yet. Requests that would have shown one are queued.
  bool PullHoldsWindows();
  // A regular window of `profile` is one this pull holds (its folder is a target of the pull); the windows of unrelated Profiles are not.
  bool PullHoldsWindowOf(const Profile* profile);
  bool QueueRequest(const first_pull::Request& request);
  bool SwallowCommand(int command);
  void KeepStartup(const base::CommandLine& command_line, const base::FilePath& cur_dir, Profile* profile, const std::vector<GURL>& first_run_urls);

  // What the replica's worker hands back (mac_sync.cc).
  struct ReadResult;
  struct SendResult;
  struct Round;

 private:
  friend class base::NoDestructor<MacSync>;
  MacSync();
  ~MacSync() override;

  // net::NetworkChangeNotifier::NetworkChangeObserver, base::PowerSuspendObserver: a wake source (mac_sync_policy.h: Wake).
  void OnNetworkChanged(net::NetworkChangeNotifier::ConnectionType type) override;
  void OnResume() override;
  void WakeFor(Wake wake);
  void StartWatch();
  void OnWatched(std::string answer);
  // Crescent Cloud's socket: opened while a hosted replica is open and linked, and only ever a hint to pull.
  void StopHostedWatch();
  bool MaintainHostedWatch();  // true when the open replica is a hosted one
  void OnHostedWatchPrepared(uint64_t generation, std::unique_ptr<sync::HostedWatchRequest> request);
  void OnHostedWatchEvent(uint64_t generation, HostedWatchSocket::Event event);
  void PingHostedWatch(uint64_t generation);
  void ArmHostedPing(uint64_t generation);
  void RetryHostedWatch(uint64_t generation);
  void QueueHostedTick();
  bool ReleaseGone(uint64_t round);
  void OnReleased(uint64_t round, std::string folder, std::string remote, bool hub_deleted, std::string name, bool ok);
  bool ProfileReadable(Profile* profile);
  void RollBackLinkId();
  // The round holding an unfinished link is going (EndRound, PairingClosed): the Profile's own id goes back unless the link was made (mac_sync_policy.h: LinkCutShort).
  void CutLinkShort();
  void OnLinkTaskDone(uint64_t round, bool made);
  void MakeProfileFor(const std::string& remote, const std::u16string& name, base::WeakPtr<BrowserWindowInterface> window);
  void OnFolderHolding(uint64_t pairing, std::string remote, std::u16string name, base::OnceCallback<void(Profile*)> made, std::string folder);
  void CreateInFolder(const base::FilePath& path, const std::u16string& name, base::OnceCallback<void(Profile*)> done);
  void NotMade(const std::string& remote);
  void Dropped(const std::string& remote, uint64_t pairing);
  // The whole library on every Mac (mac_sync_policy.h): one step of it, when there is one to make and nothing else is under way.
  struct LibraryWork {
    std::vector<std::string> bring, sync, window;  // Profiles of the library to make here; folders to put in the library; folders to make a never-shown window for
    bool empty() const { return bring.empty() && sync.empty() && window.empty(); }
  };
  LibraryWork LibraryWorkNow();
  void KeepLibraryWhole();
  void OnLibraryLook(uint64_t pairing, std::set<std::string> opened);
  bool PrepareLibraryWindow(Profile* profile);
  void LoadForLibrary(const std::string& folder, base::OnceCallback<void(Profile*)> then);
  void LibraryStepDone(const std::string& key, bool ok);
  LibraryMemory ReadLibraryMemory() const;
  void WriteLibraryMemory(const LibraryMemory& memory);
  void SaveNotices();
  void AddNotice(Notice notice);
  void TellSpacesGone(const mass_removal::SpacesGone& gone);
  void Tick();
  // The first pull (see PullPending).
  void EnsurePullLoaded();
  // Saves the record to Local State, commits it and READS IT BACK from disk (a commit's callback does not say whether the write worked): `then` is told whether the file holds the record as it stands now.
  void SavePull(base::OnceCallback<void(bool)> then = base::OnceCallback<void(bool)>());
  bool PullDurable() const;
  void ReleaseOrphanedPull();
  bool BeginPull(const std::string& hub_profile, const std::vector<sync::HubProfileInfo>& others, int64_t cursor, const std::map<std::string, sync::HubNode>& hub, const std::string& joining_folder);
  bool BeginJoinBeforeLink(uint64_t round, Profile* profile, const std::string& remote);
  void AfterPullSaved(bool saved);
  bool ReconcilePull();
  // Rejected pending entries (a foreign folder for a Hub Profile this pull claims) are taken off the replica's list and out of the record, and read back, before they can ever become linkable.
  void DropRejectedPending(const first_pull::CreationFacts& facts);
  void OnPendingDropped(first_pull::PendingLink link, bool ok);
  // The reveal needs a window to show; with none possible the pull screen stays (see first_pull::WindowPossible). Also kept: the requests queued meanwhile.
  bool RevealPossible();
  bool RevealRestricted();
  first_pull::CreationFacts CreationFactsNow();
  void CreateForPull(const std::string& remote, const std::string& reserved_folder);
  // A folder is reserved by CLAIMING it on disk (first_pull_policy.h: ClaimOf), in a task that may block; `done` gets the claimed folder, or an empty path when none could be claimed now.
  void ReserveFolder(const std::string& remote, int attempts_left, base::OnceCallback<void(base::FilePath)> done);
  void OnFolderClaimed(std::string remote, base::FilePath path, int attempts_left, base::OnceCallback<void(base::FilePath)> done, bool claimed);
  void OnPullFolderReserved(std::string remote, base::FilePath path);
  void OnPullFolderSaved(std::string remote, base::FilePath path, bool saved);
  void CreateProfileAt(const std::string& remote, const base::FilePath& path);
  void OnReservationChecked(std::string remote, base::FilePath path, bool owned);
  // The Keep choice: the destination and the decision are saved together, then the exclusion is noted in the replica, then the Hub's own Profile is made in the reserved folder.
  void BeginKeepApart(std::string hub_profile, std::string kept_folder);
  void OnKeepFolderReserved(std::string hub_profile, std::string kept_folder, base::FilePath path);
  void OnKeepSaved(std::string hub_profile, base::FilePath path, bool saved);
  void NoteKeptApart();
  void SaveDone();
  void OnDoneSaved(bool saved);
  void NoteProfileFor(const std::string& remote, const std::string& folder);
  void AfterProfileNoted(std::string remote, std::string folder, base::WeakPtr<BrowserWindowInterface> window, bool open_window_if_none, base::FilePath path, bool ok);
  void OnPullProfileLoaded(std::string folder, Profile* profile);
  void OnWaitingProfileLoaded(std::string folder, Profile* profile);
  void DeliverWaiting();
  void SaveWaiting(bool with_queue = false);
  void LoadWaiting();
  void OnMarkersRead(std::set<std::string> folders, std::pair<std::map<std::string, std::string>, std::map<std::string, std::string>> read);
  void MaybeWriteMarker();
  void OnMarkerWritten(bool ok);
  void EnsurePullWindows();
  void CommitProfilesVerified(uint64_t round, std::vector<Profile*> profiles, base::OnceCallback<void(bool)> done, int tries = 3);
  void NotePullApplied(const Round& round, const first_pull::RoundWrites& writes);
  void DeliverQueued(BrowserWindowInterface* primary, const std::map<std::string, BrowserWindowInterface*>& prepared);
  void EvaluatePull();
  void UpdatePullProgress();
  void UpdatePullNames(const std::map<std::string, sync::HubNode>& hub);
  first_pull::Block PullBlock() const;
  bool PullScreenWanted() const;
  bool Eligible(Profile** candidate) const;
  Profile* SignedInProfile() const;
  void StartRound(RoundReason kind);
  void OnRead(uint64_t round, ReadResult read);
  void DoLinkStep(uint64_t round);
  void FinishLink(uint64_t round, bool ok);
  bool BindStandIns(Round& round);
  // After a round: what is still under a container the Hub has in the Trash with a mark is moved to its live place (publisher.h: RescueOrphans), and a round comes again within a minute while there are some.
  void RescueAfterRound();
  std::set<std::string> not_done_;  // the actions the last apply round ran and could not make (mass_removal::ActionKey): they go last in the next plan
  crescent::sync::RescueState rescue_state_;  // when each orphan was first seen as one (in memory only)
  bool rescue_running_ = false;
  int64_t rescue_last_ms_ = 0;
  void SaveStandIns(uint64_t round);
  bool HeldByAnother(const phone_sync::NodeIds& ids, const std::string& folder, const std::string& space) const;
  first_pull::TargetFacts PullTarget(const std::string& remote) const;
  bool EndedForAMove(uint64_t round);
  void ApplyStep(uint64_t round);
  void NoteUnplaced(const sync::ApplyPlan& plan, const sync::PublishSnapshot& snapshot, const std::map<std::string, sync::HubNode>& hub);
  void AfterApplyWrites(uint64_t round, bool wrote_ids, bool changed_browser);
  void SaveRecordThen(uint64_t round, std::string record, base::OnceClosure then);
  void WriteRoundRecord(uint64_t round, bool record_changed, std::string record);
  void OnShareChanged(phone_sync::ShareStore::Change change);
  // No linked Profile has a window to send a snapshot for (none is linked, or none has one open): what this computer still owes the Hub about its own open tabs goes by itself, the forget while
  // sharing is off and the rows of a Profile whose last window was closed (phone_sync_collect.h: OwnTabsWithoutCoverage; publisher.h: ForgetThisDevice, CloseProfileTabs). True when a round's step
  // was taken up by it.
  bool OwnTabsOwed(uint64_t round, const std::set<std::string>& closed_profiles);
  void SendStep(uint64_t round);
  void OnSent(uint64_t round, SendResult sent);
  void EndRound(uint64_t round, bool failed);
  // Crescent Cloud's sweep of unused saved pages (mac_sync_policy.h: MaySweep).
  void MaybeSweep(bool hosted);
  void OnSwept(std::string answer);
  void SetPhase(View::Phase phase, const std::string& error = std::string());
  void Notify() { callbacks_.Notify(); }
  void Qa(base::DictValue event);
  void QaState(const phone_sync::NodeIds& ids);
  void RunQaEdits();
  void ProcessQaEdits(std::string text);
  void KeepApart(uint64_t round);
  void OnNewProfile(std::string remote, std::u16string name, base::WeakPtr<BrowserWindowInterface> window, bool open_window_if_none, Profile* profile);
  Profile* ProfileOfFolder(const std::string& folder) const;

  View view_;
  base::RepeatingClosureList callbacks_;
  base::RepeatingTimer timer_;
  base::OneShotTimer round_watchdog_;  // a round that never ends (a callback that never came back) is let go of after five minutes
  bool started_ = false;
  void ReadLinksForScan(base::FilePath user_data, SavedPairings pairings);
  void ScanSyncedAccountsNow(base::FilePath user_data, SavedPairings pairings, SavedLinks links);
  void OnSyncedAccountsRead(SyncedScan scan);
  bool synced_accounts_known_ = false, learning_synced_accounts_ = false;  // LearnSyncedAccounts
  int synced_account_looks_ = 0;                                           // looks that could not read everything
  std::map<std::string, std::string> unsettled_accounts_;                  // SyncedScan::unsettled
  uint64_t round_counter_ = 0;
  // A link task asked for by a round that ended before its answer: (round id, local folder, the Profile's own id before the link, the Hub Profile's id). Its answer decides the Profile's id.
  struct CutLink {
    uint64_t round;
    std::string folder, old_id, remote;
  };
  std::vector<CutLink> cut_links_;
  uint64_t pairing_generation_ = 0;  // bumped whenever the active pairing closes (PairingClosed); a round remembers the one it was asked under
  std::unique_ptr<Round> round_;
  Choice choice_ = Choice::kNone;
  base::WeakPtr<BrowserWindowInterface> choice_window_;
  std::vector<std::pair<std::string, std::string>> links_;  // (local folder, remote Profile id), as the replica has them
  std::map<std::string, int> own_id_load_failures_;  // per folder: times the Profile the Hub deleted could not be opened to give it an id of its own (ReleaseGone)
  phone_sync::NodeIds ids_cache_;                           // the ids as the last round left them: for looking at the browser between rounds
  bool ids_read_ = false;                                   // a round has left them there (QA edits, which write them, wait for that)
  std::map<std::string, crescent::sync::OpenTabSaved> open_tab_saved_;  // what the record and the Hub had saved for this computer's rows (a blank title's, the saved page) at the last read: what a look counts in a row's size (OpenTabSavedRows)
  // The other computers' open tabs the Hub's tree last showed (read on the replica's sequence with the members of its verified chain), and what the sidebar shows of them. Kept between rounds,
  // projected through ids_cache_ after a round has adopted the Hub's Spaces, only for the Profiles linked here; cleared when the pairing ends, this computer is removed or the vault changes.
  std::unique_ptr<crescent::OtherComputersFeed> other_feed_;
  std::string other_vault_;  // the vault the rows were read from
  void ProjectOtherComputers();
  void TakeOtherMembers(uint64_t asked_under, ReadResult& read);
  bool windowless_scanned_ = false;     // they have been read once
  uint64_t round_after_scan_ = 0;       // the round that waits for that first read (ApplyStep)
  bool ids_checked_ = false;            // ids.json was looked at with them too (RecoverIdsByProfile), once in each run
  int64_t owed_again_ms_ = 0;           // when a round for a send that is still owed (send_owed_) may be made again
  bool refreshing_windowless_ = false;  // the Preferences files of the linked Profiles that are not loaded are being read (RefreshWindowlessLinked)
  void RefreshWindowlessLinked();
 public:
  // The last window of a Profile was closed, or a Profile that unloaded after that has been read again: a round is asked for now, so that what was changed there goes within seconds and not at the next looks.
  void WindowClosed();

 private:
  // What the last sends proved, for what Settings says of each Profile: the Hub's ids of those a send has spoken for, of those with a change that waits to be settled, and whether the last look saw
  // something that is not sent yet.
  std::set<std::string> sent_profiles_, held_profiles_;
  std::map<std::string, uint64_t> library_keys_, sent_library_keys_;  // each linked Profile's library as the last look found it, and as it was last sent (LibraryKeys)
  std::string qa_lines_;
  bool qa_edits_pending_ = false;
  std::string qa_edits_text_;  // edits read from the QA file, made when no round is under way
  phone_sync::PublishGate gate_;
  phone_sync::ApplyCoverage coverage_;
  bool local_change_ready_ = false;
  bool send_owed_ = false;
  bool requested_ = false;
  bool merge_actor_pending_ = false;  // the next send is the link's merge: its commands carry the actor sync / mac-link
  bool hub_mac_known_absent_ = false;
  bool move_paused_ = false;              // PauseForMove
  bool qa_stopped_ = false;               // the QA enrollment's own Stop (it has no account to hold the pause)
  std::map<std::string, int> unplaced_rounds_;  // per Hub Profile: how many apply rounds in a row had something skipped that could not be placed (the line shows after two)
  bool watching_ = false;                 // a long poll is under way on the replica's sequence
  bool sweeping_ = false;                 // a look at the sweep is
  int64_t sweep_due_ms_ = 0;              // when the next one comes (wall clock)
  int64_t watch_started_ms_ = 0, watch_not_before_ms_ = 0;
  std::unique_ptr<HostedWatchSocket> hosted_watch_;
  std::string hosted_watch_key_;  // vault and Hub key of the replica the socket is for
  uint64_t hosted_watch_generation_ = 0;
  bool hosted_watch_starting_ = false;
  DeviceLook device_look_;
  bool hosted_watch_open_ = false;
  bool hosted_pull_pending_ = false;
  int hosted_watch_failures_ = 0;
  int64_t hosted_watch_not_before_ms_ = 0;
  base::OneShotTimer hosted_watch_timer_;
  base::OneShotTimer hosted_tick_;
  int64_t next_look_ms_ = 0;              // the browser is not read again before this (mac_sync_policy.h: LookGapMs)
  mass_removal::Answers answers_;
  std::map<std::string, int64_t> refused_until_;          // Hub Profile id -> when it is sent again: a Profile whose send was refused rests, the others go on
  std::map<std::string, std::string> refused_name_;       // and what it is called, for Settings
  std::map<std::string, uint64_t> adding_;     // Hub Profile id -> the pairing that asked for its Profile (MakeProfileFor)
  std::vector<std::string> pending_remotes_;  // Hub Profiles a local Profile was made for that is not linked yet
  bool library_decided_ = false;          // what this Mac keeps to itself was decided (or read) for this pairing
  bool library_working_ = false;          // a step of KeepLibraryWhole is under way,
  int64_t library_began_ms_ = 0;          // since
  std::map<std::string, std::pair<int, int64_t>> library_rests_;  // what a step failed for (a folder, or a Profile of the library): how often, and when it is tried again
  std::set<std::string> library_seen_;    // folders a look has seen
  std::set<std::string> library_opened_;  // folders that had a window before (saved tabs on disk)
  std::set<std::string> kept_folders_;    // the replica's kept-apart list, as the last round read it
  std::set<std::string> own_window_remotes_;  // AddHubProfile(own_window): opened in a window of their own once made
  base::CallbackListSubscription share_subscription_;
  bool forget_done_ = false;  // the Hub was found to hold nothing of this computer's open tabs since sharing was last turned off
  std::set<std::string> close_done_;  // the Profiles (the Hub's ids) whose rows were closed on the Hub since their last window closed
  bool notices_loaded_ = false;
  int64_t last_pull_ms_ = -1;
  int64_t not_before_ms_ = 0;
  int failures_ = 0;
  // The first pull. `pull_` is the record (Local State: kFirstPullPref), loaded once and then the one copy: every change is saved at once.
  first_pull::Record pull_;
  bool pull_loaded_ = false;
  std::set<first_pull::PendingLink> pull_dropping_;   // rejected pending entries whose removal was asked and has not answered
  bool reveal_refused_ = false;       // Open the browser now (or a reveal) found no window that can be shown: the pull screen says so and setup is not ended
  size_t queue_saved_ = 0;            // how many queued requests were last saved while a reveal was blocked (so they survive a quit)
  bool reveal_owed_ = false;          // the pull screen was left (done, or Open the browser now): the prepared windows are revealed after the flow ends
  bool pull_dismissed_ = false;       // Open the browser now was pressed before the pull had begun (there was no record to leave)
  bool startup_owed_ = false;         // this pull owns the first-run continuation that was just dropped: Chromium's startup request is kept (once) for its reveal
  std::string pull_verified_;         // the record's text as it was last READ BACK from disk (SavePull): what is durable
  first_pull::MarkerPost marker_post_;  // the first-join marker file is being written (cleared when the replica refuses the task: first_pull_policy.h)
  int pull_saves_ = 0;                // saves of the record that were asked and not read back yet
  bool done_unsaved_ = false;         // the pull is done and its screen is up, but the record that says so is not confirmed on disk: nothing is revealed yet
  bool done_saving_ = false;
  bool kept_noted_ = false;           // the Keep exclusion is in the replica's own kept list (this run)
  bool kept_noting_ = false;
  bool prefs_unverified_ = false;     // an apply round's Profile prefs were not confirmed on disk: the next round that would count verifies them first
  std::set<std::string> window_blocked_;  // names of target Profiles the browser may not make a window for now (shutdown, a policy, forced private mode): said on the pull screen
  first_pull::Progress pull_progress_;
  bool holding_for_reveal_ = false;   // the pull is done or left and its window is not revealed yet: no window shows, and requests queue (first_pull_gate.h)
  std::vector<first_pull::Request> waiting_;  // requests that named a Profile with no prepared window at the reveal: kept until that Profile's own window is ready, never opened in another Profile
  std::set<std::string> waiting_loading_;
  std::set<std::string> pull_marker_read_;                 // folders whose reservation marker was read (first_pull::OwnedFolder)
  std::map<std::string, std::string> pull_marker_owner_;   // folder -> the Hub Profile id its marker names
  std::map<std::string, std::string> pull_folder_id_;      // folder -> the id in its Preferences file (crescent.profile_id), read with the markers: for a Profile that is not loaded (a rejoin's old one)
  bool lists_known_ = false;                               // a round read the replica's pending list and rejoin pairs since this pairing began (first_pull::CreationFacts::lists_known)
  using StoredLists = std::pair<std::set<std::string>, std::set<std::string>>;  // the folders that are linked or wait to be, and those kept apart
  std::optional<StoredLists> stored_lists_;  // as the replica had them before the Hub answered (WhenListsAreKnown)
  std::vector<std::pair<std::string, std::string>> relink_pairs_;  // (folder, Hub Profile id) of the rejoin pairs the last round read
  std::set<std::string> live_hub_profiles_;                // the Hub Profile ids that are live as of the last read of the Hub's tree (empty until one was read)
  bool pull_marker_reading_ = false;
  bool reconcile_blocked_round_ = false;  // a round ended without linking because the reconcile was still waiting for the record or the markers: it is asked for again when that settles
  first_pull::Queue queue_;           // what was asked of the browser while its windows were held, delivered once at the reveal
  std::set<std::string> pull_loading_;                                      // folders of target Profiles that are being loaded (a restart)
  std::vector<std::pair<std::string, std::string>> pull_pending_links_;     // (folder, Hub Profile id) of the replica's pending list, as the last round read it
  bool ineligible_ = false;           // the last Tick found that this Mac does not sync (no account, or the pairing ended)
  std::set<std::string> pull_in_flight_;               // Hub Profile ids a Profile is being made for now
  std::map<std::string, std::string> pull_names_;      // Hub Profile id -> its name on the Hub
  std::map<std::string, std::string> pull_icons_;      // Hub Profile id -> the icon of its first Space on the Hub ("" when it has none)
  std::set<std::string> pull_covered_;                 // the Hub Profiles the last apply round could read
  size_t pull_actions_left_ = 0;                       // what the last apply round left of its plan
  std::map<std::string, int> pull_have_, pull_total_;  // per Hub Profile: items brought in, items it has on the Hub
  base::WeakPtrFactory<MacSync> weak_{this};
};

}  // namespace crescent::mac_sync

#endif  // CRESCENT_MAC_SYNC_H_
