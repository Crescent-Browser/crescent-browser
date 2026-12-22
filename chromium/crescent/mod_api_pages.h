// Copyright 2026 Crescent Authors. MIT License.
// chrome.crescent.pages, version 1 (v0.2 step 7, row 20; schema: chrome/common/extensions/api/crescent_pages.json, added by 0008-browser-services-and-features.patch).
// `list()` gives the pages that have a section of the calling mod and `setSection()` fills one of those; `onShown` is sent by mod_api_events.h. All need `pages`.
#ifndef CRESCENT_MOD_API_PAGES_H_
#define CRESCENT_MOD_API_PAGES_H_

#include "extensions/browser/extension_function.h"
#include "extensions/browser/extension_function_histogram_value.h"

namespace extensions {

class CrescentPagesListFunction : public ExtensionFunction {
 public:
  DECLARE_EXTENSION_FUNCTION("crescent.pages.list", CRESCENTPAGES_LIST)
  CrescentPagesListFunction() = default;
  CrescentPagesListFunction(const CrescentPagesListFunction&) = delete;
  CrescentPagesListFunction& operator=(const CrescentPagesListFunction&) = delete;

 protected:
  ~CrescentPagesListFunction() override = default;
  ResponseAction Run() override;
};

class CrescentPagesSetSectionFunction : public ExtensionFunction {
 public:
  DECLARE_EXTENSION_FUNCTION("crescent.pages.setSection", CRESCENTPAGES_SETSECTION)
  CrescentPagesSetSectionFunction() = default;
  CrescentPagesSetSectionFunction(const CrescentPagesSetSectionFunction&) = delete;
  CrescentPagesSetSectionFunction& operator=(const CrescentPagesSetSectionFunction&) = delete;

 protected:
  ~CrescentPagesSetSectionFunction() override = default;
  ResponseAction Run() override;
};

}  // namespace extensions

#endif  // CRESCENT_MOD_API_PAGES_H_
