// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/private_folder.h"

#include "base/files/file_util.h"
#include "build/build_config.h"

#if BUILDFLAG(IS_WIN)
#include <windows.h>

#include <optional>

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

bool MakePrivate(const base::FilePath& folder) {
  const std::optional<base::win::AccessToken> token = base::win::AccessToken::FromCurrentProcess();
  if (!token) return false;
  const Allowed allowed{.user = token->User()};

  const base::win::ExplicitAccessEntry entries[] = {{allowed.user, FILE_ALL_ACCESS, kInherited},
                                                    {allowed.system, FILE_ALL_ACCESS, kInherited},
                                                    {allowed.administrators, FILE_ALL_ACCESS, kInherited}};
  base::win::SecurityDescriptor wanted;
  if (!wanted.SetDaclEntries(entries)) return false;
  wanted.set_dacl_protected(true);

  // A parent that others may change (a second drive's folders) is allowed: whoever may can put another folder under this name between two uses, the limit macOS
  // has with 0700 too. A link of theirs above is not allowed.
  if (!NoStrangersLinkAbove(folder, allowed) || !base::CreateDirectory(folder.DirName())) return false;
  // A new folder is closed from the moment it exists.
  SECURITY_DESCRIPTOR descriptor = wanted.ToAbsolute();
  SECURITY_ATTRIBUTES attributes = {sizeof(attributes), &descriptor, FALSE};
  if (!::CreateDirectoryW(folder.value().c_str(), &attributes) && ::GetLastError() != ERROR_ALREADY_EXISTS) return false;

  // One handle on the folder itself for all that is read and set on it. While it is open (it lists, and does not share deletion) no other can take its place.
  const base::win::ScopedHandle handle =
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
  // Windows passes the new list on to what is in the folder and inherits from it.
  if (!wanted.WriteToHandle(handle.get(), base::win::SecurityObjectType::kFile, DACL_SECURITY_INFORMATION)) return false;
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
