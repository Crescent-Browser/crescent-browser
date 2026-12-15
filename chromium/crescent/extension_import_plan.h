// Copyright 2026 Crescent Authors. MIT License.
#pragma once

#include <string>
#include <vector>

#include "base/values.h"

namespace crescent {

enum class ExtensionRestoreAction { kStoreReinstall, kReview, kUnavailable };

struct ExtensionRestoreEntry {
  std::string profile_id;
  std::string extension_id;
  std::string name;
  std::string version;
  ExtensionRestoreAction action = ExtensionRestoreAction::kReview;
  bool enable_after_install = false;
  // Manifest V2. Crescent keeps MV2 extensions running, but the Chrome Web
  // Store no longer offers many MV2 packages: the installer must report such an
  // entry as unavailable (not as a failure) when the Store has no package.
  bool manifest_v2 = false;
  std::string reason;
};

struct ExtensionRestorePlan {
  std::vector<ExtensionRestoreEntry> entries;
  std::string error;
};

// Inventory only: no extension installation, filesystem access or Profile
// mutation. preferences must be a selected, consistent source snapshot that
// contains extensions.settings (possibly from Secure Preferences). The caller
// binds it to the new Crescent Profile identity. Runtime state, permissions,
// source paths, protected-pref hashes and extension secrets are never copied.
// The installer must keep candidates disabled during validation and enable only
// after current package, permission and policy checks permit it.
// Source-disabled extensions must remain disabled throughout the import.
ExtensionRestorePlan PlanArcExtensions(const std::string& profile_id,
                                       int source_chromium_major,
                                       const base::DictValue& preferences);

}  // namespace crescent
