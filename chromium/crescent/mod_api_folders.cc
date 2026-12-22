// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/mod_api_folders.h"

#include <utility>

#include "crescent/mod_api_gate.h"

namespace extensions {

ExtensionFunction::ResponseAction CrescentFoldersListFunction::Run() {
  crescent::ModApiResult result = crescent::ModApiGate::Run(this, "folders.list", args());
  if (!result.ok) return RespondNow(Error(std::move(result.error)));
  return RespondNow(ArgumentList(std::move(result.values)));
}

}  // namespace extensions
