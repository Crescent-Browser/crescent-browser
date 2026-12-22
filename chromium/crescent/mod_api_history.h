// Copyright 2026 Crescent Authors. MIT License.
// chrome.crescent.history, version 1 (v0.2 step 7, row 23; schema: chrome/common/extensions/api/crescent_history.json, added by 0020-mod-history.patch).
// `visited()` and `search()` answer from this Profile's history for the sites in the mod's history_hosts (mod_api_history_run.h). Both permissions are optional only: the
// first call of a mod that declares one and was not allowed yet is refused, and Crescent asks the person in its window (mod_history_prompt.h), once per start of the browser
// and turn-on of the mod.
#ifndef CRESCENT_MOD_API_HISTORY_H_
#define CRESCENT_MOD_API_HISTORY_H_

#include <memory>
#include <string>
#include <string_view>

#include "extensions/browser/extension_function.h"
#include "extensions/browser/extension_function_histogram_value.h"

namespace crescent {
class HistorySource;
struct ModApiResult;
}  // namespace crescent

namespace extensions {

class CrescentHistoryFunction : public ExtensionFunction {
 public:
  CrescentHistoryFunction();
  CrescentHistoryFunction(const CrescentHistoryFunction&) = delete;
  CrescentHistoryFunction& operator=(const CrescentHistoryFunction&) = delete;

 protected:
  ~CrescentHistoryFunction() override;
  // "history.visited" or "history.search".
  ResponseAction Start(std::string_view method);

 private:
  void Answered(const std::string& method, crescent::ModApiResult result);

  std::unique_ptr<crescent::HistorySource> history_;  // the Profile's, for as long as the call is out
};

class CrescentHistoryVisitedFunction : public CrescentHistoryFunction {
 public:
  DECLARE_EXTENSION_FUNCTION("crescent.history.visited", CRESCENTHISTORY_VISITED)
  CrescentHistoryVisitedFunction() = default;

 protected:
  ~CrescentHistoryVisitedFunction() override = default;
  ResponseAction Run() override;
};

class CrescentHistorySearchFunction : public CrescentHistoryFunction {
 public:
  DECLARE_EXTENSION_FUNCTION("crescent.history.search", CRESCENTHISTORY_SEARCH)
  CrescentHistorySearchFunction() = default;

 protected:
  ~CrescentHistorySearchFunction() override = default;
  ResponseAction Run() override;
};

}  // namespace extensions

#endif  // CRESCENT_MOD_API_HISTORY_H_
