// Copyright 2026 Crescent Authors. MIT License.
// chrome.crescent.tabs, version 1 (v0.2 step 7, PR 16; schema: chrome/common/extensions/api/crescent_tabs.json, added by 0008-browser-services-and-features.patch).
// `list()` and `getSpace()` need `tabs.read` and give no address or title (chrome.tabs has those, under Chromium's own permission); `open()` needs `tabs.open` and takes an http
// or https address. What each does is in mod_api_methods.h.
#ifndef CRESCENT_MOD_API_TABS_H_
#define CRESCENT_MOD_API_TABS_H_

#include "extensions/browser/extension_function.h"
#include "extensions/browser/extension_function_histogram_value.h"

namespace extensions {

class CrescentTabsListFunction : public ExtensionFunction {
 public:
  DECLARE_EXTENSION_FUNCTION("crescent.tabs.list", CRESCENTTABS_LIST)
  CrescentTabsListFunction() = default;
  CrescentTabsListFunction(const CrescentTabsListFunction&) = delete;
  CrescentTabsListFunction& operator=(const CrescentTabsListFunction&) = delete;

 protected:
  ~CrescentTabsListFunction() override = default;
  ResponseAction Run() override;
};

class CrescentTabsGetSpaceFunction : public ExtensionFunction {
 public:
  DECLARE_EXTENSION_FUNCTION("crescent.tabs.getSpace", CRESCENTTABS_GETSPACE)
  CrescentTabsGetSpaceFunction() = default;
  CrescentTabsGetSpaceFunction(const CrescentTabsGetSpaceFunction&) = delete;
  CrescentTabsGetSpaceFunction& operator=(const CrescentTabsGetSpaceFunction&) = delete;

 protected:
  ~CrescentTabsGetSpaceFunction() override = default;
  ResponseAction Run() override;
};

class CrescentTabsOpenFunction : public ExtensionFunction {
 public:
  DECLARE_EXTENSION_FUNCTION("crescent.tabs.open", CRESCENTTABS_OPEN)
  CrescentTabsOpenFunction() = default;
  CrescentTabsOpenFunction(const CrescentTabsOpenFunction&) = delete;
  CrescentTabsOpenFunction& operator=(const CrescentTabsOpenFunction&) = delete;

 protected:
  ~CrescentTabsOpenFunction() override = default;
  ResponseAction Run() override;
};

}  // namespace extensions

#endif  // CRESCENT_MOD_API_TABS_H_
