// Copyright 2026 Crescent Authors. MIT License.
// A minimal HTTP/1.1 server and client over POSIX sockets, for the Hub host tool, the fake phone and the end-to-end tests. Not the production
// transport: the desktop browser serves the same HubServer from Chromium's network stack, the iOS app calls it through URLSession.
// One request per connection (Connection: close), Content-Length bodies only.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>

#include "native/core/sync/hub_server.h"

namespace crescent::sync::tools {

class HttpServer {
 public:
  // `handler` runs on the server thread, one request at a time; it may return a response with wait_ms > 0, in which case the server asks again every
  // 100 ms (continuation) until it answers or the time is up.
  using Handler = std::function<HttpResponse(const HttpRequest&, bool continuation)>;
  HttpServer() = default;
  ~HttpServer() { Stop(); }
  // Binds `host` (e.g. "127.0.0.1" or "0.0.0.0") and `port` (0 = pick one). Returns the port, or -1.
  int Start(const std::string& host, int port, Handler handler);
  void Stop();
  int port() const { return port_; }

 private:
  void Run();
  int fd_ = -1;
  int port_ = -1;
  std::atomic<bool> stop_{false};
  std::thread thread_;
  Handler handler_;
};

// status 0 when the connection failed.
HttpResponse HttpCall(const std::string& host, int port, const HttpRequest& request, int timeout_seconds = 35);

}  // namespace crescent::sync::tools
