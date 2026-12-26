// Copyright 2026 Crescent Authors. MIT License.
// What the Hub host needs to know about the local network (issue #68): which peers it serves, and which addresses a phone can reach this machine at. The Hub is for the
// person's own devices on the same network (or a private overlay such as a tailnet), so a connection from anywhere else is not served, and the addresses put into a pairing
// code are this machine's private ones, best first.
#ifndef CRESCENT_SYNC_NETWORK_H_
#define CRESCENT_SYNC_NETWORK_H_

#include <string>
#include <vector>

#include "net/base/ip_address.h"

namespace net {
struct NetworkInterface;
}

namespace crescent {

// An interface as the ordering sees it: the OS's list is turned into these, tests make their own.
struct SyncInterface {
  std::string name;               // "en0", "utun3", ... (on Windows the adapter's GUID)
  std::string friendly_name;      // what a person sees; the same as name except on Windows ("Ethernet 2", "vEthernet (WSL)")
  bool wifi_or_ethernet = false;  // the OS knows it as a Wi-Fi or wired interface
  net::IPAddress address;         // one address of the interface
  // Windows only, where neither name says reliably what an adapter is (VirtualBox's is an "Ethernet 2"):
  std::string description;        // the driver's name for it ("Intel(R) Wi-Fi 6 AX201", "VirtualBox Host-Only Ethernet Adapter")
  bool virtual_adapter = false;   // the system says no hardware is behind it
};

// One entry of net::GetNetworkList as the ordering sees it, with what Windows says of the adapter. Blocking.
SyncInterface ToSyncInterface(const net::NetworkInterface& one);  // (`interface` is a macro to a file that includes COM's headers)

// Whether `address` is on a network a person's devices share: IPv4 loopback, private (10/8, 172.16/12, 192.168/16), link-local (169.254/16) and carrier-grade NAT
// (100.64/10, where tailnets live). IPv4-mapped IPv6 addresses count as their IPv4 address; any other IPv6 address does not (IPv4 only for now).
bool IsLocalNetworkAddress(const net::IPAddress& address);

// The hosts a phone can reach this machine at, best first: private IPv4 addresses (10/8, 172.16/12, 192.168/16) of Wi-Fi and wired interfaces, "en0" first, then other private
// addresses, then CGNAT (a tailnet, also on a tunnel interface), and link-local addresses only when nothing else is left. Loopback, IPv6 and addresses of virtual interfaces (VM
// bridges, containers, AirDrop, tunnels) are never offered, except a tailnet's address on a tunnel; no address is offered twice. On Windows the host-only networks (WSL, the
// Default Switch, VirtualBox, VMware) are never offered either; another virtual adapter (a Hyper-V host's external switch, a network bridge) only when no real one has a
// private address, since it is then this PC's own way onto the network.
std::vector<std::string> ChooseLanHosts(const std::vector<SyncInterface>& interfaces);

// The addresses this Hub may SIGN as ones it listens on (GET /v2/locate, SPEC 10.7): RFC 1918 IPv4 addresses of this machine's Wi-Fi and wired interfaces as they are NOW, and only those that the
// listener is bound to: all of them for the wildcard address (`bind_address` "0.0.0.0" or empty), else only `bind_address` itself, and only while it is still an address of such an interface. Never a
// tailnet's or another VPN's address, a link-local one, a virtual switch's or bridge's, the host an earlier start used, or one a pairing code was told to offer: those are routes, this is a claim
// that a joined computer takes for the Hub's own word.
std::vector<std::string> ChooseLocateHosts(const std::vector<SyncInterface>& interfaces, const std::string& bind_address);

// The same for this machine's interfaces now. Empty when the OS cannot list them or none qualifies.
std::vector<std::string> LanHosts();
// ChooseLocateHosts for this machine's interfaces now. Empty when the OS cannot list them or none qualifies.
std::vector<std::string> LocateHosts(const std::string& bind_address);

// A TCP port this machine had free a moment ago, for a Hub that is to listen on it later: bound once and let go, never listened on (so no firewall asks
// about it). 0 when none could be had. Blocks.
int FreePort();

}  // namespace crescent

#endif  // CRESCENT_SYNC_NETWORK_H_
