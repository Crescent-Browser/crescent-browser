// Copyright 2026 Crescent Authors. MIT License.
// chrome.crescent.spaces, version 1 (v0.2 step 7, PR 15; schema: chrome/common/extensions/api/crescent_spaces.json, added by 0008-browser-services-and-features.patch).
// `list()` and `getActive()` read the Profile's Spaces and a window's active Space; `onChanged` and `onActiveChanged` are sent by mod_api_events.h. Those need `spaces.read`; `switch()` needs
// `spaces.switch`.
#ifndef CRESCENT_MOD_API_SPACES_H_
#define CRESCENT_MOD_API_SPACES_H_

#include "extensions/browser/extension_function.h"
#include "extensions/browser/extension_function_histogram_value.h"

namespace extensions {

class CrescentSpacesListFunction : public ExtensionFunction {
 public:
  DECLARE_EXTENSION_FUNCTION("crescent.spaces.list", CRESCENTSPACES_LIST)
  CrescentSpacesListFunction() = default;
  CrescentSpacesListFunction(const CrescentSpacesListFunction&) = delete;
  CrescentSpacesListFunction& operator=(const CrescentSpacesListFunction&) = delete;

 protected:
  ~CrescentSpacesListFunction() override = default;
  ResponseAction Run() override;
};

class CrescentSpacesGetActiveFunction : public ExtensionFunction {
 public:
  DECLARE_EXTENSION_FUNCTION("crescent.spaces.getActive", CRESCENTSPACES_GETACTIVE)
  CrescentSpacesGetActiveFunction() = default;
  CrescentSpacesGetActiveFunction(const CrescentSpacesGetActiveFunction&) = delete;
  CrescentSpacesGetActiveFunction& operator=(const CrescentSpacesGetActiveFunction&) = delete;

 protected:
  ~CrescentSpacesGetActiveFunction() override = default;
  ResponseAction Run() override;
};

class CrescentSpacesSwitchFunction : public ExtensionFunction {
 public:
  DECLARE_EXTENSION_FUNCTION("crescent.spaces.switch", CRESCENTSPACES_SWITCH)
  CrescentSpacesSwitchFunction() = default;
  CrescentSpacesSwitchFunction(const CrescentSpacesSwitchFunction&) = delete;
  CrescentSpacesSwitchFunction& operator=(const CrescentSpacesSwitchFunction&) = delete;

 protected:
  ~CrescentSpacesSwitchFunction() override = default;
  ResponseAction Run() override;
};

}  // namespace extensions

#endif  // CRESCENT_MOD_API_SPACES_H_
