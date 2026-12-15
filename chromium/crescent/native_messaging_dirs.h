// Copyright 2026 Crescent Authors. MIT License.
// Where Crescent looks for a native messaging host manifest (port plan PR 8).
//
// Helper apps (password managers, download managers, ...) register their
// native messaging host for the browsers they know, usually Google Chrome and
// sometimes Arc, not Crescent. After Crescent's own folders, it therefore also
// reads the folders those browsers use, in this fixed order:
//   1. <Crescent user data>/NativeMessagingHosts      (user-level hosts only)
//   2. /Library/Application Support/Chromium/NativeMessagingHosts
//   3. ~/Library/Application Support/Google/Chrome/NativeMessagingHosts (user-level)
//   4. /Library/Google/Chrome/NativeMessagingHosts
//   5. ~/Library/Application Support/Arc/User Data/NativeMessagingHosts (user-level)
// The first folder that has <host>.json wins, even if that manifest turns out
// to be invalid: a broken manifest never falls through to a later folder.
// Chromium still validates the manifest, its path and allowed_origins, and
// enterprise policy (allow_user_level_hosts, allow/block lists) still applies.
// This is a lookup order only, not a claim that any vendor's host works.
#pragma once
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/files/file_util.h"

namespace crescent {

struct NativeMessagingRoots {
  base::FilePath crescent_user;    // DIR_USER_NATIVE_MESSAGING
  base::FilePath crescent_system;  // DIR_NATIVE_MESSAGING
  base::FilePath home;             // empty: no other browsers' user folders
  base::FilePath system_root = base::FilePath("/");
};

inline std::vector<base::FilePath> NativeMessagingSearchOrder(const NativeMessagingRoots& roots,
                                                              bool allow_user_level_hosts) {
  std::vector<base::FilePath> dirs;
  const auto add = [&](const base::FilePath& dir, bool user_level) {
    if (!dir.empty() && (allow_user_level_hosts || !user_level)) dirs.push_back(dir);
  };
  const base::FilePath library_app_support =
      roots.home.empty() ? base::FilePath() : roots.home.Append("Library").Append("Application Support");
  add(roots.crescent_user, true);
  add(roots.crescent_system, false);
  add(library_app_support.empty() ? base::FilePath()
                                  : library_app_support.Append("Google").Append("Chrome").Append("NativeMessagingHosts"),
      true);
  add(roots.system_root.Append("Library").Append("Google").Append("Chrome").Append("NativeMessagingHosts"), false);
  add(library_app_support.empty() ? base::FilePath()
                                  : library_app_support.Append("Arc").Append("User Data").Append("NativeMessagingHosts"),
      true);
  return dirs;
}

// The first <host_name>.json in `dirs`, or empty. Existence alone decides, so
// an invalid manifest in an earlier folder is returned (and then rejected by
// Chromium's validation) rather than skipped.
inline base::FilePath FindNativeMessagingManifest(const std::vector<base::FilePath>& dirs,
                                                  const std::string& host_name) {
  for (const auto& dir : dirs) {
    const base::FilePath path = dir.Append(host_name + ".json");
    if (base::PathExists(path)) return path;
  }
  return base::FilePath();
}

}  // namespace crescent
