// Copyright 2026 Crescent Authors. MIT License.
// Where every handler of chrome.crescent starts (v0.2 step 7, PR 15; docs/plans/v0.2/themes-boosts-mods.md, B2 "Who may call"). Check() reads who is calling (an extension, a
// Profile and the mods engine: mod_api_caller.h) and asks the core's gate (native/core/config/mod_api_gate.h), so a call is judged by one rule that the ctest and the smoke
// both hold. Run() is the whole of a method for a handler: the gate first, then the method (mod_api_methods.h) over the browser's own answers (mod_api_backend.h).
//
// chrome.crescent is DEFINED for every unpacked extension (Chromium's own permission feature lets it, _permission_features.json), so a page loaded by hand can see the API and
// is told, by every call, to add itself as a mod. Nothing a refused call asks is read.
#ifndef CRESCENT_MOD_API_GATE_H_
#define CRESCENT_MOD_API_GATE_H_

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/values.h"
#include "crescent/mod_api_methods.h"
#include <native/core/config/mod_api_gate.h>
#include <native/core/config/mod_api_refusals.h>

// ExtensionFunction is in the global namespace (extensions/browser/extension_function.h), not in extensions::.
class ExtensionFunction;
class Profile;
namespace content {
class WebContents;
}

namespace crescent {

class HistorySource;

class ModApiGate {
 public:
  ModApiGate() = delete;

  // Who `function` is called by, as the gate sees it.
  static config::ModApiCaller CallerOf(const ::ExtensionFunction* function);
  // The gate's answer for `method` ("spaces.list": no "crescent."), from the caller of `function`.
  static config::ModApiVerdict Check(const ::ExtensionFunction* function, std::string_view method);
  // The gate, and then the method with `args`, the arguments of `function` (the handler passes its own: ExtensionFunction::args() is protected). Never reaches the browser's
  // answers when the gate says no. A refusal of a call from a mod, and a failure of one the gate allowed, is also kept in the Profile's log (RecentRefusals).
  static ModApiResult Run(::ExtensionFunction* function, std::string_view method, const base::ListValue& args);

  // The last refusals of the mod `extension_id` in `profile` (config::kModRefusalsPerMod of them, the oldest first): the refusals of the gate and the failures of a call the gate
  // allowed. The log is the Profile's (the mods service owns it): another Profile's mod of the same id has its own, and it goes with the Profile. The writer of `mods[]` in
  // config-status.json (row 14) reads them.
  static std::vector<config::ModRefusalRecord> RecentRefusals(Profile* profile, const std::string& extension_id);

  // The same for a call the SuperBoost component makes for a boost (crescent/superboost_api.h, the only caller): `permissions` are those of the boost the browser has
  // identified for the call, none when it identified none, and `page` is the page the boost's script runs in, whose look and window the answers are of. A caller that is
  // not the component is refused. Run() alone never identifies a boost, so the component calling chrome.crescent itself is refused (not even theme.get is allowed).
  static ModApiResult RunForBoost(::ExtensionFunction* function, std::optional<std::vector<std::string>> permissions, content::WebContents* page, std::string_view method,
                                  const base::ListValue& args);
  // ---- chrome.crescent.history (row 23) ----
  // The history of the Profile the call is in (null for one that is not regular), and the count of its mods' questions about it (null where there is no service).
  static std::unique_ptr<HistorySource> HistoryOf(const ::ExtensionFunction* function);
  static config::ModActionLimit* HistoryLimitOf(const ::ExtensionFunction* function);
  // What a call that was refused or failed is told, and the refusal kept. A mod that declares the history permission it lacks has the person asked for it, in Crescent's
  // window, once per start of the browser and turn-on of the mod, and is told so.
  static std::string HistoryRefused(::ExtensionFunction* function, std::string_view method, std::string error);

};

}  // namespace crescent

#endif  // CRESCENT_MOD_API_GATE_H_
