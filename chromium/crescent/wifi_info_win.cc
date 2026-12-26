// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/wifi_info.h"

#include <windows.h>

#include <string>

#include "base/strings/utf_string_conversions.h"

namespace crescent {

std::string ComputerName() {
  // The DNS host name: what Settings > System > About calls the computer, without the NetBIOS name's limit of 15 characters.
  DWORD size = 0;
  ::GetComputerNameExW(ComputerNamePhysicalDnsHostname, nullptr, &size);  // asks for the length, the terminator included
  if (size == 0) return std::string();
  std::wstring name(size, L'\0');
  if (!::GetComputerNameExW(ComputerNamePhysicalDnsHostname, name.data(), &size)) return std::string();
  name.resize(size);  // (now without the terminator)
  return base::WideToUTF8(name);
}

}  // namespace crescent

namespace crescent::vpn {

// The network's name is not read on Windows: access stays unknown and the name empty, and the row says "Wi-Fi" (vpn_route.h: LanLabel).
WifiInfo ReadWifiInfo() { return WifiInfo(); }

}  // namespace crescent::vpn
