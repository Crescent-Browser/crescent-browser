// Copyright 2026 Crescent Authors. MIT License.
// The one-time listener on 127.0.0.1 that the browser is sent back to after a social sign-in. Included by the two platform halves only (cloud_social_auth.h), and used on the
// browser's IO sequence. It answers one request that carries this attempt's state, with a page that loads nothing, and nothing else.
#ifndef CRESCENT_CLOUD_SOCIAL_AUTH_SERVER_H_
#define CRESCENT_CLOUD_SOCIAL_AUTH_SERVER_H_

#include <memory>
#include <string>
#include <utility>

#include "base/functional/callback.h"
#include "crescent/cloud_social_auth.h"
#include "crescent/cloud_social_auth_page.h"
#include "net/base/ip_address.h"
#include "net/base/ip_endpoint.h"
#include "net/base/net_errors.h"
#include "net/log/net_log_source.h"
#include "net/server/http_server.h"
#include "net/server/http_server_request_info.h"
#include "net/socket/tcp_server_socket.h"
#include "net/traffic_annotation/network_traffic_annotation.h"

namespace crescent::cloud::social_server {

inline constexpr int kMaxConnections = 8;
inline constexpr int kMaxRequestBytes = 8 * 1024;
inline constexpr auto kLoopbackAnnotation = net::DefineNetworkTrafficAnnotation(
    "crescent_social_loopback", R"(
      semantics {
        sender: "Crescent Browser social sign-in"
        description: "Answers the external browser after it returns from signing in."
        trigger: "The user chooses a social sign-in provider in Welcome."
        data: "A static completion page, without any account or browsing data."
        destination: OTHER
        destination_other: "The browser connecting to the local loopback listener."
      }
      policy {
        cookies_allowed: NO
        setting: "The listener is opened only for a user's sign-in attempt."
        policy_exception_justification: "Not implemented."
      })");

class LoopbackServer final : public net::HttpServer::Delegate {
 public:
  LoopbackServer(std::string state, SocialAuthLoopback::Completion completion);
  ~LoopbackServer() override;

  // The port listened on, or 0.
  int Listen();

 private:
  void OnConnect(int id) override;
  void OnClose(int id) override;
  void OnWebSocketRequest(int id, const net::HttpServerRequestInfo& request) override;
  void OnWebSocketMessage(int id, std::string message) override;
  void OnHttpRequest(int id, const net::HttpServerRequestInfo& request) override;

  const std::string state_;
  SocialAuthLoopback::Completion completion_;
  int port_ = 0;
  int connections_ = 0;
  std::unique_ptr<net::HttpServer> server_;
};

// (Outside the class, as Chromium asks of a header.)
inline LoopbackServer::LoopbackServer(std::string state, SocialAuthLoopback::Completion completion)
    : state_(std::move(state)), completion_(std::move(completion)) {}

inline LoopbackServer::~LoopbackServer() = default;

inline int LoopbackServer::Listen() {
  // The socket does not participate in NetLog, including payload logging.
  auto socket = std::make_unique<net::TCPServerSocket>(nullptr, net::NetLogSource());
  if (socket->Listen(net::IPEndPoint(net::IPAddress::IPv4Localhost(), 0),
                     kMaxConnections, std::nullopt) != net::OK) {
    return 0;
  }
  net::IPEndPoint address;
  if (socket->GetLocalAddress(&address) != net::OK || address.port() < 1024) {
    return 0;
  }
  port_ = address.port();
  server_ = std::make_unique<net::HttpServer>(std::move(socket), this);
  return port_;
}

inline void LoopbackServer::OnConnect(int id) {
  if (++connections_ > kMaxConnections) {
    server_->Close(id);
    return;
  }
  server_->SetReceiveBufferSize(id, kMaxRequestBytes);
}

inline void LoopbackServer::OnClose(int id) { --connections_; }

inline void LoopbackServer::OnWebSocketRequest(int id, const net::HttpServerRequestInfo&) {
  server_->Close(id);
}

inline void LoopbackServer::OnWebSocketMessage(int id, std::string) { server_->Close(id); }

inline void LoopbackServer::OnHttpRequest(int id, const net::HttpServerRequestInfo& request) {
  if (!completion_ || !request.data.empty() ||
      !request.GetHeaderValue("transfer-encoding").empty()) {
    server_->Send404(id, kLoopbackAnnotation);
    return;
  }
  auto callback = ParseNativeLoopbackRequest(request.method, request.GetHeaderValue("host"),
                                             request.path, port_, state_);
  if (!callback) {
    server_->Send404(id, kLoopbackAnnotation);
    return;
  }

  // The page replaces the current address, which keeps the one-time code out
  // of the browser location bar and its current history entry. It loads no
  // resources; see cloud_social_auth_page.h.
  const std::string body = SocialAuthPageBody(SocialAuthPageKindFor(callback->error));
  const std::string response =
      "HTTP/1.1 200 OK\r\n"
      "Content-Type: text/html; charset=utf-8\r\n"
      "Cache-Control: no-store\r\n"
      "Referrer-Policy: no-referrer\r\n"
      "X-Content-Type-Options: nosniff\r\n"
      "Content-Security-Policy: " + SocialAuthPageContentSecurityPolicy() + "\r\n"
      "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
  server_->SendRaw(id, response, kLoopbackAnnotation);
  std::move(completion_).Run(std::move(*callback));
}

}  // namespace crescent::cloud::social_server

#endif  // CRESCENT_CLOUD_SOCIAL_AUTH_SERVER_H_
