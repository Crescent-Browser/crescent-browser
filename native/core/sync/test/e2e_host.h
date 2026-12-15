// Copyright 2026 Crescent Authors. MIT License.
// The desktop's stores and server for e2e_test.cc in the CMake build: in memory, and the POSIX server of tools/http.h. The browser build names its own header
// in CRESCENT_E2E_HOST with the same two names:
//   E2eStore: table() -> const crescent_store*, and FailAfter(n) (the n-th write or commit from now on fails; -1 clears it).
//   E2eServer: Start(host, port, handler) -> port or -1, Stop(), port().
#pragma once

#include "native/core/sync/store.h"
#include "native/core/sync/tools/http.h"

using E2eStore = crescent::sync::MemoryStore;
using E2eServer = crescent::sync::tools::HttpServer;
