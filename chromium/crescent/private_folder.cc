// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/private_folder.h"

#include "base/files/file_util.h"
#include "build/build_config.h"

#if BUILDFLAG(IS_WIN)
#include <windows.h>

#include <optional>
#include <utility>

#include "base/files/file_enumerator.h"
#include "base/logging.h"
#include "base/win/access_control_list.h"
#include "base/win/access_token.h"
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

enum class Entry { kNothing, kPlain, kRefused };

// What is at `path`, the link itself and not what it leads to. A junction, a symbolic link and every other reparse point is refused: it can be a name for
// something elsewhere. So is what cannot be looked at.
Entry Look(const base::FilePath& path) {
  const DWORD attributes = ::GetFileAttributesW(path.value().c_str());
  if (attributes == INVALID_FILE_ATTRIBUTES) {
    const DWORD error = ::GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? Entry::kNothing : Entry::kRefused;
  }
  return (attributes & FILE_ATTRIBUTE_REPARSE_POINT) ? Entry::kRefused : Entry::kPlain;
}

bool OwnedByAllowed(const base::FilePath& path, const Allowed& allowed) {
  const std::optional<base::win::SecurityDescriptor> found = base::win::SecurityDescriptor::FromFile(path, OWNER_SECURITY_INFORMATION);
  return found && found->owner() && allowed.Has(found->owner()->GetPSID());
}

// Its owner and every entry that lets someone in are among the three. No access list at all (a disk that keeps none) lets everyone in.
bool LetsInOnlyAllowed(const base::FilePath& path, const Allowed& allowed, bool must_be_protected) {
  std::optional<base::win::SecurityDescriptor> found =
      base::win::SecurityDescriptor::FromFile(path, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION);
  if (!found || !found->owner() || !allowed.Has(found->owner()->GetPSID())) return false;
  if (!found->dacl() || found->dacl()->is_null() || (must_be_protected && !found->dacl_protected())) return false;
  ACL* const list = found->dacl()->get();
  for (DWORD index = 0; index < list->AceCount; ++index) {
    void* entry = nullptr;
    if (!::GetAce(list, index, &entry)) return false;
    const BYTE type = static_cast<ACE_HEADER*>(entry)->AceType;
    if (type == ACCESS_DENIED_ACE_TYPE) continue;
    if (type != ACCESS_ALLOWED_ACE_TYPE || !allowed.Has(&static_cast<ACCESS_ALLOWED_ACE*>(entry)->SidStart)) return false;
  }
  return true;
}

bool MakePrivate(const base::FilePath& folder) {
  const std::optional<base::win::AccessToken> token = base::win::AccessToken::FromCurrentProcess();
  if (!token) return false;
  const Allowed allowed{.user = token->User()};

  constexpr DWORD kInherited = OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE;
  const base::win::ExplicitAccessEntry entries[] = {{allowed.user, FILE_ALL_ACCESS, kInherited},
                                                    {allowed.system, FILE_ALL_ACCESS, kInherited},
                                                    {allowed.administrators, FILE_ALL_ACCESS, kInherited}};
  base::win::SecurityDescriptor wanted;
  if (!wanted.SetDaclEntries(entries)) return false;
  wanted.set_dacl_protected(true);

  if (!base::CreateDirectory(folder.DirName())) return false;
  // A new folder is closed from the moment it exists.
  SECURITY_DESCRIPTOR descriptor = wanted.ToAbsolute();
  SECURITY_ATTRIBUTES attributes = {sizeof(attributes), &descriptor, FALSE};
  if (!::CreateDirectoryW(folder.value().c_str(), &attributes)) {
    if (::GetLastError() != ERROR_ALREADY_EXISTS) return false;
    // One that was there: only this person's (or the system's) is touched.
    if (!base::DirectoryExists(folder) || Look(folder) != Entry::kPlain || !OwnedByAllowed(folder, allowed)) return false;
    // Windows passes the new list on to what is in the folder and inherits from it.
    if (!wanted.WriteToFile(folder, DACL_SECURITY_INFORMATION)) return false;
  }

  // Read back, because setting can succeed where nothing is kept, and what was there before may have rights or an owner of its own.
  if (Look(folder) != Entry::kPlain || !LetsInOnlyAllowed(folder, allowed, /*must_be_protected=*/true)) return false;
  base::FileEnumerator inside(folder, /*recursive=*/true, base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES, base::FilePath::StringType(),
                              base::FileEnumerator::FolderSearchPolicy::MATCH_ONLY, base::FileEnumerator::ErrorPolicy::STOP_ENUMERATION);
  for (base::FilePath path = inside.Next(); !path.empty(); path = inside.Next()) {
    const Entry entry = Look(path);
    if (entry == Entry::kRefused) return false;
    // (a file that went between the listing and the look, a database's journal, is no one's)
    if (entry == Entry::kPlain && !LetsInOnlyAllowed(path, allowed, /*must_be_protected=*/false) && Look(path) != Entry::kNothing) return false;
  }
  return inside.GetError() == base::File::FILE_OK;
}

}  // namespace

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
