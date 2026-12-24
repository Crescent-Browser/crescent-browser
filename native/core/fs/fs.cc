// Copyright 2026 Crescent Authors. MIT License.
#include "native/core/fs/fs.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <copyfile.h>
#include <stdio.h>
#endif
#if defined(__linux__)
#include <sys/syscall.h>
#endif

#include <algorithm>
#include <cstring>
#include <limits>
#include <utility>

namespace crescent::fs {

namespace {

#ifdef CRESCENT_FS_FAULTS
const FaultHook* g_hook = nullptr;

// 0, or the errno a test wants this call to fail with.
int Injected(const char* op, const std::string& path) {
  if (!g_hook || !*g_hook) return 0;
  return (*g_hook)(op, path);
}
#else
// A release build has no hook: this is a constant the compiler removes every call of.
constexpr int Injected(const char*, const std::string&) { return 0; }
#endif

bool IsAbsentErrno(int code) { return code == ENOENT || code == ENOTDIR; }

PathKind KindFromMode(mode_t mode) {
  if (S_ISLNK(mode)) return PathKind::kLink;
  if (S_ISDIR(mode)) return PathKind::kFolder;
  if (S_ISREG(mode)) return PathKind::kFile;
  return PathKind::kOther;
}

void SetError(int* error, int code) {
  if (error) *error = code;
}

// Every entry of a folder, one by one, to `each` (which returns false to stop). 0, or the errno of the first thing that failed: opening, or reading after some
// entries were seen. A failed read is never the end of the list.
// *opened tells "could not be opened" (false: the error is about the folder as a whole, and may be "not there") from "failed part-way" (true: some names may have been
// seen, and whatever the errno, the list is incomplete and the folder is there).
int Enumerate(const std::string& path, const std::function<bool(const std::string&)>& each, bool* opened) {
  *opened = false;
  if (const int injected = Injected("opendir", path)) return injected;
  DIR* folder = opendir(path.c_str());
  if (!folder) return errno;
  *opened = true;
  int result = 0;
  while (true) {
    if (const int injected = Injected("readdir", path)) {
      result = injected;
      break;
    }
    errno = 0;
    const dirent* entry = readdir(folder);
    if (!entry) {
      result = errno;  // 0 at the real end
      break;
    }
    const std::string name(entry->d_name);
    if (name == "." || name == "..") continue;
    if (!each(name)) break;
  }
  closedir(folder);
  return result;
}

}  // namespace

#ifdef CRESCENT_FS_FAULTS
bool FaultsAvailable() { return true; }
ScopedFaults::ScopedFaults(const FaultHook* hook) : before_(g_hook) { g_hook = hook; }
ScopedFaults::~ScopedFaults() { g_hook = before_; }
#else
bool FaultsAvailable() { return false; }
ScopedFaults::ScopedFaults(const FaultHook*) {}
ScopedFaults::~ScopedFaults() = default;
#endif

std::string ErrnoText(int code) { return code == kChangedWhileRead ? "the file changed while it was read" : std::strerror(code); }

namespace {

// The modification time of a file, to the nanosecond the system keeps.
std::pair<long long, long> ModifiedAt(const struct stat& info) {
#if defined(__APPLE__)
  return {static_cast<long long>(info.st_mtimespec.tv_sec), static_cast<long>(info.st_mtimespec.tv_nsec)};
#else
  return {static_cast<long long>(info.st_mtim.tv_sec), static_cast<long>(info.st_mtim.tv_nsec)};
#endif
}

EntryStat StatFrom(const struct stat& info) {
#if defined(__APPLE__)
  const struct timespec modified = info.st_mtimespec;
  const struct timespec changed = info.st_ctimespec;
#else
  const struct timespec modified = info.st_mtim;
  const struct timespec changed = info.st_ctim;
#endif
  EntryStat stat;
  stat.device = static_cast<unsigned long long>(info.st_dev);
  stat.size = static_cast<unsigned long long>(info.st_size);
  stat.inode = static_cast<unsigned long long>(info.st_ino);
  stat.modified_ns = static_cast<long long>(modified.tv_sec) * 1000000000ll + modified.tv_nsec;
  stat.changed_ns = static_cast<long long>(changed.tv_sec) * 1000000000ll + changed.tv_nsec;
  return stat;
}

// `own`: the file itself, never what a link leads to (O_NOFOLLOW), and with one name only (a hard link is another path to bytes that may be someone else's).
// With a `folder` descriptor the file is its entry `name` and `path` only names it (for errors and the fault hook).
ReadOutcome ReadFile(const std::string& path, size_t max_bytes, std::string* out, int* error, bool own, Ownership* ownership = nullptr, int folder = AT_FDCWD,
                     const char* name = nullptr, unsigned long* hard_links = nullptr, unsigned long long* size = nullptr) {
  out->clear();
  SetError(error, 0);
  int fd = -1;
  int why = Injected("open", path);
  if (why == 0) {
    do {
      // O_NONBLOCK: a pipe in the file's place opens at once, and fstat below refuses it.
      fd = openat(folder, name ? name : path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC | (own ? O_NOFOLLOW : 0));
      why = fd < 0 ? errno : 0;
    } while (fd < 0 && why == EINTR);
  }
  if (fd < 0) {
    if (IsAbsentErrno(why)) return ReadOutcome::kAbsent;
    SetError(error, why);
    return ReadOutcome::kFailed;
  }
  struct stat info;
  if (const int injected = Injected("fstat", path)) {
    close(fd);
    SetError(error, injected);
    return ReadOutcome::kFailed;
  }
  if (fstat(fd, &info) != 0) {
    SetError(error, errno);
    close(fd);
    return ReadOutcome::kFailed;
  }
  if (ownership) *ownership = {static_cast<unsigned>(info.st_mode & 07777), static_cast<unsigned long>(info.st_uid), false};
  // Asked for the facts, the caller gets them even when the file is then refused.
  if (S_ISREG(info.st_mode)) {
    if (hard_links) *hard_links = static_cast<unsigned long>(info.st_nlink);
    if (size) *size = info.st_size < 0 ? 0 : static_cast<unsigned long long>(info.st_size);
  }
  if (!S_ISREG(info.st_mode) || (own && info.st_nlink != 1)) {
    close(fd);
    return ReadOutcome::kNotRegular;
  }
  if (info.st_size < 0 || static_cast<unsigned long long>(info.st_size) > max_bytes) {
    close(fd);
    return ReadOutcome::kTooLarge;
  }
  std::string text;
  char buffer[8192];
  while (true) {
    ssize_t got;
    if (const int injected = Injected("read", path)) {
      errno = injected;
      got = -1;
    } else {
      got = read(fd, buffer, sizeof(buffer));
    }
    if (got < 0) {
      if (errno == EINTR) continue;
      SetError(error, errno);
      close(fd);
      return ReadOutcome::kFailed;
    }
    if (got == 0) break;
    text.append(buffer, static_cast<size_t>(got));
    // The file grew while it was read.
    if (text.size() > max_bytes) {
      close(fd);
      return ReadOutcome::kTooLarge;
    }
  }
  // A strict read (ReadEntry, which asks for the size): what was read is the file as it was at fstat, or it is no answer. Fewer bytes (a short read, an early end) or
  // more than fstat said, and a second fstat of the same descriptor that differs in size, modification time or identity, mean the file changed while it was read.
  if (size != nullptr) {
    struct stat after;
    if (const int injected = Injected("fstat", path)) {
      close(fd);
      SetError(error, injected);
      return ReadOutcome::kFailed;
    }
    if (fstat(fd, &after) != 0) {
      SetError(error, errno);
      close(fd);
      return ReadOutcome::kFailed;
    }
    if (static_cast<unsigned long long>(info.st_size) != text.size() || after.st_size != info.st_size || after.st_ino != info.st_ino || after.st_dev != info.st_dev ||
        ModifiedAt(after) != ModifiedAt(info)) {
      close(fd);
      SetError(error, kChangedWhileRead);
      return ReadOutcome::kFailed;
    }
  }
  close(fd);
  *out = std::move(text);
  return ReadOutcome::kOk;
}

}  // namespace

ReadOutcome ReadRegularFile(const std::string& path, size_t max_bytes, std::string* out, int* error) {
  return ReadFile(path, max_bytes, out, error, /*own=*/false);
}

ReadOutcome ReadOwnRegularFile(const std::string& path, size_t max_bytes, std::string* out, int* error) {
  return ReadFile(path, max_bytes, out, error, /*own=*/true);
}

namespace {

// A file opened for a comparison: regular, within the limit, its size known. Absent (ENOENT, ENOTDIR) is an error here, since the caller names two files it has seen.
bool OpenForComparison(const std::string& path, size_t max_bytes, int* fd, unsigned long long* size, int* error) {
  *fd = -1;
  int why = Injected("open", path);
  if (why == 0) {
    do {
      *fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
      why = *fd < 0 ? errno : 0;
    } while (*fd < 0 && why == EINTR);
  }
  if (*fd < 0) {
    SetError(error, why);
    return false;
  }
  struct stat info;
  if (const int injected = Injected("fstat", path)) {
    SetError(error, injected);
  } else if (fstat(*fd, &info) != 0) {
    SetError(error, errno);
  } else if (!S_ISREG(info.st_mode) || info.st_size < 0 || static_cast<unsigned long long>(info.st_size) > max_bytes) {
    SetError(error, 0);
  } else {
    *size = static_cast<unsigned long long>(info.st_size);
    return true;
  }
  close(*fd);
  *fd = -1;
  return false;
}

// Fills `buffer` (of `length`) from `fd`, or stops at the end of the file. The count read, or -1 with the errno in *error.
ssize_t ReadFully(int fd, const std::string& path, char* buffer, size_t length, int* error) {
  size_t have = 0;
  while (have < length) {
    ssize_t got;
    if (const int injected = Injected("read", path)) {
      errno = injected;
      got = -1;
    } else {
      got = read(fd, buffer + have, length - have);
    }
    if (got < 0) {
      if (errno == EINTR) continue;
      *error = errno;
      return -1;
    }
    if (got == 0) break;
    have += static_cast<size_t>(got);
  }
  return static_cast<ssize_t>(have);
}

}  // namespace

Comparison CompareRegularFiles(const std::string& a, const std::string& b, size_t max_bytes, int* error) {
  SetError(error, 0);
  int fd_a = -1, fd_b = -1;
  unsigned long long size_a = 0, size_b = 0;
  if (!OpenForComparison(a, max_bytes, &fd_a, &size_a, error)) return Comparison::kError;
  if (!OpenForComparison(b, max_bytes, &fd_b, &size_b, error)) {
    close(fd_a);
    return Comparison::kError;
  }
  Comparison result = Comparison::kSame;
  if (size_a != size_b) {
    close(fd_a);
    close(fd_b);
    return Comparison::kDifferent;
  }
  // The bytes are read to the end of both, because a file can change while it is read.
  std::string chunk_a(8192, '\0'), chunk_b(8192, '\0');
  unsigned long long total = 0;
  while (true) {
    int why = 0;
    const ssize_t got_a = ReadFully(fd_a, a, chunk_a.data(), chunk_a.size(), &why);
    const ssize_t got_b = got_a < 0 ? -1 : ReadFully(fd_b, b, chunk_b.data(), chunk_b.size(), &why);
    if (got_a < 0 || got_b < 0) {
      SetError(error, why);
      result = Comparison::kError;
      break;
    }
    // The limit is checked on every chunk, the last (short) one included, and BEFORE the bytes are compared: files that grew past it after their size was taken, and are the
    // same up to there or differ only in the chunk that crosses it, are no answer ("same" or "different" would be a word about files that are not read whole), so they are an
    // error. A difference found in an earlier chunk, before the limit is reached, is "different": those bytes were read whole, and they differ whatever follows.
    total += static_cast<unsigned long long>(std::max(got_a, got_b));
    if (total > max_bytes) {  // grew while it was read
      SetError(error, 0);
      result = Comparison::kError;
      break;
    }
    if (got_a != got_b || std::memcmp(chunk_a.data(), chunk_b.data(), static_cast<size_t>(got_a)) != 0) {
      result = Comparison::kDifferent;
      break;
    }
    if (static_cast<size_t>(got_a) < chunk_a.size()) break;  // both ended
  }
  close(fd_a);
  close(fd_b);
  return result;
}

int Rename(const std::string& from, const std::string& to) {
  if (const int injected = Injected("rename", from)) return injected;
  return rename(from.c_str(), to.c_str()) == 0 ? 0 : errno;
}

namespace {

// Flushes `fd`, with `to_drive` past the drive's own cache (see Folder::Flush); `path` only names it for the fault hook. 0 or the errno.
int FlushFd(int fd, const std::string& path, bool to_drive) {
  if (const int injected = Injected("fsync", path)) return injected == kFlushedForTesting ? 0 : injected;
#if defined(__APPLE__)
  if (to_drive) {
    int why = Injected("fullfsync", path);
    if (why == 0) {
      if (fcntl(fd, F_FULLFSYNC) != -1) return 0;
      why = errno;
    }
    if (why != ENOTSUP && why != EOPNOTSUPP && why != ENOTTY && why != EINVAL) return why;
  }
#else
  (void)to_drive;  // fsync does that
#endif
  return fsync(fd) == 0 ? 0 : errno;
}

// `name` is the file's name in the folder `folder` (AT_FDCWD: a path); `path` only names it for the fault hook.
int WriteNew(int folder, const char* name, const std::string& path, unsigned mode, const std::string& text, bool* made, bool exact = false, bool to_drive = false) {
  if (made) *made = false;
  if (const int injected = Injected("open", path)) return injected;
  const int fd = openat(folder, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, static_cast<mode_t>(mode));
  if (fd < 0) return errno;
  if (made) *made = true;
  int result = 0;
  size_t done = 0;
  while (result == 0 && done < text.size()) {
    if (const int injected = Injected("write", path)) {
      result = injected;
      break;
    }
    const ssize_t put = write(fd, text.data() + done, text.size() - done);
    if (put > 0) {
      done += static_cast<size_t>(put);
    } else if (put < 0 && errno != EINTR) {
      result = errno;
    } else if (put == 0) {
      result = EIO;
    }
  }
  if (result == 0 && exact) {
    if (const int injected = Injected("chmod", path)) {
      result = injected;
    } else if (fchmod(fd, static_cast<mode_t>(mode)) != 0) {
      result = errno;
    }
  }
  if (result == 0) result = FlushFd(fd, path, to_drive);
  if (close(fd) != 0 && result == 0) result = errno;
  return result;
}

}  // namespace

int WriteNewFile(const std::string& path, unsigned mode, const std::string& text, bool* made) { return WriteNew(AT_FDCWD, path.c_str(), path, mode, text, made); }

PathKind KindOf(const std::string& path, int* error, unsigned long* hard_links) {
  SetError(error, 0);
  if (hard_links) *hard_links = 0;
  struct stat info;
  int why = Injected("lstat", path);
  if (why == 0 && lstat(path.c_str(), &info) != 0) why = errno;
  if (why == 0) {
    if (hard_links) *hard_links = static_cast<unsigned long>(info.st_nlink);
    return KindFromMode(info.st_mode);
  }
  // Not there is "absent"; a parent that cannot be searched, or any other error, is not: nothing says that the path is free.
  if (IsAbsentErrno(why)) return PathKind::kAbsent;
  SetError(error, why);
  return PathKind::kInaccessible;
}

PathKind FollowedKindOf(const std::string& path, int* error) {
  SetError(error, 0);
  struct stat info;
  int why = Injected("stat", path);
  if (why == 0 && stat(path.c_str(), &info) != 0) why = errno;
  if (why == 0) return KindFromMode(info.st_mode);
  if (IsAbsentErrno(why)) return PathKind::kAbsent;
  SetError(error, why);
  return PathKind::kInaccessible;
}

bool IsWritable(const std::string& path, int* error) {
  SetError(error, 0);
  int why = Injected("access", path);
  if (why == 0 && access(path.c_str(), W_OK) != 0) why = errno;
  if (why == 0) return true;
  if (why == EACCES || why == EPERM || why == EROFS || why == ETXTBSY) return false;
  SetError(error, why);
  return false;
}

std::string Canonical(const std::string& path, int* error) {
  SetError(error, 0);
  if (const int injected = Injected("realpath", path)) {
    SetError(error, injected);
    return std::string();
  }
  char buffer[PATH_MAX];
  if (!realpath(path.c_str(), buffer)) {
    SetError(error, errno);
    return std::string();
  }
  return buffer;
}

bool IdentityOf(const std::string& path, Identity* identity, int* error) {
  SetError(error, 0);
  *identity = Identity();
  struct stat info;
  int why = Injected("stat", path);
  if (why == 0 && stat(path.c_str(), &info) != 0) why = errno;
  if (why != 0) {
    SetError(error, why);
    return false;
  }
  *identity = {static_cast<unsigned long long>(info.st_dev), static_cast<unsigned long long>(info.st_ino)};
  return true;
}

std::string FolderIdentity(const std::string& path, int* error) {
  SetError(error, 0);
  struct stat info;
  int why = Injected("stat", path);
  if (why == 0 && stat(path.c_str(), &info) != 0) why = errno;
  if (why != 0) {
    SetError(error, why);
    return std::string();
  }
  return std::to_string(static_cast<unsigned long long>(info.st_dev)) + ":" + std::to_string(static_cast<unsigned long long>(info.st_ino));
}

Listing ListEntries(const std::string& path) {
  Listing listing;
  bool opened = false;
  listing.error = Enumerate(path, [&listing](const std::string& name) {
    listing.names.push_back(name);
    return true;
  }, &opened);
  std::sort(listing.names.begin(), listing.names.end());
  return listing;
}

namespace {

// ListFolders, or with `every` all of the entries.
Listing List(const std::string& path, size_t limit, bool every) {
  Listing listing;
  size_t entries = 0;
  int entry_error = 0;
  bool opened = false;
  const int why = Enumerate(path, [&](const std::string& name) {
    if (++entries > limit) {
      listing.cut_short = true;
      return false;
    }
    int error = 0;
    const PathKind kind = FollowedKindOf(Join(path, name), &error);
    if (kind == PathKind::kInaccessible) {
      entry_error = error;  // an entry that cannot be looked at may be a theme: not skipped
      return false;
    }
    if (every || kind == PathKind::kFolder) listing.names.push_back(name);
    return true;
  }, &opened);
  if (entry_error != 0) {
    listing.error = entry_error;
  } else if (why != 0) {
    // Not there is "no themes", but only when opening it said so (a read that fails part-way is a failure whatever its errno), and only when it is not a link to
    // nowhere, which cannot be told from a folder that holds some (as ListThemeFolders in the browser). The look at the link can fail too: that is an error.
    int link_error = 0;
    const PathKind kind = (!opened && IsAbsentErrno(why)) ? KindOf(path, &link_error) : PathKind::kLink;
    if (!opened && IsAbsentErrno(why) && kind == PathKind::kInaccessible) {
      listing.error = link_error;
    } else if (!opened && IsAbsentErrno(why) && kind != PathKind::kLink) {
      listing.absent = true;
      listing.names.clear();
    } else {
      listing.error = why;
    }
  }
  return listing;
}

}  // namespace

Listing ListFolders(const std::string& path, size_t limit) { return List(path, limit, /*every=*/false); }

Listing ListEntries(const std::string& path, size_t limit) { return List(path, limit, /*every=*/true); }

FolderAccess ProbeFolder(const std::string& path, int* error) {
  SetError(error, 0);
  int why = Injected("opendir", path);
  DIR* folder = nullptr;
  if (why == 0) {
    folder = opendir(path.c_str());
    if (!folder) why = errno;
  }
  if (folder) {
    closedir(folder);
    // Opening for reading is not enough: a folder without the search permission lists its names but cannot be looked into.
    if (const int injected = Injected("access", path)) {
      SetError(error, injected);
      return FolderAccess::kFailed;
    }
    if (access(path.c_str(), R_OK | X_OK) == 0) return FolderAccess::kOk;
    SetError(error, errno);
    return FolderAccess::kDenied;
  }
  SetError(error, why);
  if (why == ENOENT) return FolderAccess::kMissing;
  if (why == ENOTDIR) return FolderAccess::kNotFolder;
  if (why == EACCES || why == EPERM) return FolderAccess::kDenied;
  return FolderAccess::kFailed;
}

Folder& Folder::operator=(Folder&& other) noexcept {
  if (this != &other) {
    if (fd_ >= 0) close(fd_);
    fd_ = other.fd_;
    path_ = std::move(other.path_);
    other.fd_ = -1;
  }
  return *this;
}

Folder::~Folder() {
  if (fd_ >= 0) close(fd_);
}

int Folder::Access() const {
  if (const int injected = Injected("access", path_)) return injected;
  if (faccessat(fd_, ".", R_OK | X_OK, 0) == 0) return 0;
  return errno;
}

std::string Folder::Entry(const std::string& name) const { return Join(path_, name); }

Folder Folder::OpenBelow(const std::string& base, const std::vector<std::string>& components, bool create, OpenResult* result, size_t* failed_at, unsigned mode,
                         int* error) {
  *result = OpenResult::kFailed;
  SetError(error, 0);
  if (failed_at) *failed_at = 0;
  auto outcome = [](int why) {
    return why == ENOENT ? OpenResult::kMissing : why == ENOTDIR ? OpenResult::kNotFolder : (why == EACCES || why == EPERM) ? OpenResult::kDenied : OpenResult::kFailed;
  };
  int fd = -1;
  int why = Injected("open", base);
  if (why == 0) {
    do {
      fd = open(base.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
      why = fd < 0 ? errno : 0;
    } while (fd < 0 && why == EINTR);
  }
  if (fd < 0) {
    SetError(error, why);
    *result = outcome(why);
    return Folder();
  }
  std::string here = base;
  for (size_t i = 0; i < components.size(); ++i) {
    const std::string& name = components[i];
    const std::string at = Join(here, name);
    if (failed_at) *failed_at = i;
    struct stat info;
    int stat_error = Injected("fstatat", at);
    if (stat_error == 0 && fstatat(fd, name.c_str(), &info, AT_SYMLINK_NOFOLLOW) != 0) stat_error = errno;
    if (stat_error != 0) {
      if (stat_error == ENOENT && create) {
        int made = Injected("mkdir", at);
        if (made == 0 && mkdirat(fd, name.c_str(), static_cast<mode_t>(mode)) != 0 && errno != EEXIST) made = errno;
        if (made != 0) {
          SetError(error, made);
          *result = (made == EACCES || made == EPERM) ? OpenResult::kDenied : OpenResult::kFailed;
          close(fd);
          return Folder();
        }
      } else {
        SetError(error, stat_error);
        *result = outcome(stat_error);
        close(fd);
        return Folder();
      }
    } else if (S_ISLNK(info.st_mode)) {
      *result = OpenResult::kLink;
      close(fd);
      return Folder();
    } else if (!S_ISDIR(info.st_mode)) {
      *result = OpenResult::kNotFolder;
      close(fd);
      return Folder();
    }
    // O_NOFOLLOW: if a link took the folder's place since it was looked at, this fails (ELOOP) and nothing is written through it.
    int next = -1;
    int open_error = Injected("openat", at);
    if (open_error == 0) {
      next = openat(fd, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
      open_error = next < 0 ? errno : 0;
    }
    close(fd);
    if (next < 0) {
      SetError(error, open_error);
      *result = open_error == ELOOP ? OpenResult::kLink : outcome(open_error);
      return Folder();
    }
    fd = next;
    here = at;
  }
  *result = OpenResult::kOk;
  return Folder(fd, here);
}

Folder Folder::Open(const std::string& path, OpenResult* result, int* error, bool follow_link) {
  *result = OpenResult::kFailed;
  SetError(error, 0);
  // With a slash after it, a link would be followed.
  std::string trimmed = path;
  while (trimmed.size() > 1 && trimmed.back() == '/') trimmed.pop_back();
  int fd = -1;
  int why = Injected("open", trimmed);
  if (why == 0) {
    do {
      fd = open(trimmed.c_str(), O_RDONLY | O_DIRECTORY | (follow_link ? 0 : O_NOFOLLOW) | O_CLOEXEC);
      why = fd < 0 ? errno : 0;
    } while (fd < 0 && why == EINTR);
  }
  if (fd >= 0) {
    *result = OpenResult::kOk;
    return Folder(fd, std::move(trimmed));
  }
  SetError(error, why);
  // Which of the refusals it was: a system says ENOTDIR or ELOOP for a link, and ENOTDIR for a file too.
  struct stat info;
  if ((why == ENOTDIR || why == ELOOP) && lstat(trimmed.c_str(), &info) == 0) {
    *result = S_ISLNK(info.st_mode) ? OpenResult::kLink : OpenResult::kNotFolder;
  } else if (IsAbsentErrno(why)) {
    *result = OpenResult::kMissing;
  } else if (why == EACCES || why == EPERM) {
    *result = OpenResult::kDenied;
  }
  return Folder();
}

std::string Folder::PathNow() const {
  std::string path;
#if defined(__APPLE__)
  char buffer[MAXPATHLEN];
  if (fcntl(fd_, F_GETPATH, buffer) == 0) path = buffer;
#elif defined(__linux__)
  char buffer[PATH_MAX];
  const ssize_t length = readlink(("/proc/self/fd/" + std::to_string(fd_)).c_str(), buffer, sizeof(buffer));
  if (length > 0 && static_cast<size_t>(length) < sizeof(buffer)) path.assign(buffer, static_cast<size_t>(length));
#endif
  // A removed folder still has an answer.
  Identity there;
  const std::optional<Identity> own = Id();
  if (path.empty() || !own || !IdentityOf(path, &there) || there != *own) return std::string();
  return path;
}

bool Folder::Own(Ownership* ownership, int* error) const {
  SetError(error, 0);
  *ownership = Ownership();
  struct stat info;
  int why = Injected("fstat", path_);
  if (why == 0 && fstat(fd_, &info) != 0) why = errno;
  if (why != 0) {
    SetError(error, why);
    return false;
  }
  *ownership = {static_cast<unsigned>(info.st_mode & 07777), static_cast<unsigned long>(info.st_uid), false};
  return true;
}

PathKind Folder::OwnershipOfEntry(const std::string& name, Ownership* ownership, int* error) const {
  SetError(error, 0);
  *ownership = Ownership();
  struct stat info;
  int why = Injected("lstat", Entry(name));
  if (why == 0 && fstatat(fd_, name.c_str(), &info, AT_SYMLINK_NOFOLLOW) != 0) why = errno;
  if (why == 0) {
    *ownership = {static_cast<unsigned>(info.st_mode & 07777), static_cast<unsigned long>(info.st_uid), S_ISSOCK(info.st_mode)};
    return KindFromMode(info.st_mode);
  }
  if (IsAbsentErrno(why)) return PathKind::kAbsent;
  SetError(error, why);
  return PathKind::kInaccessible;
}

ReadOutcome Folder::ReadOwnFile(const std::string& name, size_t max_bytes, std::string* out, int* error, Ownership* ownership) const {
  return ReadFile(Entry(name), max_bytes, out, error, /*own=*/true, ownership, fd_, name.c_str());
}

PathKind Folder::Kind(const std::string& name, int* error) const {
  SetError(error, 0);
  struct stat info;
  int why = Injected("lstat", Entry(name));
  if (why == 0 && fstatat(fd_, name.c_str(), &info, AT_SYMLINK_NOFOLLOW) != 0) why = errno;
  if (why == 0) return KindFromMode(info.st_mode);
  if (IsAbsentErrno(why)) return PathKind::kAbsent;
  SetError(error, why);
  return PathKind::kInaccessible;
}

std::optional<std::string> Folder::ReadLink(const std::string& name, int* error) const {
  SetError(error, 0);
  if (const int injected = Injected("readlink", Entry(name))) {
    SetError(error, injected);
    return std::nullopt;
  }
  std::string target(1024, '\0');
  for (int attempt = 0; attempt < 6; ++attempt) {
    const ssize_t length = readlinkat(fd_, name.c_str(), target.data(), target.size());
    if (length < 0) {
      SetError(error, errno);
      return std::nullopt;
    }
    if (static_cast<size_t>(length) < target.size()) {
      target.resize(static_cast<size_t>(length));
      return target;
    }
    target.assign(target.size() * 4, '\0');
  }
  SetError(error, ENAMETOOLONG);
  return std::nullopt;
}

std::vector<std::string> Folder::Names(int* error) const { return NamesUpTo(std::numeric_limits<size_t>::max(), nullptr, error); }

std::vector<std::string> Folder::NamesUpTo(size_t limit, bool* more, int* error) const {
  std::vector<std::string> names;
  *error = 0;
  if (more != nullptr) *more = false;
  if (const int injected = Injected("opendir", path_)) {
    *error = injected;
    return names;
  }
  const int copy = fcntl(fd_, F_DUPFD_CLOEXEC, 0);  // close-on-exec: a program started meanwhile must not inherit a folder

  DIR* folder = copy >= 0 ? fdopendir(copy) : nullptr;
  if (!folder) {
    *error = errno;
    if (copy >= 0) close(copy);
    return names;
  }
  rewinddir(folder);
  while (true) {
    if (const int injected = Injected("readdir", path_)) {
      *error = injected;
      break;
    }
    errno = 0;
    const dirent* entry = readdir(folder);
    if (!entry) {
      *error = errno;
      break;
    }
    const std::string name(entry->d_name);
    if (name == "." || name == "..") continue;
    // The one past the limit says there is more, and nothing after it is read: a folder of a million entries costs `limit` of them.
    if (names.size() >= limit) {
      if (more != nullptr) *more = true;
      break;
    }
    names.push_back(name);
  }
  closedir(folder);
  std::sort(names.begin(), names.end());
  return names;
}

Folder Folder::OpenChild(const std::string& name, OpenResult* result, int* error) const {
  *result = OpenResult::kFailed;
  SetError(error, 0);
  int fd = -1;
  int why = Injected("open", Entry(name));
  if (why == 0) {
    do {
      fd = openat(fd_, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
      why = fd < 0 ? errno : 0;
    } while (fd < 0 && why == EINTR);
  }
  if (fd >= 0) {
    *result = OpenResult::kOk;
    return Folder(fd, Entry(name));
  }
  SetError(error, why);
  struct stat info;
  if ((why == ENOTDIR || why == ELOOP) && fstatat(fd_, name.c_str(), &info, AT_SYMLINK_NOFOLLOW) == 0) {
    *result = S_ISLNK(info.st_mode) ? OpenResult::kLink : OpenResult::kNotFolder;
  } else if (IsAbsentErrno(why)) {
    *result = OpenResult::kMissing;
  } else if (why == EACCES || why == EPERM) {
    *result = OpenResult::kDenied;
  }
  return Folder();
}

int Folder::MakeFolder(const std::string& name, unsigned mode) const {
  if (const int injected = Injected("mkdir", Entry(name))) return injected;
  return mkdirat(fd_, name.c_str(), static_cast<mode_t>(mode)) == 0 ? 0 : errno;
}

int Folder::WriteNewFile(const std::string& name, unsigned mode, const std::string& text, bool* made) const { return WriteNew(fd_, name.c_str(), Entry(name), mode, text, made); }

int Folder::WriteNewFileWithMode(const std::string& name, unsigned mode, const std::string& text, bool* made, bool to_drive) const {
  return WriteNew(fd_, name.c_str(), Entry(name), mode, text, made, /*exact=*/true, to_drive);
}

int Folder::AppendToEntry(const std::string& name, unsigned long long at, const std::string& text, const EntryStat* expected, EntryStat* after, bool* started) const {
  const std::string path = Entry(name);
  if (started) *started = false;
  if (const int injected = Injected("open", path)) return injected;
  const int fd = openat(fd_, name.c_str(), O_WRONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) return errno;
  struct stat info;
  int result = Injected("fstat", path);
  if (result == 0 && fstat(fd, &info) != 0) result = errno;
  if (result == 0 && (!S_ISREG(info.st_mode) || info.st_nlink != 1 || info.st_size < 0 || static_cast<unsigned long long>(info.st_size) < at)) result = EINVAL;
  if (result == 0 && expected) {
    const EntryStat found = StatFrom(info);
    if (found.device != expected->device || found.inode != expected->inode || found.size != expected->size || found.modified_ns != expected->modified_ns || found.changed_ns != expected->changed_ns) result = ESTALE;
  }
  if (result == 0 && static_cast<unsigned long long>(info.st_size) > at) {
    result = Injected("truncate", path);
    if (result == 0) {
      if (started) *started = true;
      if (ftruncate(fd, static_cast<off_t>(at)) != 0) result = errno;
    }
  }
  size_t done = 0;
  while (result == 0 && done < text.size()) {
    result = Injected("write", path);
    if (result != 0) break;
    if (started) *started = true;
    const ssize_t put = pwrite(fd, text.data() + done, text.size() - done, static_cast<off_t>(at + done));
    if (put > 0) {
      done += static_cast<size_t>(put);
    } else if (put < 0 && errno != EINTR) {
      result = errno;
    } else if (put == 0) {
      result = EIO;
    }
  }
  if (result == 0) result = FlushFd(fd, path, /*to_drive=*/false);
  if (result == 0 && after) {
    result = Injected("fstat", path);
    if (result == 0 && fstat(fd, &info) != 0) result = errno;
    if (result == 0) *after = StatFrom(info);
  }
  if (close(fd) != 0 && result == 0) result = errno;
  return result;
}

ReadOutcome Folder::ReadEntryOwned(const std::string& name, size_t max_bytes, std::string* out, int* error, unsigned long* hard_links, unsigned long long* size,
                                   Ownership* ownership) const {
  *hard_links = 0;
  *size = 0;
  *ownership = Ownership();
  return ReadFile(Entry(name), max_bytes, out, error, /*own=*/true, ownership, fd_, name.c_str(), hard_links, size);
}

int Folder::LinkEntry(const std::string& from, const std::string& to) const {
  if (const int injected = Injected("link", Entry(from))) return injected;
  return linkat(fd_, from.c_str(), fd_, to.c_str(), 0) == 0 ? 0 : errno;
}

int Folder::ExchangeEntries(const std::string& a, const std::string& b) const { return ExchangeWith(a, *this, b); }

int Folder::ExchangeWith(const std::string& a, const Folder& other, const std::string& b) const {
  if (const int injected = Injected("exchange", Entry(a))) return injected;
  int why = 0;
#if defined(__APPLE__)
  if (renameatx_np(fd_, a.c_str(), other.fd_, b.c_str(), RENAME_SWAP) == 0) return 0;
  why = errno;
#elif defined(__linux__) && defined(SYS_renameat2)
  if (syscall(SYS_renameat2, fd_, a.c_str(), other.fd_, b.c_str(), 2u /* RENAME_EXCHANGE */) == 0) return 0;
  why = errno;
#else
  why = ENOSYS;
#endif
  // Whatever the way of saying "not here": one answer, so a caller can refuse and never fall back to a rename that would lose a file.
  if (why == ENOSYS || why == EINVAL || why == ENOTSUP || why == EOPNOTSUPP) return ENOTSUP;
  return why;
}

int Folder::RenameEntryExclusive(const std::string& from, const std::string& to) const { return MoveEntryTo(from, *this, to); }

int Folder::MoveEntryTo(const std::string& from, const Folder& other, const std::string& to) const {
  int why = Injected("rename", Entry(from));
  if (why == 0) {
#if defined(__APPLE__)
    if (renameatx_np(fd_, from.c_str(), other.fd_, to.c_str(), RENAME_EXCL) == 0) return 0;
    why = errno;
#elif defined(__linux__) && defined(SYS_renameat2)
    if (syscall(SYS_renameat2, fd_, from.c_str(), other.fd_, to.c_str(), 1u /* RENAME_NOREPLACE */) == 0) return 0;
    why = errno;
#else
    why = ENOSYS;
#endif
  }
  return why == ENOSYS || why == EINVAL || why == EOPNOTSUPP ? ENOTSUP : why;
}

int Folder::RenameEntryNoReplace(const std::string& from, const std::string& to, bool* both) const {
  if (both) *both = false;
  const int why = RenameEntryExclusive(from, to);
  // The system or the file system cannot do it in one step: a link fails when the name is taken, and then `from` goes.
  if (why == ENOTSUP) {
    if (const int refused = LinkEntry(from, to)) return refused;
    const int left = Unlink(from);
    if (left == 0) return 0;
    if (both) *both = true;
    return both ? 0 : left;
  }
  return why;
}

int Folder::CopyAttributes(const std::string& from, const std::string& to, bool* copied) const { return CopyAttributesTo(from, *this, to, copied); }

int Folder::CopyAttributesTo(const std::string& from, const Folder& other, const std::string& to, bool* copied) const {
  *copied = false;
#if defined(__APPLE__)
  const int source = openat(fd_, from.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  if (source < 0) return errno;
  const int destination = openat(other.fd_, to.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  if (destination < 0) {
    const int why = errno;
    close(source);
    return why;
  }
  int why = 0;
  if (fcopyfile(source, destination, nullptr, COPYFILE_ACL | COPYFILE_XATTR) != 0) {
    why = errno;
  } else {
    *copied = true;
  }
  close(source);
  close(destination);
  return why;
#else
  (void)from;
  (void)other;
  (void)to;
  return 0;
#endif
}

bool Folder::Lineage(std::vector<Identity>* chain, int* error) const {
  SetError(error, 0);
  chain->clear();
  struct stat info;
  int why = Injected("fstat", path_);
  if (why == 0 && fstat(fd_, &info) != 0) why = errno;
  if (why != 0) {
    SetError(error, why);
    return false;
  }
  chain->push_back({static_cast<unsigned long long>(info.st_dev), static_cast<unsigned long long>(info.st_ino)});
  int current = fcntl(fd_, F_DUPFD_CLOEXEC, 0);
  if (current < 0) {
    SetError(error, errno);
    return false;
  }
  bool ok = true;
  for (int step = 0; step < 512; ++step) {
    const int parent = openat(current, "..", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (parent < 0) {
      SetError(error, errno);
      ok = false;
      break;
    }
    close(current);
    current = parent;
    if (fstat(current, &info) != 0) {
      SetError(error, errno);
      ok = false;
      break;
    }
    const Identity here{static_cast<unsigned long long>(info.st_dev), static_cast<unsigned long long>(info.st_ino)};
    if (here == chain->back()) break;  // the root is its own parent
    chain->push_back(here);
  }
  close(current);
  return ok;
}

std::optional<Identity> Folder::Id() const {
  struct stat info;
  if (Injected("fstat", path_) != 0 || fstat(fd_, &info) != 0) return std::nullopt;
  return Identity{static_cast<unsigned long long>(info.st_dev), static_cast<unsigned long long>(info.st_ino)};
}

ReadOutcome Folder::ReadEntry(const std::string& name, size_t max_bytes, std::string* out, int* error, unsigned long* hard_links, unsigned long long* size) const {
  *hard_links = 0;
  *size = 0;
  return ReadFile(Entry(name), max_bytes, out, error, /*own=*/true, nullptr, fd_, name.c_str(), hard_links, size);
}

int Folder::Symlink(const std::string& target, const std::string& name) const {
  if (const int injected = Injected("symlink", Entry(name))) return injected;
  return symlinkat(target.c_str(), fd_, name.c_str()) == 0 ? 0 : errno;
}

int Folder::SetLinkMode(const std::string& name, unsigned mode) const {
  if (const int injected = Injected("chmod", Entry(name))) return injected;
  if (fchmodat(fd_, name.c_str(), static_cast<mode_t>(mode), AT_SYMLINK_NOFOLLOW) == 0) return 0;
  // Only "this system has no modes for links" (Linux says so) is not a failure. Anything else is, and the caller must not take the link for good.
  return (errno == ENOTSUP || errno == EOPNOTSUPP || errno == ENOSYS) ? 0 : errno;
}

int Folder::Unlink(const std::string& name) const {
  if (const int injected = Injected("unlink", Entry(name))) return injected;
  return unlinkat(fd_, name.c_str(), 0) == 0 ? 0 : errno;
}

int Folder::Flush() const {
  const int why = FlushFd(fd_, path_, /*to_drive=*/true);
  return why == EINVAL || why == EOPNOTSUPP ? ENOTSUP : why;
}

int Folder::TryLock() const {
  if (const int injected = Injected("flock", path_)) return injected;
  while (flock(fd_, LOCK_EX | LOCK_NB) != 0) {
    if (errno != EINTR) return errno;
  }
  return 0;
}

int Folder::RemoveFolder(const std::string& name) const {
  if (const int injected = Injected("rmdir", Entry(name))) return injected;
  return unlinkat(fd_, name.c_str(), AT_REMOVEDIR) == 0 ? 0 : errno;
}

int Folder::SetEntryMode(const std::string& name, unsigned mode) const {
  if (const int injected = Injected("chmod", Entry(name))) return injected;
  const int fd = openat(fd_, name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) return errno;
  struct stat info;
  int why = 0;
  if (fstat(fd, &info) != 0) {
    why = errno;
  } else if (!S_ISREG(info.st_mode) && !S_ISDIR(info.st_mode)) {
    why = EINVAL;  // a pipe or a device that took the place: its bits are not ours to set
  } else if (fchmod(fd, static_cast<mode_t>(mode)) != 0) {
    why = errno;
  }
  close(fd);
  return why;
}

int Folder::SetOwnMode(unsigned mode) const {
  if (const int injected = Injected("chmod", path_)) return injected;
  return fchmod(fd_, static_cast<mode_t>(mode)) == 0 ? 0 : errno;
}

int Folder::RenameEntry(const std::string& from, const std::string& to) const {
  if (const int injected = Injected("rename", Entry(from))) return injected;
  return renameat(fd_, from.c_str(), fd_, to.c_str()) == 0 ? 0 : errno;
}

PathKind Folder::StatOfEntry(const std::string& name, EntryStat* stat, int* error) const {
  SetError(error, 0);
  *stat = EntryStat();
  struct stat info;
  int why = Injected("lstat", Entry(name));
  if (why == 0 && fstatat(fd_, name.c_str(), &info, AT_SYMLINK_NOFOLLOW) != 0) why = errno;
  if (why == 0) {
    *stat = StatFrom(info);
    return KindFromMode(info.st_mode);
  }
  if (IsAbsentErrno(why)) return PathKind::kAbsent;
  SetError(error, why);
  return PathKind::kInaccessible;
}

// Whether `text` is valid UTF-8 (what JSON and a terminal can carry; two different names must not come out the same).
bool ValidUtf8(const std::string& text) {
  for (size_t i = 0; i < text.size();) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    size_t length = 0;
    if (c < 0x80) length = 1;
    else if (c >= 0xC2 && c <= 0xDF) length = 2;
    else if (c >= 0xE0 && c <= 0xEF) length = 3;
    else if (c >= 0xF0 && c <= 0xF4) length = 4;
    else return false;
    if (i + length > text.size()) return false;
    for (size_t k = 1; k < length; ++k) {
      if ((static_cast<unsigned char>(text[i + k]) & 0xC0) != 0x80) return false;
    }
    if (length == 3) {
      const unsigned char c1 = static_cast<unsigned char>(text[i + 1]);
      if ((c == 0xE0 && c1 < 0xA0) || (c == 0xED && c1 >= 0xA0)) return false;
    } else if (length == 4) {
      const unsigned char c1 = static_cast<unsigned char>(text[i + 1]);
      if ((c == 0xF0 && c1 < 0x90) || (c == 0xF4 && c1 >= 0x90)) return false;
    }
    i += length;
  }
  return true;
}

// A name for showing: unchanged when it is valid UTF-8; otherwise every byte that is not part of a valid sequence is written \xNN (and a backslash \\), so that two
// different names never look the same. Never used to make a path to act on.
// Code points that a terminal does not show as themselves: the C0 and C1 controls and DEL, line and paragraph separators, the bidirectional marks, embeddings,
// overrides and isolates, and every Default_Ignorable_Code_Point (zero-width spaces and joiners, soft hyphen, variation selectors, tags, fillers).
static bool IsFormatCode(unsigned c) {
  static const unsigned kRanges[][2] = {
      {0x00, 0x1F},       {0x7F, 0x9F},       {0xAD, 0xAD},       {0x34F, 0x34F},     {0x61C, 0x61C},     {0x115F, 0x1160},   {0x17B4, 0x17B5},
      {0x180B, 0x180F},   {0x200B, 0x200F},   {0x2028, 0x202E},   {0x2060, 0x206F},   {0x3164, 0x3164},   {0xFE00, 0xFE0F},   {0xFEFF, 0xFEFF},
      {0xFFA0, 0xFFA0},   {0xFFF0, 0xFFFB},   {0x1BCA0, 0x1BCA3}, {0x1D173, 0x1D17A}, {0xE0000, 0xE0FFF},
  };
  for (const auto& range : kRanges) {
    if (c >= range[0] && c <= range[1]) return true;
  }
  return false;
}

size_t FormatCharLength(const std::string& text, size_t i, unsigned* code) {
  const unsigned char c = static_cast<unsigned char>(text[i]);
  size_t length = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 0;
  if (length == 0 || i + length > text.size()) return 0;
  unsigned value = length == 1 ? c : length == 2 ? (c & 0x1F) : length == 3 ? (c & 0x0F) : (c & 0x07);
  for (size_t k = 1; k < length; ++k) {
    const unsigned char next = static_cast<unsigned char>(text[i + k]);
    if ((next & 0xC0) != 0x80) return 0;
    value = (value << 6) | (next & 0x3F);
  }
  if (!IsFormatCode(value)) return 0;
  *code = value;
  return length;
}

namespace {
// The length of the control character at text[i] (valid UTF-8 assumed), or 0 when there is none.
size_t ControlLength(const std::string& text, size_t i) {
  unsigned code = 0;
  return FormatCharLength(text, i, &code);
}
}  // namespace

bool HasControl(const std::string& text) {
  for (size_t i = 0; i < text.size(); ++i) {
    if (ControlLength(text, i) > 0) return true;
  }
  return false;
}

namespace {
// The code point that starts at text[i] (valid UTF-8 assumed) and its length; 0 past either end.
size_t DecodeAt(const std::string& text, size_t i, unsigned* code) {
  *code = 0;
  if (i >= text.size()) return 0;
  const unsigned char c = static_cast<unsigned char>(text[i]);
  const size_t length = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 0;
  if (length == 0 || i + length > text.size()) return 0;
  unsigned value = length == 1 ? c : length == 2 ? (c & 0x1F) : length == 3 ? (c & 0x0F) : (c & 0x07);
  for (size_t k = 1; k < length; ++k) value = (value << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3F);
  *code = value;
  return length;
}

// The code point that ends just before text[i], and where it starts; false at the start.
bool DecodeBefore(const std::string& text, size_t i, unsigned* code, size_t* start) {
  if (i == 0) return false;
  size_t k = i - 1;
  while (k > 0 && (static_cast<unsigned char>(text[k]) & 0xC0) == 0x80) --k;
  *start = k;
  return DecodeAt(text, k, code) == i - k;
}

// Pictographic code points that emoji sequences are built from (with the skin tone modifiers, which are in U+1F3FB..1F3FF).
bool IsEmojiPart(unsigned c) {
  static const unsigned kRanges[][2] = {
      {0xA9, 0xA9},     {0xAE, 0xAE},     {0x203C, 0x203C}, {0x2049, 0x2049}, {0x2122, 0x2122}, {0x2139, 0x2139}, {0x2194, 0x21AA},
      {0x231A, 0x23FF}, {0x24C2, 0x24C2}, {0x25AA, 0x27BF}, {0x2934, 0x2935}, {0x2B05, 0x2B55}, {0x3030, 0x3030}, {0x303D, 0x303D},
      {0x3297, 0x3297}, {0x3299, 0x3299}, {0x1F000, 0x1FAFF},
  };
  for (const auto& range : kRanges) {
    if (c >= range[0] && c <= range[1]) return true;
  }
  return false;
}

// Whether the format character at text[i] is one that a terminal draws as part of an emoji: a zero-width joiner between two emoji (👩‍💻), a variation
// selector after an emoji or a keycap base (❤️, 1️⃣), or the tags of a flag (🏴 + tags + cancel tag). Anywhere else it is escaped.
bool PartOfEmoji(const std::string& text, size_t i, unsigned code, size_t length) {
  unsigned before = 0, after = 0;
  size_t before_start = 0;
  const bool has_before = DecodeBefore(text, i, &before, &before_start);
  DecodeAt(text, i + length, &after);
  if (code == 0x200D) return has_before && (IsEmojiPart(before) || before == 0xFE0F) && IsEmojiPart(after);
  if (code == 0xFE0E || code == 0xFE0F) {
    if (!has_before) return false;
    if (IsEmojiPart(before)) return true;
    const bool keycap = (before >= '0' && before <= '9') || before == '#' || before == '*';
    return keycap && after == 0x20E3;
  }
  if (code >= 0xE0020 && code <= 0xE007F) {
    // Walk back over the tags to what comes before them, and forward to the last one.
    size_t first = i;
    unsigned prior = 0;
    size_t prior_start = 0;
    while (DecodeBefore(text, first, &prior, &prior_start) && prior >= 0xE0020 && prior <= 0xE007F) first = prior_start;
    if (!DecodeBefore(text, first, &prior, &prior_start) || prior != 0x1F3F4) return false;
    // Then forward over the whole run: a flag's tags end with the cancel tag U+E007F.
    unsigned tag = 0, last = 0;
    size_t count = 0;
    for (size_t m = first;;) {
      const size_t tag_length = DecodeAt(text, m, &tag);
      if (tag_length == 0 || tag < 0xE0020 || tag > 0xE007F) break;
      last = tag;
      ++count;
      m += tag_length;
    }
    return count >= 2 && last == 0xE007F;
  }
  return false;
}

// Each byte of a control character written \xNN; a backslash doubled when `double_backslash` (DisplayName has already done that for invalid text).
std::string EscapeControls(const std::string& text, bool double_backslash) {
  static const char kHex[] = "0123456789abcdef";
  std::string shown;
  for (size_t i = 0; i < text.size();) {
    unsigned code = 0;
    const size_t length = FormatCharLength(text, i, &code);
    if (length > 0 && PartOfEmoji(text, i, code, length)) {
      shown.append(text, i, length);
      i += length;
      continue;
    }
    if (length == 0) {
      if (double_backslash && text[i] == '\\') shown += "\\\\";
      else shown += text[i];
      ++i;
      continue;
    }
    for (size_t k = 0; k < length; ++k) {
      const unsigned char c = static_cast<unsigned char>(text[i + k]);
      shown += "\\x";
      shown += kHex[c >> 4];
      shown += kHex[c & 0xF];
    }
    i += length;
  }
  return shown;
}
}  // namespace

std::string EscapeJsonFormatChars(const std::string& json) {
  std::string out;
  static const char kHex[] = "0123456789abcdef";
  auto escape = [&](unsigned code) {
    out += "\\u";
    for (int shift = 12; shift >= 0; shift -= 4) out += kHex[(code >> shift) & 0xF];
  };
  for (size_t i = 0; i < json.size();) {
    unsigned code = 0;
    const size_t length = FormatCharLength(json, i, &code);
    if (length == 0 || code < 0x20) {
      out += json[i];
      i += 1;
      continue;
    }
    if (code > 0xFFFF) {
      const unsigned v = code - 0x10000;
      escape(0xD800 + (v >> 10));
      escape(0xDC00 + (v & 0x3FF));
    } else {
      escape(code);
    }
    i += length;
  }
  return out;
}

std::string ShownName(const std::string& text) {
  if (!ValidUtf8(text)) return EscapeControls(DisplayName(text), false);
  if (!HasControl(text)) return text;
  return EscapeControls(text, true);
}

std::string DisplayName(const std::string& text) {
  if (ValidUtf8(text)) return text;
  static const char kHex[] = "0123456789abcdef";
  std::string shown;
  for (size_t i = 0; i < text.size();) {
    // Take the longest valid sequence starting here, if there is one.
    size_t length = 0;
    for (size_t candidate = 1; candidate <= 4 && i + candidate <= text.size(); ++candidate) {
      if (ValidUtf8(text.substr(i, candidate))) {
        length = candidate;
        break;
      }
    }
    if (length > 0) {
      const std::string piece = text.substr(i, length);
      if (piece == "\\") shown += "\\\\";
      else shown += piece;
      i += length;
    } else {
      const unsigned char c = static_cast<unsigned char>(text[i]);
      shown += "\\x";
      shown += kHex[c >> 4];
      shown += kHex[c & 0xF];
      ++i;
    }
  }
  return shown;
}

std::string Join(const std::string& folder, const std::string& name) {
  if (folder.empty()) return name;
  if (folder.back() == '/') return folder + name;
  return folder + "/" + name;
}

}  // namespace crescent::fs
