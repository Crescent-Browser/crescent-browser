// Copyright 2026 Crescent Authors. MIT License.
// chrome.crescent.widgets, version 1 (v0.2 step 7, row 18; schema: chrome/common/extensions/api/crescent_widgets.json, added by 0018-mod-widgets.patch). The work is
// mod_api_methods.cc's, behind the gate.
#ifndef CRESCENT_MOD_API_WIDGETS_H_
#define CRESCENT_MOD_API_WIDGETS_H_

#include "extensions/browser/extension_function.h"
#include "extensions/browser/extension_function_histogram_value.h"

namespace extensions {

class CrescentWidgetsSetFunction : public ExtensionFunction {
 public:
  DECLARE_EXTENSION_FUNCTION("crescent.widgets.set", CRESCENTWIDGETS_SET)
  CrescentWidgetsSetFunction() = default;
  CrescentWidgetsSetFunction(const CrescentWidgetsSetFunction&) = delete;
  CrescentWidgetsSetFunction& operator=(const CrescentWidgetsSetFunction&) = delete;

 protected:
  ~CrescentWidgetsSetFunction() override = default;
  ResponseAction Run() override;
};

}  // namespace extensions

#endif  // CRESCENT_MOD_API_WIDGETS_H_
