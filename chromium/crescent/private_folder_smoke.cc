// Copyright 2026 Crescent Authors. MIT License.
// MakePrivateFolder on Windows (private_folder.h), under a folder that every signed-in user may change, as a second drive is: what is made and what was there
// is read back from the file system and lets in this user, SYSTEM and the Administrators only; a link, a file and anything that somebody else was given are
// refused, and a folder that is refused keeps the access lists it had. Synthetic files in a temporary folder, and nothing outside it is ever handed to the
// function. Something another account OWNS can only be made with the right to restore files (an elevated run): without it those cases are left out, and said.
#include <windows.h>

#include <aclapi.h>

#include <sddl.h>

#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/files/scoped_temp_dir.h"
#include "base/win/access_control_list.h"
#include "base/win/access_token.h"
#include "base/win/scoped_handle.h"
#include "base/win/security_descriptor.h"
#include "base/win/security_util.h"
#include "base/win/sid.h"
#include "crescent/private_folder.h"

namespace {

int checks = 0;

#define CHECK_TEST(condition)                                                                                                    \
  do {                                                                                                                           \
    ++checks;                                                                                                                    \
    if (!(condition)) {                                                                                                          \
      std::fprintf(stderr, "Failed at line %d: %s (last error %lu)\n", __LINE__, #condition, ::GetLastError()); \
      std::exit(1);                                                                                                              \
    }                                                                                                                            \
  } while (false)

using base::win::Sid;
using base::win::WellKnownSid;

constexpr DWORD kInherited = OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE;

// Every signed-in user may change `folder` and what is made in it.
bool OpenToAll(const base::FilePath& path) {
  std::vector<Sid> sids;
  sids.push_back(Sid::FromKnownSid(WellKnownSid::kAuthenticatedUser));
  return base::win::GrantAccessToPath(path, sids, FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_GENERIC_EXECUTE | DELETE, kInherited);
}

// Whether somebody who is neither this user, SYSTEM nor an Administrator has any right to `path`. Nothing to read counts as open.
bool OthersGetIn(const base::FilePath& path) {
  auto found = base::win::SecurityDescriptor::FromFile(path, DACL_SECURITY_INFORMATION);
  const auto token = base::win::AccessToken::FromCurrentProcess();
  if (!found || !token || !found->dacl() || found->dacl()->is_null()) return true;
  const Sid user = token->User();
  const Sid system = Sid::FromKnownSid(WellKnownSid::kLocalSystem);
  const Sid administrators = Sid::FromKnownSid(WellKnownSid::kBuiltinAdministrators);
  ACL* const list = found->dacl()->get();
  for (DWORD index = 0; index < list->AceCount; ++index) {
    void* entry = nullptr;
    if (!::GetAce(list, index, &entry)) return true;
    if (static_cast<ACE_HEADER*>(entry)->AceType != ACCESS_ALLOWED_ACE_TYPE) return true;
    const PSID sid = &static_cast<ACCESS_ALLOWED_ACE*>(entry)->SidStart;
    if (!user.Equal(sid) && !system.Equal(sid) && !administrators.Equal(sid)) return true;
  }
  return false;
}

bool Protected(const base::FilePath& path) {
  const auto found = base::win::SecurityDescriptor::FromFile(path, DACL_SECURITY_INFORMATION);
  return found && found->dacl_protected();
}

// A junction: what a person without any special right can make, and whose target can be anywhere.
bool Junction(const base::FilePath& link, const base::FilePath& target) {
  const std::wstring command = L"cmd.exe /d /c mklink /J \"" + link.value() + L"\" \"" + target.value() + L"\" >nul";
  std::wstring line = command;
  STARTUPINFOW startup = {sizeof(startup)};
  PROCESS_INFORMATION process = {};
  if (!::CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) return false;
  ::WaitForSingleObject(process.hProcess, 30000);
  DWORD code = 1;
  ::GetExitCodeProcess(process.hProcess, &code);
  ::CloseHandle(process.hThread);
  ::CloseHandle(process.hProcess);
  return code == 0;
}

// The access list of everything at and under `folder`, as text: what a refusal must leave as it was.
std::map<base::FilePath, std::wstring> Lists(const base::FilePath& folder) {
  std::map<base::FilePath, std::wstring> lists;
  const auto add = [&](const base::FilePath& path) {
    const auto found = base::win::SecurityDescriptor::FromFile(path, DACL_SECURITY_INFORMATION);
    CHECK_TEST(found);
    const auto text = found->ToSddl(DACL_SECURITY_INFORMATION);
    CHECK_TEST(text);
    lists[path] = *text;
  };
  add(folder);
  base::FileEnumerator inside(folder, /*recursive=*/true, base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES);
  for (base::FilePath path = inside.Next(); !path.empty(); path = inside.Next()) add(path);
  return lists;
}

// Hands `path` itself (a link, not what it leads to) to an account that is nobody here. False without the right to restore files.
bool GiveToAStranger(const base::FilePath& path) {
  HANDLE raw = nullptr;
  if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &raw)) return false;
  const base::win::ScopedHandle token(raw);
  TOKEN_PRIVILEGES wanted = {1, {{{0, 0}, SE_PRIVILEGE_ENABLED}}};
  if (!::LookupPrivilegeValueW(nullptr, SE_RESTORE_NAME, &wanted.Privileges[0].Luid) ||
      !::AdjustTokenPrivileges(token.get(), FALSE, &wanted, 0, nullptr, nullptr) || ::GetLastError() != ERROR_SUCCESS) {
    return false;
  }
  const base::win::ScopedHandle handle(::CreateFileW(path.value().c_str(), WRITE_OWNER, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                                     OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
  const std::optional<Sid> stranger = Sid::FromSddlString(L"S-1-5-21-1111111111-2222222222-3333333333-1001");
  return handle.is_valid() && stranger &&
         ::SetSecurityInfo(handle.get(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, stranger->GetPSID(), nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

void NewFolder(const base::FilePath& drive) {
  const base::FilePath plain = drive.AppendASCII("plain");
  CHECK_TEST(base::CreateDirectory(plain));
  CHECK_TEST(OthersGetIn(plain));  // the premise: an ordinary folder here is everyone's

  const base::FilePath folder = drive.AppendASCII("above").AppendASCII("kept");
  CHECK_TEST(crescent::MakePrivateFolder(folder));
  CHECK_TEST(Protected(folder) && !OthersGetIn(folder));
  const base::FilePath file = folder.AppendASCII("replica.sqlite");
  CHECK_TEST(base::WriteFile(file, "key") && !OthersGetIn(file));
  const base::FilePath whole = folder.AppendASCII("account");
  CHECK_TEST(base::ImportantFileWriter::WriteFileAtomically(whole, "id") && !OthersGetIn(whole));
  const base::FilePath below = folder.AppendASCII("blobs");
  CHECK_TEST(base::CreateDirectory(below) && !OthersGetIn(below));
  CHECK_TEST(base::WriteFile(below.AppendASCII("blob"), "x") && !OthersGetIn(below.AppendASCII("blob")));
  // Twice is once, also while a file in it is open with no sharing at all, as a database holds its file.
  base::File held(file, base::File::FLAG_OPEN | base::File::FLAG_READ | base::File::FLAG_WRITE | base::File::FLAG_WIN_EXCLUSIVE_READ |
                            base::File::FLAG_WIN_EXCLUSIVE_WRITE);
  CHECK_TEST(held.IsValid());
  CHECK_TEST(crescent::MakePrivateFolder(folder));
  // A file that is moved within keeps the list it has, which is the folder's.
  const base::FilePath moved = folder.AppendASCII("moved");
  CHECK_TEST(base::Move(whole, moved) && !OthersGetIn(moved) && crescent::MakePrivateFolder(folder));
}

void FolderThatWasThere(const base::FilePath& drive) {
  const base::FilePath folder = drive.AppendASCII("old");
  const base::FilePath below = folder.AppendASCII("deeper");
  CHECK_TEST(base::CreateDirectory(below) && base::WriteFile(folder.AppendASCII("a"), "a") && base::WriteFile(below.AppendASCII("b"), "b"));
  CHECK_TEST(OthersGetIn(folder) && OthersGetIn(folder.AppendASCII("a")) && OthersGetIn(below.AppendASCII("b")));
  CHECK_TEST(crescent::MakePrivateFolder(folder));
  CHECK_TEST(Protected(folder) && !OthersGetIn(folder) && !OthersGetIn(folder.AppendASCII("a")) && !OthersGetIn(below) && !OthersGetIn(below.AppendASCII("b")));
}

void Refused(const base::FilePath& drive) {
  // A file where the folder goes.
  const base::FilePath file = drive.AppendASCII("file");
  CHECK_TEST(base::WriteFile(file, "x") && !crescent::MakePrivateFolder(file) && OthersGetIn(file));

  // A link where the folder goes: what it leads to is not touched.
  const base::FilePath target = drive.AppendASCII("elsewhere");
  const base::FilePath link = drive.AppendASCII("link");
  CHECK_TEST(base::CreateDirectory(target) && Junction(link, target));
  CHECK_TEST(!crescent::MakePrivateFolder(link));
  CHECK_TEST(OthersGetIn(target) && !Protected(target));

  // A link inside.
  const base::FilePath with_link = drive.AppendASCII("with-link");
  CHECK_TEST(crescent::MakePrivateFolder(with_link) && Junction(with_link.AppendASCII("out"), target));
  CHECK_TEST(!crescent::MakePrivateFolder(with_link));
  CHECK_TEST(OthersGetIn(target));

  // Something in it that others were given by itself, and not by the folder above.
  const base::FilePath shared = drive.AppendASCII("shared");
  CHECK_TEST(crescent::MakePrivateFolder(shared) && base::WriteFile(shared.AppendASCII("given"), "x"));
  CHECK_TEST(OpenToAll(shared.AppendASCII("given")) && OthersGetIn(shared.AppendASCII("given")));
  CHECK_TEST(!crescent::MakePrivateFolder(shared));
  CHECK_TEST(!crescent::MakePrivateFolder(shared, /*mode_required=*/false));
  CHECK_TEST(base::DeleteFile(shared.AppendASCII("given")) && crescent::MakePrivateFolder(shared));

}

// The destination is there already, with things in it: refused because of one of them, deep down, it keeps every list it had, the other things' too.
void ExistingDestination(const base::FilePath& drive) {
  const base::FilePath folder = drive.AppendASCII("destination");
  const base::FilePath below = folder.AppendASCII("deeper").AppendASCII("still");
  CHECK_TEST(base::CreateDirectory(below) && base::WriteFile(folder.AppendASCII("a"), "a") && base::WriteFile(below.AppendASCII("given"), "g"));
  CHECK_TEST(OpenToAll(below.AppendASCII("given")));  // (an entry of its own, which closing the folder would leave)
  const auto before = Lists(folder);
  CHECK_TEST(!crescent::MakePrivateFolder(folder));
  CHECK_TEST(Lists(folder) == before);
  CHECK_TEST(!Protected(folder) && OthersGetIn(folder) && OthersGetIn(folder.AppendASCII("a")));
  // A link in it, the same.
  CHECK_TEST(base::DeleteFile(below.AppendASCII("given")) && Junction(below.AppendASCII("out"), drive.AppendASCII("elsewhere")));
  const auto linked = Lists(folder);
  CHECK_TEST(!crescent::MakePrivateFolder(folder));
  CHECK_TEST(Lists(folder) == linked);
  CHECK_TEST(::RemoveDirectoryW(below.AppendASCII("out").value().c_str()));
  CHECK_TEST(crescent::MakePrivateFolder(folder));
  CHECK_TEST(!OthersGetIn(folder.AppendASCII("a")) && !OthersGetIn(below));
  // A file moved in from a folder that is open keeps what it inherited there: the next call closes it, though the folder was closed already.
  const base::FilePath outside = drive.AppendASCII("outside");
  CHECK_TEST(base::WriteFile(outside, "o") && base::Move(outside, folder.AppendASCII("moved-in")));
  CHECK_TEST(crescent::MakePrivateFolder(folder) && !OthersGetIn(folder.AppendASCII("moved-in")));
}

// One file for this person alone, in a folder others get into.
void OneFile(const base::FilePath& drive) {
  const base::FilePath file = drive.AppendASCII("secret");
  CHECK_TEST(base::WriteFile(file, "s") && OthersGetIn(file));
  CHECK_TEST(crescent::MakePrivateFile(file));
  CHECK_TEST(Protected(file) && !OthersGetIn(file));
  std::string read;
  CHECK_TEST(base::AppendToFile(file, "t") && base::ReadFileToString(file, &read) && read == "st");
  CHECK_TEST(!crescent::MakePrivateFile(drive.AppendASCII("not-there")));
}

// A link above the folder: this person's own is gone through, another's is not.
void LinkAbove(const base::FilePath& drive) {
  const base::FilePath real = drive.AppendASCII("real-parent");
  const base::FilePath link = drive.AppendASCII("linked-parent");
  CHECK_TEST(base::CreateDirectory(real) && Junction(link, real));
  const base::FilePath folder = link.AppendASCII("made").AppendASCII("kept");
  CHECK_TEST(crescent::MakePrivateFolder(folder));
  CHECK_TEST(!OthersGetIn(real.AppendASCII("made").AppendASCII("kept")) && OthersGetIn(real));

  if (!GiveToAStranger(link)) {
    std::printf("Left out: folders and links another account owns (they need an elevated run).\n");
    return;
  }
  CHECK_TEST(!crescent::MakePrivateFolder(folder));
  CHECK_TEST(!crescent::MakePrivateFolder(link.AppendASCII("new")));
  CHECK_TEST(!base::PathExists(real.AppendASCII("new")));
  const base::FilePath theirs = drive.AppendASCII("theirs");
  CHECK_TEST(base::CreateDirectory(theirs) && GiveToAStranger(theirs));
  const auto before = Lists(theirs);
  CHECK_TEST(!crescent::MakePrivateFolder(theirs));
  CHECK_TEST(Lists(theirs) == before);
}

}  // namespace

int main() {
  base::ScopedTempDir temp;
  CHECK_TEST(temp.CreateUniqueTempDir());
  const base::FilePath drive = temp.GetPath().AppendASCII("drive");
  CHECK_TEST(base::CreateDirectory(drive) && OpenToAll(drive));
  NewFolder(drive);
  FolderThatWasThere(drive);
  Refused(drive);
  ExistingDestination(drive);
  LinkAbove(drive);
  OneFile(drive);
  std::printf("%d checks, 0 failures\n", checks);
}
