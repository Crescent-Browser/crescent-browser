// Copyright 2026 Crescent Authors. MIT License.
#ifndef CRESCENT_HOSTED_WATCH_SOCKET_H_
#define CRESCENT_HOSTED_WATCH_SOCKET_H_

#include <memory>

#include "base/functional/callback_forward.h"
#include "build/build_config.h"
#include "url/gurl.h"

namespace crescent::sync {
struct HostedWatchRequest;
}
#if BUILDFLAG(IS_WIN)
namespace network::mojom {
class NetworkContext;
}
#endif

namespace crescent {

// Receive-only device-authenticated socket to the hosted sync service, opened
// only at the two sync origins (cloud_endpoints.h: IsHostedSyncEndpoint). On
// macOS it uses NSURLSession, not Chromium's network stack; on Windows it uses
// the browser's network service (hosted_watch_socket_win.cc). Events are
// delivered on the caller's sequence. A hint always requires an ordinary signed
// journal pull.
class HostedWatchSocket {
 public:
  // kJoining: a device of the account asks to join the vault (the service's `joining`).
  enum class Event { kOpened, kChanged, kJoining, kRevoked, kClosed };

  // `origin` is the https sync origin the replica was bound at.
  HostedWatchSocket(const GURL& origin,
                    sync::HostedWatchRequest request,
                    base::RepeatingCallback<void(Event)> event
#if BUILDFLAG(IS_WIN)
                    // The browser's system network context; used only while the socket is being made.
                    , network::mojom::NetworkContext* context
#endif
                    );
  ~HostedWatchSocket();

  void Ping(base::OnceCallback<void(bool)> done);

 private:
  struct State;
  std::unique_ptr<State> state_;
};

}  // namespace crescent

#endif  // CRESCENT_HOSTED_WATCH_SOCKET_H_
