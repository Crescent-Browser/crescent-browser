// Copyright 2026 Crescent Authors. MIT License.
// Windows has no watch socket yet (hosted_watch_socket.mm is macOS's). This one opens nothing and says it closed, so MacSync asks Crescent Cloud on its timer instead
// (mac_sync_policy.h: kHostedFallbackMs) and tries the socket again after longer and longer waits, up to five minutes (BackoffMs).
#include "crescent/hosted_watch_socket.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/task/sequenced_task_runner.h"
#include <native/core/sync/hub_client.h>

namespace crescent {

struct HostedWatchSocket::State {};

HostedWatchSocket::HostedWatchSocket(const GURL& origin, sync::HostedWatchRequest request, base::RepeatingCallback<void(Event)> event) {
  // Said later, as a real socket says it: the owner is still putting this object away while it is made.
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(std::move(event), Event::kClosed));
}

HostedWatchSocket::~HostedWatchSocket() = default;

void HostedWatchSocket::Ping(base::OnceCallback<void(bool)> done) { std::move(done).Run(false); }

}  // namespace crescent
