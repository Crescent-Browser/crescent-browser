// Copyright 2026 Crescent Authors. MIT License.
// The windns.h calls sync_bonjour_win.cc makes, so that its smoke can stand in for the system: what a call returns, and when a callback comes, is what has to be
// survived, and neither can be arranged with the real responder. Windows only; winsock2.h comes before windows.h, so this is included first.
#ifndef CRESCENT_SYNC_BONJOUR_WIN_H_
#define CRESCENT_SYNC_BONJOUR_WIN_H_

#include <winsock2.h>
#include <windows.h>
#include <windns.h>

#include <stddef.h>

#include "base/time/time.h"

namespace crescent {

struct DnsSdCalls {
  DNS_STATUS (*browse)(PDNS_SERVICE_BROWSE_REQUEST, PDNS_SERVICE_CANCEL);
  DNS_STATUS (*browse_cancel)(PDNS_SERVICE_CANCEL);
  DNS_STATUS (*resolve)(PDNS_SERVICE_RESOLVE_REQUEST, PDNS_SERVICE_CANCEL);
  DNS_STATUS (*resolve_cancel)(PDNS_SERVICE_CANCEL);
  DWORD (*add)(PDNS_SERVICE_REGISTER_REQUEST, PDNS_SERVICE_CANCEL);
  DWORD (*add_cancel)(PDNS_SERVICE_CANCEL);
  DWORD (*remove)(PDNS_SERVICE_REGISTER_REQUEST, PDNS_SERVICE_CANCEL);
  void (*free_records)(PDNS_RECORD);
};

// nullptr puts the system's calls back. `forget_after` is how long an object the system is done with is still kept. `before_let_go` runs between the decision to let go
// of a cancelled registration and the release of it: where a late callback of the system's can land.
void SetDnsSdCallsForTest(const DnsSdCalls* calls, base::TimeDelta forget_after, void (*before_let_go)() = nullptr);
// How many registrations, browses and resolves are still held for the system.
size_t DnsSdHeldForTest();

}  // namespace crescent

#endif  // CRESCENT_SYNC_BONJOUR_WIN_H_
