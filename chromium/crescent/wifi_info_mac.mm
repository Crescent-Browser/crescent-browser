// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/wifi_info.h"

#import <CoreLocation/CoreLocation.h>
#import <CoreWLAN/CoreWLAN.h>
#import <Foundation/Foundation.h>

#include "base/strings/sys_string_conversions.h"

namespace crescent {

std::string ComputerName() {
  @autoreleasepool {
    NSString* name = [NSHost currentHost].localizedName;
    return name.length ? base::SysNSStringToUTF8(name) : std::string();
  }
}

}  // namespace crescent

namespace crescent::vpn {

WifiInfo ReadWifiInfo() {
  WifiInfo info;
  @autoreleasepool {
    // Creating the manager and reading authorizationStatus does not ask for anything and does not start location updates.
    CLLocationManager* manager = [[CLLocationManager alloc] init];
    switch (manager.authorizationStatus) {
      case kCLAuthorizationStatusNotDetermined:
        info.access = LocationAccess::kNotDetermined;
        break;
      case kCLAuthorizationStatusRestricted:
      case kCLAuthorizationStatusDenied:
        info.access = LocationAccess::kDenied;
        break;
      case kCLAuthorizationStatusAuthorizedAlways:  // the only "yes" macOS has (the "when in use" status does not exist there)
        info.access = LocationAccess::kAuthorized;
        break;
    }
    if (MaySeeSsid(info.access)) {
      CWInterface* wifi = [CWWiFiClient sharedWiFiClient].interface;
      NSString* name = wifi.powerOn ? wifi.ssid : nil;
      if (name.length > 0) info.ssid = base::SysNSStringToUTF8(name);
    }
  }
  return info;
}

}  // namespace crescent::vpn
