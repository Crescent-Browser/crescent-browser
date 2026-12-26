// Copyright 2026 Crescent Authors. MIT License.
// The DNS-SD registration's parts (sync_dns_sd.h). No network, nothing registered.
#include "crescent/sync_dns_sd.h"

#include <iostream>
#include <string>
#include <string_view>

namespace {

int failures = 0;

void Check(bool ok, std::string_view what) {
  if (!ok) ++failures;
  std::cout << (ok ? "ok   " : "FAIL ") << what << "\n";
}

}  // namespace

void Names() {
  using crescent::DnsSdName;
  using crescent::DnsSdTag;
  const std::string one = DnsSdName("Crescent Browser", "PC", DnsSdTag("desktop-0123456789ab")), two = DnsSdName("Crescent Browser", "PC", DnsSdTag("desktop-ba9876543210"));
  Check(one == "Crescent Browser (PC 6789ab)" && two != one, "two Hubs on one computer ask for two names");
  Check(DnsSdTag("a-b_c") == "abc" && DnsSdTag("").empty(), "the tag is the id's last letters and digits");
  Check(DnsSdName("Crescent Browser", "", "6789ab") == "Crescent Browser (6789ab)", "a computer with no name leaves the tag");
  const std::string long_name = DnsSdName("Crescent Browser", std::string(80, 'x'), "6789ab");
  Check(long_name.size() == 63 && long_name.ends_with(" 6789ab)"), "a long computer name is cut, not the tag");
}

int main() {
  Names();
  using crescent::DnsSdInstanceLabel;
  using crescent::DnsSdName;
  using crescent::MakeDnsSdService;

  Check(DnsSdName("Crescent Browser", "DESKTOP-4F2") == "Crescent Browser (DESKTOP-4F2)", "a Hub is named with its computer");
  Check(DnsSdName("Crescent Browser", "") == "Crescent Browser", "a computer with no name: the base name alone");
  Check(DnsSdName("Crescent Browser", "a.b\\c\n") == "Crescent Browser (abc)", "nothing that would split or escape the label");
  const std::string longest = DnsSdName("Crescent Browser", std::string(80, 'x'));
  Check(longest.size() == 63 && longest.back() == ')', "a long computer name is cut to a label's 63 bytes");
  // 22 two-byte characters are 44 bytes: the cut falls between characters.
  std::string accented;
  for (int i = 0; i < 30; ++i) accented += "\xC3\xA9";
  const std::string cut = DnsSdName("Crescent Browser", accented);
  Check(cut.size() <= 63 && (cut.size() - std::string("Crescent Browser ()").size()) % 2 == 0, "no character is cut in half");

  const auto service = MakeDnsSdService("Crescent Browser (PC)", "PC", 59730, {{"v", "2"}, {"h", "abc"}});
  Check(service && service->instance == "Crescent Browser (PC)._crescent-hub._tcp.local" && service->host == "PC.local" && service->port == 59730 && service->txt.size() == 2,
        "the registration: the Mac's service type, this computer's .local name, the port and the TXT record as given");
  Check(!MakeDnsSdService("", "PC", 1, {}) && !MakeDnsSdService(std::string(64, 'n'), "PC", 1, {}), "no name, or one over 63 bytes");
  Check(!MakeDnsSdService("n", "", 1, {}), "no host name");
  Check(!MakeDnsSdService("n", "PC", 0, {}) && !MakeDnsSdService("n", "PC", 65536, {}), "a port outside 1-65535");
  Check(!MakeDnsSdService("n", "PC", 1, {{"", "x"}}) && !MakeDnsSdService("n", "PC", 1, {{"k", std::string(255, 'x')}}), "a TXT entry the Mac refuses too");

  Check(DnsSdInstanceLabel("Crescent Browser (PC)._crescent-hub._tcp.local") == "Crescent Browser (PC)", "the name of a found instance");
  Check(DnsSdInstanceLabel("Mac mini._Crescent-Hub._TCP.local.") == "Mac mini", "the type in any case, with or without the final dot");
  Check(DnsSdInstanceLabel("A\\.B\\032C._crescent-hub._tcp.local") == "A.B C", "DNS escapes are undone");
  Check(DnsSdInstanceLabel("x._http._tcp.local").empty() && DnsSdInstanceLabel("_crescent-hub._tcp.local").empty() && DnsSdInstanceLabel("").empty(),
        "another service, or no instance at all");

  std::cout << (failures ? "FAILED" : "all ok") << "\n";
  return failures ? 1 : 0;
}
