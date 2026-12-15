// Copyright 2026 Crescent Authors. MIT License.
// Test-only: gives a smoke the shipped themes the browser reads from its app, from the staged source tree (crescent/defaults). A smoke that touches a
// theme's names, shades or defaults calls it first; without it the catalog is the unread one.
#pragma once

#include <utility>

#include "base/base_paths.h"
#include "base/check.h"
#include "base/files/file_path.h"
#include "base/path_service.h"
#include "crescent/theme_files.h"

namespace crescent {

inline base::FilePath ShippedDefaultsForTesting() {
  base::FilePath root;
  CHECK(base::PathService::Get(base::DIR_SRC_TEST_DATA_ROOT, &root));
  return root.AppendASCII("crescent").AppendASCII("defaults");
}

inline void LoadShippedThemesForTesting() {
  ShippedThemes themes = ReadShippedThemes(ShippedDefaultsForTesting());
  for (const config::ThemeStatus& status : themes.statuses) CHECK(status.error.empty()) << status.id << ": " << status.error;
  SetThemeCatalog(std::move(themes.catalog));
}

}  // namespace crescent
