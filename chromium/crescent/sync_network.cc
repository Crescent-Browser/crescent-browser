// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/sync_network.h"

#include <algorithm>
#include <set>
#include <utility>

#include "base/strings/string_util.h"
#include "net/base/network_interfaces.h"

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

// Windows has no short names: an adapter is a GUID, and what says what it is is its description. Tunnels, VPNs and pseudo-interfaces are never a way onto the person's network.
bool IsTunnelFriendlyName(const std::string& friendly_name) {
  const std::string lower = base::ToLowerASCII(friendly_name);
  for (const char* part : {"tap-windows", "tap adapter", "wintun", "wireguard", "openvpn", "vpn", "bluetooth", "loopback", "teredo", "isatap", "6to4", "pseudo-interface", "npcap", "tailscale"}) {
    if (lower.find(part) != std::string::npos) {
      return true;
    }
  }
  return false;
}

// Virtual switches, which are usually host-only (WSL, the Default Switch, VMware and VirtualBox networks) but are also how a Hyper-V host reaches the real network through an
// external switch: so they are offered, after every physical adapter, not refused.
bool IsVirtualSwitchFriendlyName(const std::string& friendly_name) {
  const std::string lower = base::ToLowerASCII(friendly_name);
  for (const char* part : {"vethernet", "vmware", "virtualbox", "hyper-v", "wsl", "docker", "virtual"}) {
    if (lower.find(part) != std::string::npos) {
      return true;
    }
  }
  return false;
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
  // (A tailnet's Windows adapter is named for it: it is a tunnel with a tailnet address too.)
  const bool has_friendly_name = !interface.friendly_name.empty() && interface.friendly_name != interface.name;
  const bool tailnet_adapter = base::ToLowerASCII(interface.friendly_name).find("tailscale") != std::string::npos && IsCgnat(address);
  if ((IsVirtualName(interface.name) || (has_friendly_name && IsTunnelFriendlyName(interface.friendly_name))) && !tunnel_with_tailnet_address && !tailnet_adapter) {
    return 0;
  }
  const bool virtual_switch = has_friendly_name && IsVirtualSwitchFriendlyName(interface.friendly_name);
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
  if (virtual_switch) {
    return score >= 40 ? 7 : 3;  // a private address on a virtual switch ranks after every physical adapter, a tailnet and a physical link-local address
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
  for (const SyncInterface& interface : interfaces) {
    const int score = Score(interface);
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
    // A Wi-Fi or wired port; and not a virtual switch (a VM's or WSL's network is not the person's own).
    const bool has_friendly_name = !interface.friendly_name.empty() && interface.friendly_name != interface.name;
    if (has_friendly_name && IsVirtualSwitchFriendlyName(interface.friendly_name)) {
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

namespace {
std::vector<SyncInterface> OwnInterfaces() {
  net::NetworkInterfaceList list;
  if (!net::GetNetworkList(&list, net::EXCLUDE_HOST_SCOPE_VIRTUAL_INTERFACES)) {
    return {};
  }
  std::vector<SyncInterface> interfaces;
  for (const net::NetworkInterface& n : list) {
    SyncInterface interface;
    interface.name = n.name;
    interface.friendly_name = n.friendly_name;
    interface.wifi_or_ethernet = n.type == net::NetworkChangeNotifier::CONNECTION_WIFI || n.type == net::NetworkChangeNotifier::CONNECTION_ETHERNET;
    interface.address = n.address;
    interfaces.push_back(std::move(interface));
  }
  return interfaces;
}
}  // namespace

std::vector<std::string> LocateHosts(const std::string& bind_address) {
  return ChooseLocateHosts(OwnInterfaces(), bind_address);
}

std::vector<std::string> LanHosts() {
  net::NetworkInterfaceList list;
  if (!net::GetNetworkList(&list, net::EXCLUDE_HOST_SCOPE_VIRTUAL_INTERFACES)) {
    return {};
  }
  std::vector<SyncInterface> interfaces;
  for (const net::NetworkInterface& n : list) {
    SyncInterface interface;
    interface.name = n.name;
    interface.friendly_name = n.friendly_name;
    interface.wifi_or_ethernet = n.type == net::NetworkChangeNotifier::CONNECTION_WIFI || n.type == net::NetworkChangeNotifier::CONNECTION_ETHERNET;
    interface.address = n.address;
    interfaces.push_back(std::move(interface));
  }
  return ChooseLanHosts(interfaces);
}

}  // namespace crescent
