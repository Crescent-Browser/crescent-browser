// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/cloud_account.h"

#include <algorithm>
#include <set>
#include <utility>

#include "base/base64url.h"
#include "base/command_line.h"
#include "base/rand_util.h"
#include "base/uuid.h"
#include "components/prefs/pref_service.h"
#include "crescent/blocking_pack.h"
#include "crescent/desktop_sync_join.h"
#include "crescent/hosted_follow.h"
#include "crescent/keychain_retry.h"
#include "crescent/mac_sync_policy.h"
#include "crescent/replica_slots_prefs.h"
#include "crescent/workspace_prefs.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/no_destructor.h"
#include "base/scoped_observation.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/lifetime/browser_shutdown.h"
#include "chrome/browser/net/system_network_context_manager.h"
#include "chrome/browser/profiles/keep_alive/profile_keep_alive_types.h"
#include "chrome/browser/profiles/keep_alive/scoped_profile_keep_alive.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profile_manager_observer.h"
#include "chrome/browser/ui/profiles/profile_picker.h"
#include "components/os_crypt/async/browser/os_crypt_async.h"
#include "crescent/phone_sync.h"
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
#include "crescent/join_prompt.h"
#endif
#include "components/os_crypt/async/common/encryptor.h"
#include "content/public/browser/storage_partition.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "mojo/public/cpp/bindings/callback_helpers.h"
#include "net/http/http_request_headers.h"
#include "net/http/http_response_headers.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/url_response_head.mojom.h"
#include "url/origin.h"

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
#include "crescent/cloud_social_auth.h"
#include "chrome/browser/profiles/nuke_profile_directory_utils.h"
#include "crescent/computer_word.h"
#include "crescent/mac_sync.h"
#include "crescent/sync_cloud_qa.h"
#include "crescent/sync_replica_service.h"
#include "crescent/hub_claim.h"
#include "base/path_service.h"
#include "chrome/common/chrome_paths.h"
#include "crescent/phone_sync_collector.h"
#include "crescent/profile_delete.h"
#include "crescent/profile_id_service.h"
#include "crescent/profile_restoring.h"
#include "chrome/common/pref_names.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "crypto/hash.h"
#endif

namespace crescent::cloud {
namespace {

const char kUserDataKey[] = "crescent.cloud_account";

// Said next to a session that could not be sealed (Store); taken back when a later try saves it.
constexpr char16_t kSessionNotSavedText[] = u"Secure storage isn’t available, so you’ll need to sign in again next time.";

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
constexpr char kHostedHubPath[] = "/api/hosted-hub";
constexpr char kHostedEnrollPath[] = "/api/hosted-hub/enroll";

// The replica registry uses UUID-shaped local relationship identifiers. The
// account's hosted slot never aliases its existing Personal Hub relationship.
std::string HostedRelationship(std::string_view account) {
  const std::string hex = base::ToLowerASCII(base::HexEncode(
      crypto::hash::Sha256("crescent-hosted-replica:" + std::string(account))));
  return hex.substr(0, 8) + "-" + hex.substr(8, 4) + "-" + hex.substr(12, 4) +
      "-" + hex.substr(16, 4) + "-" + hex.substr(20, 12);
}
#endif

// Every CloudAccount alive (one per loaded Profile), for SignedInCount.
std::set<CloudAccount*>& LiveAccounts() {
  static base::NoDestructor<std::set<CloudAccount*>> accounts;
  return *accounts;
}

// Keep in sync with cloud_endpoints.h (kAccountsAnnotationId), which the
// network policy pins to the accounts hosts.
constexpr net::NetworkTrafficAnnotationTag kTrafficAnnotation =
    net::DefineNetworkTrafficAnnotation("crescent_cloud_accounts", R"(
      semantics {
        sender: "Crescent Cloud account"
        description:
          "Authenticates a browser Profile with the Crescent accounts service "
          "and coordinates discovery of the account's personal Hub."
        trigger:
          "The user opens the sign-in page, signs in, creates an account, requests a password-reset "
          "email or signs out. A signed-in Profile checks its session and "
          "looks for enrolled devices when personal Hub sync is enabled."
        data:
          "Email, password for account creation or sign-in, display name for "
          "account creation, a social provider and short-lived authorization "
          "proof when using social sign-in, and the account session token on authenticated "
          "requests. Personal Hub linking also exchanges its public identity, "
          "private network addresses and a short-lived enrollment invitation. "
          "A signed-in Mac also sends its name, platform, the identifier and size "
          "of the library it syncs through Crescent Cloud and, when a plan ends, "
          "its free disk space. Buying a Crescent Cloud plan in Welcome sends "
          "the chosen plan and asks for its payment page."
        destination: OTHER
        destination_other:
          "The Crescent Cloud accounts service (accounts.crescentbrowser.com)."
        internal {
          contacts {
            owners: "//crescent/cloud_account.cc"
          }
        }
        user_data {
          type: ACCESS_TOKEN
          type: CREDENTIALS
          type: EMAIL
        }
        last_reviewed: "2026-12-04"
      }
      policy {
        cookies_allowed: NO
        setting:
          "Shared sync is optional. Account setup and password reset are user-initiated."
        policy_exception_justification: "Not implemented."
      })");

constexpr base::TimeDelta kRequestTimeout = base::Seconds(30);
// The longest sign-out waits for this computer to be taken off the account's list before it ends the session.
constexpr base::TimeDelta kFarewellWait = base::Seconds(2);
// Opening the Account page checks the session at most this often.
constexpr base::TimeDelta kCheckInterval = base::Minutes(1);

GURL ConfiguredOrigin() {
  const auto* command_line = base::CommandLine::ForCurrentProcess();
  if (!command_line->HasSwitch(kAccountsOriginSwitch)) return AccountsOrigin(std::nullopt);
  return AccountsOrigin(command_line->GetSwitchValueASCII(kAccountsOriginSwitch));
}

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
std::string Base64Url(base::span<const uint8_t> bytes) {
  return base::Base64UrlEncode(bytes, base::Base64UrlEncodePolicy::OMIT_PADDING);
}
#endif

const char* SocialFailure(int status) {
  if (status == 0) return "offline";
  if (status == 429) return "rateLimited";
  return "failed";
}

}  // namespace

class CloudAccount::SocialAttempt final : public content::WebContentsObserver {
 public:
  SocialAttempt(content::WebContents* contents,
                base::RepeatingCallback<void(SocialAuthBrowserLaunch)> browser_opened,
                SetupReply reply,
                base::WeakPtr<CloudAccount> account)
      : WebContentsObserver(contents),
        browser_opened(std::move(browser_opened)),
        reply(std::move(reply)),
        account_(account) {}

  void WebContentsDestroyed() override {
    if (account_) account_->CancelSocialAuth();
  }

  base::RepeatingCallback<void(SocialAuthBrowserLaunch)> browser_opened;
  SetupReply reply;
  std::string state;
  std::string verifier;
  base::OneShotTimer expiry;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  std::unique_ptr<SocialAuthLoopback> loopback;
#endif

 private:
  base::WeakPtr<CloudAccount> account_;
};

// A Profile the person deletes is let go of at once: the hold would keep it loaded, and its files, until the browser quits.
class CloudAccount::DeletedProfiles : public ProfileManagerObserver {
 public:
  static void Watch() {
    static base::NoDestructor<DeletedProfiles> watch;
    auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
    if (manager && !watch->observation_.IsObserving()) watch->observation_.Observe(manager);
  }
  void OnProfileMarkedForPermanentDeletion(Profile* profile) override {
    for (CloudAccount* account : LiveAccounts()) {
      if (account->profile_ == profile) account->sync_hold_.reset();
    }
    // (What is recorded of the folder goes with it.)
    ForgetFolder(kProfileAccountsPref, profile->GetPath().BaseName().AsUTF8Unsafe());
    ForgetFolder(kProfileAccountsSincePref, profile->GetPath().BaseName().AsUTF8Unsafe());
    ForgetFolder(kSignedInElsewhereSeenPref, profile->GetPath().BaseName().AsUTF8Unsafe());
    RetryLaunchLoad(base::Seconds(1));  // (it may have been the account's Profile: another one of the account takes over)
  }
  void OnProfileManagerDestroying() override { observation_.Reset(); }

 private:
  base::ScopedObservation<ProfileManager, ProfileManagerObserver> observation_{this};
};

// static
void CloudAccount::RefreshSyncHolds() {
  for (CloudAccount* account : LiveAccounts()) account->HoldProfileForSync();
}

void CloudAccount::HoldProfileForSync() {
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager || !g_browser_process->local_state()) return;
  const auto* entry = manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(profile_->GetPath());
  const base::FilePath account_path = AccountProfilePath();
  const bool not_account_profile = account_path.empty() || account_path != profile_->GetPath();
  const bool keep = KeepsProfileForSync({.signed_in = session_ && (phase_ == Phase::kSignedIn || phase_ == Phase::kSigningOut),
                                         .hosts_hub = HostsHubHere(),
                                         .joined = ReplicaJoined(),
                                         .being_deleted = IsProfileDirectoryMarkedForDeletion(profile_->GetPath()),
                                         .ephemeral = entry && entry->IsEphemeral(),
                                         .not_account_profile = not_account_profile});
  if (!keep) {
    sync_hold_.reset();  // (with no window open the Profile is unloaded soon after, not in this call)
    return;
  }
  if (sync_hold_ || browser_shutdown::HasShutdownStarted()) return;
  DeletedProfiles::Watch();
  sync_hold_ = ScopedProfileKeepAlive::TryAcquire(profile_, ProfileKeepAliveOrigin::kBackgroundSync);
  // (Chromium keeps a Profile that was loaded with no window until it gets its first one. This hold has it now: when it is let go of, the Profile unloads like any other.)
  if (sync_hold_ && loaded_at_launch_) manager->ClearFirstBrowserWindowKeepAlive(profile_);
}

namespace {
bool ProfileFolderUsable(const std::string& folder) {
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager || folder.empty()) return false;
  const base::FilePath path = manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folder));
  const ProfileAttributesEntry* entry = manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(path);
  return entry && !entry->IsOmitted() && !entry->IsEphemeral() && !IsProfileDirectoryMarkedForDeletion(path);
}
bool ManagedFolder(const std::string& folder) {
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  const ProfileAttributesEntry* entry =
      manager ? manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folder))) : nullptr;
  return entry && (entry->GetIsManaged() == signin::Tribool::kTrue || entry->UserAcceptedAccountManagement());
}
}  // namespace

// static
std::vector<AccountCandidate> CloudAccount::Candidates() {
  std::vector<AccountCandidate> loaded;
  for (const CloudAccount* account : LiveAccounts()) {
    if (!account->session_ || (account->phase_ != Phase::kSignedIn && account->phase_ != Phase::kSigningOut)) continue;
    const std::string folder = account->profile_->GetPath().BaseName().AsUTF8Unsafe();
    loaded.push_back({.folder = folder, .account_id = account->session_->account_id, .hosts_hub = account->HostsHubHere(), .held = account->sync_hold_ != nullptr, .loaded = true, .managed = ManagedFolder(folder)});
  }
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  std::vector<AccountCandidate> recorded = local ? RecordedCandidates(local->GetDict(kProfileAccountsPref)) : std::vector<AccountCandidate>();
  if (local) {
    std::erase_if(recorded, [&](const AccountCandidate& one) { return !SavedSessionCounts(one.account_id, one.folder, local->GetString(kRemovedByHubPref), local->GetDict(kSignedInAfterRemovalPref), local->GetString(kHubOwnerPref)); });
  }
  // A Profile that is loaded and has read that it is signed out says so: an old record of it counts for nothing.
  for (const CloudAccount* account : LiveAccounts()) {
    if (account->phase_ != Phase::kSignedOut) continue;
    const std::string folder = account->profile_->GetPath().BaseName().AsUTF8Unsafe();
    std::erase_if(recorded, [&](const AccountCandidate& one) { return one.folder == folder; });
  }
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  for (AccountCandidate& one : recorded) {  // (loaded, and its session still being read: it is not loaded a second time, nor another one in its place)
    one.loaded = manager && manager->GetProfileByPath(manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(one.folder)));
    one.managed = ManagedFolder(one.folder);
  }
  return SessionCandidates(recorded, loaded, &ProfileFolderUsable);
}

// static
base::FilePath CloudAccount::AccountProfilePath() {
  const std::string folder = AccountProfileFolder(Candidates());
  if (folder.empty()) return base::FilePath();
  for (const CloudAccount* account : LiveAccounts()) {
    if (account->session_ && (account->phase_ == Phase::kSignedIn || account->phase_ == Phase::kSigningOut) && account->profile_->GetPath().BaseName().AsUTF8Unsafe() == folder) {
      return account->profile_->GetPath();
    }
  }
  return base::FilePath();  // (the account's Profile is not loaded yet: nothing syncs through another one meanwhile)
}

// static
std::set<std::string> CloudAccount::FoldersNeverSynced(bool host) {
  std::set<std::string> out;
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!manager || !local) return out;
  for (const ProfileAttributesEntry* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributes()) {
    if (entry->GetIsManaged() == signin::Tribool::kTrue || entry->UserAcceptedAccountManagement()) out.insert(entry->GetPath().BaseName().AsUTF8Unsafe());
  }
  const std::vector<AccountCandidate> candidates = Candidates();
  const std::string active = ActiveAccount(host, candidates);
  if (active.empty() && !AccountProfileFolder(candidates).empty()) return out;  // (one older session with no account id: the only Profile there is)
  out.merge(FoldersOfOtherAccounts(active, candidates));
  out.merge(cloud::FoldersSignedInElsewhere(local->GetDict(kProfileAccountsSincePref), active));
  return out;
}

// static
std::string CloudAccount::ActiveAccount(bool host, const std::vector<AccountCandidate>& candidates) {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (host && local && !local->GetString(kHubOwnerPref).empty()) return local->GetString(kHubOwnerPref);
  const std::string folder = AccountProfileFolder(candidates);
  for (const AccountCandidate& one : candidates) {
    if (one.folder == folder) return one.account_id;
  }
  return std::string();
}

// static
std::set<std::string> CloudAccount::FoldersSignedInElsewhere(bool host) {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  return local ? cloud::FoldersSignedInElsewhere(local->GetDict(kProfileAccountsSincePref), ActiveAccount(host, Candidates())) : std::set<std::string>();
}

// static
bool CloudAccount::ForgetFolder(const char* pref, const std::string& folder) {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!local || !local->GetDict(pref).Find(folder)) return false;
  base::DictValue dict = local->GetDict(pref).Clone();
  dict.Remove(folder);
  local->SetDict(pref, std::move(dict));
  return true;
}

// static
void CloudAccount::TakenIntoLibrary(const std::string& folder) {
  ForgetFolder(kProfileAccountsSincePref, folder);
  ForgetFolder(kSignedInElsewhereSeenPref, folder);
  for (const CloudAccount* account : LiveAccounts()) {
    if (account->profile_->GetPath().BaseName().AsUTF8Unsafe() == folder) account->RecordAccount();
  }
}

namespace {
base::OneShotTimer& LaunchRetryTimer() {
  static base::NoDestructor<base::OneShotTimer> timer;
  return *timer;
}
}  // namespace

// static
void CloudAccount::RetryLaunchLoad(base::TimeDelta delay) {
  if (!browser_shutdown::HasShutdownStarted()) LaunchRetryTimer().Start(FROM_HERE, delay, base::BindOnce(&CloudAccount::LoadAccountProfileAtLaunch));
}

namespace {
int g_launch_load_failures = 0;
base::TimeTicks g_launch_load_rests_until;
bool g_launch_load_running = false;
}  // namespace

// static
void CloudAccount::StartAtLaunch() {
  DeletedProfiles::Watch();  // (from the start: while two accounts are signed in here no Profile is the account's, and the deletion of one of them is what lets sync go on)
  static bool records_checked = false;
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (records_checked || !manager || !local) {
    LoadAccountProfileAtLaunch();
    return;
  }
  records_checked = true;
  // A record of a Profile whose saved session is gone (the browser quit while it was signing out), or cannot be opened any more (the Keychain has another key now), counts for nothing: left there, it would name an
  // account's Profile that is signed out, or stop sync for good as a second account. Looked at once, off this thread, before anything is chosen by it. A Keychain that only refuses the key says nothing of a session.
  std::vector<std::pair<std::string, base::FilePath>> files;
  for (const auto [folder, id] : local->GetDict(kProfileAccountsPref)) files.emplace_back(folder, SessionFilePath(manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folder)), ConfiguredOrigin()));
  if (files.empty()) {
    LoadAccountProfileAtLaunch();
    return;
  }
  keychain_retry::GetEncryptor(g_browser_process->os_crypt_async(), keychain_retry::Ask::kQuietly, base::BindOnce([](std::vector<std::pair<std::string, base::FilePath>> files, scoped_refptr<os_crypt_async::Encryptor> encryptor) {
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE},
        base::BindOnce(
            [](std::vector<std::pair<std::string, base::FilePath>> files, scoped_refptr<os_crypt_async::Encryptor> encryptor) {
              std::vector<std::string> gone;
              for (const auto& [folder, file] : files) {
                if (!base::PathExists(file)) {
                  gone.push_back(folder);
                } else if (keychain_retry::CanSeal(encryptor.get())) {
                  const std::optional<std::vector<uint8_t>> sealed = ReadSessionFile(file);
                  if (sealed && !OpenSession(*encryptor, *sealed)) gone.push_back(folder);
                }
              }
              return gone;
            },
            std::move(files), std::move(encryptor)),
        base::BindOnce([](std::vector<std::string> gone) {
          for (const std::string& folder : gone) {
            // (one that is signed in now has just been signed in: its file is on its way)
            if (std::ranges::none_of(LiveAccounts(), [&](const CloudAccount* account) { return account->session_ && account->profile_->GetPath().BaseName().AsUTF8Unsafe() == folder; })) DropRecord(folder);
          }
          RefreshSyncHolds();
          LoadAccountProfileAtLaunch();
        }));
  }, std::move(files)));
}

// static
bool CloudAccount::DropRecord(const std::string& folder) {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  const std::string* id = local ? local->GetDict(kProfileAccountsPref).FindString(folder) : nullptr;
  if (!id) return false;
  // (Which account the Profile was signed in to stays known: signed in to another one next, it is not taken for one that never had any.)
  if (const base::ListValue* had = local->GetDict(kProfileAccountsSincePref).FindList(folder); !had || !had->contains(*id)) {
    base::DictValue since = local->GetDict(kProfileAccountsSincePref).Clone();
    since.EnsureList(folder)->Append(*id);
    local->SetDict(kProfileAccountsSincePref, std::move(since));
  }
  return ForgetFolder(kProfileAccountsPref, folder);
}

// static
void CloudAccount::LoadAccountProfileAtLaunch() {
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!manager || !local || g_launch_load_running || browser_shutdown::HasShutdownStarted()) return;
  // Unusable Profiles are left out before one is picked, so that the next one of the account is.
  const std::vector<AccountCandidate> candidates = Candidates();
  const std::string folder = AccountProfileFolder(candidates);
  const auto chosen = std::ranges::find(candidates, folder, &AccountCandidate::folder);
  if (chosen == candidates.end()) return;
  // Nothing to do for a person who does not sync: no pairing of this account and no Hub of it on this computer. (A pairing an earlier build saved may not say whose it is: it may be this one's.)
  const ReplicaOwner saved = OwnerOfSlot(FindAccountSlot(local->GetDict(kAccountReplicasPref), ReadLegacy(local), chosen->account_id, {}).kind);
  const bool sync_set_up = !chosen->account_id.empty() && (local->GetString(kHubOwnerPref) == chosen->account_id || saved == ReplicaOwner::kThisAccount || saved == ReplicaOwner::kUnknown);
  if (!sync_set_up) return;
  const base::FilePath path = manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folder));
  LaunchLoadFacts facts;
  facts.sync_set_up = true;
  facts.welcome_open = ProfilePicker::IsFirstRunOpen();
  // (Loaded, and its saved session read or being read. One that something else loaded with no window, and whose session nobody has asked for, is started here as well.)
  facts.loaded = std::ranges::any_of(LiveAccounts(), [&](const CloudAccount* account) { return account->phase_ != Phase::kNotLoaded && account->profile_->GetPath() == path; });
  facts.resting = base::TimeTicks::Now() < g_launch_load_rests_until;
  facts.unusable = !ProfileFolderUsable(folder);
  if (!LoadsAccountProfileAtLaunch(folder, facts)) return;
  g_launch_load_running = true;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  HoldBlockingPackFor(path);  // (no window: released when it gets one, settings_services.cc)
#endif
  manager->LoadProfileByPath(path, /*incognito=*/false, base::BindOnce(&CloudAccount::OnAccountProfileLoaded, folder));
}

// static
void CloudAccount::OnAccountProfileLoaded(std::string folder, Profile* profile) {
  g_launch_load_running = false;
  if (!profile || browser_shutdown::HasShutdownStarted()) {
    const base::TimeDelta rest = LaunchLoadRest(++g_launch_load_failures);
    g_launch_load_rests_until = base::TimeTicks::Now() + rest;
    RetryLaunchLoad(rest + base::Seconds(1));  // (tried again by itself: a window may never open)
    return;
  }
  g_launch_load_failures = 0;
  phone_sync::TraceHomeEvent(base::DictValue().Set("event", "account-launch").Set("folder", folder));  // (the QA traces only)
  CloudAccount* account = ForProfile(profile);
  if (!account) return;
  account->loaded_at_launch_ = true;  // (Chromium keeps it loaded until it has a window, or until HoldProfileForSync has it: OnSessionFileRead lets go of one that turns out to be signed out)
  account->StartLinking();
  account->Refresh();
}

// static
CloudAccount* CloudAccount::ForProfile(Profile* profile) {
  if (!profile || profile->IsOffTheRecord() || profile->IsGuestSession()) return nullptr;
  auto* account = static_cast<CloudAccount*>(profile->GetUserData(kUserDataKey));
  if (!account) {
    phone_sync::StartProfileIdService();  // (Welcome signs a Profile in before any browser window exists: its id is settled from here on)
    auto owned = std::make_unique<CloudAccount>(profile);
    account = owned.get();
    profile->SetUserData(kUserDataKey, std::move(owned));
  }
  return account;
}

CloudAccount::CloudAccount(Profile* profile)
    : profile_(profile),
      origin_(ConfiguredOrigin()),
      file_(SessionFilePath(profile->GetPath(), origin_)),
      file_runner_(base::ThreadPool::CreateSequencedTaskRunner(
          {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
           base::TaskShutdownBehavior::BLOCK_SHUTDOWN})) {
  LiveAccounts().insert(this);
  // The Keychain gave a key later in this run (the person chose Try again somewhere): a session that could not be saved is saved now.
  usable_encryptor_subscription_ = keychain_retry::OnUsableEncryptor(base::BindRepeating(&CloudAccount::RetryUnsavedSession, weak_.GetWeakPtr()));
}

CloudAccount::~CloudAccount() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  ForgetJoinQuestions();
#endif
  LiveAccounts().erase(this);
  if (!browser_shutdown::HasShutdownStarted()) RefreshSyncHolds();  // (this Profile closed: the one that stays may be the one that syncs now)
  EndOwnLinkCode();
  // This Profile may have been the one that links phones: the Profiles that stay look again.
  if (link_enabled_) UpdateAllLinking();
  // The Profiles that stay may now be the only ones signed in to this account (their Settings say whether Sign Out is held).
  if (!announced_account_.empty()) NotifyOtherProfiles();
}

// static
int CloudAccount::SignedInCount() {
  return static_cast<int>(SignedInPaths().size());
}

// static
std::vector<base::FilePath> CloudAccount::SignedInPaths(bool include_signing_out) {
  std::vector<base::FilePath> paths;
  for (const CloudAccount* account : LiveAccounts()) {
    if (account->session_ && (account->phase_ == Phase::kSignedIn || (include_signing_out && account->phase_ == Phase::kSigningOut))) {
      paths.push_back(account->profile_->GetPath());
    }
  }
  return paths;
}

// static
bool CloudAccount::SignedInProfilesShareOneAccount() {
  std::vector<std::string> ids;
  for (const CloudAccount* account : LiveAccounts()) {
    if (!account->session_ || (account->phase_ != Phase::kSignedIn && account->phase_ != Phase::kSigningOut)) continue;
    ids.push_back(account->session_->account_id);
  }
  // None signed in: no. One signed in: yes, whether or not its session has an account id (an older session has none; it is the only Profile, so there is nothing to tell it from).
  if (ids.size() <= 1) return !ids.empty();
  // Several: a session with no account id cannot be told from another account's, so only ids that are all there and all equal are one account.
  return !ids.front().empty() && std::all_of(ids.begin(), ids.end(), [&](const std::string& id) { return id == ids.front(); });
}

std::vector<base::FilePath> CloudAccount::SameAccountPaths() const {
  std::vector<base::FilePath> paths;
  if (!session_ || session_->account_id.empty()) return paths;
  for (const CloudAccount* account : LiveAccounts()) {
    // A Profile whose sign-out failed is stuck, not a Profile that can keep the Hub (LinksPhonesHere leaves it out too): it is not "the other Profile" that lets this one sign out.
    if (account->session_ && KeepsTheAccount(account->phase_ == Phase::kSignedIn, account->sign_out_failed_, account->session_->account_id == session_->account_id)) {
      paths.push_back(account->profile_->GetPath());
    }
  }
  return paths;
}

bool CloudAccount::AnotherProfileUsesThisAccount() const {
  if (!session_ || session_->account_id.empty()) return false;
  // (Also one that is not loaded and is recorded as signed in to it: its pairing is the same.)
  const std::string own = profile_->GetPath().BaseName().AsUTF8Unsafe();
  for (const AccountCandidate& one : Candidates()) {
    if (one.folder != own && one.account_id == session_->account_id) return true;
  }
  for (const CloudAccount* account : LiveAccounts()) {
    // (A Profile whose sign-out failed still holds the account's session and pairing, so it counts here.)
    if (account != this && account->phase_ == Phase::kSignedIn && account->session_ && account->session_->account_id == session_->account_id) return true;
  }
  return false;
}

void CloudAccount::NotifyOtherProfiles() {
  // A copy: an observer may open or close a window while the list is walked. Only the observers are told (not Notify(), which would ask every Profile to look at linking again).
  const std::vector<CloudAccount*> accounts(LiveAccounts().begin(), LiveAccounts().end());
  for (CloudAccount* account : accounts) {
    if (account != this && LiveAccounts().contains(account) && account->phase_ == Phase::kSignedIn) account->observers_.Notify();
  }
}

void CloudAccount::RecordAccount() const {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!local || !session_ || session_->account_id.empty()) return;
  const std::string folder = profile_->GetPath().BaseName().AsUTF8Unsafe();
  {
    const base::ListValue* had = local->GetDict(kProfileAccountsSincePref).FindList(folder);
    if (!had || !had->contains(session_->account_id)) {
      const bool another = had && !had->empty();
      base::DictValue since = local->GetDict(kProfileAccountsSincePref).Clone();
      since.EnsureList(folder)->Append(session_->account_id);
      local->SetDict(kProfileAccountsSincePref, std::move(since));
      if (another) local->CommitPendingWrite();  // (another account than before: known from now on, also after a kill)
    }
  }
  const std::string* known = local->GetDict(kProfileAccountsPref).FindString(folder);
  if (known && *known == session_->account_id) return;
  base::DictValue dict = local->GetDict(kProfileAccountsPref).Clone();
  dict.Set(folder, session_->account_id);
  local->SetDict(kProfileAccountsPref, std::move(dict));
}

void CloudAccount::ForgetRecordedAccount() const {
  // (It may have been the account's Profile: another one of the account takes over, and is loaded when it is not.)
  if (ForgetFolder(kProfileAccountsPref, profile_->GetPath().BaseName().AsUTF8Unsafe())) RetryLaunchLoad(base::Seconds(1));
}

// static
std::set<std::string>& CloudAccount::ConfirmedSessions() {
  static base::NoDestructor<std::set<std::string>> confirmed;
  return *confirmed;
}

int CloudAccount::ProfilesSignedInToThisAccount() const {
  // This one, and the others whose session the account service has confirmed in this run. A record of a Profile that is not loaded, or a session that was only read from the disk, may have ended long ago: a computer that
  // is the Hub would sign out for it, and then nobody is signed in there.
  int count = 0;
  const std::string own = profile_->GetPath().BaseName().AsUTF8Unsafe();
  for (const base::FilePath& path : SameAccountPaths()) {
    if (path == profile_->GetPath() || ConfirmedSessions().contains(path.BaseName().AsUTF8Unsafe())) ++count;
  }
  if (!session_ || session_->account_id.empty()) return count;
  for (const AccountCandidate& one : Candidates()) {
    const bool loaded = std::ranges::any_of(LiveAccounts(), [&](const CloudAccount* account) { return account->phase_ != Phase::kNotLoaded && account->profile_->GetPath().BaseName().AsUTF8Unsafe() == one.folder; });
    if (one.folder != own && !loaded && one.account_id == session_->account_id && ConfirmedSessions().contains(one.folder)) ++count;
  }
  return count;
}

bool CloudAccount::LinksPhonesHere() const {
  if (!session_ || phase_ != Phase::kSignedIn || session_->account_id.empty()) return false;
  // Only a Profile that can link at all is a candidate: one with a window (StartLinking), signed in to this account, and not stuck in a sign-out that failed.
  std::vector<LinkProfile> candidates;
  int own = -1;
  for (const CloudAccount* account : LiveAccounts()) {
    if (!account->link_enabled_ || account->phase_ != Phase::kSignedIn || !account->session_ || account->sign_out_failed_ ||
        account->session_->account_id != session_->account_id) {
      continue;
    }
    if (account == this) own = static_cast<int>(candidates.size());
    candidates.push_back({account->profile_->GetPath().BaseName().AsUTF8Unsafe(), account->IsOnboardingHost()});
  }
  return own >= 0 && ProfileThatLinksPhones(candidates) == own;
}

// static
void CloudAccount::UpdateAllLinking() {
  // A copy: a look can start a read of a session, never remove an account, but the list is not walked while it could change.
  const std::vector<CloudAccount*> accounts(LiveAccounts().begin(), LiveAccounts().end());
  for (CloudAccount* account : accounts) {
    if (LiveAccounts().contains(account) && account->link_enabled_) account->UpdateLinking();
  }
}

AccountView CloudAccount::View() const {
  AccountView view;
  view.message = message_;
  switch (phase_) {
    case Phase::kNotLoaded:
    case Phase::kLoading:
      view.kind = AccountView::Kind::kLoading;
      break;
    case Phase::kSignedOut:
      view.kind = AccountView::Kind::kSignedOut;
      // The Hub Mac signed this Profile out: said in plain words in Settings and in Welcome's sign-in step until it signs in again. Never over a message of its own (a sign-in that
      // failed says why), and never on another Profile.
      if (view.message.empty() && profile_->GetPrefs()->GetBoolean(kSignedOutByHubPref))
        view.message = base::UTF8ToUTF16(std::string(crescent::mac_sync::kSignedOutByHubText));
      break;
    case Phase::kSigningOut:
      view.kind = AccountView::Kind::kSigningOut;
      break;
    case Phase::kSignedIn:
      view.kind = AccountView::Kind::kSignedIn;
      if (session_) {
        view.name = base::UTF8ToUTF16(session_->name);
        view.email = base::UTF8ToUTF16(session_->email);
      }
      break;

  }
  return view;
}

base::CallbackListSubscription CloudAccount::Subscribe(base::RepeatingClosure changed) {
  return observers_.Add(std::move(changed));
}

void CloudAccount::Notify() {
  if (phase_ != Phase::kSignedIn) {
    setup_client_ = setup_owner_ = setup_unclaimed_ = setup_local_ = false;
    host_relationship_.clear();
    releasable_relationship_.clear();
    registered_relationship_.clear();
    reused_old_hub_ = false;
    setup_ready_ = setup_initialized_ = false;
    confirmed_setup_relationship_.clear();
    last_replica_pull_ = base::TimeTicks();
    setup_timer_.Stop();
    setup_request_.clear();
  }
  RefreshSyncHolds();
  observers_.Notify();
  // Who links phones may change with this Profile's state (signed in, signing out, signed out): every Profile that links looks again, this one included.
  UpdateAllLinking();
  // The other Profiles' Settings show whether their Sign Out is held (it is, for the last Profile signed in to the Hub's account): when this Profile signed in or out, they are told.
  const std::string account = phase_ == Phase::kSignedIn && session_ && !sign_out_failed_ ? session_->account_id : std::string();
  if (account != announced_account_) {
    announced_account_ = account;
    NotifyOtherProfiles();
  }
}

void CloudAccount::WithEncryptor(
    keychain_retry::Ask ask,
    base::OnceCallback<void(const os_crypt_async::Encryptor&)> task) {
  // Not kept in this object: a refusal of the Keychain is not remembered here for the rest of the run (keychain_retry_policy.h), so each use asks for the Encryptor again.
  keychain_retry::GetEncryptor(
      g_browser_process->os_crypt_async(), ask,
      base::BindOnce(
          [](base::WeakPtr<CloudAccount> account, base::OnceCallback<void(const os_crypt_async::Encryptor&)> task,
             scoped_refptr<os_crypt_async::Encryptor> encryptor) {
            if (account && encryptor) std::move(task).Run(*encryptor);
          },
          weak_.GetWeakPtr(), std::move(task)));
}

void CloudAccount::Refresh() {
  if (phase_ == Phase::kNotLoaded) {
    phase_ = Phase::kLoading;
    // A fresh profile has no ciphertext to decrypt. Let it browse or start
    // sign-in without waiting for macOS to unlock a keychain.
    file_runner_->PostTaskAndReplyWithResult(
        FROM_HERE, base::BindOnce(&ReadSessionFile, file_),
        base::BindOnce(&CloudAccount::OnSessionFileRead, weak_.GetWeakPtr()));
    Notify();
    return;
  }
  if (phase_ == Phase::kSignedIn &&
      (last_check_.is_null() || base::TimeTicks::Now() - last_check_ >= kCheckInterval)) {
    CheckSession();
  }
}

void CloudAccount::OnSessionFileRead(std::optional<std::vector<uint8_t>> sealed) {
  if (!sealed) {
    OnLoaded(std::nullopt);  // (there is no saved session: a record of one is from before, e.g. the browser quit while the account service was being told of a sign-out)
    return;
  }
  // Reading what an earlier run saved: at a launch, nobody is waiting for a prompt.
  WithEncryptor(keychain_retry::Ask::kQuietly, base::BindOnce(
      [](base::WeakPtr<CloudAccount> account, std::vector<uint8_t> bytes,
         const os_crypt_async::Encryptor& encryptor) {
        if (account) account->OnLoaded(OpenSession(encryptor, bytes), /*key_refused=*/!keychain_retry::CanSeal(&encryptor));
      }, weak_.GetWeakPtr(), std::move(*sealed)));
}

void CloudAccount::OnLoaded(std::optional<StoredSession> saved, bool key_refused) {
  if (phase_ != Phase::kLoading) return;
  // A token goes only to the service that issued it. Another's (this Profile was run against another accounts service) is left where it is, unread from here on.
  if (saved && !SessionBelongsTo(*saved, origin_)) saved.reset();
  session_ = std::move(saved);
  if (session_) session_->origin = origin_.spec();
  phase_ = session_ ? Phase::kSignedIn : Phase::kSignedOut;
  const std::string folder = profile_->GetPath().BaseName().AsUTF8Unsafe();
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (session_ && local && !SavedSessionCounts(session_->account_id, folder, local->GetString(kRemovedByHubPref), local->GetDict(kSignedInAfterRemovalPref), local->GetString(kHubOwnerPref))) {
    // This computer was removed from the account's library, and this session is from before that: it is no sign-in (mac_sync_policy.h: StepForRemovedMac). It ends here, and the Profile says why.
    profile_->GetPrefs()->SetBoolean(kSignedOutByHubPref, true);
    message_ = base::UTF8ToUTF16(std::string(crescent::mac_sync::kSignedOutByHubText));
    session_.reset();
    phase_ = Phase::kSignedOut;
    file_runner_->PostTask(FROM_HERE, base::BindOnce(base::IgnoreResult(&EndSessionFile), file_));
  }
  if (!session_) {
    if (key_refused) {
      g_launch_load_rests_until = base::TimeTicks::Now() + LaunchLoadRest(100);  // (a Keychain that refuses the key says nothing of the session, so the record stays; the Profile is not loaded again and again for it)
    } else if (DropRecord(folder)) {  // (a record of a session that is not there, or cannot be opened, is from before)
      RetryLaunchLoad(base::Seconds(1));  // (it may have been the account's Profile: another one of the account takes over)
    }
    if (loaded_at_launch_) {
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce([](base::WeakPtr<Profile> profile) {
        auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
        if (profile && manager) manager->ClearFirstBrowserWindowKeepAlive(profile.get());  // (it was loaded for sync, with no window, and is not signed in: it may unload)
      }, profile_->GetWeakPtr()));
    }
  }
  if (session_) {
    RecordAccount();
    ResumeFromLegacyStop();
    WatchJoinForRemoval();
    RefreshSyncHolds();  // (it may be the account's Profile: loaded at the start with no window, it is held from here)
  }
  Notify();
  if (session_) CheckSession();
}

void CloudAccount::CheckSession() {
  if (!session_) return;
  last_check_ = base::TimeTicks::Now();
  Send("GET", "get-session", std::nullopt, /*with_token=*/true,
       base::BindOnce(&CloudAccount::OnSession, weak_.GetWeakPtr()));
}

// The service no longer takes this session: signed out here, which closes the account's pairing (Forget) with nothing more of the library published.
void CloudAccount::SessionEnded() {
  Forget();
  message_ = u"Your Crescent Cloud session ended. Sign in again to reconnect.";
  Notify();
}

void CloudAccount::OnSession(int status, std::string body) {
  if (phase_ != Phase::kSignedIn || !session_) return;
  // After a sign-out that didn't work: only the session ending matters. It is not
  // saved again, and the line saying why stays.
  if (sign_out_failed_ && ParseSession(status, body, nullptr) != SessionCheck::kSignedOut) return;
  AccountInfo info;
  switch (ParseSession(status, body, &info)) {
    case SessionCheck::kSignedIn:
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
      if (!setup_timer_.IsRunning())
        setup_timer_.Start(FROM_HERE, base::Seconds(1), this, &CloudAccount::ContinueSetup);
#endif
      message_.clear();
      if (info.name != session_->name || info.email != session_->email ||
          (!info.id.empty() && info.id != session_->account_id)) {
        session_->name = info.name;
        session_->email = info.email;
        if (!info.id.empty()) session_->account_id = info.id;
        Store();
      } else if (session_unsaved_) {
        Store();  // not saved yet: tried again at each check, and the words come back if it still cannot be
      }
      RecordAccount();
      if (ConfirmedSessions().insert(profile_->GetPath().BaseName().AsUTF8Unsafe()).second) NotifyOtherProfiles();  // (another one may be able to sign out now)
      break;
    case SessionCheck::kSignedOut:
      // The token expired or was revoked elsewhere.
      SessionEnded();
      return;
    case SessionCheck::kUnknown:
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
      // The account service did not answer as it should (a 5xx, a busy moment): a Mac that holds this account's pairing goes on syncing with its Hub, which does not need the
      // account service, and the check is made again in a minute. (Found on a real joined Mac, 2026-12-07: one failed check right after a restart left it not syncing, with the
      // Hub Mac's "Phone sync" card shown in place of its own, until Settings was opened again.)
      if ((!session_->relationship.empty() || ReplicaJoined() || SavedReplicaOwner() == ReplicaOwner::kThisAccount) && !setup_timer_.IsRunning())
        setup_timer_.Start(FROM_HERE, base::Seconds(1), this, &CloudAccount::ContinueSetup);
      base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
          FROM_HERE, base::BindOnce([](base::WeakPtr<CloudAccount> self) {
            if (self && self->phase_ == Phase::kSignedIn && self->session_) self->CheckSession();
          }, weak_.GetWeakPtr()), kCheckInterval);
#endif
      message_ = status == 0 ? u"Can’t reach Crescent Cloud right now."
                             : u"Crescent Cloud couldn’t check your account right now.";
      break;
  }
  Notify();
}

void CloudAccount::EmailAuth(const std::string& mode, const std::string& email,
                             const std::string& password, const std::string& name,
                             SetupReply done) {
  if (phase_ != Phase::kSignedOut || loader_ || social_attempt_) {
    std::move(done).Run("busy");
    return;
  }
  const bool signup = mode == "signup";
  const bool reset = mode == "reset";
  if ((!signup && !reset && mode != "signin") || email.empty() || email.size() > 320 ||
      email.find('@') == std::string::npos || password.size() > 2048 ||
      (!reset && password.empty()) || (signup && (name.empty() || name.size() > 512))) {
    std::move(done).Run("invalidInput");
    return;
  }
  base::DictValue request;
  request.Set("email", email);
  if (reset) {
    request.Set("redirectTo", origin_.Resolve("/reset-password").spec());
  } else {
    request.Set("password", password);
    if (signup) request.Set("name", name);
  }
  const char* path = reset ? "request-password-reset" : signup ? "sign-up/email" : "sign-in/email";
  Send("POST", path, base::WriteJson(request), false,
       base::BindOnce(&CloudAccount::OnEmailAuth, weak_.GetWeakPtr(), mode, std::move(done)));
}

void CloudAccount::OnEmailAuth(std::string mode, SetupReply done, int status, std::string body) {
  if (phase_ != Phase::kSignedOut) {
    std::move(done).Run("busy");
    return;
  }
  if (status < 200 || status >= 300) {
    const auto response = ParseObject(body);
    const auto* code = response ? response->FindString("code") : nullptr;
    const char* result = "failed";
    if (status == 0) result = "offline";
    else if (status == 429) result = "rateLimited";
    else if (code && *code == "EMAIL_NOT_VERIFIED") result = "unverified";
    else if (mode == "signin" && (status == 401 || (code && *code == "INVALID_EMAIL_OR_PASSWORD"))) result = "invalid";
    else if (status == 400 || status == 422) result = "invalidInput";
    std::move(done).Run(result);
    return;
  }
  if (mode != "signin") {
    std::move(done).Run(mode == "signup" ? "verifyEmail" : "resetSent");
    return;
  }
  auto saved = ParseEmailSession(body);
  if (!saved) {
    std::move(done).Run("failed");
    return;
  }
  SetSignedIn(std::move(*saved));
  CheckSession();
  Notify();
  std::move(done).Run("signedIn");
}

void CloudAccount::RefreshSocialProviders() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  const auto now = base::TimeTicks::Now();
  if (provider_loader_ || (!providers_checked_.is_null() &&
                           now - providers_checked_ < kCheckInterval)) {
    return;
  }
  SendTo(origin_.Resolve("/api/config"), "GET", std::nullopt, false,
         &provider_loader_,
         base::BindOnce(&CloudAccount::OnSocialProviders, weak_.GetWeakPtr()));
#endif
}

const std::vector<std::string>& CloudAccount::SocialProviders() const {
  return social_providers_;
}

void CloudAccount::OnSocialProviders(int status, std::string body) {
  if (status != 200) return;
  providers_checked_ = base::TimeTicks::Now();
  auto providers = ParseNativeSocialProviders(body);
  if (providers != social_providers_) {
    social_providers_ = std::move(providers);
    Notify();
  }
}

void CloudAccount::SocialAuth(std::string_view provider,
                              content::WebContents* initiating_contents,
                              base::RepeatingCallback<void(SocialAuthBrowserLaunch)> browser_opened,
                              SetupReply done) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (!std::ranges::contains(social_providers_, provider) || !initiating_contents ||
      initiating_contents->GetBrowserContext() != profile_.get() ||
      !initiating_contents->GetTopLevelNativeWindow()) {
    std::move(done).Run("unavailable");
    return;
  }
  if (phase_ != Phase::kSignedOut || loader_ || social_attempt_) {
    std::move(done).Run("busy");
    return;
  }

  social_attempt_ = std::make_unique<SocialAttempt>(
      initiating_contents, std::move(browser_opened), std::move(done), weak_.GetWeakPtr());
  social_attempt_->state = Base64Url(base::RandBytesAsVector(32));
  social_attempt_->verifier = Base64Url(base::RandBytesAsVector(32));
  social_attempt_->expiry.Start(
      FROM_HERE, base::Minutes(15),
      base::BindOnce(&CloudAccount::FinishSocialAuth, social_weak_.GetWeakPtr(), "expired"));
  social_attempt_->loopback = SocialAuthLoopback::Listen(
      social_attempt_->state,
      base::BindOnce(&CloudAccount::OnSocialListenerReady, social_weak_.GetWeakPtr(),
                     std::string(provider)),
      base::BindOnce(&CloudAccount::OnSocialCallback, social_weak_.GetWeakPtr()));
#else
  std::move(done).Run("unavailable");
#endif
}

void CloudAccount::OnSocialListenerReady(std::string provider, int port) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (!social_attempt_) return;
  if (port == 0) {
    FinishSocialAuth("failed");
    return;
  }

  base::DictValue request;
  request.Set("provider", provider);
  request.Set("client_id", kDesktopClientId);
  request.Set("state", social_attempt_->state);
  request.Set("code_challenge", Base64Url(crypto::hash::Sha256(social_attempt_->verifier)));
  request.Set("code_challenge_method", "S256");
  request.Set("loopback_port", port);
  Send("POST", "native/start", base::WriteJson(request), false,
       base::BindOnce(&CloudAccount::OnSocialStart, social_weak_.GetWeakPtr()));
#endif
}

void CloudAccount::OnSocialStart(int status, std::string body) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (!social_attempt_) return;
  if (status != 200) {
    FinishSocialAuth(ErrorCode(body) == "provider_unavailable" ? "unavailable"
                                                              : SocialFailure(status));
    return;
  }
  const GURL start_url = ParseNativeAuthorizationURL(body, origin_);
  if (!start_url.is_valid()) {
    FinishSocialAuth("failed");
    return;
  }
  social_attempt_->loopback->OpenBrowser(profile_, start_url,
      base::BindRepeating(&CloudAccount::OnSocialBrowserOpened, social_weak_.GetWeakPtr()));
#endif
}

void CloudAccount::OnSocialBrowserOpened(SocialAuthBrowserLaunch launch) {
  if (!social_attempt_) return;
  if (launch == SocialAuthBrowserLaunch::kFailed) {
    FinishSocialAuth("browserOpenFailed");
    return;
  }
  social_attempt_->browser_opened.Run(launch);
}

void CloudAccount::OnSocialCallback(NativeAuthorizationCallback callback) {
  if (!social_attempt_) return;
  // An error received from the provider ends the attempt with its mapped status.
  if (!callback.error.empty()) {
    FinishSocialAuth(std::move(callback.error));
    return;
  }

  base::DictValue request;
  request.Set("client_id", kDesktopClientId);
  request.Set("code", std::move(callback.code));
  request.Set("code_verifier", std::move(social_attempt_->verifier));
  Send("POST", "native/token", base::WriteJson(request), false,
       base::BindOnce(&CloudAccount::OnSocialToken, social_weak_.GetWeakPtr()));
}

void CloudAccount::OnSocialToken(int status, std::string body) {
  if (!social_attempt_) return;
  const auto token = status == 200 ? ParseAccessToken(body) : std::nullopt;
  if (!token || !IsValidSessionToken(*token)) {
    FinishSocialAuth(SocialFailure(status));
    return;
  }
  SendTo(AccountsEndpoint(origin_, "get-session"), "GET", std::nullopt, false,
         &loader_, base::BindOnce(&CloudAccount::OnSocialSession, social_weak_.GetWeakPtr(), *token),
         *token);
}

void CloudAccount::OnSocialSession(std::string token, int status, std::string body) {
  if (!social_attempt_) return;
  auto session = status == 200 ? ParseNativeSession(std::move(token), body) : std::nullopt;
  if (phase_ != Phase::kSignedOut || !session) {
    FinishSocialAuth(SocialFailure(status));
    return;
  }
  SetupReply done = std::move(social_attempt_->reply);
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  const auto window = social_attempt_->web_contents()->GetTopLevelNativeWindow();
#endif
  social_weak_.InvalidateWeakPtrs();
  social_attempt_.reset();
  last_check_ = base::TimeTicks::Now();
  SetSignedIn(std::move(*session));
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (!setup_timer_.IsRunning())
    setup_timer_.Start(FROM_HERE, base::Seconds(1), this, &CloudAccount::ContinueSetup);
  SocialAuthLoopback::ReturnToWindow(window);
#endif
  Notify();
  std::move(done).Run("signedIn");
}

void CloudAccount::CancelSocialAuth() {
  FinishSocialAuth("cancelled");
}

void CloudAccount::FinishSocialAuth(std::string result) {
  if (!social_attempt_) return;
  social_weak_.InvalidateWeakPtrs();
  loader_.reset();
  SetupReply done = std::move(social_attempt_->reply);
  social_attempt_.reset();
  std::move(done).Run(std::move(result));
}

void CloudAccount::SetSignedIn(StoredSession session) {
  session_ = std::move(session);
  session_->origin = origin_.spec();
  phase_ = Phase::kSignedIn;
  message_.clear();
  profile_->GetPrefs()->ClearPref(kSignedOutByHubPref);  // signed in again: the notice has done its work here
  // A person signed in to the account whose library this computer was removed from: that is what may put it back (SignedInSinceRemoval).
  if (auto* local = g_browser_process->local_state(); local && !session_->account_id.empty() && session_->account_id == local->GetString(kRemovedByHubPref)) {
    base::DictValue since = local->GetDict(kSignedInAfterRemovalPref).Clone();
    since.Set(profile_->GetPath().BaseName().AsUTF8Unsafe(), true);
    local->SetDict(kSignedInAfterRemovalPref, std::move(since));
    local->CommitPendingWrite();
  }
  RecordAccount();
  WatchJoinForRemoval();
  Store(keychain_retry::Ask::kAgain);  // a sign-in is the person's action: a Keychain that refused the browser is asked again for it
}

std::u16string CloudAccount::SignOutBlockedText() const {
  return crescent::mac_sync::MaySignOut(HostsHubHere(), ProfilesSignedInToThisAccount()) ? std::u16string() : base::UTF8ToUTF16(std::string(crescent::mac_sync::kHubMacSignOutBlockedText));
}

bool CloudAccount::HostsHubHere() const {
  if (IsOnboardingHost()) return true;
  if (phase_ != Phase::kSignedIn || !session_ || session_->account_id.empty() || !g_browser_process || !g_browser_process->local_state()) return false;
  return g_browser_process->local_state()->GetString(kHubOwnerPref) == session_->account_id;
}

void CloudAccount::SignOut() {
  if (phase_ != Phase::kSignedIn || !session_) return;
  // A computer in the middle of a move of the Hub is neither a Hub nor a joined computer yet: it signs out when the move has ended (issue #274).
  if (HubMoveUnderWay()) {
    message_ = u"Your Hub is moving. Sign out when it has finished.";
    Notify();
    return;
  }
  // The Mac that hosts the account's Hub does not sign out (every other device would lose its Hub): it says why, in one line, and nothing changes.
  if (!crescent::mac_sync::MaySignOut(HostsHubHere(), ProfilesSignedInToThisAccount())) {
    message_ = SignOutBlockedText();
    Notify();
    return;
  }
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  WithdrawHostedEnrollment();
  ForgetJoinQuestions();
#endif
  profile_->GetPrefs()->ClearPref(kHubDeniedPref);
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  // Nothing more of the library is published from this moment (the pairing closes only once the session is gone), unless another Profile here stays signed in and keeps using it.
  if (!AnotherProfileUsesThisAccount()) DesktopSyncJoin::Get()->HoldPublishing(session_->account_id, true);
#endif
  phase_ = Phase::kSigningOut;
  sign_out_failed_ = false;
  message_.clear();
  plan_end_loader_.reset();  // a report of this computer still on its way must not list it again
  // The saved session goes first, so that the sign-out holds if the browser quits
  // while the server is asked, or if it can't be reached.
  file_runner_->PostTaskAndReplyWithResult(
      FROM_HERE, base::BindOnce(&EndSessionFile, file_),
      base::BindOnce(&CloudAccount::OnSessionRemoved, weak_.GetWeakPtr()));
  Notify();
}

void CloudAccount::OnSessionRemoved(bool removed) {
  if (phase_ != Phase::kSigningOut) return;
  if (removed) ForgetFolder(kProfileAccountsPref, profile_->GetPath().BaseName().AsUTF8Unsafe());  // (what says this Profile is signed in goes with the saved session, so that both hold if the browser quits now)
  // This computer leaves the account's list of computers while the session can still say so, unless another Profile here stays signed in to the account.
  auto* local = g_browser_process->local_state();
  if (AnotherProfileUsesThisAccount() || !local || local->GetString(kHubInstallationPref).empty()) {
    RevokeSession(removed);
    return;
  }
  after_farewell_ = base::BindOnce(&CloudAccount::RevokeSession, weak_.GetWeakPtr(), removed);
  farewell_timer_.Start(FROM_HERE, kFarewellWait, base::BindOnce(&CloudAccount::FarewellDone, weak_.GetWeakPtr()));
  SendTo(origin_.Resolve("/api/computers/this"), "DELETE", std::nullopt, /*with_token=*/true, &farewell_loader_,
         base::BindOnce([](base::WeakPtr<CloudAccount> self, int, std::string) {
           if (self) self->FarewellDone();
         }, weak_.GetWeakPtr()));
}

void CloudAccount::FarewellDone() {
  farewell_timer_.Stop();
  if (after_farewell_) std::move(after_farewell_).Run();
}

void CloudAccount::RevokeSession(bool removed) {
  if (phase_ != Phase::kSigningOut) return;
  Send("POST", "sign-out", std::string("{}"), /*with_token=*/true,
       base::BindOnce(&CloudAccount::OnSignedOut, weak_.GetWeakPtr(), removed));
}

void CloudAccount::OnSignedOut(bool removed, int status, std::string body) {
  if (phase_ != Phase::kSigningOut) return;
  const bool revoked = status == 200;
  // The local token goes if it can; a session that couldn't be revoked expires on
  // its own. One that is neither revoked nor removed would be back at the next
  // start: the Profile stays signed in, says so, and links no phone with it.
  const bool removed_by_hub = signing_out_removed_;
  signing_out_removed_ = false;
  const std::string account_id = session_ ? session_->account_id : std::string();
  if (SignOutDone(revoked, removed)) {
    Forget();
    if (removed_by_hub && !account_id.empty()) {
      // Signed out because the Hub Mac removed this Mac (NoteRemovedByHub): this Profile says why until it signs in again.
      profile_->GetPrefs()->SetBoolean(kSignedOutByHubPref, true);
      message_ = base::UTF8ToUTF16(std::string(crescent::mac_sync::kSignedOutByHubText));
      Notify();
      return;
    }
  } else {
    phase_ = Phase::kSignedIn;
    sign_out_failed_ = true;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    DesktopSyncJoin::Get()->HoldPublishing(account_id, false);  // still signed in: what waited goes
#endif
  }
  message_ = std::u16string(SignOutMessage(revoked, removed));
  Notify();
}

void CloudAccount::Store(keychain_retry::Ask ask) {
  if (!session_) return;
  WithEncryptor(ask, base::BindOnce(
      [](base::WeakPtr<CloudAccount> account, const std::string& token,
         const os_crypt_async::Encryptor& encryptor) {
        // Sign-out removes the saved session even while the keychain is busy.
        if (!account || account->phase_ != Phase::kSignedIn || account->sign_out_failed_ || !account->session_ ||
            account->session_->token != token) return;
        std::optional<std::vector<uint8_t>> sealed =
            SealSession(encryptor, *account->session_);
        if (!sealed) {
          account->SessionSaved(token, false);  // no OS-protected storage right now
          return;
        }
        account->file_runner_->PostTaskAndReplyWithResult(
            FROM_HERE, base::BindOnce(
                           // (Only Windows says that the file could not be written; macOS keeps to the seal alone, as before.)
                           [](const base::FilePath& path, std::vector<uint8_t> bytes) { return WriteSessionFile(path, bytes) || !BUILDFLAG(IS_WIN); },
                           account->file_, std::move(*sealed)),
            base::BindOnce(&CloudAccount::SessionSaved, account, token));
      },
      weak_.GetWeakPtr(), session_->token));
}

// What became of the save of the session with this token. Not saved (it could not be sealed, or its file could not be written): the session is kept in memory only, says so, and is saved by a later try
// (RetryUnsavedSession, the next session check, a new sign-in). Saved: the words that said it was not are taken back.
void CloudAccount::SessionSaved(const std::string& token, bool saved) {
  // Signed out, or another sign-in, since this save was asked for.
  if (phase_ != Phase::kSignedIn || sign_out_failed_ || !session_ || session_->token != token) return;
  session_unsaved_ = !saved;
  if (!saved) {
    message_ = kSessionNotSavedText;
  } else if (message_ == kSessionNotSavedText) {
    message_.clear();
  } else {
    return;
  }
  Notify();
}

void CloudAccount::RetryUnsavedSession() {
  if (!session_unsaved_ || phase_ != Phase::kSignedIn || !session_ || sign_out_failed_) return;
  Store(keychain_retry::Ask::kQuietly);
}

void CloudAccount::Forget() {
  session_unsaved_ = false;
  profile_->GetPrefs()->ClearPref(kJoinPausedPref);
  join_subscription_ = {};
  plan_end_loader_.reset();
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  // This account's pairing is closed (kept on disk for when it signs in again); another account that signs in next opens its own.
  hosted_loader_.reset();
  entitlement_loader_.reset();
  checkout_loader_.reset();
  personal_hub_ = false;
  hosted_sync_ = hosted_flow_ = false;
  hosted_problem_.clear();
  hosted_elsewhere_.clear();
  hosted_enrollment_.clear();
  hosted_refusal_.clear();
  ForgetJoinQuestions();
  // Not while another Profile of this computer is still signed in to the same account: that Profile still uses the pairing.
  if (session_ && !AnotherProfileUsesThisAccount()) {
    HostedFollow::Get()->Forget(session_->account_id);
    DesktopSyncJoin::Get()->ReleaseAccount(session_->account_id);
  }
#endif
  ForgetRecordedAccount();
  ConfirmedSessions().erase(profile_->GetPath().BaseName().AsUTF8Unsafe());
  ForgetFolder(kSignedInAfterRemovalPref, profile_->GetPath().BaseName().AsUTF8Unsafe());  // (signed out again: the next session is another sign-in)
  host_relationship_.clear();
  releasable_relationship_.clear();
  registered_relationship_.clear();
  reused_old_hub_ = vault_not_moved_ = false;
  session_.reset();
  confirmed_setup_relationship_.clear();
  setup_timer_.Stop();
  setup_request_.clear();
  last_replica_pull_ = base::TimeTicks();
  setup_client_ = setup_owner_ = setup_unclaimed_ = setup_local_ = false;
  setup_ready_ = setup_initialized_ = false;
  sign_out_failed_ = false;
  phase_ = Phase::kSignedOut;
  file_runner_->PostTask(FROM_HERE,
                         base::BindOnce(base::IgnoreResult(&EndSessionFile), file_));
  RetryLaunchLoad(base::Seconds(1));  // (another Profile of the account carries it from here on, and is loaded when it is not)
}

void CloudAccount::Send(const char* method,
                        std::string_view path,
                        std::optional<std::string> body,
                        bool with_token,
                        ResponseCallback callback) {
  SendTo(AccountsEndpoint(origin_, path), method, std::move(body), with_token, &loader_, std::move(callback));
}

void CloudAccount::SendTo(const GURL& url,
                          const char* method,
                          std::optional<std::string> body,
                          bool with_token,
                          std::unique_ptr<network::SimpleURLLoader>* slot,
                          ResponseCallback callback,
                          std::optional<std::string_view> token_override) {
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = url;
  request->method = method;
  // The native client talks only to its configured accounts origin. Better
  // Auth checks Origin on email form submissions, even without cookies.
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  request->redirect_mode = network::mojom::RedirectMode::kError;
  if (std::string_view(method) == "POST" && url.path().starts_with("/api/auth/")) {
    request->headers.SetHeader(net::HttpRequestHeaders::kOrigin, url::Origin::Create(origin_).Serialize());
  }
  request->headers.SetHeader(net::HttpRequestHeaders::kAccept, "application/json");
  if (with_token && session_ && (url.path() == "/api/hub-setup" || url.path().starts_with("/api/link") ||
                                 url.path().starts_with("/api/hosted-hub") || url.path().starts_with("/api/computers/") || url.path().starts_with("/api/plan-end"))) {
    auto* prefs = g_browser_process->local_state();
    std::string key = prefs->GetString(kHubInstallationPref);
    if (!key.empty()) request->headers.SetHeader("Crescent-Installation", key);
  }
  if (token_override) {
    request->headers.SetHeader(net::HttpRequestHeaders::kAuthorization,
                               "Bearer " + std::string(*token_override));
  } else if (with_token && session_) {
    request->headers.SetHeader(net::HttpRequestHeaders::kAuthorization,
                               "Bearer " + session_->token);
  }
  std::unique_ptr<network::SimpleURLLoader>& loader = *slot;
  loader = network::SimpleURLLoader::Create(std::move(request), kTrafficAnnotation);
  if (body) loader->AttachStringForUpload(*body, "application/json");
  loader->SetAllowHttpErrorResults(true);
  loader->SetTimeoutDuration(kRequestTimeout);
  loader->DownloadToString(
      profile_->GetDefaultStoragePartition()->GetURLLoaderFactoryForBrowserProcess().get(),
      base::BindOnce(&CloudAccount::OnResponse, weak_.GetWeakPtr(), slot, std::move(callback)),
      kMaxResponseBytes);
}

void CloudAccount::OnResponse(std::unique_ptr<network::SimpleURLLoader>* slot,
                              ResponseCallback callback,
                              std::optional<std::string> body) {
  std::unique_ptr<network::SimpleURLLoader> loader = std::move(*slot);
  int status = 0;
  if (loader && loader->ResponseInfo() && loader->ResponseInfo()->headers) {
    status = loader->ResponseInfo()->headers->response_code();
  }
  std::move(callback).Run(status, body.value_or(std::string()));
}

bool CloudAccount::HubMoveUnderWay() {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  return local && !local->GetDict(kHubMovePref).empty();
}

bool CloudAccount::HostedMoveUnderWay() {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!local) return false;
  const base::DictValue& move = local->GetDict(kHostedMovePref);
  return !move.empty() && !move.FindBool("settled").value_or(false);
}

bool CloudAccount::HostedMoveSetsHubAside() {
  if (!HostedMoveUnderWay()) return false;
  const base::DictValue& move = g_browser_process->local_state()->GetDict(kHostedMovePref);
  const std::string* direction = move.FindString("direction");
  const std::string* role = move.FindString("role");
  return direction && *direction == "upload" && role && !role->empty();
}

std::string CloudAccount::HostedRelationshipOf(const std::string& account) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  return HostedRelationship(account);
#else
  return std::string();
#endif
}

GURL CloudAccount::ServiceOrigin() { return ConfiguredOrigin(); }

void CloudAccount::ForgetHostedChoice() {
  profile_->GetPrefs()->ClearPref(kCloudHostedPref);
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  // The pairing with Crescent Cloud was closed by the move. Without this, Settings and Welcome show Crescent Cloud until the next start.
  hosted_loader_.reset();
  hosted_sync_ = hosted_flow_ = setup_client_ = false;
  hosted_problem_.clear();
  hosted_enrollment_.clear();
  hosted_refusal_.clear();
  ForgetJoinQuestions();
  confirmed_setup_relationship_.clear();
#endif
  Notify();
}

void CloudAccount::FollowedLibrary() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  hosted_sync_ = personal_hub_ = false;
  hosted_problem_.clear();
  hosted_enrollment_.clear();
  hosted_refusal_.clear();
  ForgetJoinQuestions();
#endif
  setup_request_.clear();
  confirmed_setup_relationship_.clear();
  registered_relationship_.clear();
  last_replica_pull_ = base::TimeTicks();
  if (session_ && !session_->relationship.empty()) {
    session_->relationship.clear();  // (the next lookup says it again)
    Store();
  }
  Notify();
}

void CloudAccount::HostedMoveCall(const std::string& method, const std::string& path, const std::string& body,
                                  base::OnceCallback<void(int, std::string)> done) {
  const GURL url = origin_.Resolve(path);
  // The move's own routes only (and the link relay, where following a moved library asks its computer for its addresses), one request at a time: the caller asks again.
  if (!session_ || phase_ != Phase::kSignedIn || hosted_move_loader_ || (method != "GET" && method != "POST") ||
      !url.is_valid() || url.DeprecatedGetOriginAsURL() != origin_.DeprecatedGetOriginAsURL() ||
      !(url.path().starts_with("/api/hosted-hub/") || url.path() == "/api/hub-setup" || url.path() == "/api/link" || url.path().starts_with("/api/link/"))) {
    std::move(done).Run(0, std::string());
    return;
  }
  SendTo(url, method == "GET" ? "GET" : "POST", method == "GET" ? std::nullopt : std::make_optional(body), true, &hosted_move_loader_, std::move(done));
}

void CloudAccount::PlanEndCall(const std::string& method, const std::string& path, const std::string& body, base::OnceCallback<void(int, std::string)> done) {
  const GURL url = origin_.Resolve(path);
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  // The plan's own routes only, one request at a time: the caller asks again.
  if (!local || !session_ || phase_ != Phase::kSignedIn || plan_end_loader_ || (method != "GET" && method != "PUT" && method != "POST") || !url.is_valid() ||
      url.DeprecatedGetOriginAsURL() != origin_.DeprecatedGetOriginAsURL() ||
      !(url.path() == "/api/computers/this" || url.path() == "/api/plan-end" || url.path().starts_with("/api/plan-end/"))) {
    std::move(done).Run(0, std::string());
    return;
  }
  // The service knows a computer by this.
  if (local->GetString(kHubInstallationPref).empty()) local->SetString(kHubInstallationPref, base::Uuid::GenerateRandomV4().AsLowercaseString());
  SendTo(url, method.c_str(), method == "GET" ? std::nullopt : std::make_optional(body), true, &plan_end_loader_, std::move(done));
}

std::string CloudAccount::InstallationHash() {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  const std::string key = local ? local->GetString(kHubInstallationPref) : std::string();
  return key.empty() ? std::string() : base::ToLowerASCII(base::HexEncode(crypto::hash::Sha256(key)));
}

void CloudAccount::HubMoveCall(std::string body, base::OnceCallback<void(int, std::string)> done) {
  // (A move of the Hub between two computers makes this one the account's Hub, or speaks as it.)
  if (!MayTakeOverHub() || !session_ || phase_ != Phase::kSignedIn) {
    std::move(done).Run(0, std::string());
    return;
  }
  if (move_loader_) {  // one request at a time: the caller asks again
    std::move(done).Run(0, std::string());
    return;
  }
  SendTo(origin_.Resolve("/api/hub-setup"), "POST", std::move(body), true, &move_loader_, std::move(done));
}

void CloudAccount::ContinueSetup() {
  if (phase_ != Phase::kSignedIn) return;
  OnboardingSetup("lookup", base::BindOnce([](base::WeakPtr<CloudAccount> self, std::string state) {
    if (!self || self->phase_ != Phase::kSignedIn) return;
    self->HoldProfileForSync();  // (it may have joined, or become the Hub, since)
    const bool finishing = state == "host" && !self->setup_initialized_ &&
        self->profile_->GetPrefs()->GetBoolean(kOnboardingCompletedPref);
    if (finishing || state == "connecting" || state == "waiting" || state == "waitingForKit" || state == "busy" ||
        state == "starting" || state == "unavailable" || state == "choose" ||
        state == "connected" || state == "hubOffline" || state == "recoveryKit" ||
        state == "cloudReady" || state == "cloudWaiting" || state == "cloudError" || state == "cloudMoved") {
      const auto delay = state == "choose" || state == "unavailable" || state == "connected" ||
                                 state == "recoveryKit" || state == "cloudReady" ||
                                 state == "cloudError" || state == "cloudMoved" ? base::Minutes(1) : base::Seconds(5);
      self->setup_timer_.Start(FROM_HERE, delay, self.get(), &CloudAccount::ContinueSetup);
    }
  }, weak_.GetWeakPtr()));
}

bool CloudAccount::HubDenied() const {
  const std::string& denied = profile_->GetPrefs()->GetString(kHubDeniedPref);
  return session_ && !denied.empty() && denied == confirmed_setup_relationship_;
}

void CloudAccount::AskHubAgain() {
  OnboardingSetup("retryEnrollment", base::BindOnce([](base::WeakPtr<CloudAccount> self, std::string) {
    if (self && self->phase_ == Phase::kSignedIn) self->setup_timer_.Start(FROM_HERE, base::Seconds(2), self.get(), &CloudAccount::ContinueSetup);
  }, weak_.GetWeakPtr()));
}

void CloudAccount::ScheduleOnboardingCompletion() {
  if (IsOnboardingHost() && !setup_initialized_)
    setup_timer_.Start(FROM_HERE, base::Seconds(1), this, &CloudAccount::ContinueSetup);
}

bool CloudAccount::MayImportHere() const {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  // The Mac that chose Crescent Cloud keeps its own library and may import into it, like a Hub Mac; a Mac that joins the vault does not.
  if (HostedChosen() && !IsOnboardingHost() && phase_ == Phase::kSignedIn && !sign_out_failed_) return true;
#endif
  if (IsOnboardingClient()) return false;
  return phase_ == Phase::kSignedOut ||
         IsOnboardingHost() ||
         (phase_ == Phase::kSignedIn && setup_unclaimed_ && setup_local_ && !sign_out_failed_);  // an account with no Hub yet may be used on its own
}

bool CloudAccount::SignedInSinceRemoval() const {
  auto* local = g_browser_process->local_state();
  return !AccountId().empty() && local->GetString(kRemovedByHubPref) == AccountId() && local->GetDict(kSignedInAfterRemovalPref).Find(profile_->GetPath().BaseName().AsUTF8Unsafe());
}

void CloudAccount::ClearRemovedByHub() {
  g_browser_process->local_state()->ClearPref(kRemovedByHubPref);
  g_browser_process->local_state()->ClearPref(kSignedInAfterRemovalPref);
}

// The removal is written down before anything else is done about it, so that a quit or a crash at any point leaves a computer that knows it. Every session of the account that is saved here ends with it: the loaded
// Profiles sign out, and what the others have on disk is deleted (one that is missed is found when its Profile is loaded: OnLoaded).
void CloudAccount::NoteRemovedByHub() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  auto* local = g_browser_process->local_state();
  const std::string account_id = AccountId();
  if (account_id.empty()) return;
  local->SetString(kRemovedByHubPref, account_id);
  local->ClearPref(kSignedInAfterRemovalPref);
  std::vector<base::FilePath> files;
  auto* manager = g_browser_process->profile_manager();
  for (const AccountCandidate& one : RecordedCandidates(local->GetDict(kProfileAccountsPref))) {
    const base::FilePath path = manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(one.folder));
    if (one.account_id != account_id || std::ranges::any_of(LiveAccounts(), [&](const CloudAccount* account) { return account->profile_->GetPath() == path; })) continue;
    files.push_back(SessionFilePath(path, origin_));
    DropRecord(one.folder);
  }
  local->CommitPendingWrite();
  if (!files.empty()) {
    base::ThreadPool::PostTask(FROM_HERE, {base::MayBlock(), base::TaskShutdownBehavior::BLOCK_SHUTDOWN}, base::BindOnce([](std::vector<base::FilePath> files) {
      for (const base::FilePath& file : files) EndSessionFile(file);
    }, std::move(files)));
  }
#endif
}

// A build before 2026-12-06 could leave this Mac "stopped" (kJoinPausedPref). That choice no longer exists: the mark is cleared and the Mac connects to its Hub like any signed-in Mac. The
// session check that follows OnLoaded starts the join loop, which opens this account's kept pairing (a Mac that had joined resumes with its links; one that had not is back on the
// connecting step). A Mac that finished Welcome without the Hub has Welcome offered again on its next start.
void CloudAccount::ResumeFromLegacyStop() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  auto* prefs = profile_->GetPrefs();
  if (!prefs->GetBoolean(kJoinPausedPref)) return;
  const bool known = session_ && !session_->account_id.empty();
  const auto step = crescent::mac_sync::TreatLegacyStop(/*mark_set=*/true, phase_ == Phase::kSignedIn, known, known && ReplicaJoined(),
                                                        prefs->GetBoolean(kOnboardingCompletedPref));
  prefs->ClearPref(kJoinPausedPref);
  if (step == crescent::mac_sync::LegacyStop::kResumeAndReopenWelcome) prefs->ClearPref(kOnboardingCompletedPref);
  prefs->CommitPendingWrite();
#endif
}

// The join's view changes when a pull learns the Hub removed this Mac. The look is made from a fresh task (the join may be mid-notification, and the rejoin closes the pairing).
void CloudAccount::WatchJoinForRemoval() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (join_subscription_) return;
  join_subscription_ = DesktopSyncJoin::Get()->Subscribe(base::BindRepeating(
      [](base::WeakPtr<CloudAccount> self) {
        if (self) self->NoteHubDenied();
        if (self) self->HoldProfileForSync();  // (the first pull is done: this Mac has joined)
        base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
            FROM_HERE, base::BindOnce([](base::WeakPtr<CloudAccount> self) { if (self) self->CheckRemovedByHub(); }, self));
      },
      weak_.GetWeakPtr()));
#endif
}

// The Hub's person turned this Mac away: written as soon as the Hub's answer is read, so that a browser quit right after it still knows.
void CloudAccount::NoteHubDenied() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  const auto& view = DesktopSyncJoin::Get()->view();
  if (phase_ != Phase::kSignedIn || view.error != "PAIRING_DENIED" || view.phase != "idle" || confirmed_setup_relationship_.empty() || HubDenied()) return;
  setup_request_.clear();  // (its code is spent)
  profile_->GetPrefs()->SetString(kHubDeniedPref, confirmed_setup_relationship_);
#endif
}

void CloudAccount::RetryRemovedByHubCheck() {
  base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE, base::BindOnce([](base::WeakPtr<CloudAccount> self) { if (self) self->CheckRemovedByHub(); }, weak_.GetWeakPtr()), base::Seconds(5));
}

void CloudAccount::CheckRemovedByHub() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (DesktopSyncJoin::QaEnabled() || phase_ != Phase::kSignedIn || !session_ || sign_out_failed_) return;
  switch (crescent::mac_sync::StepForRemovedMac(/*signed_in=*/true, HasRevokedReplica(), SignedInSinceRemoval())) {
    case crescent::mac_sync::RemovedMacStep::kNothing:
      return;
    case crescent::mac_sync::RemovedMacStep::kSignOutAndTell: {
      // The Hub Mac is the source of truth and removed this Mac: it is signed out of the account, which leaves everything on the Mac as it is, local only. The notice is kept in Local State so
      // that Settings and Welcome say why after the sign-out, and so that signing in again to this account is the rejoin.
      if (HostsHubHere()) return;
      NoteRemovedByHub();
      if (parking_host_ || setup_loader_) {
        RetryRemovedByHubCheck();  // the join's view may not change again: looked at again shortly
        return;
      }
      // Every Profile of this computer that is signed in to the account, not only the one that learned it.
      const std::string account_id = AccountId();
      const std::vector<CloudAccount*> accounts(LiveAccounts().begin(), LiveAccounts().end());
      for (CloudAccount* account : accounts) {
        if (!LiveAccounts().contains(account) || account->phase_ != Phase::kSignedIn || account->AccountId() != account_id) continue;
        account->signing_out_removed_ = true;
        account->SignOut();
        if (account->phase_ != Phase::kSigningOut) account->signing_out_removed_ = false;  // (SignOut did not start)
      }
      return;
    }
    case crescent::mac_sync::RemovedMacStep::kRejoin:
      if (parking_host_ || setup_loader_ || DesktopSyncJoin::Get()->forgetting()) {
        RetryRemovedByHubCheck();
        return;
      }
      OnboardingSetup("rejoin", base::DoNothing());
      return;
  }
#endif
}

void CloudAccount::PairWithCode(const std::string& code, SetupReply done) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  const std::string text(base::TrimWhitespaceASCII(code, base::TRIM_ALL));
  if (!HasAccountReplica() || !LinkCodeBody(text) || DesktopSyncJoin::Get()->view().phase != "idle" || DesktopSyncJoin::Get()->view().busy) {
    std::move(done).Run("pairingCode");
    return;
  }
  profile_->GetPrefs()->ClearPref(kHubDeniedPref);
  DesktopSyncJoin::Get()->Pair(text);
  std::move(done).Run("connecting");
#else
  std::move(done).Run("unavailable");
#endif
}

bool CloudAccount::MayInitializeLocally() const {
  return MayImportHere() &&
         (!IsOnboardingHost() ||
          (!setup_initialized_ && phone_sync::PhoneSync::Get()->view().recovery_kit_saved));
}

bool CloudAccount::IsOnboardingHost() const {
  return phase_ == Phase::kSignedIn && setup_owner_ && !sign_out_failed_;
}

bool CloudAccount::IsFinishedHost() const {
  return IsOnboardingHost() && (setup_ready_ || setup_initialized_);
}

bool CloudAccount::CanReleasePendingHost(bool starting_ok) const {
  if (!IsOnboardingHost() || releasable_relationship_.empty() || SignedInCount() != 1) return false;
  // Whatever this Mac can see of its Hub (a Hub that is not running shows no saved kit), a setup the account service calls finished is never undone from here.
  if (setup_ready_ || setup_initialized_) return false;
  const auto host = phone_sync::PhoneSync::Get()->view();
  // A start's view is empty until it ends, so the server must also say setup never finished; the parking itself checks the Hub's files again.
  const bool unfinished_start = starting_ok && host.kind == phone_sync::View::Kind::kStarting &&
                                !setup_ready_ && !setup_initialized_;
  return !host.recovery_kit_saved && host.phones.empty() &&
         (host.kind == phone_sync::View::Kind::kOff || host.kind == phone_sync::View::Kind::kError ||
          (host.kind == phone_sync::View::Kind::kOn && !host.kit.empty()) || unfinished_start);
}

bool CloudAccount::IsOnboardingClient() const {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  // A connection that another account saved on this Mac does not make this account a joining Mac (it is kept, untouched, for that account).
  return setup_client_ || DesktopSyncJoin::QaEnabled() || ReplicaMakesThisAccountAClient(SavedReplicaOwner());
#else
  return false;
#endif
}

std::string CloudAccount::AccountId() const {
  return session_ ? session_->account_id : std::string();
}

SlotRef CloudAccount::OwnSlot() const {
  return AccountSlot(g_browser_process->local_state(), AccountId(), session_ ? std::string_view(session_->relationship) : std::string_view(), registered_relationship_);
}

std::string CloudAccount::SavedRelationship() const {
  const SlotRef ref = OwnSlot();
  return IsMine(ref.kind) ? ref.slot.relationship : std::string();
}

bool CloudAccount::ReplicaJoined() const {
  const SlotRef ref = OwnSlot();
  return IsMine(ref.kind) && SlotJoined(ref.slot);
}

ReplicaOwner CloudAccount::SavedReplicaOwner() const {
  return OwnerOfSlot(OwnSlot().kind);
}

bool CloudAccount::OtherPairingHere() const {
  const auto* local = g_browser_process->local_state();
  return crescent::cloud::OtherPairingHere(local->GetDict(kAccountReplicasPref), ReadLegacy(local), AccountId(),
                                           session_ ? std::string_view(session_->relationship) : std::string_view(), registered_relationship_);
}

bool CloudAccount::HubIsAnotherAccounts() const {
  return HubOwnerIsAnotherAccount(g_browser_process->local_state()->GetString(kHubOwnerPref), AccountId());
}

std::string CloudAccount::SetupConflictReason() const {
  ConflictFacts facts;
  facts.signed_in_count = SignedInCount();
  facts.replica_saved = !SavedRelationship().empty();
  facts.other_pairing_here = OtherPairingHere();
  facts.hub_of_another_account = old_hub_on_disk_ && HubIsAnotherAccounts();
  facts.leftover_client_data = leftover_client_data_;
  std::string phase;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  phase = DesktopSyncJoin::Get()->view().phase;
#endif
  facts.join_phase = phase;
  return std::string(SetupConflictName(ClassifySetupConflict(facts)));
}

bool CloudAccount::IsAccountProfile() const { return AccountProfileFolderNow() == profile_->GetPath().BaseName().AsUTF8Unsafe(); }

bool CloudAccount::HasRevokedReplica() const {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  return phase_ == Phase::kSignedIn && session_ && !sign_out_failed_ && SignedInProfilesShareOneAccount() && !session_->account_id.empty() &&
         DesktopSyncJoin::Get()->IsRevokedFor(session_->account_id);
#else
  return false;
#endif
}

bool CloudAccount::HasAccountReplica() const {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  return phase_ == Phase::kSignedIn && session_ && !sign_out_failed_ &&
         setup_client_ && SignedInProfilesShareOneAccount() &&
         MatchesReplicaBinding(confirmed_setup_relationship_,
                               DesktopSyncJoin::Get()->account_relationship(),
                               SavedRelationship());
#else
  return false;
#endif
}

void CloudAccount::RetryOnboardingRoute(std::string endpoint, SetupReply done) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (HostedSlot()) {  // no route of its own: the hosted lookup is the retry
    OnboardingSetup("lookup", std::move(done));
    return;
  }
  if (!HasAccountReplica()) {
    std::move(done).Run("unavailable");
    return;
  }
  auto* client = DesktopSyncJoin::Get();
  const auto replica = client->view();
  if (!endpoint.empty()) {
    if (replica.vault.empty() || replica.phase == "pairing" || replica.phase == "revoked" ||
        replica.phase == "paused") {
      std::move(done).Run("waiting");
      return;
    }
    client->VerifyRoute(std::move(endpoint));
    std::move(done).Run(client->view().busy ? "connecting" : "hubOffline");
    return;
  }
  last_replica_pull_ = base::TimeTicks();
  if (!replica.vault.empty() && replica.phase != "pairing" && replica.phase != "revoked" &&
      replica.phase != "paused") {
    last_replica_pull_ = base::TimeTicks::Now();
    client->SyncNow();
    std::move(done).Run("connecting");
    return;
  }
  OnboardingSetup(replica.error == "INVITATION_ENDED" ? "retryEnrollment" : "lookup",
                  std::move(done));
#else
  std::move(done).Run("unavailable");
#endif
}

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
// ---- Crescent Cloud (hosted sync) ----
// A Mac on Crescent Cloud is judged by the hosted service's answers alone (never by the Personal Hub rules, which would take its pairing for one the account no longer has and delete it).
// Every step is safe to repeat: the setup loop and Welcome run it again until it says it is done.
bool CloudAccount::HostedSlot() const {
  return !AccountId().empty() && SavedRelationship() == HostedRelationship(AccountId());
}

bool CloudAccount::HostedAvailable() const {
  return SyncServiceOrigin(origin_).has_value() && !DesktopSyncJoin::QaEnabled();
}

bool CloudAccount::HostedChosen() const {
  // (A computer that makes no library has chosen none, whatever a Profile folder says: it only ever joins one.)
  return MayFoundCloudLibrary() && !AccountId().empty() && profile_->GetPrefs()->GetString(kCloudHostedPref) == AccountId();
}

bool CloudAccount::MayChooseHostedSync() const {
  return MayFoundCloudLibrary() && HostedAvailable() && phase_ == Phase::kSignedIn && !AccountId().empty() && setup_unclaimed_ &&
         !old_hub_on_disk_ && !HostsHubHere() && !OtherPairingHere() && SignedInProfilesShareOneAccount() &&
         (SavedRelationship().empty() || HostedSlot()) && !HubMoveUnderWay() && !HostedMoveUnderWay();
}

bool CloudAccount::IsHostedFounder() const {
  return hosted_sync_ && (HostedChosen() || DesktopSyncJoin::Get()->view().hosted_founder);
}

bool CloudAccount::HostedKitWaiting() const {
  return hosted_sync_ && DesktopSyncJoin::Get()->view().hosted_kit_waiting;
}

void CloudAccount::ReadHostedKit(base::OnceCallback<void(std::string)> done) {
  if (!HostedKitWaiting()) {
    std::move(done).Run({});
    return;
  }
  DesktopSyncJoin::Get()->HostedAction("recoveryKit", "{}", base::BindOnce([](base::OnceCallback<void(std::string)> done, std::string answer) {
    const auto parsed = ParseObject(answer);
    const auto* kit = parsed ? parsed->FindDict("kit") : nullptr;
    const auto* code = kit ? kit->FindString("code") : nullptr;
    std::move(done).Run(code ? *code : std::string());
  }, std::move(done)));
}

void CloudAccount::ConfirmHostedKit(base::OnceCallback<void(bool)> done) {
  if (!HostedKitWaiting()) {
    std::move(done).Run(false);
    return;
  }
  RunHosted(base::BindOnce(&CloudAccount::SetupHostedFounder, weak_.GetWeakPtr(), "confirmKit"),
            base::BindOnce([](base::WeakPtr<CloudAccount> self, base::OnceCallback<void(bool)> done, std::string) {
              std::move(done).Run(self && !self->HostedKitWaiting());
            }, weak_.GetWeakPtr(), std::move(done)));
}

std::string CloudAccount::HostedProblem() const {
  if (!hosted_problem_.empty()) return hosted_problem_;
  return hosted_sync_ ? DesktopSyncJoin::Get()->view().hosted_stopped : std::string();
}

// static
void CloudAccount::LookForJoiningDevices() {
  for (CloudAccount* account : LiveAccounts()) {
    if (account->phase_ != Phase::kSignedIn || !account->hosted_sync_ || !account->ReplicaJoined()) continue;
    account->LookForDevices(0);
    return;  // (the Profiles signed in here share one account and one pairing)
  }
}

// The list of the waiting devices alone. The whole look at the account (ContinueSetup) asks the service for other things first, and a person is waiting in front of the other computer.
void CloudAccount::LookForDevices(int tries) {
  if (phase_ != Phase::kSignedIn || !hosted_sync_ || !ReplicaJoined()) return;
  if (hosted_flow_ || hosted_loader_) {  // (the account makes one request at a time)
    if (tries < 40) {
      base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&CloudAccount::LookForDevices, weak_.GetWeakPtr(), tries + 1), base::Milliseconds(250));
    } else {
      setup_timer_.Start(FROM_HERE, base::Seconds(5), this, &CloudAccount::ContinueSetup);
    }
    return;
  }
  RunHosted(base::BindOnce([](base::WeakPtr<CloudAccount> self, SetupReply done) {
    if (self) self->LetDevicesIn(base::BindOnce(std::move(done), "connected"));
  }, weak_.GetWeakPtr()), base::DoNothing());
}

std::u16string CloudAccount::HostedJoinedNote() const {
  return hosted_joined_ ? std::u16string(HostedJoinedText(hosted_joined_)) : std::u16string();
}

void CloudAccount::DismissHostedJoinedNote() {
  hosted_joined_ = 0;
  Notify();
}

bool CloudAccount::AccountHasPersonalHub() const {
  return phase_ == Phase::kSignedIn && (personal_hub_ || HostsHubHere());
}

void CloudAccount::HostedCheckout(std::string_view plan, std::string_view interval, CheckoutReply done) {
  // Either nothing is claimed for the account yet, or it is on Crescent Cloud already (a plan that lapsed is bought again).
  const auto body = HostedCheckoutBody(plan, interval);
  if (!MayBuyCloudPlan() || !body || !session_ || phase_ != Phase::kSignedIn || !HostedAvailable() || AccountHasPersonalHub() ||
      (!MayChooseHostedSync() && !UsesHostedSync()) || checkout_loader_) {
    std::move(done).Run(GURL(), "failed");
    return;
  }
  auto* local = g_browser_process->local_state();
  if (local->GetString(kHubInstallationPref).empty())
    local->SetString(kHubInstallationPref, base::Uuid::GenerateRandomV4().AsLowercaseString());
  SendTo(origin_.Resolve("/api/computers/checkout"), "POST", *body, true, &checkout_loader_,
         base::BindOnce([](base::WeakPtr<CloudAccount> self, std::string token, CheckoutReply done, int status, std::string response) {
           // The page is the account's that asked: nothing opens once another account is signed in.
           const bool current = self && self->session_ && self->session_->token == token;
           GURL page = current && status == 200 ? ParseHostedCheckout(response) : GURL();
           std::string problem = page.is_valid() ? "" : current ? std::string(HostedCheckoutRefusal(status, ErrorCode(response))) : "failed";
           std::move(done).Run(std::move(page), std::move(problem));
         }, weak_.GetWeakPtr(), session_->token, std::move(done)));
}

void CloudAccount::HostedEntitlement(EntitlementReply done) {
  if (!session_ || phase_ != Phase::kSignedIn || !HostedAvailable() || entitlement_loader_) {
    base::DictValue reply;
    reply.Set("error", "failed");
    std::move(done).Run(std::move(reply));
    return;
  }
  SendTo(AccountsEndpoint(origin_, "get-session"), "GET", std::nullopt, true, &entitlement_loader_,
         base::BindOnce(&CloudAccount::OnEntitlementSession, weak_.GetWeakPtr(), session_->token, std::move(done)));
}

void CloudAccount::OnEntitlementSession(std::string token, EntitlementReply done, int status, std::string body) {
  const auto answer = ParseObject(body);
  const auto* user = answer ? answer->FindDict("user") : nullptr;
  if (!session_ || phase_ != Phase::kSignedIn || session_->token != token || status != 200 || !user) {
    base::DictValue reply;
    reply.Set("error", status == 0 ? "offline" : "failed");
    std::move(done).Run(std::move(reply));
    return;
  }
  const auto* access = user->FindString("hostedAccess");
  const auto* plan = user->FindString("plan");
  SendTo(origin_.Resolve("/api/billing"), "GET", std::nullopt, true, &entitlement_loader_,
         base::BindOnce(&CloudAccount::OnEntitlementBilling, weak_.GetWeakPtr(), std::move(token),
                        access ? *access : std::string(), plan ? *plan : std::string(), std::move(done)));
}

void CloudAccount::OnEntitlementBilling(std::string token, std::string access, std::string plan, EntitlementReply done,
                                        int status, std::string body) {
  if (!session_ || phase_ != Phase::kSignedIn || session_->token != token) {
    base::DictValue reply;
    reply.Set("error", "failed");
    std::move(done).Run(std::move(reply));
    return;
  }
  // The billing page's answer adds the plan bought and a payment still being processed; access alone decides "active".
  std::string subscription;
  if (status == 200) {
    if (const auto billing = ParseObject(body)) {
      if (const auto* bought = billing->FindString("plan")) plan = *bought;
      if (const auto* row = billing->FindDict("subscription")) {
        if (const auto* state = row->FindString("status")) subscription = *state;
      }
    }
  }
  std::move(done).Run(HostedEntitlementAnswer(access, plan, subscription,
                                              HostedRealm(origin_) == "development"));
}

bool CloudAccount::OpenHostedReplica() {
  const auto service = SyncServiceOrigin(origin_);
  if (!service || !session_ || phase_ != Phase::kSignedIn || AccountId().empty() || !SignedInProfilesShareOneAccount() ||
      HostsHubHere() || OtherPairingRefusesCloud(OtherPairingHere(), HostedChosen(), ReplicaJoined()) || (!SavedRelationship().empty() && !HostedSlot()) ||
      (old_hub_on_disk_ && !HostedSlot())) {
    return false;
  }
  const std::string relationship = HostedRelationship(AccountId());
  // This Profile's network (its proxy, its certificates), looked up for every request and never kept: the pairing's worker lives as long as the browser, and
  // this Profile may close and open again meanwhile. A closed Profile's network drops every request before it is sent, so sync stopped until a restart.
  // While the Profile is not loaded, the browser's own.
  auto network = base::MakeRefCounted<HostedNetwork>(
      base::SequencedTaskRunner::GetCurrentDefault(),
      base::BindRepeating([](const base::FilePath& path) -> scoped_refptr<network::SharedURLLoaderFactory> {
        if (!g_browser_process) return nullptr;
        auto* manager = g_browser_process->profile_manager();
        if (Profile* profile = manager ? manager->GetProfileByPath(path) : nullptr)
          return profile->GetDefaultStoragePartition()->GetURLLoaderFactoryForBrowserProcess();
        auto* context = g_browser_process->system_network_context_manager();
        return context ? context->GetSharedURLLoaderFactory() : nullptr;
      }, profile_->GetPath()),
      GURL(*service), std::string(HostedRealm(origin_)));
  if (!DesktopSyncJoin::Get()->UseAccountRelationship(relationship, AccountId(), std::move(network))) return false;
  hosted_sync_ = true;
  setup_owner_ = setup_unclaimed_ = setup_local_ = false;
  setup_client_ = true;
  registered_relationship_ = confirmed_setup_relationship_ = relationship;
  return true;
}

void CloudAccount::SendHostedAccount(const char* method, std::string path,
                                     std::optional<std::string> body, ResponseCallback done) {
  if (!session_ || phase_ != Phase::kSignedIn || !HostedAvailable() || hosted_loader_) {
    std::move(done).Run(0, {});
    return;
  }
  // `done` always runs: -1 when the account changed while the request was out.
  SendTo(origin_.Resolve(path), method, std::move(body), true, &hosted_loader_,
      base::BindOnce([](base::WeakPtr<CloudAccount> self, std::string token,
                        ResponseCallback done, int status, std::string body) {
        bool current = self && self->session_ && self->phase_ == Phase::kSignedIn &&
            self->session_->token == token;
        // A refused session is not an unreachable service: it ends here, before any caller's offline way (which keeps syncing) can take it.
        if (current && SessionRejected(status)) {
          self->SessionEnded();
          current = false;
        }
        std::move(done).Run(current ? status : -1, current ? std::move(body) : std::string());
      }, weak_.GetWeakPtr(), session_->token, std::move(done)));
}

void CloudAccount::RunHosted(base::OnceCallback<void(SetupReply)> step, SetupReply done) {
  if (hosted_flow_) {
    std::move(done).Run("busy");
    return;
  }
  hosted_flow_ = true;
  // A sign-out drops the request that is out, and its answer with it (Forget): whoever waits (a page of Welcome) is still told.
  done = mojo::WrapCallbackWithDefaultInvokeIfNotRun(std::move(done), std::string("changed"));
  std::move(step).Run(base::BindOnce([](base::WeakPtr<CloudAccount> self, SetupReply done, std::string state) {
    if (!self) return;
    self->hosted_flow_ = false;
    self->Notify();
    std::move(done).Run(std::move(state));
  }, weak_.GetWeakPtr(), std::move(done)));
}

void CloudAccount::FailHosted(std::string problem, SetupReply done) {
  hosted_problem_ = std::move(problem);
  std::move(done).Run("cloudError");
}

// The service publishes another placement than the one this Mac pinned. A Mac that may follow its library keeps the pairing open and goes after it (hosted_follow.h). Any other
// stops: the pairing is closed and kept with its unsent changes, and the person is told.
void CloudAccount::HostedMoved(SetupReply done) {
  personal_hub_ = personal_hub_ || HostedSlot();  // nothing is sold here for a library that left Crescent Cloud
  if (session_ && HostedFollow::Get()->Takes(session_->account_id)) {
    hosted_problem_.clear();
    HostedFollow::Get()->Look(hosted_follow::Reason::kPlacement, session_->account_id);
    std::move(done).Run("connecting");
    return;
  }
  hosted_problem_ = "placement_changed";
  if (session_) DesktopSyncJoin::Get()->ReleaseAccount(session_->account_id);
  std::move(done).Run("cloudMoved");
}

void CloudAccount::LookupHosted(SetupReply done) {
  if (!OpenHostedReplica()) {
    std::move(done).Run(old_hub_on_disk_ ? "oldHub" : "conflict");
    return;
  }
  auto* client = DesktopSyncJoin::Get();
  const auto view = client->view();
  if (view.busy) {
    std::move(done).Run("busy");
    return;
  }
  if (view.phase == "hostData") {
    std::move(done).Run(HubIsAnotherAccounts() ? "conflict" : "oldHub");
    return;
  }
  if (view.phase == "revoked") {
    switch (crescent::mac_sync::StepForRemovedMac(true, HasRevokedReplica(), SignedInSinceRemoval())) {
      case crescent::mac_sync::RemovedMacStep::kRejoin:
        hosted_flow_ = false;
        OnboardingSetup("rejoin", std::move(done));
        return;
      case crescent::mac_sync::RemovedMacStep::kSignOutAndTell:
        CheckRemovedByHub();
        std::move(done).Run("loading");
        return;
      case crescent::mac_sync::RemovedMacStep::kNothing:
        std::move(done).Run("conflict");
        return;
    }
  }
  if (view.vault.empty() && !IsAccountProfile()) {  // (another Profile of the account joins for this computer)
    std::move(done).Run("cloudWaiting");
    return;
  }
  auto* local = g_browser_process->local_state();
  if (local->GetString(kHubInstallationPref).empty())
    local->SetString(kHubInstallationPref, base::Uuid::GenerateRandomV4().AsLowercaseString());
#if BUILDFLAG(IS_WIN)
  // This computer's proof is on disk before the service has a row that names it (as before a Hub's claim): the service holds its session to it.
  local->CommitPendingWrite();
#endif
  base::DictValue args;
  args.Set("founder", HostedChosen());
  client->HostedAction("prepare", base::WriteJson(args).value_or("{}"),
      base::BindOnce(&CloudAccount::OnHostedIdentity, weak_.GetWeakPtr(), std::move(done)));
}

void CloudAccount::OnHostedIdentity(SetupReply done, std::string body) {
  auto identity = ParseObject(body);
  if (!identity || !identity->FindBool("ok").value_or(false)) {
    const std::string error = ErrorCode(body);
    if (error == "RELATIONSHIP_MISMATCH") {
      HostedMoved(std::move(done));
    } else {
      FailHosted(error, std::move(done));
    }
    return;
  }
  SendHostedAccount("GET", kHostedHubPath, std::nullopt,
      base::BindOnce(&CloudAccount::OnHostedVault, weak_.GetWeakPtr(), std::move(*identity), std::move(done)));
}

void CloudAccount::OnHostedVault(base::DictValue identity, SetupReply done, int status, std::string body) {
  if (status < 0) {
    std::move(done).Run("changed");
    return;
  }
  auto* client = DesktopSyncJoin::Get();
  const std::string pinned = client->view().vault;
  const bool founder = identity.FindBool("founder").value_or(false);
  if (status == 200) {
    auto grant = ParseObject(body);
    const auto* vault = grant ? grant->FindString("vault") : nullptr;
    if (!vault || !grant->FindString("hubPublicKey")) {
      FailHosted("hosted_unavailable", std::move(done));
      return;
    }
    if (!pinned.empty() && pinned != *vault) {
      HostedMoved(std::move(done));
      return;
    }
    client->HostedAction("bind", base::WriteJson(*grant).value_or("{}"),
        base::BindOnce(&CloudAccount::OnHostedBound, weak_.GetWeakPtr(), std::move(identity), pinned.empty(),
                       std::move(done)));
    return;
  }
  const std::string error = ErrorCode(body);
  if (status == 404 && (error == "not_found" || error == "not_hosted")) {
    if (!pinned.empty()) {
      HostedMoved(std::move(done));
    } else if (error == "not_hosted") {
      // The account has a Personal Hub: the Cloud choice is let go, and the setup goes on as for any such account.
      AbandonHosted("lookup", std::move(done));
    } else if (founder) {
      ClaimHostedVault(std::move(done));
    } else {
      FailHosted("hosted_unavailable", std::move(done));
    }
    return;
  }
  // No answer, or the service is not serving: what this Mac has stays as it is, and its changes wait.
  if (!pinned.empty() && ReplicaJoined()) {
    if (!client->view().busy) client->SyncNow();
    hosted_problem_.clear();
    std::move(done).Run(founder ? "cloudReady" : "hubOffline");
    return;
  }
  FailHosted(status == 503 ? "hosted_unavailable" : "offline", std::move(done));
}

void CloudAccount::ClaimHostedVault(SetupReply done) {
  if (!MayFoundCloudLibrary()) {
    FailHosted("hosted_unavailable", std::move(done));
    return;
  }
  base::DictValue claim;
  claim.Set("account", AccountId());
  claim.Set("installation", g_browser_process->local_state()->GetString(kHubInstallationPref));
  DesktopSyncJoin::Get()->HostedAction("proof", base::WriteJson(claim).value_or("{}"),
      base::BindOnce([](base::WeakPtr<CloudAccount> self, SetupReply done, std::string text) {
        if (!self) return;
        auto proof = ParseObject(text);
        if (!proof || !proof->FindDict("record") || !proof->FindString("proof")) {
          self->FailHosted(ErrorCode(text), std::move(done));
          return;
        }
        proof->Remove("ok");
        self->SendHostedAccount("POST", kHostedHubPath, base::WriteJson(*proof),
            base::BindOnce([](base::WeakPtr<CloudAccount> self, SetupReply done, int status, std::string response) {
              if (!self) return;
              if (status < 0) {
                std::move(done).Run("changed");
                return;
              }
              auto grant = ParseObject(response);
              if ((status == 200 || status == 201) && grant && grant->FindString("vault") &&
                  grant->FindString("hubPublicKey")) {
                base::DictValue identity;
                identity.Set("founder", true);
                DesktopSyncJoin::Get()->HostedAction("bind", base::WriteJson(*grant).value_or("{}"),
                    base::BindOnce(&CloudAccount::OnHostedBound, self, std::move(identity), true, std::move(done)));
                return;
              }
              const std::string error = ErrorCode(response);
#if BUILDFLAG(IS_WIN)
              // Another computer's claim came first: its vault is looked up at once (and only once), so that this PC lets its unused founding go and joins (OnHostedBound), with no error in between.
              if (status == 409 && error == "hub_conflict") {
                self->SendHostedAccount("GET", kHostedHubPath, std::nullopt,
                    base::BindOnce([](base::WeakPtr<CloudAccount> self, SetupReply done, int status, std::string vault) {
                      if (!self) return;
                      if (status != 200) {
                        self->FailHosted("hub_conflict", std::move(done));
                        return;
                      }
                      base::DictValue identity;
                      identity.Set("founder", true);
                      self->OnHostedVault(std::move(identity), std::move(done), status, std::move(vault));
                    }, self, std::move(done)));
                return;
              }
#endif
              self->FailHosted(!error.empty() ? error : status == 429 ? "too_many_requests" : "offline",
                               std::move(done));
            }, self, std::move(done)));
      }, weak_.GetWeakPtr(), std::move(done)));
}

void CloudAccount::OnHostedBound(base::DictValue identity, bool first_binding, SetupReply done, std::string body) {
  const auto binding = ParseObject(body);
  const bool founder = identity.FindBool("founder").value_or(false);
  if (!binding || !binding->FindBool("ok").value_or(false)) {
    if (founder && first_binding && ErrorCode(body) == "RELATIONSHIP_MISMATCH") {
      // Another computer of the account made the vault first: this Mac's unused founder state is set aside and it asks to join that vault.
#if BUILDFLAG(IS_WIN)
      hosted_elsewhere_ = AccountId();
#endif
      AbandonHosted("lookup", std::move(done));
    } else {
      HostedMoved(std::move(done));
    }
    return;
  }
  hosted_problem_.clear();
  // (The person makes this account's library from this Profile: what it was signed in to before counts no more.)
  if (founder && first_binding) TakenIntoLibrary(profile_->GetPath().BaseName().AsUTF8Unsafe());
  if (founder) {
    SetupHostedFounder("setup", std::move(done));
    return;
  }
  if (identity.FindBool("enrolled").value_or(false)) {
    hosted_refusal_.clear();
    auto answer = base::BindOnce([](base::WeakPtr<CloudAccount> self, SetupReply done) {
      if (!self) return;
      self->PullHosted();
      std::move(done).Run(!self->ReplicaJoined() ? "connecting"
                          : DesktopSyncJoin::Get()->view().reach == DesktopSyncJoin::View::Reach::kSilent ? "hubOffline" : "connected");
    }, weak_.GetWeakPtr(), std::move(done));
    if (ReplicaJoined()) LetDevicesIn(std::move(answer));
    else std::move(answer).Run();
    return;
  }
  if (hosted_enrollment_.empty()) {
    // Turned away by the person: this Mac does not ask again by itself (AskToJoinAgain).
    if (hosted_refusal_ == kJoinTurnedAway) {
      FailHosted(hosted_refusal_, std::move(done));
      return;
    }
    StartHostedEnrollment(std::move(identity), std::move(done));
  } else {
    PollHostedEnrollment(std::move(done));
  }
}

// At most once a minute, and at once while the first pull is not done: the replica's state, and what stopped its outbox, come back with it.
void CloudAccount::PullHosted() {
  auto* client = DesktopSyncJoin::Get();
  if (client->view().busy) return;
  const auto now = base::TimeTicks::Now();
  if (!ReplicaJoined() || last_replica_pull_.is_null() || now - last_replica_pull_ >= base::Minutes(1)) {
    last_replica_pull_ = now;
    client->SyncNow();
  }
}

void CloudAccount::SetupHostedFounder(std::string action, SetupReply done) {
  // (A computer that moved its Hub's library to Crescent Cloud is that library's founder, and finishes its setup here.)
  if (!MayFoundCloudLibrary() && !MayMoveCloudLibrary()) {
    FailHosted("hosted_unavailable", std::move(done));
    return;
  }
  if (phone_sync::ProfileSyncIdOf(profile_->GetPrefs()).empty()) {
    // The Profile's id is not settled yet (a Profile made a moment ago: profile_id_service.h): the setup goes on when it is.
    phone_sync::WhenProfileHasId(profile_, base::BindOnce([](base::WeakPtr<CloudAccount> self, std::string action, SetupReply done, bool has_id) {
      if (!self || !has_id) {
        std::move(done).Run("changed");
        return;
      }
      self->SetupHostedFounder(std::move(action), std::move(done));
    }, weak_.GetWeakPtr(), std::move(action), std::move(done)));
    return;
  }
  base::DictValue args;
  args.Set("local", profile_->GetPath().BaseName().AsUTF8Unsafe());
  args.Set("profile", phone_sync::ProfileSyncIdOf(profile_->GetPrefs()));
  auto* manager = g_browser_process->profile_manager();
  auto* entry = manager ? manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(profile_->GetPath()) : nullptr;
  args.Set("name", entry ? base::UTF16ToUTF8(entry->GetLocalProfileName()) :
      profile_->GetPrefs()->GetString(::prefs::kProfileName));
  if (const auto* name = args.FindString("name"); !name || name->empty())
    args.Set("name", "Default");
  // The linked Profile identifier must survive an interruption at any point.
  profile_->GetPrefs()->CommitPendingWrite(base::BindOnce(
      [](base::WeakPtr<CloudAccount> self, std::string action, std::string args, SetupReply done) {
        if (!self || self->phase_ != Phase::kSignedIn) {
          std::move(done).Run("changed");
          return;
        }
        DesktopSyncJoin::Get()->HostedAction(std::move(action), std::move(args),
            base::BindOnce([](base::WeakPtr<CloudAccount> self, SetupReply done, std::string response) {
              if (!self) return;
              auto parsed = ParseObject(response);
              if (!parsed || !parsed->FindBool("ok").value_or(false)) {
                self->FailHosted(ErrorCode(response), std::move(done));
                return;
              }
              self->hosted_problem_.clear();
              self->LetDevicesIn(base::BindOnce([](base::WeakPtr<CloudAccount> self, SetupReply done) {
                if (self) self->PullHosted();
                std::move(done).Run("cloudReady");
              }, self, std::move(done)));
            }, self, std::move(done)));
      }, weak_.GetWeakPtr(), std::move(action), base::WriteJson(args).value_or("{}"), std::move(done)));
}

void CloudAccount::StartHostedEnrollment(base::DictValue identity, SetupReply done) {
  base::DictValue request;
  for (const char* field : {"device", "publicKey", "nonce"}) {
    const auto* value = identity.FindString(field);
    if (!value) {
      FailHosted({}, std::move(done));
      return;
    }
    request.Set(field, *value);
  }
  hosted_join_number_ = HostedJoinNumber(*request.FindString("publicKey"));
  SendHostedAccount("POST", kHostedEnrollPath, base::WriteJson(request),
      base::BindOnce([](base::WeakPtr<CloudAccount> self, SetupReply done, int status, std::string body) {
        if (!self) return;
        if (status < 0) {
          std::move(done).Run("changed");
          return;
        }
        auto reply = ParseObject(body);
        const auto* id = reply ? reply->FindString("id") : nullptr;
        if (status != 200 || !id || !base::Uuid::ParseLowercase(*id).is_valid()) {
          const std::string error = ErrorCode(body);
          self->FailHosted(!error.empty() ? error : "offline", std::move(done));
          return;
        }
        self->hosted_enrollment_ = *id;
        // Asked again after there was no room: it keeps saying so until a computer of the vault answers otherwise.
        if (!self->hosted_refusal_.empty()) self->FailHosted(self->hosted_refusal_, std::move(done));
        else std::move(done).Run("cloudWaiting");
      }, weak_.GetWeakPtr(), std::move(done)));
}

void CloudAccount::PollHostedEnrollment(SetupReply done) {
  SendHostedAccount("GET", std::string(kHostedEnrollPath) + "/" + hosted_enrollment_, std::nullopt,
      base::BindOnce([](base::WeakPtr<CloudAccount> self, SetupReply done, int status, std::string body) {
        if (!self) return;
        if (status < 0) {
          std::move(done).Run("changed");
          return;
        }
        // A request lasts ten minutes; the next look makes a new one.
        if (status == 404) self->hosted_enrollment_.clear();
        auto reply = ParseObject(body);
        const auto* state = reply ? reply->FindString("state") : nullptr;
        if (status == 200 && state && *state == "ready") {
          DesktopSyncJoin::Get()->HostedAction("accept", std::move(body),
              base::BindOnce([](base::WeakPtr<CloudAccount> self, SetupReply done, std::string response) {
                if (!self) return;
                const auto parsed = ParseObject(response);
                if (parsed && parsed->FindBool("ok").value_or(false)) {
                  self->hosted_enrollment_.clear();
                  self->hosted_refusal_.clear();
                  self->hosted_problem_.clear();
                  std::move(done).Run("connecting");
                  return;
                }
                const std::string error = ErrorCode(response);
                if (error == "INVITATION_ENDED") {
                  self->hosted_enrollment_.clear();
                  std::move(done).Run("cloudWaiting");
                  return;
                }
                self->FailHosted(error, std::move(done));
              }, self, std::move(done)));
          return;
        }
        // A computer of the vault answered, and did not let this Mac in. The plan is full: the next look asks again, so that making room is enough. The person said no: it waits for them.
        if (status == 200 && state && *state == "refused") {
          const auto* why = reply->FindString("error");
          self->hosted_enrollment_.clear();
          self->hosted_refusal_ = std::string(HostedRefusalProblem(why ? std::string_view(*why) : std::string_view()));
          self->FailHosted(self->hosted_refusal_, std::move(done));
          return;
        }
        if (!self->hosted_refusal_.empty()) self->FailHosted(self->hosted_refusal_, std::move(done));
        else std::move(done).Run("cloudWaiting");
      }, weak_.GetWeakPtr(), std::move(done)));
}

// A computer of the vault: the person is asked about each device of the account that asks to join, one at a time (AskAboutDevice), and it is let in when they allow it. Being signed in to the
// account is not enough: a sign-in can be somebody else's, and letting a device in hands it the library's key. The sync service refuses one more device than the plan covers.
void CloudAccount::LetDevicesIn(base::OnceClosure done) {
  SendHostedAccount("GET", kHostedEnrollPath, std::nullopt,
      base::BindOnce([](base::WeakPtr<CloudAccount> self, base::OnceClosure done, int status, std::string body) {
        if (!self) return;
        auto waiting = ParseHostedJoinRequests(status, body);
        // The device on screen no longer waits: it was answered on another computer, it gave up, or its ten minutes are over.
        if (status == 200 && !self->hosted_asking_.empty() && std::ranges::none_of(waiting, [&](const auto& request) { return request.id == self->hosted_asking_; })) {
          self->hosted_asking_.clear();
          phone_sync::CloseJoinPrompt();
        }
        self->LetNextDeviceIn(std::move(waiting), 0, std::move(done));
      }, weak_.GetWeakPtr(), std::move(done)));
}

void CloudAccount::LetNextDeviceIn(std::vector<HostedJoinRequest> waiting, int tries, base::OnceClosure done) {
  if (waiting.empty() || phase_ != Phase::kSignedIn || !hosted_sync_) {
    std::move(done).Run();
    return;
  }
  // A pull is under way: the core does one thing at a time. (The person is asked meanwhile, and a refusal is told: neither needs it.)
  if (HostedJoinIsAllowed(hosted_allowed_, waiting.front()) && !hosted_refused_.contains(waiting.front().id) && DesktopSyncJoin::Get()->view().busy) {
    if (tries >= 40) {
      std::move(done).Run();  // (the next look is at most a minute away)
      return;
    }
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE, base::BindOnce(&CloudAccount::LetNextDeviceIn, weak_.GetWeakPtr(), std::move(waiting), tries + 1, std::move(done)), base::Milliseconds(250));
    return;
  }
  HostedJoinRequest request = std::move(waiting.front());
  waiting.erase(waiting.begin());
  if (hosted_refused_.contains(request.id)) {
    TurnDeviceAway(std::move(request.id), std::move(waiting), std::move(done));
    return;
  }
  if (!HostedJoinIsAllowed(hosted_allowed_, request)) {
    AskAboutDevice(request, waiting.size() + 1);
    LetNextDeviceIn(std::move(waiting), 0, std::move(done));
    return;
  }
  // Looked at once more just before it is let in: a device that stopped waiting since the list was read would use a place of the plan for nothing.
  const std::string path = std::string(kHostedEnrollPath) + "/" + request.id;
  SendHostedAccount("GET", path, std::nullopt,
      base::BindOnce([](base::WeakPtr<CloudAccount> self, HostedJoinRequest request, std::vector<HostedJoinRequest> waiting, base::OnceClosure done, int status, std::string body) {
        if (!self) return;
        if (HostedJoinStillWaiting(status, body)) self->LetDeviceIn(std::move(request), std::move(waiting), std::move(done));
        else self->LetNextDeviceIn(std::move(waiting), 0, std::move(done));
      }, weak_.GetWeakPtr(), std::move(request), std::move(waiting), std::move(done)));
}

void CloudAccount::LetDeviceIn(HostedJoinRequest request, std::vector<HostedJoinRequest> waiting, base::OnceClosure done) {
  DesktopSyncJoin::Get()->HostedAction("approve", base::WriteJson(request.device).value_or("{}"),
      base::BindOnce([](base::WeakPtr<CloudAccount> self, std::string id, std::vector<HostedJoinRequest> waiting, base::OnceClosure done, std::string text) {
        if (!self) return;
        const std::optional<std::string> answer = HostedJoinAnswer(text);
        if (!answer) {  // it could not be done now: the request stays, for this Mac's next look or another computer's
          self->LetNextDeviceIn(std::move(waiting), 0, std::move(done));
          return;
        }
        const bool let_in = ErrorCode(text).empty();
        self->SendHostedAccount("PUT", std::string(kHostedEnrollPath) + "/" + id, *answer,
            base::BindOnce([](base::WeakPtr<CloudAccount> self, bool let_in, std::vector<HostedJoinRequest> waiting, base::OnceClosure done, int status, std::string) {
              if (!self) return;
              if (let_in && status == 200) ++self->hosted_joined_;
              self->LetNextDeviceIn(std::move(waiting), 0, std::move(done));
            }, self, let_in, std::move(waiting), std::move(done)));
      }, weak_.GetWeakPtr(), request.id, std::move(waiting), std::move(done)));
}

// The person did not allow it: the service tells the device, and no other computer asks about it any more. A service that does not know this answer refuses it, and the request then ends by itself.
void CloudAccount::TurnDeviceAway(std::string id, std::vector<HostedJoinRequest> waiting, base::OnceClosure done) {
  SendHostedAccount("PUT", std::string(kHostedEnrollPath) + "/" + id, HostedTurnedAwayAnswer(),
      base::BindOnce([](base::WeakPtr<CloudAccount> self, std::vector<HostedJoinRequest> waiting, base::OnceClosure done, int, std::string) {
        if (self) self->LetNextDeviceIn(std::move(waiting), 0, std::move(done));
      }, weak_.GetWeakPtr(), std::move(waiting), std::move(done)));
}

void CloudAccount::AskAboutDevice(const HostedJoinRequest& request, size_t waiting) {
  const std::string* const device = request.device.FindString("device");
  const std::string* const key = request.device.FindString("publicKey");
  if (!hosted_asking_.empty() || !device || !key || !session_) return;  // (one question at a time: the next look asks about the next device)
  int in_all = 0;
  for (const auto& [name, times] : hosted_turned_away_) in_all += times;
  const auto known = hosted_turned_away_.find(*device);
  if (!AsksAboutJoin(known == hosted_turned_away_.end() ? 0 : known->second, in_all)) {
    hosted_refused_.insert(request.id);  // (the next look tells the service)
    return;
  }
  hosted_asking_ = request.id;
  if (const std::optional<bool> qa = phone_sync::QaJoinAnswer()) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, base::BindOnce(&CloudAccount::AnswerAboutDevice, weak_.GetWeakPtr(), request.id, *device, *key, *qa), base::Seconds(1));
  }
  const HostedJoinQuestion question = HostedJoinQuestionText(base::UTF8ToUTF16(session_->email), HostedJoinNumber(*key), waiting);
  phone_sync::ShowJoinPrompt({question.title, question.text, question.caption, question.number}, base::BindOnce(&CloudAccount::AnswerAboutDevice, weak_.GetWeakPtr(), request.id, *device, *key));
}

void CloudAccount::AnswerAboutDevice(std::string id, std::string device, std::string key, bool allow) {
  if (hosted_asking_ != id) return;  // (it ended while the window was on screen)
  hosted_asking_.clear();
  phone_sync::CloseJoinPrompt();
  if (allow) {
    hosted_allowed_.insert_or_assign(std::move(id), std::move(key));
  } else {
    hosted_refused_.insert(std::move(id));
    ++hosted_turned_away_[device];
  }
  LookForDevices(0);  // (the look that carries it out: somebody waits at the other computer)
}

// This Profile no longer speaks for the account: a question on screen goes with it, and no answer given for one account counts for another.
void CloudAccount::ForgetJoinQuestions() {
  if (!hosted_asking_.empty()) phone_sync::CloseJoinPrompt();
  hosted_asking_.clear();
  hosted_allowed_.clear();
  hosted_refused_.clear();
}

// This Mac stops waiting to be let in: without this, a computer of the vault could still let it in for ten minutes, and the plan would count a device nobody uses. Best effort, on its own
// request: what comes next does not wait for it.
void CloudAccount::WithdrawHostedEnrollment() {
  if (hosted_enrollment_.empty() || !session_) return;
  SendTo(origin_.Resolve(std::string(kHostedEnrollPath) + "/" + hosted_enrollment_), "DELETE", std::nullopt, /*with_token=*/true, &withdraw_loader_,
         base::BindOnce([](int, std::string) {}));
  hosted_enrollment_.clear();
}

// Only for a Mac that never pinned a vault: its unused hosted state is set aside whole (never deleted), and `next` runs as on a Mac that never chose Crescent Cloud.
void CloudAccount::AbandonHosted(std::string next, SetupReply done) {
  auto* client = DesktopSyncJoin::Get();
  if (client->view().busy) {
    std::move(done).Run("busy");
    return;
  }
  if (!client->view().vault.empty()) {
    std::move(done).Run("conflict");
    return;
  }
  profile_->GetPrefs()->ClearPref(kCloudHostedPref);
  WithdrawHostedEnrollment();
  auto go_on = base::BindOnce([](base::WeakPtr<CloudAccount> self, std::string next, SetupReply done, bool retired) {
    if (!self) return;
    if (!retired) {
      self->FailHosted({}, std::move(done));
      return;
    }
    self->hosted_sync_ = self->setup_client_ = self->hosted_flow_ = false;
    self->hosted_problem_.clear();
    self->hosted_enrollment_.clear();
    self->registered_relationship_.clear();
    self->confirmed_setup_relationship_.clear();
    self->setup_unclaimed_ = true;
    self->OnboardingSetup(std::move(next), std::move(done));
  }, weak_.GetWeakPtr(), std::move(next), std::move(done));
  if (!HostedSlot()) {
    std::move(go_on).Run(true);
    return;
  }
  client->RetireForPromotion(session_->account_id, base::Uuid::GenerateRandomV4().AsLowercaseString(), std::move(go_on));
}

bool CloudAccount::MayAddHostedProfile(Profile* profile) const {
  if (!profile || !UsesHostedSync() ||
      !HasAccountReplica() || !ReplicaJoined() || HasRevokedReplica()) return false;
  // The account's own Profile is linked by the first link. When another Profile was linked first (it was signed in before this one), it is a Profile like any other.
  if (profile == profile_ && !crescent::mac_sync::MacSync::Get()->view().linked) return false;
  auto* source_account = ForProfile(profile);
  // A local Profile can be added here only by an explicit action from
  // that Profile. A different signed-in account keeps its own library.
  if (!source_account ||
      !MayBeHostedSource(source_account->View().kind == AccountView::Kind::kSignedOut, source_account->View().kind == AccountView::Kind::kSignedIn, source_account->AccountId(), AccountId()) ||
      crescent::mac_sync::MacSync::Get()->IsLinkedProfile(profile)) return false;
  // Signed out is not enough: what another account's library put in the Profile stays out of this one's.
  if (crescent::mac_sync::HoldsAnotherAccountsLibrary(crescent::mac_sync::MacSync::Get()->SyncedAccountOf(profile->GetPath().BaseName().AsUTF8Unsafe()), AccountId())) return false;
  auto* manager = g_browser_process->profile_manager();
  auto* entry = manager ? manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(profile->GetPath()) : nullptr;
  return entry && phone_sync::ProfileMayBePublished(profile->IsRegularProfile(),
      crescent::ProfileIsRestoring(profile), crescent::IsProfileBeingDeleted(profile->GetPath()), entry->IsEphemeral());
}

void CloudAccount::AddHostedProfile(Profile* profile, SetupReply done) {
  if (!MayAddHostedProfile(profile)) {
    std::move(done).Run("profileUnavailable");
    return;
  }
  const std::string remote = phone_sync::ProfileSyncIdOf(profile->GetPrefs());
  if (remote.empty()) {
    // The Profile's id is not settled yet (profile_id_service.h): it is added when it is.
    phone_sync::WhenProfileHasId(profile, base::BindOnce([](base::WeakPtr<CloudAccount> self, base::WeakPtr<Profile> profile, SetupReply done, bool has_id) {
      if (!self || !profile || !has_id) {
        std::move(done).Run("profileUnavailable");
        return;
      }
      self->AddHostedProfile(profile.get(), std::move(done));
    }, weak_.GetWeakPtr(), profile->GetWeakPtr(), std::move(done)));
    return;
  }
  // The mark of the Profile's lists as they are written now: with it a Profile that is new in the library is sent for at once, also with no window (native/core/sync/publisher.h: NoteNewProfile).
  const std::string mark = phone_sync::StampFromPref(profile->GetPrefs()->GetDict(kSyncMarksPref)).Now();
  phone_sync::MarkMayBeRecorded(profile->GetPrefs());
  profile->GetPrefs()->CommitPendingWrite(base::BindOnce(
      [](base::WeakPtr<CloudAccount> self, base::WeakPtr<Profile> profile,
         std::string remote, std::string mark, SetupReply done) {
        if (!self || !profile || !self->MayAddHostedProfile(profile.get()) ||
            phone_sync::ProfileSyncIdOf(profile->GetPrefs()) != remote) {
          std::move(done).Run("profileUnavailable");
          return;
        }
        TakenIntoLibrary(profile->GetPath().BaseName().AsUTF8Unsafe());
        base::DictValue args;
        args.Set("local", profile->GetPath().BaseName().AsUTF8Unsafe());
        args.Set("profile", remote);
        auto* manager = g_browser_process->profile_manager();
        const auto* entry = manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(profile->GetPath());
        args.Set("name", base::UTF16ToUTF8(entry->GetLocalProfileName()));
        args.Set("mark", mark);
        DesktopSyncJoin::Get()->HostedAction("addProfile", base::WriteJson(args).value_or("{}"),
            base::BindOnce([](SetupReply done, std::string body) {
              const auto result = ParseObject(body);
              if (result && result->FindBool("ok").value_or(false)) {
                crescent::mac_sync::MacSync::Get()->SyncNow();
                std::move(done).Run(result->FindBool("queued").value_or(false)
                    ? "profileQueued" : "profileLinked");
              } else {
                std::move(done).Run(ErrorCode(body) == "ALREADY_LINKED" ? "profileConflict" : "profileUnavailable");
              }
            }, std::move(done)));
      }, weak_.GetWeakPtr(), profile->GetWeakPtr(), remote, mark, std::move(done)));
}
#endif  // BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
namespace {
// What this computer holds of `account`'s Hub and of others' (synced_accounts.h: JudgeHubClaim), as a task for a sequence that may block. `primary` is the Profile the Hub
// starts from. Null until whose library each Profile holds is known; it is asked for then.
base::OnceCallback<mac_sync::HubClaim()> HubJudgement(const std::string& account, const base::FilePath& primary) {
  auto* sync = mac_sync::MacSync::Get();
  base::FilePath user_data;
  if (!sync->SyncedAccountsKnown() || !base::PathService::Get(chrome::DIR_USER_DATA, &user_data)) {
    sync->LearnSyncedAccounts();
    return base::OnceCallback<mac_sync::HubClaim()>();
  }
  auto* local = g_browser_process->local_state();
  return base::BindOnce(&mac_sync::JudgeHubClaim, user_data, mac_sync::PairingsIn(local->GetDict(kAccountReplicasPref), ReadLegacy(local), local->GetString(kHubOwnerPref)),
                        local->GetDict(kSyncedAccountsPref).Clone(), account, primary.BaseName().AsUTF8Unsafe(), sync->UnsettledAccounts());
}
}  // namespace
#endif

void CloudAccount::OnboardingSetup(std::string action, SetupReply done) {
  using Kind = AccountView::Kind;
  const auto view = View();
  if (view.kind != Kind::kSignedIn || !session_ || sign_out_failed_) {
    std::move(done).Run(view.kind == Kind::kSignedOut ? "guest" : "loading");
    return;
  }
  // No claim of the account's Hub from a computer that may not be it (cloud_account_policy.h): before anything is written or sent.
  if (action == "claim" && !MayBeAccountHub()) {
    std::move(done).Run("unavailable");
    return;
  }
  if (parking_host_ || setup_loader_
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
      || DesktopSyncJoin::Get()->forgetting()
#endif
      ) {
    std::move(done).Run("busy");
    return;
  }
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (action != "signOut" && HostedFollow::Get()->Repair(session_->account_id)) {
    std::move(done).Run("busy");
    return;
  }
#if BUILDFLAG(IS_WIN)
  // Welcome asks again while the setup is busy. Once another computer made the library (OnHostedBound) that only looks: the choice to make one stays let go, and this PC goes on as one that joins.
  if (action == "cloud" && !hosted_elsewhere_.empty() && hosted_elsewhere_ == AccountId()) action = "lookup";
#endif
  if (action == "cloud") {
    if (!HostedChosen() && !HostedSlot() && !MayChooseHostedSync()) {
      std::move(done).Run("conflict");
      return;
    }
    // The choice is written first, so that a browser quit in the middle of the setup goes on with it.
    profile_->GetPrefs()->SetString(kCloudHostedPref, AccountId());
#if BUILDFLAG(IS_WIN)
    profile_->GetPrefs()->CommitPendingWrite();  // (also when the browser is ended by force a moment later)
#endif
    hosted_problem_.clear();
    hosted_refusal_.clear();
    action = "lookup";
  }
  // Another choice instead of a Crescent Cloud setup that never got a vault: the choice and its unused state are let go.
  if ((action == "claim" || action == "local") && HostedChosen() && DesktopSyncJoin::Get()->view().vault.empty()) {
    AbandonHosted(std::move(action), std::move(done));
    return;
  }
  if (action == "lookup" && HostedAvailable() && !HubMoveUnderWay() && !HostsHubHere() &&
      (HostedSlot() || (HostedChosen() && SavedRelationship().empty()))) {
    RunHosted(base::BindOnce(&CloudAccount::LookupHosted, weak_.GetWeakPtr()), std::move(done));
    return;
  }
#endif
  // "Sign out of this account" (the refusals that waiting cannot change: another account's pairing or Hub is on this Mac): this Profile's account is signed out, and the person signs in
  // as the other account. Each account keeps its own pairing on disk (replica_slots.h), so nothing is lost, and the pairing that was open is closed. Never for the Mac that hosts
  // the account's Hub (its Hub keeps running for its phones; it cannot sign out at all while it hosts, mac_sync_policy.h: MaySignOut, and moving the Hub is issue #274). The page then polls until the sign-in form is back.
  // The Hub Mac does not sign out while it hosts the Hub (mac_sync_policy.h: MaySignOut): Welcome says why in the line below the button.
  if (action == "signOut") {
    if (!crescent::mac_sync::MaySignOut(HostsHubHere(), ProfilesSignedInToThisAccount())) { std::move(done).Run("signOutBlocked"); return; }
    // A move of the library waits while its account is signed out, and the person is told before they sign out: Settings asks first.
    if (HostedMoveUnderWay()) { std::move(done).Run("signOutMoving"); return; }
    if (parking_host_ || sign_out_failed_) { std::move(done).Run("unavailable"); return; }
    SignOut();
    std::move(done).Run("loading");
    return;
  }
  // Joining again, on a Mac the Hub removed that the person signed in again (CheckRemovedByHub; no button asks for it): its revoked pairing is set aside whole (never deleted; no Profile is
  // touched), the links it held (local Profile -> Hub Profile id) are kept for the new pairing (DesktopSyncJoin::RetireRevokedAccountReplica), and the join starts from a lookup like any new Mac's,
  // so that the Hub lists it as a new device. Right after that pairing the kept links are made again by ID (MacSync); only the Profiles that cannot be get the usual choice (Welcome step 11).
  if (action == "rejoin") {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    if (!HasRevokedReplica() || !SignedInSinceRemoval()) { std::move(done).Run("conflict"); return; }
    setup_timer_.Stop();
    setup_request_.clear();
    last_replica_pull_ = base::TimeTicks();
    confirmed_setup_relationship_.clear();
    setup_client_ = false;
    DesktopSyncJoin::Get()->RetireRevokedAccountReplica(session_->account_id, base::BindOnce(
        [](base::WeakPtr<CloudAccount> self, std::string token, SetupReply done, bool retired) {
          if (!self) return;
          if (!retired) {
            // Said in Settings and Welcome, and tried again by the setup loop (the old pairing is looked at again, and set aside once it can be).
            self->message_ = u"Crescent Browser couldn’t set this " CRESCENT_COMPUTER u"’s old connection aside, so it isn’t syncing yet. Check that this " CRESCENT_COMPUTER u"’s disk isn’t full or locked; it tries again by itself.";
            self->Notify();
            if (self->phase_ == Phase::kSignedIn && !self->setup_timer_.IsRunning())
              self->setup_timer_.Start(FROM_HERE, base::Seconds(30), self.get(), &CloudAccount::ContinueSetup);
            std::move(done).Run("rejoinFailed");
            return;
          }
          if (!self->session_ || self->phase_ != Phase::kSignedIn || self->session_->token != token) {
            std::move(done).Run("changed");
            return;
          }
          self->ClearRemovedByHub();  // the join has begun: the notice has done its work
          self->message_.clear();
          // The join goes on by itself from here (Settings has no page to poll it).
          self->setup_timer_.Start(FROM_HERE, base::Seconds(5), self.get(), &CloudAccount::ContinueSetup);
          self->OnboardingSetup("lookup", std::move(done));
        }, weak_.GetWeakPtr(), session_->token, std::move(done)));
#else
    std::move(done).Run("unavailable");
#endif
    return;
  }
  // The loader's "Use without multi-device sync" while this Mac's Hub never finished starting: the start is let go, then the same release as Undo Hub setup.
  if (action == "releaseStart") {
    if (!CanReleasePendingHost(/*starting_ok=*/true)) { std::move(done).Run("conflict"); return; }
    phone_sync::PhoneSync::Get()->CancelStart();
    action = "release";
  }
  // The loader's "Try again": a start that hangs or failed is let go, then the Hub starts the way "Start my Personal Hub" does (a lookup of the reservation this Mac already holds, never a claim).
  const bool restart = action == "retryStart";
  if (restart) {
    if (!MayRetryStart(IsOnboardingHost(), vault_not_moved_)) { std::move(done).Run("conflict"); return; }
    action = "resumeHost";
  }
  if (action == "release") {
    if (!CanReleasePendingHost()) { std::move(done).Run("conflict"); return; }
    const auto relationship = releasable_relationship_;
    parking_host_ = true;
    auto* prefs = profile_->GetPrefs();
    prefs->SetString(kPendingHubReleasePref, relationship);
    prefs->CommitPendingWrite(base::BindOnce(
        [](base::WeakPtr<CloudAccount> self, std::string token, std::string id, SetupReply done) {
          if (!self) return;
          if (!self->session_ || self->session_->token != token || !self->CanReleasePendingHost() ||
              self->releasable_relationship_ != id) {
            self->parking_host_ = false;
            self->profile_->GetPrefs()->ClearPref(kPendingHubReleasePref);
            std::move(done).Run("changed");
            return;
          }
          phone_sync::PhoneSync::Get()->ParkUnfinishedHost(id, base::BindOnce(
              [](base::WeakPtr<CloudAccount> self, std::string token, SetupReply done, bool parked) {
                if (!self) return;
                self->parking_host_ = false;
                if (!parked) {
                  self->profile_->GetPrefs()->ClearPref(kPendingHubReleasePref);
                  std::move(done).Run("releaseFailed");
                  return;
                }
                g_browser_process->local_state()->ClearPref(kHubOwnerPref);
                self->SendSetup(std::move(token), "release", std::move(done), false);
              }, self, std::move(token), std::move(done)));
        }, weak_.GetWeakPtr(), session_->token, relationship, std::move(done)));
    return;
  }
  // "Retire the old Hub and connect" (Welcome): this Mac hosted a Hub before and the account's Hub is on another Mac now. The person has chosen to give the old one up, so it is
  // stopped and moved aside whole (never deleted: its vault, keys, phones and Recovery Kit state stay in the "Crescent Retired Hub" folder), and the join goes on from a lookup.
  if (action == "retireOldHub") {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    if (IsOnboardingHost() || SignedInCount() != 1 || !old_hub_on_disk_ || HubIsAnotherAccounts() ||
        !SavedRelationship().empty()) {
      std::move(done).Run("conflict");
      return;
    }
    parking_host_ = true;
    phone_sync::PhoneSync::Get()->RetireHub(base::BindOnce(
        [](base::WeakPtr<CloudAccount> self, std::string token, SetupReply done, bool retired) {
          if (!self) return;
          self->parking_host_ = false;
          if (!retired) {
            std::move(done).Run("retireFailed");
            return;
          }
          self->old_hub_on_disk_ = false;
          // The VPN address recorded for the old Hub went with it, and so did its owner.
          g_browser_process->local_state()->ClearPref(kHubVpnPref);
          g_browser_process->local_state()->ClearPref(kHubOwnerPref);
          if (!self->session_ || self->phase_ != Phase::kSignedIn || self->session_->token != token) {
            std::move(done).Run("changed");
            return;
          }
          self->OnboardingSetup("lookup", std::move(done));
        }, weak_.GetWeakPtr(), session_->token, std::move(done)));
#else
    std::move(done).Run("unavailable");
#endif
    return;
  }
  if (!releasable_relationship_.empty() &&
      profile_->GetPrefs()->GetString(kPendingHubReleasePref) == releasable_relationship_ && action != "lookup") {
    std::move(done).Run("releasePending");
    return;
  }
  if (action == "local") {
    setup_local_ = setup_unclaimed_ && !IsOnboardingClient();
    std::move(done).Run(setup_local_ ? "local" : "unavailable");
    return;
  }
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (action == "retryEnrollment" && HasAccountReplica()) {
    auto* client = DesktopSyncJoin::Get();
    if (client->view().phase == "pairing" && client->view().error == "INVITATION_ENDED") {
      setup_request_.clear();
      client->CancelPairing();  // Rechecks for approval before removing any tentative state.
      std::move(done).Run("connecting");
      return;
    }
    if (client->view().phase == "idle" && (client->view().error == "PAIRING_DENIED" || HubDenied()) && setup_request_.empty()) {
      client->ForgetDenial();
      profile_->GetPrefs()->ClearPref(kHubDeniedPref);
      RequestDesktopLink(session_->token, std::move(done));  // a new request: DriveReplica goes on with it
      return;
    }
  }
#endif
  if (action != "lookup" && action != "claim" && action != "initialized" &&
      action != "resumeHost") {
    std::move(done).Run("unavailable");
    return;
  }
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (action == "claim" && DesktopSyncJoin::QaEnabled()) {
    std::move(done).Run("clientOnly");
    return;
  }
#endif
  // A Mac is either a Hub or a joining Mac: this account cannot host while ANY account holds a pairing here (its own, or another account's), nor take over a Hub that is
  // another account's.
  if (action == "claim" && (SignedInCount() != 1 || !SavedRelationship().empty() || OtherPairingHere() ||
                            (old_hub_on_disk_ && HubIsAnotherAccounts()))) {
    std::move(done).Run("conflict");
    return;
  }
  const auto host = phone_sync::PhoneSync::Get()->view();
  if (action == "initialized" &&
      (!IsOnboardingHost() || host.kind != phone_sync::View::Kind::kOn ||
       !host.recovery_kit_saved)) {
    std::move(done).Run("unavailable");
    return;
  }
  if (action == "lookup" && IsOnboardingHost() && host.kind == phone_sync::View::Kind::kOn &&
      host.recovery_kit_saved) {
    if (!setup_ready_) action = "ready";
    else if (!setup_initialized_ && profile_->GetPrefs()->GetBoolean(kOnboardingCompletedPref))
      action = "initialized";
  }
  if (restart) phone_sync::PhoneSync::Get()->CancelStart();
  auto* local = g_browser_process->local_state();
  if (local->GetString(kHubInstallationPref).empty())
    local->SetString(kHubInstallationPref, base::Uuid::GenerateRandomV4().AsLowercaseString());
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (action == "claim") {
    // The Hub starts from this Profile. One that holds another account's library is left out of the account's Hub, and no computer could then be linked to it: refused before
    // anything is claimed.
    auto judge = HubJudgement(session_->account_id, profile_->GetPath());
    if (!judge) {
      std::move(done).Run("busy");
      return;
    }
    // Persist the installation proof before creating the remote row. An old
    // detached client directory must never reserve a host it cannot start.
    local->CommitPendingWrite(base::BindOnce([](base::WeakPtr<CloudAccount> self,
                                                std::string token, base::OnceCallback<mac_sync::HubClaim()> judge, SetupReply done) {
      if (!self) return;
      self->file_runner_->PostTaskAndReplyWithResult(
          FROM_HERE,
          base::BindOnce([](base::OnceCallback<mac_sync::HubClaim()> judge) { return std::make_pair(DesktopSyncJoin::BlocksHosting(), std::move(judge).Run().eligible); }, std::move(judge)),
          base::BindOnce([](base::WeakPtr<CloudAccount> self, std::string token, SetupReply done, std::pair<bool, bool> found) {
            if (!self) return;
            const auto [blocked, eligible] = found;
            if (!blocked && !eligible && self->session_ && self->session_->token == token) {
              self->leftover_client_data_ = true;  // (Welcome: sync data of an earlier join is here, so this computer can't host from it)
              std::move(done).Run("conflict");
              return;
            }
            self->SendSetup(std::move(token), "claim", std::move(done), blocked);
          }, self, token, std::move(done)));
    }, weak_.GetWeakPtr(), session_->token, std::move(judge), std::move(done)));
    return;
  }
#endif
  SendSetup(session_->token, std::move(action), std::move(done), false);
}

void CloudAccount::SendSetup(std::string token, std::string action, SetupReply done, bool blocked) {
  // A computer half way between Hub and joined computer takes no step of the setup: only the move decides what it is (issue #274).
  if (HubMoveUnderWay()) {
    std::move(done).Run("moving");
    return;
  }
  // The same for a move to or from Crescent Cloud: it only looks.
  if (HostedMoveUnderWay() && action != "lookup" && action != "resumeHost") {
    std::move(done).Run("moving");
    return;
  }
  leftover_client_data_ = blocked;
  if (blocked || (action == "claim" && !MayBeAccountHub()) || !session_ || phase_ != Phase::kSignedIn || session_->token != token ||
      (action == "claim" && SignedInCount() != 1)) {
    std::move(done).Run("conflict");
    return;
  }
  if (setup_loader_) { std::move(done).Run("busy"); return; }
  base::DictValue body;
  body.Set("action", action == "resumeHost" ? "lookup" : action);
  if ((action == "ready" || action == "initialized") && !host_relationship_.empty())
    body.Set("relationship", host_relationship_);
  if (action == "release") body.Set("relationship", profile_->GetPrefs()->GetString(kPendingHubReleasePref));
  const auto payload = base::WriteJson(body);
  SendTo(origin_.Resolve("/api/hub-setup"), "POST", payload, true, &setup_loader_,
         base::BindOnce(&CloudAccount::OnSetupResponse, weak_.GetWeakPtr(),
                        session_->token, action, std::move(done)));
}

void CloudAccount::OnSetupResponse(std::string session, std::string action, SetupReply done,
                                   int status, std::string body) {
  if (!session_ || phase_ != Phase::kSignedIn || session_->token != session) {
    std::move(done).Run("changed");
    return;
  }
  // The answer of a lookup that was sent before the move began, and any that comes now: the rules below host (TurnOn), retire an old Hub, or forget a pairing the account service
  // "no longer matches". While the Hub is moving the account row changes under them, and a pairing or Hub on this computer is exactly what the move is changing: they stand aside.
  if (HubMoveUnderWay()) {
    std::move(done).Run("moving");
    return;
  }
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  // A move to or from Crescent Cloud: only this computer's own pairing with Crescent Cloud goes on as it did.
  if (HostedMoveUnderWay() && !HostedSlot()) {
    std::move(done).Run("moving");
    return;
  }
  // A follow began writing while this answer was on its way (hosted_follow.h): what is saved beside the replica is half changed, and nothing is judged or opened from it.
  if (action != "signOut" && HostedFollow::Get()->Repair(session_->account_id)) {
    std::move(done).Run("busy");
    return;
  }
#endif
  confirmed_setup_relationship_.clear();
  auto row = ParseObject(body);
  const auto* role = row ? row->FindString("role") : nullptr;
  if (status != 200 || !role || !row->FindBool("initialized").has_value() ||
      !row->FindBool("ready").has_value()) {
    if (action == "release" && status != 401) {
      // A lost response may follow a successful delete. Reconcile against the
      // next authoritative lookup; never recreate a parked vault on retry.
      std::move(done).Run("releasePending");
      return;
    }
    // An email-and-password sign-in is not a computer's own session, and only that makes a Hub: the service refuses it 403 (computer_session_required, installation_required). That is
    // not "can't reach the account" and waiting cannot change it, and it says nothing new about the account, so what the lookup found stays (it may still go on with just this Mac).
    if (ComputerSessionAnswer(status, ErrorCode(body)) == "computerSession") {
      std::move(done).Run("computerSession");
      return;
    }
    if (status != 0 && status < 500) setup_owner_ = setup_unclaimed_ = setup_local_ = false;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
    if ((status == 0 || status >= 500) && action == "lookup" && SignedInProfilesShareOneAccount() &&
        !session_->relationship.empty()) {
      DriveReplica(session_->relationship, false, std::move(done));
      return;
    }
#endif
    if (status == 401) { Forget(); Notify(); }
    std::move(done).Run(status == 409 ? "conflict" : "unavailable");
    return;
  }
  // Before the answer is judged, what this Mac holds of its own is looked at (a Hub it hosted earlier), on the file runner.
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  file_runner_->PostTaskAndReplyWithResult(
      FROM_HERE, base::BindOnce(&DesktopSyncJoin::HasHostDataOnDisk),
      base::BindOnce(&CloudAccount::OnSetupAnswerChecked, weak_.GetWeakPtr(), std::move(session), std::move(action),
                     std::move(done), status, std::move(body)));
#else
  OnSetupAnswerChecked(std::move(session), std::move(action), std::move(done), status, std::move(body), false);
#endif
}

void CloudAccount::OnSetupAnswerChecked(std::string session, std::string action, SetupReply done,
                                        int status, std::string body, bool old_hub_on_disk) {
  if (!session_ || phase_ != Phase::kSignedIn || session_->token != session) {
    std::move(done).Run("changed");
    return;
  }
  if (HubMoveUnderWay()) {  // the move began while this disk look was under way
    std::move(done).Run("moving");
    return;
  }
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (action != "signOut" && HostedFollow::Get()->Repair(session_->account_id)) {  // (or the follow did)
    std::move(done).Run("busy");
    return;
  }
#endif
  old_hub_on_disk_ = old_hub_on_disk;
  confirmed_setup_relationship_.clear();
  auto row = ParseObject(body);
  const auto* role = row ? row->FindString("role") : nullptr;
  if (!role) {
    std::move(done).Run("unavailable");
    return;
  }
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (HostedMoveUnderWay()) {
    // A Cloud computer of this account stays one while the service says the library is there. Every other answer is about a placement the move is changing.
    const auto* hosting = row->FindString("hosting");
    if (!(hosting && *hosting == "cloud" && *role != "none" && HostedSlot())) {
      std::move(done).Run("moving");
      return;
    }
  }
#endif
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (const auto* hosting = row->FindString("hosting"); hosting && *hosting == "cloud" && *role != "none") {
    personal_hub_ = false;
    setup_owner_ = setup_unclaimed_ = setup_local_ = false;
    if (!SavedRelationship().empty() && !HostedSlot()) {
      // This Mac is paired with a Personal Hub and the account's library is now on Crescent Cloud: it follows (the pairing and its unsent changes are kept).
      HostedMoved(std::move(done));
      return;
    }
    if (!HostedAvailable()) {
      std::move(done).Run("managed");
      return;
    }
    RunHosted(base::BindOnce(&CloudAccount::LookupHosted, weak_.GetWeakPtr()), std::move(done));
    return;
  }
  // This is the account service's own answer. When it no longer matches the pairing THIS ACCOUNT saved on this Mac (the Hub was undone, or another one is registered), that pairing
  // can never sync again and would keep this Mac from hosting or from joining the new Hub (a claim is refused while it exists). Remove it, then judge the same answer again with
  // nothing stale left. A pairing of the registered Hub is never touched, and nothing is judged without an answer, while several Profiles are signed in, or without a saved
  // pairing. Each account has its own pairing (replica_slots.h): one another account saved (or one whose owner cannot be shown) is never judged by this account's answer, it stays
  // on disk untouched, so that signing back in to that account resumes it without pairing again.
  // The library of a pairing with Crescent Cloud is on a computer now: the pairing is not stale, and nothing is forgotten, claimed or paired over it.
  if (const auto* hosting = row->FindString("hosting"); hosting && hosted_follow::KeepsPairing(HostedSlot(), *role, *hosting)) {
    HostedMoved(std::move(done));
    return;
  }
  {
    const auto* registered_now = row->FindString("relationship");
    const std::string registered_text = registered_now ? *registered_now : std::string();
    registered_relationship_ = registered_text;
    auto* local = g_browser_process->local_state();
    SlotRef ref = OwnSlot();
    // A pairing saved before slots that this account's own answers show to be theirs moves into their slot (a record, not a folder move).
    if (ref.kind == SlotKind::kLegacyOwn || ref.kind == SlotKind::kLegacyAdoptable) {
      AdoptLegacy(local, ref.slot);
      ref = OwnSlot();
    }
    // The service names this Mac as this account's host: the Hub here is theirs.
    if (*role == "host" && !session_->account_id.empty() && local->GetString(kHubOwnerPref) != session_->account_id) {
      // A Hub that is on this computer and not yet theirs is looked into first: what its vault holds is what the account's devices would join.
      if (old_hub_on_disk_) {
        GiveHubHere(std::move(session), std::move(action), std::move(done), status, std::move(body));
        return;
      }
      local->SetString(kHubOwnerPref, session_->account_id);
      TakenIntoLibrary(profile_->GetPath().BaseName().AsUTF8Unsafe());  // (its Hub starts here, with this Profile: what it was signed in to before counts no more)
      HoldProfileForSync();
    }
    if (ReplicaIsStale(*role, registered_text, IsMine(ref.kind) ? ref.slot.relationship : std::string(), SignedInCount(), OwnerOfSlot(ref.kind))) {
      DesktopSyncJoin::Get()->ForgetAccountReplica(session_->account_id, base::BindOnce(
          [](base::WeakPtr<CloudAccount> self, std::string session, std::string action, SetupReply done,
             int status, std::string body, bool forgotten) {
            if (!self) return;
            if (!forgotten) {
              std::move(done).Run("unavailable");
              return;
            }
            self->setup_request_.clear();  // A link request made for the dead relationship.
            self->last_replica_pull_ = base::TimeTicks();
            self->OnSetupAnswerChecked(std::move(session), std::move(action), std::move(done), status, std::move(body),
                                       self->old_hub_on_disk_);
          },
          weak_.GetWeakPtr(), session, action, std::move(done), status, body));
      return;
    }
  }
  {
    const auto* placed = row->FindString("hosting");
    personal_hub_ = *role != "none" && placed && *placed == "personal";
  }
#endif
  setup_client_ = *role == "client";
  setup_unclaimed_ = *role == "none";
  if (!setup_unclaimed_) setup_local_ = false;
  const auto* registered = row->FindString("relationship");
  const bool pending_owner = *role == "host" && registered &&
      base::Uuid::ParseLowercase(*registered).is_valid() && row->FindBool("canRelease").value_or(false);
  auto* prefs = profile_->GetPrefs();
  const auto pending = prefs->GetString(kPendingHubReleasePref);
  // A lookup for a different signed-in account must not cancel the old
  // account's release intent. An unmatched UUID never blocks a new claim.
  if (!pending.empty() && (action == "release" ||
      (host_relationship_ == pending && (!pending_owner || pending != *registered)))) {
    prefs->ClearPref(kPendingHubReleasePref);
  }
  host_relationship_ = *role == "host" && registered ? *registered : "";
  releasable_relationship_ = pending_owner ? *registered : "";
  if (!session_->relationship.empty() && (!registered || *registered != session_->relationship ||
      *role != "client" || !row->FindString("hosting") || *row->FindString("hosting") != "personal")) {
    session_->relationship.clear();
    Store();
  }
  const auto* hosting = row->FindString("hosting");
  if (*role != "none" && (!hosting || *hosting != "personal")) {
    setup_owner_ = false;
    std::move(done).Run(hosting && *hosting == "cloud" ? "managed" : "unavailable");
    return;
  }
  setup_owner_ = *role == "host";
  setup_initialized_ = *row->FindBool("initialized");
  setup_ready_ = *row->FindBool("ready");
  if (*role == "none") {
#if BUILDFLAG(IS_WIN)
    hosted_elsewhere_.clear();  // (the account has no library any more: one may be made here)
#endif
    setup_request_.clear();
    last_replica_pull_ = {};
    std::move(done).Run("choose");
    return;
  }
  if (setup_owner_) {
    if (!pending.empty() && pending == releasable_relationship_) {
      std::move(done).Run("releasePending");
      return;
    }
    auto* hub = phone_sync::PhoneSync::Get();
    // "Use this Mac as my Hub" while this Mac still holds the Hub it hosted before: that same Hub is brought back for the account (its vault, phones and Recovery Kit are as they
    // were), not a new one, and the page says so.
    if (action == "claim") reused_old_hub_ = old_hub_on_disk_;
    // "Use this Mac as my Hub", "Start my Personal Hub" and the loader's Try again are the person's clicks: if the Keychain refused the browser, macOS is asked again for each (TurnOn).
    if (action == "claim" || action == "resumeHost") hub->TurnOn();
    // A finished Hub on this Mac that is not running (Crescent was reopened during onboarding, where no browser window starts it) starts by itself: nobody clicked, so it never asks the Keychain anew
    // (this look is repeated every few seconds).
    else if (ShouldResumeFinishedHub(hub->view().kind == phone_sync::View::Kind::kOff, setup_ready_, setup_initialized_,
                                     profile_->GetPrefs()->GetBoolean(kOnboardingCompletedPref)))
      hub->TurnOnQuietly();
    StartLinking();
    const auto state = hub->view();
    std::move(done).Run(state.kind == phone_sync::View::Kind::kError ? "hostError"
                        : state.kind == phone_sync::View::Kind::kOff ? "resumeHost"
                        : state.kind == phone_sync::View::Kind::kStarting ? "starting"
                        : !state.kit.empty() ? "recoveryKit"
                        : !state.recovery_kit_saved ? "hostError"
                        : !setup_ready_ ? "starting"
                        : setup_initialized_ ? "initialized" : "host");
    return;
  }
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  const auto* relationship = row->FindString("relationship");
  if (*role == "client" && relationship && SignedInProfilesShareOneAccount()) {
    if (!setup_ready_ && session_->relationship.empty() && SavedRelationship().empty()) {
      // Waiting for another Mac to confirm its kit creates no client role.
      setup_request_.clear();
      std::move(done).Run("waitingForKit");
      return;
    }
    // This Mac hosts ANOTHER account's Hub: this account cannot join beside it, and is never offered to retire it (it is not theirs).
    if (old_hub_on_disk_ && HubIsAnotherAccounts()) {
      setup_request_.clear();
      std::move(done).Run("conflict");
      return;
    }
    // This Mac has a Hub of its own from before and the account's Hub is elsewhere: joining needs the person's explicit choice to retire the old one first.
    if (MustRetireOldHubToJoin(old_hub_on_disk_, !SavedRelationship().empty(), false, HubIsAnotherAccounts())) {
      setup_request_.clear();
      std::move(done).Run("oldHub");
      return;
    }
    DriveReplica(*relationship, true, std::move(done));
    return;
  }
#endif
  std::move(done).Run("conflict");
}

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
// The Hub on this computer becomes the account's only when its vault holds nothing but that account's library and nobody's (synced_accounts.h: JudgeHubClaim). Otherwise it is
// moved aside whole, never deleted, and the account starts with an empty one; then the same answer is judged again. The order is hub_claim.h's: the Hub rests, is judged behind
// every write already queued for it, is assigned or set aside, and wakes.
void CloudAccount::GiveHubHere(std::string session, std::string action, SetupReply done, int status, std::string body) {
  const std::string account = session_->account_id;
  auto judge = HubJudgement(account, profile_->GetPath());
  auto* hub = phone_sync::PhoneSync::Get();  // (a singleton that is never destroyed)
  // (whose library each Profile holds must be known, and a Hub that is starting is moved by nothing: the setup loop asks again)
  if (!judge || hub->view().kind == phone_sync::View::Kind::kStarting) {
    std::move(done).Run("busy");
    return;
  }
  parking_host_ = true;  // (no other step of the setup until this one is through)
  hub_claim::Steps steps;
  steps.rest = base::BindOnce(&phone_sync::PhoneSync::RestForClaim, base::Unretained(hub));
  steps.judge = base::BindOnce(&phone_sync::PhoneSync::JudgeOnHubSequence, base::Unretained(hub), std::move(judge));
  steps.wanted = base::BindRepeating(
      [](base::WeakPtr<CloudAccount> self, std::string session) { return self && self->session_ && self->phase_ == Phase::kSignedIn && self->session_->token == session; },
      weak_.GetWeakPtr(), session);
  // (whose the Profiles are that only this vault synced goes into it before it is moved: a browser that quits right after still knows)
  steps.retire = base::BindOnce([](const mac_sync::HubClaim& claim, base::OnceCallback<void(bool)> moved) {
    phone_sync::PhoneSync::Get()->RetireHub(std::move(moved), mac_sync::HubSetAsideRecord(claim.own));
  });
  steps.retired = base::BindOnce([](const mac_sync::HubClaim& claim) {
    auto* local = g_browser_process->local_state();
    mac_sync::MacSync::Get()->WriteSyncedAccounts(claim.own, /*linked=*/false);
    local->ClearPref(kHubVpnPref);  // (the VPN address recorded for that Hub went with it)
    phone_sync::PhoneSync::Get()->CarryNoteToNextStart();  // where its files are, said on the new Hub's card
  });
  steps.assign = base::BindOnce([](std::string account) { g_browser_process->local_state()->SetString(kHubOwnerPref, account); }, account);
  hub_claim::Give(std::move(steps), base::BindOnce(
      [](base::WeakPtr<CloudAccount> self, std::string session, std::string action, SetupReply done, int status, std::string body, hub_claim::End end, mac_sync::HubClaim claim) {
        if (!self) return;
        self->parking_host_ = false;
        self->vault_not_moved_ = end == hub_claim::End::kNotMoved;
        if (end == hub_claim::End::kNotMoved) {
          std::move(done).Run("hostError");  // (nothing was given to anyone: the next look tries again)
          return;
        }
        if (end == hub_claim::End::kChanged) {
          std::move(done).Run("changed");
          return;
        }
        self->OnSetupAnswerChecked(std::move(session), std::move(action), std::move(done), status, std::move(body), !claim.set_aside);
      }, weak_.GetWeakPtr(), session, std::move(action), std::move(done), status, std::move(body)));
}
#endif

void CloudAccount::DriveReplica(const std::string& relationship, bool registry_online, SetupReply done) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  auto* client = DesktopSyncJoin::Get();
  if (!client->UseAccountRelationship(relationship, AccountId())) {
    std::move(done).Run("conflict");
    return;
  }
  setup_client_ = true;
  const auto replica = client->view();
  if (replica.busy) { std::move(done).Run("connecting"); return; }
  if (replica.phase == "hostData") {
    // A Hub of another account on this Mac is not this account's to retire.
    std::move(done).Run(HubIsAnotherAccounts() ? "conflict" : "oldHub");
    return;
  }
  if (replica.phase == "revoked") {
    // The Hub Mac removed this Mac. A Mac told so and signed in again joins again; one that has just learned it is signed out (CheckRemovedByHub says which, and nothing is asked of the person).
    switch (crescent::mac_sync::StepForRemovedMac(true, HasRevokedReplica(), SignedInSinceRemoval())) {
      case crescent::mac_sync::RemovedMacStep::kRejoin:
        OnboardingSetup("rejoin", std::move(done));
        return;
      case crescent::mac_sync::RemovedMacStep::kSignOutAndTell:
        CheckRemovedByHub();
        std::move(done).Run("loading");
        return;
      case crescent::mac_sync::RemovedMacStep::kNothing:
        break;
    }
  }
  if (replica.phase == "relationshipMismatch" ||
      replica.phase == "paused" || replica.phase == "revoked" || replica.phase == "blocked" ||
      replica.phase == "unavailable") {
    std::move(done).Run("conflict");
    return;
  }
  confirmed_setup_relationship_ = relationship;
  // (Two Profiles may be signed in to the account: one of them joins for this computer, and the others use the pairing it made.)
  if ((!registry_online || !IsAccountProfile()) && replica.vault.empty()) { std::move(done).Run("waiting"); return; }
  if (replica.phase == "pairing") {
    setup_request_.clear();  // its code has been used: the next attempt needs a new one
    if (replica.error == "INVITATION_ENDED") { std::move(done).Run("invitationEnded"); return; }
    client->CheckApproval();
    if (replica.error == "PAIRING_STATUS_UNAVAILABLE") {
      std::move(done).Run("hubOffline");
      return;
    }
  } else if (replica.phase == "bootstrap") {
    client->SyncNow();
    if (!replica.error.empty()) {
      std::move(done).Run("hubOffline");
      return;
    }
  } else if (replica.phase == "idle" && setup_ready_) {
    // Turned away on the Hub: nothing is asked again until the person here says so (AskHubAgain, Welcome's Ask again).
    if (setup_request_.empty() && (replica.error == "PAIRING_DENIED" || HubDenied())) {
      profile_->GetPrefs()->SetString(kHubDeniedPref, relationship);
      std::move(done).Run("hubDenied");
      return;
    }
    if (replica.error == "PAIRING_REQUEST_FAILED" || replica.error == "NO_PRIVATE_ROUTE") {
      RequestDesktopLink(session_->token, base::BindOnce(
          [](SetupReply done, std::string state) {
            std::move(done).Run(state == "connecting" ? "hubOffline" : std::move(state));
          }, std::move(done)));
      return;
    }
    RequestDesktopLink(session_->token, std::move(done));
    return;
  } else if (!replica.vault.empty() && replica.cursor >= 0) {
    if (registry_online && replica.last_pull_succeeded && session_->relationship != relationship) {
      session_->relationship = relationship;
      Store();
    }
    const auto now = base::TimeTicks::Now();
    if (last_replica_pull_.is_null() || now - last_replica_pull_ >= base::Minutes(1)) {
      last_replica_pull_ = now;
      client->SyncNow();
      std::move(done).Run("connecting");
      return;
    }
    std::move(done).Run(replica.last_pull_succeeded ? "connected" : "hubOffline");
    return;
  }
  std::move(done).Run(setup_ready_ ? "connecting" : "waiting");
  return;
#else
  std::move(done).Run("unavailable");
#endif
}

void CloudAccount::RequestDesktopLink(std::string session, SetupReply done) {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  // A computer the account service and the Hubs don't know by its kind asks for nothing (it is never passed off as another kind): its person brings the Hub's pairing code.
  if (!MayLinkThroughAccount()) {
    setup_request_.clear();
    std::move(done).Run("pairingCode");
    return;
  }
  const bool create = setup_request_.empty();
  const GURL url = create ? LinkEndpoint(origin_) : origin_.Resolve("/api/link/" + setup_request_);
  std::optional<std::string> body;
  if (create) body = R"({"name":"Crescent Browser on Mac","platform":"macos"})";
  SendTo(url, create ? "POST" : "GET", std::move(body), true, &setup_loader_,
         base::BindOnce([](base::WeakPtr<CloudAccount> self, std::string session, bool create,
                           SetupReply done, int status, std::string raw) {
           if (!self || !self->session_ || self->phase_ != Phase::kSignedIn ||
               self->session_->token != session) { std::move(done).Run("changed"); return; }
           if (!self->HasAccountReplica()) { std::move(done).Run("conflict"); return; }
           auto answer = ParseObject(raw);
           if (create && status == 201 && answer) {
             const auto* id = answer->FindString("id");
             if (id && IsLinkId(*id)) { self->setup_request_ = *id; std::move(done).Run("connecting"); return; }
           } else if (!create && status == 200 && answer) {
             const auto* code = answer->FindString("code");
             if (code && LinkCodeBody(*code)) DesktopSyncJoin::Get()->Pair(*code);
             std::move(done).Run("connecting");
             return;
           }
           if (status == 404) self->setup_request_.clear();
           std::move(done).Run(status == 404 ? "waiting" : "unavailable");
         }, weak_.GetWeakPtr(), std::move(session), create, std::move(done)));
#else
  std::move(done).Run("unavailable");
#endif
}

// ---- Linking a phone through the account (cloud_account_policy.h) ----

void CloudAccount::StartLinking() {
  if (link_enabled_) return;
  link_enabled_ = true;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  // Any pairing saved here (whichever account's): its account's session is read, so that its setup carries on.
  {
    const auto* local = g_browser_process->local_state();
    if (!local->GetDict(kAccountReplicasPref).empty() || !local->GetString(kAccountReplicaPref).empty()) Refresh();
  }
#endif
  phone_sync_subscription_ = phone_sync::PhoneSync::Get()->Subscribe(
      base::BindRepeating(&CloudAccount::UpdateLinking, base::Unretained(this)));
  // A new window of a Profile can change who links phones (the one that looks is picked among the Profiles that have a window), so every Profile looks again, not only this one.
  UpdateAllLinking();
}

void CloudAccount::UpdateLinking() {
  const bool sync_on = phone_sync::PhoneSync::Get()->view().kind == phone_sync::View::Kind::kOn;
  // Phone sync is on: the stored session is read (once) to know whether this Profile is signed in.
  if (sync_on && phase_ == Phase::kNotLoaded) {
    Refresh();
    return;
  }
  // A phone of this account is never linked to the Hub of another account that is on this Mac.
  // With several Profiles signed in to this account, one of them (LinksPhonesHere) looks for phones; the others stay quiet.
  const bool want = sync_on && phase_ == Phase::kSignedIn && session_.has_value() && !sign_out_failed_ && !HubIsAnotherAccounts() && LinksPhonesHere();
  if (want == linking_) return;
  linking_ = want;
  if (want) {
    link_started_ = base::TimeTicks::Now();
    ScheduleLinkPoll(base::Seconds(2));
  } else {
    link_timer_.Stop();
    link_loader_.reset();  // its callback never runs now: a code already handed out is ended below, not in OnLinkAnswered
    link_busy_ = false;
    EndOwnLinkCode();
  }
}

void CloudAccount::EndOwnLinkCode() {
  if (link_attempt_ == 0) return;
  phone_sync::PhoneSync::Get()->EndLinkCode(link_attempt_);
  link_attempt_ = 0;
}

void CloudAccount::ScheduleLinkPoll(base::TimeDelta delay) {
  link_timer_.Start(FROM_HERE, delay, base::BindOnce(&CloudAccount::LinkPoll, weak_.GetWeakPtr()));
}

void CloudAccount::LinkPoll() {
  if (!linking_ || link_busy_ || !session_) return;
  link_busy_ = true;
  SendTo(LinkEndpoint(origin_), "GET", std::nullopt, /*with_token=*/true, &link_loader_,
         base::BindOnce(&CloudAccount::OnLinkRequests, weak_.GetWeakPtr()));
}

void CloudAccount::OnLinkRequests(int status, std::string body) {
  if (!linking_) return;
  if (status == 401) {
    // The session ended: the check signs this Profile out, which stops linking.
    link_busy_ = false;
    CheckSession();
    LinkDone();
    return;
  }
  std::vector<LinkRequest> requests = ParseLinkRequests(status, body);
  if (requests.empty()) {
    LinkDone();
    return;
  }
  // One at a time: the Hub has one pairing code at a time. The rest are answered on the next looks.
  std::vector<base::FilePath> profiles;
  if (ProfileManager* manager = g_browser_process->profile_manager()) {
    for (const ProfileAttributesEntry* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributes()) {
      profiles.push_back(entry->GetPath());
    }
  }
  file_runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(
          [](std::vector<base::FilePath> profiles, std::vector<base::FilePath> in_memory, GURL origin) {
            // A Profile counts as signed in when its session file exists, or when it is loaded and signed in (its file may not be written yet).
            std::set<base::FilePath> signed_in(in_memory.begin(), in_memory.end());
            for (const base::FilePath& path : profiles) {
              if (HasSavedSession(SessionFilePath(path, origin))) signed_in.insert(path);
            }
            return std::vector<base::FilePath>(signed_in.begin(), signed_in.end());
          },
          std::move(profiles), SignedInPaths(/*include_signing_out=*/false), origin_),
      base::BindOnce(
          [](base::WeakPtr<CloudAccount> account, LinkRequest request, std::vector<base::FilePath> signed_in) {
            if (account) account->OnSignedInProfiles(std::move(request), std::move(signed_in));
          },
          weak_.GetWeakPtr(), requests.front()));
}

void CloudAccount::OnSignedInProfiles(LinkRequest request, std::vector<base::FilePath> signed_in) {
  if (!linking_ || !session_) return;
  // Profiles signed in to this account that are loaded here are known; any other Profile with a session is not (another account's, or not read yet).
  // A Profile that is closed (unloaded) is known too, by the account id recorded for its folder (kProfileAccountsPref): reading its session would need loading and decrypting it.
  std::vector<std::string> folders, same_folders;
  for (const base::FilePath& path : signed_in) folders.push_back(path.BaseName().AsUTF8Unsafe());
  for (const base::FilePath& path : SameAccountPaths()) same_folders.push_back(path.BaseName().AsUTF8Unsafe());
  base::DictValue recorded;
  if (auto* local = g_browser_process ? g_browser_process->local_state() : nullptr) recorded = local->GetDict(kProfileAccountsPref).Clone();
  const int known = CountSameAccountSessions(folders, same_folders, recorded, session_->account_id);
  if (!MayMintLinkCode(static_cast<int>(signed_in.size()), known, LinksPhonesHere())) {
    // Another Profile of this account took over linking while the Profiles were looked at: nothing to say, it answers. (Every Profile looks again at who links, so this one ends any code it made
    // and the one that now links answers the request on its next look.)
    if (static_cast<int>(signed_in.size()) <= known) {
      UpdateAllLinking();
      LinkDone();
      return;
    }
    const std::u16string why =
        u"A phone signed in to your Crescent account can’t join yet: another Profile here is signed in to Crescent Cloud, and Crescent can’t tell it is the same account. "
        u"Open that Profile, or sign out of Crescent Cloud in it (nothing is deleted), then try again on the phone.";
    if (message_ != why) {
      message_ = why;
      Notify();
    }
    LinkDone();
    return;
  }
  // Linking works: a refusal this Profile said earlier is over.
  if (!message_.empty() && message_.starts_with(u"A phone signed in to your Crescent account can’t join")) {
    message_.clear();
    Notify();
    if (!linking_ || !session_) return;
  }
  phone_sync::PhoneSync::Get()->MintLinkCode(
      request.name, base::BindOnce(&CloudAccount::OnLinkCode, weak_.GetWeakPtr(), request.id));
}

void CloudAccount::OnLinkCode(std::string id, uint64_t attempt, std::optional<std::string> pairing_url) {
  std::optional<std::string> body = pairing_url ? LinkCodeBody(*pairing_url) : std::nullopt;
  if (pairing_url) link_attempt_ = attempt;
  if (!linking_ || !session_ || !body) {
    EndOwnLinkCode();
    LinkDone();
    return;
  }
  SendTo(LinkEndpoint(origin_, id), "PUT", std::move(*body), /*with_token=*/true, &link_loader_,
         base::BindOnce(&CloudAccount::OnLinkAnswered, weak_.GetWeakPtr()));
}

void CloudAccount::OnLinkAnswered(int status, std::string body) {
  // Answered: the phone pairs within seconds, on the code that is now waiting for it. Otherwise (the request ended, or another of this
  // person's computers answered first) the code goes, so it never stands in the way of a code the person shows.
  if (status != 200) EndOwnLinkCode();
  LinkDone();
}

void CloudAccount::LinkDone() {
  link_busy_ = false;
  if (linking_) ScheduleLinkPoll(LinkPollDelay(base::TimeTicks::Now() - link_started_));
}

}  // namespace crescent::cloud
