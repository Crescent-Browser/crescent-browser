// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/config/mod_api_gate.h"

#include <algorithm>
#include <optional>
#include <utility>

#include "native/core/config/mod_permissions.h"

namespace crescent::config {

namespace {

ModApiVerdict Refuse(ModApiRefusal refusal, std::string sentence, std::string permission = std::string()) {
  ModApiVerdict verdict;
  verdict.refusal = refusal;
  verdict.permission = std::move(permission);
  // "PERMISSION(spaces.read): ..." when a permission is missing, "NOT_AVAILABLE: ..." otherwise: the contract a page reads the code and the permission from.
  verdict.message = std::string(ModApiRefusalCode(refusal)) + (verdict.permission.empty() ? "" : "(" + verdict.permission + ")") + ": " + std::move(sentence);
  return verdict;
}

// The permission's sentence with its sites left unnamed ("%s" is where a mod's history_hosts go).
std::string SentenceOf(const CrescentPermission& permission) {
  std::string sentence(permission.sentence);
  const size_t at = sentence.find("%s");
  if (at != std::string::npos) sentence.replace(at, 2, "the sites it names");
  return sentence;
}

}  // namespace

std::string_view ModApiRefusalCode(ModApiRefusal refusal) {
  switch (refusal) {
    case ModApiRefusal::kNone: return std::string_view();
    case ModApiRefusal::kPermission: return "PERMISSION";
    case ModApiRefusal::kUnknownMethod:
    case ModApiRefusal::kNotAvailable: return "NOT_AVAILABLE";
  }
  return std::string_view();
}

ModApiVerdict CheckModApiCall(const ModApiCaller& caller, std::string_view method) {
  // Who is asking comes first: an extension that is not a mod is told how to become one, whatever it asked for.
  switch (caller.kind) {
    case ModCallerKind::kNoExtension:
      return Refuse(ModApiRefusal::kNotAvailable, "chrome.crescent can be used only from an extension");
    case ModCallerKind::kOther:
      return Refuse(ModApiRefusal::kNotAvailable, kNotAModSentence);
    case ModCallerKind::kMod:
      if (!caller.regular_profile) return Refuse(ModApiRefusal::kNotAvailable, "mods do not run in Private or Guest windows");
      if (!caller.mod_is_on) return Refuse(ModApiRefusal::kNotAvailable, "this mod is not turned on in this Profile");
      if (!caller.manifest_ok) return Refuse(ModApiRefusal::kNotAvailable, "this mod's manifest is not one Crescent reads as a mod's");
      break;
    case ModCallerKind::kSuperBoost:
      if (!caller.regular_profile) return Refuse(ModApiRefusal::kNotAvailable, "boosts do not run in Private or Guest windows");
      if (!caller.boost_verified) return Refuse(ModApiRefusal::kNotAvailable, "no boost is making this call");
      break;
  }
  const std::optional<std::string_view> needs = ModApiPermissionFor(method);
  if (!needs) return Refuse(ModApiRefusal::kUnknownMethod, "crescent." + std::string(method) + " is not part of version 1 of chrome.crescent");
  ModApiVerdict allowed;
  allowed.allowed = true;
  if (needs->empty()) return allowed;  // theme.get and theme.onChanged need nothing but a caller that may use the API
  const CrescentPermission* permission = FindCrescentPermission(*needs);
  if (permission == nullptr) return Refuse(ModApiRefusal::kUnknownMethod, "crescent." + std::string(method) + " is not part of version 1 of chrome.crescent");
  // A boost holds only what boost.toml may ask for, whatever list it was handed.
  const bool may_hold = caller.kind != ModCallerKind::kSuperBoost || permission->for_boosts;
  const bool holds = may_hold && std::find(caller.permissions.begin(), caller.permissions.end(), std::string(*needs)) != caller.permissions.end();
  if (!holds) {
    return Refuse(ModApiRefusal::kPermission,
                  (caller.kind == ModCallerKind::kSuperBoost ? "this boost does not hold \"" : "this mod does not hold \"") + std::string(*needs) + "\" (" + SentenceOf(*permission) + ")",
                  std::string(*needs));
  }
  return allowed;
}

}  // namespace crescent::config
