// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/private_folder.h"

#include "base/compiler_specific.h"
#include "base/files/file_util.h"
#include "build/build_config.h"

#if BUILDFLAG(IS_WIN)
#include <windows.h>

#include <algorithm>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#include "base/logging.h"
#include "base/win/access_control_list.h"
#include "base/win/access_token.h"
#include "base/win/scoped_handle.h"
#include "base/win/security_descriptor.h"
#include "base/win/sid.h"
#endif

namespace crescent {

#if BUILDFLAG(IS_WIN)
namespace {

// The three that may get in. An elevated process's new files are the Administrators group's, and they and the system can change anything here anyway.
struct Allowed {
  base::win::Sid user;
  base::win::Sid system = base::win::Sid::FromKnownSid(base::win::WellKnownSid::kLocalSystem);
  base::win::Sid administrators = base::win::Sid::FromKnownSid(base::win::WellKnownSid::kBuiltinAdministrators);

  bool Has(PSID sid) const { return user.Equal(sid) || system.Equal(sid) || administrators.Equal(sid); }
};

constexpr DWORD kInherited = OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE;
constexpr DWORD kLook = READ_CONTROL | FILE_READ_ATTRIBUTES;
constexpr DWORD kShareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

// A handle on what is at `path` itself: a junction, a symbolic link and every other reparse point is opened as what it is, never followed.
base::win::ScopedHandle Open(const base::FilePath& path, DWORD access, DWORD share) {
  return base::win::ScopedHandle(
      ::CreateFileW(path.value().c_str(), access, share, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
}

bool NothingAt(const base::FilePath& path) {
  if (::GetFileAttributesW(path.value().c_str()) != INVALID_FILE_ATTRIBUTES) return false;
  const DWORD error = ::GetLastError();
  return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

std::optional<DWORD> Attributes(HANDLE handle) {
  FILE_ATTRIBUTE_TAG_INFO info = {};
  if (!::GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &info, sizeof(info))) return std::nullopt;
  return info.FileAttributes;
}

std::optional<base::win::SecurityDescriptor> Security(HANDLE handle) {
  return base::win::SecurityDescriptor::FromHandle(handle, base::win::SecurityObjectType::kFile, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION);
}

bool OwnedByAllowed(HANDLE handle, const Allowed& allowed) {
  const std::optional<base::win::SecurityDescriptor> found = Security(handle);
  return found && found->owner() && allowed.Has(found->owner()->GetPSID());
}

enum class Found {
  kRefused,
  kPrivate,        // only the three get in
  kOpenFromAbove,  // somebody else gets in, only by what is passed down from above: closing the folder ends that
};

// Who may get into what is behind `handle`. Refused: a link, an owner who is not one of the three, no access list at all (which lets everyone in), or somebody
// else let in by an entry that closing the folder would leave.
Found Judge(HANDLE handle, const Allowed& allowed) {
  const std::optional<DWORD> attributes = Attributes(handle);
  if (!attributes || (*attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return Found::kRefused;
  std::optional<base::win::SecurityDescriptor> found = Security(handle);
  if (!found || !found->owner() || !allowed.Has(found->owner()->GetPSID())) return Found::kRefused;
  if (!found->dacl() || found->dacl()->is_null()) return Found::kRefused;
  Found result = Found::kPrivate;
  ACL* const list = found->dacl()->get();
  for (DWORD index = 0; index < list->AceCount; ++index) {
    void* entry = nullptr;
    if (!::GetAce(list, index, &entry)) return Found::kRefused;
    const ACE_HEADER* header = static_cast<ACE_HEADER*>(entry);
    if (header->AceType == ACCESS_DENIED_ACE_TYPE) continue;
    if (header->AceType != ACCESS_ALLOWED_ACE_TYPE) return Found::kRefused;
    if (allowed.Has(&static_cast<ACCESS_ALLOWED_ACE*>(entry)->SidStart)) continue;
    if (!(header->AceFlags & INHERITED_ACE) || found->dacl_protected()) return Found::kRefused;
    result = Found::kOpenFromAbove;
  }
  return result;
}

// Everything in `folder`, judged, without going through a link. Reads only.
Found Contents(const base::FilePath& folder, const Allowed& allowed) {
  Found all = Found::kPrivate;
  base::FileEnumerator inside(folder, /*recursive=*/true, base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES, base::FilePath::StringType(),
                              base::FileEnumerator::FolderSearchPolicy::MATCH_ONLY, base::FileEnumerator::ErrorPolicy::STOP_ENUMERATION);
  for (base::FilePath path = inside.Next(); !path.empty(); path = inside.Next()) {
    const base::win::ScopedHandle entry = Open(path, kLook, kShareAll);
    if (!entry.is_valid()) {
      if (NothingAt(path)) continue;  // (a file that went between the listing and the look, a database's journal, is no one's)
      return Found::kRefused;
    }
    const Found one = Judge(entry.get(), allowed);
    if (one == Found::kRefused) return Found::kRefused;
    if (one == Found::kOpenFromAbove) all = one;
  }
  return inside.GetError() == base::File::FILE_OK ? all : Found::kRefused;
}

// The folder's own list is the one given here: protected from above, only the three, and this person's entry in full and passed on to what is made in it.
bool IsClosed(HANDLE handle, const Allowed& allowed) {
  if (Judge(handle, allowed) != Found::kPrivate) return false;
  std::optional<base::win::SecurityDescriptor> found = Security(handle);
  if (!found || !found->dacl() || !found->dacl_protected()) return false;
  ACL* const list = found->dacl()->get();
  for (DWORD index = 0; index < list->AceCount; ++index) {
    void* entry = nullptr;
    if (!::GetAce(list, index, &entry)) return false;
    auto* ace = static_cast<ACCESS_ALLOWED_ACE*>(entry);
    if (ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE && (ace->Header.AceFlags & kInherited) == kInherited &&
        (ace->Mask & FILE_ALL_ACCESS) == FILE_ALL_ACCESS && allowed.user.Equal(&ace->SidStart)) {
      return true;
    }
  }
  return false;
}

// A link above the folder can lead it anywhere: one that somebody else owns is refused, at every level below the volume's root.
bool NoStrangersLinkAbove(const base::FilePath& folder, const Allowed& allowed) {
  for (base::FilePath above = folder.DirName(); above != above.DirName(); above = above.DirName()) {
    const DWORD attributes = ::GetFileAttributesW(above.value().c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
      if (NothingAt(above)) continue;  // (made below)
      return false;
    }
    if (!(attributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
    const base::win::ScopedHandle link = Open(above, kLook, kShareAll);
    if (!link.is_valid() || !OwnedByAllowed(link.get(), allowed)) return false;
  }
  return true;
}

// The access list a closed folder has: the three, in full, passed on to what is made in it, and nothing from above.
std::optional<base::win::SecurityDescriptor> ClosedList(const Allowed& allowed) {
  const base::win::ExplicitAccessEntry entries[] = {{allowed.user, FILE_ALL_ACCESS, kInherited},
                                                    {allowed.system, FILE_ALL_ACCESS, kInherited},
                                                    {allowed.administrators, FILE_ALL_ACCESS, kInherited}};
  base::win::SecurityDescriptor wanted;
  if (!wanted.SetDaclEntries(entries)) return std::nullopt;
  wanted.set_dacl_protected(true);
  return wanted;
}

// Makes `folder`, closed from the moment it exists. False, with the last error, when it is not made.
bool CreateClosed(const base::FilePath& folder, base::win::SecurityDescriptor& wanted) {
  SECURITY_DESCRIPTOR descriptor = wanted.ToAbsolute();
  SECURITY_ATTRIBUTES attributes = {sizeof(attributes), &descriptor, FALSE};
  return ::CreateDirectoryW(folder.value().c_str(), &attributes);
}

// ---- Replacing a folder that others could get into (private_folder.h) ----

constexpr wchar_t kCopySuffix[] = L".crescent-new";
constexpr wchar_t kAsideSuffix[] = L".crescent-old";

base::FilePath Beside(const base::FilePath& folder, const wchar_t* suffix) {
  return base::FilePath(folder.StripTrailingSeparators().value() + suffix);
}

bool (*g_crash_at)(ReplaceStep) = nullptr;
bool g_crashed = false;  // (the test's: from here on nothing is changed, not even to tidy)
bool Crashed(ReplaceStep step) {
  if (g_crash_at && g_crash_at(step)) g_crashed = true;
  return g_crashed;
}

// Removes a copy, or a folder that was replaced. Not through links. What cannot be removed is left for the next time.
void Discard(const base::FilePath& folder) {
  if (!g_crashed && !base::DeletePathRecursively(folder)) LOG(WARNING) << "Crescent: a folder that was replaced cannot be removed yet: " << folder;
}

// A real folder of this person's. Where others may write beside the folder, the two names are theirs to take, and what they put there is not moved or removed.
bool OursToHandle(const base::FilePath& folder, const Allowed& allowed) {
  const base::win::ScopedHandle handle = Open(folder, kLook, kShareAll);
  if (!handle.is_valid()) return false;
  const std::optional<DWORD> kind = Attributes(handle.get());
  return kind && (*kind & FILE_ATTRIBUTE_DIRECTORY) && !(*kind & FILE_ATTRIBUTE_REPARSE_POINT) && OwnedByAllowed(handle.get(), allowed);
}

bool ClosedWithAll(const base::FilePath& folder, const Allowed& allowed) {
  const base::win::ScopedHandle handle = Open(folder, kLook, kShareAll);
  return handle.is_valid() && IsClosed(handle.get(), allowed) && Contents(folder, allowed) == Found::kPrivate;
}

// The file behind `source` as a new file, on the disk and read back.
bool CopyFileContents(base::win::ScopedHandle source, const base::FilePath& to) {
  base::File from(std::move(source));
  base::File copy(to, base::File::FLAG_CREATE | base::File::FLAG_READ | base::File::FLAG_WRITE);
  if (!from.IsValid() || !copy.IsValid()) return false;
  std::vector<uint8_t> data(1 << 16), back(1 << 16);
  int64_t size = 0;
  for (;;) {
    const std::optional<size_t> read = from.Read(size, data);
    if (!read) return false;
    if (*read == 0) break;
    if (!copy.WriteAndCheck(size, base::span(data).first(*read))) return false;
    size += *read;
  }
  if (!copy.Flush() || copy.GetLength() != size) return false;
  for (int64_t at = 0; at < size;) {
    const std::optional<size_t> read = from.Read(at, data);
    if (!read || *read == 0 || !copy.ReadAndCheck(at, base::span(back).first(*read)) || !std::ranges::equal(base::span(data).first(*read), base::span(back).first(*read))) {
      return false;
    }
    at += *read;
  }
  return true;
}

// Copies what is in `from` into `to` (empty and closed, so everything made there is too). Each file and folder is judged through the handle it is read by, and
// while that handle is open nobody can write to it or take its place; one that somebody holds open to write is not copied.
bool CopyInto(const base::FilePath& from, const base::FilePath& to, const Allowed& allowed) {
  base::FileEnumerator inside(from, /*recursive=*/false, base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES, base::FilePath::StringType(),
                              base::FileEnumerator::FolderSearchPolicy::MATCH_ONLY, base::FileEnumerator::ErrorPolicy::STOP_ENUMERATION);
  for (base::FilePath path = inside.Next(); !path.empty(); path = inside.Next()) {
    base::win::ScopedHandle source = Open(path, GENERIC_READ, FILE_SHARE_READ);
    if (!source.is_valid() || Judge(source.get(), allowed) == Found::kRefused) return false;
    const std::optional<DWORD> kind = Attributes(source.get());
    if (!kind) return false;
    const base::FilePath copy = to.Append(path.BaseName());
    if (*kind & FILE_ATTRIBUTE_DIRECTORY) {
      if (!::CreateDirectoryW(copy.value().c_str(), nullptr) || !CopyInto(path, copy, allowed)) return false;
    } else if (!CopyFileContents(std::move(source), copy)) {
      return false;
    }
    if (Crashed(ReplaceStep::kCopying)) return false;
  }
  return inside.GetError() == base::File::FILE_OK;
}

// Gives what `handle` is on the name `to`, which nothing may have. NTFS refuses while anything inside a folder is open.
bool Rename(HANDLE handle, const base::FilePath& to) {
  const std::wstring& name = to.value();
  std::vector<uint8_t> buffer(sizeof(FILE_RENAME_INFO) + name.size() * sizeof(wchar_t));
  // SAFETY: the buffer holds the structure and the whole name after it.
  auto* info = UNSAFE_BUFFERS(reinterpret_cast<FILE_RENAME_INFO*>(buffer.data()));
  info->ReplaceIfExists = FALSE;
  info->RootDirectory = nullptr;
  info->FileNameLength = static_cast<DWORD>(name.size() * sizeof(wchar_t));
  name.copy(info->FileName, name.size());
  return ::SetFileInformationByHandle(handle, FileRenameInfo, info, static_cast<DWORD>(buffer.size()));
}

// Puts a copy of `folder`, made closed, in its place. Every step leaves the folder, or a whole copy beside the folder moved aside (Recover).
bool Replace(const base::FilePath& folder, const Allowed& allowed, base::win::SecurityDescriptor& wanted) {
  const base::FilePath copy = Beside(folder, kCopySuffix), aside = Beside(folder, kAsideSuffix);
  if (!NothingAt(copy) || !NothingAt(aside)) return false;  // (one that could not be removed)
  // Held, sharing no deletion, so that what is copied, moved aside and replaced is one folder.
  base::win::ScopedHandle old = Open(folder, DELETE | FILE_LIST_DIRECTORY | READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE);
  if (!old.is_valid() || !OwnedByAllowed(old.get(), allowed)) return false;
  if (!CreateClosed(copy, wanted)) return false;
  if (!CopyInto(folder, copy, allowed) || !ClosedWithAll(copy, allowed) || Crashed(ReplaceStep::kCopied)) {
    Discard(copy);
    return false;
  }
  if (!Rename(old.get(), aside)) {
    Discard(copy);
    return false;
  }
  if (Crashed(ReplaceStep::kOldAside)) return false;
  if (!::MoveFileExW(copy.value().c_str(), folder.value().c_str(), 0)) {
    if (Rename(old.get(), folder)) Discard(copy);  // (else both stay beside the name, and the next call puts the copy there)
    return false;
  }
  old.Close();
  if (Crashed(ReplaceStep::kNewInPlace)) return false;
  Discard(aside);
  return true;
}

// Finishes or drops a replacement that was cut short. False: what is there cannot be told apart safely, and nothing was touched.
bool Recover(const base::FilePath& folder, const Allowed& allowed) {
  const base::FilePath copy = Beside(folder, kCopySuffix), aside = Beside(folder, kAsideSuffix);
  const bool has_copy = !NothingAt(copy), has_aside = !NothingAt(aside);
  if (!has_copy && !has_aside) return true;
  if ((has_copy && !OursToHandle(copy, allowed)) || (has_aside && !OursToHandle(aside, allowed))) return false;
  if (!NothingAt(folder)) {
    if (!(has_copy && has_aside)) {
      // The folder is the library. Beside it is a copy that was not finished, or what the copy replaced.
      Discard(has_copy ? copy : aside);
      return true;
    }
    // Not a state a replacement leaves: something made the folder while it was away. An empty one is in nobody's way; anything else is for a person to sort out.
    if (!::RemoveDirectoryW(folder.value().c_str())) return false;
  }
  // The folder is away. With both beside it, the copy was finished and read back (only then is the folder moved aside): it takes the name.
  if (has_copy && has_aside) {
    if (!ClosedWithAll(copy, allowed) || !::MoveFileExW(copy.value().c_str(), folder.value().c_str(), 0)) return false;
    Discard(aside);
    return true;
  }
  // Only the replaced one: the folder was moved or removed since, on purpose. Only a copy: no replacement leaves that, and it may be all there is.
  return !has_copy;
}

bool MakePrivate(const base::FilePath& folder) {
  g_crashed = false;
  const std::optional<base::win::AccessToken> token = base::win::AccessToken::FromCurrentProcess();
  if (!token) return false;
  const Allowed allowed{.user = token->User()};
  std::optional<base::win::SecurityDescriptor> wanted = ClosedList(allowed);
  if (!wanted) return false;

  // A parent that others may change (a second drive's folders) is allowed: whoever may can put another folder under this name between two uses, the limit macOS
  // has with 0700 too. A link of theirs above is not allowed.
  if (!NoStrangersLinkAbove(folder, allowed) || !base::CreateDirectory(folder.DirName())) return false;
  // Before anything is made under the folder's name.
  if (!Recover(folder, allowed)) return false;
  // A new folder is closed from the moment it exists.
  if (!CreateClosed(folder, *wanted) && ::GetLastError() != ERROR_ALREADY_EXISTS) return false;

  // One handle on the folder itself for all that is read and set on it. While it is open (it lists, and does not share deletion) no other can take its place.
  base::win::ScopedHandle handle =
      Open(folder, FILE_LIST_DIRECTORY | READ_CONTROL | WRITE_DAC | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE);
  if (!handle.is_valid()) return false;
  const std::optional<DWORD> kind = Attributes(handle.get());
  if (!kind || !(*kind & FILE_ATTRIBUTE_DIRECTORY) || (*kind & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
  // A disk that keeps no access lists (FAT) takes one and forgets it.
  DWORD volume = 0;
  if (!::GetVolumeInformationByHandleW(handle.get(), nullptr, 0, nullptr, nullptr, &volume, nullptr, 0) || !(volume & FILE_PERSISTENT_ACLS)) return false;
  // Only this person's (or the system's) is touched.
  if (!OwnedByAllowed(handle.get(), allowed)) return false;

  // Everything in it is looked at before any access list is changed: a folder that will be refused is left as it was found.
  const Found inside = Contents(folder, allowed);
  if (inside == Found::kRefused) return false;
  if (inside == Found::kPrivate && IsClosed(handle.get(), allowed)) return true;
  // Somebody else can get in now, so may hold something open already.
  if (inside != Found::kPrivate || Judge(handle.get(), allowed) != Found::kPrivate) {
    handle.Close();
    return Replace(folder, allowed, *wanted) && ClosedWithAll(folder, allowed);
  }
  // Only the three get in, by what comes from above: the folder gets the list as its own. Windows passes it on to what is in the folder and inherits from it.
  if (!wanted->WriteToHandle(handle.get(), base::win::SecurityObjectType::kFile, DACL_SECURITY_INFORMATION)) return false;
  // Read back, because setting can succeed where nothing is kept.
  return IsClosed(handle.get(), allowed) && Contents(folder, allowed) == Found::kPrivate;
}

}  // namespace

bool MakePrivateFile(const base::FilePath& file) {
  const std::optional<base::win::AccessToken> token = base::win::AccessToken::FromCurrentProcess();
  if (!token) return false;
  const base::win::ExplicitAccessEntry entries[] = {{token->User(), FILE_ALL_ACCESS, 0}};
  base::win::SecurityDescriptor only;
  if (!only.SetDaclEntries(entries)) return false;
  only.set_dacl_protected(true);
  return only.WriteToFile(file, DACL_SECURITY_INFORMATION);
}

void CrashPrivateFolderForTesting(bool (*at)(ReplaceStep)) {
  g_crash_at = at;
}

void RecoverPrivateFolders(const base::FilePath& parent) {
  g_crashed = false;
  const std::optional<base::win::AccessToken> token = base::win::AccessToken::FromCurrentProcess();
  if (!token || parent.empty()) return;
  const Allowed allowed{.user = token->User()};
  std::set<base::FilePath> folders;
  for (const std::wstring_view suffix : {std::wstring_view(kCopySuffix), std::wstring_view(kAsideSuffix)}) {
    base::FileEnumerator found(parent, /*recursive=*/false, base::FileEnumerator::DIRECTORIES, L"*" + std::wstring(suffix));
    for (base::FilePath path = found.Next(); !path.empty(); path = found.Next()) folders.insert(base::FilePath(path.value().substr(0, path.value().size() - suffix.size())));
  }
  for (const base::FilePath& folder : folders) {
    if (!Recover(folder, allowed)) LOG(WARNING) << "Crescent: a folder that was being replaced is left as it is, for a person to look at: " << folder;
  }
}

bool MakePrivateFolder(const base::FilePath& folder, bool mode_required) {
  if (MakePrivate(folder)) return true;
  LOG(WARNING) << "Crescent: a folder cannot be made private, so nothing is written there: " << folder;
  return false;
}

#else

bool MakePrivateFolder(const base::FilePath& folder, bool mode_required) {
  if (!base::CreateDirectory(folder)) return false;
  return base::SetPosixFilePermissions(folder, base::FILE_PERMISSION_USER_MASK) || !mode_required;
}

#endif

}  // namespace crescent
