// Copyright 2026 Crescent Authors. MIT License.
#pragma once
#include <string>
#include <set>
#include "base/feature_list.h"
#include "base/values.h"
#include "base/types/expected.h"

namespace crescent {
BASE_DECLARE_FEATURE(kBrowserImportPreview);
inline constexpr char kImportedLibraryPref[] = "crescent.imported_library";
inline constexpr size_t kImportMaxNodes = 100000;
// The whole captured snapshot travels to the sandboxed parser as one mojo
// string; this keeps it well under mojo's 256 MB message limit (encoded
// session files grow by a third).
inline constexpr size_t kImportSnapshotTransportLimit = 128u * 1024 * 1024;
inline constexpr size_t kImportMaxDepth = 64;
// On a library's Space record: its look is of the version this says (BuildImportedOrganization brings it up): from an older export, or made from an Arc
// Space, which writes every value out as version 1 did.
inline constexpr char kImportOldDefaultsKey[] = "old_theme_defaults";
struct BrowserImportResult {
  base::DictValue document;
  std::string error;
};
// Pure, bounded conversion of an already sandbox-decoded snapshot. The caller
// supplies the source-instance token; source paths never become destination IDs.
// Invalid entities are counted and retained as issues, never executed.
BrowserImportResult NormalizeBrowserImport(const base::DictValue& snapshot,
                                           const std::string& instance);
// Production caller: the dedicated utility service, on its main sequence.
base::expected<base::Value,std::string> DecodeBrowserImportSnapshotBytes(std::string_view bytes);
bool IsValidImportedLibrary(const base::DictValue& library);
bool QuarantineImportedExtension(const base::DictValue& library,
                                 const std::string& id);
// Clear stale import quarantine only for packages already in the native target
// registry. This changes the receipt, never the package's enabled state.
size_t ReconcileImportedExtensions(base::DictValue& library,
                                  const std::set<std::string>& installed_ids);
bool ArmImportedExtensionInstall(base::DictValue& library,const std::string& id);
std::string ImportUUID(const std::string& key);
}  // namespace crescent
