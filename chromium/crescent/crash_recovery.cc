// Copyright 2026 Crescent Authors. MIT License.
#include "crescent/crash_recovery.h"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>

#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/no_destructor.h"
#include "base/process/process.h"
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
std::map<std::string, base::TimeTicks>& OpenedAtStart() {
  static base::NoDestructor<std::map<std::string, base::TimeTicks>> opened;
  return *opened;
}
}  // namespace

void NoteOpenedAtStart(const std::string& profile_key) { OpenedAtStart().emplace(profile_key, base::TimeTicks::Now()); }
bool WasOpenedAtStart(const std::string& profile_key) { return OpenedAtStart().contains(profile_key); }
std::optional<base::TimeDelta> SinceOpenedAtStart(const std::string& profile_key) {
  const auto opened = OpenedAtStart().find(profile_key);
  if (opened == OpenedAtStart().end()) return std::nullopt;
  return base::TimeTicks::Now() - opened->second;
}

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
  bool left_out = false;
  for (const base::FilePath& name : source_dir_names) {
    base::FileEnumerator files(profile_dir.Append(name), false, base::FileEnumerator::FILES);
    for (base::FilePath file = files.Next(); !file.empty(); file = files.Next()) {
#if BUILDFLAG(IS_WIN)
      // The last session, by the browser that crashed. (This browser holds its own new files as long as it runs.)
      if (files.GetInfo().GetLastModifiedTime() < base::Process::Current().CreationTime() && WaitWhileHeld(file)) left_out = true;
#endif
      const base::FilePath to = copy.Append(name).Append(file.BaseName());
      if (base::CreateDirectory(to.DirName()) && base::CopyFile(file, to)) copied = true;
    }
  }
  if (left_out) {  // Not the whole session: it may take no whole copy's place, now or later.
    base::DeletePathRecursively(copy);
    return base::FilePath();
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
