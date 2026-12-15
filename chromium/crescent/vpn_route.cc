// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/vpn_route.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/strings/string_util.h"
#include "net/base/ip_address.h"

namespace crescent::vpn {
namespace {

bool InRange(const net::IPAddress& address, const char* base, size_t prefix) {
  net::IPAddress network;
  return network.AssignFromIPLiteral(base) && net::IPAddressMatchesPrefix(address, network, prefix);
}

std::optional<net::IPAddress> ParseV4(std::string_view text) {
  // A dotted quad only: no spaces, no port, no leading zeros ("010.0.0.1" is read as octal by some resolvers), nothing IPv6.
  int dots = 0;
  for (char c : text) {
    if (c == '.') ++dots;
    else if (c < '0' || c > '9') return std::nullopt;
  }
  if (dots != 3) return std::nullopt;
  size_t start = 0;
  while (start <= text.size()) {
    size_t end = text.find('.', start);
    if (end == std::string_view::npos) end = text.size();
    const std::string_view part = text.substr(start, end - start);
    if (part.empty() || part.size() > 3 || (part.size() > 1 && part[0] == '0')) return std::nullopt;
    start = end + 1;
  }
  net::IPAddress address;
  if (!address.AssignFromIPLiteral(text) || !address.IsIPv4()) return std::nullopt;
  return address;
}

AddressClass ClassifyParsed(const net::IPAddress& a) {
  if (InRange(a, "127.0.0.0", 8)) return AddressClass::kLoopback;
  if (InRange(a, "169.254.0.0", 16)) return AddressClass::kLinkLocal;
  if (InRange(a, "10.0.0.0", 8) || InRange(a, "172.16.0.0", 12) || InRange(a, "192.168.0.0", 16)) return AddressClass::kPrivate;
  if (InRange(a, "100.64.0.0", 10)) return AddressClass::kCgnat;
  return AddressClass::kPublic;
}

bool Contains(const std::string& text, const char* part) {
  return base::ToLowerASCII(text).find(part) != std::string::npos;
}

bool IsTunnelName(const SyncInterface& i) {
  return base::StartsWith(i.name, "utun") || base::StartsWith(i.name, "tailscale") || base::StartsWith(i.name, "wt") || base::StartsWith(i.name, "tun") ||
         Contains(i.friendly_name, "tailscale") || Contains(i.friendly_name, "netbird") || Contains(i.friendly_name, "warp") || Contains(i.friendly_name, "wintun");
}

bool IsZeroTierName(const SyncInterface& i) {
  // macOS: feth<number>. Linux: zt<hash>. Windows: the adapter is named for ZeroTier.
  return base::StartsWith(i.name, "feth") || base::StartsWith(i.name, "zt") || Contains(i.friendly_name, "zerotier");
}

std::optional<net::IPAddress> Usable(const SyncInterface& i) {
  net::IPAddress address = i.address;
  if (address.IsIPv4MappedIPv6()) address = net::ConvertIPv4MappedIPv6ToIPv4(address);
  if (!address.IsIPv4() || address.IsZero()) return std::nullopt;
  return address;
}

}  // namespace

std::string_view ProviderId(Provider provider) {
  switch (provider) {
    case Provider::kTailscale: return "tailscale";
    case Provider::kZeroTier: return "zerotier";
    case Provider::kWireGuard: return "wireguard";
    case Provider::kWarp: return "warp";
    case Provider::kNetBird: return "netbird";
    case Provider::kOther: return "other";
    case Provider::kNone: break;
  }
  return "";
}

Provider ParseProvider(std::string_view id) {
  for (Provider provider : {Provider::kTailscale, Provider::kZeroTier, Provider::kWireGuard, Provider::kWarp, Provider::kNetBird, Provider::kOther}) {
    if (id == ProviderId(provider)) return provider;
  }
  return Provider::kNone;
}

bool NeedsTypedAddress(Provider provider) {
  return provider == Provider::kWireGuard || provider == Provider::kOther;
}

AddressClass ClassifyAddress(std::string_view address) {
  const auto parsed = ParseV4(address);
  return parsed ? ClassifyParsed(*parsed) : AddressClass::kInvalid;
}

bool IsRouteAddress(std::string_view address) {
  const AddressClass kind = ClassifyAddress(address);
  return kind == AddressClass::kPrivate || kind == AddressClass::kCgnat;
}

std::optional<std::string> FindOwnAddress(Provider provider, const std::vector<SyncInterface>& interfaces) {
  if (provider == Provider::kNone || NeedsTypedAddress(provider)) return std::nullopt;
  for (const SyncInterface& i : interfaces) {
    const auto address = Usable(i);
    if (!address) continue;
    const AddressClass kind = ClassifyParsed(*address);
    switch (provider) {
      case Provider::kTailscale:
      case Provider::kNetBird:
        if (kind == AddressClass::kCgnat && IsTunnelName(i)) return address->ToString();
        // A Tailscale or NetBird client whose interface carries its own name (Windows, Linux).
        if (kind == AddressClass::kCgnat && (Contains(i.friendly_name, provider == Provider::kTailscale ? "tailscale" : "netbird") ||
                                             (provider == Provider::kTailscale && base::StartsWith(i.name, "tailscale")) ||
                                             (provider == Provider::kNetBird && base::StartsWith(i.name, "wt")))) {
          return address->ToString();
        }
        break;
      case Provider::kWarp:
        if (kind == AddressClass::kCgnat && InRange(*address, "100.96.0.0", 12) && IsTunnelName(i)) return address->ToString();
        break;
      case Provider::kZeroTier:
        if ((kind == AddressClass::kPrivate || kind == AddressClass::kCgnat) && IsZeroTierName(i)) return address->ToString();
        break;
      default:
        break;
    }
  }
  return std::nullopt;
}

TypedAddress CheckTypedAddress(std::string_view text, const std::vector<SyncInterface>& interfaces, std::string* normalized) {
  std::string trimmed;
  base::TrimWhitespaceASCII(text, base::TRIM_ALL, &trimmed);
  const auto parsed = ParseV4(trimmed);
  if (!parsed) return TypedAddress::kNotAnAddress;
  const AddressClass kind = ClassifyParsed(*parsed);
  if (kind != AddressClass::kPrivate && kind != AddressClass::kCgnat) return TypedAddress::kNotPrivate;
  bool mine = false;
  for (const SyncInterface& i : interfaces) {
    const auto address = Usable(i);
    if (address && *address == *parsed) mine = true;
  }
  if (!mine) return TypedAddress::kNotOnThisMac;
  if (normalized) *normalized = parsed->ToString();
  return TypedAddress::kOk;
}

RouteStatus ClientStatus(bool hub_offers, std::optional<bool> on_vpn, Probe probe) {
  if (!hub_offers) return {Pill::kSetUp, Detail::kNoRecord};
  switch (probe) {
    case Probe::kRunning: return {Pill::kChecking, Detail::kNone};
    case Probe::kOk: return {Pill::kReady, Detail::kReady};
    case Probe::kWrongDevice: return {Pill::kUnreachable, Detail::kWrongDevice};
    case Probe::kBadAddress: return {Pill::kUnreachable, Detail::kBadAddress};
    case Probe::kNoAnswer: return {Pill::kUnreachable, on_vpn.value_or(true) ? Detail::kHubNoAnswer : Detail::kNotOnVpn};
    case Probe::kNotRun: break;
  }
  // Nothing checked yet: say what is known. A Mac that is certainly not on that VPN is told so at once.
  if (on_vpn.has_value() && !*on_vpn) return {Pill::kSetUp, Detail::kNotOnVpn};
  return {Pill::kSetUp, Detail::kNone};
}

RouteStatus WithReach(RouteStatus status, Reach reach) {
  if (status.pill != Pill::kReady) return status;
  switch (reach) {
    case Reach::kAnswering: return status;
    case Reach::kSilent: return {Pill::kSilent, Detail::kWentQuiet};
    case Reach::kUnknown: return {Pill::kChecking, Detail::kNone};
  }
  return status;
}

RouteStatus ClientLanStatus(bool busy, bool verified_before, Reach reach) {
  switch (reach) {
    case Reach::kAnswering: return {Pill::kReady, Detail::kReady};
    case Reach::kSilent: return verified_before ? RouteStatus{Pill::kSilent, Detail::kWentQuiet} : RouteStatus{Pill::kUnreachable, Detail::kNone};
    case Reach::kUnknown: break;
  }
  return busy || verified_before ? RouteStatus{Pill::kChecking, Detail::kNone} : RouteStatus{Pill::kUnreachable, Detail::kNone};
}

RouteStatus HostStatus(bool has_address, Probe probe) {
  if (probe == Probe::kRunning) return {Pill::kChecking, Detail::kNone};
  if (!has_address) return {probe == Probe::kNotRun ? Pill::kSetUp : Pill::kUnreachable, probe == Probe::kBadAddress ? Detail::kBadAddress : Detail::kNoAddress};
  switch (probe) {
    case Probe::kOk: return {Pill::kReady, Detail::kReady};
    case Probe::kNoAnswer: return {Pill::kUnreachable, Detail::kNotListening};
    case Probe::kWrongDevice: return {Pill::kUnreachable, Detail::kWrongDevice};
    case Probe::kBadAddress: return {Pill::kUnreachable, Detail::kBadAddress};
    default: break;
  }
  return {Pill::kSetUp, Detail::kNone};
}

Rows RowsToShow(bool switch_on, bool route_known) {
  return {.wifi = true, .vpn = switch_on || route_known};
}

bool MaySeeSsid(LocationAccess access) {
  return access == LocationAccess::kAuthorized;
}

std::string LanLabel(LanKind kind, std::string_view ssid) {
  if (kind == LanKind::kWifi) return ssid.empty() ? "Same Wi-Fi" : "Same Wi-Fi · " + std::string(ssid);
  return kind == LanKind::kWired ? "Same network" : "No network";
}

RouteWrites::RouteWrites() = default;
RouteWrites::~RouteWrites() = default;

void RouteWrites::Run(Write write) {
  if (running_) {
    queued_.push_back(std::move(write));
    return;
  }
  running_ = true;
  std::move(write).Run(base::BindOnce(&RouteWrites::Next, weak_.GetWeakPtr()));
}

void RouteWrites::Next() {
  running_ = false;
  if (queued_.empty()) return;
  Write next = std::move(queued_.front());
  queued_.pop_front();
  Run(std::move(next));
}

bool ClearNow(bool busy, bool* waiting) {
  *waiting = busy;
  return !busy;
}

bool ClearDue(bool busy, bool* waiting) {
  if (!*waiting || busy) return false;
  *waiting = false;
  return true;
}

}  // namespace crescent::vpn
