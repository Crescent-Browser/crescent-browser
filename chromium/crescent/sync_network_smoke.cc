// Copyright 2026 Crescent Authors. MIT License.
// Which peers the Hub serves and which addresses go into a pairing code: the rules on synthetic addresses and interface lists, and this machine's real list for sanity.
#include <stdio.h>

#include <string>
#include <vector>

#include "base/at_exit.h"
#include "base/command_line.h"
#include "crescent/sync_network.h"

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

net::IPAddress Ip(const char* text) {
  net::IPAddress address;
  CHECK(address.AssignFromIPLiteral(text)) << text;
  return address;
}

crescent::SyncInterface Interface(const char* name, const char* address, bool wifi_or_ethernet) {
  crescent::SyncInterface interface;
  interface.name = name;
  interface.address = Ip(address);
  interface.wifi_or_ethernet = wifi_or_ethernet;
  return interface;
}

void Peers() {
  struct Case { const char* address; bool local; };
  const Case cases[] = {
      {"127.0.0.1", true},        {"127.255.255.254", true},  {"10.0.0.1", true},          {"10.255.255.255", true},     {"172.16.0.1", true},
      {"172.31.255.255", true},   {"192.168.1.20", true},     {"169.254.10.1", true},      {"100.64.0.1", true},         {"100.127.255.255", true},
      {"172.15.255.255", false},  {"172.32.0.0", false},      {"100.63.255.255", false},   {"100.128.0.0", false},       {"192.169.0.1", false},
      {"11.0.0.1", false},        {"8.8.8.8", false},         {"1.1.1.1", false},          {"169.253.0.1", false},       {"0.0.0.0", false},
      {"::1", false},             {"fe80::1", false},         {"fd00::1", false},          {"2001:4860:4860::8888", false},
      {"::ffff:192.168.1.20", true}, {"::ffff:8.8.8.8", false}, {"::ffff:127.0.0.1", true},
  };
  for (const Case& c : cases) {
    Check(crescent::IsLocalNetworkAddress(Ip(c.address)) == c.local, std::string(c.address) + (c.local ? " is local" : " is not local"));
  }
  Check(!crescent::IsLocalNetworkAddress(net::IPAddress()), "an empty address is not local");
}

void Ordering() {
  using V = std::vector<std::string>;
  Check(crescent::ChooseLanHosts({}) == V{}, "no interfaces, no hosts");
  Check(crescent::ChooseLanHosts({Interface("en0", "192.168.1.20", true)}) == V{"192.168.1.20"}, "one Wi-Fi interface");
  Check(crescent::ChooseLanHosts({Interface("lo0", "127.0.0.1", false), Interface("en0", "192.168.1.20", true)}) == V{"192.168.1.20"}, "loopback is never offered");
  // en0 first, then other wired or Wi-Fi interfaces, then others; private before CGNAT before link-local.
  const V ordered = crescent::ChooseLanHosts({Interface("en5", "10.0.0.7", true), Interface("utun4", "100.101.102.103", false), Interface("en0", "192.168.1.20", true),
                                              Interface("en3", "169.254.9.9", true), Interface("en7", "100.70.0.2", true), Interface("en1", "172.20.0.5", false)});
  Check(ordered == V({"192.168.1.20", "10.0.0.7", "172.20.0.5", "100.70.0.2", "100.101.102.103", "169.254.9.9"}),
        "en0, then the other Wi-Fi or wired private ones, then private on other interfaces, then CGNAT (a tailnet on a tunnel last of those), then link-local: " + [&] { std::string s; for (const auto& h : ordered) s += h + " "; return s; }());
  Check(crescent::ChooseLanHosts({Interface("utun3", "10.8.0.2", false)}).empty(), "a tunnel's private address (a corporate VPN) is not offered, only a tailnet's");
  Check(crescent::ChooseLanHosts({Interface("tailscale0", "100.88.1.2", false)}) == V{"100.88.1.2"}, "a tailnet's address on Linux's tailscale0 is offered");
  Check(crescent::ChooseLanHosts({Interface("tun0", "100.88.1.2", false)}).empty(), "but a CGNAT address on another tunnel is not");
  Check(crescent::ChooseLanHosts({Interface("brother", "192.168.1.9", false)}) == V{"192.168.1.9"}, "an interface whose name only starts with br is not taken for a bridge");
  Check(crescent::ChooseLanHosts({Interface("eth0", "192.168.1.9", false), Interface("tun0", "10.8.0.2", false), Interface("br0", "172.17.0.1", false), Interface("wlp2s0", "192.168.1.10", true)}) ==
            V({"192.168.1.10", "192.168.1.9"}),
        "a Linux machine with a VPN and a bridge offers its Wi-Fi and wired addresses");
  Check(crescent::ChooseLanHosts({Interface("en0", "8.8.4.4", true)}).empty(), "a public address is not this machine's local network");
  Check(crescent::ChooseLanHosts({Interface("en0", "fe80::1", true), Interface("en0", "fd00::2", true)}).empty(), "IPv6 is not offered (IPv4 only for now)");
  for (const char* virtual_name : {"bridge100", "vmnet8", "vmnic0", "vnic1", "vboxnet0", "vnet3", "docker0", "br-1234", "br0", "br12", "virbr0", "lxcbr0", "lxdbr0", "cni0", "flannel.1", "cali123",
                                   "awdl0", "llw0", "ap1", "gif0", "stf0", "anpi0", "veth12", "utun2", "tun0", "tap0", "wg0", "ppp0", "zt0abcd", "ham0", "tailscale0"}) {
    Check(crescent::ChooseLanHosts({Interface(virtual_name, "192.168.64.1", false)}).empty(), std::string("the virtual interface ") + virtual_name + " is not offered");
  }
  Check(crescent::ChooseLanHosts({Interface("en0", "192.168.1.20", true), Interface("en0", "192.168.1.20", true), Interface("en4", "192.168.1.20", true)}) == V{"192.168.1.20"}, "an address is offered once");
  Check(crescent::ChooseLanHosts({Interface("en0", "::ffff:192.168.1.30", true)}) == V{"192.168.1.30"}, "an IPv4-mapped address is offered as IPv4");
  Check(crescent::ChooseLanHosts({Interface("en2", "192.168.1.5", false), Interface("en0", "192.168.1.6", false)}) == V({"192.168.1.6", "192.168.1.5"}), "en0 outranks another interface of the same kind");
  Check(crescent::ChooseLanHosts({Interface("en9", "10.1.1.1", false), Interface("wlan0", "10.1.1.2", true)}) == V({"10.1.1.2", "10.1.1.1"}), "an interface the OS knows as Wi-Fi outranks one it does not");
}

crescent::SyncInterface Windows(const char* friendly_name, const char* address, bool wifi_or_ethernet) {
  crescent::SyncInterface interface = Interface("{9F3A2B7C-1111-4222-8333-444455556666}", address, wifi_or_ethernet);
  interface.friendly_name = friendly_name;
  return interface;
}

void WindowsAdapters() {
  using V = std::vector<std::string>;
  // The name is a GUID; the friendly name says what the adapter is.
  Check(crescent::ChooseLanHosts({Windows("Ethernet", "192.168.1.20", true)}) == V{"192.168.1.20"}, "a wired adapter");
  Check(crescent::ChooseLanHosts({Windows("Wi-Fi", "192.168.1.21", true)}) == V{"192.168.1.21"}, "a Wi-Fi adapter");
  for (const char* tunnel : {"TAP-Windows Adapter V9", "Wintun Userspace Tunnel", "WireGuard Tunnel", "OpenVPN Data Channel Offload", "Corporate VPN", "Bluetooth Network Connection",
                              "Loopback Pseudo-Interface 1", "Teredo Tunneling Pseudo-Interface", "Npcap Loopback Adapter"}) {
    Check(crescent::ChooseLanHosts({Windows(tunnel, "192.168.50.1", true)}).empty(), std::string("the adapter '") + tunnel + "' is not offered");
  }
  // Host-only networks: never a way to this PC for another device, not even when there is nothing else.
  for (const char* host_only : {"vEthernet (WSL)", "vEthernet (WSL (Hyper-V firewall))", "vEthernet (Default Switch)", "vEthernet (nat)", "VMware Network Adapter VMnet8", "VirtualBox Host-Only Network", "Docker"}) {
    Check(crescent::ChooseLanHosts({Windows(host_only, "192.168.50.1", true)}).empty(), std::string("the host-only adapter '") + host_only + "' is never offered");
  }
  // VirtualBox's and VMware's adapters are called "Ethernet 2": the driver's description is what gives them away.
  for (const char* description : {"VirtualBox Host-Only Ethernet Adapter", "VMware Virtual Ethernet Adapter for VMnet1", "TAP-Windows Adapter V9", "WireGuard Tunnel", "Cisco AnyConnect Virtual Miniport Adapter",
                                  "PANGP Virtual Ethernet Adapter", "Fortinet Virtual Ethernet Adapter", "ZeroTier Virtual Port"}) {
    crescent::SyncInterface adapter = Windows("Ethernet 2", "192.168.56.1", true);
    adapter.description = description;
    adapter.virtual_adapter = true;
    Check(crescent::ChooseLanHosts({adapter}).empty() && crescent::ChooseLocateHosts({adapter}, "0.0.0.0").empty(), std::string("an 'Ethernet 2' that is a '") + description + "' is not offered or signed");
  }
  // A Hyper-V host's external switch is its own way onto the network: offered when no real adapter has an address, and not beside one.
  crescent::SyncInterface external = Windows("vEthernet (External)", "192.168.1.30", true);
  external.description = "Hyper-V Virtual Ethernet Adapter";
  external.virtual_adapter = true;
  Check(crescent::ChooseLanHosts({external}) == V{"192.168.1.30"}, "an external switch with no real adapter beside it is offered");
  Check(crescent::ChooseLanHosts({external, Windows("Ethernet", "192.168.1.20", true)}) == V{"192.168.1.20"}, "beside a real adapter it is not");
  Check(crescent::ChooseLocateHosts({external}, "0.0.0.0").empty(), "and it is never signed as an address the Hub listens on");
  crescent::SyncInterface bridge = Windows("Network Bridge", "10.0.0.9", true);
  bridge.virtual_adapter = true;
  Check(crescent::ChooseLanHosts({bridge, Windows("Tailscale", "100.99.0.4", false)}) == V({"100.99.0.4", "10.0.0.9"}), "a bridge is offered after a tailnet's address");
  crescent::SyncInterface usb = Windows("Ethernet 4", "192.168.7.2", true);
  usb.description = "Realtek USB GbE Family Controller";
  Check(crescent::ChooseLanHosts({usb}) == V{"192.168.7.2"}, "a USB network adapter is a real one");
  Check(crescent::ChooseLanHosts({Windows("Tailscale", "100.101.5.5", false)}) == V{"100.101.5.5"}, "a tailnet's adapter with a tailnet address is offered");
  Check(crescent::ChooseLanHosts({Windows("Tailscale", "10.0.0.5", false)}).empty(), "but not with a private one");
  crescent::SyncInterface tailscale = Windows("Tailscale", "100.99.0.4", false);
  tailscale.description = "Tailscale Tunnel";
  tailscale.virtual_adapter = true;
  Check(crescent::ChooseLanHosts({Windows("vEthernet (WSL)", "172.24.0.1", true), Windows("Ethernet 3", "192.168.1.22", true), Windows("VMware Network Adapter VMnet1", "192.168.100.1", true),
                                  tailscale}) == V({"192.168.1.22", "100.99.0.4"}),
        "a Windows machine with WSL and VMware offers its real adapter and its tailnet, nothing else");
}

void ThisMachine() {
  const std::vector<std::string> hosts = crescent::LanHosts();
  bool all_local = true;
  for (const std::string& host : hosts) {
    all_local = all_local && crescent::IsLocalNetworkAddress(Ip(host.c_str()));
    printf("  this machine offers %s\n", host.c_str());
  }
  Check(all_local, "everything this machine offers is a local-network address");
}

}  // namespace

// What the Hub signs as the addresses it listens on (GET /v2/locate, SPEC 10.7): the private addresses of its Wi-Fi and Ethernet ports as they are now, within what the listener is bound to, and nothing
// else: never a tailnet's or a VPN's address, a stale host, or what a pairing code was told to offer.
void LocateAddresses() {
  using V = std::vector<std::string>;
  const std::string any = "0.0.0.0";
  Check(crescent::ChooseLocateHosts({}, any).empty(), "no interfaces, nothing to sign");
  Check(crescent::ChooseLocateHosts({Interface("en0", "192.168.1.20", true)}, any) == V{"192.168.1.20"}, "a Wi-Fi port's private address is signed");
  // Tailscale / a VPN is never signed, even where a pairing code offers it (ChooseLanHosts puts a tailnet's address in the code).
  const std::vector<crescent::SyncInterface> mixed = {Interface("en0", "192.168.1.20", true), Interface("utun4", "100.101.102.103", false), Interface("utun5", "10.8.0.2", false),
                                                       Interface("tailscale0", "100.88.1.2", false), Interface("en3", "169.254.9.9", true), Interface("lo0", "127.0.0.1", false),
                                                       Interface("bridge0", "192.168.64.1", false), Interface("en5", "10.0.0.7", true), Interface("en6", "8.8.8.8", true)};
  const V now = crescent::ChooseLocateHosts(mixed, any);
  Check(now == (V{"10.0.0.7", "192.168.1.20"}), "only Wi-Fi/Ethernet RFC 1918 addresses: no tailnet, no VPN's private address, no link-local, loopback, bridge or public one");
  Check(crescent::ChooseLanHosts(mixed).size() > now.size(), "(the pairing code offers more: it is a list of routes to try, not a claim)");
  // Only what the listener is bound to.
  Check(crescent::ChooseLocateHosts(mixed, "192.168.1.20") == V{"192.168.1.20"}, "bound to one address: that one");
  Check(crescent::ChooseLocateHosts(mixed, "192.168.1.99").empty(), "bound to an address that is no longer this machine's: nothing is signed (a stale startup host)");
  Check(crescent::ChooseLocateHosts(mixed, "100.101.102.103").empty(), "bound to a tailnet address: still nothing is signed");
  Check(crescent::ChooseLocateHosts(mixed, "").size() == 2, "an empty bind address is the wildcard");
  // The address a Mac used to have is not signed after it moved to another network.
  const std::vector<crescent::SyncInterface> moved = {Interface("en0", "10.1.2.3", true)};
  Check(crescent::ChooseLocateHosts(moved, any) == V{"10.1.2.3"} && crescent::ChooseLocateHosts(moved, "192.168.1.20").empty(), "after a move only the current address is signed, and the old startup one is not");
  Check(crescent::ChooseLocateHosts({Interface("enp3s0", "192.168.0.5", false), Interface("wlp2s0", "192.168.0.6", false), Interface("virbr0", "192.168.122.1", false), Interface("docker0", "172.17.0.1", false)}, any) ==
            (V{"192.168.0.5", "192.168.0.6"}),
        "Linux names: physical ports yes, libvirt and docker bridges no");
}

int main(int argc, char** argv) {
  base::AtExitManager exit_manager;
  base::CommandLine::Init(argc, argv);
  Peers();
  Ordering();
  LocateAddresses();
  WindowsAdapters();
  ThisMachine();
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
