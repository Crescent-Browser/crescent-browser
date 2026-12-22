// Copyright 2026 Crescent Authors. MIT License.
// What Chromium knows about the caller of chrome.crescent, as plain facts, and what kind of caller they make (v0.2 step 7, PR 15; docs/plans/v0.2/themes-boosts-mods.md, B2
// "Who may call"). Pure, with no Chromium type: the adapter that reads the facts from an extension and a Profile is mod_api_caller.h, and the decision made from the kind is the
// core's (native/core/config/mod_api_gate.h). So the smoke can say, for every kind of caller, what the gate answers.
#ifndef CRESCENT_MOD_API_PERMISSIONS_H_
#define CRESCENT_MOD_API_PERMISSIONS_H_

#include <string>
#include <string_view>
#include <vector>

#include <native/core/config/mod_api_gate.h>

namespace crescent {

// The extension id of the SuperBoost component (v0.2 rows 5 and 10, which are not in this tree yet). Empty means there is no such component: no caller is it. When row 5 makes the
// component's key, this is the one line that changes, together with the allowlist of the component entry of `crescent` in _permission_features.json (0008 patch).
inline constexpr char kSuperBoostExtensionId[] = "";

// The events of version 1, by the name Chromium dispatches them under (the schemas' names, crescent_theme.json and crescent_spaces.json).
inline constexpr char kModApiThemeChangedEvent[] = "crescent.theme.onChanged";
inline constexpr char kModApiSpacesChangedEvent[] = "crescent.spaces.onChanged";
inline constexpr char kModApiSpacesActiveChangedEvent[] = "crescent.spaces.onActiveChanged";
// crescent_pages.json.
inline constexpr char kModApiPagesShownEvent[] = "crescent.pages.onShown";
// crescent_widgets.json.
inline constexpr char kModApiWidgetClickedEvent[] = "crescent.widgets.onClicked";

// "spaces.onChanged" for "crescent.spaces.onChanged": the name the gate and the permission table use. An empty view when `event` is not under "crescent.".
std::string_view ModApiMethodOfEvent(std::string_view event);

// Whether `id` is the id of the SuperBoost component, `known` (an empty `known`: there is none, and nothing is it). Takes the id as an argument so that the check is not a
// constant while kSuperBoostExtensionId is empty (the strict build refuses code that is never reached).
bool IsSuperBoostExtensionIdOf(std::string_view id, std::string_view known);
// Whether `id` is the SuperBoost component's (kSuperBoostExtensionId).
bool IsSuperBoostExtensionId(std::string_view id);

// The facts. `has_extension` is false for a page that is not an extension's.
struct ModCallerFacts {
  ModCallerFacts();
  ModCallerFacts(const ModCallerFacts&);
  ModCallerFacts& operator=(const ModCallerFacts&);
  ~ModCallerFacts();

  bool has_extension = false;
  // The component with kSuperBoostExtensionId (its location is the component's, and its id is that one).
  bool is_super_boost = false;
  // The call is made for a boost the browser has identified (ModApiGate::BoostPermissionsFor). The component alone is not one: without it nothing is allowed.
  bool boost_verified = false;
  // The mods engine installed this extension id (kModsInstalledPref): it is a mod's.
  bool installed_by_engine = false;
  // The engine has a live record for exactly this extension, this folder and this content (the mod is on).
  bool live_record = false;
  // The Profile may run mods (regular): not a Private or Guest one.
  bool regular_profile = true;
  // The loaded manifest's `crescent` key was read by the portable parser's staged-copy rules without an error (mod_manifest_handler.h).
  bool manifest_valid = false;
  // A mod's crescent.permissions, or a boost's own.
  std::vector<std::string> permissions;
};

// The kind of caller the facts make. Order: no extension; the SuperBoost component; an extension the engine installed (a mod: on only when it has a live record); any other
// extension (one loaded by hand). An extension that is none of these has no `permissions`, however its manifest reads.
config::ModApiCaller ClassifyCaller(const ModCallerFacts& facts);

}  // namespace crescent

#endif  // CRESCENT_MOD_API_PERMISSIONS_H_
