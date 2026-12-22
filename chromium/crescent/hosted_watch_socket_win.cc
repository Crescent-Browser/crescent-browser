// Copyright 2026 Crescent Authors. MIT License.
// The watch socket on Windows, over Chromium's network service (hosted_watch_socket.mm is macOS's, over NSURLSession). The checks are the same: the sync origins only, no
// cookies, no credentials, no redirect (Chromium follows none for a WebSocket), the service's signature on the upgrade before anything is listened for, and nothing but the
// three short words. A caller of the network service cannot send a ping frame, and the service takes no message from a client, so a connection that died in silence is not
// told apart from a quiet one: the socket is opened again after a while (kReopenAfter), and every opening is followed by a pull (MacSync).
#include "crescent/hosted_watch_socket.h"

#include <array>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/strings/string_util.h"
#include "base/task/bind_post_task.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "crescent/cloud_endpoints.h"
#include "crescent/hosted_traffic.h"
#include "mojo/public/cpp/bindings/receiver.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "mojo/public/cpp/system/data_pipe.h"
#include "mojo/public/cpp/system/simple_watcher.h"
#include "net/base/isolation_info.h"
#include "net/storage_access_api/status.h"
#include "services/network/public/cpp/constants.h"
#include "services/network/public/mojom/client_security_state.mojom.h"
#include "services/network/public/mojom/ip_address_space.mojom.h"
#include "services/network/public/mojom/network_context.mojom.h"
#include "services/network/public/mojom/websocket.mojom.h"
#include "url/origin.h"
#include <native/core/sync/hub_client.h>
#include <native/core/sync/providers/openssl_crypto.h>

namespace crescent {
namespace {

// "changed", "joining" and "revoked" are all shorter than this; a longer message is not the service's.
constexpr size_t kMaxMessage = 16;
// The same work the slow pull of an open socket does (mac_sync_policy.h: kHostedReconcileMs).
constexpr base::TimeDelta kReopenAfter = base::Minutes(5);

// The socket's address for a request of the replica bound at `origin`: empty when it is not an address a device's proof may be sent to.
GURL SocketUrl(const GURL& origin, const std::string& target) {
  GURL::Replacements scheme;
  scheme.SetSchemeStr(origin.SchemeIs("http") ? "ws" : "wss");
  const GURL url = origin.ReplaceComponents(scheme).Resolve(target);
  if (url.SchemeIs("wss") && cloud::IsHostedSyncEndpoint(url)) return url;
#if !defined(OFFICIAL_BUILD)
  if (url.SchemeIs("ws") && cloud::IsTestSyncEndpoint(url)) return url;
#endif
  return GURL();
}

}  // namespace

struct HostedWatchSocket::State : public network::mojom::WebSocketHandshakeClient, public network::mojom::WebSocketClient {
  State(sync::HostedWatchRequest proof, base::RepeatingCallback<void(Event)> event) : proof_(std::move(proof)), event_(std::move(event)) {}

  void Connect(const GURL& url, network::mojom::NetworkContext* context) {
    url_ = url;
    std::vector<network::mojom::HttpHeaderPtr> headers;
    for (const auto& [name, value] : proof_.request.headers) headers.push_back(network::mojom::HttpHeader::New(name, value));
    GURL::Replacements web;
    web.SetSchemeStr(url.SchemeIs("wss") ? "https" : "http");
    const url::Origin origin = url::Origin::Create(url.ReplaceComponents(web));
    auto handshake = handshake_.BindNewPipeAndPassRemote();
    // Unretained: the receivers, the remote and the watcher are this object's and call nothing after it.
    handshake_.set_disconnect_handler(base::BindOnce(&State::Close, base::Unretained(this)));
    context->CreateWebSocket(
        url, /*requested_protocols=*/{}, net::StorageAccessApiStatus::kNone, net::IsolationInfo::CreateForInternalRequest(origin), std::move(headers),
        network::OriginatingProcessId::browser(), origin, network::mojom::ClientSecurityState::New(),
        network::mojom::kWebSocketOptionBlockAllCookies, net::MutableNetworkTrafficAnnotationTag(HostedTrafficFor(url)), std::move(handshake),
        // With none of these, a server's question (a password, a certificate) is answered by nothing and the connection fails.
        /*url_loader_network_observer=*/mojo::NullRemote(), /*auth_handler=*/mojo::NullRemote(), /*header_client=*/mojo::NullRemote(),
        /*throttling_profile_id=*/std::nullopt, network::GetNoOpNetworkRestrictionsId(),
        /*target_address_space=*/network::mojom::IPAddressSpace::kUnknown, /*target_network=*/std::nullopt);
  }

  // Said once, and later (event_ posts): the owner may put this object away on hearing it.
  void Close() {
    if (closed_) return;
    closed_ = true;
    open_ = false;
    watcher_.Cancel();
    handshake_.reset();
    client_.reset();
    socket_.reset();
    readable_.reset();
    writable_.reset();
    event_.Run(Event::kClosed);
  }

  // network::mojom::WebSocketHandshakeClient:
  void OnOpeningHandshakeStarted(network::mojom::WebSocketHandshakeRequestPtr request) override {}
  void OnFailure(const std::string& message, int net_error, int response_code) override { Close(); }
  void OnConnectionEstablished(mojo::PendingRemote<network::mojom::WebSocket> socket, mojo::PendingReceiver<network::mojom::WebSocketClient> client,
                               network::mojom::WebSocketHandshakeResponsePtr response, mojo::ScopedDataPipeConsumerHandle readable,
                               mojo::ScopedDataPipeProducerHandle writable) override {
    if (closed_ || open_) return;
    std::optional<std::string> signature;
    for (const auto& header : response->headers) {
      if (!base::EqualsCaseInsensitiveASCII(header->name, "Crescent-Hub-Signature")) continue;
      if (signature) return Close();  // two of them: not an answer to take one from
      signature = header->value;
    }
    sync::providers::OpenSslCrypto provider;
    const sync::Crypto crypto(provider.table());
    // Over HTTP/2 the same upgrade is a 200; the service signed it as the 101 it is over HTTP/1.1.
    const int status = response->status_code == 200 ? 101 : response->status_code;
    if (response->url != url_ || !signature || !proof_.VerifyUpgrade(crypto, status, *signature)) return Close();

    socket_.Bind(std::move(socket));
    client_.Bind(std::move(client));
    readable_ = std::move(readable);
    writable_ = std::move(writable);  // nothing is ever written; kept so that the service does not see its end closed
    // The handshake's pipe ends now that the connection has its own.
    handshake_.set_disconnect_handler(base::DoNothing());
    client_.set_disconnect_handler(base::BindOnce(&State::Close, base::Unretained(this)));
    socket_.set_disconnect_handler(base::BindOnce(&State::Close, base::Unretained(this)));
    if (watcher_.Watch(readable_.get(), MOJO_HANDLE_SIGNAL_READABLE,
                       base::BindRepeating([](State* self, MojoResult) { self->Read(); }, base::Unretained(this))) != MOJO_RESULT_OK) {
      return Close();
    }
    socket_->StartReceiving();
    open_ = true;
    opened_ = base::Time::Now();
    event_.Run(Event::kOpened);
  }

  // network::mojom::WebSocketClient:
  void OnDataFrame(bool fin, network::mojom::WebSocketMessageType type, uint64_t length) override {
    if (!open_) return;
    // A text message, whole or in pieces; nothing binary.
    const bool expected = in_message_ ? type == network::mojom::WebSocketMessageType::CONTINUATION : type == network::mojom::WebSocketMessageType::TEXT;
    if (!expected || length > kMaxMessage - message_.size()) return Close();
    in_message_ = true;
    last_frame_ = fin;
    pending_ = static_cast<size_t>(length);
    client_.Pause();  // the next frame's bytes are behind this one's in the pipe
    Read();
  }
  void OnDropChannel(bool was_clean, uint16_t code, const std::string& reason) override { Close(); }
  void OnClosingHandshake() override {}

  void Read() {
    while (pending_ > 0) {
      std::array<uint8_t, kMaxMessage> bytes;
      size_t read = 0;
      const MojoResult result = readable_->ReadData(MOJO_READ_DATA_FLAG_NONE, base::span(bytes).first(pending_), read);
      if (result == MOJO_RESULT_SHOULD_WAIT) return watcher_.ArmOrNotify();
      if (result != MOJO_RESULT_OK) return Close();
      message_.append(bytes.begin(), bytes.begin() + read);
      pending_ -= read;
    }
    client_.Resume();
    if (!last_frame_) return;
    const std::string message = std::exchange(message_, std::string());
    in_message_ = false;
    if (message == "changed") event_.Run(Event::kChanged);
    else if (message == "joining") event_.Run(Event::kJoining);
    else if (message == "revoked") event_.Run(Event::kRevoked);
    else Close();
  }

  const sync::HostedWatchRequest proof_;
  const base::RepeatingCallback<void(Event)> event_;
  GURL url_;
  mojo::Receiver<network::mojom::WebSocketHandshakeClient> handshake_{this};
  mojo::Receiver<network::mojom::WebSocketClient> client_{this};
  mojo::Remote<network::mojom::WebSocket> socket_;
  mojo::ScopedDataPipeConsumerHandle readable_;
  mojo::ScopedDataPipeProducerHandle writable_;
  mojo::SimpleWatcher watcher_{FROM_HERE, mojo::SimpleWatcher::ArmingPolicy::MANUAL};
  std::string message_;
  size_t pending_ = 0;
  bool in_message_ = false, last_frame_ = false, open_ = false, closed_ = false;
  base::Time opened_;
};

HostedWatchSocket::HostedWatchSocket(const GURL& origin, sync::HostedWatchRequest request, base::RepeatingCallback<void(Event)> event,
                                     network::mojom::NetworkContext* context) {
  const GURL url = SocketUrl(origin, request.request.target);
  state_ = std::make_unique<State>(std::move(request), base::BindPostTaskToCurrentDefault(std::move(event)));
  if (url.is_empty() || !context) {
    state_->Close();
  } else {
    state_->Connect(url, context);
  }
}

HostedWatchSocket::~HostedWatchSocket() = default;  // the closed pipes close the connection

void HostedWatchSocket::Ping(base::OnceCallback<void(bool)> done) {
  // No ping frame to send (above): a connection the network service still holds is well until it is old enough to be opened again. A clock set back counts as old.
  const base::TimeDelta age = base::Time::Now() - state_->opened_;
  const bool ok = state_->open_ && !age.is_negative() && age < kReopenAfter;
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(std::move(done), ok));
}

}  // namespace crescent
