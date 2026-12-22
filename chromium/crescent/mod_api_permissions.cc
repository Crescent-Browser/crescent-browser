// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/mod_api_permissions.h"

#include <string_view>
#include <utility>

namespace crescent {

ModCallerFacts::ModCallerFacts() = default;
ModCallerFacts::ModCallerFacts(const ModCallerFacts&) = default;
ModCallerFacts& ModCallerFacts::operator=(const ModCallerFacts&) = default;
ModCallerFacts::~ModCallerFacts() = default;

std::string_view ModApiMethodOfEvent(std::string_view event) {
  constexpr std::string_view kPrefix = "crescent.";
  if (event.substr(0, kPrefix.size()) != kPrefix) return std::string_view();
  return event.substr(kPrefix.size());
}

bool IsSuperBoostExtensionIdOf(std::string_view id, std::string_view known) { return !known.empty() && id == known; }

bool IsSuperBoostExtensionId(std::string_view id) { return IsSuperBoostExtensionIdOf(id, kSuperBoostExtensionId); }

config::ModApiCaller ClassifyCaller(const ModCallerFacts& facts) {
  config::ModApiCaller caller;
  caller.regular_profile = facts.regular_profile;
  if (!facts.has_extension) {
    caller.kind = config::ModCallerKind::kNoExtension;
    return caller;
  }
  if (facts.is_super_boost) {
    caller.kind = config::ModCallerKind::kSuperBoost;
    caller.boost_verified = facts.boost_verified;
    caller.permissions = facts.permissions;
    return caller;
  }
  if (facts.installed_by_engine) {
    caller.kind = config::ModCallerKind::kMod;
    caller.mod_is_on = facts.live_record;
    caller.manifest_ok = facts.manifest_valid;
    caller.permissions = facts.permissions;
    caller.permissions.insert(caller.permissions.end(), facts.granted.begin(), facts.granted.end());
    caller.history_hosts = facts.history_hosts;
    return caller;
  }
  caller.kind = config::ModCallerKind::kOther;
  return caller;
}

}  // namespace crescent
