// Copyright 2026 Crescent Authors. MIT License.
// Native messaging manifest lookup order (crescent/native_messaging_dirs.h)
// on synthetic folders: no real browser's folders are read.
#include <iostream>

#include "base/check.h"
#include "base/check_op.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "crescent/native_messaging_dirs.h"

namespace {

void Write(const base::FilePath& dir, const char* contents) {
  CHECK(base::CreateDirectory(dir));
  CHECK(base::WriteFile(dir.Append("com.example.echo.json"), contents));
}

}  // namespace

int main() {
  base::ScopedTempDir temp;
  CHECK(temp.CreateUniqueTempDir());
  const base::FilePath root = temp.GetPath();
  crescent::NativeMessagingRoots roots;
  roots.crescent_user = root.Append("crescent-user");
  roots.crescent_system = root.Append("system/Library/Application Support/Chromium/NativeMessagingHosts");
  roots.home = root.Append("home");
  roots.system_root = root.Append("system");
  const auto order = crescent::NativeMessagingSearchOrder(roots, true);
  CHECK_EQ(order.size(), 5u);
  const auto system_only = crescent::NativeMessagingSearchOrder(roots, false);
  CHECK_EQ(system_only.size(), 2u);
  const base::FilePath chrome_user = roots.home.Append("Library/Application Support/Google/Chrome/NativeMessagingHosts");
  const base::FilePath chrome_system = roots.system_root.Append("Library/Google/Chrome/NativeMessagingHosts");
  const base::FilePath arc_user = roots.home.Append("Library/Application Support/Arc/User Data/NativeMessagingHosts");
  CHECK(order[2] == chrome_user && order[3] == chrome_system && order[4] == arc_user);
  const std::string host = "com.example.echo";
  const auto find = [&](bool user) {
    return crescent::FindNativeMessagingManifest(crescent::NativeMessagingSearchOrder(roots, user), host);
  };

  // Nothing registered.
  CHECK(find(true).empty());
  // Registered only for Arc, then also for Chrome: Chrome's comes first.
  Write(arc_user, "{}");
  CHECK(find(true).DirName() == arc_user);
  Write(chrome_user, "{}");
  CHECK(find(true).DirName() == chrome_user);
  // User-level hosts disallowed by policy: other browsers' user folders too.
  CHECK(find(false).empty());
  Write(chrome_system, "{}");
  CHECK(find(false).DirName() == chrome_system);
  // Crescent's own registrations always win.
  Write(roots.crescent_system, "not json");
  CHECK(find(true).DirName() == roots.crescent_system);
  // An invalid manifest earlier in the order is returned, not skipped.
  CHECK(find(false).DirName() == roots.crescent_system);
  Write(roots.crescent_user, "{}");
  CHECK(find(true).DirName() == roots.crescent_user);
  CHECK(find(false).DirName() == roots.crescent_system);
  // Without a home folder, only Crescent's and the system folders.
  roots.home = base::FilePath();
  CHECK_EQ(crescent::NativeMessagingSearchOrder(roots, true).size(), 3u);
  std::cout << "NATIVE_MESSAGING_LOOKUP_ORDER_PASS\n";
  return 0;
}
