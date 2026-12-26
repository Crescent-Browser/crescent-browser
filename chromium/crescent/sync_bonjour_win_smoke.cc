// Copyright 2026 Crescent Authors. MIT License.
// What Windows's DNS-SD half keeps and cancels (sync_bonjour_win.cc), against stand-ins for the windns.h calls: a look or a Hub that ends while a call is being made or
// has not been answered, and a cancel the system does not confirm. Nothing is asked of the network.
#include "crescent/sync_bonjour_win.h"

#include <cstdio>
#include <iostream>
#include <set>
#include <string>

#include "base/at_exit.h"
#include "base/functional/bind.h"
#include "base/run_loop.h"
#include "base/task/single_thread_task_executor.h"
#include "base/task/single_thread_task_runner.h"
#include "crescent/sync_bonjour.h"

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool condition, const char* name) {
  ++g_checks;
  if (condition) return;
  ++g_failures;
  std::cerr << "FAIL: " << name << "\n";
}

// What the stand-ins were asked, and what they answer.
struct System {
  PDNS_SERVICE_BROWSE_REQUEST browse = nullptr;
  PDNS_SERVICE_RESOLVE_REQUEST resolve = nullptr;
  PDNS_SERVICE_REGISTER_REQUEST add = nullptr;
  PDNS_SERVICE_REGISTER_REQUEST remove = nullptr;
  int browse_cancels = 0, resolves = 0, resolve_cancels = 0, add_cancels = 0, removes = 0;
  DWORD browse_cancel_answer = ERROR_SUCCESS, resolve_cancel_answer = ERROR_SUCCESS, add_cancel_answer = ERROR_SUCCESS;
  void (*during_resolve)() = nullptr;
};
System g_system;

const crescent::DnsSdCalls kStandIns = {
    [](PDNS_SERVICE_BROWSE_REQUEST request, PDNS_SERVICE_CANCEL) -> DNS_STATUS {
      g_system.browse = request;
      return DNS_REQUEST_PENDING;
    },
    [](PDNS_SERVICE_CANCEL) -> DNS_STATUS {
      ++g_system.browse_cancels;
      return static_cast<DNS_STATUS>(g_system.browse_cancel_answer);
    },
    [](PDNS_SERVICE_RESOLVE_REQUEST request, PDNS_SERVICE_CANCEL) -> DNS_STATUS {
      g_system.resolve = request;
      ++g_system.resolves;
      if (g_system.during_resolve) g_system.during_resolve();
      return DNS_REQUEST_PENDING;
    },
    [](PDNS_SERVICE_CANCEL) -> DNS_STATUS {
      ++g_system.resolve_cancels;
      return static_cast<DNS_STATUS>(g_system.resolve_cancel_answer);
    },
    [](PDNS_SERVICE_REGISTER_REQUEST request, PDNS_SERVICE_CANCEL) -> DWORD {
      g_system.add = request;
      return DNS_REQUEST_PENDING;
    },
    [](PDNS_SERVICE_CANCEL) -> DWORD {
      ++g_system.add_cancels;
      return g_system.add_cancel_answer;
    },
    [](PDNS_SERVICE_REGISTER_REQUEST request, PDNS_SERVICE_CANCEL) -> DWORD {
      g_system.remove = request;
      ++g_system.removes;
      return DNS_REQUEST_PENDING;
    },
    [](PDNS_RECORD) {},  // (the records the smoke hands over are its own)
};

constexpr base::TimeDelta kForget = base::Milliseconds(20);

void Wait() {
  base::RunLoop loop;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(FROM_HERE, loop.QuitClosure(), 10 * kForget);
  loop.Run();
}

// The browse's callback: one instance found, or (with no name) the browse's own word that it is over.
void Browsed(DWORD result, const wchar_t* name) {
  std::wstring text = name ? name : L"";
  DNS_RECORDW record = {};
  record.wType = DNS_TYPE_PTR;
  record.dwTtl = 120;
  record.Data.PTR.pNameHost = text.data();
  g_system.browse->pBrowseCallback(result, g_system.browse->pQueryContext, name ? reinterpret_cast<PDNS_RECORD>(&record) : nullptr);
}
void Resolved(DWORD result) {
  g_system.resolve->pResolveCompletionCallback(result, g_system.resolve->pQueryContext, nullptr);
}
bool Look(crescent::SyncBonjourBrowser* browser) {
  return browser->Start(base::Seconds(60), {5}, base::BindOnce([](crescent::SyncBonjourBrowser::Outcome) {}));
}
constexpr wchar_t kHub[] = L"Crescent Browser._crescent-hub._tcp.local";

void ClosedWhileAResolveStarts() {
  g_system = System();
  crescent::SyncBonjourBrowser browser;
  Check(Look(&browser), "a look starts");
  static crescent::SyncBonjourBrowser* closing;
  closing = &browser;
  g_system.during_resolve = [] { closing->Stop(); };
  Browsed(ERROR_SUCCESS, kHub);
  Check(g_system.resolves == 1 && g_system.browse_cancels == 1, "the look ended inside the call that asked for the resolve");
  Check(g_system.resolve_cancels == 1, "the resolve that finished starting after closure is cancelled");
  Wait();
  Check(crescent::DnsSdHeldForTest() == 0, "and with both cancels confirmed nothing is kept");
}

void CancelNotConfirmed() {
  g_system = System();
  g_system.resolve_cancel_answer = ERROR_INVALID_PARAMETER;
  crescent::SyncBonjourBrowser browser;
  Check(Look(&browser), "a look starts");
  Browsed(ERROR_SUCCESS, kHub);
  browser.Stop();
  Wait();
  Check(g_system.resolve_cancels == 1 && crescent::DnsSdHeldForTest() == 1, "a resolve whose cancel was refused keeps what it was given");
  Resolved(ERROR_CANCELLED);
  Wait();
  Check(crescent::DnsSdHeldForTest() == 0, "until its callback comes");

  g_system = System();
  g_system.browse_cancel_answer = ERROR_INVALID_PARAMETER;
  Check(Look(&browser), "a second look starts");
  browser.Stop();
  Wait();
  Check(crescent::DnsSdHeldForTest() == 1, "a browse whose cancel was refused is kept too");
  Browsed(ERROR_CANCELLED, nullptr);
  Wait();
  Check(crescent::DnsSdHeldForTest() == 0, "until it says it is over");
}

void AnsweredInsideTheCall() {
  g_system = System();
  crescent::SyncBonjourBrowser browser;
  Check(Look(&browser), "a look starts");
  g_system.during_resolve = [] { Resolved(ERROR_SUCCESS); };
  Browsed(ERROR_SUCCESS, kHub);
  browser.Stop();
  Wait();
  Check(g_system.resolve_cancels == 0 && crescent::DnsSdHeldForTest() == 0, "a resolve answered during its own call is over: it is not cancelled");
}

void Registration() {
  const crescent::SyncBonjour::Txt txt = {{"h", "x"}};
  g_system = System();
  crescent::SyncBonjour hub;
  Check(hub.Start("Crescent Smoke", 1234, txt), "a registration is asked for");
  hub.Stop();
  Check(g_system.add_cancels == 1, "a Hub that stops while its registration is pending cancels it");
  // The system had made it all the same: it is withdrawn, and what the withdrawal was given stays until that is answered.
  g_system.add->pRegisterCompletionCallback(ERROR_SUCCESS, g_system.add->pQueryContext, nullptr);
  Wait();
  Check(g_system.removes == 1 && crescent::DnsSdHeldForTest() == 1, "one that was made after all is withdrawn, and kept meanwhile");
  g_system.remove->pRegisterCompletionCallback(ERROR_SUCCESS, g_system.remove->pQueryContext, nullptr);
  Wait();
  Check(crescent::DnsSdHeldForTest() == 0, "and then let go");

  g_system = System();
  Check(hub.Start("Crescent Smoke", 1234, txt), "a Hub starts again");
  hub.Stop();
  Wait();
  Check(g_system.add_cancels == 1 && g_system.removes == 0 && crescent::DnsSdHeldForTest() == 0, "a confirmed cancel with no callback is let go of a while later");

  g_system = System();
  g_system.add_cancel_answer = ERROR_INVALID_PARAMETER;
  Check(hub.Start("Crescent Smoke", 1234, txt), "and again");
  hub.Stop();
  Wait();
  Check(crescent::DnsSdHeldForTest() == 1, "a registration whose cancel was refused keeps what it was given");
  g_system.add->pRegisterCompletionCallback(ERROR_CANCELLED, g_system.add->pQueryContext, nullptr);
  Wait();
  Check(crescent::DnsSdHeldForTest() == 0, "until its callback comes");
}

// The system's callback can come at any moment, also while a cancelled registration is being let go of. It must find the registration either still there for the
// withdrawal it begins, or over: never begin one and have what the system was handed for it released all the same.
void CallbackAsACancelledOneIsLetGo() {
  g_system = System();
  crescent::SetDnsSdCallsForTest(&kStandIns, kForget, [] { g_system.add->pRegisterCompletionCallback(ERROR_SUCCESS, g_system.add->pQueryContext, nullptr); });
  crescent::SyncBonjour hub;
  Check(hub.Start("Crescent Smoke", 1234, {{"h", "x"}}), "a registration is asked for");
  hub.Stop();
  Wait();
  Check(g_system.removes == 0 || crescent::DnsSdHeldForTest() == 1, "a withdrawal the system has not answered keeps what it was handed");
  Check(g_system.removes == 0 && crescent::DnsSdHeldForTest() == 0, "one that comes as it is let go of is too late to begin one");
  crescent::SetDnsSdCallsForTest(&kStandIns, kForget);
}

void Retry() {
  const crescent::SyncBonjour::Txt txt = {{"h", "x"}};
  g_system = System();
  crescent::SyncBonjour hub;
  Check(hub.Start("Crescent Smoke", 1234, txt) && !hub.Retry(), "one still waited for is not asked again");
  g_system.add->pRegisterCompletionCallback(ERROR_SERVICE_EXISTS, g_system.add->pQueryContext, nullptr);
  Check(hub.error() == ERROR_SERVICE_EXISTS && !hub.registered(), "a refusal is said");
  g_system.add = nullptr;
  Check(hub.Retry() && g_system.add != nullptr, "and the name is asked for again");
  g_system.add->pRegisterCompletionCallback(ERROR_SUCCESS, g_system.add->pQueryContext, nullptr);
  Check(hub.registered() && hub.error() == 0 && !hub.Retry(), "one that is registered is left as it is");
  // What macOS's responder says when it takes a service back (Add clear, no error): not one still waited for, so it is asked for again. (Windows reports no such thing.)
  hub.status()->Reported(false);
  Check(!hub.registered() && hub.error() == 0 && hub.status()->withdrawn(), "one taken back is not on the network, and was refused nothing");
  g_system.add = nullptr;
  Check(hub.Retry() && g_system.add != nullptr, "it is asked for again");
  Check(!hub.status()->withdrawn() && !hub.Retry(), "and the new request is waited for");
  g_system.remove->pRegisterCompletionCallback(ERROR_SUCCESS, g_system.remove->pQueryContext, nullptr);
  g_system.add->pRegisterCompletionCallback(ERROR_SUCCESS, g_system.add->pQueryContext, nullptr);
  hub.Stop();
  g_system.remove->pRegisterCompletionCallback(ERROR_SUCCESS, g_system.remove->pQueryContext, nullptr);
  Check(!hub.Retry(), "and nothing is asked for again after Stop");
  Wait();
}

}  // namespace

int main() {
  base::AtExitManager at_exit;
  base::SingleThreadTaskExecutor executor;
  crescent::SetDnsSdCallsForTest(&kStandIns, kForget);
  ClosedWhileAResolveStarts();
  CancelNotConfirmed();
  AnsweredInsideTheCall();
  Registration();
  CallbackAsACancelledOneIsLetGo();
  Retry();
  crescent::SetDnsSdCallsForTest(nullptr, kForget);
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
