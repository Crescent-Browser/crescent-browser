// Copyright 2026 Crescent Authors. MIT License.
// Serves the sync Hub's request handler (native/core/sync/hub_server.h) over Chromium's TCP sockets, on a thread of its own: the desktop's half of transport v2
// (SPEC 10). HTTP/1.1 with Content-Length bodies and one request per connection, which is all the protocol uses, parsed strictly (a request that is ambiguous in
// any way is refused rather than interpreted) and bounded before anything is buffered: header size, a body limit per route that the declared Content-Length is
// checked against before the body is read, deadlines for slow clients, and a cap on open connections.
//
// The handler runs on the host thread, one request at a time, and is the only thing that touches the Hub, the device core and their stores while the host runs;
// the owner posts its own work to the same thread (task_runner()). A handler that returns wait_ms > 0 holds the connection: the host asks again every
// poll_interval (continuation = true) until the handler answers or wait_ms is over, and then answers with what it has. The handler must not throw: nothing here
// is compiled to unwind.
#ifndef CRESCENT_SYNC_HTTP_HOST_H_
#define CRESCENT_SYNC_HTTP_HOST_H_

#include <stddef.h>

#include <functional>
#include <memory>
#include <string>

#include "base/memory/ref_counted.h"
#include "base/task/single_thread_task_runner.h"
#include "base/threading/thread.h"
#include "base/time/time.h"
#include "net/base/ip_address.h"
#include <native/core/sync/hub_server.h>

namespace crescent {

struct SyncHttpLimits {
  size_t max_header_bytes = 16 * 1024;     // request line and headers together
  int max_connections = 32;                // open at once; one more is closed on arrival
  base::TimeDelta header_timeout = base::Seconds(10);        // from the connection to the end of the headers
  base::TimeDelta body_timeout = base::Seconds(30);          // from the end of the headers to the end of the body, plus one second per min_body_rate of its declared length
  size_t min_body_rate = 64 * 1024;                          // bytes per second a body must come at, on average, or the deadline strikes
  int max_large_bodies = 2;                                  // requests declaring a body over 1 MiB (the snapshot) that may be open at once: a client is not known before its body is in
  // Whether a connection from this address is served; one that is not is closed as it arrives, before a byte is read. Empty: every peer is. The Hub's service passes
  // IsLocalNetworkAddress (sync_network.h): the person's own devices, not the internet.
  std::function<bool(const net::IPAddress& peer)> peer_filter;
  base::TimeDelta write_timeout = base::Seconds(30);         // for the answer to be taken by the peer
  base::TimeDelta poll_interval = base::Milliseconds(100);   // between asks of a held request
};

class SyncHttpHost {
 public:
  using Handler = std::function<sync::HttpResponse(const sync::HttpRequest& request, bool continuation)>;
  // The most body bytes a request may declare; the host answers 413 before reading more. Hub hosts pass sync::RequestBodyLimit(target).
  using BodyLimit = std::function<size_t(const std::string& method, const std::string& target)>;

  SyncHttpHost(Handler handler, BodyLimit body_limit, SyncHttpLimits limits = SyncHttpLimits());
  SyncHttpHost(const SyncHttpHost&) = delete;
  SyncHttpHost& operator=(const SyncHttpHost&) = delete;
  ~SyncHttpHost();

  // Starts the host thread and listens on `address` (an IPv4 literal such as "127.0.0.1" or a private address) and `port` (0: any). Returns the port, or -1.
  // Blocks the caller for the bind: call it off the UI thread.
  int Start(const std::string& address, int port);
  // Closes every connection, drops held requests and joins the thread.
  void Stop();

  int port() const { return port_; }
  // The host thread, once started: where the handler runs.
  scoped_refptr<base::SingleThreadTaskRunner> task_runner() const;

 private:
  class Impl;

  Handler handler_;
  BodyLimit body_limit_;
  SyncHttpLimits limits_;
  std::unique_ptr<base::Thread> thread_;  // made by Start and joined by Stop: a base::Thread cannot be started twice, a host can
  std::unique_ptr<Impl> impl_;
  int port_ = -1;
};

}  // namespace crescent

#endif  // CRESCENT_SYNC_HTTP_HOST_H_
