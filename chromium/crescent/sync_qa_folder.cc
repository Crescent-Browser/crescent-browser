// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/sync_qa_folder.h"

#if BUILDFLAG(IS_WIN)

#include <windows.h>

#include <optional>
#include <string>

#include "base/command_line.h"
#include "base/files/file.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/no_destructor.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/win/scoped_handle.h"
#include "crescent/cloud_endpoints.h"

namespace crescent {
namespace {

// What the folder that `path` leads to is on the disk, links followed.
std::optional<std::string> Identity(const base::FilePath& path) {
  const base::win::ScopedHandle handle(::CreateFileW(path.value().c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                                     OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
  FILE_BASIC_INFO basic = {};
  FILE_ID_INFO id = {};
  if (!handle.is_valid() || !::GetFileInformationByHandleEx(handle.get(), FileBasicInfo, &basic, sizeof(basic)) || !(basic.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
      !::GetFileInformationByHandleEx(handle.get(), FileIdInfo, &id, sizeof(id))) {
    return std::nullopt;
  }
  return base::NumberToString(id.VolumeSerialNumber) + ":" + base::HexEncode(id.FileId.Identifier);
}

// No Profile, and nothing sync keeps. What the browser has written by the time this is asked (its Local State, its crash reports) is not a person's.
bool HoldsNothingOfAPerson(const base::FilePath& folder) {
  base::FileEnumerator entries(folder, /*recursive=*/false, base::FileEnumerator::FILES | base::FileEnumerator::DIRECTORIES, base::FilePath::StringType(),
                               base::FileEnumerator::FolderSearchPolicy::MATCH_ONLY, base::FileEnumerator::ErrorPolicy::STOP_ENUMERATION);
  for (base::FilePath path = entries.Next(); !path.empty(); path = entries.Next()) {
    const std::wstring name = base::ToLowerASCII(path.BaseName().value());
    if (name.starts_with(L"crescent ")) return false;
    if (entries.GetInfo().IsDirectory() &&
        (name == L"default" || name.starts_with(L"profile ") || name == L"guest profile" || base::PathExists(path.AppendASCII("Preferences")))) {
      return false;
    }
  }
  return entries.GetError() == base::File::FILE_OK;
}

base::FilePath& RunFolder() {
  static base::NoDestructor<base::FilePath> folder;
  return *folder;
}

}  // namespace

bool AcceptSyncQaFolder(const base::FilePath& user_data_dir) {
  const std::optional<std::string> identity = Identity(user_data_dir);
  if (!identity) return false;
  const base::FilePath folder = user_data_dir.AppendASCII(kSyncQaFolderName);
  const base::FilePath mark = folder.AppendASCII(kSyncQaMarkName);
  const DWORD attributes = ::GetFileAttributesW(folder.value().c_str());
  if (attributes != INVALID_FILE_ATTRIBUTES) {
    // (A link here would lead the run's files anywhere.)
    std::string text;
    return (attributes & FILE_ATTRIBUTE_DIRECTORY) && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT) && base::ReadFileToStringWithMaxSize(mark, &text, 128) &&
           text == *identity;
  }
  if (!HoldsNothingOfAPerson(user_data_dir) || !::CreateDirectoryW(folder.value().c_str(), nullptr)) return false;
  return base::WriteFile(mark, *identity);
}

void StartSyncQaRun(const base::FilePath& user_data_dir) {
  RunFolder().clear();
#if !defined(OFFICIAL_BUILD)
  const base::CommandLine& command = *base::CommandLine::ForCurrentProcess();
  // (A run of a PC on Crescent Cloud has neither enrollment: it signs in to an accounts service on this computer and names a sync service here.)
  if (!command.HasSwitch("use-mock-keychain") ||
      (!command.HasSwitch("crescent-phone-sync-qa") && !command.HasSwitch("crescent-join-hub-qa") && !command.HasSwitch("crescent-mac-sync-qa") &&
        !command.HasSwitch("crescent-sync-origin-qa"))) {
    return;
  }
  if (AcceptSyncQaFolder(user_data_dir)) RunFolder() = user_data_dir.AppendASCII(kSyncQaFolderName);
#endif
}

base::FilePath SyncQaRunFolder() {
  return RunFolder();
}

void ForwardSyncQaRun(base::CommandLine* child) {
#if !defined(OFFICIAL_BUILD)
  const std::string origin = base::CommandLine::ForCurrentProcess()->GetSwitchValueASCII("crescent-sync-origin-qa");
  if (!RunFolder().empty() && !origin.empty()) child->AppendSwitchASCII(cloud::kSyncQaEndpointSwitch, origin);
#endif
}

bool SameFolder(const base::FilePath& a, const base::FilePath& b) {
  const std::optional<std::string> first = Identity(a), second = Identity(b);
  return first && second && *first == *second;
}

}  // namespace crescent

#endif  // BUILDFLAG(IS_WIN)
