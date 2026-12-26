// Copyright 2026 Crescent Authors. MIT License.
// plan_end.h. Nothing is decided here: the facts are gathered, the engine asked, and what it wants done is passed to the account, the move and the disk.
#include "crescent/plan_end.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "base/command_line.h"
#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/path_service.h"
#include "base/supports_user_data.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/common/chrome_paths.h"
#include "components/prefs/pref_service.h"
#include "crescent/cloud_account.h"
#include "crescent/computer_word.h"
#include "crescent/desktop_sync_join.h"
#include "crescent/device_names_policy.h"
#include "crescent/hosted_move.h"
#include "crescent/hosted_move_policy.h"
#include "crescent/hosted_move_worker.h"
#include "crescent/mac_sync.h"
#include "crescent/phone_sync.h"
#include "crescent/replica_slots.h"
#include "crescent/replica_slots_prefs.h"
#include "crescent/sync_replica_service.h"
#include "crescent/wifi_info.h"
#include "crescent/workspace_prefs.h"

namespace crescent::plan_end {
namespace {

// The code the sync service refuses with when the plan is not active.
constexpr char kPlanInactive[] = "ENTITLEMENT_INACTIVE";
// The account of a status fed from a file when nobody is signed in.
constexpr char kQaAccount[] = "qa";

PrefService* Local() { return g_browser_process ? g_browser_process->local_state() : nullptr; }

base::FilePath UserData() {
  base::FilePath path;
  base::PathService::Get(chrome::DIR_USER_DATA, &path);
  return path;
}

std::string StrOf(const base::DictValue& dict, const char* key) {
  const std::string* value = dict.FindString(key);
  return value ? *value : std::string();
}

// A loaded Profile that is signed in: its account's id and its folder.
struct SignedInProfile {
  std::string account;
  base::FilePath profile;
};
std::vector<SignedInProfile> SignedIn() {
  std::vector<SignedInProfile> signed_in;
  ProfileManager* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager) return signed_in;
  for (const base::FilePath& path : cloud::CloudAccount::SignedInPaths(/*include_signing_out=*/false)) {
    Profile* profile = manager->GetProfileByPath(path);
    cloud::CloudAccount* account = profile ? cloud::CloudAccount::ForProfile(profile) : nullptr;
    if (account && !account->AccountId().empty()) signed_in.push_back({account->AccountId(), path});
  }
  return signed_in;
}

// The account ids Local State knows its Profiles, closed ones included, to be signed in to.
std::vector<std::string> RecordedAccounts() {
  std::vector<std::string> ids;
  if (PrefService* local = Local()) {
    for (const auto [folder, id] : local->GetDict(kProfileAccountsPref)) {
      if (id.is_string() && !id.GetString().empty()) ids.push_back(id.GetString());
    }
  }
  return ids;
}

// `bytes` of the sync service's answer to GET /v2/status, -1 when there is none to believe.
int64_t LibraryBytes(const std::string& answer) {
  const std::optional<base::DictValue> read = base::JSONReader::ReadDict(answer, base::JSON_PARSE_RFC);
  if (!read || read->FindInt("status") != 200) return -1;
  const base::DictValue* body = read->FindDict("body");
  const std::optional<double> bytes = body ? body->FindDouble("bytes") : std::nullopt;
  return bytes && *bytes >= 0 && *bytes < 9e15 ? static_cast<int64_t>(*bytes) : -1;
}

// Kept on a Profile once it is watched, for as long as it is loaded.
constexpr char kWatchedKey[] = "crescent.plan_end.watched";
struct Watched : base::SupportsUserData::Data {
  base::CallbackListSubscription subscription;
};

void Ran(std::function<void(std::string)> done, std::string code) { done(std::move(code)); }
void Answered(std::function<void(int, std::string)> done, int status, std::string body) { done(status, std::move(body)); }

bool QaSwitch(const char* name) {
#if !defined(OFFICIAL_BUILD)
  const base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  return command_line->HasSwitch("use-mock-keychain") && command_line->HasSwitch(name);
#else
  return false;
#endif
}
constexpr char kQaSwitch[] = "crescent-plan-end-qa";                // the file of commands; `<file>.trace` is written
constexpr char kQaStatusSwitch[] = "crescent-plan-end-qa-status";  // a status to answer every request with, in place of the service
base::FilePath QaPath(const char* name) { return base::CommandLine::ForCurrentProcess()->GetSwitchValuePath(name); }

}  // namespace

PlanEnd* PlanEnd::Get() {
  static base::NoDestructor<PlanEnd> instance;
  return instance.get();
}

PlanEnd::PlanEnd() : files_(base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN})) {}
PlanEnd::~PlanEnd() = default;

void PlanEnd::Start() {
  if (started_) return;
  started_ = true;
  const base::RepeatingClosure touched = base::BindRepeating(&PlanEnd::Touched, base::Unretained(this));
  move_subscription_ = hosted_move::HostedMove::Get()->Subscribe(touched);
  join_subscription_ = DesktopSyncJoin::Get()->Subscribe(touched);
  sync_subscription_ = mac_sync::MacSync::Get()->Subscribe(touched);
  hub_subscription_ = phone_sync::PhoneSync::Get()->Subscribe(touched);
  share_subscription_ = phone_sync::ShareStore::Get()->Subscribe(base::BindRepeating(
      [](PlanEnd* self, phone_sync::ShareStore::Change) {
        self->ReadName();
        self->Touched();
      },
      base::Unretained(this)));
  phone_sync::ShareStore::Get()->EnsureLoaded();
  ReadName();
  windows_.Observe(GlobalBrowserCollection::GetInstance());
  StartQa();
  engine_.Start();
  engine_.Tick();  // what was kept is told at once: a browser that was blocked is covered from its first window
}

void PlanEnd::WindowOpened(Profile* profile) {
  if (!started_ || !profile || profile->GetUserData(kWatchedKey)) return;
  cloud::CloudAccount* account = cloud::CloudAccount::ForProfile(profile);
  if (!account) return;
  auto watched = std::make_unique<Watched>();
  watched->subscription = account->Subscribe(base::BindRepeating(&PlanEnd::Touched, base::Unretained(this)));
  profile->SetUserData(kWatchedKey, std::move(watched));
  PrefService* local = Local();
  // (Only a session that was never read: a Profile whose session is in memory is left alone.)
  if (local && local->GetDict(kProfileAccountsPref).FindString(profile->GetPath().BaseName().AsUTF8Unsafe()) && account->View().kind == cloud::AccountView::Kind::kLoading) {
    account->Refresh();
  }
  Touched();
}

void PlanEnd::Touched() { engine_.Touched(); }
void PlanEnd::Tick() { engine_.Tick(); }

void PlanEnd::OnBrowserActivated(BrowserWindowInterface* browser) {
  ReadName();
  engine_.Focused();
}

// What this Mac is called to the person's other devices: the name typed in Settings, else the computer's own.
void PlanEnd::ReadName() {
  const phone_sync::ShareStore* share = phone_sync::ShareStore::Get();
  if (!share->loaded()) return;
  std::string name = phone_sync::SanitizeDeviceName(share->settings().name);
  if (name.empty()) name = phone_sync::SanitizeDeviceName(ComputerName());
  name_ = name.empty() ? std::string(CRESCENT_COMPUTER) : name;
}

// ---- the account ----
Account PlanEnd::account() {
  const std::vector<SignedInProfile> signed_in = SignedIn();
  if (!signed_in.empty()) {
    std::vector<std::string> ids;
    for (const SignedInProfile& one : signed_in) ids.push_back(one.account);
    const std::string id = hosted_move::PickAccount(ids, std::string());
    if (!id.empty()) {
      // The Profile that has been speaking goes on while it is signed in; else the first by folder, whatever order they were loaded in.
      const SignedInProfile* speaker = &signed_in.front();
      for (const SignedInProfile& one : signed_in) {
        if (one.profile == speaker_) {
          speaker = &one;
          break;
        }
        if (one.profile < speaker->profile) speaker = &one;
      }
      speaker_ = speaker->profile;
      return {id, speaker_.BaseName().AsUTF8Unsafe()};
    }
  }
  speaker_.clear();
  if (QaSwitch(kQaStatusSwitch)) return {kQaAccount, kQaAccount};
  if (!signed_in.empty()) return {};
  // Nothing can be asked as an account whose Profile is not loaded, but what was last read for it is shown.
  const std::string recorded = hosted_move::PickAccount(RecordedAccounts(), std::string());
  return recorded.empty() ? Account() : Account{recorded, "recorded"};
}

bool PlanEnd::StillSignedIn(const std::string& account) {
  for (const SignedInProfile& one : SignedIn()) {
    if (one.account == account) return true;
  }
  const std::vector<std::string> recorded = RecordedAccounts();
  return std::find(recorded.begin(), recorded.end(), account) != recorded.end() || (account == kQaAccount && QaSwitch(kQaStatusSwitch));
}

// ---- the facts ----
Here PlanEnd::here(const std::string& account) {
  Here here;
  PrefService* local = Local();
  if (!local) return here;
  here.name = name_;
  here.hub_move = cloud::CloudAccount::HubMoveUnderWay();
  const std::string relationship = cloud::CloudAccount::HostedRelationshipOf(account);
  const cloud::SlotRef ref = cloud::AccountSlot(local, account, relationship);
  here.cloud_computer = cloud::IsMine(ref.kind) && ref.slot.relationship == relationship && cloud::SlotJoined(ref.slot);
  here.hosts_hub = local->GetString(kHubOwnerPref) == account;
  here.hub_running = phone_sync::PhoneSync::Get()->view().kind == phone_sync::View::Kind::kOn;
  if (DesktopSyncJoin* join = DesktopSyncJoin::Get(); join->account_relationship() == relationship) {
    const DesktopSyncJoin::View sync = join->view();
    if (sync.hosted) {
      here.open_vault = sync.vault;
      // Said by the join's own requests, or by the last round of the sync loop.
      here.plan_inactive = sync.hosted_stopped == kPlanInactive || mac_sync::MacSync::Get()->view().error == kPlanInactive;
    }
  }
  hosted_move::HostedMove* moves = hosted_move::HostedMove::Get();
  here.move.kept = moves->UnderWay();
  const base::DictValue& record = local->GetDict(kHostedMovePref);
  if (StrOf(record, "account") == account) {
    const hosted_move::View& move = moves->view();
    here.move.direction = StrOf(record, "direction");
    // Which move this is: the driver's id comes only once the move is booked, the record's stamp is there from the start.
    here.move.id = here.move.direction + ":" + StrOf(record, "stamp");
    here.move.state = move.state;
    here.move.problem = move.problem;
    here.move.can_cancel = move.can_cancel;
    here.move.need_bytes = move.need_bytes;
    here.move.free_bytes = move.free_bytes;
  }
  return here;
}

// ---- the account service, the disk and the move ----
void PlanEnd::Send(const std::string& method, const std::string& path, const std::string& body, std::function<void(int, std::string)> done) {
  if (QaSwitch(kQaStatusSwitch)) {
    files_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce([](base::FilePath file) {
                                         std::string text;
                                         return base::ReadFileToString(file, &text) ? std::optional<std::string>(std::move(text)) : std::nullopt;
                                       }, QaPath(kQaStatusSwitch)),
                                       base::BindOnce([](std::function<void(int, std::string)> done, std::optional<std::string> text) {
                                         done(text ? 200 : 0, text.value_or(std::string()));
                                       }, std::move(done)));
    return;
  }
  ProfileManager* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  Profile* profile = manager && !speaker_.empty() ? manager->GetProfileByPath(speaker_) : nullptr;
  cloud::CloudAccount* acting = profile ? cloud::CloudAccount::ForProfile(profile) : nullptr;
  if (!acting) {
    done(0, std::string());
    return;
  }
  acting->PlanEndCall(method, path, body, base::BindOnce(&Answered, std::move(done)));
}

void PlanEnd::Measure(std::function<void(int64_t, int64_t)> done) {
  base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE}, base::BindOnce(&hosted_move::VolumeFreeBytes, UserData()),
                                               base::BindOnce(&PlanEnd::MeasureLibrary, base::Unretained(this), std::move(done)));
}

// The library's size from a signed status asked for now, through this computer's open pairing with Crescent Cloud.
void PlanEnd::MeasureLibrary(std::function<void(int64_t, int64_t)> done, int64_t free_bytes) {
  DesktopSyncJoin* join = DesktopSyncJoin::Get();
  const Account speaking = account();
  if (!speaking.id.empty() && join->account_relationship() == cloud::CloudAccount::HostedRelationshipOf(speaking.id) && join->view().hosted) {
    const bool queued = join->PostToReplica<std::string>(
        base::BindOnce([](SyncReplicaService* service, base::FilePath) { return service->HubCall("GET", "/v2/status", std::string()); }),
        base::BindOnce([](std::function<void(int64_t, int64_t)> done, int64_t free_bytes, std::string answer) { done(LibraryBytes(answer), free_bytes); }, done, free_bytes));
    if (queued) return;
  }
  done(-1, free_bytes);
}

void PlanEnd::StartHome(int64_t choice_version, std::function<void(std::string)> done) {
  hosted_move::HostedMove::Get()->StartHome(choice_version, base::BindOnce(&Ran, std::move(done)));
}
void PlanEnd::StartUpload(std::function<void(std::string)> done) { hosted_move::HostedMove::Get()->StartUpload(base::BindOnce(&Ran, std::move(done))); }
void PlanEnd::CancelMove() { hosted_move::HostedMove::Get()->Cancel(); }
void PlanEnd::RetryMove() { hosted_move::HostedMove::Get()->Retry(); }

// ---- what is kept, the clock and the screens ----
std::string PlanEnd::Load() {
  PrefService* local = Local();
  return local ? local->GetString(kPlanEndPref) : std::string();
}
void PlanEnd::Save(const std::string& text) {
  PrefService* local = Local();
  if (!local) return;
  local->SetString(kPlanEndPref, text);
  local->CommitPendingWrite();
}
int64_t PlanEnd::Now() { return (base::TimeTicks::Now() - base::TimeTicks()).InMilliseconds(); }
void PlanEnd::Wake(int64_t delay_ms) {
  wake_.Start(FROM_HERE, base::Milliseconds(std::max<int64_t>(delay_ms, 0)), base::BindOnce(&PlanEnd::Tick, base::Unretained(this)));
}
void PlanEnd::ViewChanged() { callbacks_.Notify(); }

// ---- the person's choices ----
namespace {
// The engine keeps its callbacks as std::function, which must be copyable.
Engine::Done Once(PlanEnd::Done done) {
  auto held = std::make_shared<PlanEnd::Done>(std::move(done));
  return [held](std::string code) {
    if (*held) std::move(*held).Run(std::move(code));
  };
}
}  // namespace

bool PlanEnd::Pretend(Done& done) {
  if (!shown_) return false;
  if (done) std::move(done).Run(std::string());
  return true;
}
void PlanEnd::Claim(Done done) {
  if (!Pretend(done)) engine_.Claim(Once(std::move(done)));
}
void PlanEnd::Retarget(const std::string& computer, Done done) {
  if (!Pretend(done)) engine_.Retarget(computer, Once(std::move(done)));
}
void PlanEnd::SpaceCheck(bool later, Done done) {
  if (!Pretend(done)) engine_.SpaceCheck(later, Once(std::move(done)));
}
void PlanEnd::CancelPlan(Done done) {
  if (!Pretend(done)) engine_.CancelPlan(Once(std::move(done)));
}
void PlanEnd::ResumePlan(Done done) {
  if (!Pretend(done)) engine_.ResumePlan(Once(std::move(done)));
}
void PlanEnd::Read() {
  if (!shown_) engine_.Read();
}
void PlanEnd::SignOut() {
  if (shown_) return;
  ProfileManager* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  Profile* profile = manager && !speaker_.empty() ? manager->GetProfileByPath(speaker_) : nullptr;
  cloud::CloudAccount* account = profile ? cloud::CloudAccount::ForProfile(profile) : nullptr;
  // (A Mac that hosts the account's Hub cannot sign out; it is not blocked, for the library is on it.)
  if (account && account->SignOutBlockedText().empty()) account->SignOut();
}

// ---- QA ----
void PlanEnd::StartQa() {
  if (!QaSwitch(kQaSwitch)) return;
  qa_timer_.Start(FROM_HERE, base::Seconds(1), base::BindRepeating(&PlanEnd::QaPoll, base::Unretained(this)));
}

void PlanEnd::QaPoll() {
  files_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce([](base::FilePath file) {
                                       std::string text;
                                       if (!base::ReadFileToString(file, &text)) return std::string();
                                       base::DeleteFile(file);
                                       return text;
                                     }, QaPath(kQaSwitch)),
                                     base::BindOnce(&PlanEnd::OnQa, base::Unretained(this)));
}

PlanEnd::Done PlanEnd::QaDone(const char* command) {
  return base::BindOnce(
      [](PlanEnd* self, std::string command, std::string code) {
        self->Trace(base::WriteJson(base::DictValue().Set("event", "choice").Set("command", command).Set("code", code)).value_or("{}"));
      },
      base::Unretained(this), std::string(command));
}

void PlanEnd::OnQa(std::string text) {
  for (const QaCommand& command : ParseQa(text)) {
    switch (command.kind) {
      case QaCommand::Kind::kClaim: Claim(QaDone("claim")); break;
      case QaCommand::Kind::kRetarget: Retarget(command.computer, QaDone("retarget")); break;
      case QaCommand::Kind::kLater: SpaceCheck(/*later=*/true, QaDone("later")); break;
      case QaCommand::Kind::kRetry: SpaceCheck(/*later=*/false, QaDone("retry")); break;
      case QaCommand::Kind::kCancelPlan: CancelPlan(QaDone("cancelplan")); break;
      case QaCommand::Kind::kResume: ResumePlan(QaDone("resume")); break;
      case QaCommand::Kind::kRead: engine_.Read(); break;
      case QaCommand::Kind::kShow:  // "off", like a name there is no case of, goes back to the real one
        shown_ = QaShown(command.shown);
        Trace(base::WriteJson(base::DictValue().Set("event", "show").Set("case", command.shown).Set("drawn", shown_.has_value())).value_or("{}"));
        callbacks_.Notify();
        break;
    }
  }
}

// Ids, codes and numbers (the engine writes no name, token or address into a line).
void PlanEnd::Trace(const std::string& line) {
  if (!QaSwitch(kQaSwitch)) return;
  files_->PostTask(FROM_HERE, base::BindOnce(
                                  [](base::FilePath path, std::string line) {
                                    base::File out(path.AddExtensionASCII("trace"), base::File::FLAG_OPEN_ALWAYS | base::File::FLAG_APPEND);
                                    if (!out.IsValid()) return;
                                    const std::string text = line + "\n";
                                    out.WriteAtCurrentPos(base::as_byte_span(text));
                                  },
                                  QaPath(kQaSwitch), line));
}

}  // namespace crescent::plan_end
