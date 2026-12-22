// Copyright 2026 Crescent Authors. MIT License.
// Test-only: links and locked folders on every system. Windows lets few users make symbolic links (a right, or Developer Mode), so a smoke asks first and
// skips its checks of a linked file where this user is refused, saying which. A link to a folder has a stand-in every Windows user may make, a junction, so
// those checks always run. Windows has no modes either: its access rules stand in for the chmod of a smoke that needs a write to fail.
#pragma once

#include <stdint.h>

#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "base/check.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/no_destructor.h"
#include "build/build_config.h"

#if BUILDFLAG(IS_WIN)
#include <windows.h>

#include <winioctl.h>

#include "base/test/test_file_util.h"
#include "base/win/access_token.h"
#include "base/win/scoped_handle.h"
#include "base/win/security_descriptor.h"
#endif

namespace crescent {

// base::CreateSymbolicLink, which base has only on POSIX. Windows must be told that a link leads to a folder: it sees that for a target that exists, and
// `folder` says it for one that does not yet.
inline bool MakeSymbolicLinkForTesting(const base::FilePath& target, const base::FilePath& link, bool folder = false) {
#if BUILDFLAG(IS_WIN)
  const base::FilePath to = target.NormalizePathSeparators();
  const base::FilePath resolved = to.IsAbsolute() ? to : link.DirName().Append(to);
  const DWORD kind = folder || base::DirectoryExists(resolved) ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0;
  return ::CreateSymbolicLinkW(link.value().c_str(), to.value().c_str(), kind | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) != 0;
#else
  return base::CreateSymbolicLink(target, link);
#endif
}

// A link to a folder: a symbolic link, or on Windows, where that is refused, a junction. `target` is absolute; it need not exist.
inline bool MakeFolderLinkForTesting(const base::FilePath& target, const base::FilePath& link) {
  if (MakeSymbolicLinkForTesting(target, link, /*folder=*/true)) return true;
#if BUILDFLAG(IS_WIN)
  if (!::CreateDirectoryW(link.value().c_str(), nullptr)) return false;
  const std::wstring to = L"\\??\\" + target.NormalizePathSeparators().value();
  const uint16_t bytes = static_cast<uint16_t>(to.size() * sizeof(wchar_t));
  // REPARSE_DATA_BUFFER (ntifs.h) for a mount point, in USHORTs: the tag, the length of what follows the first 8 bytes, a reserved one, where the two names
  // are and how long, then the names, each ended by a null. The second, shown name is empty.
  std::vector<uint16_t> data = {static_cast<uint16_t>(IO_REPARSE_TAG_MOUNT_POINT & 0xffff), static_cast<uint16_t>(IO_REPARSE_TAG_MOUNT_POINT >> 16),
                                static_cast<uint16_t>(bytes + 12), 0, 0, bytes, static_cast<uint16_t>(bytes + 2), 0};
  data.insert(data.end(), to.begin(), to.end());
  data.insert(data.end(), {0, 0});
  base::win::ScopedHandle folder(::CreateFileW(link.value().c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                               FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
  DWORD returned = 0;
  return folder.is_valid() && ::DeviceIoControl(folder.Get(), FSCTL_SET_REPARSE_POINT, data.data(), static_cast<DWORD>(data.size() * sizeof(uint16_t)), nullptr, 0,
                                                &returned, nullptr) != 0;
#else
  return false;
#endif
}

#if BUILDFLAG(IS_WIN)
// Where a link or a junction leads, as Windows stores it, whether or not anything is there: for comparing only. Empty when it cannot be read.
inline std::string LinkTargetForTesting(const base::FilePath& link) {
  base::win::ScopedHandle handle(::CreateFileW(link.value().c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                               OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
  std::string data(MAXIMUM_REPARSE_DATA_BUFFER_SIZE, '\0');
  DWORD size = 0;
  if (!handle.is_valid() || !::DeviceIoControl(handle.Get(), FSCTL_GET_REPARSE_POINT, nullptr, 0, data.data(), static_cast<DWORD>(data.size()), &size, nullptr)) {
    return std::string();
  }
  data.resize(size);
  return data;
}
#endif

// chmod as the smokes use it. On Windows a mode without the owner's write bit locks: in a folder nothing can be made or removed (what is in it can still be
// written to, as under 0500), and a file cannot be written to; mode 0 forbids reading too; a mode with the write bit unlocks. Unlock in the reverse order.
// static: its record of what is locked belongs to the one smoke that includes this (the component build refuses a shared one in a header).
static inline bool SetModeForTesting(const base::FilePath& path, int mode) {
#if BUILDFLAG(IS_WIN)
  static base::NoDestructor<std::map<base::FilePath, std::vector<std::unique_ptr<base::FilePermissionRestorer>>>> locked;
  locked->erase(path);
  if (mode & 0200) return true;
  std::vector<std::unique_ptr<base::FilePermissionRestorer>>& restore = (*locked)[path];
  const auto deny = [&restore](const base::FilePath& what, DWORD access) {
    restore.push_back(std::make_unique<base::FilePermissionRestorer>(what));
    auto rules = base::win::SecurityDescriptor::FromFile(what, DACL_SECURITY_INFORMATION);
    auto token = base::win::AccessToken::FromCurrentProcess();
    return rules && token && rules->SetDaclEntry(token->User(), base::win::SecurityAccessMode::kDeny, access, /*inheritance=*/0) &&
           rules->WriteToFile(what, DACL_SECURITY_INFORMATION);
  };
  if (!base::DirectoryExists(path)) return deny(path, FILE_WRITE_DATA | FILE_APPEND_DATA | (mode ? 0 : FILE_READ_DATA));
  // Removing an entry takes the right on the folder or on the entry itself, so both are denied.
  base::FileEnumerator entries(path, /*recursive=*/false, base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES);
  for (base::FilePath entry = entries.Next(); !entry.empty(); entry = entries.Next()) {
    if (!deny(entry, DELETE)) return false;
  }
  return deny(path, FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY | FILE_DELETE_CHILD | (mode ? 0 : FILE_LIST_DIRECTORY));
#else
  return base::SetPosixFilePermissions(path, mode);
#endif
}

// False only where Windows refuses this user symbolic links; `skipped` is then printed, so a run shows what it did not check.
inline bool SymbolicLinksAllowedForTesting(const char* skipped) {
#if BUILDFLAG(IS_WIN)
  static const bool allowed = [] {
    base::ScopedTempDir dir;
    CHECK(dir.CreateUniqueTempDir());
    return MakeSymbolicLinkForTesting(base::FilePath(L"nowhere"), dir.GetPath().Append(L"link")) || ::GetLastError() != ERROR_PRIVILEGE_NOT_HELD;
  }();
  if (!allowed) std::cout << "SKIPPED (this user may not make symbolic links): " << skipped << std::endl;
  return allowed;
#else
  return true;
#endif
}

}  // namespace crescent
