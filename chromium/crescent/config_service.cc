// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/config_service.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

#include "base/auto_reset.h"
#include "base/command_line.h"
#include "base/containers/span.h"
#include "base/environment.h"
#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_path_watcher.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/functional/bind.h"
#include "base/functional/function_ref.h"
#include "base/functional/callback_helpers.h"
#include "base/hash/sha1.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/memory/stack_allocated.h"
#include "base/no_destructor.h"
#include "base/path_service.h"
#include "base/rand_util.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/synchronization/lock.h"
#include "base/task/bind_post_task.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "build/build_config.h"
#include "crescent/command_file_entries.h"
#if !BUILDFLAG(IS_WIN)
#include "crescent/config_history.h"
#include <native/core/fs/fs.h>
#endif
#include "crescent/live_folder_file_entries.h"
#include "crescent/menu_file_entries.h"
#include "crescent/rules_file.h"
#include "crescent/mods_folder_stamp.h"
#include "crescent/themed_service.h"
#include "crescent/themed_stamp.h"
#include "crescent/file_settings.h"
#include "crescent/hook_events.h"
#include "crescent/hook_files.h"
#include "crescent/script_runner.h"
#include "crescent/script_widgets.h"
#include "crescent/link_file_routes.h"
#include "crescent/mode_pref.h"
#include "crescent/program_files.h"
#include "crescent/read_regular_file.h"
#include "crescent/safe_mode.h"
#include "crescent/theme_files.h"
#include "crescent/theme_save.h"
#include <native/core/config/downloads_map.h>
#include <native/core/config/keybindings_lines.h>
#include <native/core/config/keybindings_map.h>
#include <native/core/config/keybindings_page.h>
#include <native/core/config/links_map.h>
#include <native/core/config/migrations.h>
#include <native/core/config/boost_files.h>
#include <native/core/config/boost_write.h>
#include <native/core/config/zap_css.h>
#include "net/base/registry_controlled_domains/registry_controlled_domain.h"
#include <native/core/config/mod_manifest.h>
#include <native/core/config/mod_panel_ids.h>
#include <native/core/config/pages_map.h>
#include <native/core/config/pages_schedule.h>
#include <native/core/config/places.h>
#include <native/core/config/reset.h>
#include <native/core/config/settings_map.h>

#if BUILDFLAG(IS_POSIX)
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include "base/files/scoped_file.h"
#include "base/posix/eintr_wrapper.h"
#include "crescent/config_entries.h"
#include "crescent/config_sync_files.h"
#include <native/core/sync/entry_files.h>
#include <native/core/sync/entry_host.h>
#include <native/core/sync/providers/openssl_crypto.h>
#endif

#if BUILDFLAG(IS_LINUX) || BUILDFLAG(IS_CHROMEOS)
#include <sys/syscall.h>
#include <sys/xattr.h>
#endif

#if BUILDFLAG(IS_MAC)
#include <copyfile.h>
#include <sys/acl.h>
#include <sys/time.h>
#include <sys/xattr.h>
#endif

#if BUILDFLAG(IS_WIN)
#include <windows.h>

#include <aclapi.h>

#include "base/win/access_token.h"
#include "base/win/scoped_handle.h"
#include "base/win/sid.h"
#endif

#if BUILDFLAG(IS_MAC)
#include <CoreFoundation/CoreFoundation.h>

#include "base/apple/bundle_locations.h"
#include "base/apple/foundation_util.h"
#include "base/strings/sys_string_conversions.h"
#endif

namespace crescent {

namespace {

// Edits are read after this long without another change, but never later than this after the first change of a burst.
constexpr base::TimeDelta kLongestWait = base::Seconds(2);
// A watcher that cannot start (the system's watch limit, a failed stream) is tried again after this.
constexpr base::TimeDelta kWatchRetry = base::Seconds(5);
// The platform's watch begins a moment after it is asked for (on macOS its stream is made on another thread): an edit made in that moment is never reported.
// Once, this long after the start, the files are looked at again (a fingerprint each; nothing is read or published unless something changed).
constexpr base::TimeDelta kStartupRecheck = base::Seconds(1);
#if BUILDFLAG(IS_WIN)
// How often the folders that theme links lead to are asked whether they are still the same ones (LookAtLinkedFolders).
constexpr base::TimeDelta kLinkedFolderLook = base::Seconds(5);
#endif
// A theme swap that was seen half done (no colors.toml in Omarchy's current theme) is looked at again after this; a colors.toml still missing then is missing.
constexpr base::TimeDelta kSwapWait = base::Seconds(1);
// On macOS a new recursive watcher first reads back what happened since it was asked for, and holds every event until that is done; it then calls, even when
// nothing happened. Now and then this takes some 20 seconds. So until such a watcher has called, the folders are looked at again this often, and after
// kUnheardQuickLooks of those every kWatchRetry. That first call says only that the replay is over, not that later events come quickly (kLook).
constexpr base::TimeDelta kUnheardLook = base::Seconds(1);
constexpr int kUnheardQuickLooks = 60;
// A local/ that is a link or a junction is looked at this often (Worker::OnLocalLook): no watcher can be relied on to see where it leads change.
constexpr base::TimeDelta kLocalLook = base::Seconds(2);
#if BUILDFLAG(IS_MAC)
// macOS's folder events (FSEvents) can come seconds or minutes after an edit, or never, on a computer whose fseventsd is slow (busy with builds or syncing). So
// for as long as the service runs, the config files' fingerprints are also looked at this often. Themes and hooks have the folder events only.
constexpr base::TimeDelta kLook = base::Seconds(1);
// A mods/ that the stamp could not look at whole (more entries than its budget, or deeper than its walk) cannot say that nothing changed: the mods service is told at most this
// often, so that it reads the mods it tracks again by name (at most a few hundred folders).
constexpr base::TimeDelta kPartialModsRecheck = base::Seconds(10);
#endif
// Either look is put off while a file it would read was written within the quiet moment (it may be half written), this many times at most.
constexpr int kUnheardPutOffs = 10;
// The shortcut move's record: two hashes, a flag and the bounded sentences (config::kMaxMoveNotes), however JSON escapes them.
constexpr size_t kMaxMoveRecordBytes = 128 * 1024;
std::atomic<int> g_reloads{0};  // ConfigService::ReloadsForTesting
std::atomic<int> g_unwatched_reloads{0};  // ConfigService::UnwatchedReloadsForTesting
std::atomic<bool> g_hold_back_watchers{false};  // ConfigService::HoldBackWatchersForTesting
std::atomic<int> g_unheard_watchers{0};  // ConfigService::AllWatchersHeardForTesting
std::atomic<int> g_unheard_reloads{0};   // ConfigService::UnheardReloadsForTesting
std::atomic<bool> g_hold_back_looks{false};  // ConfigService::HoldBackLooksForTesting
std::atomic<bool> g_hold_back_local_look{false};  // ConfigService::HoldBackLocalLookForTesting
std::atomic<int> g_local_watches{0};              // ConfigService::LocalWatchesForTesting
std::atomic<int> g_local_watch_events{0};         // ConfigService::LocalWatchEventsForTesting
std::atomic<int> g_local_watch_tries{0};          // ConfigService::LocalWatchTriesForTesting
std::atomic<bool> g_fail_local_watch{false};      // ConfigService::FailLocalWatchForTesting
std::atomic<int> g_local_watch_retries{0};        // ConfigService::LocalWatchRetriesForTesting
std::atomic<int> g_local_look_reloads{0};         // ConfigService::LocalLookReloadsForTesting
std::atomic<int> g_local_looks{0};                // ConfigService::LocalLooksForTesting
std::atomic<bool> g_fail_local_reads{false};      // ConfigService::FailLocalReadsForTesting
std::atomic<bool> g_hide_change_times{false};     // ConfigService::HideChangeTimesForTesting
std::atomic<int> g_keys_text_looks{0};            // ConfigService::KeybindingsTextLooksForTesting
std::atomic<bool> g_fail_local_lookups{false};    // ConfigService::FailLocalLookupsForTesting

// What ConfigService::AfterNextReadsForTesting is to run, once, in the next reload's gap between its reads and the tidying that follows.
base::Lock& AfterReadsLock() {
  static base::NoDestructor<base::Lock> lock;
  return *lock;
}
base::OnceClosure& AfterReadsHook() {
  static base::NoDestructor<base::OnceClosure> hook;
  return *hook;
}
void RunAfterReadsHook() {
  base::OnceClosure hook;
  {
    base::AutoLock hold(AfterReadsLock());
    hook = std::move(AfterReadsHook());
  }
  if (hook) std::move(hook).Run();
}
std::atomic<int> g_theme_watch_events{0};  // ConfigService::ThemeWatchEventsForTesting

// A platform watcher that knows whether it has been heard from (kUnheardLook).
class HeardWatcher {
 public:
  HeardWatcher() = default;
  HeardWatcher(const HeardWatcher&) = delete;
  HeardWatcher& operator=(const HeardWatcher&) = delete;
  ~HeardWatcher() { SetUnheard(false); }

  bool Watch(const base::FilePath& path, base::FilePathWatcher::Type type, base::FilePathWatcher::Callback callback) {
    callback_ = std::move(callback);
    path_ = path;
    if (!watcher_.Watch(path, type, base::BindRepeating(&HeardWatcher::OnEvent, base::Unretained(this)))) return false;
#if BUILDFLAG(IS_MAC)
    SetUnheard(type == base::FilePathWatcher::Type::kRecursive);
#endif
    return true;
  }
  bool unheard() const { return unheard_; }
  // Once for a watcher that is still not heard from when the looking for it slows down.
  void LogStillUnheard() {
    if (!unheard_ || logged_) return;
    logged_ = true;
    LOG(WARNING) << "Crescent config: nothing yet from the watcher of " << path_.AsUTF8Unsafe() << "; it is now looked at every few seconds";
  }

 private:
  void SetUnheard(bool unheard) {
    if (unheard != unheard_) g_unheard_watchers += unheard ? 1 : -1;
    unheard_ = unheard;
  }

  void OnEvent(const base::FilePath& path, bool error) {
    if (g_hold_back_watchers) return;
    SetUnheard(false);
    // A copy: the callback may drop this watcher.
    const base::FilePathWatcher::Callback callback = callback_;
    callback.Run(path, error);
  }

  base::FilePathWatcher::Callback callback_;
  base::FilePath path_;
  bool unheard_ = false;
  bool logged_ = false;
  base::FilePathWatcher watcher_;  // last, so it is gone before what it calls
};

// ---- What the file system shows ----

// Whether something is there. "Unreadable" is every answer that is not a plain yes or no: a permission error, a folder that is a dangling link (an unmounted
// volume), a link to nowhere, something where a folder should be. It is never "the person deleted the file", so it keeps the last good values.
enum class Presence { kAbsent, kPresent, kUnreadable };
enum class Kind { kRegular, kDirectory, kOther };  // kOther: a pipe, a socket, a device. Reading one can block for ever, so none is ever opened.

// What the file system shows of one user file. Two equal fingerprints mean the file need not be read again; the write path compares one taken before it read
// the file with one taken right before it replaces it.
struct Fingerprint {
  Presence presence = Presence::kAbsent;
  bool is_link = false;
  Kind kind = Kind::kRegular;
  int64_t size = 0;
  int64_t modified = 0;  // the write time as the system keeps it: nanoseconds since 1970 here, ticks of 100 ns since 1601 on Windows (never converted)
  int64_t changed_ns = 0;  // the inode's change time: moves with a rename over the file, a chmod, a link swap
  uint64_t inode = 0;
  uint64_t inode_high = 0;  // Windows: the other half of the 128-bit id that ReFS needs
  uint64_t device = 0;
  uint64_t names = 1;  // the link count: over 1 for a file with a hard link somewhere
  base::FilePath link_target;
  bool folder_unreachable = false;  // nothing was found because the folder around the file leads nowhere, so nothing is known of the file
  bool lookup_failed = false;  // the lookup failed for a reason that says nothing of the file (an I/O error, a lock): it may be what it was, and is looked at again
  bool operator==(const Fingerprint&) const = default;
};

// What the file system knows a file or folder by: its volume and file number, 128 bits wide where the system gives that (ReFS needs it).
struct FileIdentity {
  uint64_t volume = 0;
  uint64_t low = 0;
  uint64_t high = 0;
  bool operator==(const FileIdentity&) const = default;
};
using FolderIdentity = FileIdentity;

// A second name for the same file, kept by somebody else (a dotfile manager that uses hard links): replacing the file would leave them with the old one.
bool HardLinked(const Fingerprint& f) { return f.presence == Presence::kPresent && !f.is_link && f.kind == Kind::kRegular && f.names > 1; }

#if BUILDFLAG(IS_POSIX)
int64_t ToNs(const timespec& t) { return static_cast<int64_t>(t.tv_sec) * 1000000000 + t.tv_nsec; }
#if BUILDFLAG(IS_MAC)
int64_t ModifiedNs(const base::stat_wrapper_t& st) { return ToNs(st.st_mtimespec); }
int64_t ChangedNs(const base::stat_wrapper_t& st) { return ToNs(st.st_ctimespec); }
#else
int64_t ModifiedNs(const base::stat_wrapper_t& st) { return ToNs(st.st_mtim); }
int64_t ChangedNs(const base::stat_wrapper_t& st) { return ToNs(st.st_ctim); }
#endif

// lstat(path) said there is nothing there. That is "absent" only when the folder around it is fine, or simply not made yet; a folder that is a dangling
// symbolic link (the volume behind it is not mounted), or that is not a folder at all, or that cannot be looked at, is a problem and not a deletion.
Presence AbsentOrProblem(const base::FilePath& folder) {
  for (base::FilePath p = folder; !p.empty(); p = p.DirName()) {
    base::stat_wrapper_t link_info;
    if (base::File::Lstat(p, &link_info) != 0) {
      if (errno == ENOENT || errno == ENOTDIR) {
        if (p.DirName() == p) break;
        continue;  // not there; maybe an outer folder is the dangling one
      }
      return Presence::kUnreadable;
    }
    base::stat_wrapper_t info;
    if (base::File::Stat(p, &info) != 0 || !S_ISDIR(info.st_mode)) return Presence::kUnreadable;  // a link to nowhere, or not a folder
    return Presence::kAbsent;  // a real folder: what is under it is simply not made yet
  }
  return Presence::kAbsent;
}

// Whether a failed lookup (errno) says nothing of the file. Only these mean there is nothing there, or that what is there leads nowhere: ENOENT and ENOTDIR for
// a name that is not there, ELOOP for links that lead round in a circle. An I/O error or any other is no word on the file, and the file is looked at again.
bool LookupFailedForNow(int error) { return error != ENOENT && error != ENOTDIR && error != ELOOP; }
#elif BUILDFLAG(IS_WIN)
// What a failed lookup says (GetLastError, right after it): only these two mean there is nothing of that name. Anything else, a denied lookup first, says
// nothing about the file.
bool NotFound(DWORD error) { return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND; }

// Whether a failed lookup says nothing of the file: not a name that is not there, and not a link that cannot be resolved. A lock, a denied lookup or an I/O error is no word on it.
bool LookupFailedForNow(DWORD error) { return !NotFound(error) && error != ERROR_CANT_RESOLVE_FILENAME; }

// A handle on the folder `path` leads to, through every junction and symbolic link; invalid when it leads to none.
// When it cannot be opened, `error` (if given) is why.
base::win::ScopedHandle OpenFolder(const base::FilePath& path, DWORD* error = nullptr) {
  base::win::ScopedHandle handle(::CreateFileW(path.value().c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                               OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
  if (error) *error = handle.is_valid() ? 0 : ::GetLastError();
  BY_HANDLE_FILE_INFORMATION information;
  if (handle.is_valid() && (!::GetFileInformationByHandle(handle.Get(), &information) || !(information.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))) {
    handle.Close();
  }
  return handle;
}

// What `handle` is known by: the 128-bit file id where the call works, else the 64-bit index that `information` holds.
FileIdentity IdentityOf(HANDLE handle, const BY_HANDLE_FILE_INFORMATION& information) {
  FILE_ID_INFO id;
  if (::GetFileInformationByHandleEx(handle, FileIdInfo, &id, sizeof(id))) {
    struct Halves {
      uint64_t low;
      uint64_t high;
    };
    const Halves halves = std::bit_cast<Halves>(id.FileId);  // FILE_ID_128 is 16 bytes
    return {id.VolumeSerialNumber, halves.low, halves.high};
  }
  return {information.dwVolumeSerialNumber, (static_cast<uint64_t>(information.nFileIndexHigh) << 32) | information.nFileIndexLow, 0};
}

// The write time in ticks of 100 ns since 1601, as the system keeps it: no conversion, which would overflow for a time in microseconds multiplied to nanoseconds.
int64_t TicksOf(const FILETIME& written) { return static_cast<int64_t>((static_cast<uint64_t>(written.dwHighDateTime) << 32) | written.dwLowDateTime); }

// As on POSIX: a folder that is a junction or a link to nowhere (the disk behind it is gone), that is not a folder, or that cannot be looked at, is a problem
// and not a deletion. A folder that is simply not made yet is not. A junction's own attributes say it is a folder, so it is opened through.
Presence AbsentOrProblem(const base::FilePath& folder) {
  for (base::FilePath p = folder; !p.empty(); p = p.DirName()) {
    const DWORD attributes = ::GetFileAttributesW(p.value().c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
      if (!NotFound(::GetLastError())) return Presence::kUnreadable;
      if (p.DirName() == p) break;
      continue;
    }
    if (!(attributes & FILE_ATTRIBUTE_DIRECTORY)) return Presence::kUnreadable;
    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) && !OpenFolder(p).is_valid()) return Presence::kUnreadable;
    return Presence::kAbsent;
  }
  return Presence::kAbsent;
}
#endif

// `path`'s own folder, not the config root: local/paths.toml lives under local/, and a local/ that points at a volume which is not there must not look like a deleted file.
Fingerprint MakeFingerprint(const base::FilePath& path) {
  Fingerprint fingerprint;
#if BUILDFLAG(IS_POSIX)
  base::stat_wrapper_t link_info;
  if (base::File::Lstat(path, &link_info) != 0) {
    const int error = errno;
    // The folder is asked about apart from the file: however the lookup failed (a local/ that links to itself fails it with ELOOP), a folder that leads
    // nowhere says nothing of the file.
    const bool nothing = error == ENOENT || error == ENOTDIR;
    fingerprint.folder_unreachable = AbsentOrProblem(path.DirName()) == Presence::kUnreadable;  // whatever `error` says
    fingerprint.presence = !fingerprint.folder_unreachable && nothing ? Presence::kAbsent : Presence::kUnreadable;
    fingerprint.lookup_failed = LookupFailedForNow(error);
    return fingerprint;
  }
  fingerprint.is_link = S_ISLNK(link_info.st_mode);
  base::stat_wrapper_t info = link_info;
  if (fingerprint.is_link) {
    base::ReadSymbolicLink(path, &fingerprint.link_target);
    if (base::File::Stat(path, &info) != 0) {  // follows the link: it points nowhere (or at something we may not look at)
      fingerprint.presence = Presence::kUnreadable;
      fingerprint.lookup_failed = LookupFailedForNow(errno);
      return fingerprint;
    }
  }
  fingerprint.presence = Presence::kPresent;
  fingerprint.kind = S_ISREG(info.st_mode) ? Kind::kRegular : S_ISDIR(info.st_mode) ? Kind::kDirectory : Kind::kOther;
  fingerprint.size = info.st_size;
  fingerprint.modified = ModifiedNs(info);
  fingerprint.changed_ns = g_hide_change_times ? 0 : ChangedNs(info);
  fingerprint.inode = info.st_ino;
  fingerprint.device = static_cast<uint64_t>(info.st_dev);
  fingerprint.names = static_cast<uint64_t>(info.st_nlink);
#elif BUILDFLAG(IS_WIN)
  WIN32_FILE_ATTRIBUTE_DATA looked;
  if (!::GetFileAttributesExW(path.value().c_str(), GetFileExInfoStandard, &looked)) {
    // Absent only when the folder around the file is a folder, or is not made yet. For local/paths.toml that folder is local/, not the config root.
    const DWORD error = ::GetLastError();
    const bool nothing = NotFound(error);
    fingerprint.folder_unreachable = AbsentOrProblem(path.DirName()) == Presence::kUnreadable;
    fingerprint.presence = !fingerprint.folder_unreachable && nothing ? Presence::kAbsent : Presence::kUnreadable;
    fingerprint.lookup_failed = LookupFailedForNow(error);
    return fingerprint;
  }
  // The file itself is asked about first: whether it is a link (any reparse point), and how many names it has.
  base::win::ScopedHandle handle(::CreateFileW(path.value().c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                               OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
  BY_HANDLE_FILE_INFORMATION by_handle;
  if (!handle.is_valid() || !::GetFileInformationByHandle(handle.Get(), &by_handle)) {
    fingerprint.presence = Presence::kUnreadable;
    fingerprint.lookup_failed = LookupFailedForNow(::GetLastError());
    return fingerprint;
  }
  fingerprint.is_link = (by_handle.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
  fingerprint.names = by_handle.nNumberOfLinks;
  if (fingerprint.is_link) {
    // As on POSIX, what is fingerprinted is what is read: the kind, size, write time and identity of what the link leads to. A link to nowhere can't be read.
    handle.Set(::CreateFileW(path.value().c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                             FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    if (!handle.is_valid() || !::GetFileInformationByHandle(handle.Get(), &by_handle)) {
      fingerprint.presence = Presence::kUnreadable;
      fingerprint.lookup_failed = LookupFailedForNow(::GetLastError());
      return fingerprint;
    }
  }
  fingerprint.presence = Presence::kPresent;
  fingerprint.kind = (by_handle.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? Kind::kDirectory : Kind::kRegular;
  fingerprint.size = static_cast<int64_t>((static_cast<uint64_t>(by_handle.nFileSizeHigh) << 32) | by_handle.nFileSizeLow);
  fingerprint.modified = TicksOf(by_handle.ftLastWriteTime);
  const FileIdentity identity = IdentityOf(handle.Get(), by_handle);
  fingerprint.device = identity.volume;
  fingerprint.inode = identity.low;
  fingerprint.inode_high = identity.high;
#endif
  return fingerprint;
}

// Whether two fingerprints are of the same place, whatever has been written there since: the same kind of thing, a link or not, leading to the same target and the
// same file. The size and the times are left out on purpose (the look at a linked local/ reads the text for those).
bool SameShape(const Fingerprint& a, const Fingerprint& b) {
  return a.presence == b.presence && a.kind == b.kind && a.is_link == b.is_link && a.link_target == b.link_target && a.device == b.device && a.inode == b.inode &&
         a.inode_high == b.inode_high && a.folder_unreachable == b.folder_unreachable;
}

// Which folder `folder` leads to, through every symbolic link and junction on the way, by what the file system knows it by; zeros when it leads to none. `unsure` is
// set when the lookup failed for a reason that says nothing of where it leads (an I/O error of a network share): the zeros are then no answer.
FolderIdentity FollowedFolder(const base::FilePath& folder, bool* unsure) {
#if BUILDFLAG(IS_POSIX)
  base::stat_wrapper_t info;
  if (base::File::Stat(folder, &info) != 0) {
    *unsure = LookupFailedForNow(errno);
    return {};
  }
  if (!S_ISDIR(info.st_mode)) return {};
  return {static_cast<uint64_t>(info.st_dev), static_cast<uint64_t>(info.st_ino), 0};
#elif BUILDFLAG(IS_WIN)
  DWORD error = 0;
  const base::win::ScopedHandle handle = OpenFolder(folder, &error);
  if (!handle.is_valid()) {
    *unsure = error != 0 && LookupFailedForNow(error);
    return {};
  }
  BY_HANDLE_FILE_INFORMATION information;
  if (!::GetFileInformationByHandle(handle.Get(), &information)) {
    *unsure = LookupFailedForNow(::GetLastError());
    return {};
  }
  return IdentityOf(handle.Get(), information);
#endif
}

// Whether `path` is a symbolic link or a junction. `unsure` is set when the lookup failed for a reason that says nothing of it, and the answer is then none.
bool IsLinkChecked(const base::FilePath& path, bool* unsure) {
#if BUILDFLAG(IS_POSIX)
  base::stat_wrapper_t info;
  if (base::File::Lstat(path, &info) != 0) {
    *unsure = LookupFailedForNow(errno);
    return false;
  }
  return S_ISLNK(info.st_mode);
#elif BUILDFLAG(IS_WIN)
  if (::GetFileAttributesW(path.value().c_str()) == INVALID_FILE_ATTRIBUTES) {
    *unsure = LookupFailedForNow(::GetLastError());
    return false;
  }
  return base::IsLink(path);
#endif
}

#if !BUILDFLAG(IS_WIN)
// The path of the directory `folder` leads to, every link resolved, for the watcher; empty when it leads to none.
base::FilePath FinalDirectory(const base::FilePath& folder) {
  const base::FilePath target = base::MakeAbsoluteFilePath(folder);
  return base::DirectoryExists(target) ? target : base::FilePath();
}
#endif

#if BUILDFLAG(IS_WIN)
enum class Owner { kNobody, kThisUser, kSystem, kAnother };

// Who owns what is there: kNobody when nothing is, kAnother also when the owner cannot be read.
Owner OwnerOf(const base::FilePath& path) {
  base::win::ScopedHandle file(::CreateFileW(path.value().c_str(), READ_CONTROL, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                             FILE_FLAG_BACKUP_SEMANTICS, nullptr));
  if (!file.is_valid()) return base::PathExists(path) ? Owner::kAnother : Owner::kNobody;
  PSID owner = nullptr;
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (::GetSecurityInfo(file.Get(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr, nullptr, &descriptor) != ERROR_SUCCESS) return Owner::kAnother;
  const std::optional<base::win::AccessToken> token = base::win::AccessToken::FromCurrentProcess();
  // What an elevated prompt or an installer writes belongs to the Administrators group or the system: they can change anything here anyway, and it is no other person's.
  Owner found = Owner::kAnother;
  if (token && token->User().Equal(owner)) {
    found = Owner::kThisUser;
  } else if (token && (base::win::Sid::FromKnownSid(base::win::WellKnownSid::kBuiltinAdministrators).Equal(owner) ||
                       base::win::Sid::FromKnownSid(base::win::WellKnownSid::kLocalSystem).Equal(owner))) {
    found = Owner::kSystem;
  }
  ::LocalFree(descriptor);
  return found;
}
#endif

// Whether something is there that belongs to another user. On Windows also true for one whose owner cannot be read.
bool OwnedByAnother(const base::FilePath& path) {
#if BUILDFLAG(IS_POSIX)
  base::stat_wrapper_t info;
  return base::File::Stat(path, &info) == 0 && info.st_uid != geteuid();
#elif BUILDFLAG(IS_WIN)
  return OwnerOf(path) == Owner::kAnother;
#else
  return false;
#endif
}

// ---- What a file that replaces another keeps of it ----

#if BUILDFLAG(IS_MAC)
// The names of a file's extended attributes; none when they cannot be read.
std::optional<std::vector<std::string>> AttributeNames(const base::FilePath& path) {
  const ssize_t size = listxattr(path.value().c_str(), nullptr, 0, XATTR_NOFOLLOW);
  if (size < 0) return std::nullopt;
  std::string list(static_cast<size_t>(size), '\0');
  if (size > 0 && listxattr(path.value().c_str(), list.data(), list.size(), XATTR_NOFOLLOW) != size) return std::nullopt;
  std::vector<std::string> names;
  for (std::string_view rest = list; !rest.empty();) {
    const size_t end = rest.find('\0');
    names.emplace_back(rest.substr(0, end));
    rest.remove_prefix(end == std::string_view::npos ? rest.size() : end + 1);
  }
  return names;
}

std::optional<std::string> Attribute(const base::FilePath& path, const std::string& name) {
  const ssize_t size = getxattr(path.value().c_str(), name.c_str(), nullptr, 0, 0, XATTR_NOFOLLOW);
  if (size < 0) return std::nullopt;
  std::string value(static_cast<size_t>(size), '\0');
  if (size > 0 && getxattr(path.value().c_str(), name.c_str(), value.data(), value.size(), 0, XATTR_NOFOLLOW) != size) return std::nullopt;
  return value;
}

// A file's access list as text, empty when it has none; none when it cannot be read.
std::optional<std::string> AccessList(const base::FilePath& path) {
  acl_t list = acl_get_file(path.value().c_str(), ACL_TYPE_EXTENDED);
  if (!list) return errno == ENOENT ? std::optional<std::string>(std::string()) : std::nullopt;
  char* text = acl_to_text(list, nullptr);
  std::optional<std::string> result;
  if (text) {
    result = text;
    acl_free(text);
  }
  acl_free(list);
  return result;
}

// Gives `to` the mode, owner, group, access list and extended attributes of `from`. False when any of them is not kept.
bool KeepMetadata(const base::FilePath& from, const base::FilePath& to) {
  if (copyfile(from.value().c_str(), to.value().c_str(), nullptr, COPYFILE_METADATA | COPYFILE_NOFOLLOW) != 0) return false;
  // copyfile says it succeeded even where the group could not be given, so each of them is looked at.
  base::stat_wrapper_t was, is;
  if (base::File::Lstat(from, &was) != 0 || base::File::Lstat(to, &is) != 0) return false;
  if (was.st_uid != is.st_uid || was.st_gid != is.st_gid || (was.st_mode & 07777) != (is.st_mode & 07777)) return false;
  const std::optional<std::string> access = AccessList(from);
  if (!access) return false;
  if (AccessList(to) != access) {  // what the folder gave the new file on top
    acl_t list = acl_get_file(from.value().c_str(), ACL_TYPE_EXTENDED);
    if (!list) list = acl_init(0);
    if (list) {
      acl_set_file(to.value().c_str(), ACL_TYPE_EXTENDED, list);
      acl_free(list);
    }
    if (AccessList(to) != access) return false;
  }
  const std::optional<std::vector<std::string>> names = AttributeNames(from);
  if (!names) return false;
  for (const std::string& name : *names) {
    // macOS sets these itself and gives each new file its own: provenance on every file, quarantine on every file an app
    // like Crescent writes (with its own time in it), macl when another app was given the file. No app can make them match.
    if (name != "com.apple.provenance" && name != "com.apple.quarantine" && name != "com.apple.macl" &&
        Attribute(to, name) != Attribute(from, name)) {
      return false;
    }
  }
  return utimes(to.value().c_str(), nullptr) == 0;  // copyfile copies the times too; the text is new
}
#elif BUILDFLAG(IS_LINUX) || BUILDFLAG(IS_CHROMEOS)
std::optional<std::vector<std::string>> AttributeNames(int fd) {
  const ssize_t size = flistxattr(fd, nullptr, 0);
  if (size < 0) return errno == ENOTSUP ? std::optional<std::vector<std::string>>(std::vector<std::string>()) : std::nullopt;
  std::string list(static_cast<size_t>(size), '\0');
  if (size > 0 && flistxattr(fd, list.data(), list.size()) != size) return std::nullopt;
  std::vector<std::string> names;
  for (std::string_view rest = list; !rest.empty();) {
    const size_t end = rest.find('\0');
    names.emplace_back(rest.substr(0, end));
    rest.remove_prefix(end == std::string_view::npos ? rest.size() : end + 1);
  }
  return names;
}

std::optional<std::string> Attribute(int fd, const std::string& name) {
  const ssize_t size = fgetxattr(fd, name.c_str(), nullptr, 0);
  if (size < 0) return std::nullopt;
  std::string value(static_cast<size_t>(size), '\0');
  if (size > 0 && fgetxattr(fd, name.c_str(), value.data(), value.size()) != size) return std::nullopt;
  return value;
}

// Gives `to` the mode, owner, group and extended attributes (the access list is one) of `from`. False when any of them is not kept.
bool KeepMetadata(const base::FilePath& from, const base::FilePath& to) {
  base::ScopedFD source(HANDLE_EINTR(open(from.value().c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC)));
  base::ScopedFD copy(HANDLE_EINTR(open(to.value().c_str(), O_RDWR | O_NOFOLLOW | O_CLOEXEC)));
  base::stat_wrapper_t was, is;
  if (!source.is_valid() || !copy.is_valid() || base::File::Fstat(source.get(), &was) != 0 || base::File::Fstat(copy.get(), &is) != 0) return false;
  if ((was.st_uid != is.st_uid || was.st_gid != is.st_gid) && fchown(copy.get(), was.st_uid, was.st_gid) != 0) return false;
  const std::optional<std::vector<std::string>> names = AttributeNames(source.get());
  const std::optional<std::vector<std::string>> given = AttributeNames(copy.get());
  if (!names || !given) return false;
  for (const std::string& name : *given) {  // what the folder gave the new file on top
    if (std::ranges::find(*names, name) == names->end() && fremovexattr(copy.get(), name.c_str()) != 0) return false;
  }
  for (const std::string& name : *names) {
    const std::optional<std::string> value = Attribute(source.get(), name);
    if (!value) return false;
    if (Attribute(copy.get(), name) != value && fsetxattr(copy.get(), name.c_str(), value->data(), value->size(), 0) != 0) return false;
  }
  return fchmod(copy.get(), was.st_mode & 07777) == 0;  // last: a change of owner and an access list both move the mode
}
#elif BUILDFLAG(IS_WIN)
// Gives `to` the access list and the attributes of `from`: the rename that follows keeps only what the new file has. False when any of them is not kept, and for
// another user's file. The owner is not set where it is right already: that takes a right of its own, which a folder a person may only modify (the usual one on a
// second drive) does not give. Only an elevated process may give a file to the Administrators group or the system: the copy of such a file stays this user's
// (callers have asked first whether this user may write the original). The group means nothing to Windows itself.
bool KeepMetadata(const base::FilePath& from, const base::FilePath& to) {
  const Owner owner = OwnerOf(from);
  if (owner != Owner::kThisUser && owner != Owner::kSystem) return false;
  // An elevated process's new files can be the Administrators group's.
  const SECURITY_INFORMATION parts =
      DACL_SECURITY_INFORMATION | (owner == Owner::kThisUser && OwnerOf(to) != Owner::kThisUser ? OWNER_SECURITY_INFORMATION : 0);
  DWORD size = 0;
  ::GetFileSecurityW(from.value().c_str(), parts, nullptr, 0, &size);
  if (!size) return false;
  std::vector<uint8_t> descriptor(size);
  if (!::GetFileSecurityW(from.value().c_str(), parts, descriptor.data(), size, &size) ||
      !::SetFileSecurityW(to.value().c_str(), parts, descriptor.data())) {
    return false;
  }
  // An access list may say less for the owner than for others, and this user owns the copy now: it must not lock them out of the next save.
  if (owner == Owner::kSystem && !base::PathIsWritable(to)) return false;
  const DWORD attributes = ::GetFileAttributesW(from.value().c_str());
  return attributes != INVALID_FILE_ATTRIBUTES && ::SetFileAttributesW(to.value().c_str(), attributes);
}
#else
bool KeepMetadata(const base::FilePath& from, const base::FilePath& to) {
  int mode = 0;
  return base::GetPosixFilePermissions(from, &mode) && base::SetPosixFilePermissions(to, mode);
}
#endif

// ---- The names of files not yet in place ----

constexpr std::string_view kTempMark = ".crescent-tmp-";
constexpr size_t kTempRandomBytes = 8;

// "." + the target's name + the mark + 16 hex digits, beside it.
base::FilePath TempBeside(const base::FilePath& target) {
  std::array<uint8_t, kTempRandomBytes> random;
  base::RandBytes(random);
  return target.DirName().AppendASCII("." + target.BaseName().MaybeAsASCII() + std::string(kTempMark) + base::HexEncode(random));
}

// The temporary names that writes of this process are using now.
struct TempNames {
  base::Lock lock;
  std::set<base::FilePath> in_use;
};
TempNames& Temps() {
  static base::NoDestructor<TempNames> temps;
  return *temps;
}

// Whether this writer writes a file of this name in the config folder: a config file, the rolling backup of one it changes (never of a .jsonc file), or a
// numbered backup of one Reset or a migration keeps (those with a shipped example).
bool IsTargetName(std::string_view target) {
  // A SuperBoost's boost.toml and its backup, in the boost's own folder.
  if (target == config::kBoostFileName || target == std::string(config::kBoostFileName) + ".bak") return true;
  return std::ranges::any_of(config::kKnownFiles, [&](std::string_view file) {
    return target == file || (config::IsWritableFormat(file) && target == std::string(file) + ".bak") ||
           (config::HasExample(file) && config::IsBackupName(file, target));
  });
}

// Deletes what a write that a crash stopped left in `folder`: only TempBeside's names for this writer's own files, none that a write is using, and none of
// another user's. The caller has checked the folder itself.
void RemoveLeftovers(const base::FilePath& folder) {
  constexpr size_t kTail = kTempMark.size() + 2 * kTempRandomBytes;
  base::FileEnumerator files(folder, /*recursive=*/false, base::FileEnumerator::FILES);
  for (base::FilePath path = files.Next(); !path.empty(); path = files.Next()) {
    const std::string name = path.BaseName().MaybeAsASCII();
    if (name.size() <= kTail + 1 || name.front() != '.') continue;
    const std::string_view tail = std::string_view(name).substr(name.size() - kTail);
    if (!tail.starts_with(kTempMark) ||
        !std::ranges::all_of(tail.substr(kTempMark.size()), [](char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'); }) ||
        !IsTargetName(std::string_view(name).substr(1, name.size() - kTail - 1))) {
      continue;
    }
    {
      base::AutoLock hold(Temps().lock);
      if (Temps().in_use.contains(path.BaseName())) continue;
    }
    if (!OwnedByAnother(path)) base::DeleteFile(path);
  }
}

// Reads the user file as the loader's portable half wants it. Never writes, never follows a link out of the person's hands: a symbolic link is read like a file.
config::UserRead ReadUserFile(const base::FilePath& path, const Fingerprint& fingerprint, size_t limit = config::kMaxUserFileBytes) {
  config::UserRead read;
  read.symlink = fingerprint.is_link;
  if (fingerprint.presence == Presence::kAbsent) {
    read.kind = config::UserRead::Kind::kMissing;
    return read;
  }
  if (fingerprint.presence == Presence::kUnreadable || fingerprint.kind != Kind::kRegular) {  // a folder, a pipe, a link to nowhere, no permission
    read.kind = config::UserRead::Kind::kUnreadable;
    return read;
  }
  if (fingerprint.size > static_cast<int64_t>(limit)) {
    read.kind = config::UserRead::Kind::kTooLarge;
    return read;
  }
  // One byte more than the limit: a file that grew since the fingerprint is still told apart from one that fits.
  switch (ReadRegularFile(path, limit + 1, &read.text)) {
    case ReadOutcome::kOk:
      read.kind = read.text.size() > limit ? config::UserRead::Kind::kTooLarge : config::UserRead::Kind::kContent;
      if (read.kind == config::UserRead::Kind::kTooLarge) read.text.clear();
      break;
    case ReadOutcome::kAbsent:  // deleted between the fingerprint and the read: the next fingerprint will say so
    case ReadOutcome::kNotRegular:
    case ReadOutcome::kFailed:
      read.text.clear();
      read.kind = config::UserRead::Kind::kUnreadable;
      break;
    case ReadOutcome::kTooLarge:
      read.kind = config::UserRead::Kind::kTooLarge;
      break;
  }
  return read;
}

// The shared file that the local/ overlay `name` is laid over ("local/rules.toml" gives "rules.toml"), or empty for any other file, local/paths.toml too.
std::string_view SharedFileOf(std::string_view name) {
  if (!name.starts_with(config::kLocalFolderPrefix)) return std::string_view();
  const std::string_view shared = name.substr(config::kLocalFolderPrefix.size());
  return config::HasLocalOverlay(shared) ? shared : std::string_view();
}

bool IsProblem(const config::FileStatus& status) {
  return status.state == config::FileState::kError || status.state == config::FileState::kUnreadable || status.state == config::FileState::kTooLarge;
}

// Crescent's own version, for post-update: on macOS the app's CFBundleShortVersionString (a release sets its own there, over the engine's); on Linux and
// Windows the release version that the release tools write next to the program. A build without that file has none, and runs no post-update.
std::string BrowserVersion() {
#if BUILDFLAG(IS_MAC)
  CFTypeRef value = CFBundleGetValueForInfoDictionaryKey(CFBundleGetMainBundle(), CFSTR("CFBundleShortVersionString"));
  CFStringRef text = base::apple::CFCast<CFStringRef>(value);
  return text ? base::SysCFStringRefToUTF8(text) : std::string();
#else
  std::string text;
#if BUILDFLAG(IS_LINUX) || BUILDFLAG(IS_WIN)
  base::FilePath folder;
  if (!base::PathService::Get(base::DIR_EXE, &folder) || !base::ReadFileToStringWithMaxSize(folder.AppendASCII("crescent-version"), &text, 64)) {
    return std::string();
  }
#endif
  return std::string(base::TrimWhitespaceASCII(text, base::TRIM_ALL));
#endif
}

constexpr config::Os CurrentOs() {
#if BUILDFLAG(IS_MAC)
  return config::Os::kMac;
#elif BUILDFLAG(IS_WIN)
  return config::Os::kWindows;
#else
  return config::Os::kLinux;
#endif
}

// What came of giving a file a name that nothing may have yet.
enum class Placed { kPlaced, kExists, kUnsupported, kFailed };

// One rename that does not replace: `to` is the whole file or not there at all, whenever the browser stops. kUnsupported: the volume cannot do that.
Placed RenameWithoutReplacing(const base::FilePath& from, const base::FilePath& to) {
#if BUILDFLAG(IS_MAC)
  if (renamex_np(from.value().c_str(), to.value().c_str(), RENAME_EXCL) == 0) return Placed::kPlaced;
  if (errno == EEXIST) return Placed::kExists;
  return errno == ENOTSUP || errno == EOPNOTSUPP || errno == EINVAL ? Placed::kUnsupported : Placed::kFailed;
#elif BUILDFLAG(IS_LINUX) || BUILDFLAG(IS_CHROMEOS)
  constexpr unsigned int kNoReplace = 1;  // RENAME_NOREPLACE
  if (syscall(SYS_renameat2, AT_FDCWD, from.value().c_str(), AT_FDCWD, to.value().c_str(), kNoReplace) == 0) return Placed::kPlaced;
  if (errno == EEXIST) return Placed::kExists;
  return errno == EINVAL || errno == ENOSYS || errno == EOPNOTSUPP ? Placed::kUnsupported : Placed::kFailed;
#elif BUILDFLAG(IS_WIN)
  if (::MoveFileExW(from.value().c_str(), to.value().c_str(), MOVEFILE_WRITE_THROUGH)) return Placed::kPlaced;
  const DWORD error = ::GetLastError();
  return error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS ? Placed::kExists : Placed::kFailed;
#else
  return Placed::kUnsupported;
#endif
}

std::string CannotCreate(const std::string& file) { return "Crescent can't safely create " + file + " on this disk; create it yourself"; }

// A new file next to `dir`'s other files, flushed to disk and not yet in place; deleted again unless it was moved to its name.
class StagedFile {
 public:
  StagedFile() = default;
  StagedFile(const StagedFile&) = delete;
  StagedFile& operator=(const StagedFile&) = delete;
  ~StagedFile() {
    if (path_.empty()) return;
    base::DeleteFile(path_);
    Release();
  }
  // A file beside `target`, readable by this user only. `mode` (POSIX permissions) is applied before the file gets its name, so it never appears with the wrong
  // ones.
  bool Create(const base::FilePath& target, const std::string& text, std::optional<int> mode) {
    const base::FilePath temp = TempBeside(target);
    {
      base::AutoLock hold(Temps().lock);  // before the file is there for RemoveLeftovers to see
      Temps().in_use.insert(temp.BaseName());
    }
    {
      base::File file(temp, base::File::FLAG_CREATE | base::File::FLAG_WRITE);
      path_ = temp;
      if (!file.IsValid()) {
        Release();  // nothing was made, so nothing is deleted
        return false;
      }
      if (!file.WriteAtCurrentPosAndCheck(base::as_byte_span(text)) || !file.Flush()) return false;
    }
#if BUILDFLAG(IS_POSIX)
    if (mode.has_value() && !base::SetPosixFilePermissions(temp, *mode)) return false;
#endif
    return true;
  }
  const base::FilePath& path() const { return path_; }
  // Moves it over `target` (one rename, atomic). On success there is nothing left to delete.
  bool MoveTo(const base::FilePath& target) {
    if (path_.empty()) return false;
#if BUILDFLAG(IS_WIN)
    // Not base::ReplaceFile, which falls back to moving the old file aside and can then leave the name with no file.
    if (!::MoveFileExW(path_.value().c_str(), target.value().c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return false;
#else
    if (!base::ReplaceFile(path_, target, nullptr)) return false;
#endif
    Release();
    return true;
  }
  // Gives it the name `target` only if nothing has that name (a link to nowhere included).
  Placed PlaceNew(const base::FilePath& target) {
    const Placed placed = path_.empty() ? Placed::kFailed : RenameWithoutReplacing(path_, target);
    if (placed == Placed::kPlaced) Release();
    return placed;
  }
#if BUILDFLAG(IS_POSIX)
  // A second name for the file, only if nothing has that name; the temporary one is deleted with this object. Returns errno, or 0.
  int LinkTo(const base::FilePath& target) { return link(path_.value().c_str(), target.value().c_str()) == 0 ? 0 : errno; }
#endif

 private:
  // The temporary name is no longer this write's.
  void Release() {
    base::AutoLock hold(Temps().lock);
    Temps().in_use.erase(path_.BaseName());
    path_.clear();
  }
  base::FilePath path_;
};

// A new file with this text and mode under a name nothing has yet. It never replaces anything. For what Crescent makes for itself, a saved theme's files and
// the numbered backups; a config file a person edits is only ever created by StagedFile::PlaceNew.
config::CreateOutcome CreateNewFile(const base::FilePath& path, const std::string& text, int mode) {
#if BUILDFLAG(IS_POSIX)
  {
    StagedFile staged;  // whole and flushed before it gets its name
    if (!staged.Create(path, text, mode)) return config::CreateOutcome::kFailed;
    const int error = staged.LinkTo(path);
    if (error == 0) return config::CreateOutcome::kCreated;
    if (error == EEXIST) return config::CreateOutcome::kExists;
  }
  // A volume with no hard links: made exclusively and written in place.
  base::ScopedFD fd(HANDLE_EINTR(open(path.value().c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, mode)));
  if (!fd.is_valid()) return errno == EEXIST ? config::CreateOutcome::kExists : config::CreateOutcome::kFailed;
  if (!base::WriteFileDescriptor(fd.get(), text) || HANDLE_EINTR(fsync(fd.get())) != 0) {
    unlink(path.value().c_str());
    return config::CreateOutcome::kFailed;
  }
  return config::CreateOutcome::kCreated;
#else
  base::File file(path, base::File::FLAG_CREATE | base::File::FLAG_WRITE);
  if (!file.IsValid()) return file.error_details() == base::File::FILE_ERROR_EXISTS ? config::CreateOutcome::kExists : config::CreateOutcome::kFailed;
  if (!file.WriteAtCurrentPosAndCheck(base::as_byte_span(text)) || !file.Flush()) {
    file.Close();
    base::DeleteFile(path);
    return config::CreateOutcome::kFailed;
  }
  return config::CreateOutcome::kCreated;
#endif
}

// A folder under a name nothing has yet.
config::CreateOutcome CreateNewFolder(const base::FilePath& path) {
#if BUILDFLAG(IS_POSIX)
  if (mkdir(path.value().c_str(), 0700) == 0) return config::CreateOutcome::kCreated;
  return errno == EEXIST ? config::CreateOutcome::kExists : config::CreateOutcome::kFailed;
#else
  // Not base::CreateDirectory, which succeeds on a folder that is there.
  if (::CreateDirectoryW(path.value().c_str(), nullptr)) return config::CreateOutcome::kCreated;
  return ::GetLastError() == ERROR_ALREADY_EXISTS ? config::CreateOutcome::kExists : config::CreateOutcome::kFailed;
#endif
}

// Whether `hash` has the form KeybindingsHash writes: "none", or a SHA-1 in lower-case hex.
bool IsKeybindingsHash(std::string_view hash) {
  return hash == "none" || (hash.size() == size_t{2} * base::kSHA1Length &&
                            std::ranges::all_of(hash, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }));
}

std::string PermissionsLost(const std::string& file) { return file + " has permissions Crescent can't keep; edit the file"; }

base::FilePath& DefaultsFolderOverride() {
  static base::NoDestructor<base::FilePath> folder;
  return *folder;
}

}  // namespace

bool IsBoostPublicSuffix(std::string_view host) {
  return net::registry_controlled_domains::GetDomainAndRegistry(host, net::registry_controlled_domains::INCLUDE_PRIVATE_REGISTRIES).empty();
}

BoostZapChange::BoostZapChange() = default;
BoostZapChange::BoostZapChange(const BoostZapChange&) = default;
BoostZapChange& BoostZapChange::operator=(const BoostZapChange&) = default;
BoostZapChange::~BoostZapChange() = default;
BoostZapResult::BoostZapResult() = default;
BoostZapResult::BoostZapResult(const BoostZapResult&) = default;
BoostZapResult& BoostZapResult::operator=(const BoostZapResult&) = default;
BoostZapResult::~BoostZapResult() = default;

BoostWriteBlock CheckBoostWrite(const base::FilePath& config_folder, const base::FilePath& home, const std::string& id) {
  auto block = [](config::WriteStatus status, std::string message) { return BoostWriteBlock{status, std::move(message)}; };
  if (config_folder.empty()) return block(config::WriteStatus::kIoError, "There is no config folder.");
  if (!config::IsBoostId(id)) return block(config::WriteStatus::kEditRefused, "That is not a SuperBoost's folder name.");
  const base::FilePath root = config_folder.AppendASCII(config::kSuperBoostsFolderName);
  const base::FilePath folder = root.AppendASCII(id);
  const std::string shown = std::string(config::kSuperBoostsFolderName) + "/" + id;
  if (ConfigFolderIsLinked(config_folder, home)) {
    return block(config::WriteStatus::kRefusedSymlink, "Your config folder is a link (managed elsewhere), so Crescent doesn't write to it.");
  }
  if (base::IsLink(root)) return block(config::WriteStatus::kRefusedSymlink, "superboosts is a link (managed elsewhere), so Crescent doesn't write to it.");
  if (base::IsLink(folder)) return block(config::WriteStatus::kRefusedSymlink, shown + " is a link (managed elsewhere), so Crescent doesn't write to it.");
  if (!base::DirectoryExists(folder)) return block(config::WriteStatus::kIoError, shown + " is not there.");
  if (OwnedByAnother(config_folder) || OwnedByAnother(root) || OwnedByAnother(folder)) {
    return block(config::WriteStatus::kRefusedReadOnly, shown + " belongs to another user, so Crescent does not change it.");
  }
  const base::FilePath file = folder.AppendASCII(config::kBoostFileName);
  const std::string name = shown + "/" + config::kBoostFileName;
  const Fingerprint fingerprint = MakeFingerprint(file);
  if (fingerprint.is_link || HardLinked(fingerprint)) return block(config::WriteStatus::kRefusedSymlink, name + " is a link to another file, so Crescent doesn't write to it.");
  if (fingerprint.presence == Presence::kUnreadable) return block(config::WriteStatus::kIoError, name + " could not be read.");
  if (fingerprint.presence == Presence::kPresent) {
    if (fingerprint.kind != Kind::kRegular) return block(config::WriteStatus::kIoError, name + " is not a regular file, so Crescent does not change it.");
    if (OwnedByAnother(file)) return block(config::WriteStatus::kRefusedReadOnly, name + " belongs to another user, so Crescent does not change it.");
    if (!base::PathIsWritable(file)) return block(config::WriteStatus::kRefusedReadOnly, name + " is read-only.");
  }
  // The new file is made beside the old one and takes its name, so the folder has to be writable too.
  if (!base::PathIsWritable(folder)) return block(config::WriteStatus::kRefusedReadOnly, shown + " is read-only.");
  return BoostWriteBlock();
}

std::string KeybindingsHash(const std::optional<std::string>& text) {
  return text ? base::ToLowerASCII(base::HexEncode(base::as_byte_span(base::SHA1HashString(*text)))) : std::string("none");
}

struct ConfigService::FileUpdate {
  std::string name;
  config::Value merged;
  config::FileStatus status;
  std::optional<config::LinksResolved> links;  // links.toml only: resolved on the file sequence, with the value
  std::optional<config::CommandsResolved> commands;  // commands.jsonc only, likewise
  std::optional<config::KeybindingsResolved> keys;   // keybindings.toml only, likewise
  std::optional<config::MenusResolved> menus;        // menus.toml only, likewise
  std::optional<config::LiveFoldersResolved> live;   // live-folders.toml only, likewise
  std::optional<config::LayoutResolved> layout;      // layout.toml only, likewise
  std::optional<config::RulesResolved> rules;        // rules.toml only, likewise
  std::optional<config::DownloadsResolved> downloads;  // downloads.toml only, likewise
  std::set<std::string> arrived;                     // menus.toml only: ConfigService::arrived_menu_nodes
};

// modes/ as the file sequence last read it.
struct ConfigService::ModesState {
  std::vector<config::Mode> modes;            // those with a version that reads, by id
  std::vector<config::FileStatus> statuses;   // one for each mode file, "modes" for the folder's own problems
  std::string turned_off;                     // the mode that was selected and is off: its file is gone, or it does not read and never did
  int switch_serial = 0;                      // the switch (ConfigService::SetActiveMode) `turned_off` was found after
};

// keybindings.toml as Settings shows it (keybindings_text and the accessors after it).
struct ConfigService::KeysText {
  int watch = 0;  // which watch it answers (ConfigService::keys_watch_)
  config::ShownFile text;
  std::vector<config::KeyLineNote> lines;
  base::Time read;
  bool older_in_use = false;
  bool operator==(const KeysText&) const = default;
};

struct ConfigService::UpdateBatch {
  std::optional<ModesState> modes;  // only when modes/ or the selected mode differs from what was last told
  std::vector<FileUpdate> files;
  std::optional<KeysText> keys_text;  // only while a view watches it, and when it differs from what was last told (Worker::Publish)
  bool only_keys_text = false;        // nothing else is told, and to nobody else (Worker::TellKeysText)
  bool folder_exists = false;
  bool folder_linked = false;
  bool folder_read_only = false;
  std::optional<config::HooksStatus> hooks;  // only when it differs from what was last told
  std::optional<LoadedThemes> themes;        // likewise
  bool mods_changed = false;                 // the mods/ folder is not what it was when it was last looked at (never set by the first look: the mods service reads it itself)
  bool superboosts_changed = false;          // likewise for superboosts/ (the SuperBoost engine reads it itself the first time)
  bool pages_changed = false;                // likewise for pages/ (the page service reads it itself the first time)
  bool themed_changed = false;               // themed/ or local/themed.toml is not what it was (themed_stamp.h; never set by the first look: the themed service reads them itself)
};

// What the file sequence hands back after SaveTheme: the answer, and on success the person's themes as they now read.
struct ConfigService::ThemeSaved {
  ConfigThemeResult result;
  LoadedThemes themes;
};

// Everything that touches the disk. Lives on the file sequence from its creation to its destruction.
class ConfigService::Worker {
 public:
  Worker(ConfigServiceOptions options, base::RepeatingCallback<void(UpdateBatch)> deliver)
      : options_(std::move(options)), deliver_(std::move(deliver)), link_waits_(options_.first_link_wait) {
    active_mode_ = options_.active_mode;
    themes_.themes = options_.user_themes;
    for (const config::ThemeStatus& status : options_.themes) {
      (status.user || status.followed ? themes_.statuses : shipped_statuses_).push_back(status);
    }
#if !BUILDFLAG(IS_WIN)
    entry_notes_file_ = options_.entry_notes_file;
    if (!options_.entry_notes_id.empty()) entry_checkpoint_ = sync::EntryCheckpoint{options_.entry_notes_id, options_.entry_notes_count};
#endif
  }
  Worker(const Worker&) = delete;
  Worker& operator=(const Worker&) = delete;
  ~Worker() { DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_); }

#if !BUILDFLAG(IS_WIN)
  // The history of the config folder (crescent/config_history.h). The first call of the service's own Worker: writers elsewhere on this sequence find it from here on.
  void KeepHistory(base::RepeatingCallback<void(ConfigHistoryState)> tell) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    history_ = std::make_unique<ConfigHistory>(options_.history_data_folder, options_.config_folder, options_.persons_folder, std::move(tell));
    history_->ServeThisSequence();
  }

  std::unique_ptr<ConfigUndo> PlanUndo(uint64_t n, bool back_to_before) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    auto undo = std::make_unique<ConfigUndo>();
    if (history_) {
      *undo = history_->Plan(n, back_to_before ? config::UndoKind::kBackToBefore : config::UndoKind::kThisChange);
    } else {
      undo->problem = "Changes are not recorded in this run.";
    }
    return undo;
  }

  ConfigUndoResult CarryOutUndo(std::unique_ptr<ConfigUndo> undo) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (!history_) return ConfigUndoResult();
    ConfigUndoResult result = history_->CarryOut(*undo);
    Reload(/*only_changed=*/true);  // as after any edit, and records it
    return result;
  }

  std::string ForgetHistory() {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    return history_ ? history_->Forget() : std::string("changes are not recorded in this run");
  }
#endif

  void Start() {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    // Before anything is read: a second name a crash left on a file would read as a hard link, and Settings would not save.
    if (options_.may_save_themes) RemoveOwnLeftovers();
    folder_exists_ = FolderExists();
#if BUILDFLAG(IS_WIN)
    folder_absent_ = !base::PathExists(options_.config_folder);
#endif
    folder_linked_ = FolderLinked();
    folder_read_only_ = !FolderWritable();
    // Watching comes first: a file edited while the first load runs is then seen as a change (each file's fingerprint is taken before it is read), not lost.
    StartWatching();
    NoteFollowedFolder();
    UpdateLocalFolderWatcher();
    UpdateBatch batch;
    batch.folder_exists = folder_exists_;
    for (const std::string& name : LoadOrder()) LoadOne(name);
    for (const char* name : config::kKnownFiles) AddUpdate(&batch, name);
    if (LookAtModes(/*read_all=*/true)) batch.modes = ModesNow();
    LookAtHooks();
    batch.hooks = hooks_;
    if (LookAtThemes(/*wait_for_swap=*/true)) batch.themes = themes_;
    LookAtMods();  // the first look only takes the stamp
    LookAtSuperBoosts();  // likewise
    LookAtPages();        // likewise
    LookAtThemed();
    Publish(std::move(batch), /*status_changed=*/true);
    EnsureWatchers();
    recheck_timer_.Start(FROM_HERE, kStartupRecheck, base::BindOnce(&Worker::RetryWatching, base::Unretained(this)));
#if BUILDFLAG(IS_MAC)
    if (!options_.config_folder.empty()) look_timer_.Start(FROM_HERE, kLook, base::BindRepeating(&Worker::OnLook, base::Unretained(this)));
#endif
#if !BUILDFLAG(IS_WIN)
    // Last, when everything that was read is on its way to the windows. No task that writes ran on this sequence before this one, so what differs from the last run was changed while
    // Crescent was closed. What the migrations of this start changed since is another change, theirs: it is on the disk already, so its texts from before come with it.
    if (history_) history_->Start(options_.migrated_texts, options_.migrated_folder);
#endif
  }

  // The person turned a mode on, or modes off (empty). `serial` numbers the switch, so that an answer to an earlier one is told apart.
  void SetActiveMode(std::string id, int serial) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    active_mode_ = std::move(id);
    switch_serial_ = serial;
    gone_mode_.clear();
    // Its file went while the switch was on the way.
    if (!active_mode_.empty() && !mode_entries_.contains(active_mode_)) gone_mode_ = std::exchange(active_mode_, std::string());
    // The rows the last batch may have held for a mode that was turned off go with this one.
    UpdateBatch batch;
    batch.folder_exists = folder_exists_;
    batch.modes = ModesNow();
    Publish(std::move(batch), /*status_changed=*/true);
  }

  // Startup only, as ReadOnceForStartup: one mode.
  std::optional<config::Mode> ReadModeOnceForStartup(const std::string& id) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    startup_read_only_ = true;
    if (options_.config_folder.empty()) return std::nullopt;
    // The same choice of files as every later look: one that is past the limit is not on for a moment at the start.
    const ModesListing listing = ListModes();
    const config::ModeFiles files = config::SelectModeFiles(listing.names);
    if (!listing.known || std::ranges::find(files.ids, id) == files.ids.end()) return std::nullopt;
    LoadMode(id, /*read_all=*/true);
    return mode_entries_[id].mode;
  }

  // Startup only, on the thread that creates the first Profile, with a Worker made for this one read (it is not Start()ed and is then dropped): reads one file once
  // with the same code as every later load (a regular file, at most 1 MiB, a link followed, a broken file falling back to the shipped default), and gives its merged
  // value. It watches nothing, logs nothing (the service's own first load does) and writes nothing.
  config::Value ReadOnceForStartup(const std::string& name) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    startup_read_only_ = true;
    LoadOne(name);
    return entries_[name].merged;
  }
  // The same read for links.toml, with its rules resolved once (the browser's own first load will not have to wait for the answer to be used).
  config::LinksResolved ReadLinksOnceForStartup() {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    startup_read_only_ = true;
    LoadOne(config::kLinksFileName);
    const Entry& entry = entries_[config::kLinksFileName];
    return entry.links.has_value() ? *entry.links : config::LinksResolved();
  }

  // Reads every file again, the shipped defaults included, and reports what changed.
  void ReloadAll() {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    Reload(/*only_changed=*/false);
  }

  bool EnsureFolder() {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    const bool exists = !options_.config_folder.empty() && base::CreateDirectory(options_.config_folder);
    Reload(/*only_changed=*/true);  // the folder now exists: that alone is news (the watcher may not say so before it has a folder to watch)
    return exists;
  }

  void ReportHookRun(std::string path, config::HookRun run) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (!path.empty()) last_hook_runs_[path] = std::move(run);
    UpdateBatch batch;
    batch.folder_exists = folder_exists_;
    if (!LookAtHooks()) return;
    batch.hooks = hooks_;
    Publish(std::move(batch), /*status_changed=*/true);
  }

  // The programs the files declare (SetDeclaredProgramsOfKind): written to config-status.json with each one's last run. No document is written before the first load; the first
  // one carries them.
  void SetDeclaredProgramsOfKind(std::string kind, std::vector<config::ProgramEntry> programs) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    std::vector<config::ProgramEntry> next;
    for (const config::ProgramEntry& program : declared_programs_) {
      if (program.kind != kind) next.push_back(program);
    }
    for (config::ProgramEntry& program : programs) {
      if (program.kind == kind) next.push_back(std::move(program));
    }
    // Always in the order of their kinds, so that telling one kind again changes nothing.
    std::ranges::stable_sort(next, {}, &config::ProgramEntry::kind);
    if (next == declared_programs_) return;
    declared_programs_ = std::move(next);
    if (status_written_) WriteStatusFile();
  }

  void SetLiveFolderStatuses(std::vector<config::LiveFolderStatus> folders) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (folders == live_folder_statuses_) return;
    live_folder_statuses_ = std::move(folders);
    if (status_written_) WriteStatusFile();
  }

  void SetModStatuses(std::string profile, std::vector<config::ModStatusEntry> mods) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (mods == mod_statuses_[profile]) return;
    mod_statuses_[profile] = std::move(mods);
    if (status_written_) WriteStatusFile();
  }

  void ReportProgramRun(config::ProgramLastRun last) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    // The latest run of each kind and id; whether it is the entry's depends on which program the entry names when the status is written.
    const std::string key = last.kind + ":" + last.id;
    last_program_runs_[key] = std::move(last);
    if (status_written_) WriteStatusFile();
  }

  void SetProfileNames(std::vector<std::string> names) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (names == profile_names_) return;
    profile_names_ = std::move(names);
    if (status_written_) WriteStatusFile();  // before the first load there is no document yet; the first one carries them
  }

  void SetPagesScheduleStatus(std::string profile, std::optional<config::PagesScheduleStatus> status) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    const std::optional<config::PagesScheduleStatus> before = config::MergePagesSchedule(pages_schedule_);
    if (status) {
      pages_schedule_[profile] = std::move(*status);
    } else {
      pages_schedule_.erase(profile);
    }
    if (config::MergePagesSchedule(pages_schedule_) == before) return;
    if (status_written_) WriteStatusFile();
  }

  void SetThemedStatus(config::ThemedStatus status) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (themed_ == status) return;
    themed_ = std::move(status);
    if (status_written_) WriteStatusFile();
  }

  void SetThemeSyncReport(std::optional<config::ThemeSyncReport> report) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (report == theme_sync_) return;
    theme_sync_ = std::move(report);
    if (status_written_) WriteStatusFile();
  }

  void SetEntrySyncReport(std::optional<config::EntrySyncReport> report) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (report == entry_sync_) return;
    entry_sync_ = std::move(report);
    if (status_written_) WriteStatusFile();
  }

  void SetConfigSyncReport(std::optional<config::ConfigSyncReport> report) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (report == config_sync_) return;
    config_sync_ = std::move(report);
    if (status_written_) WriteStatusFile();
  }

  void SetShortcutOverrides(std::vector<config::SettingsKey> overrides) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (overrides == shortcut_overrides_) return;
    shortcut_overrides_ = std::move(overrides);
    if (status_written_) WriteStatusFile();  // as for the Profile names
    // The notes say which lines these choices beat.
    LookAtKeysText();
    TellKeysText();
  }

  // A view shows keybindings.toml from now on (`watch` numbers its answers), or none does (0). The first answer is made of what was last read; before the first load
  // there is none yet, and the load makes it.
  void WatchKeysText(int watch) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    keys_watch_ = watch;
    keys_shown_.reset();
    keys_shown_news_ = false;
    LookAtKeysText();
    TellKeysText();
  }

  // Tests only: the platform watcher of this file's symbolic link target reports that it will not call again.
  void SimulateTargetWatcherError(std::string file) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    OnTargetEvent(file, base::FilePath(), /*error=*/true);
  }

  // Tests only: the watcher of a linked local/ folder reports that it will not call again.
  void SimulateLocalWatcherError() {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (local_watcher_) OnLocalWatchEvent(base::FilePath(), /*error=*/true);
  }

  // Tests only: one look at a linked local/, now, whatever HoldBackLocalLookForTesting says.
  void LookAtLocalNow() { LookAtLocal(); }

  ConfigWriteResult Write(std::string file, config::Path path, std::optional<config::Value> value, ConfigWriter writer) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    const base::AutoReset<ConfigWriter> writes(&writer_, writer);
    return ReplaceUserFile(
        file, [&](const std::optional<std::string>& existing) { return config::PrepareWrite(file, existing, path, value); },
        [&](const std::string& back) {
          config::ParseResult parsed = config::Parse(back);
          const config::Value* now = parsed.ok ? parsed.value.Get(path) : nullptr;
          return parsed.ok && (value.has_value() ? (now != nullptr && config::Equivalent(*now, *value)) : now == nullptr);
        });
  }

  // A second file that a write depends on: its bytes, as config::BoostFileSeen names them, are what they were right before the rename, or nothing is written.
  struct Unchanged {
    base::FilePath path;
    std::string seen;
  };

  // A file that is not one of the known files: a SuperBoost's boost.toml.
  struct WriteTarget {
    base::FilePath path;
    std::string shown;  // "superboosts/<id>/boost.toml"
    std::string boost;  // the boost's folder name
  };

  ConfigWriteResult WriteBoost(std::string id, config::Path path, config::Value value, std::string seen) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    ConfigWriteResult result;
    auto refuse = [&result](config::WriteStatus status, std::string message) {
      result.status = status;
      result.message = std::move(message);
      return result;
    };
    if (!options_.may_save_themes) return refuse(config::WriteStatus::kEditRefused, NoWriteReason() + ".");
    if (!config::IsBoostId(id)) return refuse(config::WriteStatus::kEditRefused, "That is not a SuperBoost's folder name");
    if (options_.config_folder.empty()) return refuse(config::WriteStatus::kIoError, "There is no config folder: " + options_.folder_error);
    const base::FilePath folder = options_.config_folder.AppendASCII(config::kSuperBoostsFolderName).AppendASCII(id);
    if (const BoostWriteBlock block = CheckBoostWrite(options_.config_folder, options_.home_folder, id); block.status != config::WriteStatus::kOk) {
      return refuse(block.status, block.message);
    }
    // Asked here too, not only of what was last read: while superboosts/ cannot be listed no boost is changed.
    bool cut_short = false;
    bool unreadable = false;
    ListThemeFolders(options_.config_folder.AppendASCII(config::kSuperBoostsFolderName), &cut_short, &unreadable, /*dangling=*/nullptr, config::kMaxSuperBoostFolderEntries);
    if (unreadable) return refuse(config::WriteStatus::kIoError, "superboosts/ cannot be listed, so no boost is changed");
    const WriteTarget target{folder.AppendASCII(config::kBoostFileName), std::string(config::kSuperBoostsFolderName) + "/" + id + "/" + config::kBoostFileName, id};
    return ReplaceUserFile(
        target.shown,
        [&](const std::optional<std::string>& existing) {
          return config::PrepareBoostWrite(id, existing, seen, path, value, CurrentOs(), &IsBoostPublicSuffix);
        },
        [&](const std::string& back) {
          config::ParseResult parsed = config::Parse(back);
          const config::Value* now = parsed.ok ? parsed.value.Get(path) : nullptr;
          return now != nullptr && config::Equivalent(*now, value);
        },
        /*guard_links=*/true, /*plan_only=*/false, &target);
  }

  BoostZapResult WriteBoostZap(BoostZapChange change) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    BoostZapResult result;
    result.toml_seen = change.toml_seen;
    result.zap_seen = change.zap_seen;
    auto refuse = [&result](config::WriteStatus status, std::string message) {
      result.write.status = status;
      result.write.message = std::move(message);
      return result;
    };
    if (!options_.may_save_themes) return refuse(config::WriteStatus::kEditRefused, NoWriteReason() + ".");
    if (!config::IsBoostId(change.id)) return refuse(config::WriteStatus::kEditRefused, "That is not a SuperBoost's folder name");
    if (options_.config_folder.empty()) return refuse(config::WriteStatus::kIoError, "There is no config folder: " + options_.folder_error);
    const base::FilePath root = options_.config_folder.AppendASCII(config::kSuperBoostsFolderName);
    const base::FilePath folder = root.AppendASCII(change.id);
    const std::string shown = std::string(config::kSuperBoostsFolderName) + "/" + change.id + "/";
    const base::FilePath toml_path = folder.AppendASCII(config::kBoostFileName);
    const std::string toml = change.http_toml ? config::NewZapBoostToml() : std::string();

    bool made_folder = false;
    if (change.create) {
      if (change.remove) return refuse(config::WriteStatus::kEditRefused, "There is nothing to take out of a boost that is not there");
      // Nothing is made where the rule would be refused.
      if (const config::PreparedWrite dry = config::AddZap(std::nullopt, change.selector, change.date); dry.status != config::WriteStatus::kOk) {
        return refuse(dry.status, dry.message);
      }
      if (ConfigFolderIsLinked(options_.config_folder, options_.home_folder)) {
        return refuse(config::WriteStatus::kRefusedSymlink, "Your config folder is a link (managed elsewhere), so Crescent doesn't write to it.");
      }
      if (base::IsLink(root)) return refuse(config::WriteStatus::kRefusedSymlink, "superboosts is a link (managed elsewhere), so Crescent doesn't write to it.");
      if (!base::CreateDirectory(root)) return refuse(config::WriteStatus::kIoError, "superboosts could not be made in your config folder");
      // A folder that has appeared since the page was looked at is somebody's: what is in it decides what a rule there would do.
      switch (CreateNewFolder(folder)) {
        case config::CreateOutcome::kCreated:
          made_folder = true;
          break;
        case config::CreateOutcome::kExists:
          return refuse(config::WriteStatus::kFileChanged, shown + " has appeared since; try again");
        case config::CreateOutcome::kFailed:
          return refuse(config::WriteStatus::kIoError, shown + " could not be made");
      }
    }
    // Takes away what was made here, when the Zap cannot be written. A folder that has anything else in it stays.
    const auto undo_folder = [&] {
      if (!made_folder) return;
      if (change.http_toml) {
        std::string now;
        if (ReadRegularFile(toml_path, config::kMaxBoostFileBytes + 1, &now) == ReadOutcome::kOk && now == toml) {
          if (base::DeleteFile(toml_path)) NoteWrite(shown + config::kBoostFileName, std::nullopt);
        }
      }
      base::DeleteFile(folder);  // only when it is empty
    };
    auto refuse_and_undo = [&](config::WriteStatus status, std::string message) {
      undo_folder();
      return refuse(status, std::move(message));
    };
    if (const BoostWriteBlock block = CheckBoostWrite(options_.config_folder, options_.home_folder, change.id); block.status != config::WriteStatus::kOk) {
      return refuse_and_undo(block.status, block.message);
    }
    if (change.create && change.http_toml) {
      const WriteTarget target{toml_path, shown + config::kBoostFileName, change.id};
      ConfigWriteResult made = ReplaceUserFile(
          target.shown,
          [&](const std::optional<std::string>& existing) {
            config::PreparedWrite out;
            if (existing) {
              out.status = config::WriteStatus::kFileChanged;
              out.message = target.shown + " has appeared since; try again";
            } else {
              out.text = toml;
            }
            return out;
          },
          [&](const std::string& back) { return back == toml; }, /*guard_links=*/true, /*plan_only=*/false, &target);
      if (!made.ok()) return refuse_and_undo(made.status, made.message);
    }

    // boost.toml says which pages the rule acts on, so it has to be what was looked at.
    std::optional<std::string> boost_file;
    {
      std::string text;
      switch (ReadRegularFile(toml_path, config::kMaxBoostFileBytes + 1, &text)) {
        case ReadOutcome::kOk:
          boost_file = std::move(text);
          break;
        case ReadOutcome::kAbsent:
          break;
        default:
          return refuse_and_undo(config::WriteStatus::kIoError, shown + config::kBoostFileName + " could not be read");
      }
    }
    if (config::BoostFileSeen(boost_file) != change.toml_seen) {
      return refuse_and_undo(config::WriteStatus::kFileChanged, shown + config::kBoostFileName + " changed since it was looked at; try again");
    }

    const WriteTarget target{folder.AppendASCII(config::kBoostZapFileName), shown + config::kBoostZapFileName, change.id};
    if (OwnedByAnother(target.path)) {
      return refuse_and_undo(config::WriteStatus::kRefusedReadOnly, target.shown + " belongs to another user, so Crescent does not change it.");
    }
    std::string written;
    const Unchanged boost_toml{toml_path, change.toml_seen};
    result.write = ReplaceUserFile(
        target.shown,
        [&](const std::optional<std::string>& existing) {
          config::PreparedWrite out;
          if (config::BoostFileSeen(existing) != change.zap_seen) {
            out.status = config::WriteStatus::kFileChanged;
            out.message = target.shown + " changed since it was looked at; try again";
          } else if (!change.remove) {
            out = config::AddZap(existing, change.selector, change.date);
          } else if (existing) {
            out = config::RemoveZap(*existing, change.selector, change.index);
          } else {
            out.status = config::WriteStatus::kUnchanged;
          }
          written = out.text;
          return out;
        },
        [&](const std::string& back) { return back == written; }, /*guard_links=*/true, /*plan_only=*/false, &target, &boost_toml);
    if (!result.write.replaced) {
      if (result.write.status != config::WriteStatus::kUnchanged) undo_folder();
      return result;
    }
    result.toml_seen = change.toml_seen;
    result.zap_seen = config::BoostFileSeen(written);
    return result;
  }

  // Why this run does not write the person's files by itself: safe mode, or a copy with a data folder of its own.
  std::string NoWriteReason() const {
    if (options_.safe_mode.has_value() && options_.safe_mode->on) return "Crescent is in safe mode, so it does not write to your config folder";
    return "This copy of Crescent runs with its own data folder, so it does not write to your config folder";
  }

  // With `plan_only` nothing is written: the answer says what a write would do. With `only_from`, the write is made only from the text of that hash.
  config::KeybindingsSaved ChangeKeybindings(config::KeybindingsChange change, std::string only_from, bool plan_only) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    const std::string file = config::kKeybindingsFileName;
    config::KeybindingsSaved result;
    if (!options_.may_save_themes) {
      result.message = NoWriteReason();
      return result;
    }
    config::KeybindingsChanged changed;
    const ConfigWriteResult written = ReplaceUserFile(
        file,
        [&](const std::optional<std::string>& existing) {
          result.from = KeybindingsHash(existing);
          config::PreparedWrite prepared;
          if (!only_from.empty() && result.from != only_from) {
            prepared.status = config::WriteStatus::kFileChanged;
            return prepared;
          }
          changed = config::ChangeKeybindings(existing, CurrentOs(), CommandEntryKeyIds().runs, change);
          result.to = changed.changed ? KeybindingsHash(changed.text) : result.from;
          prepared.status = !changed.ok      ? config::WriteStatus::kEditRefused
                            : changed.changed ? config::WriteStatus::kOk
                                              : config::WriteStatus::kUnchanged;
          prepared.text = changed.text;
          prepared.message = changed.problem;
          return prepared;
        },
        [&](const std::string& back) { return back == changed.text; }, /*guard_links=*/true, plan_only);
    result.ok = written.ok();
    result.changed = changed.changed;
    result.replaced = written.replaced;
    result.file_changed = written.status == config::WriteStatus::kFileChanged;
    result.message = result.file_changed ? file + " changed while saving; try again" : written.message;
    result.taken = changed.taken;
    if (result.ok) {
      result.still_taken = std::move(changed.still_taken);
      result.skipped = std::move(changed.skipped);
    }
    return result;
  }

  // The one-time move of the shortcuts Settings saved before (config::RunShortcutsMove). All of it is one turn of the file sequence, so no change of the file
  // that Settings asks for, from this window or another, comes before the record says the move is done.
  config::KeybindingsSaved MoveShortcuts(config::KeybindingsChange change) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (!options_.may_save_themes) return ChangeKeybindings(std::move(change), std::string(), /*plan_only=*/false);  // refused, with why
    const base::AutoReset<ConfigWriter> writes(&writer_, ConfigWriter::kUpdate);
    class Steps final : public config::ShortcutsMoveSteps {
      STACK_ALLOCATED();

     public:
      Steps(Worker& worker, const config::KeybindingsChange& change) : worker_(worker), change_(change) {}
      bool ReadRecord(std::optional<config::ShortcutsMoveRecord>* record) override { return worker_.ReadMoveRecord(record); }
      bool WriteRecord(const config::ShortcutsMoveRecord& record) override {
        const bool written = worker_.WriteMoveRecord(record);
        finished_ = finished_ || (written && record.done);
        return written;
      }
      std::optional<std::string> HashKeys() override { return worker_.HashKeybindings(); }
      config::KeybindingsSaved Plan() override { return worker_.ChangeKeybindings(change_, std::string(), /*plan_only=*/true); }
      config::KeybindingsSaved Write(const std::string& from) override {
        if (worker_.options_.before_move_write_for_testing) worker_.options_.before_move_write_for_testing.Run();
        return worker_.ChangeKeybindings(change_, from, /*plan_only=*/false);
      }
      bool finished() const { return finished_; }  // this try recorded the move as done

     private:
      Worker& worker_;
      const config::KeybindingsChange& change_;
      bool finished_ = false;
    };
    Steps steps(*this, change);
    const config::KeybindingsSaved result = config::RunShortcutsMove(steps, change.left_out);
    // What the move left out, or why it did not happen, goes into config-status.json, in place of what an earlier try of this session said. A try that found it
    // done already says nothing new. Where the answer has no list of its own, what could not be read was still left out.
    if (!result.ok || steps.finished()) {
      keys_notes_ = result.skipped.empty() ? change.left_out : result.skipped;
      if (!result.ok) {
        const std::string why = result.replaced
                                    ? result.message
                                    : "The shortcuts saved in Settings were not moved into " + std::string(config::kKeybindingsFileName) + ": " + result.message;
        keys_notes_.insert(keys_notes_.begin(), why);
      }
      if (status_written_) WriteStatusFile();
    }
    return result;
  }

  // The move's record (kShortcutsMoveFileName). False: it cannot be read (or there is nowhere to keep it); `record` stays empty when there is none.
  bool ReadMoveRecord(std::optional<config::ShortcutsMoveRecord>* record) const {
    if (options_.shortcuts_move_file.empty()) return false;
    // Only a plain file of its own is read: a pipe would be waited on, and a link can be anything.
    std::string text;
    const ReadOutcome read = ReadOwnRegularFile(options_.shortcuts_move_file, kMaxMoveRecordBytes, &text);
    if (read == ReadOutcome::kAbsent) return true;
    if (read != ReadOutcome::kOk) return false;
    const std::optional<base::DictValue> saved = base::JSONReader::ReadDict(text, base::JSON_PARSE_RFC);
    const std::string* from = saved ? saved->FindString("from") : nullptr;
    const std::string* to = saved ? saved->FindString("to") : nullptr;
    const std::optional<bool> done = saved ? saved->FindBool("done") : std::nullopt;
    // A record that is not as written says nothing about the file: taken at its word, it could end a move that never happened.
    if (!from || !to || !done || !IsKeybindingsHash(*from) || !IsKeybindingsHash(*to)) return false;
    record->emplace(config::ShortcutsMoveRecord{*from, *to, *done});
    // The sentences only say what was left out: nothing is decided by them, so what is not one is passed over.
    if (const base::ListValue* notes = saved->FindList("notes")) {
      for (const base::Value& note : *notes) {
        if (note.is_string() && (*record)->notes.size() < config::kMaxMoveNotes) (*record)->notes.push_back(note.GetString());
      }
    }
    return true;
  }

  bool WriteMoveRecord(const config::ShortcutsMoveRecord& record) const {
    base::DictValue saved;
    saved.Set("from", record.from);
    saved.Set("to", record.to);
    saved.Set("done", record.done);
    base::ListValue notes;
    for (const std::string& note : record.notes) notes.Append(note);
    saved.Set("notes", std::move(notes));
    std::string json;
    return !options_.shortcuts_move_file.empty() && base::JSONWriter::Write(saved, &json) &&
           base::ImportantFileWriter::WriteFileAtomically(options_.shortcuts_move_file, json);
  }

  // keybindings.toml as it is now, as KeybindingsHash names it; none when it cannot be read.
  std::optional<std::string> HashKeybindings() {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (options_.config_folder.empty()) return std::nullopt;
    const base::FilePath path = UserPath(config::kKeybindingsFileName);
    const config::UserRead read = ReadUserFile(path, MakeFingerprint(path));
    if (read.kind == config::UserRead::Kind::kMissing) return KeybindingsHash(std::nullopt);
    if (read.kind != config::UserRead::Kind::kContent) return std::nullopt;
    return KeybindingsHash(read.text);
  }

  // Why a file Crescent may only change where it is the person's own, plain file is left alone (the rules of Reset and the migrations, config::kExampleFiles),
  // as a sentence; empty when it may be changed.
  std::string LinkProblem(const std::string& file, const Fingerprint& fingerprint) const {
    if (fingerprint.is_link || HardLinked(fingerprint)) return file + " is a link to another file";
    if (FolderLinked()) return "Your config folder is a link (managed elsewhere), so Crescent doesn't write to it";
    if (OwnedByAnother(options_.config_folder) || OwnedByAnother(options_.config_folder.AppendASCII(file))) {
      return file + " or its folder belongs to another user, so Crescent does not change it";
    }
    return {};
  }

#if !BUILDFLAG(IS_WIN)
  // Why entry sync leaves `file` alone; empty when it may go on.
  std::string EntriesProblem(const std::string& file) const {
    if (!options_.may_save_themes) return "This run does not change your config folder";
    if (options_.persons_folder_elsewhere) return "This config folder is the one of another run of Crescent, so this run does not sync it";
    if (options_.config_folder.empty()) return "There is no config folder: " + options_.folder_error;
    if (!ConfigEntryAdapter(file)) return file + " has no entries that sync";
    // A second name that a crash left on the file would read as a hard link.
    RemoveOwnLeftovers();
    // (A modes/ that is a link, or is no folder, is said by the pass itself, and so is each mode that is one.)
    return LinkProblem(file, file == sync::kEntryModesFile ? Fingerprint() : MakeFingerprint(UserPath(file)));
  }

  // What menus.toml and layout.toml are read with: a click of a widget can name a command too. commands.jsonc is read first when it was edited since: an entry must not be sent by what its command
  // was a moment ago.
  sync::EntryCommands CommandsFor(const std::string& file) {
    sync::EntryCommands commands;
    if (file == config::kCommandsFileName) {  // the limit is of both files together, so an entry is added only where the local ones keep their room
      if (LocalFileDiffers(config::kLocalCommandsFileName) || FileChanged(config::kLocalCommandsFileName)) ReloadAfterChange(config::kCommandsFileName);
      commands.local = entries_[config::kLocalCommandsFileName].merged;
    }
    if (!ReadWithCommands(file)) return commands;
    commands.files = sync::EntryCommandFiles(sync::providers::OpenSslCrypto().table(), options_.config_folder.value());  // before they are read: an edit in between is one that is seen later
    // local/commands.jsonc by its text (LocalFileDiffers): behind a linked local/ its fingerprint may be what it was.
    const bool local_differs = LocalFileDiffers(config::kLocalCommandsFileName);
    if (local_differs || FileChanged(config::kCommandsFileName) || FileChanged(config::kLocalCommandsFileName)) ReloadAfterChange(config::kCommandsFileName);
    const bool known = !LocalCommandsUnknown();
    if (const auto& resolved = entries_[config::kCommandsFileName].commands; resolved && known) commands.entries = resolved->entries;
    commands.ids = CommandEntryKeyIds(/*with_entries=*/known);
    commands.known = known;
    return commands;
  }
  // local/commands.jsonc is there, or may be, and nothing of it has been read since the browser started: it has a mistake or cannot be read. Or its folder leads nowhere now, whatever was read of it
  // before: the commands stay in use, but the file may be another one by the time that the folder is back. What an id does here is then not known, since an entry there may start a program under it: no menu entry that names a command of the person's is sent, or taken from another computer.
  bool LocalCommandsUnknown() {
    const Entry& local = entries_[config::kLocalCommandsFileName];
    if (local.fingerprint.folder_unreachable) return true;
    if (local.last_good_user.has_value()) return false;
    const config::FileState state = local.status.state;
    return state != config::FileState::kMissing && state != config::FileState::kOk && state != config::FileState::kSymlink;
  }

  // The notes that a call left on the disk are the ones that count from now on, and may say something else of where a menu entry came from, also when no file changed.
  void KeepCheckpoint(const base::FilePath& notes_file, const std::string& problem, const sync::EntryNotes& notes) {
    entry_notes_file_ = notes_file;
    if (problem.empty() && !notes.id.empty()) entry_checkpoint_ = sync::EntryCheckpoint{notes.id, notes.count};
  }
  // Reads again what a call for `file` changed on the disk, as an edit of it is read.
  void ReadAfterEntries(const std::string& file, bool written) {
    if (file != sync::kEntryModesFile) {
      if (FileChanged(file)) ReloadAfterChange(file);
    } else if (written || (!modes_stamp_.empty() && ModesStamp(ListModes()) != modes_stamp_)) {  // (without a modes/ there was no stamp, and the first mode makes the folder)
      Reload(/*only_changed=*/true);
    }
  }
  void LookAtArrivals() {
    const Entry& menus = entries_[config::kMenusFileName];
    if (menus.loaded && ArrivedNow(menus.merged, entries_[config::kLocalMenusFileName].merged) != menus.arrived) ReloadAfterChange(config::kMenusFileName);
  }

  ConfigEntriesRead ReadEntries(std::string file, base::FilePath notes_file, ConfigEntriesKnown known, scoped_refptr<ConfigEntriesCancel> cancel) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    std::string problem = EntriesProblem(file);
    if (problem.empty() && cancel && cancel->data.load()) problem = "This look at " + file + " was given up";  // it binds the notes, marks the folder and settles: nothing for a pass that is over
    if (!problem.empty()) {
      ConfigEntriesRead refused;
      refused.problem = std::move(problem);
      return refused;
    }
    ConfigEntriesRead read = ReadConfigEntries(options_.config_folder, file, notes_file, known, &saves_, cancel.get(), CommandsFor(file));
    KeepCheckpoint(notes_file, read.problem, read.notes);
    ReadAfterEntries(file, /*written=*/false);  // settling can put a save of the person's back
    LookAtArrivals();
    return read;
  }

  ConfigEntriesWritten WriteEntries(std::string file, base::FilePath notes_file, ConfigEntriesRead read, std::vector<sync::EntryStep> steps, scoped_refptr<ConfigEntriesCancel> cancel) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (std::string problem = EntriesProblem(file); !problem.empty()) {
      ConfigEntriesWritten refused;
      refused.problem = std::move(problem);
      return refused;
    }
    ConfigEntriesWritten written = WriteConfigEntries(options_.config_folder, file, notes_file, read, steps, cancel.get(), CommandsFor(file));
    KeepCheckpoint(notes_file, written.problem, written.notes);
    if (history_) {
      auto note = [this](const std::string& name, const sync::EntryWriteResult& result) {
        if (result.outcome == sync::EntryWrite::kWritten) history_->NoteWrite(name, result.removed ? std::nullopt : std::optional<std::string>(result.text), config::HistorySource::kSync);
      };
      if (file != sync::kEntryModesFile) note(file, written.result);
      for (const auto& [name, result] : written.files) note(name, result);
    }
    ReadAfterEntries(file, written.result.outcome == sync::EntryWrite::kWritten);
    LookAtArrivals();
    return written;
  }

  ConfigEntryNotes NoteEntrySend(std::string file, base::FilePath notes_file, std::optional<sync::EntryCheckpoint> checkpoint, std::optional<fs::Identity> read_from,
                                 std::optional<fs::Identity> modes_from, sync::EntryNoteChange change, scoped_refptr<ConfigEntriesCancel> cancel) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (std::string problem = EntriesProblem(file); !problem.empty()) {
      ConfigEntryNotes refused;
      refused.problem = std::move(problem);
      return refused;
    }
    sync::EntryCommands commands = CommandsFor(file);
    ConfigEntryNotes noted = NoteConfigEntrySend(options_.config_folder, file, notes_file, checkpoint, read_from, change, cancel.get(), commands, modes_from);
    noted.commands = std::move(commands);
    KeepCheckpoint(notes_file, noted.problem, noted.notes);
    return noted;
  }

  ConfigEntryNotes ChangeEntryNotes(base::FilePath notes_file, std::optional<sync::EntryCheckpoint> checkpoint, base::OnceCallback<void(sync::EntryNotes*)> change) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    ConfigEntryNotes changed = ChangeConfigEntryNotes(notes_file, checkpoint, std::move(change));
    KeepCheckpoint(notes_file, changed.problem, changed.notes);
    return changed;
  }
#endif

  ConfigExampleResult CopyExample(std::string file) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    using Status = ConfigExampleResult::Status;
    if (!config::HasExample(file)) return Answer(Status::kRefused, file + " has no example");
    if (options_.config_folder.empty()) return Answer(Status::kFailed, "There is no config folder: " + options_.folder_error);
    const base::FilePath user_path = UserPath(file);
    const std::string exists = file + " already exists; nothing was copied";
    const Fingerprint fingerprint = MakeFingerprint(user_path);
    if (fingerprint.is_link || fingerprint.presence == Presence::kPresent) {
      ReloadAfterChange(file);  // it appeared since Settings looked
      return Answer(Status::kExists, exists);
    }
    if (fingerprint.presence == Presence::kUnreadable) return Answer(Status::kFailed, "The config folder can't be read, so " + file + " was not created");
    const std::optional<std::string> example = ReadExample(file);
    if (!example.has_value()) return Answer(Status::kFailed, "Crescent's example of " + file + " could not be read");
    if (!base::CreateDirectory(options_.config_folder)) return Answer(Status::kFailed, "The config folder could not be created");
    StagedFile staged;
    const Placed made = staged.Create(user_path, *example, 0600) ? PlaceNew(staged, user_path) : Placed::kFailed;
    if (made == Placed::kPlaced) NoteWrite(file, *example);
    ReloadAfterChange(file);
    if (made == Placed::kExists) return Answer(Status::kExists, exists);
    if (made == Placed::kUnsupported) return Answer(Status::kFailed, CannotCreate(file));
    if (made == Placed::kFailed) return Answer(Status::kFailed, file + " could not be written (is the folder read-only?)");
    return Answer(Status::kDone, file + " was created from the example");
  }

  ThemeSaved SaveTheme(config::SavedTheme theme) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    ThemeSaved saved = WriteNewTheme(std::move(theme));
    // Read here, and handed back with the answer: the reload below, and the watcher after it, then find nothing new, so the theme is installed once.
    if (saved.result.ok) LookAtThemes(/*wait_for_swap=*/true);
    if (options_.before_replace_for_testing) options_.before_replace_for_testing.Run(4);
    Reload(/*only_changed=*/true);  // the config folder may have just been made
    // Taken after the reload, which may have read a newer list and sent it already: the answer must not put an older one in its place.
    if (saved.result.ok) saved.themes = themes_;
    if (status_written_) WriteStatusFile();
    return saved;
  }

  ConfigExampleResult ResetFile(std::string file) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    using Status = ConfigExampleResult::Status;
    if (!config::HasExample(file)) return Answer(Status::kRefused, file + " has no example");
    if (options_.config_folder.empty()) return Answer(Status::kFailed, "There is no config folder: " + options_.folder_error);
    // Whatever the answer, Settings then shows the file as it is now.
    ConfigExampleResult result = ResetNow(file);
    ReloadAfterChange(file);
    return result;
  }

  std::map<std::string, std::pair<std::string, std::string>> TakeMigratedTexts(std::string* folder) {
    *folder = migrated_folder_;
    return std::move(migrated_texts_);
  }
  std::vector<config::MigrationResult> RunMigrations() {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    using Outcome = config::MigrationResult::Outcome;
    std::vector<config::MigrationResult> results;
    const base::FilePath& markers = options_.migration_markers;
    if (markers.empty() || options_.config_folder.empty() || options_.defaults_folder.empty()) return results;
    const base::FilePath shipped = options_.defaults_folder.AppendASCII(kShippedMigrationsName);
    if (!base::DirectoryExists(shipped)) return results;
    std::vector<std::string> names;
    base::FileEnumerator all(shipped, /*recursive=*/false, base::FileEnumerator::FILES);
    for (base::FilePath path = all.Next(); !path.empty(); path = all.Next()) names.push_back(path.BaseName().AsUTF8Unsafe());
    const bool recorded_before = base::DirectoryExists(markers);
    std::vector<std::string> done;
    base::FileEnumerator marked(markers, /*recursive=*/false, base::FileEnumerator::FILES);
    for (base::FilePath path = marked.Next(); !path.empty(); path = marked.Next()) {
      const std::string name = path.BaseName().AsUTF8Unsafe();
      if (base::EndsWith(name, ".done")) done.push_back(name.substr(0, name.size() - 5));
    }
    // A new install: this data directory has never looked, and the person has none of the files.
    bool has_files = false;
    for (const char* name : config::kExampleFiles) {
      has_files = has_files || MakeFingerprint(UserPath(name)).presence != Presence::kAbsent;
    }
    const config::MigrationSchedule schedule = config::ScheduleMigrations(names, done, !recorded_before && !has_files);
    for (const std::string& name : schedule.bad_names) LOG(WARNING) << "Crescent config: " << name << " is not a migration's name; it is not run";
    // Without a place to record them nothing runs: the new-install rule would otherwise be lost.
    if (!base::CreateDirectory(markers)) {
      LOG(WARNING) << "Crescent config: the migration markers cannot be written, so no migration runs";
      return results;
    }
    auto mark = [&markers](const std::string& id) {
      if (!base::WriteFile(markers.AppendASCII(id + ".done"), "")) LOG(WARNING) << "Crescent config: migration " << id << " could not be recorded";
    };
    for (const std::string& id : schedule.mark_only) mark(id);
    results = config::RunScheduledMigrations(
        schedule.run,
        [&shipped](const std::string& id, std::string* why) -> std::optional<std::string> {
          std::string text;
          const ReadOutcome read = ReadRegularFile(shipped.AppendASCII(id + ".toml"), config::kMaxMigrationBytes, &text);
          if (read == ReadOutcome::kOk) return text;
          *why = read == ReadOutcome::kTooLarge ? "it is larger than 64 KiB" : "it cannot be read";
          return std::nullopt;
        },
        [this](const config::Migration& migration) { return Migrate(migration); }, mark);
    for (const config::MigrationResult& result : results) {
      if (result.outcome != Outcome::kDone) {
        LOG(WARNING) << "Crescent config: migration " << result.id << " " << config::MigrationOutcomeName(result.outcome) << ": " << result.detail;
      } else if (!result.backup.empty()) {
        LOG(INFO) << "Crescent config: migration " << result.id << " changed " << result.file << "; the previous file is " << result.backup;
      }
    }
    return results;
  }

  // What the Profiles lack of what rules.toml names (crescent/rules_file.h), for rules.toml's entry of config-status.json.
  void SetRulesNotes(std::vector<std::string> notes) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (notes == rules_notes_) return;
    rules_notes_ = std::move(notes);
    if (status_written_) WriteStatusFile();
  }

  void SetModPanels(std::string profile, std::vector<std::string> mods, std::vector<std::string> pages) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    const bool known = !mod_panels_.empty();
    const std::set<std::string> before = PanelMods();
    const std::set<std::string> pages_before = PageMods();
    mod_panels_[profile] = std::move(mods);
    mod_pages_[profile] = std::move(pages);
    // Before the first load there is nothing to read again; that load uses them.
    if ((known && PanelMods() == before && PageMods() == pages_before) || !entries_[config::kLayoutFileName].loaded) return;
    UpdateBatch batch;
    batch.folder_exists = folder_exists_;
    for (const char* name : {config::kKeybindingsFileName, config::kMenusFileName, config::kLayoutFileName}) {
      if (LoadOne(name)) AddUpdate(&batch, name);
    }
    // The status document also says which panels of layout.toml do nothing.
    Publish(std::move(batch), true);
  }

 private:
  struct Entry {
    bool loaded = false;
    std::optional<config::Value> last_good_user;
    config::FileStatus status;
    config::Value merged;
    std::optional<config::LinksResolved> links;  // links.toml only, from `merged`
    std::optional<config::CommandsResolved> commands;  // commands.jsonc only, from `merged` and local/commands.jsonc's
    std::optional<config::KeybindingsResolved> keys;  // keybindings.toml only, from `keys_text` and commands.jsonc's ids
    std::string keys_text;  // keybindings.toml only: the last text that parsed (the warnings name its lines), empty when there is no file
    std::optional<config::MenusResolved> menus;  // menus.toml only, from `merged`, local/menus.toml's and commands.jsonc's ids
    std::optional<config::LiveFoldersResolved> live;  // live-folders.toml only, from `merged` and local/live-folders.toml's
    std::optional<config::LayoutResolved> layout;  // layout.toml only, from `merged` and commands.jsonc's ids
    std::optional<config::RulesResolved> rules;  // rules.toml only, from `merged` and local/rules.toml's
    std::optional<config::DownloadsResolved> downloads;  // downloads.toml only, from `merged` and local/downloads.toml's
    std::map<std::string, std::string> places_in_force;  // local/paths.toml only, from `merged`
    std::set<std::string> arrived;  // menus.toml only: the nodes that came from another computer, from `merged`, local/menus.toml's and the notes of entry sync
    Fingerprint fingerprint;
    // What the last load of this file actually used: how the read ended, and a hash of the text (the look at a linked local/ compares these with a new read).
    config::UserRead::Kind read_kind = config::UserRead::Kind::kMissing;
    std::string content_hash;
    std::unique_ptr<HeardWatcher> target_watcher;
    base::FilePath watched_target;
  };

  // Puts the text `make` gives for the user file (none: there is no file) in its place, with the refusals, backup and checks ConfigService::WriteValue describes.
  // `verify` is asked about the text read back. With `guard_links`, LinkProblem is asked too, before the file is read and again right before it is replaced. With
  // `plan_only`, everything up to the new text happens and nothing is written.
  ConfigWriteResult ReplaceUserFile(const std::string& file,
                                    base::FunctionRef<config::PreparedWrite(const std::optional<std::string>&)> make,
                                    base::FunctionRef<bool(const std::string&)> verify, bool guard_links = false, bool plan_only = false,
                                    const WriteTarget* target = nullptr, const Unchanged* also = nullptr) {
    ConfigWriteResult result;
    auto refuse = [&result](config::WriteStatus status, std::string message) {
      result.status = status;
      result.message = std::move(message);
      return result;
    };
    if (!target && !config::IsKnownFile(file)) return refuse(config::WriteStatus::kEditRefused, file + " is not a Crescent config file");
    // A .jsonc file (commands.jsonc) is not written here: Settings has no control that would change it. Shared files and entry sync change one entry of it, each on its own path.
    if (!target && !config::IsWritableFormat(file)) return refuse(config::WriteStatus::kEditRefused, file + ": Crescent reads this file but never changes it; edit it yourself");
    if (options_.config_folder.empty()) return refuse(config::WriteStatus::kIoError, "There is no config folder: " + options_.folder_error);
    const base::FilePath user_path = target ? target->path : options_.config_folder.AppendASCII(file);
    const base::FilePath backup_path = target ? target->path.AddExtensionASCII("bak") : options_.config_folder.AppendASCII(file + ".bak");
    // Why a link or another user's file is in the way, for the guarded writes.
    auto link_problem = [&](const Fingerprint& fingerprint) {
      if (!target) return LinkProblem(file, fingerprint);
      if (HardLinked(fingerprint)) return target->shown + " is a link to another file";
      return CheckBoostWrite(options_.config_folder, options_.home_folder, target->boost).message;
    };

    // What a crash left of an earlier write goes first: a second name it left on a file would read as a hard link.
    if (!plan_only) {
      if (target) {
        RemoveLeftovers(target->path.DirName());  // CheckBoostWrite has found the folder to be a plain one of this user's
      } else {
        RemoveOwnLeftovers();
      }
    }
    // What the file looked like before it was read. Right before the replacement it is looked at again: an editor's save, or a swap for a symbolic link, in the
    // meantime must not be lost or followed.
    const Fingerprint before_read = MakeFingerprint(user_path);
    if (guard_links) {
      if (std::string why = link_problem(before_read); !why.empty()) return refuse(config::WriteStatus::kRefusedSymlink, std::move(why));
    }
    if (before_read.is_link) {
      return refuse(config::WriteStatus::kRefusedSymlink, file + ": " + config::WriteStatusMessage(config::WriteStatus::kRefusedSymlink));
    }
    std::optional<std::string> existing;
    switch (before_read.presence) {
      case Presence::kUnreadable:
        return refuse(config::WriteStatus::kIoError, file + " could not be read");
      case Presence::kAbsent:
        break;
      case Presence::kPresent: {
        if (before_read.kind == Kind::kDirectory) return refuse(config::WriteStatus::kIoError, file + " is a folder");
        if (before_read.kind != Kind::kRegular) return refuse(config::WriteStatus::kIoError, file + " is not a regular file, so Crescent does not change it");
        if (!base::PathIsWritable(user_path)) {
          return refuse(config::WriteStatus::kRefusedReadOnly, file + ": " + config::WriteStatusMessage(config::WriteStatus::kRefusedReadOnly));
        }
        if (before_read.size > static_cast<int64_t>(config::kMaxUserFileBytes)) {
          return refuse(config::WriteStatus::kRefusedTooLarge, file + ": " + config::WriteStatusMessage(config::WriteStatus::kRefusedTooLarge));
        }
        std::string text;
        switch (ReadRegularFile(user_path, config::kMaxUserFileBytes + 1, &text)) {
          case ReadOutcome::kOk:
            break;
          case ReadOutcome::kTooLarge:
            return refuse(config::WriteStatus::kRefusedTooLarge, file + ": " + config::WriteStatusMessage(config::WriteStatus::kRefusedTooLarge));
          case ReadOutcome::kNotRegular:
            return refuse(config::WriteStatus::kIoError, file + " is not a regular file, so Crescent does not change it");
          case ReadOutcome::kAbsent:
          case ReadOutcome::kFailed:
            return refuse(config::WriteStatus::kIoError, file + " could not be read");
        }
        existing = std::move(text);
        break;
      }
    }

    config::PreparedWrite prepared = make(existing);
    if (prepared.status == config::WriteStatus::kUnchanged) {
      result.status = config::WriteStatus::kUnchanged;
      return result;
    }
    if (prepared.status != config::WriteStatus::kOk) return refuse(prepared.status, prepared.message);

    if (plan_only) {
      result.status = config::WriteStatus::kOk;
      return result;
    }

    if (!base::CreateDirectory(options_.config_folder)) {
      return refuse(config::WriteStatus::kIoError, "The config folder could not be created");
    }
    const std::string unwritable = file + " could not be written (is the folder read-only?)";
    auto hook = [&](int phase) {
      if (options_.before_replace_for_testing) options_.before_replace_for_testing.Run(phase);
    };
    // 1. The one rolling backup is a copy of what the change was made from. The file itself is never moved: it has its name until the new one takes it.
    if (existing.has_value()) {
      StagedFile copy;
      if (!copy.Create(backup_path, *existing, std::nullopt) || !copy.MoveTo(backup_path)) {
        return refuse(config::WriteStatus::kIoError, file + ".bak could not be written, so " + file + " was not changed");
      }
    }
    hook(1);
    auto changed_meanwhile = [&] {
      if (MakeFingerprint(user_path) != before_read || (guard_links && !link_problem(before_read).empty())) return true;
      if (also) {
        std::string other;
        const ReadOutcome outcome = ReadRegularFile(also->path, config::kMaxBoostFileBytes + 1, &other);
        if (outcome != ReadOutcome::kOk && outcome != ReadOutcome::kAbsent) return true;
        if (config::BoostFileSeen(outcome == ReadOutcome::kOk ? std::optional<std::string>(std::move(other)) : std::nullopt) != also->seen) return true;
      }
      std::string now;
      return existing.has_value() && (ReadRegularFile(user_path, config::kMaxUserFileBytes + 1, &now) != ReadOutcome::kOk || now != *existing);
    };
    auto refuse_changed = [&] {
      Reload(/*only_changed=*/true);  // whatever the editor did is news, whether or not the watcher has said so yet
      return refuse(config::WriteStatus::kFileChanged, file + " changed while saving; try again");
    };
    // 2. The new text, whole and on disk, in a file that does not have the name yet, with what the old file had besides its text.
    StagedFile new_text;
    if (!new_text.Create(user_path, prepared.text, std::nullopt)) return refuse(config::WriteStatus::kIoError, unwritable);
    if (existing.has_value() && !KeepMetadata(user_path, new_text.path())) {
      if (changed_meanwhile()) return refuse_changed();
      return refuse(config::WriteStatus::kIoError, PermissionsLost(file));
    }
    hook(2);
    // 3. The last look: the same file, with the same bytes.
    if (changed_meanwhile()) return refuse_changed();
    hook(5);  // an editor that saves from here on is overwritten, as by any editor: no call replaces a file only if it is unchanged
    // 4. One rename, the only step that touches the name. Nothing is taken back after it.
    if (!existing.has_value()) {
      // A new file: it takes its name only if nothing has it.
      switch (PlaceNew(new_text, user_path)) {
        case Placed::kPlaced:
          break;
        case Placed::kExists:
          return refuse_changed();
        case Placed::kUnsupported:
          return refuse(config::WriteStatus::kIoError, CannotCreate(file));
        case Placed::kFailed:
          return refuse(config::WriteStatus::kIoError, unwritable);
      }
    } else if (!new_text.MoveTo(user_path)) {
      return refuse(config::WriteStatus::kIoError, unwritable);
    }
    result.replaced = true;
    NoteWrite(file, prepared.text);

    // Read it back and check it holds what was asked (and nothing the editor should not have changed was lost: the portable self-check did that on the text).
    std::string back;
    bool verified = ReadRegularFile(user_path, config::kMaxUserFileBytes + 1, &back) == ReadOutcome::kOk;
    if (verified) verified = verify(back);
    // Whatever the check says, the loader reads the file as it is now and tells everyone. A boost's file is not a known one: the look at superboosts/ tells the engine.
    if (target) {
      Reload(/*only_changed=*/true);
    } else {
      ReloadAfterChange(file);
    }
    if (!verified) {
      return refuse(config::WriteStatus::kVerifyFailed, file + ": the file read back does not hold the change; the previous version is in " + file + ".bak");
    }
    result.status = config::WriteStatus::kOk;
    return result;
  }

  // For the history: `file` (below the config folder) holds `bytes` now, or is gone. Right after the one call that did it, with the very bytes, and before anything is read again: the text is
  // searched and hashed here, and between the last look at a file and its rename that would be time in which an editor's save is lost.
  void NoteWrite([[maybe_unused]] const std::string& file, [[maybe_unused]] const std::optional<std::string>& bytes) {
#if !BUILDFLAG(IS_WIN)
    if (history_) history_->NoteWrite(file, bytes, writer_ == ConfigWriter::kUpdate ? config::HistorySource::kUpdate : config::HistorySource::kSettings);
#endif
  }
  // It was taken away again.
  void DropNote([[maybe_unused]] const std::string& file) {
#if !BUILDFLAG(IS_WIN)
    if (history_) history_->DropNote(file);
#endif
  }
  // At the end of every read of the files, when what was read is on its way to the windows.
  void RecordChanges() {
#if !BUILDFLAG(IS_WIN)
    if (history_) history_->Record();
#endif
  }

  // RemoveLeftovers, only in a plain folder of this user's.
  void RemoveOwnLeftovers() const {
    if (options_.config_folder.empty() || FolderLinked() || OwnedByAnother(options_.config_folder)) return;
    RemoveLeftovers(options_.config_folder);
  }

  Placed PlaceNew(StagedFile& file, const base::FilePath& target) const {
    return options_.cannot_create_for_testing ? Placed::kUnsupported : file.PlaceNew(target);
  }

  bool FolderExists() const { return !options_.config_folder.empty() && base::DirectoryExists(options_.config_folder); }

  // Whether a file can be made in the config folder, or, while it is not there, the folder made.
  bool FolderWritable() const {
    for (base::FilePath folder = options_.config_folder; !folder.empty(); folder = folder.DirName()) {
      if (base::PathExists(folder)) return base::DirectoryExists(folder) && base::PathIsWritable(folder);
      if (folder.DirName() == folder) break;
    }
    return false;
  }

  // The config folder is a link, or one of the folders between the home folder and it is. (Links above the home folder, such as macOS's /var, do not count.)
  bool FolderLinked() const { return ConfigFolderIsLinked(options_.config_folder, options_.home_folder); }

  static ConfigExampleResult Answer(ConfigExampleResult::Status status, std::string message) {
    ConfigExampleResult result;
    result.status = status;
    result.message = std::move(message);
    return result;
  }

  // Every known file, what others name first: local/paths.toml (the place of a program) and commands.jsonc (keybindings.toml, menus.toml and layout.toml may
  // name its entries).
  static std::vector<std::string> LoadOrder() {
    std::vector<std::string> order = {config::kPathsFileName, config::kCommandsFileName};
    for (const char* name : config::kKnownFiles) {
      if (std::ranges::count(order, std::string(name)) == 0) order.push_back(name);
    }
    return order;
  }

  // Every file that is read and watched: the known ones, and their local/ overlays, each read with its shared file.
  static std::vector<std::string> FilesRead() {
    std::vector<std::string> names(std::begin(config::kKnownFiles), std::end(config::kKnownFiles));
    for (const char* name : config::kKnownFiles) {
      if (std::string overlay = LocalOverlayOf(name); !overlay.empty()) names.push_back(std::move(overlay));
    }
    return names;
  }

  // The local/ overlay of `name`, or empty; and whether `name` is one.
  static std::string LocalOverlayOf(std::string_view name) { return config::HasLocalOverlay(name) ? config::LocalFileName(name) : std::string(); }
  static bool IsLocalOverlayFile(std::string_view name) { return !SharedFileOf(name).empty(); }

  bool FileChanged(const std::string& name) {
    const base::FilePath path = UserPath(name);
    return !path.empty() && MakeFingerprint(path) != entries_[name].fingerprint;
  }

  // The ids of commands.jsonc's entries, in the two lists keybindings.toml is read with. A key runs an entry only when the browser runs it from a key
  // (config::CommandRunsInBrowser: a url, an open, a steps and a run entry; a provider is not run yet). A key that names an entry that reads cleanly and that the
  // browser does not run is read, says so, and binds nothing.
  config::CommandKeyIds CommandEntryKeyIds(bool with_entries = true) {
    config::CommandKeyIds ids;
    if (const auto& commands = entries_[config::kCommandsFileName].commands; commands && with_entries) ids = config::KeyIdsOf(commands->entries);
    // The panels and pages of the mods that are on, once a mods service has said which (mod_panel_ids.h). Until then every such id is taken.
    if (!mod_panels_.empty()) {
      ids.runs.emplace_back(config::kModPanelsKnown);
      const std::set<std::string> mods = PanelMods();
      for (const std::string& mod : mods) ids.runs.push_back(config::ModPanelCommandId(mod));
      if (!mods.empty()) {
        ids.runs.emplace_back(config::kModPanelCloseId);
        ids.runs.emplace_back(config::kModPanelToggleLastId);
      }
      for (const std::string& mod : PageMods()) ids.runs.push_back(config::ModPageCommandId(mod));
    }
    return ids;
  }

  // Which nodes of menus.toml came from another computer, by the notes as they are on the disk now.
  std::set<std::string> ArrivedNow(const config::Value& shared, const config::Value& local) const {
#if !BUILDFLAG(IS_WIN)
    if (!entry_notes_file_.empty()) return ArrivedConfigMenuNodes(entry_notes_file_, entry_checkpoint_, shared, local);
#endif
    return {};
  }

  // The mods with a panel on in any Profile.
  std::set<std::string> PanelMods() const {
    std::set<std::string> all;
    for (const auto& [profile, mods] : mod_panels_) all.insert(mods.begin(), mods.end());
    return all;
  }

  // The mods with a page on in any Profile.
  std::set<std::string> PageMods() const {
    std::set<std::string> all;
    for (const auto& [profile, mods] : mod_pages_) all.insert(mods.begin(), mods.end());
    return all;
  }

  void ReloadAfterChange(const std::string& file) {
    const config::FileStatus before = entries_[file].status;
    const bool changed = LoadOne(file);
    // A new set of entries can make a line of keybindings.toml good or bad.
    const config::FileStatus keys_before = entries_[config::kKeybindingsFileName].status;
    const bool keys_changed = changed && file == config::kCommandsFileName && LoadOne(config::kKeybindingsFileName);
    // ...and a row of menus.toml.
    const bool menus_changed = changed && file == config::kCommandsFileName && LoadOne(config::kMenusFileName);
    // ...and a widget's click or the place of its program.
    const bool layout_changed = changed && (file == config::kCommandsFileName || file == config::kPathsFileName) && LoadOne(config::kLayoutFileName);
    // ...and the folder or the app a download rule names.
    const bool downloads_changed = changed && file == config::kPathsFileName && LoadOne(config::kDownloadsFileName);
    // ...and the program of a Live Folder.
    const bool live_changed = changed && file == config::kPathsFileName && LoadOne(config::kLiveFoldersFileName);
    const bool exists = FolderExists();
    const bool linked = FolderLinked();
    const bool read_only = !FolderWritable();
    const bool folder_changed = exists != folder_exists_ || linked != folder_linked_ || read_only != folder_read_only_;
    folder_exists_ = exists;
    folder_linked_ = linked;
    folder_read_only_ = read_only;
    if (changed || folder_changed) {
      UpdateBatch batch;
      batch.folder_exists = exists;
      if (changed) AddUpdate(&batch, file);
      if (keys_changed) batch.files.push_back(MakeUpdate(config::kKeybindingsFileName));
      if (menus_changed) AddUpdate(&batch, config::kMenusFileName);
      if (layout_changed) AddUpdate(&batch, config::kLayoutFileName);
      if (downloads_changed) AddUpdate(&batch, config::kDownloadsFileName);
      if (live_changed) AddUpdate(&batch, config::kLiveFoldersFileName);
      // A change of a local/ overlay alone changes the status document without the shared file's status changing.
      Publish(std::move(batch), folder_changed || entries_[file].status != before || !LocalOverlayOf(file).empty() || layout_changed || menus_changed || downloads_changed || live_changed ||
                                    (keys_changed && entries_[config::kKeybindingsFileName].status != keys_before));
    }
    WriteMovedKeyLines();
    TellKeysText();
    EnsureWatchers();
    RecordChanges();
  }

  ThemeSaved WriteNewTheme(config::SavedTheme theme) {
    ThemeSaved saved;
    auto refused = [&saved](std::string why) {
      saved.result.message = std::move(why);
      return std::move(saved);
    };
    if (!options_.may_save_themes) return refused(NoWriteReason() + ".");
    if (options_.config_folder.empty()) return refused("There is no config folder: " + options_.folder_error);
    theme.name = config::TrimThemeName(theme.name);
    if (std::string problem = config::ThemeNameProblem(theme.name); !problem.empty()) return refused(std::move(problem));
    const base::FilePath themes = options_.config_folder.AppendASCII(config::kThemesFolderName);
    if (FolderLinked() || base::IsLink(themes)) return refused("Your config folder is a link (managed elsewhere), so Crescent doesn't write to it.");
    if (!base::CreateDirectory(themes)) return refused("The themes folder could not be created (is the config folder read-only?)");
    // One more folder than are read would leave one out, maybe one that is in use.
    if (CountThemeFolders(options_.config_folder) >= config::kMaxUserThemes) {
      return refused("The themes folder already has " + std::to_string(config::kMaxUserThemes) + " themes, the most Crescent reads. Remove one first.");
    }
    // The name again, against what is on disk now: a folder may have been put there since the list was read.
    const ShippedThemes& shipped = Shipped();
    {
      const std::u16string name = FoldedThemeName(base::UTF8ToUTF16(theme.name));
      const UserThemeFiles on_disk = ReadUserThemes(options_.config_folder, shipped.files);
      auto same = [&](const ThemeDefinition& data) { return FoldedThemeName(data.name) == name; };
      if (std::any_of(shipped.catalog.begin(), shipped.catalog.end(), same) ||
          std::any_of(on_disk.themes.begin(), on_disk.themes.end(), [&](const UserTheme& own) { return same(own.data); })) {
        return refused(ThemeNameTakenMessage(theme.name));
      }
    }

    const std::string wanted = config::ThemeIdFromName(theme.name);
    std::string id;
    for (int n = 1; n < 100 && id.empty(); ++n) {
      const std::string candidate = config::NumberedThemeId(wanted, n);
      if (config::IsReservedThemeId(candidate)) continue;
      const config::CreateOutcome made = CreateNewFolder(themes.AppendASCII(candidate));
      if (made == config::CreateOutcome::kFailed) return refused("The theme's folder could not be created (is the config folder read-only?)");
      if (made == config::CreateOutcome::kCreated) id = candidate;
    }
    if (id.empty()) return refused("There are too many themes with this name. Type another.");

    // Only what was made here is ever removed again.
    const base::FilePath folder = themes.AppendASCII(id);
    std::vector<base::FilePath> written;
    auto write = [&](const char* name, const std::string& text) {
      const base::FilePath path = folder.AppendASCII(name);
      const std::string shown = std::string(config::kThemesFolderName) + "/" + id + "/" + name;
      if (CreateNewFile(path, text, 0600) != config::CreateOutcome::kCreated) return false;
      NoteWrite(shown, text);
      written.push_back(path);
      return true;
    };
    auto undo = [&] {
      for (const base::FilePath& path : written) {
        DropNote(std::string(config::kThemesFolderName) + "/" + id + "/" + path.BaseName().MaybeAsASCII());
        base::DeleteFile(path);
      }
      base::DeleteFile(folder);  // only when it is empty
    };
    // The palette first: a crescent.toml of palette rules is nothing without it.
    if ((theme.palette && !write(config::kThemePaletteFileName, config::BuildSavedPaletteFile(*theme.palette))) ||
        !write(config::kThemeFileName, config::BuildSavedThemeFile(theme))) {
      undo();
      return refused("The theme could not be written (is the disk full?)");
    }

    UserThemeFiles own = ReadUserThemes(options_.config_folder, shipped.files);
    if (std::none_of(own.themes.begin(), own.themes.end(), [&](const UserTheme& loaded) { return loaded.id == id; })) {
      std::string why = "only " + std::to_string(config::kMaxUserThemes) + " theme folders are read";
      for (const config::ThemeStatus& status : own.statuses) {
        if (status.id == id && !status.error.empty()) why = status.error;
      }
      undo();
      return refused("The theme would not load: " + why);
    }
    saved.result.ok = true;
    saved.result.id = id;
    return saved;
  }

  // The shipped example of `file` as it goes into the config folder (config::UserExample); none when it cannot be read.
  std::optional<std::string> ReadExample(const std::string& file) const {
    const Defaults shipped = ReadDefaults(file);
    if (!shipped.text.has_value()) return std::nullopt;
    return config::UserExample(file, *shipped.text);
  }

  // Puts `text` in the place of the user file that looked like `before` and held `old_text`, keeping its permissions, owner and attributes (KeepMetadata). With
  // `backup`, the old text is first kept under
  // a new name, which `backup` gets. False, with `error`, when nothing was replaced (no backup is then left) or when the file read back is not `text` (the backup stays).
  bool ReplaceUserFile(const std::string& file, const Fingerprint& before, const std::string& old_text, const std::string& text, std::string* backup,
                       std::string* error) {
    const base::FilePath user_path = UserPath(file);
    StagedFile new_text;
    if (!new_text.Create(user_path, text, std::nullopt)) {
      *error = file + " could not be written (is the folder read-only?)";
      return false;
    }
    if (!KeepMetadata(user_path, new_text.path())) {
      *error = PermissionsLost(file);
      return false;
    }
    if (backup) {
      std::optional<std::string> name = config::CreateBackup(file, (base::Time::Now() - base::Time::UnixEpoch()).InSeconds(), [&](const std::string& candidate) {
        return CreateNewFile(options_.config_folder.AppendASCII(candidate), old_text, 0600);
      });
      if (!name.has_value()) {
        *error = "A backup of " + file + " could not be written, so it was not changed";
        return false;
      }
      *backup = std::move(*name);
    }
    auto drop_backup = [&] {
      if (!backup) return;
      base::DeleteFile(options_.config_folder.AppendASCII(*backup));
      backup->clear();
    };
    if (options_.before_replace_for_testing) options_.before_replace_for_testing.Run(3);
    // The last look, at the file and at the folders above it (a folder moved into a dotfile manager leaves the file's own fingerprint as it was). An editor of the
    // same person that saves between this look and the rename below is still overwritten: no call replaces a file only if it is unchanged. With a backup the old
    // text is kept; what was saved in that instant is not.
    std::string now;
    if (MakeFingerprint(user_path) != before || FolderLinked() ||
        ReadRegularFile(user_path, config::kMaxUserFileBytes + 1, &now) != ReadOutcome::kOk || now != old_text) {
      drop_backup();
      *error = file + " changed while it was being replaced, so nothing was written";
      return false;
    }
    if (!new_text.MoveTo(user_path)) {
      drop_backup();
      *error = file + " could not be written (is the folder read-only?)";
      return false;
    }
    NoteWrite(file, text);
    std::string back;
    if (ReadRegularFile(user_path, config::kMaxUserFileBytes + 1, &back) != ReadOutcome::kOk || back != text) {
      *error = file + " read back is not what was written" + (backup ? "; the previous file is " + *backup : std::string());
      return false;
    }
    return true;
  }

  ConfigExampleResult ResetNow(const std::string& file) {
    using Status = ConfigExampleResult::Status;
    const base::FilePath user_path = UserPath(file);
    RemoveOwnLeftovers();
    const Fingerprint before = MakeFingerprint(user_path);
    if (!before.is_link && before.presence == Presence::kAbsent) return Answer(Status::kRefused, file + " doesn't exist");
    if (before.is_link || HardLinked(before) || FolderLinked()) return Answer(Status::kLinked, file + " is a link (managed elsewhere); Crescent doesn't change it");
    if (before.presence != Presence::kPresent || before.kind != Kind::kRegular) return Answer(Status::kRefused, file + " can't be read, so it was not changed");
    if (!base::PathIsWritable(user_path)) return Answer(Status::kRefused, file + " is read-only; Crescent doesn't change it");
    std::string old_text;
    if (before.size > static_cast<int64_t>(config::kMaxUserFileBytes) ||
        ReadRegularFile(user_path, config::kMaxUserFileBytes, &old_text) != ReadOutcome::kOk) {
      return Answer(Status::kRefused, file + " can't be read or is larger than 1 MiB, so it was not changed");
    }
    const std::optional<std::string> example = ReadExample(file);
    if (!example.has_value()) return Answer(Status::kFailed, "Crescent's example of " + file + " could not be read");
    if (old_text == *example) return Answer(Status::kAlreadyExample, file + ": already the shipped example");
    std::string backup;
    std::string error;
    if (!ReplaceUserFile(file, before, old_text, *example, &backup, &error)) {
      ConfigExampleResult failed = Answer(Status::kFailed, error);
      failed.backup = backup;
      return failed;
    }
    ConfigExampleResult result = Answer(Status::kDone, file + " was reset; your old file is " + backup);
    result.diff = config::DiffLines(old_text, *example, backup, file);
    result.backup = std::move(backup);
    return result;
  }

  // One migration applied to its file, by the rules of native/core/config/migrations.h.
  config::MigrationResult Migrate(const config::Migration& migration) {
    using Outcome = config::MigrationResult::Outcome;
    using Action = config::MigrationPlan::Action;
    const std::string& file = migration.file;
    const base::FilePath user_path = UserPath(file);
    RemoveOwnLeftovers();
    const Fingerprint before = MakeFingerprint(user_path);
    config::MigrationFile state;
    if (!before.is_link && before.presence == Presence::kAbsent) {
      state.kind = config::MigrationFile::Kind::kMissing;
    } else if (before.is_link || HardLinked(before) || FolderLinked()) {
      state.kind = config::MigrationFile::Kind::kLinked;
    } else {
      config::UserRead read = ReadUserFile(user_path, before);
      if (read.kind == config::UserRead::Kind::kTooLarge) {
        state.kind = config::MigrationFile::Kind::kTooLarge;
      } else if (read.kind != config::UserRead::Kind::kContent) {
        state.kind = config::MigrationFile::Kind::kUnreadable;
      } else if (!base::PathIsWritable(user_path)) {
        state.kind = config::MigrationFile::Kind::kReadOnly;
      } else {
        state.kind = config::MigrationFile::Kind::kContent;
        state.text = std::move(read.text);
      }
    }
    const config::MigrationPlan plan = config::PlanMigration(migration, state, ReadExample(file));
    config::MigrationResult result{migration.id, file, Outcome::kDone, plan.detail, ""};
    switch (plan.action) {
      case Action::kNothing:
        break;
      case Action::kSkip:
        result.outcome = Outcome::kSkipped;
        break;
      case Action::kStop:
        result.outcome = Outcome::kFailed;
        break;
      case Action::kReplace:
      case Action::kEdit: {
        std::string error;
        if (!ReplaceUserFile(file, before, state.text, plan.text, plan.action == Action::kEdit ? &result.backup : nullptr, &error)) {
          result.outcome = Outcome::kFailed;
          result.detail = std::move(error);
          break;
        }
        migrated_texts_.try_emplace(file, state.text, std::string()).first->second.second = plan.text;
#if !BUILDFLAG(IS_WIN)
        migrated_folder_ = fs::FolderIdentity(options_.config_folder.value());
#endif
        break;
      }
    }
    return result;
  }

  base::FilePath UserPath(const std::string& name) const {
    return options_.config_folder.empty() ? base::FilePath() : options_.config_folder.AppendASCII(name);
  }

  struct Defaults {
    std::optional<std::string> text;
    bool unreadable = false;
  };
  // A build that ships no default for a file is fine (no file there). One that does and cannot be read (not a regular file, too large, no permission) is a
  // bad build: the file then has no defaults, and says so.
  Defaults ReadDefaults(const std::string& name) const {
    Defaults defaults;
    if (options_.defaults_folder.empty()) return defaults;
    std::string text;
    switch (ReadRegularFile(options_.defaults_folder.AppendASCII(name), config::kMaxUserFileBytes, &text)) {
      case ReadOutcome::kOk:
        defaults.text = std::move(text);
        break;
      case ReadOutcome::kAbsent:
        break;
      case ReadOutcome::kNotRegular:
      case ReadOutcome::kTooLarge:
      case ReadOutcome::kFailed:
        defaults.unreadable = true;
        break;
    }
    return defaults;
  }

  FileUpdate MakeUpdate(const std::string& name) {
    const Entry& entry = entries_[name];
    return FileUpdate{name, entry.merged, entry.status, entry.links, entry.commands, entry.keys, entry.menus, entry.live, entry.layout, entry.rules, entry.downloads, entry.arrived};
  }

  // A file's update, and after one with a local/ overlay the overlay's, when there is something to say of it.
  void AddUpdate(UpdateBatch* batch, const std::string& name) {
    batch->files.push_back(MakeUpdate(name));
    if (const std::string local = LocalOverlayOf(name); !local.empty() && local_news_.erase(local) > 0) batch->files.push_back(MakeUpdate(local));
  }

  // One file as read: its layer, with what the browser knows of the file on disk, before anything is made of its values.
  struct FileRead {
    config::LayerOutput output;
    Fingerprint fingerprint;
    std::string text;  // keybindings.toml only
    std::string content_hash;
    config::UserRead::Kind read_kind = config::UserRead::Kind::kMissing;
  };

  // Whether a read says nothing of the file: the lookup failed for a reason that is no word on it, or the file is a regular file that is there and could not be read
  // (it is locked, or an error). What is found of a folder, a pipe, a link to nowhere or a file that is gone is said, and stays.
  static bool ReadFailedForNow(const Fingerprint& fingerprint, const config::UserRead& read) {
    return fingerprint.lookup_failed ||
           (read.kind == config::UserRead::Kind::kUnreadable && fingerprint.presence == Presence::kPresent && fingerprint.kind == Kind::kRegular);
  }

  // How a file is read for a load: what the loader is given of it.
  config::UserRead ReadForLoad(const std::string& name, const Entry& entry, const base::FilePath& path, const Fingerprint& fingerprint) {
    // Only a file that is there can be locked: one that is not is still found missing.
    if (fingerprint.presence == Presence::kPresent && FailsLocalRead(name)) return FailedRead(fingerprint);
    // A local/ that cannot be reached (a volume that is not mounted) says nothing of whether it holds an overlay: local/paths.toml reports the folder,
    // once. Only an overlay that has been seen keeps its own status and last good layer.
    const bool seen = entry.loaded && entry.status.state != config::FileState::kMissing;
    if (!IsLocalOverlayFile(name) || seen || !fingerprint.folder_unreachable) return ReadUserFile(path, fingerprint);
    return config::UserRead();
  }

  // `shipped_command_ids`: for local/commands.jsonc, the ids the shipped file defines (LayerInput).
  FileRead ReadOne(const std::string& name, Entry* entry, const std::vector<std::string>* shipped_command_ids = nullptr) {
    const base::FilePath path = UserPath(name);
    Fingerprint fingerprint;
    config::UserRead read;
    if (!path.empty()) {
      fingerprint = MakeFingerprint(path);  // taken before the read: an edit during the read shows up as a difference next time
      if (!startup_read_only_) UpdateTargetWatcher(name, entry, fingerprint.is_link);  // before the read too, so that an edit of a link's target during it is not missed
      read = ReadForLoad(name, *entry, path, fingerprint);
      // A look at a linked local/ that found this file different (LocalFileDiffers) is answered once the file has been read, or found to be another kind of thing. A
      // read that failed for now answers nothing: the flag stays, and the file is read again by the next load whatever its fingerprint says.
      if (!ReadFailedForNow(fingerprint, read)) distrusted_.erase(name);
    }
    const config::UserRead::Kind read_kind = read.kind;
    const std::string content_hash = read.kind == config::UserRead::Kind::kContent ? base::SHA1HashString(read.text) : std::string();
    const Defaults defaults = ReadDefaults(name);
    config::LayerInput input;
    input.name = name;
    input.defaults_text = defaults.text;
    input.defaults_unreadable = defaults.unreadable;
    const std::string text = name == config::kKeybindingsFileName ? read.text : std::string();
    input.user = std::move(read);
    input.last_good_user = entry->last_good_user.has_value() ? &*entry->last_good_user : nullptr;
    input.shipped_command_ids = shipped_command_ids;
    config::LayerOutput output = config::LoadLayer(input);

    // What the loader's portable half cannot know: whether the browser may change the file, and, for settings.toml, what is wrong with the keys of a file that
    // parsed (a key that does not exist, a value that is not allowed). Both are part of the status, so observers hear when either changes.
    output.status.hard_linked = !path.empty() && HardLinked(fingerprint);
    output.status.folder_unreachable =
        IsLocalOverlayFile(name) && fingerprint.folder_unreachable && output.status.state == config::FileState::kUnreadable;
    output.status.foreign_owner = !path.empty() && (OwnedByAnother(options_.config_folder) || OwnedByAnother(path));
    output.status.read_only = !path.empty() && !fingerprint.is_link && fingerprint.presence == Presence::kPresent && fingerprint.kind == Kind::kRegular &&
                              !base::PathIsWritable(path);
    return FileRead{std::move(output), fingerprint, text, content_hash, read_kind};
  }

  // Keeps what was read of one file, and logs what is newly wrong with it. True when its merged value or its status is different from before, or on its first load.
  bool Keep(const std::string& name, Entry* entry, FileRead file) {
    config::LayerOutput& output = file.output;
    // A local/ overlay's order says which of two entries of one `order` comes first, so a swap there is a change of its value.
    const bool same = IsLocalOverlayFile(name) ? config::EquivalentInOrder(output.merged, entry->merged) : config::Equivalent(output.merged, entry->merged);
    const bool changed = !entry->loaded || output.status != entry->status || !same;
    // A problem is logged once, when it appears or changes: a file that stays broken through many reloads says nothing more.
    if (!startup_read_only_ && IsProblem(output.status) && (!entry->loaded || output.status != entry->status)) {
      const config::StatusLine line = config::SummarizeStatus({output.status});
      LOG(WARNING) << "Crescent config: " << line.text << "; the previous good values stay";
    }
    if (!startup_read_only_ && !output.status.warnings.empty() && (!entry->loaded || output.status.warnings != entry->status.warnings)) {
      // A warning about a line of keybindings.toml says itself whether the line is used.
      const std::string_view shared = SharedFileOf(name);
      const std::string_view kind = shared.empty() ? std::string_view(name) : shared;
      LOG(WARNING) << "Crescent config: " << name << ": " << output.status.warnings.front()
                   << (kind == config::kCommandsFileName      ? "; that entry is ignored"
                    : kind == config::kKeybindingsFileName ? ""
                    : kind == config::kLayoutFileName      ? ""
                    : kind == config::kRulesFileName       ? ""
                    : kind == config::kMenusFileName       ? "; that menu line is ignored"
                    : kind == config::kLiveFoldersFileName ? "; that live folder is ignored"
                                                           : "; that key is ignored");
    }
    entry->loaded = true;
    entry->last_good_user = std::move(output.user_layer);
    entry->status = std::move(output.status);
    entry->merged = std::move(output.merged);
    entry->fingerprint = file.fingerprint;
    entry->read_kind = file.read_kind;
    entry->content_hash = std::move(file.content_hash);
    return changed;
  }

  // The places the program of a widget or a Live Folder may be named by, as the runner takes them: this computer's home and local/paths.toml. A name that is in neither
  // stays inert.
  config::CommandContext ProgramPlaces() {
    config::CommandContext places;
    places.windows = CurrentOs() == config::Os::kWindows;
    places.home = CommandHomeFolder();
    if (!options_.config_folder.empty()) places.config_folder = options_.config_folder.AsUTF8Unsafe();
    places.paths = config::ResolvePaths(entries_[config::kPathsFileName].merged, CurrentOs()).paths;
    return places;
  }

  // The places a rule of downloads.toml may name, for its warnings: the home folder and local/paths.toml. Downloads, Documents and Desktop are not looked up here, and a
  // rule that names one of them gets no warning about it.
  config::PlaceInputs DownloadPlaces() {
    config::PlaceInputs places;
    places.os = CurrentOs();
    places.home = CommandHomeFolder();
    if (!options_.config_folder.empty()) places.config_folder = options_.config_folder.AsUTF8Unsafe();
    places.paths = config::ResolvePaths(entries_[config::kPathsFileName].merged, CurrentOs()).paths;
    return places;
  }

  // Reads one file and keeps what it found. Returns true when the merged value or the state is different from before (or this is its first load). A file with a
  // local/ overlay (LocalOverlayOf) is read with it, and either's change is its own.
  bool LoadOne(const std::string& name) {
    Entry& entry = entries_[name];
    FileRead file = ReadOne(name, &entry);
    config::LayerOutput& output = file.output;
    std::optional<FileRead> overlay;
    std::optional<config::RulesResolved> rules;
    std::optional<config::LinksResolved> links;
    std::optional<config::CommandsResolved> commands;
    std::optional<config::KeybindingsResolved> keys;
    std::optional<config::MenusResolved> menus;
    std::optional<config::LiveFoldersResolved> live;
    std::optional<config::LayoutResolved> layout;
    std::optional<config::DownloadsResolved> downloads;
    std::map<std::string, std::string> places_in_force;
    std::set<std::string> arrived;
    std::string keys_text;
    std::string keys_file_text;
    if (name == config::kSettingsFileName) {
      config::SettingsResolved resolved = config::ResolveSettings(output.merged);
      output.status.warnings = std::move(resolved.warnings);
      output.status.more_warnings = resolved.more_warnings;
    } else if (name == config::kLinksFileName) {
      // Each entry is checked on its own, with the normalization Settings uses for its own rules (crescent/link_file_routes.h). Here, once: the UI thread is given
      // the result and never normalizes the entries again (GURL, which the normalizer uses, may be used on any thread).
      config::LinksResolved resolved = config::ResolveLinks(output.merged, FileRouteNormalizer());
      output.status.warnings = resolved.warnings;
      output.status.more_warnings = resolved.more_warnings;
      links = std::move(resolved);
    } else if (name == config::kCommandsFileName) {
      // Each entry is checked on its own, with link routing's rule for a site (crescent/command_file_entries.h); the merged value is the shipped default overlaid by the
      // user's file by the commands rule (config::OverlayCommandsChecked: the id rules are checked on each file first, and the warnings are numbered by the place in
      // the file the entry was written in), a file that does not parse having kept its last good entries. local/commands.jsonc is laid over it by id, and each file says
      // what is wrong with its own entries (CombineCommandFiles).
      // The context names this computer's kind of paths (Windows or not), as `crescent config check` does; the places themselves are not given here, so an unknown
      // {path:name} stays inert and is not a warning.
      config::CommandContext command_context;
      command_context.windows = CurrentOs() == config::Os::kWindows;
      overlay = ReadOne(config::kLocalCommandsFileName, &entries_[config::kLocalCommandsFileName], &output.shipped_command_ids);
      config::CombinedCommands combined = config::CombineCommandFiles(output.merged, output.command_origins, overlay->output.merged, overlay->output.command_origins,
                                                                      CommandSiteNormalizer(), &command_context);
      output.status.warnings = std::move(combined.shared.warnings);
      output.status.more_warnings = combined.shared.more_warnings;
      overlay->output.status.warnings = std::move(combined.local.warnings);
      overlay->output.status.more_warnings = combined.local.more_warnings;
      commands = std::move(combined.resolved);
    } else if (name == config::kKeybindingsFileName) {
      // Resolved from the text, not the merged value: the warnings name lines. A file that no longer reads keeps its last good text.
      const config::FileState state = output.status.state;
      if (state == config::FileState::kOk || state == config::FileState::kSymlink) {
        keys_text = file.text;
      } else if (state != config::FileState::kMissing) {
        keys_text = entry.keys_text;
      }
      const config::CommandKeyIds key_ids = CommandEntryKeyIds();
      config::KeybindingsResolved resolved = config::ResolveKeybindings(keys_text, CurrentOs(), key_ids.runs, key_ids.waits);
      keys_file_text = file.text;
      output.status.warnings = resolved.warnings;
      output.status.more_warnings = resolved.more_warnings;
      keys = std::move(resolved);
    } else if (name == config::kMenusFileName) {
      // menus.toml with local/menus.toml laid over it, each problem said by the file that has it (CombineMenuFiles). The rows of both may name an entry of
      // commands.jsonc, read before this file; one the browser does not run is kept and left out of the command bar.
      overlay = ReadOne(config::kLocalMenusFileName, &entries_[config::kLocalMenusFileName]);
      const config::CommandKeyIds key_ids = CommandEntryKeyIds();
      config::CombinedMenus combined = config::CombineMenuFiles(output.merged, overlay->output.merged, key_ids.runs, key_ids.waits);
      output.status.warnings = std::move(combined.shared.warnings);
      output.status.more_warnings = combined.shared.more_warnings;
      overlay->output.status.warnings = std::move(combined.local.warnings);
      overlay->output.status.more_warnings = combined.local.more_warnings;
      menus = std::move(combined.resolved);
      arrived = ArrivedNow(output.merged, overlay->output.merged);
    } else if (name == config::kDownloadsFileName) {
      // downloads.toml with local/downloads.toml laid over it, each problem said by the file that has it (CombineDownloadFiles). What only the browser says goes to the
      // file that holds the rule too.
      overlay = ReadOne(config::kLocalDownloadsFileName, &entries_[config::kLocalDownloadsFileName]);
      const config::PlaceInputs places = DownloadPlaces();
      config::CombinedDownloads combined = config::CombineDownloadFiles(output.merged, overlay->output.merged, FileRouteNormalizer(), &places);
      const auto warnings_of = [&combined](const config::DownloadRule& rule) -> std::vector<std::string>& {
        return rule.file == config::kLocalDownloadsFileName ? combined.local.warnings : combined.shared.warnings;
      };
      for (const config::DownloadRule& rule : combined.resolved.rules) {
        if (rule.clean_after_days > 0 && rule.folder.empty() && rule.name.empty()) {
          warnings_of(rule).push_back("download." + rule.id + ": clean_after_days: nothing is cleaned up unless the rule gives a folder or a name");
        }
      }
#if !BUILDFLAG(IS_MAC)
      const auto say_once = [](std::vector<std::string>& warnings, const std::string& line) {
        if (std::ranges::find(warnings, line) == warnings.end()) warnings.push_back(line);
      };
      for (const config::DownloadRule& rule : combined.resolved.rules) {
        if (rule.clean_after_days > 0) say_once(warnings_of(rule), "clean_after_days: nothing is moved to the Trash on this system yet");
        if (!rule.open_with.empty()) say_once(warnings_of(rule), "open_with: downloads are not opened on this system yet");
      }
#endif
      output.status.warnings = std::move(combined.shared.warnings);
      output.status.more_warnings = combined.shared.more_warnings;
      overlay->output.status.warnings = std::move(combined.local.warnings);
      overlay->output.status.more_warnings = combined.local.more_warnings;
      downloads = std::move(combined.resolved);
    } else if (name == config::kLiveFoldersFileName) {
      // live-folders.toml with local/live-folders.toml laid over it, each problem said by the file that has it (CombineLiveFolderFiles).
      // Each table is checked on its own. A program may name a place of local/paths.toml, which is read before this file: one that this computer lacks is not a warning here,
      // the folder says it.
      overlay = ReadOne(config::kLocalLiveFoldersFileName, &entries_[config::kLocalLiveFoldersFileName]);
      const config::CommandContext places = ProgramPlaces();
      config::CombinedLiveFolders combined = config::CombineLiveFolderFiles(output.merged, overlay->output.merged, &places);
      output.status.warnings = std::move(combined.shared.warnings);
      output.status.more_warnings = combined.shared.more_warnings;
      overlay->output.status.warnings = std::move(combined.local.warnings);
      overlay->output.status.more_warnings = combined.local.more_warnings;
      live = std::move(combined.resolved);
    } else if (name == config::kLayoutFileName) {
      // The widgets are one layout of two files (CombineLayoutFiles): local/layout.toml is read with this one, keeps its own last good layer and has its own status.
      // Each table is checked on its own. A click may name an entry of commands.jsonc, and a program a place of local/paths.toml: both are read before this file.
      overlay = ReadOne(config::kLocalLayoutFileName, &entries_[config::kLocalLayoutFileName]);
      const config::CommandKeyIds key_ids = CommandEntryKeyIds();
      const config::CommandContext places = ProgramPlaces();
      config::CombinedLayout combined = config::CombineLayoutFiles(output.merged, overlay->output.merged, key_ids.runs, key_ids.waits, &places);
      output.status.warnings = std::move(combined.shared.warnings);
      output.status.more_warnings = combined.shared.more_warnings;
      overlay->output.status.warnings = std::move(combined.local.warnings);
      overlay->output.status.more_warnings = combined.local.more_warnings;
      layout = std::move(combined.resolved);
    } else if (name == config::kRulesFileName) {
      // rules.toml with local/rules.toml laid over it, each problem said by the file that writes it (CombineRuleFiles).
      overlay = ReadOne(config::kLocalRulesFileName, &entries_[config::kLocalRulesFileName]);
      config::CombinedRules combined = config::CombineRuleFiles(output.merged, overlay->output.merged, FileRouteNormalizer());
      output.status.warnings = std::move(combined.shared.warnings);
      output.status.more_warnings = combined.shared.more_warnings;
      overlay->output.status.warnings = std::move(combined.local.warnings);
      overlay->output.status.more_warnings = combined.local.more_warnings;
      rules = std::move(combined.resolved);
    } else if (name == config::kPathsFileName) {
      // The same check `config check` runs. A name such as Finance is a warning here too, or the browser would say every file loaded.
      config::PathsResolved resolved = config::ResolvePaths(output.merged, CurrentOs());
      output.status.warnings = std::move(resolved.warnings);
      output.status.more_warnings = resolved.more_warnings;
      // Past the cap, the order of the file says which names are in force, which the merged value's comparison does not.
      places_in_force.insert(resolved.paths.begin(), resolved.paths.end());
    }
    // A comment above the lines of keybindings.toml moves them all: that is news for who shows the text (LookAtKeysText), and for nobody else.
    const bool keys_moved = keys.has_value() && entry.keys.has_value() && config::SameButForLines(*keys, *entry.keys);
    const bool resolved_changed = (keys != entry.keys && !keys_moved) || menus != entry.menus || live != entry.live || layout != entry.layout ||
                                  rules != entry.rules || downloads != entry.downloads || places_in_force != entry.places_in_force || arrived != entry.arrived;
    if (keys_moved && keys != entry.keys) keys_lines_moved_ = true;
    bool changed = Keep(name, &entry, std::move(file)) || resolved_changed;
    if (overlay) {
      const std::string local_name = LocalOverlayOf(name);
      Entry& local = entries_[local_name];
      const bool was_there = local.loaded && local.status.state != config::FileState::kMissing;
      const bool local_changed = Keep(local_name, &local, std::move(*overlay));
      // The UI is told only of a file that is there, or was: a folder without it says nothing of it.
      if (local_changed && (was_there || local.status.state != config::FileState::kMissing)) local_news_.insert(local_name);
      changed = changed || local_changed;
    }
    entry.links = std::move(links);
    entry.commands = std::move(commands);
    entry.keys = std::move(keys);
    entry.keys_text = std::move(keys_text);
    entry.menus = std::move(menus);
    entry.live = std::move(live);
    entry.layout = std::move(layout);
    entry.rules = std::move(rules);
    entry.downloads = std::move(downloads);
    entry.places_in_force = std::move(places_in_force);
    entry.arrived = std::move(arrived);
    if (name == config::kKeybindingsFileName) {
      if (keys_read_time_.is_null() || keys_file_text != keys_file_text_) keys_read_time_ = base::Time::Now();
      keys_file_text_ = std::move(keys_file_text);
      LookAtKeysText();
    }
    return changed;
  }

  // What Settings shows of keybindings.toml, from what was last read of it, while a view watches. Another text, or other notes for the same one (an entry of
  // commands.jsonc that came, a choice of Settings), is news: the next Publish has it, else TellKeysText.
  void LookAtKeysText() {
    const Entry& entry = entries_[config::kKeybindingsFileName];
    if (keys_watch_ == 0 || !entry.loaded) return;
    ++g_keys_text_looks;
    const config::FileState state = entry.status.state;
    const bool reads = state == config::FileState::kOk || state == config::FileState::kSymlink || state == config::FileState::kMissing;
    const config::CommandKeyIds ids = CommandEntryKeyIds();
    KeysText now;
    now.watch = keys_watch_;
    now.text = config::ShowFile(keys_file_text_);
    now.lines = config::ShownNotes(config::DescribeKeybindingLines(keys_file_text_, CurrentOs(), ids.runs, ids.waits, shortcut_overrides_), now.text);
    now.read = keys_read_time_;
    now.older_in_use = !reads && !entry.keys_text.empty();
    if (keys_shown_ == now) return;
    keys_shown_ = std::move(now);
    keys_shown_news_ = true;
  }

  // A comment that moved the lines of keybindings.toml is no news to publish, but config-status.json names the lines a choice of Settings beats. It is written only
  // when it would differ.
  void WriteMovedKeyLines() {
    if (std::exchange(keys_lines_moved_, false) && status_written_) WriteStatusFile();
  }

  // The news of the text that no Publish took: only who watches it hears of it (SubscribeToKeybindingsText).
  void TellKeysText() {
    if (!std::exchange(keys_shown_news_, false)) return;
    UpdateBatch batch;
    batch.keys_text = keys_shown_;
    batch.only_keys_text = true;
    deliver_.Run(std::move(batch));
  }

  // `watched`: the folder's watcher asked for it (only tests look at that).
  void Reload(bool only_changed, bool watched = false) {
    if (!watched) ++g_unwatched_reloads;
    ++g_reloads;
    const bool exists = FolderExists();
#if BUILDFLAG(IS_WIN)
    folder_absent_ = !base::PathExists(options_.config_folder);
#endif
    UpdateBatch batch;
    bool status_changed = exists != folder_exists_;
    std::set<std::string> changed;
    NoteFollowedFolder();
    UpdateLocalFolderWatcher();
    for (const std::string& name : LoadOrder()) {
      Entry& entry = entries_[name];
      const base::FilePath path = UserPath(name);
      const bool entries_changed = (name == config::kKeybindingsFileName || name == config::kMenusFileName || name == config::kLayoutFileName) &&
                                   changed.contains(config::kCommandsFileName);
      // layout.toml is also read again for a place of local/paths.toml, and for local/layout.toml, which is read with it.
      const bool layout_stale = name == config::kLayoutFileName && changed.contains(config::kPathsFileName);
      // downloads.toml and live-folders.toml name places too.
      const bool downloads_stale = name == config::kDownloadsFileName && changed.contains(config::kPathsFileName);
      const bool live_stale = name == config::kLiveFoldersFileName && changed.contains(config::kPathsFileName);
      // And a file with a local/ overlay, when that changed.
      const std::string overlay = LocalOverlayOf(name);
      const bool overlay_stale = !overlay.empty() && FileChanged(overlay);
      // A file behind a linked local/ that a look found different from what was read (LocalFileDiffers): its fingerprint may be what it was. The look kept no text:
      // this read is of the file as it is now, and the flag is cleared by the read that answers it (ReadOne).
      const bool distrusted = distrusted_.contains(name) || (!overlay.empty() && distrusted_.contains(overlay));
      if (only_changed && entry.loaded && !entries_changed && !layout_stale && !downloads_stale && !live_stale && !overlay_stale && !distrusted && (path.empty() || MakeFingerprint(path) == entry.fingerprint)) continue;
      const config::FileStatus before = entry.status;
      if (LoadOne(name)) {
        changed.insert(name);
        // What changed may be the local/ overlay alone, which has a status of its own.
        status_changed = status_changed || entry.status != before || !overlay.empty();
      }
    }
    RunAfterReadsHook();
    for (const char* name : config::kKnownFiles) {
      if (changed.contains(name)) AddUpdate(&batch, name);
    }
    folder_exists_ = exists;
    batch.folder_exists = exists;
    if (LookAtModes(/*read_all=*/!only_changed)) {
      batch.modes = ModesNow();
      status_changed = true;
    }
    const bool linked = FolderLinked();
    status_changed = status_changed || linked != folder_linked_;
    folder_linked_ = linked;
    const bool read_only = !FolderWritable();
    status_changed = status_changed || read_only != folder_read_only_;
    folder_read_only_ = read_only;
    if (LookAtHooks()) {
      batch.hooks = hooks_;
      status_changed = true;
    }
    if (LookAtThemes(/*wait_for_swap=*/true)) {
      batch.themes = themes_;
      status_changed = true;
    }
    batch.mods_changed = LookAtMods();
    batch.superboosts_changed = LookAtSuperBoosts();
    batch.themed_changed = LookAtThemed();
    batch.pages_changed = LookAtPages();
    if (!batch.files.empty() || status_changed || batch.mods_changed || batch.superboosts_changed || batch.themed_changed || batch.pages_changed) Publish(std::move(batch), status_changed);
    WriteMovedKeyLines();
    TellKeysText();
    EnsureWatchers();
    RecordChanges();
  }

  const ShippedThemes& Shipped() const { return options_.shipped_themes->data; }

  // The person's themes and Follow Omarchy as they are now. True when that differs from before.
  bool LookAtThemes(bool wait_for_swap) {
    if (startup_read_only_) return false;
    // Watched first: an edit made while they are read is then seen as a change.
    UpdateThemeWatchers();
    LoadedThemes now = LoadThemes(options_.config_folder, options_.omarchy_folder, Shipped().files, themes_, wait_for_swap);
    if (now.swapping) swap_timer_.Start(FROM_HERE, kSwapWait, base::BindOnce(&Worker::OnSwapWaited, base::Unretained(this)));
    if (now.themes == themes_.themes && now.statuses == themes_.statuses) return false;
    LookAtLinksSoon();
    // A problem is logged when it appears or changes.
    for (const config::ThemeStatus& status : now.statuses) {
      if (!status.error.empty() && std::find(themes_.statuses.begin(), themes_.statuses.end(), status) == themes_.statuses.end()) {
        LOG(WARNING) << "Crescent themes: " << status.id << ": " << status.error;
      }
    }
    themes_ = std::move(now);
    return true;
  }

  void OnSwapWaited() {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (!LookAtThemes(/*wait_for_swap=*/false)) return;
    UpdateBatch batch;
    batch.folder_exists = folder_exists_;
    batch.themes = themes_;
    Publish(std::move(batch), /*status_changed=*/true);
  }

  // What the folder's watcher does not see: linked theme folders and files, and Omarchy's current theme once its folder has been there. On Linux, where Omarchy
  // may be installed while Crescent runs, its current folder is watched before it is there. Elsewhere a computer without Omarchy is watched for nothing.
  void UpdateThemeWatchers() {
    std::vector<std::pair<base::FilePath, base::FilePathWatcher::Type>> wanted;
    bool dangling = false;
    for (base::FilePath& target : LinkedThemeTargets(options_.config_folder, &dangling)) {
      const auto type = base::DirectoryExists(target) ? base::FilePathWatcher::Type::kRecursive : base::FilePathWatcher::Type::kNonRecursive;
      wanted.emplace_back(std::move(target), type);
    }
    const base::FilePath& omarchy = options_.omarchy_folder;
    omarchy_seen_ = omarchy_seen_ || (!omarchy.empty() && base::DirectoryExists(omarchy));
#if BUILDFLAG(IS_LINUX)
    const bool watch_omarchy = !omarchy.empty();
#else
    const bool watch_omarchy = omarchy_seen_;
#endif
    if (watch_omarchy) {
      // current/ holds the theme folder that is swapped and theme.generation, and its watcher also says when it, or all of Omarchy's folder, goes and comes. The
      // state folder itself is not asked for: Omarchy writes other files there all the time. On Linux Chromium's inotify watcher still watches every folder on the
      // way to current/, the state folder included, and filters there: those writes wake it, but no reload runs.
      const base::FilePath current = omarchy.AppendASCII("current");
      wanted.emplace_back(current, base::FilePathWatcher::Type::kRecursive);
      const base::FilePath theme = current.AppendASCII("theme");
      if (base::IsLink(theme)) {
        const base::FilePath target = base::MakeAbsoluteFilePath(theme);
        if (!target.empty() && base::DirectoryExists(target)) wanted.emplace_back(target, base::FilePathWatcher::Type::kRecursive);
      }
    }
#if BUILDFLAG(IS_WIN)
    // A watch here stays with the folder it was opened on. Another in its place is watched anew.
    std::map<base::FilePath, FolderId> folders;
    for (const auto& [path, type] : wanted) {
      if (type == base::FilePathWatcher::Type::kRecursive) folders.emplace(path, FolderIdAt(path));
    }
    for (const auto& [path, id] : linked_folders_) {
      if (const auto now = folders.find(path); now == folders.end() || now->second != id) theme_watchers_.erase(path);
    }
    linked_folders_ = std::move(folders);
    if (linked_folders_.empty()) {
      linked_folders_timer_.Stop();
    } else if (!linked_folders_timer_.IsRunning()) {
      linked_folders_timer_.Start(FROM_HERE, kLinkedFolderLook, base::BindRepeating(&Worker::LookAtLinkedFolders, base::Unretained(this)));
    }
#endif
    std::map<base::FilePath, std::unique_ptr<HeardWatcher>> watchers;
    bool made = false;
    for (const auto& [path, type] : wanted) {
#if BUILDFLAG(IS_WIN)
      if (base::PathExists(path)) {
        absent_theme_watches_.erase(path);
      } else {
        absent_theme_watches_.insert(path);
      }
#endif
      if (watchers.contains(path)) continue;
      if (auto found = theme_watchers_.find(path); found != theme_watchers_.end() && found->second) {
        watchers.emplace(path, std::move(found->second));
        continue;
      }
      auto watcher = std::make_unique<HeardWatcher>();
      if (watcher->Watch(path, type, base::BindRepeating(&Worker::OnThemeWatchEvent, base::Unretained(this)))) {
        watchers.emplace(path, std::move(watcher));
        made = true;
      } else if (!retry_timer_.IsRunning()) {
        retry_timer_.Start(FROM_HERE, kWatchRetry, base::BindOnce(&Worker::RetryWatching, base::Unretained(this)));
      }
    }
    theme_watchers_ = std::move(watchers);
    // A link to nowhere (a volume not mounted yet) has nothing to watch: look again until it points somewhere, less and less often (LinkRetryWaits).
    if (!dangling) {
      link_timer_.Stop();
      link_waits_.Reset();
    } else if (!link_timer_.IsRunning()) {
      LookAtLinksIn(link_waits_.Next());
    }
    // A new watch begins a moment later (kStartupRecheck): look once more, in case something changed in that moment.
    if (made && !recheck_timer_.IsRunning()) {
      recheck_timer_.Start(FROM_HERE, kStartupRecheck, base::BindOnce(&Worker::RetryWatching, base::Unretained(this)));
    }
  }

  void LookAtLinksIn(base::TimeDelta wait) {
    link_timer_.Start(FROM_HERE, wait, base::BindOnce(&Worker::RetryWatching, base::Unretained(this)));
  }
  // Something changed: a link to nowhere is looked at often again.
  void LookAtLinksSoon() {
    link_waits_.Reset();
    if (link_timer_.IsRunning()) LookAtLinksIn(link_waits_.Next());
  }

  void OnThemeWatchEvent(const base::FilePath& path, bool error) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    // An error: that watcher will not call again, so it is made anew by the reload.
    if (error) {
      if (auto failed = theme_watchers_.extract(path); !failed.empty()) DropFailed(std::move(failed.mapped()));
      ScheduleReload();
      return;
    }
    ++g_theme_watch_events;
#if BUILDFLAG(IS_WIN)
    // In place of a folder that is not there Windows watches the nearest one that is, and reports all that happens in it (Omarchy writes its other files beside
    // current/). Nothing has changed while the folder is still not there.
    if (absent_theme_watches_.contains(path) && !base::PathExists(path)) return;
#endif
    ScheduleReload();
  }
#if BUILDFLAG(IS_WIN)
  // Which folder a path leads to now, links followed: the volume's serial number and the folder's own id on it. None when nothing is there. Not every
  // file system has the long id: then it is the short one, which some use again for the next folder (FAT), with the time the folder was made.
  using FolderId = std::pair<uint64_t, std::array<uint8_t, 16>>;
  static FolderId FolderIdAt(const base::FilePath& path) {
    FolderId id{};
    base::win::ScopedHandle folder(::CreateFile(path.value().c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                                FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    if (!folder.is_valid()) return id;
    FILE_ID_INFO info;
    if (::GetFileInformationByHandleEx(folder.get(), FileIdInfo, &info, sizeof(info)) && std::ranges::any_of(info.FileId.Identifier, [](uint8_t part) { return part != 0; })) {
      id.first = info.VolumeSerialNumber;
      std::ranges::copy(info.FileId.Identifier, id.second.begin());
      return id;
    }
    BY_HANDLE_FILE_INFORMATION old;
    if (!::GetFileInformationByHandle(folder.get(), &old)) return id;
    const std::array<DWORD, 4> parts = {old.nFileIndexLow, old.nFileIndexHigh, old.ftCreationTime.dwLowDateTime, old.ftCreationTime.dwHighDateTime};
    id.first = old.dwVolumeSerialNumber;
    std::ranges::copy(base::as_byte_span(parts), id.second.begin());
    return id;
  }
  // Nothing says that a linked folder was moved away or that another took its place (its watch, on the folder that was there, is silent).
  void LookAtLinkedFolders() {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (std::ranges::any_of(linked_folders_, [](const auto& folder) { return FolderIdAt(folder.first) != folder.second; })) ScheduleReload();
  }
#endif

  // The mods/ folder as it is now, by its stamp. True when that differs from the last look (the first look is not a difference: the mods service reads mods/ itself at
  // startup). Only the stamp is taken here; the mods service reads the folder.
  bool LookAtMods() {
    if (options_.config_folder.empty() || startup_read_only_) return false;
    std::string stamp = ModsFolderStamp(options_.config_folder.AppendASCII(config::kModsFolderName));
    const bool first = !mods_stamp_.has_value();
    // A stamp of a folder that was not looked at whole cannot say that nothing changed (an edit past its budget leaves it as it was): that is a difference at every look.
    const bool differs = !first && (*mods_stamp_ != stamp || ModsFolderStampIsPartial(stamp));
    mods_stamp_ = std::move(stamp);
    return differs;
  }

  // The superboosts/ folder as it is now, by the same stamp as mods/ (a stamp of a folder, nothing of mods in it). True when that differs from the last look (the first look
  // is not a difference: the SuperBoost engine reads superboosts/ itself at startup).
  bool LookAtSuperBoosts() {
    if (options_.config_folder.empty() || startup_read_only_) return false;
    std::string stamp = ModsFolderStamp(options_.config_folder.AppendASCII(config::kSuperBoostsFolderName));
    const bool first = !superboosts_stamp_.has_value();
    const bool differs = !first && (*superboosts_stamp_ != stamp || ModsFolderStampIsPartial(stamp));
    superboosts_stamp_ = std::move(stamp);
    return differs;
  }

  // The pages/ folder, by the same stamp, and pages.toml by its size and time: what the page service and the start page slot read.
  std::string PagesStamp() {
    // The file's part goes first: the folder's stamp says at its end whether it is partial.
    std::string stamp;
    base::File::Info info;
    if (base::GetFileInfo(options_.config_folder.AppendASCII(config::kPagesFileName), &info))
      stamp = base::NumberToString(info.size) + ":" + base::NumberToString(info.last_modified.InMillisecondsSinceUnixEpoch()) + ":" +
              base::NumberToString(info.creation_time.InMillisecondsSinceUnixEpoch()) + "|";
    return stamp + ModsFolderStamp(options_.config_folder.AppendASCII(config::kPagesFolderName));
  }

  // The pages/ folder, by the same stamp. True when that differs from the last look (the first look is not a difference: the page service reads pages/ itself).
  bool LookAtPages() {
    if (options_.config_folder.empty() || startup_read_only_) return false;
    std::string stamp = PagesStamp();
    const bool differs = pages_stamp_.has_value() && (*pages_stamp_ != stamp || ModsFolderStampIsPartial(stamp));
    pages_stamp_ = std::move(stamp);
    return differs;
  }

  // The templates of themed/ and local/themed.toml as they are now, by their stamp. True when that differs from the last look (the first look is not a difference: the
  // themed service reads them itself at startup). themed/out/ is not in it: Crescent writes there.
  bool LookAtThemed() {
    if (options_.config_folder.empty() || startup_read_only_) return false;
    std::string stamp = ThemedStamp(options_.config_folder);
    const bool differs = themed_stamp_.has_value() && *themed_stamp_ != stamp;
    themed_stamp_ = std::move(stamp);
    return differs;
  }

  // ---- Modes ----
  // One mode file as it was last read.
  struct ModeEntry {
    bool loaded = false;
    Fingerprint fingerprint;
    std::optional<config::Value> last_good;
    config::FileStatus status;
    std::optional<config::Mode> mode;  // of the last version that read
    base::TimeTicks missing_since;     // when it was first not there; null while it is
  };
  // The names in modes/. `known` is false when the folder could not be listed whole: nothing is then taken to be gone.
  struct ModesListing {
    std::vector<std::string> names;
    bool known = false;
    std::string problem;
    Fingerprint folder;  // of modes/ itself
  };
  using ModesStampList = std::vector<std::pair<std::string, Fingerprint>>;

  base::FilePath ModesFolder() const {
    return options_.config_folder.empty() ? base::FilePath() : options_.config_folder.AppendASCII(config::kModesFolderName);
  }

  ModesListing ListModes() const {
    constexpr size_t kMostNames = 1000;
    ModesListing listing;
    const base::FilePath folder = ModesFolder();
    if (folder.empty()) return listing;
    listing.folder = MakeFingerprint(folder);
    if (listing.folder.presence == Presence::kAbsent) {
      listing.known = true;
      return listing;
    }
    if (listing.folder.presence != Presence::kPresent || listing.folder.kind != Kind::kDirectory) {
      listing.problem = "cannot be read";
      return listing;
    }
    int types = base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES;
#if BUILDFLAG(IS_POSIX)
    types |= base::FileEnumerator::SHOW_SYM_LINKS;  // a link to nowhere is a file that does not read, not one that is gone
#endif
    base::FileEnumerator files(folder, /*recursive=*/false, types, base::FilePath::StringType(),
                               base::FileEnumerator::FolderSearchPolicy::MATCH_ONLY, base::FileEnumerator::ErrorPolicy::STOP_ENUMERATION);
    for (base::FilePath path = files.Next(); !path.empty() && listing.names.size() < kMostNames; path = files.Next()) {
      listing.names.push_back(path.BaseName().AsUTF8Unsafe());
    }
    listing.known = files.GetError() == base::File::FILE_OK && listing.names.size() < kMostNames;
    if (!listing.known) listing.problem = "cannot be read";
    return listing;
  }

  // What the mode files look like, for the looks that do not wait for a watcher.
  ModesStampList ModesStamp(const ModesListing& listing) const {
    ModesStampList stamp;
    if (ModesFolder().empty()) return stamp;
    stamp.emplace_back(std::string(), listing.folder);
    for (const std::string& id : config::SelectModeFiles(listing.names).ids) stamp.emplace_back(id, MakeFingerprint(UserPath(config::ModeFileName(id))));
    return stamp;
  }

  // Reads one mode's file where it is not what it was. True when what is told of it differs.
  bool LoadMode(const std::string& id, bool read_all) {
    ModeEntry& entry = mode_entries_[id];
    const std::string name = config::ModeFileName(id);
    const base::FilePath path = UserPath(name);
    const Fingerprint fingerprint = MakeFingerprint(path);
    if (!read_all && entry.loaded && fingerprint == entry.fingerprint) return false;
    config::UserRead read = ReadUserFile(path, fingerprint, config::kMaxModeFileBytes);
    if (read.kind == config::UserRead::Kind::kMissing) return false;  // gone since the folder was listed: the next listing says so
    const bool too_large = read.kind == config::UserRead::Kind::kTooLarge;
    config::LayerInput input;
    input.name = name;
    input.user = std::move(read);
    input.last_good_user = entry.last_good.has_value() ? &*entry.last_good : nullptr;
    config::LayerOutput output = config::LoadLayer(input);
    if (too_large) {  // a mode's limit is its own, so say it as it is
      output.status.state = config::FileState::kError;
      output.status.error = config::Error();
      output.status.error.line = 1;
      output.status.error.column = 1;
      output.status.error.message = "larger than 64 KiB, not read";
    }
    std::optional<config::Mode> mode;
    if (output.user_layer.has_value()) {
      mode = config::ResolveMode(id, *output.user_layer, FileRouteNormalizer());
      output.status.warnings = mode->warnings;
      output.status.more_warnings = mode->more_warnings;
    }
    const bool same_value = output.user_layer.has_value() == entry.last_good.has_value() &&
                            (!output.user_layer.has_value() || config::EquivalentInOrder(*output.user_layer, *entry.last_good));
    const bool changed = !entry.loaded || output.status != entry.status || !same_value;
    if (!startup_read_only_ && changed && IsProblem(output.status)) {
      LOG(WARNING) << "Crescent config: " << config::SummarizeStatus({output.status}).text << "; the previous good values stay";
    }
    entry.loaded = true;
    entry.fingerprint = fingerprint;
    entry.last_good = std::move(output.user_layer);
    entry.status = std::move(output.status);
    entry.mode = std::move(mode);
    return changed;
  }

  // modes/ as it is now. True when what is told of the modes differs from before.
  bool LookAtModes(bool read_all) {
    const ModesListing listing = ListModes();
    const config::ModeFiles files = config::SelectModeFiles(listing.names);
    bool changed = listing.problem != modes_problem_ || files.warnings != mode_folder_warnings_;
    modes_problem_ = listing.problem;
    mode_folder_warnings_ = files.warnings;
    if (listing.known) {
      const base::TimeTicks now = base::TimeTicks::Now();
      for (auto it = mode_entries_.begin(); it != mode_entries_.end();) {
        ModeEntry& entry = it->second;
        if (std::ranges::find(files.ids, it->first) != files.ids.end()) {
          entry.missing_since = base::TimeTicks();
          ++it;
          continue;
        }
        // An editor that saves by writing the file anew leaves a moment with no file: it is gone when it is still not there a while later.
        if (entry.missing_since.is_null()) {
          entry.missing_since = now;
          modes_gone_timer_.Start(FROM_HERE, kSwapWait, base::BindOnce(&Worker::RetryWatching, base::Unretained(this)));
        }
        // Not waited for when the person asked for a reload: the answer is what is there now.
        if (!read_all && now - entry.missing_since < kSwapWait) {
          ++it;
          continue;
        }
        it = mode_entries_.erase(it);
        changed = true;
      }
      for (const std::string& id : files.ids) changed = LoadMode(id, read_all) || changed;
      if (!active_mode_.empty() && !mode_entries_.contains(active_mode_)) {
        LOG(WARNING) << "Crescent config: the mode " << config::ShownText(active_mode_) << " is off: its file is gone";
        gone_mode_ = std::exchange(active_mode_, std::string());
        changed = true;
      }
    }
    // Without a modes/ folder there is nothing to look at again: the config folder's watcher tells when one appears.
    modes_stamp_ = listing.folder.presence == Presence::kAbsent && mode_entries_.empty() ? ModesStampList() : ModesStamp(listing);
    UpdateModeWatchers();
    return changed;
  }

  ModesState ModesNow() const {
    ModesState state;
    state.turned_off = gone_mode_;
    if (!modes_problem_.empty() || !mode_folder_warnings_.empty()) {
      config::FileStatus folder;
      folder.name = config::kModesFolderName;
      folder.state = modes_problem_.empty() ? config::FileState::kOk : config::FileState::kUnreadable;
      folder.warnings = mode_folder_warnings_;
      state.statuses.push_back(std::move(folder));
    }
    for (const auto& [id, entry] : mode_entries_) {
      if (!entry.loaded) continue;
      state.statuses.push_back(entry.status);
      if (entry.mode.has_value()) state.modes.push_back(*entry.mode);
    }
    config::NameModesApart(&state.modes);
    state.switch_serial = switch_serial_;
    if (!gone_mode_.empty() && !mode_entries_.contains(gone_mode_)) {
      config::FileStatus gone;
      gone.name = config::ModeFileName(gone_mode_);
      gone.warnings.push_back("the mode is off: its file is gone");
      state.statuses.push_back(std::move(gone));
    }
    return state;
  }

  // The mode files in config-status.json, and which mode is on.
  void AddModesToStatus(config::StatusDocument* document) {
    ModesState state = ModesNow();
    const auto active = mode_entries_.find(active_mode_);
    const bool on = active != mode_entries_.end() && active->second.mode.has_value();
    // What the limits of the layout leave out of the mode that is on is said on the mode's own file.
    const std::optional<config::LayoutResolved>& layout = entries_[config::kLayoutFileName].layout;
    if (on && layout.has_value()) {
      const std::string name = config::ModeFileName(active_mode_);
      for (config::FileStatus& status : state.statuses) {
        if (status.name != name) continue;
        for (std::string& warning : config::OverlayModeLayout(*layout, *active->second.mode).warnings) {
          if (status.warnings.size() < config::kMaxModeWarnings) {
            status.warnings.push_back(std::move(warning));
          } else {
            ++status.more_warnings;
          }
        }
      }
    }
    std::move(state.statuses.begin(), state.statuses.end(), std::back_inserter(document->files));
    if (active_mode_.empty() && gone_mode_.empty()) return;
    config::ModeReport report;
    report.selected = active_mode_;
    report.on = on;
    if (on) report.title = std::ranges::find(state.modes, active_mode_, &config::Mode::id)->title;
    if (!gone_mode_.empty()) {
      report.problem = "the mode " + gone_mode_ + " is off: " + config::ModeFileName(gone_mode_) + " is gone";
    } else if (!on) {
      report.problem = config::ModeFileName(active_mode_) + " has not been read";
    }
    document->mode = std::move(report);
  }

  // The folder's watcher does not go into a modes/ or a mode file that is a link: where it leads is watched too.
  void UpdateModeWatchers() {
    if (ModesFolder().empty() || startup_read_only_) return;
    std::map<base::FilePath, base::FilePathWatcher::Type> targets;
    for (const auto& [id, fingerprint] : modes_stamp_) {
      if (!fingerprint.is_link) continue;
      const base::FilePath path = id.empty() ? ModesFolder() : UserPath(config::ModeFileName(id));
      const base::FilePath target = base::MakeAbsoluteFilePath(path);
      if (!target.empty()) targets.emplace(target, id.empty() ? base::FilePathWatcher::Type::kRecursive : base::FilePathWatcher::Type::kNonRecursive);
    }
    std::map<base::FilePath, std::unique_ptr<HeardWatcher>> watchers;
    for (const auto& [target, type] : targets) {
      if (auto found = mode_watchers_.find(target); found != mode_watchers_.end() && found->second) {
        watchers.emplace(target, std::move(found->second));
        continue;
      }
      auto watcher = std::make_unique<HeardWatcher>();
      if (watcher->Watch(target, type, base::BindRepeating(&Worker::OnHookWatchEvent, base::Unretained(this)))) watchers.emplace(target, std::move(watcher));
    }
    mode_watchers_ = std::move(watchers);
  }

  // The hooks folder as it is now, with what is known of each hook's last run. True when that differs from before.
  bool LookAtHooks() {
    config::HooksStatus hooks = ScanHooks(options_.config_folder);
    for (config::HookEventStatus& event : hooks.events) {
      for (config::HookEntry& hook : event.hooks) {
        if (const auto run = last_hook_runs_.find(hook.path); run != last_hook_runs_.end()) hook.last_run = run->second;
      }
    }
    UpdateHookWatchers();
    if (hooks == hooks_) return false;
    hooks_ = std::move(hooks);
    return true;
  }

  // The folder's watcher does not go into a hooks folder (or an <event>.d) that is a symbolic link, as a dotfile manager makes: its target is watched too.
  void UpdateHookWatchers() {
    if (options_.config_folder.empty() || startup_read_only_) return;
    const base::FilePath hooks = options_.config_folder.AppendASCII(config::kHooksFolderName);
    std::vector<base::FilePath> folders = {hooks};
    for (config::HookEvent event : config::kHookEvents) folders.push_back(hooks.AppendASCII(config::HookEventFolderName(event)));
    std::map<base::FilePath, std::unique_ptr<HeardWatcher>> watchers;
    for (const base::FilePath& folder : folders) {
      if (!base::IsLink(folder)) continue;
      const base::FilePath target = base::MakeAbsoluteFilePath(folder);
      if (target.empty() || !base::DirectoryExists(target) || watchers.contains(target)) continue;
      if (auto found = hook_watchers_.find(target); found != hook_watchers_.end() && found->second) {
        watchers.emplace(target, std::move(found->second));
        continue;
      }
      auto watcher = std::make_unique<HeardWatcher>();
      if (watcher->Watch(target, base::FilePathWatcher::Type::kRecursive, base::BindRepeating(&Worker::OnHookWatchEvent, base::Unretained(this)))) {
        watchers.emplace(target, std::move(watcher));
      }
    }
    hook_watchers_ = std::move(watchers);
  }

  void OnHookWatchEvent(const base::FilePath& path, bool error) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    // An error: the watcher stays as it is; what runs is looked at when its event happens, whatever the watchers say.
    ScheduleReload();
  }

  void Publish(UpdateBatch batch, bool status_changed) {
    if (status_changed || !status_written_) WriteStatusFile();
    batch.folder_linked = folder_linked_;
    batch.folder_read_only = folder_read_only_;
    if (std::exchange(keys_shown_news_, false)) batch.keys_text = keys_shown_;
    deliver_.Run(std::move(batch));
  }

  // config-status.json: one small document, replaced atomically, rewritten only when its content would differ.
  // The tables [panel.<id>] of `file` whose mod is not on with a panel, after the file's own warnings.
  void AddPanelNotes(std::string_view file, config::FileStatus* status) {
    const std::optional<config::LayoutResolved>& layout = entries_[config::kLayoutFileName].layout;
    if (!layout || mod_panels_.empty()) return;
    const std::set<std::string> on = PanelMods();
    for (std::string& note : config::LayoutPanelNotes(*layout, file, std::vector<std::string>(on.begin(), on.end()))) {
      if (status->warnings.size() < config::kMaxLayoutWarnings) {
        status->warnings.push_back(std::move(note));
      } else {
        ++status->more_warnings;
      }
    }
  }

  void WriteStatusFile() {
    if (options_.status_file.empty()) return;
    config::StatusDocument document;
    if (!options_.config_folder.empty()) document.folder = options_.config_folder.AsUTF8Unsafe();
    document.folder_exists = folder_exists_;
    document.folder_error = options_.folder_error;
    for (const char* name : config::kKnownFiles) {
      config::FileStatus status = entries_[name].status;
      // What the browser knows beyond the file: a rule of links.toml whose `profile` names no Profile (SetProfileNames). After the file's own warnings, within the
      // same cap. Worked out here, from the rules this sequence last read, so the document never holds warnings of an older version of the file.
      if (entries_[name].links.has_value()) {
        for (const std::string& warning : config::UnmatchedProfileWarnings(entries_[name].links->routes, profile_names_)) {
          if (status.warnings.size() < config::kMaxSettingsWarnings) {
            status.warnings.push_back(warning);
          } else {
            ++status.more_warnings;
          }
        }
      }
      // And where Settings > Shortcuts keeps a line of keybindings.toml from doing anything (SetShortcutOverrides).
      if (entries_[name].keys.has_value()) {
        for (const std::string& warning : config::KeybindingsClashWarnings(*entries_[name].keys, shortcut_overrides_, CurrentOs())) {
          if (status.warnings.size() < config::kMaxKeybindingsWarnings) {
            status.warnings.push_back(warning);
          } else {
            ++status.more_warnings;
          }
        }
        // What came of this start's move of those choices into the file goes first, so that a file full of other warnings does not push it past the cap.
        status.warnings.insert(status.warnings.begin(), keys_notes_.begin(), keys_notes_.end());
        if (status.warnings.size() > config::kMaxKeybindingsWarnings) {
          status.more_warnings += status.warnings.size() - config::kMaxKeybindingsWarnings;
          status.warnings.resize(config::kMaxKeybindingsWarnings);
        }
      }
      if (std::string_view(name) == config::kLayoutFileName) AddPanelNotes(name, &status);
      // What the Profiles lack of what the rules name, after the file's own warnings, within the same cap.
      if (std::string_view(name) == config::kRulesFileName) {
        for (const std::string& note : rules_notes_) {
          if (status.warnings.size() < config::kMaxRulesWarnings) {
            status.warnings.push_back(note);
          } else {
            ++status.more_warnings;
          }
        }
      }
      document.files.push_back(std::move(status));
      // A local/ overlay is listed after its shared file, when it is there.
      if (const std::string overlay = LocalOverlayOf(name); !overlay.empty()) {
        const Entry& local = entries_[overlay];
        if (local.loaded && local.status.state != config::FileState::kMissing) {
          config::FileStatus local_status = local.status;
          if (overlay == config::kLocalLayoutFileName) AddPanelNotes(config::kLocalLayoutFileName, &local_status);
          document.files.push_back(std::move(local_status));
        }
      }
    }
    AddModesToStatus(&document);
    document.hooks = hooks_;
    document.programs = declared_programs_;
    for (config::ProgramEntry& program : document.programs) {
      // The real path of the file the entry names, worked out now (this sequence may block): a link to a folder can be pointed elsewhere while the written path stays the
      // same, and a run belongs to the file it was. Empty when it cannot be worked out, and then no run is shown.
      program.real = program.resolved.empty() ? std::string() : HookPathText(base::MakeAbsoluteFilePath(base::FilePath::FromUTF8Unsafe(program.resolved)));
      const auto last = last_program_runs_.find(program.kind + ":" + program.id);
      if (last != last_program_runs_.end() && config::LastRunIsOf(last->second, program)) {
        program.last_run = last->second.run;
        program.over_limit = last->second.over_limit;
      }
    }
    document.live_folders = live_folder_statuses_;
    for (const auto& [profile, mods] : mod_statuses_) document.mods.insert(document.mods.end(), mods.begin(), mods.end());
    document.migrations = options_.migrations;
    document.theme_sync = theme_sync_;
    document.entry_sync = entry_sync_;
    document.themed = themed_;
    document.pages_schedule = config::MergePagesSchedule(pages_schedule_);
    document.config_sync = config_sync_;
    document.safe_mode = options_.safe_mode;
    document.themes = shipped_statuses_;
    document.themes.insert(document.themes.end(), themes_.statuses.begin(), themes_.statuses.end());
    const std::string json = config::BuildStatusJson(document);
    if (status_written_ && json == last_status_json_) return;
    // The user data directory is the browser's own; it exists in a running browser, and a test's is made here.
    base::CreateDirectory(options_.status_file.DirName());
    if (base::ImportantFileWriter::WriteFileAtomically(options_.status_file, json)) {
      last_status_json_ = json;
      status_written_ = true;
      status_write_failure_logged_ = false;
    } else {
      // Once, not on every publish: a user data directory that cannot be written would otherwise fill the log.
      LOG_IF(WARNING, !status_write_failure_logged_) << "Crescent config: " << kConfigStatusFileName << " could not be written";
      status_write_failure_logged_ = true;
    }
  }

  // The folder's watcher and, for each symbolic link, its target's watcher; whatever is missing is made, and tried again every few seconds while it cannot be.
  void EnsureWatchers() {
    if (!folder_watcher_) StartWatching();
    bool missing = false;
    for (const std::string& known : FilesRead()) {
      Entry& entry = entries_[known];
      if (!entry.status.symlink) continue;
      UpdateTargetWatcher(known, &entry, /*is_link=*/true);
      missing = missing || !entry.target_watcher;
    }
    UpdateLocalFolderWatcher();  // a watch of it that failed is tried again by its own timer (RetryLocalWatchLater)
    if (missing && !retry_timer_.IsRunning()) {
      retry_timer_.Start(FROM_HERE, kWatchRetry, base::BindOnce(&Worker::RetryWatching, base::Unretained(this)));
    }
    LookWhileUnheard();
  }

  bool AnyUnheard() const {
    auto unheard = [](const auto& entry) { return entry.second && entry.second->unheard(); };
    return (folder_watcher_ && folder_watcher_->unheard()) || std::ranges::any_of(theme_watchers_, unheard) || std::ranges::any_of(hook_watchers_, unheard) ||
           std::ranges::any_of(mode_watchers_, unheard);
  }

  // While a watcher has not been heard from (kUnheardLook), what it would report is looked for.
  void LookWhileUnheard() {
    if (!AnyUnheard()) {
      unheard_timer_.Stop();
      unheard_looks_ = 0;
      unheard_put_offs_ = 0;
    } else if (!unheard_timer_.IsRunning()) {
      unheard_timer_.Start(FROM_HERE, unheard_looks_ < kUnheardQuickLooks ? kUnheardLook : kWatchRetry,
                           base::BindOnce(&Worker::OnUnheard, base::Unretained(this)));
    }
  }

  void OnUnheard() {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (!AnyUnheard()) {  // heard since the timer was set: nothing to look for
      unheard_looks_ = 0;
      unheard_put_offs_ = 0;
      return;
    }
    // No watcher's debounce waits for an editor that is saving a file in place here, so the look does.
    if (unheard_put_offs_ < kUnheardPutOffs && JustWritten()) {
      ++unheard_put_offs_;
      unheard_timer_.Start(FROM_HERE, options_.debounce, base::BindOnce(&Worker::OnUnheard, base::Unretained(this)));
      return;
    }
    unheard_put_offs_ = 0;
    if (++unheard_looks_ >= kUnheardQuickLooks) LogStillUnheard();
    ++g_unheard_reloads;
    Reload(/*only_changed=*/true);  // which ends by setting the timer again (EnsureWatchers)
  }

  void LogStillUnheard() {
    if (folder_watcher_) folder_watcher_->LogStillUnheard();
    for (const auto* watchers : {&theme_watchers_, &hook_watchers_, &mode_watchers_}) {
      for (const auto& [path, watcher] : *watchers) {
        if (watcher) watcher->LogStillUnheard();
      }
    }
  }

#if BUILDFLAG(IS_MAC)
  // Every kLook, for the folder events that are late or lost. A fingerprint of each config file; a file is read only where its fingerprint is not the one it was
  // read with.
  void OnLook() {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (g_hold_back_looks) return;  // HoldBackLooksForTesting
    if (debounce_timer_.IsRunning()) return;  // a read is coming
    bool mods_differ = false;
    if (mods_stamp_.has_value() && !options_.config_folder.empty()) {
      const std::string now = ModsFolderStamp(options_.config_folder.AppendASCII(config::kModsFolderName));
      mods_differ = now != *mods_stamp_;
      if (!mods_differ && ModsFolderStampIsPartial(now) && base::TimeTicks::Now() >= partial_mods_recheck_) {
        mods_differ = true;
        partial_mods_recheck_ = base::TimeTicks::Now() + kPartialModsRecheck;
      }
    }
    bool superboosts_differ = false;
    if (superboosts_stamp_.has_value() && !options_.config_folder.empty()) {
      const std::string now = ModsFolderStamp(options_.config_folder.AppendASCII(config::kSuperBoostsFolderName));
      superboosts_differ = now != *superboosts_stamp_;
      if (!superboosts_differ && ModsFolderStampIsPartial(now) && base::TimeTicks::Now() >= partial_superboosts_recheck_) {
        superboosts_differ = true;
        partial_superboosts_recheck_ = base::TimeTicks::Now() + kPartialModsRecheck;
      }
    }
    bool pages_differ = false;
    if (pages_stamp_.has_value() && !options_.config_folder.empty()) {
      const std::string now = PagesStamp();
      pages_differ = now != *pages_stamp_;
      if (!pages_differ && ModsFolderStampIsPartial(now) && base::TimeTicks::Now() >= partial_pages_recheck_) {
        pages_differ = true;
        partial_pages_recheck_ = base::TimeTicks::Now() + kPartialModsRecheck;
      }
    }
    const bool themed_differs = themed_stamp_.has_value() && !options_.config_folder.empty() && ThemedStamp(options_.config_folder) != *themed_stamp_;
    const bool modes_differ = !modes_stamp_.empty() && ModesStamp(ListModes()) != modes_stamp_;
    const bool differs = mods_differ || superboosts_differ || themed_differs || pages_differ || modes_differ ||
                         std::ranges::any_of(FilesRead(), [this](const std::string& name) { return MakeFingerprint(UserPath(name)) != entries_[name].fingerprint; });
    // As for OnUnheard: no watcher's debounce waits for an editor that is saving a file in place, so the look does.
    if (differs && look_put_offs_ < kUnheardPutOffs && JustWritten()) {
      ++look_put_offs_;
      return;
    }
    look_put_offs_ = 0;
    if (!differs) return;
    // Read now rather than after a debounce: the put-offs above were the wait, and a debounce would leave a moment where a half-read edit can be seen.
    LookAtLinksSoon();
    Reload(/*only_changed=*/true);
  }
#endif

  // Whether a config file or a theme's file (through any link) was written within the quiet moment.
  bool JustWritten() const {
    const base::Time now = base::Time::Now();
    auto written = [&](const base::FilePath& path) {
      base::File::Info info;
      return base::GetFileInfo(path, &info) && (now - info.last_modified).magnitude() < options_.debounce;
    };
    auto theme_written = [&](const base::FilePath& folder) {
      return written(folder.AppendASCII(config::kThemeFileName)) || written(folder.AppendASCII(config::kThemePaletteFileName));
    };
    if (!options_.omarchy_folder.empty() && theme_written(options_.omarchy_folder.AppendASCII("current").AppendASCII("theme"))) return true;
    if (options_.config_folder.empty()) return false;
    for (const std::string& name : FilesRead()) {
      if (written(UserPath(name))) return true;
    }
    for (const auto& [id, entry] : mode_entries_) {
      if (written(UserPath(config::ModeFileName(id)))) return true;
    }
    base::FileEnumerator themes(options_.config_folder.AppendASCII(config::kThemesFolderName), /*recursive=*/false, base::FileEnumerator::DIRECTORIES);
    size_t looked = 0;
    for (base::FilePath folder = themes.Next(); !folder.empty() && looked < 2 * config::kMaxUserThemes; folder = themes.Next(), ++looked) {
      if (theme_written(folder)) return true;
    }
    return false;
  }

  void StartWatching() {
    if (options_.config_folder.empty()) return;
    // Recursive on purpose: a non-recursive watch of a folder reports files coming and going but not a file edited in place. A folder that does not exist yet is
    // handled by the watcher itself (it watches the nearest folder that does, and reports when this one appears).
    auto watcher = std::make_unique<HeardWatcher>();
    const bool ok = watcher->Watch(options_.config_folder, base::FilePathWatcher::Type::kRecursive,
                                   base::BindRepeating(&Worker::OnWatchEvent, base::Unretained(this)));
    if (!ok) {
      LOG_IF(WARNING, !watch_failure_logged_) << "Crescent config: the config folder cannot be watched; it is checked again every few seconds";
      watch_failure_logged_ = true;
      retry_timer_.Start(FROM_HERE, kWatchRetry, base::BindOnce(&Worker::RetryWatching, base::Unretained(this)));
      return;
    }
    watch_failure_logged_ = false;
    folder_watcher_ = std::move(watcher);
  }

  void RetryWatching() {
    Reload(/*only_changed=*/true);  // what happened while nothing watched (and it makes the watchers that are missing)
  }

  void OnWatchEvent(const base::FilePath& path, bool error) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (error) {
      // The platform says it will not call again: watch anew, and read what may have been missed.
      DropFailed(std::move(folder_watcher_));
      retry_timer_.Start(FROM_HERE, base::Seconds(1), base::BindOnce(&Worker::RetryWatching, base::Unretained(this)));
      return;
    }
#if BUILDFLAG(IS_WIN)
    // As for Omarchy's folder below: a config folder that is not there yet is watched through a folder around it, %APPDATA% itself, where other programs write
    // all the time.
    if (folder_absent_ && !base::PathExists(options_.config_folder)) return;
#endif
    watcher_asked_ = true;
    ScheduleReload();
  }

  // A symbolic link target's watcher has its own callback: its failure ends that watcher only. The folder's keeps running, and the next reload makes the
  // target's anew.
  void OnTargetEvent(const std::string& name, const base::FilePath& path, bool error) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    if (error) {
      Entry& entry = entries_[name];
      DropFailed(std::move(entry.target_watcher));
      entry.watched_target.clear();
    }
    ScheduleReload();
  }

  // For a watcher that reports an error: it is still running, and uses itself once more after the report (macOS), so it goes a moment later.
  template <typename Watcher>
  static void DropFailed(std::unique_ptr<Watcher> watcher) {
    if (watcher) base::SequencedTaskRunner::GetCurrentDefault()->DeleteSoon(FROM_HERE, std::move(watcher));
  }

  void ScheduleReload() {
    LookAtLinksSoon();
    const base::TimeTicks now = base::TimeTicks::Now();
    if (first_event_.is_null()) first_event_ = now;
    base::TimeDelta wait = options_.debounce;
    const base::TimeDelta left = kLongestWait - (now - first_event_);
    if (left < wait) wait = left.is_negative() ? base::TimeDelta() : left;
    debounce_timer_.Start(FROM_HERE, wait, base::BindOnce(&Worker::OnQuiet, base::Unretained(this)));
  }

  void OnQuiet() {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    first_event_ = base::TimeTicks();
    Reload(/*only_changed=*/true, /*watched=*/std::exchange(watcher_asked_, false));
  }

  // A local/ that is a link or a junction. Where it leads can change with no event anywhere a watcher looks (a link further along is pointed elsewhere, a junction
  // is swapped for another), so for as long as it is one it is looked at every kLocalLook (OnLocalLook): that look is what the config folder's promise rests on.
  // Outside Windows a watcher of the folder it leads to makes the usual edit quicker, and watches that folder alone: local/ may lead anywhere, the folder above
  // included. On Windows there is none: the platform's watcher always hears the whole tree below, and a busy folder there would set off read after read.
  // Called before the files are read and again after, so that a link pointed elsewhere during the read is watched, and looked at, anew.
  void UpdateLocalFolderWatcher() {
    if (options_.config_folder.empty() || startup_read_only_) return;
    const base::FilePath local = options_.config_folder.AppendASCII("local");
    const LocalFolder found = LookAtLocalFolder();
    if (found.unsure) return;  // the timer and the watch go on as they were
    const bool linked = found.linked;
    if (!linked) {
      local_look_timer_.Stop();
      // It was a link when the files were read, and is none any more: no look comes after this one, and the event of that change may be lost. So one more look is made
      // now, which asks for a read. That read finds no link (NoteFollowedFolder), so this happens once.
      if (std::exchange(local_linked_, false)) LookAtLocal();
    } else if (!local_look_timer_.IsRunning()) {
      local_look_timer_.Start(FROM_HERE, kLocalLook, base::BindRepeating(&Worker::OnLocalLook, base::Unretained(this)));
    }
#if !BUILDFLAG(IS_WIN)
    const base::FilePath target = linked ? FinalDirectory(local) : base::FilePath();
    if (local_watcher_ && target == local_watched_) return;
    local_watcher_.reset();
    local_watched_.clear();
    // No link, one to nowhere, or a watch that failed and is not to be tried again yet.
    if (target.empty() || local_rearm_timer_.IsRunning()) return;
    auto watcher = std::make_unique<HeardWatcher>();
    ++g_local_watch_tries;
    if (g_fail_local_watch || !watcher->Watch(target, base::FilePathWatcher::Type::kNonRecursive,
                                              base::BindRepeating(&Worker::OnLocalWatchEvent, base::Unretained(this)))) {
      RetryLocalWatchLater();  // as after a watch that reports an error
      return;
    }
    local_watcher_ = std::move(watcher);
    local_watched_ = target;
    ++g_local_watches;
#endif
  }

  // The folder a linked local/ leads to, as the reads that follow will find it: what the look at local/ compares with. Taken only by a load that reads the files
  // (before it does, so that a link pointed elsewhere during the read is seen by the next look), never by the tidying that follows: a junction that dangles after the
  // reads must still be a difference to the next look.
  void NoteFollowedFolder() {
    if (options_.config_folder.empty() || startup_read_only_) return;
    const LocalFolder found = LookAtLocalFolder();
    if (found.unsure) return;  // what was known stays
    local_linked_ = found.linked;
    local_followed_ = found.linked ? found.followed : FolderIdentity();
  }

  // What local/ itself is now: a link or not, and the folder it leads to. A lookup that fails for a reason that says nothing (an I/O error of a share) is `unsure`:
  // nothing is known then, and what was known stays (the timer goes on, the folder identity is kept, no read is asked for).
  struct LocalFolder {
    bool unsure = false;
    bool linked = false;
    FolderIdentity followed;
  };
  LocalFolder LookAtLocalFolder() const {
    LocalFolder found;
    if (g_fail_local_lookups) {  // ConfigService::FailLocalLookupsForTesting
      found.unsure = true;
      return found;
    }
    const base::FilePath local = options_.config_folder.AppendASCII("local");
    found.linked = IsLinkChecked(local, &found.unsure);
    if (found.linked) found.followed = FollowedFolder(local, &found.unsure);
    return found;
  }

  // The watch of a linked local/ could not be set up, or has said it will not call again. It is tried again kWatchRetry later and no sooner, however many reads
  // come between: a failure that lasts would otherwise repeat at their pace. The retry sets up the watch and reads nothing; the look at local/ does that.
  void RetryLocalWatchLater() {
    local_rearm_timer_.Start(FROM_HERE, kWatchRetry, base::BindOnce(&Worker::UpdateLocalFolderWatcher, base::Unretained(this)));
    ++g_local_watch_retries;
  }

  void OnLocalWatchEvent(const base::FilePath& path, bool error) {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    ++g_local_watch_events;
    if (error) {
      local_watcher_.reset();
      local_watched_.clear();
      RetryLocalWatchLater();
    }
    ScheduleReload();
  }

  // A read that fails as a locked file does (ConfigService::FailLocalReadsForTesting), for the files that are read through local/.
  static bool FailsLocalRead(const std::string& name) { return g_fail_local_reads && (name == config::kPathsFileName || IsLocalOverlayFile(name)); }
  // A lookup that fails as an I/O error does (ConfigService::FailLocalLookupsForTesting), for the same files, in the look at a linked local/ only.
  static bool FailsLocalLookup(const std::string& name) { return g_fail_local_lookups && (name == config::kPathsFileName || IsLocalOverlayFile(name)); }
  static Fingerprint FailedLookup() {
    Fingerprint fingerprint;
    fingerprint.presence = Presence::kUnreadable;
    fingerprint.lookup_failed = true;
    return fingerprint;
  }
  static config::UserRead FailedRead(const Fingerprint& fingerprint) {
    config::UserRead read;
    read.kind = config::UserRead::Kind::kUnreadable;
    read.symlink = fingerprint.is_link;
    return read;
  }

  // Whether a file read through a linked local/ is now something other than what was last read from it. If so it is flagged (distrusted_): the next load, whoever
  // asks for it, reads it as it is then, whatever its fingerprint says, and clears the flag when that read answers. The look keeps no text. Three cases:
  //  - Nothing can be said of the file for now: the lookup failed for a reason that is no word on it, or the file is there and cannot be read (it is locked, or an
  //    error). No difference; the next look tries again.
  //  - The place changed: the file is gone, is a folder or another thing that is not a file, is a link now or no more, leads elsewhere, or is another file. That is
  //    a difference whatever can or cannot be read of it, and the load shows what it finds.
  //  - The text changed: it is read as the last load read it (the same read, the same size cap) and compared with what that load used. No write time, size or
  //    change time is looked at, since a file saved in place within the file system's clock tick keeps all three.
  bool LocalFileDiffers(const std::string& name) {
    Entry& entry = entries_[name];
    const base::FilePath path = UserPath(name);
    if (path.empty()) return false;
    const Fingerprint fingerprint = FailsLocalLookup(name) ? FailedLookup() : MakeFingerprint(path);
    if (fingerprint.lookup_failed) return false;
    const config::UserRead read = ReadForLoad(name, entry, path, fingerprint);
    if (SameShape(fingerprint, entry.fingerprint)) {
      if (ReadFailedForNow(fingerprint, read)) return false;
      const std::string hash = read.kind == config::UserRead::Kind::kContent ? base::SHA1HashString(read.text) : std::string();
      if (read.kind == entry.read_kind && hash == entry.content_hash) return false;
    }
    distrusted_.insert(name);
    return true;
  }

  // A look at a linked local/: which folder it leads to now, and the files read from it. Anything different from what was last read is a reload, as a watcher's
  // event is. Every file is looked at, at every look and whether or not a read is already waiting: a file that changes at every look cannot hide another's change.
  // A lookup of local/ that fails for a reason that says nothing is no difference. ConfigService::LookAtLocalForTesting runs it when a test says.
  void LookAtLocal() {
    DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
    ++g_local_looks;
    bool differs = LocalFileDiffers(config::kPathsFileName);
    for (const char* name : config::kKnownFiles) {
      if (const std::string overlay = LocalOverlayOf(name); !overlay.empty() && LocalFileDiffers(overlay)) differs = true;
    }
    const LocalFolder found = LookAtLocalFolder();
    const bool moved = !found.unsure && (!found.linked || found.followed != local_followed_);
    if (!differs && !moved) return;
    ++g_local_look_reloads;
    ScheduleReload();
  }

  void OnLocalLook() {
    if (g_hold_back_local_look) return;  // HoldBackLocalLookForTesting
    LookAtLocal();
  }

  // A symbolic link's target may live anywhere (a dotfiles repository), where the folder's watcher does not look.
  void UpdateTargetWatcher(const std::string& name, Entry* entry, bool is_link) {
    if (!is_link) {
      entry->target_watcher.reset();
      entry->watched_target.clear();
      return;
    }
    const base::FilePath path = UserPath(name);
    base::FilePath target = base::MakeAbsoluteFilePath(path);
#if BUILDFLAG(IS_POSIX)
    if (target.empty()) target = base::ReadSymbolicLinkAbsolute(path).value_or(base::FilePath());
#endif
    if (target.empty()) {
      entry->target_watcher.reset();
      entry->watched_target.clear();
      return;
    }
    if (entry->target_watcher && target == entry->watched_target) return;
#if BUILDFLAG(IS_POSIX)
    // The platform's file watcher opens what it watches. A pipe (or a device) as the target would block it for ever, so such a target is not watched at all;
    // a link to one is "unreadable" and is looked at again every few seconds (EnsureWatchers) in case it becomes a file.
    base::stat_wrapper_t info;
    if (base::File::Stat(target, &info) == 0 && !S_ISREG(info.st_mode) && !S_ISDIR(info.st_mode)) {
      entry->target_watcher.reset();
      entry->watched_target.clear();
      return;
    }
#endif
    auto watcher = std::make_unique<HeardWatcher>();
    if (watcher->Watch(target, base::FilePathWatcher::Type::kNonRecursive, base::BindRepeating(&Worker::OnTargetEvent, base::Unretained(this), name))) {
      entry->target_watcher = std::move(watcher);
      entry->watched_target = target;
    } else {
      entry->target_watcher.reset();
      entry->watched_target.clear();
    }
  }

  const ConfigServiceOptions options_;
  const base::RepeatingCallback<void(UpdateBatch)> deliver_;
  LoadedThemes themes_;  // the person's themes and Follow Omarchy, as last read
  std::vector<config::ThemeStatus> shipped_statuses_;  // for config-status.json, as startup read them
  std::map<base::FilePath, std::unique_ptr<HeardWatcher>> theme_watchers_;
#if BUILDFLAG(IS_WIN)
  std::map<base::FilePath, FolderId> linked_folders_;  // the folders that themes/ and the themes in it link to, by the link, as they were at the last reload
  base::RepeatingTimer linked_folders_timer_;
  std::set<base::FilePath> absent_theme_watches_;  // watched paths that were not there at the last reload
#endif
  bool omarchy_seen_ = false;
  base::OneShotTimer swap_timer_;
  LinkRetryWaits link_waits_;
  base::OneShotTimer link_timer_;
  std::map<std::string, Entry> entries_;
  std::set<std::string> local_news_;  // local/ overlays that changed and the UI has not been told (AddUpdate)
  std::vector<std::string> rules_notes_;  // SetRulesNotes
  bool folder_exists_ = false;
#if BUILDFLAG(IS_WIN)
  bool folder_absent_ = false;  // nothing of its name was there at the last look, not even a file in its place
#endif
  bool folder_linked_ = false;
  bool folder_read_only_ = false;  // a new file could not be made in the folder (FolderWritable)
  bool status_written_ = false;
  bool startup_read_only_ = false;  // ReadOnceForStartup: no watcher, no log
  bool status_write_failure_logged_ = false;
  bool watch_failure_logged_ = false;
  std::string last_status_json_;
  std::vector<config::SettingsKey> shortcut_overrides_;
  std::string keys_file_text_;          // keybindings.toml as it was last read, also when it does not parse; empty while there is none, or it cannot be read
  base::Time keys_read_time_;           // when that text was first read
  int keys_watch_ = 0;                  // WatchKeysText
  std::optional<KeysText> keys_shown_;  // LookAtKeysText
  bool keys_shown_news_ = false;        // the UI has not been told of it
  bool keys_lines_moved_ = false;       // the last read gave the same keys on other lines (WriteMovedKeyLines)
  std::vector<std::string> keys_notes_;
  std::vector<std::string> profile_names_;
  std::optional<config::ThemeSyncReport> theme_sync_;
  std::map<std::string, config::PagesScheduleStatus> pages_schedule_;  // SetPagesScheduleStatus, by Profile
  std::optional<config::ThemedStatus> themed_;  // what the last pass of the theme templates did (SetThemedStatus)
  std::optional<config::EntrySyncReport> entry_sync_;
#if !BUILDFLAG(IS_WIN)
  ConfigSaves saves_;  // for ReadEntries
  // Entry sync's notes, which say what came from another computer, and the ones that count: of the last answer, or what the start had of them (ArrivedNow).
  base::FilePath entry_notes_file_;
  std::optional<sync::EntryCheckpoint> entry_checkpoint_;
#endif
  std::optional<config::ConfigSyncReport> config_sync_;
  config::HooksStatus hooks_;
  std::optional<std::string> mods_stamp_;  // ModsFolderStamp at the last look; none before the first
  std::optional<std::string> superboosts_stamp_;  // the same stamp of superboosts/
  std::optional<std::string> themed_stamp_;  // ThemedStamp at the last look; none before the first
  std::optional<std::string> pages_stamp_;   // the same stamp as mods/, of pages/
#if BUILDFLAG(IS_MAC)
  base::TimeTicks partial_mods_recheck_;   // not before this time is a partial stamp a difference again (Worker::OnLook)
  base::TimeTicks partial_superboosts_recheck_;
  base::TimeTicks partial_pages_recheck_;
#endif
  std::map<std::string, config::HookRun> last_hook_runs_;  // by path under hooks/, for this run of the browser
  // The programs the files declare, and the last run of each kind and id, by "<kind>:<id>", for this run of the browser.
  std::vector<config::ProgramEntry> declared_programs_;
  std::vector<config::LiveFolderStatus> live_folder_statuses_;
  std::map<std::string, std::vector<config::ModStatusEntry>> mod_statuses_;  // by Profile folder
  std::map<std::string, std::vector<std::string>> mod_panels_;                // the panel mods that are on, by Profile folder
  std::map<std::string, std::vector<std::string>> mod_pages_;                 // the same for the mods with a page; set with mod_panels_
  std::map<std::string, config::ProgramLastRun> last_program_runs_;
  std::map<base::FilePath, std::unique_ptr<HeardWatcher>> hook_watchers_;  // by the target of a linked hooks folder
  std::map<std::string, ModeEntry> mode_entries_;                          // by the mode's id
  std::string active_mode_;                                                // the selected mode's id; empty: none
  std::string gone_mode_;                                                  // the selected mode that was turned off because its file went
  int switch_serial_ = 0;                                                  // of the last switch the UI thread sent
  std::string modes_problem_;                                              // why modes/ cannot be listed
  std::vector<std::string> mode_folder_warnings_;                          // the names in modes/ that are no mode
  ModesStampList modes_stamp_;
  std::map<base::FilePath, std::unique_ptr<HeardWatcher>> mode_watchers_;  // by what a linked modes/ or mode file leads to
  base::OneShotTimer modes_gone_timer_;
  std::unique_ptr<HeardWatcher> folder_watcher_;
  std::unique_ptr<HeardWatcher> local_watcher_;  // of the folder a linked local/ leads to; never one on Windows
  base::FilePath local_watched_;                 // that folder, while it is watched
  std::set<std::string> distrusted_;             // files to read at the next load whatever their fingerprints say, until a read answers (LocalFileDiffers)
  bool local_linked_ = false;                    // local/ was a link when the files were last read
  FolderIdentity local_followed_;                // the folder a linked local/ led to when the files were last read
  base::OneShotTimer local_rearm_timer_;         // while it runs, the watch of a linked local/ that failed is not tried again
  base::RepeatingTimer local_look_timer_;        // kLocalLook, while local/ is a link
  base::OneShotTimer debounce_timer_;
  base::OneShotTimer retry_timer_;
  base::OneShotTimer recheck_timer_;
  base::OneShotTimer unheard_timer_;
  int unheard_looks_ = 0;
  int unheard_put_offs_ = 0;  // since the last look (kUnheardPutOffs)
#if BUILDFLAG(IS_MAC)
  base::RepeatingTimer look_timer_;  // kLook
  int look_put_offs_ = 0;            // of OnLook, since the files last matched or a read was asked for
#endif
  ConfigWriter writer_ = ConfigWriter::kSettings;  // who the write that is under way is for
  std::map<std::string, std::pair<std::string, std::string>> migrated_texts_;  // of RunMigrations (ConfigServiceOptions::migrated_texts)
  std::string migrated_folder_;
#if !BUILDFLAG(IS_WIN)
  std::unique_ptr<ConfigHistory> history_;  // none in a run that keeps no history
#endif
  base::TimeTicks first_event_;
  bool watcher_asked_ = false;  // the folder's watcher is among those that asked for the read that is coming
  SEQUENCE_CHECKER(sequence_checker_);
};

ConfigService::ConfigService(ConfigServiceOptions options)
    : options_(std::move(options)),
      file_runner_(base::ThreadPool::CreateSequencedTaskRunner(
          {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::BLOCK_SHUTDOWN})),
      worker_() {
  if (!options_.shipped_themes) options_.shipped_themes = base::MakeRefCounted<base::RefCountedData<ShippedThemes>>(ReadShippedThemes(options_.defaults_folder));
  active_mode_ = options_.active_mode;
#if !BUILDFLAG(IS_WIN)
  // Asked here, once, at the start (which may block), and again on the file sequence before every use of the store.
  if (!options_.may_save_themes || ConfigHistory::WhyNone(options_.history_data_folder, options_.config_folder, options_.persons_folder)) options_.history_data_folder.clear();
#endif
  keys_text_subscribers_.set_removal_callback(base::BindRepeating(&ConfigService::KeysTextSubscriberGone, base::Unretained(this)));
  worker_.emplace(file_runner_, options_, base::BindPostTaskToCurrentDefault(base::BindRepeating(&ConfigService::OnUpdates, weak_factory_.GetWeakPtr())));
  options_.migrated_texts.clear();  // the worker has them
#if !BUILDFLAG(IS_WIN)
  if (keeps_history()) {
    worker_.AsyncCall(&Worker::KeepHistory).WithArgs(base::BindPostTaskToCurrentDefault(base::BindRepeating(&ConfigService::OnHistory, weak_factory_.GetWeakPtr())));
  }
#endif
}

ConfigService::~ConfigService() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // Destroying the SequenceBound destroys the worker on its sequence, behind every task already queued: the watchers and the timers stop there, and a write
  // that was asked for before this finishes first. The sequence blocks the browser's shutdown for those tasks; its delayed tasks (the debounce and retry timers)
  // do not (the thread pool treats a delayed task of a BLOCK_SHUTDOWN sequence as skip-on-shutdown), so a quit never waits for a timer.
}

#if !BUILDFLAG(IS_WIN)
void ConfigService::OnHistory(ConfigHistoryState state) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  history_state_ = std::make_unique<ConfigHistoryState>(std::move(state));
  history_subscribers_.Notify();
}

base::CallbackListSubscription ConfigService::SubscribeToHistory(base::RepeatingClosure callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return history_subscribers_.Add(std::move(callback));
}

std::string ConfigService::TakeDamagedHistoryName() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!history_state_ || history_state_->damaged == history_damaged_taken_) return std::string();
  history_damaged_taken_ = history_state_->damaged;
  return history_damaged_taken_;
}

void ConfigService::PlanUndo(uint64_t n, bool back_to_before, base::OnceCallback<void(std::unique_ptr<ConfigUndo>)> callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::PlanUndo).WithArgs(n, back_to_before).Then(std::move(callback));
}

void ConfigService::CarryOutUndo(std::unique_ptr<ConfigUndo> undo, base::OnceCallback<void(ConfigUndoResult)> callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::CarryOutUndo).WithArgs(std::move(undo)).Then(std::move(callback));
}

void ConfigService::ForgetHistory(base::OnceCallback<void(std::string)> callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  ++history_forgets_;
  ++history_forgetting_;
  worker_.AsyncCall(&Worker::ForgetHistory).Then(base::BindOnce(&ConfigService::OnHistoryForgotten, weak_factory_.GetWeakPtr(), std::move(callback)));
  history_subscribers_.Notify();
}

void ConfigService::OnHistoryForgotten(base::OnceCallback<void(std::string)> callback, std::string why) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  --history_forgetting_;
  history_subscribers_.Notify();
  std::move(callback).Run(std::move(why));
}
#endif

void ConfigService::Start() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (started_) return;
  started_ = true;
  worker_.AsyncCall(&Worker::Start);
}

void ConfigService::ReloadAll() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::ReloadAll);
}

void ConfigService::ReloadAllThen(base::OnceClosure done) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // The worker posts what it read to this sequence before its task ends, so it is taken in before `done` runs.
  worker_.AsyncCall(&Worker::ReloadAll).Then(std::move(done));
}

std::string ConfigService::AppVersion() { return BrowserVersion(); }

void ConfigService::SetRulesNotes(std::vector<std::string> notes) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::SetRulesNotes).WithArgs(std::move(notes));
}

void ConfigService::SetProfileNames(std::vector<std::string> names) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::SetProfileNames).WithArgs(std::move(names));
}

void ConfigService::SetThemeSyncReport(std::optional<config::ThemeSyncReport> report) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::SetThemeSyncReport).WithArgs(std::move(report));
}

void ConfigService::SetEntrySyncReport(std::optional<config::EntrySyncReport> report) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::SetEntrySyncReport).WithArgs(std::move(report));
}

void ConfigService::SetConfigSyncReport(std::optional<config::ConfigSyncReport> report) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::SetConfigSyncReport).WithArgs(std::move(report));
}

void ConfigService::SetShortcutOverrides(std::vector<config::SettingsKey> overrides) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::SetShortcutOverrides).WithArgs(std::move(overrides));
}

void ConfigService::SetDeclaredProgramsOfKind(std::string kind, std::vector<config::ProgramEntry> programs) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::SetDeclaredProgramsOfKind).WithArgs(std::move(kind), std::move(programs));
}

void ConfigService::SetLiveFolderStatuses(std::vector<config::LiveFolderStatus> folders) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::SetLiveFolderStatuses).WithArgs(std::move(folders));
}

void ConfigService::SetModStatuses(std::string profile, std::vector<config::ModStatusEntry> mods) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::SetModStatuses).WithArgs(std::move(profile), std::move(mods));
}

void ConfigService::SetModPanels(std::string profile, std::vector<std::string> mods, std::vector<std::string> pages) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::SetModPanels).WithArgs(std::move(profile), std::move(mods), std::move(pages));
}

void ConfigService::ReportProgramRun(config::ProgramLastRun last) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::ReportProgramRun).WithArgs(std::move(last));
}

void ConfigService::ReportHookRun(const std::string& path, const config::HookRun& run) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::ReportHookRun).WithArgs(path, run);
}

void ConfigService::SimulateTargetWatcherErrorForTesting(const std::string& file) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::SimulateTargetWatcherError).WithArgs(file);
}

void ConfigService::SimulateLocalWatcherErrorForTesting() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::SimulateLocalWatcherError);
}

void ConfigService::LookAtLocalForTesting(base::OnceClosure done) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::LookAtLocalNow).Then(std::move(done));
}

void ConfigService::AddObserver(ConfigObserver* observer) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  observers_.AddObserver(observer);
}

void ConfigService::RemoveObserver(ConfigObserver* observer) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  observers_.RemoveObserver(observer);
}

base::CallbackListSubscription ConfigService::Subscribe(base::RepeatingClosure callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return subscribers_.Add(std::move(callback));
}

base::CallbackListSubscription ConfigService::SubscribeToKeybindingsText(base::RepeatingClosure callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (keys_text_subscribers_.empty()) worker_.AsyncCall(&Worker::WatchKeysText).WithArgs(++keys_watch_);
  return keys_text_subscribers_.Add(std::move(callback));
}

void ConfigService::KeysTextSubscriberGone() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!keys_text_subscribers_.empty()) return;
  ++keys_watch_;  // an answer that is on its way is for nobody
  worker_.AsyncCall(&Worker::WatchKeysText).WithArgs(0);
  keys_text_ = config::ShownFile();
  keys_lines_.clear();
  keys_read_time_ = base::Time();
  keys_older_in_use_ = false;
}

base::CallbackListSubscription ConfigService::SubscribeToMods(base::RepeatingClosure callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return mods_subscribers_.Add(std::move(callback));
}

base::CallbackListSubscription ConfigService::SubscribeToSuperBoosts(base::RepeatingClosure callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return superboost_subscribers_.Add(std::move(callback));
}

base::CallbackListSubscription ConfigService::SubscribeToPages(base::RepeatingClosure callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return pages_subscribers_.Add(std::move(callback));
}

base::CallbackListSubscription ConfigService::SubscribeToThemed(base::RepeatingClosure callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return themed_subscribers_.Add(std::move(callback));
}

void ConfigService::SetPagesScheduleStatus(const std::string& profile, std::optional<config::PagesScheduleStatus> status) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::SetPagesScheduleStatus).WithArgs(profile, std::move(status));
}

void ConfigService::SetThemedStatus(config::ThemedStatus status) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (themed_ == status) return;
  themed_ = status;
  worker_.AsyncCall(&Worker::SetThemedStatus).WithArgs(std::move(status));
  subscribers_.Notify();
}

const config::FileStatus* ConfigService::status(const std::string& file) const {
  for (const config::FileStatus& status : statuses_) {
    if (status.name == file) return &status;
  }
  return nullptr;
}

const config::Value* ConfigService::merged(const std::string& file) const {
  auto it = merged_.find(file);
  return it == merged_.end() ? nullptr : &it->second;
}

void ConfigService::EnsureFolderExists(base::OnceCallback<void(bool)> callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::EnsureFolder).Then(std::move(callback));
}

void ConfigService::WriteValue(const std::string& file, config::Path path, config::Value value, ConfigWriteCallback callback, ConfigWriter writer) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::Write).WithArgs(file, std::move(path), std::optional<config::Value>(std::move(value)), writer).Then(std::move(callback));
}

void ConfigService::RemoveValue(const std::string& file, config::Path path, ConfigWriteCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::Write).WithArgs(file, std::move(path), std::optional<config::Value>(), ConfigWriter::kSettings).Then(std::move(callback));
}

#if !BUILDFLAG(IS_WIN)
void ConfigService::ReadEntries(const std::string& file,
                                const base::FilePath& notes_file,
                                ConfigEntriesKnown known,
                                scoped_refptr<ConfigEntriesCancel> cancel,
                                base::OnceCallback<void(ConfigEntriesRead)> callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::ReadEntries).WithArgs(file, notes_file, std::move(known), std::move(cancel)).Then(std::move(callback));
}

void ConfigService::NoteEntrySend(const std::string& file,
                                  const base::FilePath& notes_file,
                                  const std::optional<sync::EntryCheckpoint>& checkpoint,
                                  const std::optional<fs::Identity>& read_from,
                                  const std::optional<fs::Identity>& modes_from,
                                  sync::EntryNoteChange change,
                                  scoped_refptr<ConfigEntriesCancel> cancel,
                                  base::OnceCallback<void(ConfigEntryNotes)> callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::NoteEntrySend).WithArgs(file, notes_file, checkpoint, read_from, modes_from, std::move(change), std::move(cancel)).Then(std::move(callback));
}

void ConfigService::WriteEntries(const std::string& file,
                                 const base::FilePath& notes_file,
                                 ConfigEntriesRead read,
                                 std::vector<sync::EntryStep> steps,
                                 scoped_refptr<ConfigEntriesCancel> cancel,
                                 base::OnceCallback<void(ConfigEntriesWritten)> callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::WriteEntries).WithArgs(file, notes_file, std::move(read), std::move(steps), std::move(cancel)).Then(std::move(callback));
}

void ConfigService::ChangeEntryNotes(const base::FilePath& notes_file,
                                     const std::optional<sync::EntryCheckpoint>& checkpoint,
                                     base::OnceCallback<void(sync::EntryNotes*)> change,
                                     base::OnceCallback<void(ConfigEntryNotes)> callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::ChangeEntryNotes).WithArgs(notes_file, checkpoint, std::move(change)).Then(std::move(callback));
}
#endif

void ConfigService::WriteBoostValue(const std::string& id, config::Path path, config::Value value, const std::string& seen, ConfigWriteCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!boost_writes_.insert(id).second) {
    ConfigWriteResult busy;
    busy.status = config::WriteStatus::kFileChanged;
    busy.message = "That SuperBoost is still being switched";
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(std::move(callback), std::move(busy)));
    return;
  }
  worker_.AsyncCall(&Worker::WriteBoost)
      .WithArgs(id, std::move(path), std::move(value), seen)
      .Then(base::BindOnce(&ConfigService::BoostWritten, weak_factory_.GetWeakPtr(), id, std::move(callback)));
}

void ConfigService::WriteBoostZap(BoostZapChange change, BoostZapCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const std::string id = change.id;
  if (!boost_writes_.insert(id).second) {
    BoostZapResult busy;
    busy.write.status = config::WriteStatus::kFileChanged;
    busy.write.message = "That SuperBoost is still being written";
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(std::move(callback), std::move(busy)));
    return;
  }
  worker_.AsyncCall(&Worker::WriteBoostZap)
      .WithArgs(std::move(change))
      .Then(base::BindOnce(&ConfigService::BoostZapWritten, weak_factory_.GetWeakPtr(), id, std::move(callback)));
}

// static
void ConfigService::BoostZapWritten(base::WeakPtr<ConfigService> service, const std::string& id, BoostZapCallback callback, BoostZapResult result) {
  if (service) {
    service->boost_writes_.erase(id);
    service->superboost_subscribers_.Notify();
  }
  std::move(callback).Run(std::move(result));
}

// static
void ConfigService::BoostWritten(base::WeakPtr<ConfigService> service, const std::string& id, ConfigWriteCallback callback, ConfigWriteResult result) {
  if (service) {
    service->boost_writes_.erase(id);
    // Told here too, not only by the folder watch: Windows has none, and there the engines of other Profiles would not see the write. A refused write can mean that a
    // file is not what they read.
    service->superboost_subscribers_.Notify();
  }
  std::move(callback).Run(std::move(result));
}

void ConfigService::ChangeKeybindings(config::KeybindingsChange change, ConfigKeybindingsCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::ChangeKeybindings)
      .WithArgs(std::move(change), std::string(), /*plan_only=*/false)
      .Then(base::BindOnce(&ConfigService::OnKeybindingsChanged, weak_factory_.GetWeakPtr(), std::move(callback)));
}

void ConfigService::MoveShortcuts(config::KeybindingsChange change, ConfigKeybindingsCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::MoveShortcuts)
      .WithArgs(std::move(change))
      .Then(base::BindOnce(&ConfigService::OnKeybindingsChanged, weak_factory_.GetWeakPtr(), std::move(callback)));
}

// static
void ConfigService::RemoveLeftoversForTesting(const base::FilePath& folder) { RemoveLeftovers(folder); }

void ConfigService::OnKeybindingsChanged(ConfigKeybindingsCallback callback, config::KeybindingsSaved result) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  std::move(callback).Run(std::move(result));
}

void ConfigService::CopyExample(const std::string& file, ConfigExampleCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::CopyExample).WithArgs(file).Then(std::move(callback));
}

void ConfigService::ResetFile(const std::string& file, ConfigExampleCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  worker_.AsyncCall(&Worker::ResetFile).WithArgs(file).Then(std::move(callback));
}

void ConfigService::SaveTheme(config::SavedTheme theme, ConfigThemeCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // A name a listed theme has is refused here, against the list the pickers show (and again by the write, against the disk).
  if (const std::string name = config::TrimThemeName(theme.name); ThemeNameTaken(name)) {
    ConfigThemeResult taken;
    taken.message = ThemeNameTakenMessage(name);
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(FROM_HERE, base::BindOnce(std::move(callback), std::move(taken)));
    return;
  }
  worker_.AsyncCall(&Worker::SaveTheme)
      .WithArgs(std::move(theme))
      .Then(base::BindOnce(&ConfigService::OnThemeSaved, weak_factory_.GetWeakPtr(), std::move(callback)));
}

void ConfigService::ReadThemeNow(const std::string& id, scoped_refptr<base::RefCountedData<base::AtomicFlag>> stop, ConfigReadThemeCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // Nothing of the worker's is touched. CONTINUE_ON_SHUTDOWN: the read has only values of its own, and the shipped themes, which it keeps alive and nobody changes.
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::USER_VISIBLE, base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
      base::BindOnce(
          [](const base::FilePath& config_folder, const base::FilePath& omarchy_folder,
             const scoped_refptr<const base::RefCountedData<ShippedThemes>>& shipped, const std::string& theme,
             const scoped_refptr<base::RefCountedData<base::AtomicFlag>>& mark) {
            return ReadOneTheme(config_folder, omarchy_folder, shipped->data.files, theme,
                                [&mark](const base::FilePath&) { return !mark->data.IsSet(); });
          },
          options_.config_folder, options_.omarchy_folder, options_.shipped_themes, id, std::move(stop)),
      std::move(callback));
}

// The statuses first: whoever hears of the themes may ask what is wrong with one.
void ConfigService::ApplyThemes(LoadedThemes themes) {
  std::erase_if(options_.themes, [](const config::ThemeStatus& status) { return status.user || status.followed; });
  std::move(themes.statuses.begin(), themes.statuses.end(), std::back_inserter(options_.themes));
  // A new list (themes.h says how long the old ones stay). The same list again changes nothing.
  SetUserThemes(std::move(themes.themes));
}

void ConfigService::OnThemeSaved(ConfigThemeCallback callback, ThemeSaved saved) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (saved.result.ok) {
    ApplyThemes(std::move(saved.themes));
    subscribers_.Notify();
  }
  std::move(callback).Run(std::move(saved.result));
}

// static
int ConfigService::KeybindingsTextLooksForTesting() { return g_keys_text_looks.load(); }

// static
int ConfigService::ReloadsForTesting() { return g_reloads.load(); }

// static
void ConfigService::HoldBackWatchersForTesting(bool held) { g_hold_back_watchers = held; }

// static
bool ConfigService::AllWatchersHeardForTesting() { return g_unheard_watchers.load() == 0; }

// static
int ConfigService::UnwatchedReloadsForTesting() { return g_unwatched_reloads.load(); }

// static
int ConfigService::UnheardReloadsForTesting() { return g_unheard_reloads.load(); }

// static
void ConfigService::HoldBackLooksForTesting(bool held) { g_hold_back_looks = held; }

// static
void ConfigService::HoldBackLocalLookForTesting(bool held) { g_hold_back_local_look = held; }

// static
int ConfigService::LocalWatchesForTesting() { return g_local_watches.load(); }

// static
int ConfigService::LocalWatchRetriesForTesting() { return g_local_watch_retries.load(); }

// static
int ConfigService::LocalLookReloadsForTesting() { return g_local_look_reloads.load(); }

// static
int ConfigService::LocalLooksForTesting() { return g_local_looks.load(); }

// static
void ConfigService::FailLocalReadsForTesting(bool fail) { g_fail_local_reads = fail; }

// static
void ConfigService::FailLocalLookupsForTesting(bool fail) { g_fail_local_lookups = fail; }

// static
void ConfigService::HideChangeTimesForTesting(bool hidden) { g_hide_change_times = hidden; }

// static
void ConfigService::AfterNextReadsForTesting(base::OnceClosure hook) {
  base::AutoLock hold(AfterReadsLock());
  AfterReadsHook() = std::move(hook);
}

// static
int ConfigService::LocalWatchTriesForTesting() { return g_local_watch_tries.load(); }

// static
void ConfigService::FailLocalWatchForTesting(bool fail) { g_fail_local_watch = fail; }

// static
int ConfigService::LocalWatchEventsForTesting() { return g_local_watch_events.load(); }

// static
int ConfigService::ThemeWatchEventsForTesting() { return g_theme_watch_events.load(); }

// static
std::vector<config::MigrationResult> ConfigService::RunMigrations(const ConfigServiceOptions& options, std::map<std::string, std::pair<std::string, std::string>>* migrated_texts,
                                                                    std::string* migrated_folder) {
  Worker worker(options, base::DoNothing());
  std::vector<config::MigrationResult> results = worker.RunMigrations();
  if (migrated_texts && migrated_folder) *migrated_texts = worker.TakeMigratedTexts(migrated_folder);
  return results;
}

// static
void ConfigService::SetDefaultsFolderForTesting(const base::FilePath& folder) { DefaultsFolderOverride() = folder; }

void ConfigService::OnUpdates(UpdateBatch batch) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // First, so that whoever hears of the file's status below finds the text that goes with it.
  const bool keys_text_changed = batch.keys_text.has_value() && batch.keys_text->watch == keys_watch_;
  if (keys_text_changed) {
    keys_text_ = std::move(batch.keys_text->text);
    keys_lines_ = std::move(batch.keys_text->lines);
    keys_read_time_ = batch.keys_text->read;
    keys_older_in_use_ = batch.keys_text->older_in_use;
  }
  if (batch.only_keys_text) {
    if (keys_text_changed) keys_text_subscribers_.Notify();
    return;
  }
  loaded_ = true;
  folder_exists_ = batch.folder_exists;
  folder_linked_ = batch.folder_linked;
  folder_read_only_ = batch.folder_read_only;
  if (batch.hooks.has_value()) hooks_ = std::move(*batch.hooks);
  if (batch.themes.has_value()) ApplyThemes(std::move(*batch.themes));
  const bool mods_changed = batch.mods_changed;
  const bool superboosts_changed = batch.superboosts_changed;
  for (FileUpdate& update : batch.files) {
    // A local/ overlay is listed only while it is there, after its shared file, as `crescent config check` lists it.
    const std::string_view shared_name = SharedFileOf(update.name);
    if (!shared_name.empty() && update.status.state == config::FileState::kMissing) {
      std::erase_if(statuses_, [&update](const config::FileStatus& status) { return status.name == update.name; });
      merged_.erase(update.name);
      continue;
    }
    bool found = false;
    for (config::FileStatus& status : statuses_) {
      if (status.name == update.name) {
        status = update.status;
        found = true;
      }
    }
    if (!found) {
      auto at = statuses_.end();
      if (!shared_name.empty()) {
        at = std::ranges::find(statuses_, std::string(shared_name), &config::FileStatus::name);
        if (at != statuses_.end()) ++at;
      }
      statuses_.insert(at, update.status);
    }
    merged_[update.name] = update.merged;
    // Moved: the observers below read only the file's name, value and status.
    if (update.links.has_value()) links_ = std::move(update.links);
    if (update.commands.has_value()) commands_ = std::move(update.commands);
    if (update.keys.has_value()) keys_ = std::move(update.keys);
    if (update.menus.has_value()) {
      menus_ = std::move(update.menus);
      arrived_menu_nodes_ = std::move(update.arrived);
    }
    if (update.live.has_value()) live_folders_ = std::move(update.live);
    if (update.layout.has_value()) layout_ = std::move(update.layout);
    if (update.rules.has_value()) rules_ = std::move(update.rules);
    if (update.downloads.has_value()) downloads_ = std::move(update.downloads);
  }
  const bool modes_changed = batch.modes.has_value();
  if (modes_changed) {
    modes_ = std::move(batch.modes->modes);
    std::erase_if(statuses_, [](const config::FileStatus& status) {
      return status.name == config::kModesFolderName || status.name.starts_with(std::string(config::kModesFolderName) + "/");
    });
    std::move(batch.modes->statuses.begin(), batch.modes->statuses.end(), std::back_inserter(statuses_));
    // Only the mode that is gone is turned off: the person may have chosen another since the files were read.
    if (!batch.modes->turned_off.empty() && batch.modes->switch_serial == mode_switch_ && batch.modes->turned_off == active_mode_) {
      active_mode_.clear();
      if (options_.save_active_mode) options_.save_active_mode.Run(active_mode_);
    }
  }
  ApplyLayoutMode();
  for (ConfigObserver& observer : observers_) {
    for (const FileUpdate& update : batch.files) {
      observer.OnConfigFileChanged(update.name, update.merged, update.status);
    }
  }
  if (modes_changed) TellModeChanged();
  subscribers_.Notify();
  if (keys_text_changed) keys_text_subscribers_.Notify();
  if (mods_changed) mods_subscribers_.Notify();
  if (superboosts_changed) superboost_subscribers_.Notify();
  if (batch.pages_changed) pages_subscribers_.Notify();
  if (batch.themed_changed) themed_subscribers_.Notify();
}

// ---- Modes ----

const config::Mode* ConfigService::FindMode(std::string_view id) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const auto found = std::ranges::find(modes_, id, &config::Mode::id);
  return found == modes_.end() ? nullptr : &*found;
}

bool ConfigService::SetActiveMode(const std::string& id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // A saved mode whose file has not read is not on: asking for it says so.
  if (!id.empty() && !FindMode(id)) return false;
  if (id == active_mode_) return true;
  active_mode_ = id;
  if (options_.save_active_mode) options_.save_active_mode.Run(active_mode_);
  worker_.AsyncCall(&Worker::SetActiveMode).WithArgs(active_mode_, ++mode_switch_);
  ApplyLayoutMode();
  TellModeChanged();
  subscribers_.Notify();
  return true;
}

ConfigService::ModeSwitch ConfigService::SwitchMode(const std::string& id) {
  if (safe_mode_on()) return ModeSwitch::kSafeMode;
  if (SetActiveMode(id == config::kModeOff ? std::string() : id)) return ModeSwitch::kSwitched;
  const std::string file = config::ModeFileName(id);
  const bool there = std::ranges::any_of(statuses(), [&file](const config::FileStatus& status) {
    return status.name == file && status.state != config::FileState::kOk && status.state != config::FileState::kMissing;
  });
  return there ? ModeSwitch::kDoesNotRead : ModeSwitch::kMissing;
}

config::RulesResolved ConfigService::RulesWithMode(const config::RulesResolved& base) const {
  const config::Mode* mode = active_mode();
  return mode ? config::OverlayModeRules(base, *mode) : base;
}

void ConfigService::ApplyLayoutMode() {
  effective_layout_ = layout_;
  if (const config::Mode* mode = active_mode(); mode && layout_.has_value()) effective_layout_ = config::OverlayModeLayout(*layout_, *mode).layout;
}

void ConfigService::TellModeChanged() {
  for (ConfigObserver& observer : observers_) observer.OnModeChanged();
}

// static
std::optional<config::Mode> ConfigService::ReadModeOnce(const ConfigServiceOptions& options, const std::string& id) {
  Worker worker(options, base::DoNothing());
  return worker.ReadModeOnceForStartup(id);
}

void SaveActiveModePref(PrefService* local_state, const std::string& id) {
  if (!local_state || !local_state->FindPreference(kActiveModePref)) return;
  local_state->SetString(kActiveModePref, id);
  // Written now and not at the next periodic save, so that a mode that was switched off stays off after a crash. The write is not waited for.
  local_state->CommitPendingWrite();
}

// ---- The browser's one service ----

namespace {
std::unique_ptr<ConfigService>& BrowserService() {
  static base::NoDestructor<std::unique_ptr<ConfigService>> service;
  return *service;
}
}  // namespace

namespace {
// What names the config folder: the switch, the environment, and the person's home.
config::FolderInputs FolderInputsFromProcess() {
  config::FolderInputs inputs;
  inputs.os = CurrentOs();
  const base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  if (command_line->HasSwitch(kConfigDirSwitch)) inputs.switch_dir = command_line->GetSwitchValuePath(kConfigDirSwitch).AsUTF8Unsafe();
  std::unique_ptr<base::Environment> environment = base::Environment::Create();
  inputs.env_dir = environment->GetVar(kConfigDirEnvironment);  // set but empty stays set (and is refused)
#if BUILDFLAG(IS_WIN)
  // On Windows base reads a set but empty variable as not set; asked for the size alone, Windows still says it is there.
  if (!inputs.env_dir && ::GetEnvironmentVariableW(base::UTF8ToWide(kConfigDirEnvironment).c_str(), nullptr, 0) > 0) inputs.env_dir.emplace();
#endif
  inputs.xdg_config_home = environment->GetVar("XDG_CONFIG_HOME");
  inputs.home = environment->GetVar("HOME");
  inputs.appdata = environment->GetVar("APPDATA");
  return inputs;
}

#if !BUILDFLAG(IS_WIN)
// The config folder that the person's own browser uses, in a run that has a data folder of its own: that run keeps no history of it, by whatever name or link it comes there. Else empty.
base::FilePath PersonsFolderElsewhere() {
  if (!base::CommandLine::ForCurrentProcess()->HasSwitch("user-data-dir")) return base::FilePath();  // switches::kUserDataDir
  config::FolderInputs inputs = FolderInputsFromProcess();
  inputs.switch_dir.reset();
  inputs.env_dir.reset();
  const config::FolderResult own = config::ResolveConfigFolder(inputs);
  return own.ok ? base::FilePath::FromUTF8Unsafe(own.path) : base::FilePath();
}
#endif
}  // namespace

// static
config::FolderResult ConfigService::ResolveFolderFromProcess() { return config::ResolveConfigFolder(FolderInputsFromProcess()); }

// static
base::FilePath ConfigService::DefaultsFolderForApp() {
  if (!DefaultsFolderOverride().empty()) return DefaultsFolderOverride();
#if BUILDFLAG(IS_MAC)
  // Crescent Browser.app/Contents/Resources/defaults: replaced with the app on every update, never written by the browser.
  return base::apple::OuterBundlePath().Append(FILE_PATH_LITERAL("Contents")).Append(FILE_PATH_LITERAL("Resources")).Append(FILE_PATH_LITERAL("defaults"));
#else
  base::FilePath exe;
  if (!base::PathService::Get(base::DIR_EXE, &exe)) return base::FilePath();
  return exe.Append(FILE_PATH_LITERAL("defaults"));
#endif
}

// static
base::FilePath ConfigService::OmarchyFolderFromProcess() {
  config::OmarchyInputs inputs;
  inputs.os = CurrentOs();
  const base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  if (command_line->HasSwitch(kOmarchyStateDirSwitch)) {
    inputs.switch_dir = command_line->GetSwitchValuePath(kOmarchyStateDirSwitch).AsUTF8Unsafe();
  }
  std::unique_ptr<base::Environment> environment = base::Environment::Create();
  inputs.xdg_state_home = environment->GetVar("XDG_STATE_HOME");
  inputs.home = environment->GetVar("HOME");
  const config::FolderResult folder = config::ResolveOmarchyFolder(inputs);
  LOG_IF(WARNING, !folder.ok && inputs.switch_dir.has_value()) << "Crescent themes: Omarchy is not followed: " << folder.error;
  return folder.ok ? base::FilePath::FromUTF8Unsafe(folder.path) : base::FilePath();
}

// static
void ConfigService::StartBrowserService(const base::FilePath& user_data_dir) {
  std::unique_ptr<ConfigService>& service = BrowserService();
  if (service) return;
  ConfigServiceOptions options;
  const config::FolderResult folder = ResolveFolderFromProcess();
  BeginSafeMode(user_data_dir, folder.ok ? base::FilePath::FromUTF8Unsafe(folder.path) : base::FilePath(), folder.ok);
  const SafeModeSession& safe = SafeModeNow();
  // Before anything reads a setting or a theme: browser-wide settings are at their defaults for this run (Local State's own values are left as they are), and a
  // migration that needs the person's themes waits for a start that read them.
  FileSettings::Get().SetSafeModeDefaults(safe.on);
  SetUserThemesSkipped(safe.on);
  if (safe.on) {
    // The folder stays on disk and is not opened. Every file-backed feature then uses the shipped defaults, and no hook is run.
    options.folder_error = config::kSafeModeFolderError;
    options.revealed_folder = safe.revealed_folder;
    config::SafeModeStatus status;
    status.on = true;
    status.reason = safe.reason;
    status.skipped = safe.skipped;
    options.safe_mode = std::move(status);
    LOG(WARNING) << "Crescent config: safe mode (" << config::SafeModeReasonName(safe.reason) << "); the config folder is not being read";
  } else if (folder.ok) {
    options.config_folder = base::FilePath::FromUTF8Unsafe(folder.path);
  } else {
    options.folder_error = folder.error;
    LOG(WARNING) << "Crescent config: no config folder (" << folder.error << "); only the shipped defaults apply";
  }
  // Which mode was on, from Local State (this computer's). Safe mode has no mode, and leaves what is kept as it is.
  if (PrefService* local_state = FileSettings::Get().local_state(); !safe.on && local_state && local_state->FindPreference(kActiveModePref)) {
    options.active_mode = local_state->GetString(kActiveModePref);
  }
  options.save_active_mode = base::BindRepeating([](const std::string& id) {
    SaveActiveModePref(FileSettings::Get().local_state(), id);
  });
  options.defaults_folder = DefaultsFolderForApp();
  options.omarchy_folder = safe.on ? base::FilePath() : OmarchyFolderFromProcess();
  // The themes, read here, once and at once, before any window or Profile: every surface draws from these catalogs (crescent/themes.h). The shipped ones, then
  // the person's own from the config folder and Follow Omarchy, which the service reads again whenever they change.
  {
    options.shipped_themes = base::MakeRefCounted<base::RefCountedData<ShippedThemes>>(ReadShippedThemes(options.defaults_folder));
    const ShippedThemes& themes = options.shipped_themes->data;
    LoadedThemes own = LoadThemes(options.config_folder, options.omarchy_folder, themes.files, LoadedThemes(), /*wait_for_swap=*/false);
    SetThemeCatalog(themes.catalog);
    SetUserThemes(own.themes);
    options.user_themes = std::move(own.themes);
    options.themes = themes.statuses;
    for (const config::ThemeStatus& theme : options.themes) {
      LOG_IF(ERROR, !theme.error.empty()) << "Crescent themes: " << theme.id << ": " << theme.error;
    }
    for (config::ThemeStatus& theme : own.statuses) options.themes.push_back(std::move(theme));
  }
  if (!user_data_dir.empty()) {
    options.status_file = user_data_dir.AppendASCII(kConfigStatusFileName);
    options.shortcuts_move_file = user_data_dir.AppendASCII(kShortcutsMoveFileName);
#if !BUILDFLAG(IS_WIN)
    // Which menu entries came from another computer: known before the first load, so that none is listed as this computer's own for a moment.
    options.entry_notes_file = user_data_dir.AppendASCII(kEntryNotesFileName);
    if (const std::optional<sync::EntryCheckpoint> kept = ReadEntryCheckpoint(FileSettings::Get().local_state())) {
      options.entry_notes_id = kept->id;
      options.entry_notes_count = kept->count;
    }
#endif
  }
  // Where a linked config folder stops being looked for. Windows sets no HOME, and %APPDATA% is under the profile folder.
#if BUILDFLAG(IS_WIN)
  const auto home = base::Environment::Create()->GetVar("USERPROFILE");
#else
  const auto home = base::Environment::Create()->GetVar("HOME");
#endif
  if (home) options.home_folder = base::FilePath::FromUTF8Unsafe(*home);
  // Whether this run may change the person's files by itself (a new version's migrations, the settings.toml upgrade below): only the person's real browser, or
  // one given a config folder of its own. A test or a second data directory (--user-data-dir) with the default config folder never writes that folder.
  const bool folder_named = !safe.on && folder.ok && (folder.source == config::FolderSource::kSwitch || folder.source == config::FolderSource::kEnvironment);
  const bool may_change_files = !safe.on && LocalStateUpgradeAllowed(folder_named, base::CommandLine::ForCurrentProcess()->HasSwitch("user-data-dir"));  // switches::kUserDataDir
  options.may_save_themes = may_change_files;
  // Migrations come first, so that everything read below is the migrated text.
  if (may_change_files && !user_data_dir.empty()) options.migration_markers = user_data_dir.AppendASCII(kConfigMigrationMarkersName);
#if !BUILDFLAG(IS_WIN)
  if (may_change_files) options.history_data_folder = user_data_dir;
  options.persons_folder = PersonsFolderElsewhere();
  options.persons_folder_elsewhere = may_change_files && !options.persons_folder.empty() && ConfigHistory::SameFolder(options.config_folder, options.persons_folder);
#endif
  options.migrations = RunMigrations(options, &options.migrated_texts, &options.migrated_folder);
  // settings.toml is read here, once and at once, before any Profile's preferences are made: the first windows are then built from the values every Profile
  // shows from now on, and do not change when the service's own (off-thread) first load arrives. A file of at most 1 MiB; the UI thread may block in startup
  // (the same as Chromium's own reads of Local State).
  {
    Worker preload(options, base::DoNothing());
    FileSettings::Get().Preload(preload.ReadOnceForStartup(config::kSettingsFileName));
    // The mode that is on, so that its settings are there for the first windows too.
    if (!options.active_mode.empty()) FileSettings::Get().PreloadMode(ReadModeOnce(options, options.active_mode));
    // links.toml too: a link that launched the browser is routed by the file's rules before the service's own first load arrives.
    LinkFileRoutes::Get().Preload(preload.ReadLinksOnceForStartup());
  }
  service = std::make_unique<ConfigService>(std::move(options));
  // settings.toml becomes a layer above every Profile's own preferences (crescent/file_settings.h) before the service's first load.
  FileSettings::Get().Attach(service.get());
  LinkFileRoutes::Get().Attach(service.get());
  RulesFile::Get().Attach(service.get());
  CommandFileEntries::Get().Attach(service.get());
  MenuFileEntries::Get().Attach(service.get());
  LiveFolderFileEntries::Get().Attach(service.get());
  ScriptWidgets::Get().Attach(service.get());
  HookEvents::Get().Attach(service.get());
  ScriptRunner::Get().Attach(service.get());  // after the hooks' Attach, which stops the runner it finds
  service->Start();
  // post-update, once at the first start of a new version (never on a first install). Safe mode records nothing and runs nothing, so the next ordinary start still can.
  if (!safe.on) HookEvents::Get().BrowserStarted(BrowserVersion(), user_data_dir);
  // A browser-wide key in the file with no layer in Local State to carry it is a lost hunk of the patch: say so in the log.
  FileSettings::Get().CheckLocalStateLayer();
  // Once ever, after settings.toml has been read: the browser-wide settings the person had changed move into it (crescent/file_settings.h).
  if (may_change_files) {
    FileSettings::Get().StartLocalStateUpgrade(user_data_dir);
  } else if (safe.on) {
    LOG(INFO) << "Crescent config: safe mode is not upgrading settings.toml";
  } else {
    LOG(INFO) << "Crescent config: this run has its own --user-data-dir and the default config folder; settings.toml is not upgraded from it";
  }
}

// static
void ConfigService::StopBrowserService() {
  EndSafeModeRun();  // a clean quit sets the early-exit count back to 0
  ThemedService::StopBrowserService();  // it holds this service, and no pass is begun from here on
  FileSettings::Get().Detach(BrowserService().get());
  LinkFileRoutes::Get().Detach(BrowserService().get());
  RulesFile::Get().Detach(BrowserService().get());
  CommandFileEntries::Get().Detach(BrowserService().get());
  MenuFileEntries::Get().Detach(BrowserService().get());
  LiveFolderFileEntries::Get().Detach(BrowserService().get());
  ScriptWidgets::Get().Detach(BrowserService().get());
  HookEvents::Get().Detach(BrowserService().get());
  ScriptRunner::Get().Detach(BrowserService().get());
  BrowserService().reset();
  // The last step, and so the latest this file can do it: a program that ignored the TERM of the quit above, or that ended at it and left something behind, is killed
  // and reaped now, on this thread. The runner's own timer cannot do it, because a shutting browser runs no delayed task. (The patch calls this from
  // PostMainMessageLoopRun; the programs have had the time from the quit above to here, which is short.)
  ScriptRunner::Get().KillLeftovers();
}

// static
ConfigService* ConfigService::Get() { return BrowserService().get(); }

}  // namespace crescent
