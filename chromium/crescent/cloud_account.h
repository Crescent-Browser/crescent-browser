// Copyright 2026 Crescent Authors. MIT License.
// A Profile's Crescent Cloud account: email sign-in, the signed-in account
// and sign-out. See cloud_account_policy.h for the protocol rules and
// cloud_session_store.h for where the token is kept.
//
// Nothing here runs unless the user acts: sign-in starts from Settings, the
// session is checked when Settings > Account opens, and sign-out revokes only
// this device. The one exception is linking a phone through the account
// (cloud_account_policy.h): while this Profile is signed in and phone sync is
// on, the browser asks the accounts service now and then whether a phone of the
// same account wants to be linked. No telemetry.
#pragma once

#include <cstdint>
#include <memory>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/supports_user_data.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "build/build_config.h"
#include "crescent/cloud_account_policy.h"
#include "crescent/cloud_session_store.h"
#include "crescent/keychain_retry_policy.h"
#include "url/gurl.h"

class Profile;
class ScopedProfileKeepAlive;

namespace base {
class SequencedTaskRunner;
}
namespace content {
class WebContents;
}
namespace network {
class SimpleURLLoader;
}
namespace os_crypt_async {
class Encryptor;
}

namespace crescent::cloud {

// What the Account page shows.
struct AccountView {
  enum class Kind {
    kLoading,     // Reading the stored session.
    kSignedOut,
    kSignedIn,
    kSigningOut,
  };
  Kind kind = Kind::kLoading;
  std::u16string name;       // kSignedIn
  std::u16string email;      // kSignedIn
  std::u16string message;    // Status or error, if any.
};

class CloudAccount : public base::SupportsUserData::Data {
 public:
  // The account of `profile`; nullptr for Incognito and Guest Profiles.
  static CloudAccount* ForProfile(Profile* profile);

  explicit CloudAccount(Profile* profile);
  CloudAccount(const CloudAccount&) = delete;
  CloudAccount& operator=(const CloudAccount&) = delete;
  ~CloudAccount() override;

  using SetupReply = base::OnceCallback<void(std::string)>;
  void OnboardingSetup(std::string action, SetupReply done);
  bool IsOnboardingHost() const;
  // `starting_ok`: also true while this Mac's own Hub start is still under way (never finished), which "releaseStart" first lets go.
  bool CanReleasePendingHost(bool starting_ok = false) const;
  // This Mac hosts the account's Hub and the account service says its setup is finished (the Recovery Kit was confirmed).
  bool IsFinishedHost() const;
  bool IsOnboardingClient() const;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  // ---- Crescent Cloud (hosted sync) ----
  bool UsesHostedSync() const { return hosted_sync_; }
  // This browser can use hosted sync with the accounts service it talks to.
  bool HostedAvailable() const;
  // This Profile chose Crescent Cloud for the signed-in account (kept across restarts).
  bool HostedChosen() const;
  bool MayChooseHostedSync() const;
  // Welcome's cloudEntitlement: {state, plan, devices, storageBytes} (cloud_account_policy.h: HostedEntitlementAnswer), or {error}.
  using EntitlementReply = base::OnceCallback<void(base::DictValue)>;
  void HostedEntitlement(EntitlementReply done);
  // The Stripe page where the signed-in account buys this plan, or why there is none (cloud_account_policy.h: HostedCheckoutRefusal). Nothing is sold here to an account
  // that has a Personal Hub (the Hub computer's Settings > Account moves it: hosted_move.h), nor to one whose answer is not known yet, and the accounts service
  // answers a page only to a sign-in that can make the vault it would pay for.
  using CheckoutReply = base::OnceCallback<void(GURL page, std::string problem)>;
  void HostedCheckout(std::string_view plan, std::string_view interval, CheckoutReply done);
  // The account service's last answer named a Personal Hub for this account.
  bool AccountHasPersonalHub() const;
  // This Mac made the account's vault (or is making it).
  bool IsHostedFounder() const;
  // The Recovery Kit made with the vault can still be saved here (Settings > Account offers it; nothing waits for it). ReadHostedKit gives its code, "" when there is none or the core is busy;
  // ConfirmHostedKit: the person has it, and this Mac forgets the code.
  bool HostedKitWaiting() const;
  void ReadHostedKit(base::OnceCallback<void(std::string code)> done);
  void ConfirmHostedKit(base::OnceCallback<void(bool saved)> done);
  // The service's or the sync core's code for why Crescent Cloud is not working, "" when nothing is wrong (HostedProblemText).
  std::string HostedProblem() const;
  // This Mac asked to join the account's vault, and no computer of the vault has answered yet.
  bool HostedJoinWaiting() const { return !hosted_enrollment_.empty(); }
  // The number the other computer shows beside Allow while this Mac waits ("" when it does not wait).
  std::u16string HostedJoinNumberHere() const { return HostedJoinWaiting() ? hosted_join_number_ : std::u16string(); }
  // A device asks to join the vault (the sync service's hint, hosted_watch_socket.h), or the person came to this computer (mac_sync_policy.h: DeviceLookDue): it looks now instead of at its next minute. Each asks the person, and the one where
  // Allow is chosen lets it in, as long as the plan has room: the key stays with the person's devices, so one of them has to do it. (From 2026-12-19 to 2026-12-29 nobody was asked.)
  static void LookForJoiningDevices();
  // Said in Settings on the Mac that let a device in, until it is dismissed. "" when there is nothing to say.
  std::u16string HostedJoinedNote() const;
  void DismissHostedJoinedNote();
  bool MayAddHostedProfile(Profile* profile) const;
  void AddHostedProfile(Profile* profile, SetupReply done);
#endif
  // 2026-12-06: a Mac signed in to an account that has a Hub cannot stop syncing or go on without it ("Stop syncing this Mac" and the connecting step's "Use without multi-device sync" are gone):
  // its only way out is SignOut(), which keeps everything on the Mac, local only, and signing in again goes back onto the Hub with the pairing and links it kept.
  // A Mac that hosts the account's Hub cannot sign out (mac_sync_policy.h: MaySignOut); SignOutBlockedText() says why, "" when it may.
  std::u16string SignOutBlockedText() const;
  // How many Profiles of this computer are known to be signed in to this Profile's account, this one included: the others only when the account service has confirmed their session in this run. With two or more, one of them may sign out and the others keep the Hub.
  int ProfilesSignedInToThisAccount() const;
  // This Mac hosts this account's Hub: the account service said so (IsOnboardingHost), or, when it has not answered (offline, an error, a sign-out that failed), Local State records this
  // account as the owner of the Hub on this Mac (kHubOwnerPref). The Hub Mac never signs out on a missing answer.
  bool HostsHubHere() const;
  // The account service's last lookup said this account has no Hub yet (it may then be used without multi-device sync).
  bool AccountHasNoHub() const { return setup_unclaimed_; }
  // The Hub Mac removed this Mac (this account's own pairing is revoked): it is signed out of the account in every Profile, and told so (mac_sync_policy.h: StepForRemovedMac). Signing in again to the same
  // account sets the old connection aside and joins as a new Mac; the Profile links the old connection held are kept, so the same Profiles are linked again by ID (desktop_sync_join.h).
  void CheckRemovedByHub();
  void RetryOnboardingRoute(std::string endpoint, SetupReply done);
  // The pairing code of the account's Hub, pasted by the person on a computer the account can't link by itself (cloud_account_policy.h: MayLinkThroughAccount; the state
  // "pairingCode"). "connecting": the code is being used. "pairingCode": it was not one, or nothing waits for a code.
  void PairWithCode(const std::string& code, SetupReply done);
  void ScheduleOnboardingCompletion();
  bool MayInitializeLocally() const;
  bool MayImportHere() const;
  bool HasAccountReplica() const;
  // The Hub Mac removed this Mac: this account's own pairing is open here and its phase is "revoked". CheckRemovedByHub() signs the Mac out of the account (or, when it signed in again, joins again).
  bool HasRevokedReplica() const;
  bool IsAccountProfile() const;  // this Profile is the one the account is signed in on here (cloud_account_policy.h: AccountProfileFolder)
  // This Mac finished the first full pull from the Hub it joined (persisted; cloud_account_policy.h: ReplicaJoined).
  bool ReplicaJoined() const;
  // Whether THIS account's pairing is saved on this Mac (replica_slots.h: one per account), as far as this Mac can tell (cloud_account_policy.h: ReplicaOwner).
  ReplicaOwner SavedReplicaOwner() const;
  // The Hub this account's saved pairing is with, "" when it has none. Another account's pairing is never reported here.
  std::string SavedRelationship() const;
  // This account's pairing record (its slot, or the legacy pairing that is theirs or is shown to be).
  SlotRef OwnSlot() const;
  // Another account's pairing (or one nobody can be named for) is saved on this Mac: a Mac is either a Hub or a joining Mac, so this account cannot host here.
  bool OtherPairingHere() const;
  // The Hub this Mac hosts is another account's: this account cannot join here, retire it, claim it, or link its phones to it.
  bool HubIsAnotherAccounts() const;
  // The stable id the account service gave this account ("" until the session has been checked once).
  std::string AccountId() const;
  // This Mac holds a Hub of its own on disk (a finished one it hosted earlier, or an unfinished one) and is not the account's current host: the Hub choices say what
  // using this Mac again, or joining another Mac's Hub, does to it.
  bool HasOldHubHere() const { return old_hub_on_disk_ && !IsOnboardingHost() && !HubIsAnotherAccounts(); }
  // This Mac chose "Use this Mac as my Hub" and the Hub that was already here was brought back for the account instead of a new one (its Recovery Kit and phones are as they were).
  bool ReusedOldHub() const { return reused_old_hub_ && IsOnboardingHost(); }
  // Why the last claim or join was refused (cloud_account_policy.h: SetupConflictName).
  std::string SetupConflictReason() const;
  AccountView View() const;
  base::CallbackListSubscription Subscribe(base::RepeatingClosure changed);

  // Reads the stored session the first time, then checks it with the server
  // (at most once a minute). Called when the Account page opens.
  void Refresh();
  // The password is used only for this request. Only the validated native
  // session is stored; the WebUI receives a short result, never the bearer.
  void EmailAuth(const std::string& mode, const std::string& email,
                 const std::string& password, const std::string& name, SetupReply done);
  // An external browser authenticates the user. Only the validated native
  // session reaches the Profile, and the reply carries a status string.
  void SocialAuth(std::string_view provider,
                  content::WebContents* initiating_contents,
                  base::RepeatingCallback<void(SocialAuthBrowserLaunch)> browser_opened,
                  SetupReply done);
  void CancelSocialAuth();
  // Available provider IDs, discovered asynchronously from the accounts host.
  // Subscribers are notified if the list changes.
  void RefreshSocialProviders();
  const std::vector<std::string>& SocialProviders() const;
  // Removes the saved session, revokes this device's session and forgets the
  // token, even when offline. Stays signed in, and says so, only when the session
  // could be neither revoked nor removed.
  void SignOut();
  // Moving the Hub to another computer (issue #274; crescent/hub_move.h): one request to the account service's hub-setup (lookup, offer, accept or cancel; the body is
  // cloud_account_policy.h: HubMoveBody) on a slot of its own, so that it never cancels or is cancelled by the setup's own requests. `done` runs with the HTTP status
  // (0: no answer) and the body; with 0 and "" when this Profile is not signed in.
  void HubMoveCall(std::string body, base::OnceCallback<void(int status, std::string body)> done);
  // Looks at the account service's answer about the Hub at once (the same step that runs once a minute), so that a computer that has just become the Hub, or stopped being it, says so now.
  void CheckSetupNow() {
    AskToJoinAgain();
    ContinueSetup();
  }
  // Somebody at this computer asks for a look ("Check now", "Check again"): a Mac that was turned away may then ask to join once more.
  void AskToJoinAgain() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    if (hosted_refusal_ == kJoinTurnedAway) hosted_refusal_.clear();
#endif
  }
  // The Hub’s person didn’t allow this Mac (the state "hubDenied"): it asks again only when this Mac’s person says so.
  void AskHubAgain();
  bool HubDenied() const;
  void NoteHubDenied();
  // A move of the Hub is under way on this computer (Local State crescent.hub_move is not empty): no answer of the account service is judged by the rules that host, join or forget a Hub.
  static bool HubMoveUnderWay();
  // ---- The move of the Hub to and from Crescent Cloud (hosted_move.h) ----
  // One request of the move to the accounts service (the hosted-hub routes and the hub-setup lookup), on a slot of its own. `done` runs with the HTTP status (0: no answer) and the
  // body; with 0 and "" when this Profile is not signed in.
  void HostedMoveCall(const std::string& method, const std::string& path, const std::string& body, base::OnceCallback<void(int status, std::string body)> done);
  // ---- A Crescent Cloud plan that ends (plan_end.h) ----
  // One request about this computer and the plan (/api/computers/this and /api/plan-end) to the accounts service, on a slot of its own. `done` runs with the HTTP status (0: no answer, one
  // is already on its way, or this Profile is not signed in) and the body.
  void PlanEndCall(const std::string& method, const std::string& path, const std::string& body, base::OnceCallback<void(int status, std::string body)> done);
  // The library is on this computer now: this Profile no longer asks for Crescent Cloud, and no longer counts as one of its computers.
  void ForgetHostedChoice();
  // The library moved and this account's pairing went after it (hosted_follow.h): what this session held about the old place is let go.
  void FollowedLibrary();
  // A move is kept on this computer and its own part is not finished (Local State crescent.hosted_move): the other ways this computer changes what it is stand aside.
  static bool HostedMoveUnderWay();
  // This computer is setting its Hub aside, or has, for Crescent Cloud: nothing starts it.
  static bool HostedMoveSetsHubAside();
  // The local identifier of an account's pairing with Crescent Cloud, and the accounts service this browser talks to.
  static std::string HostedRelationshipOf(const std::string& account);
  static GURL ServiceOrigin();
  // The installation's hash as the account service sees it (SHA-256 of Local State crescent.hub_installation, hex), "" before one was made.
  static std::string InstallationHash();
  // From the first window of this Profile: looks for phones of the same
  // account that ask to be linked, whenever phone sync is on and this Profile
  // is signed in (it reads the stored session then). A no-op otherwise.
  void StartLinking();
  // How many Profiles' accounts are signed in right now, among the Profiles loaded in this browser (their session is in memory, whether or not
  // its file has been written yet). Linking a phone needs exactly one (cloud_account_policy.h); PhoneSync asks again just before it approves.
  static int SignedInCount();
  // The loaded Profiles that are signed in, by path. `include_signing_out`: also the ones that are signing out right now.
  static std::vector<base::FilePath> SignedInPaths(bool include_signing_out = true);
  // At least one Profile is signed in and every signed-in loaded Profile is signed in to the SAME account (two Profiles of one Hub computer may be). A single signed-in Profile counts even when
  // its session has no account id (an older one); with several, a session with no id cannot be told from another account's, so they do not share one. A phone of that account is let in
  // by the one Profile that links (cloud_account_policy.h: ProfileThatLinksPhones); PhoneSync asks this where it used to ask for exactly one Profile.
  static bool SignedInProfilesShareOneAccount();
  // The loaded signed-in Profile that is the account's here (cloud_account_policy.h: AccountProfileFolder), empty when there is none or they are of several accounts. Sync uses this one.
  static base::FilePath AccountProfilePath();
  // Every Profile that is signed in as far as this browser knows, loaded or recorded (cloud_account_policy.h: SessionCandidates).
  static std::vector<AccountCandidate> Candidates();
  // The folder of the account's Profile by Candidates(), "" when there is none or they are of several accounts.
  static std::string AccountProfileFolderNow() { return AccountProfileFolder(Candidates()); }
  // The folders that sync reads and sends nothing of just now: managed by an organization, signed in to an account other than the one syncing here (`host`: the Hub's owner when it is known), or signed in
  // to another one since they were put in this account's library (FoldersSignedInElsewhere).
  static std::set<std::string> FoldersNeverSynced(bool host);
  // The folders that were signed in to another account since they were put in the library of the account syncing here (cloud_account_policy.h). Their link ends; the person can add them again.
  static std::set<std::string> FoldersSignedInElsewhere(bool host);
  // The folders that are signed in now to an account other than the one syncing here.
  static std::set<std::string> FoldersOfOtherAccountsNow(bool host) { return FoldersOfOtherAccounts(ActiveAccount(host, Candidates()), Candidates()); }
  // The person put the Profile of this folder in the library here: what it was signed in to before counts no more.
  static void TakenIntoLibrary(const std::string& folder);
  // Asked at every window that opens (cheap when there is nothing to do): when sync is set up on this computer (a pairing is saved or it hosts a Hub) and the Profile the account is recorded on is not loaded, it is
  // loaded with no window, so that sync starts with the browser and not with a window of that Profile. A failed load rests (LaunchLoadRest). A no-op for a person who does not sync.
  static void StartAtLaunch();

 private:
  static void LoadAccountProfileAtLaunch();
  static void RetryLaunchLoad(base::TimeDelta delay);
  static void OnAccountProfileLoaded(std::string folder, Profile* profile);
  static std::string ActiveAccount(bool host, const std::vector<AccountCandidate>& candidates);
  static bool ForgetFolder(const char* pref, const std::string& folder);  // true when Local State had it
  static bool DropRecord(const std::string& folder);  // (true when there was one) its saved session is gone or cannot be opened: which account it was is remembered (kProfileAccountsSincePref)
  static std::set<std::string>& ConfirmedSessions();  // the folders whose session the account service has confirmed in this run
  class SocialAttempt;
  class DeletedProfiles;
  enum class Phase { kNotLoaded, kLoading, kSignedOut, kSignedIn, kSigningOut };
  using ResponseCallback = base::OnceCallback<void(int status, std::string body)>;

  // `task` runs with the Encryptor that seals the session, when it is there (not at all if the account is gone). kAgain: a person is waiting, so a Keychain that refused the browser is asked again
  // (keychain_retry.h); kQuietly: what the browser has, or what an earlier ask got, and no prompt.
  void WithEncryptor(keychain_retry::Ask ask, base::OnceCallback<void(const os_crypt_async::Encryptor&)> task);
  void OnSessionFileRead(std::optional<std::vector<uint8_t>> sealed);
  void OnLoaded(std::optional<StoredSession> saved, bool key_refused = false);  // `key_refused`: the Keychain did not give the key, so nothing is known of the session
  void CheckSession();
  void OnSession(int status, std::string body);
  void SessionEnded();
  void OnEmailAuth(std::string mode, SetupReply done, int status, std::string body);
  void OnSocialProviders(int status, std::string body);
  void OnSocialListenerReady(std::string provider, int port);
  void OnSocialStart(int status, std::string body);
  void OnSocialBrowserOpened(SocialAuthBrowserLaunch launch);
  void OnSocialCallback(NativeAuthorizationCallback callback);
  void OnSocialToken(int status, std::string body);
  void OnSocialSession(std::string token, int status, std::string body);
  void FinishSocialAuth(std::string result);
  void SetSignedIn(StoredSession session);
  void OnSessionRemoved(bool removed);
  void RevokeSession(bool removed);  // the sign-out request itself
  void FarewellDone();               // this computer's leaving the account's list was answered, or waited for long enough
  void OnSignedOut(bool removed, int status, std::string body);
  // Seals the session and writes it. A session that could not be sealed stays in memory only, with its message, and is tried again (quietly) at each session check and when the Keychain gives a
  // key later in this run (a Try again of the Hub, OnUsableEncryptor), so that the person is not signed out at the next launch only because the first prompt was refused.
  void Store(keychain_retry::Ask ask = keychain_retry::Ask::kQuietly);
  void SessionSaved(const std::string& token, bool saved);
  void RetryUnsavedSession();
  void Forget();
  void Send(const char* method,
            std::string_view path,
            std::optional<std::string> body,
            bool with_token,
            ResponseCallback callback);
  // Any accounts-origin URL, on the given loader slot (sign-in and linking
  // each have their own, so neither cancels the other).
  void SendTo(const GURL& url,
              const char* method,
              std::optional<std::string> body,
              bool with_token,
              std::unique_ptr<network::SimpleURLLoader>* slot,
              ResponseCallback callback,
              std::optional<std::string_view> token_override = std::nullopt);
  void OnResponse(std::unique_ptr<network::SimpleURLLoader>* slot,
                  ResponseCallback callback,
                  std::optional<std::string> body);
  void Notify();
  // This computer was removed from this account's library (kRemovedByHubPref), and a person has signed in to the account in this Profile since: only that puts it back (mac_sync_policy.h: StepForRemovedMac).
  bool SignedInSinceRemoval() const;
  void ClearRemovedByHub();
  void NoteRemovedByHub();
  // Looks at the join's view whenever it changes (a pull learned that the Hub removed this Mac); runs CheckRemovedByHub from a fresh task.
  void WatchJoinForRemoval();
  // CheckRemovedByHub again in a few seconds (it could not act now: a setup request or a set-aside was under way).
  void RetryRemovedByHubCheck();
  // One-time (at the first read of the stored session): a build before 2026-12-06 may have left the Mac "stopped" (kJoinPausedPref).
  void ResumeFromLegacyStop();
  void SendSetup(std::string token, std::string action, SetupReply done, bool blocked);
  void OnSetupResponse(std::string session, std::string action, SetupReply done, int status, std::string body);
  // The rest of OnSetupResponse, once this Mac's disk has been looked at (a Hub of its own, on the file runner).
  void OnSetupAnswerChecked(std::string session, std::string action, SetupReply done, int status, std::string body, bool old_hub_on_disk);
  // The account service names this computer as the account's Hub while a Hub that is not yet the account's is here: it is judged before it is given (synced_accounts.h).
  void GiveHubHere(std::string session, std::string action, SetupReply done, int status, std::string body);
  void ContinueSetup();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  // One hosted step at a time; `done` of the step gets the setup state.
  void RunHosted(base::OnceCallback<void(SetupReply)> step, SetupReply done);
  void LookupHosted(SetupReply done);
  void OnHostedIdentity(SetupReply done, std::string body);
  void OnHostedVault(base::DictValue identity, SetupReply done, int status, std::string body);
  void ClaimHostedVault(SetupReply done);
  void OnHostedBound(base::DictValue identity, bool first_binding, SetupReply done, std::string body);
  void SetupHostedFounder(std::string action, SetupReply done);
  void StartHostedEnrollment(base::DictValue identity, SetupReply done);
  void PollHostedEnrollment(SetupReply done);
  void LookForDevices(int tries);
  void LetDevicesIn(base::OnceClosure done);
  void LetNextDeviceIn(std::vector<HostedJoinRequest> waiting, int tries, base::OnceClosure done);
  void LetDeviceIn(HostedJoinRequest request, std::vector<HostedJoinRequest> waiting, base::OnceClosure done);
  void TurnDeviceAway(std::string id, std::vector<HostedJoinRequest> waiting, base::OnceClosure done);
  // The question about one waiting device. It holds nothing up: the answer starts another look (LetDevicesIn), which carries it out.
  void AskAboutDevice(const HostedJoinRequest& request, size_t waiting);
  void AnswerAboutDevice(std::string id, std::string device, std::string key, bool allow);
  void ForgetJoinQuestions();
  void WithdrawHostedEnrollment();
  void AbandonHosted(std::string next, SetupReply done);
  void HostedMoved(SetupReply done);
  void FailHosted(std::string problem, SetupReply done);
  void PullHosted();
  void OnEntitlementSession(std::string token, EntitlementReply done, int status, std::string body);
  void OnEntitlementBilling(std::string token, std::string access, std::string plan, EntitlementReply done,
                            int status, std::string body);
  void SendHostedAccount(const char* method, std::string path,
                         std::optional<std::string> body, ResponseCallback done);
  bool OpenHostedReplica();
  bool HostedSlot() const;
#endif
  base::OneShotTimer setup_timer_;
  void DriveReplica(const std::string& relationship, bool registry_online, SetupReply done);
  void RequestDesktopLink(std::string session, SetupReply done);
  std::unique_ptr<network::SimpleURLLoader> setup_loader_;
  std::unique_ptr<network::SimpleURLLoader> move_loader_;  // HubMoveCall
  std::unique_ptr<network::SimpleURLLoader> hosted_move_loader_;  // HostedMoveCall
  std::unique_ptr<network::SimpleURLLoader> plan_end_loader_;     // PlanEndCall
  std::unique_ptr<network::SimpleURLLoader> farewell_loader_;     // DELETE /api/computers/this at sign-out
  base::OnceClosure after_farewell_;
  base::OneShotTimer farewell_timer_;
  std::string setup_request_;
  std::string host_relationship_;
  std::string releasable_relationship_;
  std::string registered_relationship_;  // the Hub the account service last said this account has, whatever Mac hosts it
  bool old_hub_on_disk_ = false;
  bool vault_not_moved_ = false;  // GiveHubHere had to set the Hub here aside and could not: "Try again" asks the account again (MayRetryStart)
  bool reused_old_hub_ = false;
  bool leftover_client_data_ = false;    // the last claim was refused for sync data of an earlier join
  bool parking_host_ = false;
  bool setup_client_ = false;
  std::string confirmed_setup_relationship_;
  bool setup_unclaimed_ = false;
  bool setup_local_ = false;
  base::TimeTicks last_replica_pull_;
  bool setup_owner_ = false;
  bool setup_ready_ = false;
  bool setup_initialized_ = false;

  // Linking a phone through the account.
  void UpdateLinking();
  void ScheduleLinkPoll(base::TimeDelta delay);
  void LinkPoll();
  void OnLinkRequests(int status, std::string body);
  // Only one Profile of this browser may be signed in for a phone to link by itself: the Hub is the whole browser's, so a phone of another
  // account would see this Profile's Spaces too. Checked on the file runner (every Profile's session file), then the code is made.
  void OnSignedInProfiles(LinkRequest request, std::vector<base::FilePath> signed_in);
  // This Profile is the one that links phones now (cloud_account_policy.h: ProfileThatLinksPhones, over the Profiles with a window that are signed in to this account). Every window of every
  // Profile gets the same answer, so a phone is linked by one Profile, and when that one signs out or goes the next ask names the remaining one.
  bool LinksPhonesHere() const;
  // The loaded Profiles signed in to this account (this one included), by path; ones that are signing out, or whose sign-out failed, are not in it.
  std::vector<base::FilePath> SameAccountPaths() const;
  // Another loaded Profile is signed in to this account (one whose sign-out failed still holds the account's session and pairing, so it counts).
  bool AnotherProfileUsesThisAccount() const;
  // The other Profiles' observers are told (a Profile signed in or out: their Settings show whether Sign Out is held).
  void NotifyOtherProfiles();
  // This Profile's account id in Local State (kProfileAccountsPref), so that it is known to be signed in to it when it is closed and unloaded; removed when it signs out.
  void RecordAccount() const;
  void ForgetRecordedAccount() const;
  std::string announced_account_;  // the account this Profile was last signed in to when the other Profiles were told, "" when none
  // Every Profile's linking looks again (a Profile signed in or out, or went away: who links may have changed).
  static void UpdateAllLinking();
  void OnLinkCode(std::string id, uint64_t attempt, std::optional<std::string> pairing_url);
  void OnLinkAnswered(int status, std::string body);
  void LinkDone();
  // Ends the code this Profile handed out, if no phone has used it yet (sign-out, phone sync off, the Profile closing).
  void EndOwnLinkCode();

  const raw_ptr<Profile> profile_;
  const GURL origin_;
  const base::FilePath file_;
  scoped_refptr<base::SequencedTaskRunner> file_runner_;

  bool session_unsaved_ = false;  // the session is held in memory only: Store could not seal or write it
  base::CallbackListSubscription usable_encryptor_subscription_;

  Phase phase_ = Phase::kNotLoaded;
  std::optional<StoredSession> session_;
  base::TimeTicks last_check_;
  std::u16string message_;
  bool sign_out_failed_ = false;  // the last Sign Out could neither revoke nor remove the session

  std::unique_ptr<network::SimpleURLLoader> loader_;
  std::unique_ptr<network::SimpleURLLoader> provider_loader_;
  base::TimeTicks providers_checked_;
  std::vector<std::string> social_providers_;
  std::unique_ptr<SocialAttempt> social_attempt_;
  base::RepeatingClosureList observers_;

  bool link_enabled_ = false;  // StartLinking() was called
  bool linking_ = false;       // looking: signed in and phone sync on
  // This Profile stays loaded with no window open while it syncs (cloud_account_policy.h: KeepsProfileForSync); called whenever that may have changed.
  void HoldProfileForSync();
  // The same for every loaded Profile: one that signs in, signs out or closes changes what the others do.
  static void RefreshSyncHolds();
  std::unique_ptr<ScopedProfileKeepAlive> sync_hold_;
  bool loaded_at_launch_ = false;  // LoadAccountProfileAtLaunch loaded this Profile, with no window
  bool link_busy_ = false;     // a look (and its answer) is under way
  base::TimeTicks link_started_;
  base::OneShotTimer link_timer_;
  uint64_t link_attempt_ = 0;  // the PhoneSync link attempt this Profile made (MintLinkCode), until it ends
  std::unique_ptr<network::SimpleURLLoader> link_loader_;
  base::CallbackListSubscription phone_sync_subscription_;
  base::CallbackListSubscription join_subscription_;
  // A sign-out that CheckRemovedByHub started (the Hub Mac removed this Mac): once it has worked, the Profile says why (kSignedOutByHubPref). That the computer was removed was written down before (NoteRemovedByHub).
  bool signing_out_removed_ = false;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  bool hosted_sync_ = false;
  bool hosted_flow_ = false;
  std::string hosted_problem_;
  std::string hosted_elsewhere_;  // Windows: the account whose library another computer made while this one was making it
  std::string hosted_enrollment_;
  std::string hosted_refusal_;  // why a computer of the vault turned this Mac away ("no room"), kept until it is let in or the person tries again
  std::u16string hosted_join_number_;  // HostedJoinNumber of the key this Mac asks with
  int hosted_joined_ = 0;       // how many devices this Mac let in since the note about it was dismissed
  // Devices that ask to join here (AskAboutDevice): the request on screen, the requests the person allowed or turned away, and how often each device was turned away since Crescent started.
  std::string hosted_asking_;
  HostedJoinAllowed hosted_allowed_;
  std::set<std::string> hosted_refused_;
  std::map<std::string, int> hosted_turned_away_;
  std::unique_ptr<network::SimpleURLLoader> hosted_loader_;
  std::unique_ptr<network::SimpleURLLoader> withdraw_loader_;  // DELETE /api/hosted-hub/enroll/<id>
  std::unique_ptr<network::SimpleURLLoader> entitlement_loader_;
  std::unique_ptr<network::SimpleURLLoader> checkout_loader_;
  bool personal_hub_ = false;
#endif
  base::WeakPtrFactory<CloudAccount> social_weak_{this};
  base::WeakPtrFactory<CloudAccount> weak_{this};
};

}  // namespace crescent::cloud
