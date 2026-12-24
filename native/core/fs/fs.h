// Copyright 2026 Crescent Authors. MIT License.
// Everything the command-line tool and the browser's sync file code ask of the file system goes through this file (and, for the config folder, read_regular_file.h), and nothing else in native/core/cli calls std::filesystem or POSIX for it. Every
// question has one of three answers: present (with what it is), absent (the file system said ENOENT or ENOTDIR, and nothing else), or an error (the errno). A caller
// never turns an error into "absent" or "present": it reports the path and the reason and the command exits 1 (3 for the config folder itself). A listing that stops
// half-way is an error, not a shorter list.
//
// POSIX only (macOS and Linux; neither the tool nor this layer is built for Windows). It mirrors what the browser's half does for the config folder
// (chromium/crescent/read_regular_file.*), so that a file that loads in the browser loads here, and a pipe or a link to nowhere is told apart without waiting on it.
//
// For tests, a fault hook (see ScopedFaults) can make the Nth call, or every call on a named path, fail with an errno of the test's choice. The hook is compiled in
// only where CRESCENT_FS_FAULTS is defined, which is the CMake object library crescent_fs_faults (carried only by the fs, cli and control test executables) and the GN fs_core of a build that is not an official one (an inert hook, for the smokes). A release is an official build, and the plain CMake library and the `crescent` tool have none, so there every call to it is gone.
#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace crescent::fs {

// ---- Faults, for tests ----

// Called before each file system call with the call's name ("lstat", "stat", "open", "read", "opendir", "readdir", "readlink", "symlink", "unlink", "rmdir", "chmod", "access",
// "realpath", "mkdir", "openat", "fstatat", "rename", "fstat", and, for WriteNewFile, "write" before each write(2) and "fsync" before the flush, and "truncate" for AppendToEntry) and its path (an entry of an open folder is the folder's path joined with the entry's name). Returns 0 to let the call
// happen, or an errno to make it fail with.
using FaultHook = std::function<int(const std::string& op, const std::string& path)>;
// What a hook may answer to "fsync" too: nothing is flushed, and the call goes on as if it were. For a test that makes many thousand small files.
inline constexpr int kFlushedForTesting = -1;

// While one of these lives, the hook (which must outlive it) sees every call. Run makes one from Context::fs_fault. Without CRESCENT_FS_FAULTS it does nothing, and
// FaultsAvailable() says so, so that a test of faults can stop at once instead of passing for want of any.
bool FaultsAvailable();

class ScopedFaults {
 public:
  explicit ScopedFaults(const FaultHook* hook);
  ~ScopedFaults();
  ScopedFaults(const ScopedFaults&) = delete;
  ScopedFaults& operator=(const ScopedFaults&) = delete;

 private:
  [[maybe_unused]] const FaultHook* before_ = nullptr;
};

// The words for an errno ("Permission denied").
std::string ErrnoText(int code);
// Not an errno: what ReadEntry puts in *error (with kFailed) for a file that is not what fstat said when its read ended. ErrnoText says it in words.
inline constexpr int kChangedWhileRead = 1 << 20;

// ---- Reading a file ----

enum class ReadOutcome { kOk, kAbsent, kNotRegular, kTooLarge, kFailed };

// Reads a regular file of at most `max_bytes`. A link is followed. The file is opened without blocking and looked at with fstat on the open descriptor, so a pipe
// that took the file's place is never waited on. kAbsent is only ENOENT or ENOTDIR; kFailed is any other error, with its errno in *error (when given).
ReadOutcome ReadRegularFile(const std::string& path, size_t max_bytes, std::string* out, int* error = nullptr);
// The same for a file of ours: a link at the end is never followed (it fails, with ELOOP, as an error: not absent), and a file with more than one name is
// kNotRegular. For a file whose bytes a person's other tools may have put elsewhere (a marker, say), where reading through a link would answer for another file.
ReadOutcome ReadOwnRegularFile(const std::string& path, size_t max_bytes, std::string* out, int* error = nullptr);

// Whether two regular files hold the same bytes, read to the end with every read checked: a read that fails is an error, never the end of the file (a comparison that took
// a failed read for the end would call two different files the same). Links are followed, as ReadRegularFile does; anything that is not a regular file, or a file over
// `max_bytes`, is an error too. kError says nothing about whether they are the same; *error (when given) is the errno, or 0 for "not a regular file" and "too large".
enum class Comparison { kSame, kDifferent, kError };
Comparison CompareRegularFiles(const std::string& a, const std::string& b, size_t max_bytes, int* error = nullptr);

// ---- Moving ----

// Renames `from` to `to` with rename(2) and nothing else: no copy and delete when they are on different file systems (that fails, with EXDEV, and nothing is changed),
// no looking at what is there. A file is replaced atomically; a folder only over an empty one. Returns 0 or the errno. The fault hook sees "rename" with `from`.
int Rename(const std::string& from, const std::string& to);

// ---- Writing a new file ----

// Makes a file that nothing had the name of (O_EXCL, and a link at the end is never followed), with `mode` less the umask, writes `text` whole and flushes it. Returns 0 or the
// errno of the first call that failed. *made (when given) says whether the file was created: a failed write after that leaves the file there, and only the caller may remove it;
// a call that did not create it (EEXIST, say) never touches what is at the path. The fault hook sees "open", then "write" before each write(2), then "fsync", all with `path`.
int WriteNewFile(const std::string& path, unsigned mode, const std::string& text, bool* made = nullptr);

// ---- What a path is ----

// kInaccessible is the error answer: something stopped the path from being looked at (a parent folder that cannot be searched, say); the errno is in *error.
// It is not "absent".
enum class PathKind { kAbsent, kFile, kFolder, kLink, kOther, kInaccessible };
// Who owns a folder or an entry of one, its permission bits (07777), and whether it is a socket (PathKind has no kind of its own for one: it is kOther). It is
// asked of an open folder (below), never of a path, so that what was checked is what is used.
struct Ownership {
  unsigned mode = 0;
  unsigned long owner = 0;
  bool socket = false;
};
// Without following a link at the end (lstat). *hard_links (when given) is the number of names the file has (st_nlink), 0 when the answer is not kFile or
// another kind that was looked at.
PathKind KindOf(const std::string& path, int* error = nullptr, unsigned long* hard_links = nullptr);
// Following links (stat): a link to a folder is a folder, and a link to nowhere is absent.
PathKind FollowedKindOf(const std::string& path, int* error = nullptr);
// Whether this user could write to the file (access(2) with W_OK). *error is set (and false returned) when the answer could not be had; a plain "no" (permission
// denied, a read-only file system) is not an error.
bool IsWritable(const std::string& path, int* error);
// The real path with every link resolved; empty, with the errno in *error, when there is none.
std::string Canonical(const std::string& path, int* error = nullptr);
// Which folder is at the path now (device and inode); empty, with the errno in *error, when there is none: a folder that was swapped for another is another.
std::string FolderIdentity(const std::string& path, int* error = nullptr);

// ---- Listing ----

// What a listing found. `error` is not 0 when it could not be made whole (the folder could not be opened, or a read failed after some names): `names` is then only
// what was seen before, and must not be used as the list. `absent` is set (with error 0) by ListFolders for a path that is not there.
struct Listing {
  std::vector<std::string> names;
  int error = 0;
  bool cut_short = false;  // ListFolders: there were more than `limit` entries
  bool absent = false;
};
// Every entry of `path`, folders, files and links alike, in byte order. A path that is not there is an error (ENOENT): look at it first if absence is fine.
Listing ListEntries(const std::string& path);
// The names of the folders in `path` (a link to a folder counts as one; a link to nowhere is not one), the first `limit` entries in directory order looked at.
// A path that is not there, or not a folder, is absent (no error); a link to nowhere is an error. An entry that cannot be looked at is an error.
Listing ListFolders(const std::string& path, size_t limit);
// The same, with every entry's name, files and folders alike.
Listing ListEntries(const std::string& path, size_t limit);

// Whether a folder can be listed, and why not: kOk, kMissing (not there, or a link that leads nowhere is told apart by KindOf), kNotFolder, kDenied or kFailed.
enum class FolderAccess { kOk, kMissing, kNotFolder, kDenied, kFailed };
FolderAccess ProbeFolder(const std::string& path, int* error = nullptr);

// ---- Working inside one folder through its open descriptor ----
// For code that changes things: every call names an entry of this folder, never a path, so a link swapped in above it after the folder was opened cannot redirect
// the call.
enum class OpenResult { kOk, kMissing, kLink, kNotFolder, kDenied, kFailed };

// Which file or folder it is, whatever it is called or reached by: the volume and the number on it. Two paths that come to the same Identity are one file, also when
// they differ in case, in composed and decomposed letters (APFS), or by a link, a bind mount or a hard-linked name.
struct Identity {
  unsigned long long device = 0;
  unsigned long long inode = 0;
  bool operator==(const Identity&) const = default;
  auto operator<=>(const Identity&) const = default;
};
// Of the file or folder at `path`, a link at the end followed (stat). False, with the errno in *error, when there is none.
bool IdentityOf(const std::string& path, Identity* identity, int* error = nullptr);

// What a stat says of an entry that a fingerprint of a folder is made of.
struct EntryStat {
  unsigned long long device = 0;
  unsigned long long size = 0;
  unsigned long long inode = 0;
  long long modified_ns = 0;  // nanoseconds since the epoch
  long long changed_ns = 0;
};

class Folder {
 public:
  Folder() = default;
  Folder(const Folder&) = delete;
  Folder& operator=(const Folder&) = delete;
  Folder(Folder&& other) noexcept : fd_(other.fd_), path_(std::move(other.path_)) { other.fd_ = -1; }
  Folder& operator=(Folder&& other) noexcept;
  ~Folder();

  // Opens `components` one below the other under `base` (which is opened as given, links followed: it is the person's home). No component may be a link: the first
  // that is gives kLink with its index in *failed_at, a file in the way gives kNotFolder. A missing component is made (with `mode`) when `create`, else kMissing.
  // The errno of a failure is in *error (when given).
  static Folder OpenBelow(const std::string& base, const std::vector<std::string>& components, bool create, OpenResult* result, size_t* failed_at,
                          unsigned mode = 0755, int* error = nullptr);
  // Opens the folder at `path` itself: a link there is not followed (kLink), whatever trailing slashes are written. Links above it are followed. With
  // `follow_link` a link at the end is followed too, for a folder that a person chose and may keep elsewhere (a dotfile manager's link): it is then opened once, and
  // everything after that is asked of the open descriptor, so what it leads to afterwards does not matter.
  static Folder Open(const std::string& path, OpenResult* result, int* error = nullptr, bool follow_link = false);

  bool ok() const { return fd_ >= 0; }
  // 0, or the errno, when this folder (the very one that is open) cannot be read and looked into by this process: opening it for reading is not enough, a folder without
  // the search permission lists its names but cannot be looked into. The same question ProbeFolder asks of a path, asked of the descriptor.
  int Access() const;
  // Who owns this folder and its bits, taken with fstat from the open descriptor: of the very folder the other calls look in. False, with the errno in *error.
  bool Own(Ownership* ownership, int* error = nullptr) const;
  // Kind (below) with the owner and the bits of the entry, which are filled only when it could be looked at.
  PathKind OwnershipOfEntry(const std::string& name, Ownership* ownership, int* error = nullptr) const;
  // fs::ReadOwnRegularFile of an entry, opened from this folder's descriptor (openat), so the file is in the folder that was looked at. It also says who owns
  // the file and its bits, taken with fstat from the descriptor that was read, so they are of those very bytes. For a file whose content is only to be believed
  // when nobody else could have written or read it. The caller decides; the text is returned either way.
  ReadOutcome ReadOwnFile(const std::string& name, size_t max_bytes, std::string* out, int* error, Ownership* ownership) const;
  // What the entry is, not following a link (like lstat); kInaccessible, with the errno in *error, when that could not be told.
  PathKind Kind(const std::string& name, int* error = nullptr) const;
  // The link's target; none, with the errno in *error, when it could not be read.
  std::optional<std::string> ReadLink(const std::string& name, int* error = nullptr) const;
  // Every entry name, in byte order. *error is not 0 when the folder could not be listed whole.
  std::vector<std::string> Names(int* error) const;
  // The first `limit` names the folder gives (not the first in name order: a folder is read in the order it gives its entries), sorted. `*more` (when not null) is true when
  // there was at least one more, which is not read; so a folder of any size costs at most limit + 1 reads.
  std::vector<std::string> NamesUpTo(size_t limit, bool* more, int* error) const;
  // Opens the folder `name` of this folder (openat), never following a link: one there gives kLink, a file kNotFolder. *error (when given) is the errno.
  Folder OpenChild(const std::string& name, OpenResult* result, int* error = nullptr) const;
  // Makes the folder `name` (mkdirat). Returns 0 or the errno; EEXIST when anything is there already, a link included.
  int MakeFolder(const std::string& name, unsigned mode) const;
  // fs::WriteNewFile for an entry of this folder: openat with O_CREAT, O_EXCL and O_NOFOLLOW. Returns 0 or the errno; *made as WriteNewFile says.
  int WriteNewFile(const std::string& name, unsigned mode, const std::string& text, bool* made = nullptr) const;
  // Reads the regular file `name` of this folder, never through a link (O_NOFOLLOW), from the descriptor it fstat-ed. *hard_links says how many names the file has and
  // *size its size, both set as soon as the file is known to be a regular one (also for kNotRegular and kTooLarge). A file with more names than one is refused before a
  // byte of it is read (kNotRegular, *hard_links above 1): another name may lead to bytes that are someone else's. kNotRegular too for anything else, a link included
  // (that is an error here, as for ReadOwnFile, unless it is not there at all: kAbsent). The read is strict: the bytes must be as many as fstat said, and a second fstat of
  // the same descriptor must say the same size, modification time and identity, else the file changed while it was read: kFailed with *error kChangedWhileRead, no bytes. kTooLarge is a file that is over the limit by its size, or that grew over it
  // while it was read (then *size is what it was before, and the bytes are not given): either way the file is not read whole.
  ReadOutcome ReadEntry(const std::string& name, size_t max_bytes, std::string* out, int* error, unsigned long* hard_links, unsigned long long* size) const;
  // ReadEntry, and who owns the file and what its permission bits (with setuid, setgid and sticky) are, taken with fstat from the descriptor that was read, so they are of
  // those very bytes. `ownership` is set whenever the file could be opened, also for kNotRegular and kTooLarge.
  ReadOutcome ReadEntryOwned(const std::string& name, size_t max_bytes, std::string* out, int* error, unsigned long* hard_links, unsigned long long* size,
                             Ownership* ownership) const;
  // Makes the new name `to` for the file `from` (linkat; a link at `from` is not followed). EEXIST when anything is at `to`: nothing is ever overwritten.
  int LinkEntry(const std::string& from, const std::string& to) const;
  // Renames `from` to `to` only when nothing is at `to` (renameatx_np with RENAME_EXCL on macOS, renameat2 with RENAME_NOREPLACE on Linux; where the system or the file
  // system has neither, a link and then removing `from`). EEXIST, with `from` as it was, when something is at `to`. Returns 0 or the errno. *both (when given): `to` is there and
  // `from` could not be removed, so the file has both names; the answer is then 0. Without `both` it is the errno of that removal, and `to` is there all the same. The fault hook sees
  // "rename" with the path of `from`, and after an ENOTSUP "link" and "unlink" with it.
  int RenameEntryNoReplace(const std::string& from, const std::string& to, bool* both = nullptr) const;
  // The same in the one step or not at all: ENOTSUP, with nothing done, where the system or the file system has no such rename. The fault hook sees "rename".
  int RenameEntryExclusive(const std::string& from, const std::string& to) const;
  // Swaps the entries `a` and `b` of this folder in one step (renameatx_np with RENAME_SWAP on macOS, renameat2 with RENAME_EXCHANGE on Linux): afterwards `a` is what `b`
  // was and `b` is what `a` was, and no moment has either name missing. Both must exist. Returns 0 or the errno; ENOTSUP when this system or file system cannot (no
  // fallback is made: the only other way to do it is two renames, which can lose a file). The fault hook sees "exchange" with the path of `a`.
  int ExchangeEntries(const std::string& a, const std::string& b) const;
  // ExchangeEntries for `a` of this folder and `b` of `other`: still one step. EXDEV when they are on two volumes. The fault hook sees "exchange" with the path of `a`.
  int ExchangeWith(const std::string& a, const Folder& other, const std::string& b) const;
  // RenameEntryExclusive from this folder into `other`: one step, never over anything (EEXIST), ENOTSUP where there is no such rename, EXDEV for two volumes.
  int MoveEntryTo(const std::string& from, const Folder& other, const std::string& to) const;
  // fs::WriteNewFile for an entry of this folder, with exactly `mode` (07777; the umask does not apply) set on the descriptor after the bytes are written and before the
  // flush, so the file is flushed with the bits it will keep. With `to_drive` the flush goes as far as Flush's. The fault hook sees "open", "write", "chmod" and "fsync".
  int WriteNewFileWithMode(const std::string& name, unsigned mode, const std::string& text, bool* made = nullptr, bool to_drive = false) const;
  // Adds `text` to the regular file `name` of this folder at the offset `at`, for a file of ours that only grows (native/core/config/config_history.cc). What is after `at` goes
  // first: it is what an earlier call left that did not end. The bytes before `at` are never touched. Nothing is done, with EINVAL, when the file is shorter than `at`, is no regular
  // file or has a second name; a link is not followed (ELOOP). Then the file is flushed. Returns 0 or the errno of the first call that failed: any part of `text`, or all of it, may be in the file
  // then (*started, when given, is false when the file is as it was). Not atomic: a reader sees the old end, a part of `text`, or all of it. The fault hook sees "open", "fstat", "truncate" (only
  // when something is cut), "write" before each write and "fsync". With `expected` the file has to be the one that StatOfEntry said that of, not changed since, else nothing is done:
  // ESTALE. `after` is what the file is when all is written, asked of the same descriptor ("fstat" once more).
  int AppendToEntry(const std::string& name, unsigned long long at, const std::string& text, const EntryStat* expected = nullptr, EntryStat* after = nullptr, bool* started = nullptr) const;
  // Copies the ACL and the extended attributes of the file `from` to the file `to`, both entries of this folder, where this system can in one call (macOS: fcopyfile
  // with COPYFILE_ACL | COPYFILE_XATTR). *copied says whether it did; Linux copies nothing (no one call does both). Returns 0 or the errno of the copy; a failure leaves
  // `to` as written, and the caller decides whether it matters.
  int CopyAttributes(const std::string& from, const std::string& to, bool* copied) const;
  int CopyAttributesTo(const std::string& from, const Folder& other, const std::string& to, bool* copied) const;  // `to` is an entry of `other`
  // The identity of this very folder (fstat of the descriptor), then of its parent, and its parent's, to the root, each found by opening ".." from the one before: no
  // name is looked up, so what a link or a case does to a path does not matter. At most 512. False, with the errno in *error, when a step failed.
  bool Lineage(std::vector<Identity>* chain, int* error = nullptr) const;
  // The identity of this very folder alone; none when it could not be asked. The fault hook sees "fstat".
  std::optional<Identity> Id() const;
  // Where this very folder is now, in full and with no link in it, asked of the descriptor: not the path it was opened by, which may lead elsewhere since. Empty when the
  // system cannot say, or when the answer does not lead to this folder.
  std::string PathNow() const;
  // Each returns 0 or the errno. Symlink refuses to replace anything: it fails with EEXIST.
  int Symlink(const std::string& target, const std::string& name) const;
  // Sets the permission bits of a link itself (not of what it points to). Where the system has no such thing (Linux), that is not an error: 0.
  int SetLinkMode(const std::string& name, unsigned mode) const;
  int Unlink(const std::string& name) const;
  // Flushes this very folder, so that the names in it (a rename or an exchange made before) are on the disk. Returns 0 or the errno; ENOTSUP when this file system cannot flush a
  // folder, whatever it calls that: nothing is known of the names then, and the caller decides what that means. On macOS the drive too is asked to write what it holds (F_FULLFSYNC,
  // which costs milliseconds): with fsync alone it may write a later change first. Where that is not supported it is fsync. The fault hook sees "fsync" with the folder's path, and on
  // macOS then "fullfsync".
  int Flush() const;
  // Takes the lock of this very folder (flock on its descriptor), for one process at a time, without waiting: EWOULDBLOCK when another one has it. It is let go when this object goes, or
  // the process ends however it ends, so there is no stale one. It keeps out only those who ask for it, and nothing is written. Returns 0 or the errno. The fault hook sees "flock".
  int TryLock() const;
  // Removes the empty folder `name` of this folder (unlinkat with AT_REMOVEDIR); a link or a file there is not removed (ENOTDIR). The fault hook sees "rmdir".
  int RemoveFolder(const std::string& name) const;
  // Sets the permission bits (07777) of the file or folder `name` of this folder, never of a link (the entry is opened with O_NOFOLLOW: a link fails with ELOOP). Returns 0 or
  // the errno. The umask does not apply. The fault hook sees "chmod".
  int SetEntryMode(const std::string& name, unsigned mode) const;
  // Sets the permission bits of this very folder (fchmod on the open descriptor). Returns 0 or the errno. The fault hook sees "chmod".
  int SetOwnMode(unsigned mode) const;
  // Renames the entry `from` of this folder to `to`, also of this folder (renameat): no path is looked up, so a link put above this folder after it was opened leads nowhere. A
  // folder is replaced only when it is empty. Returns 0 or the errno. The fault hook sees "rename" with the path of `from`.
  int RenameEntry(const std::string& from, const std::string& to) const;
  // What the entry `name` of this folder is, without following a link, with what a change of it would change: its size, its inode, and its modification and change times to the
  // nanosecond (where the file system keeps them). kInaccessible, with the errno in *error, when it could not be looked at.
  PathKind StatOfEntry(const std::string& name, EntryStat* stat, int* error = nullptr) const;

 private:
  Folder(int fd, std::string path) : fd_(fd), path_(std::move(path)) {}
  std::string Entry(const std::string& name) const;
  int fd_ = -1;
  std::string path_;
};

// Names and paths come from the file system as bytes, and need not be valid UTF-8 (JSON and a terminal cannot carry them, and two different names must never come out
// the same). ValidUtf8 says whether text is; DisplayName is the text unchanged when it is, else each byte that is not part of a valid sequence written \xNN (and a
// backslash \\). It is for showing only, never for making a path to act on.
bool ValidUtf8(const std::string& text);
std::string DisplayName(const std::string& text);
// Whether valid UTF-8 text holds a character a terminal does not show as itself: C0 and C1 controls, DEL, line separators, the bidirectional marks and
// overrides, and every default-ignorable code point (zero-width spaces, soft hyphen, variation selectors). Such a name could be shown as another one, so it never gets a remove line. ShownName is DisplayName with each byte of such a character
// written \xNN, for showing only; the joiners, variation selectors and tags inside an emoji sequence (👩‍💻, ❤️, 1️⃣, a subdivision flag) are left as they are
// there, since a terminal draws them as one emoji. HasControl still counts them.
bool HasControl(const std::string& text);
// The length in bytes of such a character starting at text[i] (with its code point in *code), or 0 when the character there is an ordinary one.
size_t FormatCharLength(const std::string& text, size_t i, unsigned* code);
std::string ShownName(const std::string& text);
// JSON text with every such character above U+001F (DEL, C1, bidirectional marks, default-ignorables) written \uXXXX; C0 controls are left to the JSON
// writer, which already escapes them. Such characters can only stand inside JSON strings, so this is safe on a whole document, and the decoded values are unchanged.
std::string EscapeJsonFormatChars(const std::string& json);

// Joins with '/' (a path that is already absolute is made by the caller).
std::string Join(const std::string& folder, const std::string& name);

}  // namespace crescent::fs
