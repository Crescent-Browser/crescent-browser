// Copyright 2026 Crescent Authors. MIT License.
// The UI half of the move to and from Crescent Cloud (hosted_move.h). The rules are hosted_move_policy.h's; the disk steps of a role change are those of the move of the Hub between two
// computers (hub_move_files.h, hub_move_policy.h), each safe to repeat and read back from the disk, so that a crash goes on where it stopped.
#include "crescent/hosted_move.h"

#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "base/command_line.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/path_service.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/stringprintf.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "base/json/json_writer.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/lifetime/termination_notification.h"
#include "chrome/browser/net/system_network_context_manager.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/common/chrome_paths.h"
#include "components/os_crypt/async/browser/os_crypt_async.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "components/prefs/pref_service.h"
#include "crescent/cloud_account.h"
#include "crescent/cloud_endpoints.h"
#include "crescent/desktop_sync_join.h"
#include "crescent/hosted_move_worker.h"
#include "crescent/hub_move_files.h"
#include "crescent/keychain_retry.h"
#include "crescent/mac_sync.h"
#include "crescent/mac_sync_policy.h"
#include "crescent/phone_sync.h"
#include "crescent/private_folder.h"
#include "crescent/replica_slots.h"
#include "crescent/replica_slots_prefs.h"
#include "crescent/sync_cloud_qa.h"
#include "crescent/workspace_prefs.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "url/gurl.h"

namespace crescent::hosted_move {
namespace {

constexpr base::TimeDelta kHoldWait = base::Milliseconds(200);  // a send or a round that was under way ends
constexpr base::TimeDelta kRetryStep = base::Seconds(5);
constexpr base::TimeDelta kLaunchWait = base::Seconds(3);  // the Hub has started by then; if not, the step waits and is made again
constexpr int kHubStartSeconds = 60;

int As(StepInput::Command command) { return static_cast<int>(command); }

base::FilePath UserDataDirectory() {
  base::FilePath path;
  base::PathService::Get(chrome::DIR_USER_DATA, &path);
  return path;
}

std::string Stamp() {
  base::Time::Exploded now;
  base::Time::Now().UTCExplode(&now);
  return base::StringPrintf("%04d%02d%02d-%02d%02d%02d", now.year, now.month, now.day_of_month, now.hour, now.minute, now.second);
}

std::string StrOf(const base::DictValue& dict, const char* key) {
  const std::string* value = dict.FindString(key);
  return value ? *value : std::string();
}

// The loaded Profiles that are signed in, each with its account's id.
std::vector<std::pair<std::string, cloud::CloudAccount*>> SignedIn() {
  std::vector<std::pair<std::string, cloud::CloudAccount*>> signed_in;
  ProfileManager* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager) return signed_in;
  for (const base::FilePath& path : cloud::CloudAccount::SignedInPaths(/*include_signing_out=*/false)) {
    Profile* profile = manager->GetProfileByPath(path);
    cloud::CloudAccount* account = profile ? cloud::CloudAccount::ForProfile(profile) : nullptr;
    if (account && !account->AccountId().empty()) signed_in.emplace_back(account->AccountId(), account);
  }
  return signed_in;
}
std::vector<std::string> SignedInIds() {
  std::vector<std::string> ids;
  for (const auto& [id, account] : SignedIn()) ids.push_back(id);
  return ids;
}
cloud::CloudAccount* AccountOf(const std::string& id) {
  for (const auto& [one, account] : SignedIn()) {
    if (one == id) return account;
  }
  return nullptr;
}

void AskAccounts(const std::string& account, const std::string& method, const std::string& path, const std::string& body,
                 base::OnceCallback<void(int, std::string)> done) {
  cloud::CloudAccount* acting = AccountOf(account);
  if (!acting) {
    std::move(done).Run(0, std::string());
    return;
  }
  acting->HostedMoveCall(method, path, body, std::move(done));
}

// The sync service of the accounts service this browser talks to; null when it has none.
scoped_refptr<HostedNetwork> Network() {
  const GURL accounts = cloud::CloudAccount::ServiceOrigin();
  const auto origin = cloud::SyncServiceOrigin(accounts);
  auto* context = g_browser_process->system_network_context_manager();
  if (!origin || !context) return nullptr;
  return base::MakeRefCounted<HostedNetwork>(base::SequencedTaskRunner::GetCurrentDefault(), context->GetSharedURLLoaderFactory(), GURL(*origin),
                                             std::string(cloud::HostedRealm(accounts)));
}

// ---- The disk, on the move's blocking sequence ----
bool DemoteFiles(hub_move::DemoteStep step, const base::FilePath& root, const std::string& move_id, const std::string& stamp, const std::string& account,
                 const std::string& relationship) {
  const base::FilePath hub = root.AppendASCII(hub_move::kHubFolder);
  const base::FilePath staging = root.AppendASCII(hub_move::StagedClientFolder(move_id));
  switch (step) {
    case hub_move::DemoteStep::kStageClient: {
      // The replica the driver made from the Hub (EmptyReplicaStore, then the core's StageFromUpload). It is the only copy of the joined computer's keys: never removed here.
      const base::FilePath partial = root.AppendASCII(hub_move::StagedClientFolder(move_id) + ".partial");
      return base::PathExists(hub) && base::PathExists(partial.AppendASCII("replica.sqlite")) &&
             hub_move::FinishStagedClient(hub, partial, staging, root, relationship);
    }
    case hub_move::DemoteStep::kCopyRecords:
      return hub_move::CopyHubRecords(hub, staging);
    case hub_move::DemoteStep::kPlaceClient:
      return hub_move::PlaceStagedClient(staging, root.AppendASCII(hub_move::ClientFolderOf(account)));
    case hub_move::DemoteStep::kSetHubAside:
      return hub_move::SetHubAside(hub, root.AppendASCII(hub_move::RetiredHubFolder(stamp)));
    default:
      return true;
  }
}

std::pair<hub_move::SwapDisk, bool> ReadSwap(const base::FilePath& root, const std::string& account, const std::string& staged, const std::string& stamp) {
  const bool records = base::PathExists(root.AppendASCII(staged).AppendASCII(mac_sync::kStagedCompleteFile));
  return {hub_move::ReadSwapFiles(root, account, staged, stamp), records};
}

// The small records the new Hub keeps beside its stores: the Profile links of this computer as a joined one, and what the Hub it was before had written down.
bool WriteStagedRecords(const base::FilePath& staged, const base::FilePath& client, const base::FilePath& kept, const std::string& links, const std::string& own_device,
                        const std::set<std::string>& gone, const std::string& tree) {
  hub_move::HubRecords records;
  records.client_dir = client;
  records.links_json = links;
  records.own_device = own_device;
  records.gone_folders = gone;
  records.vault_tree = tree;
  if (!kept.empty()) {
    base::ReadFileToString(kept.AppendASCII("devices.json"), &records.devices);
    base::ReadFileToString(kept.AppendASCII("deleted-profiles.json"), &records.deleted);
    std::string port;
    int number = 0;
    // The port the computers and phones paired with the earlier Hub know.
    if (base::ReadFileToString(kept.AppendASCII("port"), &port) && base::StringToInt(port, &number)) records.port = number;
  }
  base::DeleteFile(staged.AppendASCII("move-store"));  // the driver's host's own mark
  return hub_move::WriteStagedHubRecords(staged, records);
}

// Whatever holds the name the new Hub takes is set aside whole, never deleted.
bool SetAsideFolder(const base::FilePath& hub, const base::FilePath& aside) {
  if (!base::PathExists(hub)) return true;
  base::FilePath to = aside;
  for (int n = 2; base::PathExists(to) && n < 100; ++n) to = base::FilePath(aside.value() + base::FilePath::FromASCII("-" + base::NumberToString(n)).value());
  return !base::PathExists(to) && RenameFolder(hub, to);
}

bool QaOn() {
#if !defined(OFFICIAL_BUILD)
  const base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  return command_line->HasSwitch("use-mock-keychain") && command_line->HasSwitch("crescent-hosted-move-qa");
#else
  return false;
#endif
}
base::FilePath QaFile() { return base::CommandLine::ForCurrentProcess()->GetSwitchValuePath("crescent-hosted-move-qa"); }

}  // namespace

HostedMove* HostedMove::Get() {
  static base::NoDestructor<HostedMove> instance;
  return instance.get();
}

HostedMove::HostedMove()
    : files_(base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN})),
      cancelled_(std::make_shared<std::atomic<bool>>(false)) {
  Worker::Config config;
  config.user_data = UserDataDirectory();
  config.ui = base::SequencedTaskRunner::GetCurrentDefault();
  config.accounts = base::BindRepeating(&AskAccounts);
  config.links = base::BindRepeating(&hub_move::LinksOfHub, config.user_data);
  config.cancelled = cancelled_;
  worker_ = new Worker(std::move(config));
  DesktopSyncJoin::Get()->SetBeforeFolderUse(base::BindRepeating(&Worker::DropOwnReplica, base::Unretained(worker_.get())));
  on_terminating_ = browser_shutdown::AddAppTerminatingCallback(base::BindOnce(
      [](Worker* worker, std::shared_ptr<std::atomic<bool>> cancelled) {
        *cancelled = true;  // every wait of a step gives up; the stores are then closed on their own sequence
        DesktopSyncJoin::Get()->RunBeside<bool>(base::FilePath(), base::BindOnce([](Worker* worker, SyncReplicaService*) {
                                                  worker->Close();
                                                  return true;
                                                }, base::Unretained(worker)),
                                                base::DoNothing());
      },
      base::Unretained(worker_.get()), cancelled_));
}
HostedMove::~HostedMove() = default;

base::FilePath HostedMove::UserData() const { return UserDataDirectory(); }
std::string HostedMove::Str(const char* key) const { return StrOf(record_, key); }
bool HostedMove::Flag(const char* key) const { return record_.FindBool(key).value_or(false); }
bool HostedMove::UnderWay() const { return cloud::CloudAccount::HostedMoveUnderWay(); }

// ---- the record ----
void HostedMove::EnsureLoaded() {
  if (loaded_) return;
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!local) return;
  loaded_ = true;
  record_ = local->GetDict(kHostedMovePref).Clone();
  if (!HasRecord()) return;
  if (const std::string state = Str("state"); !state.empty()) answer_.state = state;
  answer_.direction = Str("direction");
  answer_.problem = Str("problem");
  answer_.move_id = Str("moveId");
  answer_.applied = Flag("applied");
  hub_fenced_ = Flag("fenced");
}

void HostedMove::Save() {
  auto* local = g_browser_process->local_state();
  if (!HasRecord()) return;
  record_.Set("state", answer_.state);
  record_.Set("problem", answer_.problem);
  record_.Set("moveId", answer_.move_id);
  record_.Set("applied", answer_.applied);
  record_.Set("fenced", hub_fenced_);
  local->SetDict(kHostedMovePref, record_.Clone());
  local->CommitPendingWrite();
}

void HostedMove::Forget() {
  record_.clear();
  answer_ = Answer();
  answered_ = false;
  hub_fenced_ = false;
  wishes_.clear();
  timer_.Stop();
  auto* local = g_browser_process->local_state();
  local->ClearPref(kHostedMovePref);
  local->CommitPendingWrite();
}

// ---- what the screens ask ----
void HostedMove::StartUpload(Done done) { Start(/*upload=*/true, 0, std::move(done)); }
void HostedMove::StartHome(int64_t choice_version, Done done) { Start(/*upload=*/false, choice_version, std::move(done)); }

void HostedMove::Start(bool upload, int64_t choice_version, Done done) {
  if (!cloud::MayMoveCloudLibrary()) {
    std::move(done).Run("NOT_READY");
    return;
  }
  EnsureLoaded();
  auto* local = g_browser_process->local_state();
  StartFacts facts;
  facts.upload = upload;
  facts.move_kept = start_done_ || (HasRecord() && !Flag("settled"));
  const std::string account = PickAccount(SignedInIds(), std::string());
  facts.one_account = !account.empty();
  facts.hub_move = cloud::CloudAccount::HubMoveUnderWay();
  facts.hosts_hub = !account.empty() && local->GetString(kHubOwnerPref) == account;
  facts.hub_running = phone_sync::PhoneSync::Get()->view().kind == phone_sync::View::Kind::kOn;
  const std::string relationship = account.empty() ? std::string() : cloud::CloudAccount::HostedRelationshipOf(account);
  std::string folder;
  if (!account.empty()) {
    if (upload) {
      folder = hub_move::ClientFolderOf(account);
    } else {
      const cloud::SlotRef ref = cloud::AccountSlot(local, account, relationship);
      if (cloud::IsMine(ref.kind) && ref.slot.relationship == relationship && cloud::SlotJoined(ref.slot)) {
        facts.cloud_computer = true;
        folder = ref.slot.folder;
      }
    }
  }
  if (const Refusal refusal = MayStart(facts); refusal != Refusal::kNone) {
    const std::string code(RefusalName(refusal));
    QaTrace(base::DictValue().Set("event", "refused").Set("code", code));
    std::move(done).Run(code);
    return;
  }
  if (local->GetString(kHubInstallationPref).empty()) local->SetString(kHubInstallationPref, base::Uuid::GenerateRandomV4().AsLowercaseString());
  Forget();  // the record of a move that was over and not dismissed makes way
  record_.Set("direction", upload ? "upload" : "home");
  record_.Set("account", account);
  record_.Set("stamp", Stamp());
  record_.Set("relationship", relationship);
  record_.Set("folder", folder);
  answer_.state = "starting";
  answer_.direction = upload ? "upload" : "home";
  hub_stopped_ = false;
  replica_closed_ = false;
  Save();  // before the driver is asked: a crash from here on finds the move
  start_done_ = std::move(done);
  wishes_.push_back({As(upload ? StepInput::Command::kStartUpload : StepInput::Command::kStartHome), choice_version});
  Refresh();
  Pump();
}

void HostedMove::Ask(int command) {
  EnsureLoaded();
  if (!HasRecord()) return;
  wishes_.push_back({command, 0});
  timer_.Stop();
  Pump();
}

void HostedMove::Cancel() {
  EnsureLoaded();
  if (!Flag("settled")) Ask(As(StepInput::Command::kCancel));
}
void HostedMove::Retry() {
  EnsureLoaded();
  if (!Flag("settled")) Ask(As(StepInput::Command::kRetry));
}
void HostedMove::KitSaved() {
  EnsureLoaded();
  if (!Flag("settled")) Ask(As(StepInput::Command::kKitSaved));
}
// Only once this computer's own part is done: clearing the driver's record before that would lose the role still to be taken up.
void HostedMove::Dismiss() {
  EnsureLoaded();
  if (Flag("settled")) Ask(As(StepInput::Command::kClear));
}

// ---- at launch ----
void HostedMove::Resume() {
  if (!cloud::MayMoveCloudLibrary()) return;  // no move was started here, so there is none to go on with
  EnsureLoaded();
  StartQa();
  if (!HasRecord()) return;
  if (Flag("settled")) {  // the outcome is still to be dismissed
    Refresh();
    return;
  }
  ApplyHolds();  // before phone sync and the joined computer's rounds start
  if (Upload() && RoleTaken()) OpenCloudPairing();
  Refresh();
  Schedule(kLaunchWait);
}

// ---- the loop ----
void HostedMove::Schedule(base::TimeDelta delay) { timer_.Start(FROM_HERE, delay, base::BindOnce(&HostedMove::Pump, base::Unretained(this))); }

void HostedMove::Pump() {
  if (busy_ || *cancelled_ || !HasRecord()) return;
  // A change of role that began is finished before anything else is asked of the driver.
  if (Str("role") == "taking" || (answered_ && NextFor(answer_, RoleTaken()) == Next::kTakeRole)) {
    TakeRole();
    return;
  }
  Wish wish;
  if (!wishes_.empty()) {
    wish = wishes_.front();
    wishes_.pop_front();
  } else if (Flag("settled")) {
    return;
  } else if (!answered_) {
    wish.command = As(StepInput::Command::kStatus);
  } else {
    switch (NextFor(answer_, RoleTaken())) {
      case Next::kStep:
        wish.command = As(StepInput::Command::kStep);
        break;
      case Next::kRest:
        Settle();
        return;
      case Next::kNone:  // the driver keeps nothing: neither does this
        Forget();
        ReleaseHolds();
        Refresh();
        return;
      case Next::kTakeRole:
        return;  // (taken above)
    }
  }
  Call(wish);
}

bool HostedMove::ApplyHolds() {
  bool hub = false, replica = false;
  if (HasRecord() && !Flag("settled")) {
    if (answered_) {
      hub = HoldHubRounds(answer_, hub_fenced_, RoleTaken());
      replica = HoldReplicaRounds(answer_, RoleTaken());
    } else {
      // Until the driver has said where it is, nothing that could write what it is moving runs.
      hub = Upload() && !RoleTaken();
      replica = !Upload() && !RoleTaken();
    }
  }
  if (hub != held_hub_) {
    held_hub_ = hub;
    phone_sync::PhoneSync::Get()->SetMoveHold(hub);
  }
  if (replica != held_replica_) {
    held_replica_ = replica;
    mac_sync::MacSync::Get()->PauseForMove(replica);
  }
  return !(held_hub_ && !phone_sync::PhoneSync::Get()->IdleForMove()) && !(held_replica_ && mac_sync::MacSync::Get()->RoundUnderWay());
}

void HostedMove::ReleaseHolds() {
  if (held_hub_) phone_sync::PhoneSync::Get()->SetMoveHold(false);
  if (held_replica_) mac_sync::MacSync::Get()->PauseForMove(false);
  held_hub_ = held_replica_ = false;
}

void HostedMove::Call(Wish wish) {
  busy_ = true;
  if (!ApplyHolds()) {
    busy_ = false;
    wishes_.push_front(wish);
    Schedule(kHoldWait);
    return;
  }
  keychain_retry::GetEncryptor(g_browser_process->os_crypt_async(), keychain_retry::Ask::kQuietly, base::BindOnce(&HostedMove::OnEncryptor, weak_.GetWeakPtr(), wish));
}

void HostedMove::OnEncryptor(Wish wish, scoped_refptr<os_crypt_async::Encryptor> encryptor) {
  auto* local = g_browser_process->local_state();
  const base::FilePath root = UserData();
  auto input = std::make_unique<StepInput>();
  input->command = static_cast<StepInput::Command>(wish.command);
  input->choice_version = wish.choice_version;
  input->account = PickAccount(SignedInIds(), Str("account"));
  input->installation = local->GetString(kHubInstallationPref);
  input->upload = Upload();
  input->role_taken = RoleTaken();
  input->hub_move = cloud::CloudAccount::HubMoveUnderWay();
  if (Upload()) {
    if (RoleTaken()) input->retired_hub = root.AppendASCII(hub_move::RetiredHubFolder(Str("stamp")));
  } else {
    input->client_folder = root.AppendASCII(RoleTaken() ? cloud::RetiredClientFolder(Str("stamp")) : Str("folder"));
    const base::DictValue& kept = local->GetDict(kHostedKeptHubPref);
    if (const std::string folder = StrOf(kept, "folder"); !folder.empty() && StrOf(kept, "account") == Str("account")) input->kept_hub = root.AppendASCII(folder);
  }
  input->encryptor = std::move(encryptor);
  input->network = Network();
  if (Upload() && !RoleTaken()) {
    phone_sync::PhoneSync::Get()->LendHub(base::BindOnce(&HostedMove::Post, weak_.GetWeakPtr(), std::move(input)));
  } else {
    Post(std::move(input), nullptr);
  }
}

void HostedMove::Post(std::unique_ptr<StepInput> input, scoped_refptr<HubLoan> loan) {
  input->loan = std::move(loan);
  const base::FilePath folder = input->client_folder;
  const int command = As(input->command);
  DesktopSyncJoin::Get()->RunBeside<std::unique_ptr<StepOutput>>(
      folder,
      base::BindOnce([](Worker* worker, std::unique_ptr<StepInput> input,
                        SyncReplicaService* shared) { return std::make_unique<StepOutput>(worker->Run(*input, shared)); },
                     base::Unretained(worker_.get()), std::move(input)),
      base::BindOnce(&HostedMove::OnStepped, weak_.GetWeakPtr(), command));
}

void HostedMove::OnStepped(int command, std::unique_ptr<StepOutput> out) {
  busy_ = false;
  const bool start = command == As(StepInput::Command::kStartUpload) || command == As(StepInput::Command::kStartHome);
  Done done = start ? std::move(start_done_) : Done();
  if (!out->ok) {
    if (start) {  // the move's own record cannot be opened: nothing was started
      Forget();
      ReleaseHolds();
      Refresh();
      if (done) std::move(done).Run("STORAGE");
      return;
    }
    Schedule(kRetryStep);
    return;
  }
  answer_ = out->answer;
  answered_ = true;
  hub_fenced_ = out->hub_fenced;
  kit_code_ = out->kit_code;
  kit_file_ = out->kit_file;
  if (start && !out->refused.empty() && !hosted_move::UnderWay(answer_.state)) {
    Forget();
    ReleaseHolds();
    Refresh();
    QaTrace(base::DictValue().Set("event", "refused").Set("code", out->refused));
    if (done) std::move(done).Run(out->refused);
    return;
  }
  // (A start refused because the driver keeps a move already: that move is the one this record now follows.)
  if (!answer_.direction.empty()) record_.Set("direction", answer_.direction);
  if (command == As(StepInput::Command::kClear) && answer_.state == "idle") {
    Forget();
    ReleaseHolds();
    Refresh();
    return;
  }
  Save();
  ApplyHolds();
  Refresh();
  if (done) std::move(done).Run(out->refused);
  if (!wishes_.empty() || NextFor(answer_, RoleTaken()) == Next::kTakeRole) {
    Schedule(base::TimeDelta());
  } else if (command == As(StepInput::Command::kStatus) && NextFor(answer_, RoleTaken()) == Next::kStep) {
    Schedule(base::TimeDelta());
  } else if (NextFor(answer_, RoleTaken()) == Next::kStep) {
    Schedule(base::Milliseconds(StepDelayMs(answer_.next_delay_ms)));
  } else {
    Pump();
  }
}

// Nothing of the move is left for this computer to do. The record stays, marked, until the person has seen how it ended.
void HostedMove::Settle() {
  if (Flag("settled") || !MoveSettled(answer_, RoleTaken())) return;
  record_.Set("settled", true);
  Save();
  ReleaseHolds();
  DesktopSyncJoin::Get()->RunBeside<bool>(base::FilePath(), base::BindOnce([](Worker* worker, SyncReplicaService*) {
                                            worker->Close();
                                            return true;
                                          }, base::Unretained(worker_.get())),
                                          base::DoNothing());
  Refresh();
  if (cloud::CloudAccount* acting = AccountOf(Str("account"))) acting->CheckSetupNow();
}

void HostedMove::Refresh() {
  View view;
  if (HasRecord()) {
    view.state = ShownState(answer_, RoleTaken());
    view.direction = answer_.direction;
    view.problem = answer_.problem;
    view.files_done = answer_.files_done;
    view.files_total = answer_.files_total;
    view.bytes_done = answer_.bytes_done;
    view.bytes_total = answer_.bytes_total;
    view.need_bytes = answer_.need_bytes;
    view.free_bytes = answer_.free_bytes;
    view.can_cancel = answer_.can_cancel && !Flag("settled");
    view.can_dismiss = Flag("settled") && hosted_move::Over(view.state);
    if (view.state == "kit") {
      view.kit_code = kit_code_;
      view.kit_file = kit_file_;
    }
  }
  QaShow(&view);
  view_ = std::move(view);
  QaTrace(base::DictValue()
              .Set("event", "state")
              .Set("state", view_.state)
              .Set("direction", view_.direction)
              .Set("problem", view_.problem)
              .Set("moveId", HasRecord() ? answer_.move_id : std::string())
              .Set("role", Str("role"))
              .Set("filesDone", static_cast<int>(view_.files_done))
              .Set("filesTotal", static_cast<int>(view_.files_total)));
  callbacks_.Notify();
}

// ---- the new role ----
void HostedMove::TakeRole() {
  busy_ = true;
  if (Str("role") != "taking") {
    record_.Set("role", "taking");
    Save();
    Refresh();
  }
  ApplyHolds();
  // The driver lets go of the Hub or the replica and of its new stores before anything on disk moves.
  DesktopSyncJoin::Get()->RunBeside<bool>(base::FilePath(), base::BindOnce([](Worker* worker, SyncReplicaService*) {
                                            worker->Close();
                                            return true;
                                          }, base::Unretained(worker_.get())),
                                          base::BindOnce(
                                              [](base::WeakPtr<HostedMove> self, bool) {
                                                if (!self) return;
                                                if (self->Upload()) {
                                                  self->Demote();
                                                } else {
                                                  self->Swap();
                                                }
                                              },
                                              weak_.GetWeakPtr()));
}

void HostedMove::Demote() {
  files_->PostTaskAndReplyWithResult(
      FROM_HERE, base::BindOnce(&hub_move::ReadDemoteFiles, UserData(), answer_.move_id, Str("stamp"), Str("account")),
      base::BindOnce(
          [](base::WeakPtr<HostedMove> self, hub_move::DemoteDisk disk) {
            if (!self) return;
            hub_move::ReadDemotePrefs(g_browser_process->local_state(), self->Str("account"), self->Str("relationship"), &disk);
            self->DoDemoteStep(static_cast<int>(hub_move::NextDemoteStep(disk, self->hub_stopped_)));
          },
          weak_.GetWeakPtr()));
}

void HostedMove::DoDemoteStep(int number) {
  const auto step = static_cast<hub_move::DemoteStep>(number);
  auto* local = g_browser_process->local_state();
  switch (step) {
    case hub_move::DemoteStep::kDone:
      FinishRole();
      return;
    case hub_move::DemoteStep::kStopHub:
      phone_sync::PhoneSync::Get()->StopForMove(base::BindOnce(
          [](base::WeakPtr<HostedMove> self, bool ok) {
            if (!self) return;
            if (ok) self->hub_stopped_ = true;
            self->AfterDemoteStep(ok);
          },
          weak_.GetWeakPtr()));
      return;
    case hub_move::DemoteStep::kWriteSlot:
    case hub_move::DemoteStep::kClearOwner:
    case hub_move::DemoteStep::kClearVpn: {
      const bool ok = hub_move::DemotePrefStep(local, step, Str("account"), Str("relationship"));
      local->CommitPendingWrite();
      AfterDemoteStep(ok);
      return;
    }
    case hub_move::DemoteStep::kSetHubAside:
      // Where the Hub goes is written down before it goes there.
      local->SetDict(kHostedKeptHubPref, base::DictValue().Set("folder", hub_move::RetiredHubFolder(Str("stamp"))).Set("account", Str("account")));
      local->CommitPendingWrite();
      break;
    default:
      break;
  }
  files_->PostTaskAndReplyWithResult(FROM_HERE,
                                     base::BindOnce(&DemoteFiles, step, UserData(), answer_.move_id, Str("stamp"), Str("account"), Str("relationship")),
                                     base::BindOnce(&HostedMove::AfterDemoteStep, weak_.GetWeakPtr()));
}

void HostedMove::AfterDemoteStep(bool ok) {
  if (!ok) {
    StepFailed();
    return;
  }
  Demote();  // the next step, from what is on disk now
}

void HostedMove::Swap() {
  files_->PostTaskAndReplyWithResult(
      FROM_HERE, base::BindOnce(&ReadSwap, UserData(), Str("account"), hub_move::StagedHubFolder(answer_.move_id), Str("stamp")),
      base::BindOnce(
          [](base::WeakPtr<HostedMove> self, std::pair<hub_move::SwapDisk, bool> read) {
            if (!self) return;
            hub_move::SwapDisk disk = read.first;
            hub_move::ReadSwapPrefs(g_browser_process->local_state(), self->Str("account"), &disk);
            const HomePlan plan = NextHomeStep(disk, read.second, self->replica_closed_);
            switch (plan.step) {
              case HomeStep::kWriteRecords:
                self->WriteRecords();
                return;
              case HomeStep::kSwap:
                self->DoSwapStep(static_cast<int>(plan.swap));
                return;
              case HomeStep::kDone:
                self->FinishRole();
                return;
            }
          },
          weak_.GetWeakPtr()));
}

void HostedMove::WriteRecords() {
  keychain_retry::GetEncryptor(g_browser_process->os_crypt_async(), keychain_retry::Ask::kQuietly, base::BindOnce(
      [](base::WeakPtr<HostedMove> self, scoped_refptr<os_crypt_async::Encryptor> encryptor) {
        if (!self) return;
        auto input = std::make_unique<StepInput>();
        input->client_folder = self->UserData().AppendASCII(self->Str("folder"));
        input->encryptor = std::move(encryptor);
        input->network = Network();
        const base::FilePath folder = input->client_folder;
        DesktopSyncJoin::Get()->RunBeside<std::unique_ptr<ReplicaFacts>>(
            folder,
            base::BindOnce([](Worker* worker, std::unique_ptr<StepInput> input,
                              SyncReplicaService* shared) { return std::make_unique<ReplicaFacts>(worker->ReadReplica(*input, shared)); },
                           base::Unretained(self->worker_.get()), std::move(input)),
            base::BindOnce(&HostedMove::OnReplicaFacts, self));
      },
      weak_.GetWeakPtr()));
}

void HostedMove::OnReplicaFacts(std::unique_ptr<ReplicaFacts> facts) {
  if (!facts->ok) {
    StepFailed();
    return;
  }
  const base::FilePath root = UserData();
  const base::DictValue& kept = g_browser_process->local_state()->GetDict(kHostedKeptHubPref);
  base::FilePath kept_hub;
  if (const std::string folder = StrOf(kept, "folder"); !folder.empty() && StrOf(kept, "account") == Str("account")) kept_hub = root.AppendASCII(folder);
  // A Profile deleted here and not let go of yet (the joined computer's rounds have been held since the move began to switch) is not one of the new Hub's.
  const std::set<std::string> gone = hub_move::GoneFolders(hub_move::LinkedFolders(facts->links_json),
                                                           [](const std::string& local) { return mac_sync::MacSync::Get()->ProfileDeleted(local); });
  files_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(&WriteStagedRecords, root.AppendASCII(hub_move::StagedHubFolder(answer_.move_id)), root.AppendASCII(Str("folder")), kept_hub,
                     facts->links_json, facts->device, gone, facts->tree),
      base::BindOnce(&HostedMove::AfterSwapStep, weak_.GetWeakPtr()));
}

void HostedMove::DoSwapStep(int number) {
  const auto step = static_cast<hub_move::SwapStep>(number);
  auto* local = g_browser_process->local_state();
  const base::FilePath root = UserData();
  switch (step) {
    case hub_move::SwapStep::kCloseReplica:
    case hub_move::SwapStep::kSetClientAside:
    case hub_move::SwapStep::kDropSlot:
      // One call does the three (the pairing is closed, its folder set aside whole, the slot dropped); a repeat of it is a success.
      DesktopSyncJoin::Get()->RetireForPromotion(Str("account"), Str("stamp"), base::BindOnce(
                                                                                    [](base::WeakPtr<HostedMove> self, bool ok) {
                                                                                      if (!self) return;
                                                                                      if (ok) self->replica_closed_ = true;
                                                                                      self->AfterSwapStep(ok);
                                                                                    },
                                                                                    weak_.GetWeakPtr()));
      return;
    case hub_move::SwapStep::kSetStaleAside:
      files_->PostTaskAndReplyWithResult(FROM_HERE,
                                         base::BindOnce(&SetAsideFolder, root.AppendASCII(hub_move::kHubFolder),
                                                        root.AppendASCII(hub_move::StaleHubRecordsFolder(Str("stamp")))),
                                         base::BindOnce(&HostedMove::AfterSwapStep, weak_.GetWeakPtr()));
      return;
    case hub_move::SwapStep::kPlaceHub:
      files_->PostTaskAndReplyWithResult(FROM_HERE,
                                         base::BindOnce(&hub_move::PlaceStagedHub, root.AppendASCII(hub_move::StagedHubFolder(answer_.move_id)),
                                                        root.AppendASCII(hub_move::kHubFolder), root.AppendASCII(cloud::RetiredClientFolder(Str("stamp")))),
                                         base::BindOnce(&HostedMove::AfterSwapStep, weak_.GetWeakPtr()));
      return;
    case hub_move::SwapStep::kWriteEnabled:
      files_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&hub_move::WriteEnabledMark, root.AppendASCII(hub_move::kHubFolder)),
                                         base::BindOnce(&HostedMove::AfterSwapStep, weak_.GetWeakPtr()));
      return;
    case hub_move::SwapStep::kSetOwner:
    case hub_move::SwapStep::kClearVpn: {
      const bool ok = hub_move::SwapPrefStep(local, step, Str("account"));
      local->CommitPendingWrite();
      AfterSwapStep(ok);
      return;
    }
    case hub_move::SwapStep::kDone:
      FinishRole();
      return;
  }
}

void HostedMove::AfterSwapStep(bool ok) {
  if (!ok) {
    StepFailed();
    return;
  }
  Swap();  // the next step, from what is on disk now
}

// The role stays "taking": the same steps are read from the disk again.
void HostedMove::StepFailed() {
  busy_ = false;
  answer_.problem = "store";
  Refresh();
  Schedule(kRetryStep);
}

void HostedMove::OpenCloudPairing() {
  DesktopSyncJoin::Get()->UseAccountRelationship(Str("relationship"), Str("account"), Network());
}

void HostedMove::FinishRole() {
  record_.Set("role", "taken");
  answer_.problem.clear();
  Save();
  ApplyHolds();  // the new role's rounds run again, and send what was edited meanwhile
  if (Upload()) {
    OpenCloudPairing();
  } else {
    // This computer's Profiles chose Crescent Cloud; the library is here now.
    for (const auto& [id, account] : SignedIn()) {
      if (id == Str("account")) account->ForgetHostedChoice();
    }
    phone_sync::PhoneSync::Get()->TurnOnQuietly();  // a step of the move, not a click: a refusal is asked about again only when the person chooses Try again
    hub_start_ticks_ = 0;
    hub_start_watch_.Start(FROM_HERE, base::Seconds(1), base::BindRepeating(&HostedMove::AfterHubStart, base::Unretained(this)));
  }
  busy_ = false;
  Refresh();
  if (cloud::CloudAccount* acting = AccountOf(Str("account"))) acting->CheckSetupNow();
  Schedule(base::TimeDelta());  // the driver goes on to "done"
}

void HostedMove::AfterHubStart() {
  const auto kind = phone_sync::PhoneSync::Get()->view().kind;
  if (kind == phone_sync::View::Kind::kStarting && ++hub_start_ticks_ < kHubStartSeconds) return;
  hub_start_watch_.Stop();
  // A VPN address an earlier Hub put in the vault is not this one's.
  if (kind == phone_sync::View::Kind::kOn) phone_sync::PhoneSync::Get()->RetractVpnRoute(base::DoNothing());
}

// ---- QA ----
void HostedMove::StartQa() {
  if (!QaOn() || qa_timer_.IsRunning()) return;
  qa_timer_.Start(FROM_HERE, base::Seconds(1), base::BindRepeating(&HostedMove::QaPoll, base::Unretained(this)));
}

void HostedMove::QaPoll() {
  files_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce([](base::FilePath file) {
                                       std::string text;
                                       if (!base::ReadFileToString(file, &text)) return std::string();
                                       base::DeleteFile(file);
                                       return text;
                                     }, QaFile()),
                                     base::BindOnce(&HostedMove::OnQa, weak_.GetWeakPtr()));
}

void HostedMove::OnQa(std::string text) {
  // What only changes the screens: "show ..." and "offer ..." (hosted_move_text.h). Nothing of a move is made, stored or asked by these.
  for (const std::string_view line : base::SplitStringPiece(text, "\n", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    if (const std::optional<MoveFacts> shown = ParseQaShow(line)) {
      qa_shown_ = shown->state == "idle" ? std::nullopt : shown;
    } else if (line.starts_with("offer ")) {
      const std::string_view name = line.substr(6);
      qa_offer_ = QaOfferFacts(name) ? std::string(name) : std::string();
    } else {
      continue;
    }
    Refresh();
  }
  for (const QaCommand command : ParseQa(text)) {
    switch (command) {
      case QaCommand::kUpload: StartUpload(base::DoNothing()); break;
      case QaCommand::kHome: StartHome(0, base::DoNothing()); break;
      case QaCommand::kCancel: Cancel(); break;
      case QaCommand::kRetry: Retry(); break;
      case QaCommand::kKitSaved: KitSaved(); break;
      case QaCommand::kDismiss: Dismiss(); break;
    }
  }
}

// The screens of a move as the QA file describes it, over the real view.
void HostedMove::QaShow(View* view) const {
  view->qa_offer = qa_offer_;
  if (!qa_shown_) return;
  view->state = qa_shown_->state;
  view->direction = qa_shown_->direction;
  view->problem = qa_shown_->problem;
  view->files_done = qa_shown_->files_done;
  view->files_total = qa_shown_->files_total;
  view->bytes_done = qa_shown_->bytes_done;
  view->bytes_total = qa_shown_->bytes_total;
  view->need_bytes = qa_shown_->need_bytes;
  view->free_bytes = qa_shown_->free_bytes;
  view->can_cancel = qa_shown_->can_cancel;
  view->can_dismiss = qa_shown_->can_dismiss;
  view->kit_code = qa_shown_->has_kit ? "SAMPLE-ONLY-NOT-A-RECOVERY-KIT" : "";
  view->kit_file.clear();
}

// States, ids and codes only: never a Kit, a key or a token.
void HostedMove::QaTrace(base::DictValue event) {
  if (!QaOn()) return;
  files_->PostTask(FROM_HERE, base::BindOnce(
                                  [](base::FilePath path, std::string line) {
                                    base::File out(path.AddExtensionASCII("trace"), base::File::FLAG_OPEN_ALWAYS | base::File::FLAG_APPEND);
                                    if (!out.IsValid()) return;
                                    const std::string text = line + "\n";
                                    out.WriteAtCurrentPos(base::as_byte_span(text));
                                  },
                                  QaFile(), base::WriteJson(event).value_or("{}")));
}

}  // namespace crescent::hosted_move
