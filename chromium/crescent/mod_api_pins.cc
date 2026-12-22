// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/mod_api_pins.h"

#include <utility>

#include "crescent/mod_api_gate.h"

namespace extensions {

ExtensionFunction::ResponseAction CrescentPinsListFunction::Run() {
  crescent::ModApiResult result = crescent::ModApiGate::Run(this, "pins.list", args());
  if (!result.ok) return RespondNow(Error(std::move(result.error)));
  return RespondNow(ArgumentList(std::move(result.values)));
}

ExtensionFunction::ResponseAction CrescentPinsAddFunction::Run() {
  crescent::ModApiResult result = crescent::ModApiGate::Run(this, "pins.add", args());
  if (!result.ok) return RespondNow(Error(std::move(result.error)));
  return RespondNow(ArgumentList(std::move(result.values)));
}

}  // namespace extensions
