// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/mod_api_tabs.h"

#include <utility>

#include "crescent/mod_api_gate.h"

namespace extensions {

ExtensionFunction::ResponseAction CrescentTabsListFunction::Run() {
  crescent::ModApiResult result = crescent::ModApiGate::Run(this, "tabs.list", args());
  if (!result.ok) return RespondNow(Error(std::move(result.error)));
  return RespondNow(ArgumentList(std::move(result.values)));
}

ExtensionFunction::ResponseAction CrescentTabsGetSpaceFunction::Run() {
  crescent::ModApiResult result = crescent::ModApiGate::Run(this, "tabs.getSpace", args());
  if (!result.ok) return RespondNow(Error(std::move(result.error)));
  return RespondNow(ArgumentList(std::move(result.values)));
}

ExtensionFunction::ResponseAction CrescentTabsOpenFunction::Run() {
  crescent::ModApiResult result = crescent::ModApiGate::Run(this, "tabs.open", args());
  if (!result.ok) return RespondNow(Error(std::move(result.error)));
  return RespondNow(ArgumentList(std::move(result.values)));
}

}  // namespace extensions
