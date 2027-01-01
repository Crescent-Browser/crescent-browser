// Copyright 2026 Crescent Authors. MIT License.
// What the Hub does with its folder before it opens it (sync_hub_service.h: PrepareHubFolder), on Windows, under a folder that every signed-in user may change:
// a folder that cannot be closed has nothing opened, made or changed in it, and one that others could get into is closed first. Synthetic files only.
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/files/scoped_temp_dir.h"
#include "base/win/security_descriptor.h"
#include "base/win/security_util.h"
#include "base/win/sid.h"
#include "crescent/sync_hub_service.h"

namespace {

int checks = 0;

#define CHECK_TEST(condition)                                                                      \
  do {                                                                                             \
    ++checks;                                                                                      \
    if (!(condition)) {                                                                            \
      std::fprintf(stderr, "Failed at line %d: %s (last error %lu)\n", __LINE__, #condition, ::GetLastError()); \
      std::exit(1);                                                                                \
    }                                                                                              \
  } while (false)

bool Junction(const base::FilePath& link, const base::FilePath& target) {
  std::wstring line = L"cmd.exe /d /c mklink /J \"" + link.value() + L"\" \"" + target.value() + L"\" >nul";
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

bool Protected(const base::FilePath& path) {
  const auto found = base::win::SecurityDescriptor::FromFile(path, DACL_SECURITY_INFORMATION);
  return found && found->dacl_protected();
}

// A folder with something in it that cannot be closed: nothing is opened there.
void CannotBeClosed(const base::FilePath& drive) {
  const base::FilePath folder = drive.AppendASCII("Crescent Sync");
  const base::FilePath elsewhere = drive.AppendASCII("elsewhere");
  CHECK_TEST(base::CreateDirectory(folder) && base::CreateDirectory(elsewhere) && Junction(folder.AppendASCII("out"), elsewhere));
  CHECK_TEST(base::WriteFile(folder.AppendASCII("hub.sqlite"), ""));
  CHECK_TEST(!crescent::PrepareHubFolder(folder));
  CHECK_TEST(base::GetFileSize(folder.AppendASCII("hub.sqlite")).value_or(-1) == 0);
  CHECK_TEST(!base::PathExists(folder.AppendASCII("device.sqlite")) && !base::PathExists(folder.AppendASCII("hub.sqlite-wal")) &&
             !base::PathExists(folder.AppendASCII("device.sqlite-wal")));
}

// One that can be: closed, and what it holds is still there.
void Closed(const base::FilePath& drive) {
  const base::FilePath folder = drive.AppendASCII("Crescent Sync 2");
  CHECK_TEST(base::CreateDirectory(folder) && base::WriteFile(folder.AppendASCII("hub.sqlite"), ""));
  CHECK_TEST(!Protected(folder));
  CHECK_TEST(crescent::PrepareHubFolder(folder));
  CHECK_TEST(Protected(folder) && base::PathExists(folder.AppendASCII("hub.sqlite")));
}

}  // namespace

int main() {
  base::ScopedTempDir temp;
  CHECK_TEST(temp.CreateUniqueTempDir());
  const base::FilePath drive = temp.GetPath().AppendASCII("drive");
  CHECK_TEST(base::CreateDirectory(drive));
  std::vector<base::win::Sid> signed_in;
  signed_in.push_back(base::win::Sid::FromKnownSid(base::win::WellKnownSid::kAuthenticatedUser));
  CHECK_TEST(base::win::GrantAccessToPath(drive, signed_in,
                                          FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_GENERIC_EXECUTE | DELETE, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE));
  CannotBeClosed(drive);
  Closed(drive);
  std::printf("%d checks, 0 failures\n", checks);
}
