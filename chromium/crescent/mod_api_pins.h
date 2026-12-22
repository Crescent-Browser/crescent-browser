// Copyright 2026 Crescent Authors. MIT License.
// chrome.crescent.pins, version 1 (v0.2 step 7, PR 16; schema: chrome/common/extensions/api/crescent_pins.json). `list()` needs `pins.read`; `add()` pins an open tab and needs
// `pins.write`. What each does is in mod_api_methods.h.
#ifndef CRESCENT_MOD_API_PINS_H_
#define CRESCENT_MOD_API_PINS_H_

#include "extensions/browser/extension_function.h"
#include "extensions/browser/extension_function_histogram_value.h"

namespace extensions {

class CrescentPinsListFunction : public ExtensionFunction {
 public:
  DECLARE_EXTENSION_FUNCTION("crescent.pins.list", CRESCENTPINS_LIST)
  CrescentPinsListFunction() = default;
  CrescentPinsListFunction(const CrescentPinsListFunction&) = delete;
  CrescentPinsListFunction& operator=(const CrescentPinsListFunction&) = delete;

 protected:
  ~CrescentPinsListFunction() override = default;
  ResponseAction Run() override;
};

class CrescentPinsAddFunction : public ExtensionFunction {
 public:
  DECLARE_EXTENSION_FUNCTION("crescent.pins.add", CRESCENTPINS_ADD)
  CrescentPinsAddFunction() = default;
  CrescentPinsAddFunction(const CrescentPinsAddFunction&) = delete;
  CrescentPinsAddFunction& operator=(const CrescentPinsAddFunction&) = delete;

 protected:
  ~CrescentPinsAddFunction() override = default;
  ResponseAction Run() override;
};

}  // namespace extensions

#endif  // CRESCENT_MOD_API_PINS_H_
