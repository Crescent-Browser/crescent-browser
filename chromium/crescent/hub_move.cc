// Copyright 2026 Crescent Authors. MIT License.
// Moving the Hub from one computer to another: both computers, restartable (docs/design/hub-switch.md; hub_move.h). The rules are hub_move_policy.h's; this file asks the account service, the
// Hub and the replica, and writes the files, each step safe to repeat.
#include "crescent/hub_move.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <optional>
#include <set>
#include <utility>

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
#include "base/strings/stringprintf.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/uuid.h"
#include "build/build_config.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profile_attributes_entry.h"
#include "chrome/browser/profiles/profile_attributes_storage.h"
#include "chrome/browser/profiles/profile_manager.h"
#include "chrome/browser/profiles/profile_window.h"
#include "chrome/common/chrome_paths.h"
#include "components/os_crypt/async/browser/os_crypt_async.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "components/prefs/pref_service.h"
#include "crescent/cloud_account.h"
#include "crescent/desktop_sync_join.h"
#include "crescent/held_folders.h"
#include "crescent/hub_move_files.h"
#include "crescent/keychain_retry.h"
#include "crescent/mac_sync.h"
#include "crescent/phone_sync.h"
#include "crescent/phone_sync_files.h"
#include "crescent/phone_sync_model.h"
#include "crescent/private_folder.h"
#include "crescent/profile_delete_policy.h"
#include "crescent/replica_slots_prefs.h"
#include "crescent/sync_network.h"
#include "crescent/sync_replica_service.h"
#include "crescent/wifi_info.h"
#include "crescent/workspace_prefs.h"

namespace crescent::hub_move {

struct LocalProfiles {
  bool links_read = false;
  std::set<std::string> linked;      // local folders linked to a Hub Profile
  std::vector<std::string> kept;     // kept-apart.json
};

namespace {

constexpr const char* kStagedComplete = mac_sync::kStagedCompleteFile;  // written last into the staged Hub folder: the folder is whole
constexpr double kPrepareGiveUpSeconds = 180;          // B: getting its own Profiles level before the freeze
constexpr double kConfirmWaitSeconds = 600;            // B: the confirmation was left open
constexpr double kFrozenNoOfferSeconds = 60;           // A: frozen, and the account service has not been reached to offer: the Hub is let go again
constexpr int kPollFailuresGiveUp = 180;               // B: ticks of 1 s in which A does not answer while it waits for the offer
constexpr int kHistoryFailuresGiveUp = 180;            // B: ticks of 1 s in which its own stores cannot be read for hosted history (its pairing not open yet, or unreadable)

double Now() { return base::Time::Now().InSecondsFSinceUnixEpoch(); }
int64_t NowMs() { return base::Time::Now().InMillisecondsSinceUnixEpoch(); }

std::string Stamp() {
  base::Time::Exploded now;
  base::Time::Now().UTCExplode(&now);
  return base::StringPrintf("%04d%02d%02d-%02d%02d%02d", now.year, now.month, now.day_of_month, now.hour, now.minute, now.second);
}

std::optional<base::DictValue> ReadDict(const std::string& text) { return base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC); }
std::string Write(const base::DictValue& dict) { return base::WriteJson(dict).value_or("{}"); }
std::string StrOf(const base::DictValue& dict, const char* key) {
  const std::string* value = dict.FindString(key);
  return value ? *value : std::string();
}

// What a signed call to the Hub answered: DesktopReplica::HubCall's {"status","body"}.
struct Call {
  int status = 0;
  base::DictValue body;
  std::string error;  // the body's `error`, or the call's own (UNAVAILABLE, NOT_READY)
  std::string reason;  // the body's `reason` (NOT_READY from begin)
};
Call ParseCall(const std::string& text) {
  Call call;
  const auto parsed = ReadDict(text);
  if (!parsed) return call;
  call.status = parsed->FindInt("status").value_or(0);
  if (const base::DictValue* body = parsed->FindDict("body")) {
    call.body = body->Clone();
    call.error = StrOf(*body, "error");
    call.reason = StrOf(*body, "reason");
  }
  if (call.error.empty()) call.error = StrOf(*parsed, "error");
  return call;
}

bool AnswerOk(const std::string& text) {
  const auto parsed = ReadDict(text);
  return parsed && parsed->FindBool("ok").value_or(false);
}
std::string AnswerError(const std::string& text) {
  const auto parsed = ReadDict(text);
  const std::string code = parsed ? StrOf(*parsed, "error") : std::string();
  return code.empty() ? "UNAVAILABLE" : code;
}

base::FilePath UserDataDirectory() {
  base::FilePath path;
  base::PathService::Get(chrome::DIR_USER_DATA, &path);
  return path;
}

// A port this computer's Hub will listen on: bound once and let go (the Hub's start tries the port in its `port` file first).
int ReservePort() {
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return 0;
  sockaddr_in address = {};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_ANY);
  address.sin_port = 0;
  int port = 0;
  if (bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0) {
    socklen_t length = sizeof(address);
    if (getsockname(fd, reinterpret_cast<sockaddr*>(&address), &length) == 0) port = ntohs(address.sin_port);
  }
  close(fd);
  return port;
}

// ---- What B's staging task needs and gives (on the replica's own sequence) ----
struct StageInput {
  std::string move_id;
  base::FilePath staged;      // <user data>/Crescent Sync.staged-<id>
  std::string moves_json;     // the hub.move records A offered
  std::string host_devices;   // A's devices.json text, "" when none
  std::string host_deleted;   // A's deleted-profiles.json text, "" when none
  std::string from_device;    // A's device id (the `from` of the record)
  std::string from_name;      // what A is called
  int port = 0;
  std::set<std::string> gone_folders;  // linked folders that are no Profile here any more (hub_move_policy.h: GoneFolders)
};

// Every store this computer has of the replica's vault (on the replica's sequence): whether one shows it has been on Crescent Cloud.
std::optional<bool> HistoryTask(base::FilePath root, SyncReplicaService* service, base::FilePath) {
  const auto answer = ReadDict(service->HostedHistory(HubStoreFolders(root)));
  if (!answer || !answer->FindBool("ok").value_or(false)) return std::nullopt;
  return answer->FindBool("hosted");
}

std::string StageTask(StageInput in, SyncReplicaService* service, base::FilePath client_dir) {
  // Before anything is copied.
  const std::optional<bool> history = HistoryTask(in.staged.DirName(), service, client_dir);
  if (!history) return "STORE_UNAVAILABLE";
  if (*history) return "HOSTED";
  // One more pull: A is frozen, so this computer's journal is level with the checkpoint's head when it completes.
  const std::string pulled = service->Pull(5);
  if (!AnswerOk(pulled)) return AnswerError(pulled);
  base::DeletePathRecursively(in.staged);  // a staged folder of an earlier try is not reused
  const std::string staged = service->StageHub(in.staged, in.moves_json);
  if (!AnswerOk(staged)) {
    const auto refusal = ReadDict(staged);
    const std::string code = refusal && StrOf(*refusal, "reason") == "hosted" ? "HOSTED" : AnswerError(staged);
    base::DeletePathRecursively(in.staged);
    return code;
  }
  const auto staged_answer = ReadDict(staged);
  const std::string own_device = staged_answer ? StrOf(*staged_answer, "device") : std::string();
  HubRecords records;
  records.client_dir = client_dir;
  records.links_json = service->Links();
  records.gone_folders = in.gone_folders;
  records.devices = in.host_devices;
  records.deleted = in.host_deleted;
  records.own_device = own_device;
  records.previous_hub = in.from_device;
  records.previous_name = in.from_name;
  records.port = in.port;
  if (!WriteStagedHubRecords(in.staged, records)) {
    base::DeletePathRecursively(in.staged);
    return "STORE_UNAVAILABLE";
  }
  return std::string();
}

// The ids of the folders a Profile of this browser has, with the name each is shown by.
std::string ProfileNameOfFolder(const std::string& folder) {
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (!manager) return folder;
  const base::FilePath path = UserDataDirectory().AppendASCII(folder);
  if (auto* entry = manager->GetProfileAttributesStorage().GetProfileAttributesWithPath(path)) {
    const std::string name = base::UTF16ToUTF8(entry->GetLocalProfileName());
    if (!name.empty()) return name;
  }
  return folder;
}

// What the confirmation needs of this computer's Profiles from the pairing: the local folders linked to a Hub Profile, and the ones the person kept on this computer only.
LocalProfiles ReadLocalProfiles(SyncReplicaService* service, base::FilePath client_dir) {
  LocalProfiles out;
  if (const auto text = phone_sync::ReadSyncFile(client_dir.AppendASCII("kept-apart.json")); text && !text->empty()) {
    const auto parsed = ReadDict(*text);
    if (const base::ListValue* list = parsed ? parsed->FindList("folders") : nullptr) {
      for (const base::Value& value : *list) {
        if (value.is_string() && IsPlainFolderName(value.GetString())) out.kept.push_back(value.GetString());
      }
    }
  }
  if (const auto links = ReadDict(service->Links()); links && links->FindBool("ok").value_or(false)) {
    out.links_read = true;
    if (const base::ListValue* list = links->FindList("links")) {
      for (const base::Value& value : *list) {
        if (const base::DictValue* one = value.GetIfDict()) {
          const std::string local = StrOf(*one, "local");
          if (!local.empty()) out.linked.insert(local);
        }
      }
    }
  }
  return out;
}

// What the first look of a move reads off this computer (blocking).
struct PrepareResult {
  bool host_data = false;
  int port = 0;
  std::vector<std::string> hosts;
};
PrepareResult PrepareTask(base::FilePath root) {
  // A computer that holds a Hub's files of its own cannot be made a Hub from a joined computer's (it would write over them).
  PrepareResult result;
  // Only a Hub's stores count: a `Crescent Sync/` holding record files alone (an earlier build left some on joined computers) is set aside by the swap (kSetStaleAside).
  result.host_data = base::PathExists(root.AppendASCII(kHubFolder).AppendASCII("hub.sqlite")) || base::PathExists(root.AppendASCII(kHubFolder).AppendASCII("device.sqlite"));
  result.port = ReservePort();
  result.hosts = LanHosts();
  if (result.hosts.size() > 7) result.hosts.resize(7);
  return result;
}

// ---- What A's demote needs on disk (all of it on the move's own blocking sequence) ----
struct DemoteFileInput {
  base::FilePath root;
  std::string move_id, stamp, account, relationship;
  std::string record_json, host, links_json;
  int port = 0;
  scoped_refptr<os_crypt_async::Encryptor> encryptor;
};

bool DemoteFileStep(DemoteStep step, const DemoteFileInput& in) {
  const base::FilePath hub = in.root.AppendASCII(kHubFolder);
  const base::FilePath staging = in.root.AppendASCII(StagedClientFolder(in.move_id));
  const base::FilePath client = in.root.AppendASCII(ClientFolderOf(in.account));
  switch (step) {
    case DemoteStep::kStageClient: {
      // Made in a folder of its own and named only when it is whole, so that a staging folder that exists is a complete one (a crash in the middle leaves only the partial folder, which is
      // removed and made again from its start).
      const base::FilePath partial = in.root.AppendASCII(StagedClientFolder(in.move_id) + ".partial");
      base::DeletePathRecursively(partial);
      if (!base::PathExists(hub) || !ReadDict(in.record_json)) return false;
      const std::optional<std::string> links = LinksOfHub(in.root);
      if (!links) return false;
      const std::string answer = StageReplicaFromHub(hub, partial, in.encryptor, in.record_json, in.host, in.port, *links);
      if (!AnswerOk(answer) || !FinishStagedClient(hub, partial, staging, in.root, in.relationship)) {
        base::DeletePathRecursively(partial);
        return false;
      }
      return true;
    }
    case DemoteStep::kCopyRecords:
      return CopyHubRecords(hub, staging);
    case DemoteStep::kPlaceClient:
      return PlaceStagedClient(staging, client);
    case DemoteStep::kSetHubAside:
      return SetHubAside(hub, in.root.AppendASCII(RetiredHubFolder(in.stamp)));
    default:
      return true;
  }
}

}  // namespace

HubMove* HubMove::Get() {
  static base::NoDestructor<HubMove> instance;
  return instance.get();
}

HubMove::HubMove()
    : runner_(base::ThreadPool::CreateSequencedTaskRunner({base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN})) {}
HubMove::~HubMove() = default;

// ---- The record ----
void HubMove::EnsureLoaded() {
  if (loaded_) return;
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!local) return;
  loaded_ = true;
  record_ = local->GetDict(kHubMovePref).Clone();
  Refresh();
}
std::string HubMove::Str(const char* key) const { return StrOf(record_, key); }
int64_t HubMove::Int(const char* key) const { return static_cast<int64_t>(record_.FindDouble(key).value_or(0)); }
bool HubMove::Flag(const char* key) const { return record_.FindBool(key).value_or(false); }
void HubMove::Put(const char* key, base::Value value) { record_.Set(key, std::move(value)); }

void HubMove::Save(base::OnceClosure then) {
  auto* local = g_browser_process ? g_browser_process->local_state() : nullptr;
  if (!local) {
    if (then) std::move(then).Run();
    return;
  }
  local->SetDict(kHubMovePref, record_.Clone());
  QaTrace(base::DictValue().Set("event", "state").Set("role", Str("role")).Set("state", Str("state")).Set("moveId", Str("moveId")));
  // The step that follows may be a request that cannot be taken back (an offer, an accept): the record is on disk first.
  local->CommitPendingWrite(std::move(then));
  Refresh();
}

void HubMove::ClearRecord() {
  record_ = Dict();
  busy_ = false;
  offline_ = false;
  polls_failed_ = 0;
  staging_tries_ = 0;
  flush_asked_ = false;
  added_.clear();
  opened_.clear();
  hub_stopped_ = false;
  replica_closed_ = false;
  finishing_ = false;
  made_record_ = history_checked_ = ask_before_accept_ = false;
  history_failures_ = 0;
  last_cancel_ms_ = last_accept_ms_ = 0;
  if (auto* local = g_browser_process ? g_browser_process->local_state() : nullptr) {
    local->ClearPref(kHubMovePref);
    local->CommitPendingWrite();
  }
  timer_.Stop();
  Refresh();
}

void HubMove::Refresh() {
  const std::u16string failure = view_.failure, notice = view_.notice;
  view_ = View();
  view_.failure = failure;
  view_.notice = notice;
  if (HasRecord()) {
    view_.active = true;
    view_.from = Str("role") == "from";
    if (view_.from) {
      view_.text = offline_ ? base::UTF8ToUTF16(std::string(kHubFinishingText)) : base::UTF8ToUTF16(HubMovingText(Str("peerName")));
    } else {
      ToState state = ToState::kPreparing;
      ParseToState(Str("state"), &state);
      view_.text = base::UTF8ToUTF16(ProgressText(state));
      view_.may_cancel = MayCancel(state);
    }
  }
  Notify();
}

void HubMove::SetNotice(const std::u16string& text) {
  view_.notice = text;
  Notify();
}
void HubMove::DismissNotice() {
  view_.notice.clear();
  Notify();
}
void HubMove::DismissFailure() {
  view_.failure.clear();
  Notify();
}

void HubMove::EnsureTimer() {
  if (!timer_.IsRunning()) timer_.Start(FROM_HERE, base::Seconds(1), base::BindRepeating(&HubMove::Tick, base::Unretained(this)));
}

void HubMove::Tick() {
  EnsureLoaded();
  if (!HasRecord()) {
    timer_.Stop();
    return;
  }
  if (busy_) return;
  if (Str("role") == "from") TickFrom();
  else TickTo();
}

cloud::CloudAccount* HubMove::SignedInAccount() const {
  const std::vector<base::FilePath> paths = cloud::CloudAccount::SignedInPaths();
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  if (paths.size() != 1 || !manager) return nullptr;
  Profile* profile = manager->GetProfileByPath(paths[0]);
  return profile ? cloud::CloudAccount::ForProfile(profile) : nullptr;
}

void HubMove::Ask(const std::string& body, base::OnceCallback<void(cloud::HubMoveAnswer)> done) {
  cloud::CloudAccount* account = SignedInAccount();
  if (!account) {
    std::move(done).Run(cloud::HubMoveAnswer());
    return;
  }
  account->HubMoveCall(body, base::BindOnce([](base::OnceCallback<void(cloud::HubMoveAnswer)> done, int status, std::string text) {
    std::move(done).Run(cloud::ParseHubMoveAnswer(status, text));
  }, std::move(done)));
}

hub_move::Account HubMove::FactsOf(const cloud::HubMoveAnswer& answer) const {
  hub_move::Account facts;
  facts.answered = answer.row;
  if (!answer.row) return facts;
  const std::string relationship = Str("relationship");
  const bool ours = relationship.empty() || answer.relationship == relationship;
  facts.host = answer.role == "host" && ours;
  facts.client = answer.role == "client" && ours;
  facts.same_move = !answer.move_id.empty() && answer.move_id == Str("moveId");
  facts.pending_mine = facts.same_move && answer.move_to == "this";
  facts.pending_other = !answer.move_id.empty() && !facts.pending_mine;
  return facts;
}

// ---- QA (never in a released build) ----
namespace {
bool QaOn() {
#if !defined(OFFICIAL_BUILD)
  const base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  return command_line->HasSwitch("use-mock-keychain") && command_line->HasSwitch("crescent-hub-move-qa");
#else
  return false;
#endif
}
}  // namespace

void HubMove::StartQa() {
  if (!QaOn() || qa_timer_.IsRunning()) return;
  qa_timer_.Start(FROM_HERE, base::Seconds(1), base::BindRepeating(&HubMove::QaPoll, base::Unretained(this)));
}

void HubMove::QaTrace(base::DictValue event) {
  if (!QaOn()) return;
  const base::FilePath file = base::CommandLine::ForCurrentProcess()->GetSwitchValuePath("crescent-hub-move-qa");
  runner_->PostTask(FROM_HERE, base::BindOnce(
                                   [](base::FilePath path, std::string line) {
                                     base::File out(path.AddExtensionASCII("trace"), base::File::FLAG_OPEN_ALWAYS | base::File::FLAG_APPEND);
                                     if (!out.IsValid()) return;
                                     const std::string text = line + "\n";
                                     out.WriteAtCurrentPos(base::as_byte_span(text));
                                   },
                                   file, Write(event)));
}

void HubMove::QaPoll() {
  const base::FilePath file = base::CommandLine::ForCurrentProcess()->GetSwitchValuePath("crescent-hub-move-qa");
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce([](base::FilePath file) {
        std::string text;
        if (!base::ReadFileToString(file, &text)) return std::string();
        base::DeleteFile(file);
        return text;
      }, file),
      base::BindOnce(
          [](base::WeakPtr<HubMove> self, std::string text) {
            if (!self || text.empty()) return;
            if (text.find("check") != std::string::npos) {
              self->Check(base::BindOnce([](base::WeakPtr<HubMove> self, Plan plan) {
                if (!self) return;
                base::ListValue add, kept, follow;
                for (const auto& name : plan.to_add) add.Append(name);
                for (const auto& name : plan.kept_here) kept.Append(name);
                for (const auto& name : plan.cannot_follow) follow.Append(name);
                self->QaTrace(base::DictValue().Set("event", "plan").Set("ok", plan.ok).Set("error", plan.error).Set("toAdd", std::move(add)).Set("keptHere", std::move(kept)).Set("cannotFollow", std::move(follow)));
              }, self));
            } else if (text.find("confirm") != std::string::npos) {
              self->Confirm();
            } else if (text.find("cancel") != std::string::npos) {
              self->Cancel();
            }
          },
          weak_.GetWeakPtr()));
}

// ---- At launch ----
void HubMove::Resume() {
  EnsureLoaded();
  StartQa();
  if (!HasRecord()) return;
  auto* phone = phone_sync::PhoneSync::Get();
  const std::string role = Str("role");
  if (role == "from") {
    FromState state = FromState::kPrepared;
    ParseFromState(Str("state"), &state);
    phone->SetMoveHold(state != FromState::kPrepared);  // its rounds stay quiet from the first moment: the store's own freeze is read back when the Hub has started
  } else if (role == "to") {
    ToState state = ToState::kPreparing;
    ParseToState(Str("state"), &state);
    if (state == ToState::kPreparing || state == ToState::kCopying) {
      // B quit before the freeze: nothing was taken from the Hub, and its prepared move ends by itself (or by the call below once the pairing is open).
      Abandon("CANCELLED", false);
      EnsureTimer();
      return;
    }
    // A record written before `accepting` was kept cannot say whether its accept left: it is taken as one that may have been sent.
    if (state == ToState::kStaged && !Flag("recordsAccept")) {
      state = ToState::kAccepting;
      Put("state", base::Value(std::string(ToName(state))));
      Save();
    }
    ask_before_accept_ = state == ToState::kAccepting;
    if (state == ToState::kWaiting || state == ToState::kStaging || state == ToState::kStaged || state == ToState::kAccepting) {
      mac_sync::MacSync::Get()->PauseForMove(true);
      OpenReplica();
    }
    if (state == ToState::kStaging) {  // a staging that was under way is made again from the status call
      Put("state", base::Value(std::string(ToName(ToState::kWaiting))));
    }
    if (state == ToState::kStaged) {
      // The staged folder is whole only when its last mark is there; otherwise it is made again.
      busy_ = true;
      const base::FilePath mark = UserData().AppendASCII(Str("staged")).AppendASCII(kStagedComplete);
      runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce([](base::FilePath mark) { return base::PathExists(mark); }, mark),
                                          base::BindOnce([](base::WeakPtr<HubMove> self, bool whole) {
                                            if (!self) return;
                                            self->busy_ = false;
                                            if (!whole) self->Put("state", base::Value(std::string(ToName(ToState::kWaiting))));
                                            self->Save();
                                          }, weak_.GetWeakPtr()));
    }
  }
  EnsureTimer();
  Refresh();
}

base::FilePath HubMove::UserData() const { return UserDataDirectory(); }

// ============================================================================================
// A: the computer that hosts the Hub
// ============================================================================================

void HubMove::OnHubMoveEvent(const std::string& json) {
  EnsureLoaded();
  const auto move = ReadDict(json);
  if (!move || move->empty()) {
    // The move ended in the Hub's own store (the device that asked for it called it off, or it was never taken on): a prepared one leaves nothing behind.
    if (HasRecord() && Str("role") == "from" && Str("state") == "prepared") {
      phone_sync::PhoneSync::Get()->SetMoveHold(false);
      ClearRecord();
    }
    return;
  }
  AdoptHubMove(*move);
}

void HubMove::AdoptHubMove(const base::DictValue& move) {
  const std::string state = StrOf(move, "state"), id = StrOf(move, "moveId");
  if (state != "prepared" && state != "frozen" && state != "offered" && state != "moved") return;
  if (!HasRecord() && state == "prepared" && cloud::CloudAccount::HostedMoveUnderWay()) {
    // While this computer's library moves to or from Crescent Cloud it is not handed to another computer: a move that froze nothing is turned down.
    phone_sync::PhoneSync::Get()->CallHub("moveAbort", Write(base::DictValue().Set("moveId", id)), base::BindOnce([](std::string) {}));
    return;
  }
  if (HasRecord()) {
    if (Str("role") != "from" || Str("moveId") != id) return;
    if (Str("state") == "prepared" && state == "frozen") {
      Put("state", base::Value("frozen"));
      Put("frozenAt", base::Value(Now()));
      Save();
    }
  } else {
    record_.Set("role", "from");
    record_.Set("moveId", id);
    record_.Set("state", state);
    record_.Set("seq", AdoptedSeq(state, move.FindDict("record") != nullptr));  // -1: an offer may have been made and its number is lost: a lookup gives the number to cancel with
    record_.Set("at", Now());
    record_.Set("frozenAt", Now());
    record_.Set("deadline", Now() + kOfferSeconds);
    record_.Set("stamp", Stamp());
    record_.Set("peerDevice", StrOf(move, "to"));
    record_.Set("peerName", StrOf(move, "name"));
    record_.Set("peerInstallation", StrOf(move, "installation"));
    if (const base::ListValue* routes = move.FindList("routes")) record_.Set("peerRoutes", routes->Clone());
    if (const base::DictValue* record = move.FindDict("record")) record_.Set("record", Write(*record));
    Save();
  }
  phone_sync::PhoneSync::Get()->SetMoveHold(state != "prepared");
  EnsureTimer();
}

void HubMove::OnHubStarted() {
  EnsureLoaded();
  phone_sync::PhoneSync::Get()->CallHub("moveStatus", "{}", base::BindOnce([](base::WeakPtr<HubMove> self, std::string answer) {
    if (!self) return;
    const auto parsed = ReadDict(answer);
    const base::DictValue* move = parsed ? parsed->FindDict("move") : nullptr;
    if (move && !move->empty()) {
      if (StrOf(*move, "state") == "prepared") {
        // A move that had only been prepared when this Hub stopped is let go (the device that asked says so itself, or asks again).
        phone_sync::PhoneSync::Get()->CallHub("moveAbort", Write(base::DictValue().Set("moveId", StrOf(*move, "moveId"))), base::BindOnce([](base::WeakPtr<HubMove> self, std::string) {
          if (!self) return;
          if (self->HasRecord() && self->Str("role") == "from" && self->Str("state") == "prepared") self->ClearRecord();
          phone_sync::PhoneSync::Get()->SetMoveHold(false);
        }, self));
        return;
      }
      self->AdoptHubMove(*move);
      return;
    }
    // The store has no move: whatever the record of a Hub that was being left says, the Hub is whole (it was let go and the browser stopped before it wrote that down).
    if (parsed && parsed->FindBool("ok").value_or(false) && self->HasRecord() && self->Str("role") == "from") {
      phone_sync::PhoneSync::Get()->SetMoveHold(false);
      self->ClearRecord();
    }
  }, weak_.GetWeakPtr()));
}

void HubMove::TickFrom() {
  FromState state = FromState::kPrepared;
  if (!ParseFromState(Str("state"), &state)) {
    ClearRecord();
    return;
  }
  switch (state) {
    case FromState::kPrepared:
      // A prepared move nobody went on with is dropped (the Hub drops its own when a device calls; this is for a Hub nobody calls), and so is one while the library moves to Crescent Cloud.
      if (Now() - record_.FindDouble("at").value_or(Now()) > kPreparedKeepSeconds || cloud::CloudAccount::HostedMoveUnderWay()) {
        busy_ = true;
        AbortOnHub(base::BindOnce([](base::WeakPtr<HubMove> self) {
          if (!self) return;
          phone_sync::PhoneSync::Get()->SetMoveHold(false);
          self->ClearRecord();
        }, weak_.GetWeakPtr()));
      }
      return;
    case FromState::kFrozen:
      if (Int("seq") == 0) {
        // No offer has a number yet: if one cannot be made soon, the move ends.
        CheckFrozen(Now() - record_.FindDouble("frozenAt").value_or(Now()) > kFrozenNoOfferSeconds);
      } else {
        SendCancel();  // an offer may have been sent: only a cancel ends it
      }
      return;
    case FromState::kOffered:
      if (NowMs() - last_lookup_ms_ >= kLookupSeconds * 1000) LookUp();
      return;
    case FromState::kCancelling:
      if (Flag("confirmed")) UnfreezeNow(true);
      else SendCancel();
      return;
    case FromState::kMoved:
      Demote();
      return;
  }
}

void HubMove::AbortOnHub(base::OnceClosure then) {
  phone_sync::PhoneSync::Get()->CallHub("moveAbort", Write(base::DictValue().Set("moveId", Str("moveId"))),
                                        base::BindOnce([](base::OnceClosure then, std::string) { std::move(then).Run(); }, std::move(then)));
}

void HubMove::CheckFrozen(bool give_up) {
  busy_ = true;
  phone_sync::PhoneSync::Get()->CallHub("moveStatus", "{}", base::BindOnce(&HubMove::OnFrozenStatus, weak_.GetWeakPtr(), give_up));
}

void HubMove::OnFrozenStatus(bool give_up, std::string answer) {
  busy_ = false;
  if (!HasRecord() || Str("role") != "from" || Str("state") != FromName(FromState::kFrozen)) return;
  const auto status = ReadDict(answer);
  FrozenFacts facts;
  facts.store_answered = status && status->FindBool("ok").value_or(false);
  if (facts.store_answered) {
    facts.offer_may_have_been_sent = status->FindBool("offerMayHaveBeenSent").value_or(true);
    facts.hosted_history = status->FindBool("hostedHistory").value_or(true);
  }
  facts.own_record = made_record_;
  facts.hosted_move = cloud::CloudAccount::HostedMoveUnderWay();
  facts.waited_too_long = give_up;
  switch (NextFrozen(facts)) {
    case FrozenAction::kWait:
      return;
    case FrozenAction::kOffer:
      FreezeAndOffer();
      return;
    case FrozenAction::kUnfreeze:
      Put("state", base::Value(std::string(FromName(FromState::kCancelling))));
      Put("confirmed", base::Value(true));
      Save();
      return;
    case FrozenAction::kCancel:
      SendCancel();
      return;
  }
}

// Frozen, no offer yet: make the checkpoint and the signed record, ask the account service for the number, write it down, offer.
void HubMove::FreezeAndOffer() {
  auto* phone = phone_sync::PhoneSync::Get();
  if (!phone->IdleForMove()) return;  // a send or a round that began before the freeze finishes first; the Hub's own writes are refused meanwhile
  busy_ = true;
  if (!Str("record").empty()) {  // the checkpoint and the record were made on an earlier look; only the account service had not answered
    Ask(cloud::HubMoveBody("lookup", "", "", "", 0), base::BindOnce(&HubMove::OnLookedUpForOffer, weak_.GetWeakPtr()));
    return;
  }
  phone->CallHub("moveFreeze", "{}", base::BindOnce(&HubMove::OnFrozen, weak_.GetWeakPtr()));
}

void HubMove::OnFrozen(std::string answer) {
  const auto parsed = ReadDict(answer);
  const base::DictValue* record = parsed && parsed->FindBool("ok").value_or(false) ? parsed->FindDict("record") : nullptr;
  if (!record) {
    // The Hub could not make its checkpoint: this move cannot be offered. Its store says whether an earlier try may have been.
    CheckFrozen(/*give_up=*/true);
    return;
  }
  made_record_ = true;
  Put("record", base::Value(Write(*record)));
  Ask(cloud::HubMoveBody("lookup", "", "", "", 0), base::BindOnce(&HubMove::OnLookedUpForOffer, weak_.GetWeakPtr()));
}

void HubMove::OnLookedUpForOffer(cloud::HubMoveAnswer answer) {
  if (!answer.row) {
    busy_ = false;  // no answer: it is asked again at the next look, until the Hub is let go
    return;
  }
  cloud::CloudAccount* account = SignedInAccount();
  if (answer.role != "host" || !answer.ready || answer.hosting != "personal" || answer.relationship.empty() || !account) {
    CheckFrozen(/*give_up=*/true);  // this computer is not the Hub the account service has: nothing is offered
    return;
  }
  // The number is written down before the offer is sent, so that a restart always knows which one to cancel.
  Put("relationship", base::Value(answer.relationship));
  Put("account", base::Value(account->AccountId()));
  Put("seq", base::Value(static_cast<double>(answer.move_seq + 1)));
  Save(base::BindOnce(&HubMove::Offer, weak_.GetWeakPtr()));
}

void HubMove::Offer() {
  const std::string body = cloud::HubMoveBody("offer", Str("relationship"), Str("peerInstallation"), Str("moveId"), Int("seq"));
  Ask(body, base::BindOnce(&HubMove::OnOffer, weak_.GetWeakPtr()));
}

void HubMove::OnOffer(cloud::HubMoveAnswer answer) {
  if (answer.status == 200 && answer.row && answer.move_id == Str("moveId")) {
    // The account service took the offer. The Hub learns it (B sees `offered` now), with what the new Hub keeps of this one.
    base::DictValue host;
    const base::FilePath dir = UserDataDirectory().AppendASCII(kHubFolder);
    runner_->PostTaskAndReplyWithResult(
        FROM_HERE,
        base::BindOnce([](base::FilePath dir) {
          // Small files: what each device called itself and the Profiles the person deleted. Not sent when they would not fit the Hub's record.
          base::DictValue host;
          for (const auto& [key, file] : {std::pair<const char*, const char*>{"devices", "devices.json"}, {"deleted", "deleted-profiles.json"}}) {
            const auto text = phone_sync::ReadSyncFile(dir.AppendASCII(file));
            if (text && !text->empty() && text->size() <= 32 * 1024) host.Set(key, *text);
          }
          return host;
        }, dir),
        base::BindOnce(&HubMove::Offered, weak_.GetWeakPtr()));
    return;
  }
  busy_ = false;
  if (OfferRefused(answer.status)) {
    // Refused before it could change anything (an old service answers 400 to the new actions; a stale session 401): the Hub is let go.
    Put("state", base::Value(std::string(FromName(FromState::kCancelling))));
    Put("confirmed", base::Value(true));
    Put("failure", base::Value("ACCOUNT_REFUSED"));
    Save();
  }
  // Anything else (409, a timeout, no answer, 5xx): an offer may exist. The state stays `frozen` with its number, and the next look cancels it.
}

void HubMove::Offered(base::DictValue host) {
  phone_sync::PhoneSync::Get()->CallHub(
      "moveOffered", Write(base::DictValue().Set("moveId", Str("moveId")).Set("host", std::move(host))), base::BindOnce([](base::WeakPtr<HubMove> self, std::string answer) {
        if (!self) return;
        self->busy_ = false;
        if (!AnswerOk(answer)) return;  // the state stays `frozen` with its number: the next look cancels the offer
        self->Put("state", base::Value(std::string(FromName(FromState::kOffered))));
        self->Put("deadline", base::Value(Now() + kOfferSeconds));
        self->offline_ = false;
        self->last_lookup_ms_ = NowMs();
        self->Save();
      }, weak_.GetWeakPtr()));
}

void HubMove::LookUp() {
  busy_ = true;
  last_lookup_ms_ = NowMs();
  Ask(cloud::HubMoveBody("lookup", "", "", "", 0), base::BindOnce(&HubMove::OnLookedUp, weak_.GetWeakPtr()));
}

void HubMove::OnLookedUp(cloud::HubMoveAnswer answer) {
  busy_ = false;
  offline_ = !answer.row;
  FromFacts facts;
  FromState state = FromState::kOffered;
  ParseFromState(Str("state"), &state);
  facts.state = state;
  facts.seq_recorded = Int("seq") != 0;
  facts.record_cached = !Str("record").empty();
  facts.deadline_passed = Now() > record_.FindDouble("deadline").value_or(0);
  facts.account = FactsOf(answer);
  const FromAction action = NextFrom(facts, Flag("confirmed"));
  if (action == FromAction::kDemote) MarkMoved();
  else if (action == FromAction::kCancel) SendCancel();
  else Refresh();
}

void HubMove::SendCancel() {
  // With no relationship or number (a record made again from the Hub's store) the account service is asked for them first: a cancel with the row's own number cancels whatever is pending.
  if (Str("state") != FromName(FromState::kCancelling)) {
    Put("state", base::Value(std::string(FromName(FromState::kCancelling))));
    Save();
  }
  if (NowMs() - last_cancel_ms_ < 5000) return;
  last_cancel_ms_ = NowMs();
  busy_ = true;
  if (Str("relationship").empty() || Int("seq") <= 0) {
    Ask(cloud::HubMoveBody("lookup", "", "", "", 0), base::BindOnce([](base::WeakPtr<HubMove> self, cloud::HubMoveAnswer answer) {
      if (!self) return;
      if (!answer.row) {
        self->busy_ = false;
        self->offline_ = true;
        self->Refresh();
        return;
      }
      if (answer.role == "client") {  // it was accepted
        self->OnLookedUp(std::move(answer));
        return;
      }
      if (self->Str("relationship").empty()) self->Put("relationship", base::Value(answer.relationship));
      if (self->Int("seq") <= 0) self->Put("seq", base::Value(static_cast<double>(std::max<int64_t>(answer.move_seq, 1))));
      self->last_cancel_ms_ = 0;
      self->busy_ = false;
      self->Save(base::BindOnce(&HubMove::SendCancel, self->weak_.GetWeakPtr()));
    }, weak_.GetWeakPtr()));
    return;
  }
  Ask(cloud::HubMoveBody("cancel", Str("relationship"), "", Str("moveId"), Int("seq")), base::BindOnce(&HubMove::OnCancel, weak_.GetWeakPtr()));
}

void HubMove::OnCancel(cloud::HubMoveAnswer answer) {
  busy_ = false;
  if (answer.status == 200 && answer.row) {
    offline_ = false;
    if (answer.move_id == Str("moveId")) {
      // Our own offer is still pending: this cancel was too old for it. Ask again with the row's number.
      Put("seq", base::Value(static_cast<double>(std::max<int64_t>(Int("seq"), answer.move_seq))));
      Save();
      last_cancel_ms_ = 0;
      return;
    }
    Put("confirmed", base::Value(true));
    Save();
    UnfreezeNow(true);
    return;
  }
  if (answer.status == 409 && answer.error == "not_owner") {
    // This computer no longer owns the Hub row: the accept won. The look says so.
    LookUp();
    return;
  }
  offline_ = true;  // no answer: no guess; the Hub stays frozen and the cancel is sent again
  Refresh();
}

// The Hub takes writes again: only called when the move never froze it, no offer can be in flight, or the account service confirmed a cancel.
void HubMove::UnfreezeNow(bool say_so) {
  busy_ = true;
  AbortOnHub(base::BindOnce([](base::WeakPtr<HubMove> self, bool say_so) {
    if (!self) return;
    self->busy_ = false;
    const std::string failure = self->Str("failure");
    phone_sync::PhoneSync::Get()->SetMoveHold(false);
    self->ClearRecord();
    if (say_so) self->SetNotice(base::UTF8ToUTF16(failure == "ACCOUNT_REFUSED" ? FailureText("ACCOUNT_REFUSED", "") : std::string(kHubDidNotMoveNotice)));
  }, weak_.GetWeakPtr(), say_so));
}

void HubMove::MarkMoved() {
  Put("state", base::Value(std::string(FromName(FromState::kMoved))));
  offline_ = false;
  Save();
  // The Hub keeps the record it made and stays frozen for good.
  phone_sync::PhoneSync::Get()->CallHub("moveDone", Write(base::DictValue().Set("moveId", Str("moveId"))), base::BindOnce([](std::string) {}));
}

// ---- The demote: this computer stops being the Hub and joins the new one, each step safe to repeat ----
void HubMove::Demote() {
  busy_ = true;
  ReadDemoteDisk(base::BindOnce([](base::WeakPtr<HubMove> self, DemoteDisk disk, bool) {
    if (!self) return;
    const DemoteStep step = NextDemoteStep(disk, self->hub_stopped_);
    if (step == DemoteStep::kDone) {
      self->FinishDemote();
      return;
    }
    self->DoDemoteStep(step);
  }, weak_.GetWeakPtr()));
}

void HubMove::ReadDemoteDisk(base::OnceCallback<void(DemoteDisk, bool)> then) {
  const std::string account = Str("account"), relationship = Str("relationship");
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE, base::BindOnce(&ReadDemoteFiles, UserDataDirectory(), Str("moveId"), Str("stamp"), account),
      base::BindOnce([](base::WeakPtr<HubMove> self, std::string relationship, std::string account, base::OnceCallback<void(DemoteDisk, bool)> then, DemoteDisk disk) {
        if (!self) return;
        ReadDemotePrefs(g_browser_process->local_state(), account, relationship, &disk);
        std::move(then).Run(disk, true);
      }, weak_.GetWeakPtr(), relationship, account, std::move(then)));
}

void HubMove::DoDemoteStep(DemoteStep step) {
  auto* local = g_browser_process->local_state();
  switch (step) {
    case DemoteStep::kStopHub:
      phone_sync::PhoneSync::Get()->StopForMove(base::BindOnce([](base::WeakPtr<HubMove> self, bool ok) {
        if (!self) return;
        if (ok) self->hub_stopped_ = true;
        self->AfterDemoteStep(ok);
      }, weak_.GetWeakPtr()));
      return;
    case DemoteStep::kWriteSlot:
    case DemoteStep::kClearOwner:
    case DemoteStep::kClearVpn:
      AfterDemoteStep(DemotePrefStep(local, step, Str("account"), Str("relationship")));
      return;
    default:
      break;
  }
  // The file steps, on the move's own sequence. The Hub is stopped (its files are closed) by now.
  const base::ListValue* routes = record_.FindList("peerRoutes");
  std::string host;
  int port = 0;
  if (routes) {
    for (const base::Value& route : *routes) {
      const base::DictValue* one = route.GetIfDict();
      if (one && StrOf(*one, "k") == "ip" && !StrOf(*one, "host").empty()) {
        host = StrOf(*one, "host");
        port = one->FindInt("port").value_or(0);
        break;
      }
    }
  }
  if (step == DemoteStep::kStageClient && (host.empty() || port <= 0)) {
    AfterDemoteStep(false);  // the new Hub left no address this computer can use
    return;
  }
  keychain_retry::GetEncryptor(g_browser_process->os_crypt_async(), keychain_retry::Ask::kQuietly, base::BindOnce(
      [](base::WeakPtr<HubMove> self, DemoteStep step, std::string host, int port, scoped_refptr<os_crypt_async::Encryptor> encryptor) {
        if (!self) return;
        DemoteFileInput input;
        input.root = UserDataDirectory();
        input.move_id = self->Str("moveId");
        input.stamp = self->Str("stamp");
        input.account = self->Str("account");
        input.relationship = self->Str("relationship");
        input.record_json = self->Str("record");
        input.host = host;
        input.port = port;
        input.encryptor = std::move(encryptor);
        self->runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce([](DemoteStep step, DemoteFileInput input) { return DemoteFileStep(step, input); }, step, std::move(input)),
                                                  base::BindOnce(&HubMove::AfterDemoteStep, self->weak_.GetWeakPtr()));
      },
      weak_.GetWeakPtr(), step, host, port));
}

void HubMove::AfterDemoteStep(bool ok) {
  if (!ok) {
    busy_ = false;  // tried again at the next tick, from what is on disk
    return;
  }
  Demote();  // the next step, from what is on disk now
}

void HubMove::FinishDemote() {
  const std::string relationship = Str("relationship"), account = Str("account"), peer = Str("peerName");
  phone_sync::PhoneSync::Get()->SetMoveHold(false);
  ClearRecord();
  // The pairing is opened as any joined computer's is; the account service's own answer (this computer is a client, with the same relationship) agrees with it.
  DesktopSyncJoin::Get()->UseAccountRelationship(relationship, account);
  if (auto* acting = SignedInAccount()) acting->CheckSetupNow();
  SetNotice(base::UTF8ToUTF16(HubMovedNotice(peer)));
}

// ============================================================================================
// B: the computer that becomes the Hub
// ============================================================================================

Blocker HubMove::BlockerNow(std::string* hub_name) const {
  Facts facts;
  // While this computer moves to or from Crescent Cloud it does not move the Hub too.
  facts.cloud_move = cloud::CloudAccount::HostedMoveUnderWay();
  const auto sync = mac_sync::MacSync::Get()->view();
  const auto join = DesktopSyncJoin::Get()->view();
  if (hub_name) *hub_name = sync.hub_name;
  cloud::CloudAccount* account = SignedInAccount();
  facts.signed_in = account != nullptr;
  facts.joined = account && account->ReplicaJoined();
  facts.steady = sync.phase == mac_sync::View::Phase::kUpToDate;
  facts.mass_removal_waiting = !sync.held.empty();
  facts.replica_blocked = join.phase == "blocked" || join.phase == "revoked";
  facts.several_profiles_signed_in = cloud::CloudAccount::SignedInCount() > 1;
  facts.other_pairing_here = account && account->OtherPairingHere();
  facts.hub_is_another_accounts = account && account->HubIsAnotherAccounts();
  // The pairing's own reach is set only by its own pulls; the Mac's sync pulls through it every round. One that is up to date means the Hub answered (a pull of the pairing that
  // failed while the Hub was starting left "silent" behind for good, and the button stayed off beside "Up to date"; found on two real Macs, 2026-12-08). `begin` asks the Hub itself.
  facts.hub_answers = join.reach != DesktopSyncJoin::View::Reach::kSilent || facts.steady;
  return FirstBlocker(facts);
}

void HubMove::Check(base::OnceCallback<void(Plan)> done) {
  EnsureLoaded();
  // A refusal is also told on the page (a muted line until the person dismisses it or tries again), whichever window asked.
  done = base::BindOnce(
      [](base::WeakPtr<HubMove> self, base::OnceCallback<void(Plan)> done, Plan plan) {
        if (self) {
          self->view_.failure = plan.ok ? std::u16string() : plan.message;
          self->Notify();
        }
        std::move(done).Run(std::move(plan));
      },
      weak_.GetWeakPtr(), std::move(done));
  auto fail = [&](const std::string& code, const std::string& text = std::string()) {
    Plan plan;
    plan.error = code;
    plan.message = base::UTF8ToUTF16(text.empty() ? FailureText(code, hub_name_) : text);
    std::move(done).Run(std::move(plan));
  };
  if (HasRecord() || busy_) return fail("BUSY", "A move is already under way.");
  std::string hub_name;
  const Blocker blocker = BlockerNow(&hub_name);
  hub_name_ = hub_name;
  if (blocker != Blocker::kNone) return fail("BLOCKED", BlockerText(blocker, hub_name));
  cloud::CloudAccount* account = SignedInAccount();
  const std::string relationship = account ? account->SavedRelationship() : std::string();
  const std::string account_id = account ? account->AccountId() : std::string();
  if (relationship.empty() || account_id.empty()) return fail("BLOCKED", BlockerText(Blocker::kNotJoined, hub_name));
  busy_ = true;
  Dict first;
  const std::string id = base::Uuid::GenerateRandomV4().AsLowercaseString();
  first.Set("role", "to");
  first.Set("moveId", id);
  first.Set("state", std::string(ToName(ToState::kPreparing)));
  first.Set("relationship", relationship);
  first.Set("account", account_id);
  first.Set("at", Now());
  first.Set("stamp", Stamp());
  first.Set("staged", StagedHubFolder(id));
  first.Set("hubName", hub_name);
  first.Set("recordsAccept", true);  // `accepting` is on disk before an accept is sent
  CheckHistory(base::BindOnce(&HubMove::OnHistoryBeforeBegin, weak_.GetWeakPtr(), std::move(done), std::move(first)));
}

void HubMove::CheckHistory(base::OnceCallback<void(std::optional<bool>)> done) {
  auto [first, second] = base::SplitOnceCallback(std::move(done));
  const bool queued = DesktopSyncJoin::Get()->PostToReplica<std::optional<bool>>(base::BindOnce(&HistoryTask, UserDataDirectory()), std::move(first));
  if (!queued) std::move(second).Run(std::nullopt);
}

void HubMove::OnHistoryBeforeBegin(base::OnceCallback<void(Plan)> done, Dict first, std::optional<bool> hosted) {
  if (!hosted || *hosted) {
    busy_ = false;
    Plan plan;
    plan.error = hosted ? "HOSTED" : "UNAVAILABLE";
    plan.message = base::UTF8ToUTF16(FailureText(plan.error, hub_name_));
    std::move(done).Run(std::move(plan));
    return;
  }
  const base::FilePath root = UserDataDirectory();
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE, base::BindOnce(&PrepareTask, root),
      base::BindOnce(
          [](base::WeakPtr<HubMove> self, base::OnceCallback<void(Plan)> done, Dict first, PrepareResult result) {
            if (!self) return;
            Plan plan;
            auto stop = [&](const std::string& code, const std::string& text) {
              self->busy_ = false;
              plan.error = code;
              plan.message = base::UTF8ToUTF16(text);
              std::move(done).Run(std::move(plan));
            };
            if (result.host_data) return stop("BLOCKED", BlockerText(Blocker::kOtherAccount, self->hub_name_));
            if (result.port <= 0 || result.hosts.empty()) return stop("NO_ROUTE", "This computer has no address on a local network to be reached on.");
            self->record_ = std::move(first);
            self->Put("port", base::Value(result.port));
            base::ListValue routes;
            for (const std::string& host : result.hosts) routes.Append(base::DictValue().Set("k", "ip").Set("host", host).Set("port", result.port));
            self->Put("routes", base::Value(routes.Clone()));
            self->Save();
            self->EnsureTimer();
            base::DictValue body;
            body.Set("v", 2);
            body.Set("moveId", self->Str("moveId"));
            body.Set("installation", cloud::CloudAccount::InstallationHash());
            body.Set("name", ComputerName());
            body.Set("routes", std::move(routes));
            const std::string text = Write(body);
            const bool queued = DesktopSyncJoin::Get()->PostToReplica<std::string>(
                base::BindOnce([](std::string text, SyncReplicaService* service, base::FilePath) { return service->HubCall("POST", "/v2/hub/move/begin", text); }, text),
                base::BindOnce(&HubMove::OnBegun, self->weak_.GetWeakPtr(), std::move(done)));
            if (!queued) {
              self->ClearRecord();
              stop("HUB_STOPPED", FailureText("HUB_STOPPED", self->hub_name_));
            }
          },
          weak_.GetWeakPtr(), std::move(done), std::move(first)));
}

void HubMove::OnBegun(base::OnceCallback<void(Plan)> done, std::string answer) {
  const Call call = ParseCall(answer);
  auto stop = [&](const std::string& code, const std::string& text) {
    // Nothing is left behind: the Hub was not asked to freeze, and a refusal changed nothing there.
    ClearRecord();
    Plan plan;
    plan.error = code;
    plan.message = base::UTF8ToUTF16(text);
    std::move(done).Run(std::move(plan));
  };
  if (call.status == 404) return stop("HUB_OLD", BlockerText(Blocker::kHubNeedsUpdate, hub_name_));
  if (call.status == 409 && call.reason == "hosted") return stop("HOSTED", FailureText("HOSTED", hub_name_));
  if (call.status == 409 && call.error == "MOVE_IN_PROGRESS") return stop("MOVE_IN_PROGRESS", FailureText("MOVE_IN_PROGRESS", hub_name_));
  if (call.status == 409 || call.error == "NOT_READY") return stop("NOT_READY", BlockerText(Blocker::kHubNotReady, hub_name_));
  if (call.status != 200) return stop("HUB_STOPPED", FailureText("HUB_STOPPED", hub_name_));
  Plan plan;
  plan.ok = true;
  plan.hub_name = hub_name_;
  if (const base::ListValue* list = call.body.FindList("cannotFollow")) {
    for (const base::Value& value : *list) {
      const base::DictValue* one = value.GetIfDict();
      if (!one) continue;
      const std::string name = StrOf(*one, "name");
      plan.cannot_follow.push_back(name.empty() ? "Another device" : name);
    }
  }
  const auto sync = mac_sync::MacSync::Get()->view();
  for (const auto& profile : sync.addable) plan.to_add.push_back(profile.name.empty() ? "A Profile" : profile.name);
  // Profiles already made for the Hub's library that wait for a window: they open and are linked while the move gets ready, so they are the Hub's, not this computer's own.
  for (const std::string& name : sync.waiting_profiles) plan.to_add.push_back(name.empty() ? "A Profile" : name);
  // Every Profile of this browser that is not linked to a Hub Profile (kept on this computer only, made after joining, or one the Hub deleted that stayed here): a Hub
  // computer publishes every Profile it has, so each starts syncing to the other devices once this computer is the Hub, and the confirmation names them all (owner answer D4;
  // only kept-apart.json's were named before, found on two real Macs 2026-12-08).
  auto [first, second] = base::SplitOnceCallback(std::move(done));
  const bool queued = DesktopSyncJoin::Get()->PostToReplica<LocalProfiles>(
      base::BindOnce(&ReadLocalProfiles), base::BindOnce(&HubMove::OnKeptRead, weak_.GetWeakPtr(), plan, std::move(first)));
  if (!queued) OnKeptRead(std::move(plan), std::move(second), LocalProfiles());
}

void HubMove::OnKeptRead(Plan plan, base::OnceCallback<void(Plan)> done, LocalProfiles local) {
  std::set<std::string> named;
  auto add = [&](const std::string& folder) {
    if (named.insert(folder).second) plan.kept_here.push_back(ProfileNameOfFolder(folder));
  };
  // A Profile made for the Hub's library that waits to be linked is named in `to_add`, not here.
  const auto waiting = mac_sync::MacSync::Get()->view().waiting_folders;
  named.insert(waiting.begin(), waiting.end());
  auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
  std::set<std::string> present;  // this browser's Profiles now
  if (manager) {
    for (const ProfileAttributesEntry* entry : manager->GetProfileAttributesStorage().GetAllProfilesAttributes()) {
      if (!entry || entry->IsEphemeral() || entry->IsOmitted()) continue;
      const std::string folder = entry->GetPath().BaseName().AsUTF8Unsafe();
      if (IsPlainFolderName(folder)) present.insert(folder);
    }
  }
  // kept-apart.json keeps a Profile's folder after the Profile is deleted: a deleted one is not named (found on two real Macs 2026-12-08, F10).
  for (const std::string& folder : local.kept) {
    if (!manager || present.contains(folder)) add(folder);
  }
  if (local.links_read) {
    for (const std::string& folder : present) {  // std::set: in folder order
      if (!local.linked.contains(folder)) add(folder);
    }
  }
  busy_ = false;
  std::move(done).Run(std::move(plan));
}

void HubMove::TellHubToAbort(base::OnceClosure then) {
  const std::string body = Write(base::DictValue().Set("v", 2).Set("moveId", Str("moveId")));
  const bool queued = DesktopSyncJoin::Get()->PostToReplica<std::string>(
      base::BindOnce([](std::string body, SyncReplicaService* service, base::FilePath) { return service->HubCall("POST", "/v2/hub/move/abort", body); }, body),
      base::BindOnce([](base::OnceClosure then, std::string) { std::move(then).Run(); }, std::move(then)));
  if (!queued) std::move(then).Run();
}

void HubMove::Confirm() {
  EnsureLoaded();
  if (!HasRecord() || Str("role") != "to" || Str("state") != ToName(ToState::kPreparing)) return;
  if (cloud::CloudAccount::HostedMoveUnderWay()) {
    Abandon("CANCELLED", true);
    return;
  }
  view_.failure.clear();
  Put("state", base::Value(std::string(ToName(ToState::kCopying))));
  Put("startedAt", base::Value(Now()));
  prepare_started_ms_ = NowMs();
  Save();
  EnsureTimer();
}

void HubMove::Cancel() {
  EnsureLoaded();
  if (!HasRecord() || Str("role") != "to") return;
  ToState state = ToState::kPreparing;
  ParseToState(Str("state"), &state);
  if (!MayCancel(state) || busy_) return;
  Abandon("CANCELLED", true);
}

void HubMove::OpenReplica() {
  DesktopSyncJoin::Get()->UseAccountRelationship(Str("relationship"), Str("account"));
}

void HubMove::TickTo() {
  ToState state = ToState::kPreparing;
  if (!ParseToState(Str("state"), &state)) {
    ClearRecord();
    return;
  }
  if ((state == ToState::kPreparing || state == ToState::kCopying) && cloud::CloudAccount::HostedMoveUnderWay()) {
    Abandon("CANCELLED", true);
    return;
  }
  // Also a move that began before: this computer looks at its own stores once before it goes on with it.
  if (!history_checked_ && (state == ToState::kCopying || state == ToState::kWaiting || state == ToState::kStaging || state == ToState::kStaged)) {
    busy_ = true;
    CheckHistory(base::BindOnce(&HubMove::OnHistoryOfState, weak_.GetWeakPtr()));
    return;
  }
  switch (state) {
    case ToState::kPreparing:
      if (Now() - record_.FindDouble("at").value_or(Now()) > kConfirmWaitSeconds) Abandon("CANCELLED", true);  // the confirmation was left open
      return;
    case ToState::kCopying:
      PrepareLocally();
      return;
    case ToState::kWaiting:
    case ToState::kStaging:
      PollHub();
      return;
    case ToState::kStaged:
    case ToState::kAccepting:
      SendAccept();
      return;
    case ToState::kAccepted:
      Swap();
      return;
    case ToState::kSwapped:
      if (!finishing_) Swap();  // after a restart the swap is checked again, and the Hub started
      return;
    case ToState::kAbandoned:
      CleanUpAfterAbandon(Str("failure"));
      return;
  }
}

void HubMove::OnHistoryOfState(std::optional<bool> hosted) {
  busy_ = false;
  ToState state = ToState::kPreparing;
  if (!HasRecord() || Str("role") != "to" || !ParseToState(Str("state"), &state)) return;
  if (!hosted) {
    // The replica is not open yet, or a store could not be read: asked again, not for ever.
    OpenReplica();
    if (++history_failures_ > kHistoryFailuresGiveUp) Abandon("UNAVAILABLE", state == ToState::kCopying);
    return;
  }
  history_failures_ = 0;
  if (AbandonsForHistory(state, *hosted)) {
    Abandon("HOSTED", state == ToState::kCopying);  // the Hub's move is still only prepared while copying; a frozen one is let go by its own computer
    return;
  }
  history_checked_ = true;
}

// Before the freeze: this computer has every Profile of the Hub, is level with it, and holds still.
void HubMove::PrepareLocally() {
  auto* sync = mac_sync::MacSync::Get();
  const auto view = sync->view();
  if (NowMs() - prepare_started_ms_ > kPrepareGiveUpSeconds * 1000) {
    Abandon(view.addable.empty() && view.waiting_profiles.empty() ? "NOT_LEVEL" : "PROFILES_WAITING", true);
    return;
  }
  // The Hub Profiles this computer has no Profile for are added first: a Hub computer publishes every Profile it has, and one it lacks would be read as deleted by the person (design 4.7).
  for (const auto& profile : view.addable) {
    if (added_.insert(profile.id).second) sync->AddHubProfile(profile.id, nullptr, /*own_window=*/true);  // a window of its own, or it is never read and linked
  }
  // A Profile made for the Hub's library is read (and linked) only once a window of it is open: each that waits gets one, once (a move would otherwise wait until it gives
  // up, with nothing to tell the person; found on two real Macs, 2026-12-08).
  for (const std::string& folder : view.waiting_folders) {
    if (!opened_.insert(folder).second) continue;
    auto* manager = g_browser_process ? g_browser_process->profile_manager() : nullptr;
    const base::FilePath path = manager ? manager->user_data_dir().Append(base::FilePath::FromUTF8Unsafe(folder)) : base::FilePath();
    if (!manager || path.empty()) continue;
    manager->LoadProfileByPath(path, /*incognito=*/false, base::BindOnce([](Profile* profile) {
      if (profile) profiles::OpenBrowserWindowForProfile(base::DoNothing(), /*always_create=*/false, /*is_new_profile=*/false, /*open_command_line_urls=*/false, profile);
    }));
  }
  if (!view.addable.empty() || !view.waiting_profiles.empty()) return;
  // One full round, so that what this computer has made is on the Hub and what the Hub has is here.
  if (!flush_asked_) {
    flush_asked_ = true;
    flush_asked_at_ = base::Time::Now();
    sync->SyncNow();
    return;
  }
  if (view.phase != mac_sync::View::Phase::kUpToDate || view.unsent > 0 || sync->RoundUnderWay() || view.last_synced < flush_asked_at_) return;
  sync->PauseForMove(true);
  if (sync->RoundUnderWay()) return;
  Freeze();
}

void HubMove::Freeze() {
  busy_ = true;
  const std::string body = Write(base::DictValue().Set("v", 2).Set("moveId", Str("moveId")));
  const bool queued = DesktopSyncJoin::Get()->PostToReplica<std::string>(
      base::BindOnce([](std::string body, SyncReplicaService* service, base::FilePath) { return service->HubCall("POST", "/v2/hub/move/freeze", body); }, body),
      base::BindOnce([](base::WeakPtr<HubMove> self, std::string answer) {
        if (!self) return;
        self->busy_ = false;
        const Call call = ParseCall(answer);
        if (call.status == 200) {
          self->polls_failed_ = 0;
          self->Put("state", base::Value(std::string(ToName(ToState::kWaiting))));
          self->Save();
          return;
        }
        self->Abandon(call.reason == "hosted" ? "HOSTED" : call.status == 409 ? "MOVE_IN_PROGRESS" : "HUB_STOPPED", false);
      }, weak_.GetWeakPtr()));
  if (!queued) {
    busy_ = false;
    Abandon("HUB_STOPPED", false);
  }
}

void HubMove::PollHub() {
  busy_ = true;
  const std::string target = "/v2/hub/move/status?id=" + Str("moveId");
  const bool queued = DesktopSyncJoin::Get()->PostToReplica<std::string>(
      base::BindOnce([](std::string target, SyncReplicaService* service, base::FilePath) { return service->HubCall("GET", target, ""); }, target),
      base::BindOnce(&HubMove::OnPolled, weak_.GetWeakPtr()));
  if (!queued) {
    busy_ = false;
    OpenReplica();
    if (++polls_failed_ > kPollFailuresGiveUp) Abandon("HUB_STOPPED", false);
  }
}

void HubMove::OnPolled(std::string answer) {
  busy_ = false;
  const Call call = ParseCall(answer);
  if (call.status != 200) {
    // No answer from the Hub. It is not asked about forever: B has not accepted, so giving up changes nothing for A (A takes its own offer back).
    if (++polls_failed_ > kPollFailuresGiveUp) Abandon("HUB_STOPPED", false);
    return;
  }
  polls_failed_ = 0;
  const std::string state = StrOf(call.body, "state");
  if (state == "aborted") {
    Abandon(StrOf(call.body, "reason") == "hosted" ? "HOSTED" : "HUB_STOPPED", false);
    return;
  }
  if (state != "offered") return;  // still freezing
  if (Str("state") == ToName(ToState::kStaging)) return;
  StartStaging(call.body);
}

void HubMove::StartStaging(const base::DictValue& status) {
  const base::DictValue* record = status.FindDict("move");
  const base::ListValue* moves = status.FindList("moves");
  if (!record || !moves || StrOf(*record, "moveId") != Str("moveId")) {
    Abandon("HUB_STOPPED", false);
    return;
  }
  StageInput in;
  in.move_id = Str("moveId");
  in.staged = UserDataDirectory().AppendASCII(Str("staged"));
  in.moves_json = base::WriteJson(*moves).value_or("[]");
  in.from_device = StrOf(*record, "from");
  in.from_name = hub_name_.empty() ? Str("hubName") : hub_name_;
  in.port = static_cast<int>(Int("port"));
  if (const base::DictValue* host = status.FindDict("host")) {
    in.host_devices = StrOf(*host, "devices");
    in.host_deleted = StrOf(*host, "deleted");
  }
  Put("state", base::Value(std::string(ToName(ToState::kStaging))));
  Save();
  busy_ = true;
  // The links first: which of those Profiles were deleted here is asked on this thread, and the Hub is staged without them.
  const bool queued = DesktopSyncJoin::Get()->PostToReplica<std::string>(
      base::BindOnce([](SyncReplicaService* service, base::FilePath) { return service->Links(); }),
      base::BindOnce(
          [](base::WeakPtr<HubMove> self, StageInput in, std::string links_json) {
            if (!self) return;
            in.gone_folders = GoneFolders(LinkedFolders(links_json), [](const std::string& folder) { return mac_sync::MacSync::Get()->ProfileDeleted(folder); });
            const bool staging = DesktopSyncJoin::Get()->PostToReplica<std::string>(
                base::BindOnce([](StageInput in, SyncReplicaService* service, base::FilePath dir) { return StageTask(std::move(in), service, std::move(dir)); }, std::move(in)),
                base::BindOnce(&HubMove::OnStaged, self));
            if (!staging) self->StagingNotStarted();
          },
          weak_.GetWeakPtr(), std::move(in)));
  if (!queued) StagingNotStarted();
}

// No replica is open to stage from: it is opened, and the next look at the old Hub stages again.
void HubMove::StagingNotStarted() {
  busy_ = false;
  Put("state", base::Value(std::string(ToName(ToState::kWaiting))));
  OpenReplica();
}

void HubMove::OnStaged(std::string error) {
  busy_ = false;
  if (error == "HOSTED") {
    Abandon("HOSTED", false);
    return;
  }
  if (!error.empty()) {
    // Not level, or the checkpoint did not seed: nothing was accepted. Tried again while A still offers, then given up (A takes the offer back by itself).
    if (++staging_tries_ >= 3) {
      Abandon(error == "NOT_LEVEL" ? "NOT_LEVEL" : "HUB_STOPPED", false);
      return;
    }
    Put("state", base::Value(std::string(ToName(ToState::kWaiting))));
    Save();
    return;
  }
  Put("state", base::Value(std::string(ToName(ToState::kStaged))));
  Save();  // the staged folder is whole and this is on disk before the accept is sent
}

void HubMove::SendAccept() {
  if (NowMs() - last_accept_ms_ < 3000) return;
  last_accept_ms_ = NowMs();
  busy_ = true;
  if (Str("state") == ToName(ToState::kStaged)) {
    CheckHistory(base::BindOnce(&HubMove::OnHistoryBeforeAccept, weak_.GetWeakPtr()));
    return;
  }
  if (ask_before_accept_) {
    LookUpAccept();
    return;
  }
  PostAccept();
}

void HubMove::OnHistoryBeforeAccept(std::optional<bool> hosted) {
  if (!hosted) {
    busy_ = false;
    history_checked_ = false;  // looked for again, and given up if it cannot be read
    return;
  }
  if (*hosted) {
    busy_ = false;
    Abandon("HOSTED", false);
    return;
  }
  // From here on an accept may have been sent: that is on disk before the request leaves.
  Put("state", base::Value(std::string(ToName(ToState::kAccepting))));
  Save(base::BindOnce(&HubMove::PostAccept, weak_.GetWeakPtr()));
}

void HubMove::PostAccept() {
  Ask(cloud::HubMoveBody("accept", Str("relationship"), "", Str("moveId"), 0), base::BindOnce(&HubMove::OnAccept, weak_.GetWeakPtr()));
}

void HubMove::LookUpAccept() {
  Ask(cloud::HubMoveBody("lookup", "", "", "", 0), base::BindOnce(&HubMove::OnAcceptLookedUp, weak_.GetWeakPtr()));
}

// After a restart with `accepting` on disk: the account says whether the accept won, is still to be sent, or can never be.
void HubMove::OnAcceptLookedUp(cloud::HubMoveAnswer answer) {
  busy_ = false;
  ToFacts facts;
  facts.state = ToState::kAccepting;
  facts.account = FactsOf(answer);
  switch (NextTo(facts)) {
    case ToAction::kSwap:
      Put("state", base::Value(std::string(ToName(ToState::kAccepted))));
      Save();
      return;
    case ToAction::kAcceptAgain:
      ask_before_accept_ = false;
      busy_ = true;
      PostAccept();
      return;
    case ToAction::kResumeSync:
      Abandon("", false);
      return;
    case ToAction::kWait:
    case ToAction::kRestartStaging:
    case ToAction::kAbandon:
      return;
  }
}

void HubMove::OnAccept(cloud::HubMoveAnswer answer) {
  busy_ = false;
  if (answer.status == 200 && answer.row && answer.role == "host") {
    // The commit point: the account service says this computer is the Hub. It is written down before anything of the swap is done.
    Put("state", base::Value(std::string(ToName(ToState::kAccepted))));
    Save();
    return;
  }
  if (answer.status == 409) {
    Abandon(answer.error == "target_hosts" ? "target_hosts" : "", false);  // move_cancelled and the rest: it did not happen
    return;
  }
  // No answer, or a server fault: the accept is sent again. It is the same request, which the service answers the same, so no number of tries makes two Hubs.
}

void HubMove::Abandon(const std::string& failure_code, bool tell_hub) {
  Put("state", base::Value(std::string(ToName(ToState::kAbandoned))));
  Put("failure", base::Value(failure_code));
  busy_ = true;
  Save();
  mac_sync::MacSync::Get()->PauseForMove(true);  // until the pairing is open again
  if (tell_hub) TellHubToAbort(base::BindOnce(&HubMove::CleanUpAfterAbandon, weak_.GetWeakPtr(), failure_code));
  else CleanUpAfterAbandon(failure_code);
}

void HubMove::CleanUpAfterAbandon(const std::string& failure_code) {
  busy_ = true;
  const base::FilePath staged = UserDataDirectory().AppendASCII(Str("staged"));
  const bool has_staged = !Str("staged").empty();
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE, base::BindOnce([](base::FilePath staged, bool has_staged) { return !has_staged || base::DeletePathRecursively(staged); }, staged, has_staged),
      base::BindOnce([](base::WeakPtr<HubMove> self, std::string code, bool deleted) {
        if (!self) return;
        self->busy_ = false;
        if (!deleted) return;  // tried again at the next tick
        const std::string relationship = self->Str("relationship"), account_id = self->Str("account");
        self->ClearRecord();
        mac_sync::MacSync::Get()->PauseForMove(false);
        DesktopSyncJoin::Get()->UseAccountRelationship(relationship, account_id);
        if (!code.empty() && code != "CANCELLED") self->view_.failure = base::UTF8ToUTF16(FailureText(code, self->hub_name_));
        if (auto* account = self->SignedInAccount()) account->CheckSetupNow();
        self->Refresh();
      }, weak_.GetWeakPtr(), failure_code));
}

// ---- The swap: this computer becomes the Hub, each step safe to repeat ----
void HubMove::Swap() {
  busy_ = true;
  ReadSwapDisk(base::BindOnce([](base::WeakPtr<HubMove> self, SwapDisk disk) {
    if (!self) return;
    const SwapStep step = NextSwapStep(disk, self->replica_closed_);
    if (step == SwapStep::kDone) {
      self->FinishSwap();
      return;
    }
    self->DoSwapStep(step);
  }, weak_.GetWeakPtr()));
}

void HubMove::ReadSwapDisk(base::OnceCallback<void(SwapDisk)> then) {
  runner_->PostTaskAndReplyWithResult(
      FROM_HERE, base::BindOnce(&ReadSwapFiles, UserDataDirectory(), Str("account"), Str("staged"), Str("stamp")),
      base::BindOnce([](base::WeakPtr<HubMove> self, base::OnceCallback<void(SwapDisk)> then, SwapDisk disk) {
        if (!self) return;
        ReadSwapPrefs(g_browser_process->local_state(), self->Str("account"), &disk);
        std::move(then).Run(disk);
      }, weak_.GetWeakPtr(), std::move(then)));
}

void HubMove::DoSwapStep(SwapStep step) {
  auto* local = g_browser_process->local_state();
  const base::FilePath root = UserDataDirectory();
  switch (step) {
    case SwapStep::kCloseReplica:
    case SwapStep::kSetClientAside:
    case SwapStep::kDropSlot:
      // One call does the three (the pairing is closed, its folder set aside whole, the slot dropped); a repeat of it is a success.
      DesktopSyncJoin::Get()->RetireForPromotion(Str("account"), Str("stamp"), base::BindOnce([](base::WeakPtr<HubMove> self, bool ok) {
        if (!self) return;
        if (ok) self->replica_closed_ = true;
        self->AfterSwapStep(ok);
      }, weak_.GetWeakPtr()));
      return;
    case SwapStep::kSetStaleAside:
      // Record files only (no hub.sqlite, no device.sqlite): moved aside whole, never deleted; refused when the aside name is taken or the folder now holds a store.
      runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce([](base::FilePath hub, base::FilePath aside) {
                                            if (base::PathExists(aside) || base::PathExists(hub.AppendASCII("hub.sqlite")) || base::PathExists(hub.AppendASCII("device.sqlite"))) return false;
                                            return RenameFolder(hub, aside);
                                          }, root.AppendASCII(kHubFolder), root.AppendASCII(StaleHubRecordsFolder(Str("stamp")))),
                                          base::BindOnce(&HubMove::AfterSwapStep, weak_.GetWeakPtr()));
      return;
    case SwapStep::kPlaceHub:
      runner_->PostTaskAndReplyWithResult(FROM_HERE,
                                          base::BindOnce(&PlaceStagedHub, root.AppendASCII(Str("staged")), root.AppendASCII(kHubFolder),
                                                         root.AppendASCII(cloud::RetiredClientFolder(Str("stamp")))),
                                          base::BindOnce(&HubMove::AfterSwapStep, weak_.GetWeakPtr()));
      return;
    case SwapStep::kWriteEnabled:
      runner_->PostTaskAndReplyWithResult(FROM_HERE, base::BindOnce(&WriteEnabledMark, root.AppendASCII(kHubFolder)),
                                          base::BindOnce(&HubMove::AfterSwapStep, weak_.GetWeakPtr()));
      return;
    case SwapStep::kSetOwner:
    case SwapStep::kClearVpn:
      AfterSwapStep(SwapPrefStep(local, step, Str("account")));
      return;
    case SwapStep::kDone:
      AfterSwapStep(true);
      return;
  }
}

void HubMove::AfterSwapStep(bool ok) {
  if (!ok) {
    busy_ = false;  // tried again at the next tick, from what is on disk
    return;
  }
  Swap();
}

void HubMove::FinishSwap() {
  Put("state", base::Value(std::string(ToName(ToState::kSwapped))));
  Save();
  mac_sync::MacSync::Get()->PauseForMove(false);
  finishing_ = true;
  phone_sync::PhoneSync::Get()->TurnOnQuietly();  // the Hub opens on the promoted stores and listens on the port this computer reserved (a step of the move: a refusal of the Keychain is asked about again only when the person chooses Try again)
  // Done once the Hub has either started or said why it did not (it then shows its own error card with Try again, and starts with the browser as any Hub does).
  const auto wait = base::BindRepeating(&HubMove::AfterHubStart, base::Unretained(this));
  hub_start_watch_.Start(FROM_HERE, base::Seconds(1), wait);
  busy_ = false;
}

void HubMove::AfterHubStart() {
  using Kind = phone_sync::View::Kind;
  const Kind kind = phone_sync::PhoneSync::Get()->view().kind;
  if (kind == Kind::kStarting) {
    if (++hub_start_ticks_ < 60) return;
  }
  hub_start_watch_.Stop();
  hub_start_ticks_ = 0;
  if (kind == Kind::kOn) {
    // The old Hub's VPN address was in the vault for the joined computers to read; this Hub is not on it.
    phone_sync::PhoneSync::Get()->RetractVpnRoute(base::BindOnce([](bool) {}));
  }
  ClearRecord();
  // No notice of its own: the page already says "This computer is your Hub." right below (owner, 2026-12-08). A notice left from an earlier try goes.
  DismissNotice();
  if (auto* acting = SignedInAccount()) acting->CheckSetupNow();
}

}  // namespace crescent::hub_move
