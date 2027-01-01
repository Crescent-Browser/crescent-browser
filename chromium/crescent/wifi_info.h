// Copyright 2026 Crescent Authors. MIT License.
// The Wi-Fi network this Mac is on, for the "Same Wi-Fi" row. Reading the network's name needs Location Services authorization on macOS 14 and later; this only READS the
// authorization status and uses the name when it is already granted. It never asks, so no system prompt can come from it (vpn_route.h: MaySeeSsid). Windows gives the
// computer's name and no network name (wifi_info_win.cc).
#ifndef CRESCENT_WIFI_INFO_H_
#define CRESCENT_WIFI_INFO_H_

#include <string>

#include "crescent/vpn_route.h"

namespace crescent {
// What the person calls this computer (macOS: System Settings > General > About > Name; Windows: its host name), "" when it cannot be read. UI thread.
std::string ComputerName();
}  // namespace crescent

namespace crescent::vpn {

struct WifiInfo {
  LocationAccess access = LocationAccess::kUnknown;  // this app's Location Services authorization, as it already is
  std::string ssid;                                  // empty unless access allows it and the Mac is on a named network
};

// UI thread (Core Location and Core WLAN are asked from the main thread). Safe to call often; nothing here prompts or starts location updates.
WifiInfo ReadWifiInfo();

}  // namespace crescent::vpn

#endif  // CRESCENT_WIFI_INFO_H_
