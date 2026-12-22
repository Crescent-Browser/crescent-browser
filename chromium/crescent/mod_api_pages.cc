// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/mod_api_pages.h"

#include <utility>

#include "crescent/mod_api_gate.h"

namespace extensions {

ExtensionFunction::ResponseAction CrescentPagesListFunction::Run() {
  crescent::ModApiResult result = crescent::ModApiGate::Run(this, "pages.list", args());
  if (!result.ok) return RespondNow(Error(std::move(result.error)));
  return RespondNow(ArgumentList(std::move(result.values)));
}

ExtensionFunction::ResponseAction CrescentPagesSetSectionFunction::Run() {
  crescent::ModApiResult result = crescent::ModApiGate::Run(this, "pages.setSection", args());
  if (!result.ok) return RespondNow(Error(std::move(result.error)));
  return RespondNow(ArgumentList(std::move(result.values)));
}

}  // namespace extensions
