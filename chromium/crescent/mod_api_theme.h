// Copyright 2026 Crescent Authors. MIT License.
// chrome.crescent.theme, version 1 (v0.2 step 7, PR 15; schema: chrome/common/extensions/api/crescent_theme.json, added by 0008-browser-services-and-features.patch).
// `get()` gives the look Crescent's own pages draw with, as {version, scheme, variables}; `onChanged` says when it changed (mod_api_events.h). Both need no permission, but a
// caller still has to be a mod that is on (mod_api_gate.h).
#ifndef CRESCENT_MOD_API_THEME_H_
#define CRESCENT_MOD_API_THEME_H_

#include "extensions/browser/extension_function.h"
#include "extensions/browser/extension_function_histogram_value.h"

namespace extensions {

class CrescentThemeGetFunction : public ExtensionFunction {
 public:
  DECLARE_EXTENSION_FUNCTION("crescent.theme.get", CRESCENTTHEME_GET)
  CrescentThemeGetFunction() = default;
  CrescentThemeGetFunction(const CrescentThemeGetFunction&) = delete;
  CrescentThemeGetFunction& operator=(const CrescentThemeGetFunction&) = delete;

 protected:
  ~CrescentThemeGetFunction() override = default;
  ResponseAction Run() override;
};

}  // namespace extensions

#endif  // CRESCENT_MOD_API_THEME_H_
