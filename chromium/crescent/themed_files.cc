// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/themed_files.h"

#include <utility>

#include "base/files/file.h"
#include "base/files/file_util.h"
#include "build/build_config.h"
#include "crescent/read_regular_file.h"

#if BUILDFLAG(IS_POSIX)
#include <native/core/fs/publish.h>
#endif

#if BUILDFLAG(IS_WIN)
#include <windows.h>

#include "base/win/scoped_handle.h"
#include "crescent/user_file_save.h"
#endif

namespace crescent {

ThemedFileLook::ThemedFileLook() = default;
ThemedFileLook::ThemedFileLook(const ThemedFileLook&) = default;
ThemedFileLook::ThemedFileLook(ThemedFileLook&&) = default;
ThemedFileLook& ThemedFileLook::operator=(const ThemedFileLook&) = default;
ThemedFileLook& ThemedFileLook::operator=(ThemedFileLook&&) = default;
ThemedFileLook::~ThemedFileLook() = default;

ThemedWriteSpec::ThemedWriteSpec() = default;
ThemedWriteSpec::ThemedWriteSpec(const ThemedWriteSpec&) = default;
ThemedWriteSpec::ThemedWriteSpec(ThemedWriteSpec&&) = default;
ThemedWriteSpec& ThemedWriteSpec::operator=(const ThemedWriteSpec&) = default;
ThemedWriteSpec& ThemedWriteSpec::operator=(ThemedWriteSpec&&) = default;
ThemedWriteSpec::~ThemedWriteSpec() = default;

ThemedWriteOutcome::ThemedWriteOutcome() = default;
ThemedWriteOutcome::ThemedWriteOutcome(const ThemedWriteOutcome&) = default;
ThemedWriteOutcome::ThemedWriteOutcome(ThemedWriteOutcome&&) = default;
ThemedWriteOutcome& ThemedWriteOutcome::operator=(const ThemedWriteOutcome&) = default;
ThemedWriteOutcome& ThemedWriteOutcome::operator=(ThemedWriteOutcome&&) = default;
ThemedWriteOutcome::~ThemedWriteOutcome() = default;

ThemedFolder::ThemedFolder() = default;
ThemedFolder::ThemedFolder(ThemedFolder&&) = default;
ThemedFolder& ThemedFolder::operator=(ThemedFolder&&) = default;
ThemedFolder::~ThemedFolder() = default;

namespace {

#if BUILDFLAG(IS_POSIX)

constexpr char kBackupSuffix[] = ".crescent-bak";

ThemedOpenFailure FailureOf(fs::OpenResult result) {
  switch (result) {
    case fs::OpenResult::kOk: return ThemedOpenFailure::kNone;
    case fs::OpenResult::kMissing: return ThemedOpenFailure::kMissing;
    case fs::OpenResult::kLink: return ThemedOpenFailure::kLink;
    case fs::OpenResult::kNotFolder: return ThemedOpenFailure::kNotFolder;
    case fs::OpenResult::kDenied:
    case fs::OpenResult::kFailed: break;
  }
  return ThemedOpenFailure::kFailed;
}

#endif  // POSIX

#if BUILDFLAG(IS_WIN)

// A handle to a folder, opened without following a reparse point at the end and without sharing delete, so the folder cannot be renamed or removed while it is held.
// `reparse` is set when it is one (a link or a junction), and `folder` when it is a folder at all.
base::win::ScopedHandle OpenFolderHandle(const base::FilePath& path, bool* reparse, bool* folder, bool follow) {
  *reparse = false;
  *folder = false;
  base::win::ScopedHandle handle(::CreateFileW(path.value().c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                               FILE_FLAG_BACKUP_SEMANTICS | (follow ? 0 : FILE_FLAG_OPEN_REPARSE_POINT), nullptr));
  if (!handle.is_valid()) return handle;
  BY_HANDLE_FILE_INFORMATION info = {};
  if (!::GetFileInformationByHandle(handle.get(), &info)) return base::win::ScopedHandle();
  *reparse = !follow && (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
  *folder = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
  return handle;
}

// Where an open handle really is.
base::FilePath FinalPathOf(HANDLE handle) {
  std::wstring text(1024, L'\0');
  DWORD length = ::GetFinalPathNameByHandleW(handle, text.data(), static_cast<DWORD>(text.size()), VOLUME_NAME_DOS);
  if (length > text.size()) {
    text.assign(length, L'\0');
    length = ::GetFinalPathNameByHandleW(handle, text.data(), static_cast<DWORD>(text.size()), VOLUME_NAME_DOS);
  }
  if (length == 0 || length > text.size()) return base::FilePath();
  text.resize(length);
  return base::FilePath(text);
}

#endif  // WIN

}  // namespace

bool ThemedIdOf(const base::FilePath& path, ThemedFileId* id) {
  *id = ThemedFileId();
#if BUILDFLAG(IS_POSIX)
  fs::Identity identity;
  if (!fs::IdentityOf(path.value(), &identity)) return false;
  *id = {identity.device, identity.inode};
  return true;
#else
  base::win::ScopedHandle handle(::CreateFileW(path.value().c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                               FILE_FLAG_BACKUP_SEMANTICS, nullptr));
  BY_HANDLE_FILE_INFORMATION info = {};
  if (!handle.is_valid() || !::GetFileInformationByHandle(handle.get(), &info)) return false;
  *id = {info.dwVolumeSerialNumber, (static_cast<uint64_t>(info.nFileIndexHigh) << 32) | info.nFileIndexLow};
  return true;
#endif
}

bool ThemedLineageOf(const base::FilePath& path, std::vector<ThemedFileId>* chain) {
  chain->clear();
#if BUILDFLAG(IS_POSIX)
  ThemedOpenFailure failure = ThemedOpenFailure::kNone;
  const ThemedFolder folder = ThemedFolder::Open(path, &failure);
  return folder.ok() && folder.Lineage(chain);
#else
  base::FilePath here = path;
  for (int step = 0; step < 512; ++step) {
    ThemedFileId id;
    if (!ThemedIdOf(here, &id)) return false;
    chain->push_back(id);
    const base::FilePath parent = here.DirName();
    if (parent == here || parent.empty()) break;
    here = parent;
  }
  return true;
#endif
}

// static
ThemedFolder ThemedFolder::Open(const base::FilePath& path, ThemedOpenFailure* failure) {
  ThemedFolder folder;
  *failure = ThemedOpenFailure::kFailed;
#if BUILDFLAG(IS_POSIX)
  fs::OpenResult result = fs::OpenResult::kFailed;
  folder.folder_ = fs::Folder::Open(path.value(), &result, nullptr, /*follow_link=*/true);
  *failure = FailureOf(result);
  folder.ok_ = folder.folder_.ok();
  if (folder.ok_) folder.path_ = path;
#endif
  return folder;
}

// static
ThemedFolder ThemedFolder::OpenBelow(const base::FilePath& base, const std::vector<std::string>& components, bool create, ThemedOpenFailure* failure, size_t* failed_at) {
  ThemedFolder folder;
  *failed_at = 0;
#if BUILDFLAG(IS_POSIX)
  fs::OpenResult result = fs::OpenResult::kFailed;
  folder.folder_ = fs::Folder::OpenBelow(base.value(), components, create, &result, failed_at, 0700);
  *failure = FailureOf(result);
  folder.ok_ = folder.folder_.ok();
  if (folder.ok_) {
    folder.path_ = base;
    for (const std::string& component : components) folder.path_ = folder.path_.AppendUTF8(component);
  }
#else
  *failure = ThemedOpenFailure::kFailed;
  // `base` is the person's own folder and may be a junction (a dotfile manager's): it is opened as it is and its real place is taken from the handle. Each folder below it
  // is opened without following, and none may be a reparse point.
  bool reparse = false;
  bool is_folder = false;
  base::win::ScopedHandle handle = OpenFolderHandle(base, &reparse, &is_folder, /*follow=*/true);
  if (!handle.is_valid() || !is_folder) {
    *failure = handle.is_valid() ? ThemedOpenFailure::kNotFolder : ThemedOpenFailure::kMissing;
    return folder;
  }
  base::FilePath here = FinalPathOf(handle.get());
  if (here.empty()) return folder;
  for (size_t i = 0; i < components.size(); ++i) {
    here = here.AppendUTF8(components[i]);
    handle = OpenFolderHandle(here, &reparse, &is_folder, /*follow=*/false);
    if (!handle.is_valid() && create && ::CreateDirectoryW(here.value().c_str(), nullptr)) handle = OpenFolderHandle(here, &reparse, &is_folder, /*follow=*/false);
    *failed_at = i;
    if (!handle.is_valid()) {
      *failure = create ? ThemedOpenFailure::kFailed : ThemedOpenFailure::kMissing;
      return folder;
    }
    if (reparse) {
      *failure = ThemedOpenFailure::kLink;
      return folder;
    }
    if (!is_folder) {
      *failure = ThemedOpenFailure::kNotFolder;
      return folder;
    }
  }
  *failure = ThemedOpenFailure::kNone;
  *failed_at = 0;
  folder.handle_ = std::move(handle);
  folder.path_ = here;
  folder.ok_ = true;
#endif
  return folder;
}

bool ThemedFolder::Lineage(std::vector<ThemedFileId>* chain) const {
  chain->clear();
  if (!ok_) return false;
#if BUILDFLAG(IS_POSIX)
  std::vector<fs::Identity> found;
  if (!folder_.Lineage(&found)) return false;
  for (const fs::Identity& identity : found) chain->push_back({identity.device, identity.inode});
  return true;
#else
  return ThemedLineageOf(path_, chain);
#endif
}

ThemedFileLook ThemedFolder::Look(const std::string& name, size_t max_bytes) const {
  ThemedFileLook look;
#if BUILDFLAG(IS_POSIX)
  const fs::Existing found = fs::LookAtEntry(folder_, name, max_bytes);
  look.present = found.present;
  if (!found.present) return look;
  look.plain = found.why != fs::PublishWhy::kNotRegular && found.why != fs::PublishWhy::kUnknownType;
  look.unsafe = found.why == fs::PublishWhy::kOtherOwner || found.why == fs::PublishWhy::kSpecialBits;
  look.unknown = found.why == fs::PublishWhy::kUnknownType;
  look.readable = found.readable;
  look.too_large = found.too_large;
  look.bytes = found.bytes;
  look.id = {found.identity.device, found.identity.inode};
  return look;
#else
  // Windows looks only at Crescent's own outputs: a link or folder, or a file that is not a plain one, is refused; nothing more is asked of a file of the person's.
  const base::FilePath path = path_.AppendUTF8(name);
  const DWORD attributes = ::GetFileAttributesW(path.value().c_str());
  if (attributes == INVALID_FILE_ATTRIBUTES) {
    const DWORD why = ::GetLastError();
    if (why == ERROR_FILE_NOT_FOUND || why == ERROR_PATH_NOT_FOUND) return look;
    look.present = true;
    look.unknown = true;
    look.readable = false;
    return look;
  }
  look.present = true;
  if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
    look.plain = false;
    look.readable = false;
    return look;
  }
  const ReadOutcome outcome = ReadOwnRegularFile(path, max_bytes, &look.bytes);
  if (outcome == ReadOutcome::kAbsent) {
    look.present = false;
    return look;
  }
  look.plain = outcome != ReadOutcome::kNotRegular;
  look.too_large = outcome == ReadOutcome::kTooLarge;
  look.readable = outcome == ReadOutcome::kOk;
  ThemedIdOf(path, &look.id);
  return look;
#endif
}

#if BUILDFLAG(IS_POSIX)

ThemedWriteOutcome ThemedFolder::Write(const ThemedWriteSpec& spec) const {
  fs::PublishRequest request;
  request.name = spec.name;
  request.text = spec.text;
  request.new_mode = spec.new_mode;
  request.keep_mode = spec.keep_mode;
  request.expect_absent = spec.expect_absent;
  request.max_old_bytes = spec.max_old_bytes;
  request.exchange = !spec.own;
  request.back_up = spec.back_up;
  request.backup_name = spec.name + kBackupSuffix;
  if (!spec.expect_absent && spec.expects) {
    const base::RepeatingCallback<bool(const std::string&)> expects = spec.expects;
    request.expects = [expects](const std::string& bytes) { return expects.Run(bytes); };
  }
  const base::FilePath destination = path_.AppendUTF8(spec.name);
  if (spec.before_rename) {
    const base::RepeatingCallback<bool(const base::FilePath&)> hook = spec.before_rename;
    request.before_rename = [hook, destination](const std::string&) { return hook.Run(destination); };
  }
  if (spec.before_publish) {
    const base::RepeatingCallback<bool(const base::FilePath&)> hook = spec.before_publish;
    request.before_publish = [hook, destination](const std::string&) { return hook.Run(destination); };
  }
  const fs::PublishResult result = fs::PublishFile(folder_, request);
  ThemedWriteOutcome outcome;
  outcome.detail = result.detail;
  if (result.error != 0) outcome.detail += (outcome.detail.empty() ? "" : ": ") + fs::ErrnoText(result.error);
  outcome.backed_up = result.backed_up;
  if (result.cleanup_failed) outcome.leftover = result.leftover;
  outcome.second_name = result.second_name;
  switch (result.verdict) {
    case fs::PublishVerdict::kWritten: outcome.verdict = ThemedWriteVerdict::kWritten; break;
    case fs::PublishVerdict::kChanged: outcome.verdict = ThemedWriteVerdict::kChanged; break;
    case fs::PublishVerdict::kBackupExists: outcome.verdict = ThemedWriteVerdict::kBackupExists; break;
    case fs::PublishVerdict::kNoExchange: outcome.verdict = ThemedWriteVerdict::kNoExchange; break;
    case fs::PublishVerdict::kFailed: outcome.verdict = ThemedWriteVerdict::kFailed; break;
    case fs::PublishVerdict::kRefused:
      outcome.verdict = (result.why == fs::PublishWhy::kNotRegular) ? ThemedWriteVerdict::kLink : ThemedWriteVerdict::kUnsafe;
      break;
  }
  return outcome;
}

bool ThemedFolder::DropSecondName(const std::string& name, const std::string& second) const {
  return fs::DropSecondName(folder_, name, second);
}

#else  // Windows: Crescent's own outputs only

bool ThemedFolder::DropSecondName(const std::string& name, const std::string& second) const {
  return true;
}

ThemedWriteOutcome ThemedFolder::Write(const ThemedWriteSpec& spec) const {
  ThemedWriteOutcome outcome;
  const base::FilePath path = path_.AppendUTF8(spec.name);
  const ThemedFileLook look = Look(spec.name, spec.max_old_bytes);
  if (look.present && (!look.plain || look.unknown)) {
    outcome.verdict = look.unknown ? ThemedWriteVerdict::kUnsafe : ThemedWriteVerdict::kLink;
    return outcome;
  }
  if (look.present == spec.expect_absent) {
    outcome.verdict = ThemedWriteVerdict::kChanged;
    outcome.detail = look.present ? "a file appeared" : "the file is gone";
    return outcome;
  }
  if (spec.before_rename && !spec.before_rename.Run(path)) {
    outcome.detail = "stopped before the rename";
    return outcome;
  }
  if (!SaveToUserPath(path, spec.text, UserFileMode::kPrivate)) {
    outcome.detail = "the file could not be written; it is as it was";
    return outcome;
  }
  outcome.verdict = ThemedWriteVerdict::kWritten;
  return outcome;
}

#endif  // POSIX

}  // namespace crescent
