// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/crash_recovery.h"

#include <algorithm>
#include <set>
#include <string>

#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/no_destructor.h"
#include "build/build_config.h"
#include "crescent/held_file.h"

namespace crescent {

RecoveryTab::RecoveryTab() = default;
RecoveryTab::RecoveryTab(const RecoveryTab&) = default;
RecoveryTab& RecoveryTab::operator=(const RecoveryTab&) = default;
RecoveryTab::~RecoveryTab() = default;

PresentPins::PresentPins() = default;
PresentPins::~PresentPins() = default;

CrashPinsGuard::CrashPinsGuard() = default;
CrashPinsGuard::~CrashPinsGuard() = default;

RestoredWindows::RestoredWindows() = default;
RestoredWindows::~RestoredWindows() = default;

namespace {
std::set<std::string>& OpenedAtStart() {
  static base::NoDestructor<std::set<std::string>> opened;
  return *opened;
}
}  // namespace

void NoteOpenedAtStart(const std::string& profile_key) { OpenedAtStart().insert(profile_key); }
bool WasOpenedAtStart(const std::string& profile_key) { return OpenedAtStart().contains(profile_key); }

CrashPinsGuard& CrashPins() {
  static base::NoDestructor<CrashPinsGuard> guard;
  return *guard;
}

RestoredWindows& CrashPinWindows() {
  static base::NoDestructor<RestoredWindows> windows;
  return *windows;
}

base::FilePath BackUpLastSession(const base::FilePath& profile_dir,
                                 const base::FilePath& sessions_dir_name,
                                 const std::vector<base::FilePath>& source_dir_names,
                                 base::Time now,
                                 size_t keep) {
  const base::FilePath root = profile_dir.Append(sessions_dir_name);
  const base::FilePath copy = root.AppendASCII("crescent-crash-" + std::to_string(now.InMillisecondsSinceUnixEpoch()));
  bool copied = false;
  for (const base::FilePath& name : source_dir_names) {
    base::FileEnumerator files(profile_dir.Append(name), false, base::FileEnumerator::FILES);
    for (base::FilePath file = files.Next(); !file.empty(); file = files.Next()) {
#if BUILDFLAG(IS_WIN)
      WaitWhileHeld(file);  // (the last session, by the browser that crashed)
#endif
      const base::FilePath to = copy.Append(name).Append(file.BaseName());
      if (base::CreateDirectory(to.DirName()) && base::CopyFile(file, to)) copied = true;
    }
  }
  std::vector<base::FilePath> copies;
  base::FileEnumerator folders(root, false, base::FileEnumerator::DIRECTORIES, FILE_PATH_LITERAL("crescent-crash-*"));
  for (base::FilePath folder = folders.Next(); !folder.empty(); folder = folders.Next()) copies.push_back(folder);
  // The names end in milliseconds since 1970, all of one length for centuries.
  std::ranges::sort(copies, [](const base::FilePath& a, const base::FilePath& b) { return a.value() > b.value(); });
  for (size_t i = keep; i < copies.size(); ++i) base::DeletePathRecursively(copies[i]);
  return copied ? copy : base::FilePath();
}

}  // namespace crescent
