// Copyright 2026 Crescent Authors. MIT License.
// The content scripts of the SuperBoost extension, as Chromium's extension system holds them (v0.2 step 6, PR 5): made from the plan (superboost_plan.h) the way the
// scripting and userScripts APIs make theirs (extensions/common/api/scripts_internal/script_serialization.cc), so the browser can give them straight to the extension's
// ExtensionUserScriptLoader. Kept apart from the service so that a smoke can build them, and read them back through Chromium's own pickle, without an extension system.
#ifndef CRESCENT_SUPERBOOST_SCRIPTS_H_
#define CRESCENT_SUPERBOOST_SCRIPTS_H_

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "crescent/superboost_plan.h"
#include "extensions/common/mojom/run_location.mojom-shared.h"
#include "extensions/common/user_script.h"

namespace crescent {

// Chromium's id of a script of this extension: its own prefix for the source (the scripting API's content scripts "_dc_", the userScripts API's "_du_") and the plan's id.
std::string SuperBoostCssFullId(std::string_view plan_id);
std::string SuperBoostUserFullId(std::string_view plan_id);

// The key that takes an inline stylesheet off a page again: the address Chromium reads from the stylesheet's content (extensions/renderer/user_script_injector.cc gives the
// stylesheet that address as its key; the patch for it is 0016-superboost-css.patch).
std::string SuperBoostCssKey(const std::string& url);

// The content script that gives a registered boost's CSS to a page at document start: inline stylesheets (content set, so that Chromium takes no file for it), the host
// patterns, `all_frames`, not for a private window. Null when none of the patterns is one Chromium takes (a pattern it refuses is added to `refused`).
std::unique_ptr<extensions::UserScript> BuildSuperBoostCssScript(const SuperBoostRegistration& registration, std::vector<std::string>* refused);

// The userScripts API's form of a boost's script.js: a user-script world named for the boost, or the page's own, at the boost's run_at, with `shim` (when not empty)
// and then `code` inline, so that an error in the code does not take the shim with it. Null as above.
std::unique_ptr<extensions::UserScript> BuildSuperBoostUserScript(const SuperBoostUserScript& plan, const std::string& shim, const std::string& code,
                                                                  std::vector<std::string>* refused);

// Chromium's run location for a boost's `run_at`.
extensions::mojom::RunLocation SuperBoostRunLocation(config::BoostRunAt run_at);

// The addresses the two inline scripts are given, which only name them.
std::string SuperBoostScriptUrl(const std::string& script_id, bool shim, const std::string& text);

}  // namespace crescent

#endif  // CRESCENT_SUPERBOOST_SCRIPTS_H_
