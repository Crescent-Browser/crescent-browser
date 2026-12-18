// Copyright 2026 Crescent Authors. MIT License.
// Reads the answer of the Hub's "devices" action for the Hub indicator (hub_presence.h): the one place that knows its shape. Checked in sidebar_policy_smoke (HUB_PRESENCE_READ_PASS).
#ifndef CRESCENT_HUB_PRESENCE_READ_H_
#define CRESCENT_HUB_PRESENCE_READ_H_

#include <cstdint>
#include <optional>
#include <string>

#include "base/json/json_reader.h"
#include "base/values.h"
#include "crescent/hub_presence_policy.h"

namespace crescent::hub_presence {

// The Hub's answer, as DesktopHub::Call("devices") makes it: {"ok":true,"head":n,"self":"<the Hub's own device>","devices":[{"device","role","acked","seen"}]}, "seen" the Hub's clock in milliseconds
// since 1970 at the device's last counted call (0 for never). Nullopt for anything else (an error answer, a Hub that is not ready or is moving, a device without the fields): the caller keeps the
// number it had rather than guess.
inline std::optional<Reading> ReadDevices(const std::string& answer) {
  std::optional<base::DictValue> dict = base::JSONReader::ReadDict(answer, base::JSON_PARSE_RFC);
  if (!dict || !dict->FindBool("ok").value_or(false)) return std::nullopt;
  const std::string* self = dict->FindString("self");
  const base::ListValue* list = dict->FindList("devices");
  if (!self || !list) return std::nullopt;
  Reading reading;
  reading.self = *self;
  for (const base::Value& item : *list) {
    const base::DictValue* entry = item.GetIfDict();
    const std::string* id = entry ? entry->FindString("device") : nullptr;
    const std::string* role = entry ? entry->FindString("role") : nullptr;
    const std::optional<double> seen = entry ? entry->FindDouble("seen") : std::nullopt;  // beyond a 32-bit integer, so the reader gives it as a number
    if (!id || !role || !seen) return std::nullopt;
    reading.devices.push_back({*id, *role, static_cast<int64_t>(*seen)});
  }
  return reading;
}

}  // namespace crescent::hub_presence

#endif  // CRESCENT_HUB_PRESENCE_READ_H_
