// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/sync_replica_service.h"

#include <stdlib.h>

#include <algorithm>
#include <chrono>
#include <iterator>
#include <utility>
#include <vector>

#include "base/files/file_util.h"
#include "base/strings/string_number_conversions.h"
#include "base/time/time.h"
#include "components/os_crypt/async/common/encryptor.h"
#include "crescent/sync_hub_keys.h"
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
constexpr size_t kProfileLimit = 64;
constexpr size_t kPreviewLimit = 256;
constexpr size_t kLabelLimit = 192;

std::vector<std::string> SealedSpaces() {
  std::vector<std::string> spaces(std::begin(sync::kSecretSpaces),
                                  std::end(sync::kSecretSpaces));
  spaces.push_back(sync::DesktopReplica::kSealedSpace);
  return spaces;
}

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

}  // namespace

struct SyncReplicaService::State {
  Clock::time_point deadline;
  SyncSqliteStore file;
  sync::providers::OpenSslCrypto crypto;
  std::unique_ptr<SyncSealedStore> protected_store;
  std::unique_ptr<sync::DesktopReplica> replica;
};

SyncReplicaService::SyncReplicaService(
    base::FilePath directory,
    scoped_refptr<const os_crypt_async::Encryptor> encryptor,
    std::shared_ptr<std::atomic<bool>> cancelled)
    : directory_(std::move(directory)),
      encryptor_(std::move(encryptor)),
      cancelled_(std::move(cancelled)) {}
SyncReplicaService::~SyncReplicaService() = default;

std::string SyncReplicaService::Open() {
  if (state_) return kOpened;
  if (!encryptor_ || directory_.empty() || *cancelled_) return kNotReady;
  try {
    const base::FilePath database = directory_.AppendASCII("replica.sqlite");
    if (!base::CreateDirectory(directory_) ||
        !base::SetPosixFilePermissions(directory_, base::FILE_PERMISSION_USER_MASK)) {
      return kStoreUnavailable;
    }
    auto state = std::make_unique<State>();
    if (!state->file.Open(database)) return kStoreUnavailable;
    state->protected_store = std::make_unique<SyncSealedStore>(
        state->file.table(), state->crypto.table(), encryptor_, SealedSpaces());
    state->replica = std::make_unique<sync::DesktopReplica>(
        sync::DesktopReplica::Config{
          .crypto = state->crypto.table(),
          .store = state->protected_store->table(),
          .transport = [state = state.get(), cancelled = cancelled_](
              const sync::DesktopHubRoute& route, const sync::HttpRequest& request) {
            return sync::SendToDesktopHub(route, request, state->deadline, *cancelled);
          },
          .now = [] { return base::Time::Now().InMillisecondsSinceUnixEpoch(); },
        });
    const sync::Json result = state->replica->Open();
    const sync::Json* ok = result.Get("ok");
    if (ok && ok->is_bool() && ok->as_bool()) state_ = std::move(state);
    return sync::CanonicalJson(result);
  } catch (...) {
    return kInternal;
  }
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
  if (!state_ || *cancelled_) return kNotReady;
  try {
    // The checkpoint, from the Hub that froze.
    state_->deadline = Clock::now() + std::chrono::seconds(60);
    const sync::Json fetched = state_->replica->HubCall("GET", "/v2/bootstrap", "");
    const sync::Json* status = fetched.Get("status");
    const sync::Json* body = fetched.Get("body");
    if (!status || !status->is_int() || status->as_int() != 200 || !body || !body->is_object()) return R"({"ok":false,"error":"UNAVAILABLE"})";
    const sync::Json moves = sync::ParseJson(moves_json);
    if (!moves.is_array()) return R"({"ok":false,"error":"BAD_HUB_MOVE"})";
    if (!base::CreateDirectory(staged) || !base::SetPosixFilePermissions(staged, base::FILE_PERMISSION_USER_MASK)) return kStoreUnavailable;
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

std::string StageReplicaFromHub(const base::FilePath& hub_dir, const base::FilePath& client_dir, scoped_refptr<const os_crypt_async::Encryptor> encryptor, const std::string& move_json,
                                const std::string& host, int port, const std::string& links_json) {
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
    const std::optional<sync::DesktopHubRoute> route = sync::DesktopHubRoute::Parse(host, port);
    if (!route) return R"({"ok":false,"error":"NO_ROUTE"})";
    std::vector<std::pair<std::string, std::string>> links;
    const sync::Json link_list = sync::ParseJson(links_json);
    if (!link_list.is_array()) return kInternal;
    for (const sync::Json& one : link_list.items()) links.emplace_back(Field(one, "local"), Field(one, "remote"));
    const sync::Json move = sync::ParseJson(move_json);
    if (!base::CreateDirectory(client_dir) || !base::SetPosixFilePermissions(client_dir, base::FILE_PERMISSION_USER_MASK)) return kStoreUnavailable;
    if (!replica_file.Open(client_dir.AppendASCII("replica.sqlite"))) return kStoreUnavailable;
    SyncSealedStore replica_sealed(replica_file.table(), crypto.table(), encryptor, SealedSpaces());
    const sync::Json result = sync::DesktopReplica::StageFromHub(crypto.table(), device_sealed.table(), replica_sealed.table(), scalar, move, *route, links,
                                                                 base::Time::Now().InMillisecondsSinceUnixEpoch());
    return sync::CanonicalJson(result);
  } catch (...) {
    return kInternal;
  }
}

std::optional<std::string> HubKeyAt(const std::string& host, int port, bool allow_loopback) {
  try {
    const auto route = sync::DesktopHubRoute::Parse(host, port, allow_loopback);
    if (!route) return std::nullopt;
    sync::HttpRequest hello;
    hello.method = "GET";
    hello.target = "/v2/hello";
    const std::atomic<bool> cancelled(false);
    const auto answer = sync::SendToDesktopHub(*route, hello, Clock::now() + std::chrono::seconds(4), cancelled, allow_loopback);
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
