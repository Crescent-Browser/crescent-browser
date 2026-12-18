// Copyright 2026 Crescent Authors. MIT License.
// How many other devices are connected to the Hub that runs on this Mac, for the Hub indicator (sync_status_policy.h, prism_views.cc). Pure: the browser asks the running Hub for its devices
// (DesktopHub's "devices" action) and this counts them.
//
// What "connected right now" can mean. The Hub keeps no list of open connections: a device's request is one request, and a long poll is a held one. What it does keep, for each active
// device, is the time of the last call it counted (Hub::LastSeenOf: a pull, an acknowledgement, a write, a file, the snapshot). A Mac joined to this Hub asks again within seconds, all day (it
// watches with a wait of three seconds, MacSync), and a phone with the app open does the same, so a device that has not made a call for half a minute is not connected: the app is shut, the
// phone is asleep or away, the Mac is off or on another network. So this counts the devices that made a call in the last kConnectedWithinMs, which is the closest thing the Hub knows to
// "connected right now". It lags by up to that long when a device goes, and by one look of the browser's (HubPresence) when one comes.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace crescent::hub_presence {

// A device made a call the Hub counted within this long ago, or it is not connected.
constexpr int64_t kConnectedWithinMs = 30 * 1000;

// One active device of the Hub, as its "devices" answer lists it.
struct Device {
  std::string id;
  std::string role;        // "member" for a computer or phone that syncs; "recovery" for the Recovery Kit's key
  int64_t seen_ms = 0;     // the Hub's clock (milliseconds since 1970) at the last call it counted, 0 for never
};

// Whether a device counts as connected: it made a call, and not longer ago than the window. A time in the future (this Mac's clock was set back since) counts only as far as the window,
// so that a clock that jumps cannot keep a device connected for good.
inline bool IsConnected(int64_t seen_ms, int64_t now_ms) {
  if (seen_ms <= 0) return false;
  const int64_t age = now_ms - seen_ms;
  return age <= kConnectedWithinMs && age >= -kConnectedWithinMs;
}

// What the Hub's "devices" action answered: this computer's own device id (the Hub's), and every active device.
struct Reading {
  std::string self;
  std::vector<Device> devices;
};

// The other devices connected now: the active members that sync (not the Hub's own device, not the Recovery Kit's key) that made a call within the window.
inline int ConnectedNow(const Reading& reading, int64_t now_ms) {
  int count = 0;
  for (const Device& device : reading.devices) {
    if (device.role == "member" && device.id != reading.self && IsConnected(device.seen_ms, now_ms)) ++count;
  }
  return count;
}

}  // namespace crescent::hub_presence
