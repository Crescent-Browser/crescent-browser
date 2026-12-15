// Copyright 2026 Crescent Authors. MIT License.
// SyncBonjour against the system's mDNS responder, seen from outside by the `dns-sd` tool: the service appears with its port and TXT record, a name taken is changed by the
// responder, it disappears on Stop, and what is not a valid advertisement is refused. SyncBonjourBrowser (issue #377), the joined Mac's side: it browses, resolves the service to its port, TXT
// record and IPv4 address, sees a service that moved to another port, and stops cleanly. macOS only. Synthetic names; the service lives for a few seconds.
#include <net/if.h>
#include <stdio.h>
#include <unistd.h>

#include <set>
#include <string>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/run_loop.h"
#include "base/task/single_thread_task_executor.h"
#include "base/files/file.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "base/threading/platform_thread.h"
#include "base/time/time.h"
#include "crescent/sync_bonjour.h"

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    fprintf(stderr, "FAIL %s\n", what.c_str());
  }
}

bool WaitFor(const crescent::SyncBonjour& bonjour, int seconds) {
  for (int i = 0; i < seconds * 20 && !bonjour.registered() && bonjour.error() == 0; ++i) {
    base::PlatformThread::Sleep(base::Milliseconds(50));
  }
  return bonjour.registered();
}

// Runs dns-sd for `seconds` and returns what it printed.
std::string DnsSd(const std::vector<std::string>& arguments, int seconds) {
  base::ScopedTempDir dir;
  CHECK(dir.CreateUniqueTempDir());
  const base::FilePath output = dir.GetPath().AppendASCII("out.txt");
  base::File file(output, base::File::FLAG_CREATE_ALWAYS | base::File::FLAG_WRITE);
  base::LaunchOptions options;
  options.fds_to_remap.emplace_back(file.GetPlatformFile(), STDOUT_FILENO);
  options.fds_to_remap.emplace_back(file.GetPlatformFile(), STDERR_FILENO);
  base::CommandLine command(base::FilePath("/usr/bin/dns-sd"));
  for (const std::string& a : arguments) {
    command.AppendArg(a);
  }
  base::Process process = base::LaunchProcess(command, options);
  CHECK(process.IsValid());
  base::PlatformThread::Sleep(base::Seconds(seconds));
  process.Terminate(0, false);
  int code = 0;
  process.WaitForExit(&code);
  std::string text;
  base::ReadFileToString(output, &text);
  return text;
}

bool Has(const std::string& text, const std::string& part) {
  return text.find(part) != std::string::npos;
}

// Whether a `dns-sd -B` run ends with `name` on the network: its last event for the name is an Add. A browse that starts right after a service was withdrawn first lists
// it from the responder's cache and then removes it when the goodbye is processed, so the end of the run is what counts.
bool ListedAtTheEnd(const std::string& browse, const std::string& name) {
  bool listed = false;
  size_t start = 0;
  while (start < browse.size()) {
    size_t end = browse.find('\n', start);
    if (end == std::string::npos) {
      end = browse.size();
    }
    const std::string line = browse.substr(start, end - start);
    if (Has(line, name)) {
      if (Has(line, " Add ")) {
        listed = true;
      } else if (Has(line, " Rmv ")) {
        listed = false;
      }
    }
    start = end + 1;
  }
  return listed;
}

crescent::SyncBonjour::Txt Txt() {
  return {{"v", "2"}, {"min", "2"}, {"max", "2"}, {"vh", "0011223344556677"}, {"h", "SmokeHubDevice"}};
}

void Refusals() {
  crescent::SyncBonjour b;
  Check(!b.Start("", 5000, Txt()), "an empty name is refused");
  Check(!b.Start(std::string(64, 'n'), 5000, Txt()), "a name over 63 bytes is refused");
  Check(!b.Start("CrescentSmoke", 0, Txt()) && !b.Start("CrescentSmoke", 65536, Txt()) && !b.Start("CrescentSmoke", -1, Txt()), "a port outside 1-65535 is refused");
  Check(!b.Start("CrescentSmoke", 5000, {{"", "x"}}), "a TXT entry without a key is refused");
  Check(!b.Start("CrescentSmoke", 5000, {{"k", std::string(300, 'v')}}), "a TXT value over 255 bytes is refused");
  Check(!b.Start("CrescentSmoke", 5000, {{std::string(200, 'k'), std::string(100, 'v')}}), "a TXT entry over 255 bytes in all is refused");
  Check(!b.running() && !b.registered() && b.registered_name().empty() && b.error() == 0, "nothing of a refused start is left running");
  b.Stop();  // not running: harmless
}

void Advertising() {
  const std::string name = "CrescentSmoke-" + std::to_string(getpid());
  crescent::SyncBonjour bonjour;
  Check(bonjour.Start(name, 54321, Txt()), "the responder accepts the request");
  Check(bonjour.running() && !bonjour.Start(name, 54321, Txt()), "a second Start on a running advertisement is refused");
  Check(WaitFor(bonjour, 8), "the responder confirms the registration (error " + std::to_string(bonjour.error()) + ")");
  Check(bonjour.registered_name() == name, "under the name asked for: " + bonjour.registered_name());

  const std::string resolved = DnsSd({"-L", name, "_crescent-hub._tcp", "local"}, 4);
  Check(Has(resolved, ":54321"), "dns-sd resolves the service to port 54321: " + resolved);
  Check(Has(resolved, "v=2") && Has(resolved, "min=2") && Has(resolved, "max=2") && Has(resolved, "vh=0011223344556677") && Has(resolved, "h=SmokeHubDevice"), "with the TXT record, entry by entry");

  // The name is taken: the responder registers the second one under another.
  crescent::SyncBonjour twin;
  Check(twin.Start(name, 54322, Txt()) && WaitFor(twin, 8), "a second advertisement under the same name registers");
  Check(twin.registered_name() != name && twin.registered_name().find(name) == 0, "under a changed name: " + twin.registered_name());
  twin.Stop();
  Check(!twin.registered() && !twin.running(), "a stopped advertisement is neither");

  bonjour.Stop();
  Check(!bonjour.registered() && !bonjour.running(), "stopped");
  const std::string browsed = DnsSd({"-B", "_crescent-hub._tcp", "local"}, 6);
  Check(!ListedAtTheEnd(browsed, name), "after Stop the service is withdrawn from the network (a browse ends without it): " + browsed);
  const std::string browsed_live = DnsSd({"-B", "_crescent-hub._tcp", "local"}, 4);
  Check(!ListedAtTheEnd(browsed_live, name), "and it stays withdrawn");

  Check(bonjour.Start(name, 54323, Txt()) && WaitFor(bonjour, 8), "and it can be started again");
  Check(Has(DnsSd({"-L", name, "_crescent-hub._tcp", "local"}, 4), ":54323"), "on its new port");
}

void StartStopQuickly() {
  const std::string name = "CrescentChurn-" + std::to_string(getpid());
  for (int i = 0; i < 30; ++i) {
    crescent::SyncBonjour bonjour;
    Check(bonjour.Start(name, 54400 + i, Txt()), "start " + std::to_string(i));
    if (i % 3 == 0) {
      base::PlatformThread::Sleep(base::Milliseconds(30));
    }
    bonjour.Stop();
  }
  crescent::SyncBonjour last;
  Check(last.Start(name, 54500, Txt()) && WaitFor(last, 8), "after 30 quick starts and stops the responder still registers");
}  // `last` goes out of scope running: its destructor stops it

struct Looked {
  bool delivered = false;
  std::vector<crescent::SyncBonjourBrowser::Service> found;
  bool denied = false;
  base::RepeatingClosure quit;
};
void OnLooked(Looked* looked, crescent::SyncBonjourBrowser::Outcome outcome) {
  looked->delivered = true;
  looked->found = std::move(outcome.services);
  looked->denied = outcome.permission_denied;
  looked->quit.Run();
}

// Every interface of this computer (a look is held to the interfaces it is given: the smoke gives it all of them, so that a service on Wi-Fi, Ethernet or the loopback is seen).
std::set<uint32_t> EveryInterface() {
  std::set<uint32_t> all;
  char name[IF_NAMESIZE];
  for (uint32_t index = 1; index < 512; ++index) {
    if (if_indextoname(index, name)) all.insert(index);
  }
  return all;
}

// One look of `window_ms`, run to its end, on `interfaces`.
Looked Look(int window_ms, std::set<uint32_t> interfaces = EveryInterface()) {
  base::RunLoop loop;
  Looked looked;
  looked.quit = loop.QuitClosure();
  crescent::SyncBonjourBrowser browser;
  Check(browser.Start(base::Milliseconds(window_ms), std::move(interfaces), base::BindOnce(&OnLooked, base::Unretained(&looked))) && browser.running(), "a look starts");
  loop.Run();
  Check(looked.delivered && !browser.running(), "and ends by itself with its answer");
  return looked;
}

const crescent::SyncBonjourBrowser::Service* Find(const Looked& looked, const std::string& name, int port) {
  for (const auto& service : looked.found) {
    if (service.name.rfind(name, 0) == 0 && service.port == port) return &service;
  }
  return nullptr;
}

bool LooksLikeIpv4(const std::string& host) {
  int dots = 0;
  for (char c : host) {
    if (c == '.') ++dots;
    else if (c < '0' || c > '9') return false;
  }
  return dots == 3;
}

void Browsing() {
  const std::string name = "CrescentBrowse-" + std::to_string(getpid());
  crescent::SyncBonjour hub, other;
  Check(hub.Start(name, 54610, Txt()) && WaitFor(hub, 8), "a Hub advertises");
  Check(other.Start(name + "-other", 54611, {{"v", "2"}, {"min", "2"}, {"max", "2"}, {"vh", "ffffffffffffffff"}, {"h", "SomeoneElsesHub"}}) && WaitFor(other, 8), "so does another one");

  Looked looked = Look(5000);
  const auto* mine = Find(looked, name, 54610);
  Check(mine != nullptr, "the look finds the Hub with its port (" + std::to_string(looked.found.size()) + " services seen)");
  if (mine) {
    Check(LooksLikeIpv4(mine->host), "resolved to an IPv4 address: " + mine->host);
    Check(mine->txt.count("vh") && mine->txt.at("vh") == "0011223344556677" && mine->txt.count("h") && mine->txt.at("h") == "SmokeHubDevice" && mine->txt.count("v") && mine->txt.at("v") == "2" &&
              mine->txt.count("min") && mine->txt.at("min") == "2" && mine->txt.count("max") && mine->txt.at("max") == "2",
          "with its TXT record, entry by entry (the hint of the vault and the Hub's device id are what a joined Mac compares)");
  }
  if (mine) {
    const auto every = EveryInterface();
    Check(mine->interface_index != 0 && every.count(mine->interface_index) == 1, "and says on which interface it was seen and resolved: " + std::to_string(mine->interface_index));
  }
  const auto* stranger = Find(looked, name + "-other", 54611);
  Check(stranger != nullptr && stranger->txt.count("vh") && stranger->txt.at("vh") == "ffffffffffffffff", "the other one is seen too, with its own words: the caller is the one that tells them apart");

  // Held to the interfaces it is given: the same services, seen through an interface that is not one of them (a tunnel's, a made-up index, none at all), are not seen. Nothing browses on no interface.
  {
    const uint32_t never = 0x7FFFFFF0u;  // (no computer has this many interfaces)
    {
      // The responder may refuse a browse on an interface that does not exist, or accept it and say nothing: either way nothing of the service is seen through it.
      crescent::SyncBonjourBrowser elsewhere;
      Looked seen;
      base::RunLoop loop;
      seen.quit = loop.QuitClosure();
      if (elsewhere.Start(base::Milliseconds(3000), {never}, base::BindOnce(&OnLooked, base::Unretained(&seen)))) {
        loop.Run();
        Check(seen.delivered && Find(seen, name, 54610) == nullptr && seen.found.empty(), "a look held to another interface sees none of them (" + std::to_string(seen.found.size()) + " seen)");
      } else {
        Check(!elsewhere.running(), "a look held to an interface that does not exist is refused, and nothing runs");
      }
    }
    // Which indices are browsed at all (one browse each, on that interface and never on "any"): 0 (any) and the special values at the top of the range are never one of them.
    Check(crescent::BrowseInterfaces({}).empty() && crescent::BrowseInterfaces({0}).empty() && crescent::BrowseInterfaces({0xFFFFFFFFu, 0xFFFFFFFDu, 0xFFFFFFFCu, 0xFFFFFFFBu}).empty(),
          "no interface, 'any' and dns_sd's special values are not interfaces to browse");
    Check((crescent::BrowseInterfaces({0, 4, 12, 0xFFFFFFFFu}) == std::vector<uint32_t>{4, 12}), "the real ones are browsed, in order, each once");
    {
      crescent::SyncBonjourBrowser any_only;
      Looked unused;
      unused.quit = base::DoNothing();
      Check(!any_only.Start(base::Seconds(1), {0}, base::BindOnce(&OnLooked, base::Unretained(&unused))) && !any_only.running(), "a set holding only 'any' browses nothing: it is refused, not turned into a browse on every interface");
    }
    crescent::SyncBonjourBrowser empty;
    Looked unused;
    unused.quit = base::DoNothing();
    Check(!empty.Start(base::Seconds(1), {}, base::BindOnce(&OnLooked, base::Unretained(&unused))) && !empty.running() && !empty.permission_denied(), "and with no interface at all nothing is browsed");
  }
  Check(crescent::IsLocalNetworkDenied(-65555) && crescent::IsLocalNetworkDenied(-65570) && crescent::IsLocalNetworkDenied(-65571) && !crescent::IsLocalNetworkDenied(0) && !crescent::IsLocalNetworkDenied(-65537),
        "the responder's refusals that mean 'Local Network is denied' are told from the others");

  // The Hub moved: the same name on another port (an address change restarts it like this). The look finds the new port, and, once the responder has processed the goodbye, not the old one.
  hub.Stop();
  Check(hub.Start(name, 54612, Txt()) && WaitFor(hub, 8), "the Hub is advertised again on another port");
  bool gone = false, found_new = false;
  for (int attempt = 0; attempt < 3 && !(gone && found_new); ++attempt) {
    looked = Look(4000);
    found_new = Find(looked, name, 54612) != nullptr;
    gone = Find(looked, name, 54610) == nullptr;
  }
  Check(found_new, "a later look finds the new port");
  Check(gone, "and no longer the old one");

  // Refusals and stopping.
  {
    crescent::SyncBonjourBrowser browser;
    Looked unused;
    unused.quit = base::DoNothing();
    Check(!browser.Start(base::TimeDelta(), EveryInterface(), base::BindOnce(&OnLooked, base::Unretained(&unused))), "a look with no window is refused");
    Check(browser.Start(base::Seconds(30), EveryInterface(), base::BindOnce(&OnLooked, base::Unretained(&unused))), "a long look starts");
    Check(!browser.Start(base::Seconds(30), EveryInterface(), base::BindOnce(&OnLooked, base::Unretained(&unused))), "a second one while it runs is refused");
    base::PlatformThread::Sleep(base::Milliseconds(300));
    browser.Stop();
    Check(!browser.running(), "Stop ends it");
    browser.Stop();  // twice: harmless
    base::RunLoop().RunUntilIdle();
    Check(!unused.delivered, "and nothing is delivered after Stop");
    Check(browser.Start(base::Milliseconds(500), EveryInterface(), base::BindOnce(&OnLooked, base::Unretained(&unused))), "it can start again");
  }  // destroyed while looking: no callback runs, nothing is left running
  base::RunLoop().RunUntilIdle();
  for (int i = 0; i < 20; ++i) {
    crescent::SyncBonjourBrowser quick;
    Looked ignored;
    ignored.quit = base::DoNothing();
    Check(quick.Start(base::Seconds(10), EveryInterface(), base::BindOnce(&OnLooked, base::Unretained(&ignored))), "start " + std::to_string(i));
    if (i % 2 == 0) base::PlatformThread::Sleep(base::Milliseconds(20));
  }
  base::RunLoop().RunUntilIdle();
}

}  // namespace

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  base::SingleThreadTaskExecutor executor;
  Refusals();
  Advertising();
  StartStopQuickly();
  Browsing();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
