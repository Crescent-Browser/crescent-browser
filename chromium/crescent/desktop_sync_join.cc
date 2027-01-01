// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/desktop_sync_join.h"

#include <utility>

#include "services/network/public/cpp/shared_url_loader_factory.h"

#include "base/command_line.h"
#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/path_service.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/stringprintf.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/values.h"
#include "base/uuid.h"
#include "components/prefs/pref_service.h"
#include "crescent/cloud_account.h"
#include "crescent/cloud_account_policy.h"
#include "crescent/hosted_follow_policy.h"
#include "crescent/keychain_retry.h"
#include "crescent/private_folder.h"
#include "crescent/replica_slots_prefs.h"
#include "crescent/workspace_prefs.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/lifetime/termination_notification.h"
#include "chrome/common/chrome_paths.h"
#include "components/os_crypt/async/browser/os_crypt_async.h"
#include "components/os_crypt/async/common/encryptor.h"

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
#include "crescent/mac_sync.h"
#include "crescent/mac_sync_policy.h"
#include "crescent/removal_ledger.h"
#include "crescent/sync_qa_run.h"
#include "crescent/sync_replica_service.h"
#include "crescent/vpn_route.h"
#include "crescent/wifi_info.h"
#endif

namespace crescent {
namespace {

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
#if BUILDFLAG(IS_WIN)
constexpr char kUnnamedDevice[] = "Crescent Browser on Windows";  // what the Hub calls a computer whose own name cannot be read
#else
constexpr char kUnnamedDevice[] = "Crescent Browser on Mac";
#endif
constexpr char kRoleMarker[] = "join-role";
constexpr char kEnabledMarker[] = "enabled";
constexpr char kDatabase[] = "replica.sqlite";
constexpr char kHostDirectory[] = "Crescent Sync";
constexpr char kNotReady[] = R"({"ok":false,"error":"NOT_READY"})";

base::FilePath UserDataDirectory() {
  base::FilePath path;
  base::PathService::Get(chrome::DIR_USER_DATA, &path);
  return path;
}

// A permission or I/O error is no proof that the path is absent.
bool ExistsOrCannotRead(const base::FilePath& path) {
  const base::File file(path, base::File::FLAG_OPEN | base::File::FLAG_READ);
  return file.IsValid() || file.error_details() != base::File::FILE_ERROR_NOT_FOUND;
}

bool HasHostData(const base::FilePath& user_data) {
  const auto host = user_data.AppendASCII(kHostDirectory);
  for (const char* file : {"enabled", "hub.sqlite", "device.sqlite"}) {
    if (ExistsOrCannotRead(host.AppendASCII(file))) return true;
  }
  return false;
}

std::string ReadField(const base::DictValue& status, const char* name) {
  const std::string* value = status.FindString(name);
  return value ? *value : std::string();
}

int64_t ReadCursor(const base::DictValue& status, const char* name) {
  int64_t result;
  return base::StringToInt64(ReadField(status, name), &result) ? result : -1;
}

// The next pairing's folder, made while the old one is set aside: on Windows closed to others at once (MakePrivateFolder); elsewhere the pairing closes it (CreateRoleMarker).
bool MakeNextFolder(const base::FilePath& dir) {
#if BUILDFLAG(IS_WIN)
  return MakePrivateFolder(dir);
#else
  return base::CreateDirectory(dir);
#endif
}

bool CreateRoleMarker(const base::FilePath& dir) {
  if (!MakePrivateFolder(dir)) {
    return false;
  }
  const auto marker = dir.AppendASCII(kRoleMarker);
  return ExistsOrCannotRead(marker) ||
         base::ImportantFileWriter::WriteFileAtomically(marker, "join\n", "CrescentJoinRole");
}
#endif

}  // namespace

bool DesktopSyncJoin::QaEnabled() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  return SyncQaRun("crescent-join-hub-qa") && !base::CommandLine::ForCurrentProcess()->GetSwitchValuePath("user-data-dir").empty();
#else
  return false;
#endif
}

bool DesktopSyncJoin::QaTestHub() const {
  return QaEnabled() && mac_sync::IsTestHub(view_.host, view_.test_hub);
}

bool DesktopSyncJoin::BlocksHosting() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  const base::FilePath user_data = UserDataDirectory();
  if (user_data.empty()) return false;
  // Any account's pairing: the legacy client folder and every slot's own.
  base::FileEnumerator folders(user_data, /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath client = folders.Next(); !client.empty(); client = folders.Next()) {
    if (!cloud::IsClientFolderName(client.BaseName().MaybeAsASCII())) continue;
    if (ExistsOrCannotRead(client.AppendASCII(kRoleMarker)) || ExistsOrCannotRead(client.AppendASCII(kDatabase))) return true;
  }
  return false;
#else
  return false;
#endif
}

bool DesktopSyncJoin::HasHostDataOnDisk() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  const base::FilePath user_data = UserDataDirectory();
  return !user_data.empty() && HasHostData(user_data);
#else
  return false;
#endif
}

bool DesktopSyncJoin::AnySyncOnDisk() {
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  if (HasHostDataOnDisk() || BlocksHosting()) return true;
  base::FileEnumerator folders(UserDataDirectory(), /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
  for (base::FilePath folder = folders.Next(); !folder.empty(); folder = folders.Next()) {
    const std::string name = folder.BaseName().MaybeAsASCII();
    if (name.starts_with(cloud::RetiredClientFolder("")) || (cloud::IsClientFolderName(name) && ExistsOrCannotRead(folder.AppendASCII(mac_sync::kRelinkFile)))) return true;
  }
  return folders.GetError() != base::File::FILE_OK;
#else
  return false;
#endif
}

DesktopSyncJoin* DesktopSyncJoin::Get() {
  static base::NoDestructor<DesktopSyncJoin> instance;
  return instance.get();
}

#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
DesktopSyncJoin::DesktopSyncJoin()
    : runner_(base::ThreadPool::CreateSequencedTaskRunner(
          {base::MayBlock(), base::WithBaseSyncPrimitives(), base::TaskPriority::USER_VISIBLE,
           base::TaskShutdownBehavior::BLOCK_SHUTDOWN})),
      worker_(nullptr, base::OnTaskRunnerDeleter(runner_)) {}
DesktopSyncJoin::~DesktopSyncJoin() = default;

base::CallbackListSubscription DesktopSyncJoin::Subscribe(base::RepeatingClosure callback) {
  return callbacks_.Add(std::move(callback));
}

bool DesktopSyncJoin::UseAccountRelationship(const std::string& relationship, const std::string& account_id,
    scoped_refptr<HostedNetwork> hosted) {
  if (!base::Uuid::ParseLowercase(relationship).is_valid() || shut_down_) return false;
  auto* prefs = g_browser_process->local_state();
  const std::string key = cloud::ReplicaSlotKey(account_id);
  // An id that names no folder cannot hold a pairing; nothing is opened for it.
  if (key.empty()) return false;
  // This account's pairing: its own slot, or the legacy one once this answer shows it is theirs (it then moves into their slot). The legacy pairing of another account, or of
  // nobody who can be named, is not this account's and is left alone: this account pairs under its own folder.
  const cloud::SlotRef ref = cloud::AccountSlot(prefs, account_id, relationship);
  std::string folder = cloud::ReplicaSlotFolder(key);
  std::string saved;
  if (cloud::IsMine(ref.kind)) {
    folder = ref.slot.folder;
    saved = ref.slot.relationship;
  }
  if (!saved.empty() && saved != relationship) return false;
  if (const auto slot = cloud::ReadSlot(prefs->GetDict(kAccountReplicasPref), key);
      slot && !hosted_follow::MayOpen(slot->follow, launched_ && slot_key_ == key && account_relationship_ == relationship)) return false;
  // Switching accounts: whatever another account's pairing was running is closed first (kept on disk), and this account's opens.
  if (launched_ && (slot_key_ != key || folder_ != folder)) CloseActive();
  if ((!account_relationship_.empty() && account_relationship_ != relationship &&
       (view_.busy || worker_ || view_.phase != "idle"))) return false;
  if (account_relationship_.empty() && saved.empty() && launched_ &&
      (view_.busy || !view_.vault.empty() || view_.phase == "pairing" || view_.phase == "paused"))
    return false;
  if (launched_ && !!hosted_ != !!hosted) return false;
  if (hosted && QaEnabled()) return false;
  if (ref.kind == cloud::SlotKind::kLegacyOwn || ref.kind == cloud::SlotKind::kLegacyAdoptable) cloud::AdoptLegacy(prefs, ref.slot);
  account_relationship_ = relationship;
  account_owner_ = account_id;
  hosted_ = std::move(hosted);
  *publish_held_ = false;  // (a signed-in Profile uses the pairing)
  view_.hosted = !!hosted_;
  slot_key_ = key;
  folder_ = folder;
  if (!launched_) {
    const auto slot = SavedSlot();
    view_.last_reached = base::Time::FromSecondsSinceUnixEpoch(slot ? slot->reached : 0);
  }
  StartIfEnabled();
  return true;
}

void DesktopSyncJoin::WarnBeforeFolderUse(const base::FilePath& folder) {
  if (before_folder_use_) runner_->PostTask(FROM_HERE, base::BindOnce(before_folder_use_, folder));
}

void DesktopSyncJoin::CloseActive() {
  // Whatever is running for this pairing ends, and nothing it still reports reaches the page. Nothing on disk changes.
  if (cancelled_) *cancelled_ = true;
  weak_.InvalidateWeakPtrs();
  signing_out_ = false;
  if (vpn_done_) std::move(vpn_done_).Run("UNAVAILABLE");
  if (find_done_) std::move(find_done_).Run("UNAVAILABLE");
  route_waiting_ = false;
  worker_.reset();  // Closes the store on its own sequence.
  cancelled_.reset();
  publish_held_ = std::make_shared<std::atomic<bool>>(false);
  on_terminating_ = {};
  view_ = View();
  vpn_clear_waiting_ = false;  // (it was for the pairing that closed)
  account_relationship_.clear();
  account_owner_.clear();
  hosted_.reset();
  if (hosted_done_) std::move(hosted_done_).Run(kNotReady);
  slot_key_.clear();
  folder_ = cloud::kLegacyClientFolder;
  launched_ = false;
  qa_pair_read_ = false;  // (the QA enrollment reads its pairing code again for the next pairing)
  callbacks_.Notify();
  // The closed pairing's late answers no longer reach this object, so the shutdown hook belongs to the next one that opens (StartIfEnabled); one is kept for the worker still closing.
  on_terminating_ = browser_shutdown::AddAppTerminatingCallback(
      base::BindOnce(&DesktopSyncJoin::Shutdown, weak_.GetWeakPtr()));
  // The loop's side of the same close, whichever path closed the pairing (a stale pairing forgotten by the account service included): the others' tabs it showed are gone, and a read it still
  // waits for is refused.
  mac_sync::MacSync::Get()->PairingClosed();
}

void DesktopSyncJoin::ReleaseAccount(const std::string& account_id) {
  if (!launched_ || QaEnabled()) return;
  const std::string key = cloud::ReplicaSlotKey(account_id);
  if (forgetting_) {
    // The account signs out while its removed pairing is being set aside (SetAsideRevoked has not run yet): the set-aside is given up, and the sign-out closes the pairing as usual
    // when the reply comes. Nothing is moved for an account that is no longer signed in.
    if (!key.empty() && key == slot_key_) abandon_set_aside_ = true;
    return;
  }
  if (key.empty() || key != slot_key_) return;
  if (signing_out_) return;  // (this computer's open tabs are being taken off the Hub; the pairing closes when that is done)
  signing_out_ = true;
  HoldPublishing(account_id, true);  // (a session that ended by itself comes straight here)
  // Signed out: this computer's open tabs are taken off the Hub first, on the replica's own sequence (the pairing is still open for it), and the pairing closes when that has answered or could not be asked.
  mac_sync::MacSync::Get()->ForgetBeforeSignOut(base::BindOnce(&DesktopSyncJoin::CloseForSignOut, weak_.GetWeakPtr(), key));
}

void DesktopSyncJoin::HoldPublishing(const std::string& account_id, bool held) {
  const std::string key = cloud::ReplicaSlotKey(account_id);
  if (QaEnabled() || key.empty() || key != slot_key_) return;
  *publish_held_ = held;
  if (held) mac_sync::MacSync::Get()->StopForSignOut();
}

void DesktopSyncJoin::CloseForFollow(const std::string& account_id) {
  if (launched_ && !forgetting_ && !signing_out_ && !slot_key_.empty() && cloud::ReplicaSlotKey(account_id) == slot_key_) CloseActive();
}

void DesktopSyncJoin::CloseForSignOut(const std::string& key) {
  signing_out_ = false;
  if (key.empty() || key != slot_key_) return;  // (the pairing it was for is no longer this one: signed in again, or it was closed meanwhile)
  CloseActive();
  // Signed out: this Mac does not sync (the loop needs a signed-in account and an open pairing), and nothing it remembered of the closed pairing (its links, answers, what it was about to send)
  // is still true of anything. The pairing and its links stay on disk, and signing in again reads them back.
  mac_sync::MacSync::Get()->PairingRetired();
}

std::optional<cloud::ReplicaSlot> DesktopSyncJoin::SavedSlot() const {
  if (slot_key_.empty()) return std::nullopt;
  return cloud::ReadSlot(g_browser_process->local_state()->GetDict(kAccountReplicasPref), slot_key_);
}

// This run's pairing is real (it paired, or holds the vault): it is written to the account's slot. Only a pairing for the account that is signed in is ever written.
void DesktopSyncJoin::RecordPairing() {
  if (slot_key_.empty() || account_relationship_.empty()) return;
  auto* prefs = g_browser_process->local_state();
  auto slot = SavedSlot().value_or(cloud::ReplicaSlot{.key = slot_key_, .folder = folder_});
  if (slot.relationship == account_relationship_ && slot.folder == folder_) return;
  slot.relationship = account_relationship_;
  slot.folder = folder_;
  cloud::SaveSlot(prefs, slot);
}

void DesktopSyncJoin::RecordHostedPull(bool caught_up) {
  if (!view_.hosted || shut_down_) return;
  const auto reach = caught_up ? View::Reach::kAnswering : View::Reach::kSilent;
  const bool changed = view_.reach != reach;
  view_.last_pull_succeeded = caught_up;
  view_.reach = reach;
  if (caught_up) RecordReached();
  if (changed) {
    // Posted: the caller is in the middle of a round.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce([](base::WeakPtr<DesktopSyncJoin> self) {
          if (self) self->callbacks_.Notify();
        }, weak_.GetWeakPtr()));
  }
}

GURL DesktopSyncJoin::hosted_origin() const {
  return hosted_ && view_.hosted ? hosted_->origin() : GURL();
}

// The Hub answered: when is kept (at most once a minute) so that "last reached" survives a restart.
void DesktopSyncJoin::RecordReached() {
  const double now = cloud::NowSeconds();
  view_.last_reached = base::Time::FromSecondsSinceUnixEpoch(now);
  auto slot = SavedSlot();
  if (!slot || slot->relationship != account_relationship_ || !cloud::ShouldWriteReached(slot->reached, now)) return;
  slot->reached = now;
  cloud::SaveSlot(g_browser_process->local_state(), *slot);
}

void DesktopSyncJoin::ForgetAccountReplica(const std::string& account_id, base::OnceCallback<void(bool)> done) {
  const auto user_data = UserDataDirectory();
  auto* prefs = g_browser_process->local_state();
  // Only this account's own pairing (its slot, or the legacy one recorded as its own) is ever forgotten here; another account's is never judged by this account's answer.
  const cloud::SlotRef ref = cloud::AccountSlot(prefs, account_id, "");
  // The isolated manual QA enrollment is its own surface; an account answer never resets it.
  if (QaEnabled() || forgetting_ || shut_down_ || user_data.empty() || cloud::CloudAccount::HostedMoveUnderWay() ||
      (ref.kind != cloud::SlotKind::kOwn && ref.kind != cloud::SlotKind::kLegacyOwn)) {
    std::move(done).Run(false);
    return;
  }
  forgetting_ = true;
  const std::string key = ref.slot.key;
  const std::string folder = ref.slot.folder;
  const std::string relationship = ref.slot.relationship;
  const bool legacy = ref.kind == cloud::SlotKind::kLegacyOwn;
  if (launched_ && (slot_key_ == key || folder_ == folder)) {
    // This pairing is the one open: whatever is running for it ends before its folder goes (CloseActive's store release runs on the same sequence as the deletion below).
    CloseActive();
  }
  WarnBeforeFolderUse(user_data.AppendASCII(folder));
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce([](base::FilePath client) { return base::DeletePathRecursively(client); },
                     user_data.AppendASCII(folder)),
      base::BindOnce([](base::WeakPtr<DesktopSyncJoin> self, base::OnceCallback<void(bool)> done, std::string key, std::string relationship, bool legacy, bool deleted) {
        if (!self) { std::move(done).Run(false); return; }
        self->forgetting_ = false;
        if (deleted) {
          auto* prefs = g_browser_process->local_state();
          if (!legacy) cloud::DropSavedSlot(prefs, key);
          // A legacy record that names the same Hub goes with it (a move into the slot that did not finish).
          if (legacy || cloud::ReadLegacy(prefs).relationship == relationship) cloud::ClearLegacy(prefs);
        }
        std::move(done).Run(deleted);
      }, weak_.GetWeakPtr(), std::move(done), key, relationship, legacy));
}

bool DesktopSyncJoin::IsRevokedFor(const std::string& account_id) const {
  const std::string key = cloud::ReplicaSlotKey(account_id);
  return launched_ && !key.empty() && key == slot_key_ && view_.phase == "revoked";
}

void DesktopSyncJoin::RetireRevokedAccountReplica(const std::string& account_id, base::OnceCallback<void(bool)> done) {
  const auto user_data = UserDataDirectory();
  auto* prefs = g_browser_process->local_state();
  // The manual QA enrollment (a test browser, no account) has no slot: its one pairing is the legacy folder, and only the real browser checks of the same move use it.
  const bool qa = QaEnabled();
  const cloud::SlotRef ref = qa ? cloud::SlotRef() : cloud::AccountSlot(prefs, account_id, "");
  const bool mine = qa ? (launched_ && view_.phase == "revoked") : (IsRevokedFor(account_id) && (ref.kind == cloud::SlotKind::kOwn || ref.kind == cloud::SlotKind::kLegacyOwn));
  if (forgetting_ || shut_down_ || user_data.empty() || view_.busy || !mine || cloud::CloudAccount::HostedMoveUnderWay()) {
    std::move(done).Run(false);
    return;
  }
  const std::string key = ref.slot.key;
  const std::string folder = qa ? folder_ : ref.slot.folder;
  const std::string relationship = ref.slot.relationship;
  const bool legacy = ref.kind == cloud::SlotKind::kLegacyOwn;
  // The new pairing's own client folder (where the account's next join looks), which is this one's name unless the pairing being set aside is a legacy one.
  const std::string next_folder = qa ? folder_ : cloud::ReplicaSlotFolder(cloud::ReplicaSlotKey(account_id));
  // First the links this pairing holds are read, before it is closed (owner decision 2026-12-06: a rejoin links its Profiles again by ID, never by name). Only pairs of a local folder and a Hub
  // Profile id are kept; nothing secret. If they cannot be read the set-aside goes on without them, as it did before: the person must always be able to join again.
  // (The singleton lives as long as the process, so the reply needs no weak pointer: one would be dropped if something else closes the pairing meanwhile, and `forgetting_` would stay set.)
  auto [first, second] = base::SplitOnceCallback(std::move(done));
  const bool queued = PostToReplica<std::string>(
      base::BindOnce([](SyncReplicaService* service, base::FilePath) { return service->Links(); }),
      base::BindOnce(&DesktopSyncJoin::SetAsideRevoked, base::Unretained(this), std::move(first), account_id, key, folder, next_folder, relationship, legacy));
  forgetting_ = true;  // (the loop that follows this pairing rests while its folder moves; PostToReplica refuses once it is set)
  if (!queued) SetAsideRevoked(std::move(second), account_id, key, folder, next_folder, relationship, legacy, std::string());
}

void DesktopSyncJoin::SetAsideRevoked(base::OnceCallback<void(bool)> done, std::string account_id, std::string key, std::string folder, std::string next_folder, std::string relationship,
                                      bool legacy, std::string links_answer) {
  // (a reply that comes back after the browser began to quit, or with nothing to answer to, only ends here)
  if (shut_down_) {
    forgetting_ = false;
    if (done) std::move(done).Run(false);
    return;
  }
  // The account signed out meanwhile (ReleaseAccount): its pairing is closed and kept, as any sign-out leaves it, and nothing is set aside.
  if (abandon_set_aside_) {
    abandon_set_aside_ = false;
    forgetting_ = false;
    CloseActive();
    mac_sync::MacSync::Get()->PairingRetired();
    if (done) std::move(done).Run(false);
    return;
  }
  // The old links, as the file the next join reads (mac_sync_policy.h: kRelinkFile): {"links":[{"folder","remote"}]}.
  std::string relink_text;
  if (const auto answer = base::JSONReader::ReadDict(links_answer, base::JSON_PARSE_RFC); answer && answer->FindBool("ok").value_or(false)) {
    base::ListValue pairs;
    if (const base::ListValue* list = answer->FindList("links")) {
      for (const base::Value& value : *list) {
        const base::DictValue* one = value.GetIfDict();
        const std::string* local = one ? one->FindString("local") : nullptr;
        const std::string* remote = one ? one->FindString("remote") : nullptr;
        if (local && remote && !local->empty() && !remote->empty()) pairs.Append(base::DictValue().Set("folder", *local).Set("remote", *remote));
      }
    }
    if (!pairs.empty()) relink_text = base::WriteJson(base::DictValue().Set("links", std::move(pairs))).value_or(std::string());
  }
  CloseActive();  // the store is released on the replica's own sequence, before the move below runs on it
  WarnBeforeFolderUse(UserDataDirectory().AppendASCII(folder));
  base::Time::Exploded now;
  base::Time::Now().UTCExplode(&now);
  const std::string stamp = base::StringPrintf("%04d%02d%02d-%02d%02d%02d", now.year, now.month, now.day_of_month, now.hour, now.minute, now.second);
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce([](base::FilePath root, std::string account_id, std::string folder, std::string next_folder, std::string stamp, std::string relink_text) {
        const base::FilePath from = root.AppendASCII(folder);
        if (!base::PathExists(from)) return true;  // nothing on disk to set aside
        base::FilePath to = root.AppendASCII(cloud::RetiredClientFolder(stamp));
        for (int n = 2; base::PathExists(to) && n < 100; ++n) to = root.AppendASCII(cloud::RetiredClientFolder(stamp) + "-" + base::NumberToString(n));
        // Whose it was and what it had linked go into it before it is moved, with the Profiles made for the library that were not linked yet: a browser that quits between
        // the move and the staging below still knows whose those Profiles are (synced_accounts.h).
        base::ListValue pairs;
        if (base::PathExists(to) || !mac_sync::SetAsideClient(from, to, account_id, relink_text, &pairs)) return false;
        // What the next pairing of this account finds in its own folder (the folder is made here and is not a pairing until it is paired): the marker that says the Hub's other Profiles were made for
        // this Mac at its first join, so that joining again does not make them a second time (MacSync: first-join.json), and the old Profile links, so that they are made again by ID.
        const base::FilePath next = root.AppendASCII(next_folder);
        const base::FilePath marker = to.AppendASCII("first-join.json");
        if (base::PathExists(marker) && MakeNextFolder(next)) base::CopyFile(marker, next.AppendASCII("first-join.json"));
        // The Profiles the person chose to keep on this Mac only (MacSync: kept-apart.json) stay kept apart: joining again does not ask about them a second time.
        const base::FilePath kept_apart = to.AppendASCII("kept-apart.json");
        if (base::PathExists(kept_apart) && MakeNextFolder(next)) base::CopyFile(kept_apart, next.AppendASCII("kept-apart.json"));
        // What has come of the deletions made here (removals.json) goes too: a Profile that was closed all the while still has the markers of the ones that are done, and those must not count again.
        const base::FilePath removals = to.AppendASCII(kRemovalsFile);
        if (base::PathExists(removals) && MakeNextFolder(next)) base::CopyFile(removals, next.AppendASCII(kRemovalsFile));
        if (!pairs.empty() && MakeNextFolder(next)) {
          const std::string text = base::WriteJson(base::DictValue().Set("links", std::move(pairs))).value_or(std::string());
          if (!text.empty()) base::ImportantFileWriter::WriteFileAtomically(next.AppendASCII(mac_sync::kRelinkFile), text, "CrescentRelinkProfiles");
        }
        return true;
      }, UserDataDirectory(), std::move(account_id), std::move(folder), std::move(next_folder), std::move(stamp), std::move(relink_text)),
      base::BindOnce([](base::WeakPtr<DesktopSyncJoin> self, base::OnceCallback<void(bool)> done, std::string key, std::string relationship, bool legacy, bool moved) {
        if (!self) { if (done) std::move(done).Run(false); return; }
        self->forgetting_ = false;
        if (moved) {
          auto* prefs = g_browser_process->local_state();
          if (!legacy && !key.empty()) cloud::DropSavedSlot(prefs, key);
          if (legacy || (!relationship.empty() && cloud::ReadLegacy(prefs).relationship == relationship)) cloud::ClearLegacy(prefs);
          mac_sync::MacSync::Get()->PairingRetired();
        }
        if (done) std::move(done).Run(moved);
      }, weak_.GetWeakPtr(), std::move(done), std::move(key), std::move(relationship), legacy));
}

void DesktopSyncJoin::RetireForPromotion(const std::string& account_id, const std::string& stamp, base::OnceCallback<void(bool)> done) {
  const auto user_data = UserDataDirectory();
  auto* prefs = g_browser_process->local_state();
  const std::string key = cloud::ReplicaSlotKey(account_id);
  if (forgetting_ || shut_down_ || user_data.empty() || key.empty() || stamp.empty()) {
    std::move(done).Run(false);
    return;
  }
  // The folder is the slot's own, or the legacy one when the legacy pairing is this account's. A slot that is already gone (an earlier run of this step) names the folder the slot would have had.
  const cloud::SlotRef ref = cloud::AccountSlot(prefs, account_id, "");
  const bool legacy = ref.kind == cloud::SlotKind::kLegacyOwn;
  const std::string relationship = cloud::IsMine(ref.kind) ? ref.slot.relationship : std::string();
  const std::string folder = cloud::IsMine(ref.kind) ? ref.slot.folder : cloud::ReplicaSlotFolder(key);
  forgetting_ = true;  // (the loop that follows this pairing rests while its folder moves; PostToReplica refuses once it is set)
  if (launched_ && (slot_key_ == key || folder_ == folder)) CloseActive();  // the store is released on the replica's own sequence, before the move below runs on it
  WarnBeforeFolderUse(user_data.AppendASCII(folder));
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce([](base::FilePath root, std::string folder, std::string stamp) {
        const base::FilePath from = root.AppendASCII(folder);
        if (!base::PathExists(from)) return true;  // already set aside by an earlier run
        const base::FilePath to = root.AppendASCII(cloud::RetiredClientFolder(stamp));
        if (base::PathExists(to) || base::IsLink(from)) return false;  // a name that exists is never written over
        return RenameFolder(from, to);
      }, user_data, folder, stamp),
      base::BindOnce([](base::WeakPtr<DesktopSyncJoin> self, base::OnceCallback<void(bool)> done, std::string key, std::string relationship, bool legacy, bool moved) {
        if (!self) { std::move(done).Run(false); return; }
        self->forgetting_ = false;
        if (moved) {
          auto* prefs = g_browser_process->local_state();
          if (!legacy && !key.empty()) cloud::DropSavedSlot(prefs, key);
          if (legacy || (!relationship.empty() && cloud::ReadLegacy(prefs).relationship == relationship)) cloud::ClearLegacy(prefs);
          mac_sync::MacSync::Get()->PairingRetired();
        }
        std::move(done).Run(moved);
      }, weak_.GetWeakPtr(), std::move(done), key, relationship, legacy));
}

void DesktopSyncJoin::ReadSavedLinks(std::vector<std::string> folders, base::OnceCallback<void(std::map<std::string, std::optional<std::vector<std::string>>>)> done) {
  keychain_retry::GetEncryptor(g_browser_process->os_crypt_async(), keychain_retry::Ask::kQuietly,
                               base::BindOnce(&DesktopSyncJoin::ReadSavedLinksWith, base::Unretained(this), std::move(folders), std::move(done)));  // (never destroyed)
}

void DesktopSyncJoin::ReadSavedLinksWith(std::vector<std::string> folders, base::OnceCallback<void(std::map<std::string, std::optional<std::vector<std::string>>>)> done,
                                         scoped_refptr<os_crypt_async::Encryptor> encryptor) {
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce([](SyncReplicaService* open, base::FilePath open_folder, base::FilePath root, std::vector<std::string> folders, scoped_refptr<os_crypt_async::Encryptor> encryptor) {
        std::map<std::string, std::optional<std::vector<std::string>>> out;
        for (const std::string& folder : folders) {
          const base::FilePath dir = root.AppendASCII(folder);
          if (open && dir == open_folder) {
            const auto answer = base::JSONReader::ReadDict(open->Links(), base::JSON_PARSE_RFC);
            const base::ListValue* links = answer && answer->FindBool("ok").value_or(false) ? answer->FindList("links") : nullptr;
            if (links) {
              std::vector<std::string>& named = out[folder].emplace();
              for (const base::Value& link : *links) {
                if (const base::DictValue* one = link.GetIfDict()) {
                  if (const std::string* local = one->FindString("local")) named.push_back(*local);
                }
              }
              continue;
            }  // (not opened yet: its store is free to read)
          }
          out[folder] = SavedLinkFoldersAt(dir, encryptor);
        }
        return out;
      }, worker_ && !shut_down_ ? worker_.get() : nullptr, ClientDirectory(), UserDataDirectory(), std::move(folders), std::move(encryptor)),
      std::move(done));
}

base::FilePath DesktopSyncJoin::ClientDirectory() const {
  return UserDataDirectory().AppendASCII(folder_);
}

void DesktopSyncJoin::StartIfEnabled() {
  if ((!QaEnabled() && account_relationship_.empty()) || launched_ || shut_down_) return;
  launched_ = true;
  on_terminating_ = browser_shutdown::AddAppTerminatingCallback(
      base::BindOnce(&DesktopSyncJoin::Shutdown, weak_.GetWeakPtr()));
  if (QaEnabled() && base::CommandLine::ForCurrentProcess()->HasSwitch("crescent-join-hub-qa-pair")) {
    qa_pair_timer_.Start(FROM_HERE, base::Seconds(2), base::BindRepeating(&DesktopSyncJoin::QaPairStep, base::Unretained(this)));
  }
  mac_sync::MacSync::Get()->Start();  // the loop that brings the Hub's library into this Mac's Profiles and sends this Mac's back (it rests until this pairing has joined)
  view_.busy = true;
  const auto user_data = UserDataDirectory();
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce([](base::FilePath root, std::string relationship, std::string folder) -> std::string {
        if (root.empty()) return "unavailable";
        if (HasHostData(root)) return "hostData";
        const auto client = root.AppendASCII(folder);
        if (!relationship.empty()) {
          const auto binding = client.AppendASCII("account");
          if (ExistsOrCannotRead(binding)) {
            std::string saved;
            if (!base::ReadFileToStringWithMaxSize(binding, &saved, 64) || saved != relationship)
              return "relationshipMismatch";
          } else if (ExistsOrCannotRead(client.AppendASCII(kRoleMarker)) ||
                     ExistsOrCannotRead(client.AppendASCII(kDatabase))) {
            return "relationshipMismatch";
          }
        }
        if (ExistsOrCannotRead(client.AppendASCII(kEnabledMarker))) return "resume";
        if (ExistsOrCannotRead(client.AppendASCII(kRoleMarker))) return "paused";
        return "idle";
      }, user_data, account_relationship_, folder_),
      base::BindOnce([](base::WeakPtr<DesktopSyncJoin> self, std::string phase) {
        if (!self) return;
        self->view_.busy = false;
        if (phase == "resume") {
          self->Act(Request{.action = Action::kOpen});
          return;
        }
        self->view_.phase = std::move(phase);
        self->callbacks_.Notify();
      }, weak_.GetWeakPtr()));
}

void DesktopSyncJoin::QaPairStep() {
  if (view_.busy || shut_down_ || !launched_) return;
  if (view_.phase == "pairing") {
    CheckApproval();
  } else if (view_.phase == "bootstrap") {
    SyncNow();
  } else if (view_.phase == "idle" && !qa_pair_read_) {
    qa_pair_read_ = true;
    const base::FilePath file = SyncQaFile("crescent-join-hub-qa-pair", "join-code.txt");
    runner_->PostTaskAndReplyWithResult(
        FROM_HERE,
        base::BindOnce([](base::FilePath file) {
          std::string text;
          if (!base::ReadFileToStringWithMaxSize(file, &text, 4096)) return std::string();
          base::TrimWhitespaceASCII(text, base::TRIM_ALL, &text);
          return text;
        }, file),
        base::BindOnce([](base::WeakPtr<DesktopSyncJoin> self, std::string code) {
          if (!self) return;
          if (code.empty()) {
            self->qa_pair_read_ = false;  // the file is not there yet: look again
            return;
          }
          self->Pair(std::move(code));
        }, weak_.GetWeakPtr()));
  }
}

void DesktopSyncJoin::Pair(std::string code) {
  if (code.empty() || code.size() > 4096) return;
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
  // The Hub Mac's device list names this computer as the person does ("MacBook Pro"), so that removing the right one is not a guess.
  std::string name = mac_sync::HubMacName(ComputerName());
  Act(Request{.action = Action::kPair, .code = std::move(code), .device_name = std::move(name), .ask = keychain_retry::Ask::kAgain});
#else
  Act(Request{.action = Action::kPair, .code = std::move(code), .ask = keychain_retry::Ask::kAgain});
#endif
}

void DesktopSyncJoin::HostedAction(std::string action, std::string arguments,
                                  base::OnceCallback<void(std::string)> done) {
  if (!hosted_ || hosted_done_ || !launched_ || shut_down_ || view_.busy ||
      view_.phase == "hostData" || view_.phase == "relationshipMismatch" ||
      view_.phase == "unavailable") {
    std::move(done).Run(kNotReady);
    return;
  }
  hosted_done_ = std::move(done);
  Act(Request{.action = Action::kHosted, .hosted_action = std::move(action),
              .hosted_arguments = std::move(arguments)});
}

void DesktopSyncJoin::CheckApproval() { Act(Request{.action = Action::kApproval}); }
void DesktopSyncJoin::CancelPairing() { Act(Request{.action = Action::kCancelPairing}); }
void DesktopSyncJoin::SyncNow() { Act(Request{.action = Action::kSync}); }
void DesktopSyncJoin::VerifyRoute(std::string endpoint) {
  if ((!QaEnabled() && account_relationship_.empty()) || shut_down_) return;
  base::TrimWhitespaceASCII(endpoint, base::TRIM_ALL, &endpoint);
  const size_t colon = endpoint.find(':');
  int port = 0;
  if (endpoint.size() > 21 || colon == std::string::npos || colon == 0 ||
      !base::StringToInt(endpoint.substr(colon + 1), &port) || port < 1 || port > 65535) {
    view_.route_error = view_.error = "NO_PRIVATE_ROUTE";
    callbacks_.Notify();
    return;
  }
  // Another action is running (the once-a-minute pull against a Hub that does not answer holds this for several seconds): the address waits for it, it is not dropped (issue #377: the typed address
  // never switched the route while the Mac kept trying the old one).
  if (view_.busy) {
    route_waiting_ = true;
    route_waiting_host_ = endpoint.substr(0, colon);
    route_waiting_port_ = port;
    view_.route_error.clear();
    return;
  }
  Act(Request{.action = Action::kRoute, .host = endpoint.substr(0, colon), .port = port, .ask = keychain_retry::Ask::kAgain});
}
void DesktopSyncJoin::RunWaitingRoute() {
  if (!route_waiting_ || view_.busy) return;
  route_waiting_ = false;
  Act(Request{.action = Action::kRoute, .host = std::move(route_waiting_host_), .port = route_waiting_port_, .ask = keychain_retry::Ask::kAgain});
  route_waiting_host_.clear();
}
void DesktopSyncJoin::AdoptRoute(std::string host, int port, uint32_t interface_index, std::function<bool(const std::function<void()>&)> guard, base::OnceCallback<void(std::string)> done) {
  if ((!QaEnabled() && account_relationship_.empty()) || shut_down_ || !launched_ || forgetting_ || view_.vault.empty() || view_.phase == "pairing" || view_.phase == "revoked" ||
      view_.phase == "paused" || view_.phase == "hostData" || view_.phase == "relationshipMismatch" || view_.phase == "unavailable") {
    std::move(done).Run("UNAVAILABLE");
    return;
  }
  if (view_.busy || find_done_) {
    std::move(done).Run("BUSY");
    return;
  }
  find_done_ = std::move(done);
  Request request{.action = Action::kFind, .host = std::move(host), .port = port};
  request.interface_index = interface_index;
  request.guard = std::move(guard);
  Act(std::move(request));
  // Act() refused (another action began in between): nobody is waiting for a result that will not come.
  if (!view_.busy && find_done_) std::move(find_done_).Run("BUSY");
}
void DesktopSyncJoin::VerifyVpn(std::string host, int port, base::OnceCallback<void(std::string)> done) {
  if ((!QaEnabled() && account_relationship_.empty()) || shut_down_ || !launched_ || view_.vault.empty() || view_.phase == "pairing") {
    std::move(done).Run("UNAVAILABLE");
    return;
  }
  if (view_.busy || vpn_done_) {
    std::move(done).Run("BUSY");
    return;
  }
  vpn_done_ = std::move(done);
  Act(Request{.action = Action::kVpn, .host = std::move(host), .port = port});
  // Act() refused (another action began in between): nobody is waiting for a result that will not come.
  if (!view_.busy && vpn_done_) std::move(vpn_done_).Run("BUSY");
}
void DesktopSyncJoin::ClearVpn() {
  // Never dropped: asked for while another action runs (most often the very verification it undoes, hub_routes.h: TurnOff), it runs as soon as that action's answer is in
  // (RunWaitingClear; vpn_route.h: ClearNow, ClearDue).
  if (vpn::ClearNow(view_.busy, &vpn_clear_waiting_)) Act(Request{.action = Action::kVpnClear});
}
void DesktopSyncJoin::RunWaitingClear() {
  if (vpn::ClearDue(view_.busy, &vpn_clear_waiting_)) Act(Request{.action = Action::kVpnClear});
}
void DesktopSyncJoin::Resume() { Act(Request{.action = Action::kOpen, .ask = keychain_retry::Ask::kAgain}); }

void DesktopSyncJoin::BindQaProfile(std::string local_profile, std::string remote_profile) {
  Act(Request{.action = Action::kBind, .local_profile = std::move(local_profile),
              .remote_id = std::move(remote_profile)});
}

void DesktopSyncJoin::ConfirmQaProjection(std::string local_profile, int64_t cursor) {
  Act(Request{.action = Action::kConfirm, .local_profile = std::move(local_profile),
              .cursor = cursor});
}

void DesktopSyncJoin::CaptureQaPin(std::string local_profile, std::string event_id) {
  if (!QaTestHub()) return;
  Act(Request{.action = Action::kCapture, .local_profile = std::move(local_profile),
              .event_id = std::move(event_id)});
}

void DesktopSyncJoin::Act(Request request) {
  if ((!QaEnabled() && account_relationship_.empty()) || !launched_ || shut_down_ || view_.busy ||
      view_.phase == "hostData" || view_.phase == "relationshipMismatch" || view_.phase == "unavailable") return;
  view_.busy = true;
  if (request.action == Action::kRoute) view_.route_error.clear();
  if (request.action == Action::kFind) {
    error_before_find_ = view_.error;  // (a stranger's address is no sync error: what was said stays)
  } else {
    view_.error.clear();
  }
  callbacks_.Notify();
  if (worker_ && worker_can_seal_) {
    OnEncryptor(std::move(request), nullptr);
    return;
  }
  // No worker yet, or one made when the Keychain had refused: an Encryptor is asked for (again, if a person asked for this step), and a worker made without a key is made again with one that has it.
  const keychain_retry::Ask ask = request.ask;
  keychain_retry::GetEncryptor(g_browser_process->os_crypt_async(), ask,
                               base::BindOnce(&DesktopSyncJoin::OnEncryptor, weak_.GetWeakPtr(), std::move(request)));
}

void DesktopSyncJoin::OnEncryptor(Request request,
                                 scoped_refptr<os_crypt_async::Encryptor> encryptor) {
  const auto root = UserDataDirectory();
  if (root.empty() || (!worker_ && !encryptor)) {
    OnResult(request.action, kNotReady, kNotReady);
    return;
  }
  const auto dir = root.AppendASCII(folder_);
  // A worker made while the Keychain had refused cannot seal or open anything sealed: once an Encryptor with a key is there (the person allowed it since), it is replaced. Nothing runs on it now
  // (view_.busy is ours), and its store is closed on the runner before the new one opens.
  const bool better = worker_ && encryptor && !worker_can_seal_ && keychain_retry::CanSeal(encryptor.get());
  if (!worker_ || better) {
    if (better) {
      if (cancelled_) *cancelled_ = true;
      worker_.reset();
    }
    cancelled_ = std::make_shared<std::atomic<bool>>(false);
    WarnBeforeFolderUse(dir);
    worker_can_seal_ = keychain_retry::CanSeal(encryptor.get());
    const bool loopback_hub = QaEnabled() || SyncQaLoopbackMove();  // (a test run's Hub listens on its own computer only (phone_sync.cc), and is led here when that is another one: tools/sync-qa-other-computer.mjs)
    worker_.reset(new SyncReplicaService(dir, std::move(encryptor), cancelled_, hosted_, loopback_hub, publish_held_, /*ask_test_hub=*/QaEnabled()));
  }
  const Action action = request.action;
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce([](SyncReplicaService* service, base::FilePath root, Request request,
                       std::shared_ptr<std::atomic<bool>> cancelled, std::string relationship, std::string folder) {
        const auto dir = root.AppendASCII(folder);
        using Result = std::pair<std::string, std::string>;
        if (*cancelled) return Result{kNotReady, kNotReady};
        if (HasHostData(root)) {
          return Result{R"({"error":"EXISTING_HOST"})", kNotReady};
        }
        if (!relationship.empty()) {
          const auto binding = dir.AppendASCII("account");
          std::string saved;
          if (ExistsOrCannotRead(binding)) {
            if (!base::ReadFileToStringWithMaxSize(binding, &saved, 64) || saved != relationship)
              return Result{R"({"error":"RELATIONSHIP_MISMATCH"})", kNotReady};
          } else if (ExistsOrCannotRead(dir.AppendASCII(kDatabase)) ||
                     ExistsOrCannotRead(dir.AppendASCII(kRoleMarker)) ||
                     !MakePrivateFolder(dir, /*mode_required=*/false) ||  // (CreateRoleMarker, below, insists)
                     !base::ImportantFileWriter::WriteFileAtomically(binding, relationship)) {
            return Result{R"({"error":"RELATIONSHIP_MISMATCH"})", kNotReady};
          }
        }
        if (!CreateRoleMarker(dir) ||
            !base::ImportantFileWriter::WriteFileAtomically(
                dir.AppendASCII(kEnabledMarker), "enabled\n", "CrescentJoinEnabled")) {
          return Result{R"({"error":"STORE_UNAVAILABLE"})", kNotReady};
        }
        std::string outcome = service->Open();
        auto opened = base::JSONReader::ReadDict(outcome, base::JSON_PARSE_RFC);
        if (!opened || !opened->FindBool("ok").value_or(false)) return Result{outcome, outcome};
        switch (request.action) {
          case Action::kOpen:
            break;
          case Action::kPair:
            outcome = service->Pair(request.code, request.device_name.empty() ? std::string(kUnnamedDevice) : request.device_name);
            break;
          case Action::kHosted:
            outcome = service->Hosted(request.hosted_action, request.hosted_arguments);
            break;
          case Action::kApproval:
            outcome = service->CheckApproval();
            break;
          case Action::kCancelPairing:
            outcome = service->CancelPairing(!relationship.empty());
            break;
          case Action::kSync:
            outcome = service->Sync();
            break;
          case Action::kRoute:
            outcome = service->VerifyRoute(request.host, request.port);
            break;
          case Action::kFind:
            outcome = service->AdoptRoute(request.host, request.port, request.interface_index, request.guard);
            break;
          case Action::kVpn:
            outcome = service->VerifyVpnRoute(request.host, request.port);
            break;
          case Action::kVpnClear:
            outcome = service->ClearVpnRoute();
            break;
          case Action::kBind:
            outcome = service->BindQaProfile(request.local_profile, request.remote_id);
            break;
          case Action::kConfirm:
            outcome = service->ConfirmQaProjection(request.local_profile, request.cursor);
            break;
          case Action::kCapture:
            outcome = service->CaptureQaPin(request.local_profile, request.event_id);
            break;
        }
        return Result{std::move(outcome), service->Status()};
      }, worker_.get(), root, std::move(request), cancelled_, account_relationship_, folder_),
      base::BindOnce([](base::WeakPtr<DesktopSyncJoin> self, Action action, std::pair<std::string, std::string> answer) {
        if (self) self->OnResult(action, std::move(answer.first), std::move(answer.second));
      }, weak_.GetWeakPtr(), action));
}

void DesktopSyncJoin::OnResult(Action action, std::string result, std::string status) {
  const auto outcome = base::JSONReader::ReadDict(result, base::JSON_PARSE_RFC);
  const auto replica = base::JSONReader::ReadDict(status, base::JSON_PARSE_RFC);
  view_.busy = false;
  view_.error = outcome ? ReadField(*outcome, "error") : "INTERNAL";
  if (action == Action::kSync || action == Action::kApproval) {
    view_.last_pull_succeeded = outcome && outcome->FindBool("ok").value_or(false) &&
        (outcome->FindBool("complete").value_or(false) || outcome->FindBool("synced").value_or(false));
    // What the Hub is doing NOW: it answered, or this pull did not get an answer. A pull that never reached the Hub for a reason of this Mac's own (the store, a host's files,
    // another pairing) says nothing about the Hub, so what was known stays.
    const bool of_this_mac = view_.error == "NOT_READY" || view_.error == "STORE_UNAVAILABLE" || view_.error == "EXISTING_HOST" || view_.error == "RELATIONSHIP_MISMATCH";
    if (view_.last_pull_succeeded) {
      view_.reach = View::Reach::kAnswering;
      RecordReached();
    } else if (!of_this_mac) {
      view_.reach = View::Reach::kSilent;
    }
  }
  if (action == Action::kRoute) {
    view_.route_error = view_.error;
    if (!outcome || !outcome->FindBool("ok").value_or(false)) {
      if (view_.route_error.empty()) view_.route_error = "ROUTE_UNVERIFIED";
    }
  }
  if (replica && replica->FindBool("ok").value_or(false)) {
    view_.phase = ReadField(*replica, "phase");
    view_.vault = ReadField(*replica, "vault");
    view_.host = ReadField(*replica, "host");
    view_.bonjour_hint = ReadField(*replica, "bonjourHint");
    view_.hub_device = ReadField(*replica, "hubDevice");
    view_.hub_public_key = ReadField(*replica, "hubPublicKey");
    view_.port = replica->FindInt("port").value_or(0);
    view_.route_verified = replica->FindBool("routeVerified").value_or(false);
    view_.test_hub = replica->FindBool("testHub").value_or(false);
    view_.hosted_founder = replica->FindBool("hostedFounder").value_or(false);
    view_.hosted_kit_waiting = replica->FindBool("hostedKitWaiting").value_or(false);
    view_.hosted_stopped = ReadField(*replica, "stopped");
    view_.vpn_verified = replica->FindBool("vpnVerified").value_or(false);
    view_.vpn_host = ReadField(*replica, "vpnHost");
    view_.vpn_port = replica->FindInt("vpnPort").value_or(0);
    view_.hub_vpn_present = false;
    view_.hub_vpn_provider.clear();
    view_.hub_vpn_host.clear();
    if (const auto* record = replica->FindDict("hubVpn")) {
      view_.hub_vpn_present = record->FindBool("present").value_or(false);
      if (view_.hub_vpn_present) {
        view_.hub_vpn_provider = ReadField(*record, "provider");
        view_.hub_vpn_host = ReadField(*record, "host");
      }
    }
    // A route the person turned off here (hub_routes.h: declined) that is still verified, because its clear was lost with a quit or could not run: it is cleared now. (Not after a
    // clear's own answer: a clear that failed is not repeated in a loop.)
    if (action != Action::kVpnClear && view_.vpn_verified && !view_.vault.empty() &&
        g_browser_process->local_state()->GetString(kHubVpnDeclinedPref) == view_.vault) {
      vpn_clear_waiting_ = true;
    }
    view_.check_number = ReadField(*replica, "checkNumber");
    view_.pending = replica->FindInt("pending").value_or(0);
    view_.local_profile = ReadField(*replica, "localProfile");
    view_.remote_profile = ReadField(*replica, "remoteProfile");
    view_.captured_pin = ReadField(*replica, "captureId");
    view_.capture_state = ReadField(*replica, "captureState");
    view_.cursor = ReadCursor(*replica, "cursorText");
    view_.applied_cursor = ReadCursor(*replica, "appliedCursorText");
    view_.profiles_truncated = replica->FindBool("profilesTruncated").value_or(false);
    view_.nodes_truncated = replica->FindBool("nodesTruncated").value_or(false);
    view_.profiles.clear();
    if (const auto* profiles = replica->FindList("profiles")) {
      for (const base::Value& entry : *profiles) {
        if (const auto* profile = entry.GetIfDict()) {
          view_.profiles.push_back({ReadField(*profile, "id"), ReadField(*profile, "name")});
        }
      }
    }
    view_.nodes.clear();
    if (const auto* nodes = replica->FindList("nodes")) {
      for (const base::Value& entry : *nodes) {
        if (const auto* node = entry.GetIfDict()) {
          view_.nodes.push_back({ReadField(*node, "id"), ReadField(*node, "type"),
                                 ReadField(*node, "parent"), ReadField(*node, "label")});
        }
      }
    }
  }
  if (outcome && ReadField(*outcome, "state") == "denied") {
    view_.error = "PAIRING_DENIED";
    view_.check_number.clear();
  }
  // Whose it is: the pairing is written to THIS ACCOUNT's slot, so only that account's answers may call it dead later. Written only for a relationship this Mac is really
  // joining for that account.
  if (!account_relationship_.empty() && view_.error.empty() &&
      (view_.phase == "pairing" || !view_.vault.empty() || (view_.hosted && action == Action::kHosted))) {
    RecordPairing();
  }
  // The first full pull is done (the replica's durable flag, not this run's last answer): remembered for this relationship, so that a reloaded Welcome page or a restarted
  // browser still knows this Mac has joined, whether or not the Hub answers now.
  if (const auto slot = SavedSlot();
      slot && crescent::cloud::ShouldRecordJoined(account_relationship_, slot->relationship, slot->joined, view_.phase, !view_.vault.empty())) {
    auto joined = *slot;
    joined.joined = account_relationship_;
    cloud::SaveSlot(g_browser_process->local_state(), joined);
  }
  if (view_.error == "EXISTING_HOST") view_.phase = "hostData";
  if (view_.phase.empty()) view_.phase = "idle";
  if (view_.phase != "pairing") {
    view_.check_number.clear();
  } else if (outcome) {
    const std::string check = ReadField(*outcome, "checkNumber");
    if (!check.empty()) view_.check_number = check;
  }
  if (action == Action::kFind) {
    const bool adopted = outcome && outcome->FindBool("ok").value_or(false);
    const std::string code = adopted ? std::string() : view_.error.empty() ? std::string("NO_ANSWER") : view_.error;
    view_.error = std::move(error_before_find_);
    error_before_find_.clear();
    if (adopted) {
      // The Hub answered at the address that was just adopted (and the core saved it): it is answering now, whatever the pull that follows finds.
      view_.reach = View::Reach::kAnswering;
      RecordReached();
      view_.last_pull_succeeded = false;
      view_.error.clear();
      SyncNow();
      RunWaitingClear();  // (after the pull, unless it could not start)
    } else {
      callbacks_.Notify();
    }
    if (find_done_) std::move(find_done_).Run(code);
    RunWaitingClear();
    RunWaitingRoute();
    return;
  }
  if (action == Action::kRoute && view_.route_error.empty()) {
    // The Hub answered on the address that was just verified: it is answering now, whatever the pull that follows finds.
    view_.reach = View::Reach::kAnswering;
    RecordReached();
    view_.last_pull_succeeded = false;
    SyncNow();
    RunWaitingClear();  // (after the pull, unless it could not start)
    return;
  }
  callbacks_.Notify();
  if (action == Action::kHosted && hosted_done_) std::move(hosted_done_).Run(std::move(result));
  if (action == Action::kVpn && vpn_done_) {
    const bool ok = outcome && outcome->FindBool("ok").value_or(false);
    if (ok) {
      view_.reach = View::Reach::kAnswering;
      RecordReached();
    }
    std::move(vpn_done_).Run(ok ? std::string() : view_.error.empty() ? "NO_ANSWER" : view_.error);
  }
  RunWaitingClear();
  RunWaitingRoute();
}

void DesktopSyncJoin::Disconnect() {
  if (!QaEnabled() || !launched_ || shut_down_ || view_.phase == "hostData" ||
      view_.phase == "unavailable") return;
  if (cancelled_) *cancelled_ = true;
  weak_.InvalidateWeakPtrs();
  if (vpn_done_) std::move(vpn_done_).Run("UNAVAILABLE");
  if (find_done_) std::move(find_done_).Run("UNAVAILABLE");
  route_waiting_ = false;
  worker_.reset();
  view_ = View();
  vpn_clear_waiting_ = false;  // (it was for the pairing that closed)
  view_.busy = true;
  const auto user_data = UserDataDirectory();
  if (user_data.empty()) {
    view_.busy = false;
    view_.phase = "unavailable";
    callbacks_.Notify();
    return;
  }
  // Replace the invalidated terminating callback as well.
  on_terminating_ = browser_shutdown::AddAppTerminatingCallback(
      base::BindOnce(&DesktopSyncJoin::Shutdown, weak_.GetWeakPtr()));
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce([](const base::FilePath& marker) { return base::DeleteFile(marker); },
                     user_data.AppendASCII(folder_).AppendASCII(kEnabledMarker)),
      base::BindOnce([](base::WeakPtr<DesktopSyncJoin> self, bool success) {
        if (!self) return;
        self->view_.busy = false;
        self->view_.phase = "paused";
        if (!success) self->view_.error = "STORE_UNAVAILABLE";
        self->callbacks_.Notify();
      }, weak_.GetWeakPtr()));
  callbacks_.Notify();
}

void DesktopSyncJoin::Shutdown() {
  shut_down_ = true;
  if (cancelled_) *cancelled_ = true;
  weak_.InvalidateWeakPtrs();
  qa_pair_timer_.Stop();
  if (vpn_done_) std::move(vpn_done_).Run("UNAVAILABLE");
  if (find_done_) std::move(find_done_).Run("UNAVAILABLE");
  worker_.reset();
}

#else  // neither macOS nor Windows

// Keep the one Settings entry point portable while the joining transport and
// its isolated QA surface are macOS and Windows only.
DesktopSyncJoin::DesktopSyncJoin() = default;
DesktopSyncJoin::~DesktopSyncJoin() = default;
base::CallbackListSubscription DesktopSyncJoin::Subscribe(base::RepeatingClosure) { return {}; }
void DesktopSyncJoin::StartIfEnabled() {}
void DesktopSyncJoin::Pair(std::string) {}
void DesktopSyncJoin::CheckApproval() {}
void DesktopSyncJoin::CancelPairing() {}
void DesktopSyncJoin::SyncNow() {}
void DesktopSyncJoin::VerifyRoute(std::string) {}
void DesktopSyncJoin::AdoptRoute(std::string, int, uint32_t, std::function<bool(const std::function<void()>&)>, base::OnceCallback<void(std::string)> done) { std::move(done).Run("UNAVAILABLE"); }
void DesktopSyncJoin::VerifyVpn(std::string, int, base::OnceCallback<void(std::string)> done) { std::move(done).Run("UNAVAILABLE"); }
void DesktopSyncJoin::ClearVpn() {}
void DesktopSyncJoin::Resume() {}
void DesktopSyncJoin::Disconnect() {}
void DesktopSyncJoin::BindQaProfile(std::string, std::string) {}
void DesktopSyncJoin::ConfirmQaProjection(std::string, int64_t) {}
void DesktopSyncJoin::CaptureQaPin(std::string, std::string) {}
#endif

}  // namespace crescent
