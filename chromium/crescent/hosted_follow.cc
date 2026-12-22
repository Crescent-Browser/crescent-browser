// Copyright 2026 Crescent Authors. MIT License.
// The browser's part of following a moved library (hosted_follow.h). Every decision and the order of the steps are hosted_follow_policy.h's: here is only how each step is done. Nothing
// the accounts service or a computer on the network says is believed by itself; the core checks the move against the key this Mac pinned, in one transaction.
#include "crescent/hosted_follow.h"

#include <chrono>
#include <utility>

#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/path_service.h"
#include "base/strings/string_number_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/values.h"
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
#include "crescent/cloud_account_policy.h"
#include "crescent/cloud_endpoints.h"
#include "crescent/desktop_sync_join.h"
#include "crescent/hosted_move.h"
#include "crescent/hub_rediscovery.h"
#include "crescent/keychain_retry.h"
#include "crescent/mac_sync.h"
#include "crescent/replica_slots_prefs.h"
#include "crescent/sync_cloud_qa.h"
#include "crescent/sync_replica_service.h"
#include "crescent/workspace_prefs.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "url/gurl.h"

namespace crescent {
namespace {

namespace hf = hosted_follow;

constexpr char kSetupPath[] = "/api/hub-setup";
constexpr char kReceiptsPath[] = "/api/hosted-hub/handover?after=";
constexpr char kLinkPath[] = "/api/link";
constexpr size_t kReceiptPagesAsked = 32;  // (sync::HostingReceipts reads no more)
// How long the computer is given to answer with its pairing code.
constexpr int kCodePolls = 5;
constexpr base::TimeDelta kCodePollGap = base::Seconds(3);

int64_t NowMs() { return (base::TimeTicks::Now() - base::TimeTicks()).InMilliseconds(); }

// A member of a JSON answer that is a string, "" otherwise.
std::string Text(const std::string& json, const char* key) {
  const auto answer = base::JSONReader::ReadDict(json, base::JSON_PARSE_RFC);
  const std::string* value = answer ? answer->FindString(key) : nullptr;
  return value ? *value : std::string();
}

base::FilePath UserData() {
  base::FilePath path;
  base::PathService::Get(chrome::DIR_USER_DATA, &path);
  return path;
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

// The account's saved pairing as Local State has it (replica_slots.h); the note of a look is kept in it.
std::optional<cloud::ReplicaSlot> Slot(const std::string& account) {
  return cloud::ReadSlot(g_browser_process->local_state()->GetDict(kAccountReplicasPref), cloud::ReplicaSlotKey(account));
}

// ---- On the replica's sequence ----
// Whether the folder's replica, closed here, opens as a pairing with Crescent Cloud (`network`) or with a computer (none). Never makes one.
bool OpensTask(base::FilePath folder, scoped_refptr<HostedNetwork> network, scoped_refptr<const os_crypt_async::Encryptor> encryptor,
               std::shared_ptr<std::atomic<bool>> cancelled, SyncReplicaService*) {
  if (!base::PathExists(folder.AppendASCII("replica.sqlite"))) return false;
  SyncReplicaService service(folder, std::move(encryptor), std::move(cancelled), std::move(network));
  const auto answer = base::JSONReader::ReadDict(service.Open(), base::JSON_PARSE_RFC);
  return answer && answer->FindBool("ok").value_or(false);
}

}  // namespace

HostedFollow* HostedFollow::Get() {
  static base::NoDestructor<HostedFollow> instance;
  return instance.get();
}

HostedFollow::HostedFollow() = default;
HostedFollow::~HostedFollow() = default;

base::CallbackListSubscription HostedFollow::Subscribe(base::RepeatingClosure changed) {
  return observers_.Add(std::move(changed));
}

void HostedFollow::Changed(bool waiting, const std::string& computer) {
  if (view_.waiting == waiting && view_.computer == (waiting ? computer : std::string())) return;
  view_.waiting = waiting;
  view_.computer = waiting ? computer : std::string();
  observers_.Notify();
}

// ---- When ----
void HostedFollow::Look(hf::Reason reason, const std::string& account) {
  if (reason == hf::Reason::kNone) return;
  const std::string whose = account.empty() ? DesktopSyncJoin::Get()->account_owner() : account;
  if (whose.empty()) return;
  if (whose != account_) {  // another account's pairing: nothing learned about the last one holds
    Drop();
    account_ = whose;
  }
  if (flow_) {
    if (reason == hf::Reason::kAsked) asked_again_ = true;
    return;
  }
  const auto delay = hf::RunIn(reason, timing_, NowMs());
  if (!delay) return;
  // The reason that says most is the one the look is started for (a move said by the place or the account before a silence).
  if (pending_ == hf::Reason::kNone || reason == hf::Reason::kPlacement || reason == hf::Reason::kMoved) pending_ = reason;
  if (timer_.IsRunning() && timer_.desired_run_time() - base::TimeTicks::Now() <= base::Milliseconds(*delay)) return;
  timer_.Start(FROM_HERE, base::Milliseconds(*delay), base::BindOnce(&HostedFollow::Start, weak_.GetWeakPtr()));
}

void HostedFollow::PullDone(bool reached, const std::string& error) {
  auto* join = DesktopSyncJoin::Get();
  if (!reached) {
    Look(hf::ReasonOfError(error, join->view().hosted));
    return;
  }
  // The place the pairing is with answers: there is nothing to go after.
  if (flow_ || join->account_owner() != account_) return;
  timer_.Stop();
  timing_ = hf::Timing();
  pending_ = hf::Reason::kNone;
  nothing_placed_ = false;
  Changed(false, std::string());
}

void HostedFollow::Asked() {
  if (flow_ || timer_.IsRunning() || view_.waiting) Look(hf::Reason::kAsked, account_);
}

bool HostedFollow::Takes(const std::string& account) {
  if (account == account_ && nothing_placed_) return false;
  const hf::May may = hf::MayFollow(FactsOf(account));
  return may == hf::May::kYes || may == hf::May::kClearOldMove;
}

bool HostedFollow::Repair(const std::string& account) {
  const auto slot = Slot(account);
  if (!slot || slot->follow.empty()) return false;
  if (account != account_) {
    Drop();
    account_ = account;
  }
  if (!flow_ && !timer_.IsRunning()) Start();
  return true;
}

void HostedFollow::Forget(const std::string& account) {
  if (account == account_) Drop();
}

void HostedFollow::Drop() {
  ++run_;
  if (cancelled_) *cancelled_ = true;
  cancelled_.reset();
  flow_.reset();
  timer_.Stop();
  code_timer_.Stop();
  browser_.reset();
  timing_ = hf::Timing();
  pending_ = reason_ = hf::Reason::kNone;
  asked_again_ = nothing_placed_ = false;
  account_.clear();
  Changed(false, std::string());
}

void HostedFollow::Start() {
  if (flow_ || account_.empty()) return;
  ++run_;
  reason_ = pending_;
  pending_ = hf::Reason::kNone;
  cancelled_ = std::make_shared<std::atomic<bool>>(false);
  on_terminating_ = browser_shutdown::AddAppTerminatingCallback(base::BindOnce([](std::shared_ptr<std::atomic<bool>> cancelled) { *cancelled = true; }, cancelled_));
  pages_.clear();
  receipts_ = follow_core::Receipts();
  pairing_ = follow_core::Pairing();
  nearby_.clear();
  linked_.clear();
  flow_ = hf::Flow::Create(this, [this](hf::End end, const std::string& computer) { OnEnd(end, computer); });
  const std::shared_ptr<hf::Flow> flow = flow_;  // (kept alive through its own end)
  const auto slot = Slot(account_);
  mac_sync::MacSync::Get()->TraceHub(base::DictValue().Set("event", "follow").Set("what", slot && !slot->follow.empty() ? "repair" : "look"));
  if (slot && !slot->follow.empty()) {
    flow->Repair(slot->follow);
  } else {
    flow->Follow();
  }
}

void HostedFollow::OnEnd(hf::End end, const std::string& computer) {
  mac_sync::MacSync::Get()->TraceHub(base::DictValue().Set("event", "follow").Set("what", "end").Set("end", static_cast<int>(end)));
  flow_.reset();
  browser_.reset();
  code_timer_.Stop();
  if (reason_ == hf::Reason::kPlacement) nothing_placed_ = end == hf::End::kNotMoved || end == hf::End::kNothing;
  timing_ = hf::After(end, timing_, NowMs());
  Changed(hf::Waiting(view_.waiting, end), computer.empty() ? view_.computer : computer);
  if (hf::LooksAgain(end)) {
    pending_ = reason_;
    timer_.Start(FROM_HERE, base::Milliseconds(std::max<int64_t>(0, timing_.not_before_ms - NowMs())), base::BindOnce(&HostedFollow::Start, weak_.GetWeakPtr()));
  }
  if (end == hf::End::kFollowed) {
    // The setup looks at once, so that Settings and Welcome say where the library is now.
    if (cloud::CloudAccount* acting = Acting(account_)) acting->CheckSetupNow();
    // And the next pull is now, not when the wait of the place it left is over: until it has run, the sidebar says that nothing answers.
    mac_sync::MacSync::Get()->HubFoundAgain();
  }
  if (std::exchange(asked_again_, false) && end != hf::End::kFollowed) Look(hf::Reason::kAsked, account_);
}

// ---- Facts ----
std::vector<cloud::CloudAccount*> HostedFollow::SignedInTo(const std::string& account) const {
  std::vector<cloud::CloudAccount*> found;
  ProfileManager* manager = g_browser_process->profile_manager();
  if (!manager || account.empty()) return found;
  for (const base::FilePath& path : cloud::CloudAccount::SignedInPaths(/*include_signing_out=*/false)) {
    Profile* profile = manager->GetProfileByPath(path);
    cloud::CloudAccount* one = profile ? cloud::CloudAccount::ForProfile(profile) : nullptr;
    if (one && one->AccountId() == account) found.push_back(one);
  }
  return found;
}

cloud::CloudAccount* HostedFollow::Acting(const std::string& account, Profile** profile) const {
  ProfileManager* manager = g_browser_process->profile_manager();
  if (!manager || account.empty()) return nullptr;
  for (const base::FilePath& path : cloud::CloudAccount::SignedInPaths(/*include_signing_out=*/false)) {
    Profile* one = manager->GetProfileByPath(path);
    cloud::CloudAccount* found = one ? cloud::CloudAccount::ForProfile(one) : nullptr;
    if (!found || found->AccountId() != account) continue;
    if (profile) *profile = one;
    return found;
  }
  return nullptr;
}

hf::Facts HostedFollow::FactsOf(const std::string& account) const {
  auto* join = DesktopSyncJoin::Get();
  hf::Facts facts;
  cloud::CloudAccount* acting = Acting(account);
  facts.account = acting != nullptr;
  facts.leaving = join->shut_down() || join->forgetting();
  if (!acting) return facts;
  const cloud::SlotRef ref = acting->OwnSlot();
  facts.joined = cloud::IsMine(ref.kind) && cloud::SlotJoined(ref.slot);
  facts.removed = join->IsRevokedFor(account);
  facts.hosts_hub = acting->HostsHubHere();
  facts.hub_move = cloud::CloudAccount::HubMoveUnderWay();
  facts.hosted_move = cloud::CloudAccount::HostedMoveUnderWay() ? hf::Kept::kUnderWay
                      : g_browser_process->local_state()->GetDict(kHostedMovePref).empty() ? hf::Kept::kNothing
                                                                                           : hf::Kept::kSettled;
  return facts;
}

hf::Facts HostedFollow::CurrentFacts() { return FactsOf(account_); }

hf::Pairing HostedFollow::CurrentPairing() {
  hf::Pairing pairing;
  if (cloud::CloudAccount* acting = Acting(account_)) {
    const cloud::SlotRef ref = acting->OwnSlot();
    if (cloud::IsMine(ref.kind)) {
      pairing.relationship = ref.slot.relationship;
      pairing.hosted = pairing.relationship == HostedRelationship();
    }
  }
  return pairing;
}

std::string HostedFollow::HostedRelationship() { return cloud::CloudAccount::HostedRelationshipOf(account_); }

void HostedFollow::ClearOldMove() { hosted_move::HostedMove::Get()->Dismiss(); }

// ---- Asking ----
void HostedFollow::Lookup(std::function<void(hf::AccountRow)> done) {
  cloud::CloudAccount* acting = Acting(account_);
  if (!acting) return done(hf::AccountRow());
  acting->HostedMoveCall("POST", kSetupPath, "{\"action\":\"lookup\"}",
                         base::BindOnce(
                             [](base::WeakPtr<HostedFollow> self, uint64_t run, std::function<void(hf::AccountRow)> done, int status, std::string body) {
                               if (!self || !self->Current(run)) return;
                               const cloud::HubMoveAnswer answer = cloud::ParseHubMoveAnswer(status, body);
                               self->to_cloud_ = answer.hosting == "cloud";  // (where to ask; the receipts are what proves it)
                               done(hf::AccountRow{.status = answer.status, .role = answer.role, .hosting = answer.hosting, .relationship = answer.relationship});
                             },
                             weak_.GetWeakPtr(), run_, std::move(done)));
}

void HostedFollow::FetchReceipts(std::function<void(hf::Receipts)> done) { NextReceipts(run_, std::move(done)); }

// sync::HostingReceipts decides which pages there are and whether they hold together; each one it names that is not here yet is asked for.
void HostedFollow::NextReceipts(uint64_t run, std::function<void(hf::Receipts)> done) {
  if (!Current(run)) return;
  receipts_ = follow_core::ReadReceipts(pages_);
  if (!receipts_.missing) return done(receipts_.state);
  cloud::CloudAccount* acting = Acting(account_);
  if (!acting || pages_.size() >= kReceiptPagesAsked) return done(hf::Receipts::kLater);
  acting->HostedMoveCall("GET", kReceiptsPath + base::NumberToString(*receipts_.missing), "",
                         base::BindOnce(
                             [](base::WeakPtr<HostedFollow> self, uint64_t run, int64_t after, std::function<void(hf::Receipts)> done, int status, std::string body) {
                               if (!self || !self->Current(run)) return;
                               self->pages_[after] = {std::max(status, 0), std::move(body)};
                               self->NextReceipts(run, std::move(done));
                             },
                             weak_.GetWeakPtr(), run, *receipts_.missing, std::move(done)));
}

void HostedFollow::ReadPairing(std::function<void(hf::Read)> done) {
  auto* join = DesktopSyncJoin::Get();
  if (receipts_.device.empty() || join->account_owner() != account_) return done(hf::Read());
  // The computer the receipts name last: what the replica calls it, and what its Bonjour record and pairing code must say.
  const bool asked = join->PostToReplica<follow_core::Pairing>(
      base::BindOnce([](std::string device, SyncReplicaService* service, base::FilePath) { return follow_core::ReadPairing(service, device); }, receipts_.device),
      base::BindOnce(
          [](base::WeakPtr<HostedFollow> self, uint64_t run, std::function<void(hf::Read)> done, follow_core::Pairing pairing) {
            if (!self || !self->Current(run)) return;
            self->pairing_ = pairing;
            done(hf::Read{.ok = pairing.ok, .removed = pairing.removed, .new_key = self->receipts_.key, .computer = pairing.computer});
          },
          weak_.GetWeakPtr(), run_, done));
  if (!asked) done(hf::Read());
}

// ---- Where the computer is ----
void HostedFollow::FindAddresses(std::function<void(std::vector<hf::Address>)> done) {
  base::ThreadPool::PostTaskAndReplyWithResult(FROM_HERE, {base::MayBlock()}, base::BindOnce(&ReadOwnNetwork),
                                               base::BindOnce(&HostedFollow::OnOwnNetwork, weak_.GetWeakPtr(), run_, std::move(done)));
}

void HostedFollow::OnOwnNetwork(uint64_t run, std::function<void(std::vector<hf::Address>)> done, OwnNetwork own) {
  if (!Current(run)) return;
  if (!own.ok || own.interfaces.empty()) return AskForCode(run, std::move(done));
  browser_ = std::make_unique<SyncBonjourBrowser>();
  const bool looking = browser_->Start(
      base::Milliseconds(rediscovery::kBrowseWindowMs), own.interfaces,
      base::BindOnce(
          [](base::WeakPtr<HostedFollow> self, uint64_t run, std::vector<std::string> own_addresses, std::set<uint32_t> interfaces,
             std::function<void(std::vector<hf::Address>)> done, SyncBonjourBrowser::Outcome outcome) {
            if (!self || !self->Current(run)) return;
            std::vector<rediscovery::Candidate> found;
            for (SyncBonjourBrowser::Service& service : outcome.services) {
              rediscovery::Candidate one;
              one.name = std::move(service.name);
              one.host = std::move(service.host);
              one.port = service.port;
              one.interface_index = service.interface_index;
              one.txt = std::move(service.txt);
              found.push_back(std::move(one));
            }
            // (No saved route is left out: a library that went away and came back may be at the address it had.)
            rediscovery::Identity identity;
            identity.vault_hint = self->pairing_.hint;
            identity.hub_device = self->receipts_.device;
            identity.own_addresses = std::move(own_addresses);
            identity.interfaces = std::move(interfaces);
            for (const rediscovery::Candidate& one : rediscovery::Order(std::move(found), identity)) self->nearby_.push_back({one.host, one.port});
            // The computer is asked through the account when the network shows nothing, or what it showed did not do last time.
            if (self->nearby_.empty() || self->view_.waiting) return self->AskForCode(run, done);
            self->Found(done);
          },
          weak_.GetWeakPtr(), run, own.addresses, own.interfaces, done));
  if (!looking) {
    browser_.reset();
    AskForCode(run, std::move(done));
  }
}

void HostedFollow::AskForCode(uint64_t run, std::function<void(std::vector<hf::Address>)> done) {
  if (!Current(run)) return;
  cloud::CloudAccount* acting = Acting(account_);
  // (A computer that asks for no link through the account finds the library on the network or over the VPN.)
  if (!acting || !cloud::MayLinkThroughAccount()) return Found(std::move(done));
  acting->HostedMoveCall("POST", kLinkPath, R"({"name":"Crescent Browser on Mac","platform":"macos"})",
                         base::BindOnce(
                             [](base::WeakPtr<HostedFollow> self, uint64_t run, std::function<void(std::vector<hf::Address>)> done, int status, std::string body) {
                               if (!self || !self->Current(run)) return;
                               const std::string id = Text(body, "id");
                               if (status != 201 || !cloud::IsLinkId(id)) return self->Found(done);
                               self->PollCode(run, id, kCodePolls, done);
                             },
                             weak_.GetWeakPtr(), run, done));
}

void HostedFollow::PollCode(uint64_t run, std::string id, int left, std::function<void(std::vector<hf::Address>)> done) {
  if (!Current(run)) return;
  if (left <= 0) return Found(std::move(done));
  code_timer_.Start(FROM_HERE, kCodePollGap, base::BindOnce(
      [](base::WeakPtr<HostedFollow> self, uint64_t run, std::string id, int left, std::function<void(std::vector<hf::Address>)> done) {
        if (!self || !self->Current(run)) return;
        cloud::CloudAccount* acting = self->Acting(self->account_);
        if (!acting) return self->Found(done);
        acting->HostedMoveCall("GET", std::string(kLinkPath) + "/" + id, "",
                               base::BindOnce(
                                   [](base::WeakPtr<HostedFollow> self, uint64_t run, std::string id, int left, std::function<void(std::vector<hf::Address>)> done,
                                      int status, std::string body) {
                                     if (!self || !self->Current(run)) return;
                                     const std::string code = Text(body, "code");
                                     if (status == 404) return self->Found(done);
                                     if (status != 200 || code.empty()) return self->PollCode(run, id, left - 1, done);
                                     // Only the addresses are taken, and only from the code of the computer the receipts name.
                                     self->linked_ = follow_core::CodeRoutes(code, self->receipts_.key, self->pairing_.vault);
                                     self->Found(done);
                                   },
                                   self, run, id, left, done));
      },
      weak_.GetWeakPtr(), run, id, left, done));
}

void HostedFollow::Found(std::function<void(std::vector<hf::Address>)> done) {
  std::vector<hf::Address> vpn;
  if (!pairing_.vpn_host.empty()) vpn.push_back({pairing_.vpn_host, pairing_.vpn_port});
  done(hf::Addresses(nearby_, linked_, vpn));
}

void HostedFollow::Probe(const hf::Address& address, const std::string& key, std::function<void(bool)> done) {
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock()},
      base::BindOnce(
          [](hf::Address address, std::string key) {
            const std::optional<std::string> there = HubKeyAt(address.host, address.port, false);
            return there && *there == key;
          },
          address, key),
      base::BindOnce([](std::function<void(bool)> done, bool there) { done(there); }, std::move(done)));
}

void HostedFollow::Follow(const std::optional<hf::Address>& address, std::function<void(hf::Answer)> done) {
  auto* join = DesktopSyncJoin::Get();
  if (receipts_.list.empty() || join->account_owner() != account_) return done(hf::Answer());
  const bool asked = join->PostToReplica<hf::Answer>(
      base::BindOnce(
          [](std::string receipts, std::optional<hf::Address> address, bool to_cloud, scoped_refptr<HostedNetwork> network, std::shared_ptr<std::atomic<bool>> cancelled,
             SyncReplicaService* service, base::FilePath) { return follow_core::Follow(service, receipts, address, to_cloud, std::move(network), std::move(cancelled)); },
          receipts_.list, address, to_cloud_, Network(), cancelled_),
      base::BindOnce(
          [](base::WeakPtr<HostedFollow> self, uint64_t run, std::function<void(hf::Answer)> done, hf::Answer answer) {
            if (self && self->Current(run)) done(answer);
          },
          weak_.GetWeakPtr(), run_, done));
  if (!asked) done(hf::Answer());
}

// ---- Writing ----
void HostedFollow::WriteNote(const std::string& personal, std::function<void(bool)> done) {
  cloud::CloudAccount* acting = Acting(account_);
  if (!acting) return done(false);
  PrefService* local = g_browser_process->local_state();
  const cloud::SlotRef ref = acting->OwnSlot();
  if (!cloud::IsMine(ref.kind)) return done(false);
  // A pairing saved before accounts had slots moves into its account's (its folder stays).
  if (ref.kind != cloud::SlotKind::kOwn) cloud::AdoptLegacy(local, ref.slot);
  auto slot = Slot(account_);
  if (!slot) return done(false);
  slot->follow = personal;
  cloud::SaveSlot(local, *slot);
  local->CommitPendingWrite(base::BindOnce(
      [](base::WeakPtr<HostedFollow> self, uint64_t run, std::function<void(bool)> done) {
        if (self && self->Current(run)) done(true);
      },
      weak_.GetWeakPtr(), run_, std::move(done)));
}

void HostedFollow::WriteMarker(const std::string& relationship, std::function<void(bool)> done) {
  const auto slot = Slot(account_);
  if (!slot) return done(false);
  const base::FilePath folder = UserData().AppendASCII(slot->folder);
  DesktopSyncJoin::Get()->RunBeside<bool>(
      folder,
      base::BindOnce(
          [](base::FilePath folder, std::string relationship, SyncReplicaService*) {
            return base::ImportantFileWriter::WriteFileAtomically(folder.AppendASCII("account"), relationship);
          },
          folder, relationship),
      base::BindOnce(
          [](base::WeakPtr<HostedFollow> self, uint64_t run, std::function<void(bool)> done, bool written) {
            if (self && self->Current(run)) done(written);
          },
          weak_.GetWeakPtr(), run_, std::move(done)));
}

void HostedFollow::WriteSlot(const std::string& relationship) {
  auto slot = Slot(account_);
  if (!slot) return;
  slot->relationship = relationship;
  slot->joined = relationship;
  cloud::SaveSlot(g_browser_process->local_state(), *slot);
}

// Every Profile signed in to the account: they share the one pairing, and each holds its own word of where the library is.
void HostedFollow::ForgetCloudChoice() {
  for (cloud::CloudAccount* one : SignedInTo(account_)) one->ForgetHostedChoice();
}

void HostedFollow::ForgetSessionRelationship() {
  for (cloud::CloudAccount* one : SignedInTo(account_)) one->FollowedLibrary();
}

void HostedFollow::Flush(std::function<void(bool)> done) {
  Profile* profile = nullptr;
  if (!Acting(account_, &profile)) return done(false);
  profile->GetPrefs()->CommitPendingWrite();
  g_browser_process->local_state()->CommitPendingWrite(base::BindOnce(
      [](base::WeakPtr<HostedFollow> self, uint64_t run, std::function<void(bool)> done) {
        if (self && self->Current(run)) done(true);
      },
      weak_.GetWeakPtr(), run_, std::move(done)));
}

void HostedFollow::ClearNote() {
  auto slot = Slot(account_);
  if (!slot || slot->follow.empty()) return;
  slot->follow.clear();
  cloud::SaveSlot(g_browser_process->local_state(), *slot);
}

// ---- The pairing ----
void HostedFollow::ClosePairing() { DesktopSyncJoin::Get()->CloseForFollow(account_); }

void HostedFollow::OpensAs(bool hosted, std::function<void(bool)> done) {
  const auto slot = Slot(account_);
  scoped_refptr<HostedNetwork> network = hosted ? Network() : nullptr;
  if (!slot || (hosted && !network)) return done(false);
  keychain_retry::GetEncryptor(g_browser_process->os_crypt_async(), keychain_retry::Ask::kQuietly, base::BindOnce(
      [](base::WeakPtr<HostedFollow> self, uint64_t run, base::FilePath folder, scoped_refptr<HostedNetwork> network, std::function<void(bool)> done,
         scoped_refptr<os_crypt_async::Encryptor> encryptor) {
        if (!self || !self->Current(run)) return;
        DesktopSyncJoin::Get()->RunBeside<bool>(
            folder, base::BindOnce(&OpensTask, folder, std::move(network), std::move(encryptor), self->cancelled_),
            base::BindOnce(
                [](base::WeakPtr<HostedFollow> self, uint64_t run, std::function<void(bool)> done, bool opens) {
                  if (self && self->Current(run)) done(opens);
                },
                self, run, std::move(done)));
      },
      weak_.GetWeakPtr(), run_, UserData().AppendASCII(slot->folder), std::move(network), std::move(done)));
}

void HostedFollow::OpenPairing(bool hosted, const std::string& relationship) {
  DesktopSyncJoin::Get()->UseAccountRelationship(relationship, account_, hosted ? Network() : nullptr);
}

}  // namespace crescent
