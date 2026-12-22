// Copyright 2026 Crescent Authors. MIT License.
// chrome.crescent.folders, version 1 (v0.2 step 7, PR 16; schema: chrome/common/extensions/api/crescent_folders.json). `list()` needs `folders.read`.
#ifndef CRESCENT_MOD_API_FOLDERS_H_
#define CRESCENT_MOD_API_FOLDERS_H_

#include "extensions/browser/extension_function.h"
#include "extensions/browser/extension_function_histogram_value.h"

namespace extensions {

class CrescentFoldersListFunction : public ExtensionFunction {
 public:
  DECLARE_EXTENSION_FUNCTION("crescent.folders.list", CRESCENTFOLDERS_LIST)
  CrescentFoldersListFunction() = default;
  CrescentFoldersListFunction(const CrescentFoldersListFunction&) = delete;
  CrescentFoldersListFunction& operator=(const CrescentFoldersListFunction&) = delete;

 protected:
  ~CrescentFoldersListFunction() override = default;
  ResponseAction Run() override;
};

}  // namespace extensions

#endif  // CRESCENT_MOD_API_FOLDERS_H_
