// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/sync_network.h"

#include <algorithm>
#include <initializer_list>
#include <set>
#include <utility>

#include "base/strings/string_util.h"
#include "build/build_config.h"
#include "net/base/network_interfaces.h"

#if BUILDFLAG(IS_WIN)
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>

#include "base/strings/utf_string_conversions.h"
#include "net/base/winsock_init.h"
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace crescent {
namespace {

bool InRange(const net::IPAddress& address, const char* base, size_t prefix) {
  net::IPAddress network;
  return network.AssignFromIPLiteral(base) && net::IPAddressMatchesPrefix(address, network, prefix);
}

bool IsRfc1918(const net::IPAddress& a) {
  return InRange(a, "10.0.0.0", 8) || InRange(a, "172.16.0.0", 12) || InRange(a, "192.168.0.0", 16);
}
bool IsCgnat(const net::IPAddress& a) {
  return InRange(a, "100.64.0.0", 10);
}
bool IsLinkLocal(const net::IPAddress& a) {
  return InRange(a, "169.254.0.0", 16);
}

// Interfaces that are not a way onto the person's network: VM and container bridges and virtual NICs, AirDrop and other peer-to-peer links, tunnels and VPNs.
bool IsVirtualName(const std::string& name) {
  for (const char* prefix : {"bridge", "vmnet", "vmnic", "vnic", "vboxnet", "vnet", "veth", "docker", "virbr", "lxc", "lxd", "cni", "flannel", "cali", "utun", "tun", "tap", "wg", "ppp",
                             "zt", "ham", "tailscale", "awdl", "llw", "ap", "gif", "stf", "anpi", "lo"}) {
    if (base::StartsWith(name, prefix)) {
      return true;
    }
  }
  // Linux bridges: br0, br-1a2b3c.
  return name.size() > 2 && name[0] == 'b' && name[1] == 'r' && (name[2] == '-' || (name[2] >= '0' && name[2] <= '9'));
}

// Windows has no short names: an adapter is a GUID, and what says what it is is the name a person sees and the driver's description. Both are read, lower case; "" for an
// interface that has neither (everywhere else).
std::string AdapterText(const SyncInterface& interface) {
  const bool has_friendly_name = !interface.friendly_name.empty() && interface.friendly_name != interface.name;
  return base::ToLowerASCII((has_friendly_name ? interface.friendly_name : std::string()) + "\n" + interface.description);
}

bool ContainsOne(const std::string& text, std::initializer_list<const char*> parts) {
  return std::ranges::any_of(parts, [&](const char* part) { return text.find(part) != std::string::npos; });
}

// Tunnels, VPNs and pseudo-interfaces: never a way onto the person's network.
bool IsTunnelAdapter(const std::string& text) {
  return ContainsOne(text, {"tap-windows", "tap adapter", "wintun", "wireguard", "openvpn", "vpn", "tunnel", "bluetooth", "loopback", "teredo", "isatap", "6to4", "pseudo-interface",
                            "npcap", "tailscale", "zerotier", "hamachi", "netbird", "nordlynx", "warp", "anyconnect", "fortinet", "pangp", "juniper", "sonicwall", "wan miniport"});
}

// Networks that only this PC and its own virtual machines are on.
bool IsHostOnlyAdapter(const std::string& text) {
  return ContainsOne(text, {"vethernet (wsl", "vethernet (default switch", "vethernet (nat", "docker", "virtualbox", "vmware"});
}

// Another adapter with no hardware behind it: usually one more such network, but also how a Hyper-V host with an external switch, or a PC with a network bridge, is on
// the real one.
bool IsVirtualAdapter(const SyncInterface& interface, const std::string& text) {
  // (Not by "hyper-v" alone: inside a Hyper-V machine that is its one real adapter's name.)
  return interface.virtual_adapter || ContainsOne(text, {"vethernet", "virtual", "wsl"});
}

bool IsVirtual(const SyncInterface& interface) {
  return IsVirtualAdapter(interface, AdapterText(interface));
}

// Higher is better; 0 is not offered.
int Score(const SyncInterface& interface) {
  net::IPAddress address = interface.address;
  if (address.IsIPv4MappedIPv6()) {
    address = net::ConvertIPv4MappedIPv6ToIPv4(address);
  }
  if (!address.IsIPv4() || address.IsZero() || InRange(address, "127.0.0.0", 8)) {
    return 0;
  }
  // A tunnel is not a way onto the person's own network, except that a tailnet's address (carrier-grade NAT space) lives on one: offered, last.
  const bool tunnel_with_tailnet_address = (base::StartsWith(interface.name, "utun") || base::StartsWith(interface.name, "tailscale")) && IsCgnat(address);
  // (A tailnet's Windows adapter is named for it: it is a tunnel with a tailnet address too, and no hardware.)
  const std::string text = AdapterText(interface);
  const bool tailnet_adapter = text.find("tailscale") != std::string::npos && IsCgnat(address);
  if ((IsVirtualName(interface.name) || IsTunnelAdapter(text) || IsHostOnlyAdapter(text)) && !tunnel_with_tailnet_address && !tailnet_adapter) {
    return 0;
  }
  const bool virtual_adapter = !tailnet_adapter && IsVirtualAdapter(interface, text);
  int score = 0;
  if (IsRfc1918(address)) {
    score = 40;
  } else if (IsCgnat(address)) {
    score = 20;
  } else if (IsLinkLocal(address)) {
    score = 5;
  } else {
    return 0;  // a public address: not this machine's local network
  }
  if (virtual_adapter) {
    return score >= 40 ? 7 : 3;  // a private address on a virtual adapter ranks after every physical adapter, a tailnet and a physical link-local address
  }
  if (interface.wifi_or_ethernet) {
    score += 6;
  }
  if (interface.name == "en0") {
    score += 3;
  } else if (base::StartsWith(interface.name, "en") || base::StartsWith(interface.name, "eth") || base::StartsWith(interface.name, "wl")) {
    score += 1;
  }
  return score;
}

}  // namespace

bool IsLocalNetworkAddress(const net::IPAddress& address) {
  net::IPAddress v4 = address;
  if (v4.IsIPv4MappedIPv6()) {
    v4 = net::ConvertIPv4MappedIPv6ToIPv4(v4);
  }
  if (!v4.IsIPv4()) {
    return false;
  }
  return InRange(v4, "127.0.0.0", 8) || IsRfc1918(v4) || IsCgnat(v4) || IsLinkLocal(v4);
}

std::vector<std::string> ChooseLanHosts(const std::vector<SyncInterface>& interfaces) {
  std::vector<std::pair<int, std::string>> scored;
  std::set<std::string> seen;
  // (40 and up: a private address of a real adapter. With one, no virtual adapter's address is this PC's way onto the network.)
  const bool real = std::ranges::any_of(interfaces, [](const SyncInterface& interface) { return Score(interface) >= 40; });
  for (const SyncInterface& interface : interfaces) {
    const int score = real && IsVirtual(interface) && AdapterText(interface).find("tailscale") == std::string::npos ? 0 : Score(interface);
    net::IPAddress address = interface.address;
    if (address.IsIPv4MappedIPv6()) {
      address = net::ConvertIPv4MappedIPv6ToIPv4(address);
    }
    if (score > 0 && seen.insert(address.ToString()).second) {
      scored.emplace_back(score, address.ToString());
    }
  }
  std::stable_sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  std::vector<std::string> hosts;
  for (auto& item : scored) {
    hosts.push_back(std::move(item.second));
  }
  return hosts;
}

std::vector<std::string> ChooseLocateHosts(const std::vector<SyncInterface>& interfaces, const std::string& bind_address) {
  const bool wildcard = bind_address.empty() || bind_address == "0.0.0.0";
  std::vector<std::string> hosts;
  for (const SyncInterface& interface : interfaces) {
    net::IPAddress address = interface.address;
    if (address.IsIPv4MappedIPv6()) {
      address = net::ConvertIPv4MappedIPv6ToIPv4(address);
    }
    if (!address.IsIPv4() || !IsRfc1918(address) || Score(interface) == 0) {
      continue;
    }
    // A Wi-Fi or wired port; and not a virtual adapter (a VM's or WSL's network is not the person's own).
    if (IsVirtual(interface)) {
      continue;
    }
    const bool physical_name = base::StartsWith(interface.name, "en") || base::StartsWith(interface.name, "eth") || base::StartsWith(interface.name, "wl");
    if (!interface.wifi_or_ethernet && !physical_name) {
      continue;
    }
    const std::string text = address.ToString();
    if (!wildcard && text != bind_address) {
      continue;
    }
    if (std::find(hosts.begin(), hosts.end(), text) == hosts.end()) {
      hosts.push_back(text);
    }
  }
  std::sort(hosts.begin(), hosts.end());
  return hosts;
}

SyncInterface ToSyncInterface(const net::NetworkInterface& n) {
  SyncInterface interface;
  interface.name = n.name;
  interface.friendly_name = n.friendly_name;
  interface.wifi_or_ethernet = n.type == net::NetworkChangeNotifier::CONNECTION_WIFI || n.type == net::NetworkChangeNotifier::CONNECTION_ETHERNET;
  interface.address = n.address;
#if BUILDFLAG(IS_WIN)
  MIB_IF_ROW2 row = {};
  row.InterfaceIndex = n.interface_index;
  if (::GetIfEntry2(&row) == NO_ERROR) {
    interface.description = base::WideToUTF8(row.Description);
    interface.virtual_adapter = !row.InterfaceAndOperStatusFlags.HardwareInterface;
  }
#endif
  return interface;
}

namespace {
std::vector<SyncInterface> OwnInterfaces() {
  net::NetworkInterfaceList list;
  if (!net::GetNetworkList(&list, net::EXCLUDE_HOST_SCOPE_VIRTUAL_INTERFACES)) {
    return {};
  }
  std::vector<SyncInterface> interfaces;
  for (const net::NetworkInterface& n : list) {
    interfaces.push_back(ToSyncInterface(n));
  }
  return interfaces;
}
}  // namespace

std::vector<std::string> LocateHosts(const std::string& bind_address) {
  return ChooseLocateHosts(OwnInterfaces(), bind_address);
}

std::vector<std::string> LanHosts() {
  return ChooseLanHosts(OwnInterfaces());
}

int FreePort() {
#if BUILDFLAG(IS_WIN)
  net::EnsureWinsockInit();
  const SOCKET fd = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_NO_HANDLE_INHERIT);
  if (fd == INVALID_SOCKET) return 0;
#else
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return 0;
#endif
  sockaddr_in address = {};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_ANY);
  address.sin_port = 0;
  int port = 0;
  if (bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0) {
    socklen_t length = sizeof(address);
    if (getsockname(fd, reinterpret_cast<sockaddr*>(&address), &length) == 0) port = ntohs(address.sin_port);
  }
#if BUILDFLAG(IS_WIN)
  closesocket(fd);
#else
  close(fd);
#endif
  return port;
}

}  // namespace crescent
