// Copyright 2026 Crescent Authors. MIT License.
// Saving a file to a path the person chose (a Save panel's answer: a capture,
// a data or bookmarks export, the Recovery Kit). base::ImportantFileWriter is
// for files inside the Profile folder: every write through it registers the
// destination's folder with ImportantFileWriterCleaner, which on Windows
// deletes old "*.tmp" files there at the next start, so saving into a project
// folder could delete an unrelated "draft.tmp". These writes never touch that
// registry. The temporary file is this save's own: it is created in the
// destination folder (so the rename stays on one volume) by
// base::CreateAndOpenTemporaryFileInDir, which creates it exclusively and
// returns the open handle; every write, the permission change and the flush go
// through that one handle, never through its name again (in a folder other
// people can write to, a name can be pointed at a different file between
// creating the file and opening it by name). It is deleted on any failure.
//
// Publishing the file (base::ReplaceFile, retried on Windows while a scanner
// holds it) and removing it after a failure do use its name. That gives nobody
// more than they already have: only someone who can write to the destination
// folder could swap that name, and they could equally replace or delete the
// saved file itself once it is in place. On Windows base::ReplaceFile uses the
// system's ReplaceFile, which keeps an existing destination's access controls
// (except where a network share refuses them), so saving over a restricted
// file does not widen who can read it.
// Header only; tested in sidebar_policy_smoke (USER_FILE_SAVE_PASS).
#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

#include "build/build_config.h"
#include "base/containers/span.h"
#include "base/files/file.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/threading/platform_thread.h"
#include "base/time/time.h"

#if BUILDFLAG(IS_POSIX)
#include <sys/stat.h>
#include <sys/types.h>

#include "base/posix/eintr_wrapper.h"
#endif

namespace crescent {

// One write is never more than this (as base::ImportantFileWriter does): a
// single write over INT_MAX fails on some platforms, and on 32-bit Windows a
// large one can exhaust the kernel's address space.
inline constexpr size_t kUserFileSaveChunkBytes = 8 * 1024 * 1024;

// What permissions the saved file gets on POSIX (Windows ignores this).
enum class UserFileMode {
  // Owner only (0600), whatever the file was before: for a secret (the
  // Recovery Kit) and for data exports.
  kPrivate,
  // A file that is replaced keeps its permissions; a new file, and a
  // destination that is not a plain file (a symbolic link is replaced by the
  // new file, and nothing it pointed at is looked at), is owner only. A capture
  // is never made more readable than that by this code.
  kKeepExisting,
};

namespace user_file_save_internal {

#if BUILDFLAG(IS_WIN)
// As base::ImportantFileWriter: a scanner or indexer can hold the new file for
// a moment after it is closed.
inline constexpr int kReplaceRetries = 5;
inline constexpr int kDeleteAttempts = 8;
inline base::TimeDelta ReplacePause() { return base::Milliseconds(100); }
inline base::TimeDelta DeletePause() { return base::Milliseconds(250); }
#else
inline constexpr int kReplaceRetries = 0;
inline constexpr int kDeleteAttempts = 1;
inline base::TimeDelta ReplacePause() { return base::TimeDelta(); }
inline base::TimeDelta DeletePause() { return base::TimeDelta(); }
#endif

#if BUILDFLAG(IS_POSIX)
// The mode the temporary file gets before it replaces `path`. Read from the
// destination itself with lstat, before the replace, and only if it is a plain
// file: a symbolic link is not followed into another file's permissions.
inline mode_t ModeFor(const base::FilePath& path, UserFileMode policy) {
  mode_t mode = S_IRUSR | S_IWUSR;
  if (policy == UserFileMode::kKeepExisting) {
    base::stat_wrapper_t info;
    if (base::File::Lstat(path, &info) == 0 && S_ISREG(info.st_mode)) mode = info.st_mode & 0777;
  }
  return mode;
}
#endif

// Removes this save's own temporary file, and nothing else: a Windows scanner
// can hold it open for a while, so deletion is retried a bounded number of
// times, and an open handle is marked to delete when it closes.
inline void DiscardTemporary(base::File file, const base::FilePath& temp) {
#if BUILDFLAG(IS_WIN)
  if (file.IsValid()) {
    if (file.DeleteOnClose(true)) return;
    file.Close();
  }
#else
  file.Close();
#endif
  for (int attempt = 0; attempt < kDeleteAttempts; ++attempt) {
    if (base::DeleteFile(temp)) return;
    if (attempt + 1 < kDeleteAttempts) base::PlatformThread::Sleep(DeletePause());
  }
}

// The writes, in chunks. `chunk` is a parameter only so a test can use a
// small one; a save uses kUserFileSaveChunkBytes.
inline bool WriteChunks(base::File& file, base::span<const uint8_t> remaining, size_t chunk) {
  while (!remaining.empty()) {
    const size_t size = std::min(chunk, remaining.size());
    const base::span<const uint8_t> part = remaining.take_first(size);
    const std::optional<size_t> written = file.WriteAtCurrentPos(part);
    if (!written || *written != size) return false;
  }
  return true;
}

}  // namespace user_file_save_internal

// `data` replaces the file at `path` whole or not at all. No other file in the
// folder is read, renamed or deleted. `chunk` is for tests.
inline bool SaveToUserPath(const base::FilePath& path, std::string_view data,
                           UserFileMode policy = UserFileMode::kPrivate,
                           size_t chunk = kUserFileSaveChunkBytes) {
  using namespace user_file_save_internal;
  if (chunk == 0) return false;
#if BUILDFLAG(IS_POSIX)
  // Before anything is replaced, from the destination as it is now.
  const mode_t mode = ModeFor(path, policy);
#endif
  base::FilePath temp;
  base::File file = base::CreateAndOpenTemporaryFileInDir(path.DirName(), &temp);
  if (!file.IsValid()) return false;
  bool ok = WriteChunks(file, base::as_byte_span(data), chunk) && file.Flush();
#if BUILDFLAG(IS_POSIX)
  // On the handle, not the name, and before the file takes the destination's
  // place (after the data, so a mode without owner write can't stop the write).
  ok = ok && HANDLE_EINTR(fchmod(file.GetPlatformFile(), mode)) == 0;
#endif
  if (!ok) {
    DiscardTemporary(std::move(file), temp);
    return false;
  }
  // The file must be closed for the rename to work (Windows).
  file.Close();
  base::File::Error error = base::File::FILE_OK;
  bool replaced = base::ReplaceFile(temp, path, &error);
  for (int retry = 0; !replaced && retry < kReplaceRetries; ++retry) {
    base::PlatformThread::Sleep(ReplacePause());
    replaced = base::ReplaceFile(temp, path, &error);
  }
  if (replaced) return true;
  DiscardTemporary(base::File(), temp);
  return false;
}

}  // namespace crescent
