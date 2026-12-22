// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/mod_api_spaces.h"

#include <utility>

#include "crescent/mod_api_gate.h"

namespace extensions {

ExtensionFunction::ResponseAction CrescentSpacesListFunction::Run() {
  crescent::ModApiResult result = crescent::ModApiGate::Run(this, "spaces.list", args());
  if (!result.ok) return RespondNow(Error(std::move(result.error)));
  return RespondNow(ArgumentList(std::move(result.values)));
}

ExtensionFunction::ResponseAction CrescentSpacesGetActiveFunction::Run() {
  crescent::ModApiResult result = crescent::ModApiGate::Run(this, "spaces.getActive", args());
  if (!result.ok) return RespondNow(Error(std::move(result.error)));
  return RespondNow(ArgumentList(std::move(result.values)));
}

ExtensionFunction::ResponseAction CrescentSpacesSwitchFunction::Run() {
  crescent::ModApiResult result = crescent::ModApiGate::Run(this, "spaces.switch", args());
  if (!result.ok) return RespondNow(Error(std::move(result.error)));
  return RespondNow(ArgumentList(std::move(result.values)));
}

}  // namespace extensions
