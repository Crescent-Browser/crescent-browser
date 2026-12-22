// Copyright 2026 Crescent Authors. MIT License.
// The gate of chrome.crescent, version 1 (v0.2 step 7, PR 15; docs/plans/v0.2/themes-boosts-mods.md, B2 "Who may call"): who may call a method or receive an event, as one
// pure function of what the browser knows about the caller. Every handler of the API asks it first, and the event router asks it for each extension before it sends an event, so
// a call and an event are judged by one rule.
//
// A call is allowed only from
//   (a) a mod: a staged copy that is on in this Profile (the mods engine installed its id and a live record exists for exactly this folder), in a regular Profile (never a Private
//       or Guest window), whose crescent key read cleanly, and that holds the fine-grained permission the method needs (mod_permissions.h, ModApiPermissionFor), or
//   (b) the SuperBoost component, on behalf of a boost the browser has identified (boost_verified), for a method the boost holds the permission for and a boost may hold
//       (CrescentPermission::for_boosts). The component without an identified boost may call nothing, not even theme.get.
// An extension that is neither, such as an unpacked extension loaded by hand from chrome://extensions, has chrome.crescent defined (Chromium's own permission feature lets it) and
// every call refused with kNotAModSentence. A method that is not in the table is refused whoever asks: nothing that is not listed is ever allowed.
//
// The refusal's text is the contract a page reads a refusal by (an extension function can only fail with text): `CODE: sentence`, and for a missing permission
// `PERMISSION(spaces.read): sentence`, the permission's name in brackets straight after the code. Codes: PERMISSION (the caller is a mod that is on, and does not hold what
// the method needs), NOT_AVAILABLE (every other refusal). A page reads it with /^([A-Z_]+)(?:\(([a-z.]+)\))?: /. The sentence is for a person and may change; the code and the
// permission do not (kModApiRefusalPattern).
//
// Pure, C++20, standard library only, no exceptions, no file I/O.
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace crescent::config {

// What kind of extension is calling, as the browser works it out (chromium/crescent/mod_api_permissions.h).
enum class ModCallerKind {
  kNoExtension,  // no extension at all (a page that is not an extension's)
  kOther,        // an extension that is not a mod and not the SuperBoost component, for example one loaded by hand
  kMod,          // an extension in a staging folder: whether it is on is `mod_is_on`
  kSuperBoost,   // the SuperBoost component, acting for one boost whose permissions are `permissions`
};

struct ModApiCaller {
  ModCallerKind kind = ModCallerKind::kNoExtension;
  // The Profile may run mods: a regular one, and the call comes from it, not from a Private or Guest window.
  bool regular_profile = true;
  // kMod: the engine installed this extension id and has a live record for exactly this folder (it is on in this Profile).
  bool mod_is_on = false;
  // kMod: the loaded manifest's crescent key was read by the portable parser without an error, and is the mod the live record is for.
  bool manifest_ok = false;
  // kSuperBoost: the browser has worked out which boost the call is made for (and `permissions` are that boost's). The component's id alone is not an identity: without a
  // boost, nothing is allowed, the methods that need no permission included.
  bool boost_verified = false;
  // The fine-grained permissions held: a mod's crescent.permissions and the history ones the person allowed (mods_state.h GrantedHistory), or the boost's own.
  std::vector<std::string> permissions;
  // kMod: the sites of its history_hosts, what chrome.crescent.history may be asked about.
  std::vector<std::string> history_hosts;
};

enum class ModApiRefusal {
  kNone,           // allowed
  kUnknownMethod,  // not a method or event of version 1
  kNotAvailable,   // the caller may not use the API here, or at all
  kPermission,     // a mod that is on and does not hold the permission
};

struct ModApiVerdict {
  bool allowed = false;
  ModApiRefusal refusal = ModApiRefusal::kNone;
  // For kPermission: the permission that was missing.
  std::string permission;
  // The refusal's whole text, "<CODE>: <sentence>" or "PERMISSION(<permission>): <sentence>"; empty when allowed.
  std::string message;
};

// The sentence an extension that is not a mod gets (the plan's words).
inline constexpr char kNotAModSentence[] = "Add this extension as a mod: put it in mods/";

// "PERMISSION" or "NOT_AVAILABLE": the code a refusal's text starts with. Empty for kNone.
std::string_view ModApiRefusalCode(ModApiRefusal refusal);

// The regular expression (ECMAScript) that reads the code and the permission from a refusal's text: group 1 is the code, group 2 the permission (absent for NOT_AVAILABLE).
inline constexpr char kModApiRefusalPattern[] = "^([A-Z_]+)(?:\\(([a-z.]+)\\))?: ";

// The one decision. `method` is the name without "crescent.": "spaces.list", "theme.onChanged".
ModApiVerdict CheckModApiCall(const ModApiCaller& caller, std::string_view method);

}  // namespace crescent::config
