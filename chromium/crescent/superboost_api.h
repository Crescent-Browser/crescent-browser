// Copyright 2026 Crescent Authors. MIT License.
// crescentBoosts.call, for the SuperBoost component only (v0.2 step 6, PR 10; schema: chrome/common/extensions/api/crescent_boosts.json, added by
// 0019-superboost-js.patch). The extension's worker passes what a boost's script asked, naming the boost by the world the message came from and the document by the
// browser's own id of it. The browser then decides: the document must be a regular Profile's, the boost must run in it, and the call has that boost's permissions
// and no others (chrome.crescent's gate, mod_api_gate.h).
#ifndef CRESCENT_SUPERBOOST_API_H_
#define CRESCENT_SUPERBOOST_API_H_

#include "extensions/browser/extension_function.h"
#include "extensions/browser/extension_function_histogram_value.h"

namespace extensions {

class CrescentBoostsCallFunction : public ExtensionFunction {
 public:
  DECLARE_EXTENSION_FUNCTION("crescentBoosts.call", CRESCENTBOOSTS_CALL)
  CrescentBoostsCallFunction() = default;
  CrescentBoostsCallFunction(const CrescentBoostsCallFunction&) = delete;
  CrescentBoostsCallFunction& operator=(const CrescentBoostsCallFunction&) = delete;

 protected:
  ~CrescentBoostsCallFunction() override = default;
  ResponseAction Run() override;
};

}  // namespace extensions

#endif  // CRESCENT_SUPERBOOST_API_H_
