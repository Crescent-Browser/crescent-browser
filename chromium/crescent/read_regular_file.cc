// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/read_regular_file.h"

#include <cstdint>

#include "base/files/file.h"
#include "base/files/file_util.h"
#include "build/build_config.h"

#if BUILDFLAG(IS_POSIX)
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "base/files/scoped_file.h"
#include "base/posix/eintr_wrapper.h"
#endif

#if BUILDFLAG(IS_WIN)
#include <windows.h>

#include "base/win/scoped_handle.h"
#endif

namespace crescent {

#if BUILDFLAG(IS_POSIX)
namespace {

// The rest of an open regular file whose size fstat gave as `size`.
ReadOutcome ReadOpened(int fd, int64_t size, size_t max_bytes, std::string* out) {
  if (static_cast<uint64_t>(size) > max_bytes) return ReadOutcome::kTooLarge;
  char buffer[16 * 1024];
  for (;;) {
    const ssize_t got = HANDLE_EINTR(read(fd, buffer, sizeof(buffer)));
    if (got < 0) return ReadOutcome::kFailed;
    if (got == 0) break;
    out->append(buffer, static_cast<size_t>(got));
    if (out->size() > max_bytes) {  // grew while it was read
      out->clear();
      return ReadOutcome::kTooLarge;
    }
  }
  return ReadOutcome::kOk;
}

}  // namespace
#endif

ReadOutcome ReadRegularFile(const base::FilePath& path, size_t max_bytes, std::string* out) {
  out->clear();
#if BUILDFLAG(IS_POSIX)
  base::ScopedFD fd(HANDLE_EINTR(open(path.value().c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC)));
  if (!fd.is_valid()) return errno == ENOENT || errno == ENOTDIR ? ReadOutcome::kAbsent : ReadOutcome::kFailed;
  base::stat_wrapper_t info;
  if (base::File::Fstat(fd.get(), &info) != 0) return ReadOutcome::kFailed;
  if (!S_ISREG(info.st_mode)) return ReadOutcome::kNotRegular;
  return ReadOpened(fd.get(), info.st_size, max_bytes, out);
#elif BUILDFLAG(IS_WIN)
  // The same answers as the POSIX path: not found is absent (the two codes ReadOwnRegularFile uses) and nothing else is. base::GetFileInfo answered "absent" to every failure,
  // an access error or a sharing violation included, so a file that could not be asked about was read as not there.
  WIN32_FILE_ATTRIBUTE_DATA data;
  if (!::GetFileAttributesExW(path.value().c_str(), GetFileExInfoStandard, &data)) {
    const DWORD error = ::GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ReadOutcome::kAbsent : ReadOutcome::kFailed;
  }
  if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return ReadOutcome::kNotRegular;
  if (data.nFileSizeHigh != 0 || data.nFileSizeLow > max_bytes) return ReadOutcome::kTooLarge;
  return base::ReadFileToStringWithMaxSize(path, out, max_bytes) ? ReadOutcome::kOk : ReadOutcome::kFailed;
#else
  return ReadOutcome::kFailed;
#endif
}

ReadOutcome ReadOwnRegularFile(const base::FilePath& path, size_t max_bytes, std::string* out) {
  out->clear();
#if BUILDFLAG(IS_POSIX)
  // O_NOFOLLOW: a link fails to open instead of leading elsewhere.
  base::ScopedFD fd(HANDLE_EINTR(open(path.value().c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)));
  if (!fd.is_valid()) return errno == ENOENT || errno == ENOTDIR ? ReadOutcome::kAbsent : ReadOutcome::kFailed;
  base::stat_wrapper_t info;
  if (base::File::Fstat(fd.get(), &info) != 0) return ReadOutcome::kFailed;
  if (!S_ISREG(info.st_mode) || info.st_nlink != 1) return ReadOutcome::kNotRegular;
  return ReadOpened(fd.get(), info.st_size, max_bytes, out);
#elif BUILDFLAG(IS_WIN)
  // The reparse point itself is opened, never what it leads to.
  base::win::ScopedHandle file(::CreateFileW(path.value().c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                             OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
  if (!file.is_valid()) {
    const DWORD error = ::GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ReadOutcome::kAbsent : ReadOutcome::kFailed;
  }
  BY_HANDLE_FILE_INFORMATION info;
  if (::GetFileType(file.Get()) != FILE_TYPE_DISK || !::GetFileInformationByHandle(file.Get(), &info)) return ReadOutcome::kFailed;
  if ((info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) || info.nNumberOfLinks != 1) return ReadOutcome::kNotRegular;
  if (info.nFileSizeHigh != 0 || info.nFileSizeLow > max_bytes) return ReadOutcome::kTooLarge;
  char buffer[16 * 1024];
  for (;;) {
    DWORD got = 0;
    if (!::ReadFile(file.Get(), buffer, sizeof(buffer), &got, nullptr)) return ReadOutcome::kFailed;
    if (got == 0) break;
    out->append(buffer, got);
    if (out->size() > max_bytes) {
      out->clear();
      return ReadOutcome::kTooLarge;
    }
  }
  return ReadOutcome::kOk;
#else
  return ReadOutcome::kFailed;
#endif
}

}  // namespace crescent
