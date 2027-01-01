// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/sync_replica_service.h"

#include <stdlib.h>

#include <algorithm>
#include <chrono>
#include <iterator>
#include <utility>
#include <vector>

#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/memory/ref_counted.h"
#include "base/strings/string_util.h"
#include "base/synchronization/waitable_event.h"
#include "base/task/sequenced_task_runner.h"
#include "net/base/load_flags.h"
#include "net/http/http_response_headers.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/cpp/simple_url_loader_stream_consumer.h"
#include "services/network/public/mojom/url_response_head.mojom.h"
#include "url/gurl.h"
#include "base/strings/string_number_conversions.h"
#include "base/time/time.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "crescent/cloud_account_policy.h"
#include "crescent/hosted_traffic.h"
#include "crescent/hub_move_policy.h"
#include "crescent/private_folder.h"
#include "crescent/sync_hub_keys.h"
#include "crescent/sync_qa_folder.h"
#include "crescent/sync_sealed_store.h"
#include "crescent/sync_sqlite_store.h"
#include <native/core/sync/desktop.h>
#include <native/core/sync/desktop_replica.h>
#include <native/core/sync/desktop_transport.h>
#include <native/core/sync/providers/openssl_crypto.h>

namespace crescent {
namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kPassLimit = std::chrono::seconds(10);
constexpr auto kSweepLimit = std::chrono::seconds(60);  // a sweep's report of a large library lists every file first
constexpr size_t kProfileLimit = 64;
constexpr size_t kPreviewLimit = 256;
constexpr size_t kLabelLimit = 192;

constexpr char kOpened[] = R"({"ok":true})";
constexpr char kNotReady[] = R"({"ok":false,"error":"NOT_READY"})";
constexpr char kStoreUnavailable[] = R"({"ok":false,"error":"STORE_UNAVAILABLE"})";
constexpr char kInternal[] = R"({"ok":false,"error":"INTERNAL"})";
constexpr char kBadBinding[] = R"({"ok":false,"error":"BAD_PROFILE_BINDING"})";
constexpr char kProjectionTooLarge[] = R"({"ok":false,"error":"PROJECTION_TOO_LARGE"})";

std::string Field(const sync::Json& row, const char* key) {
  const sync::Json* value = row.Get(key);
  return value && value->is_string() ? value->as_string() : std::string();
}

std::string Label(std::string text) {
  if (text.size() > kLabelLimit) {
    size_t size = kLabelLimit;
    while ((static_cast<unsigned char>(text[size]) & 0xc0) == 0x80) --size;
    text.resize(size);
  }
  for (char& c : text) {
    const auto byte = static_cast<unsigned char>(c);
    if (byte < 0x20 || byte == 0x7f) c = ' ';
  }
  return text;
}

void AddPreview(sync::Json* status, const sync::Json& answer, bool profiles) {
  const char* key = profiles ? "profiles" : "nodes";
  const auto* field = answer.Get(key);
  if (!field || !field->is_array()) return;
  const size_t limit = profiles ? kProfileLimit : kPreviewLimit;
  sync::Json bounded = sync::Json::MakeArray();
  for (const auto& row : field->items()) {
    if (bounded.items().size() == limit) break;
    sync::Json safe = sync::Json::MakeObject();
    safe.Set("id", Field(row, "id"));
    if (profiles) {
      safe.Set("name", Label(Field(row, "name")));
    } else {
      safe.Set("type", Field(row, "type"));
      safe.Set("parent", Field(row, "parent"));
      const auto* meta = row.Get("meta");
      const auto* content = row.Get("content");
      safe.Set("label", Label(meta ? Field(*meta, "name") :
                              (content ? Field(*content, "title") : std::string())));
    }
    bounded.Push(std::move(safe));
  }
  status->Set(profiles ? "profilesTruncated" : "nodesTruncated", field->items().size() > limit);
  status->Set(key, std::move(bounded));
}

constexpr size_t kVaultIdLength = 22;
constexpr std::string_view kVaultPrefix = "/v2/vaults/";
struct HostedReply : base::RefCountedThreadSafe<HostedReply> {
  base::WaitableEvent completed;
  sync::HttpResponse response = {.status = 0};
 private:
  friend class base::RefCountedThreadSafe<HostedReply>;
  ~HostedReply() = default;
};

// Keep the protocol's size limits, including snapshots larger than the
// loader's DownloadToString limit. The consumer owns its loader and releases
// itself when the stream finishes, exceeds its bound or detects cancellation.
class HostedStream final : public network::SimpleURLLoaderStreamConsumer {
 public:
  HostedStream(std::unique_ptr<network::SimpleURLLoader> loader,
               std::shared_ptr<std::atomic<bool>> cancelled,
               size_t limit, scoped_refptr<HostedReply> reply)
      : loader_(std::move(loader)), cancelled_(std::move(cancelled)),
        limit_(limit), reply_(std::move(reply)) {}

  void Start(network::SharedURLLoaderFactory* factory) {
    loader_->DownloadAsStream(factory, this);
  }

 private:
  ~HostedStream() override = default;

  void OnDataReceived(std::string_view bytes, base::OnceClosure resume) override {
    if (*cancelled_ || bytes.size() > limit_ - body_.size()) {
      OnComplete(false);
      return;
    }
    body_.append(bytes);
    std::move(resume).Run();
  }

  void OnComplete(bool success) override {
    if (success && !*cancelled_ && loader_->ResponseInfo() &&
        loader_->ResponseInfo()->headers) {
      const auto& headers = *loader_->ResponseInfo()->headers;
      reply_->response.status = headers.response_code();
      if (const auto signature = headers.GetNormalizedHeader("crescent-hub-signature")) {
        reply_->response.headers.emplace("crescent-hub-signature", *signature);
      }
      reply_->response.body = std::move(body_);
    }
    reply_->completed.Signal();
    delete this;
  }

  void OnRetry(base::OnceClosure start_retry) override {
    body_.clear();
    std::move(start_retry).Run();
  }

  std::unique_ptr<network::SimpleURLLoader> loader_;
  std::shared_ptr<std::atomic<bool>> cancelled_;
  size_t limit_;
  scoped_refptr<HostedReply> reply_;
  std::string body_;
};

// A file of a move goes to the move's own path (/v2/hosting/<moveId>/blob/<hash>): it is as large as a file sent anywhere else.
bool IsFileTarget(std::string_view target) {
  return target.find("/blob/") != std::string_view::npos;
}

void LoadHostedRequest(scoped_refptr<HostedNetwork> network,
                       std::shared_ptr<std::atomic<bool>> cancelled,
                       Clock::time_point deadline,
                       sync::HttpRequest call,
                       size_t response_limit,
                       scoped_refptr<HostedReply> reply) {
  const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now());
  // (A sign-out may have begun since the worker asked: nothing of the library starts after it.)
  if (*cancelled || remaining.count() <= 0 || (call.withheld && call.withheld())) {
    reply->completed.Signal();
    return;
  }
  const scoped_refptr<network::SharedURLLoaderFactory> factory = network->factory();
  if (!factory) {
    reply->completed.Signal();
    return;
  }
  const GURL url = network->origin().Resolve(call.target);
  if (!url.is_valid() || url.DeprecatedGetOriginAsURL() != network->origin() || url.PathForRequest() != call.target) {
    reply->completed.Signal();
    return;
  }
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = url;
  request->method = call.method;
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  request->redirect_mode = network::mojom::RedirectMode::kError;
  request->load_flags = net::LOAD_DISABLE_CACHE;
  for (const auto& [name, value] : call.headers) {
    const std::string key = base::ToLowerASCII(name);
    if (key == "crescent-device" || key == "crescent-signature" ||
        key == "crescent-timestamp" || key == "crescent-nonce" || key == "crescent-protocol") {
      request->headers.SetHeader(name, value);
    }
  }
  const net::NetworkTrafficAnnotationTag traffic = HostedTrafficFor(request->url);
  auto loader = network::SimpleURLLoader::Create(std::move(request), traffic);
  if (!call.body.empty()) {
    loader->AttachStringForUpload(std::move(call.body),
        call.method == "PUT" && IsFileTarget(call.target)
            ? "application/octet-stream" : "application/json");
  }
  loader->SetAllowHttpErrorResults(true);
  loader->SetTimeoutDuration(base::Milliseconds(remaining.count()));
  auto* stream = new HostedStream(std::move(loader), std::move(cancelled),
                                  response_limit, std::move(reply));
  stream->Start(factory.get());
}

sync::HttpResponse SendHostedRequest(
    scoped_refptr<HostedNetwork> network,
    std::shared_ptr<std::atomic<bool>> cancelled, Clock::time_point deadline,
    const sync::HttpRequest& request, const std::function<bool()>& gave_up = {}) {
  constexpr size_t kInnerStart = kVaultPrefix.size() + kVaultIdLength;
  if (!request.target.starts_with(kVaultPrefix) ||
      request.target.size() < kInnerStart + 4 ||
      request.target.compare(kInnerStart, 4, "/v2/") != 0 ||
      *cancelled) return {.status = 0};
  const auto inner = request.target.substr(kInnerStart);
  const std::string limited = IsFileTarget(inner) ? std::string("/v2/blob/") : inner;
  if (request.body.size() > sync::RequestBodyLimit(limited)) return {.status = 0};
  const auto reply = base::MakeRefCounted<HostedReply>();
  const scoped_refptr<base::SequencedTaskRunner> runner = network->owning_task_runner();
  if (!runner->PostTask(FROM_HERE, base::BindOnce(&LoadHostedRequest, std::move(network),
      cancelled, deadline, request, sync::ResponseBodyLimit(limited), reply))) return {.status = 0};
  while (!*cancelled && !(gave_up && gave_up()) && Clock::now() < deadline) {
    if (reply->completed.TimedWait(base::Milliseconds(100))) return std::move(reply->response);
  }
  return {.status = 0};
}

}  // namespace

std::vector<std::string> ReplicaSealedSpaces() {
  std::vector<std::string> spaces(std::begin(sync::kSecretSpaces),
                                  std::end(sync::kSecretSpaces));
  spaces.push_back(sync::DesktopReplica::kSealedSpace);
  return spaces;
}

sync::HttpResponse SendMoveRequest(scoped_refptr<HostedNetwork> network,
                                   std::shared_ptr<std::atomic<bool>> cancelled,
                                   base::TimeDelta budget,
                                   const std::function<bool()>& gave_up,
                                   const sync::HttpRequest& request) {
  return SendHostedRequest(std::move(network), std::move(cancelled),
                           Clock::now() + std::chrono::milliseconds(budget.InMilliseconds()), request, gave_up);
}

struct SyncReplicaService::State {
  Clock::time_point deadline;
  uint64_t serial = 0;
  SyncSqliteStore file;
  sync::providers::OpenSslCrypto crypto;
  std::unique_ptr<SyncSealedStore> protected_store;
  std::unique_ptr<sync::DesktopReplica> replica;
};

HostedNetwork::HostedNetwork(scoped_refptr<base::SequencedTaskRunner> runner,
                             scoped_refptr<network::SharedURLLoaderFactory> factory, GURL origin, std::string realm)
    : base::RefCountedDeleteOnSequence<HostedNetwork>(std::move(runner)),
      factory_(std::move(factory)), origin_(std::move(origin)), realm_(std::move(realm)) {}
HostedNetwork::HostedNetwork(scoped_refptr<base::SequencedTaskRunner> runner, FactoryGetter getter, GURL origin, std::string realm)
    : base::RefCountedDeleteOnSequence<HostedNetwork>(std::move(runner)),
      getter_(std::move(getter)), origin_(std::move(origin)), realm_(std::move(realm)) {}
HostedNetwork::~HostedNetwork() = default;
scoped_refptr<network::SharedURLLoaderFactory> HostedNetwork::factory() const { return getter_ ? getter_.Run() : factory_; }

SyncReplicaService::SyncReplicaService(
    base::FilePath directory,
    scoped_refptr<const os_crypt_async::Encryptor> encryptor,
    std::shared_ptr<std::atomic<bool>> cancelled,
    scoped_refptr<HostedNetwork> hosted,
    bool loopback_hub,
    std::shared_ptr<std::atomic<bool>> publish_held,
    bool ask_test_hub)
    : directory_(std::move(directory)),
      encryptor_(std::move(encryptor)),
      cancelled_(std::move(cancelled)),
      hosted_(std::move(hosted)),
      loopback_hub_(loopback_hub),
      publish_held_(std::move(publish_held)),
      ask_test_hub_(ask_test_hub) {}
SyncReplicaService::~SyncReplicaService() = default;

std::string SyncReplicaService::Open() {
  if (state_) return kOpened;
  if (!encryptor_ || directory_.empty() || *cancelled_) return kNotReady;
  try {
    const base::FilePath database = directory_.AppendASCII("replica.sqlite");
    if (!MakePrivateFolder(directory_)) {
      return kStoreUnavailable;
    }
    auto state = std::make_unique<State>();
    if (!state->file.Open(database)) return kStoreUnavailable;
    state->protected_store = std::make_unique<SyncSealedStore>(
        state->file.table(), state->crypto.table(), encryptor_, ReplicaSealedSpaces());
    sync::DesktopReplica::Config config{
          .crypto = state->crypto.table(),
          .store = state->protected_store->table(),
          .transport = [state = state.get(), cancelled = cancelled_, loopback = loopback_hub_](
              const sync::DesktopHubRoute& route, const sync::HttpRequest& request) {
            return sync::SendToDesktopHub(route, request, state->deadline, *cancelled, loopback);
          },
          .now = [] { return base::Time::Now().InMillisecondsSinceUnixEpoch(); },
          .allow_loopback = loopback_hub_,
          // (The Hub's own word that it is a test Hub is asked and kept only for a pairing made in a data folder marked for tests: sync_qa_folder.h.)
          .ask_test_hub = ask_test_hub_ && HasSyncQaMark(directory_.DirName()),
        };
    if (publish_held_) config.publish_held = [held = publish_held_] { return held->load(); };
    if (hosted_) {
      config.hosted_realm = hosted_->realm();
      config.hosted_transport = [state = state.get(), this](const sync::HttpRequest& request) {
        return SendHostedRequest(hosted_, cancelled_, state->deadline, request);
      };
    }
    state->replica = std::make_unique<sync::DesktopReplica>(std::move(config));
    const sync::Json result = state->replica->Open();
    const sync::Json* ok = result.Get("ok");
    static std::atomic<uint64_t> opened{0};
    state->serial = ++opened;
    if (ok && ok->is_bool() && ok->as_bool()) state_ = std::move(state);
    return sync::CanonicalJson(result);
  } catch (...) {
    return kInternal;
  }
}

bool SyncReplicaService::Lend(base::TimeDelta budget, base::FunctionRef<void(const LentReplica&)> use) {
  if (*cancelled_) return false;
  if (!state_) {
    if (!base::PathExists(directory_.AppendASCII("replica.sqlite"))) return false;
    Open();
    if (!state_) return false;
  }
  state_->deadline = Clock::now() + std::chrono::milliseconds(budget.InMilliseconds());
  use(LentReplica{.replica = state_->replica.get(),
                  .crypto = state_->crypto.table(),
                  .store = state_->protected_store->table(),
                  .serial = state_->serial});
  return true;
}

std::string SyncReplicaService::Pair(const std::string& code, const std::string& name) {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    state_->deadline = Clock::now() + kPassLimit;
    return sync::CanonicalJson(state_->replica->PairStart(code, name));
  } catch (...) {
    return kInternal;
  }
}

std::string SyncReplicaService::Hosted(const std::string& action,
                                       const std::string& arguments) {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    const sync::Json parsed = sync::ParseJson(arguments);
    // Refused here, whatever asked (cloud_account_policy.h: MayFoundCloudLibrary): the founder's vault is not made and no claim for one is signed.
    const sync::Json* founder = action == "prepare" ? parsed.Get("founder") : nullptr;
    if (!cloud::MayFoundCloudLibrary() && (action == "proof" || (founder && founder->is_bool() && founder->as_bool()))) return kNotReady;
    state_->deadline = Clock::now() + (action == "sweep" ? kSweepLimit : kPassLimit);
    return sync::CanonicalJson(state_->replica->Hosted(action, parsed));
  } catch (...) {
    return kInternal;
  }
}

std::string SyncReplicaService::CheckApproval() {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    state_->deadline = Clock::now() + kPassLimit;
    return sync::CanonicalJson(state_->replica->PairPoll());
  } catch (...) {
    return kInternal;
  }
}

std::string SyncReplicaService::CancelPairing(bool expired_only) {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    state_->deadline = Clock::now() + kPassLimit;
    return sync::CanonicalJson(state_->replica->CancelPairing(expired_only));
  } catch (...) {
    return kInternal;
  }
}

std::string SyncReplicaService::Sync() {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    state_->deadline = Clock::now() + kPassLimit;
    return sync::CanonicalJson(state_->replica->Sync());
  } catch (...) {
    return kInternal;
  }
}

std::string SyncReplicaService::VerifyRoute(const std::string& host, int port) {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    state_->deadline = Clock::now() + kPassLimit;
    return sync::CanonicalJson(state_->replica->ReplaceRoute(host, port));
  } catch (...) {
    return kInternal;
  }
}

std::string SyncReplicaService::AdoptRoute(const std::string& host, int port, uint32_t interface_index, const std::function<bool(const std::function<void()>&)>& guard) {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    state_->deadline = Clock::now() + kPassLimit;
    return sync::CanonicalJson(state_->replica->AdoptRoute(host, port, interface_index, guard));
  } catch (...) {
    return kInternal;
  }
}

std::string SyncReplicaService::VerifyVpnRoute(const std::string& host, int port) {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    state_->deadline = Clock::now() + kPassLimit;
    return sync::CanonicalJson(state_->replica->VerifyVpnRoute(host, port));
  } catch (...) {
    return kInternal;
  }
}

std::string SyncReplicaService::ClearVpnRoute() {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    return sync::CanonicalJson(state_->replica->ClearVpnRoute());
  } catch (...) {
    return kInternal;
  }
}

std::string SyncReplicaService::BindQaProfile(const std::string& local_profile,
                                               const std::string& remote_profile) {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    return sync::CanonicalJson(state_->replica->BindProfile(local_profile, remote_profile));
  } catch (...) {
    return kInternal;
  }
}

std::string SyncReplicaService::ConfirmQaProjection(const std::string& local_profile,
                                                    int64_t cursor) {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    const auto projection = state_->replica->ReadProfile(local_profile);
    const auto* nodes = projection.Get("nodes");
    if (!nodes) return sync::CanonicalJson(projection);
    if (nodes->items().size() > kPreviewLimit) return kProjectionTooLarge;
    return sync::CanonicalJson(state_->replica->ConfirmProjection(local_profile, cursor));
  } catch (...) {
    return kInternal;
  }
}

std::string SyncReplicaService::CaptureQaPin(const std::string& local_profile,
                                             const std::string& event_id) {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    const auto status = state_->replica->Status();
    const auto remote_profile = Field(status, "remoteProfile");
    if (remote_profile.empty() || local_profile.empty() ||
        Field(status, "localProfile") != local_profile) return kBadBinding;
    return sync::CanonicalJson(
        state_->replica->CapturePin(local_profile, event_id, "fav:" + remote_profile,
                                    "https://example.test/crescent-join/" + event_id,
                                    "QA pin " + event_id));
  } catch (...) {
    return kInternal;
  }
}

std::string SyncReplicaService::Pull(int calls) {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    sync::Json last = sync::Json::MakeObject();
    for (int i = 0; i < std::max(1, calls); ++i) {
      state_->deadline = Clock::now() + kPassLimit;
      last = state_->replica->SyncPull();
      const auto* ok = last.Get("ok");
      const auto* complete = last.Get("complete");
      if (!ok || !ok->is_bool() || !ok->as_bool() || (complete && complete->is_bool() && complete->as_bool()) || *cancelled_) break;
    }
    return sync::CanonicalJson(last);
  } catch (...) {
    return kInternal;
  }
}

std::string SyncReplicaService::Watch(int wait_seconds) {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    state_->deadline = Clock::now() + std::chrono::seconds(5);
    return sync::CanonicalJson(state_->replica->Watch(wait_seconds));
  } catch (...) {
    return kInternal;
  }
}

std::unique_ptr<sync::HostedWatchRequest> SyncReplicaService::PrepareHostedWatch() {
  if (!state_ || *cancelled_ || !hosted_) return nullptr;
  try {
    if (auto request = state_->replica->PrepareHostedWatch())
      return std::make_unique<sync::HostedWatchRequest>(std::move(*request));
  } catch (...) {
  }
  return nullptr;
}

std::string SyncReplicaService::CallText(const std::string& action, const std::string& args_json) {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    state_->deadline = Clock::now() + (action == "sync" ? std::chrono::seconds(20) : kPassLimit);
    return state_->replica->CallText(action, args_json);
  } catch (...) {
    return kInternal;
  }
}

std::string SyncReplicaService::LinkProfile(const std::string& local_folder, const std::string& remote_profile) {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    return sync::CanonicalJson(state_->replica->LinkProfile(local_folder, remote_profile));
  } catch (...) {
    return kInternal;
  }
}

std::string SyncReplicaService::UnlinkProfile(const std::string& local_folder) {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    return sync::CanonicalJson(state_->replica->UnlinkProfile(local_folder));
  } catch (...) {
    return kInternal;
  }
}

std::string SyncReplicaService::LinkNoted(const std::string& remote_profile) {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    return sync::CanonicalJson(state_->replica->LinkNoted(remote_profile));
  } catch (...) {
    return kInternal;
  }
}

std::string SyncReplicaService::HubCall(const std::string& method, const std::string& target, const std::string& body_json) {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    // The checkpoint is the one long answer (up to 48 MiB on a local network).
    state_->deadline = Clock::now() + (target == "/v2/bootstrap" ? std::chrono::seconds(60) : kPassLimit);
    return sync::CanonicalJson(state_->replica->HubCall(method, target, body_json));
  } catch (...) {
    return kInternal;
  }
}

std::string SyncReplicaService::StageHub(const base::FilePath& staged, const std::string& moves_json) {
  // Not where this computer may not be the account's Hub (cloud_account_policy.h): before anything is asked of the Hub or written.
  if (!cloud::MayTakeOverHub() || !state_ || *cancelled_) return kNotReady;
  try {
    // The checkpoint, from the Hub that froze.
    state_->deadline = Clock::now() + std::chrono::seconds(60);
    const sync::Json fetched = state_->replica->HubCall("GET", "/v2/bootstrap", "");
    const sync::Json* status = fetched.Get("status");
    const sync::Json* body = fetched.Get("body");
    if (!status || !status->is_int() || status->as_int() != 200 || !body || !body->is_object()) return R"({"ok":false,"error":"UNAVAILABLE"})";
    const sync::Json moves = sync::ParseJson(moves_json);
    if (!moves.is_array()) return R"({"ok":false,"error":"BAD_HUB_MOVE"})";
    if (!MakePrivateFolder(staged)) return kStoreUnavailable;
    SyncSqliteStore device_file, hub_file;
    sync::providers::OpenSslCrypto crypto;
    if (!device_file.Open(staged.AppendASCII("device.sqlite")) || !hub_file.Open(staged.AppendASCII("hub.sqlite"))) return kStoreUnavailable;
    SyncSealedStore device_sealed(device_file.table(), crypto.table(), encryptor_, HubSealedSpaces());
    const sync::Json staged_result = sync::DesktopHub::StageFromReplica(crypto.table(), state_->protected_store->table(), device_sealed.table(), hub_file.table(), *body, moves.items(),
                                                                         base::Time::Now().InMillisecondsSinceUnixEpoch());
    const sync::Json* ok = staged_result.Get("ok");
    if (!ok || !ok->is_bool() || !ok->as_bool()) return sync::CanonicalJson(staged_result);
    // The device key, sealed where the Hub service reads it. It is never put in an answer, a log or a file of the clear.
    const sync::Json* scalar = staged_result.Get("scalar");
    if (!scalar || !scalar->is_string()) return kInternal;
    const sync::Bytes key = sync::DecodeBase64(scalar->as_string(), 32, 32);
    const std::string hex = base::HexEncode(key);
    const crescent_store* sealed = device_sealed.table();
    if (sealed->begin(sealed->user) != 0 ||
        sealed->put(sealed->user, kHubKeySpace, reinterpret_cast<const uint8_t*>(kHubKeyName), sizeof(kHubKeyName) - 1, reinterpret_cast<const uint8_t*>(hex.data()), hex.size()) != 0 ||
        sealed->commit(sealed->user) != 0) {
      sealed->rollback(sealed->user);
      return R"({"ok":false,"error":"SECRETS_UNAVAILABLE"})";
    }
    sync::Json answer = sync::Json::MakeObject();
    answer.Set("ok", true);
    if (const sync::Json* device = staged_result.Get("device")) answer.Set("device", *device);
    if (const sync::Json* head = staged_result.Get("head")) answer.Set("head", *head);
    if (const sync::Json* index = staged_result.Get("index")) answer.Set("index", *index);
    return sync::CanonicalJson(answer);
  } catch (...) {
    return kInternal;
  }
}

std::string SyncReplicaService::HostedHistory(const std::vector<base::FilePath>& hub_folders) const {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    const sync::Json own = sync::DesktopHub::HostedHistoryOf(state_->crypto.table(), state_->protected_store->table());
    const sync::Json* ok = own.Get("ok");
    if (!ok || !ok->is_bool() || !ok->as_bool()) return sync::CanonicalJson(own);
    const std::string vault = Field(own, "vault");
    const auto forbids = [&vault](const sync::Json& store) {
      const sync::Json* hosted = store.Get("hosted");
      return hub_move::StoreForbidsHandover(hosted && hosted->is_bool() && hosted->as_bool(), Field(store, "vault"), vault);
    };
    bool hosted = forbids(own);
    for (const base::FilePath& folder : hub_folders) {
      const base::FilePath database = folder.AppendASCII("hub.sqlite");
      if (hosted || !base::PathExists(database)) continue;
      SyncSqliteStore file;
      sync::providers::OpenSslCrypto crypto;
      if (!file.Open(database)) return kStoreUnavailable;
      const sync::Json other = sync::DesktopHub::HostedHistoryOf(crypto.table(), file.table());
      const sync::Json* read = other.Get("ok");
      if (!read || !read->is_bool() || !read->as_bool()) return sync::CanonicalJson(other);
      hosted = forbids(other);
    }
    sync::Json answer = sync::Json::MakeObject();
    answer.Set("ok", true);
    answer.Set("hosted", hosted);
    return sync::CanonicalJson(answer);
  } catch (...) {
    return kInternal;
  }
}

std::string SyncReplicaService::HubMac() const {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    return sync::CanonicalJson(state_->replica->HubMacRecord());
  } catch (...) {
    return kInternal;
  }
}

std::string SyncReplicaService::Links() const {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    sync::Json result = sync::Json::MakeObject();
    result.Set("ok", true);
    sync::Json list = sync::Json::MakeArray();
    for (const auto& link : state_->replica->LinkedProfiles()) {
      sync::Json one = sync::Json::MakeObject();
      one.Set("local", link.local);
      one.Set("remote", link.remote);
      if (!link.mark.empty()) one.Set("mark", link.mark);
      list.Push(std::move(one));
    }
    result.Set("links", std::move(list));
    return sync::CanonicalJson(result);
  } catch (...) {
    return kInternal;
  }
}

std::string SyncReplicaService::Status() const {
  if (!state_ || *cancelled_) return kNotReady;
  try {
    auto status = state_->replica->Status();
    const auto* cursor = status.Get("cursor");
    if (cursor && cursor->is_int()) status.Set("cursorText", std::to_string(cursor->as_int()));
    const auto* applied = status.Get("appliedCursor");
    if (applied && applied->is_int()) status.Set("appliedCursorText", std::to_string(applied->as_int()));
    status.Set("hubVpn", state_->replica->HubVpnRecord());
    status.Set("hubMac", state_->replica->HubMacRecord());
    AddPreview(&status, state_->replica->Profiles(), true);
    const std::string local = Field(status, "localProfile");
    if (!local.empty()) {
      AddPreview(&status, state_->replica->ReadProfile(local), false);
    }
    return sync::CanonicalJson(status);
  } catch (...) {
    return kInternal;
  }
}

std::optional<std::vector<std::string>> SavedLinkFoldersAt(const base::FilePath& client_dir, scoped_refptr<const os_crypt_async::Encryptor> encryptor) {
  const base::FilePath database = client_dir.AppendASCII("replica.sqlite");
  if (!base::PathExists(database)) return std::vector<std::string>();
  try {
    if (!encryptor) return std::nullopt;
    SyncSqliteStore file;
    sync::providers::OpenSslCrypto crypto;
    if (!file.Open(database)) return std::nullopt;
    SyncSealedStore sealed(file.table(), crypto.table(), encryptor, ReplicaSealedSpaces());
    std::vector<std::string> folders;
    for (const sync::DesktopReplica::Link& link : sync::DesktopReplica::SavedLinks(sealed.table())) folders.push_back(link.local);
    return folders;
  } catch (...) {
    return std::nullopt;
  }
}

std::string StageReplicaFromHub(const base::FilePath& hub_dir, const base::FilePath& client_dir, scoped_refptr<const os_crypt_async::Encryptor> encryptor, const std::string& move_json,
                                const std::string& host, int port, const std::string& links_json, bool allow_loopback) {
  try {
    if (!encryptor || hub_dir.empty() || client_dir.empty()) return kNotReady;
    SyncSqliteStore device_file, replica_file;
    sync::providers::OpenSslCrypto crypto;
    if (!device_file.Open(hub_dir.AppendASCII("device.sqlite"))) return kStoreUnavailable;
    SyncSealedStore device_sealed(device_file.table(), crypto.table(), encryptor, HubSealedSpaces());
    const crescent_store* stored = device_sealed.table();
    sync::Bytes scalar;
    {
      crescent_buffer key = {};
      if (stored->get(stored->user, kHubKeySpace, reinterpret_cast<const uint8_t*>(kHubKeyName), sizeof(kHubKeyName) - 1, &key) != 0) return R"({"ok":false,"error":"SECRETS_UNREADABLE"})";
      if (!key.data) return R"({"ok":false,"error":"KEY_LOST"})";
      const std::string hex(reinterpret_cast<const char*>(key.data), key.size);
      free(key.data);
      std::vector<uint8_t> bytes;
      if (!base::HexStringToBytes(hex, &bytes)) return R"({"ok":false,"error":"SECRETS_UNREADABLE"})";
      scalar.assign(bytes.begin(), bytes.end());
    }
    const std::optional<sync::DesktopHubRoute> route = sync::DesktopHubRoute::Parse(host, port, allow_loopback);
    if (!route) return R"({"ok":false,"error":"NO_ROUTE"})";
    std::vector<std::pair<std::string, std::string>> links;
    const sync::Json link_list = sync::ParseJson(links_json);
    if (!link_list.is_array()) return kInternal;
    for (const sync::Json& one : link_list.items()) links.emplace_back(Field(one, "local"), Field(one, "remote"));
    const sync::Json move = sync::ParseJson(move_json);
    if (!MakePrivateFolder(client_dir)) return kStoreUnavailable;
    if (!replica_file.Open(client_dir.AppendASCII("replica.sqlite"))) return kStoreUnavailable;
    SyncSealedStore replica_sealed(replica_file.table(), crypto.table(), encryptor, ReplicaSealedSpaces());
    const sync::Json result = sync::DesktopReplica::StageFromHub(crypto.table(), device_sealed.table(), replica_sealed.table(), scalar, move, *route, links,
                                                                 base::Time::Now().InMillisecondsSinceUnixEpoch());
    return sync::CanonicalJson(result);
  } catch (...) {
    return kInternal;
  }
}

std::optional<std::string> HubKeyAt(const std::string& host, int port, bool loopback_only) {
  try {
    const auto route = sync::DesktopHubRoute::Parse(host, port, loopback_only);
    if (!route) return std::nullopt;
    sync::HttpRequest hello;
    hello.method = "GET";
    hello.target = "/v2/hello";
    const std::atomic<bool> cancelled(false);
    const auto answer = sync::SendToDesktopHub(*route, hello, Clock::now() + std::chrono::seconds(4), cancelled, loopback_only);
    if (answer.status == 0) return std::nullopt;
    try {
      const sync::Json body = sync::ParseJson(answer.body);
      const sync::Json* hub = body.Get("hub");
      return hub && hub->is_object() ? Field(*hub, "publicKey") : std::string();
    } catch (const sync::ProtocolError&) {
      return std::string();
    }
  } catch (...) {
    return std::nullopt;
  }
}

}  // namespace crescent
