// Copyright 2026 Crescent Authors. MIT License.
#pragma once

#include <atomic>
#include <chrono>

#include "native/core/sync/desktop_replica.h"

namespace crescent::sync {

// Direct transport used on the joining computer's worker, on POSIX sockets or
// Winsock. Each operation gives all requests one pass deadline. Stop marks that pass's cancellation
// flag from any sequence. A later pass needs a fresh flag.
// `loopback_only` is for a test run beside a Hub on the same computer: 127.0.0.0/8 and nothing else.
// Without it, loopback is refused and only private addresses are asked.
HttpResponse SendToDesktopHub(
    const DesktopHubRoute& route, const HttpRequest& request,
    std::chrono::steady_clock::time_point pass_deadline,
    const std::atomic<bool>& cancelled, bool loopback_only = false);

}  // namespace crescent::sync
