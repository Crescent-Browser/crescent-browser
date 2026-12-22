// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/mod_api_history.h"

#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "crescent/history_source.h"
#include "crescent/mod_api_gate.h"
#include "crescent/mod_api_history_run.h"
#include "extensions/common/extension.h"

namespace extensions {

CrescentHistoryFunction::CrescentHistoryFunction() = default;
CrescentHistoryFunction::~CrescentHistoryFunction() = default;

ExtensionFunction::ResponseAction CrescentHistoryFunction::Start(std::string_view method) {
  history_ = crescent::ModApiGate::HistoryOf(this);
  // `this` is counted: the callback keeps the function, and its history, until the answer. The caller is asked about through a pointer that the callback's own hold covers.
  crescent::RunModHistory(method, args(), base::BindRepeating(&crescent::ModApiGate::CallerOf, base::Unretained(this)), crescent::ModApiGate::HistoryLimitOf(this),
                          extension() ? extension()->id() : std::string(), history_.get(), base::BindOnce(&CrescentHistoryFunction::Answered, this, std::string(method)));
  return did_respond() ? AlreadyResponded() : RespondLater();
}

void CrescentHistoryFunction::Answered(const std::string& method, crescent::ModApiResult result) {
  if (result.ok) {
    Respond(ArgumentList(std::move(result.values)));
    return;
  }
  Respond(Error(crescent::ModApiGate::HistoryRefused(this, method, std::move(result.error))));
}

ExtensionFunction::ResponseAction CrescentHistoryVisitedFunction::Run() { return Start("history.visited"); }

ExtensionFunction::ResponseAction CrescentHistorySearchFunction::Run() { return Start("history.search"); }

}  // namespace extensions
